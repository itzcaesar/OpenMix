# Changelog

All notable changes to OpenMix will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [0.1.74] - 2026-12-18

### Changed
- **Release numbering.** The app, installer and GitHub tag now use v0.1.74. Earlier releases are listed in publication order from v0.1.0 through v0.1.73. Archived builds keep the version originally embedded in their binaries.
- **Updating.** The transition build listed as v0.1.73 can install this release through **Settings > Updates & About**. If an older build reports that it is up to date, install the latest setup package or portable ZIP once. Future updates will appear in the app.

## [0.1.73] - 2026-12-18

### Changed
- **Updater transition.** This build recognizes v0.1.74 and later releases and prevents rollbacks to older builds.

## [0.1.72] - 2026-12-18

### Fixed
- **Virtual microphone dropouts.** When a virtual cable and the mixer use the same block duration, OpenMix keeps playing available samples through a short read. It smooths any missing audio and resumes without waiting for another full buffer. A gap no longer increases the target delay on these outputs.
- **Cable timing.** OpenMix checks for consistent clock drift before adjusting the cable rate after a burst of callbacks. The dropout log reports how many frames were missing at the start of a gap.

## [0.1.71] - 2026-12-17

### Fixed
- **Edge and other Windows app audio.** OpenMix keeps late audio in order, distinguishes a missing packet from silence and starts playback again as soon as one usable block returns. Short fades soften gaps and Windows stream breaks. A delayed batch no longer inflates the usual buffer target.
- **Single and grouped app strips.** A single app plays directly into the strip even if a callback exceeds the temporary mixing buffer. Extra apps mix in smaller pieces as needed. Opening a browser tab without an audio session no longer triggers another Windows routing change during routine checks.
- **Dropout diagnostics.** The log now separates Windows capture discontinuities from mixer underruns and reports when the main device counter is unavailable.

## [0.1.70] - 2026-12-17

### Fixed
- **Clicks during browser and app playback.** OpenMix now gives late Windows audio packets more time to arrive before inserting silence. If capture nearly runs dry, it gradually builds a small reserve on that input. Steady playback keeps its usual low-latency target.
- **Short audio gaps.** OpenMix plays the remaining samples and fades briefly into silence if a packet is missing. When a late batch catches up, playback can resume without waiting for another full block. The dropout log now includes input buffer timing and packet sizes.

## [0.1.69] - 2026-12-17

### Fixed
- **APP 2X now checks Windows playback.** Sending a captured app to A1 alone no longer triggers a warning. OpenMix checks for active, unmuted Windows sessions from the app and OpenMix on the same device, then checks whether the strip feeds that device. A separate B1 microphone output can stay connected.
- Hover over the input to see the app, bus and device involved. **Mix Windows apps** identifies the affected app in a group. The check runs in the background and leaves your routing unchanged.

## [0.1.68] - 2026-12-17

### Added
- **Mix several Windows apps on one strip.** Click the source, choose **Mix Windows apps**, then **Add app**. Adjust each app's volume and mute before the shared strip effects, fader and sends. Sessions remember the apps and their levels. Scenes and Undo adjust matching apps without changing the sources.
- **Independent capture and reconnect.** The mixer combines apps in the current audio block. Each app keeps its own capture buffer, including while muted. Closing one app leaves the others playing. Audio Health reports each connected app separately.

## [0.1.67] - 2026-12-17

### Added
- **Right-click a processing button to hide it.** Choose **Hide on this strip** or **Hide on every strip**. Bus EQ, compressor and Voice pad buttons have the same options for buses. Left-click still opens settings. Hiding a button leaves the sound unchanged.

### Fixed
- **Undo** after hiding a control or section restores only what that action hid. Other layout changes and previously hidden controls stay in place.

## [0.1.66] - 2026-12-17

### Added
- **Show or hide individual built-in controls.** Open **View > Built-in controls** to choose what appears on all input strips and all output buses independently. Keep only the filters, effect buttons, limiter, loudness controls and Voice pad button you use. Hidden processors keep their settings and continue running.
- **Per-channel layouts.** Right-click **Processing** or use **Show on this strip** or **Show on this bus** in the three-dot menu. The remaining buttons fill the available space. Sessions and desk layouts remember the choices, and the phone remote follows them.

### Fixed
- Expanding all sections on a bus now preserves the controls and sections you hid.

## [0.1.65] - 2026-12-16

### Added
- **Recording markers.** Press **Ctrl+Shift+M** during a take, or type a label in the Recorder and press Enter. The phone remote, global hotkeys and Stream Deck can also add markers. OpenMix saves point labels in `Markers.txt` beside the audio, with a separate timeline for each WAV part.
- **Adaptive buffer recommendations.** Click the CPU meter to see when a larger buffer could prevent dropouts or a smaller one could reduce latency. OpenMix offers sizes supported by your device. You choose when to apply a change, and the button is disabled during recording.
- **Acoustic echo cancellation.** On a mono microphone strip, choose the hardware bus playing through your speakers. OpenMix estimates playback delay and reduces the sound picked up by the mic. Cancellation pauses if the mic feeds that bus directly or through another bus.
- **Analog Saturation.** Add the new built-in insert to any strip or bus. Choose Tube, Tape or Console, then adjust Drive, Tone, Mix and Output.

## [0.1.64] - 2026-12-16

### Added
- **Audio health.** Click the CPU meter or choose **Setup > Audio health**. Watch 90 seconds of mixer load, peaks and dropouts while you adjust the desk. Check the device's reported latency, late blocks, buffer sizes and clock correction for each connected input and output. The dashboard suggests what to check next.
- **Routing protection.** Choose **Never send to** in a strip's menu or right-click a strip send in the routing matrix. A protected destination stays off across scene changes, mix-minus, presets, solo, talkback and phone commands. A send marked **HELD** would reach that destination through another bus. It can resume when that path is removed. The direct send stays off when you unlock it.

## [0.1.63] - 2026-12-15

### Fixed
- **Exclusive Windows audio** (`MixerEngine`, `DeviceOutputSink`). Some devices accept a small buffer but deliver too few frames to keep up. If the main output or a device bus stays slow at startup, OpenMix retries the device's default buffer and tells you what changed. It waits until recording stops before switching.
- **Stalled playback** (`MainComponent`, `MixerEngine`). OpenMix now detects when Windows reports playback but the main device stops sending audio callbacks. With **Auto restart audio engine** enabled, OpenMix reopens the device. With it off, a warning shows how to restart audio with **Ctrl+R**.
- **App capture** (`ClockBridge`). Pausing an app could register false dropouts and increase the delay when playback resumed. OpenMix now drains the last partial block and ignores timer-generated silence when estimating clock drift.

### Changed
- **Small mixer buffers** (`ClockBridge`). When a small buffer feeds a much larger output, OpenMix queues more audio at startup and checks how close the buffer came to running dry before reducing it. With 64-frame writes and 480-frame reads, this adds about 2 ms of steady buffering. If you still hear crackles at 64 frames, try 128.

### Added
- **Audio diagnostics** (`OpenMixPerformance`). The optional device probe measures callback timing, missing ASIO blocks and output recovery using a private mixer profile. See [Validation](https://github.com/itzcaesar/OpenMix/blob/v0.1.63/docs/VALIDATION.md) for the commands.

## [0.1.62] - 2026-12-14

### Fixed
- **OpenMix ASIO timing** (`OpenMixAsioDriver`). Some DAWs received the same timestamp for several 64-frame buffers. At 128 and 256 frames, Windows could stretch a short wait to 15.6 ms and deliver buffers in bursts. The driver now uses a high-resolution clock and discards excess queued audio when a DAW reconnects. Two strips can share a DAW return, and OpenMix reports when the DAW and mixer sample rates differ.
- **Monitoring and recording** (`MixerEngine`, `Recorder`). DMCA Safe music and browser previews stay out of downstream bus feeds, ASIO sends, bus recordings and bus replays. The separate local **Mix** file still includes music. Recording now reports dropped frames per track and stops when the drive is full.
- **Replay and session recovery** (`ReplayBuffer`, `Session`). Same-named stems keep their own audio across exports. OpenMix reports partial saves, validates pending session data before restoring it and keeps recoverable files.
- **Plugin bypass** (`PluginChain`, `PluginSandbox`). Changing the wet/dry mix or bypassing a plugin with latency keeps the dry signal aligned in both plugin hosts.
- **Phone and Stream Deck**. Reconnecting after entering a PIN no longer leaves an extra retry running. Soundboard holds release on the correct page, rapid dial turns build on each other and the phone confirms whether a replay actually saved.

### Changed
- **Small buffers** (`MixerEngine`). At 64 frames or fewer, EQ, gate and compressor jobs can run on the audio thread without waking extra workers. Occasional deadline misses are still possible at 64 frames. Try 128 frames if you hear crackles.
- **Desk and large libraries**. The desk shows clearer mute, solo and output states. Narrow folded buses keep both EQ and Comp readable. Playlist lookup and autosave do less work on the UI thread, and the remote reuses unchanged track lists.

### Added
- **Release checks**. Automated checks cover the ASIO clock at 44.1 and 48 kHz, recording and replay recovery, both desk themes and remote controls. `SHA256SUMS.txt` now includes the Stream Deck plugin alongside the installer and portable ZIP.

## [0.1.61] - 2026-12-14

### Added
- **OpenMix offers exclusive mode itself (`MainComponent::offerExclusiveOutput`):** when the main device is ASIO (or exclusive WASAPI) and a bus plays on a real Windows output in shared mode, OpenMix asks once whether to play that bus in step using exclusive mode, so nobody has to know the option is in the output menu. **Use exclusive mode** turns it on; **Not now** isn't asked again for that device. Virtual cables are never offered.

## [0.1.60] - 2026-12-14

### Added
- **Exclusive mode for device buses (`DeviceOutputSink`, bus output menu):** a bus on a second Windows output can open it in WASAPI exclusive mode, like VoiceMeeter's WDM driver: past Windows' mixer and the device's sound effects, at its smallest buffer, with tighter sync headroom. Laptop speakers on A2 no longer lag headphones on an ASIO interface by 40 ms or more. On this test PC the sync buffer to an HDMI output dropped from 40 ms (shared) and 25 ms (low latency) to 18 ms, before Windows' own shared-mode buffering is counted. The choice is saved per bus in the session, the bus shows **EXCLUSIVE** while it holds the device, and it falls back to shared mode (and says so) if Windows refuses. Never used on virtual cables: VB-Cable dropped most of an exclusive stream's audio in testing.

## [0.1.59] - 2026-12-13

### Changed
- **DeepFilterNet low-latency model (`Denoiser`, NR panel):** DeepFilterNet now delays the voice 20 ms less: 33 ms at 48 kHz with 128-sample buffers, 40 ms with larger ones (was 53 and 60 ms). **Download** gets the official low-latency model (`DeepFilterNet3_ll_onnx.tar.gz`), **Install...** takes it or the standard one, and OpenMix uses the low-latency one whenever it's in the Models folder, switching over on the fly when it's installed. The standard model from earlier versions keeps working until then. A smaller delay makes an echo much less noticeable when the voice reaches a call by two routes (for example Discord set to the raw mic while a game uses OpenMix's output); Troubleshooting now explains that case.
- **Tests**: a new real-time test plays voice through DeepFilterNet at 48 kHz (128 and 480-sample buffers) and 44.1 kHz and checks the cleaned and untouched voice come out at the same delay, so the Amount blend can never sound doubled. It runs where `df.dll` and a model are installed and skips otherwise.

### Added
- **Docs screenshots (`DocShots`):** `OpenMix.exe --doc-shots <folder>` stages a desk (a mic on an ASIO interface, Spotify, a game and Discord into Phones, Stream and Call buses), runs real audio through the engine for a few seconds, and saves the website's screenshots: the desk in both themes, the command palette, the compressor, EQ and noise removal panels, the soundboard and Settings. It opens no window, audio device, session or remote server and leaves your settings untouched. The wiki and home page now use these.

## [0.1.58] - 2026-12-13

### Added
- **Stream Deck plugin** (`streamdeck/`, `OpenMix.streamDeckPlugin` on each release): Mute, Fader (keys and Stream Deck + dials), Scene, Soundboard pad, Record, Save replay and Remote command actions over the WebSocket remote. Keys show channel, scene and pad names and light from OpenMix's state; a settings panel lists the desk's channels, scenes and pads.
- **Command Palette is back** (`Ctrl+K`, View menu): type to find a scene, track, pad, strip or action, arrows pick and Enter runs it.

### Fixed
- **ASIO interface inputs never opened** (`MixerEngine::pairInputWithOutput`): Audio settings left the ASIO input name empty, so JUCE opened none of the interface's inputs, and the Input channels buttons there did nothing. Strips had to use a Windows input device instead, with more latency. ASIO setups saved by earlier versions get their inputs back on the next start. The strip source menu now names the main device (for example **Main device: Focusrite USB ASIO**), so the inputs are easy to find.
- **Command Palette crash on open** (`CommandPalette`): its result list handed JUCE's list box a model that wasn't built yet, so opening the palette could crash. Running an item now also waits for the key or click to finish before the palette closes.
- **Remote page and docs** no longer mention the removed OSC and MIDI remote: the phone page points to Settings, Remote & Integrations, and the bus EQ and compressor paths in the remote guide read `bus/<bus>/fx/eq` and `/fx/comp`, as the app expects.

### Changed
- **Code layout**: `MainComponent.cpp` (5,100 lines) is split by area into `MainComponent*.cpp`, `ConsoleContent.cpp` and `WindowWidgets.cpp`, with shared helpers in `MainComponentHelpers.h`. No behaviour change.
- **Tests**: two Media Player tests wait longer for their background threads (track analysis up to 5 s, replay after the end up to 3 s), so they no longer fail on a busy PC.

## [0.1.57] - 2026-12-13

Includes everything listed under 0.1.57-unreleased, whose installer was never published because its release build failed.

### Changed
- **Tests run offline**: the app tests switch the stream helper's network off, so they no longer download yt-dlp or look up YouTube links, and a slow connection can't fail a release build (`StreamResolver::setOffline`).

### Fixed
- **Crash when a media player closed during a link lookup**: the yt-dlp download, the audio cache download and the yt-dlp process now stop as soon as the player shuts down, instead of the player force-stopping its background thread after 2 seconds (`StreamResolver`).

## [0.1.57-unreleased] - 2026-12-12

### Added
- **Media player icons**: shuffle, previous, next and repeat are drawn icons instead of "Shuf", "<|", "|>" and "All"; repeat shows a 1 when repeating one track, and each has a tooltip (`MediaPlayerPanel`, `OpenMixLookAndFeel`).
- **Toolbar tooltips** in the processor editors: Factory, A/B, A>B, undo, redo and Reset, plus the EQ's Low cut, High cut, Analyzer, Character, Auto, Out and range buttons, explain themselves on hover (`ProEqVisual`, `ProSuiteVisual`).
- **Bus IDs in bus headers**: e.g. "B2 · Virtual out", so buses of the same kind can be told apart at the top of the column (`BusView`, `MixerEngine::getBusId`).
- **UI snapshot** renders the Gate, De-esser, Ducking, Reverb and Limiter editors too (`editors-*.png`).
- **Tests** for the icon browser's arrow keys and search, and for double-clicking a name plate's icon versus its name.

### Changed
- **Plain-words tooltips and Simple-mode help** for every processor graph, without spec lists or jargon; the reverb's HPF pill is now **LOW CUT**.
- **EQ hint** shows only when the graph has no bands.
- **Noise removal editor**: the Suppression control sits in the toolbar's empty left side, giving the graph more room (`ProSuiteVisual`).
- **Loudness box** on buses reads "Off" instead of "Norm off", and short drop-downs use slightly smaller text.

### Fixed
- **Icon browser**: pressing up on the top row (or down on the last) no longer jumps the outline to another column (`Widgets`).

## [0.1.56] - 2026-12-12

### Changed
- **Factory button**: the toolbar button with the built-in presets in the processor editors now reads "Factory", so it no longer shares a name with the header's **Presets** button for your saved presets (`ProEqVisual`, `ProSuiteVisual`).
- **Plain-words help in the processor editors**: the help lines under the Gate, EQ, Compressor, De-esser, Ducking, Reverb and Limiter graphs now say what to drag and what the controls do, without jargon, and fit on one line (`ProcessorPanel`).

## [0.1.55] - 2026-12-12

### Added
- **Double-click a name plate's icon** to open the icon browser; double-clicking the rest of the plate still renames (`TapeLabel`).
- **Clickable Colour and Icon rows**: in the strip and bus right-click menus, the Colour row shows the current colour and the Icon row the current icon. Clicking or double-clicking a row opens the colour wheel or the icon browser; hovering still opens the list (`StripView`, `BusView`).

### Changed
- **Icon submenu is back** in the right-click menu, listing every icon with the current one ticked, plus **Browse...** at the top.
- **Colour wheel and icon browser** ignore clicks for a moment after opening, so the second click of a double-click doesn't close them (`Widgets`).

## [0.1.54] - 2026-12-12

### Added
- **Arrow keys in the icon browser**: while typing in the search box, the arrow keys move an outline around the grid and Enter picks the outlined icon, which starts on the current one (`Widgets`).

### Changed
- **Plugins empty state**: with no plugins found, the scan status reads "No VST3 plugins found yet…" with an amber dot instead of a green "0 plugins ready" (`SettingsPanel`).
- **One primary button per Settings card**: Export Rig, Import Rig and Add folder… are now neutral buttons, leaving amber for each card's main action (`SettingsPanel`).
- **UI snapshot**: renders all six Settings tabs.

### Fixed
- **Light-theme folder tags**: the MISSING, DEFAULT and CUSTOM tags on plugin folders use darker text so they read on the pale background (`SettingsPanel`).

## [0.1.53] - 2026-12-12

### Added

- **Icon Browser (`IconBrowserComponent`, `StripView`, `BusView`):** "Icon: <name>..." in a strip's
  or bus's menu opens a grid of every name-plate icon beside the name plate, with a search box.
  Hover names an icon, a click picks it, Enter picks the first match, Esc closes it. On strips the
  pick also goes to the other selected strips. It replaces the 36-item Icon submenu.
- **UI Snapshot (`Main`):** the panels sheet includes the icon browser.

## [0.1.52] - 2026-12-12

### Changed

- **Disconnect Note (`MainComponent`):** the note beside the red Disconnected badge says what to do
  ("Reconnects when it's back, or click the red badge to restart.") instead of repeating the
  badge, and fits the status bar.
- **Low-latency Option (`SettingsPanel`):** reads "Low-latency mode for extra devices and app
  capture" with a plain-words description, without the WASAPI and ClockBridge jargon.
- **Configure Hotkeys (`SettingsPanel`):** a plain button like Routing Matrix beside it; amber stays
  on main actions.
- **UI Snapshot (`Main`):** also renders the status bar and the Console & UI and Audio & Recording
  Settings tabs (`chrome-dark.png`, `chrome-light.png`).

## [0.1.51] - 2026-12-12

### Changed

- **Section Lamps (`Theme::drawCollapsibleLegend`):** open sections no longer show the amber lamp
  before their name; their lit keys already show what is engaged. A folded section still shows a
  dot at the right when something inside is on.
- **Source Chip Names (`ChipButton`):** long device and app names squeeze slightly before they are
  cut short, so more of the name shows.
- **Fader Scale (`FaderSection`):** the bottom mark reads "-∞" instead of "inf".

## [0.1.50] - 2026-12-12

### Changed

- **Input Name Lamp (`StripView`):** the amber dot before a strip's input name no longer lights
  for gain, HPF, LPF, polarity or mono; those controls show their own state.

### Removed

- **Command Palette (`CommandPalette`, `MainComponent`):** opening it could crash OpenMix, so it is
  gone, along with `Ctrl+K` and its View menu item.

## [0.1.49] - 2026-12-12

### Added

- **Disconnected Device Badge (`StatusBar`, `MainComponent`):** when a device a strip or bus
  uses drops out (unplugged, moved, stalled), or the main audio device is lost, a red
  "Disconnected: <name>" badge appears in the status bar with a short note. Clicking it restarts
  the audio engine.
- **Renamed Device Reconnect (`MixerEngine::maintainSources`, `omx::findRenamedEndpoint`):** a mic
  moved to another USB port often comes back as "Microphone (2- USB Audio)". OpenMix now
  reconnects a strip to it when it is the only device that matches apart from that number; with
  two identical devices it doesn't guess.
- **Screen Eyedropper (`ColourPickerPopupComponent`):** the custom colour picker has a
  "Pick from screen" button. A swatch follows the pointer, a click takes the colour, Esc cancels.
- **More Name-plate Icons (`StripIcons`):** 12 new icons (Bolt, Heart, Flame, Robot, Laptop, Film,
  Sliders, Moon, Sun, Trophy, Smile, Flag), 36 in all.
- **Dropout Badge Toggle (`SettingsPanel`, `AppSettings`):** Settings > Audio can hide the
  dropout (xrun) count in the status bar.
- **Cream Fader Caps Option (`OpenMixLookAndFeel`, `SettingsPanel`):** Settings > Console & UI can
  switch the fader caps to cream.

### Changed

- **Fader Caps (`OpenMixLookAndFeel`):** graphite caps are the default again; cream is the option
  above.
- **Closed App Sources (`StripView`, `ChipButton`):** an app strip whose app is closed shows an
  amber WAIT chip and the app name instead of a red "(not running)" alarm. It still connects by
  itself when the app plays audio. Red stays for real faults.
- **UI Snapshot (`Main`):** also writes `icons.png` with every name-plate icon, and shows a closed
  app source.

### Fixed

- **Hidden Strip Parts Reset (`StripView`, `BusView`, `Session`):** hidden and folded parts (CLIP,
  inserts, sends and the rest) and strip width were kept only in the app settings file and could
  come back after a restart. They are now saved with each strip and bus in the session, so rig
  bundles, session history and copy/paste carry them too. Strip presets still carry only the
  sound.
- **EQ Range Label Overlap (`ProEqVisual`):** the "+12" axis label no longer sits under the range
  pill.

## [0.1.48] - 2026-12-11

### Changed

- **Desk Finish (`Theme`, `OpenMixLookAndFeel`, `LevelMeter`):**
  - Strip, bus and card faceplates get softer 8 px corners, a faint top-to-bottom shade and a
    top highlight.
  - Fader caps are cream with a dark index line, matching the app icon, in both themes; the
    fader well drops its evenly spaced rule lines (the dB scale beside it marks levels).
  - Knob bodies are shaded; the gain knob's arc is neutral white, filters and sends stay green.
  - Unlit meter segments are much dimmer, so the level reads first.
  - An open section with something engaged inside shows a small amber lamp before its name.
- **Soundboard Pads (`SoundboardPanel`):** empty pads are dashed outlines with faint "+ Load"
  text, so loaded pads stand out.
- **Noise Removal Panel (`ProcessorPanel`):** the model row gets a "Model" label and shares one
  grid with the Clean-up row; the panel is taller so its help text stays readable.
- **UI Snapshot (`Main`):** `OpenMix.exe --ui-snapshot <folder>` renders sample strips, buses,
  the sidebar tabs and processor popups offscreen in both themes, for checking the look without
  an audio device.

### Fixed

- **Light Theme Graph Windows (`ProSuiteVisual`, `ProEqVisual`, simple processor visuals):** the
  always-dark graph windows drew with light-theme colours, so readouts such as STYLE, THRESH,
  VOICE and LAT were dark on dark and the level history and GR meter showed as grey boxes. They
  now draw with the dark palette in both themes.
- **Light Theme Lit Keys (`ProSuiteVisual`, `ProEqVisual`):** Auto Gain, [A] / B, HPF and other
  lit popup keys used amber text on pale amber; they now use dark text on a stronger amber.
- **Shrunken Help Text (`PanelBase`):** long panel help wraps to up to five lines instead of
  shrinking to an unreadable size.

## [0.1.47] - 2026-12-11

### Added

- **Voice Clean-up (`VoiceCleanup`, `ChannelStrip`, `ProcessorPanel`, `Session`):**
  - New Clean-up row in the Noise removal panel with independent **Breaths**, **Plosives** and
    **Clicks** switches, a **Breath cut** knob (`-24`..`0 dB`, default `-12 dB`) and a reduction meter.
  - Plosives duck only the band below ~150 Hz (up to `-18 dB`) during "p"/"b" pops; Breaths turn
    down quiet, airy sounds lasting over 120 ms; Clicks dip the band above 3 kHz for ~1.5 ms on
    bursts shorter than 1 ms (about 2 ms lookahead, shown in the strip's LATENCY breakdown).
  - The strip's NR key lights when noise removal or any Clean-up stage is on; settings are saved
    in sessions, presets and templates.
- **Factory Voice Presets (`FactoryPresets`, `StripView`):** seven built-in starting points
  (Podcast, Deep Radio, Bright Streamer, Calls (Discord / Zoom), Gaming Headset Mic, Singing,
  Clean) under the strip menu. They set built-in processing only (fader, sends, ducking, VoicePad
  and inserts are kept), with Undo in the toast.
- **Strip Level History (`StripHistoryPanel`):** "Level history..." in the strip menu shows the
  last 10 seconds of input and output peaks, compressor gain reduction and gate open/closed state,
  using its own telemetry so the processor panel meters are unaffected.
- **Update Checksums (`UpdateChecker`, CI):** tag builds publish `SHA256SUMS.txt`; the in-app
  updater refuses any package without a matching SHA-256 and deletes mismatched downloads.

### Changed

- **VoicePad Space Mode (`VoicePad`):** distance now follows an inverse-distance law (`-12 dB`
  direct at the top of the pad) and adds a small-room reverb tail whose share grows with distance.
- **Settings Remote Cards (`SettingsPanel`):** the OBS WebSocket and Windows Media Keys cards each
  open with a short explanation of what they do.

### Fixed

- **Empty Settings Cards (`SettingsPanel`):** the OBS WebSocket and Media Keys cards were drawn on
  every settings tab with no controls; they now appear only on the Remote tab.
- **Flaky Updater Test (`AppTests`):** the detached PowerShell probe now waits up to 30 s for its
  output, fixing intermittent CI failures on slow runners.

## [0.1.46] - 2026-12-10

### Changed

- **Media Player Queue & Library Safety (`MediaPlayerPanel`):**
  - Dragging an upcoming playlist row on the Queue tab now enqueues it at the drop position, and
    `Delete` on the Queue tab only removes real queue entries.
  - `Delete` on library views (All / Favorites / Videos, or `Shift+Delete`) now asks for
    confirmation before removing tracks from the library.
  - Playlist removals (key, single and multi-select menu) now map filtered rows to the correct
    playlist index, so removing a track under a search filter removes the right row.
  - Panel refresh is capped at 200 ms and playlist/duck menus rebuild only when their labels change.
- **Lighter Track Snapshots (`MediaPlayer`):** split `Track` into `TrackInfo` plus waveform peaks;
  playlist and Up Next listings no longer copy peak data.

### Fixed

- **Crossfade & Up Next (`MediaPlayer`):**
  - The next track is preloaded without consuming the queue; the queue item is only removed when
    the crossfade commits. Uncached streams open on a background job instead of stalling the decoder.
  - A late-opening incoming deck now fades in from silence instead of jumping in mid-fade.
  - Fixed a dangling reference when skipping unplayable queued tracks, and the queue is cleared
    when only unplayable entries remain.
  - Ring-buffer flushes no longer race the audio thread's read cursor.
- **Live Speed/Pitch Re-render (`MediaPlayer`):** edits while playing re-time the buffered audio,
  throttled to once per 120 ms so slider drags no longer pin a CPU core; fades, gain and normalize
  no longer force a re-decode.
- **Media Decoding (`MediaDecode`):** channel count is re-read per block (no over-read on format
  change), video geometry is re-read on `MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED`, and embedded
  artwork only accepts `VT_STREAM` properties.
- **Stream Cache (`StreamResolver`):** dropped `--no-part` so partial yt-dlp downloads never sit
  under the final cache name, and direct downloads shorter than the reported length are rejected.
- **Web Playlist Expansion & Video Fetch (`MediaPlayer`):** expanding a web playlist only switches
  the active playlist when it is the playing or pending track, and the detached video-fetch thread
  checks a locked alive token before touching the library.
- **Multitrack Stem Drift (`Recorder`):** the once-per-second disk maintenance no longer holds the
  recorder lock, which made the audio thread drop whole blocks from one stem but not the others.
- **Replay Buffer Race (`Recorder`):** `ReplayBuffer::configure()` now waits for in-flight audio
  writes before rebuilding a ring slot, fixing possible memory corruption on quick reconfigures.
- **OBS Scene Switch Stall (`ObsClient`):** the socket wait under `txLock` dropped from 250 ms to
  20 ms, so scene switches no longer freeze the UI for up to a quarter second.

## [0.1.45] - 2026-12-09

### Added

- **Adjustable Preview Quality & Resizable Small Preview Window (`MediaPlayer`, `MediaDecode`, `StreamResolver`, `MediaPlayerPanel`, `Session`):**
  - Added `PreviewQuality` (`Auto`, `360p`, `480p`, `720p`, `Full`) selector on both the sidebar
    preview stage and the Cinema window (plus right-click preview context menu), controlling live
    decode resolution, `StreamResolver::downloadVideoToCache()` quality caps (with optional
    `ffmpeg` MP4 merge when installed), 2x2 averaged downsampling, and `highResamplingQuality`.
  - Added a draggable bottom-edge resize handle (`UpDownResizeCursor`, double-click to reset) and
    size presets (`Auto`, `90 px`, `150 px`, `220 px`, `300 px`) for the embedded small preview
    window, lowered `CinemaWindow` minimum size to `240x170`, and persisted both settings in
    `Session` XML.

### Fixed

- **Hot Cue Right-Click Clear (`MediaPlayerPanel`):**
  - Suppressed the trailing JUCE `TextButton::onClick()` release event after right-clicking
    `C1`–`C4` so clearing a hot cue no longer immediately re-saves the current timestamp on mouse-up.

## [0.1.44] - 2026-12-08

### Fixed

- **Audio Seek Hang, Progressive YouTube Video & Fast Resolve (`MediaDecode`, `StreamResolver`, `MediaPlayer`):**
  - Added a single-seek guard in `readSamples()` so `.m4a`/AAC keyframe jumps earlier than the target
    timestamp advance forward smoothly instead of stalling `DecodeThread` in an infinite seek loop.
  - Verified video sample decodability inside `inspectMediaFile()`, purged legacy unplayable
    `ftypdash` `_vid.mp4` cache files, and resolved YouTube URLs with progressive muxed H.264+AAC
    MP4 preference + direct HTTP cache downloads (`downloadDirectToCache()`) in a single resolve pass.
  - Fixed `play()` natural-EOF rewind/reload (including with active crossfade), `pause()` clearing
    pending stream resolve waits, and unanalysed track duration fallback inside `loadDeck()`.
- **Media Player Panel UI & Transport Sync (`MediaPlayerPanel`):**
  - Switched `Play`/`Pause`, `Fav` (renamed from `*`), and Hot Cue (`C1`–`C4`) buttons to `key`
    lamps with explicit state sync (`setClickingTogglesState(false)`), added a `Hot cues` legend beside
    `C1`–`C4`, balanced the transport row, and hid `Trim` when no editable local track is loaded.
  - Expanded stage fallback artwork cleanly above the live spectrum strip, compacted empty stage height
    so playlists get more room, added section dividers, and replaced duplicated empty drop hints.

## [0.1.43] - 2026-12-08

### Fixed

- **Faster Media Player Startup & Stream Playback (`MediaPlayer`, `StreamResolver`, `MediaPlayerPanel`):**
  - Stopped bulk-queuing every saved playlist URL on app startup (`restoreState`), preventing
    hundreds of sequential background `yt-dlp` downloads from stalling Media Player responsiveness.
  - Started stream audio playback immediately once cached audio is ready instead of blocking behind
    cover artwork downloads, 120-bucket waveform scans, and BPM analysis (which now run in the
    background and persist to `MediaCache`), plus cached `yt-dlp.exe` path lookup and lightweight
    `getPlaylistCounts()` UI refreshes.
- **Waveform Playhead Corner Clipping (`MediaPlayerPanel`):**
  - Clipped `MiniWaveform::paint()` interior bars, trim markers, section bands, and the `2 px`
    playhead cursor inside the rounded container so `0:00` no longer protrudes as white dots above
    and below the left rounded corners.

## [0.1.42] - 2026-12-08

### Added

- **Multi-Playlist Creation, Cloning & Batch Management (`MediaPlayer`, `MediaPlayerPanel`):**
  - Added **`+ New Playlist...`** directly inside the main playlist selector dropdown alongside track
    counts for all built-in and custom playlists, **`Duplicate current playlist`**, target playlist
    routing inside **`+ URL`**, and **`Add to playlist > + New playlist with this track...`** in
    context menus.
  - Enabled track list multi-selection (`Shift+Click`, `Ctrl+Click`, `Ctrl+A`, multi-row `Delete`)
    with batch queue/favorites/playlist/library actions.
  - Added **Delete current playlist (keep tracks / & its tracks)**, a **`Delete playlist >`**
    submenu accessible from any view (including `All Media`), **Clear All Media...**, and 1-click
    **Clear cached stream media** disk cleanup in the playlist menu.
- **YouTube Video Playback & Gapless Playlist Prefetch (`StreamResolver`, `MediaPlayer`):**
  - Cached non-live webpage VOD tracks locally in `MediaCache/streams` (with background H.264 video
    caching alongside audio) so YouTube tracks decode reliably, seek instantaneously, render video in
    the stage & Cinema window, populate real waveform peaks / Auto-BPM / Auto-LUFS, and background-prefetch
    upcoming tracks ~20 seconds before transition.

### Fixed

- **Media Player `PLAY ON` Bus Buttons:** added missing `makeLamp(..., "key")` styling before
  `setClickingTogglesState(true)` so output routing buttons (`Output`, `Microphone OUT`, etc.) visibly
  highlight amber and toggle reliably on click.
- **Silent URL / Playlist Playback & Auto-Advance Loops (`MediaDecode`, `MediaPlayer`, `Session`):**
  prevented `MediaFoundationReader::readSamples()` from returning `true` with silence after HTTP/seek
  errors, routed natural track auto-advance cleanly through `advanceFromDecoder()`, and preserved
  non-playlist flag on session restore.
- **Remote Track Controls & UI Polish:** hid local Trim/Fade/Clip/Soundboard-slice actions on
  remote stream tracks, fixed live/loading readouts in `MiniNowPlayingBar`, validated non-empty audio
  decodes in `Soundboard::decodeToPad`, fixed About dialog 3-row button sizing & ASCII separators in
  `SettingsPanel`, and replaced UTF-8 em-dash mojibake in `SoundboardBrowser` tooltips.

## [0.1.41] - 2026-12-08

### Added

- **Two New Built-In Studio DSP Inserts (`CreatorEffects`, `BuiltInPlugins`):**
  - **Studio Echo (`openmix://delay`):** stereo and ping-pong delay with ms timing or BPM-synced note
    divisions, HPF/LPF soft feedback saturation, speech-keyed wet ducking, and 5 presets.
  - **Vocal Harmony (`openmix://vocal-harmony`):** dual pitch-shifted harmony voices with scale
    quantization, latency-aligned dry ring, modulated Haas stereo doubler, and 5 presets.
- **Multi-Track Instant Replay Stems & Buffer Health Telemetry (`ReplayBuffer`, `MixerEngine`, `SettingsPanel`):**
  - Option to save `Ctrl+Shift+S` instant replays into timestamped folders containing isolated
    `Mix`, active `Strip`, and `Bus` stems (auto-syncing stems when strips/buses are added, removed,
    or renamed mid-session).
  - Rolling 90-second 1 Hz Buffer Health & Dropout timeline chart plus per-`ClockBridge` latency,
    drift (`ppm`), and `underruns / overruns` counters inside **Settings → Audio & Recording**.
- **Media Player Power Upgrades (`MediaPlayer`, `StreamResolver`, `MediaDecode`, `WindowsMediaKeys`, `MediaPlayerPanel`):**
  - **YouTube, YouTube Music, SoundCloud & Web Playlist Links (`+ URL`):** automatic stream
    extraction (via SHA-256 verified `yt-dlp.exe`), cover artwork loading, playlist expansion, and
    direct `.mp3`/`.m4a`/`.aac`/`.m3u8` HTTP/HTTPS streaming.
  - **Hot Cues (`C1–C4`) & Auto-BPM Detection:** 4 saved Hot Cue points per track with waveform pins
    and session persistence, plus background onset-energy BPM detection cached in `MediaCache`.
  - **Edited Track Bounce (`Export...`):** offline 24-bit WAV/FLAC export applying trim, fades,
    gain/Auto-LUFS, decoupled WSOLA pitch/speed, and sections.
  - **Windows Media Keys & SMTC Overlay:** hardware `VK_MEDIA_*` keys and Windows System Media
    Transport Controls lock-screen/volume flyout metadata toggleable in **Settings → Remote & Integrations**.
- **OBS Studio WebSocket v5 Auto-Sync (`ObsClient`):** SHA-256 authenticated `obs-websocket v5` client
  that automatically enables DMCA-Safe bus muting when OBS goes live (restoring prior state when
  offline), supports optional bidirectional Program scene mirroring, shows a clickable `OBS` chip in
  `StatusBar`, and surfaces close diagnostics (such as incorrect password close code `4009`).
- **Command Palette (`Ctrl+K`) (`CommandPalette`):** keyboard-first fuzzy launcher searching Scenes,
  Media tracks & transport, Soundboard pads, Strip/Bus mutes/solos, and App actions.
- **UI & Menu Polish:** crisp visible separators with section headers across **Mixer**, **View**, and
  **Setup** menus plus **Setup → About OpenMix...** crediting Muhammad Caesar Rifqi (`@itzcaesar`).

## [0.1.40] - 2026-12-07

### Fixed

- **Cinema & Editor Window Chrome + Adaptive `16:9` Video Previews (`MediaPlayerPanel`):**
  switched `CinemaWindow` and `EditorWindow` to OpenMix's themed `26 px` custom title bar and
  dark/light background sync (`setUsingNativeTitleBar(false)`) matching `MainWindow` and floating
  windows; expanded sidebar stage height up to full `16:9` (`280 px` cap leaving room for
  controls and playlist) and kept Cinema (`824 × 578` default stage) and Editor video stages
  supporting up to `16:9` while scaling all video aspect ratios cleanly without distortion.

## [0.1.39] - 2026-12-07

### Added

- **Sidebar Media Player Tab & Pop-Out Cinema (`MediaPlayer`, `MediaPlayerPanel`, `MediaDecode`, `SidebarFrame`):**
  added a tabbed right sidebar switching between **Soundboard** and a full-featured **Media Player**
  (with a persistent `MiniNowPlayingBar` on the Soundboard tab), supporting playlists (`All Media`,
  `Favorites`, `Videos Only`, custom playlists, M3U/M3U8 import & export), manual Up Next queue,
  drag-to-reorder rows, dual-deck DJ crossfade, decoupled WSOLA pitch/speed, Auto-LUFS loudness
  matching, DMCA-Safe virtual B-bus muting, selectable Auto-Duck (`-6/-12/-18/-24 dB`), hardware/software
  Media Foundation video decoding with portrait rotation (`MF_MT_VIDEO_ROTATION`), 5.1/7.1 surround
  downmix, A/V latency sync, pop-out resizable **Cinema** window, non-destructive Trim/Fade/Section/A-B Loop
  editor, metadata rename, track-to-Soundboard drag-and-drop & slicing with auto temp-slice cleanup,
  `.openmix` Rig Bundle media packaging, global hotkeys, and a **Media** tab on the Phone Remote
  (with live artwork & section jump cues).

## [0.1.38] - 2026-12-07

### Fixed

- **Sidebar Soundboard & Narrow-Window Layout (`SoundboardPanel`, `MainComponent`, `SoundboardBrowser`):**
  replaced `getHeight() > getWidth()` layout inference with explicit `SoundboardPanel::setSidebarMode(true)`
  so widening the sidebar past ~`400 px` no longer flips the embedded soundboard into horizontal bar
  mode or collapses its 8 pad buttons and bus send labels; added responsive sidebar width clamping and
  header stepper hiding when the window narrows; and prevented `pageLabel` truncation in narrow embedded
  browser footers.

## [0.1.37] - 2026-12-07

### Changed

- **Single DeepFilterNet 3 Model (`Denoiser`, NR panel):** removed the separate
  `DeepFilterNet 3 (low latency)` option (`DeepFilterNet3_ll_onnx.tar.gz`) and consolidated
  on the single pinned `DeepFilterNet 3` (`DeepFilterNet3_onnx.tar.gz`) model (`numModels = 2`).
  Legacy sessions or presets saved with `denoiseModel="2"` map cleanly to `DeepFilterNet 3`.

### Fixed

- **DeepFilterNet Double-Voice & Dropouts (`Denoiser`):** eliminated dynamic mid-playback lead
  bumps that jumped sample playback indices backwards by 10 ms and shifted PDC latency mid-speech,
  replaced them with a constant 3-frame worker lead (`deepFilterLeadFrames = 3`) and matching
  default `3 * frameSize` lookahead, gated queue writes during ONNX cold-load to prevent overflow
  and repeated STFT resets, masked initial zeroed STFT fill frames cleanly, added smooth dry/wet
  crossfading, and moved the 64-frame SPSC queues to constructor heap allocation.

## [0.1.36] - 2026-12-06

### Fixed

- **In-App Updater & Settings App-Restart Relaunch:** removed the conflicting `DETACHED_PROCESS`
  flag when spawning `CREATE_NO_WINDOW` PowerShell helper scripts (`UpdateInstaller::launchDetachedScript`),
  which caused `powershell.exe` on Windows 10/11 to exit silently before launching the downloaded
  setup or portable swapper, and unified `MainComponent::restartApp()` onto the same detached
  full-path System32 helper (`buildRestartHelperScript`) instead of pipe-inherited `juce::ChildProcess`.
- **System Tool Paths & Child-Arg Guards:** resolved `cmd.exe` and `regsvr32.exe` from the Windows
  System32 directory via `GetSystemDirectoryW` before elevated `ShellExecuteExW` calls in
  `RemoteServer::allowThroughFirewall()` and ASIO driver registration, guarded child CLI argument
  bounds in `Main.cpp`, and cleared stale installer/script files in `OpenMixUpdate` before downloading.

## [0.1.35] - 2026-12-06

### Changed

- **Scrollbar-Free UI:** hid visible scrollbars across the Soundboard Browser, console desk,
  sidebar, Settings, Update modal, Hotkeys, and Insert rack while preserving full mouse-wheel and
  keyboard scrolling.
- **Instant Soundboard Playback:** kept soundboard bus sends ready at unity gain so triggered pads
  play immediately from sample 0 without a 20 ms fade-in ramp, refined stop-fade retriggering, and
  removed lock contention on pad click.
- **Draggable Sound Editor Sections:** sections in **Edit sound** can now be moved sideways by
  dragging anywhere inside their body or resized via edge grips, with bottom-aligned labels clear of
  the `IN`/`OUT` tabs.
- **Sidebar Browser Footer Layout:** split the embedded Soundboard Browser pagination row and status
  line cleanly so page numbers and track counts never overlap.

### Fixed

- **Wikimedia Commons (HTTP 429) & Openverse CC (HTTP 401):** sent an application `User-Agent` to
  Wikimedia/Openverse APIs, lowered Openverse `page_size` to 20 for anonymous requests, and fixed
  browser error messages to report the active source instead of defaulting to Myinstants.

## [0.1.34] - 2026-12-06

### Added

- **Bus DCA Link Groups:** buses can now be assigned to independent **Bus Group 1–4** DCA groups
  from their context menu so faders and mutes move together, alongside a **Bus Groups** master
  view inside the **Fader groups** dialog (`MixerEngine` + `Session` persistence).
- **Soundboard Editor Sections, Pitch/Speed & Normalize:** separated **Pitch** (`±12 st`) and
  **Speed** (`0.25–2.0x`) controls, **Reverse** playback, **Normalize** (`-0.5 dBFS`), playback
  **Mode** buttons, and up to 16 waveform **Sections** with per-section speed and pitch overrides,
  plus live pad tooltips and effective-length under-text.
- **Per-Pad Bus Routing & Strip Ducking:** soundboard pads can optionally override the global
  **Play on** buses with a custom bus mask and smoothly duck a chosen strip (or all non-talkback
  strips) while playing (`Soundboard` editor, pad menu, and `session.xml`).
- **Sidebar Soundboard Browser & Expanded Sources:** replaced the default sidebar **Scenes** card
  with the embedded **Soundboard Browser** (with a **Pop out** button) and added **Wikimedia
  Commons**, **Openverse CC**, and direct HTML audio link extraction.
- **Macro / Multi-Action Hotkeys:** chain multiple actions (mute/unmute, recall scene, play pad,
  toggle record/dim, Voice Pad snapshots) onto a single global hotkey with a visual **Macro Builder**
  and XML persistence.
- **Rich Markdown Update Modal:** replaced the plain text release notes box with a scrollable
  Markdown viewer supporting headings, task/bullet/numbered lists, blockquotes, code blocks, inline
  formatting, clickable URLs, package size chips, and one-click note copying.

### Changed

- **Phone Remote Soundboard Sync & Context Menus:** Phone Remote pads now display effective
  duration, pad accent colour bars, and active modifier tags (`Loop`, `1.5x`, `+3.0st`, `Rev`),
  and strip/bus/soundboard context menus now have titled section separators for faster scanning.

### Fixed

- **In-App Updater Relaunch:** installer and portable ZIP updates now launch via a detached helper
  script that waits for OpenMix to close, runs setup silently to completion (or retries file swaps),
  and reliably relaunches `OpenMix.exe`.
- **Soundboard Loop Crossfade & Pad 10 Shortcut:** added a 15 ms loop boundary crossfade to
  prevent clicks on looping pads, fixed the 10th pad key hint (`Key 0`), and heap-allocated multi-engine
  test fixtures to stay clear of stack limits.

## [0.1.33] - 2026-12-06

### Added

- **Folded Selectors & Bus EQ/Comp:** folded strips and buses now include the input/output
  selector button, and folded buses also show **EQ** and **Comp** keys.
- **Combined Mix & MP3 Recording:** recording now defaults to all active buses and strips plus a
  single combined **Mix** file alongside the separated stems, with **WAV**, **FLAC**, and **MP3**
  container options.
- **Recorder Sidebar Status & Menu:** the sidebar Recorder section shows the active recording
  setup and opens the Record options menu on right-click.

### Changed

- **Responsive Routing Matrix:** resizing the Routing matrix window now scales its columns and rows
  smoothly to fit.

### Removed

- **Desk Sections & Compact Desk:** removed strip desk-section separators and Compact desk mode,
  along with unused luminance and layout stubs and remaining compiler warnings.

## [0.1.32] - 2026-12-06

### Added

- **Folded Strip Trim & Sends:** folded strips now include **GAIN**, **HPF**, and **LPF** knobs
  with live values, plus **Sends** toggles and level knobs for every active bus.

### Changed

- **Uniform Folded Width:** folded strips (and folded buses) now size uniformly to fit the longest
  active name instead of clipping or shrinking labels.

### Fixed

- **Maximised Border Gap:** maximising the window to the work area now clears JUCE's window border
  so the app fills the screen edge-to-edge without a 1 px gap.
- **Layout Colour Consistency:** desk-layout colour loading now validates strip and bus colours the
  same way session loading does.

## [0.1.31] - 2026-12-06

### Changed

- **Name Plate Text Colour:** strip and bus name plates now use white text on every colour except
  **Tape** and custom **White**, which use black text.

## [0.1.30] - 2026-12-06

### Added

- **10 Pads a Page:** the soundboard has 10 pads on each of its 4 pages, played with keys 1-9 and 0. Pads
  and pad hotkeys from earlier versions stay on the same page and slot. The phone remote shows 10 too.

### Changed

- **Floating Sidebar:** the sidebar is a rounded panel with space around it instead of running to the
  window's edges.

### Fixed

- **Scrollbar Flash:** closing the sidebar no longer flashes a scrollbar under the desk.
- **Gap When Maximised:** a 1 px gap at the screen's edge is gone.
## [0.1.29] - 2026-12-06

### Fixed

- **Pop-ups Not Opening:** with GPU rendering on, the voice pad, EQ, compressor, sends and other pop-ups
  opened hidden behind the desk and swallowed the next click. GPU rendering now covers the whole window.
- **Louder in the Left Ear:** a mono source, such as a VB-Audio cable set to 1 channel, could play on the
  left only. Mono sources are now captured as mono and sent to both sides.
## [0.1.28] - 2026-12-06

### Added

- **Sidebar Sections:** besides the soundboard, the sidebar can show **Scenes** (click to recall, drag to
  reorder, right-click to store, rename or delete), **Recorder** (record, Save replay, the last recordings),
  **Routing** (strips by buses, click a cell to route), **Loudness** (short-term and integrated loudness of a
  bus with its last hour), **Mic check** (record 5 s of a mic and hear it on the monitor bus), **Apps**
  (apps making sound, each with Give it a strip), **Notes** (kept with the session) and **Hotkeys** (lit
  while on). Right-click a section title to pick what shows.
- **Sidebar Layout:** click a section title to collapse it, drag a title to move the section, and drag the
  sidebar's left edge to change its width. All of it is remembered.
- **Ducking Preset:** a strip's menu has **Duck this strip > Under** another strip, with Undo.
- **Per-App Memory:** a strip given an app it had before gets that app's settings back, with Undo.
- **Strip Templates:** save a strip's sound as a template and apply it to another strip, which keeps its
  name, colour and source.
- **Dropout Warning:** crackles show a note with an **Audio settings** button, at most once a minute.
- **Keyboard Mixing:** Left and Right pick a strip, Up and Down move its fader (Shift for 0.1 dB), M and S
  mute and solo.
- **GPU Rendering:** the main window draws with OpenGL for smoother animation. **Setup > GPU rendering**
  turns it off.

### Changed

- **Solid Sidebar:** the sidebar runs from the header to the status bar as part of the window instead of a
  floating card.
- **Play On:** the soundboard's buses are listed one per row, in two columns when there are more than 4.
## [0.1.27] - 2026-12-05

### Added

- **Sidebar:** the soundboard moved from under the desk to a sidebar on the right, laid out as a column
  (page keys, pads in a 2 x 4 grid beside the meter, volume, the buses it plays on, Browse and Stop all).
  The **Sidebar** key in the header, **Ctrl+B** or **View > Sidebar** shows or hides it, and it slides in
  and out. **View > Soundboard** turns the soundboard section on or off. On a window too narrow for the
  desk and the sidebar, the sidebar steps aside until there is room; on a short window it scrolls.

### Changed

- **Hover Routing Colours:** routing highlights are green, so they no longer look like a selection. The
  hovered strip or bus lights up itself, and the columns it is routed to get a dashed outline.
- **Mini and Meters Windows:** use OpenMix's dark title bar like every other window.

### Fixed

- **Wrong Strips Lit Up:** a highlight could stay on after the mouse left a name plate.
- **Folded Desk Header:** + Strip and + Bus shrink to + when there is no room, and the section labels no
  longer run under them.
- **Folded Name Plates:** narrow plates drop the icon so the name shows instead of "...".
- **Input Title Off-Centre:** INPUT n is centred on the strip.

## [0.1.26] - 2026-12-05

### Added

- **See the Routing:** hover a strip's name plate and the buses it feeds light up; hover a bus's name plate
  and the strips feeding it light up.
- **Drag a Strip onto a Bus:** drag a strip by its name plate and drop it on a bus to send it there, or to
  stop sending it there.
- **Drag to Reorder, Animated:** a dragged strip or bus lifts and follows the mouse, and the others slide
  aside. Name plates show a grab hand.
- **Section Menus:** right-click a section header to collapse or hide it, on this strip (or bus) or on every
  one. Sections now slide open and closed.
- **Undo Toast:** hiding a section, removing a strip or routing by drag and drop shows a note with an
  **Undo** button for a few seconds.
- **Value Bubble:** dragging a fader or knob shows its value beside the mouse. Faders stick at 0 dB as you
  pass it.
- **Livelier Desk:** the CLIP lamp flashes when it latches, and keys glow briefly when they switch.
- **Shortcut Sheet:** press **?** (or **View > Shortcuts and gestures**) for every key and mouse gesture.
- **First-Run Tips:** a few tips point out the name plates, section headers and the Fold key the first time
  OpenMix opens. **View > Show the tips again** repeats them.

## [0.1.25] - 2026-12-05

### Added

- **Session History:** autosave also keeps a copy at most every 5 minutes while you change things, the
  newest 20. **Setup > Session history** restores one (OpenMix restarts; your current settings are kept as
  session-backup.xml).
- **Mini Window:** **View > Mini window** opens a small always-on-top window with the meter and mute key of
  each strip. Right-click it to pick the strips or turn always-on-top off. It remembers where it was.
- **Big Meters:** **View > Big meters window** shows tall meters of the buses you pick, with the peak and
  short-term loudness, for a second screen.
- **Loudness History:** each bus's analyser window graphs its short-term loudness over the last hour, with
  the -14 and -23 LUFS targets marked.

### Fixed

- **App Strips Show "Not Running" for a Quiet App:** after a restart, or when a browser closed its audio
  process while idle, an app strip lost the app until it played again. It now attaches to the app's main
  process and picks up its sound when it starts.

## [0.1.24] - 2026-12-05

### Added

- **Fold the Desk:** a **Fold** key in the menu bar (also **View > Fold the desk** and Ctrl+Shift+F) folds
  every strip and bus to its fader, meter, name plate and mute key. Press it again to unfold. Desk
  layouts keep it.
- **Lock a Strip:** from the strip's menu. Its controls are greyed and ignore the mouse, the phone and
  OSC; selected or linked strips and paint-drags skip it. Hotkeys and scenes still change it.
- **Desk Sections:** **Start a desk section here...** in a strip's menu puts a label (Mics, Apps) above the
  strips with a divider before that strip. It moves with the strip; layouts keep it.
- **Spill a Fader Group:** **Mixer > Spill a fader group**, or the **Spill** key in Fader groups, shows only
  that group's strips.
- **Fade per Scene:** each scene can have its own fade time, from Off to 10 s, or use the default.
- **A/B Compare:** an A/B key in each strip's Processing header swaps between two processing setups.
  Right-click it to copy one side onto the other. Both are saved.

### Changed

- **Folding is a desk-wide mode,** replacing the per-strip fold. Buses fold too.
- **The phone greys out a locked strip** and won't move it.

### Fixed

- **Update check fails with HTTP 403:** when GitHub's API limit is hit (60 checks an hour per network,
  shared on VPNs and routers), the check now reads the public releases feed instead.

## [0.1.23] - 2026-12-05

### Changed

- **Folded Strips Keep Their Fader:** a folded strip is now a wider column with its real fader (dB box,
  drag, scroll, keys, typed values) and meter, the CLIP lamp, a name plate and the M key. Click the name
  plate to unfold the strip, or drag it sideways to move the strip.

## [0.1.22] - 2026-12-05

### Added

- **Show on This Bus:** each bus's menu hides its Processing, Inserts, Analyser, Limiter or Loudness
  section, its MON key or its latency readout, and can switch its voice pad off (bypassed and its
  button hidden). Desk layouts keep it.
- **CLIP Lamp Toggle:** **Show on this strip** can hide the input CLIP lamp. It still latches; it is
  just not shown.
- **Strip Width:** each strip's menu sets it Narrow, Normal or Wide. Saved with desk layouts.
- **Copy a Strip's Look:** copies a strip's colour, icon, width, voice pad switch and shown parts to the
  selected strips.
- **Notes:** strips and buses take a note from their menu. It shows as the name plate's tooltip and is
  saved in the session.
- **Scene Recall Filters:** the Scenes menu sets what the current scene recalls: faders and gain,
  mutes and solo, sends and routing, or processing, plugins and voice pad. Undo still puts back everything.

### Changed

- **The Phone Remote Follows the Desk:** a strip's hidden sends or processing, a bus's hidden
  processing, and a voice pad switched off are hidden on the phone too.

## [0.1.21] - 2026-12-05

### Added

- **Show on This Strip:** a submenu in each strip's menu hides the strip's Processing, Inserts or Sends
  section, its Solo and SAFE keys, or its latency readout. A hidden part takes no space, header
  included. It also applies to the other selected strips, and desk layouts keep it.
- **Voice Pad Switch per Strip:** turning the voice pad off in **Show on this strip** hides its button
  and bypasses it on that strip. Saved with the strip, and copied with it.

### Changed

- **Inputs Renumber by Desk Position:** a strip's default name and INPUT header follow its place on the
  desk (Input 1 is the leftmost), so they renumber after a drag or when a strip is added or removed.
  Custom names stay. Hotkeys, OSC and recordings still use each strip's internal number.
- **Expand All Sections Keeps Hidden Parts Hidden.**

## [0.1.20] - 2026-12-05

### Added

- **Fader Groups (DCA):** **Mixer > Fader groups...** has one master fader and mute per link group.
  A group fader moves all its strips on top of their own faders, so their balance is kept and their
  faders stay where they are. Saved in the session.
- **Fold a Strip:** **Fold strip** in the strip menu shrinks it to a narrow column with its name, a
  meter and a mute key. Click the column to unfold it, or drag it sideways to move it.
  **View > Console sections > Unfold all strips** opens them all.
- **Desk Layouts:** **View > Desk layouts** saves and loads named layouts: strip and bus order,
  colours, icons, folded strips and collapsed sections. Levels, routing and plugins are not part of a
  layout. Deleting one moves it to the Recycle Bin.
- **Input CLIP Lamp:** a red CLIP lamp in a strip's INPUT header lights when the raw input reaches full
  scale (the interface gain is too high) and stays lit until clicked.

### Changed

- **Desk Order Everywhere:** the phone remote, Hotkeys panel, routing matrix and "every strip" lists
  show strips in the order they sit on the desk. The phone still lists the Virtual Cable strip last.
- **Expand All Sections Leaves Folded Strips Folded.**

## [0.1.19] - 2026-12-05

### Added

- **Drag Buses to Reorder:** drag a bus's name plate sideways to move it within its group (Hardware
  or Virtual). The order is saved in the session and followed by the routing panel, send keys and
  soundboard. Once you have reordered, a newly added bus goes to the end of its group.

## [0.1.18] - 2026-12-05

### Added

- **Drag Strips to Reorder:** drag an input strip's name plate sideways to move it. The other strips
  shift as you drag, and the order is saved in the session. The Virtual Cable strip stays pinned on the
  left. Shift-click range selection follows the order on screen.
- **Name Plate Colours and Icons for Buses:** the bus menu has **Colour** and **Icon**, like strips.
  There are now 26 preset colours (each with readable text) plus a custom colour picker, and 24 icons.
  Bus names, colours and icons are kept by undo and show on the phone remote.
- **Type Exact Values:** right-click a knob or a handle on the processor graphs (EQ, compressor, gate,
  de-esser, ducking, reverb, limiter, noise removal, filters) to type a value. Settings lists (snapshot
  glide, scene crossfade, monitor dim, replay length), the bus loudness target, monitor dim, true-peak
  ceiling, replay buffer and soundboard trim get a **Custom...** entry.

## [0.1.17] - 2026-12-04

### Fixed

- **Phone Remote Stopped Updating After It Connected (`RemoteServer`):** every state push to a
  connected phone failed, because the send waited on a lock the phone's own connection thread holds
  while it listens. The page stops polling once its WebSocket is up, so meters, and anything changed
  on the desktop, froze on the phone until it reconnected. Pushes now go straight out, with a 5 second
  send timeout so a phone that stops reading can't stall the app.
- **Firewall Prompt Only When Needed (QR popup, Settings, installer):** OpenMix now reads the Windows
  Firewall rules for its own exe. The QR popup shows **Allow through firewall** only when phones would
  be blocked (no rule, or a Block rule), and Settings > Remote says so next to the phone link.
  Per-user installs offer the rule as an optional last step of setup (asks for admin); portable copies
  use the QR popup button.

### Added

- **Preset Delete and Replace Check:** the Presets menu has **Delete preset**, which moves the file to
  the Recycle Bin, and saving under a name that exists asks before replacing it.
- **Release Notes From the Changelog:** CI now writes each GitHub release description from this file
  (`tools/release-notes.ps1`), and `tools/set-version.ps1` moves the version across the docs and build
  files in one step.

### Changed

- **Bus EQ Presets Leave Out HPF/LPF:** buses have no filters, so EQ presets saved on a bus don't store
  them, and a strip EQ preset loaded on a bus doesn't set them.
- **Phone Remote Docs Match the Page:** Talkback is a tap on, tap off key, and there is no scene pill
  in the header.

## [0.1.16] - 2026-12-04

### Fixed

- **In-App Updater Couldn't Start the Installer (`UpdateInstaller`):** the downloaded setup file was
  still open for writing when the updater tried to run it, and Windows refuses to start an `.exe` in
  that state, so every installer update ended with "Could not start the installer". The file is now
  closed as soon as the download finishes, before it is checked and launched, and a failed disk write
  is reported instead of launching a partial file. Updating from 0.1.15 or earlier still needs one
  manual install of this version; updates after that work from inside the app.

## [0.1.15] - 2026-12-04

### Fixed

- **Phone Remote Blocked by Windows Firewall (installer, QR popup):** the installed `OpenMix.exe` had
  no firewall rule, so on a network marked **Public** Windows dropped every connection from a phone.
  The installer now adds an `OpenMix Remote` inbound allow rule (removed on uninstall), and the QR
  popup has **Phone can't connect? Allow through firewall**, which replaces any rule for the exe
  (including a Block rule left by a dismissed Windows prompt) with one allow rule after a UAC prompt.

### Added

- **Presets for Every Processor and the Voice Pad (`Session`, processor panels, Voice Pad):** a
  **Presets** button on Noise removal, Gate, EQ (with HPF/LPF), Compressor, De-esser, Ducking, Reverb,
  Limiter and the Voice Pad, on strips and buses. Presets are files in
  `Documents\OpenMix Presets\<section>`, load through the same clamps as a session file, change only
  their own section, and never re-point Ducking's source strip.

### Changed

- **Phone Remote Page Rebuilt (`RemotePage.h`):** same theme tokens as the desktop app, following the
  phone's light or dark setting; each channel ends in its coloured name plate; section tabs at the
  bottom; 44 px touch targets; loading, empty and offline states (the offline banner says what to
  check); pinch-zoom allowed again; visible focus ring, named controls, and keyboard control of the
  Voice Pad. All command paths are unchanged.
- **No-Input Warning Off by Default (`AppSettings`):** the 10-second digital-silence warning now
  starts off. Anyone who turned it on keeps it on.

## [0.1.14] - 2026-12-04

### Fixed

- **Virtual Cable Outputs No Longer Keep Dropping Out (`ClockBridge`):** a bus playing into a Virtual
  Audio Cable (VAC) dropped out every few seconds, and its sync buffer kept growing (past `90 ms`)
  without helping. VAC's timer-driven clock ran `1.1`-`1.5%` faster than `48 kHz` once an app such as
  Discord listened, far past the `0.3%` the drift correction covers. The bridge now counts how many
  samples each side really moved over a few seconds, scales a clock that is clearly off out of the
  resampling (a big offset locks in about `3 s`), and keeps following it as it wanders, with a firmer
  `1%` nudge for a clock found off. Hardware links keep the old `0.3%` behaviour.
- **Reopened Bus Outputs Keep Their Learned Clock (`MixerEngine`):** when a cable resets (for example
  when Discord's mic test starts listening) and OpenMix reopens the output, the new output starts from
  the clock ratio the old one learned instead of dropping out while relearning it.
- **Sync Buffers Settle After a Dropout (`ClockBridge`):** after a dropout the buffer now stays at the
  size it grew to. It used to shrink back to `0.7 ms` above the size that failed and drop out again
  every few seconds while it slowly climbed.
- **Running the App Tests No Longer Replaces Your Session (`tests`):** the rig bundle import test saved
  through the real `%APPDATA%\OpenMix\session.xml`. The test runner now snapshots `session.xml` and
  `settings.xml` first and puts them back when it finishes.

### Added

- **Dropout Details (status bar, `openmix.log`):** the xruns tooltip now shows each bus output's sync
  buffer and block sizes, and every new dropout is written to `openmix.log` with a timestamp, both
  sides' measured sample rates and the clock ratio in use.

## [0.1.13] - 2026-12-03

### Added

- **DeepFilterNet 3 (low latency) Noise Removal Model (`Denoiser`, NR panel):** a third model option
  using the official `DeepFilterNet3_ll_onnx.tar.gz` (v0.5.6, SHA-256 pinned). It has no lookahead,
  so it adds about `23 ms` instead of `43 ms` at `128` samples / `48 kHz`. **Download** fetches the
  archive for whichever DeepFilterNet option is selected, **Install...** recognises either official
  archive, and both models can be installed side by side.
- **Per-Strip Direct Monitoring (`ChannelStrip`, `MixerEngine`):** in the strip's three-dot menu. The
  monitor bus hears the mic straight after its input gain, before noise removal, processing, plugins
  and alignment, while every other bus (stream, call, recording) still gets the processed sound. Mute
  and the fader still apply. Saved with sessions and strip copies.
- **Latency Breakdown (`StripView`):** click a strip's `LATENCY` readout for its noise removal,
  gate/compressor lookahead, plugins (including pitch correction), limiter, device/app source sync
  buffer, alignment and sync delay, and the main device's input, output and buffer delay.

### Changed

- **DeepFilterNet `27 ms` Lower Latency at `48 kHz` (`Denoiser`):** finished frames are now played one
  audio block after the background worker gets them (at least `3 ms`) instead of a whole extra frame
  later, so DeepFilterNet 3 drops from `70 ms` to about `43 ms` at `128` samples (larger buffers give
  the worker up to `10 ms`). If the worker falls behind once settled, the delay grows by `10 ms` at a
  time (up to `20 ms` more) and stays there. Verified live-paced: the delay reported for latency
  compensation matches the audio exactly, with no missed frames.
- **Mono Device Sources Processed Once (`ClockBridge`, `MixerEngine`):** a one-channel mic added as a
  device source was duplicated to stereo and every processor (noise removal most of all) ran twice;
  it now runs once, roughly halving that strip's CPU.
- **`3D 7.1` Binaural `14x` Less CPU (`VoicePad`):** the `24 ms` pinna + early-reflection stage is now
  run as its 11 direct taps (with the room taps' 1-pole low-pass) instead of a `juce::dsp::Convolution`,
  and the ITD/ILD maths only reruns while the puck moves (`55 µs` to `4 µs` per `128`-sample block; the
  output matches the old version to float rounding).
- **Device/App Sync Buffer Settles Lower (`ClockBridge`):** in low-latency mode the jitter margin now
  shrinks to `2 ms` (was `3.3 ms`) and never shrinks back to a margin that already dropped out, so a
  jittery device settles instead of glitching every few seconds.

## [0.1.12] - 2026-12-02

### Changed

- **Main Audio Engine & Multi-Core Worker-Pool Optimizations (`1.95x–5.29x` faster callbacks at `128` samples / `48 kHz`):**
  - **Zero-Syscall `AudioWorkerPool` Handshake & Broadened Pro-Suite Parallelism (`MixerEngine`):** replaced per-wave `ResetEvent` and unconditional `SetEvent` kernel syscalls with an auto-reset `doneEvent` and `seq_cst` Dekker sleep handshake (`workerAsleep` / `mainWaiting`), keeping Strip -> Bus wave barriers purely in user-mode spin windows on low-latency ASIO/WASAPI callbacks; broadened parallel worker dispatch (`heavyStrips` / `heavyBuses`) across active Pro-Suite processors (`EQ`, `Comp`, `Gate`, `DeEss`, `Reverb`, `Limiter`, `LoudnessNormaliser`, `Binaural`) in addition to VST3 inserts and neural denoisers; and permanently enabled `juce::ScopedNoDenormals` (`FTZ/DAZ` in per-thread `MXCSR`) inside every worker thread.
  - **Quiescent Silent-Bus Fast-Path & Bus Summing Fast-Paths (`MixerEngine`):** idle buses with no active strip, soundboard, bus-feed, or talkback signal enter a quiescent fast-path after `2.5 s` of output silence with instant first-sample wake; active buses clear only active `busBuffer` slots, skip silent sources, bypass `std::pow` at `0 dB`, use direct SIMD `addFrom` when send gains are settled, and guard `busEqWasOn` zero-telemetry atomic stores.
  - **Lock-Free Idle `Soundboard`, `ChannelStrip` & `VoicePad` Fast-Paths:** added a relaxed read-only idle fast-exit in `Soundboard` (`hasActivePads` / `hasActivePreview`) eliminating 33 `LOCK XCHG` operations, 66 UI atomic stores, and 2 stereo buffer clears per callback when idle; switched `ChannelStrip` to `DcBlocker::processStereo`, reused pre-fader peak magnitude when mute/fader are settled, skipped `std::exp`/`std::pow` in idle Ducking, and guarded `eqWasOn`/`compWasOn` zero-telemetry stores; added settled SSE2 `Biquad::processBlockStereo` fast-paths for `VoicePad` (`Voice` without echo and `Color` at `mix = 1`) and guarded `advanceGlide` behind `params.gliding`.
- **SSE2 SIMD Vectorization Across Built-In DSP (`TruePeak`, `Reverb`, `Dynamics`, `Loudness`, `Metering`, `AudioSafety`):**
  - **4-Phase Joint Stereo SSE2 `TruePeakDetector` & Modulo-Free Limiter (`TruePeak.h`):** vectorized 12-tap polyphase FIR inter-sample peak detection (`push` and joint stereo `pushStereo`) using a 32-float mirrored history ring and 13 4-lane coefficient vectors (`_mm_loadu_ps`) evaluating all 8 Left/Right interpolated phases simultaneously in SSE2, and replaced per-sample signed `%` divisions in `TruePeakLimiter::process` with wrap counters (`3.62x` faster).
  - **4-Wide XMM Comb-Bank `Reverb` (`Reverb.h`):** grouped all 16 parallel Freeverb damped comb filters (`8 L + 8 R`) into four 4-wide `__m128` XMM register banks processed in 64-sample L1-resident chunks, vectorized the post-tail `Brightness` shelf via `Biquad::processBlockStereo`, and hoisted denormal/NaN checks out of per-sample branches (`1.57x` faster).
  - **SSE2 `TTM` Crossovers, `__m128d` `KWeighting`, `RmsMeter` & 8-Wide `AudioSafety`:** upgraded `Compressor::processTtm` (`Dynamics.h`) to run all 9 Linkwitz-Riley LR4 (`90 Hz / 2.5 kHz`) crossover biquads in 64-sample aligned SSE2 stereo blocks and fast-skip inactive threshold regions; added 2-channel IEEE-754 `double` SSE2 (`__m128d`) `KWeighting::processBlockSumSq` (`Loudness.h`) and SSE2 `blockMeanSquare` + `sqrt`-free `RmsMeter::push` (`Metering.h`); and added 8-wide SSE2 branchless `containsNonFinite`, 2-lane SSE2 `DcBlocker::processStereo`, and a read-only SSE2 unity fast-scan in `SafetyLimiter::process` (`AudioSafety.h`, `7.15x` faster).

### Fixed

- **9-Strip Parallel `AudioWorkerPool` Work-Queue Bounds (`MixerEngine.h`):** expanded `AudioWorkerPool::items` from `std::array<int, 8>` to `std::array<int, 16>` with explicit bounds checking so running all 9 strips (`8` regular strips + `Virtual Cable`) in parallel never writes past the end of the work queue, backed by new SSE2 DSP parity tests (`CoreTests`, prime-length `139`-sample blocks) and 9-strip parallel + quiescent-bus wake regression tests (`AppTests`).

## [0.1.11] - 2026-12-02

### Added

- **Low-Latency Secondary WASAPI (`IAudioClient3`) & Tight `ClockBridge` Mode:** secondary Windows input devices (2.4 GHz wireless dongles, USB microphones), secondary bus outputs, and process/desktop loopback captures now default to Windows 10/11 `WASAPIDeviceMode::sharedLowLatency` (`>= 128`-sample `IAudioClient3` periods with automatic fallback to `WASAPIDeviceMode::shared` for Bluetooth/legacy drivers) paired with a `3.3–5.0 ms` `ClockBridge` margin and `4 ms` capture pre-seed, cutting ~12–18 ms of latency on wireless/USB devices (`Settings > Audio & Recording`).
- **Zero-Cable Desktop Audio Capture (`SourceType::Desktop`):** added `"All desktop audio (except OpenMix - no cable needed)"` under `Application audio` and on the `Virtual Cable` strip using `PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE` targeting OpenMix's own process tree, capturing all desktop apps without feedback or VB-Cable.
- **Explicit WASAPI Low-Latency & Exclusive Driver Selector Buttons:** `Audio settings` now displays clear `WASAPI Shared`, `WASAPI Low-Lat` (`WASAPI LL` badge), `WASAPI Excl`, `DirectSound`, and `ASIO` buttons with tooltips while preserving your selected output device and requesting native low-latency buffers when switching modes.

### Fixed

- **Per-App Strip Fader & Multi-Process Output Isolation (`AppCapture`, `AppRouting`, `MixerEngine`, `StripView`):** `findAudioAppByExe` now resolves the root process of multi-PID apps (`msedge.exe`, `chrome.exe`, `Discord.exe`, Electron/CEF games) for complete process-tree capture; `setAppOutputDevices` redirects all live subprocesses across `eConsole`, `eMultimedia`, and `eCommunications` (catching newly spawned audio subprocesses in `maintainSources()`); `setStripSourceApp` auto-isolates onto a free uncaptured Virtual Cable when available and displays an `APP 2X` warning badge + `Isolate app's own output` submenu when direct Windows audio would otherwise bypass the strip fader.
- **Independent Strip Processing & Scoped PDC (`MixerEngine::processChunk`):** automatic cross-strip plugin delay compensation (`alignDelay`) now only aligns strips explicitly paired in the same `Link group` (`linkGroup > 0`) on a shared active bus, preventing lookahead processors (`RNNoise`, `DeepFilterNet`, `Limiter`) on one strip from adding 20–40 ms of delay to unrelated game/app strips.
- **Audio Status Latency Double-Count (`MainComponent` & `SettingsPanel`):** removed duplicate `bufferSize` addition on top of JUCE's `getInputLatencyInSamples() + getOutputLatencyInSamples()` (which already includes `currentBufferSizeSamples`), fixing standard `480`-sample WASAPI output reporting `20.0 ms` instead of `10.0 ms`.

## [0.1.10] - 2026-12-01

### Added

- **Pro-Q 4 Parametric EQ (`ProEqVisual` & 16-band DSP):** upgraded `omx::ParametricEq` (`EqBands.h` / `Dynamics.h`) and strip/bus EQ popups to 16 dynamic bands with 9 filter shapes (`Bell`, `Low/High Shelf`, `Low/High Cut`, `Notch`, `Band Pass`, `Tilt Shelf`, `Flat Tilt`), cascaded slopes up to `96 dB/oct` Brickwall, per-band `Stereo / Left / Right / Mid / Side` placement, dynamic EQ with Auto-Threshold or Manual Threshold, `Clean / Subtle / Warm` character modes, Auto Gain, Output Trim, Band Solo, A/B compare, and local Undo/Redo.
- **Pro-Suite Built-In Processors (`Comp`, `Gate`, `DeEss`, `Duck`, `Reverb`, `Limiter`, `Denoise`):** upgraded all remaining strip and bus processors with Pro-series DSP features and unified dark-glass interactive panels (`ProProcessorsVisual`):
  - **Compressor (`ProCompVisual`):** 6 selectable styles (`Clean`, `Classic`, `Vocal`, `Opto`, `Punch`, and Pro-C 3 style **`TTM` "To The Max"** 3-band Linkwitz-Riley `90 Hz / 2.5 kHz` simultaneous downward + upward compression), auto or manual make-up gain, `0–200%` parallel Mix scaling, 20–300 Hz sidechain HPF, 0–10 ms lookahead, factory presets, A/B compare, and live scrolling telemetry + 3-band `L/M/H` meters.
  - **Gate, De-Esser, Ducker, Reverb & True-Peak Limiter:** Gate close hysteresis, SC HPF, and lookahead; De-Esser wideband mode and transient `Listen` sibilance audition; sample-accurate Ducker Hold envelope; Reverb wet post-tail `Brightness` shelf and adjustable `HPF`; True-Peak Limiter `Transparent / Punchy / Modern / Dynamic` styles and 1:1 gain-matched `Audition`.
- **`Simple` / Advanced UI Toggle:** added persistent `Simple` mode toggle (`AppSettings::simpleProcessorUi`) in every `ProcessorPanel` header to switch live in place between the classic v0.1.9 rotary-knob layouts (`SimpleProcessorsVisual`) and the Pro-series advanced views.

## [0.1.9] - 2026-12-01

### Added

- **Real-time DSP & engine optimizations:** SSE2 `__m128` stereo biquads (`Biquad::processStereo` / `processBlockStereo`) across EQ, de-esser, strip filters, and `VoicePad`; hybrid `_mm_pause()` spin-wait in `MixerEngine::AudioWorkerPool` before kernel sleep; silent-strip quiescent fast-path preserving constant PDC latency; and 100% wait-free `Soundboard` 4-slot clip ring and `ReplayBuffer` 2-slot guard-band ring.
- **Soundboard waveform Trim, Fade & Pitch editor + Soundboard Browser 2.0:** non-destructive `trimStartSec`/`trimEndSec`, `fadeInMs`/`fadeOutMs`, and `-12..+12` semitone pitch/speed playback with an interactive waveform popover (`PadTrimEditor`) plus redesigned **Soundboard Browser** (`820x620`) featuring quick category pills, live local-cache filtering, a visual 8-pad Target Dock, `Local file...` loader, and batch progress/cancel controls.
- **Live post-EQ RTA spectrum overlay:** zero-idle-cost 2048-point Hann FFT spectrum analyser drawn behind the 8-band EQ curve on active strips and buses.
- **Lossless FLAC recording, `~3.8 GB` WAV auto-split & low-disk guard:** `16/24-bit` FLAC multitrack and replay capture, automatic `_part2.wav` rollover before the 4 GB RIFF boundary, and `1 GB` warn / `128 MB` hard-stop free-disk safety checks.
- **Phone Remote 2.0 & QR Pairing PIN auth:** optional 6-digit Pairing PIN (`X-OpenMix-Pin` / `?pin=`) auto-embedded in QR links with `401 Unauthorized` protection and live WebSocket revocation, paired with a dark studio console UI, 1-column/2-column phone+tablet layout, dual RMS+Peak+Clip meters, fine `±0.5 dB` fader nudges, 10-slot FX drawers, 5-mode `7.1` XY VoicePad with snapshot `Save`/`Clear` arming, `Hold`-mode pad release, and live CPU%/Scene pills.
- **Workflow & hardware ergonomics:** custom VST3/VST plugin scan directories (`Settings > Plugins` drag-and-drop list, path input, folder picker, `+ Add plugin > Add & scan custom folder...`), per-game/foreground-app auto-scene switching (`Scene::autoAppExe`), portable `.openmix` Rig Bundle export/import (`Session::exportRigBundle` / `importRigBundle`), and one-click `OpenMixASIO.dll` COM registration/unregistration in **Settings > Audio & Recording**.

### Fixed

- **App-capture & WASAPI link dropouts (`xruns`):** replaced fixed `480`-frame timeout padding in `AppCapture` with wall-clock paced silence fill + 40 ms loopback buffer + high-res waitable timer, raised `ClockBridge` initial WASAPI burst margin (`960` samples, `480` shrink floor), added Main-device duplicate warnings in `BusView`, and exposed per-link dropout breakdowns in the status bar tooltip.
- **Pitch Correction editor toggles & `180°` UTF-8 labels:** reordered `makeLamp(..., "key")` before `setClickingTogglesState(true)` so `Low latency`, `Formant`, `Robot`, and the `C`–`B` note keys toggle normally; wrapped `\xc2\xb0` and `\xc2\xb7` strings in `juce::String::fromUTF8` in `VoicePad` and `SoundboardPanel` (`REAR 180°`, `Rear (180°)`).

## [0.1.8] - 2026-12-01

### Added

- **`3D 7.1` Binaural surround mode on `VoicePad` (`VoicePadParams::Binaural`):**
  fifth persistent module in the `324x420` XY pad on every strip and bus (and on
  Phone / WebSocket Remote). Places sources continuously around a 5.1/7.1 virtual
  surround stage (`Front L/C/R`, `Side L/R`, `Rear L/180°/R`) using Woodworth
  fractional spherical-head ITD, Brown-Duda head-shadow ILD, front/rear pinna
  concha filtering (`7.2 kHz` rear notch + helix rim shelf), and early-stage
  binaural HRTF convolution via `juce::dsp::Convolution`, remaining completely
  transparent at home `(0, -1)`.
- **Global hotkeys for `VoicePad` snapshots (`S1–S4`):** added
  `GlobalHotkeys::Action::RecallPadSnapshot` and **Settings > General > Hotkeys >
  Recall Voice Pad snapshot (S1-S4)** so any strip or bus snapshot can be
  recalled with smooth glide while a game or full-screen app has focus.
- **Installer `OpenMixASIO.dll` COM auto-registration:** `installer/OpenMix.iss`
  now offers an optional task to register `OpenMixASIO.dll` with `regsvr32` on
  install (and clean up on uninstall) so DAWs discover `OpenMix ASIO` without
  manual command-line steps.

### Fixed

- **Bottom-right audio device status capsule truncation:** removed the literal
  trailing ellipsis from `No audio device · Setup`, expanded horizontal capsule
  padding so text never clips, and raised the active device-name width cap to
  `340 px`.

## [0.1.7] - 2026-12-01

### Added

- **Built-in `Voice Changer` insert plugin (`openmix://voice-changer`):**
  zero-latency radio/megaphone voice changer available right under **+ Add
  plugin** with six voicings (*AM Radio*, *Megaphone*, *Walkie-Talkie*,
  *Telephone*, *Intercom*, *Lo-Fi Bitcrush*), asymmetrical tube/horn
  saturation, squelch gate, carrier noise static, bit/rate grit, wet/dry Mix,
  output trim, six presets, and a custom `460x310` editor.
- **`VoicePad` snapshots (`S1–S4`) & smooth glide automation:** store all four
  persistent XY modes (`Voice`, `Pan`, `Color`, `Space`) into four snapshot
  buttons inside the redesigned `324x420` popover (or over Phone Remote) and
  recall them with selectable audio-thread smoothstep glide (`Instant`, `0.25 s`,
  `0.5 s`, `1.0 s`, `2.0 s`, `4.0 s`), persisted in sessions and strip presets.
- **Strip-preset plugin state persistence:** saving and recalling strip presets
  (`ChannelStrip::savePreset` / `loadPreset`, `Session.cpp`) now preserves full
  Base64 plugin settings (`getStateInformation` / `setStateInformation`) for
  built-in (`Pitch Correction`, `Voice Changer`) and VST3 inserts.
- **Phase 7 virtual audio bridge & user-mode `OpenMixASIO.dll`:** shared-memory
  lock-free ring ABI (`driver/shared/OpenMixDriverABI.h` with `idx & mask`
  bounds clamping and `120 ms` silence watchdog), engine `DriverBridge` feeding
  `B1–B4` virtual buses (`BusTarget::VirtualDriver`), and pure user-mode COM
  driver `OpenMixASIO.dll` (`driver/OpenMixASIO/`, registerable for DAWs via
  `regsvr32`) packaged alongside `OpenMix.exe`.

### Changed

- **`Pitch Correction` & console refinements:** added phase-aligned wet/dry
  **Mix** (`0–100%`) knob in `PitchCorrectionEditor`, octave/subharmonic jump
  damping in `PitchCorrector`, a clickable `-1 dBTP` / `SAFE` limiter badge on
  bus `LIMITER` headers, tighter `18 px` compact insert rows, and a
  `favicon.svg` on the website.
- **Phone Remote enhancements:** kept and upgraded Phone / WebSocket Remote with
  tabular numeric readouts (`tabular-nums`), per-strip processing toggles (`NR`,
  `Gate`, `EQ`, `Comp`, `DS`, `Duck`, `Rev`, `Lim`, `Mono`, `Invert`), and
  `VoicePad` snapshot + glide triggers (`Phone Remote` tab in Settings).

### Removed

- **OSC & MIDI remote control:** removed `OscControl` (`juce::juce_osc`), UDP
  OSC settings/status chip, and `MidiControl` learn/device mapping while
  retaining the Phone / Browser WebSocket Remote.

## [0.1.6] - 2026-11-30

### Added

- **Built-in strip Reverb (`Rev`) & True-Peak Limiter (`Lim`):** two new
  `PROCESSING` keys on every input strip (`8` keys total in a `2x4` grid:
  `NR, Gate, EQ, Comp, DS, Duck, Rev, Lim`). Includes a stereo Freeverb-derived
  room reverb (Room, Damping, Pre-delay `0–100 ms`, Stereo Width, Mix) and a
  4x-oversampled per-strip true-peak limiter (Drive `0..24 dB`, Ceiling
  `-24..-0.1 dBTP`, Release `10..500 ms`, live GR meter, 48-sample latency
  compensation), persisted across sessions, scenes, strip presets, copy/paste,
  and undo/redo.
- **Built-in `Pitch Correction` insert plugin (`openmix://pitch-correction`):**
  available at the top of **+ Add plugin** on every strip and bus. Uses
  FFT-accelerated YIN pitch tracking (CMNDF thresholding, parabolic sub-sample
  interpolation, 3-frame median outlier filtering, high-frequency sibilance/breath
  gating) and epoch-tracked Catmull-Rom normalized TD-PSOLA synthesis with
  16-cent note hysteresis, exponential Retune Speed (`0–400 ms`), Humanize
  (`0–100%`) on sustained notes, Formant Preserve & Formant Shift
  (`-12..+12 st`), Transpose (`-12..+12 st`), Vibrato, Robot mode, Low-latency
  (`~26.7 ms` at `48 kHz`) and Full-range (`~42.7 ms` down to `48 Hz`) tracking
  modes, 6 built-in presets, custom 12-note scale mask, and a `540x420` custom
  editor with live detected/target note and cents meter.
- **Collapsible console sections:** click any section header on strips (`INPUT`,
  `PROCESSING`, `INSERT`, `SENDS`) or buses (`PROCESSING`, `INSERT`, `ANALYSER`,
  `LIMITER`, `LOUDNESS`) to collapse or expand it (`Alt+click` toggles all
  columns at once; also available in strip/bus `...` menus and **View > Console
  sections**), with persistent state and amber active-summary indicators when
  collapsed.
- **6-tab Settings window & recording/metering options:** rebuilt Settings with
  a sidebar (`General`, `Console & UI`, `Audio & Recording`, `Plugins`,
  `Remote & MIDI`, `Updates & About`), live audio device summary card, **16-bit
  / 24-bit / 32-bit IEEE float WAV** recording bit depth, custom recordings
  folder picker, meter peak-hold ballistics (`Off`, `Standard 1.5s`, `Long 4s`,
  `Infinite`), optional 10-second digital-silence input alert, and destructive
  action confirmations.

### Changed

- **Typography, theme & console layout overhaul:** embedded **Inter** (Regular,
  Medium, SemiBold, Bold) and **JetBrains Mono** (Regular, Medium) with smooth
  symmetric Direct2D anti-aliasing (`Smooth AA` vs `Grid-fitted`) and a `System`
  font fallback; refined rounded `4.5 px` controls (including rounded port/URL
  text boxes), lamp glows, button variants, spectrum analyser dB/octave grid +
  gradients, redesigned `324x376` **VoicePad** popover (**Reset** / **Reset
  all** buttons and live axis readouts), upgraded **StatusBar** service chips &
  audio capsule, and a dynamic per-column fader bay (`1520x968` default window)
  that shows all 6 insert slots without scrolling while eliminating empty vertical
  gaps.

### Fixed

- **Pitch Correction crash & generic editor fallback:** fixed early `setSize`
  null-child access when opening `PitchCorrectionEditor` and notified
  `AudioProcessor::editorBeingDeleted` in `PluginWindow` and
  `~PitchCorrectionEditor` so reopening never falls back to
  `juce::GenericAudioProcessorEditor`.
- **Routing Matrix stack-overflow crash:** unified layout-key generation between
  `RoutingPanel::rebuild()` and `RoutingPanel::sync()` to stop infinite
  `rebuild <-> sync` recursion when opening the Routing Matrix, and guarded
  single-instance window focus + theme updates.
- **Console rendering & UTF-8 text fixes:** fixed raw UTF-8 middle-dot (`·`)
  mojibake across status/settings/soundboard labels, fixed `SENDS` divider and
  `0 dB` fader scale tick/hairline overlaps, and fixed GitHub repository URL in
  Settings > Updates & About.

## [0.1.5] - 2026-11-30

### Added

- **Pinned `Virtual Cable` strip:** dedicated 9th input strip pinned on the
  left of the Inputs bank with a separator, scoped to virtual-cable capture /
  loopback sources while hiding virtual cables from regular strip pickers.

### Changed

- **Manual audio device startup (`<none>`):** fresh launches and driver switches
  leave Output and Input at `<none>` instead of automatically opening the
  system default audio device.
- **Faster CMake / MSVC builds:** shared `OpenMixShared` static target
  deduplicating JUCE modules and shared sources across targets, C++ precompiled
  header (`Source/pch/OpenMixPch.h`), parallel `OpenMixAppTests`, `/MP /Zf /Zc:inline /GF`
  and `/OPT:REF /OPT:ICF` flags, plus opt-in `OPENMIX_ENABLE_LTO` (`release-lto`
  preset).

### Fixed

- **Soundboard Myinstants pagination & redirects:** fixed HTTP `302` root-relative
  redirects with query parameters (`Location: /en/trending/us/?page=2`) being
  mangled into `%3Fpage%3D2` (`HTTP 404`) on Windows, kept current page results and
  disabled **Next >** at the end of pages, and handled empty searches cleanly.
- **Settings phone remote URL box:** stopped left-edge text clipping in `wsUrlBox`
  by shortening disabled text, adjusting font/button widths, and resetting caret
  position to `0`.

## [0.1.4] - 2026-11-30

### Added

- **In-app auto-update system:** automatic startup and periodic background
  release checks (on by default), manual **Check for updates** in Settings, and
  an **Update OpenMix** dialog with release notes, download progress bar, and
  one-click silent Inno Setup or self-extracting portable zip install + relaunch.
- **VoicePad on output buses:** every bus (`A1`–`A4`, `B1`–`B4`) now has a
  **Voice pad** key and `VoicePadProcessor` (after inserts, before loudness
  normalisation) with full session, scene, undo, and OSC/WebSocket persistence.
- **Upgraded Phone / Browser Remote & QR links:** displays live LAN IPv4 links
  with **Copy link**, **QR / Open...** popover (pure-C++ scannable QR code), and
  a clickable **Phone** lamp in the bottom status bar. Replaced the phone web UI
  with tabbed **Mixer / Sends & Pad / Soundboard / Scenes** views, live meters,
  touch XY VoicePad, bus sends, talkback/dim/mono/record/replay controls, and
  drag-safe slider updates.

### Fixed

- **Soundboard browser preview:** strictly isolated preview playback to active,
  unmuted, non-`Off` hardware buses (`A1`–`A4`) — fixing preview playback when
  `MON` was inactive/virtual and preventing leaks into virtual `B` buses or raw
  outputs.

### Removed

- **Media player:** removed the built-in Media Player bar, strip `Media` source,
  and related menu/session playlist entries for now (MediaFoundation audio decoding
  for Soundboard pads remains intact).

## [0.1.3] - 2026-11-29

### Added

- **Soundboard Myinstants browser:** browse and audition sounds directly from
  Myinstants with local caching and one-click pad assignment.
- **In-process plugin hosting option:** Settings toggle to run plugin audio
  in-process (default, zero IPC latency) or isolated in worker processes.

### Changed

- **Zero-IPC-latency plugin pipeline:** moved `PluginChain` default hosting
  in-process with per-slot bypass crossfading, wet/dry mix delay compensation,
  and NaN/Inf + exception fault isolation; optimized `PluginSandbox` with
  dirty-only parameter sync and MMCSS `"Pro Audio"` workers.
- **Parallel mixer engine & DSP:** parallelized active strips and independent
  bus waves across MMCSS `"Pro Audio"` workers when heavy plugins/denoising are
  active; added power-of-two bitmasking and zero-delay fast paths in
  `DelayLine`, SSE2 `SincTable` interpolation, true HPF/LPF bypass, lazy
  `Denoiser` DeepFilterNet worker spawning (4-frame lead), and tighter
  `ClockBridge` / WASAPI loopback latency.
- **Non-blocking session & UI:** added `AudioProcessorListener` plugin state
  revision tracking and background disk writes in `Session::save`, lightweight
  mix-change hashing for undo history, off-thread `autoRestart` device scans,
  and dirty-checked meters / gated analyser DSP.

## [0.1.2] - 2026-11-29

### Changed

- **Voice pad (`Voice` mode):** replaced the custom shelf/doubler chain with a
  3-band symmetric constant-Q peaking EQ (`80 Hz` ±18 dB, `1000 Hz` ∓12 dB for
  Lo/Hi tilt, `10000 Hz` 0..+12 dB for lower-half brightness) followed by a
  mono-summed low-passed slapback echo (`20–40 ms`, up to `0.45` wet) in the
  upper half.
- **Persistent stacked Voice pad modules:** `Voice`, `Color`, `Space`, and `Pan`
  now keep independent DSP state and run persistently in series across tab
  switches, with active indicator dots on the mode buttons and full reset on
  strip reset.

## [0.1.1] - 2026-11-28

### Added

- **Mix-minus:** a strip's menu makes a mix-minus for a caller on any bus:
  every other strip goes to that bus, the caller doesn't, and bus feeds into
  it stop so the caller never hears themselves.
- **Automix:** strips marked Automix share their level (gain sharing, the
  Dugan method). The mic someone talks into stays up, the others drop, and
  the room noise stays the same however many mics are open.
- **Talkback:** pick a talkback mic in its strip menu and the buses it talks
  to in each bus menu, then hold **Talk** in the header (or a hotkey). The
  mic is heard on those buses before its mute and fader.
- **Monitor controls** on the monitor bus (right-click MON): dim (-10 to
  -40 dB), mono check, and alt speakers on another output pair.
- **True-peak limiter** per bus (-1 dBTP, 4x oversampled detection), and
  true peak and phase correlation in the analyser.
- **Sync delay** per strip (0 to 1000 ms) to line a mic up with video.
- **Link groups:** strips in the same group (1-4) move their faders
  together, keeping their balance, and mute together.
- **Scene fade time** (0.5 to 5 s): faders and send levels glide to the
  recalled scene.
- Hotkeys for talkback (while held) and dimming the monitor bus; OSC
  `/monitor/dim`, `/monitor/mono`, `/monitor/alt`, `/talkback` and
  `/bus/<bus>/truepeak`.

## [0.1.0] - 2026-11-27 (first release)

This is OpenMix's first public release. There was no earlier release:
`0.1.0` is the version in `CMakeLists.txt`, tagged `v0.1.0`.

### Added

**Core mixer**

- Up to 8 input strips and up to 8 output buses, added and removed at runtime.
- Strip sources: a channel or stereo pair of the main device (ASIO, WASAPI or
  DirectSound), any other Windows input device, one app's audio (per-app
  loopback), loopback of a Windows output device, or the media player.
- Buses: A1–A4 hardware and B1–B4 virtual, each to an output pair of the main
  device or to any Windows output device, with EQ, compressor, plugins and a
  safety limiter. Buses are grouped **Hardware / Virtual** on the desk, and
  each bus can have a custom name (its group never changes when renamed).
  **+ Bus** asks for the group first, then an optional custom name.
- **Routing matrix** (Mixer menu): every strip's sends and **bus-to-bus feeds**
  (a bus after its fader into another bus, e.g. B1 into A1) in one grid; a
  feed that would make a loop is refused. Feeds are saved in sessions and scenes.
- **Undo / redo** of mix changes (Ctrl+Z, Ctrl+Y or Ctrl+Shift+Z, also in the
  Mixer menu), up to 100 steps; a whole fader drag is one step.
- Per-app routing and per-app output device, multi-device I/O with
  drift-correcting resampling, and device unplug / replug while running.

**Voice and strip processing**

- Built-in voice processing on every strip: RNNoise noise removal, gate
  with adjustable attack / hold / release, 8-band parametric EQ (low shelf,
  six bells, high shelf; on buses too), compressor with adjustable knee,
  attack and release (on buses too), de-esser with adjustable detection
  frequency, and ducking (any strip as sidechain).
- DeepFilterNet 3 as a higher-quality noise removal option, with a verified
  in-app download for its model (weights are not bundled).
- VoicePad XY pad with Voice, Pan, Colour and Space modes. Voice mode tilts
  the tone from Lo to Hi (about +/-9 dB) and adds presence, then a doubler
  and a little reverb as the puck goes up.
- **Gain, HPF and LPF knobs on every strip** (gain -24 to +24 dB, HPF 20 Hz
  to 1 kHz, LPF 1 to 20 kHz; a filter knob at its end is off), sitting before
  the EQ in the signal path, switchable without clicks, with Ø invert polarity
  and MONO below them.
- **Per-strip presets**: save a strip's sound under a name and recall it on
  any strip. A preset carries gain, fader, processing, inserts, sends and
  the VoicePad, never the name, source, mute or solo state.
- **Solo-safe (SAFE)**: keeps a strip playing on the monitor bus while
  another strip is soloed.
- **Latency compensation**: each strip is delayed to match the slowest strip
  (noise removal + plugins), so sends stay aligned. Each strip shows its own
  latency in the fader bay.

**Plugins**

- VST3 plugins on every strip and bus: 6 slots each, drag to reorder,
  wet/dry, per-slot bypass, A/B compare, presets, latency compensation.
- Crash-safe plugin loading (on by default): a plugin is started in a
  separate test process before it is loaded into the mixer. A plugin that
  crashes while starting is skipped and put on the skip list instead of
  taking OpenMix down; one that is only slow to start asks before loading.
- Audio rendering runs in a duplicate plugin chain in a child process. A
  watchdog disables a crashed or stalled slot, restarts the remaining chain,
  and uses latency-matched dry audio during recovery. This adds two device
  callback blocks of latency and a second plugin instance; editors stay in
  OpenMix.
- VST2 hosting, opt-in only and OFF by default. It needs a licensed VST2 SDK
  supplied separately: the SDK is not included in the repo, and Steinberg
  stopped issuing new VST2 licences in October 2018.

**Meters, loudness and status**

- RMS meters, spectrum analyser and LUFS loudness on every bus.
- Loudness normalisation per bus (-14, -16 or -23 LUFS), K-weighted like the
  LUFS readout, before the bus fader.
- Status bar along the bottom: LIVE, the engine's own CPU%, plugin scanning and recording progress, and a lamp for each remote you switched on (OSC, phone, MIDI), lit while it is listening.

**Creator tools, scenes and control**

- Multitrack recorder, replay buffer ("save the last 60 s") and soundboard.
- Soundboard: 32 pads in pages of 8, a volume, colour and mode per pad (play
  once, restart, loop, hold to play), a progress bar while a pad plays, and
  drag and drop to load.
- **Media player:** a bar under the desk with a playlist (streamed from disk,
  with repeat and shuffle) that any strip can use as its source, so it gets
  the strip's processing, ducking and sends. Plays WAV, MP3, FLAC, Ogg and
  AIFF plus what Windows Media Foundation decodes (M4A, AAC, WMA, MP4, MOV,
  MKV, AVI, WMV and more); shows the waveform (click to seek) and the
  picture of video files.
- **Strips:** copy and paste a whole strip (plugins keep their settings);
  select several strips (Shift / Ctrl+click) and change them together; drag
  across M, S or SAFE keys to set several strips at once; pick an icon for a
  strip's name plate.
- **Desk:** strips and buses widen or narrow with the window; a mic or device input
  that gives digital silence for 10 seconds shows a note; undo also restores
  a strip's name, colour and icon.
- **Buses:** A4 and B4, for up to 8 buses. Existing sessions, scenes, hotkeys
  and OSC/MIDI mappings keep pointing at the same buses. Once B1-B4 are in use,
  a new virtual bus can take a free hardware slot (B5, B6...).
- **Setup menu:** restart the audio engine (Ctrl+R) and auto restart it on device
  changes; load, save, reset and load-on-startup settings files; release the
  media file; always on top; lock controls; tray and startup options.
- **Undo:** undoing a strip paste brings back the strip's plugins and their
  settings. OSC and MIDI reach borrowed buses as B5, B6... as well as by slot.
- **Solo before the fader (PFL)** as an option in the Mixer menu; after-fader
  listen stays the default.
- Release builds are code-signed when the repository has a certificate
  (`installer/sign.ps1`, `docs/SIGNING.md`).
- Scenes: snapshot the whole mixer and switch with a hotkey.
- Global hotkeys that work while a game has focus: mute, push-to-talk,
  soundboard, recording and scenes.
- Remote control: OSC, phone / browser remote over WebSocket, MIDI mappings
  (learned, saved straight away, reconnecting when the controller is plugged
  back in), and Stream Deck via OSC / WebSocket plugins.
- Session save / restore and autosave every 10 seconds (only when something
  changed; plugin state is refreshed at most once a minute, so heavy plugins
  don't stutter the window) and on exit.

**Interface**

- Resizable UI with light and dark themes, channel colours and names.
- Compact mode: narrower strips and buses, tighter gaps, shorter plugin rows
  and soundboard bar, so more channels fit on a laptop screen.
- A desk of narrow, identical columns: every strip reads INPUT, PROCESSING,
  INSERT, SENDS (a key and a level knob per bus), the voice pad button, then
  one fader bay aligned across the desk with M / S / SAFE, latency and a
  coloured name plate. Buses follow the same grid, with a MON key for the
  monitor bus, and are split into Hardware / Virtual groups.
- Colour means state: amber for keys that are on, red for mute, yellow for
  solo, green for level.
- A menu bar (Mixer, View, Setup) with a scene stepper that is also the
  title bar, one window-button design for the main window and dialogs,
  and a two-column Settings window.

### Known limits

- No virtual audio driver of its own yet, so apps that need a microphone
  input from OpenMix need a virtual cable (VB-Audio Virtual Cable or similar)
  on a B bus.
- Plugin editors and state/control calls remain in OpenMix, so failures in
  plugin UI code or another non-rendering call can still affect the app.
- VST3 plugins have to start on the UI thread (a VST3 rule), so a slow plugin
  can pause the window briefly while it opens; its slot shows "Loading..."
  meanwhile.
- The phone / WebSocket remote has no password: anyone on the same network
  can control the mixer while it is on. Only enable it on a network you trust.
  (Web pages from other sites are refused.)
- Global hotkeys use a keyboard hook that only listens. A game with strict
  anti-cheat could in principle object to any keyboard hook; Discord and OBS
  use the same mechanism. The hook runs on its own thread, so a busy OpenMix
  never slows typing in other apps.
- "App's own output" uses the same Windows setting as Settings > Sound >
  Volume mixer. The interface behind it is undocumented, so on an unusual
  Windows build it can report that it's working when it isn't.
- Windows runtime test with real plugins is still to be done before release.
