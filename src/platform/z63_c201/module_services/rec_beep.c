/* camera.video.rec_beep v1 on Nikon Z50II C1.03: video recording start/stop audio chimes.
 *
 * Uses built-in Nikon beep sounds (sound_id 8 = High ~40 ms, sound_id 9 = Low ~40 ms) via the
 * direct play API (Z502_RECBEEP_PLAY_FN), which bypasses Nikon's stock AF Beep On/Off menu gate
 * and does not touch the eight dynamic shutter-sound slots owned by camera.photo.wav_shutter.
 *
 * Start chime: runs in fx_z502_rec_beep_start_cmd() on the single-instruction call hook at
 * Z502_RECBEEP_START_SITE (StartMovieRec -> cmd=4) BEFORE the movie microphone opens, with a
 * bounded completion wait (<=150 ms per tone) plus a brief acoustic settle delay so zero beep
 * bleeds into the recorded video track.
 *
 * Stop chime & menu preview: driven non-blockingly by fx_z502_rec_beep_tick() once both the
 * movie-recording state word and the audio-capture state word return to 0.
 *
 * Session-only, default OFF; beep volume (1..3) is saved and restored immediately around every
 * enqueue call so the stock beep volume word is never left modified. */
#include "services.h"
#include "firmware.h"
#include "ms_addrs.h"
#include "fenestra_memory.h"
#include "port_rec_beep.h"
#include <stdatomic.h>

enum {
    RECBEEP_SOUND_HIGH = 8u,
    RECBEEP_SOUND_LOW  = 9u,
    RECBEEP_CMD_START  = 4u,
    RECBEEP_MSG_START  = 0x04102004u,
    RECBEEP_MSG_DONE   = 0x04102005u,
    RECBEEP_STEP_MS    = 5u,
    RECBEEP_WAIT_STEPS = 30u,   /* 150 ms hard cap per tone */
    RECBEEP_GAP_MS     = 40u,
    RECBEEP_SETTLE_MS  = 15u,
    RECBEEP_STOP_DEADLINE_TICKS = 150u,
    RECBEEP_TONE2_DEADLINE_TICKS = 50u,
    RECBEEP_TONE2_GAP_TICKS = 2u
};

enum {
    Q_IDLE = 0u,
    Q_TONE1 = 1u,
    Q_TONE2 = 2u
};

enum {
    Q_KIND_STOP = 0u,
    Q_KIND_PREVIEW = 1u
};

typedef void (*RecBeepCb)(uint32_t msg, const void *arg);

static _Atomic uint32_t s_mode;
static _Atomic uint32_t s_tone;
static _Atomic uint32_t s_volume = FX_Z502_REC_BEEP_VOL_DEFAULT;
static _Atomic uint32_t s_lock;
static _Atomic uint32_t s_cb_done;
static _Atomic uint32_t s_start_plays;
static _Atomic uint32_t s_stop_plays;
static _Atomic uint32_t s_previews;
static _Atomic uint32_t s_skipped;

static struct {
    uint32_t was_recording;
    uint32_t q_state;
    uint32_t q_kind;
    uint32_t q_tone1;
    uint32_t q_tone2;
    uint32_t q_deadline;
    uint32_t q_gap;
} s;

static void rb_lock(void) {
    uint32_t expected = 0u;
    while (!atomic_compare_exchange_weak_explicit(&s_lock, &expected, 1u,
            memory_order_acquire, memory_order_relaxed))
        expected = 0u;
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
    if (!fw_view(Z502_RECBEEP_START_SITE, 4u)) return 0u;
    if (fw_route(Z502_RECBEEP_START_SITE, Z502_RECBEEP_START_STOCK) != 0u) return 0u;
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
static uint32_t rb_stock_movie_cmd(uint32_t cmd, void *arg) {
    return ((uint32_t (*)(uint32_t, void *))(uintptr_t)Z502_RECBEEP_MOVIE_CMD)(cmd, arg);
}
static uint32_t rb_call_play(uint32_t sound_id, RecBeepCb cb) {
    return ((uint32_t (*)(uint32_t, RecBeepCb))(uintptr_t)Z502_RECBEEP_PLAY_FN)(sound_id, cb);
}
static void rb_delay_ms(uint32_t ms) {
    ((void (*)(uint32_t))(uintptr_t)Z502_RECBEEP_TASK_DELAY)(ms);
}
#else
extern uint32_t fx_test_rec_beep_movie_cmd(uint32_t cmd, void *arg);
extern uint32_t fx_test_rec_beep_play(uint32_t sound_id, RecBeepCb cb);
extern void fx_test_rec_beep_delay(uint32_t ms);
static uint32_t rb_stock_movie_cmd(uint32_t cmd, void *arg) { return fx_test_rec_beep_movie_cmd(cmd, arg); }
static uint32_t rb_call_play(uint32_t sound_id, RecBeepCb cb) { return fx_test_rec_beep_play(sound_id, cb); }
static void rb_delay_ms(uint32_t ms) { fx_test_rec_beep_delay(ms); }
#endif

static void rb_pattern(uint32_t tone, uint32_t is_stop, uint32_t *t1, uint32_t *t2) {
    if (tone == FX_Z502_REC_BEEP_TONE_DOUBLE) {
        *t1 = is_stop ? RECBEEP_SOUND_HIGH : RECBEEP_SOUND_LOW;
        *t2 = is_stop ? RECBEEP_SOUND_LOW  : RECBEEP_SOUND_HIGH;
    } else if (tone == FX_Z502_REC_BEEP_TONE_SINGLE) {
        *t1 = is_stop ? RECBEEP_SOUND_LOW : RECBEEP_SOUND_HIGH;
        *t2 = 0u;
    } else {
        *t1 = is_stop ? RECBEEP_SOUND_LOW : RECBEEP_SOUND_HIGH;
        *t2 = is_stop ? RECBEEP_SOUND_LOW : 0u;
    }
}

static uint32_t rb_fire_one(uint32_t sound_id) {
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
    const uint32_t ok = rb_call_play(sound_id, rb_done_cb);
    *vol_w = saved_vol;
    rb_barrier();
    return ok ? 1u : 0u;
}

static uint32_t rb_play_sync_one(uint32_t sound_id) {
    if (!rb_fire_one(sound_id)) return 0u;
    for (uint32_t i = 0u; i < RECBEEP_WAIT_STEPS; ++i) {
        const uint32_t done = atomic_load_explicit(&s_cb_done, memory_order_acquire);
        if (done == 1u) return 1u;
        if (done == 2u) return 0u;
        rb_delay_ms(RECBEEP_STEP_MS);
    }
    return rb_read_u32(Z502_RECBEEP_AUDIO_BUSY_STATE) == 0u ? 1u : 0u;
}

static void rb_queue_chime(uint32_t kind, uint32_t is_stop, uint32_t tone) {
    uint32_t t1 = 0u, t2 = 0u;
    rb_pattern(tone, is_stop, &t1, &t2);
    s.q_state = Q_TONE1;
    s.q_kind = kind;
    s.q_tone1 = t1;
    s.q_tone2 = t2;
    s.q_deadline = RECBEEP_STOP_DEADLINE_TICKS;
    s.q_gap = 0u;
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
    if (s.q_state == Q_TONE1) {
        if (!rb_fire_one(s.q_tone1)) {
            s.q_state = Q_IDLE;
            atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
            return;
        }
        if (s.q_tone2 != 0u) {
            s.q_state = Q_TONE2;
            s.q_gap = RECBEEP_TONE2_GAP_TICKS;
            s.q_deadline = RECBEEP_TONE2_DEADLINE_TICKS;
        } else {
            s.q_state = Q_IDLE;
            rb_count_done(s.q_kind);
        }
        return;
    }
    if (atomic_load_explicit(&s_cb_done, memory_order_acquire) == 0u) return;
    if (s.q_gap > 0u) { --s.q_gap; return; }
    if (rb_fire_one(s.q_tone2))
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
}

static FxResult rb_config_set(const FxServiceRequest *q, FxServiceReply *a) {
    FxZ502RecBeepConfig cfg;
    if (q->bytes != sizeof(cfg)) return FX_ARGUMENT;
    memcpy(&cfg, q->data, sizeof(cfg));
    if (cfg.reserved ||
        cfg.mode > FX_Z502_REC_BEEP_STOP_ONLY ||
        cfg.tone > FX_Z502_REC_BEEP_TONE_SINGLE ||
        cfg.volume < FX_Z502_REC_BEEP_VOL_MIN ||
        cfg.volume > FX_Z502_REC_BEEP_VOL_MAX)
        return FX_ARGUMENT;
    if (!rb_ready()) return FX_STATE;
    rb_lock();
    atomic_store_explicit(&s_mode, cfg.mode, memory_order_release);
    atomic_store_explicit(&s_tone, cfg.tone, memory_order_release);
    atomic_store_explicit(&s_volume, cfg.volume, memory_order_release);
    if (cfg.mode == FX_Z502_REC_BEEP_OFF && s.q_kind == Q_KIND_STOP)
        s.q_state = Q_IDLE;
    rb_unlock();
    FxZ502RecBeepStatus st;
    rb_fill_status(&st);
    memcpy(a->data, &st, sizeof(st));
    a->bytes = (uint32_t)sizeof(st);
    return FX_OK;
}

static FxResult rb_preview_op(const FxServiceRequest *q) {
    FxZ502RecBeepPreview p;
    if (q->bytes != sizeof(p)) return FX_ARGUMENT;
    memcpy(&p, q->data, sizeof(p));
    if (p.reserved || p.kind > FX_Z502_REC_BEEP_PREVIEW_STOP) return FX_ARGUMENT;
    if (!rb_ready()) return FX_STATE;
    const uint32_t tone = atomic_load_explicit(&s_tone, memory_order_acquire);
    rb_lock();
    rb_queue_chime(Q_KIND_PREVIEW, p.kind == FX_Z502_REC_BEEP_PREVIEW_STOP ? 1u : 0u, tone);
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
        uint32_t t1 = 0u, t2 = 0u;
        rb_pattern(atomic_load_explicit(&s_tone, memory_order_acquire), 0u, &t1, &t2);
        rb_lock();
        s.q_state = Q_IDLE;
        uint32_t ok = rb_play_sync_one(t1);
        if (ok && t2 != 0u) {
            rb_delay_ms(RECBEEP_GAP_MS);
            ok = rb_play_sync_one(t2);
        }
        if (ok) {
            rb_delay_ms(RECBEEP_SETTLE_MS);
            atomic_fetch_add_explicit(&s_start_plays, 1u, memory_order_relaxed);
        } else {
            atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
        }
        rb_unlock();
    }
    return rb_stock_movie_cmd(cmd, arg);
}

FxResult fx_z502_rec_beep_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    (void)owner;
    if (!q || !a) return FX_ARGUMENT;
    if (op == FX_Z502_REC_BEEP_OP_CONFIG_SET) return rb_config_set(q, a);
    if (op == FX_Z502_REC_BEEP_OP_PREVIEW) return rb_preview_op(q);
    if (q->bytes) return FX_ARGUMENT;
    if (op == FX_Z502_REC_BEEP_OP_QUERY) {
        FxZ502RecBeepStatus st;
        rb_fill_status(&st);
        memcpy(a->data, &st, sizeof(st));
        a->bytes = (uint32_t)sizeof(st);
        return FX_OK;
    }
    if (op == FX_Z502_REC_BEEP_OP_CLEAR) {
        rb_lock();
        atomic_store_explicit(&s_mode, FX_Z502_REC_BEEP_OFF, memory_order_release);
        s.q_state = Q_IDLE;
        rb_unlock();
        return FX_OK;
    }
    return FX_ARGUMENT;
}

void fx_z502_rec_beep_stop(void) {
    rb_lock();
    atomic_store_explicit(&s_mode, FX_Z502_REC_BEEP_OFF, memory_order_release);
    atomic_store_explicit(&s_tone, FX_Z502_REC_BEEP_TONE_CLASSIC, memory_order_release);
    atomic_store_explicit(&s_volume, FX_Z502_REC_BEEP_VOL_DEFAULT, memory_order_release);
    s.was_recording = 0u;
    s.q_state = Q_IDLE;
    rb_unlock();
}

void fx_z502_rec_beep_tick(void) {
    const uint32_t mode = atomic_load_explicit(&s_mode, memory_order_acquire);
    if (mode == FX_Z502_REC_BEEP_OFF && s.q_state == Q_IDLE) return;
    if (!rb_ready()) return;
    const uint32_t mv = rb_read_u32(Z502_RECBEEP_MOVIE_STATE);
    const uint32_t audio_rec = rb_read_u32(Z502_RECBEEP_AUDIO_REC_STATE);
    const uint32_t audio_busy = rb_read_u32(Z502_RECBEEP_AUDIO_BUSY_STATE);
    rb_lock();
    if (mv == 2u) {
        s.was_recording = 1u;
    } else if (s.was_recording && mv == 0u) {
        s.was_recording = 0u;
        if (mode == FX_Z502_REC_BEEP_BOTH || mode == FX_Z502_REC_BEEP_STOP_ONLY)
            rb_queue_chime(Q_KIND_STOP, 1u, atomic_load_explicit(&s_tone, memory_order_acquire));
    }
    rb_step_queue(audio_rec, audio_busy);
    rb_unlock();
}

const FxZ63ModuleService fx_z502_rec_beep_service = {
    .call = fx_z502_rec_beep_call,
    .stop = fx_z502_rec_beep_stop
};
