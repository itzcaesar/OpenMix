# Changelog

## [1.0.13] - 2026-12-22

### Remove bus panning and add independent L/R pan sliders on strips · [`6072efc`](https://github.com/itzcaesar/OpenMix/commit/6072efcee9f9206b38d3123a44009a4aac885d5f)

Output buses no longer display or apply a separate pan knob, restoring the cleaner bus header and preventing older v1.0.12 sessions with panned buses from staying stuck panned with no UI control. Bus pan commands and JSON fields are removed from the remote API; strip panning and per-send panning remain intact.

- Strip PanKnob now uses larger, easier-to-grab L/R dots with direct angular dragging around the ring (Shift for fine steps) and dynamic cursor feedback. Clicking the PAN readout (or choosing L / R sliders... from its menu) opens a compact popover with separate Left and Right sliders, Balance/Dual switching, pan-law buttons, Swap L/R, Mono, and Reset.

### Documentation

- **Update docs and download links for OpenMix 1.0.12.** Point the site and guide to the published v1.0.12 release, and document Dual/Stereo Pan, per-send pan, the Setup Wizard, and remote session tokens. [`64beb5a`](https://github.com/itzcaesar/OpenMix/commit/64beb5ac0d064b12aca56d6d0133a54ec30bf077)

## [1.0.12] - 2026-12-22

### Add dual stereo pan, bus alignment delay, AutoEQ import, setup wizard and remote session tokens · [`bdf2126`](https://github.com/itzcaesar/OpenMix/commit/bdf212693a0d254465c4c5cc05acc3f17eb16947)

Strips and output buses now support Dual/Stereo Pan (independent draggable L and R dots on a single compact PanKnob) alongside Balance mode and selectable -3 / -4.5 / -6 dB pan laws. Per-send panning is available on every bus send and persisted in sessions, scenes and presets.

- Remote and WebSocket clients now expose strip and bus pan, pan mode/law, and per-send pan (sendpan), guarded by ControlLocks::Routing. Phone remote authentication now exchanges a PIN at POST /api/auth for a short-lived CSPRNG session token (X-OpenMix-Token, Bearer or ?token=), stored in sessionStorage instead of localStorage, stripping ?pin= from the URL and immediately revoking tokens when the PIN changes. Existing X-OpenMix-Pin and ?pin= clients remain compatible.
- Output buses now show live stereo phase correlation in the Analyser header (computed continuously even when the popup analyser is closed) and support lazy-allocated per-bus output alignment delay (0..500 ms, zero extra memory when off).
- Ducking adds sidechain HPF/LPF filters (20..500 Hz / 1k..20k Hz) in both Simple and Pro editors, and Pro EQ adds AutoEQ / REW ParametricEQ.txt preset import with Undo support.
- A 3-step Setup Wizard (Setup &gt; Setup wizard..., shown once on first run) guides microphone/output selection with live metering, virtual cable checks with optional B1 auto-routing, and 3-second noise-floor calibration suggesting Gate threshold and RNNoise defaults.
- Fixes Biquad argument order in the ducking sidechain filter, shadowed variable in the phone remote script, and missing resized()/repaint() calls in UiSnapshot::layoutDesk.

### Documentation

- **Update docs and download links for OpenMix 1.0.11.** Point the site and guide to the published v1.0.11 release, and document the strip PAN knob, phone PIN rate limiting, and Private/Domain firewall rule. [`ce197a5`](https://github.com/itzcaesar/OpenMix/commit/ce197a5cf73f0257b1aff7cf8054e2736ae9838c)

## [1.0.11] - 2026-12-21

### Add strip PAN knob, rate-limit remote PIN and lower 256-frame CPU · [`eeae759`](https://github.com/itzcaesar/OpenMix/commit/eeae75954620216ca49d1cdb12a67f83663c1631)

Each input strip now includes a PAN knob alongside GAIN, HPF and LPF, synced with the Voice Pad's constant-power Pan axis and still active when the Voice Pad is disabled. On narrow or folded strips, the four knobs wrap cleanly to a 2x2 grid, and invalid text in the pan editor preserves the current setting.

- Phone remote PIN authentication now rate-limits repeated wrong attempts per IP (429 Too Many Requests with Retry-After) without locking out users before they enter a PIN. IPv4-mapped IPv6 addresses share the same lockout bucket, and the phone dialog pauses polling while waiting for input.
- Installer and in-app firewall rules now allow Private and Domain networks instead of Public Wi-Fi, with updated QR popup messaging. The installer silences the expected HKCU startup-key warning.
- At 256 frames (up to 48 kHz), basic EQ, gate and compression now follow the same load-adaptive worker policy as shorter blocks, reducing CPU on an 8-strip mix without added worker waits.
- Plugin sandbox configs now include the process ID and clean up orphaned files from terminated processes. The remote UI moved to resources/remote/index.html for direct editing and testing.
- Fixed MSVC shadowing warning C4456 in StripView, upgraded Docs workflow actions to Node 24 majors, and added per-branch concurrency and DeepFilterNet Cargo caching to the Build workflow.

### Documentation

- **Update docs and download links for OpenMix 1.0.10.** Point the site and guide to the published v1.0.10 release, and document replay memory usage, on-demand plugin sandbox workers, and Voice Pad value entry. [`645090d`](https://github.com/itzcaesar/OpenMix/commit/645090d0959298b29f1d07a4fe9f5e99f32e220b)

## [1.0.10] - 2026-12-21

### Reduce idle mixer memory and fix Voice Pad value entry · [`a422e00`](https://github.com/itzcaesar/OpenMix/commit/a422e001050e1cab35a5cad6241ff2b8863af147)

The Voice Pad dot, readouts and custom editor now share the same coordinates across all five modes. Decimal values and directional edits work consistently, and the phone remote shows the same units.

- Empty plugin chains no longer reserve long delay buffers or start sandbox supervisors. Removing the last plugin releases those resources.
- Replay releases its old buffers after an audio restart or when switched off. Exports already in progress can finish.
- DeepFilterNet starts its queues and worker on first use, off the audio thread. Dry audio stays aligned while the model loads.
- Short blocks of EQ, gate and compression use fewer worker handoffs at 44.1 and 48 kHz. The mixer brings workers back as callback load rises.

## [1.0.9] - 2026-12-20

### Improve audio safety, insert stability and callback performance · [`82ffedd`](https://github.com/itzcaesar/OpenMix/commit/82ffedd3bf542e5a3bc2f35cf415c1c7ee0099b7)

Validate input samples inside the existing input peak scan so invalid samples are rejected before DC blocking and direct monitoring. Keep the safety limiter release envelope in double precision so short blocks at high sample rates return fully to the fast path, and catch peaks and non-finite values in one SSE2 comparison.

- Reduce idle and insert processing overhead by skipping RMS scans on known silence, returning early on empty plugin chains, iterating only occupied insert slots, avoiding extra dry-buffer copies for undelayed zero-latency inserts, and sharing the edit fallback buffer with plugin sandboxing. Skip suspended plugins cleanly and compute automix power directly from mean square.
- Improve reliability and diagnostics across callbacks and sandboxed plugins:
- Use a two-tier callback timing histogram so isolated stalls do not skew the p99.9 estimate, and reset it before advancing the audio generation.
- Track late blocks per health interval in buffer recommendations and snapshot direct-monitoring state once per strip per block.
- Bridge missed sandbox worker blocks back to dry audio over up to 16 boundary samples instead of replaying stale wet audio.
- Tag sandbox shared-memory blocks with configuration versions, avoid reclaiming in-flight ring slots, drain queued blocks in sequence order across wraparound, and raise worker max latency to 0.5 s plus one block.
- Add core and app regression tests covering safety limiting, input validation, callback timing, silent meter decay, late-block tracking, insert bypass/fault/allocation behavior, and sandbox reconfiguration.

### Documentation

- **Explain app capture timing and virtual cable recovery.** Show how to compare packet and polling times in Audio Health and update the download links and build references. [`26e52fb`](https://github.com/itzcaesar/OpenMix/commit/26e52fb136067773eb20b268bb761d663e7afb48)

## [1.0.8] - 2026-12-19

### Keep Windows app audio flowing through late packets and reconnects · [`b17641b`](https://github.com/itzcaesar/OpenMix/commit/b17641b7c869dbaed44c4d93f0d29f4796ad53a7)

OpenMix checks sooner when a playing app runs short and plays short fragments as soon as capture resumes. The normal buffer targets and processing delay stay the same.

- Reconnecting one app leaves the other apps on its strip playing. The mixer reads a complete input list while the capture thread reuses memory allocated before playback.
- Windows silence and quick restarts no longer train the buffer like a stalled stream. Audio Health records how long it had been since the last packet and capture poll at an underrun.
- Virtual cables can finish a block with limited filter look-ahead even when the device and mixer use different block sizes.

### Testing

- **Stress app capture timing, speech pauses and simultaneous reconnects.** Check the stereo signal over two simulated hours of late and bunched packets, verify recovery and buffer limits, and exercise virtual cable reads across different block sizes. [`3486d37`](https://github.com/itzcaesar/OpenMix/commit/3486d3785d50aae00dfac2dad20c433b825c2236)

### Documentation

- **Explain routing presets, individual folds and restoring app isolation.** Show the send preview and mixed channel widths. Explain the latency tooltip, how to recover an app output, and when OpenMix leaves split playback alone. [`0e443e5`](https://github.com/itzcaesar/OpenMix/commit/0e443e547e346a90d2d59ed776c73b37f2f48a61)

## [1.0.7] - 2026-12-19

### Check all routing outlines after rendering and preview mixed column widths · [`125fcdd`](https://github.com/itzcaesar/OpenMix/commit/125fcddaf3d96760fb73e577df91d21c0a337ffa)

The desktop preview shows the solid and dashed borders beside individually folded channels. Pixel checks cover the surrounding gap and the entire central control area.

### Mixer changes

- **Preview routing presets, restore app isolation and fold individual channels.** Choose Gaming, Streaming, Podcast or Voice Call in the routing matrix. Review each strip's role and the proposed sends before applying a preset. Locked sends, protected routes, levels and device assignments stay untouched. [`b97163e`](https://github.com/itzcaesar/OpenMix/commit/b97163e6d1513d31ec2bcb1597673d488ecebbac)
- OpenMix checks for active apps playing on a different Windows output and offers to restore the assigned isolation device.
- Fold a single strip or bus from its menu. Unfolding the desk brings back your individual choices.
- Hover over LATENCY or BUS FX to see which processors and plug-ins add delay.
- Routing highlights now follow the outside of the channel without tinting the controls.

### Documentation

- **Show how to separate headphone, call and recording mixes.** A shared routing matrix covers presentations, streams, gaming and calls. The guide explains how to verify private audio stays off external mixes and how to record with OpenMix or OBS. NVIDIA remains a worked example. [`5b51d4a`](https://github.com/itzcaesar/OpenMix/commit/5b51d4a52337055b52e42e33f7c542265e122de6)
- **Document NVIDIA clips with separate game and microphone tracks.** Show how to share an isolation cable, include Discord on demand and leave music and browsing out of clips. Walk through the Windows and NVIDIA settings, check both tracks and diagnose duplicate game audio. [`c1cc4e9`](https://github.com/itzcaesar/OpenMix/commit/c1cc4e94aad9d91288d4fe6cc9dfaf2292bc1562)
- **Show how to protect mixer controls and run a preflight check.** The guide explains which edits each lock prevents, how the remote follows the desk and how to review devices, sends and recording storage before going live. [`6b612f9`](https://github.com/itzcaesar/OpenMix/commit/6b612f9ddb06d877145130b96d053e73d9eac3ac)

### Release tools

- **Keep both theme previews of routing presets and individually folded channels in CI.** [`9a7f3c0`](https://github.com/itzcaesar/OpenMix/commit/9a7f3c07ed499ecb55a9803a1568319986f1cc66)

## [1.0.6] - 2026-12-18

### Lock individual mixer controls and check the mix before going live · [`4d2e87c`](https://github.com/itzcaesar/OpenMix/commit/4d2e87cfb845332bca03fdcf04f7e0cb97594cdb)

Open Control locks from a strip or bus menu to protect faders, mutes, processing, routing and device assignments. Strips also offer input gain and solo locks.

- Locks stay with each channel across restarts and apply to desk edits and remote commands. Scene recall and global hotkeys remain available.
- Run Preflight from Setup, the recording menu, Audio health or Ctrl+K to check devices, muted inputs, routing and recording readiness.
- The check looks for duplicate playback using Windows routing evidence and checks recording storage in the background. It leaves audio settings and the mix unchanged.

### Documentation

- **Explain overlapping dropouts, memory readings and anonymous exports.** The guide covers virtual microphone timing, shortcut conflicts and how to recover an unreadable session. New screenshots show the export controls in Audio health. [`b3767a2`](https://github.com/itzcaesar/OpenMix/commit/b3767a240e9d2720f9c3f93255eb8d8c719ca985)

## [1.0.5] - 2026-12-18

### Protect session saves and catch low virtual mic buffers earlier · [`71d938f`](https://github.com/itzcaesar/OpenMix/commit/71d938f250f9007112fc219454b52682f141b391)

Virtual mic outputs correct repeated low readings earlier without increasing the buffer target or the drift limit.

- Audio health marks independent links with gaps within 50 ms, tracks sustained memory growth and exports a local text report without names, paths or audio.
- Hotkeys flag duplicate assignments, mixer shortcuts and Windows reservations while preserving push-to-talk.
- Desk meters redraw changed regions. Floating meters skip unchanged columns.
- OpenMix checks staged session files before replacement, preserves unreadable sessions and rejects truncated reset requests.
- Windows CI measures callback time, process CPU and signal delay against prior builds.

### Documentation

- **Document silence checks, device recovery and local audio history.** The guide shows how to follow a route on the desk, check a silent app and read the buffer measurements in Events. It explains which details stay on the computer and how to clear them. [`9af28b9`](https://github.com/itzcaesar/OpenMix/commit/9af28b93c49744d0fdd33874d0273925cbb78f67)

## [1.0.4] - 2026-12-18

### Keep device switches out of dropout reports · [`451384d`](https://github.com/itzcaesar/OpenMix/commit/451384dd046edaab405c0612d42fa45906a536a7)

OpenMix sets the driver counter baseline on the first audio block so a startup discontinuity stays out of the event list. A real gap on the very next block still counts.

- The Windows recovery worker now includes the COM declarations it needs. A simulated driver checks both sides of the switch.

### Mixer changes

- **Recover Windows devices in the background and explain silent routes.** OpenMix prepares WASAPI reconnects in the background and separates device changes from playback dropouts. Hover over a channel to follow its sends, then right-click and choose Why is this silent? to inspect the source, bus feeds and output. [`7b99674`](https://github.com/itzcaesar/OpenMix/commit/7b996743afa16877d8ae69f807d59c7d012f8557)
- Repeated dropouts share a notification with a live count and a View events button. An active Undo stays available.
- Audio health keeps the latest 100 events for seven days on this PC. For each affected link it records the buffer fill and target at the first underrun and overrun in each sampling interval.
- The mixer skips visual updates while minimized or in the tray. Recording, recovery, scene automation and remote controls stay active.
- Windows CI checks callback allocations and lock contention, device switching, stale reconnects, overlapping app changes and scene recalls.

### Documentation

- **Show how to trace a route, read dropout events and find a setting.** The Windows guide explains automatic capture recovery and processor resets with Undo. It walks through a browser send to headphones and shows how to check whether a call can hear it. [`a040606`](https://github.com/itzcaesar/OpenMix/commit/a0406063d2283ffd20396e4169d66071c920fdbe)

## [1.0.3] - 2026-12-18

### Follow the active monitor path and keep app recovery safe · [`85d41cd`](https://github.com/itzcaesar/OpenMix/commit/85d41cd91e355c87223b993f4043bfd54042af28)

Trace routes shows bus IDs alongside custom names, follows the alternate monitor pair and marks feeds paused by solo. A capture recovery now rechecks mute, stream activity and device timing before switching streams.

### Mixer changes

- **Recover stalled app captures and trace audio routes.** OpenMix checks Windows playback before restarting an individual app capture. You can follow a signal from its strip to an output, review recent dropouts and jump directly to a setting. [`8533451`](https://github.com/itzcaesar/OpenMix/commit/853345148ec45d11002bb7449ee2ee5629a007fc)
- Recovery requires three consecutive checks with Windows signal and no new packets. OpenMix keeps the original stream if it resumes or the replacement fails, and leaves the other apps on the strip alone.
- Audio health keeps the latest 100 events for the session, including the affected source, time and buffer details.
- Choose Trace routes in the routing matrix to inspect sends, protection, bus feeds and output devices without changing the mix.
- Search Settings by keyword and select a result to highlight its section. Right-click a built-in processor, voice pad or Processing header to reset it with Undo.
- The Windows test suite now simulates two hours of playback across sample-rate changes and reconnects, and checks recovery, event history and reset behavior.

### Documentation

- **Bring the launch layout back to the changelog.** Group the published changes by topic and keep each commit link next to the change it explains. [`8e9ed29`](https://github.com/itzcaesar/OpenMix/commit/8e9ed291c577ff6e73e13deb40f8c07aa21c9e14)
- **Document signal paths and audio recovery in the Windows guide.** The guide walks through a silent strip, restarting individual app captures, restoring settings and finding a working session backup. The download page links to the new packages. [`4c015df`](https://github.com/itzcaesar/OpenMix/commit/4c015df32f4896a6c2581b35ab7f6e6c105d58f8)

### Release tools

- **Group release notes under one headline.** The changelog uses a short introduction and linked bullets. Mixer changes appear first, with separate sections for testing, documentation and release tools. [`b55f69f`](https://github.com/itzcaesar/OpenMix/commit/b55f69f505d9944a64d1827478637a6575a40949)

## [1.0.2] - 2026-12-18

### Find audio dropouts and recover the mix · [`ce8f727`](https://github.com/itzcaesar/OpenMix/commit/ce8f7275c45ec9c394d35f3cce801f84af2e29be)

OpenMix 1.0.2 helps you find a silent source or restart a single Windows app capture while the rest of your mix keeps playing.

- **Dropout alerts.** See which app, input, bus or main device dropped audio. Repeated warnings are grouped so you can keep using **Undo**.
- **Signal paths.** Click the CPU meter and open **Signal paths** to check connection states, mutes, gate levels and sends. The view accounts for protected routes and direct monitoring. [`8c00b2b`](https://github.com/itzcaesar/OpenMix/commit/8c00b2be09256a76756c789881bfd8af436a4c91)

### Audio health and recovery

- Choose **Restart capture** in Audio Health to reconnect one app. Other apps on the same strip keep their volume and mute settings.
- Click **Copy diagnostics** to copy device names, routes, timing and dropout counts. Review the names before sharing.
- If a device or buffer change fails, click **Restore previous** in Audio settings. After Windows wakes, OpenMix checks the selected devices and app captures.

### Workspace and backups

- Reopen the mixer with its window position and scroll offsets restored. Audio Health remembers its last view and scroll position.
- Choose **Setup > Restore working session** to load one of five recent backups saved on clean exits with audio running. **Session history** keeps up to 20 timed autosaves separately.
- The [setup guide](https://itzcaesar.github.io/OpenMix/docs/getting-started/#choose-an-audio-device) shows how to choose an output, connect a separate USB mic and recover after unplugging a device. [`3b6df84`](https://github.com/itzcaesar/OpenMix/commit/3b6df842904f66cf50ad84ee2bd75c98dc236b6d)

### Playback stability

- A five-minute simulation checks that silence, clock drift and reconnects on one app leave another app’s audio aligned with a single-source reference. Buffer targets and processing delays are unchanged.

## [1.0.1] - 2026-12-18

### Choose your audio devices and open settings from notifications · [`904c329`](https://github.com/itzcaesar/OpenMix/commit/904c3294b659cbd79fb27a455f31b81d01d06c92)

OpenMix 1.0.1 puts you in control of which devices open and keeps setup warnings out of the way of your faders.

- **First launch.** Click **Choose audio device** at the bottom right or open **Audio settings** from the notification. The button stays highlighted until a device opens.
- **Saved devices.** OpenMix restores your selection by name. Changing drivers clears both selections. If a saved device disappears, audio stays offline until you reconnect it or choose another device.

### Mixer and monitoring

- A brief notification above the status bar replaces the full-width warning about separate microphone and output clocks. Open **Audio settings** directly from the notification.
- Faders use graphite caps throughout the mixer. The cream option has been removed.

### Documentation and updates

- Try routing four sources on the [homepage](https://itzcaesar.github.io/OpenMix/) or follow the README to keep games and music out of Discord. [`c2e3c2d`](https://github.com/itzcaesar/OpenMix/commit/c2e3c2d17edcccfca91cb182500d5314f0c6e0b4)
- The [installation guide](https://itzcaesar.github.io/OpenMix/docs/getting-started/#install) covers the Windows installer, portable ZIP, Stream Deck plugin and checksum verification. [`75554ad`](https://github.com/itzcaesar/OpenMix/commit/75554ad94fce47abd4f1e7ce27bf233b2dacf697)
- The changelog links changes to their commits and separates documentation updates from mixer changes. [`e960776`](https://github.com/itzcaesar/OpenMix/commit/e96077639f399ea7a8597dc5cba8df000135d3b1)
- GitHub now generates release notes from commit titles and descriptions, then updates both changelogs after publication. [`eee1e4e`](https://github.com/itzcaesar/OpenMix/commit/eee1e4ee5424284ea52ceb2566b79c27fca4a70d)

## [1.0.0] - 2026-12-18

### Simplify update checks and publish the official launch documentation · [`c273f6f`](https://github.com/itzcaesar/OpenMix/commit/c273f6fb9799b7db6e05c320c7f781786b20c122)

OpenMix 1.0.0 is the first official release for 64-bit Windows 10 (2004 or later) and Windows 11.

- **Update checks.** OpenMix compares major, minor and patch numbers in order. It checks GitHub for a stable release and uses the release feed if the main request fails. Both paths resolve the same installer, portable ZIP and checksums.
- **Installation and verification.** The [installation guide](https://itzcaesar.github.io/OpenMix/docs/getting-started/#install) covers the installer, portable ZIP and Stream Deck plugin. To check the installer, run `Get-FileHash .\OpenMix-1.0.0-setup.exe -Algorithm SHA256` in PowerShell and compare the result with the installer entry in `SHA256SUMS.txt`.

### Mixing and routing

- Group multiple Windows apps on a strip with independent volume and mute controls. Mix them alongside microphones, audio interfaces and desktop audio.
- Build separate mixes for headphones, calls and streams. Use **Never send to** to keep a source off a bus when switching scenes.
- Connect a virtual cable to a B bus to send a mix to an app that expects a microphone. Check the routing warnings if you hear an app twice.

### Processing and monitoring

- Reduce mic noise with RNNoise or DeepFilterNet, then adjust the gate, 16-band dynamic EQ, compressor, de-esser and limiter.
- Apply echo cancellation, analog saturation, pitch correction or voice effects. Add VST3 plugins on strips and buses and hide controls you rarely use.
- Click the CPU meter to open **Audio Health**. Review dropouts, device timing and buffer recommendations alongside the mixer’s latency readings.

### Recording and control

- Record a full mix or separate tracks, add markers with **Ctrl+Shift+M** and save recent audio with instant replay.
- Recall scenes, trigger soundboard pads and control levels with hotkeys, a phone or a Stream Deck. Press **Ctrl+K** to find an action.
