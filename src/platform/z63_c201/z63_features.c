/* Z6III C2.01 FxPortFeatureHooks glue: merged platform bindings, deferred
 * gate/font/first-boot ticks, PLUGINS subdir probing, and safe shutdown.
 * Zero .data/.bss: all mutable state lives in FxZ63FeatureState. */
#include "z63_features.h"
#include "../common/port_card_dma.h"
#include "fenestra_memory.h"

#ifdef FX_CARD_PORT_INPUTS
extern int fx_card_port_card_mounted(void);
static int z63_card_mounted(void) { return fx_card_port_card_mounted(); }
#else
static int z63_card_mounted(void) { return 1; }
#endif

static int binding_name_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0u; i < 64u; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
/* Nikon PrFILE2 on exFAT rejects 0x200 truncate-open (0x301) with 0x80005000
 * after leaving a 0-byte entry; unlink + 0x101 works on both FAT32 and exFAT. */
static int32_t z63_card_open_exfat_safe(const char *path, uint32_t flags, uint32_t attr) {
    if (flags == 0x301u && path) {
        (void)fx_port_card_unlink(path);
        flags = 0x101u;
    }
    return fx_port_card_open(path, flags, attr);
}

static uint32_t z63_card_read_bounced(int32_t fd, void *dst, uint32_t bytes, uint32_t *done) {
    return fx_port_card_read_bounced(FX_PORT_FN(FX_PORT_CARD_READ, FxPortRawCardReadFn),
                                     fd, dst, bytes, done);
}

static uint32_t z63_card_write_bounced(int32_t fd, const void *src, uint32_t bytes,
                                       uint32_t *done, void *reserved) {
    return fx_port_card_write_bounced(FX_PORT_FN(FX_PORT_CARD_WRITE, FxPortRawCardWriteFn),
                                      fd, src, bytes, done, reserved);
}

static void z63_wrap_card_bindings(FxNamedBinding *bindings, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) {
        if (binding_name_eq(bindings[i].name, "camera.card.open"))
            bindings[i].address = (uintptr_t)z63_card_open_exfat_safe;
        else if (binding_name_eq(bindings[i].name, "camera.card.read"))
            bindings[i].address = (uintptr_t)z63_card_read_bounced;
        else if (binding_name_eq(bindings[i].name, "camera.card.write"))
            bindings[i].address = (uintptr_t)z63_card_write_bounced;
    }
}
#endif

static void merge_binding(FxNamedBinding *dst, uint32_t *count, const FxNamedBinding *entry) {
    for (uint32_t i = 0u; i < *count; ++i) {
        if (binding_name_eq(dst[i].name, entry->name)) {
            dst[i] = *entry;
            return;
        }
    }
    if (*count < Z63_MAX_MERGED_BINDINGS)
        dst[(*count)++] = *entry;
}

static void z63_register_ms_bindings(FxZ63FeatureState *fs, uint32_t *n) {
    static const struct { const char *name; uint32_t ver, id; } k_ms[] = {
        {"camera.system.language", 1u, FX_Z63_MS_LANGUAGE},
        {"camera.display.grid", 1u, FX_Z63_MS_GRID},
        {"camera.photo.wav_shutter", 2u, FX_Z63_MS_SHUTTER_SOUND},
        {"camera.video.orientation", 1u, FX_Z63_MS_ORIENTATION},
        {"camera.power.status", 1u, FX_Z63_MS_POWER_STATUS},
        {"camera.exposure.highlight", 1u, FX_Z63_MS_HIGHLIGHT},
        {"camera.af.subjects", 1u, FX_Z63_MS_AF_SUBJECTS},
        {"camera.af.prefer", 1u, FX_Z63_MS_AF_PREFER},
        {"camera.ui.theme", 1u, FX_Z63_MS_UI_THEME},
        {"camera.audio.record", 1u, FX_Z63_MS_RECORD_SOUND},
        {"camera.photo.finish", 1u, FX_Z63_MS_PHOTO_FINISH},
        {"camera.photo.log", 1u, FX_Z63_MS_PHOTO_LOG},
        {"camera.stabilizer.guide", 1u, FX_Z63_MS_STABILIZER},
#ifdef FX_Z502_ENGLISH_FALLBACK
        {"camera.video.quality", 2u, FX_Z63_MS_H265_RATE},
        {"camera.video.rec_beep", 2u, FX_Z502_MS_REC_BEEP},
        {"camera.imenu.row", 1u, FX_Z502_MS_IMENU_ROW},
        {"camera.motion.gyro", 1u, FX_Z502_MS_GYRO},
        {"camera.system.shutter_count", 1u, FX_Z502_MS_SHUTTER_COUNT},
        {"camera.exposure.iso_double", 1u, FX_Z502_MS_ISO_DOUBLE},
        {"camera.af.face_dpad", 1u, FX_Z502_MS_FACE_DPAD},
        {"camera.af.spaf", 1u, FX_Z502_MS_SPAF},
        {"camera.lens.info", 1u, FX_Z502_MS_LENS_INFO},
#else
        {"camera.video.quality", 1u, FX_Z63_MS_H265_RATE},
#endif
        {"camera.video.prores", 1u, FX_Z63_MS_PRORES_GRADE},
        {"module.memory", 1u, FX_Z63_MS_MODULE_MEMORY},
        {"camera.display.scene", 1u, FX_Z63_MS_DISPLAY_SCENE},
#ifdef FX_Z502_RAW_PRECAPTURE
        {"camera.photo.raw_precapture", 1u, FX_Z502_MS_RAW_PRECAPTURE},
#endif
#ifdef FX_Z502_AF_MODELS
        {"camera.af.models", 2u, FX_Z502_MS_AF_MODELS},
#endif
#ifdef FX_Z502_MS_COLOR_LUT
        {"camera.color.lut", 1u, FX_Z502_MS_COLOR_LUT},
#endif
    };
    for (uint32_t i = 0u; i < sizeof(k_ms) / sizeof(k_ms[0]); ++i) {
        FxNamedBinding entry = {
            .name = k_ms[i].name, .kind = FX_BIND_DEVICE, .abi = FX_CALL_DEVICE,
            .version = k_ms[i].ver, .flags = FX_BIND_PROVIDER,
            .capabilities = (k_ms[i].id == FX_Z63_MS_DISPLAY_SCENE)
                ? (FX_SDK_BINDING | FX_SDK_MENU) : FX_SDK_BINDING,
            .bytes = k_ms[i].id,
            .address = (uintptr_t)fx_z63_module_service_resource,
        };
        merge_binding(fs->bindings, n, &entry);
    }
}

/* Removable-media recovery (matching M6GA-Fenestra a83d688 / skip_boot_flag)
 * without changing the frozen Core ABI: keep FX_STARTUP_FLAG (B_<TAG6>.FLG)
 * purely in RAM so fast shutdown, battery pull, or card swaps to copy LUT/WAV
 * files never leave a stale crash marker on the card that locks out plugins.
 * Dual-slot settings (S_<TAG6>.0 / .1) still persist on the card normally. */
static FxResult z63_startup_io_read(void *context, uint32_t id, uint8_t *data,
                                    uint32_t capacity, uint32_t *bytes) {
    FxZ63FeatureState *fs = fx_z63_fs(fx_port_state());
    if (!fs) return FX_STATE;
    if (id == FX_STARTUP_FLAG) {
        if (!bytes) return FX_ARGUMENT;
        *bytes = 0u;
        if (!data || capacity < FX_STARTUP_RECORD) return FX_ARGUMENT;
        if (!fs->ram_boot_flag_present) return FX_EMPTY;
        memcpy(data, fs->ram_boot_flag, FX_STARTUP_RECORD);
        *bytes = FX_STARTUP_RECORD;
        return FX_OK;
    }
    return fs->startup_io_orig.read
        ? fs->startup_io_orig.read(context, id, data, capacity, bytes) : FX_STATE;
}

static FxResult z63_startup_io_create(void *context, uint32_t id,
                                      const uint8_t *data, uint32_t bytes) {
    FxZ63FeatureState *fs = fx_z63_fs(fx_port_state());
    if (!fs) return FX_STATE;
    if (id == FX_STARTUP_FLAG) {
        if (!data || bytes != FX_STARTUP_RECORD) return FX_ARGUMENT;
        memcpy(fs->ram_boot_flag, data, FX_STARTUP_RECORD);
        fs->ram_boot_flag_present = 1u;
        return FX_OK;
    }
    return fs->startup_io_orig.create
        ? fs->startup_io_orig.create(context, id, data, bytes) : FX_STATE;
}

static FxResult z63_startup_io_remove(void *context, uint32_t id) {
    FxZ63FeatureState *fs = fx_z63_fs(fx_port_state());
    if (!fs) return FX_STATE;
    if (id == FX_STARTUP_FLAG) {
        memset(fs->ram_boot_flag, 0, sizeof(fs->ram_boot_flag));
        fs->ram_boot_flag_present = 0u;
        return FX_OK;
    }
    return fs->startup_io_orig.remove
        ? fs->startup_io_orig.remove(context, id) : FX_STATE;
}

static int z63_on_state_init(FxPortState *s) {
    FxZ63FeatureState *fs = fx_port_allocate((uint32_t)sizeof(*fs));
    if (!fs) return 0;
    memset(fs, 0, sizeof(*fs));
    const FxPlatform *base = fx_platform_target();
    if (!base || !base->bindings || base->count + 32u > Z63_MAX_MERGED_BINDINGS) {
        fx_port_release(fs);
        return 0;
    }
    memcpy(fs->bindings, base->bindings, base->count * sizeof(FxNamedBinding));
    uint32_t n = base->count;
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    z63_wrap_card_bindings(fs->bindings, n);
#endif
    const FxNamedBinding abi_bindings[6] = {
        {
            .name = FX_Z63_GATE_BINDING, .kind = FX_BIND_DEVICE, .abi = FX_CALL_DEVICE,
            .version = FX_Z63_GATE_VERSION, .flags = FX_BIND_PROVIDER,
            .capabilities = FX_SDK_BINDING, .address = (uintptr_t)fx_z63_gate_resource,
        },
        {
            .name = FX_Z63_MENU_BINDING, .kind = FX_BIND_DEVICE, .abi = FX_CALL_DEVICE,
            .version = FX_Z63_MENU_VERSION, .flags = FX_BIND_PROVIDER,
            .capabilities = FX_SDK_BINDING, .address = (uintptr_t)fx_z63_menu_resource,
        },
        {
            .name = FX_Z63_FONT_BINDING, .kind = FX_BIND_DEVICE, .abi = FX_CALL_DEVICE,
            .version = FX_Z63_FONT_VERSION, .flags = FX_BIND_PROVIDER,
            .capabilities = FX_SDK_BINDING, .address = (uintptr_t)fx_z63_font_resource,
        },
        {
            .name = FX_Z63_CALLBACK_BINDING, .kind = FX_BIND_DEVICE, .abi = FX_CALL_DEVICE,
            .version = FX_Z63_CALLBACK_VERSION, .flags = FX_BIND_PROVIDER,
            .capabilities = FX_SDK_BINDING, .address = (uintptr_t)fx_z63_callback_resource,
        },
        {
            .name = FX_Z63_CARD_CONFIG_BINDING, .kind = FX_BIND_DEVICE, .abi = FX_CALL_DEVICE,
            .version = FX_Z63_CARD_CONFIG_VERSION, .flags = FX_BIND_PROVIDER,
            .capabilities = FX_SDK_BINDING, .address = (uintptr_t)fx_z63_card_config_resource,
        },
        {
            .name = FX_Z63_FILE_BINDING, .kind = FX_BIND_DEVICE, .abi = FX_CALL_DEVICE,
            .version = FX_Z63_FILE_VERSION, .flags = FX_BIND_PROVIDER,
            .capabilities = FX_SDK_BINDING | FX_SDK_FILES,
            .address = (uintptr_t)fx_z63_file_resource,
        },
    };
    for (uint32_t i = 0u; i < 6u; ++i)
        merge_binding(fs->bindings, &n, &abi_bindings[i]);
    z63_register_ms_bindings(fs, &n);
    fs->platform = *base;
    fs->platform.bindings = fs->bindings;
    fs->platform.count = n;
    fx_z63_gate_init(fs);
    fx_z63_font_init(fs);
    fx_z63_menu_svc_init(fs);
    fx_z63_core_svcs_init(fs);
#ifdef FX_Z502_ENGLISH_FALLBACK
    z502_fdbg_init(&fs->fdbg);
    z502_hot_init(&fs->hot);
#endif
    s->feature_state = fs;
    FxStartupService *startup = fx_port_core_startup(s);
    if (startup && startup->io.read && startup->io.create && startup->io.remove &&
        startup->io.read != z63_startup_io_read) {
        fs->startup_io_orig = startup->io;
        startup->io.read = z63_startup_io_read;
        startup->io.create = z63_startup_io_create;
        startup->io.remove = z63_startup_io_remove;
    }
    return 1;
}

static void z63_on_state_free(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    fx_z63_menu_svc_free(fs);
    if (fs->catalog_menu) fx_port_release(fs->catalog_menu);
    fx_port_release(fs);
    s->feature_state = 0;
}

static const FxPlatform *z63_platform_view(FxPortState *s, const FxPlatform *base) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    return (fs && fs->platform.bindings && fs->platform.count) ? &fs->platform : base;
}

static void z63_on_menu_attached(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    FxNativeTextBank *bank = atomic_load_explicit(&s->text_bank, memory_order_acquire);
    if (bank) fs->font.stock_font_default = bank->font_default;
    if (atomic_load_explicit(&fs->font.font_active, memory_order_acquire))
        fx_port_set_text_font_id(s, Z63_FONT_FID_ZH_CN);
}

static const char *z63_module_subdir(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 0;
    if (!fs->plugins_dir_checked) {
        char path[24];
        static const char base[] = "A:\\FENESTRA\\PLUGINS";
        memcpy(path, base, sizeof(base));
        path[0] = fx_port_active_drive();
        int32_t fd = -1;
        uint32_t rc = fx_port_card_dir_open(path, &fd);
        if (!rc && fd >= 0) {
            (void)FX_PORT_FN(FX_PORT_CARD_DIR_CLOSE, uint32_t (*)(int32_t))(fd);
            fs->plugins_dir_exists = 1u;
        }
        fs->plugins_dir_checked = 1u;
    }
    return fs->plugins_dir_exists ? "PLUGINS" : 0;
}

enum { Z63_GATE_RETRY_PASSES = 500 }; /* about 5 s: the loader task sleeps 10 ticks per pass */

#ifdef Z502_BOOT_REPORT
void fx_z502_boot_report_tick(FxPortState *s);
#else
static inline void fx_z502_boot_report_tick(FxPortState *s) { (void)s; }
#endif

static void z63_on_loader_ready(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !z63_card_mounted()) return;
    if (!atomic_load_explicit(&fs->gate.booted, memory_order_acquire))
        fx_z63_gate_boot_from_card(s);
}

static void z63_on_loader_tick(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    int mounted = z63_card_mounted();
    FxStartupService *startup = fx_port_core_startup(s);
    if (fx_startup_service_shutting_down(startup) ||
        atomic_load_explicit(&s->standby_paused, memory_order_acquire)) return;
    fx_z502_boot_report_tick(s);
    if (mounted && !atomic_load_explicit(&fs->gate.booted, memory_order_acquire)) {
        fx_z63_gate_boot_from_card(s);
    }
    if (atomic_load_explicit(&fs->gate.booted, memory_order_acquire) &&
        atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) &&
        !fs->first_boot_synced &&
        atomic_load_explicit(&startup->phase, memory_order_acquire) == FX_STARTUP_READY &&
        !startup->abnormal_flag &&
        startup->journal.slot == UINT32_MAX &&
        !(startup->desired & FX_STARTUP_AUTO)) {
        fs->first_boot_synced = 1u;
        (void)fx_startup_service_request(startup, FX_START_AUTO_ON);
    }
    if (fs->first_boot_synced == 1u &&
        atomic_load_explicit(&startup->phase, memory_order_acquire) == FX_STARTUP_READY &&
        (atomic_load_explicit(&startup->desired, memory_order_acquire) & FX_STARTUP_AUTO) &&
        !atomic_load_explicit(&startup->command, memory_order_acquire) &&
        !atomic_load_explicit(&s->activation, memory_order_acquire) &&
        !startup->abnormal_flag) {
        fs->first_boot_synced = 2u;
        startup->automatic_attempted = 0u;
    }
    if (mounted &&
        atomic_load_explicit(&fs->gate.booted, memory_order_acquire) &&
        atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) &&
        !atomic_load_explicit(&fs->font.font_active, memory_order_acquire) &&
        !fs->font.autoload_done &&
        atomic_load_explicit(&s->boot_settled, memory_order_acquire)) {
        fx_z63_font_autoload(s);
    }
    if (fs->gate.save_wait) {
        --fs->gate.save_wait;
    } else if (mounted && atomic_load_explicit(&fs->gate.dirty, memory_order_acquire)) {
        /* A full or write-protected card keeps failing: do not hammer it on every pass. */
        if (fx_z63_gate_save_to_card(s) != Z63_GATE_OK) fs->gate.save_wait = Z63_GATE_RETRY_PASSES;
    }
    if (atomic_load_explicit(&fs->gate.booted, memory_order_acquire) &&
        atomic_load_explicit(&fs->gate.master_on, memory_order_acquire)) {
        fx_z63_module_services_tick();
    }
    fx_z63_catalog_tick(s);
#ifdef FX_Z502_ENGLISH_FALLBACK
    fx_z502_hot_tick(s);
#endif
}

static void z63_flush_card_state(FxPortState *s) {
#ifdef FX_CARD_PORT_INPUTS
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    /* Flush dirty GATE.CFG before slow module stop can consume the shutdown I/O window. */
    if (fx_card_port_card_mounted() && atomic_load_explicit(&fs->gate.dirty, memory_order_acquire))
        (void)fx_z63_gate_save_to_card(s);
#ifdef Z502_LUT_PAIR
    fx_z502_lut_pair_flush();
#endif
#else
    (void)s;
#endif
}

static void z63_on_shutdown_stop(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    z63_flush_card_state(s);
    atomic_store_explicit(&fs->gate.dev_mode, 0u, memory_order_release);
#ifdef FX_Z502_ENGLISH_FALLBACK
    fx_z502_fdbg_on_revoke(s);
    fx_z502_hot_abort(s);
#endif
    fx_z63_module_services_stop_all();
    fx_z63_font_detach(s);
}

#ifdef FX_Z502_ENGLISH_FALLBACK
static void z502_on_standby_suspend(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    z63_flush_card_state(s);
    atomic_store_explicit(&fs->gate.dev_mode, 0u, memory_order_release);
    fx_z502_fdbg_on_revoke(s);
    fx_z502_hot_abort(s);
    atomic_store_explicit(&fs->standby_paused, 1u, memory_order_release);
}
void fx_z502_menu_mark_dirty(FxPortState *s);
void fx_z502_standby_resume(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    atomic_store_explicit(&s->standby_paused, 0u, memory_order_release);
    if (atomic_exchange_explicit(&fs->standby_paused, 0u, memory_order_acq_rel)) {
        atomic_store_explicit(&fs->hot.abort_req, 0u, memory_order_release);
        fx_z502_menu_mark_dirty(s);
    }
}
static int z502_extra_quiesced(FxPortState *s) {
    return fx_z502_fdbg_quiesced(s) && fx_z502_hot_quiesced(s);
}
Z502FdbgState *fx_z502_fdbg_state(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    return fs ? &fs->fdbg : 0;
}
Z502HotReloadState *fx_z502_hot_state(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    return fs ? &fs->hot : 0;
}
int fx_z502_dev_mode_on(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    return fs && atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) &&
           atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire);
}
int fx_z502_master_on(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    return fs && atomic_load_explicit(&fs->gate.master_on, memory_order_acquire);
}
int fx_z502_submenu_active(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 0;
    const FxNativePage *cur = fx_port_hal()->ui.current_page();
    return cur && (cur == &fs->own_menu.page || cur == &fs->list_menus[0].page ||
                   cur == &fs->list_menus[1].page);
}
void fx_z502_menu_mark_dirty(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return;
    atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
    atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
}
#endif

const FxPortFeatureHooks fx_z63_feature_hooks = {
    .on_state_init = z63_on_state_init,
    .on_state_free = z63_on_state_free,
    .lookup_text_lang = fx_z63_lookup_text_lang,
    .override_core_menu = fx_z63_override_core_menu,
    .lookup_page = fx_z63_lookup_page,
    .row_value = fx_z63_row_value,
    .on_shutdown_stop = z63_on_shutdown_stop,
    .on_loader_ready = z63_on_loader_ready,
    .install_switches = fx_z63_install_switches,
    .on_loader_tick = z63_on_loader_tick,
    .platform_view = z63_platform_view,
    .module_subdir = z63_module_subdir,
    .on_menu_attached = z63_on_menu_attached,
#ifdef FX_Z502_ENGLISH_FALLBACK
    .on_standby_suspend = z502_on_standby_suspend,
    .on_standby_resume = fx_z502_standby_resume,
    .ptp_backend_extra = fx_z502_fdbg_ptp_backend,
    .on_ptp_tick = fx_z502_fdbg_on_tick,
    .on_ptp_disconnect = fx_z502_fdbg_on_revoke,
    .on_ptp_revoke = fx_z502_fdbg_on_revoke,
    .extra_quiesced = z502_extra_quiesced,
#endif
};
