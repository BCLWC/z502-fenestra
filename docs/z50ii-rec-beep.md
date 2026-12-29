# Nikon Z50II Video Recording Start/Stop Beep (`camera.video.rec_beep` v2)

Slot **21** in `targets/z50ii-c103-service-registry.json` (`port_rec_beep.h`, `targets/z50ii_c103/services/rec_beep.json`) provides video recording start/stop chimes and custom WAV playback on Nikon Z50II C 1.03.

## Why v2 Replaced Sound IDs 8/9

Stock Z50II firmware (`0x40e2f618`) unconditionally rejects built-in beep IDs `8` and `9` whenever Live View / audio stream state (`0xa02e56bf8`) is active. Version 2 switches to unused sound IDs **`10`** (start) and **`11`** (stop), which bypass that gate and share the proven `wav_shutter` volume (`0xa03a20254`, `1..5`) and DMA path without modifying shutter-sound slots `0..7`.

## Design Highlights

- **4 direct link routes**: `0x4072a67c` (`MovieRecordApplicationService` start hook → `bl #0x40ca3474`, preimage `0x9415e37e`) plus the three non-loop PCM lookup calls `0x40e2f73c`, `0x40e2f7f8`, `0x40e2f80c`. The `0x4072a67c` hook covers the universal movie start path (physical REC button, shutter-as-REC, remote, SnapBridge, and PTP); the earlier `0x40f6ea48` hook only covered PTP/auto-op recording.
- **Built-in integer PCM synth**: Generates `CLASSIC`, `DOUBLE`, and `SINGLE` chimes in pure integer 48 kHz 16-bit stereo PCM (peak amplitude `24000`, ~-2.7 dBFS, `-mgeneral-regs-only` safe, lazy ~64 KB allocation). PCM buffers and synth helpers live in `src/platform/z63_c201/module_services/rec_beep_pcm.c` to keep `rec_beep.c` within the 500 SLOC architecture ceiling.
- **Custom WAV support**: `FX_Z502_REC_BEEP_OP_PUBLISH_WAV` / `CLEAR_WAV` accept up to `196608` bytes (1.024 s at 48 kHz stereo 16-bit) per slot (`0` = start, `1` = stop). Unset slots fall back to the built-in chime.
- **Live View audio capture pause/resume**: When Live View mic capture is active (`lv_audio_state` at `0xa03a2047c` == `1`, `lv_audio_rec_state` at `0xa03a20480` == `0`), pauses mode-1 LV audio via Nikon's thread-safe queue API `0x40e31874(cb)` (waits for completion callback `0x04104006`), waits until `codec_state` (`0xa02e56908`, accessor `0x40c83b84`) reaches `IDLE` (`1`), plays sound ID `10`/`11`, and always resumes mode-1 LV audio via `0x40e31764(1, cb)` (`0x04104005`).
- **Start timing**: Wait for the start callback without holding the service lock. Allow 15 ms to settle after completion. A timeout counts as skipped and still forwards the movie command.
- **Reliable stop chime**: Waits until both universal movie recording state (`0xa047746b4`, accessor `0x4072e1e8`) and movie audio capture state (`0xa03a20ed8`, accessor `0x40e35be8`) return to `0`.
- **Session-only, default OFF**: Volume (`1..5`) is saved before enqueueing and restored immediately; `CLEAR`, detach, panic, and shutdown disable it.

## Tone Presets

| Preset | Start Chime | Stop Chime |
|---|---|---|
| `CLASSIC` (0) | 2 kHz (55 ms) | 1.4 kHz double (45 + 40 + 45 ms) |
| `DOUBLE` (1) | 1.4 kHz → 2 kHz | 2 kHz → 1.4 kHz |
| `SINGLE` (2) | 2 kHz (55 ms) | 1.4 kHz (55 ms) |
| `CUSTOM` (3) | Published slot 0 WAV (fallback: Classic) | Published slot 1 WAV (fallback: Classic) |

## Verification Status

- **Host**: PASS (`tests/z50ii_rec_beep_host.c` via `tests.test_z50ii_port`, covering start completion, timeout, stop dispatch, and LV audio pause/resume).
- **Synthetic QEMU**: PASS (single-plugin run confirmed audio player started with IDs 10 and 11 on separate previews; captured stereo PCM lasted 55 ms and 130 ms).
- **Physical Camera (Z50II C1.03)**: PASS (verified audible start and stop chimes during real video recording via the universal `0x4072a67c` / `0xa047746b4` path).
