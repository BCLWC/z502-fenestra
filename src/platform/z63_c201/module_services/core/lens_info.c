/* Pure portable formatting and config validation for camera.lens.info v1.
 * Strictly integer-only (-mgeneral-regs-only safe). */
#include "lens_info.h"
#include <stddef.h>

static char *append_ch(char *p, char *end, char c) {
    if (p < end) *p++ = c;
    return p;
}

static char *append_str(char *p, char *end, const char *s) {
    while (*s && p < end) *p++ = *s++;
    return p;
}

static char *append_u32(char *p, char *end, uint32_t v) {
    char tmp[12];
    size_t n = 0u;
    if (!v) return append_ch(p, end, '0');
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n) p = append_ch(p, end, tmp[--n]);
    return p;
}

static char *append_fixed(char *p, char *end, uint32_t v, uint32_t decimals) {
    const uint32_t scale = (decimals == 2u) ? 100u : 10u;
    p = append_u32(p, end, v / scale);
    p = append_ch(p, end, '.');
    const uint32_t frac = v % scale;
    if (decimals == 2u && frac < 10u) p = append_ch(p, end, '0');
    return append_u32(p, end, frac);
}

int fx_lens_config_valid(const FxLensInfoConfig *cfg) {
    if (!cfg) return 0;
    return cfg->enabled <= 1u && cfg->unit <= FX_LENS_UNIT_FEET &&
           cfg->eq35 <= 1u && cfg->position <= FX_LENS_POS_BR;
}

static char *format_focal(char *p, char *end, const FxLensInfoStatus *st) {
    uint32_t focal = (st->flags & FX_LENS_FLAG_EXACT_FOCAL) ? st->exact_focal_x10 : st->focal_x10;
    if (focal > 99990u) focal = 99990u;
    if (!focal) return append_str(p, end, "--mm");
    if ((focal % 10u) == 0u) p = append_u32(p, end, focal / 10u);
    else p = append_fixed(p, end, focal, 1u);
    p = append_str(p, end, "mm");
    if (st->config.eq35) {
        const uint32_t eq = (focal * 15u + 50u) / 100u;
        p = append_ch(p, end, '(');
        p = append_u32(p, end, eq);
        p = append_ch(p, end, ')');
    }
    return p;
}

static char *format_distance(char *p, char *end, const FxLensInfoStatus *st) {
    if (st->flags & FX_LENS_FLAG_DIST_INF) return append_str(p, end, "INF");
    if (!(st->flags & FX_LENS_FLAG_DIST_MM)) {
        return append_str(p, end, st->config.unit == FX_LENS_UNIT_FEET ? "--ft" : "--m");
    }
    if (st->config.unit == FX_LENS_UNIT_FEET) {
        const uint32_t mft = (st->dist_mft && st->dist_mft != 0xffffffffu)
            ? st->dist_mft
            : (uint32_t)(((uint64_t)st->dist_mm * 3281u + 500u) / 1000u);
        if (mft < 10000u) {
            const uint32_t t = (mft + 50u) / 100u;
            p = (t >= 100u) ? append_u32(p, end, (mft + 500u) / 1000u)
                            : append_fixed(p, end, t, 1u);
        } else {
            p = append_u32(p, end, (mft + 500u) / 1000u);
        }
        return append_str(p, end, "ft");
    }
    const uint32_t mm = st->dist_mm;
    if (mm < 10000u) {
        const uint32_t cm = (mm + 5u) / 10u;
        if (cm < 1000u) {
            p = append_fixed(p, end, cm, 2u);
            return append_ch(p, end, 'm');
        }
    }
    if (mm < 100000u) {
        const uint32_t dm = (mm + 50u) / 100u;
        if (dm < 1000u) {
            p = append_fixed(p, end, dm, 1u);
            return append_ch(p, end, 'm');
        }
    }
    p = append_u32(p, end, (mm + 500u) / 1000u);
    return append_ch(p, end, 'm');
}

void fx_lens_format_hud(const FxLensInfoStatus *st, char out[32]) {
    if (!out) return;
    if (!st) {
        out[0] = '\0';
        return;
    }
    char *p = out;
    char *end = out + 31;
    p = format_focal(p, end, st);
    p = append_str(p, end, "  ");
    p = format_distance(p, end, st);
    *p = '\0';
}
