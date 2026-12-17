#pragma once

#include <JuceHeader.h>
#include "engine/AppCapture.h"
#include "engine/ClockBridge.h"

// Names used by common virtual-cable drivers (VB-Audio Virtual Cable, VoiceMeeter, VAC, etc.).
inline bool isVirtualCableDeviceName (const juce::String& deviceName)
{
    const auto n = deviceName.toLowerCase();
    return n.contains ("cable") || n.contains ("vb-audio") || n.contains ("voicemeeter") || n.contains ("virtual");
}

// Audio that arrives on a different clock than the main device: a second Windows
// input device, or one app's audio. The main callback pulls it through `bridge`.
class ExternalSource
{
public:
    virtual ~ExternalSource() = default;

    // False once the device/capture has died (unplugged, stopped, stalled, stream invalidated).
    // The engine then drops it and reconnects when possible.
    virtual bool isHealthy() const = 0;
    virtual uint32_t capturedAppPid() const noexcept { return 0; }

    ClockBridge bridge;
};

// Watchdog for a device callback: healthy while callbacks keep arriving.
struct CallbackWatchdog
{
    void beat() noexcept { lastBeatMs.store (juce::Time::getMillisecondCounter(), std::memory_order_relaxed); }
    bool alive (juce::uint32 timeoutMs = 1500) const noexcept
    {
        const auto last = lastBeatMs.load (std::memory_order_relaxed);
        return juce::Time::getMillisecondCounter() - last < timeoutMs;
    }
    std::atomic<juce::uint32> lastBeatMs { juce::Time::getMillisecondCounter() };
};

// Some exclusive WASAPI endpoints accept a small period, report "playing"
// and then deliver a fraction of the requested frames. A heartbeat alone
// cannot tell this apart from a working device. Only check at startup.
class ExclusiveStartup
{
public:
    void start (double rate, int actual, int preferred, juce::uint32 now) noexcept
    {
        expected = actual > 0 && actual < preferred ? rate : 0;
        window = now;
        frames = slowWindows = 0;
        stalled.store (false);
        cancelled.store (false);
    }

    void observe (int n, juce::uint32 now) noexcept
    {
        if (expected <= 0) return;
        frames += n;
        const auto elapsed = now - window;
        if (elapsed < 950) return;

        // Even a sustained 4% shortfall drains the downstream ASIO ring.
        if (elapsed > 3000 || frames >= 0.98 * expected * elapsed / 1000.0)
            expected = 0;
        else if (++slowWindows == 2)
        {
            expected = 0;
            stalled.store (true, std::memory_order_release);
        }
        window = now;
        frames = 0;
    }

    bool watching() const noexcept { return expected > 0; } // callback thread only
    bool takeRetry() noexcept { return stalled.exchange (false) && ! cancelled.load(); }
    void cancelRetry() noexcept { cancelled.store (true); }
    bool needsDefault() const noexcept { return stalled.load (std::memory_order_acquire) && ! cancelled.load(); }

private:
    double expected = 0;
    juce::uint32 window = 0;
    int frames = 0, slowWindows = 0;
    std::atomic<bool> stalled { false }, cancelled { false };
};

// A Windows (WASAPI IAudioClient3 low-latency or shared fallback) input device used by one strip.
class DeviceInputSource : public ExternalSource, private juce::AudioIODeviceCallback
{
public:
    static std::unique_ptr<DeviceInputSource> open (juce::AudioIODeviceType* lowLatType,
                                                    juce::AudioIODeviceType& sharedType,
                                                    const juce::String& deviceName,
                                                    double preferredRate, bool lowLatency,
                                                    juce::String& error);
    ~DeviceInputSource() override;

    bool isHealthy() const override;

private:
    DeviceInputSource() = default;
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void audioDeviceError (const juce::String&) override { errored = true; }

    std::unique_ptr<juce::AudioIODevice> device;
    double rate = 48000.0;
    CallbackWatchdog watchdog;
    std::atomic<bool> errored { false };
};

// One app's audio, via process loopback.
class AppLoopbackSource : public ExternalSource
{
public:
    static std::unique_ptr<AppLoopbackSource> open (uint32_t pid, bool lowLatency, juce::String& error);
    ~AppLoopbackSource() override { capture.stop(); }

    uint32_t capturedAppPid() const noexcept override { return pid; }
    bool isHealthy() const override { return ! capture.hasFailed(); }

private:
    AppLoopbackSource() = default;
    AppCapture capture;
    uint32_t pid = 0;
};

// All desktop apps except OpenMix itself, via PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE.
class DesktopLoopbackSource : public ExternalSource
{
public:
    static std::unique_ptr<DesktopLoopbackSource> open (bool lowLatency, juce::String& error);
    ~DesktopLoopbackSource() override { capture.stop(); }

    bool isHealthy() const override { return ! capture.hasFailed(); }

private:
    DesktopLoopbackSource() = default;
    AppCapture capture;
};

// Everything one Windows output device plays (WASAPI device loopback), no virtual cable needed.
class DeviceLoopbackSource : public ExternalSource
{
public:
    static std::unique_ptr<DeviceLoopbackSource> open (const juce::String& endpointId, bool lowLatency, juce::String& error);
    ~DeviceLoopbackSource() override { capture.stop(); }

    bool isHealthy() const override { return ! capture.hasFailed(); }

private:
    DeviceLoopbackSource() = default;
    AppCapture capture;
};

// A Windows (WASAPI IAudioClient3 low-latency or shared fallback) output device fed by one bus.
class DeviceOutputSink : private juce::AudioIODeviceCallback
{
public:
    // exclusiveType (may be null) is tried first; then low-latency or standard shared mode.
    static std::unique_ptr<DeviceOutputSink> open (juce::AudioIODeviceType* exclusiveType,
                                                   juce::AudioIODeviceType* lowLatType,
                                                   juce::AudioIODeviceType& sharedType,
                                                   const juce::String& deviceName,
                                                   double preferredRate, bool lowLatency,
                                                   juce::String& error, double seedRatio = 1.0,
                                                   bool useDefaultBuffer = false);
    ~DeviceOutputSink() override;

    bool isHealthy() const;
    bool isExclusive() const noexcept { return exclusive; }
    bool needsDefaultBuffer() const noexcept { return startup.needsDefault(); }
    ClockBridge bridge;

private:
    DeviceOutputSink() = default;
    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}
    void audioDeviceError (const juce::String&) override { errored = true; }

    std::unique_ptr<juce::AudioIODevice> device;
    CallbackWatchdog watchdog;
    std::atomic<bool> errored { false };
    juce::AudioBuffer<float> temp;
    double rate = 48000.0;
    bool exclusive = false;
    ExclusiveStartup startup;
};
