/* camera.photo.raw_precapture v1 on Nikon Z50II C1.03; core logic in core/raw_precapture.c. */
#include "services.h"
#include "firmware.h"
#include "ms_addrs.h"
#include "raw_precapture.h"
#if defined(__aarch64__) && defined(FX_FREESTANDING)
#include "card_boot_native.h"
#endif

uint64_t fx_raw_precapture_clock_ms(void)
{
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    return fx_card_boot_clock_ms(0);
#else
    extern uint64_t fx_raw_precapture_host_clock_ms(void);
    return fx_raw_precapture_host_clock_ms();
#endif
}

const FxRawPrecaptureLimits fx_raw_precapture_limits = {
    .ledger = Z502_PC_LEDGER,
    .modes = {Z502_PC_MODE_C15, Z502_PC_MODE_C30},
    .kind_ok = Z502_PC_M_KIND_OK,
    .qual_raw = Z502_PC_M_QUAL_RAW,
    .qual_idle = Z502_PC_M_QUAL_IDLE,
    .q_offset = Z502_PC_M_Q_OFF,
    .records_max = Z502_PC_RECORDS_MAX,
    .raw_member_id = Z502_PC_RAW_MEMBER_ID,
};
_Static_assert(Z502_PC_LEDGER >= 40u && Z502_PC_LEDGER <= 256u, "raw_precapture ledger size");

/* ---- the firmware's memory, but only where it is mapped, writable and ours to read ---- */
static int in_range(uint64_t at, uint64_t bytes, uint64_t lo, uint64_t hi)
{
    return bytes != 0u && at >= lo && at < hi && bytes <= hi - at;
}

static int in_mem(uint64_t at, uint64_t bytes)
{
    return in_range(at, bytes, Z502_PC_RAM_LO, Z502_PC_RAM_HI) ||
           in_range(at, bytes, Z502_PC_EXT_LO, Z502_PC_EXT_HI) ||
           in_range(at, bytes, Z502_PC_EXT_LO + Z502_PC_EXT_ALIAS,
                    Z502_PC_EXT_HI + Z502_PC_EXT_ALIAS);
}

static inline void pc_barrier(void)
{
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    __asm__ volatile("dmb ish" ::: "memory");
#endif
}

static const volatile uint8_t *readable(uint64_t at, uint64_t bytes)
{
    if (!in_mem(at, bytes) || (at & 3u)) return 0;
    return fw_view(at, bytes);
}

static uint8_t *writable(uint64_t at, uint64_t bytes)
{
    if (!in_mem(at, bytes) || (at & 3u) || !fw_writable(at, bytes)) return 0;
    return (uint8_t *)(uintptr_t)fw_view(at, bytes);
}

static int rd32(uint64_t at, uint32_t *v)
{
    const volatile uint8_t *p = readable(at, 4u);
    if (!p) return 0;
    *v = *(const volatile uint32_t *)(const volatile void *)p;
    return 1;
}

static int rd64(uint64_t at, uint64_t *v)
{
    const volatile uint8_t *p = readable(at, 8u);
    if (!p) return 0;
    *v = *(const volatile uint64_t *)(const volatile void *)p;
    return 1;
}

static int wr64(uint64_t at, uint64_t v)
{
    uint8_t *p = writable(at, 8u);
    if (!p) return 0;
    *(volatile uint64_t *)(void *)p = v;
    return 1;
}

/* ---- the camera's own functions at the places the routes replaced ---- */
#if defined(__aarch64__) && defined(FX_FREESTANDING)
static uint64_t stock_mark(uint64_t req, uint64_t x1, uint64_t x2)
{
    return ((uint64_t (*)(uint64_t, uint64_t, uint64_t))(uintptr_t)Z502_PC_STOCK_MARK)(req, x1, x2);
}
static uint64_t stock_keep(uint64_t e, uint64_t x1, uint64_t x2)
{
    return ((uint64_t (*)(uint64_t, uint64_t, uint64_t))(uintptr_t)Z502_PC_STOCK_KEEP)(e, x1, x2);
}
static uint64_t stock_timer(uint64_t t0)
{
    return ((uint64_t (*)(uint64_t))(uintptr_t)Z502_PC_STOCK_TIMER)(t0);
}
static uint32_t stock_fill(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4)
{
    return ((uint32_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t))(uintptr_t)Z502_PC_STOCK_FILL)(
        x0, x1, x2, x3, x4);
}
static uint32_t stock_pre_count(uint32_t opt)
{
    return ((uint32_t (*)(uint32_t))(uintptr_t)Z502_PC_STOCK_PRE_COUNT)(opt);
}
#else
extern uint64_t fx_test_stock_mark(uint64_t req, uint64_t x1, uint64_t x2);
extern uint64_t fx_test_stock_keep(uint64_t e, uint64_t x1, uint64_t x2);
extern uint64_t fx_test_stock_timer(uint64_t t0);
extern uint32_t fx_test_stock_fill(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4);
extern uint32_t fx_test_stock_pre_count(uint32_t opt);
static uint64_t stock_mark(uint64_t req, uint64_t x1, uint64_t x2) { return fx_test_stock_mark(req, x1, x2); }
static uint64_t stock_keep(uint64_t e, uint64_t x1, uint64_t x2) { return fx_test_stock_keep(e, x1, x2); }
static uint64_t stock_timer(uint64_t t0) { return fx_test_stock_timer(t0); }
static uint32_t stock_fill(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4)
{
    return fx_test_stock_fill(x0, x1, x2, x3, x4);
}
static uint32_t stock_pre_count(uint32_t opt) { return fx_test_stock_pre_count(opt); }
#endif

/* ---- where the Port's branches sit, and what the camera's own mode is ---- */
uint32_t fx_raw_precapture_mode(void) { return FW_AT(uint32_t, Z502_PC_MODE_ADDR); }

uint32_t fx_raw_precapture_place(void)
{
    static const uint64_t sites[] = {
        Z502_PC_MARK_SITE_0, Z502_PC_MARK_SITE_1, Z502_PC_MARK_SITE_2, Z502_PC_MARK_SITE_3,
        Z502_PC_MARK_SITE_4, Z502_PC_MARK_SITE_5, Z502_PC_MARK_SITE_6,
        Z502_PC_KEEP_SITE, Z502_PC_RESTORE_SITE, Z502_PC_FILL_SITE_0, Z502_PC_FILL_SITE_1,
        Z502_PC_PRE_COUNT_SITE_0, Z502_PC_PRE_COUNT_SITE_1,
    };
    static const uint32_t stock[] = {
        Z502_PC_MARK_STOCK_0, Z502_PC_MARK_STOCK_1, Z502_PC_MARK_STOCK_2, Z502_PC_MARK_STOCK_3,
        Z502_PC_MARK_STOCK_4, Z502_PC_MARK_STOCK_5, Z502_PC_MARK_STOCK_6,
        Z502_PC_KEEP_STOCK, Z502_PC_RESTORE_STOCK, Z502_PC_FILL_STOCK_0, Z502_PC_FILL_STOCK_1,
        Z502_PC_PRE_COUNT_STOCK_0, Z502_PC_PRE_COUNT_STOCK_1,
    };
    _Static_assert(sizeof(sites) / sizeof(sites[0]) == RAW_PRECAPTURE_SITES + 6u, "raw_precapture routes");
    uint32_t taken = 0u;
    for (uint32_t i = 0u; i < RAW_PRECAPTURE_SITES + 6u; ++i) {
        const uint32_t at = fw_route(sites[i], stock[i]);
        if (at == RAW_PRECAPTURE_FAILED) return RAW_PRECAPTURE_FAILED;
        if (at != RAW_PRECAPTURE_READY) taken = 1u;
    }
    return taken ? RAW_PRECAPTURE_TAKEN : RAW_PRECAPTURE_READY;
}

/* ---- what the roles read from the camera ---- */
static int read_frame(uint64_t r, FxRawPrecaptureFrame *f)
{
    f->readable = 0u;
    if (!r || !readable(r, Z502_PC_R_VIEW)) return 0;
    if (!rd64(r + Z502_PC_R_M_OFF, &f->m) || !rd64(r + Z502_PC_R_E_OFF, &f->slot) ||
        !rd32(r + Z502_PC_R_CNT_OFF, &f->records)) return 0;
    if (f->records > Z502_PC_RECORDS_MAX) return 0;
    uint32_t raw = 0u;
    for (uint32_t i = 0u; i < f->records; ++i) {
        const uint64_t grp = r + Z502_PC_R_REC_OFF + (uint64_t)i * Z502_PC_REC_STRIDE;
        uint32_t rec, cnt = 0u;
        if (!rd32(grp, &rec)) return 0;
        if ((rec & 0xfu) == Z502_PC_RAW_MEMBER_ID) raw = 1u;
        if (rd32(grp - 4u, &cnt) && cnt == 2u) {
            uint32_t rec1;
            if (!rd32(grp + 4u, &rec1)) return 0;
            if ((rec1 & 0xfu) == Z502_PC_RAW_MEMBER_ID) raw = 1u;
        }
    }
    f->raw_member = raw;
    if (!f->m || !readable(f->m, Z502_PC_M_VIEW) || !rd32(f->m, &f->kind) ||
        !rd32(f->m + Z502_PC_M_QUAL_OFF, &f->qual)) return 0;
    f->readable = 1u;
    return 1;
}

/* ---- the four roles, as the gates in z50ii_ms_gates.S call them ---- */
uint64_t fx_z502_precapture_mark(uint64_t req, uint64_t x1, uint64_t x2, uint32_t site)
{
    const uint32_t mode = fx_raw_precapture_mode();
    if (fx_raw_precapture_wanted(mode)) {
        FxRawPrecaptureMark in = {.site = site, .mode = mode};
        uint8_t *qual = 0;
        if (readable(req, Z502_PC_REQ_VIEW) && rd64(req + Z502_PC_REQ_M_OFF, &in.m) &&
            rd64(req + Z502_PC_REQ_Q_OFF, &in.q) && readable(in.m, Z502_PC_M_VIEW) &&
            rd32(in.m, &in.kind) && rd32(in.m + Z502_PC_M_QUAL_OFF, &in.qual)) {
            qual = writable(in.m + Z502_PC_M_QUAL_OFF, 4u);
            in.readable = qual != 0;
        }
        if (fx_raw_precapture_mark(&in)) {
            *(volatile uint32_t *)(void *)qual = Z502_PC_M_QUAL_RAW;
            const uint64_t ret = stock_mark(req, x1, x2);
            *(volatile uint32_t *)(void *)qual = Z502_PC_M_QUAL_IDLE;
            return ret;
        }
    }
    return stock_mark(req, x1, x2);
}

uint64_t fx_z502_precapture_keep(uint64_t e, uint64_t r, uint64_t orig_sp)
{
    const uint32_t mode = fx_raw_precapture_mode();
    if (fx_raw_precapture_busy() || fx_raw_precapture_wanted(mode)) {
        FxRawPrecaptureFrame f = {.r = r, .frame = e, .mode = mode};
        uint8_t *stash = writable(orig_sp, 8u);
        if (stash && read_frame(r, &f)) {
            if (fx_raw_precapture_keep(&f)) {
                *(volatile uint64_t *)(void *)stash = e;
                return 0u;
            }
        } else if (fx_raw_precapture_wanted(mode)) {
            fx_raw_precapture_reject();
        }
    }
    return stock_keep(e, r, orig_sp);
}

uint64_t fx_z502_precapture_restore(uint64_t orig_sp, uint64_t r)
{
    const uint32_t mode = fx_raw_precapture_mode();
    if (fx_raw_precapture_busy() || fx_raw_precapture_wanted(mode)) {
        FxRawPrecaptureFrame f = {.r = r, .mode = mode};
        int seen = read_frame(r, &f);
        if (seen && f.slot == 0u) seen = writable(r + Z502_PC_R_E_OFF, 8u) != 0;
        if (seen) {
            const uint64_t e = fx_raw_precapture_restore(&f);
            if (e && !wr64(r + Z502_PC_R_E_OFF, e)) fx_raw_precapture_reject();
        } else if (fx_raw_precapture_wanted(mode)) {
            fx_raw_precapture_reject();
        }
    }
    return stock_timer(orig_sp);
}

/* ---- fill: one HE TicoRAW descriptor, three JPEG previews and the ACR tags, all or nothing ---- */
typedef struct { uint32_t cap, len; uint64_t word, ptr; uint8_t *dst; } Preview;

static int read_preview(uint64_t s, uint32_t src, uint32_t dst, Preview *pv)
{
    const uint64_t ys = s + src, yd = s + dst;
    uint64_t word, ptr, w0, w1, w2;
    uint32_t cap, len, w3, w4;
    uint8_t *to = writable(yd - 8u, 0x1cu);
    if (!to || !rd32(ys - 8u, &cap) || !rd64(ys, &word) || !rd64(ys + 8u, &ptr) ||
        !rd32(ys + 0x10u, &len)) return 0;
    if (!rd64(yd - 8u, &w0) || !rd64(yd, &w1) || !rd64(yd + 8u, &w2) ||
        !rd32(yd + 0x10u, &w3) || !rd32(yd + 0x14u, &w4)) return 0;
    if (w0 | w1 | w2 | w3 | w4) return 0;
    if ((uint32_t)word != Z502_PC_JPEG_TYPE || !len || len > cap) return 0;
    if (!in_mem(ptr, len)) return 0;
    pv->cap = cap;
    pv->len = len;
    pv->word = word;
    pv->ptr = ptr;
    pv->dst = to;
    return 1;
}

static void write_preview(const Preview *pv)
{
    *(volatile uint64_t *)(void *)(pv->dst + 8u) = pv->word;
    *(volatile uint32_t *)(void *)(pv->dst + 0u) = pv->cap;
    *(volatile uint32_t *)(void *)(pv->dst + 24u) = pv->len;
    pc_barrier();
    *(volatile uint64_t *)(void *)(pv->dst + 16u) = pv->ptr;
}

static int fill_still(uint64_t r, uint64_t m, uint64_t e)
{
    static const uint32_t k_src[3] = {Z502_PC_S_SRC_0, Z502_PC_S_SRC_1, Z502_PC_S_SRC_2};
    static const uint32_t k_dst[3] = {Z502_PC_S_DST_0, Z502_PC_S_DST_1, Z502_PC_S_DST_2};
    Preview pv[3];
    uint64_t desc, pay, s, crop, cbr, w, h;
    uint32_t sel, wh, tag;
    uint8_t *tag_at = writable(m + Z502_PC_M_TAG_OFF, 4u);
    uint8_t *crop_at = writable(m + Z502_PC_M_CROP_OFF, 8u);
    if (!tag_at || !crop_at || !readable(m, Z502_PC_M_VIEW) || !readable(e, Z502_PC_E_VIEW)) return 0;
    if (!rd32(m + Z502_PC_M_SEL_OFF, &sel) || sel == Z502_PC_M_SEL_REFUSE) return 0;
    if (!rd32(m + Z502_PC_M_TAG_OFF, &tag) || !rd64(m + Z502_PC_M_CROP_OFF, &crop)) return 0;
    if (!rd64(r + Z502_PC_R_S_OFF, &s) || !readable(s, Z502_PC_S_VIEW)) return 0;
    uint8_t *to = writable(s + Z502_PC_S_DESC_OFF, Z502_PC_S_DESC_BYTES);
    if (!to) return 0;
    for (uint32_t i = 0u; i < Z502_PC_S_DESC_BYTES / 4u; ++i) {
        uint32_t word;
        if (!rd32(s + Z502_PC_S_DESC_OFF + 4u * i, &word) || word) return 0;
    }
    if (!rd64(e + Z502_PC_E_DESC_OFF, &desc) || !rd32(e + Z502_PC_E_WH_OFF, &wh) ||
        !rd64(e + Z502_PC_E_PAY_OFF, &pay)) return 0;
    w = wh & 0xffffu;
    h = wh >> 16;
    if (!w || !h || w > Z502_PC_DIM_MAX || h > Z502_PC_DIM_MAX || !in_mem(pay, 1u)) return 0;
    cbr = ((uint64_t)Z502_PC_CBR_NUM * w * h / Z502_PC_CBR_DEN) & Z502_PC_CBR_ALIGN;
    if (cbr > 0xffffffffu) return 0;
    for (uint32_t i = 0u; i < 3u; ++i)
        if (!read_preview(s, k_src[i], k_dst[i], &pv[i])) return 0;
    *(volatile uint64_t *)(void *)(to + 0u) = desc;
    *(volatile uint64_t *)(void *)(to + 8u) = (uint64_t)wh;
    *(volatile uint32_t *)(void *)(to + 24u) = (uint32_t)cbr;
    pc_barrier();
    *(volatile uint64_t *)(void *)(to + 16u) = pay;
    pc_barrier();
    for (uint32_t i = 0u; i < 3u; ++i) write_preview(&pv[i]);
    if (!tag) *(volatile uint32_t *)(void *)tag_at = Z502_PC_M_TAG_VAL;
    if (!crop) *(volatile uint64_t *)(void *)crop_at = Z502_PC_M_CROP_VAL;
    pc_barrier();
    return 1;
}

uint32_t fx_z502_precapture_fill(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4, uint64_t r)
{
    const uint32_t ret = stock_fill(x0, x1, x2, x3, x4);
    const uint32_t mode = fx_raw_precapture_mode();
    if (ret != Z502_PC_RAW_WRITER_MODE) return ret;
    if (!fx_raw_precapture_busy() && !fx_raw_precapture_wanted(mode)) return ret;
    FxRawPrecaptureFrame f = {.r = r, .mode = mode};
    if (!read_frame(r, &f)) {
        if (fx_raw_precapture_wanted(mode)) fx_raw_precapture_reject();
        return ret;
    }
    f.frame = f.slot;
    if (!fx_raw_precapture_fill(&f)) return ret;
    if (fill_still(r, f.m, f.frame)) fx_raw_precapture_filled(f.m);
    else fx_raw_precapture_reject();
    return ret;
}

uint32_t fx_z502_precapture_pre_count(uint32_t opt)
{
    const uint32_t bmode = fx_raw_precapture_burst_mode();
    if (bmode == RAW_PRECAPTURE_BURST_STOCK || bmode >= RAW_PRECAPTURE_BURST_COUNT)
        return stock_pre_count(opt);
    const uint32_t mode = fx_raw_precapture_mode();
    if (mode != Z502_PC_MODE_C15 && mode != Z502_PC_MODE_C30)
        return stock_pre_count(opt);
    if (opt == 0u || opt > 3u) return 0u;
    if (mode == Z502_PC_MODE_C15) {
        if (opt == 1u) return 8u;
        if (opt == 2u) return 15u;
        return bmode == RAW_PRECAPTURE_BURST_MAX ? 45u : 30u;
    }
    if (opt == 1u) return 15u;
    if (opt == 2u) return 30u;
    return bmode == RAW_PRECAPTURE_BURST_MAX ? 60u : 45u;
}

void fx_z502_raw_precapture_tick(void) { fx_raw_precapture_tick(); }

const FxZ63ModuleService fx_z502_raw_precapture_service = {
    .call = fx_raw_precapture_call,
    .stop = fx_raw_precapture_stop,
};
