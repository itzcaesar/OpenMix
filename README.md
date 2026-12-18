<p align="center">
  <a href="https://itzcaesar.github.io/OpenMix/"><img src="website/docs/assets/openmix-banner.svg" width="100%" alt="OpenMix — audio mixer for Windows"></a>
</p>

<p align="center">
  <strong>Give your headphones, stream and calls their own mixes.</strong><br>
  Mix individual apps, process your mic and record separate tracks. Free and open source.
</p>

<p align="center">
  <a href="https://github.com/itzcaesar/OpenMix/releases/latest"><strong>Download for Windows</strong></a> &nbsp; · &nbsp;
  <a href="https://itzcaesar.github.io/OpenMix/">Website</a> &nbsp; · &nbsp;
  <a href="https://itzcaesar.github.io/OpenMix/docs/">User guide</a> &nbsp; · &nbsp;
  <a href="CHANGELOG.md">Changelog</a> &nbsp; · &nbsp;
  <a href="ROADMAP.md">Roadmap</a>
</p>

<p align="center">
  <a href="https://itzcaesar.github.io/OpenMix/#routing">
    <picture>
      <source media="(prefers-color-scheme: light)" srcset="website/docs/assets/openmix-desk-light.png">
      <img src="website/docs/assets/openmix-desk.png" width="760" alt="Mic, music, game and Discord strips routed to headphones, a stream and a call in OpenMix">
    </picture>
  </a>
  <br>
  <sub><a href="https://itzcaesar.github.io/OpenMix/#routing">Try the routing example</a> &nbsp; · &nbsp; <a href="website/docs/assets/openmix-desk.png">Dark desk</a> &nbsp; · &nbsp; <a href="website/docs/assets/openmix-desk-light.png">Light desk</a></sub>
</p>

## Install

Choose a package from the **[latest release](https://github.com/itzcaesar/OpenMix/releases/latest)** for 64-bit Windows 10 (2004 or later) or Windows 11.

| Package | How to use it |
| --- | --- |
| **Windows installer** | Run the setup executable. Select the optional ASIO bridge if you use a DAW. |
| [Portable ZIP](https://github.com/itzcaesar/OpenMix/releases/latest/download/OpenMix-windows-x64.zip) | Extract the whole folder and launch `OpenMix.exe`. |
| [Stream Deck plugin](https://github.com/itzcaesar/OpenMix/releases/latest/download/OpenMix.streamDeckPlugin) | Open the file with the Stream Deck app to control OpenMix from your hardware. |

Windows may warn about the unsigned build. [Check the SHA-256 checksum](https://itzcaesar.github.io/OpenMix/docs/getting-started/#install) before opening your download.

## Your first mix

Want to hear your game and music while Discord gets only your mic?

1. Click **Choose audio device** at the bottom right (or **Setup → Audio device**) and select your output. Select your mic on **Input 1**.
2. On **Input 2**, choose **Mix Windows apps → Add app**. Add your game and music player, then set their volumes independently.
3. Set **A1** to your headphones. Set **B1** to a virtual cable's playback device, such as **CABLE Input** from [VB-CABLE](https://vb-audio.com/Cable/).
4. Choose the cable's recording device, **CABLE Output**, as the microphone in Discord. Set the strip **Sends** as shown below.

| Strip | A1 · Headphones | B1 · Discord microphone |
| --- | :---: | :---: |
| Microphone | Optional monitoring | **On** |
| Game and music | **On** | Off |
| Discord return | **On** | Off |

If you capture Discord on another strip, leave its B1 send off to avoid echo. See [setup examples](https://itzcaesar.github.io/OpenMix/docs/setups/) for OBS, multiple cables and latency advice.

## Features

| Guide | What you can do |
| --- | --- |
| [**Mix and route**](https://itzcaesar.github.io/OpenMix/docs/buses/) | Use up to eight regular strips, a dedicated virtual cable strip and eight buses. Group apps, set per-app volume and mute, and protect a destination with **Never send to**. |
| [**Process your mic**](https://itzcaesar.github.io/OpenMix/docs/strips/) | Reduce noise with RNNoise or DeepFilterNet. Apply echo cancellation, dynamic EQ, compression, de-essing, saturation and limiting. |
| [**Host effects**](https://itzcaesar.github.io/OpenMix/docs/plugins/) | Use built-in pitch correction and voice effects or load VST3 plugins on strips and buses. Save presets and choose optional worker isolation. |
| [**Record and replay**](https://itzcaesar.github.io/OpenMix/docs/creator/) | Capture a mix or isolated tracks, drop markers with <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>M</kbd>, save replays and trigger soundboard pads. |
| [**Customize the desk**](https://itzcaesar.github.io/OpenMix/docs/interface/) | Fold strips, hide individual processors and recall scenes. Use <kbd>Ctrl</kbd> + <kbd>K</kbd> to find an action. |
| [**Control remotely**](https://itzcaesar.github.io/OpenMix/docs/remote/) | Adjust levels from your phone, bind Stream Deck buttons and dials, or automate through the WebSocket API. |
| [**Diagnose dropouts**](https://itzcaesar.github.io/OpenMix/docs/troubleshooting/) | Click the CPU meter to trace a silent strip, inspect timing and dropouts, restart one app capture or copy diagnostics. |

[Complete guide](https://itzcaesar.github.io/OpenMix/docs/) · [Known limits](https://itzcaesar.github.io/OpenMix/docs/troubleshooting/) · [Changelog](https://itzcaesar.github.io/OpenMix/docs/changelog/)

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

<details>
<summary><strong>Repository layout and release workflow</strong></summary>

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
the version number instead of `-Next`. Review the website summary, push to
`main` and wait for CI. Tag the tested commit with `v` followed by the
version in `CMakeLists.txt` and push that tag.

**Changelogs are automatic.** Give each commit a short title and describe
the user-visible change in the first paragraph. Separate additional points
with blank lines or bullets. A title alone also works.

The newest mixer change supplies the linked headline and introduction.
Other changes appear as linked bullets grouped by area, with separate
sections for testing, documentation and release tools. Each stable tag covers
non-merge commits since the last published entry in `CHANGELOG.md`.
The generator skips attribution trailers and its own commits.

After the tests and release upload succeed, GitHub Actions commits both
changelogs to `main` and starts the Docs deployment. Pull the new commit
before your next push. The release tag stays on the tested code. The
**Build** workflow also has a **Test changelog generation** option for
running the release notes tests without building or publishing the app.

**Docs screenshots.** `.\build\OpenMix_artefacts\Release\OpenMix.exe --doc-shots website\docs\assets`
renders the website's screenshots from a staged desk with real audio running. It opens no window
or audio device and leaves your settings alone.

</details>

## License

[GNU AGPLv3](LICENSE). Built on JUCE (AGPLv3 option), with RNNoise v0.1.1
(BSD-3-Clause, `Source/third_party/rnnoise/COPYING`), DeepFilterNet `libDF` v0.5.6 (MIT or
Apache-2.0, `external/DeepFilterNet/`), and embedded Inter and JetBrains Mono fonts
(SIL Open Font License 1.1, `resources/fonts/`). DeepFilterNet model weights are downloaded
separately and are not included in releases.
