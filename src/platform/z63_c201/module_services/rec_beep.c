/* camera.video.rec_beep v2 on Nikon Z50II C1.03: video recording start/stop chimes & custom WAV.
 *
 * Uses unused Nikon sound IDs 10 (start) and 11 (stop), which bypass the live-view/audio-stream
 * rejection on IDs 8/9 and share the proven wav_shutter volume (0xa03a20254, 1..5) and DMA path
 * without touching the eight shutter-sound slots (0..7) owned by camera.photo.wav_shutter.
 *
 * Built-in presets (CLASSIC / DOUBLE / SINGLE) are synthesized with an integer quarter-wave sine
 * table at 48 kHz stereo 16-bit PCM (zero floating point, safe under -mgeneral-regs-only).
 * CUSTOM plays user PCM published via FX_Z502_REC_BEEP_OP_PUBLISH_WAV for slot 0 (start) and
 * slot 1 (stop), falling back per slot to the built-in chime when unpublished.
 *
 * Session-only, default OFF; volume is saved before enqueueing and restored immediately. */
#include "services.h"
#include "firmware.h"
#include "ms_addrs.h"
#include "fenestra_memory.h"
#include "port_rec_beep.h"
#include <stdatomic.h>

#define RB_MAX_PCM     ((uint32_t)Z502_RECBEEP_MAX_PCM)
#define RB_ALIGN       ((uint32_t)Z502_RECBEEP_DMA_ALIGN)
#define RB_PLAY_MAX    (((RB_MAX_PCM + RB_ALIGN - 1u) / RB_ALIGN) * RB_ALIGN)
#define RB_BUF_CAP     (RB_PLAY_MAX + 64u)
#define RB_BUILTIN_CAP 32768u
#define RB_RATE_HZ     48000u

enum {
    RECBEEP_SOUND_START = 10u,
    RECBEEP_SOUND_STOP  = 11u,
    RECBEEP_CMD_START   = 4u,
    RECBEEP_MSG_START   = 0x04102004u,
    RECBEEP_MSG_DONE    = 0x04102005u,
    RECBEEP_STEP_MS     = 5u,
    RECBEEP_SETTLE_MS   = 15u,
    RECBEEP_STOP_DEADLINE_TICKS = 150u,
    RECBEEP_LOCK_TICKS  = 500u
};

enum { Q_IDLE = 0u, Q_PENDING = 1u };
enum { Q_KIND_STOP = 0u, Q_KIND_PREVIEW = 1u };

typedef void (*RecBeepCb)(uint32_t msg, const void *arg);

/* Quarter-wave sine [0..pi/2] scaled to 12000 peak (64 steps + endpoint). */
static const int16_t k_qsin[65] = {
    0,294,589,883,1176,1469,1760,2051,2341,2629,2916,3201,3484,3765,4043,4319,
    4592,4863,5130,5395,5656,5914,6168,6418,6665,6907,7145,7379,7609,7834,8054,8269,
    8479,8684,8884,9078,9267,9450,9627,9799,9965,10124,10278,10425,10566,10700,10828,10949,
    11064,11172,11273,11367,11455,11535,11608,11675,11734,11786,11831,11869,11900,11924,11940,11950,
    12000
};

static _Atomic uint32_t s_mode;
static _Atomic uint32_t s_tone;
static _Atomic uint32_t s_volume = FX_Z502_REC_BEEP_VOL_DEFAULT;
static _Atomic uint32_t s_lock;
static _Atomic uint32_t s_cb_done;
static _Atomic uint32_t s_waiting; /* set under s_lock, cleared by the movie task without it */
static _Atomic uint32_t s_start_plays;
static _Atomic uint32_t s_stop_plays;
static _Atomic uint32_t s_previews;
static _Atomic uint32_t s_skipped;
static _Atomic uint32_t s_slot_ready[2];
static _Atomic uint64_t s_slot_ptr[2];
static _Atomic uint32_t s_slot_len[2];

static struct {
    uint8_t *builtin[2];
    uint8_t *pcm[2];
    uint32_t builtin_len[2];
    uint32_t custom_len[2];
    uint32_t builtin_tone;
    uint32_t builtin_valid;
    uint32_t custom_mask;
    uint32_t was_recording;
    uint32_t q_state;
    uint32_t q_kind;
    uint32_t q_slot;
    uint32_t q_deadline;
} s;

static int rb_try_lock(void) {
    uint32_t expected = 0u;
    return atomic_compare_exchange_strong_explicit(&s_lock, &expected, 1u,
            memory_order_acquire, memory_order_relaxed);
}

static void rb_unlock(void) { atomic_store_explicit(&s_lock, 0u, memory_order_release); }

static void rb_barrier(void) {
#if defined(__aarch64__) && defined(FX_FREESTANDING)
    __asm__ volatile("dmb ishst" ::: "memory");
#else
    atomic_thread_fence(memory_order_seq_cst);
#endif
}

static volatile uint32_t *rb_word(uint64_t at, int writable) {
    const volatile void *p = fw_view(at, 4u);
    if (!p || (writable && !fw_writable(at, 4u))) return 0;
    return (volatile uint32_t *)(uintptr_t)p;
}

static uint32_t rb_ready(void) {
    if (!fw_view(Z502_RECBEEP_START_SITE, 4u) ||
        !fw_view(Z502_RECBEEP_SLOT_PTR_SITE, 4u) ||
        !fw_view(Z502_RECBEEP_SLOT_LEN_OPEN_SITE, 4u) ||
        !fw_view(Z502_RECBEEP_SLOT_LEN_DMA_SITE, 4u))
        return 0u;
    if (fw_route(Z502_RECBEEP_START_SITE, Z502_RECBEEP_START_STOCK) != 0u ||
        fw_route(Z502_RECBEEP_SLOT_PTR_SITE, Z502_RECBEEP_SLOT_PTR_STOCK) != 0u ||
        fw_route(Z502_RECBEEP_SLOT_LEN_OPEN_SITE, Z502_RECBEEP_SLOT_LEN_OPEN_STOCK) != 0u ||
        fw_route(Z502_RECBEEP_SLOT_LEN_DMA_SITE, Z502_RECBEEP_SLOT_LEN_DMA_STOCK) != 0u)
        return 0u;
    return rb_word(Z502_RECBEEP_MOVIE_STATE, 0) &&
           rb_word(Z502_RECBEEP_AUDIO_REC_STATE, 0) &&
           rb_word(Z502_RECBEEP_AUDIO_BUSY_STATE, 0) &&
           rb_word(Z502_RECBEEP_VOLUME_ADDR, 1) ? 1u : 0u;
}

static uint32_t rb_read_u32(uint64_t at) {
    volatile uint32_t *w = rb_word(at, 0);
    return w ? *w : 1u;
}

static void rb_done_cb(uint32_t msg, const void *arg) {
    if (msg == RECBEEP_MSG_DONE) {
        atomic_store_explicit(&s_cb_done, 1u, memory_order_release);
    } else if (msg == RECBEEP_MSG_START && arg) {
        const uint32_t *words = (const uint32_t *)arg;
        if (words[1] != 0u)
            atomic_store_explicit(&s_cb_done, 2u, memory_order_release);
    }
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
extern void *fx_port_allocate(uint32_t bytes);
static uint8_t *rb_alloc_builtin_mem(void) { return fx_port_allocate(2u * (RB_BUILTIN_CAP + 64u)); }
static uint8_t *rb_alloc_pcm_mem(uint32_t slot) { (void)slot; return fx_port_allocate(RB_BUF_CAP); }
static uint32_t rb_stock_movie_cmd(uint32_t cmd, void *arg) {
    return ((uint32_t (*)(uint32_t, void *))(uintptr_t)Z502_RECBEEP_MOVIE_CMD)(cmd, arg);
}
static uint64_t rb_stock_slot_ptr(uint32_t id) {
    return ((uint64_t (*)(uint32_t))(uintptr_t)Z502_RECBEEP_SLOT_PTR_FN)(id);
}
static uint32_t rb_stock_slot_len(uint32_t id) {
    return ((uint32_t (*)(uint32_t))(uintptr_t)Z502_RECBEEP_SLOT_LEN_FN)(id);
}
static uint32_t rb_call_play(uint32_t sound_id, RecBeepCb cb) {
    return ((uint32_t (*)(uint32_t, RecBeepCb))(uintptr_t)Z502_RECBEEP_PLAY_FN)(sound_id, cb);
}
static void rb_delay_ms(uint32_t ms) {
    ((void (*)(uint32_t))(uintptr_t)Z502_RECBEEP_TASK_DELAY)(ms);
}
#else
extern uint32_t fx_test_rec_beep_movie_cmd(uint32_t cmd, void *arg);
extern uint64_t fx_test_rec_beep_slot_ptr(uint32_t id);
extern uint32_t fx_test_rec_beep_slot_len(uint32_t id);
extern uint32_t fx_test_rec_beep_play(uint32_t sound_id, RecBeepCb cb);
extern void fx_test_rec_beep_delay(uint32_t ms);
static uint8_t s_host_builtin[2u * (RB_BUILTIN_CAP + 64u)] __attribute__((aligned(64)));
static uint8_t s_host_pcm[2][RB_BUF_CAP] __attribute__((aligned(64)));
static uint8_t *rb_alloc_builtin_mem(void) { return s_host_builtin; }
static uint8_t *rb_alloc_pcm_mem(uint32_t slot) { return s_host_pcm[slot & 1u]; }
static uint32_t rb_stock_movie_cmd(uint32_t cmd, void *arg) { return fx_test_rec_beep_movie_cmd(cmd, arg); }
static uint64_t rb_stock_slot_ptr(uint32_t id) { return fx_test_rec_beep_slot_ptr(id); }
static uint32_t rb_stock_slot_len(uint32_t id) { return fx_test_rec_beep_slot_len(id); }
static uint32_t rb_call_play(uint32_t sound_id, RecBeepCb cb) { return fx_test_rec_beep_play(sound_id, cb); }
static void rb_delay_ms(uint32_t ms) { fx_test_rec_beep_delay(ms); }
#endif

/* Module workers and the shutdown task wait here, and a publish copies the samples with the lock held. They run on
 * one core with different priorities, so waiting must sleep: a spin in the shutdown task would keep the preempted
 * holder from ever running again. The loader tick and the movie command only ever try the lock. */
static int rb_lock(void) {
    for (uint32_t waited = 0u; waited < RECBEEP_LOCK_TICKS; ++waited, rb_delay_ms(1u))
        if (rb_try_lock()) return 1;
    return 0;
}

static uint8_t *rb_align64(uint8_t *p) {
    return (uint8_t *)(((uintptr_t)p + 63u) & ~(uintptr_t)63u);
}

static int16_t rb_sine(uint32_t phase16) {
    uint32_t q = (phase16 >> 14) & 3u;
    uint32_t idx = (phase16 >> 8) & 63u;
    int16_t v = (q & 1u) ? k_qsin[64u - idx] : k_qsin[idx];
    return (q & 2u) ? (int16_t)-v : v;
}

static uint32_t rb_append_tone(uint8_t *buf, uint32_t off, uint32_t freq_hz, uint32_t ms) {
    const uint32_t frames = (RB_RATE_HZ * ms) / 1000u;
    const uint32_t ramp = (RB_RATE_HZ * 4u) / 1000u;
    const uint32_t step = (uint32_t)(((uint64_t)freq_hz * 65536u) / RB_RATE_HZ);
    uint32_t phase = 0u;
    for (uint32_t i = 0u; i < frames && off + 4u <= RB_BUILTIN_CAP; ++i, off += 4u) {
        int32_t sample = 0;
        if (freq_hz) {
            sample = rb_sine(phase);
            if (i < ramp) sample = (sample * (int32_t)i) / (int32_t)ramp;
            else if (frames - i <= ramp) sample = (sample * (int32_t)(frames - i)) / (int32_t)ramp;
            phase = (phase + step) & 0xffffu;
        }
        buf[off + 0u] = (uint8_t)(sample & 0xff);
        buf[off + 1u] = (uint8_t)((sample >> 8) & 0xff);
        buf[off + 2u] = buf[off + 0u];
        buf[off + 3u] = buf[off + 1u];
    }
    return off;
}

static uint32_t rb_pad_align(uint8_t *buf, uint32_t bytes, uint32_t cap) {
    uint32_t padded = ((bytes + RB_ALIGN - 1u) / RB_ALIGN) * RB_ALIGN;
    if (padded > cap) padded = (cap / RB_ALIGN) * RB_ALIGN;
    if (padded > bytes) memset(buf + bytes, 0, padded - bytes);
    fw_flush((uint64_t)(uintptr_t)buf, padded);
    return padded;
}

static int rb_ensure_builtin(uint32_t tone) {
    if (!s.builtin[0]) {
        uint8_t *raw = rb_alloc_builtin_mem();
        if (!raw) return 0;
        s.builtin[0] = rb_align64(raw);
        s.builtin[1] = rb_align64(s.builtin[0] + RB_BUILTIN_CAP);
    }
    if (s.builtin_valid && s.builtin_tone == tone) return 1;
    uint32_t n0 = 0u, n1 = 0u;
    uint32_t built = 0u;
    if (tone == FX_Z502_REC_BEEP_TONE_DOUBLE) {
        n0 = rb_append_tone(s.builtin[0], rb_append_tone(s.builtin[0], rb_append_tone(s.builtin[0], 0u, 1400u, 45u), 0u, 30u), 2000u, 55u);
        n1 = rb_append_tone(s.builtin[1], rb_append_tone(s.builtin[1], rb_append_tone(s.builtin[1], 0u, 2000u, 45u), 0u, 30u), 1400u, 55u);
        built = 1u;
    } else if (tone == FX_Z502_REC_BEEP_TONE_SINGLE) {
        n0 = rb_append_tone(s.builtin[0], 0u, 2000u, 55u);
        n1 = rb_append_tone(s.builtin[1], 0u, 1400u, 55u);
        built = 1u;
    }
    if (!built) {
        /* CLASSIC (and fallback for CUSTOM when no user WAV is loaded in a slot) */
        n0 = rb_append_tone(s.builtin[0], 0u, 2000u, 55u);
        n1 = rb_append_tone(s.builtin[1], rb_append_tone(s.builtin[1], rb_append_tone(s.builtin[1], 0u, 1400u, 45u), 0u, 40u), 1400u, 45u);
    }
    s.builtin_len[0] = rb_pad_align(s.builtin[0], n0, RB_BUILTIN_CAP);
    s.builtin_len[1] = rb_pad_align(s.builtin[1], n1, RB_BUILTIN_CAP);
    s.builtin_tone = tone;
    s.builtin_valid = 1u;
    return 1;
}

static void rb_publish_slot(uint32_t slot, uint32_t tone) {
    uint64_t ptr = 0u;
    uint32_t len = 0u;
    if (tone == FX_Z502_REC_BEEP_TONE_CUSTOM &&
        (s.custom_mask & (1u << slot)) && s.pcm[slot] && s.custom_len[slot]) {
        ptr = (uint64_t)(uintptr_t)s.pcm[slot];
        len = s.custom_len[slot];
    } else if (s.builtin[slot] && s.builtin_len[slot]) {
        ptr = (uint64_t)(uintptr_t)s.builtin[slot];
        len = s.builtin_len[slot];
    }
    if (ptr && len) {
        atomic_store_explicit(&s_slot_ptr[slot], ptr, memory_order_release);
        atomic_store_explicit(&s_slot_len[slot], len, memory_order_release);
        atomic_store_explicit(&s_slot_ready[slot], 1u, memory_order_release);
    } else {
        atomic_store_explicit(&s_slot_ready[slot], 0u, memory_order_release);
    }
}

static void rb_refresh_slots(uint32_t tone) {
    if (!rb_ensure_builtin(tone)) return;
    rb_publish_slot(0u, tone);
    rb_publish_slot(1u, tone);
}

uint64_t fx_z502_rec_beep_slot_ptr(uint32_t id) {
    if ((id == RECBEEP_SOUND_START || id == RECBEEP_SOUND_STOP) &&
        atomic_load_explicit(&s_slot_ready[id - RECBEEP_SOUND_START], memory_order_acquire))
        return atomic_load_explicit(&s_slot_ptr[id - RECBEEP_SOUND_START], memory_order_acquire);
    return rb_stock_slot_ptr(id);
}

uint32_t fx_z502_rec_beep_slot_len(uint32_t id) {
    if ((id == RECBEEP_SOUND_START || id == RECBEEP_SOUND_STOP) &&
        atomic_load_explicit(&s_slot_ready[id - RECBEEP_SOUND_START], memory_order_acquire))
        return atomic_load_explicit(&s_slot_len[id - RECBEEP_SOUND_START], memory_order_acquire);
    return rb_stock_slot_len(id);
}

static uint32_t rb_fire_one(uint32_t slot, RecBeepCb callback) {
    slot &= 1u;
    if (!atomic_load_explicit(&s_slot_ready[slot], memory_order_acquire)) return 0u;
    if (rb_read_u32(Z502_RECBEEP_AUDIO_REC_STATE) != 0u ||
        rb_read_u32(Z502_RECBEEP_AUDIO_BUSY_STATE) != 0u)
        return 0u;
    volatile uint32_t *vol_w = rb_word(Z502_RECBEEP_VOLUME_ADDR, 1);
    if (!vol_w) return 0u;
    uint32_t target = atomic_load_explicit(&s_volume, memory_order_acquire);
    if (target < FX_Z502_REC_BEEP_VOL_MIN || target > FX_Z502_REC_BEEP_VOL_MAX)
        target = FX_Z502_REC_BEEP_VOL_DEFAULT;
    const uint32_t saved_vol = *vol_w;
    *vol_w = target;
    rb_barrier();
    atomic_store_explicit(&s_cb_done, 0u, memory_order_release);
    const uint32_t sound_id = slot ? RECBEEP_SOUND_STOP : RECBEEP_SOUND_START;
    const uint32_t ok = rb_call_play(sound_id, callback);
    *vol_w = saved_vol;
    rb_barrier();
    return ok ? 1u : 0u;
}

static uint32_t rb_wait_steps(uint32_t slot) {
    uint32_t bytes = atomic_load_explicit(&s_slot_len[slot & 1u], memory_order_acquire);
    uint32_t dur_ms = bytes / 192u; /* 48 kHz * 4 B/frame = 192 B/ms */
    uint32_t cap_ms = dur_ms + 120u;
    if (cap_ms > 1200u) cap_ms = 1200u;
    return (cap_ms + RECBEEP_STEP_MS - 1u) / RECBEEP_STEP_MS;
}

/* Enters with the lock held and returns with it released: the movie task never waits for the lock. */
static uint32_t rb_play_sync_one(uint32_t slot) {
    const uint32_t fired = rb_fire_one(slot, rb_done_cb);
    const uint32_t steps = rb_wait_steps(slot);
    /* The movie task sleeps here. s_waiting keeps workers and the tick away from the sound being played. */
    atomic_store_explicit(&s_waiting, fired ? 1u : 0u, memory_order_release);
    rb_unlock();
    if (!fired) return 0u;
    for (uint32_t i = 0u; i < steps; ++i) {
        const uint32_t done = atomic_load_explicit(&s_cb_done, memory_order_acquire);
        if (done) break;
        rb_delay_ms(RECBEEP_STEP_MS);
    }
    /* An idle player also describes a dropped request. Only DONE confirms completion. */
    const uint32_t ok = atomic_load_explicit(&s_cb_done, memory_order_acquire) == 1u;
    if (ok) rb_delay_ms(RECBEEP_SETTLE_MS);
    atomic_store_explicit(&s_waiting, 0u, memory_order_release);
    return ok;
}

static void rb_queue_chime(uint32_t kind, uint32_t slot) {
    s.q_state = Q_PENDING;
    s.q_kind = kind;
    s.q_slot = slot & 1u;
    s.q_deadline = RECBEEP_STOP_DEADLINE_TICKS;
}

static void rb_count_done(uint32_t kind) {
    if (kind == Q_KIND_STOP)
        atomic_fetch_add_explicit(&s_stop_plays, 1u, memory_order_relaxed);
    else
        atomic_fetch_add_explicit(&s_previews, 1u, memory_order_relaxed);
}

static void rb_step_queue(uint32_t audio_rec, uint32_t audio_busy) {
    if (s.q_state == Q_IDLE) return;
    if (s.q_deadline == 0u) {
        s.q_state = Q_IDLE;
        atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
        return;
    }
    --s.q_deadline;
    if (audio_rec != 0u || audio_busy != 0u) return;
    if (rb_fire_one(s.q_slot, 0))
        rb_count_done(s.q_kind);
    else
        atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
    s.q_state = Q_IDLE;
}

static void rb_fill_status(FxZ502RecBeepStatus *st) {
    memset(st, 0, sizeof(*st));
    st->ready = rb_ready();
    st->mode = atomic_load_explicit(&s_mode, memory_order_acquire);
    st->tone = atomic_load_explicit(&s_tone, memory_order_acquire);
    st->volume = atomic_load_explicit(&s_volume, memory_order_acquire);
    st->recording = (st->ready && rb_read_u32(Z502_RECBEEP_MOVIE_STATE) == 2u) ? 1u : 0u;
    st->start_plays = atomic_load_explicit(&s_start_plays, memory_order_acquire);
    st->stop_plays = atomic_load_explicit(&s_stop_plays, memory_order_acquire);
    st->previews = atomic_load_explicit(&s_previews, memory_order_acquire);
    st->skipped = atomic_load_explicit(&s_skipped, memory_order_acquire);
    st->custom_mask = s.custom_mask;
}

static FxResult rb_reply_status(FxServiceReply *a) {
    FxZ502RecBeepStatus st;
    rb_fill_status(&st);
    memcpy(a->data, &st, sizeof(st));
    a->bytes = (uint32_t)sizeof(st);
    return FX_OK;
}

static FxResult rb_config_set(const FxServiceRequest *q, FxServiceReply *a) {
    FxZ502RecBeepConfig cfg;
    if (q->bytes != sizeof(cfg)) return FX_ARGUMENT;
    memcpy(&cfg, q->data, sizeof(cfg));
    if (cfg.reserved || cfg.mode > FX_Z502_REC_BEEP_STOP_ONLY || cfg.tone > FX_Z502_REC_BEEP_TONE_CUSTOM ||
        cfg.volume < FX_Z502_REC_BEEP_VOL_MIN || cfg.volume > FX_Z502_REC_BEEP_VOL_MAX)
        return FX_ARGUMENT;
    if (!rb_ready()) return FX_STATE;
    if (!rb_lock()) return FX_BUSY;
    if (s_waiting) { rb_unlock(); return FX_BUSY; }
    if (!rb_ensure_builtin(cfg.tone)) { rb_unlock(); return FX_BUDGET; }
    atomic_store_explicit(&s_mode, cfg.mode, memory_order_release);
    atomic_store_explicit(&s_tone, cfg.tone, memory_order_release);
    atomic_store_explicit(&s_volume, cfg.volume, memory_order_release);
    rb_refresh_slots(cfg.tone);
    if (cfg.mode == FX_Z502_REC_BEEP_OFF && s.q_kind == Q_KIND_STOP) s.q_state = Q_IDLE;
    rb_unlock();
    return rb_reply_status(a);
}

static FxResult rb_publish_wav(FxPlatformOwner *owner, const FxServiceRequest *q, FxServiceReply *a) {
    FxZ502RecBeepPublishWav p;
    if (q->bytes != sizeof(p)) return FX_ARGUMENT;
    memcpy(&p, q->data, sizeof(p));
    if (p.slot > FX_Z502_REC_BEEP_SLOT_STOP ||
        p.sample_rate_hz != RB_RATE_HZ || p.channels != 2u || p.bytes_per_frame != 4u ||
        !p.frame_count || p.pcm_bytes > RB_MAX_PCM || (p.pcm_bytes & 7u) ||
        (uint64_t)p.frame_count * 4u != p.pcm_bytes || p.reserved[0] || p.reserved[1])
        return FX_ARGUMENT;
    if (!rb_ready()) return FX_STATE;
    if (!rb_lock()) return FX_BUSY;
    if (s_waiting) { rb_unlock(); return FX_BUSY; }
    if (!s.pcm[p.slot]) {
        uint8_t *raw = rb_alloc_pcm_mem(p.slot);
        if (!raw) { rb_unlock(); return FX_BUDGET; }
        s.pcm[p.slot] = rb_align64(raw);
    }
    uint8_t *dst = s.pcm[p.slot];
    FxResult e = fx_platform_module_transfer(owner, p.module_address, dst, p.pcm_bytes, 0u);
    if (e != FX_OK) { rb_unlock(); return e; }
    s.custom_len[p.slot] = rb_pad_align(dst, p.pcm_bytes, RB_PLAY_MAX);
    s.custom_mask |= 1u << p.slot;
    rb_refresh_slots(atomic_load_explicit(&s_tone, memory_order_acquire));
    rb_unlock();
    return rb_reply_status(a);
}

static FxResult rb_clear_wav(const FxServiceRequest *q, FxServiceReply *a) {
    FxZ502RecBeepClearWav c;
    if (q->bytes != sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, sizeof(c));
    if (c.reserved || c.slot > FX_Z502_REC_BEEP_SLOT_BOTH) return FX_ARGUMENT;
    if (!rb_lock()) return FX_BUSY;
    if (s_waiting) { rb_unlock(); return FX_BUSY; }
    if (c.slot == FX_Z502_REC_BEEP_SLOT_BOTH) {
        s.custom_mask = 0u;
        s.custom_len[0] = s.custom_len[1] = 0u;
    } else {
        s.custom_mask &= ~(1u << c.slot);
        s.custom_len[c.slot] = 0u;
    }
    rb_refresh_slots(atomic_load_explicit(&s_tone, memory_order_acquire));
    rb_unlock();
    return rb_reply_status(a);
}

static FxResult rb_preview_op(const FxServiceRequest *q) {
    FxZ502RecBeepPreview p;
    if (q->bytes != sizeof(p)) return FX_ARGUMENT;
    memcpy(&p, q->data, sizeof(p));
    if (p.reserved || p.kind > FX_Z502_REC_BEEP_PREVIEW_STOP) return FX_ARGUMENT;
    if (!rb_ready()) return FX_STATE;
    if (!rb_lock()) return FX_BUSY;
    if (s_waiting) { rb_unlock(); return FX_BUSY; }
    const uint32_t tone = atomic_load_explicit(&s_tone, memory_order_acquire);
    if (!rb_ensure_builtin(tone)) { rb_unlock(); return FX_BUDGET; }
    rb_refresh_slots(tone);
    rb_queue_chime(Q_KIND_PREVIEW, p.kind == FX_Z502_REC_BEEP_PREVIEW_STOP ? 1u : 0u);
    rb_step_queue(rb_read_u32(Z502_RECBEEP_AUDIO_REC_STATE),
                  rb_read_u32(Z502_RECBEEP_AUDIO_BUSY_STATE));
    rb_unlock();
    return FX_OK;
}

uint32_t fx_z502_rec_beep_start_cmd(uint32_t cmd, void *arg) {
    const uint32_t mode = atomic_load_explicit(&s_mode, memory_order_acquire);
    if (cmd == RECBEEP_CMD_START &&
        fx_z63_service_master_allowed() &&
        (mode == FX_Z502_REC_BEEP_BOTH || mode == FX_Z502_REC_BEEP_START_ONLY) &&
        rb_ready()) {
        if (!rb_try_lock()) {
            atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
            return rb_stock_movie_cmd(cmd, arg);
        }
        if (s_waiting || atomic_load_explicit(&s_mode, memory_order_acquire) != mode) {
            rb_unlock();
            return rb_stock_movie_cmd(cmd, arg);
        }
        s.q_state = Q_IDLE;
        rb_refresh_slots(atomic_load_explicit(&s_tone, memory_order_acquire));
        uint32_t ok = rb_play_sync_one(0u);
        if (ok) {
            atomic_fetch_add_explicit(&s_start_plays, 1u, memory_order_relaxed);
        } else {
            atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
        }
    }
    return rb_stock_movie_cmd(cmd, arg);
}

FxResult fx_z502_rec_beep_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    if (!q || !a) return FX_ARGUMENT;
    if (op == FX_Z502_REC_BEEP_OP_CONFIG_SET) return rb_config_set(q, a);
    if (op == FX_Z502_REC_BEEP_OP_PUBLISH_WAV) return rb_publish_wav(owner, q, a);
    if (op == FX_Z502_REC_BEEP_OP_CLEAR_WAV) return rb_clear_wav(q, a);
    if (op == FX_Z502_REC_BEEP_OP_PREVIEW) return rb_preview_op(q);
    if (q->bytes) return FX_ARGUMENT;
    if (op == FX_Z502_REC_BEEP_OP_QUERY) return rb_reply_status(a);
    if (op == FX_Z502_REC_BEEP_OP_CLEAR) {
        if (!rb_lock()) return FX_BUSY;
        atomic_store_explicit(&s_mode, FX_Z502_REC_BEEP_OFF, memory_order_release);
        s.q_state = Q_IDLE;
        rb_unlock();
        return FX_OK;
    }
    return FX_ARGUMENT;
}

void fx_z502_rec_beep_stop(void) {
    const int locked = rb_lock();
    atomic_store_explicit(&s_mode, FX_Z502_REC_BEEP_OFF, memory_order_release);
    atomic_store_explicit(&s_tone, FX_Z502_REC_BEEP_TONE_CLASSIC, memory_order_release);
    atomic_store_explicit(&s_volume, FX_Z502_REC_BEEP_VOL_DEFAULT, memory_order_release);
    atomic_store_explicit(&s_slot_ready[0], 0u, memory_order_release);
    atomic_store_explicit(&s_slot_ready[1], 0u, memory_order_release);
    if (!locked) return;
    s.custom_mask = 0u;
    s.custom_len[0] = s.custom_len[1] = 0u;
    s.was_recording = 0u;
    s.q_state = Q_IDLE;
    rb_unlock();
}

void fx_z502_rec_beep_tick(void) {
    if (!rb_try_lock()) return;
    const uint32_t mode = atomic_load_explicit(&s_mode, memory_order_acquire);
    if (s_waiting || (mode == FX_Z502_REC_BEEP_OFF && s.q_state == Q_IDLE) || !rb_ready()) {
        rb_unlock();
        return;
    }
    const uint32_t mv = rb_read_u32(Z502_RECBEEP_MOVIE_STATE);
    const uint32_t audio_rec = rb_read_u32(Z502_RECBEEP_AUDIO_REC_STATE);
    const uint32_t audio_busy = rb_read_u32(Z502_RECBEEP_AUDIO_BUSY_STATE);
    if (mv == 2u) {
        s.was_recording = 1u;
    } else if (s.was_recording && mv == 0u) {
        s.was_recording = 0u;
        if (mode == FX_Z502_REC_BEEP_BOTH || mode == FX_Z502_REC_BEEP_STOP_ONLY)
            rb_queue_chime(Q_KIND_STOP, 1u);
    }
    rb_step_queue(audio_rec, audio_busy);
    rb_unlock();
}

const FxZ63ModuleService fx_z502_rec_beep_service = {
    .call = fx_z502_rec_beep_call,
    .stop = fx_z502_rec_beep_stop
};
