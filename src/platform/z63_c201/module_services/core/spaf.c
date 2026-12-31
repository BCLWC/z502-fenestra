/* Pure-C Single-point AF subject-detection ROI filter core.
 * Implements 1x1 acquire / clamped 3x3 retain hysteresis (or strict 1x1). */
#include "spaf.h"
#include "../port_abi/port_spaf.h"

static int valid_rect(const FxSpafRect *r) {
    return r && r->x1 > r->x0 && r->y1 > r->y0;
}

static int box_overlaps_rect(const FxSpafBox *b, const FxSpafRect *r) {
    if (!b || b->w == 0u || b->h == 0u) return 0;
    const int32_t hw = (int32_t)(b->w / 2u);
    const int32_t hh = (int32_t)(b->h / 2u);
    const int32_t left = (int32_t)b->cx - hw;
    const int32_t right = left + (int32_t)b->w;
    const int32_t top = (int32_t)b->cy - hh;
    const int32_t bottom = top + (int32_t)b->h;
    return right > (int32_t)r->x0 && left < (int32_t)r->x1 &&
           bottom > (int32_t)r->y0 && top < (int32_t)r->y1;
}

static int32_t abs_i32(int32_t v) {
    return (v < 0) ? -v : v;
}

static uint32_t manhattan_dist(const FxSpafBox *b, int32_t pcx, int32_t pcy) {
    return (uint32_t)(abs_i32((int32_t)b->cx - pcx) + abs_i32((int32_t)b->cy - pcy));
}

static int subject_overlaps(const FxSpafSubject *s, const FxSpafRect *r,
                            int32_t pcx, int32_t pcy,
                            uint32_t *out_dist, int *out_primary) {
    if (box_overlaps_rect(&s->primary, r)) {
        if (out_dist) *out_dist = manhattan_dist(&s->primary, pcx, pcy);
        if (out_primary) *out_primary = 1;
        return 1;
    }
    if (s->primary.w == 0u && box_overlaps_rect(&s->fallback, r)) {
        if (out_dist) *out_dist = manhattan_dist(&s->fallback, pcx, pcy);
        if (out_primary) *out_primary = 0;
        return 1;
    }
    return 0;
}

void fx_spaf_decode_cursor(uint16_t raw_x, uint16_t raw_y, uint16_t *out_cx, uint16_t *out_cy) {
    if (!out_cx || !out_cy) return;
    if (raw_x == FX_SPAF_CURSOR_SENTINEL || raw_y == FX_SPAF_CURSOR_SENTINEL) {
        *out_cx = FX_SPAF_CENTER_X;
        *out_cy = FX_SPAF_CENTER_Y;
        return;
    }
    int32_t cx = (int32_t)(int16_t)raw_x - FX_SPAF_CURSOR_OFFSET;
    int32_t cy = (int32_t)(int16_t)raw_y - FX_SPAF_CURSOR_OFFSET;
    if (cx < 0) cx = 0;
    if (cx > (int32_t)(FX_SPAF_GRID_COLS - 1u)) cx = (int32_t)(FX_SPAF_GRID_COLS - 1u);
    if (cy < 0) cy = 0;
    if (cy > (int32_t)(FX_SPAF_GRID_ROWS - 1u)) cy = (int32_t)(FX_SPAF_GRID_ROWS - 1u);
    *out_cx = (uint16_t)cx;
    *out_cy = (uint16_t)cy;
}

void fx_spaf_build_grid_rects(uint16_t cx, uint16_t cy, uint16_t grid_1x1[4], uint16_t grid_3x3[4]) {
    if (cx >= FX_SPAF_GRID_COLS) cx = (uint16_t)(FX_SPAF_GRID_COLS - 1u);
    if (cy >= FX_SPAF_GRID_ROWS) cy = (uint16_t)(FX_SPAF_GRID_ROWS - 1u);
    if (grid_1x1) {
        grid_1x1[0] = cx;
        grid_1x1[1] = cy;
        grid_1x1[2] = (uint16_t)(cx + 1u);
        grid_1x1[3] = (uint16_t)(cy + 1u);
    }
    if (grid_3x3) {
        grid_3x3[0] = (cx > 0u) ? (uint16_t)(cx - 1u) : 0u;
        grid_3x3[1] = (cy > 0u) ? (uint16_t)(cy - 1u) : 0u;
        grid_3x3[2] = ((uint32_t)cx + 2u <= FX_SPAF_GRID_COLS) ? (uint16_t)(cx + 2u) : (uint16_t)FX_SPAF_GRID_COLS;
        grid_3x3[3] = ((uint32_t)cy + 2u <= FX_SPAF_GRID_ROWS) ? (uint16_t)(cy + 2u) : (uint16_t)FX_SPAF_GRID_ROWS;
    }
}

FxSpafDecision fx_spaf_select(const FxSpafSubject *tracked,
                              const FxSpafSubject *cands,
                              uint32_t cand_count,
                              const FxSpafRect *px_1x1,
                              const FxSpafRect *px_3x3,
                              uint32_t hysteresis_mode,
                              uint32_t sub_detect_type) {
    FxSpafDecision out = { FX_SPAF_DECISION_PASSTHROUGH, 0u, 0u, FX_SPAF_CLS_NONE };
    const FxSpafRect *retain = (hysteresis_mode == FX_SPAF_HYST_1X1) ? px_1x1 : px_3x3;
    if (!valid_rect(px_1x1) || !valid_rect(retain)) {
        return out;
    }

    const int32_t pcx = ((int32_t)px_1x1->x0 + (int32_t)px_1x1->x1) / 2;
    const int32_t pcy = ((int32_t)px_1x1->y0 + (int32_t)px_1x1->y1) / 2;

    if (tracked && tracked->valid && tracked->cls != FX_SPAF_CLS_NONE && tracked->allowed) {
        if (subject_overlaps(tracked, retain, pcx, pcy, 0, 0)) {
            out.kind = FX_SPAF_DECISION_RETAIN;
            out.status = FX_SPAF_STATUS_RETAIN;
            out.cand_idx = 0u;
            out.commit_cls = tracked->cls;
            return out;
        }
    }

    if (cands) {
        const uint32_t n = (cand_count > FX_SPAF_MAX_CANDS) ? FX_SPAF_MAX_CANDS : cand_count;
        int32_t best_idx = -1;
        uint32_t best_dist = UINT32_MAX;
        int best_primary = 0;
        uint32_t best_cls = FX_SPAF_CLS_NONE;

        for (uint32_t i = 0u; i < n; ++i) {
            const FxSpafSubject *c = &cands[i];
            if (!c->valid || c->suppressed || c->cls == FX_SPAF_CLS_NONE || !c->allowed) {
                continue;
            }
            uint32_t dist = 0u;
            int is_primary = 0;
            if (!subject_overlaps(c, px_1x1, pcx, pcy, &dist, &is_primary)) {
                continue;
            }
            if (best_idx < 0 || dist < best_dist || (dist == best_dist && is_primary > best_primary)) {
                best_idx = (int32_t)i;
                best_dist = dist;
                best_primary = is_primary;
                best_cls = c->cls;
            }
        }

        if (best_idx >= 0) {
            out.kind = FX_SPAF_DECISION_ACQUIRE;
            out.status = FX_SPAF_STATUS_ACQUIRE;
            out.cand_idx = (uint32_t)best_idx;
            out.commit_cls = best_cls;
            return out;
        }
    }

    out.kind = FX_SPAF_DECISION_NONE;
    out.status = (sub_detect_type == FX_SPAF_SUBTYPE_PLACE) ? FX_SPAF_STATUS_PLACE : FX_SPAF_STATUS_NOBODY;
    out.cand_idx = 0u;
    out.commit_cls = FX_SPAF_CLS_NONE;
    return out;
}
