"""Host regression tests for Z50II Z63-derived menu pages staying live.

The camera's menu engine stores widget pointers and row state inside
FxNativePage when it enters a page and dereferences them on later key presses.
A plugin update must therefore never clear a published page: category, own,
list and about pages are refreshed in place via fx_native_menu_refresh while
every engine-owned byte stays untouched.
"""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

STUB_PROFILE = r'''
#ifndef FX_PLATFORM_PORT_PROFILE_H
#define FX_PLATFORM_PORT_PROFILE_H
#include <stdint.h>
#define FX_PORT_CARD_READ ((uintptr_t)0)
#define FX_PORT_CARD_WRITE ((uintptr_t)0)
#define FX_PORT_CARD_CLOSE ((uintptr_t)0)
#define FX_PORT_CARD_DIR_OPEN ((uintptr_t)0)
#define FX_PORT_CARD_DIR_CLOSE ((uintptr_t)0)
#define FX_PORT_CARD_DIR_NEXT ((uintptr_t)0)
#define FX_PORT_CARD_OPEN ((uintptr_t)0)
#define FX_PORT_CARD_UNLINK ((uintptr_t)0)
#define FX_PORT_CARD_RENAME ((uintptr_t)0)
#define FX_PORT_HEAP_ALLOCATE ((uintptr_t)0)
#define FX_PORT_HEAP_RELEASE ((uintptr_t)0)
#define FX_PORT_TASK_DELAY ((uintptr_t)0)
#define FX_PORT_SETUP_PAGE_ID 663u
#define FX_PORT_SETUP_STOCK_ROW_COUNT 50u
#define FX_PORT_SETUP_TEMPLATE_ROW_INDEX 47u
#define FX_PORT_STOCK_TEXT_COUNT 3028u
#define FX_PORT_STOCK_LANGUAGE_COUNT 29u
#define FX_PORT_SETUP_DESCRIPTOR 0u
#define FX_PORT_FONT_MAP_ROOT 0u
#define FX_PORT_TEXT_ATTR_ROOT 0u
#define FX_PORT_MENU_NAV_TABLE 0u
#define FX_PORT_MENU_STAY_SELECTOR 0u
#define FX_PORT_GUI_MUTEX 0u
#define FX_PORT_GUI_LOCK_FN 0u
#define FX_PORT_GUI_UNLOCK_FN 0u
#define FX_PORT_GUI_FIND_ROW 0u
#define FX_PORT_GUI_ROW_CHILD 0u
#define FX_PORT_GUI_MARK_DIRTY 0u
#define FX_PORT_GUI_VALUE_CHILD_ID 0u
#define FX_PORT_GUI_COMPOSITOR_SUBMIT 0u
#define FX_PORT_GUI_COMPOSITOR_CTX 0u
#define FX_PORT_DDR_MIN 0u
#define FX_PORT_DDR_MAX UINT64_MAX
#define FX_TARGET_MODEL "Nikon Z50II"
#define FX_TARGET_VERSION "C 1.03"
#define FX_TARGET_RECORD_IDENTITY 502103u
#define FX_TARGET_BOOT_DRIVE 'A'
#endif
'''

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/platform/z63_c201/z63_features.h"

static FxPortState g_port;
static FxZ63FeatureState g_fs;
static FxPtp g_ptp;
static FxNativeMenu g_core;
static FxNativePage g_tmpl;
static FxNativeDescriptor g_tmpl_desc;
static uint8_t g_tmpl_header[340];
static FxNativeRow g_tmpl_row;
static FxNativeEvent g_nav[FX_NATIVE_EVENTS];
static uintptr_t g_tmpl_cb[5] = {0x111u, 0x222u, 0x40bu, 0x444u, 0x555u};
static FxNativePage *g_cur_page;
static uint32_t g_refresh_calls;
static FxNativePage *g_refresh_last;
static uint32_t g_opened_calls;
static FxNativePage *g_opened_last;

static uint32_t sentinel_action(void *p) { (void)p; return 1u; }

FxPortState *fx_port_state(void) { return &g_port; }
void fx_z63_menu_vg_attach_page(FxNativePage *page) { (void)page; }
void fx_z63_menu_vg_detach_page(FxNativePage *page) { (void)page; }
void *fx_port_allocate(uint32_t n) { return calloc(1u, n); }
void fx_port_release(void *p) { free(p); }
FxPtp *fx_port_core_ptp(FxPortState *s) { (void)s; return &g_ptp; }
FxNativeMenu *fx_port_core_menu(FxPortState *s) { (void)s; return &g_core; }
const FxNativeEvent *fx_port_nav_table(const FxPortState *s) { (void)s; return g_nav; }
FxWorkerWait *fx_port_core_loader_wait(FxPortState *s) { (void)s; return 0; }
void fx_worker_wait_signal(void *w) { (void)w; }
FxResult fx_port_loader_demand_load(FxPortState *s, uint32_t slot) { (void)s; (void)slot; return FX_OK; }
FxResult fx_port_loader_demand_unload(FxPortState *s, uint32_t slot) { (void)s; (void)slot; return FX_OK; }
uint32_t fx_port_worker_phase(const FxPortModuleWorker *w) { (void)w; return 0u; }
int fx_z63_menu2_lock(FxZ63Menu2State *m, uint32_t spins) { (void)m; (void)spins; return 1; }
void fx_z63_menu2_unlock(FxZ63Menu2State *m) { (void)m; }
uint32_t fx_port_noop(void *p) { (void)p; return 1u; }
uint32_t fx_port_manage_modules(void *p) { (void)p; return 1u; }
int fx_port_menu_ptp_active(void) { return 1; }
uint32_t fx_port_enable_toggle(void *p) { (void)p; return 1u; }
uint32_t fx_port_reset_settings(void *p) { (void)p; return 1u; }
uint32_t fx_port_usb_toggle(void *p) { (void)p; return 1u; }
uint32_t fx_port_safe_format_toggle(void *p) { (void)p; return 1u; }
uint32_t fx_port_clear_nvm_action(void *p) { (void)p; return 1u; }
int fx_z63_gate_set_dev_mode(FxPortState *s, int on) { (void)s; (void)on; return 0; }
int fx_z63_gate_restore_factory(FxPortState *s) { (void)s; return 0; }
void fx_z63_gate_boot_from_card(FxPortState *s) { (void)s; }
uint32_t fx_native_ui_page_close(void *page) { (void)page; return 1u; }
void fx_port_refresh_page(FxPortState *s, FxNativePage *page) {
    (void)s;
    ++g_refresh_calls;
    g_refresh_last = page;
}
uint32_t fx_port_page_opened(void *context) {
    ++g_opened_calls;
    g_opened_last = (FxNativePage *)context;
    return 1u;
}
static void *stub_current_page(void) { return g_cur_page; }
static const FxPortHal g_hal = {
    .menu = {
        .state_magic = UINT32_C(0x465a354d), .nav_terminal = 0x3f7u, .nav_back_event = 0x2b1u,
        .nav_select_events = {0x2b2u, 0x2b7u, 0x2cbu, 0x2dau},
        .page_close_cb = 0x9001u, .setup_row_id_fenestra = 0x7ff0u, .setup_row_id_wonder = 0u,
        .feature_text_slots = 544u,
    },
    .ui = {.current_page = stub_current_page},
};
const FxPortHal *fx_port_hal(void) { return &g_hal; }

FxNativeMenuProfile fx_port_make_menu_profile(const FxPortState *s, const FxNativePage *parent,
                                              const FxNativeRow *template_row, uint64_t back) {
    (void)s;
    FxNativeMenuProfile profile = {
        parent, template_row, g_nav, 0x3f7u, 0x2b1u,
        {0x2b2u, 0x2b7u, 0x2cbu, 0x2dau}, 0x6ceu, back,
    };
    return profile;
}

static uint32_t g_slots_busy; /* menu2.lock could not be taken in time */
uint32_t fx_z63_menu2_place_slots(FxZ63FeatureState *fs, uint32_t place,
                                  FxZ63Menu2Slot **out, uint32_t cap) {
    if (!fs || !out || !cap) return 0u;
    if (g_slots_busy) return Z63_MENU2_BUSY;
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i) {
        FxZ63Menu2Slot *sl = &fs->menu2.slots[i];
        if (!(sl->in_use && sl->visible && sl->place == place)) continue;
        uint32_t pos = n < cap ? n : cap - 1u;
        while (pos > 0u && (int32_t)sl->order < (int32_t)out[pos - 1u]->order) {
            if (pos < cap) out[pos] = out[pos - 1u];
            --pos;
        }
        if (pos < cap) out[pos] = sl;
        if (n < cap) ++n;
    }
    return n;
}
uint32_t fx_z63_menu2_own_slots(FxZ63FeatureState *fs, uint32_t owner,
                                FxZ63Menu2Slot **out, uint32_t cap) {
    if (!fs || !out || !cap || !owner) return 0u;
    if (g_slots_busy) return Z63_MENU2_BUSY;
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < Z63_MENU2_SLOTS; ++i) {
        FxZ63Menu2Slot *sl = &fs->menu2.slots[i];
        if (!(sl->in_use && sl->visible && sl->owner == owner &&
              sl->place == FX_Z63_MENU_PLACE_OWN_PAGE)) continue;
        uint32_t pos = n < cap ? n : cap - 1u;
        while (pos > 0u && (int32_t)sl->order < (int32_t)out[pos - 1u]->order) {
            if (pos < cap) out[pos] = out[pos - 1u];
            --pos;
        }
        if (pos < cap) out[pos] = sl;
        if (n < cap) ++n;
    }
    return n;
}
void fx_z63_menu2_push_event(FxZ63Menu2Slot *slot, uint32_t event, uint32_t value) {
    if (!slot) return;
    if (slot->event_count < Z63_MENU2_EVENTS) {
        slot->events[slot->event_count].event = event;
        slot->events[slot->event_count].value = value;
        ++slot->event_count;
    }
}

static void reset_slots(void) {
    memset(&g_fs.menu2, 0, sizeof(g_fs.menu2));
    atomic_store_explicit(&g_fs.cat_stale, 0u, memory_order_release);
    atomic_store_explicit(&g_fs.own_stale, 0u, memory_order_release);
}
static void reset_list(void) {
    memset(g_fs.list_menus, 0, sizeof(g_fs.list_menus));
    atomic_store_explicit(&g_fs.list_built, 0u, memory_order_release);
    atomic_store_explicit(&g_fs.list_active, 0u, memory_order_release);
}
static void set_slot(uint32_t i, uint32_t place, uint32_t control, int32_t order,
                     uint32_t owner, uint32_t visible, const uint16_t *title) {
    FxZ63Menu2Slot *sl = &g_fs.menu2.slots[i];
    memset(sl, 0, sizeof(*sl));
    sl->in_use = 1u;
    sl->visible = visible;
    sl->enabled = 1u;
    sl->place = place;
    sl->control = control;
    sl->order = (uint32_t)order;
    sl->owner = owner;
    for (uint32_t k = 0u; title && title[k] && k + 1u < FX_Z63_MENU2_TEXT_UTF16; ++k)
        sl->title[0][k] = title[k];
}
static void snap_page(const FxNativePage *p, FxNativePage *out) { memcpy(out, p, sizeof(*out)); }
static void assert_engine_state_kept(const FxNativePage *p, const FxNativePage *s) {
    assert(p->identity == s->identity);
    assert(p->reserved == s->reserved);
    assert(p->previous == s->previous);
    assert(p->next == s->next);
    assert(p->surface == s->surface);
    assert(p->content == s->content);
    assert(p->callbacks == s->callbacks);
    assert(p->count == s->count);
    assert(p->selected == s->selected);
    assert(p->scroll == s->scroll);
    assert(p->other == s->other);
    assert(memcmp(p->unknown, s->unknown, sizeof(p->unknown)) == 0);
    assert(p->descriptor == s->descriptor);
    assert(p->tail == s->tail);
}
static void set_engine_state(FxNativePage *p) {
    p->surface = 0x1000u;
    p->content = 0x2000u;
    p->unknown[0] = 0x21u;
    p->unknown[1] = 0x22u;
    p->unknown[2] = 0x3000u;
    p->next = 0x4000u;
    p->count = 0x55u;
    p->selected = 0u;
    p->tail = 0u;
    p->scroll = 0x77u;
    p->other = 0x88u;
}

static void init_fixture(void) {
    memset(&g_port, 0, sizeof(g_port));
    memset(&g_fs, 0, sizeof(g_fs));
    g_port.feature_state = &g_fs;
    memset(g_nav, 0, sizeof(g_nav));
    static const uint64_t ev[15] = {
        0x2aau, 0x2abu, 0x2afu, 0x2b0u, 0x2b1u, 0x2b2u, 0x2b7u, 0x2c9u,
        0x2cau, 0x2cbu, 0x2ccu, 0x2dau, 0x2adu, 0x333u, 0x3f7u,
    };
    for (uint32_t i = 0u; i < 15u; ++i) g_nav[i].event = ev[i];
    memset(&g_tmpl, 0, sizeof(g_tmpl));
    memset(&g_tmpl_desc, 0, sizeof(g_tmpl_desc));
    memset(g_tmpl_header, 0, sizeof(g_tmpl_header));
    memset(&g_tmpl_row, 0, sizeof(g_tmpl_row));
    g_tmpl_desc.flags = 0x00101040u;
    g_tmpl_desc.header = (uintptr_t)g_tmpl_header;
    g_tmpl_desc.rows = (uintptr_t)&g_tmpl_row;
    g_tmpl_desc.count = 1u;
    g_tmpl.identity = 0x02970002u;
    g_tmpl.previous = 0xAAAA0000u;
    g_tmpl.descriptor = (uintptr_t)&g_tmpl_desc;
    g_tmpl.callbacks = (uintptr_t)g_tmpl_cb;
    g_tmpl_row.word[4] = 0x001010c0u;
    g_tmpl_row.word[5] = 0xffffu;
    g_tmpl_row.word[7] = 0x00040004u;

    FxNativeMenuProfile prof = {
        &g_tmpl, &g_tmpl_row, g_nav, 0x3f7u, 0x2b1u,
        {0x2b2u, 0x2b7u, 0x2cbu, 0x2dau}, 0x6ceu, 0x7000u,
    };
    uintptr_t cb[5] = {1u, 2u, 0x9001u, 4u, 5u};
    FxNativeEntry entries[16];
    uint32_t n = 0u;
    assert(fx_z63_override_core_menu(&g_port, &prof, cb, entries, 15u, &n) == 1);
    assert(n == 7u);
    assert(fx_native_menu_build(&g_core, &prof, 0x7000u, 3028u, entries, n, cb) == FX_OK);
    assert(g_core.page.identity == 0x70000002u);
    assert(g_core.callbacks[2] == 0x40bu);
}

/* Category page: first build, then engine state survives every plugin update
 * and foreign page lookup; rows are refreshed in place. */
static void test_category_page(void) {
    reset_slots();
    reset_list();
    set_slot(0u, FX_Z63_MENU_PLACE_CAT_PHOTO, FX_Z63_MENU2_CONTROL_TOGGLE, 20, 7u, 1u, u"Beta");
    set_slot(1u, FX_Z63_MENU_PLACE_CAT_PHOTO, FX_Z63_MENU2_CONTROL_CHOICE, 10, 7u, 1u, u"Alpha");
    set_slot(2u, FX_Z63_MENU_PLACE_CAT_PHOTO, FX_Z63_MENU2_CONTROL_TOGGLE, 30, 7u, 0u, u"Hidden");
    set_slot(3u, FX_Z63_MENU_PLACE_CAT_VIDEO, FX_Z63_MENU2_CONTROL_TOGGLE, 10, 7u, 1u, u"Video");
    int handled = 0;
    FxNativePage *p = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_PHOTO, &handled);
    assert(handled == 1 && p == &g_fs.cat_menus[0].page);
    assert(p->identity == ((Z63_PAGE_CAT_PHOTO << 16) | 2u));
    assert(p->previous == g_core.page.previous);
    assert(p->surface == 0u && p->content == 0u && p->unknown[2] == 0u);
    assert(g_fs.cat_menus[0].callbacks[0] == (uintptr_t)fx_port_page_opened);
    assert(g_fs.cat_menus[0].callbacks[1] == (uintptr_t)fx_native_ui_page_close);
    assert(g_fs.cat_menus[0].callbacks[2] == 0x40bu);
    assert(p->callbacks == (uintptr_t)g_fs.cat_menus[0].callbacks);
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)p->descriptor;
    assert(d == &g_fs.cat_menus[0].descriptor);
    assert(d->header == (uintptr_t)g_fs.cat_menus[0].header);
    assert(d->rows == (uintptr_t)g_fs.cat_menus[0].rows);
    assert(d->events == (uintptr_t)g_fs.cat_menus[0].events);
    assert(d->count == 2u);
    const FxNativeRow *rows = (const FxNativeRow *)d->rows;
    assert(rows[0].word[6] == Z63_ROW_M2_BASE + 1u);
    assert(rows[0].word[0] == Z63_TEXT_M2_BASE + 1u * Z63_TEXT_M2_STRIDE);
    assert(rows[1].word[6] == Z63_ROW_M2_BASE + 0u);
    assert(rows[1].word[0] == Z63_TEXT_M2_BASE + 0u * Z63_TEXT_M2_STRIDE);
    assert((rows[1].word[4] & 0x40u) == 0u);
    uint32_t title = 0u;
    memcpy(&title, g_fs.cat_menus[0].header + 68u, 4u);
    assert(title == Z63_TEXT_CAT_PHOTO);

    /* The engine enters the page and stores its widgets inside FxNativePage. */
    g_cur_page = p;
    set_engine_state(p);
    FxNativePage saved;
    snap_page(p, &saved);
    handled = 0;
    FxNativePage *q = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_PHOTO, &handled);
    assert(q == p && handled == 1);
    assert(memcmp(p, &saved, sizeof(saved)) == 0);

    /* A plugin update sets dirty; the lookup of another page must not touch p. */
    atomic_store(&g_fs.menu2.dirty, 1u);
    handled = 0;
    FxNativePage *other = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_VIDEO, &handled);
    assert(other == &g_fs.cat_menus[1].page && handled == 1);
    assert(memcmp(p, &saved, sizeof(saved)) == 0);
    assert((atomic_load_explicit(&g_fs.cat_stale, memory_order_acquire) & 1u) == 1u);

    /* Rows change while the engine still displays p: lookup must keep the
     * displayed rows and the stale bit (no rewrite under the live widgets). */
    g_fs.menu2.slots[0].visible = 0u;
    g_fs.menu2.slots[2].visible = 1u;
    g_fs.menu2.slots[2].order = 5u;
    set_slot(4u, FX_Z63_MENU_PLACE_CAT_PHOTO, FX_Z63_MENU2_CONTROL_TOGGLE, 1, 8u, 1u, u"New");
    handled = 0;
    q = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_PHOTO, &handled);
    assert(q == p && handled == 1);
    assert(memcmp(p, &saved, sizeof(saved)) == 0);
    assert(d->count == 2u);
    assert((atomic_load_explicit(&g_fs.cat_stale, memory_order_acquire) & 1u) == 1u);

    /* The engine tears the page down (clears the widget container) and leaves:
     * the next lookup refreshes rows in place, keeping every engine field. */
    p->unknown[2] = 0u;
    g_cur_page = &g_core.page;
    saved.unknown[2] = 0u;
    p->selected = 1u;
    saved.selected = 1u;
    handled = 0;
    q = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_PHOTO, &handled);
    assert(q == p && handled == 1);
    assert_engine_state_kept(p, &saved);
    assert(p->unknown[2] == 0u);
    assert((atomic_load_explicit(&g_fs.cat_stale, memory_order_acquire) & 1u) == 0u);
    assert(d->count == 3u);
    assert(rows[0].word[6] == Z63_ROW_M2_BASE + 4u);
    assert(rows[0].word[0] == Z63_TEXT_M2_BASE + 4u * Z63_TEXT_M2_STRIDE);
    assert(rows[1].word[6] == Z63_ROW_M2_BASE + 2u);
    assert(rows[2].word[6] == Z63_ROW_M2_BASE + 1u);
    /* Select handler for the refreshed first row still routes to stay. */
    uint32_t sel = 0u;
    for (; (g_nav[sel].event & 0xffffu) != 0x2b2u; ++sel) {}
    assert(g_fs.cat_menus[0].handlers[0][sel].callback != 0u);
    assert(g_fs.cat_menus[0].handlers[0][sel].next == 0x6ceu);
    uint32_t back = 0u;
    for (; (g_nav[back].event & 0xffffu) != 0x2b1u; ++back) {}
    assert(g_fs.cat_menus[0].handlers[0][back].next == FX_PORT_FENESTRA_ID);
    /* A following lookup without dirty is a pure read. */
    snap_page(p, &saved);
    handled = 0;
    q = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_PHOTO, &handled);
    assert(q == p && memcmp(p, &saved, sizeof(saved)) == 0);

    /* Focus index that no longer fits is reset, engine pointers stay. */
    p->selected = 6u;
    p->tail = 1u;
    atomic_store(&g_fs.menu2.dirty, 1u);
    handled = 0;
    q = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_PHOTO, &handled);
    assert(q == p);
    assert(p->selected == 0u && p->tail == 0u);
    assert(p->surface == 0x1000u && p->content == 0x2000u && p->unknown[2] == 0u);
    assert(p->next == 0x4000u && p->previous == g_core.page.previous);
    g_cur_page = 0;
}

/* About page is built once and never rebuilt; dirty + other lookups keep it. */
static void test_about_page(void) {
    reset_slots();
    int handled = 0;
    FxNativePage *a = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_ABOUT, &handled);
    assert(a == &g_fs.about_menu.page && handled == 1);
    assert(a->identity == ((Z63_PAGE_ABOUT << 16) | 2u));
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)a->descriptor;
    assert(d->count == Z63_ABOUT_ROWS);
    for (uint32_t i = 0u; i < Z63_ABOUT_ROWS; ++i) {
        assert(((const FxNativeRow *)d->rows)[i].word[6] == Z63_ROW_ABOUT_BASE + i);
        assert(((const FxNativeRow *)d->rows)[i].word[0] == Z63_TEXT_ABOUT_ROWS + i * 2u);
        assert(((const FxNativeRow *)d->rows)[i].word[1] == Z63_TEXT_ABOUT_ROWS + i * 2u + 1u);
        uint32_t sel = 0u;
        for (; (g_nav[sel].event & 0xffffu) != 0x2b2u; ++sel) {}
        /* Pressing OK on an About row stays on page instead of self-navigating. */
        assert(g_fs.about_menu.handlers[i][sel].next == 0x6ceu);
    }
    set_engine_state(a);
    a->selected = 2u;
    a->count = Z63_ABOUT_ROWS;
    FxNativePage saved;
    snap_page(a, &saved);
    atomic_store(&g_fs.menu2.dirty, 1u);
    handled = 0;
    FxNativePage *x = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_ASSIST, &handled);
    assert(x == &g_fs.cat_menus[4].page && handled == 1);
    handled = 0;
    FxNativePage *b = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_ABOUT, &handled);
    assert(b == a && handled == 1);
    assert(memcmp(a, &saved, sizeof(saved)) == 0);
    for (uint32_t i = 0u; i < Z63_ABOUT_ROWS; ++i)
        assert(((const FxNativeRow *)d->rows)[i].word[1] == Z63_TEXT_ABOUT_ROWS + i * 2u + 1u);
}

/* Own page: owner switch refreshes rows in place; SUBPAGE action marks stale
 * without clearing the published page flag. */
static void test_own_page_and_subpage_action(void) {
    reset_slots();
    set_slot(0u, FX_Z63_MENU_PLACE_OWN_PAGE, FX_Z63_MENU2_CONTROL_TOGGLE, 20, 7u, 1u, u"SevenA");
    set_slot(1u, FX_Z63_MENU_PLACE_OWN_PAGE, FX_Z63_MENU2_CONTROL_TOGGLE, 10, 8u, 1u, u"Eight");
    g_fs.menu2.own_page_owner = 7u;
    int handled = 0;
    FxNativePage *o = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_OWN, &handled);
    assert(o == &g_fs.own_menu.page && handled == 1);
    assert(o->identity == ((Z63_PAGE_OWN << 16) | 2u));
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)o->descriptor;
    assert(d->count == 1u);
    assert(((const FxNativeRow *)d->rows)[0].word[6] == Z63_ROW_M2_BASE + 0u);
    set_engine_state(o);
    o->unknown[2] = 0u; /* left the page; engine cleared the widget container */
    o->selected = 1u;
    o->tail = (uintptr_t)((UINT64_C(0xABC) << 48) | UINT64_C(1));
    g_cur_page = &g_core.page;
    FxNativePage saved;
    snap_page(o, &saved);
    g_fs.menu2.own_page_owner = 8u;
    atomic_store_explicit(&g_fs.own_stale, 1u, memory_order_release);
    handled = 0;
    FxNativePage *o2 = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_OWN, &handled);
    assert(o2 == o && handled == 1);
    /* Switching to a different plugin owner resets focus to row 0 while preserving upper tail bits. */
    assert(o->selected == 0u && (uint64_t)o->tail == (UINT64_C(0xABC) << 48));
    saved.selected = 0u;
    saved.tail = o->tail;
    assert_engine_state_kept(o, &saved);
    assert(atomic_load_explicit(&g_fs.own_stale, memory_order_acquire) == 0u);
    assert(d->count == 1u);
    assert(((const FxNativeRow *)d->rows)[0].word[6] == Z63_ROW_M2_BASE + 1u);
    assert(((const FxNativeRow *)d->rows)[0].word[0] == Z63_TEXT_M2_BASE + 1u * Z63_TEXT_M2_STRIDE);
    uint32_t title = 0u;
    memcpy(&title, g_fs.own_menu.header + 68u, 4u);
    assert(title == FX_PORT_TEXT_BASE);

    /* SUBPAGE row in a category page: action points the own page at its owner
     * and asks for an in-place refresh instead of an unbuilt page. */
    reset_slots();
    atomic_store_explicit(&g_fs.cat_stale, 0x3fu, memory_order_release);
    set_slot(5u, FX_Z63_MENU_PLACE_CAT_VIDEO, FX_Z63_MENU2_CONTROL_SUBPAGE, 10, 9u, 1u, u"Sub");
    handled = 0;
    FxNativePage *v = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_VIDEO, &handled);
    assert(v == &g_fs.cat_menus[1].page && handled == 1);
    set_engine_state(v);
    FxNativePage vsaved;
    snap_page(v, &vsaved);
    g_cur_page = v;
    const FxNativeDescriptor *vd = (const FxNativeDescriptor *)v->descriptor;
    assert(vd->count == 1u);
    assert(((const FxNativeRow *)vd->rows)[0].word[6] == Z63_ROW_M2_BASE + 5u);
    uint32_t sel = 0u;
    for (; (g_nav[sel].event & 0xffffu) != 0x2b2u; ++sel) {}
    uintptr_t action = g_fs.cat_menus[1].handlers[0][sel].callback;
    assert(action != 0u && action != (uintptr_t)fx_port_noop);
    uint32_t opens_before = g_opened_calls;
    assert(((uint32_t (*)(void *))action)(0) == 1u);
    assert(g_fs.menu2.own_page_owner == 9u);
    assert(atomic_load_explicit(&g_fs.own_stale, memory_order_acquire) == 1u);
    assert(g_fs.own_built == 1u);
    assert(g_opened_calls == opens_before);
    assert(memcmp(v, &vsaved, sizeof(vsaved)) == 0);
    g_cur_page = 0;
}

/* menu2.lock is busy while a page is looked up: a built page keeps its rows, a new page opens empty, and both
 * stay stale so the next lookup fills them in. */
static void test_busy_slots_keep_rows(void) {
    reset_slots();
    g_cur_page = &g_core.page;
    set_slot(0u, FX_Z63_MENU_PLACE_CAT_VIDEO, FX_Z63_MENU2_CONTROL_TOGGLE, 1, 7u, 1u, u"Row");
    set_slot(1u, FX_Z63_MENU_PLACE_OWN_PAGE, FX_Z63_MENU2_CONTROL_TOGGLE, 1, 7u, 1u, u"Own");
    g_fs.menu2.own_page_owner = 7u;
    g_fs.cat_built[1] = 0u;
    g_fs.own_built = 0u;
    g_slots_busy = 1u;
    int handled = 0;
    FxNativePage *v = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_VIDEO, &handled);
    FxNativePage *o = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_OWN, &handled);
    assert(v == &g_fs.cat_menus[1].page && o == &g_fs.own_menu.page);
    const FxNativeDescriptor *vd = (const FxNativeDescriptor *)v->descriptor;
    const FxNativeDescriptor *od = (const FxNativeDescriptor *)o->descriptor;
    assert(((const FxNativeRow *)vd->rows)[0].word[0] == Z63_TEXT_EMPTY);
    g_slots_busy = 0u;
    assert(fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_VIDEO, &handled) == v);
    assert(fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_OWN, &handled) == o);
    assert(((const FxNativeRow *)vd->rows)[0].word[6] == Z63_ROW_M2_BASE + 0u);
    assert(((const FxNativeRow *)od->rows)[0].word[6] == Z63_ROW_M2_BASE + 1u);

    g_slots_busy = 1u;
    atomic_store(&g_fs.menu2.dirty, 1u);
    assert(fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_VIDEO, &handled) == v);
    assert(fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_OWN, &handled) == o);
    assert(((const FxNativeRow *)vd->rows)[0].word[6] == Z63_ROW_M2_BASE + 0u);
    assert(((const FxNativeRow *)od->rows)[0].word[6] == Z63_ROW_M2_BASE + 1u);
    assert(atomic_load(&g_fs.cat_stale) & 2u);
    assert(atomic_load(&g_fs.own_stale) == 1u);
    g_slots_busy = 0u;
    reset_slots();
    g_cur_page = 0;
}

/* List page double buffer: a reused buffer is refreshed in place, never memset.
 * Each buffer has its own page ID, and Previous/Next lead to the other one. */
static void test_list_page(void) {
    reset_slots();
    reset_list();
    set_slot(0u, FX_Z63_MENU_PLACE_CAT_FOCUS, FX_Z63_MENU2_CONTROL_LIST, 10, 7u, 1u, u"List");
    g_fs.menu2.slots[0].list_total = 12u;
    g_fs.menu2.list_slot_idx = 0u;
    g_fs.menu2.list_page = 0u;
    g_fs.menu2.list_parent = 0u;
    g_cur_page = 0;
    int handled = 0;
    FxNativePage *l1 = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_LIST, &handled);
    assert(handled == 1 && l1 == &g_fs.list_menus[0].page);
    assert(l1->identity == ((Z63_PAGE_LIST << 16) | 2u));
    const FxNativeDescriptor *d1 = (const FxNativeDescriptor *)l1->descriptor;
    assert(d1->count == 11u);
    const FxNativeRow *r1 = (const FxNativeRow *)d1->rows;
    assert(r1[0].word[6] == Z63_ROW_LIST_BASE + 0u);
    assert(r1[9].word[6] == Z63_ROW_LIST_BASE + 9u);
    assert(r1[10].word[6] == Z63_ROW_LIST_NEXT);
    uint32_t title = 0u;
    memcpy(&title, g_fs.list_menus[0].header + 68u, 4u);
    assert(title == Z63_TEXT_M2_BASE);
    set_engine_state(l1);
    l1->selected = 2u; /* row 2 of 11 was focused before paging away */
    FxNativePage l1saved;
    snap_page(l1, &l1saved);

    /* Next page: the other buffer is still unbuilt and is built normally. */
    g_cur_page = l1;
    g_fs.menu2.list_page = 1u;
    atomic_store_explicit(&g_fs.list_built, 0u, memory_order_release);
    handled = 0;
    FxNativePage *l2 = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_LIST_ALT, &handled);
    assert(handled == 1 && l2 == &g_fs.list_menus[1].page && l2 != l1);
    assert(l2->identity == ((Z63_PAGE_LIST_ALT << 16) | 2u));
    const FxNativeDescriptor *d2 = (const FxNativeDescriptor *)l2->descriptor;
    assert(d2->count == 3u);
    const FxNativeRow *r2 = (const FxNativeRow *)d2->rows;
    assert(r2[0].word[6] == Z63_ROW_LIST_PREV);
    assert(r2[1].word[6] == Z63_ROW_LIST_BASE + 10u);
    assert(r2[2].word[6] == Z63_ROW_LIST_BASE + 11u);
    set_engine_state(l2);
    FxNativePage l2saved;
    snap_page(l2, &l2saved);
    assert(atomic_load_explicit(&g_fs.list_active, memory_order_acquire) == 1u);

    /* Back to page 0: engine cleared buffer 0's widget container before reuse;
     * buffer 0 keeps its engine bytes and opens at the top row. */
    l1->unknown[2] = 0u;
    l1saved.unknown[2] = 0u;
    g_cur_page = l2;
    g_fs.menu2.list_page = 0u;
    atomic_store_explicit(&g_fs.list_built, 0u, memory_order_release);
    handled = 0;
    FxNativePage *l1b = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_LIST, &handled);
    assert(handled == 1 && l1b == l1);
    /* A reused list buffer opens at the top row; all other engine fields stay. */
    assert(l1->selected == 0u && (uint16_t)l1->tail == 0u);
    l1saved.selected = 0u;
    assert_engine_state_kept(l1, &l1saved);
    const FxNativeDescriptor *d1b = (const FxNativeDescriptor *)l1->descriptor;
    assert(d1b == d1 && d1->count == 11u);
    r1 = (const FxNativeRow *)d1->rows;
    assert(r1[0].word[6] == Z63_ROW_LIST_BASE + 0u);
    assert(r1[10].word[6] == Z63_ROW_LIST_NEXT);
    assert(atomic_load_explicit(&g_fs.list_active, memory_order_acquire) == 0u);
    assert(l1->identity == ((Z63_PAGE_LIST << 16) | 2u));
    /* l2 was not touched by refreshing l1. */
    assert(memcmp(l2, &l2saved, sizeof(l2saved)) == 0);
    /* If BOTH list buffers still have live widget containers (unknown[2]!=0),
     * build_list_page never mutates either and never returns NULL. */
    l1->unknown[2] = 0x3000u;
    atomic_store_explicit(&g_fs.list_built, 0u, memory_order_release);
    handled = 0;
    FxNativePage *safe_fallback = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_LIST, &handled);
    assert(handled == 1 && safe_fallback == l1);
    assert(atomic_load_explicit(&g_fs.list_built, memory_order_acquire) == 0u);
    assert(memcmp(l2, &l2saved, sizeof(l2saved)) == 0);
    l1->unknown[2] = 0u;
    l2->unknown[2] = 0u;
    atomic_store_explicit(&g_fs.list_built, 1u, memory_order_release);
    /* list_built=1 is served directly from the active buffer. */
    handled = 0;
    FxNativePage *same = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_LIST, &handled);
    assert(same == l1 && handled == 1);
    g_cur_page = 0;
}

/* System page from the field report: one row before and after a plugin update. */
static void test_system_page(void) {
    reset_slots();
    int handled = 0;
    FxNativePage *sys = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_SYSTEM, &handled);
    assert(sys == &g_fs.cat_menus[3].page && handled == 1);
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)sys->descriptor;
    assert(d->count == 1u);
    set_engine_state(sys);
    sys->unknown[2] = 0u; /* engine tore the page down and left it */
    g_cur_page = &g_core.page;
    FxNativePage saved;
    snap_page(sys, &saved);
    set_slot(0u, FX_Z63_MENU_PLACE_CAT_SYSTEM, FX_Z63_MENU2_CONTROL_TOGGLE, 10, 7u, 1u, u"Sys");
    atomic_store(&g_fs.menu2.dirty, 1u);
    handled = 0;
    FxNativePage *again = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_SYSTEM, &handled);
    assert(again == sys && handled == 1);
    /* The safe-format row moves to index 1 when a plugin row is inserted before
     * it; the focus follows that row id (selected=0, tail low halfword=1). */
    assert(sys->selected == 0u);
#ifdef FX_CARD_PORT_INPUTS
    assert((uint16_t)sys->tail == 1u);
#else
    assert((uint16_t)sys->tail == 0u); /* the placeholder row is not a real row */
#endif
    saved.selected = sys->selected;
    saved.tail = sys->tail;
    assert_engine_state_kept(sys, &saved);
#ifdef FX_CARD_PORT_INPUTS
    assert(d->count == 2u);
    assert(((const FxNativeRow *)d->rows)[0].word[6] == Z63_ROW_M2_BASE + 0u);
    assert(((const FxNativeRow *)d->rows)[1].word[6] == 0x7ff8u);
#else
    assert(d->count == 1u);
    assert(((const FxNativeRow *)d->rows)[0].word[6] == Z63_ROW_M2_BASE + 0u);
#endif
}

/* Non-Fenestra ids keep their original routing and leave handled untouched. */
static void test_foreign_ids(void) {
    int handled = 0;
    assert(fx_z63_lookup_page(&g_port, 2u, FX_PORT_FENESTRA_ID, &handled) == 0 && handled == 0);
    assert(fx_z63_lookup_page(&g_port, 2u, 0x7ff0u, &handled) == 0 && handled == 0);
    assert(fx_z63_lookup_page(&g_port, 1u, Z63_PAGE_CAT_PHOTO, &handled) == 0 && handled == 0);
    atomic_store(&g_fs.menu2.dirty, 1u);
    assert(fx_z63_lookup_page(&g_port, 2u, 0x0297u, &handled) == 0 && handled == 0);
    assert(fx_z63_lookup_page(&g_port, 3u, Z63_PAGE_CAT_PHOTO, &handled) == 0 && handled == 0);
}

/* Category page refresh preserves engine state and follows moved focus row. */
static void test_refresh_focus_tracking(void) {
    reset_slots();
    set_slot(0u, FX_Z63_MENU_PLACE_CAT_ASSIST, FX_Z63_MENU2_CONTROL_TOGGLE, 10, 7u, 1u, u"One");
    set_slot(1u, FX_Z63_MENU_PLACE_CAT_ASSIST, FX_Z63_MENU2_CONTROL_TOGGLE, 20, 7u, 1u, u"Two");
    int handled = 0;
    FxNativePage *p = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_ASSIST, &handled);
    assert(handled == 1 && p == &g_fs.cat_menus[4].page);
    set_engine_state(p);
    p->unknown[2] = 0u;
    p->selected = 1u;
    p->tail = (uintptr_t)(UINT64_C(0xABC) << 48);
    g_cur_page = &g_core.page;
    /* Insert a new first row before slot 0 and slot 1 -> slot 1 moves from index 1 to index 2. */
    set_slot(2u, FX_Z63_MENU_PLACE_CAT_ASSIST, FX_Z63_MENU2_CONTROL_TOGGLE, 5, 7u, 1u, u"Zero");
    atomic_store(&g_fs.menu2.dirty, 1u);
    handled = 0;
    FxNativePage *p2 = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_ASSIST, &handled);
    assert(handled == 1 && p2 == p);
    assert(p->selected == 0u && (uint64_t)p->tail == ((UINT64_C(0xABC) << 48) | UINT64_C(2)));
    assert(p->surface == 0x1000u && p->content == 0x2000u && p->unknown[2] == 0u);
    /* Remove slot 1 & 2 -> count shrinks to 1, focus resets to row 0 keeping upper tail bits. */
    g_fs.menu2.slots[1].visible = 0u;
    g_fs.menu2.slots[2].visible = 0u;
    atomic_store(&g_fs.menu2.dirty, 1u);
    handled = 0;
    p2 = fx_z63_lookup_page(&g_port, 2u, Z63_PAGE_CAT_ASSIST, &handled);
    assert(handled == 1 && p2 == p);
    assert(p->selected == 0u && (uint64_t)p->tail == (UINT64_C(0xABC) << 48));
    g_cur_page = 0;
}

int main(void) {
    init_fixture();
    test_refresh_focus_tracking();
    test_category_page();
    test_about_page();
    test_own_page_and_subpage_action();
    test_busy_slots_keep_rows();
    test_list_page();
    test_system_page();
    test_foreign_ids();
    printf("Z63 MENU UI LIVE PAGE HOST TESTS PASS\n");
    return 0;
}
'''


class MenuUiLivePageTests(unittest.TestCase):
    def _run(self, extra_flags: list[str] | None = None) -> None:
        cc = shutil.which('clang') or shutil.which('gcc') or shutil.which('cc')
        if not cc:
            self.skipTest('no C compiler')
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'menu_ui_harness.c'
            src.write_text(HARNESS, encoding='utf-8')
            exe = tdir / ('menu_ui_harness.exe' if os.name == 'nt' else 'menu_ui_harness')
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Wno-unused-function',
                '-Wno-macro-redefined', '-Wno-unused-parameter',
                *(extra_flags or []),
                f'-I{tdir}', f'-I{ROOT}', f'-I{ROOT / "include"}', f'-I{ROOT / "src/platform/common"}',
                str(src),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/native_menu.c'),
                str(ROOT / 'src/platform/z63_c201/z63_plugin_catalog.c'),
                str(ROOT / 'src/platform/z63_c201/z63_menu_ui.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('PASS', run.stdout)

    def test_menu_ui_live_pages(self) -> None:
        self._run()

    def test_menu_ui_live_pages_card_port_inputs(self) -> None:
        self._run(['-DFX_CARD_PORT_INPUTS=1'])

    def test_m2_text_english_zh_tw_mapping(self) -> None:
        cc = shutil.which('clang') or shutil.which('gcc') or shutil.which('cc')
        if not cc:
            self.skipTest('no C compiler')
        text_harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "src/platform/z63_c201/z63_features.h"

static FxPortState g_port;
static FxZ63FeatureState g_fs;
static FxStartupService g_startup;
static FxLoadTiming g_lt;
FxPortState *fx_port_state(void) { return &g_port; }
FxStartupService *fx_port_core_startup(FxPortState *s) { (void)s; return &g_startup; }
FxLoadTiming *fx_port_core_load_timing(FxPortState *s) { (void)s; return &g_lt; }
uint32_t fx_port_worker_phase(const FxPortModuleWorker *w) { (void)w; return 0u; }
uint32_t fx_port_worker_error(const FxPortModuleWorker *w) { (void)w; return 0u; }
void z502_hot_status(const Z502HotReloadState *st, uint32_t *state, uint32_t *result,
                     uint32_t *updated, uint32_t *failed, uint32_t *skipped) {
    (void)st;
    if (state) *state = 0u;
    if (result) *result = 0u;
    if (updated) *updated = 0u;
    if (failed) *failed = 0u;
    if (skipped) *skipped = 0u;
}
static int u16_eq(const uint16_t *a, const uint16_t *b) {
    while (*a || *b) { if (*a++ != *b++) return 0; }
    return 1;
}
int main(void) {
    memset(&g_port, 0, sizeof(g_port));
    memset(&g_fs, 0, sizeof(g_fs));
    g_port.feature_state = &g_fs;
    FxZ63Menu2Slot *sl = &g_fs.menu2.slots[0];
    sl->in_use = 1u;
    sl->control = FX_Z63_MENU2_CONTROL_TOGGLE;
    sl->value = 1u;
    memcpy(sl->title[0], u"网格线", sizeof(u"网格线"));
    memcpy(sl->title[1], u"Grid", sizeof(u"Grid"));
    memcpy(sl->help[0], u"中文说明", sizeof(u"中文说明"));
    memcpy(sl->help[1], u"English help", sizeof(u"English help"));
    const uint16_t *txt = 0; uint32_t bytes = 0u;
    /* Simplified Chinese (language=8): zh title + zh toggle suffix */
    assert(fx_z63_lookup_text_lang(&g_port, 8, (int32_t)Z63_TEXT_M2_BASE, &txt, &bytes) == 1);
    assert(u16_eq(txt, u"网格线: 开启"));
    /* Traditional Chinese (language=9): zh title + tw toggle suffix (NOT English!) */
    assert(fx_z63_lookup_text_lang(&g_port, 9, (int32_t)Z63_TEXT_M2_BASE, &txt, &bytes) == 1);
    assert(u16_eq(txt, u"网格线: 開啟"));
    /* English fallback (language=0, custom font inactive): en title + en toggle suffix */
    assert(fx_z63_lookup_text_lang(&g_port, 0, (int32_t)Z63_TEXT_M2_BASE, &txt, &bytes) == 1);
    assert(u16_eq(txt, u"Grid: On"));
    assert(fx_z63_lookup_text_lang(&g_port, 0, (int32_t)(Z63_TEXT_M2_BASE + 1u), &txt, &bytes) == 1);
    assert(u16_eq(txt, u"English help"));
    /* Slot 47 (48-slot expanded menu2 capacity) resolves title & help within [64..447] */
    FxZ63Menu2Slot *sl47 = &g_fs.menu2.slots[Z63_MENU2_SLOTS - 1u];
    sl47->in_use = 1u;
    sl47->control = FX_Z63_MENU2_CONTROL_LIST;
    memcpy(sl47->title[0], u"尾槽测试", sizeof(u"尾槽测试"));
    memcpy(sl47->help[0], u"第48槽说明", sizeof(u"第48槽说明"));
    int32_t id47 = (int32_t)(Z63_TEXT_M2_BASE + (Z63_MENU2_SLOTS - 1u) * Z63_TEXT_M2_STRIDE);
    assert(fx_z63_lookup_text_lang(&g_port, 8, id47, &txt, &bytes) == 1);
    assert(u16_eq(txt, u"尾槽测试"));
    assert(fx_z63_lookup_text_lang(&g_port, 8, id47 + 1, &txt, &bytes) == 1);
    assert(u16_eq(txt, u"第48槽说明"));
    printf("Z63 MENU2 LANG MAPPING PASS\n");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'lang_harness.c'
            src.write_text(text_harness, encoding='utf-8')
            exe = tdir / ('lang_harness.exe' if os.name == 'nt' else 'lang_harness')
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Wno-unused-function',
                '-DFX_Z502_ENGLISH_FALLBACK=1',
                f'-I{tdir}', f'-I{ROOT}', f'-I{ROOT / "include"}', f'-I{ROOT / "src/platform/common"}',
                str(src), str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z63_c201/z63_menu_text.c'), '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('PASS', run.stdout)

    def test_refresh_page_unlocks_before_compositor_submit(self) -> None:
        src = (ROOT / 'src/platform/common/port_state.c').read_text(encoding='utf-8')
        start = src.index('void fx_port_refresh_page(')
        end = src.index('/* --- Core ABI v3', start)
        body = src[start:end]
        unlock_pos = body.index('FX_PORT_GUI_UNLOCK_FN')
        submit_pos = body.index('FX_PORT_GUI_COMPOSITOR_SUBMIT')
        self.assertLess(unlock_pos, submit_pos, 'GUI_MUTEX must be unlocked before GUI_COMPOSITOR_SUBMIT')
        self.assertIn('page->unknown[2]', body)
        z63_feat = (ROOT / 'src/platform/z63_c201/z63_features.c').read_text(encoding='utf-8')
        self.assertNotIn('fx_port_refresh_core(', z63_feat)
