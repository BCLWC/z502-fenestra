/* Host unit test for Z50II Slot 24 camera.system.shutter_count v1 via z50ii_ms_stubs.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "services.h"
#include "port_shutter_count.h"

#ifndef Z502_SHUTTER_MECH_ADDR
#define Z502_SHUTTER_MECH_ADDR UINT64_C(0x0a03e79484)
#endif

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
const FxZ63ModuleService fx_z502_iso_double_service = {0};
const FxZ63ModuleService fx_z502_face_dpad_service = {0};
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void) {}
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void) {}

static int g_master = 1;
static int g_ram_present = 1;
static uint32_t g_ram[2]; /* [0]=mech (0x4904), [1]=total (0x4905) */

int fx_z63_port_master_on(void) { return g_master; }

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (!g_ram_present) return 0;
    if (at == Z502_SHUTTER_MECH_ADDR && bytes == 8u)
        return (const volatile uint8_t *)g_ram;
    return 0;
}

static FxResult call_slot(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                          uint64_t *cookie, const FxServiceRequest *q, FxServiceReply *a) {
    FxNamedBinding b = { .name = PORT_SHUTTER_COUNT_SERVICE, .bytes = 24u };
    return fx_z63_module_service_resource(0, op, &b, owner, token, cookie, q, a);
}

int main(void) {
    FxPlatformOwner o1 = {0}, o2 = {0};
    uint64_t c1 = 0u, c2 = 0u;
    FxServiceRequest q = {0};
    FxServiceReply a = {0};

    /* 1. Shared attach for two concurrent clients */
    assert(call_slot(FX_RESOURCE_ATTACH, &o1, 101u, &c1, 0, 0) == FX_OK && c1 == 101u);
    assert(call_slot(FX_RESOURCE_ATTACH, &o2, 202u, &c2, 0, 0) == FX_OK && c2 == 202u);
    /* Re-attaching with active cookie returns FX_BUSY */
    assert(call_slot(FX_RESOURCE_ATTACH, &o1, 101u, &c1, 0, 0) == FX_BUSY);

    /* 2. Normal read: mech=8900, total=12345 -> electronic=3445 */
    g_ram[0] = 8900u;
    g_ram[1] = 12345u;
    q.arg[2] = PORT_SHUTTER_COUNT_READ;
    q.bytes = 0u;
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_OK);
    assert(a.bytes == sizeof(PortShutterCountInfo));
    PortShutterCountInfo info;
    memcpy(&info, a.data, sizeof(info));
    assert(info.abi == PORT_SHUTTER_COUNT_VERSION && info.bytes == sizeof(info));
    assert(info.reserved == 0u && info.pad == 0u);
    assert(info.flags == (PORT_SHUTTER_COUNT_FLAG_TOTAL |
                          PORT_SHUTTER_COUNT_FLAG_MECHANICAL |
                          PORT_SHUTTER_COUNT_FLAG_ELECTRONIC));
    assert(info.total == 12345u && info.mechanical == 8900u && info.electronic == 3445u);

    /* 3. Second client sees live increment (electronic-only shot) */
    g_ram[1] = 12346u;
    assert(call_slot(FX_RESOURCE_CALL, &o2, 202u, &c2, &q, &a) == FX_OK);
    memcpy(&info, a.data, sizeof(info));
    assert(info.total == 12346u && info.mechanical == 8900u && info.electronic == 3446u);

    /* 4. Saturation if mechanical > total (e.g. replaced shutter/factory quirk) */
    g_ram[0] = 500u;
    g_ram[1] = 400u;
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_OK);
    memcpy(&info, a.data, sizeof(info));
    assert(info.total == 400u && info.mechanical == 500u && info.electronic == 0u);

    /* 5. Zero counters valid */
    g_ram[0] = 0u;
    g_ram[1] = 0u;
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_OK);
    memcpy(&info, a.data, sizeof(info));
    assert(info.total == 0u && info.mechanical == 0u && info.electronic == 0u);

    /* 6. Error paths: unknown op, non-empty payload, unavailable view, master off */
    q.arg[2] = 99u;
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_CAPABILITY);
    q.arg[2] = PORT_SHUTTER_COUNT_READ;
    q.bytes = 4u;
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_ARGUMENT);
    q.bytes = 0u;
    g_ram_present = 0;
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_STATE);
    g_ram_present = 1;
    g_master = 0;
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_INTERRUPTED);
    g_master = 1;

    /* 7. Clean detach + stale call rejection */
    assert(call_slot(FX_RESOURCE_DETACH, &o1, 101u, &c1, 0, 0) == FX_OK && c1 == 0u);
    assert(call_slot(FX_RESOURCE_CALL, &o1, 101u, &c1, &q, &a) == FX_STALE);
    assert(call_slot(FX_RESOURCE_DETACH, &o2, 202u, &c2, 0, 0) == FX_OK && c2 == 0u);

    puts("z50ii_shutter_count_host PASS");
    return 0;
}
