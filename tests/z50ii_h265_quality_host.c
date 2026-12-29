/* Host verification harness for Z50II C 1.03 Slot 14 bidirectional H.265 bitrate control. */
#include "services.h"
#include "port_video_rates.h"
#include "z502_quality.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}

typedef struct {
    uint32_t codec, width_bits, height, fps_num, fps_den, u14, u18, bps, u20;
} Row;

static uint32_t g_movie_state = 0u;
static uint32_t g_enc_state = 0u;
static uint32_t g_copy_insn = 0x14000010u; /* patched B veneer */
static int g_master_on = 1;
static Row g_table[Z502_H265_RATE_ROWS];

int fx_z63_port_master_on(void) { return g_master_on; }
uint64_t fx_test_ticks(void) { return 0u; }

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (at == Z502_H265_MOVIE_STATE && bytes == 4u) return (const volatile uint8_t *)&g_movie_state;
    if (at == Z502_H265_ENC_STATE && bytes == 4u) return (const volatile uint8_t *)&g_enc_state;
    if (at == Z502_H265_COPY_SITE && bytes == 4u) return (const volatile uint8_t *)&g_copy_insn;
    if (at == Z502_H265_RATE_TABLE && bytes == sizeof(g_table)) return (const volatile uint8_t *)g_table;
    return 0;
}

static FxResult call_svc(uint32_t op, uint64_t tok, uint32_t cmd, const void *data, uint32_t bytes, RwhqStatus *st) {
    FxServiceRequest q = {0};
    FxServiceReply a = {0};
    q.arg[2] = cmd;
    q.bytes = bytes;
    if (data && bytes) memcpy(q.data, data, bytes);
    FxResult r = fx_z63_h265_rate_service.shared(op, 0, tok, &q, &a);
    if (st && a.bytes == sizeof(*st)) memcpy(st, a.data, sizeof(*st));
    return r;
}

int main(void) {
    /* Populate representative Z50II C1.03 rows: H.264, 4K60 10b, 4K30 10b, 1080p60 10b, 8K30 10b */
    g_table[5]  = (Row){0u, (1920u << 16) | 8u,  1080u, 60000u, 1001u, 0, 0,  56000000u, 1u};
    g_table[42] = (Row){1u, (7680u << 16) | 10u, 4320u, 30000u, 1001u, 0, 0, 480000000u, 2u};
    g_table[47] = (Row){1u, (3840u << 16) | 10u, 2160u, 60000u, 1001u, 0, 0, 400000000u, 1u};
    g_table[49] = (Row){1u, (3840u << 16) | 10u, 2160u, 30000u, 1001u, 0, 0, 225000000u, 1u};
    g_table[56] = (Row){1u, (1920u << 16) | 10u, 1080u, 60000u, 1001u, 0, 0, 112000000u, 1u};

    const uint64_t tok = 0x10001ull;
    RwhqStatus st = {0};
    assert(call_svc(FX_RESOURCE_ATTACH, tok, 0, 0, 0, 0) == FX_OK);
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_STATUS, 0, 0, &st) == FX_OK);
    assert(st.available == 1u && st.writable == 1u && st.percent == 100u && st.unverified == 0u);

    /* 1. Lowering to 75%: encoder & get_bps scale down, buffer sizer stays stock */
    RwhqRequest req = {sizeof(req), RWHQ_VERSION, st.revision, 75u, FX_Z502_H265_FORMATS, 0u};
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_SET, &req, sizeof(req), &st) == FX_OK);
    assert(st.percent == 75u && st.formats == FX_Z502_H265_FORMATS);

    Row out = {0};
    fx_z502_h265_copy_row_for(&out, &g_table[47], sizeof(Row), Z502_H265_BUFFER_RET);
    assert(out.bps == 400000000u); /* buffer sizer MUST NOT shrink */
    fx_z502_h265_copy_row_for(&out, &g_table[47], sizeof(Row), Z502_H265_GETBPS_RET);
    assert(out.bps == 300000000u); /* remaining time reflects 75% */
    g_enc_state = 1u;
    fx_z502_h265_copy_row_for(&out, &g_table[47], sizeof(Row), Z502_H265_ENCODER_RET);
    assert(out.bps == 300000000u); /* encoder gets 75% */

    /* Busy veto while encoder active */
    req.expected_revision = st.revision;
    req.percent = 150u;
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_SET, &req, sizeof(req), &st) == FX_BUSY);
    assert(st.blocked_by == RWHQ_REASON_RECORDING && st.applied == 1u && st.target_bps == 300000000u);

    /* Finish recording -> idle tick clears session */
    g_enc_state = 0u;
    fx_z502_h265_tick();
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_STATUS, 0, 0, &st) == FX_OK);
    assert(st.writable == 1u);

    /* 2. Raising to 150%: 4K60 10b clamps to 480M (HEVC L6.1), 4K30 10b -> 337.5M; buffer scales UP */
    req.expected_revision = st.revision;
    req.percent = 150u;
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_SET, &req, sizeof(req), &st) == FX_OK);
    assert(st.percent == 150u);

    fx_z502_h265_copy_row_for(&out, &g_table[47], sizeof(Row), Z502_H265_BUFFER_RET);
    assert(out.bps == 480000000u); /* raised + clamped to 480M */
    fx_z502_h265_copy_row_for(&out, &g_table[49], sizeof(Row), Z502_H265_BUFFER_RET);
    assert(out.bps == 337500000u); /* 225M * 1.5 */
    fx_z502_h265_copy_row_for(&out, &g_table[49], sizeof(Row), Z502_H265_ENCODER_RET);
    assert(out.bps == 337500000u);

    /* 3. H.264, 8K, unknown caller, and master-off remain stock */
    fx_z502_h265_copy_row_for(&out, &g_table[5], sizeof(Row), Z502_H265_ENCODER_RET);
    assert(out.bps == 56000000u);
    fx_z502_h265_copy_row_for(&out, &g_table[42], sizeof(Row), Z502_H265_ENCODER_RET);
    assert(out.bps == 480000000u);
    fx_z502_h265_copy_row_for(&out, &g_table[49], sizeof(Row), 0x40cfbbc4ull);
    assert(out.bps == 225000000u);
    g_master_on = 0;
    fx_z502_h265_copy_row_for(&out, &g_table[49], sizeof(Row), Z502_H265_ENCODER_RET);
    assert(out.bps == 225000000u);
    g_master_on = 1;

    /* 4. Out-of-range percent rejected */
    fx_z502_h265_tick();
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_STATUS, 0, 0, &st) == FX_OK);
    req.expected_revision = st.revision;
    req.percent = 250u;
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_SET, &req, sizeof(req), &st) == FX_ARGUMENT);
    req.percent = 40u;
    assert(call_svc(FX_RESOURCE_CALL, tok, RWHQ_OP_SET, &req, sizeof(req), &st) == FX_ARGUMENT);

    /* 5. Deferred restore on detach during recording */
    g_movie_state = 1u;
    assert(call_svc(FX_RESOURCE_DETACH, tok, 0, 0, 0, 0) == FX_OK);
    fx_z502_h265_copy_row_for(&out, &g_table[49], sizeof(Row), Z502_H265_ENCODER_RET);
    assert(out.bps == 337500000u); /* active clip keeps setting */
    g_movie_state = 0u;
    fx_z502_h265_tick();
    fx_z502_h265_copy_row_for(&out, &g_table[49], sizeof(Row), Z502_H265_ENCODER_RET);
    assert(out.bps == 225000000u); /* restored to stock */

    printf("z50ii_h265_quality_host PASS\n");
    return 0;
}
