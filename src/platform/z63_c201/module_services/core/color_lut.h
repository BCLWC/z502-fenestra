/* camera.color.lut v1 (port_color_lut.h), the part that is the same on every camera. */
#ifndef FENESTRA_COLOR_LUT_H
#define FENESTRA_COLOR_LUT_H
#include "fenestra_platform.h"
#include "lut_table.h"
#include "port_color_lut.h"

FxResult fx_color_lut_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a);
void fx_color_lut_stop(void);

/* For the task that is about to encode a picture. `id` is the same for the same buffer; f->flags is LUT_FRAME_420
 * or 0, the byte order of the chroma comes from the module. */
int fx_color_lut_wanted(void);
int fx_color_lut_neutral(void);                 /* there is a table, and it is to sit on the Neutral Picture Control */
/* Both return what the log calls `result`. */
uint32_t fx_color_lut_picture(const LutFrame *f, uint64_t id, uint32_t format);
uint32_t fx_color_lut_skip(uint32_t why, uint32_t format, uint32_t size);
uint32_t fx_color_lut_crc(void);                        /* of the table or grade in use, for the log */

/* From the Port. */
uint32_t fx_color_lut_place(void);                      /* COLOR_LUT_READY, _TAKEN or _FAILED */
void *fx_color_lut_take(uint32_t bytes);                /* 0 when the camera would not keep a reserve */
void fx_color_lut_give(void *memory);
void fx_color_lut_sync(const void *at, uint64_t bytes); /* cached lines back to memory, then dropped */
int fx_color_lut_wait(void);                            /* a millisecond or so; 0: cannot wait here */
uint32_t fx_color_lut_spent_us(void);           /* the first core, for all pictures together. It goes round after 71 minutes */
uint32_t fx_color_lut_us(void);                         /* a clock that wraps */
#endif
