/* Real Z50II dispatch, encoder adapter, transactions and pictures, with a mock encoder, DMA memory and heap. */
#if defined(LUT_THREADS) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "services.h"
#include "color_lut.h"
#include "lut_live.h"
#include "lut_log.h"
#include "lut_preview.h"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}
int fx_z63_port_master_on(void) { return 1; }
uint64_t fx_z502_color_lut_encode(uint32_t engine, void *params);
uint64_t fx_z502_color_lut_show(uint32_t screen, void *post);

/* ---- the camera ---- */
enum { W = 640, H = 424, STRIDE = 656, SLOT = 20 };
#define DMA_Y UINT64_C(0x880000000)
#define DMA_UV UINT64_C(0x880100000)
typedef struct {
    uint32_t format, layout;
    uint16_t y_stride, uv_stride, stored_width, stored_height, width, height, left, top;
    uint64_t y, uv;
} Source;
typedef struct { uint64_t other; const Source *source; } Params;

static const struct { uint32_t site, stock; } places[] = {Z502_LUT_PLACES};
static uint32_t live[5] = {0x94000001, 0x94000001, 0x94000001, 0x94000001, 0x94000001};
static const struct { uint32_t site, stock; } show_places[] = {Z502_LUT_LIVE_PLACES};
static uint32_t show_live[2] = {0x94000001, 0x94000001};
static const struct { uint32_t site, stock; } grade_places[] = {Z502_GRADE_PLACES};
static uint32_t grade_live[8] = {0x94000001, 0x94000001, 0x94000001, 0x94000001, 0x94000001, 0x94000001, 0x94000001, 0x94000001};
static uint8_t movie;
static const struct { uint32_t site, stock; } base_places[] = {Z502_GRADE_BASE_PLACES};
static uint32_t base_live[2] = {0x94000001, 0x94000001};
static uint32_t stock_neutral[27] = {0x3c2, 0, 0x5455454e, 0x4c4152, 0, 0, 0};       /* number, name, twenty values: 100, 101 ... */
static const void *unreadable;
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    for (unsigned i = 0; i < 5; ++i)
        if (at == places[i].site) { assert(bytes == 4); return (const uint8_t *)&live[i]; }
    for (unsigned i = 0; i < 2; ++i)
        if (at == show_places[i].site) { assert(bytes == 4); return (const uint8_t *)&show_live[i]; }
    for (unsigned i = 0; i < 8; ++i)
        if (at == grade_places[i].site) { assert(bytes == 4); return (const uint8_t *)&grade_live[i]; }
    for (unsigned i = 0; i < 2; ++i)
        if (at == base_places[i].site) { assert(bytes == 4); return (const uint8_t *)&base_live[i]; }
    if (at == Z502_GRADE_NEUTRAL) {
        assert(bytes == sizeof(stock_neutral));
        for (unsigned i = 0; i < 20; ++i) if (!stock_neutral[7 + i]) stock_neutral[7 + i] = 100 + i;
        return (const uint8_t *)stock_neutral;
    }
    if (at == Z502_GRADE_MOVIE) { assert(bytes == 1); return &movie; }
#ifdef Z502_LUT_PROBE                               /* no kernel here: the probe measures only times */
    if (at - 0xa04b40000u < 0x38000u) return 0;
#endif
    return at == (uintptr_t)unreadable ? 0 : (const uint8_t *)(uintptr_t)at;
}
#ifdef Z502_LUT_PROBE
uint64_t fx_test_own_block(void);
uint64_t fx_test_own_block(void) { return 0; }
uint64_t fx_test_own_core(void);
uint64_t fx_test_own_core(void) { return 0; }
uint64_t fx_test_probe_ticks(void);              /* the clock of the tests goes on each time it is read */
uint64_t fx_test_probe_ticks(void) { return 0; }
#endif

static _Thread_local uint8_t plane_y[STRIDE * H + 64], plane_uv[STRIDE * H + 64];
static _Thread_local int uncached;
/* live view, twice: one picture of each task */
enum { VW = 1024, VH = 682 };
#define VIEW_Y UINT64_C(0xa20000000)
#define VIEW_UV UINT64_C(0xa20100000)
static _Thread_local uint8_t view_y[VW * 768], view_uv[VW * 384];
uint8_t *fx_test_cached(uint64_t dma, uint64_t bytes) {
    if (dma >= VIEW_Y) {
        assert(bytes <= VW * 768);
        return uncached ? 0 : dma < VIEW_UV ? view_y : view_uv;
    }
    assert(bytes == STRIDE * H);
    /* also gives memory for addresses that the adapter has to refuse by itself */
    return uncached ? 0 : dma == DMA_Y || dma > DMA_UV ? plane_y : plane_uv;
}
static _Atomic unsigned encodes;
static void pass(uint32_t ms);
static _Thread_local uint32_t caller, encoder_ms;
uint32_t fx_test_caller(void) { return caller; }
static _Thread_local uint64_t regs[2];           /* x19 and x21 where the encoder is called */
void fx_test_registers(uint64_t *x19, uint64_t *x21) { *x19 = regs[0]; *x21 = regs[1]; }
uint32_t fx_z502_photo_ms(void);
uint64_t fx_test_encode(uint32_t engine, void *params) {
    ++encodes;
    assert(fx_z502_photo_ms() == 1u);           /* others see that a photo is being made */
    if (encoder_ms) pass(encoder_ms);
    return ((uint64_t)engine << 32) + (uintptr_t)params % 1000u;
}

/* what the function that shows a picture gets */
typedef struct {
    uint32_t kind, u04, format, u0c, u10;
    uint8_t has_size, u15;
    uint16_t size[2], stride[2];
    uint8_t has_crop, u1f;
    uint16_t crop[4];
    uint8_t has_place, u29;
    uint16_t place[4];
    uint8_t rest[0x110 - 0x32];
    uint64_t y, uv;
} Post;
_Static_assert(offsetof(Post, size) == 0x16 && offsetof(Post, crop) == 0x20 && offsetof(Post, place) == 0x2a &&
               offsetof(Post, y) == 0x110 && sizeof(Post) == 0x120, "as in the firmware");
static _Thread_local Post shown;
static _Atomic unsigned shows;
uint64_t fx_test_show(uint32_t screen, void *post) {
    ++shows;
    if (post && post != unreadable) memcpy(&shown, post, sizeof(shown));
    return UINT64_C(77) << 32 | screen;
}

static _Atomic int blocks, heap_left = 99;
static _Atomic uint32_t largest_block = UINT32_MAX, refused_block;
void *fx_color_lut_take(uint32_t bytes) {
    if (heap_left <= blocks || bytes > largest_block || bytes == refused_block) return 0;
    ++blocks;
    return malloc(bytes);
}
#ifdef LUT_THREADS
#include <sched.h>
#include <time.h>
int fx_color_lut_wait(void) {
    const struct timespec tick = {.tv_nsec = 1000000};
    nanosleep(&tick, 0);
    return 1;
}
enum { STEP = 24 };         /* only the viewer makes time pass */
#else
int fx_color_lut_wait(void) { return 0; }
enum { STEP = 24000 };
#endif
void fx_color_lut_give(void *memory) { --blocks; free(memory); }
static _Atomic uint64_t now, extra_ticks;
static int later;               /* calls of the clock before `during` runs */
static void pass(uint32_t ms) { now += UINT64_C(24000) * ms; }
static void (*during)(void);    /* runs while a picture is being processed */
uint64_t fx_test_ticks(void) {
    if (during && !later--) { later = 0; void (*f)(void) = during; during = 0; f(); }
    return now += STEP + extra_ticks;
}

/* ---- the module ---- */
static ColorLutStatus st;
static ColorLutLiveStatus vs;
static ColorLutLogPage page;
static FxResult dispatch(uint32_t op, uint64_t token, uint32_t sub, const void *data, uint32_t n) {
    FxNamedBinding b = {.bytes = SLOT};
    static uint64_t cookie;
    FxServiceRequest q = {.bytes = n};
    FxServiceReply a = {0};
    q.arg[2] = sub;
    if (n) memcpy(q.data, data, n);
    FxResult r = fx_z63_module_service_resource(0, op, &b, 0, token, &cookie, &q, &a);
    if (op == FX_RESOURCE_CALL && r == FX_OK && sub == COLOR_LUT_LIVE) {
        assert(a.bytes == sizeof(vs));
        memcpy(&vs, a.data, sizeof(vs));
    } else if (op == FX_RESOURCE_CALL && r == FX_OK && sub == COLOR_LUT_LOG) {
        assert(a.bytes >= 16 && a.bytes <= sizeof(page) && (a.bytes - 16) % sizeof(page.entry[0]) == 0);
        memset(&page, 0xee, sizeof(page));
        memcpy(&page, a.data, a.bytes);
        assert(page.count == (a.bytes - 16) / sizeof(page.entry[0]));
    } else if (op == FX_RESOURCE_CALL && r == FX_OK && sub != COLOR_LUT_STAGE_CHUNK) {
        assert(a.bytes == sizeof(st));
        memcpy(&st, a.data, sizeof(st));
    } else assert(!a.bytes);
    return r;
}
static FxResult call(uint32_t sub, const void *data, uint32_t n) { return dispatch(FX_RESOURCE_CALL, 7, sub, data, n); }
static FxResult view(uint32_t on) { const ColorLutLive c = {on, 0}; return call(COLOR_LUT_LIVE, &c, sizeof(c)); }
static FxResult read_log(uint32_t on, uint32_t from) { const ColorLutLog c = {on, from}; return call(COLOR_LUT_LOG, &c, sizeof(c)); }
static FxResult query(void) { return call(COLOR_LUT_QUERY, 0, 0); }

static uint8_t wire[33 * 33 * 33 * 6];
static uint32_t wire_bytes, wire_grid;
/* kind 0: unchanged, 1: negative (Y and chroma), 2: only Cb moves */
static void make(uint32_t g, int kind) {
    uint8_t *o = wire;
    wire_grid = g;
    for (uint32_t i = 0; i < g * g * g; ++i) {
        double c[3] = {i % g / (g - 1.0), i / g % g / (g - 1.0), i / g / g / (g - 1.0)}, v[3];
        if (kind == 1) for (int k = 0; k < 3; ++k) c[k] = 1 - c[k];
        v[0] = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
        v[1] = (c[2] - v[0]) / 1.772 * 255 + 128;
        v[2] = (c[0] - v[0]) / 1.402 * 255 + 128;
        v[0] *= 255;
        if (kind == 2) v[1] = v[1] / 2;
        for (int k = 0; k < 3; ++k) {
            int n = (int)(v[k] * 64 + 0.5);
            n = n < 0 ? 0 : n > COLOR_LUT_VALUE_MAX ? COLOR_LUT_VALUE_MAX : n;
            *o++ = (uint8_t)n;
            *o++ = (uint8_t)(n >> 8);
        }
    }
    wire_bytes = (uint32_t)(o - wire);
}
static uint32_t crc(void) {
    uint32_t c = ~0u;
    for (uint32_t i = 0; i < wire_bytes; ++i) {
        c ^= wire[i];
        for (int k = 0; k < 8; ++k) c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1;
    }
    return ~c;
}
static FxResult begin(uint32_t flags) {
    ColorLutBegin b = {COLOR_LUT_KIND_3D_YCC, COLOR_LUT_DOMAIN_PHOTO, wire_grid, wire_bytes, flags, 0};
    return call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b));
}
static FxResult chunk(uint32_t at, uint32_t n) {
    ColorLutChunk c = {.offset = at, .bytes = n};
    memcpy(c.data, wire + at, n);
    return call(COLOR_LUT_STAGE_CHUNK, &c, 8 + n);
}
static FxResult commit(void) {
    ColorLutCommit c = {crc(), 0};
    return call(COLOR_LUT_COMMIT, &c, sizeof(c));
}

/* ---- live view ---- */
static const Post scene = {.format = 4, .has_size = 1, .size = {VW, VH}, .stride = {VW, VW}, .has_crop = 1, .crop = {0, 0, VW, VH},
                           .has_place = 1, .place = {0, 42, 1024, 724}, .y = VIEW_Y, .uv = VIEW_UV};
/* returns 1 when another picture was shown in the place of this one */
static int look_at(uint32_t screen, const Post *what) {
    Post p = *what;
    const unsigned n = shows;
    const uint64_t r = fx_z502_color_lut_show(screen, &p);
    assert(r == (UINT64_C(77) << 32 | screen) && !memcmp(&p, what, sizeof(p)));      /* the camera finds its addresses again */
#ifndef LUT_THREADS
    assert(shows == n + 1);
#else
    (void)n;
#endif
    Post q = shown;
    const int other = q.y != p.y;
    assert(other == (q.uv != p.uv));
    q.y = p.y;
    q.uv = p.uv;
    assert(!memcmp(&q, &p, sizeof(p)));
    return other;
}

/* ---- pictures ---- */
static const Source good = {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_Y, DMA_UV};
static _Thread_local uint8_t old_y[STRIDE * H + 64], old_uv[STRIDE * H + 64];
static _Thread_local uint32_t seed = 1;
static void shoot(void) {
    for (uint32_t i = 0; i < sizeof(plane_y); ++i) {
        seed = seed * 1103515245u + 12345u;
        plane_y[i] = (uint8_t)(60 + (seed >> 16) % 120);
        plane_uv[i] = (uint8_t)(110 + (seed >> 24) % 36);
    }
}
static void keep(void) { memcpy(old_y, plane_y, sizeof(old_y)); memcpy(old_uv, plane_uv, sizeof(old_uv)); }
static int same(void) { return !memcmp(old_y, plane_y, sizeof(old_y)) && !memcmp(old_uv, plane_uv, sizeof(old_uv)); }
static void encode(const Source *s) {
    Params p = {0, s};
    unsigned n = encodes;
    uint64_t r = fx_z502_color_lut_encode(3, &p);
    assert(r == (UINT64_C(3) << 32) + (uintptr_t)&p % 1000u);
#ifndef LUT_THREADS
    assert(encodes == n + 1);
#else
    (void)n;
#endif
}
/* the picture is the negative of the kept one, and nothing outside of it changed */
static void check_negative(void) {
    for (uint32_t r = 0; r < H; ++r) for (uint32_t x = 0; x < STRIDE; ++x) {
        const uint32_t i = r * STRIDE + x;
        if (x >= W) { assert(plane_y[i] == old_y[i] && plane_uv[i] == old_uv[i]); continue; }
        assert(abs(plane_y[i] - (255 - old_y[i])) <= 1 && abs(plane_uv[i] - (256 - old_uv[i])) <= 1);
    }
    assert(!memcmp(plane_y + STRIDE * H, old_y + STRIDE * H, 64) && !memcmp(plane_uv + STRIDE * H, old_uv + STRIDE * H, 64));
}
#ifndef LUT_THREADS
static void few_colours(void) {
    shoot();                                    /* what is outside of it */
    for (uint32_t r = 0; r < H; ++r) for (uint32_t x = 0; x < W; ++x) { plane_y[r * STRIDE + x] = (uint8_t)(90 + r / 8); plane_uv[r * STRIDE + x] = x & 1 ? 120 : 140; }
}
static FxResult chunks(void) {
    FxResult r = FX_OK;
    for (uint32_t at = 0; at < wire_bytes && r == FX_OK; at += COLOR_LUT_CHUNK_MAX)
        r = chunk(at, wire_bytes - at < COLOR_LUT_CHUNK_MAX ? wire_bytes - at : COLOR_LUT_CHUNK_MAX);
    return r;
}
static void load(uint32_t flags) { assert(begin(flags) == FX_OK && chunks() == FX_OK && commit() == FX_OK); }
static void expect_untouched(const Source *s, uint32_t why) {
    shoot(); keep(); encode(s);
    assert(same() && query() == FX_OK && st.skip == why);
}

static void busy(void) {
    assert(query() == FX_BUSY && begin(0) == FX_BUSY && chunk(0, 6) == FX_BUSY && call(COLOR_LUT_RESTORE, 0, 0) == FX_BUSY);
}
static void detach(void) { assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK && blocks); }

static void protocol(void) {
    assert(query() == FX_OK && st.reason == COLOR_LUT_READY && !st.active_grid && !st.staged && !blocks);
    assert(st.kinds == 6 && st.domains == 5 && st.grid_max == 33);
    make(17, 1);
    for (int field = 0; field < 6; ++field) {
        ColorLutBegin b = {COLOR_LUT_KIND_3D_YCC, COLOR_LUT_DOMAIN_PHOTO, 17, wire_bytes, 0, 0};
        const uint32_t wrong[6] = {2, 3, 34, wire_bytes - 6, 4, 1};
        const FxResult want[6] = {FX_CAPABILITY, FX_CAPABILITY, FX_CAPABILITY, FX_ARGUMENT, FX_ARGUMENT, FX_ARGUMENT};
        ((uint32_t *)&b)[field] = wrong[field];
        assert(call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b)) == want[field]);
        assert(call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b) - 4) == FX_ARGUMENT);
    }
    assert(call(0, 0, 0) == FX_ARGUMENT && call(6, 0, 0) == FX_ARGUMENT && call(7, 0, 0) == FX_ARGUMENT && call(8, 0, 0) == FX_ARGUMENT && call(COLOR_LUT_QUERY, wire, 4) == FX_ARGUMENT);
    assert(chunk(0, 6) == FX_STATE && commit() == FX_STATE && !blocks);
    for (unsigned i = 0; i < 5; ++i) {
        uint32_t saved = live[i];
        live[i] = places[i].stock;
        assert(begin(0) == FX_STATE && query() == FX_OK && st.reason == COLOR_LUT_FAILED);
        live[i] = 0;
        assert(begin(0) == FX_STATE && query() == FX_OK && st.reason == COLOR_LUT_TAKEN);
        live[i] = saved;
    }
    heap_left = 0;
    assert(begin(0) == FX_BUDGET);
    heap_left = 99;
    assert(begin(0) == FX_OK && !st.staged && blocks == 1);
    assert(chunk(6, 6) == FX_BOUNDS && chunk(0, 7) == FX_ARGUMENT && chunk(0, 0) == FX_ARGUMENT);
    ColorLutChunk c = {.offset = 0, .bytes = 12};
    assert(call(COLOR_LUT_STAGE_CHUNK, &c, 8 + 6) == FX_ARGUMENT);
    assert(chunk(0, 636) == FX_OK && chunk(0, 636) == FX_BOUNDS && query() == FX_OK && st.staged == 636);
    assert(commit() == FX_INTEGRITY && chunk(636, 6) == FX_STATE && !blocks);
    /* too long, then a damaged table, then a value the interpolation must not see */
    make(2, 1);
    assert(begin(0) == FX_OK && chunks() == FX_OK);
    assert(chunk(wire_bytes, 6) == FX_BOUNDS);
    ColorLutCommit bad = {crc() ^ 1, 0};
    assert(call(COLOR_LUT_COMMIT, &bad, sizeof(bad)) == FX_INTEGRITY && !blocks);
    wire[7] = 0x40;
    assert(begin(0) == FX_OK && chunks() == FX_INTEGRITY && !blocks);
    wire[7] = 0x80;
    assert(begin(0) == FX_OK && chunks() == FX_INTEGRITY && !blocks);
}

enum { FINE = sizeof(LutFine), BOTH = FINE + (1 << 19) };
static void pictures(void) {
    /* off: not even looked at */
    unreadable = &good;
    shoot(); keep(); encode(&good);
    assert(same() && query() == FX_OK && !st.applied && !st.skipped);
    unreadable = 0;
    make(33, 1);
    load(0);
    assert(st.active_grid == 33 && st.active_crc32 == crc() && st.generation == 1 && !st.staged);
    assert(st.cache_bytes == FINE && blocks == 2);  /* the table and the same for pictures: a big one has no cache */
    shoot(); keep(); encode(&good);
    check_negative();
    assert(query() == FX_OK && st.applied == 1 && st.last_format == 1 && st.last_size == (W | H << 16) && st.last_us == 1000);
    /* the same buffer again: unchanged. A new picture in it: done */
    keep(); encode(&good); encode(&good);
    assert(same() && query() == FX_OK && st.repeated == 2 && st.applied == 1);
    shoot(); keep(); encode(&good);
    check_negative();

    /* everything that is not exactly the known kind of picture is left alone */
    static const struct { uint32_t why; Source s; } wrong[] = {
        {COLOR_LUT_SKIP_FORMAT, {2, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_FORMAT, {1, 1, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE, STRIDE, W, H, W - 1, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE, STRIDE, W, H, 160, 120, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, 9000, 9000, 9000, H, 9000, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE, STRIDE, W, H, W, H + 1, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE, W - 2, W, H, W, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, W - 2, STRIDE, W, H, W, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE - 1, STRIDE, W, H, W, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE, STRIDE - 1, W, H, W, H, 0, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE, STRIDE, W, H, W, H, 2, 0, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_SIZE, {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 2, DMA_Y, DMA_UV}},
        {COLOR_LUT_SKIP_MEMORY, {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_Y, 0}},
        {COLOR_LUT_SKIP_MEMORY, {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, 0, DMA_UV}},
        {COLOR_LUT_SKIP_MEMORY, {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_Y + 8, DMA_UV}},
        {COLOR_LUT_SKIP_MEMORY, {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_Y, DMA_Y + STRIDE * H - 16}},
        {COLOR_LUT_SKIP_MEMORY, {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_UV + STRIDE * H - 16, DMA_UV}},
        {COLOR_LUT_SKIP_MEMORY, {1, 0, STRIDE, STRIDE, W, H, W, H, 0, 0, DMA_Y | UINT64_C(1) << 40, DMA_UV}},
    };
    const uint32_t before = st.skipped;
    for (unsigned i = 0; i < sizeof(wrong) / sizeof(*wrong); ++i) expect_untouched(&wrong[i].s, wrong[i].why);
    uncached = 1;
    expect_untouched(&good, COLOR_LUT_SKIP_MEMORY);
    uncached = 0;
    expect_untouched(0, COLOR_LUT_SKIP_UNREADABLE);
    unreadable = &good;
    expect_untouched(&good, COLOR_LUT_SKIP_UNREADABLE);
    unreadable = 0;
    assert(st.skipped == before + sizeof(wrong) / sizeof(*wrong) + 3 && fx_z502_color_lut_encode(1, 0) == UINT64_C(1) << 32);

    /* a picture that is done clears the reason of the one before, also when it had the table already */
    expect_untouched(&wrong[0].s, COLOR_LUT_SKIP_FORMAT);
    shoot(); keep(); encode(&good);
    check_negative();
    assert(query() == FX_OK && st.skip == COLOR_LUT_SKIP_NONE && st.last_format == 1);
    fx_color_lut_skip(COLOR_LUT_SKIP_SIZE, 1, 0);
    keep(); encode(&good);
    assert(same() && query() == FX_OK && st.skip == COLOR_LUT_SKIP_NONE);

    /* the camera encodes a picture again after another table came: it must not get both */
    make(33, 2);
    load(0);
    encode(&good);
    assert(same());
    make(33, 1);
    load(0);

    /* A failed exchange leaves the old table in use, a good one replaces it and returns the memory. */
    make(17, 0);
    assert(begin(0) == FX_OK && chunks() == FX_OK);
    ColorLutCommit bad = {crc() + 1, 0};
    assert(call(COLOR_LUT_COMMIT, &bad, sizeof(bad)) == FX_INTEGRITY && blocks == 2);
    shoot(); keep(); encode(&good);
    check_negative();
    load(0);
    assert(st.active_grid == 17 && st.cache_bytes == BOTH && blocks == 3);
    shoot(); keep(); encode(&good);
    for (uint32_t i = 0; i < sizeof(plane_y); ++i) assert(abs(plane_y[i] - old_y[i]) <= 1 && abs(plane_uv[i] - old_uv[i]) <= 1);

    /* byte order of the chroma: only the plane that the table calls Cb moves */
    make(33, 2);
    for (uint32_t swap = 0; swap < 2; ++swap) {
        load(swap);
        shoot(); keep(); encode(&good);
        uint32_t moved[2] = {0};
        for (uint32_t i = 0; i < STRIDE * H; ++i) moved[i & 1] += abs(plane_uv[i] - old_uv[i]) > 8;
        assert(moved[swap] > 1000 && !moved[!swap]);
    }

    /* Night: the table keeps all samples black. The second picture in the buffer differs elsewhere and is done too. */
    make(33, 0);
    for (uint32_t i = 6 * (33 * 33 * 33 - 1); i < wire_bytes; i += 2) { wire[i] = 0; wire[i + 1] = 0x20; }  /* white -> grey */
    load(0);
    const uint32_t applied = st.applied, repeated = st.repeated;
    for (uint32_t shot = 0; shot < 2; ++shot) {
        memset(plane_y, 0, sizeof(plane_y));
        memset(plane_uv, 128, sizeof(plane_uv));
        memset(plane_y + STRIDE * 2 + 4 + 40 * shot, 255, 12);
        encode(&good);
        assert(plane_y[STRIDE * 2 + 4 + 40 * shot] == 128 && plane_y[STRIDE * 2 + 5 + 40 * shot] == 128);
        keep(); encode(&good);
        assert(same());
    }
    assert(query() == FX_OK && st.applied == applied + 2 && st.repeated == repeated + 2);

    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !st.active_grid && !st.active_crc32 && !blocks);
    shoot(); keep(); encode(&good);
    assert(same());

    /* a small table: pictures of many colours do not use the cache, those of few do */
    make(13, 1);
    load(0);
    assert(st.cache_bytes == BOTH && blocks == 3);
    shoot(); keep(); encode(&good);
    check_negative();
    few_colours(); keep(); encode(&good);
    check_negative();
    /* the next one finds room next to it, and nothing is given back meanwhile */
    heap_left = 4;
    assert(begin(0) == FX_OK && query() == FX_OK && st.cache_bytes == BOTH && blocks == 4);
    assert(chunks() == FX_OK && commit() == FX_OK && query() == FX_OK && st.cache_bytes == BOTH && blocks == 3);
    shoot(); keep(); encode(&good);
    check_negative();
    /* room for nothing more: the cache gives way to the next table and comes back with it */
    heap_left = 3;
    assert(begin(0) == FX_OK && query() == FX_OK && st.cache_bytes == FINE && st.active_grid == 13 && blocks == 3);
    few_colours(); keep(); encode(&good);
    check_negative();                           /* still the table in use, without its cache */
    assert(chunks() == FX_OK && commit() == FX_OK && query() == FX_OK && st.cache_bytes == BOTH && blocks == 3);
    few_colours(); keep(); encode(&good);
    check_negative();
    /* not even that is enough: the table in use stays, and works */
    heap_left = 2;
    assert(begin(0) == FX_BUDGET && query() == FX_OK && st.active_grid == 13 && blocks == 2);
    shoot(); keep(); encode(&good);
    check_negative();
    /* a bigger table after one that was not finished: it does not go into the room of the small one */
    heap_left = 99;
    assert(begin(0) == FX_OK && chunk(0, 636) == FX_OK);
    make(33, 1);
    load(0);
    assert(st.active_grid == 33 && st.cache_bytes == FINE && blocks == 2);
    shoot(); keep(); encode(&good);
    check_negative();
    /* no room for the prepared table: the same colours, only slower, with the cache or without */
    for (uint32_t with = 0; with < 2; ++with) for (uint32_t few = 0; few < 2; ++few) {
        assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
        make(13, 1);
        heap_left = with ? 99 : 1;
        largest_block = with ? 1u << 19 : UINT32_MAX;
        refused_block = with ? (uint32_t)sizeof(LutFine) : 0u;
        load(0);
        assert(st.cache_bytes == with << 19 && blocks == 1 + (int)with);
        if (few) few_colours(); else shoot();
        keep(); encode(&good);
        check_negative();
    }
    refused_block = 0;
    largest_block = UINT32_MAX;
    heap_left = 99;
    make(33, 1);
    load(0);
    assert(blocks == 2);
}

static void table_of(LutTable *t) {
    t->grid = wire_grid;
    for (uint32_t i = 0; i < wire_grid * wire_grid * wire_grid; ++i)
        for (int k = 0; k < 3; ++k) t->node[i].v[k] = (int16_t)(wire[6 * i + 2 * k] | wire[6 * i + 2 * k + 1] << 8);
}
static uint8_t level(double v) { return (uint8_t)(v > 255 ? 255 : v); }
/* The prepared table against the exact one, for a table that bends everything, and at the ends of the scale. */
static void prepared(void) {
    static LutTable t;
    static LutFine fine;
    static const uint32_t grids[] = {2, 13, 17, 33};
    for (uint32_t n = 0; n < 4; ++n) for (int kind = 0; kind < 3; ++kind) {
        make(grids[n], kind);
        table_of(&t);
        lut_fine_build(&fine, &t);
        for (uint32_t swap = 0; swap < 2; ++swap) for (uint32_t v = 0; v < 4096; ++v) {
            /* all levels of Y on greys, then colours that a picture can have */
            uint8_t y[2], uv[2];
            if (v < 256) { y[0] = (uint8_t)v; y[1] = (uint8_t)(255 - v); uv[0] = uv[1] = 128; }
            else {
                const uint32_t rgb = v * 2654435761u >> 8, R = rgb & 255, G = rgb >> 8 & 255, B = rgb >> 16 & 255;
                const double l = 0.299 * R + 0.587 * G + 0.114 * B;
                y[0] = (uint8_t)(l + 0.5);
                y[1] = (uint8_t)(y[0] ^ (v & 15u));
                uv[swap] = level((B - l) / 1.772 + 128.5);
                uv[1u - swap] = level((R - l) / 1.402 + 128.5);
            }
            uint8_t a[2] = {y[0], y[1]}, ac[2] = {uv[0], uv[1]}, b[2] = {y[0], y[1]}, bc[2] = {uv[0], uv[1]};
            LutFrame fa = {.y = a, .uv = ac, .y_stride = 2, .uv_stride = 2, .width = 2, .height = 1, .flags = swap ? LUT_FRAME_CRCB : 0}, fb = fa;
            fb.y = b;
            fb.uv = bc;
            assert(lut_apply_rows(&t, 0, &fa, 0, 1) == LUT_OK && lut_fine_rows(&fine, &fb, 0, 1) == LUT_OK);
            const int most = v < 256 ? 1 : 4;
            for (int k = 0; k < 2; ++k) assert(abs(a[k] - b[k]) <= most && abs(ac[k] - bc[k]) <= most);
            if (!v || v == 255) assert(!memcmp(a, b, 2) && !memcmp(ac, bc, 2));        /* black and white */
        }
    }
    /* a table of one colour gives that colour everywhere, also in the last cells: all weights are 8 together, and no lane
     * and no node outside of the table gets in */
    static const int16_t one[][3] = {{0, 0, 0}, {16320, 16320, 16320}, {16320, 0, 16320}, {0, 16320, 0}, {8192, 6400, 9600}};
    for (uint32_t n = 0; n < sizeof(one) / sizeof(*one); ++n) {
        t.grid = 2;
        for (uint32_t i = 0; i < 8; ++i) for (int k = 0; k < 3; ++k) t.node[i].v[k] = one[n][k];
        memset(&fine, 0xff, sizeof(fine));
        lut_fine_build(&fine, &t);
        for (uint32_t c = 0; c < 65536; ++c) {
            static const uint8_t ys[] = {0, 7, 100, 127, 128, 247, 254, 255};
            uint8_t l[8], ch[8];
            memcpy(l, ys, 8);
            for (int i = 0; i < 8; i += 2) { ch[i] = (uint8_t)c; ch[i + 1] = (uint8_t)(c >> 8); }
            const LutFrame g = {.y = l, .uv = ch, .y_stride = 8, .uv_stride = 8, .width = 8, .height = 1};
            assert(lut_fine_rows(&fine, &g, 0, 1) == LUT_OK);
            for (int i = 0; i < 8; ++i) assert(l[i] == one[n][0] / 64 && ch[i] == one[n][1 + (i & 1)] / 64);
        }
    }
    uint8_t y[8] = {0}, uv[8] = {0};
    LutFrame f = {.y = y, .uv = uv, .y_stride = 4, .uv_stride = 4, .width = 4, .height = 2, .flags = LUT_FRAME_420};
    assert(lut_fine_rows(&fine, &f, 0, 2) == LUT_E_ARG);
    f.flags = 0;
    assert(lut_fine_rows(0, &f, 0, 2) == LUT_E_ARG && lut_fine_rows(&fine, &f, 0, 3) == LUT_E_ARG && lut_fine_rows(&fine, &f, 2, 1) == LUT_E_ARG);
    f.width = 3;
    assert(lut_fine_rows(&fine, &f, 0, 2) == LUT_E_ARG && !lut_frame_is_plain(&f));
    /* few colours and many */
    f = (LutFrame){.y = plane_y, .uv = plane_uv, .y_stride = STRIDE, .uv_stride = STRIDE, .width = W, .height = H};
    shoot();
    assert(!lut_frame_is_plain(&f));
    few_colours();
    assert(lut_frame_is_plain(&f));
    shoot();
}

/* A picture that is encoded again much later, after others in other buffers, still has its one table. */
static uint8_t first_y[sizeof(plane_y)], first_uv[sizeof(plane_uv)];
static const LutFrame whole = {.y = 0, .y_stride = STRIDE, .uv_stride = STRIDE, .width = W, .height = H};
static void in_buffer(uint64_t id) {
    LutFrame f = whole;
    f.y = plane_y;
    f.uv = plane_uv;
    fx_color_lut_picture(&f, id, 1);
}
static void others(uint64_t from, uint32_t n, uint32_t step_) {
    for (uint32_t i = 0; i < n; ++i) { shoot(); keep(); in_buffer(from + i * step_); check_negative(); }
}
static void first_again(void) {
    memcpy(plane_y, first_y, sizeof(first_y));
    memcpy(plane_uv, first_uv, sizeof(first_uv));
    keep(); in_buffer(1);
    assert(same());
}
static void burst(void) {
    make(33, 1);
    load(0);
    shoot(); in_buffer(1);
    memcpy(first_y, plane_y, sizeof(first_y));
    memcpy(first_uv, plane_uv, sizeof(first_uv));
    others(100, 15, 1);
    first_again();
    others(200, 15, 1);     /* the buffers that were not used for longest are forgotten, not this one */
    first_again();
    others(300, 40, 0);     /* one buffer takes one place, however often it is used */
    first_again();
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK);
}

static uint8_t was_y[sizeof(view_y)], was_uv[sizeof(view_uv)];
static void scenery(void) {
    for (uint32_t i = 0; i < sizeof(view_y); ++i) { seed = seed * 1103515245u + 12345u; view_y[i] = (uint8_t)(seed >> 16); }
    for (uint32_t i = 0; i < sizeof(view_uv); ++i) { seed = seed * 1103515245u + 12345u; view_uv[i] = (uint8_t)(seed >> 16); }
    memcpy(was_y, view_y, sizeof(was_y));
    memcpy(was_uv, view_uv, sizeof(was_uv));
}
static void show_table(void) { do assert(view(1) == FX_OK && vs.total == LUT_PREVIEW_STEPS); while (vs.built < vs.total); assert(vs.on); }
/* what was shown last is the table on the scenery, by the definition in lut_preview.h, and the camera's picture is as it was */
static void check_view(const LutTable *t, const Post *p) {
    const uint8_t *y = (const uint8_t *)(uintptr_t)shown.y, *uv = (const uint8_t *)(uintptr_t)shown.uv;
    const uint32_t w = p->size[0], h = p->size[1], ys = p->stride[0], us = p->stride[1];
    assert(!((shown.y | shown.uv) & 63u) && uv >= y + ys * h);
    for (uint32_t r = 0; r < h; r += 2) for (uint32_t x = 0; x < w; x += 2) {
        const uint8_t *c = was_uv + r / 2 * us + x;
        const uint32_t cb = (c[0] + 2u) / 4u, cr = (c[1] + 2u) / 4u, n = r + 1 < h ? 4 : 2;
        uint32_t sum = 0;
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t at = (r + k / 2) * ys + x + k % 2;
            sum += was_y[at];
            assert(y[at] == (lut_sample(t, was_y[at], (cb > 63 ? 63 : cb) * 4, (cr > 63 ? 63 : cr) * 4) & 255u));
        }
        const uint32_t level = (sum + 4 * n) / (8 * n) * 8;
        for (int shift = 8; shift <= 16; shift += 8) {
            uint32_t s = 32;
            for (uint32_t j = 0; j < 2; ++j) for (uint32_t i = 0; i < 2; ++i) {
                const uint32_t b = (c[0] / 8u + i) * 8, d = (c[1] / 8u + j) * 8;
                s += (lut_sample(t, level > 255 ? 255 : level, b > 255 ? 255 : b, d > 255 ? 255 : d) >> shift & 255u) *
                     (i ? c[0] % 8u : 8 - c[0] % 8u) * (j ? c[1] % 8u : 8 - c[1] % 8u);
            }
            assert(uv[r / 2 * us + x + (shift == 16)] == s / 64);
        }
    }
    assert(!memcmp(view_y, was_y, sizeof(was_y)) && !memcmp(view_uv, was_uv, sizeof(was_uv)));
}
static FxResult during_result;
static void begin_now(void) { during_result = begin(0); }
static void rest(void) { pass(300); fx_lut_live_tick(); assert(!fx_lut_live_leaving()); }
static void ask(void) { during_result = view(1); }
static void ask_off(void) { during_result = view(0); }
static void leave(void) { assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK && blocks > 2); }
static void photo(void) { shoot(); keep(); encode(&good); check_negative(); }
static void at_photo(void) { scenery(); assert(look_at(2, &scene)); }

/* How many of n pictures got the table: `work` ms each, and at least that and `idle` ms before the next one. */
static uint32_t pictures_of(uint32_t work, uint32_t idle, uint32_t n) {
    uint32_t done = 0;
    for (; done < n; ++done) {
        pass(idle);
        extra_ticks = 24000u * (work - 1);
        const int other = look_at(2, &scene);
        extra_ticks = 0;
        if (!other) break;
    }
    return done;
}

static void live_view(void) {
    static LutTable t;
    scenery();
    /* without a table there is nothing to show */
    assert(view(1) == FX_STATE && !blocks && view(0) == FX_OK && !vs.on && !look_at(2, &scene));
    make(33, 1);
    table_of(&t);
    load(0);
    assert(!look_at(2, &scene));
    ColorLutLive c = {2, 0};
    assert(call(COLOR_LUT_LIVE, &c, sizeof(c)) == FX_ARGUMENT && call(COLOR_LUT_LIVE, &c, 4) == FX_ARGUMENT);
    c = (ColorLutLive){1, 1};
    assert(call(COLOR_LUT_LIVE, &c, sizeof(c)) == FX_ARGUMENT && blocks == 2);
    for (unsigned i = 0; i < 2; ++i) for (int how = 0; how < 2; ++how) {
        const uint32_t saved = show_live[i];
        const int had = blocks;
        show_live[i] = how ? 0 : show_places[i].stock;
        assert(view(1) == FX_STATE && blocks == had && view(0) == FX_OK && vs.reason == (how ? COLOR_LUT_TAKEN : COLOR_LUT_FAILED));
        show_live[i] = saved;
        assert(begin(0) == FX_OK);              /* photos do not depend on it */
    }
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
    load(0);
    /* nothing is shown until all of the table is ready */
    assert(view(1) == FX_OK && vs.built == 256 && !vs.on && vs.buffers == 3 && blocks == 6 && !look_at(2, &scene));
    show_table();
    /* the finder and the monitor, but not HDMI; the buffers take turns */
    assert(look_at(2, &scene));
    check_view(&t, &scene);
    const uint64_t first = shown.y;
    assert(look_at(2, &scene) && shown.y != first);
    const uint64_t second = shown.y;
    assert(look_at(2, &scene) && shown.y != first && shown.y != second && look_at(2, &scene) && shown.y == first);
    assert(!look_at(1, &scene) && !look_at(3, &scene));
    assert(view(1) == FX_OK && vs.frames == 4 && !vs.skipped && vs.last_size == (VW | VH << 16) && vs.last_us == 1000);
    /* The camera changes to the monitor. The viewfinder may still show one of the buffers: none of them is used for the
     * monitor before nobody can be looking at it, and pictures for both at once do not take turns. */
    assert(!look_at(0, &scene) && look_at(2, &scene) && !look_at(0, &scene));
    pass(250);
    assert(!look_at(0, &scene));
    pass(60);
    assert(look_at(0, &scene) && !look_at(2, &scene) && look_at(0, &scene));
    /* other sizes: monitor, square, a stride wider than the picture, an odd height */
    static const uint16_t sizes[][3] = {{720, 480, 736}, {682, 682, 704}, {960, 641, 1024}, {640, 424, 640}};
    for (unsigned i = 0; i < 4; ++i) {
        Post p = scene;
        p.size[0] = sizes[i][0]; p.size[1] = sizes[i][1];
        p.stride[0] = p.stride[1] = sizes[i][2];
        p.crop[0] = p.crop[1] = 16; p.crop[2] = p.size[0]; p.crop[3] = p.size[1];
        scenery();
        assert(look_at(0, &p));
        check_view(&t, &p);
    }
    Post p = scene;
    p.has_crop = 0; p.crop[2] = 9999;
    pass(300);
    assert(look_at(2, &p));
    /* everything else is shown as it is */
    static const struct { uint32_t why, at, bytes; uint64_t value; } wrong[] = {
        {COLOR_LUT_SKIP_FORMAT, offsetof(Post, kind), 4, 1}, {COLOR_LUT_SKIP_FORMAT, offsetof(Post, kind), 4, 0x10000},
        {COLOR_LUT_SKIP_FORMAT, offsetof(Post, format), 4, 5}, {COLOR_LUT_SKIP_FORMAT, offsetof(Post, format), 4, 0x10004},
        {COLOR_LUT_SKIP_SIZE, offsetof(Post, has_size), 1, 0}, {COLOR_LUT_SKIP_SIZE, offsetof(Post, size), 2, VW - 1},
        {COLOR_LUT_SKIP_SIZE, offsetof(Post, size), 2, 160}, {COLOR_LUT_SKIP_SIZE, offsetof(Post, size), 2, VW + 32},
        {COLOR_LUT_SKIP_SIZE, offsetof(Post, size) + 2, 2, 100},
        {COLOR_LUT_SKIP_SIZE, offsetof(Post, size) + 2, 2, 768}, {COLOR_LUT_SKIP_SIZE, offsetof(Post, crop) + 4, 2, VW + 2},
        {COLOR_LUT_SKIP_SIZE, offsetof(Post, crop) + 6, 2, VH + 2},
        {COLOR_LUT_SKIP_SIZE, offsetof(Post, stride), 2, VW - 32}, {COLOR_LUT_SKIP_SIZE, offsetof(Post, stride) + 2, 2, VW - 32},
        {COLOR_LUT_SKIP_SIZE, offsetof(Post, stride), 2, VW + 8}, {COLOR_LUT_SKIP_SIZE, offsetof(Post, stride) + 2, 2, VW + 8},
        {COLOR_LUT_SKIP_MEMORY, offsetof(Post, y), 8, 0}, {COLOR_LUT_SKIP_MEMORY, offsetof(Post, uv), 8, 0},
        {COLOR_LUT_SKIP_MEMORY, offsetof(Post, y), 8, VIEW_Y + 16}, {COLOR_LUT_SKIP_MEMORY, offsetof(Post, uv), 8, VIEW_UV + 16},
        {COLOR_LUT_SKIP_MEMORY, offsetof(Post, uv), 8, VIEW_Y + VW * VH - 32}, {COLOR_LUT_SKIP_MEMORY, offsetof(Post, y), 8, VIEW_UV + 64},
        {COLOR_LUT_SKIP_MEMORY, offsetof(Post, y), 8, VIEW_Y | UINT64_C(1) << 40}};
    assert(view(1) == FX_OK && !vs.skipped);
    for (unsigned i = 0; i < sizeof(wrong) / sizeof(*wrong); ++i) {
        p = scene;
        memcpy((uint8_t *)&p + wrong[i].at, &wrong[i].value, wrong[i].bytes);
        assert(!look_at(2, &p) && view(1) == FX_OK && vs.skip == wrong[i].why && vs.skipped == i + 1);
    }
    p = scene;                                  /* 16:9 looks like a movie; 5:3 is the widest picture */
    p.size[1] = p.crop[3] = 576;
    assert(!look_at(2, &p) && view(1) == FX_OK && vs.skip == COLOR_LUT_SKIP_SIZE);
    p.size[1] = p.crop[3] = 616;
    assert(look_at(2, &p));
    uncached = 1;
    assert(!look_at(2, &scene) && view(1) == FX_OK && vs.skip == COLOR_LUT_SKIP_MEMORY);
    uncached = 0;
    p = scene;
    unreadable = &p;
    assert(fx_z502_color_lut_show(2, &p) == (UINT64_C(77) << 32 | 2) && fx_z502_color_lut_show(0, 0) == UINT64_C(77) << 32);
    assert(view(1) == FX_OK && vs.skip == COLOR_LUT_SKIP_UNREADABLE);
    unreadable = 0;
    assert(look_at(2, &scene) && view(1) == FX_OK && vs.skip == COLOR_LUT_SKIP_NONE);

    /* another table: the camera's own colours until it is ready here too, never the old table */
    make(33, 2);
    table_of(&t);
    load(0);
    assert(!look_at(2, &scene) && view(1) == FX_OK && vs.built == 256);
    show_table();
    scenery();
    assert(look_at(2, &scene));
    check_view(&t, &scene);
    /* a table that is not accepted changes nothing */
    assert(begin(0) == FX_OK && call(COLOR_LUT_COMMIT, &(ColorLutCommit){0, 0}, 8) == FX_INTEGRITY && look_at(2, &scene));
    /* Off gives the memory of live view back, and photos keep the table. The display still has the last picture: its
     * buffer goes when the camera's own picture has been there for a while */
    const Post last = shown;
    const uint8_t seen = *(const uint8_t *)(uintptr_t)last.y;
    assert(view(0) == FX_OK && !vs.on && !vs.built && vs.buffers == 3 && blocks == 5);
    pass(150);
    fx_lut_live_tick();
    assert(blocks == 5 && *(const uint8_t *)(uintptr_t)last.y == seen);     /* nothing came after it yet */
    assert(!look_at(1, &scene) && !look_at(0, &scene) && blocks == 5);      /* HDMI is another display, and so is the monitor */
    assert(!look_at(2, &scene) && blocks == 2 && !fx_lut_live_leaving());
    show_table();
    assert(look_at(2, &scene) && view(0) == FX_OK && !look_at(2, &scene) && blocks == 5);
    pass(100);
    fx_lut_live_tick();
    assert(blocks == 2);
    /* on again before that: the same buffers, no others */
    show_table();
    assert(look_at(2, &scene) && view(0) == FX_OK && blocks == 5);
    show_table();
    assert(vs.buffers == 3 && blocks == 6 && look_at(2, &scene) && !fx_lut_live_leaving());
    check_view(&t, &scene);
    /* no more pictures, for instance in a menu: the tick alone */
    assert(view(0) == FX_OK && blocks == 5);
    rest();
    assert(blocks == 2);

    /* little memory: two buffers will do, one will not */
    heap_left = 5;
    show_table();
    assert(vs.buffers == 2 && look_at(2, &scene) && (p = shown, look_at(2, &scene)) && shown.y != p.y && look_at(2, &scene) && shown.y == p.y);
    /* photos come first: live view gives way to a new table */
    assert(begin(0) == FX_OK && !look_at(2, &scene) && !fx_lut_live_on());
    assert(chunks() == FX_OK && commit() == FX_OK && view(0) == FX_OK);
    rest();
    assert(blocks == 2);
    /* in the middle of a picture, or while the display has it: in a moment, not "no memory" */
    show_table();
    during = begin_now;                         /* before the first line of it: the camera's own picture */
    assert(!look_at(2, &scene) && during_result == FX_BUSY && !fx_lut_live_on() && begin(0) == FX_OK);
    assert(chunks() == FX_OK && commit() == FX_OK);
    show_table();
    during = begin_now;
    later = 1;
    assert(look_at(2, &scene) && during_result == FX_BUSY && !fx_lut_live_on() && begin(0) == FX_OK);
    assert(chunks() == FX_OK && commit() == FX_OK && view(0) == FX_OK);
    rest();
    show_table();
    assert(look_at(2, &scene));
    heap_left = 4;
    assert(begin(0) == FX_BUSY && begin(0) == FX_BUSY && blocks == 4);
    pass(300);
    assert(begin(0) == FX_OK && blocks == 3);
    assert(chunks() == FX_OK && commit() == FX_OK && blocks == 2);
    heap_left = 1;                              /* there is really none */
    assert(begin(0) == FX_BUDGET);
    heap_left = 99;                             /* that took the cache; the next table brings it back */
    assert(begin(0) == FX_OK && chunks() == FX_OK && commit() == FX_OK && blocks == 2);
    heap_left = 4;
    assert(view(1) == FX_BUDGET && blocks == 2);
    heap_left = 2;
    assert(view(1) == FX_BUDGET && blocks == 2);
    heap_left = 99;
    show_table();

    /* a request in the middle of a live view picture, live view in the middle of a photo, and the reverse */
    during = ask;
    assert(look_at(2, &scene) && during_result == FX_OK && vs.on);      /* a question does not wait */
    during = ask_off;
    assert(look_at(2, &scene) && during_result == FX_BUSY && view(1) == FX_OK && vs.on);
    make(33, 1);
    load(0);
    show_table();
    during = at_photo;
    photo();
    during = photo;
    assert(look_at(2, &scene));
    /* leaving in the middle: this picture is finished, then everything is given back */
    during = leave;
    later = 1;
    assert(look_at(2, &scene) && blocks == 3 && !fx_lut_live_on());
    pass(100);
    assert(!look_at(2, &scene) && !blocks);     /* without a tick: the main switch is off */
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK && !look_at(2, &scene));
    load(0);
    show_table();
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks && !look_at(2, &scene));
    load(0);
    show_table();
    assert(look_at(2, &scene) && call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && blocks == 3);
    pass(300);
    fx_z63_module_services_tick();
    assert(!blocks);
    load(0);
    show_table();
    fx_z63_module_services_stop_all();
    assert(!blocks && !look_at(2, &scene) && dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);

    /* A third of the time is fine, for as long as it takes. So is a slow picture now and then, or few pictures. */
    load(0);
    show_table();
    assert(pictures_of(10, 10, 1000) == 1000 && pictures_of(200, 260, 100) == 100);
    for (int i = 0; i < 200; ++i) assert(pictures_of(i % 20 ? 5 : 60, 20, 1) == 1);
    /* Too much of it for a second: off, without its memory. It stays off until there is a new table or the user asks again. */
    static const uint32_t loads[][2] = {{14, 5}, {40, 0}, {7, 1}};
    for (unsigned i = 0; i < 3; ++i) for (int how = 0; how < 3; ++how) {
        const uint32_t n = pictures_of(loads[i][0], loads[i][1], 1000);
        assert(n * (2 * loads[i][0] + loads[i][1]) > 900 && n * (2 * loads[i][0] + loads[i][1]) < 2200);
        assert(!fx_lut_live_on() && (blocks == 5 || loads[i][0] > 30));
        pass(100);
        assert(!look_at(2, &scene) && blocks == 2);
        for (int again_ = 0; again_ < 3; ++again_)
            assert(view(1) == FX_OK && !vs.on && !vs.built && !vs.buffers && vs.skip == COLOR_LUT_SKIP_SLOW && blocks == 2 && !look_at(2, &scene));
        photo();
        if (how) load(0);
        else assert(view(0) == FX_OK);
        show_table();
        assert(look_at(2, &scene));
    }
    /* every second picture is slow */
    uint32_t n = 0;
    while (n < 1000 && pictures_of(n % 2 ? 40 : 1, 0, 1)) ++n;
    assert(n > 10 && n < 60 && !fx_lut_live_on());
    rest();
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
}

static void rollback(void) {
    for (int how = 0; how < 4; ++how) {
        load(0);
        assert(begin(0) == FX_OK && chunk(0, 636) == FX_OK);
        shoot(); keep();
        if (how == 0) { during = busy; encode(&good); check_negative(); }
        assert(dispatch(FX_RESOURCE_PANIC, 8, 0, 0, 0) == FX_OK && fx_color_lut_wanted());
        if (how == 0) assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
        if (how == 1) assert(dispatch(FX_RESOURCE_PANIC, 7, 0, 0, 0) == FX_OK);
        if (how == 2) fx_z63_module_services_stop_all();
        if (how == 3) { during = detach; encode(&good); check_negative(); }     /* finishes, then lets go */
        assert(!blocks && !fx_color_lut_wanted() && query() == FX_STALE);
        shoot(); keep(); encode(&good);
        assert(same());
        assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
        assert(chunk(636, 6) == FX_STATE && query() == FX_OK && !st.active_grid && !st.staged);
    }
}

#ifdef LUT_PAIR_STUB
#include "lut_pair.h"
static int pair_steady;
int fx_lut_pair_steady(void) { return pair_steady; }
int fx_lut_pair_picture(const LutFine *fine, const LutFrame *f) { (void)fine; (void)f; return 0; }
void fx_lut_pair_end(uint32_t all_us) { (void)all_us; }
void fx_lut_pair_drop(void) {}
int fx_lut_pair_quiet(void) { return 1; }
int fx_lut_pair_leave(void) { return 1; }
void fx_z502_lut_pair_tick(void);
void fx_z502_lut_pair_tick(void) {}
#endif
#include "z50ii_lut_grade_host.h"

static uint32_t log_at;
static void log_during(void) {      /* a picture is being processed: all other requests have to wait */
    busy();
    assert(read_log(1, log_at) == FX_OK && page.on && !page.count && page.next == log_at);
}
/* the only new entry */
static const ColorLutLogEntry *new_entry(void) {
    assert(read_log(1, log_at) == FX_OK && page.count == 1 && !page.lost && page.entry[0].number == log_at && page.next == log_at + 1);
    log_at = page.next;
    return page.entry;
}
static void logging(void) {
    static const uint8_t path_of[5] = {COLOR_LUT_PATH_MAIN, COLOR_LUT_PATH_PREVIEW, COLOR_LUT_PATH_MEDIUM, COLOR_LUT_PATH_SMALL, COLOR_LUT_PATH_MAIN_ALT};
    static const uint32_t named[5] = {0x40e79e58, 0x40e7aa68, 0x40e7b0ec, 0x40e7b380, 0x40e7e1ec};
    const ColorLutLogEntry *e;
    ColorLutLog bad = {2, 0};
    assert(call(COLOR_LUT_LOG, &bad, sizeof(bad)) == FX_ARGUMENT && call(COLOR_LUT_LOG, &bad, 4) == FX_ARGUMENT);
    /* nothing before somebody wants it */
    shoot(); keep(); encode(&good);
    assert(read_log(0, 1) == FX_OK && !page.on && !page.count && page.next == 1);
    encode(&good);
    assert(read_log(1, 0) == FX_OK && page.on && !page.count && page.next == 1);
    log_at = 1;
    assert(read_log(1, 77) == FX_OK && page.next == 1 && !page.lost);      /* numbers of another day */

    /* the camera's own colours */
    encoder_ms = 40;
    for (int i = 0; i < 5; ++i) {
        const uint32_t ms = (uint32_t)(now / 24000u);
        caller = named[i];
        assert(places[i].site == named[i]);
        encode(&good);
        assert(same());
        e = new_entry();
        assert(e->path == path_of[i] && e->mode == COLOR_LUT_MODE_OFF && e->result == COLOR_LUT_RESULT_PLAIN && e->engine == 3);
        assert(e->start_ms >= ms && e->start_ms <= ms + 2 && !e->lut_us && e->encode_us >= 40000 && e->encode_us < 43000);
        assert(e->size == (W | H << 16) && e->format == 1 && !e->crc32 && e->buffer == (uint32_t)DMA_Y);
    }
    caller = 0x40e79e5c;
    encode(&good);
    assert(new_entry()->path == COLOR_LUT_PATH_OTHER);
    caller = named[0];
    unreadable = &good;
    encode(&good);
    e = new_entry();
    assert(!e->size && !e->buffer && e->result == COLOR_LUT_RESULT_PLAIN);
    unreadable = 0;

    /* a table: also the time that it takes, once for each picture */
    make(17, 1);
    load(0);
    shoot(); keep();
    during = log_during;
    later = 3;
    extra_ticks = 24000 * 7;
    encode(&good);
    extra_ticks = 0;
    assert(!during);
    check_negative();
    e = new_entry();
    assert(e->mode == COLOR_LUT_MODE_TABLE && e->result == COLOR_LUT_SKIP_NONE && e->crc32 == crc() && e->crc32 == st.active_crc32);
    assert(e->lut_us >= 7000 && e->encode_us >= 40000);
    encode(&good);
    check_negative();
    e = new_entry();
    assert(e->result == COLOR_LUT_RESULT_REPEATED && e->lut_us >= 1000 && e->lut_us < 9000 && e->encode_us >= 40000 && e->encode_us < 42000);
    Source odd = good;
    odd.format = 3;
    encode(&odd);
    e = new_entry();
    assert(e->result == COLOR_LUT_SKIP_FORMAT && e->format == 3 && e->mode == COLOR_LUT_MODE_TABLE);
    odd = good;
    odd.left = 2;
    encode(&odd);
    assert(new_entry()->result == COLOR_LUT_SKIP_SIZE);
    uncached = 1;
    encode(&good);
    uncached = 0;
    assert(new_entry()->result == COLOR_LUT_SKIP_MEMORY);
    unreadable = &good;
    encode(&good);
    unreadable = 0;
    assert(new_entry()->result == COLOR_LUT_SKIP_UNREADABLE);

    /* a grade: the encoder finds finished colours, the count says that the hardware had them */
    const ColorLutGrade g = grade_of(5);
    static Photo photo_;
    Colours h = own;
    wire_grade(&g);
    assert(begin_grade() == FX_OK && chunks() == FX_OK && commit() == FX_OK);
    shoot(); keep(); encode(&good);
    assert(same());
    e = new_entry();
    assert(e->mode == COLOR_LUT_MODE_GRADE && e->result == COLOR_LUT_RESULT_PLAIN && e->crc32 == crc() && !e->lut_us);
    const uint32_t had = e->graded, not = e->not_graded;
    photo_step(&photo_, 1, 1, 0, &h);
    photo_step(&photo_, 1, 2, 0, &h);
    encode(&good);
    e = new_entry();
    assert(e->graded == (uint16_t)(had + 1) && e->not_graded == not);
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK);
    encode(&good);
    e = new_entry();
    assert(e->mode == COLOR_LUT_MODE_OFF && !e->crc32);
    encoder_ms = 0;

    /* more than one page, and more than is kept */
    for (int n = 0; n < 3; ++n) {
        static const uint32_t many[3] = {COLOR_LUT_LOG_PAGE, COLOR_LUT_LOG_KEPT, COLOR_LUT_LOG_KEPT + 9};
        const uint32_t first = log_at;
        uint32_t got = 0, lost = 0;
        for (uint32_t i = 0; i < many[n]; ++i) encode(&good);
        do {
            assert(read_log(1, log_at) == FX_OK);
            lost += page.lost;
            for (uint32_t i = 0; i < page.count; ++i) assert(page.entry[i].number == first + lost + got++);
            log_at = page.next;
        } while (page.count == COLOR_LUT_LOG_PAGE);
        assert(got + lost == many[n] && lost == (n == 2 ? 9u : 0u) && log_at == first + many[n]);
        /* a reply that got lost: the same again */
        assert(read_log(1, log_at - 3) == FX_OK && page.count == 3 && page.entry[0].number == log_at - 3);
    }
    /* off, and what was recorded before that can still be had */
    encode(&good);
    assert(read_log(0, log_at) == FX_OK && !page.on && page.count == 1);
    encode(&good);
    assert(read_log(0, log_at) == FX_OK && page.count == 1);
    log_at = page.next;
    /* it ends with the module, however that ends, and the numbers go on */
    for (int how = 0; how < 3; ++how) {
        assert(read_log(1, log_at) == FX_OK && !page.count);
        encode(&good);
        if (how == 0) assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
        if (how == 1) assert(dispatch(FX_RESOURCE_PANIC, 7, 0, 0, 0) == FX_OK);
        if (how == 2) fx_z63_module_services_stop_all();
        encode(&good);
        assert(read_log(1, log_at) == FX_STALE && dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
        encode(&good);
        (void)new_entry();
    }
    assert(read_log(0, 0) == FX_OK && !blocks);
}

int main(void) {
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 8, 0, 0, 0) == FX_BUSY && dispatch(FX_RESOURCE_CALL, 8, COLOR_LUT_QUERY, 0, 0) == FX_STALE);
    assert(!fx_z502_photo_ms());
    protocol();
    assert(!fx_z502_photo_ms());
    pictures();
    prepared();
    const uint32_t ago = fx_z502_photo_ms();
    pass(5000);
    assert(ago && fx_z502_photo_ms() >= ago + 5000u && fx_z502_photo_ms() < ago + 5100u);
    burst();
    live_view();
    rollback();
    grades();
    logging();
    return 0;
}
#else
/* Two encoder tasks against a module that loads, restores and leaves. A picture is either done or as it was. */
#include <pthread.h>
#include "z50ii_lut_grade_host.h"
static _Atomic int finished;
static void *camera(void *arg) {
    seed = (uint32_t)(uintptr_t)arg;
    for (int i = 0; i < 60 || !finished; ++i) {
        shoot(); keep(); encode(&good);
        if (!same()) check_negative();
    }
    return 0;
}
static _Atomic unsigned seen_live;
static void *viewer(void *arg) {
    (void)arg;
    for (uint32_t i = 0; i < sizeof(view_y); ++i) view_y[i] = (uint8_t)(60 + i * 7 % 120);
    for (uint32_t i = 0; i < sizeof(view_uv); ++i) view_uv[i] = (uint8_t)(110 + i * 5 % 36);
    while (!finished) {
        if (!look_at(2, &scene)) { pass(33); sched_yield(); continue; }
        const uint8_t *y = (const uint8_t *)(uintptr_t)shown.y, *uv = (const uint8_t *)(uintptr_t)shown.uv;
        for (uint32_t i = 0; i < VW * VH; i += 3) assert(abs(y[i] - (255 - view_y[i])) <= 2);
        for (uint32_t i = 0; i < VW * VH / 2; i += 3) assert(abs(uv[i] - (256 - view_uv[i])) <= 2);
        ++seen_live;
        pass(33);
    }
    return 0;
}
/* Each photo has one grade as a whole, or none. Live view may change between its pictures, not within a table. */
static _Atomic unsigned graded_photos, graded_views, turns[2];
static void *photographer(void *arg) {
    static _Thread_local Photo p[3];
    const int back = (int)(uintptr_t)arg;
    Colours h[3];
    for (int i = 0; i < 2000 || !finished; ++i, ++turns[back]) {
        h[i % 3] = own;
        photo_step(p + i % 3, back, 1, 0, h + i % 3);
        if (i % 7 == 0) sched_yield();
        if (i < 2) continue;
        const int k = (i + 1) % 3;      /* two behind */
        photo_step(p + k, back, 2, 0, h + k);
        const uint32_t which = showing(h + k);
        assert(which != ~0u && (back || which != 120));     /* that is for live view, and for photos in a row in place of the table */
        graded_photos += which != 0;
    }
    return 0;
}
static void *finder(void *arg) {
    (void)arg;
    Colours h[2] = {own, own};
    for (uint32_t i = 0; !finished; ++i) {
        live_picture(h, i / 64 & 1, 0);
        graded_views += showing(h) && showing(h) != ~0u;
        for (int c = 1; c < 3; ++c) for (int k = 0; k < 65; k += 64) assert(h[0].curve[c][k] == h[0].curve[0][k] );
        if (i % 16 == 0) sched_yield();
    }
    for (int i = 0; i < 4; ++i) live_picture(h, 0, 0);
    assert(showing(h) != ~0u);
    return 0;
}
static uint32_t log_from, log_seen, log_lost, log_modes;
/* only one task makes requests, as in the camera */
static void read_all(void) {
    do {
        assert(read_log(1, log_from) == FX_OK);
        log_from += page.lost;
        log_lost += page.lost;
        for (uint32_t i = 0; i < page.count; ++i) {
            const ColorLutLogEntry *e = page.entry + i;
            assert(e->number >= log_from && e->size == (W | H << 16) && e->format == 1 && e->buffer == (uint32_t)DMA_Y && e->engine == 3);
            assert(e->mode <= COLOR_LUT_MODE_GRADE && (e->result == COLOR_LUT_SKIP_NONE || e->result == COLOR_LUT_RESULT_PLAIN));
            log_from = e->number + 1;
            log_modes |= 1u << e->mode;
            ++log_seen;
        }
        log_from = page.next;
    } while (page.count == COLOR_LUT_LOG_PAGE);
}
/* the log alone, with many more pictures than there is room for: an entry is whole or not there */
static _Atomic int writing;
static uint32_t writes;
static void *writer(void *arg) {
    for (uint32_t i = 0; i < writes; ++i) {
        const uint32_t v = i * 2u + (uint32_t)(uintptr_t)arg;
        ColorLutLogEntry e = {.start_ms = v, .lut_us = v, .encode_us = v, .size = v, .format = v, .crc32 = v, .buffer = v};
        fx_lut_log_add(&e);
    }
    --writing;
    return 0;
}
/* returns how many were lost */
static uint32_t whole_entries(uint32_t each) {
    pthread_t t[2];
    uint32_t from, got = 0, lost = 0, before = 0;
    assert(read_log(1, 0) == FX_OK);
    from = page.next;
    writing = 2;
    writes = each;
    for (uintptr_t i = 0; i < 2; ++i) assert(!pthread_create(&t[i], 0, writer, (void *)i));
    for (int left = 1; left;) {
        left = writing;
        do {
            assert(read_log(1, from) == FX_OK);
            for (uint32_t i = 0; i < page.count; ++i) {
                const ColorLutLogEntry *e = page.entry + i;
                assert(e->number > before && e->lut_us == e->start_ms && e->encode_us == e->start_ms && e->size == e->start_ms &&
                       e->format == e->start_ms && e->crc32 == e->start_ms && e->buffer == e->start_ms);
                before = e->number;
            }
            got += page.count;
            lost += page.lost;
            assert(page.next == from + page.count + page.lost);
            from = page.next;
        } while (page.count == COLOR_LUT_LOG_PAGE);
    }
    for (int i = 0; i < 2; ++i) pthread_join(t[i], 0);
    assert(got + lost == 2 * each);
    return lost;
}
static FxResult watch_too(void) { return view(1); }
static FxResult again(FxResult (*f)(void)) { FxResult r; while ((r = f()) == FX_BUSY) sched_yield(); return r; }
static FxResult begin0(void) { return begin(0); }
static FxResult restore(void) { return call(COLOR_LUT_RESTORE, 0, 0); }
#ifdef Z502_LUT_PAIR
#include "power_status.h"
void power_status_read(PowerReading *out) { *out = (PowerReading){PORT_POWER_BATTERY, 80, 0}; }
#include "lut_pair.h"
/* the second core: often late, and it hangs while `hang` is set */
static LutPairRoom room;
static _Atomic uint32_t rung, hang, hangs;
static _Thread_local int is_helper;
uint32_t fx_lut_pair_core(void) { return (uint32_t)is_helper; }
void fx_lut_pair_pause(void) { sched_yield(); }
void fx_lut_pair_wake(void) { ++rung; }
uint32_t fx_test_pair_start(uint32_t priority);
uint32_t fx_test_pair_start(uint32_t priority) { return priority; }
uint64_t fx_lut_pair_shared(const void *memory, uint64_t bytes) {
    static _Thread_local uint32_t n;
    assert(memory && bytes);
    if (is_helper) {
        if (++n % 13 == 0) for (uint32_t i = n % 7; i; --i) (void)fx_color_lut_wait();
        while (hang) { hangs = 1; (void)fx_color_lut_wait(); }
        hangs = 0;
    }
    return (uintptr_t)memory;
}
static void *second_core(void *arg) {
    is_helper = 1;
    for (uint32_t heard = 0;; ) {
        while (rung == heard) sched_yield();
        heard = rung;
        fx_lut_pair_help();
    }
    return arg;
}
static uint32_t at;
static FxResult next(void);
static void recipe(uint32_t grid) {
    make(grid, 1);
    assert(begin(0) == FX_OK);
    for (at = 0; at < wire_bytes; at += 636) assert(next() == FX_OK);
    assert(commit() == FX_OK);
}
/* It hangs with the first table in its hands. Every photo is made, recipes change and end, and the table that it may be
 * reading is given back only when it is out. */
static void second_core_hangs(void) {
    static const uint32_t changes[] = {17, 9, 33};
    const int had = blocks;
    recipe(9);
    hang = 1;
    while (!hangs) { shoot(); keep(); encode(&good); check_negative(); }
    for (uint32_t i = 0; i < 3; ++i) {
        recipe(changes[i]);
        shoot(); keep(); encode(&good); check_negative();
    }
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !fx_lut_pair_quiet() && blocks == had + 1);
    shoot(); keep(); encode(&good);
    assert(same());
    fx_color_lut_stop();                        /* switching off does not wait for ever either */
    assert(!fx_lut_pair_quiet() && blocks == had + 1);
    hang = 0;
    while (!fx_lut_pair_leave()) {}
    assert(query() == FX_OK && blocks == had);
    recipe(9);
    shoot(); keep(); encode(&good); check_negative();
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && blocks == had);
}
#else
static uint32_t at;
#endif
static FxResult next(void) { return chunk(at, wire_bytes - at < 636 ? wire_bytes - at : 636); }
int main(void) {
    pthread_t t[6];
#ifdef Z502_LUT_PAIR
    assert(!pthread_create(&t[0], 0, second_core, 0));
    fx_lut_pair_ready(&room);
    fx_lut_pair_mode_set(LUT_PAIR_ON);
#endif
    neutral();
    make(9, 1);
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK && read_log(1, 0) == FX_OK);
#ifdef Z502_LUT_PAIR
    second_core_hangs();
    make(9, 1);
    const int with_log = getenv("LOG") != 0;    /* it has nothing to do with the second core */
#else
    const int with_log = 1;
#endif
    assert(!with_log || whole_entries(300000) < 599000);
    for (int i = 0; with_log && i < 1000; ++i) assert(!whole_entries(COLOR_LUT_LOG_KEPT / 2));     /* room for all: none is lost */
    assert(read_log(1, 0) == FX_OK);
    log_from = page.next;
    const uint32_t log_first = log_from;
    for (uintptr_t i = 0; i < 2; ++i) assert(!pthread_create(&t[i], 0, camera, (void *)(i + 1)));
    assert(!pthread_create(&t[2], 0, viewer, 0));
    for (uintptr_t i = 0; i < 2; ++i) assert(!pthread_create(&t[3 + i], 0, photographer, (void *)i));
    assert(!pthread_create(&t[5], 0, finder, 0));
    for (int i = 0; i < 40; ++i) {
        for (uint32_t k = 0; k < 12; ++k) {
            const ColorLutGrade g = grade_of(1 + (uint32_t)i * 12 % 100 + k);
            wire_grade(&g);
            assert(again(begin_grade) == FX_OK);
            for (at = 0; at < wire_bytes; at += 636) assert(again(next) == FX_OK);
            assert(again(commit) == FX_OK && st.active_grid == 1);
            if (k % 3 == 0) assert(again(watch_too) == FX_OK);
            read_all();
            /* somebody chooses in the menu: a photo never sees three other grades between its steps */
            const unsigned had[2] = {turns[0], turns[1]};
            while (turns[0] - had[0] < 3 || turns[1] - had[1] < 3) sched_yield();
        }
        if (i % 5 == 4) {                       /* one for live view alone, which stays there with the table */
            const ColorLutGrade g = grade_of(120);
            wire_grade(&g);
            grade_domain = COLOR_LUT_DOMAIN_LIVE;
            assert(again(begin_grade) == FX_OK);
            for (at = 0; at < wire_bytes; at += 636) assert(again(next) == FX_OK);
            assert(again(commit) == FX_OK && st.active_grid == 1);
            grade_domain = COLOR_LUT_DOMAIN_PHOTO;
        }
        make(9, 1);
        assert(again(begin0) == FX_OK);
        for (at = 0; at < wire_bytes; at += 636) assert(again(next) == FX_OK);
        assert(again(commit) == FX_OK && st.active_grid == 9);
        if (i % 5 == 4) assert(again(watch_too) == FX_OK && vs.on && vs.total == 1 && !fx_lut_live_on());
        else if (i % 4) {
            const unsigned had = seen_live;
            do assert(again(watch_too) == FX_OK); while (vs.built < vs.total);
            assert(vs.on);
            if (i % 4 == 1) while (seen_live < had + 3) sched_yield();
        }
        if (i % 3 == 1) assert(again(restore) == FX_OK);
        if (i % 3 == 2) {
            assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
            assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
        }
    }
    finished = 1;
    for (int i = 0; i < 6; ++i) pthread_join(t[i], 0);
    read_all();
    assert(log_seen > 40 && log_modes == 7 && log_from == log_first + log_seen + log_lost);
    assert(graded_photos > 100 && graded_views > 20);
    assert(seen_live > 20 && query() == FX_OK && st.applied > 0 && !st.skipped);
#ifdef Z502_LUT_PAIR
    LutPairCount n;
    printf("pictures %u, with two cores ", fx_lut_pair_entries(&n));
    printf("%u, pieces %u, by the helper %u, taken back %u, wrong %u, late %u\n", n.both, n.pieces, n.helped, n.back, n.wrong, n.late);
    assert(!n.wrong && n.helped);
#endif
    assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
    pass(300);
    fx_lut_live_tick();
    assert(!blocks);
    return 0;
}
#endif
