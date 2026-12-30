/* Real camera.ui.theme v1 core, synthetic Z50II-sized resources, no firmware required.
 * This exercises the service contract. Machine code and dispatch have separate tests. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui_theme.h"

typedef uint8_t u8;
typedef uint32_t u32;
#include "theme_png.h"

enum {
    WIDTH = 720, HEIGHT = 480, N_ICONS = 6677, N_COLOURS = 555, N_GRADIENTS = 48, N_FONTS = 24,
    SCREEN = 1024, PLACE = 2048, RECORD = 68, MAGIC = 0x01666968, ALL = 31
};
typedef struct { u32 flags, bytes; uint64_t reserved, png; } Icon;
const FxThemeCamera fx_theme_camera = {
    N_ICONS, N_COLOURS, N_GRADIENTS, N_FONTS, sizeof(Icon),
    RECORD, 24, MAGIC, 4u << 20, 20, WIDTH, HEIGHT
};

static FxPlatformOwner owner;
static FxServiceReply reply;
static Icon icons[N_ICONS];
static u32 palette[N_COLOURS], gradients[N_GRADIENTS], sizes[N_FONTS];
static uint64_t fonts[N_FONTS], stock[5], current[5], place = SCREEN;
static u32 original_font[16] = { MAGIC }, alternate[16] = { MAGIC, 23 }, custom_font[16] = { MAGIC, 42 };
static u8 records[2 * RECORD] = {1}, pixel[WIDTH * HEIGHT * 3], chunk[65536];
static u8 old_icon[100], new_icon[100];
static u32 sums[5], parts = ALL, cached, locked, flushed, blocks, denied;
static size_t live_bytes, peak_bytes, budget_limit;
#ifdef FX_Z502_UI_THEME
static int on_draw_revert, draw_reverted;
#endif
static u32 plots, area, wipe, crc_tab[256];

static uint64_t addr(const void *p) { return (uintptr_t)p; }
static void *ptr(uint64_t a) { return (void *)(uintptr_t)a; }
static u32 crc(const void *p, u32 n) { return tp_crc(crc_tab, p, n); }

static void initialize(void) {
    for (u32 i = 0; i < 256; ++i) {
        u32 v = i;
        for (u32 k = 0; k < 8; ++k) v = v & 1u ? (v >> 1) ^ 0xedb88320u : v >> 1;
        crc_tab[i] = v;
    }
    assert(crc("123456789", 9) == 0xcbf43926u);
    for (u32 i = 0; i < sizeof pixel; ++i) pixel[i] = (u8)(i * 73u + i / 37u + 19u);
    u32 n = tp_make(crc_tab, old_icon, pixel, WIDTH, 0, 0, 1, 1);
    assert(tp_make(crc_tab, new_icon, pixel, WIDTH, 3, 1, 1, 1) == n);
    icons[1] = (Icon){0, n, 0, addr(old_icon)};
    for (u32 i = 0; i < N_FONTS; ++i) {
        fonts[i] = addr(i == 2 ? alternate : original_font);
        sizes[i] = sizeof original_font;
    }
    stock[FX_THEME_ICONS] = addr(icons);
    stock[FX_THEME_COLOURS] = addr(palette);
    stock[FX_THEME_GRADIENTS] = addr(gradients);
    stock[FX_THEME_FONTS] = addr(fonts);
    stock[FX_THEME_FONT_SIZES] = addr(sizes);
    memcpy(current, stock, sizeof stock);
    sums[FX_THEME_ICONS] = crc(icons, sizeof icons);
    sums[FX_THEME_COLOURS] = crc(palette, sizeof palette);
    sums[FX_THEME_GRADIENTS] = crc(gradients, sizeof gradients);
    u8 combined[sizeof fonts + sizeof sizes];
    memcpy(combined, fonts, sizeof fonts);
    memcpy(combined + sizeof fonts, sizes, sizeof sizes);
    sums[FX_THEME_FONTS] = crc(combined, sizeof combined);
}

uint64_t fx_theme_stock(u32 table) { return stock[table]; }
u32 fx_theme_stock_crc(u32 table) { return sums[table]; }
uint64_t fx_theme_now(u32 table) { return current[table]; }
void fx_theme_use(u32 table, uint64_t at) { current[table] = at; }
int fx_theme_colours_usual(void) { return 1; }
u32 fx_theme_parts(void) { return parts; }
const volatile u8 *fx_theme_memory(uint64_t at, uint64_t bytes) {
    if (at == SCREEN) return bytes <= sizeof records ? records : NULL;
    return ptr(at);
}
const volatile u8 *fx_theme_icon_stock(u32 i, u32 *mask) {
    *mask = 0;
    return ptr(icons[i].png);
}
void fx_theme_icon_entry(void *table, u32 i, const u8 *png, u32 n) {
    ((Icon *)table)[i] = (Icon){0, n, 0, addr(png)};
}
u32 fx_theme_screen_of(u32 p, u32 *n) { *n = 1; return p == PLACE ? SCREEN : 0; }
int fx_theme_screen_known(u32 s, u32 n) { return s == SCREEN && n == 1; }
uint64_t fx_theme_place_now(u32 p) { assert(p == PLACE); return place; }
void fx_theme_place_use(u32 p, uint64_t a) { assert(p == PLACE); place = a; }
static u32 changes_told;
void fx_theme_changed(void) { ++changes_told; }
u32 fx_theme_fonts_cached(void) { return cached; }
int fx_theme_font_cached(u32 slot, uint64_t f) { (void)slot; (void)f; return 0; }
u32 fx_theme_photo_ms(void) { return 0; }
void fx_theme_note(const PortThemeNote *n) { (void)n; }
void *fx_theme_alloc(u32 bytes) {
    if (denied || (budget_limit && live_bytes + bytes > budget_limit)) return NULL;
    u8 *raw = malloc((size_t)bytes + 16u);
    assert(raw);
    memcpy(raw, &bytes, sizeof bytes);
    ++blocks;
    live_bytes += bytes;
    if (live_bytes > peak_bytes) peak_bytes = live_bytes;
    return raw + 16u;
}
void fx_theme_free(void *p) {
    assert(p && blocks);
    u8 *raw = (u8 *)p - 16u;
    u32 bytes = 0u;
    memcpy(&bytes, raw, sizeof bytes);
    assert(live_bytes >= bytes);
    live_bytes -= bytes;
    --blocks;
    free(raw);
}
void fx_theme_icon_lock(void) { assert(!locked); locked = 1; }
void fx_theme_icon_unlock(void) { assert(locked); locked = 0; }
void fx_theme_icon_flush(void) { assert(locked); ++flushed; }
FxResult fx_platform_module_transfer(FxPlatformOwner *o, uint64_t a, void *dest, u32 n, u32 write) {
    assert(o == &owner && !write);
    if (a < addr(chunk) || a - addr(chunk) > sizeof chunk || n > sizeof chunk - (size_t)(a - addr(chunk))) return FX_BOUNDS;
    memcpy(dest, chunk + (a - addr(chunk)), n);
    return FX_OK;
}

/* Each stripe contains a single uncompressed deflate block. Compare every row
 * with the original RGB buffer, including clipped redraws and the stock wipe. */
static u32 be(const u8 *p) {
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}
static FxResult request(u32 op, const void *data, u32 bytes);
void fx_theme_draw_png(const u8 *png, u32 n, u32 x, u32 y, u32 w, u32 h) {
    assert(w && h && x + w <= WIDTH && y + h <= HEIGHT);
    assert(n == 68u + h * (1u + w * 3u));
    assert(!memcmp(png + 1, "PNG", 3) && be(png + 16) == w && be(png + 20) == h);
    assert(be(png + 29) == crc(png + 12, 17));
    assert(be(png + n - 16u) == crc(png + 37, n - 53u));
#ifdef FX_Z502_UI_THEME
    if (on_draw_revert) {
        on_draw_revert = 0;
        draw_reverted = 1;
        assert(request(PORT_THEME_REVERT, NULL, 0) == FX_OK);
        assert(blocks >= 1u); /* picture.busy must protect Look during draw */
    }
#endif
    for (u32 r = 0; r < h; ++r) {
        const u8 *row = png + 48u + r * (1u + w * 3u);
        assert(*row == 0);
        if (wipe) {
            for (u32 i = 1; i <= w * 3u; ++i) assert(!row[i]);
        } else {
#ifdef FX_Z502_UI_THEME
            const u8 *src = pixel + 3u * ((y + r) * WIDTH + x);
            for (u32 i = 0; i < w; ++i) {
                const u8 pr = src[3u * i], pg = src[3u * i + 1u], pb = src[3u * i + 2u];
                const uint16_t c565 = (uint16_t)(((pr & 0xf8u) << 8) | ((pg & 0xfcu) << 3) | (pb >> 3));
                const u8 er = (u8)(((c565 >> 8) & 0xf8u) | ((c565 >> 13) & 0x07u));
                const u8 eg = (u8)(((c565 >> 3) & 0xfcu) | ((c565 >> 9) & 0x03u));
                const u8 eb = (u8)(((c565 << 3) & 0xf8u) | ((c565 >> 2) & 0x07u));
                assert(row[1u + 3u * i] == er && row[2u + 3u * i] == eg && row[3u + 3u * i] == eb);
            }
#else
            assert(!memcmp(row + 1, pixel + 3u * ((y + r) * WIDTH + x), 3u * w));
#endif
        }
    }
    ++plots;
    area += w * h;
}

static FxResult request(u32 op, const void *data, u32 bytes) {
    FxServiceRequest q = {0};
    assert(bytes <= sizeof q.data);
    q.bytes = bytes;
    if (bytes) memcpy(q.data, data, bytes);
    memset(&reply, 0, sizeof reply);
    FxResult result = fx_theme_call(&owner, op, &q, &reply);
    memset(chunk, 0xaa, sizeof chunk); /* the service must already own its copy */
    return result;
}
#define SEND(op, m) request(PORT_THEME_##op, &(m), sizeof(m))
static PortThemeInfo query(void) {
    PortThemeInfo info;
    assert(request(PORT_THEME_QUERY, NULL, 0) == FX_OK && reply.bytes == sizeof info);
    memcpy(&info, reply.data, sizeof info);
    assert(info.abi == 1 && info.bytes == sizeof info && info.parts == parts);
    assert(info.picture_width == WIDTH && info.picture_height == HEIGHT && info.piece_max == sizeof chunk);
    assert(info.icons == N_ICONS && info.colours == N_COLOURS && info.fonts == N_FONTS);
    return info;
}
static PortThemePiece piece(const void *p, u32 n) {
    assert(n <= sizeof chunk);
    memcpy(chunk, p, n);
    return (PortThemePiece){addr(chunk), n, 0};
}
static uint64_t begin(u32 bytes) {
    PortThemeBegin b = {.key = 7, .data_bytes = bytes, .icons = bytes > sizeof pixel, .name = "Host"};
    assert(SEND(BEGIN, b) == FX_OK && reply.value[0]);
    return reply.value[0];
}
static void upload_background(uint64_t tx, int corrupt) {
    PortThemeBackground b = {.transaction = tx, .part = PORT_THEME_PICTURE_PIXELS,
        .bytes = sizeof pixel, .crc = crc(pixel, sizeof pixel) ^ (u32)corrupt, .tab_colour = 2};
    assert(SEND(BACKGROUND, b) == FX_OK && reply.value[0] == sizeof pixel);
    for (u32 off = 0; off < sizeof pixel;) {
        u32 n = (u32)sizeof pixel - off;
        if (n > sizeof chunk) n = sizeof chunk;
        PortThemeData d = {tx, piece(pixel + off, n)};
        off += n;
        FxResult rc = SEND(DATA, d);
        if (corrupt && off == sizeof pixel) {
            assert(rc == FX_INTEGRITY && reply.value[1] == PORT_THEME_WHY_CHECKSUM);
            return;
        }
        assert(rc == FX_OK && reply.value[0] == sizeof pixel - off);
    }
}
static void stock_visible(void) {
    PortThemeInfo info = query();
    assert(info.look == PORT_THEME_LOOK_STOCK && !info.key);
    assert(!memcmp(current, stock, sizeof stock) && place == SCREEN);
}
static void test_full_theme(void) {
    uint64_t tx = begin(sizeof pixel + 80u);
    PortThemeColours c = {.transaction = tx, .count = 2,
        .colour = {{1, 0x12345678}, {PORT_THEME_GRADIENT + 47, 0x87654321}}};
    assert(request(PORT_THEME_COLOURS, &c, 32) == FX_OK);
    PortThemeIcon icon = {.transaction = tx, .first = piece(new_icon, 33), .icon = 1,
        .bytes = icons[1].bytes, .crc = crc(new_icon, icons[1].bytes)};
    assert(SEND(ICON, icon) == FX_OK && reply.value[0] == icon.bytes - 33u);
    PortThemeData rest = {tx, piece(new_icon + 33, icon.bytes - 33u)};
    assert(SEND(DATA, rest) == FX_OK && !reply.value[0]);
    PortThemeFonts f = {.transaction = tx, .count = 2,
        .font = {{1, PORT_THEME_FONT_CAMERA + 2, 0, 0},
                 {3, 0, sizeof custom_font, crc(custom_font, sizeof custom_font)}}};
    assert(request(PORT_THEME_FONTS, &f, 48) == FX_OK && reply.value[0] == 2);
    PortThemeFont font = {.transaction = tx, .entry = 1, .first = piece(custom_font, sizeof custom_font)};
    assert(SEND(FONT, font) == FX_OK && !reply.value[0]);
    PortThemeMove move = {.landscape = {1, 2, 3, 4}, .portrait = {-3, 5, 7, 9}};
    PortThemeLayout layout = {.transaction = tx, .first = piece(&move, sizeof move),
        .screen = SCREEN, .elements = 1, .crc = crc(records, sizeof records), .moves = 1,
        .place_count = 1, .place = {PLACE}};
    assert(SEND(LAYOUT, layout) == FX_OK);
    upload_background(tx, 0);
    stock_visible();
    PortThemeEnd end = {tx};
    assert(SEND(COMMIT, end) == FX_OK && !reply.value[0]);
    PortThemeInfo info = query();
    assert(info.look == PORT_THEME_LOOK_THEME && info.key == 7 && !strcmp(info.name, "Host"));
    assert(((u32 *)ptr(current[FX_THEME_COLOURS]))[1] == 0x12345678);
    assert(((u32 *)ptr(current[FX_THEME_GRADIENTS]))[47] == 0x87654321);
    Icon *active = ptr(current[FX_THEME_ICONS]);
    assert(!memcmp(ptr(active[1].png), new_icon, icon.bytes));
    const uint64_t *active_fonts = ptr(current[FX_THEME_FONTS]);
    assert(active_fonts[1] == fonts[2] && !memcmp(ptr(active_fonts[3]), custom_font, sizeof custom_font));
    assert(place != SCREEN && !memcmp((u8 *)ptr(place) + 24, move.landscape, 8));
    assert(!memcmp((u8 *)ptr(place) + 32, move.portrait, 8));
    assert(!memcmp((u8 *)ptr(place) + RECORD, records + RECORD, RECORD));

    fx_theme_before_icon(); fx_theme_before_icon(); fx_theme_before_icon();
    assert(!locked && flushed == 2);
    assert(fx_theme_picture_wanted() && !fx_theme_menu_shown());
    fx_theme_tab_column();
    assert(fx_theme_menu_shown() && fx_theme_tab_colour() == 2);
    assert(plots == 16 && area == WIDTH * HEIGHT);
    fx_theme_erased((int32_t[4]){-3, -2, 3, 4});
    fx_theme_erased((int32_t[4]){716, 478, 724, 509});
    fx_theme_erased((int32_t[4]){5, 2, 4, 6});
    assert(plots == 18 && area == WIDTH * HEIGHT + 20);
    fx_theme_erased((int32_t[4]){0, 0, WIDTH, HEIGHT});
    assert(!fx_theme_menu_shown());
}

static void test_refusals(void) {
    uint64_t previous[5], prior_place = place;
    memcpy(previous, current, sizeof current);
    PortThemeEnd end = {begin(0)};
    assert(SEND(ABORT, end) == FX_OK && SEND(COMMIT, end) == FX_STALE);
    end.transaction = begin(sizeof pixel);
    upload_background(end.transaction, 1);
    assert(SEND(COMMIT, end) == FX_STALE);
    PortThemeBackground b = {.transaction = begin(sizeof pixel), .part = PORT_THEME_PICTURE_PIXELS,
                              .bytes = sizeof pixel};
    assert(SEND(BACKGROUND, b) == FX_OK);
    end.transaction = b.transaction;
    assert(SEND(COMMIT, end) == FX_STATE);
    b.transaction = begin(sizeof pixel);
    b.first = (PortThemePiece){addr(pixel), 32, 0}; /* not in the module's staging buffer */
    assert(SEND(BACKGROUND, b) == FX_BOUNDS);
    PortThemeIcon icon = {.transaction = begin(80), .icon = 1, .mask = 1, .bytes = icons[1].bytes};
    icon.first = piece(new_icon, icon.bytes);
    assert(SEND(ICON, icon) == FX_INTEGRITY && reply.value[1] == PORT_THEME_WHY_ICON);
    PortThemeLayout l = {.transaction = begin(0), .screen = SCREEN, .elements = 1,
                         .moves = 1, .place_count = 1, .place = {PLACE}};
    assert(SEND(LAYOUT, l) == FX_INTEGRITY && reply.value[1] == PORT_THEME_WHY_SCREEN);
    PortThemeColours c = {.transaction = begin(0), .count = 1, .colour = {{N_COLOURS, 1}}};
    assert(request(PORT_THEME_COLOURS, &c, 24) == FX_ARGUMENT);
    denied = 1;
    PortThemeBegin no_room = {.key = 1};
    assert(SEND(BEGIN, no_room) == FX_BUDGET && reply.value[1] == PORT_THEME_WHY_MEMORY);
    denied = 0;
    assert(query().key == 7 && !memcmp(previous, current, sizeof current) && place == prior_place);
}

#ifdef FX_Z502_UI_THEME
static void test_z502_reclaim(void) {
    (void)tp_make_rgb565;
    assert(blocks == 0 && live_bytes == 0);
    /* 1. Wallpaper-only REVERT frees immediately without waiting for icon flushes. */
    u32 f0 = flushed, told = changes_told;
    PortThemeEnd end = {begin(sizeof pixel)};
    upload_background(end.transaction, 0);
    assert(SEND(COMMIT, end) == FX_OK && blocks == 1 && changes_told == told + 1u);
    assert(request(PORT_THEME_REVERT, NULL, 0) == FX_OK && changes_told == told + 2u);
    assert(blocks == 0 && live_bytes == 0 && flushed == f0);
    wipe = 1; area = plots = 0;
    fx_theme_tab_column();
    assert(area == WIDTH * HEIGHT && !fx_theme_picture_wanted());
    wipe = 0;

    /* 2. Wallpaper-only fx_theme_stop() frees immediately. */
    end.transaction = begin(sizeof pixel);
    upload_background(end.transaction, 0);
    assert(SEND(COMMIT, end) == FX_OK && blocks == 1);
    fx_theme_stop();
    assert(blocks == 0 && live_bytes == 0);

    /* 3. Re-entrant REVERT during tab_column and erased must not free Look mid-draw. */
    end.transaction = begin(sizeof pixel);
    upload_background(end.transaction, 0);
    assert(SEND(COMMIT, end) == FX_OK && blocks == 1);
    on_draw_revert = 1; draw_reverted = 0;
    fx_theme_tab_column();
    assert(draw_reverted && !on_draw_revert);
    assert(query().look == PORT_THEME_LOOK_STOCK && blocks == 0 && live_bytes == 0);

    end.transaction = begin(sizeof pixel);
    upload_background(end.transaction, 0);
    assert(SEND(COMMIT, end) == FX_OK && blocks == 1);
    fx_theme_tab_column();
    assert(fx_theme_menu_shown() && fx_theme_tab_colour() == 2u);
    on_draw_revert = 1; draw_reverted = 0;
    fx_theme_erased((int32_t[4]){0, 0, 16, 16});
    assert(draw_reverted && !on_draw_revert);
    assert(query().look == PORT_THEME_LOOK_STOCK && blocks == 0 && live_bytes == 0);

    /* 4. Palette + wallpaper dual-active switch under 900 KiB budget reclaims old wallpaper first. */
    peak_bytes = 0;
    budget_limit = 900u * 1024u;
    end.transaction = begin(sizeof pixel);
    PortThemeColours c = {.transaction = end.transaction, .count = 1, .colour = {{1, 0x11223344u}}};
    assert(request(PORT_THEME_COLOURS, &c, 24) == FX_OK);
    upload_background(end.transaction, 0);
    assert(SEND(COMMIT, end) == FX_OK && blocks == 2);
    size_t single_theme_bytes = live_bytes;

    end.transaction = begin(sizeof pixel); /* triggers fx_th_try_reclaim() under 900 KiB budget */
    c.transaction = end.transaction; c.colour[0].rgba = 0x55667788u;
    assert(request(PORT_THEME_COLOURS, &c, 24) == FX_OK);
    upload_background(end.transaction, 0);
    assert(SEND(COMMIT, end) == FX_OK && blocks == 3);
    assert(peak_bytes < budget_limit && live_bytes < single_theme_bytes + 4096u);
    for (int i = 0; i < 4; ++i) fx_theme_before_icon();
    assert(query().look == PORT_THEME_LOOK_THEME && blocks == 2);
    assert(request(PORT_THEME_REVERT, NULL, 0) == FX_OK);
    assert(blocks == 1 && live_bytes < 4096u);
    for (int i = 0; i < 4; ++i) fx_theme_before_icon();
    assert(query().look == PORT_THEME_LOOK_STOCK && blocks == 0 && live_bytes == 0);
    budget_limit = 0;

    /* 5. With icons too, the old picture goes at once; the icons wait until the camera has drawn one. */
    peak_bytes = 0;
    size_t first = 0, left = 0;
    for (int round = 0; round < 4; ++round) {
        end.transaction = begin(sizeof pixel + 80u);
        PortThemeIcon icon = {.transaction = end.transaction, .first = piece(new_icon, icons[1].bytes), .icon = 1,
            .bytes = icons[1].bytes, .crc = crc(new_icon, icons[1].bytes)};
        assert(SEND(ICON, icon) == FX_OK && !reply.value[0]);
        upload_background(end.transaction, 0);
        assert(SEND(COMMIT, end) == FX_OK && !reply.value[0]);
        area = 0;
        fx_theme_tab_column();                  /* compares every pixel */
        assert(area == WIDTH * HEIGHT);
        const size_t shown = live_bytes;
        if (round == 3) { on_draw_revert = 1; draw_reverted = 0; fx_theme_tab_column(); assert(draw_reverted); }
        else assert(request(PORT_THEME_REVERT, NULL, 0) == FX_OK);
        assert(query().look == PORT_THEME_LOOK_STOCK && live_bytes < shown - WIDTH * HEIGHT * 2u);
        assert(blocks == 2u * (u32)(round + 1));    /* look and icon table */
        if (!round) { first = shown; left = live_bytes; }
    }
    assert(peak_bytes == first + 3u * left);     /* never two pictures */
    /* an unfinished one, and one that finds no memory for its picture */
    begin(sizeof pixel + 80u);
    assert(request(PORT_THEME_REVERT, NULL, 0) == FX_OK && query().look == PORT_THEME_LOOK_STOCK && blocks == 8);
    budget_limit = live_bytes + 100000u;
    PortThemeBegin poor = {.key = 7, .data_bytes = sizeof pixel + 80u, .icons = 1, .name = "Host"};
    assert(SEND(BEGIN, poor) == FX_BUDGET && reply.value[1] == PORT_THEME_WHY_MEMORY && blocks == 8);
    budget_limit = 0;
    for (int i = 0; i < 20; ++i) fx_theme_before_icon();
    assert(query().look == PORT_THEME_LOOK_STOCK && blocks == 0 && live_bytes == 0);
}
#endif

int main(void) {
    initialize();
    ++sums[FX_THEME_FONTS];
    assert(query().why == PORT_THEME_WHY_TABLES);
    --sums[FX_THEME_FONTS];
    parts = 0;
    assert(query().why == PORT_THEME_WHY_CODE);
    parts = ALL;
    stock_visible();
    test_full_theme();
    void *kept_font = ptr(((uint64_t *)ptr(current[FX_THEME_FONTS]))[3]);
    void *kept_screen = ptr(place);
    test_refusals();
    assert(request(PORT_THEME_REVERT, NULL, 0) == FX_OK);
    stock_visible();
    wipe = 1; area = plots = 0;
    fx_theme_tab_column();
#ifdef FX_Z502_UI_THEME
    assert(plots == 300 && area == WIDTH * HEIGHT && !fx_theme_picture_wanted());
#else
    assert(plots == 36 && area == WIDTH * HEIGHT && !fx_theme_picture_wanted());
#endif
    fx_theme_before_icon(); fx_theme_before_icon();
    stock_visible();
    assert(blocks == 2); /* cached font and layout retained until power-off */

    cached = fx_theme_camera.font_room;
    PortThemeEnd end = {begin(sizeof pixel)};
    PortThemeFonts f = {.transaction = end.transaction, .count = 1,
                        .font = {{1, PORT_THEME_FONT_CAMERA, 0, 0}}};
    assert(request(PORT_THEME_FONTS, &f, 32) == FX_OK && !reply.value[0]);
    upload_background(end.transaction, 0);
    parts &= ~PORT_THEME_PART_BACKGROUND;
    assert(SEND(COMMIT, end) == FX_OK);
    assert(reply.value[0] == (PORT_THEME_LEFT_BACKGROUND | PORT_THEME_LEFT_FONTS_FULL));
    assert(!fx_theme_picture_wanted());
    parts = ALL;
    end.transaction = begin(0);
    fx_theme_stop();  /* owner exits with a committed look and an unfinished transaction */
    assert(SEND(COMMIT, end) == FX_STALE);
    fx_theme_before_icon(); fx_theme_before_icon();
    stock_visible();
#ifdef FX_Z502_UI_THEME
    assert(blocks == 2 && !locked);
#else
    assert(blocks == 3 && !locked); /* commit and stop each request two cache flushes */
#endif
    fx_theme_before_icon(); fx_theme_before_icon();
    stock_visible();
#ifdef FX_Z502_UI_THEME
    assert(blocks == 2 && !locked);
#else
    assert(blocks == 2 && !locked && flushed == 8);
#endif
    fx_theme_free(kept_screen); fx_theme_free(kept_font); /* end of simulated power cycle */
    assert(!blocks && !live_bytes);
#ifdef FX_Z502_UI_THEME
    test_z502_reclaim();
    puts("PASS: Z502 theme transactions, RGB565 stripes, busy guard, immediate reclaim, palette+wallpaper switch");
#else
    puts("PASS: theme transactions, RGB stripes, clipping, rejection, rollback and owner stop");
#endif
    return 0;
}
