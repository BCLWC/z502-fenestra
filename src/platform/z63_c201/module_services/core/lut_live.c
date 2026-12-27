#include "lut_live.h"
#include "color_lut.h"
#include "lut_preview.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum { STEPS = 256u, BUFFERS_MIN = 2u, BUFFERS_MAX = 3u, LINE = 64u,
       BYTES = 1024u * 688u * 3u / 2u,      /* one 3:2 picture for the viewfinder */
       SLOW_US = 15000u, SLOW_MAX = 8u };

/* Everything without _Atomic belongs to whoever holds `lock`. Nobody waits for it: a request is refused with FX_BUSY,
 * a picture is shown as it is. The lock of the photo table is never taken here, so a photo does not stop live view. */
static _Atomic uint32_t lock, drop, on;
static LutPreview *view;
static uint32_t view_of;
static uint8_t *buffer[BUFFERS_MAX];
static uint32_t buffers, turn, slow;
static _Atomic uint32_t frames, skipped, last_skip, last_size, last_us;

static void set(_Atomic uint32_t *at, uint32_t value) { atomic_store_explicit(at, value, memory_order_relaxed); }
static uint32_t get(_Atomic uint32_t *at) { return atomic_load_explicit(at, memory_order_relaxed); }
static void count(_Atomic uint32_t *at) { atomic_fetch_add_explicit(at, 1u, memory_order_relaxed); }

static void clear(void)
{
    atomic_store(&on, 0u);
    while (buffers) fx_color_lut_give(buffer[--buffers]);
    if (view) fx_color_lut_give(view);
    view = 0;
    slow = 0u;
}

static int take_lock(void)
{
    uint32_t open = 0u;
    if (!atomic_compare_exchange_strong(&lock, &open, 1u)) return 0;
    if (atomic_exchange(&drop, 0u)) clear();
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

/* ---- requests ---- */
static int memory(void)
{
    if (view) return 1;
    view = fx_color_lut_take((uint32_t)sizeof(*view));
    if (!view) return 0;
    lut_preview_begin(view);
    while (buffers < BUFFERS_MAX && (buffer[buffers] = fx_color_lut_take(BYTES + LINE - 1u))) ++buffers;
    if (buffers >= BUFFERS_MIN) return 1;
    clear();
    return 0;
}

static FxResult build(const LutTable *t, uint32_t generation)
{
    if (!t || fx_lut_live_place() != COLOR_LUT_READY) return FX_STATE;
    if (!memory()) return FX_BUDGET;
    if (view_of != generation) {
        atomic_store(&on, 0u);
        lut_preview_begin(view);
        view_of = generation;
        slow = 0u;
    }
    if (lut_preview_build(view, t, STEPS) != LUT_OK) return FX_STATE;
    if (view->done == LUT_PREVIEW_STEPS && !atomic_load(&on) && slow < SLOW_MAX) {
        set(&last_skip, COLOR_LUT_SKIP_NONE);
        atomic_store(&on, 1u);
    }
    return FX_OK;
}

FxResult fx_lut_live_call(const LutTable *t, uint32_t generation, const FxServiceRequest *q, FxServiceReply *a)
{
    ColorLutLive c;
    FxResult r = FX_OK;
    if (q->bytes != sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, sizeof(c));
    if (c.on > 1u || c.reserved) return FX_ARGUMENT;
    if (!take_lock()) return FX_BUSY;
    if (c.on) r = build(t, generation);
    else clear();
    if (r == FX_OK) {
        const ColorLutLiveStatus s = {
            .reason = fx_lut_live_place(), .on = atomic_load(&on), .built = view ? view->done : 0u, .total = LUT_PREVIEW_STEPS,
            .buffers = buffers, .frames = get(&frames), .skipped = get(&skipped), .skip = get(&last_skip),
            .last_size = get(&last_size), .last_us = get(&last_us),
        };
        memcpy(a->data, &s, sizeof(s));
        a->bytes = (uint32_t)sizeof(s);
    }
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

int fx_lut_live_frame(const LutFrame *in, LutFrame *out)
{
    const uint32_t size = in->width | in->height << 16;
    const uint64_t y_bytes = (uint64_t)in->y_stride * in->height, uv_bytes = (uint64_t)in->uv_stride * ((in->height + 1u) / 2u);
    const uint64_t uv_at = (y_bytes + LINE - 1u) & ~(uint64_t)(LINE - 1u);
    int done = 0;
    if (uv_at + uv_bytes > BYTES) { fx_lut_live_skip(COLOR_LUT_SKIP_SIZE, size); return 0; }
    if (!take_lock()) { fx_lut_live_skip(COLOR_LUT_SKIP_LOCKED, size); return 0; }
    if (atomic_load(&on)) {
        const uint32_t start = fx_color_lut_us();
        *out = *in;
        out->y = (uint8_t *)(((uintptr_t)buffer[turn % buffers] + LINE - 1u) & ~(uintptr_t)(LINE - 1u));
        out->uv = out->y + uv_at;
        fx_color_lut_sync(in->y, y_bytes);
        fx_color_lut_sync(in->uv, uv_bytes);
        done = lut_preview_frame(view, in, out) == LUT_OK;
        if (done) {
            fx_color_lut_sync(out->y, uv_at + uv_bytes);
            turn = turn + 1u < buffers ? turn + 1u : 0u;
            const uint32_t us = fx_color_lut_us() - start;
            count(&frames);
            set(&last_size, size);
            set(&last_us, us);
            set(&last_skip, COLOR_LUT_SKIP_NONE);
            /* The camera needs the time for other things: better no preview than a camera that lags. */
            slow = us > SLOW_US ? slow + 1u : 0u;
            if (slow >= SLOW_MAX) { atomic_store(&on, 0u); set(&last_skip, COLOR_LUT_SKIP_SLOW); }
        } else fx_lut_live_skip(COLOR_LUT_SKIP_SIZE, size);
    }
    open_lock();
    return done;
}
