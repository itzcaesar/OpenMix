#pragma once

// CPU meter: audio-thread CPU usage as a percentage of real time, smoothed
// with an exponential moving average. JUCE-free and header-only, so it can
// be unit-tested by tests/CoreTests.cpp (plain C++).
//
// Use: once per audio block, call addSample() with the time the block took
// to process and the block's duration in seconds (numSamples / sampleRate).
// The measurement itself is one clock read per block in the caller, plus
// one division and one multiply here -- near-zero overhead. getPercent()
// is safe to call from the UI thread (the smoothed value is a plain float;
// a torn read can only be off by one update).
//
// Smoothing: EMA with alpha 0.1 per block, so the reading settles in
// ~25 blocks (~0.25 s at 512 samples / 48 kHz) and does not jitter with
// every block. A block that takes longer than real time reads > 100%.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace omx
{

class CpuMeter
{
public:
    static constexpr float kAlpha = 0.1f;   // EMA weight per block

    static float smooth (float current, float sample, float alpha = kAlpha) noexcept
    {
        return current + alpha * (sample - current);
    }

    // processSeconds: wall time spent processing this block.
    // bufferSeconds: the block's duration (numSamples / sampleRate).
    // A zero or negative buffer duration is ignored (no sample to measure
    // against); usage above 100% is reported as-is, so overload is visible.
    void addSample (double processSeconds, double bufferSeconds) noexcept
    {
        if (bufferSeconds <= 0.0 || processSeconds < 0.0)
            return;

        const float sample = (float) (100.0 * processSeconds / bufferSeconds);
        percent = smooth (percent, sample);
    }

    float getPercent() const noexcept { return percent; }
    void reset() noexcept { percent = 0.0f; }

private:
    float percent = 0.0f;
};

// One callback writer. Keep 25 us resolution for short blocks and use
// 250 us bins above 3.2 ms so one stall doesn't stand in for the entire tail.
class CallbackHistogram
{
public:
    void reset() noexcept
    {
        for (auto& bin : bins) bin.store (0, std::memory_order_relaxed);
    }

    void add (int us) noexcept
    {
        if (us < 0) return;
        const int index = us < split ? us / fine : half + (us - split) / coarse;
        auto& bin = bins[(size_t) std::min (index, overflow)];
        bin.store (bin.load (std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }

    int percentile999 (int longestUs) const noexcept
    {
        std::array<std::uint64_t, overflow + 1> counts;
        std::uint64_t total = 0;
        for (size_t i = 0; i < bins.size(); ++i)
        {
            counts[i] = bins[i].load (std::memory_order_relaxed);
            total += counts[i];
        }
        if (total == 0) return 0;
        auto rank = total - total / 1000;
        for (int i = 0; i < overflow; ++i)
        {
            if (counts[(size_t) i] >= rank)
                return std::min (longestUs, i < half ? (i + 1) * fine : split + (i + 1 - half) * coarse);
            rank -= counts[(size_t) i];
        }
        return longestUs;
    }

private:
    static constexpr int half = 128, fine = 25, coarse = 250, split = half * fine, overflow = half * 2;
    std::array<std::atomic<std::uint64_t>, overflow + 1> bins {};
};

} // namespace omx
