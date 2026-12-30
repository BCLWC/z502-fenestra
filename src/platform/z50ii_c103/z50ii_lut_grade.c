/* A grade of camera.color.lut on Z50II C1.03: goes into the settings of the colour hardware each time the camera has
 * computed them. Step 1 gives the matrix, step 2 the curves and the hue sectors. Live view has one or two outputs. A
 * photo runs through two stages, "front" and "back", which share their functions.
 * After z52-fxcore by Wayne-u (https://github.com/Wayne-u/z52-fxcore, runtime/drivers/z52_isp_mipu*.c), used with permission,
 * with the addresses and layouts of this camera. See NOTICE. */
#include <stdatomic.h>
#include "firmware.h"
#include "color_lut.h"
#include "lut_grade.h"
#include "lut_pair.h"
#include "boot_report.h"
#include "fenestra_memory.h"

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
enum { CURVES = 0x9deu, CURVE_BYTES = 0x82u, CHROMA_BYTES = 0x80u, FLAGS = 17u, CURVE_FLAG = 14u };     /* 14, 15, 16 */
/* The hue sectors are there twice: six rows of 32 numbers, after each row the same row of the other set. The flags take
 * turns in the same way: 0, 2, .. 10 and 1, 3, .. 11. The camera makes the first set from the Picture Control and the
 * second from the first, each only when it has a reason to. The hardware mixes what both give, how much of each depends
 * on the picture: a grade in one of them alone comes out weaker, and never twice the same. So both get it. */
enum { SETS = 2u, SET_BYTES = 0x40u };
/* the inputs */
enum { FRONT_1 = 0x30u, FRONT_2 = 0x40u,      /* where the front stage has its picture */
       LIVE_2_INFO = 8u,        /* step 2 of live view has the settings of the picture right there, and a number in place of the picture */
       LIVE_INFO = 0xa58u, LIVE_KIND = 0x3c0u, BACK_INFO = 0x590u, BACK_KIND = 0x2f4u, KIND_HEIF = 1u,
       KIND_HIGH_SPEED = 3u };  /* the first word of BACK_INFO: C15, C30 and faster. The camera itself decides by it */
/* Before the first step the camera turns the Picture Control into numbers. It reads a record for that, only these parts:
 * twenty values, and which Picture Control it is. The stock ones are in the firmware as they are delivered. */
enum { BASE_VALUES = 0x20u, BASE_ID = 0x110u, BASE_BYTES = 0x158u, STOCK_ID = 0u, STOCK_VALUES = 0x1cu, VALUES = 20u,
       STOCK_BYTES = STOCK_VALUES + 4u * VALUES, NEUTRAL_ID = 0x3c2u, VALUE_MAX = 0xffu };
/* Step 2 has the user's own tone curve, if the Picture Control has one. Beside it it reads only these from the settings
 * of the picture: a block that has them and no curve takes their place. */
enum { LIVE_CURVE = 0x4e8u, LIVE_ALSO = 0xd24u, LIVE_BLOCK = 0xd28u,
       BACK_CURVE = 0x418u, BACK_ALSO_1 = 0xb8u, BACK_ALSO_2 = 0x12du, BACK_ALSO_3 = 0x289cu, BACK_BLOCK = 0x28a0u };
#define UNKNOWN UINT32_MAX     /* not an enum: those are signed on Windows */
/* Step 2 of live view has its tables in four groups, one has its turn with each picture (0: all, live view starts). A
 * group is computed only if the settings differ from those of the last picture, a record with a part for each group.
 * These bytes of it are compared and nothing else. */
enum { LIVE_LAST = 0x28u, LIVE_ALL = 0x38u, LIVE_TURN = 0x3cu, TURNS = 4u, CHROMA_TURN = 3u, CURVES_TURN = 4u, LAST_BYTES = 0x218u };
static const uint16_t chroma_reasons[] = {0x13au, 0x14cu, 0x14fu}, curve_reasons[] = {0x1d2u};
enum { REASONS = 3u, TRIES = 8u, PHOTOS = 64u };       /* a burst can have many on their way */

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
typedef struct { uint32_t curves, chroma[SETS]; } Has;
static int all(const uint8_t *flags, uint32_t first, uint32_t step, uint32_t n)
{
    uint32_t set = 0u;
    for (uint32_t i = 0; i < n; ++i) set += flags[first + step * i] != 0u;
    return set == n ? 1 : set ? -1 : 0;
}
static void tables(uint32_t number, uint8_t *out, const Layout *l, Has *has)
{
    uint8_t *const block = out + l->block, *const flags = out + l->flags;
    const int curves = all(flags, CURVE_FLAG, 1u, 3u);
    const ColorLutGrade *g = fx_lut_grade_take(number);
    if (g && curves > 0)
        for (uint32_t k = 0; k < 3u; ++k) fx_lut_grade_curve(g, k, (uint16_t *)(void *)(block + CURVES + k * CURVE_BYTES));
    if (curves) has->curves = curves > 0 && (g || !number) ? number : UNKNOWN;
    for (uint32_t set = 0; set < SETS; ++set) {
        const int chroma = all(flags, set, SETS, 6u);
        if (g && chroma > 0) {
            int16_t *rows[6];
            for (uint32_t k = 0; k < 6u; ++k) rows[k] = shorts(block + set * SET_BYTES + k * CHROMA_BYTES);
            fx_lut_grade_chroma(g, rows);
        }
        if (chroma) has->chroma[set] = chroma > 0 && (g || !number) ? number : UNKNOWN;
    }
    if (g) fx_lut_grade_give(g);
}

static int has_chroma(const Has *has, uint32_t number) { return has->chroma[0] == number && has->chroma[1] == number; }

/* ---- the Neutral Picture Control ---- */
static int neutral_record(uint32_t record[BASE_BYTES / 4u])
{
    const volatile uint32_t *from = (const volatile uint32_t *)(const volatile void *)fw_view(Z502_GRADE_NEUTRAL, STOCK_BYTES);
    if (!from || from[STOCK_ID] != NEUTRAL_ID) return 0;
    memset(record, 0, BASE_BYTES);
    record[BASE_ID / 4u] = NEUTRAL_ID;
    for (uint32_t i = 0; i < VALUES; ++i) {
        const uint32_t v = from[STOCK_VALUES / 4u + i];
        if (v > VALUE_MAX) return 0;
        record[BASE_VALUES / 4u + i] = v;
    }
    return 1;
}
static uint64_t base(const void *record, void *const out[3], int neutral)
{
    uint32_t other[BASE_BYTES / 4u];
    if (neutral && neutral_record(other)) record = other;
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    return ((uint64_t (*)(const void *, void *, void *, void *))(uintptr_t)Z502_GRADE_BASE)(record, out[0], out[1], out[2]);
#else
    uint64_t fx_test_base(const void *record, void *const out[3]);
    return fx_test_base(record, out);
#endif
}

/* A block without a curve, for the pointer at `at`, which belongs to the caller of the step and comes back afterwards.
 * `info`: what the camera would read. The block is its own way there too, the pointer to it has a place that nobody reads. */
typedef struct { uint64_t *at, old; _Atomic uint32_t *busy; } Without;
static uint64_t live_block[LIVE_BLOCK / 8u], photo_block[BACK_BLOCK / 8u + 1u];
static _Atomic uint32_t live_busy, photo_busy;
static void without_curve(Without *v, void *in, uint32_t at, uint64_t info, int back)
{
    static const uint16_t live_also[] = {LIVE_ALSO}, back_also[] = {BACK_ALSO_1, BACK_ALSO_2, BACK_ALSO_3};
    const int live = at == LIVE_2_INFO;
    uint64_t *const block = live ? live_block : photo_block;
    _Atomic uint32_t *const busy = live ? &live_busy : &photo_busy;
    const uint16_t *const also = back ? back_also : live_also;
    if (!info || !word(info + (back ? BACK_CURVE : LIVE_CURVE)) || atomic_exchange(busy, 1u)) return;
    for (uint32_t i = 0; i < (back ? 3u : 1u); ++i) {
        const volatile uint8_t *p = fw_view(info + (also[i] & ~3u), 4u);
        if (!p) { atomic_store(busy, 0u); return; }
        for (uint32_t k = 0; k < 4u; ++k) ((uint8_t *)block)[(also[i] & ~3u) + k] = p[k];
    }
    if (!live) block[(back ? BACK_INFO : LIVE_INFO) / 8u] = (uint64_t)(uintptr_t)block;
    *v = (Without){(uint64_t *)(void *)((uint8_t *)in + at), 0u, busy};
    v->old = *v->at;
    *v->at = (uint64_t)(uintptr_t)block;
}
static void with_curve(const Without *v)
{
    if (!v->busy) return;
    *v->at = v->old;
    atomic_store(v->busy, 0u);
}

static void clear(uint8_t *out, const Layout *l) { for (uint32_t i = 0; i < FLAGS; ++i) out[l->flags + i] = 0u; }

/* ---- live view, one task ---- */
static uint32_t live_number(uint64_t info)
{
    const uint32_t number = fx_lut_grade_is_live() ? fx_lut_grade_shown() : 0u;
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

/* a group whose turn it is gets a reason to be computed, as if a setting had changed */
typedef struct { uint8_t *at[2u * REASONS]; uint32_t n; } Nudge;
static void nudge(Nudge *v, uint8_t *last, const uint16_t *reasons, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t *const at = last + reasons[i];
        *at = (uint8_t)~*at;
        v->at[v->n++] = at;
    }
}

/* Another grade, or none again: the camera computes the two groups once more, each when it has its turn, like after a
 * change of the Picture Control. Never its "write everything": that is for the start of live view, sets back what goes
 * on from picture to picture and loads all tables at once. If a group does not come, the next time the camera writes it
 * for a reason of its own does it. */
static uint64_t live_2(uint32_t step, void *in, void *const *out, uint32_t outputs)
{
    static Has has[2];
    static uint32_t wanted, chroma_tries, curve_tries;
    const uint32_t number = live_number(word((uint64_t)(uintptr_t)in + LIVE_2_INFO));
    int chroma = 0, curves = 0;
    for (uint32_t i = 0; i < outputs; ++i) { chroma |= !has_chroma(has + i, number); curves |= has[i].curves != number; }
    if (number != wanted) { wanted = number; chroma_tries = curve_tries = 0u; }
    const uint32_t everything = ((const uint8_t *)in)[LIVE_ALL];
    if (!chroma && !curves && !number) { fx_z502_boot_report_live(0u, 0u, everything); return stock(step, in, out); }

    const Layout *const layout[2] = {&live_layout, &second_layout};
    uint8_t *at[2] = {0, 0};
    for (uint32_t i = 0; i < outputs; ++i) {
        at[i] = output(out, i, layout[i]->flags + FLAGS);
        if (at[i]) clear(at[i], layout[i]);     /* the camera does the same first: they never are those of before */
    }
    Nudge v = {.n = 0u};
    uint32_t groups = 0u;
    const uint32_t turn = *(const uint32_t *)(const void *)((const uint8_t *)in + LIVE_TURN);
    const int start = !turn || turn > TURNS;
    const uint64_t last = word((uint64_t)(uintptr_t)in + LIVE_LAST);
    if (last && fw_writable(last, LAST_BYTES)) {
        uint8_t *const p = (uint8_t *)(uintptr_t)last;
        if (chroma && (start || turn == CHROMA_TURN) && chroma_tries < TRIES) { ++chroma_tries; ++groups; nudge(&v, p, chroma_reasons, 3u); }
        if (curves && (start || turn == CURVES_TURN) && curve_tries < TRIES) { ++curve_tries; ++groups; nudge(&v, p, curve_reasons, 1u); }
    }
    Without w = {0};
    if (fx_lut_grade_neutral(number)) without_curve(&w, in, LIVE_2_INFO, word((uint64_t)(uintptr_t)in + LIVE_2_INFO), 0);
    const uint64_t r = stock(step, in, out);
    with_curve(&w);
    for (uint32_t i = 0; i < v.n; ++i) *v.at[i] = (uint8_t)~*v.at[i];
    for (uint32_t i = 0; i < outputs; ++i) if (at[i]) tables(number, at[i], layout[i], has + i);
    if (number) fx_lut_grade_frame();
    fx_z502_boot_report_live(number, groups, everything);
    return r;
}
uint64_t fx_z502_lut_grade_live_2(void *in, void *const *out) { return live_2(Z502_GRADE_LIVE_2, in, out, 1u); }
uint64_t fx_z502_lut_grade_live_2b(void *in, void *const *out) { return live_2(Z502_GRADE_LIVE_2B, in, out, 2u); }

/* ---- photos ----
 * Several can be on their way at once, and all their tables are written every time. The first step decides which
 * grade a photo gets, so that it never has the matrix of one and the curves of another. */
typedef struct { _Atomic uint64_t photo; _Atomic uint32_t number, instead; } Decided;     /* instead: of the table */
static Decided decided[2][PHOTOS];
static _Atomic uint32_t next[2];

/* `front`: where that stage has its picture. The back stage has it at the start and nothing there. */
static uint64_t photo_of(void *in, uint32_t front, uint32_t *stage)
{
    const uint64_t back = word((uint64_t)(uintptr_t)in);
    *stage = back ? 1u : 0u;
    return back ? back : word((uint64_t)(uintptr_t)in + front);
}
static int high_speed(uint64_t photo)
{
    const uint64_t info = word(photo + BACK_INFO);
    const volatile uint8_t *p = info && !(info & 3u) ? fw_view(info, 4u) : 0;
    return p && *(const volatile uint32_t *)(const volatile void *)p == KIND_HIGH_SPEED;
}
/* A photo that comes soon after another one, or while one is in the encoder. The slower bursts have no mark of their own,
 * and several photos in a row would wait for each other's table: the first gets the table, the others what live view has.
 * Two cores need about half a second for a photo. While they do, "soon" is less; one in the encoder counts in any case.
 * The camera asks more than once for a photo, and has it at the same place each time: the answer stays for a while. */
enum { SOON_MS = 1500u, SOON_PAIR_MS = 500u, SAME_MS = 400u, ASKED = 16u };
typedef struct { _Atomic uint64_t photo, at; _Atomic uint32_t soon; } Asked;
static Asked asked[ASKED];
static _Atomic uint32_t asked_next;
static _Atomic uint64_t asked_last;
static int soon(uint64_t photo)
{
    const uint64_t rate = fw_rate() / 1000u, at = fw_ticks();
    uint32_t i = 0u;
    if (!rate) return 0;
    while (i < ASKED && atomic_load(&asked[i].photo) != photo) ++i;
    if (i < ASKED && at - atomic_load(&asked[i].at) < SAME_MS * rate) return atomic_load(&asked[i].soon) != 0u;
    if (i == ASKED) i = atomic_fetch_add(&asked_next, 1u) % ASKED;
    const uint64_t last = atomic_exchange(&asked_last, at);
    /* it may have waited for the encoder longer than the short limit: what it has by now, it keeps */
    if (atomic_load(&asked[i].photo) == photo && atomic_load(&asked[i].soon) && at - atomic_load(&asked[i].at) < SOON_MS * rate) return 1;
    const uint32_t is = (last && at - last < (fx_lut_pair_steady() ? SOON_PAIR_MS : SOON_MS) * rate) || fx_z502_photo_ms() == 1u;
    atomic_store(&asked[i].photo, 0u);
    atomic_store(&asked[i].at, at);
    atomic_store(&asked[i].soon, is);
    atomic_store(&asked[i].photo, photo);
    return is != 0u;
}
/* A table takes longer for each picture than the camera has at 15 or 30 a second, or in any burst. Such photos get what
 * live view has, if there is something, and the encoder leaves them alone. */
static int photo_heif(uint64_t photo, uint32_t stage)
{
    return heif(word(photo + (stage ? BACK_INFO : LIVE_INFO)), stage ? BACK_KIND : LIVE_KIND);
}
static uint32_t photo_wants(uint64_t photo, uint32_t stage)
{
    const uint32_t number = photo ? fx_lut_grade_now() : 0u;
    if (number || !photo || !stage || !fx_color_lut_wanted()) return number;
    const int is = soon(photo);         /* counts every photo */
    return is || high_speed(photo) ? fx_lut_grade_shown() : 0u;
}
static uint32_t photo_number(uint64_t photo, uint32_t stage)
{
    const uint32_t number = photo_wants(photo, stage);
    if (!number || !photo_heif(photo, stage)) return number;
    if (stage) fx_lut_grade_photo(COLOR_LUT_SKIP_FORMAT);
    return 0u;
}
/* `number`: the grade that the photo gets. Without one it is the encoder that gives it its colours, if there is a table. */
static int photo_neutral(uint64_t photo, uint32_t stage, uint32_t number)
{
    return photo && (number ? fx_lut_grade_neutral(number) : fx_color_lut_neutral()) && !photo_heif(photo, stage);
}

/* The registers of the camera at the two places. Front: x20 is 0 for a photo, x21 the picture. Back: x22 the photo. */
__attribute__((used)) uint64_t fx_z502_lut_grade_base_front_of(const void *record, void *a, void *b, void *c, uint64_t x20, uint64_t picture);
__attribute__((used)) uint64_t fx_z502_lut_grade_base_back_of(const void *record, void *a, void *b, void *c, uint64_t photo);
uint64_t fx_z502_lut_grade_base_front_of(const void *record, void *a, void *b, void *c, uint64_t x20, uint64_t picture)
{
    void *const out[3] = {a, b, c};
    return base(record, out, x20 ? fx_lut_grade_neutral(live_number(word(picture + LIVE_INFO)))
                                 : photo_neutral(picture, 0u, photo_wants(picture, 0u)));
}
uint64_t fx_z502_lut_grade_base_back_of(const void *record, void *a, void *b, void *c, uint64_t photo)
{
    void *const out[3] = {a, b, c};
    return base(record, out, photo_neutral(photo, 1u, photo_wants(photo, 1u)));
}
#if defined(__aarch64__) && defined(FX_FREESTANDING)
__attribute__((naked)) void fx_z502_lut_grade_base_front(void) { __asm__("mov x4, x20\n\tmov x5, x21\n\tb fx_z502_lut_grade_base_front_of"); }
__attribute__((naked)) void fx_z502_lut_grade_base_back(void) { __asm__("mov x4, x22\n\tb fx_z502_lut_grade_base_back_of"); }
#endif

uint64_t fx_z502_lut_grade_photo_1(void *in, void *const *out)
{
    uint32_t stage, i = 0u;
    const uint64_t photo = photo_of(in, FRONT_1, &stage), r = stock(Z502_GRADE_PHOTO_1, in, out);
    const int table = fx_color_lut_wanted();
    uint32_t number = photo_number(photo, stage);
    uint8_t *const at = number ? output(out, 1u, PHOTO_MATRIX + 18u) : 0;
    if (!at) number = 0u;
    if (photo) {
        while (i < PHOTOS && atomic_load(&decided[stage][i].photo) != photo) ++i;
        if (i == PHOTOS) i = atomic_fetch_add(&next[stage], 1u) % PHOTOS;
        atomic_store(&decided[stage][i].photo, 0u);
        atomic_store(&decided[stage][i].number, number);
        atomic_store(&decided[stage][i].instead, number && table);
        if (stage && table) fx_z502_boot_report_photo(number ? PHOTO_HARDWARE : PHOTO_TABLE);
        atomic_store(&decided[stage][i].photo, photo);
    }
    matrix(number, at ? at + PHOTO_MATRIX : 0);
    return r;
}

static const Decided *decided_for(uint64_t photo, uint32_t stage)
{
    for (uint32_t i = 0; photo && i < PHOTOS; ++i) if (atomic_load(&decided[stage][i].photo) == photo) return &decided[stage][i];
    return 0;
}
static uint32_t number_of(uint64_t photo, uint32_t stage)
{
    const Decided *d = decided_for(photo, stage);
    return d ? atomic_load(&d->number) : UNKNOWN;
}
/* For photos that got a grade in place of the table. What the others get is what is in use when they are encoded. */
int fx_lut_grade_has(uint64_t photo)
{
    const Decided *d = decided_for(photo, 1u);
    if (d && atomic_load(&d->instead)) return 1;
    if (!photo || !high_speed(photo)) return 0;
    return d ? atomic_load(&d->number) != 0u : photo_number(photo, 1u) != 0u;
}

uint64_t fx_z502_lut_grade_photo_2(void *in, void *const *out)
{
    uint32_t stage;
    const uint64_t photo = photo_of(in, FRONT_2, &stage);
    uint32_t number = number_of(photo, stage);
    if (number == UNKNOWN) number = photo_number(photo, stage);
    uint8_t *const at = number ? output(out, 0u, photo_layout.flags + FLAGS) : 0;
    if (at) clear(at, &photo_layout);
    Without w = {0};
    if (photo_neutral(photo, stage, number))
        without_curve(&w, in, stage ? 0u : FRONT_2, word(photo + (stage ? BACK_INFO : LIVE_INFO)), stage != 0u);
    const uint64_t r = stock(Z502_GRADE_PHOTO_2, in, out);
    with_curve(&w);
    if (at) {
        Has has = {UNKNOWN, {UNKNOWN, UNKNOWN}};
        tables(number, at, &photo_layout, &has);
        if (stage) fx_lut_grade_photo(has.curves == number && has_chroma(&has, number) ? COLOR_LUT_SKIP_NONE : COLOR_LUT_SKIP_MEMORY);
    }
    return r;
}

typedef struct { uint32_t site, stock; } Route;
static uint32_t routes(const Route *r, uint32_t n)
{
    for (; n; --n, ++r) {
        const uint32_t reason = fw_route(r->site, r->stock);
        if (reason != FW_ROUTE_READY) return reason;
    }
    return COLOR_LUT_READY;
}
uint32_t fx_lut_grade_place(void)
{
    static const Route places[] = {Z502_GRADE_PLACES};
    return routes(places, sizeof(places) / sizeof(places[0]));
}
uint32_t fx_lut_grade_base_place(void)
{
    static const Route places[] = {Z502_GRADE_BASE_PLACES};
    uint32_t record[BASE_BYTES / 4u];
    return neutral_record(record) ? routes(places, sizeof(places) / sizeof(places[0])) : COLOR_LUT_FAILED;
}
