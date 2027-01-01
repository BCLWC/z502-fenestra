/* camera.display.scene v1 on compatible YUVA display units; core logic in core/display_scene.c. */
#include "display_scene.h"
#include "boot_report.h"
#include "firmware.h"
#include "ms_addrs.h"
#include "core/display_scene.h"
#include "services.h"

enum { WIDTH = Z63_DS_WIDTH, HEIGHT = Z63_DS_HEIGHT, SHAPES = Z63_DS_SHAPES, OUTPUTS = Z63_DS_OUTPUTS };
const uint16_t ds_cam_width = WIDTH, ds_cam_height = HEIGHT;
_Static_assert(WIDTH % 2 == 0 && Z63_DS_COLOUR_STRIDE >= WIDTH * 2 && Z63_DS_ALPHA_STRIDE >= WIDTH,
               "4:2:2 plane geometry");

static uint32_t reg(uint64_t at) { return FW_AT(uint32_t, at); }
static uint8_t *plane(uint64_t at, uint32_t bytes)
{
    static _Atomic uint32_t lock;
    static struct { uint64_t at; uint32_t bytes; } good[12];
    static uint32_t next;
    if (at < Z63_DS_DRAM_MIN || (at & 63u)) return 0;
#ifdef Z63_DS_DRAM_MAX
    if (at > Z63_DS_DRAM_MAX - bytes) return 0;
#endif
    int hit = 0;
    uint32_t zero = 0u;
    if (atomic_compare_exchange_strong_explicit(&lock, &zero, 1u, memory_order_acquire, memory_order_relaxed)) {
        for (uint32_t i = 0u; i < 12u; ++i) {
            if (good[i].at == at && good[i].bytes >= bytes) { hit = 1; break; }
        }
        if (!hit) {
            if (!fw_view(at, bytes) || !fw_writable(at, bytes)) {
                atomic_store_explicit(&lock, 0u, memory_order_release);
                return 0;
            }
            good[next].at = at; good[next].bytes = bytes; next = (next + 1u) % 12u;
        }
        atomic_store_explicit(&lock, 0u, memory_order_release);
    } else if (!fw_view(at, bytes) || !fw_writable(at, bytes)) {
        return 0;
    }
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    return (uint8_t *)(uintptr_t)at;
#else
    return (uint8_t *)(uintptr_t)fw_view(at, bytes);
#endif
}
static int layer_sized(uint64_t u, DsLayer *l, uint32_t width, uint32_t height, uint32_t colour, uint32_t alpha)
{
    const uint32_t size = width | (height << 16);
    if (!fw_register(u + 0x2200u) || !fw_register(u + 0x2600u)) return 0;
    if ((reg(u + 0x2200u) & 7u) != Z63_DS_FORMAT || reg(u + 0x2204u) != size || reg(u + 0x2400u) != size) return 0;
    if (!(reg(u + 0x2640u) & 1u) || reg(u + 0x2600u)) return 0;
    if ((reg(u + 0x2580u) & 0xffffu) != colour ||
        (reg(u + 0x25c0u) & 0xffffu) != alpha) return 0;
    const uint64_t c = reg(u + 0x2440u) | ((uint64_t)(reg(u + 0x2444u) & 15u) << 32);
    const uint64_t a = reg(u + 0x2500u) | ((uint64_t)(reg(u + 0x2504u) & 15u) << 32);
    if (c < Z63_DS_BUS || a < Z63_DS_BUS) return 0;
    if (c < a + alpha * height && a < c + colour * height) return 0;
    *l = (DsLayer){plane(c - Z63_DS_BUS, colour * height), plane(a - Z63_DS_BUS, alpha * height), colour, alpha};
    return l->colour && l->alpha;
}
static int layer_of(uint64_t u, DsLayer *l)
{
    return layer_sized(u, l, WIDTH, HEIGHT, Z63_DS_COLOUR_STRIDE, Z63_DS_ALPHA_STRIDE);
}
int ds_cam_layer(uint64_t unit, DsLayer *l)
{
    if (unit) return (unit == Z63_DS_REAR || unit == Z63_DS_FRONT) && layer_of(unit, l);
    static const uint64_t units[2] = {Z63_DS_REAR, Z63_DS_FRONT};
    for (uint32_t i = 0u; i < 2u; ++i) {
        const uint64_t u = units[i];
        if (fw_register(u + Z63_DS_CONTROL) && (reg(u + Z63_DS_CONTROL) & 3u) == 3u &&
            (reg(u + 0x2100u) & 3u) == 3u && layer_of(u, l)) return 1;
    }
    return 0;
}

#ifdef Z502_IMENU_KEY_SITE
/* The rear screen of the Z50II has a smaller layer than its viewfinder, in the same display unit. */
int fx_z502_imenu_layer(uint64_t unit, DsLayer *l);
int fx_z502_imenu_layer(uint64_t unit, DsLayer *l)
{
    enum { W = Z502_IMENU_LCD_WIDTH, H = Z502_IMENU_LCD_HEIGHT };
    if (ds_cam_layer(unit, l)) return 1;
    const uint64_t u = unit ? unit : Z63_DS_REAR;
    if (u != Z63_DS_REAR || !fw_register(u + 0x2100u) || (reg(u + 0x2100u) & 3u) != 3u) return 0;
    return layer_sized(u, l, W, H, W * 2u, W);
}
#endif

typedef struct { uint16_t x0, y0, x1, y1; } Window;
static Window window_at(uint64_t at)
{
    return (Window){FW_AT(uint16_t, at), FW_AT(uint16_t, at + 2u), FW_AT(uint16_t, at + 4u), FW_AT(uint16_t, at + 6u)};
}
static int marks_hidden(void)
{
    return fw_register(Z63_DS_REAR + Z63_DS_CONTROL) && (reg(Z63_DS_REAR + Z63_DS_CONTROL) & 3u) == 3u &&
           (reg(Z63_DS_REAR + 0x2100u) & 3u) == 3u && (reg(Z63_DS_REAR + 0x3100u) & 3u) != 3u;
}
int ds_cam_live(DsArea *picture)
{
    if (FW_AT(uint8_t, Z63_DS_SHOOTING_SCREEN) != 1u || FW_AT(uint32_t, Z63_DS_PIPE_STATE) != 2u || marks_hidden()) return 0;
    Window w = window_at(Z63_DS_LV_WINDOW);
    uint32_t i;
    for (i = 0u; i < SHAPES * OUTPUTS; ++i) {
        const Window t = window_at(Z63_DS_WINDOWS + i * 8u);
        if (t.x1 <= t.x0 || t.x0 != w.x0 || t.y0 != w.y0 || t.x1 != w.x1 || t.y1 != w.y1) continue;
        w = window_at(Z63_DS_WINDOWS + (Z63_DS_LCD * SHAPES + i % SHAPES) * 8u);
        break;
    }
#if Z63_DS_LCD
    if (i == SHAPES * OUTPUTS) return 0;
#endif
    if (w.x0 >= w.x1 || w.y0 >= w.y1 || w.x1 > WIDTH || w.y1 > HEIGHT ||
        w.x0 + 128u > w.x1 || w.y0 + 128u > w.y1) return 0;
    *picture = (DsArea){w.x0, w.y0, (uint16_t)(w.x1 - w.x0), (uint16_t)(w.y1 - w.y0)};
    return 1;
}

static void lines(const uint8_t *from, uint32_t bytes)
{
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    for (uintptr_t a = (uintptr_t)from & ~(uintptr_t)63; a < (uintptr_t)from + bytes; a += 64u)
        __asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
#else
    (void)from; (void)bytes;
#endif
}
void ds_cam_cache(const DsLayer *l, const DsArea *r)
{
    for (uint32_t y = r->y; y < (uint32_t)r->y + r->h; ++y) {
        lines(l->colour + (size_t)y * l->colour_stride + (size_t)r->x * 2u, r->w * 2u);
        lines(l->alpha + (size_t)y * l->alpha_stride + r->x, r->w);
    }
}
void ds_cam_barrier(void)
{
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    __asm__ volatile("dsb sy" : : : "memory");
#endif
}
uint64_t ds_cam_ticks(void) { return fw_ticks(); }
uint64_t ds_cam_tick_rate(void) { return fw_rate(); }

FxResult fx_z63_display_scene_resource(uint32_t op, FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                       const FxServiceRequest *q, FxServiceReply *a)
{
    if (op == FX_RESOURCE_ATTACH && fw_route(Z63_LAYER_SWITCH_SITE, Z63_LAYER_SWITCH_STOCK) != FW_ROUTE_READY)
        return FX_CAPABILITY;
    return ds_resource(op, owner, token, cookie, q, a);
}
void fx_z63_display_scene_off(const uint64_t *cookie)
{
    if (cookie) ds_hide(*cookie);
}
void fx_z63_display_scene_stop_all(void) { ds_stop_all(); }

#if DS_CLIENTS > 1
static FxResult shared(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                       const FxServiceRequest *q, FxServiceReply *a)
{
    uint64_t cookie = op == FX_RESOURCE_ATTACH ? 0u : token;
    return fx_z63_display_scene_resource(op, owner, token, &cookie, q, a);
}
const FxZ63ModuleService fx_z63_display_scene_service = {.shared = shared};
#endif

#ifdef Z502_IMENU_KEY_SITE
void fx_z502_imenu_row_layer(uint64_t unit);
#endif
#ifdef Z502_LENS_FOCAL_ADDR
void fx_z502_lens_hud_layer(uint64_t unit);
#endif
typedef struct { uint64_t x[19], lr, flags, spare; } Frame;
_Static_assert(sizeof(Frame) == 176u, "as in display_scene_gates.S");
extern void fx_z63_stabilizer_layer(const Frame *);
void fx_z63_layer_switched(const Frame *f);
void fx_z63_layer_switched(const Frame *f)
{
#ifndef DS_NO_STABILIZER
    fx_z63_stabilizer_layer(f);
#endif
#ifndef Z502_IMENU_KEY_SITE
    if (!ds_active()) return;
#endif
    if (f->x[1] & 0xffu) return;
    const volatile uint8_t *p = fw_view(f->x[0] + 8u, 8u);
    const uint64_t u = p ? *(const volatile uint64_t *)(const volatile void *)p : 0u;
    if (u != Z63_DS_REAR && u != Z63_DS_FRONT) return;
#ifdef Z502_IMENU_KEY_SITE
    fx_z502_imenu_row_layer(u);
#endif
#ifdef Z502_LENS_FOCAL_ADDR
    fx_z502_lens_hud_layer(u);
#endif
    if (!ds_active()) return;
    const uint64_t from = fx_z502_boot_report_now();
    ds_layer_switch(u);
    fx_z502_boot_report_span(SPAN_SCENE, from);
}
