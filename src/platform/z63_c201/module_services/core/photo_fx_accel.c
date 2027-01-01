/* See photo_fx_accel.h. Bit-exact match to plugins/photofx/photofx_dsp.h Pass 2.
 * Uses 64-bit GPR SWAR for 8-pixel midtone grain fast path and optional Core 1 dual-strip
 * via fx_lut_pair_run() with c = NULL (4 rows per 22,272 B slot at 5568 px width).
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "photo_fx_accel.h"
#include "fenestra_resources.h"
#include "lut_pair.h"

enum {
    PFX_MAX_W     = 6000u,
    PFX_MAX_H     = 4200u,
    PFX_MAX_GW    = 375u,
    PFX_MAX_GH    = 263u,
    PFX_TILE_W    = 512u,
    PFX_TILE_H    = 256u,
    PFX_TWIST     = 192u,
    PFX_TILE_SIZE = PFX_TILE_W * PFX_TILE_H,
    PFX_DATE_W    = 240u,
    PFX_DATE_H    = 36u,
    PFX_DATE_SIZE = PFX_DATE_W * PFX_DATE_H,
    PFX_MIN_PIX   = 1000000u
};

typedef struct {
    uint32_t flags, grain_ox, grain_oy, cell_shift, gw, gh;
    const int8_t  *grain_tile;
    const uint8_t *mist_core;
} PhotoFxCtx;
_Static_assert(sizeof(PhotoFxCtx) <= LUT_PAIR_CTX, "the second core reads a copy of it");

static uint8_t clamp_u8(int32_t v)
{
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static uint8_t grain_pixel_zf(uint32_t yv, int32_t g)
{
    int32_t out;
    if ((uint32_t)(yv - 32u) <= 191u) {
        out = (int32_t)yv + g;
    } else {
        uint32_t t = (yv < 32u) ? (yv << 1) : ((255u - yv) << 1);
        int32_t prod = g * (int32_t)t + 32;
        int32_t delta = prod >= 0 ? (prod >> 6) : -(((-prod - 1) >> 6) + 1);
        out = (int32_t)yv + delta;
    }
    return clamp_u8(out);
}

static void apply_grain_row(uint8_t *row_ptr, uint32_t w,
                            const int8_t *tile, uint32_t ox, uint32_t oy,
                            uint32_t row)
{
    const uint32_t tw_mask = PFX_TILE_W - 1u;
    const uint32_t th_mask = PFX_TILE_H - 1u;
    const uint32_t gy = row + oy;
    const int8_t *trow = tile + (uint32_t)(gy & th_mask) * PFX_TILE_W;
    uint32_t tx = (ox + ((gy >> 8) * PFX_TWIST)) & tw_mask;
    uint32_t x = 0u, rem = w;
    while (rem > 0u) {
        uint32_t seg = PFX_TILE_W - tx;
        if (seg > rem) seg = rem;
        uint8_t *p = row_ptr + x;
        const int8_t *g = trow + tx;
        uint32_t i = 0u;
        for (; i + 8u <= seg; i += 8u) {
            uint64_t y8, g8;
            __builtin_memcpy(&y8, p + i, 8u);
            __builtin_memcpy(&g8, g + i, 8u);
            /* Fast path: all 8 pixels in [32..223] and all 8 deltas in [-32..+31]. */
            const uint64_t m_y = (y8 ^ (y8 << 1)) & UINT64_C(0xc0c0c0c0c0c0c0c0);
            const uint64_t m_g = (g8 ^ (g8 << 1)) & UINT64_C(0xc0c0c0c0c0c0c0c0);
            if (!m_g && (((m_y | (m_y << 1)) & UINT64_C(0x8080808080808080)) == UINT64_C(0x8080808080808080))) {
                const uint64_t M7F = UINT64_C(0x7f7f7f7f7f7f7f7f);
                const uint64_t M80 = UINT64_C(0x8080808080808080);
                uint64_t out8 = ((y8 & M7F) + (g8 & M7F)) ^ ((y8 ^ g8) & M80);
                __builtin_memcpy(p + i, &out8, 8u);
            } else {
                for (uint32_t k = 0u; k < 8u; ++k)
                    p[i + k] = grain_pixel_zf(p[i + k], g[i + k]);
            }
        }
        for (; i < seg; ++i) p[i] = grain_pixel_zf(p[i], g[i]);
        x += seg;
        rem -= seg;
        tx = (tx + seg) & tw_mask;
    }
}

static void apply_mist_row(uint8_t *yp, uint32_t w,
                           const uint8_t *diff_row, uint32_t gw, uint32_t shift)
{
    const uint32_t cell = 1u << shift;
    const uint32_t half = cell >> 1;
    uint32_t wa0 = diff_row[0], x = 0u;
    uint32_t left_end = half < w ? half : w;
    if (wa0) {
        for (; x < left_end; ++x) {
            uint32_t p = yp[x];
            yp[x] = (uint8_t)(p + ((wa0 * (255u - p) + 128u) >> 8));
        }
    } else {
        x = left_end;
    }
    for (uint32_t bx = 0u; bx < gw && x < w; ++bx) {
        uint32_t seg = cell;
        if (x + seg > w) seg = w - x;
        uint32_t d0 = diff_row[bx], d1 = diff_row[bx + 1u];
        if (d0 | d1) {
            int32_t wa_q = (int32_t)d0 << shift;
            int32_t step = (int32_t)d1 - (int32_t)d0;
            uint8_t *dst = yp + x;
            for (uint32_t k = 0u; k < seg; ++k) {
                uint32_t wa = (uint32_t)((wa_q + (int32_t)half) >> shift);
                if (wa) {
                    uint32_t p = dst[k];
                    dst[k] = (uint8_t)(p + ((wa * (255u - p) + 128u) >> 8));
                }
                wa_q += step;
            }
        }
        x += seg;
    }
}

static int fx_y_rows(const void *raw, uint8_t *y, uint8_t *c,
                     uint32_t y_stride, uint32_t c_stride,
                     uint32_t width, uint32_t first_row, uint32_t rows)
{
    const PhotoFxCtx *ctx = (const PhotoFxCtx *)raw;
    (void)c; (void)c_stride;
    for (uint32_t j = 0u; j < rows; ++j) {
        const uint32_t row = first_row + j;
        uint8_t *yp = y + (size_t)j * y_stride;
        if (ctx->flags & FX_PHOTO_FX_MIST) {
            uint8_t diff_row[PFX_MAX_GW + 1u];
            const uint32_t gw = ctx->gw, gh = ctx->gh, shift = ctx->cell_shift;
            const uint32_t y_pos = (row << 8) >> shift;
            const uint32_t ry = y_pos > 128u ? y_pos - 128u : 0u;
            uint32_t gy0 = ry >> 8;
            if (gy0 >= gh) gy0 = gh - 1u;
            const uint32_t gy1 = gy0 + 1u < gh ? gy0 + 1u : gh - 1u;
            const uint32_t wy = ry & 255u, iwy = 256u - wy;
            const uint8_t *dr0 = ctx->mist_core + gy0 * gw;
            const uint8_t *dr1 = ctx->mist_core + gy1 * gw;
            uint32_t any = 0u;
            for (uint32_t gx = 0u; gx < gw; ++gx) {
                uint8_t v = (uint8_t)(((uint32_t)dr0[gx] * iwy + (uint32_t)dr1[gx] * wy + 128u) >> 8);
                diff_row[gx] = v;
                any |= v;
            }
            diff_row[gw] = diff_row[gw - 1u];
            if (any) apply_mist_row(yp, width, diff_row, gw, shift);
        }
        if (ctx->flags & FX_PHOTO_FX_GRAIN)
            apply_grain_row(yp, width, ctx->grain_tile, ctx->grain_ox, ctx->grain_oy, row);
    }
    return 1;
}

static void apply_stamp_rows(const FxPhotoFxApply *r,
                             const uint8_t *mask, const uint8_t *glow,
                             uint8_t *y, uint8_t *c,
                             uint32_t y_stride, uint32_t c_stride, uint32_t width)
{
    uint32_t x0 = r->stamp_x0 & ~1u;
    uint32_t x1 = (r->stamp_x1 + 1u) & ~1u;
    if (x1 > width) x1 = width;
    for (uint32_t row = r->stamp_y0; row < r->stamp_y1; ++row) {
        uint8_t *yp = y + (size_t)row * y_stride;
        uint8_t *cp = c + (size_t)row * c_stride;
        const uint32_t dy = row - r->stamp_y0;
        for (uint32_t x = x0; x < x1; x += 2u) {
            int32_t a = yp[x], b = yp[x + 1u];
            int32_t cb = cp[x], cr = cp[x + 1u];
            int dirty = 0;
            for (uint32_t k = 0u; k < 2u; ++k) {
                uint32_t px = x + k;
                if (px < r->stamp_x0 || px >= r->stamp_x1) continue;
                uint32_t dx = px - r->stamp_x0, u_dst, v_dst;
                if (r->posture == 0u || r->posture >= 4u) {
                    u_dst = dx; v_dst = dy;
                } else if (r->posture == 1u) {
                    u_dst = dy; v_dst = (r->stamp_h - 1u) - dx;
                } else if (r->posture == 2u) {
                    u_dst = (r->stamp_w - 1u) - dy; v_dst = dx;
                } else {
                    u_dst = (r->stamp_w - 1u) - dx; v_dst = (r->stamp_h - 1u) - dy;
                }
                uint32_t sx = (u_dst * r->stamp_mw) / r->stamp_w;
                uint32_t sy = (v_dst * PFX_DATE_H) / r->stamp_h;
                if (sx >= r->stamp_mw) sx = r->stamp_mw - 1u;
                if (sy >= PFX_DATE_H) sy = PFX_DATE_H - 1u;
                uint32_t midx = sy * PFX_DATE_W + sx;
                uint32_t gm = glow[midx], cm = mask[midx];
                if (gm || cm) {
                    int32_t *lv = (k == 0u) ? &a : &b;
                    if (gm) {
                        *lv += (int32_t)((gm * 130u) >> 8);
                        cb = (cb * (256 - (int32_t)gm / 2) + 72 * ((int32_t)gm / 2)) >> 8;
                        cr = (cr * (256 - (int32_t)gm / 2) + 232 * ((int32_t)gm / 2)) >> 8;
                    }
                    if (cm) {
                        *lv = (*lv * (256 - (int32_t)cm) + 245 * (int32_t)cm) >> 8;
                        cb = (cb * (256 - (int32_t)cm) + 48 * (int32_t)cm) >> 8;
                        cr = (cr * (256 - (int32_t)cm) + 224 * (int32_t)cm) >> 8;
                    }
                    dirty = 1;
                }
            }
            if (dirty) {
                yp[x] = clamp_u8(a);
                yp[x + 1u] = clamp_u8(b);
                cp[x] = clamp_u8(cb);
                cp[x + 1u] = clamp_u8(cr);
            }
        }
    }
}

static FxResult validate_grain(FxPlatformOwner *owner, const FxPhotoFxApply *r, PhotoFxCtx *ctx)
{
    if (r->grain_ox >= PFX_TILE_W || r->grain_oy >= PFX_TILE_H || !r->grain_tile) return FX_ARGUMENT;
    if (fx_platform_module_range(owner, r->grain_tile, PFX_TILE_SIZE, 0) != FX_OK) return FX_BOUNDS;
    ctx->grain_tile = (const int8_t *)(uintptr_t)r->grain_tile;
    return FX_OK;
}

static FxResult validate_mist(FxPlatformOwner *owner, const FxPhotoFxApply *r,
                              uint32_t width, uint32_t height, PhotoFxCtx *ctx)
{
    if (r->cell_shift < 2u || r->cell_shift > 4u || !r->mist_core) return FX_ARGUMENT;
    const uint32_t cell = 1u << r->cell_shift;
    const uint32_t exp_gw = (width + cell - 1u) >> r->cell_shift;
    const uint32_t exp_gh = (height + cell - 1u) >> r->cell_shift;
    if (r->gw != exp_gw || r->gh != exp_gh || !r->gw || r->gw > PFX_MAX_GW || !r->gh || r->gh > PFX_MAX_GH)
        return FX_ARGUMENT;
    if (fx_platform_module_range(owner, r->mist_core, r->gw * r->gh, 0) != FX_OK) return FX_BOUNDS;
    ctx->mist_core = (const uint8_t *)(uintptr_t)r->mist_core;
    return FX_OK;
}

static FxResult validate_stamp(FxPlatformOwner *owner, const FxPhotoFxApply *r,
                               uint32_t width, uint32_t height,
                               const uint8_t **mask_out, const uint8_t **glow_out)
{
    if (!r->stamp_mw || r->stamp_mw > PFX_DATE_W || !r->stamp_w || !r->stamp_h ||
        r->stamp_x0 >= r->stamp_x1 || r->stamp_x1 > width ||
        r->stamp_y0 >= r->stamp_y1 || r->stamp_y1 > height ||
        !r->date_mask || !r->date_glow) return FX_ARGUMENT;
    const uint32_t rot = (r->posture == 1u || r->posture == 2u);
    const uint32_t bw = r->stamp_x1 - r->stamp_x0, bh = r->stamp_y1 - r->stamp_y0;
    if (bw > (rot ? r->stamp_h : r->stamp_w) || bh > (rot ? r->stamp_w : r->stamp_h))
        return FX_ARGUMENT;
    if (fx_platform_module_range(owner, r->date_mask, PFX_DATE_SIZE, 0) != FX_OK ||
        fx_platform_module_range(owner, r->date_glow, PFX_DATE_SIZE, 0) != FX_OK)
        return FX_BOUNDS;
    *mask_out = (const uint8_t *)(uintptr_t)r->date_mask;
    *glow_out = (const uint8_t *)(uintptr_t)r->date_glow;
    return FX_OK;
}

FxResult fx_photo_fx_apply(FxPlatformOwner *owner,
                           uint8_t *y, uint8_t *c,
                           uint32_t y_stride, uint32_t c_stride,
                           uint32_t width, uint32_t height,
                           const FxPhotoFxApply *r)
{
    if (!r || r->reserved0 || (r->flags & ~7u)) return FX_ARGUMENT;
    if (!r->flags) return FX_OK;
    if (!y || !width || (width & 1u) || width > PFX_MAX_W || !height || height > PFX_MAX_H ||
        y_stride < width) return FX_ARGUMENT;
    if ((r->flags & FX_PHOTO_FX_STAMP) && (!c || c_stride < width)) return FX_ARGUMENT;

    PhotoFxCtx ctx = {
        .flags = r->flags, .grain_ox = r->grain_ox, .grain_oy = r->grain_oy,
        .cell_shift = r->cell_shift, .gw = r->gw, .gh = r->gh,
    };
    LutPairSpan ro[2];
    uint32_t ro_n = 0u;
    FxResult err;

    if (r->flags & FX_PHOTO_FX_GRAIN) {
        if ((err = validate_grain(owner, r, &ctx)) != FX_OK) return err;
        ro[ro_n++] = (LutPairSpan){ctx.grain_tile, PFX_TILE_SIZE};
    }
    if (r->flags & FX_PHOTO_FX_MIST) {
        if ((err = validate_mist(owner, r, width, height, &ctx)) != FX_OK) return err;
        ro[ro_n++] = (LutPairSpan){ctx.mist_core, r->gw * r->gh};
    }
    const uint8_t *date_mask = 0, *date_glow = 0;
    if (r->flags & FX_PHOTO_FX_STAMP) {
        if ((err = validate_stamp(owner, r, width, height, &date_mask, &date_glow)) != FX_OK) return err;
    }

    if (r->flags & (FX_PHOTO_FX_GRAIN | FX_PHOTO_FX_MIST)) {
        LutPairJob job = {
            .ctx = &ctx, .ctx_bytes = (uint32_t)sizeof ctx, .fn = fx_y_rows,
            .y = y, .c = 0, .y_stride = y_stride, .c_stride = 0u,
            .width = width, .height = height, .min_pixels = PFX_MIN_PIX,
            .ro_count = ro_n, .on_band = 0
        };
        for (uint32_t i = 0u; i < ro_n; ++i) job.ro[i] = ro[i];
        if (!fx_lut_pair_run(&job))
            (void)fx_y_rows(&ctx, y, 0, y_stride, 0u, width, 0u, height);
    }
    if (r->flags & FX_PHOTO_FX_STAMP)
        apply_stamp_rows(r, date_mask, date_glow, y, c, y_stride, c_stride, width);
    return FX_OK;
}
