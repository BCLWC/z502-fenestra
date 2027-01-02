/* Native OpenVG vector controls (toggle pills, segment light bars, radio bars,
 * status dots) for Fenestra menu rows via Nikon's extended row draw slot (+0xb0).
 * Pure integer C11 (-mgeneral-regs-only), zero writable .data/.bss, zero heap. */
#include "z63_menu_vg.h"
#include "fenestra_memory.h"
#include "fenestra_native_display.h"

extern const FxNativeDisplayProfile fx_native_display_profile;
extern uint32_t fx_z63_vg_create_path(uintptr_t vg_create_path);

#define VG_FN(name, t) ((t)(uintptr_t)fx_native_display_profile.name)

/* Palette (0xRRGGBBAA): tuned for Nikon black menu + yellow focus highlight bar. */
enum {
    COL_AMBER       = 0xF2B800FFu,
    COL_AMBER_HI    = 0xF5C418FFu,
    COL_CYAN        = 0x38BDF8FFu,
    COL_WHITE       = 0xFFFFFFFFu,
    COL_SOFT_WHITE  = 0xD8D8D8FFu,
    COL_INK         = 0x181818FFu,
    COL_INK_SOFT    = 0x262626FFu,
    COL_TRACK_BG    = 0x282828FFu,
    COL_TRACK_BR    = 0x6E6E6EFFu,
    COL_TRACK_FOC   = 0xB89820FFu,
    COL_BR_FOC      = 0x3A3208FFu,
    COL_KNOB_OFF    = 0xC8C8C8FFu,
    COL_DIM_FILL    = 0x565656FFu,
    COL_DIM_BG      = 0x323232FFu,
    COL_DIM_FOC     = 0x7A6618FFu
};

/* Exact integer Q4 (1/16 px) -> IEEE-754 binary32 bits (zero FP instructions). */
uint32_t fx_z63_vg_q4_to_f32(int32_t q4) {
    if (!q4) return 0u;
    uint32_t sign = 0u;
    uint32_t mag;
    if (q4 < 0) {
        sign = UINT32_C(0x80000000);
        mag = (uint32_t)(-(int64_t)q4);
    } else {
        mag = (uint32_t)q4;
    }
    int32_t msb = 31 - __builtin_clz(mag);
    uint32_t exp = (uint32_t)(127 + msb - 4);
    uint32_t frac = (msb <= 23) ? (mag << (23 - msb)) : (mag >> (msb - 23));
    return sign | (exp << 23) | (frac & 0x7fffffu);
}

/* ---- Stack-bounded OpenVG path builder (MOVE_TO=2, LINE_TO=4, CLOSE=0) ---- */
#define VG_MAX_SEGS 160u
#define VG_MAX_COORDS 320u

typedef struct {
    uint8_t segs[VG_MAX_SEGS];
    uint32_t coords[VG_MAX_COORDS];
    uint32_t nseg, ncoord;
} VgBuf;

static void vg_push_pt(VgBuf *b, uint8_t cmd, int32_t xq4, int32_t yq4) {
    if (b->nseg >= VG_MAX_SEGS || b->ncoord + 2u > VG_MAX_COORDS) return;
    b->segs[b->nseg++] = cmd;
    b->coords[b->ncoord++] = fx_z63_vg_q4_to_f32(xq4);
    b->coords[b->ncoord++] = fx_z63_vg_q4_to_f32(yq4);
}

static void vg_push_rrect(VgBuf *b, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t r) {
    /* Quarter-circle cos/sin in Q8 for 0, 22.5, 45, 67.5, 90 deg (20 smooth vertices). */
    static const int16_t k_cos[5] = {256, 237, 181, 98, 0};
    static const int16_t k_sin[5] = {0, 98, 181, 237, 256};
    int32_t w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r < 0) r = 0;
    if (b->nseg + 21u > VG_MAX_SEGS || b->ncoord + 40u > VG_MAX_COORDS) return;
    int32_t cx[4] = {x1 - r, x0 + r, x0 + r, x1 - r};
    int32_t cy[4] = {y1 - r, y1 - r, y0 + r, y0 + r};
    static const int8_t sx[4] = {1, -1, -1, 1};
    static const int8_t sy[4] = {1, 1, -1, -1};
    int first = 1;
    for (uint32_t q = 0u; q < 4u; ++q) {
        for (uint32_t k = 0u; k < 5u; ++k) {
            uint32_t idx = (q & 1u) ? (4u - k) : k;
            int32_t px = cx[q] + sx[q] * ((r * k_cos[idx] + 128) >> 8);
            int32_t py = cy[q] + sy[q] * ((r * k_sin[idx] + 128) >> 8);
            vg_push_pt(b, first ? 2u : 4u, px, py);
            first = 0;
        }
    }
    if (b->nseg < VG_MAX_SEGS) b->segs[b->nseg++] = 0u;
}

static void vg_fill_buf(uint32_t path, uint32_t paint, uint32_t rgba_hex, VgBuf *b) {
    if (!b->nseg) return;
    uint32_t rgba[4];
    VG_FN(native_rgba_float_conversion, void (*)(uint32_t, void *))(rgba_hex, rgba);
    VG_FN(vgSetParameterfv, void (*)(uint32_t, uint32_t, int32_t, const void *))(paint, 0x1a01u, 4, rgba);
    VG_FN(vgSetPaint, void (*)(uint32_t, uint32_t))(paint, 2u);
    VG_FN(vgAppendPathData, void (*)(uint32_t, int32_t, const uint8_t *, const void *))
        (path, (int32_t)b->nseg, b->segs, b->coords);
    VG_FN(vgDrawPath, void (*)(uint32_t, uint32_t))(path, 2u);
    VG_FN(vgClearPath, void (*)(uint32_t, uint32_t))(path, 0xfffu);
    b->nseg = b->ncoord = 0u;
}

/* ---- Control drawing primitives (bottom-up OpenVG coordinates in Q4) ---- */
static void draw_toggle(uint32_t path, uint32_t paint, int32_t cx1, int32_t cy,
                        int32_t h_px, const FxZ63VgSpec *sp, int foc, int dis) {
    int32_t ph = h_px >= 34 ? 20 : 16;
    int32_t pw = ph * 2;
    int32_t x1 = cx1, x0 = cx1 - (pw << 4);
    int32_t y0 = cy - (ph << 3), y1 = y0 + (ph << 4);
    int32_t r = ph << 3;
    int on = sp->level != 0u;
    uint32_t bg, br, knob;
    if (dis) {
        bg = foc ? COL_DIM_FOC : COL_DIM_BG;
        br = foc ? COL_BR_FOC : COL_DIM_FILL;
        knob = foc ? COL_INK_SOFT : COL_DIM_FILL;
    } else if (on) {
        bg = foc ? COL_INK : (sp->level == 2u ? COL_CYAN : COL_AMBER);
        br = bg;
        knob = (foc && sp->level == 2u) ? COL_CYAN : COL_WHITE;
    } else {
        bg = foc ? COL_TRACK_FOC : COL_TRACK_BG;
        br = foc ? COL_BR_FOC : COL_TRACK_BR;
        knob = foc ? COL_INK_SOFT : COL_KNOB_OFF;
    }
    VgBuf b = {0};
    if (br != bg) {
        vg_push_rrect(&b, x0, y0, x1, y1, r);
        vg_fill_buf(path, paint, br, &b);
        vg_push_rrect(&b, x0 + 24, y0 + 24, x1 - 24, y1 - 24, r - 24);
        vg_fill_buf(path, paint, bg, &b);
    } else {
        vg_push_rrect(&b, x0, y0, x1, y1, r);
        vg_fill_buf(path, paint, bg, &b);
    }
    int32_t pad = 48; /* 3.0 px */
    int32_t kd = (y1 - y0) - pad * 2;
    int32_t kx0 = on ? (x1 - pad - kd) : (x0 + pad);
    vg_push_rrect(&b, kx0, y0 + pad, kx0 + kd, y0 + pad + kd, kd / 2);
    vg_fill_buf(path, paint, knob, &b);
}

static void draw_segments(uint32_t path, uint32_t paint, int32_t cx1, int32_t cy,
                          int32_t h_px, int32_t max_w_px, const FxZ63VgSpec *sp, int foc, int dis) {
    uint32_t n = sp->count;
    if (n < 2u || n > 7u) return;
    int32_t w_px = (max_w_px > 0 && max_w_px < 84) ? max_w_px : 84;
    int32_t total_w = w_px << 4;
    int32_t gap = (n >= 6u || w_px < 68 ? 3 : 4) << 4;
    int32_t sh = (h_px >= 34 ? 13 : 11) << 4;
    int32_t seg_w = (total_w - (int32_t)(n - 1u) * gap) / (int32_t)n;
    int32_t actual_w = seg_w * (int32_t)n + gap * (int32_t)(n - 1u);
    int32_t x0 = cx1 - actual_w;
    int32_t y0 = cy - sh / 2, y1 = y0 + sh;
    int32_t r = 48; /* 3.0 px radius */
    uint32_t lit_c = dis ? (foc ? COL_DIM_FOC : COL_DIM_FILL)
                         : (foc ? COL_INK : (sp->accent ? COL_AMBER_HI : COL_SOFT_WHITE));
    uint32_t un_bg = dis ? (foc ? COL_DIM_FOC : COL_DIM_BG) : (foc ? COL_TRACK_FOC : COL_TRACK_BG);
    uint32_t un_br = dis ? (foc ? COL_BR_FOC : COL_DIM_FILL) : (foc ? COL_BR_FOC : COL_TRACK_BR);
    VgBuf b = {0};
    for (uint32_t pass = 0u; pass < 3u; ++pass) {
        for (uint32_t i = 0u; i < n; ++i) {
            int32_t sx0 = x0 + (int32_t)i * (seg_w + gap), sx1 = sx0 + seg_w;
            int is_lit = (sp->kind == Z63_VG_RADIO) ? (sp->level == i) : (i < sp->level);
            if (pass == 0u && !is_lit) vg_push_rrect(&b, sx0, y0, sx1, y1, r);
            else if (pass == 1u && !is_lit) vg_push_rrect(&b, sx0 + 24, y0 + 24, sx1 - 24, y1 - 24, r - 20);
            else if (pass == 2u && is_lit) vg_push_rrect(&b, sx0, y0, sx1, y1, r);
        }
        vg_fill_buf(path, paint, pass == 0u ? un_br : (pass == 1u ? un_bg : lit_c), &b);
    }
}

static void draw_dot(uint32_t path, uint32_t paint, int32_t cx1, int32_t cy,
                     const FxZ63VgSpec *sp, int foc, int dis) {
    int32_t d = 10 << 4;
    int32_t x1 = cx1, x0 = cx1 - d;
    int32_t y0 = cy - d / 2, y1 = y0 + d;
    VgBuf b = {0};
    if (sp->level) {
        uint32_t c = dis ? (foc ? COL_DIM_FOC : COL_DIM_FILL)
                         : (foc ? COL_INK : (sp->accent ? COL_AMBER : COL_WHITE));
        vg_push_rrect(&b, x0, y0, x1, y1, d / 2);
        vg_fill_buf(path, paint, c, &b);
    } else {
        vg_push_rrect(&b, x0, y0, x1, y1, d / 2);
        vg_fill_buf(path, paint, foc ? COL_BR_FOC : COL_TRACK_BR, &b);
        vg_push_rrect(&b, x0 + 24, y0 + 24, x1 - 24, y1 - 24, d / 2 - 24);
        vg_fill_buf(path, paint, foc ? COL_TRACK_FOC : COL_TRACK_BG, &b);
    }
}

/* ---- Automatic row -> vector control classifier (all 21 plugins + framework) ---- */
static int id_eq(const char *a, const char *b) {
    for (uint32_t i = 0u; i < FX_Z63_MENU2_ID_BYTES; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static int u16_has(const uint16_t *s, const uint16_t *needle) {
    if (!s || !needle || !needle[0]) return 0;
    for (uint32_t i = 0u; s[i]; ++i) {
        uint32_t k = 0u;
        while (needle[k] && s[i + k] == needle[k]) ++k;
        if (!needle[k]) return 1;
    }
    return 0;
}

static int parse_ratio(const uint16_t *s, uint8_t *num, uint8_t *den) {
    for (uint32_t i = 0u; s[i] && s[i + 1u] && s[i + 2u]; ++i) {
        if (s[i] >= '0' && s[i] <= '7' && s[i + 1u] == '/' &&
            s[i + 2u] >= '2' && s[i + 2u] <= '7') {
            uint8_t n = (uint8_t)(s[i] - '0'), d = (uint8_t)(s[i + 2u] - '0');
            if (n <= d) { *num = n; *den = d; return 1; }
        }
    }
    return 0;
}

static void classify_photofx_list(uint32_t item, const uint16_t *lbl, FxZ63VgSpec *out) {
    int star = (lbl[0] == '*');
    if (item == 1u) { /* 纹理强度: 关 Off / 1..6 级 */
        uint8_t lv = 0u;
        for (uint32_t i = 0u; lbl[i]; ++i)
            if (lbl[i] >= '1' && lbl[i] <= '6') { lv = (uint8_t)(lbl[i] - '0'); break; }
        *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, 6u, lv, 1u, 0u, {0}};
    } else if (item == 2u) { /* 纹理大小: 小 3x3 / 中 5x5 / 大 9x9 */
        uint8_t idx = u16_has(lbl, u"3×3") ? 0u : (u16_has(lbl, u"9×9") ? 2u : 1u);
        *out = (FxZ63VgSpec){Z63_VG_RADIO, 3u, idx, (uint8_t)star, 0u, {0}};
    } else if (item == 3u) { /* 柔焦 Mist: 关 / 黑柔轻 / 黑柔强 / HDF轻 / HDF强 */
        uint8_t lv = u16_has(lbl, u"黑柔 轻") ? 1u :
                     u16_has(lbl, u"黑柔 强") ? 2u :
                     u16_has(lbl, u"HDF 轻") ? 3u :
                     u16_has(lbl, u"HDF 强") ? 4u : 0u;
        *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, 4u, lv, 1u, 0u, {0}};
    } else if (item == 4u) { /* 日期水印: 关 / 4 formats */
        uint8_t idx = u16_has(lbl, u"YYYY.") ? 1u :
                      u16_has(lbl, u"MM DD") ? 2u :
                      u16_has(lbl, u"HH:MM") ? 3u :
                      u16_has(lbl, u"YY MM") ? 0u : 255u;
        *out = (FxZ63VgSpec){Z63_VG_RADIO, 4u, idx, (uint8_t)(idx != 255u), 0u, {0}};
    } else if (item == 0u && star) {
        *out = (FxZ63VgSpec){Z63_VG_DOT, 0u, 1u, 0u, 0u, {0}};
    }
}

static int parse_vol_1_5(const uint16_t *s, uint8_t *lv) {
    if (!u16_has(s, u"音量")) return 0;
    for (uint32_t i = 0u; s[i]; ++i)
        if (s[i] >= '1' && s[i] <= '5') { *lv = (uint8_t)(s[i] - '0'); return 1; }
    return 0;
}

static int is_info_list_row(const uint16_t *lbl) {
    return u16_has(lbl, u"状态") || u16_has(lbl, u"方向:") ||
           u16_has(lbl, u"测试") || u16_has(lbl, u"试听") ||
           u16_has(lbl, u"重新扫描") || u16_has(lbl, u"关闭并释放");
}

static void classify_list_item(const FxZ63FeatureState *fs, uint32_t item, FxZ63VgSpec *out) {
    uint32_t sidx = fs->menu2.list_slot_idx;
    if (sidx >= Z63_MENU2_SLOTS) return;
    const FxZ63Menu2Slot *sl = &fs->menu2.slots[sidx];
    if (!sl->in_use || !sl->list_labels || item >= sl->list_total) return;
    const uint16_t *lbl = sl->list_labels[item];
    if (id_eq(sl->id, "z502_photofx")) { classify_photofx_list(item, lbl, out); return; }
    if (id_eq(sl->id, "z502_h265_rate")) {
        static const uint8_t k_tier[7] = {4u, 1u, 2u, 3u, 5u, 6u, 7u};
        if (item < 7u)
            *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, 7u, k_tier[item], (uint8_t)(lbl[0] == '*'), 0u, {0}};
        return;
    }
    if (id_eq(sl->id, "z502_raw_precapture") || id_eq(sl->id, "z502_precap")) {
        if (item == 0u) *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, (uint8_t)(lbl[0] == '*'), 1u, 0u, {0}};
        else if (item <= 3u) *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, 3u, (uint8_t)item, (uint8_t)(lbl[0] == '*'), 0u, {0}};
        return;
    }
    uint8_t num = 0u, den = 0u;
    if (parse_vol_1_5(lbl, &num)) {
        *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, 5u, num, 1u, 0u, {0}};
        return;
    }
    if (u16_has(lbl, u"音色:") || u16_has(lbl, u"旋律:")) {
        uint8_t idx = u16_has(lbl, u"双音") || u16_has(lbl, u"8位") ? 1u :
                      u16_has(lbl, u"单音") || u16_has(lbl, u"清脆") ? 2u :
                      u16_has(lbl, u"自定义") ? 3u : 0u;
        *out = (FxZ63VgSpec){Z63_VG_RADIO, 4u, idx, 1u, 0u, {0}};
        return;
    }
    if (parse_ratio(lbl, &num, &den)) {
        *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, den, num, 1u, 0u, {0}};
        return;
    }
    if (!is_info_list_row(lbl) && lbl[0])
        *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, (uint8_t)(lbl[0] == '*'), 1u, 0u, {0}};
}

static void classify_m2_slot(const FxZ63FeatureState *fs, uint32_t m2_idx, FxZ63VgSpec *out) {
    uint32_t idx = fx_z63_menu2_resolve_idx(fs, m2_idx);
    if (idx >= Z63_MENU2_SLOTS) return;
    uint32_t cat_n = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
    int from_cat = 0;
    uint32_t cat_ci = 0u;
    if (idx < cat_n) {
        from_cat = 1; cat_ci = idx;
        uint8_t cst = atomic_load_explicit(&fs->menu2.cat_state[idx], memory_order_acquire);
        if (cst == Z63_CAT_RUNNING) {
            uint32_t live = fx_z63_catalog_live_slot(fs, idx);
            if (live < Z63_MENU2_SLOTS) idx = live;
            else { *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, 1u, 1u, 0u, {0}}; return; }
        } else {
            uint8_t lv = (cst == Z63_CAT_LOADING) ? 2u : 0u;
            *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, lv, 1u, 0u, {0}};
            return;
        }
    } else if (fs->menu2.slot_cat[idx] >= 1u && fs->menu2.slot_cat[idx] <= cat_n) {
        from_cat = 1;
        cat_ci = (uint32_t)fs->menu2.slot_cat[idx] - 1u;
    }
    const FxZ63Menu2Slot *sl = &fs->menu2.slots[idx];
    if (!sl->in_use) return;
    if (sl->control == FX_Z63_MENU2_CONTROL_TOGGLE) {
        *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, sl->value ? 1u : 0u, 1u, 0u, {0}};
    } else if (sl->control == FX_Z63_MENU2_CONTROL_CHOICE) {
        if (sl->option_count == 2u) {
            *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, sl->value ? 1u : 0u, 1u, 0u, {0}};
        } else if (sl->option_count >= 3u) {
            int off0 = u16_has(sl->options[0], u"关") || u16_has(sl->options[0], u"Off");
            if (sl->option_count <= 7u) {
                uint8_t cnt = (uint8_t)(off0 ? sl->option_count - 1u : sl->option_count);
                uint8_t lv = (uint8_t)(off0 ? sl->value : sl->value + 1u);
                if (lv > cnt) lv = cnt;
                *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, cnt, lv, 1u, 0u, {0}};
            } else {
                uint32_t span = off0 ? (sl->option_count - 2u) : (sl->option_count - 1u);
                uint32_t idx0 = (off0 && sl->value) ? (sl->value - 1u) : sl->value;
                uint8_t lv = (off0 && !sl->value) ? 0u : (uint8_t)(1u + (span ? (idx0 * 4u) / span : 0u));
                if (lv > 5u) lv = 5u;
                *out = (FxZ63VgSpec){Z63_VG_SEGMENTS, 5u, lv, 1u, 0u, {0}};
            }
        }
    } else if (sl->control == FX_Z63_MENU2_CONTROL_SUBPAGE ||
               sl->control == FX_Z63_MENU2_CONTROL_LIST) {
        uint8_t lv = from_cat ? (fx_z63_catalog_autostart_on(fs, cat_ci) ? 1u : 2u)
                              : (sl->list_selected ? 1u : 0u);
        *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, lv, 1u, 1u, {0}};
    }
}

void fx_z63_menu_vg_classify(const FxPortState *s, const FxZ63FeatureState *fs,
                             uint32_t row_id, FxZ63VgSpec *out) {
    memset(out, 0, sizeof(*out));
    if (!s || !fs) return;
    if (row_id == Z63_ROW_SUB_AUTOSTART) {
        uint8_t on = fx_z63_catalog_autostart_on(fs, fs->menu2.sub_cat_idx) ? 1u : 0u;
        *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, on, 1u, 0u, {0}};
        return;
    }
    if (row_id == Z63_ROW_DEV_MODE) {
        uint8_t on = atomic_load_explicit(&fs->gate.dev_mode, memory_order_acquire) ? 1u : 0u;
        *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, on, 1u, 0u, {0}};
        return;
    }
    if (row_id >= Z63_ROW_CATALOG_BASE && row_id < Z63_ROW_CATALOG_BASE + Z63_MENU2_SLOTS) {
        uint32_t ci = row_id - Z63_ROW_CATALOG_BASE;
        uint32_t cnt = atomic_load_explicit(&fs->menu2.catalog_count, memory_order_acquire);
        if (ci >= cnt) return;
        uint8_t st = atomic_load_explicit(&fs->menu2.cat_state[ci], memory_order_acquire);
        uint8_t lv = (st == Z63_CAT_RUNNING)
            ? (fx_z63_catalog_autostart_on(fs, ci) ? 1u : 2u)
            : ((st == Z63_CAT_LOADING) ? 2u : 0u);
        *out = (FxZ63VgSpec){Z63_VG_TOGGLE, 0u, lv, 1u, 0u, {0}};
        return;
    }
    if (row_id >= Z63_ROW_M2_BASE && row_id < Z63_ROW_M2_BASE + Z63_MENU2_SLOTS) {
        classify_m2_slot(fs, row_id - Z63_ROW_M2_BASE, out);
        return;
    }
    if (row_id >= Z63_ROW_LIST_BASE && row_id < Z63_ROW_LIST_BASE + FX_Z63_MENU2_LIST_MAX) {
        classify_list_item(fs, row_id - Z63_ROW_LIST_BASE, out);
    }
}

/* ---- Native OpenVG row paint wrapper (+0xb0 extended draw) ---- */
static int vg_profile_ready(void) {
    const FxNativeDisplayProfile *p = &fx_native_display_profile;
    return p->row_draw && p->native_menu_find_row_by_id &&
           p->gui_bind_target && p->gui_target_dimensions &&
           p->native_graphics_acquire && p->native_graphics_release &&
           p->native_rgba_float_conversion && p->vgCreatePath && p->vgAppendPathData &&
           p->vgClearPath && p->vgDestroyPath && p->vgDrawPath && p->vgCreatePaint &&
           p->vgDestroyPaint && p->vgSetPaint && p->vgGetPaint && p->vgSetParameteri &&
           p->vgSetParameterfv && p->vgGeti && p->vgSeti && p->vgGetMatrix && p->vgLoadMatrix;
}

static int vg_fit_spec(void *row, int32_t x0, int32_t x1, int32_t rh, int32_t margin,
                       FxZ63VgSpec *sp, int32_t *seg_max_w) {
    const FxPortHal *hal = fx_port_hal();
    if (!hal || !hal->ui.text || !hal->ui.text->measure) return 1;
    int16_t td[2] = {0, 0};
    if (!((uint32_t (*)(void *, int16_t *))hal->ui.text->measure)(row, td) || td[0] <= 0) return 1;
    int32_t avail = (x1 - margin) - (x0 + 28 + (int32_t)td[0]) - 10;
    if (sp->kind == Z63_VG_SEGMENTS || sp->kind == Z63_VG_RADIO) {
        if (avail >= 48) { *seg_max_w = avail < 84 ? avail : 84; return 1; }
        if (avail < 14) return 0;
        uint8_t on = (sp->kind == Z63_VG_RADIO) ? (uint8_t)(sp->level < sp->count) : (uint8_t)(sp->level > 0u);
        sp->kind = Z63_VG_DOT; sp->level = on; return 1;
    }
    if (sp->kind == Z63_VG_TOGGLE) {
        if (avail >= ((rh >= 34 ? 40 : 32) + 4)) return 1;
        if (avail < 14) return 0;
        sp->kind = Z63_VG_DOT; return 1;
    }
    return avail >= 14;
}

static void paint_row_vg(void *row, const void *clip) {
    if (!vg_profile_ready()) return;
    FxPortState *s = fx_port_state(); FxZ63FeatureState *fs = fx_z63_fs(s);
    if (!fs || !atomic_load_explicit(&s->menu_attached, memory_order_acquire)) return;
#ifdef FX_FREESTANDING
    FxStartupService *su = fx_port_core_startup(s);
    if (su && fx_startup_service_shutting_down(su)) return;
#endif
    FxZ63VgSpec sp; fx_z63_menu_vg_classify(s, fs, *(const uint32_t *)row, &sp);
    if (sp.kind == Z63_VG_NONE) return;
    const uint16_t *rc = (const uint16_t *)((const uint8_t *)row + 0x10u);
    int32_t x0 = rc[0], y0 = rc[1], x1 = rc[2], y1 = rc[3], rh = y1 - y0;
    if (x1 - x0 < 220 || rh < 24 || rh > 120) return;
    if (clip && !((uintptr_t)clip & 1u)) {
        const uint16_t *cl = (const uint16_t *)clip;
        if (x1 <= cl[0] || x0 >= cl[2] || y1 <= cl[1] || y0 >= cl[3]) return;
    }
    int32_t margin = sp.has_arrow ? 44 : 18, seg_max_w = 84;
    if (!vg_fit_spec(row, x0, x1, rh, margin, &sp, &seg_max_w)) return;
    VG_FN(gui_bind_target, void (*)(void *))(row);
    uint32_t dim = VG_FN(gui_target_dimensions, uint32_t (*)(void *))(row);
    int32_t sw = (int32_t)(dim & 0xffffu), sh = (int32_t)(dim >> 16), aligned_h = (sh + 7) & ~7;
    if (sw <= 0 || sh <= 0 || x1 > sw || y1 > aligned_h) return;
    int foc = ((const uint8_t *)row)[0x2au] != 0u, dis = ((const uint8_t *)row)[0x29u] == 0u;
    int32_t cx1 = (x1 - margin) << 4, cy = ((aligned_h - y1) + (aligned_h - y0)) << 3;

    VG_FN(native_graphics_acquire, void (*)(void))();
    uint32_t old_sc = VG_FN(vgGeti, uint32_t (*)(uint32_t))(0x1131u);
    uint32_t old_mm = VG_FN(vgGeti, uint32_t (*)(uint32_t))(0x1100u);
    uint32_t keys[6] = {0x1102u, 0x1103u, 0x1104u, 0x1105u, 0x1130u, 0x1170u};
    uint32_t defs[6] = {1u, 0x1202u, 0x2001u, 0x1f00u, 0u, 0u};
    uint32_t saved[6];
    for (uint32_t i = 0u; i < 6u; ++i) saved[i] = VG_FN(vgGeti, uint32_t (*)(uint32_t))(keys[i]);
    uint32_t old_mat[9], id_mat[9] = {0x3f800000u, 0u, 0u, 0u, 0x3f800000u, 0u, 0u, 0u, 0x3f800000u};
    VG_FN(vgSeti, void (*)(uint32_t, int32_t))(0x1131u, 0);
    VG_FN(vgSeti, void (*)(uint32_t, int32_t))(0x1100u, 0x1400);
    VG_FN(vgGetMatrix, void (*)(void *))(old_mat);
    VG_FN(vgLoadMatrix, void (*)(const void *))(id_mat);
    for (uint32_t i = 0u; i < 6u; ++i) VG_FN(vgSeti, void (*)(uint32_t, int32_t))(keys[i], (int32_t)defs[i]);

    uint32_t prev_paint = VG_FN(vgGetPaint, uint32_t (*)(uint32_t))(2u);
    uint32_t path = fx_z63_vg_create_path(fx_native_display_profile.vgCreatePath);
    uint32_t paint = VG_FN(vgCreatePaint, uint32_t (*)(void))();
    if (path && paint) {
        VG_FN(vgSetParameteri, void (*)(uint32_t, uint32_t, int32_t))(paint, 0x1a00u, 0x1b00);
        if (sp.kind == Z63_VG_TOGGLE) draw_toggle(path, paint, cx1, cy, rh, &sp, foc, dis);
        else if (sp.kind == Z63_VG_SEGMENTS || sp.kind == Z63_VG_RADIO)
            draw_segments(path, paint, cx1, cy, rh, seg_max_w, &sp, foc, dis);
        else if (sp.kind == Z63_VG_DOT) draw_dot(path, paint, cx1, cy, &sp, foc, dis);
        VG_FN(vgSetPaint, void (*)(uint32_t, uint32_t))(prev_paint, 2u);
    }
    if (path) VG_FN(vgDestroyPath, void (*)(uint32_t))(path);
    if (paint) VG_FN(vgDestroyPaint, void (*)(uint32_t))(paint);

    VG_FN(vgLoadMatrix, void (*)(const void *))(old_mat);
    for (uint32_t i = 0u; i < 6u; ++i) VG_FN(vgSeti, void (*)(uint32_t, int32_t))(keys[i], (int32_t)saved[i]);
    VG_FN(vgSeti, void (*)(uint32_t, int32_t))(0x1100u, (int32_t)old_mm);
    VG_FN(vgSeti, void (*)(uint32_t, int32_t))(0x1131u, (int32_t)old_sc);
    VG_FN(native_graphics_release, void (*)(void))();
}

static uint32_t z63_menu_vg_row_draw(void *row, void *clip, void *progress) {
    if (!row || !*((const uint8_t *)row + 0x28u)) return row ? 1u : 0u;
    uintptr_t draw = *(const uintptr_t *)((const uint8_t *)row + 0x48u);
    uint32_t rc = draw ? ((uint32_t (*)(void *, void *))draw)(row, progress) : 0u;
    if (rc) paint_row_vg(row, clip);
    return rc;
}

static int vg_ram_ok(const void *p, uint32_t n) {
    if (!p || ((uintptr_t)p & 7u)) return 0;
#if defined(FX_FREESTANDING) && defined(FX_PORT_DDR_MIN) && defined(FX_PORT_DDR_MAX)
    return (uintptr_t)p >= FX_PORT_DDR_MIN && (uintptr_t)p <= FX_PORT_DDR_MAX - n;
#else
    (void)n; return 1;
#endif
}

static void toggle_page_rows(FxNativePage *page, int attach) {
    if (!page || !page->descriptor || !vg_profile_ready()) return;
    void *rows_obj = fx_native_page_rows(page);
    const FxNativeDescriptor *d = (const FxNativeDescriptor *)page->descriptor;
    if (!vg_ram_ok(rows_obj, 0xd8u) || !vg_ram_ok(d, (uint32_t)sizeof(*d)) || d->count > FX_NATIVE_ROWS) return;
    const FxNativeRow *rows = (const FxNativeRow *)d->rows;
    if (!vg_ram_ok(rows, (uint32_t)(d->count * sizeof(*rows)))) return;
    for (uint32_t i = 0u; i < d->count; ++i) {
        void *row = VG_FN(native_menu_find_row_by_id, void *(*)(uint32_t, void *))(rows[i].word[6], rows_obj);
        if (!vg_ram_ok(row, 0xb8u) || *(const uintptr_t *)((const uint8_t *)row + 0x48u) != fx_native_display_profile.row_draw)
            continue;
        uintptr_t *ext = (uintptr_t *)((uint8_t *)row + 0xb0u);
        if (attach) { if (!*ext) *ext = (uintptr_t)z63_menu_vg_row_draw; }
        else if (*ext == (uintptr_t)z63_menu_vg_row_draw) *ext = 0u;
    }
}

void fx_z63_menu_vg_attach_page(FxNativePage *page) { toggle_page_rows(page, 1); }
void fx_z63_menu_vg_detach_page(FxNativePage *page) { toggle_page_rows(page, 0); }
void fx_z63_menu_vg_detach_current(void) {
    const FxPortHal *hal = fx_port_hal();
    if (hal && hal->ui.current_page) toggle_page_rows((FxNativePage *)hal->ui.current_page(), 0);
}
void fx_z63_menu_vg_detach_all(FxZ63FeatureState *fs) {
    fx_z63_menu_vg_detach_current();
    if (!fs) return;
    for (uint32_t c = 0u; c < 6u; ++c) if (fs->cat_built[c]) toggle_page_rows(&fs->cat_menus[c].page, 0);
    if (fs->own_built) toggle_page_rows(&fs->own_menu.page, 0);
    if (fs->about_built) toggle_page_rows(&fs->about_menu.page, 0);
    if (fs->catalog_built && fs->catalog_menu) toggle_page_rows(&fs->catalog_menu->page, 0);
    for (uint32_t i = 0u; i < 2u; ++i) if (fs->list_menus[i].page.descriptor) toggle_page_rows(&fs->list_menus[i].page, 0);
}
