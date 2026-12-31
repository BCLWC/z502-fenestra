/* camera.lens.info v1 on Nikon Z50II C1.03 (Slot 28).
 *
 * Pure read-only telemetry from verified static RAM words with double-read
 * consistency fences, plus a lightweight Live View HUD overlay rendered
 * through the existing display_scene layer-switch hook (0 new firmware hooks).
 * Uses shared Aileron 32px font and 16-byte uncached DRAM I/O from imenu_draw. */
#include "fenestra_platform.h"
#include "fenestra_services.h"
#include "fenestra_memory.h"
#include "firmware.h"
#include "services.h"
#include "port_lens_info.h"
#include "core/lens_info.h"
#include "z50ii_imenu_row.h"
#include <stdatomic.h>

_Static_assert(Z502_LENS_DIST_MFT_ADDR == Z502_LENS_DIST_MM_ADDR + 4u,
               "dist_mm and dist_mft must be adjacent 32-bit words");
_Static_assert(Z502_LENS_DIST_VALID_ADDR == Z502_LENS_DIST_MM_ADDR + 8u,
               "dist_mft and dist_valid must be adjacent 32-bit words");

enum {
    BUFFERS = 6u,
    OLD_SCENES = 2u,
    WIDE = 16u,
    PAIRS = WIDE / 2u,
    WAIT_MS = 2u,
    SPINS = 100000u,
    WIDEST = 304u,
    LCD_W = 240u,
    LCD_H = 32u,
    EVF_W = 304u,
    EVF_H = 40u,
    GLASS_A = 148u,
    TEXT_Y = 240u,
    GREY = 128u,
    LINE_Y = 180u,
    LINE_A = 160u,
    EDGE = 1u,
    TEXT_CAP = 32u,
    FOCAL_CLAMP = 99990u,
};

typedef struct {
    uint16_t x, y, w, h;
    uint8_t scaled; /* 1: 3/4 scale (24px) for LCD, 0: 1:1 (32px) for EVF */
} HudBox;

typedef struct {
    uint8_t shown;
    uint8_t position;
    char text[TEXT_CAP];
} HudScene;

/* Zero-initialized .bss only (0 bytes .data). */
static _Atomic uint32_t g_lock;
static _Atomic uint32_t g_enabled;
static _Atomic uint32_t g_unit;
static _Atomic uint32_t g_eq35;
static _Atomic uint32_t g_pos;
static _Atomic uint32_t g_painted;
static _Atomic uint32_t g_again;

static struct { DsLayer layer; HudScene scene; } g_bufs[BUFFERS];
static HudScene g_shown;
static HudScene g_old[OLD_SCENES];
static uint32_t g_old_at;

static int try_lock(void) {
    return !atomic_exchange_explicit(&g_lock, 1u, memory_order_acquire);
}

static int wait_lock(void) {
    const uint64_t from = fw_ticks();
    const uint64_t most = (fw_rate() / 1000u) * WAIT_MS;
    for (uint32_t i = 0u; i < SPINS; ++i) {
        if (!atomic_load_explicit(&g_lock, memory_order_relaxed) && try_lock()) return 1;
        if (fw_ticks() - from > most) break;
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
    return 0;
}

static void unlock(void) {
    atomic_store_explicit(&g_lock, 0u, memory_order_release);
}

static uint32_t pages_count(void) {
    const uint64_t stack = FW_AT(uint64_t, Z502_IMENU_PAGE_STACK);
    const volatile uint8_t *p = fw_view(stack, 24u);
    if (!p) return 0u;
    const uint32_t size = *(const volatile uint32_t *)(const volatile void *)p;
    const uint32_t count = *(const volatile uint32_t *)(const volatile void *)(p + 8u);
    if (size != 8u || count > 32u) return 0u;
    return count;
}

static int marks_hidden(void) {
    return fw_register(Z63_DS_REAR + Z63_DS_CONTROL) &&
           (FW_AT(uint32_t, Z63_DS_REAR + Z63_DS_CONTROL) & 3u) == 3u &&
           (FW_AT(uint32_t, Z63_DS_REAR + 0x2100u) & 3u) == 3u &&
           (FW_AT(uint32_t, Z63_DS_REAR + 0x3100u) & 3u) != 3u;
}

static int hud_live(void) {
    if (!fx_z63_port_master_on() || !atomic_load_explicit(&g_enabled, memory_order_acquire)) return 0;
    if (FW_AT(uint8_t, Z63_DS_SHOOTING_SCREEN) != 1u) return 0;
    if (FW_AT(uint32_t, Z63_DS_PIPE_STATE) != 2u) return 0;
    if (marks_hidden()) return 0;
    const uint32_t pages = pages_count();
    if (pages > 1u) return 0;
    return 1;
}

static int read_u32_stable(uint64_t addr, uint32_t *out) {
    const volatile uint32_t *p =
        (const volatile uint32_t *)(const volatile void *)fw_view(addr, 4u);
    if (!p) return 0;
    for (uint32_t t = 0u; t < 8u; ++t) {
        const uint32_t v0 = p[0];
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        const uint32_t v1 = p[0];
        if (v0 == v1) { *out = v0; return 1; }
    }
    return 0;
}

static int read_u32_block(uint64_t addr, uint32_t *out, uint32_t count) {
    const volatile uint32_t *p =
        (const volatile uint32_t *)(const volatile void *)fw_view(addr, count * 4u);
    if (!p) return 0;
    for (uint32_t t = 0u; t < 8u; ++t) {
        uint32_t a[3] = {0u, 0u, 0u}, b[3] = {0u, 0u, 0u};
        for (uint32_t i = 0u; i < count; ++i) a[i] = p[i];
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        for (uint32_t i = 0u; i < count; ++i) b[i] = p[i];
        int same = 1;
        for (uint32_t i = 0u; i < count; ++i) if (a[i] != b[i]) same = 0;
        if (same) {
            for (uint32_t i = 0u; i < count; ++i) out[i] = a[i];
            return 1;
        }
    }
    return 0;
}

static FxLensInfoConfig current_config(void) {
    FxLensInfoConfig cfg;
    cfg.enabled = (uint8_t)atomic_load_explicit(&g_enabled, memory_order_acquire);
    cfg.unit = (uint8_t)atomic_load_explicit(&g_unit, memory_order_acquire);
    cfg.eq35 = (uint8_t)atomic_load_explicit(&g_eq35, memory_order_acquire);
    cfg.position = (uint8_t)atomic_load_explicit(&g_pos, memory_order_acquire);
    return cfg;
}

static int read_status(FxLensInfoStatus *st) {
    memset(st, 0, sizeof(*st));
    st->abi = FX_LENS_INFO_VERSION;
    st->bytes = sizeof(*st);
    st->config = current_config();

    uint32_t focal = 0u;
    if (!read_u32_stable(Z502_LENS_FOCAL_ADDR, &focal)) return 0;
    if (focal > FOCAL_CLAMP) focal = FOCAL_CLAMP;
    st->focal_x10 = focal;
    if (focal) st->flags |= FX_LENS_FLAG_FOCAL;

    uint32_t ex[2] = {0u, 0u};
    if (read_u32_block(Z502_LENS_EXACT_FOCAL_ADDR, ex, 2u)) {
        const uint8_t valid = (uint8_t)(ex[0] & 0xffu);
        uint32_t ef = ex[1];
        if (ef > FOCAL_CLAMP) ef = FOCAL_CLAMP;
        if (valid && ef) {
            st->exact_focal_x10 = ef;
            st->flags |= FX_LENS_FLAG_EXACT_FOCAL;
        }
    }

    uint32_t bar = 0u;
    if (read_u32_stable(Z502_LENS_MF_BAR_ADDR, &bar)) st->mf_bar = (int32_t)bar;

    uint32_t dist[3] = {0u, 0u, 0u};
    if (read_u32_block(Z502_LENS_DIST_MM_ADDR, dist, 3u)) {
        st->dist_mm = dist[0];
        st->dist_mft = dist[1];
        if (dist[2]) st->flags |= FX_LENS_FLAG_DIST_ACTIVE;
        if (dist[0] == 0xffffffffu) st->flags |= FX_LENS_FLAG_DIST_INF;
        else if (dist[0] != 0u) st->flags |= FX_LENS_FLAG_DIST_MM;
    }
    return 1;
}

static int box_for(const DsLayer *l, uint8_t pos, HudBox *out) {
    const uint8_t p = pos <= FX_LENS_POS_BR ? pos : FX_LENS_POS_TL;
    const int right = (p == FX_LENS_POS_TR || p == FX_LENS_POS_BR);
    const int lower = (p == FX_LENS_POS_BL || p == FX_LENS_POS_BR);
    if (l->alpha_stride == 720u) {
        out->x = right ? 416u : 64u;
        out->y = lower ? 392u : 52u;
        out->w = LCD_W;
        out->h = LCD_H;
        out->scaled = 1u;
        return 1;
    }
    if (l->alpha_stride == 1024u) {
        out->x = right ? 624u : 96u;
        out->y = lower ? 644u : 88u;
        out->w = EVF_W;
        out->h = EVF_H;
        out->scaled = 0u;
        return 1;
    }
    return 0;
}

static void text_ink_line(uint8_t *ink, uint32_t w, uint32_t ty, const char *text, int scaled) {
    uint32_t count = 0u;
    const uint32_t raw_w = fx_z502_imenu_font_width(text, WIDEST * 2u, &count);
    if (!count) return;
    if (!scaled) {
        const uint32_t start_x = raw_w < w ? (w - raw_w) / 2u : 0u;
        fx_z502_imenu_font_line(ink, w, start_x, ty, text, count);
        return;
    }
    uint8_t src[WIDEST * 2u];
    const uint32_t src_w = raw_w < sizeof(src) ? raw_w : (uint32_t)sizeof(src);
    memset(src, 0, src_w);
    const uint32_t sy = (ty * 4u) / 3u;
    if (sy >= 32u) return;
    fx_z502_imenu_font_line(src, src_w, 0u, sy, text, count);
    const uint32_t dst_w = (src_w * 3u) / 4u;
    const uint32_t ox = dst_w < w ? (w - dst_w) / 2u : 0u;
    for (uint32_t dx = 0u; dx < dst_w && ox + dx < w; ++dx) {
        const uint32_t sx = (dx * 4u) / 3u;
        ink[ox + dx] = src[sx < src_w ? sx : src_w - 1u];
    }
}

static void pill_line(const HudScene *s, const HudBox *b, uint32_t y, uint8_t *colour, uint8_t *alpha) {
    uint8_t ink[WIDEST];
    memset(ink, 0, b->w);
    const uint32_t text_h = b->scaled ? 24u : 32u;
    const uint32_t text_y = (b->h - text_h) / 2u;
    if (y >= text_y && y < text_y + text_h)
        text_ink_line(ink, b->w, y - text_y, s->text, b->scaled);
    for (uint32_t x = 0u; x < b->w; x += 2u, colour += 4, alpha += 2) {
        if (y < EDGE || y >= b->h - EDGE || x < EDGE || x + 1u >= b->w - EDGE) {
            colour[0] = colour[1] = LINE_Y;
            colour[2] = colour[3] = GREY;
            alpha[0] = alpha[1] = LINE_A;
            continue;
        }
        const uint32_t a = ink[x];
        const uint32_t c = ink[x + 1u];
        colour[0] = (uint8_t)((TEXT_Y * a) / 15u);
        colour[1] = (uint8_t)((TEXT_Y * c) / 15u);
        colour[2] = GREY;
        colour[3] = GREY;
        alpha[0] = (uint8_t)(GLASS_A + ((255u - GLASS_A) * a) / 15u);
        alpha[1] = (uint8_t)(GLASS_A + ((255u - GLASS_A) * c) / 15u);
    }
}

/* Under g_lock. Uses static line buffers to keep display-task stack tiny. */
static void hud_paint_box(const DsLayer *l, const HudBox *b,
                          const HudScene *const *old, uint32_t olds, const HudScene *want) {
    static _Alignas(16) uint8_t colour[WIDEST * 2u], alpha[WIDEST];
    static _Alignas(16) uint8_t want_c[WIDEST * 2u], want_a[WIDEST];
    static _Alignas(16) uint8_t our_c[WIDEST * 2u], our_a[WIDEST];
    static uint8_t ours[WIDEST / 2u];
    const DsArea area = {b->x, b->y, b->w, b->h};
    const int cached = fw_cached((uintptr_t)l->colour) || fw_cached((uintptr_t)l->alpha);
    if (cached) ds_cam_cache(l, &area);
    ds_cam_barrier();
    for (uint32_t y = 0u; y < b->h; ++y) {
        uint8_t *const c = l->colour + (size_t)(b->y + y) * l->colour_stride + (size_t)b->x * 2u;
        uint8_t *const a = l->alpha + (size_t)(b->y + y) * l->alpha_stride + b->x;
        uint64_t any = 0u;
        fx_z502_screen_read(alpha, a, b->w);
        for (uint32_t x = 0u; x < b->w; x += 8u) {
            uint64_t v;
            memcpy(&v, alpha + x, 8u);
            any |= v;
        }
        if (!any && !want) continue;
        if (want) pill_line(want, b, y, want_c, want_a);
        if (!any) {
            fx_z502_screen_write(c, want_c, b->w * 2u);
            fx_z502_screen_write(a, want_a, b->w);
            continue;
        }
        fx_z502_screen_read(colour, c, b->w * 2u);
        memset(ours, 0, b->w / 2u);
        for (uint32_t i = 0u; i < olds; ++i) {
            if (!old[i] || !old[i]->shown) continue;
            pill_line(old[i], b, y, our_c, our_a);
            for (uint32_t p = 0u; p < b->w / 2u; ++p) {
                if (alpha[p * 2u] == our_a[p * 2u] && alpha[p * 2u + 1u] == our_a[p * 2u + 1u] &&
                    !memcmp(colour + p * 4u, our_c + p * 4u, 4u))
                    ours[p] = 1u;
            }
        }
        for (uint32_t x = 0u; x < b->w; x += WIDE) {
            uint32_t mine = 0u, change = 0u;
            for (uint32_t k = 0u; k < PAIRS; ++k) {
                static const uint8_t none[4] = {0u, 0u, GREY, GREY};
                const uint32_t p = x / 2u + k;
                if (!ours[p] && (!want || (alpha[p * 2u] | alpha[p * 2u + 1u]))) continue;
                if (!want) {
                    memcpy(want_c + p * 4u, none, 4u);
                    want_a[p * 2u] = want_a[p * 2u + 1u] = 0u;
                }
                mine |= 1u << k;
                if (memcmp(want_a + p * 2u, alpha + p * 2u, 2u) ||
                    memcmp(want_c + p * 4u, colour + p * 4u, 4u))
                    change |= 1u << k;
            }
            if (!change) continue;
            if (mine == (1u << PAIRS) - 1u) {
                fx_z502_screen_write(c + x * 2u, want_c + x * 2u, 2u * WIDE);
                fx_z502_screen_write(a + x, want_a + x, WIDE);
                continue;
            }
            for (uint32_t k = 0u; k < PAIRS; ++k) {
                if (!(change >> k & 1u)) continue;
                fx_z502_screen_write(c + (x / 2u + k) * 4u, want_c + (x / 2u + k) * 4u, 4u);
                fx_z502_screen_write(a + x + k * 2u, want_a + x + k * 2u, 2u);
            }
        }
    }
    if (cached) ds_cam_cache(l, &area);
    ds_cam_barrier();
}

static void redraw_layer(const DsLayer *l, const HudScene *from, const HudScene *to) {
    HudBox b;
    if (from && from->shown && (!to || !to->shown || from->position != to->position)) {
        const HudScene *was[OLD_SCENES + 1u];
        uint32_t n = 0u;
        was[n++] = from;
        for (uint32_t i = 0u; i < OLD_SCENES; ++i)
            if (g_old[i].shown && g_old[i].position == from->position) was[n++] = &g_old[i];
        if (box_for(l, from->position, &b)) hud_paint_box(l, &b, was, n, 0);
        if (!to || !to->shown) return;
        from = 0;
    }
    if (!to || !to->shown) return;
    const HudScene *was[OLD_SCENES + 1u];
    uint32_t n = 0u;
    if (from && from->shown) was[n++] = from;
    for (uint32_t i = 0u; i < OLD_SCENES; ++i)
        if (g_old[i].shown && g_old[i].position == to->position) was[n++] = &g_old[i];
    if (box_for(l, to->position, &b)) hud_paint_box(l, &b, was, n, to);
}

static void clear_all(const DsLayer *now) {
    for (uint32_t i = 0u; i < BUFFERS; ++i) {
        if (!g_bufs[i].scene.shown) continue;
        if (!now || now->alpha_stride == g_bufs[i].layer.alpha_stride)
            redraw_layer(&g_bufs[i].layer, &g_bufs[i].scene, 0);
        g_bufs[i].scene.shown = 0u;
    }
    atomic_store_explicit(&g_painted, 0u, memory_order_release);
}

static void refresh(uint64_t unit, int finished) {
    HudScene s;
    DsLayer l;
    memset(&s, 0, sizeof(s));
    if (hud_live()) {
        FxLensInfoStatus st;
        if (read_status(&st)) {
            s.shown = 1u;
            s.position = st.config.position;
            fx_lens_format_hud(&st, s.text);
        }
    }
    const int need = s.shown || atomic_load_explicit(&g_painted, memory_order_acquire);
    const int known = need && fx_z502_imenu_layer(unit, &l);
    if (s.shown && !known) return;
    if (memcmp(&s, &g_shown, sizeof(s))) {
        if (g_shown.shown) {
            g_old[g_old_at] = g_shown;
            g_old_at = (g_old_at + 1u) % OLD_SCENES;
        }
        g_shown = s;
    }
    if (!s.shown) { clear_all(known ? &l : 0); return; }
    for (uint32_t i = 0u; i < BUFFERS; ++i)
        if (g_bufs[i].layer.alpha_stride != l.alpha_stride) g_bufs[i].scene.shown = 0u;
    uint32_t at = BUFFERS;
    for (uint32_t i = 0u; i < BUFFERS; ++i) {
        if (g_bufs[i].scene.shown && g_bufs[i].layer.colour == l.colour && g_bufs[i].layer.alpha == l.alpha) {
            at = i;
            break;
        }
        if (!g_bufs[i].scene.shown && at == BUFFERS) at = i;
    }
    if (at == BUFFERS) { clear_all(&l); at = 0u; }
    if (!finished && g_bufs[at].scene.shown && !memcmp(&g_bufs[at].scene, &s, sizeof(s))) return;
    redraw_layer(&l, g_bufs[at].scene.shown ? &g_bufs[at].scene : 0, &s);
    g_bufs[at].layer = l;
    g_bufs[at].scene = s;
    atomic_store_explicit(&g_painted, 1u, memory_order_release);
}

void fx_z502_lens_hud_layer(uint64_t unit);
void fx_z502_lens_hud_layer(uint64_t unit) {
    if (!atomic_load_explicit(&g_enabled, memory_order_acquire) &&
        !atomic_load_explicit(&g_painted, memory_order_acquire))
        return;
    if (wait_lock()) { refresh(unit, 1); unlock(); }
    else atomic_store_explicit(&g_again, 1u, memory_order_release);
}

void fx_z502_lens_info_tick(void);
void fx_z502_lens_info_tick(void) {
    if (!atomic_load_explicit(&g_enabled, memory_order_acquire) &&
        !atomic_load_explicit(&g_painted, memory_order_acquire))
        return;
    if (try_lock()) {
        refresh(0u, atomic_exchange_explicit(&g_again, 0u, memory_order_acq_rel) != 0u);
        unlock();
    }
}

static void stop(void) {
    atomic_store_explicit(&g_enabled, 0u, memory_order_release);
    if (!try_lock()) return;
    refresh(0u, 0);
    unlock();
}

static FxResult reply_status(FxServiceReply *a) {
    FxLensInfoStatus st;
    if (!read_status(&st)) return FX_STATE;
    memcpy(a->data, &st, sizeof(st));
    a->bytes = sizeof(st);
    return FX_OK;
}

static FxResult call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (!q || !a) return FX_ARGUMENT;
    if (op == FX_LENS_INFO_READ) {
        if (q->bytes) return FX_ARGUMENT;
        return reply_status(a);
    }
    if (op == FX_LENS_INFO_RESTORE) {
        if (q->bytes) return FX_ARGUMENT;
        stop();
        return reply_status(a);
    }
    if (op == FX_LENS_INFO_SET) {
        FxLensInfoConfig cfg;
        if (q->bytes != sizeof(cfg)) return FX_ARGUMENT;
        memcpy(&cfg, q->data, sizeof(cfg));
        if (!fx_lens_config_valid(&cfg)) return FX_BOUNDS;
        if (cfg.enabled && fw_route(Z63_LAYER_SWITCH_SITE, Z63_LAYER_SWITCH_STOCK) != FW_ROUTE_READY)
            return FX_CAPABILITY;
        atomic_store_explicit(&g_unit, cfg.unit, memory_order_release);
        atomic_store_explicit(&g_eq35, cfg.eq35, memory_order_release);
        atomic_store_explicit(&g_pos, cfg.position, memory_order_release);
        atomic_store_explicit(&g_enabled, cfg.enabled, memory_order_release);
        if (try_lock()) { refresh(0u, 1); unlock(); }
        else atomic_store_explicit(&g_again, 1u, memory_order_release);
        return reply_status(a);
    }
    return FX_CAPABILITY;
}

const FxZ63ModuleService fx_z502_lens_info_service = {.call = call, .stop = stop};
