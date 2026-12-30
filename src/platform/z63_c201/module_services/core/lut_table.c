#include "lut_table.h"

static int clamp_int(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* RGB in 8.8, tetrahedral interpolation, rounded to 8 bits. */
uint32_t lut_sample(const LutTable *t, uint32_t y, uint32_t cb, uint32_t cr) {
    int g = (int)t->grid, b = (int)cb - 128, r = (int)cr - 128, base = (int)y << 8, c[3], w[3], at = 0;
    const int stride[3] = {1, g, g * g};
    c[0] = base + ((91881 * r + 128) >> 8);
    c[1] = base + ((-22554 * b - 46802 * r + 128) >> 8);
    c[2] = base + ((116130 * b + 128) >> 8);
    for (int k = 0; k < 3; ++k) {
        int pos = (clamp_int(c[k], 0, 255 << 8) * (g - 1) + 127) / 255, cell = pos >> 8;
        if (cell > g - 2) cell = g - 2; /* white: last cell with weight 256, so it is exact */
        w[k] = pos - (cell << 8);
        at += cell * stride[k];
    }
    int hi = 0, mid = 1, lo = 2, tmp;
    if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
    if (w[mid] < w[lo]) { tmp = mid; mid = lo; lo = tmp; }
    if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
    const LutNode *n0 = t->node + at, *n1 = n0 + stride[hi], *n2 = n1 + stride[mid], *n3 = n2 + stride[lo];
    uint32_t out = 0;
    for (int k = 0; k < 3; ++k) {
        int v = n0->v[k] * (256 - w[hi]) + n1->v[k] * (w[hi] - w[mid]) + n2->v[k] * (w[mid] - w[lo]) + n3->v[k] * w[lo];
        out |= (uint32_t)clamp_int((v + 8192) >> 14, 0, 255) << (8 * k);
    }
    return out;
}

/* Index: low bits of Cr, low bits of Cb, 7 bits of Y. The top byte is a tag: valid, all the high bits. An entry is one
 * word and cores that compute it twice write the same, so relaxed access is enough. */
LutResult lut_cache_init(LutCache *c, uint32_t *words, size_t count, uint32_t bits) {
    if (!c || !words || ((uintptr_t)words & 3u) || bits < 5u || bits > 6u || count < LUT_CACHE_WORDS(bits)) return LUT_E_ARG;
    for (uint32_t i = 0; i < LUT_CACHE_WORDS(bits); ++i) __atomic_store_n(words + i, 0, __ATOMIC_RELAXED);
    c->word = words;
    c->chroma_bits = bits;
    return LUT_OK;
}

static __attribute__((noinline)) uint32_t cache_fill(const LutTable *t, uint32_t *slot, uint32_t tag, uint32_t y, uint32_t cb, uint32_t cr) {
    uint32_t v = lut_sample(t, y, cb, cr) | tag << 24;
    __atomic_store_n(slot, v, __ATOMIC_RELAXED);
    return v;
}

static inline __attribute__((always_inline)) uint32_t color(const LutTable *t, uint32_t *page, uint32_t tag, uint32_t y, uint32_t cb, uint32_t cr) {
    if (!page) return lut_sample(t, y, cb, cr);
    page += y & 127u;
    tag |= y >> 7;
    uint32_t v = __atomic_load_n(page, __ATOMIC_RELAXED);
    return __builtin_expect(v >> 24 != tag, 0) ? cache_fill(t, page, tag, y, cb, cr) : v;
}

/* One row of chroma with `lines` rows of Y: 1 for 4:2:2, 2 for 4:2:0. Chroma out is the mean of the pixels. */
static inline __attribute__((always_inline)) void row(const LutTable *t, uint32_t *cache, uint32_t bits, uint8_t *y, uint32_t stride,
                                                       uint32_t lines, uint8_t *uv, uint32_t width, uint32_t swap) {
    const uint32_t mask = (1u << bits) - 1u;
    for (uint32_t x = 0; x < width; x += 2) {
        uint32_t cb = uv[x + swap], cr = uv[x + 1u - swap], sb = lines, sr = lines;
        uint32_t *page = cache ? cache + (((cr & mask) << bits | (cb & mask)) << 7) : 0;
        uint32_t tag = 0x80u | (cr >> bits) << (9u - bits) | cb >> bits << 1;
        for (uint32_t l = 0; l < lines; ++l) {
            uint8_t *p = y + x + (size_t)l * stride;
            uint32_t a = color(t, page, tag, p[0], cb, cr), b = color(t, page, tag, p[1], cb, cr);
            p[0] = (uint8_t)a;
            p[1] = (uint8_t)b;
            sb += (a >> 8 & 255u) + (b >> 8 & 255u);
            sr += (a >> 16 & 255u) + (b >> 16 & 255u);
        }
        uv[x + swap] = (uint8_t)(sb >> lines);
        uv[x + 1u - swap] = (uint8_t)(sr >> lines);
    }
}

LutResult lut_apply_rows(const LutTable *t, const LutCache *cache, const LutFrame *f, uint32_t first, uint32_t end) {
    if (!t || !f || t->grid < 2u || t->grid > LUT_MAX_GRID) return LUT_E_ARG;
    if (!f->y || !f->uv || !f->width || (f->width & 1u) || f->width > 16384u || !f->height || f->height > 16384u) return LUT_E_ARG;
    if (f->y_stride < f->width || f->uv_stride < f->width || (f->flags & ~(uint32_t)(LUT_FRAME_CRCB | LUT_FRAME_420))) return LUT_E_ARG;
    if (first > end || end > f->height) return LUT_E_ARG;
    uint32_t swap = f->flags & LUT_FRAME_CRCB, half = f->flags & LUT_FRAME_420 ? 1u : 0;
    if (half && ((first & 1u) || ((end & 1u) && end != f->height))) return LUT_E_ARG;
    if (cache && (!cache->word || cache->chroma_bits < 5u || cache->chroma_bits > 6u)) return LUT_E_ARG;
    for (uint32_t i = first; i < end; i += 1u + half) {
        uint8_t *y = f->y + (size_t)i * f->y_stride, *uv = f->uv + (size_t)(i >> half) * f->uv_stride;
        uint32_t *words = cache ? cache->word : 0, bits = cache ? cache->chroma_bits : 6u;
#define ROW(l) (!words ? row(t, 0, 6, y, f->y_stride, l, uv, f->width, swap) : bits == 6u ? row(t, words, 6, y, f->y_stride, l, uv, f->width, swap) \
                                                                                        : row(t, words, 5, y, f->y_stride, l, uv, f->width, swap))
        if (half && i + 1u < end) ROW(2); /* the last row of an odd height goes alone */
        else ROW(1);
#undef ROW
    }
    return LUT_OK;
}

/* ---- the table by Y, Cb and Cr ----
 * A node has 12 bits of value (times 16) for each of Cb, Cr and Y, 22 bits apart from bit 0, 22 and 43. The weights are 8 in
 * all, so 16 bits hold the sum of a pair, no lane reaches the next one and one multiplication does all three. The half for
 * rounding is in the nodes: 8 in each is 64 of 128 for Y and 128 of 256 for the chroma of a pair. NODE_MAX rounds to 255. */
enum { AT_CR = 22, AT_Y = 43, NODE_MAX = 4087, NODE_HALF = 8, NEXT_CB = LUT_FINE_GRID, NEXT_CR = LUT_FINE_GRID * LUT_FINE_GRID };

/* lut_sample before it is rounded: times 1024 */
static void sample_fine(const LutTable *t, uint32_t y, uint32_t cb, uint32_t cr, int out[3]) {
    int g = (int)t->grid, b = (int)cb - 128, r = (int)cr - 128, base = (int)y << 8, c[3], w[3], at = 0;
    const int stride[3] = {1, g, g * g};
    c[0] = base + ((91881 * r + 128) >> 8);
    c[1] = base + ((-22554 * b - 46802 * r + 128) >> 8);
    c[2] = base + ((116130 * b + 128) >> 8);
    for (int k = 0; k < 3; ++k) {
        int pos = (clamp_int(c[k], 0, 255 << 8) * (g - 1) + 127) / 255, cell = pos >> 8;
        if (cell > g - 2) cell = g - 2;
        w[k] = pos - (cell << 8);
        at += cell * stride[k];
    }
    int hi = 0, mid = 1, lo = 2, tmp;
    if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
    if (w[mid] < w[lo]) { tmp = mid; mid = lo; lo = tmp; }
    if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
    const LutNode *n0 = t->node + at, *n1 = n0 + stride[hi], *n2 = n1 + stride[mid], *n3 = n2 + stride[lo];
    for (int k = 0; k < 3; ++k)
        out[k] = (n0->v[k] * (256 - w[hi]) + n1->v[k] * (w[hi] - w[mid]) + n2->v[k] * (w[mid] - w[lo]) + n3->v[k] * w[lo] + 8) >> 4;
}

/* Y goes from 0 to 256 in the table, so that white has a node of its own: 128 and above are one further. The node in the
 * middle lies between 127 and 128. For chroma 256 is as good as 255: nothing ends there. */
static inline __attribute__((always_inline)) uint32_t fine_y(uint32_t y) { return y + (y >> 7); }

/* For each of the 8 x 8 x 8 places in a cell (Y fastest, then Cb) the tetrahedron it lies in: the weights of its three edges,
 * 8 bits each, then from bit 32 how far its second and third node are from the first, 16 bits each. */
static void edges_build(uint64_t edge[LUT_FINE_EDGES]) {
    const uint32_t step[3] = {1u, NEXT_CB, NEXT_CR};
    for (uint32_t i = 0; i < LUT_FINE_EDGES; ++i) {
        const uint32_t w[3] = {i & 7u, i >> 3 & 7u, i >> 6};
        uint32_t hi = 0, mid = 1, lo = 2, tmp;
        if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
        if (w[mid] < w[lo]) { tmp = mid; mid = lo; lo = tmp; }
        if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
        edge[i] = (uint64_t)w[hi] | (uint64_t)w[mid] << 8 | (uint64_t)w[lo] << 16 | (uint64_t)step[hi] << 32 |
                  (uint64_t)(step[hi] + step[mid]) << 48;
    }
}

void lut_fine_build(LutFine *fine, const LutTable *t) {
    uint64_t *to = fine->node;
    static const uint8_t at_lane[3] = {AT_Y, 0, AT_CR};
    for (uint32_t cr = 0; cr < LUT_FINE_GRID; ++cr) for (uint32_t cb = 0; cb < LUT_FINE_GRID; ++cb) {
        const uint32_t b = cb * LUT_FINE_STEP > 255u ? 255u : cb * LUT_FINE_STEP, r = cr * LUT_FINE_STEP > 255u ? 255u : cr * LUT_FINE_STEP;
        for (uint32_t at = 0; at <= 256u; at += LUT_FINE_STEP) {
            int v[3], w[3];
            uint64_t node = 0;
            sample_fine(t, at < 128u ? at : at - 1u, b, r, v);
            sample_fine(t, at <= 128u ? at : at - 1u, b, r, w);
            for (int k = 0; k < 3; ++k) node |= (uint64_t)(clamp_int((v[k] + w[k] + 64) >> 7, 0, NODE_MAX) + NODE_HALF) << at_lane[k];
            *to++ = node;
        }
    }
    *to = 0;
    edges_build(fine->edge);
}

/* Four nodes, along the edges from the first to the last. A difference may borrow from the next lane; the sum has it back. */
static inline __attribute__((always_inline)) uint64_t tetra(const uint64_t *p, uint64_t e) {
    const uint64_t n0 = p[0], n1 = p[e >> 32 & 0xffffu], n2 = p[e >> 48], n3 = p[1 + NEXT_CB + NEXT_CR];
    return (n0 << 3) + (n1 - n0) * (e & 255u) + (n2 - n1) * (e >> 8 & 255u) + (n3 - n2) * (e >> 16 & 255u);
}

/* no branch: the time does not depend on the picture */
static inline __attribute__((always_inline)) void fine_row(const LutFine *fine, uint8_t *y, uint8_t *uv, uint32_t width, uint32_t swap) {
    for (uint32_t x = 0; x < width; x += 2) {
        const uint32_t cb = uv[x + swap], cr = uv[x + 1u - swap], a = fine_y(y[x]), b = fine_y(y[x + 1u]);
        const uint64_t *p = fine->node + ((cr >> 3) * NEXT_CB + (cb >> 3)) * NEXT_CB, *e = fine->edge + ((cr & 7u) << 6 | (cb & 7u) << 3);
        const uint64_t va = tetra(p + (a >> 3), e[a & 7u]), vb = tetra(p + (b >> 3), e[b & 7u]), sum = va + vb;
        y[x] = (uint8_t)(va >> (AT_Y + 7));
        y[x + 1u] = (uint8_t)(vb >> (AT_Y + 7));
        uv[x + swap] = (uint8_t)(sum >> 8);
        uv[x + 1u - swap] = (uint8_t)(sum >> (AT_CR + 8));
    }
}

static int frame_ok(const LutFrame *f) {
    return f && f->y && f->uv && f->width && !(f->width & 1u) && f->width <= 16384u && f->height && f->height <= 16384u &&
           f->y_stride >= f->width && f->uv_stride >= f->width && !(f->flags & ~(uint32_t)(LUT_FRAME_CRCB | LUT_FRAME_420));
}

LutResult lut_fine_rows(const LutFine *fine, const LutFrame *f, uint32_t first, uint32_t end) {
    if (!fine || !frame_ok(f) || f->flags & LUT_FRAME_420 || first > end || end > f->height) return LUT_E_ARG;
    for (uint32_t i = first; i < end; ++i) {
        uint8_t *y = f->y + (size_t)i * f->y_stride, *uv = f->uv + (size_t)i * f->uv_stride;
        if (f->flags & LUT_FRAME_CRCB) fine_row(fine, y, uv, f->width, 1u);
        else fine_row(fine, y, uv, f->width, 0u);
    }
    return LUT_OK;
}

/* Walks through the cache like lut_apply_rows, with a memory of 256 of its lines (16 words each). Walls and carpets on the
 * user's camera needed a new line for 14 to 25 % of the pairs of pixels, people, streets and landscapes for 45 to 77 %. */
int lut_frame_is_plain(const LutFrame *f) {
    enum { ROWS = 64u, LINES = 256u, PERCENT = 30u };
    if (!frame_ok(f)) return 0;
    uint16_t held[LINES];
    uint32_t fresh = 0, pairs = 0;
    for (uint32_t i = 0; i < LINES; ++i) held[i] = UINT16_MAX;
    for (uint32_t i = 0; i < ROWS; ++i) {
        const uint32_t row = (2u * i + 1u) * f->height / (2u * ROWS);
        const uint8_t *y = f->y + (size_t)row * f->y_stride, *uv = f->uv + (size_t)(f->flags & LUT_FRAME_420 ? row / 2u : row) * f->uv_stride;
        for (uint32_t x = 0; x < f->width; x += 2, ++pairs) {
            const uint32_t line = ((uv[x + 1u] & 31u) << 5 | (uv[x] & 31u)) << 3 | (y[x] & 127u) >> 4;
            if (held[line % LINES] != line) { held[line % LINES] = (uint16_t)line; ++fresh; }
        }
    }
    return fresh * 100u < pairs * PERCENT;
}
