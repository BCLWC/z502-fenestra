/* See lut_pair.h.
 *
 * `job` is the number of the open picture, or 0. The helper says `inside` before it looks at `job`, and the first core closes
 * `job` before it looks at `inside`: one of the two always sees the other. A picture is only opened while the helper is out,
 * so a helper that comes late finds either nothing or the picture of now, never the pieces of an older one.
 *
 * The LUT and other jobs come from different tasks. Who sets `run_busy` owns `both`, `total` and the open entry until they
 * clear it again, and nobody else writes to them. For the LUT that is from picture() to end(), which `lut_owns` remembers. */
#include "lut_pair.h"
#include "color_lut.h"
#include "../lut_probe.h"
#include <stdatomic.h>

#ifndef LUT_PAIR_PIXELS
#define LUT_PAIR_PIXELS 1000000u               /* a smaller picture is done before it is worth it */
#endif
enum { ROWS_MAX = 8u, BAND = 16u, TRUST = 256u, SAMPLE = 64u,
       PHOTO = 5000000u, STEADY_US = 600000u,  /* the pixels of a photo, not of its smaller pictures; it takes 0.42 s */
       PATIENCE_US = 1000u,                     /* for a piece the helper is at: to do it again takes less than half of it */
       SPIN_US = 1000u, LEAVE_TICKS = 20u, LATE_MAX = 3u, SPINS = 4000u };

static _Alignas(64) struct {
    _Atomic uint32_t job, inside, ends, refused, came, came_at, full[LUT_PAIR_SLOTS];
    const LutFine *fine;
    _Alignas(16) uint8_t ctx[LUT_PAIR_CTX];     /* a copy: a late helper still reads it when the caller has returned */
    LutPairRowsFn fn;
    void (*on_band)(void);
    LutFrame frame;
    uint32_t rows, pieces, core, has_c, ro_count;
    uint64_t planes[2], table, own, ro_hash[LUT_PAIR_MAX_RO];
    LutPairSpan ro[LUT_PAIR_MAX_RO];
} both;
static _Atomic uint32_t mode, broken, steady, busy_us, run_busy;
static _Atomic(LutPairRoom *) room;
static _Atomic uint32_t lent;                   /* the job whose memory the helper still had when it was given back, or 0 */
static uint32_t lut_owns;                       /* only the holder of the lock of the LUT */
static uint32_t number;                         /* from here on only the owner of `run_busy` */
static LutPairCount total;
static LutPairEntry entry[LUT_PAIR_KEPT];
static _Atomic uint32_t entries;

void fx_lut_pair_mode_set(uint32_t to) { atomic_store(&mode, to < LUT_PAIR_MODES ? to : LUT_PAIR_OFF); }
uint32_t fx_lut_pair_mode(void) { return atomic_load(&mode); }
int fx_lut_pair_broken(void) { return atomic_load(&broken) != 0u; }
int fx_lut_pair_steady(void) { return atomic_load(&steady) && atomic_load(&mode) == LUT_PAIR_ON && !atomic_load(&broken); }
uint32_t fx_lut_pair_busy_us(void) { return atomic_load(&busy_us); }
void fx_lut_pair_ready(LutPairRoom *r) { atomic_store(&room, r); }
uint32_t fx_lut_pair_entries(LutPairCount *n) { *n = total; return atomic_load(&entries); }
const LutPairEntry *fx_lut_pair_entry(uint32_t i) { return &entry[i % LUT_PAIR_KEPT]; }

int fx_lut_pair_quiet(void) { return !atomic_load(&both.inside); }
int fx_lut_pair_leave(void)
{
    const uint32_t from = fx_color_lut_us();
    while (!fx_lut_pair_quiet() && fx_color_lut_us() - from < SPIN_US) fx_lut_pair_pause();
    for (uint32_t i = 0u; i < LEAVE_TICKS && !fx_lut_pair_quiet(); ++i) if (!fx_color_lut_wait()) break;
    return fx_lut_pair_quiet();
}

/* ---- pieces ---- */
/* The first piece nobody has, and from bit 16 the end of them. The next one from the top or from the bottom, or `pieces` */
static uint32_t claim(int top)
{
    uint32_t e = atomic_load(&both.ends);
    for (;;) {
        const uint32_t low = e & 0xffffu, high = e >> 16;
        if (low >= high) return both.pieces;
        if (atomic_compare_exchange_weak(&both.ends, &e, top ? (low + 1u) | high << 16 : low | (high - 1u) << 16))
            return top ? low : high - 1u;
    }
}
static uint32_t rows_of(uint32_t p)
{
    const uint32_t from = p * both.rows, left = both.frame.height - from;
    return left < both.rows ? left : both.rows;
}

static uint64_t load8(const uint8_t *p) { uint64_t v; __builtin_memcpy(&v, __builtin_assume_aligned(p, 8), 8); return v; }
static void store8(uint8_t *p, uint64_t v) { __builtin_memcpy(__builtin_assume_aligned(p, 8), &v, 8); }

/* When the first core has given a piece up it changes these rows, perhaps while the helper still copies them. What the
 * helper has then is a mixture that nobody looks at any more: that is known, so the thread sanitizer need not tell. */
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define COPY_BYTES 1                            /* load8 and store8 would still tell */
__attribute__((no_sanitize("thread")))
#endif
#endif
#ifndef COPY_BYTES
#define COPY_BYTES 0
#endif
static void copy(uint8_t *to, const uint8_t *from, uint32_t bytes)
{
    uint32_t i = 0u;
    if (!COPY_BYTES && !(((uintptr_t)to | (uintptr_t)from) & 7u))
        for (; i + 32u <= bytes; i += 32u) {
            const uint64_t a = load8(from + i), b = load8(from + i + 8u), c = load8(from + i + 16u), d = load8(from + i + 24u);
            store8(to + i, a); store8(to + i + 8u, b); store8(to + i + 16u, c); store8(to + i + 24u, d);
        }
    for (; i < bytes; ++i) to[i] = from[i];
}
static int same(const uint8_t *a, const uint8_t *b, uint32_t bytes)
{
    uint32_t i = 0u;
    if (!(((uintptr_t)a | (uintptr_t)b) & 7u))
        for (; i + 8u <= bytes; i += 8u)
            if (load8(a + i) != load8(b + i)) return 0;
    for (; i < bytes; ++i) if (a[i] != b[i]) return 0;
    return 1;
}
/* rows in a buffer: all of Y, then (when has_c) all of the chroma, without gaps */
static LutFrame in_slot(uint32_t k, uint32_t rows)
{
    const uint32_t w = both.frame.width;
    uint8_t *at = atomic_load_explicit(&room, memory_order_relaxed)->slot[k];
    return (LutFrame){.y = at, .uv = both.has_c ? at + (size_t)rows * w : 0,
                      .y_stride = w, .uv_stride = both.has_c ? w : 0u,
                      .width = w, .height = rows, .flags = both.frame.flags};
}
static LutFrame in_picture(uint32_t p)
{
    LutFrame f = both.frame;
    f.y += (size_t)p * both.rows * f.y_stride;
    if (both.has_c) f.uv += (size_t)p * both.rows * f.uv_stride;
    f.height = rows_of(p);
    return f;
}
static void copy_rows(const LutFrame *to, const LutFrame *from)
{
    for (uint32_t i = 0u; i < to->height; ++i) {
        copy(to->y + (size_t)i * to->y_stride, from->y + (size_t)i * from->y_stride, to->width);
        if (both.has_c) copy(to->uv + (size_t)i * to->uv_stride, from->uv + (size_t)i * from->uv_stride, to->width);
    }
}

/* ---- the helper ---- */
static int open_still(uint32_t now) { return atomic_load(&both.job) == now; }

/* the first core has taken what was in this buffer */
static int is_free(uint32_t k, uint32_t now)
{
    for (uint32_t i = 1u; atomic_load_explicit(&both.full[k], memory_order_acquire); ++i) {
        if (!open_still(now)) return 0;
        if (i % SPINS) fx_lut_pair_pause();
        else if (!fx_color_lut_wait()) return 0;
    }
    return 1;
}
/* what the first core has written down, seen from here */
static int sees_the_same(void)
{
    const LutFrame *f = &both.frame;
    if (fx_lut_pair_shared(&both, sizeof(both)) != both.own) return 0;
    if (fx_lut_pair_shared(f->y, (uint64_t)f->y_stride * f->height) != both.planes[0]) return 0;
    if (both.has_c && fx_lut_pair_shared(f->uv, (uint64_t)f->uv_stride * f->height) != both.planes[1]) return 0;
    if (!both.fn) return fx_lut_pair_shared(both.fine, sizeof(*both.fine)) == both.table;
    for (uint32_t i = 0u; i < both.ro_count; ++i)
        if (both.ro[i].bytes && fx_lut_pair_shared(both.ro[i].ptr, both.ro[i].bytes) != both.ro_hash[i]) return 0;
    return 1;
}
static int run_piece(const LutFrame *f, uint32_t first_row, uint32_t n)
{
    if (!both.fn) return lut_fine_rows(both.fine, f, 0u, n) == LUT_OK;
    return both.fn(both.ctx, f->y, both.has_c ? f->uv : 0, f->y_stride, f->uv_stride, f->width, first_row, n);
}
static void help(uint32_t now)
{
    if (fx_lut_pair_core() == both.core) { atomic_store(&both.refused, LUT_PAIR_NO_HELPER); return; }
    if (!sees_the_same()) { atomic_store(&both.refused, LUT_PAIR_MEMORY); return; }
    atomic_store(&both.came_at, fx_color_lut_us());
    atomic_store(&both.came, 1u);
    for (uint32_t k = 0u; is_free(k, now) && open_still(now); k = (k + 1u) % LUT_PAIR_SLOTS) {
        const uint32_t p = claim(0);
        if (p == both.pieces) return;
        const LutFrame from = in_picture(p), to = in_slot(k, from.height);
        copy_rows(&to, &from);
        if (!open_still(now) || !run_piece(&to, p * both.rows, to.height)) return;
        atomic_store_explicit(&both.full[k], p + 1u, memory_order_release);
    }
}
void fx_lut_pair_help(void)
{
    atomic_store(&both.inside, 1u);
    const uint32_t now = atomic_load(&both.job);
    if (now) {
        const uint32_t from = fx_color_lut_us();
        help(now);
        atomic_fetch_add(&busy_us, fx_color_lut_us() - from);
    }
    atomic_store(&both.inside, 0u);
}

/* ---- the first core ---- */
static void mine(uint32_t p)
{
    const uint32_t first = p * both.rows, n = rows_of(p);
    if (!both.fn) (void)lut_fine_rows(both.fine, &both.frame, first, first + n);
    else (void)both.fn(both.ctx, both.frame.y + (size_t)first * both.frame.y_stride,
                       both.has_c ? both.frame.uv + (size_t)first * both.frame.uv_stride : 0,
                       both.frame.y_stride, both.frame.uv_stride, both.frame.width, first, n);
}

/* The next piece of the helper, if it is ready. They come in their order: from the last one up, one buffer after the other. */
static int take_one(LutPairEntry *e, int all)
{
    const uint32_t k = e->helped % LUT_PAIR_SLOTS, p = both.pieces - 1u - e->helped;
    if (atomic_load_explicit(&both.full[k], memory_order_acquire) != p + 1u) return 0;
    const LutFrame to = in_picture(p), from = in_slot(k, to.height);
    if (all || atomic_load(&broken) || e->helped % SAMPLE == 0u) {
        mine(p);                                /* this is what stays in the picture */
        ++e->checked;
        int fine = 1;
        for (uint32_t i = 0u; fine && i < to.height; ++i)
            fine = same(to.y + (size_t)i * to.y_stride, from.y + (size_t)i * from.y_stride, to.width) &&
                   (!both.has_c || same(to.uv + (size_t)i * to.uv_stride, from.uv + (size_t)i * from.uv_stride, to.width));
        if (!fine) { ++e->wrong; atomic_store(&broken, 1u); }
    } else copy_rows(&to, &from);
    ++e->helped;
    atomic_store_explicit(&both.full[k], 0u, memory_order_release);
    return 1;
}

static uint32_t open_common(const LutFine *fine, const LutPairJob *job, const LutFrame *f)
{
    if (atomic_load(&broken)) return LUT_PAIR_WRONG;
    if (!atomic_load(&room)) return LUT_PAIR_NO_HELPER;
    if (total.late >= LATE_MAX || !fx_lut_pair_quiet()) return LUT_PAIR_INSIDE;
    atomic_store(&lent, 0u);
    const uint32_t has_c = job ? (job->c != 0) : 1u;
    const uint32_t row_bytes = has_c ? (2u * f->width) : f->width;
    const uint32_t most = LUT_PAIR_SLOT / row_bytes;
    both.fine = fine;
    if (job) copy(both.ctx, job->ctx, job->ctx_bytes);
    both.fn = job ? job->fn : 0;
    both.on_band = job ? job->on_band : fx_lut_probe_band;
    both.frame = *f;
    both.has_c = has_c;
    both.rows = most < ROWS_MAX ? most : ROWS_MAX;
    both.pieces = (f->height + both.rows - 1u) / both.rows;
    both.core = fx_lut_pair_core();
    both.own = fx_lut_pair_shared(&both, sizeof(both));
    both.planes[0] = fx_lut_pair_shared(f->y, (uint64_t)f->y_stride * f->height);
    both.planes[1] = has_c ? fx_lut_pair_shared(f->uv, (uint64_t)f->uv_stride * f->height) : 1u;
    both.table = job ? 1u : fx_lut_pair_shared(fine, sizeof(*fine));
    both.ro_count = job ? job->ro_count : 0u;
    if (!both.own || !both.planes[0] || !both.planes[1] || !both.table ||
        !fx_lut_pair_shared(atomic_load(&room), sizeof(LutPairRoom)))
        return LUT_PAIR_MEMORY;
    for (uint32_t i = 0u; i < both.ro_count; ++i) {
        both.ro[i] = job->ro[i];
        both.ro_hash[i] = both.ro[i].bytes ? fx_lut_pair_shared(both.ro[i].ptr, both.ro[i].bytes) : 1u;
        if (!both.ro_hash[i]) return LUT_PAIR_MEMORY;
    }
    for (uint32_t k = 0u; k < LUT_PAIR_SLOTS; ++k) atomic_store(&both.full[k], 0u);
    atomic_store(&both.ends, both.pieces << 16);
    atomic_store(&both.refused, 0u);
    atomic_store(&both.came, 0u);
    if (!++number) ++number;
    atomic_store(&both.job, number);
    return LUT_PAIR_BOTH;
}

static int drive(const LutFine *fine, const LutPairJob *job, const LutFrame *f)
{
    const uint32_t with = atomic_load(&mode);
    LutPairEntry *e = &entry[atomic_load(&entries) % LUT_PAIR_KEPT];
    e->open = 0u;
    *e = (LutPairEntry){.size = f->width | f->height << 16, .start_us = fx_color_lut_us(), .mode = (uint8_t)with, .open = 1u, .left = 1u};
    e->why = (uint8_t)open_common(fine, job, f);
    if (e->why) return 0;
    fx_lut_pair_wake();
    e->pieces = (uint16_t)both.pieces;
    const int all = with == LUT_PAIR_CHECK || total.checked < TRUST;    /* the first ones in any case, before anything is believed */
    uint32_t p, row = 0u;
    while ((p = claim(1)) != both.pieces) {
        if (both.on_band && p * both.rows >= row) { both.on_band(); row += BAND; }
        mine(p);
        while (take_one(e, all)) {}
        if (atomic_load(&broken) || atomic_load(&mode) != with) atomic_store(&both.job, 0u);
    }
    /* what is left has the helper. It is at one piece at the most, the others are ready */
    const uint32_t end = atomic_load(&both.ends) >> 16, from = fx_color_lut_us();
    while (both.pieces - e->helped > end) {
        if (take_one(e, all)) continue;
        if (!atomic_load(&both.job) || fx_color_lut_us() - from >= PATIENCE_US) break;
        fx_lut_pair_pause();
    }
    e->waited_us = fx_color_lut_us() - from;
    atomic_store(&both.job, 0u);
    for (p = end; p < both.pieces - e->helped; ++p) { mine(p); ++e->back; }
    e->left = (uint8_t)fx_lut_pair_leave();
    if (!e->left) ++total.late;
    if (atomic_load(&both.came)) e->came_us = atomic_load(&both.came_at) - e->start_us;
    else e->why = (uint8_t)(atomic_load(&both.refused) ? atomic_load(&both.refused) : LUT_PAIR_NEVER_CAME);
    return 1;
}

static LutPairEntry *open_entry(void) { return &entry[atomic_load(&entries) % LUT_PAIR_KEPT]; }

/* only the owner of `run_busy`, which is free after it */
static void close_entry(uint32_t all_us)
{
    LutPairEntry *e = open_entry();
    e->open = 0u;
    e->all_us = all_us;
    ++total.pictures;
    if (e->why == LUT_PAIR_BOTH) ++total.both;
    ++total.why[e->why];
    total.pieces += e->pieces;
    total.helped += e->helped;
    total.back += e->back;
    total.checked += e->checked;
    total.wrong += e->wrong;
    if (e->waited_us > total.longest_us) total.longest_us = e->waited_us;
    atomic_fetch_add(&entries, 1u);
    atomic_store(&run_busy, 0u);
}

void fx_lut_pair_drop(void)
{
    if (!lut_owns) return;
    lut_owns = 0u;
    open_entry()->open = 0u;
    atomic_store(&run_busy, 0u);
}

int fx_lut_pair_picture(const LutFine *fine, const LutFrame *f)
{
    const uint32_t with = atomic_load(&mode);
    fx_lut_pair_drop();
    if (!with || !fine || (f->flags & LUT_FRAME_420) || !f->width || f->width > LUT_PAIR_SLOT / 2u ||
        (uint64_t)f->width * f->height < LUT_PAIR_PIXELS) return 0;
    if (atomic_exchange(&run_busy, 1u)) {
        if ((uint64_t)f->width * f->height >= PHOTO) atomic_store(&steady, 0u);     /* this photo has one core */
        return 0;
    }
    lut_owns = 1u;
    return drive(fine, 0, f);
}

void fx_lut_pair_end(uint32_t all_us)
{
    if (!lut_owns) return;                      /* it may be the job of another task that is open now */
    lut_owns = 0u;
    const LutPairEntry *e = open_entry();
    if ((e->size & 65535u) * (e->size >> 16) >= PHOTO)
        atomic_store(&steady, (uint32_t)(e->why == LUT_PAIR_BOTH && e->left && !e->wrong && all_us < STEADY_US));
    close_entry(all_us);
}

int fx_lut_pair_run(const LutPairJob *job)
{
    const uint32_t with = atomic_load(&mode);
    if (!with || !job || !job->fn || !job->y || !job->width || !job->height || job->ro_count > LUT_PAIR_MAX_RO) return 0;
    if (job->ctx_bytes > LUT_PAIR_CTX || !job->ctx != !job->ctx_bytes) return 0;
    const uint32_t row_bytes = job->c ? (2u * job->width) : job->width;
    const uint32_t min_px = job->min_pixels ? job->min_pixels : LUT_PAIR_PIXELS;
    if (row_bytes > LUT_PAIR_SLOT || (uint64_t)job->width * job->height < min_px) return 0;
    if (atomic_exchange(&run_busy, 1u)) return 0;
    const LutFrame f = {.y = job->y, .uv = job->c, .y_stride = job->y_stride, .uv_stride = job->c_stride,
                        .width = job->width, .height = job->height, .flags = 0u};
    const uint32_t from = fx_color_lut_us();
    const int done = drive(0, job, &f);
    if (done && !fx_lut_pair_quiet()) atomic_store(&lent, number);
    close_entry(fx_color_lut_us() - from);
    return done;
}

int fx_lut_pair_run_left(void)
{
    uint32_t late = atomic_load(&lent);
    if (!late) return 1;
    if (!fx_lut_pair_quiet()) return 0;
    (void)atomic_compare_exchange_strong(&lent, &late, 0u);     /* not that of a job which was opened meanwhile */
    return 1;
}
