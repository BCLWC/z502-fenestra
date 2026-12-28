/* Helpers shared by camera.af.models v2: CRC-32, Z8M1/PCNNP parsing, basename validation, IPU lookup. */
#ifndef FENESTRA_AF_MODELS_VERIFY_H
#define FENESTRA_AF_MODELS_VERIFY_H
#include "af_models.h"

#define FX_AFM_Z8M1_HEADER 0x40u
#define FX_AFM_Z8M1_MAGIC 0x314d385au /* "Z8M1" little endian */
#define FX_AFM_Z8M1_VERSION 1u
#define FX_AFM_PCNNP_PROBE_MAX 0x100u
#define FX_AFM_CMD_BYTES 16u
#define FX_AFM_IPU_SLOTS 5u

typedef struct {
    uint32_t format;                /* AF_MODELS_FMT_Z8M1 or AF_MODELS_FMT_PCNNP */
    uint32_t hdr_bytes;             /* 0x40 for Z8M1, hoff for raw PCNNP */
    uint32_t hoff, plen;
    uint32_t payload_crc;           /* Z8M1 expected payload CRC, or 0 for raw PCNNP */
    uint32_t model_version;         /* Z8M1 model_version, or 0 for raw PCNNP */
    uint32_t file_bytes;            /* expected total file size */
} FxAfmHeader;

typedef struct {
    uint32_t reason;                /* AF_MODELS_ERR_* */
    uint32_t load_cnt;
    uint32_t ent_cnt, pcnnp_off, layout_end;
    uint32_t slot_span;
    uint64_t pool, desc, ent_tbl, slot_va, sig;
} FxAfmIpu;

uint32_t fx_afm_crc32_init(void);
uint32_t fx_afm_crc32_update(uint32_t crc, const void *data, uint32_t bytes);
uint32_t fx_afm_crc32_final(uint32_t crc);
uint32_t fx_afm_le32(const uint8_t *p);
int fx_afm_valid_basename(const char *name);
int fx_afm_parse_header(const uint8_t *buf, uint32_t bytes, FxAfmHeader *out);
const FxAfModelsStock *fx_afm_stock(const FxAfModelsConfig *cfg, uint32_t slot);
const FxAfModelsStock *fx_afm_classify_slot(const FxAfModelsConfig *cfg, uint32_t hoff, uint32_t plen);
int fx_afm_ipu_resolve(const FxAfModelsConfig *cfg, uint32_t slot, FxAfmIpu *out);
int fx_afm_path(char *out, uint32_t cap, char drive, const char *dir, const char *name);
int fx_afm_dir_path(char *out, uint32_t cap, char drive, const char *dir);
#endif
