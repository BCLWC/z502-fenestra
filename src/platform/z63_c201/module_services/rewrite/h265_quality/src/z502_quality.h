/* Z50II C 1.03 Slot 14: bidirectional H.265 video bitrate control (50%..200%,
 * clamped to HEVC Level 6.1 hardware ceiling of 480 Mbps table / 400 Mbps enc). */
#ifndef FX_Z502_QUALITY_H
#define FX_Z502_QUALITY_H
#include <stdint.h>

void fx_z502_h265_tick(void);
void *fx_z502_h265_copy_row(void *to, const void *from, uint64_t bytes);
void *fx_z502_h265_copy_row_for(void *to, const void *from, uint64_t bytes, uint64_t ret_pc);

#endif
