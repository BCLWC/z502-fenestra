#ifndef FENESTRA_PORT_SESSION_HEAP_H
#define FENESTRA_PORT_SESSION_HEAP_H

static void session_heap_return(FxPortState *s, uint32_t bytes) {
#ifdef FX_PORT_SESSION_HEAP_BUDGET
    if (!s || !bytes) return;
    uint32_t cur = atomic_load_explicit(&s->session_heap_left, memory_order_relaxed);
    for (;;) {
        uint32_t next = (cur > FX_PORT_SESSION_HEAP_BUDGET - bytes)
            ? FX_PORT_SESSION_HEAP_BUDGET : (cur + bytes);
        if (atomic_compare_exchange_weak_explicit(&s->session_heap_left, &cur, next,
                memory_order_acq_rel, memory_order_relaxed))
            return;
    }
#else
    (void)s; (void)bytes;
#endif
}

static void *session_heap_take(FxPortState *s, uint32_t bytes) {
#ifdef FX_PORT_SESSION_HEAP_BUDGET
    if (s && bytes && bytes <= FX_PORT_SESSION_HEAP_BUDGET) {
        uint32_t cur = atomic_load_explicit(&s->session_heap_left, memory_order_relaxed);
        int reserved = 0;
        while (cur >= bytes) {
            if (atomic_compare_exchange_weak_explicit(&s->session_heap_left, &cur, cur - bytes,
                    memory_order_acq_rel, memory_order_relaxed)) {
                reserved = 1;
                break;
            }
        }
        if (reserved) {
            int ok_floor = 1;
#if defined(__aarch64__) && defined(FX_FREESTANDING) && defined(Z63_MM_POOL_FREE_FN) && defined(FX_PORT_SESSION_HEAP_FLOOR)
            uint32_t pool1_free = ((uint32_t (*)(uint32_t))(uintptr_t)Z63_MM_POOL_FREE_FN)(1u);
            if (pool1_free < bytes || pool1_free - bytes < FX_PORT_SESSION_HEAP_FLOOR)
                ok_floor = 0;
#endif
            if (ok_floor) {
                void *p = FX_PORT_FN(FX_PORT_HEAP_ALLOCATE, void *(*)(uint32_t, uint32_t))(bytes, 1u);
                if (p) return p;
            }
            session_heap_return(s, bytes);
        }
    }
#else
    (void)s;
#endif
    return fx_port_allocate(bytes);
}

static void session_heap_free(FxPortState *s, void *memory, uint32_t bytes) {
    if (!memory) return;
    uintptr_t addr = (uintptr_t)memory;
    fx_port_release(memory);
#if defined(FX_PORT_SESSION_HEAP_BUDGET) && defined(FX_PORT_SESSION_HEAP_BEGIN) && defined(FX_PORT_SESSION_HEAP_BYTES)
    if (s && bytes && addr >= FX_PORT_SESSION_HEAP_BEGIN &&
        addr - FX_PORT_SESSION_HEAP_BEGIN < FX_PORT_SESSION_HEAP_BYTES)
        session_heap_return(s, bytes);
#else
    (void)s; (void)bytes; (void)addr;
#endif
}

#endif
