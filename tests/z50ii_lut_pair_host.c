#if defined(_MSC_VER) || defined(_WIN32)
#define _CRT_SECURE_NO_WARNINGS
#endif
/* Two cores for one picture: every byte as with one core, whatever the helper does. With LUT_THREADS the helper is a thread,
 * without them it runs inside of the wake, as far as it gets alone. */
#if defined(LUT_THREADS) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lut_table.h"
static LutResult rows(const LutFine *fine, const LutFrame *f, uint32_t first, uint32_t end);
#define lut_fine_rows rows
#include "lut_pair.c"
#undef lut_fine_rows
#include "../../z50ii_c103/z50ii_lut_pair.h"
#include "power_status.h"

enum { NORMAL, NOBODY, LATE, SLOW, STUCK, STUCK_FIRST, WRONG, SAME_CORE, OTHER_MEMORY, SWITCHED_OFF };
static _Atomic uint32_t how, count_help;
static _Thread_local int is_helper;
static LutPairRoom memory;

#ifdef LUT_THREADS
#include <pthread.h>
#include <sched.h>
#include <time.h>
static void sleep_us(uint32_t us) { const struct timespec t = {.tv_sec = us / 1000000u, .tv_nsec = (long)(us % 1000000u) * 1000}; nanosleep(&t, 0); }
uint32_t fx_color_lut_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u); }
int fx_color_lut_wait(void) { sleep_us(1000); return 1; }
void fx_lut_pair_pause(void) { sched_yield(); }
static _Atomic uint32_t stuck, let_go;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t bell = PTHREAD_COND_INITIALIZER;
static uint32_t rung;
static _Atomic uint32_t heard_all;               /* the last ring that the helper is done with */
void fx_lut_pair_wake(void)
{
    if (atomic_load(&how) == NOBODY) return;
    pthread_mutex_lock(&lock); ++rung; pthread_cond_signal(&bell); pthread_mutex_unlock(&lock);
}
static void *helper(void *unused)
{
    is_helper = 1;
    for (uint32_t heard = 0;; ) {
        pthread_mutex_lock(&lock);
        while (rung == heard) pthread_cond_wait(&bell, &lock);
        heard = rung;
        pthread_mutex_unlock(&lock);
        if (atomic_load(&how) == LATE) sleep_us(3000u + (heard * 7919u) % 60000u);
        fx_lut_pair_help();
        atomic_store(&heard_all, heard);
    }
    return unused;
}
/* a late helper of the last round must not come in this one */
static void settle(void)
{
    pthread_mutex_lock(&lock); const uint32_t r = rung; pthread_mutex_unlock(&lock);
    while (atomic_load(&heard_all) != r) sleep_us(100);
}
static void hold(void)
{
    atomic_store(&stuck, 1u);
    while (!atomic_load(&let_go)) sleep_us(100);
    atomic_store(&stuck, 0u);
}
#else
static uint32_t clock_us;
uint32_t fx_color_lut_us(void) { return clock_us += 10u; }
int fx_color_lut_wait(void) { return 0; }
void fx_lut_pair_pause(void) {}
void fx_lut_pair_wake(void)
{
    if (atomic_load(&how) == NOBODY || atomic_load(&how) == LATE) return;
    is_helper = 1; fx_lut_pair_help(); is_helper = 0;
}
#endif

uint32_t fx_lut_pair_core(void) { return is_helper && atomic_load(&how) != SAME_CORE; }
uint64_t fx_lut_pair_shared(const void *at, uint64_t bytes)
{
    assert(at && bytes);
    return (uintptr_t)at + (is_helper && atomic_load(&how) == OTHER_MEMORY);
}
/* the helper makes its mistakes here, in the middle of a piece */
static LutResult rows(const LutFine *fine, const LutFrame *f, uint32_t first, uint32_t end)
{
    const uint32_t h = atomic_load(&how);
    if (is_helper) {
        const uint32_t n = atomic_fetch_add(&count_help, 1u);
        assert(f->y >= memory.slot[0] && f->uv + (size_t)f->uv_stride * f->height <= (const uint8_t *)(&memory + 1));  /* never the picture */
        (void)n;
#ifdef LUT_THREADS
        if (h == SLOW) sleep_us(n % 5u == 4u ? 2500u : 300u);
        if ((h == STUCK && n == 20u) || h == STUCK_FIRST) hold();
#endif
        const LutResult r = (lut_fine_rows)(fine, f, first, end);
        if (h == WRONG && n == 2u) f->y[f->width - 1u] ^= 1u;
        return r;
    }
    if (h == SWITCHED_OFF && first > 100u) fx_lut_pair_mode_set(LUT_PAIR_OFF);
    return (lut_fine_rows)(fine, f, first, end);
}

/* ---- pictures ---- */
static LutFine fine;
static uint32_t seed = 5u;
static uint32_t next(void) { return (seed = seed * 1103515245u + 12345u) >> 16; }
typedef struct { uint32_t w, h, ys, uvs, flags, off; } Shape;
static const Shape shapes[] = {
    {1240, 826, 1240, 1240, 0, 0}, {1240, 827, 1264, 1280, LUT_FRAME_CRCB, 0}, {1002, 1001, 1002, 1006, 0, 0},
    {1620, 1080, 1632, 1632, 0, 2}, {5568, 181, 5568, 5568, LUT_FRAME_CRCB, 0}, {6000, 169, 6000, 6000, 0, 0},
};
static void table(void)
{
    static LutTable t;
    t.grid = 9;
    for (uint32_t i = 0; i < 729; ++i) for (int k = 0; k < 3; ++k) t.node[i].v[k] = (int16_t)(next() % 16353u);
    lut_fine_build(&fine, &t);
}
static LutPairEntry last;
/* returns what fx_lut_pair_picture did */
static int shoot(const Shape *s)
{
    const size_t yn = (size_t)s->ys * s->h + 64u, uvn = (size_t)s->uvs * s->h + 64u;
    uint8_t *y = malloc(yn), *uv = malloc(uvn), *y1 = malloc(yn), *uv1 = malloc(uvn);
    assert(y && uv && y1 && uv1);
    for (size_t i = 0; i < yn; ++i) y[i] = (uint8_t)next();
    for (size_t i = 0; i < uvn; ++i) uv[i] = (uint8_t)next();
    memcpy(y1, y, yn); memcpy(uv1, uv, uvn);
    const LutFrame f = {.y = y + s->off, .uv = uv + s->off, .y_stride = s->ys, .uv_stride = s->uvs, .width = s->w, .height = s->h, .flags = s->flags};
    LutFrame one = f;
    one.y = y1 + s->off; one.uv = uv1 + s->off;
    assert(lut_fine_rows(&fine, &one, 0, s->h) == LUT_OK);
    const uint32_t from = fx_color_lut_us(), before = atomic_load(&entries);
    const int done = fx_lut_pair_picture(&fine, &f);
    const uint32_t us = fx_color_lut_us() - from;
    if (!done) assert(lut_fine_rows(&fine, &f, 0, s->h) == LUT_OK);     /* nothing was changed, or this is not the same */
    fx_lut_pair_end(us);
    if (atomic_load(&entries) != before) last = *fx_lut_pair_entry(before); else memset(&last, 0, sizeof last);
    /* also outside of the picture */
    if (memcmp(y, y1, yn) || memcmp(uv, uv1, uvn)) {
        printf("DIFFERENT: way %u, %ux%u, why %u, helped %u, back %u, checked %u, wrong %u\n", atomic_load(&how), s->w, s->h,
               last.why, last.helped, last.back, last.checked, last.wrong);
        fflush(stdout);
        abort();
    }
    assert(last.helped + last.back <= last.pieces && last.checked <= last.helped);
#ifdef LUT_THREADS
    if (last.open || last.left) free(y), free(uv);      /* a helper that hangs may still read them: as in the camera, they stay readable */
#else
    free(y); free(uv);
#endif
    free(y1); free(uv1);
    return done;
}
static void again(void)         /* as after switching the camera on */
{
    atomic_store(&broken, 0u);
    memset(&total, 0, sizeof total);
    atomic_store(&count_help, 0u);
}

/* ---- the LUT and a job of another task, one in the middle of the other ---- */
enum { JW = 1240, JH = 1000 };
static uint8_t plane[JW * JH], inner[JW * JH], lut_y[JW * JH], lut_c[JW * JH];
static uint32_t in_job;
static void (*between)(void);
static int invert(const void *ctx, uint8_t *y, uint8_t *c, uint32_t ys, uint32_t cs, uint32_t w, uint32_t first, uint32_t n)
{
    (void)c; (void)cs;
    if (!is_helper && between && first > 300u) { void (*now)(void) = between; between = 0; ++in_job; now(); }
    for (uint32_t j = 0; j < n; ++j) for (uint32_t x = 0; x < w; ++x) y[(size_t)j * ys + x] ^= *(const uint8_t *)ctx;
    return 1;
}
static int job_with(uint8_t *to)
{
    const uint8_t with = 0x5au;
    const LutPairJob j = {.ctx = &with, .ctx_bytes = 1u, .fn = invert, .y = to, .y_stride = JW, .width = JW, .height = JH};
    for (size_t i = 0; i < sizeof plane; ++i) to[i] = (uint8_t)(i * 7u);
    const int done = fx_lut_pair_run(&j);
    for (size_t i = 0; i < sizeof plane; ++i) assert(to[i] == (uint8_t)((uint8_t)(i * 7u) ^ (done ? with : 0u)));
    return done;
}
static int job(void) { return job_with(plane); }
/* a helper that was woken for nothing may still look in */
static void calm(void)
{
#ifdef LUT_THREADS
    settle();
#endif
}
static void big_between(void) { assert(!shoot(&shapes[0]) && atomic_load(&run_busy)); }
static void small_between(void) { const Shape s = {640, 424, 640, 640, 0, 0}; assert(!shoot(&s) && atomic_load(&run_busy)); }
static void end_between(void) { fx_lut_pair_end(9000u); fx_lut_pair_drop(); assert(atomic_load(&run_busy)); }
static void job_between(void) { assert(!job_with(inner) && atomic_load(&run_busy)); }
static void two_users(void)
{
    static void (*const ways[])(void) = {big_between, small_between, end_between, job_between};
    for (uint32_t i = 0; i < 4u; ++i) {
        const uint32_t before = atomic_load(&entries), was = in_job;
        between = ways[i];
        calm();
        assert(job() && in_job == was + 1u && !atomic_load(&run_busy));
        assert(atomic_load(&entries) == before + 1u);           /* the job, and nothing of who came between */
        calm();
        assert(shoot(&shapes[0]));              /* both still get the second core */
        calm();
        assert(job() && !atomic_load(&run_busy));
        calm();
    }
    /* a job while the LUT has it, also when the LUT then comes to nothing */
    const LutFrame f = {.y = lut_y, .uv = lut_c, .y_stride = JW, .uv_stride = JW, .width = JW, .height = JH};
    assert(fx_lut_pair_picture(&fine, &f) && !job());
    fx_lut_pair_drop();
    calm();
    assert(job());
    calm();
    assert(fx_lut_pair_picture(&fine, &f) && !job());
    fx_lut_pair_end(1u);
    fx_lut_pair_end(1u);
    calm();
    assert(job() && !atomic_load(&run_busy));
    /* a photo that did not get the second core is not a quick one */
    atomic_store(&run_busy, 1u); atomic_store(&steady, 1u);
    const LutFrame photo = {.y = lut_y, .uv = lut_c, .y_stride = 1, .uv_stride = 1, .width = 5568, .height = 3712};
    assert(!fx_lut_pair_picture(&fine, &photo) && !fx_lut_pair_steady());
    atomic_store(&run_busy, 0u);
    /* what cannot be copied is refused */
    static const uint8_t much[LUT_PAIR_CTX + 1u];
    LutPairJob j = {.ctx = much, .ctx_bytes = sizeof much, .fn = invert, .y = plane, .y_stride = JW, .width = JW, .height = JH};
    assert(!fx_lut_pair_run(&j));
    j.ctx_bytes = 0u;
    assert(!fx_lut_pair_run(&j) && !atomic_load(&run_busy));
}

#ifdef LUT_THREADS
/* The helper hangs in a job. The caller returns, and its stack is used for other things: the helper must not see that. */
typedef struct { uint32_t a, b; } Two;
static _Atomic uint32_t saw_first, saw_later;
static int hang(const void *ctx, uint8_t *y, uint8_t *c, uint32_t ys, uint32_t cs, uint32_t w, uint32_t first, uint32_t n)
{
    const volatile Two *t = ctx;
    (void)y; (void)c; (void)ys; (void)cs; (void)w; (void)first; (void)n;
    if (is_helper && !atomic_load(&saw_first)) {
        atomic_store(&saw_first, t->a ^ t->b);
        hold();
        atomic_store(&saw_later, t->a ^ t->b);
    } else if (!is_helper) sleep_us(200);
    return 1;
}
__attribute__((noinline)) static int hanging_job(void)
{
    Two t = {0x1234567u, 0x7654321u};
    const LutPairJob j = {.ctx = &t, .ctx_bytes = sizeof t, .fn = hang, .y = plane, .y_stride = JW, .width = JW, .height = JH};
    const int done = fx_lut_pair_run(&j);
    memset(&t, 0xee, sizeof t);
    __asm__ volatile("" : : "r"(&t) : "memory");
    return done;
}
static void late_in_a_job(void)
{
    settle();
    again();
    atomic_store(&how, NORMAL);
    fx_lut_pair_mode_set(LUT_PAIR_ON);
    atomic_store(&let_go, 0u);
    assert(fx_lut_pair_run_left() && hanging_job() && atomic_load(&stuck));
    assert(!fx_lut_pair_run_left() && !fx_lut_pair_leave() && !fx_lut_pair_run_left());    /* its tables have to stay */
    assert(!shoot(&shapes[0]) && last.why == LUT_PAIR_INSIDE);
    atomic_store(&let_go, 1u);
    while (!fx_lut_pair_run_left()) sleep_us(100);
    assert(atomic_load(&saw_first) == (0x1234567u ^ 0x7654321u) && atomic_load(&saw_later) == atomic_load(&saw_first));
    settle();
    assert(shoot(&shapes[0]) && fx_lut_pair_run_left());
}

/* The LUT and a job from two tasks at the same time, over and over: every byte is right, and nothing stays taken */
static _Atomic uint32_t jobs_done, stop_jobs, jobs_together;
static void *other_task(void *unused)
{
    while (!atomic_load(&stop_jobs)) {
        if (job()) atomic_fetch_add(&jobs_together, 1u);
        atomic_fetch_add(&jobs_done, 1u);
        if (atomic_load(&jobs_done) % 3u == 0u) sleep_us(500);
    }
    return unused;
}
static void two_tasks(uint32_t times)
{
    pthread_t t;
    uint32_t with = 0;
    static uint8_t y0[JW * JH], c0[JW * JH], y1[JW * JH], c1[JW * JH];
    settle();
    again();
    for (uint32_t i = 0; i < sizeof y0; ++i) { y1[i] = y0[i] = (uint8_t)next(); c1[i] = c0[i] = (uint8_t)next(); }
    LutFrame f = {.y = y1, .uv = c1, .y_stride = JW, .uv_stride = JW, .width = JW, .height = JH};
    assert(lut_fine_rows(&fine, &f, 0, JH) == LUT_OK);
    f.y = lut_y; f.uv = lut_c;
    assert(!pthread_create(&t, 0, other_task, 0));
    for (uint32_t i = 0; i < times; ++i) {
        memcpy(lut_y, y0, sizeof y0); memcpy(lut_c, c0, sizeof c0);
        f.height = i % 4u == 3u ? 400u : JH;    /* now and then a small one, which never gets it */
        const int done = fx_lut_pair_picture(&fine, &f);
        if (!done) assert(lut_fine_rows(&fine, &f, 0, f.height) == LUT_OK);
        if (i % 7u == 6u) fx_lut_pair_drop(); else fx_lut_pair_end(1000u);
        with += (uint32_t)done;
        assert(!memcmp(lut_y, y1, (size_t)f.height * JW) && !memcmp(lut_c, c1, (size_t)f.height * JW));
        if (i % 2u) sleep_us(700);
    }
    atomic_store(&stop_jobs, 1u);
    pthread_join(t, 0);
    printf("two tasks: pictures %u, with two cores %u; jobs %u, with two cores %u\n", times, with, atomic_load(&jobs_done), atomic_load(&jobs_together));
    assert(!atomic_load(&run_busy) && !lut_owns && !fx_lut_pair_broken());
    total.late = 0u;
    settle();
    assert(shoot(&shapes[0]));                  /* and both still get the second core */
    settle();
    assert(job());
}
#endif

static void text(void)
{
    char line[256];
    uint32_t n = 0, bytes;
    while ((bytes = fx_z502_lut_pair_text(n, line, sizeof line)) != 0u) {
        assert(bytes > 2u && line[bytes - 1u] == '\n');
        if (getenv("SHOW")) fwrite(line, 1, bytes, stdout);
        assert(fx_z502_lut_pair_text(n, line, 10u) <= 10u);
        ++n;
    }
    assert(n == 3u + (atomic_load(&entries) < LUT_PAIR_KEPT ? atomic_load(&entries) : LUT_PAIR_KEPT));
}

/* ---- the camera ---- */
static uint32_t millivolts;
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes);
static _Alignas(8) uint8_t blocks[309 * 0x78];
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes)
{
    if (at == Z502_BATT_MV_ADDR && bytes == 4u) return (const volatile uint8_t *)&millivolts;
    return at >= Z502_TASKS_BLOCKS && at + bytes <= Z502_TASKS_BLOCKS + sizeof blocks ? blocks + (at - Z502_TASKS_BLOCKS) : 0;
}
static uint32_t seconds, photos_made, spent;
uint64_t fx_test_ticks(void) { return UINT64_C(24000000) * seconds; }
uint32_t fx_z502_photos_made(void) { return photos_made; }
uint32_t fx_color_lut_spent_us(void) { return spent; }
static PowerReading battery = {PORT_POWER_BATTERY, 80, 0};
void power_status_read(PowerReading *out) { *out = battery; }
static uint32_t made_with;
uint32_t fx_test_pair_start(uint32_t priority);
uint32_t fx_test_pair_start(uint32_t p) { made_with = p; return 1u; }
static void task(uint32_t i, uint32_t shown)
{
    blocks[i * 0x78 + 0x1a] = (uint8_t)shown;
    memcpy(blocks + i * 0x78 + 0x20, &(uint64_t){Z502_TASKS_MARK}, 8);
}

static int is(const uint16_t *shown, const char *want)
{
    uint32_t i = 0;
    while (want[i] && shown[i] == (uint8_t)want[i]) ++i;
    return !want[i] && !shown[i];
}
static void label(const char *want) { assert(is(fx_z502_lut_pair_label(), want)); }
/* what is on the card is the switch, or it is off */
static void setting(void)
{
    uint8_t raw[FX_Z502_LUT_PAIR_SETTING + 1u] = {0};
    for (uint32_t m = 0; m < LUT_PAIR_MODES; ++m) {
        fx_z502_lut_pair_pack(m, raw);
        assert(fx_z502_lut_pair_unpack(raw, FX_Z502_LUT_PAIR_SETTING) == m);
        assert(!fx_z502_lut_pair_unpack(raw, FX_Z502_LUT_PAIR_SETTING - 1u) && !fx_z502_lut_pair_unpack(raw, FX_Z502_LUT_PAIR_SETTING + 1u));
        for (uint32_t bit = 0; bit < FX_Z502_LUT_PAIR_SETTING * 8u; ++bit) {
            raw[bit / 8u] ^= (uint8_t)(1u << bit % 8u);
            assert(!fx_z502_lut_pair_unpack(raw, FX_Z502_LUT_PAIR_SETTING));
            raw[bit / 8u] ^= (uint8_t)(1u << bit % 8u);
        }
    }
    fx_z502_lut_pair_pack(77u, raw);
    assert(!fx_z502_lut_pair_unpack(raw, FX_Z502_LUT_PAIR_SETTING) && !fx_z502_lut_pair_unpack(raw, 0));
}
static uint32_t lines_of_power(int show, const char *want)
{
    char line[161];
    uint32_t n = 0, bytes, found = 0;
    while ((bytes = fx_z502_power_text(n, line, 160u)) != 0u) {
        assert(bytes > 2u && bytes < 160u && line[bytes - 1u] == '\n');
        line[bytes] = 0;
        if (show && getenv("SHOW")) fputs(line, stdout);
        if (want && strstr(line, want)) found = 1;
        assert(fx_z502_power_text(n, line, 10u) <= 10u);
        ++n;
    }
    assert(!want || found);
    return n;
}
static void minute(uint32_t photos, uint32_t mv, uint32_t percent)
{
    for (uint32_t i = 0; i < 60u; ++i) {
        ++seconds;
        millivolts = i == 30u ? mv - 100u : mv;
        battery.percent = percent;
        if (i < photos) { ++photos_made; spent += 400000u; atomic_fetch_add(&busy_us, 300000u); }
        fx_z502_power_tick(); fx_z502_power_tick();     /* more than once a second changes nothing */
    }
}
static void power(void)
{
    seconds = 100u;
    millivolts = 0; battery.source = PORT_POWER_UNKNOWN;
    fx_z502_power_tick();
    assert(is(fx_z502_power_label(), "Power: no battery"));
    battery.source = PORT_POWER_BATTERY;
    for (uint32_t i = 0; i < 59u; ++i) { ++seconds; millivolts = 7900u; fx_z502_power_tick(); }
    assert(lines_of_power(0, "Minutes awake 1, first minute 7900 mV 80%") == 6u);
    minute(0, 7900, 80);
    minute(10, 7850, 79);
    lines_of_power(0, "Dual Core off: minutes 3, photos 10, used % 1, fell mV 52, first core for the LUT 2.2%, second core 1.6%");
    lines_of_power(0, ",off,7848,7750,79,10,4000,3000\r\n");
    fx_lut_pair_mode_set(LUT_PAIR_ON);
    minute(20, 7650, 77);
    lines_of_power(1, "Dual Core on: minutes 1, photos 20, used % 2, fell mV 200, first core for the LUT 13.3%, second core 10.0%");
    seconds += 10u - seconds % 10u;
    fx_z502_power_tick();
    assert(is(fx_z502_power_label(), "Power: 7.65V 77% -3%/3min"));
    battery.source = PORT_POWER_EXTERNAL; millivolts = 0xffffffffu; seconds += 10u;
    fx_z502_power_tick();
    assert(is(fx_z502_power_label(), "Power: no battery"));
    battery.source = PORT_POWER_BATTERY;
    /* more minutes than are kept, and clocks that went round */
    spent = 0xfffffff0u; atomic_store(&busy_us, 0xfffffff0u);
    minute(0, 7600, 77);
    for (uint32_t i = 0; i < 200u; ++i) minute(5, 7600u - i, 70u - i / 10u);
    assert(lines_of_power(0, 0) == 5u + 128u);
    lines_of_power(0, ",on,7399,7301,51,5,2000,1500\r\n");
    fx_lut_pair_mode_set(LUT_PAIR_OFF);
    atomic_store(&busy_us, 0u); photos_made = 0;
}

int main(void)
{
    const uint32_t all = sizeof shapes / sizeof *shapes;
    if (getenv("SEED")) seed = (uint32_t)atoi(getenv("SEED"));
    table();
    /* the switch is off, and there is no helper before somebody wants one */
    for (uint32_t i = 0; i < 309u; ++i) task(i, i % 36u);
    fx_z502_lut_pair_tick();
    assert(!fx_lut_pair_mode() && !made_with && !shoot(&shapes[0]) && !atomic_load(&entries));
    fx_z502_lut_pair_next();
    assert(fx_lut_pair_mode() == LUT_PAIR_ON && !shoot(&shapes[0]) && last.why == LUT_PAIR_NO_HELPER);
    fx_z502_lut_pair_tick();
    assert(made_with == 42u);
    fx_z502_lut_pair_next();
    assert(fx_lut_pair_mode() == LUT_PAIR_CHECK);
    fx_z502_lut_pair_next();
    assert(!fx_lut_pair_mode());
    label("Dual Core: Off");
    text();
    setting();
    power();
    fx_lut_pair_ready(&memory);
    fx_lut_pair_mode_set(LUT_PAIR_ON);
    const Shape small = {640, 424, 640, 640, 0, 0};
    assert(!shoot(&small) && shoot(&shapes[0]));
    LutFrame half = {.y = memory.stack, .uv = memory.stack, .y_stride = 2000, .uv_stride = 2000, .width = 2000, .height = 2000, .flags = LUT_FRAME_420};
    assert(!fx_lut_pair_picture(&fine, &half));
    fx_lut_pair_end(1u);

#ifndef LUT_THREADS
    /* The helper gets as far as its buffers: three pieces. The first pictures are checked in full. */
    again();
    for (uint32_t i = 0; i < all; ++i) {
        assert(shoot(&shapes[i]) && last.helped == LUT_PAIR_SLOTS && !last.back && !last.wrong && last.left && !last.why);
        assert(last.checked == LUT_PAIR_SLOTS);
    }
    two_users();
    total.checked = 1000u;
    assert(shoot(&shapes[0]) && last.helped == 3u && last.checked == 1u);
    fx_lut_pair_mode_set(LUT_PAIR_CHECK);
    assert(shoot(&shapes[0]) && last.checked == 3u);
    fx_lut_pair_mode_set(LUT_PAIR_ON);
    how = NOBODY;
    for (uint32_t i = 0; i < all; ++i) assert(shoot(&shapes[i]) && !last.helped && !last.back && last.why == LUT_PAIR_NEVER_CAME && last.waited_us < 100u);
    how = SAME_CORE;
    assert(shoot(&shapes[0]) && last.why == LUT_PAIR_NO_HELPER && !last.helped);
    how = OTHER_MEMORY;
    assert(shoot(&shapes[0]) && last.why == LUT_PAIR_MEMORY && !last.helped);
    /* one bit is wrong: the picture has the right one, and there is no second core any more */
    again();
    how = WRONG;
    assert(shoot(&shapes[0]) && last.wrong == 1u && fx_lut_pair_broken());
    how = NORMAL;
    assert(!shoot(&shapes[0]) && last.why == LUT_PAIR_WRONG);
    again();
    how = SWITCHED_OFF;
    assert(shoot(&shapes[0]) && !fx_lut_pair_mode());
    text();
    puts("ok");
#else
    pthread_t t;
    assert(!pthread_create(&t, 0, helper, 0));
    const uint32_t times = getenv("TIMES") ? (uint32_t)atoi(getenv("TIMES")) : 40u;
    static const uint32_t ways[] = {NORMAL, SLOW, LATE, NOBODY, NORMAL, STUCK, NORMAL, STUCK_FIRST, SWITCHED_OFF, SAME_CORE, OTHER_MEMORY, WRONG};
    uint32_t with[SWITCHED_OFF + 1] = {0}, helped[SWITCHED_OFF + 1] = {0}, back[SWITCHED_OFF + 1] = {0}, most[SWITCHED_OFF + 1] = {0};
    for (uint32_t i = 0; i < times; ++i) {
        const uint32_t way = ways[i % (sizeof ways / sizeof *ways)];
        settle();
        again();
        if (i % 3u && way != WRONG) total.checked = 1000u;       /* a wrong piece is certain to be seen only where all are checked */
        atomic_store(&let_go, 0u);
        atomic_store(&how, way);
        fx_lut_pair_mode_set(i % 5u == 4u ? LUT_PAIR_CHECK : LUT_PAIR_ON);
        table();
        (void)shoot(&shapes[next() % all]);
        ++with[way]; helped[way] += last.helped; back[way] += last.back;
        if (last.waited_us > most[way]) most[way] = last.waited_us;
        if (way == STUCK_FIRST || way == STUCK) {
            if (atomic_load(&stuck)) {          /* it hangs: the next photo has one core, and nobody waits */
                assert(!fx_lut_pair_quiet() && !shoot(&shapes[0]) && last.why == LUT_PAIR_INSIDE);
            }
            atomic_store(&let_go, 1u);
            while (!fx_lut_pair_leave()) {}
            atomic_store(&how, NORMAL);
            fx_lut_pair_mode_set(LUT_PAIR_ON);
            assert(shoot(&shapes[0]) && !last.wrong);        /* and is of use again */
        } else if (way == NORMAL || way == SLOW) assert(!last.wrong && !last.why == (last.came_us != 0u || last.helped));
        else if (way == WRONG) assert(last.helped < 3u || last.wrong == 1u);
    }
    static const char *const names[] = {"normal", "nobody", "late", "slow", "stuck", "stuck at once", "wrong", "same core", "other memory", "switched off"};
    for (uint32_t i = 0; i <= SWITCHED_OFF; ++i) printf("%-14s pictures %4u  by the helper %6u  taken back %4u  longest wait %6u us\n", names[i], with[i], helped[i], back[i], most[i]);
    settle();
    again();
    atomic_store(&how, NORMAL);
    fx_lut_pair_mode_set(LUT_PAIR_ON);
    two_users();
    late_in_a_job();
    two_tasks(times);
    assert(helped[NORMAL] && !helped[NOBODY] && !helped[SAME_CORE] && !helped[OTHER_MEMORY]);
    text();
#endif
    return 0;
}
