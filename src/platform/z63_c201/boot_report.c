/* FENESTRA\BOOT_nnn.TXT: what became of the plugins since the camera was switched on.
 *
 * A plugin that finds no memory is left out without a word on the screen. The report says which one was, how much
 * memory there was, and why the row of the i menu is not drawn. The loader task writes it, as it does GATE.CFG: once
 * before the plugins are loaded and then a few times, always the whole file. Nothing else waits for it. */
#include "z63_features.h"
#include "../common/port_card_dma.h"
#include "fenestra_memory.h"
#include "core/module_memory.h"
#include "boot_report.h"

extern int fx_card_port_card_mounted(void);

enum { TEXT = 12288u, FILES = 100u, SCREENS = 16u, KEEP = 1100u /* for the last lines */ };
static char text[TEXT];
static uint32_t used, parts, file, named, lowest = UINT32_MAX, faults, looked;
static uint64_t loaded_at, sampled_at;
static _Atomic uint32_t row_seen[ROW_SEEN], screen_at;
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
    hex(" mask ", fs->gate.enabled_mask);
    const uint32_t count = atomic_load(&s->modules), phase = atomic_load(&s->phase), error = atomic_load(&s->error);
    number("\nplugins: phase ", phase); number(" error ", error); put(" ("); put(why(error));
    put(t->reserved ? ") from BOOTPKG" : ") from folder");
    number(", found ", t->modules_enumerated); number(", accepted ", t->modules_accepted); number(", tried ", count);
    put("\n");
    for (uint32_t i = 0u; phase >= 2u && s->workers && i < count && i < s->capacity && used < TEXT - KEEP; ++i) {
        const FxPortModuleWorker *w = s->workers[i];
        const FxPlatformOwner *o = s->owners[i];
        number("  ", i); put(" ");
        if (!w) {
            put("NOT STARTED");
            if (o) { const uint32_t e = atomic_load(&o->first_error); number(", error ", e); put(" ("); put(why(e)); put(")"); }
            else put(t->modules_accepted < t->modules_enumerated ? " (refused or no memory)" : " (no memory)");
            put("\n");
            continue;
        }
        const uint32_t p = fx_port_worker_phase(w), e = fx_port_worker_error(w);
        const char *id = fx_port_worker_identity(w);
        put(id ? id : "?"); put(": "); put(p < sizeof phases / sizeof *phases ? phases[p] : "?");
        number(", error ", e); put(" ("); put(why(e)); put(")");
        if (o) { number(", owner ", atomic_load(&o->phase)); number("/", atomic_load(&o->first_error)); }
        put("\n");
    }
    put("menu:");
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS && used < TEXT - KEEP; ++i) {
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
    const uint32_t n = atomic_load(&screen_at);
    put("\nscreens (state/screen/shooting/page/i menu):");
    for (uint32_t i = n > SCREENS ? n - SCREENS : 0u; i < n; ++i) {
        const uint64_t v = atomic_load(&screens[i % SCREENS]);
        number(" ", v >> 56 & 127u); hex("/", v >> 32 & 65535u); number("/", v >> 48 & 255u); hex("/", (uint32_t)v >> 1); number("/", v & 1u);
    }
    put("\n");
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
    if (!named) {                                       /* every start has a file of its own, the last one is used again */
        for (file = 0u; file + 1u < FILES; ++file) {
            path_of(path, file);
            const int32_t fd = fx_port_card_open(path, 0u, 0u);
            if (fd < 0) break;
            (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
        }
        named = 1u;
    }
    path_of(path, file);
    (void)fx_port_card_unlink(path);
    const int32_t fd = fx_port_card_open(path, 0x101u, 0u);
    if (fd < 0) return;
    uint32_t done = 0u;
    (void)fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn), fd, text, used, &done, 0);
    (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
}

/* The loader task, before it does anything else in this pass; not while the camera is being switched off. */
void fx_z502_boot_report_tick(FxPortState *s)
{
    static const uint16_t at[] = {5u, 20u, 60u, 120u, 240u, 480u};        /* seconds after the plugins were loaded */
    static uint32_t next;
    FxZ63FeatureState *fs = fx_z63_fs(s);
    const uint64_t hz = fx_load_frq_hz(), now = fx_load_ticks_now();
    if (!fs || !hz || !fx_card_port_card_mounted() || used >= TEXT - KEEP) return;
    if (!parts) {
        put("Fenestra boot report 1, " FX_PORT_VERSION_STR "\n");
        part(s, fs, hz, atomic_load(&s->phase) ? "first look, plugins are loading already" : "before the plugins");
        save();
        return;
    }
    if (atomic_load(&s->phase) < 2u) return;
    if (!loaded_at) {
        loaded_at = now ? now : 1u;
        part(s, fs, hz, "plugins loaded");
        save();
        return;
    }
    if (now - sampled_at < hz) return;                  /* once a second is enough for what follows */
    sampled_at = now;
    uint32_t left = 0u, largest = 0u, failed = 0u;
    module_memory_pool(&left, &largest);
    if (left && left < lowest) lowest = left;
    for (uint32_t i = 0u; s->workers && i < atomic_load(&s->modules) && i < s->capacity; ++i)
        failed += s->workers[i] && fx_port_worker_phase(s->workers[i]) == FX_PORT_WORKER_FAULT;
    const uint32_t row = !looked && atomic_load(&row_seen[ROW_HITS]) + atomic_load(&row_seen[ROW_MISSES]);
    const char *when = 0;
    if (failed > faults) { faults = failed; when = "A PLUGIN FAILED"; }
    else if (row) { looked = 1u; when = "i menu opened"; }
    else if (next < sizeof at / sizeof *at && now - loaded_at >= at[next] * hz) { ++next; when = "later"; }
    if (!when) return;
    part(s, fs, hz, when);
    save();
}
