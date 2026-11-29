# Getting started

## Requirements

- Windows 10 2004 or later.
- To build it yourself: Visual Studio 2026 with the **Desktop development
  with C++** workload (it includes CMake).

## Install

Download the release from the
[releases page](https://github.com/itzcaesar/OpenMix/releases):

- `OpenMix-windows-x64.zip`: the app, README and licence, in a zip.
- `OpenMix-<version>-setup.exe`: the Windows installer.

Or, for the latest `main` build, open the latest run under **Actions** in
the repository and download the `OpenMix-windows-x64` artifact.

## Build it yourself

Clone with submodules (JUCE and RNNoise):

```powershell
git clone --recursive https://github.com/itzcaesar/OpenMix.git
```

**In Visual Studio:** File > Open > Folder, pick the `vs2026` preset, set
the startup item to `OpenMix.exe`, press F5.

**From a Developer PowerShell for VS 2026:**

```powershell
cmake --preset vs2026
cmake --build --preset release
ctest --test-dir build -C Release
.\build\OpenMix_artefacts\Release\OpenMix.exe
```

## The window

- **Header:** OpenMix, the **Mixer**, **View** and **Setup** menus, the
  scene stepper (**<**, the scene picker, **>**, **Store**, **New**),
  **Record** and its options, **Replay**, **Soundboard** (shows or hides
  the soundboard bar), and the window buttons. Drag the header to move the
  window; double-click it to maximise. **Settings** is in the Setup menu.
- **Inputs** on the left, **buses** on the right. **+ Strip** and **+ Bus**
  sit next to the section names. Buses are grouped **Hardware** (A1 to A4)
  and **Virtual** (B1 to B4, up to 8 buses total); **+ Bus** asks for the
  group first, then an optional custom name, and takes the next free slot in
  that group.
- Every strip and bus ends in the same **fader bay**, so faders, meters and
  keys line up across the desk. The number above each meter is the held
  peak; a red bar under it marks 0 dBFS or more.
- The **bottom bar** shows LIVE, the engine's own CPU%, plugin scanning
  and recording progress, a lamp for each remote you switched on (OSC,
  phone, MIDI), and on the right the audio device, sample rate, buffer,
  latency and dropouts. Click that readout for Audio settings.
- A warning banner appears if the main device's input and output are two
  different Windows devices, because their clocks drift and that crackles.
  The banner explains the fix.

## First mix

See [Quick start](index.md#quick-start-mic-to-discord-music-to-your-headphones)
on the home page: mic on Input 1, an app on Input 2, A1 to your headphones,
B1 to a virtual cable for Discord or OBS.

## Windows and audio setup

### Do you need ASIO?

- **For virtual mixing: no.** If you are mixing apps, games, Discord, a USB
  mic, a gaming headset or virtual cables, **Windows Audio (WASAPI)** is all
  you need—and usually easier, because shared-mode WASAPI lets Windows and
  OpenMix share your headphones without exclusive-lock conflicts. Avoid
  wrapper drivers like `ASIO4ALL` unless you specifically need them, as they
  often lock out Discord or browsers.
- **Use ASIO** if you own a studio audio interface with native
  manufacturer ASIO drivers (Focusrite, Behringer UMC, Audient, RME, SSL,
  etc.) and want the lowest possible latency (`64–128` samples) for live mic
  monitoring with one shared hardware clock.
- **Separate mic and headphones on Windows Audio:** If your mic (e.g. USB
  mic) and headphones are two different Windows devices, set Output to your
  headphones and Input to **`<none>`** in **Setup > Audio device**, then
  pick your mic on Strip 1 with **Windows input device** so OpenMix's clock
  bridge prevents split-clock crackling.

### Windows Playback and Recording best practices

Open Windows' classic Sound panel (`Win + R`, run `mmsys.cpl`) and apply
these settings across your **Playback** and **Recording** devices:

- **Default Playback device (choose one workflow):**
  - *Per-app capture (`Application audio`):* Leave Windows Default Playback on
    your real headphones/speakers. Use **App's own output** in a captured
    strip's source menu to move that app's direct sound onto an unused device
    (such as monitor HDMI audio or a spare virtual cable) so you don't hear it
    twice.
  - *Whole-desktop capture via virtual cable (`Virtual Cable`, until EV signing):*
    Set Windows Default Playback to a virtual cable (`CABLE Input`), then pick
    that cable on OpenMix's pinned **Virtual Cable** strip (under **Virtual
    cable playback loopback** or **Virtual cable capture**) and route it to
    `A1` (headphones) and your other buses. This strip is a workaround until
    OpenMix can afford EV driver signing for [Phase 7](roadmap.md); if you also
    output `B1` to a virtual mic for Discord/OBS, use a second virtual cable (or
    an unused physical output for Virtual Cable) so `B1` does not feed back into
    the same cable.
  - *Whole-desktop capture via spare physical output (`Windows output (loopback)`):*
    Set Windows Default Playback to an unused/dummy device (such as monitor HDMI
    audio), capture that device on a strip via **Windows output (loopback)**,
    and send it to `A1` (your real headphones). All Windows audio flows through
    OpenMix with no feedback.
- **Default Recording / Discord & OBS mic:** Point bus `B1` at a virtual
  cable's playback end (`CABLE Input`) and pick `CABLE Output` as the mic in
  Discord or OBS (or set `CABLE Output` as Windows Default Recording / Default
  Communications so games default to your mixed mic).
- **Lock everything to `48000 Hz`:** In *Properties > Advanced* on your
  headphones, mic and virtual cables, set **`24-bit, 48000 Hz`** (or
  `16-bit, 48000 Hz` if that is the device's maximum). OpenMix, OBS and
  Discord all run at `48 kHz` natively, so matching avoids extra resampling.
- **Turn OFF Exclusive Mode:** Uncheck *Allow applications to take exclusive
  control of this device* in *Properties > Advanced* on shared headphones,
  mics and virtual cables so games or browsers cannot steal the device mid-mix.
- **Turn OFF Audio Enhancements and Spatial Sound** on devices OpenMix reads
  or writes so Windows does not add hidden EQ, virtual surround or phase
  issues.
- **Disable Communications auto-ducking:** On the **Communications** tab of
  `mmsys.cpl`, choose **Do nothing** so Windows does not lower music/game
  volumes whenever a call starts.
- **Keep "Listen to this device" OFF** on mics and `CABLE Output`—OpenMix
  monitors via your `MON` bus (`A1`), and Windows' listen checkbox creates
  echo or feedback.
- **Avoid double mic processing:** If OpenMix is running NR, Gate, Comp or
  De-esser on your mic, turn off Windows AGC/Noise Suppression and Discord's
  Krisp/AGC so two processors don't pump against each other.
- **WASAPI buffer and USB stability:** `256–480` samples (Windows shared
  WASAPI's engine period is `10 ms` / `480` samples at `48 kHz`) is a reliable
  sweet spot; plug USB mics/headsets directly into motherboard USB ports
  rather than unpowered hubs.

## Settings

Settings holds: light or dark theme, compact mode, hotkeys, start with Windows, start minimized, keep running
in the tray when the window closes, plugin scanning, crash-safe probing and optional audio worker isolation,
presets and VST3 folders, the update check, OSC, phone / WebSocket and MIDI
remote control, and the log folder. In the tray, double-click opens the
mixer; right-click to quit.

The **update check** is off by default. When on, OpenMix asks GitHub once
at startup whether a newer release exists and, if so, shows an Update
button that opens the release page. It doesn't download or install anything.

## Where things are saved

| What | Where |
|---|---|
| Session (devices, theme, strips, plugins and their settings, buses, soundboard) | `%APPDATA%\OpenMix\session.xml`, every 10 seconds (plugin state at most once a minute) and on exit |
| Scenes | inside the session |
| App settings (startup, tray, OSC, phone/WebSocket, MIDI, hotkeys, recording options) | `%APPDATA%\OpenMix\settings.xml` |
| Soundboard cache | `%APPDATA%\OpenMix\SoundboardCache` |
| Log and crash reports | `%APPDATA%\OpenMix\openmix.log`, `crash-<time>.txt` |
| Recordings and replays | `Documents\OpenMix Recordings` |
| Plugin presets | `Documents\OpenMix Presets` |

## Keyboard

Tab and Shift+Tab move through the header, then each strip top to bottom,
then the buses.

| Control | Keys |
|---|---|
| Faders, gain and send knobs | Up/Down 1 dB (Shift: 0.1 dB), Page Up/Down 6 dB, Home 0 dB |
| HPF / LPF knobs | Up/Down 10 or 500 Hz, Page Up/Down 100 or 2000 Hz, Home off |
| Voice pad | Arrow keys move the puck (Shift: fine), Home resets |
| Plugin row | Enter open/add, Space bypass, Delete remove, Alt+Up/Down move, M menu |
| Processing key | Enter opens settings, Space switches on/off |
| Send key | Enter or Space switches, M or Shift+Enter opens level and pre-fader |
| Window buttons | Enter or Space |
| Name plate | Enter or F2 rename |
| Meter | Enter resets the clip lamp |
| Spectrum | Enter or Space opens the analyser |
| Buttons and pickers | Enter or Space |
| Record, save replay | Ctrl+Shift+R, Ctrl+Shift+S |
| Undo, redo a mix change | Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z) |
| Soundboard pads | 1–8 while the soundboard is shown; M opens a focused pad's menu |

These shortcuts work while OpenMix has focus. For keys that work in any
app, set up [global hotkeys](creator.md#global-hotkeys).
