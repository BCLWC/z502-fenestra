/* Thin Nikon Z50II C1.03 HAL profile and target symbol adapters.
 * All runtime logic lives in src/platform/common/port_*.c. */
#include "port_state.h"
#include "z502_debug_identity.h"
#include "z502_fdbg.h"

#define Z502_PTP_CAPS ((1u << (FX_PTP_STATUS - 1u)) | (1u << (FX_PTP_ECHO - 1u)) | \
                       (1u << (FX_PTP_IDENTITY - 1u)) | (1u << (FX_PTP_RTOS_MONITOR - 1u)) | \
                       (1u << (FX_Z502_PTP_FDBG - 1u)))

extern void *fx_z502_current_page(void);
extern const FxPortFeatureHooks fx_z63_feature_hooks;
FX_PORT_DECLARE_TRAMPOLINES(z502);

FX_PORT_DEFINE_UI_LAYOUT(z502_ui_layout, fx_z502_current_page,
                         0x403b6eb8, 0x403b6fcc, 0x403b710c, 0x403b6f34,
                         0x403b58c0, 0x403b5b84, 0x403b73b0, 0x403b5dd8);

static const FxNativeVisibilityProfile z502_ui_visibility = {
    (uintptr_t)fx_z502_current_page, FX_PORT_GUI_FIND_ROW, 0x403fa7b8u, UINT64_C(0x4032812c),
    FX_PORT_GUI_ROW_CHILD, FX_PORT_GUI_ROW_STRIDE, FX_PORT_GUI_ARROW_CHILD_ID, FX_PORT_GUI_VALUE_CHILD_ID
};

static const FxNativeTextProfile z502_ui_text = {
    (uintptr_t)fx_z502_current_page, FX_PORT_GUI_FIND_ROW, FX_PORT_GUI_ROW_CHILD,
    0x403fa798u, 0x403fa7d8u, 0x40334e0cu, 0x4032812cu,
    FX_PORT_GUI_VALUE_CHILD_ID, FX_PORT_GUI_ROW_STRIDE, FX_PORT_GUI_VALUE_STRIDE,
    0x403fa9acu, 0x403274ecu, 0x403273c8u
};

static const FxNativeEvent z502_editor_events[] = {
    {0x2afu, 0x4051ae70u, 0x0u, 0u}, {0x2b0u, 0x4051ae74u, 0x0u, 0u},
    {0x2b1u, 0x4051ae78u, 0x0u, 0u}, {0x2b2u, 0x4051ae7cu, 0x0u, 0u},
    {0x2c9u, 0x4051ae88u, 0x0u, 0u}, {0x2cau, 0x4051ae8cu, 0x0u, 0u},
    {0x2cbu, 0x4051ae8cu, 0x403b9100u, 0u}, {0x2ccu, 0x4051ae88u, 0x403b9100u, 0u},
    {0x2dau, 0x4051aec4u, 0x0u, 0u}, {0x2ddu, 0x4051aec8u, 0x0u, 0u},
    {0x32fu, 0x4051aed0u, 0x0u, 0u}, {0x331u, 0x4051aed4u, 0x0u, 0u},
};

static const FxNativeUiEditorProfile z502_ui_editor = {
    (const FxNativePage *)(uintptr_t)UINT64_C(0xa02908318), z502_editor_events,
    12u, 0x2dbu, 0x2aau, 0x333u,
    0x40624eb4u, 0x40626fb0u, 0x405208f8u, 0x403b979cu, (uintptr_t)fx_z502_current_page
};

static const FxNativeUiReaderProfile z502_ui_reader = {
    {(uintptr_t)fx_z502_current_page, FX_PORT_GUI_FIND_ROW, 0x40334e0cu, FX_PORT_GUI_MARK_DIRTY,
     0x4032ff0cu, 0x4032dab0u, FX_PORT_GUI_TITLE_CHILD_ID},
    0x403274ecu, 0x403273c8u, 720u, 480u
};

static const FxNativeTitleProfile z502_ui_title = {
    (uintptr_t)fx_z502_current_page, FX_PORT_GUI_FIND_ROW, 0x40334e0cu, FX_PORT_GUI_MARK_DIRTY,
    0x4032ff0cu, 0x4032dab0u, FX_PORT_GUI_TITLE_CHILD_ID
};

static const FxNativeDialogStyle z502_ui_dialog = {
    (const FxNativeDescriptor *)(uintptr_t)UINT64_C(0xa028b88e8),
    (const FxNativeRow *)(uintptr_t)UINT64_C(0x43958774), 340u, 2u
};

FX_PORT_DEFINE_PTP_IDENTITY(z502_ptp_identity, Z502_PTP_CAPS,
                            fx_z502_debug_application, fx_z502_debug_module, fx_z502_debug_build);

FX_PORT_DEFINE_PTP_PROFILE(z502, UINT64_C(0x408002e0), UINT64_C(0x4080031c), UINT64_C(0x408003c4),
                           UINT64_C(0x408003d0), UINT64_C(0x408006c0),
                           UINT64_C(0xa04947c34), UINT64_C(0xa049484b0), 0x200u);

/* Linux bridge disabled on Z50II C1.03 (not advertised in Z502_PTP_CAPS). */
FX_PORT_DEFINE_LINUX_PROFILE(0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, "FXL3",
                             0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);

static const FxPortHal z502_hal = {
    .menu = {
        .state_magic = UINT32_C(0x465a354d), .startup_meta_magic = UINT32_C(0x46585335),
        .ptp_meta_magic = UINT32_C(0x46585035), .nav_terminal = 0x3f7u, .nav_back_event = 0x2b1u,
        .nav_select_events = {0x2b2u, 0x2b7u, 0x2cbu, 0x2dau},
        .nav_compact_prefix = 14u, .nav_compact_terminal_index = 54u,
        .page_close_cb = UINT64_C(0x403b96d0), .entry_link_action = 0u,
        .setup_row_id_fenestra = 0x7ff0u, .setup_row_id_wonder = 0u,
        .feature_text_slots = 544u,
    },
    .ui = {
        .current_page = fx_z502_current_page, .layout = &z502_ui_layout, .visibility = &z502_ui_visibility,
        .text = &z502_ui_text, .editor = &z502_ui_editor, .reader = &z502_ui_reader,
        .title = &z502_ui_title, .dialog = &z502_ui_dialog,
        .menu_draw = {0x403f9bb4u, 0x4032f568u, 0x403f9d3cu, 0x403fdbdcu, 0x40c7c2f4u,
                      FX_PORT_GUI_FIND_ROW, FX_PORT_GUI_TITLE_CHILD_ID, 0u},
    },
    .comm = FX_PORT_COMM_BUNDLE(z502, Z502_PTP_CAPS, &z502_ptp_identity),
    .features = &fx_z63_feature_hooks,
};

const FxPortHal *fx_port_hal(void) { return &z502_hal; }

FX_PORT_DEFINE_TARGET_EXPORTS(z502)

FX_PORT_DEFINE_METADATA(z502, UINT32_C(0x465a354d), UINT32_C(0x46585335), UINT32_C(0x46585035));
