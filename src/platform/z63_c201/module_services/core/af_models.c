/* camera.af.models v2 engine: stage a Z8M1 or raw PCNNP file from SD card, verify header/size/CRC/cmd_head
 * without holding the IPU lock, copy payload under one short try-lock hold, clean cache in bounded chunks,
 * and confirm via chunked DRAM readback CRC. Restore copies stock ROM payload only and is readback-verified. */
#include "af_models_internal.h"
#include "af_models_verify.h"
#include "fenestra_memory.h"

FxAfmState fx_afm;

uint64_t fx_afm_now_ticks(void) { return fx_afm.cfg->ops->ticks(); }
uint64_t fx_afm_ticks_to_ms(uint64_t d)
{
    const uint64_t hz = fx_afm.cfg->ops->rate();
    return hz ? d * 1000u / hz : 0u;
}
uint64_t fx_afm_ticks_to_us(uint64_t d)
{
    const uint64_t hz = fx_afm.cfg->ops->rate();
    return hz ? d * 1000000u / hz : 0u;
}
void fx_afm_copy_name(char dst[AF_MODELS_NAME_BYTES], const char *src)
{
    uint32_t i = 0u;
    for (; i + 1u < AF_MODELS_NAME_BYTES && src && src[i]; ++i) dst[i] = src[i];
    for (; i < AF_MODELS_NAME_BYTES; ++i) dst[i] = '\0';
}
int fx_afm_name_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    for (uint32_t i = 0u; i < AF_MODELS_NAME_BYTES; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 1;
}
void fx_afm_set_state(uint32_t slot, uint32_t st)
{
    if (slot < AF_MODELS_SLOTS && fx_afm.state[slot] != st) { fx_afm.state[slot] = st; fx_afm.transitions++; }
}
static void close_fd(void)
{
    if (fx_afm.fd >= 0) { (void)fx_afm.cfg->ops->card_close(fx_afm.fd); fx_afm.fd = -1; }
}
static void release_stage(void)
{
    close_fd();
    if (fx_afm.stage_buf) { fx_afm.cfg->ops->stage_free(fx_afm.stage_buf); fx_afm.stage_buf = 0; }
}
void fx_afm_clear_active(void)
{
    fx_afm.stage = STAGE_IDLE;
    fx_afm.active_slot = NONE_SLOT;
    fx_afm.waiting_lock = 0u;
    fx_afm.busy_waiting = 0u;
}
static void fail_request(uint32_t err)
{
    const uint32_t slot = fx_afm.active_slot;
    release_stage();
    fx_afm_clear_active();
    if (slot < AF_MODELS_SLOTS) {
        fx_afm.error[slot] = err;
        fx_afm.deferred[slot] = 0u;
        fx_afm_set_state(slot, AF_MODELS_FAILED);
    }
}
static void schedule_restore(uint32_t slot, uint32_t rollback, uint32_t err)
{
    const uint32_t bit = 1u << slot;
    fx_afm.pending_restore |= bit;
    fx_afm.restore_tries[slot] = 0u;
    if (rollback) { fx_afm.rollback_mask |= bit; fx_afm.rollback_error[slot] = err; fx_afm.error[slot] = err; }
    else {
        fx_afm.rollback_mask &= ~bit;
        fx_afm.rollback_error[slot] = 0u;
        fx_afm.requested_name[slot][0] = '\0';
        fx_afm.error[slot] = 0u;
    }
    fx_afm.deferred[slot] = 0u;
    fx_afm_set_state(slot, AF_MODELS_RESTORE_PENDING);
}
static void rollback_to_rom(uint32_t slot, uint32_t err)
{
    release_stage();
    fx_afm_clear_active();
    fx_afm.effective_name[slot][0] = '\0';
    fx_afm.effective_crc[slot] = 0u;
    schedule_restore(slot, 1u, err);
}
static int busy_deferred(void)
{
    const uint32_t slot = fx_afm.active_slot;
    if (!fx_afm.cfg->ops->busy()) { fx_afm.busy_waiting = 0u; return 0; }
    if (!fx_afm.busy_waiting) { fx_afm.busy_waiting = 1u; fx_afm.busy_since_ticks = fx_afm_now_ticks(); fx_afm.busy_count++; }
    if (slot < AF_MODELS_SLOTS) fx_afm.deferred[slot] = 1u;
    if (fx_afm.cfg->busy_timeout_ms && fx_afm_ticks_to_ms(fx_afm_now_ticks() - fx_afm.busy_since_ticks) >= fx_afm.cfg->busy_timeout_ms) {
        fail_request(AF_MODELS_ERR_BUSY);
        return 1;
    }
    return 1;
}
static int begin_next_restore(void)
{
    if (fx_afm.stage != STAGE_IDLE || !fx_afm.pending_restore) return 0;
    for (uint32_t slot = 0u; slot < AF_MODELS_SLOTS; ++slot) {
        if (!(fx_afm.pending_restore & (1u << slot))) continue;
        fx_afm.active_slot = slot;
        fx_afm.rollback = (fx_afm.rollback_mask >> slot) & 1u;
        fx_afm.stage = STAGE_RESTORE_LOCK;
        fx_afm.waiting_lock = 0u;
        return 1;
    }
    return 0;
}

static int feed_payload(const FxAfModelsStock *st, const uint8_t *buf, uint64_t start, uint64_t end)
{
    const uint64_t pstart = start < fx_afm.active_hdr_bytes ? fx_afm.active_hdr_bytes : start;
    if (end <= pstart) return 1;
    const uint32_t pidx = (uint32_t)pstart;
    const uint32_t n = (uint32_t)(end - pstart);
    if (fx_afm.payload_done + n > st->plen) { fail_request(AF_MODELS_ERR_LENGTH); return 0; }
    for (uint32_t i = 0u; i < n && fx_afm.payload_done + i < FX_AFM_CMD_BYTES; ++i) {
        const uint32_t pos = (uint32_t)(fx_afm.payload_done + i);
        if (buf[pidx + i] != (uint8_t)(st->cmd_head[pos >> 2] >> (8u * (pos & 3u)))) {
            fail_request(AF_MODELS_ERR_CMD_HEAD);
            return 0;
        }
    }
    fx_afm.payload_crc = fx_afm_crc32_update((uint32_t)fx_afm.payload_crc, buf + pidx, n);
    fx_afm.payload_done += n;
    return 1;
}

static void step_open(void)
{
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, fx_afm.active_slot);
    if (!st) { fail_request(AF_MODELS_ERR_ARGUMENT); return; }
    char path[96];
    const char drive = fx_afm.cfg->ops->drive();
    int32_t fd = -1;
    for (uint32_t d = 0u; d < fx_afm.cfg->dir_count && fd < 0; ++d)
        if (fx_afm_path(path, (uint32_t)sizeof(path), drive, fx_afm.cfg->dirs[d], fx_afm.active_name))
            fd = fx_afm.cfg->ops->card_open(path, 0u, 0u);
    if (fd < 0) { fail_request(AF_MODELS_ERR_OPEN); return; }
    fx_afm.fd = fd;
    uint8_t hdr[FX_AFM_Z8M1_HEADER];
    uint32_t got = 0u;
    const uint32_t rc = fx_afm.cfg->ops->card_read(fd, hdr, (uint32_t)sizeof(hdr), &got);
    if (rc != 0u || got > sizeof(hdr)) { fail_request(AF_MODELS_ERR_READ); return; }
    FxAfmHeader h;
    if (got < 0x28u || !fx_afm_parse_header(hdr, got, &h)) { fail_request(AF_MODELS_ERR_HEADER); return; }
    if (h.hoff != st->hoff || h.plen != st->plen) { fail_request(AF_MODELS_ERR_SLOT_MISMATCH); return; }
    fx_afm.stage_buf = fx_afm.cfg->ops->stage_alloc(h.file_bytes);
    if (!fx_afm.stage_buf) { fail_request(AF_MODELS_ERR_ALLOC); return; }
    memcpy(fx_afm.stage_buf, hdr, got);
    fx_afm.active_format = h.format;
    fx_afm.active_hdr_bytes = h.hdr_bytes;
    fx_afm.active_expected_crc = h.payload_crc;
    fx_afm.file_bytes = h.file_bytes;
    fx_afm.file_off = got;
    fx_afm.payload_done = 0u;
    fx_afm.payload_crc = fx_afm_crc32_init();
    fx_afm.hdr_seen = 1u;
    if (!feed_payload(st, (const uint8_t *)fx_afm.stage_buf, 0u, got)) return;
    fx_afm.stage = STAGE_READ;
}

static void step_read(void)
{
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, fx_afm.active_slot);
    uint8_t *buf = (uint8_t *)fx_afm.stage_buf;
    if (!st || !buf) { fail_request(AF_MODELS_ERR_ARGUMENT); return; }
    if (fx_afm.file_off >= fx_afm.file_bytes) {
        uint8_t extra = 0u;
        uint32_t got = 0u, rc = fx_afm.cfg->ops->card_read(fx_afm.fd, &extra, 1u, &got);
        if (rc != 0u || got > 1u) { fail_request(AF_MODELS_ERR_READ); return; }
        if (got != 0u) { fail_request(AF_MODELS_ERR_LENGTH); return; }
        fx_afm.stage = STAGE_VERIFY;
        return;
    }
    uint32_t want = fx_afm.cfg->chunk_bytes;
    if ((uint64_t)want > fx_afm.file_bytes - fx_afm.file_off) want = (uint32_t)(fx_afm.file_bytes - fx_afm.file_off);
    uint32_t got = 0u;
    const uint32_t rc = fx_afm.cfg->ops->card_read(fx_afm.fd, buf + (uint32_t)fx_afm.file_off, want, &got);
    if (rc != 0u || got > want) { fail_request(AF_MODELS_ERR_READ); return; }
    if (got == 0u) { fail_request(fx_afm.file_off < fx_afm.file_bytes ? AF_MODELS_ERR_LENGTH : AF_MODELS_ERR_READ); return; }
    const uint64_t start = fx_afm.file_off;
    fx_afm.file_off += got;
    (void)feed_payload(st, buf, start, fx_afm.file_off);
}

static void step_verify(void)
{
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, fx_afm.active_slot);
    close_fd();
    if (!st || !fx_afm.hdr_seen || fx_afm.file_off != fx_afm.file_bytes || fx_afm.payload_done != st->plen) {
        fail_request(AF_MODELS_ERR_LENGTH);
        return;
    }
    const uint32_t final_crc = fx_afm_crc32_final((uint32_t)fx_afm.payload_crc);
    if (fx_afm.active_format == AF_MODELS_FMT_Z8M1 && final_crc != fx_afm.active_expected_crc) {
        fail_request(AF_MODELS_ERR_CRC);
        return;
    }
    fx_afm.active_expected_crc = final_crc;
    FxAfmIpu ipu;
    if (!fx_afm_ipu_resolve(fx_afm.cfg, fx_afm.active_slot, &ipu)) { fail_request(ipu.reason); return; }
    if ((fx_afm.last_sig && ipu.sig != fx_afm.last_sig) || ipu.slot_va != fx_afm.op_slot_va) {
        fail_request(AF_MODELS_ERR_CHANGED);
        return;
    }
    fx_afm.slot_va[fx_afm.active_slot] = ipu.slot_va;
    fx_afm.op_sig = ipu.sig;
    fx_afm.waiting_lock = 0u;
    fx_afm.stage = STAGE_APPLY_LOCK;
}

static void step_apply_lock(void)
{
    const uint32_t slot = fx_afm.active_slot;
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, slot);
    if (!st) { fail_request(AF_MODELS_ERR_ARGUMENT); return; }
    if (busy_deferred()) return;
    if (!fx_afm.waiting_lock) { fx_afm.waiting_lock = 1u; fx_afm.wait_start_ticks = fx_afm_now_ticks(); }
    fx_afm.lock_tries++;
    if (!fx_afm.cfg->ops->lock_try()) {
        if (fx_afm_ticks_to_ms(fx_afm_now_ticks() - fx_afm.wait_start_ticks) >= fx_afm.cfg->lock_timeout_ms) {
            fx_afm.lock_wait_ms += (uint32_t)fx_afm_ticks_to_ms(fx_afm_now_ticks() - fx_afm.wait_start_ticks);
            fail_request(AF_MODELS_ERR_LOCK);
            return;
        }
        fx_afm.deferred[slot] = 1u;
        return;
    }
    fx_afm.deferred[slot] = 0u;
    fx_afm.lock_wait_ms += (uint32_t)fx_afm_ticks_to_ms(fx_afm_now_ticks() - fx_afm.wait_start_ticks);
    fx_afm.lock_acquired_ticks = fx_afm_now_ticks();
    FxAfmIpu ipu;
    uint32_t fault = 0u;
    if (!fx_afm_ipu_resolve(fx_afm.cfg, slot, &ipu)) fault = ipu.reason;
    else if ((fx_afm.last_sig && ipu.sig != fx_afm.last_sig) || ipu.slot_va != fx_afm.op_slot_va) fault = AF_MODELS_ERR_CHANGED;
    else if (!fx_afm.cfg->ops->writable(ipu.slot_va + st->hoff, st->plen)) fault = AF_MODELS_ERR_POOL;
    const uint8_t *src = (const uint8_t *)fx_afm.stage_buf + fx_afm.active_hdr_bytes;
    uint32_t done = 0u;
    while (!fault && done < st->plen) {
        uint32_t len = fx_afm.cfg->flush_chunk;
        if (len > st->plen - done) len = st->plen - done;
        const volatile uint8_t *vp = fx_afm.cfg->ops->view(ipu.slot_va + st->hoff + done, len);
        if (!vp) { fault = AF_MODELS_ERR_POOL; break; }
        memcpy((void *)(uintptr_t)vp, src + done, len);
        fx_afm.cfg->ops->flush(ipu.slot_va + st->hoff + done, len);
        fx_afm.flushes++;
        fx_afm.flush_bytes += len;
        done += len;
    }
    const uint64_t hold = fx_afm_ticks_to_us(fx_afm_now_ticks() - fx_afm.lock_acquired_ticks);
    if (hold > fx_afm.lock_hold_max_us) fx_afm.lock_hold_max_us = (uint32_t)hold;
    fx_afm.cfg->ops->lock_release();
    if (fault) {
        if (done) rollback_to_rom(slot, fault);
        else fail_request(fault);
        return;
    }
    fx_afm.readback_off = 0u;
    fx_afm.readback_crc = fx_afm_crc32_init();
    fx_afm.stage = STAGE_APPLY_READBACK;
}

static void step_apply_readback(void)
{
    const uint32_t slot = fx_afm.active_slot;
    const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, slot);
    if (!st) { fail_request(AF_MODELS_ERR_ARGUMENT); return; }
    FxAfmIpu ipu;
    if (!fx_afm_ipu_resolve(fx_afm.cfg, slot, &ipu)) {
        if (ipu.reason == AF_MODELS_ERR_NOT_READY) fail_request(ipu.reason);
        else rollback_to_rom(slot, ipu.reason);
        return;
    }
    if ((fx_afm.last_sig && ipu.sig != fx_afm.last_sig) || ipu.slot_va != fx_afm.op_slot_va) {
        fail_request(AF_MODELS_ERR_CHANGED);
        return;
    }
    if (fx_afm.readback_off < st->plen) {
        uint32_t len = fx_afm.cfg->readback_chunk;
        if ((uint64_t)len > st->plen - fx_afm.readback_off) len = (uint32_t)(st->plen - fx_afm.readback_off);
        const volatile uint8_t *p = fx_afm.cfg->ops->view(ipu.slot_va + st->hoff + fx_afm.readback_off, len);
        if (!p) { rollback_to_rom(slot, AF_MODELS_ERR_VERIFY); return; }
        fx_afm.readback_crc = fx_afm_crc32_update((uint32_t)fx_afm.readback_crc, (const void *)(uintptr_t)p, len);
        fx_afm.readback_off += len;
    }
    if (fx_afm.readback_off < st->plen) return;
    if (fx_afm_crc32_final((uint32_t)fx_afm.readback_crc) != fx_afm.active_expected_crc) {
        rollback_to_rom(slot, AF_MODELS_ERR_VERIFY);
        return;
    }
    fx_afm_copy_name(fx_afm.effective_name[slot], fx_afm.active_name);
    fx_afm_copy_name(fx_afm.requested_name[slot], fx_afm.active_name);
    fx_afm.effective_crc[slot] = fx_afm.active_expected_crc;
    fx_afm.error[slot] = 0u;
    fx_afm.deferred[slot] = 0u;
    fx_afm.pending_restore &= ~(1u << slot);
    fx_afm.applied_seq = fx_afm.request_seq;
    fx_afm_set_state(slot, AF_MODELS_APPLIED);
    release_stage();
    fx_afm_clear_active();
}

void fx_afm_apply_reload(uint64_t sig)
{
    fx_afm.generation++;
    if (sig) fx_afm.last_sig = sig;
    fx_afm.reload_pending = 0u;
    fx_afm.pending_restore = 0u;
    fx_afm.rollback_mask = 0u;
    for (uint32_t slot = 0u; slot < AF_MODELS_SLOTS; ++slot) {
        const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, slot);
        if (!st) continue;
        const uint32_t stt = fx_afm.state[slot];
        const uint32_t was = fx_afm.effective_name[slot][0] != '\0' || stt == AF_MODELS_APPLIED ||
                             stt == AF_MODELS_RESTORE_PENDING || stt == AF_MODELS_REQUESTED ||
                             stt == AF_MODELS_FAILED ||
                             (stt == AF_MODELS_NOT_READY && fx_afm.error[slot] == AF_MODELS_ERR_RELOAD);
        fx_afm.requested_name[slot][0] = '\0';
        fx_afm.effective_name[slot][0] = '\0';
        fx_afm.effective_crc[slot] = st->crc;
        fx_afm.deferred[slot] = 0u;
        fx_afm.slot_va[slot] = 0u;
        if (was) { fx_afm.error[slot] = AF_MODELS_ERR_RELOAD; fx_afm_set_state(slot, AF_MODELS_RESTORED); }
        else if (stt == AF_MODELS_NOT_READY || stt == AF_MODELS_UNKNOWN) {
            fx_afm.error[slot] = 0u;
            fx_afm_set_state(slot, AF_MODELS_STOCK);
        }
    }
}

static void idle_scan(void)
{
    FxAfmIpu ipu;
    if (!fx_afm_ipu_resolve(fx_afm.cfg, 0u, &ipu)) {
        uint32_t held = 0u;
        for (uint32_t slot = 0u; slot < AF_MODELS_SLOTS; ++slot) {
            const uint32_t stt = fx_afm.state[slot];
            if (fx_afm.effective_name[slot][0] != '\0' || fx_afm.pending_restore || stt == AF_MODELS_APPLIED ||
                stt == AF_MODELS_RESTORE_PENDING || (stt == AF_MODELS_NOT_READY && fx_afm.error[slot] == AF_MODELS_ERR_RELOAD))
                held = 1u;
        }
        if (held) fx_afm.reload_pending = 1u;
        fx_afm.pending_restore = 0u;
        fx_afm.rollback_mask = 0u;
        for (uint32_t slot = 0u; slot < AF_MODELS_SLOTS; ++slot) {
            if (!fx_afm_stock(fx_afm.cfg, slot)) continue;
            fx_afm.requested_name[slot][0] = '\0';
            fx_afm.effective_name[slot][0] = '\0';
            fx_afm.effective_crc[slot] = 0u;
            fx_afm.deferred[slot] = 0u;
            fx_afm.error[slot] = fx_afm.reload_pending ? AF_MODELS_ERR_RELOAD : 0u;
            fx_afm_set_state(slot, AF_MODELS_NOT_READY);
        }
        return;
    }
    if (!fx_afm.last_sig) fx_afm.last_sig = ipu.sig;
    else if (fx_afm.reload_pending || ipu.sig != fx_afm.last_sig) { fx_afm_apply_reload(ipu.sig); return; }
    for (uint32_t slot = 0u; slot < AF_MODELS_SLOTS; ++slot) {
        const FxAfModelsStock *st = fx_afm_stock(fx_afm.cfg, slot);
        if (!st) continue;
        FxAfmIpu one;
        if (fx_afm_ipu_resolve(fx_afm.cfg, slot, &one)) {
            fx_afm.slot_va[slot] = one.slot_va;
            if (fx_afm.state[slot] == AF_MODELS_UNKNOWN || fx_afm.state[slot] == AF_MODELS_NOT_READY) {
                fx_afm.effective_crc[slot] = st->crc;
                fx_afm.error[slot] = 0u;
                fx_afm_set_state(slot, AF_MODELS_STOCK);
            }
        } else {
            fx_afm.slot_va[slot] = 0u;
            fx_afm.error[slot] = one.reason;
            fx_afm_set_state(slot, AF_MODELS_NOT_READY);
        }
    }
}

void fx_afm_abort_staging(void)
{
    const uint32_t slot = fx_afm.active_slot;
    release_stage();
    fx_afm_clear_active();
    if (slot < AF_MODELS_SLOTS) {
        fx_afm_copy_name(fx_afm.requested_name[slot], fx_afm.effective_name[slot]);
        fx_afm.error[slot] = 0u;
        fx_afm.deferred[slot] = 0u;
        fx_afm_set_state(slot, fx_afm.effective_name[slot][0] ? AF_MODELS_APPLIED : AF_MODELS_STOCK);
    }
}

void fx_af_models_tick(void)
{
    if (!fx_afm.cfg || !fx_afm.cfg->ops) return;
    if (fx_afm.stage == STAGE_IDLE) {
        idle_scan();
        if (fx_afm.pending_restore) (void)begin_next_restore();
    }
    if (fx_afm.stage == STAGE_OPEN || fx_afm.stage == STAGE_READ) {
        if (busy_deferred()) return;
        if (fx_afm.stage == STAGE_OPEN) step_open(); else step_read();
        return;
    }
    switch (fx_afm.stage) {
    case STAGE_VERIFY: step_verify(); break;
    case STAGE_APPLY_LOCK: step_apply_lock(); break;
    case STAGE_APPLY_READBACK: step_apply_readback(); break;
    case STAGE_RESTORE_LOCK: fx_afm_step_restore_lock(); break;
    case STAGE_RESTORE_READBACK: fx_afm_step_restore_readback(); break;
    default: break;
    }
}

void fx_af_models_stop(void)
{
    if (!fx_afm.cfg || !fx_afm.cfg->ops) return;
    if (fx_afm.stage != STAGE_IDLE) {
        if (fx_afm.stage == STAGE_OPEN || fx_afm.stage == STAGE_READ ||
            fx_afm.stage == STAGE_VERIFY || fx_afm.stage == STAGE_APPLY_LOCK) {
            fx_afm_abort_staging();
        } else if (fx_afm.stage == STAGE_APPLY_READBACK) {
            const uint32_t slot = fx_afm.active_slot;
            release_stage();
            fx_afm_clear_active();
            fx_afm.effective_name[slot][0] = '\0';
            fx_afm.effective_crc[slot] = 0u;
            schedule_restore(slot, 1u, AF_MODELS_ERR_VERIFY);
        }
    }
    for (uint32_t slot = 0u; slot < AF_MODELS_SLOTS; ++slot) {
        if (!fx_afm_stock(fx_afm.cfg, slot)) continue;
        if (fx_afm.effective_name[slot][0] && !(fx_afm.pending_restore & (1u << slot))) {
            fx_afm.requested_name[slot][0] = '\0';
            schedule_restore(slot, 0u, 0u);
        }
    }
    for (uint32_t n = 0u; n < 256u; ++n) {
        if (fx_afm.stage == STAGE_IDLE && !begin_next_restore()) break;
        const uint32_t before = fx_afm.pending_restore;
        if (fx_afm.stage == STAGE_RESTORE_LOCK) {
            fx_afm_step_restore_lock();
            if (fx_afm.stage == STAGE_RESTORE_LOCK) break;
        } else if (fx_afm.stage == STAGE_RESTORE_READBACK) {
            fx_afm_step_restore_readback();
        } else break;
        if (fx_afm.stage == STAGE_IDLE && fx_afm.pending_restore == before) break;
    }
}

void fx_af_models_init(const FxAfModelsConfig *cfg)
{
    memset(&fx_afm, 0, sizeof(fx_afm));
    fx_afm.cfg = cfg;
    for (uint32_t i = 0u; i < AF_MODELS_SLOTS; ++i) fx_afm.state[i] = AF_MODELS_NOT_READY;
    fx_afm.last_slot = NONE_SLOT;
    fx_afm.active_slot = NONE_SLOT;
    fx_afm.fd = -1;
}
