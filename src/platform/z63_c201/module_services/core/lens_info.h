#ifndef FENESTRA_CORE_LENS_INFO_H
#define FENESTRA_CORE_LENS_INFO_H
#include "port_lens_info.h"

int fx_lens_config_valid(const FxLensInfoConfig *cfg);
void fx_lens_format_hud(const FxLensInfoStatus *st, char out[32]);

#endif
