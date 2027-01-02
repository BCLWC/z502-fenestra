#ifndef FENESTRA_PORT_CAVE_POOL_H
#define FENESTRA_PORT_CAVE_POOL_H
#include <stdint.h>

/* Camera-agnostic interface for hardware-verified secondary physical DDR pool.
 * Implemented on Z50II C1.03 over dual caves (6688 KiB / 6.53 MiB cached WB LPDDR4);
 * gracefully returns 0 / no-op when unavailable so callers fall back to Pool 0. */
typedef struct {
    uint32_t ready;
    uint32_t total_bytes;
    uint32_t free_bytes;
    uint32_t largest_bytes;
    uint32_t used_bytes;
    uint32_t peak_used;
    uint32_t active_blocks;
    uint32_t alloc_total;
} FxPortCaveStat;

int fx_port_cave_ready(void);
int fx_port_cave_owns(const void *ptr);
void fx_port_cave_disable(void);
void *fx_port_cave_alloc(uint32_t bytes);
int fx_port_cave_free(void *ptr);
void fx_port_cave_stat(FxPortCaveStat *out);

#ifndef FX_FREESTANDING
void fx_port_cave_init_host(void *arena, uint32_t bytes);
void fx_port_cave_init_host2(void *a0, uint32_t s0, void *a1, uint32_t s1);
int fx_port_cave_init_host_checked(void *a0, uint32_t s0, void *a1, uint32_t s1);
#endif

#endif
