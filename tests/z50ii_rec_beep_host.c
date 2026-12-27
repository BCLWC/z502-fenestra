/* Real Z50II Slot 21 camera.video.rec_beep dispatch, StartMovieRec hook, stop sequencer,
 * preview, volume save/restore, and rollback tests with mock RAM. */
#include <assert.h>
#include <string.h>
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

extern uint32_t fx_z502_rec_beep_start_cmd(uint32_t cmd, void *arg);

typedef void (*TestCb)(uint32_t msg, const void *arg);

static int master = 1, mapped = 1;
static uint32_t live_site = 0x94000001u; /* patched branch != Z502_RECBEEP_START_STOCK */
static uint32_t movie_state = 0u, audio_rec = 0u, audio_busy = 0u, beep_volume = 1u;

static uint32_t movie_cmd_calls, last_cmd, movie_cmd_ret = 0u;
static uint32_t play_calls, play_fail, play_async_mode, delay_ms_total;
static uint32_t played_ids[32], played_vols[32];
static TestCb pending_cb;
static uint32_t pending_sound_id;

int fx_z63_port_master_on(void) { return master; }

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (!mapped) return 0;
    assert(bytes == 4u);
    if (at == Z502_RECBEEP_START_SITE) return (const uint8_t *)&live_site;
    if (at == Z502_RECBEEP_MOVIE_STATE) return (const uint8_t *)&movie_state;
    if (at == Z502_RECBEEP_AUDIO_REC_STATE) return (const uint8_t *)&audio_rec;
    if (at == Z502_RECBEEP_AUDIO_BUSY_STATE) return (const uint8_t *)&audio_busy;
    if (at == Z502_RECBEEP_VOLUME_ADDR) return (const uint8_t *)&beep_volume;
    assert(0);
    return 0;
}

uint32_t fx_test_rec_beep_movie_cmd(uint32_t cmd, void *arg) {
    (void)arg;
    ++movie_cmd_calls;
    last_cmd = cmd;
    return movie_cmd_ret;
}

uint32_t fx_test_rec_beep_play(uint32_t sound_id, TestCb cb) {
    if (play_fail) return 0u;
    assert(play_calls < 32u);
    played_ids[play_calls] = sound_id;
    played_vols[play_calls] = beep_volume;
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
    if (pending_cb && play_async_mode == 1u) {
        TestCb cb = pending_cb;
        uint32_t ev[2] = {pending_sound_id, 0u};
        pending_cb = 0;
        audio_busy = 0u;
        cb(0x04102005u, ev);
    } else if (pending_cb && play_async_mode == 2u) {
        /* Simulate error callback on start message */
        TestCb cb = pending_cb;
        uint32_t ev[2] = {pending_sound_id, 1u};
        pending_cb = 0;
        audio_busy = 0u;
        cb(0x04102004u, ev);
    }
}

static void finish_async_play(void) {
    if (pending_cb) {
        TestCb cb = pending_cb;
        uint32_t ev[2] = {pending_sound_id, 0u};
        pending_cb = 0;
        audio_busy = 0u;
        cb(0x04102005u, ev);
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
    assert(st.reserved == 0u);
    return st;
}

static FxResult set_cfg(uint32_t mode, uint32_t tone, uint32_t volume, uint32_t reserved) {
    FxZ502RecBeepConfig c = {mode, tone, volume, reserved};
    return call_op(FX_Z502_REC_BEEP_OP_CONFIG_SET, &c, sizeof(c));
}

static FxResult preview(uint32_t kind, uint32_t reserved) {
    FxZ502RecBeepPreview p = {kind, reserved};
    return call_op(FX_Z502_REC_BEEP_OP_PREVIEW, &p, sizeof(p));
}

static void tick(unsigned n) { while (n--) fx_z63_module_services_tick(); }

int main(void) {
    /* Master off blocks attach; exclusive attach enforced. */
    master = 0;
    assert(dispatch(FX_RESOURCE_ATTACH, token) == FX_INTERRUPTED);
    master = 1;
    assert(dispatch(FX_RESOURCE_ATTACH, token) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 12u) == FX_BUSY);

    /* Default state: ready=1, mode=OFF, tone=CLASSIC, volume=2. */
    FxZ502RecBeepStatus st = query_status();
    assert(st.ready == 1u && st.mode == FX_Z502_REC_BEEP_OFF &&
           st.tone == FX_Z502_REC_BEEP_TONE_CLASSIC &&
           st.volume == FX_Z502_REC_BEEP_VOL_DEFAULT &&
           st.recording == 0u && st.start_plays == 0u && st.stop_plays == 0u);

    /* Default OFF: StartMovieRec hook is zero-delay passthrough. */
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(movie_cmd_calls == 1u && last_cmd == 4u && play_calls == 0u && delay_ms_total == 0u);

    /* Argument validation on CONFIG_SET / PREVIEW / CLEAR / unknown ops. */
    assert(set_cfg(4u, 0u, 2u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 3u, 2u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 0u, 0u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 0u, 4u, 0u) == FX_ARGUMENT);
    assert(set_cfg(1u, 0u, 2u, 1u) == FX_ARGUMENT);
    assert(preview(2u, 0u) == FX_ARGUMENT);
    assert(preview(0u, 1u) == FX_ARGUMENT);
    assert(call_op(FX_Z502_REC_BEEP_OP_CLEAR, &st, 4u) == FX_ARGUMENT);
    assert(call_op(99u, 0, 0) == FX_ARGUMENT);

    /* Classic preset (BOTH, vol=3): Start plays id 8 synchronously and restores stock vol=1! */
    beep_volume = 1u;
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_CLASSIC, 3u, 0u) == FX_OK);
    play_async_mode = 1u;
    movie_cmd_ret = 0u;
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(movie_cmd_calls == 2u && play_calls == 1u);
    assert(played_ids[0] == 8u && played_vols[0] == 3u && beep_volume == 1u);
    assert(delay_ms_total >= 20u); /* wait + settle */
    assert(query_status().start_plays == 1u);

    /* Non-start cmd (e.g. cmd=5) never triggers start chime. */
    assert(fx_z502_rec_beep_start_cmd(5u, 0) == 0u);
    assert(play_calls == 1u);

    /* Simulate recording active (movie_state=2, audio_rec=1) -> stop -> audio_rec clears later. */
    movie_state = 2u; audio_rec = 1u;
    tick(2u);
    assert(query_status().recording == 1u);
    movie_state = 3u;
    tick(2u);
    movie_state = 0u; /* MovieRec stopped, but audio_rec still 1 for 3 ticks! */
    tick(3u);
    assert(play_calls == 1u); /* Waiting cleanly for audio_rec == 0 */
    audio_rec = 0u;
    play_async_mode = 3u; /* manual async completion */
    tick(1u); /* Fires stop tone 1 (id 9) */
    assert(play_calls == 2u && played_ids[1] == 9u && played_vols[1] == 3u && beep_volume == 1u);
    tick(2u); /* Still busy -> must not fire tone 2 early */
    assert(play_calls == 2u);
    finish_async_play();
    tick(2u); /* 2 gap ticks */
    assert(play_calls == 2u);
    tick(1u); /* Fires stop tone 2 (id 9) */
    assert(play_calls == 3u && played_ids[2] == 9u && played_vols[2] == 3u && beep_volume == 1u);
    finish_async_play();
    assert(query_status().stop_plays == 1u);

    /* Failed start (movie_state 0 -> 1 -> 0 without reaching 2) must NOT trigger stop beep. */
    movie_state = 1u; tick(2u);
    movie_state = 0u; tick(5u);
    assert(play_calls == 3u && query_status().stop_plays == 1u);

    /* Double preset (BOTH, vol=2): Start = 9 -> 8, Stop = 8 -> 9. */
    play_async_mode = 0u;
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_DOUBLE, 2u, 0u) == FX_OK);
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(play_calls == 5u && played_ids[3] == 9u && played_ids[4] == 8u);
    assert(played_vols[3] == 2u && played_vols[4] == 2u && beep_volume == 1u);
    movie_state = 2u; tick(1u);
    movie_state = 0u; tick(1u); /* tone 1 (8) */
    tick(3u); /* gap + tone 2 (9) */
    assert(play_calls == 7u && played_ids[5] == 8u && played_ids[6] == 9u);
    assert(query_status().start_plays == 2u && query_status().stop_plays == 2u);

    /* START_ONLY suppresses stop beep; STOP_ONLY suppresses start beep. */
    assert(set_cfg(FX_Z502_REC_BEEP_START_ONLY, FX_Z502_REC_BEEP_TONE_SINGLE, 1u, 0u) == FX_OK);
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(play_calls == 8u && played_ids[7] == 8u);
    movie_state = 2u; tick(1u);
    movie_state = 0u; tick(5u);
    assert(play_calls == 8u);

    assert(set_cfg(FX_Z502_REC_BEEP_STOP_ONLY, FX_Z502_REC_BEEP_TONE_SINGLE, 1u, 0u) == FX_OK);
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(play_calls == 8u);
    movie_state = 2u; tick(1u);
    movie_state = 0u; tick(1u);
    assert(play_calls == 9u && played_ids[8] == 9u);

    /* Preview op plays without requiring mode != OFF. */
    assert(call_op(FX_Z502_REC_BEEP_OP_CLEAR, 0, 0) == FX_OK);
    assert(query_status().mode == FX_Z502_REC_BEEP_OFF);
    assert(preview(FX_Z502_REC_BEEP_PREVIEW_START, 0u) == FX_OK);
    assert(play_calls == 10u && played_ids[9] == 8u);
    assert(query_status().previews == 1u);

    /* Error callback increments skipped without hanging. */
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, FX_Z502_REC_BEEP_TONE_SINGLE, 2u, 0u) == FX_OK);
    play_async_mode = 2u;
    assert(fx_z502_rec_beep_start_cmd(4u, 0) == 0u);
    assert(query_status().skipped == 1u);
    play_async_mode = 0u;

    /* Unpatched route or unmapped RAM reports ready=0 and refuses CONFIG_SET / PREVIEW. */
    live_site = Z502_RECBEEP_START_STOCK;
    assert(query_status().ready == 0u);
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, 0u, 2u, 0u) == FX_STATE);
    assert(preview(0u, 0u) == FX_STATE);
    live_site = 0x94000001u;
    mapped = 0;
    assert(query_status().ready == 0u);
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, 0u, 2u, 0u) == FX_STATE);
    mapped = 1;

    /* Detach, panic, and stop_all all reset mode to OFF cleanly. */
    assert(dispatch(FX_RESOURCE_DETACH, token) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 15u) == FX_OK);
    token = 15u;
    assert(query_status().mode == FX_Z502_REC_BEEP_OFF);
    assert(set_cfg(FX_Z502_REC_BEEP_BOTH, 1u, 3u, 0u) == FX_OK);
    fx_z63_module_services_stop_all();
    assert(dispatch(FX_RESOURCE_ATTACH, 15u) == FX_OK);
    st = query_status();
    assert(st.mode == FX_Z502_REC_BEEP_OFF && st.tone == FX_Z502_REC_BEEP_TONE_CLASSIC &&
           st.volume == FX_Z502_REC_BEEP_VOL_DEFAULT);
    assert(dispatch(FX_RESOURCE_DETACH, 15u) == FX_OK);
    return 0;
}
