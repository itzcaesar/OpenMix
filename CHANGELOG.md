# Changelog

## [1.0.1] - 2026-12-18

### Let users choose their audio devices and move setup warnings into toasts · [`904c329`](https://github.com/itzcaesar/OpenMix/commit/904c3294b659cbd79fb27a455f31b81d01d06c92)

OpenMix waits for you to choose an output on first launch and after a driver change. It restores saved devices by name and leaves audio offline if a device disappears. Click the highlighted Choose audio device button or open Audio settings from the notification.

A short notification above the status bar replaces the warning banner for separate microphone and output clocks. Faders use the standard graphite caps, and the cream option has been removed.

### Generate release changelogs from commit titles and descriptions · [`eee1e4e`](https://github.com/itzcaesar/OpenMix/commit/eee1e4ee5424284ea52ceb2566b79c27fca4a70d)

Use the tested tag to collect changes since the last published release. Reuse those notes on GitHub and update both changelogs and the website when the release succeeds.

### Expand the changelog from the official launch onward · [`e960776`](https://github.com/itzcaesar/OpenMix/commit/e96077639f399ea7a8597dc5cba8df000135d3b1)

Link commit titles to the changes they describe, separate website updates from the shipped mixer, and remove the obsolete history page and navigation links.

### Documentation updates

#### Redesign the OpenMix homepage and README · [`c2e3c2d`](https://github.com/itzcaesar/OpenMix/commit/c2e3c2d17edcccfca91cb182500d5314f0c6e0b4)

The homepage lets you try routing four sources to headphones, a stream and a call without changing Windows audio. Switch between light and dark mixer views, explore the controls and open full-size screenshots. The README walks through a setup that keeps game audio and music out of Discord.

#### Clarify Windows downloads · [`75554ad`](https://github.com/itzcaesar/OpenMix/commit/75554ad94fce47abd4f1e7ce27bf233b2dacf697)

The [installation guide](https://itzcaesar.github.io/OpenMix/docs/getting-started/#install) explains when to choose the installer or portable ZIP, how to install the Stream Deck plugin and how to verify a download with PowerShell.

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
