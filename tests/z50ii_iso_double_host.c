/* Host unit test for Z50II Slot 25 camera.exposure.iso_double v1 via z50ii_ms_stubs.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "services.h"
#include "port_iso_double.h"

#ifndef Z502_ISO_DBL_SITE
#define Z502_ISO_DBL_SITE        UINT64_C(0x40d33d30)
#endif
#ifndef Z502_ISO_DBL_BEFORE
#define Z502_ISO_DBL_BEFORE      UINT32_C(0x9400753e)
#endif
#ifndef Z502_ISO_DBL_OPTIONS_TBL
#define Z502_ISO_DBL_OPTIONS_TBL UINT64_C(0x0a02825124)
#endif
#ifndef Z502_ISO_DBL_SCREEN
#define Z502_ISO_DBL_SCREEN      UINT64_C(0x0a03400044)
#endif

extern uint32_t fx_z502_iso_double_dequeue(void *msg);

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
const FxZ63ModuleService fx_z502_face_dpad_service = {0};
void fx_z502_face_dpad_on_switch(void *msg) { (void)msg; }
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void) {}
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void) {}

typedef struct {
    uint32_t value, pad0, pad1;
    uint8_t enabled, pad2[3];
} TestOpt;

static int g_master = 1;
static uint32_t g_route_word = 0x97f00001u; /* patched BL -> FW_ROUTE_READY */
static uint8_t g_screen = 1u;
static uint32_t g_iso_allowed = 1u;
static uint32_t g_movie_mode = 0u;
static uint32_t g_exp_mode = 0x20u; /* M */
static uint32_t g_photo_auto = 0u;
static uint32_t g_movie_auto = 1u;
static uint32_t g_writes = 0u;
static uint32_t g_last_prop = 0u;
static uint64_t g_now_ms = 5000u;
static TestOpt g_opts[2] = {
    {0u, 0u, 0u, 1u, {0, 0, 0}},
    {1u, 0u, 0u, 1u, {0, 0, 0}},
};
static uint8_t g_next_msg[0x188];
static uint32_t g_next_ret = 1u;

int fx_z63_port_master_on(void) { return g_master; }
uint64_t fx_test_ticks(void) { return g_now_ms * 24000u; }

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (at == Z502_ISO_DBL_SITE && bytes == 4u)
        return (const volatile uint8_t *)&g_route_word;
    if (at == Z502_ISO_DBL_SCREEN && bytes == 1u)
        return &g_screen;
    if (at == Z502_ISO_DBL_OPTIONS_TBL && bytes == sizeof(g_opts))
        return (const volatile uint8_t *)g_opts;
    return 0;
}

uint32_t fx_test_iso_dequeue(void *msg) {
    if (g_next_ret == 1u && msg) memcpy(msg, g_next_msg, sizeof(g_next_msg));
    return g_next_ret;
}

uint32_t fx_test_iso_get(uint32_t prop) {
    if (prop == 0x208cu) return g_movie_mode;
    if (prop == 0x2023u) return g_exp_mode;
    if (prop == 0x07000509u) return g_photo_auto;
    if (prop == 0x07000f08u) return g_movie_auto;
    return 0u;
}

void fx_test_iso_write(uint32_t prop, uint32_t val) {
    g_writes++;
    g_last_prop = prop;
    if (prop == 0x07000509u) g_photo_auto = val;
    if (prop == 0x07000f08u) g_movie_auto = val;
}

uint32_t fx_test_iso_allowed(uint32_t grp, uint32_t mask) {
    assert(grp == 1u && mask == 0x20000000u);
    return g_iso_allowed;
}

static void put32(uint8_t *buf, uint32_t off, uint32_t val) {
    memcpy(buf + off, &val, 4u);
}

static void feed_msg(uint32_t g1_down, uint32_t g1_chg, uint32_t dial0, uint32_t g0_chg) {
    uint8_t out[0x188];
    memset(g_next_msg, 0, sizeof(g_next_msg));
    put32(g_next_msg, 0x10u, g0_chg);
    put32(g_next_msg, 0x1cu, g1_down);
    put32(g_next_msg, 0x24u, g1_chg);
    put32(g_next_msg, 0x58u, dial0);
    g_next_ret = 1u;
    assert(fx_z502_iso_double_dequeue(out) == 1u);
}

static FxResult call_slot(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                          uint64_t *cookie, const FxServiceRequest *q, FxServiceReply *a) {
    FxNamedBinding b = { .name = PORT_ISO_DOUBLE_SERVICE, .bytes = 25u };
    return fx_z63_module_service_resource(0, op, &b, owner, token, cookie, q, a);
}

static PortIsoDoubleStatus get_status(FxPlatformOwner *owner, uint64_t token, uint64_t *cookie) {
    FxServiceRequest q = { .arg = {0, 0, PORT_ISO_DOUBLE_STATUS} };
    FxServiceReply a = {0};
    assert(call_slot(FX_RESOURCE_CALL, owner, token, cookie, &q, &a) == FX_OK);
    assert(a.bytes == sizeof(PortIsoDoubleStatus));
    PortIsoDoubleStatus st;
    memcpy(&st, a.data, sizeof(st));
    return st;
}

int main(void) {
    FxPlatformOwner owner = {0};
    uint64_t cookie = 0u;
    const uint64_t tok = 0x1234u;
    assert(call_slot(FX_RESOURCE_ATTACH, &owner, tok, &cookie, 0, 0) == FX_OK);

    /* Disabled by default: double-press does nothing. */
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 80u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 80u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 0u);
    g_now_ms += 80u;
    feed_msg(0u, 0x20000000u, 0u, 0u);

    /* Unpatched route refuses enable. */
    g_route_word = Z502_ISO_DBL_BEFORE;
    {
        PortIsoDoubleSet req = {1u, 0u};
        FxServiceRequest q = { .arg = {0, 0, PORT_ISO_DOUBLE_SET}, .bytes = sizeof(req) };
        FxServiceReply a = {0};
        memcpy(q.data, &req, sizeof(req));
        assert(call_slot(FX_RESOURCE_CALL, &owner, tok, &cookie, &q, &a) == FX_CAPABILITY);
    }

    /* Patched route enables cleanly. */
    g_route_word = 0x97f00001u;
    {
        PortIsoDoubleSet req = {1u, 0u};
        FxServiceRequest q = { .arg = {0, 0, PORT_ISO_DOUBLE_SET}, .bytes = sizeof(req) };
        FxServiceReply a = {0};
        memcpy(q.data, &req, sizeof(req));
        assert(call_slot(FX_RESOURCE_CALL, &owner, tok, &cookie, &q, &a) == FX_OK);
    }

    /* Quick double-press in Photo M mode: 0 -> 1. */
    g_now_ms += 1000u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 90u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 120u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 1u && g_last_prop == 0x07000509u && g_photo_auto == 1u);
    g_now_ms += 80u;
    feed_msg(0u, 0x20000000u, 0u, 0u);

    /* Second quick double-press: 1 -> 0. */
    g_now_ms += 600u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 60u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 100u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 2u && g_photo_auto == 0u);
    g_now_ms += 60u;
    feed_msg(0u, 0x20000000u, 0u, 0u);

    /* Long hold (>300 ms) cancels pair: release after 350ms, press at 420ms -> no toggle. */
    g_now_ms += 1000u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 350u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 70u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 2u);
    g_now_ms += 60u;
    feed_msg(0u, 0x20000000u, 0u, 0u);

    /* Dial turn between presses cancels pair. */
    g_now_ms += 1000u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 50u;
    feed_msg(0x20000000u, 0u, 1u, 0u);
    g_now_ms += 50u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 80u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 2u);
    g_now_ms += 50u;
    feed_msg(0u, 0x20000000u, 0u, 0u);

    /* Movie mode M toggles 0x07000f08: 1 -> 0. */
    g_movie_mode = 1u;
    g_now_ms += 1000u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 80u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 100u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 3u && g_last_prop == 0x07000f08u && g_movie_auto == 0u);
    g_now_ms += 50u;
    feed_msg(0u, 0x20000000u, 0u, 0u);

    /* Locked Auto ISO (Movie P/S/A: only one option enabled) blocks cleanly. */
    g_opts[0].enabled = 0u;
    g_now_ms += 1000u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 80u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 100u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 3u);
    g_now_ms += 50u;
    feed_msg(0u, 0x20000000u, 0u, 0u);

    /* Non-shooting screen does not toggle or count as locked. */
    g_opts[0].enabled = 1u;
    g_screen = 0u;
    g_now_ms += 1000u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    g_now_ms += 80u;
    feed_msg(0u, 0x20000000u, 0u, 0u);
    g_now_ms += 100u;
    feed_msg(0x20000000u, 0x20000000u, 0u, 0u);
    assert(g_writes == 3u);

    PortIsoDoubleStatus st = get_status(&owner, tok, &cookie);
    assert(st.abi == PORT_ISO_DOUBLE_VERSION && st.enabled == 1u);
    assert(st.toggles == 3u && st.blocked == 1u && st.last_value == 0u);

    /* Restore disables immediately. */
    {
        FxServiceRequest q = { .arg = {0, 0, PORT_ISO_DOUBLE_RESTORE} };
        FxServiceReply a = {0};
        assert(call_slot(FX_RESOURCE_CALL, &owner, tok, &cookie, &q, &a) == FX_OK);
    }
    st = get_status(&owner, tok, &cookie);
    assert(st.enabled == 0u);
    assert(call_slot(FX_RESOURCE_DETACH, &owner, tok, &cookie, 0, 0) == FX_OK);
    puts("z50ii_iso_double_host PASS");
    return 0;
}
