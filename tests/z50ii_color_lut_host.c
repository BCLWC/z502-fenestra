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

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
int fx_z63_port_master_on(void) { return 1; }
uint64_t fx_z502_color_lut_encode(uint32_t engine, void *params);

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
static const void *unreadable;
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    for (unsigned i = 0; i < 5; ++i)
        if (at == places[i].site) { assert(bytes == 4); return (const uint8_t *)&live[i]; }
    return at == (uintptr_t)unreadable ? 0 : (const uint8_t *)(uintptr_t)at;
}

static _Thread_local uint8_t plane_y[STRIDE * H + 64], plane_uv[STRIDE * H + 64];
static _Thread_local int uncached;
uint8_t *fx_test_cached(uint64_t dma, uint64_t bytes) {
    assert(bytes == STRIDE * H);
    /* also gives memory for addresses that the adapter has to refuse by itself */
    return uncached ? 0 : dma == DMA_Y || dma > DMA_UV ? plane_y : plane_uv;
}
static _Atomic unsigned encodes;
uint64_t fx_test_encode(uint32_t engine, void *params) {
    ++encodes;
    return ((uint64_t)engine << 32) + (uintptr_t)params % 1000u;
}

static _Atomic int blocks, heap_left = 99;
static _Atomic uint32_t largest_block = UINT32_MAX;
void *fx_color_lut_take(uint32_t bytes) {
    if (heap_left <= blocks || bytes > largest_block) return 0;
    ++blocks;
    return malloc(bytes);
}
void fx_color_lut_give(void *memory) { --blocks; free(memory); }
#ifdef LUT_THREADS
#include <sched.h>
#include <time.h>
int fx_color_lut_wait(void) {
    const struct timespec tick = {.tv_nsec = 1000000};
    nanosleep(&tick, 0);
    return 1;
}
#else
int fx_color_lut_wait(void) { return 0; }
#endif
static void (*during)(void);    /* runs while a picture is being processed */
uint64_t fx_test_ticks(void) {
    static _Atomic uint64_t now;
    if (during) { void (*f)(void) = during; during = 0; f(); }
    return now += 24000;
}

/* ---- the module ---- */
static ColorLutStatus st;
static FxResult dispatch(uint32_t op, uint64_t token, uint32_t sub, const void *data, uint32_t n) {
    FxNamedBinding b = {.bytes = SLOT};
    static uint64_t cookie;
    FxServiceRequest q = {.bytes = n};
    FxServiceReply a = {0};
    q.arg[2] = sub;
    if (n) memcpy(q.data, data, n);
    FxResult r = fx_z63_module_service_resource(0, op, &b, 0, token, &cookie, &q, &a);
    if (op == FX_RESOURCE_CALL && r == FX_OK && sub != COLOR_LUT_STAGE_CHUNK) {
        assert(a.bytes == sizeof(st));
        memcpy(&st, a.data, sizeof(st));
    } else assert(!a.bytes);
    return r;
}
static FxResult call(uint32_t sub, const void *data, uint32_t n) { return dispatch(FX_RESOURCE_CALL, 7, sub, data, n); }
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
    assert(st.kinds == 2 && st.domains == 1 && st.grid_max == 33);
    make(17, 1);
    for (int field = 0; field < 6; ++field) {
        ColorLutBegin b = {COLOR_LUT_KIND_3D_YCC, COLOR_LUT_DOMAIN_PHOTO, 17, wire_bytes, 0, 0};
        const uint32_t wrong[6] = {2, 3, 34, wire_bytes - 6, 2, 1};
        const FxResult want[6] = {FX_CAPABILITY, FX_CAPABILITY, FX_CAPABILITY, FX_ARGUMENT, FX_ARGUMENT, FX_ARGUMENT};
        ((uint32_t *)&b)[field] = wrong[field];
        assert(call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b)) == want[field]);
        assert(call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b) - 4) == FX_ARGUMENT);
    }
    assert(call(0, 0, 0) == FX_ARGUMENT && call(6, 0, 0) == FX_ARGUMENT && call(COLOR_LUT_QUERY, wire, 4) == FX_ARGUMENT);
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

static void pictures(void) {
    /* off: not even looked at */
    unreadable = &good;
    shoot(); keep(); encode(&good);
    assert(same() && query() == FX_OK && !st.applied && !st.skipped);
    unreadable = 0;
    make(33, 1);
    load(0);
    assert(st.active_grid == 33 && st.active_crc32 == crc() && st.generation == 1 && !st.staged);
    assert(st.cache_bytes == 1u << 20 && blocks == 2);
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
    assert(st.active_grid == 17 && blocks == 2);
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

    /* no room for the cache: the same picture, only slower */
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !st.active_grid && !st.active_crc32 && !blocks);
    shoot(); keep(); encode(&good);
    assert(same());
    largest_block = 1u << 19;
    make(33, 1);
    load(0);
    assert(!st.cache_bytes && blocks == 1);
    encode(&good);
    check_negative();
    largest_block = UINT32_MAX;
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

int main(void) {
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 8, 0, 0, 0) == FX_BUSY && dispatch(FX_RESOURCE_CALL, 8, COLOR_LUT_QUERY, 0, 0) == FX_STALE);
    protocol();
    pictures();
    burst();
    rollback();
    return 0;
}
#else
/* Two encoder tasks against a module that loads, restores and leaves. A picture is either done or as it was. */
#include <pthread.h>
static _Atomic int finished;
static void *camera(void *arg) {
    seed = (uint32_t)(uintptr_t)arg;
    for (int i = 0; i < 60 || !finished; ++i) {
        shoot(); keep(); encode(&good);
        if (!same()) check_negative();
    }
    return 0;
}
static FxResult again(FxResult (*f)(void)) { FxResult r; while ((r = f()) == FX_BUSY) sched_yield(); return r; }
static FxResult begin0(void) { return begin(0); }
static FxResult restore(void) { return call(COLOR_LUT_RESTORE, 0, 0); }
static uint32_t at;
static FxResult next(void) { return chunk(at, wire_bytes - at < 636 ? wire_bytes - at : 636); }
int main(void) {
    pthread_t t[2];
    make(9, 1);
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    for (uintptr_t i = 0; i < 2; ++i) assert(!pthread_create(&t[i], 0, camera, (void *)(i + 1)));
    for (int i = 0; i < 40; ++i) {
        assert(again(begin0) == FX_OK);
        for (at = 0; at < wire_bytes; at += 636) assert(again(next) == FX_OK);
        assert(again(commit) == FX_OK && st.active_grid == 9);
        if (i % 3 == 1) assert(again(restore) == FX_OK);
        if (i % 3 == 2) {
            assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
            assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
        }
    }
    finished = 1;
    for (int i = 0; i < 2; ++i) pthread_join(t[i], 0);
    assert(query() == FX_OK && st.applied > 0 && !st.skipped);
    assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK && !blocks);
    return 0;
}
#endif
