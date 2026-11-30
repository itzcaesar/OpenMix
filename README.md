# OpenMix

A free, open-source audio mixer for Windows. Put your mic, other devices, single apps
(Spotify, a game, Discord) or everything an output device plays on their own strips, clean
them up, and send a separate mix to your headphones, the stream and the call.

![The OpenMix desk: three input strips (Mic, Music, Room mic) and three buses (Phones, Stream, Call).](website/docs/assets/openmix-desk.png)

**[Download](https://github.com/itzcaesar/OpenMix/releases/latest)** ·
**[User guide](https://itzcaesar.github.io/OpenMix/docs/)** ·
**[Changelog](CHANGELOG.md)** ·
**[Roadmap](ROADMAP.md)**

## Features

- **Inputs:** up to 8 regular strips plus a dedicated **Virtual Cable** strip. Each strip takes a
  channel of your audio interface (ASIO, WASAPI or DirectSound), any other Windows input, one
  app's audio, or everything an output device plays.
- **Voice processing on every strip & bus:** RNNoise and DeepFilterNet 3 noise removal, gate,
  filters, 8-band EQ, compressor, de-esser, ducking, stereo room reverb, true-peak strip limiter,
  and a 4-mode voice pad on strips; EQ, compressor, voice pad, inserts and limiter on buses.
- **Built-in Pitch Correction & VST3 plugins** on every strip and bus: studio-grade built-in
  **Pitch Correction** (`openmix://pitch-correction`, FFT-YIN + TD-PSOLA with retune speed,
  humanizer, formant preserve/shift, vibrato, robot mode and presets) alongside up to 6 VST3 slots
  with crash-safe scanning/probing, zero-IPC in-process rendering across parallel audio workers by
  default, and optional worker-process audio isolation in Settings.
- **Outputs:** up to 8 buses (A1-A4 hardware, B1-B4 virtual) to any output, each with EQ,
  compressor, voice pad, plugins and a true-peak safety limiter. A routing matrix shows every send in one
  grid, plus mix-minus, automix, talkback and monitor controls.
- **Creator tools:** multitrack 16/24/32-bit float WAV recorder, replay buffer, 32-pad soundboard
  with built-in Myinstants browser and local cache, spectrum, true peak, correlation and LUFS on every bus.
- **Collapsible desk, scenes & global hotkeys:** collapsible strip and bus sections that keep all
  6 insert slots visible without scrolling, instant scene recall with crossfades, and global hotkeys
  that work while a game has focus.
- **Remote control & updates:** OSC, a tabbed phone/browser remote with LAN link & QR code,
  MIDI controllers, Stream Deck, and in-app release updates.

## Install

Download `OpenMix-<version>-setup.exe` (or the portable zip) from
[Releases](https://github.com/itzcaesar/OpenMix/releases/latest). Needs Windows 10 2004 or
later, 64-bit.

The builds aren't code-signed yet, so SmartScreen may say "Windows protected your PC":
click **More info**, then **Run anyway**.

## Quick start: mic to Discord, music to your headphones

1. **Setup > Audio device:** pick your audio device (ASIO for the lowest latency).
2. **Input 1:** choose your mic as the source and switch on **NR** to remove background noise.
3. **Input 2:** choose **Application audio** and pick Spotify or a game.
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
| [Strips & voice processing](https://itzcaesar.github.io/OpenMix/docs/strips/) | Sources, noise removal, EQ, dynamics, voice pad, copy/paste and multi-select |
| [Buses & outputs](https://itzcaesar.github.io/OpenMix/docs/buses/) | Hardware and virtual buses, virtual cables, routing, loudness |
| [Plugins](https://itzcaesar.github.io/OpenMix/docs/plugins/) | VST3 hosting, presets, crash safety, VST2 (local builds) |
| [Remote control](https://itzcaesar.github.io/OpenMix/docs/remote/) | OSC, phone remote, WebSocket API, MIDI, Stream Deck |
| [Scenes, hotkeys & creator tools](https://itzcaesar.github.io/OpenMix/docs/creator/) | Scenes, global hotkeys, recorder, replay, soundboard & Myinstants browser |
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
| `Source/app/` | Window, menus, session saving, settings, auto-updater, hotkeys, OSC/MIDI/phone remote |
| `Source/engine/` | Parallel mixer engine, strips, plugin hosting (in-process & optional sandbox), device and app capture |
| `Source/creator/` | Recorder, replay buffer, soundboard, Myinstants browser client |
| `Source/dsp/` | Real-time DSP: filters, dynamics, reverb, pitch correction, true-peak limiter, loudness, noise removal |
| `Source/ui/` | Embedded fonts, theme, widgets, collapsible strip and bus views, 6-tab settings & panels |
| `tests/` | `CoreTests` (DSP, no JUCE) and `AppTests` (engine, sessions, remote), run by `ctest` |
| `installer/` | Inno Setup installer and the signing script |
| `docs/`, `website/` | Design notes, [code signing](docs/SIGNING.md), the [virtual driver plan](docs/VIRTUAL_DRIVER_PLAN.md), and the user guide source |

**Releases:** push a version tag (`git tag v0.2.5`, `git push origin v0.2.5`). CI builds and
tests the app and attaches the zip and installer to a GitHub release.

## License

GNU AGPLv3 (see `LICENSE`). Built on JUCE (AGPLv3 option), with RNNoise v0.1.1
(BSD-3-Clause, `Source/third_party/rnnoise/COPYING`), DeepFilterNet `libDF` v0.5.6 (MIT or
Apache-2.0, `external/DeepFilterNet/`), and embedded Inter and JetBrains Mono fonts
(SIL Open Font License 1.1, `resources/fonts/`). DeepFilterNet model weights are downloaded
separately and are not included in releases.
