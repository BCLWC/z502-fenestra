"""Host tests for FXBPKG01/FXBPKG02 boot package builder, selective seek loader,
and Z50II static menu catalog + on-demand load/unload state machine."""
from __future__ import annotations

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "host"))

from module_header import PORTABLE_IDENTITY  # noqa: E402


def _load_bp_tool():
    spec = importlib.util.spec_from_file_location("make_boot_package", ROOT / "tools" / "make-boot-package.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _make_dummy_wlm(seed: bytes, extra_pad: int = 256) -> bytes:
    code = (b"\x1f\x20\x03\xd5" * 16) + seed + (b"\x00" * extra_pad)
    code += b"\x00" * (-len(code) % 4)
    header_bytes = 128
    seg_desc = struct.pack("<6I", 0, header_bytes + 24, len(code), len(code), 5, 16)  # R|X
    body = seg_desc + code
    total = header_bytes + len(body)
    hdr = bytearray(header_bytes)
    hdr[0:8] = b"FENESTRA"
    struct.pack_into("<4I", hdr, 8, 3, header_bytes, 1, 1)  # version=3, header=128, abi=1, isa=1
    hdr[24:56] = PORTABLE_IDENTITY
    hdr[56:88] = hashlib.sha256(body).digest()
    struct.pack_into("<5IQ", hdr, 88, total, len(code), 0, 1, 0, 0x210000)
    struct.pack_into("<3I", hdr, 116, 1, 32768, 16384)  # entry_abi=1, native_stack, user_stack
    return bytes(hdr) + body


C_BOOTPKG_HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "port_bootpkg.h"
#include "fenestra_resources.h"

static uint8_t *g_file = 0;
static uint32_t g_file_len = 0;
static uint32_t g_pos = 0;
static int g_open = 0;
static uint32_t g_bytes_read = 0;
static uint32_t g_seeks = 0;

void *fx_bootpkg_test_alloc(uint32_t bytes) { return calloc(1, bytes); }
void fx_bootpkg_test_free(void *p) { free(p); }

int32_t fx_bootpkg_test_open(const char *path, uint32_t flags, uint32_t attr) {
    (void)path; (void)flags; (void)attr;
    if (!g_file || g_open) return -1;
    g_open = 1;
    g_pos = 0;
    return 7;
}

uint32_t fx_bootpkg_test_read(int32_t fd, void *dst, uint32_t bytes, uint32_t *done) {
    if (!g_open || fd != 7 || !dst || !done) return 0x80000001u;
    uint32_t rem = g_pos < g_file_len ? g_file_len - g_pos : 0u;
    uint32_t n = bytes < rem ? bytes : rem;
    if (n) memcpy(dst, g_file + g_pos, n);
    g_pos += n;
    g_bytes_read += n;
    *done = n;
    return 0u;
}

uint32_t fx_bootpkg_test_close(int32_t fd) {
    if (!g_open || fd != 7) return 0x80000001u;
    g_open = 0;
    return 0u;
}

uint32_t fx_bootpkg_test_seek64(int32_t fd, int64_t off, uint32_t whence, uint64_t *pos) {
    if (!g_open || fd != 7 || !pos) return 0u;
    int64_t next = 0;
    if (whence == FX_SEEK_SET) next = off;
    else if (whence == FX_SEEK_CURRENT) next = (int64_t)g_pos + off;
    else if (whence == FX_SEEK_END) next = (int64_t)g_file_len + off;
    else return 0u;
    if (next < 0 || (uint64_t)next > g_file_len) return 0u;
    g_pos = (uint32_t)next;
    *pos = g_pos;
    ++g_seeks;
    return 1u;
}

static uint8_t *slurp(const char *path, uint32_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return 0; }
    fclose(f);
    *len_out = (uint32_t)n;
    return buf;
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const char *pkg_path = argv[1];
    uint8_t app_id[32];
    for (int i = 0; i < 32; ++i) {
        unsigned v = 0;
        sscanf(argv[2] + i * 2, "%2x", &v);
        app_id[i] = (uint8_t)v;
    }
    g_file = slurp(pkg_path, &g_file_len);
    if (!g_file) { fprintf(stderr, "slurp failed\n"); return 3; }

    FxBootPkg pkg;
    FxFileObserver obs = {0};
    g_bytes_read = 0; g_seeks = 0;
    FxResult r = fx_port_bootpkg_load(&pkg, app_id, obs);
    if (r != FX_OK || !pkg.static_gates || pkg.count != 3u) {
        fprintf(stderr, "load failed r=%d static=%u count=%u\n", (int)r, pkg.static_gates, pkg.count);
        return 4;
    }
    /* Directory-only boot read must NOT read the full multi-entry payload. */
    if (g_bytes_read >= g_file_len) {
        fprintf(stderr, "expected directory-only read, got %u >= %u\n", g_bytes_read, g_file_len);
        return 5;
    }
    /* Entry 2 is not staged yet. */
    if (fx_port_bootpkg_entry_data(&pkg, 2u, 0) != 0) {
        fprintf(stderr, "entry 2 should not be staged before advance\n");
        return 6;
    }
    /* Selectively advance ONLY entry 2 (skipping 0 and 1!). */
    uint32_t before_adv = g_bytes_read;
    r = fx_port_bootpkg_advance(&pkg, 2u);
    if (r != FX_OK) { fprintf(stderr, "advance(2) failed r=%d\n", (int)r); return 7; }
    uint32_t read_for_2 = g_bytes_read - before_adv;
    if (read_for_2 != pkg.entries[2].size) {
        fprintf(stderr, "expected exact size %u read for entry 2, got %u\n", pkg.entries[2].size, read_for_2);
        return 8;
    }
    uint32_t sz2 = 0;
    const uint8_t *d2 = fx_port_bootpkg_entry_data(&pkg, 2u, &sz2);
    if (!d2 || sz2 != pkg.entries[2].size) { fprintf(stderr, "entry_data(2) bad\n"); return 9; }
    FxDiscoveredModule dm;
    r = fx_port_bootpkg_preflight_index(&pkg, 2u, app_id, FX_SDK_CAPS, &dm);
    if (r != FX_OK || strcmp(dm.file, pkg.entries[2].file) != 0) {
        fprintf(stderr, "preflight_index(2) failed r=%d\n", (int)r);
        return 10;
    }
    uint8_t saved_hdr[FX_BOOTPKG_HEADER_BYTES];
    memcpy(saved_hdr, pkg.header, sizeof(saved_hdr));
    if (fx_port_bootpkg_finish(&pkg) != FX_OK) return 11;
    fx_port_bootpkg_release(&pkg);

    /* Reopen with matching header must succeed and stage entry 0 only. */
    r = fx_port_bootpkg_reopen(&pkg, app_id, obs, saved_hdr);
    if (r != FX_OK) { fprintf(stderr, "reopen failed r=%d\n", (int)r); return 12; }
    r = fx_port_bootpkg_advance(&pkg, 0u);
    if (r != FX_OK || !fx_port_bootpkg_entry_data(&pkg, 0u, 0)) {
        fprintf(stderr, "reopen advance(0) failed r=%d\n", (int)r);
        return 13;
    }
    fx_port_bootpkg_release(&pkg);

    /* Reopen with mismatched header must fail with FX_STALE. */
    saved_hdr[100] ^= 0xffu;
    r = fx_port_bootpkg_reopen(&pkg, app_id, obs, saved_hdr);
    if (r != FX_STALE) { fprintf(stderr, "expected FX_STALE, got %d\n", (int)r); return 14; }

    /* Tampering with entry 2 payload must fail integrity on advance(2). */
    g_file[g_file_len - 16u] ^= 0x55u;
    r = fx_port_bootpkg_load(&pkg, app_id, obs);
    if (r != FX_OK) { fprintf(stderr, "reload before tamper failed r=%d\n", (int)r); return 15; }
    r = fx_port_bootpkg_advance(&pkg, 2u);
    if (r != FX_INTEGRITY) { fprintf(stderr, "expected FX_INTEGRITY on tampered entry 2, got %d\n", (int)r); return 16; }
    fx_port_bootpkg_release(&pkg);

    /* Flipping a byte inside FXMC02 menu rows must fail directory load and keep static_gates=1. */
    g_file[g_file_len - 16u] ^= 0x55u;
    g_file[128u + 3u * 128u + 32u] ^= 0x11u;
    r = fx_port_bootpkg_load(&pkg, app_id, obs);
    if (r != FX_INTEGRITY || !pkg.static_gates) {
        fprintf(stderr, "expected FX_INTEGRITY+static_gates=1 on bad FXMC02, got r=%d sg=%u\n", (int)r, pkg.static_gates);
        return 17;
    }
    fx_port_bootpkg_release(&pkg);

    free(g_file);
    printf("BOOTPKG_V2_PASS\n");
    return 0;
}
'''


C_CATALOG_HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "src/platform/z63_c201/z63_features.h"
#include "src/platform/common/port_bootpkg.h"
#include "fenestra_startup_ui.h"

/* Minimal host mocks for z63_plugin_catalog.c + z63_menu_svc.c + z63_menu_text.c */
static FxPortState g_state;
static FxWorkerWait g_wait;
static FxStartupService g_startup;
static FxPtp g_ptp;
static FxLoadTiming g_timing;
static FxZ63FeatureState g_fs;
static FxPortHal g_hal;
static FxResult g_next_load_rc = FX_OK;
static int g_unload_busy_once = 0;
static uint32_t g_load_calls = 0;
static uint32_t g_unload_calls = 0;
static uint32_t g_worker_phase[64];

FxPortState *fx_port_state(void) { return &g_state; }
const FxPortHal *fx_port_hal(void) { return &g_hal; }
FxWorkerWait *fx_port_core_loader_wait(FxPortState *s) { (void)s; return &g_wait; }
FxStartupService *fx_port_core_startup(FxPortState *s) { (void)s; return &g_startup; }
FxPtp *fx_port_core_ptp(FxPortState *s) { (void)s; return &g_ptp; }
FxLoadTiming *fx_port_core_load_timing(FxPortState *s) { (void)s; return &g_timing; }
void *fx_port_allocate(uint32_t bytes) { return calloc(1, bytes); }
void fx_port_release(void *p) { free(p); }
uint32_t fx_port_noop(void *p) { (void)p; return 1u; }
void fx_port_refresh_page(FxPortState *s, FxNativePage *page) { (void)s; (void)page; }
void fx_worker_wait_signal(void *w) { (void)w; }
FxResult fx_native_menu_build(FxNativeMenu *m, const FxNativeMenuProfile *p, uint32_t page,
                              uint32_t title, const FxNativeEntry *e, uint32_t n, const uintptr_t cb[5]) {
    (void)m; (void)p; (void)page; (void)title; (void)e; (void)n; (void)cb;
    return FX_OK;
}
void fx_z63_gate_boot_from_card(FxPortState *s) {
    FxZ63FeatureState *fs = fx_z63_fs(s);
    atomic_store(&fs->gate.booted, 1u);
}
uint32_t fx_z63_gate_lookup_code(FxZ63FeatureState *fs, const char *id) { (void)fs; (void)id; return 0u; }
uint32_t fx_port_worker_phase(const FxPortModuleWorker *w) {
    if (!w) return FX_PORT_WORKER_EMPTY;
    uintptr_t idx = (uintptr_t)w - 1u;
    return idx < 64u ? g_worker_phase[idx] : FX_PORT_WORKER_EMPTY;
}
uint32_t fx_port_worker_error(const FxPortModuleWorker *w) { (void)w; return 0u; }
FxResult fx_port_loader_demand_load(FxPortState *s, uint32_t slot) {
    (void)s;
    ++g_load_calls;
    if (g_next_load_rc != FX_OK) return g_next_load_rc;
    g_worker_phase[slot] = FX_PORT_WORKER_ACTIVE;
    s->workers[slot] = (FxPortModuleWorker *)(uintptr_t)(slot + 1u);
    return FX_OK;
}
FxResult fx_port_loader_demand_unload(FxPortState *s, uint32_t slot) {
    ++g_unload_calls;
    if (g_unload_busy_once) {
        g_unload_busy_once = 0;
        g_worker_phase[slot] = FX_PORT_WORKER_STOPPING;
        return FX_BUSY;
    }
    g_worker_phase[slot] = FX_PORT_WORKER_QUIESCED;
    (void)s;
    return FX_OK;
}

static uint8_t *slurp(const char *path, uint32_t *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return 0; }
    fclose(f);
    *len_out = (uint32_t)n;
    return buf;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    uint32_t pkg_len = 0;
    uint8_t *pkg_buf = slurp(argv[1], &pkg_len);
    if (!pkg_buf) return 3;

    /* Extract verified FXMC02 row slice directly from the generated FXBPKG02 image. */
    uint32_t count = (uint32_t)pkg_buf[16] | ((uint32_t)pkg_buf[17] << 8);
    uint32_t menu_off = (uint32_t)pkg_buf[116] | ((uint32_t)pkg_buf[117] << 8) |
                        ((uint32_t)pkg_buf[118] << 16) | ((uint32_t)pkg_buf[119] << 24);
    const uint8_t *rows = pkg_buf + menu_off + FX_BOOTPKG_MENU_HEADER_BYTES;

    memset(&g_state, 0, sizeof(g_state));
    memset(&g_fs, 0, sizeof(g_fs));
    FxPortModuleWorker *workers[8] = {0};
    g_state.workers = workers;
    g_state.capacity = 8u;
    g_state.feature_state = &g_fs;
    g_state.static_gates = 1u;
    atomic_store(&g_state.phase, 2u);
    atomic_store(&g_state.boot_settled, 1u);
    atomic_store(&g_state.modules, count);
    atomic_store(&g_fs.gate.master_on, 1u);
    atomic_store(&g_fs.gate.booted, 1u);
    atomic_store(&g_fs.gate.enabled_mask, Z63_GATE_DEFAULT_MASK);

    /* 1. Fresh boot with default GATE.CFG -> 0 plugins launched, all 3 visible in categories. */
    uint64_t launch = UINT64_MAX;
    if (fx_z63_install_switches(&g_state, rows, count, &launch) != FX_OK) return 10;
    if (launch != 0u || atomic_load(&g_fs.menu2.catalog_count) != 3u) return 11;
    FxZ63Menu2Slot *out[8];
    if (fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_PHOTO, out, 8) != 1u) return 12;
    if (fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_VIDEO, out, 8) != 1u) return 13;
    if (fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_SYSTEM, out, 8) != 1u) return 14;

    /* 2. User presses OK on slot 0 (colorlut, CAT_PHOTO): marks GATE dirty + queues demand load. */
    fx_z63_catalog_toggle(&g_state, 0u, 0);
    if (!atomic_load(&g_fs.gate.dirty)) return 15;
    if (!(atomic_load(&g_state.demand_load_mask) & 1u)) return 16;
    if (atomic_load(&g_fs.menu2.cat_state[0]) != Z63_CAT_LOADING) return 17;

    /* 3. Loader tick loads slot 0 on-demand. */
    fx_z63_catalog_tick(&g_state);
    if (g_load_calls != 1u || atomic_load(&g_fs.menu2.cat_state[0]) != Z63_CAT_RUNNING) return 18;

    /* 4. Live worker (owner=1) registers its real SUBPAGE row -> hides static slot 0! */
    FxPlatformOwner own0 = {.owner = 1u, .generation = 1u};
    uint64_t cookie = 0;
    FxServiceRequest q = {0};
    FxServiceReply a = {0};
    if (fx_z63_menu_resource(0, FX_RESOURCE_ATTACH, 0, &own0, 100u, &cookie, 0, 0) != FX_OK) return 19;
    FxZ63Menu2Row live = {0};
    live.size = sizeof(live);
    live.version = FX_Z63_MENU2_VERSION;
    memcpy(live.id, "z502_color_lut", 15u);
    live.place = FX_Z63_MENU_PLACE_CAT_PHOTO;
    live.control = FX_Z63_MENU2_CONTROL_SUBPAGE;
    live.visible = live.enabled = 1u;
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_REGISTER;
    q.bytes = sizeof(live);
    memcpy(q.data, &live, sizeof(live));
    if (fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own0, 100u, &cookie, &q, &a) != FX_OK) return 20;
    /* Handle must be > catalog_count (3), and CAT_PHOTO must still have ONLY 1 visible row (the live one). */
    if (a.value[0] <= 3u) return 21;
    if (g_fs.menu2.slots[0].visible != 0u) return 22;
    if (fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_PHOTO, out, 8) != 1u) return 23;
    if (out[0]->control != FX_Z63_MENU2_CONTROL_SUBPAGE) return 24;

    /* 5. User toggles slot 0 OFF in Plugin Switches (allow_unload=1), with 1 BUSY tick before QUIESCED. */
    g_unload_busy_once = 1;
    fx_z63_catalog_toggle(&g_state, 0u, 1);
    if (atomic_load(&g_fs.menu2.cat_state[0]) != Z63_CAT_STOPPING) return 25;
    fx_z63_catalog_tick(&g_state); /* FX_BUSY -> stays stopping */
    if (atomic_load(&g_fs.menu2.cat_state[0]) != Z63_CAT_STOPPING) return 26;
    /* Worker detaches its menu lease during shutdown, then reclaims on next tick. */
    uint32_t freed_live_idx = (uint32_t)a.value[0] - 1u;
    if (fx_z63_menu_resource(0, FX_RESOURCE_DETACH, 0, &own0, 100u, &cookie, 0, 0) != FX_OK) return 27;
    fx_z63_catalog_tick(&g_state);
    if (g_unload_calls != 2u || atomic_load(&g_fs.menu2.cat_state[0]) != Z63_CAT_OFF) return 28;
    if (g_fs.menu2.slots[0].visible != 1u) return 29;
    if (atomic_load(&g_fs.gate.enabled_mask) & (UINT64_C(1) << g_fs.menu2.boot_bits[0])) return 30;
    /* Freed primary live slot resolves seamlessly back to catalog slot 0 (no blank row on parent page). */
    const uint16_t *ftxt = 0; uint32_t fbytes = 0;
    if (!fx_z63_lookup_text_lang(&g_state, 8, (int32_t)(Z63_TEXT_M2_BASE + freed_live_idx * Z63_TEXT_M2_STRIDE), &ftxt, &fbytes) || !fbytes)
        return 54;

    /* 6a. Transient FX_BUSY during demand load marks CAT_FAILED but preserves enabled_mask. */
    atomic_store(&g_fs.gate.dirty, 0u);
    g_next_load_rc = FX_BUSY;
    fx_z63_catalog_toggle(&g_state, 1u, 0);
    atomic_store(&g_fs.gate.dirty, 0u);
    fx_z63_catalog_tick(&g_state);
    if (atomic_load(&g_fs.menu2.cat_state[1]) != Z63_CAT_FAILED) return 31;
    if (!(atomic_load(&g_fs.gate.enabled_mask) & (UINT64_C(1) << g_fs.menu2.boot_bits[1]))) return 32;
    if (atomic_load(&g_fs.gate.dirty) != 0u) return 37;

    /* 6b. OOM (FX_BUDGET) during demand load rolls back enabled_mask and marks CAT_FAILED. */
    g_next_load_rc = FX_BUDGET;
    fx_z63_catalog_toggle(&g_state, 1u, 0);
    fx_z63_catalog_tick(&g_state);
    if (atomic_load(&g_fs.menu2.cat_state[1]) != Z63_CAT_FAILED) return 38;
    if ((atomic_load(&g_fs.gate.enabled_mask) & (UINT64_C(1) << g_fs.menu2.boot_bits[1])) != 0u) return 39;

    /* 7. Simulated reboot with slot 2 enabled in GATE.CFG launches ONLY slot 2. */
    atomic_store(&g_fs.gate.enabled_mask, Z63_GATE_DEFAULT_MASK | (UINT64_C(1) << g_fs.menu2.boot_bits[2]));
    atomic_store(&g_fs.menu2.catalog_count, 0u);
    if (fx_z63_install_switches(&g_state, rows, count, &launch) != FX_OK) return 33;
    if (launch != (UINT64_C(1) << 2)) return 34;

    /* 8. Text resolver returns non-empty localized labels for catalog rows (sub 0 & sub 2). */
    const uint16_t *txt = 0; uint32_t tbytes = 0;
    if (!fx_z63_lookup_text_lang(&g_state, 8, (int32_t)Z63_TEXT_CATALOG_ENTRY, &txt, &tbytes) || !tbytes) return 35;
    if (!fx_z63_lookup_text_lang(&g_state, 8, (int32_t)(Z63_TEXT_M2_BASE + 2u), &txt, &tbytes) || !tbytes) return 36;

    /* 9. Per-plugin auto-start toggle flips ONLY GATE.CFG enabled_mask without unloading the worker,
     *    and FX_Z63_MENU2_UNLOAD_SELF clears auto-start + queues demand unload to 0 B RAM. */
    atomic_store(&g_fs.menu2.cat_state[2], Z63_CAT_RUNNING);
    g_fs.menu2.sub_cat_idx = 2u;
    if (!fx_z63_catalog_autostart_on(&g_fs, 2u)) return 40;
    fx_z63_catalog_toggle_autostart(&g_state, 2u);
    if (fx_z63_catalog_autostart_on(&g_fs, 2u)) return 41;
    if (atomic_load(&g_fs.menu2.cat_state[2]) != Z63_CAT_RUNNING) return 42;
    if (atomic_load(&g_state.demand_unload_mask) & (UINT64_C(1) << 2)) return 43;
    if (!fx_z63_lookup_text_lang(&g_state, 8, (int32_t)Z63_TEXT_SUB_AUTOSTART, &txt, &tbytes) || !tbytes) return 44;
    if (!fx_z63_lookup_text_lang(&g_state, 8, (int32_t)Z63_TEXT_SUB_UNLOAD, &txt, &tbytes) || !tbytes) return 45;
    if (!fx_z63_lookup_text_lang(&g_state, 8, (int32_t)Z63_TEXT_SUB_TITLE, &txt, &tbytes) || !tbytes) return 46;
    /* Re-enable auto-start, then trigger FX_Z63_MENU2_UNLOAD_SELF from owner=3 (slot 2). */
    fx_z63_catalog_toggle_autostart(&g_state, 2u);
    if (!fx_z63_catalog_autostart_on(&g_fs, 2u)) return 47;
    FxPlatformOwner own2 = {.owner = 3u, .generation = 1u};
    uint64_t cookie2 = 0;
    FxServiceRequest uq = {0};
    FxServiceReply ua = {0};
    if (fx_z63_menu_resource(0, FX_RESOURCE_ATTACH, 0, &own2, 200u, &cookie2, 0, 0) != FX_OK) return 48;
    uq.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_UNLOAD_SELF;
    if (fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own2, 200u, &cookie2, &uq, &ua) != FX_OK) return 49;
    if (fx_z63_catalog_autostart_on(&g_fs, 2u)) return 50;
    if (atomic_load(&g_fs.menu2.cat_state[2]) != Z63_CAT_STOPPING) return 51;
    if (!(atomic_load(&g_state.demand_unload_mask) & (UINT64_C(1) << 2))) return 52;
    /* When static_gates == 0, FX_Z63_MENU2_UNLOAD_SELF returns FX_CAPABILITY cleanly. */
    g_state.static_gates = 0u;
    if (fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own2, 200u, &cookie2, &uq, &ua) != FX_CAPABILITY) return 53;
    g_state.static_gates = 1u;

    free(pkg_buf);
    printf("CATALOG_ON_DEMAND_PASS\n");
    return 0;
}
'''


class BootPkgStaticOnDemandTests(unittest.TestCase):
    def test_v2_builder_and_c_selective_loader(self) -> None:
        cc = shutil.which("clang")
        if not cc:
            self.skipTest("clang not installed")
        bp = _load_bp_tool()
        app_id = hashlib.sha256(b"z50ii-c103-test-app").digest()
        with tempfile.TemporaryDirectory() as td:
            tdir = Path(td)
            files = [
                ("colorlut", _make_dummy_wlm(b"colorlut-payload", 512)),
                ("gyro", _make_dummy_wlm(b"gyro-payload", 1024)),
                ("memory", _make_dummy_wlm(b"memory-payload", 768)),
            ]
            img, used = bp.build(
                files,
                identity=app_id,
                catalog=ROOT / "tools" / "z502_static_catalog.json",
                on_demand=True,
            )
            self.assertEqual(used, app_id)
            self.assertEqual(img[:8], b"FXBPKG02")
            ver, hbytes, count, ebytes, tbytes, total, flags, rsv = struct.unpack_from("<IIIIIIII", img, 8)
            self.assertEqual((ver, hbytes, count, ebytes, tbytes, total, flags, rsv),
                             (2, 128, 3, 128, 384, len(img), 4, 0))
            pkg_path = tdir / "BOOTPKG.BIN"
            pkg_path.write_bytes(img)

            # 1) Compile & run port_bootpkg.c selective seek + tamper tests
            src = tdir / "test_bp.c"
            exe = tdir / "test_bp"
            src.write_text(C_BOOTPKG_HARNESS, encoding="utf-8")
            cmd = [
                cc, "-std=c11", "-O1", "-Wall", "-Wextra", "-DFX_BOOTPKG_HOST_TEST",
                f"-I{ROOT / 'include'}", f"-I{ROOT / 'src/platform/common'}",
                str(src),
                str(ROOT / "src/platform/common/port_bootpkg.c"),
                str(ROOT / "src/memory.c"),
                str(ROOT / "src/sha256.c"),
                str(ROOT / "src/module.c"),
                str(ROOT / "src/services.c"),
                "-o", str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f"bootpkg compile failed:\n{res.stderr}")
            run = subprocess.run([str(exe), str(pkg_path), app_id.hex()], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f"bootpkg run failed:\n{run.stdout}\n{run.stderr}")
            self.assertIn("BOOTPKG_V2_PASS", run.stdout)

            # 2) Compile & run Z50II static catalog + on-demand load/unload + OOM rollback tests
            csrc = tdir / "test_cat.c"
            cexe = tdir / "test_cat"
            (tdir / "platform_port_profile.h").write_text(
                "#define FX_PORT_SETUP_PAGE_ID 0x10u\n"
                "#define FX_PORT_STOCK_TEXT_COUNT 1000u\n"
                "#define FX_PORT_STOCK_LANGUAGE_COUNT 10u\n"
                "#define FX_PORT_SETUP_STOCK_ROW_COUNT 20u\n"
                "#define FX_PORT_SETUP_TEMPLATE_ROW_INDEX 0u\n"
                "#define FX_PORT_TARGET_IDENTITY {0}\n"
                "#define FX_TARGET_MODEL \"Z50II\"\n"
                "#define FX_TARGET_VERSION \"C1.03\"\n",
                encoding="utf-8",
            )
            (tdir / "fenestra_port_card_shim.h").write_text("", encoding="utf-8")
            csrc.write_text(C_CATALOG_HARNESS, encoding="utf-8")
            cmd2 = [
                cc, "-std=c11", "-O1", "-Wall", "-Wextra", "-Wno-unused-function",
                f"-I{tdir}", f"-I{ROOT}", f"-I{ROOT / 'include'}",
                f"-I{ROOT / 'src/platform/common'}",
                str(csrc),
                str(ROOT / "src/memory.c"),
                str(ROOT / "src/platform/z63_c201/z63_plugin_catalog.c"),
                str(ROOT / "src/platform/z63_c201/z63_menu_svc.c"),
                str(ROOT / "src/platform/z63_c201/z63_menu_text.c"),
                "-o", str(cexe),
            ]
            res2 = subprocess.run(cmd2, capture_output=True, text=True)
            self.assertEqual(res2.returncode, 0, f"catalog compile failed:\n{res2.stderr}")
            run2 = subprocess.run([str(cexe), str(pkg_path)], capture_output=True, text=True)
            self.assertEqual(run2.returncode, 0, f"catalog run failed:\n{run2.stdout}\n{run2.stderr}")
            self.assertIn("CATALOG_ON_DEMAND_PASS", run2.stdout)

    def test_v1_legacy_still_works(self) -> None:
        bp = _load_bp_tool()
        app_id = hashlib.sha256(b"z50ii-v1-compat").digest()
        img, _ = bp.build([("memory", _make_dummy_wlm(b"v1-test"))], identity=app_id)
        self.assertEqual(img[:8], b"FXBPKG01")


if __name__ == "__main__":
    unittest.main()
