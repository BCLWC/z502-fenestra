/* See z50ii_lut_pair.h, and core/lut_pair.h for what the two cores do.
 *
 * The photo tasks of the camera run on the first processor. The helper is one more task, made on the second one with a
 * priority below every task that the camera has at that time, and below 40, the last one that was ever seen. It sleeps in
 * the kernel until a photo sets its event flag. The Port sends no interrupts to other cores by itself. The task and its
 * memory stay until the camera is switched off. */
#include "z50ii_lut_pair.h"
#include "lut_pair.h"
#include "color_lut.h"
#include "firmware.h"
#include "fenestra_memory.h"
#include <stdatomic.h>
#if defined(__aarch64__) && defined(FX_FREESTANDING)
#include "../common/port_state.h"
#include "../common/port_card_dma.h"
#include "fenestra_worker_wait.h"
#include "boot_report.h"
extern int fx_card_port_card_mounted(void);
#endif

/* BLOCKS, as in boot_report.c: +0x18 state and priority, +0x20 the block of the task's processor. */
enum { BLOCK = 0x78u, TASKS = 309u, PROCESSOR = 2u, PRIORITY_MIN = 42u, PRIORITY_MAX = 255u, LINE = 256u, HEAD = 3u };
enum { NOT_YET, STARTING, READY, NO_MEMORY, NO_TASK, NO_EVENT, NO_PRIORITY };
static _Atomic uint32_t state, core;
static uint32_t lowest, priority, native_error;

#if defined(__aarch64__) && defined(FX_FREESTANDING)
static FxPortTaskScope scope;
static FxWorkerWait nap;
static LutPairRoom *made;
extern void fx_z502_menu_mark_dirty(FxPortState *s);

uint32_t fx_lut_pair_core(void) { uint64_t v; __asm__ volatile("mrs %0, mpidr_el1" : "=r"(v)); return (uint32_t)v; }
void fx_lut_pair_pause(void) { for (uint32_t i = 0u; i < 32u; ++i) __asm__ volatile("yield"); }
void fx_lut_pair_wake(void) { fx_worker_wait_signal(&nap); }

/* Asks the MMU of this core. Write-back in every cache, and shared with all the cores: then they see the same, and the
 * instructions for atomics work between them. Large pieces of DMA memory are mapped in blocks of 2 MiB. */
uint64_t fx_lut_pair_shared(const void *at, uint64_t bytes)
{
    if (!bytes) return 0u;
    const uint64_t begin = (uint64_t)(uintptr_t)at & ~UINT64_C(4095), end = ((uint64_t)(uintptr_t)at + bytes - 1u) & ~UINT64_C(4095);
    const uint64_t step = bytes > UINT64_C(0x400000) ? UINT64_C(0x200000) : 4096u;
    uint64_t sum = 1469598103934665603u;
    for (uint64_t p = begin;; p = end - p > step ? p + step : end) {
        uint64_t par, daif;
        __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1w, %2; isb; mrs %0, par_el1; msr daif, %1"
                         : "=&r"(par), "=&r"(daif) : "r"(p) : "memory");
        if ((par & 1u) || par >> 56 != 0xffu || (par >> 7 & 3u) != 3u) return 0u;
        sum = (sum ^ (par & UINT64_C(0xfffffffff000))) * 1099511628211u;
        if (p == end) return sum ? sum : 1u;
    }
}

static void helper(void *unused)
{
    (void)unused;
    atomic_store(&core, fx_lut_pair_core() & 255u);
    for (;;) {
        uint32_t expired;
        const uint64_t ticket = fx_worker_wait_ticket(&nap);
        fx_lut_pair_help();
        /* the event is made by the first step, so a photo may use this task only after one that worked */
        const uint32_t first = atomic_load(&state) == STARTING;
        if (fx_worker_wait_step(&nap, ticket, first ? 1u : UINT32_MAX, &expired) == FX_OK) {
            if (first) { fx_lut_pair_ready(made); atomic_store(&state, READY); }
            continue;
        }
        fx_lut_pair_ready(0);
        atomic_store(&state, NO_EVENT);
        for (;;) (void)fx_port_task_delay_ticks(1000u);
    }
}
static uint32_t start(void)
{
    if (fx_worker_wait_init(&nap, fx_port_platform(), 1u) != FX_OK) return NO_EVENT;
    void *raw = fx_color_lut_take((uint32_t)sizeof(LutPairRoom) + 64u);
    if (!raw) { memset(&nap, 0, sizeof nap); return NO_MEMORY; }
    made = (LutPairRoom *)(((uintptr_t)raw + 63u) & ~(uintptr_t)63u);
    memset(made->stack, 0xa5, sizeof made->stack);
    atomic_store(&state, STARTING);
    if (fx_port_task_start_ex(&scope, helper, 0, made->stack, sizeof made->stack, priority, PROCESSOR, UINT32_MAX) == FX_OK) return STARTING;
    native_error = scope.native_error;
    if (scope.id < 1) { fx_color_lut_give(raw); made = 0; }     /* else there is a task that has this stack */
    return NO_TASK;
}
static uint32_t stack_left(void)
{
    uint32_t n = 0u;
    while (made && n < sizeof made->stack && made->stack[n] == 0xa5u) ++n;
    return n;
}
static void show_again(void) { FxPortState *s = fx_port_state(); if (s) fx_z502_menu_mark_dirty(s); }
#else
uint32_t fx_test_pair_start(uint32_t priority);
static uint32_t start(void) { return fx_test_pair_start(priority); }
static uint32_t stack_left(void) { return 0u; }
static void show_again(void) {}
#endif

/* Below the last one of the camera's own. The kernel shows one less than what a task is made with. */
static uint32_t find_priority(void)
{
    uint32_t last = 0u, seen = 0u;
    const volatile uint8_t *mark = fw_view(Z502_TASKS_BLOCKS + 0x20u, 8u);
    if (!mark || *(const volatile uint64_t *)(const volatile void *)mark != Z502_TASKS_MARK) return 0u;
    for (uint32_t i = 0u; i < TASKS; ++i) {
        const volatile uint8_t *t = fw_view(Z502_TASKS_BLOCKS + (uint64_t)i * BLOCK, BLOCK);
        if (!t || !*(const volatile uint64_t *)(const volatile void *)(t + 0x20u)) continue;
        const uint32_t shown = t[0x1au];
        ++seen;
        if (shown > last) last = shown;
    }
    lowest = last;
    if (!seen || last + 2u > PRIORITY_MAX) return 0u;
    return last + 2u > PRIORITY_MIN ? last + 2u : PRIORITY_MIN;
}

/* ---- the setting ---- */
static const char MAGIC[8] = "FXDUAL1";
void fx_z502_lut_pair_pack(uint32_t mode, uint8_t to[FX_Z502_LUT_PAIR_SETTING])
{
    const uint32_t v[2] = {mode, ~mode ^ 0x4c55544cu};
    memcpy(to, MAGIC, sizeof MAGIC);
    memcpy(to + sizeof MAGIC, v, sizeof v);
}
uint32_t fx_z502_lut_pair_unpack(const uint8_t *from, uint32_t bytes)
{
    uint8_t good[FX_Z502_LUT_PAIR_SETTING];
    for (uint32_t m = LUT_PAIR_ON; bytes == sizeof good && m < LUT_PAIR_MODES; ++m) {
        fx_z502_lut_pair_pack(m, good);
        if (!memcmp(from, good, sizeof good)) return m;
    }
    return LUT_PAIR_OFF;
}
/* What the next start begins with. After a wrong piece that is one core, whatever the row says until then. */
static uint32_t wanted(void) { return fx_lut_pair_broken() ? LUT_PAIR_OFF : fx_lut_pair_mode(); }

#if defined(__aarch64__) && defined(FX_FREESTANDING)
enum { STILL_US = 700000u, QUIET_MS = 1000u, AGAIN_US = 20000000u, SETTLED_S = 8u };
static char *path_to(char path[32], const char *name)
{
    static const char folder[] = "A:\\FENESTRA\\";
    memcpy(path, folder, sizeof folder);
    path[0] = fx_port_active_drive();
    uint32_t n = sizeof folder - 1u;
    while (*name) path[n++] = *name++;
    path[n] = 0;
    return path;
}
static uint32_t load(void)
{
    char path[32];
    uint8_t raw[32];
    uint32_t bytes = 0u;
    const int32_t fd = fx_port_card_open(path_to(path, "DUALCORE.CFG"), 0u, 0u);
    if (fd < 0) return LUT_PAIR_OFF;
    const uint32_t r = fx_port_card_read_bounced(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn), fd, raw, sizeof raw, &bytes);
    (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
    return r ? LUT_PAIR_OFF : fx_z502_lut_pair_unpack(raw, bytes);
}
static int store(uint32_t to)
{
    char new[32], path[32];
    uint8_t raw[FX_Z502_LUT_PAIR_SETTING];
    uint32_t done = 0u;
    fx_z502_lut_pair_pack(to, raw);
    (void)fx_port_card_unlink(path_to(new, "DUALCORE.NEW"));
    const int32_t fd = fx_port_card_open(new, 0x101u, 0u);
    if (fd < 0) return 0;
    const uint32_t w = fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn), fd, raw, sizeof raw, &done, 0);
    const uint32_t c = FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
    if (w || c || done != sizeof raw) return 0;
    (void)fx_port_card_unlink(path_to(path, "DUALCORE.CFG"));
    return !fx_port_card_rename(new, path);
}
/* Reads it once, and writes it when the row has been left alone for a moment and no photo is on its way to the card. */
static uint32_t known, on_card;
static void setting(void)
{
    static uint32_t seen, since, failed;
    const uint32_t us = fx_color_lut_us(), photo = fx_z502_photo_ms();
    if (!fx_card_port_card_mounted()) return;
    if (!known) {
        known = 1u;
        on_card = load();
        if (!fx_lut_pair_mode()) fx_lut_pair_mode_set(on_card);
        seen = wanted();
        since = us;
        return;
    }
    const uint32_t now = wanted();
    if (now != seen) { seen = now; since = us; failed = 0u; }
    if (now == on_card || us - since < (failed ? AGAIN_US : STILL_US) || (photo && photo < QUIET_MS)) return;
    since = us;
    if (store(now)) on_card = now; else failed = 1u;
}
/* The camera is being switched off, and the row may have been pressed just now. */
void fx_z502_lut_pair_flush(void)
{
    const uint32_t now = wanted();
    if (known && now != on_card && fx_card_port_card_mounted() && store(now)) on_card = now;
}
/* All tasks of the camera have to be there before one is made that is to come after them. */
static int early(void)
{
    static uint32_t from, over;
    const FxPortState *s = fx_port_state();
    const uint32_t us = fx_color_lut_us();
    if (over) return 0;
    if (!from) from = us ? us : 1u;
    over = s && atomic_load_explicit(&s->boot_settled, memory_order_acquire) && us - from >= SETTLED_S * 1000000u;
    return !over;
}
#else
static void setting(void) { (void)wanted; }
static int early(void) { return 0; }
#endif

void fx_z502_lut_pair_tick(void)
{
    static uint32_t shown;
    setting();
    if (!early() && fx_lut_pair_mode() && atomic_load(&state) == NOT_YET) {
        priority = find_priority();
        const uint32_t now = priority ? start() : NO_PRIORITY;
        if (now != STARTING) atomic_store(&state, now);
    }
    const uint32_t now = atomic_load(&state) | (uint32_t)fx_lut_pair_broken() << 8;
    if (now != shown) { shown = now; show_again(); }
    fx_z502_power_tick();
}

/* ---- the row in the menu ----
 * The same in every language: the font of the camera has no sign for "core", and none for some others that would be needed. */
void fx_z502_lut_pair_off(void) { fx_lut_pair_mode_set(LUT_PAIR_OFF); }
void fx_z502_lut_pair_next(void) { fx_lut_pair_mode_set((fx_lut_pair_mode() + 1u) % LUT_PAIR_MODES); }
const uint16_t *fx_z502_lut_pair_label(void)
{
    static const uint16_t *const text[6] = {u"Dual Core: Off", u"Dual Core: On", u"Dual Core: Check",
                                            u"Dual Core: Starting", u"Dual Core: One core", u"Dual Core: Error, off"};
    const uint32_t with = fx_lut_pair_mode(), now = atomic_load(&state);
    return text[!with ? 0u : fx_lut_pair_broken() ? 5u : now < READY ? 3u : now > READY ? 4u : with];
}

/* ---- FENESTRA\DUAL_nnn.TXT ---- */
typedef struct { char *to; uint32_t used, room; } Text;
static void put(Text *t, const char *s) { while (*s && t->used < t->room) t->to[t->used++] = *s++; }
static void number(Text *t, const char *name, uint32_t v)
{
    char d[11];
    uint32_t n = sizeof d - 1u;
    d[n] = 0;
    do d[--n] = (char)('0' + v % 10u); while (v /= 10u);
    put(t, name); put(t, d + n);
}
uint32_t fx_z502_lut_pair_text(uint32_t line, char *to, uint32_t room)
{
    static const char *const states[] = {"not made yet", "starting", "ready", "no memory", "no task", "no event", "no priority"};
    static const char *const modes[] = {"off", "on", "check"};
    static const char *const whys[LUT_PAIR_WHYS] = {"", "no helper", "stopped after a wrong piece", "helper is late", "memory is not shared", "helper never came"};
    Text t = {to, 0u, room};
    LutPairCount n;
    const uint32_t end = fx_lut_pair_entries(&n), first = end > LUT_PAIR_KEPT ? end - LUT_PAIR_KEPT : 0u;
    if (line == 0u) {
        put(&t, "Fenestra LUT two cores 1, times in us. switch "); put(&t, modes[fx_lut_pair_mode()]);
        put(&t, ", helper "); put(&t, states[atomic_load(&state)]); number(&t, ", priority ", priority); number(&t, ", last of the camera ", lowest);
        number(&t, ", core ", atomic_load(&core)); number(&t, ", stack left ", stack_left()); number(&t, ", error ", native_error);
    } else if (line == 1u) {
        number(&t, "pictures ", n.pictures); number(&t, ", with two cores ", n.both); number(&t, ", pieces ", n.pieces);
        number(&t, ", by the helper ", n.helped); number(&t, ", taken back ", n.back); number(&t, ", checked ", n.checked);
        number(&t, ", WRONG ", n.wrong); number(&t, ", late ", n.late); number(&t, ", longest wait ", n.longest_us);
    } else if (line == 2u) {
        put(&t, "size,switch,cores,all,helper came,waited,pieces,by the helper,taken back,checked,wrong,helper left,why one core");
    } else if (line - HEAD < end - first) {
        const LutPairEntry *e = fx_lut_pair_entry(first + line - HEAD);
        number(&t, "", e->size & 65535u); number(&t, "x", e->size >> 16);
        put(&t, ","); put(&t, modes[e->mode]); number(&t, ",", e->why ? 1u : 2u); number(&t, ",", e->all_us);
        number(&t, ",", e->came_us); number(&t, ",", e->waited_us); number(&t, ",", e->pieces); number(&t, ",", e->helped);
        number(&t, ",", e->back); number(&t, ",", e->checked); number(&t, ",", e->wrong);
        put(&t, e->left ? ",yes," : ",NO,"); put(&t, whys[e->why]);
    } else return 0u;
    put(&t, "\r\n");
    return t.used;
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
void fx_z502_card_text(const char *path, uint32_t (*lines)(uint32_t, char *, uint32_t), uint32_t longest)
{
    static char text[1024];
    (void)fx_port_card_unlink(path);
    const int32_t fd = fx_port_card_open(path, 0x101u, 0u);
    if (fd < 0) return;
    for (uint32_t line = 0u, used = 0u, more = 1u; more; ++line) {
        used += more = lines(line, text + used, longest);
        if (more && used + longest <= sizeof text) continue;
        uint32_t done = 0u;
        if (used) (void)fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn), fd, text, used, &done, 0);
        if (done != used) break;
        used = 0u;
    }
    (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
}
void fx_z502_lut_pair_save(char *path)
{
    static uint32_t saved, saved_state;
    LutPairCount n;
    const uint32_t count = fx_lut_pair_entries(&n), now = atomic_load(&state) << 8 | fx_lut_pair_mode();
    if (count != saved || now != saved_state) {
        saved = count;
        saved_state = now;
        memcpy(path + 12u, "DUAL", 4u);
        fx_z502_card_text(path, fx_z502_lut_pair_text, LINE);
    }
    fx_z502_power_save(path);
}
#endif
