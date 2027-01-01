#ifndef FENESTRA_Z502_HOT_RELOAD_H
#define FENESTRA_Z502_HOT_RELOAD_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include "fenestra_services.h"

#define FX_Z502_HOT_NAME_MAX      48u
#define FX_Z502_HOT_QUEUE_MAX     32u
#define FX_Z502_HOT_PLUGIN_RECORD 64u
#define FX_Z502_HOT_STOP_MS       3000u
#define FX_Z502_HOT_READY_MS      5000u

enum {
    FX_Z502_HOT_IDLE       = 0u,
    FX_Z502_HOT_SCAN       = 1u,
    FX_Z502_HOT_STOPPING   = 2u,
    FX_Z502_HOT_WAIT_READY = 3u,
};

enum {
    FX_Z502_HOT_MODE_RELOAD = 1u,
    FX_Z502_HOT_MODE_UNLOAD = 2u,
};

enum {
    FX_Z502_HOT_ACT_RESTART   = 1u,
    FX_Z502_HOT_ACT_START_NEW = 2u,
    FX_Z502_HOT_ACT_UNLOAD    = 3u,
};

enum {
    FX_Z502_HOT_RES_NONE        = 0u,
    FX_Z502_HOT_RES_RUNNING     = 1u,
    FX_Z502_HOT_RES_UPDATED     = 2u,
    FX_Z502_HOT_RES_NO_CHANGE   = 3u,
    FX_Z502_HOT_RES_BUSY_STATE  = 4u,
    FX_Z502_HOT_RES_BUSY_MENU   = 5u,
    FX_Z502_HOT_RES_FAILED      = 6u,
    FX_Z502_HOT_RES_NEED_REBOOT = 7u,
    FX_Z502_HOT_RES_NOT_FOUND   = 8u,
};

typedef struct {
    uint32_t slot;
    uint32_t action;
    FxDiscoveredModule entry;
} Z502HotTask;

typedef struct {
    _Atomic uint32_t state;
    _Atomic uint32_t result;
    _Atomic uint32_t updated;
    _Atomic uint32_t failed;
    _Atomic uint32_t skipped;
    _Atomic uint32_t req_pending;
    _Atomic uint32_t req_lock;
    _Atomic uint32_t abort_req;
    uint32_t req_mode;
    char req_target[FX_Z502_HOT_NAME_MAX];
    uint32_t active_mode;
    char active_target[FX_Z502_HOT_NAME_MAX];
    uint32_t q_head;
    uint32_t q_count;
    uint32_t need_reboot;
    uint64_t deadline_ms;
    Z502HotTask queue[FX_Z502_HOT_QUEUE_MAX];
} Z502HotReloadState;

typedef struct {
    uint64_t (*now_ms)(void *ctx);
    int (*env_ready)(void *ctx);       /* 1=ready, 0=busy state */
    int (*menu_blocked)(void *ctx);    /* 1=user in own/list submenu */
    uint32_t (*module_count)(void *ctx);
    uint32_t (*module_capacity)(void *ctx);
    const char *(*slot_file)(void *ctx, uint32_t slot);
    uint32_t (*slot_phase)(void *ctx, uint32_t slot);
    int (*slot_responded)(void *ctx, uint32_t slot);
    int (*slot_digest)(void *ctx, uint32_t slot, uint8_t out_sha256[32]);
    uint32_t (*slot_generation)(void *ctx, uint32_t slot);
    uint32_t (*slot_native_stack)(void *ctx, uint32_t slot);
    uint32_t (*slot_caps)(void *ctx, uint32_t slot);
    int (*slot_is_resident)(void *ctx, uint32_t slot);
    /* Enumerate PLUGINS dir; return 0=entry, 1=eof, 2=err. */
    uint32_t (*dir_open)(void *ctx, int32_t *dfd);
    uint32_t (*dir_next)(void *ctx, int32_t dfd, char name_out[FX_Z502_HOT_NAME_MAX], uint64_t *size_out);
    void (*dir_close)(void *ctx, int32_t dfd);
    /* Read + validate candidate .WLM from PLUGINS; returns FX_OK on valid EL0 service module. */
    FxResult (*inspect_wlm)(void *ctx, const char *name, uint32_t size, FxDiscoveredModule *out);
    void (*worker_shutdown)(void *ctx, uint32_t slot);
    FxResult (*worker_reclaim)(void *ctx, uint32_t slot);
    FxResult (*worker_restart)(void *ctx, uint32_t slot, const FxDiscoveredModule *entry, uint32_t next_gen);
    int (*worker_start_new)(void *ctx, uint32_t slot, FxDiscoveredModule *entry);
    void (*on_changed)(void *ctx);
} Z502HotOps;

void z502_hot_init(Z502HotReloadState *st);
void z502_hot_abort(Z502HotReloadState *st);
FxResult z502_hot_request(Z502HotReloadState *st, uint32_t mode, const char *target_name);
void z502_hot_tick(Z502HotReloadState *st, const Z502HotOps *ops, void *ctx);
void z502_hot_status(const Z502HotReloadState *st, uint32_t *state, uint32_t *result,
                     uint32_t *updated, uint32_t *failed, uint32_t *skipped);
uint32_t z502_hot_list(const Z502HotOps *ops, void *ctx, uint32_t offset,
                       uint8_t *out, uint32_t out_cap, uint32_t *out_count, uint32_t *has_more);

#endif
