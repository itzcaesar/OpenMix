# OpenMix

Mix apps, microphones and devices on Windows. Use one strip for each source
or group several apps together. Send a different mix to your headphones,
your stream and your call.

![The OpenMix desk: four input strips (Mic on an audio interface, Spotify, a game and Discord) and three buses (Phones, Stream, Call), with live meters, loudness readings and analysers.](../assets/openmix-desk.png){ .desk-shot width="1044" height="916" }

This guide covers **OpenMix 1.0.7**, built from [`9a7f3c0`](https://github.com/itzcaesar/OpenMix/commit/9a7f3c07ed499ecb55a9803a1568319986f1cc66). OpenMix is
written in C++20 with JUCE 9 and licensed under the GNU AGPLv3.

- **Latest release:** [`v1.0.7` on GitHub Releases](https://github.com/itzcaesar/OpenMix/releases/latest)
  (`OpenMix-1.0.7-setup.exe` installer and `OpenMix-windows-x64.zip` portable bundle)

## Quick start: mic to Discord, music to your headphones

1. Click **Choose audio device** at the bottom right (or **Setup > Audio device**).
   Select your driver and choose your headphones under **Output**. Leave
   **Input** at **`<none>`** if your mic is a separate Windows device.
2. On **Input 1**, open the source picker and choose your mic. Switch on
   **NR** to remove background noise, and turn **HPF** up to about 100 Hz.
3. On **Input 2**, choose **Mix Windows apps > Add app** and pick Spotify or a game.
4. Bus **A1** is what you hear: point its output at your headphones.
5. Bus **B1** is for apps that need a microphone: point it at a virtual
   cable (for example VB-Audio's "CABLE Input"), then pick the cable's
   other end ("CABLE Output") as the microphone in Discord or OBS.
   [Setups & best practices](setups.md) shows how many cables you need.
6. On each strip, the **SENDS** keys decide where it goes and the knobs
   beside them how loud: mic on A1 and B1, music on A1 only (or on B1 too,
   if the call should hear it).

Check the result in **Mixer > Routing matrix > Trace routes**. Select a
strip, then click a bus to follow its feeds. [Learn how to trace a route](buses.md#trace-a-route).

Everything is saved automatically.

## Find your way

| You want to | Read |
|---|---|
| Install it, build it, make a first mix | [Getting started](getting-started.md) |
| Know how many virtual cables you need, set up Discord, OBS or a podcast | [Setups & best practices](setups.md) |
| Choose what you, callers and recordings hear | [Separate mixes](routing.md) |
| Preview a starting mix for gaming, streaming, podcasts or calls | [Routing presets](buses.md#routing-presets) |
| Save space on the desk | [Fold one strip or bus](interface.md#fold-one-strip-or-bus) |
| Restore an app that switched Windows outputs | [Restore app isolation](strips.md#restore-app-isolation) |
| Protect a fader, send or device assignment | [Control locks](interface.md#lock-individual-controls) |
| Check your mic, routes and recording setup before going live | [Preflight check](troubleshooting.md#preflight-check) |
| Pick sources, clean up a voice, set sends | [Strips & voice processing](strips.md) |
| Route to headphones, OBS and Discord | [Buses & outputs](buses.md) |
| Use Pitch Correction, Voice Changer & VST3 plugins | [Plugins](plugins.md) |
| Control it from a phone or browser on your LAN | [Phone remote](remote.md) |
| Switch mixes, use hotkeys, record, play sounds | [Scenes, hotkeys & creator tools](creator.md) |
| Understand the layout, collapsible sections and themes | [Interface & themes](interface.md) |
| Check the limits before going live | [Troubleshooting & known limits](troubleshooting.md) |
| See what changed in 1.0.7 or what's planned next | [Changelog](changelog.md) · [Roadmap](roadmap.md) |

## Download

Get `OpenMix-1.0.7-setup.exe` or `OpenMix-windows-x64.zip` from the
[latest release](https://github.com/itzcaesar/OpenMix/releases/latest).
The [installation guide](getting-started.md#install) explains how to check the
download and install the optional Stream Deck plugin.
