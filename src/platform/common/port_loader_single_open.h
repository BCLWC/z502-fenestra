#ifndef FENESTRA_PORT_LOADER_SINGLE_OPEN_H
#define FENESTRA_PORT_LOADER_SINGLE_OPEN_H

typedef struct {
    int32_t fd;
    FxFileObserver observer;
} Directory;

static uint32_t u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static FxResult dir_open(void *context) {
    Directory *d = context;
    d->fd = -1;
    char dir[32];
    fx_port_module_dir_path(dir, (uint32_t)sizeof(dir));
    uint32_t r = fx_port_card_dir_open(dir, &d->fd);
    return r == UINT32_C(0x80000010) ? FX_EMPTY : r || d->fd < 0 ? FX_IO : FX_OK;
}

static FxResult dir_next(void *context, FxModuleDirectoryEntry *out) {
    Directory *d = context;
    uint8_t data[0x220] __attribute__((aligned(8))) = {0};
    uint32_t r = fx_port_card_dir_next(d->fd, data);
    if (r == UINT32_C(0x80000030)) return FX_EMPTY;
    if (r) return FX_IO;
    memset(out, 0, sizeof(*out));
    out->attributes = data[0x20e];
    out->bytes = (uint64_t)u32_le(data + 0x218) | (uint64_t)u32_le(data + 0x21c) << 32;
    fx_port_decode_module_dirent_name(data, out->name, FX_MODULE_FILE_BYTES);
    return FX_OK;
}

static FxResult dir_close(void *context) {
    Directory *d = context;
    uint32_t r = FX_PORT_FN(FX_PORT_CARD_DIR_CLOSE, uint32_t (*)(int32_t))(d->fd);
    d->fd = -1;
    return r ? FX_CLOSE : FX_OK;
}

static uint32_t card_read_loop(int32_t fd, uint8_t *out, uint32_t target,
                               uint32_t *bytes, uint32_t max_calls) {
    uint32_t calls = 0u;
    while (*bytes < target) {
        if (++calls > max_calls) return 1u;
        uint32_t done = 0u, room = target - *bytes;
        uint32_t err = fx_port_card_read_bounced(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn),
            fd, out + *bytes, room, &done);
        if (err || done > room) return 1u;
        *bytes += done;
        if (!done) break;
    }
    return 0u;
}

static FxResult module_read(void *context, const char *file, uint8_t *out, uint32_t capacity,
                            uint32_t *bytes) {
    Directory *directory = context;
    *bytes = 0u;
    if (!fx_service_name(file, FX_MODULE_FILE_BYTES, 1) || !capacity ||
        capacity > FX_NATIVE_MODULE_PACKAGE_LIMIT + 1u)
        return FX_ARGUMENT;
    char path[96];
    fx_port_module_file_path(path, (uint32_t)sizeof(path), file);
    int32_t fd = fx_port_card_open(path, 0, 0);
    FxCapacityClaim claim = fx_file_observe_open(directory->observer, fd);
    if (fd < 0) return FX_IO;
    uint32_t error = card_read_loop(fd, out, capacity, bytes, FX_READ_CALL_LIMIT * 64u);
    uint32_t closed = FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
    fx_file_observe_close(directory->observer, &claim, closed);
    return closed ? FX_CLOSE : error ? FX_IO : FX_OK;
}

typedef struct {
    Directory *dir;
    const char *file;
    int32_t fd;
    FxCapacityClaim claim;
    uint8_t hdr[FX_MODULE_HEADER_MAX];
    uint32_t hdr_bytes;
} SingleOpenCtx;

static FxResult single_open_close(SingleOpenCtx *sc) {
    if (sc->fd >= 0) {
        uint32_t closed = FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(sc->fd);
        fx_file_observe_close(sc->dir->observer, &sc->claim, closed);
        sc->fd = -1;
        if (closed) return FX_CLOSE;
    }
    return FX_OK;
}

static FxResult single_open_preflight(SingleOpenCtx *sc, Directory *dir, FxDiscoveredModule *entry,
                                      const uint8_t firmware[32], uint64_t capabilities) {
    memset(sc, 0, sizeof(*sc)); sc->dir = dir; sc->file = entry->file; sc->fd = -1;
    if (!fx_service_name(entry->file, FX_MODULE_FILE_BYTES, 1) ||
        entry->bytes <= FX_MODULE_HEADER || entry->bytes > FX_NATIVE_MODULE_PACKAGE_LIMIT) return FX_ARGUMENT;
    char path[96]; fx_port_module_file_path(path, (uint32_t)sizeof(path), entry->file);
    sc->fd = fx_port_card_open(path, 0, 0); sc->claim = fx_file_observe_open(dir->observer, sc->fd);
    if (sc->fd < 0) return FX_IO;
    uint32_t want = entry->bytes < FX_MODULE_HEADER_MAX ? entry->bytes : FX_MODULE_HEADER_MAX;
    if (card_read_loop(sc->fd, sc->hdr, want, &sc->hdr_bytes, FX_READ_CALL_LIMIT)) {
        FxResult cr = single_open_close(sc); return cr != FX_OK ? cr : FX_IO;
    }
    if (sc->hdr_bytes < FX_MODULE_HEADER) {
        FxResult cr = single_open_close(sc); return cr != FX_OK ? cr : FX_BOUNDS;
    }
    FxModule meta;
    FxResult chk = fx_module_preflight_metadata(sc->hdr, sc->hdr_bytes, entry->bytes,
                                                firmware, capabilities, &meta, 0);
    if (chk != FX_OK || (meta.entry_abi != FX_MODULE_ENTRY_SERVICES && meta.entry_abi != FX_MODULE_ENTRY_NATIVE) ||
        (meta.required_capabilities & ~capabilities) != 0u) {
        FxResult cr = single_open_close(sc); return cr != FX_OK ? cr : (chk != FX_OK ? chk : FX_CAPABILITY);
    }
    entry->image_bytes = meta.bytes; entry->required = (uint32_t)meta.required_capabilities;
    entry->optional = meta.optional_capabilities; entry->stacks = meta.stacks; entry->entry_abi = meta.entry_abi;
    entry->period_ms = meta.period_ms ? meta.period_ms : FX_MODULE_PERIOD_DEFAULT;
    entry->budget_ms = meta.budget_ms ? meta.budget_ms : FX_MODULE_BUDGET_DEFAULT;
    entry->preflight_only = 1u;
    return FX_OK;
}

static int single_open_same_name(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0u; i < FX_MODULE_FILE_BYTES; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static FxResult single_open_read(void *context, const char *file, uint8_t *out,
                                 uint32_t capacity, uint32_t *bytes) {
    SingleOpenCtx *sc = context;
    *bytes = 0u;
    if (sc->fd < 0 || !single_open_same_name(file, sc->file) || capacity < sc->hdr_bytes)
        return module_read(sc->dir, file, out, capacity, bytes);
    memcpy(out, sc->hdr, sc->hdr_bytes);
    *bytes = sc->hdr_bytes;
    uint32_t error = card_read_loop(sc->fd, out, capacity, bytes, FX_READ_CALL_LIMIT * 64u);
    FxResult cr = single_open_close(sc);
    return cr != FX_OK ? cr : (error ? FX_IO : FX_OK);
}

#endif
