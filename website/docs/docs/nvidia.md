# NVIDIA clips with a separate mic track

Hear your game, music and browser in your headphones. Save the game and
optionally your Discord call on **Track 1** of an NVIDIA Instant Replay clip.
Keep your processed mic on **Track 2** so you can adjust it later.

## Assign the outputs

This example uses four VB-Audio cables. The letters are examples. If your
devices have different names, follow the roles in the table. OpenMix bus
names such as **Capture OUT** are labels you can choose.

| Role | Where to send audio | What it carries |
|---|---|---|
| A1 · Output | Headphones or IEMs | Everything you want to hear |
| B1 · Microphone OUT | `CABLE-B Input` | Your processed mic for NVIDIA and Discord |
| B2 · Capture OUT | `CABLE-C Input` | The mix NVIDIA records as system sounds |
| Windows default playback | `CABLE-A Input` | Other desktop sounds, heard through the Master strip |
| App isolation | `CABLE-D Input` | Direct Windows playback of the apps you capture individually |

Select your headphones in **Setup > Audio device** and use the main output
pair for A1. Assign the two B buses to their devices. For desktop sounds,
choose Cable A on the pinned **Virtual Cable** strip (called **Master** here).
You can skip Cable A and the Master row if you already use headphones as
your Windows default. Keep the B1 and B2 cables dedicated to OpenMix.

## Isolate the apps

1. Create separate strips for Games, Browser and Spotify. Open each source
   picker and choose **Mix Windows apps > Add app**. Games can hold several
   games that share a fader and sends.
2. In the **Windows apps** popup, click **Isolate…** at the bottom right,
   below **Remove**. Choose **CABLE-D Input**. Repeat for each app strip.
3. For Discord, add a separate strip for `Discord.exe` and isolate it to D
   too. In Discord's **Voice & Video** settings, select **CABLE-B Output**
   for input. If Discord has an explicit playback device, set it to
   **CABLE-D Input** so the call follows the same path.

**Why one cable works.** Windows mixes the direct app outputs on D.
OpenMix captures each app by process, so the strips keep independent
faders and sends. Leave D unmonitored and avoid adding it as a loopback
or device input. Capturing the whole cable would bring all those apps
back together.

## Set the routing matrix

Open **Mixer > Routing matrix**. Turn on the sends marked **On** and
leave the bus-to-bus rows at the bottom off.

| Strip | A1 · Headphones | B1 · Mic | B2 · Clips |
|---|:---:|:---:|:---:|
| Master (desktop) | **On** | Off | Off |
| Microphone IN | Off | **On** | Off |
| Browser | **On** | Off | Off |
| Spotify | **On** | Off | Off |
| Games | **On** | Off | **On** |
| Discord | **On** | Off | Optional |

- **Include friends** by turning on Discord's B2 send. Switch it off for
  game-only clips. Keep Discord off B1 so callers never hear themselves.
- **Keep music and browsing private** across scene changes. Right-click
  their B1 and B2 cells to enable [routing protection](buses.md#routing-protection).
  Protect Discord from B1 the same way.
- **Keep the mic track clean.** Check the soundboard and media player
  sends too. Anything sent to B1 can reach both your call and Track 2.

## Set up NVIDIA Instant Replay

1. Press **Alt+Z** and start Instant Replay. Open **Windows Settings >
   System > Sound > Volume mixer**. If **NVIDIA Container** is missing,
   start a short recording and check again.
2. Expand **NVIDIA Container**. Set its **Output device** to **CABLE-C Input**
   and **Input device** to **CABLE-B Output**. Leave the Windows default
   playback device alone.
3. In **Alt+Z > Settings > Audio**, turn up **System sounds**, choose
   **CABLE-B Output** as the microphone source and select
   [separate audio tracks](https://www.nvidia.com/en-us/geforce/news/nvidia-app-download-and-features/).
   In the overlay's **Microphone** menu, choose **Always on** for the test.
4. Restart Instant Replay if it was running when you changed devices.
   Save any wanted footage first.

The Windows output override worked in this setup. NVIDIA versions and
device changes can affect which output gets recorded. Verify it with a
fresh clip before relying on it.

## Test both tracks

Make a short recording. Play music or browser audio alone, then pause it and play the game.
Speak while the game is audible. If you included Discord, have a friend
speak too. Play each track separately in an editor.

| Listen for | Expected result |
|---|---|
| Music or browser audio alone | Audible in A1 and absent from both tracks |
| Game or an included Discord call | Track 1, **System sounds** |
| Your voice | Track 2, **Microphone** |

**Can't hear the mic in NVIDIA Gallery?** Gallery may play just one track.
Check **Microphone** in an editor before changing the mix. If that track
is silent, check the B1 meter while speaking and confirm the overlay mic
is on. To hear both tracks together without changing the file, use
[mpv](https://mpv.io/manual/master/) with the clip's path in PowerShell.

```powershell
mpv --lavfi-complex="[aid1][aid2]amix[ao]" "clip.mp4"
```

**APP 2X on B2?** The app may be playing directly to Cable C while OpenMix
also sends it there. This can double the recorded sound even with **MON**
off on B2. Check the app's Windows output and any in-game voice device
while it plays. Move the app to D and keep NVIDIA Container on C.
Use [Trace routes](buses.md#trace-a-route) to check the OpenMix sends.
For a final test, turn off the Games B2 send briefly. The game should
disappear from the recording while you still hear it on A1. Turn B2
back on after the test.
