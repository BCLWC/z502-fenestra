#ifndef FENESTRA_Z502_CORE_FACE_DPAD_H
#define FENESTRA_Z502_CORE_FACE_DPAD_H
#include <stdint.h>

enum {
    FX_FACE_DPAD_MAX_CANDS = 26u,
    FX_FACE_DPAD_GRACE_MS  = 1200u,
    FX_FACE_DPAD_STALE_MS  = 500u
};

enum {
    FX_FACE_DPAD_CMD_NONE  = 0u,
    FX_FACE_DPAD_CMD_UP    = 1u,
    FX_FACE_DPAD_CMD_DOWN  = 2u,
    FX_FACE_DPAD_CMD_LEFT  = 3u,
    FX_FACE_DPAD_CMD_RIGHT = 4u,
    FX_FACE_DPAD_CMD_UL    = 5u,
    FX_FACE_DPAD_CMD_UR    = 6u,
    FX_FACE_DPAD_CMD_DL    = 7u,
    FX_FACE_DPAD_CMD_DR    = 8u,
    FX_FACE_DPAD_CMD_CLEAR = 9u
};

enum {
    FX_FACE_DPAD_HINT_ACTIVE = 1u << 0,
    FX_FACE_DPAD_HINT_MULTI  = 1u << 1,
    FX_FACE_DPAD_HINT_LOCKED = 1u << 2
};

/* Group 0 button masks verified on Nikon Z50II C1.03 (0x40d43d88, 0x42979440, G0[9]). */
enum {
    FX_FACE_DPAD_G0_UL    = 0x00000001u,
    FX_FACE_DPAD_G0_DL    = 0x00000002u,
    FX_FACE_DPAD_G0_UR    = 0x00000004u,
    FX_FACE_DPAD_G0_DR    = 0x00000008u,
    FX_FACE_DPAD_G0_UP    = 0x00000010u,
    FX_FACE_DPAD_G0_DOWN  = 0x00000020u,
    FX_FACE_DPAD_G0_LEFT  = 0x00000040u,
    FX_FACE_DPAD_G0_RIGHT = 0x00000080u,
    FX_FACE_DPAD_G0_DIRS  = 0x000000ffu,
    FX_FACE_DPAD_G0_OK    = 0x00100000u
};

typedef struct {
    int32_t  id;
    uint64_t birth;
    int16_t  cx;
    int16_t  cy;
    uint8_t  chosen;
    uint8_t  offered;
    uint8_t  has_pos;
    uint8_t  pad;
} FxFaceDpadCand;

typedef struct {
    int32_t  locked_id;
    uint64_t locked_birth;
    uint64_t last_seen_ms;
    uint32_t switches;
    uint32_t unlocks;
} FxFaceDpadAfState;

typedef struct {
    uint32_t swallowed_g0;
    uint32_t prev_g0_down;
} FxFaceDpadKeyState;

/* Pick the nearest offered candidate strictly in the requested screen direction.
 * Returns candidate index in [0..count-1], or -1 if none lies in that direction. */
int32_t fx_face_dpad_pick(const FxFaceDpadCand *cands, uint32_t count,
                          int32_t anchor_idx, uint32_t cmd);

/* Advance the AF-task lock state machine for one Auto-area AF frame.
 * Returns subject ID to inject via MODE_SUBJECT, or -1 for stock AF behavior. */
int32_t fx_face_dpad_af_step(FxFaceDpadAfState *st, int active_auto,
                             const FxFaceDpadCand *cands, uint32_t count,
                             int32_t cur_id, uint32_t cmd, uint64_t now_ms,
                             uint32_t *out_hints);

/* Filter one 0x188-byte switch message on the shooting switch task.
 * Returns FX_FACE_DPAD_CMD_* if a command should be posted to the AF task, else 0.
 * Consumes handled Group 0 bits in-place so Nikon does not double-step or open tracking. */
uint32_t fx_face_dpad_filter_switch(FxFaceDpadKeyState *ks, uint8_t *msg,
                                    int can_intercept, uint32_t hints);

#endif
