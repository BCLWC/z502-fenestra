/* Host unit test for Z50II Slot 26 camera.af.face_dpad v1 via z50ii_ms_stubs.c. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "services.h"
#include "af_firmware.h"
#include "core/face_dpad.h"
#include "port_face_dpad.h"

#ifndef Z502_ISO_DBL_SITE
#define Z502_ISO_DBL_SITE              UINT64_C(0x40d33d30)
#endif
#ifndef Z502_ISO_DBL_BEFORE
#define Z502_ISO_DBL_BEFORE            UINT32_C(0x9400753e)
#endif
#ifndef Z502_ISO_DBL_SCREEN
#define Z502_ISO_DBL_SCREEN            UINT64_C(0x0a03400044)
#endif
#ifndef Z502_FACE_DPAD_SITE
#define Z502_FACE_DPAD_SITE            UINT64_C(0x410c05c4)
#endif
#ifndef Z502_FACE_DPAD_BEFORE
#define Z502_FACE_DPAD_BEFORE          UINT32_C(0x97f3cb1d)
#endif
#ifndef Z502_FACE_DPAD_TABLE_ADDR
#define Z502_FACE_DPAD_TABLE_ADDR      UINT64_C(0x0a049d0ac0)
#endif
#ifndef Z502_FACE_DPAD_PARTS_ADDR
#define Z502_FACE_DPAD_PARTS_ADDR      UINT64_C(0x0a049d0ac8)
#endif
#ifndef Z502_FACE_DPAD_DETECTION_ADDR
#define Z502_FACE_DPAD_DETECTION_ADDR  UINT64_C(0x0a049d7eb8)
#endif
#ifndef Z502_FACE_DPAD_CURRENT_ADDR
#define Z502_FACE_DPAD_CURRENT_ADDR    UINT64_C(0x0a049cd994)
#endif
#ifndef Z502_FACE_DPAD_CURRENT_ID_ADDR
#define Z502_FACE_DPAD_CURRENT_ID_ADDR UINT64_C(0x0a049ce038)
#endif

extern uint64_t fx_z502_face_dpad_take(uint32_t *copy);
extern void fx_z502_face_dpad_on_switch(void *msg);

const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z63_display_scene_service = {0};
void fx_z63_display_scene_stop_all(void) {}
const FxZ63ModuleService fx_z502_imenu_row_service = {0};
void fx_z502_imenu_row_tick(void) {}
const FxZ63ModuleService fx_z502_gyro_service = {0};
void fx_z502_gyro_tick(void) {}
const FxZ63ModuleService fx_z502_shutter_count_service = {0};
const FxZ63ModuleService fx_z502_iso_double_service = {0};
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void) {}
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void) {}

enum {
    FAKE_TABLE_VA = 0x50000000u,
    FAKE_PARTS_VA = 0x51000000u,
    PART_CLASS_BYTES = 0x4ac8u,
    PART_STRIDE = 0x2e0u
};

static int g_master = 1;
static uint32_t g_af_route_word = 0x97f00001u;
static uint32_t g_sw_route_word = 0x97f00002u;
static uint8_t  g_screen = 1u;
static uint32_t g_dpad_allowed = 1u;
static uint32_t g_detection = 2u; /* People */
static uint32_t g_current_pair[2] = { 2u, 0u };
static int32_t  g_current_id = 0;
static uint64_t g_now_ms = 10000u;
static uint64_t g_table_ptr = FAKE_TABLE_VA;
static uint64_t g_parts_ptr = FAKE_PARTS_VA;
static uint8_t  g_table_buf[AF_COUNT_AT + 8u];
static uint8_t  g_parts_buf[2u * PART_CLASS_BYTES];
static uint32_t g_next_copy[0x1c0u / 4u];

int fx_z63_port_master_on(void) { return g_master; }
uint64_t fx_test_ticks(void) { return g_now_ms * 24000u; }

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (at == Z502_FACE_DPAD_SITE && bytes == 4u)
        return (const volatile uint8_t *)&g_af_route_word;
    if (at == Z502_ISO_DBL_SITE && bytes == 4u)
        return (const volatile uint8_t *)&g_sw_route_word;
    if (at == Z502_ISO_DBL_SCREEN && bytes == 1u)
        return &g_screen;
    if (at == Z502_FACE_DPAD_TABLE_ADDR && bytes == 8u)
        return (const volatile uint8_t *)&g_table_ptr;
    if (at == Z502_FACE_DPAD_PARTS_ADDR && bytes == 8u)
        return (const volatile uint8_t *)&g_parts_ptr;
    if (at == Z502_FACE_DPAD_DETECTION_ADDR && bytes == 4u)
        return (const volatile uint8_t *)&g_detection;
    if (at == Z502_FACE_DPAD_CURRENT_ADDR && bytes == 4u)
        return (const volatile uint8_t *)&g_current_pair[0];
    if (at == Z502_FACE_DPAD_CURRENT_ADDR + 4u && bytes == 4u)
        return (const volatile uint8_t *)&g_current_pair[1];
    if (at == Z502_FACE_DPAD_CURRENT_ID_ADDR && bytes == 4u)
        return (const volatile uint8_t *)&g_current_id;
    if (at == FAKE_TABLE_VA && bytes <= sizeof(g_table_buf))
        return g_table_buf;
    if (at >= FAKE_PARTS_VA && at + bytes <= FAKE_PARTS_VA + sizeof(g_parts_buf))
        return g_parts_buf + (at - FAKE_PARTS_VA);
    return 0;
}

uint64_t fx_test_face_dpad_take(uint32_t *copy) {
    if (copy) memcpy(copy, g_next_copy, sizeof(g_next_copy));
    return 1u;
}

uint32_t fx_test_face_dpad_allowed(uint32_t grp, uint32_t mask) {
    assert(grp == 0u && mask == 0x10u);
    return g_dpad_allowed;
}

static void put32(uint8_t *buf, uint32_t off, uint32_t val) { memcpy(buf + off, &val, 4u); }
static uint32_t get32(const uint8_t *buf, uint32_t off) { uint32_t v = 0u; memcpy(&v, buf + off, 4u); return v; }
static void put64(uint8_t *buf, uint32_t off, uint64_t val) { memcpy(buf + off, &val, 8u); }
static void put16(uint8_t *buf, uint32_t off, int16_t val) { memcpy(buf + off, &val, 2u); }

static void clear_subjects(void) {
    memset(g_table_buf, 0, sizeof(g_table_buf));
    memset(g_parts_buf, 0, sizeof(g_parts_buf));
    for (uint32_t i = 0u; i < AF_SUBJECTS; ++i) {
        memset(g_table_buf + i * AF_SUBJECT_BYTES + AF_S_PART, 0xff, 14u);
    }
}

static void set_subject(uint32_t slot, int32_t id, uint64_t birth, uint32_t role,
                        uint8_t blocked, int16_t cx, int16_t cy, uint32_t from_src) {
    uint8_t *e = g_table_buf + slot * AF_SUBJECT_BYTES;
    put32(e, AF_S_STATE, AF_VALID);
    put32(e, AF_S_ID, (uint32_t)id);
    put32(e, AF_S_ROLE, role);
    put32(e, AF_S_KIND, 1u);
    e[AF_S_BLOCKED] = blocked;
    put64(e, AF_S_BIRTH, birth);
    e[AF_S_PART + 0u] = (uint8_t)slot;

    uint8_t *p = g_parts_buf + slot * PART_STRIDE;
    put32(p, 0x2a0u, from_src);
    const uint32_t pos = (from_src == 1u) ? 0xd0u : (from_src == 2u) ? 0x260u : 0x234u;
    put16(p, pos, cx);
    put16(p, pos + 2u, cy);
}

static void setup_four_faces(void) {
    /* Diamond layout:
     *   id=0 (center: 300, 200) - currently chosen
     *   id=1 (right:  500, 210)
     *   id=2 (left:   100, 195)
     *   id=3 (above:  310,  70)
     *   id=4 (below:  295, 340) */
    clear_subjects();
    set_subject(0u, 0, 1001u, AF_ROLE_CHOSEN, 0u, 300, 200, 2u);
    set_subject(1u, 1, 1002u, 1u, 0u, 500, 210, 1u);
    set_subject(2u, 2, 1003u, 1u, 0u, 100, 195, 0u);
    set_subject(3u, 3, 1004u, 1u, 0u, 310,  70, 2u);
    set_subject(4u, 4, 1005u, 1u, 0u, 295, 340, 2u);
    g_current_id = 0;
    g_current_pair[1] = 0u;
}

static void make_auto_copy(uint32_t mode) {
    memset(g_next_copy, 0, sizeof(g_next_copy));
    g_next_copy[0x188u / 4u] = 2u; /* KIND_AF */
    g_next_copy[0x190u / 4u] = mode;
    if (mode == 4u) {
        g_next_copy[0x19cu / 4u] = UINT32_MAX;
        g_next_copy[0x19cu / 4u + 1u] = UINT32_MAX;
    }
}

static void run_af(uint32_t *out_copy) {
    assert(fx_z502_face_dpad_take(out_copy) == 1u);
}

static void send_switch(uint8_t *msg, uint32_t g0_down, uint32_t g0_up,
                        uint32_t g0_chg, uint32_t g0_prs) {
    memset(msg, 0, 0x188u);
    put32(msg, 0x08u, g0_down);
    put32(msg, 0x0cu, g0_up);
    put32(msg, 0x10u, g0_chg);
    put32(msg, 0x14u, g0_prs);
    fx_z502_face_dpad_on_switch(msg);
}

static FxResult call_slot(uint32_t op, FxPlatformOwner *owner, uint64_t token,
                          uint64_t *cookie, const FxServiceRequest *q, FxServiceReply *a) {
    FxNamedBinding b = { .name = PORT_FACE_DPAD_SERVICE, .bytes = 26u };
    return fx_z63_module_service_resource(0, op, &b, owner, token, cookie, q, a);
}

static PortFaceDpadStatus get_status(FxPlatformOwner *owner, uint64_t token, uint64_t *cookie) {
    FxServiceRequest q = { .arg = {0, 0, PORT_FACE_DPAD_STATUS} };
    FxServiceReply a = {0};
    assert(call_slot(FX_RESOURCE_CALL, owner, token, cookie, &q, &a) == FX_OK);
    assert(a.bytes == sizeof(PortFaceDpadStatus));
    PortFaceDpadStatus st;
    memcpy(&st, a.data, sizeof(st));
    return st;
}

int main(void) {
    FxPlatformOwner owner = {0};
    uint64_t cookie = 0u;
    const uint64_t tok = 0x5678u;
    uint32_t copy[0x1c0u / 4u];
    uint8_t msg[0x188u];

    assert(call_slot(FX_RESOURCE_ATTACH, &owner, tok, &cookie, 0, 0) == FX_OK);

    /* Unpatched AF route refuses enable. */
    g_af_route_word = Z502_FACE_DPAD_BEFORE;
    {
        PortFaceDpadSet req = {1u, 0u};
        FxServiceRequest q = { .arg = {0, 0, PORT_FACE_DPAD_SET}, .bytes = sizeof(req) };
        FxServiceReply a = {0};
        memcpy(q.data, &req, sizeof(req));
        assert(call_slot(FX_RESOURCE_CALL, &owner, tok, &cookie, &q, &a) == FX_CAPABILITY);
    }
    /* Unpatched switch route also refuses enable. */
    g_af_route_word = 0x97f00001u;
    g_sw_route_word = Z502_ISO_DBL_BEFORE;
    {
        PortFaceDpadSet req = {1u, 0u};
        FxServiceRequest q = { .arg = {0, 0, PORT_FACE_DPAD_SET}, .bytes = sizeof(req) };
        FxServiceReply a = {0};
        memcpy(q.data, &req, sizeof(req));
        assert(call_slot(FX_RESOURCE_CALL, &owner, tok, &cookie, &q, &a) == FX_CAPABILITY);
    }

    /* Disabled by default: passes D-pad untouched and does not touch AF copy. */
    g_sw_route_word = 0x97f00002u;
    setup_four_faces();
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 0u);
    send_switch(msg, FX_FACE_DPAD_G0_RIGHT, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT);
    assert(get32(msg, 0x08u) == FX_FACE_DPAD_G0_RIGHT);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT, 0u);

    /* Enable cleanly. */
    {
        PortFaceDpadSet req = {1u, 0u};
        FxServiceRequest q = { .arg = {0, 0, PORT_FACE_DPAD_SET}, .bytes = sizeof(req) };
        FxServiceReply a = {0};
        memcpy(q.data, &req, sizeof(req));
        assert(call_slot(FX_RESOURCE_CALL, &owner, tok, &cookie, &q, &a) == FX_OK);
    }

    /* Prime AF heartbeat with 5 faces in Auto-area AF. */
    g_now_ms += 30u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 0u);

    /* Press OK when NOT locked: passes straight through to stock Nikon! */
    send_switch(msg, FX_FACE_DPAD_G0_OK, 0u, FX_FACE_DPAD_G0_OK, FX_FACE_DPAD_G0_OK);
    assert(get32(msg, 0x08u) == FX_FACE_DPAD_G0_OK);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_OK, FX_FACE_DPAD_G0_OK, 0u);

    /* Press RIGHT: bit is swallowed on press, hold, and release; AF locks onto id=1 (right). */
    send_switch(msg, FX_FACE_DPAD_G0_RIGHT, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT);
    assert(get32(msg, 0x08u) == 0u && get32(msg, 0x10u) == 0u && get32(msg, 0x14u) == 0u);
    send_switch(msg, FX_FACE_DPAD_G0_RIGHT, 0u, 0u, 0u);
    assert(get32(msg, 0x08u) == 0u);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT, 0u);
    assert(get32(msg, 0x0cu) == 0u && get32(msg, 0x10u) == 0u);

    g_now_ms += 20u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 6u && copy[0x198u / 4u] == 1u);

    /* Next frame keeps lock sticky even without key press. */
    g_now_ms += 20u;
    make_auto_copy(1u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 6u && copy[0x198u / 4u] == 1u);

    /* From id=1 (500,210), press UP -> jumps to id=3 (310,70). */
    send_switch(msg, FX_FACE_DPAD_G0_UP, 0u, FX_FACE_DPAD_G0_UP, FX_FACE_DPAD_G0_UP);
    assert(get32(msg, 0x08u) == 0u);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_UP, FX_FACE_DPAD_G0_UP, 0u);
    g_now_ms += 20u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 6u && copy[0x198u / 4u] == 3u);

    /* From id=3 (310,70), press DOWN -> jumps to id=0 (300,200), nearer than id=4 (295,340). */
    send_switch(msg, FX_FACE_DPAD_G0_DOWN, 0u, FX_FACE_DPAD_G0_DOWN, FX_FACE_DPAD_G0_DOWN);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_DOWN, FX_FACE_DPAD_G0_DOWN, 0u);
    g_now_ms += 20u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 6u && copy[0x198u / 4u] == 0u);

    /* From id=0 (300,200), press LEFT -> jumps to id=2 (100,195). */
    send_switch(msg, FX_FACE_DPAD_G0_LEFT, 0u, FX_FACE_DPAD_G0_LEFT, FX_FACE_DPAD_G0_LEFT);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_LEFT, FX_FACE_DPAD_G0_LEFT, 0u);
    g_now_ms += 20u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 6u && copy[0x198u / 4u] == 2u);

    /* Press OK while locked: swallowed AND unlocks back to stock Auto-area AF! */
    send_switch(msg, FX_FACE_DPAD_G0_OK, 0u, FX_FACE_DPAD_G0_OK, FX_FACE_DPAD_G0_OK);
    assert(get32(msg, 0x08u) == 0u && get32(msg, 0x10u) == 0u);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_OK, FX_FACE_DPAD_G0_OK, 0u);
    g_now_ms += 20u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 0u);

    /* Lock onto id=1 again, then simulate brief occlusion (<=1200ms) -> recovers, then >1200ms -> unlocks. */
    send_switch(msg, FX_FACE_DPAD_G0_RIGHT, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT, 0u);
    g_now_ms += 20u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 6u && copy[0x198u / 4u] == 1u);

    /* Hide id=1 for 500ms (within grace): does not override while absent, keeps lock. */
    put32(g_table_buf + 1u * AF_SUBJECT_BYTES, AF_S_STATE, 0u);
    g_now_ms += 500u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 0u);
    assert(get_status(&owner, tok, &cookie).locked_id == 1);

    /* id=1 returns with same birth -> re-engages immediately. */
    put32(g_table_buf + 1u * AF_SUBJECT_BYTES, AF_S_STATE, AF_VALID);
    g_now_ms += 100u;
    make_auto_copy(0u);
    run_af(copy);
    assert(copy[0x190u / 4u] == 6u && copy[0x198u / 4u] == 1u);

    /* Hide id=1 for >1200ms -> automatically unlocks. */
    put32(g_table_buf + 1u * AF_SUBJECT_BYTES, AF_S_STATE, 0u);
    g_now_ms += 1300u;
    make_auto_copy(0u);
    run_af(copy);
    assert(get_status(&owner, tok, &cookie).locked_id == -1);

    /* Wide-area / Single-point AF (MODE_PLACE with real coordinates) -> auto-clears & passes D-pad untouched! */
    setup_four_faces();
    g_now_ms += 20u;
    memset(g_next_copy, 0, sizeof(g_next_copy));
    g_next_copy[0x188u / 4u] = 2u;
    g_next_copy[0x190u / 4u] = 4u; /* MODE_PLACE */
    g_next_copy[0x19cu / 4u] = 120u;
    g_next_copy[0x19cu / 4u + 1u] = 80u;
    run_af(copy);
    send_switch(msg, FX_FACE_DPAD_G0_RIGHT, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT);
    assert(get32(msg, 0x08u) == FX_FACE_DPAD_G0_RIGHT);
    send_switch(msg, 0u, FX_FACE_DPAD_G0_RIGHT, FX_FACE_DPAD_G0_RIGHT, 0u);

    /* Menu / non-shooting screen -> passes D-pad untouched even in Auto-area AF!
     * Also: if key is ALREADY held when entering shooting screen, do NOT intercept mid-hold
     * so its eventual release reaches the camera cleanly (no stuck key). */
    g_now_ms += 20u;
    make_auto_copy(0u);
    run_af(copy);
    g_screen = 0u;
    send_switch(msg, FX_FACE_DPAD_G0_LEFT, 0u, FX_FACE_DPAD_G0_LEFT, FX_FACE_DPAD_G0_LEFT);
    assert(get32(msg, 0x08u) == FX_FACE_DPAD_G0_LEFT);
    g_screen = 1u;
    /* Key still held with spurious repeat press bit -> must NOT be swallowed */
    send_switch(msg, FX_FACE_DPAD_G0_LEFT, 0u, 0u, FX_FACE_DPAD_G0_LEFT);
    assert(get32(msg, 0x08u) == FX_FACE_DPAD_G0_LEFT);
    /* Physical release must reach camera intact (g0_up preserved) */
    send_switch(msg, 0u, FX_FACE_DPAD_G0_LEFT, FX_FACE_DPAD_G0_LEFT, 0u);
    assert(get32(msg, 0x0cu) == FX_FACE_DPAD_G0_LEFT);

    /* Check status counters & restore. */
    PortFaceDpadStatus st = get_status(&owner, tok, &cookie);
    assert(st.abi == PORT_FACE_DPAD_VERSION && st.enabled == 1u);
    assert(st.switches == 5u && st.unlocks == 2u && st.locked_id == -1);

    {
        FxServiceRequest q = { .arg = {0, 0, PORT_FACE_DPAD_RESTORE} };
        FxServiceReply a = {0};
        assert(call_slot(FX_RESOURCE_CALL, &owner, tok, &cookie, &q, &a) == FX_OK);
    }
    st = get_status(&owner, tok, &cookie);
    assert(st.enabled == 0u && st.locked_id == -1);
    assert(call_slot(FX_RESOURCE_DETACH, &owner, tok, &cookie, 0, 0) == FX_OK);
    puts("z50ii_face_dpad_host PASS");
    return 0;
}
