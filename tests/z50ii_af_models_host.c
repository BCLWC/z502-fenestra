/* Host verification harness for camera.af.models v2 (dynamic SD-card hot-swap, Z8M1 + raw PCNNP). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "services.h"
#include "ms_addrs.h"
#include "af_models.h"
#include "af_models_verify.h"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z63_display_scene_service = {0};
void fx_z63_display_scene_stop_all(void) {}
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z502_imenu_row_service = {0};
void fx_z502_imenu_row_tick(void) {}
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_gyro_service = {0};
void fx_z502_gyro_tick(void) {}
const FxZ63ModuleService fx_z502_shutter_count_service = {0};
const FxZ63ModuleService fx_z502_iso_double_service = {0};
const FxZ63ModuleService fx_z502_face_dpad_service = {0};
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void) {}
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void) {}
static int g_master = 1;
int fx_z63_port_master_on(void) { return g_master; }

/* ---- Mock firmware DRAM pool, ROM slots, clock, lock, cache flush ---- */
#define MOCK_POOL_VA UINT64_C(0xa08000000)
#define MOCK_DESC_OFF 0x1000u
#define MOCK_TBL_OFF 0x2000u
#define MOCK_PCNNP_OFF 0x4000u
#define MOCK_SLOT_STEP 0x200000u
#define MOCK_POOL_MEM (MOCK_PCNNP_OFF + 5u * MOCK_SLOT_STEP)
#define MOCK_ROM_BASE UINT64_C(0x42000000)

typedef struct {
    uint32_t slot, model_id, hoff, plen;
    uint64_t rom_va;
    uint32_t crc;
    uint8_t cmd_head[16];
} MockStock;

static MockStock g_stock[5];
static uint8_t *g_pool_mem;
static uint8_t *g_rom_mem[5];
static uint64_t g_pool_ptr = MOCK_POOL_VA;
static uint64_t g_desc_ptr = MOCK_POOL_VA + MOCK_DESC_OFF;
static uint32_t g_load_cnt = 15u;
static uint32_t g_mtx = 1u;
static uint64_t g_ticks = 1000u;
static int g_lock_busy = 0, g_busy = 0, g_corrupt_on_flush = 0;
static uint32_t g_flush_calls = 0u;

static void put32(uint8_t *p, uint32_t at, uint32_t v)
{
    p[at] = (uint8_t)v; p[at + 1u] = (uint8_t)(v >> 8);
    p[at + 2u] = (uint8_t)(v >> 16); p[at + 3u] = (uint8_t)(v >> 24);
}
static void put64(uint8_t *p, uint32_t at, uint64_t v)
{
    put32(p, at, (uint32_t)v); put32(p, at + 4u, (uint32_t)(v >> 32));
}
static void fill_pcnnp_hdr(uint8_t *dst, uint32_t hoff, uint32_t plen)
{
    memset(dst, 0, hoff);
    memcpy(dst, "PCNNP\0\0\0", 8u);
    put32(dst, 0x18u, hoff);
    put32(dst, 0x20u, plen);
}

static void init_mock_hw(void)
{
    static const uint32_t mids[5] = { Z502_AFM_STOCK_0_MODEL_ID, Z502_AFM_STOCK_1_MODEL_ID,
                                      Z502_AFM_STOCK_2_MODEL_ID, Z502_AFM_STOCK_3_MODEL_ID, Z502_AFM_STOCK_4_MODEL_ID };
    static const uint64_t roms[5] = { Z502_AFM_STOCK_0_ROM_VA, Z502_AFM_STOCK_1_ROM_VA,
                                      Z502_AFM_STOCK_2_ROM_VA, Z502_AFM_STOCK_3_ROM_VA, Z502_AFM_STOCK_4_ROM_VA };
    static const uint32_t hoffs[5] = { Z502_AFM_STOCK_0_HOFF, Z502_AFM_STOCK_1_HOFF,
                                       Z502_AFM_STOCK_2_HOFF, Z502_AFM_STOCK_3_HOFF, Z502_AFM_STOCK_4_HOFF };
    static const uint32_t plens[5] = { Z502_AFM_STOCK_0_PLEN, Z502_AFM_STOCK_1_PLEN,
                                       Z502_AFM_STOCK_2_PLEN, Z502_AFM_STOCK_3_PLEN, Z502_AFM_STOCK_4_PLEN };
    static const uint32_t crcs[5] = { Z502_AFM_STOCK_0_CRC, Z502_AFM_STOCK_1_CRC,
                                      Z502_AFM_STOCK_2_CRC, Z502_AFM_STOCK_3_CRC, Z502_AFM_STOCK_4_CRC };
    static const uint32_t cmd0[4] = { Z502_AFM_STOCK_0_CMD0, Z502_AFM_STOCK_0_CMD1,
                                      Z502_AFM_STOCK_0_CMD2, Z502_AFM_STOCK_0_CMD3 };
    g_pool_mem = (uint8_t *)calloc(1u, MOCK_POOL_MEM);
    assert(g_pool_mem != NULL);
    /* Descriptor at MOCK_DESC_OFF */
    uint8_t *desc = g_pool_mem + MOCK_DESC_OFF;
    put64(desc, Z502_AFM_DESC_ENT_TBL, MOCK_POOL_VA + MOCK_TBL_OFF);
    put32(desc, Z502_AFM_DESC_PCNNP_OFF, MOCK_PCNNP_OFF);
    put32(desc, Z502_AFM_DESC_ENT_CNT, 10u);
    put32(desc, Z502_AFM_DESC_LAYOUT_END, MOCK_POOL_MEM);
    for (uint32_t s = 0u; s < 5u; ++s) {
        g_stock[s].slot = s;
        g_stock[s].model_id = mids[s];
        g_stock[s].rom_va = roms[s];
        g_stock[s].hoff = hoffs[s];
        g_stock[s].plen = plens[s];
        g_stock[s].crc = crcs[s];
        for (uint32_t w = 0u; w < 4u; ++w) put32(g_stock[s].cmd_head, w * 4u, cmd0[w]);
        g_rom_mem[s] = (uint8_t *)calloc(1u, hoffs[s] + plens[s]);
        assert(g_rom_mem[s] != NULL);
        fill_pcnnp_hdr(g_rom_mem[s], hoffs[s], plens[s]);
        uint8_t *pay = g_rom_mem[s] + hoffs[s];
        memcpy(pay, g_stock[s].cmd_head, 16u);
        for (uint32_t i = 16u; i < plens[s] - 4u; ++i) pay[i] = (uint8_t)((i * 31u + s * 7u) & 0xffu);
        /* Adjust last 4 bytes to hit exact stock CRC-32 so ROM restore verification matches spec! */
        uint32_t partial = fx_afm_crc32_update(fx_afm_crc32_init(), pay, plens[s] - 4u);
        /* Reverse 4 CRC bytes using standard CRC-32 forging */
        uint32_t target = ~crcs[s];
        uint32_t c = target;
        uint32_t forge = 0u;
        for (int b = 31; b >= 0; --b) {
            if (c & 0x80000000u) { c ^= 0xedb88320u; c = (c << 1) | 1u; }
            else c <<= 1;
        }
        /* Simpler: compute exact 4-byte suffix to reach target from partial */
        (void)forge;
        /* Forward-solve 4 bytes using CRC-32 inverse polynomial 0xdb710641 */
        uint32_t x = target;
        for (int i = 0; i < 32; ++i) {
            if (x & 0x80000000u) x = ((x ^ 0xedb88320u) << 1) | 1u;
            else x <<= 1;
        }
        uint32_t patch = x ^ partial;
        put32(pay, plens[s] - 4u, patch);
        uint32_t chk = fx_afm_crc32_final(fx_afm_crc32_update(fx_afm_crc32_init(), pay, plens[s]));
        assert(chk == crcs[s]);
        /* Populate table entry & initial DRAM slot copy */
        uint8_t *ent = g_pool_mem + MOCK_TBL_OFF + s * Z502_AFM_ENTRY_BYTES;
        put32(ent, Z502_AFM_ENTRY_ID_OFF, mids[s]);
        put32(ent, Z502_AFM_ENTRY_SUB_OFF, 0u);
        put32(ent, Z502_AFM_ENTRY_REL_OFF, s * MOCK_SLOT_STEP);
        put32(ent, Z502_AFM_ENTRY_SPAN_OFF, MOCK_SLOT_STEP);
        memcpy(g_pool_mem + MOCK_PCNNP_OFF + s * MOCK_SLOT_STEP, g_rom_mem[s], hoffs[s] + plens[s]);
    }
}

uint64_t fx_test_ticks(void) { return g_ticks; }
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes)
{
    if (at == Z502_AFM_POOL_PTR && bytes == 8u) return (const volatile uint8_t *)&g_pool_ptr;
    if (at == Z502_AFM_DESC_PTR && bytes == 8u) return (const volatile uint8_t *)&g_desc_ptr;
    if (at == Z502_AFM_LOAD_CNT && bytes == 4u) return (const volatile uint8_t *)&g_load_cnt;
    if (at == Z502_AFM_MTX && bytes == 4u) return (const volatile uint8_t *)&g_mtx;
    if (at >= MOCK_POOL_VA && at + bytes <= MOCK_POOL_VA + MOCK_POOL_MEM)
        return g_pool_mem + (at - MOCK_POOL_VA);
    for (uint32_t s = 0u; s < 5u; ++s) {
        uint64_t sz = (uint64_t)g_stock[s].hoff + g_stock[s].plen;
        if (at >= g_stock[s].rom_va && at + bytes <= g_stock[s].rom_va + sz)
            return g_rom_mem[s] + (at - g_stock[s].rom_va);
    }
    return 0;
}
void fx_test_afm_flush(uint64_t at, uint64_t bytes)
{
    g_flush_calls++;
    if (g_corrupt_on_flush && at >= MOCK_POOL_VA && at + bytes <= MOCK_POOL_VA + MOCK_POOL_MEM) {
        g_pool_mem[at - MOCK_POOL_VA] ^= 0xffu;
        g_corrupt_on_flush = 0;
    }
}
void *fx_test_afm_alloc(uint32_t bytes) { return malloc(bytes); }
static uint32_t g_frees, g_waited;
void fx_test_afm_free(void *p) { ++g_frees; free(p); }
FxResult fx_port_task_delay_ticks(uint32_t ticks) { g_waited += ticks; return FX_OK; }
int fx_test_afm_trylock(void) { return g_lock_busy ? 0 : 1; }
void fx_test_afm_unlock(void) {}
int fx_test_afm_busy(void) { return g_busy; }

/* ---- Mock SD card filesystem (supports 2 dirs + dynamic files) ---- */
typedef struct {
    char dir[48];
    char name[32];
    uint32_t is_dir;
    uint8_t *data;
    uint32_t len;
} MockFile;
static MockFile g_files[32];
static uint32_t g_file_count = 0u;
static struct { int used; uint32_t idx; uint32_t off; } g_fds[8];
static struct { int used; char dir[48]; uint32_t cursor; } g_dirs[4];

static void add_file(const char *dir, const char *name, uint32_t is_dir, uint8_t *data, uint32_t len)
{
    assert(g_file_count < 32u);
    MockFile *f = &g_files[g_file_count++];
    memset(f, 0, sizeof(*f));
    strncpy(f->dir, dir, sizeof(f->dir) - 1u);
    strncpy(f->name, name, sizeof(f->name) - 1u);
    f->is_dir = is_dir;
    f->data = data;
    f->len = len;
}
static uint8_t *make_z8m1(uint32_t slot, uint32_t ver, uint8_t seed, uint32_t *out_len, uint32_t *out_crc)
{
    const MockStock *st = &g_stock[slot];
    uint32_t total = FX_AFM_Z8M1_HEADER + st->plen;
    uint8_t *buf = (uint8_t *)calloc(1u, total);
    assert(buf != NULL);
    uint8_t *pay = buf + FX_AFM_Z8M1_HEADER;
    memcpy(pay, st->cmd_head, 16u);
    for (uint32_t i = 16u; i < st->plen; ++i) pay[i] = (uint8_t)((i * 17u + seed) & 0xffu);
    uint32_t pcrc = fx_afm_crc32_final(fx_afm_crc32_update(fx_afm_crc32_init(), pay, st->plen));
    put32(buf, 0x00u, FX_AFM_Z8M1_MAGIC);
    put32(buf, 0x04u, FX_AFM_Z8M1_VERSION);
    put32(buf, 0x10u, st->plen);
    put32(buf, 0x14u, pcrc);
    put32(buf, 0x1cu, st->hoff);
    put32(buf, 0x20u, ver);
    uint32_t hcrc = fx_afm_crc32_final(fx_afm_crc32_update(fx_afm_crc32_init(), buf, 0x3cu));
    put32(buf, 0x3cu, hcrc);
    *out_len = total;
    if (out_crc) *out_crc = pcrc;
    return buf;
}
static uint8_t *make_raw_pcnnp(uint32_t slot, uint8_t seed, uint32_t *out_len, uint32_t *out_crc)
{
    const MockStock *st = &g_stock[slot];
    uint32_t total = st->hoff + st->plen;
    uint8_t *buf = (uint8_t *)calloc(1u, total);
    assert(buf != NULL);
    fill_pcnnp_hdr(buf, st->hoff, st->plen);
    uint8_t *pay = buf + st->hoff;
    memcpy(pay, st->cmd_head, 16u);
    for (uint32_t i = 16u; i < st->plen; ++i) pay[i] = (uint8_t)((i * 23u + seed) & 0xffu);
    if (out_crc) *out_crc = fx_afm_crc32_final(fx_afm_crc32_update(fx_afm_crc32_init(), pay, st->plen));
    *out_len = total;
    return buf;
}

int32_t fx_test_afm_open(const char *path, uint32_t flags, uint32_t attr)
{
    (void)flags; (void)attr;
    for (uint32_t i = 0u; i < g_file_count; ++i) {
        if (g_files[i].is_dir) continue;
        char full[160];
        snprintf(full, sizeof(full), "%.47s\\%.31s", g_files[i].dir, g_files[i].name);
        if (strcmp(full, path) == 0) {
            for (int fd = 0; fd < 8; ++fd) {
                if (!g_fds[fd].used) { g_fds[fd].used = 1; g_fds[fd].idx = i; g_fds[fd].off = 0u; return fd; }
            }
        }
    }
    return -1;
}
static void (*g_during_read)(void);
uint32_t fx_test_afm_read(int32_t fd, void *dst, uint32_t bytes, uint32_t *done)
{
    if (g_during_read && bytes > FX_AFM_Z8M1_HEADER) {
        void (*hook)(void) = g_during_read;
        g_during_read = 0;
        hook();
    }
    if (fd < 0 || fd >= 8 || !g_fds[fd].used) return 1u;
    const MockFile *f = &g_files[g_fds[fd].idx];
    uint32_t rem = g_fds[fd].off < f->len ? f->len - g_fds[fd].off : 0u;
    uint32_t n = bytes < rem ? bytes : rem;
    if (n) memcpy(dst, f->data + g_fds[fd].off, n);
    g_fds[fd].off += n;
    *done = n;
    return 0u;
}
uint32_t fx_test_afm_close(int32_t fd)
{
    if (fd >= 0 && fd < 8) g_fds[fd].used = 0;
    return 0u;
}
int32_t fx_test_afm_dir_open(const char *path)
{
    for (int d = 0; d < 4; ++d) {
        if (!g_dirs[d].used) {
            g_dirs[d].used = 1;
            strncpy(g_dirs[d].dir, path, sizeof(g_dirs[d].dir) - 1u);
            g_dirs[d].cursor = 0u;
            return d;
        }
    }
    return -1;
}
int fx_test_afm_dir_next(int32_t fd, FxAfModelsDirent *out)
{
    if (fd < 0 || fd >= 4 || !g_dirs[fd].used) return -1;
    while (g_dirs[fd].cursor < g_file_count) {
        const MockFile *f = &g_files[g_dirs[fd].cursor++];
        if (strcmp(f->dir, g_dirs[fd].dir) != 0) continue;
        memset(out, 0, sizeof(*out));
        out->is_dir = f->is_dir;
        out->bytes = f->len;
        strncpy(out->name, f->name, sizeof(out->name) - 1u);
        return 1;
    }
    return 0;
}
void fx_test_afm_dir_close(int32_t fd) { if (fd >= 0 && fd < 4) g_dirs[fd].used = 0; }

/* ---- Dispatcher helpers ---- */
static uint64_t g_cookie = 0u;
static FxResult svc_call(uint32_t op, const void *in, uint32_t in_bytes, void *out, uint32_t out_bytes)
{
    FxNamedBinding b = {.bytes = FX_Z502_MS_AF_MODELS};
    FxServiceRequest q;
    FxServiceReply a;
    memset(&q, 0, sizeof(q));
    memset(&a, 0, sizeof(a));
    q.arg[2] = op;
    q.bytes = in_bytes;
    if (in && in_bytes) memcpy(q.data, in, in_bytes);
    FxResult r = fx_z63_module_service_resource(0, FX_RESOURCE_CALL, &b, 0, 1u, &g_cookie, &q, &a);
    if (r == FX_OK && out && out_bytes) {
        assert(a.bytes == out_bytes);
        memcpy(out, a.data, out_bytes);
    }
    return r;
}
static AfModelsStatus get_status(void)
{
    AfModelsStatus st;
    assert(svc_call(AF_MODELS_STATUS, 0, 0u, &st, (uint32_t)sizeof(st)) == FX_OK);
    return st;
}
static AfModelsStatus pump_until_done(uint32_t slot)
{
    for (int i = 0; i < 400; ++i) {
        g_ticks += 10000u;
        fx_z63_module_services_tick();
        AfModelsStatus st = get_status();
        if (st.state[slot] != AF_MODELS_REQUESTED && st.state[slot] != AF_MODELS_RESTORE_PENDING)
            return st;
    }
    assert(!"timed out waiting for slot transition");
    return get_status();
}

/* The loader tick is blocked in a card read into the stage buffer while the module worker asks for something else
 * and then goes away. Neither may free that buffer or close the file. */
static void other_task_during_read(void)
{
    const uint32_t frees = g_frees;
    AfModelsApplyRequest req;
    AfModelsStatus st;
    memset(&req, 0, sizeof(req));
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_BUSY);
    FxNamedBinding b = {.bytes = FX_Z502_MS_AF_MODELS};
    assert(fx_z63_module_service_resource(0, FX_RESOURCE_DETACH, &b, 0, 1u, &g_cookie, 0, 0) == FX_OK);
    assert(g_frees == frees && g_waited > 0u && g_waited <= 1000u);
}

int main(void)
{
    init_mock_hw();
    FxNamedBinding b = {.bytes = FX_Z502_MS_AF_MODELS};
    assert(fx_z63_module_service_resource(0, FX_RESOURCE_ATTACH, &b, 0, 1u, &g_cookie, 0, 0) == FX_OK);
    fx_z63_module_services_tick();

    /* Populate virtual SD card with valid Z8M1, valid raw PCNNP, duplicates, and junk files */
    uint32_t len_b4 = 0u, crc_b4 = 0u, len_a1 = 0u, crc_a1 = 0u, len_p0 = 0u, crc_p0 = 0u, len_badcrc = 0u, len_badcmd = 0u;
    uint8_t *b4 = make_z8m1(0u, 4u, 0x11u, &len_b4, &crc_b4);
    uint8_t *a1 = make_z8m1(1u, 740u, 0x22u, &len_a1, &crc_a1);
    uint8_t *p0 = make_raw_pcnnp(2u, 0x33u, &len_p0, &crc_p0);
    uint8_t *badcrc = make_z8m1(0u, 5u, 0x44u, &len_badcrc, 0);
    badcrc[FX_AFM_Z8M1_HEADER + 100u] ^= 0x55u; /* corrupt payload byte after header CRC */
    uint8_t *badcmd = make_z8m1(0u, 6u, 0x55u, &len_badcmd, 0);
    badcmd[FX_AFM_Z8M1_HEADER + 0u] ^= 0x01u;   /* corrupt cmd_head */

    add_file("A:\\FENESTRA\\AI_MODELS", "BIRD_V4.BIN", 0u, b4, len_b4);
    add_file("A:\\FENESTRA\\AI_MODELS", "._BIRD_V4.BIN", 0u, b4, len_b4); /* macOS AppleDouble must be ignored */
    add_file("A:\\FENESTRA\\AI_MODELS", "SUBDIR", 1u, 0, 0u);
    add_file("A:\\FENESTRA\\AI_MODELS", "ANIMAL_OPT.BIN", 0u, a1, len_a1);
    add_file("A:\\FENESTRA\\AI_MODELS", "BAD_CMD.BIN", 0u, badcmd, len_badcmd); /* rejected at scan! */
    add_file("A:\\FENESTRA\\AI_MODELS", "BAD_CRC.BIN", 0u, badcrc, len_badcrc); /* header OK, fails on apply */
    add_file("A:\\AI_MODELS", "BIRD_V4.BIN", 0u, b4, len_b4);                  /* duplicate in legacy dir */
    add_file("A:\\AI_MODELS", "PLANE_RAW.PCNNP", 0u, p0, len_p0);              /* raw PCNNP in legacy dir */

    /* 1. Dynamic SCAN & LIST */
    AfModelsScanSummary sum;
    assert(svc_call(AF_MODELS_SCAN, 0, 0u, &sum, (uint32_t)sizeof(sum)) == FX_OK);
    assert(sum.total == 4u && sum.slot_count[0] == 2u && sum.slot_count[1] == 1u && sum.slot_count[2] == 1u);
    assert(sum.skipped == 1u && sum.dirs_ok == 3u);

    AfModelsListQuery lq = {.slot_filter = AF_MODELS_SLOT_ALL, .offset = 0u};
    AfModelsListPage page;
    assert(svc_call(AF_MODELS_LIST, &lq, (uint32_t)sizeof(lq), &page, (uint32_t)sizeof(page)) == FX_OK);
    assert(page.total == 4u && page.count == 4u);
    assert(strcmp(page.items[0].filename, "BIRD_V4.BIN") == 0 && page.items[0].slot == 0u && page.items[0].format == AF_MODELS_FMT_Z8M1);
    assert(strcmp(page.items[3].filename, "PLANE_RAW.PCNNP") == 0 && page.items[3].slot == 2u && page.items[3].format == AF_MODELS_FMT_PCNNP);

    /* 2. Apply Bird Z8M1 + Animal Z8M1 + Airplane raw PCNNP */
    AfModelsApplyRequest req;
    AfModelsStatus st;
    memset(&req, 0, sizeof(req));
    req.slot = 0u; strcpy(req.filename, "BIRD_V4.BIN");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(0u);
    assert(st.state[0] == AF_MODELS_APPLIED && st.effective_crc[0] == crc_b4 && strcmp(st.effective_name[0], "BIRD_V4.BIN") == 0);

    req.slot = 1u; strcpy(req.filename, "ANIMAL_OPT.BIN");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(1u);
    assert(st.state[1] == AF_MODELS_APPLIED && st.effective_crc[1] == crc_a1 && strcmp(st.effective_name[1], "ANIMAL_OPT.BIN") == 0);

    req.slot = 2u; strcpy(req.filename, "PLANE_RAW.PCNNP");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(2u);
    assert(st.state[2] == AF_MODELS_APPLIED && st.effective_crc[2] == crc_p0 && strcmp(st.effective_name[2], "PLANE_RAW.PCNNP") == 0);

    /* 3. Hot-update same filename on card with AF_MODELS_REQ_FORCE */
    uint32_t len_b4_new = 0u, crc_b4_new = 0u;
    uint8_t *b4_new = make_z8m1(0u, 5u, 0x99u, &len_b4_new, &crc_b4_new);
    assert(crc_b4_new != crc_b4);
    g_files[0].data = b4_new; g_files[0].len = len_b4_new;
    req.slot = 0u; req.flags = AF_MODELS_REQ_FORCE; strcpy(req.filename, "BIRD_V4.BIN");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(0u);
    assert(st.state[0] == AF_MODELS_APPLIED && st.effective_crc[0] == crc_b4_new);

    /* 4. Security & fault cases */
    req.slot = 0u; req.flags = 0u; strcpy(req.filename, "../EVIL.BIN");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_ARGUMENT);

    req.slot = 0u; strcpy(req.filename, "ANIMAL_OPT.BIN"); /* wrong slot geometry! */
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(0u);
    assert(st.state[0] == AF_MODELS_FAILED && st.error[0] == AF_MODELS_ERR_SLOT_MISMATCH);
    assert(st.effective_crc[0] == crc_b4_new); /* previous applied model untouched! */

    req.slot = 0u; strcpy(req.filename, "BAD_CRC.BIN");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(0u);
    assert(st.state[0] == AF_MODELS_FAILED && st.error[0] == AF_MODELS_ERR_CRC);

    /* 5. Post-write readback corruption -> automatic ROM rollback! */
    g_corrupt_on_flush = 1;
    req.slot = 0u; req.flags = AF_MODELS_REQ_FORCE; strcpy(req.filename, "BIRD_V4.BIN");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(0u);
    assert(st.state[0] == AF_MODELS_FAILED && st.error[0] == AF_MODELS_ERR_VERIFY);
    assert(st.effective_crc[0] == g_stock[0].crc && st.effective_name[0][0] == '\0');

    /* 6. Single-slot restore leaves other slots intact */
    req.slot = 1u; req.flags = 0u; req.filename[0] = '\0';
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(1u);
    assert(st.state[1] == AF_MODELS_RESTORED && st.effective_crc[1] == g_stock[1].crc && st.effective_name[1][0] == '\0');
    assert(st.state[2] == AF_MODELS_APPLIED && st.effective_crc[2] == crc_p0);

    /* 7. A request and a detach that arrive during a card read wait for the tick; the detach is finished by it. */
    const uint32_t frees = g_frees;
    req.slot = 0u; req.flags = AF_MODELS_REQ_FORCE; strcpy(req.filename, "BIRD_V4.BIN");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    g_during_read = other_task_during_read;
    for (int i = 0; i < 400 && g_during_read; ++i) fx_z63_module_services_tick();
    assert(!g_during_read && g_frees == frees);
    fx_z63_module_services_tick();
    assert(g_frees == frees + 1u);
    for (int fd = 0; fd < 8; ++fd) assert(!g_fds[fd].used);
    assert(fx_z63_module_service_resource(0, FX_RESOURCE_ATTACH, &b, 0, 1u, &g_cookie, 0, 0) == FX_OK);
    st = get_status();
    assert(st.state[0] == AF_MODELS_STOCK || st.state[0] == AF_MODELS_RESTORED);
    assert(st.state[2] == AF_MODELS_RESTORED && st.effective_crc[2] == g_stock[2].crc);
    req.slot = 2u; req.flags = 0u; strcpy(req.filename, "PLANE_RAW.PCNNP");
    assert(svc_call(AF_MODELS_APPLY, &req, (uint32_t)sizeof(req), &st, (uint32_t)sizeof(st)) == FX_OK);
    st = pump_until_done(2u);
    assert(st.state[2] == AF_MODELS_APPLIED);

    /* 8. Stop-all restores remaining slot (slot 2) to Stock ROM synchronously */
    fx_z63_module_services_stop_all();
    assert(fx_z63_module_service_resource(0, FX_RESOURCE_ATTACH, &b, 0, 2u, &g_cookie, 0, 0) == FX_OK);
    {
        FxServiceRequest q; FxServiceReply a;
        memset(&q, 0, sizeof(q)); memset(&a, 0, sizeof(a));
        q.arg[2] = AF_MODELS_STATUS;
        assert(fx_z63_module_service_resource(0, FX_RESOURCE_CALL, &b, 0, 2u, &g_cookie, &q, &a) == FX_OK);
        memcpy(&st, a.data, sizeof(st));
    }
    assert(st.state[2] == AF_MODELS_RESTORED && st.effective_crc[2] == g_stock[2].crc && st.effective_name[2][0] == '\0');

    printf("z50ii_af_models_host PASS (flushes=%u)\n", g_flush_calls);
    return 0;
}
