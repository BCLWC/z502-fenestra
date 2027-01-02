"""Host unit tests for Milestone 2A Z6III gate, menu2, callback, and file services."""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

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
static int g_font_detached;
static int g_linux_revoked;
static int g_ptp_enabled;
static uint32_t g_refreshed;
static int32_t g_open_fd = -1;
static uint8_t g_mock_file[64];
static uint32_t g_mock_file_len;
static int g_mock_hide_cfg;

static int32_t mock_open(const char *p, uint32_t f, uint32_t a) {
    (void)f; (void)a;
    if (p && strstr(p, "GATE.NEW")) return 42;
    if (p && strstr(p, "GATE.CFG") && g_mock_file_len && !g_mock_hide_cfg) return 41;
    return -1;
}
static uint32_t mock_read(int32_t fd, void *buf, uint32_t n, uint32_t *done) {
    (void)fd;
    uint32_t c = n < g_mock_file_len ? n : g_mock_file_len;
    memcpy(buf, g_mock_file, c);
    *done = c;
    return 0u;
}
static uint32_t mock_write(int32_t fd, const void *buf, uint32_t n, uint32_t *done, void *x) {
    (void)fd; (void)x;
    uint32_t c = n <= sizeof(g_mock_file) ? n : (uint32_t)sizeof(g_mock_file);
    memcpy(g_mock_file, buf, c);
    g_mock_file_len = c;
    *done = c;
    return 0u;
}
static uint32_t mock_close(int32_t fd) { (void)fd; g_open_fd = -1; return 0u; }
static uint32_t mock_unlink(const char *p) { (void)p; return 0u; }
static uint32_t mock_rename(const char *a, const char *b) { (void)a; (void)b; return 0u; }

FxPortState *fx_port_state(void) { return &g_port; }
void *fx_port_allocate(uint32_t n) { return calloc(1u, n); }
static int g_released;
void fx_port_release(void *p) { ++g_released; free(p); }
FxPtp *fx_port_core_ptp(FxPortState *s) { (void)s; return &g_ptp; }
void fx_ptp_enable(FxPtp *p, int on) { (void)p; g_ptp_enabled = on; }
void fx_linux_revoke(void) { g_linux_revoked = 1; }
void fx_port_refresh_page(FxPortState *s, FxNativePage *pg) {
    (void)s;
    uint8_t active = atomic_load_explicit(&g_fs.list_active, memory_order_acquire) & 1u;
    if (pg == &g_fs.list_menus[active].page) assert(!atomic_load(&g_fs.menu2.lock));
    ++g_refreshed;
}
void fx_z63_font_detach(FxPortState *s) { (void)s; g_font_detached = 1; }
void fx_z63_catalog_unload_now(FxPortState *s, uint32_t idx, int clear_autostart) { (void)s; (void)idx; (void)clear_autostart; }
void fx_z63_module_services_stop_all(void) {}
void fx_z63_module_services_tick(void) {}

/* Satisfy FX_PORT_CARD_* indirect calls by overriding pointers in host test via wrapper macros. */
#define MOCK_IO_DEFINED 1
'''

# To avoid executing raw firmware hex addresses from FX_PORT_CARD_READ/WRITE/CLOSE on host,
# we test the pure/service functions directly with a tiny platform_port_profile.h stub!
STUB_PROFILE = r'''
#ifndef FX_PLATFORM_PORT_PROFILE_H
#define FX_PLATFORM_PORT_PROFILE_H
#include <stdint.h>
int32_t test_card_open(const char *p, uint32_t f, uint32_t a);
uint32_t test_card_unlink(const char *p);
uint32_t test_card_rename(const char *a, const char *b);
uint32_t test_card_read(int32_t fd, void *buf, uint32_t n, uint32_t *done);
uint32_t test_card_write(int32_t fd, const void *buf, uint32_t n, uint32_t *done, void *x);
uint32_t test_card_close(int32_t fd);
uint32_t test_card_seek(int32_t fd, int64_t offset, uint32_t whence, uint64_t *position);
#define FX_PORT_CARD_SEEK64 ((uintptr_t)test_card_seek)
#define FX_PORT_CARD_READ ((uintptr_t)test_card_read)
#define FX_PORT_CARD_WRITE ((uintptr_t)test_card_write)
#define FX_PORT_CARD_CLOSE ((uintptr_t)test_card_close)
#define FX_PORT_CARD_DIR_OPEN ((uintptr_t)0)
#define FX_PORT_CARD_DIR_CLOSE ((uintptr_t)0)
#define FX_PORT_CARD_DIR_NEXT ((uintptr_t)0)
#define FX_PORT_CARD_OPEN ((uintptr_t)test_card_open)
#define FX_PORT_CARD_UNLINK ((uintptr_t)test_card_unlink)
#define FX_PORT_CARD_RENAME ((uintptr_t)test_card_rename)
#define FX_PORT_HEAP_ALLOCATE ((uintptr_t)0)
#define FX_PORT_HEAP_RELEASE ((uintptr_t)0)
#define FX_PORT_TASK_DELAY ((uintptr_t)0)
#define FX_PORT_SETUP_PAGE_ID 690u
#define FX_PORT_SETUP_STOCK_ROW_COUNT 50u
#define FX_PORT_SETUP_TEMPLATE_ROW_INDEX 47u
#define FX_PORT_STOCK_TEXT_COUNT 3285u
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
#define FX_TARGET_MODEL "Nikon Z6III"
#define FX_TARGET_VERSION "C 2.01"
#define FX_TARGET_RECORD_IDENTITY 630201u
#define FX_TARGET_BOOT_DRIVE 'B'
#endif
'''

MAIN_TEST = r'''
#include "fenestra_resources.h"
static void (*g_during_open)(void);
/* a file whose every byte is known, and a card that gives some of them wrong */
enum { CARD_FD = 200 };
static uint32_t g_card_size, g_card_at, g_card_reads, g_card_seeks, g_card_unaligned, g_card_fail_read, g_card_no_seek;
static uint32_t g_wrong_reads, g_wrong_at, g_wrong_bytes;   /* bit n: read number n is wrong from this byte of the file on */
static uint8_t card_byte(uint32_t at) { return (uint8_t)(at * 7u + (at >> 8) * 13u + (at >> 16)); }
static uint32_t blocks_read(uint8_t *to, uint32_t n, uint32_t *done) {
    const uint32_t number = g_card_reads++;
    if (((uintptr_t)to & 511u) || (n & 511u) || (g_card_at & 511u)) ++g_card_unaligned;
    *done = 0u;
    if (g_card_fail_read && number + 1u == g_card_fail_read) return 5u;
    if (n > g_card_size - g_card_at) n = g_card_size - g_card_at;
    for (uint32_t i = 0u; i < n; ++i) {
        const uint32_t at = g_card_at + i;
        to[i] = card_byte(at);
        if (number < 32u && (g_wrong_reads >> number & 1u) && at - g_wrong_at < g_wrong_bytes) to[i] ^= (uint8_t)(0x55u + number);
    }
    g_card_at += n; *done = n;
    return 0u;
}
uint32_t test_card_seek(int32_t fd, int64_t offset, uint32_t whence, uint64_t *position) {
    ++g_card_seeks;
    if (fd != CARD_FD || whence || g_card_no_seek) return 0u;
    g_card_at = (uint32_t)offset; *position = (uint64_t)offset;
    return 1u;
}
int32_t test_card_open(const char *p, uint32_t f, uint32_t a) {
    if (g_during_open) {
        void (*hook)(void) = g_during_open;
        g_during_open = 0;
        hook();
    }
    if (p && strstr(p, "RACE.BIN")) return 60 + (int32_t)(uint8_t)p[12];
    if (p && strstr(p, "BLOCKS.BIN")) { g_card_at = 0u; return CARD_FD; }
    return mock_open(p, f, a);
}
uint32_t test_card_unlink(const char *p) { return mock_unlink(p); }
uint32_t test_card_rename(const char *a, const char *b) { return mock_rename(a, b); }
uint32_t test_card_read(int32_t fd, void *buf, uint32_t n, uint32_t *done) {
    return fd == CARD_FD ? blocks_read(buf, n, done) : mock_read(fd, buf, n, done);
}
uint32_t test_card_write(int32_t fd, const void *buf, uint32_t n, uint32_t *done, void *x) { return mock_write(fd, buf, n, done, x); }
uint32_t test_card_close(int32_t fd) { return fd == CARD_FD ? 0u : mock_close(fd); }

static void test_gate(void) {
    memset(&g_port, 0, sizeof(g_port));
    memset(&g_fs, 0, sizeof(g_fs));
    g_port.feature_state = &g_fs;
    fx_z63_gate_init(&g_fs);

    uint8_t rec[Z63_GATE_RECORD_BYTES];
    assert(fx_z63_gate_record_encode(1, Z63_GATE_DEFAULT_MASK | Z63_GATE_VOLATILE_DEV_MASK, rec) == Z63_GATE_OK);
    int m = 0; uint64_t mask = 0;
    assert(fx_z63_gate_record_decode(rec, sizeof(rec), &m, &mask) == Z63_GATE_OK);
    assert(m == 1);
    assert(mask == Z63_GATE_DEFAULT_MASK);
    assert((mask & Z63_GATE_VOLATILE_DEV_MASK) == 0u);

    /* Corrupt CRC rejected */
    rec[20] ^= 0xffu;
    assert(fx_z63_gate_record_decode(rec, sizeof(rec), &m, &mask) != Z63_GATE_OK);

    /* FXGT3 backward compat */
    rec[20] ^= 0xffu;
    rec[4] = '3';
    /* Recompute CRC-32 */
    uint32_t crc = 0xffffffffu;
    for (uint32_t i = 0; i < 20u; ++i) {
        crc ^= rec[i];
        for (uint32_t b = 0; b < 8u; ++b)
            crc = (crc >> 1) ^ ((uint32_t)(-(int32_t)(crc & 1u)) & 0xedb88320u);
    }
    crc = ~crc;
    memcpy(rec + 20, &crc, 4u);
    assert(fx_z63_gate_record_decode(rec, sizeof(rec), &m, &mask) == Z63_GATE_OK);
    assert(m == 1 && mask == Z63_GATE_DEFAULT_MASK);

    /* Master OFF skips unarmed rollbacks and clears dev_mode */
    assert(fx_z63_gate_set_dev_mode(&g_port, 1) == Z63_GATE_OK);
    assert(atomic_load(&g_fs.gate.dev_mode) == 1u);
    g_font_detached = g_linux_revoked = 0;
    assert(fx_z63_gate_set_master(&g_port, 0) == Z63_GATE_OK);
    assert(g_fs.gate.failed_rollback_mask == 0u);
    assert(atomic_load(&g_fs.gate.dev_mode) == 0u);
    assert(g_linux_revoked == 1);

    /* Dev mode strictly gated on master_on (3B) */
    assert(fx_z63_gate_set_dev_mode(&g_port, 1) == Z63_GATE_ERR_GATED);
    assert(atomic_load(&g_fs.gate.dev_mode) == 0u);

    /* Save/boot round-trip on active B: drive */
    assert(fx_z63_gate_set_master(&g_port, 1) == Z63_GATE_OK);
    assert(fx_z63_gate_save_to_card(&g_port) == Z63_GATE_OK);
    assert(g_mock_file_len == Z63_GATE_RECORD_BYTES);
    atomic_store(&g_fs.gate.booted, 0u);
    fx_z63_gate_boot_from_card(&g_port);
    assert(atomic_load(&g_fs.gate.booted) == 1u);
    assert(atomic_load(&g_fs.gate.master_on) == 1u);

    /* Power-loss recovery: missing GATE.CFG falls back to valid GATE.NEW and marks dirty. */
    g_mock_hide_cfg = 1;
    atomic_store(&g_fs.gate.booted, 0u);
    atomic_store(&g_fs.gate.dirty, 0u);
    fx_z63_gate_boot_from_card(&g_port);
    g_mock_hide_cfg = 0;
    assert(atomic_load(&g_fs.gate.booted) == 1u);
    assert(atomic_load(&g_fs.gate.dirty) == 1u);

    /* Mid-save toggle preserves dirty=1 so the second change is not lost. */
    static const uint32_t k_toggle_code = Z63_MENU2_GATE_BASE + 3u;
    void (*saved_hook)(void) = g_during_open;
    (void)saved_hook;
    assert(fx_z63_gate_set_feature(&g_port, k_toggle_code, 1) == Z63_GATE_OK);
    atomic_store(&g_fs.gate.dirty, 1u);
    g_fs.gate.on_card_valid = 0u;
    static const uint32_t k_second_code = Z63_MENU2_GATE_BASE + 4u;
    /* Inline toggle during write via mock_open hook helper below. */
    extern void mid_save_toggle(void);
    g_during_open = mid_save_toggle;
    assert(fx_z63_gate_save_to_card(&g_port) == Z63_GATE_OK);
    assert(atomic_load(&g_fs.gate.dirty) == 1u);
    assert(fx_z63_gate_get_feature(&g_fs, k_second_code) == 1);
}
void mid_save_toggle(void) {
    assert(fx_z63_gate_set_feature(&g_port, Z63_MENU2_GATE_BASE + 4u, 1) == Z63_GATE_OK);
}

static void test_menu2(void) {
    fx_z63_menu_svc_init(&g_fs);
    uint64_t cookie = 0u;
    FxPlatformOwner own = {.owner = 7u, .generation = 1u};
    FxServiceRequest q; FxServiceReply a;
    memset(&q, 0, sizeof(q)); memset(&a, 0, sizeof(a));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_ATTACH, 0, &own, 99u, &cookie, 0, 0) == FX_OK);

    /* PLACE_INFO */
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_PLACE_INFO;
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);
    assert((a.value[0] & (1u << FX_Z63_MENU_PLACE_CAT_SYSTEM)) != 0u);
    assert((a.value[0] & (1u << FX_Z63_MENU_PLACE_CAT_ASSIST)) != 0u);
    assert((a.value[0] & (1u << FX_Z63_MENU_PLACE_CAT_DEBUG)) != 0u);

    /* REGISTER 488 B */
    FxZ63Menu2Row row;
    memset(&row, 0, sizeof(row));
    row.size = sizeof(row); row.version = FX_Z63_MENU2_VERSION;
    strcpy(row.id, "lang_switch");
    row.place = FX_Z63_MENU_PLACE_CAT_SYSTEM;
    row.control = FX_Z63_MENU2_CONTROL_TOGGLE;
    row.order = 10; row.visible = 1u; row.enabled = 1u;
    row.title_zh[0] = 'L';
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_REGISTER;
    q.bytes = sizeof(row); memcpy(q.data, &row, sizeof(row));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);
    uint32_t handle = (uint32_t)a.value[0];
    assert(handle == 1u);

    /* UPDATE 148 B */
    FxZ63Menu2Update upd;
    memset(&upd, 0, sizeof(upd));
    upd.handle = handle; upd.value = 1u; upd.visible = 1u; upd.enabled = 1u;
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_UPDATE;
    q.bytes = sizeof(upd); memcpy(q.data, &upd, sizeof(upd));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);
    assert(g_fs.menu2.slots[0].value == 1u);

    /* Push & pop EVENT 16 B */
    fx_z63_menu2_push_event(&g_fs.menu2.slots[0], 1u, 1u);
    uint32_t req2[2] = {handle, 0u};
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_EVENT;
    q.bytes = 8u; memcpy(q.data, req2, 8u);
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);
    assert(a.bytes == sizeof(FxZ63Menu2Event));

    /* LIST_SET 600 B */
    FxZ63Menu2ListChunk chunk;
    memset(&chunk, 0, sizeof(chunk));
    chunk.handle = handle; chunk.total = 3u; chunk.offset = 0u; chunk.count = 3u; chunk.selected = 1u;
    chunk.labels[0][0] = 'A'; chunk.labels[1][0] = 'B'; chunk.labels[2][0] = 'C';
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_LIST_SET;
    q.bytes = sizeof(chunk); memcpy(q.data, &chunk, sizeof(chunk));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);
    assert(g_fs.menu2.slots[0].list_total == 3u && g_fs.menu2.slots[0].list_labels[1][0] == 'B');

    /* LIST_SET from a worker thread must NOT call fx_port_refresh_page (GUI_MUTEX deadlock);
     * it marks menu2.dirty so the GUI thread refreshes safely. */
    uint32_t before = g_refreshed;
    g_fs.menu2.slots[0].control = FX_Z63_MENU2_CONTROL_LIST;
    atomic_store_explicit(&g_fs.list_active, 0u, memory_order_release);
    atomic_store_explicit(&g_fs.list_built, 1u, memory_order_release);
    atomic_store_explicit(&g_fs.menu2.dirty, 0u, memory_order_release);
    g_fs.menu2.list_slot_idx = 0u;
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);
    assert(g_refreshed == before);
    assert(atomic_load_explicit(&g_fs.menu2.dirty, memory_order_acquire) == 1u);
    atomic_store_explicit(&g_fs.list_built, 0u, memory_order_release);

    /* REGISTER in ASSIST and DEBUG places */
    FxZ63Menu2Row r_extra;
    memset(&r_extra, 0, sizeof(r_extra));
    r_extra.size = sizeof(r_extra); r_extra.version = FX_Z63_MENU2_VERSION;
    strcpy(r_extra.id, "assist_test");
    r_extra.place = FX_Z63_MENU_PLACE_CAT_ASSIST;
    r_extra.control = FX_Z63_MENU2_CONTROL_ACTION;
    r_extra.visible = 1u; r_extra.enabled = 1u;
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_REGISTER;
    q.bytes = sizeof(r_extra); memcpy(q.data, &r_extra, sizeof(r_extra));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);
    strcpy(r_extra.id, "debug_test");
    r_extra.place = FX_Z63_MENU_PLACE_CAT_DEBUG;
    memcpy(q.data, &r_extra, sizeof(r_extra));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 99u, &cookie, &q, &a) == FX_OK);

    /* DETACH cleans up slots. The GUI task may still be drawing a label it looked up before, so the list buffer
     * stays with the slot, is cleared for its next user, and is released only when the menu is torn down. */
    const uint16_t (*drawn)[FX_Z63_MENU2_LIST_LABEL_UTF16] =
        (const uint16_t (*)[FX_Z63_MENU2_LIST_LABEL_UTF16])g_fs.menu2.slots[0].list_labels;
    int released = g_released;
    assert(fx_z63_menu_resource(0, FX_RESOURCE_DETACH, 0, &own, 99u, &cookie, 0, 0) == FX_OK);
    assert(!g_fs.menu2.slots[0].in_use && !g_fs.menu2.slots[0].list_total && g_released == released);
    assert(drawn[1][0] == 'B');
    assert(fx_z63_menu_resource(0, FX_RESOURCE_ATTACH, 0, &own, 100u, &cookie, 0, 0) == FX_OK);
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_REGISTER;
    q.bytes = sizeof(row); memcpy(q.data, &row, sizeof(row));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, 100u, &cookie, &q, &a) == FX_OK && a.value[0] == 1u);
    assert(g_fs.menu2.slots[0].list_labels == (void *)drawn && drawn[1][0] == 0u && g_released == released);
    assert(fx_z63_menu_resource(0, FX_RESOURCE_DETACH, 0, &own, 100u, &cookie, 0, 0) == FX_OK);
    fx_z63_menu_svc_free(&g_fs);
    assert(!g_fs.menu2.slots[0].list_labels && g_released == released + 1);
}

static FxResult file_call(uint64_t token, uint32_t cmd, const char *name, uint64_t handle, FxServiceReply *a) {
    uint64_t cookie = 1u;
    FxServiceRequest q;
    FxFileRequest r;
    memset(&q, 0, sizeof(q)); memset(&r, 0, sizeof(r)); memset(a, 0, sizeof(*a));
    r.mode = FX_FILE_READ_ONLY;
    r.handle = handle;
    if (name) strcpy(r.name, name);
    q.arg[2] = cmd; q.bytes = sizeof(r); memcpy(q.data, &r, sizeof(r));
    return fx_z63_file_resource(0, FX_RESOURCE_CALL, 0, 0, token, &cookie, &q, a);
}

static uint64_t g_second_handle;
static void second_module_opens(void) {
    FxServiceReply a;
    assert(file_call(22u, FX_FILE_OPEN, "2_RACE.BIN", 0u, &a) == FX_OK);
    g_second_handle = a.value[0];
}

/* A card open sleeps, so another module can open its own file meanwhile. Both must keep their file. */
static void test_file_open_race(void) {
    FxServiceReply a;
    memset(g_fs.files, 0, sizeof(g_fs.files));
    g_during_open = second_module_opens;
    assert(file_call(11u, FX_FILE_OPEN, "1_RACE.BIN", 0u, &a) == FX_OK);
    uint64_t first = a.value[0];
    assert(first && g_second_handle && first != g_second_handle);
    assert(file_call(11u, FX_FILE_CLOSE, 0, first, &a) == FX_OK);
    assert(file_call(22u, FX_FILE_CLOSE, 0, g_second_handle, &a) == FX_OK);
    /* an open that fails gives its slot back */
    for (uint32_t i = 0u; i < 3u * Z63_FILE_SLOTS; ++i)
        assert(file_call(11u, FX_FILE_OPEN, "MISSING.BIN", 0u, &a) == FX_EMPTY);
}

/* the whole file in pieces as a module reads them; FX_OK only when every byte is right */
static FxResult read_blocks_file(uint32_t size, uint32_t piece) {
    static uint64_t cookie = 1u;
    FxServiceReply a;
    FxResult e;
    uint32_t at = 0u;
    g_card_size = size;
    g_card_reads = g_card_seeks = g_card_unaligned = 0u;
    memset(&g_fs.file_news, 0, sizeof(g_fs.file_news));
    assert(file_call(11u, FX_FILE_OPEN, "THEMES/BLOCKS.BIN", 0u, &a) == FX_OK);
    const uint64_t handle = a.value[0];
    for (;;) {
        FxServiceRequest q;
        FxFileRequest r;
        memset(&q, 0, sizeof(q)); memset(&r, 0, sizeof(r)); memset(&a, 0, sizeof(a));
        r.handle = handle;
        r.bytes = at ? piece : 32u;                             /* a header first, as the theme and font files have it */
        q.arg[2] = FX_FILE_READ; q.bytes = sizeof(r); memcpy(q.data, &r, sizeof(r));
        e = fx_z63_file_resource(0, FX_RESOURCE_CALL, 0, 0, 11u, &cookie, &q, &a);
        if (e != FX_OK || !a.bytes) break;
        assert(a.bytes == (size - at < r.bytes ? size - at : r.bytes));     /* short only at the end */
        for (uint32_t i = 0u; i < a.bytes; ++i) assert(a.data[i] == card_byte(at + i));
        at += a.bytes;
    }
    if (e == FX_OK) assert(at == size);
    const int released = g_released;
    assert(file_call(11u, FX_FILE_CLOSE, 0, handle, &a) == FX_OK && g_released == released + (g_card_reads ? 1 : 0));
    assert(!g_card_unaligned);
    return e;
}

/* Whole aligned blocks, each read twice: bytes that arrive wrong never reach the module. */
static void test_file_blocks(void) {
    static const uint32_t sizes[] = {0u, 1u, 31u, 32u, 511u, 512u, 800u, 8191u, 8192u, 8193u, 16384u, 272704u};
    const FxZ63FileNews *news = &g_fs.file_news;
    fx_z63_core_svcs_init(&g_fs);
    for (uint32_t i = 0u; i < sizeof(sizes) / sizeof(*sizes); ++i)
        assert(read_blocks_file(sizes[i], FX_SERVICE_BYTES) == FX_OK && !news->again && news->files == 1u);
    assert(news->blocks == 34u && g_card_seeks == 34u);
    assert(read_blocks_file(20000u, 7u) == FX_OK && news->blocks == 3u);
    /* the first copy wrong, the second one wrong, both wrong in their own way */
    g_wrong_at = 8292u; g_wrong_bytes = 32u;
    for (uint32_t bad = 1u; bad < 4u; ++bad) {
        g_wrong_reads = bad << 2;               /* reads 0 and 1 are the first block */
        assert(read_blocks_file(20000u, FX_SERVICE_BYTES) == FX_OK && news->blocks == 3u);
        assert(news->again == 1u && !news->lost && news->block_at == 8192u && news->from == 100u && news->bytes == 32u &&
               news->block_bytes == 8192u && !strcmp(news->name, "THEMES\\BLOCKS.BIN"));
    }
    /* never twice the same: an error, and nothing wrong handed over */
    g_wrong_reads = UINT32_MAX;
    assert(read_blocks_file(20000u, FX_SERVICE_BYTES) == FX_INTEGRITY && news->lost == 1u && news->again == 4u);
    g_wrong_reads = 0u;
    g_card_fail_read = 2u;
    assert(read_blocks_file(20000u, FX_SERVICE_BYTES) == FX_IO);
    g_card_fail_read = 0u; g_card_no_seek = 1u;
    assert(read_blocks_file(20000u, FX_SERVICE_BYTES) == FX_IO);
    g_card_no_seek = 0u;
    /* a module that is stopped gives its buffer back, one that faulted does not */
    for (uint32_t op = FX_RESOURCE_DETACH; op; op = op == FX_RESOURCE_DETACH ? FX_RESOURCE_PANIC : 0u) {
        FxServiceReply a;
        FxServiceRequest q;
        FxFileRequest r;
        uint64_t cookie = 1u;
        memset(&q, 0, sizeof(q)); memset(&r, 0, sizeof(r));
        assert(file_call(11u, FX_FILE_OPEN, "BLOCKS.BIN", 0u, &a) == FX_OK);
        r.handle = a.value[0]; r.bytes = 32u;
        q.arg[2] = FX_FILE_READ; q.bytes = sizeof(r); memcpy(q.data, &r, sizeof(r));
        assert(fx_z63_file_resource(0, FX_RESOURCE_CALL, 0, 0, 11u, &cookie, &q, &a) == FX_OK);
        const int released = g_released;
        assert(fx_z63_file_resource(0, op, 0, 0, 11u, &cookie, 0, 0) == FX_OK);
        assert(g_released == released + (op == FX_RESOURCE_DETACH) && !g_fs.files[0].used && !g_fs.files[0].raw);
    }
}

static void test_file_and_callbacks(void) {
    fx_z63_core_svcs_init(&g_fs);
    assert(fx_z63_file_rel_allowed("LANG.CFG", 8u) == 1);
    assert(fx_z63_file_rel_allowed("FONTS\\ZH_CN.HIF", 15u) == 1);
    assert(fx_z63_file_rel_allowed("..\\SECRET", 9u) == 0);
    assert(fx_z63_file_rel_allowed("A:\\FENESTRA\\X", 13u) == 0);
    assert(fx_z63_file_rel_allowed("\\ROOT", 5u) == 0);
    assert(fx_z63_file_rel_allowed("BAD*.CFG", 8u) == 0);
    assert(fx_z63_file_rel_allowed("a/./b", 5u) == 0);

    uint64_t cookie = 0u;
    FxPlatformOwner own = {.owner = 5u, .generation = 2u};
    FxServiceRequest q; FxServiceReply a;
    memset(&q, 0, sizeof(q)); memset(&a, 0, sizeof(a));
    assert(fx_z63_callback_resource(0, FX_RESOURCE_ATTACH, 0, &own, 1u, &cookie, 0, 0) == FX_OK);
    FxZ63CallbackFeature cf = {FX_Z63_CB_ZH_FONT, 0u};
    q.arg[2] = FX_Z63_CB_ATTACH; q.bytes = sizeof(cf); memcpy(q.data, &cf, sizeof(cf));
    assert(fx_z63_callback_resource(0, FX_RESOURCE_CALL, 0, &own, 1u, &cookie, &q, &a) == FX_OK);
    atomic_store(&g_fs.callbacks[0].req_kind, 1u);
    atomic_store(&g_fs.callbacks[0].req_seq, 7u);
    q.arg[2] = FX_Z63_CB_POLL;
    assert(fx_z63_callback_resource(0, FX_RESOURCE_CALL, 0, &own, 1u, &cookie, &q, &a) == FX_OK);
    assert(a.value[0] == 7u && a.value[1] == 1u);
    FxZ63CallbackAck ack = {FX_Z63_CB_ZH_FONT, 7u, 0u, 0u};
    q.arg[2] = FX_Z63_CB_ACK; q.bytes = sizeof(ack); memcpy(q.data, &ack, sizeof(ack));
    assert(fx_z63_callback_resource(0, FX_RESOURCE_CALL, 0, &own, 1u, &cookie, &q, &a) == FX_OK);
    assert(atomic_load(&g_fs.callbacks[0].ack_seq) == 7u);
}

int main(void) {
    test_gate();
    test_menu2();
    test_file_and_callbacks();
    test_file_open_race();
    test_file_blocks();
    printf("Z63 MILESTONE 2 HOST TESTS PASS\n");
    return 0;
}
'''


class Z63Milestone2HostTests(unittest.TestCase):
    def test_gate_menu2_file_and_callbacks(self) -> None:
        cc = shutil.which('clang')
        if not cc:
            self.skipTest('clang not installed')
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'harness.c'
            src.write_text(HARNESS + MAIN_TEST, encoding='utf-8')
            exe = tdir / ('harness.exe' if os.name == 'nt' else 'harness')
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Wno-unused-function',
                *(['-D_CRT_SECURE_NO_WARNINGS'] if os.name == 'nt' else []),
                f'-I{tdir}', f'-I{ROOT}', f'-I{ROOT / "include"}',
                f'-I{ROOT / "src/platform/common"}',
                str(src),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z63_c201/z63_ext_gate.c'),
                str(ROOT / 'src/platform/z63_c201/z63_menu_svc.c'),
                str(ROOT / 'src/platform/z63_c201/z63_core_svcs.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('PASS', run.stdout)

    def test_gate_lookup_survives_a_row_that_goes_away(self) -> None:
        cc = shutil.which('clang')
        if not cc:
            self.skipTest('clang not installed')
        main = r'''
int32_t test_card_open(const char *p, uint32_t f, uint32_t a) { return mock_open(p, f, a); }
uint32_t test_card_unlink(const char *p) { return mock_unlink(p); }
uint32_t test_card_rename(const char *a, const char *b) { return mock_rename(a, b); }
uint32_t test_card_read(int32_t fd, void *buf, uint32_t n, uint32_t *done) { return mock_read(fd, buf, n, done); }
uint32_t test_card_seek(int32_t fd, int64_t offset, uint32_t whence, uint64_t *position) {
    (void)fd; (void)offset; (void)whence; (void)position; return 0u;
}
uint32_t test_card_write(int32_t fd, const void *buf, uint32_t n, uint32_t *done, void *x) { return mock_write(fd, buf, n, done, x); }
uint32_t test_card_close(int32_t fd) { return mock_close(fd); }

/* The row's module unregisters it between two lookups. */
static uint32_t g_lookups;
FxZ63Menu2Slot *fx_z63_menu2_find_by_id(FxZ63FeatureState *fs, const char *id) {
    (void)id;
    return g_lookups++ ? 0 : &fs->menu2.slots[0];
}
uint32_t fx_z63_menu2_find_by_gate(FxZ63FeatureState *fs, uint32_t code) { (void)fs; return code; }

int main(void) {
    g_fs.menu2.slots[0].gate_code = Z63_MENU2_GATE_BASE + 3u;
    assert(fx_z63_gate_lookup_code(&g_fs, "somebody.plugin") == Z63_MENU2_GATE_BASE + 3u);
    assert(fx_z63_gate_lookup_code(&g_fs, "somebody.plugin") == 0u);
    printf("PASS\n");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'harness.c'
            src.write_text(HARNESS + main, encoding='utf-8')
            exe = tdir / ('harness.exe' if os.name == 'nt' else 'harness')
            res = subprocess.run([
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Wno-unused-function',
                *(['-D_CRT_SECURE_NO_WARNINGS'] if os.name == 'nt' else []),
                f'-I{tdir}', f'-I{ROOT}', f'-I{ROOT / "include"}', f'-I{ROOT / "src/platform/common"}',
                str(src), str(ROOT / 'src/memory.c'), str(ROOT / 'src/platform/z63_c201/z63_ext_gate.c'),
                '-o', str(exe),
            ], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')

    def test_menu2_concurrency_and_status_diag(self) -> None:
        cc = shutil.which('clang')
        if not cc:
            self.skipTest('clang not installed')
        extra_harness = r'''
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef HANDLE TestThread;
#define TEST_THREAD_RET DWORD WINAPI
#define TEST_THREAD_ARG LPVOID
#else
#include <pthread.h>
typedef pthread_t TestThread;
#define TEST_THREAD_RET void *
#define TEST_THREAD_ARG void *
#endif

static _Atomic uint32_t g_barrier_go;
static _Atomic uint32_t g_ready_count;

typedef struct {
    uint64_t token;
    uint32_t owner_id;
    uint32_t handles[10];
    int ok;
} WorkerArg;

static TEST_THREAD_RET reg_worker(TEST_THREAD_ARG arg) {
    WorkerArg *wa = (WorkerArg *)arg;
    FxPlatformOwner own = {.owner = wa->owner_id, .generation = 1u};
    uint64_t cookie = 0u;
    assert(fx_z63_menu_resource(0, FX_RESOURCE_ATTACH, 0, &own, wa->token, &cookie, 0, 0) == FX_OK);
    atomic_fetch_add(&g_ready_count, 1u);
    while (!atomic_load(&g_barrier_go)) {}
    wa->ok = 1;
    for (uint32_t i = 0u; i < 10u; ++i) {
        FxZ63Menu2Row row;
        memset(&row, 0, sizeof(row));
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        snprintf(row.id, sizeof(row.id), "t%u.r%u", wa->owner_id, i);
        row.place = FX_Z63_MENU_PLACE_CAT_ASSIST;
        row.control = FX_Z63_MENU2_CONTROL_ACTION;
        row.order = (int32_t)(wa->owner_id * 100u + i);
        row.visible = 1u;
        row.enabled = 1u;
        FxServiceRequest q; FxServiceReply a;
        memset(&q, 0, sizeof(q)); memset(&a, 0, sizeof(a));
        q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_REGISTER;
        q.bytes = sizeof(row);
        memcpy(q.data, &row, sizeof(row));
        FxResult r = fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, wa->token, &cookie, &q, &a);
        for (int retry = 0; r == FX_BUSY && retry < 100; ++retry)
            r = fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own, wa->token, &cookie, &q, &a);
        if (r != FX_OK || !a.value[0]) { wa->ok = 0; return 0; }
        wa->handles[i] = (uint32_t)a.value[0];
    }
    return 0;
}

static int u16_contains_ascii(const uint16_t *s, const char *needle) {
    size_t nlen = strlen(needle);
    for (size_t i = 0u; s[i]; ++i) {
        size_t j = 0u;
        while (j < nlen && s[i + j] == (uint16_t)(uint8_t)needle[j]) ++j;
        if (j == nlen) return 1;
    }
    return 0;
}

static FxStartupService g_startup;
FxStartupService *fx_port_core_startup(FxPortState *s) { (void)s; return &g_startup; }
uint32_t fx_core_loader_version(void) { return 0u; }
uint32_t fx_port_worker_phase(const FxPortModuleWorker *w) { (void)w; return 0u; }
uint32_t fx_port_worker_error(const FxPortModuleWorker *w) { (void)w; return 0u; }
int32_t test_card_open(const char *p, uint32_t f, uint32_t a) { return mock_open(p, f, a); }
uint32_t test_card_unlink(const char *p) { return mock_unlink(p); }
uint32_t test_card_rename(const char *a, const char *b) { return mock_rename(a, b); }
uint32_t test_card_read(int32_t fd, void *buf, uint32_t n, uint32_t *done) { return mock_read(fd, buf, n, done); }
uint32_t test_card_seek(int32_t fd, int64_t offset, uint32_t whence, uint64_t *position) {
    (void)fd; (void)offset; (void)whence; (void)position; return 0u;
}
uint32_t test_card_write(int32_t fd, const void *buf, uint32_t n, uint32_t *done, void *x) { return mock_write(fd, buf, n, done, x); }
uint32_t test_card_close(int32_t fd) { return mock_close(fd); }

int main(void) {
    memset(&g_port, 0, sizeof(g_port));
    memset(&g_fs, 0, sizeof(g_fs));
    g_port.feature_state = &g_fs;
    fx_z63_gate_init(&g_fs);
    fx_z63_menu_svc_init(&g_fs);

    WorkerArg wa1 = {.token = 1001u, .owner_id = 1u};
    WorkerArg wa2 = {.token = 2002u, .owner_id = 2u};
    TestThread t1, t2;
#ifdef _WIN32
    t1 = CreateThread(0, 0, reg_worker, &wa1, 0, 0);
    t2 = CreateThread(0, 0, reg_worker, &wa2, 0, 0);
    assert(t1 && t2);
    while (atomic_load(&g_ready_count) < 2u) {}
    atomic_store(&g_barrier_go, 1u);
    assert(WaitForSingleObject(t1, INFINITE) == WAIT_OBJECT_0);
    assert(WaitForSingleObject(t2, INFINITE) == WAIT_OBJECT_0);
    CloseHandle(t1);
    CloseHandle(t2);
#else
    assert(pthread_create(&t1, 0, reg_worker, &wa1) == 0);
    assert(pthread_create(&t2, 0, reg_worker, &wa2) == 0);
    while (atomic_load(&g_ready_count) < 2u) {}
    atomic_store(&g_barrier_go, 1u);
    assert(pthread_join(t1, 0) == 0);
    assert(pthread_join(t2, 0) == 0);
#endif
    assert(wa1.ok && wa2.ok);

    /* Verify 20 unique handles and all 20 visible via place_slots. */
    uint8_t seen[Z63_MENU2_SLOTS + 1u] = {0};
    for (uint32_t i = 0u; i < 10u; ++i) {
        assert(wa1.handles[i] >= 1u && wa1.handles[i] <= Z63_MENU2_SLOTS);
        assert(!seen[wa1.handles[i]]); seen[wa1.handles[i]] = 1u;
        assert(wa2.handles[i] >= 1u && wa2.handles[i] <= Z63_MENU2_SLOTS);
        assert(!seen[wa2.handles[i]]); seen[wa2.handles[i]] = 1u;
    }
    FxZ63Menu2Slot *slots[Z63_MENU2_SLOTS];
    assert(fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_ASSIST, slots, Z63_MENU2_SLOTS) == 20u);

    /* menu2_update does not deadlock, sets dirty on value/visibility change, and skips no-op updates. */
    atomic_store(&g_fs.menu2.dirty, 0u);
    FxPlatformOwner own1 = {.owner = 1u, .generation = 1u};
    uint64_t cookie1 = 1u;
    FxZ63Menu2Update upd;
    memset(&upd, 0, sizeof(upd));
    upd.handle = wa1.handles[0];
    upd.value = 1u; upd.visible = 1u; upd.enabled = 1u;
    FxServiceRequest q; FxServiceReply a;
    memset(&q, 0, sizeof(q)); memset(&a, 0, sizeof(a));
    q.arg[2] = (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_UPDATE;
    q.bytes = sizeof(upd); memcpy(q.data, &upd, sizeof(upd));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own1, 1001u, &cookie1, &q, &a) == FX_OK);
    assert(atomic_load(&g_fs.menu2.dirty) == 1u);
    atomic_store(&g_fs.menu2.dirty, 0u);
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own1, 1001u, &cookie1, &q, &a) == FX_OK);
    assert(atomic_load(&g_fs.menu2.dirty) == 0u);
    upd.visible = 0u;
    memcpy(q.data, &upd, sizeof(upd));
    assert(fx_z63_menu_resource(0, FX_RESOURCE_CALL, 0, &own1, 1001u, &cookie1, &q, &a) == FX_OK);
    assert(atomic_load(&g_fs.menu2.dirty) == 1u);

    /* A detach that cannot take the lock must be retried: FX_OK would end the lease and leave the rows behind. */
    atomic_store(&g_fs.menu2.lock, 1u);
    assert(fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_ASSIST, slots, Z63_MENU2_SLOTS) == Z63_MENU2_BUSY);
    assert(fx_z63_menu_resource(0, FX_RESOURCE_DETACH, 0, &own1, 1001u, &cookie1, 0, 0) == FX_BUSY);
    assert(cookie1 == 1u);
    atomic_store(&g_fs.menu2.lock, 0u);

    /* Detach wa1 -> 10 slots remain, detach wa2 -> 0 slots remain. */
    assert(fx_z63_menu_resource(0, FX_RESOURCE_DETACH, 0, &own1, 1001u, &cookie1, 0, 0) == FX_OK);
    assert(fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_ASSIST, slots, Z63_MENU2_SLOTS) == 10u);
    FxPlatformOwner own2 = {.owner = 2u, .generation = 1u};
    uint64_t cookie2 = 1u;
    assert(fx_z63_menu_resource(0, FX_RESOURCE_DETACH, 0, &own2, 2002u, &cookie2, 0, 0) == FX_OK);
    assert(fx_z63_menu2_place_slots(&g_fs, FX_Z63_MENU_PLACE_CAT_ASSIST, slots, Z63_MENU2_SLOTS) == 0u);

    /* format_status diagnostics: 2 healthy owners, 5 menu2 slots -> (A2 M5). */
    FxPlatformOwner o0, o1;
    memset(&o0, 0, sizeof(o0)); memset(&o1, 0, sizeof(o1));
    atomic_store(&o0.phase, FX_OWNER_RUNNING);
    atomic_store(&o1.phase, FX_OWNER_FINISHED);
    FxPlatformOwner *owners[2] = {&o0, &o1};
    g_port.owners = owners;
    atomic_store(&g_port.modules, 2u);
    for (uint32_t i = 0u; i < 5u; ++i) g_fs.menu2.slots[i].in_use = 1u;
    const uint16_t *txt = 0; uint32_t bytes = 0u;
    assert(fx_z63_lookup_text_lang(&g_port, 0, (int32_t)Z63_TEXT_STATUS, &txt, &bytes) == 1);
    assert(u16_contains_ascii(txt, "(A2 M5)"));

    /* 1 faulted owner (FX_INTEGRITY=10) at slot 1, 2 menu2 slots -> (A1 F1-1 E10 M2). */
    atomic_store(&o1.phase, FX_OWNER_FAULT);
    atomic_store(&o1.first_error, (uint32_t)FX_INTEGRITY);
    for (uint32_t i = 2u; i < 5u; ++i) g_fs.menu2.slots[i].in_use = 0u;
    assert(fx_z63_lookup_text_lang(&g_port, 0, (int32_t)Z63_TEXT_STATUS, &txt, &bytes) == 1);
    assert(u16_contains_ascii(txt, "(A1 F1-1 E10 M2)"));
    assert(!u16_contains_ascii(txt, "@"));

    printf("Z63 MENU2 CONCURRENCY & STATUS DIAG PASS\n");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'conc_harness.c'
            src.write_text(HARNESS + extra_harness, encoding='utf-8')
            exe = tdir / ('conc_harness.exe' if os.name == 'nt' else 'conc_harness')
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Wno-unused-function',
                *(['-pthread'] if os.name != 'nt' else []),
                *(['-D_CRT_SECURE_NO_WARNINGS'] if os.name == 'nt' else []),
                f'-I{tdir}', f'-I{ROOT}', f'-I{ROOT / "include"}',
                f'-I{ROOT / "src/platform/common"}',
                str(src),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z63_c201/z63_ext_gate.c'),
                str(ROOT / 'src/platform/z63_c201/z63_menu_svc.c'),
                str(ROOT / 'src/platform/z63_c201/z63_menu_text.c'),
                str(ROOT / 'src/platform/z63_c201/z63_core_svcs.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('PASS', run.stdout)

    def test_shutter_native_menu_host(self) -> None:
        cc = shutil.which('clang') or shutil.which('gcc') or shutil.which('cc')
        if not cc:
            self.skipTest('no C compiler')
        src_code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/platform/z63_c201/module_services/port_abi/port_wav_shutter.h"
#include "src/platform/z63_c201/module_services/core/shutter_sound.h"

extern void fx_test_shutter_native_pick(uint32_t row);
extern uint32_t fx_test_shutter_preview_count(void);
extern void fx_test_shutter_reset_previews(void);

static uint32_t g_route_word = 0x94000001u; /* bl instruction -> FW_ROUTE_READY */
static uint8_t g_dma_buf[FX_SHUTTER_CAP];
static uint8_t g_mod_pcm[1920];
static int g_master = 1;

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    (void)at; (void)bytes;
    return (const volatile uint8_t *)&g_route_word;
}
uint64_t fx_test_ticks(void) { return 0u; }
int fx_z63_port_master_on(void) { return g_master; }
FxResult fx_platform_module_transfer(FxPlatformOwner *owner, uint64_t addr, void *dst, uint32_t bytes, uint32_t to_mod) {
    (void)owner; (void)to_mod;
    memcpy(dst, (const void *)(uintptr_t)addr, bytes);
    return FX_OK;
}
/* Override pool_alloc via direct call path? core/shutter_sound.c uses fx_shutter_sound_memory which returns 0 on host.
 * So test NATIVE_SET_LIST, NATIVE_POLL, validation, CLEAR-keeps-menu, stop-unhooks-menu, and PREVIEW safely. */
int main(void) {
    (void)g_dma_buf;
    (void)g_mod_pcm;
    FxPlatformOwner own;
    memset(&own, 0, sizeof(own));
    FxServiceRequest q;
    FxServiceReply a;
    memset(&q, 0, sizeof(q));
    memset(&a, 0, sizeof(a));

    /* Invalid count > WAVS_NATIVE_MAX rejected */
    WavsNativeList nl;
    memset(&nl, 0, sizeof(nl));
    nl.count = WAVS_NATIVE_MAX + 1u;
    q.bytes = (uint32_t)sizeof(nl);
    memcpy(q.data, &nl, sizeof(nl));
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_SET_LIST, &q, &a) == FX_ARGUMENT);

    /* selected > count rejected */
    memset(&nl, 0, sizeof(nl));
    nl.count = 2u;
    nl.selected = 3u;
    strcpy(nl.names[0], "CLICK2.WAV");
    strcpy(nl.names[1], "HAJIMI.WAV");
    memcpy(q.data, &nl, sizeof(nl));
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_SET_LIST, &q, &a) == FX_ARGUMENT);

    /* Non-NUL-terminated name rejected */
    nl.selected = 1u;
    memset(nl.names[0], 'A', WAVS_NAME_MAX);
    memcpy(q.data, &nl, sizeof(nl));
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_SET_LIST, &q, &a) == FX_ARGUMENT);

    /* Valid 2-file list installs native menu */
    memset(nl.names[0], 0, WAVS_NAME_MAX);
    strcpy(nl.names[0], "CLICK2.WAV");
    nl.selected = 0u;
    memcpy(q.data, &nl, sizeof(nl));
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_SET_LIST, &q, &a) == FX_OK);
    assert(a.value[0] == 1u);

    /* Poll shows installed=1, seq=0 */
    memset(&q, 0, sizeof(q));
    memset(&a, 0, sizeof(a));
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_POLL, &q, &a) == FX_OK);
    assert(a.bytes == sizeof(WavsNativeEvent));
    WavsNativeEvent ev;
    memcpy(&ev, a.data, sizeof(ev));
    assert(ev.installed == 1u && ev.seq == 0u && ev.selected == 0u);

    /* User picks row 6 (second custom WAV -> pick=2) */
    fx_test_shutter_native_pick(6u);
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_POLL, &q, &a) == FX_OK);
    memcpy(&ev, a.data, sizeof(ev));
    assert(ev.installed == 1u && ev.seq == 1u && ev.selected == 2u);

    /* CLEAR must NOT unhook native menu */
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_CLEAR, &q, &a) == FX_OK);
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_POLL, &q, &a) == FX_OK);
    memcpy(&ev, a.data, sizeof(ev));
    assert(ev.installed == 1u && ev.seq == 1u);

    /* PREVIEW when inactive is a no-op */
    fx_test_shutter_reset_previews();
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_PREVIEW, &q, &a) == FX_OK);
    assert(fx_test_shutter_preview_count() == 0u);

    /* User picks stock row 1 (Type B -> pick=0) */
    fx_test_shutter_native_pick(1u);
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_POLL, &q, &a) == FX_OK);
    memcpy(&ev, a.data, sizeof(ev));
    assert(ev.installed == 1u && ev.seq == 2u && ev.selected == 0u);

    /* stop() unhooks native menu */
    fx_shutter_sound_stop();
    assert(fx_shutter_sound_call(&own, FX_Z63_WAV_OP_NATIVE_POLL, &q, &a) == FX_OK);
    memcpy(&ev, a.data, sizeof(ev));
    assert(ev.installed == 0u);

    printf("SHUTTER NATIVE MENU HOST PASS\n");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            src = tdir / 'shutter_native_harness.c'
            src.write_text(src_code, encoding='utf-8')
            exe = tdir / ('shutter_native_harness.exe' if os.name == 'nt' else 'shutter_native_harness')
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra',
                f'-I{ROOT}', f'-I{ROOT / "include"}',
                f'-I{ROOT / "src/platform/common"}',
                f'-I{ROOT / "src/platform/z63_c201/module_services"}',
                f'-I{ROOT / "src/platform/z63_c201/module_services/core"}',
                f'-I{ROOT / "src/platform/z63_c201/module_services/port_abi"}',
                str(src),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/core/shutter_sound.c'),
                str(ROOT / 'src/platform/z63_c201/module_services/shutter_sound.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('PASS', run.stdout)

    def test_z63_removable_media_ram_boot_flag(self):
        """z63_on_state_init keeps FX_STARTUP_FLAG in RAM so stale B_*.FLG never locks out plugins."""
        cc = shutil.which('clang') or shutil.which('gcc') or shutil.which('cc')
        if not cc:
            self.skipTest('no host C compiler available')
        src_code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/platform/z63_c201/z63_features.h"

static FxPortState g_port;
static FxStartupService g_startup;
static FxPlatform g_base_platform;
static FxNamedBinding g_base_bindings[1];

typedef struct {
    uint8_t data[3][64];
    uint32_t size[3];
    uint32_t reads[3];
    uint32_t creates[3];
    uint32_t removes[3];
} FakeCard;

static FakeCard g_card;

static FxResult card_read(void *ctx, uint32_t id, uint8_t *out, uint32_t cap, uint32_t *bytes) {
    FakeCard *c = ctx;
    assert(id <= FX_STARTUP_CFG1);
    ++c->reads[id];
    if (!c->size[id]) { *bytes = 0u; return FX_EMPTY; }
    uint32_t n = c->size[id] < cap ? c->size[id] : cap;
    memcpy(out, c->data[id], n);
    *bytes = n;
    return FX_OK;
}
static FxResult card_create(void *ctx, uint32_t id, const uint8_t *in, uint32_t bytes) {
    FakeCard *c = ctx;
    assert(id <= FX_STARTUP_CFG1 && bytes == 64u);
    ++c->creates[id];
    memcpy(c->data[id], in, 64u);
    c->size[id] = 64u;
    return FX_OK;
}
static FxResult card_remove(void *ctx, uint32_t id) {
    FakeCard *c = ctx;
    assert(id <= FX_STARTUP_CFG1);
    ++c->removes[id];
    memset(c->data[id], 0, 64u);
    c->size[id] = 0u;
    return FX_OK;
}

/* Stubs required to link z63_features.c on host */
extern const FxPortFeatureHooks fx_z63_feature_hooks;
FxPortState *fx_port_state(void) { return &g_port; }
void *fx_port_allocate(uint32_t n) { return calloc(1u, n); }
void fx_port_release(void *p) { free(p); }
FxStartupService *fx_port_core_startup(FxPortState *s) { (void)s; return &g_startup; }
const FxPlatform *fx_platform_target(void) { return &g_base_platform; }
void fx_port_set_text_font_id(FxPortState *s, uint8_t f) { (void)s; (void)f; }
FxResult fx_startup_service_request(FxStartupService *s, uint32_t cmd) { (void)s; (void)cmd; return FX_OK; }
void fx_z63_gate_init(FxZ63FeatureState *fs) { (void)fs; }
void fx_z63_gate_boot_from_card(FxPortState *s) { (void)s; }
int fx_z63_gate_save_to_card(FxPortState *s) { (void)s; return 0; }
void fx_z63_font_init(FxZ63FeatureState *fs) { (void)fs; }
void fx_z63_font_autoload(FxPortState *s) { (void)s; }
void fx_z63_font_detach(FxPortState *s) { (void)s; }
void fx_z63_menu_svc_init(FxZ63FeatureState *fs) { (void)fs; }
void fx_z63_menu_svc_free(FxZ63FeatureState *fs) { (void)fs; }
void fx_z63_core_svcs_init(FxZ63FeatureState *fs) { (void)fs; }
FxResult fx_z63_gate_resource(void *c, uint32_t o, const FxNamedBinding *b, FxPlatformOwner *w, uint64_t t, uint64_t *k, const FxServiceRequest *q, FxServiceReply *a) { (void)c;(void)o;(void)b;(void)w;(void)t;(void)k;(void)q;(void)a; return FX_OK; }
FxResult fx_z63_menu_resource(void *c, uint32_t o, const FxNamedBinding *b, FxPlatformOwner *w, uint64_t t, uint64_t *k, const FxServiceRequest *q, FxServiceReply *a) { (void)c;(void)o;(void)b;(void)w;(void)t;(void)k;(void)q;(void)a; return FX_OK; }
FxResult fx_z63_font_resource(void *c, uint32_t o, const FxNamedBinding *b, FxPlatformOwner *w, uint64_t t, uint64_t *k, const FxServiceRequest *q, FxServiceReply *a) { (void)c;(void)o;(void)b;(void)w;(void)t;(void)k;(void)q;(void)a; return FX_OK; }
FxResult fx_z63_callback_resource(void *c, uint32_t o, const FxNamedBinding *b, FxPlatformOwner *w, uint64_t t, uint64_t *k, const FxServiceRequest *q, FxServiceReply *a) { (void)c;(void)o;(void)b;(void)w;(void)t;(void)k;(void)q;(void)a; return FX_OK; }
FxResult fx_z63_card_config_resource(void *c, uint32_t o, const FxNamedBinding *b, FxPlatformOwner *w, uint64_t t, uint64_t *k, const FxServiceRequest *q, FxServiceReply *a) { (void)c;(void)o;(void)b;(void)w;(void)t;(void)k;(void)q;(void)a; return FX_OK; }
FxResult fx_z63_file_resource(void *c, uint32_t o, const FxNamedBinding *b, FxPlatformOwner *w, uint64_t t, uint64_t *k, const FxServiceRequest *q, FxServiceReply *a) { (void)c;(void)o;(void)b;(void)w;(void)t;(void)k;(void)q;(void)a; return FX_OK; }
FxResult fx_z63_module_service_resource(void *c, uint32_t o, const FxNamedBinding *b, FxPlatformOwner *w, uint64_t t, uint64_t *k, const FxServiceRequest *q, FxServiceReply *a) { (void)c;(void)o;(void)b;(void)w;(void)t;(void)k;(void)q;(void)a; return FX_OK; }
void fx_z63_module_services_stop_all(void) {}
void fx_z63_module_services_tick(void) {}
int fx_z63_lookup_text_lang(FxPortState *s, int32_t l, int32_t i, const uint16_t **t, uint32_t *b) { (void)s;(void)l;(void)i;(void)t;(void)b; return 0; }
int fx_z63_override_core_menu(FxPortState *s, const FxNativeMenuProfile *p, const uintptr_t cb[5], FxNativeEntry *o, uint32_t cap, uint32_t *cnt) { (void)s;(void)p;(void)cb;(void)o;(void)cap;(void)cnt; return 0; }
FxNativePage *fx_z63_lookup_page(FxPortState *s, uint32_t g, uint32_t i, int *h) { (void)s;(void)g;(void)i;(void)h; return 0; }
uint32_t fx_z63_row_value(FxPortState *s, const FxNativePage *p, uint32_t r, int *e, int *h) { (void)s;(void)p;(void)r;(void)e;(void)h; return 0u; }
FxResult fx_z63_install_switches(FxPortState *s, const uint8_t *r, uint32_t c, uint64_t *l) { (void)s;(void)r;(void)c;(void)l; return FX_OK; }
void fx_z63_catalog_tick(FxPortState *s) { (void)s; }
void fx_z63_menu_vg_attach_page(FxNativePage *page) { (void)page; }
void fx_z63_menu_vg_detach_current(void) {}
void fx_z63_menu_vg_detach_all(FxZ63FeatureState *fs) { (void)fs; }

int main(void) {
    g_base_bindings[0].name = "camera.dummy";
    g_base_platform.bindings = g_base_bindings;
    g_base_platform.count = 1u;

    /* Pre-seed a stale B_824B1C.FLG on the simulated SD card */
    memset(&g_card, 0, sizeof(g_card));
    memset(g_card.data[FX_STARTUP_FLAG], 0xAB, 64u);
    g_card.size[FX_STARTUP_FLAG] = 64u;

    /* Boot 1: init, inspect, enable AUTO, arm, then simulate sudden power pull (no clean shutdown) */
    memset(&g_port, 0, sizeof(g_port));
    memset(&g_startup, 0, sizeof(g_startup));
    fx_startup_init_profile(&g_startup.journal, 0, 502103u);
    g_startup.io = (FxStartupIO){&g_card, card_read, card_create, card_remove};
    assert(fx_z63_feature_hooks.on_state_init(&g_port) == 1);

    assert(fx_startup_inspect(&g_startup.journal, &g_startup.io) == FX_OK);
    assert(g_startup.journal.abnormal_flag == 0u);
    assert(g_card.reads[FX_STARTUP_FLAG] == 0u);

    assert(fx_startup_configure(&g_startup.journal, &g_startup.io, FX_STARTUP_DEMO | FX_STARTUP_AUTO) == FX_OK);
    assert(g_card.creates[FX_STARTUP_CFG0] == 1u);
    assert(fx_startup_arm(&g_startup.journal, &g_startup.io, 12345u) == FX_OK);
    fx_startup_running(&g_startup.journal);
    assert(g_card.creates[FX_STARTUP_FLAG] == 0u);
    assert(g_card.removes[FX_STARTUP_FLAG] == 0u);
    fx_z63_feature_hooks.on_state_free(&g_port);

    /* Boot 2 after sudden power loss + stale B_*.FLG still on card: AUTO remains intact */
    memset(&g_port, 0, sizeof(g_port));
    memset(&g_startup, 0, sizeof(g_startup));
    fx_startup_init_profile(&g_startup.journal, 0, 502103u);
    g_startup.io = (FxStartupIO){&g_card, card_read, card_create, card_remove};
    assert(fx_z63_feature_hooks.on_state_init(&g_port) == 1);

    assert(fx_startup_inspect(&g_startup.journal, &g_startup.io) == FX_OK);
    assert(g_startup.journal.abnormal_flag == 0u);
    assert((g_startup.journal.desired & FX_STARTUP_AUTO) != 0u);
    assert(fx_startup_arm(&g_startup.journal, &g_startup.io, 67890u) == FX_OK);
    fx_startup_running(&g_startup.journal);
    assert(fx_startup_clean_shutdown(&g_startup.journal, &g_startup.io, 1) == FX_OK);
    assert(g_startup.journal.phase == FX_STARTUP_STOPPED);
    assert(g_card.reads[FX_STARTUP_FLAG] == 0u);
    assert(g_card.creates[FX_STARTUP_FLAG] == 0u);
    assert(g_card.removes[FX_STARTUP_FLAG] == 0u);
    fx_z63_feature_hooks.on_state_free(&g_port);

    printf("Z63 RAM BOOT FLAG HOST PASS\n");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            tdir = Path(tmp)
            (tdir / 'platform_port_profile.h').write_text(STUB_PROFILE, encoding='utf-8')
            src = tdir / 'ram_flag_harness.c'
            src.write_text(src_code, encoding='utf-8')
            exe = tdir / ('ram_flag_harness.exe' if os.name == 'nt' else 'ram_flag_harness')
            cmd = [
                cc, '-std=c11', '-O1', '-Wall', '-Wextra',
                f'-I{tdir}', f'-I{ROOT}', f'-I{ROOT / "include"}',
                f'-I{ROOT / "src/platform/common"}',
                f'-I{ROOT / "src/platform/z63_c201"}',
                str(src),
                str(ROOT / 'src/memory.c'),
                str(ROOT / 'src/startup.c'),
                str(ROOT / 'src/platform/z63_c201/z63_features.c'),
                '-o', str(exe),
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f'compile failed:\n{res.stderr}')
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, f'test failed:\n{run.stdout}\n{run.stderr}')
            self.assertIn('PASS', run.stdout)


if __name__ == '__main__':
    unittest.main()
