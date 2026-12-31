/* The part of camera.imenu.row that knows the firmware (z50ii_imenu_row.c) and the part that draws and keeps the state
 * (z50ii_imenu_draw.c). */
#ifndef FENESTRA_Z50II_IMENU_ROW_H
#define FENESTRA_Z50II_IMENU_ROW_H
#include "core/display_scene.h"

enum { ROW_TEXT = 48u, ROW_WIDEST = 720u };

/* The camera has the menu twice: small in the 1024 x 768 layer of the viewfinder, and from edge to edge in the
 * 720 x 480 layer of the rear screen. The row is as wide as the camera's own two and stands above their title. */
typedef struct {
    uint16_t x, y, w, h, text_y;
    uint8_t line_y, line_a, mark_u, mark_v;         /* the camera's own colours there */
    uint16_t side;                                  /* clear pixels beside the menu that are looked at, 0: none */
    uint16_t lines[3], glass, clear[2];             /* where its lines, its dark title and clear lines are, 0: none */
} RowPlace;
extern const RowPlace row_finder, row_screen;
const RowPlace *row_place(const DsLayer *l);        /* 0: neither of the two layers */

typedef struct {
    uint8_t shown, focus, busy;                     /* busy: dots behind the name */
    char label[8];
    char name[ROW_TEXT - 9u];
} RowScene;
_Static_assert(sizeof(RowScene) == 50u, "no padding: compared as bytes");

/* Are the camera's own two rows where they are expected in this layer? Not in any other layout, such as a turned one. */
int row_menu_here(const DsLayer *l);
/* From any of the `old` pictures of the row to `to` (0: none), in one go: no pixel is clear in between. Touches only
 * pixels that the camera left clear, and those that still look the way they were drawn. */
enum { ROW_OLD = 3u };
void row_change(const DsLayer *l, const RowScene *const *old, uint32_t olds, const RowScene *to);

extern const uint32_t fx_z502_imenu_title;           /* text number of the title while the user is on the row */
/* z63_c201/module_services/display_scene.c calls it when the camera puts a finished layer buffer on the screen */
void fx_z502_imenu_row_layer(uint64_t unit);
/* there too: like ds_cam_layer(), and also the layer of the rear screen */
int fx_z502_imenu_layer(uint64_t unit, DsLayer *l);
/* shared Aileron 32px 4-bit font and uncached 16-byte display-layer DRAM accessors */
uint32_t fx_z502_imenu_font_width(const char *t, uint32_t room, uint32_t *count);
void fx_z502_imenu_font_line(uint8_t *line, uint32_t w, uint32_t x, uint32_t y, const char *t, uint32_t count);
void fx_z502_screen_read(void *to, const void *from, uint32_t bytes);
void fx_z502_screen_write(void *to, const void *from, uint32_t bytes);
#endif
