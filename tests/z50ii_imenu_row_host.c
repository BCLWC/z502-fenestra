/* The third row of the photo i menu through the slot dispatcher, with a small model of the firmware's i menu. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#undef memset
#undef memcpy
#undef memmove
#include "../src/platform/z50ii_c103/z50ii_imenu_row.c"

const FxZ63ModuleService fx_z63_display_scene_service = {0};
void fx_z63_display_scene_stop_all(void) {}
const FxZ63ModuleService fx_z63_power_status_service = {0}, fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0}, fx_z63_orientation_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_highlight_service = {0}, fx_z502_wav_shutter_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0}, fx_z502_color_lut_service = {0};
const FxZ63ModuleService fx_z502_rec_beep_service = {0}, fx_z63_h265_rate_service = {0};
const FxZ63ModuleService fx_z502_raw_precapture_service = {0}, fx_z502_af_models_service = {0};
const FxZ63ModuleService fx_z502_gyro_service = {0};
void fx_z502_gyro_tick(void) {}
const FxZ63ModuleService fx_z502_shutter_count_service = {0};
const FxZ63ModuleService fx_z502_iso_double_service = {0};
const FxZ63ModuleService fx_z502_face_dpad_service = {0};
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void) {}
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void) {}
void fx_z502_wav_shutter_tick(void) {}
void fx_lut_live_tick(void) {}
void fx_z502_rec_beep_tick(void) {}
void fx_z502_h265_tick(void) {}
void fx_z502_raw_precapture_tick(void) {}
void fx_z502_af_models_tick(void) {}
static int master = 1;
int fx_z63_port_master_on(void) { return master; }
const uint32_t fx_z502_imenu_title = 4321u;

/* ---- the camera ---- */
#define P(x) ((uint64_t)(uintptr_t)&(x))
static uint32_t menu_state[2], cursor, surface_fixed, key_route, draw_route, layer_route, event_route, mode, event[98];
static uint8_t shooting = 1, movie;
static uint32_t live_page = 0x061c0005u, grid_page = 0x06680005u, strip_page = 0x06640005u;
static uint64_t pages[3], stack_at;
static struct { uint32_t size, room, count, none; uint64_t list; } stack;
static struct { uint32_t number, marked, source, text; } title = {500, 0, 2, 844}, cell[12];
static uint64_t title_entry[1], cell_entry[12][4], records[13][2], screen_of[2], widgets_at, surface[2] = {77, 88};
static uint32_t surface_kind = 1;
static uint64_t now = 24000000u;
static const struct { uint64_t at; const void *p; size_t n; } map[] = {
    {Z502_IMENU_STATE, menu_state, sizeof menu_state}, {Z502_IMENU_CURSOR, &cursor, 4}, {Z63_DS_SHOOTING_SCREEN, &shooting, 1},
    {Z502_IMENU_PAGE_STACK, &stack_at, 8}, {Z502_IMENU_WIDGETS, &widgets_at, 8}, {Z502_IMENU_SURFACE, surface, sizeof surface},
    {Z502_IMENU_SURFACE_FIXED, &surface_fixed, 4}, {Z502_IMENU_KEY_SITE, &key_route, 4}, {Z502_IMENU_DRAW_SITE, &draw_route, 4},
    {Z63_LAYER_SWITCH_SITE, &layer_route, 4}, {Z502_IMENU_EVENT_SITE, &event_route, 4}, {Z502_IMENU_MODE, &mode, 4},
    {Z502_IMENU_EVENT, event, sizeof event}, {Z502_IMENU_MOVIE, &movie, 1},
};
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t n)
{
    for (size_t i = 0; i < sizeof map / sizeof *map; ++i)
        if (at >= map[i].at && at + n <= map[i].at + map[i].n) return (const uint8_t *)map[i].p + (at - map[i].at);
    return at > 0x100000000u || at < 0x40000000u ? at < 4096u ? 0 : (const uint8_t *)(uintptr_t)at : 0;
}
uint64_t fx_test_ticks(void) { return now; }
static void wait_ms(uint32_t ms) { now += ms * 24000u; }

static uint32_t stock_keys, last_key, stock_draws;
static uint32_t stock_key(uint32_t state, uint32_t key, uint16_t *result)
{
    assert(!state && result);
    ++stock_keys; last_key = key; *result = 0x100;
    if (key == KEY_UP && cursor >= 6) cursor -= 6;
    if (key == KEY_DOWN && cursor < 6) cursor += 6;
    if (key == KEY_RIGHT) cursor = (cursor + 1) % 12;
    return 1;
}
static void stock_draw(void)
{
    ++stock_draws;
    for (uint32_t i = 0; i < 12; ++i) cell[i].marked = i == cursor;
    title.text = 844 + cursor;
}
static uint32_t stock_surface(void) { return surface_kind; }
static void *stock_widget(uint32_t number, uint64_t at)
{
    assert(at == (surface_kind == 4 && !surface_fixed ? P(surface[1]) : P(surface[0])) || at == surface[0] || at == surface[1]);
    return number == title.number ? (void *)&title : number >= 100 && number < 112 ? (void *)&cell[number - 100] : 0;
}
static void stock_mark(void *w, uint32_t on) { ((uint32_t *)w)[1] = on; }
static uint32_t stock_text(void *w, uint32_t source, uint32_t text) { assert(w == &title && source == 2); title.text = text; return 1; }
static uint32_t stock_events, got[4];
static void stock_event(uint32_t kind, uint32_t a, uint32_t b, uint32_t c)
{
    ++stock_events; got[0] = kind; got[1] = a; got[2] = b; got[3] = c;
}
uintptr_t fx_test_stock(uint64_t at)
{
    switch (at) {
    case Z502_IMENU_KEY_FN: return (uintptr_t)stock_key;
    case Z502_IMENU_DRAW_FN: return (uintptr_t)stock_draw;
    case Z502_IMENU_SURFACE_FN: return (uintptr_t)stock_surface;
    case Z502_IMENU_WIDGET_FN: return (uintptr_t)stock_widget;
    case Z502_IMENU_MARK_FN: return (uintptr_t)stock_mark;
    case Z502_IMENU_TEXT_FN: return (uintptr_t)stock_text;
    case Z502_IMENU_EVENT_FN: return (uintptr_t)stock_event;
    default: assert(0); return 0;
    }
}

/* ---- the layer: three buffers in turn ---- */
enum { FULL = 1024 * 768 };
static uint32_t W = 1024, H = 768;
static const RowPlace *at = &row_finder;
static uint8_t colour[3][FULL * 2], alpha[3][FULL], clean_c[FULL * 2], clean_a[FULL], blank_a[FULL];
static uint32_t front;
static int layer_ok = 1;
int fx_z502_imenu_layer(uint64_t unit, DsLayer *l)
{
    (void)unit;
    if (!layer_ok) return 0;
    *l = (DsLayer){colour[front], alpha[front], W * 2, W};
    return 1;
}
void ds_cam_cache(const DsLayer *l, const DsArea *a) { assert(l->colour && a->x + a->w <= W && a->y + a->h <= H); }
void ds_cam_barrier(void) {}
/* the real buffers have no cache: each access, of up to 16 bytes, costs 0.2 us */
static _Atomic uint32_t reads, writes;
void fx_test_screen(uint32_t read, uint32_t written) { atomic_fetch_add(&reads, (read + 15u) / 16u); atomic_fetch_add(&writes, (written + 15u) / 16u); }
static void put_row(const DsLayer *l, const RowScene *from, const RowScene *to) { row_change(l, &from, 1u, to); }
static void row_paint(const DsLayer *l, const RowScene *s) { put_row(l, 0, s); }
static void row_erase(const DsLayer *l, const RowScene *s) { put_row(l, s, 0); }
static void flip(int how)       /* 0: the next buffer as it was; 1: drawn anew; 2: a copy of the one before */
{
    const uint32_t before = front;
    front = (front + 1) % 3;
    if (how == 1) { memcpy(colour[front], clean_c, sizeof clean_c); memcpy(alpha[front], clean_a, sizeof clean_a); }
    if (how == 2) { memcpy(colour[front], colour[before], sizeof clean_c); memcpy(alpha[front], alpha[before], sizeof clean_a); }
    fx_z502_imenu_row_layer(Z63_DS_REAR);
}
static int clean(uint32_t b) { return !memcmp(colour[b], clean_c, sizeof clean_c) && !memcmp(alpha[b], clean_a, sizeof clean_a); }
static uint32_t dot(uint32_t x, uint32_t y) { return (at->y + y) * W + at->x + x; }
static int row_there(void) { return alpha[front][dot(9, 1)] == at->line_a && colour[front][dot(8, 1) * 2] == at->line_y; }
static int row_marked(void) { return alpha[front][dot(9, 5)] == 255; }
static void fill(uint32_t y0, uint32_t y1, uint32_t x0, uint32_t x1, uint8_t a)
{
    for (uint32_t y = y0; y < y1; ++y) memset(clean_a + y * W + x0, a, x1 - x0);
}
static void bright(uint32_t y, uint32_t v) { for (uint32_t x = at->x & ~1u; x < (uint32_t)at->x + at->w; ++x) clean_c[(y * W + x) * 2 - (x & 1)] = (uint8_t)v; }
static void restore(void) { for (uint32_t i = 0; i < 3; ++i) { memcpy(colour[i], clean_c, sizeof clean_c); memcpy(alpha[i], clean_a, sizeof clean_a); } }
/* the camera's picture of the menu, as measured on both screens */
static void screen(const RowPlace *p)
{
    at = p; W = p == &row_screen ? 720 : 1024; H = p == &row_screen ? 480 : 768;
    grid_page = p == &row_screen ? 0x061d0005u : 0x06680005u;
    surface_kind = p == &row_screen ? 1 : 4;
    memset(clean_c, 0, sizeof clean_c); memset(clean_a, 0, sizeof clean_a);
    for (uint32_t i = 0; i < W * H / 2; ++i) clean_c[i * 4 + 2] = clean_c[i * 4 + 3] = 128;
    if (p == &row_screen) {
        fill(280, 426, 0, 720, 128); fill(428, 476, 610, 712, 200); fill(236, 262, 215, 505, 255);
        for (uint32_t y = 280; y <= 424; y += 72) { bright(y, 209); bright(y + 1, 209); }
    } else { fill(552, 717, 224, 800, 128); bright(658, 211); }
    restore();
}

/* ---- the module ---- */
static FxResult dispatch(uint32_t op, uint64_t token, uint32_t sub, const void *data, uint32_t bytes, FxServiceReply *a)
{
    static uint64_t cookie;
    static FxServiceReply none;
    const FxNamedBinding b = {.bytes = 22u};
    FxServiceRequest q = {.arg = {0, 0, sub, 0}, .bytes = bytes};
    if (data) memcpy(q.data, data, bytes);
    return fx_z63_module_service_resource(0, op, &b, (FxPlatformOwner *)(uintptr_t)8, token, &cookie, &q, a ? a : &none);
}
static FxResult list(uint32_t n, uint32_t active, uint32_t from, uint32_t count)
{
    FxImenuRowList v = {.total = (uint16_t)n, .offset = (uint16_t)from, .count = (uint16_t)count, .active = (uint16_t)active, .label = "LUT"};
    for (uint32_t i = 0; i < count && i < 16; ++i) snprintf(v.name[i], sizeof v.name[i], from + i ? "Item %u" : "Off", from + i);
    return dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_LIST, &v, sizeof v, 0);
}
static FxImenuRowReply ask_for(uint32_t is_active, uint32_t is_busy)
{
    FxServiceReply a;
    FxImenuRowReply r;
    const FxImenuRowAsk v = {(uint16_t)is_active, (uint16_t)is_busy};
    assert(dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_ASK, &v, sizeof v, &a) == FX_OK && a.bytes == sizeof r);
    memcpy(&r, a.data, sizeof r);
    return r;
}
static uint32_t key(uint32_t k)     /* 0: the firmware got it, else what the row said */
{
    uint16_t result = 0;
    const uint32_t before = stock_keys;
    assert(fx_z502_imenu_key(0, k, &result) == 1);
    if (result & 0x100) fx_z502_imenu_draw();
    fx_z502_imenu_row_tick();
    return stock_keys != before ? 0 : result;
}
static void open_menu(void) { menu_state[0] = 0; menu_state[1] = 0x59; stack.count = 2; cursor = 0; fx_z502_imenu_draw(); flip(1); }
static void close_menu(void) { stack.count = 1; }

/* The camera's own keys: what is pressed now, all three words. 1: the firmware saw the Picture Control button in it */
static uint32_t raw[3];
static uint32_t press(uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t to[3] = {a, b, c}, seen = stock_events;
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t changed = to[i] ^ raw[i], word[5] = {to[i], raw[i], changed, changed & to[i], changed & raw[i]};
        memcpy(event + 2 + 5 * i, word, sizeof word);
        raw[i] = to[i];
    }
    fx_z502_imenu_event(11, a, b, c);
    assert(stock_events == seen + 1 && got[0] == 11 && got[1] == a && got[3] == c && (got[2] | 0x800u) == (b | 0x800u));
    assert(event[2] == a && event[12] == c && (event[7] | 0x800u) == (b | 0x800u) && event[7] == got[2]);
    uint32_t any = got[2];
    for (uint32_t i = 7; i < 12; ++i) any |= event[i];
    return any >> 11 & 1u;
}
static FxResult button_use(uint32_t use) { return dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_BUTTON, &use, sizeof use, 0); }
static uint32_t chosen(uint32_t active)         /* 99: nothing */
{
    const FxImenuRowReply r = ask_for(active, 0);
    return r.flags & FX_IMENU_ROW_CHOSEN ? r.item : 99u;
}
static void blank_screen(void)                  /* the shooting screen has nothing at the place of the row */
{
    memset(clean_a, 0, sizeof clean_a);
    restore();
}

/* The Picture Control button on the shooting screen */
static void run_button(const RowPlace *p)
{
    screen(p); blank_screen(); close_menu(); front = 0; mode = 0;
    menu_state[0] = 3; menu_state[1] = 0xf3;
    assert(dispatch(FX_RESOURCE_ATTACH, 5, 0, 0, 0, 0) == FX_OK && list(4, 2, 0, 4) == FX_OK);
    /* not asked for: the firmware gets all of it, press and release */
    assert(press(0x200, 0x800, 0) && press(0x200, 0, 0) && chosen(2) == 99);
    assert(button_use(2) == FX_BOUNDS && dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_BUTTON, &mode, 3, 0) == FX_ARGUMENT);
    event_route = Z502_IMENU_EVENT_STOCK; assert(button_use(1) == FX_CAPABILITY); event_route = 0x97000000u;
    assert(press(0, 0x800, 0) && press(0, 0, 0) && button_use(1) == FX_OK);

    /* a press: the next item when it is let go, its name for a moment, and other keys as they are */
    assert(!press(0x200, 0x4800, 9)); assert(got[2] == 0x4000 && event[7] == 0x4000 && event[10] == 0x4000);
    fx_z502_imenu_row_tick(); assert(chosen(2) == 99 && !row_there());
    assert(!press(0x200, 0x4000, 9) && !event[9] && !event[11] && chosen(2) == 99);
    fx_z502_imenu_row_tick(); assert(row_there() && !row_marked() && !strcmp(shown.name, "Item 3"));
    wait_ms(SETTLE_MS); assert(chosen(2) == 3 && chosen(3) == 99);
    for (int i = 0; i < 9; ++i) { flip(i % 3); assert(row_there()); }
    wait_ms(POP_MS); fx_z502_imenu_row_tick(); assert(!row_there() && clean(0) && clean(1) && clean(2) && !atomic_load(&painted));
    assert(!press(0, 0, 0));

    /* quickly one after the other: only the last, past the end to "Off" */
    for (int i = 0; i < 2; ++i) { assert(!press(0, 0x800, 0)); wait_ms(60); assert(!press(0, 0, 0)); wait_ms(60); assert(chosen(3) == 99); }
    wait_ms(100); assert(chosen(3) == 1); assert(chosen(1) == 99);

    /* held: off while it is still down, once, and nothing when it is let go; the same again: back */
    for (int i = 0; i < 2; ++i) {
        const uint32_t was = i ? 0 : 1;
        assert(!press(0, 0x800, 0)); wait_ms(HOLD_MS - 10); fx_z502_imenu_row_tick(); assert(chosen(was) == 99);
        wait_ms(20); fx_z502_imenu_row_tick(); assert(chosen(was) == 1 - was);
        wait_ms(2000); fx_z502_imenu_row_tick(); assert(chosen(1 - was) == 99);
        assert(!press(0, 0, 0)); wait_ms(400); assert(chosen(1 - was) == 99);
    }
    /* with another key pressed and let go in between */
    assert(!press(0, 0x800, 0) && !press(0x4000, 0x800, 0) && got[1] == 0x4000 && !press(0, 0x800, 0) && !press(0, 0, 0));
    wait_ms(200); assert(chosen(1) == 2 && chosen(2) == 99);

    /* not while the shutter button is down, and not half: half is still framing */
    assert(!press(0xc0, 0x800, 0) && !press(0xc0, 0, 0)); wait_ms(700); fx_z502_imenu_row_tick(); assert(chosen(2) == 99);
    assert(!press(0x80, 0x800, 0) && !press(0x80, 0, 0) && !press(0, 0, 0)); wait_ms(200); assert(chosen(2) == 3 && chosen(3) == 99);

    /* everywhere else it is the camera's: the screen is off or a menu has the keys, video, a page above, the switch */
    mode = 4; assert(press(0, 0x800, 0)); mode = 0; assert(press(0, 0, 0));        /* and so is its release */
    shooting = 0; assert(press(0, 0x800, 0) && press(0, 0, 0)); shooting = 1;
    movie = 1; assert(press(0, 0x800, 0) && press(0, 0, 0)); movie = 0;
    stack.count = 2; assert(press(0, 0x800, 0) && press(0, 0, 0)); stack.count = 1;
    master = 0; assert(press(0, 0x800, 0) && press(0, 0, 0)); master = 1;
    stack_at = 0x50000000u; assert(press(0, 0x800, 0) && press(0, 0, 0)); stack_at = P(stack);
    wait_ms(700); fx_z502_imenu_row_tick(); assert(chosen(3) == 99);
    /* an event that is not the one in memory is left alone */
    { const uint32_t n = stock_events; press(0, 0, 0); event[7] = 1; fx_z502_imenu_event(11, 0, 0x800, 0); assert(stock_events == n + 2 && got[2] == 0x800 && atomic_load(&button) == UP); }
    /* it went down as ours: the camera does not see the release either, whatever has happened in between */
    assert(!press(0, 0x800, 0)); mode = 4; shooting = 0; assert(!press(0, 0, 0)); mode = 0; shooting = 1;
    wait_ms(200); assert(chosen(3) == 0 && chosen(0) == 99);
    assert(!press(0, 0x800, 0) && button_use(0) == FX_OK && !press(0, 0, 0)); wait_ms(200); assert(chosen(0) == 1);
    assert(press(0, 0x800, 0) && press(0, 0, 0) && button_use(1) == FX_OK);

    /* the i menu is opened while the name is shown: its own row there, and nothing on the shooting screen afterwards */
    assert(!press(0, 0x800, 0) && !press(0, 0, 0)); fx_z502_imenu_row_tick(); assert(row_there());
    stack.count = 2; fx_z502_imenu_row_tick(); assert(!row_there());
    stack.count = 1; wait_ms(POP_MS); fx_z502_imenu_row_tick(); assert(!row_there() && clean(0) && clean(1) && clean(2));

    /* nothing to choose from; the end while it is down */
    assert(list(1, 0, 0, 1) == FX_OK && press(0, 0x800, 0) && press(0, 0, 0));
    assert(list(3, 0, 0, 3) == FX_OK && !press(0, 0x800, 0));
    assert(dispatch(FX_RESOURCE_DETACH, 5, 0, 0, 0, 0) == FX_OK && !press(0, 0, 0) && press(0, 0x800, 0) && press(0, 0, 0));
    fx_z502_imenu_row_tick(); assert(!row_there() && !atomic_load(&painted));
}

static void camera(void)
{
    pages[0] = P(live_page); pages[1] = P(grid_page); pages[2] = P(strip_page);
    stack.size = 8; stack.room = 32; stack.count = 1; stack.list = P(pages); stack_at = P(stack);
    title_entry[0] = P(title.number); records[0][0] = P(title_entry);
    for (uint32_t i = 0; i < 12; ++i) { cell[i].number = 100 + i; cell_entry[i][1] = P(cell[i].number); records[i + 1][0] = P(cell_entry[i]); }
    screen_of[1] = P(records); widgets_at = P(screen_of);
    key_route = draw_route = event_route = 0x97000000u; layer_route = 0x17000000u;
}

static void run(void)
{
    const uint32_t before = atomic_load(&steps);
    close_menu(); cursor = 0;
    /* without a module everything is the firmware's */
    open_menu();
    assert(!key(KEY_UP) && cell[0].marked && !row_there() && clean(front));

    /* the Port's branch is missing at one of the places: say so, do nothing */
    assert(dispatch(FX_RESOURCE_ATTACH, 5, 0, 0, 0, 0) == FX_OK);
    key_route = Z502_IMENU_KEY_STOCK; assert(list(3, 0, 0, 3) == FX_CAPABILITY); key_route = 0x97000000u;
    draw_route = Z502_IMENU_DRAW_STOCK; assert(list(3, 0, 0, 3) == FX_CAPABILITY); draw_route = 0x97000000u;
    layer_route = Z63_LAYER_SWITCH_STOCK; assert(list(3, 0, 0, 3) == FX_CAPABILITY); layer_route = 0x17000000u;

    /* lists that are not right */
    assert(list(0, 0, 0, 0) == FX_BOUNDS && list(65, 0, 0, 16) == FX_BOUNDS && list(3, 3, 0, 3) == FX_BOUNDS);
    assert(list(3, 0, 0, 4) == FX_BOUNDS && list(20, 0, 16, 4) == FX_STATE && list(20, 0, 0, 17) == FX_BOUNDS);
    FxImenuRowList bad = {.total = 1, .count = 1, .label = "LUT", .name = {"a\x81"}};
    assert(dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_LIST, &bad, sizeof bad, 0) == FX_ARGUMENT);
    memset(bad.name[0], 'x', 32); assert(dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_LIST, &bad, sizeof bad, 0) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_LIST, &bad, sizeof bad - 1u, 0) == FX_ARGUMENT);
    assert(dispatch(FX_RESOURCE_CALL, 5, 9, 0, 0, 0) == FX_ARGUMENT);
    FxImenuRowAsk early = {0, 0};
    assert(dispatch(FX_RESOURCE_CALL, 5, FX_IMENU_ROW_ASK, &early, sizeof early, 0) == FX_STATE);

    /* a list in two parts; the row appears when it is complete */
    assert(list(20, 0, 0, 16) == FX_OK); fx_z502_imenu_row_tick(); assert(!row_there());
    assert(list(20, 0, 16, 4) == FX_OK); fx_z502_imenu_row_tick(); assert(row_there() && !row_marked());

    /* Up from the first row; the cell and the title change and come back */
    assert(!key(KEY_DOWN) && cursor == 6 && !key(KEY_UP) && cursor == 0 && !row_marked());
    assert(key(KEY_UP) == 0x101 && row_marked() && !cell[0].marked && title.text == 4321u);
    assert(key(KEY_UP) == 0x100 && row_marked());
    FxImenuRowReply r = ask_for(0, 0);
    assert(r.flags == (FX_IMENU_ROW_ENTERED | FX_IMENU_ROW_FOCUS));
    assert(ask_for(0, 0).flags == FX_IMENU_ROW_FOCUS);

    /* the last of several quick steps, when they have ended */
    assert(key(KEY_RIGHT) == 0x101 && key(SUB_RIGHT) == 0x101 && key(DIAL_FIRST + 1u) == 0x101 && cursor == 0);
    wait_ms(120); assert(ask_for(0, 0).flags == FX_IMENU_ROW_FOCUS);
    wait_ms(40); r = ask_for(0, 0); assert(r.flags & FX_IMENU_ROW_CHOSEN && r.item == 3 && r.steps == before + 3);
    /* dots only when it takes longer, and the name does not move */
    fx_z502_imenu_row_tick(); assert(!strcmp(shown.name, "Item 3") && !shown.busy);
    wait_ms(390); assert(!(ask_for(3, 1).flags & FX_IMENU_ROW_CHOSEN)); fx_z502_imenu_row_tick(); assert(!shown.busy);
    wait_ms(20); ask_for(3, 1); fx_z502_imenu_row_tick(); assert(shown.busy && !strcmp(shown.name, "Item 3"));
    assert(!(ask_for(3, 0).flags & FX_IMENU_ROW_CHOSEN));
    fx_z502_imenu_row_tick(); assert(!strcmp(shown.name, "Item 3") && !shown.busy);
    /* round the ends */
    for (uint32_t i = 0; i < 4; ++i) assert(key(KEY_LEFT) == 0x101);
    assert(!strcmp(shown.name, "Item 19"));
    /* a key that comes while the module is busy with the one before stays wanted */
    wait_ms(400); r = ask_for(3, 0); assert(r.item == 19);
    assert(key(KEY_RIGHT) == 0x101); ask_for(19, 1); fx_z502_imenu_row_tick(); assert(!strncmp(shown.name, "Off", 3));
    wait_ms(400); r = ask_for(19, 0); assert(r.flags & FX_IMENU_ROW_CHOSEN && r.item == 0);
    /* it could not be done: back to what is in use */
    ask_for(19, 0); fx_z502_imenu_row_tick(); assert(!strcmp(shown.name, "Item 19"));
    /* OK: off, and on again, at once */
    assert(key(KEY_OK) == 0x101); r = ask_for(19, 0); assert(r.flags & FX_IMENU_ROW_CHOSEN && r.item == 0); ask_for(0, 0);
    assert(key(KEY_OK) == 0x101); r = ask_for(0, 0); assert(r.flags & FX_IMENU_ROW_CHOSEN && r.item == 19); ask_for(19, 0);

    /* Down gives the cells back, and what was chosen is told at once */
    assert(key(KEY_LEFT) == 0x101 && key(KEY_DOWN) == 0x101 && !row_marked() && cell[0].marked && title.text == 844u && cursor == 0);
    r = ask_for(19, 0); assert(r.flags == FX_IMENU_ROW_CHOSEN && r.item == 18); ask_for(18, 0);

    /* any other key is the firmware's, also on the row */
    key(KEY_UP); assert(!key(0x14) && last_key == 0x14 && !key(0) && !key(0x59) && !key(0x47) && !key(0x4c));

    /* buffers in turn, drawn anew, as they were, or copied from one with an older picture; nothing is left at the end */
    for (int i = 0; i < 40; ++i) { if (i % 5 == 0) key(i % 2 ? KEY_LEFT : KEY_RIGHT); flip(i % 3); assert(row_there()); }
    stack.count = 3; flip(0); assert(!row_there() && !atomic_load(&painted) && clean(0) && clean(1) && clean(2));
    stack.count = 2; flip(0); assert(row_there());
    close_menu(); fx_z502_imenu_row_tick(); assert(clean(0) && clean(1) && clean(2) && !atomic_load(&focus));

    /* other menus, playback, unknown memory: no row, no key */
    open_menu(); assert(row_there());
    menu_state[1] = 0xb3; assert(!key(KEY_UP)); flip(0); assert(!row_there()); menu_state[1] = 0x59;
    shooting = 0; assert(!key(KEY_UP)); shooting = 1;
    stack_at = 0x50000000u; assert(!key(KEY_UP)); stack_at = P(stack);
    stack.size = 16; assert(!key(KEY_UP)); stack.size = 8;
    master = 0; assert(!key(KEY_UP)); master = 1;
    cursor = 7; assert(!key(KEY_UP) && cursor == 1 && !atomic_load(&focus));
    widgets_at = 0; assert(key(KEY_UP) == 0x101); widgets_at = P(screen_of); key(KEY_DOWN);

    /* the same menu in another place, as for a turned camera: no row there, and Up stays the camera's */
    open_menu(); assert(row_there());
    key(KEY_UP); assert(atomic_load(&focus));
    memcpy(alpha[(front + 1) % 3], blank_a, sizeof blank_a);
    flip(0); assert(!row_there() && !atomic_load(&painted));
    fx_z502_imenu_row_tick(); assert(!atomic_load(&focus) && !key(KEY_UP) && !atomic_load(&focus));
    memcpy(alpha[front], clean_a, sizeof clean_a);
    fx_z502_imenu_row_tick(); assert(row_there());

    /* the camera's own marks on that place stay, before and after */
    flip(1);
    close_menu(); fx_z502_imenu_row_tick();
    for (uint32_t b = 0; b < 3; ++b) memset(&alpha[b][dot(100, 20)], 0x77, 40);
    open_menu(); flip(0);
    alpha[front][dot(100, 30)] = 0x66;        /* drawn later, over the row */
    close_menu(); fx_z502_imenu_row_tick();
    assert(alpha[front][dot(100, 20)] == 0x77 && alpha[front][dot(100, 30)] == 0x66);

    /* the lock is taken: the display task leaves, the next tick does it */
    open_menu(); key(KEY_UP); assert(try_lock());
    memcpy(alpha[front], clean_a, sizeof clean_a); memcpy(colour[front], clean_c, sizeof clean_c);
    fx_z502_imenu_row_layer(Z63_DS_REAR); assert(!row_there() && list(3, 0, 0, 3) == FX_BUSY); unlock();
    fx_z502_imenu_row_tick(); assert(row_there());

    /* a shorter list, one item, and the end */
    assert(list(1, 0, 0, 1) == FX_OK); fx_z502_imenu_row_tick();
    assert(!strcmp(shown.name, "Off") && key(KEY_RIGHT) == 0x101 && key(KEY_OK) == 0x101 && !(ask_for(0, 0).flags & FX_IMENU_ROW_CHOSEN));
    assert(try_lock()); assert(dispatch(FX_RESOURCE_DETACH, 5, 0, 0, 0, 0) == FX_OK); unlock();
    assert(!key(KEY_RIGHT) && !row_there() && !atomic_load(&painted) && !atomic_load(&total));

    /* every character, the longest name, both looks: what is drawn is taken away again */
    for (uint32_t c = 0x20; c < 0x7f; ++c) for (uint32_t f = 0; f < 2; ++f) {
        RowScene s = {.shown = 1, .focus = (uint8_t)f, .label = "LUT"};
        memset(s.name, (int)c, 31);
        memcpy(colour[0], clean_c, sizeof clean_c); memcpy(alpha[0], clean_a, sizeof clean_a);
        const DsLayer l = {colour[0], alpha[0], W * 2, W};
        row_paint(&l, &s); assert(!clean(0)); row_erase(&l, &s); assert(clean(0));
        /* from one picture to another: the same as erase and paint, and back */
        RowScene t = s;
        t.busy = 1; t.focus = !f; memcpy(t.name, "Velvia", 7);
        put_row(&l, 0, &s); put_row(&l, &s, &t);
        memcpy(colour[1], clean_c, sizeof clean_c); memcpy(alpha[1], clean_a, sizeof clean_a);
        const DsLayer m = {colour[1], alpha[1], W * 2, W};
        row_paint(&m, &t);
        assert(!memcmp(colour[0], colour[1], sizeof clean_c) && !memcmp(alpha[0], alpha[1], sizeof clean_a));
        put_row(&l, &t, &s); put_row(&l, &s, 0); assert(clean(0));
    }
}
/* The buffer on the screen is never without the row while the menu is open: looked at from another thread, as the
 * display does it. */
#include <pthread.h>
static _Atomic int watching;
static _Atomic uint32_t blanks, looks;
static void *watcher(void *none)
{
    while (atomic_load(&watching)) {
        for (uint32_t x = 4; x < (uint32_t)at->w - 4u; x += 7) if (!((volatile uint8_t *)alpha[front])[dot(x, 5)]) atomic_fetch_add(&blanks, 1u);
        atomic_fetch_add(&looks, 1u);
    }
    return none;
}
static void no_flicker(const RowPlace *p)
{
    pthread_t t;
    screen(p); open_menu();
    assert(dispatch(FX_RESOURCE_ATTACH, 5, 0, 0, 0, 0) == FX_OK && list(20, 1, 0, 16) == FX_OK && list(20, 1, 16, 4) == FX_OK);
    fx_z502_imenu_row_tick(); assert(row_there());
    key(KEY_UP);
    atomic_store(&watching, 1); assert(!pthread_create(&t, 0, watcher, 0));
    for (int i = 0; i < 300 || atomic_load(&looks) < 300u; ++i) {
        fx_z502_imenu_row_layer(Z63_DS_REAR);       /* the same buffer again */
        if (i % 3 == 0) key(i % 2 ? KEY_LEFT : KEY_RIGHT);
        fx_z502_imenu_row_tick();
    }
    atomic_store(&watching, 0); pthread_join(t, 0);
    assert(!atomic_load(&blanks));
    close_menu(); fx_z502_imenu_row_tick(); assert(clean(0) && clean(1) && clean(2));
    assert(dispatch(FX_RESOURCE_DETACH, 5, 0, 0, 0, 0) == FX_OK);
}

/* the camera goes over to its other screen while the row is there: the old buffers are left alone */
static void change(const RowPlace *from, const RowPlace *to)
{
    screen(from); open_menu();
    assert(dispatch(FX_RESOURCE_ATTACH, 5, 0, 0, 0, 0) == FX_OK && list(3, 1, 0, 3) == FX_OK);
    fx_z502_imenu_row_tick(); assert(row_there());
    screen(to); flip(0); assert(row_there());
    for (int i = 0; i < 9; ++i) { flip(i % 3); assert(row_there()); }
    close_menu(); fx_z502_imenu_row_tick(); assert(clean(0) && clean(1) && clean(2) && !atomic_load(&painted));
    screen(from); open_menu(); assert(row_there());
    screen(to); close_menu(); flip(0); assert(clean(0) && clean(1) && clean(2) && !atomic_load(&painted));
    assert(dispatch(FX_RESOURCE_DETACH, 5, 0, 0, 0, 0) == FX_OK);
}

/* on the rear screen: the menu half drawn, or something else with a line at one of the places */
static void not_the_menu(void)
{
    screen(&row_screen);
    const DsLayer l = {colour[0], alpha[0], W * 2, W};
    assert(row_menu_here(&l));
    static const uint32_t line[] = {280, 352, 424}, gap[] = {278, 426};
    for (uint32_t i = 0; i < 3; ++i) {
        alpha[0][line[i] * W + 704] = 0; assert(!row_menu_here(&l)); restore();
        colour[0][(line[i] * W + 320) * 2] = 20; assert(!row_menu_here(&l)); restore();
    }
    for (uint32_t i = 0; i < 2; ++i) { alpha[0][gap[i] * W + 160] = 90; assert(!row_menu_here(&l)); restore(); }
    const DsLayer other = {colour[0], alpha[0], 1280, 640};
    assert(!row_menu_here(&other));
}

/* What a drawing costs, whatever has to be told apart. Pixel by pixel it held up live view until that stopped. */
static void quick(const RowPlace *p)
{
    screen(p); front = 0;
    const DsLayer l = {colour[0], alpha[0], W * 2, W};
    const uint32_t row = p->w * p->h / 16u;         /* alpha; the colour is twice that */
    RowScene s[4];
    memset(s, 0, sizeof s);
    for (uint32_t i = 0; i < 4; ++i) {
        s[i] = (RowScene){.shown = 1, .focus = i & 1u, .label = "LUT"};
        snprintf(s[i].name, sizeof s[i].name, "Filter %u", i);
    }
    const RowScene *const was[ROW_OLD] = {s, s + 1, s + 2};
    reads = writes = 0u; row_change(&l, was, ROW_OLD, s + 3);
    assert(reads == row && writes == 3u * row);                     /* just drawn by the camera */
    reads = writes = 0u; row_change(&l, was, ROW_OLD, s + 3);
    assert(reads == 3u * row && !writes && row_there());
    reads = writes = 0u; put_row(&l, s + 3, s);
    assert(reads == 3u * row && writes <= 3u * row);
    /* the camera has copied pieces of earlier pictures: one pass takes all of them */
    for (uint32_t i = 0; i < 3; ++i) {
        const DsLayer m = {colour[1], alpha[1], W * 2, W};
        restore(); row_paint(&m, s + 3);
        row_paint(&l, s + i); row_change(&l, was, ROW_OLD, s + 3);
        assert(!memcmp(colour[0], colour[1], sizeof colour[0]) && !memcmp(alpha[0], alpha[1], sizeof alpha[0]));
        reads = writes = 0u; put_row(&l, s + 3, 0); assert(clean(0) && reads <= 3u * row && writes <= 3u * row);
        reads = writes = 0u; put_row(&l, s + 3, 0); assert(reads == row && !writes);
    }
    /* a pixel of the camera's in the middle of ours stays, and all beside it is drawn */
    restore(); alpha[0][dot(100, 30)] = 77u; colour[0][dot(100, 30) * 2] = 99u;
    row_paint(&l, s + 3); row_change(&l, was, ROW_OLD, s + 1); put_row(&l, s + 3, s + 1);
    assert(alpha[0][dot(100, 30)] == 77u && colour[0][dot(100, 30) * 2] == 99u && alpha[0][dot(98, 30)] && alpha[0][dot(102, 30)]);
    put_row(&l, s + 1, 0);
    assert(alpha[0][dot(100, 30)] == 77u); alpha[0][dot(100, 30)] = 0u; colour[0][dot(100, 30) * 2] = 0u; assert(clean(0));
    restore();
}

int main(void)
{
    camera();
    screen(&row_finder); run();
    screen(&row_screen); run();
    change(&row_finder, &row_screen); change(&row_screen, &row_finder);
    no_flicker(&row_finder); no_flicker(&row_screen);
    run_button(&row_finder); run_button(&row_screen);
    not_the_menu();
    quick(&row_finder); quick(&row_screen);
    puts("i menu row: OK");
    return 0;
}
