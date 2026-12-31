/* The picture of the third row. What a pixel looks like depends only on its place and the scene, so nothing has to be
 * saved: a pixel that still looks like that is ours and is made clear again, any other one belongs to the camera. */
#include "z50ii_imenu_row.h"
#include "boot_report.h"
#include "z50ii_imenu_font.h"
#include "firmware.h"
#include "fenestra_memory.h"

const RowPlace row_finder = {.x = 224u, .y = 494u, .w = 576u, .h = 57u, .text_y = 12u, .line_y = 196u, .line_a = 240u,
                             .mark_u = 47u, .mark_v = 154u, .side = 6u, .lines = {658u}, .glass = 553u, .clear = {719u}};
const RowPlace row_screen = {.x = 0u, .y = 150u, .w = 720u, .h = 74u, .text_y = 21u, .line_y = 209u, .line_a = 128u,
                             .mark_u = 50u, .mark_v = 161u, .lines = {280u, 352u, 424u}, .clear = {278u, 426u}};
const RowPlace *row_place(const DsLayer *l)
{
    return l->alpha_stride == 1024u ? &row_finder : l->alpha_stride == 720u ? &row_screen : 0;
}

/* the camera's own colours that are the same on both */
enum { GLASS = 128u, TEXT_Y = 235u, GREY = 128u, MARK_Y = 209u };
enum { EDGE = 2u, MARGIN = 22u, ARROW_W = 10u, ARROW_H = 18u, ARROW_GAP = 16u };

uint32_t fx_z502_imenu_font_width(const char *t, uint32_t room, uint32_t *count)
{
    uint32_t w = 0u, n = 0u;
    for (; t[n]; ++n) {
        const uint32_t c = (uint8_t)t[n];
        const uint32_t a = font_glyph[(c < FONT_FIRST || c > FONT_LAST ? '?' : c) - FONT_FIRST].advance;
        if (w + a > room) break;                            /* whole letters only */
        w += a;
    }
    *count = n;
    return w;
}
/* how much of each pixel of this line is covered by the text, 0..15 */
void fx_z502_imenu_font_line(uint8_t *line, uint32_t w, uint32_t x, uint32_t y, const char *t, uint32_t count)
{
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t c = (uint8_t)t[i], g = (c < FONT_FIRST || c > FONT_LAST ? '?' : c) - FONT_FIRST;
        const uint8_t *bits = font_bits + font_glyph[g].at + y * (font_glyph[g].width / 2u);
        for (uint32_t k = 0u; k < font_glyph[g].width && x + k < w; ++k) {
            const uint8_t v = k & 1u ? bits[k >> 1] & 15u : bits[k >> 1] >> 4;
            if (v > line[x + k]) line[x + k] = v;
        }
        x += font_glyph[g].advance;
    }
}
static uint32_t width_of(const char *t, uint32_t room, uint32_t *count)
{
    return fx_z502_imenu_font_width(t, room, count);
}
static void text_line(uint8_t *line, uint32_t w, uint32_t x, uint32_t y, const char *t, uint32_t count)
{
    fx_z502_imenu_font_line(line, w, x, y, t, count);
}
static void arrow_line(uint8_t *line, uint32_t x, uint32_t y, int right)
{
    const uint32_t half = ARROW_H / 2u, up = y < half ? y : ARROW_H - 1u - y, n = (up + 1u) * ARROW_W / half;
    for (uint32_t k = 0u; k < n; ++k) line[x + (right ? k : ARROW_W - 1u - k)] = 15u;
}

typedef struct { uint32_t label, label_x, name, name_x, dots_x, left_x, right_x; } Layout;
static Layout layout_of(const RowScene *s, const RowPlace *r)
{
    Layout p;
    p.label_x = MARGIN;
    const uint32_t used = MARGIN + width_of(s->label, 120u, &p.label) + MARGIN;
    const uint32_t from = used + ARROW_W + ARROW_GAP, to = r->w - MARGIN - ARROW_W - ARROW_GAP;
    const uint32_t w = width_of(s->name, to - from, &p.name);
    p.name_x = from + (to - from - w) / 2u;
    p.dots_x = p.name_x + w;                /* the name stays where it is while something is loading */
    p.left_x = used;
    p.right_x = r->w - MARGIN - ARROW_W;
    return p;
}
/* two pixels: Y0 Y1 U V and two alpha bytes */
static void line_of(const RowScene *s, const RowPlace *r, const Layout *p, uint32_t y, uint8_t *colour, uint8_t *alpha)
{
    uint8_t ink[ROW_WIDEST];
    memset(ink, 0, sizeof ink);
    if (y >= r->text_y && y < r->text_y + FONT_H) {
        text_line(ink, r->w, p->label_x, y - r->text_y, s->label, p->label);
        text_line(ink, r->w, p->name_x, y - r->text_y, s->name, p->name);
        if (s->busy) text_line(ink, p->right_x, p->dots_x, y - r->text_y, " ...", 4u);
    }
    const uint32_t top = (r->h - ARROW_H) / 2u;
    if (s->focus && y >= top && y < top + ARROW_H) {
        arrow_line(ink, p->left_x, y - top, 0);
        arrow_line(ink, p->right_x, y - top, 1);
    }
    for (uint32_t x = 0u; x < r->w; x += 2u, colour += 4, alpha += 2) {
        if (y < EDGE || y >= r->h - EDGE || x < EDGE || x >= r->w - EDGE) {
            colour[0] = colour[1] = r->line_y; colour[2] = colour[3] = GREY;
            alpha[0] = alpha[1] = r->line_a;
            continue;
        }
        const uint32_t a = ink[x], b = ink[x + 1u];
        if (s->focus) {
            colour[0] = (uint8_t)(MARK_Y * (15u - a) / 15u);
            colour[1] = (uint8_t)(MARK_Y * (15u - b) / 15u);
            colour[2] = (uint8_t)((r->mark_u * (30u - a - b) + GREY * (a + b)) / 30u);
            colour[3] = (uint8_t)((r->mark_v * (30u - a - b) + GREY * (a + b)) / 30u);
            alpha[0] = alpha[1] = 255u;
        } else {
            colour[0] = (uint8_t)(TEXT_Y * a / 15u);
            colour[1] = (uint8_t)(TEXT_Y * b / 15u);
            colour[2] = colour[3] = GREY;
            alpha[0] = (uint8_t)(GLASS + (255u - GLASS) * a / 15u);
            alpha[1] = (uint8_t)(GLASS + (255u - GLASS) * b / 15u);
        }
    }
}

static int not_here(uint32_t why, uint32_t x, uint32_t value)
{
    fx_z502_boot_report_row(ROW_WHY, why);
    fx_z502_boot_report_row(ROW_X_AT, x);
    fx_z502_boot_report_row(ROW_VALUE, value);
    fx_z502_boot_report_row_count(ROW_MISSES);
    return 0;
}
/* The camera's lines from edge to edge, the dark title, and nothing beside, above and below. */
int row_menu_here(const DsLayer *l)
{
    enum { BRIGHT = 170u, SEEN = 64u };
    const RowPlace *r = row_place(l);
    if (!r) return not_here(6u, 0u, l->alpha_stride);
    const uint16_t rows[6] = {r->lines[0], r->lines[1], r->lines[2], r->glass, r->clear[0], r->clear[1]};
    for (uint32_t i = 0u; i < 6u; ++i) {
        const DsArea part = {(uint16_t)(r->x - r->side), rows[i], (uint16_t)(r->w + 2u * r->side), 1u};
        if (rows[i]) ds_cam_cache(l, &part);
    }
    ds_cam_barrier();
    for (uint32_t i = 0u; i < 6u; ++i) {
        if (!rows[i]) continue;
        const uint8_t *a = l->alpha + (size_t)rows[i] * l->alpha_stride, *y = l->colour + (size_t)rows[i] * l->colour_stride;
        if (r->side && (a[r->x - r->side] | a[r->x + r->w + r->side - 1u])) return not_here(1u, 0u, rows[i]);
        for (uint32_t x = r->x; x < (uint32_t)r->x + r->w; x += 16u) {      /* x is even: the first Y */
            if (i >= 4u && a[x]) return not_here(5u, x, (uint32_t)rows[i] << 16 | a[x]);
            if (i < 4u && a[x] < SEEN) return not_here(i < 3u ? 2u : 4u, x, (uint32_t)rows[i] << 16 | a[x]);
            if (i < 3u && y[x * 2u] < BRIGHT) return not_here(3u, x, (uint32_t)rows[i] << 16 | y[x * 2u]);
        }
    }
    fx_z502_boot_report_row_count(ROW_HITS);
    return 1;
}

/* The camera keeps these buffers in memory without a cache: each access goes to the memory chips, 0.2 us for a byte as
 * for 16. Pixel by pixel a row took 40 to 420 ms, in the display task, whose priority is above that of the imaging
 * tasks: live view stopped (2026-12-29). So: whole lines, 16 bytes at a time, read once, and only through these two. */
enum { WIDE = 16u };
#if defined(__aarch64__) && defined(FX_FREESTANDING)
void fx_z502_screen_read(void *to, const void *from, uint32_t bytes)
{
    uint64_t *d = to, a, b;
    const uint8_t *s = from;
    for (uint32_t i = 0u; i < bytes; i += WIDE, s += WIDE, d += 2) {
        __asm__ volatile("ldp %0, %1, [%2]" : "=r"(a), "=r"(b) : "r"(s) : "memory");
        d[0] = a; d[1] = b;
    }
}
void fx_z502_screen_write(void *to, const void *from, uint32_t bytes)
{
    const uint64_t *s = from;
    uint8_t *d = to;
    if (bytes < WIDE) { memcpy(to, from, bytes); return; }
    for (uint32_t i = 0u; i < bytes; i += WIDE, s += 2, d += WIDE)
        __asm__ volatile("stp %0, %1, [%2]" : : "r"(s[0]), "r"(s[1]), "r"(d) : "memory");
}
static void screen_read(void *to, const void *from, uint32_t bytes) { fx_z502_screen_read(to, from, bytes); }
static void screen_write(void *to, const void *from, uint32_t bytes) { fx_z502_screen_write(to, from, bytes); }
#else
void fx_test_screen(uint32_t read, uint32_t written);
void fx_z502_screen_read(void *to, const void *from, uint32_t bytes) { fx_test_screen(bytes, 0u); memcpy(to, from, bytes); }
void fx_z502_screen_write(void *to, const void *from, uint32_t bytes) { fx_test_screen(0u, bytes); memcpy(to, from, bytes); }
static void screen_read(void *to, const void *from, uint32_t bytes) { fx_z502_screen_read(to, from, bytes); }
static void screen_write(void *to, const void *from, uint32_t bytes) { fx_z502_screen_write(to, from, bytes); }
#endif

/* Where a pixel looks like one of `old` it is ours. new: put that there, or make it clear. Nothing is written that stays
 * as it is: the buffer can be on the screen, and a row that goes and comes back would flicker.
 * One caller at a time (the lock of the row): the lines are too much for the stack of the display task. */
void row_change(const DsLayer *l, const RowScene *const *old, uint32_t olds, const RowScene *new)
{
    enum { PAIRS = WIDE / 2u };             /* pairs of pixels in 16 bytes of alpha, 32 of colour */
    static _Alignas(16) uint8_t colour[ROW_WIDEST * 2u], alpha[ROW_WIDEST], want_c[ROW_WIDEST * 2u], want_a[ROW_WIDEST],
                                our_c[ROW_WIDEST * 2u], our_a[ROW_WIDEST];
    static uint8_t ours[ROW_WIDEST / 2u];
    _Static_assert(ROW_WIDEST % WIDE == 0u, "whole steps");
    const RowPlace *r = row_place(l);
    const RowScene *was[ROW_OLD];
    Layout was_at[ROW_OLD], is = {0};
    uint32_t n = 0u;
    if (!r) return;
    if (new && !new->shown) new = 0;
    for (uint32_t i = 0u; i < olds && n < ROW_OLD; ++i)
        if (old[i] && old[i]->shown) { was[n] = old[i]; was_at[n++] = layout_of(old[i], r); }
    if (!n && !new) return;
    if (new) is = layout_of(new, r);
    const DsArea area = {r->x, r->y, r->w, r->h};
    const int cached = fw_cached((uintptr_t)l->colour) || fw_cached((uintptr_t)l->alpha);
    if (cached) ds_cam_cache(l, &area);
    ds_cam_barrier();
    for (uint32_t y = 0u; y < r->h; ++y) {
        uint8_t *const c = l->colour + (size_t)(r->y + y) * l->colour_stride + r->x * 2u;
        uint8_t *const a = l->alpha + (size_t)(r->y + y) * l->alpha_stride + r->x;
        uint64_t any = 0u;
        screen_read(alpha, a, r->w);
        for (uint32_t x = 0u; x < r->w; x += 8u) { uint64_t v; memcpy(&v, alpha + x, 8u); any |= v; }
        if (!any && !new) continue;                             /* clear: no pixel of ours is */
        if (new) line_of(new, r, &is, y, want_c, want_a);
        if (!any) {                                             /* the camera has just drawn this buffer */
            screen_write(c, want_c, r->w * 2u);
            screen_write(a, want_a, r->w);
            continue;
        }
        screen_read(colour, c, r->w * 2u);
        memset(ours, 0, sizeof ours);
        for (uint32_t i = 0u; i < n; ++i) {
            line_of(was[i], r, &was_at[i], y, our_c, our_a);
            for (uint32_t p = 0u; p < r->w / 2u; ++p)
                if (alpha[p * 2u] == our_a[p * 2u] && alpha[p * 2u + 1u] == our_a[p * 2u + 1u] &&
                    !memcmp(colour + p * 4u, our_c + p * 4u, 4u)) ours[p] = 1u;
        }
        for (uint32_t x = 0u; x < r->w; x += WIDE) {
            uint32_t mine = 0u, change = 0u;
            for (uint32_t k = 0u; k < PAIRS; ++k) {
                static const uint8_t none[4] = {0u, 0u, GREY, GREY};    /* as the camera leaves a clear place */
                const uint32_t p = x / 2u + k;
                if (!ours[p] && (!new || (alpha[p * 2u] | alpha[p * 2u + 1u]))) continue;       /* the camera's */
                if (!new) { memcpy(want_c + p * 4u, none, 4u); want_a[p * 2u] = want_a[p * 2u + 1u] = 0u; }
                mine |= 1u << k;
                if (memcmp(want_a + p * 2u, alpha + p * 2u, 2u) || memcmp(want_c + p * 4u, colour + p * 4u, 4u)) change |= 1u << k;
            }
            if (!change) continue;
            if (mine == (1u << PAIRS) - 1u) {
                screen_write(c + x * 2u, want_c + x * 2u, 2u * WIDE);
                screen_write(a + x, want_a + x, WIDE);
                continue;
            }
            for (uint32_t k = 0u; k < PAIRS; ++k) {
                if (!(change >> k & 1u)) continue;
                screen_write(c + (x / 2u + k) * 4u, want_c + (x / 2u + k) * 4u, 4u);
                screen_write(a + x + k * 2u, want_a + x + k * 2u, 2u);
            }
        }
    }
    if (cached) ds_cam_cache(l, &area);
    ds_cam_barrier();
}
