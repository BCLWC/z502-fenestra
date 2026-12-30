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
SVC(z502_af_models); SVC(z502_rec_beep); SVC(z63_display_scene); SVC(z502_imenu_row); SVC(z502_gyro); SVC(z502_shutter_count); SVC(z502_iso_double);
void fx_z63_grid_tick(void) {}
void fx_z502_wav_shutter_tick(void) {}
void fx_lut_live_tick(void) {}
void fx_z502_h265_tick(void) {}
void fx_z502_raw_precapture_tick(void) {}
void fx_z502_af_models_tick(void) {}
void fx_z502_rec_beep_tick(void) {}
void fx_z502_imenu_row_tick(void) {}
void fx_z502_gyro_tick(void) {}
void fx_z63_display_scene_stop_all(void) {}
int fx_z63_port_master_on(void) { return 1; }
uint32_t fx_z502_theme_colour(uint32_t number);
static uint32_t photo_ms;
uint32_t fx_z502_photo_ms(void) { return photo_ms; }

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
    free(rom);
    puts("PASS: slot 9, stock tables, routes, palette fallback, competing owner, panic and detach");
    return 0;
}
