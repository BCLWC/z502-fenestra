/* Real Z50II dispatcher, raw_precapture adapter and core ledger, with mock RAM and fake stock functions. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "services.h"
#include "ms_addrs.h"
#include "raw_precapture.h"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}
static int master = 1;
static uint64_t g_clock_ms = 1000u;
int fx_z63_port_master_on(void) { return master; }
uint64_t fx_raw_precapture_host_clock_ms(void) { return g_clock_ms; }

/* Entry points the asm gates in z50ii_ms_gates.S call. */
uint64_t fx_z502_precapture_mark(uint64_t req, uint64_t x1, uint64_t x2, uint32_t site);
uint64_t fx_z502_precapture_keep(uint64_t e, uint64_t r, uint64_t orig_sp);
uint64_t fx_z502_precapture_restore(uint64_t orig_sp, uint64_t r);
uint32_t fx_z502_precapture_fill(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4, uint64_t r);
uint32_t fx_z502_precapture_pre_count(uint32_t opt);
void fx_z502_raw_precapture_tick(void);

enum { MAX_FRAMES = 264u, NEG = MAX_FRAMES - 1u };
#define ARENA_BASE UINT64_C(0xa0f000000)
#define FRAME(n) (ARENA_BASE + 0x10000u + (uint64_t)(n) * 0x2000u)
#define REQ(n) (FRAME(n) + 0x000u)
#define M(n) (FRAME(n) + 0x100u)
#define R(n) (FRAME(n) + 0x600u)
#define E(n) (FRAME(n) + 0xe00u)
#define S(n) (FRAME(n) + 0x1000u)
#define SP(n) (ARENA_BASE + 0x230000u + (uint64_t)(n) * 0x20u)
#define PAYLOAD (ARENA_BASE + 0x228000u)
#define PVBUF(i) (ARENA_BASE + 0x224000u + (uint64_t)(i) * 0x1000u)
#define OUTSIDE_VA UINT64_C(0x70000000)
#define EXT_VA UINT64_C(0x810000000)
#define ALIAS_VA UINT64_C(0xc10000000)
#define UNMAPPED_VA (ARENA_BASE + 0x300000u)
#define WH5600 ((3728u << 16) | 5600u)
#define ACR_BOX UINT64_C(0x0e8815d000080010)

static _Alignas(16) uint8_t arena[0x240000];
static _Alignas(16) uint8_t ext_buf[0x4000];
static _Alignas(16) uint8_t alias_buf[0x4000];
static uint32_t hsfc_mode;
static uint32_t route[13], route_stock[13];
static uint8_t outside[0x100];
static const uint64_t sites[13] = {
    Z502_PC_MARK_SITE_0, Z502_PC_MARK_SITE_1, Z502_PC_MARK_SITE_2, Z502_PC_MARK_SITE_3,
    Z502_PC_MARK_SITE_4, Z502_PC_MARK_SITE_5, Z502_PC_MARK_SITE_6,
    Z502_PC_KEEP_SITE, Z502_PC_RESTORE_SITE, Z502_PC_FILL_SITE_0, Z502_PC_FILL_SITE_1,
    Z502_PC_PRE_COUNT_SITE_0, Z502_PC_PRE_COUNT_SITE_1,
};
static const uint32_t route_stock_init[13] = {
    Z502_PC_MARK_STOCK_0, Z502_PC_MARK_STOCK_1, Z502_PC_MARK_STOCK_2, Z502_PC_MARK_STOCK_3,
    Z502_PC_MARK_STOCK_4, Z502_PC_MARK_STOCK_5, Z502_PC_MARK_STOCK_6,
    Z502_PC_KEEP_STOCK, Z502_PC_RESTORE_STOCK, Z502_PC_FILL_STOCK_0, Z502_PC_FILL_STOCK_1,
    Z502_PC_PRE_COUNT_STOCK_0, Z502_PC_PRE_COUNT_STOCK_1,
};

static uint8_t *at(uint64_t va)
{
    assert(va >= ARENA_BASE && va + 1u <= ARENA_BASE + sizeof(arena));
    return arena + (va - ARENA_BASE);
}
static uint32_t get32(uint64_t va) { uint32_t v; memcpy(&v, at(va), 4u); return v; }
static uint64_t get64(uint64_t va) { uint64_t v; memcpy(&v, at(va), 8u); return v; }
static void put32(uint64_t va, uint32_t v) { memcpy(at(va), &v, 4u); }
static void put64(uint64_t va, uint64_t v) { memcpy(at(va), &v, 8u); }

const volatile uint8_t *fx_test_view(uint64_t at_va, uint64_t bytes)
{
    if (!bytes || at_va + bytes < at_va) return 0;
    if (at_va >= ARENA_BASE && at_va + bytes <= ARENA_BASE + sizeof(arena)) return arena + (at_va - ARENA_BASE);
    if (at_va == Z502_PC_MODE_ADDR && bytes == 4u) return (const uint8_t *)&hsfc_mode;
    for (unsigned i = 0; i < 13u; ++i)
        if (at_va == sites[i] && bytes == 4u) return (const uint8_t *)&route[i];
    if (at_va >= OUTSIDE_VA && at_va + bytes <= OUTSIDE_VA + sizeof(outside)) return outside + (at_va - OUTSIDE_VA);
    if (at_va >= EXT_VA && at_va + bytes <= EXT_VA + sizeof(ext_buf)) return ext_buf + (at_va - EXT_VA);
    if (at_va >= ALIAS_VA && at_va + bytes <= ALIAS_VA + sizeof(alias_buf)) return alias_buf + (at_va - ALIAS_VA);
    return 0;
}

typedef struct {
    unsigned mark_calls, keep_calls, timer_calls, fill_calls, pre_count_calls;
    uint64_t mark_req, mark_x1, mark_x2;
    uint32_t mark_qual, mark_ret;
    uint64_t keep_e, keep_x1, keep_x2, keep_ret;
    uint64_t timer_sp, timer_ret;
    uint64_t fill_a[5];
    uint32_t fill_ret, pre_count_opt;
} Stock;
static Stock stock;

uint64_t fx_test_stock_mark(uint64_t req, uint64_t x1, uint64_t x2)
{
    ++stock.mark_calls;
    stock.mark_req = req;
    stock.mark_x1 = x1;
    stock.mark_x2 = x2;
    const volatile uint8_t *p = 0;
    uint64_t m = 0;
    if (req) {
        p = fx_test_view(req + Z502_PC_REQ_M_OFF, 8u);
        if (p) memcpy(&m, (const void *)p, 8u);
    }
    stock.mark_qual = 0xffffffffu;
    if (m) {
        p = fx_test_view(m + Z502_PC_M_QUAL_OFF, 4u);
        if (p) {
            uint32_t q;
            memcpy(&q, (const void *)p, 4u);
            stock.mark_qual = q;
        }
    }
    return stock.mark_ret;
}
uint64_t fx_test_stock_keep(uint64_t e, uint64_t x1, uint64_t x2)
{
    ++stock.keep_calls;
    stock.keep_e = e; stock.keep_x1 = x1; stock.keep_x2 = x2;
    return stock.keep_ret;
}
uint64_t fx_test_stock_timer(uint64_t t0)
{
    ++stock.timer_calls;
    stock.timer_sp = t0;
    return stock.timer_ret;
}
uint32_t fx_test_stock_fill(uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3, uint64_t x4)
{
    ++stock.fill_calls;
    stock.fill_a[0] = x0; stock.fill_a[1] = x1; stock.fill_a[2] = x2; stock.fill_a[3] = x3; stock.fill_a[4] = x4;
    return stock.fill_ret;
}
uint32_t fx_test_stock_pre_count(uint32_t opt)
{
    ++stock.pre_count_calls;
    stock.pre_count_opt = opt;
    if (opt == 0u || opt > 3u) return 0u;
    static const uint32_t c30[3] = {9u, 15u, 30u};
    static const uint32_t c120[3] = {36u, 60u, 120u};
    static const uint32_t c60[3] = {18u, 30u, 60u};
    static const uint32_t c15[3] = {5u, 8u, 15u};
    if (hsfc_mode == 3u) return c30[opt - 1u];
    if (hsfc_mode == 4u) return c120[opt - 1u];
    if (hsfc_mode == 5u) return c60[opt - 1u];
    if (hsfc_mode == 6u) return c15[opt - 1u];
    return 0u;
}

static void setup_frame(unsigned n, int marked)
{
    assert(n < MAX_FRAMES);
    memset(at(FRAME(n)), 0, 0x2000u);
    put64(REQ(n) + 0x18u, M(n));
    put64(REQ(n) + 0x20u, M(n) + Z502_PC_M_Q_OFF);
    put32(M(n), Z502_PC_M_KIND_OK);
    put32(M(n) + Z502_PC_M_QUAL_OFF, Z502_PC_M_QUAL_IDLE);
    put64(R(n) + Z502_PC_R_M_OFF, M(n));
    put64(R(n) + Z502_PC_R_E_OFF, E(n));
    put64(R(n) + Z502_PC_R_S_OFF, S(n));
    put32(R(n) + Z502_PC_R_CNT_OFF, 2u);
    put32(R(n) + Z502_PC_R_REC_OFF, 0x11u);
    put32(R(n) + Z502_PC_R_REC_OFF + Z502_PC_REC_STRIDE, marked ? 0x22u : 0x21u);
    put64(E(n) + Z502_PC_E_DESC_OFF, UINT64_C(0xdeadbeef00000001));
    put32(E(n) + Z502_PC_E_WH_OFF, WH5600);
    put64(E(n) + Z502_PC_E_PAY_OFF, PAYLOAD);
    const uint32_t src[3] = {Z502_PC_S_SRC_0, Z502_PC_S_SRC_1, Z502_PC_S_SRC_2};
    for (unsigned i = 0; i < 3u; ++i) {
        const uint64_t ys = S(n) + src[i];
        put32(ys - 8u, 0x100000u + i * 0x1000u);
        put32(ys, 1u);
        put32(ys + 4u, 0x77u + i);
        put64(ys + 8u, PVBUF(i));
        put32(ys + 0x10u, 0x24000u + i * 0x100u);
    }
    put64(SP(n), 0);
}

static uint64_t mark_frame(unsigned n, uint32_t site_idx)
{
    return fx_z502_precapture_mark(REQ(n), 0xA1u + site_idx, 0xB2u + site_idx, site_idx);
}
static uint64_t keep_frame(unsigned n) { return fx_z502_precapture_keep(E(n), R(n), SP(n)); }
static uint64_t restore_frame(unsigned n) { return fx_z502_precapture_restore(SP(n), R(n)); }
static uint32_t fill_frame(unsigned n)
{
    return fx_z502_precapture_fill(2u, R(n), S(n), 0x33u, 0x44u, R(n));
}
static void clear_slot(unsigned n) { put64(R(n) + Z502_PC_R_E_OFF, 0u); }
static void reset_stock(void) { memset(&stock, 0, sizeof(stock)); stock.fill_ret = 1u; }

static RawPrecaptureStatus status;
static uint64_t cookie;
static FxResult dispatch(uint32_t op, uint64_t token, uint32_t sub, const void *data, uint32_t n)
{
    FxNamedBinding b = {.bytes = FX_Z502_MS_RAW_PRECAPTURE};
    FxServiceRequest q = {.bytes = n};
    FxServiceReply a = {0};
    q.arg[2] = sub;
    if (n && data) memcpy(q.data, data, n);
    FxResult r = fx_z63_module_service_resource(0, op, &b, 0, token, &cookie, &q, &a);
    if (op == FX_RESOURCE_CALL && r == FX_OK) {
        assert(a.bytes == sizeof(status));
        memcpy(&status, a.data, sizeof(status));
    }
    return r;
}
static FxResult set_on(uint32_t enabled)
{
    RawPrecaptureSet s = {enabled, 0u};
    return dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET, &s, sizeof(s));
}
static FxResult set_burst(uint32_t burst_mode)
{
    RawPrecaptureBurst b = {burst_mode, 0u};
    return dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET_BURST, &b, sizeof(b));
}
static FxResult get_status(void) { return dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_STATUS, 0, 0); }

static struct {
    uint32_t enabled, mode, inflight, marks, keeps, restores, fills, rejects, mark_sites, burst_mode;
} w;
static void expect(uint32_t reason)
{
    assert(get_status() == FX_OK);
    assert(status.enabled == w.enabled && status.reason == reason && status.mode == w.mode);
    assert(status.inflight == w.inflight && status.marks == w.marks && status.keeps == w.keeps);
    assert(status.restores == w.restores && status.fills == w.fills && status.rejects == w.rejects);
    assert(status.mark_sites == w.mark_sites && status.burst_mode == w.burst_mode);
    for (unsigned i = 0; i < 5u; ++i) assert(status.reserved[i] == 0u);
}

static void check_preview(unsigned n, unsigned i)
{
    const uint32_t dst[3] = {Z502_PC_S_DST_0, Z502_PC_S_DST_1, Z502_PC_S_DST_2};
    const uint64_t yd = S(n) + dst[i];
    assert(get32(yd - 8u) == 0x100000u + i * 0x1000u);
    assert(get32(yd) == 1u && get32(yd + 4u) == 0x77u + i);
    assert(get64(yd + 8u) == PVBUF(i));
    assert(get32(yd + 0x10u) == 0x24000u + i * 0x100u);
}
static void check_previews_empty(unsigned n)
{
    const uint32_t dst[3] = {Z502_PC_S_DST_0, Z502_PC_S_DST_1, Z502_PC_S_DST_2};
    for (unsigned i = 0; i < 3u; ++i) {
        const uint64_t yd = S(n) + dst[i];
        assert(get64(yd - 8u) == 0u && get64(yd) == 0u && get64(yd + 8u) == 0u &&
               get64(yd + 0x10u) == 0u && get32(yd + 0x14u) == 0u);
    }
}
static void check_desc_empty(unsigned n)
{
    for (unsigned i = 0; i < 7u; ++i) assert(get32(S(n) + Z502_PC_S_DESC_OFF + 4u * i) == 0u);
}
static void check_filled(unsigned n, uint64_t cbr)
{
    assert(get64(S(n) + 0x58u) == UINT64_C(0xdeadbeef00000001));
    assert(get64(S(n) + 0x60u) == WH5600);
    assert(get64(S(n) + 0x68u) == PAYLOAD);
    assert(get32(S(n) + 0x70u) == (uint32_t)cbr);
    for (unsigned i = 0; i < 3u; ++i) check_preview(n, i);
}

int main(void)
{
    for (unsigned i = 0; i < 13u; ++i) {
        route_stock[i] = route_stock_init[i];
        route[i] = 0x94000000u | (i + 1u);
    }
    memset(&w, 0, sizeof(w));
    w.mode = 6u;
    hsfc_mode = 6u;

    /* ---- 1. dispatcher, attach, status, place ---- */
    master = 0;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_INTERRUPTED);
    master = 1;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 8, 0, 0, 0) == FX_BUSY);
    assert(dispatch(FX_RESOURCE_CALL, 8, RAW_PRECAPTURE_STATUS, 0, 0) == FX_STALE);
    expect(RAW_PRECAPTURE_READY);      /* default off, nothing counted */
    RawPrecaptureSet bad = {1u, 1u};
    assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET, &bad, sizeof(bad)) == FX_ARGUMENT);
    bad = (RawPrecaptureSet){2u, 0u};
    assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET, &bad, sizeof(bad)) == FX_ARGUMENT);
    bad = (RawPrecaptureSet){1u, 0u};
    assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET, &bad, 4u) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_STATUS, 0, 4u) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET_BURST, 0, 0) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 7, 4u, 0, 0) == FX_ARGUMENT);
    for (unsigned i = 0; i < 13u; ++i) {
        const uint32_t saved = route[i];
        route[i] = route_stock[i];
        assert(fx_raw_precapture_place() == RAW_PRECAPTURE_FAILED);
        assert(set_on(1u) == FX_STATE);
        assert(set_burst(RAW_PRECAPTURE_BURST_2X) == FX_STATE);
        route[i] = saved;
        route[i] = 0u;
        assert(fx_raw_precapture_place() == RAW_PRECAPTURE_TAKEN);
        assert(set_on(1u) == FX_STATE);
        assert(set_burst(RAW_PRECAPTURE_BURST_2X) == FX_STATE);
        route[i] = saved;
    }
    route[0] = route_stock[0];
    route[5] = 0u;
    assert(fx_raw_precapture_place() == RAW_PRECAPTURE_FAILED);
    assert(get_status() == FX_OK && status.reason == RAW_PRECAPTURE_FAILED);
    route[0] = 0x94000001u;
    route[5] = 0x94000006u;
    expect(RAW_PRECAPTURE_READY);
    assert(set_on(1u) == FX_OK);
    w.enabled = 1u;
    expect(RAW_PRECAPTURE_READY);

    /* ---- 2. mark: per-site admission and the C30 mode ---- */
    setup_frame(NEG, 1);
    put64(REQ(NEG) + Z502_PC_REQ_Q_OFF, 0u);        /* the shape of stock site 3: Q is not M+0x264 */
    reset_stock();
    assert(mark_frame(NEG, 3u) == stock.mark_ret && stock.mark_calls == 1u && stock.mark_qual == 3u);
    assert(get32(M(NEG) + Z502_PC_M_QUAL_OFF) == 3u);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);                   /* site 3 never admitted */
    for (unsigned i = 0; i < 7u; ++i) {
        setup_frame(i, 1);
        reset_stock();
        stock.mark_ret = 0x1000u + i;
        assert(mark_frame(i, i) == stock.mark_ret);
        assert(stock.mark_calls == 1u && stock.mark_req == REQ(i));
        assert(stock.mark_x1 == 0xA1u + i && stock.mark_x2 == 0xB2u + i && stock.mark_qual == 1u);
        assert(get32(M(i) + Z502_PC_M_QUAL_OFF) == 3u);
        w.marks++; w.inflight++; w.mark_sites |= 1u << i;
        expect(RAW_PRECAPTURE_READY);
    }
    setup_frame(7, 1);
    hsfc_mode = 3u; w.mode = 3u;
    reset_stock();
    stock.mark_ret = 0x1007u;
    assert(mark_frame(7, 0u) == stock.mark_ret && stock.mark_qual == 1u);
    w.marks++; w.inflight++;
    expect(RAW_PRECAPTURE_READY);
    hsfc_mode = 6u; w.mode = 6u;

    /* ---- 3. mark: contract failures and pass-throughs ---- */
    assert(set_on(0u) == FX_OK); w.enabled = 0u;
    setup_frame(NEG, 1); reset_stock(); stock.mark_ret = 0x2001u;
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 3u);
    expect(RAW_PRECAPTURE_READY);                   /* off: left to the camera, not a reject */
    assert(set_on(1u) == FX_OK); w.enabled = 1u;
    hsfc_mode = 5u; w.mode = 5u;
    setup_frame(NEG, 1); reset_stock();
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 3u);
    expect(RAW_PRECAPTURE_READY);                   /* C60: unsupported mode, pass-through */
    hsfc_mode = 6u; w.mode = 6u;
    setup_frame(NEG, 1); put64(REQ(NEG) + Z502_PC_REQ_Q_OFF, M(NEG) + 0x260u); reset_stock();
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 3u);
    w.rejects++;
    setup_frame(NEG, 1); put32(M(NEG), 4u); reset_stock();
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 3u);
    w.rejects++;
    setup_frame(NEG, 1); put32(M(NEG) + Z502_PC_M_QUAL_OFF, 1u); reset_stock();
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 1u);
    assert(get32(M(NEG) + Z502_PC_M_QUAL_OFF) == 1u);
    w.rejects++;
    setup_frame(NEG, 1); put64(REQ(NEG) + Z502_PC_REQ_M_OFF, 0u);
    put32(M(NEG) + Z502_PC_M_QUAL_OFF, 3u); reset_stock();
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 0xffffffffu);
    w.rejects++;
    reset_stock();
    assert(fx_z502_precapture_mark(0u, 1u, 2u, 0u) == stock.mark_ret);
    assert(stock.mark_req == 0u && stock.mark_qual == 0xffffffffu);
    w.rejects++;
    reset_stock();
    assert(fx_z502_precapture_mark(OUTSIDE_VA, 1u, 2u, 0u) == stock.mark_ret);
    assert(stock.mark_req == OUTSIDE_VA && stock.mark_qual == 0xffffffffu);
    w.rejects++;
    reset_stock();
    assert(fx_z502_precapture_mark(UNMAPPED_VA, 1u, 2u, 0u) == stock.mark_ret);
    assert(stock.mark_req == UNMAPPED_VA && stock.mark_qual == 0xffffffffu);
    w.rejects++;
    setup_frame(NEG, 1); put64(REQ(NEG) + Z502_PC_REQ_M_OFF, UNMAPPED_VA); reset_stock();
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 0xffffffffu);
    w.rejects++;
    setup_frame(NEG, 1); reset_stock();
    assert(fx_z502_precapture_mark(REQ(NEG), 1u, 2u, 7u) == stock.mark_ret && stock.mark_qual == 3u);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);

    /* ---- 4. keep, restore and fill: the working path ---- */
    reset_stock(); stock.fill_ret = 1u; stock.timer_ret = 0x9abcu;
    assert(keep_frame(0) == 0u && stock.keep_calls == 0u);
    assert(get64(SP(0)) == E(0));
    w.keeps++;
    assert(keep_frame(0) == 0u && stock.keep_calls == 0u);     /* asked again: still kept, counted once */
    expect(RAW_PRECAPTURE_READY);
    clear_slot(0);
    assert(restore_frame(0) == stock.timer_ret);
    assert(stock.timer_calls == 1u && stock.timer_sp == SP(0));
    assert(get64(R(0) + Z502_PC_R_E_OFF) == E(0));
    w.restores++;
    reset_stock(); stock.fill_ret = 1u;
    assert(fill_frame(0) == 1u);
    assert(stock.fill_calls == 1u && stock.fill_a[0] == 2u && stock.fill_a[1] == R(0) &&
           stock.fill_a[2] == S(0) && stock.fill_a[3] == 0x33u && stock.fill_a[4] == 0x44u);
    check_filled(0, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    assert(get32(M(0) + Z502_PC_M_TAG_OFF) == 2u);
    assert(get64(M(0) + Z502_PC_M_CROP_OFF) == ACR_BOX);
    w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);
    reset_stock(); stock.fill_ret = 1u;
    assert(fill_frame(0) == 1u && stock.fill_calls == 1u);     /* finished frame: left to the camera */
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);

    /* existing ACR tags are not overwritten */
    setup_frame(1, 1);
    put32(M(1) + Z502_PC_M_TAG_OFF, 7u);
    put64(M(1) + Z502_PC_M_CROP_OFF, 0x1234u);
    reset_stock(); assert(keep_frame(1) == 0u); clear_slot(1); assert(restore_frame(1) == stock.timer_ret);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(1) == 1u);
    assert(get32(M(1) + Z502_PC_M_TAG_OFF) == 7u && get64(M(1) + Z502_PC_M_CROP_OFF) == 0x1234u);
    check_filled(1, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.keeps++; w.restores++; w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* M+sel 1 refuses the fill, leaving the still untouched; clearing it lets the fill through */
    setup_frame(2, 1); reset_stock();
    assert(keep_frame(2) == 0u); clear_slot(2); assert(restore_frame(2) == stock.timer_ret);
    put32(M(2) + Z502_PC_M_SEL_OFF, 1u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(2) == 1u && stock.fill_calls == 1u);
    check_desc_empty(2); check_previews_empty(2);
    assert(get32(M(2) + Z502_PC_M_TAG_OFF) == 0u && get64(M(2) + Z502_PC_M_CROP_OFF) == 0u);
    w.keeps++; w.restores++; w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    put32(M(2) + Z502_PC_M_SEL_OFF, 0u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(2) == 1u);
    check_filled(2, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* an existing descriptor is never overwritten */
    setup_frame(3, 1); reset_stock();
    assert(keep_frame(3) == 0u); clear_slot(3); assert(restore_frame(3) == stock.timer_ret);
    uint8_t saved_desc[28];
    put64(S(3) + 0x58u, 0x1111u); put64(S(3) + 0x60u, 0x2222u);
    put64(S(3) + 0x68u, 0x3333u); put32(S(3) + 0x70u, 0x4444u);
    memcpy(saved_desc, at(S(3) + 0x58u), 28u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(3) == 1u);
    assert(memcmp(saved_desc, at(S(3) + 0x58u), 28u) == 0);
    check_previews_empty(3);
    w.keeps++; w.restores++; w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    memset(at(S(3) + 0x58u), 0, 28u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(3) == 1u);
    check_filled(3, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* all-or-nothing: any bad preview writes nothing at all */
    setup_frame(4, 1); reset_stock();
    assert(keep_frame(4) == 0u); clear_slot(4); assert(restore_frame(4) == stock.timer_ret);
    w.keeps++; w.restores++;
    put32(S(4) + Z502_PC_S_SRC_2, 2u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(4) == 1u);
    check_desc_empty(4); check_previews_empty(4);
    assert(get32(M(4) + Z502_PC_M_TAG_OFF) == 0u && get64(M(4) + Z502_PC_M_CROP_OFF) == 0u);
    w.rejects++;
    put32(S(4) + Z502_PC_S_SRC_2, 1u);
    put64(S(4) + Z502_PC_S_SRC_0 + 8u, OUTSIDE_VA);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(4) == 1u);
    check_desc_empty(4); check_previews_empty(4);
    w.rejects++;
    put64(S(4) + Z502_PC_S_SRC_0 + 8u, PVBUF(0));
    put32(S(4) + Z502_PC_S_SRC_1 + 0x10u, 0x101001u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(4) == 1u);
    check_desc_empty(4); check_previews_empty(4);
    w.rejects++;
    put32(S(4) + Z502_PC_S_SRC_1 + 0x10u, 0x24100u);
    put32(S(4) + Z502_PC_S_DST_2, 5u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(4) == 1u);
    check_desc_empty(4);
    assert(get32(S(4) + Z502_PC_S_DST_0) == 0u && get32(S(4) + Z502_PC_S_DST_1) == 0u);
    assert(get32(S(4) + Z502_PC_S_DST_2) == 5u);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    put32(S(4) + Z502_PC_S_DST_2, 0u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(4) == 1u);
    check_filled(4, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* dimensions and capacity */
    setup_frame(5, 1); reset_stock();
    assert(keep_frame(5) == 0u); clear_slot(5); assert(restore_frame(5) == stock.timer_ret);
    w.keeps++; w.restores++;
    const uint32_t bad_wh[4] = {0u, 0x00000e90u, (3728u << 16) | 9001u, (9001u << 16) | 5600u};
    for (unsigned i = 0; i < 4u; ++i) {
        put32(E(5) + Z502_PC_E_WH_OFF, bad_wh[i]);
        reset_stock(); stock.fill_ret = 1u; assert(fill_frame(5) == 1u);
        check_desc_empty(5); check_previews_empty(5);
        w.rejects++;
    }
    expect(RAW_PRECAPTURE_READY);
    put32(E(5) + Z502_PC_E_WH_OFF, (9000u << 16) | 9000u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(5) == 1u);
    assert(get64(S(5) + 0x58u) == UINT64_C(0xdeadbeef00000001));
    assert(get32(S(5) + 0x70u) == (uint32_t)(((30ull * 9000u * 9000u) / 80u) & ~511ull));
    for (unsigned i = 0; i < 3u; ++i) check_preview(5, i);
    w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* a writer other than the RAW still writer is let through untouched */
    setup_frame(6, 1); reset_stock();
    assert(keep_frame(6) == 0u); clear_slot(6); assert(restore_frame(6) == stock.timer_ret);
    w.keeps++; w.restores++;
    reset_stock(); stock.fill_ret = 2u; assert(fill_frame(6) == 2u && stock.fill_calls == 1u);
    check_desc_empty(6); check_previews_empty(6);
    expect(RAW_PRECAPTURE_READY);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(6) == 1u);
    check_filled(6, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* ---- 5. keep and restore: contract failures ---- */
    setup_frame(NEG, 1); reset_stock(); stock.keep_ret = 0x5678u;
    assert(keep_frame(NEG) == stock.keep_ret && stock.keep_calls == 1u);
    assert(stock.keep_e == E(NEG) && stock.keep_x1 == R(NEG) && stock.keep_x2 == SP(NEG));
    assert(get64(SP(NEG)) == 0u);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    setup_frame(7, 1);   /* frame 7 is still admitted */
    put64(R(7) + Z502_PC_R_E_OFF, E(7) + 0x10u);
    reset_stock(); stock.keep_ret = 0x5679u;
    assert(keep_frame(7) == stock.keep_ret && stock.keep_calls == 1u && get64(SP(7)) == 0u);
    w.rejects++;
    put64(R(7) + Z502_PC_R_E_OFF, E(7));
    put32(R(7) + Z502_PC_R_REC_OFF + Z502_PC_REC_STRIDE, 0x21u);
    reset_stock(); assert(keep_frame(7) == stock.keep_ret && stock.keep_calls == 1u && get64(SP(7)) == 0u);
    w.rejects++;
    put32(R(7) + Z502_PC_R_REC_OFF + Z502_PC_REC_STRIDE, 0x22u);
    put32(R(7) + Z502_PC_R_CNT_OFF, 65u);
    reset_stock(); assert(keep_frame(7) == stock.keep_ret && stock.keep_calls == 1u);
    w.rejects++;
    put32(R(7) + Z502_PC_R_CNT_OFF, 2u);
    put32(M(7), 4u);
    reset_stock(); assert(keep_frame(7) == stock.keep_ret && stock.keep_calls == 1u);
    w.rejects++;
    put32(M(7), 3u);
    reset_stock(); stock.keep_ret = 0x5680u;
    assert(fx_z502_precapture_keep(E(7), R(7), OUTSIDE_VA) == stock.keep_ret && stock.keep_calls == 1u);
    w.rejects++;
    reset_stock();
    assert(fx_z502_precapture_keep(E(7), R(7), 0u) == stock.keep_ret && stock.keep_calls == 1u);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    reset_stock();
    assert(keep_frame(7) == 0u && stock.keep_calls == 0u && get64(SP(7)) == E(7));
    w.keeps++;
    expect(RAW_PRECAPTURE_READY);
    clear_slot(7);
    reset_stock(); stock.timer_ret = 0x9abdu;
    assert(restore_frame(NEG) == stock.timer_ret && stock.timer_calls == 1u);
    assert(get64(R(NEG) + Z502_PC_R_E_OFF) == E(NEG));
    w.rejects++;
    reset_stock();
    assert(fx_z502_precapture_restore(SP(7), R(NEG)) == stock.timer_ret && stock.timer_calls == 1u);
    assert(get64(R(7) + Z502_PC_R_E_OFF) == 0u);       /* another request: nothing put back */
    w.rejects++;
    put64(R(7) + Z502_PC_R_E_OFF, E(7) + 0x20u);
    reset_stock(); assert(restore_frame(7) == stock.timer_ret && stock.timer_calls == 1u);
    w.rejects++;
    put64(R(7) + Z502_PC_R_E_OFF, 0u);
    put32(M(7) + Z502_PC_M_QUAL_OFF, 1u);
    reset_stock(); assert(restore_frame(7) == stock.timer_ret && get64(R(7) + Z502_PC_R_E_OFF) == 0u);
    w.rejects++;
    put32(M(7) + Z502_PC_M_QUAL_OFF, 3u);
    put32(R(7) + Z502_PC_R_REC_OFF + Z502_PC_REC_STRIDE, 0x21u);
    reset_stock(); assert(restore_frame(7) == stock.timer_ret && get64(R(7) + Z502_PC_R_E_OFF) == 0u);
    w.rejects++;
    put32(R(7) + Z502_PC_R_REC_OFF + Z502_PC_REC_STRIDE, 0x22u);
    expect(RAW_PRECAPTURE_READY);
    reset_stock(); stock.timer_ret = 0x9abeu;
    assert(restore_frame(7) == stock.timer_ret && stock.timer_calls == 1u);
    assert(get64(R(7) + Z502_PC_R_E_OFF) == E(7));
    w.restores++;
    /* A preview base inside DDR is not enough: base+len must fit as well. */
    const uint64_t pv = S(7) + Z502_PC_S_SRC_0;
    const uint64_t pv_saved = get64(pv + 8u);
    put64(pv + 8u, Z502_PC_RAM_HI - 16u);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(7) == 1u && stock.fill_calls == 1u);
    check_desc_empty(7);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    put64(pv + 8u, pv_saved);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(7) == 1u);
    check_filled(7, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    /* an admitted frame with no keep at all still fills while its slot holds E */
    w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* fill of a frame never admitted is left to the camera */
    setup_frame(NEG, 1); reset_stock(); stock.fill_ret = 1u;
    assert(fill_frame(NEG) == 1u && stock.fill_calls == 1u);
    check_desc_empty(NEG); check_previews_empty(NEG);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);

    /* ---- 6. in-flight completion after off, detach, panic, stop_all and a mode change ---- */
    reset_stock(); stock.fill_ret = 1u;
    setup_frame(8, 1); assert(mark_frame(8, 0u) == stock.mark_ret); assert(keep_frame(8) == 0u);
    w.marks++; w.inflight++; w.keeps++;
    assert(set_on(0u) == FX_OK); w.enabled = 0u;
    expect(RAW_PRECAPTURE_READY);
    clear_slot(8); assert(restore_frame(8) == stock.timer_ret); assert(fill_frame(8) == 1u);
    check_filled(8, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.restores++; w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);
    setup_frame(NEG, 1); reset_stock();
    assert(mark_frame(NEG, 0u) == stock.mark_ret && stock.mark_qual == 3u);   /* off: new marks left alone */
    expect(RAW_PRECAPTURE_READY);
    assert(set_on(1u) == FX_OK); w.enabled = 1u;

    for (unsigned step = 0; step < 2u; ++step) {
        const unsigned f = 9u + step;
        setup_frame(f, 1); reset_stock(); stock.fill_ret = 1u;
        assert(mark_frame(f, 0u) == stock.mark_ret); assert(keep_frame(f) == 0u);
        w.marks++; w.inflight++; w.keeps++;
        assert(dispatch(step ? FX_RESOURCE_PANIC : FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
        w.enabled = 0u;
        assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_STATUS, 0, 0) == FX_STALE);
        clear_slot(f); assert(restore_frame(f) == stock.timer_ret); assert(fill_frame(f) == 1u);
        check_filled(f, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
        w.restores++; w.fills++; w.inflight--;
        assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
        expect(RAW_PRECAPTURE_READY);
        assert(set_on(1u) == FX_OK); w.enabled = 1u;
    }
    setup_frame(11, 1); reset_stock(); stock.fill_ret = 1u;
    assert(mark_frame(11, 0u) == stock.mark_ret); assert(keep_frame(11) == 0u);
    w.marks++; w.inflight++; w.keeps++;
    fx_z63_module_services_stop_all();
    w.enabled = 0u;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    expect(RAW_PRECAPTURE_READY);
    clear_slot(11); assert(restore_frame(11) == stock.timer_ret); assert(fill_frame(11) == 1u);
    w.restores++; w.fills++; w.inflight--;
    assert(set_on(1u) == FX_OK); w.enabled = 1u;
    expect(RAW_PRECAPTURE_READY);
    setup_frame(12, 1); reset_stock(); stock.fill_ret = 1u;
    assert(mark_frame(12, 0u) == stock.mark_ret); assert(keep_frame(12) == 0u);
    w.marks++; w.inflight++; w.keeps++;
    hsfc_mode = 5u; w.mode = 5u;                       /* changed to an unsupported mode while in flight */
    clear_slot(12); assert(restore_frame(12) == stock.timer_ret); assert(fill_frame(12) == 1u);
    check_filled(12, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.restores++; w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);
    hsfc_mode = 6u; w.mode = 6u;

    /* ---- 7. tick: real-clock TTL reaps stale ADMITTED/RESTORED at 60 s; RP_KEPT never expires ---- */
    setup_frame(13, 1); reset_stock(); stock.fill_ret = 1u;
    assert(mark_frame(13, 0u) == stock.mark_ret); assert(keep_frame(13) == 0u);
    w.marks++; w.inflight++; w.keeps++;
    clear_slot(13); assert(restore_frame(13) == stock.timer_ret);
    w.restores++;
    expect(RAW_PRECAPTURE_READY);
    g_clock_ms += 59999u; fx_z63_module_services_tick();
    expect(RAW_PRECAPTURE_READY);                      /* restored entry kept before 60 s */
    g_clock_ms += 1u; fx_z63_module_services_tick();
    w.inflight--;
    expect(RAW_PRECAPTURE_READY);                      /* restored entry reaped at 60 s */
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(13) == 1u && stock.fill_calls == 1u);
    check_desc_empty(13); check_previews_empty(13);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    setup_frame(14, 1); reset_stock(); stock.fill_ret = 1u;
    assert(mark_frame(14, 0u) == stock.mark_ret); assert(keep_frame(14) == 0u);
    w.marks++; w.inflight++; w.keeps++;
    g_clock_ms += 120000u; fx_z63_module_services_tick();
    expect(RAW_PRECAPTURE_READY);                      /* kept frame survives 120 s on slow card */
    clear_slot(14); assert(restore_frame(14) == stock.timer_ret); assert(fill_frame(14) == 1u);
    w.restores++; w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);
    /* Stale admitted entry reaped at 60 s while kept entry stays protected. */
    setup_frame(15, 1); reset_stock();
    assert(mark_frame(15, 0u) == stock.mark_ret);
    w.marks++; w.inflight++;
    setup_frame(16, 1); reset_stock();
    assert(mark_frame(16, 0u) == stock.mark_ret); assert(keep_frame(16) == 0u);
    w.marks++; w.inflight++; w.keeps++;
    g_clock_ms += 60000u; fx_z63_module_services_tick();
    w.inflight -= 1u;
    expect(RAW_PRECAPTURE_READY);
    clear_slot(16); assert(restore_frame(16) == stock.timer_ret); assert(fill_frame(16) == 1u);
    w.restores++; w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);
    /* Recycled M stuck in RP_KEPT: rejected within < 200 ms, reclaimed cleanly after >= 200 ms. */
    setup_frame(17, 1); reset_stock();
    assert(mark_frame(17, 0u) == stock.mark_ret); assert(keep_frame(17) == 0u);
    w.marks++; w.inflight++; w.keeps++;
    g_clock_ms += 199u;
    reset_stock();
    assert(mark_frame(17, 0u) == stock.mark_ret && stock.mark_qual == 3u);
    w.rejects++;
    g_clock_ms += 1u;
    reset_stock();
    assert(mark_frame(17, 0u) == stock.mark_ret && stock.mark_qual == 1u);
    w.marks++;
    assert(keep_frame(17) == 0u);
    w.keeps++;
    clear_slot(17); assert(restore_frame(17) == stock.timer_ret);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(17) == 1u);
    w.restores++; w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);

    /* ---- 8. ledger capacity: 256 kept frames, the next mark refused, then all finish after off ---- */
    assert(w.inflight == 0u);
    for (unsigned i = 0; i < 256u; ++i) {
        setup_frame(i, 1);
        reset_stock(); stock.mark_ret = 0x2000u + i;
        assert(mark_frame(i, i % 7u) == stock.mark_ret && stock.mark_qual == 1u);
        w.marks++; w.inflight++;
    }
    for (unsigned i = 0; i < 256u; ++i) {
        reset_stock();
        assert(keep_frame(i) == 0u && stock.keep_calls == 0u && get64(SP(i)) == E(i));
        w.keeps++;
    }
    expect(RAW_PRECAPTURE_READY);
    setup_frame(256, 1); reset_stock();
    assert(mark_frame(256, 0u) == stock.mark_ret && stock.mark_qual == 3u);
    w.rejects++;
    expect(RAW_PRECAPTURE_READY);
    reset_stock(); stock.fill_ret = 1u;
    clear_slot(0); assert(restore_frame(0) == stock.timer_ret); assert(fill_frame(0) == 1u);
    check_filled(0, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
    w.restores++; w.fills++; w.inflight--;
    reset_stock(); stock.fill_ret = 1u;
    assert(mark_frame(256, 0u) == stock.mark_ret && stock.mark_qual == 1u);
    w.marks++; w.inflight++;
    assert(keep_frame(256) == 0u && get64(SP(256)) == E(256));
    w.keeps++;
    expect(RAW_PRECAPTURE_READY);
    assert(set_on(0u) == FX_OK); w.enabled = 0u;
    for (unsigned i = 1u; i <= 256u; ++i) {
        reset_stock(); stock.fill_ret = 1u;
        clear_slot(i); assert(restore_frame(i) == stock.timer_ret); assert(fill_frame(i) == 1u);
        check_filled(i, ((30ull * 5600u * 3728u) / 80u) & ~511ull);
        w.restores++; w.fills++; w.inflight--;
    }
    expect(RAW_PRECAPTURE_READY);
    assert(w.inflight == 0u);
    assert(set_on(1u) == FX_OK); w.enabled = 1u;

    /* ---- 8b. bounded ledger: with 256 admitted entries a new mark is refused and none is displaced ---- */
    for (unsigned i = 0; i < 256u; ++i) {
        setup_frame(i, 1);
        reset_stock(); stock.mark_ret = 0x3000u + i;
        assert(mark_frame(i, i % 7u) == stock.mark_ret && stock.mark_qual == 1u);
        w.marks++; w.inflight++;
    }
    expect(RAW_PRECAPTURE_READY);
    setup_frame(256, 1); reset_stock(); stock.mark_ret = 0x3100u;
    assert(mark_frame(256, 0u) == stock.mark_ret && stock.mark_qual == 3u);
    w.rejects++;                                       /* ledger full: frame 256 stays stock, inflight stays 256 */
    expect(RAW_PRECAPTURE_READY);
    reset_stock();
    assert(keep_frame(0) == 0u && stock.keep_calls == 0u && get64(SP(0)) == E(0));
    w.keeps++;                                         /* the oldest admitted frame was not displaced */
    reset_stock(); stock.timer_ret = 0x9ac0u;
    clear_slot(0); assert(restore_frame(0) == stock.timer_ret);
    reset_stock(); stock.fill_ret = 1u; assert(fill_frame(0) == 1u);
    w.restores++; w.fills++; w.inflight--;
    expect(RAW_PRECAPTURE_READY);
    setup_frame(256, 1); reset_stock(); stock.mark_ret = 0x3101u;
    assert(mark_frame(256, 0u) == stock.mark_ret && stock.mark_qual == 1u);
    w.marks++; w.inflight++;
    reset_stock();
    assert(keep_frame(256) == 0u && stock.keep_calls == 0u && get64(SP(256)) == E(256));
    w.keeps++;
    expect(RAW_PRECAPTURE_READY);

    /* ---- 8c. EXPEED 7 external DDR (0x800..0x900) & cached alias (0xc00..0xd00) + 2-member group ---- */
    {
        /* Free 1 slot from the 256-entry ledger first (restore + fill frame 256). */
        reset_stock(); stock.timer_ret = 0x9ac0u;
        clear_slot(256); assert(restore_frame(256) == stock.timer_ret);
        reset_stock(); stock.fill_ret = 1u; assert(fill_frame(256) == 1u);
        w.restores++; w.fills++; w.inflight--;

        /* Place m and s in cached alias (0xc10000000), payload and preview buffers in external DDR (0x810000000),
         * and RAW member nibble in the 2nd slot (k=1) of a 2-member group. */
        memset(ext_buf, 0, sizeof(ext_buf));
        memset(alias_buf, 0, sizeof(alias_buf));
        const uint64_t ext_m = ALIAS_VA + 0x100u;
        const uint64_t ext_s = ALIAS_VA + 0x1000u;
        const uint64_t ext_pay = EXT_VA + 0x200u;
        const uint64_t ext_pv0 = EXT_VA + 0x1000u;
        const uint64_t ext_pv1 = EXT_VA + 0x2000u;
        const uint64_t ext_pv2 = EXT_VA + 0x3000u;
        setup_frame(257, 0);
        put64(REQ(257) + 0x18u, ext_m);
        put64(REQ(257) + 0x20u, ext_m + Z502_PC_M_Q_OFF);
        uint32_t kind = Z502_PC_M_KIND_OK, qual = Z502_PC_M_QUAL_IDLE;
        memcpy(alias_buf + 0x100u, &kind, 4u);
        memcpy(alias_buf + 0x100u + Z502_PC_M_QUAL_OFF, &qual, 4u);
        put64(R(257) + Z502_PC_R_M_OFF, ext_m);
        put64(R(257) + Z502_PC_R_S_OFF, ext_s);
        put32(R(257) + Z502_PC_R_CNT_OFF, 1u);
        put32(R(257) + Z502_PC_R_REC_OFF - 4u, 2u); /* group count = 2 */
        put32(R(257) + Z502_PC_R_REC_OFF, 0x11u);   /* k=0: JPEG */
        put32(R(257) + Z502_PC_R_REC_OFF + 4u, 0x22u); /* k=1: RAW */
        put64(E(257) + Z502_PC_E_PAY_OFF, ext_pay);
        const uint32_t src_off[3] = {Z502_PC_S_SRC_0, Z502_PC_S_SRC_1, Z502_PC_S_SRC_2};
        const uint64_t pv_ptr[3] = {ext_pv0, ext_pv1, ext_pv2};
        for (unsigned i = 0u; i < 3u; ++i) {
            uint8_t *ys = alias_buf + 0x1000u + src_off[i];
            uint32_t cap = 0x800u, len = 0x400u;
            uint64_t word = (uint64_t)Z502_PC_JPEG_TYPE | ((uint64_t)0x04000600u << 32);
            memcpy(ys - 8u, &cap, 4u);
            memcpy(ys + 0u, &word, 8u);
            memcpy(ys + 8u, &pv_ptr[i], 8u);
            memcpy(ys + 0x10u, &len, 4u);
        }
        reset_stock(); stock.mark_ret = 0x4100u;
        assert(mark_frame(257, 2u) == 0x4100u && stock.mark_qual == 1u);
        w.marks++; w.inflight++;
        reset_stock();
        assert(keep_frame(257) == 0u && stock.keep_calls == 0u && get64(SP(257)) == E(257));
        w.keeps++;
        reset_stock(); stock.timer_ret = 0x9ac1u;
        clear_slot(257); assert(restore_frame(257) == 0x9ac1u);
        reset_stock(); stock.fill_ret = 1u;
        assert(fill_frame(257) == 1u);
        uint64_t out_pay = 0u;
        memcpy(&out_pay, alias_buf + 0x1000u + Z502_PC_S_DESC_OFF + 16u, 8u);
        assert(out_pay == ext_pay);
        w.restores++; w.fills++; w.inflight--;
        expect(RAW_PRECAPTURE_READY);
    }

    /* ---- 8d. burst duration extension (RAW_PRECAPTURE_SET_BURST & pre_count) ---- */
    {
        RawPrecaptureBurst bad_b = {RAW_PRECAPTURE_BURST_COUNT, 0u};
        assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET_BURST, &bad_b, sizeof(bad_b)) == FX_ARGUMENT);
        bad_b = (RawPrecaptureBurst){RAW_PRECAPTURE_BURST_2X, 1u};
        assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET_BURST, &bad_b, sizeof(bad_b)) == FX_ARGUMENT);
        bad_b = (RawPrecaptureBurst){RAW_PRECAPTURE_BURST_2X, 0u};
        assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_SET_BURST, &bad_b, 4u) == FX_ARGUMENT);

        /* Stock delegates to stock_pre_count. */
        hsfc_mode = 6u; w.mode = 6u; reset_stock();
        assert(fx_z502_precapture_pre_count(1u) == 5u && fx_z502_precapture_pre_count(2u) == 8u &&
               fx_z502_precapture_pre_count(3u) == 15u && stock.pre_count_calls == 3u);
        hsfc_mode = 3u; w.mode = 3u; reset_stock();
        assert(fx_z502_precapture_pre_count(1u) == 9u && fx_z502_precapture_pre_count(2u) == 15u &&
               fx_z502_precapture_pre_count(3u) == 30u && stock.pre_count_calls == 3u);

        /* 2x: C15 -> 8/15/30, C30 -> 15/30/45, C60/C120 untouched, opt 0/4 -> 0. */
        assert(set_burst(RAW_PRECAPTURE_BURST_2X) == FX_OK);
        w.burst_mode = RAW_PRECAPTURE_BURST_2X;
        expect(RAW_PRECAPTURE_READY);
        hsfc_mode = 6u; w.mode = 6u; reset_stock();
        assert(fx_z502_precapture_pre_count(0u) == 0u && fx_z502_precapture_pre_count(4u) == 0u);
        assert(fx_z502_precapture_pre_count(1u) == 8u && fx_z502_precapture_pre_count(2u) == 15u &&
               fx_z502_precapture_pre_count(3u) == 30u && stock.pre_count_calls == 0u);
        hsfc_mode = 3u; w.mode = 3u; reset_stock();
        assert(fx_z502_precapture_pre_count(1u) == 15u && fx_z502_precapture_pre_count(2u) == 30u &&
               fx_z502_precapture_pre_count(3u) == 45u && stock.pre_count_calls == 0u);
        hsfc_mode = 5u; reset_stock();
        assert(fx_z502_precapture_pre_count(3u) == 60u && stock.pre_count_calls == 1u);
        hsfc_mode = 4u; reset_stock();
        assert(fx_z502_precapture_pre_count(3u) == 120u && stock.pre_count_calls == 1u);

        /* Max: C15 -> 8/15/45, C30 -> 15/30/60. */
        assert(set_burst(RAW_PRECAPTURE_BURST_MAX) == FX_OK);
        w.burst_mode = RAW_PRECAPTURE_BURST_MAX;
        hsfc_mode = 6u; w.mode = 6u; expect(RAW_PRECAPTURE_READY);
        assert(fx_z502_precapture_pre_count(1u) == 8u && fx_z502_precapture_pre_count(2u) == 15u &&
               fx_z502_precapture_pre_count(3u) == 45u);
        hsfc_mode = 3u; w.mode = 3u;
        assert(fx_z502_precapture_pre_count(1u) == 15u && fx_z502_precapture_pre_count(2u) == 30u &&
               fx_z502_precapture_pre_count(3u) == 60u);
        hsfc_mode = 6u; w.mode = 6u;
    }

    /* ---- 9. final rollback ---- */
    assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK);
    w.enabled = 0u; w.burst_mode = 0u;
    assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_STATUS, 0, 0) == FX_STALE);
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    expect(RAW_PRECAPTURE_READY);
    assert(set_burst(RAW_PRECAPTURE_BURST_2X) == FX_OK);
    fx_z63_module_services_stop_all();
    w.enabled = 0u; w.burst_mode = 0u;
    assert(dispatch(FX_RESOURCE_CALL, 7, RAW_PRECAPTURE_STATUS, 0, 0) == FX_STALE);
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    expect(RAW_PRECAPTURE_READY);
    fx_z63_module_services_stop_all();
    w.enabled = 0u;
    assert(dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    expect(RAW_PRECAPTURE_READY);
    return 0;
}
