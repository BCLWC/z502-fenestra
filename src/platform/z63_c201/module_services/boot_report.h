/* The diagnostic report FENESTRA\BOOT_nnn.TXT (z63_c201/boot_report.c); only with Z502_BOOT_REPORT. */
#ifndef FENESTRA_BOOT_REPORT_H
#define FENESTRA_BOOT_REPORT_H
#include <stdint.h>

/* What the row of the i menu last saw. The order is that of the names in the report. */
enum { ROW_ITEMS, ROW_HITS, ROW_MISSES, ROW_WHY, ROW_X_AT, ROW_VALUE, ROW_SEEN };
/* ROW_WHY: 1 beside the rows, 2 line not opaque, 3 line not bright, 4 no title, 5 something below */
#ifdef Z502_BOOT_REPORT
void fx_z502_boot_report_row(uint32_t what, uint32_t value);
void fx_z502_boot_report_row_count(uint32_t what);
void fx_z502_boot_report_screen(uint32_t state, uint32_t screen, uint32_t shooting, uint32_t open);
#else
static inline void fx_z502_boot_report_row(uint32_t what, uint32_t value) { (void)what; (void)value; }
static inline void fx_z502_boot_report_row_count(uint32_t what) { (void)what; }
static inline void fx_z502_boot_report_screen(uint32_t state, uint32_t screen, uint32_t shooting, uint32_t open)
{
    (void)state; (void)screen; (void)shooting; (void)open;
}
#endif
#endif
