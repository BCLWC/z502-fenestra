/* Internal shared types & helpers for camera.motion.gyro v1 (Port-only, never in Core). */
#ifndef Z502_GYRO_INTERNAL_H
#define Z502_GYRO_INTERNAL_H

#include "services.h"
#include "port_gyro.h"
#include <stdatomic.h>
#include <stdint.h>

#define GYRO_RING_CAP         512u
#define GYRO_RING_MASK        (GYRO_RING_CAP - 1u)
#define GYRO_IO_BUF_SIZE      4096u
#define GYRO_PATH_MAX         128u
#define GYRO_MAX_PKTS_POLL    64u
#define GYRO_EMBED_CHUNK_FR   24u
#define GYRO_PROTO_SLOT_BYTES 640u

/* ICM-42605 Bank-0 registers & defaults (hardware-verified on Z50II C1.03) */
#define ICM_I2C_ADDR          0x68u
#define ICM_REG_FIFO_CONFIG   0x16u
#define ICM_REG_FIFO_COUNTH   0x2Eu
#define ICM_REG_FIFO_DATA     0x30u
#define ICM_REG_SIG_RESET     0x4Bu
#define ICM_REG_INTF_CFG0     0x4Cu
#define ICM_REG_PWR_MGMT0     0x4Eu
#define ICM_REG_GYRO_CFG0     0x4Fu
#define ICM_REG_FIFO_CFG1     0x5Fu
#define ICM_REG_BANK_SEL      0x76u
#define ICM_DEF_INTF_CFG0     0x22u
#define ICM_DEF_PWR_MGMT0     0x23u
#define ICM_DEF_GYRO_CFG0     0x06u
#define ICM_GYRO_200HZ_500DPS 0x47u
#define GYRO_WARMUP_SKIP      10u

/* Auto zero-drift calibration (0.5 s window = 100 samples @ 200 Hz) */
#define GYRO_CAL_WIN_N        100u
#define GYRO_CAL_MAX_WINS     4u
#define GYRO_GCSV_DEFER_MAX   200u
#define GYRO_STILL_VAR_LSB2   17161LL
#define GYRO_QUIET_VAR_LSB2   68644LL
#define GYRO_AGREE_MDPS       3000

/* Z50II APS-C 20.9 MP sensor geometry for GyroflowProtobuf Header */
#define Z502_SENSOR_PITCH_NM  4220u
#define Z502_SENSOR_W         5568u
#define Z502_SENSOR_H         3712u
#define Z502_CROP_Y           290u
#define Z502_CROP_W           5568u
#define Z502_CROP_H           3132u
#define Z502_READOUT_4K_US    21000u
#define Z502_READOUT_HD_US    9000u

typedef struct {
    uint64_t t_ticks;
    int16_t  gx;
    int16_t  gy;
    int16_t  gz;
    uint16_t pad;
} GyroSample;

typedef struct {
    uint64_t dt_us;
    int16_t  gx;
    int16_t  gy;
    int16_t  gz;
    uint16_t pad;
} GyrRec;

typedef struct {
    uint32_t movie_ts;
    uint32_t movie_dur;
    uint32_t next_tid;
    uint32_t width;
    uint32_t height;
    uint32_t vts;
    uint32_t vdelta;
    uint32_t nf;
} GyroMovInfo;

typedef struct {
    int32_t  active;
    int32_t  mov_fd;
    int32_t  gyr_fd;
    uint64_t eof_off;
    uint32_t frame_idx;
    uint32_t readout_us;
    uint32_t rd_pos;
    uint32_t rd_len;
    int32_t  rd_eof;
    int32_t  has_peek;
    GyrRec   peek;
    GyroMovInfo info;
} GyroEmbedState;

typedef struct {
    _Atomic uint32_t state;
    _Atomic uint32_t imu_active;
    _Atomic uint32_t head;
    _Atomic uint32_t tail;
    uint32_t clip_mode;
    uint32_t clip_orient;
    int32_t  gcsv_fd;
    int32_t  gyr_fd;
    uint32_t header_written;
    uint32_t samples_written;
    uint32_t gyr_samples;
    uint32_t dropped;
    uint32_t desyncs;
    uint32_t stop_wait_ticks;
    uint32_t mov_wait_ticks;
    uint32_t rec_idle_ticks;
    uint32_t warmup_rem;
    uint32_t seen_rec_high;
    uint32_t clips_embedded;
    uint32_t last_embed_ok;
    uint8_t  intf_cfg0;
    uint8_t  saved_pwr_mgmt0;
    uint8_t  saved_gyro_cfg0;
    uint8_t  saved_valid;
    uint8_t  stale_gyr_unlink;
    uint8_t  pend_valid;
    uint8_t  pend_kind;
    uint8_t  pad8;
    uint64_t t0_ticks;
    uint64_t last_ticks;
    uint64_t sample_idx;
    uint64_t freq_hz;
    uint64_t step_ticks;

    /* Auto zero-drift calibration */
    int32_t  session_bias_mdps[3];
    uint32_t session_bias_valid;
    int32_t  clip_bias_mdps[3];
    int32_t  clip_bias_lsb[3];
    uint32_t clip_bias_locked;
    int64_t  cal_sum[3];
    int64_t  cal_sq[3];
    uint32_t cal_n;
    uint32_t cal_wins;
    int32_t  cal_best_mdps[3];
    int64_t  cal_best_var;
    uint32_t cal_have_best;

    /* Deferred 1.0 s initial buffer for .gcsv bias subtraction */
    uint32_t gcsv_defer_n;
    uint32_t gcsv_defer_done;
    GyrRec   gcsv_defer[GYRO_GCSV_DEFER_MAX];

    char     gcsv_path[GYRO_PATH_MAX];
    char     gyr_path[GYRO_PATH_MAX];
    char     mov_path[GYRO_PATH_MAX];
    char     stale_gyr_path[GYRO_PATH_MAX];
    char     pend_path[GYRO_PATH_MAX];

    GyroEmbedState emb;
    GyroSample ring[GYRO_RING_CAP];
    uint8_t  io_buf[GYRO_IO_BUF_SIZE] __attribute__((aligned(64)));
    uint8_t  rd_buf[GYRO_IO_BUF_SIZE] __attribute__((aligned(64)));
} GyroCtx;

/* Card I/O primitives shared with gyro_embed.c */
int32_t gyro_card_open(const char *path, uint32_t flags, uint32_t mode);
int32_t gyro_card_read(int32_t fd, void *dst, uint32_t bytes, uint32_t *actual);
int32_t gyro_card_write(int32_t fd, const void *src, uint32_t bytes, uint32_t *actual);
int32_t gyro_card_seek64(int32_t fd, int64_t off, uint32_t whence, int64_t *pos);
int32_t gyro_card_close(int32_t fd);
int32_t gyro_card_unlink(const char *path);

const char *gyro_orientation_str(uint32_t idx);
void gyro_cal_eval(GyroCtx *ctx, int force);
void gyro_write_gcsv_header(GyroCtx *ctx);
void gyro_flush_defer(GyroCtx *ctx);
void gyro_drain_ring(GyroCtx *ctx);
int gyro_classify_movie_path(const char *path, uint32_t *out_len);
void gyro_copy_str(char *dst, const char *src, uint32_t max_len);
void gyro_build_path_ext(char *dst, const char *src, uint32_t base_len, const char *ext);

/* Incremental non-blocking GyroflowProtobuf v1 embedder (gyro_embed.c) */
int gyro_embed_begin(GyroCtx *ctx, int32_t mov_fd);
/* Returns: 0 = more frames remain, 1 = all frames written (ready for finish), -1 = error */
int gyro_embed_step(GyroCtx *ctx, uint32_t max_frames);
int gyro_embed_finish(GyroCtx *ctx);
void gyro_embed_abort(GyroCtx *ctx);

/* Host unit-test injection hooks (unused on freestanding AArch64) */
#if !(defined(__aarch64__) && defined(FX_FREESTANDING))
typedef struct {
    uint64_t (*imu_stock_read)(void);
    int32_t  (*imu_write_reg)(uint8_t reg, const uint8_t *data, uint32_t len);
    int32_t  (*i2c_lock)(uint32_t handle);
    int32_t  (*i2c_xfer)(uint32_t handle, void *req32);
    int32_t  (*i2c_unlock)(uint32_t handle);
    int32_t  (*file_dispatch)(void *req);
    int32_t  (*card_open)(const char *path, uint32_t flags, uint32_t mode);
    int32_t  (*card_creat)(const char *path, uint32_t attr);
    int32_t  (*card_read)(int32_t fd, void *dst, uint32_t bytes, uint32_t *actual);
    int32_t  (*card_write)(int32_t fd, const void *src, uint32_t bytes, uint32_t *actual, void *rsv);
    int32_t  (*card_seek64)(int32_t fd, int64_t off, uint32_t whence, int64_t *pos);
    int32_t  (*card_close)(int32_t fd);
    int32_t  (*card_unlink)(const char *path);
    uint64_t (*tkhd_writer)(void *arg);
    void    *(*alloc)(uint32_t bytes);
    uint64_t (*ticks)(void);
    uint64_t (*rate)(void);
    uint32_t *imu_handle;
    uint8_t  *imu_is_icm;
    uint32_t *movie_rec_state;
    int       ready;
    int       master_on;
} GyroHostHooks;

void fx_z502_gyro_set_host_hooks(const GyroHostHooks *hooks);
void fx_z502_gyro_reset_host(void);
#endif

#endif
