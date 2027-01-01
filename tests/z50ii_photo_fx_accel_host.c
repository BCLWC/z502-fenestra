#if defined(_MSC_VER) || defined(_WIN32)
#define _CRT_SECURE_NO_WARNINGS
#endif
#if defined(LUT_THREADS) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fenestra_resources.h"
#include "lut_pair.h"
#include "photo_fx_accel.h"

/* Stubs required by core/lut_pair.c and core/photo_fx_accel.c */
enum { NORMAL, NOBODY, OTHER_MEMORY, WRONG };
static _Atomic uint32_t how;
static _Thread_local int is_helper;
static LutPairRoom room_mem;
static uint32_t allow_min_addr_check;
static uintptr_t allowed_lo, allowed_hi;

FxResult fx_platform_module_range(FxPlatformOwner *owner, uint64_t addr, uint32_t bytes, uint32_t writable)
{
    (void)owner; (void)writable;
    if (!allow_min_addr_check) return FX_OK;
    if (!bytes || addr < allowed_lo || addr > allowed_hi || bytes > allowed_hi - addr)
        return FX_BOUNDS;
    return FX_OK;
}

uint32_t fx_lut_pair_core(void) { return is_helper ? 2u : 1u; }
uint64_t fx_lut_pair_shared(const void *at, uint64_t bytes)
{
    if (atomic_load(&how) == OTHER_MEMORY && is_helper) return 0u;
    return (uint64_t)(uintptr_t)at ^ bytes ^ 0x55aa55aa55aa55aaULL;
}

#ifdef LUT_THREADS
#include <pthread.h>
#include <sched.h>
#include <time.h>
static void sleep_us(uint32_t us) {
    struct timespec t = {.tv_sec = us / 1000000u, .tv_nsec = (long)(us % 1000000u) * 1000L};
    nanosleep(&t, 0);
}
uint32_t fx_color_lut_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u);
}
int fx_color_lut_wait(void) { sleep_us(1000u); return 1; }
void fx_lut_pair_pause(void) { sched_yield(); }
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static uint32_t rung;
static _Atomic uint32_t heard_all;
void fx_lut_pair_wake(void) {
    if (atomic_load(&how) == NOBODY) return;
    pthread_mutex_lock(&mu); ++rung; pthread_cond_signal(&cv); pthread_mutex_unlock(&mu);
}
static void *worker(void *arg) {
    (void)arg;
    is_helper = 1;
    for (uint32_t h = 0u;;) {
        pthread_mutex_lock(&mu);
        while (rung == h) pthread_cond_wait(&cv, &mu);
        h = rung;
        pthread_mutex_unlock(&mu);
        fx_lut_pair_help();
        atomic_store(&heard_all, h);
    }
    return 0;
}
static void wait_worker(void) {
    pthread_mutex_lock(&mu); uint32_t r = rung; pthread_mutex_unlock(&mu);
    while (atomic_load(&heard_all) != r) sleep_us(100u);
}
#else
static uint32_t fake_us;
uint32_t fx_color_lut_us(void) { return fake_us += 10u; }
int fx_color_lut_wait(void) { return 0; }
void fx_lut_pair_pause(void) {}
void fx_lut_pair_wake(void) {
    if (atomic_load(&how) == NOBODY) return;
    is_helper = 1;
    fx_lut_pair_help();
    is_helper = 0;
}
static void wait_worker(void) {}
#endif

/* Clean scalar reference mirroring plugins/photofx/photofx_dsp.h */
static uint8_t ref_clamp(int32_t v) { return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }
static int32_t ref_asr(int32_t v, uint32_t s) {
    return v >= 0 ? (v >> s) : -(((-v - 1) >> s) + 1);
}
static uint8_t ref_grain_px(uint32_t yv, int32_t g) {
    int32_t out;
    if ((uint32_t)(yv - 32u) <= 191u) out = (int32_t)yv + g;
    else {
        uint32_t t = (yv < 32u) ? (yv << 1) : ((255u - yv) << 1);
        out = (int32_t)yv + ref_asr(g * (int32_t)t + 32, 6u);
    }
    return ref_clamp(out);
}
static void ref_apply(uint8_t *y, uint8_t *c, uint32_t ys, uint32_t cs,
                      uint32_t w, uint32_t h, const FxPhotoFxApply *r,
                      const int8_t *tile, const uint8_t *mist,
                      const uint8_t *mask, const uint8_t *glow)
{
    for (uint32_t row = 0u; row < h; ++row) {
        uint8_t *yp = y + (size_t)row * ys;
        if (r->flags & FX_PHOTO_FX_MIST) {
            uint8_t diff[376];
            uint32_t shift = r->cell_shift, cell = 1u << shift, half = cell >> 1;
            uint32_t y_pos = (row << 8) >> shift;
            uint32_t ry = y_pos > 128u ? y_pos - 128u : 0u;
            uint32_t gy0 = ry >> 8; if (gy0 >= r->gh) gy0 = r->gh - 1u;
            uint32_t gy1 = gy0 + 1u < r->gh ? gy0 + 1u : r->gh - 1u;
            uint32_t wy = ry & 255u, iwy = 256u - wy;
            for (uint32_t gx = 0u; gx < r->gw; ++gx)
                diff[gx] = (uint8_t)(((uint32_t)mist[gy0 * r->gw + gx] * iwy +
                                      (uint32_t)mist[gy1 * r->gw + gx] * wy + 128u) >> 8);
            diff[r->gw] = diff[r->gw - 1u];
            uint32_t x = 0u, left = half < w ? half : w;
            for (; x < left; ++x) yp[x] = (uint8_t)(yp[x] + ((diff[0] * (255u - yp[x]) + 128u) >> 8));
            for (uint32_t bx = 0u; bx < r->gw && x < w; ++bx) {
                uint32_t seg = x + cell > w ? w - x : cell;
                int32_t wa_q = (int32_t)diff[bx] << shift;
                int32_t step = (int32_t)diff[bx + 1u] - (int32_t)diff[bx];
                for (uint32_t k = 0u; k < seg; ++k) {
                    uint32_t wa = (uint32_t)((wa_q + (int32_t)half) >> shift);
                    if (wa) yp[x + k] = (uint8_t)(yp[x + k] + ((wa * (255u - yp[x + k]) + 128u) >> 8));
                    wa_q += step;
                }
                x += seg;
            }
        }
        if (r->flags & FX_PHOTO_FX_GRAIN) {
            uint32_t gy = row + r->grain_oy;
            const int8_t *trow = tile + (uint32_t)(gy & 255u) * 512u;
            uint32_t tx = (r->grain_ox + ((gy >> 8) * 192u)) & 511u;
            for (uint32_t x = 0u; x < w; ++x)
                yp[x] = ref_grain_px(yp[x], trow[(tx + x) & 511u]);
        }
        if ((r->flags & FX_PHOTO_FX_STAMP) && row >= r->stamp_y0 && row < r->stamp_y1) {
            uint8_t *cp = c + (size_t)row * cs;
            uint32_t x0 = r->stamp_x0 & ~1u, x1 = (r->stamp_x1 + 1u) & ~1u;
            if (x1 > w) x1 = w;
            uint32_t dy = row - r->stamp_y0;
            for (uint32_t x = x0; x < x1; x += 2u) {
                int32_t a = yp[x], b = yp[x + 1u], cb = cp[x], cr = cp[x + 1u];
                int dirty = 0;
                for (uint32_t k = 0u; k < 2u; ++k) {
                    uint32_t px = x + k;
                    if (px < r->stamp_x0 || px >= r->stamp_x1) continue;
                    uint32_t dx = px - r->stamp_x0, u, v;
                    if (r->posture == 0u || r->posture >= 4u) { u = dx; v = dy; }
                    else if (r->posture == 1u) { u = dy; v = (r->stamp_h - 1u) - dx; }
                    else if (r->posture == 2u) { u = (r->stamp_w - 1u) - dy; v = dx; }
                    else { u = (r->stamp_w - 1u) - dx; v = (r->stamp_h - 1u) - dy; }
                    uint32_t sx = (u * r->stamp_mw) / r->stamp_w;
                    uint32_t sy = (v * 36u) / r->stamp_h;
                    if (sx >= r->stamp_mw) sx = r->stamp_mw - 1u;
                    if (sy >= 36u) sy = 35u;
                    uint32_t gm = glow[sy * 240u + sx], cm = mask[sy * 240u + sx];
                    if (gm || cm) {
                        int32_t *lv = k ? &b : &a;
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
                if (dirty) { yp[x] = ref_clamp(a); yp[x + 1u] = ref_clamp(b); cp[x] = ref_clamp(cb); cp[x + 1u] = ref_clamp(cr); }
            }
        }
    }
}

static uint32_t rng = 0x12345678u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static void test_swar_exhaustive(void)
{
    static int8_t tile[512 * 256];
    for (int g = -128; g <= 127; ++g)
        for (uint32_t yv = 0u; yv < 256u; ++yv) {
            uint32_t idx = (uint32_t)(g + 128) * 512u + yv;
            tile[idx] = (int8_t)g;
        }
    uint8_t got[256], ref[256];
    for (int g = -128; g <= 127; ++g) {
        uint32_t row = (uint32_t)(g + 128);
        for (uint32_t yv = 0u; yv < 256u; ++yv) got[yv] = ref[yv] = (uint8_t)yv;
        FxPhotoFxApply req = {
            .flags = FX_PHOTO_FX_GRAIN, .grain_ox = 0u, .grain_oy = row,
            .grain_tile = (uintptr_t)tile
        };
        for (uint32_t yv = 0u; yv < 256u; ++yv) tile[row * 512u + yv] = (int8_t)g;
        assert(fx_photo_fx_apply(0, got, 0, 256u, 0u, 256u, 1u, &req) == FX_OK);
        ref_apply(ref, 0, 256u, 0u, 256u, 1u, &req, tile, 0, 0, 0);
        assert(memcmp(got, ref, 256u) == 0);
    }
    /* Also test exact 8-byte SWAR lane mixing [-32..+31] and [32..223] with twist wrap */
    for (uint32_t yv = 0u; yv < 256u; ++yv)
        for (uint32_t x = 0u; x < 512u; ++x)
            tile[yv * 512u + x] = (int8_t)((int32_t)(rnd() % 64u) - 32);
    uint8_t row_got[600], row_ref[600];
    for (uint32_t i = 0u; i < 600u; ++i) row_got[i] = row_ref[i] = (uint8_t)(32u + (i % 192u));
    FxPhotoFxApply req = { .flags = FX_PHOTO_FX_GRAIN, .grain_ox = 507u, .grain_oy = 255u, .grain_tile = (uintptr_t)tile };
    assert(fx_photo_fx_apply(0, row_got, 0, 600u, 0u, 600u, 1u, &req) == FX_OK);
    ref_apply(row_ref, 0, 600u, 0u, 600u, 1u, &req, tile, 0, 0, 0);
    assert(memcmp(row_got, row_ref, 600u) == 0);
}

static void test_full_frames(void)
{
    static int8_t tile[512 * 256];
    static uint8_t mist[375 * 263], mask[240 * 36], glow[240 * 36];
    for (uint32_t i = 0u; i < sizeof tile; ++i) tile[i] = (int8_t)((int32_t)(rnd() % 90u) - 45);
    for (uint32_t i = 0u; i < sizeof mist; ++i) mist[i] = (i % 7u == 0u) ? (uint8_t)(rnd() & 255u) : 0u;
    for (uint32_t i = 0u; i < sizeof mask; ++i) { mask[i] = (i % 5u == 0u) ? 200u : 0u; glow[i] = (i % 3u == 0u) ? 90u : 0u; }

    const uint32_t w = 1280u, h = 900u, ys = 1312u, cs = 1312u; /* > 1,000,000 px so Core 1 engages */
    const size_t y_bytes = (size_t)ys * h, c_bytes = (size_t)cs * h;
    uint8_t *y_ref = malloc(y_bytes), *c_ref = malloc(c_bytes);
    uint8_t *y_got = malloc(y_bytes), *c_got = malloc(c_bytes);
    assert(y_ref && c_ref && y_got && c_got);
    for (size_t i = 0u; i < y_bytes; ++i) y_ref[i] = (uint8_t)(rnd() & 255u);
    for (size_t i = 0u; i < c_bytes; ++i) c_ref[i] = (uint8_t)(rnd() & 255u);

    const uint32_t modes[] = { LUT_PAIR_OFF, LUT_PAIR_ON, LUT_PAIR_CHECK };
    for (uint32_t mi = 0u; mi < 3u; ++mi) {
        fx_lut_pair_mode_set(modes[mi]);
        for (uint32_t posture = 0u; posture < 4u; ++posture) {
            uint32_t bw = (posture == 1u || posture == 2u) ? 40u : 180u;
            uint32_t bh = (posture == 1u || posture == 2u) ? 180u : 40u;
            FxPhotoFxApply r = {
                .flags = FX_PHOTO_FX_GRAIN | FX_PHOTO_FX_MIST | FX_PHOTO_FX_STAMP,
                .grain_ox = 17u, .grain_oy = 250u,
                .cell_shift = 4u, .gw = (w + 15u) >> 4, .gh = (h + 15u) >> 4,
                .posture = posture, .stamp_mw = 180u, .stamp_w = 180u, .stamp_h = 40u,
                .stamp_x0 = 100u, .stamp_y0 = 700u, .stamp_x1 = 100u + bw, .stamp_y1 = 700u + bh,
                .grain_tile = (uintptr_t)tile, .mist_core = (uintptr_t)mist,
                .date_mask = (uintptr_t)mask, .date_glow = (uintptr_t)glow,
            };
            memcpy(y_got, y_ref, y_bytes);
            memcpy(c_got, c_ref, c_bytes);
            uint8_t *y_exp = malloc(y_bytes), *c_exp = malloc(c_bytes);
            assert(y_exp && c_exp);
            memcpy(y_exp, y_ref, y_bytes);
            memcpy(c_exp, c_ref, c_bytes);
            ref_apply(y_exp, c_exp, ys, cs, w, h, &r, tile, mist, mask, glow);
            assert(fx_photo_fx_apply(0, y_got, c_got, ys, cs, w, h, &r) == FX_OK);
            wait_worker();
            assert(memcmp(y_got, y_exp, y_bytes) == 0);
            assert(memcmp(c_got, c_exp, c_bytes) == 0);
            free(y_exp);
            free(c_exp);
        }
    }

    /* Validation bounds check */
    allow_min_addr_check = 1u;
    allowed_lo = (uintptr_t)tile;
    allowed_hi = (uintptr_t)tile + sizeof tile;
    FxPhotoFxApply bad = { .flags = FX_PHOTO_FX_GRAIN, .grain_tile = (uintptr_t)tile + 16u };
    assert(fx_photo_fx_apply(0, y_got, c_got, ys, cs, w, h, &bad) == FX_BOUNDS);
    bad = (FxPhotoFxApply){ .flags = FX_PHOTO_FX_GRAIN, .grain_ox = 512u, .grain_tile = (uintptr_t)tile };
    assert(fx_photo_fx_apply(0, y_got, c_got, ys, cs, w, h, &bad) == FX_ARGUMENT);
    bad = (FxPhotoFxApply){ .flags = 8u };
    assert(fx_photo_fx_apply(0, y_got, c_got, ys, cs, w, h, &bad) == FX_ARGUMENT);
    allow_min_addr_check = 0u;

    /* Fallback paths: NOBODY & OTHER_MEMORY still produce bit-exact output */
    fx_lut_pair_mode_set(LUT_PAIR_ON);
    FxPhotoFxApply gm = {
        .flags = FX_PHOTO_FX_GRAIN | FX_PHOTO_FX_MIST,
        .grain_ox = 33u, .grain_oy = 44u, .cell_shift = 4u,
        .gw = (w + 15u) >> 4, .gh = (h + 15u) >> 4,
        .grain_tile = (uintptr_t)tile, .mist_core = (uintptr_t)mist
    };
    uint8_t *y_exp = malloc(y_bytes);
    assert(y_exp);
    memcpy(y_exp, y_ref, y_bytes);
    ref_apply(y_exp, 0, ys, 0u, w, h, &gm, tile, mist, 0, 0);
    const uint32_t fault_modes[] = { NOBODY, OTHER_MEMORY };
    for (uint32_t fi = 0u; fi < 2u; ++fi) {
        how = fault_modes[fi];
        memcpy(y_got, y_ref, y_bytes);
        assert(fx_photo_fx_apply(0, y_got, 0, ys, 0u, w, h, &gm) == FX_OK);
        wait_worker();
        assert(memcmp(y_got, y_exp, y_bytes) == 0);
    }
    how = NORMAL;

    free(y_exp);
    free(y_ref); free(c_ref); free(y_got); free(c_got);
}

int main(void)
{
#ifdef LUT_THREADS
    pthread_t th;
    assert(!pthread_create(&th, 0, worker, 0));
    pthread_detach(th);
#endif
    fx_lut_pair_ready(&room_mem);
    test_swar_exhaustive();
    test_full_frames();
    LutPairCount n;
    uint32_t total_entries = fx_lut_pair_entries(&n);
    assert(total_entries > 0u && n.wrong == 0u);
    printf("z50ii_photo_fx_accel_host PASS (entries=%u both=%u helped=%u back=%u checked=%u wrong=%u)\n",
           total_entries, n.both, n.helped, n.back, n.checked, n.wrong);
    return 0;
}
