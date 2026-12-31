/* camera.af.face_dpad v1 on Nikon Z50II C1.03 (Slot 26).
 *
 * Hooks the AF arbitration request take call (Z502_FACE_DPAD_SITE) and shares
 * the live shooting switch dequeue hook (Z502_ISO_DBL_SITE) via
 * fx_z502_face_dpad_on_switch(). When enabled in Auto-area AF with Subject
 * Detection active and >= 2 detected subjects, pressing the multi-selector
 * picks the nearest subject in that screen direction and locks onto it via
 * MODE_SUBJECT (6); pressing OK releases the lock back to stock Auto-area AF.
 * Single-point, Wide-area, and 3D-tracking are untouched. Zero heap allocations. */
#include "services.h"
#include "af_firmware.h"
#include "ms_addrs.h"
#include "core/face_dpad.h"
#include "port_face_dpad.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum {
    COPY_KIND        = 0x188u,
    COPY_MODE        = 0x190u,
    COPY_ID          = 0x198u,
    COPY_COORDS      = 0x19cu,
    COPY_TRACKING    = 0x1b0u,
    KIND_AF          = 2u,
    MODE_KEEP        = 0u,
    MODE_CANDIDATE   = 1u,
    MODE_PLACE       = 4u,
    MODE_SUBJECT     = 6u,
    MODE_NOBODY      = 10u,
    DETECT_AUTO      = 1u,
    DETECT_MAX       = 6u,
    PART_CLASSES     = 14u,
    PART_CLASS_BYTES = 0x4ac8u,
    PART_STRIDE      = 0x2e0u,
    PART_FROM_OFF    = 0x2a0u,
    PART_POS_1       = 0xd0u,
    PART_POS_2       = 0x260u,
    PART_POS_0       = 0x234u,
    DPAD_GROUP       = 0u,
    DPAD_PROBE_MASK  = 0x10u
};

static _Atomic uint32_t s_enabled;
static _Atomic uint32_t s_ui_hints;
static _Atomic uint64_t s_af_ms;
static _Atomic uint32_t s_pending_cmd;
static _Atomic uint32_t s_stat_switches;
static _Atomic uint32_t s_stat_unlocks;
static _Atomic int32_t  s_stat_locked_id = -1;

/* Owned exclusively by the AF task thread. */
static FxFaceDpadAfState s_af = { .locked_id = -1 };
/* Owned exclusively by the shooting switch task thread. */
static FxFaceDpadKeyState s_ks;

#if defined(__aarch64__) && defined(FX_FREESTANDING)
static uint64_t call_stock_take(uint32_t *copy) {
    return ((uint64_t (*)(uint32_t *))(uintptr_t)Z502_FACE_DPAD_STOCK_TAKE)(copy);
}
static uint32_t call_dpad_allowed(uint32_t grp, uint32_t mask) {
    return ((uint32_t (*)(uint32_t, uint32_t))(uintptr_t)Z502_ISO_DBL_STOCK_ALLOW)(grp, mask);
}
#else
uint64_t fx_test_face_dpad_take(uint32_t *copy);
uint32_t fx_test_face_dpad_allowed(uint32_t grp, uint32_t mask);
static uint64_t call_stock_take(uint32_t *copy) { return fx_test_face_dpad_take(copy); }
static uint32_t call_dpad_allowed(uint32_t grp, uint32_t mask) { return fx_test_face_dpad_allowed(grp, mask); }
#endif

static uint64_t now_ms(void) {
    const uint64_t rate = fw_rate() / 1000u;
    return rate ? (fw_ticks() / rate) : 0u;
}

static int16_t read_i16(const volatile uint8_t *p, uint32_t off) {
    return *(const volatile int16_t *)(const volatile void *)(p + off);
}

static int32_t read_current_id(void) {
    const int32_t cur = FW_AT(int32_t, Z502_FACE_DPAD_CURRENT_ID_ADDR);
    if (cur >= 0 && cur < AF_SUBJECTS) return cur;
    return FW_AT(uint32_t, Z502_FACE_DPAD_CURRENT_ADDR) == AF_VALID
        ? FW_AT(int32_t, Z502_FACE_DPAD_CURRENT_ADDR + 4u)
        : -1;
}

static int is_auto_area_request(const uint32_t *w) {
    if (w[COPY_KIND / 4u] != KIND_AF) return 0;
    if (w[COPY_TRACKING / 4u] != 0u) return 0;
    switch (w[COPY_MODE / 4u]) {
    case MODE_KEEP:
    case MODE_CANDIDATE:
    case MODE_NOBODY:
        return 1;
    case MODE_PLACE:
        return w[COPY_COORDS / 4u] == UINT32_MAX && w[COPY_COORDS / 4u + 1u] == UINT32_MAX;
    default:
        return 0;
    }
}

static int read_part_center(uint64_t parts_base, const volatile uint8_t *e,
                            int16_t *out_cx, int16_t *out_cy) {
    if (!parts_base) return 0;
    for (uint32_t c = 0u; c < PART_CLASSES; ++c) {
        const int8_t k = (int8_t)e[AF_S_PART + c];
        if (k < 0 || k >= AF_SUBJECTS) continue;
        const uint64_t addr = parts_base + (uint64_t)c * PART_CLASS_BYTES +
                              (uint64_t)(uint8_t)k * PART_STRIDE;
        const volatile uint8_t *p = fw_view(addr, PART_STRIDE);
        if (!p) continue;
        const uint32_t from = af_word(p, PART_FROM_OFF);
        const uint32_t pos_off = (from == 1u) ? PART_POS_1 : (from == 2u) ? PART_POS_2 : PART_POS_0;
        *out_cx = read_i16(p, pos_off);
        *out_cy = read_i16(p, pos_off + 2u);
        return 1;
    }
    return 0;
}

static uint32_t collect_candidates(FxFaceDpadCand *out) {
    const uint64_t table = af_pointer(Z502_FACE_DPAD_TABLE_ADDR);
    const volatile uint8_t *t = table ? af_subjects(table) : 0;
    if (!t) return 0u;
    const uint64_t parts = af_pointer(Z502_FACE_DPAD_PARTS_ADDR);
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < AF_SUBJECTS; ++i) {
        const volatile uint8_t *e = t + i * AF_SUBJECT_BYTES;
        if (af_word(e, AF_S_STATE) != AF_VALID) continue;
        const int32_t id = (int32_t)af_word(e, AF_S_ID);
        if (id < 0 || id >= AF_SUBJECTS) continue;
        const uint32_t role = af_word(e, AF_S_ROLE);
        const uint8_t offered = (role == AF_ROLE_CHOSEN || (role != AF_ROLE_NONE && !e[AF_S_BLOCKED])) ? 1u : 0u;
        int16_t cx = 0, cy = 0;
        const uint8_t has_pos = (uint8_t)read_part_center(parts, e, &cx, &cy);
        out[n++] = (FxFaceDpadCand){
            .id = id,
            .birth = af_birth(e),
            .cx = cx,
            .cy = cy,
            .chosen = (role == AF_ROLE_CHOSEN) ? 1u : 0u,
            .offered = offered,
            .has_pos = has_pos,
            .pad = 0u
        };
    }
    return n;
}

/* Replaces Z502_FACE_DPAD_SITE (0x410c05c4: bl 0x40db3238) on the AF task thread. */
uint64_t fx_z502_face_dpad_take(uint32_t *copy);
uint64_t fx_z502_face_dpad_take(uint32_t *copy) {
    const uint64_t done = call_stock_take(copy);
    if (!copy) return done;

    const int on = atomic_load_explicit(&s_enabled, memory_order_acquire) && fx_z63_port_master_on();
    if (!on) {
        if (s_af.locked_id >= 0) {
            s_af.locked_id = -1;
            s_af.locked_birth = 0u;
        }
        atomic_store_explicit(&s_ui_hints, 0u, memory_order_release);
        atomic_store_explicit(&s_stat_locked_id, -1, memory_order_relaxed);
        (void)atomic_exchange_explicit(&s_pending_cmd, FX_FACE_DPAD_CMD_NONE, memory_order_acq_rel);
        return done;
    }

    const uint32_t det = FW_AT(uint32_t, Z502_FACE_DPAD_DETECTION_ADDR);
    const int active_auto = is_auto_area_request(copy) && det >= DETECT_AUTO && det <= DETECT_MAX;
    const uint32_t cmd = atomic_exchange_explicit(&s_pending_cmd, FX_FACE_DPAD_CMD_NONE, memory_order_acq_rel);
    const uint64_t t = now_ms();

    FxFaceDpadCand cands[FX_FACE_DPAD_MAX_CANDS];
    const uint32_t count = active_auto ? collect_candidates(cands) : 0u;
    const int32_t cur_id = active_auto ? read_current_id() : -1;
    uint32_t hints = 0u;
    const int32_t pick_id = fx_face_dpad_af_step(&s_af, active_auto, cands, count, cur_id, cmd, t, &hints);

    atomic_store_explicit(&s_af_ms, t, memory_order_release);
    atomic_store_explicit(&s_ui_hints, hints, memory_order_release);
    atomic_store_explicit(&s_stat_switches, s_af.switches, memory_order_relaxed);
    atomic_store_explicit(&s_stat_unlocks, s_af.unlocks, memory_order_relaxed);
    atomic_store_explicit(&s_stat_locked_id, s_af.locked_id, memory_order_relaxed);

    if (pick_id >= 0) {
        copy[COPY_ID / 4u] = (uint32_t)pick_id;
        copy[COPY_MODE / 4u] = MODE_SUBJECT;
    }
    return done;
}

static int on_shooting_screen(void) {
    const volatile uint8_t *scr = fw_view(Z502_ISO_DBL_SCREEN, 1u);
    if (!scr || *scr != 1u) return 0;
    return call_dpad_allowed(DPAD_GROUP, DPAD_PROBE_MASK) != 0u;
}

/* Called on the shooting switch task thread from fx_z502_iso_double_dequeue(). */
void fx_z502_face_dpad_on_switch(void *msg);
void fx_z502_face_dpad_on_switch(void *msg) {
    if (!msg) return;
    const int enabled = atomic_load_explicit(&s_enabled, memory_order_acquire) && fx_z63_port_master_on();
    if (!enabled && !s_ks.swallowed_g0) return;

    int can_intercept = 0;
    uint32_t hints = 0u;
    if (enabled && on_shooting_screen()) {
        const uint64_t t = now_ms();
        const uint64_t af_t = atomic_load_explicit(&s_af_ms, memory_order_acquire);
        if (af_t && t >= af_t && (t - af_t) <= FX_FACE_DPAD_STALE_MS) {
            hints = atomic_load_explicit(&s_ui_hints, memory_order_acquire);
            can_intercept = (hints & FX_FACE_DPAD_HINT_ACTIVE) != 0u;
        }
    }

    const uint32_t cmd = fx_face_dpad_filter_switch(&s_ks, (uint8_t *)msg, can_intercept, hints);
    if (cmd != FX_FACE_DPAD_CMD_NONE) {
        atomic_store_explicit(&s_pending_cmd, cmd, memory_order_release);
    }
}

static uint32_t route_reason(void) {
    const uint32_t a = fw_route(Z502_FACE_DPAD_SITE, Z502_FACE_DPAD_BEFORE);
    if (a != PORT_FACE_DPAD_READY) return a;
    return fw_route(Z502_ISO_DBL_SITE, Z502_ISO_DBL_BEFORE);
}

static void fill_status(FxServiceReply *a) {
    const uint32_t en = atomic_load_explicit(&s_enabled, memory_order_acquire);
    PortFaceDpadStatus st;
    memset(&st, 0, sizeof(st));
    st.abi = PORT_FACE_DPAD_VERSION;
    st.bytes = sizeof(st);
    st.reason = route_reason();
    st.enabled = en;
    st.switches = atomic_load_explicit(&s_stat_switches, memory_order_relaxed);
    st.unlocks = atomic_load_explicit(&s_stat_unlocks, memory_order_relaxed);
    st.locked_id = en ? atomic_load_explicit(&s_stat_locked_id, memory_order_relaxed) : -1;
    memcpy(a->data, &st, sizeof(st));
    a->bytes = sizeof(st);
}

static FxResult face_dpad_call(FxPlatformOwner *owner, uint32_t op,
                               const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (!q || !a) return FX_ARGUMENT;
    if (op == PORT_FACE_DPAD_STATUS) {
        if (q->bytes) return FX_ARGUMENT;
        fill_status(a);
        return FX_OK;
    }
    if (op == PORT_FACE_DPAD_RESTORE) {
        if (q->bytes) return FX_ARGUMENT;
        atomic_store_explicit(&s_enabled, 0u, memory_order_release);
        atomic_store_explicit(&s_ui_hints, 0u, memory_order_release);
        atomic_store_explicit(&s_pending_cmd, FX_FACE_DPAD_CMD_CLEAR, memory_order_release);
        fill_status(a);
        return FX_OK;
    }
    if (op == PORT_FACE_DPAD_SET) {
        PortFaceDpadSet req;
        if (q->bytes != sizeof(req)) return FX_ARGUMENT;
        memcpy(&req, q->data, sizeof(req));
        if (req.reserved || req.enabled > 1u) return FX_ARGUMENT;
        if (req.enabled && route_reason() != PORT_FACE_DPAD_READY) {
            fill_status(a);
            return FX_CAPABILITY;
        }
        atomic_store_explicit(&s_enabled, req.enabled, memory_order_release);
        if (!req.enabled) {
            atomic_store_explicit(&s_ui_hints, 0u, memory_order_release);
            atomic_store_explicit(&s_pending_cmd, FX_FACE_DPAD_CMD_CLEAR, memory_order_release);
        }
        fill_status(a);
        return FX_OK;
    }
    return FX_CAPABILITY;
}

static void face_dpad_stop(void) {
    atomic_store_explicit(&s_enabled, 0u, memory_order_release);
    atomic_store_explicit(&s_ui_hints, 0u, memory_order_release);
    atomic_store_explicit(&s_pending_cmd, FX_FACE_DPAD_CMD_CLEAR, memory_order_release);
}

const FxZ63ModuleService fx_z502_face_dpad_service = {
    .call = face_dpad_call,
    .stop = face_dpad_stop,
};
