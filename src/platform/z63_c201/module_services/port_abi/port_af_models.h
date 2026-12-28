/* "camera.af.models" version 2: dynamic SD-card hot-swap for EXPEED 7 IPU subject-detection models.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * The camera copies stock PCNNP detection models from ROM into a DRAM pool at boot. Any drop-in Z8M1 or raw
 * PCNNP model file placed in A:\FENESTRA\AI_MODELS\ (or legacy A:\AI_MODELS\) can be discovered at runtime
 * via AF_MODELS_SCAN + AF_MODELS_LIST and hot-swapped into its matching IPU DRAM slot without recompiling
 * the Port or plugins.
 *
 * Safety invariants (enforced before touching the IPU pool):
 *  1. Safe single-segment basename (rejects '/', '\\', ':', "..", leading '.').
 *  2. Z8M1 header magic/version/CRC-32 or raw PCNNP magic/header fields.
 *  3. Exact (hoff, plen) match to one of the 5 stock slots and DRAM slot span bounds.
 *  4. Exact file length (0x40 + plen for Z8M1; hoff + plen for raw PCNNP) with EOF check.
 *  5. Full streaming payload CRC-32 check (against Z8M1 payload_crc).
 *  6. Exact 16-byte stock IPU command head match (prevents incompatible network topologies).
 *  7. Short non-blocking IPU mutex hold, chunked D-cache clean, chunked DRAM readback CRC verification,
 *     and automatic ROM-only rollback on any fault, stop, detach, master-off, or shutdown.
 *
 * All messages are little endian, without pointers; reserved fields are zero. */
#ifndef PORT_AF_MODELS_H
#define PORT_AF_MODELS_H
#include <stdint.h>

#define AF_MODELS_NAME "camera.af.models"
#define AF_MODELS_VERSION 2u

enum {
    AF_MODELS_STATUS = 1u,          /* req: 0 B. Reply: AfModelsStatus */
    AF_MODELS_SCAN = 2u,            /* req: 0 B. Scans card dirs (header-only). Reply: AfModelsScanSummary */
    AF_MODELS_LIST = 3u,            /* req: AfModelsListQuery. Reply: AfModelsListPage */
    AF_MODELS_APPLY = 4u,           /* req: AfModelsApplyRequest (empty filename => restore that slot). Reply: AfModelsStatus */
    AF_MODELS_RESTORE = 5u          /* req: 0 B. Restores all managed slots to Stock from ROM only. Reply: AfModelsStatus */
};

#define AF_MODELS_SLOTS 5u          /* 0:bird(744), 1:animal(740), 2:airplane(754), 3:people(700), 4:vehicle(750) */
#define AF_MODELS_SLOT_ALL 0xffffffffu
#define AF_MODELS_NAME_BYTES 32u
#define AF_MODELS_MAX_DISCOVERED 32u
#define AF_MODELS_LIST_PAGE_MAX 8u

#define AF_MODELS_REQ_FORCE 1u      /* re-read from card even if effective_name already matches */

enum {
    AF_MODELS_SLOT_BIRD = 0u,
    AF_MODELS_SLOT_ANIMAL = 1u,
    AF_MODELS_SLOT_AIRPLANE = 2u,
    AF_MODELS_SLOT_PEOPLE = 3u,
    AF_MODELS_SLOT_VEHICLE = 4u
};

enum {
    AF_MODELS_FMT_NONE = 0u,
    AF_MODELS_FMT_Z8M1 = 1u,
    AF_MODELS_FMT_PCNNP = 2u
};

enum {
    AF_MODELS_UNKNOWN = 0u,
    AF_MODELS_STOCK,
    AF_MODELS_REQUESTED,
    AF_MODELS_APPLIED,
    AF_MODELS_FAILED,
    AF_MODELS_RESTORE_PENDING,
    AF_MODELS_RESTORED,
    AF_MODELS_NOT_READY
};

enum {
    AF_MODELS_OK = 0u,
    AF_MODELS_ERR_ARGUMENT,
    AF_MODELS_ERR_NOT_READY,
    AF_MODELS_ERR_POOL,
    AF_MODELS_ERR_ROM,
    AF_MODELS_ERR_OPEN,
    AF_MODELS_ERR_READ,
    AF_MODELS_ERR_HEADER,
    AF_MODELS_ERR_LENGTH,
    AF_MODELS_ERR_CRC,
    AF_MODELS_ERR_SLOT_MISMATCH,    /* file (hoff, plen) does not match requested slot */
    AF_MODELS_ERR_CMD_HEAD,
    AF_MODELS_ERR_ALLOC,
    AF_MODELS_ERR_LOCK,
    AF_MODELS_ERR_CHANGED,
    AF_MODELS_ERR_VERIFY,
    AF_MODELS_ERR_BUSY,
    AF_MODELS_ERR_RELOAD
};

typedef struct {
    uint32_t slot_filter;           /* 0..4 or AF_MODELS_SLOT_ALL */
    uint32_t offset;
} AfModelsListQuery;

typedef struct {
    uint32_t slot;                  /* 0..4 */
    uint32_t flags;                 /* 0 or AF_MODELS_REQ_FORCE */
    char filename[AF_MODELS_NAME_BYTES]; /* NUL-terminated basename; "" restores this slot to Stock ROM */
} AfModelsApplyRequest;

typedef struct {
    uint32_t total;                 /* total valid models discovered across all slots */
    uint32_t scan_seq;
    uint32_t slot_count[AF_MODELS_SLOTS];
    uint32_t skipped;               /* files skipped due to invalid header/size/format */
    uint32_t dirs_ok;               /* bitmask of directories opened successfully */
} AfModelsScanSummary;

typedef struct {
    uint32_t slot;                  /* 0..4 */
    uint32_t format;                /* AF_MODELS_FMT_Z8M1 or AF_MODELS_FMT_PCNNP */
    uint32_t model_version;         /* Z8M1 model_version, or 0 for raw PCNNP */
    uint32_t payload_crc;           /* Z8M1 header payload_crc, or 0 for raw PCNNP */
    uint32_t file_bytes;            /* exact file size in bytes */
    uint32_t dir_idx;               /* 0=FENESTRA\AI_MODELS\, 1=AI_MODELS\ */
    char filename[AF_MODELS_NAME_BYTES];
} AfModelsDiscovered;

typedef struct {
    uint32_t total;                 /* total entries matching slot_filter */
    uint32_t offset;
    uint32_t count;                 /* entries populated in items[0..count-1] */
    uint32_t scan_seq;
    AfModelsDiscovered items[AF_MODELS_LIST_PAGE_MAX];
} AfModelsListPage;

typedef struct {
    uint32_t state[AF_MODELS_SLOTS];
    uint32_t error[AF_MODELS_SLOTS];
    uint32_t deferred[AF_MODELS_SLOTS];
    uint32_t effective_crc[AF_MODELS_SLOTS];
    uint64_t slot_va[AF_MODELS_SLOTS];
    uint64_t flush_bytes;
    uint32_t request_seq;
    uint32_t applied_seq;
    uint32_t active_slot;           /* 0..4 or 0xffffffff */
    uint32_t pending_restore;       /* bit s: slot s pending ROM restore */
    uint32_t generation;
    uint32_t scan_seq;
    uint32_t discovered_total;
    uint32_t lock_tries;
    uint32_t lock_wait_ms;
    uint32_t lock_hold_max_us;
    uint32_t flushes;
    uint32_t transitions;
    uint32_t busy_count;
    uint32_t reserved;
    char effective_name[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    char requested_name[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
} AfModelsStatus;

_Static_assert(sizeof(AfModelsListQuery) == 8u, "af.models list query ABI");
_Static_assert(sizeof(AfModelsApplyRequest) == 40u, "af.models apply request ABI");
_Static_assert(sizeof(AfModelsScanSummary) == 36u, "af.models scan summary ABI");
_Static_assert(sizeof(AfModelsDiscovered) == 56u, "af.models discovered ABI");
_Static_assert(sizeof(AfModelsListPage) == 464u, "af.models list page ABI");
_Static_assert(sizeof(AfModelsStatus) == 504u, "af.models status ABI");
#endif
