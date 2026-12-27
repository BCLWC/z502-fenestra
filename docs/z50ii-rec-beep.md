# Nikon Z50II Video Recording Start/Stop Beep (`camera.video.rec_beep` v1)

Slot **21** in `targets/z50ii-c103-service-registry.json` (`port_rec_beep.h`, `targets/z50ii_c103/services/rec_beep.json`) provides session-only audio chimes when video recording starts and stops on Nikon Z50II C 1.03.

## Design Highlights

- **Separate from custom shutter sound**: Uses Nikon's built-in beep sounds (`sound_id 8` High ~40 ms, `sound_id 9` Low ~40 ms) through the direct audio play path (`play_fn`), leaving the 8 dynamic shutter-sound slots owned by `camera.photo.wav_shutter` untouched.
- **Zero audio bleed on start**: Hooks the single `StartMovieRec` dispatch call (`link: true`, `fx_z502_rec_beep_start_cmd`) *before* `cmd=4` opens the movie microphone pipeline, waits for the audio completion callback (`<= 150 ms` cap per tone) plus a 15 ms settle window, and only then enters stock recording start.
- **Reliable stop chime**: Observes the movie recording state word (`0 -> 1 -> 2 -> 3 -> 0`) and waits until the movie audio capture state and speaker busy flags both return to `0`, covering REC button, PTP/remote, card-full, and time-limit stops alike.
- **Non-destructive volume**: Saves the stock beep volume word immediately before enqueueing a chime (`1..3`) and restores it immediately after enqueueing.
- **Session-only, default OFF**: Boots OFF; `CLEAR`, detach, panic, and shutdown immediately disable it.

## Tone Presets

| Preset | Start Chime | Stop Chime |
|---|---|---|
| `CLASSIC` (0) | High (`8`) | Low-Low (`9` -> `9`) |
| `DOUBLE` (1) | Low -> High (`9` -> `8`) | High -> Low (`8` -> `9`) |
| `SINGLE` (2) | High (`8`) | Low (`9`) |
