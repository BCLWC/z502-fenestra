/* Static BOOTPKG (FXBPKG02/FXMC02) menu catalog & on-demand plugin loader.
 *
 * Disabled plugins are never loaded into EL0 RAM at boot (0 B RAM) while still
 * showing up in their exact category menus from FXMC02 metadata. Pressing OK on
 * an unloaded plugin (or toggling in System -> Plugin Switches) persists the
 * switch in GATE.CFG and loads/unloads the worker immediately on the loader task.
 * Zero .data/.bss: all mutable state lives in FxZ63FeatureState / FxPortState. */
#include "z63_features.h"
#include "../common/port_bootpkg.h"
#include "fenestra_memory.h"

static int stem_eq(const char *a, const char *b) {
    for (uint32_t i = 0u; i < 16u; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static int cat_place_ok(uint32_t place) {
    return (place >= FX_Z63_MENU_PLACE_CAT_PHOTO && place <= FX_Z63_MENU_PLACE_CAT_SYSTEM) ||
           place == FX_Z63_MENU_PLACE_CAT_ASSIST || place == FX_Z63_MENU_PLACE_CAT_DEBUG;
}

/* Stable persistent GATE.CFG bit positions (never collide with reserved bits
 * 14=ZH_FONT, 21=DEBUG_BRIDGE, 30=CARD_WRITE, 31=SAFE_FORMAT). */
static int known_boot_bit(const char *stem) {
    static const struct { char stem[10]; uint8_t bit; } k_map[] = {
        {"battery", 0}, {"batguard", 0}, {"cfgmenu", 1}, {"compose", 2},
        {"gyro", 4}, {"gyroside", 4}, {"afmodel", 6}, {"aimodels", 6},
        {"nrawtier", 7}, {"r3d_ne", 11}, {"videocol", 13},
        {"shuttr", 16}, {"shutter", 16}, {"afoverly", 22}, {"pixshift", 23},
        {"phottool", 24}, {"colorlut", 25}, {"photofx", 29}, {"photenh", 29},
        {"precap", 36}, {"rawprec", 36}, {"grid", 45}, {"gridunlk", 45},
        {"guide", 46}, {"hilight", 47}, {"hlrange", 47}, {"language", 48},
        {"langsw", 48}, {"photlook", 49}, {"recbeep", 50}, {"recfx", 50},
        {"uitheme", 51}, {"theme", 51}, {"h265rate", 52}, {"vidrate", 52},
        {"orient", 53}, {"vorient", 53}, {"memory", 54}, {"huddemo", 55},
        {"shutrcnt", 56}, {"isoauto", 57}, {"afpref", 58},
    };
    for (uint32_t i = 0u; i < sizeof(k_map) / sizeof(k_map[0]); ++i)
        if (stem_eq(stem, k_map[i].stem)) return (int)k_map[i].bit;
    return -1;
}

static uint64_t reserved_gate_bits(void) {
    return Z63_GATE_BIT_ZH_FONT | Z63_GATE_VOLATILE_DEV_MASK | Z63_GATE_BIT_SAFE_FORMAT;
}

static int assign_boot_bit(const char *stem, uint64_t used) {
    int bit = known_boot_bit(stem);
    if (bit >= 0) {
        uint64_t m = UINT64_C(1) << (uint32_t)bit;
        if (!(used & m) && !(reserved_gate_bits() & m)) return bit;
        return -1;
    }
    /* Deterministic fallback for custom user plugins outside the built-in table. */
    uint64_t blocked = used | reserved_gate_bits();
    for (uint32_t b = 59u; b < 64u; ++b)
        if (!(blocked & (UINT64_C(1) << b))) return (int)b;
    for (uint32_t b = 37u; b < 45u; ++b)
        if (!(blocked & (UINT64_C(1) << b))) return (int)b;
    return -1;
}

static void init_catalog_slot(FxZ63Menu2State *m, uint32_t i, const uint8_t *row,
                              uint8_t bit, uint64_t enabled, uint32_t master, uint64_t *launch) {
    FxZ63Menu2Slot *sl = &m->slots[i];
    uint16_t (*labels)[FX_Z63_MENU2_LIST_LABEL_UTF16] = sl->list_labels;
    memset(sl, 0, sizeof(*sl));
    sl->list_labels = labels;
    m->boot_bits[i] = bit;
    sl->in_use = sl->enabled = sl->visible = 1u;
    sl->control = FX_Z63_MENU2_CONTROL_TOGGLE;
    memcpy(sl->id, row + 48u, sizeof(sl->id));
    sl->id[FX_Z63_MENU2_ID_BYTES - 1u] = '\0';
    memcpy(&sl->place, row + 80u, sizeof(sl->place));
    memcpy(&sl->order, row + 84u, sizeof(sl->order));
    memcpy(sl->title, row + 92u, sizeof(sl->title));
    memcpy(sl->help, row + 188u, sizeof(sl->help));
    for (uint32_t lang = 0u; lang < 2u; ++lang) {
        sl->title[lang][FX_Z63_MENU2_TEXT_UTF16 - 1u] = 0u;
        sl->help[lang][FX_Z63_MENU2_HELP_UTF16 - 1u] = 0u;
    }
    int want = master && ((enabled >> bit) & 1u) != 0u;
    sl->value = want ? 1u : 0u;
    atomic_store_explicit(&m->cat_state[i], want ? Z63_CAT_LOADING : Z63_CAT_OFF, memory_order_release);
    if (want) *launch |= UINT64_C(1) << i;
}

FxResult fx_z63_install_switches(FxPortState *s, const uint8_t *rows, uint32_t count,
                                 uint64_t *launch) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !rows || !launch || !count || count > Z63_MENU2_SLOTS) return FX_ARGUMENT;
    if (!atomic_load_explicit(&fs->gate.booted, memory_order_acquire))
        fx_z63_gate_boot_from_card(s);
    uint8_t bits[Z63_MENU2_SLOTS];
    uint64_t used = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        const uint8_t *row = rows + i * FX_BOOTPKG_MENU_ROW_BYTES;
        uint32_t place = 0u;
        memcpy(&place, row + 80u, sizeof(place));
        if (!cat_place_ok(place)) return FX_INTEGRITY;
        int bit = assign_boot_bit((const char *)row, used);
        if (bit < 0) return FX_INTEGRITY;
        used |= UINT64_C(1) << (uint32_t)bit;
        bits[i] = (uint8_t)bit;
    }
    FxZ63Menu2State *m = &fs->menu2;
    if (!fx_z63_menu2_lock(m, 200u)) return FX_BUSY;
    uint32_t prev = atomic_load_explicit(&m->catalog_count, memory_order_acquire);
    if (prev && prev != count) { fx_z63_menu2_unlock(m); return FX_STALE; }
    for (uint32_t i = 0u; i < count; ++i) {
        if ((prev && m->boot_bits[i] != bits[i]) || m->slots[i].owner) {
            fx_z63_menu2_unlock(m);
            return FX_STALE;
        }
    }
    uint64_t enabled = atomic_load_explicit(&fs->gate.enabled_mask, memory_order_acquire);
    uint32_t master = atomic_load_explicit(&fs->gate.master_on, memory_order_acquire);
    *launch = 0u;
    for (uint32_t i = 0u; i < count; ++i)
        init_catalog_slot(m, i, rows + i * FX_BOOTPKG_MENU_ROW_BYTES, bits[i], enabled, master, launch);
    atomic_store_explicit(&m->catalog_count, count, memory_order_release);
    atomic_store_explicit(&m->dirty, 1u, memory_order_release);
    atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
    fx_z63_menu2_unlock(m);
    return FX_OK;
}

static void wake_loader(FxPortState *s) {
    FxWorkerWait *lw = fx_port_core_loader_wait(s);
    if (lw && lw->initialized) fx_worker_wait_signal(lw);
}

void fx_z63_catalog_toggle(FxPortState *s, uint32_t idx, int allow_unload) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) ||
        !atomic_load_explicit(&fs->gate.booted, memory_order_acquire))
        return;
    uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (idx >= cnt) return;
    uint8_t cur = atomic_load_explicit(&fs->menu2.cat_state[idx], memory_order_acquire);
    if (cur == Z63_CAT_LOADING || cur == Z63_CAT_STOPPING) return;
    uint64_t gate_bit = UINT64_C(1) << fs->menu2.boot_bits[idx];
    uint64_t slot_bit = UINT64_C(1) << idx;
    if (cur == Z63_CAT_OFF || cur == Z63_CAT_FAILED) {
        atomic_fetch_or_explicit(&fs->gate.enabled_mask, gate_bit, memory_order_acq_rel);
        atomic_store_explicit(&fs->gate.dirty, 1u, memory_order_release);
        fs->menu2.slots[idx].value = 1u;
        atomic_store_explicit(&fs->menu2.cat_state[idx], Z63_CAT_LOADING, memory_order_release);
        atomic_fetch_and_explicit(&s->demand_unload_mask, ~slot_bit, memory_order_acq_rel);
        atomic_fetch_or_explicit(&s->demand_load_mask, slot_bit, memory_order_acq_rel);
    } else if (cur == Z63_CAT_RUNNING && allow_unload) {
        atomic_fetch_and_explicit(&fs->gate.enabled_mask, ~gate_bit, memory_order_acq_rel);
        atomic_store_explicit(&fs->gate.dirty, 1u, memory_order_release);
        fs->menu2.slots[idx].value = 0u;
        atomic_store_explicit(&fs->menu2.cat_state[idx], Z63_CAT_STOPPING, memory_order_release);
        atomic_fetch_and_explicit(&s->demand_load_mask, ~slot_bit, memory_order_acq_rel);
        atomic_fetch_or_explicit(&s->demand_unload_mask, slot_bit, memory_order_acq_rel);
    } else {
        return;
    }
    atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
    atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
    atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
    wake_loader(s);
}

void fx_z63_catalog_toggle_autostart(FxPortState *s, uint32_t idx) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) ||
        !atomic_load_explicit(&fs->gate.booted, memory_order_acquire))
        return;
    uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (idx >= cnt) return;
    uint64_t bit = UINT64_C(1) << fs->menu2.boot_bits[idx];
    uint64_t prev = atomic_load_explicit(&fs->gate.enabled_mask, memory_order_acquire);
    if (prev & bit) atomic_fetch_and_explicit(&fs->gate.enabled_mask, ~bit, memory_order_acq_rel);
    else atomic_fetch_or_explicit(&fs->gate.enabled_mask, bit, memory_order_acq_rel);
    atomic_store_explicit(&fs->gate.dirty, 1u, memory_order_release);
    atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
    atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
    wake_loader(s);
}

void fx_z63_catalog_unload_now(FxPortState *s, uint32_t idx, int clear_autostart) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !s->static_gates || !atomic_load_explicit(&fs->gate.booted, memory_order_acquire))
        return;
    uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (idx >= cnt) return;
    if (clear_autostart) {
        uint64_t gate_bit = UINT64_C(1) << fs->menu2.boot_bits[idx];
        atomic_fetch_and_explicit(&fs->gate.enabled_mask, ~gate_bit, memory_order_acq_rel);
        atomic_store_explicit(&fs->gate.dirty, 1u, memory_order_release);
    }
    uint8_t cur = atomic_load_explicit(&fs->menu2.cat_state[idx], memory_order_acquire);
    if (cur == Z63_CAT_RUNNING || cur == Z63_CAT_LOADING) {
        uint64_t slot_bit = UINT64_C(1) << idx;
        fs->menu2.slots[idx].value = 0u;
        atomic_store_explicit(&fs->menu2.cat_state[idx], Z63_CAT_STOPPING, memory_order_release);
        atomic_fetch_and_explicit(&s->demand_load_mask, ~slot_bit, memory_order_acq_rel);
        atomic_fetch_or_explicit(&s->demand_unload_mask, slot_bit, memory_order_acq_rel);
    }
    atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
    atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
    atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
    wake_loader(s);
}

static uintptr_t cat_current_task(void) {
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    uintptr_t context;
    __asm__ volatile("mrs %0,tpidr_el1" : "=r"(context));
    return context ? *(const volatile uintptr_t *)context : 0u;
#else
    return 1u;
#endif
}

FxResult fx_z63_menu_refresh(FxNativeMenu *out, const FxNativeMenuProfile *p,
                             uint32_t page, uint32_t title,
                             const FxNativeEntry *entries, uint32_t count,
                             int reset_focus) {
    if (!out || !p || !p->page || !p->row || !p->navigation || !entries || !count ||
        count > FX_NATIVE_ROWS || !page || page > 65535u)
        return FX_ARGUMENT;
    uint32_t n = 0u;
    while (n < FX_NATIVE_EVENTS && (p->navigation[n].event & 65535u) != p->terminal)
        ++n;
    if (n == FX_NATIVE_EVENTS) return FX_INTEGRITY;
    const FxNativeDescriptor *source = (const FxNativeDescriptor *)p->page->descriptor;
    if (!source || !source->header) return FX_ARGUMENT;
    for (uint32_t i = 0u; i < count; ++i)
        if (!entries[i].action || entries[i].submenu > 1u || entries[i].value > 1u)
            return FX_ARGUMENT;
    if (out->page.identity != ((page << 16) | (p->page->identity & 65535u)) ||
        out->page.descriptor != (uintptr_t)&out->descriptor || !out->page.callbacks)
        return FX_STATE;
    uint32_t old_count = out->descriptor.count;
    uint32_t old_index = (uint32_t)out->page.selected + (uint16_t)out->page.tail;
    uint32_t focus_row = (!reset_focus && old_index < old_count)
                             ? out->rows[old_index].word[6] : UINT32_MAX;
    out->descriptor = *source;
    memset(out->header, 0, sizeof(out->header));
    memcpy(out->header, (const void *)source->header, 272u);
    memcpy(out->header + 68u, &title, sizeof(title));
    out->descriptor.header = (uintptr_t)out->header;
    out->descriptor.rows = (uintptr_t)out->rows;
    out->descriptor.events = (uintptr_t)out->events;
    out->descriptor.count = (uint16_t)count;
    for (uint32_t r = 0u; r < count; ++r) {
        const FxNativeEntry *e = &entries[r];
        out->rows[r] = *p->row;
        out->rows[r].word[0] = e->text;
        out->rows[r].word[2] = 65535u;
        out->rows[r].word[6] = e->row;
        out->rows[r].word[4] =
            (out->rows[r].word[4] & ~UINT32_C(0x41)) | (e->submenu ? 0x40u : 0u) | e->value;
        memcpy(out->handlers[r], p->navigation, (n + 1u) * sizeof(FxNativeEvent));
        for (uint32_t j = 0u; j <= n; ++j) {
            uint32_t event = (uint32_t)p->navigation[j].event & 65535u;
            for (uint32_t k = 0u; k < 4u; ++k)
                if (event == p->select_events[k]) {
                    out->handlers[r][j].callback = e->action;
                    out->handlers[r][j].condition = 0u;
                    out->handlers[r][j].next = e->next;
                }
            if (event == p->back_event) {
                out->handlers[r][j].condition = 0u;
                out->handlers[r][j].next = p->back;
            }
        }
        out->events[r] = (uintptr_t)out->handlers[r];
    }
    if (reset_focus) {
        out->page.selected = 0u;
        out->page.tail &= ~(uintptr_t)0xFFFFu;
    } else {
        uint32_t keep = old_index < count ? old_index : 0u;
        if (focus_row != UINT32_MAX) {
            for (uint32_t i = 0u; i < count; ++i)
                if (out->rows[i].word[6] == focus_row) { keep = i; break; }
        }
        if (keep != old_index) {
            out->page.selected = 0u;
            out->page.tail = (out->page.tail & ~(uintptr_t)0xFFFFu) | keep;
        }
    }
    return FX_OK;
}

static uint32_t catalog_row_action(void *p) {
    (void)p;
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    const FxNativePage *cur = fs ? fx_port_hal()->ui.current_page() : 0;
    const FxNativeDescriptor *d = cur ? (const FxNativeDescriptor *)cur->descriptor : 0;
    uint32_t idx = cur ? fx_native_page_row_index(cur) : UINT32_MAX;
    if (!d || idx >= d->count) return 1u;
    uint32_t row_id = ((const FxNativeRow *)d->rows)[idx].word[6];
    if (row_id < Z63_ROW_CATALOG_BASE || row_id >= Z63_ROW_CATALOG_BASE + Z63_MENU2_SLOTS) return 1u;
    atomic_store_explicit(&fs->menu2.menu_task, cat_current_task(), memory_order_release);
    fx_z63_catalog_toggle(s, row_id - Z63_ROW_CATALOG_BASE, 1);
    fx_port_refresh_page(s, (FxNativePage *)cur);
    return 1u;
}

uint32_t fx_z63_sub_autostart_action(void *p) {
    (void)p;
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    uint32_t ci = fs->menu2.sub_cat_idx;
    if (ci < atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire)) {
        atomic_store_explicit(&fs->menu2.menu_task, cat_current_task(), memory_order_release);
        fx_z63_catalog_toggle_autostart(s, ci);
        const FxNativePage *cur = fx_port_hal()->ui.current_page();
        if (cur) fx_port_refresh_page(s, (FxNativePage *)cur);
    }
    return 1u;
}

uint32_t fx_z63_sub_unload_action(void *p) {
    (void)p;
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    uint32_t ci = fs->menu2.sub_cat_idx;
    if (ci < atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire)) {
        atomic_store_explicit(&fs->menu2.menu_task, cat_current_task(), memory_order_release);
        fx_z63_catalog_unload_now(s, ci, 1);
        fx_z63_catalog_sync_page(s, fs, 0, fs->menu2.sub_stay);
    }
    return 1u;
}

int fx_z63_append_sub_controls(FxPortState *s, FxZ63FeatureState *fs, uint32_t owner,
                               uint64_t stay, uint64_t back, FxNativeEntry *entries, uint32_t *n) {
    uint32_t cat_n = s->static_gates ? atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire) : 0u;
    if (!cat_n || !owner || owner > cat_n || *n + 2u > FX_NATIVE_ROWS) return 0;
    fs->menu2.sub_cat_idx = owner - 1u;
    fs->menu2.sub_stay = stay;
    entries[(*n)++] = (FxNativeEntry){Z63_TEXT_SUB_AUTOSTART, Z63_ROW_SUB_AUTOSTART, 0u, 0u,
                                      (uintptr_t)fx_z63_sub_autostart_action, stay};
    entries[(*n)++] = (FxNativeEntry){Z63_TEXT_SUB_UNLOAD, Z63_ROW_SUB_UNLOAD, 0u, 0u,
                                      (uintptr_t)fx_z63_sub_unload_action, back};
    return 1;
}

FxNativePage *fx_z63_catalog_page(FxPortState *s, FxZ63FeatureState *fs,
                                  const FxNativeMenuProfile *profile,
                                  const uintptr_t cb[5]) {
    (void)s;
    if (!fs->catalog_menu) {
        fs->catalog_menu = fx_port_alloc_ext((uint32_t)sizeof(FxNativeMenu));
        if (!fs->catalog_menu) return 0;
        memset(fs->catalog_menu, 0, sizeof(FxNativeMenu));
    }
    FxNativeMenu *menu = fs->catalog_menu;
    uint8_t stale = atomic_load_explicit(&fs->catalog_stale, memory_order_acquire);
    int in_use = menu->page.unknown[2] != 0u || fx_port_hal()->ui.current_page() == &menu->page;
    if (fs->catalog_built && (!stale || in_use)) return &menu->page;
    atomic_store_explicit(&fs->catalog_stale, 0u, memory_order_release);
    FxNativeEntry entries[FX_NATIVE_ROWS];
    uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire), n = 0u;
    for (uint32_t i = 0u; i < cnt && n < FX_NATIVE_ROWS; ++i)
        entries[n++] = (FxNativeEntry){Z63_TEXT_M2_BASE + i * Z63_TEXT_M2_STRIDE + 2u,
                                       Z63_ROW_CATALOG_BASE + i, 0u, 0u,
                                       (uintptr_t)catalog_row_action, profile->stay};
    if (!n)
        entries[n++] = (FxNativeEntry){Z63_TEXT_EMPTY, Z63_ROW_EMPTY, 0u, 0u,
                                       (uintptr_t)fx_port_noop, profile->stay};
    FxResult r = fs->catalog_built
        ? fx_z63_menu_refresh(menu, profile, Z63_PAGE_CATALOG, Z63_TEXT_CATALOG_ENTRY, entries, n, 0)
        : fx_native_menu_build(menu, profile, Z63_PAGE_CATALOG, Z63_TEXT_CATALOG_ENTRY, entries, n, cb);
    if (r != FX_OK) {
        atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
        return fs->catalog_built ? &menu->page : 0;
    }
    fs->catalog_built = 1u;
    return &menu->page;
}

static void sync_one_cat_menu(FxZ63FeatureState *fs, FxNativeMenu *menu, uint32_t cat_n,
                              const FxPortMenuBundle *mb, uint64_t stay) {
    uint32_t count = menu->descriptor.count;
    if (count > FX_NATIVE_ROWS) count = FX_NATIVE_ROWS;
    for (uint32_t r = 0u; r < count; ++r) {
        uint32_t row_id = menu->rows[r].word[6];
        uint32_t ci = UINT32_MAX;
        if (row_id >= Z63_ROW_M2_BASE + cat_n && row_id < Z63_ROW_M2_BASE + Z63_MENU2_SLOTS) {
            uint32_t m2 = row_id - Z63_ROW_M2_BASE;
            uint32_t sc = fs->menu2.slot_cat[m2];
            if (!sc || sc > cat_n) continue;
            uint32_t cand = sc - 1u;
            if (fs->menu2.slots[m2].in_use &&
                atomic_load_explicit(&fs->menu2.cat_state[cand], memory_order_acquire) == Z63_CAT_RUNNING)
                continue;
            /* Never mutate word[0]/word[6] in place: Nikon's live row widget still holds the original
             * row ID, so mutating word[6] breaks row_lookup() in fx_native_text_prepare() and skips
             * release_text(). fx_z63_menu2_resolve_idx() dynamically maps dead m2 -> cand instead. */
            if (fs->menu2.slot_primary[m2]) {
                ci = cand;
            } else {
                menu->rows[r].word[4] &= ~UINT32_C(0x40);
                for (uint32_t j = 0u; j < FX_NATIVE_EVENTS; ++j) {
                    uint32_t ev = (uint32_t)menu->handlers[r][j].event & 65535u;
                    for (uint32_t k = 0u; k < 4u; ++k)
                        if (ev == mb->nav_select_events[k]) menu->handlers[r][j].next = stay;
                    if (ev == mb->nav_terminal) break;
                }
                continue;
            }
        } else if (row_id >= Z63_ROW_M2_BASE && row_id < Z63_ROW_M2_BASE + cat_n) {
            ci = row_id - Z63_ROW_M2_BASE;
        } else {
            continue;
        }
        uint32_t is_sub = 0u;
        uint64_t next = stay;
        if (atomic_load_explicit(&fs->menu2.cat_state[ci], memory_order_acquire) == Z63_CAT_RUNNING) {
            uint32_t li = fx_z63_catalog_live_slot(fs, ci);
            if (li < Z63_MENU2_SLOTS) {
                uint32_t ctrl = fs->menu2.slots[li].control;
                if (ctrl == FX_Z63_MENU2_CONTROL_SUBPAGE) { is_sub = 1u; next = Z63_PAGE_OWN; }
                else if (ctrl == FX_Z63_MENU2_CONTROL_LIST) { is_sub = 1u; next = Z63_PAGE_LIST; }
            }
        }
        menu->rows[r].word[4] = (menu->rows[r].word[4] & ~UINT32_C(0x40)) | (is_sub ? 0x40u : 0u);
        for (uint32_t j = 0u; j < FX_NATIVE_EVENTS; ++j) {
            uint32_t ev = (uint32_t)menu->handlers[r][j].event & 65535u;
            for (uint32_t k = 0u; k < 4u; ++k)
                if (ev == mb->nav_select_events[k]) menu->handlers[r][j].next = next;
            if (ev == mb->nav_terminal) break;
        }
    }
}

void fx_z63_catalog_sync_page(FxPortState *s, FxZ63FeatureState *fs, FxNativePage *cur, uint64_t stay) {
    (void)cur;
    if (!s || !fs) return;
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (!cat_n) return;
    const FxPortMenuBundle *mb = &fx_port_hal()->menu;
    for (uint32_t c = 0u; c < 6u; ++c)
        if (fs->cat_built[c]) sync_one_cat_menu(fs, &fs->cat_menus[c], cat_n, mb, stay);
    atomic_thread_fence(memory_order_release);
}

static void reconcile_boot_states(FxPortState *s, FxZ63FeatureState *fs, uint32_t cnt) {
    uint64_t pending_load = atomic_load_explicit(&s->demand_load_mask, memory_order_acquire);
    uint64_t pending_unload = atomic_load_explicit(&s->demand_unload_mask, memory_order_acquire);
    for (uint32_t i = 0u; i < cnt; ++i) {
        if (((pending_load | pending_unload) >> i) & 1u) continue;
        uint8_t cur = atomic_load_explicit(&fs->menu2.cat_state[i], memory_order_acquire);
        if (cur != Z63_CAT_LOADING && cur != Z63_CAT_RUNNING) continue;
        FxPortModuleWorker *w = (s->workers && i < s->capacity) ? s->workers[i] : 0;
        uint32_t ph = w ? fx_port_worker_phase(w) : FX_PORT_WORKER_EMPTY;
        if (cur == Z63_CAT_LOADING && (ph == FX_PORT_WORKER_ACTIVE || ph == FX_PORT_WORKER_FINISHED)) {
            atomic_store_explicit(&fs->menu2.cat_state[i], Z63_CAT_RUNNING, memory_order_release);
        } else if (cur == Z63_CAT_RUNNING && ph == FX_PORT_WORKER_QUIESCED) {
            fs->menu2.slots[i].visible = 1u;
            fs->menu2.slots[i].value = 0u;
            atomic_store_explicit(&fs->menu2.cat_state[i], Z63_CAT_OFF, memory_order_release);
            atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
            atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
            atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
        } else if (!w || ph == FX_PORT_WORKER_FAULT) {
            fs->menu2.slots[i].visible = 1u;
            fs->menu2.slots[i].value = 0u;
            atomic_store_explicit(&fs->menu2.cat_state[i], Z63_CAT_FAILED, memory_order_release);
            atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
            atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
            atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
        }
    }
}

void fx_z63_catalog_tick(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !s->static_gates) return;
    uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (!cnt || atomic_load_explicit(&s->phase, memory_order_acquire) != 2u ||
        !atomic_load_explicit(&s->boot_settled, memory_order_acquire))
        return;
    reconcile_boot_states(s, fs, cnt);
    uint64_t unloads = atomic_load_explicit(&s->demand_unload_mask, memory_order_acquire);
    for (uint32_t i = 0u; i < cnt && unloads; ++i) {
        uint64_t bit = UINT64_C(1) << i;
        if (!(unloads & bit)) continue;
        FxResult r = fx_port_loader_demand_unload(s, i);
        if (r == FX_BUSY) continue;
        atomic_fetch_and_explicit(&s->demand_unload_mask, ~bit, memory_order_acq_rel);
        fs->menu2.slots[i].visible = 1u;
        fs->menu2.slots[i].value = 0u;
        atomic_store_explicit(&fs->menu2.cat_state[i], Z63_CAT_OFF, memory_order_release);
        atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
        atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
        atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
        return;
    }
    if (!atomic_load_explicit(&fs->gate.master_on, memory_order_acquire)) return;
    uint64_t loads = atomic_load_explicit(&s->demand_load_mask, memory_order_acquire);
    for (uint32_t i = 0u; i < cnt && loads; ++i) {
        uint64_t bit = UINT64_C(1) << i;
        if (!(loads & bit)) continue;
        atomic_fetch_and_explicit(&s->demand_load_mask, ~bit, memory_order_acq_rel);
        FxResult r = fx_port_loader_demand_load(s, i);
        if (r == FX_OK) {
            if (atomic_load_explicit(&fs->menu2.cat_state[i], memory_order_acquire) == Z63_CAT_LOADING)
                atomic_store_explicit(&fs->menu2.cat_state[i], Z63_CAT_RUNNING, memory_order_release);
        } else {
            if (r == FX_BUDGET || r == FX_INTEGRITY || r == FX_CAPABILITY || r == FX_BOUNDS) {
                atomic_fetch_and_explicit(&fs->gate.enabled_mask, ~(UINT64_C(1) << fs->menu2.boot_bits[i]), memory_order_acq_rel);
                atomic_store_explicit(&fs->gate.dirty, 1u, memory_order_release);
            }
            fs->menu2.slots[i].visible = 1u;
            fs->menu2.slots[i].value = 0u;
            atomic_store_explicit(&fs->menu2.cat_state[i], Z63_CAT_FAILED, memory_order_release);
        }
        atomic_store_explicit(&fs->menu2.dirty, 1u, memory_order_release);
        atomic_store_explicit(&fs->menu2.redraw, 1u, memory_order_release);
        atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
        return;
    }
}
