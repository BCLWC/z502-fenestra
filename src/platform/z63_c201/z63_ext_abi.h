#ifndef FENESTRA_Z63_EXT_ABI_H
#define FENESTRA_Z63_EXT_ABI_H

#include <stddef.h>
#include <stdint.h>
#include "z63_c201_addrs.h"

/* Camera-private copy of the Z6III plugin wire ABI matching main and M6GA-Plugins.
 * Never placed in global include/ (R-ARCH-03 / R-ARCH-10). */

/* --- Feature catalog codes (matching main:core/extension_gate/z63_feature_catalog.h) --- */
#define Z63_FEATURE_CATALOG_COUNT 35u
enum z63_feature_code {
    Z63_FEATURE_BATTERY_GUARD = 1u,
    Z63_FEATURE_CFGMENU = 2u,
    Z63_FEATURE_COMPOSE = 3u,
    Z63_FEATURE_FALSE_COLOR = 4u,
    Z63_FEATURE_GYRO_GCSV = 5u,
    Z63_FEATURE_AI_MODEL_SWITCH = 7u,
    Z63_FEATURE_NRAW_TIER = 8u,
    Z63_FEATURE_PAIRED_HDR = 9u,
    Z63_FEATURE_PHOTO_PRESETS = 10u,
    Z63_FEATURE_R3D_NE = 12u,
    Z63_FEATURE_RAW_QUALITY = 13u,
    Z63_FEATURE_VIDEO_COLOR_LUT = 14u,
    Z63_FEATURE_ZH_FONT = 15u,
    Z63_FEATURE_WAV_SHUTTER = 17u,
    Z63_FEATURE_LOG_TYPE = 19u,
    Z63_FEATURE_VIEW_ASSIST = 20u,
    Z63_FEATURE_PHOTO_TOOLS = 21u,
    Z63_FEATURE_AF_SUBJECT_OVERLAY = 22u,
    Z63_FEATURE_DEBUG_BRIDGE = 24u,
    Z63_FEATURE_PIXEL_SHIFT = 25u,
    Z63_FEATURE_PHOTO_ENHANCE = 26u,
    Z63_FEATURE_3D_LUT = 27u,
    Z63_FEATURE_THERMAL_STOP = 29u,
    Z63_FEATURE_CARD_WRITE = 31u,
    Z63_FEATURE_SAFE_FORMAT = 32u,
    Z63_FEATURE_DEHAZE = 33u,
    Z63_FEATURE_NOISEFLT = 34u,
    Z63_FEATURE_BURST_C40 = 35u
};

/* GATE.CFG record format & volatile Developer Mode mask */
#define Z63_GATE_RECORD_BYTES 24u
#define Z63_GATE_BIT_ZH_FONT (UINT64_C(1) << 14)
#define Z63_GATE_BIT_DEBUG_BRIDGE (UINT64_C(1) << 21)
#define Z63_GATE_BIT_CARD_WRITE (UINT64_C(1) << 30)
#define Z63_GATE_BIT_SAFE_FORMAT (UINT64_C(1) << 31)
#define Z63_GATE_VOLATILE_DEV_MASK (Z63_GATE_BIT_DEBUG_BRIDGE | Z63_GATE_BIT_CARD_WRITE)
#define Z63_GATE_DEFAULT_MASK (Z63_GATE_BIT_ZH_FONT | Z63_GATE_BIT_SAFE_FORMAT)

enum z63_gate_result {
    Z63_GATE_OK = 0,
    Z63_GATE_ERR_INVALID = -1,
    Z63_GATE_ERR_DUPLICATE = -2,
    Z63_GATE_ERR_FULL = -3,
    Z63_GATE_ERR_NOT_FOUND = -4,
    Z63_GATE_ERR_MENU = -5,
    Z63_GATE_ERR_ARM = -6,
    Z63_GATE_ERR_ROLLBACK = -7,
    Z63_GATE_ERR_STORE = -8,
    Z63_GATE_ERR_GATED = -9,
    Z63_GATE_ERR_STATE = -10
};

/* --- z63.gate v1 --- */
#define FX_Z63_GATE_BINDING "z63.gate"
#define FX_Z63_GATE_VERSION 1u
enum {
    FX_Z63_GATE_GET = 0u,
    FX_Z63_GATE_SET = 1u,
    FX_Z63_GATE_PERSIST = 2u,
    FX_Z63_GATE_RESTORE_FACTORY = 3u,
    FX_Z63_GATE_EVENT_POLL = 4u,
    FX_Z63_GATE_LOOKUP = 16u
};
#define FX_Z63_GATE_EVENT_SETTING 1u
typedef struct { uint32_t id_code, value; } FxZ63GateRequest;
typedef struct { uint32_t sequence, kind, key, value; } FxZ63GateEvent;
_Static_assert(sizeof(FxZ63GateRequest) == 8u, "Z63 gate request ABI");
_Static_assert(sizeof(FxZ63GateEvent) == 16u, "Z63 gate event ABI");

#include "module_services/port_abi/port_menu.h"

/* --- camera.assets.font v1 --- */
#define FX_Z63_FONT_BINDING "camera.assets.font"
#define FX_Z63_FONT_VERSION 1u
enum {
    FX_Z63_FONT_STATUS = 0u,
    FX_Z63_FONT_ALLOC = 1u,
    FX_Z63_FONT_WRITE = 2u,
    FX_Z63_FONT_PREPARE = 3u,
    FX_Z63_FONT_CLEAN = 4u,
    FX_Z63_FONT_PUBLISH = 5u,
    FX_Z63_FONT_FREE = 6u,
    FX_Z63_FONT_RESTORE = 7u,
    FX_Z63_FONT_FILE_OPEN = 8u,
    FX_Z63_FONT_FILE_SIZE = 9u,
    FX_Z63_FONT_FILE_READ = 10u,
    FX_Z63_FONT_FILE_CLOSE = 11u
};
typedef struct { uint32_t handle, reserved; } FxZ63FontHandle;
typedef struct { uint32_t bytes, reserved; } FxZ63FontAlloc;
typedef struct { uint32_t handle, offset, size, reserved; } FxZ63FontChunk;
typedef struct { uint32_t handle, hif_size, reserved, reserved2; } FxZ63FontPrepare;
typedef struct { uint32_t file, offset, size, reserved; } FxZ63FontRead;
typedef struct { uint32_t active, cache_count, handle, active_size; } FxZ63FontStatus;
_Static_assert(sizeof(FxZ63FontHandle) == 8u, "Z63 font handle ABI");
_Static_assert(sizeof(FxZ63FontChunk) == 16u, "Z63 font chunk ABI");
_Static_assert(sizeof(FxZ63FontRead) == 16u, "Z63 font read ABI");
_Static_assert(sizeof(FxZ63FontStatus) == 16u, "Z63 font status ABI");

struct z63_font_block_hdr {
    uint64_t ram_ptrs[Z63_FONT_TABLE_ENTRIES];
    uint32_t ram_sizes[Z63_FONT_TABLE_ENTRIES];
    uint32_t magic;
    uint32_t hif_size;
    uint64_t stock_ptrs_va;
    uint64_t stock_sizes_va;
    void *raw_alloc;
};
_Static_assert(sizeof(struct z63_font_block_hdr) == 0x140u, "block header must be 320 B");

struct z63_font_cache_entry {
    uint64_t handle;
    uint32_t fid;
    uint32_t _pad0;
    uint64_t font_ptr;
    uint32_t font_size;
    uint32_t _pad1[3];
};
_Static_assert(sizeof(struct z63_font_cache_entry) == 0x28u, "font cache entry 40 B");

/* --- camera.plugin.callback v1 --- */
#define FX_Z63_CALLBACK_BINDING "camera.plugin.callback"
#define FX_Z63_CALLBACK_VERSION 1u
enum { FX_Z63_CB_ZH_FONT = 1u, FX_Z63_CB_AI_MODEL = 2u, FX_Z63_CB_FN3 = 3u };
enum { FX_Z63_CB_ATTACH = 0u, FX_Z63_CB_POLL = 1u, FX_Z63_CB_ACK = 2u, FX_Z63_CB_DETACH = 3u };
typedef struct { uint32_t feature, reserved; } FxZ63CallbackFeature;
typedef struct { uint32_t feature, sequence, result, reserved; } FxZ63CallbackAck;
_Static_assert(sizeof(FxZ63CallbackFeature) == 8u, "Z63 callback feature ABI");
_Static_assert(sizeof(FxZ63CallbackAck) == 16u, "Z63 callback ack ABI");

/* --- camera.card.config v1 --- */
#define FX_Z63_CARD_CONFIG_BINDING "camera.card.config"
#define FX_Z63_CARD_CONFIG_VERSION 1u
#define FX_Z63_CARD_CONFIG_RECORD_BYTES 248u
#define FX_Z63_CARD_CONFIG_PATH_LUT_CFG 1u
#define FX_Z63_CARD_CONFIG_PATH_PLUGIN 2u
enum { FX_Z63_CARD_CONFIG_READ = 0u, FX_Z63_CARD_CONFIG_WRITE = 1u };
typedef struct {
    uint32_t path, bytes, step, rc;
    uint8_t record[FX_Z63_CARD_CONFIG_RECORD_BYTES];
} FxZ63CardConfigRecord;
_Static_assert(sizeof(FxZ63CardConfigRecord) == 264u, "Z63 card config ABI");

/* --- z63.file v1 --- */
#define FX_Z63_FILE_BINDING "z63.file"
#define FX_Z63_FILE_VERSION 1u

#endif
