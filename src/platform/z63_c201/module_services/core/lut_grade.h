/* The other kind of camera.color.lut: a grade for the camera's own colour hardware (ColorLutGrade in port_color_lut.h).
 * After z52-fxcore by Wayne-u (https://github.com/Wayne-u/z52-fxcore), used with permission. See NOTICE. */
#ifndef FENESTRA_LUT_GRADE_H
#define FENESTRA_LUT_GRADE_H
#include <stdint.h>
#include "fenestra_platform.h"
#include "port_color_lut.h"

/* a flag of the grade beside those of port_color_lut.h: it is to sit on the Neutral Picture Control. Never from a module */
enum { LUT_GRADE_NEUTRAL = 1 << 30 };
int fx_lut_grade_valid(const ColorLutGrade *g);

/* What the camera would use, changed to the same plus the grade. */
void fx_lut_grade_matrix(const ColorLutGrade *g, int16_t matrix[9]);
void fx_lut_grade_curve(const ColorLutGrade *g, uint32_t channel, uint16_t curve[65]);
void fx_lut_grade_chroma(const ColorLutGrade *g, int16_t *const rows[6]);

/* Requests, one at a time. FX_BUSY when all places are being read. set: for photos and live view, 0 ends all grades.
 * show: for live view only. no_photos: photos have none any more, live view keeps one that is its own. */
FxResult fx_lut_grade_set(const ColorLutGrade *g);
FxResult fx_lut_grade_show(const ColorLutGrade *g);
void fx_lut_grade_no_photos(void);
void fx_lut_grade_live(int on);
int fx_lut_grade_is_live(void);

/* The tasks that prepare pictures. A grade has a number, 0: none. take: 0 when that one is gone already. */
uint32_t fx_lut_grade_now(void);                /* for photos */
uint32_t fx_lut_grade_shown(void);              /* for live view, if that is on */
int fx_lut_grade_neutral(uint32_t number);
const ColorLutGrade *fx_lut_grade_take(uint32_t number);
void fx_lut_grade_give(const ColorLutGrade *g);

typedef struct { uint32_t photos, frames, skipped, skip; } LutGradeCount;
void fx_lut_grade_count(LutGradeCount *out);
void fx_lut_grade_photo(uint32_t skip);         /* COLOR_LUT_SKIP_NONE: has the grade */
void fx_lut_grade_frame(void);

/* From the Port too: did the colour hardware give this photo its colours, whatever is in use by now? `photo` as the
 * back stage of the camera has it. */
int fx_lut_grade_has(uint64_t photo);
uint32_t fx_lut_grade_place(void);              /* from the Port, like fx_color_lut_place */
uint32_t fx_lut_grade_base_place(void);         /* the same for LUT_GRADE_NEUTRAL, also with a table */
#endif
