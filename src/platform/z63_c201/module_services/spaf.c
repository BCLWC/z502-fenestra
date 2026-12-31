/* camera.af.spaf v1 on Nikon Z50II C1.03 (Slot 27).
 *
 * Enables eye/face/subject detection inside Single-point AF with 1x1 acquire /
 * clamped 3x3 retain hysteresis (or strict 1x1) and optional dual-box display.
 * Pinpoint AF, Dynamic-area AF, and touch-tracking fall through to stock Nikon
 * behavior. All firmware addresses are injected via Z502_SPAF_* defines from
 * targets/z50ii_c103/services/spaf.json (zero hardcoded addresses here). */
#include "services.h"
#include "ms_addrs.h"
#include "core/spaf.h"
#include "port_spaf.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum {
    /* AF_CFG fields */
    AF_CFG_MODE_OFF       = 0x14u,
    AF_CFG_SUB_BOX_OFF    = 0x80u,
    AF_CFG_PINPOINT_OFF   = 0xc0u,
    AF_CFG_SUB_TYPE_OFF   = 0x138u,

    /* S1 state struct at Z502_SPAF_S1_STATE_ADDR */
    S1_STATE_LATCH_OFF    = 0x00u,
    S1_STATE_PHASE_OFF    = 0x10u,
    S1_STATE_TRACK_A_OFF  = 0x18u,
    S1_STATE_TRACK_B_OFF  = 0x1cu,
    S1_STATE_MODE_OFF     = 0x20u,

    /* Detection input (det) layout */
    DET_FRAME_ID_OFF      = 0x04u,
    DET_TRACKED_OFF       = 0x10u,
    DET_CAND_BASE_OFF     = 0x110u,
    DET_SLOT_STRIDE       = 0x100u,
    SLOT_INVALID_OFF      = 0x08u,
    SLOT_SUPPRESSED_OFF   = 0x09u,
    SLOT_CLS_OFF          = 0x0cu,
    SLOT_PRI_BOX_OFF      = 0x24u,
    SLOT_FB_BOX_OFF       = 0x38u,

    /* Output (out) layout */
    OUT_FRAME_ID_OFF      = 0x18cu,
    OUT_STATUS_OFF        = 0x190u,
    OUT_CAND_IDX_OFF      = 0x194u,
    OUT_CURSOR_X_OFF      = 0x19cu,
    OUT_CURSOR_Y_OFF      = 0x19eu,
    OUT_SUB_FLAG_OFF      = 0x1acu,
    OUT_TRACKING_OFF      = 0x1b0u,

    /* Arbitrator DSIDs refreshed on toggle */
    ARB_DSID_0            = 0x00002069u,
    ARB_DSID_1            = 0x040020f6u
};

/* Exported to z50ii_ms_gates.S */
_Atomic uint32_t fx_z502_spaf_active;
_Atomic uint32_t fx_z502_spaf_dualbox_active;
_Atomic uint32_t fx_z502_spaf_s2_hits;

static _Atomic uint32_t s_enabled;
static _Atomic uint32_t s_hyst_mode = FX_SPAF_HYST_3X3;
static _Atomic uint32_t s_dual_box = 1u;
static _Atomic uint32_t s_stat_s1_hits;
static _Atomic uint32_t s_stat_s1_acquired;
static _Atomic uint32_t s_stat_s1_retained;
static _Atomic uint32_t s_stat_arb_refreshes;

extern int fx_z63_port_master_on(void);

#if defined(__aarch64__) && defined(FX_FREESTANDING)
static void call_stock_s1(uint8_t *det, uint8_t *out, const uint8_t *af_cfg) {
    ((void (*)(uint8_t *, uint8_t *, const uint8_t *))(uintptr_t)Z502_SPAF_STOCK_S1)(det, out, af_cfg);
}
static void call_grid_to_px(const uint16_t grid_rect[4], int16_t px_rect[4]) {
    ((void (*)(const uint16_t *, int16_t *))(uintptr_t)Z502_SPAF_GRID_TO_PX)(grid_rect, px_rect);
}
static uint32_t call_subject_filter(uint32_t cls) {
    return ((uint32_t (*)(uint32_t))(uintptr_t)Z502_SPAF_SUBJECT_FILTER)(cls);
}
static uint32_t call_subject_mode_check(uint32_t sub_type, uint32_t cls) {
    return ((uint32_t (*)(uint32_t, uint32_t))(uintptr_t)Z502_SPAF_SUBJECT_MODE_CHECK)(sub_type, cls);
}
static void call_target_commit(uint8_t *det, uint32_t status, uint32_t cls, uint32_t flag) {
    ((void (*)(uint8_t *, uint32_t, uint32_t, uint32_t))(uintptr_t)Z502_SPAF_TARGET_COMMIT)(det, status, cls, flag);
}
static void call_arb_eval(uint32_t count, const uint32_t *dsids, uint16_t *changed) {
    ((void (*)(uint32_t, const uint32_t *, uint16_t *))(uintptr_t)Z502_SPAF_ARB_EVAL)(count, dsids, changed);
}
static void call_arb_notify(uint32_t count, const uint32_t *dsids) {
    ((void (*)(uint32_t, const uint32_t *))(uintptr_t)Z502_SPAF_ARB_NOTIFY)(count, dsids);
}
static void call_arb_commit(void) {
    ((void (*)(void))(uintptr_t)Z502_SPAF_ARB_COMMIT)();
}
static volatile uint8_t *s1_state_ptr(void) {
    return (volatile uint8_t *)(uintptr_t)Z502_SPAF_S1_STATE_ADDR;
}
#else
void fx_test_spaf_stock_s1(uint8_t *det, uint8_t *out, const uint8_t *af_cfg);
void fx_test_spaf_grid_to_px(const uint16_t grid_rect[4], int16_t px_rect[4]);
uint32_t fx_test_spaf_subject_filter(uint32_t cls);
uint32_t fx_test_spaf_subject_mode_check(uint32_t sub_type, uint32_t cls);
void fx_test_spaf_target_commit(uint8_t *det, uint32_t status, uint32_t cls, uint32_t flag);
void fx_test_spaf_arb_eval(uint32_t count, const uint32_t *dsids, uint16_t *changed);
void fx_test_spaf_arb_notify(uint32_t count, const uint32_t *dsids);
void fx_test_spaf_arb_commit(void);
uint8_t *fx_test_spaf_s1_state(void);

static void call_stock_s1(uint8_t *det, uint8_t *out, const uint8_t *af_cfg) {
    fx_test_spaf_stock_s1(det, out, af_cfg);
}
static void call_grid_to_px(const uint16_t grid_rect[4], int16_t px_rect[4]) {
    fx_test_spaf_grid_to_px(grid_rect, px_rect);
}
static uint32_t call_subject_filter(uint32_t cls) {
    return fx_test_spaf_subject_filter(cls);
}
static uint32_t call_subject_mode_check(uint32_t sub_type, uint32_t cls) {
    return fx_test_spaf_subject_mode_check(sub_type, cls);
}
static void call_target_commit(uint8_t *det, uint32_t status, uint32_t cls, uint32_t flag) {
    fx_test_spaf_target_commit(det, status, cls, flag);
}
static void call_arb_eval(uint32_t count, const uint32_t *dsids, uint16_t *changed) {
    fx_test_spaf_arb_eval(count, dsids, changed);
}
static void call_arb_notify(uint32_t count, const uint32_t *dsids) {
    fx_test_spaf_arb_notify(count, dsids);
}
static void call_arb_commit(void) {
    fx_test_spaf_arb_commit();
}
static volatile uint8_t *s1_state_ptr(void) {
    return (volatile uint8_t *)fx_test_spaf_s1_state();
}
#endif

static uint32_t rd_u32(const volatile uint8_t *p, uint32_t off) {
    uint32_t v;
    memcpy(&v, (const void *)(p + off), sizeof(v));
    return v;
}

static uint16_t rd_u16(const volatile uint8_t *p, uint32_t off) {
    uint16_t v;
    memcpy(&v, (const void *)(p + off), sizeof(v));
    return v;
}

static int16_t rd_i16(const volatile uint8_t *p, uint32_t off) {
    int16_t v;
    memcpy(&v, (const void *)(p + off), sizeof(v));
    return v;
}

static void wr_u32(volatile uint8_t *p, uint32_t off, uint32_t v) {
    memcpy((void *)(p + off), &v, sizeof(v));
}

static void sync_gates(void) {
    const uint32_t on = (atomic_load_explicit(&s_enabled, memory_order_acquire) &&
                         fx_z63_port_master_on()) ? 1u : 0u;
    const uint32_t dual = (on && atomic_load_explicit(&s_dual_box, memory_order_acquire)) ? 1u : 0u;
    atomic_store_explicit(&fx_z502_spaf_active, on, memory_order_release);
    atomic_store_explicit(&fx_z502_spaf_dualbox_active, dual, memory_order_release);
}

static void refresh_arbitrator(void) {
    const uint32_t dsids[2] = { ARB_DSID_0, ARB_DSID_1 };
    uint16_t changed = 0u;
    call_arb_eval(2u, dsids, &changed);
    call_arb_notify(2u, dsids);
    if ((changed & 0xffu) != 0u) {
        call_arb_commit();
    }
    atomic_fetch_add_explicit(&s_stat_arb_refreshes, 1u, memory_order_relaxed);
}

static void read_box(const uint8_t *slot, uint32_t off, FxSpafBox *out) {
    out->cx = rd_i16(slot, off);
    out->cy = rd_i16(slot, off + 2u);
    out->w  = rd_u16(slot, off + 4u);
    out->h  = rd_u16(slot, off + 6u);
}

static void read_subject(const uint8_t *slot, FxSpafSubject *out) {
    memset(out, 0, sizeof(*out));
    out->valid = (slot[SLOT_INVALID_OFF] == 0u) ? 1u : 0u;
    out->suppressed = (slot[SLOT_SUPPRESSED_OFF] != 0u) ? 1u : 0u;
    out->cls = rd_u32(slot, SLOT_CLS_OFF);
    read_box(slot, SLOT_PRI_BOX_OFF, &out->primary);
    read_box(slot, SLOT_FB_BOX_OFF, &out->fallback);
    if (out->valid && !out->suppressed && out->cls != FX_SPAF_CLS_NONE) {
        out->allowed = (call_subject_filter(out->cls) != 0u) ? 1u : 0u;
    }
}

void fx_z502_spaf_s1_producer(uint8_t *det, uint8_t *out, const uint8_t *af_cfg);
void fx_z502_spaf_s1_producer(uint8_t *det, uint8_t *out, const uint8_t *af_cfg) {
    if (!atomic_load_explicit(&fx_z502_spaf_active, memory_order_acquire) ||
        !det || !out || !af_cfg) {
        call_stock_s1(det, out, af_cfg);
        return;
    }

    /* Exact Single-point AF only (excludes Pinpoint AF and Dynamic-area AF). */
    if (rd_u32(af_cfg, AF_CFG_MODE_OFF) != 0u ||
        rd_u32(af_cfg, AF_CFG_PINPOINT_OFF) != 0u) {
        call_stock_s1(det, out, af_cfg);
        return;
    }

    volatile uint8_t *st = s1_state_ptr();
    if (!st) {
        call_stock_s1(det, out, af_cfg);
        return;
    }

    /* Defer touch-tracking ownership cleanly to stock Nikon. */
    const uint32_t s1_mode = rd_u32(st, S1_STATE_MODE_OFF);
    if (s1_mode == 6u || s1_mode == 8u ||
        (rd_u32(st, S1_STATE_TRACK_A_OFF) == 0u && rd_u32(st, S1_STATE_TRACK_B_OFF) == 1u)) {
        call_stock_s1(det, out, af_cfg);
        return;
    }

    atomic_fetch_add_explicit(&s_stat_s1_hits, 1u, memory_order_relaxed);

    const uint32_t sub_type = rd_u32(af_cfg, AF_CFG_SUB_TYPE_OFF);
    wr_u32(out, OUT_FRAME_ID_OFF, rd_u32(det, DET_FRAME_ID_OFF));
    wr_u32(out, OUT_TRACKING_OFF, 0u);
    out[OUT_SUB_FLAG_OFF] = (sub_type == FX_SPAF_SUBTYPE_PLACE &&
                             rd_u16(af_cfg, AF_CFG_SUB_BOX_OFF) != 0u) ? 1u : 0u;

    uint16_t cx = 0u, cy = 0u;
    fx_spaf_decode_cursor(rd_u16(out, OUT_CURSOR_X_OFF), rd_u16(out, OUT_CURSOR_Y_OFF), &cx, &cy);

    uint16_t g1[4], g3[4];
    int16_t p1[4] = {0}, p3[4] = {0};
    fx_spaf_build_grid_rects(cx, cy, g1, g3);
    call_grid_to_px(g1, p1);
    call_grid_to_px(g3, p3);

    const FxSpafRect px_1x1 = { p1[0], p1[1], p1[2], p1[3] };
    const FxSpafRect px_3x3 = { p3[0], p3[1], p3[2], p3[3] };

    FxSpafSubject tracked;
    read_subject(det + DET_TRACKED_OFF, &tracked);
    /* Tracked slot does not use candidate suppression byte (+0x09). */
    tracked.suppressed = 0u;
    if (tracked.valid && tracked.cls != FX_SPAF_CLS_NONE) {
        tracked.allowed = (call_subject_filter(tracked.cls) != 0u) ? 1u : 0u;
    }

    FxSpafSubject cands[FX_SPAF_MAX_CANDS];
    for (uint32_t i = 0u; i < FX_SPAF_MAX_CANDS; ++i) {
        read_subject(det + DET_CAND_BASE_OFF + i * DET_SLOT_STRIDE, &cands[i]);
    }

    const uint32_t hyst = atomic_load_explicit(&s_hyst_mode, memory_order_acquire);
    const FxSpafDecision dec = fx_spaf_select(&tracked, cands, FX_SPAF_MAX_CANDS,
                                              &px_1x1, &px_3x3, hyst, sub_type);
    if (dec.kind == FX_SPAF_DECISION_PASSTHROUGH) {
        call_stock_s1(det, out, af_cfg);
        return;
    }

    if (dec.kind == FX_SPAF_DECISION_RETAIN) {
        wr_u32(out, OUT_STATUS_OFF, FX_SPAF_STATUS_RETAIN);
        atomic_fetch_add_explicit(&s_stat_s1_retained, 1u, memory_order_relaxed);
    } else if (dec.kind == FX_SPAF_DECISION_ACQUIRE) {
        wr_u32(out, OUT_STATUS_OFF, FX_SPAF_STATUS_ACQUIRE);
        wr_u32(out, OUT_CAND_IDX_OFF, dec.cand_idx);
        atomic_fetch_add_explicit(&s_stat_s1_acquired, 1u, memory_order_relaxed);
    } else {
        wr_u32(out, OUT_STATUS_OFF, dec.status);
    }

    if (rd_u32(st, S1_STATE_PHASE_OFF) == 3u) {
        wr_u32(st, S1_STATE_PHASE_OFF, 4u);
    }

    call_target_commit(det, dec.status, dec.commit_cls, 0u);

    if (dec.status == FX_SPAF_STATUS_RETAIN && det[DET_TRACKED_OFF + SLOT_INVALID_OFF] == 0u) {
        const uint32_t tcls = rd_u32(det, DET_TRACKED_OFF + SLOT_CLS_OFF);
        if (tcls != FX_SPAF_CLS_NONE && call_subject_mode_check(sub_type, tcls) == 0u) {
            st[S1_STATE_LATCH_OFF] = 1u;
        }
    }
}

void fx_z502_spaf_tick(void);
void fx_z502_spaf_tick(void) {
    sync_gates();
}

static void fill_status(FxServiceReply *a) {
    FxSpafStatus st;
    memset(&st, 0, sizeof(st));
    st.config.enabled = atomic_load_explicit(&s_enabled, memory_order_acquire);
    st.config.hysteresis_mode = atomic_load_explicit(&s_hyst_mode, memory_order_acquire);
    st.config.dual_box = atomic_load_explicit(&s_dual_box, memory_order_acquire);
    st.config.reserved = 0u;
    st.active = atomic_load_explicit(&fx_z502_spaf_active, memory_order_acquire);
    st.s1_hits = atomic_load_explicit(&s_stat_s1_hits, memory_order_relaxed);
    st.s1_acquired = atomic_load_explicit(&s_stat_s1_acquired, memory_order_relaxed);
    st.s1_retained = atomic_load_explicit(&s_stat_s1_retained, memory_order_relaxed);
    st.s2_dualbox_hits = atomic_load_explicit(&fx_z502_spaf_s2_hits, memory_order_relaxed);
    st.arb_refreshes = atomic_load_explicit(&s_stat_arb_refreshes, memory_order_relaxed);
    memcpy(a->data, &st, sizeof(st));
    a->bytes = sizeof(st);
}

static void reset_to_stock(void) {
    const uint32_t was_on = atomic_exchange_explicit(&s_enabled, 0u, memory_order_acq_rel);
    sync_gates();
    if (was_on) {
        refresh_arbitrator();
    }
}

static FxResult spaf_call(FxPlatformOwner *owner, uint32_t op,
                          const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (!q || !a) return FX_ARGUMENT;
    if (op == FX_SPAF_GET) {
        if (q->bytes != 0u) return FX_ARGUMENT;
        sync_gates();
        fill_status(a);
        return FX_OK;
    }
    if (op == FX_SPAF_RESTORE) {
        if (q->bytes != 0u) return FX_ARGUMENT;
        reset_to_stock();
        fill_status(a);
        return FX_OK;
    }
    if (op == FX_SPAF_SET) {
        FxSpafConfig cfg;
        if (q->bytes != sizeof(cfg)) return FX_ARGUMENT;
        memcpy(&cfg, q->data, sizeof(cfg));
        if (cfg.reserved != 0u || cfg.enabled > 1u ||
            cfg.hysteresis_mode > FX_SPAF_HYST_1X1 || cfg.dual_box > 1u) {
            return FX_ARGUMENT;
        }
        const uint32_t old_en = atomic_exchange_explicit(&s_enabled, cfg.enabled, memory_order_acq_rel);
        atomic_store_explicit(&s_hyst_mode, cfg.hysteresis_mode, memory_order_release);
        const uint32_t old_dual = atomic_exchange_explicit(&s_dual_box, cfg.dual_box, memory_order_acq_rel);
        sync_gates();
        if (old_en != cfg.enabled || old_dual != cfg.dual_box) {
            refresh_arbitrator();
        }
        fill_status(a);
        return FX_OK;
    }
    return FX_CAPABILITY;
}

static void spaf_stop(void) {
    reset_to_stock();
}

const FxZ63ModuleService fx_z502_spaf_service = {
    .call = spaf_call,
    .stop = spaf_stop,
};
