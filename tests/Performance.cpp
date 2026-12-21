// Local Release diagnostic. Use --quick to skip paced callback runs.
#include <JuceHeader.h>
#include "app/AppSettings.h"
#include "app/Session.h"
#include "app/RemoteCommands.h"
#include "engine/MixerEngine.h"
#include "creator/StreamResolver.h"
#include <cstdio>
#include <memory>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <avrt.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
 #define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

using Clock = std::chrono::steady_clock;
// Match JUCE's WASAPI thread class for an optional paced comparison. Only
// the measurement loop runs at this priority, sleeping between callbacks.
struct AudioPacer
{
    HANDLE timer = nullptr, task = nullptr;

    explicit AudioPacer (bool enabled)
    {
        if (! enabled)
            return;
        timer = CreateWaitableTimerExW (nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        DWORD index = 0;
        if (timer)
            task = AvSetMmThreadCharacteristicsW (L"Pro Audio", &index);
        if (! task || ! AvSetMmThreadPriority (task, AVRT_PRIORITY_NORMAL))
        {
            std::fprintf (stderr, "Audio thread scheduling unavailable (%lu)\\n", GetLastError());
            std::exit (2);
        }
    }

    ~AudioPacer()
    {
        if (task) AvRevertMmThreadCharacteristics (task);
        if (timer) CloseHandle (timer);
    }

    void waitUntil (Clock::time_point next) const
    {
        if (timer)
        {
            const auto us = std::chrono::duration_cast<std::chrono::microseconds> (next - Clock::now()).count();
            if (us > 200)
            {
                LARGE_INTEGER due {};
                due.QuadPart = -10 * (us - 200);
                if (SetWaitableTimer (timer, &due, 0, nullptr, nullptr, FALSE))
                    WaitForSingleObject (timer, INFINITE);
            }
        }
        while (Clock::now() < next)
            _mm_pause();
    }
};

// Process time includes worker threads. Divide by rendered audio duration
// for CPU cost in single-core equivalents, independent of wall clock pacing.
static double cpuUs()
{
    FILETIME created {}, ended {}, kernel {}, user {};
    if (! GetProcessTimes (GetCurrentProcess(), &created, &ended, &kernel, &user)) return 0;
    auto micros = [] (FILETIME t) { return (t.dwHighDateTime * 4294967296.0 + t.dwLowDateTime) / 10.0; };
    return micros (kernel) + micros (user);
}

static void timing (int n, int strips, int heavy, int buses, int iterations, bool paced,
                    int rate = 48000, bool reference = false, bool audioThread = false)
{
    auto engine = std::make_unique<MixerEngine>();
    auto &e = *engine;
    for (int b = 0; b < kNumBuses; ++b)
    {
        e.getBus (b).active.store (b < buses);
        if (b < buses)
            e.setBusMainPair (b, b);
    }
    for (int s = 0; s < kNumStrips; ++s)
    {
        auto &st = e.getStrip (s);
        st.active.store (s < strips);
        if (s >= strips)
            continue;
        e.setStripSourceMain (s, 0);
        st.fx.eqOn.store (s < heavy);
        st.fx.compOn.store (s < heavy);
        st.fx.gateOn.store (s < heavy);
        for (int b = 0; b < kNumBuses; ++b)
            st.busOn[b].store (b < buses);
    }
    e.prepareOffline (rate, n);
    juce::AudioBuffer<float> inputs (1, n), outputs (2 * buses, n);
    for (int i = 0; i < n; ++i)
        inputs.setSample (0, i, 0.06f * std::sin (juce::MathConstants<float>::twoPi * i / n));
    struct Sample
    {
        MixerEngine::OfflineTiming pool;
        double work = 0, slip = 0;
        ULONG64 cycles = 0;
    };
    std::vector<Sample> samples (iterations);
    auto call = [&] (Sample& sample)
    {
        e.processOfflineBlock (inputs.getArrayOfReadPointers(), 1, outputs.getArrayOfWritePointers(),
                               2 * buses, n, &sample.pool, reference);
    };
    Sample warmUp;
    for (int j = 0; j < 500; ++j)
        call (warmUp);

    const double period = 1e6 * n / rate;
    const auto tick = std::chrono::duration_cast<Clock::duration> (std::chrono::duration<double> ((double) n / rate));
    int skipped = 0;
    const double beforeCpu = cpuUs();
    {
        AudioPacer pacer (audioThread);
        auto next = Clock::now();
        for (auto& sample : samples)
        {
            if (paced)
                pacer.waitUntil (next);

            ULONG64 before = 0, after = 0;
            QueryThreadCycleTime (GetCurrentThread(), &before);
            const auto a = Clock::now();
            call (sample);
            const auto b = Clock::now();
            QueryThreadCycleTime (GetCurrentThread(), &after);
            sample.work = std::chrono::duration<double, std::micro> (b - a).count();
            sample.cycles = after - before;
            if (paced)
            {
                sample.slip = std::chrono::duration<double, std::micro> (a - next).count();
                next += tick;
                // Preserve the original cadence, without issuing a burst after a stall.
                if (next < b)
                {
                    const auto lost = 1 + (b - next) / tick;
                    skipped += (int) lost;
                    next += tick * lost;
                }
            }
        }
    }

    const double cpu = 100.0 * (cpuUs() - beforeCpu) / (iterations * period);
    std::vector<double> work, wait, slip;
    std::vector<ULONG64> cycles;
    int over = 0, late = 0, parks = 0, workers = 0;
    const Sample* worst = &samples.front();
    for (const auto& s : samples)
    {
        if (s.work > worst->work)
            worst = &s;
        work.push_back (s.work);
        wait.push_back (s.pool.waitUs);
        slip.push_back (s.slip);
        cycles.push_back (s.cycles);
        parks += s.pool.parks;
        workers += s.pool.workers;
        over += s.work > period;
        if (s.work + s.slip > period && ++late <= 5)
            printf ("miss frames=%d processed=%d work=%.2f slip=%.2f wait=%.2f parks=%d cycles=%llu\n",
                    n, heavy, s.work, s.slip, s.pool.waitUs, s.pool.parks, s.cycles);
    }
    std::sort (work.begin(), work.end());
    std::sort (wait.begin(), wait.end());
    std::sort (slip.begin(), slip.end());
    std::sort (cycles.begin(), cycles.end());
    printf ("%s frames=%d strips=%d processed=%d buses=%d iters=%d p50=%.2f p99=%.2f p999=%.2f max=%.2f over=%d "
            "magnitude=%.5f rate=%d reference=%d workers=%d parks=%d wait99=%.2f waitMax=%.2f cycles50=%llu "
            "slip99=%.2f slipMax=%.2f late=%d skipped=%d mmcss=%d cyclesAtMax=%llu waitAtMax=%.2f cpuPct=%.3f\n",
            paced ? "paced" : "burst", n, strips, heavy, buses, iterations, work[iterations / 2],
            work[iterations * 99 / 100], work[iterations * 999 / 1000], work.back(), over,
            outputs.getMagnitude (0, 0, n), rate, (int) reference, workers, parks, wait[iterations * 99 / 100],
            wait.back(), cycles[iterations / 2], slip[iterations * 99 / 100], slip.back(), late, skipped, (int) audioThread,
            worst->cycles, worst->pool.waitUs, cpu);
    fflush (stdout);
}

static void bridgeAudit()
{
    for (int spike : {128, 1024, 1152})
    {
        ClockBridge c (32768, true);
        float l[1152] = {}, r[1152] = {}, d[1152] = {};
        const float *data[] = {d, d};
        for (int i = 0; i < 13000; ++i)
        {
            int n = i == 4000 ? spike : 128;
            c.write (data, 2, n, 48000);
            for (int j = 0; j < n; j += 128)
                c.read (l, r, 128, 48000);
        }
        printf ("ClockBridge peakPacket=%d normal=128 targetMs=%.3f\n", spike, c.getDelayMs());
    }
}

static void libraryAudit (int count, int trials = 5)
{
    auto engine = std::make_unique<MixerEngine>();
    auto &e = *engine;
    auto &mp = e.getMediaPlayer();
    std::vector<MediaPlayer::Track> lib;
    MediaPlayer::Playlist pl;
    pl.name = "Playlist";
    pl.id = "custom";
    for (int i = 0; i < count; ++i)
    {
        auto &t = lib.emplace_back();
        t.id = "id" + juce::String (100000 + i);
        t.durationSec = 210;
        t.bpm = 90;
        t.title = "Test track " + juce::String (i);
        t.artist = "Artist";
        t.file = AppSettings::getLogFolder().getChildFile (t.id + ".wav");
        t.minPeaks.resize (1024);
        t.maxPeaks.resize (1024);
        pl.trackIds.push_back (t.id);
    }
    mp.restoreState (std::move (lib), {pl}, {}, pl.id, {});
    std::vector<double> state, enqueue, list;
    RemoteMediaCache cache;
    size_t len = 0, rows = 0;
    for (int j = 0; j <= trials; ++j)
    {
        const auto a = Clock::now();
        {
            auto items = mp.getTracksForPlaylist (pl.id);
            rows = items.size();
        }
        const auto b = Clock::now();
        {
            auto s1 = remoteStateJson (e, true, &cache);
            auto s2 = remoteStateJson (e, false, &cache);
            len = s1.getNumBytesAsUTF8() + s2.getNumBytesAsUTF8();
        }
        const auto c = Clock::now();
        Session::save (e, true);
        const auto d = Clock::now();
        Session::flush();
        if (j)
        {
            list.push_back (std::chrono::duration<double, std::milli> (b - a).count());
            state.push_back (std::chrono::duration<double, std::milli> (c - b).count());
            enqueue.push_back (std::chrono::duration<double, std::milli> (d - c).count());
        }
    }
    for (auto v : {&state, &enqueue, &list})
        std::sort (v->begin(), v->end());
    const auto mid = (size_t) trials / 2;
    printf ("Library n=%d returned=%zu listMs=%.3f remoteTwoJsonMs=%.3f combinedBytes=%zu enqueueSessionMs=%.3f trials=%d\n",
            count, rows, list[mid], state[mid], len, enqueue[mid], trials);
    if (trials == 100)
        printf ("Library tails n=%d listP95Ms=%.3f listP99Ms=%.3f remoteP95Ms=%.3f remoteP99Ms=%.3f "
                "enqueueP95Ms=%.3f enqueueP99Ms=%.3f\n",
                count, list[94], list[98], state[94], state[98], enqueue[94], enqueue[98]);
    fflush (stdout);
}
struct GainOrNanPlugin : juce::AudioPluginInstance
{
    explicit GainOrNanPlugin (float g, bool emitNan = false) : gain (g), nan (emitNan) {}
    float gain = 1.0f;
    bool nan = false;
    void fillInPluginDescription (juce::PluginDescription &d) const override { d.name = "GainOrNan"; }
    const juce::String getName() const override { return "GainOrNan"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float> &buf, juce::MidiBuffer &) override
    {
        if (nan)
        {
            buf.setSample (0, 0, std::numeric_limits<float>::quiet_NaN());
            return;
        }
        buf.applyGain (gain);
    }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor *createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String &) override {}
    void getStateInformation (juce::MemoryBlock &) override {}
    void setStateInformation (const void *, int) override {}
};

struct DelayProbe : GainOrNanPlugin
{
    DelayLine d;
    DelayProbe() : GainOrNanPlugin (1.0f) {}
    void prepareToPlay (double, int) override
    {
        d.prepare (256);
        setLatencySamples (256);
    }
    void processBlock (juce::AudioBuffer<float> &buf, juce::MidiBuffer &) override
    {
        d.process (buf.getWritePointer (0), buf.getWritePointer (1), buf.getNumSamples(), 256);
    }
};
static void insertsAudit()
{
    for (int n : {64, 128})
        for (int count : {1, 6})
        {
            PluginChain chain;
            chain.prepare (48000, n);
            for (int i = 0; i < count; ++i)
                chain.installPlugin (i, std::make_unique<GainOrNanPlugin> (1.f));
            for (float mix : {1.f, 0.99f})
            {
                for (int i = 0; i < count; ++i)
                    chain.slotMix[i].store (mix);
                float l[128], r[128];
                std::fill_n (l, n, .1f);
                std::fill_n (r, n, .1f);
                std::vector<double> samples;
                for (int it = 0; it < 3100; ++it)
                {
                    int latency = 0;
                    const auto a = Clock::now();
                    chain.process (l, r, n, latency);
                    const auto us = std::chrono::duration<double, std::micro> (Clock::now() - a).count();
                    if (it >= 100)
                        samples.push_back (us);
                }
                std::sort (samples.begin(), samples.end());
                printf ("Chain frames=%d slots=%d mix=%.2f medianUs=%.3f p99Us=%.3f output=%.4f\n", n, count, mix,
                        samples[1500], samples[2970], l[32]);
            }
        }
    PluginChain chain;
    chain.prepare (48000, 128);
    chain.installPlugin (0, std::make_unique<DelayProbe>());
    float l[128], r[128];
    for (int i = 0; i < 19; ++i)
    {
        int latency = 0;
        std::fill_n (l, 128, .1f);
        std::fill_n (r, 128, .1f);
        if (i == 6)
            chain.slotMix[0].store (.5f);
        if (i == 10)
            chain.slotMix[0].store (1.f);
        if (i == 13)
            chain.slotBypass[0].store (true);
        chain.process (l, r, 128, latency);
        if (i >= 5)
            printf ("Constant input=0.1 block=%d mix=%.1f bypass=%d latency=%d midpoint=%.6f\n", i,
                    chain.slotMix[0].load(), (int)chain.slotBypass[0].load(), latency, l[64]);
    }
}

int deviceStability (const juce::StringArray&);

int main (int argc, char **argv)
{
    if (! AppSettings::useTemporaryProfile())
        return 2;
    juce::ScopedJuceInitialiser_GUI init;
    StreamResolver::setOffline (true);
    const auto mode = argc > 1 ? juce::String (argv[1]) : juce::String();
    const juce::StringArray args (argv, argc);
    if (mode == "--device") return deviceStability (args);
    const bool mmcss = args.contains ("--audio-thread");
    if (mode == "--regression")
    {
        // Repeat on the same worker so an isolated scheduler stall does not
        // dominate the comparison. The app suite also checks this impulse.
        for (int i = 0; i < 3; ++i)
            timing (128, 4, 2, 3, 4096, false);
        auto e = std::make_unique<MixerEngine>();
        e->setBusMainPair (0, 0);
        e->setStripSourceMain (0, 0);
        e->getStrip (0).busOn[0].store (true);
        auto& bus = e->getBus (0);
        bus.fx.compOn.store (true);
        bus.fx.compLookaheadMs.store (5.0f);
        bus.tpLimitOn.store (true);
        e->prepareOffline (48000, 128);
        juce::AudioBuffer<float> in (1, 128), out (2, 128);
        int first = -1;
        for (int block = -90; block < 4; ++block)
        {
            in.clear();
            if (block == 0) in.setSample (0, 0, 0.05f);
            e->processOfflineBlock (in.getArrayOfReadPointers(), 1, out.getArrayOfWritePointers(), 2, 128);
            for (int i = 0; block >= 0 && first < 0 && i < 128; ++i)
                if (std::abs (out.getSample (0, i)) > 1.0e-6f) first = block * 128 + i;
        }
        printf ("impulseFrames=%d\n", first);
        return first == bus.processingDelaySamples (48000) ? 0 : 1;
    }
    if (mode == "--soak")
    {
        // 30 minutes of signal per mix, rendered as fast as possible.
        for (int heavy : { 1, 2, 8 })
            timing (64, heavy == 8 ? 8 : 4, heavy, heavy == 8 ? 8 : 3, 30 * 60 * 750, false);
        return 0;
    }
    if (mode == "--compare")
    {
        const int n = args.contains ("--256") ? 256 : args.contains ("--128") ? 128 : 64;
        const int rate = args.contains ("--44100") ? 44100 : 48000;
        for (int heavy : { 1, 2, 8 })
            for (bool reference : { ! args.contains ("--reverse"), args.contains ("--reverse") })
                timing (n, heavy == 8 ? 8 : 4, heavy, heavy == 8 ? 8 : 3, 5000, true, rate, reference, mmcss);
        return 0;
    }
    if (mode == "--matrix")
    {
        for (int rate : { 44100, 48000 })
            for (int n : { 64, 128, 256 })
                for (int heavy : { 1, 2, 8 })
                    timing (n, heavy == 8 ? 8 : 4, heavy, heavy == 8 ? 8 : 3, 2000, true, rate, false, mmcss);
        return 0;
    }
    bridgeAudit();
    insertsAudit();
    for (int i : {0, 100, 1000, 3000})
        libraryAudit (i);
    if (mode == "--quick")
        return 0;
    for (int n : {64, 128})
    {
        timing (n, 1, 0, 1, 10000, 0);
        timing (n, 4, 1, 3, 10000, 0);
        timing (n, 4, 2, 3, 10000, 0);
        timing (n, 8, 8, 8, 10000, 0);
        timing (n, 4, 1, 3, 2000, 1);
        timing (n, 4, 2, 3, 2000, 1);
        timing (n, 8, 8, 8, 2000, 1);
    }

    libraryAudit (3000, 100);
    if (auto error = Session::takeError(); error.isNotEmpty())
    {
        std::fprintf (stderr, "%s\n", error.toRawUTF8());
        return 1;
    }
    return 0;
}
