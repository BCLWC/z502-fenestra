/* Single-read FXBPKG01 boot package loader for fast cold boot.
 *
 * Reads <drive>:\FENESTRA\BOOTPKG.BIN in one sequential 8 KiB-bounced pass,
 * verifies the target firmware identity and full-body SHA-256, and serves both
 * discovery/preflight and EL0 worker staging directly from RAM with zero extra
 * SD card open/read/close calls. Falls back cleanly to loose files on any miss
 * or integrity error. */
#include "port_bootpkg.h"
#include "port_state.h"
#include "port_card_dma.h"
#include "fenestra_memory.h"
#include "fenestra_module.h"
#include <stdatomic.h>

static uint32_t bp_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static char bp_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int bp_same_file_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0u; i < FX_MODULE_FILE_BYTES; ++i) {
        if (bp_lower(a[i]) != bp_lower(b[i])) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static void *bp_alloc(uint32_t bytes) {
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    return FX_PORT_FN(FX_PORT_HEAP_ALLOCATE, void *(*)(uint32_t, uint32_t))(bytes, 1u);
#else
    return fx_port_allocate(bytes);
#endif
}

static void bp_free(void *p) {
    if (!p) return;
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    FX_PORT_FN(FX_PORT_HEAP_RELEASE, void (*)(void *))(p);
#else
    fx_port_release(p);
#endif
}

static int bp_parse_stem(const uint8_t raw[FX_BOOTPKG_NAME_BYTES],
                         char stem[FX_BOOTPKG_NAME_BYTES],
                         char file[FX_MODULE_FILE_BYTES]) {
    uint32_t len = 0u;
    while (len < FX_BOOTPKG_NAME_BYTES && raw[len]) {
        char c = (char)raw[len];
        int ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                 c == '_' || c == '-' || c == '.';
        if (!ok) return 0;
        stem[len++] = c;
    }
    if (!len || len >= FX_BOOTPKG_NAME_BYTES || len + 4u >= FX_MODULE_FILE_BYTES) return 0;
    for (uint32_t i = len; i < FX_BOOTPKG_NAME_BYTES; ++i)
        if (raw[i]) return 0;
    stem[len] = '\0';
    if (!fx_service_name(stem, FX_MODULE_ID_BYTES, 0)) return 0;
    memcpy(file, stem, len);
    memcpy(file + len, ".wlm", 5u);
    return fx_service_name(file, FX_MODULE_FILE_BYTES, 1);
}

static const FxBootPkgEntry *bp_find(const FxBootPkg *pkg, const char *file) {
    if (!pkg || !pkg->raw || !file) return 0;
    for (uint32_t i = 0u; i < pkg->count; ++i)
        if (bp_same_file_ci(pkg->entries[i].file, file))
            return &pkg->entries[i];
    return 0;
}

static FxResult bp_parse_entries(FxBootPkg *out, uint32_t count, uint32_t total_bytes) {
    uint32_t data_start = FX_BOOTPKG_HEADER_BYTES + count * FX_BOOTPKG_ENTRY_BYTES;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint8_t *rec = out->raw + FX_BOOTPKG_HEADER_BYTES + i * FX_BOOTPKG_ENTRY_BYTES;
        FxBootPkgEntry *e = &out->entries[i];
        if (!bp_parse_stem(rec, e->stem, e->file)) return FX_INTEGRITY;
        for (uint32_t j = 0u; j < i; ++j)
            if (bp_same_file_ci(out->entries[j].file, e->file)) return FX_INTEGRITY;
        e->offset = bp_u32(rec + 32u);
        e->size = bp_u32(rec + 36u);
        if (e->size <= FX_MODULE_HEADER || e->size > FX_NATIVE_MODULE_PACKAGE_LIMIT)
            return FX_BOUNDS;
        if (e->offset < data_start || e->offset > total_bytes || e->size > total_bytes - e->offset)
            return FX_BOUNDS;
        memcpy(e->sha256, rec + 64u, 32u);
    }
    out->count = count;
    return FX_OK;
}

static uint32_t bp_read_aligned_tail(int32_t fd, uint8_t *dst_512, uint32_t want) {
    uint32_t got = 0u;
    FxPortRawCardReadFn fn = FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn);
    if (fx_port_card_read_aligned(fn, fd, dst_512, want, &got) != 0u) return 1u;
    if (got == want) return 0u;
    while (got < want) {
        uint32_t chunk = 0u;
        if (fx_port_card_read_bounced(fn, fd, dst_512 + got, want - got, &chunk) || !chunk || chunk > want - got)
            return 1u;
        got += chunk;
    }
    return 0u;
}

FxResult fx_port_bootpkg_load(FxBootPkg *out, const uint8_t identity[32],
                              FxFileObserver observer) {
    if (!out || !identity) return FX_ARGUMENT;
    memset(out, 0, sizeof(*out));
    char path[32];
    static const char k_path[] = "A:\\FENESTRA\\BOOTPKG.BIN";
    memcpy(path, k_path, sizeof(k_path));
    path[0] = fx_port_active_drive();
    int32_t fd = fx_port_card_open(path, 0u, 0u);
    FxCapacityClaim claim = fx_file_observe_open(observer, fd);
    if (fd < 0) return FX_EMPTY;
    uint8_t head[512] __attribute__((aligned(512)));
    uint32_t head_got = 0u;
    FxPortRawCardReadFn rfn = FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn);
    uint32_t head_rc = fx_port_card_read_aligned(rfn, fd, head, 512u, &head_got);
    if (head_rc || head_got < FX_BOOTPKG_HEADER_BYTES) {
        uint32_t cl = FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
        fx_file_observe_close(observer, &claim, cl);
        return cl ? FX_CLOSE : FX_IO;
    }
    uint32_t ver = bp_u32(head + 8u), hbytes = bp_u32(head + 12u), count = bp_u32(head + 16u);
    uint32_t ebytes = bp_u32(head + 20u), tbytes = bp_u32(head + 24u), total = bp_u32(head + 28u);
    int hdr_ok = !memcmp(head, "FXBPKG01", 8u) && ver == 1u &&
                 hbytes == FX_BOOTPKG_HEADER_BYTES && ebytes == FX_BOOTPKG_ENTRY_BYTES &&
                 count >= 1u && count <= FX_BOOTPKG_MAX_ENTRIES &&
                 tbytes == count * FX_BOOTPKG_ENTRY_BYTES &&
                 total >= hbytes + tbytes && total <= FX_BOOTPKG_MAX_BYTES &&
                 !memcmp(head + 40u, identity, 32u);
    void *raw_alloc = hdr_ok ? bp_alloc(total + 512u + 128u) : 0;
    uint8_t *raw = raw_alloc ? (uint8_t *)(((uintptr_t)raw_alloc + 64u + 511u) & ~(uintptr_t)511u) : 0;
    uint32_t rd_err = 0u;
    if (raw) {
        uint32_t copy_n = total < head_got ? total : head_got;
        memcpy(raw, head, copy_n);
        if (total > copy_n)
            rd_err = (copy_n == 512u)
                ? bp_read_aligned_tail(fd, raw + 512u, total - 512u)
                : 1u;
    }
    uint32_t cl = FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
    fx_file_observe_close(observer, &claim, cl);
    if (!hdr_ok) return cl ? FX_CLOSE : FX_INTEGRITY;
    if (!raw_alloc) return cl ? FX_CLOSE : FX_BUDGET;
    if (rd_err || cl) { bp_free(raw_alloc); return cl ? FX_CLOSE : FX_IO; }
    uint8_t digest[32];
    fx_sha256(raw + FX_BOOTPKG_HEADER_BYTES, total - FX_BOOTPKG_HEADER_BYTES, digest);
    if (memcmp(digest, head + 72u, 32u) != 0) { bp_free(raw_alloc); return FX_INTEGRITY; }
    out->raw_alloc = raw_alloc;
    out->raw = raw;
    out->raw_bytes = total;
    FxResult r = bp_parse_entries(out, count, total);
    if (r != FX_OK) { fx_port_bootpkg_release(out); return r; }
    return FX_OK;
}

void fx_port_bootpkg_activate(const FxBootPkg *pkg) {
    FxPortState *s = fx_port_state();
    if (s) atomic_store_explicit(&s->active_bootpkg, pkg, memory_order_release);
}

void fx_port_bootpkg_release(FxBootPkg *pkg) {
    if (!pkg) return;
    FxPortState *s = fx_port_state();
    if (s && atomic_load_explicit(&s->active_bootpkg, memory_order_acquire) == pkg)
        atomic_store_explicit(&s->active_bootpkg, 0, memory_order_release);
    if (pkg->raw_alloc) bp_free(pkg->raw_alloc);
    memset(pkg, 0, sizeof(*pkg));
}

static FxResult bp_dir_open(void *ctx) {
    FxBootPkg *pkg = ctx;
    if (!pkg || !pkg->raw) return FX_EMPTY;
    pkg->cursor = 0u;
    return FX_OK;
}

static FxResult bp_dir_next(void *ctx, FxModuleDirectoryEntry *out) {
    FxBootPkg *pkg = ctx;
    if (!pkg || !out || pkg->cursor >= pkg->count) return FX_EMPTY;
    const FxBootPkgEntry *e = &pkg->entries[pkg->cursor++];
    memset(out, 0, sizeof(*out));
    memcpy(out->name, e->file, FX_MODULE_FILE_BYTES);
    out->bytes = e->size;
    return FX_OK;
}

static FxResult bp_dir_close(void *ctx) { (void)ctx; return FX_OK; }

static FxResult bp_dir_read(void *ctx, const char *file, uint8_t *out,
                            uint32_t capacity, uint32_t *bytes) {
    FxBootPkg *pkg = ctx;
    *bytes = 0u;
    const FxBootPkgEntry *e = bp_find(pkg, file);
    if (!e || !out || capacity < e->size) return FX_IO;
    memcpy(out, pkg->raw + e->offset, e->size);
    *bytes = e->size;
    return FX_OK;
}

void fx_port_bootpkg_dir_io(FxBootPkg *pkg, FxModuleDirectory *io) {
    *io = (FxModuleDirectory){pkg, bp_dir_open, bp_dir_next, bp_dir_close, bp_dir_read};
}

FxResult fx_port_bootpkg_preflight(const FxBootPkg *pkg, FxDiscoveredModule *entry,
                                   const uint8_t firmware[32], uint64_t capabilities) {
    const FxBootPkgEntry *e = bp_find(pkg, entry ? entry->file : 0);
    if (!e || e->size != entry->bytes) return FX_IO;
    uint32_t want = e->size < FX_MODULE_HEADER_MAX ? e->size : FX_MODULE_HEADER_MAX;
    FxModule meta;
    FxResult chk = fx_module_preflight_metadata(pkg->raw + e->offset, want, e->size,
                                                firmware, capabilities, &meta, 0);
    if (chk != FX_OK ||
        (meta.entry_abi != FX_MODULE_ENTRY_SERVICES && meta.entry_abi != FX_MODULE_ENTRY_NATIVE) ||
        (meta.required_capabilities & ~capabilities) != 0u)
        return chk != FX_OK ? chk : FX_CAPABILITY;
    entry->image_bytes = meta.bytes;
    entry->required = (uint32_t)meta.required_capabilities;
    entry->optional = meta.optional_capabilities;
    entry->stacks = meta.stacks;
    entry->entry_abi = meta.entry_abi;
    entry->period_ms = meta.period_ms ? meta.period_ms : FX_MODULE_PERIOD_DEFAULT;
    entry->budget_ms = meta.budget_ms ? meta.budget_ms : FX_MODULE_BUDGET_DEFAULT;
    entry->preflight_only = 1u;
    return FX_OK;
}

static int32_t bp_stage_open(void *ctx, const char *path, uint32_t mode) {
    FxBootPkgStageCtx *s = ctx;
    (void)path;
    if (!s || s->opened || mode != FX_TEXT_READ || !s->data) return -1;
    s->opened = 1;
    s->pos = 0u;
    return 1;
}

static uint32_t bp_stage_read(void *ctx, int32_t fd, void *dst, uint32_t bytes, uint32_t *done) {
    FxBootPkgStageCtx *s = ctx;
    if (done) *done = 0u;
    if (!s || !s->opened || fd != 1 || !dst || !done) return UINT32_C(0x80000001);
    uint32_t rem = s->pos < s->size ? s->size - s->pos : 0u;
    uint32_t n = bytes < rem ? bytes : rem;
    if (n) { memcpy(dst, s->data + s->pos, n); s->pos += n; }
    *done = n;
    return 0u;
}

static uint32_t bp_stage_close(void *ctx, int32_t fd) {
    FxBootPkgStageCtx *s = ctx;
    if (!s || !s->opened || fd != 1) return UINT32_C(0x80000001);
    s->opened = 0;
    return 0u;
}

int fx_port_bootpkg_stage_files(const char *module_path, uint32_t bytes,
                                FxTextFiles *files, FxBootPkgStageCtx *ctx) {
    FxPortState *st = fx_port_state();
    const FxBootPkg *pkg = st ? (const FxBootPkg *)atomic_load_explicit(&st->active_bootpkg, memory_order_acquire) : 0;
    if (!pkg || !module_path || !files || !ctx) return 0;
    const char *base = module_path;
    for (const char *p = module_path; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    const FxBootPkgEntry *e = bp_find(pkg, base);
    if (!e || e->size != bytes) return 0;
    *ctx = (FxBootPkgStageCtx){pkg->raw + e->offset, e->size, 0u, 0};
    *files = (FxTextFiles){ctx, bp_stage_open, 0, bp_stage_read, bp_stage_close};
    return 1;
}
