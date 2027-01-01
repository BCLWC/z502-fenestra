/* camera.motion.gyro v1 on Nikon Z50II C1.03: ICM-42605 200 Hz gyroscope capture,
 * auto zero-drift calibration, .gcsv sidecar writer, and non-blocking GyroflowProtobuf embed.
 *
 * Fixes vs z502patch:
 *   - Saves & restores stock PWR_MGMT0 (0x4E) and GYRO_CONFIG0 (0x4F) on stop/detach/shutdown.
 *   - Disciplined monotonic sample timestamps (zero 41 ns clumping jitter).
 *   - Non-blocking chunked post-stop .MOV/.MP4 embedding (24 frames/tick).
 *   - Back-to-back clip race handling + MOVIE_REC_STATE stop fallback.
 *   - Zero .data; lazy context allocation guarded by PORT_MEMORY_RESERVE. */
#include "gyro_internal.h"
#include "firmware.h"
#include "port_module_memory.h"
#include <stdatomic.h>

extern void *fx_port_allocate(uint32_t bytes);
extern void module_memory_pool(uint32_t *free_bytes, uint32_t *largest);

typedef struct {
    uint32_t flags;
    uint16_t addr;
    uint16_t pad;
    const uint8_t *tx;
    uint8_t *rx;
    uint32_t tx_len;
    uint32_t rx_len;
} GyroI2cReq;

static _Atomic uint32_t s_mode;
static _Atomic uint32_t s_orient;
static _Atomic uint32_t s_lock;
static _Atomic uint32_t s_stop_req;
static _Atomic(GyroCtx *) s_ctx;

#if defined(__aarch64__) && defined(FX_FREESTANDING)
#define GYRO_CALL_IMU_STOCK() ((uint64_t (*)(void))(uintptr_t)Z502_GYRO_IMU_STOCK_READ)()
#define GYRO_CALL_IMU_WR(r, p, n) ((int32_t (*)(uint8_t, const uint8_t *, uint32_t))(uintptr_t)Z502_GYRO_IMU_WRITE_REG)((r), (p), (n))
#define GYRO_CALL_I2C_LOCK(h) ((int32_t (*)(uint32_t))(uintptr_t)Z502_GYRO_I2C_LOCK)(h)
#define GYRO_CALL_I2C_XFER(h, q) ((int32_t (*)(uint32_t, void *))(uintptr_t)Z502_GYRO_I2C_XFER)((h), (q))
#define GYRO_CALL_I2C_UNLOCK(h) ((int32_t (*)(uint32_t))(uintptr_t)Z502_GYRO_I2C_UNLOCK)(h)
#define GYRO_CALL_FILE_DISP(q) ((int32_t (*)(void *))(uintptr_t)Z502_GYRO_FILE_DISPATCH)(q)
#define GYRO_CALL_CREAT(p, a) ((int32_t (*)(const char *, uint32_t))(uintptr_t)Z502_GYRO_CARD_CREAT)((p), (a))
#define GYRO_CALL_TKHD(a) ((uint64_t (*)(void *))(uintptr_t)Z502_GYRO_TKHD_WRITER)(a)
#define GYRO_IMU_HANDLE() FW_AT(uint32_t, Z502_GYRO_IMU_I2C_HANDLE)
#define GYRO_IMU_IS_ICM() FW_AT(uint8_t, Z502_GYRO_IMU_IS_ICM)
#define GYRO_MOVIE_REC()  FW_AT(uint32_t, Z502_GYRO_MOVIE_REC_STATE)
#define GYRO_MASTER_ON()  fx_z63_service_master_allowed()
int32_t gyro_card_open(const char *p, uint32_t f, uint32_t m) {
    return ((int32_t (*)(const char *, uint32_t, uint32_t))(uintptr_t)Z502_GYRO_CARD_OPEN)(p, f, m);
}
int32_t gyro_card_read(int32_t fd, void *d, uint32_t n, uint32_t *a) {
    return ((int32_t (*)(int32_t, void *, uint32_t, uint32_t *))(uintptr_t)Z502_GYRO_CARD_READ)(fd, d, n, a);
}
int32_t gyro_card_write(int32_t fd, const void *s, uint32_t n, uint32_t *a) {
    return ((int32_t (*)(int32_t, const void *, uint32_t, uint32_t *, void *))(uintptr_t)Z502_GYRO_CARD_WRITE)(fd, s, n, a, 0);
}
int32_t gyro_card_seek64(int32_t fd, int64_t o, uint32_t w, int64_t *pos) {
    return ((int32_t (*)(int32_t, int64_t, uint32_t, int64_t *))(uintptr_t)Z502_GYRO_CARD_SEEK64)(fd, o, w, pos);
}
int32_t gyro_card_close(int32_t fd) {
    return ((int32_t (*)(int32_t))(uintptr_t)Z502_GYRO_CARD_CLOSE)(fd);
}
int32_t gyro_card_unlink(const char *p) {
    return ((int32_t (*)(const char *))(uintptr_t)Z502_GYRO_CARD_UNLINK)(p);
}
static uint64_t g_ticks(void) { return fw_ticks(); }
static uint64_t g_rate(void)  { return fw_rate(); }
static void *g_alloc(uint32_t bytes) {
    uint32_t left = 0u, largest = 0u;
    module_memory_pool(&left, &largest);
    if (left < PORT_MEMORY_RESERVE || left - PORT_MEMORY_RESERVE < bytes ||
        largest < PORT_MEMORY_RESERVE_PIECE || largest - PORT_MEMORY_RESERVE_PIECE < bytes)
        return 0;
    return fx_port_allocate(bytes);
}
static uint32_t g_ready(void) {
    if (!fw_view(Z502_GYRO_IMU_SITE, 4u) || !fw_view(Z502_GYRO_OPEN_SITE, 4u) ||
        !fw_view(Z502_GYRO_CREAT_SITE, 4u) || !fw_view(Z502_GYRO_STOP_SITE, 4u))
        return 0u;
    if (fw_route(Z502_GYRO_IMU_SITE, Z502_GYRO_IMU_STOCK) != 0u ||
        fw_route(Z502_GYRO_OPEN_SITE, Z502_GYRO_OPEN_STOCK) != 0u ||
        fw_route(Z502_GYRO_CREAT_SITE, Z502_GYRO_CREAT_STOCK) != 0u ||
        fw_route(Z502_GYRO_STOP_SITE, Z502_GYRO_STOP_STOCK) != 0u)
        return 0u;
    return fw_view(Z502_GYRO_IMU_I2C_HANDLE, 4u) && fw_view(Z502_GYRO_IMU_IS_ICM, 1u) &&
           fw_view(Z502_GYRO_MOVIE_REC_STATE, 4u) ? 1u : 0u;
}
#else
static GyroHostHooks s_hk;
void fx_z502_gyro_set_host_hooks(const GyroHostHooks *h) { s_hk = *h; }
void fx_z502_gyro_reset_host(void) {
    atomic_store(&s_mode, 0u); atomic_store(&s_orient, 0u);
    atomic_store(&s_lock, 0u); atomic_store(&s_stop_req, 0u);
    atomic_store(&s_ctx, (GyroCtx *)0);
}
#define GYRO_CALL_IMU_STOCK() (s_hk.imu_stock_read ? s_hk.imu_stock_read() : 0ull)
#define GYRO_CALL_IMU_WR(r, p, n) (s_hk.imu_write_reg ? s_hk.imu_write_reg((r), (p), (n)) : 0)
#define GYRO_CALL_I2C_LOCK(h) (s_hk.i2c_lock ? s_hk.i2c_lock(h) : -1)
#define GYRO_CALL_I2C_XFER(h, q) (s_hk.i2c_xfer ? s_hk.i2c_xfer((h), (q)) : -1)
#define GYRO_CALL_I2C_UNLOCK(h) (s_hk.i2c_unlock ? s_hk.i2c_unlock(h) : 0)
#define GYRO_CALL_FILE_DISP(q) (s_hk.file_dispatch ? s_hk.file_dispatch(q) : -1)
#define GYRO_CALL_CREAT(p, a) (s_hk.card_creat ? s_hk.card_creat((p), (a)) : -1)
#define GYRO_CALL_TKHD(a) (s_hk.tkhd_writer ? s_hk.tkhd_writer(a) : 0ull)
#define GYRO_IMU_HANDLE() (s_hk.imu_handle ? *s_hk.imu_handle : 0u)
#define GYRO_IMU_IS_ICM() (s_hk.imu_is_icm ? *s_hk.imu_is_icm : 0u)
#define GYRO_MOVIE_REC()  (s_hk.movie_rec_state ? *s_hk.movie_rec_state : 0u)
#define GYRO_MASTER_ON()  (s_hk.master_on)
int32_t gyro_card_open(const char *p, uint32_t f, uint32_t m) { return s_hk.card_open ? s_hk.card_open(p, f, m) : -1; }
int32_t gyro_card_read(int32_t fd, void *d, uint32_t n, uint32_t *a) { return s_hk.card_read ? s_hk.card_read(fd, d, n, a) : -1; }
int32_t gyro_card_write(int32_t fd, const void *s, uint32_t n, uint32_t *a) { return s_hk.card_write ? s_hk.card_write(fd, s, n, a, 0) : -1; }
int32_t gyro_card_seek64(int32_t fd, int64_t o, uint32_t w, int64_t *pos) { return s_hk.card_seek64 ? s_hk.card_seek64(fd, o, w, pos) : 0; }
int32_t gyro_card_close(int32_t fd) { return s_hk.card_close ? s_hk.card_close(fd) : 0; }
int32_t gyro_card_unlink(const char *p) { return s_hk.card_unlink ? s_hk.card_unlink(p) : 0; }
static uint64_t g_ticks(void) { return s_hk.ticks ? s_hk.ticks() : 0ull; }
static uint64_t g_rate(void)  { return s_hk.rate ? s_hk.rate() : 24000000ull; }
static void *g_alloc(uint32_t bytes) { return s_hk.alloc ? s_hk.alloc(bytes) : 0; }
static uint32_t g_ready(void) { return s_hk.ready ? 1u : 0u; }
#endif

static int g_try_lock(void) {
    uint32_t e = 0u;
    return atomic_compare_exchange_strong_explicit(&s_lock, &e, 1u,
        memory_order_acquire, memory_order_relaxed);
}
static void g_unlock(void) { atomic_store_explicit(&s_lock, 0u, memory_order_release); }

static GyroCtx *g_ensure_ctx(void) {
    GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    if (ctx) return ctx;
    void *raw = g_alloc((uint32_t)(sizeof(GyroCtx) + 64u));
    if (!raw) return 0;
    uintptr_t al = ((uintptr_t)raw + 63u) & ~(uintptr_t)63u;
    ctx = (GyroCtx *)al;
    uint8_t *z = (uint8_t *)ctx;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(GyroCtx); i++) z[i] = 0u;
    ctx->gcsv_fd = -1; ctx->gyr_fd = -1;
    ctx->emb.mov_fd = -1; ctx->emb.gyr_fd = -1;
    ctx->freq_hz = g_rate();
    ctx->step_ticks = ctx->freq_hz / 200ull;
    if (!ctx->step_ticks) ctx->step_ticks = 120000ull;
    GyroCtx *exp = 0;
    if (!atomic_compare_exchange_strong_explicit(&s_ctx, &exp, ctx,
            memory_order_acq_rel, memory_order_acquire))
        return exp;
    return ctx;
}

/* ---- ICM-42605 I2C helpers (save/restore exact stock regs) ---- */

static int icm_wr(uint8_t reg, uint8_t val) { return GYRO_CALL_IMU_WR(reg, &val, 1u) != 0; }

static int icm_rd(uint8_t reg, uint8_t *dst, uint32_t len) {
    uint32_t h = GYRO_IMU_HANDLE();
    if (GYRO_CALL_I2C_LOCK(h) != 0) return 0;
    GyroI2cReq req = {1u, ICM_I2C_ADDR, 0u, &reg, dst, 1u, len};
    int32_t rc = GYRO_CALL_I2C_XFER(h, &req);
    (void)GYRO_CALL_I2C_UNLOCK(h);
    return rc == 0;
}

static int icm_start(GyroCtx *ctx) {
    if (!icm_wr(ICM_REG_BANK_SEL, 0x00u)) return 0;
    uint8_t intf0 = ICM_DEF_INTF_CFG0, pwr = ICM_DEF_PWR_MGMT0, gcfg = ICM_DEF_GYRO_CFG0;
    (void)icm_rd(ICM_REG_INTF_CFG0, &intf0, 1u);
    if (!ctx->saved_valid) {
        (void)icm_rd(ICM_REG_PWR_MGMT0, &pwr, 1u);
        (void)icm_rd(ICM_REG_GYRO_CFG0, &gcfg, 1u);
        ctx->saved_pwr_mgmt0 = pwr;
        ctx->saved_gyro_cfg0 = gcfg;
        ctx->saved_valid = 1u;
    } else {
        pwr = ctx->saved_pwr_mgmt0;
    }
    ctx->intf_cfg0 = intf0;
    if (!icm_wr(ICM_REG_GYRO_CFG0, ICM_GYRO_200HZ_500DPS) ||
        !icm_wr(ICM_REG_FIFO_CONFIG, 0x40u) ||
        !icm_wr(ICM_REG_FIFO_CFG1, 0x02u) ||
        !icm_wr(ICM_REG_PWR_MGMT0, (uint8_t)((pwr & 0xF3u) | 0x0Cu)))
        return 0;
    (void)icm_wr(ICM_REG_SIG_RESET, 0x02u);
    ctx->warmup_rem = GYRO_WARMUP_SKIP;
    return 1;
}

static void icm_stop(GyroCtx *ctx) {
    uint8_t pwr = ctx->saved_valid ? ctx->saved_pwr_mgmt0 : ICM_DEF_PWR_MGMT0;
    uint8_t gcfg = ctx->saved_valid ? ctx->saved_gyro_cfg0 : ICM_DEF_GYRO_CFG0;
    (void)icm_wr(ICM_REG_BANK_SEL, 0x00u);
    (void)icm_wr(ICM_REG_FIFO_CONFIG, 0x00u);
    (void)icm_wr(ICM_REG_FIFO_CFG1, 0x00u);
    (void)icm_wr(ICM_REG_PWR_MGMT0, pwr);
    (void)icm_wr(ICM_REG_GYRO_CFG0, gcfg);
    (void)icm_wr(ICM_REG_SIG_RESET, 0x02u);
    ctx->saved_valid = 0u;
}

static void icm_drain(GyroCtx *ctx) {
    uint8_t cb[2];
    if (!icm_rd(ICM_REG_FIFO_COUNTH, cb, 2u)) return;
    uint8_t intf0 = ctx->intf_cfg0;
    uint32_t rc = (intf0 & 0x20u) ? (((uint32_t)cb[0] << 8) | cb[1]) : (((uint32_t)cb[1] << 8) | cb[0]);
    uint32_t pkts = (intf0 & 0x40u) ? rc : (rc >> 3);
    if (!pkts) return;
    if (pkts > GYRO_MAX_PKTS_POLL) pkts = GYRO_MAX_PKTS_POLL;

    uint64_t now = g_ticks(), step = ctx->step_ticks;
    int64_t max_corr = (int64_t)(step >> 6);
    if (max_corr < 1) max_corr = 1;
    int data_be = ((intf0 & 0x10u) != 0u);
    uint32_t done = 0u;
    uint8_t raw[16];
    while (done < pkts) {
        uint32_t batch = ((pkts - done) >= 2u) ? 2u : 1u;
        if (!icm_rd(ICM_REG_FIFO_DATA, raw, batch * 8u)) break;
        int desync = 0;
        for (uint32_t i = 0u; i < batch; i++) {
            const uint8_t *p = &raw[i * 8u];
            if ((p[0] & 0xFCu) != 0x20u) {
                ctx->desyncs++;
                (void)icm_wr(ICM_REG_SIG_RESET, 0x02u);
                desync = 1; break;
            }
            if (ctx->warmup_rem > 0u) { ctx->warmup_rem--; continue; }
            int16_t gx = data_be ? (int16_t)(((uint16_t)p[1] << 8) | p[2]) : (int16_t)(((uint16_t)p[2] << 8) | p[1]);
            int16_t gy = data_be ? (int16_t)(((uint16_t)p[3] << 8) | p[4]) : (int16_t)(((uint16_t)p[4] << 8) | p[3]);
            int16_t gz = data_be ? (int16_t)(((uint16_t)p[5] << 8) | p[6]) : (int16_t)(((uint16_t)p[6] << 8) | p[5]);
            uint32_t rem = pkts - 1u - (done + i);
            uint64_t target = (now > (uint64_t)rem * step) ? (now - (uint64_t)rem * step) : 0ull;
            uint64_t ts;
            if (ctx->last_ticks == 0ull) {
                ts = target ? target : now;
                ctx->t0_ticks = ts;
            } else {
                uint64_t nom = ctx->last_ticks + step;
                int64_t err = (int64_t)(target - nom);
                if (err > max_corr) err = max_corr;
                if (err < -max_corr) err = -max_corr;
                ts = (uint64_t)((int64_t)nom + err);
            }
            ctx->last_ticks = ts;
            ctx->sample_idx++;
            uint32_t h = atomic_load_explicit(&ctx->head, memory_order_relaxed);
            uint32_t t = atomic_load_explicit(&ctx->tail, memory_order_acquire);
            if ((h - t) >= GYRO_RING_CAP) {
                ctx->dropped++;
            } else {
                GyroSample *sl = &ctx->ring[h & GYRO_RING_MASK];
                sl->t_ticks = ts; sl->gx = gx; sl->gy = gy; sl->gz = gz; sl->pad = 0u;
                atomic_store_explicit(&ctx->head, h + 1u, memory_order_release);
            }
        }
        if (desync) break;
        done += batch;
    }
}

static void arm_clip(GyroCtx *ctx, const char *path, uint32_t len, int kind, uint32_t mode, uint32_t orient) {
    uint32_t blen = len - 4u;
    gyro_build_path_ext(ctx->gcsv_path, path, blen, ".gcsv");
    gyro_build_path_ext(ctx->gyr_path, path, blen, ".gyr");
    gyro_build_path_ext(ctx->mov_path, path, blen, (kind == 1) ? ".MOV" : ".MP4");
    ctx->clip_mode = mode; ctx->clip_orient = orient;
    atomic_store_explicit(&ctx->head, 0u, memory_order_relaxed);
    atomic_store_explicit(&ctx->tail, 0u, memory_order_relaxed);
    ctx->gcsv_fd = -1; ctx->gyr_fd = -1;
    ctx->header_written = 0u; ctx->samples_written = 0u; ctx->gyr_samples = 0u;
    ctx->dropped = 0u; ctx->desyncs = 0u;
    ctx->stop_wait_ticks = 0u; ctx->mov_wait_ticks = 0u; ctx->rec_idle_ticks = 0u;
    ctx->seen_rec_high = 0u; ctx->t0_ticks = 0ull; ctx->last_ticks = 0ull; ctx->sample_idx = 0ull;
    ctx->clip_bias_locked = 0u; ctx->cal_n = 0u; ctx->cal_wins = 0u;
    ctx->cal_have_best = 0u; ctx->cal_best_var = 0;
    for (int a = 0; a < 3; a++) {
        ctx->clip_bias_mdps[a] = 0; ctx->clip_bias_lsb[a] = 0;
        ctx->cal_sum[a] = 0; ctx->cal_sq[a] = 0; ctx->cal_best_mdps[a] = 0;
    }
    ctx->gcsv_defer_n = 0u; ctx->gcsv_defer_done = 0u;
    atomic_store_explicit(&ctx->state, FX_Z502_GYRO_ST_ARMED, memory_order_release);
}

/* ---- Direct-BL hook wrappers ---- */

int32_t fx_z502_gyro_file_open(void *req) {
    int32_t fd = GYRO_CALL_FILE_DISP(req);
    uint32_t mode = atomic_load_explicit(&s_mode, memory_order_relaxed);
    if (fd < 0 || mode == FX_Z502_GYRO_OFF || !GYRO_MASTER_ON()) return fd;
    const uint8_t *r = (const uint8_t *)req;
    uint32_t cmd = *(const uint32_t *)(r + 0x10Cu);
    uint32_t flags = *(const uint32_t *)(r + 0x28u);
    const char *path = *(const char *const *)(r + 0x20u);
    if (!((cmd == 4u && flags != 0u && flags != 2u) || cmd == 12u) || !path) return fd;
    uint32_t len = 0u;
    int kind = gyro_classify_movie_path(path, &len);
    if (!kind) return fd;
    GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    if (!ctx || !g_try_lock()) return fd;
    uint32_t orient = atomic_load_explicit(&s_orient, memory_order_relaxed);
    uint32_t st = atomic_load_explicit(&ctx->state, memory_order_acquire);
    if (st == FX_Z502_GYRO_ST_IDLE) {
        arm_clip(ctx, path, len, kind, mode, orient);
    } else if (st == FX_Z502_GYRO_ST_WAIT_MOV) {
        gyro_copy_str(ctx->stale_gyr_path, ctx->gyr_path, GYRO_PATH_MAX);
        ctx->stale_gyr_unlink = 1u;
        arm_clip(ctx, path, len, kind, mode, orient);
    } else if (st == FX_Z502_GYRO_ST_EMBEDDING) {
        gyro_copy_str(ctx->pend_path, path, GYRO_PATH_MAX);
        ctx->pend_kind = (uint8_t)kind;
        ctx->pend_valid = 1u;
    }
    g_unlock();
    return fd;
}

uint64_t fx_z502_gyro_imu_poll(void) {
    uint64_t ret = GYRO_CALL_IMU_STOCK();
    GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    if (!ctx) return ret;
    uint32_t active = atomic_load_explicit(&ctx->imu_active, memory_order_relaxed);
    if (!GYRO_MASTER_ON() || atomic_load_explicit(&s_stop_req, memory_order_acquire)) {
        if (active) { icm_stop(ctx); atomic_store_explicit(&ctx->imu_active, 0u, memory_order_release); }
        return ret;
    }
    uint32_t st = atomic_load_explicit(&ctx->state, memory_order_acquire);
    if (st == FX_Z502_GYRO_ST_IDLE || st == FX_Z502_GYRO_ST_WAIT_MOV || st == FX_Z502_GYRO_ST_EMBEDDING) {
        if (active) { icm_stop(ctx); atomic_store_explicit(&ctx->imu_active, 0u, memory_order_release); }
        return ret;
    }
    if (GYRO_IMU_IS_ICM() != 1u) return ret;
    if (st == FX_Z502_GYRO_ST_ARMED) {
        int started = active ? 1 : icm_start(ctx);
        if (started) {
            if (active) {
                (void)icm_wr(ICM_REG_SIG_RESET, 0x02u);
                ctx->warmup_rem = GYRO_WARMUP_SKIP;
            }
            atomic_store_explicit(&ctx->imu_active, 1u, memory_order_release);
            uint32_t exp = FX_Z502_GYRO_ST_ARMED;
            if (!atomic_compare_exchange_strong_explicit(&ctx->state, &exp, FX_Z502_GYRO_ST_RECORDING,
                    memory_order_acq_rel, memory_order_acquire)) {
                /* Concurrent movie_stop or gyro_stop won the race; shut down IMU cleanly on this task. */
                icm_stop(ctx);
                atomic_store_explicit(&ctx->imu_active, 0u, memory_order_release);
            }
        }
    } else if (st == FX_Z502_GYRO_ST_RECORDING) {
        if (active) icm_drain(ctx);
    } else if (st == FX_Z502_GYRO_ST_STOPPING && active) {
        icm_drain(ctx);
        icm_stop(ctx);
        atomic_store_explicit(&ctx->imu_active, 0u, memory_order_release);
    }
    return ret;
}

uint64_t fx_z502_gyro_movie_stop(void *arg) {
    uint64_t ret = GYRO_CALL_TKHD(arg);
    GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    if (ctx) {
        uint32_t st = atomic_load_explicit(&ctx->state, memory_order_acquire);
        while (st == FX_Z502_GYRO_ST_ARMED || st == FX_Z502_GYRO_ST_RECORDING) {
            if (atomic_compare_exchange_weak_explicit(&ctx->state, &st, FX_Z502_GYRO_ST_STOPPING,
                    memory_order_acq_rel, memory_order_acquire))
                break;
        }
    }
    return ret;
}

/* ---- Periodic tick (non-blocking embed) ---- */

/* Single-task ICM I2C ownership: never call icm_stop() from tick/service stop.
 * Setting state=IDLE (+ s_stop_req=1) causes imu_poll() on the IMU task to restore
 * and release the ICM-42605 safely without racing an in-flight I2C transfer. */
static void gyro_stop_locked(GyroCtx *ctx) {
    atomic_store_explicit(&ctx->state, FX_Z502_GYRO_ST_IDLE, memory_order_release);
    if (ctx->emb.active) gyro_embed_abort(ctx);
    if (ctx->gcsv_fd >= 0) { (void)gyro_card_close(ctx->gcsv_fd); ctx->gcsv_fd = -1; }
    if (ctx->gyr_fd >= 0) { (void)gyro_card_close(ctx->gyr_fd); ctx->gyr_fd = -1; }
    ctx->pend_valid = 0u;
    ctx->stale_gyr_unlink = 0u;
    if (!atomic_load_explicit(&ctx->imu_active, memory_order_acquire))
        atomic_store_explicit(&s_stop_req, 0u, memory_order_release);
}

static void tick_embedding(GyroCtx *ctx) {
    if (ctx->pend_valid) {
        gyro_embed_abort(ctx);
        uint32_t plen = 0u;
        while (plen < GYRO_PATH_MAX && ctx->pend_path[plen]) plen++;
        ctx->pend_valid = 0u;
        arm_clip(ctx, ctx->pend_path, plen, ctx->pend_kind,
                 atomic_load_explicit(&s_mode, memory_order_relaxed),
                 atomic_load_explicit(&s_orient, memory_order_relaxed));
        return;
    }
    int r = gyro_embed_step(ctx, GYRO_EMBED_CHUNK_FR);
    if (r > 0) {
        int ok = gyro_embed_finish(ctx);
        ctx->last_embed_ok = (uint32_t)(ok != 0);
        if (ok) ctx->clips_embedded++;
        atomic_store_explicit(&ctx->state, FX_Z502_GYRO_ST_IDLE, memory_order_release);
    } else if (r < 0) {
        gyro_embed_abort(ctx);
        ctx->last_embed_ok = 0u;
        atomic_store_explicit(&ctx->state, FX_Z502_GYRO_ST_IDLE, memory_order_release);
    }
}

static void tick_wait_mov(GyroCtx *ctx) {
    if (++ctx->mov_wait_ticks >= 3u) {
        int32_t mov_fd = gyro_card_open(ctx->mov_path, 2u, 0u);
        if (mov_fd >= 0) {
            if (gyro_embed_begin(ctx, mov_fd)) {
                atomic_store_explicit(&ctx->state, FX_Z502_GYRO_ST_EMBEDDING, memory_order_release);
            } else {
                (void)gyro_card_close(mov_fd);
                (void)gyro_card_unlink(ctx->gyr_path);
                ctx->last_embed_ok = 0u;
                atomic_store_explicit(&ctx->state, FX_Z502_GYRO_ST_IDLE, memory_order_release);
            }
            return;
        }
    }
    if (ctx->mov_wait_ticks >= 50u) {
        (void)gyro_card_unlink(ctx->gyr_path);
        ctx->last_embed_ok = 0u;
        atomic_store_explicit(&ctx->state, FX_Z502_GYRO_ST_IDLE, memory_order_release);
    }
}

void fx_z502_gyro_tick(void) {
    GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    if (!ctx || !g_try_lock()) return;
    if (atomic_load_explicit(&s_stop_req, memory_order_acquire) || !GYRO_MASTER_ON()) {
        if (atomic_load_explicit(&ctx->state, memory_order_acquire) != FX_Z502_GYRO_ST_IDLE ||
            ctx->emb.active || ctx->gcsv_fd >= 0 || ctx->gyr_fd >= 0 ||
            !atomic_load_explicit(&ctx->imu_active, memory_order_acquire))
            gyro_stop_locked(ctx);
        g_unlock(); return;
    }
    if (ctx->stale_gyr_unlink) {
        (void)gyro_card_unlink(ctx->stale_gyr_path);
        ctx->stale_gyr_unlink = 0u;
    }
    uint32_t st = atomic_load_explicit(&ctx->state, memory_order_acquire);
    if (st == FX_Z502_GYRO_ST_IDLE) { g_unlock(); return; }
    if (st == FX_Z502_GYRO_ST_EMBEDDING) { tick_embedding(ctx); g_unlock(); return; }
    if (st == FX_Z502_GYRO_ST_WAIT_MOV) { tick_wait_mov(ctx); g_unlock(); return; }
    if (st == FX_Z502_GYRO_ST_RECORDING) {
        if (GYRO_MOVIE_REC()) { ctx->seen_rec_high = 1u; ctx->rec_idle_ticks = 0u; }
        else if (ctx->seen_rec_high && ++ctx->rec_idle_ticks >= 5u) {
            uint32_t exp = FX_Z502_GYRO_ST_RECORDING;
            (void)atomic_compare_exchange_strong_explicit(&ctx->state, &exp, FX_Z502_GYRO_ST_STOPPING,
                memory_order_acq_rel, memory_order_acquire);
        }
    }
    int want_gcsv = (ctx->clip_mode == FX_Z502_GYRO_GCSV || ctx->clip_mode == FX_Z502_GYRO_BOTH);
    int want_emb  = (ctx->clip_mode == FX_Z502_GYRO_EMBED || ctx->clip_mode == FX_Z502_GYRO_BOTH);
    if (want_gcsv && ctx->gcsv_fd < 0) {
        int32_t fd = GYRO_CALL_CREAT(ctx->gcsv_path, 0x20u);
        if (fd >= 0) { ctx->gcsv_fd = fd; gyro_write_gcsv_header(ctx); }
    }
    if (want_emb && ctx->gyr_fd < 0) ctx->gyr_fd = GYRO_CALL_CREAT(ctx->gyr_path, 0x20u);
    gyro_drain_ring(ctx);
    st = atomic_load_explicit(&ctx->state, memory_order_acquire);
    if (st == FX_Z502_GYRO_ST_STOPPING &&
        (!atomic_load_explicit(&ctx->imu_active, memory_order_acquire) || ++ctx->stop_wait_ticks >= 5u)) {
        gyro_drain_ring(ctx);
        gyro_cal_eval(ctx, 1);
        if (ctx->gcsv_fd >= 0) { gyro_flush_defer(ctx); (void)gyro_card_close(ctx->gcsv_fd); ctx->gcsv_fd = -1; }
        if (ctx->gyr_fd >= 0) { (void)gyro_card_close(ctx->gyr_fd); ctx->gyr_fd = -1; }
        ctx->mov_wait_ticks = 0u;
        atomic_store_explicit(&ctx->state,
            (want_emb && ctx->gyr_samples > 0u) ? FX_Z502_GYRO_ST_WAIT_MOV : FX_Z502_GYRO_ST_IDLE,
            memory_order_release);
    }
    g_unlock();
}

/* ---- Module Service interface ---- */

static void gyro_fill_status(FxZ502GyroStatus *st) {
    GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    st->ready = g_ready();
    st->chip_ok = st->ready ? (uint32_t)(GYRO_IMU_IS_ICM() == 1u) : 0u;
    st->mode = atomic_load_explicit(&s_mode, memory_order_relaxed);
    st->orientation = atomic_load_explicit(&s_orient, memory_order_relaxed);
    st->state = ctx ? atomic_load_explicit(&ctx->state, memory_order_acquire) : FX_Z502_GYRO_ST_IDLE;
    st->clips_embedded = ctx ? ctx->clips_embedded : 0u;
    st->last_embed_ok = ctx ? ctx->last_embed_ok : 0u;
    st->samples_written = ctx ? (ctx->samples_written ? ctx->samples_written : ctx->gyr_samples) : 0u;
    st->dropped = ctx ? ctx->dropped : 0u;
    st->desyncs = ctx ? ctx->desyncs : 0u;
    for (int a = 0; a < 3; a++) st->bias_mdps[a] = ctx ? ctx->clip_bias_mdps[a] : 0;
    st->intf_cfg0 = ctx ? ctx->intf_cfg0 : 0u;
}

static void gyro_stop(void) {
    atomic_store_explicit(&s_mode, FX_Z502_GYRO_OFF, memory_order_release);
    GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    if (!ctx) return;
    atomic_store_explicit(&s_stop_req, 1u, memory_order_release);
    if (g_try_lock()) { gyro_stop_locked(ctx); g_unlock(); }
}

static void reply_status(FxServiceReply *a) {
    FxZ502GyroStatus st; gyro_fill_status(&st);
    const uint8_t *src = (const uint8_t *)&st;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(st); i++) a->data[i] = src[i];
    a->bytes = (uint32_t)sizeof(st);
}

static FxResult gyro_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (op == FX_Z502_GYRO_OP_QUERY) {
        if (q->bytes != 0u) return FX_ARGUMENT;
        reply_status(a); return FX_OK;
    }
    if (op == FX_Z502_GYRO_OP_CLEAR) {
        if (q->bytes != 0u) return FX_ARGUMENT;
        gyro_stop(); return FX_OK;
    }
    if (op != FX_Z502_GYRO_OP_CONFIG_SET) return FX_CAPABILITY;
    if (q->bytes != (uint32_t)sizeof(FxZ502GyroConfig)) return FX_ARGUMENT;
    FxZ502GyroConfig cfg; uint8_t *dst = (uint8_t *)&cfg;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(cfg); i++) dst[i] = q->data[i];
    if (cfg.mode > FX_Z502_GYRO_BOTH || cfg.orientation >= FX_Z502_GYRO_ORIENT_COUNT ||
        cfg.reserved[0] || cfg.reserved[1]) return FX_ARGUMENT;
    if (cfg.mode == FX_Z502_GYRO_OFF) {
        gyro_stop(); atomic_store_explicit(&s_orient, cfg.orientation, memory_order_release);
    } else {
        if (!g_ensure_ctx()) return FX_BUDGET;
        GyroCtx *ctx = atomic_load_explicit(&s_ctx, memory_order_acquire);
    if (atomic_load_explicit(&s_stop_req, memory_order_acquire)) {
        if (!ctx || !g_try_lock()) return FX_BUSY;
        gyro_stop_locked(ctx); g_unlock();
        if (atomic_load_explicit(&s_stop_req, memory_order_acquire)) return FX_BUSY;
    }
        atomic_store_explicit(&s_orient, cfg.orientation, memory_order_release);
        atomic_store_explicit(&s_mode, cfg.mode, memory_order_release);
    }
    reply_status(a); return FX_OK;
}

const FxZ63ModuleService fx_z502_gyro_service = {
    .call = gyro_call,
    .stop = gyro_stop,
};
