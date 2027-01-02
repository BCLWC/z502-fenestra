/* Z50II C1.03 dual-arena physical DDR allocator over hardware-verified caves
 * (cave_secondary 3520 KiB + cave_primary 3168 KiB = 6688 KiB / 6.53 MiB).
 * 64-byte cache-line aligned address-ordered blocks with O(1) bidirectional
 * coalescing. Preflights each arena via hardware AT S1E1R/W before first write. */
#include "../common/port_cave_pool.h"
#include "z50ii_caves.h"
#include "fenestra_memory.h"
#include <stdatomic.h>
#if defined(__aarch64__) && defined(FX_FREESTANDING)
#include "platform_port_profile.h"
#endif

enum {
    CAVE_MAGIC = 0x43415645u,
    CAVE_ALIGN = 64u,
    CAVE_MIN_SPLIT = 128u,
    CAVE_ST_UNINIT = 0u,
    CAVE_ST_INITING = 1u,
    CAVE_ST_READY = 2u,
    CAVE_ST_DISABLED = 3u
};

typedef struct {
    uint32_t magic;
    uint32_t size;
    uint32_t prev_size;
    uint32_t used;
    uint32_t pad[12];
} CaveBlk;
_Static_assert(sizeof(CaveBlk) == CAVE_ALIGN, "CaveBlk must be one 64B cache line");

typedef struct {
    uintptr_t base;
    uint32_t size;
    uint32_t free_bytes;
    uint32_t corrupt;
} CaveArena;

static _Atomic uint32_t s_state;
static _Atomic uint32_t s_disabled;
static _Atomic uint32_t s_lock;
static CaveArena s_arenas[Z50II_CAVE_ARENA_COUNT];
static uint32_t s_arena_n;
static uint32_t s_corrupt_arenas;
static uint32_t s_total;
static uint32_t s_free;
static uint32_t s_peak;
static uint32_t s_active;
static uint32_t s_allocs;

static void cave_yield(uint32_t *spins) {
    if (++(*spins) < 64u) return;
    *spins = 0u;
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    (void)((int32_t (*)(uint32_t))(uintptr_t)FX_PORT_TASK_DELAY)(1u);
#endif
}
static void cave_lock(void) {
    uint32_t exp = 0u, spins = 0u;
    while (!atomic_compare_exchange_weak_explicit(&s_lock, &exp, 1u,
            memory_order_acquire, memory_order_relaxed)) {
        exp = 0u;
        cave_yield(&spins);
    }
}
static void cave_unlock(void) { atomic_store_explicit(&s_lock, 0u, memory_order_release); }

static int region_all_zero(uintptr_t base, uint32_t bytes) {
    const uint64_t *p = (const uint64_t *)base;
    uint32_t words = bytes / 8u;
    for (uint32_t i = 0u; i < words; ++i)
        if (p[i] != 0u) return 0;
    return 1;
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
static uint64_t at_r(uint64_t va) {
    uint64_t par = 1u, daif = 0u;
    __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1r, %2; isb; mrs %0, par_el1; msr daif, %1"
                     : "=&r"(par), "=&r"(daif) : "r"(va) : "memory");
    return par;
}
static uint64_t at_w(uint64_t va) {
    uint64_t par = 1u, daif = 0u;
    __asm__ volatile("mrs %1, daif; msr daifset, #3; at s1e1w, %2; isb; mrs %0, par_el1; msr daif, %1"
                     : "=&r"(par), "=&r"(daif) : "r"(va) : "memory");
    return par;
}
static int preflight_region(uint64_t rx0, uint64_t rw0, uint32_t bytes) {
    uint64_t last_off = (uint64_t)bytes - Z50II_CAVE_PAGE_BYTES;
    uint64_t pr0 = at_r(rx0), pr1 = at_r(rx0 + last_off);
    if ((pr0 & 1u) || (pr0 & Z50II_CAVE_PA_MASK) != rw0) return 0;
    if ((pr1 & 1u) || (pr1 & Z50II_CAVE_PA_MASK) != rw0 + last_off) return 0;
    for (uint64_t off = 0u; off < bytes; off += Z50II_CAVE_PAGE_BYTES) {
        uint64_t va = rw0 + off;
        uint64_t r = at_r(va), w = at_w(va);
        if ((r & 1u) || (w & 1u)) return 0;
        if ((uint32_t)(r >> 56) != Z50II_CAVE_MAIR_WB || ((r >> 7) & 3u) != 3u ||
            (r & Z50II_CAVE_PA_MASK) != va) return 0;
    }
    return region_all_zero((uintptr_t)rw0, bytes);
}
#endif

static void reset_meta(void) {
    memset(s_arenas, 0, sizeof(s_arenas));
    s_arena_n = s_corrupt_arenas = s_total = s_free = s_peak = s_active = s_allocs = 0u;
}

static void quarantine_arena(CaveArena *ar) {
    if (ar->corrupt) return;
    ar->corrupt = 1u;
    s_free = (s_free >= ar->free_bytes) ? (s_free - ar->free_bytes) : 0u;
    ar->free_bytes = 0u;
    s_total = (s_total >= ar->size) ? (s_total - ar->size) : 0u;
    ++s_corrupt_arenas;
}

static void add_arena(uintptr_t base, uint32_t bytes) {
    if (s_arena_n >= Z50II_CAVE_ARENA_COUNT || bytes < CAVE_MIN_SPLIT) return;
    CaveBlk *head = (CaveBlk *)base;
    memset(head, 0, sizeof(*head));
    head->magic = CAVE_MAGIC;
    head->size = bytes;
    head->prev_size = 0u;
    head->used = 0u;
    s_arenas[s_arena_n++] = (CaveArena){base, bytes, bytes, 0u};
    s_total += bytes;
    s_free += bytes;
}

void fx_port_cave_disable(void) {
    atomic_store_explicit(&s_disabled, 1u, memory_order_release);
}

static int ensure_ready(void) {
    if (atomic_load_explicit(&s_disabled, memory_order_acquire)) return 0;
    uint32_t st = atomic_load_explicit(&s_state, memory_order_acquire);
    if (st == CAVE_ST_READY) return 1;
    if (st == CAVE_ST_DISABLED) return 0;
    uint32_t exp = CAVE_ST_UNINIT;
    if (atomic_compare_exchange_strong_explicit(&s_state, &exp, CAVE_ST_INITING,
            memory_order_acq_rel, memory_order_acquire)) {
        reset_meta();
#if defined(__aarch64__) && defined(FX_FREESTANDING)
        if (!atomic_load_explicit(&s_disabled, memory_order_acquire)) {
            if (preflight_region(Z50II_CAVE_POOL0_RX_START, Z50II_CAVE_POOL0_RW_START, Z50II_CAVE_POOL0_BYTES))
                add_arena((uintptr_t)Z50II_CAVE_POOL0_RW_START, Z50II_CAVE_POOL0_BYTES);
            if (preflight_region(Z50II_CAVE_POOL1_RX_START, Z50II_CAVE_POOL1_RW_START, Z50II_CAVE_POOL1_BYTES))
                add_arena((uintptr_t)Z50II_CAVE_POOL1_RW_START, Z50II_CAVE_POOL1_BYTES);
        }
        if (s_arena_n > 0u) {
            atomic_store_explicit(&s_state, CAVE_ST_READY, memory_order_release);
            return 1;
        }
#endif
        atomic_store_explicit(&s_state, CAVE_ST_DISABLED, memory_order_release);
        return 0;
    }
    uint32_t spins = 0u;
    while ((st = atomic_load_explicit(&s_state, memory_order_acquire)) == CAVE_ST_INITING)
        cave_yield(&spins);
    return st == CAVE_ST_READY && !atomic_load_explicit(&s_disabled, memory_order_acquire);
}

#ifndef FX_FREESTANDING
static void host_add_one(void *arena, uint32_t bytes, int require_zero) {
    if (!arena) return;
    uintptr_t a = ((uintptr_t)arena + (CAVE_ALIGN - 1u)) & ~(uintptr_t)(CAVE_ALIGN - 1u);
    uint32_t skew = (uint32_t)(a - (uintptr_t)arena);
    uint32_t usable = (bytes > skew) ? ((bytes - skew) & ~(CAVE_ALIGN - 1u)) : 0u;
    if (usable < CAVE_MIN_SPLIT) return;
    if (require_zero && !region_all_zero(a, usable)) return;
    add_arena(a, usable);
}
void fx_port_cave_init_host2(void *a0, uint32_t s0, void *a1, uint32_t s1) {
    atomic_store_explicit(&s_disabled, 0u, memory_order_relaxed);
    atomic_store_explicit(&s_lock, 0u, memory_order_relaxed);
    reset_meta();
    host_add_one(a0, s0, 0);
    host_add_one(a1, s1, 0);
    atomic_store_explicit(&s_state, s_arena_n ? CAVE_ST_READY : CAVE_ST_DISABLED, memory_order_release);
}
int fx_port_cave_init_host_checked(void *a0, uint32_t s0, void *a1, uint32_t s1) {
    atomic_store_explicit(&s_disabled, 0u, memory_order_relaxed);
    atomic_store_explicit(&s_lock, 0u, memory_order_relaxed);
    reset_meta();
    host_add_one(a0, s0, 1);
    host_add_one(a1, s1, 1);
    atomic_store_explicit(&s_state, s_arena_n ? CAVE_ST_READY : CAVE_ST_DISABLED, memory_order_release);
    return (int)s_arena_n;
}
void fx_port_cave_init_host(void *arena, uint32_t bytes) { fx_port_cave_init_host2(arena, bytes, 0, 0u); }
#endif

static int find_owner_arena(const void *ptr) {
    if (!ptr || atomic_load_explicit(&s_state, memory_order_acquire) != CAVE_ST_READY) return -1;
    uintptr_t p = (uintptr_t)ptr;
    for (uint32_t i = 0u; i < s_arena_n; ++i)
        if (p >= s_arenas[i].base + CAVE_ALIGN && p < s_arenas[i].base + (uintptr_t)s_arenas[i].size)
            return (int)i;
    return -1;
}

int fx_port_cave_ready(void) { return ensure_ready() && s_arena_n > s_corrupt_arenas; }
int fx_port_cave_owns(const void *ptr) { return find_owner_arena(ptr) >= 0; }

static void *alloc_in_arena(CaveArena *ar, uint32_t need) {
    if (ar->corrupt || ar->free_bytes < need) return 0;
    uintptr_t end = ar->base + (uintptr_t)ar->size, cur = ar->base;
    while (cur < end) {
        CaveBlk *b = (CaveBlk *)cur;
        if (b->magic != CAVE_MAGIC || b->size < CAVE_ALIGN || (b->size & (CAVE_ALIGN - 1u)) ||
            cur + b->size > end) {
            quarantine_arena(ar);
            return 0;
        }
        if (!b->used && b->size >= need) {
            uint32_t rem_sz = b->size - need;
            if (rem_sz >= CAVE_MIN_SPLIT) {
                CaveBlk *rem = (CaveBlk *)(cur + need);
                rem->magic = CAVE_MAGIC; rem->size = rem_sz;
                rem->prev_size = need; rem->used = 0u;
                b->size = need;
                if (cur + need + rem_sz < end)
                    ((CaveBlk *)(cur + need + rem_sz))->prev_size = rem_sz;
            }
            b->used = 1u;
            ar->free_bytes -= b->size;
            s_free -= b->size;
            uint32_t used = s_total - s_free;
            if (used > s_peak) s_peak = used;
            ++s_active; ++s_allocs;
            return (void *)(cur + CAVE_ALIGN);
        }
        cur += b->size;
    }
    return 0;
}

void *fx_port_cave_alloc(uint32_t bytes) {
    if (!bytes || !ensure_ready()) return 0;
    if (bytes > UINT32_MAX - (CAVE_ALIGN * 2u)) return 0;
    uint32_t need = ((bytes + (CAVE_ALIGN - 1u)) & ~(CAVE_ALIGN - 1u)) + CAVE_ALIGN;
    cave_lock();
    void *result = 0;
    for (uint32_t i = 0u; i < s_arena_n && !result; ++i)
        result = alloc_in_arena(&s_arenas[i], need);
    cave_unlock();
    return result;
}

int fx_port_cave_free(void *ptr) {
    int ai = find_owner_arena(ptr);
    if (ai < 0) return 0;
    CaveArena *ar = &s_arenas[ai];
    uintptr_t blk_addr = (uintptr_t)ptr - CAVE_ALIGN;
    if ((blk_addr - ar->base) & (CAVE_ALIGN - 1u)) return 1;
    cave_lock();
    if (ar->corrupt) { cave_unlock(); return 1; }
    uintptr_t end = ar->base + (uintptr_t)ar->size;
    CaveBlk *b = (CaveBlk *)blk_addr;
    if (b->magic != CAVE_MAGIC || b->size < CAVE_ALIGN || (b->size & (CAVE_ALIGN - 1u)) ||
        blk_addr + b->size > end) {
        quarantine_arena(ar);
    } else if (b->used == 1u) {
        b->used = 0u;
        ar->free_bytes += b->size;
        s_free += b->size;
        if (s_active) --s_active;
        if (blk_addr + b->size < end) {
            CaveBlk *nxt = (CaveBlk *)(blk_addr + b->size);
            if (nxt->magic != CAVE_MAGIC) { quarantine_arena(ar); }
            else if (!nxt->used) {
                b->size += nxt->size; nxt->magic = 0u;
                if (blk_addr + b->size < end)
                    ((CaveBlk *)(blk_addr + b->size))->prev_size = b->size;
            }
        }
        if (!ar->corrupt && b->prev_size >= CAVE_ALIGN && blk_addr >= ar->base + b->prev_size) {
            CaveBlk *prv = (CaveBlk *)(blk_addr - b->prev_size);
            if (prv->magic != CAVE_MAGIC) { quarantine_arena(ar); }
            else if (!prv->used) {
                prv->size += b->size; b->magic = 0u;
                uintptr_t paddr = (uintptr_t)prv;
                if (paddr + prv->size < end)
                    ((CaveBlk *)(paddr + prv->size))->prev_size = prv->size;
            }
        }
    }
    cave_unlock();
    return 1;
}

void fx_port_cave_stat(FxPortCaveStat *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!ensure_ready()) return;
    cave_lock();
    uint32_t largest = 0u;
    for (uint32_t i = 0u; i < s_arena_n; ++i) {
        if (s_arenas[i].corrupt) continue;
        uintptr_t end = s_arenas[i].base + (uintptr_t)s_arenas[i].size, cur = s_arenas[i].base;
        while (cur < end) {
            CaveBlk *b = (CaveBlk *)cur;
            if (b->magic != CAVE_MAGIC || b->size < CAVE_ALIGN || (b->size & (CAVE_ALIGN - 1u)) ||
                cur + b->size > end) {
                quarantine_arena(&s_arenas[i]);
                break;
            }
            if (!b->used && b->size > CAVE_ALIGN) {
                uint32_t pay = b->size - CAVE_ALIGN;
                if (pay > largest) largest = pay;
            }
            cur += b->size;
        }
    }
    out->ready = (s_arena_n > s_corrupt_arenas) ? 1u : 0u;
    out->total_bytes = s_total;
    out->free_bytes = s_free;
    out->largest_bytes = largest;
    out->used_bytes = (s_total >= s_free) ? (s_total - s_free) : 0u;
    out->peak_used = s_peak;
    out->active_blocks = s_active;
    out->alloc_total = s_allocs;
    cave_unlock();
}
