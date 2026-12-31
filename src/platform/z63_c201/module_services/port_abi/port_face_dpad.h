#ifndef FENESTRA_PORT_FACE_DPAD_H
#define FENESTRA_PORT_FACE_DPAD_H
#include <stdint.h>

/* Wire types only. Open at version 1.
 * In Auto-area AF with Subject Detection active and >= 2 subjects detected,
 * pressing the multi-selector (Up/Down/Left/Right) selects the nearest subject
 * in that screen direction and locks onto it; pressing OK unlocks back to stock
 * Auto-area AF. Single-point, Wide-area, and 3D-tracking are untouched. */
#define PORT_FACE_DPAD_SERVICE "camera.af.face_dpad"
#define PORT_FACE_DPAD_VERSION 1u

enum {
    PORT_FACE_DPAD_STATUS  = 0u,
    PORT_FACE_DPAD_SET     = 1u,
    PORT_FACE_DPAD_RESTORE = 2u
};

enum {
    PORT_FACE_DPAD_READY  = 0u,
    PORT_FACE_DPAD_TAKEN  = 1u,
    PORT_FACE_DPAD_FAILED = 2u
};

typedef struct {
    uint32_t enabled;   /* 0 = Off (stock), 1 = On */
    uint32_t reserved;  /* must be 0 */
} PortFaceDpadSet;

typedef struct {
    uint32_t abi, bytes, reason, enabled;
    uint32_t switches;   /* Successful D-pad subject switches since boot */
    uint32_t unlocks;    /* OK-button or automatic unlocks since boot */
    int32_t  locked_id;  /* Currently locked subject ID, or -1 if unlocked */
    uint32_t reserved;
} PortFaceDpadStatus;

_Static_assert(sizeof(PortFaceDpadSet) == 8u, "face dpad set wire ABI");
_Static_assert(sizeof(PortFaceDpadStatus) == 32u, "face dpad status wire ABI");
#endif
