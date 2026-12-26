/* Placeholder Milestone 2B module_services stubs for Nikon Z50II C1.03.
 * Replaced incrementally as camera.* native services are ported to Z50II. */
#include "fenestra_platform.h"
#include "fenestra_services.h"

FxResult fx_z63_module_service_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                                        FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                        const FxServiceRequest *q, FxServiceReply *a) {
    (void)ctx; (void)op; (void)b; (void)owner; (void)token; (void)cookie; (void)q; (void)a;
    return FX_CAPABILITY;
}

void fx_z63_module_services_stop_all(void) {
}

void fx_z63_module_services_tick(void) {
}
