/* "camera.video.rec_beep" version 2: video recording start/stop chimes & custom WAV on Nikon Z50II.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * Uses unused Nikon sound IDs 10 (start) and 11 (stop), which bypass the live-view/audio-stream
 * rejection on IDs 8/9 and share the proven wav_shutter volume/DMA path (volume 1..5) without
 * touching the eight shutter-sound slots (0..7) owned by camera.photo.wav_shutter:
 *   - Start chime runs in the StartMovieRec command path BEFORE the camera opens the movie
 *     microphone pipeline, so the chime is never recorded into the video's audio track.
 *   - Stop chime runs after recording finishes and the movie audio pipeline returns to idle,
 *     covering physical REC button, remote/PTP stop, card-full, and time-limit stops alike.
 *   - Built-in chimes (CLASSIC / DOUBLE / SINGLE) are synthesized in integer PCM (48 kHz stereo
 *     16-bit); CUSTOM plays user WAVs published to slots 0 (start) and 1 (stop), falling back to
 *     the built-in chime per slot when no custom WAV is published.
 *   - Volume (1..5) is saved before enqueueing each chime and restored immediately.
 *   - Session-only, default OFF on every boot; CLEAR, detach, panic, and shutdown disable it.
 *
 * All messages are little endian; reserved fields must be zero. */
#ifndef PORT_REC_BEEP_H
#define PORT_REC_BEEP_H
#include <stdint.h>

#define FX_Z502_REC_BEEP_BINDING "camera.video.rec_beep"
#define FX_Z502_REC_BEEP_VERSION 2u

#define FX_Z502_REC_BEEP_VOL_MIN     1u
#define FX_Z502_REC_BEEP_VOL_MAX     5u
#define FX_Z502_REC_BEEP_VOL_DEFAULT 4u
#define FX_Z502_REC_BEEP_MAX_PCM_BYTES 196608u

enum {
    FX_Z502_REC_BEEP_OP_QUERY       = 0u, /* no data. Reply: FxZ502RecBeepStatus */
    FX_Z502_REC_BEEP_OP_CONFIG_SET  = 1u, /* FxZ502RecBeepConfig. Reply: FxZ502RecBeepStatus */
    FX_Z502_REC_BEEP_OP_PREVIEW     = 2u, /* FxZ502RecBeepPreview. Reply: empty */
    FX_Z502_REC_BEEP_OP_CLEAR       = 3u, /* no data. Disables rec beep; reply: empty */
    FX_Z502_REC_BEEP_OP_PUBLISH_WAV = 4u, /* FxZ502RecBeepPublishWav. Reply: FxZ502RecBeepStatus */
    FX_Z502_REC_BEEP_OP_CLEAR_WAV   = 5u, /* FxZ502RecBeepClearWav. Reply: FxZ502RecBeepStatus */
    FX_Z502_REC_BEEP_OP_WAV_BEGIN   = 6u, /* FxZ502RecBeepWavBegin. Reply: empty */
    FX_Z502_REC_BEEP_OP_WAV_CHUNK   = 7u, /* [u32 slot] + raw 48 kHz stereo 16-bit PCM (4..FX_SERVICE_BYTES-4). */
    FX_Z502_REC_BEEP_OP_WAV_COMMIT  = 8u  /* FxZ502RecBeepClearWav (slot 0 or 1). Reply: FxZ502RecBeepStatus */
};

enum {
    FX_Z502_REC_BEEP_OFF        = 0u,
    FX_Z502_REC_BEEP_BOTH       = 1u, /* start + stop chimes */
    FX_Z502_REC_BEEP_START_ONLY = 2u, /* start chime only */
    FX_Z502_REC_BEEP_STOP_ONLY  = 3u  /* stop chime only */
};

enum {
    FX_Z502_REC_BEEP_TONE_CLASSIC = 0u, /* start: 2 kHz; stop: 1.4 kHz double */
    FX_Z502_REC_BEEP_TONE_DOUBLE  = 1u, /* start: 1.4->2 kHz; stop: 2->1.4 kHz */
    FX_Z502_REC_BEEP_TONE_SINGLE  = 2u, /* start: 2 kHz; stop: 1.4 kHz */
    FX_Z502_REC_BEEP_TONE_CUSTOM  = 3u  /* published WAV per slot, fallback to built-in */
};

enum {
    FX_Z502_REC_BEEP_PREVIEW_START = 0u,
    FX_Z502_REC_BEEP_PREVIEW_STOP  = 1u
};

enum {
    FX_Z502_REC_BEEP_SLOT_START = 0u,
    FX_Z502_REC_BEEP_SLOT_STOP  = 1u,
    FX_Z502_REC_BEEP_SLOT_BOTH  = 2u
};

typedef struct {
    uint32_t mode;     /* FX_Z502_REC_BEEP_OFF..STOP_ONLY */
    uint32_t tone;     /* FX_Z502_REC_BEEP_TONE_CLASSIC..CUSTOM */
    uint32_t volume;   /* FX_Z502_REC_BEEP_VOL_MIN..MAX (1..5) */
    uint32_t reserved; /* must be 0 */
} FxZ502RecBeepConfig;
_Static_assert(sizeof(FxZ502RecBeepConfig) == 16u, "Z50II rec_beep config ABI");

typedef struct {
    uint32_t kind;     /* FX_Z502_REC_BEEP_PREVIEW_START or _STOP */
    uint32_t reserved; /* must be 0 */
} FxZ502RecBeepPreview;
_Static_assert(sizeof(FxZ502RecBeepPreview) == 8u, "Z50II rec_beep preview ABI");

typedef struct {
    uint64_t module_address;  /* PCM bytes inside calling EL0 module */
    uint32_t slot;            /* FX_Z502_REC_BEEP_SLOT_START (0) or _STOP (1) */
    uint32_t sample_rate_hz;  /* must be 48000 */
    uint32_t channels;        /* must be 2 */
    uint32_t bytes_per_frame; /* must be 4 (16-bit LE stereo) */
    uint32_t frame_count;     /* > 0, frame_count * 4 == pcm_bytes */
    uint32_t pcm_bytes;       /* <= FX_Z502_REC_BEEP_MAX_PCM_BYTES, multiple of 8 */
    uint32_t reserved[2];     /* must be 0 */
} FxZ502RecBeepPublishWav;
_Static_assert(sizeof(FxZ502RecBeepPublishWav) == 40u, "Z50II rec_beep publish WAV ABI");

typedef struct {
    uint32_t slot;     /* FX_Z502_REC_BEEP_SLOT_START, _STOP, or _BOTH */
    uint32_t reserved; /* must be 0 */
} FxZ502RecBeepClearWav;
_Static_assert(sizeof(FxZ502RecBeepClearWav) == 8u, "Z50II rec_beep clear WAV ABI");

typedef struct {
    uint32_t slot;            /* FX_Z502_REC_BEEP_SLOT_START (0) or _STOP (1) */
    uint32_t sample_rate_hz;  /* must be 48000 */
    uint32_t channels;        /* must be 2 */
    uint32_t bytes_per_frame; /* must be 4 */
} FxZ502RecBeepWavBegin;
_Static_assert(sizeof(FxZ502RecBeepWavBegin) == 16u, "Z50II rec_beep WAV stream begin ABI");

typedef struct {
    uint32_t ready;       /* 1 if all 4 routes & firmware words verified */
    uint32_t mode;        /* active mode (FX_Z502_REC_BEEP_OFF..STOP_ONLY) */
    uint32_t tone;        /* active tone preset (0..3) */
    uint32_t volume;      /* session volume (1..5) */
    uint32_t recording;   /* 1 while camera reports active movie recording */
    uint32_t start_plays; /* start chimes played in this session */
    uint32_t stop_plays;  /* stop chimes played in this session */
    uint32_t previews;    /* preview chimes played in this session */
    uint32_t skipped;     /* chimes skipped (busy, timeout, or unready) */
    uint32_t custom_mask; /* bit 0 = custom start WAV ready, bit 1 = custom stop WAV ready */
} FxZ502RecBeepStatus;
_Static_assert(sizeof(FxZ502RecBeepStatus) == 40u, "Z50II rec_beep status ABI");

#endif
