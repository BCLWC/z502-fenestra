#ifndef FX_PORT_CARD_DMA_H
#define FX_PORT_CARD_DMA_H

#include <stddef.h>
#include <stdint.h>
#include "fenestra_memory.h"

typedef uint32_t (*FxPortRawCardReadFn)(int32_t, void *, uint32_t, uint32_t *);
typedef uint32_t (*FxPortRawCardWriteFn)(int32_t, const void *, uint32_t, uint32_t *, void *);

static inline void fx_port_dma_sync_buf(void *buf, uint32_t len) {
#if defined(__aarch64__) && (!defined(__STDC_HOSTED__) || !__STDC_HOSTED__ || defined(FX_FREESTANDING))
    if (!buf || !len) return;
    uintptr_t a = (uintptr_t)buf;
    uintptr_t end = a + len;
    __asm__ volatile("dsb sy" ::: "memory");
    for (uintptr_t p = a & ~(uintptr_t)63u; p < end; p += 64u)
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)buf;
    (void)len;
#endif
}

#ifndef FX_PORT_CARD_BOUNCE_BYTES
#define FX_PORT_CARD_BOUNCE_BYTES 8192u
#endif

/* Read through the caller's 512 B-aligned bounce buffer; its size limits one native read. */
static inline uint32_t fx_port_card_read_via(FxPortRawCardReadFn raw_read, int32_t fd, void *dst, uint32_t bytes,
                                             uint32_t *done, uint8_t *bounce, uint32_t bounce_bytes) {
    if (!raw_read || !dst || !done || !bounce || !bounce_bytes) return UINT32_C(0x80000001);
    *done = 0u;
    if (!bytes) return 0u;
    uint32_t total = 0u;
    while (total < bytes) {
        uint32_t rem = bytes - total;
        uint32_t chunk = rem > bounce_bytes ? bounce_bytes : rem;
        uint32_t got = 0u;
        fx_port_dma_sync_buf(bounce, chunk);
        uint32_t rc = raw_read(fd, bounce, chunk, &got);
        fx_port_dma_sync_buf(bounce, got <= chunk ? got : chunk);
        if (rc) {
            *done = total;
            return rc;
        }
        if (got > chunk) {
            *done = bytes + 1u;
            return UINT32_C(0x80000001);
        }
        if (got) memcpy((uint8_t *)dst + total, bounce, got);
        total += got;
        if (got < chunk) break;
    }
    *done = total;
    return 0u;
}

static inline uint32_t fx_port_card_read_bounced(FxPortRawCardReadFn raw_read, int32_t fd,
                                                 void *dst, uint32_t bytes, uint32_t *done) {
    uint8_t bounce[FX_PORT_CARD_BOUNCE_BYTES] __attribute__((aligned(512)));
    return fx_port_card_read_via(raw_read, fd, dst, bytes, done, bounce, (uint32_t)sizeof(bounce));
}

/* Single-shot aligned card read for callers owning a 512 B-aligned buffer with
 * at least 64 B cache-line padding on both ends (avoids the bounce loop). */
static inline uint32_t fx_port_card_read_aligned(FxPortRawCardReadFn raw_read, int32_t fd,
                                                 void *dst_aligned, uint32_t bytes, uint32_t *done) {
    if (!raw_read || !dst_aligned || !done || (((uintptr_t)dst_aligned) & 511u) != 0u)
        return UINT32_C(0x80000001);
    *done = 0u;
    if (!bytes) return 0u;
    uint32_t total = 0u;
    while (total < bytes) {
        uint32_t rem = bytes - total;
        uint32_t got = 0u;
        uint8_t *p = (uint8_t *)dst_aligned + total;
        fx_port_dma_sync_buf(p, rem);
        uint32_t rc = raw_read(fd, p, rem, &got);
        fx_port_dma_sync_buf(p, got <= rem ? got : rem);
        if (rc) {
            *done = total;
            return rc;
        }
        if (got > rem) {
            *done = bytes + 1u;
            return UINT32_C(0x80000001);
        }
        total += got;
        if (!got || (got & 511u) != 0u) break;
    }
    *done = total;
    return 0u;
}

static inline uint32_t fx_port_card_write_bounced(FxPortRawCardWriteFn raw_write, int32_t fd,
                                                  const void *src, uint32_t bytes,
                                                  uint32_t *done, void *reserved) {
    if (!raw_write || !src || !done) return UINT32_C(0x80000001);
    *done = 0u;
    if (!bytes) return 0u;
    uint8_t bounce[2048] __attribute__((aligned(512)));
    uint32_t total = 0u;
    while (total < bytes) {
        uint32_t rem = bytes - total;
        uint32_t chunk = rem > (uint32_t)sizeof(bounce) ? (uint32_t)sizeof(bounce) : rem;
        uint32_t wrote = 0u;
        memcpy(bounce, (const uint8_t *)src + total, chunk);
        fx_port_dma_sync_buf(bounce, chunk);
        uint32_t rc = raw_write(fd, bounce, chunk, &wrote, reserved);
        if (rc) {
            *done = total;
            return rc;
        }
        if (wrote > chunk) {
            *done = bytes + 1u;
            return UINT32_C(0x80000001);
        }
        total += wrote;
        if (wrote < chunk) break;
    }
    *done = total;
    return 0u;
}

#endif
