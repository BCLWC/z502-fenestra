/* "camera.video.rec_beep" version 1: session-only video recording start/stop beep on Nikon Z50II.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * Plays built-in Nikon beep chimes (separate from the eight shutter-sound slots used by
 * camera.photo.wav_shutter) when video recording starts and/or stops:
 *   - Start chime runs in the StartMovieRec command path BEFORE the camera opens the movie
 *     microphone pipeline, so the beep is never recorded into the video's audio track.
 *   - Stop chime runs after recording finishes and the movie audio pipeline returns to idle,
 *     covering physical REC button, remote/PTP stop, card-full, and time-limit stops alike.
 *   - Beep volume (1..3) is applied only for the duration of enqueueing each chime and the
 *     camera's stock beep volume word is restored immediately.
 *   - Default OFF on every boot; CLEAR, detach, panic, and shutdown disable it immediately.
 *
 * All messages are little endian; reserved fields must be zero. */
#ifndef PORT_REC_BEEP_H
#define PORT_REC_BEEP_H
#include <stdint.h>

#define FX_Z502_REC_BEEP_BINDING "camera.video.rec_beep"
#define FX_Z502_REC_BEEP_VERSION 1u

#define FX_Z502_REC_BEEP_VOL_MIN     1u
#define FX_Z502_REC_BEEP_VOL_MAX     3u
#define FX_Z502_REC_BEEP_VOL_DEFAULT 2u

enum {
    FX_Z502_REC_BEEP_OP_QUERY      = 0u, /* no data. Reply: FxZ502RecBeepStatus */
    FX_Z502_REC_BEEP_OP_CONFIG_SET = 1u, /* FxZ502RecBeepConfig. Reply: FxZ502RecBeepStatus */
    FX_Z502_REC_BEEP_OP_PREVIEW    = 2u, /* FxZ502RecBeepPreview. Reply: empty */
    FX_Z502_REC_BEEP_OP_CLEAR      = 3u  /* no data. Disables rec beep; reply: empty */
};

enum {
    FX_Z502_REC_BEEP_OFF        = 0u,
    FX_Z502_REC_BEEP_BOTH       = 1u, /* start + stop chimes */
    FX_Z502_REC_BEEP_START_ONLY = 2u, /* start chime only */
    FX_Z502_REC_BEEP_STOP_ONLY  = 3u  /* stop chime only */
};

enum {
    FX_Z502_REC_BEEP_TONE_CLASSIC = 0u, /* start: High; stop: Low-Low */
    FX_Z502_REC_BEEP_TONE_DOUBLE  = 1u, /* start: Low->High; stop: High->Low */
    FX_Z502_REC_BEEP_TONE_SINGLE  = 2u  /* start: High; stop: Low */
};

enum {
    FX_Z502_REC_BEEP_PREVIEW_START = 0u,
    FX_Z502_REC_BEEP_PREVIEW_STOP  = 1u
};

typedef struct {
    uint32_t mode;     /* FX_Z502_REC_BEEP_OFF..STOP_ONLY */
    uint32_t tone;     /* FX_Z502_REC_BEEP_TONE_CLASSIC..SINGLE */
    uint32_t volume;   /* FX_Z502_REC_BEEP_VOL_MIN..MAX (1..3) */
    uint32_t reserved; /* must be 0 */
} FxZ502RecBeepConfig;
_Static_assert(sizeof(FxZ502RecBeepConfig) == 16u, "Z50II rec_beep config ABI");

typedef struct {
    uint32_t kind;     /* FX_Z502_REC_BEEP_PREVIEW_START or _STOP */
    uint32_t reserved; /* must be 0 */
} FxZ502RecBeepPreview;
_Static_assert(sizeof(FxZ502RecBeepPreview) == 8u, "Z50II rec_beep preview ABI");

typedef struct {
    uint32_t ready;       /* 1 if StartMovieRec hook & firmware words verified */
    uint32_t mode;        /* active mode (FX_Z502_REC_BEEP_OFF..STOP_ONLY) */
    uint32_t tone;        /* active tone preset (0..2) */
    uint32_t volume;      /* session volume (1..3) */
    uint32_t recording;   /* 1 while camera reports active movie recording */
    uint32_t start_plays; /* start chimes played in this session */
    uint32_t stop_plays;  /* stop chimes played in this session */
    uint32_t previews;    /* preview chimes played in this session */
    uint32_t skipped;     /* chimes skipped (busy, timeout, or unready) */
    uint32_t reserved;    /* always 0 */
} FxZ502RecBeepStatus;
_Static_assert(sizeof(FxZ502RecBeepStatus) == 40u, "Z50II rec_beep status ABI");

#endif
