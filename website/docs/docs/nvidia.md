# NVIDIA clips with a separate mic track

Hear your game, music and browser in your headphones. Save the game and
optionally your Discord call on **Track 1** of an NVIDIA Instant Replay clip.
Keep your processed mic on **Track 2** so you can adjust it later.

Start with the [separate mixes guide](routing.md) and its
[routing matrix](routing.md#set-the-routing-matrix). In this example
**B1** sends only your microphone to **CABLE-B Input**. **B2** sends games
and optional Discord audio to **CABLE-C Input**. Keep the game itself
[isolated on D](routing.md#isolate-the-apps) to avoid **APP 2X**.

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
