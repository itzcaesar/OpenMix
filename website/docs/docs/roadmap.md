# Roadmap

The full roadmap lives in the repository at
[`ROADMAP.md`](https://github.com/itzcaesar/OpenMix/blob/main/ROADMAP.md).
This page covers OpenMix 1.0.8 at [`3486d37`](https://github.com/itzcaesar/OpenMix/commit/3486d3785d50aae00dfac2dad20c433b825c2236) and the work ahead.

**Goal:** a VoiceMeeter-class virtual mixer for Windows: low-latency
ASIO/WASAPI I/O, VST3 plugin hosting per strip, an XY voice/pan pad,
several physical and virtual devices at once, and eventually its own
virtual audio driver so other apps see OpenMix as a speaker and a
microphone.

## Implemented

- Per-app capture timing in Audio Health, faster checks when audio runs low
  and independent recovery for apps sharing a strip.
- Routing presets with a send preview and per-app isolation repair.
- Individual folding, outside routing outlines and latency details on hover.
- Individual strip and bus locks for the desk and phone remote.
- Preflight checks for device availability, routing, muted inputs and recording storage.
- Read-only route tracing, searchable settings and processor resets with Undo.
- Background WASAPI recovery, individual app recovery and seven days of local
  dropout history with buffer readings from the first gap in a group.
- Live routing highlights, focused silence checks and grouped dropout alerts.
- Coincident dropout markers, private memory trends and anonymous diagnostic reports.
- Hotkey conflict warnings, checked session saves and partial meter redraws.
- Earlier virtual mic clock correction and Windows CI comparisons for callback
  timing, process CPU and signal delay.

- Strips and buses added/removed at runtime (up to 8 regular strips + pinned
  Virtual Cable strip, and up to 8 buses, A1–A4 / B1–B4); per-app routing;
  loopback capture; multi-device I/O with drift correction; parallel multi-core
  strip and bus-wave processing.
- Built-in processing: RNNoise and DeepFilterNet 3
  denoise, per-strip direct monitoring and latency breakdown, Pro-Suite **Gate**
  (hysteresis, SC HPF, lookahead), **Pro-Q 4 16-band dynamic/Mid-Side EQ**
  (slopes up to 96 dB/oct, Auto Gain, Band Solo), **6-style Compressor**
  (including **`TTM`** 3-band upward/downward mode & `0–200%` Mix), wideband &
  listen **De-esser**, **Ducker** (Attack/Hold/Release), **Reverb** (Brightness
  & wet HPF), **4-style True-Peak Strip Limiter** (with 1:1 Audition), HPF/LPF,
  header **`Simple`** toggle for classic knob layouts, and stacked
  Voice/Color/Space/Pan/3D 7.1 Binaural XY pad modules on strips and buses.
- Built-in **Pitch Correction** (`openmix://pitch-correction`: FFT-YIN +
  TD-PSOLA with `Mix`, humanizer, formant preserve/shift, octave-jump damping,
  and 6 presets) and **Voice Changer** (`openmix://voice-changer`: AM Radio,
  Megaphone, Walkie-Talkie, Telephone, Intercom, Lo-Fi Bitcrush) on every strip
  and bus.
- **VoicePad snapshots, glide automation & global hotkeys:** 4 snapshot slots
  (`S1`–`S4`) per strip/bus pad saving all five persistent modes (including
  `3D 7.1` binaural positioning) with configurable glide timing
  (`Instant`–`4.0 s`), system-wide global hotkeys, and full strip-preset insert
  state serialization.
- Mix-minus for callers, automix across mics, talkback, monitor dim / mono /
  alt speakers, link groups, per-strip sync delay, and scene fade time.
- VST3 chains on strips and buses (all 6 slots visible without scrolling);
  crash-safe scanning/probing, zero-IPC in-process rendering by default with
  NaN/exception isolation, optional isolated worker processes in Settings, VST2
  opt-in only, latency compensation, per-strip presets with plugin state.
- RMS meters, configurable peak-hold ballistics, clickable `-1 dBTP` / `SAFE`
  limiter badges on buses, true peak & correlation analyser, loudness
  normalisation, live 2048-point post-EQ RTA spectrum overlay, spectrum and LUFS per bus.
- Real-time engine & SIMD optimizations: SSE2 stereo biquads (`EQ`, `DeEss`,
  `TTM` 64-sample LR4 crossovers, `VoicePad`), 4-phase joint stereo SSE2
  `TruePeakDetector`, 4-wide `__m128` XMM `Reverb` comb banks, `__m128d`
  `KWeighting`, 8-wide SSE2 `AudioSafety` + `DcBlocker::processStereo`,
  zero-syscall `AudioWorkerPool` Dekker wakeups + `_mm_pause()` spin-wait across
  Pro-Suite chains with worker `FTZ/DAZ` denormal flushing, quiescent
  silent-strip and silent-bus fast-paths, and 100% wait-free `Soundboard` &
  `ReplayBuffer` rings.
- Multitrack 16/24/32-bit float WAV and lossless 16/24-bit FLAC recorder (with
  custom folder, `~3.8 GB` WAV segment rollover, and `1 GB`/`128 MB` low-disk
  guard), wait-free replay buffer, 40-pad soundboard with interactive waveform
  trim/fade/pitch editor, Myinstants browser and local cache, sidebar **Media
  Player** tab with Cinema video pop-out, DMCA-Safe stream muting and Trim/Sections
  editor, per-game/app foreground auto-scene switching, `.openmix` portable Rig
  Bundles, global hotkeys, in-app update downloader/installer.
- Phone Remote 2.0 & WebSocket API with QR Pairing PIN auth, responsive
  phone/tablet dark console UI, dual RMS+peak meters, 10-slot FX drawers, 5-mode
  7.1 VoicePad with snapshot save/clear/glide, Hold-mode soundboard pads, and a
  **Media** control view with artwork & section cues (legacy OSC/MIDI remote removed).
- Phase 7 shared-memory virtual audio ABI (`OpenMixDriverABI.h`), engine
  `DriverBridge` (`B1–B4` virtual buses), and user-mode `OpenMixASIO.dll` COM
  driver built, packaged, and registerable in one click from **Settings > Audio
  & Recording** (or during install) for DAWs.
- Light/dark themes, compact mode, collapsible strip and bus sections, 6-tab
  Settings window, embedded Inter + JetBrains Mono typography with Direct2D
  Smooth AA toggle, Hardware / Virtual bus groups, custom bus names, status bar
  with engine CPU% and audio capsule.
- Installer (Inno Setup, built by CI for tags, with optional `OpenMixASIO.dll`
  COM registration), opt-in update check, AGPLv3 licensing.

## Still open

- **Kernel WaveRT / ACX `.sys` virtual audio driver (Phase 7):** requires Windows Driver Kit (WDK), VM + Driver Verifier testing, and EV / Microsoft Partner Center attestation signing so Discord, OBS and games can pick native Windows `OpenMix B1–B4` microphones without VB-Cable. (`OpenMixDriverABI.h`, `DriverBridge`, and user-mode `OpenMixASIO.dll` for DAWs are complete.)
- **Windows Authenticode signing:** CI publishes unsigned installers until a signing certificate is configured. (Real-hardware WASAPI/ASIO beta QA and interactive UI/documentation milestones are complete.)

## Architecture target (after Phase 7)

```
 Hardware inputs (ASIO / WASAPI) ─┐
 Virtual inputs (OpenMix driver) ─┼─> Strips: gain -> built-in dyn/EQ -> VST3 chain -> XY pad -> fader
 Loopback capture ────────────────┘                                   │
                                                                      ▼
                                              Send matrix -> Buses (EQ, comp, VST3, limiter, fader)
                                                                      │
                     ┌──────────────────┬─────────────────────────────┼─────────────────┐
                     ▼                  ▼                             ▼                 ▼
              A1 (ASIO master)   A2 (WASAPI + resampler)   B1/B2 (OpenMix driver)   Recorder
```
