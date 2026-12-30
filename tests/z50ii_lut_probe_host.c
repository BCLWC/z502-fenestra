#if defined(_MSC_VER) || defined(_WIN32)
#define _CRT_SECURE_NO_WARNINGS
#endif
/* The probe of the LUT with a made up kernel: three processors, three tasks. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "lut_probe.h"
#include "firmware.h"

enum { BLOCK = 0x78, FIRST = 0x4a68 };
#define KERNEL ((uint64_t)Z502_TASKS_BLOCKS - FIRST)
static _Alignas(8) uint8_t kernel[0x38000];
static uint64_t clock_now, core = 0x80000001u;
static uint32_t holes;
static uint64_t *at(uint64_t a) { return (uint64_t *)(void *)(kernel + (a - KERNEL)); }
const volatile uint8_t *fx_test_view(uint64_t a, uint64_t bytes)
{
    if (a < KERNEL || a + bytes > KERNEL + sizeof(kernel)) { ++holes; return 0; }
    return kernel + (a - KERNEL);
}
uint64_t fx_test_probe_ticks(void);
uint64_t fx_test_probe_ticks(void) { return clock_now; }
#define CPU(i) ((uint64_t)Z502_TASKS_MARK + 0x400u * (i))
static uint32_t runs_on = 1u;
uint64_t fx_test_own_block(void);
uint64_t fx_test_own_block(void) { return CPU(runs_on); }
uint64_t fx_test_own_core(void);
uint64_t fx_test_own_core(void) { return core; }
#define TASK(i) ((uint64_t)Z502_TASKS_BLOCKS + (uint64_t)BLOCK * (i))
static void task(uint32_t i, uint32_t cpu, uint32_t prio, const char *name)
{
    const uint64_t record = KERNEL + 0x20000u + 0x100u * i;
    *at(TASK(i) + 0x10u) = record;
    *at(TASK(i) + 0x18u) = (uint64_t)prio << 16 | 1u;
    *at(TASK(i) + 0x20u) = CPU(cpu);
    *at(record + 8u) = record + 0x80u;
    *at(record + 0x10u) = 0x40e00000u + i;
    strcpy((char *)at(record + 0x80u) + 0x1d, name);
}

int main(void)
{
    static char text[12288 + 1];
    /* no kernel at all: nothing is found, the times are there */
    fx_lut_probe_step(PROBE_TABLE);
    fx_lut_probe_band();
    fx_lut_probe_end();
    assert(!fx_lut_probe_count());
    fx_lut_probe_begin(text, text, 640u | 424u << 16);
    clock_now += 24000;
    fx_lut_probe_step(PROBE_LOOK);
    for (int i = 0; i < 4; ++i) { fx_lut_probe_band(); clock_now += i == 2 ? 240000u : 48000u; }
    fx_lut_probe_step(PROBE_TABLE);
    fx_lut_probe_step(99u);
    fx_lut_probe_end();
    assert(fx_lut_probe_count() == 1u);
    text[fx_lut_probe_text(text, 12288u)] = 0;
    assert(strstr(text, "picture 640x424") && strstr(text, "look 1.0") && strstr(text, "table 16.0") && strstr(text, "bands 4, shortest 2.0, longest 10.0"));
    assert(holes && strstr(text, "processors found 0") && strstr(text, "\nend\n"));
    /* a picture that is not finished is forgotten, and many do not overflow the text, however small it is */
    fx_lut_probe_begin(text, text, 1u);
    for (int i = 0; i < 40; ++i) { fx_lut_probe_begin(text, text, 5568u | 3712u << 16); fx_lut_probe_band(); fx_lut_probe_step(PROBE_TABLE); fx_lut_probe_end(); }
    assert(fx_lut_probe_count() == 41u);
    for (uint32_t room = 0; room < 3000u; room += 7u) {
        memset(text, '#', sizeof(text));
        assert(fx_lut_probe_text(text, room) <= room && text[room] == '#');
    }
    /* the kernel is there: the photo task on the second processor, the others change what they do */
    static const uint32_t cpu_of[] = {0, 2, 1, 0};
    static const char *const names[] = {"LOADER", "CARD", "PHOTO", "IDLE"};
    for (uint32_t i = 0; i < 4; ++i) task(i, cpu_of[i], 27u + i, names[i]);
    *at(CPU(1)) = TASK(2);
    fx_lut_probe_begin(text, text, 5568u | 3712u << 16);
    for (uint32_t i = 0; i < 232u; ++i) {
        *at(CPU(0)) = i % 4u ? TASK(3) : TASK(0);
        *at(CPU(2)) = i < 32u ? TASK(1) : 0u;
        *at(CPU(2) + 0x50u) = i < 5u;
        fx_lut_probe_band();
    }
    runs_on = 2u;                               /* another processor all at once: is told */
    fx_lut_probe_band();
    runs_on = 1u;
    fx_lut_probe_step(PROBE_TABLE);
    fx_lut_probe_end();
    text[fx_lut_probe_text(text, 12288u)] = 0;
    const char *last = text;
    for (const char *p; (p = strstr(last + 1, "\npicture ")) != 0;) last = p;
    assert(strstr(text, "this task: PHOTO") && strstr(text, "processors found 3"));
    assert(strstr(last, "made on core 1") && strstr(last, "moved 1 by PHOTO #2 prio 29 entry 40e00002"));
    assert(strstr(last, "175x IDLE #3 prio 30") && strstr(last, "58x LOADER #0 prio 27") && strstr(last, "32x CARD #1 prio 28"));
    assert(strstr(last, "looks 233, nobody 201, in an interrupt 5"));
    puts("ok");
    return 0;
}
