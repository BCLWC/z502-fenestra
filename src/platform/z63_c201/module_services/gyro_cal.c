/* Auto zero-drift calibration, .gcsv sidecar formatting, and SPSC ring drain
 * for camera.motion.gyro v1 (Port-only, zero .data, zero .bss, zero FP). */
#include "gyro_internal.h"
#include "firmware.h"

const char *gyro_orientation_str(uint32_t idx) {
    static const char *const k_orient_str[FX_Z502_GYRO_ORIENT_COUNT] = {
        "XYZ", "xYZ", "XyZ", "XYz", "YxZ", "yXZ", "YXz", "yxZ"
    };
    return k_orient_str[idx < FX_Z502_GYRO_ORIENT_COUNT ? idx : 0u];
}

static char to_up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

int gyro_classify_movie_path(const char *path, uint32_t *out_len) {
    uint32_t len = 0u;
    while (len < GYRO_PATH_MAX - 8u && path[len] != '\0') len++;
    if (len < 6u || path[len] != '\0' || path[len - 4u] != '.') return 0;
    char c1 = to_up(path[len - 3u]), c2 = to_up(path[len - 2u]), c3 = to_up(path[len - 1u]);
    if ((c1 == '~' && c2 == 'O' && c3 == 'V') || (c1 == 'M' && c2 == 'O' && c3 == 'V')) {
        *out_len = len; return 1;
    }
    if ((c1 == '~' && c2 == 'P' && c3 == '4') || (c1 == 'M' && c2 == 'P' && c3 == '4')) {
        *out_len = len; return 2;
    }
    return 0;
}

void gyro_copy_str(char *dst, const char *src, uint32_t max_len) {
    uint32_t i = 0u;
    while (i + 1u < max_len && src[i] != '\0') { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

void gyro_build_path_ext(char *dst, const char *src, uint32_t base_len, const char *ext) {
    for (uint32_t i = 0u; i < base_len; i++) dst[i] = src[i];
    uint32_t j = 0u;
    while (ext[j] != '\0') { dst[base_len + j] = ext[j]; j++; }
    dst[base_len + j] = '\0';
}

static void cal_set_bias(GyroCtx *ctx, const int32_t mdps[3], int save_session) {
    for (int a = 0; a < 3; a++) {
        ctx->clip_bias_mdps[a] = mdps[a];
        ctx->clip_bias_lsb[a] = (int32_t)(((int64_t)mdps[a] * 131LL +
            (mdps[a] >= 0 ? 1000LL : -1000LL)) / 2000LL);
        if (save_session) ctx->session_bias_mdps[a] = mdps[a];
    }
    if (save_session) ctx->session_bias_valid = 1u;
    ctx->clip_bias_locked = 1u;
}

void gyro_cal_eval(GyroCtx *ctx, int force) {
    if (ctx->clip_bias_locked) return;
    uint32_t n = ctx->cal_n;
    if (n >= 20u) {
        int still = 1;
        int64_t vmax = 0, n64 = (int64_t)n, n2 = n64 * n64;
        int32_t mean_mdps[3];
        for (int a = 0; a < 3; a++) {
            int64_t s1 = ctx->cal_sum[a], q = n64 * ctx->cal_sq[a] - s1 * s1;
            int64_t var = (q > 0) ? (q / n2) : 0;
            if (var > GYRO_STILL_VAR_LSB2) still = 0;
            if (var > vmax) vmax = var;
            int64_t num = s1 * 2000LL, den = n64 * 131LL;
            mean_mdps[a] = (int32_t)((num >= 0 ? (num + den / 2) : (num - den / 2)) / den);
            if (ctx->session_bias_valid) {
                int32_t diff = mean_mdps[a] - ctx->session_bias_mdps[a];
                if (diff > GYRO_AGREE_MDPS || diff < -GYRO_AGREE_MDPS) still = 0;
            }
        }
        ctx->cal_wins++;
        if (still) { cal_set_bias(ctx, mean_mdps, 1); return; }
        if (!ctx->cal_have_best || vmax < ctx->cal_best_var) {
            ctx->cal_have_best = 1u; ctx->cal_best_var = vmax;
            for (int a = 0; a < 3; a++) ctx->cal_best_mdps[a] = mean_mdps[a];
        }
    }
    if (ctx->session_bias_valid && (ctx->cal_wins >= 1u || force)) {
        cal_set_bias(ctx, ctx->session_bias_mdps, 0);
        return;
    }
    if (ctx->cal_wins >= GYRO_CAL_MAX_WINS || force) {
        int32_t zero[3] = {0, 0, 0};
        cal_set_bias(ctx, (ctx->cal_have_best && ctx->cal_best_var <= GYRO_QUIET_VAR_LSB2)
                     ? ctx->cal_best_mdps : zero, 0);
        return;
    }
    ctx->cal_n = 0u;
    for (int a = 0; a < 3; a++) { ctx->cal_sum[a] = 0; ctx->cal_sq[a] = 0; }
}

static void cal_feed(GyroCtx *ctx, int16_t gx, int16_t gy, int16_t gz) {
    if (ctx->clip_bias_locked) return;
    int64_t v[3] = {gx, gy, gz};
    for (int a = 0; a < 3; a++) { ctx->cal_sum[a] += v[a]; ctx->cal_sq[a] += v[a] * v[a]; }
    if (++ctx->cal_n >= GYRO_CAL_WIN_N) gyro_cal_eval(ctx, 0);
}

static uint32_t app_str(uint8_t *b, uint32_t pos, const char *s) {
    while (*s) b[pos++] = (uint8_t)*s++;
    return pos;
}

static uint32_t app_u64(uint8_t *b, uint32_t pos, uint64_t v) {
    char tmp[24]; uint32_t n = 0u;
    if (!v) { b[pos++] = '0'; return pos; }
    while (v && n < 24u) { tmp[n++] = (char)('0' + (v % 10ull)); v /= 10ull; }
    while (n) b[pos++] = (uint8_t)tmp[--n];
    return pos;
}

static uint32_t app_i32(uint8_t *b, uint32_t pos, int32_t v) {
    if (v < 0) { b[pos++] = '-'; return app_u64(b, pos, (uint64_t)(-(int64_t)v)); }
    return app_u64(b, pos, (uint64_t)v);
}

static void flush_buf(int32_t fd, uint8_t *b, uint32_t len) {
    if (fd < 0 || !len) return;
    uint32_t actual = 0u;
    fw_flush((uint64_t)(uintptr_t)b, (len + 63u) & ~63u);
    (void)gyro_card_write(fd, b, len, &actual);
}

static uint32_t fmt_gcsv(uint8_t *b, uint32_t pos, const GyroCtx *ctx, const GyrRec *r) {
    int32_t bx = ctx->clip_bias_locked ? ctx->clip_bias_lsb[0]
        : (ctx->session_bias_valid ? (int32_t)(((int64_t)ctx->session_bias_mdps[0] * 131LL) / 2000LL) : 0);
    int32_t by = ctx->clip_bias_locked ? ctx->clip_bias_lsb[1]
        : (ctx->session_bias_valid ? (int32_t)(((int64_t)ctx->session_bias_mdps[1] * 131LL) / 2000LL) : 0);
    int32_t bz = ctx->clip_bias_locked ? ctx->clip_bias_lsb[2]
        : (ctx->session_bias_valid ? (int32_t)(((int64_t)ctx->session_bias_mdps[2] * 131LL) / 2000LL) : 0);
    pos = app_u64(b, pos, r->dt_us); b[pos++] = ',';
    pos = app_i32(b, pos, (int32_t)r->gx - bx); b[pos++] = ',';
    pos = app_i32(b, pos, (int32_t)r->gy - by); b[pos++] = ',';
    pos = app_i32(b, pos, (int32_t)r->gz - bz); b[pos++] = '\n';
    return pos;
}

void gyro_write_gcsv_header(GyroCtx *ctx) {
    static const char k_hdr1[] = "GYROFLOW IMU LOG\nversion,1.3\nid,Nikon_Z50II_fenestra\norientation,";
    static const char k_hdr2[] = "\ntscale,0.000001\ngscale,0.000266462\nnote,ICM-42605 200Hz +/-500dps intf=0x";
    static const char k_hdr3[] = "\nt,gx,gy,gz\n";
    static const char k_hex[] = "0123456789ABCDEF";
    uint32_t pos = app_str(ctx->io_buf, 0u, k_hdr1);
    pos = app_str(ctx->io_buf, pos, gyro_orientation_str(ctx->clip_orient));
    pos = app_str(ctx->io_buf, pos, k_hdr2);
    ctx->io_buf[pos++] = (uint8_t)k_hex[(ctx->intf_cfg0 >> 4) & 0xFu];
    ctx->io_buf[pos++] = (uint8_t)k_hex[ctx->intf_cfg0 & 0xFu];
    pos = app_str(ctx->io_buf, pos, k_hdr3);
    flush_buf(ctx->gcsv_fd, ctx->io_buf, pos);
    ctx->header_written = 1u;
}

void gyro_flush_defer(GyroCtx *ctx) {
    if (ctx->gcsv_defer_done || ctx->gcsv_fd < 0) return;
    ctx->gcsv_defer_done = 1u;
    uint32_t pos = 0u;
    for (uint32_t i = 0u; i < ctx->gcsv_defer_n; i++) {
        pos = fmt_gcsv(ctx->io_buf, pos, ctx, &ctx->gcsv_defer[i]);
        ctx->samples_written++;
        if (pos >= GYRO_IO_BUF_SIZE - 64u) { flush_buf(ctx->gcsv_fd, ctx->io_buf, pos); pos = 0u; }
    }
    if (pos) flush_buf(ctx->gcsv_fd, ctx->io_buf, pos);
    ctx->gcsv_defer_n = 0u;
}

void gyro_drain_ring(GyroCtx *ctx) {
    uint64_t freq = ctx->freq_hz ? ctx->freq_hz : 24000000ull;
    uint32_t gp = 0u, rp = 0u;
    int do_gcsv = (ctx->gcsv_fd >= 0), do_gyr = (ctx->gyr_fd >= 0);
    uint32_t t = atomic_load_explicit(&ctx->tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&ctx->head, memory_order_acquire);
    while (t != h) {
        GyroSample s = ctx->ring[t & GYRO_RING_MASK];
        t++;
        atomic_store_explicit(&ctx->tail, t, memory_order_release);
        uint64_t dt_ticks = (s.t_ticks >= ctx->t0_ticks) ? (s.t_ticks - ctx->t0_ticks) : 0ull;
        uint64_t dt_us = (dt_ticks / freq) * 1000000ull + ((dt_ticks % freq) * 1000000ull) / freq;
        cal_feed(ctx, s.gx, s.gy, s.gz);
        GyrRec rec = {dt_us, s.gx, s.gy, s.gz, 0u};
        if (do_gyr) {
            *(GyrRec *)(ctx->rd_buf + rp) = rec;
            rp += (uint32_t)sizeof(GyrRec);
            ctx->gyr_samples++;
            if (rp >= GYRO_IO_BUF_SIZE) { flush_buf(ctx->gyr_fd, ctx->rd_buf, rp); rp = 0u; }
        }
        if (do_gcsv) {
            if (!ctx->gcsv_defer_done && !ctx->clip_bias_locked && !ctx->session_bias_valid &&
                ctx->gcsv_defer_n < GYRO_GCSV_DEFER_MAX) {
                ctx->gcsv_defer[ctx->gcsv_defer_n++] = rec;
                if (ctx->clip_bias_locked || ctx->gcsv_defer_n >= GYRO_GCSV_DEFER_MAX) gyro_flush_defer(ctx);
            } else {
                if (!ctx->gcsv_defer_done) gyro_flush_defer(ctx);
                gp = fmt_gcsv(ctx->io_buf, gp, ctx, &rec);
                ctx->samples_written++;
                if (gp >= GYRO_IO_BUF_SIZE - 64u) { flush_buf(ctx->gcsv_fd, ctx->io_buf, gp); gp = 0u; }
            }
        } else if (!do_gyr) {
            ctx->samples_written++;
        }
    }
    if (do_gyr && rp) flush_buf(ctx->gyr_fd, ctx->rd_buf, rp);
    if (do_gcsv && gp) flush_buf(ctx->gcsv_fd, ctx->io_buf, gp);
}
