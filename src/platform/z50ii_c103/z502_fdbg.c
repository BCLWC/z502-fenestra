/* Z50II C1.03 FDBG v2 guarded FENESTRA\ card-FS bridge over USB/PTP (op = 10).
 * Strictly zero .data/.bss: all mutable state resides in FxZ63FeatureState.fdbg.
 * Default-off behind Developer Mode; never exposes memory/Flash/NVM writes. */
#include "z502_fdbg.h"
#include "fenestra_ptp.h"
#include "fenestra_memory.h"

static uint32_t fdbg_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void fdbg_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static void fdbg_put64(uint8_t *p, uint64_t v) {
    fdbg_put32(p, (uint32_t)v);
    fdbg_put32(p + 4u, (uint32_t)(v >> 32));
}

static uint32_t fdbg_crc_step(uint32_t crc, const uint8_t *data, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (uint32_t b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & UINT32_C(0xedb88320));
    }
    return crc;
}

static char fdbg_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c;
}

static int fdbg_strieq(const char *a, const char *b) {
    for (;;) {
        char ca = fdbg_upper(*a++), cb = fdbg_upper(*b++);
        if (ca != cb) return 0;
        if (!ca) return 1;
    }
}

static uint32_t fdbg_strlen(const char *s) {
    uint32_t n = 0u;
    while (s && s[n]) ++n;
    return n;
}

static void fdbg_copy_str(char *dst, uint32_t cap, const char *src) {
    if (!cap) return;
    uint32_t i = 0u;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static int fdbg_has_ext(const char *name, const char *ext) {
    uint32_t nl = fdbg_strlen(name), el = fdbg_strlen(ext);
    if (nl <= el) return 0;
    return fdbg_strieq(name + nl - el, ext);
}

static int fdbg_name_valid(const char *s, uint32_t len) {
    if (!len || len >= FX_Z502_FDBG_NAME_MAX) return 0;
    if (s[0] == '.' || s[len - 1u] == '.' || s[len - 1u] == ' ') return 0;
    for (uint32_t i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c > 0x7eu) return 0;
        if (c == '\\' || c == '/' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return 0;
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
    return -1;
}

static int fdbg_ext_allowed(int dir_id, const char *name) {
    if (fdbg_strieq(name, "_FDBG.TMP") || fdbg_strieq(name, "_FDBG.BAK")) return 0;
    switch (dir_id) {
    case 0:
        return fdbg_has_ext(name, ".BIN") || fdbg_has_ext(name, ".CFG") ||
               fdbg_has_ext(name, ".CSV") || fdbg_has_ext(name, ".TXT") ||
               fdbg_has_ext(name, ".LOG");
    case 1:
        return fdbg_has_ext(name, ".BIN");
    case 2:
        return fdbg_has_ext(name, ".WLM") || fdbg_has_ext(name, ".JSON");
    case 3:
        return fdbg_has_ext(name, ".WAV") || fdbg_has_ext(name, ".TXT");
    case 4:
        return fdbg_has_ext(name, ".CUBE") || fdbg_has_ext(name, ".CUB") ||
               fdbg_has_ext(name, ".TXT");
    case 5:
        return fdbg_has_ext(name, ".BIN");
    case 6:
        return fdbg_has_ext(name, ".HIF") || fdbg_has_ext(name, ".TTF");
    default:
        return 0;
    }
}

static int fdbg_protected_from_delete(int dir_id, const char *name) {
    if (dir_id == 0 && fdbg_strieq(name, "BOOT.BIN")) return 1;
    if (dir_id == 1 && fdbg_strieq(name, "P_824B1C.BIN")) return 1;
    return 0;
}

static int fdbg_normalize_dir(const char *raw, uint32_t raw_len, char drive,
                              int *out_id, char out_path[FX_Z502_FDBG_PATH_MAX]) {
    if (raw_len > FX_Z502_FDBG_NAME_MAX) return 0;
    char sub[FX_Z502_FDBG_NAME_MAX + 1u];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < raw_len; ++i) {
        char c = raw[i];
        if (!c) return 0;
        if (c == '\\' || c == '/') return 0;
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

static int fdbg_normalize_file(const char *raw, uint32_t raw_len, char drive,
                               int *out_dir_id, char out_base[FX_Z502_FDBG_NAME_MAX],
                               char out_path[FX_Z502_FDBG_PATH_MAX],
                               char out_tmp[FX_Z502_FDBG_PATH_MAX]) {
    if (!raw_len || raw_len >= FX_Z502_FDBG_PATH_MAX) return 0;
    for (uint32_t i = 0u; i < raw_len; ++i) {
        unsigned char c = (unsigned char)raw[i];
        if (c < 0x20u || c > 0x7eu) return 0;
    }
    if (raw[0] == '/' || raw[0] == '\\' || raw[raw_len - 1u] == '/' || raw[raw_len - 1u] == '\\')
        return 0;
    uint32_t sep = UINT32_MAX;
    for (uint32_t i = 0u; i < raw_len; ++i) {
        if (raw[i] == '/' || raw[i] == '\\') {
            if (sep != UINT32_MAX) return 0;
            sep = i;
        }
    }
    char sub[FX_Z502_FDBG_NAME_MAX + 1u];
    const char *base_ptr = raw;
    uint32_t base_len = raw_len;
    sub[0] = '\0';
    if (sep != UINT32_MAX) {
        if (!sep || sep >= FX_Z502_FDBG_NAME_MAX) return 0;
        for (uint32_t i = 0u; i < sep; ++i) sub[i] = fdbg_upper(raw[i]);
        sub[sep] = '\0';
        base_ptr = raw + sep + 1u;
        base_len = raw_len - sep - 1u;
    }
    int dir_id = fdbg_subdir_id(sub);
    if (dir_id < 0) return 0;
    if (!fdbg_name_valid(base_ptr, base_len)) return 0;
    for (uint32_t i = 0u; i < base_len; ++i) out_base[i] = base_ptr[i];
    out_base[base_len] = '\0';
    if (!fdbg_ext_allowed(dir_id, out_base)) return 0;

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
    uint32_t dir_end = p;
    if (p + base_len + 1u > FX_Z502_FDBG_PATH_MAX) return 0;
    for (uint32_t i = 0u; i < base_len; ++i) out_path[p++] = out_base[i];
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

static uint32_t fdbg_reply(uint8_t *out, uint32_t op, uint32_t req_id,
                           uint32_t status, uint32_t arg0, uint32_t arg1,
                           uint32_t plen, uint32_t *out_bytes) {
    out[0] = 'F'; out[1] = 'D'; out[2] = 'B'; out[3] = 'R';
    fdbg_put32(out + 4u, FX_Z502_FDBG_VERSION);
    fdbg_put32(out + 8u, op);
    fdbg_put32(out + 12u, req_id);
    fdbg_put32(out + 16u, status);
    fdbg_put32(out + 20u, arg0);
    fdbg_put32(out + 24u, arg1);
    fdbg_put32(out + 28u, plen);
    *out_bytes = FX_Z502_FDBG_HEADER + plen;
    return FX_PTP_OK;
}

void z502_fdbg_init(Z502FdbgState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    atomic_init(&st->abort_req, 0u);
    st->rd_fd = -1;
    st->wr_fd = -1;
}

void z502_fdbg_request_abort(Z502FdbgState *st) {
    if (!st) return;
    atomic_store_explicit(&st->abort_req, 1u, memory_order_release);
}

void z502_fdbg_abort_all(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx) {
    if (!st) return;
    if (st->rd_active) {
        if (io && io->close && st->rd_fd >= 0) (void)io->close(ctx, st->rd_fd);
        st->rd_active = 0u;
        st->rd_fd = -1;
        st->rd_offset = 0u;
        st->rd_crc = 0u;
    }
    if (st->wr_active) {
        if (io && io->close && st->wr_fd >= 0) (void)io->close(ctx, st->wr_fd);
        if (io && io->unlink && st->wr_tmp[0]) (void)io->unlink(ctx, st->wr_tmp);
        st->wr_active = 0u;
        st->wr_fd = -1;
        st->wr_expected = st->wr_written = st->wr_expected_crc = st->wr_crc = 0u;
        st->wr_target[0] = '\0';
        st->wr_tmp[0] = '\0';
    }
}

void z502_fdbg_tick(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx,
                    uint64_t session, uint32_t generation, int enabled) {
    if (!st || !io) return;
    int dev_on = io->dev_mode_on ? io->dev_mode_on(ctx) : 0;
    int abort_req = atomic_exchange_explicit(&st->abort_req, 0u, memory_order_acq_rel) != 0u;
    int changed = (session != st->last_session) || (generation != st->last_generation);
    st->last_session = session;
    st->last_generation = generation;
    if ((abort_req || !enabled || !dev_on || changed) && (st->rd_active || st->wr_active))
        z502_fdbg_abort_all(st, io, ctx);
}

static uint32_t fdbg_verify_tmp(const Z502FdbgIO *io, void *ctx, const char *tmp_path,
                                uint32_t expected_bytes, uint32_t expected_crc) {
    int32_t fd = io->open(ctx, tmp_path, 0u, 0u);
    if (fd < 0) return FX_Z502_FDBG_ERR_IO;
    uint8_t buf[2048];
    uint32_t total = 0u;
    uint32_t crc = UINT32_MAX;
    uint32_t err = FX_Z502_FDBG_OK;
    for (;;) {
        uint32_t got = 0u;
        uint32_t rc = io->read(ctx, fd, buf, (uint32_t)sizeof(buf), &got);
        if (rc) { err = FX_Z502_FDBG_ERR_IO; break; }
        if (!got) break;
        if (got > (uint32_t)sizeof(buf) || total > expected_bytes || got > expected_bytes - total) {
            err = FX_Z502_FDBG_ERR_CRC;
            break;
        }
        crc = fdbg_crc_step(crc, buf, got);
        total += got;
    }
    (void)io->close(ctx, fd);
    if (err != FX_Z502_FDBG_OK) return err;
    if (total != expected_bytes || (~crc) != expected_crc) return FX_Z502_FDBG_ERR_CRC;
    return FX_Z502_FDBG_OK;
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

    uint32_t ver = fdbg_get32(in + 4u);
    uint32_t op = fdbg_get32(in + 8u);
    uint32_t req_id = fdbg_get32(in + 12u);
    uint32_t arg0 = fdbg_get32(in + 16u);
    uint32_t arg1 = fdbg_get32(in + 20u);
    uint32_t plen = fdbg_get32(in + 24u);
    uint32_t rsv = fdbg_get32(in + 28u);
    const uint8_t *payload = in + FX_Z502_FDBG_HEADER;
    if (ver != FX_Z502_FDBG_VERSION || !req_id || rsv != 0u || plen != bytes - FX_Z502_FDBG_HEADER)
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_ARGUMENT, 0u, 0u, 0u, out_bytes);

    int dev_on = io->dev_mode_on ? io->dev_mode_on(ctx) : 0;
    if (!dev_on) {
        z502_fdbg_abort_all(st, io, ctx);
        ++st->ops_denied;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_DENIED, 0u, 0u, 0u, out_bytes);
    }

    if (op == FX_Z502_FDBG_WRITE_MEMORY) {
        ++st->ops_denied;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_DENIED, 0u, 0u, 0u, out_bytes);
    }

    int mounted = io->card_mounted ? io->card_mounted(ctx) : 1;
    char drive = io->active_drive ? io->active_drive(ctx) : 'A';
    uint32_t max_chunk = fdbg_max_chunk(io, ctx, out_cap);

    if (op == FX_Z502_FDBG_STATUS) {
        if (plen != 0u || out_cap < FX_Z502_FDBG_HEADER + 32u)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_ARGUMENT, 0u, 0u, 0u, out_bytes);
        uint32_t flags = FX_Z502_FDBG_FLAG_DEV_MODE;
        if (mounted) flags |= FX_Z502_FDBG_FLAG_CARD_MOUNTED;
        if (st->ext_attached) flags |= FX_Z502_FDBG_FLAG_EXT_BUFFERS;
        if (st->rd_active) flags |= FX_Z502_FDBG_FLAG_READ_ACTIVE;
        if (st->wr_active) flags |= FX_Z502_FDBG_FLAG_WRITE_ACTIVE;
        uint8_t *p = out + FX_Z502_FDBG_HEADER;
        fdbg_put32(p + 0u, FX_Z502_FDBG_VERSION);
        fdbg_put32(p + 4u, flags);
        fdbg_put32(p + 8u, max_chunk);
        fdbg_put32(p + 12u, (uint32_t)(unsigned char)drive);
        fdbg_put32(p + 16u, st->ops_ok);
        fdbg_put32(p + 20u, st->ops_denied);
        fdbg_put32(p + 24u, st->bytes_read);
        fdbg_put32(p + 28u, st->bytes_written);
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, 0u, 0u, 32u, out_bytes);
    }

    if (!mounted)
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);

    if (op == FX_Z502_FDBG_FS_LIST) {
        char path[FX_Z502_FDBG_PATH_MAX];
        if (!fdbg_normalize_dir((const char *)payload, plen, drive, 0, path))
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_PATH, 0u, 0u, 0u, out_bytes);
        int32_t dfd = -1;
        uint32_t rc = io->dir_open(ctx, path, &dfd);
        if (rc == UINT32_C(0x80000010)) {
            ++st->ops_ok;
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, 0u, 0u, 0u, out_bytes);
        }
        if (rc || dfd < 0)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_NOT_FOUND, 0u, 0u, 0u, out_bytes);
        uint32_t cap_records = (out_cap - FX_Z502_FDBG_HEADER) / FX_Z502_FDBG_DIR_RECORD;
        if (!cap_records) {
            (void)io->dir_close(ctx, dfd);
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_ARGUMENT, 0u, 0u, 0u, out_bytes);
        }
        uint32_t idx = 0u, emitted = 0u, has_more = 0u;
        uint8_t *dst = out + FX_Z502_FDBG_HEADER;
        for (;;) {
            char name[FX_Z502_FDBG_NAME_MAX];
            uint64_t fsize = 0u;
            uint32_t fattr = 0u;
            memset(name, 0, sizeof(name));
            uint32_t nr = io->dir_next(ctx, dfd, name, &fsize, &fattr);
            if (nr == 1u) break;
            if (nr != 0u) {
                (void)io->dir_close(ctx, dfd);
                return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_IO, 0u, 0u, 0u, out_bytes);
            }
            if (!name[0] || (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))))
                continue;
            if (idx++ < arg0) continue;
            if (emitted >= cap_records) { has_more = 1u; break; }
            uint8_t *rec = dst + emitted * FX_Z502_FDBG_DIR_RECORD;
            memset(rec, 0, FX_Z502_FDBG_DIR_RECORD);
            fdbg_copy_str((char *)rec, FX_Z502_FDBG_NAME_MAX, name);
            fdbg_put64(rec + 48u, fsize);
            fdbg_put32(rec + 56u, fattr);
            ++emitted;
        }
        (void)io->dir_close(ctx, dfd);
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, emitted, has_more,
                          emitted * FX_Z502_FDBG_DIR_RECORD, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_READ_BEGIN) {
        if (st->rd_active || st->wr_active)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);
        char base[FX_Z502_FDBG_NAME_MAX], path[FX_Z502_FDBG_PATH_MAX];
        if (!fdbg_normalize_file((const char *)payload, plen, drive, 0, base, path, 0))
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_PATH, 0u, 0u, 0u, out_bytes);
        int32_t fd = io->open(ctx, path, 0u, 0u);
        if (fd < 0)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_NOT_FOUND, 0u, 0u, 0u, out_bytes);
        st->rd_active = 1u;
        st->rd_fd = fd;
        st->rd_offset = 0u;
        st->rd_crc = UINT32_MAX;
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, max_chunk, 0u, 0u, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_READ_CHUNK) {
        if (!st->rd_active || plen != 0u)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);
        if (arg0 != st->rd_offset)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_ARGUMENT, st->rd_offset, 0u, 0u, out_bytes);
        uint32_t want = arg1 ? arg1 : max_chunk;
        if (want > max_chunk) want = max_chunk;
        uint32_t got = 0u;
        uint32_t rc = io->read(ctx, st->rd_fd, out + FX_Z502_FDBG_HEADER, want, &got);
        if (rc || got > want) {
            z502_fdbg_abort_all(st, io, ctx);
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_IO, 0u, 0u, 0u, out_bytes);
        }
        if (got) {
            st->rd_crc = fdbg_crc_step(st->rd_crc, out + FX_Z502_FDBG_HEADER, got);
            st->rd_offset += got;
            st->bytes_read += got;
        }
        uint32_t eof = (got == 0u) ? 1u : 0u;
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, eof, ~st->rd_crc, got, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_READ_END) {
        if (!st->rd_active)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);
        uint32_t total = st->rd_offset, final_crc = ~st->rd_crc;
        (void)io->close(ctx, st->rd_fd);
        st->rd_active = 0u;
        st->rd_fd = -1;
        st->rd_offset = 0u;
        st->rd_crc = 0u;
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, total, final_crc, 0u, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_WRITE_BEGIN) {
        if (st->rd_active || st->wr_active)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);
        if (arg0 > FX_Z502_FDBG_MAX_FILE_BYTES)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_LIMIT, FX_Z502_FDBG_MAX_FILE_BYTES, 0u, 0u, out_bytes);
        char base[FX_Z502_FDBG_NAME_MAX];
        char target[FX_Z502_FDBG_PATH_MAX], tmp[FX_Z502_FDBG_PATH_MAX];
        if (!fdbg_normalize_file((const char *)payload, plen, drive, 0, base, target, tmp))
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_PATH, 0u, 0u, 0u, out_bytes);
        /* exFAT-safe create: unlink stale temp file then open with 0x101. */
        (void)io->unlink(ctx, tmp);
        int32_t fd = io->open(ctx, tmp, 0x101u, 0u);
        if (fd < 0)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_IO, 0u, 0u, 0u, out_bytes);
        st->wr_active = 1u;
        st->wr_fd = fd;
        st->wr_expected = arg0;
        st->wr_written = 0u;
        st->wr_expected_crc = arg1;
        st->wr_crc = UINT32_MAX;
        fdbg_copy_str(st->wr_target, sizeof(st->wr_target), target);
        fdbg_copy_str(st->wr_tmp, sizeof(st->wr_tmp), tmp);
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, max_chunk, 0u, 0u, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_WRITE_CHUNK) {
        if (!st->wr_active)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);
        if (arg0 != st->wr_written || plen > st->wr_expected - st->wr_written)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_ARGUMENT, st->wr_written, 0u, 0u, out_bytes);
        uint32_t off = 0u;
        while (off < plen) {
            uint32_t wrote = 0u;
            uint32_t rc = io->write(ctx, st->wr_fd, payload + off, plen - off, &wrote);
            if (rc || !wrote || wrote > plen - off) {
                z502_fdbg_abort_all(st, io, ctx);
                return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_IO, 0u, 0u, 0u, out_bytes);
            }
            off += wrote;
        }
        st->wr_crc = fdbg_crc_step(st->wr_crc, payload, plen);
        st->wr_written += plen;
        st->bytes_written += plen;
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, st->wr_written, ~st->wr_crc, 0u, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_WRITE_COMMIT) {
        if (!st->wr_active || plen != 0u)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);
        uint32_t written = st->wr_written, expected = st->wr_expected;
        uint32_t exp_crc = st->wr_expected_crc, run_crc = ~st->wr_crc;
        char target[FX_Z502_FDBG_PATH_MAX], tmp[FX_Z502_FDBG_PATH_MAX];
        fdbg_copy_str(target, sizeof(target), st->wr_target);
        fdbg_copy_str(tmp, sizeof(tmp), st->wr_tmp);
        uint32_t crc_rc = io->close(ctx, st->wr_fd);
        st->wr_active = 0u;
        st->wr_fd = -1;
        st->wr_expected = st->wr_written = st->wr_expected_crc = st->wr_crc = 0u;
        st->wr_target[0] = '\0';
        st->wr_tmp[0] = '\0';
        if (crc_rc) {
            (void)io->unlink(ctx, tmp);
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_IO, 0u, 0u, 0u, out_bytes);
        }
        if (written != expected || run_crc != exp_crc || arg0 != exp_crc) {
            (void)io->unlink(ctx, tmp);
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_CRC, written, run_crc, 0u, out_bytes);
        }
        uint32_t vr = fdbg_verify_tmp(io, ctx, tmp, expected, exp_crc);
        if (vr != FX_Z502_FDBG_OK) {
            (void)io->unlink(ctx, tmp);
            return fdbg_reply(out, op, req_id, vr, written, run_crc, 0u, out_bytes);
        }
        char bak[FX_Z502_FDBG_PATH_MAX];
        fdbg_copy_str(bak, sizeof(bak), tmp);
        uint32_t tlen = fdbg_strlen(bak);
        if (tlen >= 3u) {
            bak[tlen - 3u] = 'B';
            bak[tlen - 2u] = 'A';
            bak[tlen - 1u] = 'K';
        }
        (void)io->unlink(ctx, bak);
        int had_bak = (io->rename(ctx, target, bak) == 0u);
        if (io->rename(ctx, tmp, target) != 0u) {
            if (had_bak) (void)io->rename(ctx, bak, target);
            (void)io->unlink(ctx, tmp);
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_IO, 0u, 0u, 0u, out_bytes);
        }
        if (had_bak) (void)io->unlink(ctx, bak);
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, written, exp_crc, 0u, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_WRITE_ABORT) {
        z502_fdbg_abort_all(st, io, ctx);
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, 0u, 0u, 0u, out_bytes);
    }

    if (op == FX_Z502_FDBG_FS_DELETE) {
        if (st->rd_active || st->wr_active)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_STATE, 0u, 0u, 0u, out_bytes);
        int dir_id = -1;
        char base[FX_Z502_FDBG_NAME_MAX], path[FX_Z502_FDBG_PATH_MAX];
        if (!fdbg_normalize_file((const char *)payload, plen, drive, &dir_id, base, path, 0))
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_PATH, 0u, 0u, 0u, out_bytes);
        if (fdbg_protected_from_delete(dir_id, base)) {
            ++st->ops_denied;
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_DENIED, 0u, 0u, 0u, out_bytes);
        }
        if (io->unlink(ctx, path) != 0u)
            return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_NOT_FOUND, 0u, 0u, 0u, out_bytes);
        ++st->ops_ok;
        return fdbg_reply(out, op, req_id, FX_Z502_FDBG_OK, 0u, 0u, 0u, out_bytes);
    }

    return fdbg_reply(out, op, req_id, FX_Z502_FDBG_ERR_UNSUPPORTED, 0u, 0u, 0u, out_bytes);
}

#ifndef FX_Z502_FDBG_HOST_ONLY
#include "../z63_c201/z63_features.h"
#include "../common/port_card_dma.h"

#ifdef FX_CARD_PORT_INPUTS
extern int fx_card_port_card_mounted(void);
#endif

static int32_t cam_open(void *ctx, const char *path, uint32_t flags, uint32_t attr) {
    (void)ctx;
    return fx_port_card_open(path, flags, attr);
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
    (void)ctx;
    return FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
}
static uint32_t cam_unlink(void *ctx, const char *path) {
    (void)ctx;
    return fx_port_card_unlink(path);
}
static uint32_t cam_rename(void *ctx, const char *old_path, const char *new_path) {
    (void)ctx;
    return FX_PORT_FN(FX_PORT_CARD_RENAME, uint32_t (*)(const char *, const char *))(old_path, new_path);
}
static uint32_t cam_dir_open(void *ctx, const char *path, int32_t *fd) {
    (void)ctx;
    return fx_port_card_dir_open(path, fd);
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
    fdbg_copy_str(name_out, FX_Z502_FDBG_NAME_MAX, tmp);
    *size_out = (uint64_t)fdbg_get32(data + 0x218u) |
                ((uint64_t)fdbg_get32(data + 0x21cu) << 32);
    *attr_out = (uint32_t)data[0x20eu];
    return 0u;
}
static uint32_t cam_dir_close(void *ctx, int32_t fd) {
    (void)ctx;
    return FX_PORT_FN(FX_PORT_CARD_DIR_CLOSE, uint32_t (*)(int32_t))(fd);
}
static char cam_drive(void *ctx) {
    (void)ctx;
    return fx_port_active_drive();
}
static int cam_dev_mode(void *ctx) {
    FxPortState *s = (FxPortState *)ctx;
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 0;
    return atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) &&
           atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire);
}
static int cam_mounted(void *ctx) {
    (void)ctx;
#ifdef FX_CARD_PORT_INPUTS
    return fx_card_port_card_mounted();
#else
    return 1;
#endif
}
static uint32_t cam_payload_limit(void *ctx) {
    FxPortState *s = (FxPortState *)ctx;
    FxPtp *ptp = fx_port_core_ptp(s);
    return ptp ? fx_ptp_payload_limit(ptp) : FX_PTP_PAYLOAD;
}

static void cam_fill_io(Z502FdbgIO *io) {
    io->open = cam_open;
    io->read = cam_read;
    io->write = cam_write;
    io->close = cam_close;
    io->unlink = cam_unlink;
    io->rename = cam_rename;
    io->dir_open = cam_dir_open;
    io->dir_next = cam_dir_next;
    io->dir_close = cam_dir_close;
    io->active_drive = cam_drive;
    io->dev_mode_on = cam_dev_mode;
    io->card_mounted = cam_mounted;
    io->payload_limit = cam_payload_limit;
}

void fx_z502_fdbg_maybe_attach_buffers(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || fs->fdbg.ext_attached || fs->fdbg.ext_oom) return;
    FxPtp *ptp = fx_port_core_ptp(s);
    if (!ptp) return;
    uint32_t fl = FX_PTP_HEADER + FX_Z502_PTP_EXT_PAYLOAD;
    uint8_t *req = fx_port_allocate(fl);
    uint8_t *res = fx_port_allocate(fl);
    uint8_t *cmp = fx_port_allocate(fl);
    if (!req || !res || !cmp) {
        if (req) fx_port_release(req);
        if (res) fx_port_release(res);
        if (cmp) fx_port_release(cmp);
        fs->fdbg.ext_oom = 1u;
        return;
    }
    if (fx_ptp_attach_buffers(ptp, req, res, cmp, FX_Z502_PTP_EXT_PAYLOAD) == FX_PTP_OK) {
        fs->fdbg.ext_attached = 1u;
    } else {
        fx_port_release(req);
        fx_port_release(res);
        fx_port_release(cmp);
    }
}

uint32_t fx_z502_fdbg_ptp_backend(FxPortState *s, uint16_t op, const uint8_t *in,
                                  uint32_t bytes, uint8_t *out, uint32_t *count,
                                  int *handled) {
    if (op != FX_Z502_PTP_FDBG) return FX_PTP_UNSUPPORTED;
    *handled = 1;
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return FX_PTP_CLOSED;
    Z502FdbgIO io;
    cam_fill_io(&io);
    uint32_t cap = *count;
    return z502_fdbg_handle(&fs->fdbg, &io, s, in, bytes, out, cap, count);
}

void fx_z502_fdbg_on_tick(FxPortState *s, uint64_t session, uint32_t generation, int enabled) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    Z502FdbgIO io;
    cam_fill_io(&io);
    z502_fdbg_tick(&fs->fdbg, &io, s, session, generation, enabled);
}

void fx_z502_fdbg_on_revoke(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    z502_fdbg_request_abort(&fs->fdbg);
}

int fx_z502_fdbg_quiesced(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1;
    return !fs->fdbg.rd_active && !fs->fdbg.wr_active &&
           !atomic_load_explicit(&fs->fdbg.abort_req, memory_order_acquire);
}
#endif
