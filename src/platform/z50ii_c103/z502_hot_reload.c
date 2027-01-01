/* Z50II C1.03 plugin hot-reload state machine (zero .data/.bss).
 * All mutable state lives inside FxZ63FeatureState.hot.
 * UI/USB threads only enqueue requests via atomic z502_hot_request();
 * all SD card I/O, validation, reclaim and restart run on the loader task. */
#include "z502_hot_reload.h"
#include "fenestra_memory.h"

static char hot_upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - ('a' - 'A')) : c; }
static int hot_strieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (;;) { char ca = hot_upper(*a++), cb = hot_upper(*b++); if (ca != cb) return 0; if (!ca) return 1; }
}
static uint32_t hot_strlen(const char *s) { uint32_t n = 0u; while (s && s[n]) ++n; return n; }
static void hot_copy_str(char *dst, uint32_t cap, const char *src) {
    if (!cap) return;
    uint32_t i = 0u; while (src && src[i] && i + 1u < cap) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}
static int hot_is_wlm(const char *name) {
    uint32_t n = hot_strlen(name);
    if (n < 5u || n >= FX_Z502_HOT_NAME_MAX || name[0] == '.' || name[0] == '_') return 0;
    for (uint32_t i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c > 0x7eu || c == '/' || c == '\\' || c == ':') return 0;
    }
    return hot_strieq(name + n - 4u, ".WLM");
}
static void hot_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
void z502_hot_init(Z502HotReloadState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    atomic_init(&st->state, FX_Z502_HOT_IDLE); atomic_init(&st->result, FX_Z502_HOT_RES_NONE);
    atomic_init(&st->updated, 0u); atomic_init(&st->failed, 0u); atomic_init(&st->skipped, 0u);
    atomic_init(&st->req_pending, 0u); atomic_init(&st->req_lock, 0u); atomic_init(&st->abort_req, 0u);
}
void z502_hot_abort(Z502HotReloadState *st) {
    if (st) atomic_store_explicit(&st->abort_req, 1u, memory_order_release);
}

FxResult z502_hot_request(Z502HotReloadState *st, uint32_t mode, const char *target_name) {
    if (!st || (mode != FX_Z502_HOT_MODE_RELOAD && mode != FX_Z502_HOT_MODE_UNLOAD))
        return FX_ARGUMENT;
    if (mode == FX_Z502_HOT_MODE_UNLOAD && (!target_name || !hot_is_wlm(target_name)))
        return FX_ARGUMENT;
    if (target_name && target_name[0] && !hot_is_wlm(target_name))
        return FX_ARGUMENT;
    uint32_t zero = 0u;
    if (!atomic_compare_exchange_strong_explicit(&st->req_lock, &zero, 1u,
            memory_order_acquire, memory_order_relaxed))
        return FX_BUSY;
    if (atomic_load_explicit(&st->state, memory_order_acquire) != FX_Z502_HOT_IDLE ||
        atomic_load_explicit(&st->req_pending, memory_order_acquire) != 0u) {
        atomic_store_explicit(&st->req_lock, 0u, memory_order_release);
        return FX_BUSY;
    }
    st->req_mode = mode;
    hot_copy_str(st->req_target, sizeof(st->req_target), target_name ? target_name : "");
    atomic_store_explicit(&st->result, FX_Z502_HOT_RES_RUNNING, memory_order_release);
    atomic_store_explicit(&st->req_pending, 1u, memory_order_release);
    atomic_store_explicit(&st->req_lock, 0u, memory_order_release);
    return FX_OK;
}

void z502_hot_status(const Z502HotReloadState *st, uint32_t *state, uint32_t *result,
                     uint32_t *updated, uint32_t *failed, uint32_t *skipped) {
    if (!st) return;
    if (state) *state = atomic_load_explicit(&st->state, memory_order_acquire);
    if (result) *result = atomic_load_explicit(&st->result, memory_order_acquire);
    if (updated) *updated = atomic_load_explicit(&st->updated, memory_order_acquire);
    if (failed) *failed = atomic_load_explicit(&st->failed, memory_order_acquire);
    if (skipped) *skipped = atomic_load_explicit(&st->skipped, memory_order_acquire);
}

/* Fixed 64-byte plugin record: char file[48]; u32 phase; u32 generation; u32 flags; u32 slot; */
uint32_t z502_hot_list(const Z502HotOps *ops, void *ctx, uint32_t offset,
                       uint8_t *out, uint32_t out_cap, uint32_t *out_count, uint32_t *has_more) {
    if (out_count) *out_count = 0u;
    if (has_more) *has_more = 0u;
    if (!ops || !out || !out_count || !has_more || out_cap < FX_Z502_HOT_PLUGIN_RECORD)
        return 0u;
    uint32_t cap = out_cap / FX_Z502_HOT_PLUGIN_RECORD;
    uint32_t total = ops->module_count ? ops->module_count(ctx) : 0u;
    uint32_t idx = 0u, emitted = 0u;
    for (uint32_t i = 0u; i < total; ++i) {
        const char *f = ops->slot_file ? ops->slot_file(ctx, i) : 0;
        if (!f || !f[0]) continue;
        if (idx++ < offset) continue;
        if (emitted >= cap) { *has_more = 1u; break; }
        uint8_t *rec = out + emitted * FX_Z502_HOT_PLUGIN_RECORD;
        memset(rec, 0, FX_Z502_HOT_PLUGIN_RECORD);
        hot_copy_str((char *)rec, FX_Z502_HOT_NAME_MAX, f);
        uint32_t ph = ops->slot_phase ? ops->slot_phase(ctx, i) : 0u;
        uint32_t gen = ops->slot_generation ? ops->slot_generation(ctx, i) : 0u;
        uint32_t flags = 0u;
        if (ops->slot_responded && ops->slot_responded(ctx, i)) flags |= 1u;
        if (ops->slot_is_resident && ops->slot_is_resident(ctx, i)) flags |= 2u;
        hot_put32(rec + 48u, ph);
        hot_put32(rec + 52u, gen);
        hot_put32(rec + 56u, flags);
        hot_put32(rec + 60u, i);
        ++emitted;
    }
    *out_count = emitted;
    return emitted * FX_Z502_HOT_PLUGIN_RECORD;
}

static int find_slot_by_file(const Z502HotOps *ops, void *ctx, const char *name) {
    uint32_t n = ops->module_count ? ops->module_count(ctx) : 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        const char *f = ops->slot_file ? ops->slot_file(ctx, i) : 0;
        if (f && hot_strieq(f, name)) return (int)i;
    }
    return -1;
}

static void hot_finish(Z502HotReloadState *st, const Z502HotOps *ops, void *ctx, uint32_t res_override) {
    uint32_t up = atomic_load_explicit(&st->updated, memory_order_acquire);
    uint32_t fl = atomic_load_explicit(&st->failed, memory_order_acquire);
    uint32_t res = res_override ? res_override : (fl ? FX_Z502_HOT_RES_FAILED : (up ? FX_Z502_HOT_RES_UPDATED : FX_Z502_HOT_RES_NO_CHANGE));
    st->q_head = 0u; st->q_count = 0u;
    atomic_store_explicit(&st->result, res, memory_order_release);
    atomic_store_explicit(&st->state, FX_Z502_HOT_IDLE, memory_order_release);
    if (ops && ops->on_changed) ops->on_changed(ctx);
}
static void hot_bump_counter(_Atomic uint32_t *c) { atomic_fetch_add_explicit(c, 1u, memory_order_acq_rel); }
static int hot_enqueue(Z502HotReloadState *st, uint32_t slot, uint32_t action, const FxDiscoveredModule *entry) {
    if (st->q_count >= FX_Z502_HOT_QUEUE_MAX) return 0;
    Z502HotTask *t = &st->queue[st->q_count++];
    t->slot = slot; t->action = action;
    if (entry) t->entry = *entry; else memset(&t->entry, 0, sizeof(t->entry));
    return 1;
}
static int hot_handle_quiesced(Z502HotReloadState *st, const Z502HotOps *ops, void *ctx, Z502HotTask *t, uint64_t now) {
    if (t->action == FX_Z502_HOT_ACT_UNLOAD) {
        FxResult rr = ops->worker_reclaim ? ops->worker_reclaim(ctx, t->slot) : FX_CAPABILITY;
        if (rr == FX_OK) { hot_bump_counter(&st->updated); if (ops->on_changed) ops->on_changed(ctx); }
        else if (rr == FX_STATE) hot_bump_counter(&st->skipped);
        else hot_bump_counter(&st->failed);
        ++st->q_head; return 0;
    }
    if (!ops->env_ready || !ops->env_ready(ctx)) { hot_finish(st, ops, ctx, FX_Z502_HOT_RES_BUSY_STATE); return -1; }
    uint32_t gen = ops->slot_generation ? ops->slot_generation(ctx, t->slot) + 1u : 2u;
    FxResult rr = ops->worker_restart ? ops->worker_restart(ctx, t->slot, &t->entry, gen) : FX_CAPABILITY;
    if (rr != FX_OK) { hot_bump_counter(&st->failed); ++st->q_head; return 0; }
    if (ops->on_changed) ops->on_changed(ctx);
    st->deadline_ms = now + FX_Z502_HOT_READY_MS;
    atomic_store_explicit(&st->state, FX_Z502_HOT_WAIT_READY, memory_order_release);
    return 1;
}
static void hot_begin_next(Z502HotReloadState *st, const Z502HotOps *ops, void *ctx, uint64_t now) {
    while (st->q_head < st->q_count) {
        Z502HotTask *t = &st->queue[st->q_head];
        if (t->action == FX_Z502_HOT_ACT_START_NEW) {
            if (!ops->env_ready || !ops->env_ready(ctx)) { hot_finish(st, ops, ctx, FX_Z502_HOT_RES_BUSY_STATE); return; }
            uint32_t slot = ops->module_count ? ops->module_count(ctx) : t->slot;
            uint32_t cap = ops->module_capacity ? ops->module_capacity(ctx) : 0u;
            if (slot >= cap || !ops->worker_start_new || !ops->worker_start_new(ctx, slot, &t->entry)) {
                hot_bump_counter(&st->failed); ++st->q_head; continue;
            }
            t->slot = slot;
            if (ops->on_changed) ops->on_changed(ctx);
            st->deadline_ms = now + FX_Z502_HOT_READY_MS;
            atomic_store_explicit(&st->state, FX_Z502_HOT_WAIT_READY, memory_order_release);
            return;
        }
        uint32_t ph = ops->slot_phase ? ops->slot_phase(ctx, t->slot) : 0u;
        if (ph == 4u /* FX_PORT_WORKER_QUIESCED */) { if (hot_handle_quiesced(st, ops, ctx, t, now) != 0) return; continue; }
        if (ops->worker_shutdown) ops->worker_shutdown(ctx, t->slot);
        st->deadline_ms = now + FX_Z502_HOT_STOP_MS;
        atomic_store_explicit(&st->state, FX_Z502_HOT_STOPPING, memory_order_release);
        return;
    }
    hot_finish(st, ops, ctx, st->need_reboot ? FX_Z502_HOT_RES_NEED_REBOOT : FX_Z502_HOT_RES_NONE);
}

static uint32_t hot_scan_candidate(Z502HotReloadState *st, const Z502HotOps *ops, void *ctx,
                                   const char *name, uint64_t fsize, uint32_t *next_new_slot) {
    if (!hot_is_wlm(name) || !fsize || fsize > FX_NATIVE_MODULE_PACKAGE_LIMIT)
        return FX_Z502_HOT_RES_NONE;
    FxDiscoveredModule cand;
    memset(&cand, 0, sizeof(cand));
    FxResult vr = ops->inspect_wlm ? ops->inspect_wlm(ctx, name, (uint32_t)fsize, &cand) : FX_CAPABILITY;
    if (vr != FX_OK) {
        hot_bump_counter(&st->failed);
        return FX_Z502_HOT_RES_FAILED;
    }
    int slot = find_slot_by_file(ops, ctx, name);
    if (slot >= 0) {
        uint32_t us = (uint32_t)slot;
        uint32_t ph = ops->slot_phase ? ops->slot_phase(ctx, us) : 0u;
        if ((ops->slot_is_resident && ops->slot_is_resident(ctx, us)) || ph == 5u /* FAULT */) {
            hot_bump_counter(&st->failed);
            return FX_Z502_HOT_RES_NEED_REBOOT;
        }
        uint8_t cur_sha[32];
        if (ph == 2u /* ACTIVE */ && ops->slot_digest && ops->slot_digest(ctx, us, cur_sha) &&
            memcmp(cur_sha, cand.digest, 32u) == 0) {
            hot_bump_counter(&st->skipped);
            return FX_Z502_HOT_RES_NONE;
        }
        uint32_t cur_stack = ops->slot_native_stack ? ops->slot_native_stack(ctx, us) : 0u;
        uint32_t cur_caps = ops->slot_caps ? ops->slot_caps(ctx, us) : 0u;
        uint32_t new_caps = (cand.required | cand.optional) & FX_SDK_CAPS;
        if (cand.entry_abi != FX_MODULE_ENTRY_SERVICES ||
            (cur_stack && cand.stacks.native_bytes != cur_stack) ||
            new_caps != cur_caps ||
            !hot_enqueue(st, us, FX_Z502_HOT_ACT_RESTART, &cand)) {
            hot_bump_counter(&st->failed);
            return FX_Z502_HOT_RES_NEED_REBOOT;
        }
        return FX_Z502_HOT_RES_NONE;
    }
    uint32_t cap = ops->module_capacity ? ops->module_capacity(ctx) : 0u;
    if (*next_new_slot < cap && cand.entry_abi == FX_MODULE_ENTRY_SERVICES &&
        hot_enqueue(st, (*next_new_slot)++, FX_Z502_HOT_ACT_START_NEW, &cand)) {
        return FX_Z502_HOT_RES_NONE;
    }
    hot_bump_counter(&st->failed);
    return FX_Z502_HOT_RES_NEED_REBOOT;
}

static void hot_do_scan(Z502HotReloadState *st, const Z502HotOps *ops, void *ctx, uint64_t now) {
    if (!ops->env_ready || !ops->env_ready(ctx)) {
        hot_finish(st, ops, ctx, FX_Z502_HOT_RES_BUSY_STATE);
        return;
    }
    if (ops->menu_blocked && ops->menu_blocked(ctx)) {
        hot_finish(st, ops, ctx, FX_Z502_HOT_RES_BUSY_MENU);
        return;
    }
    st->q_head = 0u;
    st->q_count = 0u;
    st->need_reboot = 0u;
    uint32_t next_new_slot = ops->module_count ? ops->module_count(ctx) : 0u;

    if (st->active_mode == FX_Z502_HOT_MODE_UNLOAD) {
        int slot = find_slot_by_file(ops, ctx, st->active_target);
        if (slot < 0) {
            hot_finish(st, ops, ctx, FX_Z502_HOT_RES_NOT_FOUND);
            return;
        }
        uint32_t us = (uint32_t)slot;
        uint32_t ph = ops->slot_phase ? ops->slot_phase(ctx, us) : 0u;
        if ((ops->slot_is_resident && ops->slot_is_resident(ctx, us)) || ph == 5u /* FAULT */) {
            hot_finish(st, ops, ctx, FX_Z502_HOT_RES_NEED_REBOOT);
            return;
        }
        (void)hot_enqueue(st, us, FX_Z502_HOT_ACT_UNLOAD, 0);
        hot_begin_next(st, ops, ctx, now);
        return;
    }

    int32_t dfd = -1;
    if (!ops->dir_open || ops->dir_open(ctx, &dfd) != 0u || dfd < 0) {
        hot_finish(st, ops, ctx, FX_Z502_HOT_RES_FAILED);
        return;
    }
    uint32_t need_reboot = 0u;
    int target_seen = (st->active_target[0] == '\0');
    for (;;) {
        char name[FX_Z502_HOT_NAME_MAX];
        uint64_t fsize = 0u;
        memset(name, 0, sizeof(name));
        uint32_t nr = ops->dir_next(ctx, dfd, name, &fsize);
        if (nr == 1u) break;
        if (nr != 0u) {
            ops->dir_close(ctx, dfd);
            hot_finish(st, ops, ctx, FX_Z502_HOT_RES_FAILED);
            return;
        }
        if (st->active_target[0] && !hot_strieq(name, st->active_target))
            continue;
        target_seen = 1;
        uint32_t cr = hot_scan_candidate(st, ops, ctx, name, fsize, &next_new_slot);
        if (cr == FX_Z502_HOT_RES_NEED_REBOOT) { need_reboot = 1u; st->need_reboot = 1u; }
    }
    ops->dir_close(ctx, dfd);
    if (!target_seen) {
        hot_finish(st, ops, ctx, FX_Z502_HOT_RES_NOT_FOUND);
        return;
    }
    if (!st->q_count) {
        hot_finish(st, ops, ctx, need_reboot ? FX_Z502_HOT_RES_NEED_REBOOT : FX_Z502_HOT_RES_NONE);
        return;
    }
    hot_begin_next(st, ops, ctx, now);
}

void z502_hot_tick(Z502HotReloadState *st, const Z502HotOps *ops, void *ctx) {
    if (!st || !ops) return;
    uint32_t cur = atomic_load_explicit(&st->state, memory_order_acquire);
    if (atomic_exchange_explicit(&st->abort_req, 0u, memory_order_acq_rel) != 0u) {
        uint32_t zero = 0u, had_pending = 0u;
        if (atomic_compare_exchange_strong_explicit(&st->req_lock, &zero, 1u,
                memory_order_acquire, memory_order_relaxed)) {
            had_pending = atomic_exchange_explicit(&st->req_pending, 0u, memory_order_acq_rel);
            atomic_store_explicit(&st->req_lock, 0u, memory_order_release);
        } else {
            had_pending = atomic_exchange_explicit(&st->req_pending, 0u, memory_order_acq_rel);
        }
        if (cur != FX_Z502_HOT_IDLE || had_pending)
            hot_finish(st, ops, ctx, FX_Z502_HOT_RES_BUSY_STATE);
        return;
    }
    if (cur == FX_Z502_HOT_IDLE) {
        if (!atomic_load_explicit(&st->req_pending, memory_order_acquire))
            return;
        uint32_t zero = 0u;
        if (!atomic_compare_exchange_strong_explicit(&st->req_lock, &zero, 1u,
                memory_order_acquire, memory_order_relaxed))
            return;
        if (!atomic_load_explicit(&st->req_pending, memory_order_acquire)) {
            atomic_store_explicit(&st->req_lock, 0u, memory_order_release);
            return;
        }
        st->active_mode = st->req_mode;
        hot_copy_str(st->active_target, sizeof(st->active_target), st->req_target);
        atomic_store_explicit(&st->req_pending, 0u, memory_order_release);
        atomic_store_explicit(&st->updated, 0u, memory_order_release);
        atomic_store_explicit(&st->failed, 0u, memory_order_release);
        atomic_store_explicit(&st->skipped, 0u, memory_order_release);
        atomic_store_explicit(&st->state, FX_Z502_HOT_SCAN, memory_order_release);
        atomic_store_explicit(&st->req_lock, 0u, memory_order_release);
        cur = FX_Z502_HOT_SCAN;
    }
    uint64_t now = ops->now_ms ? ops->now_ms(ctx) : 0u;
    if (cur == FX_Z502_HOT_SCAN) {
        hot_do_scan(st, ops, ctx, now);
        return;
    }
    Z502HotTask *t = &st->queue[st->q_head];
    uint32_t ph = ops->slot_phase ? ops->slot_phase(ctx, t->slot) : 0u;
    if (cur == FX_Z502_HOT_STOPPING) {
        if (ph == 4u /* FX_PORT_WORKER_QUIESCED */) {
            if (hot_handle_quiesced(st, ops, ctx, t, now) == 0)
                hot_begin_next(st, ops, ctx, now);
            return;
        }
        if (ph == 5u /* FX_PORT_WORKER_FAULT */ || now >= st->deadline_ms) {
            hot_bump_counter(&st->failed);
            ++st->q_head;
            hot_begin_next(st, ops, ctx, now);
        }
        return;
    }
    if (cur == FX_Z502_HOT_WAIT_READY) {
        int resp = ops->slot_responded ? ops->slot_responded(ctx, t->slot) : 0;
        if ((ph == 2u /* ACTIVE */ && resp) || ph == 6u /* FINISHED */) {
            hot_bump_counter(&st->updated);
            ++st->q_head;
            hot_begin_next(st, ops, ctx, now);
            return;
        }
        if (ph == 5u /* FAULT */ || now >= st->deadline_ms) {
            hot_bump_counter(&st->failed);
            ++st->q_head;
            hot_begin_next(st, ops, ctx, now);
        }
    }
}

#ifndef FX_Z502_HOT_HOST_ONLY
#include "../common/port_state.h"
#include "../common/port_card_dma.h"
#include "fenestra_module.h"
#include "z502_fdbg.h"

extern Z502FdbgState *fx_z502_fdbg_state(FxPortState *s);
extern Z502HotReloadState *fx_z502_hot_state(FxPortState *s);
extern int fx_z502_master_on(FxPortState *s);
extern int fx_z502_submenu_active(FxPortState *s);
extern void fx_z502_menu_mark_dirty(FxPortState *s);
#ifdef FX_CARD_PORT_INPUTS
extern int fx_card_port_card_mounted(void);
#endif

static uint64_t cam_hot_now_ms(void *ctx) {
    (void)ctx; uint64_t n = 0u, hz = 0u;
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    __asm__ volatile("mrs %0,cntpct_el0; mrs %1,cntfrq_el0" : "=r"(n), "=r"(hz));
#endif
    return (hz && hz <= UINT32_MAX) ? (n / hz * 1000u + (n % hz) * 1000u / hz) : 0u;
}
static int cam_hot_env_ready(void *ctx) {
    FxPortState *s = (FxPortState *)ctx;
    Z502FdbgState *fdbg = fx_z502_fdbg_state(s);
    FxStartupService *st = fx_port_core_startup(s);
#ifdef FX_CARD_PORT_INPUTS
    if (!fx_card_port_card_mounted()) return 0;
#endif
    return st && !fx_startup_service_shutting_down(st) &&
           atomic_load_explicit(&s->phase, memory_order_acquire) == 2u &&
           fx_z502_master_on(s) && (!fdbg || (!fdbg->rd_active && !fdbg->wr_active));
}
static int cam_hot_menu_blocked(void *ctx) { return fx_z502_submenu_active((FxPortState *)ctx); }
static uint32_t cam_hot_count(void *ctx) { return atomic_load_explicit(&((FxPortState *)ctx)->modules, memory_order_acquire); }
static uint32_t cam_hot_cap(void *ctx) { return ((FxPortState *)ctx)->capacity; }
static FxPortModuleWorker *cam_worker(void *ctx, uint32_t slot) {
    FxPortState *s = (FxPortState *)ctx;
    return (s->workers && slot < s->capacity) ? s->workers[slot] : 0;
}
static const char *cam_slot_file(void *ctx, uint32_t slot) { FxPortModuleWorker *w = cam_worker(ctx, slot); return w ? fx_port_worker_file(w) : 0; }
static uint32_t cam_slot_phase(void *ctx, uint32_t slot) { return fx_port_worker_phase(cam_worker(ctx, slot)); }
static int cam_slot_responded(void *ctx, uint32_t slot) { return fx_port_worker_responded(cam_worker(ctx, slot)); }
static int cam_slot_digest(void *ctx, uint32_t slot, uint8_t out[32]) { return fx_port_worker_digest(cam_worker(ctx, slot), out); }
static uint32_t cam_slot_gen(void *ctx, uint32_t slot) { return fx_port_worker_generation(cam_worker(ctx, slot)); }
static uint32_t cam_slot_stack(void *ctx, uint32_t slot) { return fx_port_worker_native_stack_bytes(cam_worker(ctx, slot)); }
static uint32_t cam_slot_caps(void *ctx, uint32_t slot) { return fx_port_worker_capabilities(cam_worker(ctx, slot)); }
static int cam_slot_resident(void *ctx, uint32_t slot) {
    FxPortState *s = (FxPortState *)ctx;
    return (s->residents && slot < s->capacity && s->residents[slot] != 0) ? 1 : 0;
}
static uint32_t cam_hot_dir_open(void *ctx, int32_t *dfd) {
    (void)ctx; char dir[32]; fx_port_module_dir_path(dir, (uint32_t)sizeof(dir));
    return fx_port_card_dir_open(dir, dfd);
}
static uint32_t cam_hot_dir_next(void *ctx, int32_t dfd, char name_out[FX_Z502_HOT_NAME_MAX], uint64_t *size_out) {
    (void)ctx; uint8_t data[0x220] __attribute__((aligned(8))) = {0};
    uint32_t r = fx_port_card_dir_next(dfd, data);
    if (r == UINT32_C(0x80000030)) return 1u;
    if (r) return 2u;
    char tmp[FX_MODULE_FILE_BYTES] = {0};
    fx_port_decode_module_dirent_name(data, tmp, FX_MODULE_FILE_BYTES);
    hot_copy_str(name_out, FX_Z502_HOT_NAME_MAX, tmp);
    *size_out = (uint64_t)data[0x218] | ((uint64_t)data[0x219] << 8) | ((uint64_t)data[0x21a] << 16) |
                ((uint64_t)data[0x21b] << 24) | ((uint64_t)data[0x21c] << 32) | ((uint64_t)data[0x21d] << 40) |
                ((uint64_t)data[0x21e] << 48) | ((uint64_t)data[0x21f] << 56);
    return 0u;
}
static void cam_hot_dir_close(void *ctx, int32_t dfd) {
    (void)ctx; (void)FX_PORT_FN(FX_PORT_CARD_DIR_CLOSE, uint32_t (*)(int32_t))(dfd);
}
static FxResult cam_hot_inspect(void *ctx, const char *name, uint32_t size, FxDiscoveredModule *out) {
    (void)ctx;
    if (size < FX_MODULE_HEADER || size > FX_NATIVE_MODULE_PACKAGE_LIMIT) return FX_ARGUMENT;
    extern void module_memory_pool(uint32_t *free_bytes, uint32_t *largest);
    uint32_t left = 0u, largest = 0u;
    module_memory_pool(&left, &largest);
    if (left < (2u << 20) || left - (2u << 20) < size ||
        largest < (1u << 20) || largest - (1u << 20) < size) return FX_BUDGET;
    char path[96]; fx_port_module_file_path(path, (uint32_t)sizeof(path), name);
    int32_t fd = fx_port_card_open(path, 0u, 0u);
    if (fd < 0) return FX_IO;
    uint8_t *buf = FX_PORT_FN(FX_PORT_HEAP_ALLOCATE, void *(*)(uint32_t, uint32_t))(size, 1u);
    if (!buf) { (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd); return FX_BUDGET; }
    uint32_t total = 0u; FxResult r = FX_OK;
    while (total < size) {
        uint32_t got = 0u;
        uint32_t rc = fx_port_card_read_bounced(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn), fd, buf + total, size - total, &got);
        if (rc || !got || got > size - total) { r = FX_IO; break; }
        total += got;
    }
    (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
    if (r == FX_OK) {
        const uint8_t *id = fx_port_platform()->module_identity; FxModule meta, insp;
        r = fx_module_preflight_metadata(buf, total < FX_MODULE_HEADER_MAX ? total : FX_MODULE_HEADER_MAX, total, id, FX_SDK_CAPS, &meta, 0);
        if (r == FX_OK && meta.entry_abi != FX_MODULE_ENTRY_SERVICES) r = FX_CAPABILITY;
        if (r == FX_OK) r = fx_module_inspect_digest(buf, total, id, FX_SDK_CAPS, meta.bytes, &insp, out->digest);
        if (r == FX_OK) {
            uint32_t nl = hot_strlen(name);
            uint32_t idl = (nl > 4u) ? (nl - 4u) : nl;
            if (idl >= sizeof(out->id)) idl = (uint32_t)sizeof(out->id) - 1u;
            for (uint32_t k = 0u; k < idl; ++k) out->id[k] = name[k];
            out->id[idl] = '\0';
            hot_copy_str(out->file, sizeof(out->file), name);
            out->optional = insp.optional_capabilities; out->bytes = total; out->required = (uint32_t)insp.required_capabilities;
            out->enabled = 1u; out->period_ms = insp.period_ms ? insp.period_ms : FX_MODULE_PERIOD_DEFAULT;
            out->budget_ms = insp.budget_ms ? insp.budget_ms : FX_MODULE_BUDGET_DEFAULT;
            out->image_bytes = insp.bytes; out->stacks = insp.stacks; out->entry_abi = insp.entry_abi; out->preflight_only = 1u;
        }
    }
    FX_PORT_FN(FX_PORT_HEAP_RELEASE, void (*)(void *))(buf);
    return r;
}
static void cam_hot_shutdown(void *ctx, uint32_t slot) { fx_port_worker_shutdown(cam_worker(ctx, slot)); }
static FxResult cam_hot_reclaim(void *ctx, uint32_t slot) { uint32_t rel = 0u; return fx_port_worker_reclaim(cam_worker(ctx, slot), &rel); }
static FxResult cam_hot_restart(void *ctx, uint32_t slot, const FxDiscoveredModule *e, uint32_t g) { return fx_port_worker_restart(cam_worker(ctx, slot), e, g); }
static int cam_hot_start_new(void *ctx, uint32_t slot, FxDiscoveredModule *e) { return fx_port_loader_start_hot_worker((FxPortState *)ctx, slot, e); }
static void cam_hot_changed(void *ctx) { fx_z502_menu_mark_dirty((FxPortState *)ctx); }

static const Z502HotOps k_cam_hot_ops = {
    cam_hot_now_ms, cam_hot_env_ready, cam_hot_menu_blocked, cam_hot_count, cam_hot_cap,
    cam_slot_file, cam_slot_phase, cam_slot_responded, cam_slot_digest, cam_slot_gen,
    cam_slot_stack, cam_slot_caps, cam_slot_resident, cam_hot_dir_open, cam_hot_dir_next,
    cam_hot_dir_close, cam_hot_inspect, cam_hot_shutdown, cam_hot_reclaim, cam_hot_restart,
    cam_hot_start_new, cam_hot_changed,
};

void fx_z502_hot_init(FxPortState *s) { Z502HotReloadState *st = fx_z502_hot_state(s); if (st) z502_hot_init(st); }
void fx_z502_hot_abort(FxPortState *s) {
    Z502HotReloadState *st = fx_z502_hot_state(s);
    if (st) z502_hot_abort(st);
}
int fx_z502_hot_quiesced(FxPortState *s) {
    Z502HotReloadState *st = fx_z502_hot_state(s);
    if (!st) return 1;
    return atomic_load_explicit(&st->state, memory_order_acquire) == FX_Z502_HOT_IDLE &&
           !atomic_load_explicit(&st->req_pending, memory_order_acquire);
}
FxResult fx_z502_hot_request(FxPortState *s, uint32_t mode, const char *target_name) {
    Z502HotReloadState *st = fx_z502_hot_state(s);
    return st ? z502_hot_request(st, mode, target_name) : FX_STATE;
}
void fx_z502_hot_tick(FxPortState *s) {
    Z502HotReloadState *st = fx_z502_hot_state(s);
    if (st) z502_hot_tick(st, &k_cam_hot_ops, s);
}
void fx_z502_hot_status(FxPortState *s, uint32_t *state, uint32_t *result,
                        uint32_t *updated, uint32_t *failed, uint32_t *skipped) {
    Z502HotReloadState *st = fx_z502_hot_state(s);
    if (st) z502_hot_status(st, state, result, updated, failed, skipped);
}
uint32_t fx_z502_hot_list(FxPortState *s, uint32_t offset, uint8_t *out, uint32_t out_cap,
                          uint32_t *out_count, uint32_t *has_more) {
    return z502_hot_list(&k_cam_hot_ops, s, offset, out, out_cap, out_count, has_more);
}
#endif
