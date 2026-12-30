/* Z6III C2.01 core plugin services: camera.plugin.callback v1,
 * camera.card.config v1, and z63.file v1. Zero .data/.bss. */
#include "z63_features.h"
#include "../common/port_card_dma.h"
#include "fenestra_memory.h"
#include "fenestra_resources.h"

void fx_z63_core_svcs_init(FxZ63FeatureState *fs) {
    if (!fs) return;
    memset(fs->callbacks, 0, sizeof(fs->callbacks));
    memset(fs->files, 0, sizeof(fs->files));
    memset(&fs->file_news, 0, sizeof(fs->file_news));
    for (uint32_t i = 0u; i < Z63_FILE_SLOTS; ++i) fs->files[i].fd = -1;
}

int fx_z63_file_rel_allowed(const char *name, uint32_t name_bytes) {
    if (!name || !name_bytes) return 0;
    uint32_t len = 0u;
    while (len < name_bytes && name[len]) ++len;
    if (!len || name[0] == '\\' || name[0] == '/' || (len >= 2u && name[1] == ':'))
        return 0;
    for (uint32_t i = 0u; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == 0x7fu || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|')
            return 0;
    }
    uint32_t seg = 0u;
    for (uint32_t i = 0u; i <= len; ++i) {
        if (i < len && name[i] != '\\' && name[i] != '/') continue;
        uint32_t seg_len = i - seg;
        if (!seg_len) return 0;
        if (seg_len == 1u && name[seg] == '.') return 0;
        if (seg_len == 2u && name[seg] == '.' && name[seg + 1u] == '.') return 0;
        seg = i + 1u;
    }
    return 1;
}

static FxZ63CallbackSlot *cb_slot(FxZ63FeatureState *fs, uint32_t feature) {
    return (fs && feature >= 1u && feature <= Z63_CALLBACK_SLOTS)
        ? &fs->callbacks[feature - 1u] : 0;
}

static int cb_owner_eq(const FxZ63CallbackSlot *sl, const FxPlatformOwner *owner) {
    return sl && owner &&
        atomic_load_explicit(&sl->owner, memory_order_acquire) == owner->owner &&
        atomic_load_explicit(&sl->generation, memory_order_acquire) == owner->generation;
}

FxResult fx_z63_callback_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                                  FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                  const FxServiceRequest *q, FxServiceReply *a) {
    (void)ctx; (void)b; (void)token;
    FxZ63FeatureState *fs = fx_z63_fs(fx_port_state());
    if (op == FX_RESOURCE_ATTACH) { *cookie = 1u; return FX_OK; }
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) {
        if (fs && owner) {
            for (uint32_t i = 0u; i < Z63_CALLBACK_SLOTS; ++i)
                if (atomic_load_explicit(&fs->callbacks[i].attached, memory_order_acquire) &&
                    cb_owner_eq(&fs->callbacks[i], owner))
                    atomic_store_explicit(&fs->callbacks[i].attached, 0u, memory_order_release);
        }
        *cookie = 0u;
        return FX_OK;
    }
    if (op != FX_RESOURCE_CALL || !q || !a || !*cookie || !fs) return FX_STATE;
    uint32_t cmd = (uint32_t)q->arg[2];
    if (cmd == FX_Z63_CB_ATTACH && q->bytes == sizeof(FxZ63CallbackFeature)) {
        FxZ63CallbackFeature req;
        memcpy(&req, q->data, sizeof(req));
        FxZ63CallbackSlot *sl = cb_slot(fs, req.feature);
        if (!sl || req.reserved) return FX_ARGUMENT;
        uint32_t zero = 0u;
        if (!atomic_compare_exchange_strong_explicit(&sl->attached, &zero, 1u,
                memory_order_acq_rel, memory_order_acquire))
            return cb_owner_eq(sl, owner) ? FX_OK : FX_BUSY;
        atomic_store_explicit(&sl->owner, owner ? owner->owner : 0u, memory_order_release);
        atomic_store_explicit(&sl->generation, owner ? owner->generation : 0u, memory_order_release);
        return FX_OK;
    }
    if (cmd == FX_Z63_CB_DETACH && q->bytes == sizeof(FxZ63CallbackFeature)) {
        FxZ63CallbackFeature req;
        memcpy(&req, q->data, sizeof(req));
        FxZ63CallbackSlot *sl = cb_slot(fs, req.feature);
        if (!sl || req.reserved) return FX_ARGUMENT;
        if (cb_owner_eq(sl, owner))
            atomic_store_explicit(&sl->attached, 0u, memory_order_release);
        return FX_OK;
    }
    if (cmd == FX_Z63_CB_POLL && q->bytes == sizeof(FxZ63CallbackFeature)) {
        FxZ63CallbackFeature req;
        memcpy(&req, q->data, sizeof(req));
        FxZ63CallbackSlot *sl = cb_slot(fs, req.feature);
        if (!sl || req.reserved || !cb_owner_eq(sl, owner)) return FX_STALE;
        uint32_t rseq = atomic_load_explicit(&sl->req_seq, memory_order_acquire);
        uint32_t cseq = atomic_load_explicit(&sl->claimed_seq, memory_order_acquire);
        if (!rseq || rseq == cseq) return FX_EMPTY;
        atomic_store_explicit(&sl->claimed_seq, rseq, memory_order_release);
        a->value[0] = rseq;
        a->value[1] = atomic_load_explicit(&sl->req_kind, memory_order_acquire);
        a->value[2] = atomic_load_explicit(&sl->req_arg0, memory_order_acquire);
        a->value[3] = atomic_load_explicit(&sl->req_arg1, memory_order_acquire);
        return FX_OK;
    }
    if (cmd == FX_Z63_CB_ACK && q->bytes == sizeof(FxZ63CallbackAck)) {
        FxZ63CallbackAck req;
        memcpy(&req, q->data, sizeof(req));
        FxZ63CallbackSlot *sl = cb_slot(fs, req.feature);
        if (!sl || req.reserved || !cb_owner_eq(sl, owner)) return FX_STALE;
        atomic_store_explicit(&sl->ack_result, (int32_t)req.result, memory_order_release);
        atomic_store_explicit(&sl->ack_seq, req.sequence, memory_order_release);
        return FX_OK;
    }
    return FX_ARGUMENT;
}

static int build_config_path(uint32_t path_kind, const FxPlatformOwner *owner, char out[48]) {
    static const char base[] = "A:\\FENESTRA\\";
    memcpy(out, base, sizeof(base));
    out[0] = fx_port_active_drive();
    uint32_t pos = (uint32_t)(sizeof(base) - 1u);
    if (path_kind == FX_Z63_CARD_CONFIG_PATH_LUT_CFG) {
        memcpy(out + pos, "LUT.CFG", 8u);
        return 1;
    }
    if (path_kind == FX_Z63_CARD_CONFIG_PATH_PLUGIN) {
        out[pos++] = 'P';
        out[pos++] = '_';
        uint32_t oid = owner ? owner->owner : 0u;
        static const char hex[] = "0123456789ABCDEF";
        out[pos++] = hex[(oid >> 12) & 0xfu];
        out[pos++] = hex[(oid >> 8) & 0xfu];
        out[pos++] = hex[(oid >> 4) & 0xfu];
        out[pos++] = hex[oid & 0xfu];
        memcpy(out + pos, ".CFG", 5u);
        return 1;
    }
    return 0;
}

FxResult fx_z63_card_config_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                                     FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                     const FxServiceRequest *q, FxServiceReply *a) {
    (void)ctx; (void)b; (void)token;
    if (op == FX_RESOURCE_ATTACH) { *cookie = 1u; return FX_OK; }
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) { *cookie = 0u; return FX_OK; }
    if (op != FX_RESOURCE_CALL || !q || !a || !*cookie) return FX_STATE;
    if (q->bytes != sizeof(FxZ63CardConfigRecord)) return FX_ARGUMENT;
    FxZ63CardConfigRecord rec;
    memcpy(&rec, q->data, sizeof(rec));
    char path[48];
    if (!build_config_path(rec.path, owner, path)) return FX_ARGUMENT;
    uint32_t cmd = (uint32_t)q->arg[2];
    if (cmd == FX_Z63_CARD_CONFIG_READ) {
        int32_t fd = fx_port_card_open(path, 0u, 0u);
        if (fd < 0) return FX_EMPTY;
        uint32_t done = 0u;
        uint32_t rc = fx_port_card_read_bounced(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn),
            fd, rec.record, FX_Z63_CARD_CONFIG_RECORD_BYTES, &done);
        (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
        if (rc) return FX_IO;
        rec.bytes = done;
        rec.step = 0u;
        rec.rc = rc;
        memcpy(a->data, &rec, sizeof(rec));
        a->bytes = (uint32_t)sizeof(rec);
        return FX_OK;
    }
    if (cmd == FX_Z63_CARD_CONFIG_WRITE) {
        if (rec.bytes != FX_Z63_CARD_CONFIG_RECORD_BYTES || rec.step || rec.rc) return FX_ARGUMENT;
        (void)fx_port_card_unlink(path);
        int32_t fd = fx_port_card_open(path, 0x101u, 0u);
        if (fd < 0) return FX_IO;
        uint32_t done = 0u;
        uint32_t wrc = fx_port_card_write_bounced(
            FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn), fd, rec.record, FX_Z63_CARD_CONFIG_RECORD_BYTES, &done, 0);
        uint32_t crc = FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
        return (wrc || crc || done != FX_Z63_CARD_CONFIG_RECORD_BYTES) ? FX_IO : FX_OK;
    }
    return FX_ARGUMENT;
}

static FxZ63FileSlot *file_by_handle(FxZ63FeatureState *fs, uint64_t handle, uint64_t token) {
    if (!handle || handle > Z63_FILE_SLOTS) return 0;
    FxZ63FileSlot *sl = &fs->files[handle - 1u];
    return (sl->used == 1u && sl->owner_token == token && sl->fd >= 0) ? sl : 0;
}

/* ---- the blocks of a file ----
 * A module reads a file in small pieces. Handed to the camera like that they start and end inside sectors and cache
 * lines, and on the Z50II now and then a file arrived complete but with wrong bytes. So the card is only asked for
 * whole aligned blocks, and as most files have no checksum (a .cube LUT is plain text), each block is read twice into
 * two places and compared. */
enum { FILE_BLOCK = 8192u, FILE_ALIGN = 512u, FILE_TRIES = 4u };

/* After a fault the task may still stand in a card call that fills the buffer: then the buffer is not given back. */
static void file_drop(FxZ63FileSlot *sl, int faulted) {
    if (sl->fd >= 0) (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(sl->fd);
    if (sl->raw && !faulted) fx_port_release(sl->raw);
    sl->fd = -1;
    sl->raw = 0;
    sl->have = sl->at = sl->ended = 0u;
    sl->next = 0u;
    atomic_store_explicit(&sl->used, 0u, memory_order_release);
}

static uint8_t *file_buffer(const FxZ63FileSlot *sl) {
    return (uint8_t *)(((uintptr_t)sl->raw + FILE_ALIGN - 1u) & ~(uintptr_t)(FILE_ALIGN - 1u));
}

static uint32_t file_read(int32_t fd, uint8_t *to, uint32_t *done) {
    return fx_port_card_read_aligned(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn), fd, to, FILE_BLOCK, done);
}

#ifdef FX_PORT_CARD_SEEK64
/* 1: the file stands at the start of this block again */
static int file_back(const FxZ63FileSlot *sl) {
    uint64_t position = UINT64_MAX;
    return FX_PORT_FN(FX_PORT_CARD_SEEK64, uint32_t (*)(int32_t, int64_t, uint32_t, uint64_t *))
               (sl->fd, (int64_t)sl->next, 0u, &position) && position == sl->next;
}

static void file_differs(FxZ63FileNews *news, const FxZ63FileSlot *sl, const uint8_t *a, const uint8_t *b,
                         uint32_t a_bytes, uint32_t b_bytes) {
    const uint32_t most = a_bytes > b_bytes ? a_bytes : b_bytes, least = a_bytes < b_bytes ? a_bytes : b_bytes;
    news->from = least;
    news->bytes = most - least;
    for (uint32_t i = least; i-- > 0u;)
        if (a[i] != b[i]) { news->from = i; ++news->bytes; }
    news->block_at = sl->next;
    news->block_bytes = most;
    memcpy(news->name, sl->name, sizeof(news->name));
    ++news->again;
}
#endif

static FxResult file_block(FxZ63FileNews *news, FxZ63FileSlot *sl) {
    if (!sl->raw && !(sl->raw = fx_port_allocate(2u * FILE_BLOCK + FILE_ALIGN))) return FX_BUDGET;
    uint8_t *const block = file_buffer(sl), *const check = block + FILE_BLOCK;
    for (uint32_t i = 0u; i < FILE_TRIES; ++i) {
        uint32_t got = 0u, second = 0u;
        if (file_read(sl->fd, block, &got)) return FX_IO;
        if (got) {
#ifdef FX_PORT_CARD_SEEK64
            if (!file_back(sl) || file_read(sl->fd, check, &second)) return FX_IO;
            if (got != second || memcmp(block, check, got)) {
                file_differs(news, sl, block, check, got, second);
                if (!file_back(sl)) return FX_IO;
                continue;
            }
#else
            (void)check; (void)second;          /* no way back in this Port: taken as it is */
#endif
        }
        ++news->blocks;
        sl->at = 0u;
        sl->have = got;
        sl->next += got;
        sl->ended = got < FILE_BLOCK;
        return FX_OK;
    }
    ++news->lost;
    return FX_INTEGRITY;
}

/* Up to this many bytes, fewer only at the end of the file. After an error the module has to begin again. */
static FxResult file_piece(FxZ63FileNews *news, FxZ63FileSlot *sl, uint8_t *to, uint32_t bytes, uint32_t *done) {
    *done = 0u;
    while (*done < bytes) {
        if (sl->at == sl->have) {
            if (sl->ended) break;
            const FxResult e = file_block(news, sl);
            if (e != FX_OK) return e;
            if (!sl->have) break;
        }
        uint32_t n = sl->have - sl->at;
        if (n > bytes - *done) n = bytes - *done;
        memcpy(to + *done, file_buffer(sl) + sl->at, n);
        sl->at += n;
        *done += n;
    }
    return FX_OK;
}

FxResult fx_z63_file_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                              FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                              const FxServiceRequest *q, FxServiceReply *a) {
    (void)ctx; (void)b; (void)owner;
    FxZ63FeatureState *fs = fx_z63_fs(fx_port_state());
    if (op == FX_RESOURCE_ATTACH) { *cookie = 1u; return FX_OK; }
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) {
        if (fs) {
            for (uint32_t i = 0u; i < Z63_FILE_SLOTS; ++i)
                if (fs->files[i].used == 1u && fs->files[i].owner_token == token)
                    file_drop(&fs->files[i], op == FX_RESOURCE_PANIC);
        }
        *cookie = 0u;
        return FX_OK;
    }
    if (op != FX_RESOURCE_CALL || !q || !a || !*cookie || !fs) return FX_STATE;
    uint32_t cmd = (uint32_t)q->arg[2];
    if (cmd == FX_FILE_OPEN && q->bytes == sizeof(FxFileRequest)) {
        FxFileRequest r;
        memcpy(&r, q->data, sizeof(r));
        if (r.mode != FX_FILE_READ_ONLY) return FX_CAPABILITY;
        if (!fx_z63_file_rel_allowed(r.name, (uint32_t)sizeof(r.name))) return FX_ARGUMENT;
        int slot = -1;
        /* Reserve before the open: it sleeps, and another module may be opening a file at the same time. */
        for (uint32_t i = 0u; i < Z63_FILE_SLOTS && slot < 0; ++i) {
            uint32_t zero = 0u;
            if (atomic_compare_exchange_strong_explicit(&fs->files[i].used, &zero, 2u,
                    memory_order_acquire, memory_order_relaxed))
                slot = (int)i;
        }
        if (slot < 0) return FX_BUDGET;
        char path[160];
        static const char base[] = "A:\\FENESTRA\\";
        memcpy(path, base, sizeof(base));
        path[0] = fx_port_active_drive();
        uint32_t pos = (uint32_t)(sizeof(base) - 1u);
        for (uint32_t i = 0u; i < sizeof(r.name) && r.name[i] && pos + 1u < sizeof(path); ++i)
            path[pos++] = (r.name[i] == '/') ? '\\' : r.name[i];
        path[pos] = '\0';
        int32_t fd = fx_port_card_open(path, 0u, 0u);
        FxZ63FileSlot *sl = &fs->files[slot];
        if (fd < 0) {
            atomic_store_explicit(&sl->used, 0u, memory_order_release);
            return FX_EMPTY;
        }
        sl->fd = fd;
        sl->owner_token = token;
        sl->raw = 0;
        sl->have = sl->at = sl->ended = 0u;
        sl->next = 0u;
        const uint32_t room = (uint32_t)sizeof(sl->name) - 1u, base_end = (uint32_t)sizeof(base) - 1u;
        const uint32_t from = pos - base_end > room ? pos - room : base_end;
        for (uint32_t i = 0u; i <= room; ++i) sl->name[i] = from + i < pos ? path[from + i] : '\0';
        ++fs->file_news.files;
        atomic_store_explicit(&sl->used, 1u, memory_order_release);
        a->value[0] = (uint64_t)((uint32_t)slot + 1u);
        return FX_OK;
    }
    if (cmd == FX_FILE_READ && q->bytes == sizeof(FxFileRequest)) {
        FxFileRequest r;
        memcpy(&r, q->data, sizeof(r));
        FxZ63FileSlot *sl = file_by_handle(fs, r.handle, token);
        if (!sl) return FX_STALE;
        if (!r.bytes || r.bytes > FX_SERVICE_BYTES) return FX_BOUNDS;
        uint32_t done = 0u;
        const FxResult e = file_piece(&fs->file_news, sl, a->data, r.bytes, &done);
        if (e != FX_OK) return e;
        a->bytes = done;
        return FX_OK;
    }
    if (cmd == FX_FILE_CLOSE && q->bytes == sizeof(FxFileRequest)) {
        FxFileRequest r;
        memcpy(&r, q->data, sizeof(r));
        FxZ63FileSlot *sl = file_by_handle(fs, r.handle, token);
        if (!sl) return FX_STALE;
        file_drop(sl, 0);
        return FX_OK;
    }
    return FX_ARGUMENT;
}
