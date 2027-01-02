/* Slot 11 on Z50II C1.03. Only the ordinary primary still passes this call.
 * Service ordering, ownership of rows and lease timeouts belong to core/photo_finish.c. */
#include "services.h"
#include "firmware.h"
#include "photo_finish.h"
#include <stdatomic.h>

typedef struct {
    uint32_t format, layout;
    uint16_t y_stride, c_stride, stored_width, stored_height, width, height, left, top;
    uint64_t y, c;
} Descriptor;
_Static_assert(sizeof(Descriptor) == 40u, "finished JPEG source");

static _Atomic uint32_t in_finish;
uint32_t fx_photo_finish_place(void) { return fw_route(Z502_PHOTO_SITE, Z502_PHOTO_BEFORE); }
uint32_t fx_photo_log_place(void) { return FW_ROUTE_FAILED; }
uint32_t fx_photo_ms(void)
{
    const uint64_t rate = fw_rate() / 1000u;
    return rate ? (uint32_t)(fw_ticks() / rate) : 0u;
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
#include "port_common.h"
#include "port_state.h"
int fx_photo_wait(void) { return fw_rate() >= 1000u && fx_port_task_delay_ticks(1u) == FX_OK; }
void fx_photo_sync(void *at, uint64_t bytes) { fw_flush((uint64_t)(uintptr_t)at, bytes); }

/* Verify each 2 MiB block plus first/last 4 KiB pages before exposing either plane. */
static uint8_t *cached(uint64_t dma, uint64_t bytes)
{
    const uint64_t alias = Z502_PHOTO_ALIAS;
    const uint64_t begin = dma & ~UINT64_C(4095);
    const uint64_t end = (dma + bytes - 1u) & ~UINT64_C(4095);
    for (uint64_t p = begin;; p = end - p > UINT64_C(0x200000) ? p + UINT64_C(0x200000) : end) {
        uint64_t par, daif;
        __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1w, %2; isb; mrs %0, par_el1; msr daif, %1"
                         : "=&r"(par), "=&r"(daif) : "r"(p + alias) : "memory");
        if ((par & 1u) || par >> 56 != 0xffu || (par & UINT64_C(0xfffffffff000)) != p) return 0;
        if (p == end) return (uint8_t *)(uintptr_t)(dma + alias);
    }
}
#else
uint8_t *fx_test_cached(uint64_t dma, uint64_t bytes);
int fx_test_wait(void);
void fx_test_sync(void *memory, uint64_t bytes);
int fx_photo_wait(void) { return fx_test_wait(); }
void fx_photo_sync(void *at, uint64_t bytes) { fx_test_sync(at, bytes); }
static uint8_t *cached(uint64_t dma, uint64_t bytes) { return fx_test_cached(dma, bytes); }
#endif

/* BUFFER_EXT and BUFFER only. Never accept a span crossing a window boundary. */
static int plane(uint64_t p, uint64_t n)
{
    if ((p & 15u) || !n) return 0;
    return (p >= Z502_PHOTO_EXT && p < Z502_PHOTO_EXT_END && n <= Z502_PHOTO_EXT_END - p) ||
           (p >= Z502_PHOTO_BUFFER && p < Z502_PHOTO_BUFFER_END && n <= Z502_PHOTO_BUFFER_END - p);
}

static int read_at(uint64_t base, uint32_t offset, void *to, uint32_t bytes)
{
    if (!base || base > UINT64_MAX - offset) return 0;
    const volatile uint8_t *p = fw_view(base + offset, bytes);
    if (!p) return 0;
    for (uint32_t i = 0; i < bytes; ++i) ((uint8_t *)to)[i] = p[i];
    return 1;
}
int fx_photo_time(FxPhotoTime *out)
{
    static const uint8_t mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint64_t active = 0u;
    uint32_t sec = 0u;
    int16_t tz = 0;
    uint8_t dst = 0u;
    if (!out) return 0;
    *out = (FxPhotoTime){0};
    if (!read_at(Z502_PHOTO_RTC_ACTIVE, 0, &active, sizeof active) || !active ||
        !read_at(Z502_PHOTO_RTC_SEC, 0, &sec, sizeof sec) ||
        !read_at(Z502_PHOTO_RTC_TZ, 0, &tz, sizeof tz) ||
        !read_at(Z502_PHOTO_RTC_DST, 0, &dst, sizeof dst)) return 0;
    if (tz < -840 || tz > 840) tz = 0;
    const int64_t total = (int64_t)sec + (int64_t)tz * 60 + (dst ? 3600 : 0);
    if (total < 0 || total >= INT64_C(3155760000)) return 0;
    uint32_t days = (uint32_t)((uint64_t)total / 86400u);
    uint32_t rem = (uint32_t)((uint64_t)total % 86400u);
    uint32_t y = 2000u;
    for (; y < 2100u; ++y) {
        const uint32_t leap = (y % 4u == 0u && (y % 100u != 0u || y % 400u == 0u)) ? 1u : 0u;
        const uint32_t ydays = 365u + leap;
        if (days < ydays) break;
        days -= ydays;
    }
    if (y >= 2100u) return 0;
    const uint32_t leap = (y % 4u == 0u && (y % 100u != 0u || y % 400u == 0u)) ? 1u : 0u;
    uint32_t m = 0u;
    for (; m < 12u; ++m) {
        const uint32_t md = mdays[m] + (m == 1u ? leap : 0u);
        if (days < md) break;
        days -= md;
    }
    if (m >= 12u) return 0;
    out->year = (uint16_t)y;
    out->month = (uint8_t)(m + 1u);
    out->day = (uint8_t)(days + 1u);
    out->hour = (uint8_t)(rem / 3600u);
    out->minute = (uint8_t)((rem % 3600u) / 60u);
    out->second = (uint8_t)(rem % 60u);
    out->valid = 1u;
    out->reserved[0] = out->reserved[1] = 0u;
    return 1;
}
static uint32_t posture(void)
{
    uint8_t valid;
    uint32_t value;
    return read_at(Z502_PHOTO_VALID, 0, &valid, 1) && valid == 1u &&
           read_at(Z502_PHOTO_POSTURE, 0, &value, 4) && value <= FX_PHOTO_UPSIDE_DOWN ?
           value : FX_PHOTO_POSTURE_UNKNOWN;
}

static uint32_t picture(FxPhotoFound *f, const Descriptor *d, int strict_window)
{
    f->picture.width = d->width;
    f->picture.height = d->height;
    f->picture.posture = posture();
    if (d->format != 1u || d->layout) return FX_PHOTO_FORMAT;
    if (d->width < 320u || d->width > 6000u || d->height < 240u || d->height > 4200u ||
        ((d->left | d->width | d->y_stride | d->c_stride) & 1u) ||
        d->left + d->width > d->stored_width || d->top + d->height > d->stored_height ||
        d->stored_width > 8192u || d->stored_height > 4608u ||
        d->y_stride < d->stored_width || d->c_stride < d->stored_width ||
        d->y_stride > 16384u || d->c_stride > 16384u) return FX_PHOTO_SIZE;
    const uint64_t rows = strict_window ? (uint64_t)d->stored_height : (uint64_t)d->top + d->height;
    const uint64_t yn = (uint64_t)d->y_stride * rows;
    const uint64_t cn = (uint64_t)d->c_stride * rows;
    const int ok_mem = strict_window
        ? (plane(d->y, yn) && plane(d->c, cn))
        : (d->y && d->c && !((d->y | d->c) & 15u) && d->y < (UINT64_C(1) << 36) && d->c < (UINT64_C(1) << 36));
    if (!ok_mem || (d->y < d->c + cn && d->c < d->y + yn))
        return FX_PHOTO_MEMORY;
    uint8_t *y = cached(d->y, yn);
    uint8_t *c = y ? cached(d->c, cn) : 0;
    if (!y || !c) return FX_PHOTO_MEMORY;
    f->memory = d->y;
    f->y_stride = d->y_stride;
    f->c_stride = d->c_stride;
    f->y = y + (uint64_t)d->top * d->y_stride + d->left;
    f->c = c + (uint64_t)d->top * d->c_stride + d->left;
    return 0;
}

static int burst_mode(void)
{
    uint32_t drive, mode;
    /* Allow Single (drive 0), Self-timer (drive 2), and CL single taps (drive 1, mode <= 1).
     * Skip high-speed continuous modes (CH / CH+ / C15 / C30: drive 1, mode >= 2) and unknown
     * or unreadable release state; sustained CL streaks are still capped by core STREAK_MS. */
    return !read_at(Z502_PHOTO_DRIVE, 0, &drive, 4) || drive > 2u ||
           (drive == 1u && (!read_at(Z502_PHOTO_MODE, 0, &mode, 4) || mode >= 2u));
}

static void primary(uint64_t ctx, uint64_t tail)
{
    FxPhotoFound f = {.picture = {.step = 0u, .posture = FX_PHOTO_POSTURE_UNKNOWN},
                      .pass = FX_PHOTO_FIRST};
    if (burst_mode()) {
        uint64_t main = 0u;
        if (!(ctx & 7u)) (void)read_at(ctx, 0x480u, &main, 8u);
        f.photo = main;
        f.burst = 1u;
    } else {
        uint64_t main, status, desc;
        uint8_t done;
        Descriptor d;
        f.picture.refused = FX_PHOTO_MEMORY;
        if (!(ctx & 7u) && read_at(ctx, 0x4a0, &status, 8) && read_at(status, 0x18, &done, 1)) {
            if (done) return; /* stock marks a completed main image here */
            if (read_at(ctx, 0x480, &main, 8) && main && main <= UINT64_MAX - 0x30u &&
                tail > 0x18u && !(tail & 7u) && read_at(tail - 0x18u, 0, &desc, 8) &&
                desc == main + 0x30u && !(desc & 3u) && read_at(desc, 0, &d, sizeof d)) {
                f.photo = main;
                f.picture.refused = picture(&f, &d, 1);
            }
        }
    }
    fx_photo_finished(&f);
}

extern int fx_z63_port_master_on(void);

/* No firmware reads without a subscriber. A second photo task never queues behind a lease. */
void fx_z502_photo_finished(uint64_t ctx, uint32_t type, uint32_t variant, uint64_t unused, uint64_t tail)
{
    (void)unused;
    if (!fx_z63_port_master_on() || !fx_photo_finish_wanted() || type || variant ||
        atomic_exchange(&in_finish, 1u)) return;
    primary(ctx, tail);
    atomic_store(&in_finish, 0u);
}

/* Playback preview/medium/small JPEG paths routed through z50ii_color_lut.c.
 * Serialized with primary() via core picture_lock; FX_PHOTO_AGAIN skips lut_preview when it
 * falls back to the already-processed main YUV buffer. */
void fx_z502_photo_finish_encoded(uint32_t path, uint64_t ctx, const void *params);
void fx_z502_photo_finish_encoded(uint32_t path, uint64_t ctx, const void *params)
{
    if (!fx_z63_port_master_on() || !fx_photo_finish_wanted() || !params || burst_mode()) return;
    uint64_t at = 0u, main = 0u;
    Descriptor d;
    if (!read_at((uint64_t)(uintptr_t)params, 8u, &at, 8u) || !at || (at & 3u) ||
        !read_at(at, 0u, &d, sizeof d)) return;
    if (ctx && !(ctx & 7u)) (void)read_at(ctx, 0x480u, &main, 8u);
    FxPhotoFound f = {
        .picture = {.step = path, .posture = FX_PHOTO_POSTURE_UNKNOWN},
        .photo = main ? main : ctx,
        .pass = FX_PHOTO_AGAIN,
    };
    if (picture(&f, &d, 0)) return;
    fx_photo_finished(&f);
}

const FxZ63ModuleService fx_z63_photo_finish_service = {.stop = fx_photo_finish_stop_all, .shared = fx_photo_finish};
