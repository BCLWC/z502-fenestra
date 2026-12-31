/* Exercise the slot dispatcher, register adapter, switching callback and compositor together. */
#include <assert.h>
#include <string.h>
#include "display_scene.c"

const FxZ63ModuleService fx_z63_power_status_service = {0}, fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0}, fx_z63_orientation_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_highlight_service = {0}, fx_z502_wav_shutter_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_color_lut_service = {0};
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_wav_shutter_tick(void) {}
void fx_lut_live_tick(void) {}
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z502_imenu_row_service = {0};
void fx_z502_imenu_row_tick(void) {}
void fx_z502_h265_tick(void) {}
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}
const FxZ63ModuleService fx_z502_gyro_service = {0};
void fx_z502_gyro_tick(void) {}
const FxZ63ModuleService fx_z502_shutter_count_service = {0};
const FxZ63ModuleService fx_z502_iso_double_service = {0};
const FxZ63ModuleService fx_z502_face_dpad_service = {0};
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void) {}
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void) {}
int fx_z63_port_master_on(void) { return 1; }

#define REG(x) regs[(x) / 4]
enum { N = WIDTH * HEIGHT };
static uint32_t regs[4096], pipe_state = 2, gate = Z63_LAYER_SWITCH_STOCK;
static uint8_t screen = 1, ram[2][3*N], original[2][3*N];
static uint64_t descriptor[2] = {0, Z63_DS_REAR};
static Window window = {0,42,1024,724};
static Window table[SHAPES * OUTPUTS] = {
    [0]={0,0,720,480}, [SHAPES]={0,42,1024,724}, [SHAPES+1]={0,96,1024,672}
};
static FxPlatformOwner owners[2];
static uint64_t cookies[2];
static FxServiceReply reply;

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t n)
{
    if (at == Z63_LAYER_SWITCH_SITE) return (const uint8_t *)&gate;
    if (at == Z63_DS_SHOOTING_SCREEN) return &screen;
    if (at == Z63_DS_PIPE_STATE) return (const uint8_t *)&pipe_state;
    if (at == (uintptr_t)&descriptor[1]) return (const uint8_t *)&descriptor[1];
#define MAP(base,obj) if (at >= (base) && at+n <= (base)+sizeof(obj)) return (const uint8_t *)&(obj) + (at-(base))
    MAP(Z63_DS_REAR, regs);
    MAP(Z63_DS_LV_WINDOW, window);
    MAP(Z63_DS_WINDOWS, table);
    MAP(Z63_DS_DRAM_MIN, ram);
#undef MAP
    return 0;
}
uint64_t fx_test_ticks(void) { static uint64_t ticks; return ticks += 24; }
FxResult fx_platform_module_transfer(FxPlatformOwner *o, uint64_t at, void *p, uint32_t n, uint32_t write)
{
    assert(o && !write);
    memcpy(p, (const void *)(uintptr_t)at, n);
    return FX_OK;
}
static FxResult dispatch(unsigned id, uint32_t op, uint32_t sub, const FxSceneSubmission *s)
{
    const FxNamedBinding binding = {.bytes = 17};
    FxServiceRequest q = {.arg = {0,0,sub,0}};
    if (s) { q.bytes = sizeof *s; memcpy(q.data, s, sizeof *s); }
    return fx_z63_module_service_resource(0, op, &binding, owners+id, id+1, cookies+id, &q, &reply);
}
static FxSceneView view(void)
{
    FxSceneView v;
    assert(dispatch(0, FX_RESOURCE_CALL, FX_SCENE_VIEW, 0) == FX_OK);
    assert(fx_sdk_scene_take_view(&reply, &v) == FX_OK);
    return v;
}
static FxResult submit_box(unsigned id, uint16_t x, uint16_t y, uint16_t w, uint32_t h)
{
    FxSceneCommand cmds[] = {{.kind = FX_SCENE_CLEAR, .scale = FX_SCENE_CLEAR_TRANSPARENT},
                             fx_scene_rectangle(x,y,w,h,0xff3300)};
    FxSceneSubmission s = {FX_SCENE_ABI,sizeof s,FX_SCENE_GLOBAL_PAGE,WIDTH,HEIGHT,2,(uintptr_t)cmds};
    return dispatch(id, FX_RESOURCE_CALL, FX_SCENE_SUBMIT, &s);
}
static void select_layer(uint32_t index)
{
    uint64_t c = Z63_DS_BUS + Z63_DS_DRAM_MIN + index*3*N, a = c + 2*N;
    REG(0x2440) = (uint32_t)c; REG(0x2444) = (uint32_t)(c >> 32);
    REG(0x2500) = (uint32_t)a; REG(0x2504) = (uint32_t)(a >> 32);
}
static void clean(void) { assert(!memcmp(ram,original,sizeof ram)); }
static void switches(void)
{
    Frame frame = {.x = {(uintptr_t)descriptor,1}};
    select_layer(1);
    fx_z63_layer_switched(&frame);
    assert(!ram[1][2*N+10]);
    frame.x[1] = 0;
    fx_z63_layer_switched(&frame);
    assert(ram[1][2*N+10] == DS_ALPHA);
    FxSceneView v = view();
    assert(v.draws == 2 && !v.missed && !v.refused);
    screen = 0;
    fx_z63_layer_switched(&frame);
    clean();
    assert(!view().flags && !view().w && submit_box(0,10,0,4,1) == FX_STATE);
    screen = 1; pipe_state = 0;
    assert(!view().flags);
    pipe_state = 2; REG(0x3100) = 2;
    assert(!view().flags);
    REG(0x3100) = 3;
    window = table[SHAPES+1];
    assert(view().h == 576);
    clean();
    window = table[0];
    assert(view().h == 682 && ram[1][2*N+10] == DS_ALPHA);
    REG(0x2580)--;
    assert(view().refused == 1);
    clean();
    REG(0x2580)++;
}
static void ownership(void)
{
    /* A native icon may have exactly the same colour and alpha as our paint. */
    uint8_t *a = ram[0]+2*N;
    select_layer(0);
    assert(submit_box(0,20,0,2,1) == FX_OK);
    memcpy(ram[0]+44, ram[0]+40, 4);
    a[22] = a[23] = DS_ALPHA;
    assert(submit_box(0,20,0,8,1) == FX_OK);
    assert(dispatch(0,FX_RESOURCE_CALL,FX_SCENE_HIDE,0) == FX_OK);
    assert(a[22] == DS_ALPHA && a[23] == DS_ALPHA && !a[20] && !a[24]);
    memcpy(ram[0],original[0],sizeof ram[0]);

    /* Exclusive budget applies to all visible clients together. */
    assert(submit_box(0,0,42,WIDTH,32) == FX_OK);
    assert(submit_box(1,2,72,2,1) == FX_BUDGET);
    assert(dispatch(0,FX_RESOURCE_CALL,FX_SCENE_HIDE,0) == FX_OK);
    clean();
    window = (Window){1,1,800,600};
    assert(!view().flags);
    window = table[SHAPES];
    assert(submit_box(0,20,42,2,1) == FX_OK);
    Frame frame = {.x = {(uintptr_t)descriptor,0}};
    select_layer(1);
    fx_z63_layer_switched(&frame);
    assert(ram[0][2*N+42*WIDTH+20] && ram[1][2*N+42*WIDTH+20]);
    REG(0x2100) = 0;
    assert(dispatch(0,FX_RESOURCE_PANIC,0,0) == FX_OK);
    clean();
    REG(0x2100) = 3;
    assert(dispatch(0,FX_RESOURCE_ATTACH,0,0) == FX_OK);
    select_layer(0);
}
int main(void)
{
    REG(0x1280) = 0x13; REG(0x2100) = REG(0x3100) = 3;
    REG(0x2200) = 0x30026; REG(0x2204) = REG(0x2400) = WIDTH | (HEIGHT << 16);
    REG(0x2640) = 1; REG(0x2580) = WIDTH*2; REG(0x25c0) = WIDTH;
    select_layer(0);
    memset(ram[0], 77, 2*N);
    ram[0][2*N+12] = 255;
    memcpy(original,ram,sizeof ram);
    assert(dispatch(0,FX_RESOURCE_ATTACH,0,0) == FX_CAPABILITY);
    gate = 0x14000001;
    assert(dispatch(0,FX_RESOURCE_ATTACH,0,0) == FX_OK);
    assert(dispatch(1,FX_RESOURCE_ATTACH,0,0) == FX_OK);
    FxSceneView v = view();
    assert(v.flags == FX_SCENE_VIEW_LIVE && v.width == 1024 && v.height == 768);
    assert(v.x == 0 && v.y == 42 && v.w == 1024 && v.h == 682 && !v.draws);
    ownership();
    assert(submit_box(0,11,0,5,1) == FX_OK);
    assert(!ram[0][2*N+9] && ram[0][2*N+10] == DS_ALPHA && ram[0][2*N+12] == 255);
    assert(!ram[0][2*N+13] && ram[0][2*N+15] == DS_ALPHA && !ram[0][2*N+16]);
    assert(submit_box(0,1023,767,2,1) == FX_BOUNDS);
    assert(submit_box(0,0,767,2,2) == FX_BOUNDS);
    assert(submit_box(0,0,0,WIDTH,33) == FX_BUDGET);
    switches();
    assert(submit_box(1,1023,767,1,1) == FX_OK);
    assert(ram[1][3*N-1] == DS_ALPHA && ram[1][2*N+10] == DS_ALPHA);
    assert(dispatch(0,FX_RESOURCE_DETACH,0,0) == FX_OK);
    assert(!ram[1][2*N+10] && ram[1][3*N-1] == DS_ALPHA);
    assert(submit_box(0,10,0,4,1) == FX_STALE);
    assert(dispatch(1,FX_RESOURCE_PANIC,0,0) == FX_OK);
    clean();
    assert(dispatch(0,FX_RESOURCE_ATTACH,0,0) == FX_OK);
    assert(submit_box(0,4,42,4,1) == FX_OK);
    assert(dispatch(0,FX_RESOURCE_CALL,FX_SCENE_HIDE,0) == FX_OK);
    clean();
    assert(submit_box(0,4,42,4,1) == FX_OK);
    fx_z63_module_services_stop_all();
    clean();
    assert(!ds_active() && submit_box(0,4,42,4,1) == FX_STALE);
}
