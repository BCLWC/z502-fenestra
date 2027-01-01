#include "raw_precapture.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum { RP_FREE = 0u, RP_ADMITTED, RP_KEPT, RP_RESTORED };
enum { RP_LEDGER_MAX = 256u, RP_ADMITTED_TTL_MS = 60000u, RP_RESTORED_TTL_MS = 60000u, RP_KEPT_REUSE_MS = 200u };

typedef struct {
    uint64_t m, r, e, stamp_ms;
    uint32_t state, site;
} LedgerEntry;

static _Atomic uint32_t s_enabled, s_burst_mode, s_inflight, s_lock;
static LedgerEntry s_ledger[RP_LEDGER_MAX];
static uint32_t s_marks, s_keeps, s_restores, s_fills, s_rejects, s_mark_sites;

static uint64_t s_irq;                  /* the holder's interrupt mask, protected by s_lock */

/* Capture tasks, the loader tick and module workers share the ledger. Interrupts stay masked on the holder's core,
 * so a higher-priority task there cannot preempt it and then spin on the lock forever. Every section is a bounded
 * pass over the ledger and calls nothing in the camera. */
#if defined(__aarch64__) && defined(FX_FREESTANDING)
static inline uint64_t irq_mask(void)
{
    uint64_t was;
    __asm__ volatile("mrs %0, daif; msr daifset, #3" : "=r"(was) : : "memory");
    return was;
}
static inline void irq_restore(uint64_t was) { __asm__ volatile("msr daif, %0" : : "r"(was) : "memory"); }
#else
static inline uint64_t irq_mask(void) { return 0u; }
static inline void irq_restore(uint64_t was) { (void)was; }
#endif

static void lock_ledger(void)
{
    const uint64_t was = irq_mask();
    uint32_t expected = 0u;
    while (!atomic_compare_exchange_weak_explicit(&s_lock, &expected, 1u,
                                                  memory_order_acquire, memory_order_relaxed))
        expected = 0u;
    s_irq = was;
}

static void unlock_ledger(void)
{
    const uint64_t was = s_irq;
    atomic_store_explicit(&s_lock, 0u, memory_order_release);
    irq_restore(was);
}

static uint32_t ledger_size(void)
{
    const uint32_t n = fx_raw_precapture_limits.ledger;
    return n > RP_LEDGER_MAX ? RP_LEDGER_MAX : n;
}

static LedgerEntry *lookup(uint64_t m)
{
    const uint32_t n = ledger_size();
    for (uint32_t i = 0u; i < n; ++i)
        if (s_ledger[i].state != RP_FREE && s_ledger[i].m == m) return &s_ledger[i];
    return 0;
}

static void count_inflight(void)
{
    const uint32_t n = ledger_size();
    uint32_t busy = 0u;
    for (uint32_t i = 0u; i < n; ++i)
        if (s_ledger[i].state != RP_FREE) ++busy;
    atomic_store_explicit(&s_inflight, busy, memory_order_release);
}

/* Never displace an admitted, kept or restored frame to make room. When every entry is owed completion the
 * caller rejects the new admission and runs the stock path; dropping another frame's ledger record here would
 * later make its keep/restore/fill look foreign and hand it back to stock half converted. */
static LedgerEntry *claim(uint64_t m)
{
    (void)m;
    const uint32_t n = ledger_size();
    for (uint32_t i = 0u; i < n; ++i) {
        if (s_ledger[i].state == RP_FREE) return &s_ledger[i];
    }
    return 0;
}

int fx_raw_precapture_wanted(uint32_t mode)
{
    const FxRawPrecaptureLimits *l = &fx_raw_precapture_limits;
    if (!atomic_load_explicit(&s_enabled, memory_order_acquire) || !mode) return 0;
    return mode == l->modes[0] || mode == l->modes[1];
}

int fx_raw_precapture_busy(void) { return atomic_load_explicit(&s_inflight, memory_order_acquire) != 0u; }

uint32_t fx_raw_precapture_burst_mode(void)
{
    return atomic_load_explicit(&s_burst_mode, memory_order_acquire);
}

void fx_raw_precapture_stop(void)
{
    atomic_store_explicit(&s_enabled, 0u, memory_order_release);
    atomic_store_explicit(&s_burst_mode, RAW_PRECAPTURE_BURST_STOCK, memory_order_release);
}

int fx_raw_precapture_mark(const FxRawPrecaptureMark *in)
{
    const FxRawPrecaptureLimits *l = &fx_raw_precapture_limits;
    if (!in || !fx_raw_precapture_wanted(in->mode)) return 0;
    const uint32_t ok = fx_raw_precapture_place() == RAW_PRECAPTURE_READY && in->readable && in->m &&
                        in->site < RAW_PRECAPTURE_SITES && in->kind == l->kind_ok &&
                        in->qual == l->qual_idle && in->q == in->m + l->q_offset;
    const uint64_t now_ms = fx_raw_precapture_clock_ms();
    lock_ledger();
    LedgerEntry *e = in->m ? lookup(in->m) : 0;
    if (!ok || (e && e->state == RP_KEPT && (uint64_t)(now_ms - e->stamp_ms) < RP_KEPT_REUSE_MS)) {
        s_rejects += 1u;
        unlock_ledger();
        return 0;
    }
    if (e && e->state == RP_ADMITTED) {
        e->site = in->site;
        e->stamp_ms = now_ms;
    } else {
        if (e) e->state = RP_FREE;      /* a restored or orphaned still whose request M has been reused */
        e = claim(in->m);
        if (!e) {
            s_rejects += 1u;
            unlock_ledger();
            return 0;
        }
        e->m = in->m;
        e->r = 0u;
        e->e = 0u;
        e->state = RP_ADMITTED;
        e->site = in->site;
        e->stamp_ms = now_ms;
        count_inflight();
    }
    s_marks += 1u;
    s_mark_sites |= 1u << in->site;
    unlock_ledger();
    return 1;
}

int fx_raw_precapture_keep(const FxRawPrecaptureFrame *in)
{
    const FxRawPrecaptureLimits *l = &fx_raw_precapture_limits;
    if (!in) return 0;
    const uint32_t wanted = (uint32_t)fx_raw_precapture_wanted(in->mode);
    lock_ledger();
    LedgerEntry *e = (in->readable && in->m) ? lookup(in->m) : 0;
    if (e && e->state == RP_KEPT && e->r == in->r && in->frame && e->e == in->frame) {
        unlock_ledger();
        return 1;                       /* the same frame asked to be kept again */
    }
    const uint32_t ok = e && e->state == RP_ADMITTED && in->readable && in->r &&
                        in->kind == l->kind_ok && in->qual == l->qual_idle && in->raw_member &&
                        in->records <= l->records_max && in->frame && in->slot == in->frame;
    if (!ok) {
        s_rejects += wanted;
        unlock_ledger();
        return 0;
    }
    e->state = RP_KEPT;
    e->r = in->r;
    e->e = in->frame;
    e->stamp_ms = fx_raw_precapture_clock_ms();
    s_keeps += 1u;
    unlock_ledger();
    return 1;
}

uint64_t fx_raw_precapture_restore(const FxRawPrecaptureFrame *in)
{
    const FxRawPrecaptureLimits *l = &fx_raw_precapture_limits;
    if (!in) return 0u;
    const uint32_t wanted = (uint32_t)fx_raw_precapture_wanted(in->mode);
    lock_ledger();
    LedgerEntry *e = (in->readable && in->m) ? lookup(in->m) : 0;
    const uint32_t ok = e && e->state == RP_KEPT && e->e && in->readable && in->r == e->r &&
                        in->kind == l->kind_ok && in->qual == l->qual_idle && in->raw_member &&
                        in->records <= l->records_max && (in->slot == 0u || in->slot == e->e);
    if (!ok) {
        s_rejects += wanted;
        unlock_ledger();
        return 0u;
    }
    const uint64_t put = in->slot == 0u ? e->e : 0u;
    e->state = RP_RESTORED;
    e->stamp_ms = fx_raw_precapture_clock_ms();
    s_restores += 1u;
    unlock_ledger();
    return put;
}

int fx_raw_precapture_fill(const FxRawPrecaptureFrame *in)
{
    const FxRawPrecaptureLimits *l = &fx_raw_precapture_limits;
    if (!in) return 0;
    const uint32_t wanted = (uint32_t)fx_raw_precapture_wanted(in->mode);
    lock_ledger();
    LedgerEntry *e = (in->readable && in->m) ? lookup(in->m) : 0;
    uint32_t ok = e && in->readable && in->kind == l->kind_ok && in->qual == l->qual_idle &&
                  in->raw_member && in->records <= l->records_max && in->frame;
    if (ok) {
        if (e->state == RP_ADMITTED) ok = e->r == 0u || e->r == in->r;
        else ok = (e->state == RP_KEPT || e->state == RP_RESTORED) && e->r == in->r && e->e == in->frame;
    }
    if (!ok) {
        s_rejects += wanted;
        unlock_ledger();
        return 0;
    }
    e->stamp_ms = fx_raw_precapture_clock_ms(); /* a fill under way is not reaped */
    unlock_ledger();
    return 1;
}

void fx_raw_precapture_filled(uint64_t m)
{
    lock_ledger();
    LedgerEntry *e = lookup(m);
    if (e) {
        e->state = RP_FREE;
        s_fills += 1u;
        count_inflight();
    }
    unlock_ledger();
}

void fx_raw_precapture_reject(void)
{
    lock_ledger();
    s_rejects += 1u;
    unlock_ledger();
}

void fx_raw_precapture_tick(void)
{
    const uint64_t now_ms = fx_raw_precapture_clock_ms();
    lock_ledger();
    const uint32_t n = ledger_size();
    uint32_t changed = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        LedgerEntry *e = &s_ledger[i];
        /* Reap RP_ADMITTED/RP_RESTORED after 60s, and orphaned RP_KEPT after a generous 180s upper bound. */
        if (e->state == RP_ADMITTED && (uint64_t)(now_ms - e->stamp_ms) >= RP_ADMITTED_TTL_MS) {
            e->state = RP_FREE;
            changed = 1u;
        } else if (e->state == RP_KEPT && (uint64_t)(now_ms - e->stamp_ms) >= RP_ADMITTED_TTL_MS * 3u) {
            e->state = RP_FREE;
            changed = 1u;
        } else if (e->state == RP_RESTORED && (uint64_t)(now_ms - e->stamp_ms) >= RP_RESTORED_TTL_MS) {
            e->state = RP_FREE;
            changed = 1u;
        }
    }
    if (changed) count_inflight();
    unlock_ledger();
}

static RawPrecaptureStatus status_of(uint32_t reason)
{
    RawPrecaptureStatus s = {0};
    s.enabled = atomic_load_explicit(&s_enabled, memory_order_acquire);
    s.reason = reason;
    s.mode = fx_raw_precapture_mode();
    lock_ledger();
    const uint32_t n = ledger_size();
    for (uint32_t i = 0u; i < n; ++i)
        if (s_ledger[i].state != RP_FREE) ++s.inflight;
    s.marks = s_marks;
    s.keeps = s_keeps;
    s.restores = s_restores;
    s.fills = s_fills;
    s.rejects = s_rejects;
    s.mark_sites = s_mark_sites;
    unlock_ledger();
    s.burst_mode = fx_raw_precapture_burst_mode();
    return s;
}

FxResult fx_raw_precapture_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a)
{
    (void)owner;
    const uint32_t reason = fx_raw_precapture_place();
    if (op == RAW_PRECAPTURE_SET) {
        RawPrecaptureSet set;
        if (q->bytes != sizeof(set)) return FX_ARGUMENT;
        memcpy(&set, q->data, sizeof(set));
        if (set.reserved || set.enabled > 1u) return FX_ARGUMENT;
        if (reason != RAW_PRECAPTURE_READY) return FX_STATE;
        atomic_store_explicit(&s_enabled, set.enabled, memory_order_release);
    } else if (op == RAW_PRECAPTURE_SET_BURST) {
        RawPrecaptureBurst set;
        if (q->bytes != sizeof(set)) return FX_ARGUMENT;
        memcpy(&set, q->data, sizeof(set));
        if (set.reserved || set.burst_mode >= RAW_PRECAPTURE_BURST_COUNT) return FX_ARGUMENT;
        if (reason != RAW_PRECAPTURE_READY) return FX_STATE;
        atomic_store_explicit(&s_burst_mode, set.burst_mode, memory_order_release);
    } else if (op != RAW_PRECAPTURE_STATUS || q->bytes) {
        return FX_ARGUMENT;
    }
    RawPrecaptureStatus s = status_of(reason);
    memcpy(a->data, &s, sizeof(s));
    a->bytes = (uint32_t)sizeof(s);
    return FX_OK;
}
