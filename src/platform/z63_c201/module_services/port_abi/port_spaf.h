#ifndef FENESTRA_PORT_SPAF_H
#define FENESTRA_PORT_SPAF_H
#include <stdint.h>

/* Wire types only. Open at version 1.
 * Enables eye/face/subject detection inside Single-point AF with 1x1 acquire /
 * 3x3 retain hysteresis (or strict 1x1) and optional dual-box display.
 * Pinpoint AF, Dynamic-area AF, and touch-tracking remain stock. */
#define FX_SPAF_SVC     "camera.af.spaf"
#define FX_SPAF_VERSION 1u

enum {
    FX_SPAF_GET     = 1u,
    FX_SPAF_SET     = 2u,
    FX_SPAF_RESTORE = 3u
};

enum {
    FX_SPAF_HYST_3X3 = 0u, /* 1x1 acquire, clamped 3x3 retain */
    FX_SPAF_HYST_1X1 = 1u  /* strict 1x1 acquire and retain */
};

typedef struct {
    uint32_t enabled;         /* 0 = Off (stock), 1 = On */
    uint32_t hysteresis_mode; /* FX_SPAF_HYST_3X3 or FX_SPAF_HYST_1X1 */
    uint32_t dual_box;        /* 0 = Off, 1 = On (dual-box state 6) */
    uint32_t reserved;        /* must be 0 */
} FxSpafConfig;

typedef struct {
    FxSpafConfig config;
    uint32_t active;          /* 1 when enabled and master switch is on */
    uint32_t s1_hits;         /* Single-point AF producer invocations */
    uint32_t s1_acquired;     /* New targets acquired inside 1x1 cell */
    uint32_t s1_retained;     /* Existing targets retained in ROI */
    uint32_t s2_dualbox_hits; /* Dual-box state 6 overrides applied */
    uint32_t arb_refreshes;   /* Arbitrator refresh cycles triggered */
} FxSpafStatus;

_Static_assert(sizeof(FxSpafConfig) == 16u, "spaf config wire ABI");
_Static_assert(sizeof(FxSpafStatus) == 40u, "spaf status wire ABI");
#endif
