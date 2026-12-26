/* QEMU-only portable EL0 fixture. Failing a check faults this worker.
 * The final unlock is reachable only after two complete rollback checks. */
#include "fenestra_sdk.h"
#include "port_grid.h"

static FxSdkClient client;
static uint64_t handle;
static unsigned stage;

enum { OPEN, INITIAL, SET, UNLOCK, RESET, AGAIN, CLOSE, REOPEN, RESTORED, FINAL, DONE };

static FxResult submit(const FxServiceModule *api) {
    static const GridSet set = {8u, 7u};
    static const GridUnlock on = {1u, 2u, 4u, 0u}, off = {0u, GRID_OFF, GRID_OFF, 0u};
    switch (stage) {
    case OPEN: case REOPEN:
        return fx_sdk_open(&client, api, GRID_NAME, GRID_VERSION);
    case INITIAL: case RESTORED:
        return fx_sdk_platform(&client, api, FX_BIND_CALL, handle, GRID_STATUS, 0, 0, 0);
    case SET:
        return fx_sdk_platform(&client, api, FX_BIND_CALL, handle, GRID_SET, 0, &set, sizeof(set));
    case UNLOCK: case AGAIN: case FINAL:
        return fx_sdk_platform(&client, api, FX_BIND_CALL, handle, GRID_SET_UNLOCK, 0, &on, sizeof(on));
    case RESET:
        return fx_sdk_platform(&client, api, FX_BIND_CALL, handle, GRID_SET_UNLOCK, 0, &off, sizeof(off));
    case CLOSE:
        return fx_sdk_platform(&client, api, FX_BIND_CLOSE, handle, 0, 0, 0, 0);
    default:
        return fx_sdk_events(&client, api);
    }
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->bytes != sizeof(FxServiceModule)) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (api->service_abi != FX_SERVICE_ABI) return 2;
    if (client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK) return 3;
        if (stage < DONE) {
            if (reply.result != FX_OK) return (int)stage + 10;
            if (stage == OPEN || stage == REOPEN) handle = reply.value[0];
            else if (stage != CLOSE) {
                GridStatus st;
                if (reply.bytes != sizeof(st)) return 30;
                for (unsigned i = 0; i < sizeof(st); ++i) ((uint8_t *)&st)[i] = reply.data[i];
                int active = stage == UNLOCK || stage == AGAIN || stage == FINAL;
                if (st.reason != GRID_READY || st.unlocked != (uint32_t)active ||
                    st.photo != (active ? 2u : stage == SET ? 8u : GRID_OFF) ||
                    st.video != (active ? 4u : stage == SET ? 7u : GRID_OFF)) return (int)stage + 40;
            }
            ++stage;
        }
    }
    return submit(api) == FX_OK ? 0 : 4;
}
