/* The picture of the third row. What a pixel looks like depends only on its place and the scene, so nothing has to be
 * saved: a pixel that still looks like that is ours and is made clear again, any other one belongs to the camera. */
#include "z50ii_imenu_row.h"
#include "boot_report.h"
#include "z50ii_imenu_font.h"
#include "fenestra_memory.h"

/* the camera's own colours in this menu */
enum { GLASS = 128u, LINE_Y = 196u, LINE_A = 240u, TEXT_Y = 235u, GREY = 128u, MARK_Y = 209u, MARK_U = 47u, MARK_V = 154u };
enum { EDGE = 2u, TEXT_TOP = 12u, MARGIN = 22u, ARROW_W = 10u, ARROW_H = 18u, ARROW_GAP = 16u };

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
static void text_line(uint8_t *line, uint32_t x, uint32_t y, const char *t, uint32_t count)
{
    for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t c = (uint8_t)t[i], g = (c < FONT_FIRST || c > FONT_LAST ? '?' : c) - FONT_FIRST;
        const uint8_t *bits = font_bits + font_glyph[g].at + y * (font_glyph[g].width / 2u);
        for (uint32_t k = 0u; k < font_glyph[g].width && x + k < ROW_W; ++k) {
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
static Layout layout_of(const RowScene *s)
{
    Layout p;
    p.label_x = MARGIN;
    const uint32_t used = MARGIN + width_of(s->label, 120u, &p.label) + MARGIN;
    const uint32_t from = used + ARROW_W + ARROW_GAP, to = ROW_W - MARGIN - ARROW_W - ARROW_GAP;
    const uint32_t w = width_of(s->name, to - from, &p.name);
    p.name_x = from + (to - from - w) / 2u;
    p.left_x = used;
    p.right_x = ROW_W - MARGIN - ARROW_W;
    return p;
}
/* two pixels: Y0 Y1 U V and two alpha bytes */
static void line_of(const RowScene *s, const Layout *p, uint32_t y, uint8_t *colour, uint8_t *alpha)
{
    uint8_t ink[ROW_W];
    memset(ink, 0, sizeof ink);
    if (y >= TEXT_TOP && y < TEXT_TOP + FONT_H) {
        text_line(ink, p->label_x, y - TEXT_TOP, s->label, p->label);
        text_line(ink, p->name_x, y - TEXT_TOP, s->name, p->name);
    }
    const uint32_t top = (ROW_H - ARROW_H) / 2u;
    if (s->focus && y >= top && y < top + ARROW_H) {
        arrow_line(ink, p->left_x, y - top, 0);
        arrow_line(ink, p->right_x, y - top, 1);
    }
    for (uint32_t x = 0u; x < ROW_W; x += 2u, colour += 4, alpha += 2) {
        if (y < EDGE || y >= ROW_H - EDGE || x < EDGE || x >= ROW_W - EDGE) {
            colour[0] = colour[1] = LINE_Y; colour[2] = colour[3] = GREY;
            alpha[0] = alpha[1] = LINE_A;
            continue;
        }
        const uint32_t a = ink[x], b = ink[x + 1u];
        if (s->focus) {
            colour[0] = (uint8_t)(MARK_Y * (15u - a) / 15u);
            colour[1] = (uint8_t)(MARK_Y * (15u - b) / 15u);
            colour[2] = (uint8_t)((MARK_U * (30u - a - b) + GREY * (a + b)) / 30u);
            colour[3] = (uint8_t)((MARK_V * (30u - a - b) + GREY * (a + b)) / 30u);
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
/* The line between the two rows, from edge to edge; the dark title above; nothing at the sides and below. */
int row_menu_here(const DsLayer *l)
{
    enum { MIDDLE = 658u, TITLE = 553u, BELOW = 719u, SIDE = 8u, BRIGHT = 170u, SEEN = 64u };
    static const DsArea parts[3] = {{ROW_X - SIDE, MIDDLE, ROW_W + 2u * SIDE, 1u}, {ROW_X - SIDE, TITLE, ROW_W + 2u * SIDE, 1u},
                                    {ROW_X - SIDE, BELOW, ROW_W + 2u * SIDE, 1u}};
    for (uint32_t i = 0u; i < 3u; ++i) ds_cam_cache(l, &parts[i]);
    ds_cam_barrier();
    const uint8_t *line = l->alpha + (size_t)MIDDLE * l->alpha_stride, *title = l->alpha + (size_t)TITLE * l->alpha_stride;
    const uint8_t *below = l->alpha + (size_t)BELOW * l->alpha_stride, *y = l->colour + (size_t)MIDDLE * l->colour_stride;
    if (line[ROW_X - 6u] | line[ROW_X + ROW_W + 6u] | title[ROW_X - 6u] | title[ROW_X + ROW_W + 6u])
        return not_here(1u, 0u, (uint32_t)line[ROW_X - 6u] << 24 | (uint32_t)line[ROW_X + ROW_W + 6u] << 16 |
                                (uint32_t)title[ROW_X - 6u] << 8 | title[ROW_X + ROW_W + 6u]);
    for (uint32_t x = ROW_X; x < ROW_X + ROW_W; x += 16u) {
        if (line[x] < SEEN) return not_here(2u, x, line[x]);
        if (y[x * 2u] < BRIGHT) return not_here(3u, x, y[x * 2u]);                              /* x is even: the first Y */
        if (title[x] < SEEN) return not_here(4u, x, title[x]);
        if (below[x]) return not_here(5u, x, below[x]);
    }
    fx_z502_boot_report_row_count(ROW_HITS);
    return 1;
}

static void walk(const DsLayer *l, const RowScene *s, int erase)
{
    static const DsArea area = {ROW_X, ROW_Y, ROW_W, ROW_H};
    if (!s->shown) return;
    const Layout p = layout_of(s);
    ds_cam_cache(l, &area);
    ds_cam_barrier();
    for (uint32_t y = 0u; y < ROW_H; ++y) {
        uint8_t colour[ROW_W * 2u], alpha[ROW_W];
        line_of(s, &p, y, colour, alpha);
        uint8_t *c = l->colour + (size_t)(ROW_Y + y) * l->colour_stride + ROW_X * 2u;
        uint8_t *a = l->alpha + (size_t)(ROW_Y + y) * l->alpha_stride + ROW_X;
        for (uint32_t x = 0u; x < ROW_W; x += 2u, c += 4, a += 2) {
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
