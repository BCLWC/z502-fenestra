/* Part of z50ii_color_lut_host.c: grades, with a make-believe camera that prepares its colour hardware like the real one. */
#include "lut_grade.h"
uint64_t fx_z502_lut_grade_live_1(void *, void *const *), fx_z502_lut_grade_live_1b(void *, void *const *);
uint64_t fx_z502_lut_grade_live_2(void *, void *const *), fx_z502_lut_grade_live_2b(void *, void *const *);
uint64_t fx_z502_lut_grade_photo_1(void *, void *const *), fx_z502_lut_grade_photo_2(void *, void *const *);

/* what one output of the hardware has loaded */
typedef struct { int16_t matrix[9]; uint16_t curve[3][65]; int16_t chroma[6][32], first[6][32]; } Colours;       /* first: the other set of hue sectors */
static const uint32_t block_1[3] = {0x1ea, 0x26, 0x3ae}, block_2[3] = {0x794, 0, 0x87c}, flag_2[3] = {0x3c6d, 0x34d0, 0x3d5a};
enum { MAIN, SECOND, PHOTO, STEP_1 = 0x410, STEP_2 = 0x3d80 };
static Colours own;                             /* what the camera wants itself, for live view and photos */
static _Atomic uint32_t steps, forced;          /* forced: groups computed without a reason of the camera */
static _Thread_local uint32_t phase, fresh;     /* fresh: the camera has a reason of its own to write */
static _Thread_local int idle;                  /* a step that does nothing at all */
static _Thread_local uint32_t only;             /* 1 or 2: the camera has a reason for this set of hue sectors, not for the other */

static void write_1(uint8_t *out, int which) { memcpy(out + block_1[which], own.matrix, 18); }
/* The settings of the last picture and of this one, a part for each group. The camera's are all 0 here. */
enum { RECORD = 0x218, GROUP = 0x86 };
static _Thread_local _Alignas(8) uint8_t record[2][RECORD];
static int differs(const uint8_t *last, uint32_t turn) {
    return turn == 3 ? last[0x13a] && last[0x14c] && last[0x14f] : last[0x1d2] != 0;
}
static void write_2(uint8_t *out, int which, int everything, const uint8_t *last) {
    uint8_t *b = out + block_2[which], *f = out + flag_2[which];
    memset(f, 0, 22);
    const int chroma = last && differs(last, 3), curves = last && differs(last, 4);
    if ((!phase || phase == 4) && (everything || fresh || curves)) { for (int k = 0; k < 3; ++k) memcpy(b + 0x9de + 0x82 * k, own.curve[k], 130); memset(f + 14, 1, 8); }
    if ((!phase || phase == 3) && (everything || fresh || chroma)) {
        for (int k = 0; k < 6; ++k) { memcpy(b + 0x80 * k, own.first[k], 64); memcpy(b + 0x40 + 0x80 * k, own.chroma[k], 64); }
        memset(f, 1, 12);
    } else if (only) for (int k = 0; k < 6; ++k) { memcpy(b + 0x40 * (only - 1) + 0x80 * k, (only == 1 ? own.first : own.chroma)[k], 64); f[2 * k + only - 1] = 1; }
}
/* What the second step finds of the settings beside its own: the user's tone curve, and the bytes that it reads there too. */
static _Thread_local uint64_t curve_seen;
static _Thread_local uint8_t also_seen[3];
static uint64_t word_at(uint64_t at_) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)at_, 8); return v; }
static void look_at_curve(uint32_t step, const void *in) {
    const uint64_t in_ = (uintptr_t)in, back = word_at(in_);
    memset(also_seen, 0, sizeof(also_seen));
    if (step == Z502_GRADE_PHOTO_2 && back) {
        const uint8_t *m = (const uint8_t *)(uintptr_t)word_at(back + 0x590);
        curve_seen = word_at((uintptr_t)m + 0x418);
        also_seen[0] = m[0xb8]; also_seen[1] = m[0x12d]; also_seen[2] = m[0x289c];
        return;
    }
    const uint64_t info = step == Z502_GRADE_PHOTO_2 ? word_at(word_at(in_ + 0x40) + 0xa58) : word_at(in_ + 8);
    curve_seen = word_at(info + 0x4e8);
    also_seen[0] = ((const uint8_t *)(uintptr_t)info)[0xd24];
}
/* the Picture Control as the camera reads it */
static _Thread_local uint32_t record_seen[21];
uint64_t fx_test_base(const void *record, void *const out[3]) {
    assert((uintptr_t)out[0] == 1 && (uintptr_t)out[1] == 2 && (uintptr_t)out[2] == 3);
    memcpy(record_seen, (const uint8_t *)record + 0x20, 80);
    memcpy(record_seen + 20, (const uint8_t *)record + 0x110, 4);
    return 9;
}
uint64_t fx_z502_lut_grade_base_front_of(const void *, void *, void *, void *, uint64_t, uint64_t);
uint64_t fx_z502_lut_grade_base_back_of(const void *, void *, void *, void *, uint64_t);

uint64_t fx_test_step(uint32_t step, void *in, void *const *out) {
    ++steps;
    if (step == Z502_GRADE_LIVE_2 || step == Z502_GRADE_LIVE_2B || step == Z502_GRADE_PHOTO_2) look_at_curve(step, in);
    if (idle) return 1;
    const uint8_t *last = 0;
    if (step == Z502_GRADE_LIVE_2 || step == Z502_GRADE_LIVE_2B) {
        uint8_t *next;
        assert(!((uint8_t *)in)[0x38]);         /* "write everything" is the camera's own */
        memcpy(&last, (uint8_t *)in + 0x28, 8); memcpy(&next, (uint8_t *)in + 0x30, 8);
        for (uint32_t g = 0; last && g < 4; ++g) {      /* a group without its turn is handed on as it is */
            if (!phase || phase == g + 1) memset(next + g * GROUP, 0, GROUP); else memcpy(next + g * GROUP, last + g * GROUP, GROUP);
        }
        if (last) forced += (!phase || phase == 3 ? differs(last, 3) : 0) + (!phase || phase == 4 ? differs(last, 4) : 0);
    }
    if (step == Z502_GRADE_LIVE_1 || step == Z502_GRADE_LIVE_1B) write_1(out[1], MAIN);
    if (step == Z502_GRADE_LIVE_1B) write_1(out[2], SECOND);
    if (step == Z502_GRADE_LIVE_2 || step == Z502_GRADE_LIVE_2B) write_2(out[0], MAIN, 0, last);
    if (step == Z502_GRADE_LIVE_2B) write_2(out[1], SECOND, 0, last);
    if (step == Z502_GRADE_PHOTO_1) write_1(out[1], PHOTO);
    if (step == Z502_GRADE_PHOTO_2) write_2(out[0], PHOTO, 1, 0);
    return 1;
}
static void hardware_1(Colours *h, const uint8_t *out, int which) { memcpy(h->matrix, out + block_1[which], 18); }
static void hardware_2(Colours *h, const uint8_t *out, int which) {
    const uint8_t *b = out + block_2[which], *f = out + flag_2[which];
    for (int k = 0; k < 3; ++k) if (f[14 + k]) memcpy(h->curve[k], b + 0x9de + 0x82 * k, 130);
    for (int k = 0; k < 6; ++k) {
        if (f[2 * k]) memcpy(h->first[k], b + 0x80 * k, 64);
        if (f[1 + 2 * k]) memcpy(h->chroma[k], b + 0x40 + 0x80 * k, 64);
    }
}

typedef struct { uint8_t bytes[0x2900]; } Thing;
static void pointer(void *base, uint32_t at_, const void *to) { const uint64_t v = (uintptr_t)to; memcpy((uint8_t *)base + at_, &v, 8); }
static void number_at(void *base, uint32_t at_, uint32_t v) { memcpy((uint8_t *)base + at_, &v, 4); }

/* one live view picture through both steps */
static _Thread_local _Alignas(8) Thing picture_, info;
static void live_picture(Colours h[2], int two, uint32_t kind) {
    static _Thread_local _Alignas(8) uint8_t a1[STEP_1], b1[STEP_1], a2[STEP_2], b2[STEP_2];
    static _Thread_local _Alignas(8) Thing in, in_2;
    static _Thread_local uint32_t number;
    pointer(&picture_, 0xa58, &info);
    number_at(&info, 0x3c0, kind);
    pointer(&in, 0, &picture_);
    number_at(&in_2, 0, ++number);              /* the second step has another input: a number, then what the picture leads to */
    pointer(&in_2, 8, &info);
    pointer(&in_2, 0x28, record[number & 1u]);
    pointer(&in_2, 0x30, record[~number & 1u]);
    number_at(&in_2, 0x3c, phase);
    void *const out_1[3] = {&info, a1, b1}, *const out_2[2] = {a2, b2};
    assert((two ? fx_z502_lut_grade_live_1b : fx_z502_lut_grade_live_1)(&in, out_1) == 1);
    assert((two ? fx_z502_lut_grade_live_2b : fx_z502_lut_grade_live_2)(&in_2, out_2) == 1);
    static const uint8_t none[RECORD];
    for (int i = 0; i < 2; ++i) assert(!memcmp(record[i], none, RECORD));    /* nothing of ours stays in the camera's records */
    for (int i = 0; i <= two; ++i) { hardware_1(h + i, i ? b1 : a1, i); hardware_2(h + i, i ? b2 : a2, i); }
}
/* the two steps of a photo; front or back stage */
typedef struct { _Alignas(8) Thing photo, info, in; uint8_t out_1[STEP_1], out_2[STEP_2]; } Photo;
static void photo_step(Photo *p, int back, int step, uint32_t kind, Colours *h) {
    memset(&p->in, 0, sizeof(p->in));
    if (back) { pointer(&p->in, 0, &p->photo); pointer(&p->photo, 0x590, &p->info); number_at(&p->info, 0x2f4, kind); }
    else { pointer(&p->in, step == 1 ? 0x30 : 0x40, &p->photo); pointer(&p->photo, 0xa58, &p->info); number_at(&p->info, 0x3c0, kind); }
    void *const out[2] = {step == 1 ? (void *)&p->info : p->out_2, p->out_1};
    assert((step == 1 ? fx_z502_lut_grade_photo_1 : fx_z502_lut_grade_photo_2)(&p->in, out) == 1);
    if (step == 1) hardware_1(h, p->out_1, PHOTO); else hardware_2(h, p->out_2, PHOTO);
}

/* grade k; with a neutral camera it is what the hardware gets */
static ColorLutGrade grade_of(uint32_t k) {
    ColorLutGrade g = {.flags = COLOR_LUT_GRADE_VALID};
    for (uint32_t i = 0; i < 9; ++i) g.matrix[i] = (int16_t)(i % 4 ? -(int)k : 1024 + 2 * (int)k);
    for (uint32_t c = 0; c < 3; ++c) for (uint32_t i = 0; i < 65; ++i) g.curve[c][i] = (uint16_t)(i * 62 + k);
    for (uint32_t r = 0; r < 6; ++r) for (uint32_t i = 0; i < 32; ++i) g.chroma[r][i] = (int16_t)((r == 0 || r == 3 ? 256 : 0) + (int)k);
    return g;
}
static void neutral(void) {
    memset(&own, 0, sizeof(own));
    for (uint32_t i = 0; i < 9; i += 4) own.matrix[i] = 1024;
    for (uint32_t c = 0; c < 3; ++c) for (uint32_t i = 0; i < 65; ++i) own.curve[c][i] = (uint16_t)(i == 64 ? 4095 : 64 * i);
    for (uint32_t i = 0; i < 32; ++i) own.chroma[0][i] = own.chroma[3][i] = own.first[0][i] = own.first[3][i] = 256;
}
/* which grade the hardware shows, 0: the camera's own, ~0: a mixture */
static uint32_t showing(const Colours *h) {
    const uint32_t k = (uint32_t)-h->matrix[1];
    if (!memcmp(h, &own, sizeof(own))) return 0;
    const ColorLutGrade g = grade_of(k);
    return !memcmp(h->matrix, g.matrix, 18) && !memcmp(h->curve, g.curve, sizeof(g.curve)) && !memcmp(h->chroma, g.chroma, sizeof(g.chroma)) && !memcmp(h->first, g.chroma, sizeof(g.chroma)) ? k : ~0u;
}
static void wire_grade(const ColorLutGrade *g) { memcpy(wire, g, sizeof(*g)); wire_bytes = sizeof(*g); wire_grid = COLOR_LUT_GRID_GRADE; }
static uint32_t grade_domain = COLOR_LUT_DOMAIN_PHOTO, base_flag;
static FxResult begin_grade(void) {
    const ColorLutBegin b = {COLOR_LUT_KIND_GRADE, grade_domain, wire_grid, wire_bytes, base_flag, 0};
    return call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b));
}

#ifndef LUT_THREADS
static void load_grade(uint32_t k) {
    const ColorLutGrade g = grade_of(k);
    wire_grade(&g);
    assert(begin_grade() == FX_OK && chunks() == FX_OK && commit() == FX_OK);
    assert(st.active_grid == COLOR_LUT_GRID_GRADE && st.active_crc32 == crc() && !st.staged);
}

/* The registers of the camera keep 13 signed bits of the matrix and 10 of the hue sectors: at every limit the number has to
 * come back from them as it was, also after it met the camera's own. */
static int kept(int v, int bits) { const int half = 1 << (bits - 1); return ((v + half) & (2 * half - 1)) - half; }
static void grade_registers(void) {
    for (int sign = -1; sign <= 1; sign += 2) {
        ColorLutGrade g = grade_of(0);
        int16_t m[9] = {4095, -3071, 0, -3071, 4095, 0, 0, -3071, 4095}, rows[6][32], *const at_[6] = {rows[0], rows[1], rows[2], rows[3], rows[4], rows[5]};
        const int16_t most[9] = {4095, -3071, 0, 0, 4095, -3071, -3071, 0, 4095};
        memcpy(g.matrix, most, sizeof(most));
        for (int k = 0; k < 6; ++k) for (int i = 0; i < 32; ++i) { g.chroma[k][i] = (int16_t)(sign * 511); rows[k][i] = (int16_t)(i & 1 ? 461 : -461); }
        assert(fx_lut_grade_valid(&g));
        fx_lut_grade_matrix(&g, m);
        fx_lut_grade_chroma(&g, at_);
        for (int i = 0; i < 9; ++i) assert(kept(m[i], 13) == m[i]);
        for (int k = 0; k < 6; ++k) for (int i = 0; i < 32; ++i) assert(kept(rows[k][i], 10) == rows[k][i] && rows[k][i] * (i & 1 ? sign : -sign) > 0);
        g.matrix[0] = 4096; g.matrix[1] = -3072;
        assert(!fx_lut_grade_valid(&g));
    }
}

/* the numbers themselves, against the same in floating point */
static void grade_arithmetic(void) {
    for (uint32_t round_ = 0; round_ < 400; ++round_) {
        ColorLutGrade g = grade_of(0);
        int16_t m[9], was[9], rows[6][32], old[6][32], *const at_[6] = {rows[0], rows[1], rows[2], rows[3], rows[4], rows[5]};
        uint16_t c[65];
#define SOME(range) ((int)((seed = seed * 1103515245u + 12345u) >> 16) % (2 * (range) + 1) - (range))
        for (int i = 0; i < 9; i += 3) {
            g.matrix[i] = (int16_t)SOME(700); g.matrix[i + 1] = (int16_t)SOME(700); g.matrix[i + 2] = (int16_t)(1024 - g.matrix[i] - g.matrix[i + 1]);
            m[i] = (int16_t)SOME(500); m[i + 1] = (int16_t)SOME(500); m[i + 2] = (int16_t)(1024 - m[i] - m[i + 1]);
        }
        for (int k = 0; k < 6; ++k) for (int i = 0; i < 32; ++i) { g.chroma[k][i] = (int16_t)SOME(k < 4 ? 500 : 200); rows[k][i] = (int16_t)SOME(k < 4 ? 300 : 100); }
        for (int i = 0; i < 65; ++i) { g.curve[1][i] = (uint16_t)(2048 + SOME(2047)); c[i] = (uint16_t)(2048 + SOME(2047)); }
        assert(fx_lut_grade_valid(&g));
        memcpy(was, m, sizeof(m)); memcpy(old, rows, sizeof(rows));
        fx_lut_grade_matrix(&g, m);
        for (int r = 0; r < 3; ++r) {
            assert(m[3 * r] + m[3 * r + 1] + m[3 * r + 2] == 1024);
            for (int k = 0; k < 3; ++k) {
                double v = 0;
                for (int j = 0; j < 3; ++j) v += g.matrix[3 * r + j] * (double)was[3 * j + k] / 1024;
                assert(v - m[3 * r + k] < 2.1 && m[3 * r + k] - v < 2.1);
            }
        }
        uint16_t made[65];
        memcpy(made, c, sizeof(c));
        fx_lut_grade_curve(&g, 1, made);
        for (int i = 0; i < 65; ++i) {
            const double x = c[i] / 64.0, part = x - (int)x, v = c[i] >= 4095 ? g.curve[1][64] : g.curve[1][(int)x] * (1 - part) + g.curve[1][(int)x + 1] * part;
            assert(v - made[i] <= 0.51 && made[i] - v <= 0.51);
        }
        fx_lut_grade_chroma(&g, at_);
        for (int i = 0; i < 32; ++i) for (int k = 0; k < 6; ++k) {
            double v = (g.chroma[k & ~1][i] * (double)old[k & 1][i] + g.chroma[k | 1][i] * (double)old[2 + (k & 1)][i]) / 256 + (k > 3 ? old[k][i] : 0);
            const double top = 511;
            v = v > top ? top : v < -top ? -top : v;
            assert(v - rows[k][i] <= 0.51 && rows[k][i] - v <= 0.51);
        }
        g.flags |= COLOR_LUT_GRADE_MONO;
        fx_lut_grade_chroma(&g, at_);
        for (int i = 0; i < 32; ++i) for (int k = 0; k < 6; ++k) assert(rows[k][i] == (k == 0 || k == 3 ? 256 : 0));
    }
}

static void grade_protocol(void) {
    ColorLutGrade g = grade_of(5);
    wire_grade(&g);
    for (int field = 0; field < 6; ++field) {
        ColorLutBegin b = {COLOR_LUT_KIND_GRADE, COLOR_LUT_DOMAIN_PHOTO, 1, 800, 0, 0};
        const uint32_t wrong[6] = {3, 2, 2, 798, 4, 1};
        const FxResult want[6] = {FX_CAPABILITY, FX_CAPABILITY, FX_CAPABILITY, FX_ARGUMENT, FX_ARGUMENT, FX_ARGUMENT};
        ((uint32_t *)&b)[field] = wrong[field];
        assert(call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b)) == want[field]);
    }
    base_flag = COLOR_LUT_SWAP_CHROMA;          /* only for a table */
    assert(begin_grade() == FX_ARGUMENT);
    base_flag = 0;
    assert(chunk(0, 6) == FX_STATE);
    for (unsigned i = 0; i < 8; ++i) for (int how = 0; how < 2; ++how) {       /* photos by table do not depend on it */
        grade_live[i] = how ? 0 : grade_places[i].stock;
        assert(begin_grade() == FX_STATE && query() == FX_OK && st.kinds == 2 && st.domains == 1 && st.reason == COLOR_LUT_READY);
        grade_live[i] = 0x94000001;
    }
    assert(begin_grade() == FX_OK && chunk(0, 635) == FX_ARGUMENT && chunk(2, 2) == FX_BOUNDS && chunk(0, 636) == FX_OK);
    assert(chunk(636, 166) == FX_BOUNDS && commit() == FX_INTEGRITY && chunk(636, 164) == FX_STATE && !blocks);
    /* each kind of number that the hardware must not get */
    static const struct { uint32_t at, value; } bad[] = {
        {0, 1100}, {18, 1}, {20 + 2 * 64, 4096}, {20 + 390, 1}, {412, 512}, {412, (uint16_t)-512}, {412 + 3 * 64, 512}, {412 + 4 * 64, 512}, {412 + 5 * 64, (uint16_t)-512}, {796, 0}, {796, 5}, {798, 1}};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
        g = grade_of(5);
        wire_grade(&g);
        wire[bad[i].at] = (uint8_t)bad[i].value; wire[bad[i].at + 1] = (uint8_t)(bad[i].value >> 8);
        assert(begin_grade() == FX_OK && chunks() == FX_OK && commit() == FX_INTEGRITY && !fx_lut_grade_now());
    }
}

static void settle(Colours h[2], int two, uint32_t want) {
    for (uint32_t i = 0; i < 8; ++i) { phase = i % 4 + 1; live_picture(h, two, 0); }
    phase = 0;
    assert(showing(h) == want && (!two || showing(h + 1) == want));
}
static void grade_live_view(void) {
    static Colours h[2];
    h[0] = h[1] = own;
    /* off: not a single byte of the camera's work is touched */
    steps = forced = 0;
    for (int i = 0; i < 40; ++i) live_picture(h, i & 1, 0);
    assert(steps == 80 && !forced && !showing(h));
    load_grade(5);
    assert(blocks == 0 && view(0) == FX_OK && !vs.on);
    settle(h, 0, 0);
    assert(!forced && view(1) == FX_OK && vs.on && vs.built == vs.total);
    settle(h, 0, 5);                            /* spread over four pictures, each group once */
    assert(forced == 2);
    /* quick choices: no more than one group with each picture, and the last one is there in the end */
    for (uint32_t k = 6; k < 40; ++k) {
        const uint32_t before = forced;
        load_grade(k % 7 + 5);
        phase = k % 4 + 1; live_picture(h, 0, 0);
        assert(forced - before <= 1);
    }
    load_grade(5);
    settle(h, 0, 5);
    /* then the camera is left in peace, and its own changes get the grade once */
    uint32_t had = forced;
    for (int i = 0; i < 100; ++i) live_picture(h, 0, 0);
    assert(forced == had && showing(h) == 5);
    fresh = 1;
    for (int i = 0; i < 5; ++i) live_picture(h, 0, 0);
    fresh = 0;
    assert(forced == had && showing(h) == 5);
    /* the camera makes one of the two sets of hue sectors anew, for a reason that the other one does not have */
    for (only = 1; only < 3; ++only) { live_picture(h, 0, 0); assert(showing(h) == 5); }
    only = 0;
    assert(forced == had);
    /* another one, the second output, HEIF, movies, off and on */
    load_grade(9);
    settle(h, 0, 9);
    settle(h, 1, 9);
    for (int i = 0; i < 3; ++i) live_picture(h, 1, 1);
    assert(!showing(h) && !showing(h + 1));
    live_picture(h, 1, 0);
    assert(showing(h) == 9 && showing(h + 1) == 9);
    movie = 1; live_picture(h, 1, 0); assert(!showing(h) && !showing(h + 1));
    movie = 0; live_picture(h, 1, 0); assert(showing(h) == 9);
    assert(view(0) == FX_OK); live_picture(h, 1, 0); assert(!showing(h));
    assert(view(1) == FX_OK); live_picture(h, 1, 0); assert(showing(h) == 9);
    /* a step that writes nothing leaves nothing half done, and is not asked for ever */
    load_grade(11);
    idle = 1; had = forced;
    for (int i = 0; i < 100; ++i) live_picture(h, 0, 0);
    idle = 0;
    live_picture(h, 0, 0);
    assert(forced == had && fresh == 0);
    fresh = 1; live_picture(h, 0, 0); fresh = 0;
    assert(showing(h) == 11);
    h[0] = own;
    load_grade(12);
    assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK && dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    settle(h, 1, 0);
    assert(query() == FX_OK && !st.active_grid);
}

static void grade_photos(void) {
    static Photo p[12];
    Colours h[12];
    h[0] = own;
    for (int back = 0; back < 2; ++back) for (int s = 1; s < 3; ++s) photo_step(p, back, s, 0, h);
    assert(!showing(h) && query() == FX_OK);
    load_grade(3);
    const uint32_t done = st.applied, left = st.skipped;
    for (int back = 0; back < 2; ++back) {
        h[0] = own;
        for (int s = 1; s < 3; ++s) photo_step(p, back, s, 0, h);
        assert(showing(h) == 3);
        for (int s = 1; s < 3; ++s) photo_step(p, back, s, 1, h);      /* HEIF, the same place in memory */
        assert(!showing(h));
    }
    assert(query() == FX_OK && st.applied == done + 1 && st.skipped == left + 1 && st.skip == COLOR_LUT_SKIP_FORMAT);
    /* a burst on its way while other grades are chosen: each photo has one grade, that of its first step */
    for (uint32_t i = 0; i < 6; ++i) {
        h[i] = own;
        photo_step(p + i, 1, 1, 0, h + i);
        if (i == 1 || i == 3) load_grade(10 + i);
    }
    for (uint32_t i = 6; i--;) photo_step(p + i, 1, 2, 0, h + i);
    for (uint32_t i = 0; i < 6; ++i) assert(showing(h + i) == (i < 2 ? 3u : i < 4 ? 11u : 13u));
    photo_step(p, 1, 1, 0, h);
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !st.active_grid);
    photo_step(p + 1, 1, 1, 0, h + 1); photo_step(p, 1, 2, 0, h); photo_step(p + 1, 1, 2, 0, h + 1);
    assert(showing(h) == 13 && !showing(h + 1));
    load_grade(4);
    photo_step(p + 1, 1, 2, 0, h + 1);          /* decided before */
    assert(!showing(h + 1));
    /* unreadable: left alone, both steps */
    unreadable = &p[2].photo.bytes[0x590];
    h[2] = own; photo_step(p + 2, 1, 1, 0, h + 2); photo_step(p + 2, 1, 2, 0, h + 2);
    unreadable = 0;
    assert(!showing(h + 2));

    /* a table and a grade are never in use together */
    make(33, 1);
    load(0);
    assert(st.active_grid == 33 && !fx_lut_grade_now() && blocks == 2);
    h[3] = own; photo_step(p + 3, 1, 1, 0, h + 3); photo_step(p + 3, 1, 2, 0, h + 3);
    shoot(); keep(); encode(&good); check_negative();
    assert(!showing(h + 3));
    show_table();
    load_grade(6);
    assert(!fx_color_lut_wanted() && !fx_lut_live_on() && !blocks);
    shoot(); keep(); encode(&good);
    assert(same());
    /* a table that is on its way changes nothing, nor does a grade that turns out to be damaged */
    make(9, 1);
    assert(begin(0) == FX_OK && chunks() == FX_OK && fx_lut_grade_now());
    const ColorLutGrade g = grade_of(7);
    wire_grade(&g);
    assert(begin_grade() == FX_OK && !blocks && chunks() == FX_OK);
    assert(call(COLOR_LUT_COMMIT, &(ColorLutCommit){0, 0}, 8) == FX_INTEGRITY && query() == FX_OK && st.active_grid == 1);
    h[4] = own; photo_step(p + 4, 1, 1, 0, h + 4); photo_step(p + 4, 1, 2, 0, h + 4);
    assert(showing(h + 4) == 6 && call(COLOR_LUT_RESTORE, 0, 0) == FX_OK);
}

/* photos by a table, or as they are, and a grade that only live view has */
static void load_live(uint32_t k) {
    const ColorLutGrade g = grade_of(k);
    assert(query() == FX_OK);
    const ColorLutStatus was = st;
    grade_domain = COLOR_LUT_DOMAIN_LIVE;
    wire_grade(&g);
    assert(begin_grade() == FX_OK && chunks() == FX_OK && commit() == FX_OK);
    grade_domain = COLOR_LUT_DOMAIN_PHOTO;
    assert(!memcmp(&was, &st, sizeof(st)));     /* what is said about photos */
}
static uint32_t photo_has(void) {
    static Photo p;
    Colours h = own;
    pass(2000);
    photo_step(&p, 1, 1, 0, &h); photo_step(&p, 1, 2, 0, &h);
    return showing(&h);
}
static void table_photo(void) { shoot(); keep(); encode(&good); check_negative(); }
static void grade_apart(void) {
    static Colours h[2];
    h[0] = h[1] = own;
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
    /* nothing for photos yet */
    load_live(5);
    settle(h, 0, 0);
    assert(view(1) == FX_OK && vs.on && vs.built == vs.total && !blocks);
    settle(h, 0, 5);
    assert(!photo_has() && !fx_color_lut_wanted());
    shoot(); keep(); encode(&good); assert(same());
    /* the table comes: live view goes on, without its memory */
    make(33, 1);
    load(0);
    assert(blocks == 2 && !fx_lut_live_on() && view(1) == FX_OK && vs.on && vs.built == vs.total && blocks == 2);
    settle(h, 0, 5);
    assert(!photo_has());
    table_photo();
    /* the next choice: first to see, then for photos; one that is damaged changes nothing */
    load_live(6);
    settle(h, 1, 6);
    assert(!photo_has());
    table_photo();
    ColorLutGrade g = grade_of(7);
    g.reserved0 = 1;
    wire_grade(&g);
    grade_domain = COLOR_LUT_DOMAIN_LIVE;
    assert(begin_grade() == FX_OK && chunks() == FX_OK && commit() == FX_INTEGRITY);
    grade_domain = COLOR_LUT_DOMAIN_PHOTO;
    settle(h, 1, 6);
    make(9, 1);
    load(0);
    settle(h, 1, 6);
    make(33, 1);
    load(0);
    /* off and on, only the camera's live view */
    assert(view(0) == FX_OK && !vs.on); settle(h, 0, 0); table_photo();
    assert(view(1) == FX_OK && vs.on); settle(h, 0, 6);
    /* photos by hardware: both have the same again, also after more than there are places */
    for (uint32_t k = 8; k < 20; ++k) { load_grade(k); assert(photo_has() == k); }
    settle(h, 0, 19);
    assert(!blocks && !fx_color_lut_wanted());
    /* and live view apart from that */
    for (uint32_t k = 20; k < 30; ++k) { load_live(k); assert(photo_has() == 19); settle(h, 0, k); }
    make(33, 1);
    load(0);
    assert(!photo_has());
    settle(h, 0, 29);
    table_photo();
    /* without one of its own it ends together with the photos' */
    load_grade(9);
    settle(h, 0, 9);
    make(33, 1);
    load(0);
    settle(h, 0, 0);
    assert(!photo_has());
    /* it takes the place of the table in live view: never both */
    show_table();
    assert(fx_lut_live_on());
    load_live(12);
    assert(!fx_lut_live_on() && view(1) == FX_OK && vs.on);
    rest();
    settle(h, 0, 12);
    /* the end of everything */
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
    settle(h, 0, 0);
    load_live(13);
    assert(view(1) == FX_OK);
    settle(h, 0, 13);
    assert(dispatch(FX_RESOURCE_DETACH, 7, 0, 0, 0) == FX_OK && dispatch(FX_RESOURCE_ATTACH, 7, 0, 0, 0) == FX_OK);
    settle(h, 0, 0);
    assert(!photo_has() && query() == FX_OK && !st.active_grid);
}

/* C15 and C30: the hardware does it although photos have a table, and no photo gets both or nothing */
enum { NORMAL = 0, HIGH_SPEED = 3 };
static void speed(Photo *p, uint32_t kind) { number_at(&p->info, 0, kind); }
static uint32_t develop(Photo *p, uint32_t kind) {
    Colours h = own;
    speed(p, kind);
    pass(2000);                                 /* the next one in a row: grade_bursts() */
    photo_step(p, 1, 1, 0, &h); photo_step(p, 1, 2, 0, &h);
    return showing(&h);
}
/* the five places, each with the photo in its own register and something else in the other */
static int has_table(const Photo *p) {
    static _Alignas(8) Thing other;
    int with = 0;
    for (uint32_t i = 0; i < 5; ++i) {
        const int second = i == 2 || i == 3;
        number_at(&other, 0x590, 0);
        caller = places[i].site;
        regs[second] = (uintptr_t)&p->photo; regs[!second] = (uintptr_t)&other;
        shoot(); keep(); encode(&good);
        if (!same()) { check_negative(); ++with; }
    }
    caller = 0; regs[0] = regs[1] = 0;
    assert(with == 0 || with == 5);
    return with == 5;
}
/* The Neutral Picture Control below a grade and below a table, and the camera's own for everything else. */
static int neutral_here(int from, uint64_t answer) {
    uint32_t own_ = 0, stock_ = 0;
    assert(answer == 9);
    for (uint32_t i = 0; i < 20; ++i) { own_ += record_seen[i] == 1 + i; stock_ += record_seen[i] == 100 + i; }
    if (!(own_ == 20 && record_seen[20] == 0x20) && !(stock_ == 20 && record_seen[20] == 0x3c2)) { printf("line %d: a mixture\n", from); assert(0); }
    return stock_ == 20;
}
#define NEUTRAL(x) neutral_here(__LINE__, x)
static const void *user_record(void) {
    static uint32_t r[0x158 / 4];
    for (uint32_t i = 0; i < 20; ++i) r[8 + i] = 1 + i;
    r[0x110 / 4] = 0x20;
    return r;
}
static int live_base(void) { return NEUTRAL(fx_z502_lut_grade_base_front_of(user_record(), (void *)1, (void *)2, (void *)3, 5, (uintptr_t)&picture_)); }
static int photo_base(Photo *p, int back, uint32_t kind) {
    Colours h;
    pass(2000);
    photo_step(p, back, 1, kind, &h);           /* fills in the links */
    return NEUTRAL(back ? fx_z502_lut_grade_base_back_of(user_record(), (void *)1, (void *)2, (void *)3, (uintptr_t)&p->photo)
                        : fx_z502_lut_grade_base_front_of(user_record(), (void *)1, (void *)2, (void *)3, 0, (uintptr_t)&p->photo));
}
static void grade_neutral(void) {
    static Photo p;
    static Colours h[2];
    enum { CURVE = 0x7770 };
    h[0] = h[1] = own;
    base_flag = 0;
    pointer(&info, 0x4e8, (void *)CURVE); info.bytes[0xd24] = 7;
    pointer(&p.info, 0x418, (void *)CURVE); p.info.bytes[0xb8] = 3; p.info.bytes[0x12d] = 4; p.info.bytes[0x289c] = 5;
    for (uint32_t flag = 0; flag < 2; ++flag) {
        base_flag = flag * COLOR_LUT_NEUTRAL;
        const int is = (int)flag;
        const uint64_t left = is ? 0 : CURVE;
        assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !live_base() && !photo_base(&p, 1, 0) && !photo_base(&p, 0, 0));
        live_picture(h, 0, 0); assert(curve_seen == CURVE);
        photo_step(&p, 1, 2, 0, h); assert(curve_seen == CURVE);
        load_grade(5);
        assert(view(0) == FX_OK && !live_base());
        assert(view(1) == FX_OK && live_base() == is);
        movie = 1; assert(!live_base()); movie = 0;
        for (int two = 0; two < 2; ++two) { live_picture(h, two, 0); assert(curve_seen == left && also_seen[0] == 7); }
        live_picture(h, 0, 1); assert(curve_seen == CURVE && !live_base());         /* HEIF */
        live_picture(h, 0, 0);
        for (int back = 0; back < 2; ++back) {
            assert(!photo_base(&p, back, 1));
            assert(photo_base(&p, back, 0) == is);
            if (!back) { pointer(&p.info, 0x4e8, (void *)CURVE); p.info.bytes[0xd24] = 6; }
            photo_step(&p, back, 2, 0, h);
            assert(curve_seen == left && also_seen[0] == (back ? 3 : 6) && (!back || (also_seen[1] == 4 && also_seen[2] == 5)));
            assert(word_at((uintptr_t)&p.info + (back ? 0x418 : 0x4e8)) == CURVE);  /* nothing of the camera's was changed */
        }
        /* the table for photos has its own, and so has live view beside it */
        for (uint32_t other = 0; other < 2; ++other) {
            load_live(6);
            make(33, 1);
            base_flag = other * COLOR_LUT_NEUTRAL;
            const ColorLutBegin b = {COLOR_LUT_KIND_3D_YCC, COLOR_LUT_DOMAIN_PHOTO, wire_grid, wire_bytes, base_flag, 0};
            assert(call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b)) == FX_OK && chunks() == FX_OK);
            assert(photo_base(&p, 1, 0) == is);       /* the one before it, until COMMIT */
            assert(commit() == FX_OK && view(1) == FX_OK && live_base() == is);
            for (int back = 0; back < 2; ++back) assert(photo_base(&p, back, 0) == (int)other && !photo_base(&p, back, 1));
            photo_step(&p, 1, 2, 0, h); assert(curve_seen == (other ? 0 : CURVE) && also_seen[2] == 5);
            speed(&p, HIGH_SPEED);              /* this one gets what live view has */
            assert(photo_base(&p, 1, 0) == is);
            photo_step(&p, 1, 2, 0, h); assert(curve_seen == left);
            speed(&p, NORMAL);
            assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !photo_base(&p, 1, 0));
            base_flag = flag * COLOR_LUT_NEUTRAL;
            load_grade(5);
        }
    }
    /* a busy camera: the same request once more */
    assert(view(1) == FX_OK);
    wire_grade(&(ColorLutGrade){0});
    const ColorLutGrade g = grade_of(7);
    wire_grade(&g);
    const ColorLutGrade *held[4]; uint32_t n = 0;
    for (; n < 4; ++n) { load_grade(20 + n); held[n] = fx_lut_grade_take(fx_lut_grade_now()); }
    wire_grade(&g);
    assert(begin_grade() == FX_OK && chunks() == FX_OK && commit() == FX_BUSY && commit() == FX_BUSY);
    while (n) fx_lut_grade_give(held[--n]);
    assert(commit() == FX_OK && photo_base(&p, 1, 0));
    /* not possible: refused before anything is changed, and without the flag all goes on. A module cannot set it in the data */
    for (uint32_t how = 0; how < 3; ++how) {
        uint32_t *const at_ = how < 2 ? base_live + how : stock_neutral, was = *at_;
        *at_ = 0;
        base_flag = COLOR_LUT_NEUTRAL;
        assert(begin_grade() == FX_CAPABILITY);
        const ColorLutBegin b = {COLOR_LUT_KIND_3D_YCC, COLOR_LUT_DOMAIN_PHOTO, 33, 33 * 33 * 33 * 6, COLOR_LUT_NEUTRAL, 0};
        assert(call(COLOR_LUT_STAGE_BEGIN, &b, sizeof(b)) == FX_CAPABILITY && fx_lut_grade_now());
        if (how == 2) assert(!photo_base(&p, 1, 0));
        base_flag = 0;
        load_grade(8);
        assert(!photo_base(&p, 1, 0));
        *at_ = was;
        base_flag = COLOR_LUT_NEUTRAL;
        load_grade(9);
        assert(photo_base(&p, 1, 0));
    }
    ColorLutGrade forged = grade_of(5);
    forged.flags |= LUT_GRADE_NEUTRAL;
    wire_grade(&forged);
    assert(begin_grade() == FX_OK && chunks() == FX_OK && commit() == FX_INTEGRITY);
    /* a picture that cannot be read keeps the camera's own */
    unreadable = &p.photo.bytes[0x590];
    assert(!NEUTRAL(fx_z502_lut_grade_base_back_of(user_record(), (void *)1, (void *)2, (void *)3, (uintptr_t)&p.photo)));
    unreadable = 0;
    base_flag = 0;
    memset(&info, 0, sizeof(info));
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
}

static void grade_high_speed(void) {
    static Photo p[24];
    static Colours h[2];
    h[0] = h[1] = own;
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
    /* nothing chosen, then something for live view alone: photos stay the camera's */
    assert(!develop(p, HIGH_SPEED) && !has_table(p));
    load_live(5);
    assert(!develop(p, HIGH_SPEED) && !has_table(p));
    /* a table: only the photos at high speed have the grade, whether live view shows it or not */
    make(33, 1);
    load(0);
    for (uint32_t on = 0; on < 2; ++on) {
        assert(view(on) == FX_OK && query() == FX_OK);
        const uint32_t done = st.applied;
        assert(develop(p, HIGH_SPEED) == 5 && !has_table(p));
        assert(query() == FX_OK && st.applied == done + 1 && st.active_grid == 33);
        for (uint32_t kind = 0; kind < 6; ++kind) if (kind != HIGH_SPEED) assert(!develop(p, kind) && has_table(p));
    }
    /* another choice while photos are on their way: the one of the first step, never the table as well */
    Colours a = own;
    speed(p, HIGH_SPEED);
    photo_step(p, 1, 1, 0, &a);
    load_live(6);
    photo_step(p, 1, 2, 0, &a);
    assert(showing(&a) == 5 && !has_table(p));
    /* the table comes between, or goes */
    load_grade(7);
    assert(develop(p, HIGH_SPEED) == 7 && develop(p + 1, NORMAL) == 7);
    load_live(8);
    make(33, 1);
    load(0);
    assert(!has_table(p) && develop(p + 2, HIGH_SPEED) == 8);
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK);
    assert(!develop(p + 3, HIGH_SPEED) && !has_table(p + 2));
    make(33, 1);
    load(0);
    assert(has_table(p + 3));                   /* had nothing from the hardware */
    /* no grade for live view: the table after all */
    assert(!develop(p, HIGH_SPEED) && has_table(p));
    /* more at once than there are places to remember */
    load_live(9);
    for (uint32_t i = 0; i < 24; ++i) assert(develop(p + i, HIGH_SPEED) == 9);
    for (uint32_t i = 0; i < 24; ++i) assert(!has_table(p + i));
    /* HEIF has no colours from either; a photo that cannot be read and a call from elsewhere get the table */
    a = own;
    photo_step(p, 1, 1, 1, &a); photo_step(p, 1, 2, 1, &a);
    assert(!showing(&a));
    static Photo unknown;
    unreadable = &unknown.photo.bytes[0x590];
    assert(has_table(&unknown));
    unreadable = &p[1].photo.bytes[0x590];
    assert(!has_table(p + 1));                  /* it is known to have the grade */
    unreadable = 0;
    caller = 0x1234; regs[0] = regs[1] = (uintptr_t)&p[1].photo;
    shoot(); keep(); encode(&good); check_negative();
    caller = 0; regs[0] = regs[1] = 0;
    /* the front stage has nothing to do with it */
    a = own;
    photo_step(p, 0, 1, 0, &a); photo_step(p, 0, 2, 0, &a);
    assert(!showing(&a));
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
}

/* Photos in a row, also those without a mark for high speed: the first has the table, the next ones have the grade, and
 * no photo gets both or nothing. */
static void shot(Photo *p, uint32_t after_ms, Colours *h) {
    *h = own;
    speed(p, NORMAL);
    pass(after_ms);
    photo_step(p, 1, 1, 0, h);
}
static uint32_t finish(Photo *p, Colours *h) { photo_step(p, 1, 2, 0, h); return showing(h); }
static Photo *late;
static Colours late_h;
static void comes(void) { shot(late, 0, &late_h); }
static void grade_bursts(void) {
    static Photo p[80];
    static Colours h[80];
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
    load_live(5);
    make(33, 1);
    load(0);
    for (uint32_t gap = 33; gap <= 1400; gap += 455) {
        for (uint32_t i = 0; i < 12; ++i) {
            shot(p + i, i ? gap : 2000, h + i);
            assert(finish(p + i, h + i) == (i ? 5u : 0u) && has_table(p + i) == !i);
        }
    }
    /* far enough from each other */
    for (uint32_t i = 0; i < 4; ++i) { shot(p + i, 1600, h + i); assert(!finish(p + i, h + i) && has_table(p + i)); }
#ifdef LUT_PAIR_STUB
    /* two cores are done sooner: half a second is far enough, as long as they work */
    pair_steady = 1;
    for (uint32_t gap = 33; gap <= 1500; gap += 233) {
        for (uint32_t i = 0; i < 12; ++i) {
            const uint32_t with = i && gap < 499 ? 5u : 0u;     /* 33, 266, 499 is 500 with the clock of this test */
            shot(p + i, i ? gap : 2000, h + i);
            assert(finish(p + i, h + i) == with && has_table(p + i) == !with);
        }
    }
    shot(p, 2000, h); shot(p + 1, 100, h + 1);
    shot(p + 1, 700, h + 1);                    /* the camera asks for it again, much later: the same answer */
    assert(!finish(p, h) && finish(p + 1, h + 1) == 5 && !has_table(p + 1));
    pair_steady = 0;
    for (uint32_t i = 0; i < 12; ++i) { shot(p + i, i ? 700 : 2000, h + i); assert(finish(p + i, h + i) == (i ? 5u : 0u)); }
#endif
    /* many on their way before the first one is encoded */
    for (uint32_t i = 0; i < 60; ++i) shot(p + i, i ? 90 : 2000, h + i);
    for (uint32_t i = 0; i < 60; ++i) assert(finish(p + i, h + i) == (i ? 5u : 0u));
    for (uint32_t i = 0; i < 60; ++i) assert(has_table(p + i) == !i);
    /* the camera asks for the same photo again: the same answer. Later the same place is another photo */
    shot(p, 2000, h);
    shot(p, 5, h);
    assert(!finish(p, h) && has_table(p));
    shot(p + 1, 100, h + 1); shot(p + 1, 5, h + 1);
    assert(finish(p + 1, h + 1) == 5 && !has_table(p + 1));
    shot(p + 1, 2000, h + 1);
    assert(!finish(p + 1, h + 1) && has_table(p + 1));
    /* one is still in the encoder, however long that takes */
    shot(p, 2000, h);
    assert(!finish(p, h));
    late = p + 2;
    pass(5000);
    caller = places[0].site; regs[0] = (uintptr_t)&p->photo; regs[1] = 0;
    during = comes; later = 0;
    shoot(); keep(); encode(&good); check_negative();
    assert(!during);
    caller = 0; regs[0] = 0;
    assert(finish(p + 2, &late_h) == 5 && !has_table(p + 2));
    /* another choice between the steps and the encoder: still not the table as well */
    shot(p, 2000, h); shot(p + 1, 90, h + 1);
    load_live(6);
    assert(finish(p + 1, h + 1) == 5 && !has_table(p + 1) && !finish(p, h) && has_table(p));
    /* nothing for live view: all have the table */
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK);
    make(33, 1);
    load(0);
    for (uint32_t i = 0; i < 4; ++i) { shot(p + i, 90, h + i); assert(!finish(p + i, h + i) && has_table(p + i)); }
    /* fast mode: all have the same grade */
    load_grade(7);
    for (uint32_t i = 0; i < 4; ++i) { shot(p + i, 90, h + i); assert(finish(p + i, h + i) == 7); }
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK && !blocks);
}

static void grades(void) {
    grade_registers();
    grade_arithmetic();
    neutral();
    grade_protocol();
    grade_live_view();
    grade_photos();
    grade_apart();
    grade_high_speed();
    grade_bursts();
    grade_neutral();
    /* a camera with colours of its own: they are still there below the grade */
    for (int i = 0; i < 32; ++i) { own.chroma[0][i] = 236; own.chroma[2][i] = -23; own.chroma[4][i] = 25; own.first[0][i] = 200; own.first[1][i] = 17; }
    load_grade(0);
    Photo *p = calloc(1, sizeof(*p));
    Colours h = {0};
    photo_step(p, 1, 1, 0, &h); photo_step(p, 1, 2, 0, &h);
    assert(!memcmp(h.matrix, own.matrix, 18) && !memcmp(h.chroma, own.chroma, sizeof(own.chroma)) && !memcmp(h.first, own.first, sizeof(own.first)));
    free(p);
    neutral();
    assert(call(COLOR_LUT_RESTORE, 0, 0) == FX_OK);
}
#endif
