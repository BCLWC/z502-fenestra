/* camera.af.models v2 service entry: status, dynamic SD-card scan/list, single-slot apply, and ROM restore. */
#include "af_models_internal.h"
#include "af_models_verify.h"
#include "fenestra_memory.h"

static void finish_restore_reload(uint32_t slot, uint64_t sig)
{
    if (sig) {
        fx_afm_apply_reload(sig);
        fx_afm_clear_active();
        return;
    }
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, slot);
    fx_afm.generation++;
    fx_afm.reload_pending = 1u;
    fx_afm.pending_restore &= ~(1u << slot);
    fx_afm.rollback_mask &= ~(1u << slot);
    fx_afm.effective_name[slot][0] = '\0';
    fx_afm.requested_name[slot][0] = '\0';
    fx_afm.effective_crc[slot] = st ? st->crc : 0u;
    fx_afm.error[slot] = AF_MODELS_ERR_RELOAD;
    fx_afm.deferred[slot] = 0u;
    fx_afm_set_state(slot, AF_MODELS_RESTORED);
    fx_afm_clear_active();
}

static void restore_fault(uint32_t slot, uint32_t err)
{
    fx_afm.error[slot] = err;
    if (++fx_afm.restore_tries[slot] >= 3u) {
        fx_afm.pending_restore &= ~(1u << slot);
        fx_afm.rollback_mask &= ~(1u << slot);
        fx_afm.deferred[slot] = 0u;
        fx_afm.restore_tries[slot] = 0u;
        fx_afm_set_state(slot, AF_MODELS_FAILED);
    }
    fx_afm_clear_active();
}

void fx_afm_step_restore_lock(void)
{
    const uint32_t slot = fx_afm.active_slot;
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, slot);
    if (!st) { fx_afm.pending_restore &= ~(1u << slot); fx_afm_clear_active(); return; }
    if (!fx_afm.waiting_lock) { fx_afm.waiting_lock = 1u; fx_afm.wait_start_ticks = fx_afm_now_ticks(); }
    fx_afm.lock_tries++;
    if (!fx_afm.cfg->ops->lock_try()) { fx_afm.deferred[slot] = 1u; return; }
    fx_afm.deferred[slot] = 0u;
    fx_afm.lock_wait_ms += (uint32_t)fx_afm_ticks_to_ms(fx_afm_now_ticks() - fx_afm.wait_start_ticks);
    fx_afm.lock_acquired_ticks = fx_afm_now_ticks();
    FxAfmIpu ipu;
    uint32_t fault = 0u;
    if (!fx_afm_ipu_resolve(fx_afm.cfg, slot, &ipu)) {
        fx_afm.cfg->ops->lock_release();
        if (ipu.reason == AF_MODELS_ERR_NOT_READY) finish_restore_reload(slot, 0u);
        else restore_fault(slot, ipu.reason);
        return;
    }
    if (fx_afm.last_sig && ipu.sig != fx_afm.last_sig) {
        fx_afm.cfg->ops->lock_release();
        finish_restore_reload(slot, ipu.sig);
        return;
    }
    if (!fx_afm.cfg->ops->writable(ipu.slot_va + st->hoff, st->plen)) fault = AF_MODELS_ERR_POOL;
    for (uint32_t done = 0u; !fault && done < st->plen;) {
        uint32_t len = fx_afm.cfg->flush_chunk;
        if (len > st->plen - done) len = st->plen - done;
        const volatile uint8_t *rp = fx_afm.cfg->ops->view(st->rom_va + st->hoff + done, len);
        const volatile uint8_t *wp = fx_afm.cfg->ops->view(ipu.slot_va + st->hoff + done, len);
        if (!rp || !wp) { fault = AF_MODELS_ERR_ROM; break; }
        memcpy((void *)(uintptr_t)wp, (const void *)(uintptr_t)rp, len);
        fx_afm.cfg->ops->flush(ipu.slot_va + st->hoff + done, len);
        fx_afm.flushes++;
        fx_afm.flush_bytes += len;
        done += len;
    }
    const uint64_t hold = fx_afm_ticks_to_us(fx_afm_now_ticks() - fx_afm.lock_acquired_ticks);
    if (hold > fx_afm.lock_hold_max_us) fx_afm.lock_hold_max_us = (uint32_t)hold;
    fx_afm.cfg->ops->lock_release();
    if (fault) { restore_fault(slot, fault); return; }
    fx_afm.readback_off = 0u;
    fx_afm.readback_crc = fx_afm_crc32_init();
    fx_afm.stage = STAGE_RESTORE_READBACK;
}

void fx_afm_step_restore_readback(void)
{
    const uint32_t slot = fx_afm.active_slot;
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, slot);
    if (!st) { fx_afm.pending_restore &= ~(1u << slot); fx_afm_clear_active(); return; }
    FxAfmIpu ipu;
    if (!fx_afm_ipu_resolve(fx_afm.cfg, slot, &ipu)) {
        if (ipu.reason == AF_MODELS_ERR_NOT_READY) { finish_restore_reload(slot, 0u); return; }
        restore_fault(slot, ipu.reason);
        return;
    }
    if (fx_afm.last_sig && ipu.sig != fx_afm.last_sig) { finish_restore_reload(slot, ipu.sig); return; }
    if (fx_afm.readback_off < st->plen) {
        uint32_t len = fx_afm.cfg->readback_chunk;
        if ((uint64_t)len > st->plen - fx_afm.readback_off) len = (uint32_t)(st->plen - fx_afm.readback_off);
        const volatile uint8_t *p = fx_afm.cfg->ops->view(ipu.slot_va + st->hoff + fx_afm.readback_off, len);
        if (!p) { restore_fault(slot, AF_MODELS_ERR_VERIFY); return; }
        fx_afm.readback_crc = fx_afm_crc32_update((uint32_t)fx_afm.readback_crc, (const void *)(uintptr_t)p, len);
        fx_afm.readback_off += len;
    }
    if (fx_afm.readback_off < st->plen) return;
    if (fx_afm_crc32_final((uint32_t)fx_afm.readback_crc) != st->crc) {
        restore_fault(slot, AF_MODELS_ERR_VERIFY);
        return;
    }
    const uint32_t rollback = (fx_afm.rollback_mask >> slot) & 1u;
    const uint32_t rerr = fx_afm.rollback_error[slot];
    fx_afm.pending_restore &= ~(1u << slot);
    fx_afm.rollback_mask &= ~(1u << slot);
    fx_afm.restore_tries[slot] = 0u;
    fx_afm.effective_name[slot][0] = '\0';
    fx_afm.effective_crc[slot] = st->crc;
    fx_afm.deferred[slot] = 0u;
    if (rollback) { fx_afm.error[slot] = rerr; fx_afm_set_state(slot, AF_MODELS_FAILED); }
    else {
        fx_afm.requested_name[slot][0] = '\0';
        fx_afm.error[slot] = 0u;
        fx_afm_set_state(slot, AF_MODELS_RESTORED);
        fx_afm.applied_seq = fx_afm.request_seq;
    }
    fx_afm_clear_active();
}

static void reply_status(FxServiceReply *a)
{
    AfModelsStatus st;
    memset(&st, 0, sizeof(st));
    for (uint32_t i = 0u; i < AF_MODELS_SLOTS; ++i) {
        st.state[i] = fx_afm.state[i];
        st.error[i] = fx_afm.error[i];
        st.deferred[i] = fx_afm.deferred[i];
        st.effective_crc[i] = fx_afm.effective_crc[i];
        st.slot_va[i] = fx_afm.slot_va[i];
        fx_afm_copy_name(st.effective_name[i], fx_afm.effective_name[i]);
        fx_afm_copy_name(st.requested_name[i], fx_afm.requested_name[i]);
    }
    st.flush_bytes = fx_afm.flush_bytes;
    st.request_seq = fx_afm.request_seq;
    st.applied_seq = fx_afm.applied_seq;
    st.active_slot = fx_afm.last_slot;
    st.pending_restore = fx_afm.pending_restore;
    st.generation = fx_afm.generation;
    st.scan_seq = fx_afm.scan_seq;
    st.discovered_total = fx_afm.discovered_count;
    st.lock_tries = fx_afm.lock_tries;
    st.lock_wait_ms = fx_afm.lock_wait_ms;
    st.lock_hold_max_us = fx_afm.lock_hold_max_us;
    st.flushes = fx_afm.flushes;
    st.transitions = fx_afm.transitions;
    st.busy_count = fx_afm.busy_count;
    memcpy(a->data, &st, sizeof(st));
    a->bytes = (uint32_t)sizeof(st);
}

static int probe_one_file(uint32_t dir_idx, const char *dir, const FxAfModelsDirent *ent, AfModelsDiscovered *out)
{
    char path[96];
    if (!fx_afm_path(path, (uint32_t)sizeof(path), fx_afm.cfg->ops->drive(), dir, ent->name)) return 0;
    const int32_t fd = fx_afm.cfg->ops->card_open(path, 0u, 0u);
    if (fd < 0) return 0;
    uint8_t probe[FX_AFM_PCNNP_PROBE_MAX + FX_AFM_CMD_BYTES];
    uint32_t got = 0u;
    const uint32_t rc = fx_afm.cfg->ops->card_read(fd, probe, (uint32_t)sizeof(probe), &got);
    (void)fx_afm.cfg->ops->card_close(fd);
    if (rc != 0u || got < 0x28u) return 0;
    FxAfmHeader h;
    if (!fx_afm_parse_header(probe, got, &h) || ent->bytes != (uint64_t)h.file_bytes) return 0;
    const FxAfModelsStock *st = fx_afm_classify_slot(fx_afm.cfg, h.hoff, h.plen);
    if (!st || got < h.hdr_bytes + FX_AFM_CMD_BYTES) return 0;
    for (uint32_t i = 0u; i < FX_AFM_CMD_BYTES; ++i) {
        if (probe[h.hdr_bytes + i] != (uint8_t)(st->cmd_head[i >> 2] >> (8u * (i & 3u)))) return 0;
    }
    memset(out, 0, sizeof(*out));
    out->slot = st->slot;
    out->format = h.format;
    out->model_version = h.model_version;
    out->payload_crc = h.payload_crc;
    out->file_bytes = h.file_bytes;
    out->dir_idx = dir_idx;
    fx_afm_copy_name(out->filename, ent->name);
    return 1;
}

static int already_discovered(const char *name)
{
    for (uint32_t i = 0u; i < fx_afm.discovered_count; ++i)
        if (fx_afm_name_eq(fx_afm.discovered[i].filename, name)) return 1;
    return 0;
}

static FxResult do_scan(FxServiceReply *a)
{
    AfModelsScanSummary sum;
    memset(&sum, 0, sizeof(sum));
    fx_afm.discovered_count = 0u;
    fx_afm.last_skipped = 0u;
    fx_afm.last_dirs_ok = 0u;
    const char drive = fx_afm.cfg->ops->drive();
    for (uint32_t d = 0u; d < fx_afm.cfg->dir_count && fx_afm.cfg->ops->dir_open; ++d) {
        char dpath[96];
        if (!fx_afm_dir_path(dpath, (uint32_t)sizeof(dpath), drive, fx_afm.cfg->dirs[d])) continue;
        const int32_t dfd = fx_afm.cfg->ops->dir_open(dpath);
        if (dfd < 0) continue;
        fx_afm.last_dirs_ok |= 1u << d;
        for (uint32_t step = 0u; step < 256u && fx_afm.discovered_count < AF_MODELS_MAX_DISCOVERED; ++step) {
            FxAfModelsDirent ent;
            memset(&ent, 0, sizeof(ent));
            if (fx_afm.cfg->ops->dir_next(dfd, &ent) <= 0) break;
            if (ent.is_dir || !fx_afm_valid_basename(ent.name)) continue;
            if (already_discovered(ent.name)) continue;
            if (ent.bytes < 0x10000u || ent.bytes > 0x00300000u) { fx_afm.last_skipped++; continue; }
            AfModelsDiscovered item;
            if (probe_one_file(d, fx_afm.cfg->dirs[d], &ent, &item)) {
                fx_afm.discovered[fx_afm.discovered_count++] = item;
                if (item.slot < AF_MODELS_SLOTS) sum.slot_count[item.slot]++;
            } else {
                fx_afm.last_skipped++;
            }
        }
        fx_afm.cfg->ops->dir_close(dfd);
    }
    fx_afm.scan_seq++;
    sum.total = fx_afm.discovered_count;
    sum.scan_seq = fx_afm.scan_seq;
    sum.skipped = fx_afm.last_skipped;
    sum.dirs_ok = fx_afm.last_dirs_ok;
    memcpy(a->data, &sum, sizeof(sum));
    a->bytes = (uint32_t)sizeof(sum);
    return FX_OK;
}

static FxResult do_list(const AfModelsListQuery *q, FxServiceReply *a)
{
    if (q->slot_filter != AF_MODELS_SLOT_ALL && q->slot_filter >= AF_MODELS_SLOTS) return FX_ARGUMENT;
    AfModelsListPage page;
    memset(&page, 0, sizeof(page));
    page.offset = q->offset;
    page.scan_seq = fx_afm.scan_seq;
    for (uint32_t i = 0u; i < fx_afm.discovered_count; ++i) {
        const AfModelsDiscovered *it = &fx_afm.discovered[i];
        if (q->slot_filter != AF_MODELS_SLOT_ALL && it->slot != q->slot_filter) continue;
        if (page.total >= q->offset && page.count < AF_MODELS_LIST_PAGE_MAX)
            page.items[page.count++] = *it;
        page.total++;
    }
    memcpy(a->data, &page, sizeof(page));
    a->bytes = (uint32_t)sizeof(page);
    return FX_OK;
}

static int slot_needs_restore(uint32_t slot)
{
    const uint32_t stt = fx_afm.state[slot];
    return fx_afm.effective_name[slot][0] != '\0' || stt == AF_MODELS_APPLIED || stt == AF_MODELS_REQUESTED ||
           stt == AF_MODELS_FAILED || stt == AF_MODELS_RESTORE_PENDING || ((fx_afm.pending_restore >> slot) & 1u) != 0u;
}

static FxResult do_restore_mask(uint32_t slot_mask, FxServiceReply *a)
{
    if (fx_afm.stage != STAGE_IDLE) {
        if (fx_afm.stage == STAGE_OPEN || fx_afm.stage == STAGE_READ ||
            fx_afm.stage == STAGE_VERIFY || fx_afm.stage == STAGE_APPLY_LOCK)
            fx_afm_abort_staging();
        else return FX_BUSY;
    }
    uint32_t need = 0u, first = NONE_SLOT;
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) {
        if (!((slot_mask >> s) & 1u) || !fx_afm_stock(fx_afm.cfg, s)) continue;
        if (slot_needs_restore(s)) { need = 1u; if (first == NONE_SLOT) first = s; }
    }
    FxAfmIpu ipu;
    if (!need) {
        const uint32_t check = (first != NONE_SLOT) ? first : 0u;
        if (!fx_afm_ipu_resolve(fx_afm.cfg, check, &ipu)) { reply_status(a); return FX_STATE; }
        if (!fx_afm.last_sig) fx_afm.last_sig = ipu.sig;
        else if (ipu.sig != fx_afm.last_sig) fx_afm_apply_reload(ipu.sig);
        reply_status(a);
        return FX_OK;
    }
    if (!fx_afm_ipu_resolve(fx_afm.cfg, first, &ipu)) {
        fx_afm.error[first] = ipu.reason;
        fx_afm_set_state(first, AF_MODELS_NOT_READY);
        reply_status(a);
        return FX_STATE;
    }
    if (!fx_afm.last_sig) fx_afm.last_sig = ipu.sig;
    else if (ipu.sig != fx_afm.last_sig) { fx_afm_apply_reload(ipu.sig); reply_status(a); return FX_OK; }
    fx_afm.request_seq++;
    fx_afm.last_slot = first;
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) {
        if (!((slot_mask >> s) & 1u) || !fx_afm_stock(fx_afm.cfg, s) || !slot_needs_restore(s)) continue;
        fx_afm.requested_name[s][0] = '\0';
        fx_afm.pending_restore |= 1u << s;
        fx_afm.rollback_mask &= ~(1u << s);
        fx_afm.rollback_error[s] = 0u;
        fx_afm.error[s] = 0u;
        fx_afm.deferred[s] = 0u;
        fx_afm_set_state(s, AF_MODELS_RESTORE_PENDING);
    }
    reply_status(a);
    return FX_OK;
}

static FxResult do_apply(const AfModelsApplyRequest *req, FxServiceReply *a)
{
    if (req->slot >= AF_MODELS_SLOTS || (req->flags & ~AF_MODELS_REQ_FORCE) != 0u) return FX_ARGUMENT;
    if (!fx_afm_stock(fx_afm.cfg, req->slot)) return FX_ARGUMENT;
    if (req->filename[0] == '\0') return do_restore_mask(1u << req->slot, a);
    if (!fx_afm_valid_basename(req->filename)) return FX_ARGUMENT;
    if (fx_afm.stage != STAGE_IDLE) {
        if (fx_afm.stage == STAGE_OPEN || fx_afm.stage == STAGE_READ ||
            fx_afm.stage == STAGE_VERIFY || fx_afm.stage == STAGE_APPLY_LOCK)
            fx_afm_abort_staging();
        else return FX_BUSY;
    }
    if (!(req->flags & AF_MODELS_REQ_FORCE) && fx_afm.state[req->slot] == AF_MODELS_APPLIED &&
        fx_afm_name_eq(fx_afm.effective_name[req->slot], req->filename)) {
        reply_status(a);
        return FX_OK;
    }
    FxAfmIpu ipu;
    if (!fx_afm_ipu_resolve(fx_afm.cfg, req->slot, &ipu)) {
        fx_afm.error[req->slot] = ipu.reason;
        fx_afm_set_state(req->slot, AF_MODELS_NOT_READY);
        reply_status(a);
        return FX_STATE;
    }
    if (!fx_afm.last_sig) fx_afm.last_sig = ipu.sig;
    else if (ipu.sig != fx_afm.last_sig) fx_afm_apply_reload(ipu.sig);
    fx_afm.last_sig = ipu.sig;
    fx_afm.request_seq++;
    fx_afm.last_slot = req->slot;
    fx_afm.active_slot = req->slot;
    fx_afm_copy_name(fx_afm.active_name, req->filename);
    fx_afm_copy_name(fx_afm.requested_name[req->slot], req->filename);
    fx_afm.error[req->slot] = 0u;
    fx_afm.deferred[req->slot] = 0u;
    fx_afm.slot_va[req->slot] = ipu.slot_va;
    fx_afm.op_slot_va = ipu.slot_va;
    fx_afm.op_sig = ipu.sig;
    fx_afm.rollback = 0u;
    fx_afm.waiting_lock = 0u;
    fx_afm.busy_waiting = 0u;
    fx_afm.stage = STAGE_OPEN;
    fx_afm_set_state(req->slot, AF_MODELS_REQUESTED);
    reply_status(a);
    return FX_OK;
}

FxResult fx_af_models_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a)
{
    (void)owner;
    if (!fx_afm.cfg || !fx_afm.cfg->ops || !q || !a) return FX_ARGUMENT;
    a->bytes = 0u;
    if (op == AF_MODELS_STATUS) { if (q->bytes) return FX_ARGUMENT; reply_status(a); return FX_OK; }
    if (op == AF_MODELS_SCAN) { if (q->bytes) return FX_ARGUMENT; return do_scan(a); }
    if (op == AF_MODELS_LIST) {
        AfModelsListQuery lq;
        if (q->bytes != (uint32_t)sizeof(lq)) return FX_ARGUMENT;
        memcpy(&lq, q->data, sizeof(lq));
        return do_list(&lq, a);
    }
    if (op == AF_MODELS_APPLY) {
        AfModelsApplyRequest req;
        if (q->bytes != (uint32_t)sizeof(req)) return FX_ARGUMENT;
        memcpy(&req, q->data, sizeof(req));
        req.filename[AF_MODELS_NAME_BYTES - 1u] = '\0';
        return do_apply(&req, a);
    }
    if (op == AF_MODELS_RESTORE) {
        if (q->bytes) return FX_ARGUMENT;
        return do_restore_mask((1u << AF_MODELS_SLOTS) - 1u, a);
    }
    return FX_ARGUMENT;
}
