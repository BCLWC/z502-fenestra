/* camera.video.rec_beep v2 on Nikon Z50II C1.03: video recording start/stop chimes & custom WAV.
 *
 * Uses unused Nikon sound IDs 10 (start) and 11 (stop), sharing the proven wav_shutter volume
 * (0xa03a20254, 1..5) and DMA path without touching shutter-sound slots (0..7).
 *
 * In Video Live View, Nikon continuously keeps microphone capture open (codec state 5,
 * lv_audio_state 1), which causes audio_worker (0x40e2f668) to reject playback requests with err=1.
 * When mode-1 live-view capture is active and not recording the movie audio track, this service
 * temporarily stops capture via Nikon's queue API (0x40e31874), plays the chime once codec state
 * reaches IDLE (1), and always resumes capture via 0x40e31764(1, cb) afterward. This also keeps
 * the start chime from bleeding into the recorded video audio track.
 *
 * Session-only, default OFF; volume is saved before enqueueing and restored immediately. */
#include "rec_beep_internal.h"
#include "firmware.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

enum {
    RECBEEP_CMD_START   = 7u,
    RECBEEP_MSG_START   = 0x04102004u,
    RECBEEP_MSG_DONE    = 0x04102005u,
    RECBEEP_MSG_LV_START = 0x04104005u,
    RECBEEP_MSG_LV_STOP  = 0x04104006u,
    RECBEEP_CODEC_IDLE  = 1u,
    RECBEEP_LV_AUDIO_MOVIE = 1u,
    RECBEEP_STEP_MS     = 5u,
    RECBEEP_SETTLE_MS   = 15u,
    RECBEEP_LV_WAIT_STEPS = 80u,
    RECBEEP_STOP_DEADLINE_TICKS = 150u,
    RECBEEP_LV_DEADLINE_TICKS = 40u,
    RECBEEP_PLAY_DEADLINE_TICKS = 120u,
    RECBEEP_LOCK_TICKS  = 500u
};

enum {
    Q_IDLE = 0u,
    Q_PENDING = 1u,
    Q_PAUSING_LV = 2u,
    Q_PLAYING = 3u,
    Q_RESUMING_LV = 4u
};
enum { Q_KIND_STOP = 0u, Q_KIND_PREVIEW = 1u };

typedef void (*RecBeepCb)(uint32_t msg, const void *arg);

static _Atomic uint32_t s_mode;
static _Atomic uint32_t s_tone;
static _Atomic uint32_t s_volume = FX_Z502_REC_BEEP_VOL_DEFAULT;
static _Atomic uint32_t s_lock;
static _Atomic uint32_t s_cb_done;
static _Atomic uint32_t s_lv_done;
static _Atomic uint32_t s_waiting; /* set under s_lock, cleared by the movie task without it */
static _Atomic uint32_t s_start_plays;
static _Atomic uint32_t s_stop_plays;
static _Atomic uint32_t s_previews;
static _Atomic uint32_t s_skipped;

static struct {
    uint32_t was_recording;
    uint32_t q_state;
    uint32_t q_kind;
    uint32_t q_slot;
    uint32_t q_deadline;
    uint32_t q_lv_paused;
    uint32_t pcm_dirty;
    uint32_t pending_preview;
    uint32_t pending_preview_slot;
    uint32_t q_cancel;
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
           rb_word(Z502_RECBEEP_CODEC_STATE, 0) &&
           rb_word(Z502_RECBEEP_LV_AUDIO_STATE, 0) &&
           rb_word(Z502_RECBEEP_LV_AUDIO_REC, 0) &&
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

static void rb_lv_cb(uint32_t msg, const void *arg) {
    (void)arg;
    if (msg == RECBEEP_MSG_LV_STOP || msg == RECBEEP_MSG_LV_START)
        atomic_store_explicit(&s_lv_done, msg, memory_order_release);
}

#if defined(__aarch64__) && defined(FX_FREESTANDING)
static void rb_stock_movie_cmd(uint32_t id, uint32_t a1, uint32_t a2, uint32_t a3) {
    ((void (*)(uint32_t, uint32_t, uint32_t, uint32_t))(uintptr_t)Z502_RECBEEP_MOVIE_CMD)(id, a1, a2, a3);
}
static uint32_t rb_call_play(uint32_t sound_id, RecBeepCb cb) {
    return ((uint32_t (*)(uint32_t, RecBeepCb))(uintptr_t)Z502_RECBEEP_PLAY_FN)(sound_id, cb);
}
static void rb_call_lv_stop(RecBeepCb cb) {
    ((void (*)(RecBeepCb))(uintptr_t)Z502_RECBEEP_LV_STOP_FN)(cb);
}
static void rb_call_lv_start(uint32_t mode_idx, RecBeepCb cb) {
    ((void (*)(uint32_t, RecBeepCb))(uintptr_t)Z502_RECBEEP_LV_START_FN)(mode_idx, cb);
}
static void rb_delay_ms(uint32_t ms) {
    ((void (*)(uint32_t))(uintptr_t)Z502_RECBEEP_TASK_DELAY)(ms);
}
#else
extern void fx_test_rec_beep_movie_cmd(uint32_t id, uint32_t a1, uint32_t a2, uint32_t a3);
extern uint32_t fx_test_rec_beep_play(uint32_t sound_id, RecBeepCb cb);
extern void fx_test_rec_beep_lv_stop(RecBeepCb cb);
extern void fx_test_rec_beep_lv_start(uint32_t mode_idx, RecBeepCb cb);
extern void fx_test_rec_beep_delay(uint32_t ms);
static void rb_stock_movie_cmd(uint32_t id, uint32_t a1, uint32_t a2, uint32_t a3) {
    fx_test_rec_beep_movie_cmd(id, a1, a2, a3);
}
static uint32_t rb_call_play(uint32_t sound_id, RecBeepCb cb) { return fx_test_rec_beep_play(sound_id, cb); }
static void rb_call_lv_stop(RecBeepCb cb) { fx_test_rec_beep_lv_stop(cb); }
static void rb_call_lv_start(uint32_t mode_idx, RecBeepCb cb) { fx_test_rec_beep_lv_start(mode_idx, cb); }
static void rb_delay_ms(uint32_t ms) { fx_test_rec_beep_delay(ms); }
#endif

/* Module workers and the shutdown task sleep while waiting: a spin would starve the preempted holder.
 * The loader tick and the movie command only ever try the lock. */
static int rb_lock(void) {
    for (uint32_t waited = 0u; waited < RECBEEP_LOCK_TICKS; ++waited, rb_delay_ms(1u))
        if (rb_try_lock()) return 1;
    return 0;
}

static uint32_t rb_fire_one(uint32_t slot, RecBeepCb callback) {
    slot &= 1u;
    if (!rb_pcm_slot_ready(slot)) return 0u;
    if (rb_read_u32(Z502_RECBEEP_AUDIO_REC_STATE) != 0u ||
        rb_read_u32(Z502_RECBEEP_AUDIO_BUSY_STATE) != 0u ||
        rb_read_u32(Z502_RECBEEP_CODEC_STATE) != RECBEEP_CODEC_IDLE)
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
    const uint32_t ok = rb_call_play(slot ? RECBEEP_SOUND_STOP : RECBEEP_SOUND_START, callback);
    *vol_w = saved_vol;
    rb_barrier();
    return ok ? 1u : 0u;
}

static uint32_t rb_wait_steps(uint32_t slot) {
    uint32_t cap_ms = (rb_pcm_slot_len(slot) / 192u) + 120u; /* 48 kHz * 4 B/frame = 192 B/ms */
    if (cap_ms > 1200u) cap_ms = 1200u;
    return (cap_ms + RECBEEP_STEP_MS - 1u) / RECBEEP_STEP_MS;
}

static void rb_wait_lv_msg(uint32_t want_msg) {
    for (uint32_t i = 0u; i < RECBEEP_LV_WAIT_STEPS; ++i) {
        if (atomic_load_explicit(&s_lv_done, memory_order_acquire) == want_msg) break;
        rb_delay_ms(RECBEEP_STEP_MS);
    }
}

/* Enters with the lock held and returns with it released: the movie task never waits for the lock. */
static uint32_t rb_play_sync_one(uint32_t slot) {
    if (rb_read_u32(Z502_RECBEEP_LV_AUDIO_REC) != 0u) { rb_unlock(); return 0u; }
    const uint32_t lv_open = rb_read_u32(Z502_RECBEEP_LV_AUDIO_STATE);
    const uint32_t need_pause = (lv_open == RECBEEP_LV_AUDIO_MOVIE) ? 1u : 0u;
    if (lv_open != 0u && !need_pause) { rb_unlock(); return 0u; }
    const uint32_t steps = rb_wait_steps(slot);
    atomic_store_explicit(&s_waiting, 1u, memory_order_release);
    rb_unlock();

    uint32_t paused_ok = 1u;
    if (need_pause) {
        atomic_store_explicit(&s_lv_done, 0u, memory_order_release);
        rb_call_lv_stop(rb_lv_cb);
        rb_wait_lv_msg(RECBEEP_MSG_LV_STOP);
        paused_ok = (atomic_load_explicit(&s_lv_done, memory_order_acquire) == RECBEEP_MSG_LV_STOP);
    }
    uint32_t ok = 0u;
    if (paused_ok && rb_fire_one(slot, rb_done_cb)) {
        for (uint32_t i = 0u; i < steps; ++i) {
            if (atomic_load_explicit(&s_cb_done, memory_order_acquire)) break;
            rb_delay_ms(RECBEEP_STEP_MS);
        }
        /* An idle player also describes a dropped request. Only DONE confirms completion. */
        ok = (atomic_load_explicit(&s_cb_done, memory_order_acquire) == 1u);
        if (ok) rb_delay_ms(RECBEEP_SETTLE_MS);
    }
    /* Always restore live-view mic capture if we paused it, even on error or timeout. */
    if (need_pause) {
        atomic_store_explicit(&s_lv_done, 0u, memory_order_release);
        rb_call_lv_start(1u, rb_lv_cb);
        rb_wait_lv_msg(RECBEEP_MSG_LV_START);
    }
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
    if (kind == Q_KIND_STOP) atomic_fetch_add_explicit(&s_stop_plays, 1u, memory_order_relaxed);
    else atomic_fetch_add_explicit(&s_previews, 1u, memory_order_relaxed);
}

static int rb_is_recording(uint32_t mv) {
    return mv == 1u || mv == 3u;
}

static void rb_begin_lv_resume(void) {
    atomic_store_explicit(&s_lv_done, 0u, memory_order_release);
    rb_call_lv_start(1u, rb_lv_cb);
    s.q_state = Q_RESUMING_LV;
    s.q_deadline = RECBEEP_LV_DEADLINE_TICKS;
}

static void rb_set_cfg_atomics(const FxZ502RecBeepConfig *cfg) {
    atomic_store_explicit(&s_mode, cfg->mode, memory_order_release);
    atomic_store_explicit(&s_tone, cfg->tone, memory_order_release);
    atomic_store_explicit(&s_volume, cfg->volume, memory_order_release);
}
static void rb_drain_idle_updates(void) {
    if (s.pcm_dirty) {
        const uint32_t tone = atomic_load_explicit(&s_tone, memory_order_acquire);
        s.pcm_dirty = 0u;
        if (rb_pcm_ensure_builtin(tone)) rb_pcm_refresh_slots(tone);
    }
    if (s.pending_preview) {
        const uint32_t pslot = s.pending_preview_slot;
        s.pending_preview = 0u;
        rb_queue_chime(Q_KIND_PREVIEW, pslot);
    }
}
static void rb_step_queue(uint32_t mv, uint32_t audio_rec, uint32_t audio_busy) {
    if (s.q_state == Q_IDLE) return;
    if (s.q_state == Q_PENDING) {
        if (s.q_deadline == 0u) { s.q_state = Q_IDLE; atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed); return; }
        --s.q_deadline;
        if (mv || audio_rec || audio_busy || rb_read_u32(Z502_RECBEEP_LV_AUDIO_REC)) return;
        if (rb_read_u32(Z502_RECBEEP_CODEC_STATE) == RECBEEP_CODEC_IDLE) {
            if (rb_fire_one(s.q_slot, 0)) rb_count_done(s.q_kind);
            else atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
            s.q_state = Q_IDLE;
        } else if (rb_read_u32(Z502_RECBEEP_LV_AUDIO_STATE) == RECBEEP_LV_AUDIO_MOVIE) {
            atomic_store_explicit(&s_lv_done, 0u, memory_order_release);
            rb_call_lv_stop(rb_lv_cb);
            s.q_lv_paused = 1u; s.q_state = Q_PAUSING_LV; s.q_deadline = RECBEEP_LV_DEADLINE_TICKS;
        }
    } else if (s.q_state == Q_PAUSING_LV) {
        if (atomic_load_explicit(&s_lv_done, memory_order_acquire) == RECBEEP_MSG_LV_STOP) {
            if (s.q_cancel || mv || audio_rec) rb_begin_lv_resume();
            else if (rb_fire_one(s.q_slot, rb_done_cb)) { s.q_state = Q_PLAYING; s.q_deadline = RECBEEP_PLAY_DEADLINE_TICKS; }
            else { atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed); rb_begin_lv_resume(); }
        } else if (s.q_deadline == 0u) { atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed); rb_begin_lv_resume(); }
        else --s.q_deadline;
    } else if (s.q_state == Q_PLAYING) {
        const uint32_t done = atomic_load_explicit(&s_cb_done, memory_order_acquire);
        if (done == 1u) { if (!s.q_cancel) rb_count_done(s.q_kind); rb_begin_lv_resume(); }
        else if (done || s.q_deadline == 0u) { atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed); rb_begin_lv_resume(); }
        else --s.q_deadline;
    } else if (s.q_state == Q_RESUMING_LV) {
        if (atomic_load_explicit(&s_lv_done, memory_order_acquire) == RECBEEP_MSG_LV_START || s.q_deadline == 0u) {
            const uint32_t cancelled = s.q_cancel;
            s.q_lv_paused = 0u; s.q_cancel = 0u; s.q_state = Q_IDLE;
            if (!cancelled) rb_drain_idle_updates();
        } else --s.q_deadline;
    }
}

static void rb_abort_inflight_for_start(void) {
    const uint32_t prev_state = s.q_state;
    const uint32_t prev_slot = s.q_slot;
    const uint32_t was_paused = s.q_lv_paused;
    s.pending_preview = 0u;
    s.q_cancel = 0u;
    if (!was_paused) { rb_unlock(); return; }
    atomic_store_explicit(&s_waiting, 1u, memory_order_release);
    s.q_state = Q_IDLE;
    s.q_lv_paused = 0u;
    rb_unlock();
    if (prev_state == Q_PAUSING_LV) {
        rb_wait_lv_msg(RECBEEP_MSG_LV_STOP);
    } else if (prev_state == Q_PLAYING) {
        const uint32_t steps = rb_wait_steps(prev_slot);
        for (uint32_t i = 0u; i < steps; ++i) {
            if (atomic_load_explicit(&s_cb_done, memory_order_acquire)) break;
            rb_delay_ms(RECBEEP_STEP_MS);
        }
    }
    if (prev_state != Q_RESUMING_LV ||
        atomic_load_explicit(&s_lv_done, memory_order_acquire) != RECBEEP_MSG_LV_START) {
        atomic_store_explicit(&s_lv_done, 0u, memory_order_release);
        rb_call_lv_start(1u, rb_lv_cb);
        for (uint32_t i = 0u; i < RECBEEP_LV_WAIT_STEPS; ++i) {
            if (atomic_load_explicit(&s_lv_done, memory_order_acquire) == RECBEEP_MSG_LV_START ||
                rb_read_u32(Z502_RECBEEP_LV_AUDIO_STATE) == RECBEEP_LV_AUDIO_MOVIE)
                break;
            rb_delay_ms(RECBEEP_STEP_MS);
        }
    }
    atomic_store_explicit(&s_waiting, 0u, memory_order_release);
}

static FxResult rb_reply_status(FxServiceReply *a) {
    FxZ502RecBeepStatus st;
    memset(&st, 0, sizeof(st));
    st.ready = rb_ready();
    st.mode = atomic_load_explicit(&s_mode, memory_order_acquire);
    st.tone = atomic_load_explicit(&s_tone, memory_order_acquire);
    st.volume = atomic_load_explicit(&s_volume, memory_order_acquire);
    st.recording = (st.ready && rb_is_recording(rb_read_u32(Z502_RECBEEP_MOVIE_STATE))) ? 1u : 0u;
    st.start_plays = atomic_load_explicit(&s_start_plays, memory_order_acquire);
    st.stop_plays = atomic_load_explicit(&s_stop_plays, memory_order_acquire);
    st.previews = atomic_load_explicit(&s_previews, memory_order_acquire);
    st.skipped = atomic_load_explicit(&s_skipped, memory_order_acquire);
    st.custom_mask = rb_pcm_custom_mask();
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
    if (s.q_lv_paused) {
        rb_set_cfg_atomics(&cfg);
        s.pcm_dirty = 1u;
        rb_unlock();
        return rb_reply_status(a);
    }
    if (!rb_pcm_ensure_builtin(cfg.tone)) { rb_unlock(); return FX_BUDGET; }
    rb_set_cfg_atomics(&cfg);
    rb_pcm_refresh_slots(cfg.tone);
    if (cfg.mode == FX_Z502_REC_BEEP_OFF && s.q_state == Q_PENDING && s.q_kind == Q_KIND_STOP)
        s.q_state = Q_IDLE;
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
    if (s_waiting || s.q_lv_paused) { rb_unlock(); return FX_BUSY; }
    FxResult e = rb_pcm_publish_wav(owner, p.slot, p.module_address, p.pcm_bytes,
                                    atomic_load_explicit(&s_tone, memory_order_acquire));
    rb_unlock(); return (e == FX_OK) ? rb_reply_status(a) : e;
}
static FxResult rb_stream_wav(uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    if (!rb_ready()) return FX_STATE;
    if (!rb_lock()) return FX_BUSY;
    if (s_waiting || s.q_lv_paused) { rb_unlock(); return FX_BUSY; }
    FxResult e = rb_pcm_stream_op(op, q, atomic_load_explicit(&s_tone, memory_order_acquire));
    rb_unlock(); return (e == FX_OK && op == FX_Z502_REC_BEEP_OP_WAV_COMMIT) ? rb_reply_status(a) : e;
}
static FxResult rb_clear_wav(const FxServiceRequest *q, FxServiceReply *a) {
    FxZ502RecBeepClearWav c;
    if (q->bytes != sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, sizeof(c));
    if (c.reserved || c.slot > FX_Z502_REC_BEEP_SLOT_BOTH) return FX_ARGUMENT;
    if (!rb_lock()) return FX_BUSY;
    if (s_waiting || s.q_lv_paused) { rb_unlock(); return FX_BUSY; }
    rb_pcm_clear_wav(c.slot, atomic_load_explicit(&s_tone, memory_order_acquire));
    rb_unlock(); return rb_reply_status(a);
}
static FxResult rb_preview_op(const FxServiceRequest *q) {
    FxZ502RecBeepPreview p;
    if (q->bytes != sizeof(p)) return FX_ARGUMENT;
    memcpy(&p, q->data, sizeof(p));
    if (p.reserved || p.kind > FX_Z502_REC_BEEP_PREVIEW_STOP) return FX_ARGUMENT;
    if (!rb_ready()) return FX_STATE;
    if (!rb_lock()) return FX_BUSY;
    if (s_waiting) { rb_unlock(); return FX_BUSY; }
    const uint32_t pslot = (p.kind == FX_Z502_REC_BEEP_PREVIEW_STOP) ? 1u : 0u;
    if (s.q_lv_paused) { s.pending_preview = 1u; s.pending_preview_slot = pslot; rb_unlock(); return FX_OK; }
    const uint32_t tone = atomic_load_explicit(&s_tone, memory_order_acquire);
    if (!rb_pcm_ensure_builtin(tone)) { rb_unlock(); return FX_BUDGET; }
    rb_pcm_refresh_slots(tone);
    rb_queue_chime(Q_KIND_PREVIEW, pslot);
    rb_step_queue(rb_read_u32(Z502_RECBEEP_MOVIE_STATE),
                  rb_read_u32(Z502_RECBEEP_AUDIO_REC_STATE),
                  rb_read_u32(Z502_RECBEEP_AUDIO_BUSY_STATE));
    rb_unlock(); return FX_OK;
}
void fx_z502_rec_beep_start_cmd(uint32_t id, uint32_t a1, uint32_t a2, uint32_t a3) {
    const uint32_t mode = atomic_load_explicit(&s_mode, memory_order_acquire);
    const int want_start = fx_z63_service_master_allowed() &&
                           (mode == FX_Z502_REC_BEEP_BOTH || mode == FX_Z502_REC_BEEP_START_ONLY);
    if (id == RECBEEP_CMD_START && rb_ready()) {
        if (!rb_try_lock()) {
            if (want_start) atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
            rb_stock_movie_cmd(id, a1, a2, a3); return;
        }
        if (s_waiting) { rb_unlock(); rb_stock_movie_cmd(id, a1, a2, a3); return; }
        if (s.q_state == Q_PENDING) s.q_state = Q_IDLE;
        else if (s.q_state != Q_IDLE) {
            rb_abort_inflight_for_start();
            if (want_start) atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
            rb_stock_movie_cmd(id, a1, a2, a3); return;
        }
        if (!want_start || atomic_load_explicit(&s_mode, memory_order_acquire) != mode) {
            rb_unlock(); rb_stock_movie_cmd(id, a1, a2, a3); return;
        }
        rb_pcm_refresh_slots(atomic_load_explicit(&s_tone, memory_order_acquire));
        if (rb_play_sync_one(0u)) atomic_fetch_add_explicit(&s_start_plays, 1u, memory_order_relaxed);
        else atomic_fetch_add_explicit(&s_skipped, 1u, memory_order_relaxed);
    }
    rb_stock_movie_cmd(id, a1, a2, a3);
}
FxResult fx_z502_rec_beep_call(FxPlatformOwner *owner, uint32_t op, const FxServiceRequest *q, FxServiceReply *a) {
    if (!q || !a) return FX_ARGUMENT;
    if (op == FX_Z502_REC_BEEP_OP_CONFIG_SET) return rb_config_set(q, a);
    if (op == FX_Z502_REC_BEEP_OP_PUBLISH_WAV) return rb_publish_wav(owner, q, a);
    if (op == FX_Z502_REC_BEEP_OP_WAV_BEGIN || op == FX_Z502_REC_BEEP_OP_WAV_CHUNK ||
        op == FX_Z502_REC_BEEP_OP_WAV_COMMIT) return rb_stream_wav(op, q, a);
    if (op == FX_Z502_REC_BEEP_OP_CLEAR_WAV) return rb_clear_wav(q, a);
    if (op == FX_Z502_REC_BEEP_OP_PREVIEW) return rb_preview_op(q);
    if (q->bytes) return FX_ARGUMENT;
    if (op == FX_Z502_REC_BEEP_OP_QUERY) return rb_reply_status(a);
    if (op == FX_Z502_REC_BEEP_OP_CLEAR) {
        if (!rb_lock()) return FX_BUSY;
        atomic_store_explicit(&s_mode, FX_Z502_REC_BEEP_OFF, memory_order_release);
        s.pending_preview = 0u;
        if (s.q_lv_paused) { if (s.q_state == Q_PAUSING_LV || s.q_state == Q_PLAYING) s.q_cancel = 1u; }
        else { s.q_cancel = 0u; s.q_state = Q_IDLE; }
        rb_unlock(); return FX_OK;
    }
    return FX_ARGUMENT;
}
void fx_z502_rec_beep_stop(void) {
    const int locked = rb_lock();
    atomic_store_explicit(&s_mode, FX_Z502_REC_BEEP_OFF, memory_order_release);
    atomic_store_explicit(&s_tone, FX_Z502_REC_BEEP_TONE_CLASSIC, memory_order_release);
    atomic_store_explicit(&s_volume, FX_Z502_REC_BEEP_VOL_DEFAULT, memory_order_release);
    for (uint32_t i = 0u; i < RECBEEP_PLAY_DEADLINE_TICKS &&
         atomic_load_explicit(&s_waiting, memory_order_acquire); ++i) rb_delay_ms(RECBEEP_STEP_MS);
    if (!locked) { rb_pcm_stop_slots(); return; }
    if (s.q_lv_paused) { rb_abort_inflight_for_start(); if (!rb_lock()) { rb_pcm_stop_slots(); return; } }
    else { s.q_cancel = 0u; s.q_state = Q_IDLE; }
    rb_pcm_stop_slots(); rb_pcm_reset_custom();
    s.was_recording = 0u; s.pending_preview = 0u; s.pcm_dirty = 0u;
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
    if (rb_is_recording(mv)) {
        s.was_recording = 1u;
    } else if (s.was_recording && mv == 0u && s.q_state == Q_IDLE) {
        s.was_recording = 0u;
        if (mode == FX_Z502_REC_BEEP_BOTH || mode == FX_Z502_REC_BEEP_STOP_ONLY)
            rb_queue_chime(Q_KIND_STOP, 1u);
    }
    rb_step_queue(mv, audio_rec, audio_busy);
    rb_unlock();
}

const FxZ63ModuleService fx_z502_rec_beep_service = {
    .call = fx_z502_rec_beep_call,
    .stop = fx_z502_rec_beep_stop
};
