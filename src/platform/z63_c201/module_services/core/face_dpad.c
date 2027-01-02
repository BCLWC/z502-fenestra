/* Pure C core for Z50II Slot 26 camera.af.face_dpad v1:
 * 2D directional subject picking, sticky lock with grace window, and Group 0 key filtering. */
#include "face_dpad.h"
#include "fenestra_memory.h"

enum {
    MSG_OFF_G0_DOWN    = 0x08u,
    MSG_OFF_G0_UP      = 0x0cu,
    MSG_OFF_G0_CHANGED = 0x10u,
    MSG_OFF_G0_PRESSED = 0x14u,
    MIN_FWD_CARDINAL   = 2,
    MIN_FWD_DIAGONAL   = 4,
    FALLBACK_PENALTY   = 1000000
};

static int32_t iabs32(int32_t v) { return v < 0 ? -v : v; }

static int cmd_to_vec(uint32_t cmd, int32_t *dx, int32_t *dy) {
    switch (cmd) {
    case FX_FACE_DPAD_CMD_UP:    *dx =  0; *dy = -1; return 1;
    case FX_FACE_DPAD_CMD_DOWN:  *dx =  0; *dy =  1; return 1;
    case FX_FACE_DPAD_CMD_LEFT:  *dx = -1; *dy =  0; return 1;
    case FX_FACE_DPAD_CMD_RIGHT: *dx =  1; *dy =  0; return 1;
    case FX_FACE_DPAD_CMD_UL:    *dx = -1; *dy = -1; return 1;
    case FX_FACE_DPAD_CMD_UR:    *dx =  1; *dy = -1; return 1;
    case FX_FACE_DPAD_CMD_DL:    *dx = -1; *dy =  1; return 1;
    case FX_FACE_DPAD_CMD_DR:    *dx =  1; *dy =  1; return 1;
    default: return 0;
    }
}

int32_t fx_face_dpad_pick(const FxFaceDpadCand *cands, uint32_t count,
                          int32_t anchor_idx, uint32_t cmd) {
    int32_t dx = 0, dy = 0;
    if (!cands || count < 2u || anchor_idx < 0 || (uint32_t)anchor_idx >= count) return -1;
    if (!cands[anchor_idx].has_pos || !cmd_to_vec(cmd, &dx, &dy)) return -1;

    const int32_t ax = (int32_t)cands[anchor_idx].cx;
    const int32_t ay = (int32_t)cands[anchor_idx].cy;
    const int diagonal = (dx != 0 && dy != 0);
    const int32_t min_fwd = diagonal ? MIN_FWD_DIAGONAL : MIN_FWD_CARDINAL;

    int32_t best_idx = -1;
    int64_t best_score = INT64_MAX;
    int32_t best_id = INT32_MAX;

    for (uint32_t i = 0u; i < count; ++i) {
        if ((int32_t)i == anchor_idx || !cands[i].offered || !cands[i].has_pos) continue;
        const int32_t vx = (int32_t)cands[i].cx - ax;
        const int32_t vy = (int32_t)cands[i].cy - ay;
        const int32_t fwd = vx * dx + vy * dy;
        if (fwd <= min_fwd) continue;
        const int32_t perp = iabs32(vx * dy - vy * dx);
        int64_t score = (perp <= fwd * 2)
            ? ((int64_t)fwd + (int64_t)perp * 2)
            : ((int64_t)FALLBACK_PENALTY + (int64_t)fwd + (int64_t)perp * 3);
        if (score < best_score || (score == best_score && cands[i].id < best_id)) {
            best_score = score;
            best_id = cands[i].id;
            best_idx = (int32_t)i;
        }
    }
    return best_idx;
}

static int32_t find_locked(const FxFaceDpadCand *cands, uint32_t count,
                           int32_t id, uint64_t birth) {
    if (id < 0) return -1;
    for (uint32_t i = 0u; i < count; ++i) {
        if (cands[i].id == id && cands[i].birth == birth) return (int32_t)i;
    }
    return -1;
}

static int32_t find_anchor(const FxFaceDpadCand *cands, uint32_t count,
                           int32_t locked_idx, int32_t cur_id) {
    if (locked_idx >= 0) return locked_idx;
    if (cur_id >= 0) {
        for (uint32_t i = 0u; i < count; ++i)
            if (cands[i].id == cur_id && cands[i].has_pos) return (int32_t)i;
    }
    for (uint32_t i = 0u; i < count; ++i)
        if (cands[i].chosen && cands[i].has_pos) return (int32_t)i;
    for (uint32_t i = 0u; i < count; ++i)
        if (cands[i].offered && cands[i].has_pos) return (int32_t)i;
    return -1;
}

int32_t fx_face_dpad_af_step(FxFaceDpadAfState *st, int active_auto,
                             const FxFaceDpadCand *cands, uint32_t count,
                             int32_t cur_id, uint32_t cmd, uint64_t now_ms,
                             uint32_t *out_hints) {
    if (!st || !out_hints) return -1;
    if (!active_auto) {
        if (st->locked_id >= 0) {
            st->locked_id = -1;
            st->locked_birth = 0u;
            st->unlocks++;
        }
        *out_hints = 0u;
        return -1;
    }

    uint32_t selectable = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        if (cands[i].offered && cands[i].has_pos) selectable++;
    }

    int32_t locked_idx = find_locked(cands, count, st->locked_id, st->locked_birth);

    if (cmd == FX_FACE_DPAD_CMD_CLEAR) {
        if (st->locked_id >= 0) {
            st->locked_id = -1;
            st->locked_birth = 0u;
            st->unlocks++;
            locked_idx = -1;
        }
    } else if (cmd >= FX_FACE_DPAD_CMD_UP && cmd <= FX_FACE_DPAD_CMD_DR) {
        const int32_t anchor = find_anchor(cands, count, locked_idx, cur_id);
        const int32_t picked = fx_face_dpad_pick(cands, count, anchor, cmd);
        if (picked >= 0) {
            st->locked_id = cands[picked].id;
            st->locked_birth = cands[picked].birth;
            st->last_seen_ms = now_ms;
            st->switches++;
            locked_idx = picked;
        }
    }

    int32_t override_id = -1;
    if (st->locked_id >= 0) {
        if (locked_idx >= 0) {
            st->last_seen_ms = now_ms;
            if (cands[locked_idx].offered) override_id = st->locked_id;
        } else if (now_ms >= st->last_seen_ms &&
                   (now_ms - st->last_seen_ms) > FX_FACE_DPAD_GRACE_MS) {
            st->locked_id = -1;
            st->locked_birth = 0u;
            st->unlocks++;
        }
    }

    uint32_t hints = FX_FACE_DPAD_HINT_ACTIVE;
    if (selectable >= 2u) hints |= FX_FACE_DPAD_HINT_MULTI;
    if (st->locked_id >= 0) hints |= FX_FACE_DPAD_HINT_LOCKED;
    *out_hints = hints;
    return override_id;
}

static uint32_t read_u32(const uint8_t *p, uint32_t off) {
    uint32_t v = 0u;
    memcpy(&v, p + off, sizeof(v));
    return v;
}

static void write_u32(uint8_t *p, uint32_t off, uint32_t v) {
    memcpy(p + off, &v, sizeof(v));
}

static uint32_t bits_to_cmd(uint32_t bits) {
    if (bits & FX_FACE_DPAD_G0_UP)    return FX_FACE_DPAD_CMD_UP;
    if (bits & FX_FACE_DPAD_G0_DOWN)  return FX_FACE_DPAD_CMD_DOWN;
    if (bits & FX_FACE_DPAD_G0_LEFT)  return FX_FACE_DPAD_CMD_LEFT;
    if (bits & FX_FACE_DPAD_G0_RIGHT) return FX_FACE_DPAD_CMD_RIGHT;
    if (bits & FX_FACE_DPAD_G0_UL)    return FX_FACE_DPAD_CMD_UL;
    if (bits & FX_FACE_DPAD_G0_UR)    return FX_FACE_DPAD_CMD_UR;
    if (bits & FX_FACE_DPAD_G0_DL)    return FX_FACE_DPAD_CMD_DL;
    if (bits & FX_FACE_DPAD_G0_DR)    return FX_FACE_DPAD_CMD_DR;
    return FX_FACE_DPAD_CMD_NONE;
}

uint32_t fx_face_dpad_filter_switch(FxFaceDpadKeyState *ks, uint8_t *msg,
                                    int can_intercept, uint32_t hints) {
    if (!ks || !msg) return FX_FACE_DPAD_CMD_NONE;

    uint32_t g0_down = read_u32(msg, MSG_OFF_G0_DOWN);
    uint32_t g0_up   = read_u32(msg, MSG_OFF_G0_UP);
    uint32_t g0_chg  = read_u32(msg, MSG_OFF_G0_CHANGED);
    uint32_t g0_prs  = read_u32(msg, MSG_OFF_G0_PRESSED);

    const uint32_t prev_down = ks->prev_g0_down;
    ks->prev_g0_down = g0_down;

    /* Always finish suppressing keys we already swallowed until physically released. */
    uint32_t suppress = ks->swallowed_g0;
    const uint32_t released = ks->swallowed_g0 & ~g0_down;
    ks->swallowed_g0 &= g0_down;

    uint32_t cmd = FX_FACE_DPAD_CMD_NONE;
    if (can_intercept && (hints & FX_FACE_DPAD_HINT_ACTIVE)) {
        /* Never intercept a key already physically held before this message (prev_down),
         * otherwise swallowing its eventual release would leave the camera stuck down. */
        const uint32_t rising = (g0_down & ~prev_down) | (g0_prs & ~prev_down);
        const uint32_t new_ok = rising & FX_FACE_DPAD_G0_OK & ~ks->swallowed_g0;
        const uint32_t new_dir = rising & FX_FACE_DPAD_G0_DIRS & ~ks->swallowed_g0;

        if (new_ok && (hints & FX_FACE_DPAD_HINT_LOCKED)) {
            cmd = FX_FACE_DPAD_CMD_CLEAR;
            suppress |= FX_FACE_DPAD_G0_OK;
            if (g0_down & FX_FACE_DPAD_G0_OK) ks->swallowed_g0 |= FX_FACE_DPAD_G0_OK;
        } else if (new_dir && (hints & FX_FACE_DPAD_HINT_MULTI)) {
            cmd = bits_to_cmd(new_dir);
            if (cmd != FX_FACE_DPAD_CMD_NONE) {
                suppress |= new_dir;
                ks->swallowed_g0 |= (new_dir & g0_down);
            }
        }
    }

    if (suppress || released) {
        const uint32_t mask = suppress | released;
        write_u32(msg, MSG_OFF_G0_DOWN,    g0_down & ~mask);
        write_u32(msg, MSG_OFF_G0_UP,      g0_up   & ~mask);
        write_u32(msg, MSG_OFF_G0_CHANGED, g0_chg  & ~mask);
        write_u32(msg, MSG_OFF_G0_PRESSED, g0_prs  & ~mask);
    }
    return cmd;
}
