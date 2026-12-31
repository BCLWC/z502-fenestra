/* Slot 9 with the actual Z50II adapter, dispatcher and core. ROM is read-only.
 * Model just the RAM variables, draw routes, and one descriptor. No device I/O. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "services.h"
#include "ui_theme.h"

#define SVC(name) const FxZ63ModuleService fx_##name##_service = {0}
SVC(z63_language); SVC(z63_grid); SVC(z63_power_status); SVC(z63_orientation);
SVC(z63_highlight); SVC(z63_module_memory); SVC(z502_wav_shutter);
SVC(z502_color_lut); SVC(z63_h265_rate); SVC(z502_raw_precapture);
SVC(z502_af_models); SVC(z502_rec_beep); SVC(z63_display_scene); SVC(z502_imenu_row); SVC(z502_gyro); SVC(z502_shutter_count); SVC(z502_iso_double); SVC(z502_face_dpad); SVC(z502_spaf); SVC(z502_lens_info);
void fx_z63_grid_tick(void) {}
void fx_z502_wav_shutter_tick(void) {}
void fx_lut_live_tick(void) {}
void fx_z502_h265_tick(void) {}
void fx_z502_raw_precapture_tick(void) {}
void fx_z502_af_models_tick(void) {}
void fx_z502_rec_beep_tick(void) {}
void fx_z502_imenu_row_tick(void) {}
void fx_z502_spaf_tick(void) {}
void fx_z502_lens_info_tick(void) {}
void fx_z502_gyro_tick(void) {}
void fx_z63_display_scene_stop_all(void) {}
int fx_z63_port_master_on(void) { return 1; }
uint32_t fx_z502_theme_colour(uint32_t number);
static uint32_t photo_ms;
uint32_t fx_z502_photo_ms(void) { return photo_ms; }

void fx_theme_changed(void);
int fx_z502_theme_repaint_due(void);
void fx_z502_theme_repaint_step(uint64_t surface);
typedef struct {
    uintptr_t gui_draw_body, compound_draw, second_compound_draw, row_draw;
    uint32_t row_children_offset;
    uintptr_t text_dtor, modal_dtor;
    uint32_t (*release_text)(void *);
} FxZ502ThemeTreeOps;
void fx_z502_theme_prepare_tree(uint64_t surface, int visible_only, const FxZ502ThemeTreeOps *ops);

static unsigned text_releases;
static void *released_objs[8];
static uint32_t fake_release_text(void *obj)
{
    assert(text_releases < 8);
    released_objs[text_releases++] = obj;
    *(uintptr_t *)((uint8_t *)obj + 0x68) = 0;
    return 1;
}

/* Parts of the shooting screen, plus menu / i-menu widget trees and circular lists. */
static void repaint_marks(void)
{
    enum { N = 7, SEEN = 0x28, DRAW = 0x3c, EMPTY = 0xf0 };
    static _Alignas(8) uint8_t part[N][0x178], surface[0x118];
    static uint64_t node[N][3];
    static const struct { uint32_t kind, icon, f2c, f38; uint16_t at[4]; uint8_t seen; } is[N] = {
        {4, 7, 0x4000, 0x22a, {49, 18, 75, 40}, 1}, {4, 8, 0x4000, 0x22a, {49, 18, 75, 40}, 1},
        {4, 9, 0, 0, {13, 6, 49, 42}, 1}, {4, 0, 0, 0, {80, 50, 116, 86}, 1},
        {2, 8, 0, 0, {599, 436, 671, 468}, 1}, {4, 5, 0, 0, {200, 6, 230, 40}, 0},
        {4, 11, 0, 0x22a, {650, 232, 718, 268}, 1}};                      /* hidden H.265-style badge: +38 has 0x200, +2c is 0 */
    for (unsigned i = 0; i < N; ++i) {
        memcpy(part[i] + 4, &is[i].kind, 4); memcpy(part[i] + 8, &is[i].icon, 4);
        memcpy(part[i] + 0x10, is[i].at, 8); part[i][SEEN] = is[i].seen;
        memcpy(part[i] + 0x2c, &is[i].f2c, 4); memcpy(part[i] + 0x38, &is[i].f38, 4);
        node[i][0] = (uintptr_t)node[(i + N - 1) % N];
        node[i][1] = (uintptr_t)node[(i + 1) % N];                        /* circular doubly-linked list, as on camera */
        node[i][2] = (uintptr_t)part[i];
    }
    const uint64_t first = (uintptr_t)node, on = (uintptr_t)surface;
    memcpy(surface + 0xc8, &first, 8);
    fx_z502_theme_repaint_step(on);                                       /* clears what the calls before asked for */
    for (unsigned i = 0; i < N; ++i) part[i][DRAW] = part[i][EMPTY] = 0;
    while (fx_z502_theme_repaint_due()) fx_z502_theme_repaint_step(0);
    for (unsigned i = 0; i < N; ++i) part[i][DRAW] = part[i][EMPTY] = 0;

    fx_theme_changed();
    assert(fx_z502_theme_repaint_due());
    fx_z502_theme_repaint_step(on);
    for (unsigned i = 0; i < N; ++i) assert(part[i][DRAW] == (i < 3) && part[i][EMPTY] == (i == 0 || i == 2));
    part[0][DRAW] = part[1][DRAW] = 0;                                    /* the camera is not done yet */
    fx_z502_theme_repaint_step(on);
    assert(part[0][EMPTY] && fx_z502_theme_repaint_due());
    part[2][DRAW] = 0;
    fx_z502_theme_repaint_step(on);                                       /* only the icon that lost its rim, once more */
    for (unsigned i = 0; i < N; ++i) assert(part[i][DRAW] == (i < 2) && !part[i][EMPTY]);
    assert(!fx_z502_theme_repaint_due());

    part[0][DRAW] = part[1][DRAW] = 0;
    fx_theme_changed();                                                   /* another page is open: nothing to do */
    fx_z502_theme_repaint_step(0);
    for (unsigned i = 0; i < N; ++i) assert(!part[i][DRAW] && !part[i][EMPTY]);
    assert(!fx_z502_theme_repaint_due());
    fx_theme_changed();                                                   /* never drawn: given up, nothing is left behind */
    fx_z502_theme_repaint_step(on);
    unsigned n = 0;
    while (fx_z502_theme_repaint_due()) { fx_z502_theme_repaint_step(0); assert(++n < 100); }
    for (unsigned i = 0; i < N; ++i) assert(!part[i][EMPTY]);

    /* i-menu & main-menu widget tree: title text cache released, cell + child icon marked, hidden codec icon skipped */
    static _Alignas(8) uint8_t im_surf[0x118], title[0x178], hidden_codec[0x178], cell[0x178], cell_icon[0x178], back_btn[0x178];
    static uint64_t im_nodes[4][3], cell_node[3];
    memset(im_surf, 0, sizeof im_surf); memset(title, 0, sizeof title); memset(hidden_codec, 0, sizeof hidden_codec);
    memset(cell, 0, sizeof cell); memset(cell_icon, 0, sizeof cell_icon); memset(back_btn, 0, sizeof back_btn);
    const FxZ502ThemeTreeOps ops = {
        .gui_draw_body = 0x1001u, .compound_draw = 0x1002u, .second_compound_draw = 0x1003u, .row_draw = 0x1004u,
        .row_children_offset = 0x130u, .text_dtor = 0x2001u, .modal_dtor = 0x2002u, .release_text = fake_release_text,
    };
    const uint32_t k_text = 1, k_icon = 4, k_row = 16, k_back = 10, src_text = 2, src_icon = 1;
    const uint32_t vis_4000 = 0x4000, flg_22a = 0x22a, flg_4 = 4, count4 = 4, count1 = 1;
    const uintptr_t cached_glyphs = 0xdeadbeefu;
    /* title: visible text widget with cached glyphs at +0x68 */
    memcpy(title + 4, &k_text, 4); memcpy(title + 0x0c, &src_text, 4);
    title[SEEN] = 1; memcpy(title + 0x2c, &vis_4000, 4); memcpy(title + 0x38, &flg_22a, 4);
    memcpy(title + 0x58, &ops.text_dtor, sizeof(uintptr_t)); memcpy(title + 0x68, &cached_glyphs, sizeof(uintptr_t));
    /* hidden_codec: +0x28 is 1, +0x38 has 0x200, +0x2c is 0 -> must NOT be marked in i-menu */
    memcpy(hidden_codec + 4, &k_icon, 4); memcpy(hidden_codec + 0x0c, &src_icon, 4);
    hidden_codec[SEEN] = 1; memcpy(hidden_codec + 0x38, &flg_22a, 4);
    /* cell (row_draw) containing cell_icon at +0x130, plus cached row label text for menu mode */
    memcpy(cell + 4, &k_row, 4); memcpy(cell + 0x0c, &src_text, 4);
    cell[SEEN] = 1; memcpy(cell + 0x2c, &vis_4000, 4); memcpy(cell + 0x38, &flg_4, 4);
    memcpy(cell + 0x48, &ops.row_draw, sizeof(uintptr_t)); memcpy(cell + 0x68, &cached_glyphs, sizeof(uintptr_t));
    memcpy(cell_icon + 4, &k_icon, 4); memcpy(cell_icon + 0x0c, &src_icon, 4);
    cell_icon[SEEN] = 1; memcpy(cell_icon + 0x2c, &vis_4000, 4); memcpy(cell_icon + 0x38, &flg_22a, 4);
    cell_node[0] = cell_node[1] = (uintptr_t)cell_node; cell_node[2] = (uintptr_t)cell_icon;
    const uint64_t cell_first = (uintptr_t)cell_node;
    memcpy(cell + 0x130, &cell_first, 8); memcpy(cell + 0x140, &count1, 4);
    /* [i]:back widget with empty self-linked list at +0x140 */
    memcpy(back_btn + 4, &k_back, 4); back_btn[SEEN] = 1; memcpy(back_btn + 0x38, &flg_4, 4);
    uint8_t *im_items[4] = {title, hidden_codec, cell, back_btn};
    for (unsigned i = 0; i < 4; ++i) {
        im_nodes[i][0] = (uintptr_t)im_nodes[(i + 3) % 4];
        im_nodes[i][1] = (uintptr_t)im_nodes[(i + 1) % 4];
        im_nodes[i][2] = (uintptr_t)im_items[i];
    }
    const uint64_t im_first = (uintptr_t)im_nodes;
    memcpy(im_surf + 0xc8, &im_first, 8); memcpy(im_surf + 0xd8, &count4, 4);

    text_releases = 0;
    fx_z502_theme_prepare_tree((uintptr_t)im_surf, 1, &ops);
    assert(im_surf[DRAW] == 1 && title[DRAW] == 1 && cell[DRAW] == 1 && cell_icon[DRAW] == 1 && back_btn[DRAW] == 1);
    assert(hidden_codec[DRAW] == 0);
    assert(text_releases == 2 && released_objs[0] == title && released_objs[1] == cell);
    assert(*(uintptr_t *)(title + 0x68) == 0 && *(uintptr_t *)(cell + 0x68) == 0);
}

enum { BASE = 0x40160000, ROM_BYTES = 80017781, PLACE = 0x44a666c0, SCREEN = 0x43957500 };
static uint8_t *rom;
static uint64_t ptr[] = {Z502_THEME_ICON_TABLE, Z502_THEME_COLOUR_TABLE, Z502_THEME_GRADIENT_TABLE,
                         Z502_THEME_FONT_TABLE, Z502_THEME_FONT_SIZES};
static uint64_t screen = SCREEN;
static uint32_t branch = 0x14000001u, gradient = 0x2000u, zero;
static uint32_t draw = 0x14000001u, erase = 0x14000001u;
const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes)
{
    static const uint64_t var[] = {Z502_THEME_ICON_VAR, Z502_THEME_COLOUR_VAR, Z502_THEME_GRADIENT_VAR,
                                   Z502_THEME_FONT_VAR, Z502_THEME_FONT_SIZE_VAR};
    for (unsigned i = 0; i < 5; ++i) if (at == var[i] && bytes <= 8) return (uint8_t *)&ptr[i];
    if (at == PLACE + Z502_THEME_DESCRIPTORS_RAM) return (uint8_t *)&screen;
    if (at == Z502_THEME_GRADIENT_TYPE) return (uint8_t *)&gradient;
    if (at == Z502_THEME_COLOUR_TYPE || at == Z502_THEME_FONT_CACHE) return (uint8_t *)&zero;
    if (at == Z502_THEME_DRAW_SITE) return (uint8_t *)&draw;
    if (at == Z502_THEME_ERASE_SITE) return (uint8_t *)&erase;
    if (at == Z502_THEME_COLOUR_SITE || at == Z502_THEME_BOX_SITE ||
        at == Z502_THEME_TILE0_SITE || at == Z502_THEME_TILE1_SITE) return (uint8_t *)&branch;
    if (at >= BASE && at < BASE + ROM_BYTES && bytes <= BASE + ROM_BYTES - at) return rom + (at - BASE);
    return (uint8_t *)(uintptr_t)at; /* host storage allocated by the test or adapter */
}
FxResult fx_platform_module_transfer(FxPlatformOwner *o, uint64_t at, void *buf, uint32_t n, uint32_t write)
{
    (void)o;
    if (!at || write) return FX_BOUNDS;
    memcpy(buf, (void *)(uintptr_t)at, n);
    return FX_OK;
}
static FxServiceReply a;
static uint64_t cookie;
static FxResult invoke(uint32_t op, uint64_t token, uint32_t kind, const void *data, uint32_t n)
{
    FxNamedBinding b = {.bytes = FX_Z63_MS_UI_THEME};
    FxServiceRequest q = {.bytes = n};
    q.arg[2] = kind;
    if (n) memcpy(q.data, data, n);
    memset(&a, 0, sizeof a);
    return fx_z63_module_service_resource(NULL, op, &b, NULL, token, &cookie, &q, &a);
}
#define CALL(op,p,n) invoke(FX_RESOURCE_CALL, 7, PORT_THEME_##op, p, n)
static PortThemeInfo query(void)
{
    PortThemeInfo info;
    assert(CALL(QUERY, NULL, 0) == FX_OK && a.bytes == sizeof info);
    memcpy(&info, a.data, sizeof info);
    return info;
}
int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *input = fopen(argv[1], "rb");
    rom = malloc(ROM_BYTES);
    assert(input && rom && fread(rom, 1, ROM_BYTES, input) == ROM_BYTES);
    assert(!fclose(input));
    assert(CALL(QUERY, NULL, 0) == FX_STALE);
    assert(invoke(FX_RESOURCE_ATTACH, 7, 0, NULL, 0) == FX_OK);
    assert(invoke(FX_RESOURCE_ATTACH, 8, 0, NULL, 0) == FX_BUSY);
    PortThemeInfo info = query();
    assert(info.abi == 1 && info.parts == 31 && !info.why && info.look == PORT_THEME_LOOK_STOCK);
    assert(info.picture_width == 720 && info.picture_height == 480 && info.icons == 6677);
    assert(info.colours == 555 && info.gradient_colours == 48 && info.fonts == 24);
    /* the time since the last photo is passed on; a note is taken only when complete, and changes nothing */
    assert(!info.photo_ms);
    photo_ms = 1234;
    assert(query().photo_ms == 1234);
    photo_ms = 0;
    PortThemeNote note = {.what = PORT_THEME_NOTE_AGAIN, .restore = 1, .attempt = 1, .step = "read", .file = "THEMES/BLUE.FTH"};
    assert(CALL(NOTE, &note, sizeof note) == FX_OK && CALL(NOTE, &note, sizeof note - 1) == FX_ARGUMENT);
    note.what = 4; assert(CALL(NOTE, &note, sizeof note) == FX_ARGUMENT);
    note.what = 0; assert(CALL(NOTE, &note, sizeof note) == FX_ARGUMENT);
    note.what = 1; memset(note.file, 'x', sizeof note.file); assert(CALL(NOTE, &note, sizeof note) == FX_ARGUMENT);
    note.file[23] = 0; memset(note.step, 'x', sizeof note.step); assert(CALL(NOTE, &note, sizeof note) == FX_ARGUMENT);
    note.step[11] = 0; assert(CALL(NOTE, &note, sizeof note) == FX_OK);
    erase = Z502_THEME_ERASE_STOCK;
    assert(!(query().parts & PORT_THEME_PART_BACKGROUND));
    erase = branch;
    draw = Z502_THEME_DRAW_STOCK;
    assert(query().why == PORT_THEME_WHY_CODE);
    draw = branch;
    uint32_t n = 0;
    assert(fx_theme_screen_of(PLACE, &n) == SCREEN && n > 0 && fx_theme_screen_known(SCREEN, n));
    assert(!fx_theme_screen_of(PLACE + 1, &n));
    assert(fx_theme_place_now(PLACE) == SCREEN);
    uint32_t mask = 0;
    const volatile uint8_t *png = fx_theme_icon_stock(0, &mask);
    assert(png && png[0] == 137 && png[1] == 'P' && mask < 2);
    const uint32_t first = fx_z502_theme_colour(1);
    const PortThemeBegin begin = {.key = 42, .name = "Host"};
    assert(CALL(BEGIN, &begin, sizeof begin) == FX_OK);
    const PortThemeEnd end = {.transaction = a.value[0]};
    note.step[0] = 0; assert(CALL(NOTE, &note, sizeof note) == FX_OK && query().abi == 1);     /* nor the transaction */
    const PortThemeColours c = {.transaction = end.transaction, .count = 1, .colour = {{1, 0x12345678}}};
    assert(CALL(COLOURS, &c, 24) == FX_OK && fx_z502_theme_colour(1) == first);
    assert(CALL(COMMIT, &end, sizeof end) == FX_OK && !a.value[0]);
    assert(query().key == 42 && fx_z502_theme_colour(1) == 0x12345678);
    uint64_t palette = ptr[FX_THEME_COLOURS];
    ptr[FX_THEME_COLOURS] = 0;
    assert(fx_z502_theme_colour(1) == first);
    ptr[FX_THEME_COLOURS] = palette;
    assert(CALL(BEGIN, &begin, sizeof begin) == FX_OK);
    assert(invoke(FX_RESOURCE_PANIC, 7, 0, NULL, 0) == FX_OK);
    for (unsigned i = 0; i < 5; ++i) assert(ptr[i] == fx_theme_stock(i));
    assert(fx_z502_theme_colour(1) == first && CALL(QUERY, NULL, 0) == FX_STALE);
    assert(invoke(FX_RESOURCE_ATTACH, 8, 0, NULL, 0) == FX_OK);
    for (unsigned i = 0; i < 4; ++i) fx_theme_before_icon();
    assert(invoke(FX_RESOURCE_CALL, 8, PORT_THEME_QUERY, NULL, 0) == FX_OK);
    assert(invoke(FX_RESOURCE_DETACH, 8, 0, NULL, 0) == FX_OK);
    repaint_marks();
    free(rom);
    puts("PASS: slot 9, stock tables, routes, palette fallback, competing owner, panic and detach");
    return 0;
}
