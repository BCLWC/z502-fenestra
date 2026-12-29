#include "lut_live.h"
#include "color_lut.h"
#include "lut_preview.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum { STEPS = 256u, BUFFERS_MIN = 2u, BUFFERS_MAX = 3u, LINE = 64u,
       BYTES = 1024u * 688u * 3u / 2u,      /* one 3:2 picture for the viewfinder */
       WINDOW_US = 1000000u, GAP_US = 250000u, LOAD_MAX = 40u,      /* percent of the time, for one second */
       REPLACED_US = 100000u, UNSEEN_US = 300000u };

/* Everything without _Atomic belongs to whoever holds `lock`. Nobody waits for it: a request is refused with FX_BUSY,
 * a picture is shown as it is. The lock of the photo table is never taken here, so a photo does not stop live view. */
static _Atomic uint32_t lock, drop, on;
static LutPreview *view;
static uint32_t view_of, slow_of;           /* generations; slow_of: the camera had no time for this one */
static uint8_t *buffer[BUFFERS_MAX];
static uint32_t turn, first, last, busy;    /* first: start of the second that is measured; last: of the last picture */
static _Atomic uint32_t buffers;            /* only the holder of `lock` changes it */
/* The display takes a picture some time after it was handed over, and shows it until the next one. So buffers are not
 * given back at once: `leaving` is set, and `shown` and `after` tell when they are no longer needed. */
static _Atomic uint32_t leaving, shown, after;
/* The buffers are for one screen at a time. The camera changes between monitor and viewfinder while the old one still
 * shows a buffer, so the new one gets the camera's own pictures until nobody can be looking at them. */
static _Atomic uint32_t screen;
static _Atomic uint32_t frames, skipped, last_skip, last_size, last_us;

static void set(_Atomic uint32_t *at, uint32_t value) { atomic_store_explicit(at, value, memory_order_relaxed); }
static uint32_t get(_Atomic uint32_t *at) { return atomic_load_explicit(at, memory_order_relaxed); }
static void count(_Atomic uint32_t *at) { atomic_fetch_add_explicit(at, 1u, memory_order_relaxed); }

/* nothing on the screen any more: the camera's own picture came after it, or live view has stopped */
static int unused(void)
{
    const uint32_t us = fx_color_lut_us() - get(&shown);
    return us >= UNSEEN_US || (us >= REPLACED_US && get(&after));
}

static void give_buffers(void)
{
    if (!unused()) return;
    while (get(&buffers)) {
        const uint32_t left = get(&buffers) - 1u;
        set(&buffers, left);
        fx_color_lut_give(buffer[left]);
    }
    atomic_store(&leaving, 0u);
}

static void clear(void)
{
    atomic_store(&on, 0u);
    if (view) fx_color_lut_give(view);
    view = 0;
    if (!get(&buffers)) return;
    atomic_store(&leaving, 1u);
    give_buffers();
}

static int take_lock(void)
{
    uint32_t open = 0u;
    if (!atomic_compare_exchange_strong(&lock, &open, 1u)) return 0;
    if (atomic_exchange(&drop, 0u)) clear();
    else if (atomic_load(&leaving)) give_buffers();
    return 1;
}

static void open_lock(void)
{
    do atomic_store(&lock, 0u); while (atomic_load(&drop) && take_lock());
}

void fx_lut_live_pause(void) { atomic_store(&on, 0u); }

void fx_lut_live_stop(void)
{
    atomic_store(&on, 0u);
    atomic_store(&drop, 1u);
    if (take_lock()) open_lock();
}

int fx_lut_live_leaving(void) { return atomic_load(&drop) || atomic_load(&leaving); }

void fx_lut_live_tick(void)
{
    if (fx_lut_live_leaving() && take_lock()) open_lock();
}

void fx_lut_live_replaced(uint32_t on_screen)
{
    if (on_screen == get(&screen)) set(&after, 1u);
    fx_lut_live_tick();
}

/* ---- requests ---- */
static int memory(void)
{
    if (view) return 1;
    view = fx_color_lut_take((uint32_t)sizeof(*view));
    if (!view) return 0;
    lut_preview_begin(view);
    atomic_store(&leaving, 0u);             /* those that are still there will do */
    while (get(&buffers) < BUFFERS_MAX && (buffer[get(&buffers)] = fx_color_lut_take(BYTES + LINE - 1u))) count(&buffers);
    if (get(&buffers) >= BUFFERS_MIN) return 1;
    clear();
    return 0;
}

static FxResult build(const LutTable *t, uint32_t generation)
{
    if (!t || fx_lut_live_place() != COLOR_LUT_READY) return FX_STATE;
    if (slow_of == generation) { set(&last_skip, COLOR_LUT_SKIP_SLOW); return FX_OK; }
    if (!memory()) return FX_BUDGET;
    if (view_of != generation) {
        atomic_store(&on, 0u);
        lut_preview_begin(view);
        view_of = generation;
    }
    if (lut_preview_build(view, t, STEPS) != LUT_OK) return FX_STATE;
    if (view->done == LUT_PREVIEW_STEPS && !atomic_load(&on)) {
        set(&last_skip, COLOR_LUT_SKIP_NONE);
        first = last = fx_color_lut_us();
        busy = 0u;
        atomic_store(&on, 1u);
    }
    return FX_OK;
}

static void answer(FxServiceReply *a, uint32_t is_on, uint32_t built)
{
    const ColorLutLiveStatus s = {
        .reason = fx_lut_live_place(), .on = is_on, .built = built, .total = LUT_PREVIEW_STEPS, .buffers = get(&buffers),
        .frames = get(&frames), .skipped = get(&skipped), .skip = get(&last_skip),
        .last_size = get(&last_size), .last_us = get(&last_us),
    };
    memcpy(a->data, &s, sizeof(s));
    a->bytes = (uint32_t)sizeof(s);
}

FxResult fx_lut_live_call(const LutTable *t, uint32_t generation, const FxServiceRequest *q, FxServiceReply *a)
{
    ColorLutLive c;
    FxResult r = FX_OK;
    if (q->bytes != sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, sizeof(c));
    if (c.on > 1u || c.reserved) return FX_ARGUMENT;
    /* Nothing to do, only a question. Without the lock, or a picture could miss the table because of it. While it is on
     * it is the table in use: COMMIT ends it, and no COMMIT can come during this request. */
    if (c.on && t && atomic_load(&on)) { answer(a, 1u, LUT_PREVIEW_STEPS); return FX_OK; }
    if (!take_lock()) return FX_BUSY;
    if (c.on) r = build(t, generation);
    else { clear(); slow_of = 0u; }
    if (r == FX_OK) answer(a, atomic_load(&on), view ? view->done : 0u);
    open_lock();
    return r;
}

/* ---- pictures ---- */
int fx_lut_live_on(void) { return atomic_load(&on) != 0u; }

void fx_lut_live_skip(uint32_t why, uint32_t size)
{
    count(&skipped);
    set(&last_skip, why);
    set(&last_size, size);
}

/* The camera needs the time for other things: better no preview than a camera that lags. */
static int too_slow(uint32_t now)
{
    const uint32_t us = now - first;
    int slow = 0;
    if (now - last <= GAP_US && us < WINDOW_US) return 0;
    if (now - last <= GAP_US) slow = (uint64_t)busy * 100u > (uint64_t)us * LOAD_MAX;
    first = now;
    busy = 0u;
    return slow;
}

int fx_lut_live_frame(uint32_t on_screen, const LutFrame *in, LutFrame *out)
{
    const uint32_t size = in->width | in->height << 16;
    const uint64_t y_bytes = (uint64_t)in->y_stride * in->height, uv_bytes = (uint64_t)in->uv_stride * ((in->height + 1u) / 2u);
    const uint64_t uv_at = (y_bytes + LINE - 1u) & ~(uint64_t)(LINE - 1u);
    int done = 0;
    if (uv_at + uv_bytes > BYTES) { fx_lut_live_skip(COLOR_LUT_SKIP_SIZE, size); return 0; }
    if (!take_lock()) { fx_lut_live_skip(COLOR_LUT_SKIP_LOCKED, size); return 0; }
    const uint32_t start = fx_color_lut_us();
    if (on_screen != get(&screen)) {
        if (get(&frames) && start - get(&shown) < UNSEEN_US) { open_lock(); return 0; }
        set(&screen, on_screen);
    }
    if (atomic_load(&on) && too_slow(start)) {
        clear();
        slow_of = view_of;
        fx_lut_live_skip(COLOR_LUT_SKIP_SLOW, size);
    } else if (atomic_load(&on)) {
        last = start;
        *out = *in;
        out->y = (uint8_t *)(((uintptr_t)buffer[turn % get(&buffers)] + LINE - 1u) & ~(uintptr_t)(LINE - 1u));
        out->uv = out->y + uv_at;
        fx_color_lut_sync(in->y, y_bytes);
        fx_color_lut_sync(in->uv, uv_bytes);
        done = lut_preview_frame(view, in, out) == LUT_OK;
        if (done) {
            fx_color_lut_sync(out->y, uv_at + uv_bytes);
            turn = turn + 1u < get(&buffers) ? turn + 1u : 0u;
            const uint32_t end = fx_color_lut_us(), us = end - start;
            busy += us;
            set(&shown, end);
            set(&after, 0u);
            count(&frames);
            set(&last_size, size);
            set(&last_us, us);
            set(&last_skip, COLOR_LUT_SKIP_NONE);
        } else fx_lut_live_skip(COLOR_LUT_SKIP_SIZE, size);
    }
    open_lock();
    return done;
}
