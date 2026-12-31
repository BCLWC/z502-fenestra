/* Host unit test for Z50II Slot 27 camera.af.spaf v1 via z50ii_ms_stubs.c. */
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "services.h"
#include "core/spaf.h"
#include "port_spaf.h"

extern _Atomic uint32_t fx_z502_spaf_active;
extern _Atomic uint32_t fx_z502_spaf_dualbox_active;
extern _Atomic uint32_t fx_z502_spaf_s2_hits;
extern void fx_z502_spaf_s1_producer(uint8_t *det, uint8_t *out, const uint8_t *af_cfg);
extern void fx_z502_spaf_tick(void);

/* Stubs for other slots referenced by z50ii_ms_stubs.c */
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
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void) {}

static int g_master = 1;
static uint32_t g_stock_s1_calls;
static uint32_t g_commit_calls;
static uint32_t g_last_commit_status;
static uint32_t g_last_commit_cls;
static uint32_t g_arb_eval_calls;
static uint32_t g_arb_notify_calls;
static uint32_t g_arb_commit_calls;
static uint16_t g_arb_changed = 1u;
static uint32_t g_allowed_mask = 0x7fu;
static uint32_t g_mode_check_ret = 1u;
static uint8_t  g_s1_state[0x40];

int fx_z63_port_master_on(void) { return g_master; }

void fx_test_spaf_stock_s1(uint8_t *det, uint8_t *out, const uint8_t *af_cfg) {
    (void)det; (void)out; (void)af_cfg;
    g_stock_s1_calls++;
}

void fx_test_spaf_grid_to_px(const uint16_t grid_rect[4], int16_t px_rect[4]) {
    /* 100 px per grid cell for deterministic host testing */
    px_rect[0] = (int16_t)(grid_rect[0] * 100u);
    px_rect[1] = (int16_t)(grid_rect[1] * 100u);
    px_rect[2] = (int16_t)(grid_rect[2] * 100u);
    px_rect[3] = (int16_t)(grid_rect[3] * 100u);
}

uint32_t fx_test_spaf_subject_filter(uint32_t cls) {
    return (cls < 32u && ((g_allowed_mask >> cls) & 1u)) ? 1u : 0u;
}

uint32_t fx_test_spaf_subject_mode_check(uint32_t sub_type, uint32_t cls) {
    (void)sub_type; (void)cls;
    return g_mode_check_ret;
}

void fx_test_spaf_target_commit(uint8_t *det, uint32_t status, uint32_t cls, uint32_t flag) {
    (void)det; (void)flag;
    g_commit_calls++;
    g_last_commit_status = status;
    g_last_commit_cls = cls;
}

void fx_test_spaf_arb_eval(uint32_t count, const uint32_t *dsids, uint16_t *changed) {
    assert(count == 2u && dsids[0] == 0x2069u && dsids[1] == 0x040020f6u);
    g_arb_eval_calls++;
    *changed = g_arb_changed;
}

void fx_test_spaf_arb_notify(uint32_t count, const uint32_t *dsids) {
    assert(count == 2u && dsids[0] == 0x2069u && dsids[1] == 0x040020f6u);
    g_arb_notify_calls++;
}

void fx_test_spaf_arb_commit(void) {
    g_arb_commit_calls++;
}

uint8_t *fx_test_spaf_s1_state(void) {
    return g_s1_state;
}

static void put_u32(uint8_t *p, uint32_t off, uint32_t v) { memcpy(p + off, &v, 4u); }
static void put_u16(uint8_t *p, uint32_t off, uint16_t v) { memcpy(p + off, &v, 2u); }
static void put_i16(uint8_t *p, uint32_t off, int16_t v)  { memcpy(p + off, &v, 2u); }
static uint32_t get_u32(const uint8_t *p, uint32_t off) { uint32_t v; memcpy(&v, p + off, 4u); return v; }

static void set_slot(uint8_t *slot, uint8_t invalid, uint8_t suppressed, uint32_t cls,
                     int16_t px, int16_t py, uint16_t pw, uint16_t ph,
                     int16_t fx, int16_t fy, uint16_t fw, uint16_t fh) {
    memset(slot, 0, 0x100u);
    slot[0x08] = invalid;
    slot[0x09] = suppressed;
    put_u32(slot, 0x0cu, cls);
    put_i16(slot, 0x24u, px);
    put_i16(slot, 0x26u, py);
    put_u16(slot, 0x28u, pw);
    put_u16(slot, 0x2au, ph);
    put_i16(slot, 0x38u, fx);
    put_i16(slot, 0x3au, fy);
    put_u16(slot, 0x3cu, fw);
    put_u16(slot, 0x3eu, fh);
}

static FxResult call_svc(FxNamedBinding *b, uint64_t *cookie, uint32_t op,
                         const void *in, uint32_t in_bytes,
                         FxSpafStatus *out_st) {
    FxServiceRequest q;
    FxServiceReply a;
    memset(&q, 0, sizeof(q));
    memset(&a, 0, sizeof(a));
    if (in && in_bytes) {
        memcpy(q.data, in, in_bytes);
        q.bytes = in_bytes;
    }
    q.arg[2] = op;
    FxResult r = fx_z63_module_service_resource(0, FX_RESOURCE_CALL, b, 0, 1u, cookie, &q, &a);
    if (out_st && r == FX_OK) {
        assert(a.bytes == sizeof(*out_st));
        memcpy(out_st, a.data, sizeof(*out_st));
    }
    return r;
}

static void test_core(void) {
    uint16_t cx = 0, cy = 0;
    fx_spaf_decode_cursor(0x7fffu, 0x7fffu, &cx, &cy);
    assert(cx == 14u && cy == 7u);
    fx_spaf_decode_cursor(4u, 4u, &cx, &cy);
    assert(cx == 0u && cy == 0u);
    fx_spaf_decode_cursor(0u, 2u, &cx, &cy);
    assert(cx == 0u && cy == 0u);
    fx_spaf_decode_cursor(40u, 40u, &cx, &cy);
    assert(cx == 28u && cy == 16u);

    uint16_t g1[4], g3[4];
    fx_spaf_build_grid_rects(0u, 0u, g1, g3);
    assert(g1[0] == 0 && g1[1] == 0 && g1[2] == 1 && g1[3] == 1);
    assert(g3[0] == 0 && g3[1] == 0 && g3[2] == 2 && g3[3] == 2);

    fx_spaf_build_grid_rects(14u, 7u, g1, g3);
    assert(g1[0] == 14 && g1[1] == 7 && g1[2] == 15 && g1[3] == 8);
    assert(g3[0] == 13 && g3[1] == 6 && g3[2] == 16 && g3[3] == 9);

    fx_spaf_build_grid_rects(28u, 16u, g1, g3);
    assert(g1[0] == 28 && g1[1] == 16 && g1[2] == 29 && g1[3] == 17);
    assert(g3[0] == 27 && g3[1] == 15 && g3[2] == 29 && g3[3] == 17);

    /* Acquire closest valid candidate inside 1x1, skip suppressed/invalid/cls=3/disallowed */
    const FxSpafRect p1 = { 1000, 700, 1100, 800 };
    const FxSpafRect p3 = { 900, 600, 1200, 900 };
    FxSpafSubject cands[6];
    memset(cands, 0, sizeof(cands));
    /* idx 0: suppressed inside 1x1 */
    cands[0] = (FxSpafSubject){ .primary = {1050, 750, 20, 20}, .cls = 1u, .valid = 1u, .suppressed = 1u, .allowed = 1u };
    /* idx 1: disallowed */
    cands[1] = (FxSpafSubject){ .primary = {1050, 750, 20, 20}, .cls = 2u, .valid = 1u, .allowed = 0u };
    /* idx 2: outside 1x1 (inside 3x3) */
    cands[2] = (FxSpafSubject){ .primary = {1150, 750, 20, 20}, .cls = 1u, .valid = 1u, .allowed = 1u };
    /* idx 3: valid farther inside 1x1 */
    cands[3] = (FxSpafSubject){ .primary = {1010, 710, 20, 20}, .cls = 1u, .valid = 1u, .allowed = 1u };
    /* idx 4: valid closer using fallback box (primary w==0) */
    cands[4] = (FxSpafSubject){ .primary = {0, 0, 0, 0}, .fallback = {1050, 750, 20, 20}, .cls = 2u, .valid = 1u, .allowed = 1u };
    /* idx 5: cls=3 none */
    cands[5] = (FxSpafSubject){ .primary = {1050, 750, 20, 20}, .cls = 3u, .valid = 1u, .allowed = 1u };

    FxSpafDecision d = fx_spaf_select(0, cands, 6u, &p1, &p3, FX_SPAF_HYST_3X3, 0u);
    assert(d.kind == FX_SPAF_DECISION_ACQUIRE && d.cand_idx == 4u && d.status == 1u && d.commit_cls == 2u);

    /* 3x3 retain vs 1x1 strict drop */
    FxSpafSubject trk = { .primary = {1150, 750, 20, 20}, .cls = 1u, .valid = 1u, .allowed = 1u };
    d = fx_spaf_select(&trk, 0, 0u, &p1, &p3, FX_SPAF_HYST_3X3, 0u);
    assert(d.kind == FX_SPAF_DECISION_RETAIN && d.status == 0u && d.commit_cls == 1u);

    d = fx_spaf_select(&trk, 0, 0u, &p1, &p3, FX_SPAF_HYST_1X1, 0u);
    assert(d.kind == FX_SPAF_DECISION_NONE && d.status == 10u && d.commit_cls == 3u);

    /* sub_type == 5 yields status 4 on NONE */
    d = fx_spaf_select(&trk, 0, 0u, &p1, &p3, FX_SPAF_HYST_1X1, 5u);
    assert(d.kind == FX_SPAF_DECISION_NONE && d.status == 4u && d.commit_cls == 3u);
}

int main(void) {
    test_core();

    FxNamedBinding b;
    memset(&b, 0, sizeof(b));
    b.bytes = 27u; /* Z502_MS_SPAF */
    uint64_t cookie = 0u;
    assert(fx_z63_module_service_resource(0, FX_RESOURCE_ATTACH, &b, 0, 1u, &cookie, 0, 0) == FX_OK);

    FxSpafStatus st;
    assert(call_svc(&b, &cookie, FX_SPAF_GET, 0, 0u, &st) == FX_OK);
    assert(st.config.enabled == 0u && st.active == 0u);

    /* Invalid config rejected */
    FxSpafConfig bad = { 2u, 0u, 1u, 0u };
    assert(call_svc(&b, &cookie, FX_SPAF_SET, &bad, sizeof(bad), &st) == FX_ARGUMENT);
    bad = (FxSpafConfig){ 1u, 0u, 1u, 99u };
    assert(call_svc(&b, &cookie, FX_SPAF_SET, &bad, sizeof(bad), &st) == FX_ARGUMENT);

    uint8_t det[0x800], out[0x200], af_cfg[0x200];
    memset(det, 0, sizeof(det));
    memset(out, 0, sizeof(out));
    memset(af_cfg, 0, sizeof(af_cfg));
    memset(g_s1_state, 0, sizeof(g_s1_state));

    /* Disabled -> stock passthrough */
    fx_z502_spaf_s1_producer(det, out, af_cfg);
    assert(g_stock_s1_calls == 1u && g_commit_calls == 0u);

    /* Enable 3x3 + dual_box -> triggers Arbitrator refresh */
    FxSpafConfig on = { 1u, FX_SPAF_HYST_3X3, 1u, 0u };
    assert(call_svc(&b, &cookie, FX_SPAF_SET, &on, sizeof(on), &st) == FX_OK);
    assert(st.active == 1u && atomic_load(&fx_z502_spaf_active) == 1u);
    assert(atomic_load(&fx_z502_spaf_dualbox_active) == 1u);
    assert(g_arb_eval_calls == 1u && g_arb_notify_calls == 1u && g_arb_commit_calls == 1u);

    /* Pinpoint/Dynamic (+0x14 != 0 or +0xc0 != 0) -> stock passthrough */
    put_u32(af_cfg, 0x14u, 2u);
    fx_z502_spaf_s1_producer(det, out, af_cfg);
    assert(g_stock_s1_calls == 2u);
    put_u32(af_cfg, 0x14u, 0u);
    put_u32(af_cfg, 0xc0u, 1u);
    fx_z502_spaf_s1_producer(det, out, af_cfg);
    assert(g_stock_s1_calls == 3u);
    put_u32(af_cfg, 0xc0u, 0u);

    /* Touch-tracking (+0x20 == 6/8 or +0x18==0 && +0x1c==1) -> stock passthrough */
    put_u32(g_s1_state, 0x20u, 6u);
    fx_z502_spaf_s1_producer(det, out, af_cfg);
    assert(g_stock_s1_calls == 4u);
    put_u32(g_s1_state, 0x20u, 0u);
    put_u32(g_s1_state, 0x18u, 0u);
    put_u32(g_s1_state, 0x1cu, 1u);
    fx_z502_spaf_s1_producer(det, out, af_cfg);
    assert(g_stock_s1_calls == 5u);
    put_u32(g_s1_state, 0x1cu, 0u);

    /* Cursor at grid (14, 7) => raw (18, 11) => px_1x1 [1400..1500, 700..800] */
    put_u32(det, 0x04u, 42u);
    put_u16(out, 0x19cu, 18u);
    put_u16(out, 0x19eu, 11u);
    set_slot(det + 0x10u, 1u, 0u, 3u, 0, 0, 0, 0, 0, 0, 0, 0);
    set_slot(det + 0x110u + 2u * 0x100u, 0u, 0u, 1u, 1450, 750, 40, 40, 0, 0, 0, 0);
    put_u32(g_s1_state, 0x10u, 3u);

    fx_z502_spaf_s1_producer(det, out, af_cfg);
    assert(get_u32(out, 0x18cu) == 42u);
    assert(get_u32(out, 0x190u) == 1u);
    assert(get_u32(out, 0x194u) == 2u);
    assert(get_u32(g_s1_state, 0x10u) == 4u);
    assert(g_commit_calls == 1u && g_last_commit_status == 1u && g_last_commit_cls == 1u);

    /* Tracked moves to 3x3 ring (1550, 750) -> retained + latch set when mode_check == 0 */
    g_mode_check_ret = 0u;
    set_slot(det + 0x10u, 0u, 0u, 1u, 1550, 750, 40, 40, 0, 0, 0, 0);
    fx_z502_spaf_s1_producer(det, out, af_cfg);
    assert(get_u32(out, 0x190u) == 0u && g_s1_state[0x00] == 1u);

    /* Master switch off -> tick zeroes gates */
    g_master = 0;
    fx_z502_spaf_tick();
    assert(atomic_load(&fx_z502_spaf_active) == 0u);
    assert(atomic_load(&fx_z502_spaf_dualbox_active) == 0u);
    g_master = 1;
    fx_z502_spaf_tick();
    assert(atomic_load(&fx_z502_spaf_active) == 1u);

    /* RESTORE turns off and triggers Arbitrator refresh */
    assert(call_svc(&b, &cookie, FX_SPAF_RESTORE, 0, 0u, &st) == FX_OK);
    assert(st.config.enabled == 0u && st.active == 0u);
    assert(g_arb_eval_calls == 2u && g_arb_notify_calls == 2u && g_arb_commit_calls == 2u);
    assert(st.s1_hits == 2u && st.s1_acquired == 1u && st.s1_retained == 1u);

    assert(fx_z63_module_service_resource(0, FX_RESOURCE_DETACH, &b, 0, 1u, &cookie, 0, 0) == FX_OK);
    puts("z50ii_spaf_host PASS");
    return 0;
}
