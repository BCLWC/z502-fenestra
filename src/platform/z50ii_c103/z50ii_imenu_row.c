/* camera.imenu.row v1 on Nikon Z50II C1.03.
 *
 * Tasks: the firmware's application task (keys, and its drawing of the i menu), its display task (a layer buffer is
 * shown), the Port's worker (tick) and the module's (call). The first never waits, the second at most a
 * few milliseconds. Whoever finds the lock taken leaves the picture to the next tick. Without a list, and in every other menu, all calls go straight to the firmware.
 *
 * The Picture Control button works on the same items if the module asks for it, on the shooting screen of photos only:
 * a press is the next item, a long one is item 0 and back. The row then shows for a moment what is chosen. */
#include "fenestra_platform.h"
#include "fenestra_services.h"
#include "fenestra_memory.h"
#include "firmware.h"
#include "services.h"
#include "port_imenu_row.h"
#include "z50ii_imenu_row.h"
#include "boot_report.h"
#include <stdatomic.h>

/* DOTS_MS: a choice that is done sooner is not called busy */
enum { BUFFERS = 6u, SETTLE_MS = 150u, DOTS_MS = 400u, OLD = 2u, SPINS = 200000u, WAIT_MS = 4u /* one drawing */ };
enum { KEY_RIGHT = 2u, KEY_LEFT, KEY_UP, KEY_DOWN, KEY_UP_RIGHT, KEY_UP_LEFT, KEY_DOWN_RIGHT, KEY_DOWN_LEFT,
       KEY_OK = 0x1cu, SUB_RIGHT = 0x36u, SUB_LEFT, SUB_UP, SUB_DOWN, DIAL_FIRST = 0x48u, DIAL_LAST = 0x4bu };
/* The Picture Control button in the second word of keys, and the shutter button (pressed fully, all three of them) in the
 * first. A word of an event: now, before, changed, pressed, released. */
enum { KEY_PICTURE = 0x800u, KEYS_RELEASE = 0x54u, EVENT_WORDS = 5u, EVENT_FIRST = 2u, EVENT_SECOND = 7u,
       HOLD_MS = 600u, POP_MS = 1800u };
enum { UP, DOWN, DONE };                        /* DONE: down, and nothing more happens until it is up */
/* what the firmware's own key functions give back: draw again; and pass the key on, for its sound */
enum { DRAW = 0x100u, DRAW_AND_KEY = 0x101u, COLUMNS = 6u, CELLS = 12u };

/* ---- state ---- */
static char names[FX_IMENU_ROW_MAX][FX_IMENU_ROW_NAME], label[FX_IMENU_ROW_LABEL];      /* under the lock */
static uint32_t loading_list;                                                           /* items so far, under the lock */
static _Atomic uint32_t lock, total, item, last_on, focus, busy, entered, wanted, steps;
static _Atomic uint64_t stepped, busy_since;        /* ticks: the last change of the item; 0: not busy */
static _Atomic uint32_t button_used, button;        /* the module wants the button; UP, DOWN or DONE */
static _Atomic uint64_t button_at, popped;          /* ticks: when it went down; when it last chose something, 0: never */

static struct { DsLayer layer; RowScene scene; } buffers[BUFFERS];      /* where the row is, all under the lock */
static RowScene shown, old[OLD];
static uint32_t old_at;
static _Atomic uint32_t painted, again;

static int try_lock(void) { return !atomic_exchange_explicit(&lock, 1u, memory_order_acquire); }
/* The display task: without the row the picture that is shown next would lack it, which is seen as a flicker. */
static int wait_lock(void)
{
    const uint64_t from = fw_ticks(), most = fw_rate() / 1000u * WAIT_MS;
    for (uint32_t i = 0u; i < SPINS; ++i) {
        if (!atomic_load_explicit(&lock, memory_order_relaxed) && try_lock()) return 1;
        if (fw_ticks() - from > most) break;
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
    return 0;
}
static void unlock(void) { atomic_store_explicit(&lock, 0u, memory_order_release); }

/* the pages that lie on each other, 0: not known. *page: the one on top */
static uint32_t pages_here(uint32_t *page)
{
    *page = 0u;
    const uint64_t stack = FW_AT(uint64_t, Z502_IMENU_PAGE_STACK);
    const volatile uint8_t *p = fw_view(stack, 24u);
    if (!p) return 0;
    const uint32_t size = *(const volatile uint32_t *)(const volatile void *)p;
    const uint32_t count = *(const volatile uint32_t *)(const volatile void *)(p + 4u + 4u);
    const uint64_t list = *(const volatile uint64_t *)(const volatile void *)(p + 16u);
    if (size != 8u || !count || count > 32u) return 0;
    p = fw_view(list + (count - 1u) * 8u, 8u);
    if (!p) return 0;
    p = fw_view(*(const volatile uint64_t *)(const volatile void *)p, 4u);
    if (!p) return 0;
    *page = *(const volatile uint32_t *)(const volatile void *)p >> 16;
    return count;
}
/* The two rows of the photo i menu are on the screen, with nothing above them. */
static int grid_here(uint32_t *page)
{
    *page = 0u;
    if (FW_AT(uint32_t, Z502_IMENU_STATE) != 0u || FW_AT(uint32_t, Z502_IMENU_STATE + 4u) != Z502_IMENU_SCREEN ||
        FW_AT(uint8_t, Z63_DS_SHOOTING_SCREEN) != 1u) return 0;
    return pages_here(page) && (*page == Z502_IMENU_PAGE || *page == Z502_IMENU_PAGE_LCD);      /* in the viewfinder, on the rear screen */
}
/* The shooting screen of photos, without a menu or anything else above it. Not while the screen is off. */
static int live_here(void)
{
    uint32_t page;
    return FW_AT(uint32_t, Z502_IMENU_MODE) == 0u && FW_AT(uint8_t, Z502_IMENU_MOVIE) == 0u &&
           FW_AT(uint8_t, Z63_DS_SHOOTING_SCREEN) == 1u && pages_here(&page) == 1u;
}
static int popping(void)
{
    const uint64_t at = atomic_load(&popped);
    return at && (fw_ticks() - at) * 1000u / fw_rate() < POP_MS;
}
static int grid_open(void)
{
    uint32_t page;
    const int open = grid_here(&page);
    fx_z502_boot_report_screen(FW_AT(uint32_t, Z502_IMENU_STATE), FW_AT(uint32_t, Z502_IMENU_STATE + 4u),
                               FW_AT(uint8_t, Z63_DS_SHOOTING_SCREEN), page << 1 | (uint32_t)open);
    return open;
}

/* ---- picture ---- */
static void copy_text(char *to, uint32_t room, const char *from)
{
    uint32_t n = 0u;
    while (n + 1u < room && from[n]) { to[n] = from[n]; ++n; }
    memset(to + n, 0, room - n);
}
/* 1: in the i menu */
static int scene_now(RowScene *s)
{
    memset(s, 0, sizeof *s);
    const uint32_t n = atomic_load(&total), i = atomic_load(&item);
    if (!n || i >= n) return 0;
    const int grid = grid_open();
    if (!grid && !(popping() && live_here())) return 0;
    s->shown = 1u;
    s->focus = atomic_load(&focus) ? 1u : 0u;
    copy_text(s->label, sizeof s->label, label);
    copy_text(s->name, sizeof s->name, names[i]);
    const uint64_t since = atomic_load(&busy_since);
    s->busy = atomic_load(&busy) && since && (fw_ticks() - since) * 1000u / fw_rate() >= DOTS_MS ? 1u : 0u;
    return grid;
}
/* the camera may have copied a buffer that still had an earlier picture of the row */
static void redraw(const DsLayer *l, const RowScene *from, const RowScene *to)
{
    const RowScene *was[ROW_OLD] = {from};
    _Static_assert(OLD + 1u == ROW_OLD, "all of them");
    for (uint32_t i = 0u; i < OLD; ++i) was[i + 1u] = &old[i];
    row_change(l, was, ROW_OLD, to);
}
/* now: the layer in use, if it is known. Buffers of the other screen are left alone: the memory may be its by now. */
static void clear_all(const DsLayer *now)
{
    for (uint32_t i = 0u; i < BUFFERS; ++i) {
        if (!buffers[i].scene.shown) continue;
        if (!now || now->alpha_stride == buffers[i].layer.alpha_stride) redraw(&buffers[i].layer, &buffers[i].scene, 0);
        buffers[i].scene.shown = 0u;
    }
    atomic_store(&painted, 0u);
}
/* under the lock. finished: the camera has just drawn this buffer */
static void refresh(uint64_t unit, int finished)
{
    RowScene s;
    DsLayer l;
    const int grid = scene_now(&s);
    const int known = (s.shown || atomic_load(&painted)) && fx_z502_imenu_layer(unit, &l);
    if (s.shown) {
        if (!known) return;
        if (grid && !row_menu_here(&l)) memset(&s, 0, sizeof s);
    }
    if (memcmp(&s, &shown, sizeof s)) {
        if (shown.shown) { old[old_at] = shown; old_at = (old_at + 1u) % OLD; }
        shown = s;
    }
    if (!s.shown) { clear_all(known ? &l : 0); return; }
    for (uint32_t i = 0u; i < BUFFERS; ++i)         /* the camera went over to its other screen */
        if (buffers[i].layer.alpha_stride != l.alpha_stride) buffers[i].scene.shown = 0u;
    uint32_t at = BUFFERS;
    for (uint32_t i = 0u; i < BUFFERS; ++i) {
        if (buffers[i].scene.shown && buffers[i].layer.colour == l.colour && buffers[i].layer.alpha == l.alpha) { at = i; break; }
        if (!buffers[i].scene.shown && at == BUFFERS) at = i;
    }
    if (at == BUFFERS) { clear_all(&l); at = 0u; }
    if (!finished && buffers[at].scene.shown && !memcmp(&buffers[at].scene, &s, sizeof s)) return;
    /* what was there becomes what is wanted, pixel by pixel, also where the camera has copied an earlier picture */
    redraw(&l, buffers[at].scene.shown ? &buffers[at].scene : 0, &s);
    buffers[at].layer = l;
    buffers[at].scene = s;
    atomic_store(&painted, 1u);
}
void fx_z502_imenu_row_layer(uint64_t unit)
{
    if (!atomic_load(&total) && !atomic_load(&painted)) return;
    const uint64_t from = fx_z502_boot_report_now();
    if (wait_lock()) { refresh(unit, 1); unlock(); }
    else atomic_store(&again, 1u);
    fx_z502_boot_report_span(SPAN_LAYER, from);
}
static void button_held(void);
void fx_z502_imenu_row_tick(void)
{
    button_held();
    if (!atomic_load(&total) && !atomic_load(&painted)) return;
    const uint64_t from = fx_z502_boot_report_now();
    if (try_lock()) {
        refresh(0u, atomic_exchange(&again, 0u) != 0u);
        unlock();
    }
    fx_z502_boot_report_span(SPAN_TICK, from);
    if (atomic_load(&focus) && (!grid_open() || !atomic_load(&painted))) atomic_store(&focus, 0u);
}

/* ---- keys ---- */
static void step(int32_t by)
{
    const uint32_t n = atomic_load(&total);
    if (n < 2u) return;
    const uint32_t i = atomic_load(&item);
    atomic_store(&item, (uint32_t)((int32_t)(i < n ? i : 0u) + by + (int32_t)n) % n);
    atomic_store(&stepped, fw_ticks());
    atomic_store(&wanted, 1u);
}
static void toggle(void)
{
    const uint32_t n = atomic_load(&total), i = atomic_load(&item), on = atomic_load(&last_on);
    if (n < 2u) return;
    if (i) atomic_store(&last_on, i);
    atomic_store(&item, i ? 0u : on && on < n ? on : 1u);
    atomic_store(&stepped, 0u);                     /* at once */
    atomic_store(&wanted, 1u);
}
/* 0: not for the row */
static uint32_t row_key(uint32_t key)
{
    if (!atomic_load(&focus)) {
        if ((key != KEY_UP && key != SUB_UP) || FW_AT(uint32_t, Z502_IMENU_CURSOR) >= COLUMNS || !atomic_load(&painted)) return 0u;
        atomic_store(&focus, 1u);
        atomic_store(&entered, 1u);
        return DRAW_AND_KEY;
    }
    switch (key) {
    case KEY_DOWN: case SUB_DOWN:
        atomic_store(&focus, 0u);
        return DRAW_AND_KEY;
    case KEY_UP: case SUB_UP:
        return DRAW;                                /* the top: nothing, and no sound */
    case KEY_RIGHT: case KEY_UP_RIGHT: case KEY_DOWN_RIGHT: case SUB_RIGHT:
        step(1);
        break;
    case KEY_LEFT: case KEY_UP_LEFT: case KEY_DOWN_LEFT: case SUB_LEFT:
        step(-1);
        break;
    case KEY_OK:
        toggle();
        break;
    default:
        if (key < DIAL_FIRST || key > DIAL_LAST) return 0u;     /* i, shutter button, MENU ... */
        step(key & 1u ? 1 : -1);
        break;
    }
    atomic_fetch_add(&steps, 1u);
    return DRAW_AND_KEY;
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
#define STOCK(at, ...) ((__VA_ARGS__)(uintptr_t)(at))
#else
uintptr_t fx_test_stock(uint64_t at);
#define STOCK(at, ...) ((__VA_ARGS__)fx_test_stock(at))
#endif
/* In place of the firmware's call: look the key up in the table of this menu and do it. 1: done, *result says what is next. */
uint32_t fx_z502_imenu_key(uint32_t state, uint32_t key, uint16_t *result);
uint32_t fx_z502_imenu_key(uint32_t state, uint32_t key, uint16_t *result)
{
    if (!state && result && atomic_load(&total) && fx_z63_port_master_on() && grid_open()) {
        const uint32_t next = row_key(key);
        if (next) fx_z502_boot_report_span(SPAN_KEY, fx_z502_boot_report_now());
        if (next) { *result = (uint16_t)next; return 1u; }
    }
    return STOCK(Z502_IMENU_KEY_FN, uint32_t (*)(uint32_t, uint32_t, uint16_t *))(state, key, result);
}

/* ---- the Picture Control button ---- */
static void chosen_by_button(void)
{
    if (atomic_load(&total) < 2u) return;           /* the list has gone while the button was down */
    atomic_fetch_add(&steps, 1u);
    atomic_store(&popped, fw_ticks());
}
/* the Port's worker: held long enough, and it does not have to be let go for it */
static void button_held(void)
{
    uint32_t is = DOWN;
    if (atomic_load(&button) != DOWN || (fw_ticks() - atomic_load(&button_at)) * 1000u / fw_rate() < HOLD_MS) return;
    if (!atomic_compare_exchange_strong(&button, &is, DONE)) return;
    toggle();
    chosen_by_button();
}
/* In place of the firmware's first call with a new event of the keys, the words of what is pressed now in a, b and c.
 * Each event is put together anew and what was pressed before is kept elsewhere, so the button is taken out right here,
 * before anything of the firmware's looks at it: from its press to its release, all or nothing. */
void fx_z502_imenu_event(uint32_t kind, uint32_t a, uint32_t b, uint32_t c);
void fx_z502_imenu_event(uint32_t kind, uint32_t a, uint32_t b, uint32_t c)
{
    volatile uint32_t *const e = (volatile uint32_t *)(uintptr_t)&FW_AT(uint32_t, Z502_IMENU_EVENT);
    if (e[EVENT_FIRST] == a && e[EVENT_SECOND] == b) {
        if (atomic_load(&button) == UP && b & KEY_PICTURE && e[EVENT_SECOND + 3u] & KEY_PICTURE &&
            atomic_load(&button_used) && atomic_load(&total) > 1u && fx_z63_port_master_on() && live_here()) {
            atomic_store(&button_at, fw_ticks());
            atomic_store(&button, a & KEYS_RELEASE ? DONE : DOWN);      /* not while pictures are being taken */
        }
        if (atomic_load(&button) != UP) {
            if (!(b & KEY_PICTURE) && atomic_exchange(&button, UP) == DOWN) {
                step(1);
                chosen_by_button();
            }
            for (uint32_t i = 0u; i < EVENT_WORDS; ++i) e[EVENT_SECOND + i] &= ~(uint32_t)KEY_PICTURE;
            b &= ~(uint32_t)KEY_PICTURE;
        }
    }
    STOCK(Z502_IMENU_EVENT_FN, void (*)(uint32_t, uint32_t, uint32_t, uint32_t))(kind, a, b, c);
}

/* a widget of the running screen from its record, whose first word is the number */
static void *widget(uint64_t record)
{
    const volatile uint8_t *p = fw_view(record, 4u);
    if (!p) return 0;
    const uint32_t number = *(const volatile uint32_t *)(const volatile void *)p;
    const int second = !FW_AT(uint32_t, Z502_IMENU_SURFACE_FIXED) &&
                       STOCK(Z502_IMENU_SURFACE_FN, uint32_t (*)(void))() == 4u;
    const uint64_t at = FW_AT(uint64_t, second ? Z502_IMENU_SURFACE + 8u : Z502_IMENU_SURFACE);
    return at ? STOCK(Z502_IMENU_WIDGET_FN, void *(*)(uint32_t, uint64_t))(number, at) : 0;
}
static uint64_t pointer(uint64_t at)
{
    const volatile uint8_t *p = at & 7u ? 0 : fw_view(at, 8u);
    return p ? *(const volatile uint64_t *)(const volatile void *)p : 0u;
}
/* After the firmware's own drawing, in the same task and under the same conditions: while the user is on the third row
 * no cell is marked and the title is the row's. The firmware puts both back the next time it draws without us. */
void fx_z502_imenu_draw(void);
void fx_z502_imenu_draw(void)
{
    STOCK(Z502_IMENU_DRAW_FN, void (*)(void))();
    if (!atomic_load(&focus) || !atomic_load(&total) || !grid_open()) return;
    const uint32_t cell = FW_AT(uint32_t, Z502_IMENU_CURSOR);
    if (cell >= CELLS) return;
    const uint64_t screen = pointer(FW_AT(uint64_t, Z502_IMENU_WIDGETS) + 8u);
    const uint64_t of_cell = screen ? pointer(screen + (cell + 1u) * 16u) : 0u;
    void *w = of_cell ? widget(pointer(of_cell + 8u)) : 0;
    if (w) STOCK(Z502_IMENU_MARK_FN, void (*)(void *, uint32_t))(w, 0u);
    const uint64_t first = screen ? pointer(screen) : 0u;
    w = first ? widget(pointer(first)) : 0;
    if (w) STOCK(Z502_IMENU_TEXT_FN, uint32_t (*)(void *, uint32_t, uint32_t))(w, 2u, fx_z502_imenu_title);
}

/* ---- service ---- */
static void forget(void)
{
    atomic_store(&total, 0u);
    fx_z502_boot_report_row(ROW_ITEMS, 0u);
    atomic_store(&focus, 0u);
    atomic_store(&busy, 0u);
    atomic_store(&wanted, 0u);
    atomic_store(&entered, 0u);
    atomic_store(&button_used, 0u);                 /* if it is down, its release is still ours */
    atomic_store(&popped, 0u);
    if (!try_lock()) return;                        /* the next tick takes the picture away */
    loading_list = 0u;
    refresh(0u, 0);
    unlock();
}
static int printable(const char *t, uint32_t room)
{
    for (uint32_t i = 0u; i < room; ++i) {
        if (!t[i]) return 1;
        if (t[i] < 0x20 || t[i] > 0x7e) return 0;
    }
    return 0;
}
static FxResult take_list(const FxServiceRequest *q)
{
    FxImenuRowList v;
    if (q->bytes != sizeof v) return FX_ARGUMENT;
    memcpy(&v, q->data, sizeof v);
    if (!v.total || v.total > FX_IMENU_ROW_MAX || v.active >= v.total || !v.count || v.count > FX_IMENU_ROW_CHUNK ||
        v.offset >= v.total || v.count > v.total - v.offset) return FX_BOUNDS;
    if (!printable(v.label, sizeof v.label)) return FX_ARGUMENT;
    for (uint32_t i = 0u; i < v.count; ++i) if (!printable(v.name[i], FX_IMENU_ROW_NAME)) return FX_ARGUMENT;
    if (!try_lock()) return FX_BUSY;
    FxResult r = FX_OK;
    if (!v.offset) loading_list = 0u;               /* the row stays as it is until the list is complete */
    if (v.offset != loading_list) r = FX_STATE;
    else {
        memcpy(label, v.label, sizeof label);
        memcpy(names[v.offset], v.name, v.count * FX_IMENU_ROW_NAME);
        loading_list += v.count;
        if (loading_list == v.total) {
            loading_list = 0u;
            atomic_store(&wanted, 0u);              /* it meant the items before */
            atomic_store(&last_on, 0u);
            atomic_store(&item, v.active);
            if (v.active) atomic_store(&last_on, v.active);
            atomic_store(&busy, 0u);
            atomic_store(&total, v.total);
            fx_z502_boot_report_row(ROW_ITEMS, v.total);
        }
    }
    unlock();
    return r;
}
static FxResult ask(const FxServiceRequest *q, FxServiceReply *a)
{
    FxImenuRowAsk v;
    FxImenuRowReply out = {0};
    if (q->bytes != sizeof v) return FX_ARGUMENT;
    memcpy(&v, q->data, sizeof v);
    const uint32_t n = atomic_load(&total);
    if (!n) return FX_STATE;
    if (v.active >= n || v.busy > 1u) return FX_BOUNDS;
    if (atomic_exchange(&entered, 0u)) out.flags |= FX_IMENU_ROW_ENTERED;
    if (atomic_load(&focus)) out.flags |= FX_IMENU_ROW_FOCUS;
    if (atomic_load(&wanted)) {
        const uint64_t at = atomic_load(&stepped);
        if (!at || !(out.flags & FX_IMENU_ROW_FOCUS || popping()) || (fw_ticks() - at) * 1000u / fw_rate() >= SETTLE_MS) {
            atomic_store(&wanted, 0u);              /* first: a key from now on is asked for again */
            const uint32_t i = atomic_load(&item);
            if (i < n) { out.flags |= FX_IMENU_ROW_CHOSEN; out.item = (uint16_t)i; }
        }
    } else {
        /* a key in between has set `wanted` and keeps its item */
        uint32_t i = atomic_load(&item);
        if (i != v.active) (void)atomic_compare_exchange_strong(&item, &i, v.active);
        if (v.active) atomic_store(&last_on, v.active);
    }
    const uint32_t is_busy = v.busy || (out.flags & FX_IMENU_ROW_CHOSEN && out.item != v.active) ? 1u : 0u;
    if (!is_busy) atomic_store(&busy_since, 0u);
    else if (!atomic_load(&busy)) atomic_store(&busy_since, fw_ticks());
    atomic_store(&busy, is_busy);
    out.steps = atomic_load(&steps);
    memcpy(a->data, &out, sizeof out);
    a->bytes = sizeof out;
    return FX_OK;
}
static FxResult use_button(const FxServiceRequest *q)
{
    FxImenuRowButton v;
    if (q->bytes != sizeof v) return FX_ARGUMENT;
    memcpy(&v, q->data, sizeof v);
    if (v.use > 1u) return FX_BOUNDS;
    if (fw_route(Z502_IMENU_EVENT_SITE, Z502_IMENU_EVENT_STOCK) != FW_ROUTE_READY) return FX_CAPABILITY;
    atomic_store(&button_used, v.use);
    return FX_OK;
}
static FxResult call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a)
{
    (void)owner;
    if (fw_route(Z502_IMENU_KEY_SITE, Z502_IMENU_KEY_STOCK) != FW_ROUTE_READY ||
        fw_route(Z502_IMENU_DRAW_SITE, Z502_IMENU_DRAW_STOCK) != FW_ROUTE_READY ||
        fw_route(Z63_LAYER_SWITCH_SITE, Z63_LAYER_SWITCH_STOCK) != FW_ROUTE_READY) return FX_CAPABILITY;
    if (op == FX_IMENU_ROW_LIST) return take_list(q);
    if (op == FX_IMENU_ROW_ASK) { fx_z502_boot_report_asked(); return ask(q, a); }
    if (op == FX_IMENU_ROW_BUTTON) return use_button(q);
    if (op != FX_IMENU_ROW_HIDE || q->bytes) return FX_ARGUMENT;
    forget();
    return FX_OK;
}
const FxZ63ModuleService fx_z502_imenu_row_service = {.call = call, .stop = forget};
