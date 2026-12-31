#ifndef FENESTRA_PORT_LENS_INFO_H
#define FENESTRA_PORT_LENS_INFO_H
#include <stdint.h>

/* Wire types only. Open at version 1. Read-only live lens telemetry and HUD overlay. */
#define FX_LENS_INFO_SVC "camera.lens.info"
#define FX_LENS_INFO_VERSION 1u

enum {
    FX_LENS_INFO_READ = 0u,
    FX_LENS_INFO_SET = 1u,
    FX_LENS_INFO_RESTORE = 2u
};

enum {
    FX_LENS_UNIT_METERS = 0u,
    FX_LENS_UNIT_FEET = 1u
};

enum {
    FX_LENS_POS_TL = 0u,
    FX_LENS_POS_TR = 1u,
    FX_LENS_POS_BL = 2u,
    FX_LENS_POS_BR = 3u
};

enum {
    FX_LENS_FLAG_FOCAL = 1u << 0,
    FX_LENS_FLAG_EXACT_FOCAL = 1u << 1,
    FX_LENS_FLAG_DIST_MM = 1u << 2,
    FX_LENS_FLAG_DIST_INF = 1u << 3,
    FX_LENS_FLAG_DIST_ACTIVE = 1u << 4
};

typedef struct {
    uint8_t enabled;
    uint8_t unit;
    uint8_t eq35;
    uint8_t position;
} FxLensInfoConfig;

typedef struct {
    uint32_t abi;
    uint32_t bytes;
    uint32_t flags;
    uint32_t reserved;
    FxLensInfoConfig config;
    uint32_t focal_x10;
    uint32_t exact_focal_x10;
    uint32_t dist_mm;
    uint32_t dist_mft;
    int32_t mf_bar;
    uint32_t pad;
} FxLensInfoStatus;

_Static_assert(sizeof(FxLensInfoConfig) == 4u, "lens info config wire ABI");
_Static_assert(sizeof(FxLensInfoStatus) == 44u, "lens info status wire ABI");
#endif
