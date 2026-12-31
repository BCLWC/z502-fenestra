/* Host lifecycle test for Scheme A reversible standby on Z50II C 1.03.
 * Links the real src/platform/common/port_lifecycle.c with FX_Z502_REVERSIBLE_STANDBY=1. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "port_state.h"

static FxPortState g_state;
static FxStartupService g_startup;
static FxWorkerWait g_lw;
static FxPtp g_ptp;
static FxSharedAccounts g_acc;

static int g_suspend_calls, g_resume_calls, g_stop_calls;
static int g_notify_shutdown_calls, g_cancel_shutdown_calls;
static int g_quiesce_calls, g_uninstall_calls, g_nvm_flush_calls, g_nvm_busy_left;
static int g_wait_signal_calls, g_install_menu_calls, g_sys_orig_calls;
static int g_delay_calls, g_boot_aborted;

static void mock_suspend(FxPortState *s) { (void)s; ++g_suspend_calls; }
static void mock_resume(FxPortState *s) { (void)s; ++g_resume_calls; }
static void mock_shutdown_stop(FxPortState *s) { (void)s; ++g_stop_calls; }
static uint64_t mock_sys_orig(void *m, uint32_t sync) { (void)m; (void)sync; ++g_sys_orig_calls; return 0x42u; }

static const FxPortFeatureHooks g_features = {
    .on_standby_suspend = mock_suspend,
    .on_standby_resume = mock_resume,
    .on_shutdown_stop = mock_shutdown_stop,
};
static const FxPortHal g_hal = {
    .comm = {.system_original = mock_sys_orig},
    .features = &g_features,
};

const FxPortHal *fx_port_hal(void) { return &g_hal; }
FxPortState *fx_port_state(void) { return &g_state; }
FxPortState *fx_port_ensure_early_state(void) { return &g_state; }
FxStartupService *fx_port_core_startup(FxPortState *s) { (void)s; return &g_startup; }
FxWorkerWait *fx_port_core_loader_wait(FxPortState *s) { (void)s; return &g_lw; }
FxPtp *fx_port_core_ptp(FxPortState *s) { (void)s; return &g_ptp; }
FxSharedAccounts *fx_port_core_accounts(FxPortState *s) { (void)s; return &g_acc; }
FxRetainedAccount fx_shared_loader_account(FxSharedAccounts *a) { (void)a; return (FxRetainedAccount){0}; }
void *fx_port_allocate(uint32_t n) { (void)n; return 0; }
void fx_port_release(void *p) { (void)p; }
FxResult fx_port_task_start(FxPortTaskScope *t, void (*e)(void *), void *c, void *st, uint32_t b) {
    (void)t; (void)e; (void)c; (void)st; (void)b; return FX_OK;
}
FxResult fx_port_task_delay_ticks(uint32_t t) { (void)t; ++g_delay_calls; return FX_OK; }
FxResult fx_worker_wait_step(FxWorkerWait *w, uint64_t t, uint32_t ms, uint32_t *e) {
    (void)w; (void)t; (void)ms; (void)e; return FX_OK;
}
void fx_worker_wait_signal(void *w) { (void)w; ++g_wait_signal_calls; }
uint64_t fx_worker_wait_ticket(const FxWorkerWait *w) { (void)w; return 1u; }
void fx_port_refresh_core(FxPortState *s) { (void)s; }
void fx_port_try_install_menu(void) { ++g_install_menu_calls; }
void fx_port_ptp_poll(void) {}
int fx_port_menu_ptp_active(void) { return 0; }
void fx_port_worker_shutdown(FxPortModuleWorker *w) { (void)w; }
uint32_t fx_port_worker_phase(const FxPortModuleWorker *w) { (void)w; return 0u; }
uint32_t fx_port_worker_error(const FxPortModuleWorker *w) { (void)w; return 0u; }
int fx_resident_step(FxResident *r, uint64_t n, uint32_t p, int sh,
                     void (*pu)(FxPlatformOwner *, uint64_t), void (*po)(FxPlatformOwner *),
                     void (*fa)(FxPlatformOwner *, FxResult)) {
    (void)r; (void)n; (void)p; (void)sh; (void)pu; (void)po; (void)fa; return 0;
}
void fx_native_scene_poll(FxPlatformOwner *o) { (void)o; }
void fx_native_module_fault(FxPlatformOwner *o, FxResult e) { (void)o; (void)e; }
void fx_platform_pulse(FxPlatformOwner *o, uint64_t t) { (void)o; (void)t; }
void fx_module_manager_resume(FxModuleManager *m) { (void)m; }
void fx_startup_service_tick(FxStartupService *s) { (void)s; }
int fx_card_port_boot_aborted(void) { return g_boot_aborted; }
int fx_card_port_card_mounted(void) { return 1; }
void fx_card_port_wait_boot(void) {}
void fx_card_port_notify_shutdown(void) { ++g_notify_shutdown_calls; }
void fx_card_port_cancel_shutdown(void) { ++g_cancel_shutdown_calls; }
int fx_card_port_nvm_poll(uint64_t now_ms, int force_all) {
    (void)now_ms;
    assert(force_all == 1);
    ++g_nvm_flush_calls;
    if (g_nvm_busy_left > 0) { --g_nvm_busy_left; return FX_BUSY; }
    return FX_OK;
}
int fx_card_port_nvm_clear(void) { return FX_OK; }
uint32_t fx_card_port_nvm_status(int clearing) { (void)clearing; return 0u; }
void fx_card_port_quiesce(void) { ++g_quiesce_calls; }
int fx_card_port_wait_attach_idle(uint32_t max_ms) { (void)max_ms; return 1; }
void fx_card_port_uninstall(int threads_idle) { (void)threads_idle; ++g_uninstall_calls; }
void fx_z63_set_loader_exited(uint32_t v) { (void)v; }
uint32_t fx_z63_loader_exited(void) { return 1u; }
void fx_z63_record_roots(uintptr_t f, uintptr_t a) { (void)f; (void)a; }
void fx_z63_take_roots(uintptr_t *f, uintptr_t *a) { if (f) *f = 0u; if (a) *a = 0u; }
FxNativePage *fx_port_stock_page(uint32_t g, uint32_t id) { (void)g; (void)id; return 0; }

static void dispatch_ev(uint32_t ev) {
    uint8_t msg[64] = {0};
    memcpy(msg + 32u, &ev, 4u);
    assert(fx_port_system_dispatch(msg, 0u) == 0x42u);
}

int main(void) {
    atomic_store(&g_state.menu_attached, 1u);
    atomic_store(&g_state.nvm_guard_latched, 1u);
    g_lw.initialized = 1u;
    g_nvm_busy_left = 2;

    /* 1. EVT_SHUTDOWN (8): gentle reversible pause, NO uninstall, NO stop, NO abort! */
    dispatch_ev(FX_PORT_EVT_SHUTDOWN);
    assert(g_suspend_calls == 1);
    assert(atomic_load(&g_state.standby_paused) == 1u);
    assert(g_nvm_flush_calls == 3 && g_delay_calls == 2);
    assert(g_uninstall_calls == 0);
    assert(g_quiesce_calls == 0);
    assert(g_stop_calls == 0);
    assert(g_notify_shutdown_calls == 0);
    assert(atomic_load(&g_state.menu_attached) == 1u);

    /* 2. EVT_SHUTDOWN_CANCEL (9): resumes cleanly and wakes loader. */
    dispatch_ev(FX_PORT_EVT_SHUTDOWN_CANCEL);
    assert(g_resume_calls == 1);
    assert(atomic_load(&g_state.standby_paused) == 0u);
    assert(g_wait_signal_calls == 1);

    /* Redundant wake event is a clean no-op. */
    dispatch_ev(0x4cu);
    assert(g_resume_calls == 1);

    /* 3. Cycle 2: sleep -> ChangeWakeUp (0x4c) */
    dispatch_ev(FX_PORT_EVT_SHUTDOWN);
    assert(g_suspend_calls == 2 && atomic_load(&g_state.standby_paused) == 1u);
    dispatch_ev(0x4cu);
    assert(g_resume_calls == 2 && atomic_load(&g_state.standby_paused) == 0u);
    assert(g_wait_signal_calls == 2);

    /* 4. Cycle 3: sleep -> EVT_CARD_MOUNT (25) with menu_attached cleared re-attaches menu. */
    atomic_store(&g_state.menu_attached, 0u);
    dispatch_ev(FX_PORT_EVT_SHUTDOWN);
    assert(g_suspend_calls == 3 && atomic_load(&g_state.standby_paused) == 1u);
    dispatch_ev(FX_PORT_EVT_CARD_MOUNT);
    assert(g_resume_calls == 3 && atomic_load(&g_state.standby_paused) == 0u);
    assert(g_install_menu_calls == 1);

    assert(g_uninstall_calls == 0 && g_quiesce_calls == 0 && g_stop_calls == 0 && g_notify_shutdown_calls == 0);
    puts("z50ii_standby_resume_host PASS");
    return 0;
}
