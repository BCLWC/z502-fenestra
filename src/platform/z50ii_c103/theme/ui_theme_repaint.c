/* Draws the open screen of the Z50II C 1.03 again after a change of the look, see ui_theme_z50ii.c. */
#include "services.h"
#include "firmware.h"
#include <stdatomic.h>
#if defined(__aarch64__) && defined(FX_FREESTANDING)
#include "port_common.h"
#include "port_state.h"
#include "ms_addrs.h"
#include "port_hal.h"
#endif
#include "ui_theme.h"

/* The camera draws a part of the shooting screen only when that part changes, so after a new look the old icons would
 * stay until the user opens a menu. When the main menu or i menu is open instead, redraw that menu in place once. */
static _Atomic uint32_t repaint;
void fx_theme_changed(void)
{
    atomic_store(&repaint, 1u);
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    if (fx_native_ui_dispatch_profile.event_group && fx_native_ui_dispatch_profile.event_set &&
        fx_native_ui_dispatch_profile.wake_mask) {
        void *group = ((void *(*)(void))fx_native_ui_dispatch_profile.event_group)();
        if (group && fw_view((uint64_t)(uintptr_t)group, sizeof(uintptr_t)) &&
            *(const volatile uintptr_t *)group)
            ((void (*)(void *, uint32_t))fx_native_ui_dispatch_profile.event_set)(
                group, fx_native_ui_dispatch_profile.wake_mask);
    }
#endif
}
/* A page's surface has a list of its parts at C8: first, last, how many. A node: previous, next, part. In a part, 4 is
 * the kind, 8 the number of its icon, 10 its place, 28 says that it may be seen, 3C asks for it to be drawn and F0 for
 * its place to be emptied before. Many may be seen but have no icon yet: the firmware leaves them alone, and drawing them
 * would put hourglasses on the screen. Texts and the battery keep a picture of their own and change with their value. */
enum { PARTS = 0xc8u, PARTS_MAX = 1024u, PART_BYTES = 0x178u, PART_PLACE = 0x10u, PART_SEEN = 0x28u, PART_DRAW = 0x3cu,
       PART_EMPTY = 0xf0u, KIND_ICON = 4u, EMPTIED_MAX = 64u, EDGE = 2u, LOOKS_MAX = 50u, TREE_BUDGET = 1024u };
typedef struct {
    uintptr_t gui_draw_body, compound_draw, second_compound_draw, row_draw;
    uint32_t row_children_offset;
    uintptr_t text_dtor, modal_dtor;
    uint32_t (*release_text)(void *);
} FxZ502ThemeTreeOps;
static uint64_t emptied[EMPTIED_MAX], emptied_on;      /* only the menu task uses these, under the lock of the screen */
static uint32_t emptied_count, looks;
int fx_z502_theme_repaint_due(void) { return atomic_load(&repaint) || emptied_count; }
static int part_shown(const volatile uint8_t *part, const volatile uint32_t *w)
{
    return part[PART_SEEN] && (!(w[14] & 0x200u) || (w[11] & 0x4000u));
}
static int touches(uint64_t one, uint64_t other, uint32_t edge)
{
    const volatile uint16_t *a = (const volatile uint16_t *)(uintptr_t)(one + PART_PLACE);
    const volatile uint16_t *b = (const volatile uint16_t *)(uintptr_t)(other + PART_PLACE);
    return a[0] < b[2] + edge && b[0] < a[2] + edge && a[1] < b[3] + edge && b[1] < a[3] + edge;
}
static uint32_t emptied_at(uint64_t part)              /* which one emptied its place, or how many there are */
{
    uint32_t i = 0u;
    while (i < emptied_count && !touches(part, emptied[i], 0u)) ++i;
    return i;
}
static int rim_taken(uint64_t part)
{
    for (uint32_t i = emptied_at(part); i < emptied_count; ++i)
        if (touches(part, emptied[i], EDGE) && !touches(part, emptied[i], 0u)) return 1;
    return 0;
}
/* An icon is drawn over what is there, so a thinner one needs its place emptied first. Most icons are two parts, the edge
 * and the inside: only the first one at a place empties it. Emptying also takes the rim of an icon right beside it
 * that was drawn before, so those are drawn once more afterwards (beside). */
static void mark_icons(uint64_t surface, int beside)
{
    const uint64_t list = surface + PARTS;
    const uint64_t first = *(const volatile uint64_t *)(uintptr_t)list;
    uint64_t node = first;
    if (!first || first == list) return;
    for (uint32_t i = 0u; i < PARTS_MAX && node && (!i || node != first); ++i) {
        const volatile uint64_t *n = (const volatile uint64_t *)(const volatile void *)fw_view(node, 24u);
        if (!n || !fw_writable(n[2], PART_BYTES)) return;
        const uint64_t at = n[2];
        volatile uint8_t *part = (volatile uint8_t *)(uintptr_t)at;
        const volatile uint32_t *w = (const volatile uint32_t *)(const volatile void *)part;
        node = n[1];
        if (!part_shown(part, w) || w[1] != KIND_ICON || !w[2]) continue;
        if (beside) {
            if (rim_taken(at)) part[PART_DRAW] = 1u;
            continue;
        }
        if (emptied_at(at) == emptied_count) {
            if (part[PART_EMPTY] || emptied_count == EMPTIED_MAX) continue;
            part[PART_EMPTY] = 1u;
            emptied[emptied_count++] = at;
        }
        part[PART_DRAW] = 1u;
    }
}
/* Where a part keeps the list of the parts in it, by the function that draws it. 0: it has none that we know. */
static uint32_t children_at(const volatile uint8_t *part, const FxZ502ThemeTreeOps *ops, uint32_t *wrapped)
{
    const uintptr_t cb = *(const volatile uintptr_t *)(const volatile void *)(part + 0x48u);
    if ((ops->gui_draw_body && cb == ops->gui_draw_body) ||
        (!cb && !*(const volatile uintptr_t *)(const volatile void *)(part + 0xb0u)))
        return PARTS;
    if ((ops->compound_draw && cb == ops->compound_draw) ||
        (ops->second_compound_draw && cb == ops->second_compound_draw)) {
        *wrapped = 1u;
        return 0xd8u;
    }
    return ops->row_draw && cb == ops->row_draw && ops->row_children_offset >= 0xc0u ? ops->row_children_offset : 0u;
}
static void prepare_tree_walk(uint64_t at, int visible_only, const FxZ502ThemeTreeOps *ops, uint32_t depth, uint32_t *budget)
{
    if (!*budget || depth > 8u || !ops || !fw_writable(at, 0xc0u)) return;
    volatile uint8_t *part = (volatile uint8_t *)(uintptr_t)at;
    const volatile uint32_t *w = (const volatile uint32_t *)(const volatile void *)part;
    if (visible_only && depth && !part_shown(part, w)) return;
    --*budget;
    const uintptr_t cb = *(const volatile uintptr_t *)(const volatile void *)(part + 0x48u);
    const uintptr_t dtor = *(const volatile uintptr_t *)(const volatile void *)(part + 0x58u);
    if (ops->release_text && w[3] == 2u && *(const volatile uintptr_t *)(const volatile void *)(part + 0x68u) &&
        ((ops->row_draw && cb == ops->row_draw) ||
         (ops->text_dtor && dtor == ops->text_dtor) ||
         (ops->modal_dtor && dtor == ops->modal_dtor)))
        (void)ops->release_text((void *)(uintptr_t)at);
    part[PART_DRAW] = 1u;
    uint32_t wrapped = 0u;
    const uint32_t offset = children_at(part, ops, &wrapped);
    if (!offset) return;
    if (!fw_writable(at, (uint64_t)offset + 24u)) return;
    const uint64_t list = at + offset;
    const uint64_t first = *(const volatile uint64_t *)(uintptr_t)list;
    const uint32_t count = *(const volatile uint32_t *)(uintptr_t)(list + 16u);
    if (!first || first == list || !count || count > 256u) return;
    uint64_t node = first;
    for (uint32_t i = 0u; i < count && *budget && node && (!i || node != first); ++i) {
        const volatile uint64_t *n = (const volatile uint64_t *)(const volatile void *)fw_view(node, 24u);
        if (!n) return;
        node = n[1];
        uint64_t child = n[2];
        if (wrapped) {
            const volatile uint8_t *wp = fw_view(child, 8u);
            if (!wp) return;
            child = *(const volatile uint64_t *)(const volatile void *)wp;
        }
        prepare_tree_walk(child, visible_only, ops, depth + 1u, budget);
    }
}
void fx_z502_theme_prepare_tree(uint64_t surface, int visible_only, const FxZ502ThemeTreeOps *ops);
void fx_z502_theme_prepare_tree(uint64_t surface, int visible_only, const FxZ502ThemeTreeOps *ops)
{
    uint32_t budget = TREE_BUDGET;
    prepare_tree_walk(surface, visible_only, ops, 0u, &budget);
}
/* as it was, once the camera has drawn them all, or if it does not */
static void finish(uint64_t surface)
{
    uint32_t waiting = 0u;
    if (surface && surface == emptied_on) {
        for (uint32_t i = 0u; i < emptied_count; ++i) {
            if (!fw_writable(emptied[i], PART_BYTES)) continue;
            waiting += ((volatile uint8_t *)(uintptr_t)emptied[i])[PART_DRAW] != 0u;
        }
        if (waiting && ++looks < LOOKS_MAX) return;
    } else if (!surface && ++looks < LOOKS_MAX) {
        return;
    }
    if (!surface || surface == emptied_on) {
        for (uint32_t i = 0u; i < emptied_count; ++i) {
            if (!fw_writable(emptied[i], PART_BYTES)) continue;
            ((volatile uint8_t *)(uintptr_t)emptied[i])[PART_EMPTY] = 0u;
        }
    }
    if (surface && surface == emptied_on) mark_icons(surface, 1);
    emptied_count = 0u;
    emptied_on = 0u;
}
/* surface: of the shooting screen, 0 if another page is open */
void fx_z502_theme_repaint_step(uint64_t surface);
void fx_z502_theme_repaint_step(uint64_t surface)
{
    if (emptied_count) finish(surface);
    else if (atomic_exchange(&repaint, 0u)) {
        looks = 0u;
        emptied_on = surface;
        if (surface) mark_icons(surface, 0);
    }
}
#if defined(__aarch64__) && defined(FX_FREESTANDING)
static uint32_t page_stack_info(uint32_t *bottom_id, uint32_t *top_id)
{
    *bottom_id = *top_id = 0u;
    const uint64_t stack = FW_AT(uint64_t, Z502_IMENU_PAGE_STACK);
    const volatile uint8_t *p = fw_view(stack, 24u);
    if (!p) return 0u;
    const uint32_t size = *(const volatile uint32_t *)(const volatile void *)p;
    const uint32_t count = *(const volatile uint32_t *)(const volatile void *)(p + 8u);
    const uint64_t list = *(const volatile uint64_t *)(const volatile void *)(p + 16u);
    if (size != 8u || !count || count > 32u) return 0u;
    const volatile uint8_t *b0 = fw_view(list, 8u);
    const volatile uint8_t *bt = fw_view(list + (count - 1u) * 8u, 8u);
    if (!b0 || !bt) return 0u;
    b0 = fw_view(*(const volatile uint64_t *)(const volatile void *)b0, 4u);
    bt = fw_view(*(const volatile uint64_t *)(const volatile void *)bt, 4u);
    if (!b0 || !bt) return 0u;
    *bottom_id = *(const volatile uint32_t *)(const volatile void *)b0 >> 16;
    *top_id = *(const volatile uint32_t *)(const volatile void *)bt >> 16;
    return count;
}
static int has_menu_root(const FxNativePage *page)
{
    const FxNativePage *seen[64];
    uint32_t n = 0u;
    while (page && n < 64u && fw_writable((uint64_t)(uintptr_t)page, sizeof(*page))) {
        if ((page->identity >> 16) == 1u) return 1;
        for (uint32_t i = 0u; i < n; ++i)
            if (seen[i] == page) return 0;
        seen[n++] = page;
        page = (const FxNativePage *)page->previous;
    }
    return 0;
}
static FxZ502ThemeTreeOps tree_ops(const FxPortHal *hal)
{
    FxZ502ThemeTreeOps ops = {
        .gui_draw_body = fx_native_display_profile.gui_draw_body,
        .compound_draw = fx_native_display_profile.compound_draw,
        .second_compound_draw = fx_native_display_profile.second_compound_draw,
        .row_draw = fx_native_display_profile.row_draw,
        .row_children_offset = (uint32_t)fx_native_display_profile.row_children_offset,
        .text_dtor = hal && hal->ui.title ? hal->ui.title->destructor : 0u,
        .modal_dtor = hal && hal->ui.title ? hal->ui.title->modal_destructor : 0u,
        .release_text = hal && hal->ui.text ? (uint32_t (*)(void *))hal->ui.text->release_text : 0,
    };
    return ops;
}
static int repaint_pages(const FxPortHal *hal, const FxNativePage *page, int opaque_clear, int visible_only)
{
    const FxNativePage *pages[64];
    uint32_t count = 0u;
    const FxNativePage *at = page;
    while (at && count < 64u && fw_writable((uint64_t)(uintptr_t)at, sizeof(*at))) {
        for (uint32_t i = 0u; i < count; ++i)
            if (pages[i] == at) return 0;
        pages[count++] = at;
        at = (const FxNativePage *)at->previous;
    }
    if (at || !count) return 0;
    const uint64_t top_surface = (uint64_t)pages[0]->surface;
    if (!fw_writable(top_surface, 0x118u) || !fx_native_display_profile.gui_bind_target ||
        !fx_native_display_profile.gui_target_dimensions)
        return 0;
    ((void (*)(void *))fx_native_display_profile.gui_bind_target)((void *)(uintptr_t)top_surface);
    const uint32_t size = ((uint32_t (*)(void *))fx_native_display_profile.gui_target_dimensions)(
        (void *)(uintptr_t)top_surface);
    const uint32_t width = size & 65535u, height = size >> 16;
    if (!width || !height || width > FX_SCENE_EXTENT || height > FX_SCENE_EXTENT) return 0;
    const uint16_t rect[4] = {0u, 0u, (uint16_t)width, (uint16_t)height};
    if (opaque_clear) {
        if (!fx_native_display_profile.native_constant_paint_rectangle) return 0;
        const struct { uint32_t type, reserved; uint64_t color; } brush = {2u, 0u, 255u};
        ((void (*)(const uint16_t *, const uint32_t *, const void *, void *))
            fx_native_display_profile.native_constant_paint_rectangle)(rect, &size, &brush, 0);
    } else {
        if (!fx_native_display_profile.native_transparent_clear_rectangle) return 0;
        ((void (*)(const uint16_t *, const uint32_t *, void *))
            fx_native_display_profile.native_transparent_clear_rectangle)(rect, &size, 0);
    }
    const FxZ502ThemeTreeOps ops = tree_ops(hal);
    const FxNativeMenuDrawProfile *md = &hal->ui.menu_draw;
    while (count) {
        const FxNativePage *cur = pages[--count];
        const uint64_t surf = (uint64_t)cur->surface, cont = (uint64_t)cur->content;
        if (fw_writable(surf, 0x118u)) {
            fx_z502_theme_prepare_tree(surf, visible_only, &ops);
            if (!*(const volatile uintptr_t *)(uintptr_t)(surf + 0x48u) &&
                !*(const volatile uintptr_t *)(uintptr_t)(surf + 0xb0u)) {
                ((void (*)(void *))fx_native_display_profile.gui_bind_target)((void *)(uintptr_t)surf);
                if (fx_native_display_profile.gui_draw_body)
                    (void)((uint32_t (*)(void *, void *))fx_native_display_profile.gui_draw_body)(
                        (void *)(uintptr_t)surf, 0);
            } else if (fx_native_display_profile.native_object_dispatch) {
                (void)((uint32_t (*)(void *, void *, void *))fx_native_display_profile.native_object_dispatch)(
                    (void *)(uintptr_t)surf, 0, 0);
            }
        }
        if (fw_writable(cont, 0x118u) && fx_native_display_profile.native_object_dispatch) {
            fx_z502_theme_prepare_tree(cont, visible_only, &ops);
            int16_t clip[4] = {0, 0, 0, 0};
            const void *use_clip = 0;
            if (md->device && md->rectangle && md->empty) {
                const uint32_t dev = ((uint32_t (*)(uint32_t))md->device)(2u);
                ((void (*)(uint32_t, uint32_t, uint32_t, void *))md->rectangle)(1u, 1u, dev, clip);
                if (!((uint32_t (*)(const void *))md->empty)(clip)) use_clip = clip;
            }
            (void)((uint32_t (*)(void *, const void *, void *))fx_native_display_profile.native_object_dispatch)(
                (void *)(uintptr_t)cont, use_clip, 0);
        }
    }
    return 1;
}
static int repaint_modal(const FxPortHal *hal, const FxNativePage *page)
{
    if (!fw_writable((uint64_t)page->surface, 0x118u)) return 0;
    const FxZ502ThemeTreeOps ops = tree_ops(hal);
    fx_z502_theme_prepare_tree((uint64_t)page->surface, 0, &ops);
    FxNativeMenuDrawProfile draw = hal->ui.menu_draw;
    draw.restore = (uintptr_t)fx_native_backdrop_restore;
    return fx_native_menu_draw(&draw, page) == FX_OK;
}
#endif
void fx_z502_theme_repaint(void)
{
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    static uint32_t defer_ticks;
    if (!fx_z502_theme_repaint_due()) return;
    const FxPortHal *hal = fx_port_hal();
    void *mutex = (void *)(uintptr_t)FX_PORT_GUI_MUTEX;
    int submit = 0;
    FX_PORT_FN(FX_PORT_GUI_LOCK_FN, void (*)(void *))(mutex);
    const FxNativePage *page = (const FxNativePage *)hal->ui.current_page();
    uint32_t bottom_id = 0u, top_id = 0u;
    const uint32_t stack_count = page_stack_info(&bottom_id, &top_id);
    const int shooting = FW_AT(uint8_t, Z63_DS_SHOOTING_SCREEN) == 1u;
    const int imenu = shooting && (top_id == Z502_IMENU_PAGE || top_id == Z502_IMENU_PAGE_LCD || stack_count > 1u);
    const int menu = !shooting && (bottom_id == 1u || has_menu_root(page));
    const int ready = page && fw_writable((uint64_t)page->surface, 0x118u);
    if (shooting && !imenu && stack_count == 1u && ready && !page->previous) {
        defer_ticks = 0u;
        fx_z502_theme_repaint_step((uint64_t)page->surface);
    } else if ((imenu || menu || shooting) && !ready && !emptied_count && ++defer_ticks < 10u) {
        /* Wait briefly while the firmware finishes setting up a newly opened page. */
    } else if (imenu && ready) {
        defer_ticks = 0u;
        if (emptied_count) fx_z502_theme_repaint_step(0u);
        if (atomic_exchange(&repaint, 0u)) submit = repaint_pages(hal, page, 0, 1);
    } else if (menu && ready) {
        defer_ticks = 0u;
        if (emptied_count) fx_z502_theme_repaint_step(0u);
        if (atomic_exchange(&repaint, 0u))
            submit = fx_native_page_modal(page) ? repaint_modal(hal, page) : repaint_pages(hal, page, 1, 0);
    } else {
        defer_ticks = 0u;
        fx_z502_theme_repaint_step(0u);
    }
    FX_PORT_FN(FX_PORT_GUI_UNLOCK_FN, void (*)(void *))(mutex);
    if (submit)
        FX_PORT_FN(FX_PORT_GUI_COMPOSITOR_SUBMIT, void (*)(void *, uint32_t, uint32_t))(
            (void *)(uintptr_t)FX_PORT_GUI_COMPOSITOR_CTX, 3u, 7u);
#endif
}
