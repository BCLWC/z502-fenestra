/* Z50II C1.03 native PNG battery-capsule HUD replacement. */
#ifndef Z50II_BATTERY_HUD_H
#define Z50II_BATTERY_HUD_H

#include <stdint.h>

void fx_z502_battery_hud_on_read(uint64_t token);
void fx_z502_battery_hud_on_detach(uint64_t token);
void fx_z502_battery_hud_stop(void);
void fx_z502_batt_icon_lookup(int32_t *id_ptr, void *out);
void fx_z502_batt_hud_icon_draw(uint32_t view_id, uint32_t item_idx,
                                uint32_t icon_id, uint32_t color);
uint32_t fx_z502_batt_pct_from_mv(uint32_t mv);

#ifndef FX_FREESTANDING
const uint8_t *fx_z502_batt_test_png(int bg, uint32_t *bytes_out);
void fx_z502_batt_test_reset(void);
#endif

#endif
