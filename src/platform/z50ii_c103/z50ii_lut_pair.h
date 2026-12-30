/* The second core for photos with a LUT, on the Z50II: its task, its row in the menu, its setting and its report. */
#ifndef FENESTRA_Z50II_LUT_PAIR_H
#define FENESTRA_Z50II_LUT_PAIR_H
#include <stdint.h>
#include "z50ii_power_log.h"

void fx_z502_lut_pair_next(void);               /* the row was pressed: off, on, check */
void fx_z502_lut_pair_off(void);                /* "restore factory settings" */
void fx_z502_lut_pair_flush(void);              /* the camera is being switched off: the setting goes to the card now */
const uint16_t *fx_z502_lut_pair_label(void);
void fx_z502_lut_pair_tick(void);               /* the loader task */
uint32_t fx_z502_lut_pair_text(uint32_t line, char *to, uint32_t room);         /* 0 after the last line */
void fx_z502_lut_pair_save(char *path);         /* the path of BOOT_nnn.TXT; the name in it is changed. POWR_nnn.CSV as well */
/* FENESTRA\DUALCORE.CFG: the switch, for the next start. Anything that is not whole is "off" */
enum { FX_Z502_LUT_PAIR_SETTING = 16u };
void fx_z502_lut_pair_pack(uint32_t mode, uint8_t to[FX_Z502_LUT_PAIR_SETTING]);
uint32_t fx_z502_lut_pair_unpack(const uint8_t *from, uint32_t bytes);

uint32_t fx_z502_photos_made(void);             /* z50ii_color_lut.c: main pictures encoded, with a LUT or without */
/* writes a file from a function that gives its lines; `line` is the longest one */
void fx_z502_card_text(const char *path, uint32_t (*text)(uint32_t, char *, uint32_t), uint32_t line);
#endif
