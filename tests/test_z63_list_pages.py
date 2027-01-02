"""Previous/Next in a module's list, with the real menu code on a make-believe screen.

The camera opens the page that a chosen row leads to only if it is another page than the one on the screen."""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tests.test_z63_milestone2_host import STUB_PROFILE  # noqa: E402

SOURCE = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "src/platform/z63_c201/z63_menu_ui.c"

static FxPortState port;
static FxZ63FeatureState state;
static FxNativeMenu core;
static const FxNativePage *screen;
static uint32_t target[2][FX_NATIVE_ROWS];
static uintptr_t action[2][FX_NATIVE_ROWS];
static uint32_t ids[2][FX_NATIVE_ROWS], count[2], page_id[2];

static const FxNativePage *on_screen(void) { return screen; }
static FxPortHal hal;
const FxPortHal *fx_port_hal(void) { hal.ui.current_page = (void *)on_screen; return &hal; }
FxPortState *fx_port_state(void) { return &port; }
FxNativeMenu *fx_port_core_menu(FxPortState *s) { (void)s; return &core; }
FxPtp *fx_port_core_ptp(FxPortState *s) { (void)s; return 0; }
FxNativeMenuProfile fx_port_make_menu_profile(const FxPortState *s, const FxNativePage *p, const FxNativeRow *d, uint64_t back) {
    (void)s; (void)p; (void)d;
    FxNativeMenuProfile q; memset(&q, 0, sizeof(q)); q.back = back; q.stay = 0xffffu; return q;
}
void fx_z63_catalog_toggle(FxPortState *s, uint32_t idx, int allow_unload) { (void)s; (void)idx; (void)allow_unload; }
void fx_z63_catalog_toggle_autostart(FxPortState *s, uint32_t idx) { (void)s; (void)idx; }
void fx_z63_catalog_unload_now(FxPortState *s, uint32_t idx, int clear_autostart) { (void)s; (void)idx; (void)clear_autostart; }
uint32_t fx_z63_sub_autostart_action(void *p) { (void)p; return 1u; }
uint32_t fx_z63_sub_unload_action(void *p) { (void)p; return 1u; }
int fx_z63_append_sub_controls(FxPortState *s, FxZ63FeatureState *fs, uint32_t owner,
                               uint64_t stay, uint64_t back, FxNativeEntry *entries, uint32_t *n) {
    (void)s; (void)fs; (void)owner; (void)stay; (void)back; (void)entries; (void)n; return 0;
}
void fx_z63_catalog_sync_page(FxPortState *s, FxZ63FeatureState *fs, FxNativePage *cur, uint64_t stay) { (void)s; (void)fs; (void)cur; (void)stay; }
FxNativePage *fx_z63_catalog_page(FxPortState *s, FxZ63FeatureState *fs, const FxNativeMenuProfile *p, const uintptr_t cb[5]) { (void)s; (void)fs; (void)p; (void)cb; return 0; }
FxResult fx_z63_menu_refresh(FxNativeMenu *menu, const FxNativeMenuProfile *p, uint32_t id, uint32_t title,
                             const FxNativeEntry *e, uint32_t n, int reset_focus) {
    (void)reset_focus;
    return fx_native_menu_build(menu, p, id, title, e, n, 0);
}
static int which(const void *menu) { return menu == &state.list_menus[1] || menu == &state.list_menus[1].page; }
FxResult fx_native_menu_build(FxNativeMenu *menu, const FxNativeMenuProfile *p, uint32_t id, uint32_t title,
                              const FxNativeEntry *e, uint32_t n, const uintptr_t cb[5]) {
    (void)p; (void)title; (void)cb;
    assert(&menu->page != screen);                      /* what is on the screen is never built anew */
    const int w = which(menu);
    page_id[w] = id; count[w] = n;
    for (uint32_t i = 0; i < n; ++i) { ids[w][i] = e[i].row; action[w][i] = e[i].action; target[w][i] = (uint32_t)e[i].next; }
    return FX_OK;
}
uint32_t fx_native_ui_page_close(void *p) { (void)p; return 1; }
uint32_t fx_port_enable_toggle(void *p) { (void)p; return 1; }
uint32_t fx_port_manage_modules(void *p) { (void)p; return 1; }
int fx_port_menu_ptp_active(void) { return 0; }
uint32_t fx_port_noop(void *p) { (void)p; return 1; }
uint32_t fx_port_page_opened(void *p) { (void)p; return 1; }
static uint32_t painted;
void fx_port_refresh_page(FxPortState *s, FxNativePage *p) { (void)s; assert(p == screen); ++painted; }
uint32_t fx_port_reset_settings(void *p) { (void)p; return 1; }
uint32_t fx_port_usb_toggle(void *p) { (void)p; return 1; }
int fx_z63_gate_restore_factory(FxPortState *s) { (void)s; return 0; }
int fx_z63_gate_set_dev_mode(FxPortState *s, int on) { (void)s; (void)on; return 0; }
uint32_t fx_z63_menu2_own_slots(FxZ63FeatureState *f, uint32_t o, FxZ63Menu2Slot **out, uint32_t n) { (void)f; (void)o; (void)out; (void)n; return 0; }
uint32_t fx_z63_menu2_place_slots(FxZ63FeatureState *f, uint32_t p, FxZ63Menu2Slot **out, uint32_t n) { (void)f; (void)p; (void)out; (void)n; return 0; }
void fx_z63_menu2_push_event(FxZ63Menu2Slot *q, uint32_t e, uint32_t v) { (void)q; (void)e; (void)v; }
void fx_z63_menu_vg_attach_page(FxNativePage *page) { (void)page; }
void fx_z63_menu_vg_detach_page(FxNativePage *page) { (void)page; }

static void open_page(uint32_t id) {
    int handled = 0;
    if (screen && page_id[which(screen)] == id) return; /* the camera stays */
    const FxNativePage *p = fx_z63_lookup_page(&port, 2u, id, &handled);
    assert(handled && p);
    assert(fx_z63_lookup_page(&port, 2u, id, &handled) == p);   /* asked twice: the same */
    screen = p;
}
static void press(uint32_t row) {
    const int w = which(screen);
    for (uint32_t i = 0; i < count[w]; ++i) if (ids[w][i] == row) {
        const uint32_t next = target[w][i];
        ((uint32_t (*)(void *))action[w][i])(0);
        open_page(next);
        return;
    }
    assert(!"row is not on this page");
}
static int has(uint32_t row) {
    const int w = which(screen);
    for (uint32_t i = 0; i < count[w]; ++i) if (ids[w][i] == row) return 1;
    return 0;
}
static void shows(uint32_t page, uint32_t total) {
    const uint32_t from = page * Z63_LIST_PAGE_ITEMS, to = from + Z63_LIST_PAGE_ITEMS < total ? from + Z63_LIST_PAGE_ITEMS : total;
    for (uint32_t i = 0; i < total; ++i) assert(has(Z63_ROW_LIST_BASE + i) == (i >= from && i < to));
    assert(has(Z63_ROW_LIST_PREV) == (page > 0) && has(Z63_ROW_LIST_NEXT) == (to < total));
}

int main(void) {
    port.feature_state = &state;
    for (uint32_t total = 1; total <= 45u && total <= FX_Z63_MENU2_LIST_MAX; ++total) {
        const uint32_t pages = (total + Z63_LIST_PAGE_ITEMS - 1u) / Z63_LIST_PAGE_ITEMS;
        for (uint32_t before = 0; before < 2u; ++before) {      /* whichever of the two was used last */
            memset(&state, 0, sizeof(state));
            atomic_store(&state.list_active, (uint8_t)before);
            state.menu2.slots[0].in_use = 1u;
            state.menu2.slots[0].list_total = total;
            screen = 0;
            open_page(Z63_PAGE_LIST);
            for (uint32_t round = 0; round < 2u; ++round) {
                for (uint32_t p = 0; p < pages; ++p) { shows(p, total); if (p + 1u < pages) press(Z63_ROW_LIST_NEXT); }
                for (uint32_t p = pages; p-- > 0u;) { shows(p, total); if (p) press(Z63_ROW_LIST_PREV); }
            }
        }
    }
    /* What a module changes while its page is open is drawn once, by the main loop of the menu, and nowhere else. */
    memset(&state, 0, sizeof(state));
    state.menu2.slots[0].in_use = state.menu2.slots[0].enabled = 1u;
    state.menu2.slots[0].list_total = 5u;
    screen = 0;
    open_page(Z63_PAGE_LIST);
    atomic_store(&state.menu2.redraw, 1u);
    fx_z63_menu_repaint();
    assert(!painted && !fx_z63_menu_open());                    /* Fenestra has left the menu */
    atomic_store(&port.menu_attached, 1u);
    fx_z63_menu_repaint();
    assert(!painted && fx_z63_menu_open());                     /* no key yet: which task the menu is, is not known */
    atomic_store(&state.menu2.menu_task, 1u);                   /* as the actions of the rows do it */
    fx_z63_menu_repaint();
    fx_z63_menu_repaint();
    assert(painted == 1u);
    const FxNativePage *const open = screen;
    FxNativePage other;
    screen = &other;                                            /* a page of the camera */
    atomic_store(&state.menu2.redraw, 1u);
    fx_z63_menu_repaint();
    assert(painted == 1u && !fx_z63_menu_open());
    screen = open;
    fx_z63_menu_repaint();
    assert(painted == 2u);
    puts("PASS");
    return 0;
}
'''


class ListPagesTests(unittest.TestCase):
    def test_previous_and_next_reach_every_page(self) -> None:
        cc = shutil.which('clang')
        if not cc:
            self.skipTest('clang not installed')
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'pages.c'
            src.write_text(SOURCE, encoding='utf-8')
            exe = tdir / ('pages.exe' if os.name == 'nt' else 'pages')
            res = subprocess.run([cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-macro-redefined', f'-I{tdir}', f'-I{ROOT}',
                                  f'-I{ROOT / "include"}', f'-I{ROOT / "src/platform/common"}', str(src),
                                  str(ROOT / 'src/memory.c'), '-o', str(exe)], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('PASS', run.stdout)


if __name__ == '__main__':
    unittest.main()
