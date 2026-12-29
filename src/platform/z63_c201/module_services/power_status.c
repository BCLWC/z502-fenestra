#include "services.h"
#include "firmware.h"
#include "ms_addrs.h"
#include "power_status.h"
#include "fenestra_memory.h"

enum { WORDS = 35 };

static int copy_record(uint32_t w[WORDS]) {
    const volatile uint32_t *at = (const volatile uint32_t *)(const volatile void *)fw_view(Z63_POWER_RECORD_ADDR, WORDS * 4u);
    if (!at) return 0;
    uint32_t again[WORDS];
    for (uint32_t tries = 0u; tries < 8u; ++tries) {
        for (uint32_t i = 0u; i < WORDS; ++i) w[i] = at[i];
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        for (uint32_t i = 0u; i < WORDS; ++i) again[i] = at[i];
        if (!memcmp(w, again, sizeof(again))) return 1;
    }
    return 0;
}

static uint32_t larger(uint32_t a, uint32_t b) { return a > b ? a : b; }

#ifdef FX_Z502_ENGLISH_FALLBACK
/* Z50II EN-EL25a 11-point discharge curve (0..100% in 10% steps, hardware-calibrated in Z502-Patch). */
static uint32_t enel25_mv_to_percent(uint32_t mv) {
    static const uint16_t k_lut[11] = {
        6020u, 6800u, 7080u, 7160u, 7230u, 7300u, 7360u, 7530u, 7710u, 7900u, 8150u,
    };
    if (mv <= k_lut[0]) return 0u;
    if (mv >= k_lut[10]) return 100u;
    for (uint32_t i = 0u; i < 10u; ++i) {
        if (mv < k_lut[i + 1u]) {
            const uint32_t span = (uint32_t)(k_lut[i + 1u] - k_lut[i]);
            return i * 10u + ((mv - k_lut[i]) * 10u + (span >> 1)) / span;
        }
    }
    return 100u;
}
#endif

void power_status_read(PowerReading *out) {
    uint32_t w[WORDS];
    out->source = PORT_POWER_UNKNOWN;
    out->percent = PORT_POWER_NO_PERCENT;
    out->exhausted = 0u;
    if (!copy_record(w) || !(w[0] & 0xffu)) return;
    const uint32_t body = w[0x34 / 4], first = w[0x5c / 4], second = w[0x84 / 4];
    const uint32_t bay1 = w[0x44 / 4], bay2 = w[0x6c / 4];
    uint32_t percent;
    switch (w[1]) {
    case 1u:
        percent = body;
#ifdef FX_Z502_ENGLISH_FALLBACK
        if (body == 100u) {
            uint32_t mv = 0u;
#ifdef Z502_BATT_MV_ADDR
            const volatile uint8_t *mvp = fw_view(Z502_BATT_MV_ADDR, 4u);
            if (mvp) {
                const uint32_t live = *(const volatile uint32_t *)(const volatile void *)mvp;
                if (live >= 5000u && live <= 9500u) mv = live;
            }
#endif
            if (!mv && w[0x38 / 4] >= 5000u && w[0x38 / 4] <= 9500u) mv = w[0x38 / 4];
            if (mv) percent = enel25_mv_to_percent(mv);
        }
#endif
        break;
    case 2u:
        if (bay2 == 2u) { out->source = PORT_POWER_EXTERNAL; return; }
        percent = bay2 == 1u ? larger(first, second) : first;
        break;
    case 3u:
    case 4u:
        out->source = PORT_POWER_EXTERNAL;
        return;
    case 6u:
        if (w[0x40 / 4] != 1u) return;
        percent = first;
        break;
    case 7u:
        if (bay1 == 2u) { out->source = PORT_POWER_EXTERNAL; return; }
        percent = bay1 == 1u ? larger(first, second) : second;
        break;
    default: return;
    }
    const uint32_t use = w[0x10 / 4];
    const uint32_t level = w[(use == 1u ? 0x48u : use == 2u ? 0x70u : 0x20u) / 4u];
    if (percent > 100u || level > 6u) return;
    out->source = PORT_POWER_BATTERY;
    out->exhausted = level >= 5u;
#ifdef FX_Z502_ENGLISH_FALLBACK
    out->percent = out->exhausted ? 0u : percent;
#else
    out->percent = percent;
#endif
}

#ifdef Z502_IMENU_KEY_SITE
extern void fx_z502_battery_hud_on_read(uint64_t token);
extern void fx_z502_battery_hud_on_detach(uint64_t token);
extern void fx_z502_battery_hud_stop(void);
#endif

static FxResult shared(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                       const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (op == FX_RESOURCE_ATTACH) return power_status_attach(token);
    if (op == FX_RESOURCE_CALL) {
        FxResult r = power_status_call(token, (uint32_t)q->arg[2], q, a);
#ifdef Z502_IMENU_KEY_SITE
        if (r == FX_OK && q && (uint32_t)q->arg[2] == PORT_POWER_READ)
            fx_z502_battery_hud_on_read(token);
#endif
        return r;
    }
#ifdef Z502_IMENU_KEY_SITE
    fx_z502_battery_hud_on_detach(token);
#endif
    power_status_detach(token);
    return FX_OK;
}

const FxZ63ModuleService fx_z63_power_status_service = {
    .shared = shared,
#ifdef Z502_IMENU_KEY_SITE
    .stop = fx_z502_battery_hud_stop,
#endif
};
