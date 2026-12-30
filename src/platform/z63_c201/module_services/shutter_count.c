/* camera.system.shutter_count v1 on Nikon Z50II C1.03 (Slot 24).
 *
 * Pure read-only shared service: reads Nikon DataService group 0x49 items
 * 0x4904 (mechanical/EFCS releases) and 0x4905 (total releases, EXIF 0x00A7)
 * directly from their static RAM backing words with a double-read fence.
 * Zero firmware hooks, zero heap allocations, zero NVM writes. */
#include "services.h"
#include "firmware.h"
#include "port_shutter_count.h"
#include "fenestra_memory.h"

#ifndef Z502_SHUTTER_MECH_ADDR
#define Z502_SHUTTER_MECH_ADDR  UINT64_C(0x0a03e79484)
#endif
#ifndef Z502_SHUTTER_TOTAL_ADDR
#define Z502_SHUTTER_TOTAL_ADDR UINT64_C(0x0a03e79488)
#endif
_Static_assert(Z502_SHUTTER_TOTAL_ADDR == Z502_SHUTTER_MECH_ADDR + 4u,
               "mechanical and total shutter counters must be adjacent 32-bit words");

static int read_counters(uint32_t *mech_out, uint32_t *total_out) {
    const volatile uint32_t *at =
        (const volatile uint32_t *)(const volatile void *)fw_view(Z502_SHUTTER_MECH_ADDR, 8u);
    if (!at) return 0;
    for (uint32_t tries = 0u; tries < 8u; ++tries) {
        const uint32_t m0 = at[0];
        const uint32_t t0 = at[1];
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        const uint32_t m1 = at[0];
        const uint32_t t1 = at[1];
        if (m0 == m1 && t0 == t1) {
            *mech_out = m0;
            *total_out = t0;
            return 1;
        }
    }
    return 0;
}

static FxResult shared(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                       const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (op == FX_RESOURCE_ATTACH) return token ? FX_OK : FX_ARGUMENT;
    if (op == FX_RESOURCE_DETACH || op == FX_RESOURCE_PANIC) return FX_OK;
    if (op != FX_RESOURCE_CALL) return FX_CAPABILITY;
    if (!q || !a || q->bytes) return FX_ARGUMENT;
    if ((uint32_t)q->arg[2] != PORT_SHUTTER_COUNT_READ) return FX_CAPABILITY;

    uint32_t mech = 0u, total = 0u;
    if (!read_counters(&mech, &total)) return FX_STATE;

    PortShutterCountInfo info;
    memset(&info, 0, sizeof(info));
    info.abi = PORT_SHUTTER_COUNT_VERSION;
    info.bytes = sizeof(info);
    info.flags = PORT_SHUTTER_COUNT_FLAG_TOTAL |
                 PORT_SHUTTER_COUNT_FLAG_MECHANICAL |
                 PORT_SHUTTER_COUNT_FLAG_ELECTRONIC;
    info.total = total;
    info.mechanical = mech;
    info.electronic = (total >= mech) ? (total - mech) : 0u;
    memcpy(a->data, &info, sizeof(info));
    a->bytes = sizeof(info);
    return FX_OK;
}

const FxZ63ModuleService fx_z502_shutter_count_service = {
    .shared = shared,
};
