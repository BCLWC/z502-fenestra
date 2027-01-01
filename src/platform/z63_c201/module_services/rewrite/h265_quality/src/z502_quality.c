/* Nikon Z50II C 1.03 Slot 14 ("camera.video.quality" v2):
 * Bidirectional H.265 bitrate control (50%..200%, hardware-capped at HEVC
 * Level 6.1: 480 Mbps table value -> 400 Mbps encoder target).
 *
 * Hooks the single row selector tail-call at 0x402fb08c (b stock_memcpy).
 * Never mutates the shared ROM table at 0x428c0358; only patches the caller's
 * 36-byte stack copy:
 *   - Encoder setup (0x402fc4dc): applies scaled rate (down or up, clamped).
 *   - Buffer sizer  (0x402fbd30): keeps stock when lowering (never shrinks
 *     bitstream buffer); applies raised rate when raising (auto-scales 3.0s
 *     bitstream buffer so higher bitrates never overflow).
 *   - Remaining time (0x402feae0): applies scaled rate so LCD time updates.
 *   - All other callers & H.264 / 8K rows: untouched. */
#include "services.h"
#include "firmware.h"
#include "fenestra_memory.h"
#include "port_video_rates.h"
#include "z502_quality.h"
#include "../../common/rw_publish.h"
#include <stddef.h>
#include <stdatomic.h>

extern int fx_z63_port_master_on(void);

_Static_assert(sizeof(RwhqStatus) <= FX_SERVICE_BYTES, "H.265 v2 reply");
_Static_assert(FX_Z502_H265_FORMATS == 0x3cu, "4K and FHD only");

typedef struct {
    uint32_t codec;       /* 0 = H.264, 1 = H.265 */
    uint32_t width_bits;  /* width << 16 | bit_depth */
    uint32_t height;
    uint32_t fps_num;
    uint32_t fps_den;
    uint32_t u14, u18;
    uint32_t bps;         /* +0x1c: nominal table bps (encoder = bps * 5/6) */
    uint32_t u20;
} Z502RateRow;
_Static_assert(sizeof(Z502RateRow) == 36u, "rate row size");
_Static_assert(offsetof(Z502RateRow, bps) == 0x1cu, "rate bps offset");

/* Atomic 64-bit control word:
 *   bits  0..8   percent (0 = stock, or 50..200)
 *   bits  9..14  formats (subset of FX_Z502_H265_FORMATS)
 *   bit  15      LEAVING (active recording keeps setting; clears once idle)
 *   bits 16..31  session generation (nonzero while recording snapshot locked)
 *   bits 32..63  revision counter (nonzero, increments on every state change) */
#define CTL_PCT_MASK    0x1FFu
#define CTL_FMT_SHIFT   9u
#define CTL_FMT_MASK    0x3Fu
#define CTL_SETTING     0x7FFFu
#define CTL_LEAVING     0x8000u
#define RELEASING       (UINT64_C(1) << 16)

static _Atomic uint64_t s_ctrl = UINT64_C(1) << 32;
static _Atomic uint64_t s_lease;
static _Atomic uint32_t s_last_fail;
static _Atomic uint32_t s_cfg_gen = 1u;

typedef struct {
    uint32_t revision, result, row, width, height, bits, fps_num, fps_den, stock_bps, target_bps;
} SeenRow;
#define SEEN_WORDS (sizeof(SeenRow) / sizeof(uint32_t))
RW_PUBLISHER(SeenCell, SEEN_WORDS);
static SeenCell s_seen;
static atomic_flag s_pub_lock = ATOMIC_FLAG_INIT;

static uint64_t make_ctrl(uint64_t prev, uint16_t sess, uint32_t low16) {
    uint32_t rev = (uint32_t)(prev >> 32) + 1u;
    return ((uint64_t)(rev ? rev : 1u) << 32) | ((uint64_t)sess << 16) | (low16 & 0xFFFFu);
}

static uint32_t ctrl_pct(uint64_t w) { return (uint32_t)w & CTL_PCT_MASK; }
static uint32_t ctrl_fmt(uint64_t w) { return ((uint32_t)w >> CTL_FMT_SHIFT) & CTL_FMT_MASK; }
static uint16_t ctrl_sess(uint64_t w) { return (uint16_t)(w >> 16); }
static uint32_t pack_setting(uint32_t pct, uint32_t fmt) {
    return (pct & CTL_PCT_MASK) | ((fmt & CTL_FMT_MASK) << CTL_FMT_SHIFT);
}

static int hw_recording(void) {
    const volatile void *mv = fw_view(Z502_H265_MOVIE_STATE, sizeof(uint32_t));
    const volatile void *enc = fw_view(Z502_H265_ENC_STATE, sizeof(uint32_t));
    if (!mv || !enc) return 1;
    return *(const volatile uint32_t *)mv != 0u || *(const volatile uint32_t *)enc != 0u;
}

static int hook_ready(void) {
    return fw_route(Z502_H265_COPY_SITE, Z502_H265_COPY_STOCK) == FW_ROUTE_READY;
}

static void *stock_memcpy(void *to, const void *from, uint64_t bytes) {
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    return ((void *(*)(void *, const void *, uint64_t))(uintptr_t)Z502_H265_STOCK_MEMCPY)(to, from, bytes);
#else
    return memcpy(to, from, (size_t)bytes);
#endif
}

static uint32_t row_format_bit(const Z502RateRow *r) {
    if (r->codec != 1u || !r->bps) return 0u;
    uint32_t w = r->width_bits >> 16, bits = r->width_bits & 0xFFFFu;
    if (bits != 8u && bits != 10u) return 0u;
    uint32_t ten = (bits == 10u);
    if (w == 3840u && r->height == 2160u) return RWHQ_FORMAT_BIT(RWHQ_SIZE_3840, ten);
    if (w == 1920u && r->height == 1080u) return RWHQ_FORMAT_BIT(RWHQ_SIZE_1920, ten);
    return 0u;
}

static uint32_t compute_bps(uint32_t stock_bps, uint32_t pct) {
    uint64_t scaled = ((uint64_t)stock_bps * (uint64_t)pct) / 100u;
    if (scaled > Z502_H265_MAX_TABLE_BPS) scaled = Z502_H265_MAX_TABLE_BPS;
    if (scaled < Z502_H265_MIN_TABLE_BPS) scaled = Z502_H265_MIN_TABLE_BPS;
    return (uint32_t)scaled;
}

static void publish_seen(const SeenRow *item) {
    if (atomic_flag_test_and_set(&s_pub_lock)) return;
    uint32_t words[SEEN_WORDS];
    memcpy(words, item, sizeof(words));
    rw_publish_words(&s_seen.serial, &s_seen.slot[0][0], SEEN_WORDS, words);
    atomic_flag_clear(&s_pub_lock);
}

void fx_z502_h265_tick(void) {
    uint64_t w = atomic_load(&s_ctrl);
    if ((!(w & CTL_LEAVING) && !ctrl_sess(w)) || hw_recording()) return;
    uint32_t next_low = (w & CTL_LEAVING) ? 0u : ((uint32_t)w & CTL_SETTING);
    (void)atomic_compare_exchange_strong(&s_ctrl, &w, make_ctrl(w, 0u, next_low));
}

static int table_index(const void *from, uint32_t *idx) {
    const volatile uint8_t *base = fw_view(Z502_H265_RATE_TABLE,
                                           (uint64_t)Z502_H265_RATE_ROWS * sizeof(Z502RateRow));
    if (!base) return 0;
    uintptr_t off = (uintptr_t)from - (uintptr_t)base;
    if (off >= (uintptr_t)Z502_H265_RATE_ROWS * sizeof(Z502RateRow) || (off % sizeof(Z502RateRow)))
        return 0;
    *idx = (uint32_t)(off / sizeof(Z502RateRow));
    return 1;
}

static uint64_t lock_encoder_session(void) {
    uint64_t w = atomic_load(&s_ctrl);
    for (;;) {
        uint16_t cur = ctrl_sess(w);
        if (cur) return w;
        uint32_t low = (w & CTL_LEAVING) ? 0u : ((uint32_t)w & CTL_SETTING);
        uint16_t next_s = (uint16_t)((uint32_t)(w >> 32) | 1u);
        if (atomic_compare_exchange_weak(&s_ctrl, &w, make_ctrl(w, next_s, low)))
            return atomic_load(&s_ctrl);
    }
}

void *fx_z502_h265_copy_row_for(void *to, const void *from, uint64_t bytes, uint64_t ret_pc) {
    void *res = stock_memcpy(to, from, bytes);
    if (!fx_z63_port_master_on() || bytes != sizeof(Z502RateRow)) return res;
    int is_enc = (ret_pc == Z502_H265_ENCODER_RET);
    int is_buf = (ret_pc == Z502_H265_BUFFER_RET);
    int is_bps = (ret_pc == Z502_H265_GETBPS_RET);
    if (!is_enc && !is_buf && !is_bps) return res;
    uint32_t idx = 0u;
    if (!table_index(from, &idx)) return res;
    uint64_t w = is_enc ? lock_encoder_session() : atomic_load(&s_ctrl);
    uint32_t pct = ctrl_pct(w), fmt = ctrl_fmt(w);
    if (!pct || pct == RWHQ_PERCENT_STOCK ||
        ((w & CTL_LEAVING) && !is_enc && !(is_buf && ctrl_sess(w)))) return res;
    Z502RateRow row;
    memcpy(&row, from, sizeof(row));
    uint32_t bit = row_format_bit(&row);
    uint32_t target = row.bps, rcode = RWHQ_ROW_UNKNOWN_FORMAT;
    if (bit && (bit & fmt)) {
        target = compute_bps(row.bps, pct);
        rcode = (target == row.bps) ? RWHQ_ROW_FULL_RATE : RWHQ_ROW_SCALED;
    } else if (bit) {
        rcode = RWHQ_ROW_NOT_SELECTED;
    }
    if (rcode == RWHQ_ROW_SCALED && (!is_buf || target > row.bps))
        memcpy((uint8_t *)to + offsetof(Z502RateRow, bps), &target, sizeof(target));
    if (is_enc) {
        SeenRow item = {
            atomic_load(&s_cfg_gen), rcode, idx, row.width_bits >> 16, row.height,
            row.width_bits & 0xFFFFu, row.fps_num, row.fps_den, row.bps, target
        };
        publish_seen(&item);
    }
    return res;
}

void *fx_z502_h265_copy_row(void *to, const void *from, uint64_t bytes) {
    return fx_z502_h265_copy_row_for(to, from, bytes, (uint64_t)(uintptr_t)__builtin_return_address(0));
}

static void retire(uint64_t token) {
    uint64_t w = atomic_load(&s_ctrl);
    for (;;) {
        if (atomic_load(&s_lease) != token) return;
        int busy = hw_recording();
        uint16_t sess = busy ? (ctrl_sess(w) ? ctrl_sess(w) : 1u) : 0u;
        uint32_t low = (busy && ctrl_pct(w)) ? (((uint32_t)w & CTL_SETTING) | CTL_LEAVING) : 0u;
        if (atomic_compare_exchange_weak(&s_ctrl, &w, make_ctrl(w, sess, low))) return;
    }
}

static void release_lease(uint64_t token) {
    if (!token || token == RELEASING || !atomic_compare_exchange_strong(&s_lease, &token, RELEASING)) return;
    retire(RELEASING);
    atomic_store(&s_last_fail, 0u);
    atomic_store(&s_lease, 0u);
}

static void stop_service(void) { release_lease(atomic_load(&s_lease)); }

static FxResult attach_lease(uint64_t token) {
    if (!token || token == RELEASING) return FX_ARGUMENT;
    fx_z502_h265_tick();
    uint64_t expected = 0u;
    if (!atomic_compare_exchange_strong(&s_lease, &expected, token))
        return expected == token ? FX_OK : FX_BUSY;
    if (atomic_load(&s_ctrl) & CTL_LEAVING) {
        release_lease(token);
        return FX_BUSY;
    }
    return FX_OK;
}

static uint32_t handle_set(uint64_t token, uint64_t w, const FxServiceRequest *q) {
    RwhqRequest req;
    if (!hook_ready()) return RWHQ_REASON_NO_HOOK;
    if (hw_recording() || ctrl_sess(w)) return RWHQ_REASON_RECORDING;
    if (q->bytes != sizeof(req)) return RWHQ_REASON_BAD_RECORD;
    memcpy(&req, q->data, sizeof(req));
    if (req.size != sizeof(req) || req.version != RWHQ_VERSION || req.reserved)
        return RWHQ_REASON_BAD_RECORD;
    if (req.percent < FX_Z502_H265_PERCENT_MIN || req.percent > FX_Z502_H265_PERCENT_MAX)
        return RWHQ_REASON_BAD_PERCENT;
    if (!req.formats || (req.formats & ~FX_Z502_H265_FORMATS))
        return RWHQ_REASON_BAD_FORMATS;
    if (req.expected_revision != (uint32_t)(w >> 32)) return RWHQ_REASON_OLD_REVISION;
    if (atomic_load(&s_lease) != token) return RWHQ_REASON_NO_LEASE;
    if (hw_recording()) return RWHQ_REASON_RECORDING;
    uint32_t low = (req.percent == RWHQ_PERCENT_STOCK) ? 0u : pack_setting(req.percent, req.formats);
    if (atomic_compare_exchange_strong(&s_ctrl, &w, make_ctrl(w, 0u, low))) {
        atomic_fetch_add(&s_cfg_gen, 1u);
        return RWHQ_REASON_NONE;
    }
    return (hw_recording() || ctrl_sess(w)) ? RWHQ_REASON_RECORDING : RWHQ_REASON_OLD_REVISION;
}

static void fill_status(FxServiceReply *a) {
    uint64_t w = atomic_load(&s_ctrl);
    int ready = hook_ready();
    int busy = hw_recording() || ctrl_sess(w) != 0u;
    uint32_t pct = ready ? ctrl_pct(w) : 0u;
    RwhqStatus st = {
        .size = sizeof(st), .version = RWHQ_VERSION, .revision = (uint32_t)(w >> 32),
        .available = (uint32_t)ready, .writable = (uint32_t)(ready && !busy),
        .percent = pct ? pct : RWHQ_PERCENT_STOCK, .formats = pct ? ctrl_fmt(w) : 0u,
        .restoring = (uint32_t)((w & CTL_LEAVING) != 0u),
        .blocked_by = !ready ? RWHQ_REASON_NO_HOOK : busy ? RWHQ_REASON_RECORDING : RWHQ_REASON_NONE,
        .last_failure = atomic_load(&s_last_fail), .unverified = 0u
    };
    uint32_t words[SEEN_WORDS];
    if (rw_snapshot_words(&s_seen.serial, &s_seen.slot[0][0], SEEN_WORDS, words)) {
        SeenRow item;
        memcpy(&item, words, sizeof(item));
        if (item.revision == atomic_load(&s_cfg_gen)) {
            st.row_result = item.result;
            st.applied = (item.result == RWHQ_ROW_SCALED);
            st.row = item.row; st.width = item.width; st.height = item.height;
            st.bits = item.bits; st.fps_num = item.fps_num; st.fps_den = item.fps_den;
            st.stock_bps = item.stock_bps; st.target_bps = item.target_bps;
        }
    }
    memcpy(a->data, &st, sizeof(st));
    a->bytes = sizeof(st);
}

static FxResult result_of(uint32_t why) {
    switch (why) {
    case RWHQ_REASON_NONE:         return FX_OK;
    case RWHQ_REASON_RECORDING:    return FX_BUSY;
    case RWHQ_REASON_NO_HOOK:      return FX_CAPABILITY;
    case RWHQ_REASON_NO_LEASE:
    case RWHQ_REASON_OLD_REVISION: return FX_STALE;
    default:                       return FX_ARGUMENT;
    }
}

static FxResult quality_shared(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                               const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) {
        release_lease(token);
        return FX_OK;
    }
    if (op == FX_RESOURCE_ATTACH) return attach_lease(token);
    fx_z502_h265_tick();
    uint64_t w = atomic_load(&s_ctrl);
    if (token == RELEASING || atomic_load(&s_lease) != token) return FX_STALE;
    uint32_t cmd = (uint32_t)q->arg[2], why = RWHQ_REASON_NONE;
    if (cmd == RWHQ_OP_SET) why = handle_set(token, w, q);
    else if (cmd > RWHQ_OP_CLEAR || q->bytes) why = RWHQ_REASON_BAD_RECORD;
    else if (cmd == RWHQ_OP_CLEAR) {
        retire(token);
        if (hw_recording()) why = RWHQ_REASON_RECORDING;
    }
    if (why || cmd != RWHQ_OP_STATUS) atomic_store(&s_last_fail, why);
    fill_status(a);
    return result_of(why);
}

const FxZ63ModuleService fx_z63_h265_rate_service = {.shared = quality_shared, .stop = stop_service};
