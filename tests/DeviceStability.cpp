// Opt-in test: run a real, silent WASAPI output and attach a private ASIO host.
// Never route a physical input or any of the synthetic test signal to the endpoint.
#include <JuceHeader.h>
#include "app/AppSettings.h"
#include "engine/MixerEngine.h"
#include "../driver/OpenMixASIO/OpenMixAsio.cpp"

namespace
{
    using Clock = std::chrono::steady_clock;
    using Us = std::chrono::duration<double, std::micro>;

    struct Stats
    {
        explicit Stats (double periodUs) : period (periodUs) {}
        const double period;
        Clock::time_point last {};
        int count = 0, slow = 0, gaps = 0, bursts = 0;
        double longest = 0, peakGap = 0;
        std::array<int, 8192> histogram {};
        ULONG64 cyclesAtMax = 0, lastCycles = 0, cyclesAtGap = 0;
        DWORD previousCpu = 0;
        int migratedGaps = 0;

        void add (Clock::time_point start, double work, ULONG64 before, ULONG64 after)
        {
            const auto cpu = GetCurrentProcessorNumber();
            if (count++ > 0)
            {
                const auto gap = Us (start - last).count();
                if (gap > peakGap)
                {
                    peakGap = gap;
                    cyclesAtGap = before - lastCycles;
                }
                gaps += gap > period * 1.5;
                migratedGaps += gap > period * 1.5 && previousCpu != cpu;
                bursts += gap < period * 0.5;
            }
            last = start;
            previousCpu = cpu;
            lastCycles = before;
            if (work > longest)
            {
                longest = work;
                cyclesAtMax = after - before;
            }
            slow += work > period;
            ++histogram[(size_t) std::min (8191.0, work)];
        }

        int percentile (double p) const
        {
            int sum = 0;
            for (size_t i = 0; i < histogram.size(); ++i)
                if ((sum += histogram[i]) >= count * p)
                    return (int) i;
            return 8191;
        }

        void report (const char* label) const
        {
            printf ("%s blocks=%d budgetUs=%.2f workP99Us=%d workP999Us=%d workMaxUs=%.2f cyclesAtMax=%llu over=%d gapMaxUs=%.2f gaps=%d bursts=%d migratedGaps=%d cyclesAtGap=%llu\n",
                    label, count, period, percentile (0.99), percentile (0.999), longest,
                    cyclesAtMax, slow, peakGap, gaps, bursts, migratedGaps, cyclesAtGap);
        }
    };

    struct Render final : juce::AudioIODeviceCallback
    {
        MixerEngine engine;
        const int frames, deviceFrames;
        const double rate;
        const bool hostDriven;
        ClockBridge bridge { 32768, true };
        juce::AudioBuffer<float> scratch;
        juce::AudioBuffer<float> input, output;
        Stats stats;
        std::atomic<bool> error { false };
        CallbackWatchdog heartbeat;
        int invalid = 0, emptyRead = 0;
        bool received = false;
        int firstUnder = -1;
        float fillAtUnder = 0, targetAtUnder = 0, ratioAtUnder = 0;
        double gapAtUnder = 0;

        Render (double hz, int n, int actual, bool fromHost)
            : frames (n), deviceFrames (actual), rate (hz), hostDriven (fromHost),
              scratch (2, actual), input (1, n), output (2 * kNumBuses, n), stats (1.e6 * actual / hz)
        {
            for (int b = 0; b < kNumBuses; ++b)
            {
                engine.getBus (b).active.store (true);
                engine.setBusMainPair (b, b);
            }
            for (int i = 0; i < kNumStrips; ++i)
            {
                auto& strip = engine.getStrip (i);
                strip.active.store (i < 8);
                engine.setStripSourceMain (i, 0);
                strip.fx.eqOn.store (true);
                strip.fx.gateOn.store (true);
                strip.fx.compOn.store (true);
                for (int b = 0; b < kNumBuses; ++b)
                    strip.busOn[b].store (true);
            }
            for (int i = 0; i < n; ++i)
                input.setSample (0, i, 0.04f * std::sin (juce::MathConstants<float>::twoPi * i / 48));
            engine.prepareOffline (rate, n);
        }

        void mix()
        {
            engine.processOfflineBlock (input.getArrayOfReadPointers(), 1, output.getArrayOfWritePointers(),
                                        output.getNumChannels(), frames);
            invalid += ! (output.getMagnitude (0, frames) > 0);
            if (hostDriven)
                bridge.write (output.getArrayOfReadPointers(), 2, frames, rate);
        }

        void audioDeviceAboutToStart (juce::AudioIODevice*) override { heartbeat.beat(); }
        void audioDeviceStopped() override {}
        void audioDeviceError (const juce::String&) override { error = true; }

        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int channels,
                                               int n, const juce::AudioIODeviceCallbackContext&) override
        {
            const auto start = Clock::now();
            ULONG64 a = 0, b = 0;
            QueryThreadCycleTime (GetCurrentThread(), &a);
            for (int ch = 0; ch < channels; ++ch)
                if (out[ch]) std::fill_n (out[ch], n, 0.0f);
            heartbeat.beat();
            if (n != deviceFrames)
            {
                error = true;
                return;
            }
            if (hostDriven)
            {
                bridge.read (scratch.getWritePointer (0), scratch.getWritePointer (1), n, rate);
                if (firstUnder < 0 && bridge.underruns.load (std::memory_order_relaxed) > 0)
                {
                    firstUnder = stats.count;
                    gapAtUnder = Us (start - stats.last).count();
                    fillAtUnder = bridge.getFillMs();
                    targetAtUnder = bridge.getDelayMs();
                    ratioAtUnder = bridge.getAppliedRatio();
                }
                if (scratch.getMagnitude (0, n) > 0) received = true;
                else if (received) ++emptyRead;
            }
            else
                mix();
            const auto end = Clock::now();
            QueryThreadCycleTime (GetCurrentThread(), &b);
            stats.add (start, Us (end - start).count(), a, b);
        }
    };

    struct Host
    {
        static inline Host* current = nullptr;
        Render* renderer = nullptr;
        ASIOBufferInfo channels[12] {};
        Stats stats;
        int frames, silent = 0, longestSilence = 0, silence = 0;
        explicit Host (int n, double rate) : stats (1.e6 * n / rate), frames (n)
        {
            for (int i = 0; i < 12; ++i)
            {
                channels[i].isInput = i < 8;
                channels[i].channelNum = i < 8 ? i : i - 8;
            }
        }

        static void __cdecl process (long index, ASIOBool)
        {
            auto& h = *current;
            const auto start = Clock::now();
            ULONG64 a = 0, b = 0;
            QueryThreadCycleTime (GetCurrentThread(), &a);
            if (h.renderer) h.renderer->mix();
            bool missing = false;
            for (int ch = 0; ch < 8; ++ch)
            {
                const auto* p = (const int32_t*) h.channels[ch].buffers[index];
                missing |= std::all_of (p, p + h.frames, [] (int32_t v) { return v == 0; });
            }
            for (int ch = 8; ch < 12; ++ch)
                std::fill_n ((int32_t*) h.channels[ch].buffers[index], h.frames, ch * 500000);
            h.silent += missing;
            h.silence = missing ? h.silence + 1 : 0;
            h.longestSilence = std::max (h.longestSilence, h.silence);
            const auto end = Clock::now();
            QueryThreadCycleTime (GetCurrentThread(), &b);
            h.stats.add (start, Us (end - start).count(), a, b);
        }
    };
}

// The normal manager/secondary sink path, including the message-thread retry.
// No live session, input channels, hotkeys or plugins are opened.
static int checkRecovery (const juce::String& name, int rate, int block, int seconds, bool bus, bool interrupt)
{
    struct Counter final : juce::AudioIODeviceCallback
    {
        std::atomic<int> frames { 0 };
        void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
        void audioDeviceStopped() override {}
        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int channels,
                                               int n, const juce::AudioIODeviceCallbackContext&) override
        {
            frames.fetch_add (n, std::memory_order_relaxed);
            for (int ch = 0; ch < channels; ++ch)
                if (out[ch]) std::fill_n (out[ch], n, 0.0f);
        }
    } counter, replacement;
    auto mixer = std::make_unique<MixerEngine>();
    auto& dm = mixer->getDeviceManager();
    if (bus)
    {
        mixer->prepareOffline (rate, block);
        mixer->getBus (0).exclusive = true;
        juce::String error;
        if (! mixer->setBusDevice (0, name, error))
        {
            std::fprintf (stderr, "%s\n", error.toRawUTF8());
            return 2;
        }
    }
    else
    {
        juce::XmlElement setup ("DEVICESETUP");
        setup.setAttribute ("deviceType", interrupt ? "Windows Audio" : "Windows Audio (Exclusive Mode)");
        setup.setAttribute ("audioInputDeviceName", "");
        setup.setAttribute ("audioDeviceInChans", "0");
        setup.setAttribute ("audioOutputDeviceName", name);
        setup.setAttribute ("audioDeviceOutChans", "11");
        setup.setAttribute ("audioDeviceRate", rate);
        setup.setAttribute ("audioDeviceBufferSize", block);
        mixer->start (&setup);
        auto* d = dm.getCurrentAudioDevice();
        if (d == nullptr || d->getName() != name || ! d->getActiveInputChannels().isZero())
            return 2;
        printf ("main requested=%d actual=%d default=%d\n", block, d->getCurrentBufferSizeSamples(), d->getDefaultBufferSize());
    }
    if (! bus) dm.addAudioCallback (&counter);
    auto start = Clock::now();
    const auto readRate = [&] () -> double
    {
        if (bus)
        {
            const auto& sink = mixer->getBus (0).sink;
            return sink ? sink->bridge.measuredReaderRate() : 0;
        }
        return counter.frames.load() * 1.e6 / std::max (1.0, Us (Clock::now() - start).count());
    };
    bool recovered = false;
    for (int s = 1; s <= seconds; ++s)
    {
        juce::Thread::sleep (1000);
        if (s % 2 == 0)
        {
            const auto measured = readRate();
            auto recovery = mixer->recoverExclusiveOutput();
            if (interrupt && s == 2)
            {
                auto* d = dm.getCurrentAudioDevice();
                if (! d || mixer->mainCallbackStalled()) return 2;
                // Keep the device playing while deliberately detaching the mixer.
                d->stop();
                d->start (&replacement);
                recovery = "Mixer callback detached";
            }
            else if (interrupt && mixer->mainCallbackStalled())
            {
                if (recovered || ! replacement.frames.load() || mixer->restartAudioDevices().isNotEmpty())
                    return 1;
                recovered = true;
                recovery = "Stale callback detected. Reopened output";
            }
            if (recovery.isNotEmpty())
            {
                counter.frames.store (0);
                start = Clock::now();
            }
            printf ("elapsed=%d deliveredHz=%.1f currentFrames=%d recovery=%s\n", s, measured,
                    bus && mixer->getBus (0).sink ? mixer->getBus (0).sink->bridge.getReaderBlock() : mixer->getMaxBlockSize(),
                    recovery.toRawUTF8());
            fflush (stdout);
        }
    }
    const auto finalRate = readRate();
    if (! bus) dm.removeAudioCallback (&counter);
    return (interrupt && (! recovered || mixer->mainCallbackStalled()))
        || finalRate < 0.98 * rate || finalRate > 1.02 * rate
        || (bus ? ! mixer->getBus (0).sink
                : dm.getCurrentAudioDevice() == nullptr || ! dm.getCurrentAudioDevice()->isPlaying());
}

int deviceStability (const juce::StringArray& args)
{
    if (args.size() != 8 || ! AppSettings::hasTemporaryProfile())
    {
        std::fprintf (stderr, "--device <shared|exclusive|asio|asio-exclusive|recover-main|recover-bus|recover-callback> <exact output name> <rate> <device frames> <ASIO frames> <seconds>\n");
        return 2;
    }

    const bool hostDriven = args[2] == "asio" || args[2] == "asio-exclusive";
    const bool interrupt = args[2] == "recover-callback";
    const bool recovery = interrupt || args[2] == "recover-main" || args[2] == "recover-bus";
    const bool exclusive = args[2] == "exclusive" || args[2] == "asio-exclusive" || (recovery && ! interrupt);
    const auto name = args[3];
    const int rate = args[4].getIntValue(), block = args[5].getIntValue();
    const int hostBlock = args[6].getIntValue(), seconds = args[7].getIntValue();
    if ((! exclusive && ! recovery && ! hostDriven && args[2] != "shared") || name.isEmpty() || (rate != 48000 && rate != 44100)
        || block < 64 || block > 4096 || hostBlock < 64 || hostBlock > 2048 || seconds < 2 || seconds > 3600)
        return 2;

    using Mode = juce::WASAPIDeviceMode;
    std::unique_ptr<juce::AudioIODeviceType> type (juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (
        exclusive ? Mode::exclusive : Mode::shared));
    type->scanForDevices();
    if (! type->getDeviceNames (false).contains (name)) return 2;
    if (recovery)
        return checkRecovery (name, rate, block, seconds, args[2] == "recover-bus", interrupt);
    std::unique_ptr<juce::AudioIODevice> device (type->createDevice (name, {}));
    if (! device) return 2;
    juce::BigInteger stereo;
    stereo.setRange (0, 2, true);
    const auto error = device->open ({}, stereo, rate, block);
    if (error.isNotEmpty())
    {
        std::fprintf (stderr, "Device open failed: %s\n", error.toRawUTF8());
        return 2;
    }
    const auto actualRate = device->getCurrentSampleRate();
    const int actual = device->getCurrentBufferSizeSamples();
    printf ("WASAPI %s %s requested=%d/%d actual=%.0f/%d outputLatencyFrames=%d ASIO=%d duration=%d\n",
            args[2].toRawUTF8(), name.toRawUTF8(), rate, block, actualRate, actual,
            device->getOutputLatencyInSamples(), hostBlock, seconds);
    fflush (stdout);
    if (actualRate != rate || actual <= 0 || actual > 4096) return 2;

    auto render = std::make_unique<Render> (actualRate, hostDriven ? hostBlock : actual, actual, hostDriven);
    auto host = std::make_unique<Host> (hostBlock, actualRate);
    if (hostDriven)
        host->renderer = render.get();
    Host::current = host.get();
    const auto mapping = "Local\\" + AppSettings::getLogFolder().getFileName();
    OpenMixAsioDriver driver (mapping.toWideCharPointer());
    ASIOCallbacks cb {};
    cb.bufferSwitch = Host::process;
    if (! driver.init (nullptr) || driver.setSampleRate (actualRate) != ASE_OK
        || driver.createBuffers (host->channels, 12, hostBlock, &cb) != ASE_OK) return 2;

    device->start (render.get());
    if (hostDriven)
        render->mix(); // prime capture for the first ASIO callback
    else
        juce::Thread::sleep (250);
    const auto start = Clock::now();
    const bool running = driver.start() == ASE_OK;
    if (running)
        for (int i = 0; i < seconds * 10 && ! render->error.load(); ++i)
        {
            juce::Thread::sleep (100);
            if (! render->heartbeat.alive())
            {
                printf ("WASAPI callback stopped at %.2f s, isPlaying=%d\n",
                        Us (Clock::now() - start).count() / 1.e6, (int) device->isPlaying());
                render->error = true;
            }
        }
    const auto duration = Us (Clock::now() - start).count();
    driver.stop();
    device->stop();
    device->close();
    Host::current = nullptr;
    render->stats.report (hostDriven ? "WASAPI" : "Mixer");
    host->stats.report (hostDriven ? "ASIO+Mixer" : "ASIO");
    const int under = render->bridge.underruns.load(), over = render->bridge.overruns.load();
    if (hostDriven)
        printf ("bridgeUnder=%d bridgeOver=%d delayMs=%.2f received=%d emptyRead=%d\n",
                under, over, render->bridge.getDelayMs(), (int) render->received, render->emptyRead);
    if (render->firstUnder >= 0)
        printf ("firstUnderAt=%.3fs gapUs=%.1f fillMs=%.3f targetMs=%.3f ratio=%.6f\n",
                render->firstUnder * render->stats.period / 1.e6, render->gapAtUnder,
                render->fillAtUnder, render->targetAtUnder, render->ratioAtUnder);
    printf ("emptyMix=%d missingASIO=%d longestMissing=%d deviceError=%d\n",
            render->invalid, host->silent, host->longestSilence, (int) render->error.load());
    return ! running || render->error.load() || render->invalid || host->silent || under || over
        || (hostDriven && (! render->received || render->emptyRead))
        || render->stats.count * render->stats.period < duration * 0.98
        || host->stats.count * host->stats.period < duration * 0.98 ? 1 : 0;
}
