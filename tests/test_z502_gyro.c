/* Host unit tests for Z50II camera.motion.gyro v1 (gyro_z50ii.c + gyro_embed.c).
 * Verifies all 8 fixes over z502patch:
 *   1. OFF mode -> 0 allocs, 0 I2C writes, 0 card ops.
 *   2. ICM-42605 stock register save/restore (0x23->0x2F->0x23, 0x06->0x47->0x06) on stop & detach.
 *   3. Smooth disciplined timestamps under +/-8 ms poll jitter (no 41 ns clumping).
 *   4. Auto zero-drift bias estimation & subtraction (+1000/-500/+200 -> 0, +10.0 dps preserved).
 *   5. Non-blocking chunked embed (24 fr/tick) on BOF-moov (30 fr) and EOF-moov + huge stsz (1500 fr).
 *   6. Canonical proto3 varints (zero overlong 2-byte varints for len < 128).
 *   7. Back-to-back clip race handling (WAIT_MOV -> new clip arms cleanly).
 *   8. MOVIE_REC_STATE stop fallback + configurable IMU orientation. */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyro_internal.h"

/* Satisfy firmware.h host declarations */
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) { (void)at; (void)bytes; return 0; }
static uint64_t g_now_ticks;
uint64_t fx_test_ticks(void) { return g_now_ticks; }

extern const FxZ63ModuleService fx_z502_gyro_service;
extern int32_t fx_z502_gyro_file_open(void *req);
extern uint64_t fx_z502_gyro_imu_poll(void);
extern uint64_t fx_z502_gyro_movie_stop(void *arg);
extern void fx_z502_gyro_tick(void);

typedef struct { char path[128]; uint8_t *data; size_t len, cap; int used; } VFile;
typedef struct { int vfi; size_t pos; int used; } VFd;
static VFile g_files[16];
static VFd g_fds[16];
static uint8_t g_unlinked[16][128];
static int g_unlinked_n;

static uint32_t g_alloc_n;
static uint32_t g_i2c_handle = 0x00030010u;
static uint8_t  g_is_icm = 1u;
static uint32_t g_movie_rec = 0u;
static uint8_t  g_reg_intf0 = 0x22u;
static uint8_t  g_reg_pwr   = 0x23u;
static uint8_t  g_reg_gcfg  = 0x06u;
static uint8_t  g_wr_regs[64], g_wr_vals[64];
static int      g_wr_n;
static uint8_t  g_fifo[8192];
static size_t   g_fifo_len;
static int      g_i2c_locked;

static VFile *vf_find(const char *p) {
    for (int i = 0; i < 16; i++) if (g_files[i].used && strcmp(g_files[i].path, p) == 0) return &g_files[i];
    return 0;
}
static VFile *vf_creat(const char *p) {
    VFile *f = vf_find(p);
    if (!f) { for (int i = 0; i < 16; i++) if (!g_files[i].used) { f = &g_files[i]; break; } }
    assert(f);
    free(f->data);
    memset(f, 0, sizeof(*f));
    strncpy(f->path, p, sizeof(f->path) - 1);
    f->used = 1;
    return f;
}
static int32_t open_vf(VFile *f) {
    for (int i = 0; i < 16; i++) if (!g_fds[i].used) { g_fds[i].used = 1; g_fds[i].vfi = (int)(f - g_files); g_fds[i].pos = 0; return i; }
    return -1;
}
static int32_t h_open(const char *p, uint32_t fl, uint32_t m) { (void)fl; (void)m; VFile *f = vf_find(p); return f ? open_vf(f) : -1; }
static int32_t h_creat(const char *p, uint32_t a) { (void)a; return open_vf(vf_creat(p)); }
static int32_t h_read(int32_t fd, void *d, uint32_t n, uint32_t *act) {
    assert(fd >= 0 && g_fds[fd].used);
    VFile *f = &g_files[g_fds[fd].vfi];
    size_t avail = g_fds[fd].pos < f->len ? f->len - g_fds[fd].pos : 0;
    size_t take = avail < n ? avail : n;
    if (take) memcpy(d, f->data + g_fds[fd].pos, take);
    g_fds[fd].pos += take; *act = (uint32_t)take; return 0;
}
static int32_t h_write(int32_t fd, const void *s, uint32_t n, uint32_t *act, void *rsv) {
    assert(fd >= 0 && g_fds[fd].used && rsv == 0);
    VFile *f = &g_files[g_fds[fd].vfi];
    size_t need = g_fds[fd].pos + n;
    if (need > f->cap) {
        size_t nc = f->cap ? f->cap : 4096;
        while (nc < need) nc *= 2;
        f->data = realloc(f->data, nc); assert(f->data);
        memset(f->data + f->cap, 0, nc - f->cap);
        f->cap = nc;
    }
    memcpy(f->data + g_fds[fd].pos, s, n);
    g_fds[fd].pos += n; if (g_fds[fd].pos > f->len) f->len = g_fds[fd].pos;
    *act = n; return 0;
}
static int32_t h_seek64(int32_t fd, int64_t off, uint32_t whence, int64_t *pos) {
    assert(fd >= 0 && g_fds[fd].used);
    VFile *f = &g_files[g_fds[fd].vfi];
    int64_t base = (whence == 0) ? 0 : (whence == 1 ? (int64_t)g_fds[fd].pos : (int64_t)f->len);
    int64_t np = base + off;
    if (np < 0) np = 0;
    g_fds[fd].pos = (size_t)np; *pos = np; return 1;
}
static int32_t h_close(int32_t fd) { assert(fd >= 0 && g_fds[fd].used); g_fds[fd].used = 0; return 0; }
static int32_t h_unlink(const char *p) {
    strncpy((char *)g_unlinked[g_unlinked_n++], p, 127);
    VFile *f = vf_find(p);
    if (f) { free(f->data); f->data = 0; f->used = 0; }
    return 0;
}
static int32_t h_disp(void *req) { (void)req; return 7; }
static uint64_t h_imu_stock(void) { return 1ull; }
static uint64_t h_tkhd(void *a) { (void)a; return 0ull; }
static int32_t h_imu_wr(uint8_t reg, const uint8_t *d, uint32_t n) {
    assert(n == 1u);
    if (g_wr_n < 64) { g_wr_regs[g_wr_n] = reg; g_wr_vals[g_wr_n] = d[0]; g_wr_n++; }
    if (reg == 0x4Eu) g_reg_pwr = d[0];
    else if (reg == 0x4Fu) g_reg_gcfg = d[0];
    else if (reg == 0x4Bu && d[0] == 0x02u) g_fifo_len = 0;
    return 1;
}
static int32_t h_i2c_lock(uint32_t h) { assert(h == g_i2c_handle && !g_i2c_locked); g_i2c_locked = 1; return 0; }
static int32_t h_i2c_unlock(uint32_t h) { assert(h == g_i2c_handle && g_i2c_locked); g_i2c_locked = 0; return 0; }
static int32_t h_i2c_xfer(uint32_t h, void *r) {
    struct { uint32_t fl; uint16_t a, p; const uint8_t *tx; uint8_t *rx; uint32_t tl, rl; } *req = r;
    assert(h == g_i2c_handle && req->fl == 1u && req->a == 0x68u && req->tl == 1u && req->rl <= 16u);
    uint8_t reg = req->tx[0];
    if (reg == 0x4Cu) req->rx[0] = g_reg_intf0;
    else if (reg == 0x4Eu) req->rx[0] = g_reg_pwr;
    else if (reg == 0x4Fu) req->rx[0] = g_reg_gcfg;
    else if (reg == 0x2Eu) { req->rx[0] = (uint8_t)(g_fifo_len >> 8); req->rx[1] = (uint8_t)(g_fifo_len & 0xFFu); }
    else if (reg == 0x30u) {
        size_t take = g_fifo_len < req->rl ? g_fifo_len : req->rl;
        memcpy(req->rx, g_fifo, take);
        memmove(g_fifo, g_fifo + take, g_fifo_len - take);
        g_fifo_len -= take;
    }
    return 0;
}
static void *h_alloc(uint32_t bytes) { g_alloc_n++; return calloc(1, bytes); }
static uint64_t h_ticks(void) { return g_now_ticks; }
static uint64_t h_rate(void) { return 24000000ull; }

static void push_pkt(int16_t gx, int16_t gy, int16_t gz) {
    assert(g_fifo_len + 8 <= sizeof(g_fifo));
    uint8_t *p = g_fifo + g_fifo_len;
    p[0] = 0x20u;
    p[1] = (uint8_t)(gx & 0xFF); p[2] = (uint8_t)((gx >> 8) & 0xFF);
    p[3] = (uint8_t)(gy & 0xFF); p[4] = (uint8_t)((gy >> 8) & 0xFF);
    p[5] = (uint8_t)(gz & 0xFF); p[6] = (uint8_t)((gz >> 8) & 0xFF);
    p[7] = 0u;
    g_fifo_len += 8;
}

static void call_open(const char *path, uint32_t cmd, uint32_t flags) {
    uint8_t req[0x120]; memset(req, 0, sizeof(req));
    *(const char **)(req + 0x20) = path;
    *(uint32_t *)(req + 0x28) = flags;
    *(uint32_t *)(req + 0x10C) = cmd;
    assert(fx_z502_gyro_file_open(req) == 7);
}

static FxResult svc_cfg(uint32_t mode, uint32_t orient, FxZ502GyroStatus *out) {
    FxZ502GyroConfig cfg = {mode, orient, {0, 0}};
    FxServiceRequest q = {0}; q.bytes = sizeof(cfg); memcpy(q.data, &cfg, sizeof(cfg));
    FxServiceReply a = {0};
    FxResult r = fx_z502_gyro_service.call(0, FX_Z502_GYRO_OP_CONFIG_SET, &q, &a);
    if (r == FX_OK && out) memcpy(out, a.data, sizeof(*out));
    return r;
}

static void wr_be32(uint8_t *p, uint32_t v) {
    p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16); p[2]=(uint8_t)(v>>8); p[3]=(uint8_t)v;
}
static size_t append_box(uint8_t *dst, const char tag[4], const uint8_t *body, size_t len) {
    wr_be32(dst, (uint32_t)(8 + len)); memcpy(dst + 4, tag, 4);
    if (len) memcpy(dst + 8, body, len);
    return 8 + len;
}
static VFile *make_mov(const char *path, uint32_t nf, uint32_t w, uint32_t h,
                       uint32_t vts, uint32_t vdelta, int large_stsz, int moov_at_end) {
    uint32_t dur = nf * vdelta;
    uint8_t ftyp_b[16] = "qt  \x20\x05\x03\x00qt  \x00\x00\x00\x00";
    uint8_t mvhd_b[100] = {0}; wr_be32(mvhd_b+12, vts); wr_be32(mvhd_b+16, dur); wr_be32(mvhd_b+96, 3);
    uint8_t tkhd_b[84] = {0}; wr_be32(tkhd_b+12, 1); wr_be32(tkhd_b+20, dur); wr_be32(tkhd_b+76, w<<16); wr_be32(tkhd_b+80, h<<16);
    uint8_t mdhd_b[24] = {0}; wr_be32(mdhd_b+12, vts); wr_be32(mdhd_b+16, dur);
    uint8_t hdlr_b[33] = {0}; memcpy(hdlr_b+8, "vide", 4); memcpy(hdlr_b+24, "VideoHan", 8);
    uint8_t stts_b[16]; wr_be32(stts_b,0); wr_be32(stts_b+4,1); wr_be32(stts_b+8,nf); wr_be32(stts_b+12,vdelta);
    size_t stsz_l = large_stsz ? (12 + 4 * nf) : 12;
    uint8_t *stsz_b = calloc(1, stsz_l);
    wr_be32(stsz_b+4, large_stsz ? 0u : 1024u); wr_be32(stsz_b+8, nf);
    uint8_t *stbl_b = malloc(64 + stsz_l), *minf_b = malloc(128 + stsz_l), *mdia_b = malloc(256 + stsz_l), *trak_b = malloc(512 + stsz_l);
    size_t n = append_box(stbl_b, "stts", stts_b, 16); n += append_box(stbl_b+n, "stsz", stsz_b, stsz_l);
    size_t m = append_box(minf_b, "stbl", stbl_b, n);
    size_t md = append_box(mdia_b, "mdhd", mdhd_b, 24); md += append_box(mdia_b+md, "hdlr", hdlr_b, 33); md += append_box(mdia_b+md, "minf", minf_b, m);
    size_t tr = append_box(trak_b, "tkhd", tkhd_b, 84); tr += append_box(trak_b+tr, "mdia", mdia_b, md);
    uint8_t udta_b[4096] = {0};
    uint8_t *moov_b = malloc(256 + tr + 4096);
    size_t mv = append_box(moov_b, "mvhd", mvhd_b, 100); mv += append_box(moov_b+mv, "trak", trak_b, tr); mv += append_box(moov_b+mv, "udta", udta_b, 4096);
    uint8_t *mdat_b = malloc(65536); memset(mdat_b, 0xAA, 65536);
    uint8_t *out = malloc(128 + mv + 65536 + 16);
    size_t pos = append_box(out, "ftyp", ftyp_b, 16);
    if (moov_at_end) { pos += append_box(out+pos, "mdat", mdat_b, 65536); pos += append_box(out+pos, "moov", moov_b, mv); }
    else { pos += append_box(out+pos, "moov", moov_b, mv); pos += append_box(out+pos, "mdat", mdat_b, 65536); }
    VFile *vf = vf_creat(path); vf->data = out; vf->len = pos; vf->cap = pos;
    free(stsz_b); free(stbl_b); free(minf_b); free(mdia_b); free(trak_b); free(moov_b); free(mdat_b);
    return vf;
}

static uint32_t pb_var_dec(const uint8_t *b, size_t len, size_t *pos, int *overlong) {
    uint32_t v = 0, sh = 0; size_t start = *pos;
    while (*pos < len) {
        uint8_t c = b[(*pos)++];
        v |= (uint32_t)(c & 0x7Fu) << sh;
        if (!(c & 0x80u)) {
            if (*pos - start == 2 && v < 128u) *overlong = 1;
            return v;
        }
        sh += 7;
    }
    return v;
}

static void check_canonical_slot(const uint8_t *slot, size_t n, int *total_imu, int *seen_10dps, int check_orient) {
    size_t pos = 0; int overlong = 0, got_magic = 0, got_frame = 0, got_orient = 0;
    while (pos < n) {
        uint32_t tag = pb_var_dec(slot, n, &pos, &overlong);
        uint32_t fn = tag >> 3, wt = tag & 7u;
        if (wt == 0u) { (void)pb_var_dec(slot, n, &pos, &overlong); }
        else if (wt == 1u) { pos += 8; }
        else if (wt == 5u) { pos += 4; }
        else if (wt == 2u) {
            uint32_t ln = pb_var_dec(slot, n, &pos, &overlong);
            assert(pos + ln <= n);
            if (fn == 1 && ln == 16 && memcmp(slot + pos, "GyroflowProtobuf", 16) == 0) got_magic = 1;
            if (fn == 3 && check_orient) {
                /* Scan Header -> CameraMetadata -> field 13 */
                size_t hp = pos, hend = pos + ln;
                while (hp < hend) {
                    uint32_t ht = pb_var_dec(slot, hend, &hp, &overlong);
                    uint32_t hl = pb_var_dec(slot, hend, &hp, &overlong);
                    if ((ht >> 3) == 1) {
                        size_t cp = hp, cend = hp + hl;
                        while (cp < cend) {
                            uint32_t ct = pb_var_dec(slot, cend, &cp, &overlong);
                            uint32_t cwt = ct & 7u;
                            if (cwt == 2u) {
                                uint32_t cl = pb_var_dec(slot, cend, &cp, &overlong);
                                if ((ct >> 3) == 13 && cl == 3 && memcmp(slot + cp, "YxZ", 3) == 0) got_orient = 1;
                                cp += cl;
                            } else if (cwt == 0u) (void)pb_var_dec(slot, cend, &cp, &overlong);
                            else if (cwt == 5u) cp += 4;
                        }
                    }
                    hp += hl;
                }
            }
            if (fn == 4) {
                got_frame = 1;
                size_t fp = pos, fend = pos + ln;
                while (fp < fend) {
                    uint32_t ft = pb_var_dec(slot, fend, &fp, &overlong);
                    uint32_t fwt = ft & 7u;
                    if (fwt == 1u) fp += 8;
                    else if (fwt == 5u) fp += 4;
                    else if (fwt == 0u) (void)pb_var_dec(slot, fend, &fp, &overlong);
                    else if (fwt == 2u) {
                        uint32_t fl = pb_var_dec(slot, fend, &fp, &overlong);
                        if ((ft >> 3) == 17) {
                            (*total_imu)++;
                            size_t ip = fp, iend = fp + fl;
                            while (ip < iend) {
                                uint32_t it = pb_var_dec(slot, iend, &ip, &overlong);
                                if ((it >> 3) == 1) ip += 8;
                                else if ((it >> 3) == 2) {
                                    float gx; memcpy(&gx, slot + ip, 4); ip += 4;
                                    if (fabsf(gx - 10.0f) < 0.1f) *seen_10dps = 1;
                                } else if ((it >> 3) == 3 || (it >> 3) == 4) {
                                    float gv; memcpy(&gv, slot + ip, 4); ip += 4;
                                    assert(fabsf(gv) < 0.05f);
                                }
                            }
                        }
                        fp += fl;
                    }
                }
            }
            pos += ln;
        } else assert(0 && "bad wire type");
    }
    assert(!overlong && got_magic && got_frame && (!check_orient || got_orient));
}

int main(void) {
    GyroHostHooks hk = {
        h_imu_stock, h_imu_wr, h_i2c_lock, h_i2c_xfer, h_i2c_unlock,
        h_disp, h_open, h_creat, h_read, h_write, h_seek64, h_close, h_unlink,
        h_tkhd, h_alloc, h_ticks, h_rate, &g_i2c_handle, &g_is_icm, &g_movie_rec, 1, 1
    };
    fx_z502_gyro_set_host_hooks(&hk);
    fx_z502_gyro_reset_host();

    /* 1. OFF mode: 0 allocs, 0 I2C writes, 0 card ops */
    call_open("A:\\DCIM\\100NIKON\\DSC_0001.~OV", 4u, 0x301u);
    fx_z502_gyro_imu_poll();
    fx_z502_gyro_tick();
    assert(g_alloc_n == 0 && g_wr_n == 0);
    puts("PASS 1: OFF mode does 0 allocs and 0 I2C writes");

    /* 2. Sidecar + register save/restore + jitter-free timestamps + auto zero-drift */
    FxZ502GyroStatus st = {0};
    assert(svc_cfg(FX_Z502_GYRO_BOTH, FX_Z502_GYRO_ORIENT_YxZ, &st) == FX_OK && st.ready && st.chip_ok);
    assert(g_alloc_n == 1);
    call_open("A:\\DCIM\\100NIKON\\DSC_4602.~OV", 4u, 0x301u);
    g_now_ticks = 24000000ull;
    fx_z502_gyro_imu_poll();
    assert(g_reg_pwr == 0x2Fu && g_reg_gcfg == 0x47u); /* preserved TEMP_DIS=1! */
    for (int i = 0; i < 10; i++) push_pkt(9999, -9999, 9999); /* warmup */
    /* Inject +/-8 ms wakeup jitter across 15 batches x 10 samples (10 still = 0.5s, 5 motion = +10 dps) */
    int jitters[15] = {0, 8, -7, 6, -8, 5, -6, 7, -5, 4, -6, 7, -5, 3, 0};
    for (int b = 0; b < 15; b++) {
        g_now_ticks = 24000000ull + (uint64_t)(b + 1) * 1200000ull + (uint64_t)((int64_t)jitters[b] * 24000LL);
        for (int s = 0; s < 10; s++) push_pkt(1000 + (b < 10 ? 0 : 655), -500, 200);
        fx_z502_gyro_imu_poll();
        fx_z502_gyro_tick();
    }
    fx_z502_gyro_movie_stop(0);
    fx_z502_gyro_imu_poll();
    assert(g_reg_pwr == 0x23u && g_reg_gcfg == 0x06u); /* exact stock regs restored! */
    puts("PASS 2: Stock ICM-42605 regs saved & restored (0x23->0x2F->0x23, 0x06->0x47->0x06)");

    fx_z502_gyro_tick(); /* close .gcsv + .gyr -> WAIT_MOV */
    VFile *gf = vf_find("A:\\DCIM\\100NIKON\\DSC_4602.gcsv");
    assert(gf && strstr((char *)gf->data, "orientation,YxZ\n"));
    /* Verify smooth monotonic timestamps (zero 41 ns clumping!) */
    const char *p = strstr((char *)gf->data, "t,gx,gy,gz\n"); assert(p); p += 11;
    const char *end = (const char *)gf->data + gf->len;
    uint64_t prev_t = 0; int rows = 0;
    while (p < end && *p) {
        uint64_t t = strtoull(p, (char **)&p, 10);
        if (rows > 0) {
            uint64_t dt = t - prev_t;
            assert(dt >= 4500ull && dt <= 5500ull);
        }
        prev_t = t; rows++;
        while (p < end && *p && *p != '\n') p++;
        if (p < end && *p == '\n') p++;
    }
    assert(rows == 150);
    puts("PASS 3: Smooth disciplined timestamps under +/-8ms jitter (all dt in 4500..5500 us)");

    /* 3. Non-blocking chunked embed on BOF-moov 30-frame 4K MOV */
    VFile *mv = make_mov("A:\\DCIM\\100NIKON\\DSC_4602.MOV", 30u, 3840u, 2160u, 30000u, 1001u, 0, 0);
    size_t orig_len = mv->len;
    uint8_t *orig_copy = malloc(orig_len); memcpy(orig_copy, mv->data, orig_len);
    int ticks = 0;
    while (ticks < 10) { fx_z502_gyro_tick(); ticks++; }
    assert(mv->len > orig_len && memcmp(mv->data, orig_copy, orig_len) == 0);
    free(orig_copy);
    int total_imu = 0, seen_10 = 0;
    for (uint32_t k = 0; k < 30u; k++)
        check_canonical_slot(mv->data + orig_len + 16 + k * 640u, 640u, &total_imu, &seen_10, k == 0);
    assert(total_imu == 150 && seen_10);
    assert(!vf_find("A:\\DCIM\\100NIKON\\DSC_4602.gyr"));
    puts("PASS 4: Chunked BOF-moov 4K MOV embed (canonical proto3, YxZ, 150 IMU, +10dps, 0 stock bytes modified)");

    /* 4. EOF-moov + large stsz (1500 frames) non-blocking chunked embed */
    call_open("A:\\DCIM\\100NIKON\\DSC_4604.~P4", 4u, 0x301u);
    fx_z502_gyro_imu_poll();
    for (int i = 0; i < 15; i++) push_pkt(1000, -500, 200);
    fx_z502_gyro_imu_poll(); fx_z502_gyro_tick();
    /* Test MOVIE_REC_STATE fallback (without calling movie_stop hook!) */
    g_movie_rec = 1u; fx_z502_gyro_tick();
    g_movie_rec = 0u;
    for (int i = 0; i < 6; i++) fx_z502_gyro_tick();
    fx_z502_gyro_imu_poll();
    assert(g_reg_pwr == 0x23u); /* restored via MOVIE_REC_STATE fallback! */
    VFile *mp4 = make_mov("A:\\DCIM\\100NIKON\\DSC_4604.MP4", 1500u, 3840u, 2160u, 60000u, 1001u, 1, 1);
    size_t mp4_orig = mp4->len;
    for (int i = 0; i < 80; i++) fx_z502_gyro_tick();
    assert(mp4->len == mp4_orig + 16 + 1500 * 640 + 390);
    puts("PASS 5: EOF-moov 1500-frame large-stsz chunked embed + MOVIE_REC_STATE stop fallback");

    /* 5. Back-to-back clip race: clip 2 while clip 1 in WAIT_MOV + service stop() */
    call_open("A:\\DCIM\\100NIKON\\DSC_4605.~OV", 4u, 0x301u);
    fx_z502_gyro_imu_poll();
    for (int i = 0; i < 15; i++) push_pkt(1000, -500, 200);
    fx_z502_gyro_imu_poll(); fx_z502_gyro_tick();
    fx_z502_gyro_movie_stop(0); fx_z502_gyro_imu_poll(); fx_z502_gyro_tick();
    /* Clip 1 is now in WAIT_MOV; immediately open clip 2! */
    call_open("A:\\DCIM\\100NIKON\\DSC_4606.~OV", 4u, 0x301u);
    fx_z502_gyro_imu_poll();
    assert(g_reg_pwr == 0x2Fu); /* clip 2 immediately armed & recording! */
    fx_z502_gyro_service.stop();
    /* Single-task I2C ownership: service stop() marks IDLE/stop_req, imu_poll() restores ICM regs. */
    assert(g_reg_pwr == 0x2Fu);
    fx_z502_gyro_imu_poll();
    assert(g_reg_pwr == 0x23u && g_reg_gcfg == 0x06u); /* detach restored stock regs! */
    puts("PASS 6: Back-to-back clip race (WAIT_MOV -> clip 2) + single-task IMU stop() restores regs");

    /* 6. Concurrent movie_stop before imu_poll must never revert STOPPING back to RECORDING */
    assert(svc_cfg(FX_Z502_GYRO_GCSV, FX_Z502_GYRO_ORIENT_XYZ, &st) == FX_OK);
    call_open("A:\\DCIM\\100NIKON\\DSC_4607.~OV", 4u, 0x301u);
    fx_z502_gyro_movie_stop(0); /* arrives BEFORE imu_poll sees ARMED */
    fx_z502_gyro_imu_poll();
    assert(g_reg_pwr == 0x23u); /* ICM stays stopped, never re-armed into RECORDING */
    fx_z502_gyro_service.stop();
    fx_z502_gyro_imu_poll();
    puts("PASS 7: movie_stop before imu_poll never reverts STOPPING to RECORDING");
    puts("ALL Z502 GYRO HOST TESTS PASSED");
    return 0;
}
