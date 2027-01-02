#ifndef FENESTRA_Z50II_CAVES_H
#define FENESTRA_Z50II_CAVES_H
#include <stdint.h>

/* Z50II C1.03 static ROM-shadow DDR caves & candidate unused regions.
 * Derived from ROM remap routine 0x41152508 and memory table 0x44d5eb98..0x44d5f1c0.
 * Static ROM analysis + read-only FDBG cave probes confirm both ROM-shadow caves are
 * zero-filled and untouched by ROM copy; z50ii_cave_pool.c performs a full-range
 * AT S1E1R/W + all-zero preflight before enabling each arena and honors NOCAVE.CFG. */
typedef struct {
    uint64_t rx_va;
    uint64_t rw_va;
    uint32_t pages;
    uint32_t flags;
} Z50iiCaveDesc;

#define Z50II_CAVE_PAGE_BYTES   UINT64_C(4096)
#define Z50II_CAVE_PA_MASK      UINT64_C(0x0000fffffffff000)
#define Z50II_CAVE_MAIR_WB      UINT32_C(0xff)
#define Z50II_CAVE_COUNT        3u

#define Z50II_CAVE_DESCS { \
    { UINT64_C(0x408cd000), UINT64_C(0x0a162cd000),  819u, 1u }, /* cave_primary:   3276 KiB */ \
    { UINT64_C(0x41272000), UINT64_C(0x0a16c72000),  910u, 2u }, /* cave_secondary: 3640 KiB */ \
    { UINT64_C(0),          UINT64_C(0x0a04f00000), 6912u, 3u }, /* solid_rw_tail: 27648 KiB */ \
}

/* Safe interiors of hardware-verified caves (generous front & 64 KiB tail guard bands).
 * Total: 3520 KiB (cave_secondary) + 3168 KiB (cave_primary) = 6688 KiB (6.53 MiB). */
#define Z50II_CAVE_ARENA_COUNT    2u
#define Z50II_CAVE_POOL0_RX_START UINT64_C(0x41280000)
#define Z50II_CAVE_POOL0_RW_START UINT64_C(0x0a16c80000)
#define Z50II_CAVE_POOL0_BYTES    UINT32_C(0x00370000) /* 3520 KiB = 3.44 MiB */
#define Z50II_CAVE_POOL1_RX_START UINT64_C(0x408d8000)
#define Z50II_CAVE_POOL1_RW_START UINT64_C(0x0a162d8000)
#define Z50II_CAVE_POOL1_BYTES    UINT32_C(0x00318000) /* 3168 KiB = 3.09 MiB */

#endif
