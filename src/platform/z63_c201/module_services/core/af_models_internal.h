/* Internal camera.af.models v2 state shared across engine, scanner, and service entry. */
#ifndef FENESTRA_AF_MODELS_INTERNAL_H
#define FENESTRA_AF_MODELS_INTERNAL_H
#include "af_models.h"

enum {
    STAGE_IDLE = 0, STAGE_OPEN, STAGE_READ, STAGE_VERIFY, STAGE_APPLY_LOCK, STAGE_APPLY_READBACK,
    STAGE_RESTORE_LOCK, STAGE_RESTORE_READBACK
};
#define NONE_SLOT 0xffffffffu

typedef struct {
    const FxAfModelsConfig *cfg;
    uint32_t state[AF_MODELS_SLOTS], error[AF_MODELS_SLOTS], deferred[AF_MODELS_SLOTS];
    uint32_t effective_crc[AF_MODELS_SLOTS];
    uint64_t slot_va[AF_MODELS_SLOTS];
    char effective_name[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    char requested_name[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    uint32_t pending_restore, rollback_mask, rollback_error[AF_MODELS_SLOTS], restore_tries[AF_MODELS_SLOTS];
    uint32_t request_seq, applied_seq, last_slot, generation;
    uint32_t lock_tries, lock_wait_ms, lock_hold_max_us, flushes, transitions, busy_count;
    uint64_t flush_bytes;
    /* Dynamic SD-card catalog populated by AF_MODELS_SCAN. */
    uint32_t scan_seq, discovered_count, last_skipped, last_dirs_ok;
    AfModelsDiscovered discovered[AF_MODELS_MAX_DISCOVERED];
    /* Active async request. */
    uint32_t stage, active_slot, rollback, reload_pending, hdr_seen;
    uint32_t active_format, active_hdr_bytes, active_expected_crc;
    char active_name[AF_MODELS_NAME_BYTES];
    void *stage_buf;
    int32_t fd;
    uint32_t file_bytes;
    uint64_t file_off, payload_done, payload_crc, wait_start_ticks, lock_acquired_ticks;
    uint64_t last_sig, op_sig, op_slot_va, readback_off, readback_crc, busy_since_ticks;
    uint32_t waiting_lock, busy_waiting;
} FxAfmState;

extern FxAfmState fx_afm;

void fx_afm_set_state(uint32_t slot, uint32_t st);
uint64_t fx_afm_now_ticks(void);
uint64_t fx_afm_ticks_to_ms(uint64_t d);
uint64_t fx_afm_ticks_to_us(uint64_t d);
void fx_afm_clear_active(void);
void fx_afm_apply_reload(uint64_t sig);
void fx_afm_abort_staging(void);
void fx_afm_step_restore_lock(void);
void fx_afm_step_restore_readback(void);
void fx_afm_copy_name(char dst[AF_MODELS_NAME_BYTES], const char *src);
int fx_afm_name_eq(const char *a, const char *b);
#endif
