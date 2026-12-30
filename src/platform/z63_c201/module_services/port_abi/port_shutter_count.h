#ifndef FENESTRA_PORT_SHUTTER_COUNT_H
#define FENESTRA_PORT_SHUTTER_COUNT_H
#include <stdint.h>

/* Wire types only. Open at version 1. Read-only camera shutter release counters. */
#define PORT_SHUTTER_COUNT_SERVICE "camera.system.shutter_count"
#define PORT_SHUTTER_COUNT_VERSION 1u

enum {
    PORT_SHUTTER_COUNT_READ = 0u
};

enum {
    PORT_SHUTTER_COUNT_FLAG_TOTAL      = 1u << 0,
    PORT_SHUTTER_COUNT_FLAG_MECHANICAL = 1u << 1,
    PORT_SHUTTER_COUNT_FLAG_ELECTRONIC = 1u << 2
};

typedef struct {
    uint32_t abi, bytes, flags, reserved;
    uint32_t total;       /* Total shutter releases (mech + EFCS + elec; EXIF 0x00A7) */
    uint32_t mechanical;  /* Mechanical / EFCS shutter releases (excludes pure elec) */
    uint32_t electronic;  /* Derived pure-electronic releases (total - mech, sat 0) */
    uint32_t pad;
} PortShutterCountInfo;

_Static_assert(sizeof(PortShutterCountInfo) == 32u, "shutter count wire ABI");
#endif
