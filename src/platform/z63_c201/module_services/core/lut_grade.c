/* How a grade goes on top of the camera's own colour settings. The arithmetic is that of z52-fxcore by Wayne-u
 * (https://github.com/Wayne-u/z52-fxcore, runtime/drivers/z52_isp_mipu.c), used with permission. See NOTICE. */
#include "lut_grade.h"
#include <stdatomic.h>

/* What the registers hold: 13 signed bits for the matrix, 10 for the hue sectors. One more and the number turns negative. */
enum { PLACES = 4u, TOP = 4095, MATRIX_MAX = 4095, CHROMA_MAX = 511 };

static int32_t clamp(int32_t v, int32_t limit) { return v < -limit ? -limit : v > limit ? limit : v; }
static int32_t rounded(int32_t v, uint32_t shift)
{
    const int32_t half = 1 << (shift - 1u);
    return v < 0 ? -((-v + half) >> shift) : (v + half) >> shift;
}

int fx_lut_grade_valid(const ColorLutGrade *g)
{
    if (g->reserved0 || g->reserved1 || !(g->flags & COLOR_LUT_GRADE_VALID) ||
        (g->flags & ~(uint32_t)(COLOR_LUT_GRADE_VALID | COLOR_LUT_GRADE_MONO))) return 0;
    for (uint32_t i = 0; i < 9u; i += 3u) {
        const int32_t a = g->matrix[i], b = g->matrix[i + 1u], c = g->matrix[i + 2u];
        if (a != clamp(a, MATRIX_MAX) || b != clamp(b, MATRIX_MAX) || c != clamp(c, MATRIX_MAX) || a + b + c != 1024) return 0;
    }
    for (uint32_t k = 0; k < 3u; ++k)
        for (uint32_t i = 0; i < 65u; ++i) if (g->curve[k][i] > TOP) return 0;
    for (uint32_t k = 0; k < 6u; ++k)
        for (uint32_t i = 0; i < 32u; ++i)
            if (g->chroma[k][i] != clamp(g->chroma[k][i], CHROMA_MAX)) return 0;
    return 1;
}

/* first the camera's, then the grade's; the rows keep their sum, so grey stays grey */
void fx_lut_grade_matrix(const ColorLutGrade *g, int16_t matrix[9])
{
    int32_t own[9];
    for (uint32_t i = 0; i < 9u; ++i) own[i] = matrix[i];
    for (uint32_t r = 0; r < 9u; r += 3u) {
        int32_t v[3], rest = 1024;
        uint32_t largest = 0u;
        for (uint32_t c = 0; c < 3u; ++c) {
            v[c] = clamp(rounded(g->matrix[r] * own[c] + g->matrix[r + 1u] * own[3u + c] + g->matrix[r + 2u] * own[6u + c], 10u), MATRIX_MAX);
            rest -= v[c];
            if ((v[c] < 0 ? -v[c] : v[c]) > (v[largest] < 0 ? -v[largest] : v[largest])) largest = c;
        }
        v[largest] = clamp(v[largest] + rest, MATRIX_MAX);
        for (uint32_t c = 0; c < 3u; ++c) matrix[r + c] = (int16_t)v[c];
    }
}

void fx_lut_grade_curve(const ColorLutGrade *g, uint32_t channel, uint16_t curve[65])
{
    const uint16_t *t = g->curve[channel];
    for (uint32_t i = 0; i < 65u; ++i) {
        const uint32_t x = curve[i], at = x >> 6, part = x & 63u;
        curve[i] = x >= (uint32_t)TOP ? t[64] : (uint16_t)((t[at] * (64u - part) + t[at + 1u] * part + 32u) >> 6);
    }
}

void fx_lut_grade_chroma(const ColorLutGrade *g, int16_t *const rows[6])
{
    for (uint32_t i = 0; i < 32u; ++i) {
        int32_t own[6], out[6];
        for (uint32_t k = 0; k < 6u; ++k) own[k] = rows[k][i];
        for (uint32_t k = 0; k < 6u; k += 2u) {
            const int32_t p = g->chroma[k][i], q = g->chroma[k + 1u][i];
            out[k] = rounded(p * own[0] + q * own[2], 8u);
            out[k + 1u] = rounded(p * own[1] + q * own[3], 8u);
        }
        out[4] += own[4];
        out[5] += own[5];
        for (uint32_t k = 0; k < 6u; ++k)       /* without colour there is nothing left to turn */
            rows[k][i] = (int16_t)(g->flags & COLOR_LUT_GRADE_MONO ? (k == 0u || k == 3u ? 256 : 0)
                                                                   : clamp(out[k], CHROMA_MAX));
    }
}

/* ---- which one is in use ----
 * A place is written only while its number is 0, and its number becomes 0 only while nobody reads it. A reader counts
 * itself first and looks at the number afterwards. Four places: a photo between its two steps finds its grade again
 * although another one was chosen meanwhile. Photos and live view have the same one, or live view has its own. */
typedef struct { _Atomic uint32_t number, readers; ColorLutGrade grade; } Place;
static Place places[PLACES];
static _Atomic uint32_t now, shown, live, photos, frames, skipped, last_skip;
static uint32_t numbers;                        /* the last number, belongs to the request */

static FxResult keep(const ColorLutGrade *g)
{
    const uint32_t used = atomic_load(&now), seen = atomic_load(&shown);
    Place *free = 0;
    uint32_t oldest = 0u;
    for (uint32_t i = 0; i < PLACES; ++i) {
        const uint32_t n = atomic_load(&places[i].number);
        if ((n && (n == used || n == seen)) || atomic_load(&places[i].readers)) continue;
        if (!free || numbers - n > oldest) { free = places + i; oldest = numbers - n; }
    }
    if (!free) return FX_BUSY;
    const uint32_t old = atomic_exchange(&free->number, 0u);
    if (atomic_load(&free->readers)) {          /* somebody came in between */
        atomic_store(&free->number, old);
        return FX_BUSY;
    }
    free->grade = *g;
    if (!++numbers) ++numbers;
    atomic_store(&free->number, numbers);
    return FX_OK;
}

FxResult fx_lut_grade_set(const ColorLutGrade *g)
{
    const FxResult r = g ? keep(g) : FX_OK;
    if (r != FX_OK) return r;
    if (!g) atomic_store(&live, 0u);
    atomic_store(&now, g ? numbers : 0u);
    atomic_store(&shown, g ? numbers : 0u);
    return FX_OK;
}

FxResult fx_lut_grade_show(const ColorLutGrade *g)
{
    const FxResult r = keep(g);
    if (r == FX_OK) atomic_store(&shown, numbers);
    return r;
}

void fx_lut_grade_no_photos(void)
{
    if (atomic_exchange(&now, 0u) != atomic_load(&shown)) return;
    atomic_store(&shown, 0u);
    atomic_store(&live, 0u);
}

void fx_lut_grade_live(int on) { atomic_store(&live, on ? 1u : 0u); }
int fx_lut_grade_is_live(void) { return atomic_load(&shown) && atomic_load(&live); }
uint32_t fx_lut_grade_now(void) { return atomic_load(&now); }
uint32_t fx_lut_grade_shown(void) { return atomic_load(&shown); }

const ColorLutGrade *fx_lut_grade_take(uint32_t number)
{
    for (uint32_t i = 0; number && i < PLACES; ++i) {
        if (atomic_load(&places[i].number) != number) continue;
        atomic_fetch_add(&places[i].readers, 1u);
        if (atomic_load(&places[i].number) == number) return &places[i].grade;
        atomic_fetch_sub(&places[i].readers, 1u);
    }
    return 0;
}

void fx_lut_grade_give(const ColorLutGrade *g)
{
    for (uint32_t i = 0; i < PLACES; ++i) if (g == &places[i].grade) atomic_fetch_sub(&places[i].readers, 1u);
}

int fx_lut_grade_neutral(uint32_t number)
{
    const ColorLutGrade *g = fx_lut_grade_take(number);
    const int r = g && g->flags & LUT_GRADE_NEUTRAL;
    if (g) fx_lut_grade_give(g);
    return r;
}

void fx_lut_grade_count(LutGradeCount *out)
{
    *out = (LutGradeCount){atomic_load(&photos), atomic_load(&frames), atomic_load(&skipped), atomic_load(&last_skip)};
}
void fx_lut_grade_photo(uint32_t skip)
{
    atomic_fetch_add(skip ? &skipped : &photos, 1u);
    atomic_store(&last_skip, skip);
}
void fx_lut_grade_frame(void) { atomic_fetch_add(&frames, 1u); }
