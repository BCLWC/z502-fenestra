/* What the battery does, minute by minute, and how long the two cores worked for the LUT meanwhile. The camera has no
 * place that tells the current, so this is no measurement of power: the voltage and the percentage are all there is. */
#ifndef FENESTRA_Z50II_POWER_LOG_H
#define FENESTRA_Z50II_POWER_LOG_H
#include <stdint.h>

void fx_z502_power_tick(void);                  /* the loader task */
const uint16_t *fx_z502_power_label(void);      /* the row in the menu */
/* FENESTRA\POWR_nnn.CSV. A line, 0 after the last one */
uint32_t fx_z502_power_text(uint32_t line, char *to, uint32_t room);
void fx_z502_power_save(char *path);            /* the path of BOOT_nnn.TXT; the name in it is changed */
#endif
