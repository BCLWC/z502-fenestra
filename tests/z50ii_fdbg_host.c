/* Pure-C host test for Z50II FDBG v2 guarded FENESTRA\ card-FS bridge. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "z502_fdbg.h"
#include "fenestra_ptp.h"

static unsigned char ascii_lower(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}
static int test_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = ascii_lower((unsigned char)*a++);
        unsigned char cb = ascii_lower((unsigned char)*b++);
        if (ca != cb) return (int)ca - (int)cb;
    }
    return (int)ascii_lower((unsigned char)*a) - (int)ascii_lower((unsigned char)*b);
}
static int test_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned char ca = ascii_lower((unsigned char)a[i]);
        unsigned char cb = ascii_lower((unsigned char)b[i]);
        if (ca != cb || !ca) return (int)ca - (int)cb;
    }
    return 0;
}
static const char *test_strcasestr(const char *haystack, const char *needle) {
    size_t nlen = strlen(needle);
    if (!nlen) return haystack;
    for (const char *p = haystack; *p; ++p)
        if (test_strncasecmp(p, needle, nlen) == 0) return p;
    return NULL;
}

void *fx_memset(void *dst, int c, size_t n) { return memset(dst, c, n); }
int fx_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

enum { MAX_FILES = 16, MAX_BYTES = 65536 };
typedef struct {
    int used;
    char path[128];
    uint8_t data[MAX_BYTES];
    uint32_t size;
    uint32_t attr;
} VFile;

typedef struct {
    VFile files[MAX_FILES];
    int open_fd;
    int open_idx;
    uint32_t open_pos;
    int dir_open;
    uint32_t dir_idx;
    char dir_prefix[128];
    int dev_mode;
    int mounted;
    uint32_t payload_limit;
    int corrupt_readback;
    int fail_write_once;
    int fail_rename_to_target;
    uint32_t hot_state;
    uint32_t hot_result;
    int hot_req_calls;
    int themes_dir_exists;
    int mkdir_calls;
} VCtx;

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint32_t crc32_buf(const uint8_t *p, uint32_t n) {
    uint32_t c = UINT32_MAX;
    for (uint32_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (uint32_t b = 0; b < 8; ++b)
            c = (c >> 1) ^ ((0u - (c & 1u)) & 0xedb88320u);
    }
    return ~c;
}

static int find_file(VCtx *v, const char *path) {
    for (int i = 0; i < MAX_FILES; ++i)
        if (v->files[i].used && test_strcasecmp(v->files[i].path, path) == 0)
            return i;
    return -1;
}

static int32_t v_open(void *ctx, const char *path, uint32_t flags, uint32_t attr) {
    (void)attr;
    VCtx *v = ctx;
    if (v->open_fd >= 0) return -1;
    if (test_strncasecmp(path, "A:\\FENESTRA\\THEMES\\", 19) == 0 && !v->themes_dir_exists) return -1;
    int idx = find_file(v, path);
    if (flags == 0u) {
        if (idx < 0) return -1;
    } else {
        if (idx < 0) {
            for (int i = 0; i < MAX_FILES; ++i)
                if (!v->files[i].used) { idx = i; break; }
            if (idx < 0) return -1;
            memset(&v->files[idx], 0, sizeof(v->files[idx]));
            v->files[idx].used = 1;
            snprintf(v->files[idx].path, sizeof(v->files[idx].path), "%s", path);
        }
        v->files[idx].size = 0;
    }
    v->open_fd = 3;
    v->open_idx = idx;
    v->open_pos = 0;
    return v->open_fd;
}

static uint32_t v_read(void *ctx, int32_t fd, void *dst, uint32_t bytes, uint32_t *done) {
    VCtx *v = ctx;
    if (fd != v->open_fd || v->open_idx < 0) return 1u;
    VFile *f = &v->files[v->open_idx];
    uint32_t rem = (v->open_pos < f->size) ? (f->size - v->open_pos) : 0u;
    uint32_t n = rem < bytes ? rem : bytes;
    if (n) {
        memcpy(dst, f->data + v->open_pos, n);
        if (v->corrupt_readback) ((uint8_t *)dst)[0] ^= 0x55u;
        v->open_pos += n;
    }
    *done = n;
    return 0u;
}

static uint32_t v_write(void *ctx, int32_t fd, const void *src, uint32_t bytes, uint32_t *done) {
    VCtx *v = ctx;
    if (fd != v->open_fd || v->open_idx < 0) return 1u;
    if (v->fail_write_once) { v->fail_write_once = 0; return 1u; }
    VFile *f = &v->files[v->open_idx];
    if (v->open_pos + bytes > MAX_BYTES) return 1u;
    memcpy(f->data + v->open_pos, src, bytes);
    v->open_pos += bytes;
    if (v->open_pos > f->size) f->size = v->open_pos;
    *done = bytes;
    return 0u;
}

static uint32_t v_close(void *ctx, int32_t fd) {
    VCtx *v = ctx;
    if (fd != v->open_fd) return 1u;
    v->open_fd = -1;
    v->open_idx = -1;
    v->open_pos = 0;
    return 0u;
}

static uint32_t v_unlink(void *ctx, const char *path) {
    VCtx *v = ctx;
    int idx = find_file(v, path);
    if (idx < 0) return 1u;
    v->files[idx].used = 0;
    return 0u;
}

static uint32_t v_rename(void *ctx, const char *old_p, const char *new_p) {
    VCtx *v = ctx;
    if (v->fail_rename_to_target && test_strcasestr(old_p, "_FDBG.TMP") != NULL) {
        v->fail_rename_to_target = 0;
        return 1u;
    }
    int idx = find_file(v, old_p);
    if (idx < 0) return 1u;
    snprintf(v->files[idx].path, sizeof(v->files[idx].path), "%s", new_p);
    return 0u;
}

static uint32_t v_dir_open(void *ctx, const char *path, int32_t *fd) {
    VCtx *v = ctx;
    if (v->dir_open) return 1u;
    v->dir_open = 1;
    v->dir_idx = 0;
    snprintf(v->dir_prefix, sizeof(v->dir_prefix), "%s\\", path);
    *fd = 9;
    return 0u;
}

static uint32_t v_dir_next(void *ctx, int32_t fd, char name_out[48], uint64_t *size_out, uint32_t *attr_out) {
    VCtx *v = ctx;
    if (!v->dir_open || fd != 9) return 2u;
    size_t pl = strlen(v->dir_prefix);
    while (v->dir_idx < MAX_FILES) {
        VFile *f = &v->files[v->dir_idx++];
        if (!f->used) continue;
        if (test_strncasecmp(f->path, v->dir_prefix, pl) != 0) continue;
        const char *rest = f->path + pl;
        if (strchr(rest, '\\')) continue;
        snprintf(name_out, 48, "%s", rest);
        *size_out = f->size;
        *attr_out = f->attr;
        return 0u;
    }
    return 1u;
}

static uint32_t v_dir_close(void *ctx, int32_t fd) {
    VCtx *v = ctx;
    if (!v->dir_open || fd != 9) return 1u;
    v->dir_open = 0;
    return 0u;
}

static char v_drive(void *ctx) { (void)ctx; return 'A'; }
static int v_dev(void *ctx) { return ((VCtx *)ctx)->dev_mode; }
static int v_mounted(void *ctx) { return ((VCtx *)ctx)->mounted; }
static uint32_t v_limit(void *ctx) { return ((VCtx *)ctx)->payload_limit; }

static uint32_t v_hot_req(void *ctx, uint32_t mode, const char *target) {
    (void)mode; (void)target;
    ++((VCtx *)ctx)->hot_req_calls;
    return 0u;
}
static void v_hot_stat(void *ctx, uint32_t *hs, uint32_t *hr, uint32_t *hu, uint32_t *hf, uint32_t *hsk) {
    VCtx *v = ctx;
    *hs = v->hot_state; *hr = v->hot_result; *hu = 0u; *hf = 0u; *hsk = 0u;
}

static uint32_t v_mkdir(void *ctx, const char *path) {
    VCtx *v = ctx;
    ++v->mkdir_calls;
    if (test_strcasecmp(path, "A:\\FENESTRA\\THEMES") == 0) { v->themes_dir_exists = 1; return 0u; }
    return 1u;
}
static void v_pool_stat(void *ctx, uint32_t out[8]) {
    (void)ctx;
    out[0] = 6000000u; out[1] = 4000000u;
    out[2] = 3000000u; out[3] = 2500000u;
    out[4] = 1048576u; out[5] = 786432u;
    out[6] = 11u << 20; out[7] = 4u << 20;
}
static uint32_t v_cave_probe(void *ctx, uint8_t *out, uint32_t out_cap, uint32_t *out_count) {
    (void)ctx;
    uint32_t need = 3u * FX_Z502_FDBG_CAVE_RECORD;
    if (out_cap < need) return 0u;
    memset(out, 0, need);
    put32(out + 16, 819u); put32(out + 20, 0xfu);
    put32(out + 64 + 16, 910u); put32(out + 64 + 20, 0xfu);
    put32(out + 128 + 16, 6912u); put32(out + 128 + 20, 0u);
    *out_count = 3u;
    return need;
}
static void v_cave_stat(void *ctx, uint32_t out[8]) {
    (void)ctx;
    out[0] = 1u; out[1] = 3604480u; out[2] = 3500000u; out[3] = 3499936u;
    out[4] = 104480u; out[5] = 200000u; out[6] = 2u; out[7] = 5u;
}
static Z502FdbgIO make_io(void) {
    return (Z502FdbgIO){
        v_open, v_read, v_write, v_close, v_unlink, v_rename,
        v_dir_open, v_dir_next, v_dir_close, v_drive, v_dev, v_mounted, v_limit,
        v_hot_req, v_hot_stat, 0, v_mkdir, v_pool_stat, v_cave_probe, v_cave_stat
    };
}

static uint32_t g_req_id;
static uint32_t send_cmd(Z502FdbgState *st, const Z502FdbgIO *io, VCtx *v,
                         uint32_t op, uint32_t arg0, uint32_t arg1,
                         const void *payload, uint32_t plen,
                         uint8_t *out, uint32_t out_cap,
                         uint32_t *r_arg0, uint32_t *r_arg1, uint32_t *r_plen) {
    uint8_t req[20000];
    memcpy(req, "FDBG", 4);
    put32(req + 4, FX_Z502_FDBG_VERSION);
    put32(req + 8, op);
    put32(req + 12, ++g_req_id);
    put32(req + 16, arg0);
    put32(req + 20, arg1);
    put32(req + 24, plen);
    put32(req + 28, 0);
    if (plen) memcpy(req + 32, payload, plen);
    uint32_t out_n = 0;
    assert(z502_fdbg_handle(st, io, v, req, 32 + plen, out, out_cap, &out_n) == FX_PTP_OK);
    assert(out_n >= 32 && memcmp(out, "FDBR", 4) == 0);
    assert(get32(out + 8) == op && get32(out + 12) == g_req_id);
    uint32_t dp = get32(out + 28);
    assert(out_n == 32 + dp);
    if (r_arg0) *r_arg0 = get32(out + 20);
    if (r_arg1) *r_arg1 = get32(out + 24);
    if (r_plen) *r_plen = dp;
    return get32(out + 16);
}

static void seed(VCtx *v, const char *path, const uint8_t *data, uint32_t n) {
    for (int i = 0; i < MAX_FILES; ++i) {
        if (!v->files[i].used) {
            v->files[i].used = 1;
            snprintf(v->files[i].path, sizeof(v->files[i].path), "%s", path);
            memcpy(v->files[i].data, data, n);
            v->files[i].size = n;
            return;
        }
    }
    assert(0);
}

int main(void) {
    static VCtx v;
    memset(&v, 0, sizeof(v));
    v.open_fd = -1;
    v.open_idx = -1;
    v.mounted = 1;
    v.payload_limit = FX_Z502_PTP_EXT_PAYLOAD;
    Z502FdbgIO io = make_io();
    Z502FdbgState st;
    z502_fdbg_init(&st);
    uint8_t out[20000];
    uint32_t a0, a1, pn;

    /* Denied when Developer Mode is off. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_STATUS, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_DENIED);
    v.dev_mode = 1;

    /* Status OK with 12288 chunk on 16 KiB extended buffer. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_STATUS, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(pn == 32 && get32(out + 32 + 8) == FX_Z502_FDBG_MAX_CHUNK);

    /* WRITE_MEMORY always denied. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_WRITE_MEMORY, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_DENIED);

    /* Path safety checks. */
    const char *bad_paths[] = {
        "../BOOT.BIN", "PLUGINS/../BOOT.BIN", "A:\\FENESTRA\\BOOT.BIN",
        "OTHER/FOO.WLM", "PLUGINS/FOO.EXE", "PLUGINS/_FDBG.TMP", "PLUGINS/_FDBG.BAK",
        "/PLUGINS/A.WLM", "PLUGINS/A.WLM/", "LUTS/中文.CUBE",
    };
    for (size_t i = 0; i < sizeof(bad_paths) / sizeof(bad_paths[0]); ++i) {
        assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_BEGIN, 0, 0,
                        bad_paths[i], (uint32_t)strlen(bad_paths[i]), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_PATH);
    }

    /* Seed protected files and test delete refusal. */
    static const uint8_t boot_blob[] = "STOCK-BOOT-DATA!";
    seed(&v, "A:\\FENESTRA\\BOOT.BIN", boot_blob, sizeof(boot_blob));
    seed(&v, "A:\\FENESTRA\\PORTS\\P_824B1C.BIN", boot_blob, sizeof(boot_blob));
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_DELETE, 0, 0, "BOOT.BIN", 8, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_DENIED);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_DELETE, 0, 0, "PORTS/P_824B1C.BIN", 18, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_DENIED);

    /* Write a 20 KiB plugin in multiple chunks, verify on-card CRC readback & atomic rename. */
    uint8_t blob[20480];
    for (uint32_t i = 0; i < sizeof(blob); ++i) blob[i] = (uint8_t)(i * 37u + 11u);
    uint32_t crc = crc32_buf(blob, sizeof(blob));
    const char *target = "PLUGINS/TEST.WLM";
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, sizeof(blob), crc, target, (uint32_t)strlen(target), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    uint32_t chunk = a0;
    assert(chunk == FX_Z502_FDBG_MAX_CHUNK);
    for (uint32_t off = 0; off < sizeof(blob); off += chunk) {
        uint32_t n = sizeof(blob) - off;
        if (n > chunk) n = chunk;
        assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_CHUNK, off, 0, blob + off, n, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    }
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_COMMIT, crc, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(a0 == sizeof(blob) && a1 == crc);

    /* Read back TEST.WLM in 1 KiB mode to verify small-buffer fallback too. */
    v.payload_limit = FX_PTP_PAYLOAD;
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_BEGIN, 0, 0, target, (uint32_t)strlen(target), out, 1024, &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    uint32_t rchunk = a0;
    assert(rchunk == FX_PTP_PAYLOAD - 32);
    uint8_t got_buf[20480];
    uint32_t roff = 0;
    for (;;) {
        assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_CHUNK, roff, rchunk, 0, 0, out, 1024, &a0, &a1, &pn) == FX_Z502_FDBG_OK);
        if (pn) { memcpy(got_buf + roff, out + 32, pn); roff += pn; }
        assert(a1 == crc32_buf(got_buf, roff));
        if (a0 == 1u) break;
    }
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_END, 0, 0, 0, 0, out, 1024, &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(roff == sizeof(blob) && a0 == sizeof(blob) && a1 == crc && memcmp(got_buf, blob, sizeof(blob)) == 0);

    /* Corrupt readback during COMMIT must keep old TEST.WLM intact and remove _FDBG.TMP. */
    uint8_t bad[1024];
    memset(bad, 0xaa, sizeof(bad));
    uint32_t bad_crc = crc32_buf(bad, sizeof(bad));
    v.corrupt_readback = 1;
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, sizeof(bad), bad_crc, target, (uint32_t)strlen(target), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_CHUNK, 0, 0, bad, sizeof(bad), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_COMMIT, bad_crc, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_CRC);
    v.corrupt_readback = 0;
    assert(find_file(&v, "A:\\FENESTRA\\PLUGINS\\_FDBG.TMP") < 0);
    int ti = find_file(&v, "A:\\FENESTRA\\PLUGINS\\TEST.WLM");
    assert(ti >= 0 && v.files[ti].size == sizeof(blob) && memcmp(v.files[ti].data, blob, sizeof(blob)) == 0);

    /* Rename failure during COMMIT must roll back target from _FDBG.BAK and remove temp/bak. */
    v.fail_rename_to_target = 1;
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, sizeof(bad), bad_crc, target, (uint32_t)strlen(target), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_CHUNK, 0, 0, bad, sizeof(bad), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_COMMIT, bad_crc, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_IO);
    assert(find_file(&v, "A:\\FENESTRA\\PLUGINS\\_FDBG.TMP") < 0);
    assert(find_file(&v, "A:\\FENESTRA\\PLUGINS\\_FDBG.BAK") < 0);
    ti = find_file(&v, "A:\\FENESTRA\\PLUGINS\\TEST.WLM");
    assert(ti >= 0 && v.files[ti].size == sizeof(blob) && memcmp(v.files[ti].data, blob, sizeof(blob)) == 0);

    /* Deferred abort_req performs zero card I/O in request_abort and cleans up on tick. */
    z502_fdbg_tick(&st, &io, &v, 100u, 2u, 1);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, sizeof(bad), bad_crc, target, (uint32_t)strlen(target), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(st.wr_active && v.open_fd >= 0);
    z502_fdbg_request_abort(&st);
    assert(st.wr_active && v.open_fd >= 0); /* No card I/O happened in request_abort. */
    z502_fdbg_tick(&st, &io, &v, 100u, 2u, 1);
    assert(!st.wr_active && v.open_fd < 0 && find_file(&v, "A:\\FENESTRA\\PLUGINS\\_FDBG.TMP") < 0);

    /* Session/generation change auto-aborts orphaned transfer so next session avoids ERR_STATE. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_BEGIN, 0, 0, target, (uint32_t)strlen(target), out, 1024, &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(st.rd_active && v.open_fd >= 0);
    z502_fdbg_tick(&st, &io, &v, 101u, 2u, 1);
    assert(!st.rd_active && v.open_fd < 0);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_BEGIN, 0, 0, target, (uint32_t)strlen(target), out, 1024, &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    z502_fdbg_tick(&st, &io, &v, 101u, 3u, 1);
    assert(!st.rd_active && v.open_fd < 0);

    /* Mid-write dev_mode off / abort cleans up temp file. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, sizeof(bad), bad_crc, target, (uint32_t)strlen(target), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    v.dev_mode = 0;
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_CHUNK, 0, 0, bad, 100, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_DENIED);
    assert(!st.wr_active && find_file(&v, "A:\\FENESTRA\\PLUGINS\\_FDBG.TMP") < 0);
    v.dev_mode = 1;

    /* Paginated FS_LIST with tiny output buffer (2 records per page). */
    seed(&v, "A:\\FENESTRA\\PLUGINS\\A.WLM", bad, 10);
    seed(&v, "A:\\FENESTRA\\PLUGINS\\B.WLM", bad, 20);
    uint32_t seen_total = 0, list_off = 0;
    for (;;) {
        assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_LIST, list_off, 0, "PLUGINS", 7, out, 32 + 2 * 64, &a0, &a1, &pn) == FX_Z502_FDBG_OK);
        seen_total += a0;
        list_off += a0;
        if (!a1) break;
    }
    assert(seen_total == 3u);

    /* Bidirectional mutex: hot-reload busy blocks FDBG file ops while STATUS/HOT_STATUS stay OK. */
    v.hot_state = 2u; v.hot_result = 1u;
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_STATUS, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_HOT_STATUS, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_BEGIN, 0, 0, "PLUGINS/A.WLM", 13, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_STATE);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, 10, 0, "PLUGINS/A.WLM", 13, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_STATE);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_DELETE, 0, 0, "PLUGINS/A.WLM", 13, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_STATE);
    v.hot_state = 0u; v.hot_result = 0u;

    /* Bidirectional mutex: active FDBG read/write blocks HOT_RELOAD and HOT_UNLOAD. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_BEGIN, 0, 0, "PLUGINS/A.WLM", 13, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_HOT_RELOAD, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_STATE);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_HOT_UNLOAD, 0, 0, "A.WLM", 5, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_STATE);
    assert(v.hot_req_calls == 0);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_READ_END, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, 10, 0, "PLUGINS/C.WLM", 13, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_HOT_RELOAD, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_STATE);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_HOT_UNLOAD, 0, 0, "A.WLM", 5, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_STATE);
    assert(v.hot_req_calls == 0);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_ABORT, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_HOT_RELOAD, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(v.hot_req_calls == 1);

    /* THEMES .FTH allowlist + auto-mkdir on missing directory; reject wrong extension. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, 8, 0, "THEMES/BAD.BIN", 14, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_PATH);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_BEGIN, 8, 0, "THEMES/BLUE.FTH", 15, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(v.themes_dir_exists == 1 && v.mkdir_calls == 1);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_WRITE_ABORT, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);

    /* Delete TEST.WLM succeeds. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_FS_DELETE, 0, 0, target, (uint32_t)strlen(target), out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(find_file(&v, "A:\\FENESTRA\\PLUGINS\\TEST.WLM") < 0);

    /* POOL_STAT returns Pool 0 + Pool 1 watermarks and session_heap_left. */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_POOL_STAT, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(pn == 32u && get32(out + 32) == 6000000u && get32(out + 40) == 3000000u && get32(out + 52) == 786432u);

    /* CAVE_PROBE returns read-only MMU/memory probe records (rejects non-zero args). */
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_CAVE_PROBE, 1, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_ERR_ARGUMENT);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_CAVE_PROBE, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(a0 == 3u && a1 == FX_Z502_FDBG_CAVE_RECORD && pn == 192u && get32(out + 32 + 16) == 819u && get32(out + 32 + 64 + 16) == 910u);
    assert(send_cmd(&st, &io, &v, FX_Z502_FDBG_CAVE_STAT, 0, 0, 0, 0, out, sizeof(out), &a0, &a1, &pn) == FX_Z502_FDBG_OK);
    assert(pn == 32u && get32(out + 32) == 1u && get32(out + 36) == 3604480u);

    puts("z50ii_fdbg_host PASS");
    return 0;
}
