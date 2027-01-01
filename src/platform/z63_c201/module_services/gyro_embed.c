/* Non-destructive incremental GyroflowProtobuf v1 (.MOV/.MP4) tail embedder.
 *
 * Pure-integer freestanding AArch64 C (zero .data, zero .bss, zero FP/NEON regs).
 * Appends strictly AFTER stock EOF (0 bytes of stock video modified):
 *   + [mdat (64-bit header, nf * 640 B GyroflowProtobuf v1 samples)]
 *   + [moov (single meta/gpmd 'GyroflowTelemetry' trak with co64)]
 *
 * Fixes vs z502patch:
 *   - Uses fw_flush() (inline dc civac + dsb sy) around every DMA card read/write.
 *   - Canonical proto3 varints in pb_close() and slot padding (never overlong).
 *   - Resumable chunked API (begin / step / finish / abort) so Fenestra tick never stalls.
 *   - Configurable IMU axis orientation from FxZ502GyroConfig. */
#include "gyro_internal.h"
#include "firmware.h"

#define FOURCC(a, b, c, d) \
    (((uint32_t)(uint8_t)(a) << 24) | ((uint32_t)(uint8_t)(b) << 16) | \
     ((uint32_t)(uint8_t)(c) << 8)  |  (uint32_t)(uint8_t)(d))

static uint64_t f64_from_i64(int64_t v) {
    if (v == 0) return 0ull;
    uint64_t sign = (v < 0) ? (1ull << 63) : 0ull;
    uint64_t mag = (v < 0) ? (uint64_t)(-v) : (uint64_t)v;
    int msb = 63 - __builtin_clzll(mag);
    uint64_t exp = (uint64_t)(1023 + msb);
    uint64_t mant;
    if (msb <= 52) {
        mant = (mag << (52 - msb)) & ((1ull << 52) - 1ull);
    } else {
        int sh = msb - 52;
        uint64_t rounded = (mag + (1ull << (sh - 1))) >> sh;
        if (rounded >= (1ull << 53)) { rounded >>= 1; exp++; }
        mant = rounded & ((1ull << 52) - 1ull);
    }
    return sign | (exp << 52) | mant;
}

static uint32_t f32_from_ratio(int64_t num, uint64_t den) {
    if (num == 0 || den == 0ull) return 0u;
    uint32_t sign = (num < 0) ? (1u << 31) : 0u;
    uint64_t a = (num < 0) ? (uint64_t)(-num) : (uint64_t)num;
    int exp = 0;
    while (a >= (den << 1)) {
        if (den < (1ull << 62)) den <<= 1; else a >>= 1;
        exp++;
    }
    while (a < den) {
        if (a < (1ull << 62)) a <<= 1; else den >>= 1;
        exp--;
    }
    a -= den;
    uint32_t mant = 0u;
    for (int i = 0; i < 24; i++) {
        a <<= 1;
        mant <<= 1;
        if (a >= den) { a -= den; mant |= 1u; }
    }
    uint32_t rb = mant & 1u;
    mant >>= 1;
    if (rb && ++mant == (1u << 23)) { mant = 0u; exp++; }
    int biased = exp + 127;
    if (biased <= 0) return sign;
    if (biased >= 255) return sign | 0x7F800000u;
    return sign | ((uint32_t)biased << 23) | (mant & 0x7FFFFFu);
}

static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static uint64_t rd_be64(const uint8_t *p) {
    return ((uint64_t)rd_be32(p) << 32) | (uint64_t)rd_be32(p + 4u);
}

static uint8_t *wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
    return p + 4;
}

static uint8_t *pb_var(uint8_t *p, uint32_t v) {
    while (v >= 0x80u) { *p++ = (uint8_t)(v | 0x80u); v >>= 7; }
    *p++ = (uint8_t)v;
    return p;
}

static uint8_t *pb_u32(uint8_t *p, uint32_t field, uint32_t v) {
    return pb_var(pb_var(p, field << 3), v);
}

static uint8_t *pb_f32_bits(uint8_t *p, uint32_t field, uint32_t bits) {
    p = pb_var(p, (field << 3) | 5u);
    p[0] = (uint8_t)(bits & 0xFFu);        p[1] = (uint8_t)((bits >> 8) & 0xFFu);
    p[2] = (uint8_t)((bits >> 16) & 0xFFu); p[3] = (uint8_t)((bits >> 24) & 0xFFu);
    return p + 4;
}

static uint8_t *pb_f64_bits(uint8_t *p, uint32_t field, uint64_t bits) {
    p = pb_var(p, (field << 3) | 1u);
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)((bits >> (i * 8)) & 0xFFu);
    return p + 8;
}

static uint8_t *pb_str(uint8_t *p, uint32_t field, const char *s) {
    uint32_t len = 0u;
    while (s[len] != '\0') len++;
    p = pb_var(pb_var(p, (field << 3) | 2u), len);
    for (uint32_t i = 0u; i < len; i++) *p++ = (uint8_t)s[i];
    return p;
}

/* Reserve 2 bytes for message length; pb_close shrinks to 1 byte when len < 128. */
static uint8_t *pb_open(uint8_t *p, uint32_t field) {
    return pb_var(p, (field << 3) | 2u) + 2;
}

static uint8_t *pb_close(uint8_t *body, uint8_t *end) {
    uint32_t len = (uint32_t)(end - body);
    if (len < 128u) {
        for (uint32_t i = 0u; i < len; i++) body[(int32_t)i - 1] = body[i];
        body[-2] = (uint8_t)len;
        return end - 1;
    }
    body[-2] = (uint8_t)((len & 0x7Fu) | 0x80u);
    body[-1] = (uint8_t)(len >> 7);
    return end;
}

/* ---- Streaming 64-bit MOV/MP4 box parser ---- */

static int read_at(int32_t fd, uint64_t off, uint8_t *buf, uint32_t len) {
    if (len == 0u || len > GYRO_IO_BUF_SIZE) return 0;
    int64_t pos = 0;
    if (gyro_card_seek64(fd, (int64_t)off, 0u, &pos) == 0) return 0;
    uint32_t actual = 0u;
    uint32_t clen = (len + 63u) & ~63u;
    if (clen > GYRO_IO_BUF_SIZE) clen = GYRO_IO_BUF_SIZE;
    fw_flush((uint64_t)(uintptr_t)buf, clen);
    int32_t rc = gyro_card_read(fd, buf, len, &actual);
    fw_flush((uint64_t)(uintptr_t)buf, clen);
    return (rc >= 0 && actual == len) ? 1 : 0;
}

static int read_box_hdr(int32_t fd, uint64_t at, uint64_t lim, uint8_t *buf,
                        uint32_t *out_ty, uint64_t *out_hdr, uint64_t *out_sz) {
    if (at + 8ull > lim || !read_at(fd, at, buf, 8u)) return 0;
    uint32_t sz32 = rd_be32(buf), ty = rd_be32(buf + 4u);
    uint64_t hdr = 8ull, sz = (uint64_t)sz32;
    if (sz32 == 1u) {
        if (at + 16ull > lim || !read_at(fd, at + 8ull, buf, 8u)) return 0;
        hdr = 16ull; sz = rd_be64(buf);
    } else if (sz32 == 0u) {
        sz = lim - at;
    }
    if (sz < hdr || sz > (lim - at)) return 0;
    *out_ty = ty; *out_hdr = hdr; *out_sz = sz;
    return 1;
}

static int find_box(int32_t fd, uint64_t from, uint64_t to, uint8_t *buf,
                    uint32_t want, uint64_t *pay_off, uint64_t *pay_sz) {
    uint64_t at = from;
    for (uint32_t i = 0u; i < 64u && at + 8ull <= to; i++) {
        uint32_t ty = 0u;
        uint64_t hdr = 0ull, sz = 0ull;
        if (!read_box_hdr(fd, at, to, buf, &ty, &hdr, &sz)) return 0;
        if (ty == want) { *pay_off = at + hdr; *pay_sz = sz - hdr; return 1; }
        at += sz;
    }
    return 0;
}

static void parse_vide_trak(int32_t fd, uint64_t pay, uint64_t psz, uint8_t *buf, GyroMovInfo *info) {
    uint64_t md_o = 0ull, md_s = 0ull, hd_o = 0ull, hd_s = 0ull;
    if (!find_box(fd, pay, pay + psz, buf, FOURCC('m', 'd', 'i', 'a'), &md_o, &md_s) ||
        !find_box(fd, md_o, md_o + md_s, buf, FOURCC('h', 'd', 'l', 'r'), &hd_o, &hd_s) ||
        hd_s < 12ull || !read_at(fd, hd_o, buf, 12u) ||
        rd_be32(buf + 8u) != FOURCC('v', 'i', 'd', 'e'))
        return;
    uint64_t o = 0ull, s = 0ull, st_o = 0ull, st_s = 0ull;
    if (find_box(fd, pay, pay + psz, buf, FOURCC('t', 'k', 'h', 'd'), &o, &s) && s >= 84ull) {
        uint32_t rlen = (s >= 96ull) ? 96u : 84u;
        if (read_at(fd, o, buf, rlen)) {
            uint32_t wo = (buf[0] == 1u) ? 88u : 76u;
            if (wo + 8u <= rlen) {
                uint32_t w = rd_be32(buf + wo) >> 16, h = rd_be32(buf + wo + 4u) >> 16;
                if (w >= 640u && w <= 8192u && h >= 360u && h <= 8192u) { info->width = w; info->height = h; }
            }
        }
    }
    if (find_box(fd, md_o, md_o + md_s, buf, FOURCC('m', 'd', 'h', 'd'), &o, &s) && s >= 20ull) {
        uint32_t rlen = (s >= 24ull) ? 24u : 20u;
        if (read_at(fd, o, buf, rlen))
            info->vts = (buf[0] == 1u && rlen >= 24u) ? rd_be32(buf + 20u) : rd_be32(buf + 12u);
    }
    if (find_box(fd, md_o, md_o + md_s, buf, FOURCC('m', 'i', 'n', 'f'), &o, &s) &&
        find_box(fd, o, o + s, buf, FOURCC('s', 't', 'b', 'l'), &st_o, &st_s)) {
        if (find_box(fd, st_o, st_o + st_s, buf, FOURCC('s', 't', 't', 's'), &o, &s) &&
            s >= 16ull && read_at(fd, o, buf, 16u))
            info->vdelta = rd_be32(buf + 12u);
        if (find_box(fd, st_o, st_o + st_s, buf, FOURCC('s', 't', 's', 'z'), &o, &s) &&
            s >= 12ull && read_at(fd, o, buf, 12u))
            info->nf = rd_be32(buf + 8u);
    }
}

static void parse_mvhd(int32_t fd, uint64_t pay, uint64_t psz, uint8_t *buf, GyroMovInfo *info) {
    if (psz < 100ull) return;
    uint32_t rlen = (psz >= 112ull) ? 112u : 100u;
    if (!read_at(fd, pay, buf, rlen)) return;
    if (buf[0] == 0u) {
        info->movie_ts = rd_be32(buf + 12u);
        info->movie_dur = rd_be32(buf + 16u);
        info->next_tid = rd_be32(buf + 96u);
    } else if (buf[0] == 1u && rlen >= 112u) {
        info->movie_ts = rd_be32(buf + 20u);
        info->movie_dur = rd_be32(buf + 28u);
        info->next_tid = rd_be32(buf + 108u);
    }
}

static int parse_stock_mov_hdr(int32_t fd, uint64_t eof_off, uint8_t *buf, GyroMovInfo *info) {
    info->movie_ts = 0u; info->movie_dur = 0u; info->next_tid = 0u;
    info->width = 1920u; info->height = 1080u;
    info->vts = 0u; info->vdelta = 0u; info->nf = 0u;
    if (eof_off < 64ull) return 0;
    uint32_t ty0 = 0u;
    uint64_t hdr0 = 0ull, sz0 = 0ull, moov_off = 0ull, moov_sz = 0ull;
    if (!read_box_hdr(fd, 0ull, eof_off, buf, &ty0, &hdr0, &sz0) ||
        ty0 != FOURCC('f', 't', 'y', 'p') ||
        !find_box(fd, sz0, eof_off, buf, FOURCC('m', 'o', 'o', 'v'), &moov_off, &moov_sz))
        return 0;

    uint64_t moov_end = moov_off + moov_sz, at = moov_off;
    for (uint32_t i = 0u; i < 64u && at + 8ull <= moov_end; i++) {
        uint32_t ty = 0u;
        uint64_t hdr = 0ull, sz = 0ull;
        if (!read_box_hdr(fd, at, moov_end, buf, &ty, &hdr, &sz)) break;
        uint64_t pay = at + hdr, psz = sz - hdr;
        if (ty == FOURCC('m', 'v', 'h', 'd')) parse_mvhd(fd, pay, psz, buf, info);
        else if (ty == FOURCC('t', 'r', 'a', 'k') && info->nf == 0u) parse_vide_trak(fd, pay, psz, buf, info);
        at += sz;
    }
    return (info->nf >= 1u && info->nf <= 500000u && info->vts > 0u &&
            info->vdelta > 0u && info->next_tid >= 2u);
}

static uint32_t build_gpmd_trak(uint8_t *dst, const GyroMovInfo *info, uint64_t data_off) {
    uint8_t *p = dst, *trak, *mdia, *minf, *stbl, *t, *u, *v;
    uint32_t n = info->nf;
    uint64_t md_dur = (uint64_t)n * (uint64_t)info->vdelta;
#define BOX_OPEN(var, a, b, c, d) do { (var) = p; p = wr_be32(wr_be32(p, 0u), FOURCC(a, b, c, d)); } while (0)
#define BOX_CLOSE(var)            wr_be32((var), (uint32_t)(p - (var)))
    BOX_OPEN(trak, 't', 'r', 'a', 'k');
    BOX_OPEN(t, 't', 'k', 'h', 'd');
    p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, 0u);
    p = wr_be32(p, info->next_tid); p = wr_be32(p, 0u); p = wr_be32(p, info->movie_dur);
    p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, 0u);
    p = wr_be32(p, 0x00010000u); p = wr_be32(p, 0u); p = wr_be32(p, 0u);
    p = wr_be32(p, 0u); p = wr_be32(p, 0x00010000u); p = wr_be32(p, 0u);
    p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, (1u << 30));
    p = wr_be32(p, 0u); p = wr_be32(p, 0u);
    BOX_CLOSE(t);
    BOX_OPEN(mdia, 'm', 'd', 'i', 'a');
    BOX_OPEN(t, 'm', 'd', 'h', 'd');
    if (md_dur > UINT32_MAX) {
        p = wr_be32(p, 0x01000000u); p = wr_be32(p, 0u); p = wr_be32(p, 0u);
        p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, info->vts);
        p = wr_be32(p, (uint32_t)(md_dur >> 32)); p = wr_be32(p, (uint32_t)md_dur);
    } else {
        p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, 0u);
        p = wr_be32(p, info->vts); p = wr_be32(p, (uint32_t)md_dur);
    }
    p = wr_be32(p, 0x55C40000u);
    BOX_CLOSE(t);
    BOX_OPEN(t, 'h', 'd', 'l', 'r');
    p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, FOURCC('m', 'e', 't', 'a'));
    p = wr_be32(p, 0u); p = wr_be32(p, 0u); p = wr_be32(p, 0u);
    static const char k_hdlr_name[] = "GyroflowTelemetry";
    for (uint32_t i = 0u; i < (uint32_t)sizeof(k_hdlr_name); i++) *p++ = (uint8_t)k_hdlr_name[i];
    BOX_CLOSE(t);
    BOX_OPEN(minf, 'm', 'i', 'n', 'f');
    BOX_OPEN(t, 'n', 'm', 'h', 'd'); p = wr_be32(p, 0u); BOX_CLOSE(t);
    BOX_OPEN(t, 'd', 'i', 'n', 'f');
    BOX_OPEN(u, 'd', 'r', 'e', 'f'); p = wr_be32(p, 0u); p = wr_be32(p, 1u);
    BOX_OPEN(v, 'u', 'r', 'l', ' '); p = wr_be32(p, 1u); BOX_CLOSE(v);
    BOX_CLOSE(u); BOX_CLOSE(t);
    BOX_OPEN(stbl, 's', 't', 'b', 'l');
    BOX_OPEN(t, 's', 't', 's', 'd'); p = wr_be32(p, 0u); p = wr_be32(p, 1u);
    BOX_OPEN(u, 'g', 'p', 'm', 'd'); p = wr_be32(p, 0u); p = wr_be32(p, 1u); BOX_CLOSE(u);
    BOX_CLOSE(t);
    BOX_OPEN(t, 's', 't', 't', 's'); p = wr_be32(p, 0u); p = wr_be32(p, 1u);
    p = wr_be32(p, n); p = wr_be32(p, info->vdelta); BOX_CLOSE(t);
    BOX_OPEN(t, 's', 't', 's', 'c'); p = wr_be32(p, 0u); p = wr_be32(p, 1u);
    p = wr_be32(p, 1u); p = wr_be32(p, n); p = wr_be32(p, 1u); BOX_CLOSE(t);
    BOX_OPEN(t, 's', 't', 's', 'z'); p = wr_be32(p, 0u);
    p = wr_be32(p, GYRO_PROTO_SLOT_BYTES); p = wr_be32(p, n); BOX_CLOSE(t);
    BOX_OPEN(t, 'c', 'o', '6', '4'); p = wr_be32(p, 0u); p = wr_be32(p, 1u);
    p = wr_be32(p, (uint32_t)(data_off >> 32)); p = wr_be32(p, (uint32_t)data_off);
    BOX_CLOSE(t);
    BOX_CLOSE(stbl); BOX_CLOSE(minf); BOX_CLOSE(mdia); BOX_CLOSE(trak);
#undef BOX_OPEN
#undef BOX_CLOSE
    return (uint32_t)(p - dst);
}

static int gyr_peek(GyroCtx *ctx, GyrRec *out) {
    GyroEmbedState *e = &ctx->emb;
    if (e->has_peek) { *out = e->peek; return 1; }
    if (e->rd_eof) return 0;
    if (e->rd_pos + (uint32_t)sizeof(GyrRec) > e->rd_len) {
        uint32_t actual = 0u;
        fw_flush((uint64_t)(uintptr_t)ctx->rd_buf, GYRO_IO_BUF_SIZE);
        (void)gyro_card_read(e->gyr_fd, ctx->rd_buf, GYRO_IO_BUF_SIZE, &actual);
        fw_flush((uint64_t)(uintptr_t)ctx->rd_buf, GYRO_IO_BUF_SIZE);
        e->rd_pos = 0u;
        e->rd_len = actual & ~15u;
        if (e->rd_len < (uint32_t)sizeof(GyrRec)) { e->rd_eof = 1; return 0; }
    }
    const GyrRec *src = (const GyrRec *)(ctx->rd_buf + e->rd_pos);
    e->peek = *src;
    e->rd_pos += (uint32_t)sizeof(GyrRec);
    e->has_peek = 1;
    *out = e->peek;
    return 1;
}

static void build_proto_slot(uint8_t *slot, GyroCtx *ctx, uint32_t k,
                             uint64_t f_start, uint64_t f_next, uint32_t readout_us) {
    const GyroMovInfo *info = &ctx->emb.info;
    uint8_t *p = slot, *lim = slot + GYRO_PROTO_SLOT_BYTES - 4u;
    p = pb_str(p, 1u, "GyroflowProtobuf");
    p = pb_u32(p, 2u, 1u);
    if (k == 0u) {
        uint8_t *h = pb_open(p, 3u);
        uint8_t *b = pb_open(h, 1u);
        p = pb_str(b, 1u, "Nikon");
        p = pb_str(p, 2u, "Z 50II");
        p = pb_str(p, 4u, "C1.03 fenestra");
        p = pb_u32(p, 7u, Z502_SENSOR_PITCH_NM);
        p = pb_u32(p, 8u, Z502_SENSOR_PITCH_NM);
        p = pb_u32(p, 9u, Z502_SENSOR_W);
        p = pb_u32(p, 10u, Z502_SENSOR_H);
        p = pb_f32_bits(p, 11u, f32_from_ratio(153, 100u));
        p = pb_str(p, 13u, gyro_orientation_str(ctx->clip_orient));
        p = pb_close(b, p);

        b = pb_open(p, 2u);
        p = pb_u32(b, 1u, info->width);
        p = pb_u32(p, 2u, info->height);
        uint64_t dur_us = ((uint64_t)info->nf * (uint64_t)info->vdelta * 1000000ull) / (uint64_t)info->vts;
        p = pb_f64_bits(p, 3u, f64_from_i64((int64_t)dur_us));
        uint32_t fps_f32 = f32_from_ratio((int64_t)info->vts, (uint64_t)info->vdelta);
        p = pb_f32_bits(p, 4u, fps_f32);
        p = pb_f32_bits(p, 5u, fps_f32);
        p = pb_f32_bits(p, 6u, fps_f32);
        p = pb_u32(p, 8u, 200u);
        p = pb_f64_bits(p, 11u, f64_from_i64((int64_t)readout_us));
        p = pb_close(b, p);
        p = pb_close(h, p);
    }

    uint8_t *f = pb_open(p, 4u);
    p = pb_f64_bits(f, 1u, f64_from_i64((int64_t)f_start));
    p = pb_f64_bits(f, 2u, f64_from_i64((int64_t)(f_start + (uint64_t)readout_us)));
    p = pb_u32(p, 3u, k + 1u);
    p = pb_f32_bits(p, 12u, 0u);
    p = pb_f32_bits(p, 13u, f32_from_ratio(Z502_CROP_Y, 1u));
    p = pb_f32_bits(p, 14u, f32_from_ratio(Z502_CROP_W, 1u));
    p = pb_f32_bits(p, 15u, f32_from_ratio(Z502_CROP_H, 1u));

    GyrRec rec;
    while (gyr_peek(ctx, &rec)) {
        if (rec.dt_us >= f_next) break;
        ctx->emb.has_peek = 0;
        if (p + 27 > lim) continue;
        int64_t mdx = ((int64_t)rec.gx * 2000LL) / 131LL - (int64_t)ctx->clip_bias_mdps[0];
        int64_t mdy = ((int64_t)rec.gy * 2000LL) / 131LL - (int64_t)ctx->clip_bias_mdps[1];
        int64_t mdz = ((int64_t)rec.gz * 2000LL) / 131LL - (int64_t)ctx->clip_bias_mdps[2];
        p = pb_var(p, (17u << 3) | 2u);
        p = pb_var(p, 24u);
        p = pb_f64_bits(p, 1u, f64_from_i64((int64_t)rec.dt_us));
        p = pb_f32_bits(p, 2u, f32_from_ratio(mdx, 1000u));
        p = pb_f32_bits(p, 3u, f32_from_ratio(mdy, 1000u));
        p = pb_f32_bits(p, 4u, f32_from_ratio(mdz, 1000u));
    }
    p = pb_close(f, p);

    uint32_t rem = (uint32_t)((slot + GYRO_PROTO_SLOT_BYTES) - p);
    if (rem == 131u) {
        p = pb_var(p, (101u << 3) | 2u);
        *p++ = 0u;
        rem -= 3u;
    }
    p = pb_var(p, (100u << 3) | 2u);
    rem -= 2u;
    if (rem - 1u < 128u) {
        *p++ = (uint8_t)(rem - 1u);
        rem -= 1u;
    } else {
        uint32_t plen = rem - 2u;
        *p++ = (uint8_t)((plen & 0x7Fu) | 0x80u);
        *p++ = (uint8_t)(plen >> 7);
        rem = plen;
    }
    while (rem-- > 0u) *p++ = 0u;
}

static int write_all(int32_t fd, uint8_t *buf, uint32_t len) {
    uint32_t actual = 0u;
    fw_flush((uint64_t)(uintptr_t)buf, (len + 63u) & ~63u);
    int32_t rc = gyro_card_write(fd, buf, len, &actual);
    return (rc >= 0 && actual == len) ? 1 : 0;
}

int gyro_embed_begin(GyroCtx *ctx, int32_t mov_fd) {
    GyroEmbedState *e = &ctx->emb;
    e->active = 0; e->mov_fd = mov_fd; e->gyr_fd = -1;
    e->frame_idx = 0u; e->rd_pos = 0u; e->rd_len = 0u; e->rd_eof = 0; e->has_peek = 0;
    int64_t eof_pos = 0;
    if (gyro_card_seek64(mov_fd, 0, 2u, &eof_pos) == 0 || eof_pos < 0x10000) return 0;
    e->eof_off = (uint64_t)eof_pos;
    if (!parse_stock_mov_hdr(mov_fd, e->eof_off, ctx->rd_buf, &e->info)) return 0;
    int64_t end_chk = 0;
    if (gyro_card_seek64(mov_fd, (int64_t)e->eof_off, 0u, &end_chk) == 0) return 0;
    int32_t gyr_fd = gyro_card_open(ctx->gyr_path, 0u, 0u);
    if (gyr_fd < 0) return 0;
    e->gyr_fd = gyr_fd;
    e->readout_us = (e->info.width >= 3840u) ? Z502_READOUT_4K_US : Z502_READOUT_HD_US;
    uint64_t mdat_total = 16ull + (uint64_t)e->info.nf * (uint64_t)GYRO_PROTO_SLOT_BYTES;
    uint8_t *p = ctx->io_buf;
    p = wr_be32(p, 1u);
    p = wr_be32(p, FOURCC('m', 'd', 'a', 't'));
    p = wr_be32(p, (uint32_t)(mdat_total >> 32));
    p = wr_be32(p, (uint32_t)mdat_total);
    if (!write_all(mov_fd, ctx->io_buf, 16u)) {
        (void)gyro_card_close(gyr_fd);
        e->gyr_fd = -1;
        return 0;
    }
    e->active = 1;
    return 1;
}

int gyro_embed_step(GyroCtx *ctx, uint32_t max_frames) {
    GyroEmbedState *e = &ctx->emb;
    if (!e->active) return -1;
    uint32_t done = 0u, io_pos = 0u;
    while (e->frame_idx < e->info.nf && done < max_frames) {
        uint32_t k = e->frame_idx;
        uint64_t f_start = ((uint64_t)k * (uint64_t)e->info.vdelta * 1000000ull) / (uint64_t)e->info.vts;
        uint64_t f_next = ((uint64_t)(k + 1u) * (uint64_t)e->info.vdelta * 1000000ull) / (uint64_t)e->info.vts;
        if (k + 1u == e->info.nf) f_next += 20000ull;
        build_proto_slot(ctx->io_buf + io_pos, ctx, k, f_start, f_next, e->readout_us);
        io_pos += GYRO_PROTO_SLOT_BYTES;
        e->frame_idx++; done++;
        if (io_pos + GYRO_PROTO_SLOT_BYTES > GYRO_IO_BUF_SIZE) {
            if (!write_all(e->mov_fd, ctx->io_buf, io_pos)) return -1;
            io_pos = 0u;
        }
    }
    if (io_pos > 0u && !write_all(e->mov_fd, ctx->io_buf, io_pos)) return -1;
    return (e->frame_idx >= e->info.nf) ? 1 : 0;
}

int gyro_embed_finish(GyroCtx *ctx) {
    GyroEmbedState *e = &ctx->emb;
    int ok = 0;
    if (e->active) {
        uint32_t trak_sz = build_gpmd_trak(ctx->io_buf + 8u, &e->info, e->eof_off + 16ull);
        (void)wr_be32(ctx->io_buf, 8u + trak_sz);
        (void)wr_be32(ctx->io_buf + 4u, FOURCC('m', 'o', 'o', 'v'));
        ok = write_all(e->mov_fd, ctx->io_buf, 8u + trak_sz);
        if (ok) e->active = 0;
    }
    gyro_embed_abort(ctx);
    return ok;
}

void gyro_embed_abort(GyroCtx *ctx) {
    GyroEmbedState *e = &ctx->emb;
    if (e->active && e->mov_fd >= 0) {
        int64_t cur_eof = 0, back = 0;
        if (gyro_card_seek64(e->mov_fd, 0, 2u, &cur_eof) != 0 && (uint64_t)cur_eof > e->eof_off) {
            uint64_t extra = (uint64_t)cur_eof - e->eof_off;
            if (extra >= 16ull && gyro_card_seek64(e->mov_fd, (int64_t)e->eof_off, 0u, &back) != 0) {
                uint8_t *p = ctx->io_buf;
                p = wr_be32(p, 1u);
                p = wr_be32(p, FOURCC('f', 'r', 'e', 'e'));
                p = wr_be32(p, (uint32_t)(extra >> 32));
                p = wr_be32(p, (uint32_t)extra);
                (void)write_all(e->mov_fd, ctx->io_buf, 16u);
            }
        }
    }
    if (e->gyr_fd >= 0) { (void)gyro_card_close(e->gyr_fd); e->gyr_fd = -1; }
    if (e->mov_fd >= 0) { (void)gyro_card_close(e->mov_fd); e->mov_fd = -1; }
    e->active = 0;
    if (ctx->gyr_path[0] != '\0') (void)gyro_card_unlink(ctx->gyr_path);
}
