/* "camera.photo.wav_shutter" version 2: a sound of the user's in place of the camera's own shutter sound.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * A proposal that extends version 1 of the Fenestra Z63 SDK (FX_Z63_WAV_SHUTTER_BINDING). The operation numbers and
 * FxZ63WavPublish stay; new are the play mode, a longer status, and that no CONFIGURE is needed: the plugin has its
 * own menu, so the Port adds no row to the camera's sound menu for a binding opened as version 2.
 *
 * The Port copies the samples during PUBLISH and owns the places in the firmware where the shutter sound is asked for
 * and handed to the sound output. The camera plays its sound in two pieces, one when the shutter opens and one about
 * 50 ms later; a burst asks for one piece per frame. After CLEAR, and when the plugin stops, faults or closes the
 * binding, the camera's own sound is back. A request the Port does not recognise is always left to the camera.
 *
 * All messages are little endian; `module_address` lies inside the calling module; reserved fields are zero. */
#ifndef PORT_WAV_SHUTTER_H
#define PORT_WAV_SHUTTER_H
#include <stdint.h>
#define FX_Z63_WAV_SHUTTER_BINDING "camera.photo.wav_shutter"
#define FX_Z63_WAV_SHUTTER_VERSION 1u
#define FX_Z63_WAV_SHUTTER_PRESETS 4u
#define FX_Z502_WAV_VOLUME_MIN 1u
#define FX_Z502_WAV_VOLUME_MAX 5u
#define FX_Z502_WAV_VOLUME_DEFAULT 5u
#define FX_Z63_WAV_MAX_PCM_BYTES 524288u
/* Z50II C 1.03 Port: the Port redirects the camera's eight dynamic sound slot descriptors to one
 * buffer of FX_Z502_WAV_MAX_PCM_BYTES (1.024 s at 48 kHz stereo, padded to 192-byte frames); a
 * larger PUBLISH is FX_ARGUMENT. VOLUME_GET/SET expose a session-only level 1..5 (default 5); the
 * original enable, type and volume are saved before the first PUBLISH and restored by CLEAR/stop.
 * The camera plays the whole buffer once on each shutter release, so
 * the three play modes are accepted and only reported in WavsStatus.play. Without firmware code
 * hooks, requests counts accepted PUBLISH calls, replaced counts slot redirects and left stays 0.
 * CONFIGURE, NEXT_EVENT, TEXT and the WAVS_NATIVE_* operations answer FX_CAPABILITY. */
#define FX_Z502_WAV_MAX_PCM_BYTES 196608u
enum {
    FX_Z63_WAV_OP_QUERY = 0u, FX_Z63_WAV_OP_CONFIGURE = 1u,
    FX_Z63_WAV_OP_NEXT_EVENT = 2u, FX_Z63_WAV_OP_PUBLISH = 3u,
    FX_Z63_WAV_OP_CLEAR = 4u, FX_Z63_WAV_OP_TEXT = 5u
};
typedef struct { uint32_t configured, allowed, selected, active; } FxZ63WavStatus;
_Static_assert(sizeof(FxZ63WavStatus) == 16u, "Z63 WAV status ABI");
typedef struct {
    uint64_t module_address;
    uint32_t preset, sample_rate_hz, channels, bytes_per_frame;
    uint32_t frame_count, duration_ms_floor, pcm_bytes, reserved;
} FxZ63WavPublish;
_Static_assert(sizeof(FxZ63WavPublish) == 40u, "Z63 WAV publish ABI");
#define WAVS_VERSION 2u
/* FxZ63WavPublish.reserved is the play mode in version 2 (`preset` is 1). Replies: FX_OK; FX_ARGUMENT, a format or mode
   this Port does not play; FX_BUDGET, no memory for the samples; FX_STATE, not installed, see WavsStatus.reason */
enum {
    WAVS_AFTER_GAP = 0u,         /* the first piece is silent, the whole sound starts with the second */
    WAVS_AT_ONCE,                /* the whole sound starts with the first piece */
    WAVS_STOCK_LENGTH            /* each piece is replaced by the same length of the sound */
};
/* In the first two modes a new frame of a burst cuts the sound that is still playing and starts it again; the last
   one plays to its end. */
enum { WAVS_READY = 0u, WAVS_TAKEN, WAVS_FAILED };
typedef struct {                 /* reply of FX_Z63_WAV_OP_QUERY */
    FxZ63WavStatus v1;           /* as in version 1; `configured` is always 1 */
    uint32_t reason;             /* WAVS_READY.. */
    uint32_t play;
    uint32_t requests;           /* shutter sounds the camera asked for while a sound was active */
    uint32_t replaced;           /* pieces replaced */
    uint32_t left;               /* pieces left to the camera although a sound was active */
    uint32_t reserved;
} WavsStatus;
_Static_assert(sizeof(WavsStatus) == 40u, "camera.photo.wav_shutter v2");

enum {
    FX_Z63_WAV_OP_NATIVE_SET_LIST = 6u,
    FX_Z63_WAV_OP_NATIVE_POLL     = 7u,
    FX_Z63_WAV_OP_PREVIEW         = 8u,
    FX_Z63_WAV_OP_VOLUME_GET      = 9u,  /* no data. Reply: FxZ63WavVolume; FX_STATE if the slot table is absent */
    FX_Z63_WAV_OP_VOLUME_SET      = 10u, /* FxZ63WavVolume level 1..5. Reply: FxZ63WavVolume. The choice is
                                            remembered only for this binding/session; while a sound is active the
                                            live volume changes at once, and CLEAR/detach still restores the stock
                                            enable, type and volume saved before the first publish. */
    FX_Z63_WAV_OP_SILENT_SOUND_GET = 11u, /* no data. Reply: FxZ502WavSilentSound; FX_STATE if slot table absent */
    FX_Z63_WAV_OP_SILENT_SOUND_SET = 12u, /* FxZ502WavSilentSound enabled 0..1. Reply: FxZ502WavSilentSound.
                                            Session-only (default 0). When enabled (1), keeps electronic shutter
                                            sound enabled even in Silent Mode (Z8-style pure electronic shutter
                                            with sound) for both custom WAV and stock sound; turning off or
                                            detaching/stopping restores the saved stock settings. */
    FX_Z63_WAV_OP_STREAM_BEGIN     = 13u, /* FxZ63WavStreamBegin. Reserves ping-pong next buffer & resets offset. */
    FX_Z63_WAV_OP_STREAM_CHUNK     = 14u, /* Raw 48 kHz stereo 16-bit LE PCM chunk (4..FX_SERVICE_BYTES, mult of 4). */
    FX_Z63_WAV_OP_STREAM_COMMIT    = 15u  /* no data. Aligns, flushes D-cache, switches active ping-pong buffer. */
};
typedef struct { uint32_t level, reserved; } FxZ63WavVolume;
_Static_assert(sizeof(FxZ63WavVolume) == 8u, "Z50II WAV volume ABI");
typedef struct { uint32_t enabled, reserved; } FxZ502WavSilentSound;
_Static_assert(sizeof(FxZ502WavSilentSound) == 8u, "Z50II WAV silent-sound ABI");
typedef struct {
    uint32_t preset, sample_rate_hz, channels, bytes_per_frame, play_mode, reserved;
} FxZ63WavStreamBegin;
_Static_assert(sizeof(FxZ63WavStreamBegin) == 24u, "Z50II WAV stream begin ABI");
#define WAVS_NATIVE_MAX 13u
#define WAVS_NAME_MAX   32u
typedef struct {
    uint32_t count;                              /* 0..WAVS_NATIVE_MAX; 0 disables custom native rows */
    uint32_t selected;                           /* 0 = stock Type A..E, 1..count = custom WAV #1..count */
    char names[WAVS_NATIVE_MAX][WAVS_NAME_MAX];  /* NUL-terminated ASCII filenames */
} WavsNativeList;
_Static_assert(sizeof(WavsNativeList) == 424u, "WavsNativeList fits FX_SERVICE_BYTES");
typedef struct {
    uint32_t seq;                                /* monotonic event sequence; 0 if no menu event yet */
    uint32_t selected;                           /* 0 = stock Type A..E, 1..count = custom WAV #1..count */
    uint32_t installed;                          /* 1 if native 0x2f1/0x2ef hook is installed */
    uint32_t reserved;
} WavsNativeEvent;
_Static_assert(sizeof(WavsNativeEvent) == 16u, "WavsNativeEvent ABI");
#endif
