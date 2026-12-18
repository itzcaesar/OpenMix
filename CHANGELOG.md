# Changelog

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
