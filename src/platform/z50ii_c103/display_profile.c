/* Independently pinned original Nikon Z50II C1.03 GUI/OpenVG profile. */
#include "fenestra_native_display.h"
#include "platform_port_profile.h"
#define FN(a) ((uintptr_t)UINT64_C(a))

void *fx_z502_current_page(void) {
    uintptr_t p = (uintptr_t)((void *(*)(void))(uintptr_t)FX_PORT_GUI_CURRENT_PAGE)();
    for (uint32_t depth = 0u; depth < 16u; ++depth) {
        if ((p & 7u) || p < FX_PORT_DDR_MIN || p > FX_PORT_DDR_MAX - 96u) return 0;
        uintptr_t next = *(const uintptr_t *)(p + 16u);
        if (!next) return (void *)p;
        if (next == p) return 0;
        p = next;
    }
    return 0;
}

const FxNativeDisplayProfile fx_native_display_profile = {
    .ram_begin = (uintptr_t)FX_PORT_DDR_MIN, .ram_end = (uintptr_t)FX_PORT_DDR_MAX,
    .native_menu_progress = FN(0x403f8df4),
    .compound_draw = FN(0x4032cbf8),
    .current_view_pointer = 0u,
    .gui_base_initialize = FN(0x40327428),
    .gui_bind_target = FN(0x40327464),
    .gui_draw_body = FN(0x4032ed48),
    .gui_extended_draw_body = FN(0x40332c40),
    .gui_get_visible = FN(0x403fa784),
    .gui_mark_object_dirty = FN(0x403fa768),
    .gui_mutex = FN(0xa033ffeb8),
    .gui_object_insert = FN(0x403f9ad8),
    .gui_object_remove = FN(0x403f9ae0),
    .gui_set_visible = FN(0x403fa778),
    .gui_target_dimensions = FN(0x40327494),
    .native_constant_paint_rectangle = FN(0x403330d4),
    .native_current_page = (uintptr_t)fx_z502_current_page,
    .native_global_surface = 0u,
    .global_surface_index = 4u, .shooting_view_id = 3u,
    .native_global_target = FN(0x403f9d3c),
    .gui_surface_initialize = FN(0x40332ba8),
    .native_graphics_current_device = FN(0x403fdb9c),
    .native_graphics_target_enabled = FN(0x4034a2b4),
    .native_graphics_target_enable = FN(0x4034a284),
    .native_graphics_acquire = FN(0x40326f98),
    .native_graphics_backing_rectangle = FN(0x4034a558),
    .native_graphics_release = FN(0x40326f9c),
    .native_list_begin = FN(0x40c7ab34),
    .native_list_count = FN(0x40c7a784),
    .native_list_next = FN(0x40c7a8f0),
    .native_menu_compositor_submit = FN(0x403f8e58),
    .native_menu_find_row_by_id = FN(0x403f9adc),
    .native_mutex_acquire = FN(0x40d30cdc),
    .native_mutex_release = FN(0x40d30c88),
    .native_object_dispatch = FN(0x4032f568),
    .native_rgba_float_conversion = FN(0x402f0818),
    .native_transparent_clear_rectangle = FN(0x403339b0),
    .native_view_id = FN(0x40399b64),
    .native_view_state = FN(0x40399b48),
    .row_draw = FN(0x4032812c),
    .row_children_offset = FN(0x130),
    .second_compound_draw = FN(0x403322c4),
    .vgAppendPathData = FN(0x4025321c),
    .vgClear = FN(0x40252e8c),
    .vgClearPath = FN(0x40252fb0),
    .vgCreatePaint = FN(0x40253998),
    .vgCreatePath = FN(0x40252f0c),
    .vgDestroyPaint = FN(0x40253a04),
    .vgDestroyPath = FN(0x4025301c),
    .vgDrawPath = FN(0x402538fc),
    .vgGetError = FN(0x402517fc),
    .vgGetPaint = FN(0x40253b2c),
    .vgGetfv = FN(0x40251ae8),
    .vgGeti = FN(0x40251a84),
    .vgSetPaint = FN(0x40253a74),
    .vgSetParameterfv = FN(0x40251f34),
    .vgSetParameteri = FN(0x40251db8),
    .vgSetfv = FN(0x40251908),
    .vgSeti = FN(0x402518a8),
    .vgCreateImage = FN(0x40253d10), .vgDestroyImage = FN(0x40253e40),
    .vgImageSubData = FN(0x40253f74), .vgDrawImage = FN(0x4025449c),
    .vgLoadMatrix = FN(0x40252a68), .vgGetMatrix = FN(0x40252ac0),
    .vgGetPixels = FN(0x40254730), .vgSetPixels = FN(0x40254534),
};
