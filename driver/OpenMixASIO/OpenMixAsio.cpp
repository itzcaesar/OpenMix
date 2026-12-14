// User-mode Win32 COM DLL implementing IASIO for DAWs (REAPER, Ableton Live, FL Studio, etc.)
// backed by OpenMixDriverABI shared memory (Local\OpenMixVirtualAudio_v1).
// Pure Win32 C++20 COM server: requires zero WDK kernel headers and zero third-party SDK headers.

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <unknwn.h>
#include <avrt.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
 #define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#include <chrono>
#include <atomic>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "../shared/OpenMixDriverABI.h"

namespace
{
    // {7F5D4A10-3E2A-4D88-9C41-0B8F62E10A15}
    static const CLSID CLSID_OpenMixAsio = {
        0x7f5d4a10, 0x3e2a, 0x4d88, { 0x9c, 0x41, 0x0b, 0x8f, 0x62, 0xe1, 0x0a, 0x15 }
    };
    constexpr wchar_t kClsidStr[]    = L"{7F5D4A10-3E2A-4D88-9C41-0B8F62E10A15}";
    constexpr wchar_t kAsioRegKey[]  = L"SOFTWARE\\ASIO\\OpenMix ASIO";
    constexpr char    kDriverName[]  = "OpenMix ASIO";

    std::atomic<long> gModuleLocks { 0 };
    HMODULE gModuleHandle = nullptr;

    // ASIO ABI constants matching Windows ASIO hosts (Steinberg ASIO 2.x binary COM layout).
    using ASIOBool = long;
    using ASIOError = long;
    using ASIOSampleRate = double;
    constexpr ASIOBool ASIOTrue  = 1;
    constexpr ASIOBool ASIOFalse = 0;
    constexpr ASIOError ASE_OK = 0;
    constexpr ASIOError ASE_SUCCESS = 0x3f4847a0L;
    constexpr ASIOError ASE_NotPresent = -1000;
    constexpr ASIOError ASE_HWMalfunction = -999;
    constexpr ASIOError ASE_InvalidParameter = -998;
    constexpr ASIOError ASE_InvalidMode = -997;
    constexpr ASIOError ASE_NoMemory = -994;
    constexpr long ASIOSTInt32LSB = 18;
    constexpr long kAsioSelectorResetRequest = 3;
    constexpr long kNumInChannels  = omx::drv::kNumVirtualCaptureBuses * 2;  // 8 (B1..B4 stereo)
    constexpr long kNumOutChannels = omx::drv::kNumVirtualRenderInputs * 2; // 4 (In1..In2 stereo)

#pragma pack(push, 4)
    struct ASIOSamples { unsigned long hi; unsigned long lo; };
    struct ASIOTimeStamp { unsigned long hi; unsigned long lo; };

    struct ASIOClockSource
    {
        long index;
        long associatedChannel;
        long associatedGroup;
        ASIOBool isCurrentSource;
        char name[32];
    };

    struct ASIOChannelInfo
    {
        long channel;
        ASIOBool isInput;
        ASIOBool isActive;
        long channelGroup;
        long type;
        char name[32];
    };

    struct ASIOBufferInfo
    {
        ASIOBool isInput;
        long channelNum;
        void* buffers[2];
    };

    struct ASIOTimeInfo
    {
        double speed;
        ASIOTimeStamp systemTime;
        ASIOSamples samplePosition;
        ASIOSampleRate sampleRate;
        unsigned long flags;
        char reserved[12];
    };

    struct ASIOTimeCode
    {
        double speed;
        ASIOSamples timeCodeSamples;
        unsigned long flags;
        char future[64];
    };

    struct ASIOTime
    {
        long reserved[4];
        ASIOTimeInfo timeInfo;
        ASIOTimeCode timeCode;
    };

    struct ASIOCallbacks
    {
        void (__cdecl* bufferSwitch) (long doubleBufferIndex, ASIOBool directProcess);
        void (__cdecl* sampleRateDidChange) (ASIOSampleRate sRate);
        long (__cdecl* asioMessage) (long selector, long value, void* message, double* opt);
        ASIOTime* (__cdecl* bufferSwitchTimeInfo) (ASIOTime* params, long doubleBufferIndex, ASIOBool directProcess);
    };
#pragma pack(pop)

    // Clean-room COM vtable declaration matching Windows IASIO (IUnknown + 21 methods).
    struct IASIO : public IUnknown
    {
        virtual ASIOBool init (void* sysHandle) = 0;
        virtual void getDriverName (char* name) = 0;
        virtual long getDriverVersion() = 0;
        virtual void getErrorMessage (char* string) = 0;
        virtual ASIOError start() = 0;
        virtual ASIOError stop() = 0;
        virtual ASIOError getChannels (long* numInputChannels, long* numOutputChannels) = 0;
        virtual ASIOError getLatencies (long* inputLatency, long* outputLatency) = 0;
        virtual ASIOError getBufferSize (long* minSize, long* maxSize, long* preferredSize, long* granularity) = 0;
        virtual ASIOError canSampleRate (ASIOSampleRate sampleRate) = 0;
        virtual ASIOError getSampleRate (ASIOSampleRate* sampleRate) = 0;
        virtual ASIOError setSampleRate (ASIOSampleRate sampleRate) = 0;
        virtual ASIOError getClockSources (ASIOClockSource* clocks, long* numSources) = 0;
        virtual ASIOError setClockSource (long reference) = 0;
        virtual ASIOError getSamplePosition (ASIOSamples* sPos, ASIOTimeStamp* tStamp) = 0;
        virtual ASIOError getChannelInfo (ASIOChannelInfo* info) = 0;
        virtual ASIOError createBuffers (ASIOBufferInfo* bufferInfos, long numChannels, long bufferSize, ASIOCallbacks* callbacks) = 0;
        virtual ASIOError disposeBuffers() = 0;
        virtual ASIOError controlPanel() = 0;
        virtual ASIOError future (long selector, void* opt) = 0;
        virtual ASIOError outputReady() = 0;
    };

    // A DAW can attach long after the mixer starts. Don't replay up to a
    // ring's worth of old captures just because the write cursor hasn't wrapped.
    void primeCapture (omx::drv::StereoRingStream& stream, uint64_t mixerFrames, uint64_t hostFrames)
    {
        const auto lead = std::min (omx::drv::kRingFrames / 2, hostFrames + std::max (mixerFrames, hostFrames));
        const auto written = stream.writeFrame.load (std::memory_order_acquire);
        const auto read = stream.readFrame.load (std::memory_order_relaxed);
        if (written > lead && read < written - lead)
            stream.readFrame.store (written - lead, std::memory_order_release);
    }

    class OpenMixAsioDriver final : public IASIO
    {
    public:
        explicit OpenMixAsioDriver (const wchar_t* sharedName = omx::drv::kSharedMemoryNameLocal)
            : mappingName (sharedName) { gModuleLocks.fetch_add (1, std::memory_order_relaxed); }
        ~OpenMixAsioDriver()
        {
            stop();
            disposeBuffers();
            closeMapping();
            gModuleLocks.fetch_sub (1, std::memory_order_relaxed);
        }

        // IUnknown
        HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** ppv) override
        {
            if (ppv == nullptr)
                return E_POINTER;
            if (riid == IID_IUnknown || riid == CLSID_OpenMixAsio)
            {
                *ppv = static_cast<IASIO*> (this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }

        ULONG STDMETHODCALLTYPE AddRef() override  { return (ULONG) refCount.fetch_add (1, std::memory_order_relaxed) + 1; }
        ULONG STDMETHODCALLTYPE Release() override
        {
            const long left = refCount.fetch_sub (1, std::memory_order_acq_rel) - 1;
            if (left == 0)
                delete this;
            return (ULONG) left;
        }

        // IASIO
        ASIOBool init (void*) override
        {
            openMapping();
            if (section != nullptr && omx::drv::isSectionValid (*section))
            {
                const uint32_t sr = section->sampleRate.load (std::memory_order_acquire);
                if (sr >= 44100 && sr <= 192000)
                    sampleRate = (double) sr;
            }
            return ASIOTrue;
        }

        void getDriverName (char* name) override
        {
            if (name != nullptr)
                std::strncpy (name, kDriverName, 31);
        }

        long getDriverVersion() override { return 1; }

        void getErrorMessage (char* string) override
        {
            if (string == nullptr) return;
            const double requested = rejectedRate.load (std::memory_order_relaxed);
            const double dawRate = requested > 0 ? requested : sampleRate;
            if (omx::drv::engineRate (section, dawRate, GetTickCount64()) == omx::drv::EngineRate::Mismatch)
                std::snprintf (string, 124, "DAW %.0f Hz, OpenMix %u Hz. Set both to the same sample rate.",
                               dawRate, (unsigned) section->sampleRate.load (std::memory_order_acquire));
            else if (requested > 0)
                std::snprintf (string, 124, "Cannot set %.0f Hz. Stop playback and choose a supported sample rate.", requested);
            else
                string[0] = '\0';
        }

        ASIOError getChannels (long* numInputChannels, long* numOutputChannels) override
        {
            if (numInputChannels)  *numInputChannels = kNumInChannels;
            if (numOutputChannels) *numOutputChannels = kNumOutChannels;
            return ASE_OK;
        }

        ASIOError getLatencies (long* inputLatency, long* outputLatency) override
        {
            if (inputLatency)  *inputLatency = bufferFrames;
            if (outputLatency) *outputLatency = bufferFrames * 2;
            return ASE_OK;
        }

        ASIOError getBufferSize (long* minSize, long* maxSize, long* preferredSize, long* granularity) override
        {
            if (minSize)       *minSize = 64;
            if (maxSize)       *maxSize = 2048;
            if (preferredSize) *preferredSize = 480;
            if (granularity)   *granularity = -1;
            return ASE_OK;
        }

        ASIOError canSampleRate (ASIOSampleRate sr) override
        {
            if (omx::drv::engineRate (section, sr, GetTickCount64()) == omx::drv::EngineRate::Mismatch)
                return ASE_InvalidMode;
            return (sr == 44100.0 || sr == 48000.0 || sr == 88200.0 || sr == 96000.0 || sr == 192000.0)
                ? ASE_OK : ASE_NotPresent;
        }

        ASIOError getSampleRate (ASIOSampleRate* sr) override
        {
            if (sr == nullptr) return ASE_InvalidParameter;
            *sr = sampleRate;
            return ASE_OK;
        }

        ASIOError setSampleRate (ASIOSampleRate sr) override
        {
            if (running.load() || canSampleRate (sr) != ASE_OK)
            {
                rejectedRate.store (sr, std::memory_order_relaxed);
                return ASE_InvalidMode;
            }
            rejectedRate.store (0, std::memory_order_relaxed);
            sampleRate = sr;
            return ASE_OK;
        }

        ASIOError getClockSources (ASIOClockSource* clocks, long* numSources) override
        {
            if (clocks == nullptr || numSources == nullptr)
                return ASE_InvalidParameter;
            clocks[0].index = 0;
            clocks[0].associatedChannel = -1;
            clocks[0].associatedGroup = -1;
            clocks[0].isCurrentSource = ASIOTrue;
            std::strncpy (clocks[0].name, "OpenMix Shared Clock", 31);
            *numSources = 1;
            return ASE_OK;
        }

        ASIOError setClockSource (long ref) override { return ref == 0 ? ASE_OK : ASE_NotPresent; }

        ASIOError getSamplePosition (ASIOSamples* sPos, ASIOTimeStamp* tStamp) override
        {
            const uint64_t pos = totalSamples.load (std::memory_order_relaxed);
            if (sPos)
            {
                sPos->hi = (unsigned long) (pos >> 32);
                sPos->lo = (unsigned long) (pos & 0xffffffffu);
            }
            if (tStamp)
            {
                // On Windows steady_clock uses the same performance counter as audioLoop.
                // A millisecond tick can report identical times for many 64-frame buffers.
                const auto ns = (uint64_t) std::chrono::duration_cast<std::chrono::nanoseconds> (
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                tStamp->hi = (unsigned long) (ns >> 32);
                tStamp->lo = (unsigned long) (ns & 0xffffffffu);
            }
            return ASE_OK;
        }

        ASIOError getChannelInfo (ASIOChannelInfo* info) override
        {
            if (info == nullptr)
                return ASE_InvalidParameter;
            const long limit = info->isInput ? kNumInChannels : kNumOutChannels;
            if (info->channel < 0 || info->channel >= limit)
                return ASE_InvalidParameter;

            info->channelGroup = info->channel / 2;
            info->type = ASIOSTInt32LSB;
            info->isActive = (activeChannelsMask & (1u << (unsigned) (info->isInput ? info->channel : (16 + info->channel)))) ? ASIOTrue : ASIOFalse;
            if (info->isInput)
                std::snprintf (info->name, sizeof (info->name), "OpenMix B%ld %c",
                               (info->channel / 2) + 1, (info->channel % 2) == 0 ? 'L' : 'R');
            else
                std::snprintf (info->name, sizeof (info->name), "OpenMix In %ld %c",
                               (info->channel / 2) + 1, (info->channel % 2) == 0 ? 'L' : 'R');
            return ASE_OK;
        }

        ASIOError createBuffers (ASIOBufferInfo* infos, long numChans, long bSize, ASIOCallbacks* cbs) override
        {
            if (infos == nullptr || numChans <= 0 || bSize < 32 || bSize > 4096 || cbs == nullptr)
                return ASE_InvalidParameter;

            disposeBuffers();
            bufferFrames = bSize;
            callbacks = *cbs;
            activeChannelsMask = 0;
            activeChannels.clear();

            for (long i = 0; i < numChans; ++i)
            {
                auto ch = std::make_unique<ChannelBuf>();
                ch->isInput = (infos[i].isInput == ASIOTrue);
                ch->channelNum = infos[i].channelNum;
                ch->doubleBuf.assign ((size_t) (bufferFrames * 2), 0);
                infos[i].buffers[0] = ch->doubleBuf.data();
                infos[i].buffers[1] = ch->doubleBuf.data() + bufferFrames;
                activeChannelsMask |= (1u << (unsigned) (ch->isInput ? ch->channelNum : (16 + ch->channelNum)));
                activeChannels.push_back (std::move (ch));
            }
            return ASE_OK;
        }

        ASIOError disposeBuffers() override
        {
            stop();
            activeChannels.clear();
            activeChannelsMask = 0;
            return ASE_OK;
        }

        ASIOError start() override
        {
            if (running.load())
                return ASE_OK;
            openMapping();
            rejectedRate.store (0, std::memory_order_relaxed);
            if (canSampleRate (sampleRate) != ASE_OK) return ASE_InvalidMode;
            if (section != nullptr && omx::drv::isSectionValid (*section))
            {
                section->asioConnected.fetch_add (1u, std::memory_order_acq_rel);
                for (const auto& ch : activeChannels)
                    if (! ch->isInput && ch->channelNum >= 0 && ch->channelNum < kNumOutChannels)
                        section->renderInputs[(size_t) (ch->channelNum / 2)].activeClients.fetch_add (1u, std::memory_order_acq_rel);
            }
            running.store (true, std::memory_order_release);
            worker = std::thread ([this] { audioLoop(); });
            return ASE_OK;
        }

        ASIOError stop() override
        {
            if (! running.exchange (false))
                return ASE_OK;
            if (worker.joinable())
                worker.join();
            if (section != nullptr && omx::drv::isSectionValid (*section))
            {
                if (section->asioConnected.load() > 0)
                    section->asioConnected.fetch_sub (1u, std::memory_order_acq_rel);
                for (const auto& ch : activeChannels)
                    if (! ch->isInput && ch->channelNum >= 0 && ch->channelNum < kNumOutChannels)
                    {
                        auto& ac = section->renderInputs[(size_t) (ch->channelNum / 2)].activeClients;
                        if (ac.load() > 0) ac.fetch_sub (1u, std::memory_order_acq_rel);
                    }
            }
            return ASE_OK;
        }

        ASIOError controlPanel() override { return ASE_OK; }
        ASIOError future (long, void*) override { return ASE_NotPresent; }
        ASIOError outputReady() override { return ASE_NotPresent; }

    private:
        struct ChannelBuf
        {
            bool isInput = true;
            long channelNum = 0;
            std::vector<int32_t> doubleBuf;
        };

        void openMapping()
        {
            if (section != nullptr)
                return;
            mapping = OpenFileMappingW (FILE_MAP_ALL_ACCESS, FALSE, mappingName);
            const bool opened = mapping != nullptr;
            if (! opened)
                mapping = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                              (DWORD) sizeof (omx::drv::OpenMixVirtualSection),
                                              mappingName);
            if (mapping != nullptr)
            {
                const bool existed = opened || GetLastError() == ERROR_ALREADY_EXISTS;
                void* ptr = MapViewOfFile (mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (omx::drv::OpenMixVirtualSection));
                if (ptr != nullptr)
                {
                    section = static_cast<omx::drv::OpenMixVirtualSection*> (ptr);
                    if (! existed || ! omx::drv::isSectionValid (*section))
                        omx::drv::initSection (*section, 48000u, 480u);
                }
            }
        }

        void closeMapping()
        {
            if (section != nullptr) { UnmapViewOfFile (section); section = nullptr; }
            if (mapping != nullptr) { CloseHandle (mapping); mapping = nullptr; }
        }

        void audioLoop()
        {
            DWORD taskIdx = 0;
            HANDLE mmcss = AvSetMmThreadCharacteristicsW (L"Pro Audio", &taskIdx);

            std::array<std::vector<float>, omx::drv::kNumVirtualCaptureBuses * 2> inTemp;
            for (auto& v : inTemp) v.assign ((size_t) bufferFrames, 0.0f);
            std::array<std::vector<float>, omx::drv::kNumVirtualRenderInputs * 2> outTemp;
            for (auto& v : outTemp) v.assign ((size_t) bufferFrames, 0.0f);

            // Sleep() may round even a 2 ms delay up to a whole 15.6 ms clock tick.
            // Use a private one-shot timer for the coarse wait. Keep the existing
            // short-buffer yield loop if high-resolution timers are unavailable.
            HANDLE timer = CreateWaitableTimerExW (nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                   TIMER_MODIFY_STATE | SYNCHRONIZE);
            LARGE_INTEGER freq {}, nextTick {}, now {};
            QueryPerformanceFrequency (&freq);
            QueryPerformanceCounter (&nextTick);
            const double periodTicks = (double) freq.QuadPart * ((double) bufferFrames / std::max (8000.0, sampleRate));
            double tickAcc = (double) nextTick.QuadPart;

            long bufIndex = 0;
            bool wasMatched = false;
            while (running.load (std::memory_order_acquire))
            {
                const uint64_t nowMs = GetTickCount64();
                const bool matched = omx::drv::engineRate (section, sampleRate, nowMs) == omx::drv::EngineRate::Matched;
                if (matched && ! wasMatched)
                {
                    const auto mixerFrames = section->blockFrames.load (std::memory_order_relaxed);
                    for (auto& bus : section->captureBuses)
                        primeCapture (bus, mixerFrames, (uint64_t) bufferFrames);
                }
                wasMatched = matched;
                if (matched)
                {
                    for (int b = 0; b < omx::drv::kNumVirtualCaptureBuses; ++b)
                        omx::drv::readCaptureFrames (*section, section->captureBuses[(size_t) b],
                                                     inTemp[(size_t) (b * 2)].data(),
                                                     inTemp[(size_t) (b * 2 + 1)].data(),
                                                     (uint64_t) bufferFrames, nowMs);
                }
                else
                    for (auto& buf : inTemp) std::fill (buf.begin(), buf.end(), 0.0f);

                // Populate ASIO input buffers (32-bit signed integer LSB)
                constexpr double scaleIn = (double) 0x7fffffff;
                for (auto& ch : activeChannels)
                {
                    if (! ch->isInput || ch->channelNum < 0 || ch->channelNum >= kNumInChannels)
                        continue;
                    int32_t* dst = ch->doubleBuf.data() + (bufIndex * bufferFrames);
                    const float* src = inTemp[(size_t) ch->channelNum].data();
                    for (long s = 0; s < bufferFrames; ++s)
                    {
                        const double clamped = std::clamp ((double) src[s], -1.0, 1.0);
                        dst[s] = (int32_t) std::llround (clamped * scaleIn);
                    }
                }

                // Invoke DAW bufferSwitch callback
                if (callbacks.bufferSwitchTimeInfo != nullptr)
                {
                    ASIOTime t {};
                    t.timeInfo.flags = 1 | 2 | 4;
                    t.timeInfo.speed = 1.0;
                    t.timeInfo.sampleRate = sampleRate;
                    getSamplePosition (&t.timeInfo.samplePosition, &t.timeInfo.systemTime);
                    callbacks.bufferSwitchTimeInfo (&t, bufIndex, ASIOTrue);
                }
                else if (callbacks.bufferSwitch != nullptr)
                {
                    callbacks.bufferSwitch (bufIndex, ASIOTrue);
                }

                // Extract ASIO output buffers into OpenMix render ring streams
                constexpr float scaleOut = 1.0f / (float) 0x7fffffff;
                for (auto& v : outTemp) std::fill (v.begin(), v.end(), 0.0f);
                for (auto& ch : activeChannels)
                {
                    if (ch->isInput || ch->channelNum < 0 || ch->channelNum >= kNumOutChannels)
                        continue;
                    const int32_t* src = ch->doubleBuf.data() + (bufIndex * bufferFrames);
                    float* dst = outTemp[(size_t) ch->channelNum].data();
                    for (long s = 0; s < bufferFrames; ++s)
                        dst[s] = (float) src[s] * scaleOut;
                }
                if (matched)
                {
                    for (int r = 0; r < omx::drv::kNumVirtualRenderInputs; ++r)
                        omx::drv::writeRenderFrames (section->renderInputs[(size_t) r],
                                                     outTemp[(size_t) (r * 2)].data(),
                                                     outTemp[(size_t) (r * 2 + 1)].data(),
                                                     (uint64_t) bufferFrames);
                }

                totalSamples.fetch_add ((uint64_t) bufferFrames, std::memory_order_relaxed);
                bufIndex ^= 1;

                tickAcc += periodTicks;
                QueryPerformanceCounter (&now);
                const double remMs = ((tickAcc - (double) now.QuadPart) * 1000.0) / (double) freq.QuadPart;
                if (timer != nullptr && remMs > 1.5)
                {
                    // Leave room for timer wake-up jitter before the absolute QPC deadline.
                    LARGE_INTEGER due {};
                    due.QuadPart = -(LONGLONG) ((remMs - 1.25) * 10000.0);
                    if (SetWaitableTimer (timer, &due, 0, nullptr, nullptr, FALSE))
                        WaitForSingleObject (timer, (DWORD) std::ceil (remMs));
                }
                while (running.load (std::memory_order_relaxed))
                {
                    QueryPerformanceCounter (&now);
                    if ((double) now.QuadPart >= tickAcc)
                        break;
                    SwitchToThread();
                }
                if ((double) now.QuadPart - tickAcc > periodTicks * 4.0)
                    tickAcc = (double) now.QuadPart;
            }

            if (timer != nullptr)
                CloseHandle (timer);
            if (mmcss != nullptr)
                AvRevertMmThreadCharacteristics (mmcss);
        }

        std::atomic<long> refCount { 1 };
        const wchar_t* const mappingName;
        HANDLE mapping = nullptr;
        omx::drv::OpenMixVirtualSection* section = nullptr;
        double sampleRate = 48000.0;
        long bufferFrames = 480;
        uint32_t activeChannelsMask = 0;
        std::vector<std::unique_ptr<ChannelBuf>> activeChannels;
        ASIOCallbacks callbacks {};
        std::atomic<bool> running { false };
        std::atomic<uint64_t> totalSamples { 0 };
        std::thread worker;
        std::atomic<double> rejectedRate { 0 };
    };

    class OpenMixAsioFactory final : public IClassFactory
    {
    public:
        HRESULT STDMETHODCALLTYPE QueryInterface (REFIID riid, void** ppv) override
        {
            if (ppv == nullptr) return E_POINTER;
            if (riid == IID_IUnknown || riid == IID_IClassFactory)
            {
                *ppv = static_cast<IClassFactory*> (this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override  { gModuleLocks.fetch_add (1, std::memory_order_relaxed); return 2; }
        ULONG STDMETHODCALLTYPE Release() override { gModuleLocks.fetch_sub (1, std::memory_order_relaxed); return 1; }
        HRESULT STDMETHODCALLTYPE CreateInstance (IUnknown* outer, REFIID riid, void** ppv) override
        {
            if (outer != nullptr) return CLASS_E_NOAGGREGATION;
            auto* drv = new (std::nothrow) OpenMixAsioDriver();
            if (drv == nullptr) return E_OUTOFMEMORY;
            const HRESULT hr = drv->QueryInterface (riid, ppv);
            drv->Release();
            return hr;
        }
        HRESULT STDMETHODCALLTYPE LockServer (BOOL lock) override
        {
            if (lock) gModuleLocks.fetch_add (1, std::memory_order_relaxed);
            else      gModuleLocks.fetch_sub (1, std::memory_order_relaxed);
            return S_OK;
        }
    };

    OpenMixAsioFactory gFactory;

    bool writeRegStr (HKEY root, const wchar_t* subkey, const wchar_t* valName, const wchar_t* data)
    {
        HKEY hk = nullptr;
        if (RegCreateKeyExW (root, subkey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS)
            return false;
        const DWORD bytes = (DWORD) ((std::wcslen (data) + 1) * sizeof (wchar_t));
        const LONG r = RegSetValueExW (hk, valName, 0, REG_SZ, (const BYTE*) data, bytes);
        RegCloseKey (hk);
        return r == ERROR_SUCCESS;
    }
}

extern "C" BOOL WINAPI DllMain (HINSTANCE hInst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        gModuleHandle = hInst;
        DisableThreadLibraryCalls (hInst);
    }
    return TRUE;
}

extern "C" HRESULT STDAPICALLTYPE DllGetClassObject (REFCLSID rclsid, REFIID riid, LPVOID* ppv)
{
    if (rclsid == CLSID_OpenMixAsio)
        return gFactory.QueryInterface (riid, ppv);
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C" HRESULT STDAPICALLTYPE DllCanUnloadNow()
{
    return gModuleLocks.load (std::memory_order_acquire) == 0 ? S_OK : S_FALSE;
}

extern "C" HRESULT STDAPICALLTYPE DllRegisterServer()
{
    wchar_t dllPath[MAX_PATH] {};
    const auto length = GetModuleFileNameW (gModuleHandle, dllPath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return E_FAIL;

    wchar_t clsidSub[128] {};
    std::swprintf (clsidSub, 128, L"CLSID\\%ls\\InprocServer32", kClsidStr);
    if (! writeRegStr (HKEY_CLASSES_ROOT, clsidSub, nullptr, dllPath))
        return E_ACCESSDENIED;
    writeRegStr (HKEY_CLASSES_ROOT, clsidSub, L"ThreadingModel", L"Both");

    if (! writeRegStr (HKEY_LOCAL_MACHINE, kAsioRegKey, L"CLSID", kClsidStr))
        return E_ACCESSDENIED;
    writeRegStr (HKEY_LOCAL_MACHINE, kAsioRegKey, L"Description", L"OpenMix Virtual ASIO Driver");
    return S_OK;
}

extern "C" HRESULT STDAPICALLTYPE DllUnregisterServer()
{
    // A DAW can have a newer installation registered at a different path.
    wchar_t dllPath[MAX_PATH] {}, registeredPath[MAX_PATH] {}, clsidKey[96] {}, serverKey[128] {};
    const auto length = GetModuleFileNameW (gModuleHandle, dllPath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return E_FAIL;

    std::swprintf (clsidKey, 96, L"CLSID\\%ls", kClsidStr);
    std::swprintf (serverKey, 128, L"%ls\\InprocServer32", clsidKey);
    DWORD bytes = sizeof (registeredPath);
    const auto status = RegGetValueW (HKEY_CLASSES_ROOT, serverKey, nullptr, RRF_RT_REG_SZ, nullptr,
                                      registeredPath, &bytes);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
        return S_OK;
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32 (status);
    if (_wcsicmp (registeredPath, dllPath) != 0)
        return S_FALSE;

    wchar_t asioClsid[64] {};
    bytes = sizeof (asioClsid);
    if (RegGetValueW (HKEY_LOCAL_MACHINE, kAsioRegKey, L"CLSID", RRF_RT_REG_SZ, nullptr, asioClsid, &bytes) == ERROR_SUCCESS
        && _wcsicmp (asioClsid, kClsidStr) == 0)
    {
        const auto removed = RegDeleteTreeW (HKEY_LOCAL_MACHINE, kAsioRegKey);
        if (removed != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32 (removed);
    }
    const auto removed = RegDeleteTreeW (HKEY_CLASSES_ROOT, clsidKey);
    if (removed != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32 (removed);
    return S_OK;
}
