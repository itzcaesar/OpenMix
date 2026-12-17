#include "engine/ExternalIO.h"

static std::unique_ptr<juce::AudioIODevice> openSingleWindowsDevice (juce::AudioIODeviceType& type,
                                                                     const juce::String& outputName,
                                                                     const juce::String& inputName,
                                                                     double preferredRate, bool preferMinBuffer,
                                                                     juce::String& error)
{
    std::unique_ptr<juce::AudioIODevice> device (type.createDevice (outputName, inputName));
    if (device == nullptr)
    {
        error = "Couldn't open " + (outputName.isNotEmpty() ? outputName : inputName);
        return {};
    }

    // Shared mode works best at the device's own rate; prefer the main rate, then 48k.
    const auto rates = device->getAvailableSampleRates();
    double rate = preferredRate;
    if (! rates.isEmpty() && ! rates.contains (rate))
        rate = rates.contains (48000.0) ? 48000.0 : rates[0];

    juce::BigInteger ins, outs;
    if (inputName.isNotEmpty())
        ins.setRange (0, juce::jmin (2, device->getInputChannelNames().size()), true);
    if (outputName.isNotEmpty())
        outs.setRange (0, juce::jmin (2, device->getOutputChannelNames().size()), true);

    int bufferSamples = device->getDefaultBufferSize();
    if (preferMinBuffer)
    {
        const auto sizes = device->getAvailableBufferSizes();
        for (int b : sizes)
            if (b >= 128) { bufferSamples = b; break; }
    }

    error = device->open (ins, outs, rate, bufferSamples);
    if (error.isNotEmpty())
        return {};

    return device;
}

static std::unique_ptr<juce::AudioIODevice> openWindowsDevice (juce::AudioIODeviceType* lowLatType,
                                                                juce::AudioIODeviceType& sharedType,
                                                                const juce::String& outputName,
                                                                const juce::String& inputName,
                                                                double preferredRate, bool lowLatency,
                                                                juce::String& error)
{
    if (lowLatency && lowLatType != nullptr)
    {
        juce::String llErr;
        if (auto dev = openSingleWindowsDevice (*lowLatType, outputName, inputName, preferredRate, true, llErr))
        {
            error.clear();
            return dev;
        }
    }
    return openSingleWindowsDevice (sharedType, outputName, inputName, preferredRate, false, error);
}

//==============================================================================
std::unique_ptr<DeviceInputSource> DeviceInputSource::open (juce::AudioIODeviceType* lowLatType,
                                                            juce::AudioIODeviceType& sharedType,
                                                            const juce::String& name,
                                                            double preferredRate, bool lowLatency,
                                                            juce::String& error)
{
    std::unique_ptr<DeviceInputSource> source (new DeviceInputSource());
    source->bridge.setLowLatency (lowLatency);
    source->device = openWindowsDevice (lowLatType, sharedType, {}, name, preferredRate, lowLatency, error);
    if (source->device == nullptr)
        return {};

    source->device->start (source.get());
    return source;
}

bool DeviceInputSource::isHealthy() const
{
    return device != nullptr && device->isPlaying() && ! errored.load() && watchdog.alive();
}

DeviceInputSource::~DeviceInputSource()
{
    if (device != nullptr)
    {
        device->stop();
        device->close();
    }
}

void DeviceInputSource::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    rate = d->getCurrentSampleRate();
}

void DeviceInputSource::audioDeviceIOCallbackWithContext (const float* const* inputs, int numInputs,
                                                          float* const* outputs, int numOutputs, int numSamples,
                                                          const juce::AudioIODeviceCallbackContext&)
{
    juce::ScopedNoDenormals noDenormals;
    watchdog.beat();

    for (int i = 0; i < numOutputs; ++i)
        if (outputs[i] != nullptr)
            juce::FloatVectorOperations::clear (outputs[i], numSamples);

    if (numInputs > 0)
        bridge.write (inputs, juce::jmin (numInputs, 2), numSamples, rate);
}

//==============================================================================
std::unique_ptr<AppLoopbackSource> AppLoopbackSource::open (uint32_t pid, bool lowLatency, juce::String& error)
{
    std::unique_ptr<AppLoopbackSource> source (new AppLoopbackSource());
    source->pid = pid;
    source->bridge.setLowLatency (lowLatency);

    std::string err;
    if (! source->capture.start (pid, source->bridge, err, lowLatency))
    {
        error = juce::String (err);
        return {};
    }
    return source;
}

std::unique_ptr<DesktopLoopbackSource> DesktopLoopbackSource::open (bool lowLatency, juce::String& error)
{
    std::unique_ptr<DesktopLoopbackSource> source (new DesktopLoopbackSource());
    source->bridge.setLowLatency (lowLatency);

    std::string err;
    if (! source->capture.startDesktopExcludeSelf (source->bridge, err, lowLatency))
    {
        error = juce::String (err);
        return {};
    }
    return source;
}

std::unique_ptr<DeviceLoopbackSource> DeviceLoopbackSource::open (const juce::String& endpointId, bool lowLatency, juce::String& error)
{
    std::unique_ptr<DeviceLoopbackSource> source (new DeviceLoopbackSource());
    source->bridge.setLowLatency (lowLatency);

    std::string err;
    if (! source->capture.startDevice (endpointId.toWideCharPointer(), source->bridge, err, lowLatency))
    {
        error = juce::String (err);
        return nullptr;
    }
    return source;
}

//==============================================================================
std::unique_ptr<DeviceOutputSink> DeviceOutputSink::open (juce::AudioIODeviceType* exclusiveType,
                                                          juce::AudioIODeviceType* lowLatType,
                                                          juce::AudioIODeviceType& sharedType,
                                                          const juce::String& name,
                                                          double preferredRate, bool lowLatency,
                                                          juce::String& error, double seedRatio,
                                                          bool useDefaultBuffer)
{
    std::unique_ptr<DeviceOutputSink> sink (new DeviceOutputSink());
    if (isVirtualCableDeviceName (name))
        sink->bridge.prepareCableOutput();
    sink->bridge.seedRateRatio (seedRatio);
    if (exclusiveType != nullptr)   // in use or format refused: shared mode below
    {
        juce::String exErr;
        sink->device = openSingleWindowsDevice (*exclusiveType, name, {}, preferredRate, ! useDefaultBuffer, exErr);
        sink->exclusive = sink->device != nullptr;
    }
    // A steady hardware callback with a small buffer: the bridge can keep tight headroom too.
    sink->bridge.setLowLatency (lowLatency || sink->exclusive);
    if (sink->device == nullptr)
        sink->device = openWindowsDevice (lowLatType, sharedType, name, {}, preferredRate, lowLatency, error);
    if (sink->device == nullptr)
        return {};

    sink->device->start (sink.get());
    if (useDefaultBuffer)
        sink->startup.cancelRetry();
    return sink;
}

bool DeviceOutputSink::isHealthy() const
{
    return device != nullptr && device->isPlaying() && ! errored.load() && watchdog.alive();
}

DeviceOutputSink::~DeviceOutputSink()
{
    if (device != nullptr)
    {
        device->stop();
        device->close();
    }
}

void DeviceOutputSink::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    rate = d->getCurrentSampleRate();
    if (exclusive)
        startup.start (rate, d->getCurrentBufferSizeSamples(), d->getDefaultBufferSize(), juce::Time::getMillisecondCounter());
    temp.setSize (2, juce::jmax (4096, d->getCurrentBufferSizeSamples() * 4));
}

void DeviceOutputSink::audioDeviceIOCallbackWithContext (const float* const*, int,
                                                         float* const* outputs, int numOutputs, int numSamples,
                                                         const juce::AudioIODeviceCallbackContext&)
{
    juce::ScopedNoDenormals noDenormals;
    watchdog.beat();
    if (exclusive)
        startup.observe (numSamples, watchdog.lastBeatMs.load (std::memory_order_relaxed));

    for (int i = 0; i < numOutputs; ++i)
        if (outputs[i] != nullptr)
            juce::FloatVectorOperations::clear (outputs[i], numSamples);

    if (numOutputs == 0 || numSamples > temp.getNumSamples())
        return;

    auto* l = temp.getWritePointer (0);
    auto* r = temp.getWritePointer (1);
    bridge.read (l, r, numSamples, rate);

    if (numOutputs >= 2 && outputs[0] != nullptr && outputs[1] != nullptr)
    {
        juce::FloatVectorOperations::copy (outputs[0], l, numSamples);
        juce::FloatVectorOperations::copy (outputs[1], r, numSamples);
    }
    else if (outputs[0] != nullptr)   // mono device
    {
        juce::FloatVectorOperations::copyWithMultiply (outputs[0], l, 0.5f, numSamples);
        juce::FloatVectorOperations::addWithMultiply (outputs[0], r, 0.5f, numSamples);
    }
}
