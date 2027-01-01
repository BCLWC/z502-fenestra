/* See z50ii_power_log.h. Reads two places of the camera once a second and changes nothing. */
#include "z50ii_power_log.h"
#include "z50ii_lut_pair.h"
#include "lut_pair.h"
#include "color_lut.h"
#include "core/power_status.h"
#include "firmware.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum { KEPT = 128u, SECONDS = 60u, OFTEN = 5u, HEAD = 5u, LINE = 160u, MV_MIN = 5000u, MV_MAX = 9500u, NO_PERCENT = 255u };
typedef struct {
    uint32_t at_s, first_us, second_us;         /* the end of the minute; how long the cores worked in it */
    uint16_t mv, low, photos;                   /* the mean and the lowest voltage */
    uint8_t percent, mode;                      /* at the end; the switch at the end */
} Minute;
typedef struct { uint32_t minutes, photos, first_ms, second_ms; int32_t percent, mv; } Sum;

static Minute kept[KEPT];
static Sum sums[LUT_PAIR_MODES];                /* one for each place of the switch */
static uint32_t minutes;                        /* all of them; the last KEPT are kept */
static struct { uint32_t seconds, sum, n, low, photos, first_us, second_us; } open_now;
static uint32_t last_mv, last_percent = NO_PERCENT, begin_percent = NO_PERCENT, begin_mv;
static uint16_t shown[2][40];
static _Atomic uint32_t shown_at;

static uint32_t clock_s(void) { const uint64_t rate = fw_rate(); return rate ? (uint32_t)(fw_ticks() / rate) : 0u; }
static uint32_t battery_mv(void)
{
    const volatile uint8_t *p = fw_view(Z502_BATT_MV_ADDR, 4u);
    const uint32_t mv = p ? *(const volatile uint32_t *)(const volatile void *)p : 0u;
    return mv >= MV_MIN && mv <= MV_MAX ? mv : 0u;
}

static uint32_t put16(uint16_t *to, uint32_t at, const char *s)
{
    while (*s && at + 1u < 40u) to[at++] = (uint8_t)*s++;
    to[at] = 0u;
    return at;
}
static uint32_t number16(uint16_t *to, uint32_t at, uint32_t v)
{
    char d[11];
    uint32_t n = sizeof d - 1u;
    d[n] = 0;
    do d[--n] = (char)('0' + v % 10u); while (v /= 10u);
    return put16(to, at, d + n);
}
/* "Power: 7.64V 72% -3%/25min": the last part is since the first minute after the start */
static void show(void)
{
    const uint32_t next = atomic_load(&shown_at) ^ 1u;
    uint16_t *to = shown[next];
    uint32_t at = put16(to, 0u, "Power: ");
    if (last_mv) {
        at = number16(to, at, last_mv / 1000u);
        at = put16(to, at, last_mv % 1000u / 10u < 10u ? ".0" : ".");
        at = put16(to, number16(to, at, last_mv % 1000u / 10u), "V ");
    }
    if (last_percent == NO_PERCENT) at = put16(to, at, last_mv ? "" : "no battery");
    else {
        at = put16(to, number16(to, at, last_percent), "%");
        if (minutes > 1u && begin_percent != NO_PERCENT) {
            const int up = last_percent > begin_percent;
            at = put16(to, at, up ? " +" : " -");
            at = put16(to, number16(to, at, up ? last_percent - begin_percent : begin_percent - last_percent), "%/");
            at = put16(to, number16(to, at, minutes - 1u), "min");
        }
    }
    atomic_store(&shown_at, next);
}
const uint16_t *fx_z502_power_label(void)
{
    static const uint16_t fallback[] = { 'P','o','w','e','r',':',' ','-','-',0u };
    const uint32_t at = atomic_load(&shown_at);
    return shown[at][0] ? shown[at] : fallback;
}

static void close_minute(uint32_t now_s)
{
    const uint32_t photos = fx_z502_photos_made(), first = fx_color_lut_spent_us(), second = fx_lut_pair_busy_us();
    const uint32_t mode = fx_lut_pair_mode() % LUT_PAIR_MODES;
    const Minute m = {
        .at_s = now_s, .first_us = first - open_now.first_us, .second_us = second - open_now.second_us,
        .mv = (uint16_t)(open_now.n ? open_now.sum / open_now.n : 0u), .low = (uint16_t)open_now.low,
        .photos = (uint16_t)(photos - open_now.photos), .percent = (uint8_t)last_percent, .mode = (uint8_t)mode,
    };
    Sum *s = &sums[mode];
    ++s->minutes;
    s->photos += m.photos;
    s->first_ms += m.first_us / 1000u;
    s->second_ms += m.second_us / 1000u;
    if (minutes) {
        const Minute *b = &kept[(minutes - 1u) % KEPT];
        if (b->percent != NO_PERCENT && m.percent != NO_PERCENT) s->percent += (int32_t)b->percent - (int32_t)m.percent;
        if (b->mv && m.mv) s->mv += (int32_t)b->mv - (int32_t)m.mv;
    } else { begin_percent = m.percent; begin_mv = m.mv; }
    kept[minutes++ % KEPT] = m;
    memset(&open_now, 0, sizeof open_now);
    open_now.photos = photos;
    open_now.first_us = first;
    open_now.second_us = second;
}
/* Counts only the seconds in which it is called: the loader task sleeps when the camera does. */
void fx_z502_power_tick(void)
{
    static uint32_t before;
    const uint32_t now = clock_s();
    if (now == before) return;
    before = now;
    PowerReading p;
    power_status_read(&p);
    last_mv = battery_mv();
    last_percent = p.source == PORT_POWER_BATTERY && p.percent <= 100u ? p.percent : NO_PERCENT;
    if (last_mv) {
        open_now.sum += last_mv;
        ++open_now.n;
        if (!open_now.low || last_mv < open_now.low) open_now.low = last_mv;
    }
    if (++open_now.seconds >= SECONDS) close_minute(now);
    if (now % 10u == 0u || !shown[atomic_load(&shown_at)][0]) show();
}

/* ---- the file ---- */
typedef struct { char *to; uint32_t used, room; } Text;
static void put(Text *t, const char *s) { while (*s && t->used < t->room) t->to[t->used++] = *s++; }
static void number(Text *t, const char *name, uint32_t v)
{
    char d[11];
    uint32_t n = sizeof d - 1u;
    d[n] = 0;
    do d[--n] = (char)('0' + v % 10u); while (v /= 10u);
    put(t, name); put(t, d + n);
}
static void change(Text *t, const char *name, int32_t v) { put(t, name); number(t, v < 0 ? "-" : "", v < 0 ? (uint32_t)-v : (uint32_t)v); }
/* thousandths of the time, as a percentage */
static void share(Text *t, const char *name, uint32_t ms, uint32_t min)
{
    const uint32_t v = min ? ms / (min * 60u) : 0u;
    number(t, name, v / 10u); number(t, ".", v % 10u); put(t, "%");
}
uint32_t fx_z502_power_text(uint32_t line, char *to, uint32_t room)
{
    static const char *const modes[LUT_PAIR_MODES] = {"off", "on", "check"};
    Text t = {to, 0u, room};
    const uint32_t first = minutes > KEPT ? minutes - KEPT : 0u;
    if (line == 0u) {
        number(&t, "Fenestra power 1. No current is measured, only the battery. Minutes awake ", minutes);
        number(&t, ", first minute ", begin_mv); number(&t, " mV ", begin_percent == NO_PERCENT ? 0u : begin_percent); put(&t, "%");
    } else if (line <= LUT_PAIR_MODES) {
        const Sum *s = &sums[line - 1u];
        put(&t, "Dual Core "); put(&t, modes[line - 1u]); number(&t, ": minutes ", s->minutes); number(&t, ", photos ", s->photos);
        change(&t, ", used % ", s->percent); change(&t, ", fell mV ", s->mv);
        share(&t, ", first core for the LUT ", s->first_ms, s->minutes); share(&t, ", second core ", s->second_ms, s->minutes);
    } else if (line == HEAD - 1u) {
        put(&t, "second,switch,mV,lowest mV,percent,photos,first core ms,second core ms");
    } else if (line - HEAD < minutes - first) {
        const Minute *m = &kept[(first + line - HEAD) % KEPT];
        number(&t, "", m->at_s); put(&t, ","); put(&t, modes[m->mode]); number(&t, ",", m->mv); number(&t, ",", m->low);
        if (m->percent == NO_PERCENT) put(&t, ","); else number(&t, ",", m->percent);
        number(&t, ",", m->photos); number(&t, ",", m->first_us / 1000u); number(&t, ",", m->second_us / 1000u);
    } else return 0u;
    put(&t, "\r\n");
    return t.used;
}
_Static_assert(HEAD == LUT_PAIR_MODES + 2u, "a line for each place of the switch");

#if defined(__aarch64__) && defined(FX_FREESTANDING)
/* every five minutes, or with the first minute after new photos: the camera says nothing before it is switched off */
void fx_z502_power_save(char *path)
{
    static uint32_t saved, saved_photos;
    const uint32_t photos = fx_z502_photos_made();
    if (minutes == saved || (minutes - saved < OFTEN && photos == saved_photos)) return;
    saved = minutes;
    saved_photos = photos;
    memcpy(path + 12u, "POWR", 4u);
    memcpy(path + 21u, "CSV", 3u);
    fx_z502_card_text(path, fx_z502_power_text, LINE);
}
#else
_Static_assert(LINE > 0 && OFTEN > 0, "for the camera only");
#endif
