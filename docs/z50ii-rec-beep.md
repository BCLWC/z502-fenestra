# Nikon Z50II Video Recording Start/Stop Beep (`camera.video.rec_beep` v2)

Slot **21** in `targets/z50ii-c103-service-registry.json` (`port_rec_beep.h`, `targets/z50ii_c103/services/rec_beep.json`) provides video recording start/stop chimes and custom WAV playback on Nikon Z50II C 1.03.

## Why v2 Replaced Sound IDs 8/9

Stock Z50II firmware (`0x40e2f618`) unconditionally rejects built-in beep IDs `8` and `9` whenever Live View / audio stream state (`0xa02e56bf8`) is active. Version 2 switches to unused sound IDs **`10`** (start) and **`11`** (stop), which bypass that gate and share the proven `wav_shutter` volume (`0xa03a20254`, `1..5`) and DMA path without modifying shutter-sound slots `0..7`.

## Design Highlights

- **4 direct link routes**: `0x40f6ea48` (`StartMovieRec -> cmd=4`) plus the three non-loop PCM lookup calls `0x40e2f73c`, `0x40e2f7f8`, `0x40e2f80c`.
- **Built-in integer PCM synth**: Generates `CLASSIC`, `DOUBLE`, and `SINGLE` chimes in pure integer 48 kHz 16-bit stereo PCM (`-mgeneral-regs-only` safe, lazy ~64 KB allocation).
- **Custom WAV support**: `FX_Z502_REC_BEEP_OP_PUBLISH_WAV` / `CLEAR_WAV` accept up to `196608` bytes (1.024 s at 48 kHz stereo 16-bit) per slot (`0` = start, `1` = stop). Unset slots fall back to the built-in chime.
- **Start timing**: Wait for the start callback without holding the service lock. Allow 15 ms to settle after completion. A timeout counts as skipped and still forwards the movie command. Check audio bleed on hardware.
- **Reliable stop chime**: Waits until both movie recording state (`0xa03ce8210`) and movie audio capture state (`0xa03a20ed8`) return to `0`.
- **Session-only, default OFF**: Volume (`1..5`) is saved before enqueueing and restored immediately; `CLEAR`, detach, panic, and shutdown disable it.

## Tone Presets

| Preset | Start Chime | Stop Chime |
|---|---|---|
| `CLASSIC` (0) | 2 kHz (55 ms) | 1.4 kHz double (45 + 40 + 45 ms) |
| `DOUBLE` (1) | 1.4 kHz → 2 kHz | 2 kHz → 1.4 kHz |
| `SINGLE` (2) | 2 kHz (55 ms) | 1.4 kHz (55 ms) |
| `CUSTOM` (3) | Published slot 0 WAV (fallback: Classic) | Published slot 1 WAV (fallback: Classic) |

## Test build status

The host tests cover start completion, timeout and stop dispatch. In a single-plugin QEMU run, the audio player started with IDs 10 and 11 on separate previews. The captured stereo PCM lasted 55 ms and 130 ms. These checks do not establish speaker output or audio bleed.

On a physical Z50II, the combined card showed no loaded plugins. Rebuilding the directory is still awaiting a camera retest. In one QEMU run with the rebuilt ten-plugin layout, nine workers ran and the battery worker timed out. Keep a backup of the existing card directory and restore it if loading fails.
