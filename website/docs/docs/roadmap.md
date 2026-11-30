# Roadmap

The full roadmap lives in the repository at
[`ROADMAP.md`](https://github.com/itzcaesar/OpenMix/blob/main/ROADMAP.md).
This page is a summary of where OpenMix stands (as of 0.2.5) and what is still open.

**Goal:** a VoiceMeeter-class virtual mixer for Windows: low-latency
ASIO/WASAPI I/O, VST3 plugin hosting per strip, an XY voice/pan pad,
several physical and virtual devices at once, and eventually its own
virtual audio driver so other apps see OpenMix as a speaker and a
microphone.

## Done (through 0.2.5)

- Strips and buses added/removed at runtime (up to 8 regular strips + pinned
  Virtual Cable strip, and up to 8 buses, A1–A4 / B1–B4); per-app routing;
  loopback capture; multi-device I/O with drift correction; parallel multi-core
  strip and bus-wave processing.
- Built-in processing: RNNoise and DeepFilterNet 3 denoise, gate, 8-band EQ,
  compressor, de-esser, ducking, stereo room reverb, 4x-oversampled strip
  true-peak limiter, HPF/LPF, and stacked Voice/Color/Space/Pan XY pad modules
  on strips and buses.
- Built-in **Pitch Correction** insert plugin (`openmix://pitch-correction`:
  FFT-accelerated YIN + epoch-tracked Catmull-Rom TD-PSOLA, retune speed,
  humanizer, formant preserve/shift, transpose, vibrato, robot mode, 6 presets)
  available on every strip and bus.
- Mix-minus for callers, automix across mics, talkback, monitor dim / mono /
  alt speakers, link groups, per-strip sync delay, and scene fade time.
- VST3 chains on strips and buses (all 6 slots visible without scrolling);
  crash-safe scanning/probing, zero-IPC in-process rendering by default with
  NaN/exception isolation, optional isolated worker processes in Settings, VST2
  opt-in only, latency compensation, per-strip presets.
- RMS meters, configurable peak-hold ballistics, bus true-peak limiter, true
  peak & correlation analyser, loudness normalisation, spectrum and LUFS per bus.
- Multitrack 16/24/32-bit float WAV recorder with custom folder, replay buffer,
  32-pad soundboard with Myinstants browser and local cache, scenes, global
  hotkeys, in-app update downloader/installer.
- OSC, tabbed phone / WebSocket remote with LAN link & QR code, MIDI remote,
  Stream Deck via OSC/WebSocket.
- Light/dark themes, compact mode, collapsible strip and bus sections, 6-tab
  Settings window, embedded Inter + JetBrains Mono typography with Direct2D
  Smooth AA toggle, Hardware / Virtual bus groups, custom bus names, status bar
  with engine CPU% and audio capsule.
- Installer (Inno Setup, built by CI for tags), opt-in update check,
  AGPLv3 licensing.

## Still open

- **Radio / megaphone voice-changer distortion FX:** built-in pitch correction,
  humanizer, formant shift and robot mode shipped in `0.2.5`; dedicated
  radio/megaphone distortion FX remain open in Phase 4.
- **Optional vs in-process UI isolation:** Plugin editor windows and
  state/control calls remain in the app process; audio isolation is
  available as an opt-in Setting (adds two callback blocks of latency when
  enabled).
- **Surround / binaural positioning, pad automation**: Phase 6, open.
- **Own virtual audio driver** (Phase 7, kernel work): **one** installed
  driver exposing multiple virtual endpoints (`B1–B3` virtual mics for
  Discord/OBS/games, plus optional virtual playback inputs) and an
  optional user-mode virtual ASIO COM DLL for DAWs. Planned around
  Microsoft's modern **ACX** (KMDF) audio framework (with SysVAD as a
  WaveRT reference), a fixed/explicitly managed endpoint pool to avoid
  PnP glitches during calls, a non-blocking shared-memory ring buffer +
  `ClockBridge` path, VM + Driver Verifier testing, and EV
  (hardware/Cloud HSM) + Microsoft Partner Center attestation signing.
  See the full guide at
  [`docs/VIRTUAL_DRIVER.md`](https://github.com/itzcaesar/OpenMix/blob/main/docs/VIRTUAL_DRIVER.md).
- **Release checklist (Phase 9):** troubleshooting guide and beta testing
  on different hardware (Realtek, USB headsets, Focusrite/Behringer ASIO).
  The troubleshooting guide is now partly covered by this site's
  [Troubleshooting](troubleshooting.md) page.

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
