/* camera.color.lut on Z50II C1.03: the five calls of the still JPEG encoder. The two calls for the preview inside a
 * raw file and for the 160x120 thumbnail are left alone. And the two calls that show a live view picture. */
#include "services.h"
#include "firmware.h"
#include "color_lut.h"
#include "lut_live.h"
#include "module_memory.h"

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

typedef struct { uint32_t site, stock; } Place;
static uint32_t routed(const Place *p, uint32_t n)
{
    for (; n; ++p, --n) {
        const uint32_t reason = fw_route(p->site, p->stock);
        if (reason != FW_ROUTE_READY) return reason;
    }
    return COLOR_LUT_READY;
}
uint32_t fx_color_lut_place(void)
{
    static const Place places[] = {Z502_LUT_PLACES};
    return routed(places, sizeof(places) / sizeof(places[0]));
}
uint32_t fx_lut_live_place(void)
{
    static const Place places[] = {Z502_LUT_LIVE_PLACES};
    return routed(places, sizeof(places) / sizeof(places[0]));
}

static int overlap(uint64_t a, uint64_t a_bytes, uint64_t b, uint64_t b_bytes)
{
    return a < b ? b - a < a_bytes : a - b < b_bytes;
}

static void picture(const void *params)
{
    Source s;
    uint64_t at = 0u;
    const volatile uint8_t *p = params ? fw_view((uint64_t)(uintptr_t)params, 16u) : 0;
    if (p) for (uint32_t i = 0; i < 8u; ++i) at |= (uint64_t)p[8u + i] << (8u * i);
    p = at && !(at & 3u) ? fw_view(at, sizeof(s)) : 0;
    if (!p) { fx_color_lut_skip(COLOR_LUT_SKIP_UNREADABLE, 0u, 0u); return; }
    for (uint32_t i = 0; i < sizeof(s); ++i) ((uint8_t *)&s)[i] = p[i];

    const uint32_t format = (s.format & 0xffffu) | s.layout << 16, size = (uint32_t)s.width | (uint32_t)s.height << 16;
    if (s.format != FORMAT_8BIT || s.layout != LAYOUT_422) { fx_color_lut_skip(COLOR_LUT_SKIP_FORMAT, format, size); return; }
    if (s.left || s.top || s.width < WIDTH_MIN || s.width > WIDTH_MAX || (s.width & 1u) || s.height < HEIGHT_MIN ||
        s.height > HEIGHT_MAX || s.width > s.stored_width || s.height > s.stored_height ||
        s.y_stride < s.stored_width || s.uv_stride < s.stored_width || ((s.y_stride | s.uv_stride) & 1u)) {
        fx_color_lut_skip(COLOR_LUT_SKIP_SIZE, format, size);
        return;
    }
    const uint64_t y_bytes = (uint64_t)s.y_stride * s.height, uv_bytes = (uint64_t)s.uv_stride * s.height;
    LutFrame f = {.y_stride = s.y_stride, .uv_stride = s.uv_stride, .width = s.width, .height = s.height};
    if (!overlap(s.y, y_bytes, s.uv, uv_bytes) && s.y && s.uv && !((s.y | s.uv) & 15u) && s.y < UINT64_C(1) << 36 && s.uv < UINT64_C(1) << 36) {
        f.y = cached(s.y, y_bytes);
        f.uv = f.y ? cached(s.uv, uv_bytes) : 0;
    }
    if (!f.y || !f.uv) { fx_color_lut_skip(COLOR_LUT_SKIP_MEMORY, format, size); return; }
    fx_color_lut_picture(&f, s.y, format);
}

/* Takes the place of the encoder at the routes of color_lut.json. The picture is encoded in any case. */
uint64_t fx_z502_color_lut_encode(uint32_t engine, void *params)
{
    if (fx_color_lut_wanted()) picture(params);
    return encode(engine, params);
}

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
    return fx_lut_live_frame(&in, out);
}

/* Takes the place of the function that shows a picture. The camera goes on with its own picture afterwards, for
 * autofocus for instance, so that one stays as it is and its addresses come back. */
uint64_t fx_z502_color_lut_show(uint32_t screen, void *post)
{
    LutFrame f;
    if (!fx_lut_live_on() || !live(screen, post ? fw_view((uint64_t)(uintptr_t)post, POST_BYTES) : 0, &f)) {
        const uint64_t r = show(screen, post);
        if (fx_lut_live_leaving() && (screen == SCREEN_MONITOR || screen == SCREEN_FINDER)) fx_lut_live_replaced();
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
