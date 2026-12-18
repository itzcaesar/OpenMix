# Separate mixes for headphones, calls and recordings

You can listen to music while presenting a demo, let colleagues hear your
mic, and record the demo without the music. Give each destination its own
bus. Use the strip sends to choose who hears each source.

Start with **A1** for your headphones and **B1** for your call. Add **B2**
when the recording or stream needs a different mix. Several apps can
listen to the same bus if they need the same audio.

## Assign the outputs

For an external call and recorder, this example uses two dedicated
VB-Audio cables, a shared spare output for isolation and an optional
desktop cable. Match each role to a device on your system. Cable letters
and bus names are examples.

| Role | Where to send audio | What it carries |
|---|---|---|
| A1 · Output | Headphones or IEMs | Everything you want to hear |
| B1 · Microphone OUT | `CABLE-B Input` | Your processed mic for calls and recording |
| B2 · Capture OUT | `CABLE-C Input` | Selected apps for a recording or stream |
| App isolation | `CABLE-D Input` or a spare output | Direct playback from the apps you capture individually |
| Optional desktop mix | `CABLE-A Input` as Windows default | Remaining desktop sounds on the Master strip |

Select your headphones in **Setup > Audio device** and use the main output
pair for A1. Assign the two B buses to their devices. A bus plays into
**Cable Input**. In the receiving app, select the matching **Cable Output**
as the recording device.

For separate control of desktop sounds, choose Cable A on the pinned
**Virtual Cable** strip (called **Master** here).
You can skip Cable A and the Master row if you already use headphones as
your Windows default. Keep the B1 and B2 cables dedicated to OpenMix.

## Isolate the apps

1. Give each source that needs different sends its own strip. Open the
   source picker and choose **Mix Windows apps > Add app**. You can group
   several games or presentation apps on one strip if they share a fader
   and sends. Keep private browser audio on a separate strip.
2. In the **Windows apps** popup, click **Isolate…** at the bottom right,
   below **Remove**. Choose **CABLE-D Input**. Repeat for each app strip.
3. Add your call app on its own strip and isolate it to D too. In the
   call app, select **CABLE-B Output** as the mic. If the app overrides
   Windows playback, set its speaker device to **CABLE-D Input**.

**Why one cable works.** Windows mixes the direct app outputs on D.
OpenMix captures each app by process, so the strips keep independent
faders and sends. Leave D unmonitored and avoid adding it as a loopback
or device input. Capturing the whole cable would bring all those apps
back together. Two tabs in the same captured browser can share a strip.
Use a different app for private audio if you share the browser.

## Set the routing matrix

Open **Mixer > Routing matrix**. Turn on the sends marked **On** and
leave the bus-to-bus rows at the bottom off.

For a starting point, choose [Presets > Gaming](buses.md#routing-presets).
Assign your browser and music strips the **Private** role. After applying,
turn on the call strip's B2 send if you want to include callers.

| Strip | A1 · Headphones | B1 · Call | B2 · Capture |
|---|:---:|:---:|:---:|
| Master (desktop) | **On** | Off | Off |
| Microphone IN | Off | **On** | Off |
| Browser | **On** | Off | Off |
| Music | **On** | Off | Off |
| Demo or game | **On** | Off | **On** |
| Call (Discord, Teams or Zoom) | **On** | Off | Optional |

- **Include callers** by turning on the call strip's B2 send. Leave B1
  off on that strip to prevent echo. This is called a mix-minus.
- **Share a demo in a call** by enabling the demo strip's B1 send too.
  This also puts the demo on every recording that uses B1. If you need
  a clean mic track, keep B1 mic-only and create a separate call bus.
  Send the mic and demo to that bus, leave the caller off it, and select
  its cable as the call app's mic.
- **Keep music and browsing private** across scene changes. Right-click
  their B1 and B2 cells to enable [routing protection](buses.md#routing-protection).
  Protect the call strip from B1 the same way.
- **Keep the mic track clean.** Check the soundboard and media player
  sends too. Anything sent to B1 can reach both your call and the recorder.

## Choose how to record

**A bus is a mix.** Your recording app decides which tracks contain that
mix. Use the same matrix with any of these workflows.

- **One input for a stream or recording.** Enable the mic's B2 send and
  select **CABLE-C Output** in the receiving app. Leave its extra mic
  and desktop capture sources off to avoid doubling.
- **Separate mic and app tracks.** Leave the mic off B2. Capture
  **CABLE-B Output** and **CABLE-C Output** as separate sources.
  In [OBS Advanced Audio Properties](https://obsproject.com/kb/multiple-audio-track-recording-guide),
  put both on track 1 for playback, mic alone on track 2 and apps alone
  on track 3. Enable all three recording tracks in **Settings > Output**.
  For a game overlay, see the [NVIDIA Instant Replay example](nvidia.md).
- **Record inside OpenMix.** The [recorder](creator.md#recording-and-replay)
  can save individual strips and buses without an external recording
  cable. Check which files you share. A private strip can have its own
  recording even when its B2 send is off.

## Check what each destination hears

1. Run [Preflight](troubleshooting.md#preflight-check) with the apps open.
   In **Mixer > Routing matrix**, use [Trace routes](buses.md#trace-a-route)
   to check direct sends and bus feeds.
2. Play a harmless test sound from the private music or browser strip.
   You should hear it on A1 alone. Check the call's input meter and a
   short recording. A recorder that also captures the desktop can bypass
   the matrix.
3. Speak, then play the demo or game. Listen to each recorded track.
   Briefly turn off the app strip's B2 send. Its sound should disappear
   from the capture while you still hear it on A1. Restore the send.

**APP 2X on B2?** Windows may be playing the app directly to Cable C while
OpenMix also sends it there. **MON** selects where you listen to soloed
strips. Both paths can reach a recorder even with **MON** off. Check the app's
Windows output and its own playback and voice settings while it runs.
Move direct app playback to D and leave B2 on C. Repeat this check when
an app that was closed during setup starts playing.
