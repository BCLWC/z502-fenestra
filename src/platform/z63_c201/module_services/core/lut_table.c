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

/* Index: low bits of Cr, low bits of Cb, Y. The top byte is a tag: valid, high bits of the chroma. An entry is one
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
    uint32_t v = __atomic_load_n(page + y, __ATOMIC_RELAXED);
    return __builtin_expect(v >> 24 != tag, 0) ? cache_fill(t, page + y, tag, y, cb, cr) : v;
}

/* One row of chroma with `lines` rows of Y: 1 for 4:2:2, 2 for 4:2:0. Chroma out is the mean of the pixels. */
static inline __attribute__((always_inline)) void row(const LutTable *t, uint32_t *cache, uint32_t bits, uint8_t *y, uint32_t stride,
                                                       uint32_t lines, uint8_t *uv, uint32_t width, uint32_t swap) {
    const uint32_t mask = (1u << bits) - 1u;
    for (uint32_t x = 0; x < width; x += 2) {
        uint32_t cb = uv[x + swap], cr = uv[x + 1u - swap], sb = lines, sr = lines;
        uint32_t *page = cache ? cache + (((cr & mask) << bits | (cb & mask)) << 8) : 0;
        uint32_t tag = 0x80u | (cr >> bits) << (8u - bits) | cb >> bits;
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
