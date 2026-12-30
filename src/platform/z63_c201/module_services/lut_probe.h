/* FENESTRA\CORE_nnn.TXT: on which core and with which priority the camera makes a photo, what the other cores do meanwhile,
 * and how long each part of the LUT takes. Only measures: the pictures are the same. Only with Z502_LUT_PROBE. */
#ifndef FENESTRA_LUT_PROBE_H
#define FENESTRA_LUT_PROBE_H
#include <stdint.h>
/* the parts of a picture, in this order */
enum { PROBE_LOOK, PROBE_CLEAN_BEFORE, PROBE_TABLE, PROBE_CHECK, PROBE_CLEAN_AFTER, PROBE_STEPS };
#ifdef Z502_LUT_PROBE
enum { PROBE_ROWS = 16u };                      /* a look at the other cores each time so many rows are done */
/* the task that makes the picture, while it has the lock of the LUT */
void fx_lut_probe_begin(const void *y, const void *uv, uint32_t size);
void fx_lut_probe_band(void);                   /* before each band of rows */
void fx_lut_probe_step(uint32_t what);          /* the time since the last one was for this */
void fx_lut_probe_end(void);                    /* without it the picture is forgotten */
/* the loader task, while no photo is being made */
uint32_t fx_lut_probe_count(void);
uint32_t fx_lut_probe_text(char *to, uint32_t room);
void fx_lut_probe_save(char *path);              /* path: of BOOT_nnn.TXT, is changed to CORE_nnn.TXT */
#else
enum { PROBE_ROWS = 0u };
static inline void fx_lut_probe_begin(const void *y, const void *uv, uint32_t size) { (void)y; (void)uv; (void)size; }
static inline void fx_lut_probe_band(void) {}
static inline void fx_lut_probe_step(uint32_t what) { (void)what; }
static inline void fx_lut_probe_end(void) {}
static inline uint32_t fx_lut_probe_count(void) { return 0u; }
static inline uint32_t fx_lut_probe_text(char *to, uint32_t room) { (void)to; (void)room; return 0u; }
static inline void fx_lut_probe_save(char *path) { (void)path; }
#endif
#endif
