/* COLOR_LUT_LIVE of camera.color.lut: the table in use on the live view pictures that are about to be shown. */
#ifndef FENESTRA_LUT_LIVE_H
#define FENESTRA_LUT_LIVE_H
#include "fenestra_platform.h"
#include "lut_table.h"

/* A request. The caller keeps `t` as it is during the call; `generation` tells one table from another. */
FxResult fx_lut_live_call(const LutTable *t, uint32_t generation, const FxServiceRequest *q, FxServiceReply *a);
void fx_lut_live_pause(void);       /* another table is in use now: show stock pictures until it is built again */
/* And give all memory back: at once, or as soon as the display is done with it. The tick and the next pictures see to
 * that. _leaving: 1 while there is something to give back. */
void fx_lut_live_stop(void);
int fx_lut_live_leaving(void);
void fx_lut_live_tick(void);

/* For the task that shows a picture. `in` has cached addresses and is not changed. 1: `out` holds a finished picture of
 * the same layout, already in memory, that stays as it is for at least one more picture. 0: show the stock one, then call _replaced
 * while _leaving says so. */
int fx_lut_live_on(void);
int fx_lut_live_frame(uint32_t on_screen, const LutFrame *in, LutFrame *out);
void fx_lut_live_skip(uint32_t why, uint32_t size);
void fx_lut_live_replaced(uint32_t on_screen);

uint32_t fx_lut_live_place(void);   /* from the Port, like fx_color_lut_place */
#endif
