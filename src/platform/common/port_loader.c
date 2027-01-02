#include "port_state.h"
#include "port_card_dma.h"
#include "port_bootpkg.h"
#include "fenestra_memory.h"
#include "fenestra_nvm_guard.h"
#include "fenestra_platform_native.h"
#include "fenestra_native_scene.h"
#include "fenestra_resources.h"
#include "port_loader_single_open.h"

#ifdef FX_CARD_PORT_INPUTS
extern int fx_card_port_nvm_poll(uint64_t now_ms, int force_all);
#endif

typedef struct {
    FxPortState *state;
    FxPortModuleWorker *worker;
    FxPlatformOwner *owner;
    uint64_t ticket;
} LoadWait;

static int load_cancelled(void *context) {
    LoadWait *wait = context;
    return fx_startup_service_shutting_down(fx_port_core_startup(wait->state));
}

static FxResult load_yield(void *context) {
    LoadWait *wait = context;
    FxWorkerWait *lw = fx_port_core_loader_wait(wait->state);
    if (lw->initialized) {
        uint32_t expired = 0u;
        if (fx_worker_wait_step(lw, wait->ticket, 10u, &expired) == FX_OK) return FX_OK;
    }
    return fx_port_task_delay_ticks(1u);
}

static FxResult load_poll(void *context) {
    LoadWait *wait = context;
    FxWorkerWait *lw = fx_port_core_loader_wait(wait->state);
    if (lw->initialized) wait->ticket = fx_worker_wait_ticket(lw);
    uint32_t phase = fx_port_worker_phase(wait->worker);
    if (phase == FX_PORT_WORKER_LOADING) return FX_BUSY;
    if (phase == FX_PORT_WORKER_FAULT) {
        FxResult error = (FxResult)fx_port_worker_error(wait->worker);
        if (error == FX_OK) error = FX_INTEGRITY;
        fx_native_module_fault(wait->owner, error);
        return error;
    }
    return phase == FX_PORT_WORKER_ACTIVE || phase == FX_PORT_WORKER_FINISHED ? FX_OK : FX_STATE;
}

static void resident_wake(void *context) { fx_worker_wait_signal(context); }

static FxResult resident_owner_ready(void *context, FxPlatformOwner *owner) {
    FxPortState *s = context;
    FxWorkerWait *lw = fx_port_core_loader_wait(s);
    owner->capacity = fx_port_core_capacity(s);
    if (lw->initialized) {
        owner->wake_context = lw;
        atomic_store_explicit(&owner->wake_callback, (uintptr_t)resident_wake, memory_order_release);
    }
    return fx_ui_dispatch_register(fx_port_core_ui_dispatch(s), owner);
}

static void seed_accounting(FxPortState *s) {
    FxSharedAccounts *acc = fx_port_core_accounts(s);
    if (atomic_load_explicit(&acc->ready, memory_order_acquire)) return;
    FxIndexMemory mem = {0, fx_port_map_allocate, fx_port_map_release};
    FxNativeUiDispatch *uid = fx_port_core_ui_dispatch(s);
    FxCapacityRegistry *cap = fx_port_core_capacity(s);
    FxWorkerWait *lw = fx_port_core_loader_wait(s);
    (void)fx_shared_accounts_init(acc, mem, (uint32_t)sizeof(*s), (uint32_t)sizeof(uid->tasks));
    fx_linux_account(fx_port_core_linux(s), fx_account_observer(fx_shared_account_row(&acc->state, "debug.linux")));
    fx_linux_account_packets(fx_port_core_linux(s), mem,
        fx_account_observer(fx_shared_account_row(&acc->state, "debug.linux.packets")),
        fx_account_observer(fx_shared_account_row(&acc->state, "debug.linux.metadata")));
    if (fx_port_ui_space_ready(s) == FX_OK)
        (void)fx_platform_capacity_init(cap, fx_port_core_capacity_domains(s), mem,
            fx_account_observer(fx_shared_account_row(&acc->state, "capacity.metadata")),
            fx_port_core_ui_space(s));
    if (!lw->initialized) {
        (void)fx_worker_wait_init(lw, fx_port_platform(), 10u);
        lw->event_capacity = fx_capacity_find(cap, "rtos.events");
    }
    fx_port_core_hooks(s)->page_observer = fx_account_observer(&acc->pages);
    fx_port_core_hooks(s)->owner_account = fx_account_hook_storage;
    uid->tasks.owner_account = fx_account_task_storage;
    for (const FxNativeTextBank *b = atomic_load_explicit(&s->text_bank, memory_order_seq_cst); b; b = b->previous)
        fx_retained_account(fx_shared_text_account(acc), (_Atomic uint32_t *)&b->accounted, b->bytes);
    fx_native_apps_account_retained(atomic_load_explicit(&s->apps, memory_order_seq_cst));
    FxNativeModules *m = atomic_load_explicit(&s->management, memory_order_seq_cst);
    if (m) {
        fx_retained_account(fx_shared_ui_account(acc), &s->management_accounted, (uint32_t)sizeof(*m));
        fx_native_ui_account_retained(&m->ui);
        (void)fx_module_manager_account(&m->manager, fx_account_observer(&acc->indexes),
                                        fx_account_observer(&acc->inspect));
    }
    if (atomic_load_explicit(&s->task_stack, memory_order_seq_cst))
        fx_retained_account(fx_shared_loader_account(acc), &s->stack_accounted, 65536u + 16u);
    atomic_fetch_or(&acc->state.flags, FX_ACCOUNT_SEEDED);
}

static void publish_module_slot(FxPortState *s, uint32_t i) {
    if (i >= atomic_load_explicit(&s->modules, memory_order_acquire))
        atomic_store_explicit(&s->modules, i + 1u, memory_order_release);
}
static int start_worker_module(FxPortState *s, uint32_t i, FxDiscoveredModule *entry, int hot) {
    FxExecLayout layout;
    FxResult mod_r = fx_port_split_layout(entry->bytes, entry->image_bytes, entry->stacks, &layout);
    if (mod_r != FX_OK) { if (!hot) publish_module_slot(s, i); return 0; }
    uint32_t bytes = fx_port_worker_bytes(), session_bytes = layout.bytes + 4096u, stack_bytes = entry->stacks.native_bytes + 8192u;
    void *w = fx_port_alloc_ext(bytes), *session = fx_port_allocate_session(s, session_bytes), *stack = fx_port_allocate(stack_bytes);
    FxPortServices *services = fx_port_alloc_ext((uint32_t)sizeof(*services));
    if (!w || !session || !stack || !services) {
        if (w) fx_port_release(w); if (session) fx_port_release_session(s, session, session_bytes);
        if (stack) fx_port_release(stack); if (services) fx_port_release(services);
        if (!hot) publish_module_slot(s, i);
        return 0;
    }
    memset(w, 0, bytes); memset(session, 0, session_bytes); memset(stack, 0, stack_bytes); memset(services, 0, sizeof(*services));
    uint32_t caps = (entry->required | entry->optional) & FX_SDK_CAPS;
    FxIndexMemory mem = {0, fx_port_map_allocate, fx_port_map_release};
    mod_r = fx_runtime_accounts_init(&services->accounting, i + 1u, 1u, mem);
    if (mod_r == FX_OK) services->accounting.state.shared = &fx_port_core_accounts(s)->state;
    if (mod_r == FX_OK) mod_r = fx_port_services_init(services, i + 1u, 1u, caps);
    if (mod_r != FX_OK) {
        fx_port_release(services); fx_port_release(stack); fx_port_release_session(s, session, session_bytes); fx_port_release(w);
        if (!hot) publish_module_slot(s, i);
        return 0;
    }
    services->platform.accounting = &services->accounting.state;
    services->platform.capacity = fx_port_core_capacity(s);
    fx_account_owner_bind(&services->platform);
    mod_r = fx_ui_dispatch_register(fx_port_core_ui_dispatch(s), &services->platform);
    if (mod_r != FX_OK && hot) {
        fx_port_release(services); fx_port_release(stack); fx_port_release_session(s, session, session_bytes); fx_port_release(w);
        return 0;
    }
    s->owners[i] = &services->platform; s->services[i] = services;
    (void)fx_account_acquire(&services->accounting.allocation, (uint64_t)bytes + session_bytes + stack_bytes + sizeof(*services), 4u, 1u);
    if (mod_r != FX_OK) { publish_module_slot(s, i); fx_native_module_fault(&services->platform, mod_r); return 0; }
    FxLoadTiming *lt = fx_port_core_load_timing(s);
    uint64_t t_st = fx_load_ticks_now();
    mod_r = fx_port_worker_start_split(w, bytes, stack, stack_bytes, session, session_bytes, entry, i + 1u, 1u, caps,
        (FxServiceBackend){services, fx_port_service_call, fx_port_service_stop}, fx_port_core_loader_wait(s), &s->workers[i]);
    lt->start_ticks += fx_load_ticks_now() - t_st;
    if (hot && mod_r != FX_OK && !s->workers[i]) {
        s->owners[i] = 0; s->services[i] = 0;
        fx_port_release(w); fx_port_release(stack); fx_port_release_session(s, session, session_bytes);
        fx_native_module_fault(&services->platform, mod_r);
        return 0;
    }
    if (!hot || s->workers[i]) publish_module_slot(s, i);
    if (mod_r != FX_OK) fx_native_module_fault(&services->platform, mod_r);
    return mod_r == FX_OK;
}

int fx_port_loader_start_hot_worker(FxPortState *s, uint32_t slot, FxDiscoveredModule *entry) {
    if (!s || !entry || !s->workers || slot >= s->capacity || s->workers[slot] || s->residents[slot])
        return 0;
    entry->preflight_only = 1u;
    return start_worker_module(s, slot, entry, 1);
}

static void wait_workers_ready(FxPortState *s, uint32_t count) {
    FxLoadTiming *lt = fx_port_core_load_timing(s);
    uint64_t t_wt = fx_load_ticks_now();
    for (uint32_t i = 0u; i < count; ++i) {
        if (!s->workers[i] || !s->owners[i]) continue;
        LoadWait wait = {s, s->workers[i], s->owners[i], 0u};
        if (fx_load_sequence_wait((FxLoadSequence){&wait, load_poll, load_yield, load_cancelled}) == FX_INTERRUPTED &&
            fx_startup_service_shutting_down(fx_port_core_startup(s))) break;
    }
    lt->wait_ticks += fx_load_ticks_now() - t_wt;
}

static int load_one_entry(FxPortState *s, Directory *dir, FxBootPkg *pkg,
                          const FxPlatform *platform, uint32_t i, FxDiscoveredModule *entry) {
    FxLoadTiming *lt = fx_port_core_load_timing(s);
    if (!entry->enabled) {
        atomic_store_explicit(&s->modules, i + 1u, memory_order_release);
        return 0;
    }
    SingleOpenCtx sc = {.fd = -1};
    uint64_t t_pre = fx_load_ticks_now();
    FxResult pre_r = pkg
        ? fx_port_bootpkg_preflight(pkg, entry, platform->module_identity, FX_SDK_CAPS)
        : single_open_preflight(&sc, dir, entry, platform->module_identity, FX_SDK_CAPS);
    lt->preflight_ticks += fx_load_ticks_now() - t_pre;
    if (pre_r == FX_CLOSE) { atomic_store(&s->error, (uint32_t)FX_CLOSE); atomic_store(&s->phase, 3u); return 1; }
    if (pre_r != FX_OK) { atomic_store_explicit(&s->modules, i + 1u, memory_order_release); return 0; }
    int nvm_rc = fx_port_nvm_guard_latch();
    if (nvm_rc != FX_OK) {
        FxResult cr = pkg ? FX_OK : single_open_close(&sc);
        atomic_store(&s->error, (uint32_t)(cr != FX_OK ? cr : (FxResult)nvm_rc));
        atomic_store(&s->phase, 3u);
        return 1;
    }
    ++lt->modules_accepted;
    if (entry->entry_abi == FX_MODULE_ENTRY_NATIVE) {
        FxResidentHost host = fx_native_resident_host(platform);
        host.context = s;
        host.prepare_owner = resident_owner_ready;
        FxModuleDirectory single_io;
        if (pkg) fx_port_bootpkg_dir_io(pkg, &single_io);
        else single_io = (FxModuleDirectory){&sc, dir_open, dir_next, dir_close, single_open_read};
        uint64_t t_res = fx_load_ticks_now();
        FxResult mod_r = fx_resident_start(&s->residents[i], platform, entry, i + 1u, 1u, &single_io, host);
        lt->start_ticks += fx_load_ticks_now() - t_res;
        FxResult cr = pkg ? FX_OK : single_open_close(&sc);
        if (mod_r == FX_OK && cr == FX_OK) ++lt->single_open_hits;
        if (s->residents[i]) s->owners[i] = fx_resident_owner(s->residents[i]);
        atomic_store_explicit(&s->modules, i + 1u, memory_order_release);
        if (s->residents[i] && (mod_r != FX_OK || cr != FX_OK ||
            atomic_load_explicit(&s->owners[i]->phase, memory_order_acquire) == FX_OWNER_FAULT)) {
            fx_resident_request_stop(s->residents[i], 1u);
            FxWorkerWait *lw = fx_port_core_loader_wait(s);
            if (lw->initialized) fx_worker_wait_signal(lw);
        }
        if (cr == FX_CLOSE || mod_r == FX_CLOSE) { atomic_store(&s->error, (uint32_t)FX_CLOSE); atomic_store(&s->phase, 3u); return 1; }
        return 0;
    }
    FxResult cr = pkg ? FX_OK : single_open_close(&sc);
    if (cr != FX_OK) { atomic_store(&s->error, (uint32_t)cr); atomic_store(&s->phase, 3u); return 1; }
    (void)start_worker_module(s, i, entry, 0); return 0;
}

static FxResult alloc_module_tables(FxPortState *s, FxSharedAccounts *acc, uint32_t count) {
    if (count > FX_MODULE_OWNER_LIMIT) return FX_BUDGET;
    uint32_t cap = count + 8u;
    if (cap > FX_MODULE_OWNER_LIMIT) cap = FX_MODULE_OWNER_LIMIT;
    uint32_t bytes = cap * 4u * (uint32_t)sizeof(uintptr_t);
    s->workers = fx_port_alloc_ext(bytes);
    if (!s->workers) return FX_BUDGET;
    FxAllocationObserver observer = fx_account_observer(&acc->loader);
    fx_allocation_observe(observer, bytes, FX_ALLOC_REQUESTED);
    memset(s->workers, 0, bytes);
    s->services = (FxPortServices **)(s->workers + cap);
    s->residents = (FxResident **)(s->services + cap);
    s->owners = (FxPlatformOwner **)(s->residents + cap);
    s->capacity = cap;
    fx_allocation_observe(observer, bytes, FX_ALLOC_PUBLISHED);
    return FX_OK;
}

static FxResult wait_one_worker(FxPortState *s, uint32_t slot) {
    if (!s->workers || !s->workers[slot] || !s->owners[slot]) return FX_STATE;
    LoadWait wait = {s, s->workers[slot], s->owners[slot], 0u};
    return fx_load_sequence_wait((FxLoadSequence){&wait, load_poll, load_yield, load_cancelled});
}

static void drain_loading(FxPortState *s, uint32_t from, uint32_t end) {
    for (uint32_t i = from; s->workers && i < end && i < s->capacity; ++i)
        for (uint32_t w = 0u; w < 500u && s->workers[i] && fx_port_worker_phase(s->workers[i]) == FX_PORT_WORKER_LOADING; ++w) (void)fx_port_task_delay_ticks(1u);
}

static void load_from_static_bootpkg(FxPortState *s, const FxPlatform *platform, FxBootPkg *pkg) {
    FxLoadTiming *lt = fx_port_core_load_timing(s);
    FxStartupService *startup = fx_port_core_startup(s);
    const FxPortFeatureHooks *hooks = fx_port_hal()->features;
    lt->modules_enumerated = pkg->count;
    memcpy(s->bootpkg_header, pkg->header, sizeof(s->bootpkg_header));
    s->static_gates = 1u;
    FxResult r = alloc_module_tables(s, fx_port_core_accounts(s), pkg->count);
    uint64_t launch = 0u;
    if (r == FX_OK)
        r = (hooks && hooks->install_switches && pkg->count <= 64u)
            ? hooks->install_switches(s, pkg->menu_rows, pkg->count, &launch) : FX_CAPABILITY;
    if (r == FX_OK) r = (FxResult)fx_port_nvm_guard_latch();
    if (r != FX_OK) {
        atomic_store(&s->error, (uint32_t)r);
        atomic_store(&s->phase, 3u);
        return;
    }
    atomic_store_explicit(&s->modules, pkg->count, memory_order_release);
    pkg->launch = launch;
    uint32_t started = 0u;
    for (uint32_t i = 0u; i < pkg->count && !fx_startup_service_shutting_down(startup); ++i) {
        if (!(launch & (UINT64_C(1) << i))) continue;
        if (!fx_port_bootpkg_entry_data(pkg, i, 0)) {
            if (started) { wait_workers_ready(s, started); drain_loading(s, 0u, started); }
            if (fx_startup_service_shutting_down(startup)) break;
            uint64_t t_adv = fx_load_ticks_now();
            r = fx_port_bootpkg_advance(pkg, i);
            lt->io_ticks += fx_load_ticks_now() - t_adv;
            if (r != FX_OK) {
                atomic_store(&s->error, (uint32_t)r);
                atomic_store(&s->phase, 3u);
                break;
            }
        }
        fx_port_bootpkg_activate(pkg);
        FxDiscoveredModule entry;
        uint64_t t_pre = fx_load_ticks_now();
        FxResult pre_r = fx_port_bootpkg_preflight_index(pkg, i, platform->module_identity, FX_SDK_CAPS, &entry);
        lt->preflight_ticks += fx_load_ticks_now() - t_pre;
        started = i + 1u;
        if (pre_r != FX_OK || entry.entry_abi != FX_MODULE_ENTRY_SERVICES) continue;
        ++lt->modules_accepted;
        (void)start_worker_module(s, i, &entry, 0);
    }
    if (fx_port_bootpkg_finish(pkg) != FX_OK) {
        atomic_store(&s->error, (uint32_t)FX_CLOSE);
        atomic_store(&s->phase, 3u);
    }
    if (started) { wait_workers_ready(s, started); drain_loading(s, 0u, started); }
    uint32_t loading = 1u;
    (void)atomic_compare_exchange_strong(&s->phase, &loading, 2u);
}

FxResult fx_port_loader_demand_load(FxPortState *s, uint32_t slot) {
    if (!s || !s->static_gates || !s->workers || slot >= s->capacity || slot >= 64u) return FX_STATE;
    if (atomic_load_explicit(&s->phase, memory_order_acquire) != 2u ||
        fx_startup_service_shutting_down(fx_port_core_startup(s)))
        return FX_INTERRUPTED;
    if (s->residents && s->residents[slot]) return FX_STATE;
    if (s->workers[slot]) {
        uint32_t ph = fx_port_worker_phase(s->workers[slot]);
        if (ph == FX_PORT_WORKER_ACTIVE || ph == FX_PORT_WORKER_FINISHED) return FX_OK;
        if (ph != FX_PORT_WORKER_QUIESCED) return FX_BUSY;
    }
    const FxPlatform *platform = fx_port_platform();
    FxBootPkg pkg;
    FxFileObserver obs = fx_capacity_file_observer(fx_port_core_capacity(s));
    FxResult r = fx_port_bootpkg_reopen(&pkg, platform->module_identity, obs, s->bootpkg_header);
    if (r == FX_OK && slot >= pkg.count) r = FX_BOUNDS;
    if (r == FX_OK) r = fx_port_bootpkg_advance(&pkg, slot);
    FxResult fr = fx_port_bootpkg_finish(&pkg);
    if (r == FX_OK && fr != FX_OK) r = fr;
    FxDiscoveredModule entry;
    if (r == FX_OK)
        r = fx_port_bootpkg_preflight_index(&pkg, slot, platform->module_identity, FX_SDK_CAPS, &entry);
    if (r == FX_OK && entry.entry_abi != FX_MODULE_ENTRY_SERVICES) r = FX_CAPABILITY;
    if (r == FX_OK) {
        fx_port_bootpkg_activate(&pkg);
        if (s->workers[slot]) {
            uint32_t gen = fx_port_worker_generation(s->workers[slot]) + 1u;
            r = fx_port_worker_restart(s->workers[slot], &entry, gen);
        } else {
            r = start_worker_module(s, slot, &entry, 1) ? FX_OK : FX_BUDGET;
        }
        if (r == FX_OK) r = wait_one_worker(s, slot);
        drain_loading(s, slot, slot + 1u);
    }
    fx_port_bootpkg_release(&pkg);
    return r;
}

FxResult fx_port_loader_demand_unload(FxPortState *s, uint32_t slot) {
    if (!s || !s->workers || slot >= s->capacity) return FX_STATE;
    FxPortModuleWorker *w = s->workers[slot];
    if (!w) return FX_OK;
    uint32_t ph = fx_port_worker_phase(w);
    if (ph == FX_PORT_WORKER_FAULT) return FX_OK;
    if (ph != FX_PORT_WORKER_QUIESCED) {
        fx_port_worker_shutdown(w);
        return FX_BUSY;
    }
    uint32_t released = 0u;
    FxResult r = fx_port_worker_reclaim(w, &released);
    return (r == FX_STATE) ? FX_OK : r;
}

void fx_port_load_once(FxPortState *s) {
    seed_accounting(s);
    FxSharedAccounts *acc = fx_port_core_accounts(s);
    FxLoadTiming *lt = fx_port_core_load_timing(s);
    const FxPortHal *hal = fx_port_hal();
    if (hal->features && hal->features->on_loader_ready)
        hal->features->on_loader_ready(s);
    FxModuleInventory inventory = {0};
    Directory directory = {.fd = -1, .observer = fx_capacity_file_observer(fx_port_core_capacity(s))};
    FxModuleDirectory io = {&directory, dir_open, dir_next, dir_close, module_read};
    const FxPlatform *platform = fx_port_platform();
    *lt = (FxLoadTiming){.cntfrq_hz = fx_load_frq_hz()};
    s->static_gates = 0u;
    FxBootPkg pkg = {0};
    FxBootPkg *active_pkg = 0;
    uint64_t t_io = fx_load_ticks_now();
    FxResult bp_r = fx_port_bootpkg_load(&pkg, platform->module_identity, directory.observer);
    lt->io_ticks = fx_load_ticks_now() - t_io;
    if (bp_r == FX_OK && pkg.static_gates) {
        lt->reserved = 2u;
        load_from_static_bootpkg(s, platform, &pkg);
        fx_port_bootpkg_release(&pkg);
        goto done_load;
    }
    if (pkg.static_gates) {
        fx_port_bootpkg_release(&pkg);
        atomic_store(&s->error, (uint32_t)(bp_r != FX_OK ? bp_r : FX_INTEGRITY));
        atomic_store(&s->phase, 3u);
        goto done_load;
    }
    if (bp_r == FX_OK) {
        lt->reserved = 1u;
        active_pkg = &pkg;
        fx_port_bootpkg_activate(&pkg);
        fx_port_bootpkg_dir_io(&pkg, &io);
    }
    uint64_t t_disc = fx_load_ticks_now();
    FxIndexMemory mem = {0, fx_port_map_allocate, fx_port_map_release};
    FxResult r = fx_modules_discover_accounted_ex(&io, platform->module_identity, FX_SDK_CAPS,
        s->scratch, sizeof(s->scratch), &inventory, mem,
        fx_account_observer(&acc->indexes), fx_account_observer(&acc->inspect), FX_DISCOVER_ENUMERATE_ONLY);
    lt->discover_ticks = fx_load_ticks_now() - t_disc;
    lt->modules_enumerated = inventory.count;
    if (r == FX_OK) r = alloc_module_tables(s, acc, inventory.count);
    if (r != FX_OK && r != FX_EMPTY) {
        atomic_store(&s->error, (uint32_t)r);
        atomic_store(&s->phase, 3u);
    } else {
        FxStartupService *startup = fx_port_core_startup(s);
        for (uint32_t i = 0u; i < inventory.count && !fx_startup_service_shutting_down(startup); ++i)
            if (load_one_entry(s, &directory, active_pkg, platform, i, &inventory.entries[i])) break;
        if (s->workers && inventory.count) { wait_workers_ready(s, inventory.count); drain_loading(s, 0u, inventory.count); }
        uint32_t loading = 1u;
        (void)atomic_compare_exchange_strong(&s->phase, &loading, 2u);
    }
    if (active_pkg) fx_port_bootpkg_release(&pkg);
    fx_modules_destroy(&inventory);
done_load:
    if (hal->features && hal->features->on_modules_started)
        hal->features->on_modules_started(s);
    if (!(hal->features && hal->features->override_core_menu) &&
        !fx_startup_service_shutting_down(fx_port_core_startup(s)))
        fx_port_refresh_core(s);
}

FxResult fx_port_start_modules(void *context) {
    FxPortState *s = context;
    if (fx_startup_service_shutting_down(fx_port_core_startup(s))) return FX_STATE;
    FxNativeModules *m = atomic_load_explicit(&s->management, memory_order_acquire);
    if (m) {
        FxResult r = fx_module_manager_freeze(&m->manager);
        if (r != FX_OK) return r;
    }
    uint32_t zero = 0u;
    if (!atomic_compare_exchange_strong(&s->activation, &zero, 1u)) return FX_STATE;
    atomic_store(&s->phase, 1u);
    fx_port_load_once(s);
    return atomic_load(&s->phase) == 2u ? FX_OK : FX_IO;
}

FxResult fx_port_startup_health(void *context) {
    FxPortState *s = context;
    uint32_t mphase = atomic_load_explicit(&s->phase, memory_order_acquire);
    if (mphase < 2u) return FX_BUSY;
    if (mphase > 2u) {
        uint32_t err = atomic_load_explicit(&s->error, memory_order_acquire);
        return err ? (FxResult)err : FX_IO;
    }
    int pending = 0;
    for (uint32_t i = 0u; i < atomic_load(&s->modules); ++i) {
        if (s->residents[i]) {
            if (fx_resident_phase(s->residents[i]) == FX_RESIDENT_LOADING) pending = 1;
            continue;
        }
        if (s->workers[i] && fx_port_worker_phase(s->workers[i]) == FX_PORT_WORKER_LOADING)
            pending = 1;
    }
    return pending ? FX_BUSY : FX_OK;
}

FxResult fx_port_startup_stop(void *context, uint32_t ep) {
    FxPortState *s = context;
    FxStartupService *startup = fx_port_core_startup(s);
    if (!fx_sd_same_active(&startup->shutdown_epoch, ep)) return FX_BUSY;
    FxNativeModules *m = atomic_load_explicit(&s->management, memory_order_acquire);
    if (m) fx_module_manager_shutdown(&m->manager);
    fx_ptp_enable(fx_port_core_ptp(s), 0);
    FxObservation *obs = fx_port_menu_observation(0);
    if (obs) fx_observation_cancel(obs, FX_OBS_LOCAL_REVOKE);
    const FxPortHal *hal = fx_port_hal();
    if (hal->features && hal->features->on_shutdown_stop)
        hal->features->on_shutdown_stop(s);
    fx_linux_revoke();
    int extra_busy = (hal->features && hal->features->extra_quiesced)
        ? !hal->features->extra_quiesced(s) : 0;
    int pending = !fx_rtos_quiesced() || !fx_linux_quiesced() ||
                  (obs && !fx_observation_quiesced(obs)) || extra_busy;
    for (uint32_t i = 0u; i < atomic_load(&s->modules); ++i) {
        if (s->residents[i]) {
            FxResident *res = s->residents[i];
            fx_resident_request_stop(res, 0u);
            FxResult pr = fx_resident_poll(res);
            FxPlatformOwner *ro = fx_resident_owner(res);
            fx_native_scene_poll(ro);
            uint32_t rph = fx_resident_phase(res);
            if (pr == FX_BUSY || fx_native_scene_needs_poll(ro) ||
                (rph != FX_RESIDENT_STOPPED && rph != FX_RESIDENT_FAULT))
                pending = 1;
            continue;
        }
        if (!s->workers[i]) continue;
        fx_port_worker_shutdown(s->workers[i]);
        if (s->services && s->services[i] && fx_native_scene_needs_poll(&s->services[i]->platform))
            pending = 1;
        if (!fx_port_worker_quiesced(s->workers[i])) pending = 1;
    }
    if (pending) return FX_BUSY;
#ifdef FX_CARD_PORT_INPUTS
    if (atomic_load_explicit(&s->nvm_guard_latched, memory_order_acquire) == 1u) {
        if (!fx_sd_cleanup_open(&startup->shutdown_epoch, ep)) return FX_TIMEOUT;
        int nvm_rc = FX_BUSY;
        for (uint32_t i = 0u; i < 250u && fx_sd_cleanup_open(&startup->shutdown_epoch, ep); ++i) {
            nvm_rc = fx_card_port_nvm_poll(0u, 1);
            if (nvm_rc != FX_BUSY) break;
            (void)fx_port_task_delay_ticks(2u);
        }
        if (nvm_rc == FX_BUSY) return FX_TIMEOUT;
        if (nvm_rc != FX_OK) return (FxResult)nvm_rc;
    }
#endif
    return FX_OK;
}

uint64_t fx_port_startup_token(void *context) {
    (void)context;
    uint64_t counter;
    __asm__ volatile("mrs %0,cntpct_el0" : "=r"(counter));
    return counter;
}
