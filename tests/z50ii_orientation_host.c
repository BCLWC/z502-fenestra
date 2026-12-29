/* Real Z50II dispatch, orientation adapter and writer policy, with mock RAM. */
#include <assert.h>
#include <string.h>
#include "services.h"
#include "ms_addrs.h"
#include "video_orientation.h"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_highlight_service = {0};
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

static const uint64_t sites[] = {Z63_ORIENT_SAMPLE_SITE, Z63_ORIENT_COPY_SITE, Z63_ORIENT_CLOSE_SITE};
static const uint32_t stock[] = {Z63_ORIENT_SAMPLE_STOCK, Z63_ORIENT_COPY_STOCK, Z63_ORIENT_CLOSE_STOCK};
static uint32_t live[] = {0x14000001, 0x94000001, 0x94000001};
static uint8_t valid;
static uint32_t posture;
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (at == Z63_ORIENT_POSTURE_VALID && bytes == 1) return &valid;
    assert(bytes == 4);
    if (at == Z63_ORIENT_POSTURE_WORD) return (const uint8_t *)&posture;
    for (unsigned i = 0; i < 3; ++i)
        if (at == sites[i]) return (const uint8_t *)&live[i];
    assert(0);
    return 0;
}

static OrientationStatus status;
static FxResult dispatch(uint32_t op, uint64_t token, uint32_t sub, const void *data, uint32_t n) {
    FxNamedBinding b = {.bytes = FX_Z63_MS_ORIENTATION};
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

static FxResult set(uint32_t mode) {
    OrientationSet s = {mode, 0};
    return dispatch(FX_RESOURCE_CALL, 7, ORIENTATION_SET, &s, sizeof(s));
}

static const uint8_t identity[36] = {[1] = 1, [17] = 1, [32] = 0x40};
static void matrix(uint64_t writer, uint32_t turn) {
    /* Independent big-endian 16.16 coefficients and translations for 1920x1080. */
    static const uint8_t expected[][36] = {
        [ORIENTATION_CW90] = {[5]=1, [12]=255, [13]=255, [24]=4, [25]=56, [32]=64},
        [ORIENTATION_CCW90] = {[4]=255, [5]=255, [13]=1, [28]=7, [29]=128, [32]=64},
        [ORIENTATION_180] = {[0]=255, [1]=255, [16]=255, [17]=255, [24]=7, [25]=128,
                             [28]=4, [29]=56, [32]=64}
    };
    uint8_t out[36] = {0};
    assert(fx_orientation_build_matrix(writer, identity, 1920, 1080, out) == (turn != 0));
    assert(!memcmp(out, expected[turn], sizeof(out)));
}

int main(void) {
    master = 0;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_INTERRUPTED);
    master = 1;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 8, 0, 0, 0) == FX_BUSY);
    assert(dispatch(FX_RESOURCE_CALL, 8, ORIENTATION_STATUS, 0, 0) == FX_STALE);
    assert(dispatch(FX_RESOURCE_CALL, 7, ORIENTATION_STATUS, 0, 0) == FX_OK);
    assert(!status.direction && status.reason == ORIENTATION_READY && status.posture == POSTURE_UNKNOWN);
    matrix(4, ORIENTATION_OFF);
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t saved = live[i];
        live[i] = stock[i];
        assert(fx_orientation_place() == ORIENTATION_FAILED && set(1) == FX_STATE);
        live[i] = 0;
        assert(fx_orientation_place() == ORIENTATION_TAKEN && set(1) == FX_STATE);
        live[i] = saved;
    }
    OrientationSet bad = {ORIENTATION_CW90, 1};
    assert(dispatch(FX_RESOURCE_CALL, 7, ORIENTATION_SET, &bad, sizeof(bad)) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 7, ORIENTATION_SET, &bad, sizeof(bad)-1) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 7, ORIENTATION_STATUS, &bad, sizeof(bad)) == FX_ARGUMENT);
    assert(set(ORIENTATION_AUTO+1) == FX_ARGUMENT);
    assert(set(ORIENTATION_AUTO) == FX_OK);
    matrix(4, ORIENTATION_OFF);
    valid = 1;
    const uint32_t turns[] = {ORIENTATION_OFF, ORIENTATION_CCW90, ORIENTATION_CW90,
                              ORIENTATION_180, ORIENTATION_OFF};
    for (posture = 0; posture < 5; ++posture) matrix(4, turns[posture]);

    posture = POSTURE_NEEDS_CCW90;
    fx_orientation_sample(4);
    posture = POSTURE_NEEDS_CW90;
    fx_orientation_sample(8);
    assert(set(ORIENTATION_180) == FX_OK && status.direction == ORIENTATION_180);
    matrix(4, ORIENTATION_CCW90);
    matrix(8, ORIENTATION_CW90);
    fx_orientation_close(8);
    matrix(8, ORIENTATION_180);
    uint8_t buf[36] = {0};
    assert(!fx_orientation_build_matrix(4, buf, 1920, 1080, buf));
    assert(!fx_orientation_build_matrix(4, identity, 0, 1080, buf));
    assert(!fx_orientation_build_matrix(4, identity, 1920, 32768, buf));
    assert(set(ORIENTATION_OFF) == FX_OK);
    matrix(4, ORIENTATION_OFF);

    for (unsigned i = 0; i < 3; ++i) {
        assert(set(ORIENTATION_CW90) == FX_OK);
        fx_orientation_sample(4);
        master = 0;
        if (i == 2) fx_z63_module_services_stop_all();
        else assert(dispatch(i ? FX_RESOURCE_PANIC : FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
        master = 1;
        matrix(4, ORIENTATION_OFF);
        assert(set(ORIENTATION_180) == FX_STALE);
        assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
        assert(set(ORIENTATION_180) == FX_OK);
        matrix(4, ORIENTATION_180); /* A stale sample would still be CW90. */
    }
    return 0;
}
