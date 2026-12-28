/* The picture of the third row. What a pixel looks like depends only on its place and the scene, so nothing has to be
 * saved: a pixel that still looks like that is ours and is made clear again, any other one belongs to the camera. */
#include "z50ii_imenu_row.h"
#include "boot_report.h"
#include "z50ii_imenu_font.h"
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

static uint32_t width_of(const char *t, uint32_t room, uint32_t *count)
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
static void text_line(uint8_t *line, uint32_t w, uint32_t x, uint32_t y, const char *t, uint32_t count)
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
static void arrow_line(uint8_t *line, uint32_t x, uint32_t y, int right)
{
    const uint32_t half = ARROW_H / 2u, up = y < half ? y : ARROW_H - 1u - y, n = (up + 1u) * ARROW_W / half;
    for (uint32_t k = 0u; k < n; ++k) line[x + (right ? k : ARROW_W - 1u - k)] = 15u;
}

typedef struct { uint32_t label, label_x, name, name_x, left_x, right_x; } Layout;
static Layout layout_of(const RowScene *s, const RowPlace *r)
{
    Layout p;
    p.label_x = MARGIN;
    const uint32_t used = MARGIN + width_of(s->label, 120u, &p.label) + MARGIN;
    const uint32_t from = used + ARROW_W + ARROW_GAP, to = r->w - MARGIN - ARROW_W - ARROW_GAP;
    const uint32_t w = width_of(s->name, to - from, &p.name);
    p.name_x = from + (to - from - w) / 2u;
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

static void walk(const DsLayer *l, const RowScene *s, int erase)
{
    const RowPlace *r = row_place(l);
    if (!s->shown || !r) return;
    const DsArea area = {r->x, r->y, r->w, r->h};
    const Layout p = layout_of(s, r);
    ds_cam_cache(l, &area);
    ds_cam_barrier();
    for (uint32_t y = 0u; y < r->h; ++y) {
        uint8_t colour[ROW_WIDEST * 2u], alpha[ROW_WIDEST];
        line_of(s, r, &p, y, colour, alpha);
        uint8_t *c = l->colour + (size_t)(r->y + y) * l->colour_stride + r->x * 2u;
        uint8_t *a = l->alpha + (size_t)(r->y + y) * l->alpha_stride + r->x;
        for (uint32_t x = 0u; x < r->w; x += 2u, c += 4, a += 2) {
            const uint8_t *q = colour + x * 2u, *k = alpha + x;
            if (erase) {
                if (a[0] != k[0] || a[1] != k[1] || c[0] != q[0] || c[1] != q[1] || c[2] != q[2] || c[3] != q[3]) continue;
                c[0] = c[1] = 0u; c[2] = c[3] = GREY;       /* as the camera leaves a clear place */
                a[0] = a[1] = 0u;
            } else if (!(a[0] | a[1])) {
                c[0] = q[0]; c[1] = q[1]; c[2] = q[2]; c[3] = q[3];
                a[0] = k[0]; a[1] = k[1];
            }
        }
    }
    ds_cam_cache(l, &area);
    ds_cam_barrier();
}
void row_paint(const DsLayer *l, const RowScene *s) { walk(l, s, 0); }
void row_erase(const DsLayer *l, const RowScene *s) { walk(l, s, 1); }
