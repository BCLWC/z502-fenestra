/* FENESTRA\BOOT_nnn.TXT: what became of the plugins since the camera was switched on.
 *
 * A plugin that finds no memory is left out without a word on the screen. The report says which one was, how much
 * memory there was, and why the row of the i menu is not drawn. The loader task writes it, as it does GATE.CFG: once
 * before the plugins are loaded and then a few times, always the whole file. Nothing else waits for it.
 *
 * FENESTRA\TASK_nnn.BIN, with the same number: written when a menu is open and nothing in it has changed for a while.
 * Or when live view has stopped without a menu, as it does when the camera goes to sleep, for playback and in a hang.
 * Either nobody touches the camera, or it hangs; then the file says where every task of the firmware stands. A plugin's
 * task writes it too, when the loader task has stood still for some seconds. */
#include "../z63_features.h"
#include "../../common/port_card_dma.h"
#include "fenestra_memory.h"
#include "core/module_memory.h"
#include "boot_report.h"
#include "lut_probe.h"
#include "firmware.h"

#ifndef FX_PORT_VERSION_STR
#define FX_PORT_VERSION_STR "v0.4.0-dev.1"
#endif

extern int fx_card_port_card_mounted(void);

enum { TEXT = 24576u, FILES = 100u, SCREENS = 16u, KEEP = 1600u /* for the last lines */ };
static char text[TEXT];
static uint32_t used, parts, lowest = UINT32_MAX, faults, looked;
static _Atomic uint32_t file, named, task_dump_busy;
static _Atomic uint64_t loaded_at;
static uint64_t sampled_at;
static _Atomic uint32_t row_seen[ROW_SEEN], screen_at, asked;
static _Atomic uint32_t live_pictures, live_grade, live_groups, live_full;
static _Atomic uint64_t screens[SCREENS];           /* the last ones, each only when it is another than before */

void fx_z502_boot_report_row(uint32_t what, uint32_t value) { if (what < ROW_SEEN) atomic_store(&row_seen[what], value); }
void fx_z502_boot_report_row_count(uint32_t what) { if (what < ROW_SEEN) atomic_fetch_add(&row_seen[what], 1u); }

void fx_z502_boot_report_screen(uint32_t state, uint32_t screen, uint32_t shooting, uint32_t open)
{
    const uint64_t v = UINT64_C(1) << 63 | (uint64_t)(state & 127u) << 56 | (uint64_t)(shooting & 255u) << 48 |
                       (uint64_t)(screen & 65535u) << 32 | open;
    const uint32_t n = atomic_load(&screen_at);
    if (n && atomic_load(&screens[(n - 1u) % SCREENS]) == v) return;
    atomic_store(&screens[atomic_fetch_add(&screen_at, 1u) % SCREENS], v);
}

/* ---- the last seconds before live view stopped ----
 * Tenths of a second in a ring: the pictures of each, and how long what of ours ran. When no picture has come for a while
 * nothing is added any more, until the next picture. Several tasks write; a lost count now and then does no harm. */
enum { SLOTS = 40u, OWNERS = 16u, WAITS_MS = 400u };
typedef struct {
    uint64_t tenth;
    uint32_t pictures, gap, count[SPANS], sum[SPANS], most[SPANS], module[OWNERS], service[OWNERS];     /* microseconds */
} Slot;
static Slot slots[SLOTS];
static _Atomic uint64_t picture_at, key_at;
/* the last changes of the LUT in the picture: when, and the last key in the row before it */
enum { CHANGES = 8u };
static struct { uint64_t key, at; uint32_t grade; } changes[CHANGES];
static _Atomic uint32_t change_at;

uint64_t fx_z502_boot_report_now(void) { return fx_load_ticks_now(); }
static uint32_t micro(uint64_t ticks) { return (uint32_t)(ticks * 1000000u / fx_load_frq_hz()); }
static Slot *slot_now(uint64_t now, int picture)
{
    const uint64_t hz = fx_load_frq_hz(), last = atomic_load(&picture_at);
    if (!hz || (!picture && (!last || (now > last && now - last > hz * WAITS_MS / 1000u)))) return 0;
    const uint64_t tenth = now / (hz / 10u);
    Slot *s = &slots[tenth % SLOTS];
    if (s->tenth != tenth) { memset(s, 0, sizeof *s); s->tenth = tenth; }
    return s;
}
void fx_z502_boot_report_span(uint32_t what, uint64_t from)
{
    const uint64_t now = fx_load_ticks_now();
    if (what == SPAN_KEY) atomic_store(&key_at, now);
    Slot *s = what < SPANS ? slot_now(now, 0) : 0;
    if (!s) return;
    const uint32_t us = micro(now - from);
    ++s->count[what];
    s->sum[what] += us;
    if (us > s->most[what]) s->most[what] = us;
}
/* in place of the empty one in common/port_module_worker.c */
void fx_port_worker_watch(uint32_t owner, uint64_t from, uint64_t called, uint64_t to);
void fx_port_worker_watch(uint32_t owner, uint64_t from, uint64_t called, uint64_t to)
{
    Slot *s = owner && owner <= OWNERS ? slot_now(to, 0) : 0;
    if (!s) return;
    s->module[owner - 1u] += micro(called - from);
    s->service[owner - 1u] += micro(to - called);
}

void fx_z502_boot_report_live(uint32_t grade, uint32_t groups, uint32_t everything)
{
    const uint64_t now = fx_load_ticks_now(), last = atomic_exchange(&picture_at, now);
    Slot *s = slot_now(now, 1);
    if (s) {
        ++s->pictures;
        if (last && micro(now - last) > s->gap) s->gap = micro(now - last);
    }
    if (atomic_exchange(&live_grade, grade) != grade) {
        const uint32_t i = atomic_load(&change_at);
        changes[i % CHANGES].key = atomic_load(&key_at);
        changes[i % CHANGES].at = now;
        changes[i % CHANGES].grade = grade;
        atomic_store(&change_at, i + 1u);
    }
    if (groups) atomic_fetch_add(&live_groups, groups);
    if (everything) atomic_fetch_add(&live_full, 1u);
    atomic_fetch_add(&live_pictures, 1u);
}

/* ---- how far the photos have come ----
 * A photo is one to three pictures in the encoder: main, medium, small. A burst that hangs stands at one of the steps. */
enum { STUCK_S = 6u, RESTING_MS = 3000u };
static _Atomic uint32_t photo_count[PHOTO_STEPS];
static _Atomic uint64_t photo_first, photo_last;
void fx_z502_boot_report_photo(uint32_t step)
{
    const uint64_t now = fx_load_ticks_now(), last = atomic_exchange(&photo_last, now);
    if (!last || now - last > 2u * fx_load_frq_hz()) atomic_store(&photo_first, now);
    if (step < PHOTO_STEPS) atomic_fetch_add(&photo_count[step], 1u);
}
static int photo_stuck(uint64_t now, uint64_t hz)
{
    const uint64_t last = atomic_load(&photo_last);
    return atomic_load(&photo_count[PHOTO_IN]) != atomic_load(&photo_count[PHOTO_OUT]) && now > last && now - last > STUCK_S * hz;
}

/* ---- what became of the theme ----
 * The plugin's task writes, the loader task reads what is complete. */
enum { NOTES = 6u, QUIET_MS = 3000u };
static struct { PortThemeNote note; uint64_t at; uint32_t photo_ms, left; } notes[NOTES];
static _Atomic uint32_t note_at;
void fx_z502_boot_report_theme(const PortThemeNote *note)
{
    const uint32_t i = atomic_load(&note_at);
    uint32_t largest = 0u;
    if (i >= NOTES) return;                             /* the first ones tell */
    notes[i].note = *note;
    notes[i].at = fx_load_ticks_now();
    notes[i].photo_ms = fx_z502_photo_ms();
    module_memory_pool(&notes[i].left, &largest);
    atomic_store_explicit(&note_at, i + 1u, memory_order_release);
}

/* ---- text ---- */
static void put(const char *t)
{
    while (*t && used < TEXT) { const char c = *t++; text[used++] = c >= 0x20 && c < 0x7f ? c : c == '\n' ? '\n' : '?'; }
}
static void number(const char *name, uint64_t v)
{
    char d[21];
    uint32_t n = sizeof d - 1u;
    d[n] = 0;
    do { d[--n] = (char)('0' + v % 10u); v /= 10u; } while (v);
    put(name); put(d + n);
}
static void hex(const char *name, uint64_t v)
{
    char d[17];
    uint32_t n = sizeof d - 1u;
    d[n] = 0;
    do { d[--n] = "0123456789abcdef"[v & 15u]; v >>= 4; } while (v);
    put(name); put(d + n);
}
static const char *why(uint32_t r)
{
    static const char *const names[] = {"ok", "argument", "state", "capability", "no memory", "busy", "stale", "too slow",
                                        "card", "bounds", "integrity", "close", "empty", "interrupted"};
    return r < sizeof names / sizeof *names ? names[r] : "?";
}

/* ---- one part of the report ---- */
static void stacks(const FxPortState *s, uint32_t count)
{
    put("stacks (most used of KB, task and module):");
    for (uint32_t i = 0u; i < count && i < s->capacity && used < TEXT - KEEP; ++i) {
        FxModuleStacks size, most;
        fx_port_worker_stacks(s->workers[i], &size, &most);
        if (!size.native_bytes) continue;
        number(" ", i); number(": ", most.native_bytes); number("/", size.native_bytes >> 10);
        number(" ", most.user_bytes); number("/", size.user_bytes >> 10);
    }
    put("\n");
}
static void theme(uint64_t hz)
{
    static const char *const names[] = {"?", "shown", "FAILED", "failed, will be tried again"};
    const uint32_t n = atomic_load_explicit(&note_at, memory_order_acquire);
    for (uint32_t i = 0u; i < n; ++i) {
        const PortThemeNote *t = &notes[i].note;
        number("\ntheme: at ", notes[i].at / hz); put(t->restore ? " s, restore at start, " : " s, chosen, "); put(names[t->what & 3u]);
        number(", attempt ", t->attempt); number(", waited for photos ", t->pauses);
        if (t->what == PORT_THEME_NOTE_SHOWN && t->step[0]) { put(", "); put(t->step); }
        if (t->what != PORT_THEME_NOTE_SHOWN) {
            put(", step "); put(t->step); put(" "); put(t->file); number(" at byte ", t->at);
            number(", error ", t->result); put(" ("); put(why(t->result)); number("), reason ", t->why);
        }
        number(", last photo ms before ", notes[i].photo_ms); number(", free KB ", notes[i].left >> 10);
    }
}
/* the files the plugins read, block by block, each twice */
static void files(const FxZ63FileNews *f)
{
    number("\nfiles: opened ", f->files); number(", blocks ", f->blocks); number(", read again ", f->again); number(", given up ", f->lost);
    if (!f->again) return;
    put(", last wrong "); put(f->name); number(" block at ", f->block_at); number(" of ", f->block_bytes);
    number(" bytes, from byte ", f->from); number(" on ", f->bytes); put(" bytes");
}
static void photo_steps(uint64_t hz)
{
    static const char *const names[PHOTO_STEPS] = {"\nphotos: for the table ", ", for the hardware ", "; pictures into the encoder ",
                                                   ", through the table ", ", out ", ", waited in vain "};
    const uint64_t last = atomic_load(&photo_last), first = atomic_load(&photo_first);
    if (!last) return;
    for (uint32_t i = 0u; i < PHOTO_STEPS; ++i) number(names[i], atomic_load(&photo_count[i]));
    number("; last ones from ms ", first * 1000u / hz); number(" to ", last * 1000u / hz);
}
static void part(FxPortState *s, FxZ63FeatureState *fs, uint64_t hz, const char *when)
{
    static const char *const phases[] = {"none", "loading", "active", "stopping", "stopped", "FAILED", "finished"};
    FxStartupService *startup = fx_port_core_startup(s);
    const FxLoadTiming *t = fx_port_core_load_timing(s);
    uint32_t left = 0u, largest = 0u;
    module_memory_pool(&left, &largest);
    if (left < lowest) lowest = left;
    number("\n[", ++parts); number("] ", fx_load_ticks_now() / hz); put(" s, "); put(when);
    number("\nmemory: free ", left >> 10); number(" KB, largest piece ", largest >> 10); number(" KB, lowest seen ", lowest >> 10);
    number(" KB\nstart: phase ", atomic_load(&startup->phase)); number(" desired ", atomic_load(&startup->desired));
    number(" error ", atomic_load(&startup->error)); number(" abnormal ", atomic_load(&startup->abnormal_flag));
    number(" gate ", atomic_load(&fs->gate.booted)); number("/", atomic_load(&fs->gate.master_on));
    hex(" mask ", atomic_load_explicit(&fs->gate.enabled_mask, memory_order_acquire));
    const uint32_t count = atomic_load(&s->modules), phase = atomic_load(&s->phase), error = atomic_load(&s->error);
    number("\nplugins: phase ", phase); number(" error ", error); put(" ("); put(why(error));
    put(t->reserved ? ") from BOOTPKG" : ") from folder");
    number(", found ", t->modules_enumerated); number(", accepted ", t->modules_accepted); number(", tried ", count);
    put("\n");
    uint32_t fine = 0u;
    for (uint32_t i = 0u; phase >= 2u && s->workers && i < count && i < s->capacity && used < TEXT - KEEP; ++i) {
        const FxPortModuleWorker *w = s->workers[i];
        const FxPlatformOwner *o = s->owners[i];
        if (!w) {
            number("  ", i); put(" ");
            put("NOT STARTED");
            if (o) { const uint32_t e = atomic_load(&o->first_error); number(", error ", e); put(" ("); put(why(e)); put(")"); }
            else put(t->modules_accepted < t->modules_enumerated ? " (refused or no memory)" : " (no memory)");
            put("\n");
            continue;
        }
        const uint32_t p = fx_port_worker_phase(w), e = fx_port_worker_error(w);
        if (parts > 2u && p == FX_PORT_WORKER_ACTIVE && !e && (!o || !atomic_load(&o->first_error))) { ++fine; continue; }
        number("  ", i); put(" ");
        const char *id = fx_port_worker_identity(w);
        put(id ? id : "?"); put(": "); put(p < sizeof phases / sizeof *phases ? phases[p] : "?");
        number(", error ", e); put(" ("); put(why(e)); put(")");
        if (o) { number(", owner ", atomic_load(&o->phase)); number("/", atomic_load(&o->first_error)); }
        put("\n");
    }
    if (fine) { number("  active, no error: ", fine); put("\n"); }
    if (phase >= 2u && s->workers) stacks(s, count);
    if (parts <= 3u) put("menu:");
    for (uint32_t i = 0u; parts <= 3u && i < Z63_MENU2_SLOTS && used < TEXT - KEEP; ++i) {
        const FxZ63Menu2Slot *m = &fs->menu2.slots[i];
        if (!m->in_use) continue;
        char id[FX_Z63_MENU2_ID_BYTES + 1u];
        memcpy(id, m->id, sizeof id - 1u);
        id[sizeof id - 1u] = 0;
        put(" "); put(id); number("(", m->place); number(" list ", m->list_total); number(" at ", m->list_selected);
        put(m->visible ? ")" : " hidden)");
    }
    static const char *const names[ROW_SEEN] = {" items ", ", found ", ", not found ", " because ", " x ", " value "};
    put("\ni menu row:");
    for (uint32_t i = 0u; i < ROW_SEEN; ++i)
        number(names[i], atomic_load(&row_seen[i]));
    number("\nlive view: pictures ", atomic_load(&live_pictures)); number(", grade ", atomic_load(&live_grade));
    number(", table groups asked for ", atomic_load(&live_groups)); number(", all tables by the camera ", atomic_load(&live_full));
    photo_steps(hz);
    files(&fs->file_news);
    theme(hz);
    const uint32_t last = atomic_load(&change_at);
    if (last) put("\nLUT changes (grade: at, after the last key, ms):");
    for (uint32_t i = last > CHANGES ? last - CHANGES : 0u; i < last; ++i) {
        const uint64_t key = changes[i % CHANGES].key, to = changes[i % CHANGES].at;
        number(" ", changes[i % CHANGES].grade); number(": ", to * 1000u / hz); number(" ", key && to > key ? (to - key) * 1000u / hz : 0u);
    }
    const uint32_t n = atomic_load(&screen_at);
    put("\nscreens (state/screen/shooting/page/i menu):");
    for (uint32_t i = n > SCREENS ? n - SCREENS : 0u; i < n; ++i) {
        const uint64_t v = atomic_load(&screens[i % SCREENS]);
        number(" ", v >> 56 & 127u); hex("/", v >> 32 & 65535u); number("/", v >> 48 & 255u); hex("/", (uint32_t)v >> 1); number("/", v & 1u);
    }
    put("\n");
}

static void milli(const char *name, uint32_t us) { number(name, us / 1000u); number(".", us / 100u % 10u); }
/* one line for each tenth of a second, times in milliseconds */
static void last_seconds(uint64_t hz)
{
    static const char *const names[SPANS] = {" shown ", " tick ", " key ", " grid/HUD "};
    const uint64_t last = atomic_load(&picture_at), end = last / (hz / 10u);
    number("the last picture came at ", last * 1000u / hz);
    put(" ms. Each tenth of a second: pictures and longest wait for one; the row: times, sum, longest;\n"
        "plugins (number:own work+work of the camera for it), from 1 ms:\n");
    for (uint64_t t = end > SLOTS - 6u ? end - (SLOTS - 6u) : 0u; t < end + 5u && used < TEXT - KEEP; ++t) {
        const Slot s = slots[t % SLOTS];
        if (s.tenth != t) continue;
        number(" ", t); number(": ", s.pictures); milli(" ", s.gap);
        for (uint32_t i = 0u; i < SPANS; ++i) {
            if (!s.count[i]) continue;
            number(names[i], s.count[i]); milli("/", s.sum[i]); milli("/", s.most[i]);
        }
        for (uint32_t i = 0u; i < OWNERS; ++i) {
            if (s.module[i] + s.service[i] < 1000u) continue;
            number(" ", i); milli(":", s.module[i]); milli("+", s.service[i]);
        }
        put("\n");
    }
}

/* ---- file ---- */
static void path_of(char out[32], uint32_t n)
{
    memcpy(out, "A:\\FENESTRA\\BOOT_000.TXT", 25u);
    out[0] = fx_port_active_drive();
    out[17] = (char)('0' + n / 100u % 10u); out[18] = (char)('0' + n / 10u % 10u); out[19] = (char)('0' + n % 10u);
}
static void save(void)
{
    char path[32];
    if (!atomic_load_explicit(&named, memory_order_acquire)) { /* every start has a file of its own, the last one is used again */
        uint32_t slot = 0u;
        for (; slot + 1u < FILES; ++slot) {
            path_of(path, slot);
            const int32_t fd = fx_port_card_open(path, 0u, 0u);
            if (fd < 0) break;
            (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
        }
        atomic_store_explicit(&file, slot, memory_order_relaxed);
        atomic_store_explicit(&named, 1u, memory_order_release);
    }
    path_of(path, atomic_load_explicit(&file, memory_order_relaxed));
    (void)fx_port_card_unlink(path);
    const int32_t fd = fx_port_card_open(path, 0x101u, 0u);
    if (fd < 0) return;
    uint32_t done = 0u;
    (void)fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn), fd, text, used, &done, 0);
    (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
}

/* ---- the tasks of the firmware ---- */
/* C 1.03: the kernel's own data with the task blocks in it. A block: +0x10 its record, +0x18 state, +0x20 the block of its
 * processor, +0x28 the saved stack pointer; a record: +0x20 bytes and +0x28 address of the stack. */
#define KERNEL ((uint64_t)Z502_TASKS_KERNEL)
#define KERNEL_END ((uint64_t)Z502_TASKS_KERNEL_END)
#define BLOCKS ((uint64_t)Z502_TASKS_BLOCKS)
#define BLOCK_MARK ((uint64_t)Z502_TASKS_MARK)      /* in the first one */
enum { BLOCK = 0x78u, TASKS = 309u, PIECE = 16384u, STILL_S = 5u, DUMPS = 20u, HALT_S = 3u, HALTS = 20u, ASKED = 90u, PAGE_BYTES = 0x60u };
typedef struct { uint64_t at; uint32_t bytes, none; } Piece;           /* what follows it, and where that was */
typedef struct { uint8_t *data; uint32_t used, failed; int32_t fd; } Out;

static void out_flush(Out *o)
{
    uint32_t done = 0u;
    if (!o->used || o->failed) return;
    if (fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn), o->fd, o->data, o->used, &done, 0) ||
        done != o->used) o->failed = 1u;
    o->used = 0u;
}
static void out(Out *o, uint64_t at, uint32_t bytes)
{
    while (bytes && !o->failed) {
        if (PIECE - o->used < sizeof(Piece) + 64u) out_flush(o);
        const uint32_t room = PIECE - o->used - (uint32_t)sizeof(Piece), n = bytes < room ? bytes : room;
        const volatile uint8_t *from = fw_view(at, n);
        if (!from) return;
        const Piece p = {at, n, 0u};
        memcpy(o->data + o->used, &p, sizeof p);
        memcpy(o->data + o->used + sizeof p, (const void *)from, n);
        o->used += (uint32_t)sizeof p + n;
        at += n; bytes -= n;
    }
}
static uint64_t word(uint64_t at)
{
    const volatile uint8_t *p = at & 7u ? 0 : fw_view(at, 8u);
    return p ? *(const volatile uint64_t *)(const volatile void *)p : 0u;
}
/* the open pages, the top one last. 0: no menu is open. *sum changes with the page and the selected row */
static uint32_t menu_pages(uint64_t page[8], uint64_t *sum)
{
    const uint64_t stack = word(Z502_IMENU_PAGE_STACK), sizes = word(stack), list = word(stack + 16u);
    const uint32_t n = (uint32_t)word(stack + 8u);
    if ((uint32_t)sizes != 8u || !n || n > 8u) return 0u;
    *sum = 1469598103934665603u;
    for (uint32_t i = 0u; i < n; ++i) {
        page[i] = word(list + 8u * i);
        for (uint32_t k = 0u; k < PAGE_BYTES; k += 8u) *sum = (*sum ^ word(page[i] + k)) * 1099511628211u;
    }
    return word(page[0]) >> 16 == 1u ? n : 0u;          /* the camera's menu is always the first */
}
static void save_tasks(const uint64_t *page, uint32_t pages, uint64_t seconds)
{
    if (word(BLOCKS + 0x20u) != BLOCK_MARK) return;
    if (atomic_exchange_explicit(&task_dump_busy, 1u, memory_order_acquire)) return;
    Out o = {.data = fx_port_allocate(PIECE)};
    char path[32];
    if (!o.data) {
        atomic_store_explicit(&task_dump_busy, 0u, memory_order_release);
        return;
    }
    path_of(path, atomic_load_explicit(&file, memory_order_relaxed));
    memcpy(path + 12u, "TASK", 4u);
    memcpy(path + 21u, "BIN", 3u);
    (void)fx_port_card_unlink(path);
    o.fd = fx_port_card_open(path, 0x101u, 0u);
    if (o.fd >= 0) {
        const uint64_t head[4] = {UINT64_C(0x31534b5341545846) /* FXTASKS1 */, (uintptr_t)&save_tasks, seconds, pages};
        memcpy(o.data, head, sizeof head);
        o.used = sizeof head;
        out(&o, KERNEL, (uint32_t)(KERNEL_END - KERNEL));
        out(&o, FX_PORT_GUI_MUTEX, 128u);
        for (uint32_t i = 0u; i < pages; ++i) out(&o, page[i], PAGE_BYTES);
        for (uint32_t i = 0u; i < TASKS; ++i) {
            const uint64_t t = BLOCKS + (uint64_t)i * BLOCK, record = word(t + 0x10u), sp = word(t + 0x28u);
            const uint64_t bytes = word(record + 0x20u), base = word(record + 0x28u);
            if (!base || base & 7u || bytes < 512u || bytes > 131072u) continue;
            /* a task that waits needs only what is in use; the pointer of one that runs is an old one */
            const int waits = (word(t + 0x18u) & 0x60u) && sp >= base + 256u && sp < base + bytes;
            const uint64_t from = waits ? (sp - 256u) & ~UINT64_C(7) : base;
            out(&o, from, (uint32_t)(base + bytes - from));
        }
        out_flush(&o);
        (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(o.fd);
    }
    fx_port_release(o.data);
    atomic_store_explicit(&task_dump_busy, 0u, memory_order_release);
}
/* A plugin's task, often. The loader task takes the count back each time: if it stands still, nothing else
 * would say where. The card may be what it waits for; then this task waits as well, and there is no file. */
void fx_z502_boot_report_asked(void)
{
    static _Atomic uint64_t counted;
    uint64_t page[8], sum;
    const uint64_t hz = fx_load_frq_hz(), now = fx_load_ticks_now();
    if (!hz || !atomic_load_explicit(&loaded_at, memory_order_acquire) ||
        !atomic_load_explicit(&named, memory_order_acquire)) return;
    uint64_t prev = atomic_load_explicit(&counted, memory_order_relaxed);
    if (now - prev < hz / 20u) return;    /* the clock goes on while the camera sleeps, the count does not */
    if (!atomic_compare_exchange_strong_explicit(&counted, &prev, now, memory_order_acq_rel, memory_order_relaxed))
        return;
    if (atomic_fetch_add(&asked, 1u) == ASKED) save_tasks(page, menu_pages(page, &sum), now / hz);
}
/* Once a second. 1: the file was written */
static int watch_menu(uint64_t now, uint64_t hz)
{
    static uint64_t before, since;
    static uint32_t dumps, done;
    uint64_t page[8], sum = 0u;
    const uint32_t n = menu_pages(page, &sum);
    if (!n || sum != before) { before = n ? sum : 0u; since = now; done = 0u; return 0; }
    if (done || dumps >= DUMPS || now - since < STILL_S * hz) return 0;
    done = 1u;
    ++dumps;
    save_tasks(page, n, now / hz);
    return 1;
}

static int watch_live(uint64_t now, uint64_t hz)
{
    static uint64_t since;
    static uint32_t before, halts, done;
    uint64_t page[8], sum;
    const uint32_t n = atomic_load(&live_pictures);
    if (n != before) { before = n; since = now; done = 0u; return 0; }
    /* a burst stops it as well: the card belongs to the photos until they are done, or hang */
    const uint32_t photo = fx_z502_photo_ms();
    if (photo && photo < RESTING_MS && !photo_stuck(now, hz)) return 0;
    if (!n || done || halts >= HALTS || now - since < HALT_S * hz || menu_pages(page, &sum)) return 0;
    done = 1u;
    ++halts;
    save_tasks(page, 0u, now / hz);
    return 1;
}

static int watch_photo(uint64_t now, uint64_t hz)
{
    static uint32_t before, halts;
    const uint32_t in = atomic_load(&photo_count[PHOTO_IN]);
    if (in == before || halts >= HALTS || !photo_stuck(now, hz)) return 0;
    before = in;
    ++halts;
    save_tasks(0, 0u, now / hz);
    return 1;
}

/* The loader task, before it does anything else in this pass; not while the camera is being switched off. */
void fx_z502_boot_report_tick(FxPortState *s)
{
    static const uint16_t at[] = {1u, 2u, 3u, 5u, 8u, 12u, 20u, 60u, 120u, 240u, 480u};        /* seconds after the plugins were loaded */
    static uint32_t next;
    FxZ63FeatureState *fs = fx_z63_fs(s);
    const uint64_t hz = fx_load_frq_hz(), now = fx_load_ticks_now();
    atomic_store(&asked, 0u);
    if (!fs || !hz || !fx_card_port_card_mounted()) return;
    if (!parts) {
        put("Fenestra boot report 1, " FX_PORT_VERSION_STR "\n");
        part(s, fs, hz, atomic_load(&s->phase) ? "first look, plugins are loading already" : "before the plugins");
        save();
        return;
    }
    if (atomic_load(&s->phase) < 2u) return;
    const uint64_t loaded = atomic_load_explicit(&loaded_at, memory_order_relaxed);
    if (!loaded) {
        atomic_store_explicit(&loaded_at, now ? now : 1u, memory_order_release);
        part(s, fs, hz, "plugins loaded");
        save();
        return;
    }
    if (now - sampled_at < hz) return;                  /* once a second is enough for what follows */
    sampled_at = now;
    if (fx_z502_photo_ms() >= RESTING_MS && atomic_load_explicit(&named, memory_order_acquire)) {
        char path[32];
        path_of(path, atomic_load_explicit(&file, memory_order_relaxed));
        fx_lut_probe_save(path);
        fx_z502_lut_pair_save(path);
    }
    uint32_t left = 0u, largest = 0u, failed = 0u;
    module_memory_pool(&left, &largest);
    if (left && left < lowest) lowest = left;
    for (uint32_t i = 0u; s->workers && i < atomic_load(&s->modules) && i < s->capacity; ++i)
        failed += s->workers[i] && fx_port_worker_phase(s->workers[i]) == FX_PORT_WORKER_FAULT;
    const uint32_t row = !looked && atomic_load(&row_seen[ROW_HITS]) + atomic_load(&row_seen[ROW_MISSES]);
    static uint32_t noted;
    const uint32_t noted_now = atomic_load_explicit(&note_at, memory_order_acquire), photo = fx_z502_photo_ms();
    const char *when = 0;
    int stopped = 0;
    if (watch_photo(now, hz)) when = "a photo hangs: TASK_nnn.BIN";
    else if (watch_menu(now, hz)) when = "a menu has not changed for 5 s: TASK_nnn.BIN";
    else if ((stopped = watch_live(now, hz)) != 0) when = "live view has stopped: TASK_nnn.BIN";
    else if (failed > faults) { faults = failed; when = "A PLUGIN FAILED"; }
    else if (row) { looked = 1u; when = "i menu opened"; }
    else if (noted_now > noted && (!photo || photo >= QUIET_MS)) when = "news of the theme";
    else if (next < sizeof at / sizeof *at && now - loaded >= at[next] * hz) { ++next; when = "later"; }
    if (!when || used >= TEXT - KEEP) return;           /* the text is full, the task file is still written */
    noted = noted_now;
    part(s, fs, hz, when);
    if (stopped) last_seconds(hz);
    save();
}
