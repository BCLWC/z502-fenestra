/* A grade of camera.color.lut on Z50II C1.03: goes into the settings of the colour hardware each time the camera has
 * computed them. Step 1 gives the matrix, step 2 the curves and the hue sectors. Live view has one or two outputs. A
 * photo runs through two stages, "front" and "back", which share their functions.
 * After z52-fxcore by Wayne-u (https://github.com/Wayne-u/z52-fxcore, runtime/drivers/z52_isp_mipu*.c), used with permission,
 * with the addresses and layouts of this camera. See NOTICE. */
#include <stdatomic.h>
#include "firmware.h"
#include "color_lut.h"
#include "lut_grade.h"

static uint64_t stock(uint32_t step, void *in, void *const *out)
{
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    return ((uint64_t (*)(void *, void *const *))(uintptr_t)step)(in, out);
#else
    uint64_t fx_test_step(uint32_t step, void *in, void *const *out);
    return fx_test_step(step, in, out);
#endif
}

/* in what the first step computes: a block, 0x12 into it the matrix */
enum { MATRIX = 0x12u, LIVE_MATRIX = 0x1d8u + MATRIX, SECOND_MATRIX = 0x14u + MATRIX, PHOTO_MATRIX = 0x39cu + MATRIX };
/* and the second: a block with the tables, and flags that say which of them the hardware shall load */
typedef struct { uint32_t block, flags; } Layout;
static const Layout live_layout = {0x794u, 0x3c6du}, second_layout = {0u, 0x34d0u}, photo_layout = {0x87cu, 0x3d5au};
enum { CURVES = 0x9deu, CURVE_BYTES = 0x82u, CHROMA = 0x40u, CHROMA_BYTES = 0x80u, FLAGS = 17u,
       CURVE_FLAG = 14u, CHROMA_FLAG = 1u };    /* 14, 15, 16 and 1, 3, 5, 7, 9, 11 */
/* the inputs */
enum { LIVE_ALL = 0x38u, FRONT_1 = 0x30u, FRONT_2 = 0x40u,      /* "write everything", and where the front stage has its picture */
       LIVE_2_INFO = 8u,        /* step 2 of live view has the settings of the picture right there, and a number in place of the picture */
       LIVE_INFO = 0xa58u, LIVE_KIND = 0x3c0u, BACK_INFO = 0x590u, BACK_KIND = 0x2f4u, KIND_HEIF = 1u };
#define UNKNOWN UINT32_MAX     /* not an enum: those are signed on Windows */
enum { TRIES = 32u, PHOTOS = 8u };

static uint64_t word(uint64_t at)
{
    const volatile uint8_t *p = at & 7u ? 0 : fw_view(at, 8u);
    return p ? *(const volatile uint64_t *)(const volatile void *)p : 0u;
}
static int heif(uint64_t at, uint32_t kind)
{
    const volatile uint8_t *p = !at || (at & 3u) ? 0 : fw_view(at + kind, 4u);
    return !p || *(const volatile uint32_t *)(const volatile void *)p == KIND_HEIF;     /* unknown: leave it alone */
}
static uint8_t *output(void *const *out, uint32_t i, uint32_t bytes)
{
    const uint64_t at = word((uint64_t)(uintptr_t)(out + i));
    return at && !(at & 3u) && fw_writable(at, bytes) ? (uint8_t *)(uintptr_t)at : 0;
}
static int16_t *shorts(uint8_t *at) { return (int16_t *)(void *)at; }

static void matrix(uint32_t number, uint8_t *at)
{
    const ColorLutGrade *g = at ? fx_lut_grade_take(number) : 0;
    if (!g) return;
    fx_lut_grade_matrix(g, shorts(at));
    fx_lut_grade_give(g);
}

/* The camera computes its tables anew only when it has a reason to. Only those that it has just written get the grade:
 * nothing is done twice, and no copy of its own values is needed. `has` is what the hardware has afterwards. */
typedef struct { uint32_t curves, chroma; } Has;
static int all(const uint8_t *flags, uint32_t first, uint32_t step, uint32_t n)
{
    uint32_t set = 0u;
    for (uint32_t i = 0; i < n; ++i) set += flags[first + step * i] != 0u;
    return set == n ? 1 : set ? -1 : 0;
}
static void tables(uint32_t number, uint8_t *out, const Layout *l, Has *has)
{
    uint8_t *const block = out + l->block, *const flags = out + l->flags;
    const int curves = all(flags, CURVE_FLAG, 1u, 3u), chroma = all(flags, CHROMA_FLAG, 2u, 6u);
    const ColorLutGrade *g = fx_lut_grade_take(number);
    if (g && curves > 0)
        for (uint32_t k = 0; k < 3u; ++k) fx_lut_grade_curve(g, k, (uint16_t *)(void *)(block + CURVES + k * CURVE_BYTES));
    if (g && chroma > 0) {
        int16_t *rows[6];
        for (uint32_t k = 0; k < 6u; ++k) rows[k] = shorts(block + CHROMA + k * CHROMA_BYTES);
        fx_lut_grade_chroma(g, rows);
    }
    if (curves) has->curves = curves > 0 && (g || !number) ? number : UNKNOWN;
    if (chroma) has->chroma = chroma > 0 && (g || !number) ? number : UNKNOWN;
    if (g) fx_lut_grade_give(g);
}
static void clear(uint8_t *out, const Layout *l) { for (uint32_t i = 0; i < FLAGS; ++i) out[l->flags + i] = 0u; }

/* ---- live view, one task ---- */
static uint32_t live_number(uint64_t info)
{
    const uint32_t number = fx_lut_grade_is_live() ? fx_lut_grade_now() : 0u;
    if (!number || FW_AT(uint8_t, Z502_GRADE_MOVIE)) return 0u;
    return heif(info, LIVE_KIND) ? 0u : number;
}
static uint64_t info_1(void *in)
{
    const uint64_t picture = word((uint64_t)(uintptr_t)in);
    return picture ? word(picture + LIVE_INFO) : 0u;
}

uint64_t fx_z502_lut_grade_live_1(void *in, void *const *out)
{
    const uint64_t r = stock(Z502_GRADE_LIVE_1, in, out);
    const uint32_t number = live_number(info_1(in));
    uint8_t *const a = number ? output(out, 1u, LIVE_MATRIX + 18u) : 0;
    matrix(number, a ? a + LIVE_MATRIX : 0);
    return r;
}

uint64_t fx_z502_lut_grade_live_1b(void *in, void *const *out)
{
    const uint64_t r = stock(Z502_GRADE_LIVE_1B, in, out);
    const uint32_t number = live_number(info_1(in));
    uint8_t *const a = number ? output(out, 1u, LIVE_MATRIX + 18u) : 0, *const b = number ? output(out, 2u, SECOND_MATRIX + 18u) : 0;
    matrix(number, a ? a + LIVE_MATRIX : 0);
    matrix(number, b ? b + SECOND_MATRIX : 0);
    return r;
}

/* Another grade, or none again: ask the camera to write its tables, for as many pictures as it takes, it may write only
 * a part of them for each. If it does not, the next time it writes them for a reason of its own does it. */
static uint64_t live_2(uint32_t step, void *in, void *const *out, uint32_t outputs)
{
    static Has has[2];
    static uint32_t wanted, tries;
    const uint32_t number = live_number(word((uint64_t)(uintptr_t)in + LIVE_2_INFO));
    int missing = 0;
    for (uint32_t i = 0; i < outputs; ++i) missing |= has[i].curves != number || has[i].chroma != number;
    if (number != wanted || !missing) { wanted = number; tries = 0u; }
    if (!missing && !number) return stock(step, in, out);

    const Layout *const layout[2] = {&live_layout, &second_layout};
    uint8_t *at[2] = {0, 0};
    for (uint32_t i = 0; i < outputs; ++i) {
        at[i] = output(out, i, layout[i]->flags + FLAGS);
        if (at[i]) clear(at[i], layout[i]);     /* the camera does the same first: they never are those of before */
    }
    uint8_t *const everything = missing && tries < TRIES && fw_writable((uint64_t)(uintptr_t)in + LIVE_ALL, 1u)
                                    ? (uint8_t *)in + LIVE_ALL : 0;
    const uint8_t own = everything ? *everything : 0u;
    if (everything) { *everything = 1u; ++tries; }
    const uint64_t r = stock(step, in, out);
    if (everything) *everything = own;
    for (uint32_t i = 0; i < outputs; ++i) if (at[i]) tables(number, at[i], layout[i], has + i);
    if (number) fx_lut_grade_frame();
    return r;
}
uint64_t fx_z502_lut_grade_live_2(void *in, void *const *out) { return live_2(Z502_GRADE_LIVE_2, in, out, 1u); }
uint64_t fx_z502_lut_grade_live_2b(void *in, void *const *out) { return live_2(Z502_GRADE_LIVE_2B, in, out, 2u); }

/* ---- photos ----
 * Several can be on their way at once, and all their tables are written every time. The first step decides which
 * grade a photo gets, so that it never has the matrix of one and the curves of another. */
typedef struct { _Atomic uint64_t photo; _Atomic uint32_t number; } Decided;
static Decided decided[2][PHOTOS];
static _Atomic uint32_t next[2];

/* `front`: where that stage has its picture. The back stage has it at the start and nothing there. */
static uint64_t photo_of(void *in, uint32_t front, uint32_t *stage)
{
    const uint64_t back = word((uint64_t)(uintptr_t)in);
    *stage = back ? 1u : 0u;
    return back ? back : word((uint64_t)(uintptr_t)in + front);
}
static uint32_t photo_number(uint64_t photo, uint32_t stage)
{
    const uint32_t number = photo ? fx_lut_grade_now() : 0u;
    if (!number) return 0u;
    if (!heif(word(photo + (stage ? BACK_INFO : LIVE_INFO)), stage ? BACK_KIND : LIVE_KIND)) return number;
    if (stage) fx_lut_grade_photo(COLOR_LUT_SKIP_FORMAT);
    return 0u;
}

uint64_t fx_z502_lut_grade_photo_1(void *in, void *const *out)
{
    uint32_t stage, i = 0u;
    const uint64_t photo = photo_of(in, FRONT_1, &stage), r = stock(Z502_GRADE_PHOTO_1, in, out);
    uint32_t number = photo_number(photo, stage);
    uint8_t *const at = number ? output(out, 1u, PHOTO_MATRIX + 18u) : 0;
    if (!at) number = 0u;
    if (photo) {
        while (i < PHOTOS && atomic_load(&decided[stage][i].photo) != photo) ++i;
        if (i == PHOTOS) i = atomic_fetch_add(&next[stage], 1u) % PHOTOS;
        atomic_store(&decided[stage][i].photo, 0u);
        atomic_store(&decided[stage][i].number, number);
        atomic_store(&decided[stage][i].photo, photo);
    }
    matrix(number, at ? at + PHOTO_MATRIX : 0);
    return r;
}

uint64_t fx_z502_lut_grade_photo_2(void *in, void *const *out)
{
    uint32_t stage, number = UNKNOWN;
    const uint64_t photo = photo_of(in, FRONT_2, &stage);
    for (uint32_t i = 0; photo && i < PHOTOS; ++i)
        if (atomic_load(&decided[stage][i].photo) == photo) number = atomic_load(&decided[stage][i].number);
    if (number == UNKNOWN) number = photo_number(photo, stage);
    uint8_t *const at = number ? output(out, 0u, photo_layout.flags + FLAGS) : 0;
    if (at) clear(at, &photo_layout);
    const uint64_t r = stock(Z502_GRADE_PHOTO_2, in, out);
    if (at) {
        Has has = {UNKNOWN, UNKNOWN};
        tables(number, at, &photo_layout, &has);
        if (stage) fx_lut_grade_photo(has.curves == number && has.chroma == number ? COLOR_LUT_SKIP_NONE : COLOR_LUT_SKIP_MEMORY);
    }
    return r;
}

uint32_t fx_lut_grade_place(void)
{
    static const struct { uint32_t site, stock; } places[] = {Z502_GRADE_PLACES};
    for (uint32_t i = 0; i < sizeof(places) / sizeof(places[0]); ++i) {
        const uint32_t reason = fw_route(places[i].site, places[i].stock);
        if (reason != FW_ROUTE_READY) return reason;
    }
    return COLOR_LUT_READY;
}
