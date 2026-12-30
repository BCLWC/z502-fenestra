/* The diagnostic report FENESTRA\BOOT_nnn.TXT (z63_c201/boot_report.c); only with Z502_BOOT_REPORT. */
#ifndef FENESTRA_BOOT_REPORT_H
#define FENESTRA_BOOT_REPORT_H
#include <stdint.h>
#include "port_ui_theme.h"

/* What the row of the i menu last saw. The order is that of the names in the report. */
enum { ROW_ITEMS, ROW_HITS, ROW_MISSES, ROW_WHY, ROW_X_AT, ROW_VALUE, ROW_SEEN };
/* ROW_WHY: 1 beside the rows, 2 line not opaque, 3 line not bright, 4 no title, 5 something below */
uint32_t fx_z502_photo_ms(void);             /* z50ii_color_lut.c: since the last photo was encoded, 0: none yet */
/* How far the photos have come. The order is that of the names in the report. */
enum { PHOTO_TABLE, PHOTO_HARDWARE, PHOTO_IN, PHOTO_COLOURED, PHOTO_OUT, PHOTO_LOCKED, PHOTO_STEPS };
#ifdef Z502_BOOT_REPORT
void fx_z502_boot_report_photo(uint32_t step);
void fx_z502_boot_report_theme(const PortThemeNote *note);
void fx_z502_boot_report_row(uint32_t what, uint32_t value);
void fx_z502_boot_report_row_count(uint32_t what);
void fx_z502_boot_report_screen(uint32_t state, uint32_t screen, uint32_t shooting, uint32_t open);
void fx_z502_boot_report_asked(void);
/* one picture of live view: the number of its LUT grade, how many groups of colour tables were asked for, whether the
 * camera itself wrote everything */
void fx_z502_boot_report_live(uint32_t grade, uint32_t groups, uint32_t everything);
/* What of ours ran since `from`, for the table of the last seconds before live view stopped */
enum { SPAN_LAYER, SPAN_TICK, SPAN_KEY, SPAN_SCENE, SPANS };
uint64_t fx_z502_boot_report_now(void);
void fx_z502_boot_report_span(uint32_t what, uint64_t from);
#else
enum { SPAN_LAYER, SPAN_TICK, SPAN_KEY, SPAN_SCENE, SPANS };
static inline uint64_t fx_z502_boot_report_now(void) { return 0u; }
static inline void fx_z502_boot_report_span(uint32_t what, uint64_t from) { (void)what; (void)from; }
static inline void fx_z502_boot_report_row(uint32_t what, uint32_t value) { (void)what; (void)value; }
static inline void fx_z502_boot_report_row_count(uint32_t what) { (void)what; }
static inline void fx_z502_boot_report_screen(uint32_t state, uint32_t screen, uint32_t shooting, uint32_t open)
{
    (void)state; (void)screen; (void)shooting; (void)open;
}
static inline void fx_z502_boot_report_asked(void) {}
static inline void fx_z502_boot_report_photo(uint32_t step) { (void)step; }
static inline void fx_z502_boot_report_theme(const PortThemeNote *note) { (void)note; }
static inline void fx_z502_boot_report_live(uint32_t grade, uint32_t groups, uint32_t everything) { (void)grade; (void)groups; (void)everything; }
#endif
#endif
