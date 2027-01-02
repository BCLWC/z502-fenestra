/* Z50II C1.03 FDBG v2 guarded FENESTRA\ card-FS bridge over USB/PTP (op = 10).
 * Zero .data/.bss: mutable state resides in FxZ63FeatureState.fdbg. */
#include "z502_fdbg.h"
#include "fenestra_ptp.h"
#include "fenestra_memory.h"

typedef struct {
    Z502FdbgState *st;
    const Z502FdbgIO *io;
    void *ctx;
    uint32_t op, req_id, arg0, arg1, plen, out_cap, max_chunk;
    const uint8_t *payload;
    uint8_t *out;
    uint32_t *out_bytes;
    int mounted;
    char drive;
} FdbgReq;

static uint32_t fdbg_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void fdbg_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void fdbg_put64(uint8_t *p, uint64_t v) {
    fdbg_put32(p, (uint32_t)v); fdbg_put32(p + 4u, (uint32_t)(v >> 32));
}
static uint32_t fdbg_crc_step(uint32_t crc, const uint8_t *data, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (uint32_t b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & UINT32_C(0xedb88320));
    }
    return crc;
}
static char fdbg_upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c; }
static int fdbg_strieq(const char *a, const char *b) {
    for (;;) { char ca = fdbg_upper(*a++), cb = fdbg_upper(*b++); if (ca != cb) return 0; if (!ca) return 1; }
}
static uint32_t fdbg_strlen(const char *s) { uint32_t n = 0u; while (s && s[n]) ++n; return n; }
static void fdbg_copy_str(char *dst, uint32_t cap, const char *src) {
    if (!cap) return;
    uint32_t i = 0u; while (src && src[i] && i + 1u < cap) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}
static int fdbg_has_ext(const char *name, const char *ext) {
    uint32_t nl = fdbg_strlen(name), el = fdbg_strlen(ext);
    return nl > el && fdbg_strieq(name + nl - el, ext);
}
static int fdbg_name_valid(const char *s, uint32_t len) {
    if (!len || len >= FX_Z502_FDBG_NAME_MAX || s[0] == '.' || s[len - 1u] == '.' || s[len - 1u] == ' ') return 0;
    for (uint32_t i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c > 0x7eu || c == '\\' || c == '/' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return 0;
    }
    return 1;
}
static int fdbg_subdir_id(const char *sub) {
    if (!sub || !sub[0]) return 0;
    if (fdbg_strieq(sub, "PORTS")) return 1;
    if (fdbg_strieq(sub, "PLUGINS")) return 2;
    if (fdbg_strieq(sub, "SND") || fdbg_strieq(sub, "SHUTTER_SOUND")) return 3;
    if (fdbg_strieq(sub, "LUTS")) return 4;
    if (fdbg_strieq(sub, "AI_MODELS")) return 5;
    if (fdbg_strieq(sub, "FONTS")) return 6;
    if (fdbg_strieq(sub, "THEMES")) return 7;
    return -1;
}
static int fdbg_ext_allowed(int dir_id, const char *name) {
    if (fdbg_strieq(name, "_FDBG.TMP") || fdbg_strieq(name, "_FDBG.BAK")) return 0;
    switch (dir_id) {
    case 0: return fdbg_has_ext(name, ".BIN") || fdbg_has_ext(name, ".CFG") || fdbg_has_ext(name, ".CSV") ||
                   fdbg_has_ext(name, ".TXT") || fdbg_has_ext(name, ".LOG");
    case 1: case 5: return fdbg_has_ext(name, ".BIN");
    case 2: return fdbg_has_ext(name, ".WLM") || fdbg_has_ext(name, ".JSON");
    case 3: return fdbg_has_ext(name, ".WAV") || fdbg_has_ext(name, ".TXT");
    case 4: return fdbg_has_ext(name, ".CUBE") || fdbg_has_ext(name, ".CUB") || fdbg_has_ext(name, ".TXT");
    case 6: return fdbg_has_ext(name, ".HIF") || fdbg_has_ext(name, ".TTF");
    case 7: return fdbg_has_ext(name, ".FTH");
    default: return 0;
    }
}
static int fdbg_protected_from_delete(int dir_id, const char *name) {
    return (dir_id == 0 && fdbg_strieq(name, "BOOT.BIN")) ||
           (dir_id == 1 && fdbg_strieq(name, "P_824B1C.BIN"));
}
static int fdbg_normalize_dir(const char *raw, uint32_t raw_len, char drive,
                              int *out_id, char out_path[FX_Z502_FDBG_PATH_MAX]) {
    if (raw_len > FX_Z502_FDBG_NAME_MAX) return 0;
    char sub[FX_Z502_FDBG_NAME_MAX + 1u];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < raw_len; ++i) {
        char c = raw[i];
        if (!c || c == '\\' || c == '/') return 0;
        sub[n++] = fdbg_upper(c);
    }
    sub[n] = '\0';
    int id = fdbg_subdir_id(sub);
    if (id < 0) return 0;
    static const char prefix[] = "A:\\FENESTRA";
    uint32_t p = 0u;
    while (prefix[p]) { out_path[p] = prefix[p]; ++p; }
    out_path[0] = drive;
    if (id > 0) {
        out_path[p++] = '\\';
        for (uint32_t i = 0u; i < n; ++i) {
            if (p + 1u >= FX_Z502_FDBG_PATH_MAX) return 0;
            out_path[p++] = sub[i];
        }
    }
    out_path[p] = '\0';
    if (out_id) *out_id = id;
    return 1;
}
static int fdbg_split_rel(const char *raw, uint32_t len, int *dir_id,
                          char sub[FX_Z502_FDBG_NAME_MAX + 1u],
                          char base[FX_Z502_FDBG_NAME_MAX]) {
    if (!len || len >= FX_Z502_FDBG_PATH_MAX || raw[0] == '/' || raw[0] == '\\' ||
        raw[len - 1u] == '/' || raw[len - 1u] == '\\') return 0;
    uint32_t sep = UINT32_MAX;
    for (uint32_t i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)raw[i];
        if (c < 0x20u || c > 0x7eu) return 0;
        if (c == '/' || c == '\\') { if (sep != UINT32_MAX) return 0; sep = i; }
    }
    const char *bp = raw; uint32_t bl = len; sub[0] = '\0';
    if (sep != UINT32_MAX) {
        if (!sep || sep >= FX_Z502_FDBG_NAME_MAX) return 0;
        for (uint32_t i = 0u; i < sep; ++i) sub[i] = fdbg_upper(raw[i]);
        sub[sep] = '\0'; bp = raw + sep + 1u; bl = len - sep - 1u;
    }
    int id = fdbg_subdir_id(sub);
    if (id < 0 || !fdbg_name_valid(bp, bl)) return 0;
    for (uint32_t i = 0u; i < bl; ++i) base[i] = bp[i];
    base[bl] = '\0';
    if (!fdbg_ext_allowed(id, base)) return 0;
    *dir_id = id;
    return 1;
}
static int fdbg_normalize_file(const char *raw, uint32_t raw_len, char drive,
                               int *out_dir_id, char out_base[FX_Z502_FDBG_NAME_MAX],
                               char out_path[FX_Z502_FDBG_PATH_MAX],
                               char out_tmp[FX_Z502_FDBG_PATH_MAX]) {
    char sub[FX_Z502_FDBG_NAME_MAX + 1u]; int dir_id = -1;
    if (!fdbg_split_rel(raw, raw_len, &dir_id, sub, out_base)) return 0;
    static const char prefix[] = "A:\\FENESTRA\\";
    uint32_t p = 0u;
    while (prefix[p]) { out_path[p] = prefix[p]; ++p; }
    out_path[0] = drive;
    if (dir_id > 0) {
        for (uint32_t i = 0u; sub[i]; ++i) {
            if (p + 2u >= FX_Z502_FDBG_PATH_MAX) return 0;
            out_path[p++] = sub[i];
        }
        out_path[p++] = '\\';
    }
    uint32_t dir_end = p, bl = fdbg_strlen(out_base);
    if (p + bl + 1u > FX_Z502_FDBG_PATH_MAX) return 0;
    for (uint32_t i = 0u; i < bl; ++i) out_path[p++] = out_base[i];
    out_path[p] = '\0';
    if (out_tmp) {
        static const char tmp_name[] = "_FDBG.TMP";
        if (dir_end + (uint32_t)sizeof(tmp_name) > FX_Z502_FDBG_PATH_MAX) return 0;
        for (uint32_t i = 0u; i < dir_end; ++i) out_tmp[i] = out_path[i];
        for (uint32_t i = 0u; i < (uint32_t)sizeof(tmp_name); ++i) out_tmp[dir_end + i] = tmp_name[i];
    }
    if (out_dir_id) *out_dir_id = dir_id;
    return 1;
}
static uint32_t fdbg_max_chunk(const Z502FdbgIO *io, void *ctx, uint32_t out_cap) {
    uint32_t limit = io->payload_limit ? io->payload_limit(ctx) : FX_PTP_PAYLOAD;
    if (limit > out_cap) limit = out_cap;
    if (limit <= FX_Z502_FDBG_HEADER) return 0u;
    uint32_t avail = limit - FX_Z502_FDBG_HEADER;
    return avail > FX_Z502_FDBG_MAX_CHUNK ? FX_Z502_FDBG_MAX_CHUNK : avail;
}
static uint32_t fdbg_reply(uint8_t *out, uint32_t op, uint32_t req_id, uint32_t status,
                           uint32_t arg0, uint32_t arg1, uint32_t plen, uint32_t *out_bytes) {
    out[0] = 'F'; out[1] = 'D'; out[2] = 'B'; out[3] = 'R';
    fdbg_put32(out + 4u, FX_Z502_FDBG_VERSION); fdbg_put32(out + 8u, op);
    fdbg_put32(out + 12u, req_id); fdbg_put32(out + 16u, status);
    fdbg_put32(out + 20u, arg0); fdbg_put32(out + 24u, arg1); fdbg_put32(out + 28u, plen);
    *out_bytes = FX_Z502_FDBG_HEADER + plen;
    return FX_PTP_OK;
}
static uint32_t fdbg_ok(const FdbgReq *r, uint32_t a0, uint32_t a1, uint32_t plen) {
    ++r->st->ops_ok;
    return fdbg_reply(r->out, r->op, r->req_id, FX_Z502_FDBG_OK, a0, a1, plen, r->out_bytes);
}
static uint32_t fdbg_err(const FdbgReq *r, uint32_t code, uint32_t a0) {
    return fdbg_reply(r->out, r->op, r->req_id, code, a0, 0u, 0u, r->out_bytes);
}
static int fdbg_hot_busy(const Z502FdbgIO *io, void *ctx) {
    if (!io->hot_status) return 0;
    uint32_t hs = 0u, hr = 0u, hu = 0u, hf = 0u, hsk = 0u;
    io->hot_status(ctx, &hs, &hr, &hu, &hf, &hsk);
    return hs != 0u || hr == 1u;
}

void z502_fdbg_init(Z502FdbgState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    atomic_init(&st->abort_req, 0u);
    st->rd_fd = -1; st->wr_fd = -1;
}
void z502_fdbg_request_abort(Z502FdbgState *st) {
    if (st) atomic_store_explicit(&st->abort_req, 1u, memory_order_release);
}
void z502_fdbg_abort_all(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx) {
    if (!st) return;
    if (st->rd_active) {
        if (io && io->close && st->rd_fd >= 0) (void)io->close(ctx, st->rd_fd);
        st->rd_active = 0u; st->rd_fd = -1; st->rd_offset = st->rd_crc = 0u;
    }
    if (st->wr_active) {
        if (io && io->close && st->wr_fd >= 0) (void)io->close(ctx, st->wr_fd);
        if (io && io->unlink && st->wr_tmp[0]) (void)io->unlink(ctx, st->wr_tmp);
        st->wr_active = 0u; st->wr_fd = -1;
        st->wr_expected = st->wr_written = st->wr_expected_crc = st->wr_crc = 0u;
        st->wr_target[0] = '\0'; st->wr_tmp[0] = '\0';
    }
}
void z502_fdbg_tick(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx,
                    uint64_t session, uint32_t generation, int enabled) {
    if (!st || !io) return;
    int dev_on = io->dev_mode_on ? io->dev_mode_on(ctx) : 0;
    int abort_req = atomic_exchange_explicit(&st->abort_req, 0u, memory_order_acq_rel) != 0u;
    int changed = (session != st->last_session) || (generation != st->last_generation);
    st->last_session = session; st->last_generation = generation;
    if ((abort_req || !enabled || !dev_on || changed) && (st->rd_active || st->wr_active))
        z502_fdbg_abort_all(st, io, ctx);
}
static uint32_t fdbg_verify_tmp(const Z502FdbgIO *io, void *ctx, const char *tmp_path,
                                uint32_t expected_bytes, uint32_t expected_crc) {
    int32_t fd = io->open(ctx, tmp_path, 0u, 0u);
    if (fd < 0) return FX_Z502_FDBG_ERR_IO;
    uint8_t buf[2048]; uint32_t total = 0u, crc = UINT32_MAX, err = FX_Z502_FDBG_OK;
    for (;;) {
        uint32_t got = 0u;
        if (io->read(ctx, fd, buf, (uint32_t)sizeof(buf), &got)) { err = FX_Z502_FDBG_ERR_IO; break; }
        if (!got) break;
        if (got > (uint32_t)sizeof(buf) || total > expected_bytes || got > expected_bytes - total) {
            err = FX_Z502_FDBG_ERR_CRC; break;
        }
        crc = fdbg_crc_step(crc, buf, got); total += got;
    }
    (void)io->close(ctx, fd);
    if (err != FX_Z502_FDBG_OK) return err;
    return (total == expected_bytes && (~crc) == expected_crc) ? FX_Z502_FDBG_OK : FX_Z502_FDBG_ERR_CRC;
}
static uint32_t fdbg_op_status(const FdbgReq *r) {
    if (r->plen != 0u || r->out_cap < FX_Z502_FDBG_HEADER + 32u) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
    uint32_t flags = FX_Z502_FDBG_FLAG_DEV_MODE;
    if (r->mounted) flags |= FX_Z502_FDBG_FLAG_CARD_MOUNTED;
    if (r->st->ext_attached) flags |= FX_Z502_FDBG_FLAG_EXT_BUFFERS;
    if (r->st->rd_active) flags |= FX_Z502_FDBG_FLAG_READ_ACTIVE;
    if (r->st->wr_active) flags |= FX_Z502_FDBG_FLAG_WRITE_ACTIVE;
    uint8_t *p = r->out + FX_Z502_FDBG_HEADER;
    fdbg_put32(p + 0u, FX_Z502_FDBG_VERSION); fdbg_put32(p + 4u, flags);
    fdbg_put32(p + 8u, r->max_chunk); fdbg_put32(p + 12u, (uint32_t)(unsigned char)r->drive);
    fdbg_put32(p + 16u, r->st->ops_ok); fdbg_put32(p + 20u, r->st->ops_denied);
    fdbg_put32(p + 24u, r->st->bytes_read); fdbg_put32(p + 28u, r->st->bytes_written);
    return fdbg_ok(r, 0u, 0u, 32u);
}
static uint32_t fdbg_op_stat8(const FdbgReq *r, void (*fn)(void *, uint32_t[8])) {
    if (!fn) return fdbg_err(r, FX_Z502_FDBG_ERR_UNSUPPORTED, 0u);
    if (r->plen != 0u || r->out_cap < FX_Z502_FDBG_HEADER + 32u) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
    uint32_t v[8] = {0}; fn(r->ctx, v);
    for (uint32_t i = 0u; i < 8u; ++i) fdbg_put32(r->out + FX_Z502_FDBG_HEADER + i * 4u, v[i]);
    return fdbg_ok(r, 0u, 0u, 32u);
}
static uint32_t fdbg_op_cave_probe(const FdbgReq *r) {
    if (!r->io->cave_probe) return fdbg_err(r, FX_Z502_FDBG_ERR_UNSUPPORTED, 0u);
    if (r->plen || r->arg0 || r->arg1) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
    uint32_t cnt = 0u, cap = r->out_cap - FX_Z502_FDBG_HEADER, n = r->io->cave_probe(r->ctx, r->out + FX_Z502_FDBG_HEADER, cap, &cnt);
    return (!n || n > cap) ? fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u) : fdbg_ok(r, cnt, FX_Z502_FDBG_CAVE_RECORD, n);
}
static uint32_t fdbg_op_list(const FdbgReq *r) {
    char path[FX_Z502_FDBG_PATH_MAX];
    if (!fdbg_normalize_dir((const char *)r->payload, r->plen, r->drive, 0, path))
        return fdbg_err(r, FX_Z502_FDBG_ERR_PATH, 0u);
    int32_t dfd = -1; uint32_t rc = r->io->dir_open(r->ctx, path, &dfd);
    if (rc == UINT32_C(0x80000010)) return fdbg_ok(r, 0u, 0u, 0u);
    if (rc || dfd < 0) return fdbg_err(r, FX_Z502_FDBG_ERR_NOT_FOUND, 0u);
    uint32_t cap = (r->out_cap - FX_Z502_FDBG_HEADER) / FX_Z502_FDBG_DIR_RECORD;
    if (!cap) { (void)r->io->dir_close(r->ctx, dfd); return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u); }
    uint32_t idx = 0u, emitted = 0u, more = 0u; uint8_t *dst = r->out + FX_Z502_FDBG_HEADER;
    for (;;) {
        char name[FX_Z502_FDBG_NAME_MAX] = {0}; uint64_t fsz = 0u; uint32_t attr = 0u;
        uint32_t nr = r->io->dir_next(r->ctx, dfd, name, &fsz, &attr);
        if (nr == 1u) break;
        if (nr) { (void)r->io->dir_close(r->ctx, dfd); return fdbg_err(r, FX_Z502_FDBG_ERR_IO, 0u); }
        if (!name[0] || (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2])))) continue;
        if (idx++ < r->arg0) continue;
        if (emitted >= cap) { more = 1u; break; }
        uint8_t *rec = dst + emitted * FX_Z502_FDBG_DIR_RECORD;
        memset(rec, 0, FX_Z502_FDBG_DIR_RECORD);
        fdbg_copy_str((char *)rec, FX_Z502_FDBG_NAME_MAX, name);
        fdbg_put64(rec + 48u, fsz); fdbg_put32(rec + 56u, attr); ++emitted;
    }
    (void)r->io->dir_close(r->ctx, dfd);
    return fdbg_ok(r, emitted, more, emitted * FX_Z502_FDBG_DIR_RECORD);
}
static uint32_t fdbg_op_read_begin(const FdbgReq *r) {
    if (r->st->rd_active || r->st->wr_active || fdbg_hot_busy(r->io, r->ctx))
        return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    char base[FX_Z502_FDBG_NAME_MAX], path[FX_Z502_FDBG_PATH_MAX];
    if (!fdbg_normalize_file((const char *)r->payload, r->plen, r->drive, 0, base, path, 0))
        return fdbg_err(r, FX_Z502_FDBG_ERR_PATH, 0u);
    int32_t fd = r->io->open(r->ctx, path, 0u, 0u);
    if (fd < 0) return fdbg_err(r, FX_Z502_FDBG_ERR_NOT_FOUND, 0u);
    r->st->rd_active = 1u; r->st->rd_fd = fd; r->st->rd_offset = 0u; r->st->rd_crc = UINT32_MAX;
    return fdbg_ok(r, r->max_chunk, 0u, 0u);
}
static uint32_t fdbg_op_read_chunk(const FdbgReq *r) {
    if (!r->st->rd_active || r->plen != 0u) return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    if (r->arg0 != r->st->rd_offset) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, r->st->rd_offset);
    uint32_t want = r->arg1 && r->arg1 <= r->max_chunk ? r->arg1 : r->max_chunk, got = 0u;
    if (r->io->read(r->ctx, r->st->rd_fd, r->out + FX_Z502_FDBG_HEADER, want, &got) || got > want) {
        z502_fdbg_abort_all(r->st, r->io, r->ctx); return fdbg_err(r, FX_Z502_FDBG_ERR_IO, 0u);
    }
    if (got) {
        r->st->rd_crc = fdbg_crc_step(r->st->rd_crc, r->out + FX_Z502_FDBG_HEADER, got);
        r->st->rd_offset += got; r->st->bytes_read += got;
    }
    return fdbg_ok(r, got == 0u ? 1u : 0u, ~r->st->rd_crc, got);
}
static uint32_t fdbg_op_read_end(const FdbgReq *r) {
    if (!r->st->rd_active) return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    uint32_t total = r->st->rd_offset, crc = ~r->st->rd_crc;
    (void)r->io->close(r->ctx, r->st->rd_fd);
    r->st->rd_active = 0u; r->st->rd_fd = -1; r->st->rd_offset = r->st->rd_crc = 0u;
    return fdbg_ok(r, total, crc, 0u);
}
static uint32_t fdbg_op_write_begin(const FdbgReq *r) {
    if (r->st->rd_active || r->st->wr_active || fdbg_hot_busy(r->io, r->ctx))
        return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    if (r->arg0 > FX_Z502_FDBG_MAX_FILE_BYTES) return fdbg_err(r, FX_Z502_FDBG_ERR_LIMIT, FX_Z502_FDBG_MAX_FILE_BYTES);
    char base[FX_Z502_FDBG_NAME_MAX], target[FX_Z502_FDBG_PATH_MAX], tmp[FX_Z502_FDBG_PATH_MAX];
    if (!fdbg_normalize_file((const char *)r->payload, r->plen, r->drive, 0, base, target, tmp))
        return fdbg_err(r, FX_Z502_FDBG_ERR_PATH, 0u);
    (void)r->io->unlink(r->ctx, tmp);
    int32_t fd = r->io->open(r->ctx, tmp, 0x101u, 0u);
    if (fd < 0 && r->io->mkdir) {
        char dir[FX_Z502_FDBG_PATH_MAX];
        uint32_t last = 0u;
        for (uint32_t i = 0u; tmp[i]; ++i) if (tmp[i] == '\\') last = i;
        if (last > 2u && last < sizeof(dir)) {
            for (uint32_t i = 0u; i < last; ++i) dir[i] = tmp[i];
            dir[last] = '\0';
            (void)r->io->mkdir(r->ctx, dir);
            fd = r->io->open(r->ctx, tmp, 0x101u, 0u);
        }
    }
    if (fd < 0) return fdbg_err(r, FX_Z502_FDBG_ERR_IO, 0u);
    r->st->wr_active = 1u; r->st->wr_fd = fd; r->st->wr_expected = r->arg0;
    r->st->wr_written = 0u; r->st->wr_expected_crc = r->arg1; r->st->wr_crc = UINT32_MAX;
    fdbg_copy_str(r->st->wr_target, sizeof(r->st->wr_target), target);
    fdbg_copy_str(r->st->wr_tmp, sizeof(r->st->wr_tmp), tmp);
    return fdbg_ok(r, r->max_chunk, 0u, 0u);
}
static uint32_t fdbg_op_write_chunk(const FdbgReq *r) {
    if (!r->st->wr_active || fdbg_hot_busy(r->io, r->ctx)) return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    if (r->arg0 != r->st->wr_written || r->plen > r->st->wr_expected - r->st->wr_written)
        return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, r->st->wr_written);
    for (uint32_t off = 0u; off < r->plen; ) {
        uint32_t wrote = 0u;
        if (r->io->write(r->ctx, r->st->wr_fd, r->payload + off, r->plen - off, &wrote) ||
            !wrote || wrote > r->plen - off) {
            z502_fdbg_abort_all(r->st, r->io, r->ctx); return fdbg_err(r, FX_Z502_FDBG_ERR_IO, 0u);
        }
        off += wrote;
    }
    r->st->wr_crc = fdbg_crc_step(r->st->wr_crc, r->payload, r->plen);
    r->st->wr_written += r->plen; r->st->bytes_written += r->plen;
    return fdbg_ok(r, r->st->wr_written, ~r->st->wr_crc, 0u);
}
static uint32_t fdbg_op_write_commit(const FdbgReq *r) {
    if (!r->st->wr_active || r->plen != 0u || fdbg_hot_busy(r->io, r->ctx))
        return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    uint32_t written = r->st->wr_written, expected = r->st->wr_expected;
    uint32_t exp_crc = r->st->wr_expected_crc, run_crc = ~r->st->wr_crc;
    char target[FX_Z502_FDBG_PATH_MAX], tmp[FX_Z502_FDBG_PATH_MAX], bak[FX_Z502_FDBG_PATH_MAX];
    fdbg_copy_str(target, sizeof(target), r->st->wr_target);
    fdbg_copy_str(tmp, sizeof(tmp), r->st->wr_tmp);
    uint32_t close_rc = r->io->close(r->ctx, r->st->wr_fd);
    r->st->wr_active = 0u; r->st->wr_fd = -1;
    r->st->wr_expected = r->st->wr_written = r->st->wr_expected_crc = r->st->wr_crc = 0u;
    r->st->wr_target[0] = '\0'; r->st->wr_tmp[0] = '\0';
    if (close_rc) { (void)r->io->unlink(r->ctx, tmp); return fdbg_err(r, FX_Z502_FDBG_ERR_IO, 0u); }
    if (written != expected || run_crc != exp_crc || r->arg0 != exp_crc) {
        (void)r->io->unlink(r->ctx, tmp);
        return fdbg_reply(r->out, r->op, r->req_id, FX_Z502_FDBG_ERR_CRC, written, run_crc, 0u, r->out_bytes);
    }
    uint32_t vr = fdbg_verify_tmp(r->io, r->ctx, tmp, expected, exp_crc);
    if (vr != FX_Z502_FDBG_OK) {
        (void)r->io->unlink(r->ctx, tmp);
        return fdbg_reply(r->out, r->op, r->req_id, vr, written, run_crc, 0u, r->out_bytes);
    }
    fdbg_copy_str(bak, sizeof(bak), tmp);
    uint32_t tlen = fdbg_strlen(bak);
    if (tlen >= 3u) { bak[tlen - 3u] = 'B'; bak[tlen - 2u] = 'A'; bak[tlen - 1u] = 'K'; }
    (void)r->io->unlink(r->ctx, bak);
    int had_bak = (r->io->rename(r->ctx, target, bak) == 0u);
    if (r->io->rename(r->ctx, tmp, target) != 0u) {
        if (had_bak) (void)r->io->rename(r->ctx, bak, target);
        (void)r->io->unlink(r->ctx, tmp);
        return fdbg_err(r, FX_Z502_FDBG_ERR_IO, 0u);
    }
    if (had_bak) (void)r->io->unlink(r->ctx, bak);
    return fdbg_ok(r, written, exp_crc, 0u);
}
static uint32_t fdbg_op_delete(const FdbgReq *r) {
    if (r->st->rd_active || r->st->wr_active || fdbg_hot_busy(r->io, r->ctx))
        return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    int dir_id = -1; char base[FX_Z502_FDBG_NAME_MAX], path[FX_Z502_FDBG_PATH_MAX];
    if (!fdbg_normalize_file((const char *)r->payload, r->plen, r->drive, &dir_id, base, path, 0))
        return fdbg_err(r, FX_Z502_FDBG_ERR_PATH, 0u);
    if (fdbg_protected_from_delete(dir_id, base)) {
        ++r->st->ops_denied; return fdbg_err(r, FX_Z502_FDBG_ERR_DENIED, 0u);
    }
    if (r->io->unlink(r->ctx, path) != 0u) return fdbg_err(r, FX_Z502_FDBG_ERR_NOT_FOUND, 0u);
    return fdbg_ok(r, 0u, 0u, 0u);
}
static uint32_t fdbg_op_hot(const FdbgReq *r) {
    if (r->op == FX_Z502_FDBG_HOT_STATUS) {
        if (!r->io->hot_status) return fdbg_err(r, FX_Z502_FDBG_ERR_UNSUPPORTED, 0u);
        if (r->plen != 0u || r->out_cap < FX_Z502_FDBG_HEADER + 20u) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
        uint32_t hs = 0u, hr = 0u, hu = 0u, hf = 0u, hsk = 0u;
        r->io->hot_status(r->ctx, &hs, &hr, &hu, &hf, &hsk);
        uint8_t *p = r->out + FX_Z502_FDBG_HEADER;
        fdbg_put32(p, hs); fdbg_put32(p + 4u, hr); fdbg_put32(p + 8u, hu);
        fdbg_put32(p + 12u, hf); fdbg_put32(p + 16u, hsk);
        return fdbg_ok(r, 0u, 0u, 20u);
    }
    if (r->op == FX_Z502_FDBG_HOT_LIST) {
        if (!r->io->hot_list) return fdbg_err(r, FX_Z502_FDBG_ERR_UNSUPPORTED, 0u);
        if (r->plen != 0u) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
        uint32_t cnt = 0u, more = 0u;
        uint32_t nb = r->io->hot_list(r->ctx, r->arg0, r->out + FX_Z502_FDBG_HEADER,
                                      r->out_cap - FX_Z502_FDBG_HEADER, &cnt, &more);
        return fdbg_ok(r, cnt, more, nb);
    }
    if (!r->io->hot_request) return fdbg_err(r, FX_Z502_FDBG_ERR_UNSUPPORTED, 0u);
    if (r->st->rd_active || r->st->wr_active) return fdbg_err(r, FX_Z502_FDBG_ERR_STATE, 0u);
    if (r->plen >= FX_Z502_FDBG_NAME_MAX) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
    char target[FX_Z502_FDBG_NAME_MAX];
    for (uint32_t i = 0u; i < r->plen; ++i) {
        if (!r->payload[i]) return fdbg_err(r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
        target[i] = (char)r->payload[i];
    }
    target[r->plen] = '\0';
    uint32_t rc = r->io->hot_request(r->ctx, r->op == FX_Z502_FDBG_HOT_UNLOAD ? 2u : 1u, target);
    if (rc != 0u) return fdbg_err(r, (rc == 5u || rc == 2u) ? FX_Z502_FDBG_ERR_STATE : FX_Z502_FDBG_ERR_ARGUMENT, rc);
    return fdbg_ok(r, 0u, 0u, 0u);
}

uint32_t z502_fdbg_handle(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx,
                          const uint8_t *in, uint32_t bytes,
                          uint8_t *out, uint32_t out_cap, uint32_t *out_bytes) {
    if (!out || !out_bytes || out_cap < FX_Z502_FDBG_HEADER) return FX_PTP_ARGUMENT;
    *out_bytes = 0u;
    if (!st || !io || !in || bytes < FX_Z502_FDBG_HEADER)
        return fdbg_reply(out, 0u, 0u, FX_Z502_FDBG_ERR_ARGUMENT, 0u, 0u, 0u, out_bytes);
    if (atomic_exchange_explicit(&st->abort_req, 0u, memory_order_acq_rel) != 0u)
        z502_fdbg_abort_all(st, io, ctx);
    if (memcmp(in, "FDBG", 4u) != 0)
        return fdbg_reply(out, 0u, 0u, FX_Z502_FDBG_ERR_ARGUMENT, 0u, 0u, 0u, out_bytes);
    FdbgReq r = {
        st, io, ctx, fdbg_get32(in + 8u), fdbg_get32(in + 12u), fdbg_get32(in + 16u),
        fdbg_get32(in + 20u), fdbg_get32(in + 24u), out_cap, fdbg_max_chunk(io, ctx, out_cap),
        in + FX_Z502_FDBG_HEADER, out, out_bytes,
        io->card_mounted ? io->card_mounted(ctx) : 1,
        io->active_drive ? io->active_drive(ctx) : 'A',
    };
    if (fdbg_get32(in + 4u) != FX_Z502_FDBG_VERSION || !r.req_id ||
        fdbg_get32(in + 28u) != 0u || r.plen != bytes - FX_Z502_FDBG_HEADER)
        return fdbg_err(&r, FX_Z502_FDBG_ERR_ARGUMENT, 0u);
    if (!(io->dev_mode_on ? io->dev_mode_on(ctx) : 0)) {
        z502_fdbg_abort_all(st, io, ctx); ++st->ops_denied;
        return fdbg_err(&r, FX_Z502_FDBG_ERR_DENIED, 0u);
    }
    if (r.op == FX_Z502_FDBG_WRITE_MEMORY) { ++st->ops_denied; return fdbg_err(&r, FX_Z502_FDBG_ERR_DENIED, 0u); }
    if (r.op == FX_Z502_FDBG_STATUS) return fdbg_op_status(&r);
    if (r.op == FX_Z502_FDBG_POOL_STAT) return fdbg_op_stat8(&r, r.io->pool_stat);
    if (r.op == FX_Z502_FDBG_CAVE_PROBE) return fdbg_op_cave_probe(&r);
    if (r.op == FX_Z502_FDBG_CAVE_STAT) return fdbg_op_stat8(&r, r.io->cave_stat);
    if (!r.mounted) return fdbg_err(&r, FX_Z502_FDBG_ERR_STATE, 0u);
    switch (r.op) {
    case FX_Z502_FDBG_FS_LIST:         return fdbg_op_list(&r);
    case FX_Z502_FDBG_FS_READ_BEGIN:   return fdbg_op_read_begin(&r);
    case FX_Z502_FDBG_FS_READ_CHUNK:   return fdbg_op_read_chunk(&r);
    case FX_Z502_FDBG_FS_READ_END:     return fdbg_op_read_end(&r);
    case FX_Z502_FDBG_FS_WRITE_BEGIN:  return fdbg_op_write_begin(&r);
    case FX_Z502_FDBG_FS_WRITE_CHUNK:  return fdbg_op_write_chunk(&r);
    case FX_Z502_FDBG_FS_WRITE_COMMIT: return fdbg_op_write_commit(&r);
    case FX_Z502_FDBG_FS_WRITE_ABORT:  z502_fdbg_abort_all(st, io, ctx); return fdbg_ok(&r, 0u, 0u, 0u);
    case FX_Z502_FDBG_FS_DELETE:       return fdbg_op_delete(&r);
    case FX_Z502_FDBG_HOT_RELOAD:
    case FX_Z502_FDBG_HOT_UNLOAD:
    case FX_Z502_FDBG_HOT_STATUS:
    case FX_Z502_FDBG_HOT_LIST:        return fdbg_op_hot(&r);
    default:                           return fdbg_err(&r, FX_Z502_FDBG_ERR_UNSUPPORTED, 0u);
    }
}
