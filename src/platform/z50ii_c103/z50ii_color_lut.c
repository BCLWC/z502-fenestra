/* camera.color.lut on Z50II C1.03: the five calls of the still JPEG encoder. The two calls for the preview inside a
 * raw file and for the 160x120 thumbnail are left alone. And the two calls that show a live view picture. */
#include "services.h"
#include "firmware.h"
#include "color_lut.h"
#include "lut_grade.h"
#include "lut_live.h"
#include "lut_log.h"
#include "module_memory.h"
#include "boot_report.h"
#include "z50ii_lut_pair.h"

/* params + 8 of the encoder points at this. All DMA addresses. */
typedef struct {
    uint32_t format, layout;
    uint16_t y_stride, uv_stride, stored_width, stored_height, width, height, left, top;
    uint64_t y, uv;
} Source;
_Static_assert(sizeof(Source) == 40u, "source of the JPEG encoder");
enum { FORMAT_8BIT = 1u, LAYOUT_422 = 0u, WIDTH_MIN = 320u, WIDTH_MAX = 6000u, HEIGHT_MIN = 240u, HEIGHT_MAX = 4200u };

/* What the function that shows a picture gets, as far as it is used here. The addresses are DMA addresses. */
enum { POST_BYTES = 0x120u, POST_KIND = 0u, POST_FORMAT = 0x08u, POST_HAS_SIZE = 0x14u, POST_SIZE = 0x16u, POST_STRIDE = 0x1au,
       POST_HAS_CROP = 0x1eu, POST_CROP = 0x20u, POST_Y = 0x110u, POST_UV = 0x118u,
       POST_NV12 = 4u, SCREEN_MONITOR = 0u, SCREEN_FINDER = 2u };

#if defined(__aarch64__) && defined(FX_FREESTANDING)
#include "port_common.h"
#include "port_state.h"
/* DMA memory appears twice: at its own address uncached and here write-back. The MMU has to confirm that. */
#define CACHED_OFFSET UINT64_C(0x400000000)
static uint8_t *cached(uint64_t dma, uint64_t bytes)
{
    const uint64_t begin = dma & ~UINT64_C(4095), end = (dma + bytes - 1u) & ~UINT64_C(4095);
    for (uint64_t p = begin;; p = end - p > UINT64_C(0x200000) ? p + UINT64_C(0x200000) : end) {   /* mapped in blocks */
        uint64_t par, daif;
        __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1w, %2; isb; mrs %0, par_el1; msr daif, %1"
                         : "=&r"(par), "=&r"(daif) : "r"(p + CACHED_OFFSET) : "memory");
        if ((par & 1u) || par >> 56 != 0xffu || (par & UINT64_C(0xfffffffff000)) != p) return 0;
        if (p == end) return (uint8_t *)(uintptr_t)(dma + CACHED_OFFSET);
    }
}
static uint64_t encode(uint32_t engine, void *params)
{
    return ((uint64_t (*)(uint32_t, void *))(uintptr_t)Z502_LUT_STOCK_ENCODE)(engine, params);
}
static uint64_t show(uint32_t screen, void *post)
{
    return ((uint64_t (*)(uint32_t, void *))(uintptr_t)Z502_LUT_STOCK_SHOW)(screen, post);
}
/* the address of the call that led here */
#define CALLER() ((uint32_t)(uintptr_t)__builtin_return_address(0) - 4u)
void *fx_color_lut_take(uint32_t bytes)
{
    uint32_t left = 0u, largest = 0u;
    module_memory_pool(&left, &largest);
    if (left < bytes + PORT_MEMORY_RESERVE || largest < bytes + PORT_MEMORY_RESERVE_PIECE) return 0;
    return fx_port_allocate(bytes);
}
void fx_color_lut_give(void *memory) { fx_port_release(memory); }
int fx_color_lut_wait(void) { return fx_port_task_delay_ticks(1u) == FX_OK; }
#else
uint8_t *fx_test_cached(uint64_t dma, uint64_t bytes);
uint64_t fx_test_encode(uint32_t engine, void *params);
uint64_t fx_test_show(uint32_t screen, void *post);
uint32_t fx_test_caller(void);
void fx_test_registers(uint64_t *x19, uint64_t *x21);
#define CALLER() fx_test_caller()
static uint8_t *cached(uint64_t dma, uint64_t bytes) { return fx_test_cached(dma, bytes); }
static uint64_t encode(uint32_t engine, void *params) { return fx_test_encode(engine, params); }
static uint64_t show(uint32_t screen, void *post) { return fx_test_show(screen, post); }
#endif
void fx_color_lut_sync(const void *at, uint64_t bytes) { fw_flush((uint64_t)(uintptr_t)at, bytes); }
uint32_t fx_color_lut_us(void)
{
    const uint64_t rate = fw_rate() / 1000000u;
    return rate ? (uint32_t)(fw_ticks() / rate) : 0u;
}
static uint32_t clock_ms(void)
{
    const uint64_t rate = fw_rate() / 1000u;
    return rate ? (uint32_t)(fw_ticks() / rate) : 0u;
}

/* the photos in the encoder, and when the last one was done, for others that keep away from the card meanwhile */
static _Atomic uint32_t photos, photo_at, made;
uint32_t fx_z502_photos_made(void) { return atomic_load(&made); }
uint32_t fx_z502_photo_ms(void)
{
    if (atomic_load(&photos)) return 1u;
    const uint32_t at = atomic_load(&photo_at), ago = clock_ms() - at;
    return !at ? 0u : ago ? ago : 1u;
}

typedef struct { uint32_t site, stock; } Place;
static uint32_t routed(const Place *p, uint32_t n)
{
    for (; n; ++p, --n) {
        const uint32_t reason = fw_route(p->site, p->stock);
        if (reason != FW_ROUTE_READY) return reason;
    }
    return COLOR_LUT_READY;
}
static const Place encoders[] = {Z502_LUT_PLACES};         /* in the order of COLOR_LUT_PATH_.. */
_Static_assert(sizeof(encoders) / sizeof(encoders[0]) == COLOR_LUT_PATH_MAIN_ALT, "a name for each place");
uint32_t fx_color_lut_place(void) { return routed(encoders, sizeof(encoders) / sizeof(encoders[0])); }
uint32_t fx_lut_live_place(void)
{
    static const Place places[] = {Z502_LUT_LIVE_PLACES};
    return routed(places, sizeof(places) / sizeof(places[0]));
}

static int overlap(uint64_t a, uint64_t a_bytes, uint64_t b, uint64_t b_bytes)
{
    return a < b ? b - a < a_bytes : a - b < b_bytes;
}

/* 0: cannot be read */
static int source(const void *params, Source *s)
{
    uint64_t at = 0u;
    const volatile uint8_t *p = params ? fw_view((uint64_t)(uintptr_t)params, 16u) : 0;
    if (p) for (uint32_t i = 0; i < 8u; ++i) at |= (uint64_t)p[8u + i] << (8u * i);
    p = at && !(at & 3u) ? fw_view(at, sizeof(*s)) : 0;
    if (!p) return 0;
    for (uint32_t i = 0; i < sizeof(*s); ++i) ((uint8_t *)s)[i] = p[i];
    return 1;
}
static uint32_t format_of(const Source *s) { return (s->format & 0xffffu) | s->layout << 16; }
static uint32_t size_of(const Source *s) { return (uint32_t)s->width | (uint32_t)s->height << 16; }

static uint32_t picture(const void *params)
{
    Source s;
    if (!source(params, &s)) return fx_color_lut_skip(COLOR_LUT_SKIP_UNREADABLE, 0u, 0u);
    const uint32_t format = format_of(&s), size = size_of(&s);
    if (s.format != FORMAT_8BIT || s.layout != LAYOUT_422) return fx_color_lut_skip(COLOR_LUT_SKIP_FORMAT, format, size);
    if (s.left || s.top || s.width < WIDTH_MIN || s.width > WIDTH_MAX || (s.width & 1u) || s.height < HEIGHT_MIN ||
        s.height > HEIGHT_MAX || s.width > s.stored_width || s.height > s.stored_height ||
        s.y_stride < s.stored_width || s.uv_stride < s.stored_width || ((s.y_stride | s.uv_stride) & 1u)) {
        return fx_color_lut_skip(COLOR_LUT_SKIP_SIZE, format, size);
    }
    const uint64_t y_bytes = (uint64_t)s.y_stride * s.height, uv_bytes = (uint64_t)s.uv_stride * s.height;
    LutFrame f = {.y_stride = s.y_stride, .uv_stride = s.uv_stride, .width = s.width, .height = s.height};
    if (!overlap(s.y, y_bytes, s.uv, uv_bytes) && s.y && s.uv && !((s.y | s.uv) & 15u) && s.y < UINT64_C(1) << 36 && s.uv < UINT64_C(1) << 36) {
        f.y = cached(s.y, y_bytes);
        f.uv = f.y ? cached(s.uv, uv_bytes) : 0;
    }
    if (!f.y || !f.uv) return fx_color_lut_skip(COLOR_LUT_SKIP_MEMORY, format, size);
    return fx_color_lut_picture(&f, s.y, format);
}

static uint32_t path_of(uint32_t caller)
{
    for (uint32_t i = 0; i < sizeof(encoders) / sizeof(encoders[0]); ++i) if (encoders[i].site == caller) return i + 1u;
    return COLOR_LUT_PATH_OTHER;
}

static uint32_t coloured(uint32_t result)
{
    fx_z502_boot_report_photo(result == COLOR_LUT_SKIP_LOCKED ? PHOTO_LOCKED : PHOTO_COLOURED);
    return result;
}

/* The same, with a clock. What the log says about the picture is only read. */
static uint64_t logged(uint32_t engine, void *params, uint32_t path, int has)
{
    ColorLutLogEntry e = {.start_ms = clock_ms(), .crc32 = fx_color_lut_crc(), .engine = (uint8_t)engine};
    LutGradeCount n;
    Source s;
    e.path = (uint8_t)path;
    if (source(params, &s)) { e.size = size_of(&s); e.format = format_of(&s); e.buffer = (uint32_t)s.y; }
    e.mode = has ? COLOR_LUT_MODE_GRADE : fx_color_lut_wanted() ? COLOR_LUT_MODE_TABLE : fx_lut_grade_now() ? COLOR_LUT_MODE_GRADE : COLOR_LUT_MODE_OFF;
    uint32_t from = fx_color_lut_us();
    e.result = (uint8_t)(e.mode == COLOR_LUT_MODE_TABLE ? coloured(picture(params)) : COLOR_LUT_RESULT_PLAIN);
    uint32_t to = fx_color_lut_us();
    if (e.mode == COLOR_LUT_MODE_TABLE) e.lut_us = to - from;
    from = to;
    const uint64_t r = encode(engine, params);
    e.encode_us = fx_color_lut_us() - from;
    fx_lut_grade_count(&n);
    e.graded = (uint16_t)n.photos;
    e.not_graded = (uint16_t)n.skipped;
    fx_lut_log_add(&e);
    return r;
}

#ifdef FX_Z502_PHOTO_FINISH
void fx_z502_photo_finish_encoded(uint32_t path, uint64_t ctx, const void *params);
#endif

/* The picture is encoded in any case. A photo that has its colours from the hardware never gets the table too. The two
 * places for smaller pictures have the photo in another register than the rest. */
__attribute__((used)) uint64_t fx_z502_color_lut_encode_photo(uint32_t engine, void *params, uint64_t x19, uint64_t x21);
uint64_t fx_z502_color_lut_encode_photo(uint32_t engine, void *params, uint64_t x19, uint64_t x21)
{
    const uint32_t path = path_of(CALLER());
    const uint64_t photo = path == COLOR_LUT_PATH_OTHER ? 0u : path == COLOR_LUT_PATH_MEDIUM || path == COLOR_LUT_PATH_SMALL ? x21 : x19;
    const int log = fx_lut_log_on(), has = (log || fx_color_lut_wanted()) && fx_lut_grade_has(photo);
    atomic_fetch_add(&photos, 1u);
    if (path == COLOR_LUT_PATH_MAIN || path == COLOR_LUT_PATH_MAIN_ALT) atomic_fetch_add(&made, 1u);
    fx_z502_boot_report_photo(PHOTO_IN);
#ifdef FX_Z502_PHOTO_FINISH
    if (path == COLOR_LUT_PATH_PREVIEW || path == COLOR_LUT_PATH_MEDIUM || path == COLOR_LUT_PATH_SMALL)
        fx_z502_photo_finish_encoded(path, photo, params);
#endif
    if (!log && !has && fx_color_lut_wanted()) (void)coloured(picture(params));
    const uint64_t r = log ? logged(engine, params, path, has) : encode(engine, params);
    const uint32_t done = clock_ms();
    atomic_store(&photo_at, done ? done : 1u);
    atomic_fetch_sub(&photos, 1u);
    fx_z502_boot_report_photo(PHOTO_OUT);
    return r;
}

/* Takes the place of the encoder at the routes of color_lut.json. */
#if defined(__aarch64__) && defined(FX_FREESTANDING)
__attribute__((naked)) uint64_t fx_z502_color_lut_encode(uint32_t engine, void *params)
{
    __asm__("mov x2, x19\n\tmov x3, x21\n\tb fx_z502_color_lut_encode_photo");
}
#else
uint64_t fx_z502_color_lut_encode(uint32_t engine, void *params)
{
    uint64_t x19, x21;
    fx_test_registers(&x19, &x21);
    return fx_z502_color_lut_encode_photo(engine, params, x19, x21);
}
#endif

/* ---- live view ---- */
static uint32_t u16(const volatile uint8_t *p, uint32_t at) { return (uint32_t)p[at] | (uint32_t)p[at + 1u] << 8; }

/* 1: `out` is what to show instead */
static int live(uint32_t screen, const volatile uint8_t *p, LutFrame *out)
{
    if (screen != SCREEN_MONITOR && screen != SCREEN_FINDER) return 0;      /* HDMI */
    if (!p || ((uintptr_t)p & 7u)) { fx_lut_live_skip(COLOR_LUT_SKIP_UNREADABLE, 0u); return 0; }
    const uint32_t w = u16(p, POST_SIZE), h = u16(p, POST_SIZE + 2u), size = w | h << 16;
    const uint32_t ys = u16(p, POST_STRIDE), uvs = u16(p, POST_STRIDE + 2u);
    const uint64_t y = *(const volatile uint64_t *)(const volatile void *)(p + POST_Y);
    const uint64_t uv = *(const volatile uint64_t *)(const volatile void *)(p + POST_UV);
    if (u16(p, POST_KIND) || u16(p, POST_KIND + 2u) || u16(p, POST_FORMAT) != POST_NV12 || u16(p, POST_FORMAT + 2u)) {
        fx_lut_live_skip(COLOR_LUT_SKIP_FORMAT, size);
        return 0;
    }
    /* 16:9 is what movies look like, and movies do not get the table. A photo in 16:9 has no preview either. */
    if (p[POST_HAS_SIZE] != 1u || w < WIDTH_MIN || h < HEIGHT_MIN || (w & 1u) || w * 3u > h * 5u || ys < w || uvs < w ||
        ((ys | uvs) & 31u) || (p[POST_HAS_CROP] && (u16(p, POST_CROP + 4u) > w || u16(p, POST_CROP + 6u) > h))) {
        fx_lut_live_skip(COLOR_LUT_SKIP_SIZE, size);
        return 0;
    }
    const uint64_t y_bytes = (uint64_t)ys * h, uv_bytes = (uint64_t)uvs * ((h + 1u) / 2u);
    LutFrame in = {.y_stride = ys, .uv_stride = uvs, .width = w, .height = h, .flags = LUT_FRAME_420};
    if (y && uv && !((y | uv) & 31u) && y < UINT64_C(1) << 36 && uv < UINT64_C(1) << 36 && !overlap(y, y_bytes, uv, uv_bytes)) {
        in.y = cached(y, y_bytes);
        in.uv = in.y ? cached(uv, uv_bytes) : 0;
    }
    if (!in.y || !in.uv) { fx_lut_live_skip(COLOR_LUT_SKIP_MEMORY, size); return 0; }
    return fx_lut_live_frame(screen, &in, out);
}

/* Takes the place of the function that shows a picture. The camera goes on with its own picture afterwards, for
 * autofocus for instance, so that one stays as it is and its addresses come back. */
uint64_t fx_z502_color_lut_show(uint32_t screen, void *post)
{
    LutFrame f;
    if (!fx_lut_live_on() || !live(screen, post ? fw_view((uint64_t)(uintptr_t)post, POST_BYTES) : 0, &f)) {
        const uint64_t r = show(screen, post);
        if (fx_lut_live_leaving() && (screen == SCREEN_MONITOR || screen == SCREEN_FINDER)) fx_lut_live_replaced(screen);
        return r;
    }
    volatile uint64_t *y = (volatile uint64_t *)(void *)((uint8_t *)post + POST_Y);
    volatile uint64_t *uv = (volatile uint64_t *)(void *)((uint8_t *)post + POST_UV);
    const uint64_t old_y = *y, old_uv = *uv;
    *y = (uint64_t)(uintptr_t)f.y;
    *uv = (uint64_t)(uintptr_t)f.uv;
    const uint64_t r = show(screen, post);
    *y = old_y;
    *uv = old_uv;
    return r;
}

const FxZ63ModuleService fx_z502_color_lut_service = {.call = fx_color_lut_call, .stop = fx_color_lut_stop};
