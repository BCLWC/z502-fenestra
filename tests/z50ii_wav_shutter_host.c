/* Real Z50II slot-table wav_shutter dispatch, redirect, restore and verify ticks, with mock RAM. */
#include <assert.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include "services.h"
#include "ms_addrs.h"
#include "port_wav_shutter.h"

typedef struct { uint64_t ptr; uint32_t length, reserved; } Slot;
static Slot slots[Z502_WAV_SLOT_COUNT];
static uint32_t volume, enable, type, silent;
static int master = 1, mapped = 1;

const FxZ63ModuleService fx_z63_power_status_service = {0};
const FxZ63ModuleService fx_z63_language_service = {0};
const FxZ63ModuleService fx_z63_grid_service = {0};
void fx_z63_grid_tick(void) {}
const FxZ63ModuleService fx_z63_orientation_service = {0};
const FxZ63ModuleService fx_z63_highlight_service = {0};
const FxZ63ModuleService fx_z63_module_memory_service = {0};
const FxZ63ModuleService fx_z502_color_lut_service = {0};
void fx_lut_live_tick(void) {}
const FxZ63ModuleService fx_z502_rec_beep_service = {0};
void fx_z502_rec_beep_tick(void) {}
const FxZ63ModuleService fx_z63_h265_rate_service = {0};
void fx_z502_h265_tick(void) {}
const FxZ63ModuleService fx_z502_raw_precapture_service = {0};
void fx_z502_raw_precapture_tick(void) {}
const FxZ63ModuleService fx_z502_af_models_service = {0};
void fx_z502_af_models_tick(void) {}
int fx_z63_port_master_on(void) { return master; }

static uint8_t module_pcm[Z502_WAV_MAX_PCM + 8];

const volatile uint8_t *fx_test_view(uint64_t at, uint64_t bytes) {
    if (!mapped) return 0;
    if (at >= Z502_WAV_SLOT_BASE && at - Z502_WAV_SLOT_BASE < sizeof(slots) &&
        bytes <= sizeof(slots) - (at - Z502_WAV_SLOT_BASE))
        return (const uint8_t *)slots + (at - Z502_WAV_SLOT_BASE);
    if (bytes == 4u) {
        if (at == Z502_WAV_VOLUME_ADDR) return (const uint8_t *)&volume;
        if (at == Z502_WAV_ENABLE_SETTING) return (const uint8_t *)&enable;
        if (at == Z502_WAV_TYPE_SETTING) return (const uint8_t *)&type;
        if (at == Z502_WAV_SILENT_SETTING) return (const uint8_t *)&silent;
    }
    assert(0);
    return 0;
}

static unsigned waited; /* ticks given up to other tasks */
FxResult fx_port_task_delay_ticks(uint32_t ticks) { waited += ticks; return FX_OK; }
static int contend;
extern const FxZ63ModuleService fx_z502_wav_shutter_service;

/* src/platform.c is not linked here: the module's samples are module_pcm. */
FxResult fx_platform_module_transfer(FxPlatformOwner *o, uint64_t address, void *data,
                                     uint32_t bytes, uint32_t write_to_module) {
    (void)o; /* owner is 0 in this host dispatch */
    (void)address;
    (void)write_to_module;
    if (!data || bytes > sizeof(module_pcm)) return FX_ARGUMENT;
    memcpy(data, module_pcm, bytes);
    if (contend) {
        /* The worker is preempted here with the lock held: the tick must not wait for it, and a stop from the
         * shutdown task must sleep, and give up in the end, instead of spinning. */
        contend = 0;
        for (unsigned i = 0; i < 200u; ++i) fx_z63_module_services_tick();
        assert(waited == 0u);
        fx_z502_wav_shutter_service.stop();
        assert(waited > 0u && waited <= 1000u);
    }
    return FX_OK;
}

static FxServiceReply reply;
static uint64_t token = 7;
static FxResult call_op(uint32_t sub, const void *data, uint32_t n) {
    static const uint8_t zero[8];
    FxNamedBinding b = {.bytes = FX_Z63_MS_SHUTTER_SOUND};
    static uint64_t cookie;
    FxServiceRequest q = {.bytes = n};
    q.arg[2] = sub;
    if (n) memcpy(q.data, data ? data : zero, n);
    FxServiceReply a = {0};
    FxResult r = fx_z63_module_service_resource(0, FX_RESOURCE_CALL, &b, 0, token, &cookie, &q, &a);
    if (r == FX_OK) reply = a;
    return r;
}
static FxResult dispatch(uint32_t op, uint64_t token) {
    FxNamedBinding b = {.bytes = FX_Z63_MS_SHUTTER_SOUND};
    static uint64_t cookie;
    return fx_z63_module_service_resource(0, op, &b, 0, token, &cookie, 0, 0);
}

static WavsStatus status(void) {
    assert(call_op(FX_Z63_WAV_OP_QUERY, 0, 0) == FX_OK);
    WavsStatus s;
    assert(reply.bytes == sizeof(s));
    memcpy(&s, reply.data, sizeof(s));
    assert(!s.reserved);
    return s;
}

static FxZ63WavPublish wav(uint32_t bytes, uint32_t mode) {
    FxZ63WavPublish p = {.module_address = (uint64_t)(uintptr_t)module_pcm, .preset = 1u,
                         .sample_rate_hz = 48000u, .channels = 2u, .bytes_per_frame = 4u,
                         .frame_count = bytes / 4u, .duration_ms_floor = bytes / 4u * 1000u / 48000u,
                         .pcm_bytes = bytes, .reserved = mode};
    return p;
}
static FxResult publish(FxZ63WavPublish p) {
    return call_op(FX_Z63_WAV_OP_PUBLISH, &p, sizeof(p));
}
static FxZ63WavVolume volume_state(void) {
    assert(call_op(FX_Z63_WAV_OP_VOLUME_GET, 0, 0) == FX_OK);
    FxZ63WavVolume v;
    assert(reply.bytes == sizeof(v));
    memcpy(&v, reply.data, sizeof(v));
    assert(!v.reserved);
    return v;
}
static FxResult set_volume(uint32_t level, uint32_t reserved) {
    FxZ63WavVolume v = {level, reserved};
    return call_op(FX_Z63_WAV_OP_VOLUME_SET, &v, sizeof(v));
}
static void tick(unsigned n) { while (n--) fx_z63_module_services_tick(); }

static void stock(void) {
    memset(slots, 0, sizeof(slots));
    slots[0] = (Slot){0x0A10000000ull, 0x1400u, 5u};
    slots[7] = (Slot){0x0A10002000ull, 0x0E00u, 7u};
    volume = 2u; enable = 1u; type = 1u; silent = 0u;
}

int main(void) {
#if !defined(_WIN32)
    alarm(5); /* a lock that spins forever fails here */
#endif
    stock();
    for (uint32_t i = 0; i < sizeof(module_pcm); ++i) module_pcm[i] = (uint8_t)(i * 7u + 3u);

    master = 0;
    assert(dispatch(FX_RESOURCE_ATTACH, 7) == FX_INTERRUPTED);
    master = 1;
    assert(dispatch(FX_RESOURCE_ATTACH, 7) == FX_OK);
    assert(dispatch(FX_RESOURCE_ATTACH, 8) == FX_BUSY);
    assert(call_op(FX_Z63_WAV_OP_QUERY, 0, 0) == FX_OK); /* own token still works */
    {
        FxNamedBinding b = {.bytes = FX_Z63_MS_SHUTTER_SOUND};
        static uint64_t cookie;
        FxServiceRequest q = {.bytes = 0};
        FxServiceReply a = {0};
        assert(fx_z63_module_service_resource(0, FX_RESOURCE_CALL, &b, 0, 8, &cookie, &q, &a) == FX_STALE);
    }
    WavsStatus st = status();
    assert(st.v1.configured == 1u && st.v1.allowed == 1u && !st.v1.selected && !st.v1.active);
    assert(st.reason == WAVS_READY && !st.play && !st.requests && !st.replaced && !st.left);
    assert(volume_state().level == FX_Z502_WAV_VOLUME_DEFAULT);
    assert(set_volume(0u, 0u) == FX_ARGUMENT && set_volume(6u, 0u) == FX_ARGUMENT &&
           set_volume(3u, 1u) == FX_ARGUMENT);
    {
        FxZ63WavVolume bad = {3u, 0u};
        assert(call_op(FX_Z63_WAV_OP_VOLUME_SET, &bad, sizeof(bad) - 1u) == FX_ARGUMENT);
    }
    /* A session volume chosen while Off does not touch the stock setting. */
    assert(set_volume(4u, 0u) == FX_OK && reply.bytes == sizeof(FxZ63WavVolume));
    FxZ63WavVolume chosen;
    memcpy(&chosen, reply.data, sizeof(chosen));
    assert(chosen.level == 4u && !chosen.reserved);
    assert(volume_state().level == 4u && volume == 2u && enable == 1u && type == 1u);

    /* Rejected publishes leave the stock table and settings untouched. */
    FxZ63WavPublish good = wav(800u, WAVS_AT_ONCE);
    FxZ63WavPublish bad = good;
    assert(call_op(FX_Z63_WAV_OP_PUBLISH, &good, sizeof(good) - 1u) == FX_ARGUMENT);
    bad = good; bad.preset = 2u; assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.sample_rate_hz = 44100u; assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.channels = 1u; assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.bytes_per_frame = 2u; assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.frame_count = 0u; assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.pcm_bytes = Z502_WAV_MAX_PCM + 8u; bad.frame_count = bad.pcm_bytes / 4u;
    assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.pcm_bytes = 100u; bad.frame_count = 25u; assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.frame_count = 201u; assert(publish(bad) == FX_ARGUMENT);
    bad = good; bad.reserved = WAVS_STOCK_LENGTH + 1u; assert(publish(bad) == FX_ARGUMENT);
    assert(slots[0].ptr == 0x0A10000000ull && slots[0].length == 0x1400u && slots[7].length == 0x0E00u);
    assert(!slots[3].ptr && !slots[3].length);
    assert(volume == 2u && enable == 1u && type == 1u);
    assert(!status().v1.selected);

    /* A valid publish redirects every slot, pads to the 192-byte unit and saves the stock state. */
    assert(publish(good) == FX_OK);
    const uintptr_t pcm = (uintptr_t)slots[0].ptr;
    assert(pcm && (pcm & 63u) == 0u);
    for (uint32_t i = 0; i < Z502_WAV_SLOT_COUNT; ++i) assert(slots[i].ptr == pcm && slots[i].length == 960u);
    assert(slots[0].reserved == 5u && slots[7].reserved == 7u);
    assert(memcmp((const void *)pcm, module_pcm, 800u) == 0);
    for (uint32_t i = 800u; i < 960u; ++i) assert(((const uint8_t *)pcm)[i] == 0u);
    assert(enable == 1u && type == 0u && volume == 4u);
    st = status();
    assert(st.v1.selected && st.v1.active && st.play == WAVS_AT_ONCE && st.requests == 1u && st.replaced == 1u);
    assert(call_op(FX_Z63_WAV_OP_PREVIEW, 0, 0) == FX_OK);
    assert(call_op(FX_Z63_WAV_OP_PREVIEW, 0, 4) == FX_ARGUMENT);
    /* Changing the live level is immediate, validated and reported by GET/SET; it is not a publish. */
    assert(set_volume(1u, 0u) == FX_OK && volume == 1u && volume_state().level == 1u);
    assert(set_volume(4u, 0u) == FX_OK && volume == 4u && status().v1.selected);

    /* Silent photography suppresses the enable word; clearing silent restores it on the next check. */
    silent = 1u;
    tick(49u);
    assert(enable == 1u);
    tick(1u);
    assert(enable == 0u);
    assert(set_volume(3u, 0u) == FX_OK && volume == 4u); /* held until silent photography clears */
    silent = 0u;
    tick(50u);
    assert(enable == 1u && type == 0u && volume == 3u);

    /* Firmware rebuilt the slot table and stock settings: the verify tick redirects again.
     * The rebuilt slot 3 is stock again and becomes part of the saved state. */
    slots[3] = (Slot){0x0A10003000ull, 0x100u, 0u};
    enable = 0u; type = 2u; volume = 1u;
    tick(49u);
    assert(slots[3].ptr == 0x0A10003000ull);
    tick(1u);
    for (uint32_t i = 0; i < Z502_WAV_SLOT_COUNT; ++i) assert(slots[i].ptr == pcm && slots[i].length == 960u);
    assert(enable == 1u && type == 0u && volume == 3u);
    assert(status().replaced == 2u);

    /* Ping-pong: a second publish fills the other buffer, leaving the one the slots pointed at
     * intact; a third one returns to the first. The longest accepted sound fits a buffer exactly
     * and a shorter one keeps its zero tail. */
    for (uint32_t i = 0; i < sizeof(module_pcm); ++i) module_pcm[i] = (uint8_t)(0x5Au ^ (uint8_t)(i * 3u));
    FxZ63WavPublish full = wav(Z502_WAV_MAX_PCM, WAVS_AFTER_GAP);
    assert(publish(full) == FX_OK);
    const uintptr_t pcm_b = (uintptr_t)slots[0].ptr;
    assert(pcm_b == pcm + Z502_WAV_MAX_PCM + Z502_WAV_DMA_ALIGN && (pcm_b & 63u) == 0u);
    for (uint32_t i = 0; i < Z502_WAV_SLOT_COUNT; ++i)
        assert(slots[i].ptr == pcm_b && slots[i].length == Z502_WAV_MAX_PCM);
    assert(memcmp((const void *)pcm_b, module_pcm, Z502_WAV_MAX_PCM) == 0);
    /* The first buffer still holds the earlier sound, untouched by the full-length publish. */
    for (uint32_t i = 0; i < 800u; ++i) assert(((const uint8_t *)pcm)[i] == (uint8_t)(i * 7u + 3u));
    for (uint32_t i = 800u; i < 960u; ++i) assert(((const uint8_t *)pcm)[i] == 0u);
    assert(publish(wav(1024u, WAVS_STOCK_LENGTH)) == FX_OK);
    assert(slots[0].ptr == pcm && slots[1].length == 1152u);
    assert(status().requests == 3u);
    assert(memcmp((const void *)pcm, module_pcm, 1024u) == 0);
    for (uint32_t i = 1024u; i < 1152u; ++i) assert(((const uint8_t *)pcm)[i] == 0u);
    assert(memcmp((const void *)pcm_b, module_pcm, Z502_WAV_MAX_PCM) == 0);
    assert(status().replaced == 4u);

    /* Detach restores the saved stock slot pointers, clears the untouched slots and returns the settings. */
    assert(dispatch(FX_RESOURCE_DETACH, 7) == FX_OK);
    assert(slots[0].ptr == 0x0A10000000ull && slots[0].length == 0x1400u);
    assert(slots[3].ptr == 0x0A10003000ull && slots[3].length == 0x100u);
    assert(slots[7].ptr == 0x0A10002000ull && slots[7].length == 0x0E00u);
    for (uint32_t i = 0; i < Z502_WAV_SLOT_COUNT; ++i) {
        if (i == 0u || i == 3u || i == 7u) continue;
        assert(!slots[i].ptr && !slots[i].length);
    }
    assert(enable == 1u && type == 1u && volume == 2u);
    assert(call_op(FX_Z63_WAV_OP_QUERY, 0, 0) == FX_STALE);

    /* A wrong token cannot detach; the owner's panic and the shutdown stop both restore.
     * The ping-pong buffers survive a detach: the fourth publish uses the second buffer again. */
    token = 9;
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(publish(good) == FX_OK);
    const uintptr_t held = (uintptr_t)slots[0].ptr;
    assert(held == pcm_b);
    assert(dispatch(FX_RESOURCE_PANIC, 8) == FX_OK);
    assert(slots[0].ptr == held);
    assert(dispatch(FX_RESOURCE_PANIC, 9) == FX_OK);
    assert(slots[0].ptr == 0x0A10000000ull && enable == 1u && type == 1u && volume == 2u);
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(publish(good) == FX_OK);
    fx_z63_module_services_stop_all();
    assert(slots[0].ptr == 0x0A10000000ull && volume == 2u && type == 1u);
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(publish(good) == FX_OK);
    assert(call_op(FX_Z63_WAV_OP_CLEAR, 0, 0) == FX_OK);
    assert(slots[0].ptr == 0x0A10000000ull && slots[7].ptr == 0x0A10002000ull && enable == 1u);
    assert(call_op(FX_Z63_WAV_OP_CLEAR, 0, 4) == FX_ARGUMENT);
    assert(publish(good) == FX_OK);

    /* Ops that only the Z6III Port offers are capability, unknown ops are arguments. */
    assert(call_op(FX_Z63_WAV_OP_CONFIGURE, 0, 0) == FX_CAPABILITY);
    assert(call_op(FX_Z63_WAV_OP_NEXT_EVENT, 0, 0) == FX_CAPABILITY);
    assert(call_op(FX_Z63_WAV_OP_TEXT, 0, 0) == FX_CAPABILITY);
    assert(call_op(FX_Z63_WAV_OP_NATIVE_SET_LIST, 0, 0) == FX_CAPABILITY);
    assert(call_op(FX_Z63_WAV_OP_NATIVE_POLL, 0, 0) == FX_CAPABILITY);
    assert(call_op(99u, 0, 0) == FX_ARGUMENT);

    /* Without mapped firmware words the service reports FAILED and refuses to publish. */
    mapped = 0;
    st = status();
    assert(st.reason == WAVS_FAILED && st.v1.allowed == 0u && st.v1.selected && st.v1.active);
    assert(publish(good) == FX_STATE);
    assert(call_op(FX_Z63_WAV_OP_VOLUME_GET, 0, 0) == FX_STATE);
    assert(set_volume(2u, 0u) == FX_STATE);
    mapped = 1;
    assert(dispatch(FX_RESOURCE_DETACH, 9) == FX_OK);
    assert(slots[0].ptr == 0x0A10000000ull && slots[3].ptr == 0x0A10003000ull &&
           slots[7].ptr == 0x0A10002000ull && enable == 1u);

    /* The firmware rebuilt slots that were already saved: the verify tick redirects again and
     * remembers the rebuilt descriptors, so detach restores those, not the superseded ones. */
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(publish(good) == FX_OK);
    const uintptr_t again = (uintptr_t)slots[0].ptr;
    assert(again == pcm_b);
    slots[0] = (Slot){0x0A10004000ull, 0x1800u, 4u};
    slots[7] = (Slot){0x0A10005000ull, 0x1200u, 6u};
    tick(50u);
    for (uint32_t i = 0; i < Z502_WAV_SLOT_COUNT; ++i) assert(slots[i].ptr == again && slots[i].length == 960u);
    assert(dispatch(FX_RESOURCE_DETACH, 9) == FX_OK);
    assert(slots[0].ptr == 0x0A10004000ull && slots[0].length == 0x1800u);
    assert(slots[7].ptr == 0x0A10005000ull && slots[7].length == 0x1200u);
    assert(slots[3].ptr == 0x0A10003000ull && slots[3].length == 0x100u);
    for (uint32_t i = 0; i < Z502_WAV_SLOT_COUNT; ++i)
        if (i != 0u && i != 3u && i != 7u) assert(!slots[i].ptr && !slots[i].length);
    assert(enable == 1u && type == 1u && volume == 2u);

    /* A slot the firmware rebuilt as empty is not put back to its superseded pointer. */
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(publish(good) == FX_OK);
    const uintptr_t last = (uintptr_t)slots[0].ptr;
    assert(last == pcm);
    slots[7] = (Slot){0u, 0u, 0u};
    tick(50u);
    assert(slots[7].ptr == last && slots[7].length == 960u);
    assert(dispatch(FX_RESOURCE_DETACH, 9) == FX_OK);
    assert(!slots[7].ptr && !slots[7].length);
    assert(slots[0].ptr == 0x0A10004000ull && slots[0].length == 0x1800u);
    assert(slots[3].ptr == 0x0A10003000ull && slots[3].length == 0x100u);

    /* Silent-mode electronic shutter sound (Z8-style): default OFF, opt-in ON works for both
     * stock sound and custom WAV in Silent Mode, recovers fast if firmware resets enable to 0,
     * and restores stock enable/type/volume on OFF / detach / stop. */
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(set_volume(5u, 0u) == FX_OK);
    silent = 1u; enable = 0u; type = 2u; volume = 3u;
    FxZ502WavSilentSound sc = {0};
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_GET, 0, 0) == FX_OK && reply.bytes == sizeof(sc));
    memcpy(&sc, reply.data, sizeof(sc));
    assert(sc.enabled == 0u && sc.reserved == 0u);
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_GET, &sc, 4u) == FX_ARGUMENT);
    sc = (FxZ502WavSilentSound){2u, 0u};
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_SET, &sc, sizeof(sc)) == FX_ARGUMENT);
    sc = (FxZ502WavSilentSound){1u, 1u};
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_SET, &sc, sizeof(sc)) == FX_ARGUMENT);
    /* Turn ON in Silent Mode without any custom WAV: stock sound enabled, stock type kept! */
    sc = (FxZ502WavSilentSound){1u, 0u};
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_SET, &sc, sizeof(sc)) == FX_OK);
    memcpy(&sc, reply.data, sizeof(sc));
    assert(sc.enabled == 1u && sc.reserved == 0u);
    assert(enable == 1u && type == 2u && volume == 5u);
    assert(slots[0].ptr == 0x0A10004000ull); /* stock slot untouched */
    /* Fast guard: if Nikon dependency sync clears enable back to 0, next tick restores it! */
    enable = 0u;
    tick(1u);
    assert(enable == 1u);
    /* Preview works in Silent Mode when silent-sound is ON. */
    assert(call_op(FX_Z63_WAV_OP_PREVIEW, 0, 0) == FX_OK);
    /* Publishing custom WAV while silent-sound is ON keeps enable=1 in Silent Mode and sets type=0. */
    assert(publish(good) == FX_OK);
    assert(enable == 1u && type == 0u && volume == 5u);
    assert(slots[0].ptr == pcm_b);
    /* CLEAR restores stock slots + stock type=2, while keeping enable=1 because silent-sound is still ON! */
    assert(call_op(FX_Z63_WAV_OP_CLEAR, 0, 0) == FX_OK);
    assert(slots[0].ptr == 0x0A10004000ull && enable == 1u && type == 2u && volume == 5u);
    /* Turning silent-sound OFF restores saved stock enable=0, type=2, volume=3. */
    sc = (FxZ502WavSilentSound){0u, 0u};
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_SET, &sc, sizeof(sc)) == FX_OK);
    assert(enable == 0u && type == 2u && volume == 3u);
    /* Turning ON again and detaching resets silent-sound to 0 and restores stock settings. */
    sc = (FxZ502WavSilentSound){1u, 0u};
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_SET, &sc, sizeof(sc)) == FX_OK);
    assert(enable == 1u);
    assert(dispatch(FX_RESOURCE_DETACH, 9) == FX_OK);
    assert(enable == 0u && type == 2u && volume == 3u);
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(call_op(FX_Z63_WAV_OP_SILENT_SOUND_GET, 0, 0) == FX_OK);
    memcpy(&sc, reply.data, sizeof(sc));
    assert(sc.enabled == 0u);
    assert(dispatch(FX_RESOURCE_DETACH, 9) == FX_OK);
    /* The lock is busy while a new sound is copied in. */
    stock();
    token = 9u;
    assert(dispatch(FX_RESOURCE_ATTACH, 9) == FX_OK);
    assert(publish(wav(768u, 0u)) == FX_OK);
    contend = 1;
    assert(publish(wav(768u, 0u)) == FX_OK && !contend);
    /* Streamed publish (BEGIN -> CHUNK -> COMMIT) populates ping-pong buffer without a 192 KiB EL0 array. */
    FxZ63WavStreamBegin sb = {1u, 48000u, 2u, 4u, WAVS_AT_ONCE, 0u};
    assert(call_op(FX_Z63_WAV_OP_STREAM_BEGIN, &sb, sizeof(sb)) == FX_OK);
    uint8_t sbuf[256];
    for (uint32_t i = 0u; i < sizeof(sbuf); ++i) sbuf[i] = (uint8_t)(0x5au ^ i);
    assert(call_op(FX_Z63_WAV_OP_STREAM_CHUNK, sbuf, sizeof(sbuf)) == FX_OK);
    assert(call_op(FX_Z63_WAV_OP_STREAM_CHUNK, sbuf, sizeof(sbuf)) == FX_OK);
    assert(call_op(FX_Z63_WAV_OP_STREAM_COMMIT, 0, 0) == FX_OK);
    assert(slots[0].length == 576u && memcmp((const void *)(uintptr_t)slots[0].ptr, sbuf, sizeof(sbuf)) == 0);
    assert(dispatch(FX_RESOURCE_DETACH, 9) == FX_OK);
    assert(slots[0].ptr == 0x0A10000000ull && slots[7].ptr == 0x0A10002000ull && enable == 1u && type == 1u);
    return 0;
}
