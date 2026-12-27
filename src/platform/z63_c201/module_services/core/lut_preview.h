/* The same table for live view: many small pictures a second, 8 bit 4:2:0 with Cb before Cr. Colours are near, not
 * exact: everything is looked up in a second table that is made before, so every picture takes about the same time.
 * Photos go through lut_apply_rows. */
#ifndef FENESTRA_LUT_PREVIEW_H
#define FENESTRA_LUT_PREVIEW_H
#include "lut_table.h"

enum { LUT_PREVIEW_PAGES = 64 * 64, LUT_PREVIEW_LEVELS = 33, LUT_PREVIEW_STEPS = LUT_PREVIEW_PAGES + LUT_PREVIEW_LEVELS };

/* 1.14 MiB. Y: at the nearest multiple of 4 of the chroma, exact in Y. Chroma: a node every 8, interpolated between
 * the chroma nodes and taken from the nearest Y. */
typedef struct {
    uint8_t y[LUT_PREVIEW_PAGES][256];                                      /* [Cr / 4 * 64 + Cb / 4][Y] */
    uint32_t c[LUT_PREVIEW_LEVELS][LUT_PREVIEW_LEVELS][LUT_PREVIEW_LEVELS]; /* [Y / 8][Cr / 8][Cb / 8] = Cb | Cr << 16 */
    uint32_t done;                                                          /* usable at LUT_PREVIEW_STEPS */
} LutPreview;

void lut_preview_begin(LutPreview *p);
/* The next `steps` steps, 1.05 million samples in all. `t` may not change until it is complete. */
LutResult lut_preview_build(LutPreview *p, const LutTable *t, uint32_t steps);
/* The whole picture from `from` to `to`: same size, both LUT_FRAME_420, not overlapping. */
LutResult lut_preview_frame(const LutPreview *p, const LutFrame *from, const LutFrame *to);
#endif
