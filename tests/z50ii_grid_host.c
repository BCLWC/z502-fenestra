/* Exercise the Z50II dispatcher and the real native menu adapter against RAM fixtures. */
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

static _Alignas(8) uint8_t pages[2][96], desc[2][96], rows[2][7][44];
static uintptr_t callbacks[2][5], events[2][7];
static uint8_t mode;
static uint32_t writes, master = 1, fail_site, menu_ready = 1;
static uint32_t stock(uint32_t id) { return id == Z63_GRID_PROP_VIDEO ? 8u : 4u; }
static void setter(uint32_t id, uint32_t value) { (void)id; (void)value; ++writes; }
static void *menu(uint32_t group, uint32_t id) {
    assert(group == 2 && (id == Z63_GRID_MENU_PHOTO || id == Z63_GRID_MENU_VIDEO));
    if (!menu_ready) return 0;
    return pages[id == Z63_GRID_MENU_VIDEO];
}

#undef Z63_GRID_STOCK_MENU
#undef Z63_GRID_STOCK_PROPERTY
#undef Z63_GRID_STOCK_WRITE
#undef Z63_GRID_PHOTO_ROWS
#undef Z63_GRID_VIDEO_ROWS
#undef Z63_GRID_PHOTO_EVENTS
#undef Z63_GRID_VIDEO_EVENTS
#define Z63_GRID_STOCK_MENU menu
#define Z63_GRID_STOCK_PROPERTY stock
#define Z63_GRID_STOCK_WRITE setter
#define Z63_GRID_PHOTO_ROWS ((uintptr_t)rows[0])
#define Z63_GRID_VIDEO_ROWS ((uintptr_t)rows[1])
#define Z63_GRID_PHOTO_EVENTS ((uintptr_t)events[0])
#define Z63_GRID_VIDEO_EVENTS ((uintptr_t)events[1])
#include "grid.c"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}
int fx_z63_port_master_on(void) { return (int)master; }
void *fx_port_allocate(uint32_t bytes) { return calloc(1, bytes); }
const volatile uint8_t *fx_test_view(uint64_t addr, uint64_t bytes) {
    static uint32_t branch = 0x94000000, word;
    static const struct { uint64_t site; uint32_t stock; } routes[] = Z63_GRID_ROUTES;
    if (addr == Z63_GRID_MODE_ADDR && bytes == 1) return &mode;
    assert(bytes == 4);
    for (unsigned i = 0; i < 19; ++i) {
        if (addr != routes[i].site) continue;
        word = routes[i].stock;
        return (const uint8_t *)(fail_site == i + 1 ? &word : &branch);
    }
    abort();
}

static uint64_t cookie;
static FxNamedBinding binding = {.bytes = FX_Z63_MS_GRID};
static GridStatus status;
static FxResult request(uint32_t op, uint64_t token, uint32_t sub, const void *data, uint32_t size) {
    FxServiceRequest q = {0};
    FxServiceReply a = {0};
    q.arg[2] = sub;
    q.bytes = size;
    if (size) memcpy(q.data, data, size);
    FxResult rc = fx_z63_module_service_resource(0, op, &binding, 0, token, &cookie, &q, &a);
    if (rc == FX_OK && op == FX_RESOURCE_CALL) {
        assert(a.bytes == sizeof status);
        memcpy(&status, a.data, a.bytes);
    }
    return rc;
}

int main(void) {
    static GridEvent actions[2][16];
    for (unsigned m = 0; m < 2; ++m) {
        *(uint16_t *)(pages[m] + 2) = (uint16_t)k_grid_bind[m].menu;
        *(void **)(pages[m] + 0x50) = desc[m];
        *(void **)(pages[m] + 0x28) = callbacks[m];
        callbacks[m][0] = k_grid_bind[m].populate;
        *(void **)(desc[m] + 16) = rows[m];
        *(void **)(desc[m] + 24) = events[m];
        *(uint16_t *)(desc[m] + 32) = (uint16_t)k_grid_bind[m].count;
        actions[m][5].callback = k_grid_bind[m].select;
        for (unsigned j = 0; j < k_grid_bind[m].count; ++j) events[m][j] = (uintptr_t)actions[m];
    }
    assert(request(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    assert(request(FX_RESOURCE_ATTACH, 8, 0, 0, 0) == FX_BUSY);
    assert(request(FX_RESOURCE_CALL, 8, GRID_STATUS, 0, 0) == FX_STALE);
    assert(request(FX_RESOURCE_CALL, 7, GRID_STATUS, 0, 0) == FX_OK);
    assert(status.photo == GRID_OFF && status.video == GRID_OFF && !status.unlocked);
    GridSet set = {2, 4};
    for (fail_site = 19; fail_site; --fail_site)
        assert(request(FX_RESOURCE_CALL, 7, GRID_SET, &set, sizeof set) == FX_STATE);
    assert(request(FX_RESOURCE_CALL, 7, GRID_SET, &set, sizeof set) == FX_OK);
    GridSet invalid = {GRID_COUNT, GRID_OFF};
    assert(request(FX_RESOURCE_CALL, 7, GRID_SET, &invalid, sizeof invalid) == FX_ARGUMENT);
    assert(request(FX_RESOURCE_CALL, 7, GRID_SET, &set, sizeof set - 1) == FX_ARGUMENT);
    assert(fx_z63_grid_property(Z63_GRID_PROP_PHOTO) == 2);
    assert(fx_z63_grid_property(Z63_GRID_PROP_VIDEO) == 8);
    mode = 1;
    assert(fx_z63_grid_property(Z63_GRID_PROP_VIDEO) == 4);
    assert(fx_z63_grid_property(Z63_GRID_PROP_PHOTO) == 4);
    master = 0;
    assert(fx_z63_grid_property(Z63_GRID_PROP_VIDEO) == 8);
    master = 1;
    GridUnlock unlock = {1, GRID_OFF, GRID_OFF, 0};
    /* Early boot: stock_menu() is NULL before GUI creates menu objects.
     * Unlock must succeed and defer publishing until fx_z63_grid_tick() runs once menus exist. */
    menu_ready = 0;
    assert(request(FX_RESOURCE_CALL, 7, GRID_SET_UNLOCK, &unlock, sizeof unlock) == FX_OK);
    assert(status.unlocked && *(uint16_t *)(desc[0] + 32) == k_grid_bind[0].count);
    fx_z63_module_services_tick();
    assert(*(uint16_t *)(desc[0] + 32) == k_grid_bind[0].count);
    menu_ready = 1;
    fx_z63_module_services_tick();
    assert(*(uint16_t *)(desc[0] + 32) == 9 && *(uint16_t *)(desc[1] + 32) == 9);
    assert(request(FX_RESOURCE_PANIC, 7, 0, 0, 0) == FX_OK);
    assert(request(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    /* Corrupted/mismatched stock menu still fails closed (FX_BUDGET). */
    callbacks[1][0] = 0;
    assert(request(FX_RESOURCE_CALL, 7, GRID_SET_UNLOCK, &unlock, sizeof unlock) != FX_OK);
    assert(*(void **)(desc[0] + 16) == rows[0]);
    callbacks[1][0] = k_grid_bind[1].populate;
    assert(request(FX_RESOURCE_CALL, 7, GRID_SET_UNLOCK, &unlock, sizeof unlock) == FX_OK);
    assert(status.unlocked && status.photo == 4 && status.video == 8);
    for (unsigned m = 0; m < 2; ++m) {
        assert(*(uint16_t *)(desc[m] + 32) == 9);
        const GridEvent *const *ev = *(const GridEvent *const **)(desc[m] + 24);
        void *page = pages[m];
        *(uint16_t *)(pages[m] + 0x32) = m ? 4 : 2;
        ((void (*)(void *))ev[m ? 4 : 2][5].callback)(&page);
        fx_z63_grid_write(k_grid_bind[m].prop, 0);
    }
    assert(!writes);
    assert(request(FX_RESOURCE_CALL, 7, GRID_STATUS, 0, 0) == FX_OK);
    assert(status.photo == 2 && status.video == 4);
    assert(request(FX_RESOURCE_PANIC, 7, 0, 0, 0) == FX_OK);
    for (unsigned m = 0; m < 2; ++m) {
        assert(*(uint16_t *)(desc[m] + 32) == k_grid_bind[m].count);
        assert(*(void **)(desc[m] + 16) == rows[m] && *(void **)(desc[m] + 24) == events[m]);
        assert(*(void **)(pages[m] + 0x28) == callbacks[m]);
    }
    assert(fx_z63_grid_property(Z63_GRID_PROP_VIDEO) == 8);
    fx_z63_grid_write(Z63_GRID_PROP_VIDEO, 0);
    assert(writes == 1);
    return 0;
}
