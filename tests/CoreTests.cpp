// Core DSP / real-time tests. Plain C++, no JUCE: build target OpenMixCoreTests, run with ctest.

#include "dsp/AudioSafety.h"
#include "dsp/Biquad.h"
#include "engine/ClockBridge.h"
#include "engine/AppPacketStream.h"
#include "engine/CpuMeter.h"
#include "engine/StripLogic.h"
#include "dsp/DelayLine.h"
#include "dsp/EqBands.h"
#include "dsp/Dynamics.h"
#include "dsp/Denoiser.h"
#include "dsp/Loudness.h"
#include "dsp/Metering.h"
#include "dsp/TruePeak.h"
#include "dsp/Reverb.h"
#include "dsp/VoiceChanger.h"
#include "dsp/AnalogSaturation.h"
#include "dsp/AcousticEcho.h"
#include "dsp/Automix.h"
#include "../driver/shared/OpenMixDriverABI.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <thread>
#include <vector>

static int failures = 0;

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        if (! (cond)) {                                                     \
            ++failures;                                                     \
            std::printf ("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #cond); \
            std::printf (__VA_ARGS__);                                      \
            std::printf ("\n");                                             \
        }                                                                   \
    } while (false)

static void run (const char* name, const std::function<void()>& test)
{
    const int before = failures;
    test();
    std::printf ("%s %s\n", failures == before ? "[ ok ]" : "[FAIL]", name);
}

// Deterministic pseudo-random numbers in [-1, 1]
struct Lcg
{
    uint32_t state = 12345;
    double next() { state = state * 1664525u + 1013904223u; return (state >> 8) / double (1u << 23) - 1.0; }
};

//==============================================================================
// Clock bridge simulation: a writer and a reader running on different (drifting, jittery)
// clocks, interleaved in simulated time like two real device threads.
struct BridgeResult
{
    int underrunsAfterWarmup = 0;
    int overruns = 0;
    std::vector<float> output;   // reader output after warm-up (left channel)
};

static BridgeResult simulateBridge (double writerNominal, double writerActual, int writerBlock,
                                    double readerRate, int readerBlock, double seconds,
                                    double jitterMs, double toneHz, bool keepAudio = true)
{
    ClockBridge bridge;
    BridgeResult result;
    Lcg rng;

    std::vector<float> wl ((size_t) writerBlock), wr ((size_t) writerBlock);
    std::vector<float> rl ((size_t) readerBlock), rr ((size_t) readerBlock);

    double writerSched = 0.0, readerSched = 0.0, phase = 0.0;
    double nextWriter = 0.0, nextReader = 0.0;
    const double warmup = 1.0;
    int underrunsAtWarmup = -1;

    while (std::min (nextWriter, nextReader) < seconds)
    {
        if (nextWriter <= nextReader)
        {
            for (int i = 0; i < writerBlock; ++i)
            {
                // The tone is generated at the writer's *actual* rate, as real hardware would.
                wl[(size_t) i] = wr[(size_t) i] = (float) std::sin (phase);
                phase += 2.0 * std::numbers::pi * toneHz / writerActual;
            }
            const float* chans[2] { wl.data(), wr.data() };
            bridge.write (chans, 2, writerBlock, writerNominal);

            writerSched += writerBlock / writerActual;
            nextWriter = writerSched + rng.next() * jitterMs * 0.001;
        }
        else
        {
            bridge.read (rl.data(), rr.data(), readerBlock, readerRate);

            if (nextReader >= warmup)
            {
                if (underrunsAtWarmup < 0)
                    underrunsAtWarmup = bridge.underruns.load();
                if (keepAudio) result.output.insert (result.output.end(), rl.begin(), rl.end());
            }

            readerSched += readerBlock / readerRate;
            nextReader = readerSched + rng.next() * jitterMs * 0.001;
        }
    }

    result.underrunsAfterWarmup = bridge.underruns.load() - std::max (0, underrunsAtWarmup);
    result.overruns = bridge.overruns.load();
    return result;
}

static int countZeroCrossings (const std::vector<float>& x, size_t from)
{
    int n = 0;
    for (size_t i = from + 1; i < x.size(); ++i)
        if ((x[i - 1] < 0.0f) != (x[i] < 0.0f))
            ++n;
    return n;
}

static double rms (const std::vector<float>& x, size_t from)
{
    double s = 0.0;
    for (size_t i = from; i < x.size(); ++i)
        s += (double) x[i] * x[i];
    return std::sqrt (s / double (x.size() - from));
}

//==============================================================================
int main()
{
    std::printf ("OpenMix core tests\n");

    run ("Acoustic echo: align delayed playback, reduce reflections and keep near speech", []
    {
        for (const int rate : { 44100, 48000 })
        {
            omx::AcousticEcho echo;
            echo.prepare (rate, 256);
            const int lag = rate * 47 / 1000;
            std::vector<float> playback ((size_t) rate * 2);
            uint32_t seed = 9383;
            for (auto& sample : playback)
            {
                seed = seed * 1664525u + 1013904223u;
                sample = ((float) (seed >> 8) / 16777216.0f - 0.5f) * 0.42f;
            }
            float mic[256] {}, nearVoice[256] {};
            double raw = 0, residual = 0, voice = 0, distortion = 0;
            for (int pos = 0; pos < rate * 2;)
            {
                const int n = std::min ((pos % 3 == 0 ? 127 : 256), rate * 2 - pos);
                for (int i = 0; i < n; ++i)
                {
                    const int t = pos + i;
                    const float reflected = t <= lag + 97 ? 0.0f
                        : 0.5f * playback[(size_t) (t - lag)] + 0.15f * playback[(size_t) (t - lag - 97)];
                    nearVoice[i] = t > rate * 3 / 2 ? 0.22f * std::sin (0.09f * t) : 0.0f;
                    mic[i] = reflected + nearVoice[i];
                    if (t > rate && t <= rate * 3 / 2) raw += reflected * reflected;
                }
                echo.process (mic, n, 1.0f);
                echo.pushSpeaker (playback.data() + pos, playback.data() + pos, n);
                for (int i = 0; i < n; ++i)
                {
                    const int t = pos + i;
                    if (t > rate && t <= rate * 3 / 2) residual += mic[i] * mic[i];
                    if (t > rate * 3 / 2)
                    {
                        voice += nearVoice[i] * nearVoice[i];
                        distortion += (mic[i] - nearVoice[i]) * (mic[i] - nearVoice[i]);
                    }
                }
                pos += n;
            }
            CHECK (raw > 0 && residual < 0.02 * raw, "echo residual %.6f of %.6f at %d", residual, raw, rate);
            CHECK (distortion < voice * 0.1, "near speech distorted %.6f vs %.6f", distortion, voice);
            echo.reset();
            for (float& x : mic) x = 0.17f;
            echo.process (mic, 256, 1.0f);
            CHECK (echo.delayMs() == -1 && mic[0] == 0.17f && mic[255] == 0.17f, "stale reference after reset");
        }
    });

    run ("Analog saturation: dry identity, distinct curves, no channel bleed or runaway DC", []
    {
        std::array<float, 3> values {};
        for (int style = 0; style < 3; ++style)
        {
            omx::AnalogSaturation sat;
            sat.prepare (48000);
            float left[128] {}, right[128] {};
            left[0] = 0.53f;
            sat.process (left, nullptr, 128, style, 18, 0, 0, 0);
            CHECK (left[0] == 0.53f, "zero mix changed the dry signal");
            sat.reset();
            for (int j = 0; j < 100; ++j)
            {
                for (auto& x : left) x = 0.71f;
                sat.process (left, right, 128, style, 18, 0, 100, 0);
                if (j == 0) values[(size_t) style] = left[0];
                CHECK (right[41] == 0.0f && std::isfinite (left[41]), "channel bleed or invalid sample");
            }
            CHECK (std::abs (left[127]) < 0.001f, "DC blocker did not settle");
        }
        CHECK (std::abs (values[0] - values[1]) > 0.001f && std::abs (values[1] - values[2]) > 0.001f
            && std::abs (values[2] - values[0]) > 0.001f, "identical saturation styles");
    });

    run ("ClockBridge: idle silence and isolated large packets do not permanently increase delay", []
    {
        ClockBridge bridge (32768, true);
        float l[1152] {}, r[1152] {}, input[1152] {};
        const float* data[] { input, input };
        for (int i = 0; i < 8000; ++i)
        {
            int n = i == 3000 || i == 6800 ? 1152 : 128;
            bridge.write (data, 2, n, 48000, i == 6800);
            for (int j = 0; j < n; j += 128) bridge.read (l, r, 128, 48000);
            if (i == 3000) CHECK (bridge.getWriterBlock() == 1152, "missed real peak");
        }
        CHECK (bridge.getWriterBlock() == 128 && bridge.getDelayMs() < 10.0, "delay stuck after burst");
    });

    run ("ClockBridge: idle app timer gaps preserve the first signal and do not train the clock", []
    {
        for (int n : { 64, 128, 480 })
        {
            ClockBridge bridge (32768, true);
            float input[480] {}, l[480], r[480];
            const float* data[] { input, input };
            for (int i = 0; i < 600; ++i)
            {
                // Synthetic silence can arrive in a batch after a 30 ms timer gap.
                if (i % 3 == 0)
                    for (int j = 0; j < 3; ++j)
                        bridge.write (data, 2, 480, 48000, true);
                for (int k = i * 480 / n; k < (i + 1) * 480 / n; ++k)
                    bridge.read (l, r, n, 48000);
            }
            CHECK (bridge.underruns == 0 && bridge.overruns == 0, "idle timer caused an xrun at %d", n);
            CHECK (bridge.getWriterBlock() == 0 && bridge.getAppliedRatio() == 1.0f, "timer trained clock");
            std::fill_n (input, 480, 0.25f);
            for (int i = 0; i < 100; ++i)
            {
                bridge.write (data, 2, 480, 48000);
                for (int k = i * 480 / n; k < (i + 1) * 480 / n; ++k)
                {
                    bridge.read (l, r, n, 48000);
                    if (i > 3)
                        CHECK (l[0] > 0.2f && r[0] > 0.2f, "missing real signal after idle at %d", n);
                }
            }
            CHECK (bridge.getDelayMs() < 26 && bridge.underruns == 0, "idle inflated delay at %d", n);
            for (int i = 0; i < 64; ++i)
                bridge.read (l, r, n, 48000);
            CHECK (bridge.underruns > 0, "real starvation must still be reported");
        }
    });

    run ("ClockBridge: a paused app drains its partial block without increasing latency", []
    {
        for (int n : { 64, 128, 480 })
        {
            ClockBridge bridge (32768, true);
            float input[480] {}, l[480], r[480];
            const float* data[] { input, input };
            bridge.write (data, 2, 192, 48000, true);
            int attack = 0, tail = 0;
            // 1 second of audio, then a 30 ms wait for the idle timer.
            for (int i = 0; i < 110; ++i)
            {
                std::fill_n (input, 480, 0.0f);
                if (i == 0) std::fill_n (input + 80, 64, 0.8f);
                if (i == 99) std::fill_n (input + 400, 80, -0.8f);
                if (i < 100 || i >= 102)
                    bridge.write (data, 2, 480, 48000, i >= 102);
                for (int k = i * 480 / n; k < (i + 1) * 480 / n; ++k)
                {
                    bridge.read (l, r, n, 48000);
                    attack += (int) std::count_if (l, l + n, [] (float v) { return v > 0.4f; });
                    tail += (int) std::count_if (r, r + n, [] (float v) { return v < -0.4f; });
                }
            }
            // The 80 real tail samples are followed by a 32-frame release.
            // Exactly 15 or 16 frames of that ramp exceed half amplitude.
            CHECK (attack >= 62 && attack <= 66 && tail >= 93 && tail <= 98,
                   "lost attack or tail at %d (attack %d tail including release %d)", n, attack, tail);
            CHECK (bridge.underruns == 0 && bridge.overruns == 0, "pause inflated margin at %d", n);
        }
    });

    run ("ClockBridge: 480-frame browser playback learns from a late packet before a larger burst", []
    {
        ClockBridge bridge (32768, true);
        constexpr int n = 480;
        float left[n] {}, right[n] {}, l[n], r[n];
        const float* data[] { left, right };
        bridge.write (data, 2, 192, 48000, true); // same 4 ms seed as the process loopback thread
        int pending = 0, missed = 0;
        double phase = 0.0;
        float last = 0.0f, maxStep = 0.0f;
        for (int block = 0; block < 7500; ++block)
        {
            // First let the normal low-latency margin settle. Delay one packet
            // for one callback, then deliver two late packets together every 7 s.
            ++pending;
            const bool late = block == 3400 || (block >= 4100 && (block - 4100) % 700 < 2);
            while (! late && pending > 0)
            {
                for (int i = 0; i < n; ++i)
                {
                    left[i] = (float) (0.4 * std::sin (phase));
                    right[i] = 0.25f;
                    phase += 2 * std::numbers::pi * 440.0 / 48000.0;
                }
                bridge.write (data, 2, n, 48000);
                --pending;
            }
            bridge.read (l, r, n, 48000);
            for (int i = 0; i < n; ++i)
            {
                if (block > 5)
                {
                    if (r[i] < 0.24f) ++missed;
                    maxStep = std::max (maxStep, std::abs (l[i] - last));
                }
                last = l[i];
            }
            if (block == 3399)
                CHECK (bridge.getDelayMs() < 23.0f, "steady app acquired unnecessary delay");
            if (block == 3450)
                CHECK (bridge.getDelayMs() > 25.0f && bridge.getDelayMs() <= 32.1f, "missing or excessive jitter reserve");
            if (block == 4099)
                CHECK (std::abs (bridge.getFillMs() - bridge.getDelayMs()) < 1.0f,
                       "app reserve overshot target: %.2f ms vs %.2f ms", bridge.getFillMs(), bridge.getDelayMs());
        }
        CHECK (missed == 0 && maxStep < 0.026f && bridge.underruns == 0 && bridge.overruns == 0,
               "app lost %d samples, worst step %.4f, underruns %d", missed, maxStep, bridge.underruns.load());
    });

    run ("ClockBridge: isolated browser bursts 30 seconds apart keep a temporary reserve", []
    {
        ClockBridge bridge (32768, true);
        float input[480] {}, l[480], r[480];
        const float* data[] { input, input };
        bridge.write (data, 2, 192, 48000, true);
        std::fill_n (input, 480, 0.2f);
        int pending = 0, missed = 0;
        for (int block = 0; block < 6300; ++block)
        {
            ++pending;
            if (block != 3000 && block != 6000 && block != 6001)
                while (pending > 0)
                {
                    bridge.write (data, 2, 480, 48000);
                    --pending;
                }
            bridge.read (l, r, 480, 48000);
            if (block > 5 && *std::min_element (l, l + 480) < 0.19f) ++missed;
        }
        CHECK (missed == 0 && bridge.underruns == 0, "late browser burst lost %d blocks", missed);
    });

    run ("App capture: packet bunching across the clock window must not drain live Edge audio", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        float a[480], b[480], l[480], r[480];
        std::fill_n (a, 480, 0.25f);
        std::fill_n (b, 480, -0.25f);
        int missing = 0;
        double worstRatioError = 0.0;
        for (int block = 0; block < 1000; ++block)
        {
            // 202 packets arrive in one two-second window, 198 in the next.
            // The true clock is still 48 kHz. One more packet is late at 5 s.
            const int packets = block == 299 ? 3 : block == 501 ? 2
                              : block == 300 || block == 301 || block == 500 ? 0 : 1;
            if (packets == 0) stream.pollEmpty (block == 301 ? 0.020 : 0.010);
            for (int k = 0; k < packets; ++k) stream.push (a, b, 480, false, false);
            bridge.read (l, r, 480, 48000);
            worstRatioError = std::max (worstRatioError, std::abs (bridge.getAppliedRatio() - 1.0));
            if (block > 5 && *std::min_element (l, l + 480) < 0.24f) ++missing;
        }
        CHECK (worstRatioError < 0.00001 && missing == 0 && bridge.underruns == 0 && bridge.overruns == 0,
               "packet jitter triggered clock lock %.5f, lost %d blocks", worstRatioError, missing);
    });

    run ("App capture: a first late burst cannot queue timer silence or lose the restart", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        constexpr int n = 480;
        float a[n], b[n], l[n], r[n];
        // A 500 Hz tone through many ring wraps, with no earlier near miss.
        for (int block = 0; block < 3400; ++block)
        {
            for (int i = 0; i < n; ++i)
            {
                a[i] = 0.4f * std::sin (2.0f * std::numbers::pi_v<float> * i / 96.0f);
                b[i] = -a[i];
            }
            stream.push (a, b, n, false, block == 0);
            bridge.read (l, r, n, 48000);
        }
        CHECK (bridge.getDelayMs() < 23.0f && bridge.underruns == 0, "delay before jitter %.2f", bridge.getDelayMs());
        float prev = l[n - 1], jump = 0.0f, energy = 0.0f;
        for (int ms = 5; ms <= 40; ms += 5)
        {
            stream.pollEmpty (ms / 1000.0);
            if (ms % 10 != 0) continue;
            bridge.read (l, r, n, 48000);
            for (int i = 0; i < n; ++i)
            {
                jump = std::max (jump, std::abs (l[i] - prev));
                prev = l[i];
                if (ms == 20 && i >= 160) energy += l[i] * l[i];
                if (ms >= 30) CHECK (l[i] == 0.0f && r[i] == 0.0f, "repeated stale sound at %d", ms);
            }
        }
        CHECK (jump < 0.055f && energy > 0.5f, "unconcealed first gap, step %.4f energy %.3f", jump, energy);
        // The capture thread wakes at 45 ms with just one usable packet.
        std::fill_n (a, n, -0.25f);
        std::fill_n (b, n, 0.25f);
        stream.push (a, b, n, false, false);
        bridge.read (l, r, n, 48000);
        CHECK (bridge.underruns == 1 && bridge.pendingDiscontinuities == 0,
               "late packet classified as idle or first packet flagged as a break");
        CHECK (l[0] == 0.0f && l[100] < -0.24f && r[470] > 0.24f, "first returned packet delayed or dropped");
        for (int block = 0; block < 1500; ++block)
        {
            stream.push (a, b, n, false, false);
            bridge.read (l, r, n, 48000);
            CHECK (*std::min_element (r, r + n) > 0.23f, "second gap during recovery at %d", block);
        }
        CHECK (bridge.underruns == 1 && bridge.getDelayMs() <= 42.1f, "unbounded delay %.2f", bridge.getDelayMs());
    });

    run ("App capture: catch-up batch after 45 ms keeps the nominal period and first sample block", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        float a[1920], b[1920], l[480], r[480];
        std::fill_n (a, 1920, 0.2f);
        std::fill_n (b, 1920, -0.2f);
        for (int i = 0; i < 100; ++i)
        {
            stream.push (a, b, 480, false, false);
            bridge.read (l, r, 480, 48000);
        }
        for (int ms = 5; ms <= 40; ms += 5)
        {
            stream.pollEmpty (ms / 1000.0);
            if (ms % 10 == 0) bridge.read (l, r, 480, 48000);
        }
        for (int packet = 0; packet < 4; ++packet)
            std::fill_n (a + packet * 480, 480, -0.1f * (packet + 1));
        stream.push (a, b, 1920, false, false);
        for (int i = 0; i < 4; ++i)
        {
            bridge.read (l, r, 480, 48000);
            CHECK (std::abs (l[240] + 0.1f * (i + 1)) < 0.005f, "lost or reordered packet %d", i);
        }
        CHECK (bridge.underruns == 1 && bridge.getWriterBlock() == 480 && bridge.getDelayMs() <= 42.1f,
               "catch-up packet trained a false period, delay %.2f", bridge.getDelayMs());
    });

    run ("App capture: confirmed pauses, short notifications and Windows silence", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        float a[480], b[480], l[480], r[480];
        for (int repeat = 0; repeat < 3; ++repeat)
        {
            std::fill_n (a, 480, 0.4f);
            std::fill_n (b, 480, -0.4f);
            stream.push (a, b, 480, false, true);
            int heard = 0;
            for (int block = 0; block < 30; ++block)
            {
                stream.pollEmpty (block * 0.010);
                bridge.read (l, r, 480, 48000);
                if (block < 6)
                    heard += (int) std::count_if (l, l + 480, [] (float f) { return f > 0.2f; });
                if (block >= 6) CHECK (*std::max_element (l, l + 480) == 0.0f, "old sound after pause");
            }
            CHECK (heard >= 420 && heard < 510, "short sound lost or duplicated, %d samples", heard);
            CHECK (bridge.underruns == 0 && bridge.pendingDiscontinuities == 0, "intentional pause counted as a dropout");
        }

        const auto packet = [&] (float value, bool silent, bool broken, int n = 480)
        {
            std::fill_n (a, n, value);
            std::fill_n (b, n, -value);
            stream.push (a, b, n, silent, broken);
        };
        packet (0.5f, false, true);
        packet (-0.5f, false, true, 16);
        CHECK (a[0] > 0.47f && a[15] > 0.15f, "abrupt transition at Windows discontinuity");
        packet (-0.5f, false, false);
        CHECK (a[0] > 0.13f && a[31] == -0.5f && b[31] == 0.5f, "ramp across packets");
        packet (0.7f, true, false);
        CHECK (a[0] < -0.48f && a[47] == 0.0f && a[479] == 0.0f, "Windows silence must settle to zero");
        packet (0.4f, false, false);
        CHECK (a[0] < 0.01f && a[47] == 0.4f, "click on exit from digital silence");
        CHECK (bridge.pendingDiscontinuities == 1 && bridge.overruns == 0, "incorrect Windows break count");
    });

    run ("App capture: two simulated hours of 480-frame playback, stalled wakes and catch-up batches", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        float a[480], b[480], l[480], r[480];
        std::fill_n (a, 480, 0.25f);
        std::fill_n (b, 480, -0.25f);
        int pending = 0, bad = 0;
        float peakTarget = 0;
        for (int block = 0; block < 720000; ++block)
        {
            // Start with one near miss. Then withhold up to two packets as
            // if the producer were descheduled. Allow a final quiet recovery.
            const bool delayed = block == 3400 || (block >= 4200 && block < 670000
                                 && ((block - 4200) % 3001 < 2 || (block - 4200) % 3001 == 1703));
            ++pending;
            if (delayed) stream.pollEmpty (pending * 0.01);
            else while (pending > 0)
            {
                stream.push (a, b, 480, false, false);
                --pending;
            }
            bridge.read (l, r, 480, 48000);
            if (block > 5)
            {
                peakTarget = std::max (peakTarget, bridge.getDelayMs());
                for (int i = 0; i < 480; ++i)
                    if (! (l[i] > 0.24f && r[i] < -0.24f)) ++bad;
            }
        }
        CHECK (! bad && ! bridge.underruns.load() && ! bridge.overruns.load(),
               "damaged %d stereo samples, %d gaps", bad, bridge.underruns.load());
        CHECK (peakTarget <= 32.01f && bridge.getDelayMs() <= 22.01f && bridge.getFillMs() <= 22.5f,
               "peak %.2f ms, settled target %.2f ms, fill %.2f ms", peakTarget, bridge.getDelayMs(), bridge.getFillMs());
    });

    run ("App capture: late notifications, polling and recovery without another full packet", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        float a[480], b[480], l[480], r[480];
        std::fill_n (a, 480, 0.25f);
        std::fill_n (b, 480, -0.25f);
        for (int block = 0; block < 3500; ++block)
        {
            bridge.capturePolled();
            stream.push (a, b, 480, false, false);
            bridge.read (l, r, 480, 48000);
        }
        CHECK (bridge.getDelayMs() <= 22.01f && stream.watchdogMs (true) == 5, "changed healthy playback");
        bridge.read (l, r, 480, 48000);
        CHECK (stream.watchdogMs (true) == 2 && l[479] > 0.24f, "watchdog missed a shallow read");
        for (int missed = 0; missed < 3; ++missed)
        {
            bridge.capturePolled();
            stream.pollEmpty (0.02 + missed * 0.01);
            bridge.read (l, r, 480, 48000);
        }
        stream.push (a, b, 160, false, false);
        bridge.read (l, r, 480, 48000);
        const auto fault = bridge.firstUnder.take();
        CHECK (l[100] > 0.24f && r[100] < -0.24f && l[479] == 0, "stalled or replayed a 160-frame return");
        CHECK (bridge.underruns == 1 && fault.packetAgeMs >= 0 && fault.pollAgeMs >= 0,
               "missing capture timing or lost the actual shortage");
        stream.push (a, b, 480, false, false);
        bridge.read (l, r, 480, 48000);
        CHECK (l[100] > 0.24f && bridge.getDelayMs() <= 32.1f, "raised the target twice before recovery");
    });

    run ("App capture: Windows silence between speech bursts does not train up delay", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        float a[480], b[480], l[480], r[480];
        for (int burst = 0; burst < 120; ++burst)
        {
            int heard = 0;
            for (int block = 0; block < 13; ++block)
            {
                if (block < 6)
                {
                    std::fill_n (a, 480, 0.3f);
                    std::fill_n (b, 480, -0.3f);
                    stream.push (a, b, 480, block == 5, false);
                }
                else stream.pollEmpty ((block - 5) * 0.01);
                bridge.read (l, r, 480, 48000);
                heard += (int) std::count_if (l, l + 480, [] (float x) { return x > 0.15f; });
            }
            CHECK (heard > 2260 && heard < 2460 && l[479] == 0 && stream.watchdogMs (true) == 5,
                   "lost speech, replayed audio or kept fast polling during silence (%d frames)", heard);
        }
        CHECK (! bridge.underruns.load() && ! bridge.overruns.load() && bridge.getDelayMs() <= 25.01f,
               "silence treated as jitter, target %.2f", bridge.getDelayMs());
    });

    run ("App capture: a pause and restart between reads preserve the next attack", []
    {
        ClockBridge bridge (32768, true);
        AppPacketStream stream (bridge, true);
        float a[480], b[480], l[480], r[480];
        std::fill_n (a, 480, 0.3f);
        std::fill_n (b, 480, -0.3f);
        for (int i = 0; i < 12; ++i)
        {
            stream.push (a, b, 480, false, false);
            bridge.read (l, r, 480, 48000);
        }
        for (int i = 0; i < 8; ++i) bridge.read (l, r, 480, 48000);
        stream.pollEmpty (0.101);
        std::fill_n (a, 480, -0.25f);
        for (int i = 0; i < 3; ++i) stream.push (a, b, 480, false, false);
        bridge.read (l, r, 480, 48000);
        CHECK (! bridge.underruns.load() && l[360] < -0.24f, "pause marker lost at restart");
    });

    run ("ClockBridge: a missing interpolation guard does not restart a full browser block", []
    {
        ClockBridge bridge (32768, true);
        float input[480] {}, l[480], r[480];
        const float* data[] { input, input };
        bridge.write (data, 2, 480, 48000, true);
        std::fill_n (input, 480, 0.5f);
        for (int i = 0; i < 2; ++i) bridge.write (data, 2, 480, 48000);
        bridge.read (l, r, 480, 48000);
        bridge.write (data, 2, 240, 48000);
        bridge.read (l, r, 480, 48000);
        for (int i = 0; i < 20; ++i)
        {
            if (i > 0) bridge.write (data, 2, 480, 48000);
            bridge.read (l, r, 480, 48000);
            CHECK (*std::min_element (l, l + 480) > 0.49f, "lost audio at guard boundary %d", i);
        }
        CHECK (bridge.underruns == 0 && bridge.getFillMs() > 10.3f, "guard failed to recover");
    });

    run ("ClockBridge: real app starvation tapers to silence and recovers on the first complete batch", []
    {
        ClockBridge bridge (32768, true);
        float input[480] {}, l[480], r[480];
        const float* data[] { input, input };
        bridge.write (data, 2, 480, 48000, true);
        std::fill_n (input, 480, 0.5f);
        for (int i = 0; i < 2; ++i) bridge.write (data, 2, 480, 48000);
        bridge.read (l, r, 480, 48000);
        bridge.read (l, r, 480, 48000);
        const float previous = l[479];
        bridge.read (l, r, 480, 48000); // only the final 240 frames are available
        CHECK (previous > 0.49f && l[239] > 0.49f && r[256] > 0.2f && l[272] == 0.0f && l[479] == 0.0f,
               "lost real audio or missing release at the dropout");
        for (int i = 1; i < 480; ++i)
            CHECK (std::abs (l[i] - l[i - 1]) < 0.02f, "click at %d", i);
        std::fill_n (input, 480, -0.25f);
        for (int i = 0; i < 3; ++i) bridge.write (data, 2, 480, 48000);
        bridge.read (l, r, 480, 48000);
        CHECK (bridge.underruns == 1 && l[0] == 0.0f && l[80] < -0.24f && r[479] < -0.24f,
               "a real late batch must count once and resume without another silent callback");
    });

    run ("ClockBridge: intentional device switches discard old audio and preserve real fault evidence", []
    {
        ClockBridge bridge (4096, true);
        float left[128] {}, right[128] {}, in[128];
        std::fill_n (in, 128, 0.4f);
        const float* samples[] { in, in };
        for (int i = 0; i < 15; ++i) bridge.write (samples, 2, 128, 48000);
        bridge.read (left, right, 128, 48000);
        bridge.deviceStopped();
        for (int i = 0; i < 100; ++i)
        {
            bridge.write (samples, 2, 128, 48000);
            bridge.read (left, right, 128, 48000);
        }
        bridge.deviceStarting();
        std::fill_n (in, 128, 0.0f);
        for (int i = 0; i < 100; ++i)
        {
            bridge.write (samples, 2, 128, 44100);
            bridge.read (left, right, 128, 44100);
            CHECK (std::abs (left[100]) < 1.0e-6f, "old device samples leaked after switching");
        }
        CHECK (bridge.underruns.load() == 0 && bridge.overruns.load() == 0, "switch counted as a dropout");
        for (int i = 0; i < 20; ++i) bridge.read (left, right, 128, 44100);
        for (int i = 0; i < 60; ++i) bridge.write (samples, 2, 128, 44100);
        auto under = bridge.firstUnder.take();
        auto over = bridge.firstOver.take();
        CHECK (under.atMs > 0 && under.out == 128 && under.fill < under.target, "lost first underrun evidence");
        CHECK (over.atMs >= under.atMs && over.in == 128 && over.fill > over.target, "lost overrun evidence");
        CHECK (bridge.firstOver.take().atMs == 0 && bridge.firstUnder.take().atMs == 0, "reported old fault twice");
    });

    run ("ClockBridge: two hours of playback with drift, reconnects and changing sample rates", []
    {
        // Re-open at each device change, as the engine does. Keep only counters for this long run.
        for (int i = 0; i < 12; ++i)
        {
            const bool alternate = i % 2 != 0;
            const double rate = alternate ? 44100.0 : 48000.0;
            const double drift = (i % 4 < 2 ? 1 : -1) * (100 + 8 * i) * 1e-6;
            const auto r = simulateBridge (rate, rate * (1.0 + drift), alternate ? 441 : 480,
                                           alternate ? 48000.0 : 44100.0, alternate ? 512 : 441,
                                           600.0, 0.5, 440.0, false);
            CHECK (r.underrunsAfterWarmup == 0 && r.overruns == 0, "link %d: %d underruns, %d overruns",
                   i, r.underrunsAfterWarmup, r.overruns);
        }
    });

    run ("ClockBridge: +200 ppm drift, jitter, 10 min, no dropouts", []
    {
        const auto r = simulateBridge (48000.0, 48000.0 * (1.0 + 200e-6), 480, 48000.0, 512, 600.0, 1.0, 1000.0);
        CHECK (r.underrunsAfterWarmup == 0, "underruns after warm-up: %d", r.underrunsAfterWarmup);
        CHECK (r.overruns == 0, "overruns: %d", r.overruns);
    });

    run ("ClockBridge: -200 ppm drift, jitter, 10 min, no dropouts", []
    {
        const auto r = simulateBridge (48000.0, 48000.0 * (1.0 - 200e-6), 441, 48000.0, 128, 600.0, 1.0, 1000.0);
        CHECK (r.underrunsAfterWarmup == 0, "underruns after warm-up: %d", r.underrunsAfterWarmup);
        CHECK (r.overruns == 0, "overruns: %d", r.overruns);
    });

    run ("ClockBridge: heavy 3 ms jitter recovers and stays stable", []
    {
        const auto r = simulateBridge (48000.0, 48000.0, 480, 48000.0, 480, 600.0, 3.0, 1000.0);
        CHECK (r.underrunsAfterWarmup == 0, "underruns after warm-up: %d", r.underrunsAfterWarmup);
        CHECK (r.overruns == 0, "overruns: %d", r.overruns);
    });

    run ("ClockBridge: reports a one-channel writer as mono", []
    {
        ClockBridge bridge;
        std::vector<float> a (128, 0.1f), b (128, 0.2f);
        const float* one[1] { a.data() };
        const float* two[2] { a.data(), b.data() };
        bridge.write (one, 1, 128, 48000.0);
        CHECK (bridge.isMono(), "one channel should read as mono");
        bridge.write (two, 2, 128, 48000.0);
        CHECK (! bridge.isMono(), "two channels should read as stereo");
    });

    run ("Denoiser: DeepFilterNet delay at 48 kHz is fixed lead plus model lookahead", []
    {
        omx::Denoiser small, big, resampled;
        small.prepare (48000.0, 128);
        big.prepare (48000.0, 512);
        resampled.prepare (44100.0, 128);
        // 10 ms for the low-latency model (or none installed), 30 ms where only the standard one is
        const int model = small.getLatency (omx::Denoiser::Model::DeepFilterNet) - 960 - 144 == 3 * omx::Denoiser::frameSize
                              ? 3 * omx::Denoiser::frameSize : omx::Denoiser::deepFilterDefaultModelLatency48k;
        CHECK (omx::Denoiser::numModels == 2, "expected 2 denoise models, got %d", omx::Denoiser::numModels);
        CHECK (small.getDeepFilterLeadFrames() == 3, "expected 3 fixed lead frames, got %d", small.getDeepFilterLeadFrames());
        CHECK (small.getLatency (omx::Denoiser::Model::DeepFilterNet) == 960 + 144 + model,
               "128-sample blocks: got %d", small.getLatency (omx::Denoiser::Model::DeepFilterNet));
        CHECK (big.getLatency (omx::Denoiser::Model::DeepFilterNet) == 960 + 480 + model,
               "large blocks keep the full frame: got %d", big.getLatency (omx::Denoiser::Model::DeepFilterNet));
        CHECK (resampled.getLatency (omx::Denoiser::Model::DeepFilterNet) > resampled.getLatency (omx::Denoiser::Model::RNNoise),
               "resampled DeepFilterNet latency should stay above RNNoise");
    });

    // Needs df.dll next to this test and the model in %APPDATA%\OpenMix\Models, so it skips on CI.
    // Runs the real DeepFilterNet worker in real time, as under the audio callback, with spoken
    // bursts. The untouched voice (amount 0) and the cleaned one (amount 1) must both come out at
    // the reported delay, so no amount in between can play two copies of a word.
    run ("Denoiser: DeepFilterNet's cleaned and untouched voice play at the same delay (no echo or double voice)", []
    {
        constexpr struct { double rate; int block; } setups[] { { 48000.0, 128 }, { 48000.0, 480 }, { 44100.0, 441 } };
        for (const auto [rate, block] : setups)
        {
            omx::Denoiser dn;
            dn.prepare (rate, block);
            if (! dn.isAvailable (omx::Denoiser::Model::DeepFilterNet))
            {
                std::printf ("  (skipped: DeepFilterNet model or df.dll not installed)\n");
                return;
            }

            // Start from a cold worker. The dry signal must survive multiple wraps
            // of its short history, including a reset while the model is loading.
            if (rate == 48000.0)
            {
                constexpr auto model = omx::Denoiser::Model::DeepFilterNet;
                const int delay = dn.getLatency (model);
                std::vector<float> l (block), r (block);
                for (int pass = 0; pass < 2; ++pass)
                {
                    for (int start = 0; start < 4 * delay; start += block)
                    {
                        for (int i = 0; i < block; ++i)
                            l[i] = r[i] = (start + i + 1) / 16384.0f;
                        dn.process (l.data(), r.data(), block, 0.0f, false, model);
                        for (int i = 0; i < block; ++i)
                        {
                            const float expected = start + i < delay ? 0.0f : (start + i + 1 - delay) / 16384.0f;
                            CHECK (l[i] == expected && r[i] == expected, "cold dry history at %d", start + i);
                        }
                    }
                    dn.reset();
                }
            }

            const auto t0 = std::chrono::steady_clock::now();
            int64_t played = 0;
            float amount = 0.0f;
            bool record = false;
            std::vector<float> L (block), R (block), in, out;
            Lcg noise;
            auto playBlock = [&] (auto&& signal)   // fills L/R, processes, waits for the wall clock
            {
                for (int i = 0; i < block; ++i)
                    L[(size_t) i] = R[(size_t) i] = signal (played + i) + 0.003f * (float) noise.next();
                if (record)
                    in.insert (in.end(), L.begin(), L.end());
                dn.process (L.data(), R.data(), block, amount, false, omx::Denoiser::Model::DeepFilterNet);
                if (record)
                    out.insert (out.end(), L.begin(), L.end());
                played += block;
                const auto due = t0 + std::chrono::duration<double> ((double) played / rate);
                while (std::chrono::steady_clock::now() < due)
                    std::this_thread::yield();
            };

            while (! dn.isDeepFilterNetReady() && played < (int64_t) (rate * 20.0))   // model loads off the audio thread
                playBlock ([] (int64_t) { return 0.0f; });
            CHECK (dn.isDeepFilterNetReady(), "%.0f Hz / %d: model did not load", rate, block);
            for (int i = 0; i < (int) (rate * 0.5) / block; ++i)
                playBlock ([] (int64_t) { return 0.0f; });

            // Bursts of a buzzy voice (gliding pitch, 20 harmonics): 160 ms on, 440 ms off,
            // the first 100 ms in. Two bursts untouched (amount 0), then three cleaned (amount 1).
            const int64_t start = played, lead = (int64_t) (rate * 0.1), period = (int64_t) (rate * 0.6), len = (int64_t) (rate * 0.16);
            constexpr int bursts = 5;
            double phase = 0.0;
            auto voice = [&] (int64_t n)
            {
                const int64_t t = n - start - lead, inBurst = t % period;
                phase += 2.0 * std::numbers::pi * (140.0 + 20.0 * std::sin ((double) t / rate * 4.0)) / rate;
                if (t < 0 || t >= period * bursts || inBurst >= len)
                    return 0.0f;
                const double env = std::sin (std::numbers::pi * (double) inBurst / (double) len);
                double x = 0.0;
                for (int k = 1; k <= 20; ++k)
                    x += std::sin (k * phase) / k;
                return (float) (0.2 * env * x);
            };
            record = true;
            while (played < start + lead + period * 2)
                playBlock (voice);
            const int64_t cleanFrom = (int64_t) in.size();   // input index where amount became 1
            amount = 1.0f;
            while (played < start + lead + period * bursts + (int64_t) (rate * 0.3))
                playBlock (voice);

            const int64_t latency = dn.getLatency (omx::Denoiser::Model::DeepFilterNet);
            const int64_t maxLag = latency + (int64_t) (rate * 0.05);
            // Delay of `out` behind `in` over input samples [from, to), and how alike they are there.
            auto delayOf = [&] (int64_t from, int64_t to, int64_t& lag, double& likeness)
            {
                double best = -1.0e300, inEnergy = 0.0;
                for (int64_t i = from; i < to; ++i)
                    inEnergy += (double) in[(size_t) i] * in[(size_t) i];
                for (int64_t d = 0; d <= maxLag; ++d)
                {
                    double sum = 0.0;
                    for (int64_t i = from; i < to; ++i)
                        sum += (double) in[(size_t) i] * out[(size_t) (i + d)];
                    if (sum > best) { best = sum; lag = d; }
                }
                double outEnergy = 0.0;
                for (int64_t i = from; i < to; ++i)
                    outEnergy += (double) out[(size_t) (i + lag)] * out[(size_t) (i + lag)];
                likeness = best / std::sqrt (inEnergy * outEnergy + 1.0e-30);
            };
            const int64_t slack = rate == 48000.0 ? 0 : 1;   // resampled: within one sample
            int64_t lag = -1;
            double likeness = 0.0;
            delayOf (lead, cleanFrom - latency - (int64_t) (rate * 0.02), lag, likeness);
            CHECK (std::abs (lag - latency) <= slack && likeness > 0.99,
                   "%.0f Hz / %d: untouched voice plays %lld samples late (%.3f alike), reported %lld",
                   rate, block, (long long) lag, likeness, (long long) latency);
            delayOf (cleanFrom, (int64_t) in.size() - maxLag, lag, likeness);
            CHECK (std::abs (lag - latency) <= slack + 1 && likeness > 0.4,
                   "%.0f Hz / %d: cleaned voice plays %lld samples late (%.3f alike), reported %lld",
                   rate, block, (long long) lag, likeness, (long long) latency);
            std::printf ("  %.0f Hz / %d: both at %lld samples (%.1f ms)\n", rate, block, (long long) latency, 1000.0 * (double) latency / rate);
        }
    });

    run ("Virtual cable: dissimilar callback sizes play the full block at the guard boundary", []
    {
        ClockBridge bridge (32768, true);
        bridge.prepareCableOutput();
        float input[480], l[128], r[128];
        std::fill_n (input, 480, 0.25f);
        const float* data[] { input, input };
        for (int i = 0; i < 2; ++i) bridge.write (data, 2, 480, 48000);
        for (int i = 0; i < 6; ++i) bridge.read (l, r, 128, 48000);
        bridge.write (data, 2, 48, 48000);
        bridge.read (l, r, 128, 48000);
        CHECK (*std::min_element (l, l + 128) > 0.24f && ! bridge.underruns.load(), "dropped a full cable block");
        bridge.write (data, 2, 480, 48000);
        bridge.read (l, r, 128, 48000);
        CHECK (r[0] > 0.24f && bridge.getDelayFrames() == 848, "cable restarted or grew its buffer");
    });

    run ("Virtual mic: repeated shallow pulls correct earlier without increasing the target", []
    {
        ClockBridge bridge (32768, true);
        bridge.prepareCableOutput();
        float input[480], l[480], r[480];
        std::fill_n (input, 480, 0.25f);
        const float* data[] { input, input };
        for (int i = 0; i < 3; ++i) bridge.write (data, 2, 480, 48000);
        bridge.read (l, r, 480, 48000);
        bridge.read (l, r, 480, 48000);
        CHECK (bridge.getCorrectionPpm() > -250, "one late packet caused a large correction");
        bridge.write (data, 2, 480, 48000);
        bridge.read (l, r, 480, 48000);
        CHECK (bridge.getCorrectionPpm() < -900 && bridge.getCorrectionPpm() >= -3001,
               "sustained shortage needs bounded correction");
        CHECK (bridge.getDelayFrames() == 1200 && ! bridge.underruns.load() && l[479] > 0.24f,
               "added pre-roll or dropped audio");
    });

    run ("Virtual mic: a complete 480-frame block plays even without filter look-ahead", []
    {
        ClockBridge bridge (32768, true);
        bridge.prepareCableOutput();
        float a[480], b[480], l[480], r[480];
        std::fill_n (a, 480, 0.25f);
        std::fill_n (b, 480, -0.5f);
        const float* data[] { a, b };
        for (int i = 0; i < 3; ++i) bridge.write (data, 2, 480, 48000);
        bridge.read (l, r, 480, 48000);
        bridge.read (l, r, 480, 48000);
        bridge.write (data, 2, 240, 48000);
        for (int i = 0; i < 40; ++i)
        {
            if (i > 0) bridge.write (data, 2, 480, 48000);
            bridge.read (l, r, 480, 48000);
            CHECK (*std::min_element (l, l + 480) > 0.249f && *std::max_element (r, r + 480) < -0.499f,
                   "missing stereo output at the guard boundary, block %d", i);
        }
        CHECK (bridge.underruns == 0 && bridge.overruns == 0 && bridge.getFillMs() > 10.2f,
               "false dropout or lost interpolation guard");
        CHECK (bridge.getDelayFrames() == 1200.0f, "startup target changed");
    });

    run ("Virtual mic: partial reads preserve the real tail, count once and resume without refilling", []
    {
        for (int extra : { 0, 236 })
        {
            ClockBridge bridge (32768, true);
            bridge.prepareCableOutput();
            float a[480], b[480], l[480], r[480];
            std::fill_n (a, 480, 0.5f);
            std::fill_n (b, 480, -0.25f);
            const float* data[] { a, b };
            for (int i = 0; i < 3; ++i) bridge.write (data, 2, 480, 48000);
            bridge.read (l, r, 480, 48000);
            bridge.read (l, r, 480, 48000);
            if (extra) bridge.write (data, 2, extra, 48000);
            bridge.read (l, r, 480, 48000);
            CHECK (l[239 + extra] > 0.49f && r[239 + extra] < -0.24f,
                   "discarded usable audio, extra %d", extra);
            CHECK (std::abs (bridge.lastMissingFrames() - (240 - extra)) <= 1,
                   "reported %d missing frames", bridge.lastMissingFrames());
            if (extra == 0)
            {
                CHECK (l[479] == 0 && r[479] == 0, "unbounded release");
                for (int i = 0; i < 4; ++i)
                {
                    bridge.read (l, r, 480, 48000);
                    CHECK (*std::max_element (l, l + 480) == 0, "replayed a previous block");
                }
            }
            const float last = l[479];
            std::fill_n (a, 480, -0.4f);
            std::fill_n (b, 480, 0.3f);
            bridge.write (data, 2, 480, 48000);
            bridge.read (l, r, 480, 48000);
            CHECK (std::abs (last - l[0]) < 0.02f && l[80] < -0.39f && r[479] > 0.29f,
                   "click or extra silent callback on recovery, extra %d", extra);
            for (int i = 1; i < 480; ++i)
                CHECK (std::abs (l[i] - l[i - 1]) < 0.025f, "abrupt recovery at %d", i);
            CHECK (bridge.underruns == 1 && bridge.getDelayFrames() == 1200.0f,
                   "one gap counted %d times or raised target %.2f ms", bridge.underruns.load(), bridge.getDelayMs());
        }
    });

    run ("Virtual mic: 480 in/out stays at 22 ms after bursty delivery and a real stall", []
    {
        ClockBridge bridge (32768, true);
        bridge.prepareCableOutput();
        float input[480], l[480], r[480];
        std::fill_n (input, 480, 0.25f);
        const float* data[] { input, input };
        int missing = 0;
        for (int block = 0; block < 7000; ++block)
        {
            // Two callbacks cross the first rate-measurement boundary. Later
            // one late block tests the reserve, then a real stall exhausts it.
            const int packets = block == 299 ? 3 : block == 501 ? 2
                              : block == 300 || block == 301 || block == 500 || block == 4000 || block == 4001 ? 0 : 1;
            for (int k = 0; k < packets; ++k) bridge.write (data, 2, 480, 48000);
            bridge.read (l, r, 480, 48000);
            if (block > 5 && block != 4001 && block != 4002 && *std::min_element (l, l + 480) < 0.24f) ++missing;
            if (block == 4002) CHECK (l[90] > 0.24f, "first available packet was delayed");
            if (block > 3200)
                CHECK (bridge.getDelayMs() <= 22.01f, "target grew to %.2f at %d", bridge.getDelayMs(), block);
            CHECK (bridge.getAppliedRatio() == 1.0f, "false cable clock lock in block %d", block);
        }
        CHECK (missing == 0 && bridge.underruns == 1 && bridge.overruns == 0,
               "lost %d extra blocks, %d underruns", missing, bridge.underruns.load());
        CHECK (std::abs (bridge.getFillMs() - 22.0f) < 0.5f, "actual queue %.2f ms", bridge.getFillMs());
    });

    run ("Virtual mic: measured 48000.5 to 48001.7 Hz clocks with jitter over eight minutes", []
    {
        ClockBridge bridge (32768, true);
        bridge.prepareCableOutput();
        float input[480], l[480], r[480];
        std::fill_n (input, 480, 0.3f);
        const float* data[] { input, input };
        Lcg rng;
        double writeTime = 0, nextWrite = 0;
        int missing = 0;
        for (int block = 0; block < 48000; ++block)
        {
            const double readTime = block * 480.0 / 48001.7 + 0.005 + rng.next() * 0.001;
            while (nextWrite <= readTime)
            {
                bridge.write (data, 2, 480, 48000);
                writeTime += 480.0 / 48000.5;
                nextWrite = writeTime + rng.next() * 0.001;
            }
            bridge.read (l, r, 480, 48000);
            if (block > 5 && *std::min_element (l, l + 480) < 0.29f) ++missing;
        }
        CHECK (missing == 0 && bridge.underruns == 0 && bridge.overruns == 0 && bridge.getDelayMs() <= 22.01f,
               "drifting mic clock lost %d blocks, target %.2f ms", missing, bridge.getDelayMs());
    });

    run ("ClockBridge: shared WASAPI back-to-back double-quantum pulls stay xrun-free", []
    {
        ClockBridge bridge;
        std::vector<float> wl (480, 0.2f), wr (480, 0.2f), rl (480), rr (480);
        const float* chans[2] { wl.data(), wr.data() };

        // Prime initial steady stream (10 blocks @ 480 frames).
        for (int i = 0; i < 10; ++i)
        {
            bridge.write (chans, 2, 480, 48000.0);
            bridge.read (rl.data(), rr.data(), 480, 48000.0);
        }
        const int uBefore = bridge.underruns.load();

        // Simulate Windows WASAPI pulling two 480-frame callbacks back-to-back before next writer tick.
        bridge.read (rl.data(), rr.data(), 480, 48000.0);
        bridge.read (rl.data(), rr.data(), 480, 48000.0);
        bridge.write (chans, 2, 480, 48000.0);
        bridge.write (chans, 2, 480, 48000.0);
        bridge.read (rl.data(), rr.data(), 480, 48000.0);

        CHECK (bridge.underruns.load() == uBefore,
               "back-to-back double-quantum pull caused %d underrun(s)", bridge.underruns.load() - uBefore);
    });

    run ("ClockBridge: 48k -> 44.1k keeps pitch and level", []
    {
        const auto r = simulateBridge (48000.0, 48000.0, 480, 44100.0, 441, 20.0, 0.5, 1000.0);
        const size_t from = 44100 * 2;   // let the controller settle
        const double seconds = double (r.output.size() - from) / 44100.0;
        const double measuredHz = countZeroCrossings (r.output, from) / (2.0 * seconds);
        CHECK (std::abs (measuredHz - 1000.0) < 1.0, "measured %.3f Hz", measuredHz);
        const double level = rms (r.output, from);
        CHECK (std::abs (level - std::sqrt (0.5)) < 0.01, "rms %.4f", level);
        CHECK (r.underrunsAfterWarmup == 0, "underruns: %d", r.underrunsAfterWarmup);
    });

    run ("ClockBridge: 44.1k -> 48k keeps pitch", []
    {
        const auto r = simulateBridge (44100.0, 44100.0, 441, 48000.0, 512, 20.0, 0.5, 440.0);
        const size_t from = 48000 * 2;
        const double seconds = double (r.output.size() - from) / 48000.0;
        const double measuredHz = countZeroCrossings (r.output, from) / (2.0 * seconds);
        CHECK (std::abs (measuredHz - 440.0) < 0.5, "measured %.3f Hz", measuredHz);
    });

    run ("ClockBridge: silent until primed, then fades in (no click)", []
    {
        ClockBridge bridge;
        std::vector<float> ones (480, 1.0f), l (64), r (64);
        const float* chans[2] { ones.data(), ones.data() };

        bridge.read (l.data(), r.data(), 64, 48000.0);
        CHECK (l[0] == 0.0f && l[63] == 0.0f, "expected silence before any data");

        for (int i = 0; i < 4; ++i)
            bridge.write (chans, 2, 480, 48000.0);
        bridge.read (l.data(), r.data(), 64, 48000.0);
        CHECK (l[0] < 0.05f, "first sample after priming should start near 0, got %f", l[0]);
        CHECK (l[63] > l[0], "fade-in should rise");
    });

    run ("SafetyLimiter: +12 dB input never exceeds the ceiling", []
    {
        AudioSafety::SafetyLimiter lim;
        lim.prepare (48000.0);
        std::vector<float> l (48000), r (48000);
        for (size_t i = 0; i < l.size(); ++i)
            l[i] = r[i] = 4.0f * (float) std::sin (2.0 * std::numbers::pi * 100.0 * double (i) / 48000.0);

        lim.process (l.data(), r.data(), (int) l.size());
        float peak = 0.0f;
        for (float v : l) peak = std::max (peak, std::abs (v));
        CHECK (peak <= AudioSafety::SafetyLimiter::defaultCeiling + 1e-6f, "peak %f", peak);
    });

    run ("SafetyLimiter: quiet signal passes untouched", []
    {
        AudioSafety::SafetyLimiter lim;
        lim.prepare (48000.0);
        std::vector<float> l (4800), r (4800), ref (4800);
        for (size_t i = 0; i < l.size(); ++i)
            ref[i] = l[i] = r[i] = 0.5f * (float) std::sin (2.0 * std::numbers::pi * 440.0 * double (i) / 48000.0);

        const float minGain = lim.process (l.data(), r.data(), (int) l.size());
        CHECK (minGain == 1.0f, "gain reduced to %f", minGain);
        double maxErr = 0.0;
        for (size_t i = 0; i < l.size(); ++i) maxErr = std::max (maxErr, (double) std::abs (l[i] - ref[i]));
        CHECK (maxErr < 1e-7, "max error %g", maxErr);
    });

    run ("SafetyLimiter: a transient releases fully at short block sizes", []
    {
        for (const int rate : { 44100, 48000, 96000, 192000 })
        {
            AudioSafety::SafetyLimiter lim;
            lim.prepare (rate);
            float l[64] { 4.0f }, r[64] { -0.5f };
            const float attack = lim.process (l, r, 1);
            CHECK (attack < 0.25f && r[0] == -0.5f * attack, "stereo attack at %d Hz", rate);
            for (int i = 0; i < rate * 3; i += 64)
            {
                std::fill_n (l, 64, 0.25f);
                std::fill_n (r, 64, -0.5f);
                const float g = lim.process (l, r, 64);
                if (i == 0) CHECK (g > attack && g < 0.26f, "abrupt release at %d Hz", rate);
            }
            CHECK (l[63] == 0.25f && r[63] == -0.5f, "residual attenuation at %d Hz: %.9f", rate, r[63]);
        }
    });

    run ("SafetyLimiter: vector and trailing samples enforce the same ceiling", []
    {
        for (int i = 0; i < 7; ++i)
            for (const float bad : { -1.0f, 1.0f, std::numeric_limits<float>::infinity(),
                                     -std::numeric_limits<float>::quiet_NaN() })
            {
                AudioSafety::SafetyLimiter lim;
                lim.prepare (48000.0);
                lim.ceiling = 0.5f;
                float l[7] {}, r[7] {};
                r[i] = bad;
                lim.process (l, r, 7);
                CHECK (! AudioSafety::containsNonFinite (r, 7) && std::abs (r[i]) <= lim.ceiling,
                       "unsafe right channel sample at %d", i);
            }
    });

    run ("Input meter: reject invalid samples even between louder finite peaks", []
    {
        float input[67] {};
        for (int i = 0; i < 67; ++i)
        {
            input[i] = -1.25f;
            CHECK (AudioSafety::inputPeak (input, 67) == 1.25f, "peak missed at %d", i);
            input[i] = std::numeric_limits<float>::quiet_NaN();
            CHECK (AudioSafety::inputPeak (input, 67) < 0.0f, "NaN missed at %d", i);
            input[i] = -std::numeric_limits<float>::infinity();
            CHECK (AudioSafety::inputPeak (input, 67) < 0.0f, "Inf missed at %d", i);
            input[i] = 0.5f;
        }
    });

    run ("NaN/Inf detection", []
    {
        float ok[4] { 0.0f, -1.0f, 1.0e-40f /* denormal */, 3.0f };
        float nan[4] { 0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f };
        float inf[4] { 0.0f, 0.0f, 0.0f, -std::numeric_limits<float>::infinity() };
        CHECK (! AudioSafety::containsNonFinite (ok, 4), "finite data flagged");
        CHECK (AudioSafety::containsNonFinite (nan, 4), "NaN missed");
        CHECK (AudioSafety::containsNonFinite (inf, 4), "Inf missed");
    });

    run ("DcBlocker: removes offset, keeps 1 kHz", []
    {
        AudioSafety::DcBlocker dc;
        dc.prepare (48000.0);
        std::vector<float> x (96000, 0.5f);
        dc.process (x.data(), (int) x.size(), 0);
        double mean = 0.0;
        for (size_t i = x.size() - 4800; i < x.size(); ++i) mean += x[i];
        mean /= 4800.0;
        CHECK (std::abs (mean) < 1e-3, "residual DC %g", mean);

        dc.reset();
        std::vector<float> s (96000);
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float) std::sin (2.0 * std::numbers::pi * 1000.0 * double (i) / 48000.0);
        dc.process (s.data(), (int) s.size(), 0);
        const double level = rms (s, 48000);
        CHECK (std::abs (level / std::sqrt (0.5) - 1.0) < 0.001, "1 kHz level ratio %.5f", level / std::sqrt (0.5));
    });

    run ("Biquad: 0 dB peak is transparent", []
    {
        Biquad b;
        b.setPeak (48000.0, 1000.0, 0.9, 0.0);
        double maxErr = 0.0;
        for (int i = 0; i < 1000; ++i)
        {
            const float x = i == 0 ? 1.0f : 0.0f;
            maxErr = std::max (maxErr, (double) std::abs (b.process (x, 0) - x));
        }
        CHECK (maxErr < 1e-6, "max error %g", maxErr);
    });

    run ("Biquad: shelf gains are correct at DC", []
    {
        Biquad lo, hi;
        lo.setLowShelf (48000.0, 250.0, 6.0);
        hi.setHighShelf (48000.0, 3000.0, 6.0);
        float yl = 0.0f, yh = 0.0f;
        for (int i = 0; i < 48000; ++i) { yl = lo.process (1.0f, 0); yh = hi.process (1.0f, 0); }
        CHECK (std::abs (yl - std::pow (10.0f, 6.0f / 20.0f)) < 0.01f, "low shelf DC gain %f", yl);
        CHECK (std::abs (yh - 1.0f) < 0.01f, "high shelf DC gain %f", yh);
    });

    run ("Biquad: stable for the pad's full range at 44.1/48/96 kHz", []
    {
        Lcg rng;
        for (double fs : { 44100.0, 48000.0, 96000.0 })
            for (double gain : { -6.0, 6.0 })
            {
                Biquad a, b, c;
                a.setLowShelf (fs, 250.0, gain);
                b.setHighShelf (fs, 3000.0, gain);
                c.setPeak (fs, 5000.0, 0.9, std::abs (gain));
                float peak = 0.0f;
                for (int i = 0; i < (int) fs; ++i)
                {
                    const float y = c.process (b.process (a.process ((float) rng.next(), 0), 0), 0);
                    peak = std::max (peak, std::abs (y));
                }
                CHECK (std::isfinite (peak) && peak < 8.0f, "fs %.0f gain %.0f peak %f", fs, gain, peak);
            }
    });

    run ("DelayLine: exact delay, zero delay is transparent, clamps to max", []
    {
        DelayLine d;
        d.prepare (100);
        std::vector<float> l (300), r (300);
        for (size_t i = 0; i < l.size(); ++i) { l[i] = (float) i; r[i] = -(float) i; }

        // Process in odd-sized blocks to cross the ring-buffer wrap.
        for (int pos = 0; pos < 300; pos += 37)
            d.process (l.data() + pos, r.data() + pos, std::min (37, 300 - pos), 48);

        bool ok = true;
        for (int i = 0; i < 300; ++i)
        {
            const float expected = i < 48 ? 0.0f : (float) (i - 48);
            ok = ok && l[(size_t) i] == expected && r[(size_t) i] == -expected;
        }
        CHECK (ok, "48-sample delay not exact");

        DelayLine z;
        z.prepare (10);
        float a[4] { 1, 2, 3, 4 }, b[4] { 5, 6, 7, 8 };
        z.process (a, b, 4, 0);
        CHECK (a[0] == 1 && a[3] == 4 && b[2] == 7, "zero delay changed the signal");

        DelayLine c;
        c.prepare (8);
        std::vector<float> x (40), y (40);
        for (size_t i = 0; i < x.size(); ++i) x[i] = y[i] = (float) i;
        c.process (x.data(), y.data(), 40, 1000);   // asks for more than the maximum
        CHECK (x[20] == 12.0f, "expected clamp to 8 samples, got %f", x[20]);
    });

    auto sine = [] (float amplitude, double hz, int n, double fs = 48000.0)
    {
        std::vector<float> v ((size_t) n);
        for (int i = 0; i < n; ++i)
            v[(size_t) i] = amplitude * (float) std::sin (2.0 * std::numbers::pi * hz * i / fs);
        return v;
    };
    auto peakOf = [] (const std::vector<float>& v, size_t from)
    {
        float p = 0.0f;
        for (size_t i = from; i < v.size(); ++i) p = std::max (p, std::abs (v[i]));
        return p;
    };

    run ("Biquad HPF: 50 Hz cut by a 200 Hz high-pass, 1 kHz passes, DC blocked", [&]
    {
        Biquad hp;
        hp.setHighPass (48000.0, 200.0);
        auto lo = sine (0.5f, 50.0, 48000);
        for (auto& v : lo) v = hp.process (v, 0);
        CHECK (omx::toDb (peakOf (lo, 24000) / 0.5f) < -20.0f, "50 Hz through 200 Hz HPF: %+.2f dB", omx::toDb (peakOf (lo, 24000) / 0.5f));

        hp.reset();
        auto hi = sine (0.5f, 1000.0, 48000);
        for (auto& v : hi) v = hp.process (v, 0);
        CHECK (std::abs (omx::toDb (peakOf (hi, 24000) / 0.5f)) < 0.5f, "1 kHz through 200 Hz HPF: %+.2f dB", omx::toDb (peakOf (hi, 24000) / 0.5f));

        hp.reset();
        std::vector<float> dc (48000, 1.0f);
        for (auto& v : dc) v = hp.process (v, 0);
        CHECK (std::abs (dc.back()) < 1e-3f, "DC leaked through HPF: %g", dc.back());
    });

    run ("Biquad LPF: 100 Hz passes a 5 kHz low-pass, 10/20 kHz are cut", [&]
    {
        Biquad lp;
        lp.setLowPass (48000.0, 5000.0);
        auto lo = sine (0.5f, 100.0, 48000);
        for (auto& v : lo) v = lp.process (v, 0);
        CHECK (std::abs (omx::toDb (peakOf (lo, 24000) / 0.5f)) < 0.5f, "100 Hz through 5 kHz LPF: %+.2f dB", omx::toDb (peakOf (lo, 24000) / 0.5f));

        // 2nd-order Butterworth: ~-12 dB one octave above the cutoff, ~-24 dB two octaves up.
        lp.reset();
        auto hi = sine (0.5f, 10000.0, 48000);
        for (auto& v : hi) v = lp.process (v, 0);
        CHECK (omx::toDb (peakOf (hi, 24000) / 0.5f) < -12.0f, "10 kHz through 5 kHz LPF: %+.2f dB", omx::toDb (peakOf (hi, 24000) / 0.5f));

        lp.reset();
        auto top = sine (0.5f, 20000.0, 48000);
        for (auto& v : top) v = lp.process (v, 0);
        CHECK (omx::toDb (peakOf (top, 24000) / 0.5f) < -20.0f, "20 kHz through 5 kHz LPF: %+.2f dB", omx::toDb (peakOf (top, 24000) / 0.5f));
    });

    run ("Biquad HPF/LPF: stable at cutoff extremes, 44.1/48/96 kHz", []
    {
        Lcg rng;
        for (double fs : { 44100.0, 48000.0, 96000.0 })
            for (double fc : { 20.0, 1000.0, 20000.0 })
            {
                Biquad hp, lp;
                hp.setHighPass (fs, fc);
                lp.setLowPass (fs, fc);
                float peak = 0.0f;
                for (int i = 0; i < (int) fs; ++i)
                {
                    const float y = lp.process (hp.process ((float) rng.next(), 0), 0);
                    peak = std::max (peak, std::abs (y));
                }
                CHECK (std::isfinite (peak) && peak < 8.0f, "fs %.0f fc %.0f peak %f", fs, fc, peak);
            }
    });

    run ("Solo-safe: soloed or solo-safe-and-routed is audible on the monitor bus", []
    {
        using omx::stripAudibleOnMonitorBus;
        CHECK (stripAudibleOnMonitorBus (true, false, false), "soloed strip must be audible even if not routed");
        CHECK (stripAudibleOnMonitorBus (false, true, true), "solo-safe strip routed to the monitor bus must stay audible");
        CHECK (! stripAudibleOnMonitorBus (false, true, false), "solo-safe strip not routed to the monitor bus stays silent");
        CHECK (! stripAudibleOnMonitorBus (false, false, true), "plain strip is muted by someone else's solo");
        CHECK (! stripAudibleOnMonitorBus (false, false, false), "plain unrouted strip is silent");
    });

    run ("StripPreset: defaults and copy round-trip keep every field", []
    {
        omx::StripPreset p;
        CHECK (omx::kPresetNumBuses == 8 && omx::kPresetNumSlots == 6, "preset capacity must match the engine");
        CHECK (! p.hpfOn && p.hpfHz == 80.0f && ! p.lpfOn && p.lpfHz == 18000.0f, "filter defaults wrong");
        CHECK (p.numSlots == 0 && p.duckSource == -1 && p.padY == -1.0f, "preset defaults wrong");
        CHECK (p.busOn[0] && ! p.busOn[1], "preset default routing should be A1 only");

        p.gainDb = 6.0f; p.faderDb = -3.0f; p.soloSafe = true;
        p.hpfOn = true; p.hpfHz = 120.0f; p.lpfOn = true; p.lpfHz = 12000.0f;
        p.eqOn = true; p.eqDb[0] = 3.0f; p.eqHz[3] = 800.0f; p.eqQ[5] = 4.0f;
        p.compThresholdDb = -24.0f; p.duckOn = true; p.duckSource = 2;
        p.padX = 0.5f; p.padY = 0.25f; p.padMode = 1;
        p.busOn[3] = true; p.sendDb[3] = -6.0f; p.sendPre[3] = true;
        p.numSlots = 2;
        p.slots[0] = { "C:\\Plugins\\Comp.vst3", "Comp", "VST3", false, 0.8f };
        p.slots[1] = { "C:\\Plugins\\Verb.vst3", "Verb", "VST3", true, 1.0f };

        const omx::StripPreset q = p;   // copy, as Session save/load and the engine store do
        CHECK (q.gainDb == 6.0f && q.faderDb == -3.0f && q.soloSafe, "level/solo-safe lost in copy");
        CHECK (q.hpfOn && q.hpfHz == 120.0f && q.lpfOn && q.lpfHz == 12000.0f, "filter settings lost in copy");
        CHECK (q.eqOn && q.eqDb[0] == 3.0f && q.eqHz[3] == 800.0f && q.eqQ[5] == 4.0f, "EQ lost in copy");
        CHECK (p.eqHz[7] == 8000.0f && p.eqDb[7] == 0.0f && p.eqQ[1] == 1.0f, "EQ defaults wrong");
        CHECK (q.compThresholdDb == -24.0f && q.duckOn && q.duckSource == 2, "comp/duck lost in copy");
        CHECK (q.padX == 0.5f && q.padY == 0.25f && q.padMode == 1, "VoicePad lost in copy");
        CHECK (q.busOn[3] && q.sendDb[3] == -6.0f && q.sendPre[3], "send lost in copy");
        CHECK (q.numSlots == 2 && q.slots[0].identifier == "C:\\Plugins\\Comp.vst3" && q.slots[0].mix == 0.8f
               && q.slots[1].name == "Verb" && q.slots[1].bypass, "insert slots lost in copy");
    });

    run ("Callback timing: separate common slow blocks from isolated stalls", []
    {
        omx::CallbackHistogram times;
        CHECK (times.percentile999 (0) == 0, "empty history");
        for (int i = 0; i < 998; ++i) times.add (3199);
        times.add (4590);
        times.add (80000);
        CHECK (times.percentile999 (80000) == 4700, "one stall skewed the percentile");
        times.add (80000);
        CHECK (times.percentile999 (80000) == 80000, "overflow bucket lost");
        times.reset();
        times.add (3199);
        CHECK (times.percentile999 (5000) == 3200, "short block resolution lost");
        times.add (3200);
        CHECK (times.percentile999 (3200) == 3200, "estimate exceeded longest block");
    });

    run ("CpuMeter: EMA smoothing converges, bad samples are ignored", []
    {
        CHECK (std::abs (omx::CpuMeter::smooth (0.0f, 50.0f) - 5.0f) < 1e-6f, "one EMA step from 0 at 50%% should be 5");
        CHECK (std::abs (omx::CpuMeter::smooth (50.0f, 50.0f) - 50.0f) < 1e-6f, "EMA at the target should stay there");

        omx::CpuMeter m;
        CHECK (m.getPercent() == 0.0f, "fresh meter should read 0");
        for (int i = 0; i < 200; ++i)
            m.addSample (0.005, 0.010);   // half of real time -> 50%
        CHECK (std::abs (m.getPercent() - 50.0f) < 0.5f, "meter should converge to 50%%, got %f", m.getPercent());

        // Overload reads over 100%, so it stays visible.
        omx::CpuMeter over;
        for (int i = 0; i < 200; ++i)
            over.addSample (0.020, 0.010);
        CHECK (std::abs (over.getPercent() - 200.0f) < 1.0f, "2x real time should read ~200%%, got %f", over.getPercent());

        // A zero buffer duration (or negative time) is not a sample.
        omx::CpuMeter bad;
        bad.addSample (0.005, 0.0);
        bad.addSample (-0.001, 0.010);
        CHECK (bad.getPercent() == 0.0f, "bad samples changed the meter");

        bad.addSample (0.001, 0.010);
        bad.reset();
        CHECK (bad.getPercent() == 0.0f, "reset should return to 0");
    });

    run ("Bus groups: slot-based, never name-based (custom names cannot move a bus)", []
    {
        using omx::isVirtualBusSlot;
        using omx::firstSlotInGroup;
        for (int b : { 0, 1, 2, 6 })
            CHECK (! isVirtualBusSlot (b), "slot %d should be Hardware", b);
        for (int b : { 3, 4, 5, 7 })
            CHECK (isVirtualBusSlot (b), "slot %d should be Virtual", b);
        CHECK (! isVirtualBusSlot (-1) && isVirtualBusSlot (99), "out-of-range slots classify by index, not by name");
        CHECK (firstSlotInGroup (false) == 0 && firstSlotInGroup (true) == 3, "group starts should be 0 and 3");
    });

    run ("StripPreset: VST slots survive a copy round-trip", []
    {
        omx::StripPreset p;
        p.numSlots = 2;
        p.slots[0] = { "C:\\Plugins\\Comp.vst3", "Comp", "VST3", false, 0.8f };
        p.slots[1] = { "C:\\Plugins\\Lim.vst3", "Lim", "VST3", true, 0.9f };

        const omx::StripPreset q = p;
        CHECK (q.numSlots == 2 && q.slots[0].identifier == "C:\\Plugins\\Comp.vst3",
               "VST slot lost in copy");
        CHECK (q.slots[1].identifier == "C:\\Plugins\\Lim.vst3" && q.slots[1].bypass && q.slots[1].mix == 0.9f,
               "second VST slot bypass/mix lost in copy");
    });

    run ("Gate: open on signal, closes to the range on room noise", [&]
    {
        omx::Gate gate;
        gate.prepare (48000.0);
        gate.thresholdDb = -40.0f;
        gate.rangeDb = -40.0f;

        auto loud = sine (0.5f, 300.0, 48000), loudR = loud;
        gate.process (loud.data(), loudR.data(), (int) loud.size());
        CHECK (peakOf (loud, 24000) > 0.49f, "loud signal attenuated: %f", peakOf (loud, 24000));

        // -60 dBFS room noise. The gate needs ~0.35 s to decide the loud part is over (detector
        // release + 80 ms hold), then fades over ~120 ms, so measure after 1.5 s.
        auto quiet = sine (0.001f, 300.0, 96000), quietR = quiet;
        gate.process (quiet.data(), quietR.data(), (int) quiet.size());
        const float expected = 0.001f * omx::toGain (-40.0f);
        CHECK (peakOf (quiet, 72000) < expected * 1.2f, "room noise not reduced: %g (expected ~%g)", peakOf (quiet, 72000), expected);
    });

    run ("Compressor: static curve and make-up gain", []
    {
        using C = omx::Compressor;
        CHECK (C::staticReductionDb (-40.0f, -18.0f, 4.0f) == 0.0f, "below the knee should not compress");
        const float above = C::staticReductionDb (-6.0f, -18.0f, 4.0f);   // 12 dB over, 4:1 -> 9 dB
        CHECK (std::abs (above - 9.0f) < 0.01f, "12 dB over at 4:1 reduced by %f dB", above);
        const float knee = C::staticReductionDb (-18.0f, -18.0f, 4.0f);   // at threshold, inside the knee
        CHECK (knee > 0.0f && knee < 1.0f, "soft knee at threshold: %f", knee);

        C comp;
        comp.thresholdDb = -20.0f;
        comp.ratio = 2.0f;
        CHECK (std::abs (comp.makeupDb() - 5.0f) < 0.01f, "auto make-up %f dB", comp.makeupDb());
    });

    run ("EQ: flat at 0 dB, low shelf boosts the lows", [&]
    {
        omx::ParametricEq eq;
        eq.prepare (48000.0);
        auto l = sine (0.5f, 1000.0, 9600), r = l, ref = l;
        eq.process (l.data(), r.data(), (int) l.size());
        double maxErr = 0.0;
        for (size_t i = 0; i < l.size(); ++i) maxErr = std::max (maxErr, (double) std::abs (l[i] - ref[i]));
        CHECK (maxErr < 1e-4, "flat EQ changed the signal by %g", maxErr);

        eq.db[0] = 6.0f;
        eq.prepare (48000.0);
        auto lo = sine (0.25f, 50.0, 48000), loR = lo;
        eq.process (lo.data(), loR.data(), (int) lo.size());
        const float gainDb = omx::toDb (peakOf (lo, 24000) / 0.25f);
        CHECK (std::abs (gainDb - 6.0f) < 0.7f, "50 Hz with +6 dB low shelf: %+.2f dB", gainDb);
    });

    run ("EQ: each of the 8 bands acts at its own frequency", [&]
    {
        // Every band +9 dB on its own, measured at its centre (shelves: well inside the shelf)
        // and two octaves away, where a narrow bell must leave the signal nearly alone.
        for (int band = 0; band < omx::kEqBands; ++band)
        {
            omx::ParametricEq eq;
            eq.db[(size_t) band] = 9.0f;
            eq.q[(size_t) band] = 2.0f;
            eq.prepare (48000.0);
            const float centre = eq.hz[(size_t) band];
            const double at = band == 0 ? centre / 4.0 : band == omx::kEqBands - 1 ? std::min (centre * 2.0, 18000.0) : centre;

            auto s = sine (0.1f, at, 48000), sR = s;
            eq.process (s.data(), sR.data(), (int) s.size());
            const float boost = omx::toDb (peakOf (s, 24000) / 0.1f);
            CHECK (boost > 7.0f && boost < 10.0f, "band %d at %.0f Hz: %+.2f dB", band + 1, at, boost);

            if (omx::eqBandType (band) == omx::EqBandType::bell)
            {
                eq.reset();
                const double away = centre >= 4000.0 ? centre / 4.0 : centre * 4.0;
                auto f = sine (0.1f, away, 48000), fR = f;
                eq.process (f.data(), fR.data(), (int) f.size());
                const float leak = omx::toDb (peakOf (f, 24000) / 0.1f);
                CHECK (std::abs (leak) < 1.5f, "band %d leaks %+.2f dB at %.0f Hz", band + 1, leak, away);
            }
        }
    });

    run ("EQ: a cut and a boost on different bands add up", [&]
    {
        omx::ParametricEq eq;
        eq.db[2] = -8.0f;   eq.hz[2] = 400.0f;  eq.q[2] = 1.4f;
        eq.db[5] = 6.0f;    eq.hz[5] = 3500.0f; eq.q[5] = 1.4f;
        eq.prepare (48000.0);
        auto a = sine (0.2f, 400.0, 48000), aR = a;
        eq.process (a.data(), aR.data(), (int) a.size());
        CHECK (std::abs (omx::toDb (peakOf (a, 24000) / 0.2f) + 8.0f) < 1.0f, "400 Hz cut wrong");
        eq.reset();
        auto b = sine (0.2f, 3500.0, 48000), bR = b;
        eq.process (b.data(), bR.data(), (int) b.size());
        CHECK (std::abs (omx::toDb (peakOf (b, 24000) / 0.2f) - 6.0f) < 1.0f, "3.5 kHz boost wrong");
    });

    run ("De-esser: cuts 7 kHz sibilance, leaves 300 Hz alone", [&]
    {
        omx::DeEsser ds;
        ds.prepare (48000.0);
        ds.thresholdDb = -30.0f;
        ds.maxReductionDb = 10.0f;

        auto ess = sine (0.5f, 7000.0, 48000), essR = ess;
        const float minGain = ds.process (ess.data(), essR.data(), (int) ess.size());
        CHECK (minGain < omx::toGain (-3.0f), "loud 7 kHz should be reduced, min gain %f", minGain);

        ds.reset();
        auto voice = sine (0.5f, 300.0, 48000), voiceR = voice;
        ds.process (voice.data(), voiceR.data(), (int) voice.size());
        const float lowDb = omx::toDb (peakOf (voice, 24000) / 0.5f);
        CHECK (std::abs (lowDb) < 0.5f, "300 Hz changed by %+.2f dB", lowDb);
    });

    run ("Denoiser: exactly 960 samples of latency at 48 kHz, resampled path reports its delay", [&]
    {
        omx::Denoiser dn;
        dn.prepare (48000.0);
        CHECK (dn.isAvailable(), "should run at 48 kHz");

        std::vector<float> l (2400, 0.0f), r (2400, 0.0f);
        l[100] = r[100] = 0.5f;
        dn.process (l.data(), r.data(), (int) l.size(), 0.0f, false);   // amount 0 = delayed dry only
        CHECK (dn.getLatency() == omx::Denoiser::latency48k, "48 kHz latency %d", dn.getLatency());
        CHECK (std::abs (l[100 + omx::Denoiser::latency48k] - 0.5f) < 1e-6f, "impulse not delayed by 960: %f", l[1060]);
        CHECK (std::abs (l[100]) < 1e-9f, "output before the latency should be silent");

        std::vector<float> s (4800, 0.0f), s2 (4800, 0.0f);
        dn.reset();
        dn.process (s.data(), s2.data(), (int) s.size(), 1.0f, false);   // silence in, silence out
        CHECK (peakOf (s, 0) < 1e-3f, "silence produced %g", peakOf (s, 0));

        omx::Denoiser rs;
        rs.prepare (44100.0);
        CHECK (rs.isAvailable() && rs.isResampling(), "should resample at 44.1 kHz");
        std::vector<float> il (8820, 0.0f), ir (8820, 0.0f);
        il[200] = ir[200] = 0.5f;
        for (int i = 0; i < (int) il.size(); i += 256)   // device-sized blocks
            rs.process (il.data() + i, ir.data() + i, std::min (256, (int) il.size() - i), 0.0f, false);
        int peakAt = 0;
        for (int i = 1; i < (int) il.size(); ++i)
            if (std::abs (il[(size_t) i]) > std::abs (il[(size_t) peakAt])) peakAt = i;
        CHECK (std::abs (peakAt - (200 + rs.getLatency())) <= 2, "44.1k impulse at %d, reported latency %d", peakAt - 200, rs.getLatency());
        CHECK (std::abs (il[(size_t) peakAt]) > 0.35f, "44.1k impulse lost level: %f", il[(size_t) peakAt]);
    });

    run ("Loudness: EBU reference, -23 dBFS 1 kHz stereo sine reads -23 LUFS", [&]
    {
        omx::LoudnessMeter m;
        m.prepare (48000.0);
        const float amp = std::pow (10.0f, -23.0f / 20.0f);   // peak -23 dBFS (EBU Tech 3341 case 1)
        auto tone = sine (amp, 1000.0, 48000 * 5);
        for (size_t i = 0; i < tone.size(); i += 480)
            m.push (tone.data() + i, tone.data() + i, 480);
        const double lufs = m.integrated();
        CHECK (std::abs (lufs - (-23.0)) < 0.1, "integrated %.2f LUFS", lufs);
        CHECK (std::abs (m.shortTerm() - (-23.0)) < 0.1, "short-term %.2f LUFS", m.shortTerm());
    });

    run ("RMS meter: sine reads -3 dB below its peak, silence reads 0", [&]
    {
        // A 0.5 peak sine has RMS 0.5/sqrt(2) = -9.03 dBFS; a 1.0 peak sine has RMS -3.01 dBFS.
        auto tone = sine (1.0f, 1000.0, 48000);
        omx::RmsMeter m;
        m.prepare (48000.0);
        float level = 0.0f;
        for (size_t i = 0; i < tone.size(); i += 480)
            level = m.push (tone.data() + i, 480);
        CHECK (std::abs (20.0 * std::log10 (level) - (-3.01)) < 0.5, "sine RMS %.2f dBFS", 20.0 * std::log10 (level));
        CHECK (std::abs (omx::blockRms (tone.data(), (int) tone.size()) - 0.7071f) < 0.01f, "block RMS %f", omx::blockRms (tone.data(), (int) tone.size()));

        omx::RmsMeter quiet;
        quiet.prepare (48000.0);
        std::vector<float> silence (4800, 0.0f);
        CHECK (quiet.push (silence.data(), (int) silence.size()) == 0.0f, "silence should read 0");
        auto decay = m;
        for (int n : { 64, 128, 480, 127 })
            CHECK (decay.push (nullptr, n) == m.push (silence.data(), n), "silent decay changed at %d frames", n);
    });

    run ("Loudness normaliser: quiet bus is turned up, loud bus down, clamped to +/-12 dB", []
    {
        // Stereo 1 kHz sines: at 1 kHz K-weighting is ~0 dB, so a sine with peak -N dBFS on
        // both channels reads -N LUFS (the EBU reference case). 10 s of 10 ms blocks lets the
        // 3 s measurement and the 0.5 s gain settle.
        auto runTone = [] (omx::LoudnessNormaliser& n, float peakDbfs, float targetLufs, bool active)
        {
            const float amp = std::pow (10.0f, peakDbfs / 20.0f);
            std::vector<float> l (480), r (480);
            float g = 1.0f;
            for (int block = 0; block < 1000; ++block)
            {
                for (int i = 0; i < 480; ++i)
                    l[(size_t) i] = r[(size_t) i] = amp * std::sin (2.0f * std::numbers::pi_v<float> * 1000.0f * (float) (block * 480 + i) / 48000.0f);
                g = n.process (l.data(), r.data(), 480, targetLufs, active);
            }
            return g;
        };

        // A -30 LUFS bus normalised to -14 LUFS wants +16 dB: clamped to +12.
        omx::LoudnessNormaliser norm;
        norm.prepare (48000.0);
        float gain = runTone (norm, -30.0f, -14.0f, true);
        CHECK (std::abs (20.0 * std::log10 (gain) - 12.0) < 0.5, "quiet bus gain %+.2f dB", 20.0 * std::log10 (gain));

        // A -1 LUFS bus normalised to -14 wants -13 dB: clamped to -12.
        omx::LoudnessNormaliser loud;
        loud.prepare (48000.0);
        gain = runTone (loud, -1.0f, -14.0f, true);
        CHECK (std::abs (20.0 * std::log10 (gain) - (-12.0)) < 0.5, "loud bus gain %+.2f dB", 20.0 * std::log10 (gain));

        // Silence holds the last gain instead of turning the noise floor up.
        std::vector<float> zeros (480, 0.0f);
        float held = gain;
        for (int i = 0; i < 100; ++i)
            held = loud.process (zeros.data(), zeros.data(), 480, -14.0f, true);
        CHECK (std::abs (held - gain) < 0.01f, "silence changed the gain to %f", held);

        // Switched off, the gain glides back to unity.
        float off = held;
        for (int i = 0; i < 500; ++i)
            off = loud.process (zeros.data(), zeros.data(), 480, -14.0f, false);
        CHECK (std::abs (off - 1.0f) < 0.01f, "switched off, gain stayed at %f", off);

        // reset() clears the target too, so silence right after reset stays at unity.
        loud.reset();
        const float afterReset = loud.process (zeros.data(), zeros.data(), 480, -14.0f, true);
        CHECK (std::abs (afterReset - 1.0f) < 1e-6f, "reset left stale targetGain (%f)", afterReset);

        // A bus already at target stays at unity, and the reading matches BS.1770.
        omx::LoudnessNormaliser flat;
        flat.prepare (48000.0);
        gain = runTone (flat, -14.0f, -14.0f, true);
        CHECK (std::abs (20.0 * std::log10 (gain)) < 0.4, "on-target bus gain %+.2f dB", 20.0 * std::log10 (gain));
        CHECK (std::abs (flat.measuredLufs() - (-14.0)) < 0.4, "measured %.2f LUFS for a -14 LUFS tone", flat.measuredLufs());
    });

    run ("SafetyLimiter: sanitises NaN/Inf inputs without propagating them", []
    {
        AudioSafety::SafetyLimiter lim;
        lim.prepare (48000.0);
        float l[4] { 0.5f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -0.5f };
        float r[4] { 0.5f, -std::numeric_limits<float>::infinity(), 0.25f, std::numeric_limits<float>::quiet_NaN() };
        lim.process (l, r, 4);
        CHECK (! AudioSafety::containsNonFinite (l, 4) && ! AudioSafety::containsNonFinite (r, 4),
               "SafetyLimiter propagated NaN/Inf");
    });

    run ("DelayLine: delay change crossfades instead of jumping", []
    {
        DelayLine d;
        d.prepare (1000);
        std::vector<float> l (512, 1.0f), r (512, 1.0f);
        d.process (l.data(), r.data(), 512, 0);
        // Switch delay from 0 to 100 on an all-ones signal: a jump would output 0 at i=0,
        // whereas crossfading starts from the old delay's sample (1.0) and blends smoothly.
        std::vector<float> l2 (128, 1.0f), r2 (128, 1.0f);
        d.process (l2.data(), r2.data(), 128, 100);
        CHECK (std::abs (l2[0] - 1.0f) < 1e-5f, "delay transition clicked at sample 0: %f", l2[0]);
    });

    run ("TruePeak: finds the peak between samples, and the limiter holds the ceiling", []
    {
        // A sine at fs/4, sampled 45 degrees off its peaks: every sample reads 0.707, the
        // waveform between them reaches 1.0 (+3 dB over the sample peak).
        std::vector<float> l (4800), r (4800);
        for (size_t i = 0; i < l.size(); ++i)
            l[i] = r[i] = (float) std::sin (std::numbers::pi / 2.0 * (double) i + std::numbers::pi / 4.0);
        omx::TruePeakMeter meter;
        meter.push (l.data(), r.data(), (int) l.size());
        CHECK (std::abs (meter.peakDb()) < 0.3, "true peak %.2f dB, expected about 0", meter.peakDb());

        omx::TruePeakLimiter lim;
        lim.prepare (48000.0);
        const float ceiling = std::pow (10.0f, -1.0f / 20.0f);
        for (int block = 0; block < 10; ++block)
            lim.process (l.data() + block * 480, r.data() + block * 480, 480, ceiling);
        // Measure the whole output (so the detector's own start-up ringing stays out), keeping
        // only what comes after the limiter's start.
        omx::TruePeakDetector det;
        float peak = 0.0f;
        for (size_t i = 0; i < l.size(); ++i)
            if (const float p = det.push (l[i]); i > 960)
                peak = std::max (peak, p);
        const double peakDb = 20.0 * std::log10 ((double) peak);
        CHECK (peakDb < -0.9, "limited true peak %.2f dBTP, ceiling -1", peakDb);
        CHECK (peakDb > -2.0, "limiter pulled down too far: %.2f dBTP", peakDb);

        std::vector<float> quiet (480, 0.1f), quiet2 (480, 0.1f);
        omx::TruePeakLimiter lim2;
        lim2.prepare (48000.0);
        lim2.process (quiet.data(), quiet2.data(), 480, ceiling);
        CHECK (quiet[0] == 0.0f && std::abs (quiet[100] - 0.1f) < 1e-6f, "under the ceiling: only the lookahead delay");
    });

    run ("Correlation meter: mono reads +1, inverted reads -1, silence reads 0", []
    {
        std::vector<float> a (4800), b (4800), c (4800);
        for (size_t i = 0; i < a.size(); ++i)
        {
            a[i] = (float) std::sin (0.05 * (double) i);
            b[i] = -a[i];
        }
        omx::CorrelationMeter same, inv, none;
        for (int k = 0; k < 10; ++k)
        {
            same.push (a.data(), a.data(), 4800, 48000.0);
            inv.push (a.data(), b.data(), 4800, 48000.0);
            none.push (c.data(), c.data(), 4800, 48000.0);
        }
        CHECK (same.value() > 0.99, "mono %.3f", same.value());
        CHECK (inv.value() < -0.99, "inverted %.3f", inv.value());
        CHECK (none.value() == 0.0, "silence %.3f", none.value());
    });

    run ("Automixer: the talking mic stays up, the others drop, power adds up to 1", []
    {
        omx::Automixer<3> mix;
        float levels[3] { 0.01f, 0.00001f, 0.5f };
        bool in[3] { true, true, false };
        float gains[3] {};
        for (int k = 0; k < 100; ++k)
            mix.process (levels, in, 0.01, gains);
        CHECK (gains[0] > 0.99f, "talker %.3f", gains[0]);
        CHECK (gains[1] < 0.05f, "quiet mic %.3f", gains[1]);
        CHECK (gains[2] == 1.0f, "a strip outside the group is untouched");
        CHECK (std::abs (gains[0] * gains[0] + gains[1] * gains[1] - 1.0f) < 0.01f, "power sum %.3f", gains[0] * gains[0] + gains[1] * gains[1]);

        float equal[3] { 0.01f, 0.01f, 0.0f };
        for (int k = 0; k < 100; ++k)
            mix.process (equal, in, 0.01, gains);
        CHECK (std::abs (gains[0] - 0.7071f) < 0.01f && std::abs (gains[1] - 0.7071f) < 0.01f, "two equal mics %.3f %.3f", gains[0], gains[1]);

        bool alone[3] { true, false, false };
        mix.process (equal, alone, 0.01, gains);
        CHECK (gains[0] == 1.0f, "a single automix mic stays at unity");
    });

    run ("Biquad: extreme frequencies above Nyquist are clamped and stay stable", []
    {
        Biquad p, ls, hs, bp;
        p.setPeak (44100.0, 30000.0, 1.0, 6.0);
        ls.setLowShelf (44100.0, 30000.0, 6.0);
        hs.setHighShelf (44100.0, 30000.0, 6.0);
        bp.setBandPass (44100.0, 30000.0, 1.4);
        float x = 1.0f;
        for (int i = 0; i < 4096; ++i)
        {
            x = bp.process (hs.process (ls.process (p.process (i == 0 ? 0.5f : 0.0f, 0), 0), 0), 0);
            CHECK (std::isfinite (x), "biquad went non-finite at sample %d", i);
            if (! std::isfinite (x)) break;
        }
    });

    run ("Reverb: dry bypass at mix=0, stereo width, pre-delay, finite tail across rates", []
    {
        for (const double sr : { 44100.0, 48000.0, 96000.0 })
        {
            omx::Reverb rev;
            rev.mix = 0.0f;
            rev.roomSize = 0.7f;
            rev.damping = 0.4f;
            rev.preDelayMs = 0.0f;
            rev.width = 1.0f;
            rev.prepare (sr);

            std::vector<float> l (512, 0.0f), r (512, 0.0f);
            l[0] = r[0] = 0.8f;
            rev.process (l.data(), r.data(), 512);
            CHECK (std::abs (l[0] - 0.8f) < 1.0e-5f && std::abs (r[0] - 0.8f) < 1.0e-5f,
                   "mix=0 should pass dry signal unchanged (%.1f Hz)", sr);

            // Enable wet mix + 20 ms pre-delay and feed a short burst -> stereo tail should ring out.
            rev.reset();
            rev.mix = 0.5f;
            rev.preDelayMs = 20.0f;
            rev.width = 1.0f;
            rev.reset();

            const int N = (int) (sr * 0.25);
            l.assign ((size_t) N, 0.0f);
            r.assign ((size_t) N, 0.0f);
            for (int i = 0; i < 64; ++i)
                l[(size_t) i] = r[(size_t) i] = 0.5f * std::sin (2.0f * std::numbers::pi_v<float> * 800.0f * i / (float) sr);

            rev.process (l.data(), r.data(), N);

            bool allFinite = true;
            double earlyWet = 0.0, tailEnergy = 0.0, diffEnergy = 0.0;
            const int preStart = 64 + 16;
            const int preSafeEnd = std::max (preStart, (int) (0.015 * sr));
            for (int i = preStart; i < preSafeEnd; ++i)
                earlyWet += std::abs (l[(size_t) i]);
            for (int i = (int) (0.060 * sr); i < N; ++i)
            {
                if (! std::isfinite (l[(size_t) i]) || ! std::isfinite (r[(size_t) i]))
                    allFinite = false;
                tailEnergy += l[(size_t) i] * l[(size_t) i];
                diffEnergy += std::abs (l[(size_t) i] - r[(size_t) i]);
            }
            CHECK (allFinite, "reverb produced non-finite output at %.1f Hz", sr);
            CHECK (earlyWet < 1.0e-4, "pre-delay failed to isolate burst before comb onset (%.6f)", earlyWet);
            CHECK (tailEnergy > 1.0e-4 && diffEnergy > 1.0e-4, "expected stereo reverb tail at %.1f Hz", sr);

            // Width = 0 collapses wet stereo into identical L/R channels.
            rev.width = 0.0f;
            rev.preDelayMs = 0.0f;
            rev.reset();
            l.assign (4096, 0.0f);
            r.assign (4096, 0.0f);
            for (int i = 0; i < 64; ++i)
                l[(size_t) i] = r[(size_t) i] = 0.4f;
            rev.process (l.data(), r.data(), 4096);
            double monoDiff = 0.0;
            for (int i = 0; i < 4096; ++i)
                monoDiff += std::abs (l[(size_t) i] - r[(size_t) i]);
            CHECK (monoDiff < 1.0e-3, "width=0 should match L and R wet paths (diff=%.5f)", monoDiff);
        }
    });

    run ("TruePeakLimiter: setReleaseSeconds clamps driven sine under ceiling", []
    {
        omx::TruePeakLimiter lim;
        lim.prepare (48000.0, 0.15f);
        lim.setReleaseSeconds (0.05f);

        const float ceiling = std::pow (10.0f, -1.0f / 20.0f);
        const float drive   = std::pow (10.0f, 12.0f / 20.0f);
        std::vector<float> l (2048), r (2048);
        for (int i = 0; i < 2048; ++i)
        {
            const float s = drive * std::sin (2.0f * std::numbers::pi_v<float> * 997.0f * i / 48000.0f);
            l[(size_t) i] = r[(size_t) i] = s;
        }

        const float minGain = lim.process (l.data(), r.data(), 2048, ceiling);
        float maxOut = 0.0f;
        bool allFinite = true;
        for (int i = 0; i < 2048; ++i)
        {
            allFinite = allFinite && std::isfinite (l[(size_t) i]) && std::isfinite (r[(size_t) i]);
            maxOut = std::max (maxOut, std::max (std::abs (l[(size_t) i]), std::abs (r[(size_t) i])));
        }
        CHECK (allFinite && minGain < 0.5f && maxOut <= ceiling + 1.0e-5f,
               "driven sine must clamp below ceiling %.4f (max=%.4f, minGain=%.4f)", ceiling, maxOut, minGain);
    });

    run ("VoiceChanger: all 6 radio/megaphone modes run cleanly and mix=0 passes dry signal", []
    {
        omx::VoiceChanger vc;
        vc.prepare (48000.0);

        omx::VoiceChangerSettings s;
        s.mix = 0.0f;
        std::vector<float> l (512, 0.25f), r (512, -0.25f);
        vc.process (l.data(), r.data(), 512, s);
        CHECK (std::abs (l[256] - 0.25f) < 1.0e-4f && std::abs (r[256] - (-0.25f)) < 1.0e-4f,
               "mix=0 should pass dry audio cleanly");

        s.mix = 1.0f;
        s.noise = 0.15f;
        s.grit = 0.35f;
        for (int m = 0; m < omx::kNumVoiceChangerModes; ++m)
        {
            s.mode = m;
            vc.reset();
            l.resize (1024); r.resize (1024);
            for (int i = 0; i < 1024; ++i)
            {
                const float x = 0.45f * std::sin (2.0f * std::numbers::pi_v<float> * 440.0f * i / 48000.0f);
                l[(size_t) i] = x;
                r[(size_t) i] = x * 0.8f;
            }
            vc.process (l.data(), r.data(), 1024, s);
            bool finite = true;
            double energy = 0.0;
            for (int i = 0; i < 1024; ++i)
            {
                finite = finite && std::isfinite (l[(size_t) i]) && std::isfinite (r[(size_t) i]);
                energy += l[(size_t) i] * l[(size_t) i];
            }
            CHECK (finite && energy > 0.1, "VoiceChanger mode %d failed (finite=%d, energy=%.4f)",
                   m, finite ? 1 : 0, energy);
        }
    });

    run ("ASIO bridge: a live engine requires matching sample rates in both directions", []
    {
        using namespace omx::drv;
        auto sec = std::make_unique<OpenMixVirtualSection>();
        initSection (*sec, 48000u, 128u);
        CHECK (engineRate (nullptr, 44100, 50) == EngineRate::Offline, "missing section");
        CHECK (engineRate (sec.get(), 44100, 50) == EngineRate::Offline, "mixer has not started");
        sec->engineOnline.store (1u);
        sec->heartbeatMs.store (50u);
        CHECK (engineRate (sec.get(), 48000, 60) == EngineRate::Matched, "matched start");
        CHECK (engineRate (sec.get(), 44100, 60) == EngineRate::Mismatch, "wrong DAW rate accepted");
        sec->sampleRate.store (44100u);
        CHECK (engineRate (sec.get(), 48000, 70) == EngineRate::Mismatch, "rate change ignored");
        CHECK (engineRate (sec.get(), 44100, 70) == EngineRate::Matched, "rate recovery");
        CHECK (engineRate (sec.get(), 44100, 51u + kStallTimeoutMs) == EngineRate::Offline, "stalled engine");
    });

    run ("OpenMixDriverABI: ring wrap, untrusted cursor clamping, and stall silence", []
    {
        auto sec = std::make_unique<omx::drv::OpenMixVirtualSection>();
        omx::drv::initSection (*sec, 48000u, 256u);
        sec->engineOnline.store (1u);
        sec->heartbeatMs.store (1000u);

        std::array<float, 512> inL {}, inR {}, outL {}, outR {};
        for (int iter = 0; iter < 40; ++iter) // wraps 20,480 frames (> 2x kRingFrames)
        {
            for (size_t i = 0; i < 512; ++i)
            {
                inL[i] = 0.5f * std::sin ((float) (iter * 512 + i) * 0.03f);
                inR[i] = -inL[i];
            }
            omx::drv::writeCaptureFrames (sec->captureBuses[0], inL.data(), inR.data(), 512);
            const uint64_t got = omx::drv::readCaptureFrames (*sec, sec->captureBuses[0],
                                                              outL.data(), outR.data(), 512, 1020u);
            CHECK (got == 512, "expected 512 frames on iter %d, got %llu", iter, (unsigned long long) got);
            if (iter > 0)
            {
                double err = 0.0;
                for (size_t i = 0; i < 512; ++i)
                    err += std::abs (outL[i] - inL[i]) + std::abs (outR[i] - inR[i]);
                CHECK (err < 1.0e-3, "ring mismatch on iter %d: err=%.6f", iter, err);
            }
        }

        // Simulate corrupted/untrusted consumer read cursor -> must clamp safely and never crash.
        sec->captureBuses[0].readFrame.store (0xdeadbeefdeadbeefull);
        const uint64_t recovered = omx::drv::readCaptureFrames (*sec, sec->captureBuses[0],
                                                                outL.data(), outR.data(), 256, 1020u);
        CHECK (recovered <= 256 && sec->captureBuses[0].readFrame.load() <= sec->captureBuses[0].writeFrame.load(),
               "corrupted readFrame cursor must clamp back into valid window");

        // Stalled engine (> kStallTimeoutMs) must emit clean digital silence (0.0f).
        std::fill (outL.begin(), outL.end(), 1.0f);
        std::fill (outR.begin(), outR.end(), 1.0f);
        const uint64_t stalledGot = omx::drv::readCaptureFrames (*sec, sec->captureBuses[0],
                                                                 outL.data(), outR.data(), 256,
                                                                 1000u + omx::drv::kStallTimeoutMs + 50u);
        float maxMag = 0.0f;
        for (size_t i = 0; i < 256; ++i)
            maxMag = std::max (maxMag, std::max (std::abs (outL[i]), std::abs (outR[i])));
        CHECK (stalledGot == 0 && maxMag == 0.0f, "stalled engine must emit pure silence");
    });

    run ("StripPreset: 5-mode VoicePad and snapshot arrays preserve Binaural slot", []
    {
        CHECK (omx::kPresetNumPadModes == 5 && omx::kPresetNumPadSnaps == 4,
               "expected 5 VoicePad modes and 4 snapshots in StripPreset");
        omx::StripPreset p;
        for (int m = 0; m < omx::kPresetNumPadModes; ++m)
            CHECK (p.padModeX[(size_t) m] == 0.0f && p.padModeY[(size_t) m] == -1.0f,
                   "mode %d default should be neutral (0, -1)", m);
        p.padMode = 4;   // Binaural 3D 7.1
        p.padModeX[4] = -0.75f;
        p.padModeY[4] = 0.65f;
        p.padSnapSaved[2] = true;
        p.padSnapMode[2] = 4;
        p.padSnapX[2][4] = 0.9f;
        p.padSnapY[2][4] = 0.8f;

        const omx::StripPreset copy = p;
        CHECK (copy.padMode == 4 && copy.padModeX[4] == -0.75f && copy.padModeY[4] == 0.65f
               && copy.padSnapSaved[2] && copy.padSnapX[2][4] == 0.9f && copy.padSnapY[2][4] == 0.8f,
               "Binaural 5th mode coordinates lost in StripPreset copy");
    });

    run ("Biquad: SSE2 processStereo and processBlockStereo match scalar process", []
    {
        auto verifyFilter = [] (auto&& setupFilter, const char* label)
        {
            Biquad scalar, simdSample, simdBlock;
            setupFilter (scalar);
            setupFilter (simdSample);
            setupFilter (simdBlock);

            Lcg rng;
            constexpr int N = 512;
            std::vector<float> blkL (N), blkR (N), refL (N), refR (N);
            float maxSampleErr = 0.0f;

            for (int i = 0; i < N; ++i)
            {
                const float xL = (float) rng.next();
                const float xR = (float) rng.next() * 0.73f;
                blkL[(size_t) i] = xL;
                blkR[(size_t) i] = xR;

                refL[(size_t) i] = scalar.process (xL, 0);
                refR[(size_t) i] = scalar.process (xR, 1);

                float sL = xL, sR = xR;
                simdSample.processStereo (sL, sR);
                maxSampleErr = std::max (maxSampleErr,
                    std::max (std::abs (sL - refL[(size_t) i]), std::abs (sR - refR[(size_t) i])));
            }

            // Exercise multi-chunk block processing to verify delay state z1/z2 carry-over across calls.
            simdBlock.processBlockStereo (blkL.data(), blkR.data(), 137);
            simdBlock.processBlockStereo (blkL.data() + 137, blkR.data() + 137, N - 137);

            float maxBlockErr = 0.0f;
            for (int i = 0; i < N; ++i)
                maxBlockErr = std::max (maxBlockErr,
                    std::max (std::abs (blkL[(size_t) i] - refL[(size_t) i]),
                              std::abs (blkR[(size_t) i] - refR[(size_t) i])));

            CHECK (maxSampleErr < 1.0e-6f, "%s processStereo mismatch: %.9f", label, maxSampleErr);
            CHECK (maxBlockErr  < 1.0e-6f, "%s processBlockStereo mismatch: %.9f", label, maxBlockErr);
        };

        verifyFilter ([] (Biquad& b) { b.setSymmetricPeak (48000.0, 1250.0, 2.2, 7.5); },  "SymmetricPeak+7.5dB");
        verifyFilter ([] (Biquad& b) { b.setSymmetricPeak (48000.0, 3400.0, 1.4, -9.0); }, "SymmetricPeak-9dB");
        verifyFilter ([] (Biquad& b) { b.setLowShelf (48000.0, 120.0, 5.0); },             "LowShelf");
        verifyFilter ([] (Biquad& b) { b.setHighShelf (48000.0, 8500.0, -6.0); },          "HighShelf");
        verifyFilter ([] (Biquad& b) { b.setHighPass (48000.0, 95.0); },                   "HighPass");
        verifyFilter ([] (Biquad& b) { b.setLowPass (48000.0, 14000.0); },                 "LowPass");
    });

    run ("Pro-Q 4 EQ: shapes, 48 dB/oct cuts, Mid/Side split, Dynamic EQ, AutoGain & Solo", [&]
    {
        // 1. 48 dB/oct Low Cut @ 400 Hz: deep attenuation at 100 Hz, transparent at 2 kHz
        {
            omx::ParametricEq eq;
            eq.shape[0] = omx::EqShape::LowCut;
            eq.slope[0] = omx::EqSlope::dB48;
            eq.hz[0] = 400.0f;
            eq.q[0] = 0.707f;
            eq.prepare (48000.0);

            auto lo = sine (0.25f, 100.0, 48000), loR = lo;
            eq.process (lo.data(), loR.data(), (int) lo.size());
            const float cutDb = omx::toDb (peakOf (lo, 24000) / 0.25f);
            CHECK (cutDb < -30.0f, "48 dB/oct LowCut @ 400 Hz should crush 100 Hz (>30 dB), got %+.2f dB", cutDb);

            eq.reset();
            auto hi = sine (0.25f, 2000.0, 48000), hiR = hi;
            eq.process (hi.data(), hiR.data(), (int) hi.size());
            const float passDb = omx::toDb (peakOf (hi, 24000) / 0.25f);
            CHECK (std::abs (passDb) < 0.5f, "48 dB/oct LowCut @ 400 Hz altered 2 kHz by %+.2f dB", passDb);
        }

        // 2. Surgical Notch & Tilt Shelf
        {
            omx::ParametricEq eq;
            eq.shape[1] = omx::EqShape::Notch;
            eq.slope[1] = omx::EqSlope::dB24;
            eq.hz[1] = 1000.0f;
            eq.q[1] = 8.0f;
            eq.prepare (48000.0);
            auto n1k = sine (0.25f, 1000.0, 48000), n1kR = n1k;
            eq.process (n1k.data(), n1kR.data(), (int) n1k.size());
            CHECK (omx::toDb (peakOf (n1k, 24000) / 0.25f) < -18.0f, "Notch did not deeply cut target frequency");
        }

        {
            omx::ParametricEq eq;
            eq.shape[2] = omx::EqShape::TiltShelf;
            eq.hz[2] = 1000.0f;
            eq.db[2] = 8.0f;
            eq.prepare (48000.0);
            auto lo = sine (0.2f, 100.0, 48000), loR = lo;
            eq.process (lo.data(), loR.data(), (int) lo.size());
            eq.reset();
            auto hi = sine (0.2f, 10000.0, 48000), hiR = hi;
            eq.process (hi.data(), hiR.data(), (int) hi.size());
            const float loDb = omx::toDb (peakOf (lo, 24000) / 0.2f);
            const float hiDb = omx::toDb (peakOf (hi, 24000) / 0.2f);
            CHECK (loDb < -2.5f && hiDb > 2.5f, "TiltShelf +8 dB wrong: 100Hz=%+.2f dB, 10k=%+.2f dB", loDb, hiDb);
        }

        // 3. Mid/Side placement isolation
        {
            omx::ParametricEq eq;
            eq.shape[3] = omx::EqShape::Bell;
            eq.placement[3] = omx::EqPlacement::Mid;
            eq.hz[3] = 1000.0f;
            eq.db[3] = 10.0f;
            eq.prepare (48000.0);

            auto sL = sine (0.2f, 1000.0, 48000), sR = sL;
            for (auto& v : sR) v = -v; // pure Side signal
            eq.process (sL.data(), sR.data(), (int) sL.size());
            const float sideWithMidBand = omx::toDb (peakOf (sL, 24000) / 0.2f);
            CHECK (std::abs (sideWithMidBand) < 0.2f, "Mid band should leave pure Side signal alone, got %+.2f dB", sideWithMidBand);

            eq.placement[3] = omx::EqPlacement::Side;
            eq.prepare (48000.0);
            auto sL2 = sine (0.2f, 1000.0, 48000), sR2 = sL2;
            for (auto& v : sR2) v = -v;
            eq.process (sL2.data(), sR2.data(), (int) sL2.size());
            const float sideWithSideBand = omx::toDb (peakOf (sL2, 24000) / 0.2f);
            CHECK (sideWithSideBand > 8.0f, "Side band should boost pure Side signal, got %+.2f dB", sideWithSideBand);
        }

        // 4. Dynamic EQ compresses loud peaks smoothly
        {
            omx::ParametricEq eq;
            eq.shape[4] = omx::EqShape::Bell;
            eq.hz[4] = 1000.0f;
            eq.q[4] = 2.0f;
            eq.db[4] = 0.0f;
            eq.dynRangeDb[4] = -12.0f;
            eq.dynAuto[4] = false;
            eq.dynThresholdDb[4] = -30.0f;
            eq.prepare (48000.0);

            auto sig = sine (0.25f, 1000.0, 48000), sigR = sig;
            eq.process (sig.data(), sigR.data(), (int) sig.size());
            const float outDb = omx::toDb (peakOf (sig, 36000) / 0.25f);
            CHECK (eq.dynAppliedDb[4] < -3.0f && outDb < -3.0f,
                   "Dynamic EQ should attenuate above threshold: dyn=%.2f dB, out=%+.2f dB", eq.dynAppliedDb[4], outDb);
        }

        // 5. Auto-Gain + Band Solo audition
        {
            omx::ParametricEq eq;
            eq.shape[0] = omx::EqShape::Bell;
            eq.hz[0] = 1000.0f;
            eq.q[0] = 0.7f;
            eq.db[0] = 10.0f;
            eq.autoGain = true;
            eq.prepare (48000.0);

            auto sig = sine (0.2f, 1000.0, 48000), sigR = sig;
            eq.process (sig.data(), sigR.data(), (int) sig.size());
            const float gainNoTrim = 10.0f;
            const float gainAuto = omx::toDb (peakOf (sig, 24000) / 0.2f);
            CHECK (gainAuto < gainNoTrim - 1.0f, "AutoGain did not pull down overall boost (%+.2f dB)", gainAuto);

            eq.soloBand = 0;
            eq.prepare (48000.0);
            auto lo = sine (0.2f, 60.0, 48000), loR = lo;
            eq.process (lo.data(), loR.data(), (int) lo.size());
            CHECK (omx::toDb (peakOf (lo, 24000) / 0.2f) < -18.0f, "Band solo @ 1 kHz failed to reject 60 Hz");
        }
    });

    run ("Pro-Suite DSP: Gate, Compressor, DeEsser, Reverb, and TruePeakLimiter upgrades", []
    {
        auto makeSine = [] (float amp, double hz, int n, double fs = 48000.0)
        {
            std::vector<float> buf ((size_t) n);
            for (int i = 0; i < n; ++i)
                buf[(size_t) i] = amp * (float) std::sin (2.0 * std::numbers::pi * hz * i / fs);
            return buf;
        };
        auto peakRange = [] (const std::vector<float>& b, int from, int to)
        {
            float p = 0.0f;
            const int end = std::min (to, (int) b.size());
            for (int i = std::max (0, from); i < end; ++i)
                p = std::max (p, std::abs (b[(size_t) i]));
            return p;
        };

        // 1. Gate: hysteresis holds open in gap, scHpf ignores 60 Hz rumble, lookahead pre-opens
        {
            omx::Gate gate;
            gate.thresholdDb  = -20.0f;
            gate.hysteresisDb = 8.0f;   // closes only below -28 dBFS
            gate.rangeDb      = -40.0f;
            gate.attackMs     = 0.5f;
            gate.holdMs       = 0.0f;
            gate.releaseMs    = 20.0f;
            gate.prepare (48000.0);

            auto loud = makeSine (omx::toGain (-14.0f), 1000.0, 12000), loudR = loud;
            gate.process (loud.data(), loudR.data(), (int) loud.size());
            CHECK (gate.lastInputDb > -15.5f && gate.lastInputDb < -12.5f,
                   "Gate lastInputDb telemetry inaccurate: %.2f dB", gate.lastInputDb);

            // Drop to -24 dBFS (inside -28..-20 dB hysteresis window): should remain open (~0 dB gain)
            auto mid = makeSine (omx::toGain (-24.0f), 1000.0, 12000), midR = mid;
            const float midMinGain = gate.process (mid.data(), midR.data(), (int) mid.size());
            CHECK (midMinGain > 0.9f, "Gate closed prematurely inside hysteresis window (minGain=%.3f)", midMinGain);

            // Drop to -34 dBFS (below -28 dB close threshold): should clamp down near rangeDb
            auto quiet = makeSine (omx::toGain (-34.0f), 1000.0, 24000), quietR = quiet;
            const float quietMinGain = gate.process (quiet.data(), quietR.data(), (int) quiet.size());
            CHECK (omx::toDb (quietMinGain) < -20.0f, "Gate failed to close below hysteresis (minGain=%.2f dB)", omx::toDb (quietMinGain));

            // Sidechain HPF @ 250 Hz rejects 60 Hz rumble below threshold while opening on 500 Hz
            gate.scHpfHz = 250.0f;
            gate.hysteresisDb = 2.0f;
            gate.prepare (48000.0);
            auto rumble = makeSine (omx::toGain (-12.0f), 60.0, 24000), rumbleR = rumble;
            const float rumbleMinGain = gate.process (rumble.data(), rumbleR.data(), (int) rumble.size());
            CHECK (omx::toDb (rumbleMinGain) < -20.0f, "Gate scHpf @ 250 Hz should keep gate closed on 60 Hz (%.2f dB)", omx::toDb (rumbleMinGain));

            // Lookahead preserves leading edge of a transient after silence
            gate.scHpfHz = 20.0f;
            gate.lookaheadMs = 5.0f;
            gate.prepare (48000.0);
            std::vector<float> sil (12000, 0.0f), silR (12000, 0.0f);
            gate.process (sil.data(), silR.data(), (int) sil.size());
            std::vector<float> stepL (4800, 0.5f), stepR (4800, 0.5f);
            gate.process (stepL.data(), stepR.data(), (int) stepL.size());
            const int laSamp = (int) std::lround (0.005 * 48000.0);
            CHECK (stepL[(size_t) (laSamp + 24)] > 0.35f,
                   "Gate 5 ms lookahead should catch step transient cleanly (got %.3f)", stepL[(size_t) (laSamp + 24)]);
        }

        // 2. Compressor: Styles, manual makeup, parallel mix, and sidechain HPF
        {
            const float dryAmp = omx::toGain (-8.0f);
            for (int st = (int) omx::Compressor::Style::Clean; st <= (int) omx::Compressor::Style::Punch; ++st)
            {
                omx::Compressor c;
                c.thresholdDb = -24.0f;
                c.ratio = 4.0f;
                c.style = st;
                c.autoMakeup = false;
                c.manualMakeupDb = 0.0f;
                c.prepare (48000.0);
                auto sig = makeSine (dryAmp, 1000.0, 24000), sigR = sig;
                const float minGain = c.process (sig.data(), sigR.data(), (int) sig.size());
                CHECK (minGain < 0.7f && c.lastInputDb > -9.5f,
                       "Comp style %d did not compress or report input dB (minGain=%.3f, in=%.2f)", st, minGain, c.lastInputDb);
            }

            omx::Compressor manual;
            manual.thresholdDb = -10.0f;
            manual.autoMakeup = false;
            manual.manualMakeupDb = 6.0f;
            manual.mix = 1.0f;
            manual.prepare (48000.0);
            auto quiet = makeSine (0.1f, 1000.0, 12000), quietR = quiet;
            manual.process (quiet.data(), quietR.data(), (int) quiet.size());
            const float gainDb = omx::toDb (peakRange (quiet, 6000, 12000) / 0.1f);
            CHECK (std::abs (gainDb - 6.0f) < 0.5f, "Manual +6 dB makeup wrong: %+.2f dB", gainDb);

            // Mix = 0% leaves signal completely dry despite heavy threshold
            manual.thresholdDb = -40.0f;
            manual.manualMakeupDb = -6.0f;
            manual.mix = 0.0f;
            manual.prepare (48000.0);
            auto dryCheck = makeSine (0.4f, 1000.0, 12000), dryCheckR = dryCheck;
            manual.process (dryCheck.data(), dryCheckR.data(), (int) dryCheck.size());
            const float dryRatio = peakRange (dryCheck, 6000, 12000) / 0.4f;
            CHECK (std::abs (dryRatio - 1.0f) < 0.02f, "Compressor mix=0%% altered dry level (ratio=%.3f)", dryRatio);

            // Sidechain HPF @ 250 Hz avoids pumping on 50 Hz sub-bass (compare against bypassed SC HPF)
            manual.thresholdDb = -18.0f;
            manual.mix = 1.0f;
            manual.manualMakeupDb = 0.0f;
            manual.scHpfHz = 20.0f;
            manual.prepare (48000.0);
            auto subBypassed = makeSine (0.5f, 50.0, 24000), subBypassedR = subBypassed;
            const float subNoHpfGain = manual.process (subBypassed.data(), subBypassedR.data(), (int) subBypassed.size());
            manual.scHpfHz = 250.0f;
            manual.prepare (48000.0);
            auto sub = makeSine (0.5f, 50.0, 24000), subR = sub;
            const float subGain = manual.process (sub.data(), subR.data(), (int) sub.size());
            CHECK (subNoHpfGain < 0.75f && subGain > 0.9f,
                   "Comp scHpf @ 250 Hz failed to ignore 50 Hz sub-bass (noHpf=%.3f, withHpf=%.3f)", subNoHpfGain, subGain);
        }

        // 3. DeEsser: wideband mode & listen solo audition
        {
            omx::DeEsser ds;
            ds.thresholdDb = -30.0f;
            ds.maxReductionDb = 12.0f;
            ds.detectorHz = 6500.0f;
            ds.wideband = true;
            ds.prepare (48000.0);
            auto sib = makeSine (0.25f, 6500.0, 16000), sibR = sib;
            const float minGain = ds.process (sib.data(), sibR.data(), (int) sib.size());
            CHECK (minGain < 0.5f && ds.lastSidechainDb > -20.0f,
                   "DeEsser wideband failed to attenuate 6.5 kHz sibilance (minGain=%.3f, sc=%.2f)", minGain, ds.lastSidechainDb);

            ds.listen = true;
            ds.prepare (48000.0);
            auto low = makeSine (0.25f, 200.0, 16000), lowR = low;
            ds.process (low.data(), lowR.data(), (int) low.size());
            const float lowRejDb = omx::toDb (peakRange (low, 8000, 16000) / 0.25f);
            CHECK (lowRejDb < -18.0f, "DeEsser Listen mode failed to isolate sibilance from 200 Hz (%+.2f dB)", lowRejDb);
        }

        // 4. Reverb: Brightness high-shelf & wet HPF cutoff
        {
            auto impulseRms = [] (float bright, float hpf, double testHz)
            {
                omx::Reverb rv;
                rv.roomSize = 0.65f;
                rv.damping = 0.25f;
                rv.preDelayMs = 0.0f;
                rv.mix = 1.0f;
                rv.brightness = bright;
                rv.hpfHz = hpf;
                rv.prepare (48000.0);

                const int N = 24000;
                std::vector<float> l (N, 0.0f), r (N, 0.0f);
                const int burst = 1200;
                for (int i = 0; i < burst; ++i)
                    l[(size_t) i] = r[(size_t) i] = 0.4f * (float) std::sin (2.0 * std::numbers::pi * testHz * i / 48000.0);
                rv.process (l.data(), r.data(), N);
                double e = 0.0;
                for (int i = 3000; i < N; ++i)
                    e += (double) l[(size_t) i] * l[(size_t) i];
                return std::sqrt (e / (N - 3000));
            };
            const double brightHi = impulseRms (+1.0f, 80.0f, 8000.0);
            const double darkHi   = impulseRms (-1.0f, 80.0f, 8000.0);
            CHECK (brightHi > darkHi * 1.5, "Reverb brightness +1 should exceed -1 tail at 8 kHz (%.5f vs %.5f)", brightHi, darkHi);

            const double subOpen = impulseRms (0.0f, 20.0f, 60.0);
            const double subCut  = impulseRms (0.0f, 400.0f, 60.0);
            CHECK (subCut < subOpen * 0.4, "Reverb HPF @ 400 Hz should reject 60 Hz wet energy (%.5f vs %.5f)", subCut, subOpen);
        }

        // 5. TruePeakLimiter: all 4 Style modes enforce ceiling & report lastOutDb
        {
            const float ceilingDb = -6.0f;
            const float ceilingLin = omx::toGain (ceilingDb);
            for (int st = (int) omx::TruePeakLimiter::Style::Transparent; st <= (int) omx::TruePeakLimiter::Style::Dynamic; ++st)
            {
                omx::TruePeakLimiter lim;
                lim.style = st;
                lim.prepare (48000.0, 0.08f);
                auto hot = makeSine (1.5f, 997.0, 24000), hotR = hot;
                const float minGain = lim.process (hot.data(), hotR.data(), (int) hot.size(), ceilingLin);
                const float outPeak = peakRange (hot, 200, 24000);
                CHECK (minGain < 0.5f && outPeak <= ceilingLin + 1.0e-4f
                       && lim.lastOutDb <= ceilingDb + 0.5f && lim.lastOutDb > ceilingDb - 6.0f,
                       "Limiter style %d breached ceiling or telemetry (peak=%.4f vs %.4f, lastOut=%.2f)",
                       st, outPeak, ceilingLin, lim.lastOutDb);
            }
        }

        // 6. Compressor TTM ("To The Max") 3-band upward + downward & 0..200% Mix
        {
            omx::Compressor ttm;
            ttm.style = (int) omx::Compressor::Style::TTM;
            ttm.thresholdDb = -18.0f;
            ttm.ratio = 4.0f;
            ttm.attackMs = 2.0f;
            ttm.releaseMs = 80.0f;
            ttm.autoMakeup = false;
            ttm.manualMakeupDb = 0.0f;
            ttm.mix = 1.0f;
            ttm.prepare (48000.0);

            // Loud 50 Hz low end (-6 dBFS) + quiet 6 kHz top end (-44 dBFS) processed together:
            // Low band should compress downward (< -4 dB) while High band lifts upward (> +2 dB).
            const int N = 24000;
            std::vector<float> dualL (N), dualR (N);
            const float lowAmp = omx::toGain (-6.0f), hiAmp = omx::toGain (-44.0f);
            for (int i = 0; i < N; ++i)
            {
                const float s = lowAmp * (float) std::sin (2.0 * std::numbers::pi * 50.0 * i / 48000.0)
                              + hiAmp  * (float) std::sin (2.0 * std::numbers::pi * 6000.0 * i / 48000.0);
                dualL[(size_t) i] = dualR[(size_t) i] = s;
            }
            const float minDownGain = ttm.process (dualL.data(), dualR.data(), N);
            CHECK (minDownGain < 0.7f
                   && ttm.ttmBandDb[0] < -4.0f
                   && ttm.ttmBandDb[2] > 2.0f,
                   "TTM should crush loud 50 Hz downward (%.2f dB) and lift quiet 6 kHz upward (%+.2f dB)",
                   ttm.ttmBandDb[0], ttm.ttmBandDb[2]);

            // Noise floor guard: -72 dBFS should not trigger massive upward gain blast
            ttm.prepare (48000.0);
            auto floorSig = makeSine (omx::toGain (-72.0f), 1000.0, N), floorSigR = floorSig;
            ttm.process (floorSig.data(), floorSigR.data(), N);
            CHECK (ttm.ttmBandDb[1] < 0.5f, "TTM boosted -72 dBFS noise floor unexpectedly (%+.2f dB)", ttm.ttmBandDb[1]);

            // Extreme parallel Mix = 200% amplifies compression delta vs Mix = 100%
            auto runMix = [&] (float mixVal)
            {
                omx::Compressor c;
                c.style = (int) omx::Compressor::Style::TTM;
                c.thresholdDb = -18.0f;
                c.ratio = 4.0f;
                c.autoMakeup = false;
                c.mix = mixVal;
                c.prepare (48000.0);
                auto sig = makeSine (omx::toGain (-42.0f), 1000.0, 24000), sigR = sig;
                c.process (sig.data(), sigR.data(), (int) sig.size());
                return peakRange (sig, 18000, 24000);
            };
            const float p100 = runMix (1.0f), p200 = runMix (2.0f);
            CHECK (p200 > p100 * 1.25f, "TTM Mix=200%% should exceed Mix=100%% upward delta (%.4f vs %.4f)", p200, p100);
        }
    });

    run ("ClockBridge: 64-frame mix survives a 4.5 ms early 480-frame output after settling", []
    {
        for (const double rate : { 44100.0, 48000.0 })
        {
            ClockBridge bridge (32768, true);
            float input[64], l[480], r[480];
            std::fill_n (input, 64, 0.5f);
            const float* data[] { input, input };
            int written = 0, missed = 0;
            // Wait for two reductions in the jitter margin before advancing
            // one device callback. The next one returns to the original grid.
            for (int i = 1; i <= (int) (rate * 42 / 480); ++i)
            {
                double deadline = i * 480.0;
                if (i == (int) (rate * 20 / 480))
                    deadline -= rate * 0.0045;
                while (written < deadline)
                {
                    bridge.write (data, 2, 64, rate);
                    written += 64;
                }
                bridge.read (l, r, 480, rate);
                if (i > 5 && (l[200] < 0.3f || r[200] < 0.3f)) ++missed;
            }
            CHECK (bridge.underruns == 0 && bridge.overruns == 0 && missed == 0,
                   "early device callback lost %d blocks at %.0f Hz", missed, rate);
            CHECK (bridge.getDelayMs() < 17.0f, "unnecessary margin at %.0f Hz", rate);
        }
    });

    run ("ClockBridge: 44.1 kHz output on a 10 ms device clock keeps its jitter reserve", []
    {
        for (int offset = 0; offset < 10; ++offset)
        {
            ClockBridge bridge (32768, true);
            float input[64], l[480], r[480];
            std::fill_n (input, 64, 0.5f);
            const float* data[] { input, input };
            int written = 0, missed = 0;
            // At 44.1 kHz a 480-frame read falls between successive 10 ms
            // Windows engine ticks. Vary the starting phase of the two clocks.
            for (int i = 1; i <= 1800; ++i)
            {
                const double tick = std::ceil ((i * 480000.0 / 44100 - offset) / 10);
                const double deadline = (tick * 10 + offset) * 44.1;
                while (written < deadline - 1.e-7)
                {
                    bridge.write (data, 2, 64, 44100);
                    written += 64;
                }
                bridge.read (l, r, 480, 44100);
                if (i > 5 && (l[200] < 0.3f || r[200] < 0.3f)) ++missed;
            }
            CHECK (bridge.underruns == 0 && bridge.overruns == 0 && missed == 0,
                   "missed %d blocks at clock offset %d ms", missed, offset);
            CHECK (bridge.getDelayMs() < 20.0f, "excessive delay at offset %d ms", offset);
        }
    });

    run ("ClockBridge: a jittery low-latency device settles instead of retrying a failed margin", []
    {
        ClockBridge bridge (1 << 15, true);
        constexpr int block = 128;
        std::vector<float> wl (block, 0.1f), wr (block, 0.1f), rl (block), rr (block);
        Lcg rng;
        double writerSched = 0.0, readerSched = 0.0, nextWriter = 0.0, nextReader = 0.0;
        int uHalf = -1;
        while (std::min (nextWriter, nextReader) < 180.0)
        {
            if (nextWriter <= nextReader)
            {
                const float* chans[2] { wl.data(), wr.data() };
                bridge.write (chans, 2, block, 48000.0);
                writerSched += block / 48000.0;
                nextWriter = writerSched + rng.next() * 0.004;   // +/-4 ms: more than the minimum margin covers
            }
            else
            {
                bridge.read (rl.data(), rr.data(), block, 48000.0);
                if (nextReader >= 90.0 && uHalf < 0)
                    uHalf = bridge.underruns.load();
                readerSched += block / 48000.0;
                nextReader = readerSched + rng.next() * 0.004;
            }
        }
        const int late = bridge.underruns.load() - uHalf;
        CHECK (late == 0, "margin kept cycling back to one that underran: %d underruns in the last 90 s", late);
        CHECK (bridge.getDelayFrames() > 2 * block, "delay should cover both blocks, got %.0f", bridge.getDelayFrames());
    });

    run ("ClockBridge: rare long writer stalls (10 ms HDMI main device) settle within a few underruns", []
    {
        ClockBridge bridge (1 << 15, true);
        constexpr int wBlock = 480, rBlock = 128;
        std::vector<float> wl (wBlock, 0.1f), wr (wBlock, 0.1f), rl (rBlock), rr (rBlock);
        Lcg rng;
        double writerSched = 0.0, readerSched = 0.0, nextWriter = 0.0, nextReader = 0.0, nextStall = 5.0;
        int uHalf = -1;
        while (std::min (nextWriter, nextReader) < 300.0)
        {
            if (nextWriter <= nextReader)
            {
                const float* chans[2] { wl.data(), wr.data() };
                bridge.write (chans, 2, wBlock, 48000.0);
                writerSched += wBlock / 48000.0;
                nextWriter = writerSched + rng.next() * 0.001;
                if (writerSched >= nextStall)   // a callback ~12 ms late, then it catches up
                {
                    nextWriter = writerSched + 0.012;
                    nextStall += 7.0;
                }
            }
            else
            {
                bridge.read (rl.data(), rr.data(), rBlock, 48000.0);
                if (nextReader >= 150.0 && uHalf < 0)
                    uHalf = bridge.underruns.load();
                readerSched += rBlock / 48000.0;
                nextReader = readerSched + rng.next() * 0.0005;
            }
        }
        const int total = bridge.underruns.load(), late = total - uHalf;
        CHECK (late == 0, "still underrunning after 150 s: %d late, %d total", late, total);
        CHECK (total <= 6, "took %d underruns to settle", total);
    });

    run ("ClockBridge: a VAC cable running 1.1-1.5% fast (wandering and wobbling) is followed, not underrun", []
    {
        constexpr int wBlock = 480, rBlock = 128;
        // Runs a 480-in / 128-out link for `seconds`; the reader's clock goes from skew0 to skew1.
        // Returns {underruns + overruns after settleAt, total underruns}.
        auto simulate = [] (ClockBridge& bridge, double seconds, double settleAt, double skew0, double skew1)
        {
            std::vector<float> wl (wBlock, 0.1f), wr (wBlock, 0.1f), rl (rBlock), rr (rBlock);
            Lcg rng;
            double writerSched = 0.0, readerSched = 0.0, nextWriter = 0.0, nextReader = 0.0;
            int settled = -1;
            while (std::min (nextWriter, nextReader) < seconds)
            {
                if (nextWriter <= nextReader)
                {
                    const float* chans[2] { wl.data(), wr.data() };
                    bridge.write (chans, 2, wBlock, 48000.0);
                    writerSched += wBlock / 48000.0;
                    nextWriter = writerSched + rng.next() * 0.001;
                }
                else
                {
                    bridge.read (rl.data(), rr.data(), rBlock, 48000.0);
                    if (nextReader >= settleAt && settled < 0)
                        settled = bridge.underruns.load() + bridge.overruns.load();
                    const double skew = skew0 + (skew1 - skew0) * readerSched / seconds
                                      + 0.0025 * std::sin (readerSched * 0.314);   // VAC wobbles ~0.25% (20 s period)
                    readerSched += rBlock / (48000.0 * skew);
                    nextReader = readerSched + rng.next() * 0.0005;
                }
            }
            return std::pair<int, int> { bridge.underruns.load() + bridge.overruns.load() - settled,
                                         bridge.underruns.load() };
        };

        for (const auto [skew0, skew1] : { std::pair { 1.011, 1.015 }, std::pair { 0.989, 0.985 } })
        {
            ClockBridge bridge (1 << 15, true);
            bridge.prepareCableOutput();
            const auto [late, total] = simulate (bridge, 120.0, 15.0, skew0, skew1);
            CHECK (late == 0, "skew %.3f->%.3f: %d dropouts after 15 s (%d underruns total)", skew0, skew1, late, total);
            CHECK (total <= 4, "skew %.3f->%.3f: %d underruns before locking on", skew0, skew1, total);
            CHECK (bridge.getDelayMs() < 25.0f, "skew %.3f->%.3f: buffer grew to %.1f ms", skew0, skew1,
                   bridge.getDelayMs());

            // The device resets (an app started listening): the new bridge starts from the learned ratio.
            ClockBridge reopened (1 << 15, true);
            reopened.prepareCableOutput();
            reopened.seedRateRatio (bridge.getAppliedRatio());
            const auto [lateR, totalR] = simulate (reopened, 30.0, 0.0, skew1, skew1);
            CHECK (totalR == 0 && lateR == 0, "skew %.3f: reopened bridge dropped out %d times", skew1, totalR);
        }
    });

    run ("ClockBridge: low-latency IAudioClient3 128-sample mode stays xrun-free and switches cleanly", []
    {
        ClockBridge bridge (1 << 15, true);
        CHECK (bridge.isLowLatency(), "lowLatency constructor flag not set");

        constexpr int block = 128;
        std::vector<float> wl (block), wr (block), rl (block), rr (block);
        Lcg rng;
        double writerSched = 0.0, readerSched = 0.0, nextWriter = 0.0, nextReader = 0.0, phase = 0.0;
        const double writerActual = 48000.0 * (1.0 + 200e-6);
        int uWarmup = -1;

        while (std::min (nextWriter, nextReader) < 60.0)
        {
            if (nextWriter <= nextReader)
            {
                for (int i = 0; i < block; ++i)
                {
                    wl[(size_t) i] = wr[(size_t) i] = (float) std::sin (phase);
                    phase += 2.0 * std::numbers::pi * 1000.0 / writerActual;
                }
                const float* chans[2] { wl.data(), wr.data() };
                bridge.write (chans, 2, block, 48000.0);
                writerSched += block / writerActual;
                nextWriter = writerSched + rng.next() * 0.0005;   // +/-0.5 ms USB/2.4GHz isochronous jitter
            }
            else
            {
                bridge.read (rl.data(), rr.data(), block, 48000.0);
                if (nextReader >= 1.0 && uWarmup < 0)
                    uWarmup = bridge.underruns.load();
                readerSched += block / 48000.0;
                nextReader = readerSched + rng.next() * 0.0005;
            }
        }

        const int uAfter = bridge.underruns.load() - std::max (0, uWarmup);
        CHECK (uAfter == 0 && bridge.overruns.load() == 0,
               "low-latency 128-smp bridge had %d underruns, %d overruns", uAfter, bridge.overruns.load());

        // Live toggle between low-latency and conservative mode re-primes safely without NaNs
        bridge.setLowLatency (false);
        CHECK (! bridge.isLowLatency(), "setLowLatency(false) failed");
        const float* chans[2] { wl.data(), wr.data() };
        for (int i = 0; i < 24; ++i)
        {
            bridge.write (chans, 2, block, 48000.0);
            bridge.read (rl.data(), rr.data(), block, 48000.0);
        }
        CHECK (! AudioSafety::containsNonFinite (rl.data(), block), "non-finite samples after live mode toggle");
    });

    run ("SIMD DSP parity: SSE2 TruePeak, DcBlocker, KWeighting, blockMeanSquare, and NonFinite tail lanes", []
    {
        constexpr int N = 139;   // prime length exercises 8-wide, 4-wide, and scalar tail paths
        std::vector<float> sigL (N), sigR (N);
        for (int i = 0; i < N; ++i)
        {
            sigL[(size_t) i] = 0.6f * (float) std::sin (0.13 * i) - 0.12f;
            sigR[(size_t) i] = 0.5f * (float) std::cos (0.29 * i) + 0.09f;
        }

        // 1. DcBlocker stereo SSE2 vs scalar channel-by-channel
        {
            AudioSafety::DcBlocker dcSse, dcRef;
            dcSse.prepare (48000.0);
            dcRef.prepare (48000.0);
            auto l1 = sigL, r1 = sigR, l2 = sigL, r2 = sigR;
            dcSse.processStereo (l1.data(), r1.data(), N);
            dcRef.process (l2.data(), N, 0);
            dcRef.process (r2.data(), N, 1);
            float maxDiff = 0.0f;
            for (int i = 0; i < N; ++i)
                maxDiff = std::max ({ maxDiff, std::abs (l1[(size_t) i] - l2[(size_t) i]), std::abs (r1[(size_t) i] - r2[(size_t) i]) });
            CHECK (maxDiff < 1.0e-6f, "DcBlocker::processStereo diverged from scalar (%g)", maxDiff);
        }

        // 2. KWeighting __m128d SSE2 block sum-of-squares vs scalar double
        {
            omx::KWeighting kwSse, kwRef;
            kwSse.prepare (48000.0);
            kwRef.prepare (48000.0);
            const double sumSse = kwSse.processBlockSumSq (sigL.data(), sigR.data(), N);
            double sumRef = 0.0;
            for (int i = 0; i < N; ++i)
            {
                const double yl = kwRef.process (sigL[(size_t) i], 0);
                const double yr = kwRef.process (sigR[(size_t) i], 1);
                sumRef += yl * yl + yr * yr;
            }
            CHECK (std::abs (sumSse - sumRef) < 1.0e-10, "KWeighting::processBlockSumSq diverged (%g vs %g)", sumSse, sumRef);
        }

        // 3. TruePeakDetector::pushStereo vs individual push()
        {
            omx::TruePeakDetector dl1, dr1, dl2, dr2;
            float maxDiff = 0.0f;
            for (int i = 0; i < N; ++i)
            {
                const float pJoint = omx::TruePeakDetector::pushStereo (dl1, dr1, sigL[(size_t) i], sigR[(size_t) i]);
                const float pIndiv = std::max (dl2.push (sigL[(size_t) i]), dr2.push (sigR[(size_t) i]));
                maxDiff = std::max (maxDiff, std::abs (pJoint - pIndiv));
            }
            CHECK (maxDiff < 1.0e-6f, "TruePeakDetector::pushStereo diverged from push() (%g)", maxDiff);
        }

        // 4. containsNonFinite catches NaN/Inf at every vector lane & scalar tail index
        CHECK (! AudioSafety::containsNonFinite (sigL.data(), N), "clean signal flagged non-finite");
        for (int pos : { 0, 3, 4, 7, 8, 128, 136, 138 })
        {
            auto tmp = sigL;
            tmp[(size_t) pos] = (pos & 1) ? std::numeric_limits<float>::quiet_NaN()
                                          : -std::numeric_limits<float>::infinity();
            CHECK (AudioSafety::containsNonFinite (tmp.data(), N), "missed non-finite sample at index %d", pos);
        }
    });

    run ("Renamed endpoints: a mic on another USB port is found again, two identical mics are not guessed", []
    {
        CHECK (omx::withoutEndpointIndex ("Microphone (2- USB Audio)") == "Microphone (USB Audio)", "index not removed");
        CHECK (omx::withoutEndpointIndex ("Mic (12- Yeti)") == "Mic (Yeti)", "two-digit index not removed");
        CHECK (omx::withoutEndpointIndex ("Line In (Realtek(R) Audio)") == "Line In (Realtek(R) Audio)", "plain name changed");
        CHECK (omx::withoutEndpointIndex ("Mic (2-band)") == "Mic (2-band)", "a '-' without a space is not an index");

        const std::vector<std::string> one { "Speakers (Realtek)", "Microphone (3- USB Audio)" };
        CHECK (omx::findRenamedEndpoint (one, "Microphone (USB Audio)") == 1, "moved mic not found");
        CHECK (omx::findRenamedEndpoint (one, "Microphone (2- USB Audio)") == 1, "renumbered mic not found");
        const std::vector<std::string> two { "Microphone (2- USB Audio)", "Microphone (3- USB Audio)" };
        CHECK (omx::findRenamedEndpoint (two, "Microphone (USB Audio)") == -1, "guessed between two identical mics");
        CHECK (omx::findRenamedEndpoint (one, "Headset (USB Audio)") == -1, "matched a different device");
    });

    run ("Dual pan laws: endpoints preserve unity and center attenuates by -3, -4.5 and -6 dB", []
    {
        float gL = 0.0f, gR = 0.0f;
        for (int law : { 0, 1, 2 })
        {
            omx::panLawGains (-1.0f, law, gL, gR);
            CHECK (std::abs (gL - 1.0f) < 1.0e-5f && std::abs (gR) < 1.0e-5f, "law %d left endpoint wrong", law);
            omx::panLawGains (1.0f, law, gL, gR);
            CHECK (std::abs (gL) < 1.0e-5f && std::abs (gR - 1.0f) < 1.0e-5f, "law %d right endpoint wrong", law);
        }
        omx::panLawGains (0.0f, 0, gL, gR);
        CHECK (std::abs (gL - 0.70710678f) < 1.0e-4f && std::abs (gL - gR) < 1.0e-5f, "-3 dB center wrong (%f)", gL);
        omx::panLawGains (0.0f, 1, gL, gR);
        CHECK (std::abs (gL - 0.59460355f) < 1.0e-4f && std::abs (gL - gR) < 1.0e-5f, "-4.5 dB center wrong (%f)", gL);
        omx::panLawGains (0.0f, 2, gL, gR);
        CHECK (std::abs (gL - 0.5f) < 1.0e-5f && std::abs (gL - gR) < 1.0e-5f, "-6 dB center wrong (%f)", gL);
    });

    run ("AutoEQ parser: parses preamp, filter shapes, skips OFF, caps at kEqBands and clamps", []
    {
        const std::string text =
            "Preamp: -4.2 dB\n"
            "Filter 1: ON LSC Fc 105 Hz Gain 3.5 dB Q 0.70\n"
            "Filter 2: ON PK Fc 1000 Hz Gain -6.0 dB Q 2.50\n"
            "Filter 3: OFF PK Fc 2000 Hz Gain 8.0 dB Q 1.00\n"
            "Filter 4: ON HSC Fc 8000 Hz Gain -2.5 dB Q 0.71\n"
            "Filter 5: ON LP Fc 16000 Hz\n"
            "Filter 6: ON HP Fc 30 Hz\n"
            "Filter 7: ON NO Fc 60 Hz Q 10.0\n"
            "Filter 8: ON BP Fc 500 Hz Q 1.4\n"
            "Filter 9: ON PK Fc 50000 Hz Gain 99.0 dB Q 99.0\n";
        const auto p = omx::parseAutoEqText (text);
        CHECK (p.hasPreamp && std::abs (p.preampDb - (-4.2f)) < 1.0e-3f, "preamp wrong: %f", p.preampDb);
        CHECK (p.numBands == 8, "expected 8 enabled bands, got %d", p.numBands);
        CHECK (p.bands[0].shape == omx::EqShape::LowShelf && std::abs (p.bands[0].hz - 105.0f) < 0.1f, "LSC failed");
        CHECK (p.bands[1].shape == omx::EqShape::Bell && std::abs (p.bands[1].db - (-6.0f)) < 0.1f && std::abs (p.bands[1].q - 2.5f) < 0.05f, "PK failed");
        CHECK (p.bands[2].shape == omx::EqShape::HighShelf && std::abs (p.bands[2].hz - 8000.0f) < 0.1f, "HSC (OFF skipped) failed");
        CHECK (p.bands[3].shape == omx::EqShape::HighCut, "LP failed");
        CHECK (p.bands[4].shape == omx::EqShape::LowCut, "HP failed");
        CHECK (p.bands[5].shape == omx::EqShape::Notch, "NO failed");
        CHECK (p.bands[6].shape == omx::EqShape::BandPass, "BP failed");
        CHECK (p.bands[7].hz <= 30000.0f && p.bands[7].db <= omx::kEqMaxDb && p.bands[7].q <= omx::kEqMaxQ, "clamping failed");

        std::string many = "Preamp: -1.0 dB\n";
        for (int i = 0; i < 24; ++i)
            many += "Filter " + std::to_string (i + 1) + ": ON PK Fc " + std::to_string (100 + i * 50) + " Hz Gain 1.0 dB Q 1.0\n";
        CHECK (omx::parseAutoEqText (many).numBands == omx::kEqBands, "band cap failed");
    });

    std::printf (failures == 0 ? "\nAll tests passed\n" : "\n%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
