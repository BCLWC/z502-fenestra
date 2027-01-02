#ifndef FENESTRA_Z63_FEATURES_H
#define FENESTRA_Z63_FEATURES_H

#include "../common/port_state.h"
#include "z63_ext_abi.h"
#ifdef FX_Z502_ENGLISH_FALLBACK
#include "z502_fdbg.h"
#include "z502_hot_reload.h"
#endif

/* Page IDs in the free [0x7010..0x7016] gap inside [FX_NATIVE_FENESTRA_PAGE .. FX_NATIVE_MANAGER_PAGE_BASE). */
#define Z63_PAGE_CAT_PHOTO  0x7010u
#define Z63_PAGE_CAT_VIDEO  0x7011u
#define Z63_PAGE_CAT_FOCUS  0x7012u
#define Z63_PAGE_CAT_SYSTEM 0x7013u
#define Z63_PAGE_OWN        0x7014u
#define Z63_PAGE_LIST       0x7015u
#define Z63_PAGE_ABOUT      0x7016u
#define Z63_PAGE_CAT_ASSIST 0x7017u
#define Z63_PAGE_CAT_DEBUG  0x7018u
#define Z63_PAGE_LIST_ALT   0x7019u   /* list_menus[1]; Z63_PAGE_LIST is list_menus[0] */
#define Z63_PAGE_CATALOG    0x701au   /* static BOOTPKG plugin switches */

/* Row IDs for Z6III main menu and About page. */
#define Z63_ROW_MASTER      0x7e01u
#define Z63_ROW_STATUS      0x7e02u
#define Z63_ROW_CAT_PHOTO   0x7e03u
#define Z63_ROW_CAT_VIDEO   0x7e04u
#define Z63_ROW_CAT_FOCUS   0x7e05u
#define Z63_ROW_CAT_SYSTEM  0x7e06u
#define Z63_ROW_DEV_MODE    0x7e07u
#define Z63_ROW_RESTORE     0x7e08u
#define Z63_ROW_ABOUT       0x7e09u
#define Z63_ROW_CAT_ASSIST  0x7e0au
#define Z63_ROW_CAT_DEBUG   0x7e0bu
#define Z63_ROW_HOT_RELOAD  0x7e0cu
#define Z63_ROW_CATALOG_ENTRY 0x7e0du
#define Z63_ROW_LUT_PAIR    0x7e0eu
#define Z63_ROW_LUT_POWER   0x7e0fu
#define Z63_ROW_ABOUT_BASE  0x7e10u
#define Z63_ABOUT_ROWS      6u
#define Z63_ROW_M2_BASE     0x7e40u
#define Z63_ROW_LIST_BASE   0x7e80u
#define Z63_ROW_LIST_PREV   0x7ef0u
#define Z63_ROW_LIST_NEXT   0x7ef1u
#define Z63_ROW_LIST_BACK   0x7ef2u
#define Z63_ROW_EMPTY       0x7ef3u
#define Z63_ROW_SUB_AUTOSTART 0x7ef4u
#define Z63_ROW_SUB_UNLOAD  0x7ef5u
#define Z63_ROW_CATALOG_BASE 0x7f00u
#define Z63_LIST_PAGE_ITEMS 10u

/* Feature text ID allocation inside [FX_PORT_TEXT_BASE + 26u .. + 26u + 544u). */
#define Z63_FEATURE_TEXT_SLOTS 544u
#define Z63_TEXT_BASE (FX_PORT_TEXT_BASE + 26u)
#define Z63_TEXT_MASTER       (Z63_TEXT_BASE + 0u)
#define Z63_TEXT_STATUS       (Z63_TEXT_BASE + 1u)
#define Z63_TEXT_CAT_PHOTO    (Z63_TEXT_BASE + 2u)
#define Z63_TEXT_CAT_VIDEO    (Z63_TEXT_BASE + 3u)
#define Z63_TEXT_CAT_FOCUS    (Z63_TEXT_BASE + 4u)
#define Z63_TEXT_CAT_SYSTEM   (Z63_TEXT_BASE + 5u)
#define Z63_TEXT_CAT_PHOTO_T  (Z63_TEXT_BASE + 6u)
#define Z63_TEXT_CAT_VIDEO_T  (Z63_TEXT_BASE + 7u)
#define Z63_TEXT_CAT_FOCUS_T  (Z63_TEXT_BASE + 8u)
#define Z63_TEXT_CAT_SYSTEM_T (Z63_TEXT_BASE + 9u)
#define Z63_TEXT_DEV_MODE     (Z63_TEXT_BASE + 10u)
#define Z63_TEXT_RESTORE      (Z63_TEXT_BASE + 11u)
#define Z63_TEXT_ABOUT_ENTRY  (Z63_TEXT_BASE + 12u)
#define Z63_TEXT_ABOUT_HELP   (Z63_TEXT_BASE + 13u)
#define Z63_TEXT_ABOUT_ROWS   (Z63_TEXT_BASE + 14u) /* 6 * 2 = 12 IDs: 14..25 */
#define Z63_TEXT_EMPTY        (Z63_TEXT_BASE + 26u)
#define Z63_TEXT_LIST_PREV    (Z63_TEXT_BASE + 27u)
#define Z63_TEXT_LIST_NEXT    (Z63_TEXT_BASE + 28u)
#define Z63_TEXT_CAT_ASSIST   (Z63_TEXT_BASE + 29u)
#define Z63_TEXT_CAT_DEBUG    (Z63_TEXT_BASE + 30u)
#define Z63_TEXT_IMENU_ROW    (Z63_TEXT_BASE + 31u) /* title of camera.imenu.row */
#define Z63_TEXT_HELP_BASE    (Z63_TEXT_BASE + 32u) /* 10 main help strings: 32..41 */
#define Z63_TEXT_HOT_RELOAD   (Z63_TEXT_BASE + 42u)
#define Z63_TEXT_CATALOG_ENTRY (Z63_TEXT_BASE + 43u)
#define Z63_TEXT_LUT_PAIR     (Z63_TEXT_BASE + 44u)
#define Z63_TEXT_LUT_POWER    (Z63_TEXT_BASE + 45u)
#define Z63_TEXT_SUB_AUTOSTART (Z63_TEXT_BASE + 46u)
#define Z63_TEXT_SUB_UNLOAD   (Z63_TEXT_BASE + 47u)
#define Z63_TEXT_SUB_TITLE    (Z63_TEXT_BASE + 48u)
#define Z63_TEXT_M2_BASE      (Z63_TEXT_BASE + 64u) /* 64 * 6 = 384 IDs inside 64..447 */
#define Z63_TEXT_M2_STRIDE    6u
#define Z63_TEXT_LIST_BASE    (Z63_TEXT_BASE + 448u) /* 65 item labels: 448..512 */

#define Z63_MENU2_SLOTS 64u
_Static_assert(Z63_MENU2_SLOTS * Z63_TEXT_M2_STRIDE <= 384u, "menu2 text IDs fit before Z63_TEXT_LIST_BASE");
_Static_assert(Z63_ROW_M2_BASE + Z63_MENU2_SLOTS <= Z63_ROW_LIST_BASE, "menu2 row IDs fit before Z63_ROW_LIST_BASE");
_Static_assert(Z63_MENU2_SLOTS <= 64u, "menu2 slots fit gate_used bitmask");

enum {
    Z63_CAT_OFF = 0u,
    Z63_CAT_LOADING = 1u,
    Z63_CAT_RUNNING = 2u,
    Z63_CAT_STOPPING = 3u,
    Z63_CAT_FAILED = 4u
};
#define Z63_MENU2_BUSY UINT32_MAX /* place_slots/own_slots: menu2.lock not taken in time, rows unknown */
#define Z63_MENU2_EVENTS 8u
#define Z63_MENU2_GATE_BASE (Z63_FEATURE_CATALOG_COUNT + 1u)
#define Z63_FONT_BLOCKS 2u
#define Z63_CALLBACK_SLOTS 8u
#define Z63_FILE_SLOTS 4u
#define Z63_GATE_EVENT_SLOTS 8u
#define Z63_MAX_MERGED_BINDINGS 160u

typedef struct {
    uint32_t in_use, gate_code, owner, generation;
    uint64_t token;
    uint32_t place, control, order, option_count, value, visible, enabled;
    uint32_t event_head, event_count;
    char id[FX_Z63_MENU2_ID_BYTES];
    uint16_t title[2][FX_Z63_MENU2_TEXT_UTF16];
    uint16_t help[2][FX_Z63_MENU2_HELP_UTF16];
    uint16_t options[FX_Z63_MENU2_OPTIONS][FX_Z63_MENU2_OPTION_UTF16];
    struct { uint32_t event, value; } events[Z63_MENU2_EVENTS];
    uint32_t list_total, list_selected;
    /* Tail fields preserved across reset_slot() for lock-free GUI reads. */
    uint16_t text_buf[64];
    uint16_t (*list_labels)[FX_Z63_MENU2_LIST_LABEL_UTF16];
} FxZ63Menu2Slot;

typedef struct {
    uint32_t used, file_size, cap;
    void *raw;
    struct z63_font_block_hdr *blk;
    uint8_t *hif;
} FxZ63FontBlock;

typedef struct {
    _Atomic uint32_t attached;
    _Atomic uint32_t owner;
    _Atomic uint32_t generation;
    _Atomic uint32_t req_seq, req_kind, req_arg0, req_arg1;
    _Atomic uint32_t claimed_seq, ack_seq;
    _Atomic int32_t ack_result;
} FxZ63CallbackSlot;

typedef struct {
    int32_t fd;
    uint64_t owner_token;
    _Atomic uint32_t used; /* 0 free, 1 open, 2 reserved while the card opens the file */
    uint8_t *raw;          /* room for two blocks, from the first read until the file is closed */
    uint32_t have, at, ended;
    uint64_t next;         /* where the block after this one starts */
    char name[24];         /* the end of its name, for the news below */
} FxZ63FileSlot;

/* What z63.file has met since the camera was switched on. Every block is read twice and compared. */
typedef struct {
    uint32_t files, blocks, again, lost; /* again: read once more, lost: never twice the same */
    uint32_t block_bytes, from, bytes;           /* the last difference: size of the block, first byte in it, how many */
    uint64_t block_at;
    char name[24];
} FxZ63FileNews;

typedef struct {
    _Atomic uint32_t lock;
    uint32_t head, tail, count, sequence;
    uint32_t kind[Z63_GATE_EVENT_SLOTS];
    uint32_t key[Z63_GATE_EVENT_SLOTS];
    uint32_t value[Z63_GATE_EVENT_SLOTS];
} FxZ63GateEventRing;

typedef struct {
    _Atomic uint32_t master_on, dev_mode, booted, dirty, save_error, last_save_rc;
    _Atomic uint64_t enabled_mask;
    uint64_t armed_mask, failed_rollback_mask;
    uint8_t on_card[Z63_GATE_RECORD_BYTES];
    uint32_t on_card_valid;
    uint32_t save_wait; /* loader passes left before a failed save is tried again */
    int32_t last_result;
    FxZ63GateEventRing events;
} FxZ63GateState;

typedef struct {
    FxZ63FontBlock blocks[Z63_FONT_BLOCKS];
    int32_t file_fd;
    uint32_t file_size;
    _Atomic uint32_t font_active;
    uint8_t stock_font_default;
    uint8_t autoload_done;
    uint8_t pad[2];
} FxZ63FontState;

typedef struct {
    _Atomic uint32_t lock;
    FxZ63Menu2Slot slots[Z63_MENU2_SLOTS];
    uint64_t gate_used;
    uint32_t own_page_owner, list_slot_idx, list_page, list_parent;
    uint32_t own_title, own_parent; /* text of the SUBPAGE row that opened the own page, and the page it is on */
    uint32_t sub_cat_idx; /* catalog index of active LIST/OWN subpage, or Z63_MENU2_SLOTS */
    uint64_t sub_stay;
    _Atomic uint32_t dirty;
    /* A module changed something that may be on the screen. Only the menu task draws, see fx_z63_menu_repaint(). */
    _Atomic uint32_t redraw;
    _Atomic uintptr_t menu_task;
    _Atomic uint32_t catalog_count;
    uint8_t boot_bits[Z63_MENU2_SLOTS];
    uint8_t slot_cat[Z63_MENU2_SLOTS];
    uint8_t slot_primary[Z63_MENU2_SLOTS];
    _Atomic uint8_t cat_state[Z63_MENU2_SLOTS];
} FxZ63Menu2State;

typedef struct FxZ63FeatureState {
    FxPlatform platform;
    FxNamedBinding bindings[Z63_MAX_MERGED_BINDINGS];
    FxZ63GateState gate;
    FxZ63FontState font;
    FxZ63Menu2State menu2;
    FxZ63CallbackSlot callbacks[Z63_CALLBACK_SLOTS];
    FxZ63FileSlot files[Z63_FILE_SLOTS];
    FxZ63FileNews file_news;
    FxNativeMenu cat_menus[6];
    FxNativeMenu own_menu;
    FxNativeMenu list_menus[2];
    FxNativeMenu about_menu;
    FxNativeMenu *catalog_menu;
    uint8_t cat_built[6];
    uint8_t own_built, about_built, catalog_built;
    /* Bit c of cat_stale / own_stale: the page was published once and its
     * menu2 rows changed since; refresh it in place (never memset) on lookup. */
    _Atomic uint8_t cat_stale, own_stale, catalog_stale;
    uint32_t own_last_owner;
    _Atomic uint8_t list_built, list_active;
    uint8_t plugins_dir_checked, plugins_dir_exists, first_boot_synced;
    FxNativeRow donor_row;
    uint16_t status_buf[64];
    uint16_t about_port_buf[64];
    uint16_t about_loader_buf[64];
    uint16_t hot_status_buf[64];
    FxStartupIO startup_io_orig;
    uint8_t ram_boot_flag[FX_STARTUP_RECORD];
    uint8_t ram_boot_flag_present;
#ifdef FX_Z502_ENGLISH_FALLBACK
    Z502FdbgState fdbg;
    Z502HotReloadState hot;
#endif
} FxZ63FeatureState;

/* Accessor helper */
static inline FxZ63FeatureState *fx_z63_fs(FxPortState *s) {
    return s ? (FxZ63FeatureState *)s->feature_state : 0;
}

/* --- z63_ext_gate.c --- */
void fx_z63_gate_init(FxZ63FeatureState *fs);
int fx_z63_gate_record_encode(int master_on, uint64_t enabled_mask,
                              uint8_t out[Z63_GATE_RECORD_BYTES]);
int fx_z63_gate_record_decode(const uint8_t *raw, uint32_t bytes,
                              int *out_master_on, uint64_t *out_enabled_mask);
uint32_t fx_z63_gate_lookup_code(FxZ63FeatureState *fs, const char *id);
int fx_z63_gate_code_bit(uint32_t id_code, uint32_t *out_bit);
void fx_z63_gate_boot_from_card(FxPortState *s);
int fx_z63_gate_save_to_card(FxPortState *s);
int fx_z63_gate_set_master(FxPortState *s, int on);
int fx_z63_gate_set_dev_mode(FxPortState *s, int on);
int fx_z63_gate_set_feature(FxPortState *s, uint32_t id_code, int on);
int fx_z63_gate_get_feature(FxZ63FeatureState *fs, uint32_t id_code);
int fx_z63_gate_restore_factory(FxPortState *s);
void fx_z63_gate_publish_setting(FxZ63FeatureState *fs, uint32_t key, uint32_t value);
FxResult fx_z63_gate_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                              FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                              const FxServiceRequest *q, FxServiceReply *a);

/* --- z63_font_runtime.c --- */
void fx_z63_font_init(FxZ63FeatureState *fs);
void fx_z63_font_autoload(FxPortState *s);
void fx_z63_font_detach(FxPortState *s);
FxResult fx_z63_font_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                              FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                              const FxServiceRequest *q, FxServiceReply *a);

/* --- z63_menu_svc.c --- */
void fx_z63_menu_svc_init(FxZ63FeatureState *fs);
void fx_z63_menu_svc_free(FxZ63FeatureState *fs);
void fx_z63_menu2_push_event(FxZ63Menu2Slot *slot, uint32_t event, uint32_t value);
uint32_t fx_z63_menu2_place_slots(FxZ63FeatureState *fs, uint32_t place,
                                  FxZ63Menu2Slot **out, uint32_t cap);
uint32_t fx_z63_menu2_own_slots(FxZ63FeatureState *fs, uint32_t owner,
                                FxZ63Menu2Slot **out, uint32_t cap);
FxZ63Menu2Slot *fx_z63_menu2_find_by_id(FxZ63FeatureState *fs, const char *id);
uint32_t fx_z63_menu2_find_by_gate(FxZ63FeatureState *fs, uint32_t gate_code);
FxResult fx_z63_menu_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                              FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                              const FxServiceRequest *q, FxServiceReply *a);
int fx_z63_menu2_lock(FxZ63Menu2State *m, uint32_t spins);
void fx_z63_menu2_unlock(FxZ63Menu2State *m);

/* --- z63_plugin_catalog.c --- */
FxResult fx_z63_install_switches(FxPortState *s, const uint8_t *rows, uint32_t count,
                                 uint64_t *launch);
void fx_z63_catalog_toggle(FxPortState *s, uint32_t idx, int allow_unload);
void fx_z63_catalog_toggle_autostart(FxPortState *s, uint32_t idx);
void fx_z63_catalog_unload_now(FxPortState *s, uint32_t idx, int clear_autostart);
uint32_t fx_z63_sub_autostart_action(void *p);
uint32_t fx_z63_sub_unload_action(void *p);
int fx_z63_append_sub_controls(FxPortState *s, FxZ63FeatureState *fs, uint32_t owner,
                               uint64_t stay, uint64_t back, FxNativeEntry *entries, uint32_t *n);
void fx_z63_catalog_tick(FxPortState *s);
FxResult fx_z63_menu_refresh(FxNativeMenu *out, const FxNativeMenuProfile *p,
                             uint32_t page, uint32_t title,
                             const FxNativeEntry *entries, uint32_t count,
                             int reset_focus);
FxNativePage *fx_z63_catalog_page(FxPortState *s, FxZ63FeatureState *fs,
                                  const FxNativeMenuProfile *profile,
                                  const uintptr_t cb[5]);
void fx_z63_catalog_sync_page(FxPortState *s, FxZ63FeatureState *fs, FxNativePage *cur, uint64_t stay);

static inline uint32_t fx_z63_catalog_live_slot(const FxZ63FeatureState *fs, uint32_t cat_idx) {
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    uint32_t best = Z63_MENU2_SLOTS;
    for (uint32_t i = cat_n; i < Z63_MENU2_SLOTS; ++i) {
        const FxZ63Menu2Slot *sl = &fs->menu2.slots[i];
        if (!sl->in_use || !sl->visible || sl->owner != cat_idx + 1u ||
            sl->place == FX_Z63_MENU_PLACE_OWN_PAGE)
            continue;
        if (best == Z63_MENU2_SLOTS || sl->order < fs->menu2.slots[best].order) best = i;
    }
    return best;
}

static inline int fx_z63_catalog_autostart_on(const FxZ63FeatureState *fs, uint32_t cat_idx) {
    if (!fs) return 0;
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (cat_idx >= cat_n) return 0;
    uint64_t mask = atomic_load_explicit(&fs->gate.enabled_mask, memory_order_acquire);
    return ((mask >> fs->menu2.boot_bits[cat_idx]) & 1u) != 0u;
}

static inline uint32_t fx_z63_menu2_resolve_idx(const FxZ63FeatureState *fs, uint32_t idx) {
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (idx < Z63_MENU2_SLOTS && idx >= cat_n && !fs->menu2.slots[idx].in_use &&
        fs->menu2.slot_primary[idx] && fs->menu2.slot_cat[idx] >= 1u &&
        fs->menu2.slot_cat[idx] <= cat_n)
        return fs->menu2.slot_cat[idx] - 1u;
    return idx;
}

/* --- z63_core_svcs.c --- */
void fx_z63_core_svcs_init(FxZ63FeatureState *fs);
int fx_z63_file_rel_allowed(const char *name, uint32_t name_bytes);
FxResult fx_z63_callback_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                                  FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                  const FxServiceRequest *q, FxServiceReply *a);
FxResult fx_z63_card_config_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                                     FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                     const FxServiceRequest *q, FxServiceReply *a);
FxResult fx_z63_file_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                              FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                              const FxServiceRequest *q, FxServiceReply *a);

/* --- z63_menu_ui.c --- */
int fx_z63_override_core_menu(FxPortState *s, const FxNativeMenuProfile *profile,
                              const uintptr_t callbacks[5], FxNativeEntry *out,
                              uint32_t capacity, uint32_t *count_out);
FxNativePage *fx_z63_lookup_page(FxPortState *s, uint32_t group, uint32_t id, int *handled);
uint32_t fx_z63_row_value(FxPortState *s, const FxNativePage *page, uint32_t row_id,
                          int *enabled, int *handled);

/* --- z63_menu_text.c --- */
int fx_z63_lookup_text_lang(FxPortState *s, int32_t language, int32_t id,
                            const uint16_t **text, uint32_t *bytes);

/* --- module_services/services.c (PIE Port link only; stubbed in Core intermediate link) --- */
enum {
    FX_Z63_MS_LANGUAGE = 1u,
    FX_Z63_MS_GRID,
    FX_Z63_MS_SHUTTER_SOUND,
    FX_Z63_MS_ORIENTATION,
    FX_Z63_MS_POWER_STATUS,
    FX_Z63_MS_HIGHLIGHT,
    FX_Z63_MS_AF_SUBJECTS,
    FX_Z63_MS_AF_PREFER,
    FX_Z63_MS_UI_THEME,
    FX_Z63_MS_RECORD_SOUND,
    FX_Z63_MS_PHOTO_FINISH,
    FX_Z63_MS_PHOTO_LOG,
    FX_Z63_MS_STABILIZER,
    FX_Z63_MS_H265_RATE,
    FX_Z63_MS_PRORES_GRADE,
    FX_Z63_MS_MODULE_MEMORY,
    FX_Z63_MS_DISPLAY_SCENE,
    FX_Z502_MS_REC_BEEP = 21u,
    FX_Z502_MS_IMENU_ROW = 22u,
    FX_Z502_MS_GYRO = 23u,
    FX_Z502_MS_SHUTTER_COUNT = 24u,
    FX_Z502_MS_ISO_DOUBLE = 25u,
    FX_Z502_MS_FACE_DPAD = 26u,
    FX_Z502_MS_SPAF = 27u,
    FX_Z502_MS_LENS_INFO = 28u
};
#define FX_Z502_MS_RAW_PRECAPTURE 18u
#define FX_Z502_MS_AF_MODELS 19u
int fx_z63_port_master_on(void);
extern FxResult fx_z63_module_service_resource(void *ctx, uint32_t op, const FxNamedBinding *b,
                                               FxPlatformOwner *owner, uint64_t token, uint64_t *cookie,
                                               const FxServiceRequest *q, FxServiceReply *a);
extern void fx_z63_module_services_stop_all(void);
extern void fx_z63_module_services_tick(void);

#ifdef FX_Z502_ENGLISH_FALLBACK
void fx_z502_fdbg_maybe_attach_buffers(FxPortState *s);
uint32_t fx_z502_fdbg_ptp_backend(FxPortState *s, uint16_t op, const uint8_t *in,
                                  uint32_t bytes, uint8_t *out, uint32_t *count, int *handled);
void fx_z502_fdbg_on_tick(FxPortState *s, uint64_t session, uint32_t generation, int enabled);
void fx_z502_fdbg_on_revoke(FxPortState *s);
int fx_z502_fdbg_quiesced(FxPortState *s);
void fx_z502_lut_pair_next(void);               /* z50ii_lut_pair.h, z50ii_power_log.h */
void fx_z502_lut_pair_off(void);
void fx_z502_lut_pair_flush(void);
void fx_z502_lut_pair_save(char *path);
const uint16_t *fx_z502_lut_pair_label(void);
const uint16_t *fx_z502_power_label(void);
void fx_z502_hot_init(FxPortState *s);
void fx_z502_hot_abort(FxPortState *s);
int fx_z502_hot_quiesced(FxPortState *s);
FxResult fx_z502_hot_request(FxPortState *s, uint32_t mode, const char *target_name);
void fx_z502_hot_tick(FxPortState *s);
void fx_z502_hot_status(FxPortState *s, uint32_t *state, uint32_t *result,
                        uint32_t *updated, uint32_t *failed, uint32_t *skipped);
uint32_t fx_z502_hot_list(FxPortState *s, uint32_t offset, uint8_t *out, uint32_t out_cap,
                          uint32_t *out_count, uint32_t *has_more);
#endif

#endif
