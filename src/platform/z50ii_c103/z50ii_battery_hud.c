/* Z50II C1.03 native PNG battery-capsule HUD replacement (zero .data).
 * Hooks Nikon's PNG icon lookup (0x40337070 at 0x40326970/0x403343e0) and the
 * 4 main HUD battery draw sites (0x4041f6c4) so the capsule inherits native
 * DISP layouts, portrait rotation, alpha blending, and light/dark/warm themes.
 * Toggling battery.wlm Off restores Nikon's stock 3-bar icon immediately. */
#include "z50ii_battery_hud.h"
#include "core/power_status.h"
#include "firmware.h"
#include <stdatomic.h>
#include <stddef.h>

enum {
    BATT_W = 60u,
    BATT_H = 32u,
    RAW_BYTES = BATT_H * (1u + BATT_W),       /* 1952 */
    ZLIB_BYTES = 2u + 5u + RAW_BYTES + 4u,    /* 1963 */
    PNG_BYTES = 8u + 25u + 12u + ZLIB_BYTES + 12u, /* 2020 */
    KEY_UNKNOWN = 0x100u,
    KEY_EXT = 0x101u,
    LOW_PCT = 20u,
    LOW_MV = 6500u,
    COLOR_RED = 0x3eu,
    ICON_FG_A = 0x1951u,
    ICON_FG_B = 0x1955u,
    MAX_CLIENTS = 8u,
};

#if defined(__aarch64__) && defined(FX_FREESTANDING)
extern int fx_z63_port_master_on(void);
extern FxResult fx_port_task_delay_ticks(uint32_t ticks);
static void batt_delay_tick(void) { (void)fx_port_task_delay_ticks(1u); }
static void stock_lookup(int32_t *id_ptr, void *out) {
    ((void (*)(int32_t *, void *))(uintptr_t)Z502_BATT_ICON_LOOKUP_FN)(id_ptr, out);
}
static void stock_hud_draw(uint32_t v, uint32_t item, uint32_t icon, uint32_t col) {
    ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t))(uintptr_t)Z502_BATT_HUD_DRAW_FN)(v, item, icon, col);
}
#else
extern int fx_test_batt_master_on(void);
extern void fx_test_stock_lookup(int32_t *id_ptr, void *out);
extern void fx_test_stock_hud_draw(uint32_t v, uint32_t item, uint32_t icon, uint32_t col);
static void batt_delay_tick(void) {}
static int fx_z63_port_master_on(void) { return fx_test_batt_master_on(); }
static void stock_lookup(int32_t *id_ptr, void *out) { fx_test_stock_lookup(id_ptr, out); }
static void stock_hud_draw(uint32_t v, uint32_t item, uint32_t icon, uint32_t col) {
    fx_test_stock_hud_draw(v, item, icon, col);
}
#endif

/* 5x7 glyphs: 0..9, '%', '-', 'E', 'X', 'T'. */
static const uint8_t k_font[15][7] = {
    {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e}, /* 0 */
    {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e}, /* 1 */
    {0x0e, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1f}, /* 2 */
    {0x1f, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0e}, /* 3 */
    {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02}, /* 4 */
    {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e}, /* 5 */
    {0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e}, /* 6 */
    {0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, /* 7 */
    {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e}, /* 8 */
    {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c}, /* 9 */
    {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}, /* % */
    {0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00}, /* - */
    {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f}, /* E */
    {0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11}, /* X */
    {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, /* T */
};

/* Zero-initialized .bss only (strictly 0 bytes .data). */
static _Atomic uint32_t g_client_lock;
static uint64_t g_clients[MAX_CLIENTS];
static _Atomic uint32_t g_enabled, g_fg_idx, g_fg_ready, g_bg_ready, g_lock;
static _Atomic uint32_t g_icon_parity, g_low_active;
static _Alignas(16) uint8_t g_fg_png[2][PNG_BYTES];
static _Alignas(16) uint8_t g_bg_png[PNG_BYTES];
static uint32_t g_ema_mv_q8, g_disp_pct, g_below_cnt, g_above_cnt;
static uint32_t g_seeded, g_last_key;

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= buf[i];
        for (uint32_t b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
    }
    return crc;
}

static uint32_t adler32_calc(const uint8_t *buf, uint32_t len) {
    uint32_t s1 = 1u, s2 = 0u;
    for (uint32_t i = 0u; i < len; ++i) {
        s1 = (s1 + buf[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

static uint8_t bg_pixel(uint32_t x, uint32_t y) {
    if (x <= 7u && y >= 8u && y <= 23u) {
        const int c = (x == 0u && (y == 8u || y == 23u));
        return c ? 0u : 220u;
    }
    if (x >= 4u && x <= 59u && y >= 2u && y <= 29u) {
        const uint32_t dx = x < 7u ? 7u - x : (x > 56u ? x - 56u : 0u);
        const uint32_t dy = y < 5u ? 5u - y : (y > 26u ? y - 26u : 0u);
        if (dx * dx + dy * dy > 10u) return 0u;
        if (x >= 8u && x <= 55u && y >= 6u && y <= 25u) return 160u;
        return 220u;
    }
    return 0u;
}

static uint8_t fg_border_pixel(uint32_t x, uint32_t y) {
    if (x >= 2u && x <= 5u && y >= 10u && y <= 21u)
        return (x == 2u && (y == 10u || y == 21u)) ? 140u : 255u;
    if (x < 6u || x > 57u || y < 4u || y > 27u) return 0u;
    if (x >= 8u && x <= 55u && y >= 6u && y <= 25u) return 0u;
    if ((x == 6u || x == 57u) && (y == 4u || y == 27u)) return 0u;
    if ((x == 7u || x == 56u) && (y == 4u || y == 27u)) return 160u;
    if ((x == 6u || x == 57u) && (y == 5u || y == 26u)) return 160u;
    return 255u;
}

static uint32_t format_label(uint32_t key, uint8_t glyphs[4], uint8_t widths[4]) {
    uint32_t n = 0u;
    if (key == KEY_EXT) {
        glyphs[0] = 12u; glyphs[1] = 13u; glyphs[2] = 14u; n = 3u;
    } else if (key == KEY_UNKNOWN) {
        glyphs[0] = 11u; glyphs[1] = 11u; glyphs[2] = 10u; n = 3u;
    } else if (key >= 100u) {
        glyphs[0] = 1u; glyphs[1] = 0u; glyphs[2] = 0u; glyphs[3] = 10u; n = 4u;
    } else if (key >= 10u) {
        glyphs[0] = (uint8_t)(key / 10u); glyphs[1] = (uint8_t)(key % 10u); glyphs[2] = 10u; n = 3u;
    } else {
        glyphs[0] = (uint8_t)key; glyphs[1] = 10u; n = 2u;
    }
    for (uint32_t i = 0u; i < n; ++i)
        widths[i] = (n == 4u && i == 0u) ? 6u : 10u;
    return n;
}

static void draw_glyphs_row(uint8_t *row, uint32_t y, const uint8_t g[4], const uint8_t w[4], uint32_t n) {
    if (y < 9u || y > 22u) return;
    uint32_t total = (n ? (n - 1u) * 2u : 0u);
    for (uint32_t i = 0u; i < n; ++i) total += w[i];
    uint32_t cx = 8u + (48u - total) / 2u;
    const uint32_t gr = (y - 9u) >> 1;
    for (uint32_t i = 0u; i < n; ++i) {
        const uint8_t bits = k_font[g[i]][gr];
        const uint32_t start_col = (w[i] == 6u) ? 1u : 0u;
        const uint32_t cols = (w[i] == 6u) ? 3u : 5u;
        for (uint32_t c = 0u; c < cols; ++c) {
            if (bits & (0x10u >> (start_col + c))) {
                const uint32_t px = cx + c * 2u;
                if (px + 1u < BATT_W) { row[px] = 255u; row[px + 1u] = 255u; }
            }
        }
        cx += w[i] + 2u;
    }
}

static void encode_png(uint8_t out[PNG_BYTES], int bg, uint32_t key) {
    static const uint8_t k_sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    static const uint8_t k_iend[12] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};
    uint8_t g[4] = {0}, w[4] = {0};
    const uint32_t n = bg ? 0u : format_label(key, g, w);
    uint32_t p = 0u;
    for (uint32_t i = 0u; i < 8u; ++i) out[p++] = k_sig[i];
    put_be32(out + p, 13u); p += 4u;
    out[p++] = 'I'; out[p++] = 'H'; out[p++] = 'D'; out[p++] = 'R';
    put_be32(out + p, BATT_W); put_be32(out + p + 4u, BATT_H); p += 8u;
    out[p++] = 8u; out[p++] = 0u; out[p++] = 0u; out[p++] = 0u; out[p++] = 0u;
    put_be32(out + p, ~crc32_update(0xffffffffu, out + 12u, 17u)); p += 4u;
    put_be32(out + p, ZLIB_BYTES); p += 4u;
    const uint32_t idat_tag = p;
    out[p++] = 'I'; out[p++] = 'D'; out[p++] = 'A'; out[p++] = 'T';
    out[p++] = 0x78u; out[p++] = 0x01u;
    out[p++] = 0x01u;
    out[p++] = (uint8_t)((uint32_t)RAW_BYTES & 0xffu); out[p++] = (uint8_t)((uint32_t)RAW_BYTES >> 8);
    out[p++] = (uint8_t)((~(uint32_t)RAW_BYTES) & 0xffu); out[p++] = (uint8_t)(((~(uint32_t)RAW_BYTES) >> 8) & 0xffu);
    const uint32_t raw_start = p;
    for (uint32_t y = 0u; y < BATT_H; ++y) {
        out[p++] = 0u;
        uint8_t *row = out + p;
        for (uint32_t x = 0u; x < BATT_W; ++x)
            row[x] = bg ? bg_pixel(x, y) : fg_border_pixel(x, y);
        if (!bg) draw_glyphs_row(row, y, g, w, n);
        p += BATT_W;
    }
    put_be32(out + p, adler32_calc(out + raw_start, RAW_BYTES)); p += 4u;
    put_be32(out + p, ~crc32_update(0xffffffffu, out + idat_tag, 4u + ZLIB_BYTES)); p += 4u;
    for (uint32_t i = 0u; i < 12u; ++i) out[p++] = k_iend[i];
}

uint32_t fx_z502_batt_pct_from_mv(uint32_t mv) {
    static const uint16_t k_lut[11] = {
        6020u, 6800u, 7080u, 7160u, 7230u, 7300u, 7360u, 7530u, 7710u, 7900u, 8150u,
    };
    if (mv <= k_lut[0]) return 0u;
    if (mv >= k_lut[10]) return 100u;
    for (uint32_t i = 0u; i < 10u; ++i) {
        if (mv < k_lut[i + 1u]) {
            const uint32_t span = (uint32_t)(k_lut[i + 1u] - k_lut[i]);
            return i * 10u + ((mv - k_lut[i]) * 10u + (span >> 1)) / span;
        }
    }
    return 100u;
}

static uint32_t read_live_mv(void) {
    const volatile uint8_t *p = fw_view(Z502_BATT_MV_ADDR, 4u);
    return p ? *(const volatile uint32_t *)(const volatile void *)p : 0u;
}

static uint32_t smooth_sample(uint32_t mv) {
    if (!g_seeded) {
        g_disp_pct = fx_z502_batt_pct_from_mv(mv);
        g_ema_mv_q8 = mv << 8;
        g_below_cnt = g_above_cnt = 0u;
        g_seeded = 1u;
        return g_disp_pct;
    }
    const uint32_t prev = g_ema_mv_q8 >> 8;
    const uint32_t diff = mv >= prev ? mv - prev : prev - mv;
    if (diff > 400u) {
        g_disp_pct = fx_z502_batt_pct_from_mv(mv);
        g_ema_mv_q8 = mv << 8;
        g_below_cnt = g_above_cnt = 0u;
        return g_disp_pct;
    }
    int32_t ema = (int32_t)g_ema_mv_q8;
    ema += ((int32_t)(mv << 8) - ema) >> 5;
    g_ema_mv_q8 = (uint32_t)ema;
    const uint32_t pct = fx_z502_batt_pct_from_mv(g_ema_mv_q8 >> 8);
    if (mv < LOW_MV) {
        if (pct < g_disp_pct) g_disp_pct = pct;
        g_below_cnt = g_above_cnt = 0u;
    } else if (pct < g_disp_pct) {
        g_above_cnt = 0u;
        if (++g_below_cnt >= 6u) { g_below_cnt = 0u; --g_disp_pct; }
    } else if (pct > g_disp_pct) {
        g_below_cnt = 0u;
        if (++g_above_cnt >= 32u && (pct - g_disp_pct) >= 8u) { g_above_cnt = 0u; g_disp_pct = pct; }
    } else {
        g_below_cnt = g_above_cnt = 0u;
    }
    return g_disp_pct;
}

static void refresh_assets(void) {
    if (atomic_exchange_explicit(&g_lock, 1u, memory_order_acquire)) return;
    if (!atomic_load_explicit(&g_bg_ready, memory_order_acquire)) {
        encode_png(g_bg_png, 1, 0u);
        atomic_store_explicit(&g_bg_ready, 1u, memory_order_release);
    }
    PowerReading pr;
    power_status_read(&pr);
    const uint32_t mv = read_live_mv();
    uint32_t key = KEY_UNKNOWN, low = 0u;
    if (pr.source == PORT_POWER_EXTERNAL) {
        key = KEY_EXT;
    } else if (pr.source == PORT_POWER_BATTERY && pr.exhausted) {
        key = 0u;
        low = 1u;
    } else if (mv > 0u && mv <= 9999u) {
        key = smooth_sample(mv);
        low = (mv < LOW_MV || key <= LOW_PCT) ? 1u : 0u;
    }
    if (!atomic_load_explicit(&g_fg_ready, memory_order_acquire) || key != g_last_key) {
        const uint32_t next = atomic_load_explicit(&g_fg_idx, memory_order_relaxed) ^ 1u;
        encode_png(g_fg_png[next], 0, key);
        atomic_store_explicit(&g_fg_idx, next, memory_order_release);
        atomic_store_explicit(&g_fg_ready, 1u, memory_order_release);
        g_last_key = key;
        const uint32_t parity = atomic_load_explicit(&g_icon_parity, memory_order_relaxed) ^ 1u;
        atomic_store_explicit(&g_icon_parity, parity, memory_order_release);
    }
    atomic_store_explicit(&g_low_active, low, memory_order_release);
    atomic_store_explicit(&g_lock, 0u, memory_order_release);
}

static int is_fg_batt_id(int32_t id) {
    return id == 0x096e || id == 0x1951 || id == 0x1953 || id == 0x1955;
}
static int is_bg_batt_id(int32_t id) {
    return id == 0x096f || id == 0x1952 || id == 0x1954 || id == 0x1956;
}
static int hud_active(void) {
    return fx_z63_port_master_on() && atomic_load_explicit(&g_enabled, memory_order_acquire);
}

void fx_z502_batt_icon_lookup(int32_t *id_ptr, void *out) {
    if (hud_active() && id_ptr && out) {
        const int32_t id = *id_ptr;
        const uint8_t *png = 0;
        if (is_fg_batt_id(id) && atomic_load_explicit(&g_fg_ready, memory_order_acquire))
            png = g_fg_png[atomic_load_explicit(&g_fg_idx, memory_order_acquire) & 1u];
        else if (is_bg_batt_id(id) && atomic_load_explicit(&g_bg_ready, memory_order_acquire))
            png = g_bg_png;
        if (png) {
            uint8_t *dst = (uint8_t *)out;
            *(uint16_t *)dst = 0x0100u;
            *(uint32_t *)(dst + 4u) = PNG_BYTES;
            *(uint64_t *)(dst + 16u) = (uint64_t)(uintptr_t)png;
            *id_ptr = -1;
            return;
        }
    }
    stock_lookup(id_ptr, out);
}

void fx_z502_batt_hud_icon_draw(uint32_t view_id, uint32_t item_idx,
                                uint32_t icon_id, uint32_t color) {
    if (!hud_active()) { stock_hud_draw(view_id, item_idx, icon_id, color); return; }
    refresh_assets();
    const uint32_t draw_icon = atomic_load_explicit(&g_icon_parity, memory_order_acquire) ? ICON_FG_B : ICON_FG_A;
    const uint32_t draw_col = atomic_load_explicit(&g_low_active, memory_order_acquire) ? COLOR_RED : color;
    stock_hud_draw(view_id, item_idx, draw_icon, draw_col);
}

static int client_lock(void) {
    for (uint32_t waited = 0u; waited < 200u; ++waited) {
        if (!atomic_exchange_explicit(&g_client_lock, 1u, memory_order_acquire)) return 1;
        batt_delay_tick();
    }
    return 0;
}
static void client_unlock(void) {
    atomic_store_explicit(&g_client_lock, 0u, memory_order_release);
}
static void reset_smooth_locked(void) {
    g_ema_mv_q8 = g_disp_pct = g_below_cnt = g_above_cnt = 0u;
    g_seeded = g_last_key = 0u;
}

void fx_z502_battery_hud_on_read(uint64_t token) {
    if (!token || !client_lock()) return;
    uint32_t free_idx = MAX_CLIENTS;
    int found = 0;
    for (uint32_t i = 0u; i < MAX_CLIENTS; ++i) {
        if (g_clients[i] == token) { found = 1; break; }
        if (!g_clients[i] && free_idx == MAX_CLIENTS) free_idx = i;
    }
    if (!found && free_idx < MAX_CLIENTS) g_clients[free_idx] = token;
    const uint32_t was_enabled = atomic_exchange_explicit(&g_enabled, 1u, memory_order_acq_rel);
    client_unlock();
    if (!was_enabled) refresh_assets();
}

void fx_z502_battery_hud_on_detach(uint64_t token) {
    if (!token || !client_lock()) return;
    uint32_t active = 0u;
    for (uint32_t i = 0u; i < MAX_CLIENTS; ++i) {
        if (g_clients[i] == token) g_clients[i] = 0u;
        else if (g_clients[i]) ++active;
    }
    if (!active) {
        atomic_store_explicit(&g_enabled, 0u, memory_order_release);
        reset_smooth_locked();
    }
    client_unlock();
}

void fx_z502_battery_hud_stop(void) {
    atomic_store_explicit(&g_enabled, 0u, memory_order_release);
    if (!client_lock()) return;
    for (uint32_t i = 0u; i < MAX_CLIENTS; ++i) g_clients[i] = 0u;
    reset_smooth_locked();
    client_unlock();
}

#ifndef FX_FREESTANDING
const uint8_t *fx_z502_batt_test_png(int bg, uint32_t *bytes_out) {
    if (bytes_out) *bytes_out = PNG_BYTES;
    return bg ? g_bg_png : g_fg_png[atomic_load_explicit(&g_fg_idx, memory_order_acquire) & 1u];
}
void fx_z502_batt_test_reset(void) {
    atomic_store_explicit(&g_client_lock, 0u, memory_order_release);
    for (uint32_t i = 0u; i < MAX_CLIENTS; ++i) g_clients[i] = 0u;
    atomic_store_explicit(&g_enabled, 0u, memory_order_release);
    atomic_store_explicit(&g_fg_idx, 0u, memory_order_release);
    atomic_store_explicit(&g_fg_ready, 0u, memory_order_release);
    atomic_store_explicit(&g_bg_ready, 0u, memory_order_release);
    atomic_store_explicit(&g_lock, 0u, memory_order_release);
    atomic_store_explicit(&g_icon_parity, 0u, memory_order_release);
    atomic_store_explicit(&g_low_active, 0u, memory_order_release);
    g_ema_mv_q8 = g_disp_pct = g_below_cnt = g_above_cnt = 0u;
    g_seeded = g_last_key = 0u;
}
#endif
