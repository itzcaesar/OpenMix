#include "dsp/Denoiser.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>

#ifndef OPENMIX_DEEPFILTERNET_ENABLED
 #define OPENMIX_DEEPFILTERNET_ENABLED 0
#endif

#if defined(_WIN32)
 #define NOMINMAX
 #include <windows.h>
#endif

extern "C"
{
   #include <rnnoise.h>
}

namespace omx
{
    static constexpr uint64_t ringMask = 8192 - 1;
    static constexpr double outStartOffset = 24.0;   // read the output this far behind the first frame

    namespace
    {
        // The low-latency model (no lookahead: 10 ms instead of 30) is used when installed;
        // the standard one from earlier versions still works on its own.
        constexpr wchar_t deepFilterLowLatencyModelName[] = L"DeepFilterNet3_ll_onnx.tar.gz";
        constexpr wchar_t deepFilterModelName[] = L"DeepFilterNet3_onnx.tar.gz";
        constexpr wchar_t deepFilterLibraryName[] = L"df.dll";
        std::atomic<bool> deepFilterLibraryAvailable { false };
        std::atomic<bool> deepFilterModelAvailable { false };
        std::atomic<int> deepFilterModelInstalled { -1 };   // 0 none, 1 standard, 2 low latency
        std::atomic<uint32_t> deepFilterModelRevision { 0 };   // bumps when the model to use changes

        std::filesystem::path getDeepFilterModelPath (bool lowLatency)
        {
           #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
            wchar_t appData[MAX_PATH] {};
            const DWORD length = GetEnvironmentVariableW (L"APPDATA", appData, MAX_PATH);
            if (length > 0 && length < MAX_PATH)
                return std::filesystem::path (appData) / L"OpenMix" / L"Models"
                     / (lowLatency ? deepFilterLowLatencyModelName : deepFilterModelName);
           #endif
            return {};
        }

        std::filesystem::path getDeepFilterModelPath()
        {
            return getDeepFilterModelPath (deepFilterModelInstalled.load (std::memory_order_acquire) == 2);
        }

        std::filesystem::path getDeepFilterLibraryPath()
        {
           #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
            wchar_t executable[MAX_PATH] {};
            const DWORD length = GetModuleFileNameW (nullptr, executable, MAX_PATH);
            if (length > 0 && length < MAX_PATH)
                return std::filesystem::path (executable).parent_path() / deepFilterLibraryName;
           #endif
            return {};
        }

        std::string toUtf8 (const std::wstring& text)
        {
           #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
            if (text.empty()) return {};
            const int length = WideCharToMultiByte (CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                                     (int) text.size(), nullptr, 0, nullptr, nullptr);
            if (length <= 0) return {};
            std::string utf8 ((size_t) length, '\0');
            if (WideCharToMultiByte (CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), (int) text.size(),
                                     utf8.data(), length, nullptr, nullptr) != length)
                return {};
            return utf8;
           #else
            (void) text;
            return {};
           #endif
        }

       #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
        struct DeepFilterApi
        {
            using Create = void* (__cdecl*) (const char*, uint32_t, float);
            using Process = float (__cdecl*) (void*, float*, float*);
            using FrameLength = size_t (__cdecl*) (void*);
            using Latency = size_t (__cdecl*) (void*);
            using Reset = bool (__cdecl*) (void*);
            using Free = void (__cdecl*) (void*);

            HMODULE library = nullptr;
            Create create = nullptr;
            Process process = nullptr;
            FrameLength frameLength = nullptr;
            Latency latency = nullptr;
            Reset reset = nullptr;
            Free free = nullptr;

            bool load (const std::filesystem::path& path)
            {
                library = LoadLibraryW (path.c_str());
                if (library == nullptr)
                    return false;

                create = reinterpret_cast<Create> (GetProcAddress (library, "df_create_channels"));
                process = reinterpret_cast<Process> (GetProcAddress (library, "df_process_frame"));
                frameLength = reinterpret_cast<FrameLength> (GetProcAddress (library, "df_get_frame_length"));
                latency = reinterpret_cast<Latency> (GetProcAddress (library, "df_get_latency_samples"));
                reset = reinterpret_cast<Reset> (GetProcAddress (library, "df_reset"));
                free = reinterpret_cast<Free> (GetProcAddress (library, "df_free"));
                if (create != nullptr && process != nullptr && frameLength != nullptr
                    && latency != nullptr && reset != nullptr && free != nullptr)
                    return true;

                FreeLibrary (library);
                library = nullptr;
                return false;
            }

            ~DeepFilterApi()
            {
                if (library != nullptr)
                    FreeLibrary (library);
            }
        };
       #endif
    }

    Denoiser::Denoiser()
        : deepInputQueue (std::make_unique<DeepFrame[]> (deepFrameQueueSize)),
          deepOutputQueue (std::make_unique<DeepFrame[]> (deepFrameQueueSize)),
          deepDryHistory (std::make_unique<DeepFrame[]> (deepDryHistorySize))
    {
        refreshDeepFilterNetAvailability();
       #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
        deepFilterWakeEvent = CreateEventW (nullptr, FALSE, FALSE, nullptr);
       #endif
    }

    Denoiser::~Denoiser()
    {
        deepFilterStop.store (true, std::memory_order_release);
        signalDeepFilterWorker();
        if (deepFilterThread.joinable())
            deepFilterThread.join();

       #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
        if (deepFilterWakeEvent != nullptr)
            CloseHandle (static_cast<HANDLE> (deepFilterWakeEvent));
        deepFilterWakeEvent = nullptr;
       #endif

        for (auto* s : states)
            if (s != nullptr)
                rnnoise_destroy (s);
    }

    void Denoiser::ensureDeepFilterThreadStarted() noexcept
    {
        if (deepFilterThreadStarted.load (std::memory_order_acquire))
            return;
        std::lock_guard<std::mutex> lock (deepFilterStartMutex);
        if (! deepFilterThreadStarted.load (std::memory_order_relaxed) && ! deepFilterStop.load (std::memory_order_acquire))
        {
            try { deepFilterThread = std::thread ([this] { deepFilterWorkerLoop(); }); }
            catch (const std::system_error&)
            {
                deepFilterFailed.store (true, std::memory_order_release);
                return;
            }
            deepFilterThreadStarted.store (true, std::memory_order_release);
        }
    }

    void Denoiser::signalDeepFilterWorker() noexcept
    {
       #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
        if (deepFilterWakeEvent != nullptr)
        {
            SetEvent (static_cast<HANDLE> (deepFilterWakeEvent));
            return;
        }
       #endif
        deepFilterWake.notify_one();
    }

    bool Denoiser::isAvailable (Model model) const noexcept
    {
        if (model == Model::RNNoise)
            return isAvailable();
        return deepFilterLibraryAvailable.load (std::memory_order_acquire)
            && deepFilterModelAvailable.load (std::memory_order_acquire)
            && ! deepFilterFailed.load (std::memory_order_acquire);
    }


    bool Denoiser::isDeepFilterNetLoading() const noexcept
    {
        return isAvailable (Model::DeepFilterNet) && ! isDeepFilterNetReady();
    }

    void Denoiser::refreshDeepFilterNetAvailability() noexcept
    {
       #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
        std::error_code ec;
        const bool lowLatency = std::filesystem::is_regular_file (getDeepFilterModelPath (true), ec);
        ec.clear();
        const bool standard = std::filesystem::is_regular_file (getDeepFilterModelPath (false), ec);
        ec.clear();
        const int installed = lowLatency ? 2 : standard ? 1 : 0;
        if (deepFilterModelInstalled.exchange (installed, std::memory_order_acq_rel) != installed)
            deepFilterModelRevision.fetch_add (1, std::memory_order_acq_rel);   // workers load the new one
        deepFilterModelAvailable.store (installed != 0, std::memory_order_release);
        deepFilterLibraryAvailable.store (std::filesystem::is_regular_file (getDeepFilterLibraryPath(), ec), std::memory_order_release);
       #else
        deepFilterLibraryAvailable.store (false, std::memory_order_release);
       #endif
    }

    int Denoiser::getLatency (Model model) const noexcept
    {
        if (model == Model::RNNoise)
            return latency;

        const int algorithmLatency = deepFilterModelLatency48k.load (std::memory_order_relaxed);
        if (! resampling)
            return deepDelay48k() + algorithmLatency;
        const int deepLatency48k = deepFilterLeadFrames * frameSize + algorithmLatency;
        return (int) std::lround ((outStartOffset + deepLatency48k) * upStep) + 9;
    }

    void Denoiser::prepare (double sampleRate, int maxBlockSize)
    {
       #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
        // Construct the waiting thread here. Model loading remains demand-driven.
        ensureDeepFilterThreadStarted();
       #endif
        // The worker only gets real time between audio callbacks, so the slack is at least one
        // block; 3 ms covers its usual 1 ms per frame plus waking up.
        deepSlack = std::clamp (std::max (maxBlockSize, 144), 1, frameSize);

        for (auto& s : states)
            if (s == nullptr)
                s = rnnoise_create (nullptr);   // built-in model

        rate = sampleRate;
        resampling = std::abs (sampleRate - 48000.0) >= 1.0;

        if (resampling)
        {
            upStep = sampleRate / 48000.0;     // device samples per 48 kHz sample
            downStep = 48000.0 / sampleRate;   // 48 kHz samples per device sample
            upSinc.design (0.45 * std::min (1.0, 48000.0 / sampleRate));
            downSinc.design (0.45 * std::min (1.0, sampleRate / 48000.0));
            for (int c = 0; c < 2; ++c)
            {
                inRing[c].assign (ringSize, 0.0f);
                outRing[c].assign (ringSize, 0.0f);
            }

            // In the 48 kHz domain the delay is the same 960 as the plain path (frame fill plus
            // overlap-add), plus outStartOffset for the output reader; the two sinc stages add about
            // 9 device samples of look-ahead. In device samples:
            latency = (int) std::lround ((outStartOffset + latency48k) * upStep) + 9;
        }
        else
        {
            latency = latency48k;
        }

        reset();
    }

    void Denoiser::reset() noexcept
    {
        std::memset (frameIn, 0, sizeof (frameIn));
        std::memset (wet, 0, sizeof (wet));
        std::memset (dry1, 0, sizeof (dry1));
        std::memset (dry2, 0, sizeof (dry2));
        std::memset (blend, 0, sizeof (blend));
        pos = 0;
        lastVoice = 0.0f;
        deepAudioSequence = 0;
        deepLoadRequested = false;
        deepEnqueueStarted = false;
        deepWetValidFrom = 0;
        deepWetBlendGain = 0.0f;
        deepLoadedFrame = ~(uint64_t) 0;
        deepModelRevision = deepFilterModelRevision.load (std::memory_order_acquire);
        // Until the worker reports the loaded model's delay, assume the installed one's, so the
        // untouched voice doesn't change delay (and repeat or skip) when loading finishes.
        deepFilterModelLatency48k.store (deepFilterModelInstalled.load (std::memory_order_acquire) == 1
                                             ? 3 * frameSize : deepFilterDefaultModelLatency48k,
                                         std::memory_order_relaxed);
        deepAudioGeneration = deepGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;
        deepFilterVoice.store (0.0f, std::memory_order_relaxed);

        for (int c = 0; c < 2; ++c)
        {
            std::fill (inRing[c].begin(), inRing[c].end(), 0.0f);
            std::fill (outRing[c].begin(), outRing[c].end(), 0.0f);
        }
        inWritten = outWritten = 0;
        inReadPos = 0.0;
        outReadPos = -outStartOffset;
        outStarted = false;
    }

    void Denoiser::runFrame (int numCh, float amount, Model model) noexcept
    {
        if (isDeepFilter (model))
        {
            enqueueDeepFilterFrame (numCh);   // resampling path: whole-frame lead
            constexpr uint64_t lead = (uint64_t) deepFilterLeadFrames;
            if (deepAudioSequence < lead)
                std::memset (blend, 0, sizeof (blend));
            else
                loadDeepFilterOutputFrame (amount, deepAudioSequence - lead);
            return;
        }

        for (int c = 0; c < numCh; ++c)
        {
            // wet now holds frame t-1 (RNNoise's overlap-add); dry2 is frame t-1 too.
            std::memcpy (dry2[c], dry1[c], sizeof (dry2[c]));
            for (int k = 0; k < frameSize; ++k)
                dry1[c][k] = frameIn[c][k] / 32768.0f;

            lastVoice = rnnoise_process_frame (states[c], wet[c], frameIn[c]);

            for (int k = 0; k < frameSize; ++k)
                blend[c][k] = amount * wet[c][k] / 32768.0f + (1.0f - amount) * dry2[c][k];
        }
    }

    void Denoiser::enqueueDeepFilterFrame (int numCh) noexcept
    {
        const uint64_t sequence = deepAudioSequence++;
        DeepFrame frame;
        frame.sequence = sequence;
        frame.generation = deepAudioGeneration;
        frame.channels = numCh;

        for (int k = 0; k < frameSize; ++k)
        {
            frame.samples[0][k] = frameIn[0][k] / 32768.0f;
            frame.samples[1][k] = numCh == 1 ? frame.samples[0][k] : frameIn[1][k] / 32768.0f;
        }
        deepDryHistory[sequence % deepDryHistorySize] = frame;
        deepDesiredChannels.store (numCh, std::memory_order_release);

        // Hold queue writes while the ONNX model is cold-loading so the worker does not wake
        // into a backlogged queue of stale frames or trip sequence-reset thrashing.
        if (! deepFilterReady.load (std::memory_order_acquire))
        {
            deepEnqueueStarted = false;
            if (! deepLoadRequested)
            {
                deepLoadRequested = true;
                signalDeepFilterWorker();
            }
            return;
        }

        if (! deepEnqueueStarted)
        {
            const auto latencySamples = deepFilterModelLatency48k.load (std::memory_order_relaxed);
            const uint64_t dryDelayFrames = (uint64_t) ((latencySamples + frameSize - 1) / frameSize);
            deepEnqueueStarted = true;
            deepWetValidFrom = sequence + dryDelayFrames;
            deepWetBlendGain = 0.0f;
        }

        const auto write = deepInputWrite.load (std::memory_order_relaxed);
        const auto read = deepInputRead.load (std::memory_order_acquire);
        if (write - read < deepFrameQueueSize)
        {
            deepInputQueue[write % deepFrameQueueSize] = frame;
            deepInputWrite.store (write + 1, std::memory_order_release);
            signalDeepFilterWorker();
        }
    }

    void Denoiser::loadDeepFilterOutputFrame (float amount, uint64_t target) noexcept
    {
        const uint64_t generation = deepAudioGeneration;
        const auto latencySamples = deepFilterModelLatency48k.load (std::memory_order_relaxed);
        const uint64_t dryDelayFrames = (uint64_t) ((latencySamples + frameSize - 1) / frameSize);
        const DeepFrame* dry = nullptr;
        if (target >= dryDelayFrames)
        {
            const auto drySequence = target - dryDelayFrames;
            const auto& candidate = deepDryHistory[drySequence % deepDryHistorySize];
            if (candidate.sequence == drySequence && candidate.generation == generation)
                dry = &candidate;
        }

        DeepFrame wetFrame;
        bool hasWet = false;
        auto read = deepOutputRead.load (std::memory_order_relaxed);
        const auto write = deepOutputWrite.load (std::memory_order_acquire);
        while (read < write)
        {
            const auto& candidate = deepOutputQueue[read % deepFrameQueueSize];
            if (candidate.generation == generation && candidate.sequence >= target)
            {
                if (candidate.sequence == target)
                {
                    wetFrame = candidate;
                    hasWet = true;
                }
                break;
            }
            ++read;
        }
        if (hasWet)
            ++read;
        deepOutputRead.store (read, std::memory_order_release);

        if (dry == nullptr)
        {
            std::memset (blend, 0, sizeof (blend));
            deepWetBlendGain = 0.0f;
            return;
        }

        const bool wetReady = hasWet && deepEnqueueStarted && target >= deepWetValidFrom;
        if (! wetReady)
        {
            deepWetBlendGain = 0.0f;
            for (int c = 0; c < 2; ++c)
            {
                const int sourceChannel = c < dry->channels ? c : 0;
                for (int k = 0; k < frameSize; ++k)
                    blend[c][k] = dry->samples[sourceChannel][k];
            }
            lastVoice = deepFilterVoice.load (std::memory_order_relaxed);
            return;
        }

        const float fadeStart = deepWetBlendGain;
        const float fadeStep = fadeStart < 1.0f ? (1.0f - fadeStart) / (float) frameSize : 0.0f;
        for (int c = 0; c < 2; ++c)
        {
            const int sourceChannel = c < dry->channels ? c : 0;
            const int wetChannel = c < wetFrame.channels ? c : 0;
            if (fadeStep == 0.0f)
            {
                for (int k = 0; k < frameSize; ++k)
                {
                    const float drySample = dry->samples[sourceChannel][k];
                    const float wetSample = wetFrame.samples[wetChannel][k];
                    blend[c][k] = amount * wetSample + (1.0f - amount) * drySample;
                }
            }
            else
            {
                for (int k = 0; k < frameSize; ++k)
                {
                    const float wetMix = amount * (fadeStart + fadeStep * (float) (k + 1));
                    const float drySample = dry->samples[sourceChannel][k];
                    const float wetSample = wetFrame.samples[wetChannel][k];
                    blend[c][k] = wetMix * wetSample + (1.0f - wetMix) * drySample;
                }
            }
        }
        deepWetBlendGain = 1.0f;
        deepFilterVoice.store (wetFrame.voice, std::memory_order_relaxed);
        lastVoice = wetFrame.voice;
    }

    void Denoiser::deepFilterWorkerLoop() noexcept
    {
       #if defined(_WIN32) && OPENMIX_DEEPFILTERNET_ENABLED
        DeepFilterApi api;
        void* state = nullptr;
        int modelChannels = 0;
        uint64_t modelGeneration = std::numeric_limits<uint64_t>::max();
        uint32_t modelRevision = 0;
        uint64_t expectedSequence = 0;
        bool hasExpectedSequence = false;

        auto destroyState = [&]
        {
            deepFilterReady.store (false, std::memory_order_release);
            if (state != nullptr && api.free != nullptr)
                api.free (state);
            state = nullptr;
            modelChannels = 0;
            hasExpectedSequence = false;
        };

        auto ensureState = [&] (int channels) -> bool
        {
            if (api.library == nullptr)
            {
                if (! api.load (getDeepFilterLibraryPath()))
                {
                    deepFilterFailed.store (true, std::memory_order_release);
                    return false;
                }
            }

            if (state != nullptr && channels == modelChannels)
                return true;

            if (state != nullptr)
                destroyState();

            const auto modelPath = toUtf8 (getDeepFilterModelPath().wstring());
            if (modelPath.empty())
            {
                deepFilterFailed.store (true, std::memory_order_release);
                return false;
            }
            state = api.create (modelPath.c_str(), (uint32_t) channels, 100.0f);
            if (state == nullptr || api.frameLength (state) != frameSize)
            {
                destroyState();
                deepFilterFailed.store (true, std::memory_order_release);
                return false;
            }
            modelChannels = channels;
            modelRevision = deepFilterModelRevision.load (std::memory_order_acquire);
            modelGeneration = deepGeneration.load (std::memory_order_acquire);
            hasExpectedSequence = false;
            deepFilterModelLatency48k.store ((int) api.latency (state), std::memory_order_release);
            deepFilterReady.store (true, std::memory_order_release);
            return true;
        };

        while (! deepFilterStop.load (std::memory_order_acquire))
        {
            if (state != nullptr && modelRevision != deepFilterModelRevision.load (std::memory_order_acquire))
                destroyState();   // another model was installed: load it below

            const int wantedChannels = deepDesiredChannels.load (std::memory_order_acquire);
            const auto read = deepInputRead.load (std::memory_order_relaxed);
            const auto write = deepInputWrite.load (std::memory_order_acquire);
            const bool needPreload = wantedChannels > 0 && (state == nullptr || wantedChannels != modelChannels);

            if (read >= write && ! needPreload)
            {
                if (deepFilterWakeEvent != nullptr)
                {
                    WaitForSingleObject (static_cast<HANDLE> (deepFilterWakeEvent), wantedChannels == 0 ? INFINITE : 50);
                }
                else
                {
                    std::unique_lock<std::mutex> lock (deepFilterWaitMutex);
                    deepFilterWake.wait_for (lock, std::chrono::milliseconds (50), [this]
                    {
                        return deepFilterStop.load (std::memory_order_acquire)
                            || deepInputRead.load (std::memory_order_relaxed)
                                 < deepInputWrite.load (std::memory_order_acquire);
                    });
                }
                continue;
            }

            if (needPreload)
            {
                if (! ensureState (wantedChannels))
                    break;
                if (read >= write)
                    continue;
            }

            DeepFrame frame = deepInputQueue[read % deepFrameQueueSize];
            deepInputRead.store (read + 1, std::memory_order_release);

            // Drop queued frames left behind before a reset() on the audio thread.
            if (frame.generation != deepGeneration.load (std::memory_order_acquire))
                continue;

            if (frame.channels != modelChannels && ! ensureState (frame.channels))
                break;

            if (frame.generation != modelGeneration)
            {
                if (! api.reset (state))
                {
                    deepFilterFailed.store (true, std::memory_order_release);
                    break;
                }
                modelGeneration = frame.generation;
                hasExpectedSequence = false;
            }

            if (hasExpectedSequence && frame.sequence != expectedSequence && ! api.reset (state))
            {
                deepFilterFailed.store (true, std::memory_order_release);
                break;
            }

            DeepFrame output = frame;
            const float localSnr = api.process (state, frame.samples[0], output.samples[0]);
            bool outputIsFinite = std::isfinite (localSnr);
            for (int c = 0; c < frame.channels && outputIsFinite; ++c)
                for (int k = 0; k < frameSize; ++k)
                    if (! std::isfinite (output.samples[c][k]))
                    {
                        outputIsFinite = false;
                        break;
                    }
            if (! outputIsFinite)
            {
                deepFilterFailed.store (true, std::memory_order_release);
                break;
            }

            // DeepFilterNet reports local SNR (dB), not RNNoise voice probability. Map it
            // smoothly to the shared activity display without changing the audio processing.
            output.voice = 1.0f / (1.0f + std::exp (-0.2f * (localSnr - 2.0f)));
            const auto outputWrite = deepOutputWrite.load (std::memory_order_relaxed);
            const auto outputRead = deepOutputRead.load (std::memory_order_acquire);
            if (outputWrite - outputRead < deepFrameQueueSize)
            {
                deepOutputQueue[outputWrite % deepFrameQueueSize] = output;
                deepOutputWrite.store (outputWrite + 1, std::memory_order_release);
            }

            expectedSequence = frame.sequence + 1;
            hasExpectedSequence = true;
        }

        destroyState();
       #else
        deepFilterFailed.store (true, std::memory_order_release);
       #endif
    }

    float Denoiser::process (float* left, float* right, int numSamples, float amount, bool mono) noexcept
    {
        return process (left, right, numSamples, amount, mono, Model::RNNoise);
    }

    // 48 kHz DeepFilterNet: input frames go to the worker as they fill; output plays a constant
    // deepDelay48k() samples behind the input so frames never repeat or shift PDC mid-speech.
    float Denoiser::processDeepFilter48k (float* const* data, int numCh, int numSamples, float amount, bool mono) noexcept
    {
        const int delay = deepDelay48k();
        for (int i = 0; i < numSamples; ++i)
        {
            const int64_t outIndex = (int64_t) (deepAudioSequence * frameSize) + pos - delay;
            int off = -1;
            if (outIndex >= 0)
            {
                const auto frame = (uint64_t) outIndex / frameSize;
                off = (int) ((uint64_t) outIndex % frameSize);
                if (frame != deepLoadedFrame)
                {
                    deepLoadedFrame = frame;
                    loadDeepFilterOutputFrame (amount, frame);
                }
            }

            for (int c = 0; c < numCh; ++c)
            {
                const float x = data[c][i];
                data[c][i] = off >= 0 ? blend[c][off] : 0.0f;
                frameIn[c][pos] = x * 32768.0f;
            }
            if (mono)
                data[1][i] = data[0][i];

            if (++pos == frameSize)
            {
                pos = 0;
                enqueueDeepFilterFrame (numCh);
            }
        }
        return lastVoice;
    }

    float Denoiser::process (float* left, float* right, int numSamples, float amount, bool mono, Model model) noexcept
    {
        if (! isAvailable (model))
            return 0.0f;

        amount = std::clamp (amount, 0.0f, 1.0f);
        float* data[2] { left, right };

        if (isDeepFilter (model))
            if (const auto revision = deepFilterModelRevision.load (std::memory_order_acquire); revision != deepModelRevision)
            {
                deepModelRevision = revision;   // another model: its delay differs, so start clean
                reset();
            }
        const int numCh = mono ? 1 : 2;

        if (! resampling && isDeepFilter (model))
            return processDeepFilter48k (data, numCh, numSamples, amount, mono);

        if (! resampling)
        {
            // 48 kHz: exact, no resampling. Output comes from the frame finished last time.
            for (int i = 0; i < numSamples; ++i)
            {
                for (int c = 0; c < numCh; ++c)
                {
                    const float x = data[c][i];
                    data[c][i] = blend[c][pos];
                    frameIn[c][pos] = x * 32768.0f;   // RNNoise expects 16-bit sample scale
                }
                if (mono)
                    data[1][i] = data[0][i];

                if (++pos == frameSize)
                {
                    pos = 0;
                    runFrame (numCh, amount, model);
                }
            }
            return lastVoice;
        }

        // Other rates: device -> 48 kHz -> RNNoise -> 48 kHz blend -> device.
        for (int i = 0; i < numSamples; ++i)
        {
            for (int c = 0; c < numCh; ++c)
                inRing[c][(uint64_t) inWritten & ringMask] = data[c][i];
            ++inWritten;

            // Produce 48 kHz samples while the sinc has enough look-ahead.
            while (inReadPos + 9.0 < (double) inWritten)
            {
                const auto idx = (int64_t) std::floor (inReadPos);
                const float t = (float) (inReadPos - (double) idx);
                for (int c = 0; c < numCh; ++c)
                    frameIn[c][pos] = upSinc.at (inRing[c].data(), ringMask, idx, t) * 32768.0f;
                inReadPos += upStep;

                if (++pos == frameSize)
                {
                    pos = 0;
                    runFrame (numCh, amount, model);
                    for (int c = 0; c < numCh; ++c)
                        for (int k = 0; k < frameSize; ++k)
                            outRing[c][(uint64_t) (outWritten + k) & ringMask] = blend[c][k];
                    outWritten += frameSize;
                    outStarted = true;
                }
            }

            // Back to the device rate.
            for (int c = 0; c < numCh; ++c)
            {
                float y = 0.0f;
                if (outStarted && outReadPos >= 0.0 && outReadPos + 9.0 < (double) outWritten)
                {
                    const auto idx = (int64_t) std::floor (outReadPos);
                    y = downSinc.at (outRing[c].data(), ringMask, idx, (float) (outReadPos - (double) idx));
                }
                data[c][i] = y;
            }
            if (outStarted)
                outReadPos += downStep;
            if (mono)
                data[1][i] = data[0][i];
        }
        return lastVoice;
    }
}
