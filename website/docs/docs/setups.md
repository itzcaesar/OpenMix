# Setups & best practices

OpenMix doesn't have its own virtual audio driver yet (that's
[Phase 7](roadmap.md)). Until it does, other apps hear OpenMix through a
**virtual cable**: a pretend speaker (`CABLE Input`) wired to a pretend
microphone (`CABLE Output`). A bus plays into the speaker end, and Discord,
OBS or a game picks the microphone end.

This page covers how many cables you need, how to set them up, and
complete setups for the common jobs.

## How many cables do you need?

Getting sound **into** OpenMix needs no cables: microphones, **Application
audio** (one app), **All desktop audio (except OpenMix)** and **Windows
output (loopback)** all work on their own. Cables are only for getting a
mix **out** to another app as a microphone.

| What you want | Cables |
|---|---|
| Process your mic and hear everything on your headphones, record inside OpenMix | **0** |
| One app (Discord, Teams, a game) hears your processed mic | **1** |
| Discord and OBS get *different* mixes (for example music on stream but not in the call) | **2** |
| [NVIDIA clips with a separate mic track](nvidia.md) and optional Discord | **2** for the mic and game mixes, **1** spare output for isolation, optional desktop cable |
| Hear captured apps only through OpenMix (fader and mute control them) | **+1 spare output**, shared by all those apps |

Rules of thumb:

- **One cable per mix another app has to hear.** Each cable carries one
  B bus. The call mix and the stream mix are two mixes, so two cables.
- **A spare output for isolation can be anything nobody listens to:** a
  spare cable, or your monitor's HDMI/DisplayPort audio. One spare output
  holds every isolated app (see [App isolation](#hear-apps-only-through-openmix)).
- **OBS can skip its cable.** Point the stream bus at a spare physical
  output (such as monitor audio) and add it in OBS as an **Audio Output
  Capture**. That saves a cable, but you then need a different spare output
  for app isolation.
- **You don't need a cable for desktop audio any more.** Use **All desktop
  audio (except OpenMix - no cable needed)** on a strip. The old trick of
  setting Windows' default playback to a cable and capturing it on the
  **Virtual Cable** strip still works, but costs a cable.

### Where to get cables

- **VB-Audio Virtual Cable** (free) gives one cable: `CABLE Input` /
  `CABLE Output`.
- **VB-Audio Cable A+B** and **C+D** (donationware) add two more each.
- Other virtual cables (VAC, Hi-Fi Cable) work the same way.

**Use VB-Audio cables for B buses** (anything Discord, OBS or a game listens
to). A VB cable follows the pace OpenMix plays into it, so there is nothing to
drift. **Virtual Audio Cable (VAC)** runs its own timer instead, and its speed
can be more than 1% off 48 kHz once an app listens. OpenMix measures that and
follows it, but expect a few dropouts each time it starts. VAC is fine for
jobs where that doesn't matter, such as a loopback you capture on a strip or
the spare output for [app isolation](#hear-apps-only-through-openmix). If a
B bus does go into VAC:

- In the **VAC Control Panel**, set **Ms per int** to **1** for that cable. At
  the default it wakes up less often than OpenMix sends audio, and its own log
  warns *"Ms per int must be less than 1 ms"*.
- VAC only changes it while nothing has the cable open: quit OpenMix and the
  apps using it from their tray icons, click **Restart Audio Service**, then
  **Set**.

OpenMix lists a device as a cable when its name contains **cable**,
**VB-Audio**, **VoiceMeeter** or **virtual**. Windows adds the driver's name in
brackets (for example "Call (Virtual Audio Cable)"), so you can rename a VB or
VAC cable to anything.

## Setting up a cable

1. Install the cable as administrator, then restart Windows.
2. Open the Windows Sound panel (`Win + R`, `mmsys.cpl`). On **both** ends,
   `CABLE Input` under **Playback** and `CABLE Output` under **Recording**:
    - **Properties > Advanced:** set **48000 Hz** (24-bit, or 16-bit if
      that's the maximum), the same on both ends.
    - Untick **Allow applications to take exclusive control**.
    - Turn off **Audio Enhancements** and **Spatial sound**.
    - On `CABLE Output`, keep **Listen to this device** off.
3. Use your headphones or speakers for Windows' **default playback device**
   unless you capture desktop sounds through a dedicated cable. Keep the
   default separate from any cable a B bus plays into.
4. In OpenMix, open a **B** bus's output picker and choose `CABLE Input`.
   The picker lists cables first for B buses, and its tooltip names the
   other end to use.
5. In the other app, choose `CABLE Output` as the microphone.
6. Send strips to that bus with their **SENDS** keys.

To make games and apps that just use "the default mic" hear your mix,
set `CABLE Output` as Windows' **Default Device** and **Default
Communication Device** under **Recording**.

## Ready-made setups

### Headphones only (0 cables)

For cleaning up your voice and hearing everything in one place, or
recording inside OpenMix.

- **Input 1:** your mic. Turn on **NR**, set **HPF** to about 100 Hz.
- **Input 2:** **All desktop audio (except OpenMix)**, or one strip per app
  with **Application audio** if you want separate faders.
- **A1:** your headphones. Everything sends to A1.
- Record buses or strips with the [recorder](creator.md); no cable needed.

### Voice call: Discord, Teams, Zoom (1 cable)

- **Input 1:** your mic, sending to **A1** and **B1**. Turn on **Direct
  monitoring** in its menu if you want to hear yourself on A1 without the
  noise-removal delay.
- **Input 2:** music or a game, sending to **A1** (and **B1** too only if
  the call should hear it).
- **A1:** headphones. **B1:** `CABLE Input`.
- **In Discord:** Input Device = `CABLE Output`; Output Device = your
  headphones. Turn **off** Krisp, Noise Suppression, Echo Cancellation,
  Automatic Gain Control and Attenuation, so Discord doesn't process your
  already-processed mic a second time. Set Input Sensitivity manually
  (low), or let OpenMix's gate do the job.

### Streaming with OBS and a Discord call (2 cables + a spare output)

| Strip | Source | A1 (you) | B1 (call) | B2 (stream) |
|---|---|---|---|---|
| Mic | your mic | Direct monitoring | yes | yes |
| Game | Application audio, isolated | yes | no | yes |
| Music | Application audio, isolated | yes | optional | yes |
| Discord | Application audio (`Discord.exe`), isolated | yes | **no** | yes |

- **A1:** headphones. **B1:** `CABLE-A Input` (call). **B2:**
  `CABLE-B Input` (stream).
- **Discord:** Input Device = `CABLE-A Output`. The Discord strip must never
  reach B1, or your friends hear themselves. **Make a mix-minus for this
  caller on B1** in the Discord strip's menu sets this up for you.
- **OBS:** add an **Audio Input Capture** on `CABLE-B Output`. In **OBS
  Settings > Audio**, set every global Desktop Audio and Mic/Aux device to
  **Disabled**, or OBS records some sounds twice.
- **Isolation:** isolate the game, music and Discord strips onto your spare
  output (see below) so you hear them only through A1.
- To save the B2 cable, point B2 at your monitor's audio output and use an
  OBS **Audio Output Capture** on it instead. Then isolate apps onto a
  spare cable.

### NVIDIA Instant Replay with separate tracks

Send games and optional Discord chat to B2, your microphone to B1, and
music and browser audio to A1 only. The [NVIDIA clips guide](nvidia.md)
shows the routing matrix, the Windows Volume mixer settings and how to
hear both tracks during playback.

### Podcast or panel with several mics (0 or 1 cable)

- One strip per mic, each with **Automix** on, so the person talking stays
  loud and open mics don't add up.
- A remote guest on Discord or a call app: capture that app on a strip and
  **Make a mix-minus for this caller** on the bus that goes back to them.
- Record each strip as its own track with the recorder (no cable), and
  use one cable only if a call app needs to hear the room.

## Hear apps only through OpenMix

You can send your apps to **A1** for headphones and use **B1** as a
microphone output. That setup alone does not trigger **APP 2X**.

The warning appears when an app and OpenMix have active, unmuted Windows
playback sessions on the same output and the strip has an enabled path
to it. Hover over the input for the app, bus and device. Open **Mix Windows
apps** to check individual apps. Muted sends and blocked routes do not count.

OpenMix checks in the background about every two seconds. If Windows
cannot identify the session or the device name is ambiguous, the warning
stays off. The check identifies overlapping routes. It cannot tell whether
a particular sound is audible.

If you hear a second copy, mute the strip briefly while the app plays. If
you still hear it directly, keep your A1 send and choose **Isolate app's
own output** in the source menu. Pick a spare output that no one listens
to. Keep any cable used for your microphone output free of app audio.
OpenMix picks a free cable automatically when it can.

- Any unused output works: a spare cable, or monitor HDMI/DisplayPort
  audio with no speakers attached.
- One spare output can hold every isolated app.
- Outputs OpenMix plays into are greyed out (isolating there would mix the
  app into that bus).

## Avoid feedback, echo and doubles

- **Never capture a device a bus plays into.** OpenMix greys those out in
  the source pickers, because the sound would loop forever.
- **Don't make a cable both a B bus and Windows' default playback.** Your
  whole desktop would go into that bus behind OpenMix's back.
- **Keep "Listen to this device" off** on mics and cables. Hear yourself
  on A1 instead (with Direct monitoring for the lowest delay).
- **Don't run two mixers on the same devices.** If VoiceMeeter is installed,
  it's fine to use its virtual inputs as cables, but close the VoiceMeeter
  app itself.
- **One noise remover per voice.** Turn off Windows' mic effects and the
  call app's noise suppression when OpenMix's **NR** is on.
- **Use 48 kHz everywhere.** OpenMix, OBS and Discord all run at 48 kHz, so
  matching rates on your headphones, mic and cables avoids resampling.

## Keep latency low

- Click a strip's **LATENCY** readout to see where its delay comes from
  (see [Lowering latency](troubleshooting.md#lowering-latency)).
- Every cable or extra device runs on its own clock, so OpenMix keeps a
  small sync buffer for it. Leave **Low-latency mode for extra devices &
  app capture** on in **Settings > Audio & Recording** (the default) and the buffer
  settles at the smallest size your device handles.
- Hear your own voice on A1 with **Direct monitoring**, never through
  Discord or OBS.
- Use ASIO or `WASAPI Low-Lat` with a small buffer (128 to 256 samples)
  on your main device.
