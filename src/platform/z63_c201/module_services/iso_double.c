/* camera.exposure.iso_double v1 on Nikon Z50II C1.03 (Slot 25).
 *
 * Hooks the single lock-free switch-message dequeue call in the shooting switch
 * task (0x40d33d30: bl 0x40d51228). When enabled, a quick double-press of the
 * physical ISO button (group 1, mask 0x20000000) on the live shooting screen
 * toggles Photo Auto ISO (0x07000509) or Movie Auto ISO (0x07000f08) via
 * Nikon's DataService setter (0x40d549e4 -> 0x410ab1a8), gated by Nikon's live
 * Auto ISO availability table (0xa02825124) and ISO-button screen predicate
 * (0x40d4f7a0). Zero heap allocations; passes straight through when disabled. */
#include "services.h"
#include "firmware.h"
#include "port_iso_double.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

#ifndef Z502_ISO_DBL_SITE
#define Z502_ISO_DBL_SITE         UINT64_C(0x40d33d30)
#endif
#ifndef Z502_ISO_DBL_BEFORE
#define Z502_ISO_DBL_BEFORE       UINT32_C(0x9400753e)
#endif
#ifndef Z502_ISO_DBL_STOCK_DEQ
#define Z502_ISO_DBL_STOCK_DEQ    UINT64_C(0x40d51228)
#endif
#ifndef Z502_ISO_DBL_STOCK_GET
#define Z502_ISO_DBL_STOCK_GET    UINT64_C(0x40d54a3c)
#endif
#ifndef Z502_ISO_DBL_STOCK_WRITE
#define Z502_ISO_DBL_STOCK_WRITE  UINT64_C(0x40d549e4)
#endif
#ifndef Z502_ISO_DBL_STOCK_ALLOW
#define Z502_ISO_DBL_STOCK_ALLOW  UINT64_C(0x40d4f7a0)
#endif
#ifndef Z502_ISO_DBL_OPTIONS_TBL
#define Z502_ISO_DBL_OPTIONS_TBL  UINT64_C(0x0a02825124)
#endif
#ifndef Z502_ISO_DBL_SCREEN
#define Z502_ISO_DBL_SCREEN       UINT64_C(0x0a03400044)
#endif

enum {
    MSG_BYTES       = 0x188u,
    OFF_G0_CHANGED  = 0x10u,
    OFF_G1_DOWN     = 0x1cu,
    OFF_G1_CHANGED  = 0x24u,
    OFF_G2_CHANGED  = 0x38u,
    OFF_DIAL_0      = 0x58u,
    OFF_DIAL_1      = 0x5cu,
    OFF_DIAL_2      = 0x60u,
    OFF_DIAL_3      = 0x64u,
    ISO_GROUP       = 1u,
    ISO_MASK        = 0x20000000u,
    DEQUEUE_OK      = 1u,
    TAP_MS          = 300u,
    PAIR_MS         = 450u,
    DSID_MOVIE_MODE = 0x208cu,
    DSID_EXP_MODE   = 0x2023u,
    DSID_PHOTO_AUTO = 0x07000509u,
    DSID_MOVIE_AUTO = 0x07000f08u,
    EXP_MODE_P      = 0x1du,
    EXP_MODE_M      = 0x20u
};

typedef struct {
    uint32_t value;
    uint32_t pad0;
    uint32_t pad1;
    uint8_t  enabled;
    uint8_t  pad2[3];
} AutoIsoOption;
_Static_assert(sizeof(AutoIsoOption) == 16u, "AutoIsoOption entry layout");

static _Atomic uint32_t s_enabled;
static _Atomic uint32_t s_toggles;
static _Atomic uint32_t s_blocked;
static _Atomic uint32_t s_last_value;

/* Gesture state belongs exclusively to the single shooting switch task. */
static uint32_t s_phase;
static uint32_t s_last_down;
static uint64_t s_press_ms;

#if defined(__aarch64__) && defined(FX_FREESTANDING)
static uint32_t call_dequeue(void *msg) {
    return ((uint32_t (*)(void *))(uintptr_t)Z502_ISO_DBL_STOCK_DEQ)(msg);
}
static uint32_t call_get(uint32_t prop) {
    return ((uint32_t (*)(uint32_t))(uintptr_t)Z502_ISO_DBL_STOCK_GET)(prop);
}
static void call_write(uint32_t prop, uint32_t val) {
    ((void (*)(uint32_t, uint32_t))(uintptr_t)Z502_ISO_DBL_STOCK_WRITE)(prop, val);
}
static uint32_t call_iso_allowed(uint32_t grp, uint32_t mask) {
    return ((uint32_t (*)(uint32_t, uint32_t))(uintptr_t)Z502_ISO_DBL_STOCK_ALLOW)(grp, mask);
}
#else
uint32_t fx_test_iso_dequeue(void *msg);
uint32_t fx_test_iso_get(uint32_t prop);
void fx_test_iso_write(uint32_t prop, uint32_t val);
uint32_t fx_test_iso_allowed(uint32_t grp, uint32_t mask);
static uint32_t call_dequeue(void *msg) { return fx_test_iso_dequeue(msg); }
static uint32_t call_get(uint32_t prop) { return fx_test_iso_get(prop); }
static void call_write(uint32_t prop, uint32_t val) { fx_test_iso_write(prop, val); }
static uint32_t call_iso_allowed(uint32_t grp, uint32_t mask) { return fx_test_iso_allowed(grp, mask); }
#endif

static uint64_t now_ms(void) {
    const uint64_t rate = fw_rate() / 1000u;
    return rate ? (fw_ticks() / rate) : 0u;
}

static uint32_t read_u32_le(const uint8_t *p, uint32_t off) {
    uint32_t v = 0u;
    memcpy(&v, p + off, sizeof(v));
    return v;
}

static int options_both_enabled(void) {
    const volatile uint8_t *raw = fw_view(Z502_ISO_DBL_OPTIONS_TBL, 2u * sizeof(AutoIsoOption));
    if (!raw) return 0;
    AutoIsoOption opts[2];
    for (uint32_t i = 0u; i < sizeof(opts); ++i) ((uint8_t *)opts)[i] = raw[i];
    if (!opts[0].enabled || !opts[1].enabled) return 0;
    if (opts[0].value > 1u || opts[1].value > 1u) return 0;
    return opts[0].value != opts[1].value;
}

static int on_shooting_screen(void) {
    const volatile uint8_t *scr = fw_view(Z502_ISO_DBL_SCREEN, 1u);
    if (!scr || *scr != 1u) return 0;
    return call_iso_allowed(ISO_GROUP, ISO_MASK) != 0u;
}

static void toggle_auto_iso(void) {
    if (!on_shooting_screen()) return;
    const uint32_t movie = (call_get(DSID_MOVIE_MODE) == 1u) ? 1u : 0u;
    if (!movie) {
        const uint32_t exp_mode = call_get(DSID_EXP_MODE);
        if (exp_mode < EXP_MODE_P || exp_mode > EXP_MODE_M) {
            atomic_fetch_add_explicit(&s_blocked, 1u, memory_order_relaxed);
            return;
        }
    }
    if (!options_both_enabled()) {
        atomic_fetch_add_explicit(&s_blocked, 1u, memory_order_relaxed);
        return;
    }
    const uint32_t prop = movie ? DSID_MOVIE_AUTO : DSID_PHOTO_AUTO;
    const uint32_t cur = call_get(prop);
    const uint32_t next = (cur == 1u) ? 0u : 1u;
    call_write(prop, next);
    atomic_store_explicit(&s_last_value, next, memory_order_relaxed);
    atomic_fetch_add_explicit(&s_toggles, 1u, memory_order_relaxed);
}

static void reset_gesture(void) {
    s_phase = 0u;
    s_last_down = 0u;
    s_press_ms = 0u;
}

/* Replaces 0x40d33d30: bl 0x40d51228 (lock-free switch message dequeue). */
uint32_t fx_z502_iso_double_dequeue(void *msg);
uint32_t fx_z502_iso_double_dequeue(void *msg) {
    const uint32_t ret = call_dequeue(msg);
    if (ret != DEQUEUE_OK || !msg) return ret;
    if (!atomic_load_explicit(&s_enabled, memory_order_acquire) || !fx_z63_port_master_on()) {
        if (s_phase || s_last_down) reset_gesture();
        return ret;
    }

    const uint8_t *m = (const uint8_t *)msg;
    const uint32_t g0_chg = read_u32_le(m, OFF_G0_CHANGED);
    const uint32_t g1_dn  = read_u32_le(m, OFF_G1_DOWN);
    const uint32_t g1_chg = read_u32_le(m, OFF_G1_CHANGED);
    const uint32_t g2_chg = read_u32_le(m, OFF_G2_CHANGED);
    const uint32_t dials  = read_u32_le(m, OFF_DIAL_0) | read_u32_le(m, OFF_DIAL_1) |
                            read_u32_le(m, OFF_DIAL_2) | read_u32_le(m, OFF_DIAL_3);

    const uint32_t iso_down = (g1_dn & ISO_MASK) ? 1u : 0u;
    const uint32_t prev_down = s_last_down;
    s_last_down = iso_down;

    /* Any dial turn or non-ISO button change cancels a pending double-press. */
    if (dials || g0_chg || g2_chg || (g1_chg & ~(uint32_t)ISO_MASK)) {
        s_phase = 0u;
        return ret;
    }

    const uint64_t t = now_ms();
    if (iso_down) {
        if (!prev_down || (g1_chg & ISO_MASK)) {
            if (s_phase == 1u && t >= s_press_ms && (t - s_press_ms) <= PAIR_MS) {
                s_phase = 0u;
                toggle_auto_iso();
            } else {
                s_phase = 1u;
                s_press_ms = t;
            }
        }
    } else if (prev_down) {
        if (s_phase == 1u && (t < s_press_ms || (t - s_press_ms) > TAP_MS)) {
            s_phase = 0u;
        }
    }
    return ret;
}

static uint32_t route_reason(void) {
    return fw_route(Z502_ISO_DBL_SITE, Z502_ISO_DBL_BEFORE);
}

static void fill_status(FxServiceReply *a) {
    PortIsoDoubleStatus st;
    memset(&st, 0, sizeof(st));
    st.abi = PORT_ISO_DOUBLE_VERSION;
    st.bytes = sizeof(st);
    st.reason = route_reason();
    st.enabled = atomic_load_explicit(&s_enabled, memory_order_acquire);
    st.toggles = atomic_load_explicit(&s_toggles, memory_order_relaxed);
    st.blocked = atomic_load_explicit(&s_blocked, memory_order_relaxed);
    st.last_value = atomic_load_explicit(&s_last_value, memory_order_relaxed);
    memcpy(a->data, &st, sizeof(st));
    a->bytes = sizeof(st);
}

static FxResult iso_double_call(FxPlatformOwner *owner, uint32_t op,
                                const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (!q || !a) return FX_ARGUMENT;
    if (op == PORT_ISO_DOUBLE_STATUS) {
        if (q->bytes) return FX_ARGUMENT;
        fill_status(a);
        return FX_OK;
    }
    if (op == PORT_ISO_DOUBLE_RESTORE) {
        if (q->bytes) return FX_ARGUMENT;
        atomic_store_explicit(&s_enabled, 0u, memory_order_release);
        fill_status(a);
        return FX_OK;
    }
    if (op == PORT_ISO_DOUBLE_SET) {
        PortIsoDoubleSet req;
        if (q->bytes != sizeof(req)) return FX_ARGUMENT;
        memcpy(&req, q->data, sizeof(req));
        if (req.reserved || req.enabled > 1u) return FX_ARGUMENT;
        if (req.enabled && route_reason() != PORT_ISO_DOUBLE_READY) {
            fill_status(a);
            return FX_CAPABILITY;
        }
        atomic_store_explicit(&s_enabled, req.enabled, memory_order_release);
        fill_status(a);
        return FX_OK;
    }
    return FX_CAPABILITY;
}

static void iso_double_stop(void) {
    atomic_store_explicit(&s_enabled, 0u, memory_order_release);
}

const FxZ63ModuleService fx_z502_iso_double_service = {
    .call = iso_double_call,
    .stop = iso_double_stop,
};
