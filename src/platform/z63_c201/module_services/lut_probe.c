/* See lut_probe.h. Reads the kernel's own data, which boot_report.c describes, and changes none of it. */
#include "lut_probe.h"
#ifdef FX_FREESTANDING
#include "../z63_features.h"
#include "../../common/port_card_dma.h"
#endif
#include "fenestra_memory.h"
#include "firmware.h"
#include <stdatomic.h>

#define BLOCKS ((uint64_t)Z502_TASKS_BLOCKS)
#define BLOCK_MARK ((uint64_t)Z502_TASKS_MARK)
/* A task block: +0x10 its record, +0x18 state and priority, +0x20 the block of its processor. The block of a processor: +0 the
 * task that runs there, +0x50 not 0 in an interrupt. A record: +0x08 a description with the name at +0x1d, +0x10 the entry. */
enum { BLOCK = 0x78u, TASKS = 309u, CPUS = 3u, NEST = 0x50u, KEPT = 12u, OTHERS = 6u };
typedef struct { uint64_t task; uint32_t seen; } Who;
typedef struct {
    uint64_t own, task, core, start, at, band_at, longest, shortest, time[PROBE_STEPS];
    uint32_t size, bands, moved, share[2];
    struct { uint32_t looks, nobody, interrupt, more; Who who[OTHERS]; } cpu[CPUS];
} Record;
static Record kept[KEPT], *now_at;              /* now_at: only the holder of the lock */
static _Atomic uint32_t count, cpus;
static uint64_t cpu_block[CPUS];
static const volatile uint8_t *cpu_at[CPUS];

#if defined(__aarch64__) && defined(FX_FREESTANDING)
static uint64_t ticks(void) { return fw_ticks(); }
static uint64_t own_block(void) { uint64_t v; __asm__ volatile("mrs %0, tpidr_el1" : "=r"(v)); return v; }
static uint64_t own_core(void) { uint64_t v; __asm__ volatile("mrs %0, mpidr_el1" : "=r"(v)); return v; }
static uint64_t own_kind(void) { uint64_t v; __asm__ volatile("mrs %0, midr_el1" : "=r"(v)); return v; }
/* how the memory is shared between the cores: 3 with all of them, 2 also outside, 0 not at all; bit 8 up: the kind of cache */
static uint32_t shared(const void *p)
{
    uint64_t par, daif;
    __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1r, %2; isb; mrs %0, par_el1; msr daif, %1"
                     : "=&r"(par), "=&r"(daif) : "r"(p) : "memory");
    return par & 1u ? 1u : (uint32_t)(par >> 7 & 3u) | (uint32_t)(par >> 56) << 8;
}
/* a chain of additions, one per cycle */
static void cycles(uint32_t thousands)
{
    uint64_t n = thousands * 100u, x = 0u;
    __asm__ volatile("1: add %1, %1, #1; add %1, %1, #1; add %1, %1, #1; add %1, %1, #1; add %1, %1, #1;"
                     "add %1, %1, #1; add %1, %1, #1; add %1, %1, #1; add %1, %1, #1; add %1, %1, #1;"
                     "subs %0, %0, #1; b.ne 1b" : "+r"(n), "+r"(x) : : "cc");
}
#else
uint64_t fx_test_own_block(void), fx_test_own_core(void), fx_test_probe_ticks(void);
static uint64_t ticks(void) { return fx_test_probe_ticks(); }
static uint64_t own_block(void) { return fx_test_own_block(); }
static uint64_t own_core(void) { return fx_test_own_core(); }
static uint64_t own_kind(void) { return 0x410fd034u; }
static uint32_t shared(const void *p) { (void)p; return 0xff03u; }
static void cycles(uint32_t thousands) { (void)thousands; }
#endif

static uint64_t word(uint64_t at)
{
    const volatile uint8_t *p = at & 7u ? 0 : fw_view(at, 8u);
    return p ? *(const volatile uint64_t *)(const volatile void *)p : 0u;
}

/* the blocks of the processors, lowest address first, from those of the tasks */
static void find_cpus(void)
{
    uint64_t found[CPUS] = {0};
    uint32_t n = 0u;
    if (atomic_load(&cpus) || word(BLOCKS + 0x20u) != BLOCK_MARK) return;
    for (uint32_t i = 0u; i < TASKS; ++i) {
        const uint64_t block = word(BLOCKS + (uint64_t)i * BLOCK + 0x20u);
        uint32_t k = 0u;
        while (k < n && found[k] != block) ++k;
        if (!block || k < n || !fw_view(block, NEST + 4u)) continue;
        if (n == CPUS) return;                  /* not what it is taken for */
        for (k = n++; k && found[k - 1u] > block; --k) found[k] = found[k - 1u];
        found[k] = block;
    }
    memcpy(cpu_block, found, sizeof cpu_block);
    for (uint32_t i = 0u; i < n; ++i) cpu_at[i] = fw_view(found[i], NEST + 4u);
    atomic_store_explicit(&cpus, n, memory_order_release);
}

void fx_lut_probe_begin(const void *y, const void *uv, uint32_t size)
{
    find_cpus();
    Record *r = now_at = &kept[atomic_load(&count) % KEPT];
    memset(r, 0, sizeof *r);
    r->own = own_block();
    r->task = word(r->own);
    r->core = own_core();
    r->size = size;
    r->share[0] = shared(y);
    r->share[1] = shared(uv);
    r->shortest = UINT64_MAX;
    r->start = r->at = ticks();
}

static void band_done(Record *r, uint64_t now)
{
    if (!r->bands) return;
    const uint64_t d = now - r->band_at;
    if (d > r->longest) r->longest = d;
    if (d < r->shortest) r->shortest = d;
}

void fx_lut_probe_band(void)
{
    Record *r = now_at;
    if (!r) return;
    band_done(r, ticks());
    if (own_block() != r->own) ++r->moved;
    const uint32_t n = atomic_load_explicit(&cpus, memory_order_acquire);
    for (uint32_t i = 0u; i < n; ++i) {
        if (cpu_block[i] == r->own) continue;
        const uint64_t task = *(const volatile uint64_t *)(const volatile void *)cpu_at[i];
        ++r->cpu[i].looks;
        if (*(const volatile uint32_t *)(const volatile void *)(cpu_at[i] + NEST)) ++r->cpu[i].interrupt;
        if (!task) { ++r->cpu[i].nobody; continue; }
        uint32_t k = 0u;
        while (k < OTHERS && r->cpu[i].who[k].seen && r->cpu[i].who[k].task != task) ++k;
        if (k == OTHERS) { ++r->cpu[i].more; continue; }
        r->cpu[i].who[k].task = task;
        ++r->cpu[i].who[k].seen;
    }
    ++r->bands;
    r->band_at = ticks();
}

void fx_lut_probe_step(uint32_t what)
{
    Record *r = now_at;
    if (!r || what >= PROBE_STEPS) return;
    const uint64_t now = ticks();
    if (what == PROBE_TABLE) band_done(r, now);
    r->time[what] += now - r->at;
    r->at = ticks();
}

void fx_lut_probe_end(void)
{
    if (now_at) atomic_fetch_add_explicit(&count, 1u, memory_order_release);
    now_at = 0;
}

uint32_t fx_lut_probe_count(void) { return atomic_load_explicit(&count, memory_order_acquire); }

/* ---- text ---- */
typedef struct { char *to; uint32_t used, room; } Text;
static void put(Text *t, const char *s) { while (*s && t->used < t->room) t->to[t->used++] = *s++; }
static void digits(Text *t, const char *name, uint64_t v, uint32_t base)
{
    char d[21];
    uint32_t n = sizeof d - 1u;
    d[n] = 0;
    do { d[--n] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    put(t, name); put(t, d + n);
}
static void number(Text *t, const char *name, uint64_t v) { digits(t, name, v, 10u); }
static void milli(Text *t, const char *name, uint64_t ticks)
{
    const uint64_t us = ticks * 1000000u / fw_rate();
    number(t, name, us / 1000u); number(t, ".", us / 100u % 10u);
}
static void task_text(Text *t, uint64_t task)
{
    const uint64_t record = word(task + 0x10u), state = word(task + 0x18u);
    const volatile uint8_t *p = fw_view(word(record + 8u) + 0x1du, 8u);
    char name[9] = {0};
    for (uint32_t i = 0u; p && i < 8u && p[i] > 0x20u && p[i] < 0x7fu; ++i) name[i] = (char)p[i];
    put(t, name[0] ? name : "?");
    if (task >= BLOCKS && task < BLOCKS + (uint64_t)TASKS * BLOCK) number(t, " #", (task - BLOCKS) / BLOCK);
    number(t, " prio ", state >> 16 & 255u);
    digits(t, " entry ", word(record + 0x10u), 16u);
}
static void record_text(Text *t, const Record *r)
{
    static const char *const names[PROBE_STEPS] = {"\n  look ", ", clean before ", ", table ", ", check ", ", clean after "};
    const uint32_t n = atomic_load(&cpus);
    number(t, "\npicture ", r->size & 65535u); number(t, "x", r->size >> 16);
    number(t, " at ms ", r->start / (fw_rate() / 1000u)); milli(t, ", all ", r->at - r->start); put(t, " ms");
    for (uint32_t i = 0u; i < PROBE_STEPS; ++i) milli(t, names[i], r->time[i]);
    number(t, "\n  bands ", r->bands);
    if (r->bands) { milli(t, ", shortest ", r->shortest); milli(t, ", longest ", r->longest); }
    digits(t, "\n  made on core ", r->core & 255u, 16u); digits(t, " processor ", r->own, 16u); number(t, " moved ", r->moved);
    put(t, " by "); task_text(t, r->task);
    digits(t, "\n  memory ", r->share[0], 16u); digits(t, " ", r->share[1], 16u);
    for (uint32_t i = 0u; i < n; ++i) {
        if (cpu_block[i] == r->own) continue;
        digits(t, "\n  processor ", cpu_block[i], 16u); number(t, ": looks ", r->cpu[i].looks);
        number(t, ", nobody ", r->cpu[i].nobody); number(t, ", in an interrupt ", r->cpu[i].interrupt);
        for (uint32_t k = 0u; k < OTHERS && r->cpu[i].who[k].seen; ++k) {
            number(t, "\n    ", r->cpu[i].who[k].seen); put(t, "x "); task_text(t, r->cpu[i].who[k].task);
        }
        if (r->cpu[i].more) number(t, "\n    others ", r->cpu[i].more);
    }
}
uint32_t fx_lut_probe_text(char *to, uint32_t room)
{
    static uint64_t fastest = UINT64_MAX;       /* 100000 cycles: the least of all tries, the others were interrupted */
    Text t = {to, 0u, room};
    const uint32_t end = fx_lut_probe_count();
    for (uint32_t i = 0u; i < 5u; ++i) {
        const uint64_t from = ticks();
        cycles(100u);
        const uint64_t d = ticks() - from;
        if (d < fastest) fastest = d;
    }
    put(&t, "Fenestra LUT cores 1, times in ms\n");
    /* created with priority 28 on processor 1: tells how to read the numbers of the others */
    put(&t, "this task: "); task_text(&t, word(own_block())); digits(&t, " core ", own_core() & 255u, 16u); digits(&t, " processor ", own_block(), 16u);
    digits(&t, "\nkind ", own_kind(), 16u); number(&t, ", MHz about ", fastest ? fw_rate() / 10u / fastest : 0u);
    number(&t, ", processors found ", atomic_load(&cpus)); number(&t, ", pictures ", end); put(&t, "\n");
    for (uint32_t i = end > KEPT ? end - KEPT : 0u; i < end; ++i) record_text(&t, &kept[i % KEPT]);
    put(&t, "\nend\n");
    return t.used;
}

#ifdef FX_FREESTANDING
/* always the whole file, and only if there are new pictures */
void fx_lut_probe_save(char *path)
{
    static char text[12288];
    static uint32_t saved;
    const uint32_t n = fx_lut_probe_count();
    if (n == saved) return;
    saved = n;
    const uint32_t bytes = fx_lut_probe_text(text, sizeof text);
    memcpy(path + 12u, "CORE", 4u);
    (void)fx_port_card_unlink(path);
    const int32_t fd = fx_port_card_open(path, 0x101u, 0u);
    if (fd < 0) return;
    uint32_t done = 0u;
    (void)fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn), fd, text, bytes, &done, 0);
    (void)FX_PORT_FN(FX_PORT_CARD_CLOSE, uint32_t (*)(int32_t))(fd);
}
#endif
