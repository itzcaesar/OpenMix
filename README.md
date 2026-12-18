# OpenMix

A free, open-source audio mixer for Windows. Put your mic, other devices, Windows apps
(individually or grouped) or everything an output device plays on their own strips, clean
them up, and send a separate mix to your headphones, the stream and the call.

<picture>
  <source media="(prefers-color-scheme: light)" srcset="website/docs/assets/openmix-desk-light.png">
  <img src="website/docs/assets/openmix-desk.png" alt="The OpenMix desk: four input strips (Mic on an audio interface, Spotify, a game and Discord) and three buses (Phones, Stream, Call), with live meters, loudness readings and analysers.">
</picture>

**[Download](https://github.com/itzcaesar/OpenMix/releases/latest)** ·
**[User guide](https://itzcaesar.github.io/OpenMix/docs/)** ·
**[Changelog](CHANGELOG.md)** ·
**[Roadmap](ROADMAP.md)**

## Features

- **Inputs:** up to 8 regular strips plus a dedicated **Virtual Cable** strip. Each strip takes a
  channel of your audio interface (ASIO, WASAPI or DirectSound), any other Windows input, a mix
  of Windows apps with individual volume and mute, or everything an output device plays.
- **Voice processing on every strip & bus:** RNNoise and DeepFilterNet 3 noise removal,
  per-strip direct monitoring, a click-for-breakdown latency readout,
  Pro-Suite gate, filters, 16-band Pro-Q 4 dynamic/M-S parametric EQ (with slopes up to
  96 dB/oct), 6-style compressor (including Pro-C 3 style `TTM` 3-band upward/downward
  compression and 0–200% Mix), wideband/listen de-esser, ducking with Hold, bright/HPF stereo
  room reverb, true-peak strip limiter, a header **`Simple`** UI toggle for classic knob view,
  and a 5-mode voice pad (`Voice`, `Pan`, `Color`, `Space`, `3D 7.1` Binaural) on strips; EQ,
  compressor, voice pad, inserts and limiter on buses.
- **Built-in Pitch Correction, Voice Changer & VST3 plugins** on every strip and bus: studio-grade
  built-in **Pitch Correction** (`openmix://pitch-correction`, FFT-YIN + TD-PSOLA with retune
  speed, humanizer, formant preserve/shift, phase-aligned `Mix`, vibrato, robot mode and presets)
  and **Voice Changer** (`openmix://voice-changer`, AM Radio, Megaphone, Walkie-Talkie, Telephone,
  Intercom and Lo-Fi Bitcrush) alongside up to 6 VST3 slots with crash-safe scanning/probing,
  full preset plugin-state recall, zero-IPC in-process rendering across parallel audio workers by
  default, and optional worker-process audio isolation in Settings.
- **Outputs:** up to 8 buses (A1-A4 hardware, B1-B4 virtual) to any output or the user-mode
  `OpenMixASIO.dll` virtual bridge, each with EQ, compressor, 4-snapshot/glide voice pad, plugins
  and clickable `-1 dBTP` / `-0.3 dBFS` limiters. A routing matrix shows every send in one grid,
  plus mix-minus, automix, talkback and monitor controls. **Never send to** keeps a strip
  out of a chosen bus across scenes, remote commands and indirect feeds.
- **Audio health:** click the CPU meter for a 90-second history of load peaks and dropouts,
  device latency, clock correction and per-link counters. Adaptive buffer recommendations
  let you trade latency for stability between takes.
- **Acoustic echo cancellation** uses a separate speaker bus to reduce playback leaking
  into a mono mic. **Analog Saturation** adds Tube, Tape or Console colour to any strip or bus.
- **Creator tools, Soundboard & Media Player:** multitrack 16/24/32-bit float WAV and lossless
  16/24-bit FLAC recorder (with automatic ~3.8 GB WAV segment rollover and low-disk protection),
  recording markers (**Ctrl+Shift+M**), multi-track replay buffer, 40-pad soundboard with waveform trim/fade/pitch editor, built-in
  Myinstants browser and local cache, sidebar **Media Player** tab with playlists/queue, Cinema video
  pop-out, DMCA-Safe stream muting, Auto-LUFS, selectable Auto-Duck, WSOLA pitch/speed, and non-destructive
  Trim/Sections/A–B Loop editor, live post-EQ RTA spectrum overlay, true peak, correlation and LUFS on every bus.
- **Collapsible desk, scenes, rig bundles & global hotkeys:** collapsible strip and bus sections
  with individual controls you can hide under **View > Built-in controls**, instant scene recall with crossfades and
  per-game/app foreground auto-switching, portable single-file `.openmix` Rig Bundles, one-click
  `OpenMixASIO.dll` registration in Settings, global hotkeys that work while a game has focus, and
  a `Ctrl+K` **Command Palette** to find any scene, track, pad, strip or action by typing.
- **Phone remote 2.0, Stream Deck & updates:** responsive dark-console phone/tablet remote with QR PIN pairing,
  dual RMS+peak meters, fine dB nudge, collapsible 10-slot FX drawers, 5-mode XY VoicePad with 7.1
  ring and snapshot glides, Hold-mode soundboard pads, a full **Media** tab (artwork, scrub, playlists,
  DMCA Safe, and section cue jumps), an Elgato **Stream Deck** plugin (mutes, faders and Stream Deck +
  dials, scenes, soundboard pads, recording and the replay buffer), and in-app release updates.

## Install

Download `OpenMix-<version>-setup.exe` (or the portable zip) from
[Releases](https://github.com/itzcaesar/OpenMix/releases/latest). Needs Windows 10 2004 or
later, 64-bit.

The builds aren't code-signed yet, so SmartScreen may say "Windows protected your PC":
click **More info**, then **Run anyway**.

## Quick start: mic to Discord, music to your headphones

1. **Setup > Audio device:** pick your audio device (ASIO for the lowest latency).
2. **IN 1:** choose your mic as the source (on an ASIO interface its inputs are under
   **Main device**) and switch on **NR** to remove background noise.
3. On **Input 2**, choose **Mix Windows apps > Add app** to put Spotify and a game on one strip.
4. **A1** is what you hear: set its output to your headphones.
5. **B1** is for apps that need a microphone: set its output to a virtual cable such as
   [VB-Cable](https://vb-audio.com/Cable/) ("CABLE Input"), then pick "CABLE Output" as the
   mic in Discord or OBS.
6. Use each strip's **SENDS** keys to choose where it goes: mic on A1 and B1, music on A1.

Everything saves automatically. The [user guide](https://itzcaesar.github.io/OpenMix/docs/getting-started/)
walks through the rest.

## User guide

| Page | What's in it |
|---|---|
| [Getting started](https://itzcaesar.github.io/OpenMix/docs/getting-started/) | First run, the window, keyboard shortcuts, where files are saved |
| [Setups & best practices](https://itzcaesar.github.io/OpenMix/docs/setups/) | Virtual cables for Discord and OBS, common setups, latency |
| [Strips & voice processing](https://itzcaesar.github.io/OpenMix/docs/strips/) | Sources, noise removal, EQ, dynamics, voice pad, copy/paste and multi-select |
| [Buses & outputs](https://itzcaesar.github.io/OpenMix/docs/buses/) | Hardware and virtual buses, virtual cables, routing, loudness |
| [Plugins](https://itzcaesar.github.io/OpenMix/docs/plugins/) | Built-in Pitch Correction & Voice Changer, VST3 hosting, presets, crash safety, VST2 |
| [Remote control](https://itzcaesar.github.io/OpenMix/docs/remote/) | Phone/browser UI, QR code, strip FX & VoicePad glides, WebSocket JSON API, Stream Deck plugin |
| [Scenes, hotkeys & creator tools](https://itzcaesar.github.io/OpenMix/docs/creator/) | Scenes, global hotkeys, recorder, replay, soundboard & Myinstants browser |
| [Interface & themes](https://itzcaesar.github.io/OpenMix/docs/interface/) | The window, menus, command palette, light and dark themes |
| [Troubleshooting](https://itzcaesar.github.io/OpenMix/docs/troubleshooting/) | Known limits, common problems, reliability |

## Build from source

Needs Visual Studio 2026 with **Desktop development with C++** (includes CMake) and the
stable Rust toolchain (for DeepFilterNet).

```powershell
git clone --recursive https://github.com/itzcaesar/OpenMix.git
cd OpenMix
cmake --preset vs2026
cmake --build --preset release
ctest --test-dir build -C Release
.\build\OpenMix_artefacts\Release\OpenMix.exe
```

Or in Visual Studio: **File > Open > Folder**, pick the `vs2026` preset, set the startup item
to `OpenMix.exe` and press F5.

| Folder | What's in it |
|---|---|
| `Source/app/` | Window, menus, session saving, settings, auto-updater, hotkeys, phone/browser WebSocket remote |
| `Source/engine/` | Parallel mixer engine with callback timing diagnostics, quiescent strip/bus fast-paths, low-latency `IAudioClient3` / desktop & app capture, plugin hosting, `DriverBridge` |
| `Source/creator/` | Recorder, replay buffer, wait-free soundboard, Myinstants browser client |
| `Source/dsp/` | SSE2-vectorized real-time DSP: 16-band EQ, Pro-Suite dynamics (`TTM`), 4-wide XMM reverb, 4-phase true-peak limiter, pitch correction, voice changer, K-weighted loudness, neural denoise |
| `Source/ui/` | Embedded fonts, theme, widgets, collapsible strip and bus views, 6-tab settings & panels |
| `driver/` | Shared-memory virtual audio ABI (`OpenMixDriverABI.h`) and user-mode `OpenMixASIO.dll` COM driver |
| `tests/` | `CoreTests` (DSP & driver ABI, no JUCE) and `AppTests` (engine, sessions, presets, phone remote), run by `ctest` |
| `streamdeck/` | Stream Deck plugin (plain Node, no dependencies); `node --test streamdeck/test/plugin.test.js` runs its tests |
| `installer/` | Inno Setup installer and the signing script |
| `docs/`, `website/` | Design notes, [code signing](docs/SIGNING.md), the [virtual driver plan](docs/VIRTUAL_DRIVER_PLAN.md), and the user guide source |

### Publishing a release

Use `.\tools\set-version.ps1 -Next -Preview` to check the next patch and
`.\tools\set-version.ps1 -Next` to apply it. For an explicit version, pass
the version number instead of `-Next`. Update both changelogs and the website
release summary. Push the changes and wait for CI to pass. Tag the tested
commit with `v` followed by the version from `CMakeLists.txt` and push that
tag. GitHub Actions tests it again and publishes the installer, portable ZIP,
Stream Deck plugin and SHA-256 checksums.

The archive follows publication order from `v0.1.0` through `v0.1.73`.
The source snapshot `v0.1.57-unreleased` had no installer and its changes
shipped in `v0.1.57`. Archived binaries retain their original embedded
versions. From `v0.1.74` onward the app, tag and package names agree.
If an older installation misses an update, install the
[latest release](https://github.com/itzcaesar/OpenMix/releases/latest)
once to resume in-app updates.

**Docs screenshots:** `.\build\OpenMix_artefacts\Release\OpenMix.exe --doc-shots website\docs\assets`
renders the website's screenshots from a staged desk with real audio running. It opens no window
or audio device and leaves your settings alone.

## License

GNU AGPLv3 (see `LICENSE`). Built on JUCE (AGPLv3 option), with RNNoise v0.1.1
(BSD-3-Clause, `Source/third_party/rnnoise/COPYING`), DeepFilterNet `libDF` v0.5.6 (MIT or
Apache-2.0, `external/DeepFilterNet/`), and embedded Inter and JetBrains Mono fonts
(SIL Open Font License 1.1, `resources/fonts/`). DeepFilterNet model weights are downloaded
separately and are not included in releases.
