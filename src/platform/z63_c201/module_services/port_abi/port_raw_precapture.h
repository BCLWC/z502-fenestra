/* "camera.photo.raw_precapture" version 1: the 14-bit TicoRAW HE NEF of the frames taken before the shutter is fully
 * pressed, in a camera's pre-release capture (C15, C30) modes.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * The Port owns the places in the camera's still pipeline where a pre-release frame is marked for a still, kept from
 * release, put back into its still request and filled into the still writer, and it owns the ledger of the frames in
 * flight. While the service is enabled and the camera is in one of the release modes the Port converts, a still the
 * camera admits becomes a 14-bit HE NEF with the camera's own JPEG previews. In every other mode, and while the
 * service is off, the camera writes its own files. A frame already admitted finishes as RAW even if the service is
 * turned off, its binding closes or a fault arrives before the still is written.
 *
 * `enabled` lasts for this session only: it starts off and the camera's saved settings are never changed. All messages
 * are little endian, without pointers; reserved fields are zero. */
#ifndef PORT_RAW_PRECAPTURE_H
#define PORT_RAW_PRECAPTURE_H
#include <stdint.h>
#define RAW_PRECAPTURE_NAME "camera.photo.raw_precapture"
#define RAW_PRECAPTURE_VERSION 1u
#define RAW_PRECAPTURE_SITES 7u
enum {
    RAW_PRECAPTURE_STATUS = 1u,     /* no data. Reply: RawPrecaptureStatus */
    RAW_PRECAPTURE_SET,             /* RawPrecaptureSet. Reply: RawPrecaptureStatus with the new state.
                                       FX_ARGUMENT: enabled not 0 or 1, or reserved not zero;
                                       FX_STATE: not installed, see `reason` */
    RAW_PRECAPTURE_SET_BURST        /* RawPrecaptureBurst. Reply: RawPrecaptureStatus with the new state.
                                       FX_ARGUMENT: burst_mode >= RAW_PRECAPTURE_BURST_COUNT, or reserved not zero;
                                       FX_STATE: not installed, see `reason` */
};
enum { RAW_PRECAPTURE_READY = 0u,
       RAW_PRECAPTURE_TAKEN,        /* a place holds neither the camera's instruction nor the Port's */
       RAW_PRECAPTURE_FAILED };
enum { RAW_PRECAPTURE_BURST_STOCK = 0u, /* C15: 5/8/15 (0.3/0.5/1s), C30: 9/15/30 (0.3/0.5/1s) */
       RAW_PRECAPTURE_BURST_2X    = 1u, /* C15: 8/15/30 (2s), C30: 15/30/45 (1.5s) */
       RAW_PRECAPTURE_BURST_MAX   = 2u, /* C15: 8/15/45 (3s), C30: 15/30/60 (2s) */
       RAW_PRECAPTURE_BURST_COUNT = 3u };
typedef struct { uint32_t enabled, reserved; } RawPrecaptureSet;
typedef struct { uint32_t burst_mode, reserved; } RawPrecaptureBurst;
/* Release-mode words reported in RawPrecaptureStatus.mode. Other nonzero values are modes the service passes
 * through; zero means the camera's mode could not be read. */
enum { RAW_PRECAPTURE_MODE_C30 = 3u, RAW_PRECAPTURE_MODE_C15 = 6u };
typedef struct {
    uint32_t enabled;               /* 0: off; 1: on */
    uint32_t reason;                /* RAW_PRECAPTURE_READY.. */
    uint32_t mode;                  /* the camera's release mode word now; 0 when not readable */
    uint32_t inflight;              /* admitted frames not yet finished */
    uint32_t marks;                 /* still requests the Port admitted since it started */
    uint32_t keeps;                 /* frames kept from release */
    uint32_t restores;              /* kept frames put back into their request */
    uint32_t fills;                 /* stills given the HE TicoRAW descriptor and previews */
    uint32_t rejects;               /* role calls examined and left to the camera */
    uint32_t mark_sites;            /* bit i: mark site i has admitted at least one frame */
    uint32_t burst_mode;            /* RAW_PRECAPTURE_BURST_STOCK..MAX */
    uint32_t reserved[5];
} RawPrecaptureStatus;
_Static_assert(sizeof(RawPrecaptureSet) == 8u && sizeof(RawPrecaptureBurst) == 8u &&
               sizeof(RawPrecaptureStatus) == 64u, "camera.photo.raw_precapture v1");
#endif
