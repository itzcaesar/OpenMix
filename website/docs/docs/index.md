# OpenMix

A free, open-source audio mixer for Windows. Put your mic, other devices,
single apps (Spotify, a game, Discord) or everything an output device plays
on their own strips, clean them up, and send a separate mix to your
headphones, the stream and the call.

![The OpenMix desk: four input strips (Mic on an audio interface, Spotify, a game and Discord) and three buses (Phones, Stream, Call), with live meters, loudness readings and analysers.](../assets/openmix-desk.png){ .desk-shot width="1044" height="916" }

This wiki covers **OpenMix 0.2.64**. OpenMix is
written in C++20 with JUCE 9 and licensed under the GNU AGPLv3.

- **Latest release:** [`v0.2.64` on GitHub Releases](https://github.com/itzcaesar/OpenMix/releases/latest)
  (`OpenMix-0.2.64-setup.exe` installer and `OpenMix-windows-x64.zip` portable bundle)

## Quick start: mic to Discord, music to your headphones

1. Click the **device readout** on the right of the bottom bar (or
   **Setup > Audio device**) and choose your audio device. ASIO gives the
   lowest latency; Windows Audio works with anything.
2. On **Input 1**, open the source picker and choose your mic. Switch on
   **NR** to remove background noise, and turn **HPF** up to about 100 Hz.
3. On **Input 2**, choose **Application audio** and pick Spotify or a game.
4. Bus **A1** is what you hear: point its output at your headphones.
5. Bus **B1** is for apps that need a microphone: point it at a virtual
   cable (for example VB-Audio's "CABLE Input"), then pick the cable's
   other end ("CABLE Output") as the microphone in Discord or OBS.
   [Setups & best practices](setups.md) shows how many cables you need.
6. On each strip, the **SENDS** keys decide where it goes and the knobs
   beside them how loud: mic on A1 and B1, music on A1 only (or on B1 too,
   if the call should hear it).

Everything is saved automatically.

## Find your way

| You want to | Read |
|---|---|
| Install it, build it, make a first mix | [Getting started](getting-started.md) |
| Know how many virtual cables you need, set up Discord, OBS or a podcast | [Setups & best practices](setups.md) |
| Pick sources, clean up a voice, set sends | [Strips & voice processing](strips.md) |
| Route to headphones, OBS and Discord | [Buses & outputs](buses.md) |
| Use Pitch Correction, Voice Changer & VST3 plugins | [Plugins](plugins.md) |
| Control it from a phone or browser on your LAN | [Phone remote](remote.md) |
| Switch mixes, use hotkeys, record, play sounds | [Scenes, hotkeys & creator tools](creator.md) |
| Understand the layout, collapsible sections and themes | [Interface & themes](interface.md) |
| Check the limits before going live | [Troubleshooting & known limits](troubleshooting.md) |
| See what changed in 0.2.64 or what's planned next | [Changelog](changelog.md) · [Roadmap](roadmap.md) |

## Download

Download the Windows installer (`OpenMix-0.2.64-setup.exe`) or portable zip
(`OpenMix-windows-x64.zip`) straight from the
[latest release page](https://github.com/itzcaesar/OpenMix/releases/latest), or
browse past versions under
[all releases](https://github.com/itzcaesar/OpenMix/releases). (Unpublished CI
builds from `main` are also available under
[Actions](https://github.com/itzcaesar/OpenMix/actions).)
