/* Puts a picture through a 3D colour table. Integers only, no memory of its own, no camera.
 * A picture is 8 bit full range BT.601, a plane of Y and one of Cb,Cr pairs, 4:2:2 or 4:2:0, changed in place. */
#ifndef FENESTRA_LUT_TABLE_H
#define FENESTRA_LUT_TABLE_H
#include <stddef.h>
#include <stdint.h>

enum { LUT_MAX_GRID = 33, LUT_MAX_NODES = LUT_MAX_GRID * LUT_MAX_GRID * LUT_MAX_GRID };
typedef enum { LUT_OK = 0, LUT_E_ARG } LutResult;

/* Y, Cb, Cr times 64, Cb and Cr with 128 added first; 0..16352 */
typedef struct { int16_t v[4]; } LutNode;
typedef struct {
    uint32_t grid;                      /* 2..33 */
    LutNode node[LUT_MAX_NODES];        /* red index fastest. Memory for the first grid^3 is enough */
} LutTable;

/* Optional. May be shared by several cores. Start it again after every change of the table. */
typedef struct { uint32_t *word; uint32_t chroma_bits; } LutCache;
#define LUT_CACHE_WORDS(bits) ((uint32_t)1 << (7u + 2u * (bits)))       /* bits 5: 512 KiB, 6: 2 MiB */
LutResult lut_cache_init(LutCache *c, uint32_t *words, size_t count, uint32_t bits);

enum { LUT_FRAME_CRCB = 1u, LUT_FRAME_420 = 2u };
typedef struct {
    uint8_t *y, *uv;
    uint32_t y_stride, uv_stride, width, height, flags;
} LutFrame;
/* Rows first..end-1. Separate rows may run on separate cores. The result is the same with and without a cache.
 * With 4:2:0 `first` is even and `end` is even or the height. */
LutResult lut_apply_rows(const LutTable *t, const LutCache *cache, const LutFrame *f, uint32_t first, uint32_t end);

/* The same table, prepared for pictures: indexed with Y, Cb and Cr themselves, so that a pair of pixels needs neither the
 * way to RGB nor its clamps, and four nodes do for a pixel. Not the same result to the bit: at most a few steps
 * of 255 beside lut_apply_rows. The time does not depend on the picture, that with the cache does very much. */
enum { LUT_FINE_GRID = 33, LUT_FINE_STEP = 8, LUT_FINE_NODES = LUT_FINE_GRID * LUT_FINE_GRID * LUT_FINE_GRID, LUT_FINE_EDGES = 512 };
typedef struct {
    uint64_t node[LUT_FINE_NODES + 1];  /* Y fastest, then Cb. White with Cb and Cr from 248 reads the one more, with weight 0 */
    uint64_t edge[LUT_FINE_EDGES];      /* how to go through a cell, the same for every table */
} LutFine;
void lut_fine_build(LutFine *fine, const LutTable *t);
/* 4:2:2 only */
LutResult lut_fine_rows(const LutFine *fine, const LutFrame *f, uint32_t first, uint32_t end);
/* 1: few colours that stay together, a wall for instance. Then the cache is faster. Looks at some rows only. */
int lut_frame_is_plain(const LutFrame *f);
uint32_t lut_sample(const LutTable *t, uint32_t y, uint32_t cb, uint32_t cr);  /* Y | Cb << 8 | Cr << 16 */
#endif
