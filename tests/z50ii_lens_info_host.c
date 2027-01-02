/* Host unit test for Z50II Slot 28 camera.lens.info v1 via z50ii_ms_stubs.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "services.h"
#include "firmware.h"
#include "port_lens_info.h"
#include "core/lens_info.h"
#include "z50ii_imenu_row.h"
#include "boot_report.h"

const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z63_display_scene_service = {0};
void fx_z63_display_scene_stop_all(void) {}
const FxZ63ModuleService fx_z502_imenu_row_service = {0};
void fx_z502_imenu_row_tick(void) {}
const FxZ63ModuleService fx_z502_gyro_service = {0};
void fx_z502_gyro_tick(void) {}
const FxZ63ModuleService fx_z502_shutter_count_service = {0};
const FxZ63ModuleService fx_z502_iso_double_service = {0};
const FxZ63ModuleService fx_z502_face_dpad_service = {0};
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void) {}

extern void fx_z502_lens_hud_layer(uint64_t unit);
extern void fx_z502_lens_info_tick(void);

static int g_master = 1;
static uint32_t g_route_word = 0x14000001u; /* b +4 -> FW_ROUTE_READY */
static uint8_t g_shooting_screen = 1u;
static uint32_t g_pipe_state = 2u;
static uint32_t g_rear_ctrl = 3u, g_rear_l1 = 3u, g_rear_l2 = 3u;
static struct { uint32_t size, pad, count, pad2; uint64_t list; } g_stack = {8u, 0u, 1u, 0u, 0u};
static uint64_t g_stack_ptr = 0x50000000u;

static uint32_t g_focal = 0u;
static uint32_t g_exact[2] = {0u, 0u};
static int32_t g_mf_bar = 0;
static uint32_t g_dist[3] = {0u, 0u, 0u};

enum { LCD_W = 720u, LCD_H = 480u, EVF_W = 1024u, EVF_H = 768u };
static uint8_t g_lcd_c[LCD_W * LCD_H * 2u], g_lcd_a[LCD_W * LCD_H];
static uint8_t g_evf_c[EVF_W * EVF_H * 2u], g_evf_a[EVF_W * EVF_H];
static int g_use_evf = 0;
static uint32_t g_screen_reads = 0u, g_screen_writes = 0u;

int fx_z63_port_master_on(void) { return g_master; }
uint64_t fx_test_ticks(void) { static uint64_t t = 0u; return (t += 1000u); }
void fx_test_screen(uint32_t read, uint32_t written) {
    g_screen_reads += read;
    g_screen_writes += written;
}
void ds_cam_cache(const DsLayer *l, const DsArea *r) { (void)l; (void)r; }
void ds_cam_barrier(void) {}

int fx_z502_imenu_layer(uint64_t unit, DsLayer *l) {
    (void)unit;
    if (g_use_evf) {
        *l = (DsLayer){g_evf_c, g_evf_a, EVF_W * 2u, EVF_W};
    } else {
        *l = (DsLayer){g_lcd_c, g_lcd_a, LCD_W * 2u, LCD_W};
    }
    return 1;
}

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (at == Z502_LENS_FOCAL_ADDR && bytes == 4u) return (const volatile uint8_t *)&g_focal;
    if (at == Z502_LENS_EXACT_FOCAL_ADDR && bytes == 8u) return (const volatile uint8_t *)g_exact;
    if (at == Z502_LENS_MF_BAR_ADDR && bytes == 4u) return (const volatile uint8_t *)&g_mf_bar;
    if (at == Z502_LENS_DIST_MM_ADDR && bytes == 12u) return (const volatile uint8_t *)g_dist;
    if (at == Z63_DS_SHOOTING_SCREEN && bytes == 1u) return (const volatile uint8_t *)&g_shooting_screen;
    if (at == Z63_DS_PIPE_STATE && bytes == 4u) return (const volatile uint8_t *)&g_pipe_state;
    if (at == Z63_DS_REAR + Z63_DS_CONTROL && bytes == 4u) return (const volatile uint8_t *)&g_rear_ctrl;
    if (at == Z63_DS_REAR + 0x2100u && bytes == 4u) return (const volatile uint8_t *)&g_rear_l1;
    if (at == Z63_DS_REAR + 0x3100u && bytes == 4u) return (const volatile uint8_t *)&g_rear_l2;
    if (at == Z502_IMENU_PAGE_STACK && bytes == 8u) return (const volatile uint8_t *)&g_stack_ptr;
    if (at == g_stack_ptr && bytes == 24u) return (const volatile uint8_t *)&g_stack;
    if (at == Z63_LAYER_SWITCH_SITE && bytes == 4u) return (const volatile uint8_t *)&g_route_word;
    return 0;
}

static FxResult call_slot(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                          uint64_t *cookie, const FxServiceRequest *q, FxServiceReply *a) {
    FxNamedBinding b = {.name = FX_LENS_INFO_SVC, .bytes = 28u};
    return fx_z63_module_service_resource(0, op, &b, owner, token, cookie, q, a);
}

static void clear_layer(uint8_t *c, uint8_t *a, uint32_t w, uint32_t h) {
    memset(a, 0, (size_t)w * h);
    for (size_t i = 0u; i < (size_t)w * h * 2u; i += 4u) {
        c[i] = 0u; c[i + 1u] = 0u; c[i + 2u] = 128u; c[i + 3u] = 128u;
    }
}

static uint32_t count_alpha_in(const uint8_t *a, uint32_t stride, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t n = 0u;
    for (uint32_t r = y; r < y + h; ++r)
        for (uint32_t c = x; c < x + w; ++c)
            if (a[(size_t)r * stride + c]) ++n;
    return n;
}

static void test_format_cases(void) {
    char buf[32];
    FxLensInfoStatus st;
    memset(&st, 0, sizeof(st));
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "--mm  --m") == 0);

    st.focal_x10 = 500u; st.flags = FX_LENS_FLAG_FOCAL | FX_LENS_FLAG_DIST_MM; st.dist_mm = 1850u;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "50mm  1.85m") == 0);

    st.config.eq35 = 1u; st.dist_mm = 350u;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "50mm(75)  0.35m") == 0);

    st.config.eq35 = 0u; st.exact_focal_x10 = 165u; st.flags |= FX_LENS_FLAG_EXACT_FOCAL; st.dist_mm = 9996u;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "16.5mm  10.0m") == 0);

    st.dist_mm = 12400u;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "16.5mm  12.4m") == 0);

    st.dist_mm = 105000u;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "16.5mm  105m") == 0);

    st.config.unit = FX_LENS_UNIT_FEET; st.dist_mm = 1850u; st.dist_mft = 6100u;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "16.5mm  6.1ft") == 0);

    st.dist_mft = 15400u;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "16.5mm  15ft") == 0);

    st.flags = FX_LENS_FLAG_FOCAL | FX_LENS_FLAG_DIST_INF;
    fx_lens_format_hud(&st, buf);
    assert(strcmp(buf, "50mm  INF") == 0);
}

int main(void) {
    test_format_cases();
    clear_layer(g_lcd_c, g_lcd_a, LCD_W, LCD_H);
    clear_layer(g_evf_c, g_evf_a, EVF_W, EVF_H);

    FxPlatformOwner owner = {0};
    uint64_t cookie = 0u;
    FxServiceRequest q = {0};
    FxServiceReply a = {0};
    FxLensInfoStatus st;

    assert(call_slot(FX_RESOURCE_ATTACH, &owner, 77u, &cookie, 0, 0) == FX_OK && cookie == 77u);

    /* 1. Read telemetry: exact focal overrides DataService focal, INF distance */
    g_focal = 500u;
    g_exact[0] = 1u; g_exact[1] = 165u;
    g_mf_bar = -3;
    g_dist[0] = 0xffffffffu; g_dist[1] = 0xffffffffu; g_dist[2] = 1u;
    q.arg[2] = FX_LENS_INFO_READ; q.bytes = 0u;
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_OK);
    assert(a.bytes == sizeof(st));
    memcpy(&st, a.data, sizeof(st));
    assert(st.focal_x10 == 500u && st.exact_focal_x10 == 165u && st.mf_bar == -3);
    assert((st.flags & (FX_LENS_FLAG_FOCAL | FX_LENS_FLAG_EXACT_FOCAL |
                        FX_LENS_FLAG_DIST_INF | FX_LENS_FLAG_DIST_ACTIVE)) != 0u);

    /* 1b. Stale distance when dist_valid (dist[2]) == 0 must NOT set DIST_MM / DIST_INF / DIST_ACTIVE */
    g_dist[0] = 2500u; g_dist[1] = 8200u; g_dist[2] = 0u;
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_OK);
    memcpy(&st, a.data, sizeof(st));
    assert(!(st.flags & (FX_LENS_FLAG_DIST_ACTIVE | FX_LENS_FLAG_DIST_MM | FX_LENS_FLAG_DIST_INF)));
    assert(st.dist_mm == 0u && st.dist_mft == 0u);

    /* 2. Invalid config & missing layer hook refusal */
    FxLensInfoConfig bad = {1u, 2u, 0u, 0u};
    q.arg[2] = FX_LENS_INFO_SET; q.bytes = sizeof(bad); memcpy(q.data, &bad, sizeof(bad));
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_BOUNDS);
    g_route_word = Z63_LAYER_SWITCH_STOCK;
    FxLensInfoConfig cfg = {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_TL};
    memcpy(q.data, &cfg, sizeof(cfg));
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_CAPABILITY);
    g_route_word = 0x14000001u;

    /* 3. Plant a pre-existing camera pixel inside TL LCD box and verify it is preserved */
    const uint32_t sx = 64u + 10u, sy = 52u + 8u;
    g_lcd_a[(size_t)sy * LCD_W + sx] = 200u;
    g_lcd_a[(size_t)sy * LCD_W + sx + 1u] = 201u;
    g_lcd_c[(size_t)sy * LCD_W * 2u + sx * 2u] = 222u;

    /* Enable TL (m) on LCD */
    g_dist[0] = 1850u; g_dist[1] = 6070u; g_dist[2] = 1u;
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_OK);
    assert(count_alpha_in(g_lcd_a, LCD_W, 64u, 52u, 240u, 32u) == 240u * 32u);
    assert(g_lcd_a[(size_t)sy * LCD_W + sx] == 200u);
    assert(g_lcd_a[(size_t)sy * LCD_W + sx + 1u] == 201u);
    assert(g_lcd_c[(size_t)sy * LCD_W * 2u + sx * 2u] == 222u);
    assert(g_screen_reads > 0u && g_screen_writes > 0u);

    /* 4. Move to BR: TL must be erased cleanly (camera pixel preserved), BR painted */
    cfg.position = FX_LENS_POS_BR;
    memcpy(q.data, &cfg, sizeof(cfg));
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_OK);
    assert(count_alpha_in(g_lcd_a, LCD_W, 64u, 52u, 240u, 32u) == 2u); /* only the 2 stock pixels */
    assert(g_lcd_a[(size_t)sy * LCD_W + sx] == 200u);
    assert(count_alpha_in(g_lcd_a, LCD_W, 416u, 392u, 240u, 32u) == 240u * 32u);

    /* 5. Opening i-menu (stack count > 1) hides & erases cleanly */
    g_stack.count = 2u;
    fx_z502_lens_info_tick();
    assert(count_alpha_in(g_lcd_a, LCD_W, 416u, 392u, 240u, 32u) == 0u);
    g_stack.count = 1u;

    /* 6. Clean display (marks_hidden) suppresses drawing; EVF draws at BR (624, 644, 304x40) */
    g_rear_l2 = 0u;
    fx_z502_lens_hud_layer(Z63_DS_REAR);
    assert(count_alpha_in(g_lcd_a, LCD_W, 416u, 392u, 240u, 32u) == 0u);
    g_rear_l2 = 3u;
    g_use_evf = 1;
    fx_z502_lens_hud_layer(Z63_DS_FRONT);
    assert(count_alpha_in(g_evf_a, EVF_W, 624u, 644u, 304u, 40u) == 304u * 40u);

    /* 7. Restore turns off and erases EVF cleanly */
    q.arg[2] = FX_LENS_INFO_RESTORE; q.bytes = 0u;
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_OK);
    assert(count_alpha_in(g_evf_a, EVF_W, 624u, 644u, 304u, 40u) == 0u);

    /* 8. Detach & master-off check */
    g_master = 0;
    q.arg[2] = FX_LENS_INFO_READ; q.bytes = 0u;
    assert(call_slot(FX_RESOURCE_CALL, &owner, 77u, &cookie, &q, &a) == FX_INTERRUPTED);
    assert(call_slot(FX_RESOURCE_DETACH, &owner, 77u, &cookie, 0, 0) == FX_OK);

    puts("z50ii_lens_info_host PASS");
    return 0;
}
