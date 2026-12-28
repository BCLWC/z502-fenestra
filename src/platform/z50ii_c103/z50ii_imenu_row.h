/* The part of camera.imenu.row that knows the firmware (z50ii_imenu_row.c) and the part that draws and keeps the state
 * (z50ii_imenu_draw.c). */
#ifndef FENESTRA_Z50II_IMENU_ROW_H
#define FENESTRA_Z50II_IMENU_ROW_H
#include "core/display_scene.h"

/* In pixels of the camera's 1024 x 768 screen layer: as wide as the camera's own rows, straight above their title. */
enum { ROW_X = 224u, ROW_Y = 494u, ROW_W = 576u, ROW_H = 57u, ROW_TEXT = 48u };

typedef struct {
    uint8_t shown, focus;
    char label[8];
    char name[ROW_TEXT - 8u];
} RowScene;
_Static_assert(sizeof(RowScene) == 50u, "no padding: compared as bytes");

/* Are the camera's own two rows where they are expected in this layer? Not in any other layout, such as a turned one. */
int row_menu_here(const DsLayer *l);
/* Both touch only pixels that the camera left clear, and only those that still look the way they were drawn. */
void row_paint(const DsLayer *l, const RowScene *s);
void row_erase(const DsLayer *l, const RowScene *s);

extern const uint32_t fx_z502_imenu_title;           /* text number of the title while the user is on the row */
/* z63_c201/module_services/display_scene.c calls it when the camera puts a finished layer buffer on the screen */
void fx_z502_imenu_row_layer(uint64_t unit);
#endif
