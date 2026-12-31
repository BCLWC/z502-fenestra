/* Other service fixtures link only the adapter under test. */
#include "services.h"
const FxZ63ModuleService fx_z63_display_scene_service = {0};
const FxZ63ModuleService fx_z502_imenu_row_service = {0};
void fx_z502_imenu_row_tick(void);
void fx_z502_imenu_row_tick(void) {}
const FxZ63ModuleService fx_z502_gyro_service = {0};
void fx_z502_gyro_tick(void);
void fx_z502_gyro_tick(void) {}
const FxZ63ModuleService fx_z502_shutter_count_service = {0};
const FxZ63ModuleService fx_z502_iso_double_service = {0};
const FxZ63ModuleService fx_z502_face_dpad_service = {0};
const FxZ63ModuleService fx_z502_spaf_service = {0};
void fx_z502_spaf_tick(void);
void fx_z502_spaf_tick(void) {}
const FxZ63ModuleService fx_z502_lens_info_service = {0};
void fx_z502_lens_info_tick(void);
void fx_z502_lens_info_tick(void) {}
void fx_z63_display_scene_stop_all(void) {}
