/* Real Z50II Slot 21 camera.video.rec_beep v2 dispatch, MovieRecordApplicationService start hook,
 * slot-10/11 PCM redirection, built-in integer synth, custom WAV publish/clear/fallback,
 * volume 1..5 save/restore, Video Live View mic-capture pause/resume, error recovery, and
 * rollback tests with mock RAM. */
#include <assert.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include "services.h"
#include "ms_addrs.h"
#include "port_rec_beep.h"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_wav_shutter_service = {0};
void fx_z502_wav_shutter_tick(void) {}
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}

extern void fx_z502_rec_beep_start_cmd(uint32_t id, uint32_t a1, uint32_t a2, uint32_t a3);
extern uint64_t fx_z502_rec_beep_slot_ptr(uint32_t id);
extern uint32_t fx_z502_rec_beep_slot_len(uint32_t id);

typedef void (*TestCb)(uint32_t msg, const void *arg);

static int master = 1, mapped = 1;
static uint32_t live_start_site = 0x94000001u;
static uint32_t live_ptr_site = 0x94000002u;
static uint32_t live_len_open_site = 0x94000003u;
static uint32_t live_len_dma_site = 0x94000004u;
static uint32_t movie_state = 0u, audio_rec = 0u, audio_busy = 0u, wav_volume = 1u;
static uint32_t codec_state = 1u, lv_audio_state = 0u, lv_audio_rec = 0u;

static uint32_t movie_cmd_calls, last_cmd;
static uint32_t movie_cmd_seen_codec, movie_cmd_seen_lv_audio;
static uint32_t play_calls, play_async_mode, delay_ms_total;
static uint32_t lv_stop_calls, lv_start_calls, last_lv_start_mode, lv_async_mode;
static uint32_t played_ids[32], played_vols[32];
static uint64_t played_ptrs[32];
static uint32_t played_lens[32];
static uint32_t stock_ptr_calls, stock_len_calls;
static TestCb pending_cb, pending_lv_cb;
static uint32_t pending_sound_id, pending_lv_msg;
static int contend;
extern const FxZ63ModuleService fx_z502_rec_beep_service;
static uint8_t test_wav_a[768];
static uint8_t test_wav_b[576];

FxResult fx_platform_module_transfer(FxPlatformOwner *owner, uint64_t addr, void *buf, uint32_t bytes, uint32_t write) {
    (void)owner;
    if (write) return FX_ARGUMENT;
    if (!addr || !bytes) return FX_ARGUMENT;
    memcpy(buf, (const void *)(uintptr_t)addr, bytes);
    if (contend) {
        /* The worker is preempted here with the lock held: a stop from the shutdown task must sleep, and give up
         * in the end, instead of spinning. */
        contend = 0;
        const uint32_t before = delay_ms_total;
        fx_z502_rec_beep_service.stop();
        assert(delay_ms_total > before && delay_ms_total - before <= 1000u);
    }
    return FX_OK;
}

int fx_z63_port_master_on(void) { return master; }

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (!mapped) return 0;
    assert(bytes == 4u);
    if (at == Z502_RECBEEP_START_SITE) return (const uint8_t *)&live_start_site;
    if (at == Z502_RECBEEP_SLOT_PTR_SITE) return (const uint8_t *)&live_ptr_site;
    if (at == Z502_RECBEEP_SLOT_LEN_OPEN_SITE) return (const uint8_t *)&live_len_open_site;
    if (at == Z502_RECBEEP_SLOT_LEN_DMA_SITE) return (const uint8_t *)&live_len_dma_site;
    if (at == Z502_RECBEEP_MOVIE_STATE) return (const uint8_t *)&movie_state;
    if (at == Z502_RECBEEP_AUDIO_REC_STATE) return (const uint8_t *)&audio_rec;
    if (at == Z502_RECBEEP_AUDIO_BUSY_STATE) return (const uint8_t *)&audio_busy;
    if (at == Z502_RECBEEP_VOLUME_ADDR) return (const uint8_t *)&wav_volume;
    if (at == Z502_RECBEEP_CODEC_STATE) return (const uint8_t *)&codec_state;
    if (at == Z502_RECBEEP_LV_AUDIO_STATE) return (const uint8_t *)&lv_audio_state;
    if (at == Z502_RECBEEP_LV_AUDIO_REC) return (const uint8_t *)&lv_audio_rec;
    assert(0);
    return 0;
}

void fx_test_rec_beep_movie_cmd(uint32_t id, uint32_t a1, uint32_t a2, uint32_t a3) {
    (void)a1; (void)a2; (void)a3;
    ++movie_cmd_calls;
    last_cmd = id;
    movie_cmd_seen_codec = codec_state;
    movie_cmd_seen_lv_audio = lv_audio_state;
}

uint64_t fx_test_rec_beep_slot_ptr(uint32_t id) {
    ++stock_ptr_calls;
    return 0x11110000u + id;
}

uint32_t fx_test_rec_beep_slot_len(uint32_t id) {
    ++stock_len_calls;
    return 0x2000u + id;
}

static void complete_lv_pending(void) {
    if (!pending_lv_cb) return;
    TestCb cb = pending_lv_cb;
    uint32_t msg = pending_lv_msg;
    pending_lv_cb = 0;
    if (msg == 0x04104006u) {
        lv_audio_state = 0u;
        codec_state = 1u;
    } else if (msg == 0x04104005u) {
        lv_audio_state = 1u;
        codec_state = 5u;
    }
    cb(msg, 0);
}

void fx_test_rec_beep_lv_stop(TestCb cb) {
    ++lv_stop_calls;
    if (lv_async_mode) {
        pending_lv_cb = cb;
        pending_lv_msg = 0x04104006u;
    } else {
        lv_audio_state = 0u;
        codec_state = 1u;
        if (cb) cb(0x04104006u, 0);
    }
}

void fx_test_rec_beep_lv_start(uint32_t mode_idx, TestCb cb) {
    ++lv_start_calls;
    last_lv_start_mode = mode_idx;
    if (lv_async_mode) {
        pending_lv_cb = cb;
        pending_lv_msg = 0x04104005u;
    } else {
        lv_audio_state = 1u;
        codec_state = 5u;
        if (cb) cb(0x04104005u, 0);
    }
}

uint32_t fx_test_rec_beep_play(uint32_t sound_id, TestCb cb) {
    /* Mirror audio_worker (0x40e2f668): playback is rejected unless codec is IDLE (1). */
    assert(codec_state == 1u);
    assert(play_calls < 32u);
    played_ids[play_calls] = sound_id;
    played_vols[play_calls] = wav_volume;
    played_ptrs[play_calls] = fx_z502_rec_beep_slot_ptr(sound_id);
    played_lens[play_calls] = fx_z502_rec_beep_slot_len(sound_id);
    ++play_calls;
    if (play_async_mode) {
        pending_cb = cb;
        pending_sound_id = sound_id;
        audio_busy = 1u;
    } else if (cb) {
        uint32_t ev[2] = {sound_id, 0u};
        cb(0x04102005u, ev);
    }
    return 1u;
}

static void complete_play_pending(void) {
    if (!pending_cb) return;
    if (play_async_mode == 3u) {
        audio_busy = 0u;
        return;
    }
    TestCb cb = pending_cb;
    uint32_t ev[2] = {pending_sound_id, play_async_mode == 2u ? 1u : 0u};
    uint32_t msg = play_async_mode == 2u ? 0x04102004u : 0x04102005u;
    pending_cb = 0;
    audio_busy = 0u;
    cb(msg, ev);
}

void fx_test_rec_beep_delay(uint32_t ms) {
    delay_ms_total += ms;
    /* The loader can run while MovieRecordApplicationService waits for the audio task. */
    fx_z63_module_services_tick();
    complete_lv_pending();
    complete_play_pending();
}

static FxServiceReply reply;
static uint64_t token = 11u;

static FxResult dispatch(uint32_t op, uint64_t tok) {
    FxNamedBinding b = {.bytes = 21u};
    static uint64_t cookie;
    return fx_z63_module_service_resource(0, op, &b, 0, tok, &cookie, 0, 0);
}

static FxResult call_op(uint32_t sub, const void *data, uint32_t n) {
    static const uint8_t zero[8];
    FxNamedBinding b = {.bytes = 21u};
    static uint64_t cookie;
    FxServiceRequest q = {.bytes = n};
    q.arg[2] = sub;
    if (n) memcpy(q.data, data ? data : zero, n);
    FxServiceReply a = {0};
    FxResult r = fx_z63_module_service_resource(0, FX_RESOURCE_CALL, &b, 0, token, &cookie, &q, &a);
    if (r == FX_OK) reply = a;
    return r;
}

static FxZ502RecBeepStatus query_status(void) {
    assert(call_op(FX_Z502_REC_BEEP_OP_QUERY, 0, 0) == FX_OK);
    FxZ502RecBeepStatus st;
    assert(reply.bytes == sizeof(st));
    memcpy(&st, reply.data, sizeof(st));
    return st;
}

static FxResult set_cfg(uint32_t mode, uint32_t tone, uint32_t volume, uint32_t reserved) {
    FxZ502RecBeepConfig c = {mode, tone, volume, reserved};
    return call_op(FX_Z502_REC_BEEP_OP_CONFIG_SET, &c, sizeof(c));
}

static FxResult publish_wav(uint32_t slot, const void *buf, uint32_t bytes) {
    FxZ502RecBeepPublishWav p = {
        .module_address = (uint64_t)(uintptr_t)buf,
        .slot = slot,
        .sample_rate_hz = 48000u,
        .channels = 2u,
        .bytes_per_frame = 4u,
        .frame_count = bytes / 4u,
        .pcm_bytes = bytes,
    };
    return call_op(FX_Z502_REC_BEEP_OP_PUBLISH_WAV, &p, sizeof(p));
}

static FxResult clear_wav(uint32_t slot) {
    FxZ502RecBeepClearWav c = {slot, 0u};
    return call_op(FX_Z502_REC_BEEP_OP_CLEAR_WAV, &c, sizeof(c));
}

static FxResult preview(uint32_t kind, uint32_t reserved) {
    FxZ502RecBeepPreview p = {kind, reserved};
    return call_op(FX_Z502_REC_BEEP_OP_PREVIEW, &p, sizeof(p));
}

static void tick(unsigned n) { while (n--) fx_z63_module_services_tick(); }

int main(void) {
#if !defined(_WIN32)
    alarm(5); /* a lock that spins forever fails here */
#endif
    for (uint32_t i = 0; i < sizeof(test_wav_a); ++i) test_wav_a[i] = (uint8_t)(i + 0x11u);
    for (uint32_t i = 0; i < sizeof(test_wav_b); ++i) test_wav_b[i] = (uint8_t)(i + 0x55u);

    /* Master off blocks attach; exclusive attach enforced. */
    master = 0;
    assert(dispatch(FX_RESOURCE_ATTACH, token) == FX_INTERRUPTED);
    master = 1;
    assert(dispatch(FX_RESOURCE_ATTACH, token) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 12u) == FX_BUSY);

    /* Slots 0..9 and 10/11 pass through to stock before enabling. */
    assert(fx_z502_rec_beep_slot_ptr(3u) == 0x11110003u);
    assert(fx_z502_rec_beep_slot_len(3u) == 0x2003u);
    assert(fx_z502_rec_beep_slot_ptr(10u) == 0x1111000au);
    assert(fx_z502_rec_beep_slot_len(11u) == 0x200bu);
    assert(stock_ptr_calls == 2u && stock_len_calls == 2u);

    /* Default state: ready=1, mode=OFF, tone=CLASSIC, volume=4, custom_mask=0. */
    FxZ502RecBeepStatus st = query_status();
    assert(st.ready == 1u && st.mode == FX_Z502_REC_BEEP_OFF &&
           st.tone == FX_Z502_REC_BEEP_TONE_CLASSIC &&
           st.volume == FX_Z502_REC_BEEP_VOL_DEFAULT &&
           st.custom_mask == 0u);

    /* Default OFF: MovieRecordApplicationService start hook is zero-delay passthrough. */
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(movie_cmd_calls == 1u && last_cmd == 7u && play_calls == 0u && delay_ms_total == 0u);

    /* Argument validation on CONFIG_SET / PUBLISH_WAV / CLEAR_WAV / PREVIEW / CLEAR. */
    assert(set_cfg(4u, 0u, 3u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 4u, 3u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 0u, 0u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 0u, 6u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 0u, 3u, 1u) == FX_ARGUMENT);
    assert(publish_wav(2u, test_wav_a, sizeof(test_wav_a)) == FX_ARGUMENT);
    assert(publish_wav(0u, test_wav_a, FX_Z502_REC_BEEP_MAX_PCM_BYTES + 8u) == FX_ARGUMENT);
    assert(clear_wav(3u) == FX_ARGUMENT);
    assert(preview(2u, 0u) == FX_ARGUMENT);
    assert(preview(0u, 1u) == FX_ARGUMENT);
    assert(call_op(FX_Z502_REC_BEEP_OP_CLEAR, &st, 4u) == FX_ARGUMENT);
    assert(call_op(99u, 0, 0) == FX_ARGUMENT);

    /* Classic preset (BOTH, vol=5) with codec IDLE: Start plays sound_id 10 without touching LV audio. */
    wav_volume = 1u;
    codec_state = 1u; lv_audio_state = 0u;
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_CLASSIC, 5u, 0u) == FX_OK);
    play_async_mode = 1u;
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(movie_cmd_calls == 2u && last_cmd == 7u && play_calls == 1u);
    assert(lv_stop_calls == 0u && lv_start_calls == 0u);
    assert(played_ids[0] == 10u && played_vols[0] == 5u && wav_volume == 1u);
    assert(played_ptrs[0] != 0u && played_lens[0] >= 10560u && (played_lens[0] % 192u) == 0u);
    assert((played_ptrs[0] & 63u) == 0u);
    assert(delay_ms_total >= 20u);
    assert(query_status().start_plays == 1u);

    /* Built-in sine peak should be boosted (24000 range, > 15000 peak). */
    const int16_t *pcm0 = (const int16_t *)(uintptr_t)played_ptrs[0];
    int32_t peak = 0;
    for (uint32_t i = 0; i < played_lens[0] / 2u; ++i) {
        int32_t v = pcm0[i] < 0 ? -pcm0[i] : pcm0[i];
        if (v > peak) peak = v;
    }
    assert(peak > 15000 && peak <= 24000);

    /* Non-shutter slots 0..7 MUST still pass through to stock! */
    assert(fx_z502_rec_beep_slot_ptr(0u) == 0x11110000u);
    assert(fx_z502_rec_beep_slot_len(7u) == 0x2007u);

    /* Normal recording state 0 -> 1 -> 2 -> 0: waits for mv == 0 and audio_rec == 0 -> plays 11. */
    movie_state = 1u; audio_rec = 1u;
    tick(2u);
    assert(query_status().recording == 1u);
    movie_state = 2u; /* stopping */
    tick(2u);
    assert(query_status().recording == 0u && play_calls == 1u);
    movie_state = 0u;
    tick(3u);
    assert(play_calls == 1u);
    audio_rec = 0u;
    play_async_mode = 0u;
    tick(1u);
    assert(play_calls == 2u && played_ids[1] == 11u && played_vols[1] == 5u && wav_volume == 1u);
    assert(played_lens[1] >= 24960u && (played_lens[1] % 192u) == 0u);
    assert(query_status().stop_plays == 1u);

    /* Alternate/timelapse recording state 0 -> 3 -> 4 -> 0 also triggers Stop chime. */
    movie_state = 3u;
    tick(1u);
    assert(query_status().recording == 1u);
    movie_state = 4u; /* stopping */
    tick(1u);
    assert(play_calls == 2u);
    movie_state = 0u;
    tick(1u);
    assert(play_calls == 3u && played_ids[2] == 11u);
    assert(query_status().stop_plays == 2u);

    /* Publish custom WAV to slot 0 only; in CUSTOM mode, start uses custom, stop falls back to built-in! */
    assert(publish_wav(FX_Z502_REC_BEEP_SLOT_START, test_wav_a, sizeof(test_wav_a)) == FX_OK);
    st = query_status();
    assert(st.custom_mask == 1u);
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_CUSTOM, 3u, 0u) == FX_OK);
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(play_calls == 4u && played_ids[3] == 10u && played_vols[3] == 3u);
    assert(played_lens[3] == sizeof(test_wav_a));
    assert(memcmp((const void *)(uintptr_t)played_ptrs[3], test_wav_a, sizeof(test_wav_a)) == 0);
    movie_state = 1u; tick(1u);
    movie_state = 0u; tick(1u);
    assert(play_calls == 5u && played_ids[4] == 11u && played_lens[4] >= 24960u);

    /* Publish custom WAV to slot 1 -> stop uses custom WAV too. */
    assert(publish_wav(FX_Z502_REC_BEEP_SLOT_STOP, test_wav_b, sizeof(test_wav_b)) == FX_OK);
    assert(query_status().custom_mask == 3u);
    movie_state = 1u; tick(1u);
    movie_state = 0u; tick(1u);
    assert(play_calls == 6u && played_ids[5] == 11u && played_lens[5] == sizeof(test_wav_b));
    assert(memcmp((const void *)(uintptr_t)played_ptrs[5], test_wav_b, sizeof(test_wav_b)) == 0);

    /* CLEAR_WAV(BOTH) restores fallback cleanly. */
    assert(clear_wav(FX_Z502_REC_BEEP_SLOT_BOTH) == FX_OK);
    assert(query_status().custom_mask == 0u);

    /* Preview works even when mode == OFF (codec IDLE). */
    assert(call_op(FX_Z502_REC_BEEP_OP_CLEAR, 0, 0) == FX_OK);
    assert(preview(FX_Z502_REC_BEEP_PREVIEW_START, 0u) == FX_OK);
    assert(play_calls == 7u && played_ids[6] == 10u && query_status().previews == 1u);

    /* Error callback increments skipped without hanging. */
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_SINGLE, 2u, 0u) == FX_OK);
    play_async_mode = 2u;
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(query_status().skipped == 1u);
    play_async_mode = 0u;

    /* A dropped request can leave the player idle without a completion. */
    const uint32_t before_ms = delay_ms_total, before_cmd = movie_cmd_calls;
    const uint32_t starts = query_status().start_plays;
    play_async_mode = 3u;
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(movie_cmd_calls == before_cmd + 1u && delay_ms_total - before_ms == 175u);
    assert(query_status().start_plays == starts && query_status().skipped == 2u);
    pending_cb = 0;
    play_async_mode = 0u;

    /* 1. Video Live View Start (codec=5, lv_audio=1):
     * MUST pause LV audio -> play(10) with codec=1 -> resume LV audio(1) BEFORE trace fn (7). */
    codec_state = 5u; lv_audio_state = 1u; lv_audio_rec = 0u;
    lv_async_mode = 1u; play_async_mode = 1u;
    const uint32_t lv_stops_0 = lv_stop_calls, lv_starts_0 = lv_start_calls;
    const uint32_t plays_0 = play_calls, starts_0 = query_status().start_plays;
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(lv_stop_calls == lv_stops_0 + 1u && lv_start_calls == lv_starts_0 + 1u);
    assert(last_lv_start_mode == 1u);
    assert(play_calls == plays_0 + 1u && played_ids[plays_0] == 10u);
    assert(query_status().start_plays == starts_0 + 1u);
    assert(movie_cmd_seen_codec == 5u && movie_cmd_seen_lv_audio == 1u);

    /* 2. Video Live View Stop (non-blocking tick state machine):
     * movie_state 1->2->0 while codec=5, lv_audio=1 -> pause -> play(11) -> ALWAYS resume(1). */
    movie_state = 1u; tick(1u);
    movie_state = 2u; tick(1u);
    movie_state = 0u;
    const uint32_t lv_stops_1 = lv_stop_calls, lv_starts_1 = lv_start_calls;
    const uint32_t plays_1 = play_calls, stops_1 = query_status().stop_plays;
    tick(1u); /* Q_PENDING -> Q_PAUSING_LV */
    assert(lv_stop_calls == lv_stops_1 + 1u && play_calls == plays_1);
    complete_lv_pending();
    tick(1u); /* Q_PAUSING_LV -> Q_PLAYING */
    assert(play_calls == plays_1 + 1u && played_ids[plays_1] == 11u);
    /* Coalesced config update during LV preview pause succeeds without FX_BUSY rollback. */
    assert(set_cfg(FX_Z502_REC_BEEP_OFF, 0u, 3u, 0u) == FX_OK);
    assert(query_status().mode == FX_Z502_REC_BEEP_OFF);
    complete_play_pending();
    tick(1u); /* Q_PLAYING -> Q_RESUMING_LV */
    assert(lv_start_calls == lv_starts_1 + 1u && query_status().stop_plays == stops_1 + 1u);
    complete_lv_pending();
    tick(1u); /* Q_RESUMING_LV -> Q_IDLE */
    assert(codec_state == 5u && lv_audio_state == 1u);
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, 0u, 3u, 0u) == FX_OK);

    /* 3. Error recovery in Video Live View: play err=1 -> skipped++ AND LV audio STILL resumed! */
    play_async_mode = 2u;
    const uint32_t lv_stops_2 = lv_stop_calls, lv_starts_2 = lv_start_calls;
    const uint32_t skips_2 = query_status().skipped;
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(lv_stop_calls == lv_stops_2 + 1u && lv_start_calls == lv_starts_2 + 1u);
    assert(query_status().skipped == skips_2 + 1u);
    assert(codec_state == 5u && lv_audio_state == 1u);
    play_async_mode = 0u;

    /* 4. Rapid Stop -> Start race: stop chime paused LV audio, user immediately hits REC! */
    codec_state = 5u; lv_audio_state = 1u;
    lv_async_mode = 1u; play_async_mode = 1u;
    movie_state = 1u; tick(1u);
    movie_state = 0u;
    tick(1u); /* Q_PAUSING_LV */
    complete_lv_pending();
    tick(1u); /* Q_PLAYING, LV audio is currently paused! */
    assert(lv_audio_state == 0u);
    const uint32_t lv_starts_4 = lv_start_calls, skips_4 = query_status().skipped;
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(lv_start_calls == lv_starts_4 + 1u);
    assert(query_status().skipped == skips_4 + 1u);
    assert(movie_cmd_seen_codec == 5u && movie_cmd_seen_lv_audio == 1u);
    lv_async_mode = 0u; play_async_mode = 0u; pending_cb = 0; pending_lv_cb = 0;

    /* 5. USB Audio mode (lv_audio_state == 2): fail closed without calling lv_stop. */
    codec_state = 5u; lv_audio_state = 2u;
    const uint32_t lv_stops_5 = lv_stop_calls, skips_5 = query_status().skipped;
    fx_z502_rec_beep_start_cmd(7u, 0u, 0u, 0u);
    assert(lv_stop_calls == lv_stops_5 && query_status().skipped == skips_5 + 1u);
    codec_state = 1u; lv_audio_state = 0u;

    /* Any unpatched route or unmapped RAM reports ready=0 and refuses ops. */
    live_ptr_site = Z502_RECBEEP_SLOT_PTR_STOCK;
    assert(query_status().ready == 0u);
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, 0u, 3u, 0u) == FX_STATE);
    assert(publish_wav(0u, test_wav_a, sizeof(test_wav_a)) == FX_STATE);
    assert(preview(0u, 0u) == FX_STATE);
    live_ptr_site = 0x94000002u;
    mapped = 0;
    assert(query_status().ready == 0u);
    mapped = 1;

    /* stop_all disables mode, clears custom_mask, and returns slot 10/11 to stock passthrough. */
    fx_z63_module_services_stop_all();
    token = 15u;
    assert(dispatch(FX_RESOURCE_ATTACH, token) == FX_OK);
    st = query_status();
    assert(st.mode == FX_Z502_REC_BEEP_OFF && st.custom_mask == 0u &&
           st.tone == FX_Z502_REC_BEEP_TONE_CLASSIC && st.volume == FX_Z502_REC_BEEP_VOL_DEFAULT);
    assert(fx_z502_rec_beep_slot_ptr(10u) == 0x1111000au);
    assert(dispatch(FX_RESOURCE_DETACH, 15u) == FX_OK);

    /* The lock is busy while a new sound is copied in. */
    token = 16u;
    assert(dispatch(FX_RESOURCE_ATTACH, token) == FX_OK);
    contend = 1;
    assert(publish_wav(0u, test_wav_a, sizeof(test_wav_a)) == FX_OK && !contend);
    /* Streamed publish (WAV_BEGIN -> WAV_CHUNK -> WAV_COMMIT) populates slot 1 without a 192 KiB EL0 array. */
    FxZ502RecBeepWavBegin wb = {1u, 48000u, 2u, 4u};
    assert(call_op(FX_Z502_REC_BEEP_OP_WAV_BEGIN, &wb, sizeof(wb)) == FX_OK);
    uint8_t cmsg[4u + 128u];
    uint32_t slot1 = 1u;
    memcpy(cmsg, &slot1, 4u);
    for (uint32_t i = 0u; i < 128u; ++i) cmsg[4u + i] = (uint8_t)(0xa5u ^ i);
    assert(call_op(FX_Z502_REC_BEEP_OP_WAV_CHUNK, cmsg, sizeof(cmsg)) == FX_OK);
    FxZ502RecBeepClearWav wc = {1u, 0u};
    assert(call_op(FX_Z502_REC_BEEP_OP_WAV_COMMIT, &wc, sizeof(wc)) == FX_OK);
    assert((query_status().custom_mask & 2u) != 0u);
    assert(dispatch(FX_RESOURCE_DETACH, 16u) == FX_OK);
    return 0;
}
