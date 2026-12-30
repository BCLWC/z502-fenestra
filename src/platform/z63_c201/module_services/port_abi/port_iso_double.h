#ifndef FENESTRA_PORT_ISO_DOUBLE_H
#define FENESTRA_PORT_ISO_DOUBLE_H
#include <stdint.h>

/* Wire types only. Open at version 1.
 * Double-press the physical ISO button on the shooting screen to toggle Auto ISO
 * (Photo P/S/A/M and Movie M, respecting stock Auto ISO availability). */
#define PORT_ISO_DOUBLE_SERVICE "camera.exposure.iso_double"
#define PORT_ISO_DOUBLE_VERSION 1u

enum {
    PORT_ISO_DOUBLE_STATUS  = 0u,
    PORT_ISO_DOUBLE_SET     = 1u,
    PORT_ISO_DOUBLE_RESTORE = 2u
};

enum {
    PORT_ISO_DOUBLE_READY  = 0u,
    PORT_ISO_DOUBLE_TAKEN  = 1u,
    PORT_ISO_DOUBLE_FAILED = 2u
};

typedef struct {
    uint32_t enabled;   /* 0 = Off (stock), 1 = On */
    uint32_t reserved;  /* must be 0 */
} PortIsoDoubleSet;

typedef struct {
    uint32_t abi, bytes, reason, enabled;
    uint32_t toggles;    /* Successful Auto ISO toggles since boot */
    uint32_t blocked;    /* Double presses ignored because Auto ISO was locked */
    uint32_t last_value; /* Last Auto ISO value written (0 = Off, 1 = On) */
    uint32_t reserved;
} PortIsoDoubleStatus;

_Static_assert(sizeof(PortIsoDoubleSet) == 8u, "iso double set wire ABI");
_Static_assert(sizeof(PortIsoDoubleStatus) == 32u, "iso double status wire ABI");
#endif
