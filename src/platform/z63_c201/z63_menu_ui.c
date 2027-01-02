/* Z6III C2.01 Chinese menu tree, category/own/list/about pages, and gating.
 * Zero .data/.bss: all mutable state lives in FxZ63FeatureState. */
#include "z63_features.h"
#include "fenestra_memory.h"
#include "fenestra_native_ui_callbacks.h"

static uint32_t m2_slot_index(FxZ63FeatureState *fs, const FxZ63Menu2Slot *sl) {
    return (uint32_t)(sl - fs->menu2.slots);
}

static uintptr_t current_task(void) {
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    uintptr_t context;
    __asm__ volatile("mrs %0,tpidr_el1" : "=r"(context));
    return context ? *(const volatile uintptr_t *)context : 0u;
#else
    return 1u;
#endif
}

/* An answer to a key is drawn before the module has seen the key. Its own changes come later, from its own task, and
 * were not on the screen before the next key. The main loop of the menu task calls this: nobody else draws. */
int fx_z63_menu_open(void) {
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !atomic_load_explicit(&s->menu_attached, memory_order_acquire)) return 0;
    const FxNativePage *page = fx_port_hal()->ui.current_page();
    if (!page) return 0;
    if (fs->catalog_menu && page == &fs->catalog_menu->page) return 1;
    if (page == &fs->own_menu.page || page == &fs->list_menus[0].page || page == &fs->list_menus[1].page) return 1;
    for (uint32_t i = 0u; i < 6u; ++i)
        if (page == &fs->cat_menus[i].page) return 1;
    return 0;
}

void fx_z63_menu_repaint(void) {
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !atomic_load_explicit(&fs->menu2.redraw, memory_order_acquire) || !fx_z63_menu_open() ||
        atomic_load_explicit(&fs->menu2.menu_task, memory_order_acquire) != current_task())
        return;
    atomic_store_explicit(&fs->menu2.redraw, 0u, memory_order_release);
    FxNativePage *cur = (FxNativePage *)fx_port_hal()->ui.current_page();
    fx_z63_catalog_sync_page(s, fs, cur, fx_port_make_menu_profile(s, 0, 0, 0).stay);
    fx_port_refresh_page(s, cur);
}

static uint32_t dev_mode_toggle_action(void *p) {
    (void)p; FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    (void)fx_z63_gate_set_dev_mode(s, !atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire));
    if (fs->cat_built[5]) fx_port_refresh_page(s, &fs->cat_menus[5].page);
    return 1u;
}
static uint32_t restore_factory_action(void *p) {
    (void)p; FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    (void)fx_z63_gate_restore_factory(s);
    if (fs->cat_built[5]) fx_port_refresh_page(s, &fs->cat_menus[5].page);
    return 1u;
}

#ifdef FX_Z502_ENGLISH_FALLBACK
static uint32_t hot_reload_action(void *p) {
    (void)p; FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    atomic_store_explicit(&fs->menu2.menu_task, current_task(), memory_order_release);
    (void)fx_z502_hot_request(s, FX_Z502_HOT_MODE_RELOAD, 0);
    if (fs->cat_built[5]) fx_port_refresh_page(s, &fs->cat_menus[5].page);
    return 1u;
}
#endif

#ifdef Z502_LUT_PAIR
static uint32_t lut_pair_action(void *p) {
    (void)p; FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    atomic_store_explicit(&fs->menu2.menu_task, current_task(), memory_order_release);
    fx_z502_lut_pair_next();
    if (fs->cat_built[5]) fx_port_refresh_page(s, &fs->cat_menus[5].page);
    return 1u;
}
#endif

static uint32_t gated_usb_toggle(void *p) {
    FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire)) return 1u;
#ifdef FX_Z502_ENGLISH_FALLBACK
    FxPtp *ptp = fx_port_core_ptp(s);
    if (ptp && !atomic_load_explicit(&ptp->enabled, memory_order_acquire)) fx_z502_fdbg_maybe_attach_buffers(s);
#endif
    uint32_t r = fx_port_usb_toggle(p);
    if (fs->cat_built[5]) fx_port_refresh_page(s, &fs->cat_menus[5].page);
    return r;
}
static uint32_t cat_debug_refresh(uint32_t (*fn)(void *), void *p) {
    FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    uint32_t r = fn(p);
    if (fs && fs->cat_built[5]) fx_port_refresh_page(s, &fs->cat_menus[5].page);
    return r;
}
static uint32_t cat_enable_action(void *p) { return cat_debug_refresh(fx_port_enable_toggle, p); }
static uint32_t cat_reset_action(void *p) { return cat_debug_refresh(fx_port_reset_settings, p); }
#ifdef FX_CARD_PORT_INPUTS
static uint32_t cat_safe_fmt_action(void *p) {
    FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    uint32_t r = fx_port_safe_format_toggle(p);
    if (fs && fs->cat_built[3]) fx_port_refresh_page(s, &fs->cat_menus[3].page);
    return r;
}
static uint32_t cat_clear_nvm_action(void *p) { return cat_debug_refresh(fx_port_clear_nvm_action, p); }
#endif

static uint32_t m2_row_action(void *p) {
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    const FxNativePage *cur = fx_port_hal()->ui.current_page();
    if (!cur) return 1u;
    uint32_t idx = fx_native_page_row_index(cur);
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)cur->descriptor;
    if (!d || idx >= d->count) return 1u;
    const FxNativeRow *rows = (const FxNativeRow *)d->rows;
    uint32_t row_id = rows[idx].word[6];
    (void)p;
    if (row_id < Z63_ROW_M2_BASE || row_id >= Z63_ROW_M2_BASE + Z63_MENU2_SLOTS)
        return 1u;
    uint32_t m2_idx = fx_z63_menu2_resolve_idx(fs, row_id - Z63_ROW_M2_BASE);
    FxZ63Menu2Slot *sl = &fs->menu2.slots[m2_idx];
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    if (!sl->in_use || !sl->enabled) return 1u;
    atomic_store_explicit(&fs->menu2.menu_task, current_task(), memory_order_release);
    if (m2_idx < cat_n) {
        if (atomic_load_explicit(&fs->menu2.cat_state[m2_idx], memory_order_acquire) == Z63_CAT_RUNNING) {
            uint32_t live_idx = fx_z63_catalog_live_slot(fs, m2_idx);
            if (live_idx < Z63_MENU2_SLOTS) {
                fx_z63_catalog_sync_page(s, fs, (FxNativePage *)cur,
                                         fx_port_make_menu_profile(s, 0, 0, 0).stay);
                m2_idx = live_idx;
                sl = &fs->menu2.slots[live_idx];
            } else {
                return 1u;
            }
        } else {
            fx_z63_catalog_toggle(s, m2_idx, 0);
            fx_port_refresh_page(s, (FxNativePage *)cur);
            return 1u;
        }
    }
    if (sl->control == FX_Z63_MENU2_CONTROL_TOGGLE) {
        sl->value = sl->value ? 0u : 1u;
        fx_z63_menu2_push_event(sl, 1u, sl->value);
    } else if (sl->control == FX_Z63_MENU2_CONTROL_CHOICE && sl->option_count > 1u) {
        sl->value = (sl->value + 1u) % sl->option_count;
        fx_z63_menu2_push_event(sl, 1u, sl->value);
    } else if (sl->control == FX_Z63_MENU2_CONTROL_ACTION || sl->control == FX_Z63_MENU2_CONTROL_RADIO) {
        fx_z63_menu2_push_event(sl, 1u, sl->value);
    } else if (sl->control == FX_Z63_MENU2_CONTROL_SUBPAGE) {
        fs->menu2.own_page_owner = sl->owner;
        fs->menu2.own_title = Z63_TEXT_M2_BASE + m2_idx * Z63_TEXT_M2_STRIDE;
        fs->menu2.own_parent = cur->identity >> 16;
        /* Mark for in-place refresh: a published page must never be cleared. */
        atomic_store_explicit(&fs->own_stale, 1u, memory_order_release);
        return 1u;
    } else if (sl->control == FX_Z63_MENU2_CONTROL_LIST) {
        fs->menu2.list_slot_idx = m2_idx;
        fs->menu2.list_page = 0u;
        fs->menu2.list_parent = cur->identity >> 16;
        atomic_store_explicit(&fs->list_built, 0u, memory_order_release);
        return 1u;
    }
    fx_port_refresh_page(s, (FxNativePage *)cur);
    return 1u;
}

static uint32_t list_step(int delta) {
    FxPortState *s = fx_port_state();
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    FxZ63Menu2Slot *sl = &fs->menu2.slots[fs->menu2.list_slot_idx];
    uint32_t pages = (sl->list_total + Z63_LIST_PAGE_ITEMS - 1u) / Z63_LIST_PAGE_ITEMS;
    if (!pages) return 1u;
    if (delta < 0 && fs->menu2.list_page > 0u) --fs->menu2.list_page;
    else if (delta > 0 && fs->menu2.list_page + 1u < pages) ++fs->menu2.list_page;
    atomic_store_explicit(&fs->list_built, 0u, memory_order_release);
    return 1u;
}

static uint32_t list_prev_action(void *p) { (void)p; return list_step(-1); }
static uint32_t list_next_action(void *p) { (void)p; return list_step(1); }
static uint32_t list_item_action(void *p) {
    (void)p; FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 1u;
    const FxNativePage *cur = fx_port_hal()->ui.current_page();
    if (!cur) return 1u;
    uint32_t row_idx = fx_native_page_row_index(cur);
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)cur->descriptor;
    if (!d || row_idx >= d->count) return 1u;
    uint32_t row_id = ((const FxNativeRow *)d->rows)[row_idx].word[6];
    if (row_id < Z63_ROW_LIST_BASE || row_id >= Z63_ROW_LIST_BASE + FX_Z63_MENU2_LIST_MAX) return 1u;
    uint32_t item = row_id - Z63_ROW_LIST_BASE;
    FxZ63Menu2Slot *sl = &fs->menu2.slots[fs->menu2.list_slot_idx];
    if (sl->in_use && item < sl->list_total) {
        atomic_store_explicit(&fs->menu2.menu_task, current_task(), memory_order_release);
        sl->list_selected = item; sl->value = item;
        fx_z63_menu2_push_event(sl, 1u, item);
        fx_port_refresh_page(s, (FxNativePage *)cur);
    }
    return 1u;
}

static FxNativeMenuProfile z63_profile(FxPortState *s, const FxNativePage *parent, uint64_t back) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    return fx_port_make_menu_profile(s, parent, &fs->donor_row, back);
}

static void fill_callbacks(uintptr_t cb[5]) {
    const FxPortHal *hal = fx_port_hal();
    uintptr_t close_cb = hal->menu.page_close_cb ? hal->menu.page_close_cb : (uintptr_t)fx_port_noop;
    cb[0] = (uintptr_t)fx_port_page_opened; cb[1] = (uintptr_t)fx_native_ui_page_close;
    cb[2] = close_cb; cb[3] = (uintptr_t)fx_port_noop; cb[4] = (uintptr_t)fx_port_noop;
}
int fx_z63_override_core_menu(FxPortState *s, const FxNativeMenuProfile *profile,
                              const uintptr_t callbacks[5], FxNativeEntry *out,
                              uint32_t capacity, uint32_t *count_out) {
    (void)callbacks; FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || capacity < 7u) return 0;
    fs->donor_row = *profile->row; uint32_t n = 0u;
    out[n++] = (FxNativeEntry){Z63_TEXT_CAT_PHOTO, Z63_ROW_CAT_PHOTO, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_CAT_PHOTO};
    out[n++] = (FxNativeEntry){Z63_TEXT_CAT_VIDEO, Z63_ROW_CAT_VIDEO, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_CAT_VIDEO};
    out[n++] = (FxNativeEntry){Z63_TEXT_CAT_ASSIST, Z63_ROW_CAT_ASSIST, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_CAT_ASSIST};
    out[n++] = (FxNativeEntry){Z63_TEXT_CAT_FOCUS, Z63_ROW_CAT_FOCUS, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_CAT_FOCUS};
    out[n++] = (FxNativeEntry){Z63_TEXT_CAT_SYSTEM, Z63_ROW_CAT_SYSTEM, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_CAT_SYSTEM};
    out[n++] = (FxNativeEntry){Z63_TEXT_CAT_DEBUG, Z63_ROW_CAT_DEBUG, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_CAT_DEBUG};
    out[n++] = (FxNativeEntry){Z63_TEXT_ABOUT_ENTRY, Z63_ROW_ABOUT, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_ABOUT};
    *count_out = n; return 1;
}

static uint32_t append_m2_entries(FxZ63FeatureState *fs, const FxNativeMenuProfile *profile,
                                  FxZ63Menu2Slot **slots, uint32_t slot_n,
                                  FxNativeEntry *entries, uint32_t cap) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < slot_n && n < cap; ++i) {
        FxZ63Menu2Slot *sl = slots[i];
        uint32_t idx = m2_slot_index(fs, sl);
        uint32_t is_sub = (sl->control == FX_Z63_MENU2_CONTROL_SUBPAGE ||
                           sl->control == FX_Z63_MENU2_CONTROL_LIST);
        uint64_t next = (sl->control == FX_Z63_MENU2_CONTROL_SUBPAGE) ? Z63_PAGE_OWN :
                        (sl->control == FX_Z63_MENU2_CONTROL_LIST) ? Z63_PAGE_LIST : profile->stay;
        entries[n++] = (FxNativeEntry){Z63_TEXT_M2_BASE + idx * Z63_TEXT_M2_STRIDE,
                                       Z63_ROW_M2_BASE + idx, is_sub, 0u,
                                       (uintptr_t)m2_row_action, next};
    }
    return n;
}

static int page_in_use(const FxNativePage *page) {
    return page->unknown[2] != 0u || fx_port_hal()->ui.current_page() == page;
}

static FxNativePage *build_category_page(FxPortState *s, FxZ63FeatureState *fs, uint32_t cat_idx) {
    static const struct { uint32_t page_id, title_id, place; } k_cats[6] = {
        {Z63_PAGE_CAT_PHOTO,  Z63_TEXT_CAT_PHOTO,  FX_Z63_MENU_PLACE_CAT_PHOTO},
        {Z63_PAGE_CAT_VIDEO,  Z63_TEXT_CAT_VIDEO,  FX_Z63_MENU_PLACE_CAT_VIDEO},
        {Z63_PAGE_CAT_FOCUS,  Z63_TEXT_CAT_FOCUS,  FX_Z63_MENU_PLACE_CAT_FOCUS},
        {Z63_PAGE_CAT_SYSTEM, Z63_TEXT_CAT_SYSTEM, FX_Z63_MENU_PLACE_CAT_SYSTEM},
        {Z63_PAGE_CAT_ASSIST, Z63_TEXT_CAT_ASSIST, FX_Z63_MENU_PLACE_CAT_ASSIST},
        {Z63_PAGE_CAT_DEBUG,  Z63_TEXT_CAT_DEBUG,  FX_Z63_MENU_PLACE_CAT_DEBUG},
    };
    if (cat_idx >= 6u) return 0;
    FxNativeMenu *menu = &fs->cat_menus[cat_idx];
    uint32_t page_id = k_cats[cat_idx].page_id;
    uint32_t title_id = k_cats[cat_idx].title_id;
    FxNativeMenuProfile profile = z63_profile(s, &fx_port_core_menu(s)->page, FX_PORT_FENESTRA_ID);
    FxNativeEntry entries[FX_NATIVE_ROWS];
    uint32_t n = 0u;
    FxZ63Menu2Slot *slots[Z63_MENU2_SLOTS];
    uint32_t sn = fx_z63_menu2_place_slots(fs, k_cats[cat_idx].place, slots, Z63_MENU2_SLOTS);
    if (sn == Z63_MENU2_BUSY) {
        /* Rows unknown: keep the ones on a built page, and stay stale either way. */
        atomic_fetch_or_explicit(&fs->cat_stale, (uint8_t)(1u << cat_idx), memory_order_acq_rel);
        if (fs->cat_built[cat_idx]) return 0;
        sn = 0u;
    }
    n += append_m2_entries(fs, &profile, slots, sn, entries, FX_NATIVE_ROWS - 12u);
    if (cat_idx == 3u) {
        if (atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire) > 0u)
            entries[n++] = (FxNativeEntry){Z63_TEXT_CATALOG_ENTRY, Z63_ROW_CATALOG_ENTRY, 1u, 0u, (uintptr_t)fx_port_noop, Z63_PAGE_CATALOG};
#ifdef FX_CARD_PORT_INPUTS
        entries[n++] = (FxNativeEntry){FX_PORT_TEXT_BASE + 23u, 0x7ff8u, 0u, 1u, (uintptr_t)cat_safe_fmt_action, profile.stay};
#endif
        if (!n)
            entries[n++] = (FxNativeEntry){Z63_TEXT_EMPTY, Z63_ROW_EMPTY, 0u, 0u, (uintptr_t)fx_port_noop, profile.stay};
    } else if (cat_idx == 5u) {
        entries[n++] = (FxNativeEntry){Z63_TEXT_STATUS, Z63_ROW_STATUS, 0u, 0u, (uintptr_t)fx_port_noop, profile.stay};
        entries[n++] = (FxNativeEntry){FX_PORT_TEXT_BASE + 11u, 0x7ff4u, 1u, 0u, (uintptr_t)fx_port_manage_modules, FX_NATIVE_MANAGER_PAGE_BASE};
#ifdef FX_Z502_ENGLISH_FALLBACK
        entries[n++] = (FxNativeEntry){Z63_TEXT_HOT_RELOAD, Z63_ROW_HOT_RELOAD, 0u, 0u, (uintptr_t)hot_reload_action, profile.stay};
#endif
        entries[n++] = (FxNativeEntry){FX_PORT_TEXT_BASE + 12u, 0x7ff5u, 0u, 1u, (uintptr_t)cat_enable_action, profile.stay};
        entries[n++] = (FxNativeEntry){Z63_TEXT_DEV_MODE, Z63_ROW_DEV_MODE, 0u, 0u, (uintptr_t)dev_mode_toggle_action, profile.stay};
#ifdef Z502_LUT_PAIR
        entries[n++] = (FxNativeEntry){Z63_TEXT_LUT_PAIR, Z63_ROW_LUT_PAIR, 0u, 0u, (uintptr_t)lut_pair_action, profile.stay};
        entries[n++] = (FxNativeEntry){Z63_TEXT_LUT_POWER, Z63_ROW_LUT_POWER, 0u, 0u, (uintptr_t)fx_port_noop, profile.stay};
#endif
        entries[n++] = (FxNativeEntry){FX_PORT_TEXT_BASE + 20u, 0x7ff7u, 0u, 1u, (uintptr_t)gated_usb_toggle, profile.stay};
#ifdef FX_CARD_PORT_INPUTS
        entries[n++] = (FxNativeEntry){FX_PORT_TEXT_BASE + 2u, 0x7ffau, 0u, 1u, (uintptr_t)fx_port_noop, profile.stay};
        entries[n++] = (FxNativeEntry){FX_PORT_TEXT_BASE + 7u, 0x7ffbu, 0u, 0u, (uintptr_t)cat_clear_nvm_action, profile.stay};
#endif
        entries[n++] = (FxNativeEntry){Z63_TEXT_RESTORE, Z63_ROW_RESTORE, 0u, 0u, (uintptr_t)restore_factory_action, profile.stay};
        entries[n++] = (FxNativeEntry){FX_PORT_TEXT_BASE + 16u, 0x7ff9u, 0u, 0u, (uintptr_t)cat_reset_action, profile.stay};
    } else if (!n) {
        entries[n++] = (FxNativeEntry){Z63_TEXT_EMPTY, Z63_ROW_EMPTY, 0u, 0u, (uintptr_t)fx_port_noop, profile.stay};
    }
    uintptr_t cb[5];
    fill_callbacks(cb);
    if (fs->cat_built[cat_idx])
        return fx_z63_menu_refresh(menu, &profile, page_id, title_id, entries, n, 0) == FX_OK
                   ? &menu->page : 0;
    memset(menu, 0, sizeof(*menu));
    if (fx_native_menu_build(menu, &profile, page_id, title_id, entries, n, cb) != FX_OK)
        return 0;
    fs->cat_built[cat_idx] = 1u;
    return &menu->page;
}

static FxNativePage *build_own_page(FxPortState *s, FxZ63FeatureState *fs) {
    const uint32_t back = fs->menu2.own_parent ? fs->menu2.own_parent : FX_PORT_FENESTRA_ID;
    FxNativeMenuProfile profile = z63_profile(s, &fx_port_core_menu(s)->page, back);
    FxZ63Menu2Slot *slots[Z63_MENU2_SLOTS];
    uint32_t sn = fx_z63_menu2_own_slots(fs, fs->menu2.own_page_owner, slots, Z63_MENU2_SLOTS);
    if (sn == Z63_MENU2_BUSY) {
        atomic_store_explicit(&fs->own_stale, 1u, memory_order_release);
        if (fs->own_built) return 0;
        sn = 0u;
    }
    FxNativeEntry entries[FX_NATIVE_ROWS];
    uint32_t n = append_m2_entries(fs, &profile, slots, sn, entries, FX_NATIVE_ROWS - 2u);
    int show_sub = n && fx_z63_append_sub_controls(s, fs, fs->menu2.own_page_owner, profile.stay, back, entries, &n);
    const uint32_t title = show_sub ? Z63_TEXT_SUB_TITLE
                                    : (fs->menu2.own_title ? fs->menu2.own_title : FX_PORT_TEXT_BASE);
    if (!n) entries[n++] = (FxNativeEntry){Z63_TEXT_EMPTY, Z63_ROW_EMPTY, 0u, 0u, (uintptr_t)fx_port_noop, profile.stay};
    uintptr_t cb[5];
    fill_callbacks(cb);
    if (fs->own_built) {
        int owner_changed = (fs->own_last_owner != fs->menu2.own_page_owner);
        if (fx_z63_menu_refresh(&fs->own_menu, &profile, Z63_PAGE_OWN, title,
                                entries, n, owner_changed) != FX_OK)
            return 0;
        fs->own_last_owner = fs->menu2.own_page_owner;
        return &fs->own_menu.page;
    }
    memset(&fs->own_menu, 0, sizeof(fs->own_menu));
    if (fx_native_menu_build(&fs->own_menu, &profile, Z63_PAGE_OWN, title, entries, n, cb) != FX_OK)
        return 0;
    fs->own_last_owner = fs->menu2.own_page_owner;
    fs->own_built = 1u;
    return &fs->own_menu.page;
}

/* Each of the two buffers has its own page ID, and Previous/Next go to the other one. The camera ignores a row that
 * leads to the page it is on, so with one ID for both the list stayed on its first page. */
static FxNativePage *build_list_page(FxPortState *s, FxZ63FeatureState *fs, uint32_t which) {
    const uint32_t other = which ? Z63_PAGE_LIST : Z63_PAGE_LIST_ALT;
    FxZ63Menu2Slot *sl = &fs->menu2.slots[fs->menu2.list_slot_idx];
    uint32_t back = fs->menu2.list_parent ? fs->menu2.list_parent : FX_PORT_FENESTRA_ID;
    FxNativeMenuProfile profile = z63_profile(s, &fx_port_core_menu(s)->page, back);
    FxNativeEntry entries[FX_NATIVE_ROWS];
    uint32_t n = 0u, start = fs->menu2.list_page * Z63_LIST_PAGE_ITEMS;
    if (start > 0u)
        entries[n++] = (FxNativeEntry){Z63_TEXT_LIST_PREV, Z63_ROW_LIST_PREV, 0u, 0u, (uintptr_t)list_prev_action, other};
    for (uint32_t i = start; i < sl->list_total && i < start + Z63_LIST_PAGE_ITEMS && n < FX_NATIVE_ROWS - 1u; ++i)
        entries[n++] = (FxNativeEntry){Z63_TEXT_LIST_BASE + i, Z63_ROW_LIST_BASE + i, 0u, 0u, (uintptr_t)list_item_action, profile.stay};
    if (start + Z63_LIST_PAGE_ITEMS < sl->list_total)
        entries[n++] = (FxNativeEntry){Z63_TEXT_LIST_NEXT, Z63_ROW_LIST_NEXT, 0u, 0u, (uintptr_t)list_next_action, other};
    int show_sub = (sl->in_use && fs->menu2.list_parent != Z63_PAGE_OWN) &&
                   fx_z63_append_sub_controls(s, fs, sl->owner, profile.stay, back, entries, &n);
    if (!n)
        entries[n++] = (FxNativeEntry){Z63_TEXT_EMPTY, Z63_ROW_LIST_BACK, 0u, 0u, (uintptr_t)fx_port_noop, profile.stay};
    uint32_t title_id = show_sub ? Z63_TEXT_SUB_TITLE
                                 : (Z63_TEXT_M2_BASE + fs->menu2.list_slot_idx * Z63_TEXT_M2_STRIDE);
    uintptr_t cb[5];
    fill_callbacks(cb);
    FxNativeMenu *menu = &fs->list_menus[which];
    if (page_in_use(&menu->page)) return menu->page.identity ? &menu->page : 0;
    const uint32_t page_id = which ? Z63_PAGE_LIST_ALT : Z63_PAGE_LIST;
    /* A buffer that was returned to the engine before keeps its widget
     * pointers: refresh it in place instead of clearing it. A reused buffer
     * opens at the top row like a fresh build. */
    FxResult built;
    if (menu->page.identity) {
        built = fx_z63_menu_refresh(menu, &profile, page_id, title_id, entries, n, 1);
    } else {
        built = fx_native_menu_build(menu, &profile, page_id, title_id, entries, n, cb);
    }
    if (built != FX_OK)
        return 0;
    atomic_store_explicit(&fs->list_active, (uint8_t)which, memory_order_release);
    atomic_store_explicit(&fs->list_built, 1u, memory_order_release);
    return &menu->page;
}

static FxNativePage *build_about_page(FxPortState *s, FxZ63FeatureState *fs) {
    if (fs->about_built) return &fs->about_menu.page;
    FxNativeMenuProfile profile = z63_profile(s, &fx_port_core_menu(s)->page, FX_PORT_FENESTRA_ID);
    FxNativeEntry entries[Z63_ABOUT_ROWS];
    for (uint32_t i = 0u; i < Z63_ABOUT_ROWS; ++i)
        entries[i] = (FxNativeEntry){Z63_TEXT_ABOUT_ROWS + i * 2u, Z63_ROW_ABOUT_BASE + i,
                                     0u, 0u, (uintptr_t)fx_port_noop, profile.stay};
    uintptr_t cb[5];
    fill_callbacks(cb);
    memset(&fs->about_menu, 0, sizeof(fs->about_menu));
    /* Intentionally NOT registered in FxTextRegions so Chinese renders in ZH_CN font. */
    if (fx_native_menu_build(&fs->about_menu, &profile, Z63_PAGE_ABOUT, Z63_TEXT_ABOUT_ENTRY,
                             entries, Z63_ABOUT_ROWS, cb) != FX_OK)
        return 0;
    for (uint32_t i = 0u; i < Z63_ABOUT_ROWS; ++i)
        fs->about_menu.rows[i].word[1] = Z63_TEXT_ABOUT_ROWS + i * 2u + 1u;
    fs->about_built = 1u;
    return &fs->about_menu.page;
}

static FxNativePage *refresh_cat_page(FxPortState *s, FxZ63FeatureState *fs, uint32_t c) {
    FxNativeMenu *menu = &fs->cat_menus[c];
    uint8_t bit = (uint8_t)(1u << c);
    uint8_t stale = atomic_load_explicit(&fs->cat_stale, memory_order_acquire);
    if (fs->cat_built[c] && (!(stale & bit) || page_in_use(&menu->page))) {
        fx_z63_catalog_sync_page(s, fs, &menu->page, fx_port_make_menu_profile(s, 0, 0, 0).stay);
        return &menu->page;
    }
    /* First build zeroes a never-published page; later refreshes keep every
     * engine-owned byte. On failure the stale bit is set again for the next lookup. */
    atomic_fetch_and_explicit(&fs->cat_stale, (uint8_t)~bit, memory_order_acq_rel);
    if (!build_category_page(s, fs, c))
        atomic_fetch_or_explicit(&fs->cat_stale, bit, memory_order_acq_rel);
    return fs->cat_built[c] ? &menu->page : 0;
}

static FxNativePage *refresh_own_page(FxPortState *s, FxZ63FeatureState *fs) {
    FxNativeMenu *menu = &fs->own_menu;
    uint8_t stale = atomic_load_explicit(&fs->own_stale, memory_order_acquire);
    if (fs->own_built && (!stale || page_in_use(&menu->page))) return &menu->page;
    atomic_store_explicit(&fs->own_stale, 0u, memory_order_release);
    if (!build_own_page(s, fs))
        atomic_store_explicit(&fs->own_stale, 1u, memory_order_release);
    return fs->own_built ? &menu->page : 0;
}

static FxNativePage *refresh_catalog_page(FxPortState *s, FxZ63FeatureState *fs) {
    FxNativeMenuProfile profile = z63_profile(s, &fx_port_core_menu(s)->page, Z63_PAGE_CAT_SYSTEM);
    uintptr_t cb[5];
    fill_callbacks(cb);
    return fx_z63_catalog_page(s, fs, &profile, cb);
}

FxNativePage *fx_z63_lookup_page(FxPortState *s, uint32_t group, uint32_t id, int *handled) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || group != 2u) return 0;
    id &= 65535u;
    if (atomic_exchange_explicit(&fs->menu2.dirty, 0u, memory_order_acq_rel)) {
        /* Plugin tasks only set dirty; the GUI task refreshes in place below. */
        atomic_store_explicit(&fs->cat_stale, 0x3fu, memory_order_release);
        atomic_store_explicit(&fs->own_stale, 1u, memory_order_release);
        atomic_store_explicit(&fs->catalog_stale, 1u, memory_order_release);
    }
    if (id >= Z63_PAGE_CAT_PHOTO && id <= Z63_PAGE_CAT_SYSTEM) {
        *handled = 1;
        return refresh_cat_page(s, fs, id - Z63_PAGE_CAT_PHOTO);
    }
    if (id == Z63_PAGE_CAT_ASSIST || id == Z63_PAGE_CAT_DEBUG) {
        *handled = 1;
        return refresh_cat_page(s, fs, (id == Z63_PAGE_CAT_ASSIST) ? 4u : 5u);
    }
    if (id == Z63_PAGE_OWN) {
        *handled = 1;
        return refresh_own_page(s, fs);
    }
    if (id == Z63_PAGE_LIST || id == Z63_PAGE_LIST_ALT) {
        *handled = 1;
        const uint32_t which = id == Z63_PAGE_LIST_ALT;
        FxNativePage *page = &fs->list_menus[which].page;
        if (atomic_load_explicit(&fs->list_built, memory_order_acquire) &&
            (atomic_load_explicit(&fs->list_active, memory_order_acquire) & 1u) == which)
            return page;
        /* never rebuild what is on the screen: it stays until the other page has opened */
        return fx_port_hal()->ui.current_page() == page ? page : build_list_page(s, fs, which);
    }
    if (id == Z63_PAGE_ABOUT) {
        *handled = 1;
        return build_about_page(s, fs);
    }
    if (id == Z63_PAGE_CATALOG) {
        *handled = 1;
        return refresh_catalog_page(s, fs);
    }
    return 0;
}

uint32_t fx_z63_row_value(FxPortState *s, const FxNativePage *page, uint32_t row_id,
                          int *enabled, int *handled) {
    (void)page;
    FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs) return 0u;
    int master_on = atomic_load_explicit(&fs->gate.master_on, memory_order_acquire) != 0u;
    int dev_on = atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire) != 0u;
    if (row_id == Z63_ROW_STATUS) { *enabled = 0; *handled = 1; return 0u; }
    if (row_id == Z63_ROW_DEV_MODE) { *enabled = master_on; *handled = 1; return 0u; }
#ifdef FX_Z502_ENGLISH_FALLBACK
    if (row_id == Z63_ROW_HOT_RELOAD) { *enabled = master_on; *handled = 1; return 0u; }
#endif
#ifdef Z502_LUT_PAIR
    if (row_id == Z63_ROW_LUT_PAIR) { *enabled = master_on; *handled = 1; return 0u; }
    if (row_id == Z63_ROW_LUT_POWER) { *enabled = 0; *handled = 1; return 0u; }
#endif
    if (row_id == 0x7ff7u) {
        *enabled = master_on && dev_on && fx_port_menu_ptp_active();
        *handled = 1;
        return FX_PORT_TEXT_BASE + (atomic_load(&fx_port_core_ptp(s)->enabled) ? 14u : 15u);
    }
    if (row_id == Z63_ROW_CATALOG_ENTRY ||
        row_id == Z63_ROW_SUB_AUTOSTART || row_id == Z63_ROW_SUB_UNLOAD ||
        (row_id >= Z63_ROW_CATALOG_BASE && row_id < Z63_ROW_CATALOG_BASE + Z63_MENU2_SLOTS)) {
        *enabled = master_on;
        *handled = 1;
        return 0u;
    }
    if (row_id >= Z63_ROW_M2_BASE && row_id < Z63_ROW_M2_BASE + Z63_MENU2_SLOTS) {
        const FxZ63Menu2Slot *sl = &fs->menu2.slots[fx_z63_menu2_resolve_idx(fs, row_id - Z63_ROW_M2_BASE)];
        *enabled = master_on && sl->in_use && sl->enabled &&
                   sl->control != FX_Z63_MENU2_CONTROL_STATUS;
        *handled = 1;
        return 0u;
    }
    return 0u;
}
