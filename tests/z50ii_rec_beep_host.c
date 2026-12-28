/* Real Z50II Slot 21 camera.video.rec_beep v2 dispatch, StartMovieRec hook, slot-10/11
 * PCM redirection, built-in integer synth, custom WAV publish/clear/fallback, volume 1..5
 * save/restore, and rollback tests with mock RAM. */
#include <assert.h>
#include <string.h>
#include <unistd.h>
#include "services.h"
#include "ms_addrs.h"
#include "port_rec_beep.h"

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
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

extern uint32_t fx_z502_rec_beep_start_cmd(uint32_t cmd, void *arg);
extern uint64_t fx_z502_rec_beep_slot_ptr(uint32_t id);
extern uint32_t fx_z502_rec_beep_slot_len(uint32_t id);

typedef void (*TestCb)(uint32_t msg, const void *arg);

static int master = 1, mapped = 1;
static uint32_t live_start_site = 0x94000001u;
static uint32_t live_ptr_site = 0x94000002u;
static uint32_t live_len_open_site = 0x94000003u;
static uint32_t live_len_dma_site = 0x94000004u;
static uint32_t movie_state = 0u, audio_rec = 0u, audio_busy = 0u, wav_volume = 1u;

static uint32_t movie_cmd_calls, last_cmd, movie_cmd_ret = 0u;
static uint32_t play_calls, play_async_mode, delay_ms_total;
static uint32_t played_ids[32], played_vols[32];
static uint64_t played_ptrs[32];
static uint32_t played_lens[32];
static uint32_t stock_ptr_calls, stock_len_calls;
static TestCb pending_cb;
static uint32_t pending_sound_id;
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
    assert(0);
    return 0;
}

uint32_t fx_test_rec_beep_movie_cmd(uint32_t cmd, void *arg) {
    (void)arg;
    ++movie_cmd_calls;
    last_cmd = cmd;
    return movie_cmd_ret;
}

uint64_t fx_test_rec_beep_slot_ptr(uint32_t id) {
    ++stock_ptr_calls;
    return 0x11110000u + id;
}

uint32_t fx_test_rec_beep_slot_len(uint32_t id) {
    ++stock_len_calls;
    return 0x2000u + id;
}

uint32_t fx_test_rec_beep_play(uint32_t sound_id, TestCb cb) {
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

void fx_test_rec_beep_delay(uint32_t ms) {
    delay_ms_total += ms;
    /* The loader can run while StartMovieRec waits for the audio task. */
    fx_z63_module_services_tick();
    if (play_async_mode == 3u) audio_busy = 0u;
    if (pending_cb && play_async_mode == 1u) {
        TestCb cb = pending_cb;
        uint32_t ev[2] = {pending_sound_id, 0u};
        pending_cb = 0;
        audio_busy = 0u;
        cb(0x04102005u, ev);
    } else if (pending_cb && play_async_mode == 2u) {
        TestCb cb = pending_cb;
        uint32_t ev[2] = {pending_sound_id, 1u};
        pending_cb = 0;
        audio_busy = 0u;
        cb(0x04102004u, ev);
    }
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
    alarm(5); /* a lock that spins forever fails here */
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

    /* Default OFF: StartMovieRec hook is zero-delay passthrough. */
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(movie_cmd_calls == 1u && last_cmd == 4u && play_calls == 0u && delay_ms_total == 0u);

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

    /* Classic preset (BOTH, vol=5): Start plays sound_id 10 synchronously and restores stock vol=1. */
    wav_volume = 1u;
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_CLASSIC, 5u, 0u) == FX_OK);
    play_async_mode = 1u;
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(movie_cmd_calls == 2u && play_calls == 1u);
    assert(played_ids[0] == 10u && played_vols[0] == 5u && wav_volume == 1u);
    assert(played_ptrs[0] != 0u && played_lens[0] >= 10560u && (played_lens[0] % 192u) == 0u);
    assert((played_ptrs[0] & 63u) == 0u);
    assert(delay_ms_total >= 20u);
    assert(query_status().start_plays == 1u);

    /* Non-shutter slots 0..7 MUST still pass through to stock! */
    assert(fx_z502_rec_beep_slot_ptr(0u) == 0x11110000u);
    assert(fx_z502_rec_beep_slot_len(7u) == 0x2007u);

    /* Stop recording -> waits for audio_rec == 0 -> plays sound_id 11 (one single buffer). */
    movie_state = 2u; audio_rec = 1u;
    tick(2u);
    assert(query_status().recording == 1u);
    movie_state = 0u;
    tick(3u);
    assert(play_calls == 1u);
    audio_rec = 0u;
    play_async_mode = 0u;
    tick(1u);
    assert(play_calls == 2u && played_ids[1] == 11u && played_vols[1] == 5u && wav_volume == 1u);
    assert(played_lens[1] >= 24960u && (played_lens[1] % 192u) == 0u);
    assert(query_status().stop_plays == 1u);

    /* Publish custom WAV to slot 0 only; in CUSTOM mode, start uses custom, stop falls back to built-in! */
    assert(publish_wav(FX_Z502_REC_BEEP_SLOT_START, test_wav_a, sizeof(test_wav_a)) == FX_OK);
    st = query_status();
    assert(st.custom_mask == 1u);
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_CUSTOM, 3u, 0u) == FX_OK);
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(play_calls == 3u && played_ids[2] == 10u && played_vols[2] == 3u);
    assert(played_lens[2] == sizeof(test_wav_a));
    assert(memcmp((const void *)(uintptr_t)played_ptrs[2], test_wav_a, sizeof(test_wav_a)) == 0);
    movie_state = 2u; tick(1u);
    movie_state = 0u; tick(1u);
    assert(play_calls == 4u && played_ids[3] == 11u && played_lens[3] >= 24960u);

    /* Publish custom WAV to slot 1 -> stop uses custom WAV too. */
    assert(publish_wav(FX_Z502_REC_BEEP_SLOT_STOP, test_wav_b, sizeof(test_wav_b)) == FX_OK);
    assert(query_status().custom_mask == 3u);
    movie_state = 2u; tick(1u);
    movie_state = 0u; tick(1u);
    assert(play_calls == 5u && played_ids[4] == 11u && played_lens[4] == sizeof(test_wav_b));
    assert(memcmp((const void *)(uintptr_t)played_ptrs[4], test_wav_b, sizeof(test_wav_b)) == 0);

    /* CLEAR_WAV(BOTH) restores fallback cleanly. */
    assert(clear_wav(FX_Z502_REC_BEEP_SLOT_BOTH) == FX_OK);
    assert(query_status().custom_mask == 0u);

    /* Preview works even when mode == OFF. */
    assert(call_op(FX_Z502_REC_BEEP_OP_CLEAR, 0, 0) == FX_OK);
    assert(preview(FX_Z502_REC_BEEP_PREVIEW_START, 0u) == FX_OK);
    assert(play_calls == 6u && played_ids[5] == 10u && query_status().previews == 1u);

    /* Error callback increments skipped without hanging. */
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_SINGLE, 2u, 0u) == FX_OK);
    play_async_mode = 2u;
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(query_status().skipped == 1u);
    play_async_mode = 0u;

    /* A dropped request can leave the player idle without a completion. */
    const uint32_t before_ms = delay_ms_total, before_cmd = movie_cmd_calls;
    const uint32_t starts = query_status().start_plays;
    play_async_mode = 3u;
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(movie_cmd_calls == before_cmd + 1u && delay_ms_total - before_ms == 175u);
    assert(query_status().start_plays == starts && query_status().skipped == 2u);
    pending_cb = 0;
    play_async_mode = 0u;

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
    assert(dispatch(FX_RESOURCE_DETACH, 16u) == FX_OK);
    return 0;
}
