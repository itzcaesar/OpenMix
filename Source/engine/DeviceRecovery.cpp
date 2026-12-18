#include "engine/MixerEngine.h"
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <chrono>

namespace
{
    struct Apartment
    {
        HRESULT status = CoInitializeEx (nullptr, COINIT_MULTITHREADED);
        ~Apartment() { if (SUCCEEDED (status)) CoUninitialize(); }
    };

    using Mode = juce::WASAPIDeviceMode;
    using Type = juce::AudioIODeviceType;
    using Device = juce::AudioIODevice;
    using Setup = juce::AudioDeviceManager::AudioDeviceSetup;

    std::unique_ptr<Type> scan (Mode mode)
    {
        std::unique_ptr<Type> type (Type::createAudioIODeviceType_WASAPI (mode));
        if (type) type->scanForDevices();
        return type;
    }

    // JUCE owns the master and must attach callbacks on its normal thread.
    // A matching first open adopts the WASAPI stream already opened by the
    // worker. Subsequent user edits go directly to the driver as usual.
    class PreparedDevice final : public Device
    {
    public:
        PreparedDevice (std::unique_ptr<Device> d, const Setup& s)
            : Device (d->getName(), d->getTypeName()), inner (std::move (d)), setup (s) {}
        juce::String open (const juce::BigInteger& inputs, const juce::BigInteger& outputs, double rate, int size) override
        {
            if (std::exchange (prepared, false) && inner->isOpen() && setup.inputChannels == inputs
                && setup.outputChannels == outputs && setup.sampleRate == rate && setup.bufferSize == size) return {};
            return inner->open (inputs, outputs, rate, size);
        }
        juce::StringArray getOutputChannelNames() override { return inner->getOutputChannelNames(); }
        juce::StringArray getInputChannelNames() override { return inner->getInputChannelNames(); }
        juce::Array<double> getAvailableSampleRates() override { return inner->getAvailableSampleRates(); }
        juce::Array<int> getAvailableBufferSizes() override { return inner->getAvailableBufferSizes(); }
        int getDefaultBufferSize() override { return inner->getDefaultBufferSize(); }
        void close() override { inner->close(); }
        bool isOpen() override { return inner->isOpen(); }
        void start (juce::AudioIODeviceCallback* callback) override { inner->start (callback); }
        void stop() override { inner->stop(); }
        bool isPlaying() override { return inner->isPlaying(); }
        juce::String getLastError() override { return inner->getLastError(); }
        int getCurrentBufferSizeSamples() override { return inner->getCurrentBufferSizeSamples(); }
        double getCurrentSampleRate() override { return inner->getCurrentSampleRate(); }
        int getCurrentBitDepth() override { return inner->getCurrentBitDepth(); }
        juce::BigInteger getActiveOutputChannels() const override { return inner->getActiveOutputChannels(); }
        juce::BigInteger getActiveInputChannels() const override { return inner->getActiveInputChannels(); }
        int getOutputLatencyInSamples() override { return inner->getOutputLatencyInSamples(); }
        int getInputLatencyInSamples() override { return inner->getInputLatencyInSamples(); }
        int getXRunCount() const noexcept override { return inner->getXRunCount(); }
        std::unique_ptr<Device> inner;
        Setup setup;
        bool prepared = true;
    };

    class RecoveryType final : public Type, private Type::Listener
    {
    public:
        RecoveryType (std::unique_ptr<Type> t, Mode m)
            : Type (t->getTypeName()), original (std::move (t)), mode (m) { original->addListener (this); }
        ~RecoveryType() override { original->removeListener (this); }
        void audioDeviceListChanged() override { callDeviceChangeListeners(); }
        void scanForDevices() override { original->scanForDevices(); }
        juce::StringArray getDeviceNames (bool in) const override { return original->getDeviceNames (in); }
        int getDefaultDeviceIndex (bool in) const override { return original->getDefaultDeviceIndex (in); }
        int getIndexOfDevice (Device* d, bool in) const override
        {
            auto* p = dynamic_cast<PreparedDevice*> (d);
            return original->getIndexOfDevice (p ? p->inner.get() : d, in);
        }
        bool hasSeparateInputsAndOutputs() const override { return original->hasSeparateInputsAndOutputs(); }
        Device* createDevice (const juce::String& out, const juce::String& in) override
        {
            if (next && next->setup.outputDeviceName == out && next->setup.inputDeviceName == in)
                return next.release();
            return original->createDevice (out, in);
        }
        std::unique_ptr<Type> original;
        std::unique_ptr<PreparedDevice> next;
        Mode mode;
    };
}

void MixerEngine::MainDeviceManager::createAudioDeviceTypes (juce::OwnedArray<juce::AudioIODeviceType>& types)
{
    juce::AudioDeviceManager::createAudioDeviceTypes (types);
    // Only wrap the Windows types. ASIO drivers may require their original apartment.
    for (int i = 0; i < types.size(); ++i)
    {
        const auto name = types[i]->getTypeName();
        if (name == "Windows Audio" || name == "Windows Audio (Low Latency Mode)" || name == "Windows Audio (Exclusive Mode)")
        {
            const auto mode = name.contains ("Exclusive") ? Mode::exclusive
                            : name.contains ("Low Latency") ? Mode::sharedLowLatency : Mode::shared;
            std::unique_ptr<Type> original (types.removeAndReturn (i));
            types.insert (i, new RecoveryType (std::move (original), mode));
        }
        // Listen before JUCE so an unplug cannot silently select a default device.
        types[i]->addListener (this);
    }
}

bool MixerEngine::beginMainRecovery (bool force)
{
    if (mainJob.valid() || recorder.isRecording()) return true;
    auto* type = dynamic_cast<RecoveryType*> (deviceManager.getCurrentDeviceTypeObject());
    if (! type) return false;
    const auto setup = deviceManager.getAudioDeviceSetup();
    if (setup.inputDeviceName.isEmpty() && setup.outputDeviceName.isEmpty()) return true;
    const auto mode = type->mode;
    const auto generation = deviceGeneration();
    const auto driver = type->getTypeName();
    // An exclusive endpoint cannot be opened twice.
    if (mode == Mode::exclusive) deviceManager.closeAudioDevice();
    mainCancelled = false;
    try
    {
        mainJob = std::async (std::launch::async, [setup, generation, driver, mode, force]
        {
            Apartment com;
            MainJob job { setup, driver, {}, generation, force };
            auto factory = scan (mode);
            if (! factory || (setup.inputDeviceName.isNotEmpty() && ! factory->getDeviceNames (true).contains (setup.inputDeviceName))
                          || (setup.outputDeviceName.isNotEmpty() && ! factory->getDeviceNames (false).contains (setup.outputDeviceName)))
                return job;
            job.opened.reset (factory->createDevice (setup.outputDeviceName, setup.inputDeviceName));
            if (job.opened && job.opened->open (setup.inputChannels, setup.outputChannels,
                                                 setup.sampleRate, setup.bufferSize).isNotEmpty())
                job.opened.reset();
            return job;
        });
    }
    catch (const std::system_error&) { addEvent ("Main device", "Could not start the reconnect worker."); }
    return true;
}

juce::String MixerEngine::pollMainRecovery (bool cancel)
{
    if (cancel) mainCancelled = true;
    if (! mainJob.valid() || mainJob.wait_for (std::chrono::seconds (0)) != std::future_status::ready) return {};
    MainJob job;
    try { job = mainJob.get(); }
    catch (const std::exception&) { return "Audio device recovery failed. Will retry."; }
    if (mainCancelled || ! job.opened || recorder.isRecording() || job.generation != deviceGeneration()
        || job.setup != deviceManager.getAudioDeviceSetup() || job.driver != deviceManager.getCurrentAudioDeviceType()) return {};
    auto* current = deviceManager.getCurrentAudioDevice();
    if (! job.force && current && current->isPlaying() && ! mainCallbackStalled()) return {};
    auto* type = dynamic_cast<RecoveryType*> (deviceManager.getCurrentDeviceTypeObject());
    if (! type) return {};
    deviceManager.closeAudioDevice();
    type->next = std::make_unique<PreparedDevice> (std::move (job.opened), job.setup);
    const auto error = deviceManager.setAudioDeviceSetup (job.setup, true);
    type->next.reset();
    if (error.isNotEmpty()) return error;
    return "Reconnected the main audio device.";
}

void MixerEngine::DeviceJob::open()
{
    Apartment com;
    input.reset();
    output.reset();
    juce::String error;
    if (type == SourceType::Desktop)
    {
        input = DesktopLoopbackSource::open (low, error);
        return;
    }
    if (type == SourceType::Loopback)
    {
        const auto endpoints = listRenderDevices();
        for (bool byId : { true, false })
            for (const auto& d : endpoints)
                if (byId ? juce::String (d.id.c_str()) == id : juce::String (d.name.c_str()) == name)
                {
                    resolved = juce::String (d.id.c_str());
                    input = DeviceLoopbackSource::open (resolved, low, error);
                    return;
                }
        return;
    }
    auto shared = scan (Mode::shared);
    if (! shared || name.isEmpty()) return;
    const auto names = shared->getDeviceNames (type == SourceType::Device);
    resolved = name;
    if (! names.contains (name))
    {
        if (type != SourceType::Device) return;
        std::vector<std::string> available;
        for (const auto& n : names) available.push_back (n.toStdString());
        const int k = omx::findRenamedEndpoint (available, name.toStdString());
        if (k < 0) return;
        resolved = names[k];
    }
    auto fast = low ? scan (Mode::sharedLowLatency) : nullptr;
    if (type == SourceType::Device)
        input = DeviceInputSource::open (fast.get(), *shared, resolved, rate, low, error);
    else
    {
        auto ex = exclusive && ! isVirtualCableDeviceName (name) ? scan (Mode::exclusive) : nullptr;
        output = DeviceOutputSink::open (ex.get(), fast.get(), *shared, name, rate, low, error, seed, retryDefault);
    }
}

void MixerEngine::queueDevice (int slot, SourceType type, bool retryDefault)
{
    const bool output = type == SourceType::None;
    auto& pending = reconnects[(size_t) (output ? kNumStrips + slot : slot)];
    if (pending.valid()) return;
    DeviceJob job;
    job.slot = slot;
    job.generation = reconnectGeneration;
    job.rate = getSampleRate();
    job.low = isLowLatencyExternalIo();
    job.type = type;
    if (output)
    {
        auto& bus = getBus (slot);
        job.name = bus.deviceName;
        job.exclusive = bus.exclusive;
        job.retryDefault = retryDefault;
        if (! retryDefault && bus.learnedRatioDevice == job.name) job.seed = bus.learnedRatio;
        const juce::ScopedLock lock (bus.sinkLock);
        job.output = std::move (bus.sink);
    }
    else
    {
        auto& strip = getStrip (slot);
        job.name = type == SourceType::Loopback ? strip.loopbackName : strip.sourceDeviceName;
        job.id = strip.loopbackId;
        job.input = strip.detachDevice();
    }
    // No engine, UI, shared device factory or live channel references cross
    // the thread boundary. The retired stream is closed before its replacement.
    try
    {
        pending = std::async (std::launch::async, [work = std::move (job)]() mutable
        {
            work.open();
            return std::move (work);
        });
    }
    catch (const std::system_error&) { addEvent ("Audio device", "Could not start the reconnect worker."); }
}

bool MixerEngine::DeviceJob::stillWanted (MixerEngine& engine) const
{
    if (generation != engine.reconnectGeneration || rate != engine.getSampleRate() || low != engine.isLowLatencyExternalIo())
        return false;
    if (type == SourceType::None)
    {
        const auto& bus = engine.getBus (slot);
        return bus.active.load() && ! bus.sink && bus.deviceName == name && bus.exclusive == exclusive
               && (BusTarget) bus.target.load() == BusTarget::Device;
    }
    const auto& strip = engine.getStrip (slot);
    return strip.active.load() && ! strip.getExternalSource() && (SourceType) strip.sourceType.load() == type
           && (type != SourceType::Device || strip.sourceDeviceName == name)
           && (type != SourceType::Loopback || (strip.loopbackId == id && strip.loopbackName == name));
}

void MixerEngine::pollDeviceRecovery (bool cancel)
{
    if (cancel) ++reconnectGeneration;
    for (auto& pending : reconnects)
    {
        if (! pending.valid() || pending.wait_for (std::chrono::seconds (0)) != std::future_status::ready) continue;
        DeviceJob job;
        try { job = pending.get(); }
        catch (const std::exception&) { continue; }
        if (! job.stillWanted (*this)) continue;
        if (job.output && job.output->isHealthy())
        {
            auto& bus = getBus (job.slot);
            {
                const juce::ScopedLock lock (bus.sinkLock);
                bus.sink = std::move (job.output);
            }
            addEvent (getBusName (job.slot), "Reconnected " + bus.deviceName);
        }
        if (job.input && job.input->isHealthy())
        {
            auto& strip = getStrip (job.slot);
            if (job.type == SourceType::Device) strip.sourceDeviceName = job.resolved;
            if (job.type == SourceType::Loopback) strip.loopbackId = job.resolved;
            strip.setExternalSource (std::move (job.input));
            addEvent (getStripName (job.slot), "Reconnected audio input.");
        }
    }
}
