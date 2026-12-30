#define _CRT_SECURE_NO_WARNINGS
#include "z50ii_battery_hud.h"
#include "core/power_status.h"
#include "ms_addrs.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t g_power_record[35];
static uint32_t g_live_mv;
static int g_master_on = 1;

static int g_stock_lookup_calls;
static int32_t g_last_lookup_id;
static int g_stock_draw_calls;
static uint32_t g_last_draw_view, g_last_draw_item, g_last_draw_icon, g_last_draw_color;

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (at == Z63_POWER_RECORD_ADDR && bytes <= sizeof(g_power_record))
        return (const volatile uint8_t *)g_power_record;
    if (at == Z502_BATT_MV_ADDR && bytes == 4u)
        return (const volatile uint8_t *)&g_live_mv;
    return 0;
}
uint64_t fx_test_ticks(void) { return 24000000u; }
int fx_test_batt_master_on(void) { return g_master_on; }
int fx_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }
void *fx_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }

void fx_test_stock_lookup(int32_t *id_ptr, void *out) {
    g_stock_lookup_calls++;
    g_last_lookup_id = id_ptr ? *id_ptr : -999;
    if (out) {
        *(uint16_t *)out = 0x0100u;
        *(uint32_t *)((uint8_t *)out + 4u) = 123u;
        *(uint64_t *)((uint8_t *)out + 16u) = UINT64_C(0xdeadbeef);
    }
}
void fx_test_stock_hud_draw(uint32_t v, uint32_t item, uint32_t icon, uint32_t col) {
    g_stock_draw_calls++;
    g_last_draw_view = v;
    g_last_draw_item = item;
    g_last_draw_icon = icon;
    g_last_draw_color = col;
}

static void write_file(const char *path, const uint8_t *buf, uint32_t len) {
    FILE *f = fopen(path, "wb");
    assert(f != 0);
    assert(fwrite(buf, 1, len, f) == len);
    assert(fclose(f) == 0);
}

int main(int argc, char **argv) {
    /* 1. Z50II EN-EL25a 11-point curve accuracy. */
    assert(fx_z502_batt_pct_from_mv(5800u) == 0u);
    assert(fx_z502_batt_pct_from_mv(6020u) == 0u);
    assert(fx_z502_batt_pct_from_mv(7300u) == 50u);
    assert(fx_z502_batt_pct_from_mv(7628u) == 75u);
    assert(fx_z502_batt_pct_from_mv(8150u) == 100u);
    assert(fx_z502_batt_pct_from_mv(8400u) == 100u);

    /* 2. power_status_read prefers Z502_BATT_MV_ADDR when body == 100. */
    memset(g_power_record, 0, sizeof(g_power_record));
    g_power_record[0] = 1u;
    g_power_record[1] = 1u;
    g_power_record[0x34 / 4] = 100u;
    g_power_record[0x38 / 4] = 7000u;
    g_live_mv = 7628u;
    PowerReading pr;
    power_status_read(&pr);
    assert(pr.source == PORT_POWER_BATTERY && pr.percent == 75u && pr.exhausted == 0u);

    /* 3. Disabled state passes through to stock lookup & stock draw. */
    fx_z502_batt_test_reset();
    int32_t id = 0x1951;
    uint8_t out[24] = {0};
    fx_z502_batt_icon_lookup(&id, out);
    assert(g_stock_lookup_calls == 1 && id == 0x1951);
    fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    assert(g_stock_draw_calls == 1 && g_last_draw_icon == 0x1953u && g_last_draw_color == 0x3au);

    /* 4. Enable HUD -> renders PNGs and intercepts all 4 fg + 4 bg IDs. */
    g_live_mv = 7628u;
    fx_z502_battery_hud_on_read(42u);
    uint32_t icon_parity0 = 0u;
    fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    assert(g_last_draw_color == 0x3au);
    icon_parity0 = g_last_draw_icon;
    assert(icon_parity0 == 0x1951u || icon_parity0 == 0x1955u);
    /* Preserves theme colors (light bg 0x1b, warm 0x35). */
    fx_z502_batt_hud_icon_draw(0x16u, 2u, 0x1953u, 0x1bu);
    assert(g_last_draw_color == 0x1bu && g_last_draw_icon == icon_parity0);
    fx_z502_batt_hud_icon_draw(0x17u, 2u, 0x1953u, 0x35u);
    assert(g_last_draw_color == 0x35u && g_last_draw_icon == icon_parity0);

    const int32_t fg_ids[4] = {0x096e, 0x1951, 0x1953, 0x1955};
    const int32_t bg_ids[4] = {0x096f, 0x1952, 0x1954, 0x1956};
    uint32_t fg_len = 0u, bg_len = 0u;
    const uint8_t *fg_png = fx_z502_batt_test_png(0, &fg_len);
    const uint8_t *bg_png = fx_z502_batt_test_png(1, &bg_len);
    assert(fg_len == 2020u && bg_len == 2020u);

    for (int i = 0; i < 4; ++i) {
        int32_t fid = fg_ids[i];
        memset(out, 0, sizeof(out));
        fx_z502_batt_icon_lookup(&fid, out);
        assert(fid == -1 && *(uint16_t *)out == 0x0100u && *(uint32_t *)(out + 4) == 2020u);
        assert(*(uint64_t *)(out + 16) == (uint64_t)(uintptr_t)fg_png);

        int32_t bid = bg_ids[i];
        memset(out, 0, sizeof(out));
        fx_z502_batt_icon_lookup(&bid, out);
        assert(bid == -1 && *(uint16_t *)out == 0x0100u && *(uint32_t *)(out + 4) == 2020u);
        assert(*(uint64_t *)(out + 16) == (uint64_t)(uintptr_t)bg_png);
    }
    /* Non-battery icon delegates untouched to stock lookup. */
    id = 0x0100;
    const int prev_lookups = g_stock_lookup_calls;
    fx_z502_batt_icon_lookup(&id, out);
    assert(g_stock_lookup_calls == prev_lookups + 1 && id == 0x0100);

    if (argc >= 3) {
        write_file(argv[1], fg_png, fg_len);
        write_file(argv[2], bg_png, bg_len);
    }

    /* 5. Low battery (<6500 mV) drops immediately and overrides color to red 0x3e, flips icon ID. */
    g_live_mv = 6400u; /* >400 mV jump also re-seeds */
    fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    assert(g_last_draw_color == 0x3eu);
    assert(g_last_draw_icon != icon_parity0);

    /* 6. Asymmetric hysteresis: small drop needs 6 ticks to step down by 1%. */
    fx_z502_batt_test_reset();
    g_live_mv = 7300u; /* 50% */
    fx_z502_battery_hud_on_read(42u);
    fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    const uint32_t start_icon = g_last_draw_icon;
    g_live_mv = 7000u; /* 300 mV drop -> EMA smoothly falls below 50% */
    int flipped = 0;
    for (int i = 0; i < 60 && !flipped; ++i) {
        fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
        if (g_last_draw_icon != start_icon) flipped = 1;
    }
    assert(flipped);

    /* 7. Rise hysteresis: small bounce does NOT immediately jump up. */
    fx_z502_batt_test_reset();
    g_live_mv = 7300u; /* 50% */
    fx_z502_battery_hud_on_read(42u);
    fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    const uint32_t p_before = g_last_draw_icon;
    g_live_mv = 7360u; /* 60% (+10%, >= +8%) but only 10 samples (< 32) */
    for (int i = 0; i < 10; ++i)
        fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    assert(g_last_draw_icon == p_before);

    /* 8. External power displays EXT without red override. */
    g_power_record[1] = 3u;
    fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    assert(g_last_draw_color == 0x3au && g_last_draw_icon != p_before);
    if (argc >= 4) {
        fg_png = fx_z502_batt_test_png(0, &fg_len);
        write_file(argv[3], fg_png, fg_len);
    }

    /* 9. Master switch off & detach immediately restore stock lookup/draw. */
    g_master_on = 0;
    id = 0x1951;
    fx_z502_batt_icon_lookup(&id, out);
    assert(id == 0x1951);
    g_master_on = 1;
    fx_z502_battery_hud_on_detach(42u);
    id = 0x1951;
    fx_z502_batt_icon_lookup(&id, out);
    assert(id == 0x1951);
    fx_z502_batt_hud_icon_draw(0x15u, 2u, 0x1953u, 0x3au);
    assert(g_last_draw_icon == 0x1953u);

    /* 10. Multi-client camera.power_status sharing does not clobber active HUD. */
    fx_z502_batt_test_reset();
    g_power_record[1] = 1u;
    g_live_mv = 7628u;
    fx_z502_battery_hud_on_read(42u);
    fx_z502_battery_hud_on_read(99u);
    fx_z502_battery_hud_on_detach(99u);
    id = 0x1951;
    memset(out, 0, sizeof(out));
    fx_z502_batt_icon_lookup(&id, out);
    assert(id == -1);
    fx_z502_battery_hud_on_detach(123u); /* unknown token ignored */
    id = 0x1951;
    memset(out, 0, sizeof(out));
    fx_z502_batt_icon_lookup(&id, out);
    assert(id == -1);
    fx_z502_battery_hud_on_detach(42u); /* last active client detaches -> stock restored */
    id = 0x1951;
    fx_z502_batt_icon_lookup(&id, out);
    assert(id == 0x1951);

    puts("z50ii_battery_hud_host PASS");
    return 0;
}
