/* camera.color.lut on Z50II C1.03: the five calls of the still JPEG encoder. The two calls for the preview inside a
 * raw file and for the 160x120 thumbnail are left alone. */
#include "services.h"
#include "firmware.h"
#include "color_lut.h"
#include "module_memory.h"

/* params + 8 of the encoder points at this. All DMA addresses. */
typedef struct {
    uint32_t format, layout;
    uint16_t y_stride, uv_stride, stored_width, stored_height, width, height, left, top;
    uint64_t y, uv;
} Source;
_Static_assert(sizeof(Source) == 40u, "source of the JPEG encoder");
enum { FORMAT_8BIT = 1u, LAYOUT_422 = 0u, WIDTH_MIN = 320u, WIDTH_MAX = 6000u, HEIGHT_MIN = 240u, HEIGHT_MAX = 4200u };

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
static uint8_t *cached(uint64_t dma, uint64_t bytes) { return fx_test_cached(dma, bytes); }
static uint64_t encode(uint32_t engine, void *params) { return fx_test_encode(engine, params); }
#endif
void fx_color_lut_sync(const void *at, uint64_t bytes) { fw_flush((uint64_t)(uintptr_t)at, bytes); }
uint32_t fx_color_lut_us(void)
{
    const uint64_t rate = fw_rate() / 1000000u;
    return rate ? (uint32_t)(fw_ticks() / rate) : 0u;
}

uint32_t fx_color_lut_place(void)
{
    static const struct { uint32_t site, stock; } places[] = {Z502_LUT_PLACES};
    for (uint32_t i = 0; i < sizeof(places) / sizeof(places[0]); ++i) {
        const uint32_t reason = fw_route(places[i].site, places[i].stock);
        if (reason != FW_ROUTE_READY) return reason;
    }
    return COLOR_LUT_READY;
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
    const int apart = s.y < s.uv ? s.uv - s.y >= y_bytes : s.y - s.uv >= uv_bytes;
    if (apart && s.y && s.uv && !((s.y | s.uv) & 15u) && s.y < UINT64_C(1) << 36 && s.uv < UINT64_C(1) << 36) {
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

const FxZ63ModuleService fx_z502_color_lut_service = {.call = fx_color_lut_call, .stop = fx_color_lut_stop};
