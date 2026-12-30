/* FXBPKG01 (single-read) and FXBPKG02 (static menu catalog + selective seek)
 * boot package loader.
 *
 * V1 (FXBPKG01): reads <drive>:\FENESTRA\BOOTPKG.BIN in one sequential pass,
 * verifies target identity and full-body SHA-256, and serves all entries from
 * RAM. Falls back cleanly to loose files on miss or integrity error.
 *
 * V2 (FXBPKG02): reads ONLY the verified directory prefix (entry table +
 * FXMC02 static menu rows, ~10 KiB) at boot, then seeks directly to enabled or
 * on-demand entries via camera.card.seek64 so disabled plugins use 0 B RAM and
 * perform 0 payload I/O. */
#include "port_bootpkg_wire.h"
#include "port_card_dma.h"
#include "fenestra_resources.h"
#ifndef FX_BOOTPKG_HOST_TEST
#include "port_state.h"
#endif
#include <stdatomic.h>

#ifdef FX_BOOTPKG_HOST_TEST
extern void *fx_bootpkg_test_alloc(uint32_t bytes);
extern void fx_bootpkg_test_free(void *p);
extern int32_t fx_bootpkg_test_open(const char *path, uint32_t flags, uint32_t attr);
extern uint32_t fx_bootpkg_test_read(int32_t fd, void *dst, uint32_t bytes, uint32_t *done);
extern uint32_t fx_bootpkg_test_close(int32_t fd);
extern uint32_t fx_bootpkg_test_seek64(int32_t fd, int64_t off, uint32_t whence, uint64_t *pos);
static void *bp_alloc(uint32_t bytes) { return fx_bootpkg_test_alloc(bytes); }
static void bp_free(void *p) { if (p) fx_bootpkg_test_free(p); }
static int32_t bp_card_open(const char *p) { return fx_bootpkg_test_open(p, 0u, 0u); }
static uint32_t bp_card_close(int32_t fd) { return fx_bootpkg_test_close(fd); }
static FxPortRawCardReadFn bp_raw_read_fn(void) { return fx_bootpkg_test_read; }
static char bp_drive(void) { return 'A'; }
static uint32_t bp_seek_call(int32_t fd, int64_t off, uint32_t whence, uint64_t *pos) {
    return fx_bootpkg_test_seek64(fd, off, whence, pos);
}
#else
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

static int32_t bp_card_open(const char *p) { return fx_port_card_open(p, 0u, 0u); }
static uint32_t bp_card_close(int32_t fd) {
    return FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
}
static FxPortRawCardReadFn bp_raw_read_fn(void) {
    return FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn);
}
static char bp_drive(void) { return fx_port_active_drive(); }

static uint32_t bp_seek_call(int32_t fd, int64_t off, uint32_t whence, uint64_t *pos) {
    typedef uint32_t (*Seek64Fn)(int32_t, int64_t, uint32_t, uint64_t *);
    const FxPlatform *pl = fx_port_platform();
    if (pl && pl->bindings) {
        for (uint32_t i = 0u; i < pl->count; ++i) {
            const FxNamedBinding *b = &pl->bindings[i];
            if (b->kind == FX_BIND_FUNCTION && b->abi == FX_CALL_U64_8 && b->address &&
                b->name && !memcmp(b->name, "camera.card.seek64", 19u))
                return ((Seek64Fn)(uintptr_t)b->address)(fd, off, whence, pos);
        }
    }
#ifdef FX_PORT_CARD_SEEK64
    return FX_PORT_FN(FX_PORT_CARD_SEEK64, Seek64Fn)(fd, off, whence, pos);
#else
    (void)fd; (void)off; (void)whence; (void)pos;
    return 0u;
#endif
}
#endif

static uint8_t *bp_align512(void *raw_alloc) {
    return raw_alloc ? (uint8_t *)(((uintptr_t)raw_alloc + 64u + 511u) & ~(uintptr_t)511u) : 0;
}

static int bp_find_index(const FxBootPkg *pkg, const char *file) {
    if (!pkg || !file) return -1;
    for (uint32_t i = 0u; i < pkg->count; ++i)
        if (fx_bootpkg_same_file_ci(pkg->entries[i].file, file))
            return (int)i;
    return -1;
}

static FxResult bp_parse_entries(const uint8_t *raw, uint32_t total_bytes, FxBootPkg *out) {
    uint32_t count = out->count;
    uint32_t data_start = out->static_gates
        ? out->directory_bytes
        : FX_BOOTPKG_HEADER_BYTES + count * FX_BOOTPKG_ENTRY_BYTES;
    uint32_t limit = out->static_gates ? out->asset_offset : total_bytes;
    uint32_t max_end = data_start;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint8_t *rec = raw + FX_BOOTPKG_HEADER_BYTES + i * FX_BOOTPKG_ENTRY_BYTES;
        FxBootPkgEntry *e = &out->entries[i];
        FxResult r = fx_bootpkg_decode_entry(rec, e, data_start, limit);
        if (r != FX_OK) return r;
        for (uint32_t j = 0u; j < i; ++j)
            if (fx_bootpkg_same_file_ci(out->entries[j].file, e->file)) return FX_INTEGRITY;
        uint32_t end = e->offset + e->size;
        if (out->static_gates) {
            static const uint8_t zero[32] = {0};
            if (e->offset != max_end || e->flags || e->mtime_kind || e->mtime ||
                memcmp(rec + 96u, zero, sizeof(zero)) != 0)
                return FX_BOUNDS;
            max_end = (end + 3u) & ~3u;
            continue;
        }
        for (uint32_t j = 0u; j < i; ++j) {
            uint32_t prev_end = out->entries[j].offset + out->entries[j].size;
            if (e->offset < prev_end && out->entries[j].offset < end) return FX_BOUNDS;
        }
        if (end > max_end) max_end = end;
    }
    if (out->static_gates) return max_end == limit ? FX_OK : FX_BOUNDS;
    return FX_OK;
}

static FxResult bp_parse_static_dir(const uint8_t *dir, uint32_t total, FxBootPkg *out) {
    FxResult r = fx_bootpkg_verify_digest(dir + FX_BOOTPKG_HEADER_BYTES,
                                          out->directory_bytes - FX_BOOTPKG_HEADER_BYTES,
                                          dir + 72u);
    if (r == FX_OK) r = bp_parse_entries(dir, total, out);
    if (r == FX_OK) r = fx_bootpkg_check_menu(dir + out->menu_offset, out);
    return r;
}

FxResult fx_port_bootpkg_parse(const uint8_t *raw, uint32_t raw_bytes,
                               const uint8_t identity[32], FxBootPkg *out) {
    if (!out) return FX_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->fd = -1;
    if (raw) out->static_gates = fx_bootpkg_static_header(raw, raw_bytes);
    if (!raw || !identity || raw_bytes < FX_BOOTPKG_HEADER_BYTES || raw_bytes > FX_BOOTPKG_MAX_BYTES)
        return FX_ARGUMENT;
    uint32_t total = 0u;
    FxResult r = fx_bootpkg_check_header(raw, raw_bytes, identity, out, &total);
    if (r == FX_OK && total != raw_bytes) r = FX_BOUNDS;
    if (r == FX_OK && out->static_gates) {
        r = bp_parse_static_dir(raw, total, out);
    } else if (r == FX_OK) {
        r = fx_bootpkg_verify_digest(raw + FX_BOOTPKG_HEADER_BYTES,
                                     total - FX_BOOTPKG_HEADER_BYTES, raw + 72u);
        if (r == FX_OK) r = bp_parse_entries(raw, total, out);
    }
    if (r != FX_OK) { fx_bootpkg_reset_package(out); return r; }
    out->raw = (uint8_t *)raw;
    out->raw_bytes = raw_bytes;
    out->raw_offset = 0u;
    return FX_OK;
}

const uint8_t *fx_port_bootpkg_entry_data(const FxBootPkg *pkg, uint32_t index,
                                          uint32_t *size_out) {
    if (size_out) *size_out = 0u;
    if (!pkg || !pkg->raw || index >= pkg->count) return 0;
    if (pkg->static_gates && !fx_bootpkg_row_matches(pkg, index)) return 0;
    const FxBootPkgEntry *e = &pkg->entries[index];
    if (e->offset < pkg->raw_offset || e->size > pkg->raw_bytes ||
        e->offset - pkg->raw_offset > pkg->raw_bytes - e->size)
        return 0;
    const uint8_t *data = pkg->raw + (e->offset - pkg->raw_offset);
    if (pkg->static_gates && !pkg->directory &&
        fx_bootpkg_verify_digest(data, e->size, e->sha256) != FX_OK)
        return 0;
    if (size_out) *size_out = e->size;
    return data;
}

static uint32_t bp_read_exact(int32_t fd, uint8_t *dst, uint32_t want) {
    uint32_t got = 0u;
    FxPortRawCardReadFn fn = bp_raw_read_fn();
    if (!((uintptr_t)dst & 511u) && want >= 512u) {
        if (fx_port_card_read_aligned(fn, fd, dst, want, &got) != 0u) return 1u;
        if (got == want) return 0u;
    }
    while (got < want) {
        uint32_t chunk = 0u;
        if (fx_port_card_read_bounced(fn, fd, dst + got, want - got, &chunk) ||
            !chunk || chunk > want - got)
            return 1u;
        got += chunk;
    }
    return 0u;
}

static FxResult bp_seek_exact(int32_t fd, uint32_t whence, uint32_t expected) {
    uint64_t pos = UINT64_MAX;
    uint32_t ok = bp_seek_call(fd, whence == FX_SEEK_END ? 0 : (int64_t)expected, whence, &pos);
    if (ok != 1u) return FX_IO;
    if (pos != expected) return whence == FX_SEEK_END ? FX_BOUNDS : FX_IO;
    return FX_OK;
}

static FxResult bp_close_fd(FxBootPkg *p) {
    if (!p || p->fd < 0) return FX_OK;
    uint32_t cl = bp_card_close(p->fd);
    fx_file_observe_close(p->observer, &p->claim, cl);
    p->fd = -1;
    return cl ? FX_CLOSE : FX_OK;
}

static FxResult bp_load_static(FxBootPkg *out, const uint8_t *head, uint32_t head_got, uint32_t total) {
    uint32_t dbytes = out->directory_bytes;
    void *dalloc = bp_alloc(dbytes + 512u + 128u);
    if (!dalloc) return FX_BUDGET;
    uint8_t *dir = bp_align512(dalloc);
    uint32_t copy_n = dbytes < head_got ? dbytes : head_got;
    memcpy(dir, head, copy_n);
    uint32_t rd_err = (dbytes > copy_n) ? bp_read_exact(out->fd, dir + copy_n, dbytes - copy_n) : 0u;
    FxResult r = rd_err ? FX_IO : bp_seek_exact(out->fd, FX_SEEK_END, total);
    if (r == FX_OK) r = bp_parse_static_dir(dir, total, out);
    if (r != FX_OK) { bp_free(dalloc); return r; }
    out->directory_alloc = dalloc;
    out->directory = dir;
    return FX_OK;
}

static FxResult bp_load_v1(FxBootPkg *out, const uint8_t *head, uint32_t head_got, uint32_t total) {
    void *ralloc = bp_alloc(total + 512u + 128u);
    if (!ralloc) return FX_BUDGET;
    uint8_t *raw = bp_align512(ralloc);
    uint32_t copy_n = total < head_got ? total : head_got;
    memcpy(raw, head, copy_n);
    uint32_t rd_err = 0u;
    if (total > copy_n)
        rd_err = (copy_n == 512u) ? bp_read_exact(out->fd, raw + 512u, total - 512u) : 1u;
    if (rd_err) { bp_free(ralloc); return FX_IO; }
    FxResult r = fx_bootpkg_verify_digest(raw + FX_BOOTPKG_HEADER_BYTES,
                                          total - FX_BOOTPKG_HEADER_BYTES, head + 72u);
    if (r == FX_OK) r = bp_parse_entries(raw, total, out);
    if (r != FX_OK) { bp_free(ralloc); return r; }
    out->raw_alloc = ralloc;
    out->raw = raw;
    out->raw_bytes = total;
    out->raw_offset = 0u;
    return FX_OK;
}

static FxResult bp_open_and_load(FxBootPkg *out, const uint8_t identity[32],
                                 FxFileObserver observer,
                                 const uint8_t expected[FX_BOOTPKG_HEADER_BYTES]) {
    if (!out || !identity) return FX_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->fd = -1;
    out->observer = observer;
    char path[32];
    static const char k_path[] = "A:\\FENESTRA\\BOOTPKG.BIN";
    memcpy(path, k_path, sizeof(k_path));
    path[0] = bp_drive();
    out->fd = bp_card_open(path);
    out->claim = fx_file_observe_open(observer, out->fd);
    if (out->fd < 0) return FX_EMPTY;
    uint8_t head[512] __attribute__((aligned(512)));
    uint32_t head_got = 0u;
    uint32_t head_rc = fx_port_card_read_aligned(bp_raw_read_fn(), out->fd, head, 512u, &head_got);
    if (head_rc || head_got < FX_BOOTPKG_HEADER_BYTES) {
        FxResult cr = bp_close_fd(out);
        return cr != FX_OK ? cr : FX_IO;
    }
    out->static_gates = fx_bootpkg_static_header(head, head_got);
    uint32_t total = 0u;
    FxResult r = fx_bootpkg_check_header(head, head_got, identity, out, &total);
    if (r == FX_OK && expected && (!out->static_gates || memcmp(expected, head, FX_BOOTPKG_HEADER_BYTES) != 0))
        r = FX_STALE;
    if (r == FX_OK) {
        if (out->static_gates) {
            r = bp_load_static(out, head, head_got, total);
            if (r == FX_OK) return FX_OK;
        } else {
            r = bp_load_v1(out, head, head_got, total);
        }
    }
    FxResult cr = bp_close_fd(out);
    if (r != FX_OK || cr != FX_OK) {
        fx_port_bootpkg_release(out);
        return cr != FX_OK ? cr : r;
    }
    return FX_OK;
}

FxResult fx_port_bootpkg_load(FxBootPkg *out, const uint8_t identity[32],
                              FxFileObserver observer) {
    return bp_open_and_load(out, identity, observer, 0);
}

FxResult fx_port_bootpkg_reopen(FxBootPkg *out, const uint8_t identity[32],
                                FxFileObserver observer,
                                const uint8_t expected[FX_BOOTPKG_HEADER_BYTES]) {
    if (!expected) return FX_ARGUMENT;
    return bp_open_and_load(out, identity, observer, expected);
}

FxResult fx_port_bootpkg_advance(FxBootPkg *pkg, uint32_t index) {
    if (!pkg || index >= pkg->count) return FX_ARGUMENT;
    if (fx_port_bootpkg_entry_data(pkg, index, 0)) return FX_OK;
    if (!pkg->static_gates || !pkg->directory || pkg->fd < 0) return FX_STATE;
    if (!fx_bootpkg_row_matches(pkg, index)) return FX_INTEGRITY;
    const FxBootPkgEntry *e = &pkg->entries[index];
    pkg->raw_bytes = 0u;
    FxResult r = bp_seek_exact(pkg->fd, FX_SEEK_SET, e->offset);
    if (r != FX_OK) return r;
    uint32_t last = index, bytes = e->size;
    for (uint32_t j = index + 1u; j < pkg->count && j < index + 4u; ++j) {
        if (!(pkg->launch & (UINT64_C(1) << j))) break;
        const FxBootPkgEntry *next = &pkg->entries[j];
        uint32_t span = next->offset + next->size - e->offset;
        if (span > 80u * 1024u) break;
        if (!fx_bootpkg_row_matches(pkg, j)) return FX_INTEGRITY;
        last = j;
        bytes = span;
    }
    if (pkg->window < bytes) {
        if (pkg->raw_alloc) { bp_free(pkg->raw_alloc); pkg->raw_alloc = 0; pkg->raw = 0; pkg->window = 0u; }
        pkg->raw_alloc = bp_alloc(bytes + 512u + 128u);
        if (!pkg->raw_alloc && last > index) {
            last = index;
            bytes = e->size;
            pkg->raw_alloc = bp_alloc(bytes + 512u + 128u);
        }
        if (!pkg->raw_alloc) return FX_BUDGET;
        pkg->raw = bp_align512(pkg->raw_alloc);
        pkg->window = bytes;
    }
    if (bp_read_exact(pkg->fd, pkg->raw, bytes) != 0u) return FX_IO;
    for (uint32_t j = index; j <= last; ++j) {
        const FxBootPkgEntry *ent = &pkg->entries[j];
        r = fx_bootpkg_verify_digest(pkg->raw + (ent->offset - e->offset), ent->size, ent->sha256);
        if (r != FX_OK) return r;
    }
    pkg->raw_offset = e->offset;
    pkg->raw_bytes = bytes;
    return FX_OK;
}

FxResult fx_port_bootpkg_finish(FxBootPkg *pkg) {
    return bp_close_fd(pkg);
}

void fx_port_bootpkg_activate(const FxBootPkg *pkg) {
#ifndef FX_BOOTPKG_HOST_TEST
    FxPortState *s = fx_port_state();
    if (s) atomic_store_explicit(&s->active_bootpkg, pkg, memory_order_release);
#else
    (void)pkg;
#endif
}

void fx_port_bootpkg_release(FxBootPkg *pkg) {
    if (!pkg) return;
    (void)bp_close_fd(pkg);
#ifndef FX_BOOTPKG_HOST_TEST
    FxPortState *s = fx_port_state();
    if (s && atomic_load_explicit(&s->active_bootpkg, memory_order_acquire) == pkg)
        atomic_store_explicit(&s->active_bootpkg, 0, memory_order_release);
#endif
    if (pkg->raw_alloc) bp_free(pkg->raw_alloc);
    if (pkg->directory_alloc) bp_free(pkg->directory_alloc);
    fx_bootpkg_reset_package(pkg);
}

static FxResult bp_dir_open(void *ctx) {
    FxBootPkg *pkg = ctx;
    if (!pkg || (!pkg->raw && !pkg->directory)) return FX_EMPTY;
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
    int idx = bp_find_index(pkg, file);
    if (idx < 0 || !out) return FX_IO;
    uint32_t sz = 0u;
    const uint8_t *data = fx_port_bootpkg_entry_data(pkg, (uint32_t)idx, &sz);
    if (!data || capacity < sz) return FX_IO;
    memcpy(out, data, sz);
    *bytes = sz;
    return FX_OK;
}

void fx_port_bootpkg_dir_io(FxBootPkg *pkg, FxModuleDirectory *io) {
    *io = (FxModuleDirectory){pkg, bp_dir_open, bp_dir_next, bp_dir_close, bp_dir_read};
}

FxResult fx_port_bootpkg_preflight_index(const FxBootPkg *pkg, uint32_t index,
                                         const uint8_t firmware[32], uint64_t capabilities,
                                         FxDiscoveredModule *out) {
    if (!pkg || !firmware || !out || index >= pkg->count) return FX_ARGUMENT;
    const FxBootPkgEntry *e = &pkg->entries[index];
    uint32_t sz = 0u;
    const uint8_t *data = fx_port_bootpkg_entry_data(pkg, index, &sz);
    if (!data || sz != e->size) return FX_IO;
    uint32_t want = sz < FX_MODULE_HEADER_MAX ? sz : FX_MODULE_HEADER_MAX;
    FxModule meta;
    FxResult chk = fx_module_preflight_metadata(data, want, sz, firmware, capabilities, &meta, 0);
    if (chk != FX_OK ||
        (meta.entry_abi != FX_MODULE_ENTRY_SERVICES && meta.entry_abi != FX_MODULE_ENTRY_NATIVE) ||
        (meta.required_capabilities & ~capabilities) != 0u)
        return chk != FX_OK ? chk : FX_CAPABILITY;
    memset(out, 0, sizeof(*out));
    memcpy(out->id, e->stem, FX_MODULE_ID_BYTES);
    memcpy(out->file, e->file, FX_MODULE_FILE_BYTES);
    out->bytes = sz;
    out->image_bytes = meta.bytes;
    out->required = (uint32_t)meta.required_capabilities;
    out->optional = meta.optional_capabilities;
    out->stacks = meta.stacks;
    out->entry_abi = meta.entry_abi;
    out->period_ms = meta.period_ms ? meta.period_ms : FX_MODULE_PERIOD_DEFAULT;
    out->budget_ms = meta.budget_ms ? meta.budget_ms : FX_MODULE_BUDGET_DEFAULT;
    out->enabled = 1u;
    if (out->entry_abi == FX_MODULE_ENTRY_SERVICES) out->preflight_only = 1u;
    else memcpy(out->digest, e->sha256, 32u);
    return FX_OK;
}

FxResult fx_port_bootpkg_preflight(const FxBootPkg *pkg, FxDiscoveredModule *entry,
                                   const uint8_t firmware[32], uint64_t capabilities) {
    int idx = bp_find_index(pkg, entry ? entry->file : 0);
    if (idx < 0 || pkg->entries[idx].size != entry->bytes) return FX_IO;
    FxDiscoveredModule tmp;
    FxResult r = fx_port_bootpkg_preflight_index(pkg, (uint32_t)idx, firmware, capabilities, &tmp);
    if (r != FX_OK) return r;
    entry->image_bytes = tmp.image_bytes;
    entry->required = tmp.required;
    entry->optional = tmp.optional;
    entry->stacks = tmp.stacks;
    entry->entry_abi = tmp.entry_abi;
    entry->period_ms = tmp.period_ms;
    entry->budget_ms = tmp.budget_ms;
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
#ifdef FX_BOOTPKG_HOST_TEST
    (void)module_path; (void)bytes; (void)files; (void)ctx;
    return 0;
#else
    FxPortState *st = fx_port_state();
    const FxBootPkg *pkg = st ? (const FxBootPkg *)atomic_load_explicit(&st->active_bootpkg, memory_order_acquire) : 0;
    if (!pkg || !module_path || !files || !ctx) return 0;
    const char *base = module_path;
    for (const char *p = module_path; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    int idx = bp_find_index(pkg, base);
    if (idx < 0) return 0;
    uint32_t sz = 0u;
    const uint8_t *data = fx_port_bootpkg_entry_data(pkg, (uint32_t)idx, &sz);
    if (!data || sz != bytes) return 0;
    *ctx = (FxBootPkgStageCtx){data, sz, 0u, 0};
    *files = (FxTextFiles){ctx, bp_stage_open, 0, bp_stage_read, bp_stage_close};
    return 1;
#endif
}
