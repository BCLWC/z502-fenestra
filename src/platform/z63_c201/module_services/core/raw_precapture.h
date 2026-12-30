/* camera.photo.raw_precapture v1 (port_raw_precapture.h), the part that is the same on every camera.
 *
 * A ledger of the still requests a Port admitted, the RAW frame each one keeps, and how far each one has gone:
 * admitted at its mark, kept from release, put back into its request and filled into the still writer. Completion
 * follows the ledger rather than the on switch: a frame admitted before the service is turned off, its binding closes
 * or a fault arrives is still kept, put back and filled; only new marks are left to the camera.
 *
 * A Port adds the binding, one gate per mark site and the entry points of the last section. It reads the camera's
 * memory itself and hands what it saw here; nothing here touches the camera. */
#ifndef FENESTRA_RAW_PRECAPTURE_H
#define FENESTRA_RAW_PRECAPTURE_H
#include "fenestra_platform.h"
#include "port_raw_precapture.h"

/* The camera's own rules, which the Port fills in once. */
typedef struct {
    uint32_t ledger;             /* entries in the ledger, 40..256 */
    uint32_t modes[2];           /* release modes whose stills the Port converts: C15 and C30 */
    uint32_t kind_ok;            /* word at the start of a live still request */
    uint32_t qual_raw;           /* qualifier while the stock mark runs for a RAW still */
    uint32_t qual_idle;          /* qualifier of a still request at rest */
    uint64_t q_offset;           /* the second pointer beside M is M plus this */
    uint32_t records_max;        /* most member records a request may list */
    uint32_t raw_member_id;      /* low nibble of a member record that names the RAW member */
} FxRawPrecaptureLimits;
extern const FxRawPrecaptureLimits fx_raw_precapture_limits;

/* What a mark gate read from the still request. `readable` is 0 when a read or range check failed. */
typedef struct {
    uint64_t m, q;
    uint32_t kind, qual;
    uint32_t site, mode;
    uint32_t readable;
} FxRawPrecaptureMark;

/* What a keep, restore or fill gate read from a still request and its frame. */
typedef struct {
    uint64_t m;                  /* the request's M, the ledger key */
    uint64_t r;                  /* the request itself */
    uint64_t frame;              /* E: the RAW frame; 0 where the role has none */
    uint64_t slot;               /* the request's own field that holds E */
    uint32_t kind, qual;         /* M's words as the role found them */
    uint32_t records;            /* member records the request lists */
    uint32_t raw_member;         /* 1: one of them is the RAW member */
    uint32_t mode;               /* release mode word now */
    uint32_t readable;           /* 1: every read succeeded */
} FxRawPrecaptureFrame;

FxResult fx_raw_precapture_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a);
void fx_raw_precapture_stop(void);
void fx_raw_precapture_tick(void);

/* ---- for the Port ---- */
uint32_t fx_raw_precapture_place(void);      /* RAW_PRECAPTURE_READY, _TAKEN or _FAILED, from the route words */
uint32_t fx_raw_precapture_mode(void);       /* the camera's release mode word now */
uint32_t fx_raw_precapture_burst_mode(void); /* RAW_PRECAPTURE_BURST_STOCK..MAX */
uint64_t fx_raw_precapture_clock_ms(void);   /* monotonic millisecond clock */
int fx_raw_precapture_wanted(uint32_t mode); /* 1: on, and a release mode this service converts */
int fx_raw_precapture_busy(void);            /* 1: a frame in the ledger is not yet finished */
/* 1: admit this request now; the gate sets qual_raw around the stock mark and qual_idle after it. */
int fx_raw_precapture_mark(const FxRawPrecaptureMark *in);
/* 1: keep this frame; the gate stores frame at the caller's stack slot and skips the stock release. */
int fx_raw_precapture_keep(const FxRawPrecaptureFrame *in);
/* The frame to put back into the request's slot, or 0; the gate calls the stock timer either way. */
uint64_t fx_raw_precapture_restore(const FxRawPrecaptureFrame *in);
/* 1: fill the still of this request; call fx_raw_precapture_filled once the writes are done. */
int fx_raw_precapture_fill(const FxRawPrecaptureFrame *in);
void fx_raw_precapture_filled(uint64_t m);
void fx_raw_precapture_reject(void);         /* a role call examined and left to the camera */
#endif
