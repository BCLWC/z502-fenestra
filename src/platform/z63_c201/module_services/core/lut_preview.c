#include "lut_preview.h"

static uint32_t node(uint32_t i) { return i < 32u ? i * 8u : 255u; }

void lut_preview_begin(LutPreview *p) { p->done = 0; }

LutResult lut_preview_build(LutPreview *p, const LutTable *t, uint32_t steps) {
    if (t->grid < 2u || t->grid > LUT_MAX_GRID || p->done > LUT_PREVIEW_STEPS) return LUT_E_ARG;
    for (; steps && p->done < LUT_PREVIEW_STEPS; --steps, ++p->done) {
        if (p->done < LUT_PREVIEW_PAGES) {
            const uint32_t cb = (p->done & 63u) * 4u, cr = (p->done >> 6) * 4u;
            for (uint32_t y = 0; y < 256u; ++y) p->y[p->done][y] = (uint8_t)lut_sample(t, y, cb, cr);
        } else {
            const uint32_t level = p->done - LUT_PREVIEW_PAGES;
            for (uint32_t r = 0; r < LUT_PREVIEW_LEVELS; ++r) for (uint32_t b = 0; b < LUT_PREVIEW_LEVELS; ++b) {
                const uint32_t v = lut_sample(t, node(level), node(b), node(r));
                p->c[level][r][b] = (v >> 8 & 255u) | (v >> 16 & 255u) << 16;
            }
        }
    }
    return LUT_OK;
}

/* One row of chroma with `lines` rows of Y. Cb and Cr are interpolated together in one word: the weights add up to 64
 * and 255 * 64 stays in its half. */
static inline __attribute__((always_inline)) void row(const LutPreview *p, const uint8_t *sy, uint32_t ss, const uint8_t *sc,
                                                       uint8_t *dy, uint32_t ds, uint8_t *dc, uint32_t width, uint32_t lines) {
    for (uint32_t x = 0; x < width; x += 2) {
        const uint32_t cb = sc[x], cr = sc[x + 1u];
        const uint32_t qb = cb >= 254u ? 63u : (cb + 2u) >> 2, qr = cr >= 254u ? 63u : (cr + 2u) >> 2;
        const uint8_t *page = p->y[qr << 6 | qb];
        uint32_t sum = 0;
        for (uint32_t l = 0; l < lines; ++l) {
            const uint32_t a = sy[x + (size_t)l * ss], b = sy[x + 1u + (size_t)l * ss];
            sum += a + b;
            dy[x + (size_t)l * ds] = page[a];
            dy[x + 1u + (size_t)l * ds] = page[b];
        }
        const uint32_t level = (sum + 8u * lines) >> (lines + 3u), fb = cb & 7u, fr = cr & 7u;
        const uint32_t *n = &p->c[level][cr >> 3][cb >> 3];
        const uint32_t v = (n[0] * (8u - fb) + n[1] * fb) * (8u - fr) +
                           (n[LUT_PREVIEW_LEVELS] * (8u - fb) + n[LUT_PREVIEW_LEVELS + 1] * fb) * fr + 0x200020u;
        dc[x] = (uint8_t)(v >> 6);
        dc[x + 1u] = (uint8_t)(v >> 22);
    }
}

static int bad(const LutFrame *f) {
    return !f->y || !f->uv || !f->width || (f->width & 1u) || f->width > 16384u || !f->height || f->height > 16384u ||
           f->y_stride < f->width || f->uv_stride < f->width || f->flags != LUT_FRAME_420;
}

LutResult lut_preview_frame(const LutPreview *p, const LutFrame *s, const LutFrame *d) {
    if (bad(s) || bad(d) || s->width != d->width || s->height != d->height || p->done != LUT_PREVIEW_STEPS) return LUT_E_ARG;
    for (uint32_t i = 0; i < s->height; i += 2u) {
        const uint8_t *sy = s->y + (size_t)i * s->y_stride, *sc = s->uv + (size_t)(i >> 1) * s->uv_stride;
        uint8_t *dy = d->y + (size_t)i * d->y_stride, *dc = d->uv + (size_t)(i >> 1) * d->uv_stride;
        if (i + 1u < s->height) row(p, sy, s->y_stride, sc, dy, d->y_stride, dc, s->width, 2);
        else row(p, sy, s->y_stride, sc, dy, d->y_stride, dc, s->width, 1);
    }
    return LUT_OK;
}
