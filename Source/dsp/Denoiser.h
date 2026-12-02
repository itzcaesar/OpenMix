#pragma once

// AI noise removal for one strip: RNNoise runs directly, while DeepFilterNet uses a
// bounded frame queue and worker so model loading and inference stay off the audio callback.
//
// RNNoise works on 10 ms frames of 480 samples at 48 kHz and overlap-adds with the previous
// frame, so its output lags its input by two frames (960 samples, 20 ms). The "amount" blend
// uses a dry signal delayed by exactly the same, so partial amounts don't comb-filter.
//
// At other sample rates the audio is resampled to 48 kHz and back (windowed sinc), and the
// blend happens in the 48 kHz domain so wet and dry stay aligned. getLatency() reports the
// selected model's total delay for latency compensation. Model storage stays off the callback.
//
// DeepFilterNet: at 48 kHz a finished frame is played one audio block later (at least 3 ms),
// so the delay is one frame plus that slack plus the model's lookahead. At other rates the
// worker gets a whole frame. If it is late once things have settled, the delay grows by one
// frame (up to 2 more) and stays there, so a slow machine trades 10 ms for no more gaps.
// The low-latency model has no lookahead (10 ms instead of 30 ms).

#include <atomic>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "dsp/SincTable.h"

struct DenoiseState;

namespace omx
{
    class Denoiser
    {
    public:
        enum class Model : int { RNNoise = 0, DeepFilterNet = 1, DeepFilterNetLowLatency = 2 };
        static constexpr int numModels = 3;
        static constexpr bool isDeepFilter (Model m) noexcept { return m != Model::RNNoise; }

        static constexpr int frameSize = 480;
        static constexpr int latency48k = 2 * frameSize;   // RNNoise frame + its overlap-add frame
        static constexpr int deepFilterMinLeadFrames = 2, deepFilterMaxLeadFrames = 4;
        static constexpr int deepFilterSettleFrames = 50;   // on-time frames before a late one counts

        // Frames the DeepFilterNet worker is given (any thread).
        int getDeepFilterLeadFrames() const noexcept { return deepLead.load (std::memory_order_relaxed); }

        Denoiser();
        ~Denoiser();

        void prepare (double sampleRate, int maxBlockSize = frameSize);
        void reset() noexcept;
        bool isAvailable() const noexcept { return states[0] != nullptr && states[1] != nullptr; }
        bool isAvailable (Model model) const noexcept;
        bool isDeepFilterNetReady() const noexcept { return deepFilterReady.load (std::memory_order_acquire); }
        bool isDeepFilterNetLoading() const noexcept;
        static void refreshDeepFilterNetAvailability() noexcept;
        static const wchar_t* deepFilterModelFileName (Model) noexcept;   // file name in the Models folder
        bool isResampling() const noexcept { return resampling; }

        // Delay this adds at the current sample rate, in samples (exact at 48 kHz, within one
        // sample otherwise).
        int getLatency() const noexcept { return getLatency (Model::RNNoise); }
        int getLatency (Model model) const noexcept;

        // In place. mono = the strip's source is mono (L == R): runs one network instead of two.
        // Returns the voice probability of the last finished frame (0..1).
        float process (float* left, float* right, int numSamples, float amount, bool mono) noexcept;
        float process (float* left, float* right, int numSamples, float amount, bool mono, Model model) noexcept;

    private:
        struct DeepFrame
        {
            uint64_t sequence = 0, generation = 0;
            int channels = 1;
            int variant = 0;   // 0 = DeepFilterNet 3, 1 = low latency
            float voice = 0.0f;
            float samples[2][frameSize] {};
        };

        static constexpr uint64_t deepFrameQueueSize = 32;
        static constexpr uint64_t deepDryHistorySize = 32;

        void runFrame (int numCh, float amount, Model model) noexcept;   // frame48 -> blend48
        void ensureDeepFilterThreadStarted() noexcept;
        void signalDeepFilterWorker() noexcept;
        void enqueueDeepFilterFrame (int numCh) noexcept;
        void loadDeepFilterOutputFrame (float amount, uint64_t target) noexcept;   // frame target -> blend
        float processDeepFilter48k (float* const* data, int numCh, int numSamples, float amount, bool mono, Model) noexcept;
        int deepDelay48k() const noexcept { return (deepLead.load (std::memory_order_relaxed) - 1) * frameSize + deepSlack; }
        void deepFilterWorkerLoop() noexcept;

        DenoiseState* states[2] {};

        // 48 kHz frame state, per channel
        float frameIn[2][frameSize] {};   // scaled to 16-bit range, as RNNoise expects
        float wet[2][frameSize] {};
        float dry1[2][frameSize] {}, dry2[2][frameSize] {};   // dry delayed by one and two frames
        float blend[2][frameSize] {};     // output frame (48 kHz)
        int pos = 0;
        float lastVoice = 0.0f;

        // DeepFilterNet C-API inference runs away from the audio callback. Bounded SPSC
        // frame queues keep the callback allocation-free and let the worker absorb model jitter.
        std::array<DeepFrame, deepFrameQueueSize> deepInputQueue {};
        std::array<DeepFrame, deepFrameQueueSize> deepOutputQueue {};
        std::array<DeepFrame, deepDryHistorySize> deepDryHistory {};
        std::atomic<uint64_t> deepInputWrite { 0 }, deepInputRead { 0 };
        std::atomic<uint64_t> deepOutputWrite { 0 }, deepOutputRead { 0 };
        std::atomic<uint64_t> deepGeneration { 0 };
        std::atomic<bool> deepFilterReady { false }, deepFilterFailed { false };
        std::atomic<bool> deepFilterStop { false };
        std::atomic<bool> deepFilterThreadStarted { false };
        std::atomic<float> deepFilterVoice { 0.0f };
        std::atomic<int> deepFilterModelLatency48k { frameSize };
        std::atomic<int> deepLead { deepFilterMinLeadFrames };
        uint64_t deepAudioSequence = 0, deepAudioGeneration = 0;
        int deepAudioVariant = 0;
        int deepOnTime = 0;   // on-time wet frames since the last reset
        int deepSlack = frameSize;   // 48 kHz: samples between a frame finishing and being played
        uint64_t deepLoadedFrame = ~(uint64_t) 0;   // frame now in blend (48 kHz path)
        std::thread deepFilterThread;
        std::mutex deepFilterStartMutex;
        void* deepFilterWakeEvent = nullptr;
        std::mutex deepFilterWaitMutex;
        std::condition_variable deepFilterWake;

        // Resampling path (sample rates other than 48 kHz)
        bool resampling = false;
        double rate = 48000.0, upStep = 1.0, downStep = 1.0;
        SincTable upSinc, downSinc;
        static constexpr int ringSize = 8192;
        std::vector<float> inRing[2], outRing[2];
        int64_t inWritten = 0, outWritten = 0;
        double inReadPos = 0.0, outReadPos = 0.0;
        bool outStarted = false;
        int latency = latency48k;
    };
}
