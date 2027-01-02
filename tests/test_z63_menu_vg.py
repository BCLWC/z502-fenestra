"""Host verification for Z50II/Z6III native OpenVG menu vector controls (z63_menu_vg.c)."""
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

HARNESS = r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/platform/z63_c201/z63_menu_vg.h"
#include "fenestra_native_display.h"

static FxPortState g_port;
static FxZ63FeatureState g_fs;
static FxPortHal g_hal;
static FxPtp g_ptp;
static FxStartupService g_startup;

FxPortState *fx_port_state(void) { return &g_port; }
const FxPortHal *fx_port_hal(void) { return &g_hal; }
FxPtp *fx_port_core_ptp(FxPortState *s) { (void)s; return &g_ptp; }
FxStartupService *fx_port_core_startup(FxPortState *s) { (void)s; return &g_startup; }

/* ---- Mock Nikon OpenVG + GUI driver ---- */
static uint32_t g_orig_draws, g_acq, g_rel, g_paths_created, g_paths_destroyed;
static uint32_t g_paints_created, g_paints_destroyed, g_draw_calls, g_clear_calls;
static uint32_t g_last_colors[16], g_color_n;
static int32_t g_vg_state[0x1200];
static uint32_t g_cur_paint = 77u;
static uint32_t g_cur_mat[9] = {0x3f800000u, 0, 0, 0, 0x3f800000u, 0, 0, 0, 0x3f800000u};
static uint32_t g_last_rgba;
static float g_min_x = 1e9f, g_max_x = -1e9f, g_min_y = 1e9f, g_max_y = -1e9f;
static _Alignas(8) uint8_t g_row_obj[0x140];

static void *mock_cur_page(void) { return 0; }
static uint32_t mock_row_draw(void *row, void *progress) {
    (void)row; (void)progress;
    ++g_orig_draws;
    return 1u;
}
static void *mock_find_row(uint32_t id, void *container) {
    (void)container;
    return (*(uint32_t *)g_row_obj == id) ? g_row_obj : 0;
}
static void mock_bind(void *obj) { (void)obj; }
static uint32_t mock_dims(void *obj) { (void)obj; return 720u | (480u << 16); }
static void mock_acq(void) { ++g_acq; }
static void mock_rel(void) { ++g_rel; }
static void mock_rgba(uint32_t hex, void *out) {
    g_last_rgba = hex;
    float *f = (float *)out;
    f[0] = ((hex >> 24) & 255u) / 255.0f;
    f[1] = ((hex >> 16) & 255u) / 255.0f;
    f[2] = ((hex >> 8) & 255u) / 255.0f;
    f[3] = (hex & 255u) / 255.0f;
}
static uint32_t mock_vg_create_path_target(void) { return 0; }
uint32_t fx_z63_vg_create_path(uintptr_t fn) {
    assert(fn == (uintptr_t)mock_vg_create_path_target);
    ++g_paths_created;
    return 100u + g_paths_created;
}
static void mock_destroy_path(uint32_t p) { assert(p > 100u); ++g_paths_destroyed; }
static void mock_append_path(uint32_t p, int32_t nseg, const uint8_t *segs, const void *coords) {
    assert(p > 100u && nseg > 0 && segs && coords);
    const float *cf = (const float *)coords;
    int32_t ci = 0;
    for (int32_t i = 0; i < nseg; ++i) {
        assert(segs[i] == 0u || segs[i] == 2u || segs[i] == 4u);
        if (segs[i] == 2u || segs[i] == 4u) {
            float x = cf[ci++], y = cf[ci++];
            if (x < g_min_x) g_min_x = x;
            if (x > g_max_x) g_max_x = x;
            if (y < g_min_y) g_min_y = y;
            if (y > g_max_y) g_max_y = y;
        }
    }
}
static void mock_draw_path(uint32_t p, uint32_t mode) {
    assert(p > 100u && mode == 2u);
    ++g_draw_calls;
    if (g_color_n < 16u) g_last_colors[g_color_n++] = g_last_rgba;
}
static void mock_clear_path(uint32_t p, uint32_t caps) { assert(p > 100u && caps == 0xfffu); ++g_clear_calls; }
static uint32_t mock_create_paint(void) { ++g_paints_created; return 200u + g_paints_created; }
static void mock_destroy_paint(uint32_t p) { assert(p > 200u); ++g_paints_destroyed; }
static void mock_set_paint(uint32_t p, uint32_t mode) { assert(mode == 2u); g_cur_paint = p; }
static uint32_t mock_get_paint(uint32_t mode) { assert(mode == 2u); return g_cur_paint; }
static void mock_set_param_i(uint32_t p, uint32_t k, int32_t v) { (void)p; (void)k; (void)v; }
static void mock_set_param_fv(uint32_t p, uint32_t k, int32_t n, const void *v) { (void)p; (void)k; (void)n; (void)v; }
static uint32_t mock_vg_geti(uint32_t k) { return k < 0x1200u ? (uint32_t)g_vg_state[k] : 0u; }
static void mock_vg_seti(uint32_t k, int32_t v) { if (k < 0x1200u) g_vg_state[k] = v; }
static void mock_get_mat(void *out) { memcpy(out, g_cur_mat, sizeof(g_cur_mat)); }
static void mock_load_mat(const void *in) { memcpy(g_cur_mat, in, sizeof(g_cur_mat)); }

const FxNativeDisplayProfile fx_native_display_profile = {
    .row_draw = (uintptr_t)mock_row_draw,
    .native_menu_find_row_by_id = (uintptr_t)mock_find_row,
    .gui_bind_target = (uintptr_t)mock_bind,
    .gui_target_dimensions = (uintptr_t)mock_dims,
    .native_graphics_acquire = (uintptr_t)mock_acq,
    .native_graphics_release = (uintptr_t)mock_rel,
    .native_rgba_float_conversion = (uintptr_t)mock_rgba,
    .vgCreatePath = (uintptr_t)mock_vg_create_path_target,
    .vgDestroyPath = (uintptr_t)mock_destroy_path,
    .vgAppendPathData = (uintptr_t)mock_append_path,
    .vgDrawPath = (uintptr_t)mock_draw_path,
    .vgClearPath = (uintptr_t)mock_clear_path,
    .vgCreatePaint = (uintptr_t)mock_create_paint,
    .vgDestroyPaint = (uintptr_t)mock_destroy_paint,
    .vgSetPaint = (uintptr_t)mock_set_paint,
    .vgGetPaint = (uintptr_t)mock_get_paint,
    .vgSetParameteri = (uintptr_t)mock_set_param_i,
    .vgSetParameterfv = (uintptr_t)mock_set_param_fv,
    .vgGeti = (uintptr_t)mock_vg_geti,
    .vgSeti = (uintptr_t)mock_vg_seti,
    .vgGetMatrix = (uintptr_t)mock_get_mat,
    .vgLoadMatrix = (uintptr_t)mock_load_mat,
};

static void copy_u16(uint16_t *dst, const uint16_t *src) {
    uint32_t i = 0u;
    while (src[i]) { dst[i] = src[i]; ++i; }
    dst[i] = 0u;
}

static void reset_vg_counters(void) {
    g_orig_draws = g_acq = g_rel = g_draw_calls = g_clear_calls = g_color_n = 0u;
    g_paths_created = g_paths_destroyed = g_paints_created = g_paints_destroyed = 0u;
    g_min_x = g_min_y = 1e9f; g_max_x = g_max_y = -1e9f;
}

static void test_q4_f32_exact(void) {
    const int32_t vals[] = {0, 1, -1, 16, -16, 24, 48, 255, 720 * 16, -480 * 16, 12345, -67890};
    for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); ++i) {
        uint32_t bits = fx_z63_vg_q4_to_f32(vals[i]);
        float got = 0.0f;
        memcpy(&got, &bits, 4);
        float want = (float)vals[i] / 16.0f;
        assert(got == want);
    }
}

static void test_classifiers(void) {
    memset(&g_port, 0, sizeof(g_port));
    memset(&g_fs, 0, sizeof(g_fs));
    g_port.feature_state = &g_fs;
    atomic_store(&g_fs.menu2.catalog_count, 2u);
    g_fs.menu2.boot_bits[0] = 29u;
    g_fs.menu2.boot_bits[1] = 25u;
    atomic_store(&g_fs.gate.enabled_mask, UINT64_C(1) << 29u);
    atomic_store(&g_fs.menu2.cat_state[0], Z63_CAT_RUNNING);
    atomic_store(&g_fs.menu2.cat_state[1], Z63_CAT_RUNNING);

    FxZ63VgSpec sp;
    /* 1. Auto-start toggle */
    g_fs.menu2.sub_cat_idx = 0u;
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_SUB_AUTOSTART, &sp);
    assert(sp.kind == Z63_VG_TOGGLE && sp.level == 1u);
    g_fs.menu2.sub_cat_idx = 1u;
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_SUB_AUTOSTART, &sp);
    assert(sp.kind == Z63_VG_TOGGLE && sp.level == 0u);

    /* 2. Catalog switches: slot 0 Auto (Amber=1), slot 1 Once (Cyan=2) */
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_CATALOG_BASE + 0u, &sp);
    assert(sp.kind == Z63_VG_TOGGLE && sp.level == 1u);
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_CATALOG_BASE + 1u, &sp);
    assert(sp.kind == Z63_VG_TOGGLE && sp.level == 2u);

    /* 3. Color LUT strength (4-option CHOICE without Off -> 4-segment bar) */
    FxZ63Menu2Slot *cl = &g_fs.menu2.slots[3];
    cl->in_use = 1u; cl->control = FX_Z63_MENU2_CONTROL_CHOICE;
    cl->option_count = 4u; cl->value = 2u;
    copy_u16(cl->options[0], u"25%");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_M2_BASE + 3u, &sp);
    assert(sp.kind == Z63_VG_SEGMENTS && sp.count == 4u && sp.level == 3u);

    /* 4. PhotoFX list rows: grain 6-bar, size 3-radio, mist 4-bar, date 4-radio */
    static uint16_t labels[FX_Z63_MENU2_LIST_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16];
    FxZ63Menu2Slot *pfx = &g_fs.menu2.slots[4];
    pfx->in_use = 1u; pfx->control = FX_Z63_MENU2_CONTROL_LIST;
    strcpy(pfx->id, "z502_photofx");
    pfx->list_total = 6u; pfx->list_labels = labels;
    g_fs.menu2.list_slot_idx = 4u;
    copy_u16(labels[1], u"* 纹理强度  4 级");
    copy_u16(labels[2], u"* 纹理大小  大 9×9");
    copy_u16(labels[3], u"* 柔焦 Mist  黑柔 强");
    copy_u16(labels[4], u"* 日期水印  YYYY.MM.DD");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 1u, &sp);
    assert(sp.kind == Z63_VG_SEGMENTS && sp.count == 6u && sp.level == 4u);
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 2u, &sp);
    assert(sp.kind == Z63_VG_RADIO && sp.count == 3u && sp.level == 2u && sp.accent == 1u);
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 3u, &sp);
    assert(sp.kind == Z63_VG_SEGMENTS && sp.count == 4u && sp.level == 2u);
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 4u, &sp);
    assert(sp.kind == Z63_VG_RADIO && sp.count == 4u && sp.level == 1u);

    /* 5. Generic volume ratio (3/5), 音量 4级 5-bar, 音色 4-radio, selectable toggle, info skip */
    strcpy(pfx->id, "z502_recbeep");
    copy_u16(labels[5], u"  音量: 3/5");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 5u, &sp);
    assert(sp.kind == Z63_VG_SEGMENTS && sp.count == 5u && sp.level == 3u);
    copy_u16(labels[5], u"  音量: 4级");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 5u, &sp);
    assert(sp.kind == Z63_VG_SEGMENTS && sp.count == 5u && sp.level == 4u);
    copy_u16(labels[5], u"  音色: 双音 (升/降)");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 5u, &sp);
    assert(sp.kind == Z63_VG_RADIO && sp.count == 4u && sp.level == 1u);
    copy_u16(labels[5], u"* 开始 + 停止");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 5u, &sp);
    assert(sp.kind == Z63_VG_TOGGLE && sp.level == 1u);
    copy_u16(labels[5], u"  测试: 开始音");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_LIST_BASE + 5u, &sp);
    assert(sp.kind == Z63_VG_NONE);

    /* 6. 10-option CHOICE (lens_info) -> 5-segment light bar */
    cl->option_count = 10u; cl->value = 0u;
    copy_u16(cl->options[0], u"Off");
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_M2_BASE + 3u, &sp);
    assert(sp.kind == Z63_VG_SEGMENTS && sp.count == 5u && sp.level == 0u);
    cl->value = 9u;
    fx_z63_menu_vg_classify(&g_port, &g_fs, Z63_ROW_M2_BASE + 3u, &sp);
    assert(sp.kind == Z63_VG_SEGMENTS && sp.count == 5u && sp.level == 5u);
    fx_z63_menu_vg_classify(&g_port, &g_fs, 0x7ff7u, &sp);
    assert(sp.kind == Z63_VG_NONE);
}

static void test_attach_draw_and_state_restore(void) {
    g_hal.ui.current_page = mock_cur_page;
    atomic_store(&g_port.menu_attached, 1u);
    FxNativePage page = {0};
    FxNativeDescriptor desc = {0};
    FxNativeRow rows[1] = {0};
    rows[0].word[6] = Z63_ROW_SUB_AUTOSTART;
    desc.count = 1u;
    desc.rows = (uintptr_t)rows;
    page.descriptor = (uintptr_t)&desc;
    page.content = 0x1000u;

    memset(g_row_obj, 0, sizeof(g_row_obj));
    *(uint32_t *)g_row_obj = Z63_ROW_SUB_AUTOSTART;
    *(uintptr_t *)(g_row_obj + 0x48u) = (uintptr_t)mock_row_draw;
    g_row_obj[0x28u] = 1u; /* visible */
    g_row_obj[0x29u] = 1u; /* enabled */
    g_row_obj[0x2au] = 0u; /* unfocused */
    uint16_t *rc = (uint16_t *)(g_row_obj + 0x10u);
    rc[0] = 76u; rc[1] = 100u; rc[2] = 680u; rc[3] = 150u;

    g_fs.menu2.sub_cat_idx = 0u; /* autostart ON */
    fx_z63_menu_vg_attach_page(&page);
    uintptr_t ext = *(uintptr_t *)(g_row_obj + 0xb0u);
    assert(ext != 0u);
    assert(*(uintptr_t *)(g_row_obj + 0x48u) == (uintptr_t)mock_row_draw);

    /* Unfocused draw: preserves VG state (including scissor=1), creates/destroys 1 path+paint, draws inside row */
    g_vg_state[0x1131] = 1; /* text clip scissor active before row draw */
    g_vg_state[0x1100] = 0x1401;
    reset_vg_counters();
    uint32_t r = ((uint32_t (*)(void *, void *, void *))ext)(g_row_obj, 0, 0);
    assert(r == 1u && g_orig_draws == 1u && g_acq == 1u && g_rel == 1u);
    assert(g_paths_created == 1u && g_paths_destroyed == 1u);
    assert(g_paints_created == 1u && g_paints_destroyed == 1u);
    assert(g_draw_calls == 2u); /* capsule + knob */
    assert(g_last_colors[0] == 0xF2B800FFu && g_last_colors[1] == 0xFFFFFFFFu);
    assert(g_vg_state[0x1131] == 1 && g_vg_state[0x1100] == 0x1401 && g_cur_paint == 77u);
    /* Bottom-up bounds inside [76..680] x [480-150..480-100] = [330..380] */
    assert(g_min_x >= 600.0f && g_max_x <= 666.0f && g_min_y >= 330.0f && g_max_y <= 380.0f);

    /* Focused (yellow highlight bar): capsule flips to deep dark ink #181818FF */
    g_row_obj[0x2au] = 1u;
    reset_vg_counters();
    r = ((uint32_t (*)(void *, void *, void *))ext)(g_row_obj, 0, 0);
    assert(r == 1u && g_draw_calls == 2u && g_last_colors[0] == 0x181818FFu);

    /* Disjoint clip rect skips VG draw even when stock draw returns 1 */
    uint16_t off_clip[4] = {0u, 300u, 640u, 400u};
    reset_vg_counters();
    r = ((uint32_t (*)(void *, void *, void *))ext)(g_row_obj, off_clip, 0);
    assert(r == 1u && g_orig_draws == 1u && g_draw_calls == 0u);

    /* Detach restores +0xb0 back to 0 */
    fx_z63_menu_vg_detach_page(&page);
    assert(*(uintptr_t *)(g_row_obj + 0xb0u) == 0u);
}

int main(void) {
    test_q4_f32_exact();
    test_classifiers();
    test_attach_draw_and_state_restore();
    printf("Z63_MENU_VG_PASS\n");
    return 0;
}
'''


class Z63MenuVgHostTests(unittest.TestCase):
    def test_openvg_menu_controls(self) -> None:
        cc = shutil.which('clang') or shutil.which('gcc') or shutil.which('cc')
        if not cc:
            self.skipTest('no C compiler')
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'vg_harness.c'
            src.write_text(HARNESS, encoding='utf-8')
            exe = tdir / ('vg_harness.exe' if os.name == 'nt' else 'vg_harness')
            cmd = [
                cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                '-Wno-macro-redefined',
                f'-I{tdir}', f'-I{ROOT}', f'-I{ROOT / "include"}', f'-I{ROOT / "src/platform/common"}',
                str(src),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z63_c201/z63_menu_vg.c'),
                '-lm', '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, f'run failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('Z63_MENU_VG_PASS', run.stdout)


if __name__ == '__main__':
    unittest.main()
