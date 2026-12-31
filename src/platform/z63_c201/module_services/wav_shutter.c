/* camera.photo.wav_shutter v2 on Nikon Z50II C1.03: the module's sound instead of the camera's own.
 *
 * The Z6III Port hooks the places where the shutter asks for its sound and where the samples are
 * submitted. The Z50II firmware keeps a table of eight dynamic sound slot descriptors at
 * Z502_WAV_SLOT_BASE (Z502_WAV_SLOT_STRIDE bytes each: 64-bit sample pointer, 32-bit byte length,
 * 32-bit reserved). The shutter sound path loads its samples from the slot it selects. While a
 * module's sound is active the Port owns two ping-pong PCM buffers, points every slot at the
 * current one, temporarily selects the session volume (1..5, default 5), type 0 and enabled:
 * a switch
 * fills the other buffer, so the sound still playing is not overwritten. Silent photography still
 * suppresses the sound. Stopping, detaching or a fault puts the saved slot pointers and setting
 * values back. No firmware instruction is patched.
 *
 * The firmware can rebuild the slot table on its own (for example after a stock sound setting
 * changes). The loader tick checks the table every WAV_VERIFY_DIV ticks and redirects it again,
 * refreshing the saved stock descriptors from the rebuilt table. */
#include "services.h"
#include "firmware.h"
#include "ms_addrs.h"
#include "fenestra_memory.h"
#include "port_wav_shutter.h"
#include <stdatomic.h>

#define WAV_SLOTS    ((uint32_t)Z502_WAV_SLOT_COUNT)
#define WAV_STRIDE   ((uint32_t)Z502_WAV_SLOT_STRIDE)
#define WAV_MAX_PCM  ((uint32_t)Z502_WAV_MAX_PCM)
#define WAV_ALIGN    ((uint32_t)Z502_WAV_DMA_ALIGN)
#define WAV_BYTES    (WAV_SLOTS * WAV_STRIDE)
#define WAV_PLAY_MAX (((WAV_MAX_PCM + WAV_ALIGN - 1u) / WAV_ALIGN) * WAV_ALIGN)
#define WAV_CAP      (WAV_PLAY_MAX + WAV_ALIGN)
#define WAV_BUF_STRIDE (((WAV_CAP + 63u) / 64u) * 64u)
#define WAV_BUFFERS  2u
#define WAV_MEM      (WAV_BUFFERS * (WAV_BUF_STRIDE + 64u))

enum { WAV_VERIFY_DIV = 50, WAV_PREVIEW_SOUND = 0u, WAV_LOCK_TICKS = 500 };

typedef struct { uint64_t ptr; uint32_t length, reserved; } WavSlot;

static _Atomic uint32_t s_on, s_lock;
static _Atomic uint32_t s_volume = FX_Z502_WAV_VOLUME_DEFAULT;
static _Atomic uint32_t s_silent_sound;
static struct {
    uint8_t *pcm[WAV_BUFFERS];    /* WAV_CAP bytes each, 64-byte aligned, kept until power off */
    uint32_t cur;                 /* buffer the slots point at; 1 at boot so the first goes to 0 */
    uint32_t bytes, play, play_len;
    uint32_t publishes, applies, previews;
    uint32_t saved_mask, redirected, saved_valid;
    WavSlot saved[WAV_SLOTS];
    uint32_t saved_enable, saved_type, saved_volume;
    uint32_t verify_div;
    uint32_t stream_active, stream_bytes, stream_play;
} s = {.cur = 1u};

extern FxResult fx_port_task_delay_ticks(uint32_t ticks);

/* Module workers, the loader tick and the shutdown task share this lock, and a publish copies up to 192 KB with
 * it held. All of them run on one core with different priorities, so waiting must sleep: a spin in the shutdown
 * task would keep the preempted holder from ever running again. */
static int wav_try_lock(void) {
    uint32_t expected = 0u;
    return atomic_compare_exchange_strong_explicit(&s_lock, &expected, 1u,
            memory_order_acquire, memory_order_relaxed);
}
static int wav_lock(void) {
    for (uint32_t waited = 0u; !wav_try_lock(); ++waited) {
        if (waited >= (uint32_t)WAV_LOCK_TICKS) return 0;
        (void)fx_port_task_delay_ticks(1u);
    }
    return 1;
}
static void wav_unlock(void) { atomic_store_explicit(&s_lock, 0u, memory_order_release); }

static void wav_barrier(void) {
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    __asm__ volatile("dmb ishst" ::: "memory");
#else
    atomic_thread_fence(memory_order_seq_cst);
#endif
}

static volatile WavSlot *wav_slots(int writable) {
    const volatile void *p = fw_view(Z502_WAV_SLOT_BASE, WAV_BYTES);
    if (!p || (writable && !fw_writable(Z502_WAV_SLOT_BASE, WAV_BYTES))) return 0;
    return (volatile WavSlot *)(uintptr_t)p;
}

static volatile uint32_t *wav_word(uint64_t at, int writable) {
    const volatile void *p = fw_view(at, 4u);
    if (!p || (writable && !fw_writable(at, 4u))) return 0;
    return (volatile uint32_t *)(uintptr_t)p;
}

uint32_t fx_z502_wav_shutter_place(void) {
    return wav_slots(1) && wav_word(Z502_WAV_VOLUME_ADDR, 1) && wav_word(Z502_WAV_ENABLE_SETTING, 1) &&
           wav_word(Z502_WAV_TYPE_SETTING, 1) && wav_word(Z502_WAV_SILENT_SETTING, 1)
           ? WAVS_READY : WAVS_FAILED;
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
extern void *fx_port_allocate(uint32_t bytes);
static uint8_t *wav_memory(void) { return fx_port_allocate(WAV_MEM); }
#else
static uint8_t s_host_pcm[WAV_MEM] __attribute__((aligned(64)));
static uint8_t *wav_memory(void) { return s_host_pcm; }
#endif

/* Both ping-pong buffers come from one block, WAV_BUF_STRIDE apart (a multiple of 64), so each
 * stays 64-byte aligned. */
static int wav_alloc(void) {
    if (s.pcm[0]) return 1;
    uint8_t *raw = wav_memory();
    if (!raw) return 0;
    s.pcm[0] = (uint8_t *)(((uintptr_t)raw + 63u) & ~(uintptr_t)63u);
    s.pcm[1] = s.pcm[0] + WAV_BUF_STRIDE;
    return 1;
}

static int wav_mine(uint64_t ptr) {
    return (s.pcm[0] && ptr == (uint64_t)(uintptr_t)s.pcm[0]) ||
           (s.pcm[1] && ptr == (uint64_t)(uintptr_t)s.pcm[1]);
}

static void wav_save_settings_if_needed(void) {
    if (s.saved_valid) return;
    volatile uint32_t *en = wav_word(Z502_WAV_ENABLE_SETTING, 0);
    volatile uint32_t *type = wav_word(Z502_WAV_TYPE_SETTING, 0);
    volatile uint32_t *vol = wav_word(Z502_WAV_VOLUME_ADDR, 0);
    if (en && type && vol) {
        s.saved_enable = *en;
        s.saved_type = *type;
        s.saved_volume = *vol;
        s.saved_valid = 1u;
    }
}

/* Keep the stock shutter settings usable while the module's sound or silent-mode electronic
 * shutter sound is active. By default (s_silent_sound == 0), silent photography wins over the
 * enable word; when s_silent_sound == 1 (explicit opt-in, session-only), keep electronic shutter
 * sound enabled even in Silent Mode (Z8-style pure electronic shutter with sound). */
static void wav_sync_settings(void) {
    const uint32_t custom_on = atomic_load_explicit(&s_on, memory_order_acquire);
    const uint32_t allow_silent = atomic_load_explicit(&s_silent_sound, memory_order_acquire);
    if (!custom_on && !allow_silent) return;
    volatile uint32_t *silent = wav_word(Z502_WAV_SILENT_SETTING, 0);
    volatile uint32_t *en = wav_word(Z502_WAV_ENABLE_SETTING, 1);
    volatile uint32_t *type = wav_word(Z502_WAV_TYPE_SETTING, 1);
    volatile uint32_t *vol = wav_word(Z502_WAV_VOLUME_ADDR, 1);
    if (!silent || !en || !type || !vol) return;
    if (*silent == 1u && !allow_silent) {
        if (*en != 0u) *en = 0u;
        wav_barrier();
        return;
    }
    if (*en != 1u) *en = 1u;
    if (custom_on && *type != 0u) *type = 0u;
    uint32_t target = atomic_load_explicit(&s_volume, memory_order_acquire);
    if (target < FX_Z502_WAV_VOLUME_MIN || target > FX_Z502_WAV_VOLUME_MAX)
        target = FX_Z502_WAV_VOLUME_DEFAULT;
    if (*vol != target) *vol = target;
    wav_barrier();
}

/* Remember the stock slot table. A slot that still points at one of our buffers keeps what was
 * saved before; any other valid descriptor is the firmware's own, including one rebuilt while the
 * module sound was active, so a stock rebuild refreshes the saved entry. A slot the firmware
 * rebuilt as empty is dropped from the saved table. */
static void wav_save_stock(volatile WavSlot *hw) {
    uint32_t mask = s.saved_mask;
    for (uint32_t i = 0u; i < WAV_SLOTS; ++i) {
        const uint64_t ptr = hw[i].ptr;
        const uint32_t len = hw[i].length;
        if (wav_mine(ptr)) continue;
        if (ptr != 0u && len != 0u) {
            s.saved[i].ptr = ptr;
            s.saved[i].length = len;
            s.saved[i].reserved = hw[i].reserved;
            mask |= 1u << i;
        } else if (mask & (1u << i)) {
            s.saved[i].ptr = 0u;
            s.saved[i].length = 0u;
            s.saved[i].reserved = 0u;
            mask &= ~(1u << i);
        }
    }
    s.saved_mask = mask;
    wav_save_settings_if_needed();
}

static void wav_redirect(volatile WavSlot *hw) {
    const uint64_t mine = (uint64_t)(uintptr_t)s.pcm[s.cur];
    for (uint32_t i = 0u; i < WAV_SLOTS; ++i) {
        hw[i].ptr = mine;
        hw[i].length = s.play_len;
    }
    s.redirected = 1u;
    wav_barrier();
    fw_flush(Z502_WAV_SLOT_BASE, WAV_BYTES);
}

static void wav_apply(void) {
    volatile WavSlot *hw = wav_slots(1);
    if (!hw) return;
    wav_save_stock(hw);
    wav_redirect(hw);
    wav_sync_settings();
    ++s.applies;
}

static void wav_restore_slots(void) {
    volatile WavSlot *hw = wav_slots(1);
    if (hw && s.redirected) {
        for (uint32_t i = 0u; i < WAV_SLOTS; ++i) {
            if (s.saved_mask & (1u << i)) {
                hw[i].ptr = s.saved[i].ptr;
                hw[i].length = s.saved[i].length;
            } else {
                hw[i].ptr = 0u;
                hw[i].length = 0u;
            }
        }
        wav_barrier();
        fw_flush(Z502_WAV_SLOT_BASE, WAV_BYTES);
    }
    s.saved_mask = 0u;
    s.redirected = 0u;
}

static void wav_restore_settings(void) {
    if (s.saved_valid) {
        volatile uint32_t *en = wav_word(Z502_WAV_ENABLE_SETTING, 1);
        volatile uint32_t *type = wav_word(Z502_WAV_TYPE_SETTING, 1);
        volatile uint32_t *vol = wav_word(Z502_WAV_VOLUME_ADDR, 1);
        if (en) *en = s.saved_enable;
        if (type) *type = s.saved_type;
        if (vol) *vol = s.saved_volume;
        wav_barrier();
        s.saved_valid = 0u;
    }
}

static void wav_restore(void) {
    wav_restore_slots();
    wav_restore_settings();
}

static FxResult publish(FxPlatformOwner *owner, const FxServiceRequest *q) {
    FxZ63WavPublish p;
    if (q->bytes != sizeof(p)) return FX_ARGUMENT;
    memcpy(&p, q->data, sizeof(p));
    if (p.preset != 1u || p.sample_rate_hz != 48000u || p.channels != 2u || p.bytes_per_frame != 4u ||
        !p.frame_count || p.pcm_bytes > WAV_MAX_PCM || (p.pcm_bytes & 7u) ||
        (uint64_t)p.frame_count * 4u != p.pcm_bytes || p.reserved > WAVS_STOCK_LENGTH) return FX_ARGUMENT;
    if (fx_z502_wav_shutter_place() != WAVS_READY) return FX_STATE;
    if (!wav_lock()) return FX_BUSY;
    if (!wav_alloc()) { wav_unlock(); return FX_BUDGET; }
    /* Ping-pong: fill the buffer the slots do not point at, leaving the one being played alone. */
    const uint32_t next = s.cur ^ 1u;
    uint8_t *dst = s.pcm[next];
    const uint32_t play_len = (p.pcm_bytes + WAV_ALIGN - 1u) / WAV_ALIGN * WAV_ALIGN;
    const FxResult e = fx_platform_module_transfer(owner, p.module_address, dst, p.pcm_bytes, 0u);
    if (e != FX_OK) { wav_unlock(); return e; }
    memset(dst + p.pcm_bytes, 0, play_len - p.pcm_bytes);
    fw_flush((uint64_t)(uintptr_t)dst, play_len);
    s.cur = next;
    s.bytes = p.pcm_bytes;
    s.play = p.reserved;
    s.play_len = play_len;
    s.stream_active = 0u;
    ++s.publishes;
    atomic_store_explicit(&s_on, 1u, memory_order_release);
    wav_apply();
    wav_unlock();
    return FX_OK;
}

static FxResult stream_op(uint32_t op, const FxServiceRequest *q) {
    if (op == FX_Z63_WAV_OP_STREAM_BEGIN) {
        FxZ63WavStreamBegin b;
        if (q->bytes != sizeof(b)) return FX_ARGUMENT;
        memcpy(&b, q->data, sizeof(b));
        if (b.preset != 1u || b.sample_rate_hz != 48000u || b.channels != 2u || b.bytes_per_frame != 4u ||
            b.play_mode > WAVS_STOCK_LENGTH || b.reserved) return FX_ARGUMENT;
        if (fx_z502_wav_shutter_place() != WAVS_READY) return FX_STATE;
        if (!wav_lock()) return FX_BUSY;
        if (!wav_alloc()) { wav_unlock(); return FX_BUDGET; }
        s.stream_active = 1u; s.stream_bytes = 0u; s.stream_play = b.play_mode;
        wav_unlock();
        return FX_OK;
    }
    if (op == FX_Z63_WAV_OP_STREAM_CHUNK) {
        if (q->bytes < 4u || (q->bytes & 3u) || q->bytes > FX_SERVICE_BYTES) return FX_ARGUMENT;
        if (!wav_lock()) return FX_BUSY;
        if (!s.stream_active || !s.pcm[0]) { wav_unlock(); return FX_STATE; }
        if (q->bytes > WAV_MAX_PCM - s.stream_bytes) { wav_unlock(); return FX_BOUNDS; }
        memcpy(s.pcm[s.cur ^ 1u] + s.stream_bytes, q->data, q->bytes);
        s.stream_bytes += q->bytes;
        wav_unlock();
        return FX_OK;
    }
    if (q->bytes) return FX_ARGUMENT;
    if (fx_z502_wav_shutter_place() != WAVS_READY) return FX_STATE;
    if (!wav_lock()) return FX_BUSY;
    if (!s.stream_active || !s.pcm[0]) { wav_unlock(); return FX_STATE; }
    const uint32_t pcm_bytes = s.stream_bytes & ~7u;
    s.stream_active = 0u; s.stream_bytes = 0u;
    if (pcm_bytes < 8u) { wav_unlock(); return FX_ARGUMENT; }
    const uint32_t next = s.cur ^ 1u;
    uint8_t *dst = s.pcm[next];
    const uint32_t play_len = (pcm_bytes + WAV_ALIGN - 1u) / WAV_ALIGN * WAV_ALIGN;
    memset(dst + pcm_bytes, 0, play_len - pcm_bytes);
    fw_flush((uint64_t)(uintptr_t)dst, play_len);
    s.cur = next; s.bytes = pcm_bytes; s.play = s.stream_play; s.play_len = play_len;
    ++s.publishes;
    atomic_store_explicit(&s_on, 1u, memory_order_release);
    wav_apply();
    wav_unlock();
    return FX_OK;
}

static FxResult volume_op(uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    FxZ63WavVolume v;
    if (op == FX_Z63_WAV_OP_VOLUME_SET) {
        if (q->bytes != sizeof(v)) return FX_ARGUMENT;
        memcpy(&v, q->data, sizeof(v));
        if (v.reserved || v.level < FX_Z502_WAV_VOLUME_MIN || v.level > FX_Z502_WAV_VOLUME_MAX)
            return FX_ARGUMENT;
    } else if (q->bytes) {
        return FX_ARGUMENT;
    }
    if (fx_z502_wav_shutter_place() != WAVS_READY) return FX_STATE;
    if (!wav_lock()) return FX_BUSY;
    if (op == FX_Z63_WAV_OP_VOLUME_SET) {
        atomic_store_explicit(&s_volume, v.level, memory_order_release);
        if (atomic_load_explicit(&s_on, memory_order_acquire) ||
            atomic_load_explicit(&s_silent_sound, memory_order_acquire))
            wav_sync_settings();
    }
    v.level = atomic_load_explicit(&s_volume, memory_order_acquire);
    v.reserved = 0u;
    wav_unlock();
    memcpy(a->data, &v, sizeof(v));
    a->bytes = (uint32_t)sizeof(v);
    return FX_OK;
}

static FxResult silent_sound_op(uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    FxZ502WavSilentSound cfg;
    if (op == FX_Z63_WAV_OP_SILENT_SOUND_SET) {
        if (q->bytes != sizeof(cfg)) return FX_ARGUMENT;
        memcpy(&cfg, q->data, sizeof(cfg));
        if (cfg.reserved || cfg.enabled > 1u) return FX_ARGUMENT;
    } else if (q->bytes) {
        return FX_ARGUMENT;
    }
    if (fx_z502_wav_shutter_place() != WAVS_READY) return FX_STATE;
    if (!wav_lock()) return FX_BUSY;
    if (op == FX_Z63_WAV_OP_SILENT_SOUND_SET) {
        if (cfg.enabled) {
            wav_save_settings_if_needed();
            atomic_store_explicit(&s_silent_sound, 1u, memory_order_release);
            wav_sync_settings();
        } else {
            atomic_store_explicit(&s_silent_sound, 0u, memory_order_release);
            if (atomic_load_explicit(&s_on, memory_order_acquire))
                wav_sync_settings();
            else
                wav_restore_settings();
        }
    }
    cfg.enabled = atomic_load_explicit(&s_silent_sound, memory_order_acquire);
    cfg.reserved = 0u;
    wav_unlock();
    memcpy(a->data, &cfg, sizeof(cfg));
    a->bytes = (uint32_t)sizeof(cfg);
    return FX_OK;
}

FxResult fx_z502_wav_shutter_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    if (!q || !a) return FX_ARGUMENT;
    if (op == FX_Z63_WAV_OP_PUBLISH) return publish(owner, q);
    if (op == FX_Z63_WAV_OP_STREAM_BEGIN || op == FX_Z63_WAV_OP_STREAM_CHUNK ||
        op == FX_Z63_WAV_OP_STREAM_COMMIT) return stream_op(op, q);
    if (op == FX_Z63_WAV_OP_VOLUME_GET || op == FX_Z63_WAV_OP_VOLUME_SET)
        return volume_op(op, q, a);
    if (op == FX_Z63_WAV_OP_SILENT_SOUND_GET || op == FX_Z63_WAV_OP_SILENT_SOUND_SET)
        return silent_sound_op(op, q, a);
    if (q->bytes) return FX_ARGUMENT;
    if (op == FX_Z63_WAV_OP_CLEAR) {
        if (!wav_lock()) return FX_BUSY;
        s.stream_active = 0u; s.stream_bytes = 0u;
        atomic_store_explicit(&s_on, 0u, memory_order_release);
        wav_restore_slots();
        if (atomic_load_explicit(&s_silent_sound, memory_order_acquire)) {
            if (s.saved_valid) {
                volatile uint32_t *type = wav_word(Z502_WAV_TYPE_SETTING, 1);
                if (type) *type = s.saved_type;
            }
            wav_sync_settings();
        } else {
            wav_restore_settings();
        }
        wav_unlock();
        return FX_OK;
    }
    if (op == FX_Z63_WAV_OP_PREVIEW) {
        const uint32_t custom_on = atomic_load_explicit(&s_on, memory_order_acquire);
        const uint32_t allow_silent = atomic_load_explicit(&s_silent_sound, memory_order_acquire);
        if (custom_on || allow_silent) {
            if (!wav_lock()) return FX_BUSY;
            volatile uint32_t *silent = wav_word(Z502_WAV_SILENT_SETTING, 0);
            volatile WavSlot *hw = wav_slots(0);
            int play = 0;
            if ((!silent || *silent != 1u || allow_silent) &&
                hw && hw[WAV_PREVIEW_SOUND].ptr != 0u && hw[WAV_PREVIEW_SOUND].length != 0u) {
                ++s.previews;
                play = 1;
            }
            wav_unlock();
#if defined(__aarch64__) && defined(FX_FREESTANDING)
            if (play)
                (void)((uint32_t (*)(uint32_t, void *))(uintptr_t)Z502_WAV_PLAY_FN)(WAV_PREVIEW_SOUND, 0);
#else
            (void)play;
#endif
        }
        return FX_OK;
    }
    if (op == FX_Z63_WAV_OP_QUERY) {
        WavsStatus r;
        memset(&r, 0, sizeof(r));
        const uint32_t on = atomic_load_explicit(&s_on, memory_order_acquire);
        const uint32_t why = fx_z502_wav_shutter_place();
        r.v1.configured = 1u;
        r.v1.allowed = why == WAVS_READY ? 1u : 0u;
        r.v1.selected = on ? 1u : 0u;
        r.v1.active = on ? 1u : 0u;
        r.reason = why;
        r.play = on ? s.play : 0u;
        r.requests = s.publishes;
        r.replaced = s.applies;
        r.left = 0u;
        memcpy(a->data, &r, sizeof(r));
        a->bytes = (uint32_t)sizeof(r);
        return FX_OK;
    }
    /* Version 2 plugins own their menu and publish samples; the native Z6III rows, CONFIGURE and
     * NEXT_EVENT are not part of the Z50II Port. */
    if (op == FX_Z63_WAV_OP_CONFIGURE || op == FX_Z63_WAV_OP_NEXT_EVENT || op == FX_Z63_WAV_OP_TEXT ||
        op == FX_Z63_WAV_OP_NATIVE_SET_LIST || op == FX_Z63_WAV_OP_NATIVE_POLL) return FX_CAPABILITY;
    return FX_ARGUMENT;
}

void fx_z502_wav_shutter_stop(void) {
    const int locked = wav_lock();
    atomic_store_explicit(&s_on, 0u, memory_order_release);
    atomic_store_explicit(&s_silent_sound, 0u, memory_order_release);
    atomic_store_explicit(&s_volume, FX_Z502_WAV_VOLUME_DEFAULT, memory_order_release);
    if (!locked) return;
    s.stream_active = 0u; s.stream_bytes = 0u;
    wav_restore();
    wav_unlock();
}

void fx_z502_wav_shutter_tick(void) {
    const uint32_t custom_on = atomic_load_explicit(&s_on, memory_order_acquire);
    const uint32_t allow_silent = atomic_load_explicit(&s_silent_sound, memory_order_acquire);
    if (!custom_on && !allow_silent) return;
    /* Fast guard: if Silent Mode is active and Nikon's property dependency engine clears
     * Z502_WAV_ENABLE_SETTING back to 0, re-assert it on the next tick instead of waiting 50 ticks. */
    if (allow_silent) {
        volatile uint32_t *en = wav_word(Z502_WAV_ENABLE_SETTING, 0);
        if (en && *en != 1u) {
            if (!wav_try_lock()) return;
            wav_sync_settings();
            wav_unlock();
        }
    }
    if (++s.verify_div < (uint32_t)WAV_VERIFY_DIV) return;
    if (!wav_try_lock()) return;                /* busy: the next tick checks again */
    s.verify_div = 0u;
    const uint32_t locked_on = atomic_load_explicit(&s_on, memory_order_acquire);
    const uint32_t locked_silent = atomic_load_explicit(&s_silent_sound, memory_order_acquire);
    if (!locked_on && !locked_silent) { wav_unlock(); return; }
    if (locked_on) {
        volatile WavSlot *hw = wav_slots(1);
        const uint64_t mine = (uint64_t)(uintptr_t)s.pcm[s.cur];
        uint32_t stale = hw ? 0u : 1u;
        if (hw) {
            for (uint32_t i = 0u; i < WAV_SLOTS; ++i)
                if (hw[i].ptr != mine || hw[i].length != s.play_len) { stale = 1u; break; }
        }
        if (stale) wav_apply();
        else wav_sync_settings();
    } else {
        wav_sync_settings();
    }
    wav_unlock();
}

const FxZ63ModuleService fx_z502_wav_shutter_service = {.call = fx_z502_wav_shutter_call, .stop = fx_z502_wav_shutter_stop};
