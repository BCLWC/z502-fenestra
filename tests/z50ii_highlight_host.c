/* Real Z50II dispatch, metering adapter and exposure limits, with mock RAM. */
#include <assert.h>
#include <string.h>
#include "services.h"
#include "ms_addrs.h"
#include "highlight_metering.h"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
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
static int master = 1;
int fx_z63_port_master_on(void) { return master; }

static const uint64_t sites[] = {Z63_HL_LIVE_SITE, Z63_HL_SHOT_SITE, Z63_HL_PROG_SITE};
static const uint32_t stock[] = {Z63_HL_LIVE_STOCK, Z63_HL_SHOT_STOCK, Z63_HL_PROG_STOCK};
static uint32_t live[] = {0x94000001, 0x94000001, 0x94000001};
static uint32_t photo = 3, video = 1;
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    assert(bytes == 4);
    if (at == Z63_HL_PHOTO_SETTING) return (const uint8_t *)&photo;
    if (at == Z63_HL_VIDEO_SETTING) return (const uint8_t *)&video;
    for (unsigned i = 0; i < 3; ++i)
        if (at == sites[i]) return (const uint8_t *)&live[i];
    assert(0);
    return 0;
}

static HighlightStatus status;
static FxResult dispatch(uint32_t op, uint64_t token, uint32_t sub, const void *data, uint32_t n) {
    FxNamedBinding b = {.bytes = FX_Z63_MS_HIGHLIGHT};
    static uint64_t cookie;
    FxServiceRequest q = {.bytes = n};
    FxServiceReply a = {0};
    q.arg[2] = sub;
    if (n) memcpy(q.data, data, n);
    FxResult r = fx_z63_module_service_resource(0, op, &b, 0, token, &cookie, &q, &a);
    if (op == FX_RESOURCE_CALL && r == FX_OK) {
        assert(a.bytes == sizeof(status));
        memcpy(&status, a.data, sizeof(status));
        assert(!status.reserved);
    }
    return r;
}

static FxResult set(int32_t mode) {
    HighlightSet s = {mode, 0};
    return dispatch(FX_RESOURCE_CALL, 7, HIGHLIGHT_SET, &s, sizeof(s));
}

int main(void) {
    master = 0;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_INTERRUPTED);
    master = 1;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 8, 0, 0, 0) == FX_BUSY);
    assert(dispatch(FX_RESOURCE_CALL, 8, HIGHLIGHT_STATUS, 0, 0) == FX_STALE);
    assert(dispatch(FX_RESOURCE_CALL, 7, HIGHLIGHT_STATUS, 0, 0) == FX_OK);
    assert(!status.extra && !status.updates && status.photo == HIGHLIGHT_YES && status.video == HIGHLIGHT_NO);
    assert(status.extra_max == 12 && status.total_max == 18 && fx_highlight_value(32, 32) == 32);
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t saved = live[i];
        live[i] = stock[i];
        assert(fx_highlight_place() == HIGHLIGHT_FAILED && set(1) == FX_STATE);
        live[i] = 0;
        assert(fx_highlight_place() == HIGHLIGHT_TAKEN && set(1) == FX_STATE);
        live[i] = saved;
    }
    photo = 4;
    video = 3;
    assert(set(12) == FX_OK && status.photo == HIGHLIGHT_UNKNOWN && status.video == HIGHLIGHT_YES);
    HighlightSet bad = {0, 1};
    assert(dispatch(FX_RESOURCE_CALL, 7, HIGHLIGHT_SET, &bad, sizeof(bad)) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 7, HIGHLIGHT_SET, &bad, 4) == FX_ARGUMENT);
    assert(set(-13) == FX_ARGUMENT && set(13) == FX_ARGUMENT);
    assert(fx_highlight_value(256, 32) == 576 && fx_highlight_value(577, 32) == 577);
    assert(set(-12) == FX_OK && status.camera == 18 && status.total == 18 && status.updates == 3);
    assert(fx_highlight_value(-256, 32) == -576 && fx_highlight_value(-577, 32) == -577);
    assert(set(-2) == FX_OK && fx_highlight_value(32, 32) == -32);
    assert(set(0) == FX_OK && fx_highlight_value(32, 32) == 32);
    for (unsigned i = 0; i < 3; ++i) {
        assert(set(2) == FX_OK && fx_highlight_value(32, 32) == 96);
        assert(dispatch(FX_RESOURCE_PANIC, 8, 0, 0, 0) == FX_OK && fx_highlight_value(32, 32) == 96);
        if (i == 2) fx_z63_module_services_stop_all();
        else assert(dispatch(i ? FX_RESOURCE_PANIC : FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
        assert(fx_highlight_value(32, 32) == 32 && set(1) == FX_STALE);
        assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    }
    assert(photo == 4 && video == 3);
    return 0;
}
