#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

#include "dsp/SincTable.h"

// Carries stereo audio from one clock domain to another (e.g. a WASAPI device or an app
// capture thread -> the main ASIO callback, or the main callback -> a second output device).
//
// One writer thread, one reader thread, lock-free. The reader resamples with a 16-tap
// windowed sinc (clean enough for music, not just voice). Its rate = writerRate / readerRate, nudged by a few hundred ppm so the
// buffer fill stays near a target: that cancels clock drift between devices that both
// claim "48 kHz" but aren't exactly 48 kHz.
class ClockBridge
{
public:
    explicit ClockBridge (int capacityPow2 = 1 << 15, bool lowLatency = false)
        : capacity ((uint64_t) capacityPow2), mask ((uint64_t) capacityPow2 - 1),
          lowLatencyRequested (lowLatency), activeLowLatency (lowLatency),
          margin (lowLatency ? kLowLatInitMargin : kInitMargin)
    {
        for (auto& b : buf)
            b.assign ((size_t) capacityPow2, 0.0f);
    }

    // Any thread: switches between tight low-latency headroom (~4-5 ms, ideal for 2.4 GHz
    // wireless / USB IAudioClient3 devices) and conservative shared-mode headroom (~10-20 ms).
    void setLowLatency (bool enabled) noexcept
    {
        lowLatencyRequested.store (enabled, std::memory_order_relaxed);
    }
    bool isLowLatency() const noexcept
    {
        return lowLatencyRequested.load (std::memory_order_relaxed);
    }

    // Writer thread. numChannels 1 (duplicated to both sides) or 2+ (first two used).
    void write (const float* const* data, int numChannels, int numFrames, double rate) noexcept
    {
        if (numChannels <= 0 || numFrames <= 0)
            return;

        writerRate.store (rate, std::memory_order_relaxed);
        if (numFrames > writerBlock.load (std::memory_order_relaxed))
            writerBlock.store (numFrames, std::memory_order_relaxed);   // largest block seen

        const uint64_t w = written.load (std::memory_order_relaxed);
        const uint64_t used = w - readFloor.load (std::memory_order_acquire);
        if (used + (uint64_t) numFrames + 8 > capacity)
        {
            overruns.fetch_add (1, std::memory_order_relaxed);
            return;   // reader stalled or gone; drop this block
        }

        const float* l = data[0];
        const float* r = numChannels > 1 ? data[1] : data[0];
        monoWriter.store (numChannels == 1, std::memory_order_relaxed);
        for (int i = 0; i < numFrames; ++i)
        {
            const auto idx = (w + (uint64_t) i) & mask;
            buf[0][idx] = l != nullptr ? l[i] : 0.0f;
            buf[1][idx] = r != nullptr ? r[i] : 0.0f;
        }

        written.store (w + (uint64_t) numFrames, std::memory_order_release);
    }

    // True when the writer has one channel (both outputs carry the same samples).
    bool isMono() const noexcept { return monoWriter.load (std::memory_order_relaxed); }

    // Reader thread. Always fills both outputs (with silence if there's nothing to play).
    void read (float* outL, float* outR, int numFrames, double rate) noexcept
    {
        const double wr = writerRate.load (std::memory_order_relaxed);
        const uint64_t w = written.load (std::memory_order_acquire);

        if (wr <= 0.0 || rate <= 0.0)
            return silence (outL, outR, numFrames);

        const bool wantLowLat = lowLatencyRequested.load (std::memory_order_relaxed);
        if (wantLowLat != activeLowLatency)
        {
            activeLowLatency = wantLowLat;
            margin = wantLowLat ? kLowLatInitMargin : kInitMargin;
            marginFloor = 0.0;
            primed = false;
        }
        const double minMargin = activeLowLatency ? kLowLatMinMargin : kMinMargin;

        const double step = wr / rate;
        readerBlock = std::max (readerBlock, numFrames);

        // Anti-alias cutoff follows the conversion ratio (only recomputed when it changes).
        if (std::abs (step - designedStep) > 0.01)
        {
            sinc.design (0.45 * std::min (1.0, 1.0 / step));
            designedStep = step;
        }

        // Enough to cover one block from each side plus scheduling jitter. Every underrun
        // widens the safety margin, so a jittery device settles on a margin that works.
        const double target = writerBlock.load (std::memory_order_relaxed) + readerBlock * step + margin;
        delayFrames.store ((float) (target / step), std::memory_order_relaxed);
        double fill = (double) w - readPos;

        if (! primed)
        {
            if ((double) w < target || fill < target)
                return silence (outL, outR, numFrames);

            primed = true;
            readPos = (double) w - target;
            avgFill = target;
            fill = target;
            fadeInPos = 0;   // resume with a short fade instead of a click
        }

        if (fill < numFrames * step * 1.01 + 12.0)   // + the sinc's look-ahead
        {
            underruns.fetch_add (1, std::memory_order_relaxed);
            marginFloor = std::max (marginFloor, margin + 32.0);   // this margin failed: don't come back to it
            margin = std::min (margin + std::max (activeLowLatency ? 160.0 : 256.0, readerBlock * step), 8192.0);
            framesSinceUnderrun = 0;
            primed = false;
            return silence (outL, outR, numFrames);
        }

        // After 8 s without trouble, gently give back extra jitter margin, down to minMargin or
        // just above the smallest margin that underran, so a device settles instead of cycling.
        framesSinceUnderrun += numFrames;
        const double floor = std::max (minMargin, marginFloor);
        if (framesSinceUnderrun > (int64_t) (rate * 8.0) && margin > floor)
        {
            margin = std::max (floor, margin - 64.0);
            framesSinceUnderrun = 0;
        }

        if (fill > target * 4.0 + 4096.0 || fill > (double) capacity * 0.75)
        {
            readPos = (double) w - target;   // way behind (e.g. after a stall): jump forward
            avgFill = target;
        }

        // Slow, gentle correction: real clock drift is well under 0.1%, so a small, smoothed
        // nudge keeps the fill steady without audible pitch wobble.
        avgFill += 0.002 * (fill - avgFill);
        const double correction = std::clamp (1.0 + (avgFill - target) * 1.0e-5, 0.997, 1.003);
        const double s = step * correction;

        for (int i = 0; i < numFrames; ++i)
        {
            const auto idx = (int64_t) std::floor (readPos);
            const float t = (float) (readPos - (double) idx);
            outL[i] = sinc.at (buf[0].data(), mask, idx, t);
            outR[i] = sinc.at (buf[1].data(), mask, idx, t);
            readPos += s;

            if (fadeInPos < fadeInLength)
            {
                const float g = (float) fadeInPos++ / (float) fadeInLength;
                outL[i] *= g;
                outR[i] *= g;
            }
        }

        readFloor.store ((uint64_t) std::max<int64_t> (0, (int64_t) std::floor (readPos) - 10),
                         std::memory_order_release);
    }

    // Any thread: the delay this bridge adds, in reader samples (writer block + reader block + margin).
    float getDelayFrames() const noexcept { return delayFrames.load (std::memory_order_relaxed); }

    // Diagnostics
    std::atomic<int> underruns { 0 }, overruns { 0 };

private:
    static void silence (float* l, float* r, int n) noexcept
    {
        std::fill (l, l + n, 0.0f);
        std::fill (r, r + n, 0.0f);
    }

    const uint64_t capacity, mask;
    std::vector<float> buf[2];

    std::atomic<uint64_t> written { 0 };
    std::atomic<uint64_t> readFloor { 0 };
    std::atomic<double> writerRate { 0.0 };
    std::atomic<int> writerBlock { 0 };
    std::atomic<bool> lowLatencyRequested { false };
    std::atomic<bool> monoWriter { false };
    std::atomic<float> delayFrames { 0.0f };

    // Reader-only state
    omx::SincTable sinc;
    double designedStep = 1.0;
    double readPos = 0.0;
    double avgFill = 0.0;
    static constexpr double kInitMargin       = 960.0;   // ~20 ms @ 48 kHz conservative shared WASAPI
    static constexpr double kMinMargin        = 480.0;   // ~10 ms @ 48 kHz
    static constexpr double kLowLatInitMargin = 240.0;   //  ~5.0 ms @ 48 kHz low-latency mode
    static constexpr double kLowLatMinMargin  = 96.0;    //  ~2.0 ms @ 48 kHz
    bool activeLowLatency = false;
    double margin = kInitMargin;
    double marginFloor = 0.0;   // just above the largest margin that underran
    int readerBlock = 0;
    bool primed = false;
    int64_t framesSinceUnderrun = 0;
    static constexpr int fadeInLength = 64;   // ~1.3 ms at 48 kHz
    int fadeInPos = fadeInLength;
};
