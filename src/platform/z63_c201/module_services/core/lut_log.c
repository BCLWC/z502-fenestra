#include "lut_log.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

/* Several encoder tasks write, one request reads, nobody waits. The first word of a place is the number of its entry, and
 * 0 while the entry is being written. */
enum { WORDS = sizeof(ColorLutLogEntry) / 4u };
_Static_assert(offsetof(ColorLutLogEntry, number) == 0u && sizeof(ColorLutLogEntry) % 4u == 0u, "words, the number first");
_Static_assert(sizeof(ColorLutLogPage) <= FX_SERVICE_BYTES, "a page fits one reply");
static _Atomic uint32_t on, last, kept[COLOR_LUT_LOG_KEPT][WORDS];

int fx_lut_log_on(void) { return atomic_load_explicit(&on, memory_order_relaxed) != 0u; }
void fx_lut_log_stop(void) { atomic_store(&on, 0u); }

void fx_lut_log_add(ColorLutLogEntry *e)
{
    uint32_t w[WORDS];
    e->number = atomic_fetch_add(&last, 1u) + 1u;
    _Atomic uint32_t *const at = kept[e->number % COLOR_LUT_LOG_KEPT];
    memcpy(w, e, sizeof(w));
    atomic_store_explicit(at, 0u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    for (uint32_t i = 1u; i < WORDS; ++i) atomic_store_explicit(at + i, w[i], memory_order_relaxed);
    atomic_store_explicit(at, w[0], memory_order_release);
}

/* the number found there: `number` if `e` is that entry */
static uint32_t read(uint32_t number, ColorLutLogEntry *e)
{
    _Atomic uint32_t *const at = kept[number % COLOR_LUT_LOG_KEPT];
    uint32_t w[WORDS];
    w[0] = atomic_load_explicit(at, memory_order_acquire);
    if (w[0] != number) return w[0];
    for (uint32_t i = 1u; i < WORDS; ++i) w[i] = atomic_load_explicit(at + i, memory_order_relaxed);
    atomic_thread_fence(memory_order_acquire);
    memcpy(e, w, sizeof(w));
    return atomic_load_explicit(at, memory_order_relaxed);
}

FxResult fx_lut_log_call(const FxServiceRequest *q, FxServiceReply *a)
{
    ColorLutLog c;
    if (q->bytes != sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, sizeof(c));
    if (c.on > 1u) return FX_ARGUMENT;
    atomic_store(&on, c.on);
    const uint32_t end = atomic_load(&last);
    ColorLutLogPage p = {.on = c.on, .next = c.from && c.from <= end ? c.from : end + 1u};
    if (end + 1u - p.next > COLOR_LUT_LOG_KEPT) {
        p.lost = end + 1u - p.next - COLOR_LUT_LOG_KEPT;
        p.next += p.lost;
    }
    for (; p.next <= end && p.count < COLOR_LUT_LOG_PAGE; ++p.next) {
        const uint32_t found = read(p.next, p.entry + p.count);
        if (found == p.next) ++p.count;
        else if (found > p.next) ++p.lost;      /* a newer one has taken its place meanwhile */
        else break;                             /* not complete yet: the next request begins with it */
    }
    a->bytes = (uint32_t)(offsetof(ColorLutLogPage, entry) + p.count * sizeof(p.entry[0]));
    memcpy(a->data, &p, a->bytes);
    return FX_OK;
}
