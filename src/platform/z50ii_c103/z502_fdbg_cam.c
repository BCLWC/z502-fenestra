/* Z50II C1.03 FDBG v2 camera-side I/O adapter and PTP glue (zero .data/.bss).
 * Kept separate from z502_fdbg.c protocol logic for clean architecture bounds. */
#ifndef FX_Z502_FDBG_HOST_ONLY
#include "z502_fdbg.h"
#include "fenestra_ptp.h"
#include "fenestra_memory.h"
#include "../common/port_state.h"
#include "../common/port_card_dma.h"
#include "../common/port_cave_pool.h"
#include "card_port_generated_data.h"
#include "z50ii_caves.h"

extern Z502FdbgState *fx_z502_fdbg_state(FxPortState *s);
extern int fx_z502_dev_mode_on(FxPortState *s);
extern FxResult fx_z502_hot_request(FxPortState *s, uint32_t mode, const char *target_name);
extern void fx_z502_hot_status(FxPortState *s, uint32_t *state, uint32_t *result,
                               uint32_t *updated, uint32_t *failed, uint32_t *skipped);
extern uint32_t fx_z502_hot_list(FxPortState *s, uint32_t offset, uint8_t *out, uint32_t out_cap,
                                 uint32_t *out_count, uint32_t *has_more);

#ifdef FX_CARD_PORT_INPUTS
extern int fx_card_port_card_mounted(void);
#endif

static uint32_t cam_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void cam_copy_str(char *dst, uint32_t cap, const char *src) {
    if (!cap) return;
    uint32_t i = 0u;
    while (src && src[i] && i + 1u < cap) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}
static int32_t cam_open(void *ctx, const char *path, uint32_t flags, uint32_t attr) {
    (void)ctx; return fx_port_card_open(path, flags, attr);
}
static uint32_t cam_read(void *ctx, int32_t fd, void *dst, uint32_t bytes, uint32_t *done) {
    (void)ctx;
    return fx_port_card_read_bounced(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn),
                                     fd, dst, bytes, done);
}
static uint32_t cam_write(void *ctx, int32_t fd, const void *src, uint32_t bytes, uint32_t *done) {
    (void)ctx;
    return fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn),
                                      fd, src, bytes, done, 0);
}
static uint32_t cam_close(void *ctx, int32_t fd) {
    (void)ctx; return FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
}
static uint32_t cam_unlink(void *ctx, const char *path) {
    (void)ctx; return fx_port_card_unlink(path);
}
static uint32_t cam_rename(void *ctx, const char *old_path, const char *new_path) {
    (void)ctx;
    return FX_PORT_FN(FX_PORT_CARD_RENAME, uint32_t (*)(const char *, const char *))(old_path, new_path);
}
static uint32_t cam_dir_open(void *ctx, const char *path, int32_t *fd) {
    (void)ctx; return fx_port_card_dir_open(path, fd);
}
static uint32_t cam_dir_next(void *ctx, int32_t fd, char name_out[FX_Z502_FDBG_NAME_MAX],
                             uint64_t *size_out, uint32_t *attr_out) {
    (void)ctx;
    uint8_t data[0x220] __attribute__((aligned(8))) = {0};
    uint32_t r = fx_port_card_dir_next(fd, data);
    if (r == UINT32_C(0x80000030)) return 1u;
    if (r) return 2u;
    char tmp[FX_MODULE_FILE_BYTES];
    memset(tmp, 0, sizeof(tmp));
    fx_port_decode_module_dirent_name(data, tmp, FX_MODULE_FILE_BYTES);
    cam_copy_str(name_out, FX_Z502_FDBG_NAME_MAX, tmp);
    *size_out = (uint64_t)cam_get32(data + 0x218u) |
                ((uint64_t)cam_get32(data + 0x21cu) << 32);
    *attr_out = (uint32_t)data[0x20eu];
    return 0u;
}
static uint32_t cam_dir_close(void *ctx, int32_t fd) {
    (void)ctx; return FX_PORT_FN(FX_PORT_CARD_DIR_CLOSE, uint32_t (*)(int32_t))(fd);
}
static char cam_drive(void *ctx) { (void)ctx; return fx_port_active_drive(); }
static int cam_dev_mode(void *ctx) { return fx_z502_dev_mode_on((FxPortState *)ctx); }
static int cam_mounted(void *ctx) {
    (void)ctx;
#ifdef FX_CARD_PORT_INPUTS
    return fx_card_port_card_mounted();
#else
    return 1;
#endif
}
static uint32_t cam_payload_limit(void *ctx) {
    FxPtp *ptp = fx_port_core_ptp((FxPortState *)ctx);
    return ptp ? fx_ptp_payload_limit(ptp) : FX_PTP_PAYLOAD;
}
static uint32_t cam_hot_req(void *ctx, uint32_t mode, const char *target_name) {
    return (uint32_t)fx_z502_hot_request((FxPortState *)ctx, mode, target_name);
}
static void cam_hot_stat(void *ctx, uint32_t *state, uint32_t *result,
                         uint32_t *updated, uint32_t *failed, uint32_t *skipped) {
    fx_z502_hot_status((FxPortState *)ctx, state, result, updated, failed, skipped);
}
static uint32_t cam_hot_lst(void *ctx, uint32_t offset, uint8_t *out, uint32_t out_cap,
                            uint32_t *out_count, uint32_t *has_more) {
    return fx_z502_hot_list((FxPortState *)ctx, offset, out, out_cap, out_count, has_more);
}
static uint32_t cam_mkdir(void *ctx, const char *path) {
    (void)ctx;
#ifdef FX_PORT_SF_MKDIR
    return ((uint32_t (*)(const char *))(uintptr_t)FX_PORT_SF_MKDIR)(path);
#else
    (void)path;
    return 1u;
#endif
}
static void cam_pool_stat(void *ctx, uint32_t out[8]) {
    FxPortState *s = (FxPortState *)ctx;
    memset(out, 0, 8u * sizeof(uint32_t));
#if defined(__aarch64__) && defined(FX_FREESTANDING) && defined(Z63_MM_POOL_FREE_FN) && defined(Z63_MM_POOL_LARGEST_FN)
    out[0] = ((uint32_t (*)(uint32_t))(uintptr_t)Z63_MM_POOL_FREE_FN)(0u);
    out[1] = ((uint32_t (*)(uint32_t))(uintptr_t)Z63_MM_POOL_LARGEST_FN)(0u);
    out[2] = ((uint32_t (*)(uint32_t))(uintptr_t)Z63_MM_POOL_FREE_FN)(1u);
    out[3] = ((uint32_t (*)(uint32_t))(uintptr_t)Z63_MM_POOL_LARGEST_FN)(1u);
#endif
#ifdef FX_PORT_SESSION_HEAP_BUDGET
    out[4] = FX_PORT_SESSION_HEAP_BUDGET;
#endif
    out[5] = s ? atomic_load_explicit(&s->session_heap_left, memory_order_acquire) : 0u;
    out[6] = 11u << 20;
    out[7] = 4u << 20;
}
static void cam_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void cam_put64(uint8_t *p, uint64_t v) {
    cam_put32(p, (uint32_t)v); cam_put32(p + 4u, (uint32_t)(v >> 32));
}
#if defined(__aarch64__) && defined(FX_FREESTANDING)
static uint64_t cam_at_s1e1r(uint64_t va) {
    uint64_t par = 1u, daif = 0u;
    __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1r, %2; isb; mrs %0, par_el1; msr daif, %1"
                     : "=&r"(par), "=&r"(daif) : "r"(va) : "memory");
    return par;
}
static uint64_t cam_at_s1e1w(uint64_t va) {
    uint64_t par = 1u, daif = 0u;
    __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1w, %2; isb; mrs %0, par_el1; msr daif, %1"
                     : "=&r"(par), "=&r"(daif) : "r"(va) : "memory");
    return par;
}
static void cam_probe_one_cave(const Z50iiCaveDesc *d, uint8_t *rec) {
    uint64_t par_rx0 = d->rx_va ? cam_at_s1e1r(d->rx_va) : 1u;
    uint64_t par_rx1 = d->rx_va ? cam_at_s1e1r(d->rx_va + ((uint64_t)d->pages - 1u) * Z50II_CAVE_PAGE_BYTES) : 1u;
    uint64_t par_rw0 = cam_at_s1e1r(d->rw_va);
    uint64_t par_rww = cam_at_s1e1w(d->rw_va);
    uint32_t flags = 0u, mapped_rw = 0u, nz_pages = 0u;
    uint32_t first_nz = UINT32_MAX, last_nz = UINT32_MAX, hash = 2166136261u;
    if (d->rx_va && !(par_rx0 & 1u) && (par_rx0 & Z50II_CAVE_PA_MASK) == d->rw_va) flags |= 1u;
    if (d->rx_va && !(par_rx1 & 1u) &&
        (par_rx1 & Z50II_CAVE_PA_MASK) == d->rw_va + ((uint64_t)d->pages - 1u) * Z50II_CAVE_PAGE_BYTES) flags |= 2u;
    for (uint32_t pg = 0u; pg < d->pages; ++pg) {
        uint64_t va = d->rw_va + (uint64_t)pg * Z50II_CAVE_PAGE_BYTES;
        uint64_t pr = cam_at_s1e1r(va), pw = cam_at_s1e1w(va);
        if ((pr & 1u) || (pw & 1u)) continue;
        if ((uint32_t)(pr >> 56) != Z50II_CAVE_MAIR_WB || (pr & Z50II_CAVE_PA_MASK) != va) continue;
        ++mapped_rw;
        const volatile uint64_t *p = (const volatile uint64_t *)(uintptr_t)va;
        uint32_t page_nz = 0u;
        for (uint32_t w = 0u; w < (Z50II_CAVE_PAGE_BYTES / 8u); ++w) {
            uint64_t v = p[w];
            hash ^= (uint32_t)v; hash *= 16777619u;
            hash ^= (uint32_t)(v >> 32); hash *= 16777619u;
            if (v != 0u) {
                uint32_t off = pg * (uint32_t)Z50II_CAVE_PAGE_BYTES + w * 8u;
                if (first_nz == UINT32_MAX) first_nz = off;
                last_nz = off;
                page_nz = 1u;
            }
        }
        nz_pages += page_nz;
    }
    if (mapped_rw == d->pages) flags |= 4u;
    if (mapped_rw == d->pages && nz_pages == 0u) flags |= 8u;
    cam_put64(rec + 0u, d->rx_va); cam_put64(rec + 8u, d->rw_va);
    cam_put32(rec + 16u, d->pages); cam_put32(rec + 20u, flags);
    cam_put64(rec + 24u, par_rx0); cam_put64(rec + 32u, par_rw0);
    cam_put32(rec + 40u, mapped_rw); cam_put32(rec + 44u, nz_pages);
    cam_put32(rec + 48u, first_nz); cam_put32(rec + 52u, last_nz);
    cam_put32(rec + 56u, hash); cam_put32(rec + 60u, (uint32_t)par_rww);
}
#endif
static uint32_t cam_cave_probe(void *ctx, uint8_t *out, uint32_t out_cap, uint32_t *out_count) {
    (void)ctx;
    uint32_t need = Z50II_CAVE_COUNT * FX_Z502_FDBG_CAVE_RECORD;
    if (!out || !out_count || out_cap < need) return 0u;
    memset(out, 0, need);
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    static const Z50iiCaveDesc descs[Z50II_CAVE_COUNT] = Z50II_CAVE_DESCS;
    for (uint32_t i = 0u; i < Z50II_CAVE_COUNT; ++i)
        cam_probe_one_cave(&descs[i], out + i * FX_Z502_FDBG_CAVE_RECORD);
#endif
    *out_count = Z50II_CAVE_COUNT;
    return need;
}
static void cam_cave_stat(void *ctx, uint32_t out[8]) {
    (void)ctx;
    FxPortCaveStat st;
    fx_port_cave_stat(&st);
    out[0] = st.ready; out[1] = st.total_bytes; out[2] = st.free_bytes; out[3] = st.largest_bytes;
    out[4] = st.used_bytes; out[5] = st.peak_used; out[6] = st.active_blocks; out[7] = st.alloc_total;
}
static void cam_fill_io(Z502FdbgIO *io) {
    *io = (Z502FdbgIO){
        cam_open, cam_read, cam_write, cam_close, cam_unlink, cam_rename,
        cam_dir_open, cam_dir_next, cam_dir_close, cam_drive, cam_dev_mode,
        cam_mounted, cam_payload_limit, cam_hot_req, cam_hot_stat, cam_hot_lst,
        cam_mkdir, cam_pool_stat, cam_cave_probe, cam_cave_stat,
    };
}

static void *fdbg_alloc_buf(uint32_t n) {
    void *p = fx_port_cave_alloc(n);
    return p ? p : fx_port_allocate(n);
}
static void fdbg_free_buf(void *p) {
    if (p && !fx_port_cave_free(p)) fx_port_release(p);
}

void fx_z502_fdbg_maybe_attach_buffers(FxPortState *s) {
    Z502FdbgState *fdbg = fx_z502_fdbg_state(s);
    if (!fdbg || fdbg->ext_attached || fdbg->ext_oom) return;
    FxPtp *ptp = fx_port_core_ptp(s);
    if (!ptp) return;
    uint32_t fl = FX_PTP_HEADER + FX_Z502_PTP_EXT_PAYLOAD;
    uint8_t *req = fdbg_alloc_buf(fl);
    uint8_t *res = fdbg_alloc_buf(fl);
    uint8_t *cmp = fdbg_alloc_buf(fl);
    if (!req || !res || !cmp) {
        fdbg_free_buf(req); fdbg_free_buf(res); fdbg_free_buf(cmp);
        fdbg->ext_oom = 1u;
        return;
    }
    if (fx_ptp_attach_buffers(ptp, req, res, cmp, FX_Z502_PTP_EXT_PAYLOAD) == FX_PTP_OK) {
        fdbg->ext_attached = 1u;
    } else {
        fdbg_free_buf(req); fdbg_free_buf(res); fdbg_free_buf(cmp);
    }
}

uint32_t fx_z502_fdbg_ptp_backend(FxPortState *s, uint16_t op, const uint8_t *in,
                                  uint32_t bytes, uint8_t *out, uint32_t *count,
                                  int *handled) {
    if (op != FX_Z502_PTP_FDBG) return FX_PTP_UNSUPPORTED;
    *handled = 1;
    Z502FdbgState *fdbg = fx_z502_fdbg_state(s);
    if (!fdbg) return FX_PTP_CLOSED;
    Z502FdbgIO io;
    cam_fill_io(&io);
    return z502_fdbg_handle(fdbg, &io, s, in, bytes, out, *count, count);
}

void fx_z502_fdbg_on_tick(FxPortState *s, uint64_t session, uint32_t generation, int enabled) {
    Z502FdbgState *fdbg = fx_z502_fdbg_state(s);
    if (!fdbg) return;
    Z502FdbgIO io;
    cam_fill_io(&io);
    z502_fdbg_tick(fdbg, &io, s, session, generation, enabled);
}

void fx_z502_fdbg_on_revoke(FxPortState *s) {
    Z502FdbgState *fdbg = fx_z502_fdbg_state(s);
    if (fdbg && (fdbg->rd_active || fdbg->wr_active)) z502_fdbg_request_abort(fdbg);
}

int fx_z502_fdbg_quiesced(FxPortState *s) {
    Z502FdbgState *fdbg = fx_z502_fdbg_state(s);
    if (!fdbg) return 1;
    return !fdbg->rd_active && !fdbg->wr_active;
}
#endif
