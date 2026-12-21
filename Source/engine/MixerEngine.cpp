#include "engine/MixerEngine.h"
#include "engine/BuiltInPlugins.h"
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <avrt.h>
#include <psapi.h>
#include <emmintrin.h>
#include <bit>
#include <chrono>
#include <cmath>
#include <optional>
#include <thread>

struct MixerEngine::AudioWorkerPool
{
    static constexpr int maxWorkers = 7;
    OfflineTiming* timing = nullptr;
    bool referenceDispatch = false;
    bool underLoad = false;   // audio thread only

    using TaskFn = void (*) (void* ctx, int item) noexcept;

    std::vector<std::thread> threads;
    std::array<HANDLE, maxWorkers> wakeEvents {};
    std::array<std::atomic<uint64_t>, maxWorkers> workerEpochs {}, pendingEpochs {};
    uint64_t dispatchEpoch = 0;
    std::array<std::atomic<bool>, maxWorkers> workerAsleep {};
    HANDLE doneEvent = nullptr;

    std::atomic<bool> stopFlag { false };
    std::atomic<bool> mainWaiting { false };
    std::array<int, 16> items {};   // must hold >= max(kNumStrips=9, kNumBuses=8)
    std::atomic<int> itemCount { 0 };
    std::atomic<int> nextItem { 0 };
    std::atomic<int> remainingWorkers { 0 };
    TaskFn taskFn = nullptr;
    void* taskCtx = nullptr;

    AudioWorkerPool()
    {
        const unsigned hw = std::thread::hardware_concurrency();
        const int count = hw > 1 ? (int) std::min<unsigned> (hw - 1, (unsigned) maxWorkers) : 0;
        if (count <= 0)
            return;

        doneEvent = CreateEventW (nullptr, FALSE, FALSE, nullptr);   // auto-reset: zero ResetEvent syscalls
        if (doneEvent == nullptr)
            return;

        threads.reserve ((size_t) count);
        for (int w = 0; w < count; ++w)
        {
            wakeEvents[(size_t) w] = CreateEventW (nullptr, FALSE, FALSE, nullptr);
            if (wakeEvents[(size_t) w] == nullptr)
                break;

            threads.emplace_back ([this, w]
            {
                const juce::ScopedNoDenormals noDenormals;   // FTZ/DAZ on every worker thread's MXCSR
                DWORD taskIndex = 0;
                HANDLE mmcss = AvSetMmThreadCharacteristicsW (L"Pro Audio", &taskIndex);
                uint64_t seenEpoch = 0;

                while (! stopFlag.load (std::memory_order_acquire))
                {
                    uint64_t cur = workerEpochs[(size_t) w].load (std::memory_order_acquire);
                    if (cur == seenEpoch)
                    {
                        // User-mode spin (~60-80 us) keeps workers warm across Strip -> Bus waves
                        // and consecutive 64/128-sample low-latency callbacks without kernel syscalls,
                        // then parks on wakeEvents[w] at 0% CPU when audio is idle or light.
                        for (int spin = 0; spin < 2400; ++spin)
                        {
                            _mm_pause();
                            cur = workerEpochs[(size_t) w].load (std::memory_order_acquire);
                            if (cur != seenEpoch || stopFlag.load (std::memory_order_relaxed))
                                break;
                        }
                        if (cur == seenEpoch && ! stopFlag.load (std::memory_order_relaxed))
                        {
                            workerAsleep[(size_t) w].store (true, std::memory_order_seq_cst);
                            cur = workerEpochs[(size_t) w].load (std::memory_order_seq_cst);
                            if (cur == seenEpoch && ! stopFlag.load (std::memory_order_seq_cst))
                            {
                                WaitForSingleObject (wakeEvents[(size_t) w], INFINITE);
                                workerAsleep[(size_t) w].store (false, std::memory_order_relaxed);
                                continue;
                            }
                            workerAsleep[(size_t) w].store (false, std::memory_order_relaxed);
                        }
                    }
                    seenEpoch = cur;
                    if (stopFlag.load (std::memory_order_acquire))
                        break;

                    // A worker waking late must claim its own dispatch before
                    // touching the callback's context. The caller can revoke unused work.
                    if (! pendingEpochs[(size_t) w].compare_exchange_strong (cur, 0, std::memory_order_acq_rel))
                        continue;
                    const int total = itemCount.load (std::memory_order_acquire);
                    const TaskFn fn = taskFn;
                    void* const ctx = taskCtx;
                    for (;;)
                    {
                        const int idx = nextItem.fetch_add (1, std::memory_order_acq_rel);
                        if (idx >= total)
                            break;
                        fn (ctx, items[(size_t) idx]);
                    }

                    if (remainingWorkers.fetch_sub (1, std::memory_order_seq_cst) == 1)
                        if (mainWaiting.load (std::memory_order_seq_cst))
                            SetEvent (doneEvent);
                }

                if (mmcss != nullptr)
                    AvRevertMmThreadCharacteristics (mmcss);
            });
        }
    }

    ~AudioWorkerPool()
    {
        stopFlag.store (true, std::memory_order_seq_cst);
        for (size_t w = 0; w < threads.size(); ++w)
        {
            workerEpochs[w].fetch_add (1, std::memory_order_seq_cst);
            if (wakeEvents[w] != nullptr)
                SetEvent (wakeEvents[w]);
        }
        for (auto& t : threads)
            if (t.joinable())
                t.join();
        for (auto& h : wakeEvents)
            if (h != nullptr)
            {
                CloseHandle (h);
                h = nullptr;
            }
        if (doneEvent != nullptr)
            CloseHandle (doneEvent);
    }

    void run (const int* taskList, int count, TaskFn fn, void* ctx, int heavyTasks) noexcept
    {
        if (count <= 0)
            return;

        if (heavyTasks < 2 || count <= 1 || count > (int) items.size() || threads.empty() || doneEvent == nullptr)
        {
            for (int i = 0; i < count; ++i)
                fn (ctx, taskList[i]);
            return;
        }

        const int numWoken = std::min (heavyTasks - 1, (int) threads.size());
        if (timing != nullptr)
            timing->workers += numWoken;
        for (int i = 0; i < count; ++i)
            items[(size_t) i] = taskList[i];

        taskFn = fn;
        taskCtx = ctx;
        itemCount.store (count, std::memory_order_release);
        nextItem.store (0, std::memory_order_release);
        remainingWorkers.store (numWoken, std::memory_order_release);

        const auto epoch = ++dispatchEpoch;
        for (int w = 0; w < numWoken; ++w)
        {
            pendingEpochs[(size_t) w].store (epoch, std::memory_order_release);
            workerEpochs[(size_t) w].store (epoch, std::memory_order_seq_cst);
            if (workerAsleep[(size_t) w].load (std::memory_order_seq_cst))
                SetEvent (wakeEvents[(size_t) w]);
        }

        for (;;)
        {
            const int idx = nextItem.fetch_add (1, std::memory_order_acq_rel);
            if (idx >= count)
                break;
            fn (ctx, items[(size_t) idx]);
        }

        if (remainingWorkers.load (std::memory_order_acquire) > 0)
        {
            using Clock = std::chrono::steady_clock;
            const auto start = timing != nullptr ? Clock::now() : Clock::time_point {};
            // Every item is taken. Do not wait for sleepers that have not
            // acquired the context. Already running jobs must still finish.
            for (int w = 0; w < numWoken; ++w)
                if (pendingEpochs[(size_t) w].exchange (0, std::memory_order_acq_rel) != 0)
                    remainingWorkers.fetch_sub (1, std::memory_order_seq_cst);
            for (int spin = 0; spin < 2048 && remainingWorkers.load (std::memory_order_acquire) > 0; ++spin)
                _mm_pause();
            if (remainingWorkers.load (std::memory_order_acquire) > 0)
            {
                if (timing != nullptr)
                    ++timing->parks;
                mainWaiting.store (true, std::memory_order_seq_cst);
                while (remainingWorkers.load (std::memory_order_seq_cst) > 0)
                    WaitForSingleObject (doneEvent, INFINITE);
                mainWaiting.store (false, std::memory_order_relaxed);
            }
            if (timing != nullptr)
                timing->waitUs += std::chrono::duration<double, std::micro> (Clock::now() - start).count();
        }
    }
};

MixerEngine::MixerEngine()
{
    workerPool = std::make_unique<AudioWorkerPool>();
    juce::addDefaultFormatsToManager (formatManager);
    omx::registerBuiltInPluginFormats (formatManager);
    scanner = std::make_unique<PluginScanner> (formatManager);

    for (auto& s : strips)
        s = std::make_unique<ChannelStrip>();
    for (int s = 0; s < kDefaultStrips; ++s)
        strips[(size_t) s]->active.store (true);
    // Reserve the dedicated virtual-cable input strip (Workaround #1 until EV driver signing).
    strips[(size_t) kVirtualCableStrip]->sourceType.store ((int) SourceType::None);
    strips[(size_t) kVirtualCableStrip]->active.store (true);

    int pair = 0;
    for (int b = 0; b < kNumBuses; ++b)
    {
        buses[(size_t) b].active.store (isDefaultBus (b));
        buses[(size_t) b].outputPair.store (isDefaultBus (b) ? pair++ : 0);   // A1 -> outs 1/2, A2 -> 3/4, B1 -> 5/6
    }
    buses[0].monitor.store (true);   // A1 (usually headphones) is where solo goes
}

MixerEngine::~MixerEngine()
{
    undoAllAppRedirects();
    deviceManager.removeAudioCallback (this);
    deviceManager.closeAudioDevice();

    // Stop secondary devices and app captures before anything else goes away.
    for (auto& bus : buses)
    {
        const juce::ScopedLock sl (bus.sinkLock);
        bus.sink.reset();
    }
    for (auto& s : strips)
        s->setExternalSource (nullptr);
    workerPool.reset();
}

void MixerEngine::setPluginSandboxEnabled (bool enabled)
{
    for (auto& s : strips)
        s->inserts.setSandboxEnabled (enabled);
    for (auto& b : buses)
        b.inserts.setSandboxEnabled (enabled);
}

void MixerEngine::setLowLatencyExternalIo (bool enabled)
{
    const bool prev = lowLatencyExternal.exchange (enabled, std::memory_order_relaxed);
    if (prev == enabled)
        return;

    bool anyOpen = false;
    for (auto& s : strips)
        if (s->getExternalSource() != nullptr)
            anyOpen = true;
    for (auto& b : buses)
        if (b.sink != nullptr)
            anyOpen = true;

    if (anyOpen)
        reopenExternalDevices();
}

void MixerEngine::MainDeviceManager::audioDeviceListChanged()
{
    if (getCurrentAudioDevice() == nullptr)
        return;

    auto* type = getCurrentDeviceTypeObject();
    const auto setup = getAudioDeviceSetup();
    if (type == nullptr
        || (setup.outputDeviceName.isNotEmpty() && ! type->getDeviceNames (false).contains (setup.outputDeviceName))
        || (setup.inputDeviceName.isNotEmpty() && ! type->getDeviceNames (true).contains (setup.inputDeviceName)))
    {
        // Keep the exact names for an explicit restart or same-device reconnect.
        closeAudioDevice();
    }
}

juce::String MixerEngine::selectAudioDriver (juce::AudioDeviceManager& dm, const juce::String& driver)
{
    // setCurrentAudioDeviceType opens defaults before the UI can clear them.
    // A non-null DEVICESETUP selects the driver without opening anything.
    juce::XmlElement empty ("DEVICESETUP");
    empty.setAttribute ("deviceType", driver);
    empty.setAttribute ("audioOutputDeviceName", "");
    empty.setAttribute ("audioInputDeviceName", "");
    dm.closeAudioDevice();
    const auto error = dm.initialise (8, 8, &empty, false);
    dm.sendChangeMessage();
    return error;
}

void MixerEngine::ensureBusAlignLine (int b)
{
    if (! juce::isPositiveAndBelow (b, kNumBuses))
        return;
    const juce::ScopedLock sl (deviceManager.getAudioCallbackLock());
    if (busAlignLine[(size_t) b] != nullptr)
        return;
    const double sr = juce::jmax (8000.0, currentSampleRate.load (std::memory_order_relaxed));
    const int cap = juce::jmax (1, (int) std::ceil (sr * (Bus::maxAlignDelayMs * 0.001)) + maxBlock);
    auto line = std::make_unique<DelayLine>();
    line->prepare (cap);
    busAlignLine[(size_t) b] = std::move (line);
}

void MixerEngine::setBusAlignDelayMs (int b, float ms)
{
    if (! juce::isPositiveAndBelow (b, kNumBuses))
        return;
    const float clamped = std::isfinite (ms) ? juce::jlimit (0.0f, Bus::maxAlignDelayMs, ms) : 0.0f;
    if (clamped > 0.0f)
        ensureBusAlignLine (b);
    buses[(size_t) b].alignDelayMs.store (clamped, std::memory_order_relaxed);
}

void MixerEngine::rememberWorkingAudio()
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr || ! device->isPlaying() || mainCallbackStalled()) return;
    previousDriver = deviceManager.getCurrentAudioDeviceType();
    previousAudio = deviceManager.getAudioDeviceSetup();
}

juce::String MixerEngine::restoreWorkingAudio()
{
    if (recorder.isRecording()) return "Stop recording before restoring audio.";
    if (! canRestoreAudio()) return "No earlier device is available.";
    for (auto* type : deviceManager.getAvailableDeviceTypes())
    {
        if (type->getTypeName() != previousDriver) continue;
        type->scanForDevices();
        if ((previousAudio.inputDeviceName.isNotEmpty() && ! type->getDeviceNames (true).contains (previousAudio.inputDeviceName))
            || (previousAudio.outputDeviceName.isNotEmpty() && ! type->getDeviceNames (false).contains (previousAudio.outputDeviceName)))
            return "Reconnect the previous device and try again.";
        if (deviceManager.getCurrentAudioDeviceType() != previousDriver)
            if (auto error = selectAudioDriver (deviceManager, previousDriver); error.isNotEmpty()) return error;
        const auto error = deviceManager.setAudioDeviceSetup (previousAudio, true);
        if (error.isEmpty()) previousDriver.clear();
        return error;
    }
    return "Previous driver unavailable.";
}

void MixerEngine::start (const juce::XmlElement* savedDeviceState)
{
    // JUCE treats null or unrecognised XML as permission to choose defaults.
    bool restore = false;
    if (savedDeviceState != nullptr && savedDeviceState->hasTagName ("DEVICESETUP"))
    {
        // JUCE searches other drivers by endpoint name if the saved driver is missing.
        const auto driver = savedDeviceState->getStringAttribute ("deviceType");
        for (auto* type : deviceManager.getAvailableDeviceTypes())
            if (type->getTypeName() == driver)
            {
                restore = true;
                break;
            }
    }
    const auto error = restore ? deviceManager.initialise (8, 8, savedDeviceState, false)
                               : selectAudioDriver (deviceManager, "Windows Audio");
    if (error.isNotEmpty())
        juce::Logger::writeToLog ("Audio device error: " + error);

    // ASIO exposes both directions on the one interface the user selected.
    if (auto setup = deviceManager.getAudioDeviceSetup(); setup.inputDeviceName.isEmpty() && setup.outputDeviceName.isNotEmpty())
    {
        pairInputWithOutput (deviceManager, setup);
        if (setup.inputDeviceName.isNotEmpty())
            if (const auto pairError = deviceManager.setAudioDeviceSetup (setup, true); pairError.isNotEmpty())
                juce::Logger::writeToLog ("Audio device error opening inputs: " + pairError);
    }

    deviceManager.addAudioCallback (this);
}

void MixerEngine::pairInputWithOutput (juce::AudioDeviceManager& dm, juce::AudioDeviceManager::AudioDeviceSetup& setup)
{
    if (auto* type = dm.getCurrentDeviceTypeObject(); type != nullptr && ! type->hasSeparateInputsAndOutputs())
        setup.inputDeviceName = setup.outputDeviceName;
}

//==============================================================================
// Device lists

juce::StringArray MixerEngine::getActiveInputNames() const
{
    juce::StringArray result;
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto names = device->getInputChannelNames();
        const auto active = device->getActiveInputChannels();
        for (int i = 0; i < names.size(); ++i)
            if (active[i])
                result.add (names[i]);
    }
    return result;
}

juce::StringArray MixerEngine::getActiveOutputPairNames() const
{
    juce::StringArray result;
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto names = device->getOutputChannelNames();
        const auto active = device->getActiveOutputChannels();
        juce::StringArray activeNames;
        for (int i = 0; i < names.size(); ++i)
            if (active[i])
                activeNames.add (names[i]);

        for (int i = 0; i + 1 < activeNames.size(); i += 2)
            result.add (activeNames[i] + " + " + activeNames[i + 1]);
        if (activeNames.size() % 2 == 1)
            result.add (activeNames[activeNames.size() - 1] + " (mono)");
    }
    return result;
}

juce::AudioIODeviceType* MixerEngine::getWindowsAudioType()
{
    if (windowsType == nullptr)
        windowsType.reset (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::shared));
    return windowsType.get();
}

juce::AudioIODeviceType* MixerEngine::getWindowsLowLatencyAudioType()
{
    if (windowsLowLatType == nullptr)
        windowsLowLatType.reset (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::sharedLowLatency));
    return windowsLowLatType.get();
}

juce::AudioIODeviceType* MixerEngine::getWindowsExclusiveAudioType()
{
    if (windowsExclusiveType == nullptr)
        windowsExclusiveType.reset (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::exclusive));
    return windowsExclusiveType.get();
}

juce::StringArray MixerEngine::getWindowsInputNames()
{
    if (auto* type = getWindowsAudioType())
    {
        type->scanForDevices();
        return type->getDeviceNames (true);
    }
    return {};
}

juce::StringArray MixerEngine::getWindowsOutputNames()
{
    if (auto* type = getWindowsAudioType())
    {
        type->scanForDevices();
        return type->getDeviceNames (false);
    }
    return {};
}

//==============================================================================
// Routing (message thread)

void MixerEngine::setStripSourceNone (int s)
{
    auto& strip = getStrip (s);
    undoAppRedirect (s);
    strip.sourceType.store ((int) SourceType::None);
    strip.setExternalSource (nullptr);
}

void MixerEngine::setStripSourceAsioReturn (int s, int pair)
{
    setStripSourceNone (s);
    if (! juce::isPositiveAndBelow (pair, omx::drv::kNumVirtualRenderInputs)) return;
    auto& strip = getStrip (s);
    strip.inputChannel.store (pair);
    strip.inputChannelRight.store (-1);
    strip.sourceDelaySamples.store (0);
    strip.sourceType.store ((int) SourceType::AsioReturn);
}

void MixerEngine::setStripSourceMain (int s, int channel, int rightChannel)
{
    auto& strip = getStrip (s);
    undoAppRedirect (s);
    strip.inputChannel.store (channel);
    strip.inputChannelRight.store (rightChannel);
    strip.sourceType.store ((int) SourceType::Main);
    strip.setExternalSource (nullptr);
}

bool MixerEngine::setStripSourceDevice (int s, const juce::String& name, juce::String& error)
{
    auto& strip = getStrip (s);
    undoAppRedirect (s);
    strip.sourceDeviceName = name;
    strip.sourceType.store ((int) SourceType::Device);

    auto* type = getWindowsAudioType();
    if (type == nullptr)
    {
        error = "Windows Audio isn't available";
        strip.setExternalSource (nullptr);
        return false;
    }

    type->scanForDevices();
    const bool lowLat = lowLatencyExternal.load (std::memory_order_relaxed);
    auto* llType = lowLat ? getWindowsLowLatencyAudioType() : nullptr;
    if (llType != nullptr)
        llType->scanForDevices();
    auto source = DeviceInputSource::open (llType, *type, name, getSampleRate(), lowLat, error);
    strip.setExternalSource (std::move (source));
    return strip.getExternalSource() != nullptr;
}

namespace
{
    // Keep the process list per app. Removing one input must leave the others isolated.
    void restoreAppOutput (ChannelStrip::AppInput& app)
    {
        app.sharedOutputs.clear();
        app.observeIsolation ({});
        app.routeFailed = false;
        if (app.redirectedPids.empty()) return;

        const auto current = AudioAppSnapshot().allPids (app.exe.toWideCharPointer());
        std::vector<uint32_t> live;
        for (auto pid : app.redirectedPids)
            if (std::find (current.begin(), current.end(), pid) != current.end())
                live.push_back (pid);

        if (! live.empty())
        {
            std::vector<uint32_t> restored;
            std::string err;
            setAppOutputDevices (live, L"", restored, err);
        }
        app.redirectedPids.clear();
    }

    bool routeApp (ChannelStrip::AppInput& app, const AudioAppSnapshot& snapshot,
                   const juce::String& deviceId, bool force, juce::String& error)
    {
        auto pids = snapshot.allPids (app.exe.toWideCharPointer());
        auto& routed = app.redirectedPids;
        std::erase_if (routed, [&] (auto pid) { return std::find (pids.begin(), pids.end(), pid) == pids.end(); });
        // A browser starts new renderer/helper processes even while its audio
        // service stays put. Do not rewrite Windows routing for every new tab.
        // Initial isolation and explicit device changes still cover the whole app.
        if (! force && ! app.routeFailed)
            std::erase_if (pids, [&] (auto pid)
            {
                return std::find (routed.begin(), routed.end(), pid) != routed.end()
                    || ! snapshot.hasSession (pid);
            });
        if (pids.empty()) return true;

        std::vector<uint32_t> applied;
        std::string err;
        if (force)
        {
            app.sharedOutputs.clear();
            app.observeIsolation ({});
        }
        app.routeFailed = ! setAppOutputDevices (pids, deviceId.toWideCharPointer(), applied, err);
        for (auto pid : applied)
            if (std::find (routed.begin(), routed.end(), pid) == routed.end())
                routed.push_back (pid);
        if (app.routeFailed)
            error = app.exe + " - " + juce::String (err);
        return ! app.routeFailed;
    }

    bool connectApp (ChannelStrip& strip, ChannelStrip::AppInput& app, std::optional<AudioAppSnapshot>& snapshot,
                     bool lowLatency, juce::String& error)
    {
        auto* capture = app.capture();
        const bool reopen = capture == nullptr || ! capture->isHealthy() || ! isProcessAlive (capture->capturedAppPid());
        if (! reopen && strip.appOutputDeviceId.isEmpty()) return true;
        if (! snapshot) snapshot.emplace();
        if (reopen)
        {
            if (app.capture() != nullptr) strip.setAppCapture (app, nullptr);
            const auto pid = snapshot->rootPid (app.exe.toWideCharPointer());
            if (pid == 0) return true;  // wait for this app without disturbing other inputs
            auto source = AppLoopbackSource::open (pid, lowLatency, error);
            if (source == nullptr) return false;
            strip.setAppCapture (app, std::move (source));
        }
        // Also pick up new child processes, e.g. a browser's audio utility.
        if (strip.appOutputDeviceId.isNotEmpty())
        {
            juce::String routeError;
            const auto pid = app.capture()->capturedAppPid();
            const bool newRoot = reopen && std::find (app.redirectedPids.begin(), app.redirectedPids.end(), pid)
                                           == app.redirectedPids.end();
            routeApp (app, *snapshot, strip.appOutputDeviceId, newRoot, routeError);
        }
        return true;
    }
}

bool MixerEngine::setStripSourceApp (int s, const juce::String& exeName, juce::String& error)
{
    auto& strip = getStrip (s);
    if (strip.getApps().size() == 1 && strip.findApp (exeName) != nullptr)
    {
        std::optional<AudioAppSnapshot> snapshot;
        return connectApp (strip, *strip.getApps().front(), snapshot, isLowLatencyExternalIo(), error);
    }

    if (! strip.getApps().empty()) setStripSourceNone (s);
    return addStripApp (s, exeName, error);
}

bool MixerEngine::addStripApp (int s, const juce::String& exeName, juce::String& error, float db, bool muted)
{
    auto& strip = getStrip (s);
    if (exeName.trim().isEmpty() || isReservedVirtualStrip (s))
    {
        error = "Choose a Windows app on a regular input strip.";
        return false;
    }
    if ((SourceType) strip.sourceType.load() != SourceType::App)
    {
        if ((SourceType) strip.sourceType.load() != SourceType::None) setStripSourceNone (s);
        strip.appOutputDeviceId.clear();
        strip.appOutputDeviceName.clear();
        strip.appOutputAutoAssigned = findUnusedVirtualCableForAppIsolation (s, strip.appOutputDeviceId, strip.appOutputDeviceName);
        strip.sourceType.store ((int) SourceType::App);
    }

    auto* app = strip.addApp (exeName, db, muted);
    if (app == nullptr)
    {
        error = exeName + " is already on this strip.";
        return false;
    }
    std::optional<AudioAppSnapshot> snapshot;
    return connectApp (strip, *app, snapshot, isLowLatencyExternalIo(), error);
}

void MixerEngine::removeStripApp (int s, const juce::String& exeName)
{
    auto& strip = getStrip (s);
    if (auto* app = strip.findApp (exeName))
    {
        restoreAppOutput (*app);
        strip.removeApp (*app);
        if (strip.getApps().empty()) setStripSourceNone (s);
    }
}

bool MixerEngine::setStripSourceDesktop (int s, juce::String& error)
{
    auto& strip = getStrip (s);
    undoAppRedirect (s);
    strip.sourceType.store ((int) SourceType::Desktop);

    const bool lowLat = lowLatencyExternal.load (std::memory_order_relaxed);
    strip.setExternalSource (DesktopLoopbackSource::open (lowLat, error));
    return strip.getExternalSource() != nullptr;
}

bool MixerEngine::setStripSourceLoopback (int s, const juce::String& endpointId, const juce::String& name, juce::String& error)
{
    auto& strip = getStrip (s);
    undoAppRedirect (s);
    strip.loopbackId = endpointId;
    strip.loopbackName = name;
    strip.sourceType.store ((int) SourceType::Loopback);

    const bool lowLat = lowLatencyExternal.load (std::memory_order_relaxed);
    strip.setExternalSource (DeviceLoopbackSource::open (endpointId, lowLat, error));
    return strip.getExternalSource() != nullptr;
}

juce::StringArray MixerEngine::getOwnOutputDeviceNames() const
{
    juce::StringArray names;
    if (auto* device = deviceManager.getCurrentAudioDevice())
        names.add (device->getName());
    for (auto& b : buses)
        if (b.active.load() && (BusTarget) b.target.load() == BusTarget::Device && b.deviceName.isNotEmpty())
            names.addIfNotAlreadyThere (b.deviceName);
    return names;
}

bool MixerEngine::isRenderDeviceCapturedOnOtherStrip (int forStrip, const juce::String& deviceId, const juce::String& deviceName) const
{
    const auto pairedInput = deviceName.containsIgnoreCase ("Input")
        ? deviceName.replaceFirstOccurrenceOf ("Input", "Output", true)
        : deviceName;

    for (int i = 0; i < kNumStrips; ++i)
    {
        if (i == forStrip || ! strips[(size_t) i]->active.load())
            continue;
        const auto& other = *strips[(size_t) i];
        const auto st = (SourceType) other.sourceType.load();
        if (st == SourceType::Loopback
            && ((deviceId.isNotEmpty() && other.loopbackId == deviceId)
                || (deviceName.isNotEmpty() && other.loopbackName.equalsIgnoreCase (deviceName))))
            return true;
        if (st == SourceType::Device && deviceName.isNotEmpty()
            && (other.sourceDeviceName.equalsIgnoreCase (deviceName)
                || other.sourceDeviceName.equalsIgnoreCase (pairedInput)))
            return true;
    }
    return false;
}

bool MixerEngine::findUnusedVirtualCableForAppIsolation (int forStrip, juce::String& deviceId, juce::String& deviceName) const
{
    const auto own = getOwnOutputDeviceNames();
    for (const auto& d : listRenderDevices())
    {
        const juce::String id (d.id.c_str()), name (d.name.c_str());
        if (! isVirtualCableDeviceName (name))
            continue;
        if (own.contains (name))
            continue;
        if (isRenderDeviceCapturedOnOtherStrip (forStrip, id, name))
            continue;
        deviceId = id;
        deviceName = name;
        return true;
    }
    return false;
}

void MixerEngine::updateAppPlayback (const AppPlaybackSnapshot& snapshot)
{
    auto* main = deviceManager.getCurrentAudioDevice();
    const auto now = juce::Time::getMillisecondCounter();
    const bool live = main && main->isPlaying() && ! mainCallbackStalled();
    for (int i = 0; i < kNumStrips; ++i)
        for (const auto& app : getStrip (i).getApps())
        {
            app->sharedOutputs.clear();
            auto* capture = app->capture();
            if (! capture)
            {
                app->observeIsolation ({});
                continue;
            }
            const auto pid = capture->capturedAppPid();
            const auto& target = getStrip (i).appOutputDeviceId;
            app->observeIsolation (juce::String (snapshot.isolationMismatch (pid, target.toWideCharPointer()).c_str()));
            for (const auto& name : snapshot.sharedOutputs (pid))
                app->sharedOutputs.add (juce::String (name.c_str()));

            const bool signal = live && getStrip (i).active.load() && capture->isHealthy() && ! app->mute.load()
                             && app->gainDb.load() > -60.0f && snapshot.hasSignal (pid);
            if (! app->watch.observe (capture->bridge, signal, now) || recovery.pending.valid()) continue;

            // Open only this process tree, on a worker with no references to live mixer objects.
            app->watch.markAttempt (now);
            recovery.strip = i;
            recovery.exe = app->exe;
            recovery.pid = pid;
            recovery.id = app->watch.id;
            recovery.frames = app->watch.frames;
            addEvent (getStripName (i) + " / " + app->exe, "Windows has signal but capture stopped. Checking a new stream.");
            try
            {
                recovery.pending = std::async (std::launch::async, [pid, low = isLowLatencyExternalIo()]
                {
                    juce::String error;
                    auto stream = AppLoopbackSource::open (pid, low, error);
                    // An idle seed is not proof that the replacement works.
                    for (int n = 0; stream && stream->bridge.getWriterBlock() == 0 && n < 40; ++n)
                        std::this_thread::sleep_for (std::chrono::milliseconds (20));
                    if (stream && (stream->bridge.getWriterBlock() == 0 || stream->bridge.isIdle() || ! stream->isHealthy())) stream.reset();
                    return stream;
                });
            }
            catch (const std::system_error&)
            {
                addEvent (app->exe, "Could not start the capture worker. Kept the original stream.");
            }
        }
}

void MixerEngine::pollCaptureRecovery (bool cancel)
{
    if (! recovery.pending.valid()) return;
    if (cancel) recovery.strip = -1;
    if (recovery.pending.wait_for (std::chrono::seconds (0)) != std::future_status::ready) return;
    std::unique_ptr<AppLoopbackSource> replacement;
    try { replacement = recovery.pending.get(); }
    catch (const std::exception&) { /* A failed worker must leave the original capture intact. */ }
    if (recovery.strip < 0) return;
    auto& strip = getStrip (recovery.strip);
    auto* app = strip.findApp (recovery.exe);
    if (! strip.active.load() || ! app || ! app->capture()
        || app->capture()->bridge.connectionId != recovery.id) return;
    const auto label = getStripName (recovery.strip) + " / " + app->exe;
    if (app->capture()->bridge.framesWritten() != recovery.frames)
        addEvent (label, "Capture resumed on its own. Kept the original stream.");
    else if (app->mute.load() || app->gainDb.load() <= -60.0f || mainCallbackStalled())
        addEvent (label, "Playback conditions changed. Kept the original stream.");
    else if (! replacement || ! replacement->isHealthy() || replacement->bridge.isIdle() || ! isProcessAlive (recovery.pid))
        addEvent (label, "No replacement packets. Kept the existing capture.");
    else
    {
        strip.setAppCapture (*app, std::move (replacement));
        addEvent (label, "Automatically restarted this capture.");
        juce::Logger::writeToLog ("Recovered stalled app capture " + label);
    }
}

MixerEngine::BusOutputs MixerEngine::liveBusOutputs() const
{
    BusOutputs outputs;
    auto* main = deviceManager.getCurrentAudioDevice();
    const int channels = main && main->isPlaying() ? main->getActiveOutputChannels().countNumberOfSetBits() : 0;
    for (int b = 0; b < kNumBuses; ++b)
    {
        const auto& bus = buses[(size_t) b];
        if (! bus.active.load()) continue;
        const auto target = (BusTarget) bus.target.load();
        if (target == BusTarget::MainPair)
        {
            const int alt = monitorAltPair.load();
            const int pair = bus.monitor.load() && monitorAlt.load() && alt >= 0 ? alt : bus.outputPair.load();
            if (juce::isPositiveAndBelow (pair, (channels + 1) / 2))
                outputs[(size_t) b] = main->getName();
        }
        else if (target == BusTarget::Device && bus.sink && bus.sink->isHealthy())
            outputs[(size_t) b] = bus.deviceName;
    }
    return outputs;
}

int MixerEngine::appPlaybackOverlap (int s, const ChannelStrip::AppInput& app, const BusOutputs& outputs) const
{
    if (! juce::isPositiveAndBelow (s, kNumStrips) || app.sharedOutputs.isEmpty()
        || ! app.capture() || ! app.capture()->isHealthy() || app.mute.load() || app.gainDb.load() <= -60.0f)
        return -1;

    const auto& strip = *strips[(size_t) s];
    if (! strip.active.load() || (SourceType) strip.sourceType.load() != SourceType::App)
        return -1;

    const auto routes = busRoutes();
    const bool anySolo = isSoloActive();
    const bool talking = talkbackOn.load() && talkbackStrip.load() == s;
    const bool post = strip.faderDb.load() + strip.groupDb.load() > -60.0f;
    unsigned pending = 0;
    for (int b = 0; b < kNumBuses; ++b)
    {
        if (! routes.reach[b] || (routes.reach[b] & strip.protectedBuses.load()) != 0) continue;
        const bool monitoring = buses[(size_t) b].monitor.load();
        const bool soloing = anySolo && monitoring;
        const bool soloed = soloing && strip.solo.load();
        const bool enabled = soloing ? omx::stripAudibleOnMonitorBus (soloed, strip.soloSafe.load(), strip.busOn[b].load())
                                     : strip.busOn[b].load();
        const bool pre = ! (monitoring && strip.directMonitor.load())
                      && (soloed ? soloPreFader.load() : strip.sendPre[b].load());
        if ((talking && talkbackBus[(size_t) b].load())
            || (enabled && ! strip.mute.load() && (soloed || strip.sendDb[b].load() > -60.0f)
                && (pre || post)))
            pending |= 1u << b;
    }

    // Follow only audible feeds. A muted intermediate bus breaks the path.
    unsigned visited = 0;
    while (pending != 0)
    {
        const int b = (int) std::countr_zero (pending);
        pending &= pending - 1;
        visited |= 1u << b;
        const auto& bus = buses[(size_t) b];
        if (bus.mute.load() || bus.faderDb.load() + bus.groupDb.load() <= -60.0f) continue;

        const auto& name = outputs[(size_t) b];
        if (name.isNotEmpty() && app.sharedOutputs.contains (name, true)) return b;
        for (int d = 0; d < kNumBuses; ++d)
            if (routes.feedsBus (b, d) && (visited & (1u << d)) == 0 && bus.feedDb[(size_t) d].load() > -60.0f
                && ! (anySolo && buses[(size_t) d].monitor.load()))
                pending |= 1u << d;
    }
    return -1;
}

juce::String MixerEngine::repairIsolation (int s, const juce::String& exe, const juce::String& expectedId)
{
    auto& strip = getStrip (s);
    auto* app = strip.findApp (exe);
    if (! strip.active.load() || (SourceType) strip.sourceType.load() != SourceType::App
        || ! app || ! app->capture() || ! app->isolationChanged || expectedId.isEmpty()
        || strip.appOutputDeviceId != expectedId)
        return "The app or its route changed. No output was changed.";
    if (strip.editLocked (ControlLocks::Device)) return "Unlock the source before restoring isolation.";
    const auto devices = listRenderDevices();
    const auto it = std::find_if (devices.begin(), devices.end(), [&] (const auto& d)
    {
        return expectedId.equalsIgnoreCase (juce::String (d.id.c_str()));
    });
    if (it == devices.end()) return "Isolation device unavailable. Choose another output under Isolate.";
    const juce::String name (it->name.c_str());
    if (getOwnOutputDeviceNames().contains (name, true) || isRenderDeviceCapturedOnOtherStrip (s, expectedId, name))
        return "That output is now in use by the mixer. Choose a free isolation device.";
    const AudioAppSnapshot current;
    const auto pid = current.rootPid (exe.toWideCharPointer());
    if (! pid || pid != app->capture()->capturedAppPid()) return "App restarted. Wait for it to reconnect.";
    juce::String error;
    if (! routeApp (*app, current, expectedId, true, error)) return error;
    return "Requested " + name + " for " + exe + ". Check the app's own output if it stays on another device.";
}

bool MixerEngine::setStripAppOutput (int s, const juce::String& deviceId, const juce::String& deviceName, juce::String& error)
{
    auto& strip = getStrip (s);
    strip.appOutputDeviceId = deviceId;
    strip.appOutputDeviceName = deviceName;
    strip.appOutputAutoAssigned = false;

    if (deviceId.isEmpty())
    {
        undoAppRedirect (s);
        return true;
    }

    const AudioAppSnapshot snapshot;
    bool ok = true;
    for (const auto& app : strip.getApps())
        if (app->capture() != nullptr && ! routeApp (*app, snapshot, deviceId, true, error))
            ok = false;
    return ok;
}

void MixerEngine::undoAppRedirect (int s)
{
    for (const auto& app : getStrip (s).getApps())
        restoreAppOutput (*app);
}

void MixerEngine::undoAllAppRedirects()
{
    for (int s = 0; s < kNumStrips; ++s)
        undoAppRedirect (s);
}

void MixerEngine::startMicCheck (int s, double seconds)
{
    if (micCheck.strip.load (std::memory_order_acquire) >= 0)
        return;   // one at a time: the audio thread may be writing into the buffer
    micCheck.buffer.setSize (2, juce::jmax (1, (int) (getSampleRate() * seconds)));
    micCheck.buffer.clear();
    micCheck.written.store (0);
    if (juce::isPositiveAndBelow (s, kNumStrips))
        micCheck.strip.store (s, std::memory_order_release);
}

int MixerEngine::addStrip()
{
    for (int s = 0; s < kNumUserStrips; ++s)
    {
        auto& strip = getStrip (s);
        if (! strip.active.load())
        {
            strip.resetToDefaults();
            strip.active.store (true);
            return s;
        }
    }
    return -1;
}

void MixerEngine::removeStrip (int s)
{
    auto& strip = getStrip (s);
    strip.active.store (false);
    undoAppRedirect (s);
    strip.resetToDefaults();
    if (isReservedVirtualStrip (s))
        strip.sourceType.store ((int) SourceType::None);

    if (talkbackStrip.load() == s)
    {
        talkbackOn.store (false);
        talkbackStrip.store (-1);
    }

    // Strips that ducked under this one stop ducking.
    for (auto& other : strips)
        if (other->fx.duckSource.load() == s)
        {
            other->fx.duckSource.store (-1);
            other->fx.duckOn.store (false);
        }
}

void MixerEngine::setVirtualCableStripActive (bool active)
{
    auto& strip = getStrip (kVirtualCableStrip);
    if (active == strip.active.load())
        return;

    if (active)
    {
        strip.resetToDefaults();
        strip.sourceType.store ((int) SourceType::None);
        strip.active.store (true);
    }
    else
    {
        removeStrip (kVirtualCableStrip);
    }
}

void MixerEngine::addBus (int b, bool virtualGroup)
{
    if (! juce::isPositiveAndBelow (b, kNumBuses))
        return;
    buses[(size_t) b].borrowed = virtualGroup && ! omx::isVirtualBusSlot (b);
    buses[(size_t) b].active.store (true);
    // Once the user has ordered the buses, a new one goes to the end of its group.
    if (std::any_of (busRank.begin(), busRank.end(), [] (int r) { return r != 0; }))
        busRank[(size_t) b] = kNumBuses + 1;
}

void MixerEngine::removeBus (int b)
{
    if (! juce::isPositiveAndBelow (b, kNumBuses))
        return;

    setBusOff (b);
    auto& bus = buses[(size_t) b];
    bus.active.store (false);
    bus.monitor.store (false);
    bus.faderDb.store (0.0f);
    bus.mute.store (false);
    bus.normOn.store (false);
    bus.normTargetLufs.store (-14.0f);
    bus.normGain.store (1.0f);
    bus.tpLimitOn.store (false);
    bus.tpCeilingDb.store (-1.0f);
    talkbackBus[(size_t) b].store (false);
    bus.inserts.removeAllPlugins();
    bus.customName.clear();
    bus.note.clear();
    bus.colour = -1;
    bus.icon = 0;
    bus.borrowed = false;
    bus.linkGroup.store (0);
    bus.controls.mask.store (0);
    bus.groupDb.store (0.0f);
    bus.fx.eqOn.store (false);   bus.fx.resetEq();
    bus.fx.compOn.store (false); bus.fx.compThresholdDb.store (-18.0f); bus.fx.compRatio.store (3.0f);
    bus.fx.compKneeDb.store (6.0f);
    bus.fx.compAttackMs.store (5.0f); bus.fx.compReleaseMs.store (120.0f);
    bus.pad.reset();
    bus.padEnabled.store (true);
    busPad[(size_t) b].reset();
    bus.panMode.store (ChannelStrip::PanDual);
    bus.panLaw.store (ChannelStrip::PanLaw3dB);
    bus.panL.store (-1.0f);
    bus.panR.store (1.0f);
    bus.alignDelayMs.store (0.0f);
    bus.correlation.store (0.0f);
    {
        const juce::ScopedLock sl (deviceManager.getAudioCallbackLock());
        busAlignLine[(size_t) b].reset();
    }
    for (auto& s : strips)
    {
        s->busOn[b].store (false);
        s->sendPan[b].store (0.0f);
        s->protectedBuses.fetch_and (~(1u << b));
        if (s->echoBus.load() == b) s->echoBus.store (-1);
    }
    for (int o = 0; o < kNumBuses; ++o)
    {
        bus.feedOn[(size_t) o].store (false);
        bus.feedDb[(size_t) o].store (0.0f);
        buses[(size_t) o].feedOn[(size_t) b].store (false);
    }
}

bool MixerEngine::busFeedWouldLoop (int src, int dst) const noexcept
{
    if (src == dst)
        return true;
    // Does dst already reach src through existing feeds?
    std::array<bool, kNumBuses> seen {};
    std::array<int, kNumBuses> stack {};
    int top = 0;
    stack[(size_t) top++] = dst;
    seen[(size_t) dst] = true;
    while (top > 0)
    {
        const int b = stack[(size_t) --top];
        if (b == src)
            return true;
        for (int d = 0; d < kNumBuses; ++d)
            if (buses[(size_t) b].feedOn[(size_t) d].load() && ! seen[(size_t) d])
            {
                seen[(size_t) d] = true;
                stack[(size_t) top++] = d;
            }
    }
    return false;
}

bool MixerEngine::setBusFeed (int src, int dst, bool on)
{
    if (! juce::isPositiveAndBelow (src, kNumBuses) || ! juce::isPositiveAndBelow (dst, kNumBuses))
        return false;
    if (on && busFeedWouldLoop (src, dst))
        return false;
    buses[(size_t) src].feedOn[(size_t) dst].store (on);
    return true;
}

void MixerEngine::setMonitorBus (int b)
{
    for (int i = 0; i < kNumBuses; ++i)
        buses[(size_t) i].monitor.store (i == b);
}

MixerEngine::BusRoutes MixerEngine::busRoutes() const noexcept
{
    static_assert (kNumBuses <= 8); // delay compensation uses 8-bit masks
    BusRoutes routes;
    unsigned active = 0;
    for (int b = 0; b < kNumBuses; ++b)
        if (buses[(size_t) b].active.load (std::memory_order_relaxed))
            active |= 1u << b;

    for (int b = 0; b < kNumBuses; ++b)
        if ((active & (1u << b)) != 0)
        {
            for (int d = 0; d < kNumBuses; ++d)
                if ((active & (1u << d)) != 0 && buses[(size_t) b].feedOn[(size_t) d].load (std::memory_order_relaxed))
                    routes.feeds[b] |= 1u << d;
            routes.reach[b] = routes.feeds[b] | (1u << b);
        }

    // Transitive closure, including the destination itself.
    for (int d = 0; d < kNumBuses; ++d)
        for (int b = 0; b < kNumBuses; ++b)
            if ((routes.reach[b] & (1u << d)) != 0)
                routes.reach[b] |= routes.reach[d];
    return routes;
}

int MixerEngine::blockedDestination (int s, int b) const noexcept
{
    if (! juce::isPositiveAndBelow (s, kNumStrips) || ! juce::isPositiveAndBelow (b, kNumBuses))
        return -1;
    const auto mask = strips[(size_t) s]->protectedBuses.load();
    if (mask == 0) return -1;
    if ((mask & (1u << b)) != 0) return b;
    const unsigned blocked = busRoutes().reach[b] & mask;
    for (int d = 0; d < kNumBuses; ++d)
        if ((blocked & (1u << d)) != 0)
            return d;
    return -1;
}

void MixerEngine::setRouteProtected (int s, int b, bool protect)
{
    if (! juce::isPositiveAndBelow (s, kNumStrips) || ! juce::isPositiveAndBelow (b, kNumBuses))
        return;
    auto& strip = getStrip (s);
    if (protect)
    {
        strip.protectedBuses.fetch_or (1u << b);
        strip.busOn[b].store (false);
    }
    else if (strip.protects (b))
    {
        strip.busOn[b].store (false); // unlocking alone never enables a direct send
        strip.protectedBuses.fetch_and (~(1u << b));
    }
    externalChanges.fetch_add (1);
}

bool MixerEngine::applyMixMinus (int bus, int caller)
{
    if (! juce::isPositiveAndBelow (bus, kNumBuses) || ! juce::isPositiveAndBelow (caller, kNumStrips))
        return false;
    // Refuse the whole operation if it would touch a locked route. A partial
    // mix-minus could send a caller their own voice.
    for (const auto& strip : strips)
        if (strip->active.load() && strip->editLocked (ControlLocks::Routing))
        {
            const bool expected = strip.get() != strips[(size_t) caller].get() && ! strip->protects (bus);
            if (strip->busOn[bus].load() != expected) return false;
        }
    for (const auto& source : buses)
        if (source.feedOn[(size_t) bus].load() && source.controls.has (ControlLocks::Routing)) return false;
    for (int s = 0; s < kNumStrips; ++s)
        if (strips[(size_t) s]->active.load() && ! strips[(size_t) s]->editLocked (ControlLocks::Routing))
            strips[(size_t) s]->setSend (bus, s != caller);
    for (int src = 0; src < kNumBuses; ++src)
        if (buses[(size_t) src].feedOn[(size_t) bus].load())
            setBusFeed (src, bus, false);
    return true;
}

int MixerEngine::getNumActiveStrips() const
{
    int n = 0;
    for (auto& s : strips)
        n += s->active.load() ? 1 : 0;
    return n;
}

int MixerEngine::getNumActiveUserStrips() const
{
    int n = 0;
    for (int s = 0; s < kNumUserStrips; ++s)
        n += strips[(size_t) s]->active.load() ? 1 : 0;
    return n;
}

juce::String MixerEngine::getStripName (int strip) const
{
    if (! juce::isPositiveAndBelow (strip, kNumStrips))
        return {};
    const auto& custom = strips[(size_t) strip]->name;
    if (custom.isNotEmpty())
        return custom;
    return isReservedVirtualStrip (strip) ? juce::String ("Virtual Cable")
                                          : "Input " + juce::String (getStripNumber (strip));
}

int MixerEngine::getStripNumber (int strip) const
{
    // Position among the active user strips, left to right, so the default names follow a reorder.
    int n = 0;
    for (int s : stripOrder)
    {
        if (strips[(size_t) s]->active.load() || s == strip)
            ++n;
        if (s == strip)
            return n;
    }
    return strip + 1;   // the virtual cable strip, or an index out of range
}

int MixerEngine::getNumActiveBuses() const
{
    int n = 0;
    for (auto& b : buses)
        n += b.active.load() ? 1 : 0;
    return n;
}

//==============================================================================
// Solo + named strip presets (see MixerEngine.h)

int MixerEngine::getMonitorBus() const noexcept
{
    for (int b = 0; b < kNumBuses; ++b)
        if (buses[(size_t) b].monitor.load())
            return b;
    return -1;
}

bool MixerEngine::isSoloActive() const noexcept
{
    for (auto& s : strips)
        if (s->active.load() && s->solo.load())
            return true;
    return false;
}

bool MixerEngine::isStripMutedBySolo (int strip) const noexcept
{
    if (! juce::isPositiveAndBelow (strip, kNumStrips) || ! isSoloActive())
        return false;

    const int monitor = getMonitorBus();
    if (monitor < 0)
        return false;   // no monitor bus: solo silences nothing

    const auto& s = *strips[(size_t) strip];
    if (s.solo.load())
        return false;
    // Solo-safe strips routed to the monitor bus keep playing (see StripLogic.h).
    return ! omx::stripAudibleOnMonitorBus (false, s.soloSafe.load(), s.busOn[(size_t) monitor].load());
}

//==============================================================================
// Bus names / groups (see MixerEngine.h)

juce::String MixerEngine::getBusName (int bus) const
{
    if (! juce::isPositiveAndBelow (bus, kNumBuses))
        return {};
    const auto& custom = buses[(size_t) bus].customName;
    return custom.isNotEmpty() ? custom : getBusId (bus);
}

juce::String MixerEngine::getBusId (int bus) const
{
    if (! juce::isPositiveAndBelow (bus, kNumBuses))
        return {};
    return buses[(size_t) bus].borrowed ? borrowedBusName (bus) : juce::String (kBusNames[bus]);
}

// Virtual buses borrow hardware slots from the last one back: A4's slot, then A3, A2, A1.
static constexpr int kBorrowOrder[] { 6, 2, 1, 0 };

juce::String MixerEngine::borrowedBusName (int slot) const
{
    int n = 5;
    for (int b : kBorrowOrder)
    {
        if (b == slot)
            break;
        if (buses[(size_t) b].borrowed && buses[(size_t) b].active.load())
            ++n;
    }
    return "B" + juce::String (n);
}

bool MixerEngine::isVirtualBus (int bus) const noexcept
{
    return juce::isPositiveAndBelow (bus, kNumBuses)
        && (omx::isVirtualBusSlot (bus) || buses[(size_t) bus].borrowed);
}

std::array<int, kNumBuses> MixerEngine::getBusDisplayOrder() const
{
    std::array<int, kNumBuses> order {};
    size_t n = 0;
    for (int b : kBusOrder)
        if (! isVirtualBus (b))
            order[n++] = b;
    for (int b : kBusOrder)
        if (omx::isVirtualBusSlot (b))
            order[n++] = b;
    for (int b : kBorrowOrder)
        if (buses[(size_t) b].borrowed)
            order[n++] = b;
    jassert (n == order.size());
    // The user's order inside each group; the groups themselves stay A then B.
    const auto aEnd = std::stable_partition (order.begin(), order.end(), [this] (int b) { return ! isVirtualBus (b); });
    const auto byRank = [this] (int x, int y) { return busRank[(size_t) x] < busRank[(size_t) y]; };
    std::stable_sort (order.begin(), aEnd, byRank);
    std::stable_sort (aEnd, order.end(), byRank);
    return order;
}

void MixerEngine::moveBus (int bus, int toBus)
{
    if (! juce::isPositiveAndBelow (bus, kNumBuses) || ! juce::isPositiveAndBelow (toBus, kNumBuses)
        || bus == toBus || isVirtualBus (bus) != isVirtualBus (toBus))
        return;
    auto order = getBusDisplayOrder();
    const auto from = std::find (order.begin(), order.end(), bus), to = std::find (order.begin(), order.end(), toBus);
    if (from < to)
        std::rotate (from, from + 1, to + 1);
    else
        std::rotate (to, from, from + 1);
    for (int i = 0; i < kNumBuses; ++i)
        busRank[(size_t) order[(size_t) i]] = i + 1;
}

static_assert (kNumUserStrips == 8, "update MixerEngine::stripOrder's initial order");

std::array<int, kNumStrips> MixerEngine::getStripDisplayOrder() const
{
    std::array<int, kNumStrips> order {};
    order[0] = kVirtualCableStrip;
    std::copy (stripOrder.begin(), stripOrder.end(), order.begin() + 1);
    return order;
}

void MixerEngine::moveStrip (int strip, int toStrip)
{
    auto& o = stripOrder;
    const auto from = std::find (o.begin(), o.end(), strip), to = std::find (o.begin(), o.end(), toStrip);
    if (from == o.end() || to == o.end() || from == to)
        return;
    if (from < to)
        std::rotate (from, from + 1, to + 1);
    else
        std::rotate (to, from, from + 1);
}

void MixerEngine::setBusName (int bus, const juce::String& name)
{
    if (! juce::isPositiveAndBelow (bus, kNumBuses))
        return;
    buses[(size_t) bus].customName = name.trim();
}

int MixerEngine::findNextFreeSlotInGroup (bool virtualGroup) const noexcept
{
    for (int b : kBusOrder)
        if (omx::isVirtualBusSlot (b) == virtualGroup && ! buses[(size_t) b].active.load())
            return b;
    if (virtualGroup)   // B1-B4 taken: borrow a free hardware slot
        for (int b : kBorrowOrder)
            if (! buses[(size_t) b].active.load())
                return b;
    return -1;
}

juce::StringArray MixerEngine::getStripPresetNames() const
{
    juce::StringArray names;
    for (const auto& p : stripPresets)
        names.add (p.name);
    return names;
}

const omx::StripPreset* MixerEngine::findStripPreset (const juce::String& name) const
{
    for (const auto& p : stripPresets)
        if (p.name == name)
            return &p.preset;
    return nullptr;
}

bool MixerEngine::saveStripPreset (const juce::String& name, int strip)
{
    if (name.trim().isEmpty() || ! juce::isPositiveAndBelow (strip, kNumStrips))
        return false;

    auto preset = getStrip (strip).savePreset();
    for (auto& p : stripPresets)
        if (p.name == name)
        {
            p.preset = std::move (preset);
            return true;
        }

    stripPresets.push_back ({ name, std::move (preset) });
    return true;
}

int MixerEngine::applyStripPreset (const juce::String& name, int strip)
{
    for (int i = 0; i < (int) stripPresets.size(); ++i)
        if (stripPresets[(size_t) i].name == name)
            return applyStripPreset (i, strip);
    return -1;
}

int MixerEngine::applyStripPreset (int presetIndex, int strip)
{
    if (! juce::isPositiveAndBelow (presetIndex, (int) stripPresets.size())
        || ! juce::isPositiveAndBelow (strip, kNumStrips))
        return -1;

    auto& target = getStrip (strip);
    const int missing = target.loadPreset (stripPresets[(size_t) presetIndex].preset, formatManager,
                                           [this] (const juce::String& file) { return scanner != nullptr && scanner->isBlacklisted (file); });

    // A preset saved on another strip may duck under this very strip: a strip can't
    // duck under itself, so that part is dropped.
    if (target.fx.duckSource.load() == strip)
    {
        target.fx.duckSource.store (-1);
        target.fx.duckOn.store (false);
    }
    return missing;
}

bool MixerEngine::deleteStripPreset (const juce::String& name)
{
    for (auto it = stripPresets.begin(); it != stripPresets.end(); ++it)
        if (it->name == name)
        {
            stripPresets.erase (it);
            return true;
        }
    return false;
}

bool MixerEngine::mainCallbackStalled() const noexcept
{
    auto* d = deviceManager.getCurrentAudioDevice();
    return d != nullptr && d->isPlaying() && ! mainCallback.alive();
}

juce::String MixerEngine::restartAudioDevices()
{
    const auto setup = deviceManager.getAudioDeviceSetup();
    deviceManager.closeAudioDevice();
    auto error = deviceManager.setAudioDeviceSetup (setup, true);
    reopenExternalDevices();
    return error;
}

juce::String MixerEngine::recoverExclusiveOutput()
{
    if (recorder.isRecording())
        return {};

    if (exclusiveStartup.takeRetry())
    {
        auto* device = deviceManager.getCurrentAudioDevice();
        if (device != nullptr && device->getTypeName() == "Windows Audio (Exclusive Mode)"
            && device->getCurrentBufferSizeSamples() < device->getDefaultBufferSize())
        {
            const auto previous = deviceManager.getAudioDeviceSetup();
            auto setup = previous;
            setup.bufferSize = device->getDefaultBufferSize();
            if (auto err = deviceManager.setAudioDeviceSetup (setup, true); err.isNotEmpty())
            {
                const auto rollback = deviceManager.setAudioDeviceSetup (previous, true);
                exclusiveStartup.cancelRetry();
                return "Exclusive audio stalled. Default buffer failed. " + err + " " + rollback;
            }
            // A driver can clamp even its own default to a smaller period.
            exclusiveStartup.cancelRetry();
            return "Exclusive audio stalled. Switched to the device default of "
                   + juce::String (getMaxBlockSize()) + " frames.";
        }
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = buses[(size_t) b];
        if (bus.sink == nullptr || ! bus.sink->needsDefaultBuffer()) continue;
        const auto name = bus.deviceName;
        juce::String error;
        if (! setBusDevice (b, name, error, DeviceChange::RetryDefault))
            return "Exclusive output stalled on " + name + ". " + error;
        return name + (isBusSinkExclusive (b) ? " stalled. Switched to its default buffer."
                                              : " stalled. Switched to shared mode.");
    }
    return {};
}

void MixerEngine::maintainSources (bool background)
{
    // Device lists are only scanned if something actually needs reconnecting.
    std::optional<juce::StringArray> inputNames, outputNames;
    std::optional<AudioAppSnapshot> appSnapshot;

    for (int i = 0; i < kNumStrips; ++i)
    {
        auto& s = *strips[(size_t) i];
        if (! s.active.load())
            continue;
        auto* current = s.getExternalSource();
        const auto type = (SourceType) s.sourceType.load();
        if (background && (type == SourceType::Device || type == SourceType::Loopback || type == SourceType::Desktop))
        {
            if (! current || ! current->isHealthy()) queueDevice (i, type);
            continue;
        }

        switch (type)
        {
            case SourceType::Device:
            {
                if (current != nullptr && current->isHealthy())
                    break;

                if (current != nullptr)
                    s.setExternalSource (nullptr);   // unplugged / stalled

                if (! inputNames)
                    inputNames = getWindowsInputNames();

                if (inputNames->contains (s.sourceDeviceName))
                {
                    juce::String error;
                    setStripSourceDevice (i, s.sourceDeviceName, error);
                }
                else
                {
                    // Same mic, new name (another USB port): take it if it is the only match.
                    std::vector<std::string> names;
                    for (const auto& n : *inputNames)
                        names.push_back (n.toStdString());
                    if (const int k = omx::findRenamedEndpoint (names, s.sourceDeviceName.toStdString()); k >= 0)
                    {
                        juce::String error;
                        setStripSourceDevice (i, (*inputNames)[k], error);
                    }
                }
                break;
            }

            case SourceType::App:
            {
                if (s.getApps().empty())
                    break;

                // If OpenMix auto-assigned an isolation virtual cable that the user has now
                // connected to a bus or another strip, vacate it so the app doesn't bleed there.
                if (s.appOutputAutoAssigned && s.appOutputDeviceId.isNotEmpty())
                {
                    const auto own = getOwnOutputDeviceNames();
                    if (own.contains (s.appOutputDeviceName)
                        || isRenderDeviceCapturedOnOtherStrip (i, s.appOutputDeviceId, s.appOutputDeviceName))
                    {
                        juce::String newId, newName, routeErr;
                        if (findUnusedVirtualCableForAppIsolation (i, newId, newName)
                            && setStripAppOutput (i, newId, newName, routeErr))
                        {
                            s.appOutputAutoAssigned = true;
                        }
                        else
                        {
                            undoAppRedirect (i);
                            s.appOutputDeviceId.clear();
                            s.appOutputDeviceName.clear();
                            s.appOutputAutoAssigned = false;
                        }
                    }
                }

                for (const auto& app : s.getApps())
                {
                    // Drain flags on the message thread, never log from a capture callback.
                    if (auto* input = app->capture())
                    {
                        const int breaks = input->bridge.pendingDiscontinuities.exchange (0, std::memory_order_relaxed);
                        if (breaks > 0)
                        {
                            addEvent (getStripName (i) + " / " + app->exe, juce::String (breaks) + " Windows packet discontinuities", 0, AudioEvent::discontinuity, breaks);
                            juce::Logger::writeToLog (juce::Time::getCurrentTime().toString (false, true, true, true)
                                + " Windows capture discontinuities since last check " + juce::String (breaks)
                                + " (" + getStripName (i) + " / " + app->exe + ")");
                        }
                    }
                    juce::String error;
                    connectApp (s, *app, appSnapshot, isLowLatencyExternalIo(), error);
                }
                break;
            }

            case SourceType::Desktop:
            {
                if (current != nullptr && current->isHealthy())
                    break;
                if (current != nullptr)
                    s.setExternalSource (nullptr);
                juce::String error;
                setStripSourceDesktop (i, error);
                break;
            }

            case SourceType::Loopback:
            {
                if (current != nullptr && current->isHealthy())
                    break;
                if (current != nullptr)
                    s.setExternalSource (nullptr);   // device removed or stream invalidated

                // Reconnect by endpoint ID, or by name if Windows gave the device a new ID.
                for (const auto& d : listRenderDevices())
                {
                    const juce::String id (d.id.c_str()), name (d.name.c_str());
                    if (id == s.loopbackId || name == s.loopbackName)
                    {
                        juce::String error;
                        setStripSourceLoopback (i, id, name, error);
                        break;
                    }
                }
                break;
            }

            case SourceType::None:
            case SourceType::AsioReturn:
            case SourceType::Main:
                break;
        }
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = buses[(size_t) b];
        if ((BusTarget) bus.target.load() != BusTarget::Device || bus.deviceName.isEmpty())
            continue;

        if (bus.sink != nullptr && bus.sink->isHealthy())
            continue;
        if (background)
        {
            if (bus.active.load()) queueDevice (b, SourceType::None);
            continue;
        }

        if (bus.sink != nullptr)
        {
            std::unique_ptr<DeviceOutputSink> dead;
            {
                const juce::ScopedLock sl (bus.sinkLock);
                std::swap (dead, bus.sink);
            }
        }

        if (! outputNames)
            outputNames = getWindowsOutputNames();

        if (outputNames->contains (bus.deviceName))
        {
            juce::String error;
            const auto name = bus.deviceName;
            setBusDevice (b, name, error);
        }
    }
}

void MixerEngine::reopenExternalDevices()
{
    pollDeviceRecovery (true);
    for (auto& s : strips)
    {
        if (! s->getApps().empty())
        {
            for (const auto& app : s->getApps())
                s->setAppCapture (*app, nullptr);
        }
        else if (s->getExternalSource() != nullptr)
            s->setExternalSource (nullptr);
    }

    for (auto& bus : buses)
    {
        std::unique_ptr<DeviceOutputSink> dead;
        {
            const juce::ScopedLock sl (bus.sinkLock);
            std::swap (dead, bus.sink);
        }
        rememberSinkRatio (bus, dead.get());
    }
    maintainSources();
}

void MixerEngine::setBusOff (int b)
{
    auto& bus = getBus (b);
    bus.target.store ((int) BusTarget::Off);

    std::unique_ptr<DeviceOutputSink> old;
    {
        const juce::ScopedLock sl (bus.sinkLock);
        std::swap (old, bus.sink);
    }
    rememberSinkRatio (bus, old.get());
}

void MixerEngine::rememberSinkRatio (Bus& bus, const DeviceOutputSink* sink)
{
    if (sink == nullptr)
        return;
    bus.learnedRatio = sink->bridge.getAppliedRatio();
    bus.learnedRatioDevice = bus.deviceName;
}

void MixerEngine::setBusMainPair (int b, int pair)
{
    setBusOff (b);
    auto& bus = getBus (b);
    bus.outputPair.store (pair);
    bus.target.store ((int) BusTarget::MainPair);
}

void MixerEngine::setBusVirtualDriver (int b)
{
    setBusOff (b);
    driverBridge.open (getSampleRate(), getMaxBlockSize());
    getBus (b).target.store ((int) BusTarget::VirtualDriver);
}

bool MixerEngine::setBusDevice (int b, const juce::String& name, juce::String& error, DeviceChange change)
{
    auto& bus = getBus (b);
    const auto selectDevice = [&]
    {
        setBusOff (b);
        bus.deviceName = name;
        bus.target.store ((int) BusTarget::Device);
    };
    if (change != DeviceChange::Select)
        selectDevice();
    else if (bus.sink && bus.deviceName == name && bus.sink->isHealthy())
        return true;

    if (name.isEmpty())
    {
        error = "No output device was selected.";
        return false;
    }
    // The stalled clock cannot supply a useful drift estimate for its replacement.
    const double seedRatio = change != DeviceChange::RetryDefault && bus.learnedRatioDevice == name
                               ? bus.learnedRatio : 1.0;
    auto* type = getWindowsAudioType();
    if (type == nullptr)
    {
        error = "Windows Audio isn't available";
        return false;
    }

    type->scanForDevices();
    const bool lowLat = lowLatencyExternal.load (std::memory_order_relaxed);
    auto* llType = lowLat ? getWindowsLowLatencyAudioType() : nullptr;
    if (llType != nullptr)
        llType->scanForDevices();
    // Never on a virtual cable: VB-Cable drops most of an exclusive stream's audio.
    auto* exType = bus.exclusive && ! isVirtualCableDeviceName (name) ? getWindowsExclusiveAudioType() : nullptr;
    if (exType != nullptr)
        exType->scanForDevices();
    auto sink = DeviceOutputSink::open (exType, llType, *type, name, getSampleRate(), lowLat, error,
                                        seedRatio, change == DeviceChange::RetryDefault);
    if (sink == nullptr)
        return false;

    if (change == DeviceChange::Select)
        selectDevice();
    {
        const juce::ScopedLock sl (bus.sinkLock);
        bus.sink = std::move (sink);
    }
    return true;
}

bool MixerEngine::setBusExclusive (int b, bool exclusive)
{
    auto& bus = getBus (b);
    const bool wasExclusive = isBusSinkExclusive (b);
    bus.exclusive = exclusive;
    if ((BusTarget) bus.target.load() != BusTarget::Device)
        return true;

    juce::String error;
    const auto name = bus.deviceName;
    if (setBusDevice (b, name, error))
    {
        // Opening exclusive can fall back to shared in DeviceOutputSink.
        bus.exclusive = isBusSinkExclusive (b);
        return bus.exclusive == exclusive;
    }

    bus.exclusive = wasExclusive;
    if (setBusDevice (b, name, error))
        bus.exclusive = isBusSinkExclusive (b);
    return false;
}

bool MixerEngine::isBusSinkExclusive (int b) const
{
    const auto& bus = buses[(size_t) b];
    return bus.sink != nullptr && bus.sink->isExclusive();
}

int MixerEngine::callbackP999Us() const noexcept
{
    return callbackTimes.percentile999 (longestCallbackUs());
}

juce::StringArray MixerEngine::getDisconnectedDevices() const
{
    juce::StringArray lost;
    for (const auto& strip : strips)
        if (strip->active.load() && (SourceType) strip->sourceType.load() == SourceType::Device
            && strip->sourceDeviceName.isNotEmpty() && strip->getExternalSource() == nullptr)
            lost.addIfNotAlreadyThere (strip->sourceDeviceName);
    for (const auto& bus : buses)
        if (bus.active.load() && (BusTarget) bus.target.load() == BusTarget::Device
            && bus.deviceName.isNotEmpty() && bus.sink == nullptr)
            lost.addIfNotAlreadyThere (bus.deviceName);
    if (deviceManager.getCurrentAudioDevice() == nullptr)
    {
        const auto setup = deviceManager.getAudioDeviceSetup();
        if (setup.outputDeviceName.isNotEmpty() || setup.inputDeviceName.isNotEmpty())
            lost.insert (0, setup.inputDeviceName.isNotEmpty() ? setup.inputDeviceName : setup.outputDeviceName);
    }
    return lost;
}

int MixerEngine::getLinkDropouts() const
{
    int total = 0;
    for (auto& s : strips)
        s->forEachExternalSource ([&] (ExternalSource& src, const auto&)
        {
            total += src.bridge.underruns.load() + src.bridge.overruns.load();
        });

    for (auto& bus : buses)
        if (bus.sink != nullptr)
            total += bus.sink->bridge.underruns.load() + bus.sink->bridge.overruns.load();

    return total;
}

juce::String MixerEngine::getDropoutBreakdown (bool withRates) const
{
    juce::StringArray parts;
    const auto append = [&] (const juce::String& name, const ClockBridge& br, bool output)
    {
        const int u = br.underruns.load(), o = br.overruns.load();
        if (u + o == 0) return;
        auto text = name + ": " + juce::String (u) + "u/" + juce::String (o) + "o";
        if (output || withRates)
        {
            text << " (buffer " << juce::String (br.getDelayMs(), 1) << " ms, blocks "
                 << br.getWriterBlock() << " in / " << br.getReaderBlock() << " out";
            if (withRates)
                text << ", fill " << juce::String (br.getFillMs(), 1) << " ms, rates "
                     << juce::String (br.measuredWriterRate(), 1) << " in / "
                     << juce::String (br.measuredReaderRate(), 1) << " out, ratio "
                     << juce::String (br.getMeasuredRatio(), 5) << " applied "
                     << juce::String (br.getAppliedRatio(), 5);
            if (output && withRates && u > 0 && br.lastMissingFrames() > 0)
                text << ", last gap began " << juce::String (br.lastMissingFrames()) << " frames short";
            text << ")";
        }
        parts.add (text);
    };
    for (int i = 0; i < kNumStrips; ++i)
        strips[(size_t) i]->forEachExternalSource ([&] (ExternalSource& src, const juce::String& exe)
        {
            append (getStripName (i) + (exe.isEmpty() ? "" : " / " + exe), src.bridge, false);
        });
    for (int b = 0; b < kNumBuses; ++b)
        if (buses[(size_t) b].sink != nullptr)
            append (getBusName (b), buses[(size_t) b].sink->bridge, true);
    return parts.joinIntoString (", ");
}

void MixerEngine::resetDropoutCounters()
{
    for (auto& s : strips)
        s->forEachExternalSource ([] (ExternalSource& src, const auto&)
        {
            src.bridge.firstUnder.take();
            src.bridge.firstOver.take();
            src.bridge.underruns.store (0);
            src.bridge.overruns.store (0);
            src.bridge.pendingDiscontinuities.store (0);
        });

    for (auto& bus : buses)
        if (bus.sink != nullptr)
        {
            bus.sink->bridge.firstUnder.take();
            bus.sink->bridge.firstOver.take();
            bus.sink->bridge.underruns.store (0);
            bus.sink->bridge.overruns.store (0);
        }

    const juce::ScopedLock sl (healthLock);
    previousLinks.clear();
}

int MixerEngine::recommendBuffer (const std::vector<HealthPoint>& history, int current, const juce::Array<int>& sizes)
{
    if (current <= 0 || history.size() < 5) return 0;
    int larger = 0, smaller = 0;
    for (const int frames : sizes)
    {
        if (frames > current && (larger == 0 || frames < larger)) larger = frames;
        if (frames < current && frames >= 64 && frames > smaller) smaller = frames;
    }

    int samples = 0, xruns = 0, late = 0, busy = 0;
    float peak = 0;
    bool clean = true;
    for (auto it = history.rbegin(); it != history.rend(); ++it)
    {
        const auto age = history.back().timeMs - it->timeMs;
        if (age > 65000u || it->peakPct <= 0.0f) break;
        ++samples;
        if (age < 20000u)
        {
            xruns += it->deviceDropoutDelta;
            if (it->lateBlocks || it->peakPct >= 100.0f) ++late;
            if (it->cpuPct >= 80.0f) ++busy;
        }
        peak = juce::jmax (peak, it->peakPct);
        if (it->deviceDropoutDelta || it->dropoutDelta || it->lateBlocks) clean = false;
    }
    // Ignore isolated spikes. A late app or second device has its own clock bridge.
    if (samples >= 5 && (xruns >= 2 || late >= 2 || busy >= 3)) return larger;
    // Only suggest a lower-latency trial with enough margin for shorter callbacks.
    if (clean && samples >= 60 && smaller > 0 && peak * current < 55.0f * smaller)
        return smaller;
    return 0;
}

int MixerEngine::suggestedBuffer() const
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr || ! device->isPlaying() || mainCallbackStalled() || mainDeviceHasSplitClocks()
        || sampledGeneration != audioGeneration.load())
        return 0;
    return recommendBuffer (getHealthTimeline(), device->getCurrentBufferSizeSamples(), device->getAvailableBufferSizes());
}

juce::String MixerEngine::applySuggestedBuffer (int frames)
{
    if (recorder.isRecording()) return "Stop recording before changing the buffer.";
    if (frames <= 0 || frames != suggestedBuffer()) return "Conditions changed. Check the latest recommendation.";
    auto previous = deviceManager.getAudioDeviceSetup();
    auto next = previous;
    next.bufferSize = frames;
    const auto error = deviceManager.setAudioDeviceSetup (next, true);
    auto* device = deviceManager.getCurrentAudioDevice();
    if (error.isEmpty() && device != nullptr && device->getCurrentBufferSizeSamples() == frames)
        return "Buffer set to " + juce::String (frames) + " frames. Checking the new timing.";
    if (device == nullptr || device->getCurrentBufferSizeSamples() != previous.bufferSize)
    {
        const auto restoreError = deviceManager.setAudioDeviceSetup (previous, true);
        if (restoreError.isNotEmpty()) return "Could not restore the previous setup. " + restoreError;
    }
    return error.isNotEmpty() ? error : juce::String ("The driver did not accept that buffer size.");
}

namespace
{
    juce::String eventTime (juce::int64 ms)
    {
        const juce::Time time (ms);
        return time.formatted ("%Y-%m-%d %H:%M:%S") + "." + juce::String (time.getMilliseconds()).paddedLeft ('0', 3);
    }
}

void MixerEngine::trimEvents()
{
    const auto cutoff = juce::Time::currentTimeMillis() - 7LL * 86400000;
    const auto oldSize = events.size();
    std::erase_if (events, [cutoff] (const auto& e) { return e.timestamp < cutoff; });
    if (events.size() > 100) events.erase (events.begin(), events.end() - 100);
    if (events.size() != oldSize) historyDirty = true;
}

bool MixerEngine::MemoryTrend::push (int mib)
{
    if (size == (int) samples.size())
    {
        std::move (samples.begin() + 1, samples.end(), samples.begin());
        --size;
    }
    samples[(size_t) size++] = mib;
    const bool previous = growing;
    growing = size == (int) samples.size() && change() >= 128 && change() >= samples[0] / 4
           && samples[5] > samples[0] && samples[10] > samples[5] && samples[15] > samples[10];
    return growing && ! previous;
}

void MixerEngine::sampleMemory()
{
    const auto now = juce::Time::getMillisecondCounter();
    if (memory.size && now - lastMemoryMs < 60000u) return;
    PROCESS_MEMORY_COUNTERS_EX info {};
    if (! GetProcessMemoryInfo (GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*> (&info), sizeof (info))) return;
    if (now - lastMemoryMs >= 120000u) memory = {}; // don't count sleep time
    lastMemoryMs = now;
    if (memory.push ((int) (info.PrivateUsage / 1048576)))
        addEvent ("OpenMix memory", "Private memory grew by " + juce::String (memory.change())
                  + " MiB over 15 min. Check recent media and plug-in loads.", 0, AudioEvent::memoryGrowth, memory.change());
}

void MixerEngine::addEvent (const juce::String& name, const juce::String& details, double ageMs,
                            int kind, int count, uint64_t link, double atMs)
{
    const auto ms = juce::Time::currentTimeMillis() - (juce::int64) ageMs;
    auto pos = std::upper_bound (events.begin(), events.end(), ms,
                                 [] (auto stamp, const AudioEvent& e) { return stamp < e.timestamp; });
    AudioEvent event { eventTime (ms), name, details, ms, kind, count, false, link, atMs };
    // Compare first-fault times even across the one-second sampling boundary.
    // Driver counters and sampled estimates do not have accurate event times.
    if (link && atMs > 0)
        for (auto& prev : events)
            if (prev.link && prev.link != link && prev.atMs > 0 && std::abs (prev.atMs - atMs) <= 50.0)
            {
                prev.coincident = event.coincident = true;
            }
    events.insert (pos, std::move (event));
    historyDirty = true;
    trimEvents();
}

void MixerEngine::openEventHistory (const juce::File& file)
{
    saveEventHistory (true);
    events.clear();
    historyFile = file;
    historyDirty = false;
    if (! file.existsAsFile()) return;
    if (file.getSize() > 1024 * 1024) { historyDirty = true; return; }
    auto xml = juce::XmlDocument::parse (file);
    if (! xml || ! xml->hasTagName ("AudioEvents")) { historyDirty = true; return; }
    const auto now = juce::Time::currentTimeMillis();
    for (auto* child : xml->getChildWithTagNameIterator ("Event"))
    {
        const auto ms = child->getStringAttribute ("ms").getLargeIntValue();
        if (ms <= 0 || ms > now) { historyDirty = true; continue; }
        events.push_back ({ eventTime (ms), child->getStringAttribute ("source"), child->getStringAttribute ("detail"), ms,
                            child->getIntAttribute ("kind"), child->getIntAttribute ("count"), child->getBoolAttribute ("coincident") });
    }
    std::stable_sort (events.begin(), events.end(), [] (const auto& a, const auto& b) { return a.timestamp < b.timestamp; });
    trimEvents();
}

void MixerEngine::clearAudioEvents()
{
    events.clear();
    historyDirty = true;
    saveEventHistory();
}

void MixerEngine::saveEventHistory (bool flush)
{
    if (historyFile == juce::File()) return;
    trimEvents();
    if (historyWrite.valid())
    {
        if (! flush && historyWrite.wait_for (std::chrono::seconds (0)) != std::future_status::ready) return;
        try { if (! historyWrite.get()) historyDirty = true; }
        catch (const std::exception&) { historyDirty = true; }
    }
    if (! historyDirty) return;
    auto write = [file = historyFile, entries = events]
    {
        if (entries.empty()) return ! file.existsAsFile() || file.deleteFile();
        juce::XmlElement root ("AudioEvents");
        for (const auto& e : entries)
        {
            auto* item = root.createNewChildElement ("Event");
            item->setAttribute ("ms", juce::String (e.timestamp));
            item->setAttribute ("source", e.source);
            item->setAttribute ("detail", e.details);
            item->setAttribute ("kind", e.kind);
            item->setAttribute ("count", e.count);
            item->setAttribute ("coincident", e.coincident);
        }
        return file.getParentDirectory().createDirectory().wasOk() && root.writeTo (file);
    };
    if (flush) { historyDirty = ! write(); return; }
    try
    {
        historyWrite = std::async (std::launch::async, std::move (write));
        historyDirty = false;
    }
    catch (const std::system_error&) { /* retry on the next health tick */ }
}

MixerEngine::DropoutReport MixerEngine::sampleHealthTimeline()
{
    sampleMemory();
    DropoutReport report;
    auto rows = getBridgeHealthRows (true);
    auto* device = deviceManager.getCurrentAudioDevice();
    const int deviceDrops = juce::jmax (0, deviceDropouts());
    const juce::ScopedLock sl (healthLock);
    const auto generation = audioGeneration.load();
    if (generation != sampledGeneration)
    {
        lastDeviceDropouts = 0;
        lastLateBlocks = 0;
        sampledGeneration = generation;
        for (auto& e : events) e.link = 0;
        healthTimeline.clear();
    }
    // A disconnect or counter reset on one connection must not hide a gap on another.
    HealthPoint pt;
    std::vector<PreviousLink> current;
    current.reserve (rows.size());
    for (auto& row : rows)
    {
        pt.maxBridgeMs = juce::jmax (pt.maxBridgeMs, row.delayMs);
        current.push_back ({ row.connectionId, row.underruns, row.overruns });
        for (const auto& prev : previousLinks)
            if (prev.id == row.connectionId)
            {
                if (row.underruns >= prev.underruns) row.underruns -= prev.underruns;
                if (row.overruns >= prev.overruns) row.overruns -= prev.overruns;
                break;
            }
        pt.dropoutDelta += row.underruns + row.overruns;
        if (row.underruns + row.overruns > 0) report.links.push_back (row);
    }
    previousLinks = std::move (current);
    pt.timeMs = juce::Time::getMillisecondCounter();
    pt.cpuPct = cpuUsagePercent.load (std::memory_order_relaxed);
    pt.peakPct = intervalPeakPct.exchange (0.0f, std::memory_order_relaxed);
    const auto late = callbackOverruns();
    pt.lateBlocks = late >= lastLateBlocks ? late - lastLateBlocks : 0;
    lastLateBlocks = late;
    pt.deviceDropoutDelta = juce::jmax (0, deviceDrops - lastDeviceDropouts);
    lastDeviceDropouts = deviceDrops;
    report.device = pt.deviceDropoutDelta;
    if (report.device > 0 && device != nullptr)
        addEvent (device->getName(), juce::String (report.device) + " device xruns  /  "
                  + juce::String (device->getCurrentBufferSizeSamples()) + " frames  /  "
                  + juce::String (device->getCurrentSampleRate(), 0) + " Hz", 0, AudioEvent::deviceXrun, report.device);
    for (const auto& row : report.links)
    {
        const auto describe = [&] (int count, const char* kind, int type, const ClockBridge::Fault& fault)
        {
            if (count == 0) return;
            const bool exact = fault.atMs > 0;
            juce::String detail;
            detail << count << " " << kind << (count == 1 ? "" : "s")
                   << (exact ? (count == 1 ? "  /  " : "  /  first gap: ") : "  /  sampled ")
                   << "fill " << juce::String (exact ? fault.fill : row.fillMs, 2)
                   << " ms, target " << juce::String (exact ? fault.target : row.delayMs, 2)
                   << " ms  /  blocks " << (exact ? fault.in : row.writerBlock) << " in, "
                   << (exact ? fault.out : row.readerBlock) << " out";
            if (exact && fault.packetAgeMs >= 0)
                detail << "  /  last packet " << juce::String (fault.packetAgeMs, 1) << " ms ago";
            if (exact && fault.pollAgeMs >= 0)
                detail << ", last poll " << juce::String (fault.pollAgeMs, 1) << " ms ago";
            addEvent (row.name, detail, exact ? fault.ageMs() : 0, type, count, row.connectionId, fault.atMs);
        };
        describe (row.underruns, "underrun", AudioEvent::underrun, row.under);
        describe (row.overruns, "overrun", AudioEvent::overrun, row.over);
    }
    healthTimeline.push_back (pt);
    while (healthTimeline.size() > 90 || pt.timeMs - healthTimeline.front().timeMs > 90000u)
        healthTimeline.erase (healthTimeline.begin());
    return report;
}

std::vector<MixerEngine::HealthPoint> MixerEngine::getHealthTimeline() const
{
    const juce::ScopedLock sl (healthLock);
    return healthTimeline;
}

std::vector<MixerEngine::BridgeHealthRow> MixerEngine::getBridgeHealthRows (bool collectFaults) const
{
    std::vector<BridgeHealthRow> rows;
    auto pushBridge = [&rows, collectFaults] (const juce::String& name, bool isInput, ClockBridge& br)
    {
        BridgeHealthRow r;
        r.connectionId = br.connectionId;
        r.name = name;
        r.isInput = isInput;
        r.delayMs = br.getDelayMs();
        r.fillMs = br.getFillMs();
        r.underruns = br.underruns.load (std::memory_order_acquire);
        r.overruns = br.overruns.load (std::memory_order_acquire);
        if (collectFaults)
        {
            r.under = br.firstUnder.take();
            r.over = br.firstOver.take();
        }
        r.ratioPpm = br.getCorrectionPpm();
        r.writerBlock = br.getWriterBlock();
        r.readerBlock = br.getReaderBlock();
        rows.push_back (std::move (r));
    };

    for (int i = 0; i < kNumStrips; ++i)
        strips[(size_t) i]->forEachExternalSource ([&] (ExternalSource& src, const juce::String& exe)
        {
            pushBridge (getStripName (i) + (exe.isEmpty() ? "" : " / " + exe), true, src.bridge);
        });

    for (int b = 0; b < kNumBuses; ++b)
        if (buses[(size_t) b].sink != nullptr)
            pushBridge (getBusName (b), false, buses[(size_t) b].sink->bridge);

    return rows;
}

juce::String MixerEngine::restartCapture (int index, const juce::String& exe)
{
    if (! juce::isPositiveAndBelow (index, kNumStrips)) return "Strip unavailable.";
    auto& strip = getStrip (index);
    auto* app = strip.findApp (exe);
    if (! strip.active.load() || (SourceType) strip.sourceType.load() != SourceType::App || app == nullptr)
        return "This app is no longer on the strip.";

    // Prepare the new stream first, outside the source lock. If Windows refuses
    // the request the existing stream and every other app stay connected.
    AudioAppSnapshot snapshot;
    const auto pid = snapshot.rootPid (app->exe.toWideCharPointer());
    if (pid == 0) return "Waiting for " + exe + " to start playback.";
    juce::String error;
    auto replacement = AppLoopbackSource::open (pid, isLowLatencyExternalIo(), error);
    if (! replacement) return error.isNotEmpty() ? error : juce::String ("Capture could not start.");
    strip.setAppCapture (*app, std::move (replacement));
    return "Restarted capture for " + exe + ".";
}

juce::String MixerEngine::checkAfterWake (bool background)
{
    // The regular source check replaces only failed links. Never open a default
    // device, interrupt a recording or restart an already healthy master.
    maintainSources (background);
    auto* main = deviceManager.getCurrentAudioDevice();
    if (main != nullptr && main->isPlaying() && ! mainCallbackStalled()) return {};
    if (recorder.isRecording()) return "Audio stopped after wake. Check Audio health after recording.";
    const auto setup = deviceManager.getAudioDeviceSetup();
    if (setup.inputDeviceName.isEmpty() && setup.outputDeviceName.isEmpty()) return {};
    if (background && beginMainRecovery()) return {};
    auto* type = deviceManager.getCurrentDeviceTypeObject();
    if (type == nullptr) return "Audio driver unavailable after wake.";
    type->scanForDevices();
    if ((setup.inputDeviceName.isNotEmpty() && ! type->getDeviceNames (true).contains (setup.inputDeviceName))
        || (setup.outputDeviceName.isNotEmpty() && ! type->getDeviceNames (false).contains (setup.outputDeviceName)))
        return "Saved device unavailable after wake. Reconnect it or choose another device.";
    deviceManager.closeAudioDevice();
    const auto error = deviceManager.setAudioDeviceSetup (setup, true);
    return error.isEmpty() ? juce::String ("Reconnected your audio device after wake.") : error;
}

MixerEngine::Highlights MixerEngine::traceRoutes (int strip, int bus) const noexcept
{
    Highlights result;
    const bool fromStrip = juce::isPositiveAndBelow (strip, kNumStrips);
    if (! fromStrip && ! juce::isPositiveAndBelow (bus, kNumBuses)) return result;
    const auto routes = busRoutes();
    const bool solo = isSoloActive();
    unsigned reach[kNumBuses] {};
    // Follow enabled sends even on quiet inputs, so the path remains inspectable
    // while an app is paused. Suppressed monitor feeds cannot carry a signal.
    for (int b = 0; b < kNumBuses; ++b)
        reach[b] = routes.feeds[b] | (1u << b);
    for (int d = 0; d < kNumBuses; ++d)
    {
        if (solo && getBus (d).monitor.load())
            for (int i = 0; i < kNumBuses; ++i)
                if (i != d) reach[i] &= ~(1u << d);
    }
    for (int d = 0; d < kNumBuses; ++d)
        for (int b = 0; b < kNumBuses; ++b)
            if (reach[b] & (1u << d)) reach[b] |= reach[d];

    if (! fromStrip)
    {
        result.buses = reach[bus];
        for (int b = 0; b < kNumBuses; ++b)
            if (reach[b] & (1u << bus)) result.buses |= 1u << b;
    }
    for (int s = 0; s < kNumStrips; ++s)
    {
        const auto& input = *strips[(size_t) s];
        if (! input.active.load() || (fromStrip && s != strip)) continue;
        for (int b = 0; b < kNumBuses; ++b)
        {
            const auto& dst = getBus (b);
            if (! dst.active.load() || (routes.reach[b] & input.protectedBuses.load())) continue;
            const bool on = input.busOn[b].load();
            if (solo && dst.monitor.load() ? ! omx::stripAudibleOnMonitorBus (input.solo.load(), input.soloSafe.load(), on) : ! on)
                continue;
            if (fromStrip) result.buses |= reach[b];
            else if (reach[b] & (1u << bus)) result.strips |= 1u << s;
        }
    }
    return result;
}

std::vector<MixerEngine::SignalPath> MixerEngine::getSignalPaths (int onlyStrip, int onlyBus) const
{
    std::vector<SignalPath> result;
    auto* main = deviceManager.getCurrentAudioDevice();
    const bool online = main != nullptr && main->isPlaying() && ! mainCallbackStalled();
    const auto inputs = getActiveInputNames().size();
    const auto outputs = getActiveOutputPairNames().size();
    const auto routing = busRoutes();
    result.push_back ({ "Main device", online ? "Connected" : "Disconnected",
                        main == nullptr ? juce::String ("Choose an audio device") : main->getName() });

    const auto pairMissing = [&] (const Bus& bus)
    {
        const auto alt = monitorAltPair.load();
        const int pair = bus.monitor.load() && monitorAlt.load() && alt >= 0 ? alt : bus.outputPair.load();
        return ! online || ! juce::isPositiveAndBelow (pair, outputs);
    };
    const auto busIssue = [&] (const Bus& bus) -> juce::String
    {
        if (bus.mute.load()) return "Bus muted";
        if (bus.faderDb.load() + bus.groupDb.load() <= -60.0f) return "Bus fader down or group muted";
        const auto target = (BusTarget) bus.target.load();
        if (target == BusTarget::Off) return "Output off";
        if (target == BusTarget::Device && (! bus.sink || ! bus.sink->isHealthy())) return "Output disconnected";
        if (target == BusTarget::MainPair && pairMissing (bus))
            return "Main output unavailable";
        return {};
    };
    for (int i = 0; i < kNumStrips; ++i)
    {
        const auto& s = *strips[(size_t) i];
        if (! s.active.load() || (onlyStrip >= 0 && onlyStrip != i)) continue;
        const auto source = (SourceType) s.sourceType.load();
        const auto name = getStripName (i);
        juce::StringArray routes;
        for (int b = 0; b < kNumBuses; ++b)
        {
            const auto& bus = getBus (b);
            if (! bus.active.load()) continue;
            const bool solo = bus.monitor.load() && s.solo.load();
            if (onlyBus >= 0 && (routing.reach[b] & (1u << onlyBus)) == 0) continue;
            if (! s.busOn[b].load() && ! solo) continue;
            auto issue = busIssue (bus);
            if ((routing.reach[b] & s.protectedBuses.load()) != 0) issue = "Protected";
            else if (bus.monitor.load() && isStripMutedBySolo (i)) issue = "Excluded by solo";
            else if (! solo && s.sendDb[b].load() <= -60.0f) issue = "Send down";
            else if (((bus.monitor.load() && s.directMonitor.load()) || ! (solo ? soloPreFader.load() : s.sendPre[b].load()))
                     && s.faderDb.load() + s.groupDb.load() <= -60.0f) issue = "Fader down or group muted";
            if (onlyBus >= 0 && b != onlyBus && (issue == "Output off" || issue == "Output disconnected"
                                               || issue == "Main output unavailable")) issue.clear();
            auto route = getBusName (b);
            if (issue.isNotEmpty()) route << " (" << issue << ")";
            routes.add (route);
        }

        if (onlyBus >= 0 && routes.isEmpty()) continue;
        const auto describe = [&] (const ChannelStrip::AppInput* app)
        {
            SignalPath row { name, "Connected", {}, {}, i };
            auto* capture = app != nullptr ? app->capture() : s.getExternalSource();
            if (app != nullptr)
            {
                row.exe = app->exe;
                row.name << " / " << app->exe;
            }
            juce::StringArray details;
            if (source == SourceType::None || (source == SourceType::App && app == nullptr))
            {
                row.state = "Idle";
                details.add ("No input selected");
            }
            else if (source == SourceType::Main)
            {
                if (! juce::isPositiveAndBelow (s.inputChannel.load(), inputs)
                    || s.inputChannelRight.load() >= inputs)
                {
                    row.state = "Disconnected";
                    details.add ("Main input unavailable");
                }
            }
            else if (source != SourceType::AsioReturn)
            {
                if (capture == nullptr || ! capture->isHealthy())
                {
                    row.state = capture == nullptr ? "Disconnected" : "Recovering";
                    details.add (app != nullptr ? "Waiting for app capture" : "Waiting for device");
                }
                else if (capture->bridge.isIdle()) row.state = "Idle";
                else if (capture->bridge.getWriterBlock() == 0) row.state = "Recovering";
            }
            if (app != nullptr && (app->mute.load() || app->gainDb.load() <= -60.0f)) details.add ("App muted or turned down");
            if (s.mute.load()) details.add ("Strip muted");
            if (row.state == "Connected" && s.fx.gateOn.load() && s.fx.gateInDb.load() < s.fx.gateThresholdDb.load())
                details.add ("Below gate threshold");
            if (row.state == "Connected" && app == nullptr && s.isPreOutputSilent()) row.state = "Idle";
            if (row.state == "Idle" && details.isEmpty())
                details.add (app ? "No packets. Check app playback" : "No signal before the fader");
            details.add (routes.isEmpty() ? juce::String ("No active sends") : routes.joinIntoString (", "));
            row.detail = details.joinIntoString ("  /  ");
            result.push_back (std::move (row));
        };
        if (source == SourceType::App && ! s.getApps().empty())
        {
            for (const auto& app : s.getApps()) describe (app.get());
        }
        else describe (nullptr);
    }
    for (int b = 0; b < kNumBuses; ++b)
    {
        const auto& bus = getBus (b);
        if (! bus.active.load() || onlyStrip >= 0 || (onlyBus >= 0 && b != onlyBus)) continue;
        const auto target = (BusTarget) bus.target.load();
        const auto issue = busIssue (bus);
        const bool missing = (target == BusTarget::Device && (! bus.sink || ! bus.sink->isHealthy()))
                          || (target == BusTarget::MainPair && pairMissing (bus));
        const auto label = target == BusTarget::Device ? bus.deviceName
                         : target == BusTarget::VirtualDriver ? juce::String ("Virtual driver") : juce::String ("Main device");
        SignalPath output { "Bus / " + getBusName (b), missing ? "Disconnected" : issue.isEmpty() ? "Connected" : "Idle",
                            issue.isNotEmpty() ? issue : label };
        if (onlyBus < 0) { result.push_back (output); continue; }
        const bool hasStrips = result.size() > 1;
        result.insert (result.begin() + 1, output);
        bool hasFeed = false;
        for (int f = 0; f < kNumBuses; ++f)
            for (int d = 0; d < kNumBuses; ++d)
            {
                if (! routing.feedsBus (f, d) || ! (routing.reach[d] & (1u << b))) continue;
                hasFeed = true;
                const auto& from = getBus (f);
                const auto reason = isSoloActive() && getBus (d).monitor.load() ? "Feed paused by solo"
                                  : from.mute.load() ? "Source bus muted"
                                  : from.faderDb.load() + from.groupDb.load() <= -60.0f ? "Source fader down or group muted"
                                  : from.feedDb[(size_t) d].load() <= -60.0f ? "Feed level down" : "Post-fader bus feed enabled";
                result.push_back ({ getBusName (f) + " -> " + getBusName (d), "Bus feed", reason });
            }
        if (! hasStrips && ! hasFeed)
            result.push_back ({ "No strip sends or bus feeds", "Check sends", "Enable a send to this bus in the routing matrix." });
    }
    return result;
}

MixerEngine::SignalPath MixerEngine::recordingStorageCheck (const juce::File& folder)
{
    // A first recording may create the folder. Check its nearest existing
    // parent without creating files or starting the recorder.
    auto dir = folder;
    while (dir != juce::File() && ! dir.exists())
    {
        auto parent = dir.getParentDirectory();
        if (parent == dir) break;
        dir = parent;
    }
    if (dir == juce::File() || ! dir.isDirectory() || ! dir.hasWriteAccess())
        return { "Recording folder", "Blocked", "Choose a writable folder in Audio & Recording." };
    const auto bytes = Recorder::diskSpace (dir);
    if (bytes < 0)
        return { "Recording folder", "Review", "Could not check free space. Check the recordings drive." };
    const auto available = juce::File::descriptionOfSizeInBytes (bytes) + " free. ";
    if (bytes < Recorder::kStopFreeBytes)
        return { "Recording folder", "Blocked", available + "Recording requires at least 128 MiB." };
    if (bytes < Recorder::kWarnFreeBytes)
        return { "Recording folder", "Review", available + "Less than 1 GiB remains." };
    return { "Recording folder", "OK", available + (dir == folder ? "Folder available." : "Folder will be created on record.") };
}

std::vector<MixerEngine::SignalPath> MixerEngine::preflight (int recordWhat, bool mixdown) const
{
    std::vector<SignalPath> result;
    const auto paths = getSignalPaths();
    const bool online = paths.front().state == "Connected";
    result.push_back ({ "Main device", online ? "OK" : "Blocked",
                        online ? paths.front().detail : juce::String ("Open Audio device and choose a working output.") });
    if (mainDeviceHasSplitClocks())
        result.push_back ({ "Device clocks", "Review", "Main input and output use different devices. Consider using a Windows input strip." });
    if (isSoloActive())
        result.push_back ({ "Monitor solo", "Review", "Solo is active. Your monitor may differ from the broadcast mix." });

    const auto outputs = liveBusOutputs();
    int inputs = 0, destinations = 0;
    for (const auto& row : paths)
        if (row.strip >= 0 && (row.state == "Disconnected" || row.state == "Recovering"))
            result.push_back ({ row.name, "Review", row.exe.isEmpty() ? "Input unavailable. Check the device or input channels."
                                                                     : "Waiting for capture. Start playback in the app.", {}, row.strip });
    for (int i = 0; i < kNumStrips; ++i)
    {
        const auto& strip = *strips[(size_t) i];
        const auto source = (SourceType) strip.sourceType.load();
        if (! strip.active.load() || source == SourceType::None) continue;
        ++inputs;
        const auto name = getStripName (i);
        const bool mic = source == SourceType::Device || source == SourceType::Main;
        if (mic && (strip.mute.load() || strip.faderDb.load() + strip.groupDb.load() <= -60.0f))
            result.push_back ({ name, "Review", strip.mute.load() ? "Input muted. Check whether this mic should be live."
                                                                  : "Input fader or group is down. Check post-fader sends.", {}, i });
        const auto reach = traceRoutes (i, -1).buses;
        if (! reach)
            result.push_back ({ name, "Review", "No active path to a bus. Check sends, solo and routing protection.", {}, i });
        for (int b = 0; b < kNumBuses; ++b)
        {
            if (! (reach & (1u << b))) continue;
            if (source == SourceType::Loopback && outputs[(size_t) b].isNotEmpty()
                && strip.loopbackName.equalsIgnoreCase (outputs[(size_t) b]))
                result.push_back ({ name, "Review", "Loopback returns to its own output via " + getBusName (b) + ". Check for feedback.", {}, i });
        }
        if (source == SourceType::App)
            for (auto& app : strip.getApps())
            {
                if (const int b = appPlaybackOverlap (i, *app, outputs); b >= 0)
                    result.push_back ({ name + " / " + app->exe, "Review",
                                        "Windows and OpenMix both play to " + getBusName (b) + ". Check the app output.", {}, i });
                else if (app->isolationChanged)
                    result.push_back ({ name + " / " + app->exe, "Review",
                                        "Playing on " + app->otherOutput + ". Open Mix Windows apps to restore isolation.", {}, i });
                else if (app->routeFailed)
                    result.push_back ({ name + " / " + app->exe, "Review", "Windows app isolation failed. Check the app output.", {}, i });
            }
    }
    for (int b = 0; b < kNumBuses; ++b)
    {
        const auto& bus = getBus (b);
        const auto target = (BusTarget) bus.target.load();
        if (! bus.active.load() || target == BusTarget::Off) continue;
        ++destinations;
        if (target != BusTarget::VirtualDriver && outputs[(size_t) b].isEmpty())
            result.push_back ({ getBusName (b), "Review", "Output unavailable. Check the bus device or output pair." });
        if (bus.mute.load() || bus.faderDb.load() + bus.groupDb.load() <= -60.0f)
            result.push_back ({ getBusName (b), "Review", "Bus muted or turned down. Check this output before going live." });
    }
    if (! destinations) result.push_back ({ "Outputs", "Review", "No bus has an output assigned. Check the bus device selectors." });
    if (! inputs) result.push_back ({ "Inputs", "Review", "No strip has an input assigned. Choose a source if needed." });
    if (result.size() == 1 && online)
        result.push_back ({ "Routing", "OK", "No obvious routing issues. Confirm your intended mix in Signal paths." });
    const int tracks = (recordWhat == 0 || recordWhat == 2 ? getNumActiveBuses() : 0)
                     + (recordWhat == 1 || recordWhat == 2 ? getNumActiveStrips() : 0) + (int) mixdown;
    const bool valid = tracks > 0 && tracks <= Recorder::maxTargets;
    result.push_back ({ "Recording tracks", ! valid ? "Blocked" : online ? "OK" : "Review",
                        valid ? juce::String (tracks) + " selected" + (mixdown ? ", including mixdown." : ".")
                              : juce::String ("Check the track selection in Audio & Recording.") });
    std::stable_partition (result.begin(), result.end(), [] (const auto& row) { return row.state != "OK"; });
    return result;
}

juce::String MixerEngine::privateReport() const
{
    // Allow-list only. Even saved event labels and details may contain names.
    juce::String text;
    text << "OpenMix " << JUCE_APPLICATION_VERSION_STRING << " | Anonymous audio diagnostics\n";
    if (auto* dev = deviceManager.getCurrentAudioDevice())
        text << (dev->getTypeName().containsIgnoreCase ("ASIO") ? "ASIO" : "Windows audio")
             << " | " << dev->getCurrentSampleRate() << " Hz | " << dev->getCurrentBufferSizeSamples()
             << " frames | input/output latency in frames " << dev->getInputLatencyInSamples()
             << "/" << dev->getOutputLatencyInSamples() << " | device xruns " << deviceDropouts() << "\n";
    else text << "Main device offline\n";
    text << "Mixer CPU " << juce::String (getCpuUsagePercent(), 1) << "% | p99.9 " << callbackP999Us()
         << " us | late blocks " << (juce::int64) callbackOverruns() << "\n";
    if (memory.size)
        text << "Private memory " << memory.current() << " MiB | change " << memory.change()
             << " MiB over " << memory.size - 1 << " min\n";
    int index = 0;
    for (const auto& row : getBridgeHealthRows())
        text << (row.isInput ? "Input " : "Output ") << ++index << " | " << row.writerBlock << "/" << row.readerBlock
             << " frames | target " << juce::String (row.delayMs, 2) << " ms | fill " << juce::String (row.fillMs, 2)
             << " ms | " << juce::String (row.ratioPpm, 1) << " ppm | underruns " << row.underruns
             << " overruns " << row.overruns << "\n";
    const auto now = juce::Time::currentTimeMillis();
    constexpr const char* types[] { "other", "device xruns", "underruns", "overruns", "memory growth (MiB)", "packet breaks" };
    for (const auto& e : events)
    {
        const int kind = juce::isPositiveAndBelow (e.kind, (int) std::size (types)) ? e.kind : 0;
        text << (now - e.timestamp) / 1000 << " s ago | " << types[kind];
        if (kind) text << " " << e.count;
        if (e.coincident) text << " | multiple links within 50 ms";
        text << "\n";
    }
    return text;
}

juce::String MixerEngine::diagnostics() const
{
    juce::String text;
    text << "OpenMix audio health  " << juce::Time::getCurrentTime().toISO8601 (true) << "\n";
    if (auto* dev = deviceManager.getCurrentAudioDevice())
        text << dev->getTypeName() << "  " << dev->getCurrentSampleRate() << " Hz  "
             << dev->getCurrentBufferSizeSamples() << " frames  device xruns "
             << (deviceDropouts() < 0 ? juce::String ("unavailable") : juce::String (deviceDropouts())) << "\n";
    text << "CPU " << juce::String (getCpuUsagePercent(), 1) << "%  p99.9 " << callbackP999Us()
         << " us  late blocks " << (juce::int64) callbackOverruns() << "\n";
    for (const auto& path : getSignalPaths())
        text << path.name << " | " << path.state << " | " << path.detail << "\n";
    for (const auto& r : getBridgeHealthRows())
        text << r.name << " | underruns " << r.underruns << " overruns " << r.overruns << " | "
             << r.writerBlock << "/" << r.readerBlock << " frames | " << juce::String (r.delayMs, 2)
             << " ms | " << juce::String (r.ratioPpm, 1) << " ppm\n";
    for (const auto& event : events)
        text << event.time << " | " << event.source << " | " << (event.coincident ? "Multiple links within 50 ms | " : "") << event.details << "\n";
    return text;
}

bool MixerEngine::mainDeviceHasSplitClocks() const
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr || device->getTypeName().containsIgnoreCase ("ASIO"))
        return false;

    const auto setup = deviceManager.getAudioDeviceSetup();
    return setup.inputDeviceName.isNotEmpty() && setup.outputDeviceName.isNotEmpty()
        && setup.inputDeviceName != setup.outputDeviceName
        && ! device->getActiveInputChannels().isZero();
}

//==============================================================================
// Audio

void MixerEngine::prepareOffline (double sr, int maxBlockSize)
{
    currentSampleRate.store (sr > 0.0 ? sr : 48000.0);
    maxBlock = juce::jmax (32, maxBlockSize);
    maxBlockSizeAtomic.store (maxBlock, std::memory_order_relaxed);
    audioDeviceAboutToStart (nullptr);
}

void MixerEngine::processOfflineBlock (const float* const* inputs, int numInputs,
                                       float* const* outputs, int numOutputs, int numSamples,
                                       OfflineTiming* timing, bool referenceDispatch)
{
    if (timing != nullptr)
        *timing = {};
    const juce::ScopedValueSetter<OfflineTiming*> collect (workerPool->timing, timing);
    const juce::ScopedValueSetter<bool> policy (workerPool->referenceDispatch, referenceDispatch);
    const juce::AudioIODeviceCallbackContext ctx {};
    audioDeviceIOCallbackWithContext (inputs, numInputs, outputs, numOutputs, numSamples, ctx);
}

int MixerEngine::deviceDropouts() const noexcept
{
    const auto* device = deviceManager.getCurrentAudioDevice();
    const int raw = device ? device->getXRunCount() : -1;
    if (firstBlockDevice.load (std::memory_order_acquire)) return raw < 0 ? -1 : 0;
    const auto baseline = initialXruns.load();
    return raw < baseline ? raw : raw - baseline;
}

void MixerEngine::setBridgeRunning (bool start)
{
    for (auto& strip : strips) strip->setBridgeRunning (start);
    for (auto& bus : buses)
    {
        const juce::ScopedLock lock (bus.sinkLock);
        if (! bus.sink) continue;
        if (start) bus.sink->bridge.deviceStarting();
        else bus.sink->bridge.deviceStopped();
    }
}

void MixerEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    const double sr = device != nullptr ? device->getCurrentSampleRate() : currentSampleRate.load();
    currentSampleRate.store (sr);
    maxBlock = juce::jmax (32, device != nullptr ? device->getCurrentBufferSizeSamples() : maxBlock);
    maxBlockSizeAtomic.store (maxBlock, std::memory_order_relaxed);
    driverBridge.open (sr, maxBlock);
    const bool exclusive = device != nullptr && device->getTypeName() == "Windows Audio (Exclusive Mode)";
    exclusiveStartup.start (sr, maxBlock, exclusive ? device->getDefaultBufferSize() : 0,
                            juce::Time::getMillisecondCounter());
    cpuMeter.reset();
    workerPool->underLoad = false;
    intervalPeakPct.store (0.0f);
    cpuUsagePercent.store (0.0f);
    worstMicros.store (0);
    overBudget.store (0);
    callbackTimes.reset();
    audioGeneration.fetch_add (1);

    for (auto& buf : stripBuffers)  buf.setSize (2, maxBlock);
    for (auto& buf : preBuffers)    buf.setSize (2, maxBlock);
    for (auto& buf : directBuffers) buf.setSize (2, maxBlock);
    for (auto& buf : asioReturns) buf.setSize (2, maxBlock);
    for (auto& buf : sourceBuffers) buf.setSize (2, maxBlock);
    soundBuffer.setSize (2, maxBlock);
    soundScratchBuffer.setSize (2, maxBlock);
    mixRecordBuffer.setSize (2, maxBlock);
    soundboard.prepare (sr);
    mediaPlayer.prepare (sr);
    mediaDuckEnv = 1.0f;
    mediaDuckHoldSec = 0.0f;
    replay.prepareAfterRestart (sr);
    for (auto& dg : soundboardDuckGain)
    {
        dg.reset (sr, 0.03);
        dg.setCurrentAndTargetValue (1.0f);
    }
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& g = soundSend[(size_t) b];
        g.reset (sr, 0.02);
        const bool on = buses[(size_t) b].active.load (std::memory_order_relaxed) && soundboard.busOn[b].load (std::memory_order_relaxed);
        g.setCurrentAndTargetValue (on ? 1.0f : 0.0f);

        auto& mg = mediaSend[(size_t) b];
        mg.reset (sr, 0.02);
        const bool mOn = buses[(size_t) b].active.load (std::memory_order_relaxed)
                      && mediaPlayer.busOn[b].load (std::memory_order_relaxed)
                      && (! mediaPlayer.dmcaSafe.load (std::memory_order_relaxed) || ! isVirtualBus (b));
        mg.setCurrentAndTargetValue (mOn ? 1.0f : 0.0f);
    }
    talkBuffer.setSize (2, maxBlock);
    automixer.reset();
    busBuffer.setSize (kNumBuses * 2, maxBlock);
    monitorMix.setSize (kNumBuses * 2, maxBlock);
    hadMonitorAudio.fill (false);
    for (auto& buf : busDryBuffers) buf.setSize (2, maxBlock);

    for (int b = 0; b < kNumBuses; ++b)
    {
        busGain[(size_t) b].reset (sr, 0.02);
        busGain[(size_t) b].setCurrentAndTargetValue (dbToGain (buses[(size_t) b].faderDb.load()));
        busPanLSm[(size_t) b].reset (sr, 0.05);
        busPanRSm[(size_t) b].reset (sr, 0.05);
        busPanLSm[(size_t) b].setCurrentAndTargetValue (juce::jlimit (-1.0f, 1.0f, buses[(size_t) b].panL.load()));
        busPanRSm[(size_t) b].setCurrentAndTargetValue (juce::jlimit (-1.0f, 1.0f, buses[(size_t) b].panR.load()));
        if (buses[(size_t) b].alignDelayMs.load() > 0.0f)
        {
            const int cap = juce::jmax (1, (int) std::ceil (sr * (Bus::maxAlignDelayMs * 0.001)) + maxBlock);
            if (busAlignLine[(size_t) b] == nullptr)
                busAlignLine[(size_t) b] = std::make_unique<DelayLine>();
            busAlignLine[(size_t) b]->prepare (cap);
        }
        busLimiter[(size_t) b].prepare (sr);
        busNorm[(size_t) b].prepare (sr);
        busRmsL[(size_t) b].prepare (sr);
        busRmsR[(size_t) b].prepare (sr);
        busEq[(size_t) b].prepare (sr);
        busComp[(size_t) b].prepare (sr);
        for (auto* mix : { &busEqMix[(size_t) b], &busCompMix[(size_t) b] })
            mix->reset (sr, 0.02);
        busEqMix[(size_t) b].setCurrentAndTargetValue (buses[(size_t) b].fx.eqOn.load() ? 1.0f : 0.0f);
        busTp[(size_t) b].prepare (sr);
        for (auto* v : { &busTpMix[(size_t) b], &monitorDimGain[(size_t) b], &monitorMonoMix[(size_t) b], &talkGain[(size_t) b] })
            v->reset (sr, 0.02);
        busTpMix[(size_t) b].setCurrentAndTargetValue (buses[(size_t) b].tpLimitOn.load() ? 1.0f : 0.0f);
        monitorDimGain[(size_t) b].setCurrentAndTargetValue (1.0f);
        monitorMonoMix[(size_t) b].setCurrentAndTargetValue (0.0f);
        talkGain[(size_t) b].setCurrentAndTargetValue (0.0f);
        busCompMix[(size_t) b].setCurrentAndTargetValue (buses[(size_t) b].fx.compOn.load() ? 1.0f : 0.0f);
        buses[(size_t) b].inserts.prepare (sr, maxBlock);
        busPad[(size_t) b].prepare (sr, maxBlock);
        busEqWasOn[(size_t) b] = false;
        busSilentSamples[(size_t) b] = 0;
        busOutSilent[(size_t) b] = false;
        for (auto& g : feedGain[(size_t) b])
        {
            g.reset (sr, 0.02);
            g.setCurrentAndTargetValue (0.0f);
        }
    }

    for (int s = 0; s < kNumStrips; ++s)
    {
        strips[(size_t) s]->prepare (sr, maxBlock);
        duckScHpf[(size_t) s].reset();
        duckScLpf[(size_t) s].reset();
        lastDuckScHpf[(size_t) s] = -1.0f;
        lastDuckScLpf[(size_t) s] = -1.0f;
        for (int b = 0; b < kNumBuses; ++b)
        {
            auto& g = sendGain[(size_t) s][(size_t) b];
            g.reset (sr, 0.02);
            g.setCurrentAndTargetValue (0.0f);   // sends fade in on start
            auto& sp = sendPanSm[(size_t) s][(size_t) b];
            sp.reset (sr, 0.03);
            sp.setCurrentAndTargetValue (juce::jlimit (-1.0f, 1.0f, strips[(size_t) s]->sendPan[b].load()));
        }
    }
    firstBlockDevice.store (device, std::memory_order_release);
    initialXruns.store (0);
    if (device) setBridgeRunning (true);
    mainCallback.beat();
}

void MixerEngine::audioDeviceStopped()
{
    firstBlockDevice.store (nullptr, std::memory_order_release);
    setBridgeRunning (false);
    for (auto& s : strips)
        s->release();
    for (auto& b : buses)
        b.inserts.release();
}

void MixerEngine::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                                    float* const* outputs, int numOutputs,
                                                    int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    const auto cpuStart = std::chrono::steady_clock::now();
    // WASAPI may mark its very first input packet as discontinuous. Only
    // establish the baseline once, with no timed grace period after startup.
    if (auto* device = firstBlockDevice.load (std::memory_order_acquire))
    {
        initialXruns.store (juce::jmax (0, device->getXRunCount()));
        firstBlockDevice.store (nullptr, std::memory_order_release);
    }
    mainCallback.beat();
    if (exclusiveStartup.watching())
        exclusiveStartup.observe (numSamples, mainCallback.lastBeatMs.load (std::memory_order_relaxed));
    juce::ScopedNoDenormals noDenormals;

    for (int ch = 0; ch < numOutputs; ++ch)
        if (outputs[ch] != nullptr)
            juce::FloatVectorOperations::clear (outputs[ch], numSamples);

    driverBridge.beginAudioBlock (currentSampleRate.load (std::memory_order_relaxed), numSamples);

    // Some drivers deliver more samples than announced; process in chunks.
    for (int offset = 0; offset < numSamples; offset += maxBlock)
        processChunk (inputs, numInputs, outputs, numOutputs, offset, juce::jmin (maxBlock, numSamples - offset));

    const double cpuSeconds = std::chrono::duration<double> (
        std::chrono::steady_clock::now() - cpuStart).count();
    const double budget = numSamples / currentSampleRate.load();
    cpuMeter.addSample (cpuSeconds, budget);
    // One writer. The UI consumes the peak once per second, without an audio-thread lock.
    const float pct = budget > 0 ? (float) (100.0 * cpuSeconds / budget) : 0.0f;
    if (pct > intervalPeakPct.load (std::memory_order_relaxed))
        intervalPeakPct.store (pct, std::memory_order_relaxed);
    const auto us = (int) (cpuSeconds * 1.0e6);
    if (cpuSeconds > budget) overBudget.fetch_add (1, std::memory_order_relaxed);
    if (us > worstMicros.load (std::memory_order_relaxed)) worstMicros.store (us, std::memory_order_relaxed);
    callbackTimes.add (us);
    cpuUsagePercent.store (cpuMeter.getPercent(), std::memory_order_relaxed);
}

void MixerEngine::processStripTask (int s, const float* const* inputs, int numInputs, int offset, int n, int talkStrip, double sr) noexcept
{
    auto& strip = *strips[(size_t) s];
    const float* inL = nullptr;
    const float* inR = nullptr;

    switch ((SourceType) strip.sourceType.load())
    {
        case SourceType::AsioReturn:
        {
            const int pair = strip.inputChannel.load();
            if (juce::isPositiveAndBelow (pair, (int) asioReturns.size()))
            {
                auto& audio = asioReturns[(size_t) pair];
                inL = audio.getReadPointer (0);
                inR = audio.getReadPointer (1);
            }
            break;
        }
        case SourceType::Main:
        {
            const int in = strip.inputChannel.load();
            const int inRight = strip.inputChannelRight.load();
            if (in >= 0 && in < numInputs && inputs[in] != nullptr)
            {
                inL = inR = inputs[in] + offset;
                if (inRight >= 0 && inRight < numInputs && inputs[inRight] != nullptr)
                    inR = inputs[inRight] + offset;   // stereo pair
            }
            break;
        }

        case SourceType::Device:
        case SourceType::App:
        case SourceType::Loopback:
        case SourceType::Desktop:
        {
            auto& srcBuf = sourceBuffers[(size_t) s];
            auto* l = srcBuf.getWritePointer (0);
            auto* r = srcBuf.getWritePointer (1);
            // A one-channel mic is processed once, not as two identical channels.
            if (bool mono = false; strip.pullExternal (l, r, n, sr, mono))
            {
                inL = l;
                inR = mono ? l : r;
            }
            break;
        }

        case SourceType::None:
            break;
    }

    const bool talker = s == talkStrip;
    strip.process (inL, inR, stripBuffers[(size_t) s], preBuffers[(size_t) s], n, talker ? &talkBuffer : nullptr,
                   directThisBlock[(size_t) s] ? &directBuffers[(size_t) s] : nullptr);
}

void MixerEngine::processBusTask (int b, int n) noexcept
{
    auto& bus = buses[(size_t) b];
    auto* L = busBuffer.getWritePointer (b * 2);
    auto* R = busBuffer.getWritePointer (b * 2 + 1);
    auto& dry = busDryBuffers[(size_t) b];

    // Quiescent silent-bus fast-path: when a bus has received zero input for > 2.5 s (tails
    // fully decayed), has no VST3 inserts, and isn't gliding VoicePad, advance smoothers cleanly
    // and skip redundant EQ/Comp/VoicePad/Loudness/TruePeak/SafetyLimiter passes.
    const double sr = currentSampleRate.load (std::memory_order_relaxed);
    const int silentHold = juce::jmax (4096, (int) (sr * 2.5));
    const float inPeak = juce::jmax (busBuffer.getMagnitude (b * 2, 0, n), busBuffer.getMagnitude (b * 2 + 1, 0, n));
    if (inPeak <= 1.0e-7f)
        busSilentSamples[(size_t) b] = juce::jmin (silentHold + 1, busSilentSamples[(size_t) b] + n);
    else
        busSilentSamples[(size_t) b] = 0;

    if (! hasMonitorAudio[(size_t) b] && busSilentSamples[(size_t) b] > silentHold
        && bus.inserts.getNumPlugins() == 0
        && ! bus.pad.gliding.load (std::memory_order_relaxed)
        && bus.alignDelayMs.load (std::memory_order_relaxed) <= 0.0f)
    {
        busPanLSm[(size_t) b].setTargetValue (juce::jlimit (-1.0f, 1.0f, bus.panL.load (std::memory_order_relaxed)));
        busPanLSm[(size_t) b].skip (n);
        busPanRSm[(size_t) b].setTargetValue (juce::jlimit (-1.0f, 1.0f, bus.panR.load (std::memory_order_relaxed)));
        busPanRSm[(size_t) b].skip (n);
        busEqMix[(size_t) b].setTargetValue (bus.fx.eqOn.load (std::memory_order_relaxed) ? 1.0f : 0.0f);
        busEqMix[(size_t) b].skip (n);
        busCompMix[(size_t) b].setTargetValue (bus.fx.compOn.load (std::memory_order_relaxed) ? 1.0f : 0.0f);
        busCompMix[(size_t) b].skip (n);
        busTpMix[(size_t) b].setTargetValue (bus.tpLimitOn.load (std::memory_order_relaxed) ? 1.0f : 0.0f);
        busTpMix[(size_t) b].skip (n);
        const int busGrp = bus.linkGroup.load (std::memory_order_relaxed);
        const bool busGrpMute = busGrp > 0 && busGrp <= ChannelStrip::numLinkGroups
                                && busGroupMute[(size_t) busGrp].load (std::memory_order_relaxed);
        busGain[(size_t) b].setTargetValue ((bus.mute.load (std::memory_order_relaxed) || busGrpMute) ? 0.0f
                                            : dbToGain (bus.faderDb.load (std::memory_order_relaxed)
                                                        + bus.groupDb.load (std::memory_order_relaxed)));
        busGain[(size_t) b].skip (n);
        const bool isMonitor = bus.monitor.load (std::memory_order_relaxed);
        monitorDimGain[(size_t) b].setTargetValue (isMonitor && monitorDim.load (std::memory_order_relaxed) ? dbToGain (monitorDimDb.load (std::memory_order_relaxed)) : 1.0f);
        monitorDimGain[(size_t) b].skip (n);
        monitorMonoMix[(size_t) b].setTargetValue (isMonitor && monitorMono.load (std::memory_order_relaxed) ? 1.0f : 0.0f);
        monitorMonoMix[(size_t) b].skip (n);
        if (! bus.normOn.load (std::memory_order_relaxed) && std::abs (busNorm[(size_t) b].currentGain() - 1.0f) > 1.0e-5f)
            bus.normGain.store (busNorm[(size_t) b].process (L, R, n, bus.normTargetLufs.load (std::memory_order_relaxed), false), std::memory_order_relaxed);

        busBuffer.clear (b * 2, 0, n);
        busBuffer.clear (b * 2 + 1, 0, n);
        bus.fx.pushEqPreRta (L, R, n);
        bus.fx.pushEqRta (L, R, n);
        bus.rmsL.store (busRmsL[(size_t) b].push (nullptr, n), std::memory_order_relaxed);
        bus.rmsR.store (busRmsR[(size_t) b].push (nullptr, n), std::memory_order_relaxed);

        const auto scope = bus.analysisFifo.write (n);
        if (scope.blockSize1 > 0)
        {
            bus.analysisBuffer.clear (0, scope.startIndex1, scope.blockSize1);
            bus.analysisBuffer.clear (1, scope.startIndex1, scope.blockSize1);
        }
        if (scope.blockSize2 > 0)
        {
            bus.analysisBuffer.clear (0, scope.startIndex2, scope.blockSize2);
            bus.analysisBuffer.clear (1, scope.startIndex2, scope.blockSize2);
        }
        busOutSilent[(size_t) b] = true;
        return;
    }

    // Bus processing (before the fader, so the fader stays a plain level control).
    // Switching EQ or compressor on/off crossfades with the dry signal over ~20 ms.
    auto runFaded = [&] (juce::SmoothedValue<float>& mix, bool on, auto&& process)
    {
        mix.setTargetValue (on ? 1.0f : 0.0f);
        if (! mix.isSmoothing())
        {
            if (on)
                process();
            return;
        }
        dry.copyFrom (0, 0, L, n);
        dry.copyFrom (1, 0, R, n);
        const float start = mix.getCurrentValue();
        mix.skip (n);
        const float end = mix.getCurrentValue();
        process();
        for (int ch = 0; ch < 2; ++ch)
        {
            busBuffer.applyGainRamp (b * 2 + ch, 0, n, start, end);
            busBuffer.addFromWithRamp (b * 2 + ch, 0, dry.getReadPointer (ch), n, 1.0f - start, 1.0f - end);
        }
    };

    auto& eq = busEq[(size_t) b];
    bus.fx.pushEqPreRta (L, R, n);
    const bool eqOn = bus.fx.eqOn.load (std::memory_order_relaxed);
    if (eqOn && busEqMix[(size_t) b].getCurrentValue() == 0.0f)
        eq.reset();   // starting from off: no stale filter state
    runFaded (busEqMix[(size_t) b], eqOn, [&]
    {
        bus.fx.syncToEq (eq);
        eq.process (L, R, n);
        bus.fx.publishEqTelemetry (eq);
    });
    if (eqOn)
        busEqWasOn[(size_t) b] = true;
    else if (busEqWasOn[(size_t) b])
    {
        for (size_t k = 0; k < (size_t) omx::kEqBands; ++k)
            bus.fx.eqDynAppliedDb[k].store (0.0f, std::memory_order_relaxed);
        busEqWasOn[(size_t) b] = false;
    }
    bus.fx.pushEqRta (L, R, n);

    auto& comp = busComp[(size_t) b];
    if (bus.fx.compOn.load() && busCompMix[(size_t) b].getCurrentValue() == 0.0f)
        comp.reset();
    runFaded (busCompMix[(size_t) b], bus.fx.compOn.load(), [&]
    {
        bus.fx.syncToComp (comp);
        const float gr = comp.process (L, R, n);
        bus.fx.publishCompTelemetry (comp);
        if (gr < bus.fx.compGain.load (std::memory_order_relaxed))
            bus.fx.compGain.store (gr, std::memory_order_relaxed);
    });
    int busLatency = 0;
    bus.inserts.process (L, R, n, busLatency);
    {
        float* chans[2] { L, R };
        juce::AudioBuffer<float> busPair (chans, 2, n);
        const bool useDualPan = bus.panMode.load (std::memory_order_relaxed) == ChannelStrip::PanDual;
        if (bus.padEnabled.load (std::memory_order_relaxed))
        {
            if (! bus.padWasEnabled)
                busPad[(size_t) b].reset();   // start clean when switched back on
            busPad[(size_t) b].process (busPair, n, ! useDualPan);
        }
        else if (! useDualPan)
        {
            if (bus.padWasEnabled)
                busPad[(size_t) b].reset();
            busPad[(size_t) b].processPan (busPair, n, false, true);
        }
        bus.padWasEnabled = bus.padEnabled.load (std::memory_order_relaxed);

        busPanLSm[(size_t) b].setTargetValue (juce::jlimit (-1.0f, 1.0f, bus.panL.load (std::memory_order_relaxed)));
        busPanRSm[(size_t) b].setTargetValue (juce::jlimit (-1.0f, 1.0f, bus.panR.load (std::memory_order_relaxed)));
        if (useDualPan && (busPanLSm[(size_t) b].getCurrentValue() > -0.9999f
                           || busPanRSm[(size_t) b].getCurrentValue() < 0.9999f
                           || busPanLSm[(size_t) b].isSmoothing() || busPanRSm[(size_t) b].isSmoothing()))
        {
            const int law = juce::jlimit ((int) ChannelStrip::PanLaw3dB, (int) ChannelStrip::PanLaw6dB,
                                          bus.panLaw.load (std::memory_order_relaxed));
            const bool steady = ! busPanLSm[(size_t) b].isSmoothing() && ! busPanRSm[(size_t) b].isSmoothing();
            float gLL = 1.0f, gLR = 0.0f, gRL = 0.0f, gRR = 1.0f;
            if (steady)
            {
                omx::panLawGains (busPanLSm[(size_t) b].getCurrentValue(), law, gLL, gLR);
                omx::panLawGains (busPanRSm[(size_t) b].getCurrentValue(), law, gRL, gRR);
                busPanLSm[(size_t) b].skip (n);
                busPanRSm[(size_t) b].skip (n);
            }
            for (int i = 0; i < n; ++i)
            {
                if (! steady)
                {
                    omx::panLawGains (busPanLSm[(size_t) b].getNextValue(), law, gLL, gLR);
                    omx::panLawGains (busPanRSm[(size_t) b].getNextValue(), law, gRL, gRR);
                }
                const float l = L[i], r = R[i];
                L[i] = l * gLL + r * gRL;
                R[i] = l * gLR + r * gRR;
            }
        }
        else
        {
            busPanLSm[(size_t) b].skip (n);
            busPanRSm[(size_t) b].skip (n);
        }
    }

    // Loudness normalisation, before the fader so the fader still trims the result.
    {
        auto& norm = busNorm[(size_t) b];
        const float normStart = norm.currentGain();
        const float normEnd = norm.process (L, R, n, bus.normTargetLufs.load(), bus.normOn.load());
        bus.normGain.store (normEnd);
        if (normStart != 1.0f || normEnd != 1.0f)
        {
            busBuffer.applyGainRamp (b * 2,     0, n, normStart, normEnd);
            busBuffer.applyGainRamp (b * 2 + 1, 0, n, normStart, normEnd);
        }
    }

    auto finish = [&] (juce::AudioBuffer<float>& buffer, auto& g, auto& dim, auto& mono,
                       auto& tpMix, auto& tp, auto& limiter) noexcept
    {
        auto* left = buffer.getWritePointer (b * 2);
        auto* right = buffer.getWritePointer (b * 2 + 1);
        const int busGrp = bus.linkGroup.load (std::memory_order_relaxed);
        const bool busGrpMute = busGrp > 0 && busGrp <= ChannelStrip::numLinkGroups
                                && busGroupMute[(size_t) busGrp].load (std::memory_order_relaxed);
        g.setTargetValue ((bus.mute.load (std::memory_order_relaxed) || busGrpMute) ? 0.0f
                          : dbToGain (bus.faderDb.load (std::memory_order_relaxed)
                                      + bus.groupDb.load (std::memory_order_relaxed)));
        if (g.isSmoothing())
        {
            const float start = g.getCurrentValue();
            g.skip (n);
            const float end = g.getCurrentValue();
            buffer.applyGainRamp (b * 2,     0, n, start, end);
            buffer.applyGainRamp (b * 2 + 1, 0, n, start, end);
        }
        else if (const float fg = g.getCurrentValue(); fg == 0.0f)
        {
            buffer.clear (b * 2, 0, n);
            buffer.clear (b * 2 + 1, 0, n);
        }
        else if (fg != 1.0f)
        {
            juce::FloatVectorOperations::multiply (left, fg, n);
            juce::FloatVectorOperations::multiply (right, fg, n);
        }

        // Monitor section: dim and mono check, on the monitor bus only.
        {
            const bool isMonitor = bus.monitor.load();
            dim.setTargetValue (isMonitor && monitorDim.load() ? dbToGain (monitorDimDb.load()) : 1.0f);
            if (dim.isSmoothing() || dim.getTargetValue() != 1.0f)
            {
                const float d0 = dim.getCurrentValue();
                dim.skip (n);
                buffer.applyGainRamp (b * 2,     0, n, d0, dim.getCurrentValue());
                buffer.applyGainRamp (b * 2 + 1, 0, n, d0, dim.getCurrentValue());
            }
            mono.setTargetValue (isMonitor && monitorMono.load() ? 1.0f : 0.0f);
            if (mono.isSmoothing() || mono.getTargetValue() != 0.0f)
                for (int i = 0; i < n; ++i)
                {
                    const float m = mono.getNextValue(), mid = 0.5f * (left[i] + right[i]);
                    left[i] += m * (mid - left[i]);
                    right[i] += m * (mid - right[i]);
                }
        }

        // True-peak limiter (a short lookahead, so switching it crossfades like the EQ).
        const bool tpOn = bus.tpLimitOn.load();
        tpMix.setTargetValue (tpOn ? 1.0f : 0.0f);
        if (tpOn || tpMix.isSmoothing())
        {
            const bool fading = tpMix.isSmoothing();
            const auto start = tpMix.getCurrentValue();
            if (tpOn && start == 0.0f) tp.reset();
            if (fading)
            {
                dry.copyFrom (0, 0, left, n);
                dry.copyFrom (1, 0, right, n);
            }
            const float gr = tp.process (left, right, n, juce::Decibels::decibelsToGain (juce::jlimit (-24.0f, 0.0f, bus.tpCeilingDb.load())));
            if (gr < bus.limiterGain.load()) bus.limiterGain.store (gr);
            if (fading)
            {
                const auto end = tpMix.skip (n);
                for (int ch = 0; ch < 2; ++ch)
                {
                    buffer.applyGainRamp (b * 2 + ch, 0, n, start, end);
                    buffer.addFromWithRamp (b * 2 + ch, 0, dry.getReadPointer (ch), n, 1.0f - start, 1.0f - end);
                }
            }
        }

        // Guard against any non-finite samples from bus EQ / comp / inserts / norm before the limiter.
        if (AudioSafety::containsNonFinite (left, n) || AudioSafety::containsNonFinite (right, n))
        {
            buffer.clear (b * 2, 0, n);
            buffer.clear (b * 2 + 1, 0, n);
            busEq[(size_t) b].reset();
            busComp[(size_t) b].reset();
            busPad[(size_t) b].reset();
            busNorm[(size_t) b].reset();
        }

        // Safety limiter: nothing leaves a bus above -0.3 dBFS.
        const float lim = limiter.process (left, right, n);
        if (lim < bus.limiterGain.load())
            bus.limiterGain.store (lim);
    };

    const auto idx = (size_t) b;
    if (hasMonitorAudio[idx])
    {
        // Keep lookahead and limiter history separate even when feeds change mid-block.
        if (! hadMonitorAudio[idx])
        {
            monitorTp[idx] = busTp[idx];
            monitorLimiter[idx] = busLimiter[idx];
        }
        monitorMix.addFrom (b * 2, 0, L, n);
        monitorMix.addFrom (b * 2 + 1, 0, R, n);
        auto gain = busGain[idx], dim = monitorDimGain[idx], mono = monitorMonoMix[idx], fade = busTpMix[idx];
        finish (monitorMix, gain, dim, mono, fade, monitorTp[idx], monitorLimiter[idx]);
    }
    hadMonitorAudio[idx] = hasMonitorAudio[idx];
    finish (busBuffer, busGain[idx], monitorDimGain[idx], monitorMonoMix[idx], busTpMix[idx], busTp[idx], busLimiter[idx]);
    auto& audible = hasMonitorAudio[idx] ? monitorMix : busBuffer;
    L = audible.getWritePointer (b * 2);
    R = audible.getWritePointer (b * 2 + 1);

    // Optional per-bus output alignment delay (lazy-allocated when alignDelayMs > 0).
    if (const float delayMs = bus.alignDelayMs.load (std::memory_order_relaxed); delayMs > 0.0f)
    {
        if (auto* line = busAlignLine[idx].get())
        {
            const int delaySamp = (int) std::lround (juce::jlimit (0.0f, Bus::maxAlignDelayMs, delayMs) * 0.001 * sr);
            line->process (L, R, n, delaySamp);
        }
    }

    // RMS meters (sustained level, post-fader).
    bus.rmsL.store (busRmsL[(size_t) b].push (L, n));
    bus.rmsR.store (busRmsR[(size_t) b].push (R, n));

    const float pl = audible.getMagnitude (b * 2, 0, n);
    const float pr = audible.getMagnitude (b * 2 + 1, 0, n);
    if (pl > bus.peakL.load (std::memory_order_relaxed)) bus.peakL.store (pl, std::memory_order_relaxed);
    if (pr > bus.peakR.load (std::memory_order_relaxed)) bus.peakR.store (pr, std::memory_order_relaxed);
    busOutSilent[(size_t) b] = (pl == 0.0f && pr == 0.0f);

    // Analysis tap for the UI.
    {
        const auto scope = bus.analysisFifo.write (n);
        if (scope.blockSize1 > 0)
        {
            bus.analysisBuffer.copyFrom (0, scope.startIndex1, L, scope.blockSize1);
            bus.analysisBuffer.copyFrom (1, scope.startIndex1, R, scope.blockSize1);
        }
        if (scope.blockSize2 > 0)
        {
            bus.analysisBuffer.copyFrom (0, scope.startIndex2, L + scope.blockSize1, scope.blockSize2);
            bus.analysisBuffer.copyFrom (1, scope.startIndex2, R + scope.blockSize1, scope.blockSize2);
        }
    }
}

void MixerEngine::processChunk (const float* const* inputs, int numInputs,
                                float* const* outputs, int numOutputs, int offset, int n) noexcept
{
    hasMonitorAudio.fill (false);
    auto privateMix = [this, n] (int b) -> juce::AudioBuffer<float>&
    {
        if (! hasMonitorAudio[(size_t) b])
        {
            monitorMix.clear (2 * b, 0, n);
            monitorMix.clear (2 * b + 1, 0, n);
            hasMonitorAudio[(size_t) b] = true;
        }
        return monitorMix;
    };
    const double sr = currentSampleRate.load (std::memory_order_relaxed);
    for (int b = 0; b < kNumBuses; ++b)
        if (buses[(size_t) b].active.load (std::memory_order_relaxed))
        {
            busBuffer.clear (b * 2, 0, n);
            busBuffer.clear (b * 2 + 1, 0, n);
        }

    const int talkStrip = talkbackStrip.load();
    const bool talking = talkbackOn.load() && juce::isPositiveAndBelow (talkStrip, kNumStrips);

    // Plugin delay compensation: independent strips (Mic, Game, Browser, Music) keep zero extra
    // delay so enabling a lookahead processor (e.g. 20 ms RNNoise / 33-60 ms DeepFilterNet) on one
    // strip never delays or glitches other strips. Strips explicitly paired in the same Link Group
    // (linkGroup > 0) that reach a common active bus stay sample-aligned.
    // A scene edit mid-block must never enable a feed that was not checked at the strip.
    // Use one snapshot for protection, delay compensation and bus mixing.
    const auto routes = busRoutes();
    unsigned denied[kNumStrips] {};
    unsigned protectedDestinations = 0;
    bool anySolo = false;
    {
        uint8_t stripMask[kNumStrips] {};
        int stripLat[kNumStrips] {};
        int stripGrp[kNumStrips] {};
        for (int s = 0; s < kNumStrips; ++s)
        {
            const auto& st = *strips[(size_t) s];
            denied[s] = st.protectedBuses.load (std::memory_order_relaxed);
            protectedDestinations |= denied[s];
            stripLat[s] = st.latencySamples.load (std::memory_order_relaxed);
            if (! st.active.load (std::memory_order_relaxed))
                continue;
            anySolo = anySolo || st.solo.load (std::memory_order_relaxed);
            stripGrp[s] = st.linkGroup.load (std::memory_order_relaxed);
            uint8_t m = 0;
            for (int b = 0; b < kNumBuses; ++b)
                if (routes.reach[b] != 0 && (routes.reach[b] & denied[s]) == 0
                    && (st.busOn[b].load (std::memory_order_relaxed)
                        || (talking && s == talkStrip && talkbackBus[(size_t) b].load (std::memory_order_relaxed))))
                    m |= (uint8_t) routes.reach[b];
            stripMask[s] = m;
        }

        for (int s = 0; s < kNumStrips; ++s)
        {
            auto& mic = *strips[(size_t) s];
            const int speaker = mic.echoBus.load (std::memory_order_relaxed);
            if (juce::isPositiveAndBelow (speaker, kNumBuses))
            {
                const auto source = (SourceType) mic.sourceType.load (std::memory_order_relaxed);
                const auto target = (BusTarget) buses[(size_t) speaker].target.load (std::memory_order_relaxed);
                // Do not train on a direct or indirect copy of the microphone.
                bool loop = (stripMask[s] & (1u << speaker)) != 0;
                if (mic.solo.load (std::memory_order_relaxed))
                    for (int b = 0; b < kNumBuses; ++b)
                        if (buses[(size_t) b].monitor.load (std::memory_order_relaxed)
                            && (routes.reach[b] & denied[s]) == 0 && (routes.reach[b] & (1u << speaker)) != 0)
                            loop = true;
                if (! mic.active.load() || (source != SourceType::Main && source != SourceType::Device))
                    mic.selectEchoBus (ChannelStrip::NoMic);
                else if (isVirtualBus (speaker) || routes.reach[speaker] == 0
                         || (target != BusTarget::MainPair && target != BusTarget::Device))
                    mic.selectEchoBus (ChannelStrip::NoSpeaker);
                else
                    mic.selectEchoBus (loop ? (int) ChannelStrip::SelfRoute : speaker);
            }
            else if (mic.activeEchoBus >= 0)
                mic.selectEchoBus (ChannelStrip::Waiting);

            int groupMaxLat = stripLat[s];
            const int grp = stripGrp[s];
            if (grp > 0 && stripMask[s] != 0)
            {
                uint8_t comp = stripMask[s];
                for (bool grew = true; grew;)
                {
                    grew = false;
                    for (int o = 0; o < kNumStrips; ++o)
                        if (stripGrp[o] == grp && (stripMask[o] & comp) != 0 && (stripMask[o] & ~comp) != 0)
                        {
                            comp |= stripMask[o];
                            grew = true;
                        }
                }
                for (int o = 0; o < kNumStrips; ++o)
                    if (stripGrp[o] == grp && (stripMask[o] & comp) != 0)
                        groupMaxLat = juce::jmax (groupMaxLat, stripLat[o]);
            }
            const int syncSamples = (int) std::lround (strips[(size_t) s]->syncDelayMs.load (std::memory_order_relaxed) * 0.001 * sr);
            strips[(size_t) s]->alignDelay.store (juce::jmax (0, groupMaxLat - stripLat[s]) + syncSamples,
                                                  std::memory_order_relaxed);
        }
    }

    // Automix: muted or inactive mics leave the group, so they don't take a share.
    {
        std::array<float, kNumStrips> levels {}, gains {};
        bool in[kNumStrips] {};
        for (int s = 0; s < kNumStrips; ++s)
        {
            const auto& st = *strips[(size_t) s];
            in[s] = st.active.load() && st.automix.load() && ! st.mute.load();
            levels[(size_t) s] = st.automixLevel.load (std::memory_order_relaxed);
        }
        automixer.process (levels.data(), in, n / sr, gains.data());
        for (int s = 0; s < kNumStrips; ++s)
            strips[(size_t) s]->automixTarget.store (gains[(size_t) s], std::memory_order_relaxed);
    }

    // Ducking: a strip gets quieter while its source strip had signal in the last block.
    for (int ds = 0; ds < kNumStrips; ++ds)
    {
        auto& st = strips[(size_t) ds];
        const int src = st->fx.duckSource.load();
        float target = 1.0f;
        float scDb = -100.0f;
        if (juce::isPositiveAndBelow (src, kNumStrips) && strips[(size_t) src]->active.load())
        {
            const float hpfHz = juce::jlimit (20.0f, 500.0f, st->fx.duckScHpfHz.load (std::memory_order_relaxed));
            const float lpfHz = juce::jlimit (1000.0f, 20000.0f, st->fx.duckScLpfHz.load (std::memory_order_relaxed));
            const bool filterSc = (hpfHz > 20.5f || lpfHz < 19990.0f);
            float level = strips[(size_t) src]->sidechainLevel.load (std::memory_order_relaxed);
            if (filterSc && st->fx.duckOn.load (std::memory_order_relaxed)
                && stripBuffers[(size_t) src].getNumSamples() >= n)
            {
                auto& hp = duckScHpf[(size_t) ds];
                auto& lp = duckScLpf[(size_t) ds];
                if (std::abs (hpfHz - lastDuckScHpf[(size_t) ds]) > 0.1f)
                {
                    hp.setHighPass (sr, hpfHz, 0.7071);
                    lastDuckScHpf[(size_t) ds] = hpfHz;
                }
                if (std::abs (lpfHz - lastDuckScLpf[(size_t) ds]) > 1.0f)
                {
                    lp.setLowPass (sr, lpfHz, 0.7071);
                    lastDuckScLpf[(size_t) ds] = lpfHz;
                }
                const float* sL = stripBuffers[(size_t) src].getReadPointer (0);
                const float* sR = stripBuffers[(size_t) src].getReadPointer (1);
                float peak = 0.0f;
                for (int i = 0; i < n; ++i)
                {
                    float v = 0.5f * (sL[i] + sR[i]);
                    if (hpfHz > 20.5f)    v = hp.process (v, 0);
                    if (lpfHz < 19990.0f) v = lp.process (v, 0);
                    peak = std::max (peak, std::abs (v));
                }
                level = peak;
            }
            scDb = juce::Decibels::gainToDecibels (level, -100.0f);
            if (st->fx.duckOn.load() && scDb > st->fx.duckThresholdDb.load())
                target = juce::Decibels::decibelsToGain (st->fx.duckDepthDb.load());
        }
        st->fx.duckScDb.store (scDb, std::memory_order_relaxed);
        st->duckTarget.store (target, std::memory_order_relaxed);
    }

    std::array<int, kNumStrips> activeStrips {};
    int numActiveStrips = 0;
    // Short EQ, gate and compressor jobs often cost less than waking a worker.
    // Share them again when the smoothed callback time consumes half the period.
    // The lower return threshold keeps marginal loads from toggling every block.
    const float load = cpuMeter.getPercent();
    if (load >= 50.0f) workerPool->underLoad = true;
    if (load <= 25.0f) workerPool->underLoad = false;
    const bool countBasicFx = workerPool->referenceDispatch || workerPool->underLoad
                           || n > 256 || (n > 64 && sr > 48000.0);
    int heavyStrips = 0;
    for (int s = 0; s < kNumStrips; ++s)
    {
        auto& st = *strips[(size_t) s];
        if (st.active.load (std::memory_order_relaxed))
        {
            activeStrips[(size_t) numActiveStrips++] = s;
            // Use one decision for writing and reading the direct tap, even
            // if monitoring is toggled while a strip worker is running.
            directThisBlock[(size_t) s] = st.directMonitor.load (std::memory_order_relaxed);
            const int grp = st.linkGroup.load (std::memory_order_relaxed);
            st.groupDb.store (grp <= 0 || grp > ChannelStrip::numLinkGroups ? 0.0f
                              : groupMute[(size_t) grp].load (std::memory_order_relaxed) ? -200.0f
                              : groupFaderDb[(size_t) grp].load (std::memory_order_relaxed),
                              std::memory_order_relaxed);
            if (! st.isQuiescent()
                && (st.inserts.getNumPlugins() > 0 || st.fx.denoiseOn.load (std::memory_order_relaxed)
                    || st.fx.reverbOn.load (std::memory_order_relaxed) || st.fx.limiterOn.load (std::memory_order_relaxed)
                    || (countBasicFx && (st.fx.eqOn.load (std::memory_order_relaxed)
                                         || st.fx.compOn.load (std::memory_order_relaxed)
                                         || st.fx.gateOn.load (std::memory_order_relaxed)))
                    || st.fx.deessOn.load (std::memory_order_relaxed)
                    || st.fx.anyCleanup()
                    || st.pad.isModeActive (VoicePadParams::Binaural)))
                ++heavyStrips;
        }
    }

    // Consume each single-reader ring once, even if multiple strips use it.
    for (size_t i = 0; i < asioReturns.size(); ++i)
    {
        auto& audio = asioReturns[i];
        if (! driverBridge.readVirtualRenderInput ((int) i, audio.getWritePointer (0), audio.getWritePointer (1), n))
            audio.clear (0, n);
    }

    struct StripCtx
    {
        MixerEngine* engine;
        const float* const* inputs;
        int numInputs, offset, n, talkStrip;
        double sr;
    } stripCtx { this, inputs, numInputs, offset, n, talkStrip, sr };

    workerPool->run (activeStrips.data(), numActiveStrips,
                     [] (void* raw, int s) noexcept
                     {
                         auto* c = static_cast<StripCtx*> (raw);
                         c->engine->processStripTask (s, c->inputs, c->numInputs, c->offset, c->n, c->talkStrip, c->sr);
                     },
                     &stripCtx, heavyStrips);

    // Soundboard pad ducking: smooth attenuation on targeted strip(s) while ducking pads play.
    std::array<float, kNumStrips> sbDuckTargets {};
    soundboard.getStripDuckGains (sbDuckTargets, talkStrip);
    for (int s = 0; s < kNumStrips; ++s)
    {
        auto& dg = soundboardDuckGain[(size_t) s];
        dg.setTargetValue (sbDuckTargets[(size_t) s]);
        if (! dg.isSmoothing() && std::abs (dg.getCurrentValue() - 1.0f) < 1.0e-6f)
            continue;
        if (! strips[(size_t) s]->active.load (std::memory_order_relaxed))
        {
            dg.skip (n);
            continue;
        }
        const float startG = dg.getCurrentValue();
        dg.skip (n);
        const float endG = dg.getCurrentValue();
        stripBuffers[(size_t) s].applyGainRamp (0, 0, n, startG, endG);
        stripBuffers[(size_t) s].applyGainRamp (1, 0, n, startG, endG);
        preBuffers[(size_t) s].applyGainRamp (0, 0, n, startG, endG);
        preBuffers[(size_t) s].applyGainRamp (1, 0, n, startG, endG);
    }

    const bool recordMix = recorder.isRecording();
    const bool needMixBuf = recordMix || replay.isMultiTrack();
    if (needMixBuf)
        mixRecordBuffer.clear (0, n);

    for (int idx = 0; idx < numActiveStrips; ++idx)
    {
        const int s = activeStrips[(size_t) idx];
        auto& strip = *strips[(size_t) s];
        const auto& stripBuffer = stripBuffers[(size_t) s];
        const auto& preBuffer = preBuffers[(size_t) s];
        recorder.writeStrip (s, stripBuffer.getReadPointer (0), stripBuffer.getReadPointer (1), n);
        replay.pushStrip (s, stripBuffer.getReadPointer (0), stripBuffer.getReadPointer (1), n);
        if (micCheck.strip.load (std::memory_order_acquire) == s)
        {
            const int at = micCheck.written.load (std::memory_order_relaxed);
            const int take = juce::jmin (n, micCheck.buffer.getNumSamples() - at);
            for (int ch = 0; ch < 2 && take > 0; ++ch)
                micCheck.buffer.copyFrom (ch, at, stripBuffer, ch, 0, take);
            micCheck.written.store (at + take, std::memory_order_relaxed);
            if (at + take >= micCheck.buffer.getNumSamples())
                micCheck.strip.store (-1, std::memory_order_release);
        }

        if (s == talkStrip)
            for (int b = 0; b < kNumBuses; ++b)
            {
                auto& g = talkGain[(size_t) b];
                if ((denied[s] & routes.reach[b]) != 0 || routes.reach[b] == 0)
                {
                    g.setCurrentAndTargetValue (0.0f);
                    continue;
                }
                g.setTargetValue (talking && talkbackBus[(size_t) b].load() && buses[(size_t) b].active.load() ? 1.0f : 0.0f);
                if (! g.isSmoothing() && g.getTargetValue() == 0.0f)
                    continue;
                const float startGain = g.getCurrentValue();
                g.skip (n);
                const float endGain = g.getCurrentValue();
                busBuffer.addFromWithRamp (b * 2,     0, talkBuffer.getReadPointer (0), n, startGain, endGain);
                busBuffer.addFromWithRamp (b * 2 + 1, 0, talkBuffer.getReadPointer (1), n, startGain, endGain);
            }

        const bool postSilent = strip.isOutputSilent();
        const bool preSilent  = strip.isPreOutputSilent();

        if (needMixBuf && ! postSilent)
        {
            mixRecordBuffer.addFrom (0, 0, stripBuffer.getReadPointer (0), n);
            mixRecordBuffer.addFrom (1, 0, stripBuffer.getReadPointer (1), n);
        }

        for (int b = 0; b < kNumBuses; ++b)
        {
            auto& bus = buses[(size_t) b];
            auto& g = sendGain[(size_t) s][(size_t) b];
            if ((denied[s] & routes.reach[b]) != 0 || routes.reach[b] == 0)
            {
                g.setCurrentAndTargetValue (0.0f); // no fade tail, including solo and direct monitor
                continue;
            }

            const bool busActive = bus.active.load (std::memory_order_relaxed);
            const bool soloing = anySolo && bus.monitor.load (std::memory_order_relaxed);
            const bool soloed = strip.solo.load (std::memory_order_relaxed);
            const bool on = busActive
                && (soloing ? omx::stripAudibleOnMonitorBus (soloed, strip.soloSafe.load (std::memory_order_relaxed), strip.busOn[b].load (std::memory_order_relaxed))
                            : strip.busOn[b].load (std::memory_order_relaxed));

            float level = 0.0f;
            if (on)
            {
                if (soloing && soloed)
                {
                    level = 1.0f;
                }
                else
                {
                    const float sd = strip.sendDb[b].load (std::memory_order_relaxed);
                    level = (sd == 0.0f) ? 1.0f : dbToGain (sd);
                }
            }
            g.setTargetValue (level);

            const bool smoothing = g.isSmoothing();
            if (! smoothing && level == 0.0f)
                continue;

            const bool usePre = (soloing && soloed) ? soloPreFader.load (std::memory_order_relaxed)
                                                    : strip.sendPre[b].load (std::memory_order_relaxed);
            // Direct monitoring: the monitor bus takes the undelayed tap (written this block).
            const bool direct = bus.monitor.load (std::memory_order_relaxed) && directThisBlock[(size_t) s];
            const auto& src = direct ? directBuffers[(size_t) s] : usePre ? preBuffer : stripBuffer;
            const bool srcSilent = direct ? false : usePre ? preSilent : postSilent;

            auto& sp = sendPanSm[(size_t) s][(size_t) b];
            sp.setTargetValue (juce::jlimit (-1.0f, 1.0f, strip.sendPan[b].load (std::memory_order_relaxed)));
            const bool panActive = std::abs (sp.getCurrentValue()) >= 1.0e-4f || sp.isSmoothing();

            if (smoothing || panActive)
            {
                const float startGain = g.getCurrentValue();
                const float endGain = smoothing ? g.skip (n) : startGain;
                const float startPan = sp.getCurrentValue();
                const float endPan = panActive ? sp.skip (n) : startPan;
                if (! srcSilent)
                {
                    if (! panActive)
                    {
                        busBuffer.addFromWithRamp (b * 2,     0, src.getReadPointer (0), n, startGain, endGain);
                        busBuffer.addFromWithRamp (b * 2 + 1, 0, src.getReadPointer (1), n, startGain, endGain);
                    }
                    else
                    {
                        auto panGain = [] (float p, float& gl, float& gr) noexcept
                        {
                            const float theta = (p + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
                            gl = std::cos (theta) * juce::MathConstants<float>::sqrt2;
                            gr = std::sin (theta) * juce::MathConstants<float>::sqrt2;
                        };
                        float gl0 = 1.0f, gr0 = 1.0f, gl1 = 1.0f, gr1 = 1.0f;
                        panGain (startPan, gl0, gr0);
                        panGain (endPan, gl1, gr1);
                        busBuffer.addFromWithRamp (b * 2,     0, src.getReadPointer (0), n, startGain * gl0, endGain * gl1);
                        busBuffer.addFromWithRamp (b * 2 + 1, 0, src.getReadPointer (1), n, startGain * gr0, endGain * gr1);
                    }
                }
            }
            else if (! srcSilent)
            {
                sp.skip (n);
                const float gainVal = g.getCurrentValue();
                busBuffer.addFrom (b * 2,     0, src.getReadPointer (0), n, gainVal);
                busBuffer.addFrom (b * 2 + 1, 0, src.getReadPointer (1), n, gainVal);
            }
            else
            {
                sp.skip (n);
            }
        }
    }

    // Soundboard: mixed into active buses (default global sends, or per-pad custom bus routing).
    // Keep soundSend active at 1.0f whenever a bus is routed so sample 0 of every trigger plays
    // immediately without a 20 ms fade-in attack ramp.
    std::array<float*, kNumBuses> sbBusL {}, sbBusR {};
    std::array<float, kNumBuses> defaultStartGain {}, defaultEndGain {};
    const bool sbHasPads = soundboard.hasActivePads();
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& g = soundSend[(size_t) b];
        const bool busActive = buses[(size_t) b].active.load (std::memory_order_relaxed);
        g.setTargetValue (busActive && soundboard.busOn[b].load (std::memory_order_relaxed) ? 1.0f : 0.0f);
        defaultStartGain[(size_t) b] = g.getCurrentValue();
        g.skip (n);
        defaultEndGain[(size_t) b] = g.getCurrentValue();
        if (busActive)
        {
            sbBusL[(size_t) b] = busBuffer.getWritePointer (b * 2);
            sbBusR[(size_t) b] = busBuffer.getWritePointer (b * 2 + 1);
        }
    }
    bool soundPlaying = false;
    if (sbHasPads)
    {
        soundBuffer.clear (0, n);
        soundPlaying = soundboard.renderToBuses (
            soundBuffer.getWritePointer (0), soundBuffer.getWritePointer (1),
            soundScratchBuffer.getWritePointer (0), soundScratchBuffer.getWritePointer (1),
            sbBusL, sbBusR, defaultStartGain, defaultEndGain, n);
    }

    // Media player: dual-deck streaming playback mixed into selected buses, with optional
    // DMCA-safe mute of virtual (B1..B4) buses and smooth Auto-Duck under a mic strip.
    bool mediaPlaying = false;
    {
        const float duckStart = mediaDuckEnv;
        const int ds = mediaPlayer.duckStrip.load (std::memory_order_relaxed);
        const bool duckEnabled = juce::isPositiveAndBelow (ds, kNumStrips) && strips[(size_t) ds]->active.load (std::memory_order_relaxed);
        if (duckEnabled)
        {
            const float lvl = strips[(size_t) ds]->sidechainLevel.load (std::memory_order_relaxed);
            const float blockSec = (float) n / (float) juce::jmax (8000.0, sr);
            const float targetGain = dbToGain (juce::jlimit (-24.0f, -3.0f, mediaPlayer.duckDb.load (std::memory_order_relaxed)));
            if (lvl > 0.008f)   // > ~-42 dBFS voice activity
            {
                mediaDuckHoldSec = 0.28f;
                const float coeff = 1.0f - std::exp (-blockSec / 0.018f);
                mediaDuckEnv += (targetGain - mediaDuckEnv) * coeff;
            }
            else if (mediaDuckHoldSec > 0.0f)
            {
                mediaDuckHoldSec = juce::jmax (0.0f, mediaDuckHoldSec - blockSec);
            }
            else
            {
                const float coeff = 1.0f - std::exp (-blockSec / 0.30f);
                mediaDuckEnv += (1.0f - mediaDuckEnv) * coeff;
            }
        }
        else
        {
            mediaDuckEnv = 1.0f;
            mediaDuckHoldSec = 0.0f;
        }
        const float duckEnd = mediaDuckEnv;

        const bool mpActive = mediaPlayer.hasActiveAudio();
        const bool dmca = mediaPlayer.dmcaSafe.load (std::memory_order_relaxed);
        std::array<float*, kNumBuses> mpBusL {}, mpBusR {};
        std::array<float, kNumBuses> mpStartGain {}, mpEndGain {};
        for (int b = 0; b < kNumBuses; ++b)
        {
            auto& g = mediaSend[(size_t) b];
            const bool busActive = buses[(size_t) b].active.load (std::memory_order_relaxed);
            const bool on = busActive && mediaPlayer.busOn[b].load (std::memory_order_relaxed)
                         && (! dmca || ! isVirtualBus (b));
            g.setTargetValue (on ? 1.0f : 0.0f);
            mpStartGain[(size_t) b] = g.getCurrentValue();
            g.skip (n);
            mpEndGain[(size_t) b] = g.getCurrentValue();
            if (busActive)
            {
                // Protection takes effect immediately, including during a previous send fade.
                if (dmca && isVirtualBus (b))
                {
                    g.setCurrentAndTargetValue (0.0f);
                    continue;
                }
                if (! mpActive || (mpStartGain[(size_t) b] <= 0.0f && mpEndGain[(size_t) b] <= 0.0f))
                    continue;
                auto& dest = dmca ? privateMix (b) : busBuffer;
                mpBusL[(size_t) b] = dest.getWritePointer (b * 2);
                mpBusR[(size_t) b] = dest.getWritePointer (b * 2 + 1);
            }
        }

        if (mpActive)
        {
            soundScratchBuffer.clear (0, n);
            mediaPlaying = mediaPlayer.renderToBuses (
                soundScratchBuffer.getWritePointer (0), soundScratchBuffer.getWritePointer (1),
                mpBusL, mpBusR, mpStartGain, mpEndGain, duckStart, duckEnd, n);
        }
        else
        {
            mediaPlayer.peakL.store (0.0f, std::memory_order_relaxed);
            mediaPlayer.peakR.store (0.0f, std::memory_order_relaxed);
            mediaPlayer.rmsL.store  (0.0f, std::memory_order_relaxed);
            mediaPlayer.rmsR.store  (0.0f, std::memory_order_relaxed);
        }
    }

    if (needMixBuf)
    {
        if (soundPlaying)
        {
            mixRecordBuffer.addFrom (0, 0, soundBuffer.getReadPointer (0), n);
            mixRecordBuffer.addFrom (1, 0, soundBuffer.getReadPointer (1), n);
        }
        if (mediaPlaying)
        {
            mixRecordBuffer.addFrom (0, 0, soundScratchBuffer.getReadPointer (0), n);
            mixRecordBuffer.addFrom (1, 0, soundScratchBuffer.getReadPointer (1), n);
        }
        if (recordMix)
            recorder.writeMix (mixRecordBuffer.getReadPointer (0), mixRecordBuffer.getReadPointer (1), n);
        replay.pushMix (mixRecordBuffer.getReadPointer (0), mixRecordBuffer.getReadPointer (1), n);
    }

    // Soundboard browser preview: hardware monitor bus only (never sent to virtual B1..B4
    // buses, and never bypassing muted/Off buses to raw device outputs).
    if (soundboard.hasActivePreview())
    {
        soundBuffer.clear (0, n);
        if (soundboard.renderPreview (soundBuffer.getWritePointer (0), soundBuffer.getWritePointer (1), n))
        {
            auto busRoutable = [this] (int b) noexcept
            {
                return juce::isPositiveAndBelow (b, kNumBuses)
                    && ! isVirtualBus (b)
                    && buses[(size_t) b].active.load (std::memory_order_relaxed)
                    && ! buses[(size_t) b].mute.load (std::memory_order_relaxed)
                    && (BusTarget) buses[(size_t) b].target.load (std::memory_order_relaxed) != BusTarget::Off;
            };

            int mon = getMonitorBus();
            if (! busRoutable (mon))
            {
                mon = -1;
                for (int b : kBusOrder)
                    if (busRoutable (b))
                    {
                        mon = b;
                        break;
                    }
            }

            if (mon >= 0)
            {
                auto& dest = privateMix (mon);
                dest.addFrom (mon * 2,     0, soundBuffer.getReadPointer (0), n);
                dest.addFrom (mon * 2 + 1, 0, soundBuffer.getReadPointer (1), n);
            }
        }
    }

    // Update each active bus's DCA group contribution before dispatching bus waves.
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = buses[(size_t) b];
        if (! bus.active.load (std::memory_order_relaxed))
        {
            bus.groupDb.store (0.0f, std::memory_order_relaxed);
            continue;
        }
        const int grp = bus.linkGroup.load (std::memory_order_relaxed);
        bus.groupDb.store (grp <= 0 || grp > ChannelStrip::numLinkGroups ? 0.0f
                           : busGroupMute[(size_t) grp].load (std::memory_order_relaxed) ? -200.0f
                           : busGroupFaderDb[(size_t) grp].load (std::memory_order_relaxed),
                           std::memory_order_relaxed);
    }

    // Process buses in topological waves so independent buses execute in parallel.
    std::array<int, kNumBuses> pending {};
    for (int s = 0; s < kNumBuses; ++s)
        for (int d = 0; d < kNumBuses; ++d)
            if (routes.feedsBus (s, d))
                ++pending[(size_t) d];

    std::array<bool, kNumBuses> busDone {};
    int remainingBuses = kNumBuses;
    while (remainingBuses > 0)
    {
        std::array<int, kNumBuses> wave {};
        int waveCount = 0;
        int heavyBuses = 0;

        for (int b = 0; b < kNumBuses; ++b)
            if (! busDone[(size_t) b] && pending[(size_t) b] <= 0)
            {
                if (buses[(size_t) b].active.load (std::memory_order_relaxed))
                {
                    wave[(size_t) waveCount++] = b;
                    const auto& busObj = buses[(size_t) b];
                    if (busSilentSamples[(size_t) b] <= juce::jmax (4096, (int) (sr * 2.5))
                        && (busObj.inserts.getNumPlugins() > 0
                            || (countBasicFx && (busObj.fx.eqOn.load (std::memory_order_relaxed)
                                                 || busObj.fx.compOn.load (std::memory_order_relaxed)))
                            || busObj.tpLimitOn.load (std::memory_order_relaxed)
                            || busObj.normOn.load (std::memory_order_relaxed)
                            || busObj.pad.isModeActive (VoicePadParams::Binaural)))
                        ++heavyBuses;
                }
                else
                {
                    busDone[(size_t) b] = true;
                    --remainingBuses;
                    for (int d = 0; d < kNumBuses; ++d)
                        if (routes.feedsBus (b, d))
                            --pending[(size_t) d];
                }
            }

        // Cycle fallback if UI is mid-mutation.
        if (waveCount == 0 && remainingBuses > 0)
        {
            for (int b = 0; b < kNumBuses; ++b)
                if (! busDone[(size_t) b])
                {
                    if (buses[(size_t) b].active.load())
                        wave[(size_t) waveCount++] = b;
                    else
                    {
                        busDone[(size_t) b] = true;
                        --remainingBuses;
                    }
                    break;
                }
        }

        if (waveCount == 0)
            continue;

        struct BusCtx { MixerEngine* engine; int n; } busCtx { this, n };
        workerPool->run (wave.data(), waveCount,
                         [] (void* raw, int b) noexcept
                         {
                             auto* c = static_cast<BusCtx*> (raw);
                             c->engine->processBusTask (b, c->n);
                         },
                         &busCtx, heavyBuses);

        for (int idx = 0; idx < waveCount; ++idx)
        {
            const int b = wave[(size_t) idx];
            auto& bus = buses[(size_t) b];
            busDone[(size_t) b] = true;
            --remainingBuses;

            const auto* busL = busBuffer.getReadPointer (b * 2);
            const auto* busR = busBuffer.getReadPointer (b * 2 + 1);

            // Strip workers have joined. Store the same post-limiter speaker signal
            // for the next block, excluding all private previews and DMCA-safe audio.
            for (auto& mic : strips)
                if (mic->activeEchoBus == b)
                    mic->echo.pushSpeaker (busL, busR, n);

            recorder.writeBus (b, busL, busR, n);
            replay.pushBus (b, busL, busR, n);
            if (replay.sourceBus.load (std::memory_order_relaxed) == b)
                replay.push (busL, busR, n);
            if (const int vIdx = DriverBridge::virtualBusIndexForEngineSlot (b); vIdx >= 0)
                driverBridge.writeVirtualBus (vIdx, busL, busR, n);

            const auto* localL = hasMonitorAudio[(size_t) b] ? monitorMix.getReadPointer (b * 2) : busL;
            const auto* localR = hasMonitorAudio[(size_t) b] ? monitorMix.getReadPointer (b * 2 + 1) : busR;
            switch ((BusTarget) bus.target.load (std::memory_order_relaxed))
            {
                case BusTarget::MainPair:
                {
                    if (busOutSilent[(size_t) b])
                        break;
                    const int altPair = monitorAltPair.load (std::memory_order_relaxed);
                    const bool alt = bus.monitor.load (std::memory_order_relaxed) && monitorAlt.load (std::memory_order_relaxed) && altPair >= 0;
                    const int outL = (alt ? altPair : bus.outputPair.load (std::memory_order_relaxed)) * 2, outR = outL + 1;
                    if (outL < 0 || outL >= numOutputs || outputs[outL] == nullptr)
                        break;

                    if (outR < numOutputs && outputs[outR] != nullptr)
                    {
                        juce::FloatVectorOperations::add (outputs[outL] + offset, localL, n);
                        juce::FloatVectorOperations::add (outputs[outR] + offset, localR, n);
                    }
                    else // mono output: fold down
                    {
                        juce::FloatVectorOperations::addWithMultiply (outputs[outL] + offset, localL, 0.5f, n);
                        juce::FloatVectorOperations::addWithMultiply (outputs[outL] + offset, localR, 0.5f, n);
                    }
                    break;
                }

                case BusTarget::Device:
                {
                    const juce::ScopedTryLock sl (bus.sinkLock);
                    if (sl.isLocked() && bus.sink != nullptr)
                    {
                        const float* chans[2] { localL, localR };
                        bus.sink->bridge.write (chans, 2, n, sr);
                    }
                    break;
                }

                case BusTarget::VirtualDriver:
                case BusTarget::Off:
                    break;
            }

            for (int d = 0; d < kNumBuses; ++d)
            {
                if (routes.feedsBus (b, d))
                    --pending[(size_t) d];

                auto& dst = buses[(size_t) d];
                auto& fg = feedGain[(size_t) b][(size_t) d];
                // A disabled feed is absent from the closure. Its fading copy could
                // otherwise deliver a newly resumed upstream send.
                if (! routes.feedsBus (b, d) && (protectedDestinations & routes.reach[d]) != 0)
                {
                    fg.setCurrentAndTargetValue (0.0f);
                    continue;
                }
                const bool on = routes.feedsBus (b, d) && dst.active.load() && ! busDone[(size_t) d]
                             && ! (anySolo && dst.monitor.load());
                const float fd = bus.feedDb[(size_t) d].load (std::memory_order_relaxed);
                fg.setTargetValue (on ? (fd == 0.0f ? 1.0f : dbToGain (fd)) : 0.0f);
                if (busDone[(size_t) d] || (! fg.isSmoothing() && fg.getTargetValue() == 0.0f))
                    continue;
                if (fg.isSmoothing())
                {
                    const float startGain = fg.getCurrentValue();
                    fg.skip (n);
                    const float endGain = fg.getCurrentValue();
                    if (hasMonitorAudio[(size_t) b] || ! busOutSilent[(size_t) b])
                    {
                        busBuffer.addFromWithRamp (d * 2,     0, busL, n, startGain, endGain);
                        busBuffer.addFromWithRamp (d * 2 + 1, 0, busR, n, startGain, endGain);
                    }
                }
                else if (hasMonitorAudio[(size_t) b] || ! busOutSilent[(size_t) b])
                {
                    const float gainVal = fg.getCurrentValue();
                    busBuffer.addFrom (d * 2,     0, busL, n, gainVal);
                    busBuffer.addFrom (d * 2 + 1, 0, busR, n, gainVal);
                }
            }
        }
    }
}
