/* camera.af.models v2 for the Nikon Z50II C1.03 Port: hardware hooks and stock ROM slot descriptors. */
#include "services.h"
#include "firmware.h"
#include "ms_addrs.h"
#include "af_models.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

#if defined(__aarch64__) && defined(FX_FREESTANDING)
#include "../../common/port_card_dma.h"
#include "../../common/port_cave_pool.h"
#include "port_state.h"
#include "fenestra_port_card_shim.h"
#else
void fx_test_afm_flush(uint64_t at, uint64_t bytes);
void *fx_test_afm_alloc(uint32_t bytes);
void fx_test_afm_free(void *p);
int32_t fx_test_afm_open(const char *path, uint32_t flags, uint32_t attr);
uint32_t fx_test_afm_read(int32_t fd, void *dst, uint32_t bytes, uint32_t *done);
uint32_t fx_test_afm_close(int32_t fd);
int32_t fx_test_afm_dir_open(const char *path);
int fx_test_afm_dir_next(int32_t fd, FxAfModelsDirent *out);
void fx_test_afm_dir_close(int32_t fd);
int fx_test_afm_trylock(void);
void fx_test_afm_unlock(void);
int fx_test_afm_busy(void);
#endif

#if defined(__aarch64__) && defined(FX_FREESTANDING)
typedef void *(*FxAfmHeapAlloc)(uint32_t bytes, uint32_t pool);
typedef void (*FxAfmHeapFree)(void *p);
typedef uint32_t (*FxAfmHeapStat)(uint32_t pool);
typedef int32_t (*FxAfmLockTry)(const volatile uint32_t *handle, int32_t timeout);
typedef void (*FxAfmLockRelease)(const volatile uint32_t *handle);

static uint32_t le32_at(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t dev_ticks(void) { return fw_ticks(); }
static uint64_t dev_rate(void) { return fw_rate(); }
static const volatile uint8_t *dev_view(uint64_t at, uint64_t bytes) { return fw_view(at, bytes); }
static int dev_writable(uint64_t at, uint64_t bytes) { return fw_writable(at, bytes); }
static void dev_flush(uint64_t at, uint64_t bytes) { fw_flush(at, bytes); }
static void *dev_alloc(uint32_t bytes)
{
    void *cp = fx_port_cave_alloc(bytes);
    if (cp) return cp;
    static const uint32_t k_res[2] = { 0x200000u, 0x80000u };
    for (uint32_t pool = 0u; pool < 2u; ++pool) {
        const uint32_t largest = ((FxAfmHeapStat)(uintptr_t)Z502_AFM_HEAP_LARGEST_FN)(pool);
        if (largest < k_res[pool] || largest - k_res[pool] < bytes) continue;
        void *p = ((FxAfmHeapAlloc)(uintptr_t)Z502_AFM_HEAP_ALLOC_FN)(bytes, pool);
        if (p) return p;
    }
    return 0;
}
static void dev_free(void *p)
{
    if (p && !fx_port_cave_free(p)) ((FxAfmHeapFree)(uintptr_t)Z502_AFM_HEAP_FREE_FN)(p);
}
static int32_t dev_open(const char *path, uint32_t flags, uint32_t attr) { return fx_port_card_open(path, flags, attr); }
static uint32_t dev_read(int32_t fd, void *dst, uint32_t bytes, uint32_t *done)
{
    return fx_port_card_read_bounced(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn), fd, dst, bytes, done);
}
static uint32_t dev_close(int32_t fd) { return FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd); }
static int32_t dev_dir_open(const char *path)
{
    int32_t fd = -1;
    const uint32_t r = fx_port_card_dir_open(path, &fd);
    return (r == 0u && fd >= 0) ? fd : -1;
}
static int dev_dir_next(int32_t fd, FxAfModelsDirent *out)
{
    uint8_t data[0x220] __attribute__((aligned(8)));
    memset(data, 0, sizeof(data));
    const uint32_t r = fx_port_card_dir_next(fd, data);
    if (r == UINT32_C(0x80000030)) return 0;
    if (r != 0u) return -1;
    memset(out, 0, sizeof(*out));
    out->is_dir = (data[0x20e] & 0x10u) != 0u ? 1u : 0u;
    out->bytes = (uint64_t)le32_at(data + 0x218) | (uint64_t)le32_at(data + 0x21c) << 32;
    fx_port_decode_module_dirent_name(data, out->name, AF_MODELS_NAME_BYTES);
    return 1;
}
static void dev_dir_close(int32_t fd)
{
    if (fd >= 0) (void)FX_PORT_FN(FX_PORT_CARD_DIR_CLOSE, uint32_t (*)(int32_t))(fd);
}
static int dev_trylock(void)
{
    const volatile uint32_t *h = (const volatile uint32_t *)(uintptr_t)Z502_AFM_MTX;
    return ((FxAfmLockTry)(uintptr_t)Z502_AFM_LOCK_TRY_FN)(h, 0) != 0;
}
static void dev_unlock(void)
{
    const volatile uint32_t *h = (const volatile uint32_t *)(uintptr_t)Z502_AFM_MTX;
    ((FxAfmLockRelease)(uintptr_t)Z502_AFM_LOCK_UNLOCK_FN)(h);
}
static int dev_busy(void) { return 0; }
static char dev_drive(void) { return fx_port_active_drive(); }

static const FxAfModelsOps k_ops = {
    .ticks = dev_ticks, .rate = dev_rate, .view = dev_view, .writable = dev_writable, .flush = dev_flush,
    .stage_alloc = dev_alloc, .stage_free = dev_free, .card_open = dev_open, .card_read = dev_read,
    .card_close = dev_close, .dir_open = dev_dir_open, .dir_next = dev_dir_next, .dir_close = dev_dir_close,
    .lock_try = dev_trylock, .lock_release = dev_unlock, .busy = dev_busy, .drive = dev_drive
};
#else
static uint64_t host_ticks(void) { return fw_ticks(); }
static uint64_t host_rate(void) { return fw_rate(); }
static const volatile uint8_t *host_view(uint64_t at, uint64_t bytes) { return fw_view(at, bytes); }
static int host_writable(uint64_t at, uint64_t bytes) { return fw_writable(at, bytes); }
static void host_flush(uint64_t at, uint64_t bytes) { fx_test_afm_flush(at, bytes); }
static void *host_alloc(uint32_t bytes) { return fx_test_afm_alloc(bytes); }
static void host_free(void *p) { fx_test_afm_free(p); }
static int32_t host_open(const char *path, uint32_t flags, uint32_t attr) { return fx_test_afm_open(path, flags, attr); }
static uint32_t host_read(int32_t fd, void *dst, uint32_t bytes, uint32_t *done)
{
    return fx_test_afm_read(fd, dst, bytes, done);
}
static uint32_t host_close(int32_t fd) { return fx_test_afm_close(fd); }
static int32_t host_dir_open(const char *path) { return fx_test_afm_dir_open(path); }
static int host_dir_next(int32_t fd, FxAfModelsDirent *out) { return fx_test_afm_dir_next(fd, out); }
static void host_dir_close(int32_t fd) { fx_test_afm_dir_close(fd); }
static int host_trylock(void) { return fx_test_afm_trylock(); }
static void host_unlock(void) { fx_test_afm_unlock(); }
static int host_busy(void) { return fx_test_afm_busy(); }
static char host_drive(void) { return 'A'; }

static const FxAfModelsOps k_ops = {
    .ticks = host_ticks, .rate = host_rate, .view = host_view, .writable = host_writable, .flush = host_flush,
    .stage_alloc = host_alloc, .stage_free = host_free, .card_open = host_open, .card_read = host_read,
    .card_close = host_close, .dir_open = host_dir_open, .dir_next = host_dir_next, .dir_close = host_dir_close,
    .lock_try = host_trylock, .lock_release = host_unlock, .busy = host_busy, .drive = host_drive
};
#endif

static const char *const k_dirs[Z502_AFM_DIR_COUNT] = { Z502_AFM_DIR_0, Z502_AFM_DIR_1 };

#define AFM_STOCK_ENTRY(n) { \
    .slot = Z502_AFM_STOCK_##n##_SLOT, .model_id = Z502_AFM_STOCK_##n##_MODEL_ID, \
    .rom_va = Z502_AFM_STOCK_##n##_ROM_VA, .hoff = Z502_AFM_STOCK_##n##_HOFF, \
    .plen = Z502_AFM_STOCK_##n##_PLEN, .crc = Z502_AFM_STOCK_##n##_CRC, \
    .cmd_head = { Z502_AFM_STOCK_##n##_CMD0, Z502_AFM_STOCK_##n##_CMD1, Z502_AFM_STOCK_##n##_CMD2, \
                  Z502_AFM_STOCK_##n##_CMD3 } }

static const FxAfModelsStock k_stock[Z502_AFM_STOCK_COUNT] = {
    AFM_STOCK_ENTRY(0), AFM_STOCK_ENTRY(1), AFM_STOCK_ENTRY(2), AFM_STOCK_ENTRY(3), AFM_STOCK_ENTRY(4)
};

static const FxAfModelsConfig k_cfg = {
    .ops = &k_ops,
    .pool_ptr_va = Z502_AFM_POOL_PTR, .desc_ptr_va = Z502_AFM_DESC_PTR,
    .load_cnt_va = Z502_AFM_LOAD_CNT, .mtx_va = Z502_AFM_MTX,
    .pool_bytes = Z502_AFM_POOL_BYTES, .pool_lo = Z502_AFM_POOL_LO, .pool_hi = Z502_AFM_POOL_HI,
    .min_load = Z502_AFM_MIN_LOAD, .desc_bytes = Z502_AFM_DESC_BYTES,
    .desc_ent_tbl = Z502_AFM_DESC_ENT_TBL, .desc_pcnnp_off = Z502_AFM_DESC_PCNNP_OFF,
    .desc_ent_cnt = Z502_AFM_DESC_ENT_CNT, .desc_layout_end = Z502_AFM_DESC_LAYOUT_END,
    .min_entries = Z502_AFM_MIN_ENTRIES, .max_entries = Z502_AFM_MAX_ENTRIES,
    .entry_bytes = Z502_AFM_ENTRY_BYTES, .entry_id_off = Z502_AFM_ENTRY_ID_OFF,
    .entry_sub_off = Z502_AFM_ENTRY_SUB_OFF, .entry_rel_off = Z502_AFM_ENTRY_REL_OFF,
    .entry_span_off = Z502_AFM_ENTRY_SPAN_OFF,
    .chunk_bytes = Z502_AFM_CHUNK, .readback_chunk = Z502_AFM_READBACK_CHUNK, .flush_chunk = Z502_AFM_FLUSH_CHUNK,
    .lock_timeout_ms = Z502_AFM_LOCK_TIMEOUT_MS, .busy_timeout_ms = Z502_AFM_BUSY_TIMEOUT_MS,
    .stock = k_stock, .stock_count = (uint32_t)(sizeof(k_stock) / sizeof(k_stock[0])),
    .dirs = k_dirs, .dir_count = (uint32_t)(sizeof(k_dirs) / sizeof(k_dirs[0]))
};

extern FxResult fx_port_task_delay_ticks(uint32_t ticks);

/* The engine keeps one state for everybody: the loader tick reads the card into its buffer, while a module worker's
 * request, a detach or the shutdown task may drop that buffer and close the file. s_busy lets one of them in at a
 * time. The tick never waits. The others sleep between tries, because the holder may have a lower priority. */
enum { AFM_WAIT_TICKS = 500 };
static _Atomic uint32_t s_busy, s_stop_pending;
static int s_ready;

static int afm_enter(uint32_t ticks)
{
    for (uint32_t waited = 0u;; ++waited) {
        uint32_t expected = 0u;
        if (atomic_compare_exchange_strong_explicit(&s_busy, &expected, 1u, memory_order_acquire,
                                                    memory_order_relaxed)) break;
        if (waited >= ticks) return 0;
        (void)fx_port_task_delay_ticks(1u);
    }
    if (!s_ready) {
        s_ready = 1;
        fx_af_models_init(&k_cfg);
    }
    /* a stop that could not get in: whoever comes next finishes it first */
    if (atomic_exchange_explicit(&s_stop_pending, 0u, memory_order_acq_rel)) fx_af_models_stop();
    return 1;
}

static void afm_leave(void) {
    while (atomic_exchange_explicit(&s_stop_pending, 0u, memory_order_acq_rel))
        fx_af_models_stop();
    atomic_store_explicit(&s_busy, 0u, memory_order_release);
}

static FxResult af_models_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a)
{
    if (!afm_enter(AFM_WAIT_TICKS)) return FX_BUSY;
    const FxResult r = fx_af_models_call(owner, op, q, a);
    afm_leave();
    return r;
}

static void af_models_stop(void)
{
    if (!afm_enter(AFM_WAIT_TICKS)) {
        atomic_store_explicit(&s_stop_pending, 1u, memory_order_release);
        return;
    }
    fx_af_models_stop();
    afm_leave();
}

const FxZ63ModuleService fx_z502_af_models_service = {.call = af_models_call, .stop = af_models_stop};

void fx_z502_af_models_tick(void)
{
    if (!afm_enter(0u)) return;
    fx_af_models_tick();
    afm_leave();
}
