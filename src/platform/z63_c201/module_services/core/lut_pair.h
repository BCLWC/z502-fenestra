/* A second core helps with a picture. The first core goes through the picture from the top and changes it in place, as it
 * always does. The helper takes pieces from the bottom, but never writes to the picture: it copies the rows into a buffer of
 * its own and colours them there. The first core copies finished pieces into the picture. So whatever becomes of the helper,
 * the rows that it had are still in the picture as the camera made them, and the first core does them itself.
 *
 * Nobody waits for the helper without an end. Off until somebody switches it on.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef FENESTRA_LUT_PAIR_H
#define FENESTRA_LUT_PAIR_H
#include "lut_table.h"

enum { LUT_PAIR_OFF, LUT_PAIR_ON, LUT_PAIR_CHECK, LUT_PAIR_MODES };     /* CHECK: the first core does every piece again and compares */
/* why a picture had one core only */
enum { LUT_PAIR_BOTH, LUT_PAIR_NO_HELPER, LUT_PAIR_WRONG, LUT_PAIR_INSIDE, LUT_PAIR_MEMORY, LUT_PAIR_NEVER_CAME, LUT_PAIR_WHYS };
enum { LUT_PAIR_STACK = 8192u, LUT_PAIR_SLOTS = 3u, LUT_PAIR_SLOT = 22272u,      /* two rows of 5568 pixels, Y and chroma */
       LUT_PAIR_KEPT = 48u, LUT_PAIR_MAX_RO = 4u, LUT_PAIR_CTX = 64u };
typedef struct { const void *ptr; uint64_t bytes; } LutPairSpan;
typedef int (*LutPairRowsFn)(const void *ctx, uint8_t *y, uint8_t *c,
                             uint32_t y_stride, uint32_t c_stride,
                             uint32_t width, uint32_t first_row, uint32_t rows);
/* `ctx` is copied, up to LUT_PAIR_CTX bytes. What `ro` and pointers in `ctx` point to is not: a helper that is late may read
 * it after fx_lut_pair_run() has returned, so nobody gives that memory back before fx_lut_pair_run_left() says 1. */
typedef struct {
    const void    *ctx;
    uint32_t       ctx_bytes;
    LutPairRowsFn  fn;
    uint8_t       *y, *c;                       /* c == NULL for Y-only jobs (up to 4 rows per 22272 B slot) */
    uint32_t       y_stride, c_stride, width, height;
    uint32_t       min_pixels;
    uint32_t       ro_count;
    LutPairSpan    ro[LUT_PAIR_MAX_RO];
    void         (*on_band)(void);
} LutPairJob;
typedef struct {
    _Alignas(64) uint8_t stack[LUT_PAIR_STACK];
    _Alignas(64) uint8_t slot[LUT_PAIR_SLOTS][LUT_PAIR_SLOT];
} LutPairRoom;
typedef struct {
    uint32_t size, start_us, all_us, came_us, waited_us;        /* came_us: until the helper had its first piece */
    uint16_t pieces, helped, back, checked, wrong;              /* back: the helper had them, and the first core did them */
    uint8_t why, mode, left, open;                              /* left: the helper was out before the picture was given back */
} LutPairEntry;
typedef struct {
    uint32_t pictures, both, why[LUT_PAIR_WHYS], pieces, helped, back, checked, wrong, late, longest_us;
} LutPairCount;

#ifdef Z502_LUT_PAIR
/* any task */
void fx_lut_pair_mode_set(uint32_t mode);
uint32_t fx_lut_pair_mode(void);
int fx_lut_pair_broken(void);                   /* a piece was wrong: one core until the camera is switched off */
/* 1: the last photo had both cores and was done in good time, so the next one may come sooner */
int fx_lut_pair_steady(void);
uint32_t fx_lut_pair_busy_us(void);             /* how long the helper has worked, all together. It goes round after 71 minutes */
/* the holder of the lock of the LUT. 1: the whole picture is done. 0: nothing of it is */
int fx_lut_pair_picture(const LutFine *fine, const LutFrame *f);
/* generic dual-strip job (3D LUT, PhotoFX, etc.). 1: done. 0: caller should run single-core. */
int fx_lut_pair_run(const LutPairJob *job);
int fx_lut_pair_run_left(void);                 /* 1: the helper has nothing of such a job any more. Does not wait */
/* the holder of the lock of the LUT, after picture(), also after a 0: the picture is finished, or it came to nothing */
void fx_lut_pair_end(uint32_t all_us);
void fx_lut_pair_drop(void);
/* 1: the helper has nothing of a picture or a table in its hands. leave() waits for that, some milliseconds at the most */
int fx_lut_pair_quiet(void);
int fx_lut_pair_leave(void);
/* the helper: each time it is woken */
void fx_lut_pair_help(void);
void fx_lut_pair_ready(LutPairRoom *room);      /* the helper runs, and these are its buffers */
/* for the report, while no picture is being made */
uint32_t fx_lut_pair_entries(LutPairCount *n);  /* how many there were; the last LUT_PAIR_KEPT are kept */
const LutPairEntry *fx_lut_pair_entry(uint32_t i);

/* from the Port */
void fx_lut_pair_wake(void);
uint32_t fx_lut_pair_core(void);                /* the core that runs this */
/* 0: not every page is memory that the caches of all cores keep the same. Else a number that stands for the places where it is */
uint64_t fx_lut_pair_shared(const void *at, uint64_t bytes);
void fx_lut_pair_pause(void);                   /* very short, without the kernel */
#else
static inline int fx_lut_pair_picture(const LutFine *fine, const LutFrame *f) { (void)fine; (void)f; return 0; }
static inline int fx_lut_pair_run(const LutPairJob *job) { (void)job; return 0; }
static inline int fx_lut_pair_run_left(void) { return 1; }
static inline void fx_lut_pair_end(uint32_t all_us) { (void)all_us; }
static inline void fx_lut_pair_drop(void) {}
static inline int fx_lut_pair_steady(void) { return 0; }
static inline int fx_lut_pair_quiet(void) { return 1; }
static inline int fx_lut_pair_leave(void) { return 1; }
#endif
#endif
