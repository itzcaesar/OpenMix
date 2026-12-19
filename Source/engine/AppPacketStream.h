#pragma once

#include "engine/ClockBridge.h"

// Writer side of Windows process loopback. Empty polls carry no samples.
// A Windows SILENT packet, on the other hand, occupies real stream time.
class AppPacketStream
{
public:
    AppPacketStream (ClockBridge& target, bool lowLatency)
        : bridge (target), seedFrames (lowLatency ? 192 : 720)
    {
        bridge.processLoopback.store (true, std::memory_order_relaxed);
        seed();
    }

    void pollEmpty (double secondsSincePacket) noexcept
    {
        if (! playing || secondsSincePacket < ClockBridge::appPauseSeconds) return;
        playing = false;
        remaining = 0;
        // A single pre-roll marker preserves the next attack. Never enqueue
        // the elapsed wall time as zeros ahead of a late batch of audio.
        seed();
    }

    int watchdogMs (bool lowLatency) const noexcept
    {
        if (playing && ! wasSilent && bridge.needsPacket()) return 2;
        return lowLatency ? 5 : 10;
    }

    // Buffers belong to the capture thread. Smooth a Windows stream break,
    // including a transition into or out of explicit digital silence, in place.
    void push (float* left, float* right, int n, bool silent, bool discontinuity) noexcept
    {
        if (n <= 0) return;
        if (silent)
        {
            std::fill_n (left, n, 0.0f);
            std::fill_n (right, n, 0.0f);
        }
        if (playing && (silent != wasSilent || (discontinuity && ! silent)))
        {
            fromL = lastL;
            fromR = lastR;
            remaining = ramp;
            if (discontinuity && ! silent && ! wasSilent)
                bridge.pendingDiscontinuities.fetch_add (1, std::memory_order_relaxed);
        }
        for (int i = 0; i < n && remaining > 0; ++i)
        {
            const float t = (float) --remaining / (float) ramp;
            left[i]  += t * (fromL - left[i]);
            right[i] += t * (fromR - right[i]);
        }
        lastL = left[n - 1];
        lastR = right[n - 1];
        wasSilent = silent;
        playing = true;
        const float* data[] { left, right };
        bridge.write (data, 2, n, 48000.0, false, silent);
    }

private:
    void seed() noexcept
    {
        const float* zeros[2] {};
        bridge.write (zeros, 2, seedFrames, 48000.0, true);
    }

    ClockBridge& bridge;
    const int seedFrames;
    static constexpr int ramp = 48; // 1 ms at the fixed process capture rate
    int remaining = 0;
    bool playing = false, wasSilent = false;
    float lastL = 0.0f, lastR = 0.0f, fromL = 0.0f, fromR = 0.0f;
};
