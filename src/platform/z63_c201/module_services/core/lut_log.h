/* COLOR_LUT_LOG of camera.color.lut (port_color_lut.h): what became of each picture and how long it took. */
#ifndef FENESTRA_LUT_LOG_H
#define FENESTRA_LUT_LOG_H
#include "fenestra_platform.h"
#include "port_color_lut.h"

int fx_lut_log_on(void);
void fx_lut_log_add(ColorLutLogEntry *e);       /* sets e->number. Any task, waits for nobody */
FxResult fx_lut_log_call(const FxServiceRequest *q, FxServiceReply *a);
void fx_lut_log_stop(void);
#endif
