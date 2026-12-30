/* Pure-C host test for Z50II plugin hot-reload state machine. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "z502_hot_reload.h"

static int test_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return (int)ca - (int)cb;
    }
    unsigned char ca = (unsigned char)*a;
    unsigned char cb = (unsigned char)*b;
    if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
    if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
    return (int)ca - (int)cb;
}

void *fx_memset(void *dst, int c, size_t n) { return memset(dst, c, n); }
int fx_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

enum { MAX_SLOTS = 8, MAX_DISK = 8 };

typedef struct {
    int used;
    char file[FX_Z502_HOT_NAME_MAX];
    uint32_t phase;
    uint32_t gen;
    int responded;
    int resident;
    uint8_t digest[32];
    uint32_t native_stack;
    uint32_t caps;
    int stop_ticks_left;
    int ready_ticks_left;
    int reclaimed;
    int restart_count;
} SimSlot;

typedef struct {
    int used;
    char name[FX_Z502_HOT_NAME_MAX];
    uint32_t size;
    uint8_t digest[32];
    uint32_t native_stack;
    uint32_t caps;
    int bad_file;
} DiskFile;

typedef struct {
    uint64_t now;
    int env_ready;
    int menu_blocked;
    uint32_t count;
    uint32_t cap;
    SimSlot slots[MAX_SLOTS];
    DiskFile disk[MAX_DISK];
    uint32_t dir_idx;
    int changed_events;
    int inspect_calls;
    int fail_start_new_once;
    int drop_env_on_shutdown;
    int restart_calls;
} SimCtx;

static void fill_sha(uint8_t out[32], uint8_t tag) {
    memset(out, tag, 32u);
}

static uint64_t s_now(void *ctx) { return ((SimCtx *)ctx)->now; }
static int s_ready(void *ctx) { return ((SimCtx *)ctx)->env_ready; }
static int s_blocked(void *ctx) { return ((SimCtx *)ctx)->menu_blocked; }
static uint32_t s_count(void *ctx) { return ((SimCtx *)ctx)->count; }
static uint32_t s_cap(void *ctx) { return ((SimCtx *)ctx)->cap; }
static const char *s_file(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    return (i < c->count && c->slots[i].used) ? c->slots[i].file : 0;
}
static uint32_t s_phase(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    return (i < c->count && c->slots[i].used) ? c->slots[i].phase : 0u;
}
static int s_resp(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    return (i < c->count && c->slots[i].used) ? c->slots[i].responded : 0;
}
static int s_dig(void *ctx, uint32_t i, uint8_t out[32]) {
    SimCtx *c = ctx;
    if (i >= c->count || !c->slots[i].used) return 0;
    memcpy(out, c->slots[i].digest, 32u);
    return 1;
}
static uint32_t s_gen(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    return (i < c->count && c->slots[i].used) ? c->slots[i].gen : 0u;
}
static uint32_t s_stack(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    return (i < c->count && c->slots[i].used) ? c->slots[i].native_stack : 0u;
}
static uint32_t s_caps(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    return (i < c->count && c->slots[i].used) ? c->slots[i].caps : 0u;
}
static int s_res(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    return (i < c->count && c->slots[i].used) ? c->slots[i].resident : 0;
}
static uint32_t s_dir_open(void *ctx, int32_t *dfd) {
    ((SimCtx *)ctx)->dir_idx = 0u;
    *dfd = 7;
    return 0u;
}
static uint32_t s_dir_next(void *ctx, int32_t dfd, char name[FX_Z502_HOT_NAME_MAX], uint64_t *size) {
    (void)dfd;
    SimCtx *c = ctx;
    while (c->dir_idx < MAX_DISK) {
        DiskFile *d = &c->disk[c->dir_idx++];
        if (!d->used) continue;
        snprintf(name, FX_Z502_HOT_NAME_MAX, "%s", d->name);
        *size = d->size;
        return 0u;
    }
    return 1u;
}
static void s_dir_close(void *ctx, int32_t dfd) { (void)ctx; (void)dfd; }

static FxResult s_inspect(void *ctx, const char *name, uint32_t size, FxDiscoveredModule *out) {
    (void)size;
    SimCtx *c = ctx;
    ++c->inspect_calls;
    for (int i = 0; i < MAX_DISK; ++i) {
        if (c->disk[i].used && test_strcasecmp(c->disk[i].name, name) == 0) {
            if (c->disk[i].bad_file) return FX_INTEGRITY;
            memset(out, 0, sizeof(*out));
            snprintf(out->file, sizeof(out->file), "%s", name);
            memcpy(out->digest, c->disk[i].digest, 32u);
            out->bytes = c->disk[i].size;
            out->image_bytes = 8192u;
            out->required = c->disk[i].caps;
            out->enabled = 1u;
            out->stacks = (FxModuleStacks){c->disk[i].native_stack, 16384u};
            out->entry_abi = FX_MODULE_ENTRY_SERVICES;
            return FX_OK;
        }
    }
    return FX_IO;
}

static void s_shutdown(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    assert(i < c->count && c->slots[i].used);
    c->slots[i].phase = 3u; /* STOPPING */
    c->slots[i].stop_ticks_left = 1;
    if (c->drop_env_on_shutdown) {
        c->env_ready = 0;
        c->drop_env_on_shutdown = 0;
    }
}
static FxResult s_reclaim(void *ctx, uint32_t i) {
    SimCtx *c = ctx;
    assert(i < c->count && c->slots[i].used && c->slots[i].phase == 4u);
    if (c->slots[i].reclaimed) return FX_STATE;
    c->slots[i].reclaimed = 1;
    c->slots[i].responded = 0;
    return FX_OK;
}
static FxResult s_restart(void *ctx, uint32_t i, const FxDiscoveredModule *entry, uint32_t next_gen) {
    SimCtx *c = ctx;
    SimSlot *s = &c->slots[i];
    assert(s->phase == 4u);
    ++c->restart_calls;
    s->reclaimed = 1;
    s->gen = next_gen;
    s->phase = 1u; /* LOADING */
    s->responded = 0;
    s->ready_ticks_left = 1;
    memcpy(s->digest, entry->digest, 32u);
    ++s->restart_count;
    return FX_OK;
}
static int s_start_new(void *ctx, uint32_t i, FxDiscoveredModule *entry) {
    SimCtx *c = ctx;
    if (c->fail_start_new_once) {
        c->fail_start_new_once = 0;
        return 0;
    }
    if (i >= c->cap) return 0;
    SimSlot *s = &c->slots[i];
    memset(s, 0, sizeof(*s));
    s->used = 1;
    snprintf(s->file, sizeof(s->file), "%s", entry->file);
    memcpy(s->digest, entry->digest, 32u);
    s->native_stack = entry->stacks.native_bytes;
    s->caps = entry->required;
    s->gen = 1u;
    s->phase = 1u;
    s->ready_ticks_left = 1;
    if (i >= c->count) c->count = i + 1u;
    return 1;
}
static void s_changed(void *ctx) { ++((SimCtx *)ctx)->changed_events; }

static void step_sim(SimCtx *c, Z502HotReloadState *st, const Z502HotOps *ops) {
    c->now += 100u;
    for (uint32_t i = 0; i < c->count; ++i) {
        SimSlot *s = &c->slots[i];
        if (!s->used) continue;
        if (s->phase == 3u && s->stop_ticks_left > 0 && --s->stop_ticks_left == 0)
            s->phase = 4u; /* QUIESCED */
        else if (s->phase == 1u && s->ready_ticks_left > 0 && --s->ready_ticks_left == 0) {
            s->phase = 2u; /* ACTIVE */
            s->responded = 1;
        }
    }
    z502_hot_tick(st, ops, c);
}

static Z502HotOps make_ops(void) {
    return (Z502HotOps){
        s_now, s_ready, s_blocked, s_count, s_cap,
        s_file, s_phase, s_resp, s_dig, s_gen, s_stack, s_caps, s_res,
        s_dir_open, s_dir_next, s_dir_close, s_inspect,
        s_shutdown, s_reclaim, s_restart, s_start_new, s_changed
    };
}

int main(void) {
    SimCtx c;
    memset(&c, 0, sizeof(c));
    c.env_ready = 1;
    c.count = 1u;
    c.cap = 4u;
    c.slots[0].used = 1;
    snprintf(c.slots[0].file, FX_Z502_HOT_NAME_MAX, "SHUTTR.WLM");
    c.slots[0].phase = 2u;
    c.slots[0].gen = 1u;
    c.slots[0].responded = 1;
    c.slots[0].native_stack = 24576u;
    c.slots[0].caps = FX_SDK_QUERY;
    fill_sha(c.slots[0].digest, 0x11u);

    c.disk[0] = (DiskFile){1, "SHUTTR.WLM", 4096u, {0}, 24576u, FX_SDK_QUERY, 0};
    fill_sha(c.disk[0].digest, 0x11u);

    Z502HotOps ops = make_ops();
    Z502HotReloadState st;
    z502_hot_init(&st);
    uint32_t hs, hr, hu, hf, hsk;

    /* 1. Unchanged SHA-256 -> NO_CHANGE, zero restarts. */
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, 0) == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_NO_CHANGE && hsk == 1u && c.slots[0].restart_count == 0);

    /* 2. Changed SHA-256 -> stop, reclaim, restart gen 2, UPDATED. */
    fill_sha(c.disk[0].digest, 0x22u);
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    for (int k = 0; k < 8; ++k) { step_sim(&c, &st, &ops); if (atomic_load(&st.state) == FX_Z502_HOT_IDLE) break; }
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_UPDATED && hu == 1u && hf == 0u);
    assert(c.slots[0].gen == 2u && c.slots[0].restart_count == 1 && c.slots[0].phase == 2u);

    /* 3. Corrupt WLM is rejected without stopping running plugin. */
    c.disk[0].bad_file = 1;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_FAILED && hf == 1u);
    assert(c.slots[0].phase == 2u && c.slots[0].gen == 2u);
    c.disk[0].bad_file = 0;

    /* 4. Native stack mismatch refused with NEED_REBOOT. */
    fill_sha(c.disk[0].digest, 0x33u);
    c.disk[0].native_stack = 32768u;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_NEED_REBOOT && c.slots[0].gen == 2u);
    c.disk[0].native_stack = 24576u;
    fill_sha(c.disk[0].digest, 0x22u);

    /* 5. Brand-new plugin starts in reserved slot. */
    c.disk[1] = (DiskFile){1, "NEWMOD.WLM", 4096u, {0}, 24576u, FX_SDK_QUERY, 0};
    fill_sha(c.disk[1].digest, 0x44u);
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, 0) == FX_OK);
    for (int k = 0; k < 8; ++k) { step_sim(&c, &st, &ops); if (atomic_load(&st.state) == FX_Z502_HOT_IDLE) break; }
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_UPDATED && hu == 1u && c.count == 2u);
    assert(strcmp(c.slots[1].file, "NEWMOD.WLM") == 0 && c.slots[1].phase == 2u);

    /* 6. List returns both plugins (2 * 64 bytes). */
    uint8_t list_buf[256];
    uint32_t lcnt = 0u, lmore = 0u;
    uint32_t lbytes = z502_hot_list(&ops, &c, 0u, list_buf, sizeof(list_buf), &lcnt, &lmore);
    assert(lcnt == 2u && lmore == 0u && lbytes == 128u);

    /* 7. Menu blocked & env busy refusals. */
    c.menu_blocked = 1;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, 0) == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hr == FX_Z502_HOT_RES_BUSY_MENU);
    c.menu_blocked = 0;

    c.env_ready = 0;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, 0) == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hr == FX_Z502_HOT_RES_BUSY_STATE);
    c.env_ready = 1;

    /* 8. Explicit unload stops and reclaims slot. */
    c.slots[1].reclaimed = 0;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_UNLOAD, "NEWMOD.WLM") == FX_OK);
    for (int k = 0; k < 8; ++k) { step_sim(&c, &st, &ops); if (atomic_load(&st.state) == FX_Z502_HOT_IDLE) break; }
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_UPDATED && c.slots[1].reclaimed == 1 && c.slots[1].phase == 4u);

    /* 9. Argument validation rejects bad filenames. */
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_UNLOAD, "../BOOT.BIN") == FX_ARGUMENT);
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_UNLOAD, "FOO.EXE") == FX_ARGUMENT);
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_UNLOAD, "") == FX_ARGUMENT);

    /* 10. Double unload on already-reclaimed QUIESCED slot is idempotent NO_CHANGE. */
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_UNLOAD, "NEWMOD.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_NO_CHANGE && hsk == 1u && hf == 0u);

    /* 11. env_ready dropping mid-STOPPING aborts with BUSY_STATE and does not restart. */
    int prev_restarts = c.restart_calls;
    fill_sha(c.disk[0].digest, 0x55u);
    c.drop_env_on_shutdown = 1;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    for (int k = 0; k < 4; ++k) { step_sim(&c, &st, &ops); if (atomic_load(&st.state) == FX_Z502_HOT_IDLE) break; }
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_BUSY_STATE && c.restart_calls == prev_restarts);
    c.env_ready = 1;
    c.slots[0].phase = 2u; c.slots[0].responded = 1;
    fill_sha(c.disk[0].digest, 0x22u);

    /* 12. z502_hot_abort cancels pending and in-flight requests cleanly. */
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, 0) == FX_OK);
    z502_hot_abort(&st);
    z502_hot_tick(&st, &ops, &c);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_BUSY_STATE);

    fill_sha(c.disk[0].digest, 0x66u);
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    assert(atomic_load(&st.state) == FX_Z502_HOT_STOPPING);
    z502_hot_abort(&st);
    z502_hot_tick(&st, &ops, &c);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hr == FX_Z502_HOT_RES_BUSY_STATE);
    c.slots[0].phase = 2u; c.slots[0].responded = 1;

    /* 13. Capability subset AND 0->non-zero both return NEED_REBOOT without stopping worker. */
    c.slots[0].caps = FX_SDK_QUERY | FX_SDK_MEMORY;
    c.disk[0].caps = FX_SDK_QUERY;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hr == FX_Z502_HOT_RES_NEED_REBOOT && c.slots[0].phase == 2u);

    c.slots[0].caps = 0u;
    c.disk[0].caps = FX_SDK_QUERY;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hr == FX_Z502_HOT_RES_NEED_REBOOT && c.slots[0].phase == 2u);
    c.slots[0].caps = FX_SDK_QUERY;

    /* 14. FAULT slot returns NEED_REBOOT on both reload and unload. */
    c.slots[0].phase = 5u;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hr == FX_Z502_HOT_RES_NEED_REBOOT);
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_UNLOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hr == FX_Z502_HOT_RES_NEED_REBOOT);
    c.slots[0].phase = 2u; c.slots[0].responded = 1;
    fill_sha(c.disk[0].digest, 0x22u);

    /* 15. on_changed fires on NO_CHANGE / FAILED / BUSY_STATE too. */
    int ch_before = c.changed_events;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, "SHUTTR.WLM") == FX_OK);
    step_sim(&c, &st, &ops);
    assert(c.changed_events > ch_before);
    ch_before = c.changed_events;
    c.env_ready = 0;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, 0) == FX_OK);
    step_sim(&c, &st, &ops);
    assert(c.changed_events > ch_before);
    c.env_ready = 1;

    /* 16. START_NEW failure on one file lets next file claim the same slot with no hole. */
    c.disk[1].used = 0;
    c.count = 2u;
    c.disk[2] = (DiskFile){1, "FAILNEW.WLM", 4096u, {0}, 24576u, FX_SDK_QUERY, 0};
    c.disk[3] = (DiskFile){1, "GOODNEW.WLM", 4096u, {0}, 24576u, FX_SDK_QUERY, 0};
    fill_sha(c.disk[2].digest, 0x77u);
    fill_sha(c.disk[3].digest, 0x88u);
    c.fail_start_new_once = 1;
    assert(z502_hot_request(&st, FX_Z502_HOT_MODE_RELOAD, 0) == FX_OK);
    for (int k = 0; k < 8; ++k) { step_sim(&c, &st, &ops); if (atomic_load(&st.state) == FX_Z502_HOT_IDLE) break; }
    z502_hot_status(&st, &hs, &hr, &hu, &hf, &hsk);
    assert(hs == FX_Z502_HOT_IDLE && hu == 1u && hf == 1u && c.count == 3u);
    assert(strcmp(c.slots[2].file, "GOODNEW.WLM") == 0 && c.slots[2].phase == 2u);

    puts("z50ii_hot_reload_host PASS");
    return 0;
}
