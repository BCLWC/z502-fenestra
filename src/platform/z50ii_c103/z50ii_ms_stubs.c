/* Milestone 2B PIE-linked module_services dispatcher for Nikon Z50II C1.03.
 * Dispatches verified Z50II services (camera.system.language, camera.display.grid,
 * camera.video.orientation, camera.exposure.highlight, camera.power.status, module.memory)
 * and returns FX_CAPABILITY for services not yet ported. */
#include "fenestra_platform.h"
#include "fenestra_services.h"
#include <stdatomic.h>

enum {
    Z502_MS_LANGUAGE = 1u,
    Z502_MS_GRID = 2u,
    Z502_MS_ORIENTATION = 4u,
    Z502_MS_POWER_STATUS = 5u,
    Z502_MS_HIGHLIGHT = 6u,
    Z502_MS_MODULE_MEMORY = 16u,
    Z502_MS_END = 18u,
    Z502_MS_SLOTS = 17u
};

typedef struct {
    FxResult (*call)(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a);
    void (*stop)(void);
    FxResult (*shared)(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                       const FxServiceRequest *q, FxServiceReply *a);
} Z502ModuleService;

extern const Z502ModuleService fx_z63_language_service;
extern const Z502ModuleService fx_z63_grid_service;
extern const Z502ModuleService fx_z63_orientation_service;
extern const Z502ModuleService fx_z63_power_status_service;
extern const Z502ModuleService fx_z63_highlight_service;
extern const Z502ModuleService fx_z63_module_memory_service;
extern int fx_z63_port_master_on(void);

static const Z502ModuleService *const k_z502_services[Z502_MS_SLOTS] = {
    [Z502_MS_LANGUAGE - 1u] = &fx_z63_language_service,
    [Z502_MS_GRID - 1u] = &fx_z63_grid_service,
    [Z502_MS_ORIENTATION - 1u] = &fx_z63_orientation_service,
    [Z502_MS_POWER_STATUS - 1u] = &fx_z63_power_status_service,
    [Z502_MS_HIGHLIGHT - 1u] = &fx_z63_highlight_service,
    [Z502_MS_MODULE_MEMORY - 1u] = &fx_z63_module_memory_service,
};

static _Atomic uint64_t s_z502_users[Z502_MS_SLOTS];

FxResult fx_z63_module_service_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                                        FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                        const FxServiceRequest *q, FxServiceReply *a) {
    (void)ctx;
    if (!b || !cookie || !token) return FX_ARGUMENT;
    uint32_t sid = b->bytes;
    if (sid < 1u || sid >= Z502_MS_END) return FX_ARGUMENT;
    uint32_t idx = sid - 1u;
    const Z502ModuleService *svc = k_z502_services[idx];
    if (!svc) return FX_CAPABILITY;
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) {
        if (svc->shared) {
            FxResult r = svc->shared(op, owner, token, 0, 0);
            *cookie = 0u;
            return r;
        }
        uint64_t expected = token;
        if (atomic_compare_exchange_strong_explicit(&s_z502_users[idx], &expected, 0u,
                memory_order_acq_rel, memory_order_acquire) && svc->stop)
            svc->stop();
        *cookie = 0u;
        return FX_OK;
    }
    if (!fx_z63_port_master_on()) return FX_INTERRUPTED;
    if (op == FX_RESOURCE_ATTACH) {
        if (svc->shared) {
            FxResult r = svc->shared(op, owner, token, 0, 0);
            if (r == FX_OK) *cookie = token;
            return r;
        }
        uint64_t expected = 0u;
        if (atomic_compare_exchange_strong_explicit(&s_z502_users[idx], &expected, token,
                memory_order_acq_rel, memory_order_acquire) || expected == token) {
            *cookie = token;
            return FX_OK;
        }
        return FX_BUSY;
    }
    if (op != FX_RESOURCE_CALL) return FX_CAPABILITY;
    if (!svc->shared && atomic_load_explicit(&s_z502_users[idx], memory_order_acquire) != token)
        return FX_STALE;
    if (!q || !a || q->arg[3] || q->arg[2] > UINT32_MAX) return FX_ARGUMENT;
    a->bytes = 0u;
    if (svc->shared) return svc->shared(op, owner, token, q, a);
    return svc->call(owner, (uint32_t)q->arg[2], q, a);
}

void fx_z63_module_services_stop_all(void) {
    for (uint32_t i = 0u; i < Z502_MS_SLOTS; ++i) {
        const Z502ModuleService *svc = k_z502_services[i];
        if (!svc) continue;
        uint64_t prev = atomic_exchange_explicit(&s_z502_users[i], 0u, memory_order_acq_rel);
        if (svc->stop && prev) svc->stop();
    }
}

void fx_z63_module_services_tick(void) {
}
