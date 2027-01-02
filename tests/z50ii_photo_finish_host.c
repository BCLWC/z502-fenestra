/* Slot 11 on a PC. The real dispatcher, Z50II adapter and core run together.
 * Only camera memory, task waits, the clock and module permissions are simulated. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "services.h"
#include "photo_finish.h"

#define SVC(name) const FxZ63ModuleService fx_##name##_service = {0}
SVC(z63_language); SVC(z63_grid); SVC(z63_power_status); SVC(z63_orientation);
SVC(z63_highlight); SVC(z63_module_memory); SVC(z502_wav_shutter);
SVC(z502_color_lut); SVC(z63_h265_rate); SVC(z502_raw_precapture);
SVC(z502_af_models); SVC(z502_rec_beep); SVC(z63_display_scene); SVC(z502_imenu_row); SVC(z502_gyro); SVC(z502_shutter_count); SVC(z502_iso_double); SVC(z502_face_dpad); SVC(z502_spaf); SVC(z502_lens_info);
void fx_z63_grid_tick(void) {}
void fx_z502_wav_shutter_tick(void) {}
void fx_lut_live_tick(void) {}
void fx_z502_h265_tick(void) {}
void fx_z502_raw_precapture_tick(void) {}
void fx_z502_af_models_tick(void) {}
void fx_z502_rec_beep_tick(void) {}
void fx_z502_imenu_row_tick(void) {}
void fx_z502_gyro_tick(void) {}
void fx_z502_spaf_tick(void) {}
void fx_z502_lens_info_tick(void) {}
void fx_z63_display_scene_stop_all(void) {}
int fx_z63_port_master_on(void) { return 1; }
void fx_z502_photo_finished(uint64_t, uint32_t, uint32_t, uint64_t, uint64_t);
void fx_z502_photo_finish_encoded(uint32_t, uint64_t, const void *);

enum { CTX = 0x10000, TAIL = 0x20000, MAIN = 0x30000, STATUS = 0x40000,
       PREVIEW_DESC = 0x50000, PARAMS_ADDR = 0x60000,
       W = 320, H = 240, LEFT = 6, TOP = 3, YS = 336, CS = 352, STORED_H = 248 };
typedef struct {
    uint32_t format, layout;
    uint16_t ys, cs, stored_w, stored_h, width, height, left, top;
    uint64_t y, c;
} Source;

static const Source valid = {1, 0, YS, CS, 330, STORED_H, W, H, LEFT, TOP,
                             UINT64_C(0x850000000), UINT64_C(0x851000000)};
static Source src, prev_src;
static uint64_t main_ptr = MAIN, stat_ptr = STATUS, desc = MAIN + 0x30, prev_desc = PREVIEW_DESC, blocked, uncached;
static uint32_t branch = Z502_PHOTO_BEFORE, drive, mode, posture, rtc_sec, expected_step;
static uint64_t rtc_active;
static int16_t rtc_tz;
static uint8_t done, known = 1, rtc_dst;
static uint8_t y[YS * STORED_H], c[CS * STORED_H], prev_y[YS * STORED_H], prev_c[CS * STORED_H], my_y[2 * W], my_c[2 * W];
static uint32_t reads, maps, syncs, waits, rights[2];
static uint64_t ms = 10000;
uint64_t fx_test_ticks(void) { return ms * 24000u; }
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes)
{
    ++reads;
    if (at == blocked) return NULL;
#define VIEW(address, item) if (at == (address) && bytes == sizeof(item)) return (const uint8_t *)&(item)
    VIEW(Z502_PHOTO_SITE, branch);
    VIEW(Z502_PHOTO_DRIVE, drive);
    VIEW(Z502_PHOTO_MODE, mode);
    VIEW(Z502_PHOTO_VALID, known);
    VIEW(Z502_PHOTO_POSTURE, posture);
    VIEW(Z502_PHOTO_RTC_ACTIVE, rtc_active);
    VIEW(Z502_PHOTO_RTC_SEC, rtc_sec);
    VIEW(Z502_PHOTO_RTC_TZ, rtc_tz);
    VIEW(Z502_PHOTO_RTC_DST, rtc_dst);
    VIEW(CTX + 0x480, main_ptr);
    VIEW(CTX + 0x4a0, stat_ptr);
    VIEW(STATUS + 0x18, done);
    VIEW(TAIL - 0x18, desc);
    VIEW(MAIN + 0x30, src);
    VIEW(PARAMS_ADDR + 8, prev_desc);
    VIEW(PREVIEW_DESC, prev_src);
#undef VIEW
    return NULL;
}
uint8_t *fx_test_cached(uint64_t dma, uint64_t bytes)
{
    ++maps;
    if (dma == uncached) return NULL;
    if (dma == src.y && (bytes == sizeof y || bytes == (uint64_t)YS * (TOP + H))) return y;
    if (dma == src.c && (bytes == sizeof c || bytes == (uint64_t)CS * (TOP + H))) return c;
    if (dma == prev_src.y && bytes == (uint64_t)prev_src.ys * (prev_src.top + prev_src.height)) return prev_y;
    if (dma == prev_src.c && bytes == (uint64_t)prev_src.cs * (prev_src.top + prev_src.height)) return prev_c;
    return NULL;
}
void fx_test_sync(void *memory, uint64_t bytes)
{
    /* The flushed span starts at the crop, not at the start of the allocation. */
    const uint8_t *ey = expected_step ? prev_y + prev_src.top * prev_src.ys + prev_src.left : y + TOP * YS + LEFT;
    const uint8_t *ec = expected_step ? prev_c + prev_src.top * prev_src.cs + prev_src.left : c + TOP * CS + LEFT;
    const uint64_t eyn = expected_step ? (uint64_t)prev_src.ys * (prev_src.height - 1u) + prev_src.width : YS * (H - 1) + W;
    const uint64_t ecn = expected_step ? (uint64_t)prev_src.cs * (prev_src.height - 1u) + prev_src.width : CS * (H - 1) + W;
    if (syncs++ & 1u) {
        assert(memory == ec && bytes == ecn);
    } else {
        assert(memory == ey && bytes == eyn);
    }
}

#ifdef Z502_LUT_PAIR
/* the second core, as this service sees it. `left_after`: how often it is asked until the helper is out */
#include "lut_pair.h"
static uint32_t late, asked, left_after;
void fx_z502_lut_pair_tick(void);
void fx_z502_lut_pair_tick(void) {}
int fx_lut_pair_run(const LutPairJob *job) { (void)job; return 0; }
int fx_lut_pair_leave(void) { if (left_after && !--left_after) late = 0; return !late; }
int fx_lut_pair_run_left(void) { ++asked; return !late || asked == 1u; }
#endif

static FxPlatformOwner owner;
FxResult fx_platform_module_range(FxPlatformOwner *o, uint64_t at, uint32_t n, uint32_t write)
{
    assert(o == &owner && write < 2u);
    ++rights[write];
    return (at == (uintptr_t)my_y || at == (uintptr_t)my_c) && n <= 2u * W ? FX_OK : FX_BOUNDS;
}

enum { FILM = 1, LENS = 2 };
static FxServiceReply reply;
static uint64_t cookie[3];
static FxResult invoke(uint32_t id, uint32_t op, uint32_t what, const void *data, uint32_t n)
{
    FxNamedBinding b = {.bytes = 11u};
    FxServiceRequest q = {.bytes = n};
    q.arg[2] = what;
    assert(n <= sizeof q.data);
    if (n) memcpy(q.data, data, n);
    memset(&reply, 0, sizeof reply);
    return fx_z63_module_service_resource(NULL, op, &b, &owner, id, &cookie[id], &q, &reply);
}
#define LINK(id, op) invoke(id, FX_RESOURCE_##op, 0, NULL, 0)
#define CALL(id, what, obj) invoke(id, FX_RESOURCE_CALL, FX_PHOTO_##what, &(obj), sizeof(obj))
#define POLL(id) invoke(id, FX_RESOURCE_CALL, FX_PHOTO_TAKE, NULL, 0)
static void subscribe(uint32_t id)
{
    FxPhotoRegister reg = {.order = id == FILM ? FX_PHOTO_ORDER_FILM : FX_PHOTO_ORDER_LENS};
    assert(CALL(id, REGISTER, reg) == FX_OK && reply.value[0] == FX_PHOTO_LIMIT_MIN_MS);
    assert(POLL(id) == FX_EMPTY && fx_photo_finish_wanted());
}
static FxPhotoPicture take(uint32_t id)
{
    FxPhotoPicture pic;
    assert(POLL(id) == FX_OK && reply.bytes == sizeof pic);
    memcpy(&pic, reply.data, sizeof pic);
    assert(pic.sequence && pic.step == expected_step && !pic.format);
    assert(!(pic.reserved[0] | pic.reserved[1] | pic.reserved[2]));
    return pic;
}
static void capture(void) { fx_z502_photo_finished(CTX, 0, 0, 123, TAIL); }

/* Exercise non-contiguous reads and writes. A bad second plane must leave the
 * first untouched. Both the camera and module have guards around valid rows. */
static void copy_checks(uint32_t id, uint32_t lease)
{
    FxPhotoRows r = {.lease = lease, .first = 1, .rows = 2, .every = H - 2, .stride = W,
                     .y = (uintptr_t)my_y, .c = (uintptr_t)my_c};
    assert(CALL(id, READ, r) == FX_OK && rights[1] == 2 && !rights[0]);
    assert(my_y[0] == 19 && my_y[2 * W - 1] == 23 && my_c[W] == 31 && my_c[W - 1] == 37);
    FxPhotoRows bad = r;
    bad.rows = 0;
    assert(CALL(id, READ, bad) == FX_ARGUMENT);
    bad.rows = FX_PHOTO_ROWS_MAX + 1;
    assert(CALL(id, READ, bad) == FX_ARGUMENT);
    bad = r; --bad.stride;
    assert(CALL(id, READ, bad) == FX_ARGUMENT);
    bad = r; ++bad.every;
    assert(CALL(id, READ, bad) == FX_BOUNDS);
    bad = r; bad.first = UINT32_MAX;
    assert(CALL(id, WRITE, bad) == FX_BOUNDS);
    bad = r; ++bad.lease;
    assert(CALL(id, WRITE, bad) == FX_STALE);
    memset(my_y, 61, sizeof my_y);
    memset(my_c, 73, sizeof my_c);
    bad = r; bad.c = (uintptr_t)c;
    assert(CALL(id, WRITE, bad) == FX_BOUNDS && y[(TOP + 1) * YS + LEFT] == 19);
    assert(CALL(id, READ, bad) == FX_BOUNDS && my_y[0] == 61);
    assert(CALL(id, WRITE, r) == FX_OK && rights[0] == 4);
}

enum Action { OBSERVE, BOTH, SKIP_TAKE, SKIP_DONE, NO_WAIT, REMOVE, LEND };
static enum Action action;
static uint32_t expected_posture, lease, sequence;

/* One simulated worker turn at each task delay. Clock jumps make timeouts
 * deterministic without requiring threads or sleeping on the host. */
int fx_test_wait(void)
{
    ++waits;
    assert(waits <= 2 && syncs == 2);
    if (action == NO_WAIT) return 0;
    if (action == SKIP_TAKE) { ms += FX_PHOTO_TAKE_MS; return 1; }
    uint32_t id = action == BOTH && waits == 1 ? LENS : FILM;
    FxPhotoPicture p = take(id);
    assert(!p.refused && p.lease && p.lease != lease && p.width == W && p.height == H);
    assert(p.posture == expected_posture && take(id).lease == p.lease);
    lease = p.lease;
    if (action == SKIP_DONE) { ms += FX_PHOTO_LIMIT_MIN_MS; return 1; }
    if (action == REMOVE) { assert(LINK(id, DETACH) == FX_OK && !cookie[id]); return 1; }
#ifdef Z502_LUT_PAIR
    if (action == LEND) {
        const FxPhotoFxApply fx = {.lease = lease};
        asked = 0; late = 1; left_after = 3;                 /* it was free before the call, and is late after it */
        assert(CALL(id, APPLY_FX, fx) == FX_OK && asked == 2);
    }
#endif
    if (id == LENS) {
        assert(!p.flags && POLL(FILM) == FX_EMPTY);
        sequence = p.sequence;
        uint32_t before = reads;
        capture();
        assert(before == reads && waits == 1 && take(id).lease == lease);
        copy_checks(id, lease);
    } else if (action == BOTH) {
        assert(p.flags == FX_PHOTO_CHANGED && p.sequence == sequence);
        FxPhotoRows r = {.lease = lease, .first = H - 1, .rows = 1, .every = 1, .stride = W,
                         .y = (uintptr_t)my_y};
        my_y[0] = 0;
        assert(CALL(id, READ, r) == FX_OK && my_y[0] == 61);
    } else assert(!p.flags);
    FxPhotoDone finish = {.lease = lease, .changed = id == LENS};
    assert(CALL(id, DONE, finish) == FX_OK && CALL(id, DONE, finish) == FX_STALE);
    ++ms;
    return 1;
}

static void reset_counts(void)
{
    reads = maps = syncs = waits = rights[0] = rights[1] = 0;
    ms += 1000;
}
static void run(enum Action requested)
{
    reset_counts();
    action = requested;
    capture();
    assert(maps == 2 && waits == (requested == BOTH ? 2u : 1u));
    assert(syncs == (requested == BOTH ? 4u : 2u));
}
static void lease_checks(void)
{
    memset(y, 16, sizeof y);
    memset(c, 128, sizeof c);
    y[(TOP + 1) * YS + LEFT] = 19;
    y[(TOP + H - 1) * YS + LEFT + W - 1] = 23;
    c[(TOP + H - 1) * CS + LEFT] = 31;
    c[(TOP + 1) * CS + LEFT + W - 1] = 37;
    assert(LINK(LENS, ATTACH) == FX_OK);
    subscribe(LENS);
    run(BOTH);
    for (unsigned row = 0; row < STORED_H; ++row) {
        for (unsigned x = 0; x < CS; ++x) {
            int touched = (row == TOP + 1 || row == TOP + H - 1) && x >= LEFT && x < LEFT + W;
            if (x < YS) assert(y[row * YS + x] == (touched ? 61 : 16));
            assert(c[row * CS + x] == (touched ? 73 : 128));
        }
    }
    assert(LINK(LENS, PANIC) == FX_OK && POLL(LENS) == FX_STALE);
    for (uint32_t i = 0; i < 4; ++i) {
        expected_posture = posture = i;
        run(OBSERVE);
    }
    expected_posture = FX_PHOTO_POSTURE_UNKNOWN;
    posture = 4; run(OBSERVE);
    posture = 1; known = 0; run(OBSERVE);
    known = 1; blocked = Z502_PHOTO_POSTURE; run(OBSERVE);
    blocked = Z502_PHOTO_VALID; run(OBSERVE);
    blocked = 0; expected_posture = posture = 0;
    src.y = UINT64_C(0xa07400000);
    src.c = UINT64_C(0xa40000000) - sizeof c;
    run(OBSERVE);
    src = valid;
    run(SKIP_TAKE);
    assert(!fx_photo_finish_wanted() && POLL(FILM) == FX_STATE);
    subscribe(FILM);
    run(SKIP_DONE);
    FxPhotoDone finish = {.lease = lease};
    assert(!fx_photo_finish_wanted() && CALL(FILM, DONE, finish) == FX_STALE);
    subscribe(FILM);
    run(NO_WAIT);
    assert(!fx_photo_finish_wanted() && POLL(FILM) == FX_STATE);
    subscribe(FILM);
    run(REMOVE);
    assert(!fx_photo_finish_wanted() && POLL(FILM) == FX_STALE);
    assert(LINK(FILM, ATTACH) == FX_OK);
    subscribe(FILM);
#ifdef Z502_LUT_PAIR
    /* the second core still reads the module's tables: BUSY until it is out, and only for this module */
    run(LEND);
    assert(LINK(LENS, ATTACH) == FX_OK && LINK(LENS, DETACH) == FX_OK && !cookie[LENS]);
    assert(late && LINK(FILM, DETACH) == FX_BUSY && cookie[FILM] == FILM && !fx_photo_finish_wanted());
    assert(LINK(FILM, DETACH) == FX_BUSY && cookie[FILM] == FILM);
    assert(LINK(FILM, DETACH) == FX_OK && !cookie[FILM] && !late);
    assert(LINK(FILM, ATTACH) == FX_OK);
    subscribe(FILM);
    run(LEND);
    assert(LINK(FILM, PANIC) == FX_OK && !cookie[FILM]);    /* its memory stays in any case */
    late = 0;
    assert(LINK(FILM, ATTACH) == FX_OK);
    subscribe(FILM);
#endif
    run(OBSERVE);
}

static void refused(uint32_t reason, uint32_t cached_planes)
{
    reset_counts();
    capture();
    assert(!waits && !syncs && maps == cached_planes);
    FxPhotoPicture p = take(FILM);
    assert(!p.lease && p.refused == reason && POLL(FILM) == FX_EMPTY);
}
static void metadata_checks(void)
{
    reset_counts();
    fx_z502_photo_finished(CTX, 1, 0, 0, TAIL);
    fx_z502_photo_finished(CTX, 0, 1, 0, TAIL);
    assert(!reads && POLL(FILM) == FX_EMPTY);
    done = 1; capture(); done = 0;
    assert(!waits && !maps && !syncs && POLL(FILM) == FX_EMPTY);
    /* Single (drive 0, even with stale C15 mode), Self-timer (drive 2), and CL (drive 1, mode <= 1) pass. */
    drive = 0; mode = 6; run(OBSERVE);
    drive = 2; mode = 6; run(OBSERVE);
    drive = 1; mode = 0; run(OBSERVE);
    drive = 1; mode = 1; run(OBSERVE);
    /* High-speed burst modes (CH=2, C30=3, C15=6), unknown drive (>2), and unreadable state refuse as BURST. */
    drive = 1; mode = 2; refused(FX_PHOTO_BURST, 0);
    drive = 1; mode = 3; refused(FX_PHOTO_BURST, 0);
    drive = 1; mode = 6; refused(FX_PHOTO_BURST, 0);
    drive = 3; mode = 0; refused(FX_PHOTO_BURST, 0);
    drive = UINT32_MAX; mode = 0; refused(FX_PHOTO_BURST, 0);
    drive = 0; mode = 0;
    blocked = Z502_PHOTO_DRIVE; refused(FX_PHOTO_BURST, 0);
    drive = 1; blocked = Z502_PHOTO_MODE; refused(FX_PHOTO_BURST, 0);
    drive = 0; blocked = 0;
    blocked = MAIN + 0x30; refused(FX_PHOTO_MEMORY, 0); blocked = 0;
    stat_ptr = 0; refused(FX_PHOTO_MEMORY, 0); stat_ptr = STATUS;
    main_ptr = UINT64_MAX; refused(FX_PHOTO_MEMORY, 0); main_ptr = MAIN;
    desc += 8; refused(FX_PHOTO_MEMORY, 0); desc -= 8;
    uncached = src.y; refused(FX_PHOTO_MEMORY, 1);
    uncached = src.c; refused(FX_PHOTO_MEMORY, 2); uncached = 0;
#define REJECT(field, value, code) do { src.field = (value); refused(FX_PHOTO_##code, 0); src = valid; } while (0)
    REJECT(format, 0, FORMAT);
    REJECT(layout, 1, FORMAT);
    REJECT(width, 318, SIZE);
    REJECT(width, 321, SIZE);
    REJECT(height, 239, SIZE);
    REJECT(left, 5, SIZE);
    REJECT(left, 12, SIZE);
    REJECT(top, 9, SIZE);
    REJECT(ys, 329, SIZE);
    REJECT(cs, 328, SIZE);
    REJECT(cs, 16386, SIZE);
    REJECT(stored_h, 4609, SIZE);
    REJECT(y, 0, MEMORY);
    REJECT(c, valid.c + 1, MEMORY);
    REJECT(c, valid.y + sizeof y - 16, MEMORY);
    REJECT(y, UINT64_C(0x83ffffff0), MEMORY);
    REJECT(y, UINT64_C(0x900000000) - sizeof y + 16, MEMORY);
    REJECT(y, UINT64_C(0xa073ffff0), MEMORY);
    REJECT(c, UINT64_C(0xa40000000) - sizeof c + 16, MEMORY);
    REJECT(c, UINT64_MAX - 15u, MEMORY);
#undef REJECT
}

static FxPhotoTime query_time(uint32_t id)
{
    FxPhotoTime t;
    assert(invoke(id, FX_RESOURCE_CALL, FX_PHOTO_TIME, NULL, 0) == FX_OK && reply.bytes == sizeof t);
    memcpy(&t, reply.data, sizeof t);
    assert(!t.reserved[0] && !t.reserved[1]);
    return t;
}
static void time_checks(void)
{
    uint32_t dummy = 0u;
    assert(CALL(FILM, TIME, dummy) == FX_ARGUMENT);
    rtc_active = 0u; rtc_sec = 851870142u; rtc_tz = 480; rtc_dst = 0u;
    assert(!query_time(FILM).valid);
    rtc_active = 1u; blocked = Z502_PHOTO_RTC_SEC;
    assert(!query_time(FILM).valid);
    blocked = 0u;
    /* 2026-12-29 14:35:42 UTC + UTC+8 -> 2026-12-29 22:35:42 */
    FxPhotoTime t = query_time(FILM);
    assert(t.valid && t.year == 2026 && t.month == 12 && t.day == 29 &&
           t.hour == 22 && t.minute == 35 && t.second == 42);
    /* 2024-02-29 23:30:00 UTC + DST -> 2024-03-01 00:30:00 (leap year rollover) */
    rtc_sec = 762564600u; rtc_tz = 0; rtc_dst = 1u;
    t = query_time(FILM);
    assert(t.valid && t.year == 2024 && t.month == 3 && t.day == 1 &&
           t.hour == 0 && t.minute == 30 && t.second == 0);
    /* Negative timezone day rollback: 2024-01-01 01:00:00 UTC - 120m -> 2023-12-31 23:00:00 */
    rtc_sec = 757386000u; rtc_tz = -120; rtc_dst = 0u;
    t = query_time(FILM);
    assert(t.valid && t.year == 2023 && t.month == 12 && t.day == 31 &&
           t.hour == 23 && t.minute == 0 && t.second == 0);
    /* Out-of-range (>= 2100-01-01) rejected */
    rtc_sec = 3155760000u; rtc_tz = 0; rtc_dst = 0u;
    assert(!query_time(FILM).valid);
    rtc_active = 0u; rtc_sec = 0u; rtc_tz = 0; rtc_dst = 0u;
}

static void preview_checks(void)
{
    /* Main photo unmodified (changed=0) -> distinct preview is skipped for main/preview consistency. */
    src = valid;
    expected_step = 0u;
    run(OBSERVE);
    prev_src = (Source){1, 0, YS, CS, 330, STORED_H, W, H, LEFT, TOP,
                        UINT64_C(0x810000000), UINT64_C(0x811000000)};
    reset_counts();
    expected_step = 3u;
    fx_z502_photo_finish_encoded(3u, CTX, (const void *)(uintptr_t)PARAMS_ADDR);
    assert(!waits && !syncs && maps == 2 && POLL(FILM) == FX_EMPTY);

    /* Main photo modified (LENS sets changed=1) -> same-address preview skipped on 1st call,
     * 2nd call, AND >5s later (no double-FX). */
    y[(TOP + 1) * YS + LEFT] = 19;
    y[(TOP + H - 1) * YS + LEFT + W - 1] = 23;
    c[(TOP + H - 1) * CS + LEFT] = 31;
    c[(TOP + 1) * CS + LEFT + W - 1] = 37;
    assert(LINK(LENS, ATTACH) == FX_OK);
    subscribe(LENS);
    expected_step = 0u;
    run(BOTH);
    assert(LINK(LENS, DETACH) == FX_OK);
    prev_src = valid;
    for (uint32_t k = 0u; k < 3u; ++k) {
        reset_counts();
        if (k == 2u) ms += 6000u; /* exceed old 5 s TWICE_LIFE_MS */
        expected_step = 2u;
        fx_z502_photo_finish_encoded(2u, CTX, (const void *)(uintptr_t)PARAMS_ADDR);
        assert(!waits && !syncs && maps == 2 && POLL(FILM) == FX_EMPTY);
    }

    /* Distinct lut_preview / lut_medium / lut_small DMA buffers (including outside EXT/BUFFER) are processed. */
    prev_src = (Source){1, 0, YS, CS, 330, STORED_H, W, H, LEFT, TOP,
                        UINT64_C(0x810000000), UINT64_C(0x811000000)};
    for (uint32_t path = 2u; path <= 4u; ++path) {
        reset_counts();
        action = OBSERVE;
        expected_step = path;
        fx_z502_photo_finish_encoded(path, CTX, (const void *)(uintptr_t)PARAMS_ADDR);
        assert(maps == 2 && waits == 1 && syncs == 2);
    }

    /* Main photo refused (memory failure or burst reusing same MAIN ctx) -> preview skipped cleanly. */
    uncached = src.y;
    expected_step = 0u;
    refused(FX_PHOTO_MEMORY, 1);
    uncached = 0u;
    reset_counts();
    expected_step = 3u;
    fx_z502_photo_finish_encoded(3u, CTX, (const void *)(uintptr_t)PARAMS_ADDR);
    assert(!waits && !syncs && maps == 2 && POLL(FILM) == FX_EMPTY);

    /* High-speed burst skips previews silently without clobbering refused reports. */
    drive = 1u; mode = 6u;
    reset_counts();
    fx_z502_photo_finish_encoded(3u, CTX, (const void *)(uintptr_t)PARAMS_ADDR);
    assert(!waits && !maps && !syncs && POLL(FILM) == FX_EMPTY);
    drive = 0u; mode = 0u; expected_step = 0u;
}

int main(void)
{
    src = valid;
    capture();
    assert(!reads && !waits && POLL(FILM) == FX_STALE);
    assert(LINK(FILM, ATTACH) == FX_OK && LINK(FILM, ATTACH) == FX_BUSY);
    FxPhotoRegister reg = {.limit_ms = UINT32_MAX};
    assert(CALL(FILM, REGISTER, reg) == FX_STALE && !fx_photo_finish_wanted());
    branch = 0xd503201fu;
    assert(CALL(FILM, REGISTER, reg) == FX_STALE && !fx_photo_finish_wanted());
    branch = 0x94000002u;
    assert(CALL(FILM, REGISTER, reg) == FX_OK && reply.value[0] == FX_PHOTO_LIMIT_MAX_MS);
    subscribe(FILM);
    time_checks();
    metadata_checks();
    lease_checks();
    preview_checks();
    assert(invoke(FILM, FX_RESOURCE_CALL, FX_PHOTO_UNREGISTER, NULL, 0) == FX_OK);
    assert(!fx_photo_finish_wanted() && POLL(FILM) == FX_STATE);
    assert(LINK(FILM, DETACH) == FX_OK && POLL(FILM) == FX_STALE);
    reset_counts();
    capture();
    assert(!reads && !waits && !maps && !syncs);
    puts("Slot 11 passed: dispatch, time, metadata, burst, crops, cache spans, ordering, reentry, timeouts and detach");
    return 0;
}
