#pragma once

// Shared-memory ABI between OpenMix.exe (DriverBridge), user-mode OpenMixASIO.dll,
// and the planned Phase 7 Windows ACX/WaveRT kernel driver.
// Pure C++20 / POD atomics with zero OS-kernel or JUCE dependencies: directly testable in CoreTests.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace omx::drv
{
    inline constexpr uint32_t kMagic                  = 0x44584D4Fu; // 'OMXD'
    inline constexpr uint32_t kAbiVersion             = 1u;
    inline constexpr int      kNumVirtualCaptureBuses = 4;   // B1..B4 virtual microphones
    inline constexpr int      kNumVirtualRenderInputs = 2;   // Virtual Input 1..2 playback streams
    inline constexpr int      kChannelsPerStream      = 2;   // stereo
    inline constexpr uint64_t kRingFrames             = 8192; // power-of-two (~170 ms @ 48 kHz)
    inline constexpr uint64_t kRingMask               = kRingFrames - 1u;
    inline constexpr uint64_t kStallTimeoutMs         = 120u;

    inline constexpr const wchar_t* kSharedMemoryNameLocal  = L"Local\\OpenMixVirtualAudio_v1";
    inline constexpr const wchar_t* kSharedMemoryNameGlobal = L"Global\\OpenMixVirtualAudio_v1";

    struct StereoRingStream
    {
        std::atomic<uint64_t> writeFrame { 0 };
        std::atomic<uint64_t> readFrame { 0 };
        std::atomic<uint32_t> activeClients { 0 };
        uint32_t reserved = 0;
        // Interleaved L, R float samples: [frame * 2 + ch]
        float samples[kRingFrames * kChannelsPerStream] {};
    };

    struct OpenMixVirtualSection
    {
        uint32_t magic = 0;
        uint32_t version = 0;
        std::atomic<uint32_t> engineOnline { 0 };
        std::atomic<uint32_t> sampleRate { 48000 };
        std::atomic<uint32_t> blockFrames { 480 };
        std::atomic<uint64_t> heartbeatMs { 0 };
        std::atomic<uint32_t> asioConnected { 0 };
        std::atomic<uint32_t> wdmConnected { 0 };
        std::array<StereoRingStream, kNumVirtualCaptureBuses> captureBuses;
        std::array<StereoRingStream, kNumVirtualRenderInputs> renderInputs;
    };

    inline void initSection (OpenMixVirtualSection& sec, uint32_t sr, uint32_t blockSize) noexcept
    {
        std::memset (&sec, 0, sizeof (sec));
        sec.magic = kMagic;
        sec.version = kAbiVersion;
        sec.sampleRate.store (sr > 0 ? sr : 48000u, std::memory_order_release);
        sec.blockFrames.store (blockSize > 0 ? blockSize : 480u, std::memory_order_release);
    }

    inline bool isSectionValid (const OpenMixVirtualSection& sec) noexcept
    {
        return sec.magic == kMagic && sec.version == kAbiVersion;
    }

    inline bool isEngineFresh (const OpenMixVirtualSection& sec, uint64_t nowMs) noexcept
    {
        if (! isSectionValid (sec))
            return false;
        if (sec.engineOnline.load (std::memory_order_acquire) == 0u)
            return false;
        const uint64_t hb = sec.heartbeatMs.load (std::memory_order_acquire);
        if (nowMs < hb)
            return true;
        return (nowMs - hb) <= kStallTimeoutMs;
    }

    // A DAW may choose its clock before the mixer starts. Once connected, only
    // exchange frames when the engine clock agrees. No resampler runs in the DLL.
    enum class EngineRate { Offline, Matched, Mismatch };

    inline EngineRate engineRate (const OpenMixVirtualSection* sec, double rate, uint64_t nowMs) noexcept
    {
        if (sec == nullptr || ! isEngineFresh (*sec, nowMs))
            return EngineRate::Offline;
        return rate == sec->sampleRate.load (std::memory_order_acquire)
                   ? EngineRate::Matched : EngineRate::Mismatch;
    }

    // Defensive clamping + bitmasking against corrupted or untrusted user-mode indices.
    inline uint64_t maskedRingIndex (uint64_t frameIndex) noexcept
    {
        return frameIndex & kRingMask;
    }

    // Engine writes mixed B1..B4 stereo audio into a capture ring for ASIO/WDM clients.
    inline void writeCaptureFrames (StereoRingStream& stream,
                                    const float* left,
                                    const float* right,
                                    uint64_t numFrames) noexcept
    {
        if (left == nullptr || right == nullptr || numFrames == 0)
            return;

        uint64_t w = stream.writeFrame.load (std::memory_order_relaxed);
        const uint64_t count = std::min<uint64_t> (numFrames, kRingFrames);
        const uint64_t srcOffset = numFrames - count;

        for (uint64_t i = 0; i < count; ++i)
        {
            const uint64_t slot = maskedRingIndex (w + i) * kChannelsPerStream;
            const float l = left[srcOffset + i];
            const float r = right[srcOffset + i];
            stream.samples[slot]     = std::isfinite (l) ? std::clamp (l, -4.0f, 4.0f) : 0.0f;
            stream.samples[slot + 1] = std::isfinite (r) ? std::clamp (r, -4.0f, 4.0f) : 0.0f;
        }
        stream.writeFrame.store (w + count, std::memory_order_release);
    }

    // Driver / ASIO reads from a capture ring. Always outputs clean digital silence when
    // engine is offline/stalled or when insufficient buffered audio exists (no stale wrap).
    inline uint64_t readCaptureFrames (const OpenMixVirtualSection& sec,
                                       StereoRingStream& stream,
                                       float* outLeft,
                                       float* outRight,
                                       uint64_t numFrames,
                                       uint64_t nowMs) noexcept
    {
        if (outLeft == nullptr || outRight == nullptr || numFrames == 0)
            return 0;

        if (! isEngineFresh (sec, nowMs))
        {
            std::fill_n (outLeft, numFrames, 0.0f);
            std::fill_n (outRight, numFrames, 0.0f);
            return 0;
        }

        const uint64_t w = stream.writeFrame.load (std::memory_order_acquire);
        uint64_t r = stream.readFrame.load (std::memory_order_relaxed);

        // Clamp/snap corrupted or far-behind consumer cursor into safe ring window.
        if (r > w || (w - r) > kRingFrames)
        {
            const uint64_t targetLead = std::min<uint64_t> (numFrames * 2u, kRingFrames / 2u);
            r = (w > targetLead) ? (w - targetLead) : 0u;
        }

        const uint64_t available = w - r;
        const uint64_t toCopy = std::min (available, numFrames);

        for (uint64_t i = 0; i < toCopy; ++i)
        {
            const uint64_t slot = maskedRingIndex (r + i) * kChannelsPerStream;
            outLeft[i]  = stream.samples[slot];
            outRight[i] = stream.samples[slot + 1];
        }
        if (toCopy < numFrames)
        {
            std::fill (outLeft + toCopy, outLeft + numFrames, 0.0f);
            std::fill (outRight + toCopy, outRight + numFrames, 0.0f);
        }

        stream.readFrame.store (r + toCopy, std::memory_order_release);
        return toCopy;
    }

    // Render peer (virtual input or ASIO playback) pushes audio; engine reads cleanly.
    inline void writeRenderFrames (StereoRingStream& stream,
                                   const float* left,
                                   const float* right,
                                   uint64_t numFrames) noexcept
    {
        writeCaptureFrames (stream, left, right, numFrames);
    }

    inline uint64_t readRenderFrames (StereoRingStream& stream,
                                      float* outLeft,
                                      float* outRight,
                                      uint64_t numFrames) noexcept
    {
        if (outLeft == nullptr || outRight == nullptr || numFrames == 0)
            return 0;

        const uint64_t w = stream.writeFrame.load (std::memory_order_acquire);
        uint64_t r = stream.readFrame.load (std::memory_order_relaxed);
        if (r > w || (w - r) > kRingFrames)
        {
            const uint64_t targetLead = std::min<uint64_t> (numFrames * 2u, kRingFrames / 2u);
            r = (w > targetLead) ? (w - targetLead) : 0u;
        }

        const uint64_t avail = w - r;
        const uint64_t toCopy = std::min (avail, numFrames);
        for (uint64_t i = 0; i < toCopy; ++i)
        {
            const uint64_t slot = maskedRingIndex (r + i) * kChannelsPerStream;
            outLeft[i]  = stream.samples[slot];
            outRight[i] = stream.samples[slot + 1];
        }
        if (toCopy < numFrames)
        {
            std::fill (outLeft + toCopy, outLeft + numFrames, 0.0f);
            std::fill (outRight + toCopy, outRight + numFrames, 0.0f);
        }
        stream.readFrame.store (r + toCopy, std::memory_order_release);
        return toCopy;
    }
}
