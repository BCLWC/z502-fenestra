/* Pure-C Single-point AF subject-detection ROI filter core.
 * No firmware addresses, no heap allocations. */
#ifndef FENESTRA_CORE_SPAF_H
#define FENESTRA_CORE_SPAF_H
#include <stdint.h>

enum {
    FX_SPAF_GRID_COLS       = 29u,
    FX_SPAF_GRID_ROWS       = 17u,
    FX_SPAF_CURSOR_OFFSET   = 4,
    FX_SPAF_CURSOR_SENTINEL = 0x7fffu,
    FX_SPAF_CENTER_X        = 14u,
    FX_SPAF_CENTER_Y        = 7u,
    FX_SPAF_MAX_CANDS       = 6u,
    FX_SPAF_CLS_NONE        = 3u,
    FX_SPAF_STATUS_RETAIN   = 0u,
    FX_SPAF_STATUS_ACQUIRE  = 1u,
    FX_SPAF_STATUS_PLACE    = 4u,
    FX_SPAF_STATUS_NOBODY   = 10u,
    FX_SPAF_SUBTYPE_PLACE   = 5u
};

enum {
    FX_SPAF_DECISION_PASSTHROUGH = 0u,
    FX_SPAF_DECISION_RETAIN      = 1u,
    FX_SPAF_DECISION_ACQUIRE     = 2u,
    FX_SPAF_DECISION_NONE        = 3u
};

typedef struct {
    int16_t x0, y0, x1, y1;
} FxSpafRect;

typedef struct {
    int16_t cx, cy;
    uint16_t w, h;
} FxSpafBox;

typedef struct {
    FxSpafBox primary;
    FxSpafBox fallback;
    uint32_t cls;
    uint8_t valid;
    uint8_t suppressed;
    uint8_t allowed;
    uint8_t pad;
} FxSpafSubject;

typedef struct {
    uint32_t kind;       /* FX_SPAF_DECISION_* */
    uint32_t status;     /* 0=retain, 1=acquire, 4/10=none */
    uint32_t cand_idx;   /* Valid when kind == FX_SPAF_DECISION_ACQUIRE */
    uint32_t commit_cls; /* Subject class passed to target_commit */
} FxSpafDecision;

void fx_spaf_decode_cursor(uint16_t raw_x, uint16_t raw_y, uint16_t *out_cx, uint16_t *out_cy);
void fx_spaf_build_grid_rects(uint16_t cx, uint16_t cy, uint16_t grid_1x1[4], uint16_t grid_3x3[4]);
FxSpafDecision fx_spaf_select(const FxSpafSubject *tracked,
                              const FxSpafSubject *cands,
                              uint32_t cand_count,
                              const FxSpafRect *px_1x1,
                              const FxSpafRect *px_3x3,
                              uint32_t hysteresis_mode,
                              uint32_t sub_detect_type);
#endif
