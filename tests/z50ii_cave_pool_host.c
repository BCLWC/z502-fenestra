/* Host unit test for Z50II secondary physical DDR cave allocator. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/platform/common/port_cave_pool.h"

void *fx_memset(void *dst, int c, size_t n) { return memset(dst, c, n); }

int main(void) {
    static uint8_t arena[512u * 1024u + 128u] __attribute__((aligned(64)));
    /* Before init on host, cave_ready is 0 and alloc returns NULL. */
    assert(!fx_port_cave_ready());
    assert(fx_port_cave_alloc(1024u) == NULL);

    fx_port_cave_init_host(arena + 13u, 512u * 1024u);
    assert(fx_port_cave_ready());

    FxPortCaveStat st;
    fx_port_cave_stat(&st);
    assert(st.ready == 1u && st.total_bytes >= 512u * 1024u - 64u);
    assert(st.free_bytes == st.total_bytes && st.used_bytes == 0u && st.active_blocks == 0u);

    /* Allocate 3 blocks, verify 64B alignment and ownership. */
    void *a = fx_port_cave_alloc(1000u);
    void *b = fx_port_cave_alloc(65536u);
    void *c = fx_port_cave_alloc(131072u);
    assert(a && b && c);
    assert(((uintptr_t)a & 63u) == 0u && ((uintptr_t)b & 63u) == 0u && ((uintptr_t)c & 63u) == 0u);
    assert(fx_port_cave_owns(a) && fx_port_cave_owns(b) && fx_port_cave_owns(c));
    assert(!fx_port_cave_owns(&st));

    memset(a, 0xaa, 1000u);
    memset(b, 0xbb, 65536u);
    memset(c, 0xcc, 131072u);

    /* Free middle, then first, then last -> verify full 3-way coalescing. */
    assert(fx_port_cave_free(b) == 1);
    assert(fx_port_cave_free(b) == 1); /* Double-free ignored safely. */
    assert(fx_port_cave_free(a) == 1);
    assert(fx_port_cave_free(c) == 1);
    assert(fx_port_cave_free(&st) == 0); /* Non-owned pointer returns 0. */

    fx_port_cave_stat(&st);
    assert(st.free_bytes == st.total_bytes && st.used_bytes == 0u && st.active_blocks == 0u);
    assert(st.largest_bytes == st.total_bytes - 64u);
    assert(st.peak_used >= 196608u && st.alloc_total == 3u);

    /* Single huge allocation spanning almost entire arena succeeds after coalescing. */
    void *big = fx_port_cave_alloc(st.largest_bytes);
    assert(big != NULL);
    assert(fx_port_cave_alloc(64u) == NULL); /* OOM returns NULL cleanly. */
    assert(fx_port_cave_free(big) == 1);

    fx_port_cave_stat(&st);
    assert(st.free_bytes == st.total_bytes && st.active_blocks == 0u);

    /* Dual-arena spillover and independent coalescing. */
    static uint8_t arena2[256u * 1024u + 128u] __attribute__((aligned(64)));
    fx_port_cave_init_host2(arena, 512u * 1024u, arena2, 256u * 1024u);
    fx_port_cave_stat(&st);
    assert(st.ready == 1u && st.total_bytes == 768u * 1024u && st.largest_bytes == 512u * 1024u - 64u);
    void *x0 = fx_port_cave_alloc(400u * 1024u);
    void *x1 = fx_port_cave_alloc(200u * 1024u); /* spills into arena2 */
    assert(x0 && x1 && fx_port_cave_owns(x0) && fx_port_cave_owns(x1));
    assert(fx_port_cave_free(x0) == 1 && fx_port_cave_free(x1) == 1);
    fx_port_cave_stat(&st);
    assert(st.free_bytes == st.total_bytes && st.active_blocks == 0u);

    /* Checked init rejects non-zero arena and accepts zeroed arena. */
    memset(arena, 0, sizeof(arena));
    memset(arena2, 0, sizeof(arena2));
    arena[4096u] = 0x5au;
    assert(fx_port_cave_init_host_checked(arena, 512u * 1024u, arena2, 256u * 1024u) == 1);
    fx_port_cave_stat(&st);
    assert(st.ready == 1u && st.total_bytes == 256u * 1024u);

    /* Corrupt block header quarantines ONLY the corrupted arena and updates free/total honestly. */
    memset(arena, 0, sizeof(arena));
    memset(arena2, 0, sizeof(arena2));
    assert(fx_port_cave_init_host_checked(arena, 512u * 1024u, arena2, 256u * 1024u) == 2);
    void *k0 = fx_port_cave_alloc(64u * 1024u);
    assert(k0 != NULL);
    /* Smash magic in arena 0's trailing free block header. */
    ((uint32_t *)((uint8_t *)k0 + 64u * 1024u))[0] = 0xdeadbeefu;
    void *k1 = fx_port_cave_alloc(128u * 1024u); /* detects corruption in arena 0, quarantines it, spills to arena 1 */
    assert(k1 != NULL && fx_port_cave_owns(k1));
    fx_port_cave_stat(&st);
    assert(st.ready == 1u && st.total_bytes == 256u * 1024u && st.free_bytes < 256u * 1024u);
    assert(fx_port_cave_free(k1) == 1);

    /* Runtime kill switch disables new allocations cleanly while preserving free() ownership. */
    void *k2 = fx_port_cave_alloc(4096u);
    assert(k2 != NULL);
    fx_port_cave_disable();
    assert(!fx_port_cave_ready() && fx_port_cave_alloc(64u) == NULL);
    assert(fx_port_cave_free(k2) == 1);
    puts("z50ii_cave_pool_host PASS");
    return 0;
}
