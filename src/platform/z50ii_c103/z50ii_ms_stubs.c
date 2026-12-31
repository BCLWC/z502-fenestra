/* Milestone 2B PIE-linked module_services dispatcher for Nikon Z50II C1.03.
 *
 * Uses a single declarative slot table aligned with
 * targets/z50ii-c103-service-registry.json (slots 1..17 match Z6III FX_Z63_MS_*;
 * slots 18..32 are Z50II extensions). Unpopulated slots return FX_CAPABILITY. */
#include "fenestra_platform.h"
#include "fenestra_services.h"
#include <stdatomic.h>

enum {
    Z502_MS_LANGUAGE = 1u,
    Z502_MS_GRID = 2u,
    Z502_MS_WAV_SHUTTER = 3u,
    Z502_MS_ORIENTATION = 4u,
    Z502_MS_POWER_STATUS = 5u,
    Z502_MS_HIGHLIGHT = 6u,
    Z502_MS_UI_THEME = 9u,
    Z502_MS_PHOTO_FINISH = 11u,
    Z502_MS_H265_RATE = 14u,
    Z502_MS_MODULE_MEMORY = 16u,
    Z502_MS_DISPLAY_SCENE = 17u,
    Z502_MS_RAW_PRECAPTURE = 18u,
    Z502_MS_AF_MODELS = 19u,
    Z502_MS_COLOR_LUT = 20u,
    Z502_MS_REC_BEEP = 21u,
    Z502_MS_IMENU_ROW = 22u,
    Z502_MS_GYRO = 23u,
    Z502_MS_SHUTTER_COUNT = 24u,
    Z502_MS_ISO_DOUBLE = 25u,
    Z502_MS_FACE_DPAD = 26u,
    Z502_MS_SPAF = 27u,
    Z502_MS_LENS_INFO = 28u,
    Z502_MS_SLOTS = 32u,
    Z502_MS_END = Z502_MS_SLOTS + 1u
};

typedef struct {
    FxResult (*call)(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a);
    void (*stop)(void);
    FxResult (*shared)(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                       const FxServiceRequest *q, FxServiceReply *a);
} Z502ModuleService;

typedef struct {
    const Z502ModuleService *service;
    void (*tick)(void);
} Z502ServiceSlot;

extern const Z502ModuleService fx_z63_language_service;
extern const Z502ModuleService fx_z63_grid_service;
extern void fx_z63_grid_tick(void);
extern const Z502ModuleService fx_z502_wav_shutter_service;
extern void fx_z502_wav_shutter_tick(void);
extern const Z502ModuleService fx_z63_orientation_service;
extern const Z502ModuleService fx_z63_power_status_service;
extern const Z502ModuleService fx_z63_highlight_service;
#ifdef FX_Z502_UI_THEME
extern const Z502ModuleService fx_z63_ui_theme_service;
#endif
#ifdef FX_Z502_PHOTO_FINISH
extern const Z502ModuleService fx_z63_photo_finish_service;
#endif
extern const Z502ModuleService fx_z63_h265_rate_service;
extern void fx_z502_h265_tick(void);
extern const Z502ModuleService fx_z63_module_memory_service;
extern const Z502ModuleService fx_z63_display_scene_service;
extern void fx_z63_display_scene_stop_all(void);
extern const Z502ModuleService fx_z502_raw_precapture_service;
extern void fx_z502_raw_precapture_tick(void);
extern const Z502ModuleService fx_z502_af_models_service;
extern void fx_z502_af_models_tick(void);
extern const Z502ModuleService fx_z502_color_lut_service;
extern void fx_lut_live_tick(void);
#ifdef Z502_LUT_PAIR
extern void fx_z502_lut_pair_tick(void);
static void color_lut_tick(void) { fx_lut_live_tick(); fx_z502_lut_pair_tick(); }
#else
#define color_lut_tick fx_lut_live_tick
#endif
extern const Z502ModuleService fx_z502_rec_beep_service;
extern void fx_z502_rec_beep_tick(void);
extern const Z502ModuleService fx_z502_imenu_row_service;
extern void fx_z502_imenu_row_tick(void);
extern const Z502ModuleService fx_z502_gyro_service;
extern void fx_z502_gyro_tick(void);
extern const Z502ModuleService fx_z502_shutter_count_service;
extern const Z502ModuleService fx_z502_iso_double_service;
extern const Z502ModuleService fx_z502_face_dpad_service;
extern const Z502ModuleService fx_z502_spaf_service;
extern void fx_z502_spaf_tick(void);
extern const Z502ModuleService fx_z502_lens_info_service;
extern void fx_z502_lens_info_tick(void);
extern int fx_z63_port_master_on(void);

/* Add new Z50II services here using the slot reserved in
 * targets/z50ii-c103-service-registry.json. Optional .tick runs each frame tick. */
static const Z502ServiceSlot k_z502_slots[Z502_MS_SLOTS] = {
    [Z502_MS_DISPLAY_SCENE - 1u] = { &fx_z63_display_scene_service, 0 },
    [Z502_MS_RAW_PRECAPTURE - 1u] = { &fx_z502_raw_precapture_service, fx_z502_raw_precapture_tick },
    [Z502_MS_AF_MODELS - 1u]      = { &fx_z502_af_models_service,      fx_z502_af_models_tick },
    [Z502_MS_LANGUAGE - 1u]      = { &fx_z63_language_service,      0 },
    [Z502_MS_GRID - 1u]          = { &fx_z63_grid_service,          fx_z63_grid_tick },
    [Z502_MS_WAV_SHUTTER - 1u]   = { &fx_z502_wav_shutter_service,  fx_z502_wav_shutter_tick },
    [Z502_MS_ORIENTATION - 1u]   = { &fx_z63_orientation_service,   0 },
    [Z502_MS_POWER_STATUS - 1u]  = { &fx_z63_power_status_service,  0 },
    [Z502_MS_HIGHLIGHT - 1u]     = { &fx_z63_highlight_service,     0 },
#ifdef FX_Z502_UI_THEME
    [Z502_MS_UI_THEME - 1u]      = { &fx_z63_ui_theme_service,      0 },
#endif
#ifdef FX_Z502_PHOTO_FINISH
    [Z502_MS_PHOTO_FINISH - 1u]  = { &fx_z63_photo_finish_service,  0 },
#endif
    [Z502_MS_H265_RATE - 1u]     = { &fx_z63_h265_rate_service,     fx_z502_h265_tick },
    [Z502_MS_MODULE_MEMORY - 1u] = { &fx_z63_module_memory_service, 0 },
    [Z502_MS_COLOR_LUT - 1u]     = { &fx_z502_color_lut_service,    color_lut_tick },
    [Z502_MS_REC_BEEP - 1u]      = { &fx_z502_rec_beep_service,     fx_z502_rec_beep_tick },
    [Z502_MS_IMENU_ROW - 1u]     = { &fx_z502_imenu_row_service,    fx_z502_imenu_row_tick },
    [Z502_MS_GYRO - 1u]          = { &fx_z502_gyro_service,         fx_z502_gyro_tick },
    [Z502_MS_SHUTTER_COUNT - 1u] = { &fx_z502_shutter_count_service, 0 },
    [Z502_MS_ISO_DOUBLE - 1u]    = { &fx_z502_iso_double_service,    0 },
    [Z502_MS_FACE_DPAD - 1u]     = { &fx_z502_face_dpad_service,     0 },
    [Z502_MS_SPAF - 1u]          = { &fx_z502_spaf_service,          fx_z502_spaf_tick },
    [Z502_MS_LENS_INFO - 1u]     = { &fx_z502_lens_info_service,     fx_z502_lens_info_tick },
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
    const Z502ModuleService *svc = k_z502_slots[idx].service;
    if (!svc) return FX_CAPABILITY;
    if (svc->shared && op != FX_RESOURCE_ATTACH && *cookie != token) return FX_STALE;
    if (svc->shared && op == FX_RESOURCE_ATTACH && *cookie) return FX_BUSY;
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) {
        if (svc->shared) {
            FxResult r = svc->shared(op, owner, token, 0, 0);
            if (r != FX_BUSY) *cookie = 0u;     /* it is asked again, with the same cookie */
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
    fx_z63_display_scene_stop_all();
    for (uint32_t i = 0u; i < Z502_MS_SLOTS; ++i) {
        const Z502ModuleService *svc = k_z502_slots[i].service;
        if (!svc) continue;
        uint64_t prev = atomic_exchange_explicit(&s_z502_users[i], 0u, memory_order_acq_rel);
        if (svc->stop && (prev || svc->shared)) svc->stop();
    }
}

void fx_z63_module_services_tick(void) {
    for (uint32_t i = 0u; i < Z502_MS_SLOTS; ++i) {
        if (k_z502_slots[i].tick) k_z502_slots[i].tick();
    }
}
