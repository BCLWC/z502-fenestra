#include "fenestra_native_ui_dispatch.h"

/* The main loops of the menu task wait for a key or a timer, then run what is due. While a page with rows of modules is
 * open they also look a few times a second whether a module has changed something on it. */
enum { STOCK_POLL = 0x403deb98, STOCK_WAIT = 0x403decc8, LOOK_MS = 100 };
int fx_z63_menu_open(void);
void fx_z63_menu_repaint(void);
int fx_z502_theme_repaint_due(void);
void fx_z502_theme_repaint(void);

static uint32_t poll(void *flags)
{
    const uint32_t r = ((uint32_t (*)(void *))(uintptr_t)STOCK_POLL)(flags);
    fx_z63_menu_repaint();
    fx_z502_theme_repaint();
    return r;
}

static uint32_t next_wait(void)
{
    const uint32_t ms = ((uint32_t (*)(void))(uintptr_t)STOCK_WAIT)();
    return ms > LOOK_MS && (fx_z63_menu_open() || fx_z502_theme_repaint_due()) ? LOOK_MS : ms;
}

const FxNativeUiDispatchProfile fx_native_ui_dispatch_profile = {
    0x403e3464u, (uintptr_t)poll, (uintptr_t)next_wait, 16u, 0u,
    0x403e3034u, 0x403e3100u, 0x200000u, 0u
};
