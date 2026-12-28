/* camera.af.models v2 (port_af_models.h): camera-agnostic hot-swap engine and card scanner. */
#ifndef FENESTRA_AF_MODELS_H
#define FENESTRA_AF_MODELS_H
#include "fenestra_platform.h"
#include "port_af_models.h"

enum {
    FX_AF_MODELS_DIRS = 2
};

typedef struct {
    uint32_t slot;                  /* IPU slot index 0..4 */
    uint32_t model_id;              /* descriptor entry mid (744 bird, 740 animal, ...) */
    uint64_t rom_va;                /* stock PCNNP image in firmware ROM */
    uint32_t hoff, plen, crc;       /* PCNNP header offset/size and stock payload CRC-32 */
    uint32_t cmd_head[4];           /* first 16 payload bytes as little-endian words */
} FxAfModelsStock;

typedef struct {
    uint32_t is_dir;
    uint64_t bytes;
    char name[AF_MODELS_NAME_BYTES];
} FxAfModelsDirent;

typedef struct {
    uint64_t (*ticks)(void);
    uint64_t (*rate)(void);
    const volatile uint8_t *(*view)(uint64_t at, uint64_t bytes);
    int (*writable)(uint64_t at, uint64_t bytes);
    void (*flush)(uint64_t at, uint64_t bytes);
    void *(*stage_alloc)(uint32_t bytes);
    void (*stage_free)(void *p);
    int32_t (*card_open)(const char *path, uint32_t flags, uint32_t attr);
    uint32_t (*card_read)(int32_t fd, void *dst, uint32_t bytes, uint32_t *done);
    uint32_t (*card_close)(int32_t fd);
    int32_t (*dir_open)(const char *path);             /* returns fd >= 0 or < 0 */
    int (*dir_next)(int32_t fd, FxAfModelsDirent *out);/* 1=got entry, 0=end, -1=err */
    void (*dir_close)(int32_t fd);
    int (*lock_try)(void);                             /* 1: acquired, 0: busy; never sleeps */
    void (*lock_release)(void);
    int (*busy)(void);
    char (*drive)(void);
} FxAfModelsOps;

typedef struct {
    const FxAfModelsOps *ops;
    uint64_t pool_ptr_va, desc_ptr_va, load_cnt_va, mtx_va;
    uint64_t pool_bytes, pool_lo, pool_hi;
    uint32_t min_load, desc_bytes;
    uint32_t desc_ent_tbl, desc_pcnnp_off, desc_ent_cnt, desc_layout_end;
    uint32_t min_entries, max_entries;
    uint32_t entry_bytes, entry_id_off, entry_sub_off, entry_rel_off, entry_span_off;
    uint32_t chunk_bytes, readback_chunk, flush_chunk;
    uint32_t lock_timeout_ms, busy_timeout_ms;
    const FxAfModelsStock *stock;
    uint32_t stock_count;
    const char *const *dirs;
    uint32_t dir_count;
} FxAfModelsConfig;

void fx_af_models_init(const FxAfModelsConfig *cfg);
FxResult fx_af_models_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a);
void fx_af_models_tick(void);
void fx_af_models_stop(void);
#endif
