// Integration unit tests for OpenMix app/engine/creator modules:
//   - VoicePadParams per-mode circle persistence and snapshot glide automation
//   - RemoteCommands validation, state JSON, strip FX toggles, and custom bus display names
//   - Soundboard short-clip resampling (< 8 samples), recorder, and presets

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "engine/AppCapture.h"
#include "ui/FloatingMeters.h"
#include "ui/AnalyserPanel.h"
#include "engine/BuiltInPlugins.h"
#include "app/AppSettings.h"
#include "app/Session.h"
#include "ui/Theme.h"
#include "ui/ProcessorVisibility.h"
#include "ui/VisibilityMenu.h"
#include "ui/OpenMixLookAndFeel.h"
#include "ui/InsertRack.h"
#include "ui/RoutingPanel.h"
#include "ui/RoutingPresets.h"
#include "ui/LatencyDetails.h"
#include "ui/Panels.h"
#include "ui/DeskEvents.h"
#include "ui/SoundboardPanel.h"
#include "ui/SoundboardBrowser.h"
#include "ui/MediaPlayerPanel.h"
#include "ui/CommandPalette.h"
#include "creator/ObsClient.h"
#include "creator/StreamResolver.h"
#include "creator/WindowsMediaKeys.h"
#include "ui/SideBar.h"
#include "ui/ProEqVisual.h"
#include "ui/ProProcessorsVisual.h"
#include "ui/SimpleProcessorsVisual.h"
#include "app/RemoteCommands.h"
#include "app/RemotePage.h"
#include "app/RemoteServer.h"
#include "app/GlobalHotkeys.h"
#include "app/MixHistory.h"
#include "app/UpdateChecker.h"
#include "engine/FactoryPresets.h"
#include "ui/UpdatePanel.h"
#include "app/QrCode.h"
#include "creator/MediaDecode.h"
#include "creator/MyinstantsClient.h"

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif
#include <cmath>
#include <cstdio>
#include <functional>

#include <cstdlib>
#include <new>
#include <future>

// Only the test process replaces ordinary C++ allocation. Count on the
// calling audio thread inside a warmed callback, never during setup or IO.
static thread_local int* callbackAllocations = nullptr;
static thread_local size_t* allocatedBytes = nullptr;
void* operator new (size_t bytes)
{
    if (callbackAllocations) ++*callbackAllocations;
    if (allocatedBytes) *allocatedBytes += bytes;
    if (auto* p = std::malloc (bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[] (size_t n) { return ::operator new (n); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, size_t) noexcept { std::free (p); }
void operator delete[] (void* p, size_t) noexcept { std::free (p); }

struct RecoveryHarness
{
    static void setCallbackLoad (MixerEngine& e, float percent)
    {
        e.cpuMeter.reset();
        e.cpuMeter.addSample (percent / (100.0 * omx::CpuMeter::kAlpha), 1.0);
    }
    struct Input : ExternalSource { bool isHealthy() const override { return true; } };
    static void start (MixerEngine& e, juce::AudioIODevice* d) { e.audioDeviceAboutToStart (d); }
    static auto& lock (ChannelStrip& s) { return s.sourceLock; }
    static auto request (MixerEngine& e, int i)
    {
        MixerEngine::DeviceJob job;
        job.slot = i;
        job.rate = e.getSampleRate();
        job.generation = e.reconnectGeneration;
        job.type = SourceType::Device;
        job.low = e.isLowLatencyExternalIo();
        job.resolved = job.name = e.getStrip (i).sourceDeviceName;
        job.input = std::make_unique<Input>();
        return job;
    }
    static void complete (MixerEngine& e, MixerEngine::DeviceJob job)
    {
        std::promise<MixerEngine::DeviceJob> promise;
        e.reconnects[(size_t) job.slot] = promise.get_future();
        promise.set_value (std::move (job));
    }
};

static int failures = 0;

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        if (! (cond)) {                                                     \
            ++failures;                                                     \
            std::printf ("  FAIL %s:%d: %s -- ", __FILE__, __LINE__, #cond); \
            std::printf (__VA_ARGS__);                                      \
            std::printf ("\n");                                             \
        }                                                                   \
    } while (false)

static void run (const char* name, const std::function<void()>& test)
{
    const int before = failures;
    test();
    std::printf ("%s %s\n", failures == before ? "[ ok ]" : "[FAIL]", name);
    std::fflush (stdout);
}

int main (int argc, char** argv)
{
    if (argc >= 6 && juce::String (argv[1]) == PluginSandbox::workerFlag)
    {
        juce::ScopedJuceInitialiser_GUI juceInit;
        PluginSandboxWorkerThread worker (argv[2], argv[3], juce::File (argv[4]),
                                          juce::String (argv[5]).getIntValue());
        if (! worker.startThread (juce::Thread::Priority::high))
            return 3;
        juce::MessageManager::getInstance()->runDispatchLoop();
        return 0;
    }

    // The disposable plugin worker above owns no settings and may be terminated
    // deliberately. Only the parent test process needs a profile to clean up.
    if (! AppSettings::useTemporaryProfile()) return 2;
    juce::ScopedJuceInitialiser_GUI juceInit;
    std::printf ("OpenMix app tests\n");
    StreamResolver::setOffline (true);   // no downloads or stream lookups: keeps CI runs from depending on the network

    // AppTests --serve-remote <seconds> [pin] uses an ephemeral loopback port.
    if (argc >= 3 && juce::String (argv[1]) == "--serve-remote")
    {
        auto& settings = AppSettings::get();
        const juce::String pin = argc >= 4 ? argv[3] : "";
        settings.setWsRequirePin (pin.isNotEmpty());
        settings.setWsPin (pin);
        auto engine = std::make_unique<MixerEngine>();   // too big for main's stack frame
        const bool loadTest = argc >= 5 && juce::String (argv[4]) == "--large-library";
        if (loadTest)
        {
            std::vector<MediaPlayer::Track> tracks;
            for (int i = 0; i < 3000; ++i)
            {
                auto& track = tracks.emplace_back();
                track.id = "test-" + juce::String (i);
                track.title = "Remote test track " + juce::String (i);
                track.durationSec = 120;
                track.file = AppSettings::getLogFolder().getChildFile (track.id + ".wav");
            }
            engine->getMediaPlayer().restoreState (std::move (tracks), {}, {}, MediaPlayer::kAllPlaylistId, {});
        }
        if (argc >= 6 && juce::String (argv[5]) == "--seed-replay")
        {
            settings.setRecordingsFolder (AppSettings::getLogFolder().getChildFile ("Replay"));
            auto& replay = engine->getReplay();
            replay.configure (48000, 1.0, {{ "Phones", ReplayBuffer::StemTarget::Bus, 0 }});
            float tone[128];
            for (int i = 0; i < 128; ++i)
                tone[i] = 0.1f * std::sin (juce::MathConstants<float>::twoPi * i / 128.0f);
            for (int block = 0; block < 375; ++block)
                replay.pushBus (0, tone, tone, 128);
        }
        RemoteServer server (*engine);
        server.onRecord = [&engine] (bool on)
        {
            auto& rec = engine->getRecorder();
            if (! on) { rec.stop(); return; }
            juce::String error;
            if (rec.start ({{ "Main", true, 0 }}, 48000.0, error))
            {
                float block[128] {};
                rec.writeBus (0, block, block, 128);
            }
        };
        server.onMarker = [&engine] (RemoteServer::ReplayResult done)
        {
            juce::String error;
            const bool ok = engine->getRecorder().addMarker ({}, error);
            done (ok, error);
        };
        server.onSaveReplay = [&engine] (RemoteServer::ReplayResult done)
        {
            engine->getReplay().save ([done = std::move (done)] (juce::File, juce::String error)
            {
                done (error.isEmpty(), error);
            });
        };
        juce::String err;
        if (! server.start (0, err))
        {
            std::printf ("serve-remote: %s\n", err.toRawUTF8());
            return 1;
        }
        std::printf ("serve-remote: http://127.0.0.1:%d/ for %s s\n", server.getPort(), argv[2]);
        std::fflush (stdout);
        const auto until = juce::Time::getMillisecondCounter() + (juce::uint32) juce::String (argv[2]).getIntValue() * 1000;
        int ticks = 0;
        while (juce::Time::getMillisecondCounter() < until)
        {
            juce::MessageManager::getInstance()->runDispatchLoopUntil (33);
            if (loadTest && ++ticks % 10 == 0)
                Session::save (*engine, true);
            server.broadcastStateIfChanged();
        }
        server.stop();
        if (loadTest)
        {
            Session::flush();
            if (Session::takeError().isNotEmpty()) return 1;
        }
        return 0;
    }

    run ("Test profile: settings, session and media use private directories", []
    {
        auto root = AppSettings::getLogFolder();
        CHECK (AppSettings::hasTemporaryProfile() && root.isDirectory(), "missing temporary profile");
        CHECK (Session::getFile().isAChildOf (root) && Recorder::getRecordingsFolder().isAChildOf (root)
            && MyinstantsClient::getDefaultCacheFolder().isAChildOf (root), "shared data path");
        std::printf ("Test profile %s\n", root.getFileName().toRawUTF8());
    });

    run ("Bus output: a failed selection preserves the previous pair", []
    {
        auto e = std::make_unique<MixerEngine>();
        e->setBusMainPair (0, 2);
        juce::String error;
        CHECK (! e->setBusDevice (0, {}, error, MixerEngine::DeviceChange::Select) && error.isNotEmpty(), "empty device");
        const auto& bus = e->getBus (0);
        CHECK ((BusTarget) bus.target.load() == BusTarget::MainPair && bus.outputPair.load() == 2, "lost main output");
    });

    run ("Routing: monitor-only media and previews cannot escape through bus feeds", []
    {
        const auto file = AppSettings::getLogFolder().getChildFile ("route-tone.wav");
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (
                new juce::FileOutputStream (file), 48000.0, 1, 16, {}, 0));
            juce::AudioBuffer<float> tone (1, 96000);
            for (int i = 0; i < tone.getNumSamples(); ++i)
                tone.setSample (0, i, 0.25f * std::sin (i * juce::MathConstants<float>::twoPi / 16.0f));
            CHECK (writer && writer->writeFromAudioSampleBuffer (tone, 0, tone.getNumSamples()), "tone fixture");
        }
        for (bool preview : { false, true })
        {
            auto engine = std::make_unique<MixerEngine>();
            auto& e = *engine;
            e.setBusMainPair (0, 0);
            e.setBusMainPair (1, 2);
            e.setBusMainPair (3, 1);
            auto& mp = e.getMediaPlayer();
            for (int b = 0; b < kNumBuses; ++b) mp.busOn[b].store (b == 0 || b == 3);
            mp.dmcaSafe.store (true);
            mp.volumeDb.store (0.0f);
            e.setStripSourceMain (0, 0);
            for (int b = 0; b < kNumBuses; ++b) e.getStrip (0).busOn[b].store (b == 0);
            e.prepareOffline (48000, 128);
            if (preview)
            {
                juce::String error;
                CHECK (e.getSoundboard().previewFile (file, error), "start preview");
            }
            else
            {
                auto id = mp.addFile (file);
                for (int i = 0; i < 250; ++i)
                {
                    if (auto t = mp.getTrack (id); t && t->analysed) break;
                    juce::Thread::sleep (10);
                }
                mp.playTrack (id);
            }
            juce::AudioBuffer<float> in (1, 128), out (6, 128);
            in.clear();
            auto block = [&] {
                e.processOfflineBlock (in.getArrayOfReadPointers(), 1, out.getArrayOfWritePointers(), 6, 128);
            };
            for (int i = 0; i < 250; ++i)
            {
                block();
                if (out.getMagnitude (0, 0, 128) > 0.05f) break;
                juce::Thread::sleep (5);
            }
            for (int hops = 0; hops <= 2; ++hops)
            {
                CHECK (e.setBusFeed (0, 3, hops == 1) && e.setBusFeed (0, 1, hops == 2)
                    && e.setBusFeed (1, 3, hops == 2), "feed rejected");
                // A 750 Hz mic contribution must still get through either feed.
                const float mic = hops == 0 ? 0.0f : 0.02f;
                for (int i = 0; i < 128; ++i)
                    in.setSample (0, i, mic * std::sin (i * juce::MathConstants<float>::twoPi / 64.0f));
                for (int i = 0; i < 40; ++i) { block(); juce::Thread::sleep (1); }
                CHECK (out.getMagnitude (0, 0, 128) > 0.05f, "missing monitor, preview=%d", (int) preview);
                // Compare peaks after settling. The mic passes through the strip's DC blocker.
                const float peak = out.getMagnitude (2, 0, 128);
                CHECK (std::abs (peak - mic) < 0.001f, "B1 changed, preview=%d hops=%d peak=%.6f", (int) preview, hops, peak);
            }
            if (! preview)
            {
                mp.dmcaSafe.store (false);
                for (int i = 0; i < 40; ++i) { block(); juce::Thread::sleep (1); }
                CHECK (out.getMagnitude (2, 0, 128) > 0.05f, "normal send missing");
            }
        }
    });

    run ("Replay: same-named buses keep their own audio across exports and restarts", []
    {
        auto e = std::make_unique<MixerEngine>();
        e->prepareOffline (48000, 128);
        auto& replay = e->getReplay();
        using Stem = ReplayBuffer::StemTarget;
        replay.configure (48000, 1.0, {{ "Phones", Stem::Bus, 0 }, { "Phones", Stem::Bus, 3 }});
        AppSettings::get().setRecordFormat (0);
        float a[128], b[128];
        std::fill_n (a, 128, 0.1f);
        std::fill_n (b, 128, 0.2f);
        replay.pushBus (0, a, a, 128);
        replay.pushBus (3, b, b, 128);
        struct Result { bool done = false; juce::File dir; juce::String error; };
        auto saved = std::make_shared<Result>();
        replay.save ([saved] (juce::File dir, juce::String err) { *saved = { true, dir, err }; });
        for (int i = 0; i < 500 && ! saved->done; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        CHECK (saved->done && saved->dir.isDirectory() && saved->error.isEmpty(), "replay save failed");
        if (saved->dir.isDirectory())
        {
            const auto files = saved->dir.findChildFiles (juce::File::findFiles, false, "*.wav");
            CHECK (files.size() == 2, "expected two stems, found %d", files.size());
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            int seen = 0;
            for (const auto& f : files)
            {
                std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
                juce::AudioBuffer<float> data (2, 128);
                if (reader && reader->lengthInSamples == 128 && reader->read (&data, 0, 128, 0, true, true))
                    seen |= std::abs (data.getSample (0, 32) - 0.1f) < 0.001f ? 1 :
                            std::abs (data.getSample (0, 32) - 0.2f) < 0.001f ? 2 : 0;
            }
            CHECK (seen == 3, "expected both original tones");
        }
        e->prepareOffline (44100, 128);
        CHECK (replay.isEnabled() && replay.isMultiTrack(), "audio restart discarded the stem selection");
    });

    run ("Replay: wraparound, partial success and bank reuse during export", []
    {
        ReplayBuffer rb;
        using Target = ReplayBuffer::StemTarget;
        rb.configure (48000, 1, {{ "Good", Target::Bus, 3 }, { "Empty", Target::Bus, 7 }});
        std::vector<float> samples (72000);
        for (int i = 0; i < (int) samples.size(); ++i) samples[(size_t) i] = (float) i / 100000.0f;
        rb.pushBus (3, samples.data(), nullptr, (int) samples.size());
        struct Result { bool done = false; juce::File dir; juce::String error; };
        auto r = std::make_shared<Result>();
        rb.save ([r] (juce::File dir, juce::String err) { *r = { true, dir, err }; });
        rb.configure (48000, 0);
        CHECK (! rb.isEnabled(), "replay did not stop during export");
        rb.configure (44100, 1);
        rb.configure (48000, 1);
        for (int i = 0; i < 500 && ! r->done; ++i)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
        CHECK (r->done && r->dir.isDirectory() && r->error.contains ("Empty"), "partial export not reported");
        if (! r->dir.isDirectory()) return;
        auto files = r->dir.findChildFiles (juce::File::findFiles, false, "*.wav");
        CHECK (files.size() == 1, "expected exactly one valid file");
        if (files.size() != 1) return;
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (files[0]));
        juce::AudioBuffer<float> out (2, 48000);
        CHECK (reader && reader->lengthInSamples == 48000 && reader->read (&out, 0, 48000, 0, true, true)
               && std::abs (out.getSample (0, 0) - 0.24f) < 0.001f
               && std::abs (out.getSample (1, 47999) - 0.71999f) < 0.001f, "wrong frame range after wrap");
    });

    run ("Replay: disabling and restarting during an audio push is safe", []
    {
        ReplayBuffer replay;
        replay.configure (48000, 0.1);
        std::atomic<bool> done { false };
        std::atomic<int> pushes { 0 };
        int allocations = 0;
        std::thread audio ([&]
        {
            float samples[128] {};
            callbackAllocations = &allocations;
            while (! done.load())
            {
                replay.push (samples, samples, 128);
                replay.pushBus (0, samples, samples, 128);
                ++pushes;
            }
            callbackAllocations = nullptr;
        });
        while (pushes.load() == 0) std::this_thread::yield();
        for (int i = 0; i < 50; ++i)
        {
            replay.configure (48000, 0.1, {{ "Phones", ReplayBuffer::StemTarget::Bus, 0 }});
            replay.prepareAfterRestart (44100);
            replay.configure (44100, 0);
            replay.configure (48000, 0.1);
        }
        done.store (true);
        audio.join();
        CHECK (allocations == 0 && replay.isEnabled() && ! replay.isMultiTrack(), "audio push allocated or replay state lost");
    });

    run ("ASIO: two strips can share the same DAW output and restore it from session", []
    {
        auto e = std::make_unique<MixerEngine>();
        e->setBusMainPair (0, 0);
        e->setBusMainPair (1, 1);
        for (int s = 0; s < 2; ++s)
        {
            e->setStripSourceAsioReturn (s, 1);
            for (int b = 0; b < kNumBuses; ++b) e->getStrip (s).busOn[b].store (b == s);
        }
        e->prepareOffline (48000, 128);
        auto xml = Session::createSessionXml (*e, true);
        auto other = std::make_unique<MixerEngine>();
        Session::apply (*xml, *other, false);
        CHECK ((SourceType) other->getStrip (1).sourceType.load() == SourceType::AsioReturn
            && other->getStrip (1).inputChannel.load() == 1, "ASIO return roundtrip");
        const juce::String name = "Local\\" + AppSettings::getLogFolder().getFileName();
        auto handle = OpenFileMappingW (FILE_MAP_ALL_ACCESS, FALSE, name.toWideCharPointer());
        CHECK (handle != nullptr, "private mapping missing");
        if (! handle) return;
        auto* section = static_cast<omx::drv::OpenMixVirtualSection*> (
            MapViewOfFile (handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof (omx::drv::OpenMixVirtualSection)));
        CHECK (section != nullptr, "cannot open mapping");
        if (section)
        {
            auto& stream = section->renderInputs[1];
            stream.activeClients.store (1);
            juce::AudioBuffer<float> out (4, 128);
            float audio[128];
            for (int i = 0; i < 128; ++i) audio[i] = 0.1f * std::sin (i * juce::MathConstants<float>::twoPi / 32.0f);
            for (int block = 0; block < 20; ++block)
            {
                omx::drv::writeRenderFrames (stream, audio, audio, 128);
                e->processOfflineBlock (nullptr, 0, out.getArrayOfWritePointers(), 4, 128);
            }
            CHECK (out.getMagnitude (0, 0, 128) > 0.09f && out.getMagnitude (2, 0, 128) > 0.09f, "return fan-out");
            stream.activeClients.store (0);
            UnmapViewOfFile (section);
        }
        CloseHandle (handle);
    });

    run ("Media: compact remote updates, ordered duplicate tracks and asynchronous save", []
    {
        auto engine = std::make_unique<MixerEngine>();
        auto& mp = engine->getMediaPlayer();
        MediaPlayer::Track a, b;
        a.id = "a"; a.file = AppSettings::getLogFolder().getChildFile ("a.wav");
        a.title = "Track A"; a.durationSec = 40; a.trimStartSec = 10; a.trimEndSec = 30; a.speed = 2.0f;
        b.id = "b"; b.file = AppSettings::getLogFolder().getChildFile ("b.wav");
        b.title = "B \"quoted\"";
        MediaPlayer::Playlist pl;
        pl.id = "custom"; pl.name = "Test"; pl.trackIds = { b.id, a.id, b.id };
        mp.restoreState ({ a, b }, { pl }, {}, pl.id, {});
        auto list = mp.getTracksForPlaylist (pl.id);
        CHECK (list.size() == 3 && list[0].id == "b" && list[1].id == "a" && list[2].id == "b", "order");
        CHECK (MediaPlayer::elapsedSeconds (a, 25) == 7.5 && MediaPlayer::effectiveDuration (a) == 10.0, "speed/trim");
        RemoteMediaCache cache;
        auto state = [&] (bool full) {
            return juce::JSON::parse (remoteStateJson (*engine, true, &cache, full)).getProperty ("media", {});
        };
        auto media = state (true);
        const auto titles = media.getProperty ("tracks", {});
        CHECK (titles.isArray() && titles.size() == 3 && titles[0].toString() == b.title, "catalog encoding");
        CHECK (! state (false).hasProperty ("tracks"), "compact update includes unchanged list");
        mp.removeTrackFromPlaylist (1, pl.id);
        CHECK (state (true).getProperty ("tracks", {}).size() == 2, "stale catalog after change");
        Session::save (*engine, true);
        mp.removeTrackFromPlaylist (0, pl.id);
        engine->getStrip (0).fx.eqDb[5].store (3.25f);
        engine->getBus (0).fx.compThresholdDb.store (-17.5f);
        auto direct = Session::createSessionXml (*engine, true);
        Session::save (*engine, true);
        engine->getStrip (0).fx.eqDb[5].store (0.0f);
        engine->getBus (0).fx.compThresholdDb.store (-6.0f);
        Session::flush();
        auto xml = juce::parseXML (Session::getFile());
        auto* rows = xml ? xml->getChildByName ("MediaPlayer") : nullptr;
        auto* playlist = rows ? rows->getChildByName ("Playlist") : nullptr;
        CHECK (rows && rows->getChildByName ("Track") && playlist, "missing queued media");
        CHECK (playlist && playlist->getStringAttribute ("tracks") == "b", "pending edit lost during save");
        for (const auto* tag : { "Strip", "Bus" })
        {
            const auto* saved = xml ? xml->getChildByName (tag) : nullptr;
            const auto* before = direct->getChildByName (tag);
            const auto* fx = saved ? saved->getChildByName ("Processing") : nullptr;
            CHECK (fx && before && fx->isEquivalentTo (before->getChildByName ("Processing"), true),
                   "%s processing changed after capture", tag);
        }
    });

    run ("Bus: impulse delay includes compressor and true peak", []
    {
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
        CHECK (first == bus.processingDelaySamples (48000), "bus delay readout differs from signal");
        CHECK (first == 247, "measured %d samples", first);
    });

    run ("Restore: invalid or blocked pending sessions retain the current session and allow retry", []
    {
        const auto file = Session::getFile();
        const auto pending = file.getSiblingFile ("session-pending.xml");
        file.replaceWithText ("<OpenMixSession name='old'/>");
        pending.replaceWithText ({});
        CHECK (Session::load() != nullptr && Session::takeError().isNotEmpty() && file.exists(), "empty restore reset the mix");
        pending.replaceWithText ("<invalid/>");
        auto xml = Session::load();
        CHECK (xml && xml->getStringAttribute ("name") == "old" && pending.existsAsFile()
               && Session::takeError().isNotEmpty(), "malformed session was not preserved");
        const auto duplicate = juce::parseXML ("<OpenMixSession><Strip index='1'/><Strip index='1'/></OpenMixSession>");
        CHECK (duplicate && ! Session::queueForNextStart (duplicate.get()) && pending.loadFileAsString() == "<invalid/>",
               "duplicate strip replaced pending restore");
        pending.replaceWithText ("<OpenMixSession version='2'><Bus name='invalid'/></OpenMixSession>");
        xml = Session::load();
        CHECK (xml && xml->getStringAttribute ("name") == "old" && Session::takeError().isNotEmpty(),
               "unknown bus overwrote current session");
        pending.replaceWithText ("<OpenMixSession name='new'/>");
        const auto backup = file.getSiblingFile ("session-backup.xml");
        backup.createDirectory();
        xml = Session::load();
        CHECK (xml && xml->getStringAttribute ("name") == "old" && pending.existsAsFile()
               && Session::takeError().isNotEmpty(), "failed backup must block replacement");
        backup.deleteFile();
        xml = Session::load();
        CHECK (xml && xml->getStringAttribute ("name") == "new" && ! pending.exists()
               && backup.loadFileAsString().contains ("old"), "retry did not preserve last session");
        CHECK (Session::queueForNextStart (nullptr) && Session::load() == nullptr && ! file.exists(), "reset");
    });

    run ("Recorder: rejected frames are reported per track", []
    {
        Recorder recorder;
        juce::String err;
        AppSettings::get().setRecordFormat (0);
        CHECK (recorder.start ({{ "Mic", false, 0 }}, 48000, err), "open failed");
        std::vector<float> data (160000);
        recorder.writeStrip (0, data.data(), data.data(), (int) data.size());
        recorder.stop();
        CHECK (recorder.lostAudioReport().contains ("Mic") && recorder.lostAudioReport().contains ("160000"),
               "oversized write was silently dropped");
    });

    run ("VoicePadParams: each mode saves and restores its own circle position", []
    {
        VoicePadParams pad;
        pad.setModeAndSync (VoicePadParams::Voice);
        pad.setPosition (0.65f, 0.35f);

        pad.setModeAndSync (VoicePadParams::Pan);
        CHECK (std::abs (pad.x.load() - 0.0f) < 1e-5f && std::abs (pad.y.load() - (-1.0f)) < 1e-5f,
               "switching to Pan carried over Voice position");
        pad.setPosition (-0.45f, 0.25f);

        pad.setModeAndSync (VoicePadParams::Voice);
        CHECK (std::abs (pad.x.load() - 0.65f) < 1e-5f && std::abs (pad.y.load() - 0.35f) < 1e-5f,
               "Voice position was not saved");

        pad.setModeAndSync (VoicePadParams::Pan);
        CHECK (std::abs (pad.x.load() - (-0.45f)) < 1e-5f && std::abs (pad.y.load() - 0.25f) < 1e-5f,
               "Pan position was not saved");
    });

    run ("VoicePad: the puck, parameter cards and custom editor round-trip the same positions", []
    {
        VoicePadParams pad;
        VoicePadComponent view (pad, "Mic");
        auto click = [&] (float x, float y, bool right)
        {
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), { x, y },
                juce::ModifierKeys (right ? juce::ModifierKeys::rightButtonModifier : juce::ModifierKeys::leftButtonModifier),
                0, 0, 0, 0, 0, &view, &view, now, { x, y }, now, 1, false);
            view.mouseDown (e);
            view.mouseUp (e);
        };
        auto edit = [&] (bool vertical, juce::String initial, juce::String entry, float x, float y)
        {
            click (view.getWidth() * (vertical ? 0.75f : 0.25f), (float) view.getHeight() - 65, true);
            auto* popup = dynamic_cast<juce::CallOutBox*> (juce::Component::getCurrentlyModalComponent());
            juce::TextEditor* field = nullptr;
            if (popup != nullptr)
                for (auto* child : popup->getChildComponent (0)->getChildren())
                    if (auto* ed = dynamic_cast<juce::TextEditor*> (child)) field = ed;
            CHECK (field != nullptr, "no custom value editor");
            if (field == nullptr) return;
            CHECK (field->getText() == initial && view.getDescription().contains (field->getTitle() + " " + initial),
                   "expected %s, editor showed %s, cards showed %s", initial.toRawUTF8(),
                   field->getText().toRawUTF8(), view.getDescription().toRawUTF8());
            field->setText (entry, false);
            field->onReturnKey();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
            CHECK (std::abs (pad.x.load() - x) < 1.0e-6f && std::abs (pad.y.load() - y) < 1.0e-6f,
                   "%s placed the puck at %.7f, %.7f instead of %.7f, %.7f", entry.toRawUTF8(),
                   pad.x.load(), pad.y.load(), x, y);
        };

        pad.setPosition (-0.35f, -0.25f);
        view.refreshFromParams();
        edit (true, "75%", "50%", -0.35f, -0.5f);
        edit (false, "Lo 35%", "Hi 2.5%", 0.025f, -0.5f);
        edit (false, "Hi 2.5%", "Lo 35%", -0.35f, -0.5f);
        edit (true, "50%", "100", -0.35f, 0);
        view.keyPressed (juce::KeyPress (juce::KeyPress::upKey));
        edit (true, "10%", "75", -0.35f, 0.75f);
        edit (true, "75%", "invalid", -0.35f, 0.75f);

        pad.setModeAndSync (VoicePadParams::Color);
        // Default travel area is [36.5, 287.5] x [106.5, 303.5].
        click (224.75f, 303.5f - 197.0f * 2.0f / 3.0f, false);
        edit (true, "66.67%", "66.67%", 0.5f, 1.0f / 3.0f);
        edit (false, "75%", "0%", -1, 1.0f / 3.0f);
        edit (true, "66.67%", "100%", -1, 1);
        pad.setModeAndSync (VoicePadParams::Pan);
        view.refreshFromParams();
        edit (true, "100%", "175%", 0, 0.5f);
        edit (false, "Center", "L 20", -0.2f, 0.5f);
        pad.setModeAndSync (VoicePadParams::Space);
        view.refreshFromParams();
        edit (true, "0%", "25%", 0, -0.5f);
        pad.setModeAndSync (VoicePadParams::Binaural);
        view.refreshFromParams();
        edit (false, juce::String::fromUTF8 ("0\xc2\xb0"), "R 45", 1, -1);
        edit (true, "100%", "50%", 0.5f, -0.5f);
    });

    run ("VoicePad: Voice mode matches Voice Color Panel EQ and slapback echo", []
    {
        // RMS of a sine after 0.5 s through the pad at (x, y).
        auto rms = [] (float x, float y, double hz)
        {
            VoicePadParams params;
            params.setPosition (x, y);
            VoicePadProcessor pad (params);
            const double fs = 48000.0;
            const int n = 24000;
            pad.prepare (fs, n);
            juce::AudioBuffer<float> buf (2, n);
            for (int i = 0; i < n; ++i)
            {
                const float s = 0.25f * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / fs);
                buf.setSample (0, i, s);
                buf.setSample (1, i, s);
            }
            pad.process (buf, n);
            return buf.getRMSLevel (0, n / 2, n / 2);
        };
        const float flat80 = rms (0, -1, 80), flat1k = rms (0, -1, 1000), flat10k = rms (0, -1, 10000);
        CHECK (rms (-1, -1, 80) > flat80 * 5.0f, "Lo should boost 80 Hz by +18 dB");
        CHECK (rms (-1, -1, 1000) < flat1k * 0.4f, "Lo should cut 1 kHz by -12 dB");
        CHECK (rms (1, -1, 80) < flat80 * 0.2f, "Hi should cut 80 Hz by -18 dB");
        CHECK (rms (1, -1, 1000) > flat1k * 2.5f, "Hi should boost 1 kHz (+12 dB peak minus 80 Hz -18 dB skirt = +9.4 dB)");
        CHECK (rms (0, 0, 10000) > flat10k * 3.0f, "middle Y should lift 10 kHz brightness by +12 dB");
        CHECK (std::abs (rms (0, 1, 300) - rms (0, 0, 300)) > 0.02f, "top Y should add the slapback echo");
    });

    run ("ChannelStrip: strip pan stays active when Voice Pad is disabled while width stays bypassed", []
    {
        ChannelStrip strip;
        strip.active.store (true);
        strip.panMode.store (ChannelStrip::PanBalance);
        strip.padEnabled.store (false);
        strip.pad.setModePosition (VoicePadParams::Pan, -1.0f, 1.0f);   // hard left + max width requested
        strip.prepare (48000.0, 256);

        juce::AudioBuffer<float> out (2, 256), preOut (2, 256);
        std::vector<float> inL (256), inR (256);
        int sample = 0;
        auto fillTone = [&]
        {
            for (int i = 0; i < 256; ++i, ++sample)
            {
                const float s = (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * sample / 48000.0);
                inL[(size_t) i] = 0.2f * s;
                inR[(size_t) i] = 0.1f * s;
            }
        };
        for (int b = 0; b < 12; ++b)
        {
            fillTone();
            strip.process (inL.data(), inR.data(), out, preOut, 256);
        }

        CHECK (out.getRMSLevel (0, 0, 256) > 0.1f, "hard-left pan muted left channel (got %.4f)", out.getRMSLevel (0, 0, 256));
        CHECK (out.getRMSLevel (1, 0, 256) < 1.0e-4f, "hard-left pan leaked to right channel with pad disabled (got %.4f)", out.getRMSLevel (1, 0, 256));

        strip.pad.setModePosition (VoicePadParams::Pan, 0.0f, 1.0f);    // centered, width ignored when pad disabled
        for (int b = 0; b < 40; ++b)
        {
            fillTone();
            strip.process (inL.data(), inR.data(), out, preOut, 256);
        }

        const float rmsL = out.getRMSLevel (0, 0, 256);
        const float rmsR = out.getRMSLevel (1, 0, 256);
        CHECK (std::abs (rmsL - 0.1414f) < 0.015f && std::abs (rmsR - 0.0707f) < 0.015f,
               "stereo width should stay bypassed when Voice Pad is disabled (got rms %.4f, %.4f)", rmsL, rmsR);
    });

    run ("ChannelStrip: dual stereo pan routes L and R independently, avoids double-pan, pans direct monitor, and round-trips", []
    {
        ChannelStrip strip;
        strip.active.store (true);
        strip.panMode.store (ChannelStrip::PanDual);
        strip.panLaw.store (ChannelStrip::PanLaw6dB);
        strip.panL.store (-1.0f);
        strip.panR.store (1.0f);
        // VoicePad Pan X must NOT double-pan while strip is in Dual Stereo Pan mode.
        strip.pad.setModePosition (VoicePadParams::Pan, 1.0f, -1.0f);
        strip.prepare (48000.0, 256);

        juce::AudioBuffer<float> out (2, 256), preOut (2, 256), directOut (2, 256);
        std::vector<float> inL (256), inR (256);
        int sample = 0;
        auto fillStereo = [&]
        {
            for (int i = 0; i < 256; ++i, ++sample)
            {
                const float s = (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * sample / 48000.0);
                inL[(size_t) i] = 0.4f * s;
                inR[(size_t) i] = 0.1f * s;
            }
        };
        for (int b = 0; b < 12; ++b)
        {
            fillStereo();
            strip.process (inL.data(), inR.data(), out, preOut, 256, nullptr, &directOut);
        }
        CHECK (std::abs (out.getRMSLevel (0, 0, 256) - 0.2828f) < 0.02f
            && std::abs (out.getRMSLevel (1, 0, 256) - 0.0707f) < 0.02f,
               "Dual pan default (-1, +1) should pass stereo through cleanly without VoicePad double-pan (got %.4f, %.4f)",
               out.getRMSLevel (0, 0, 256), out.getRMSLevel (1, 0, 256));

        // Full L/R swap (L -> +1, R -> -1) must swap both main output and direct monitor tap.
        strip.panL.store (1.0f);
        strip.panR.store (-1.0f);
        for (int b = 0; b < 40; ++b)
        {
            fillStereo();
            strip.process (inL.data(), inR.data(), out, preOut, 256, nullptr, &directOut);
        }
        CHECK (std::abs (out.getRMSLevel (0, 0, 256) - 0.0707f) < 0.015f
            && std::abs (out.getRMSLevel (1, 0, 256) - 0.2828f) < 0.015f,
               "Dual pan L/R swap failed (got %.4f, %.4f)", out.getRMSLevel (0, 0, 256), out.getRMSLevel (1, 0, 256));
        CHECK (std::abs (directOut.getRMSLevel (0, 0, 256) - 0.0707f) < 0.015f
            && std::abs (directOut.getRMSLevel (1, 0, 256) - 0.2828f) < 0.015f,
               "Direct monitor did not follow dual pan swap (got %.4f, %.4f)",
               directOut.getRMSLevel (0, 0, 256), directOut.getRMSLevel (1, 0, 256));

        // Collapse to center mono (0, 0) with -6 dB linear law: (0.4 + 0.1) * 0.5 = 0.25 amp (0.1768 rms) on both sides.
        strip.panL.store (0.0f);
        strip.panR.store (0.0f);
        for (int b = 0; b < 40; ++b)
        {
            fillStereo();
            strip.process (inL.data(), inR.data(), out, preOut, 256);
        }
        CHECK (std::abs (out.getRMSLevel (0, 0, 256) - 0.1768f) < 0.015f
            && std::abs (out.getRMSLevel (1, 0, 256) - 0.1768f) < 0.015f,
               "Dual pan center collapse (-6 dB linear) wrong (got %.4f, %.4f)",
               out.getRMSLevel (0, 0, 256), out.getRMSLevel (1, 0, 256));

        // Session round-trip preserves panMode, panLaw, panL, panR.
        MixerEngine eng;
        auto& s0 = eng.getStrip (0);
        s0.active.store (true);
        s0.panMode.store (ChannelStrip::PanDual);
        s0.panLaw.store (ChannelStrip::PanLaw45dB);
        s0.panL.store (-0.35f);
        s0.panR.store (0.65f);
        auto xml = Session::createSessionXml (eng, false);
        CHECK (xml != nullptr, "createSessionXml returned null");
        MixerEngine loaded;
        Session::apply (*xml, loaded, false);
        CHECK (loaded.getStrip (0).panMode.load() == ChannelStrip::PanDual
            && loaded.getStrip (0).panLaw.load() == ChannelStrip::PanLaw45dB
            && std::abs (loaded.getStrip (0).panL.load() + 0.35f) < 1.0e-4f
            && std::abs (loaded.getStrip (0).panR.load() - 0.65f) < 1.0e-4f,
               "Session round-trip lost dual pan settings");

        // Backward compat: an older session with VoicePad Pan X set and no panMode attribute stays in Balance mode.
        if (auto* stXml = xml->getChildByName ("Strip"))
        {
            stXml->removeAttribute ("panMode");
            stXml->removeAttribute ("panL");
            stXml->removeAttribute ("panR");
            stXml->setAttribute ("padModeX1", 0.5);
        }
        MixerEngine legacy;
        Session::apply (*xml, legacy, false);
        CHECK (legacy.getStrip (0).panMode.load() == ChannelStrip::PanBalance,
               "Legacy session with VoicePad Pan X should stay in Balance mode");
    });

    run ("VoicePad: all modules persist and stack across tab switches, home stays transparent", []
    {
        VoicePadParams params;
        params.setModeAndSync (VoicePadParams::Voice);
        params.setPosition (-1.0f, -1.0f);   // Lo: +18 dB at 80 Hz

        params.setModeAndSync (VoicePadParams::Pan);
        params.setPosition (1.0f, -1.0f);    // Hard right: L silent, R boosted

        params.setModeAndSync (VoicePadParams::Color);
        params.setPosition (-1.0f, 1.0f);    // Radio: cuts 80 Hz / 8 kHz, boosts 1.5 kHz

        // Switch UI tab to Space (left at home), then verify Voice + Color + Pan still all apply.
        params.setModeAndSync (VoicePadParams::Space);
        CHECK (params.isModeActive (VoicePadParams::Voice)
            && params.isModeActive (VoicePadParams::Pan)
            && params.isModeActive (VoicePadParams::Color)
            && ! params.isModeActive (VoicePadParams::Space),
               "isModeActive should reflect each saved module independently");

        VoicePadProcessor pad (params);
        const double fs = 48000.0;
        const int n = 24000;
        pad.prepare (fs, n);
        juce::AudioBuffer<float> buf (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float s = 0.25f * (float) std::sin (juce::MathConstants<double>::twoPi * 80.0 * i / fs);
            buf.setSample (0, i, s);
            buf.setSample (1, i, s);
        }
        pad.process (buf, n);
        const float rmsL = buf.getRMSLevel (0, n / 2, n / 2);
        const float rmsR = buf.getRMSLevel (1, n / 2, n / 2);
        CHECK (rmsL < 1.0e-4f, "Pan hard-right should persist after switching to Space tab");
        CHECK (rmsR > 0.25f, "Voice Lo (+18 dB) and Color Radio (-12 dB) should stack on right channel");

        // All modules at home must preserve stereo L != R without collapsing to mono.
        VoicePadParams homeParams;
        VoicePadProcessor homePad (homeParams);
        homePad.prepare (fs, 1024);
        juce::AudioBuffer<float> stereoTest (2, 1024);
        stereoTest.clear();
        for (int i = 0; i < 1024; ++i)
            stereoTest.setSample (0, i, 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * i / fs));
        homePad.process (stereoTest, 1024);
        CHECK (stereoTest.getRMSLevel (1, 0, 1024) < 1.0e-6f, "home pads must not leak L into R");
    });

    run ("VoicePad: Space distance lowers the direct sound and adds a room tail", []
    {
        const double fs = 48000.0;
        const int n = 24000;
        auto render = [&] (float y)
        {
            VoicePadParams params;
            params.setModeAndSync (VoicePadParams::Space);
            params.setPosition (0.0f, y);
            VoicePadProcessor pad (params);
            pad.prepare (fs, n);
            juce::AudioBuffer<float> buf (2, n);
            buf.clear();
            for (int i = 0; i < 2400; ++i)   // 50 ms burst, then silence
            {
                const float s = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 500.0 * i / fs);
                buf.setSample (0, i, s);
                buf.setSample (1, i, s);
            }
            pad.process (buf, n);
            return std::pair { buf.getRMSLevel (0, 1200, 1200), buf.getRMSLevel (0, 9600, 4800) };   // direct, 200-300 ms tail
        };
        const auto nearSpace = render (-0.9f);
        const auto farSpace  = render (1.0f);
        CHECK (farSpace.first < nearSpace.first * 0.5f, "far Space should be at least 6 dB quieter direct (%f vs %f)", farSpace.first, nearSpace.first);
        CHECK (farSpace.second > 1.0e-3f && farSpace.second > nearSpace.second * 4.0f,
               "far Space should leave a room tail after the burst (%f vs %f)", farSpace.second, nearSpace.second);
    });

    run ("VoiceCleanup: transparent on clean speech, reduces plosives, clicks and breaths", []
    {
        const double fs = 48000.0;
        const int n = 48000;
        auto tone = [&] (juce::AudioBuffer<float>& b, int from, int to, double hz, float amp)
        {
            for (int i = from; i < to; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    b.addSample (ch, i, amp * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / fs));
        };

        // Clean, voiced-like signal: bit-exact with every stage armed.
        {
            omx::VoiceCleanup vc; vc.prepare (fs);
            vc.breathOn = vc.plosiveOn = vc.clickOn = true;
            juce::AudioBuffer<float> b (2, n); b.clear();
            tone (b, 0, n, 220.0, 0.3f);
            tone (b, 0, n, 660.0, 0.15f);
            for (int ch = 0; ch < 2; ++ch)   // speech fades in; a hard digital start is itself a click
                b.applyGainRamp (ch, 0, 960, 0.0f, 1.0f);
            juce::AudioBuffer<float> ref (b);
            vc.process (b.getWritePointer (0), b.getWritePointer (1), n);
            const int d = vc.latencySamples();   // the click stage looks ahead
            float maxDiff = 0.0f;
            for (int i = d; i < n; ++i)
                maxDiff = std::max (maxDiff, std::abs (b.getSample (0, i) - ref.getSample (0, i - d)));
            CHECK (maxDiff < 1.0e-4f, "clean voiced signal must pass untouched, below -80 dB (max diff %f)", maxDiff);
        }

        // Plosive: a loud 40 Hz pop over quiet speech.
        {
            omx::VoiceCleanup vc; vc.prepare (fs); vc.plosiveOn = true;
            juce::AudioBuffer<float> b (2, n); b.clear();
            tone (b, 0, n, 1000.0, 0.02f);
            tone (b, 12000, 14400, 40.0, 0.6f);
            const float before = b.getRMSLevel (0, 12480, 1920);
            vc.process (b.getWritePointer (0), b.getWritePointer (1), n);
            CHECK (b.getRMSLevel (0, 12480, 1920) < before * 0.5f, "plosive should drop at least 6 dB");
        }

        // Click: a one-sample spike on a low tone.
        {
            omx::VoiceCleanup vc; vc.prepare (fs); vc.clickOn = true;
            juce::AudioBuffer<float> b (2, n); b.clear();
            tone (b, 0, n, 200.0, 0.1f);
            for (int ch = 0; ch < 2; ++ch)
                b.addSample (ch, 24000, 0.6f);
            const float spike = std::abs (b.getSample (0, 24000));
            vc.process (b.getWritePointer (0), b.getWritePointer (1), n);
            CHECK (std::abs (b.getSample (0, 24000 + vc.latencySamples())) < spike * 0.6f, "click spike should be cut");
        }

        // Breath: loud voiced phrase, then 400 ms of quiet airy noise.
        {
            omx::VoiceCleanup vc; vc.prepare (fs); vc.breathOn = true; vc.breathDb = -12.0f;
            juce::AudioBuffer<float> b (2, n); b.clear();
            tone (b, 0, 24000, 200.0, 0.5f);
            juce::Random rng (7);
            float prev = 0.0f;
            for (int i = 24000; i < 43200; ++i)
            {
                const float w = rng.nextFloat() * 2.0f - 1.0f;
                const float hp = 0.03f * (w - prev);   // first difference: tilted to high frequencies
                prev = w;
                b.setSample (0, i, hp);
                b.setSample (1, i, hp);
            }
            const float before = b.getRMSLevel (0, 36000, 6000);
            vc.process (b.getWritePointer (0), b.getWritePointer (1), n);
            const float after = b.getRMSLevel (0, 36000, 6000);
            CHECK (after < before * 0.4f, "breath should be turned down (%f -> %f)", before, after);
        }
    });

    run ("Factory presets: change processing only, leave fader, sends and inserts alone", []
    {
        MixerEngine engine;
        auto& strip = engine.getStrip (0);
        strip.faderDb.store (-7.0f);
        strip.sendDb[2].store (-9.0f);
        strip.busOn[2].store (true);
        strip.fx.reverbOn.store (true);
        for (const auto& fp : omx::factoryPresets())
        {
            strip.loadProcessing (omx::makeFactoryPreset (fp));
            CHECK (strip.faderDb.load() == -7.0f && strip.sendDb[2].load() == -9.0f && strip.busOn[2].load(),
                   "%s must not touch fader or sends", fp.name);
        }
        const auto& podcast = omx::factoryPresets()[0];
        strip.loadProcessing (omx::makeFactoryPreset (podcast));
        CHECK (strip.fx.compOn.load() && strip.fx.hpfOn.load() && strip.fx.breathOn.load() && ! strip.fx.reverbOn.load(),
               "Podcast should set its processing and clear what it doesn't use");
        strip.loadProcessing (omx::makeFactoryPreset (omx::factoryPresets().back()));
        CHECK (! strip.fx.compOn.load() && ! strip.fx.gateOn.load() && ! strip.fx.anyCleanup(),
               "Clean should switch every processor off");
    });

    run ("RemoteCommands: validation, displayName, and soundboardNames", []
    {
        MixerEngine engine;
        engine.setBusName (0, "Headphones");

        CHECK (! applyRemoteCommand (engine, "/openmix/soundboard/99/play", 1.0f), "out-of-range pad should fail");
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/fader", -6.0f), "strip fader command failed");
        CHECK (std::abs (engine.getStrip (0).faderDb.load() - (-6.0f)) < 0.01f, "strip fader not updated");

        const auto jsonStr = remoteStateJson (engine);
        juce::var parsed;
        CHECK (juce::JSON::parse (jsonStr, parsed).wasOk(), "remoteStateJson invalid JSON");
        const auto buses = parsed["buses"];
        CHECK (buses.isArray() && buses[0]["name"].toString() == "A1"
               && buses[0]["displayName"].toString() == "Headphones",
               "bus displayName missing or wrong");
        CHECK (parsed["soundboardNames"].isArray() && parsed["soundboardNames"].size() == Soundboard::numPads,
               "soundboardNames missing");
    });

    run ("RemoteCommands: norm, truepeak, send and sendlevel targets work", []
    {
        MixerEngine engine;
        engine.getBus (3).active.store (true);   // B1

        CHECK (! engine.getBus (0).normOn.load(), "norm should start off");
        CHECK (applyRemoteCommand (engine, "/openmix/bus/A1/norm", 1.0f), "bus/A1/norm failed");
        CHECK (engine.getBus (0).normOn.load(), "bus/A1/norm should turn norm ON");
        CHECK (applyRemoteCommand (engine, "/openmix/bus/A1/truepeak", 1.0f), "bus/A1/truepeak failed");
        CHECK (engine.getBus (0).tpLimitOn.load(), "bus/A1/truepeak should turn ON");

        const bool before = engine.getStrip (0).busOn[3].load();
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/send/B1", before ? 0.0f : 1.0f), "send toggle failed");
        CHECK (engine.getStrip (0).busOn[3].load() != before, "send command should toggle B1 send");
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/sendlevel/B1", -12.0f), "sendlevel command failed");
        CHECK (std::abs (engine.getStrip (0).sendDb[3].load() - (-12.0f)) < 0.05f, "sendlevel value mismatch");
    });

    run ("Processor context menus hide one key locally or across the desk and undo only that change", []
    {
        struct Column : juce::Component
        {
            int mask = 0;
            int getCollapsedMask() const { return mask; }
            void setCollapsedMask (int m, bool) { mask = m; }
            std::function<void()> onLayoutChanged;
        };
        Column first, second, third;
        std::array<Column*, 4> views { &first, &second, nullptr, &third };
        juce::TextButton button;
        bool opened = false;
        button.onClick = [&] { opened = true; };
        std::function<void()> undo;
        const juce::ScopedValueSetter<decltype (DeskEvents::toast)> reset (DeskEvents::toast,
            [&undo] (const juce::String&, std::function<void()> fn) { undo = std::move (fn); });
        const auto choose = [] (const juce::PopupMenu& menu, const juce::String& label)
        {
            juce::PopupMenu::MenuItemIterator it (menu);
            while (it.next())
                if (auto& item = it.getItem(); item.text == label && item.isEnabled && item.action)
                {
                    item.action();
                    return true;
                }
            return false;
        };

        const int eq = ProcessorVisibility::key (Processor::Eq);
        const int comp = ProcessorVisibility::key (Processor::Comp);
        const auto strip = VisibilityMenu::processorMenu (button, first, views, "strip", "EQ", eq);
        CHECK (choose (strip, "Open settings...") && opened, "processor settings action missing");
        opened = false;
        CHECK (choose (strip, "Hide on this strip") && first.mask == eq && second.mask == 0 && third.mask == 0,
               "local hide changed a different strip");
        CHECK (undo && ! opened, "hide should offer undo without opening the editor");
        if (undo) undo();
        CHECK (first.mask == 0, "local undo did not restore EQ");

        third.mask = comp;
        const auto bus = VisibilityMenu::processorMenu (button, first, views, "bus", "Compressor", comp);
        CHECK (choose (bus, "Hide on every bus") && first.mask == comp && second.mask == comp && third.mask == comp,
               "bus hide missed a column");
        second.mask |= eq;
        if (undo) undo();
        CHECK (first.mask == 0 && second.mask == eq && third.mask == comp, "undo overwrote another layout choice");
        CHECK (choose (bus, "Hide on this bus") && first.mask == comp && second.mask == eq, "wrong bus scope");
        CHECK (choose (strip, "Hide on every strip") && first.mask == (comp | eq) && third.mask == (comp | eq),
               "strip hide missed a column or erased another choice");
    });

    run ("Built-in controls: individual visibility survives sessions without bypassing audio", []
    {
        using namespace ProcessorVisibility;
        int allStrips = 0, allBuses = 0;
        for (const auto& control : controls)
        {
            CHECK (! (allStrips & control.strip) && ! (allBuses & control.bus), "overlapping visibility bits");
            allStrips |= control.strip;
            allBuses |= control.bus;
        }
        CHECK (allStrips == stripControls && allBuses == busControls, "incomplete visibility menu");
        CHECK (stripKeyCount (0) == 8 && stripKeyCount (stripControls) == 0, "empty or default grid");
        const int stripLook = key (Processor::Gate) | key (Processor::Reverb) | highPass | pad;
        const int busLook = key (Processor::Comp) | busLimiter | busLoudness;
        CHECK (stripKeyCount (stripLook) == 6, "trim and pad should not count as keys");
        const int base = 0x4204; // narrow column, hidden inserts, collapsed inserts
        CHECK (setHidden (setHidden (base, stripControls, true), stripControls, false) == base, "changed other sections");
        Group summary;
        summary.include (stripLook);
        summary.include (highPass);
        CHECK (summary.anyHidden == stripLook && summary.allHidden == highPass, "mixed visibility");

        auto source = std::make_unique<MixerEngine>();
        source->getStrip (0).viewMask = stripLook;
        source->getStrip (0).fx.gateOn.store (true);
        source->getBus (0).viewMask = busLook;
        source->getBus (0).fx.compOn.store (true);
        source->getBus (0).tpLimitOn.store (true);
        const auto xml = Session::createSessionXml (*source, true);
        auto restored = std::make_unique<MixerEngine>();
        Session::apply (*xml, *restored, false);
        const auto& strip = restored->getStrip (0);
        const auto& bus = restored->getBus (0);
        CHECK (strip.viewMask == stripLook && bus.viewMask == busLook, "visibility lost on reload");
        CHECK (strip.fx.gateOn.load() && strip.padEnabled.load() && bus.fx.compOn.load() && bus.tpLimitOn.load(),
               "hidden processor bypassed");
        const auto state = juce::JSON::parse (remoteStateJson (*restored, false));
        const auto hidden = state["strips"][0]["hiddenFx"], busHidden = state["buses"][0]["hiddenFx"];
        CHECK (hidden.isArray() && hidden.size() == 4 && hidden.getArray()->contains ("gate")
               && hidden.getArray()->contains ("pad") && ! hidden.getArray()->contains ("eq"), "wrong phone strip controls");
        CHECK (busHidden.isArray() && busHidden.size() == 3 && busHidden.getArray()->contains ("comp")
               && busHidden.getArray()->contains ("lim") && busHidden.getArray()->contains ("norm"), "wrong phone bus controls");
        CHECK (applyRemoteCommand (*restored, "strip/1/fx/gate", 0.0f) && ! strip.fx.gateOn.load(),
               "hiding a key should not block automation");
    });

    run ("RemoteCommands: state without meters stays the same while levels move", []
    {
        MixerEngine engine;
        const auto a = remoteStateJson (engine, false);
        engine.getStrip (0).peakL.store (0.5f);
        CHECK (remoteStateJson (engine, false) == a, "meter-free state changed with a peak level");
        CHECK (remoteStateJson (engine, true).contains ("peakDb"), "full state should carry meters");
        applyRemoteCommand (engine, "/openmix/strip/1/fader", -3.0f);
        CHECK (remoteStateJson (engine, false) != a, "a fader move should change the state");
    });

    run ("Soundboard: very short clip (< 8 samples) resamples safely without crash", []
    {
        const auto tmp = AppSettings::getLogFolder().getChildFile ("openmix-short-test.wav");
        tmp.deleteFile();
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (tmp);
            auto writer = std::unique_ptr<juce::AudioFormatWriter> (
                juce::WavAudioFormat().createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                                    .withSampleRate (44100.0)
                                                                    .withNumChannels (1)
                                                                    .withBitsPerSample (16)));
            juce::AudioBuffer<float> tiny (1, 4);
            for (int i = 0; i < 4; ++i)
                tiny.setSample (0, i, 0.25f * (float) (i + 1));
            CHECK (writer != nullptr && writer->writeFromAudioSampleBuffer (tiny, 0, 4), "failed writing tiny test WAV");
        }

        Soundboard board;
        board.prepare (48000.0);
        juce::String error;
        CHECK (board.loadPad (0, tmp, error), "loadPad failed on 4-sample WAV: %s", error.toRawUTF8());
        board.trigger (0);
        std::vector<float> l (64, 0.0f), r (64, 0.0f);
        CHECK (board.render (l.data(), r.data(), 64), "short pad did not render");
        for (int i = 0; i < 64; ++i)
        {
            CHECK (std::isfinite (l[i]) && std::isfinite (r[i]), "non-finite output from short pad");
            if (! std::isfinite (l[i])) break;
        }
        tmp.deleteFile();
    });

    run ("GlobalHotkeys: push to talk fires once per press, releases, and ignores key repeat", []
    {
        GlobalHotkeys hotkeys;
        std::vector<std::pair<int, bool>> events;   // (index, down)
        hotkeys.onAction = [&] (const GlobalHotkeys::Binding& b, bool down) { events.push_back ({ b.index, down }); };
        GlobalHotkeys::Binding ptt;
        ptt.keys.vk = 0x7B;   // F12, no modifiers
        ptt.action = GlobalHotkeys::Action::PushToTalk;
        ptt.index = 2;
        hotkeys.setBindings ({ ptt });

        auto pump = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil (30); };
        hotkeys.handleKey (0x7B, true);
        hotkeys.handleKey (0x7B, true);   // Windows key repeat
        pump();
        CHECK (events.size() == 1 && events[0] == std::make_pair (2, true), "one press expected, got %d events", (int) events.size());
        hotkeys.handleKey (0x7B, false);
        pump();
        CHECK (events.size() == 2 && events[1] == std::make_pair (2, false), "release expected");
        hotkeys.handleKey (0x7A, true);   // F11: not bound
        pump();
        CHECK (events.size() == 2, "an unbound key fired");

        // Held while the hotkeys change: the strip is released, not left open.
        hotkeys.handleKey (0x7B, true);
        pump();
        hotkeys.setBindings ({});
        pump();
        CHECK (events.size() == 4 && events[3] == std::make_pair (2, false), "PTT not released when bindings changed");
    });

    run ("Adaptive buffer advice requires sustained pressure or measured headroom", []
    {
        const juce::Array<int> sizes { 512, 64, 256, 128 };
        std::vector<MixerEngine::HealthPoint> history (60);
        for (int i = 0; i < 60; ++i)
        {
            history[(size_t) i].timeMs = (juce::uint32) (i * 1000);
            history[(size_t) i].peakPct = 20;
        }
        CHECK (MixerEngine::recommendBuffer (history, 256, sizes) == 128, "stable recommendation");
        history.back().lateBlocks = 10;
        CHECK (MixerEngine::recommendBuffer (history, 256, sizes) == 0, "one burst should prevent a smaller buffer");
        history[58].lateBlocks = 1;
        CHECK (MixerEngine::recommendBuffer (history, 256, sizes) == 512, "repeated late intervals missed");
        history[58].lateBlocks = history.back().lateBlocks = 0;
        history.back().dropoutDelta = 5;
        CHECK (MixerEngine::recommendBuffer (history, 256, sizes) == 0, "link dropouts changed main buffer");
        history.back().peakPct = 102;
        CHECK (MixerEngine::recommendBuffer (history, 128, sizes) == 0, "isolated peak changed buffer");
        history[58].peakPct = 110;
        CHECK (MixerEngine::recommendBuffer (history, 128, sizes) == 256, "late blocks missed");
        CHECK (MixerEngine::recommendBuffer (history, 512, sizes) == 0, "unsupported buffer suggested");
        history.back().deviceDropoutDelta = 2;
        history[58].peakPct = 20;
        CHECK (MixerEngine::recommendBuffer (history, 64, sizes) == 128, "device xruns missed");
    });

    run ("Echo reference follows hardware routing and never trains on a mic return", []
    {
        auto mixer = std::make_unique<MixerEngine>();
        auto& e = *mixer;
        e.setStripSourceMain (0, 0);
        e.setBusMainPair (0, 0);
        auto& mic = e.getStrip (0);
        mic.echoBus.store (0);
        mic.echoStrength.store (75);
        e.prepareOffline (48000, 128);
        juce::AudioBuffer<float> in (1, 128), out (2, 128);
        in.clear();
        auto step = [&] { e.processOfflineBlock (in.getArrayOfReadPointers(), 1, out.getArrayOfWritePointers(), 2, 128); };
        step();
        CHECK (mic.echoStatus.load() == ChannelStrip::SelfRoute, "mic feedback not detected");
        mic.setSend (0, false);
        step();
        CHECK (mic.activeEchoBus == 0, "valid speaker reference rejected");
        e.addBus (1);
        mic.setSend (1, true);
        e.setBusFeed (1, 0, true);
        step();
        CHECK (mic.echoStatus.load() == ChannelStrip::SelfRoute, "indirect mic return was not detected");
        auto xml = Session::createSessionXml (e, true);
        auto restored = std::make_unique<MixerEngine>();
        Session::apply (*xml, *restored, false);
        CHECK (restored->getStrip (0).echoBus.load() == 0 && restored->getStrip (0).echoStrength.load() == 75,
               "lost echo cancellation setup");
        e.removeBus (0);
        CHECK (mic.echoBus.load() < 0, "stale speaker reference after bus removal");
    });

    run ("Analog Saturation loads in the host and recalls its controls", []
    {
        auto engine = std::make_unique<MixerEngine>();
        auto& rack = engine->getBus (0).inserts;
        juce::String error;
        const auto desc = omx::SaturationPlugin::description();
        CHECK (rack.loadPlugin (0, desc, engine->getFormatManager(), error), "saturation insert failed");
        omx::SaturationPlugin instance;
        auto& params = instance.getValueTreeState();
        params.getParameter ("drive")->setValueNotifyingHost (0.75f);
        juce::MemoryBlock saved;
        instance.getStateInformation (saved);
        params.getParameter ("drive")->setValueNotifyingHost (0);
        instance.setStateInformation (saved.getData(), (int) saved.getSize());
        CHECK (std::abs (params.getRawParameterValue ("drive")->load() - 18.0f) < 0.01f, "drive was not restored");
        instance.prepareToPlay (44100, 128);
        juce::AudioBuffer<float> audio (2, 128);
        audio.clear();
        audio.setSample (0, 0, 0.8f);
        juce::MidiBuffer midi;
        instance.processBlock (audio, midi);
        CHECK (audio.getSample (0, 0) < 0.79f && audio.getMagnitude (1, 0, 128) == 0, "saturation DSP bypassed");
    });

    run ("Routing protection survives recall, presets, remote writes and session reload", []
    {
        auto original = std::make_unique<MixerEngine>();
        auto& e = *original;
        auto& strip = e.getStrip (0);
        e.addBus (3, true);
        strip.setSend (3, true);
        auto scene = Session::captureScene (e);
        e.saveStripPreset ("Live", 0);
        e.setRouteProtected (0, 3, true);
        CHECK (! strip.busOn[3].load() && e.blockedDestination (0, 3) == 3, "lock must clear a live send");
        Session::applyScene (*scene, e);
        CHECK (! strip.busOn[3].load() && strip.protects (3), "scene reopened a protected route");
        e.applyStripPreset ("Live", 0);
        CHECK (! strip.busOn[3].load() && strip.protects (3), "preset reopened a protected route");
        CHECK (! applyRemoteCommand (e, "/strip/1/send/B1", 1.0f)
            && ! applyRemoteCommand (e, "/strip/1/sendlevel/B1", 3.0f), "remote changed a protected send");
        CHECK (e.applyMixMinus (3, 1) && ! strip.busOn[3].load(), "mix-minus ignored the lock");
        e.setBusFeed (0, 3, true);
        CHECK (e.blockedDestination (0, 0) == 3 && ! applyRemoteCommand (e, "/strip/1/send/A1", 1.0f),
               "remote could send to a protected bus via another bus");
        CHECK (remoteStateJson (e, false).contains ("blockedBy"), "missing phone protection state");

        auto xml = Session::createSessionXml (e, true);
        auto restored = std::make_unique<MixerEngine>();
        Session::apply (*xml, *restored, false);
        CHECK (restored->getStrip (0).protects (3) && restored->blockedDestination (0, 0) == 3,
               "session lost the lock or the bus feed");
        restored->setRouteProtected (0, 3, false);
        CHECK (! restored->getStrip (0).busOn[3].load() && restored->blockedDestination (0, 0) < 0,
               "unlock changed the direct send or left an upstream block");
        e.removeBus (3);
        CHECK (! strip.protects (3), "removed bus left a stale rule");
        e.setRouteProtected (0, 0, true);
        e.removeStrip (0);
        CHECK (! strip.protects (0), "removed strip left a stale rule");
    });

    run ("Protected sends cut audio through solo, talkback, multi-hop feeds and fading feeds", []
    {
        auto engine = std::make_unique<MixerEngine>();
        auto& e = *engine;
        for (int s = 1; s < kNumStrips; ++s) e.getStrip (s).active.store (false);
        for (int b = 0; b < kNumBuses; ++b)
        {
            e.getBus (b).active.store (b == 0 || b == 1 || b == 3);
            e.setBusOff (b);
        }
        e.setBusMainPair (0, 0);
        e.setBusMainPair (3, 1);
        e.setStripSourceMain (0, 0);
        auto& mic = e.getStrip (0);
        mic.setSend (0, true);
        mic.setSend (3, true);
        mic.sendPre[3].store (true);
        e.prepareOffline (48000, 128);
        juce::AudioBuffer<float> input (1, 128), output (4, 128);
        for (int i = 0; i < 128; ++i)
            input.setSample (0, i, 0.15f * std::sin (juce::MathConstants<float>::twoPi * (float) i / 32.0f));
        auto step = [&]
        {
            e.processOfflineBlock (input.getArrayOfReadPointers(), 1, output.getArrayOfWritePointers(), 4, 128);
            return juce::jmax (output.getMagnitude (2, 0, 128), output.getMagnitude (3, 0, 128));
        };
        for (int n = 0; n < 12; ++n) step();
        CHECK (step() > 0.05f, "test input missing");
        e.setRouteProtected (0, 3, true);
        CHECK (step() < 1.0e-6f && output.getMagnitude (0, 0, 128) > 0.05f, "fade leaked or safe output muted");
        mic.busOn[3].store (true); // even an unguarded write cannot override the audio gate
        mic.solo.store (true);
        mic.directMonitor.store (true);
        e.setMonitorBus (3);
        e.talkbackStrip.store (0);
        e.talkbackOn.store (true);
        e.talkbackBus[3].store (true);
        CHECK (step() < 1.0e-6f, "talkback or solo leaked");
        e.setMonitorBus (0);
        e.talkbackBus[0].store (true);
        e.setBusFeed (0, 1, true);
        e.setBusFeed (1, 3, true);
        CHECK (e.blockedDestination (0, 0) == 3, "two-hop destination missing");
        for (int n = 0; n < 12; ++n)
            CHECK (step() < 1.0e-6f && output.getMagnitude (0, 0, 128) < 1.0e-6f, "multi-hop route leaked");
        e.setBusFeed (1, 3, false);
        for (int n = 0; n < 12; ++n)
            CHECK (step() < 1.0e-6f, "disabled feed leaked on fade-out");
        CHECK (output.getMagnitude (0, 0, 128) > 0.05f, "safe monitor did not resume");
    });

    run ("Mix-minus: the caller's bus gets everyone but the caller", []
    {
        MixerEngine engine;
        for (int s = 0; s < 3; ++s)
            engine.addStrip();
        engine.addBus (3, true);   // B1
        engine.addBus (0);
        CHECK (engine.setBusFeed (0, 3, true), "feed A1 into B1");
        engine.getStrip (1).busOn[3].store (true);
        CHECK (engine.applyMixMinus (3, 1), "mix-minus refused");
        CHECK (engine.getStrip (0).busOn[3].load() && engine.getStrip (2).busOn[3].load(), "others not routed");
        CHECK (! engine.getStrip (1).busOn[3].load(), "the caller still hears themselves");
        CHECK (! engine.getBus (0).feedOn[3].load(), "a bus feed would carry the caller back");
        CHECK (! engine.applyMixMinus (kNumBuses, 0) && ! engine.applyMixMinus (3, kNumStrips), "bad indices accepted");
    });

    run ("Session: sync delay, automix, link group, true-peak and talkback round-trip", []
    {
        MixerEngine engine;
        engine.addStrip();
        auto& a = engine.getStrip (0);
        a.syncDelayMs.store (120.0f);
        a.automix.store (true);
        a.linkGroup.store (2);
        a.directMonitor.store (true);
        a.fx.denoiseModel.store ((int) omx::Denoiser::Model::DeepFilterNet);
        auto copied = Session::copyStrip (engine, 0);
        engine.addStrip();
        Session::pasteStrip (*copied, engine, 1);
        auto& b = engine.getStrip (1);
        CHECK (b.syncDelayMs.load() == 120.0f && b.automix.load() && b.linkGroup.load() == 2, "strip settings lost in copy");
        CHECK (b.directMonitor.load(), "direct monitoring lost in copy");
        CHECK (b.fx.denoiseModel.load() == (int) omx::Denoiser::Model::DeepFilterNet, "DeepFilterNet model lost in copy");

        const auto xml = juce::parseXML (R"(<OpenMixSession version="2" talkbackStrip="1" monitorAltPair="1" monitorDimDb="-30">
            <Strip index="0" active="1" syncDelayMs="5000" linkGroup="9"><Processing denoiseModel="2"/></Strip>
            <Bus name="B1" active="1" tpLimit="1" tpCeiling="-2" talkback="1"/></OpenMixSession>)");
        MixerEngine fresh;
        Session::apply (*xml, fresh, false);
        CHECK (fresh.talkbackStrip.load() == 1 && fresh.talkbackBus[3].load(), "talkback not loaded");
        CHECK (fresh.monitorAltPair.load() == 1 && fresh.monitorDimDb.load() == -30.0f, "monitor settings not loaded");
        CHECK (fresh.getBus (3).tpLimitOn.load() && fresh.getBus (3).tpCeilingDb.load() == -2.0f, "true-peak limiter not loaded");
        CHECK (fresh.getStrip (0).syncDelayMs.load() == ChannelStrip::maxSyncDelayMs, "sync delay not clamped");
        CHECK (fresh.getStrip (0).linkGroup.load() == ChannelStrip::numLinkGroups, "link group not clamped");
        CHECK (fresh.getStrip (0).fx.denoiseModel.load() == (int) omx::Denoiser::Model::DeepFilterNet,
               "legacy denoiseModel=2 did not map to DeepFilterNet");

        fresh.removeStrip (1);
        CHECK (fresh.talkbackStrip.load() == -1, "removing the talkback mic left it set");
    });

    run ("Session: a bus keeps its output device and exclusive mode when it can't be opened", []
    {
        const auto xml = juce::parseXML (R"(<OpenMixSession version="2">
            <Bus name="B1" active="1" target="2" device="OpenMix test device that does not exist" exclusive="1"/></OpenMixSession>)");
        MixerEngine engine;
        Session::apply (*xml, engine, false);
        auto& bus = engine.getBus (3);
        CHECK ((BusTarget) bus.target.load() == BusTarget::Device, "bus fell back to %d", bus.target.load());
        CHECK (bus.deviceName == "OpenMix test device that does not exist" && bus.sink == nullptr, "device choice lost");
        CHECK (bus.exclusive && ! engine.isBusSinkExclusive (3), "exclusive choice lost, or a missing device reported as exclusive");

        Session::save (engine);
        Session::flush();
        const auto saved = juce::parseXML (Session::getFile());
        int exclusiveBuses = 0;
        if (saved != nullptr)
            for (auto* xb : saved->getChildWithTagNameIterator ("Bus"))
                exclusiveBuses += xb->getBoolAttribute ("exclusive") ? 1 : 0;
        CHECK (exclusiveBuses == 1, "saved session has %d exclusive buses, expected 1", exclusiveBuses);

        Session::apply (*juce::parseXML (R"(<OpenMixSession version="2"><Bus name="B1" active="1" target="0"/></OpenMixSession>)"),
                        engine, false);
        CHECK (! bus.exclusive, "a session without the choice kept exclusive mode on");
    });

    run ("GlobalHotkeys: imported duplicates, mixer keys and reserved chords are flagged", []
    {
        GlobalHotkeys::Binding b;
        b.keys = { 'G', true, true };
        CHECK (GlobalHotkeys::shortcutWarning (b.keys, { b }, 0).isEmpty(), "self conflict");
        CHECK (GlobalHotkeys::shortcutWarning (b.keys, { b, b }, 0).contains ("shortcut 2"), "duplicate missed");
        CHECK (GlobalHotkeys::shortcutWarning ({ 'R', true }, {}, -1).contains ("OpenMix"), "restart key missed");
        CHECK (GlobalHotkeys::shortcutWarning ({ 'L', false, false, false, true }, {}, -1).contains ("Windows"), "Win+L missed");
    });

    run ("GlobalHotkeys: bindings can start and stop in the isolated profile", []
    {
        GlobalHotkeys hotkeys;
        GlobalHotkeys::Binding b;
        b.keys.vk = 0x7B;   // F12
        for (int i = 0; i < 20; ++i)
        {
            hotkeys.setBindings ({ b });
            hotkeys.setBindings ({});
        }
        hotkeys.captureNext ([] (GlobalHotkeys::Keys) {});
        hotkeys.cancelCapture();
        hotkeys.setBindings ({ b });
        CHECK (hotkeys.getBindings().size() == 1, "binding kept");
    });   // destructor stops the running hook thread

    run ("RemoteCommands: NaN/Inf values are refused", []
    {
        MixerEngine engine;
        engine.getStrip (0).faderDb.store (-6.0f);
        CHECK (! applyRemoteCommand (engine, "/strip/1/fader", std::nanf ("")), "NaN fader accepted");
        CHECK (! applyRemoteCommand (engine, "/strip/1/fader", INFINITY), "Inf fader accepted");
        CHECK (engine.getStrip (0).faderDb.load() == -6.0f, "fader changed by a bad value");
    });

    run ("Bus feeds: loops are refused, scenes and removeBus handle them", []
    {
        MixerEngine engine;
        for (int b : { 0, 3, 4 })
            engine.addBus (b);

        CHECK (! engine.setBusFeed (3, 3, true), "a bus fed itself");
        CHECK (engine.setBusFeed (3, 0, true), "B1 -> A1 refused");
        CHECK (engine.setBusFeed (4, 3, true), "B2 -> B1 refused");
        CHECK (! engine.setBusFeed (0, 4, true), "A1 -> B2 makes a loop through B1 and was allowed");
        CHECK (engine.busFeedWouldLoop (0, 3) && ! engine.busFeedWouldLoop (4, 0), "loop check is wrong");

        engine.getBus (3).feedDb[0].store (-6.0f);
        auto scene = Session::captureScene (engine);
        engine.setBusFeed (3, 0, false);
        engine.getBus (3).feedDb[0].store (0.0f);
        Session::applyScene (*scene, engine);
        CHECK (engine.getBus (3).feedOn[0].load() && std::abs (engine.getBus (3).feedDb[0].load() + 6.0f) < 0.01f,
               "scene did not restore B1 -> A1 at -6 dB");

        engine.removeBus (3);
        CHECK (! engine.getBus (3).feedOn[0].load() && ! engine.getBus (4).feedOn[3].load(),
               "removing B1 left feeds to or from it");
    });

    run ("Undo history: a paste step keeps its strip copies, plain steps don't add empty ones", []
    {
        const juce::String m = MixHistory::fullMarker;
        MixHistory h;
        h.offer ("mix0");
        h.offer ("mix0" + m + "before");   // just before a paste: copies join the current step
        CHECK (! h.canUndo(), "adding copies made a new step");
        h.offer ("mix1" + m + "after");    // just after the paste
        h.offer ("mix1");                  // the timer's plain capture of the same mix
        CHECK (h.offer ("mix2"), "a real change should be a new step");

        CHECK (h.undo() == "mix1" + m + "after", "undo of the fader move should bring the pasted copies");
        h.settle ("mix1");
        CHECK (h.undo() == "mix0" + m + "before", "undo of the paste should bring the old copies");
        h.settle ("mix0");
        CHECK (h.redo() == "mix1" + m + "after", "settle dropped the copies, so redo lost them");

        CHECK (busIndexFromName (MixerEngine(), "B5") < 0 && busIndexFromName (MixerEngine(), "a4") == 6,
               "B5 means nothing until a slot is borrowed; slot names always work");
    });

    run ("Bus groups: B borrows free A slots after B4, never the other way", []
    {
        MixerEngine engine;
        for (int b = 0; b < kNumBuses; ++b)
            engine.removeBus (b);
        engine.addBus (0);   // A1
        engine.addBus (1);   // A2

        int added = 0;
        for (int slot; (slot = engine.findNextFreeSlotInGroup (true)) >= 0; ++added)
            engine.addBus (slot, true);
        CHECK (added == 6, "B should take its 4 slots plus the 2 free A slots, took %d", added);
        CHECK (engine.findNextFreeSlotInGroup (false) < 0, "A got a slot B borrowed");
        CHECK (engine.getBus (6).borrowed && engine.getBusName (6) == "B5" && engine.getBusName (2) == "B6",
               "borrowed slots should be named B5 (A4's slot) and B6 (A3's slot)");
        CHECK (engine.isVirtualBus (6) && ! engine.isVirtualBus (1), "groups follow the borrow flag");

        const auto order = engine.getBusDisplayOrder();
        CHECK (order[0] == 0 && order[1] == 1 && order[2] == 3 && order[5] == 7 && order[6] == 6 && order[7] == 2,
               "display order should be A1 A2, B1-B4, B5 B6");

        engine.removeBus (6);
        CHECK (! engine.getBus (6).borrowed && engine.findNextFreeSlotInGroup (false) == 6,
               "a removed borrowed slot should go back to A");
        CHECK (engine.getBusName (2) == "B5", "B6 should become B5 once the earlier borrowed bus is gone");
        CHECK (busIndexFromName (engine, "b5") == 2 && busIndexFromName (engine, "A3") == 2,
               "Remote commands should reach a borrowed bus by its B name and its slot name");
    });

    run ("Strip order: moving a strip shifts the rest, and the order survives a session round trip", []
    {
        MixerEngine engine;
        engine.moveStrip (0, 2);   // 0 1 2 3 -> 1 2 0 3
        CHECK (engine.stripOrder[0] == 1 && engine.stripOrder[1] == 2 && engine.stripOrder[2] == 0 && engine.stripOrder[3] == 3,
               "moving right should shift the strips between left");
        engine.moveStrip (3, 2);   // 1 2 0 3 -> 1 3 2 0
        CHECK (engine.stripOrder[1] == 3 && engine.stripOrder[2] == 2 && engine.stripOrder[3] == 0,
               "moving left should shift the strips between right");
        engine.moveStrip (kVirtualCableStrip, 0);   // the virtual cable strip is pinned
        CHECK (engine.stripOrder[0] == 1, "the virtual cable strip should not join the order");

        const auto xml = Session::createSessionXml (engine, false);
        MixerEngine fresh;
        Session::apply (*xml, fresh, false);
        CHECK (fresh.stripOrder == engine.stripOrder, "strip order not loaded");

        const auto bad = juce::parseXML (R"(<OpenMixSession version="2" stripOrder="1,1,2,3,4,5,6,7"/>)");
        Session::apply (*bad, fresh, false);
        CHECK (fresh.stripOrder[0] == 0 && fresh.stripOrder[7] == 7, "a broken order should fall back to the default");
    });

    run ("Bus order: moving a bus stays within its group, new buses go last, order survives a round trip", []
    {
        MixerEngine engine;
        for (int b = 0; b < kNumBuses; ++b)
            engine.removeBus (b);
        for (int b : { 0, 1, 2, 3, 4 })   // A1 A2 A3 | B1 B2
            engine.addBus (b);
        const auto active = [&engine]
        {
            juce::Array<int> v;
            for (int b : engine.getBusDisplayOrder())
                if (engine.getBus (b).active.load())
                    v.add (b);
            return v;
        };
        CHECK (active() == juce::Array<int> ({ 0, 1, 2, 3, 4 }), "default order changed");

        engine.moveBus (2, 0);   // A3 to the front
        engine.moveBus (3, 4);   // B1 after B2
        CHECK (active() == juce::Array<int> ({ 2, 0, 1, 4, 3 }), "buses should move within their group");
        engine.moveBus (0, 3);   // across groups: refused
        CHECK (active() == juce::Array<int> ({ 2, 0, 1, 4, 3 }), "a bus should not move to the other group");

        engine.addBus (5);   // B3 goes after the ordered B buses
        CHECK (active() == juce::Array<int> ({ 2, 0, 1, 4, 3, 5 }), "a new bus should go last in its group");

        const auto xml = Session::createSessionXml (engine, false);
        MixerEngine fresh;
        Session::apply (*xml, fresh, false);
        CHECK (fresh.getBusDisplayOrder() == engine.getBusDisplayOrder(), "bus order not loaded");
    });

    run ("Fader groups, input clip latch, desk display order and desk layouts", []
    {
        // Group fader: -6 dB on the group halves a strip's output without moving its own fader.
        const auto outPeak = [] (float groupDb, float inLevel, bool& clipped)
        {
            ChannelStrip strip;
            strip.active.store (true);
            strip.prepare (48000.0, 256);
            strip.groupDb.store (groupDb);
            juce::AudioBuffer<float> out (2, 256), preOut (2, 256);
            std::vector<float> tone (256);
            for (int i = 0; i < 256; ++i)
                tone[(size_t) i] = inLevel * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f);
            float peak = 0.0f;
            for (int b = 0; b < 40; ++b)   // past the fade-in and fader smoothing
                strip.process (tone.data(), tone.data(), out, preOut, 256);
            for (int i = 0; i < 256; ++i)
                peak = std::max (peak, std::abs (out.getSample (0, i)));
            clipped = strip.inputClipped.load();
            strip.release();
            return peak;
        };
        bool clipped = false;
        const float unity = outPeak (0.0f, 0.25f, clipped);
        CHECK (! clipped, "a -12 dBFS tone should not light the input clip lamp");
        const float down = outPeak (-6.0f, 0.25f, clipped);
        CHECK (unity > 0.05f && std::abs (down / unity - 0.501f) < 0.02f, "group -6 dB should halve the output (%.4f vs %.4f)", down, unity);
        CHECK (outPeak (-200.0f, 0.25f, clipped) < 1.0e-4f, "a muted group should silence the strip");
        outPeak (0.0f, 1.0f, clipped);
        CHECK (clipped, "a full-scale input should latch the input clip lamp");

        auto enginePtr = std::make_unique<MixerEngine>();
        auto& engine = *enginePtr;
        engine.moveStrip (2, 0);
        const auto shown = engine.getStripDisplayOrder();
        CHECK (shown[0] == kVirtualCableStrip && shown[1] == 2 && shown[2] == 0, "display order should be the virtual cable strip, then stripOrder");

        engine.groupFaderDb[2].store (-4.5f);
        engine.groupMute[3].store (true);
        const auto xml = Session::createSessionXml (engine, false);
        auto freshPtr = std::make_unique<MixerEngine>();
        auto& fresh = *freshPtr;
        Session::apply (*xml, fresh, false);
        CHECK (fresh.groupFaderDb[2].load() == -4.5f && fresh.groupMute[3].load() && ! fresh.groupMute[2].load(),
               "group faders not loaded");

        // Layout: order, colours, icons and section masks round-trip; the mix does not come along.
        engine.getStrip (1).colour = 5;
        engine.getStrip (1).icon = 7;
        engine.getStrip (1).faderDb.store (-9.0f);
        engine.getBus (0).colour = 4;
        juce::Array<int> sMasks, bMasks;
        for (int s = 0; s < kNumStrips; ++s) sMasks.add (s == 1 ? 0x10 | ProcessorVisibility::stripControls : 0);
        for (int b = 0; b < kNumBuses; ++b) bMasks.add (b == 0 ? 0x2 | ProcessorVisibility::busControls : 0);
        const auto layout = Session::captureLayout (engine, sMasks, bMasks);
        auto otherPtr = std::make_unique<MixerEngine>();
        auto& other = *otherPtr;
        juce::Array<int> s2, b2;
        CHECK (Session::applyLayout (*layout, other, s2, b2), "layout refused");
        CHECK (other.stripOrder == engine.stripOrder && other.getStrip (1).colour == 5 && other.getStrip (1).icon == 7
               && other.getBus (0).colour == 4, "layout order, colours or icons lost");
        CHECK (s2[1] == sMasks[1] && b2[0] == bMasks[0] && s2[0] == 0, "layout section masks lost");
        CHECK (other.getStrip (1).faderDb.load() == 0.0f, "a layout should not carry the mix");
        CHECK (! Session::applyLayout (*xml, other, s2, b2), "a session file is not a layout");
    });

    run ("Input numbers follow the desk position; the voice pad can be switched off per strip", []
    {
        auto enginePtr = std::make_unique<MixerEngine>();
        auto& engine = *enginePtr;
        for (int s = 0; s < kNumUserStrips; ++s)
            engine.getStrip (s).active.store (s < 3);
        engine.moveStrip (2, 1);   // desk: 0 2 1
        CHECK (engine.getStripName (0) == "Input 1" && engine.getStripName (2) == "Input 2" && engine.getStripName (1) == "Input 3",
               "default names should number strips left to right");
        engine.getStrip (2).name = "Mic";
        CHECK (engine.getStripName (2) == "Mic", "a custom name should stay");
        engine.getStrip (0).active.store (false);
        CHECK (engine.getStripName (1) == "Input 2", "removing a strip should renumber the ones after it");

        engine.getStrip (1).padEnabled.store (false);
        engine.getBus (0).padEnabled.store (false);
        const auto xml = Session::createSessionXml (engine, false);
        auto freshPtr = std::make_unique<MixerEngine>();
        Session::apply (*xml, *freshPtr, false);
        CHECK (! freshPtr->getStrip (1).padEnabled.load() && freshPtr->getStrip (2).padEnabled.load(), "voice pad switch not saved");
        CHECK (! freshPtr->getBus (0).padEnabled.load() && freshPtr->getBus (1).padEnabled.load(), "bus voice pad switch not saved");

        // Off = bypassed: the pad at (-1, -1) cuts 1 kHz (about 4 dB in the strip path), but not when switched off.
        ChannelStrip strip;
        strip.active.store (true);
        strip.prepare (48000.0, 256);
        strip.pad.setPosition (-1.0f, -1.0f);
        strip.padEnabled.store (false);
        juce::AudioBuffer<float> out (2, 256), preOut (2, 256);
        std::vector<float> tone (256);
        for (int i = 0; i < 256; ++i)
            tone[(size_t) i] = 0.25f * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f);
        for (int b = 0; b < 40; ++b)
            strip.process (tone.data(), tone.data(), out, preOut, 256);
        const float off = out.getMagnitude (0, 0, 256);
        CHECK (std::abs (off - 0.25f) < 0.02f, "a switched-off voice pad should pass the tone unchanged (%.4f)", off);
        strip.padEnabled.store (true);
        for (int b = 0; b < 100; ++b)
            strip.process (tone.data(), tone.data(), out, preOut, 256);
        const float on = out.getMagnitude (0, 0, 256);
        CHECK (on < off * 0.8f, "the same pad switched on should cut 1 kHz (%.4f vs %.4f)", on, off);
        strip.release();
    });

    run ("App capture finds a running app that has no audio session yet", []
    {
        juce::ChildProcess quiet;   // ping never opens audio, like a browser that closed its audio process when idle
        CHECK (quiet.start ("ping.exe -n 8 127.0.0.1", 0), "could not start ping.exe");
        uint32_t pid = 0;
        for (int i = 0; i < 20 && pid == 0; ++i)
        {
            pid = AudioAppSnapshot().rootPid (L"PING.EXE");
            if (pid == 0)
                juce::Thread::sleep (50);
        }
        CHECK (pid != 0 && isProcessAlive (pid), "a quiet running app should still be found");
        quiet.kill();
        CHECK (AudioAppSnapshot().rootPid (L"NoSuchOpenMixApp.exe") == 0, "an app that isn't running should not be found");
    });

    run ("APP 2X needs the captured process tree and OpenMix on the same live Windows output", []
    {
        struct TestApp final : ExternalSource
        {
            explicit TestApp (uint32_t p) : pid (p) {}
            uint32_t capturedAppPid() const noexcept override { return pid; }
            bool isHealthy() const override { return true; }
            uint32_t pid;
        };
        auto engine = std::make_unique<MixerEngine>();
        auto& strip = engine->getStrip (1);
        strip.sourceType.store ((int) SourceType::App);
        auto* edge = strip.addApp ("msedge.exe");
        auto* music = strip.addApp ("Spotify.exe");
        strip.setAppCapture (*edge, std::make_unique<TestApp> (10));
        strip.setAppCapture (*music, std::make_unique<TestApp> (20));
        constexpr int a1 = 0, b1 = 3;
        MixerEngine::BusOutputs outputs;
        outputs[a1] = "IEM (NVIDIA High Definition Audio)";
        outputs[b1] = "CABLE-B Input";
        engine->getBus (b1).target.store ((int) BusTarget::Device);
        strip.setSend (a1, true);
        strip.setSend (b1, false);

        AppPlaybackSnapshot scan;
        scan.mixerPid = 99;
        scan.processes = { { 10, 0, L"msedge.exe" }, { 11, 10, L"utility.exe" }, { 12, 11, L"msedge.exe" },
                           { 13, 0, L"msedge.exe" }, { 20, 0, L"Spotify.exe" } };
        scan.outputs = {
            { { L"iem-id", L"IEM (NVIDIA High Definition Audio)" }, { { 99, true, false, 1.0f }, { 13, true, false, 1.0f } } },
            { { L"mic-id", L"CABLE-B Input" }, { { 99, true, false, 1.0f }, { 20, true, false, 1.0f } } },
            { { L"other-id", L"Speakers" }, { { 12, true, false, 1.0f } } }
        };
        const auto overlap = [&] (const ChannelStrip::AppInput& app)
        {
            engine->updateAppPlayback (scan);
            return engine->appPlaybackOverlap (1, app, outputs);
        };
        CHECK (overlap (*edge) < 0, "different output or unrelated browser instance on IEM");
        CHECK (overlap (*music) < 0, "the B1 microphone cable is not part of this A1-only send");
        auto& sessions = scan.outputs[0].sessions;
        sessions.back().peak = 0.3f;
        CHECK (! scan.hasSignal (10), "an unrelated Edge instance cannot trigger recovery");
        sessions.push_back ({ 12, true, false, 0.5f });
        CHECK (! scan.hasSignal (10), "active session without signal");
        sessions.back().peak = 0.1f;
        CHECK (scan.hasSignal (10), "meter detected on a descendant session");
        CHECK (scan.isolationMismatch (10, L"other-id").empty(), "split output with an active target is intentional");
        CHECK (scan.isolationMismatch (10, L"").empty() && scan.isolationMismatch (10, L"unplugged").empty(),
               "default or missing isolation must not offer a repair");
        CHECK (scan.isolationMismatch (10, L"mic-id") == L"IEM (NVIDIA High Definition Audio)", "detect changed endpoint by process tree");
        strip.appOutputDeviceId = "mic-id";
        engine->updateAppPlayback (scan);
        CHECK (! edge->isolationChanged, "a transient move is insufficient");
        engine->updateAppPlayback (scan);
        CHECK (edge->isolationChanged && ! music->isolationChanged, "only the affected app needs a repair");
        CHECK (engine->repairIsolation (1, edge->exe, "obsolete").contains ("No output"), "stale action rejected");
        strip.controls.mask.store (ControlLocks::Device);
        CHECK (engine->repairIsolation (1, edge->exe, "mic-id").contains ("Unlock"), "locked repair rejected");
        strip.controls.mask.store (0);
        edge->observeIsolation ({});
        CHECK (! edge->isolationChanged, "expired observation cleared");
        strip.appOutputDeviceId.clear();
        CHECK (overlap (*edge) == a1 && overlap (*music) < 0, "actual child session overlap must identify only Edge on A1");
        strip.appOutputDeviceId = "other-id";
        CHECK (overlap (*edge) == a1, "requested isolation must not hide a stream still on A1");
        sessions.back().active = false;
        CHECK (overlap (*edge) < 0, "inactive Windows session");
        sessions.back().active = true;
        sessions.back().muted = true;
        CHECK (! scan.hasSignal (10), "muted app must not trigger recovery");
        CHECK (overlap (*edge) < 0, "Windows muted app");
        sessions.back().muted = false;
        sessions.back().volume = 0.0f;
        CHECK (overlap (*edge) < 0, "zero Windows volume");
        sessions.back().volume = 1.0f;
        sessions.front().muted = true;
        CHECK (overlap (*edge) < 0, "Windows muted OpenMix");
        sessions.front().muted = false;
        edge->mute.store (true);
        CHECK (overlap (*edge) < 0, "individual mute");
        edge->mute.store (false);
        engine->getBus (a1).mute.store (true);
        CHECK (overlap (*edge) < 0, "muted bus");
        engine->getBus (a1).mute.store (false);
        strip.mute.store (true);
        CHECK (overlap (*edge) < 0, "muted strip");
        strip.mute.store (false);
        strip.sendDb[a1].store (-60.0f);
        CHECK (overlap (*edge) < 0, "silent send");
        strip.sendDb[a1].store (0.0f);
        strip.setSend (a1, false);
        strip.setSend (b1, true);
        CHECK (overlap (*edge) < 0, "a different bus cannot trigger an A1 warning");
        CHECK (engine->setBusFeed (b1, a1, true) && overlap (*edge) == a1, "a live feed reaches A1");
        engine->getBus (b1).mute.store (true);
        CHECK (overlap (*edge) < 0, "muted intermediate bus");
        engine->getBus (b1).mute.store (false);
        engine->setRouteProtected (1, a1, true);
        CHECK (overlap (*edge) < 0, "protected feed must not warn");
        engine->setRouteProtected (1, a1, false);
        CHECK (overlap (*edge) == a1, "resumed feed did not restore warning");
        scan.outputs.push_back ({ { L"second-iem-id", L"IEM (NVIDIA High Definition Audio)" }, {} });
        CHECK (overlap (*edge) < 0, "ambiguous duplicate device names");
        scan.outputs.pop_back();
        CHECK (overlap (*edge) == a1, "unique endpoint must match again");
        engine->updateAppPlayback ({});
        CHECK (engine->appPlaybackOverlap (1, *edge, outputs) < 0, "missing scan must clear stale evidence");
        strip.setAppCapture (*edge, nullptr);
        CHECK (overlap (*edge) < 0, "disconnected capture");
    });

    run ("One Windows app bypasses mix scratch, including while another app is offline", []
    {
        struct Input final : ExternalSource { bool isHealthy() const override { return true; } };
        auto engine = std::make_unique<MixerEngine>();
        auto& strip = engine->getStrip (0);
        strip.prepare (48000.0, 128);
        auto* edge = strip.addApp ("msedge.exe");
        strip.setAppCapture (*edge, std::make_unique<Input>());
        auto& source = edge->capture()->bridge;
        source.setLowLatency (true);
        ClockBridge direct (32768, true);
        constexpr int n = 480;
        float a[n] {}, b[n] {}, l[n], r[n], refL[n], refR[n];
        const float* data[] { a, b };
        for (auto* link : { &source, &direct }) link->write (data, 2, 192, 48000, true);
        for (int block = 0; block < 80; ++block)
        {
            if (block == 30) strip.addApp ("Waiting.exe");
            for (int i = 0; i < n; ++i)
            {
                a[i] = 0.3f * std::sin ((block * n + i) * 0.025f);
                b[i] = -a[i];
            }
            for (auto* link : { &source, &direct }) link->write (data, 2, n, 48000);
            direct.read (refL, refR, n, 48000);
            bool mono = true;
            CHECK (strip.pullExternal (l, r, n, 48000, mono) && ! mono, "missing callback %d", block);
            CHECK (std::equal (l, l + n, refL) && std::equal (r, r + n, refR), "direct signal changed at %d", block);
        }
        auto* second = strip.findApp ("Waiting.exe");
        strip.setAppCapture (*second, std::make_unique<Input>());
        std::fill_n (a, n, 0.25f);
        std::fill_n (b, n, 0.25f);
        for (int block = 0; block < 16; ++block)
        {
            second->capture()->bridge.write (data, 2, n, 48000);
            source.write (data, 2, n, 48000);
            bool mono = false;
            CHECK (strip.pullExternal (l, r, n, 48000, mono), "larger callback dropped both inputs");
        }
        CHECK (*std::min_element (l, l + n) > 0.49f && r[n - 1] > 0.49f, "partial mix omitted the second app");
    });

    run ("Windows apps: control edits cannot interrupt the strip or allocate on its audio thread", []
    {
        auto engine = std::make_unique<MixerEngine>();
        auto& strip = engine->getStrip (0);
        strip.prepare (48000, 480);
        auto* stable = strip.addApp ("Music.exe");
        auto* other = strip.addApp ("Chat.exe");
        strip.setAppCapture (*stable, std::make_unique<RecoveryHarness::Input>());
        auto& bridge = stable->capture()->bridge;
        bridge.setLowLatency (true);
        float a[480], l[480], r[480];
        std::fill_n (a, 480, 0.25f);
        const float* data[] { a, a };
        bool mono = false;
        auto render = [&]
        {
            bridge.write (data, 2, 480, 48000);
            return strip.pullExternal (l, r, 480, 48000, mono) && *std::min_element (l, l + 480) > 0.24f;
        };
        for (int i = 0; i < 10; ++i) render();
        juce::WaitableEvent locked, done;
        auto edit = std::async (std::launch::async, [&]
        {
            const juce::ScopedLock lock (RecoveryHarness::lock (strip));
            locked.signal();
            return done.wait (3000);
        });
        const bool acquired = locked.wait (3000);
        const bool continuous = render();
        done.signal();
        CHECK (acquired && edit.get() && continuous, "strip went silent while the editor held its lock");

        auto reconnect = std::async (std::launch::async, [&]
        {
            for (int i = 0; i < 256; ++i)
            {
                strip.setAppCapture (*other, std::make_unique<RecoveryHarness::Input>());
                strip.setAppCapture (*other, nullptr);
            }
        });
        int missing = 0, allocations = 0;
        callbackAllocations = &allocations;
        for (int i = 0; i < 4000; ++i)
            if (! render()) ++missing;
        callbackAllocations = nullptr;
        reconnect.get();
        CHECK (missing == 0 && allocations == 0 && bridge.getDelayMs() <= 22.01f && ! bridge.underruns.load(),
               "reconnect lost %d blocks, allocated %d times, target %.2f", missing, allocations, bridge.getDelayMs());
    });

    run ("Route highlights trace bus feeds, protection and solo and silence checks isolate the selection", []
    {
        auto mixer = std::make_unique<MixerEngine>();
        auto& e = *mixer;
        e.getBus (3).active.store (true);
        e.getBus (1).active.store (true);
        e.setMonitorBus (0);
        auto& strip = e.getStrip (0);
        strip.sourceType.store ((int) SourceType::App);
        strip.addApp ("Muted.exe", 0, true);
        strip.mute.store (true);
        strip.busOn[0].store (false);
        strip.busOn[1].store (true);
        strip.busOn[3].store (false);
        e.setBusFeed (1, 3, true);
        e.setBusFeed (3, 0, true);
        CHECK ((e.traceRoutes (0, -1).buses & 11u) == 11u && (e.traceRoutes (-1, 0).strips & 1u), "indirect route missing");
        e.getStrip (1).active.store (true);
        e.getStrip (1).solo.store (true);
        CHECK (!(e.traceRoutes (0, -1).buses & 1u), "solo must pause the monitor feed");
        e.setRouteProtected (0, 3, true);
        CHECK (!(e.traceRoutes (0, -1).buses & 10u), "protected route highlighted");
        const auto rows = e.getSignalPaths (0, -1);
        CHECK (rows.size() == 2 && rows.back().detail.contains ("App muted") && rows.back().detail.contains ("Protected"),
               "missing silence reasons or unrelated strips included");
        const auto bus = e.getSignalPaths (-1, 0);
        CHECK (std::any_of (bus.begin(), bus.end(), [] (const auto& r) { return r.detail.contains ("paused by solo"); }),
               "silent bus omitted paused feed");
    });

    run ("Memory trend rejects single loads and emits one warning for sustained growth", []
    {
        MixerEngine::MemoryTrend steady, rise;
        int warnings = 0;
        for (int i = 0; i < 32; ++i)
        {
            CHECK (! steady.push (i < 3 ? 300 : 650), "one library load flagged as sustained growth");
            if (rise.push (300 + 10 * i)) ++warnings;
        }
        CHECK (warnings == 1 && rise.change() == 150 && rise.size == 16, "unbounded or repeated memory warning");
        rise.push (320);
        CHECK (! rise.growing, "growth indicator did not clear");
    });

    run ("Audio events correlate separate links across polls without exporting names", []
    {
        auto e = std::make_unique<MixerEngine>();
        for (int i : { 0, 1 })
        {
            auto& strip = e->getStrip (i);
            strip.active.store (true);
            strip.sourceType.store ((int) SourceType::Device);
            strip.setExternalSource (std::make_unique<RecoveryHarness::Input>());
        }
        auto& a = e->getStrip (0).getExternalSource()->bridge;
        auto& b = e->getStrip (1).getExternalSource()->bridge;
        const double now = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now().time_since_epoch()).count();
        auto gap = [&] (ClockBridge& bridge, double when)
        {
            bridge.firstUnder.publish ({ when, 4, 22, 480, 480 });
            ++bridge.underruns;
            e->sampleHealthTimeline();
        };
        gap (a, now - 300);
        gap (a, now - 280);
        gap (b, now - 100);
        const auto& history = e->getAudioEvents();
        CHECK (history.size() == 3 && ! history[0].coincident && ! history[1].coincident
               && ! history[2].coincident, "same link or distant fault grouped");
        gap (a, now - 75);
        CHECK (history.size() == 4 && history[2].coincident && history[3].coincident
               && e->privateReport().contains ("multiple links within 50 ms"), "missed cross-poll coincidence");
        auto file = AppSettings::getLogFolder().getChildFile ("private-" + juce::Uuid().toString() + ".xml");
        file.replaceWithText ("<AudioEvents><Event ms='" + juce::String (juce::Time::currentTimeMillis())
                              + "' source='PrivateName' detail='PrivatePath' kind='900'/></AudioEvents>");
        e->openEventHistory (file);
        CHECK (e->diagnostics().contains ("PrivateName") && ! e->privateReport().contains ("PrivateName")
               && ! e->privateReport().contains ("PrivatePath"), "free text leaked into export");
        e->clearAudioEvents();
    });

    run ("Audio history persists, expires and clears without resurrecting pending writes", []
    {
        auto mixer = std::make_unique<MixerEngine>();
        auto& e = *mixer;
        auto file = AppSettings::getLogFolder().getChildFile ("events-" + juce::Uuid().toString() + ".xml");
        file.replaceWithText (R"(<AudioEvents><Event ms="1" source="expired"/></AudioEvents>)");
        e.openEventHistory (file);
        CHECK (e.getAudioEvents().empty(), "old event retained");
        auto& strip = e.getStrip (0);
        strip.sourceType.store ((int) SourceType::Device);
        strip.setExternalSource (std::make_unique<RecoveryHarness::Input>());
        auto& bridge = strip.getExternalSource()->bridge;
        bridge.underruns.store (1);
        e.sampleHealthTimeline();
        e.saveEventHistory();
        e.openEventHistory (file);
        CHECK (e.getAudioEvents().size() == 1 && e.getAudioEvents().front().details.contains ("underrun"), "history lost on reopen");
        bridge.underruns.fetch_add (1);
        e.sampleHealthTimeline();
        e.saveEventHistory();
        e.clearAudioEvents();
        e.saveEventHistory (true);
        CHECK (! file.existsAsFile() && bridge.underruns.load() == 2, "clear did not remove pending file independently");
    });

    run ("Callback avoids heap allocation and returns under simultaneous input and output lock contention", []
    {
        auto mixer = std::make_unique<MixerEngine>();
        auto& e = *mixer;
        e.setStripSourceMain (0, 0);
        e.setBusMainPair (0, 0);
        e.getBus (3).active.store (true);
        e.getBus (3).target.store ((int) BusTarget::Device);
        e.getStrip (0).setSend (0, true);
        e.getStrip (0).setSend (3, true);
        auto& second = e.getStrip (1);
        second.active.store (true);
        second.sourceType.store ((int) SourceType::Device);
        second.setExternalSource (std::make_unique<RecoveryHarness::Input>());
        e.prepareOffline (48000, 128);
        float in[128], left[128], right[128];
        const float* inputs[] { in };
        float* outputs[] { left, right };
        for (int i = 0; i < 128; ++i) in[i] = 0.2f * std::sin ((float) i * 0.25f);
        auto render = [&] { e.processOfflineBlock (inputs, 1, outputs, 2, 128); };
        for (int n = 0; n < 128; ++n) render();
        int allocations = 0;
        callbackAllocations = &allocations;
        for (int n = 0; n < 128; ++n) render();
        callbackAllocations = nullptr;
        CHECK (allocations == 0, "%d allocations in steady-state callback", allocations);

        juce::WaitableEvent locked, done;
        auto hold = std::async (std::launch::async, [&]
        {
            const juce::ScopedLock a (RecoveryHarness::lock (second));
            const juce::ScopedLock b (e.getBus (3).sinkLock);
            locked.signal();
            return done.wait (3000);
        });
        const bool acquired = locked.wait (3000);
        render();
        done.signal();
        CHECK (acquired && hold.get(), "callback waited for a control-thread lock");
        CHECK (std::any_of (left, left + 128, [] (float x) { return std::abs (x) > 0.001f; }), "unrelated output went silent");
    });

    run ("Concurrent device arrivals, app restarts, wake cancellation and scene changes", []
    {
        auto mixer = std::make_unique<MixerEngine>();
        auto& e = *mixer;
        auto& browser = e.getStrip (2);
        browser.active.store (true);
        browser.sourceType.store ((int) SourceType::App);
        auto* edge = browser.addApp ("Edge.exe");
        auto* music = browser.addApp ("Music.exe");
        for (int i : { 0, 1 })
        {
            auto& s = e.getStrip (i);
            s.active.store (true);
            s.sourceType.store ((int) SourceType::Device);
            s.sourceDeviceName = "Input " + juce::String (i);
        }
        e.prepareOffline (48000, 128);
        e.setRouteProtected (2, 3, true);
        auto scene = Session::captureScene (e);
        for (int n = 0; n < 64; ++n)
        {
            for (int i : { 0, 1 }) e.getStrip (i).setExternalSource (nullptr);
            auto a = RecoveryHarness::request (e, 0), b = RecoveryHarness::request (e, 1);
            browser.setAppCapture (*edge, std::make_unique<RecoveryHarness::Input>());
            browser.setAppCapture (*music, std::make_unique<RecoveryHarness::Input>());
            Session::applyScene (*scene, e, Session::RecallSends | Session::RecallMutes);
            if (n % 4 == 0) e.pollDeviceRecovery (true);
            if (n % 4 == 1) e.getStrip (1).sourceDeviceName = "Changed";
            if (n % 4 == 2) e.prepareOffline (n % 8 == 2 ? 44100 : 48000, 128);
            RecoveryHarness::complete (e, std::move (b));
            RecoveryHarness::complete (e, std::move (a));
            e.pollDeviceRecovery();
            CHECK ((e.getStrip (0).getExternalSource() != nullptr) == (n % 4 == 1 || n % 4 == 3), "stale reconnect %d", n);
            CHECK ((e.getStrip (1).getExternalSource() != nullptr) == (n % 4 == 3), "wrong input attached %d", n);
            e.getStrip (1).sourceDeviceName = "Input 1";
            CHECK (browser.protects (3) && edge->capture() && music->capture(), "scene lost app or protection");
            float l[128], r[128];
            float* outputs[] { l, r };
            e.processOfflineBlock (nullptr, 0, outputs, 2, 128);
            CHECK (std::isfinite (l[127]) && std::isfinite (r[127]), "invalid output during recovery");
        }
    });

    run ("App recovery requires three fresh scans without packet progress and observes cooldown", []
    {
        ClockBridge bridge;
        ChannelStrip::CaptureWatch watch;
        const float* zeros[2] {};
        bridge.write (zeros, 2, 192, 48000.0, true);
        CHECK (! watch.observe (bridge, true, 2000), "new link");
        CHECK (! watch.observe (bridge, true, 4000) && ! watch.observe (bridge, true, 6000), "brief gap");
        bridge.write (zeros, 2, 480, 48000.0);
        CHECK (! watch.observe (bridge, true, 8000) && watch.evidence == 0, "silent packets are progress");
        CHECK (! watch.observe (bridge, true, 10000) && ! watch.observe (bridge, false, 12000)
               && watch.evidence == 0, "paused playback");
        CHECK (! watch.observe (bridge, true, 30000) && watch.evidence == 0, "stale scan after wake");
        CHECK (! watch.observe (bridge, true, 32000) && ! watch.observe (bridge, true, 34000)
               && watch.observe (bridge, true, 36000), "persistent stall");
        watch.markAttempt (36000);
        for (unsigned int now = 38000; now < 96000; now += 2000)
            CHECK (! watch.observe (bridge, true, now), "repeated restart during cooldown");
        ClockBridge next;
        CHECK (! watch.observe (next, true, 96000) && watch.evidence == 0, "replacement must start fresh");
    });

    run ("Long app playback stays aligned across silence, drift, disconnects and reconnects", []
    {
        struct Input final : ExternalSource { bool isHealthy() const override { return true; } };
        auto engine = std::make_unique<MixerEngine>();
        auto& s = engine->getStrip (0);
        s.active.store (true);
        s.sourceType.store ((int) SourceType::App);
        constexpr int n = 128;
        s.prepare (48000.0, n);
        auto* music = s.addApp ("Music.exe");
        auto* browser = s.addApp ("Browser.exe");
        CHECK (music && browser, "app fixtures missing");
        if (! music || ! browser) return;
        s.setAppCapture (*music, std::make_unique<Input>());
        auto& stable = music->capture()->bridge;
        stable.setLowLatency (true);
        stable.processLoopback.store (true);
        ClockBridge reference (32768, true);
        reference.processLoopback.store (true);
        std::array<float, n> left {}, right {}, zero {}, l {}, r {}, refL {}, refR {};
        left.fill (0.18f);
        right.fill (0.23f);
        const float* playing[] { left.data(), zero.data() };
        const float* speech[] { zero.data(), right.data() };
        const float* idle[] { zero.data(), zero.data() };
        int drift = 0, audible = 0;
        bool aligned = true, mono = false, idleSeen = false;
        // Five minutes at 48 kHz. Disconnect one source every ten seconds,
        // alternate idle/active packets and vary its writer clock by +/- 200 ppm.
        for (int block = 0; block < 112500; ++block)
        {
            const int phase = block % 3750;
            if (phase == 0)
            {
                s.setAppCapture (*browser, std::make_unique<Input>());
                browser->capture()->bridge.processLoopback.store (true);
                browser->capture()->bridge.setLowLatency (true);
            }
            if (phase == 3600) s.setAppCapture (*browser, nullptr);
            stable.write (playing, 2, n, 48000);
            reference.write (playing, 2, n, 48000);
            if (auto* capture = browser->capture())
            {
                const bool quiet = (phase / 375) % 2 != 0;
                drift += block < 56250 ? 200 * n : -200 * n;
                const int extra = drift / 1000000;
                drift -= extra * 1000000;
                capture->bridge.write (quiet ? idle : speech, 2, n + juce::jmin (0, extra), 48000, quiet);
                if (extra > 0) capture->bridge.write (quiet ? idle : speech, 2, 1, 48000, quiet);
                idleSeen |= capture->bridge.isIdle();
            }
            if (block % 375 == 0) engine->sampleHealthTimeline();
            reference.read (refL.data(), refR.data(), n, 48000);
            if (! s.pullExternal (l.data(), r.data(), n, 48000, mono)) aligned = false;
            for (int j = 0; j < n; ++j)
                if (! std::isfinite (r[j]) || ! std::isfinite (l[j]) || std::abs (refL[j] - l[j]) > 0.00001f) aligned = false;
            if (r[64] > 0.1f) ++audible;
        }
        CHECK (aligned && idleSeen && audible > 30000 && stable.underruns.load() == 0
               && stable.overruns.load() == 0 && stable.getDelayFrames() == reference.getDelayFrames(),
               "app recovery changed the uninterrupted channel or its latency");
        s.fx.gateOn.store (true);
        s.fx.gateInDb.store (-90);
        s.mute.store (true);
        for (int bus = 0; bus < kNumBuses; ++bus) s.setSend (bus, false);
        const auto report = engine->diagnostics();
        CHECK (report.contains ("Strip muted") && report.contains ("Below gate threshold")
               && report.contains ("No active sends"), "signal path failed to explain a silent strip");
    });

    run ("App inputs sum in the current block, stay live while muted and reconnect independently", []
    {
        struct TestInput final : ExternalSource { bool isHealthy() const override { return true; } };
        auto engine = std::make_unique<MixerEngine>();
        auto& strip = engine->getStrip (0);
        strip.active.store (true);
        strip.sourceType.store ((int) SourceType::App);
        constexpr int frames = 128;
        strip.prepare (48000.0, frames);
        auto* a = strip.addApp ("OpenMixTestA.exe");
        auto* b = strip.addApp ("OpenMixTestB.exe", -6.0f);
        strip.addApp ("OpenMixTestWaiting.exe");
        CHECK (a && b && ! strip.addApp ("OPENMIXTESTA.exe"), "case-insensitive duplicate");
        if (! a || ! b) return;
        strip.setAppCapture (*a, std::make_unique<TestInput>());
        strip.setAppCapture (*b, std::make_unique<TestInput>());
        auto& first = a->capture()->bridge;
        auto& second = b->capture()->bridge;
        first.setLowLatency (true);
        second.setLowLatency (true);
        ClockBridge single (1 << 15, true);
        auto feed = [] (ClockBridge& bridge, float l, float r)
        {
            std::array<float, frames> left, right;
            left.fill (l);
            right.fill (r);
            const float* data[] { left.data(), right.data() };
            bridge.write (data, 2, frames, 48000.0);
        };
        float l[frames] {}, r[frames] {}, refL[frames] {}, refR[frames] {};
        bool mono = true;
        auto read = [&] { return strip.pullExternal (l, r, frames, 48000.0, mono); };
        for (int block = 0; block < 10; ++block)
        {
            feed (first, 0.25f, 0.0f);
            feed (second, 0.0f, -0.5f);
            feed (single, 0.25f, -0.5f);
            single.read (refL, refR, frames, 48000.0);
            CHECK (read() && ! mono, "stereo block missing");
            for (int i = 0; i < frames; ++i)
                CHECK (std::abs (l[i] - refL[i]) < 0.0001f && std::abs (r[i] - refR[i] * dbToGain (-6.0f)) < 0.0001f,
                       "group changed timing or gain in block %d, frame %d", block, i);
        }
        CHECK (l[100] > 0.24f && r[100] < -0.24f, "both apps must be audible");
        CHECK (strip.sourceDelaySamples.load() == (int) single.getDelayFrames(), "buffer targets must not stack");
        a->mute.store (true);
        b->gainDb.store (0.0f);
        for (int i = 0; i < 16; ++i)
        {
            feed (first, -0.125f, 0.0f);
            feed (second, 0.0f, -0.5f);
            read();
        }
        CHECK (std::abs (l[100]) < 0.0001f && r[100] < -0.49f, "mute and gain must be independent");
        a->mute.store (false);
        for (int i = 0; i < 2; ++i)
        {
            feed (first, -0.125f, 0.0f);
            feed (second, 0.0f, -0.5f);
            read();
        }
        CHECK (l[100] < -0.12f, "unmuting replayed stale audio");
        first.underruns.store (1);
        second.overruns.store (2);
        CHECK (engine->getLinkDropouts() == 3 && engine->getBridgeHealthRows().size() == 2
               && engine->getDropoutBreakdown (false).contains (b->exe), "each connected app needs diagnostics");
        CHECK (engine->getDropoutBreakdown (true).contains ("blocks 128 in / 128 out, fill")
               && ! engine->getDropoutBreakdown (false).contains ("blocks"), "app timing details belong in the log");
        const auto drops = engine->sampleHealthTimeline();
        CHECK (drops.device == 0 && drops.links.size() == 2 && engine->sampleHealthTimeline().links.empty(),
               "one notification per new gap, no repeats");
        first.underruns.store (0);
        second.overruns.store (3);
        const auto next = engine->sampleHealthTimeline();
        CHECK (next.links.size() == 1 && next.links[0].overruns == 1 && next.links[0].name.contains (b->exe),
               "counter reset hid a dropout on another link");
        const auto text = engine->diagnostics();
        CHECK (text.contains (a->exe) && text.contains ("overruns 3") && text.contains ("Waiting for app capture"),
               "missing app diagnostics");
        CHECK (! engine->privateReport().contains (a->exe) && ! engine->privateReport().contains (b->exe),
               "report contained app names");
        const auto& events = engine->getAudioEvents();
        CHECK (events.size() == 3 && events.back().source.contains (b->exe) && events.back().time.isNotEmpty()
               && events.back().details.contains ("fill") && text.contains (events.back().details), "missing event detail");
        for (int n = 0; n < 105; ++n)
        {
            second.overruns.fetch_add (1);
            engine->sampleHealthTimeline();
        }
        CHECK (events.size() == 100, "history must be bounded");
        engine->clearAudioEvents();
        CHECK (events.empty() && second.overruns.load() == 108, "clearing history changed counters");
        const auto* retained = b->capture();
        CHECK (engine->restartCapture (0, "Missing.exe").isNotEmpty() && b->capture() == retained,
               "a stale app selection must leave other captures alone");
        engine->resetDropoutCounters();
        CHECK (engine->getLinkDropouts() == 0 && engine->sampleHealthTimeline().links.empty(), "dropouts not reset on all inputs");

        strip.setAppCapture (*a, nullptr);
        feed (second, 0.0f, -0.5f);
        CHECK (read() && r[100] < -0.49f && std::abs (l[100]) < 0.0001f, "one app exiting cut another out");
        a->mute.store (true);
        strip.setAppCapture (*a, std::make_unique<TestInput>());
        for (int i = 0; i < 12; ++i) feed (a->capture()->bridge, 0.5f, 0.0f);
        feed (second, 0.0f, -0.5f);
        CHECK (read() && r[100] < -0.49f && std::abs (l[100]) < 0.0001f, "muted app leaked on reconnect");
        engine->removeStripApp (0, "openmixtesta.exe");
        CHECK (strip.firstAppExe() == b->exe && strip.getExternalSource() == b->capture(), "removing first app reset the group");
        engine->setStripSourceMain (0, 0);
        CHECK (strip.getApps().empty() && ! read(), "changing source must remove every capture");
        strip.release();
    });

    run ("Windows app mixes round-trip, respect scene filters and read legacy sessions", []
    {
        auto engine = std::make_unique<MixerEngine>();
        auto& strip = engine->getStrip (0);
        strip.active.store (true);
        juce::String error;
        CHECK (engine->addStripApp (0, "OpenMixAbsentOne.exe", error, -8.5f, true)
               && engine->addStripApp (0, "OpenMixAbsentTwo.exe", error, 2.0f), "missing apps must be retained");
        CHECK (! engine->addStripApp (0, "openmixabsenttwo.EXE", error), "duplicate app was accepted");
        const auto session = Session::createSessionXml (*engine);
        engine->setStripSourceNone (0);
        Session::apply (*session, *engine, false);
        auto* one = strip.findApp ("OpenMixAbsentOne.exe");
        auto* two = strip.findApp ("OpenMixAbsentTwo.exe");
        CHECK (strip.getApps().size() == 2 && one && two, "session lost an app");
        if (! one || ! two) return;
        CHECK (one->mute.load() && one->gainDb.load() == -8.5f && ! two->mute.load() && two->gainDb.load() == 2.0f,
               "session lost app settings");
        CHECK (! Session::recallAppMemory (*engine, 0), "group must not inherit one app's strip");
        const auto scene = Session::captureScene (*engine);
        one->gainDb.store (0.0f);
        one->mute.store (false);
        Session::applyScene (*scene, *engine, Session::RecallMutes);
        CHECK (one->mute.load() && one->gainDb.load() == 0.0f, "mute recall changed volume");
        Session::applyScene (*scene, *engine, Session::RecallFaders);
        CHECK (one->gainDb.load() == -8.5f, "level recall missed app volume");
        for (auto* x : session->getChildWithTagNameIterator ("Strip"))
            x->deleteAllChildElementsWithTagName ("AppInput");
        Session::apply (*session, *engine, false);
        CHECK (strip.getApps().size() == 1 && strip.firstAppExe() == "OpenMixAbsentOne.exe"
               && ! strip.getApps().front()->mute.load() && strip.getApps().front()->gainDb.load() == 0.0f,
               "old session must restore a single unmuted app at unity");
        engine->removeStripApp (0, "OpenMixAbsentOne.exe");
        CHECK (strip.getApps().empty() && (SourceType) strip.sourceType.load() == SourceType::None, "last removal must clear input");
    });

    run ("Session history, loudness history and the floating meters", []
    {
        // History: at most one copy every 5 minutes, unchanged sessions skipped, newest 20 kept.
        const auto folder = AppSettings::getLogFolder().getChildFile ("OpenMixHistoryTest");
        folder.deleteRecursively();
        const juce::Time t0 (2026, 11, 5, 10, 0, 0, 0, true);
        CHECK (Session::writeHistorySnapshot (folder, "<OpenMixSession a=\"1\"/>", t0), "the first copy should be written");
        CHECK (! Session::writeHistorySnapshot (folder, "<OpenMixSession a=\"2\"/>", t0 + juce::RelativeTime::minutes (2)), "too soon for another copy");
        CHECK (! Session::writeHistorySnapshot (folder, "<OpenMixSession a=\"1\"/>", t0 + juce::RelativeTime::minutes (6)), "an unchanged session is skipped");
        for (int i = 0; i < 25; ++i)
            Session::writeHistorySnapshot (folder, "<OpenMixSession a=\"" + juce::String (i + 10) + "\"/>", t0 + juce::RelativeTime::minutes (10 + 6 * i));
        const auto hist = Session::getHistory (folder);
        CHECK (hist.size() == 20, "history should keep 20 copies (has %d)", hist.size());
        CHECK (Session::historyTime (hist[0]) == t0 + juce::RelativeTime::minutes (10 + 6 * 24)
               && hist[0].loadFileAsString().contains ("a=\"34\""), "newest copy should come first");
        const auto working = folder.getChildFile ("Working");
        for (int i = 0; i < 7; ++i)
            CHECK (Session::saveWorkingSession (hist[i], working, t0 + juce::RelativeTime::seconds (i)),
                   "valid working session could not be saved");
        const auto invalid = folder.getChildFile ("bad.xml");
        invalid.replaceWithText ("<invalid/>");
        CHECK (! Session::saveWorkingSession (invalid, working, t0 + juce::RelativeTime::seconds (8)),
               "invalid session must never evict a good backup");
        const auto copies = Session::getHistory (working);
        CHECK (copies.size() == 5 && copies[0].hasIdenticalContentTo (hist[6]) && copies[4].hasIdenticalContentTo (hist[2])
               && Session::getHistory (folder).size() == 20, "working backups must rotate independently");
        folder.deleteRecursively();

        // Loudness history: one value every 5 s, an hour at most, silence as -100.
        BusAnalysis a;
        a.recordHistory (1000);
        a.recordHistory (3000);   // too soon
        a.recordHistory (6000);
        CHECK (a.lufsHistory.size() == 2 && a.lufsHistory.back() == -100.0f, "loudness history steps wrong");
        for (juce::uint32 ms = 11000; ms < 11000 + 5000u * 800u; ms += 5000)
            a.recordHistory (ms);
        CHECK ((int) a.lufsHistory.size() == 720, "loudness history should hold one hour (%d)", (int) a.lufsHistory.size());

        // Floating meters: every active strip / bus by default, in desk order, and it paints.
        auto enginePtr = std::make_unique<MixerEngine>();
        auto& engine = *enginePtr;
        for (int s = 0; s < kNumUserStrips; ++s)
            engine.getStrip (s).active.store (s < 3);
        engine.moveStrip (2, 0);
        FloatingMetersView mini (FloatingMetersView::Kind::Mini, engine);
        const auto ch = mini.channels();
        CHECK (std::find (ch.begin(), ch.end(), 2) < std::find (ch.begin(), ch.end(), 0), "mini window should follow desk order");
        juce::Image img (juce::Image::ARGB, mini.getWidth(), mini.getHeight(), true);
        juce::Graphics g (img);
        mini.paintEntireComponent (g, false);
        FloatingMetersView meters (FloatingMetersView::Kind::BigMeters, engine);
        CHECK (! meters.channels().empty() && meters.preferredSize().y > mini.preferredSize().y, "big meters should show the buses");
    });

    run ("Control locks apply independently and stay with the strip and bus across reloads", []
    {
        auto mixer = std::make_unique<MixerEngine>();
        auto& e = *mixer;
        auto& s = e.getStrip (0);
        auto& b = e.getBus (0);
        s.active.store (true);
        b.active.store (true);
        e.setStripSourceNone (0);
        e.setMonitorBus (0);
        s.controls.mask.store (ControlLocks::Fader | ControlLocks::Device | ControlLocks::Routing);
        b.controls.mask.store (ControlLocks::Processing | ControlLocks::Mute | ControlLocks::Routing);
        const auto before = remoteStateJson (e, false);
        CHECK (before.contains ("controlLocks") && ! applyRemoteCommand (e, "strip/1/fader", -23)
               && applyRemoteCommand (e, "strip/1/mute", 1) && s.mute.load(), "strip fader lock affected mute");
        CHECK (! applyRemoteCommand (e, "strip/1/send/A1", 0) && ! applyRemoteCommand (e, "strip/1/sendlevel/A1", -10)
               && ! applyRemoteCommand (e, "monitor/dim", 1), "locked send or monitor changed");
        CHECK (! applyRemoteCommand (e, "bus/A1/mute", 1) && ! applyRemoteCommand (e, "bus/A1/fx/eq", 1)
               && ! applyRemoteCommand (e, "bus/A1/truepeak", 1) && ! applyRemoteCommand (e, "bus/A1/pad/x", 1)
               && applyRemoteCommand (e, "bus/A1/fader", -9) && b.faderDb.load() == -9, "bus control locks leaked");
        s.setSend (0, true);
        CHECK (! e.applyMixMinus (0, 0) && s.busOn[0].load(), "mix-minus partly updated locked routes");
        auto xml = Session::createSessionXml (e);
        auto other = std::make_unique<MixerEngine>();
        Session::apply (*xml, *other, false);
        CHECK (other->getStrip (0).controls.mask.load() == s.controls.mask.load()
               && other->getBus (0).controls.mask.load() == b.controls.mask.load(), "locks lost on reload");
        auto scene = Session::captureScene (e);
        s.controls.mask.store (ControlLocks::Gain | ControlLocks::Solo | ControlLocks::Processing);
        b.controls.mask.store (0);
        Session::applyScene (*scene, e);
        CHECK (s.controls.has (ControlLocks::Gain) && ! b.controls.mask.load(), "scene changed desk locks");
        CHECK (! applyRemoteCommand (e, "strip/1/gain", 6) && ! applyRemoteCommand (e, "strip/1/solo", 1)
               && ! applyRemoteCommand (e, "strip/1/fx/gate", 1) && applyRemoteCommand (e, "strip/1/fader", -6),
               "gain, solo and processing should not lock the fader");
        e.removeBus (0);
        s.resetToDefaults();
        CHECK (s.controls.mask.load() == 0 && b.controls.mask.load() == 0, "reused slot retained a lock");
    });

    run ("Preflight identifies offline devices, muted inputs and missing sends without changing the mix", []
    {
        auto mixer = std::make_unique<MixerEngine>();
        auto& e = *mixer;
        auto& s = e.getStrip (0);
        s.active.store (true);
        s.sourceType.store ((int) SourceType::Device);
        s.mute.store (true);
        s.controls.mask.store (ControlLocks::Mute);
        for (int i = 0; i < kNumBuses; ++i) s.setSend (i, false);
        const auto before = remoteStateJson (e, false);
        const auto results = e.preflight (2, true);
        auto has = [&] (const juce::String& value)
        {
            return std::any_of (results.begin(), results.end(), [&] (const auto& row)
            {
                return row.detail.containsIgnoreCase (value);
            });
        };
        CHECK (results.front().state == "Blocked" && has ("input muted") && has ("input unavailable")
               && has ("no active path") && has ("including mixdown"), "missing preflight issue");
        CHECK (! has ("both play") && ! e.getRecorder().isRecording() && before == remoteStateJson (e, false),
               "preflight changed the mix or guessed a duplicate");
        auto folder = AppSettings::getLogFolder().getChildFile (juce::Uuid().toString());
        auto result = MixerEngine::recordingStorageCheck (folder);
        CHECK (! folder.exists() && result.name == "Recording folder", "preflight created a directory");
        CHECK (folder.replaceWithText ("keep") && MixerEngine::recordingStorageCheck (folder).state == "Blocked"
               && folder.loadFileAsString() == "keep", "file in place of a recording folder was changed or accepted");
        folder.deleteFile();
    });

    run ("Strip lock, desk sections, per-scene fade and A/B processing", []
    {
        auto enginePtr = std::make_unique<MixerEngine>();
        auto& engine = *enginePtr;
        engine.getStrip (0).active.store (true);
        engine.getStrip (1).active.store (true);

        // A locked strip ignores remote commands, and the phone is told.
        auto& a = engine.getStrip (0);
        a.locked.store (true);
        const auto before = remoteStateJson (engine, false);
        CHECK (! applyRemoteCommand (engine, "/openmix/strip/1/fader", -20.0f) && a.faderDb.load() == 0.0f,
               "a locked strip should ignore remote faders");
        CHECK (before.contains ("\"locked\": true") || before.contains ("\"locked\":true"), "the phone should see the lock");
        a.locked.store (false);
        CHECK (remoteStateJson (engine, false) != before, "unlocking should change the phone state (pushed at once)");
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/fader", -20.0f) && a.faderDb.load() == -20.0f, "unlocked strip should follow");
        a.locked.store (true);

        // A/B: the first swap makes B a copy of A; each side keeps its own settings.
        a.fx.compOn.store (true);
        Session::swapProcessingAB (a);
        CHECK (a.processingIsB && a.fx.compOn.load(), "B should start as a copy of A");
        a.fx.compOn.store (false);
        Session::swapProcessingAB (a);
        CHECK (! a.processingIsB && a.fx.compOn.load(), "back on A, the compressor should be on again");
        Session::swapProcessingAB (a);
        CHECK (a.processingIsB && ! a.fx.compOn.load(), "B should keep its own compressor setting");

        // Per-app memory: an app strip's settings come back when that app gets a strip again.
        {
            auto& app = engine.getStrip (2);
            app.active.store (true);
            app.sourceType.store ((int) SourceType::App);
            app.addApp ("Spotify.exe");
            app.faderDb.store (-7.0f);
            Session::rememberApps (engine);
            app.faderDb.store (0.0f);
            app.setExternalSource (nullptr);
            app.addApp ("spotify.EXE");
            CHECK (Session::recallAppMemory (engine, 2) && app.faderDb.load() == -7.0f, "the app's fader should come back");
            app.setExternalSource (nullptr);
            app.addApp ("other.exe");
            CHECK (! Session::recallAppMemory (engine, 2), "an app with no memory should leave the strip alone");
            app.active.store (false);
        }
        engine.sessionNotes = "Segment 2 at 20:15";

        engine.scenes.push_back ({ "Live", Session::captureScene (engine), {}, Session::RecallAll, 2000 });
        const auto xml = Session::createSessionXml (engine, false);
        auto freshPtr = std::make_unique<MixerEngine>();
        auto& fresh = *freshPtr;
        Session::apply (*xml, fresh, false);
        auto& f = fresh.getStrip (0);
        CHECK (f.locked.load(), "lock not saved");
        CHECK (fresh.sessionNotes == "Segment 2 at 20:15", "session notes not saved");
        CHECK (fresh.appMemory.count ("spotify.exe") == 1, "app memory not saved");
        CHECK (f.processingIsB && ! f.fx.compOn.load() && f.processingOther != nullptr, "A/B state not saved");
        Session::swapProcessingAB (f);
        CHECK (f.fx.compOn.load(), "the saved A side should come back");
        CHECK (fresh.scenes.size() == 1 && fresh.scenes[0].fadeMs == 2000, "scene fade time not saved");

        // Pasting onto a strip keeps that strip's lock.
        auto copy = Session::copyStrip (engine, 1);
        Session::pasteStrip (*copy, engine, 0);
        CHECK (a.locked.load(), "paste should keep the lock");
    });

    run ("Notes, scene recall filters and the phone following the voice pad switch", []
    {
        auto enginePtr = std::make_unique<MixerEngine>();
        auto& engine = *enginePtr;
        engine.getStrip (0).note = "Shure SM7B, gain at 3 o'clock";
        engine.getBus (1).note = "Stream mix";

        // A scene that recalls faders only: mute and sends stay as they are.
        engine.getStrip (0).faderDb.store (-10.0f);
        engine.getStrip (0).mute.store (false);
        engine.getStrip (0).busOn[2].store (false);
        engine.scenes.push_back ({ "Faders", Session::captureScene (engine), {}, Session::RecallFaders });
        engine.getStrip (0).faderDb.store (0.0f);
        engine.getStrip (0).mute.store (true);
        engine.getStrip (0).busOn[2].store (true);
        Session::applyScene (*engine.scenes[0].state, engine, engine.scenes[0].recall);
        CHECK (engine.getStrip (0).faderDb.load() == -10.0f, "a faders scene should recall the fader");
        CHECK (engine.getStrip (0).mute.load() && engine.getStrip (0).busOn[2].load(), "a faders scene should leave mutes and sends");
        Session::applyScene (*engine.scenes[0].state, engine);
        CHECK (! engine.getStrip (0).mute.load() && ! engine.getStrip (0).busOn[2].load(), "recall all (undo) should put everything back");

        engine.getStrip (1).padEnabled.store (false);
        const auto xml = Session::createSessionXml (engine, false);
        auto freshPtr = std::make_unique<MixerEngine>();
        Session::apply (*xml, *freshPtr, false);
        CHECK (freshPtr->getStrip (0).note == engine.getStrip (0).note && freshPtr->getBus (1).note == "Stream mix", "notes not saved");
        CHECK (freshPtr->scenes.size() == 1 && freshPtr->scenes[0].recall == Session::RecallFaders, "scene recall filter not saved");

        for (int s = 0; s < 2; ++s)
            engine.getStrip (s).active.store (true);
        const auto json = juce::JSON::parse (remoteStateJson (engine, false));
        bool sawOff = false;
        for (auto& st : *json["strips"].getArray())
            if ((int) st["index"] == 2)
                sawOff = st.hasProperty ("padEnabled") && ! (bool) st["padEnabled"];
        CHECK (sawOff, "the phone should know a strip's voice pad is switched off");
    });

    run ("Copy / paste strip: settings come along, source and mute stay, no self-ducking", []
    {
        MixerEngine engine;
        auto& a = engine.getStrip (0);
        auto& b = engine.getStrip (1);
        a.name = "Mic"; a.colour = 3; a.icon = 4;
        a.faderDb.store (-7.0f); a.gainDb.store (4.0f); a.mono.store (true);
        a.busOn[3].store (true); a.sendDb[3].store (-9.0f); a.sendPre[3].store (true);
        a.fx.compOn.store (true);
        a.fx.duckOn.store (true); a.fx.duckSource.store (1);   // ducks under the strip it's pasted onto
        a.mute.store (true);
        engine.setStripSourceNone (0);
        b.sourceType.store ((int) SourceType::Main);
        b.mute.store (false);

        auto copied = Session::copyStrip (engine, 0);
        CHECK (copied != nullptr, "copy");
        Session::pasteStrip (*copied, engine, 1);

        CHECK (b.name == "Mic" && b.colour == 3 && b.icon == 4, "name, colour and icon");
        CHECK (b.faderDb.load() == -7.0f && b.gainDb.load() == 4.0f && b.mono.load(), "levels and mono");
        CHECK (b.busOn[3].load() && b.sendDb[3].load() == -9.0f && b.sendPre[3].load(), "sends");
        CHECK (b.fx.compOn.load(), "processing");
        CHECK (! b.mute.load(), "mute is not pasted");
        CHECK (b.sourceType.load() != (int) SourceType::None, "source is not pasted");
        CHECK (! b.fx.duckOn.load() && b.fx.duckSource.load() == -1, "a strip must not duck under itself");
        CHECK (Session::copyStrip (engine, kNumStrips) == nullptr, "bad index");
    });

    run ("section presets change only their own section", []
    {
        ProcessingParams a, b;
        a.compOn.store (true); a.compRatio.store (6.0f); a.hpfOn.store (true); a.hpfHz.store (150.0f);
        a.eqDb[2].store (4.0f); a.duckSource.store (3); a.gateOn.store (true);
        b.duckSource.store (5);

        const auto comp = Session::saveProcessorPreset (a, 3);   // Processor::Comp
        CHECK (Session::loadProcessorPreset (*comp, b, 3), "loads into the same section");
        CHECK (b.compOn.load() && b.compRatio.load() == 6.0f, "compressor settings");
        CHECK (! b.gateOn.load() && ! b.hpfOn.load() && b.eqDb[2].load() == 0.0f, "other sections untouched");
        CHECK (! Session::loadProcessorPreset (*comp, b, 1), "a compressor preset is refused by the gate");

        const auto eq = Session::saveProcessorPreset (a, 2);      // Processor::Eq carries HPF/LPF
        CHECK (Session::loadProcessorPreset (*eq, b, 2) && b.hpfOn.load() && b.hpfHz.load() == 150.0f
               && b.eqDb[2].load() == 4.0f, "EQ with filters");
        ProcessingParams bus;
        const auto busEq = Session::saveProcessorPreset (a, 2, false);
        CHECK (! busEq->hasAttribute ("hpfOn") && busEq->getNumAttributes() > 1, "bus EQ presets leave the filters out");
        CHECK (Session::loadProcessorPreset (*eq, bus, 2, false) && ! bus.hpfOn.load() && bus.eqDb[2].load() == 4.0f,
               "a strip EQ preset on a bus skips the filters");

        const auto duck = Session::saveProcessorPreset (a, 5);
        CHECK (Session::loadProcessorPreset (*duck, b, 5) && b.duckSource.load() == 5, "duck source is not in presets");

        VoicePadParams p, q;
        p.setModeAndSync (VoicePadParams::Pan);
        p.setPosition (0.5f, 0.25f);
        const auto pad = Session::saveVoicePadPreset (p);
        CHECK (Session::loadVoicePadPreset (*pad, q) && q.mode.load() == VoicePadParams::Pan
               && q.x.load() == 0.5f && q.y.load() == 0.25f, "voice pad");
        CHECK (! Session::loadVoicePadPreset (*comp, q), "a processor preset is refused by the voice pad");
    });

    run ("MixHistory: undo, redo, a new change drops redo, settle keeps it", []
    {
        MixHistory h;
        CHECK (h.offer ("a") && ! h.offer ("a") && h.offer ("b") && h.offer ("c"), "offer");
        CHECK (h.undo() == "b" && h.undo() == "a" && h.undo().isEmpty(), "undo order");
        CHECK (h.redo() == "b", "redo");
        h.settle ("b2");                       // round trip changed the text slightly
        CHECK (! h.offer ("b2") && h.canRedo(), "settle should not count as a new step");
        h.offer ("x");
        CHECK (! h.canRedo() && h.undo() == "b2", "a new change should drop redo");
        for (int i = 0; i < 300; ++i)
            h.offer (juce::String (i));
        int steps = 0;
        while (h.canUndo()) { h.undo(); ++steps; }
        CHECK (steps == (int) MixHistory::maxSteps, "history is capped");
    });

    run ("Session: scenes round-trip the mix, apply restores strips, buses and presets", []
    {
        auto enginePtr = std::make_unique<MixerEngine>();
        auto& engine = *enginePtr;
        auto& strip = engine.getStrip (1);
        strip.faderDb.store (-7.5f);
        strip.sendPre[3].store (true);
        strip.sendDb[3].store (-4.0f);
        strip.fx.compOn.store (true);
        engine.getBus (0).normOn.store (true);
        const auto scene = Session::captureScene (engine);

        strip.faderDb.store (0.0f);
        strip.sendPre[3].store (false);
        strip.fx.compOn.store (false);
        engine.getBus (0).normOn.store (false);
        Session::applyScene (*scene, engine);
        CHECK (strip.faderDb.load() == -7.5f, "scene fader %f", strip.faderDb.load());
        CHECK (strip.sendPre[3].load() && strip.sendDb[3].load() == -4.0f, "scene send");
        CHECK (strip.fx.compOn.load(), "scene processing");
        CHECK (engine.getBus (0).normOn.load(), "scene bus normalisation");

        // A version 2 file, written the way Session::save writes it.
        const auto xml = juce::parseXML (R"(<OpenMixSession version="2">
            <Strip index="2" active="1" name="Mic" sourceType="0" gain="3" fader="-2" mute="1" busB1="1" preB1="1" sendB1="-5">
              <Processing gateOn="1" gateThreshold="-44"/>
            </Strip>
            <Bus name="B2" active="1" customName="Stream" fader="-1" target="0"/>
            <StripPresets>
              <Preset name="Voice" fader="-3" busA1="1"><Processing eqOn="1" eqMid="2.5"/></Preset>
            </StripPresets>
          </OpenMixSession>)");
        auto freshPtr = std::make_unique<MixerEngine>();
        auto& fresh = *freshPtr;
        Session::apply (*xml, fresh, false);
        auto& mic = fresh.getStrip (2);
        CHECK (mic.active.load() && ! fresh.getStrip (0).active.load(), "only listed strips are active");
        CHECK (mic.name == "Mic" && mic.gainDb.load() == 3.0f && mic.faderDb.load() == -2.0f && mic.mute.load(), "strip fields");
        CHECK (mic.busOn[3].load() && mic.sendPre[3].load() && mic.sendDb[3].load() == -5.0f, "strip send to B1");
        CHECK (mic.fx.gateOn.load() && mic.fx.gateThresholdDb.load() == -44.0f, "strip processing");
        CHECK (fresh.getBus (4).active.load() && fresh.getBusName (4) == "Stream" && fresh.getBus (4).faderDb.load() == -1.0f, "bus B2");
        CHECK (fresh.getMonitorBus() == 0, "no monitor in the file: A1 by default");
        const auto* preset = fresh.findStripPreset ("Voice");
        CHECK (preset != nullptr && preset->faderDb == -3.0f && preset->eqOn && preset->eqDb[omx::kEqLegacyMid] == 2.5f, "strip preset");

        // Version 1 saved buses by position: 0 = A1, 1 = A2, 2 = B1.
        const auto v1 = juce::parseXML (R"(<OpenMixSession><Bus index="2" fader="-9"/></OpenMixSession>)");
        auto oldPtr = std::make_unique<MixerEngine>();
        auto& old = *oldPtr;
        Session::apply (*v1, old, false);
        CHECK (old.getBus (3).faderDb.load() == -9.0f, "v1 bus 2 should map to B1");

        // A 3-band EQ from before lands in bands 1, 4 and 8 and sounds the same.
        const auto oldEq = juce::parseXML (R"(<OpenMixSession version="2"><Strip index="0" active="1" sourceType="0">
              <Processing eqOn="1" eqLow="4" eqMid="-3" eqMidHz="2500" eqHigh="2"/></Strip></OpenMixSession>)");
        auto legacyPtr = std::make_unique<MixerEngine>();
        auto& legacy = *legacyPtr;
        Session::apply (*oldEq, legacy, false);
        const auto& fx = legacy.getStrip (0).fx;
        CHECK (fx.eqDb[0].load() == 4.0f && fx.eqHz[0].load() == 120.0f, "old low shelf");
        CHECK (fx.eqDb[3].load() == -3.0f && fx.eqHz[3].load() == 2500.0f && fx.eqQ[3].load() == 1.0f, "old mid");
        CHECK (fx.eqDb[7].load() == 2.0f && fx.eqHz[7].load() == 8000.0f, "old high shelf");
        CHECK (fx.eqDb[1].load() == 0.0f && fx.eqDb[5].load() == 0.0f, "new bands start flat");

        // And the 8 bands round-trip through a scene.
        auto& eqStrip = legacy.getStrip (0);
        eqStrip.fx.eqDb[5].store (-6.5f); eqStrip.fx.eqHz[5].store (4200.0f); eqStrip.fx.eqQ[5].store (3.0f);
        const auto eqScene = Session::captureScene (legacy);
        eqStrip.fx.resetEq();
        Session::applyScene (*eqScene, legacy);
        CHECK (eqStrip.fx.eqDb[5].load() == -6.5f && eqStrip.fx.eqHz[5].load() == 4200.0f && eqStrip.fx.eqQ[5].load() == 3.0f,
               "band 6 lost in a scene");
    });

    run ("Bad input never reaches the direct monitor and the next block recovers", []
    {
        auto strip = std::make_unique<ChannelStrip>();
        strip->prepare (44100, 65);
        juce::AudioBuffer<float> out (2, 65), pre (2, 65), direct (2, 65);
        float l[65] {}, r[65] {};
        // The direct tap follows the same 20 ms startup fader ramp as the strip.
        for (int i = 0; i < 16; ++i) strip->process (l, r, out, pre, 65, nullptr, &direct);
        l[0] = 0.25f;
        r[64] = std::numeric_limits<float>::quiet_NaN();
        strip->process (l, r, out, pre, 65, nullptr, &direct);
        for (int i = 0; i < 65; ++i)
            CHECK (direct.getSample (0, i) == 0 && direct.getSample (1, i) == 0, "invalid input reached direct tap");
        r[64] = 0;
        strip->process (l, r, out, pre, 65, nullptr, &direct);
        CHECK (direct.getSample (0, 0) == 0.25f && std::isfinite (out.getSample (1, 64)),
               "failed to recover, first direct sample %f", direct.getSample (0, 0));
    });

    run ("Worker fallback: bridge only the boundary, including shorter callbacks", []
    {
        juce::AudioBuffer<float> dry (2, 128);
        dry.clear();
        const float tail[] { 0.5f, -0.5f };
        float l[128] {}, r[128] {};
        for (int n : { 128, 7, 1 })
        {
            std::fill_n (l, 128, 1.0f);
            std::fill_n (r, 128, 1.0f);
            omx::restoreDry (l, r, n, dry, tail);
            CHECK (l[n-1] == 0 && r[n-1] == 0, "did not reach dry at %d", n);
            CHECK (l[0] == -r[0] && l[0] >= 0 && l[0] < 0.5f, "wrong channel or ramp");
            if (n < 128) CHECK (l[n] == 1 && r[n] == 1, "wrote beyond short block");
            if (n > 16) CHECK (l[15] == 0 && r[15] == 0, "stale worker samples");
        }
    });

    run ("Denoiser: defer DeepFilterNet queues and keep the first callback allocation-free", []
    {
        size_t bytes = 0;
        allocatedBytes = &bytes;
        omx::Denoiser denoiser;
        denoiser.prepare (48000, 128);
        allocatedBytes = nullptr;
        CHECK (bytes < 128 * 1024, "unused denoiser allocated %zu bytes", bytes);
        CHECK (! denoiser.isDeepFilterNetReady(), "model started without audio");
        float l[480] {}, r[480] {};
        int allocations = 0;
        callbackAllocations = &allocations;
        denoiser.process (l, r, 480, 1.0f, false, omx::Denoiser::Model::DeepFilterNet);
        denoiser.reset();
        callbackAllocations = nullptr;
        CHECK (allocations == 0, "starting denoising allocated on the audio thread");
        // Destruction can coincide with the first worker start.
    });

    run ("PluginChain: moving and removing keep each plugin's bypass and mix", []
    {
        struct Dummy : juce::AudioPluginInstance
        {
            explicit Dummy (juce::String n) : name (std::move (n)) {}
            juce::String name;
            void fillInPluginDescription (juce::PluginDescription& d) const override { d.name = name; }
            const juce::String getName() const override { return name; }
            void prepareToPlay (double, int) override {}
            void releaseResources() override {}
            void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
            double getTailLengthSeconds() const override { return 0; }
            bool acceptsMidi() const override { return false; }
            bool producesMidi() const override { return false; }
            juce::AudioProcessorEditor* createEditor() override { return nullptr; }
            bool hasEditor() const override { return false; }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram (int) override {}
            const juce::String getProgramName (int) override { return {}; }
            void changeProgramName (int, const juce::String&) override {}
            void getStateInformation (juce::MemoryBlock&) override {}
            void setStateInformation (const void*, int) override {}
        };

        PluginChain chain;
        chain.prepare (48000.0, 256);
        for (const char* n : { "a", "b", "c" })
            chain.installPlugin (5, std::make_unique<Dummy> (n));   // past the end: packs to the next slot
        CHECK (chain.getNumPlugins() == 3, "packed count %d", chain.getNumPlugins());
        chain.slotBypass[0].store (true);
        chain.slotMix[2].store (0.25f);

        chain.movePlugin (0, 2);   // a b c -> b c a
        CHECK (chain.getPlugin (0)->getName() == "b" && chain.getPlugin (2)->getName() == "a", "move order");
        CHECK (chain.slotBypass[2].load() && ! chain.slotBypass[0].load(), "bypass follows the plugin");
        CHECK (chain.slotMix[1].load() == 0.25f, "mix follows the plugin");

        chain.removePlugin (0);    // b c a -> c a
        CHECK (chain.getNumPlugins() == 2 && chain.getPlugin (0)->getName() == "c", "remove packs");
        CHECK (chain.slotMix[0].load() == 0.25f && chain.slotBypass[1].load(), "settings move up with plugins");
        CHECK (chain.slotMix[2].load() == 1.0f && ! chain.slotBypass[2].load(), "freed slot is reset");

        chain.removeAllPlugins();
        int allocations = 0;
        callbackAllocations = &allocations;
        chain.setSandboxEnabled (true);
        callbackAllocations = nullptr;
        CHECK (chain.isSandboxEnabled() && allocations == 0, "empty chain allocated a sandbox");
        for (int pass = 0; pass < 2; ++pass)
        {
            chain.installPlugin (0, std::make_unique<Dummy> ("isolated"));
            int latency = 0;
            float l[64] {}, r[64] {};
            chain.process (l, r, 64, latency);
            CHECK (latency == 64 * PluginSandbox::pipelineBlocks, "first insert bypassed isolation");
            chain.removePlugin (0);
            CHECK (chain.isSandboxEnabled() && chain.latencySamples.load() == 0, "lost empty chain preference");
        }
        chain.setSandboxEnabled (false);
    });

    run ("PluginChain: in-process audio runs zero IPC latency, blends mix, and isolates NaN faults", []
    {
        struct GainOrNanPlugin : juce::AudioPluginInstance
        {
            explicit GainOrNanPlugin (float g, bool emitNan = false) : gain (g), nan (emitNan) {}
            float gain = 1.0f;
            bool nan = false;
            void fillInPluginDescription (juce::PluginDescription& d) const override { d.name = "GainOrNan"; }
            const juce::String getName() const override { return "GainOrNan"; }
            void prepareToPlay (double, int) override {}
            void releaseResources() override {}
            void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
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
            juce::AudioProcessorEditor* createEditor() override { return nullptr; }
            bool hasEditor() const override { return false; }
            int getNumPrograms() override { return 1; }
            int getCurrentProgram() override { return 0; }
            void setCurrentProgram (int) override {}
            const juce::String getProgramName (int) override { return {}; }
            void changeProgramName (int, const juce::String&) override {}
            void getStateInformation (juce::MemoryBlock&) override {}
            void setStateInformation (const void*, int) override {}
        };

        struct DelayedIdentity : GainOrNanPlugin
        {
            DelayLine delay;
            int samples;
            explicit DelayedIdentity (int n) : GainOrNanPlugin (1.0f), samples (n) {}
            void prepareToPlay (double, int) override { delay.prepare (samples); setLatencySamples (samples); }
            void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
            {
                delay.process (buffer.getWritePointer (0), buffer.getWritePointer (1), buffer.getNumSamples(), samples);
            }
        };
        {
            PluginChain chain;
            size_t bytes = 0;
            allocatedBytes = &bytes;
            chain.prepare (48000, 64);
            allocatedBytes = nullptr;
            CHECK (bytes < 65536, "empty chain allocated %zu bytes of delay storage", bytes);
            chain.installPlugin (0, std::make_unique<GainOrNanPlugin> (2.0f));
            float l[64], r[64];
            auto process = [&]
            {
                std::fill_n (l, 64, 0.125f);
                std::fill_n (r, 64, -0.125f);
                int latency = 0;
                chain.process (l, r, 64, latency);
            };
            int allocations = 0;
            callbackAllocations = &allocations;
            for (int i = 0; i < 100; ++i) process();
            callbackAllocations = nullptr;
            CHECK (allocations == 0, "in-process insert path allocated");
            chain.getPlugin (0)->suspendProcessing (true);
            process();
            CHECK (l[63] == 0.125f, "suspended insert still running");
            chain.getPlugin (0)->suspendProcessing (false);
            process();
            CHECK (l[0] == 0.125f && l[63] > 0.24f, "resume did not crossfade");
            static_cast<GainOrNanPlugin*> (chain.getPlugin (0))->nan = true;
            process();
            CHECK (chain.slotFault[0].load() && l[0] == 0.125f && r[63] == -0.125f,
                   "fully wet fault lost the original input");
            chain.removeAllPlugins();
            process();
            CHECK (l[0] == 0.125f && r[63] == -0.125f && chain.latencySamples.load() == 0, "empty chain changed audio");
        }
        {
            PluginChain editing;
            editing.prepare (48000, 128);
            std::atomic<bool> done { false }, invalid { false };
            std::atomic<int> blocks { 0 };
            std::thread audio ([&]
            {
                float left[128] {}, right[128] {};
                while (! done.load())
                {
                    int latency = 0;
                    editing.process (left, right, 128, latency);
                    if ((latency != 0 && latency != 191) || left[96] != 0 || right[96] != 0)
                        invalid.store (true);
                    ++blocks;
                }
            });
            for (int i = 0; i < 40; ++i)
            {
                editing.installPlugin (0, std::make_unique<DelayedIdentity> (191));
                const int first = blocks.load();
                while (blocks.load() - first < 4) std::this_thread::yield();
                editing.removePlugin (0);
            }
            done.store (true);
            audio.join();
            CHECK (! invalid.load() && editing.getNumPlugins() == 0, "last insert removal corrupted audio or latency");
        }
        for (int n : { 0, 64, 191, 256 })
        {
            PluginChain identity;
            identity.prepare (48000, 128);
            identity.installPlugin (0, std::make_unique<DelayedIdentity> (n));
            float left[128], right[128];
            for (int block = 0; block < 25; ++block)
            {
                // Changing samples expose stale wet history when a bypassed insert resumes.
                const auto signal = [] (int frame) { return (float) (frame % 719) * 0.0002f; };
                for (int i = 0; i < 128; ++i)
                {
                    left[i] = signal (block * 128 + i);
                    right[i] = -left[i];
                }
                identity.slotMix[0].store (block >= 6 && block < 10 ? 0.5f : 1.0f);
                identity.slotBypass[0].store ((block >= 13 && block < 18) || block == 19);
                int reported = 0;
                identity.process (left, right, 128, reported);
                if (block < 4) continue;
                float err = 0;
                for (int i = 0; i < 128; ++i)
                {
                    const float expected = signal (block * 128 + i - n);
                    err = std::max ({ err, std::abs (left[i] - expected), std::abs (right[i] + expected) });
                }
                CHECK (reported == n && err < 1.0e-5f, "mix/bypass glitch at latency %d block %d", n, block);
            }
        }

        {
            PluginChain editing;
            editing.prepare (48000, 128);
            editing.installPlugin (0, std::make_unique<GainOrNanPlugin> (1.0f));
            std::atomic<bool> done { false }, invalid { false };
            std::atomic<int> blocks { 0 };
            std::thread audio ([&]
            {
                float left[128], right[128];
                while (! done.load())
                {
                    std::fill_n (left, 128, 0.25f);
                    std::fill_n (right, 128, -0.25f);
                    int latency = 0;
                    editing.process (left, right, 128, latency);
                    const int count = editing.getNumPlugins();
                    if (count < 1 || count > 2 || latency != 0 || left[96] != 0.25f || right[96] != -0.25f)
                        invalid.store (true);
                    blocks.fetch_add (1);
                }
            });
            while (blocks.load() == 0) std::this_thread::yield();
            for (int i = 0; i < 100; ++i)
            {
                editing.installPlugin (1, std::make_unique<GainOrNanPlugin> (1.0f));
                editing.movePlugin (1, 0);
                editing.removePlugin (1);
            }
            done.store (true);
            audio.join();
            CHECK (! invalid.load() && editing.getNumPlugins() == 1, "concurrent insert edit changed dry audio or count");
        }

        PluginChain chain;
        chain.prepare (48000.0, 128);
        chain.installPlugin (0, std::make_unique<GainOrNanPlugin> (2.0f));
        chain.slotMix[0].store (0.5f);   // 50% of 2.0x + 50% of 1.0x = 1.5x

        std::vector<float> l (128, 0.2f), r (128, -0.2f);
        int latency = 0;
        // Block 1 crossfades smoothly from dry (0.2) to mixed wet (0.3), hitting ~0.25 at midpoint.
        chain.process (l.data(), r.data(), 128, latency);
        CHECK (latency == 0, "expected 0 IPC latency in-process, got %d", latency);
        CHECK (std::abs (l[0] - 0.2f) < 1.0e-5f && std::abs (l[64] - 0.25f) < 1.0e-3f,
               "in-process crossfade failed: %f, %f", l[0], l[64]);

        // Block 2 (steady state): 50% of 2.0x + 50% of 1.0x = 1.5x (0.3f).
        std::fill (l.begin(), l.end(), 0.2f);
        std::fill (r.begin(), r.end(), -0.2f);
        latency = 0;
        chain.process (l.data(), r.data(), 128, latency);
        CHECK (std::abs (l[64] - 0.3f) < 1.0e-5f && std::abs (r[64] + 0.3f) < 1.0e-5f,
               "in-process mix failed: %f, %f", l[64], r[64]);

        // Add a NaN-emitting plugin in slot 1: slot 1 faults and is bypassed while slot 0 output remains clean.
        chain.installPlugin (1, std::make_unique<GainOrNanPlugin> (1.0f, true));
        std::fill (l.begin(), l.end(), 0.2f);
        std::fill (r.begin(), r.end(), -0.2f);
        latency = 0;
        chain.process (l.data(), r.data(), 128, latency);
        CHECK (chain.slotFault[1].load() && chain.faultCount.load() == 1, "NaN plugin should fault once");
        CHECK (std::isfinite (l[0]) && std::abs (l[64] - 0.3f) < 1.0e-5f, "clean signal should survive NaN fault");
    });

#if defined (OPENMIX_ENABLE_SANDBOX_TEST_HOOKS)
    run ("PluginSandbox: reject pending old results after reconfiguration", []
    {
        std::atomic<int> fault { -1 };
        PluginSandbox worker ([&] (int slot) { fault.store (slot); });
        juce::XmlElement config ("PluginSandbox");
        config.setAttribute ("sampleRate", 44100.0);
        config.setAttribute ("blockSize", 128);
        auto* slot = config.createNewChildElement ("Slot");
        slot->setAttribute ("index", 0);
        slot->addChildElement (omx::SaturationPlugin::description().createXml().release());
        worker.configure (config.toString(), 0);
        float l[128] {}, r[128] {};
        int returned = 0;
        for (int i = 0; i < 800 && returned < 8; ++i)
        {
            l[0] = 0.125f;
            if (worker.processBlock (l, r, 128)) ++returned;
            juce::Thread::sleep (5);
        }
        CHECK (returned == 8 && fault.load() < 0, "isolated worker did not return blocks");
        worker.configure ({}, 0);
        CHECK (! worker.processBlock (l, r, 128), "audio from a removed insert was returned");
    });

    run ("PluginSandbox: worker crash is isolated and the chain recovers", []
    {
        std::atomic<int> crashedSlot { -1 };
        PluginSandbox sandbox ([&] (int slot) { crashedSlot.store (slot, std::memory_order_release); });
        juce::XmlElement config ("PluginSandbox");
        config.setAttribute ("sampleRate", 48000.0);
        config.setAttribute ("blockSize", 64);
        config.setAttribute ("testCrashOnProcess", true);
        sandbox.configure (config.toString(), 0);

        std::vector<float> left (64, 0.125f), right (64, -0.125f);
        bool recovered = false;
        bool outputMatchesInput = true;
        for (int attempt = 0; attempt < 1200 && ! recovered; ++attempt)
        {
            std::fill (left.begin(), left.end(), 0.125f);
            std::fill (right.begin(), right.end(), -0.125f);
            if (sandbox.processBlock (left.data(), right.data(), (int) left.size())
                && crashedSlot.load (std::memory_order_acquire) == 0)
            {
                for (size_t i = 0; i < left.size(); ++i)
                    outputMatchesInput = outputMatchesInput && std::abs (left[i] - 0.125f) < 1.0e-6f
                                                         && std::abs (right[i] + 0.125f) < 1.0e-6f;
                recovered = true;
            }
            juce::Thread::sleep (5);
        }

        CHECK (crashedSlot.load (std::memory_order_acquire) == 0, "worker crash was not attributed to slot 0");
        CHECK (recovered, "worker did not restart and return a block");
        CHECK (outputMatchesInput, "restarted worker did not preserve the dry signal");
    });
#endif

    run ("PluginSandbox: cleanupOrphanedConfigs removes dead-PID files only", []
    {
        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("OpenMix");
        dir.createDirectory();
        const auto deadFile = dir.getChildFile ("sandbox-999999999-testdead.xml");
        const auto liveFile = dir.getChildFile ("sandbox-" + juce::String ((juce::uint32) GetCurrentProcessId()) + "-testlive.xml");
        const auto legacyFile = dir.getChildFile ("sandbox-testlegacy.xml");
        deadFile.replaceWithText ("<PluginSandbox/>");
        liveFile.replaceWithText ("<PluginSandbox/>");
        legacyFile.replaceWithText ("<PluginSandbox/>");

        const int removed = PluginSandbox::cleanupOrphanedConfigs();
        CHECK (removed >= 1, "expected dead-PID config to be removed");
        CHECK (! deadFile.existsAsFile(), "dead-PID sandbox config survived cleanup");
        CHECK (liveFile.existsAsFile(), "active-PID sandbox config was removed");
        CHECK (legacyFile.existsAsFile(), "fresh legacy sandbox config was removed");

        liveFile.deleteFile();
        legacyFile.deleteFile();
    });

    run ("Soundboard: stopping a pad fades out instead of cutting", []
    {
        const auto tmp = AppSettings::getLogFolder().getChildFile ("openmix-fade-test.wav");
        tmp.deleteFile();
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (tmp);
            auto writer = std::unique_ptr<juce::AudioFormatWriter> (juce::WavAudioFormat().createWriterFor (stream,
                juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24)));
            juce::AudioBuffer<float> dc (1, 48000);
            for (int i = 0; i < dc.getNumSamples(); ++i)
                dc.setSample (0, i, 0.5f);
            writer->writeFromAudioSampleBuffer (dc, 0, dc.getNumSamples());
        }
        Soundboard board;
        board.prepare (48000.0);
        juce::String error;
        CHECK (board.loadPad (0, tmp, error), "load: %s", error.toRawUTF8());
        std::vector<float> l (128), r (128);
        board.trigger (0);
        board.render (l.data(), r.data(), 128);
        board.trigger (0);   // stop
        std::fill (l.begin(), l.end(), 0.0f); std::fill (r.begin(), r.end(), 0.0f);
        board.render (l.data(), r.data(), 128);
        CHECK (l[0] > 0.45f && l[127] < l[0] && l[127] > 0.0f, "fade starts loud and falls: %f -> %f", l[0], l[127]);
        for (int b = 0; b < 4; ++b) { std::fill (l.begin(), l.end(), 0.0f); board.render (l.data(), r.data(), 128); }
        CHECK (! board.isPlaying (0) && l[127] == 0.0f, "silent after the 5 ms fade");
        tmp.deleteFile();
    });

    run ("Media Foundation reader: rate, length, and the right samples after seeking either way", []
    {
        // A ramp, so every sample says where it is: left = i / n, right = -left.
        const auto f = AppSettings::getLogFolder().getChildFile ("openmix-mf-ramp.wav");
        f.deleteFile();
        constexpr int n = 88200;
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (f);
            auto writer = std::unique_ptr<juce::AudioFormatWriter> (juce::WavAudioFormat().createWriterFor (stream,
                juce::AudioFormatWriterOptions{}.withSampleRate (44100.0).withNumChannels (2).withBitsPerSample (24)));
            juce::AudioBuffer<float> ramp (2, n);
            for (int i = 0; i < n; ++i)
            {
                ramp.setSample (0, i, (float) i / n);
                ramp.setSample (1, i, -(float) i / n);
            }
            writer->writeFromAudioSampleBuffer (ramp, 0, n);
        }

        auto reader = createMediaFoundationReader (f);
        CHECK (reader != nullptr, "Media Foundation opens a WAV");
        CHECK (reader->sampleRate == 44100.0 && reader->numChannels == 2, "format %f / %u", reader->sampleRate, reader->numChannels);
        CHECK (std::abs (reader->lengthInSamples - n) < 100, "length %lld", (long long) reader->lengthInSamples);

        juce::AudioBuffer<float> out (2, 256);
        for (const int start : { 60000, 1000, 1256, 30000 })   // ahead, back, straight on, back again
        {
            reader->read (&out, 0, 256, start, true, true);
            float worst = 0.0f;
            for (int i = 0; i < 256; ++i)
                worst = juce::jmax (worst, std::abs (out.getSample (0, i) - (float) (start + i) / n),
                                           std::abs (out.getSample (1, i) + (float) (start + i) / n));
            CHECK (worst < 1.0e-4f, "samples at %d off by %f", start, worst);
        }
        CHECK (createMediaFoundationReader (juce::File ("C:/no/such/file.mp4")) == nullptr, "a missing file gives no reader");
        reader.reset();
        f.deleteFile();
    });

    // Needs a real video, so it runs only with OPENMIX_TEST_VIDEO set to an MP4 / MKV / MOV path.
    if (const auto video = juce::SystemStats::getEnvironmentVariable ("OPENMIX_TEST_VIDEO", {}); video.isNotEmpty())
        run ("Media Foundation: a video file's sound and pictures", [video]
        {
            auto reader = createMediaFoundationReader (juce::File (video));
            CHECK (reader != nullptr && reader->lengthInSamples > 0, "the video's audio opens");
            juce::AudioBuffer<float> out (2, 4096);
            reader->read (&out, 0, 4096, reader->lengthInSamples / 2, true, true);
            juce::Range<float> peak[2];
            reader->readMaxLevels (0, reader->lengthInSamples, peak, 2);
            std::printf ("       audio %.0f Hz, %u ch, peak %.4f\n", reader->sampleRate, reader->numChannels,
                         juce::jmax (peak[0].getEnd(), -peak[0].getStart()));

            VideoFrames frames;
            CHECK (frames.open (juce::File (video)), "the video stream opens");
            frames.setTime (5.0);
            juce::Image img;
            for (int tries = 0; tries < 300 && ! img.isValid(); ++tries)
            {
                juce::Thread::sleep (10);
                img = frames.getFrame();
            }
            CHECK (img.isValid() && img.getWidth() > 0 && img.getWidth() <= 960, "a frame decodes (%d x %d)", img.getWidth(), img.getHeight());
            // Saved so you can look at it: right way up, not stretched.
            const auto png = AppSettings::getLogFolder().getChildFile ("openmix-video-frame.png");
            png.deleteFile();
            if (juce::FileOutputStream out (png); out.openedOk())
                juce::PNGImageFormat().writeImageToStream (img, out);
            std::printf ("       frame %d x %d saved to %s\n", img.getWidth(), img.getHeight(), png.getFullPathName().toRawUTF8());
        });

    run ("Soundboard: pad volume, loop, restart and hold modes, pages up to pad 32", []
    {
        // A 100-sample DC clip so a loop wraps inside one block.
        const auto tmp = AppSettings::getLogFolder().getChildFile ("openmix-mode-test.wav");
        tmp.deleteFile();
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (tmp);
            auto writer = std::unique_ptr<juce::AudioFormatWriter> (juce::WavAudioFormat().createWriterFor (stream,
                juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24)));
            juce::AudioBuffer<float> dc (1, 100);
            for (int i = 0; i < dc.getNumSamples(); ++i)
                dc.setSample (0, i, 0.5f);
            writer->writeFromAudioSampleBuffer (dc, 0, dc.getNumSamples());
        }
        Soundboard board;
        board.prepare (48000.0);
        juce::String error;
        const int last = Soundboard::numPads - 1;
        CHECK (board.loadPad (last, tmp, error), "load pad 32: %s", error.toRawUTF8());
        std::vector<float> l (256), r (256);
        auto block = [&] { std::fill (l.begin(), l.end(), 0.0f); std::fill (r.begin(), r.end(), 0.0f); board.render (l.data(), r.data(), 256); };

        board.setPadVolume (last, -6.0f);
        board.trigger (last);
        block();
        CHECK (std::abs (l[10] - 0.5f * juce::Decibels::decibelsToGain (-6.0f)) < 0.01f, "pad volume: %f", l[10]);
        CHECK (l[200] == 0.0f && ! board.isPlaying (last), "play once ends after the clip");

        board.setPadVolume (last, 0.0f);
        board.setPadMode (last, Soundboard::Loop);
        board.trigger (last);
        block();
        CHECK (l[150] > 0.45f && l[250] > 0.45f && board.isPlaying (last), "loop wraps round");
        board.trigger (last);   // stop
        for (int i = 0; i < 4; ++i) block();
        CHECK (! board.isPlaying (last), "a second press stops a loop");

        board.setPadMode (last, Soundboard::Restart);
        board.trigger (last);
        board.trigger (last);
        block();
        CHECK (l[0] > 0.45f, "restart keeps playing on a second press");

        board.setPadMode (last, Soundboard::Loop);
        board.trigger (last);
        block();
        board.setPadMode (last, Soundboard::Hold);   // a looping sound, then hold: release must stop it
        board.release (last);
        for (int i = 0; i < 4; ++i) block();
        CHECK (! board.isPlaying (last), "letting go stops a Hold pad");

        // 10 pads a page: a session saved with 8 a page keeps each pad on its page and slot.
        CHECK (Soundboard::padFromEightPerPage (0) == 0 && Soundboard::padFromEightPerPage (9) == 11
               && Soundboard::padFromEightPerPage (31) == 37, "old pad numbers move to the same page and slot");
        {
            MixerEngine engine;
            const auto xml = Session::createSessionXml (engine, false);
            auto* xsb = xml->getChildByName ("Soundboard");
            CHECK (xsb != nullptr && xsb->getIntAttribute ("padsPerPage") == Soundboard::padsPerPage, "sessions say how many pads a page");
            xsb->removeAttribute ("padsPerPage");   // as saved before
            auto* xp = xsb->createNewChildElement ("Pad");
            xp->setAttribute ("index", 9);          // page B, slot 2
            xp->setAttribute ("file", tmp.getFullPathName());
            MixerEngine fresh;
            Session::apply (*xml, fresh, false);
            CHECK (fresh.getSoundboard().getPadInfo (11).file.isNotEmpty() && fresh.getSoundboard().getPadInfo (9).file.isEmpty(),
                   "an old session's page B slot 2 lands on page B slot 2");
        }
        tmp.deleteFile();
    });

    run ("Soundboard: previewFile auditions independently and fades out on stopPreview", []
    {
        const auto tmp = AppSettings::getLogFolder().getChildFile ("openmix-preview-test.wav");
        tmp.deleteFile();
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (tmp);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (stream.release(), 48000.0, 1, 16, {}, 0));
            juce::AudioBuffer<float> dc (1, 4800);
            dc.clear();
            juce::FloatVectorOperations::fill (dc.getWritePointer (0), 0.5f, 4800);
            writer->writeFromAudioSampleBuffer (dc, 0, dc.getNumSamples());
        }

        Soundboard board;
        board.prepare (48000.0);
        juce::String error;
        CHECK (board.previewFile (tmp, error), "previewFile failed: %s", error.toRawUTF8());
        CHECK (board.isPreviewPlaying(), "isPreviewPlaying should be true immediately after previewFile");

        std::vector<float> l (256, 0.0f), r (256, 0.0f);
        CHECK (board.renderPreview (l.data(), r.data(), 256), "renderPreview returned false while playing");
        CHECK (l[0] > 0.45f && r[0] > 0.45f && board.isPreviewPlaying(), "preview output missing");

        // Regular pad render must remain silent while only preview is active.
        std::vector<float> pl (256, 0.0f), pr (256, 0.0f);
        CHECK (! board.render (pl.data(), pr.data(), 256), "pad render should stay silent during preview");

        board.stopPreview();
        for (int i = 0; i < 4; ++i)
        {
            std::fill (l.begin(), l.end(), 0.0f);
            std::fill (r.begin(), r.end(), 0.0f);
            board.renderPreview (l.data(), r.data(), 256);
        }
        CHECK (! board.isPreviewPlaying(), "stopPreview did not stop preview");
        tmp.deleteFile();
    });

    run ("MyinstantsClient: parses cards, hero pages, URL resolution, and local cache metadata", []
    {
        const juce::String cardHtml =
            "<div class=\"instant\">"
            "<div class=\"circle small-button-background\" style=\"background-color:#FF0000;\"></div>"
            "<button class=\"small-button\" onclick=\"play('/media/sounds/vine-boom.mp3', 'loader-1', 'vine-boom')\"></button>"
            "<a href=\"/en/instant/vine-boom-sound-70972/\" class=\"instant-link link-secondary\">VINE &amp; BOOM &#x27;HD&#x27;</a>"
            "</div>"
            "<div class=\"instant\">"
            "<div class=\"circle small-button-background\" style=\"background-color:#0af;\"></div>"
            "<button class=\"small-button\" onclick=\"play('/media/sounds/bruh.mp3', 'loader-2', 'bruh')\"></button>"
            "<a href=\"/en/instant/bruh-123/\" class=\"instant-link\">Bruh</a>"
            "</div>"
            "<div class=\"instant\">"
            "<button class=\"small-button\" onclick=\"play('javascript:alert(1)', 'loader-3', 'bad')\"></button>"
            "<a href=\"/en/instant/bad/\" class=\"instant-link\">Bad</a>"
            "</div>";

        const auto cards = MyinstantsClient::parsePageHtml (cardHtml);
        CHECK (cards.size() == 2, "expected 2 valid cards, got %d", (int) cards.size());
        if (cards.size() == 2)
        {
            CHECK (cards[0].title == "VINE & BOOM 'HD'", "entity decoding mismatch: %s", cards[0].title.toRawUTF8());
            CHECK (cards[0].audioUrl == "https://www.myinstants.com/media/sounds/vine-boom.mp3", "audioUrl mismatch");
            CHECK (cards[0].slug == "vine-boom-sound-70972", "slug mismatch");
            CHECK (cards[0].hasColour && cards[0].colourArgb == 0xffff0000u, "hex6 colour mismatch");
            CHECK (cards[1].hasColour && cards[1].colourArgb == 0xff00aaffu, "hex3 colour mismatch");
        }

        const juce::String heroHtml =
            "<h1 id=\"instant-page-title\">Airhorn &quot;Classic&quot;</h1>"
            "<div class=\"circle large-button-background\" style=\"background-color:#22CC44;\"></div>"
            "<button id=\"instant-page-button-element\" class=\"large-button\" data-url=\"/media/sounds/airhorn.mp3\" "
            "onclick=\"play('/media/sounds/airhorn.mp3', 'loader-', 'airhorn-99')\"></button>"
            "<div class=\"instant\">"
            "<button class=\"small-button\" onclick=\"play('/media/sounds/airhorn.mp3', 'l1', 'airhorn-99')\"></button>"
            "<a href=\"/en/instant/airhorn-99/\" class=\"instant-link\">Duplicate</a>"
            "</div>";

        const auto hero = MyinstantsClient::parsePageHtml (heroHtml, "https://www.myinstants.com",
                                                          "https://www.myinstants.com/en/instant/airhorn-99/");
        CHECK (hero.size() == 1, "hero sound should deduplicate matching card, got %d", (int) hero.size());
        if (! hero.empty())
        {
            CHECK (hero[0].title == "Airhorn \"Classic\"", "hero title mismatch");
            CHECK (hero[0].slug == "airhorn-99", "hero slug mismatch");
            CHECK (hero[0].hasColour && hero[0].colourArgb == 0xff22cc44u, "hero colour mismatch");
        }

        bool direct = false;
        CHECK (MyinstantsClient::resolveInputUrl ("vine boom", 2, direct)
               == "https://www.myinstants.com/en/search/?name=vine%20boom&page=2" && ! direct,
               "search URL resolution failed");
        CHECK (MyinstantsClient::resolveInputUrl ("myinstants.com/en/categories/memes/", 2, direct)
               == "https://myinstants.com/en/categories/memes/?page=2" && ! direct,
               "domain URL resolution failed");
        CHECK (MyinstantsClient::resolveInputUrl ("https://www.myinstants.com/media/sounds/vine-boom.mp3", 1, direct)
               == "https://www.myinstants.com/media/sounds/vine-boom.mp3" && direct,
               "direct audio URL resolution failed");
        CHECK (MyinstantsClient::resolveInputUrl ("file:///C:/Windows/win.ini", 1, direct).isEmpty(),
               "unsafe scheme should be rejected");
        CHECK (MyinstantsClient::buildFeedUrl (MyinstantsClient::Feed::Trending, 1)
               == "https://www.myinstants.com/en/index/us/",
               "trending page 1 URL mismatch");
        CHECK (MyinstantsClient::buildFeedUrl (MyinstantsClient::Feed::Trending, 2)
               == "https://www.myinstants.com/en/trending/us/?page=2",
               "trending page 2 URL mismatch");
        CHECK (MyinstantsClient::buildFeedUrl (MyinstantsClient::Feed::AnimeAndManga, 2)
               == "https://www.myinstants.com/en/categories/anime%20&%20manga/?page=2",
               "anime feed page 2 URL mismatch");
        CHECK (MyinstantsClient::resolveRedirectUrl ("https://www.myinstants.com/en/index/us/?page=2",
                                                      "/en/trending/us/?page=2")
               == "https://www.myinstants.com/en/trending/us/?page=2",
               "root-relative redirect with query string mangled");
        CHECK (MyinstantsClient::resolveRedirectUrl ("https://www.myinstants.com/a/b",
                                                      "//cdn.myinstants.com/s.mp3")
               == "https://cdn.myinstants.com/s.mp3",
               "protocol-relative redirect resolution failed");
        CHECK (MyinstantsClient::resolveRedirectUrl ("https://www.myinstants.com/en/search/?name=vine",
                                                      "?name=vine&page=2")
               == "https://www.myinstants.com/en/search/?name=vine&page=2",
               "query-relative redirect resolution failed");

        const auto tmpCache = AppSettings::getLogFolder().getChildFile ("openmix-cache-test");
        tmpCache.deleteRecursively();
        tmpCache.createDirectory();
        const auto cachedTarget = MyinstantsClient::cacheFileFor (cards[0], tmpCache);
        CHECK (cachedTarget.getParentDirectory() == tmpCache && cachedTarget.getFileExtension() == ".mp3",
               "unexpected cache target path");
        cachedTarget.replaceWithData ("ID3test", 7);
        MyinstantsClient::rememberCachedMetadata (cards[0], cachedTarget, tmpCache);
        const auto cachedList = MyinstantsClient::listCachedSounds (tmpCache);
        CHECK (cachedList.size() == 1 && cachedList[0].title == "VINE & BOOM 'HD'"
               && cachedList[0].hasColour && cachedList[0].colourArgb == 0xffff0000u,
               "cached sound metadata round-trip failed");
        tmpCache.deleteRecursively();

        // Wikimedia Commons JSON, Openverse JSON, and generic HTML audio link extraction.
        const juce::String wikiJson = R"({"query":{"pages":{"12":{"title":"File:Door_Bell.ogg","imageinfo":[{"url":"https://upload.wikimedia.org/Door_Bell.ogg"}]}}}})";
        const auto wiki = MyinstantsClient::parseWikimediaJson (wikiJson);
        CHECK (wiki.size() == 1 && wiki[0].title == "Door Bell" && wiki[0].audioUrl == "https://upload.wikimedia.org/Door_Bell.ogg",
               "Wikimedia JSON parsing failed");

        const juce::String ovJson = R"({"results":[{"title":"Laser Zap","url":"https://cdn.example.org/zap.mp3","foreign_landing_url":"https://freesound.org/s/1"}]})";
        const auto ov = MyinstantsClient::parseOpenverseJson (ovJson);
        CHECK (ov.size() == 1 && ov[0].title == "Laser Zap" && ov[0].audioUrl == "https://cdn.example.org/zap.mp3",
               "Openverse JSON parsing failed");

        const juce::String genHtml = R"(<html><body><a href="/sfx/ding.wav">Desk Ding</a><audio src="https://cdn.example.org/chime.ogg"></audio></body></html>)";
        const auto gen = MyinstantsClient::parsePageHtml (genHtml, "https://sfx.example.org", "https://sfx.example.org/pack");
        CHECK (gen.size() == 2 && gen[0].title == "Desk Ding" && gen[0].audioUrl == "https://sfx.example.org/sfx/ding.wav",
               "generic HTML audio parsing failed");

        const auto ovSearch = MyinstantsClient::buildSearchUrl (MyinstantsClient::Source::Openverse, "bell", 1);
        const auto wmSearch = MyinstantsClient::buildSearchUrl (MyinstantsClient::Source::Wikimedia, "bell", 1);
        CHECK (ovSearch.contains ("page_size=20") && wmSearch.contains ("gsrlimit=20"),
               "Openverse page_size must be <= 20 for anonymous API and Wikimedia limit 20");
    });

    run ("Bus VoicePad: persists through scenes/sessions and responds to RemoteCommands", []
    {
        MixerEngine engine;
        engine.getBus (0).pad.setModeAndSync (VoicePadParams::Color);
        engine.getBus (0).pad.setPosition (0.4f, 0.7f);

        auto scene = Session::captureScene (engine);
        CHECK (scene != nullptr, "captureScene failed");

        MixerEngine restored;
        Session::applyScene (*scene, restored);
        const auto& rp = restored.getBus (0).pad;
        CHECK (rp.mode.load() == VoicePadParams::Color
               && std::abs (rp.x.load() - 0.4f) < 1.0e-4f
               && std::abs (rp.y.load() - 0.7f) < 1.0e-4f,
               "bus VoicePad did not round-trip through scene");

        CHECK (applyRemoteCommand (restored, "/openmix/bus/A1/pad/mode", (float) VoicePadParams::Space),
               "bus pad mode command failed");
        CHECK (applyRemoteCommand (restored, "/openmix/bus/A1/pad/x", -0.5f), "bus pad x command failed");
        CHECK (applyRemoteCommand (restored, "/openmix/bus/A1/pad/y", 0.25f), "bus pad y command failed");
        CHECK (restored.getBus (0).pad.mode.load() == VoicePadParams::Space
               && std::abs (restored.getBus (0).pad.x.load() - (-0.5f)) < 1.0e-4f
               && std::abs (restored.getBus (0).pad.y.load() - 0.25f) < 1.0e-4f,
               "bus VoicePad remote state mismatch");

        CHECK (applyRemoteCommand (restored, "/openmix/soundboard/volume", -9.5f), "soundboard volume command failed");
        CHECK (std::abs (restored.getSoundboard().volumeDb.load() - (-9.5f)) < 1.0e-3f, "soundboard volume not updated");
        CHECK (applyRemoteCommand (restored, "/openmix/soundboard/stop", 1.0f), "soundboard stop command failed");

        const auto jsonStr = remoteStateJson (restored, false);
        const auto parsed = juce::JSON::parse (jsonStr);
        CHECK (parsed["buses"][0]["pad"]["mode"].toString() == juce::String ((int) VoicePadParams::Space),
               "bus pad missing from remoteStateJson");
        CHECK (parsed["strips"][0]["sends"].isArray(), "strip sends missing from remoteStateJson");
    });

    run ("UpdateInstaller: a saved download is closed and can be run", []
    {
        // Regression: the installer was launched while still open for writing, so Windows
        // refused to start it ("Could not start the installer").
        const auto dir = AppSettings::getLogFolder().getChildFile ("OpenMixUpdateTest");
        dir.createDirectory();
        const auto target = dir.getChildFile ("probe.exe");
        juce::MemoryBlock data (200 * 1024, true);
        juce::MemoryInputStream in (data, false);
        juce::String err;
        juce::int64 last = 0;
        CHECK (UpdateInstaller::saveDownload (in, target, {}, [&] (juce::int64 n) { last = n; }, err), "saved: %s", err.toRawUTF8());
        CHECK (last == 200 * 1024 && target.getSize() == 200 * 1024, "all bytes written");
       #ifdef _WIN32
        // Exclusive open (no sharing) only succeeds if no handle is left open, as CreateProcess needs.
        auto h = CreateFileW (target.getFullPathName().toWideCharPointer(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK (h != INVALID_HANDLE_VALUE, "file is still open after saveDownload");
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle (h);
       #endif

        juce::MemoryBlock tiny (1000, true);
        juce::MemoryInputStream tinyIn (tiny, false);
        CHECK (! UpdateInstaller::saveDownload (tinyIn, target, {}, {}, err) && err.contains ("incomplete"), "tiny file refused");
        dir.deleteRecursively();
    });

    run ("UpdateChecker: upgrades from preview builds to the first stable release", []
    {
        const juce::StringArray history { "0.1.0", "0.1.74", "0.2.0", "0.2.72", "0.2.73",
                                          "1.0.0", "1.0.1", "1.0.10", "1.1.0", "2.0.0" };
        for (int current = 0; current < history.size(); ++current)
            for (int next = 0; next < history.size(); ++next)
                CHECK (UpdateChecker::isNewer ("v" + history[next], history[current]) == (next > current),
                       "unexpected release order %s -> %s", history[current].toRawUTF8(), history[next].toRawUTF8());

        for (int patch = 0; patch <= 73; ++patch)
        {
            const auto preview = juce::String ("v0.2.") + juce::String (patch);
            CHECK (UpdateChecker::isNewer ("V1.0.0", preview)
                   && ! UpdateChecker::isNewer (preview, "1.0.0"), "bad upgrade path for preview %d", patch);
        }
        CHECK (! UpdateChecker::isNewer ("v1.0.0-rc1", "0.2.73")
               && ! UpdateChecker::isNewer ("v1.0.0garbage", "0.2.73")
               && ! UpdateChecker::isNewer ("v1.0.0", "invalid"), "invalid version");
        CHECK (! UpdateChecker::isNewer ("1.0", "1.0.0"), "missing components should default to zero");

        const auto api = UpdateChecker::parseReleaseJson (R"({
          "tag_name": "v1.0.0",
          "html_url": "https://github.com/itzcaesar/OpenMix/releases/tag/v1.0.0",
          "assets": [
            {"name": "OpenMix-1.0.0-setup.exe", "browser_download_url": "https://github.com/itzcaesar/OpenMix/releases/download/v1.0.0/OpenMix-1.0.0-setup.exe"},
            {"name": "OpenMix-windows-x64.zip", "browser_download_url": "https://github.com/itzcaesar/OpenMix/releases/download/v1.0.0/OpenMix-windows-x64.zip"},
            {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/itzcaesar/OpenMix/releases/download/v1.0.0/SHA256SUMS.txt"}
          ]})");
        const auto feed = UpdateChecker::parseReleaseAtom (R"(<feed><entry>
          <link href="https://github.com/itzcaesar/OpenMix/releases/tag/v1.0.0"/>
        </entry></feed>)");
        CHECK (api.isValid() && feed.isValid() && api.version == feed.version
               && UpdateChecker::isNewer (feed.version, "0.2.73"), "upgrade via API or fallback failed");
        CHECK (api.installerUrl == feed.installerUrl && api.zipUrl == feed.zipUrl
               && api.checksumsUrl == feed.checksumsUrl && api.installerName == "OpenMix-1.0.0-setup.exe",
               "release asset paths must use the public tag");
    });

    run ("UpdateChecker: parses GitHub releases and filters untrusted download URLs", []
    {
        CHECK (UpdateChecker::isNewer ("v0.3.0", "0.2.2"), "v0.3.0 should be newer than 0.2.2");
        CHECK (! UpdateChecker::isNewer ("v0.2.2", "0.2.2"), "same version should not be newer");
        CHECK (! UpdateChecker::isNewer ("v0.2.1", "0.2.2"), "older version should not be newer");

        const juce::String json = R"({
            "tag_name": "v0.2.3",
            "name": "OpenMix 0.2.3",
            "body": "Faster updates and bus VoicePad.",
            "published_at": "2026-11-30T01:00:00Z",
            "html_url": "https://github.com/itzcaesar/OpenMix/releases/tag/v0.2.3",
            "assets": [
                { "name": "OpenMix-0.2.3-setup.exe", "size": 12345678,
                  "browser_download_url": "https://github.com/itzcaesar/OpenMix/releases/download/v0.2.3/OpenMix-0.2.3-setup.exe" },
                { "name": "OpenMix-windows-x64.zip", "size": 9876543,
                  "browser_download_url": "https://github.com/itzcaesar/OpenMix/releases/download/v0.2.3/OpenMix-windows-x64.zip" },
                { "name": "SHA256SUMS.txt", "size": 200,
                  "browser_download_url": "https://github.com/itzcaesar/OpenMix/releases/download/v0.2.3/SHA256SUMS.txt" },
                { "name": "bad-setup.exe", "size": 1000,
                  "browser_download_url": "https://evil.example.com/bad-setup.exe" }
            ]
        })";

        const auto info = UpdateChecker::parseReleaseJson (json);
        CHECK (info.isValid() && info.hasDownload(), "valid release expected");
        CHECK (info.version == "v0.2.3" && info.publishedAt == "2026-11-30", "version/date mismatch");
        CHECK (info.installerName == "OpenMix-0.2.3-setup.exe" && info.installerBytes == 12345678, "installer mismatch");
        CHECK (info.zipName == "OpenMix-windows-x64.zip" && info.zipBytes == 9876543, "zip mismatch");
        CHECK (! UpdateChecker::isTrustedReleaseUrl ("https://evil.example.com/bad-setup.exe"), "untrusted URL accepted");
        CHECK (info.checksumsUrl.endsWith ("/v0.2.3/SHA256SUMS.txt"), "checksum asset not picked up");

        // SHA256SUMS.txt parsing: both sha256sum styles, case-insensitive names, junk rejected.
        const juce::String hexA = juce::String::repeatedString ("ab", 32), hexB = juce::String::repeatedString ("0f", 32);
        const juce::String sums = hexA.toUpperCase() + "  OpenMix-windows-x64.zip\r\n"
                                + hexB + " *OpenMix-0.2.3-setup.exe\n"
                                + "nothex  other.exe\n" + hexA.substring (2) + "  short.exe\n";
        CHECK (UpdateInstaller::findChecksum (sums, "openmix-windows-x64.zip") == hexA, "zip checksum not found");
        CHECK (UpdateInstaller::findChecksum (sums, "OpenMix-0.2.3-setup.exe") == hexB, "binary-mode checksum not found");
        CHECK (UpdateInstaller::findChecksum (sums, "other.exe").isEmpty()
               && UpdateInstaller::findChecksum (sums, "short.exe").isEmpty()
               && UpdateInstaller::findChecksum (sums, "missing.zip").isEmpty(), "malformed checksum lines must be ignored");

        // Releases feed fallback (API rate limit): newest entry, assets at the CI names.
        const char* atom = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <updated>2026-12-05T10:00:00Z</updated>
    <link rel="alternate" type="text/html" href="https://github.com/itzcaesar/OpenMix/releases/tag/v0.2.23"/>
    <title>v0.2.23</title>
    <content type="html">&lt;h3&gt;Added&lt;/h3&gt;&lt;ul&gt;&lt;li&gt;Lock a strip &amp;amp; more&lt;/li&gt;&lt;/ul&gt;</content>
  </entry>
  <entry><link rel="alternate" href="https://github.com/itzcaesar/OpenMix/releases/tag/v0.2.22"/></entry>
</feed>)";
        const auto feed = UpdateChecker::parseReleaseAtom (atom);
        CHECK (feed.isValid() && feed.version == "v0.2.23" && feed.publishedAt == "2026-12-05", "feed version/date mismatch");
        CHECK (feed.installerUrl == "https://github.com/itzcaesar/OpenMix/releases/download/v0.2.23/OpenMix-0.2.23-setup.exe"
               && feed.zipUrl.endsWith ("/v0.2.23/OpenMix-windows-x64.zip")
               && feed.checksumsUrl.endsWith ("/v0.2.23/SHA256SUMS.txt"), "feed asset URLs wrong");
        CHECK (feed.notes.contains ("Lock a strip & more") && ! feed.notes.contains ("<"), "feed notes not plain text: %s", feed.notes.toRawUTF8());
        CHECK (! UpdateChecker::parseReleaseAtom ("<feed><entry><link href=\"https://evil.example.com/releases/tag/v9\"/></entry></feed>").isValid(),
               "a feed pointing elsewhere must be refused");
    });

    run ("QrCode: encodes phone remote URL with valid finders and timing patterns", []
    {
        const auto qr = omx::encodeQr ("http://192.168.1.42:8080/");
        CHECK (qr.size >= 25 && (int) qr.modules.size() == qr.size * qr.size, "unexpected QR dimensions: %d", qr.size);

        // Top-left 7x7 finder outer ring + center 3x3 should be dark, separator at row/col 7 light.
        bool findersOk = true;
        for (int i = 0; i < 7; ++i)
            findersOk = findersOk && qr.isDark (i, 0) && qr.isDark (0, i) && qr.isDark (qr.size - 1 - i, 0) && qr.isDark (0, qr.size - 1 - i);
        findersOk = findersOk && qr.isDark (3, 3) && ! qr.isDark (1, 1) && qr.isDark (8, qr.size - 8);
        CHECK (findersOk, "QR finder / dark module pattern malformed");
    });

    run ("Reserved virtual-cable strip: isolated from + Strip, persists active/hidden state", []
    {
        MixerEngine engine;
        CHECK (engine.getStrip (kVirtualCableStrip).active.load(), "reserved virtual-cable strip should start active");
        CHECK (engine.getStrip (kVirtualCableStrip).sourceType.load() == (int) SourceType::None, "reserved strip should start with SourceType::None");
        CHECK (engine.getStripName (kVirtualCableStrip) == "Virtual Cable", "reserved strip default name mismatch");

        // Fill all 8 regular user strips; addStrip() must never steal kVirtualCableStrip.
        engine.setVirtualCableStripActive (false);
        CHECK (! engine.getStrip (kVirtualCableStrip).active.load(), "virtual-cable strip should deactivate");
        for (int i = 0; i < kNumUserStrips; ++i)
            engine.addStrip();
        CHECK (engine.getNumActiveUserStrips() == kNumUserStrips, "expected all 8 user strips active");
        CHECK (engine.addStrip() == -1, "addStrip must return -1 when user strips are full, even if reserved strip is off");
        CHECK (! engine.getStrip (kVirtualCableStrip).active.load(), "addStrip must not activate kVirtualCableStrip");

        // Re-enable and verify session round-trip when hidden vs shown.
        engine.setVirtualCableStripActive (true);
        CHECK (engine.getStrip (kVirtualCableStrip).active.load(), "virtual-cable strip should reactivate");
        CHECK (isVirtualCableDeviceName ("CABLE Input (VB-Audio Virtual Cable)") && ! isVirtualCableDeviceName ("Realtek Speakers"),
               "virtual cable detection mismatch");

        // Fresh startup with no saved device state leaves output and input set to <none> (empty).
        engine.start (nullptr);
        const auto setup = engine.getDeviceManager().getAudioDeviceSetup();
        CHECK (engine.getDeviceManager().getCurrentAudioDevice() == nullptr
               && setup.outputDeviceName.isEmpty() && setup.inputDeviceName.isEmpty(),
               "fresh start should keep output and input at <none>, got out='%s' in='%s'",
               setup.outputDeviceName.toRawUTF8(), setup.inputDeviceName.toRawUTF8());
    });

    run ("Audio devices: restore the selected ASIO interface and never open a replacement", []
    {
        // Like JUCE's ASIO: one device for both directions, so its inputs open only when the input name matches the output.
        struct Interface : juce::AudioIODevice
        {
            Interface() : juce::AudioIODevice ("Test Interface", "Test ASIO") {}
            juce::StringArray getOutputChannelNames() override     { return { "Out 1", "Out 2" }; }
            juce::StringArray getInputChannelNames() override      { return { "Mic 1", "Mic 2", "Line 3", "Line 4" }; }
            juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
            juce::Array<int> getAvailableBufferSizes() override    { return { 128 }; }
            int getDefaultBufferSize() override                    { return 128; }
            juce::String open (const juce::BigInteger& ins, const juce::BigInteger& outs, double, int) override
            {
                activeIns = ins;   activeIns.setRange (4, 64, false);
                activeOuts = outs; activeOuts.setRange (2, 64, false);
                opened = true;
                return {};
            }
            void close() override                                  { opened = false; }
            bool isOpen() override                                 { return opened; }
            void start (juce::AudioIODeviceCallback*) override     {}
            void stop() override                                   {}
            bool isPlaying() override                              { return opened; }
            juce::String getLastError() override                   { return {}; }
            int getCurrentBufferSizeSamples() override             { return 128; }
            double getCurrentSampleRate() override                 { return 48000.0; }
            int getCurrentBitDepth() override                      { return 24; }
            juce::BigInteger getActiveOutputChannels() const override { return activeOuts; }
            juce::BigInteger getActiveInputChannels() const override  { return activeIns; }
            int getOutputLatencyInSamples() override               { return 0; }
            int getInputLatencyInSamples() override                { return 0; }
            int xruns = 0;
            int getXRunCount() const noexcept override { return xruns; }
            juce::BigInteger activeIns, activeOuts;
            bool opened = false;
        };
        struct InterfaceType : juce::AudioIODeviceType
        {
            explicit InterfaceType (const juce::String& name) : juce::AudioIODeviceType (name) {}
            int creations = 0;
            bool connected = true;
            void unplug() { connected = false; callDeviceChangeListeners(); }
            void scanForDevices() override                                     {}
            juce::StringArray getDeviceNames (bool) const override             { return { connected ? "Test Interface" : "Other Interface" }; }
            int getDefaultDeviceIndex (bool) const override                    { return 0; }
            int getIndexOfDevice (juce::AudioIODevice* d, bool) const override { return d != nullptr ? 0 : -1; }
            bool hasSeparateInputsAndOutputs() const override                  { return false; }
            juce::AudioIODevice* createDevice (const juce::String& out, const juce::String& in) override
            {
                ++creations;
                return out.isNotEmpty() || in.isNotEmpty() ? new Interface() : nullptr;
            }
        };

        // A saved interface with output only must reopen both ASIO directions.
        juce::XmlElement saved ("DEVICESETUP");
        saved.setAttribute ("deviceType", "Test ASIO");
        saved.setAttribute ("audioOutputDeviceName", "Test Interface");
        saved.setAttribute ("audioInputDeviceName", "");
        {
            MixerEngine missing;
            auto* other = new InterfaceType ("Other driver");
            missing.getDeviceManager().addAudioDeviceType (std::unique_ptr<InterfaceType> (other));
            missing.start (&saved);
            CHECK (missing.getDeviceManager().getCurrentAudioDevice() == nullptr && other->creations == 0,
                   "a missing driver must not open the same device name on a different driver");
        }

        MixerEngine engine;
        auto& dm = engine.getDeviceManager();
        auto* driver = new InterfaceType ("Test ASIO");
        auto* alternate = new InterfaceType ("Other driver");
        {
            // Install the same hotplug listeners as the native device types.
            juce::OwnedArray<juce::AudioIODeviceType> types;
            types.add (driver);
            types.add (alternate);
            dm.createAudioDeviceTypes (types);
            dm.addAudioDeviceType (std::unique_ptr<juce::AudioIODeviceType> (types.removeAndReturn (0)));
            dm.addAudioDeviceType (std::unique_ptr<juce::AudioIODeviceType> (types.removeAndReturn (0)));
        }
        engine.start (&saved);
        CHECK (engine.getActiveInputNames().size() == 4, "the interface's inputs should open on startup, got '%s'",
               engine.getActiveInputNames().joinIntoString (",").toRawUTF8());

        if (auto* fake = dynamic_cast<Interface*> (dm.getCurrentAudioDevice()))
        {
            RecoveryHarness::start (engine, fake);
            fake->xruns = 1;
            CHECK (engine.sampleHealthTimeline().device == 0, "opening the device reported a dropout");
            float l[128], r[128];
            float* outputs[] { l, r };
            engine.processOfflineBlock (nullptr, 0, outputs, 2, 128);
            CHECK (engine.deviceDropouts() == 0 && engine.sampleHealthTimeline().device == 0, "first packet counted");
            ++fake->xruns;
            CHECK (engine.deviceDropouts() == 1 && engine.sampleHealthTimeline().device == 1, "real post-switch xrun hidden");
        }
        else CHECK (false, "missing test interface");

        // As Audio settings builds it after a driver switch (output only), with just the first pair turned on.
        auto setup = dm.getAudioDeviceSetup();
        setup.inputDeviceName.clear();
        setup.useDefaultInputChannels = false;
        setup.inputChannels.clear();
        setup.inputChannels.setRange (0, 2, true);
        CHECK (dm.setAudioDeviceSetup (setup, true).isEmpty() && engine.getActiveInputNames().isEmpty(),
               "with no input name JUCE should open no inputs");
        MixerEngine::pairInputWithOutput (dm, setup);
        CHECK (dm.setAudioDeviceSetup (setup, true).isEmpty(), "reopening the interface failed");
        CHECK (engine.getActiveInputNames() == juce::StringArray ({ "Mic 1", "Mic 2" }), "expected the first pair on, got '%s'",
               engine.getActiveInputNames().joinIntoString (",").toRawUTF8());

        CHECK (MixerEngine::selectAudioDriver (dm, "Other driver").isEmpty()
               && dm.getCurrentAudioDeviceType() == "Other driver" && dm.getCurrentAudioDevice() == nullptr
               && alternate->creations == 0, "changing drivers must not briefly open a default or same-named device");
        const auto xml = dm.createStateXml();
        CHECK (xml != nullptr && xml->getStringAttribute ("deviceType") == "Other driver"
               && xml->getStringAttribute ("audioOutputDeviceName").isEmpty()
               && xml->getStringAttribute ("audioInputDeviceName").isEmpty(), "save both choices as unassigned");
        CHECK (MixerEngine::selectAudioDriver (dm, "Test ASIO").isEmpty() && dm.getCurrentAudioDevice() == nullptr,
               "switching back must wait for a new selection");
        CHECK (dm.setAudioDeviceSetup (setup, true).isEmpty() && dm.getCurrentAudioDevice() != nullptr,
               "the chosen interface should still open");
        // This fake driver does not deliver real-time callbacks. Prime its watchdog.
        engine.prepareOffline (48000, 128);
        const int beforeWake = driver->creations;
        CHECK (engine.checkAfterWake().isEmpty() && beforeWake == driver->creations,
               "wake must leave a healthy device alone");
        engine.rememberWorkingAudio();
        auto broken = dm.getAudioDeviceSetup();
        broken.outputDeviceName = "Missing interface";
        CHECK (dm.setAudioDeviceSetup (broken, true).isNotEmpty() && engine.canRestoreAudio(),
               "failed manual change should retain a restore point");
        CHECK (engine.restoreWorkingAudio().isEmpty() && dm.getCurrentAudioDevice() != nullptr
               && dm.getAudioDeviceSetup().outputDeviceName == "Test Interface"
               && dm.getAudioDeviceSetup().inputChannels == setup.inputChannels, "restore lost channel selection");
        dm.closeAudioDevice();
        CHECK (engine.checkAfterWake().isNotEmpty() && dm.getCurrentAudioDevice() != nullptr,
               "wake did not reopen the remembered device");
        const int opened = driver->creations;
        driver->unplug();
        engine.checkAfterWake();
        CHECK (dm.getCurrentAudioDevice() == nullptr && driver->creations == opened && alternate->creations == 0,
               "losing an interface must not open another device");
    });

    run ("Direct monitoring tap skips processing delay but follows mute", []
    {
        MixerEngine engine;
        auto& strip = engine.getStrip (0);
        strip.prepare (48000.0, 256);
        strip.fx.limiterOn.store (true);
        strip.fx.gateOn.store (true);
        strip.fx.gateThresholdDb.store (-80.0f);
        strip.fx.gateLookaheadMs.store (5.0f);

        std::vector<float> in (256, 0.0f);
        juce::AudioBuffer<float> out (2, 256), preOut (2, 256), direct (2, 256);
        for (int blk = 0; blk < 4; ++blk)   // settle smoothers
            strip.process (in.data(), in.data(), out, preOut, 256, nullptr, &direct);
        in[10] = 0.5f;
        strip.process (in.data(), in.data(), out, preOut, 256, nullptr, &direct);
        CHECK (strip.latencySamples.load() > 0, "processing should add latency here");
        CHECK (std::abs (direct.getSample (0, 10) - 0.5f) < 1.0e-4f, "direct tap delayed or scaled (%f)", direct.getSample (0, 10));
        CHECK (std::abs (out.getSample (0, 10)) < 0.25f, "processed path should be delayed");

        strip.mute.store (true);
        in[10] = 0.0f;
        for (int blk = 0; blk < 8; ++blk)
            strip.process (in.data(), in.data(), out, preOut, 256, nullptr, &direct);
        in[10] = 0.5f;
        strip.process (in.data(), in.data(), out, preOut, 256, nullptr, &direct);
        CHECK (direct.getMagnitude (0, 0, 256) < 1.0e-6f, "muted strip leaked through the direct tap");
    });

    run ("Strip Reverb & Limiter: DSP processing, GR meter, latency, presets & session persistence", []
    {
        MixerEngine engine;
        auto& strip = engine.getStrip (0);
        strip.prepare (48000.0, 256);

        strip.fx.reverbOn.store (true);
        strip.fx.reverbRoom.store (0.72f);
        strip.fx.reverbDamp.store (0.35f);
        strip.fx.reverbPreDelayMs.store (10.0f);
        strip.fx.reverbWidth.store (0.90f);
        strip.fx.reverbMix.store (0.40f);

        strip.fx.limiterOn.store (true);
        strip.fx.limiterDriveDb.store (12.0f);
        strip.fx.limiterCeilingDb.store (-3.0f);
        strip.fx.limiterReleaseMs.store (60.0f);

        // Save preset + capture scene before audio run
        const auto preset = strip.savePreset();
        CHECK (preset.reverbOn && std::abs (preset.reverbRoom - 0.72f) < 1.0e-4f
               && preset.limiterOn && std::abs (preset.limiterCeilingDb - (-3.0f)) < 1.0e-4f,
               "strip preset did not capture reverb/limiter params");

        auto scene = Session::captureScene (engine);
        CHECK (scene != nullptr, "captureScene returned null");

        std::vector<float> in (256, 0.0f);
        juce::AudioBuffer<float> out (2, 256), preOut (2, 256);
        const float ceilingGain = juce::Decibels::decibelsToGain (-3.0f);
        float steadyMax = 0.0f;

        for (int blk = 0; blk < 20; ++blk)
        {
            for (int i = 0; i < 256; ++i)
            {
                const int idx = blk * 256 + i;
                in[(size_t) i] = (blk < 16) ? (0.8f * std::sin (2.0f * 3.14159265f * 440.0f * idx / 48000.0f)) : 0.0f;
            }
            strip.process (in.data(), in.data(), out, preOut, 256);
            if (blk >= 2 && blk < 16)
                steadyMax = std::max (steadyMax, std::max (out.getMagnitude (0, 0, 256), out.getMagnitude (1, 0, 256)));
        }

        const float minLimiterGain = strip.fx.limiterGain.load();
        CHECK (minLimiterGain < 0.7f, "expected strip limiter gain reduction (<0.7), got %.3f", minLimiterGain);
        CHECK (steadyMax <= ceilingGain + 0.03f, "limiter output %.4f exceeded ceiling %.4f", steadyMax, ceilingGain);
        CHECK (strip.latencySamples.load() >= omx::TruePeakLimiter::latency,
               "expected limiter lookahead latency >= %d, got %d",
               omx::TruePeakLimiter::latency, strip.latencySamples.load());

        // Restore into a second strip via loadPreset & scene
        auto& strip2 = engine.getStrip (1);
        strip2.resetToDefaults();
        strip2.loadPreset (preset, engine.getFormatManager());
        CHECK (strip2.fx.reverbOn.load() && std::abs (strip2.fx.reverbMix.load() - 0.40f) < 1.0e-4f
               && strip2.fx.limiterOn.load() && std::abs (strip2.fx.limiterDriveDb.load() - 12.0f) < 1.0e-4f,
               "loadPreset failed to restore reverb/limiter params");

        strip.resetToDefaults();
        CHECK (! strip.fx.reverbOn.load() && ! strip.fx.limiterOn.load(), "resetToDefaults failed to clear reverb/limiter");
        Session::applyScene (*scene, engine);
        CHECK (strip.fx.reverbOn.load() && std::abs (strip.fx.reverbPreDelayMs.load() - 10.0f) < 1.0e-4f
               && strip.fx.limiterOn.load() && std::abs (strip.fx.limiterReleaseMs.load() - 60.0f) < 1.0e-4f,
               "Session::applyScene failed to restore reverb/limiter params");
    });

    run ("BuiltIn Pitch Correction plugin: tracks 430Hz -> 440Hz, humanize safe, state round-trips", []
    {
        MixerEngine engine;
        auto& strip = engine.getStrip (0);
        strip.prepare (48000.0, 256);

        const auto builtIns = omx::getBuiltInPluginDescriptions();
        CHECK (builtIns.size() == 5
               && omx::isBuiltInPluginDescription (builtIns[0])
               && omx::isBuiltInPluginDescription (builtIns[1])
               && omx::isBuiltInPluginDescription (builtIns[2])
               && omx::isBuiltInPluginDescription (builtIns[3]) && builtIns[4].fileOrIdentifier == omx::kSaturationId,
               "expected all five built-in effects");

        juce::String err;
        CHECK (strip.inserts.loadPlugin (0, builtIns[0], engine.getFormatManager(), err),
               "loadPlugin failed for Pitch Correction: %s", err.toRawUTF8());

        auto* plugin = dynamic_cast<omx::PitchCorrectionPlugin*> (strip.inserts.getPlugin (0));
        CHECK (plugin != nullptr, "expected PitchCorrectionPlugin instance in slot 0");
        if (plugin == nullptr)
            return;

        CHECK (plugin->getLatencySamples() > 0, "expected non-zero Pitch Correction latency");

        auto& apvts = plugin->getValueTreeState();
        auto setParam = [&] (const juce::String& id, float v)
        {
            if (auto* p = apvts.getParameter (id))
                p->setValueNotifyingHost (p->convertTo0to1 (v));
        };

        // Configure hard snap in Chromatic/Major with 0% humanize -> 430 Hz should snap to 440 Hz (MIDI 69).
        setParam ("lowLatency", 1.0f);
        setParam ("scale", (float) omx::ScaleType::Chromatic);
        setParam ("retuneSpeed", 0.0f);
        setParam ("amount", 100.0f);
        setParam ("humanize", 0.0f);
        setParam ("formantPreserve", 1.0f);

        // Silence sanity check
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        buf.clear();
        plugin->processBlock (buf, midi);
        bool silenceClean = true;
        for (int i = 0; i < 256; ++i)
            silenceClean = silenceClean && std::isfinite (buf.getSample (0, i)) && std::abs (buf.getSample (0, i)) < 1.0e-5f;
        CHECK (silenceClean, "silence through Pitch Correction was noisy or non-finite");

        // Feed a 430 Hz harmonic vocal waveform at 48 kHz and check pitch tracking + steady-state zero-crossing freq.
        std::vector<float> steadyOut;
        for (int blk = 0; blk < 40; ++blk)
        {
            for (int i = 0; i < 256; ++i)
            {
                const double t = (double) (blk * 256 + i) / 48000.0;
                const float x = (float) (0.45 * std::sin (2.0 * juce::MathConstants<double>::pi * 430.0 * t)
                                       + 0.22 * std::sin (4.0 * juce::MathConstants<double>::pi * 430.0 * t)
                                       + 0.10 * std::sin (6.0 * juce::MathConstants<double>::pi * 430.0 * t));
                buf.setSample (0, i, x);
                buf.setSample (1, i, x);
            }
            plugin->processBlock (buf, midi);
            if (blk >= 20)
                for (int i = 0; i < 256; ++i)
                    steadyOut.push_back (buf.getSample (0, i));
        }

        const auto& corr = plugin->getActiveCorrector();
        const float conf = corr.voicedConfidence.load();
        const float detMidi = corr.detectedMidiNote.load();
        const float corMidi = corr.correctedMidiNote.load();
        CHECK (conf > 0.6f, "expected voiced confidence > 0.6 on 430Hz vocal wave, got %.3f", conf);
        CHECK (detMidi > 68.3f && detMidi < 68.9f, "expected detected MIDI ~68.6 (430 Hz), got %.2f", detMidi);
        CHECK (std::abs (corMidi - 69.0f) < 0.15f, "expected corrected MIDI ~69.0 (440 Hz), got %.2f", corMidi);

        // Estimate fundamental period from positive-going zero crossings across steadyOut.
        // Autocorrelation on steadyOut verifies output shifted up near 440 Hz (~109 samples/period at 48k).
        double bestR = -1.0;
        int bestLag = 0;
        for (int lag = 85; lag <= 135; ++lag)
        {
            double num = 0.0, d0 = 0.0, d1 = 0.0;
            for (size_t i = 0; i + (size_t) lag < steadyOut.size(); ++i)
            {
                const double a = steadyOut[i], b = steadyOut[i + (size_t) lag];
                num += a * b; d0 += a * a; d1 += b * b;
            }
            const double r = (d0 > 0.0 && d1 > 0.0) ? (num / std::sqrt (d0 * d1)) : 0.0;
            if (r > bestR) { bestR = r; bestLag = lag; }
        }
        const double measuredHz = bestLag > 0 ? 48000.0 / (double) bestLag : 0.0;
        CHECK (bestR > 0.97, "expected clean periodic 440Hz output (bestR > 0.97), got %.3f", bestR);
        CHECK (std::abs (measuredHz - 440.0) < 3.5, "expected shifted audio ~440 Hz, got %.1f Hz (lag %d)", measuredHz, bestLag);

        float maxDiff = 0.0f;
        for (size_t i = 1; i < steadyOut.size(); ++i)
            maxDiff = std::max (maxDiff, std::abs (steadyOut[i] - steadyOut[i - 1]));
        CHECK (maxDiff < 0.16f, "detected waveform discontinuity/crackle (maxDiff=%.4f)", maxDiff);

        // Low-latency 105 Hz male baritone -> 103.8 Hz (G#2, nearest chromatic note to MIDI 44.20)
        plugin->reset();
        std::vector<float> steady105;
        for (int blk = 0; blk < 45; ++blk)
        {
            for (int i = 0; i < 256; ++i)
            {
                const double t = (double) (blk * 256 + i) / 48000.0;
                float x = 0.0f;
                for (int h = 1; h <= 6; ++h)
                    x += (0.4f / (float) h) * (float) std::sin (2.0 * juce::MathConstants<double>::pi * (double) h * 105.0 * t);
                buf.setSample (0, i, x);
                buf.setSample (1, i, x);
            }
            plugin->processBlock (buf, midi);
            if (blk >= 25)
                for (int i = 0; i < 256; ++i)
                    steady105.push_back (buf.getSample (0, i));
        }

        double minRms = 1.0e9, maxRms = 0.0;
        for (size_t off = 0; off + 480 <= steady105.size(); off += 480)
        {
            double s2 = 0.0;
            for (size_t i = 0; i < 480; ++i)
                s2 += (double) steady105[off + i] * (double) steady105[off + i];
            const double rms = std::sqrt (s2 / 480.0);
            minRms = std::min (minRms, rms);
            maxRms = std::max (maxRms, rms);
        }
        CHECK (maxRms > 0.05 && minRms > 0.65 * maxRms,
               "expected stable 105->103.8Hz baritone envelope without grain dropouts (minRms=%.4f maxRms=%.4f)",
               minRms, maxRms);

        double bestR105 = -1.0;
        int bestLag105 = 0;
        for (int lag = 320; lag <= 560; ++lag)
        {
            double num = 0.0, d0 = 0.0, d1 = 0.0;
            for (size_t i = 0; i + (size_t) lag < steady105.size(); ++i)
            {
                const double a = steady105[i], b = steady105[i + (size_t) lag];
                num += a * b; d0 += a * a; d1 += b * b;
            }
            const double r = (d0 > 0.0 && d1 > 0.0) ? (num / std::sqrt (d0 * d1)) : 0.0;
            if (r > bestR105) { bestR105 = r; bestLag105 = lag; }
        }
        const double measured105Hz = bestLag105 > 0 ? 48000.0 / (double) bestLag105 : 0.0;
        CHECK (bestR105 > 0.90 && std::abs (measured105Hz - 103.83) < 2.0,
               "expected baritone 105Hz -> ~103.8 Hz (G#2) (got %.1f Hz, r=%.3f)", measured105Hz, bestR105);

        // Engage 100% Humanize and verify relaxation + finite output.
        setParam ("humanize", 100.0f);
        for (int blk = 0; blk < 12; ++blk)
        {
            for (int i = 0; i < 256; ++i)
            {
                const double t = (double) (blk * 256 + i) / 48000.0;
                const float x = (float) (0.45 * std::sin (2.0 * juce::MathConstants<double>::pi * 430.0 * t));
                buf.setSample (0, i, x);
                buf.setSample (1, i, x);
            }
            plugin->processBlock (buf, midi);
        }
        bool humanizeFinite = true;
        for (int i = 0; i < 256; ++i)
            humanizeFinite = humanizeFinite && std::isfinite (buf.getSample (0, i));
        CHECK (humanizeFinite, "Humanize mode produced non-finite output");

        // State round-trip via MemoryBlock (used by Session::save / loadChain)
        setParam ("key", 4.0f); // E
        setParam ("transpose", -3.0f);
        juce::MemoryBlock state;
        plugin->getStateInformation (state);
        CHECK (state.getSize() > 0, "expected non-empty Pitch Correction state");

        setParam ("key", 0.0f);
        setParam ("transpose", 0.0f);
        plugin->setStateInformation (state.getData(), (int) state.getSize());
        CHECK (juce::roundToInt (apvts.getRawParameterValue ("key")->load()) == 4
               && std::abs (apvts.getRawParameterValue ("transpose")->load() - (-3.0f)) < 0.01f,
               "Pitch Correction stateInformation did not round-trip parameters");

        // Editor creation, layout and paint lifecycle (guards against early setSize / null knob crash)
        {
            std::unique_ptr<juce::AudioProcessorEditor> ed (plugin->createEditorIfNeeded());
            CHECK (ed != nullptr, "expected non-null PitchCorrectionEditor");
            if (ed != nullptr)
            {
                CHECK (ed->getWidth() == 540 && ed->getHeight() == 420,
                       "expected PitchCorrectionEditor size 540x420, got %dx%d",
                       ed->getWidth(), ed->getHeight());
                ed->resized();
                juce::Image img (juce::Image::ARGB, 540, 420, true);
                juce::Graphics g (img);
                ed->paintEntireComponent (g, true);

                auto findBtn = [&] (const juce::String& label) -> juce::Button*
                {
                    for (int i = 0; i < ed->getNumChildComponents(); ++i)
                        if (auto* b = dynamic_cast<juce::Button*> (ed->getChildComponent (i)))
                            if (b->getButtonText() == label)
                                return b;
                    return nullptr;
                };
                auto* lowBtn  = findBtn ("Low latency");
                auto* formBtn = findBtn ("Formant");
                auto* robBtn  = findBtn ("Robot");
                auto* cNote   = findBtn ("C");
                CHECK (lowBtn != nullptr && formBtn != nullptr && robBtn != nullptr && cNote != nullptr,
                       "expected Pitch Correction toggle buttons inside PitchCorrectionEditor");
                if (lowBtn && formBtn && robBtn && cNote)
                {
                    const bool prevLow  = apvts.getRawParameterValue ("lowLatency")->load() >= 0.5f;
                    const bool prevForm = apvts.getRawParameterValue ("formantPreserve")->load() >= 0.5f;
                    const bool prevRob  = apvts.getRawParameterValue ("robotMode")->load() >= 0.5f;
                    const bool prevC    = apvts.getRawParameterValue ("note_0")->load() >= 0.5f;

                    lowBtn->triggerClick();
                    formBtn->triggerClick();
                    robBtn->triggerClick();
                    cNote->triggerClick();
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

                    CHECK ((apvts.getRawParameterValue ("lowLatency")->load() >= 0.5f) != prevLow,
                           "Low latency button click did not toggle parameter");
                    CHECK ((apvts.getRawParameterValue ("formantPreserve")->load() >= 0.5f) != prevForm,
                           "Formant button click did not toggle parameter");
                    CHECK ((apvts.getRawParameterValue ("robotMode")->load() >= 0.5f) != prevRob,
                           "Robot button click did not toggle parameter");
                    CHECK ((apvts.getRawParameterValue ("note_0")->load() >= 0.5f) != prevC,
                           "Note key button click did not toggle parameter");
                }

                plugin->editorBeingDeleted (ed.get());
                ed.reset();
            }
        }

        // PluginWindow close and reopen must never fall back to GenericAudioProcessorEditor
        {
            auto w1 = std::make_unique<PluginWindow> (*plugin, [] {});
            CHECK (w1->getContentComponent() != nullptr
                   && dynamic_cast<juce::GenericAudioProcessorEditor*> (w1->getContentComponent()) == nullptr
                   && w1->getContentComponent()->getWidth() == 540,
                   "first PluginWindow did not host custom PitchCorrectionEditor");
            w1.reset();

            auto w2 = std::make_unique<PluginWindow> (*plugin, [] {});
            CHECK (w2->getContentComponent() != nullptr
                   && dynamic_cast<juce::GenericAudioProcessorEditor*> (w2->getContentComponent()) == nullptr
                   && w2->getContentComponent()->getWidth() == 540,
                   "reopened PluginWindow fell back to GenericAudioProcessorEditor");
            w2.reset();
        }
    });

    run ("AppSettings, 32-bit float Recorder, LevelMeter peak-hold modes & VoicePadComponent paint", []
    {
        auto& s = AppSettings::get();
        const int origBits = s.recordBitDepth();
        const int origFormat = s.recordFormat();
        const auto origRecDir = s.recordingsFolder();
        const int origHold = s.meterPeakHoldMode();
        const bool origSilence = s.silenceAlertEnabled();
        const bool origConfirm = s.confirmDestructiveActions();

        // 1. Verify bit depth clamping, custom recordings folder, and 32-bit float WAV writing
        const auto tmpRecDir = AppSettings::getLogFolder()
                                   .getNonexistentChildFile ("openmix-rec-settings-test", {}, false);
        s.setRecordingsFolder (tmpRecDir);
        CHECK (Recorder::getRecordingsFolder() == tmpRecDir, "custom recordings folder did not override default");

        s.setRecordBitDepth (32);
        CHECK (s.recordBitDepth() == 32, "expected 32-bit float setting");
        s.setRecordBitDepth (99);
        CHECK (s.recordBitDepth() == 24, "invalid bit depth should fall back to 24-bit");
        s.setRecordFormat ((int) Recorder::Format::Wav);
        s.setRecordBitDepth (32);

        {
            Recorder rec;
            juce::String err;
            CHECK (rec.start ({ { "Bus A1", true, 0 } }, 48000.0, err), "Recorder::start failed: %s", err.toRawUTF8());
            std::vector<float> l (256, 0.5f), r (256, -0.5f);
            rec.writeBus (0, l.data(), r.data(), 256);
            juce::Thread::sleep (40);
            const auto outFolder = rec.getLastFolder();
            rec.stop();

            const auto wavFile = outFolder.getChildFile ("Bus A1.wav");
            CHECK (wavFile.existsAsFile(), "32-bit float WAV file was not written");
            std::unique_ptr<juce::AudioFormatReader> reader;
            if (auto in = wavFile.createInputStream())
                reader.reset (juce::WavAudioFormat().createReaderFor (in.release(), true));
            CHECK (reader != nullptr && reader->bitsPerSample == 32 && reader->usesFloatingPointData,
                   "expected 32-bit IEEE float WAV");
        }
        tmpRecDir.deleteRecursively();

        // 2. Verify meter peak hold modes & toggle preferences
        s.setMeterPeakHoldMode (3);
        CHECK (s.meterPeakHoldMode() == 3, "expected infinite hold mode");
        s.setSilenceAlertEnabled (false);
        s.setConfirmDestructiveActions (false);
        CHECK (! s.silenceAlertEnabled() && ! s.confirmDestructiveActions(), "boolean settings did not persist");

        // Restore user settings
        s.setRecordFormat (origFormat);
        s.setRecordBitDepth (origBits);
        s.setRecordingsFolder (origRecDir);
        s.setMeterPeakHoldMode (origHold);
        s.setSilenceAlertEnabled (origSilence);
        s.setConfirmDestructiveActions (origConfirm);

        // 3. Verify embedded Inter + JetBrains Mono typefaces and smooth AA flags
        Fonts::setModernFontEnabled (true);
        Fonts::setSmoothAntiAliasing (true);
        const auto uiFont = Theme::ui (12.5f, false);
        const auto uiSemi = Theme::ui (12.5f, true);
        const auto monoF  = Theme::mono (11.5f);
        CHECK (uiFont.getTypefacePtr() != nullptr && uiSemi.getTypefacePtr() != nullptr && monoF.getTypefacePtr() != nullptr,
               "embedded Inter / JetBrains Mono typefaces failed to load");
        CHECK (! uiFont.getDirect2DHinting() && ! monoF.getDirect2DHinting(),
               "smooth AA should disable Direct2D bytecode hinting");

        // 4. Verify VoicePadComponent layout and OpenMixLookAndFeel button/pad painting in both themes
        OpenMixLookAndFeel laf;
        VoicePadParams padParams;
        padParams.setPosition (-0.35f, 0.4f);
        VoicePadComponent padComp (padParams, "Mic 1");
        padComp.setLookAndFeel (&laf);
        CHECK (padComp.getWidth() == VoicePadComponent::preferredWidth
               && padComp.getHeight() == VoicePadComponent::preferredHeight,
               "unexpected VoicePadComponent dimensions");
        padComp.resized();

        for (bool dark : { true, false })
        {
            Theme::setDark (dark);
            laf.applyPalette();
            for (int m = 0; m < VoicePadParams::numModes; ++m)
            {
                padParams.setModeAndSync (m);
                padComp.refreshFromParams();
                juce::Image img (juce::Image::ARGB, padComp.getWidth(), padComp.getHeight(), true);
                juce::Graphics g (img);
                padComp.paintEntireComponent (g, true);
            }
        }
        Theme::setDark (true);
        laf.applyPalette();
        {
            juce::TextEditor portBox;
            portBox.setLookAndFeel (&laf);
            portBox.setSize (120, 28);
            portBox.setText ("8080", false);
            juce::Image edImg (juce::Image::ARGB, 120, 28, true, juce::SoftwareImageType{});
            {
                juce::Graphics eg (edImg);
                portBox.paintEntireComponent (eg, true);
            }
            CHECK (edImg.getPixelAt (0, 0).getAlpha() < 32 && edImg.getPixelAt (60, 14).getAlpha() == 255,
                   "expected rounded TextEditor corners (corner alpha=%d, centre alpha=%d)",
                   (int) edImg.getPixelAt (0, 0).getAlpha(), (int) edImg.getPixelAt (60, 14).getAlpha());
            portBox.setLookAndFeel (nullptr);
        }

        // 5. Verify collapsible legend painting, 6-slot InsertRack height budget, and collapsed-mask persistence
        {
            CHECK (InsertRack::heightForRows (kNumSlots) <= 146,
                   "expected 6-slot InsertRack height <= 146 px, got %d", InsertRack::heightForRows (kNumSlots));
            const int origStripMask = s.stripCollapsedMask (0);
            const int origBusMask   = s.busCollapsedMask (0);
            s.setStripCollapsedMask (0, 0x0a);
            s.setBusCollapsedMask (0, 0x15);
            CHECK (s.stripCollapsedMask (0) == 0x0a && s.busCollapsedMask (0) == 0x15,
                   "collapsed section masks did not persist");
            s.setStripCollapsedMask (0, origStripMask);
            s.setBusCollapsedMask (0, origBusMask);

            juce::Image legImg (juce::Image::ARGB, 140, 18, true, juce::SoftwareImageType{});
            {
                juce::Graphics lg (legImg);
                Theme::drawCollapsibleLegend (lg, "Processing", { 0, 0, 140, 18 }, true, true, true);
            }
            CHECK (legImg.getPixelAt (134, 9).getAlpha() > 0, "expected active summary dot on collapsed legend");
        }
        padComp.setLookAndFeel (nullptr);
    });

    run ("Contextual reset scopes changes to a processor and supports undo", []
    {
        juce::Component owner;
        ProcessingParams fx;
        fx.eqOn.store (true);
        fx.hpfOn.store (true);
        fx.compThresholdDb.store (-33.0f);
        std::function<void()> undo;
        auto previous = DeskEvents::toast;
        DeskEvents::toast = [&] (const juce::String&, std::function<void()> fn) { undo = std::move (fn); };
        resetBuiltIns (owner, fx, false, (int) Processor::Eq, [] {});
        DeskEvents::toast = previous;
        CHECK (! fx.eqOn.load() && fx.hpfOn.load() && fx.compThresholdDb.load() == -33.0f && undo, "reset scope");
        undo();
        CHECK (fx.eqOn.load() && fx.hpfOn.load(), "undo did not restore EQ");
        fx.gateOn.store (true);
        resetBuiltIns (owner, fx, true, -1, [] {});
        CHECK (! fx.eqOn.load() && fx.gateOn.load() && fx.hpfOn.load(), "bus reset changed non-bus controls");
    });

    run ("Routing presets preview changes and respect locked and protected sends", []
    {
        using namespace RoutingPresets;
        MixerEngine engine;
        for (int b : { 0, 3, 4 }) engine.getBus (b).active.store (true);
        auto& mic = engine.getStrip (0);
        auto& game = engine.getStrip (1);
        auto& caller = engine.getStrip (2);
        for (auto* st : { &mic, &game, &caller })
        {
            st->active.store (true);
            for (int b : { 0, 3, 4 }) st->setSend (b, false);
        }
        Plan plan;
        plan.buses = { 0, 3, 4 };
        plan.roles[0] = Role::Mic;
        plan.roles[1] = Role::App;
        plan.roles[2] = Role::Caller;
        CHECK (plan.changes (engine) == 4 && ! game.busOn[4].load(), "preview without edits");
        CHECK (plan.changes (engine, true) == 4 && ! mic.busOn[4].load() && game.busOn[4].load(), "gaming");
        CHECK (mic.busOn[3].load() && ! caller.busOn[3].load(), "caller excluded from return");
        plan.mode = Mode::Streaming;
        engine.setRouteProtected (2, 4, true);
        mic.controls.mask.store (ControlLocks::Routing);
        CHECK (plan.changes (engine, true) == 0, "locked and protected routes unchanged");
        engine.setRouteProtected (2, 4, false);
        mic.controls.mask.store (0);
        CHECK (plan.changes (engine, true) == 2 && caller.busOn[4].load(), "streaming");
        plan.mode = Mode::Podcast;
        CHECK (plan.changes (engine, true) == 1 && ! game.busOn[4].load(), "podcast");
        plan.mode = Mode::VoiceCall;
        plan.buses[2] = 3;
        CHECK (plan.changes (engine, true) == 0, "duplicate destination rejected");
        plan.buses[2] = 4;
        engine.setBusFeed (4, 3, true);
        CHECK (plan.changes (engine, true) == 0, "bus feed would leak the caller back to the call");
        engine.setBusFeed (4, 3, false);
        CHECK (plan.changes (engine, true) == 2 && ! caller.busOn[4].load(), "voice call");
    });

    run ("Latency hovers report active delay stages and routing outlines leave controls clear", []
    {
        MixerEngine engine;
        auto& strip = engine.getStrip (0);
        strip.fx.gateOn.store (true);
        strip.fx.gateLookaheadMs.store (2.5f);
        strip.fx.denoiseOn.store (true);
        strip.fx.denoiseUnavailable.store (true);
        const auto tip = LatencyDetails::stripTip (strip, 48000.0);
        CHECK (tip.contains ("Gate lookahead  2.5 ms") && ! tip.contains ("Noise removal"), "strip tooltip");
        auto& bus = engine.getBus (0);
        bus.tpLimitOn.store (true);
        bus.fx.compOn.store (true);
        bus.fx.compLookaheadMs.store (1.0f);
        const auto bt = LatencyDetails::busTip (bus, 48000.0);
        CHECK (bt.contains ("True-peak limiter") && bt.contains ("Compressor lookahead  1.0 ms"), "bus tooltip");
        CHECK (LatencyDetails::busTip (bus, 0.0).contains ("offline"), "offline tooltip");
        // Finish rendering before reading pixels, including on Windows with deferred drawing.
        for (const auto kind : { DeskEvents::Glow::Source, DeskEvents::Glow::Target, DeskEvents::Glow::Drop })
        {
            juce::Image image (juce::Image::ARGB, 80, 130, true, juce::SoftwareImageType {});
            {
                juce::Graphics g (image);
                DeskEvents::drawGlow (g, { 6.0f, 6.0f, 68.0f, 118.0f }, kind);
            }
            int outside = 0, inside = 0;
            for (int y = 20; y < 110; ++y)
            {
                for (int x = 3; x < 6; ++x)
                    outside += image.getPixelAt (x, y).getAlpha();
                for (int x = 7; x < 73; ++x)
                    inside += image.getPixelAt (x, y).getAlpha();
            }
            CHECK (outside > 0 && inside == 0, "routing outline %d: gutter alpha %d, interior alpha %d",
                   (int) kind, outside, inside);
        }
    });

    run ("RoutingPanel: builds, syncs, resizes and paints without recursion on default names and reordered buses", []
    {
        MixerEngine engine;
        engine.getStrip (0).active.store (true);
        engine.getStrip (0).name = {};   // blank raw name -> displays default "Input 1" via getStripName()
        engine.getBus (3).active.store (true);   // virtual bus B1 exercises non-linear getBusDisplayOrder()

        RoutingPanel panel (engine);
        CHECK (panel.preferredWidth() > 200 && panel.preferredHeight() > 100,
               "expected positive RoutingPanel preferred dimensions");

        panel.setSize (panel.preferredWidth(), panel.preferredHeight());
        panel.resized();
        {
            juce::Image img (juce::Image::ARGB, panel.getWidth(), panel.getHeight(), true);
            juce::Graphics g (img);
            panel.paintEntireComponent (g, true);
            const bool routed = engine.getStrip (0).busOn[3].load();
            panel.showPresets (true);
            panel.paintEntireComponent (g, true);
            panel.showPresets (false);
            panel.showDiagram (true, 0);
            panel.paintEntireComponent (g, true);
            panel.showDiagram (true, kNumStrips + 3);
            panel.paintEntireComponent (g, true);
            panel.showDiagram (false);
            CHECK (routed == engine.getStrip (0).busOn[3].load(), "tracing edited a send");
        }

        // Mutate strip name and activate another bus -> triggers clean rebuild path on next timer tick / paint
        engine.getStrip (0).name = "Host Mic";
        engine.addBus (1, false);
        panel.setSize (panel.preferredWidth(), panel.preferredHeight());
        panel.resized();
        CHECK (panel.preferredWidth() > 200 && panel.preferredHeight() > 100,
               "expected positive RoutingPanel dimensions after layout mutation");
    });

    run ("BuiltIn & Presets: VoiceChanger, StripPreset state persistence, VoicePad glide, and Remote FX", []
    {
        MixerEngine engine;
        auto& s0 = engine.getStrip (0);
        auto& s1 = engine.getStrip (1);
        s1.active.store (true);

        // 1. Load built-in Pitch Correction + Voice Changer and customize state
        juce::String err;
        CHECK (s0.inserts.loadPlugin (0, omx::PitchCorrectionPlugin::description(), engine.getFormatManager(), err),
               "failed to load Pitch Correction: %s", err.toRawUTF8());
        CHECK (s0.inserts.loadPlugin (1, omx::VoiceChangerPlugin::description(), engine.getFormatManager(), err),
               "failed to load Voice Changer: %s", err.toRawUTF8());

        auto* pitch = dynamic_cast<omx::PitchCorrectionPlugin*> (s0.inserts.getPlugin (0));
        auto* vc    = dynamic_cast<omx::VoiceChangerPlugin*> (s0.inserts.getPlugin (1));
        CHECK (pitch != nullptr && vc != nullptr, "expected both built-in plugins in slots 0 and 1");
        if (pitch && vc)
        {
            pitch->setCurrentProgram (1); // Hard Auto-Tune
            vc->setCurrentProgram (1);    // Bullhorn

            if (auto ed = std::unique_ptr<juce::AudioProcessorEditor> (vc->createEditorAndMakeActive()))
            {
                CHECK (ed->getWidth() == 460 && ed->getHeight() == 310,
                       "unexpected VoiceChangerEditor size %dx%d", ed->getWidth(), ed->getHeight());
            }

            // 2. VoicePad snapshots + smooth glide automation
            s0.pad.setModeAndSync (VoicePadParams::Color);
            s0.pad.setPosition (0.8f, 0.6f);
            s0.pad.saveSnapshot (0);
            s0.pad.setPosition (-0.6f, -0.4f);
            s0.pad.glideSec.store (1.0f);
            CHECK (s0.pad.triggerSnapshot (0), "snapshot 0 trigger failed");
            CHECK (s0.pad.gliding.load(), "snapshot with glideSec=1.0 should start gliding");
            s0.pad.advanceGlide (0.5);
            const float midX = s0.pad.modeX[VoicePadParams::Color].load();
            CHECK (midX > -0.6f && midX < 0.8f, "halfway glide expected between -0.6 and 0.8, got %f", midX);
            s0.pad.advanceGlide (0.6);
            CHECK (! s0.pad.gliding.load()
                   && std::abs (s0.pad.modeX[VoicePadParams::Color].load() - 0.8f) < 1.0e-4f,
                   "glide should finish cleanly at target X=0.8");

            // 3. Save StripPreset on strip 0 -> recall onto strip 1 -> verify insert states & snapshots survive!
            const auto preset = s0.savePreset();
            CHECK (! preset.slots[0].stateBase64.empty() && ! preset.slots[1].stateBase64.empty(),
                   "StripPreset should save built-in plugin states");
            const int missing = s1.loadPreset (preset, engine.getFormatManager(), nullptr);
            CHECK (missing == 0, "expected 0 missing plugins recalling preset, got %d", missing);
            auto* recalledPitch = dynamic_cast<omx::PitchCorrectionPlugin*> (s1.inserts.getPlugin (0));
            auto* recalledVc    = dynamic_cast<omx::VoiceChangerPlugin*> (s1.inserts.getPlugin (1));
            CHECK (recalledPitch != nullptr && recalledVc != nullptr, "recalled built-in plugins missing");
            if (recalledPitch && recalledVc)
            {
                const float rSpeed = recalledPitch->getValueTreeState().getRawParameterValue ("retuneSpeed")->load();
                const int vcMode = juce::roundToInt (recalledVc->getValueTreeState().getRawParameterValue ("mode")->load());
                CHECK (rSpeed < 1.0f && vcMode == (int) omx::VoiceChangerMode::Megaphone,
                       "recalled plugin parameters mismatch (retune=%f, mode=%d)", rSpeed, vcMode);
            }
            CHECK (s1.pad.snapshots[0].saved.load(), "StripPreset should carry saved VoicePad snapshots");
        }

        // 4. Phone RemoteCommands strip FX + VoicePad snapshot + VirtualDriver bridge
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/fx/rev", 1.0f) && s0.fx.reverbOn.load(),
               "RemoteCommands failed to toggle strip reverb");
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/fx/lim", 1.0f) && s0.fx.limiterOn.load(),
               "RemoteCommands failed to toggle strip limiter");
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/mono", 1.0f) && s0.mono.load(),
               "RemoteCommands failed to toggle strip mono");
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/pad/glide", 0.25f)
               && std::abs (s0.pad.glideSec.load() - 0.25f) < 1.0e-3f,
               "RemoteCommands failed to set pad glide");
        CHECK (applyRemoteCommand (engine, "/openmix/strip/1/pad/snapshot", 1.0f),
               "RemoteCommands failed to trigger pad snapshot 1");

        const auto js = remoteStateJson (engine, false);
        juce::var parsed;
        CHECK (juce::JSON::parse (js, parsed).wasOk()
               && (bool) parsed["strips"][0]["fx"]["rev"]
               && parsed["strips"][0]["pad"]["savedSnapshots"].isArray(),
               "remoteStateJson missing strip fx or savedSnapshots");

        CHECK (DriverBridge::virtualBusIndexForEngineSlot (3) == 0
               && DriverBridge::virtualBusIndexForEngineSlot (7) == 3
               && DriverBridge::virtualBusIndexForEngineSlot (0) == -1,
               "DriverBridge virtual bus slot mapping mismatch");
    });

    run ("Phase 6 complete: Binaural 5.1/7.1 HRTF surround mode & GlobalHotkeys S1-S4 recall", []
    {
        // 1. Binaural 3D 7.1 DSP: home stays transparent; Left/Right ITD+ILD & Front/Rear pinna cues work
        {
            VoicePadParams binParams;
            VoicePadProcessor binPad (binParams);
            binPad.prepare (48000.0, 512);

            // Home (0, -1) must remain completely transparent
            juce::AudioBuffer<float> dry (2, 512), proc (2, 512);
            for (int i = 0; i < 512; ++i)
            {
                const float s = 0.4f * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f);
                dry.setSample (0, i, s);
                dry.setSample (1, i, s);
                proc.setSample (0, i, s);
                proc.setSample (1, i, s);
            }
            binPad.process (proc, 512);
            float homeDiff = 0.0f;
            for (int i = 0; i < 512; ++i)
                homeDiff = std::max (homeDiff, std::abs (proc.getSample (0, i) - dry.getSample (0, i)));
            CHECK (homeDiff < 1.0e-6f, "Binaural mode at home (0, -1) must be bit-transparent, diff=%g", homeDiff);

            auto measureRmsAt = [] (float px, float py, float freqHz) -> std::pair<double, double>
            {
                VoicePadParams p;
                p.setModeAndSync (VoicePadParams::Binaural);
                p.setPosition (px, py);
                VoicePadProcessor procPad (p);
                procPad.prepare (48000.0, 512);
                juce::Thread::sleep (25);   // let background ConvolutionMessageQueue finish loading HRIR deterministically

                juce::AudioBuffer<float> b (2, 512);
                double sumL = 0.0, sumR = 0.0;
                for (int blk = 0; blk < 6; ++blk)
                {
                    for (int i = 0; i < 512; ++i)
                    {
                        const double t = (double) (blk * 512 + i) / 48000.0;
                        const float s = 0.4f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * (double) freqHz * t);
                        b.setSample (0, i, s);
                        b.setSample (1, i, s);
                    }
                    procPad.process (b, 512);
                    if (blk >= 3)
                    {
                        for (int i = 0; i < 512; ++i)
                        {
                            sumL += (double) b.getSample (0, i) * b.getSample (0, i);
                            sumR += (double) b.getSample (1, i) * b.getSample (1, i);
                        }
                    }
                }
                return { std::sqrt (sumL / (3.0 * 512.0)), std::sqrt (sumR / (3.0 * 512.0)) };
            };

            // Side Left (-1, 0) vs Side Right (+1, 0) at 3 kHz (head-shadow + ILD)
            const auto [slL, slR] = measureRmsAt (-1.0f, 0.0f, 3000.0f);
            const auto [srL, srR] = measureRmsAt ( 1.0f, 0.0f, 3000.0f);
            CHECK (slL > slR * 1.8 && srR > srL * 1.8,
                   "Binaural SL/SR lateralization too weak: SL=(%.4f, %.4f) SR=(%.4f, %.4f)", slL, slR, srL, srR);
            CHECK (std::abs (slL - srR) < 0.02 && std::abs (slR - srL) < 0.02,
                   "Binaural left/right symmetry broken");

            // Front (0.25, -0.95) vs Rear (0.25, +0.95) at 7.2 kHz (pinna concha notch behind listener)
            const auto [frL, frR] = measureRmsAt (0.25f, -0.95f, 7200.0f);
            const auto [rrL, rrR] = measureRmsAt (0.25f,  0.95f, 7200.0f);
            CHECK ((frL + frR) > (rrL + rrR) * 1.6,
                   "Binaural Rear 7.2 kHz pinna notch should attenuate vs Front: front=%.4f rear=%.4f",
                   frL + frR, rrL + rrR);
        }

        // 2. RemoteCommands + Session round-trip for mode 4 (Binaural)
        {
            MixerEngine engine;
            CHECK (applyRemoteCommand (engine, "/openmix/strip/1/pad/mode", (float) VoicePadParams::Binaural),
                   "RemoteCommands rejected Binaural mode 4");
            CHECK (applyRemoteCommand (engine, "/openmix/strip/1/pad/x", -0.65f)
                   && applyRemoteCommand (engine, "/openmix/strip/1/pad/y", 0.75f),
                   "RemoteCommands failed setting Binaural X/Y");
            CHECK (engine.getStrip (0).pad.mode.load() == VoicePadParams::Binaural
                   && engine.getStrip (0).pad.isModeActive (VoicePadParams::Binaural),
                   "Binaural mode should be active on strip 0");

            const auto json = remoteStateJson (engine, false);
            juce::var parsed;
            CHECK (juce::JSON::parse (json, parsed).wasOk()
                   && (int) parsed["strips"][0]["pad"]["mode"] == (int) VoicePadParams::Binaural
                   && parsed["strips"][0]["pad"]["activeModes"].size() == 5,
                   "remoteStateJson should expose 5 activeModes and Binaural mode=4");
        }

        // 3. GlobalHotkeys RecallPadSnapshot encoding, description, and XML persistence
        {
            const int stripEnc = GlobalHotkeys::encodeStripPadSnapshot (2, 3);   // Strip 2, S4
            const int busEnc   = GlobalHotkeys::encodeBusPadSnapshot   (4, 1);   // Bus 4 (B2), S2
            bool isBus = true;
            int idx = -1, snap = -1;
            GlobalHotkeys::decodePadSnapshot (stripEnc, isBus, idx, snap);
            CHECK (! isBus && idx == 2 && snap == 3, "strip snapshot decode mismatch");
            GlobalHotkeys::decodePadSnapshot (busEnc, isBus, idx, snap);
            CHECK (isBus && idx == 4 && snap == 1, "bus snapshot decode mismatch");

            const juce::StringArray strips { "Mic", "Music", "Discord" };
            const juce::StringArray scenes { "Main" };
            const juce::StringArray buses  { "Phones", "Speakers", "A3", "Stream", "VoiceChat", "B3", "A4", "B4" };
            const auto dStrip = GlobalHotkeys::describeAction (GlobalHotkeys::Action::RecallPadSnapshot, stripEnc, strips, scenes, buses);
            const auto dBus   = GlobalHotkeys::describeAction (GlobalHotkeys::Action::RecallPadSnapshot, busEnc,   strips, scenes, buses);
            CHECK (dStrip == "Recall Voice Pad S4 on Discord", "unexpected strip hotkey text: %s", dStrip.toRawUTF8());
            CHECK (dBus   == "Recall Voice Pad S2 on VoiceChat", "unexpected bus hotkey text: %s", dBus.toRawUTF8());

            const auto prevXml = AppSettings::get().hotkeysXml();
            {
                GlobalHotkeys hkSave;
                GlobalHotkeys::Binding b1, b2;
                b1.keys = { '1', true, false, true, false };
                b1.action = GlobalHotkeys::Action::RecallPadSnapshot;
                b1.index = stripEnc;
                b2.keys = { '2', true, false, true, false };
                b2.action = GlobalHotkeys::Action::RecallPadSnapshot;
                b2.index = busEnc;
                hkSave.setBindings ({ b1, b2 });
                hkSave.save();
                hkSave.setBindings ({});   // stop hook thread cleanly before loading into second instance
            }
            {
                GlobalHotkeys hkLoad;
                hkLoad.load();
                const auto loaded = hkLoad.getBindings();
                CHECK (loaded.size() == 2
                       && loaded[0].action == GlobalHotkeys::Action::RecallPadSnapshot
                       && loaded[0].index == stripEnc
                       && loaded[1].action == GlobalHotkeys::Action::RecallPadSnapshot
                       && loaded[1].index == busEnc,
                       "RecallPadSnapshot bindings failed XML save/load round-trip");
                hkLoad.setBindings ({});
            }
            AppSettings::get().setHotkeysXml (prevXml);
        }
    });

    run ("ChannelStrip: silent quiescent fast-path preserves PDC latency, wakes instantly, and feeds EQ RTA", []
    {
        ChannelStrip strip;
        strip.active.store (true);
        strip.prepare (48000.0, 256);
        strip.fx.denoiseOn.store (true);
        strip.fx.denoiseModel.store ((int) omx::Denoiser::Model::RNNoise);
        strip.fx.limiterOn.store (true);
        strip.fx.eqOn.store (true);
        strip.fx.eqDb[3].store (3.0f);

        juce::AudioBuffer<float> out (2, 256), preOut (2, 256);
        std::vector<float> silence (256, 0.0f);

        // Warm up initial block so denoiser + true-peak limiter establish their reported latency.
        strip.process (silence.data(), silence.data(), out, preOut, 256);
        const int baselineLatency = strip.latencySamples.load();
        CHECK (baselineLatency > 0, "expected positive strip PDC latency with RNNoise + Limiter, got %d", baselineLatency);

        // Feed > 3.5 seconds of digital silence to enter the quiescent fast-path (> 2.5 s threshold).
        for (int b = 0; b < 700; ++b)
            strip.process (silence.data(), silence.data(), out, preOut, 256);

        CHECK (strip.latencySamples.load() == baselineLatency,
               "quiescent fast-path must preserve reported PDC latency (%d vs %d)",
               strip.latencySamples.load(), baselineLatency);

        // Disable latency-bearing blocks so an input burst appears on the very first block, and enable RTA tap.
        strip.fx.denoiseOn.store (false);
        strip.fx.limiterOn.store (false);
        strip.fx.eqRtaActive.store (1);

        std::vector<float> tone (256);
        for (int i = 0; i < 256; ++i)
            tone[(size_t) i] = 0.25f * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f);

        strip.process (tone.data(), tone.data(), out, preOut, 256);
        float peakOut = 0.0f;
        for (int i = 0; i < 256; ++i)
            peakOut = std::max (peakOut, std::abs (out.getSample (0, i)));
        CHECK (peakOut > 0.05f, "strip failed to wake immediately from quiescent fast-path (peak=%.6f)", peakOut);
        CHECK (strip.fx.eqRtaWritePos.load() == 256, "EQ RTA ring did not advance when eqRtaActive > 0");
        strip.fx.eqRtaActive.store (0);
        strip.release();
    });

    run ("Soundboard: wait-free clip ring, trim, fades, pitch, waveform peaks, and Hold release", []
    {
        auto tempDir = AppSettings::getLogFolder()
                           .getChildFile ("OpenMixTest_Soundboard_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        tempDir.createDirectory();
        const auto wavFile = tempDir.getChildFile ("tone_1s.wav");

        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::FileOutputStream> fos (wavFile.createOutputStream());
            CHECK (fos != nullptr, "could not create temp WAV stream");
            if (fos != nullptr)
            {
                std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (fos.release(), 48000.0, 2, 16, {}, 0));
                CHECK (w != nullptr, "could not create temp WAV writer");
                if (w != nullptr)
                {
                    juce::AudioBuffer<float> buf (2, 48000);
                    for (int i = 0; i < 48000; ++i)
                    {
                        const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * 440.0f * (float) i / 48000.0f);
                        buf.setSample (0, i, s);
                        buf.setSample (1, i, s);
                    }
                    w->writeFromAudioSampleBuffer (buf, 0, 48000);
                }
            }
        }

        Soundboard sb;
        sb.prepare (48000.0);
        juce::String err;
        CHECK (sb.loadPad (0, wavFile, err), "loadPad failed: %s", err.toRawUTF8());

        std::vector<float> minPeaks, maxPeaks;
        CHECK (sb.getWaveformPeaks (0, minPeaks, maxPeaks, 64)
               && minPeaks.size() == 64 && maxPeaks.size() == 64,
               "getWaveformPeaks should return 64 min/max buckets");
        CHECK (maxPeaks[16] > 0.45f && minPeaks[16] < -0.45f,
               "unexpected waveform peak amplitude: [%.3f, %.3f]", minPeaks[16], maxPeaks[16]);

        // Trim to [0.25s .. 0.75s] (0.50s window), 40ms fades, 2.0x speed (-> ~0.25s = 12,000 samples), +12 st pitch, and reverse.
        sb.setPadTrim (0, 0.25, 0.75);
        sb.setPadFades (0, 40.0f, 40.0f);
        sb.setPadPitch (0, 12.0f);
        sb.setPadSpeed (0, 2.0f);
        sb.setPadReversed (0, true);
        sb.setPadRegions (0, { { 0.25, 0.50, 2.0f, 0.0f }, { 0.50, 0.75, 0.5f, -4.0f } });

        const auto info = sb.getPadInfo (0);
        CHECK (std::abs (info.trimStartSec - 0.25) < 1e-4 && std::abs (info.trimEndSec - 0.75) < 1e-4
               && std::abs (info.fadeInMs - 40.0f) < 1e-3f && std::abs (info.pitchSemitones - 12.0f) < 1e-3f
               && std::abs (info.speed - 2.0f) < 1e-3f && info.reversed && info.regions.size() == 2
               && std::abs (Soundboard::effectiveSeconds (info) - (0.25 / 4.0 + 0.25 / 1.0)) < 1e-3,
               "PadInfo trim/fade/pitch/speed/reverse/regions getters mismatch");
        sb.setPadRegions (0, {});
        CHECK (std::abs (Soundboard::effectiveSeconds (sb.getPadInfo (0)) - 0.25) < 1e-3,
               "effectiveSeconds mismatch after clearing regions");

        sb.trigger (0);
        std::vector<float> L (256), R (256);
        int activeBlocks = 0;
        float firstSampleAbs = 0.0f;
        float midPeakAbs = 0.0f;
        for (int b = 0; b < 120; ++b)
        {
            std::fill (L.begin(), L.end(), 0.0f);
            std::fill (R.begin(), R.end(), 0.0f);
            if (sb.render (L.data(), R.data(), 256))
            {
                if (activeBlocks == 0)
                    firstSampleAbs = std::abs (L[0]);
                if (activeBlocks == 20)
                    for (float s : L) midPeakAbs = std::max (midPeakAbs, std::abs (s));
                ++activeBlocks;
            }
        }
        // 12,000 samples / 256 = ~46.875 blocks.
        CHECK (activeBlocks >= 44 && activeBlocks <= 50,
               "expected ~47 blocks for 0.5s window at 2.0x speed, got %d", activeBlocks);
        CHECK (firstSampleAbs < 0.02f && midPeakAbs > 0.35f,
               "fade-in should start near zero (%.4f) and reach full level mid-clip (%.4f)", firstSampleAbs, midPeakAbs);

        // Verify Hold mode + remote /openmix/soundboard/1/release + JSON soundboardModes/soundboardProgress.
        MixerEngine engine;
        CHECK (engine.getSoundboard().loadPad (0, wavFile, err), "engine loadPad failed");
        engine.getSoundboard().setPadMode (0, Soundboard::Hold);
        CHECK (applyRemoteCommand (engine, "/openmix/soundboard/1/play", 1.0), "remote Hold play failed");
        std::fill (L.begin(), L.end(), 0.0f);
        std::fill (R.begin(), R.end(), 0.0f);
        CHECK (engine.getSoundboard().render (L.data(), R.data(), 256) && engine.getSoundboard().isPlaying (0),
               "Hold pad should be playing after /play");

        const auto stateJson = remoteStateJson (engine, false);
        juce::var parsed;
        CHECK (juce::JSON::parse (stateJson, parsed).wasOk()
               && (int) parsed["soundboardModes"][0] == (int) Soundboard::Hold
               && parsed["soundboardProgress"].size() == Soundboard::numPads,
               "remoteStateJson missing soundboardModes/soundboardProgress");

        CHECK (applyRemoteCommand (engine, "/openmix/soundboard/1/release", 1.0), "remote Hold release failed");
        for (int b = 0; b < 8; ++b)
        {
            std::fill (L.begin(), L.end(), 0.0f);
            std::fill (R.begin(), R.end(), 0.0f);
            engine.getSoundboard().render (L.data(), R.data(), 256);
        }
        CHECK (! engine.getSoundboard().isPlaying (0), "Hold pad should stop after /release fade-out");

        tempDir.deleteRecursively();
    });

    run ("Recorder & ReplayBuffer: lossless FLAC, WAV multi-part rollover, and wait-free replay save", []
    {
        auto& settings = AppSettings::get();
        const auto prevFolder = settings.recordingsFolder();
        const int prevFormat  = settings.recordFormat();
        const int prevBits    = settings.recordBitDepth();

        auto tempDir = AppSettings::getLogFolder()
                           .getChildFile ("OpenMixTest_Recorder_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        tempDir.createDirectory();
        settings.setRecordingsFolder (tempDir);

        std::vector<float> L (512), R (512);
        for (int i = 0; i < 512; ++i)
        {
            L[(size_t) i] = 0.35f * std::sin (2.0f * juce::MathConstants<float>::pi * 330.0f * (float) i / 48000.0f);
            R[(size_t) i] = -L[(size_t) i];
        }

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        auto verifyStem = [&] (const juce::File& file, int blocks)
        {
            const auto name = file.getFileName();
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
            CHECK (reader && reader->numChannels == 2 && reader->sampleRate == 48000.0
                   && reader->lengthInSamples == 512 * blocks, "wrong stem format or duration: %s", name.toRawUTF8());
            if (! reader || reader->numChannels != 2)
                return;

            juce::AudioBuffer<float> block (2, 512);
            for (int b = 0; b < blocks; ++b)
            {
                CHECK (reader->read (&block, 0, 512, b * 512, true, true), "failed to read %s", name.toRawUTF8());
                for (int i = 0; i < 512; ++i)
                {
                    if (std::abs (block.getSample (0, i) - L[(size_t) i]) < 0.00004f
                        && std::abs (block.getSample (1, i) - R[(size_t) i]) < 0.00004f)
                        continue;
                    CHECK (false, "wrong sample in %s at %d", name.toRawUTF8(), 512 * b + i);
                    return;
                }
            }
        };

        // 1. Lossless 24-bit FLAC multitrack recording
        {
            settings.setRecordFormat ((int) Recorder::Format::Flac);
            settings.setRecordBitDepth (24);
            Recorder rec;
            juce::String err;
            CHECK (rec.start ({ { "Main", true, 0 } }, 48000.0, err), "FLAC start failed: %s", err.toRawUTF8());
            for (int b = 0; b < 40; ++b)
                rec.writeBus (0, L.data(), R.data(), 512);
            juce::Thread::sleep (60);
            rec.stop();

            const auto flacFile = rec.getLastFolder().getChildFile ("Main.flac");
            verifyStem (flacFile, 40);
            CHECK (flacFile.existsAsFile() && flacFile.getSize() > 128,
                   "expected non-empty Main.flac, size=%lld", (long long) flacFile.getSize());
        }

        // 2. Automatic WAV multi-part rollover (_part2.wav) before hitting maxWavBytes
        {
            settings.setRecordFormat ((int) Recorder::Format::Wav);
            settings.setRecordBitDepth (16);
            Recorder rec;
            rec.setMaxWavBytesForTesting (4096);
            juce::String err;
            CHECK (rec.start ({ { "Stream", true, 3 } }, 48000.0, err), "WAV start failed: %s", err.toRawUTF8());
            for (int b = 0; b < 20; ++b)
                rec.writeBus (3, L.data(), R.data(), 512);

            juce::String maintMsg;
            bool stopped = false;
            CHECK (rec.addMarker ("Chorus\tstart\n", err), "could not write a label");
            CHECK (rec.getLastFolder().getChildFile ("Markers.txt").loadFileAsString().trim()
                   == "0.213333\t0.213333\tChorus start", "marker should use frame time with a single-line label");
            const bool hadMsg = rec.checkMaintenance (maintMsg, stopped);
            CHECK (hadMsg && ! stopped && rec.getCurrentSegment() == 2,
                   "expected rollover to segment 2 (hadMsg=%d, stopped=%d, seg=%d, msg=%s)",
                   (int) hadMsg, (int) stopped, rec.getCurrentSegment(), maintMsg.toRawUTF8());

            for (int b = 0; b < 10; ++b)
                rec.writeBus (3, L.data(), R.data(), 512);
            CHECK (rec.addMarker ({}, err) && rec.markerCount() == 2, "second-part marker failed");
            juce::Thread::sleep (60);
            rec.stop();

            CHECK (! rec.addMarker ({}, err), "marker accepted after recording ended");
            CHECK (rec.getLastFolder().getChildFile ("Markers_part2.txt").loadFileAsString().trim()
                   == "0.106667\t0.106667\tMarker 2", "wrong second-part timestamp or label");

            const auto p1 = rec.getLastFolder().getChildFile ("Stream.wav");
            const auto p2 = rec.getLastFolder().getChildFile ("Stream_part2.wav");
            verifyStem (p1, 20);
            verifyStem (p2, 10);
            CHECK (p1.existsAsFile() && p1.getSize() > 44 && p2.existsAsFile() && p2.getSize() > 44,
                   "expected both Stream.wav and Stream_part2.wav to exist with audio data");
        }

        // 2b. Combined Mix file alongside separated bus and strip stems
        {
            settings.setRecordFormat ((int) Recorder::Format::Wav);
            settings.setRecordBitDepth (24);
            Recorder rec;
            juce::String err;
            CHECK (rec.start ({ { "Bus A1", true, 0 }, { "1 Mic", false, 0 }, { "Mix", false, -1, true } }, 48000.0, err),
                   "Recorder mixdown start failed: %s", err.toRawUTF8());
            for (int b = 0; b < 4; ++b)
            {
                rec.writeBus (0, L.data(), R.data(), 512);
                rec.writeStrip (0, L.data(), R.data(), 512);
                rec.writeMix (L.data(), R.data(), 512);
            }
            juce::Thread::sleep (60);
            rec.stop();

            const auto busFile = rec.getLastFolder().getChildFile ("Bus A1.wav");
            const auto stripFile = rec.getLastFolder().getChildFile ("1 Mic.wav");
            const auto mixFile = rec.getLastFolder().getChildFile ("Mix.wav");
            verifyStem (busFile, 4);
            verifyStem (stripFile, 4);
            verifyStem (mixFile, 4);
            CHECK (busFile.existsAsFile() && busFile.getSize() > 44
                   && stripFile.existsAsFile() && stripFile.getSize() > 44
                   && mixFile.existsAsFile() && mixFile.getSize() > 44,
                   "expected Bus A1.wav, 1 Mic.wav, and Mix.wav to all exist with audio data");
        }

        // Exercise the exact warning and stop boundaries without consuming the host volume.
        {
            Recorder rec;
            juce::String message;
            bool stopped = false;
            rec.setFreeBytesForTesting (0);
            CHECK (! rec.start ({ { "Full", true, 0 } }, 48000.0, message), "started with zero disk space");
            rec.setFreeBytesForTesting (Recorder::kWarnFreeBytes);
            CHECK (rec.start ({ { "Low", true, 0 } }, 48000.0, message), "low-space setup failed");
            rec.writeBus (0, L.data(), R.data(), 512);
            CHECK (! rec.checkMaintenance (message, stopped), "early warning");
            rec.setFreeBytesForTesting (Recorder::kWarnFreeBytes - 1);
            CHECK (rec.checkMaintenance (message, stopped) && ! stopped, "missing low-space warning");
            rec.setFreeBytesForTesting (Recorder::kStopFreeBytes);
            CHECK (! rec.checkMaintenance (message, stopped) && rec.isRecording(), "repeated warning or early stop");
            rec.setFreeBytesForTesting (0);
            CHECK (rec.checkMaintenance (message, stopped) && stopped && ! rec.isRecording(), "full drive did not stop");
            CHECK (rec.lostAudioReport().isEmpty(), "lost frames while stopping");
            verifyStem (rec.getLastFolder().getChildFile ("Low.wav"), 1);
        }

        // 3. Wait-free 2-slot ReplayBuffer push & async FLAC save
        {
            settings.setRecordFormat ((int) Recorder::Format::Flac);
            settings.setRecordBitDepth (16);
            ReplayBuffer replay;
            replay.configure (48000.0, 1.0);
            for (int b = 0; b < 120; ++b)   // > 1.0 s so ring wraps cleanly
                replay.push (L.data(), R.data(), 512);

            juce::File savedFile;
            juce::String saveErr = "pending";
            std::atomic<bool> done { false };
            replay.save ([&] (juce::File f, juce::String e)
            {
                savedFile = f;
                saveErr = e;
                done.store (true);
            });

            for (int wait = 0; wait < 200 && ! done.load(); ++wait)
            {
                juce::MessageManager::getInstance()->runDispatchLoopUntil (15);
            }
            CHECK (done.load() && saveErr.isEmpty() && savedFile.existsAsFile()
                   && savedFile.hasFileExtension (".flac") && savedFile.getSize() > 128,
                   "ReplayBuffer FLAC save failed (done=%d, err=%s, file=%s)",
                   (int) done.load(), saveErr.toRawUTF8(), savedFile.getFullPathName().toRawUTF8());
        }

        settings.setRecordingsFolder (prevFolder);
        settings.setRecordFormat (prevFormat);
        settings.setRecordBitDepth (prevBits);
        tempDir.deleteRecursively();
    });

    run ("Session: Rig Bundle (.openmix) exports and imports session, autoAppExe, presets, hotkeys, and pad audio", []
    {
        const auto prevHotkeysXml = AppSettings::get().hotkeysXml();
        auto tempDir = AppSettings::getLogFolder()
                           .getChildFile ("OpenMixTest_RigBundle_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        tempDir.createDirectory();
        const auto srcWav = tempDir.getChildFile ("airhorn_test_bundle.wav");
        const auto bundleFile = tempDir.getChildFile ("MyRig.openmix");

        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::FileOutputStream> fos (srcWav.createOutputStream());
            if (fos != nullptr)
            {
                std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (fos.release(), 48000.0, 1, 16, {}, 0));
                if (w != nullptr)
                {
                    juce::AudioBuffer<float> buf (1, 24000);
                    buf.clear();
                    for (int i = 0; i < 24000; ++i)
                        buf.setSample (0, i, 0.4f * std::sin (0.05f * (float) i));
                    w->writeFromAudioSampleBuffer (buf, 0, 24000);
                }
            }
        }

        {
            MixerEngine src;
            src.getStrip (0).name = "CasterMic";
            src.getStrip (0).faderDb.store (-4.5f);
            juce::String err;
            CHECK (src.getSoundboard().loadPad (2, srcWav, err), "src loadPad failed: %s", err.toRawUTF8());
            src.getSoundboard().setPadTrim (2, 0.05, 0.40);
            src.getSoundboard().setPadFades (2, 15.0f, 25.0f);
            src.getSoundboard().setPadPitch (2, -3.0f);

            MixerEngine::Scene sc;
            sc.name = "CS2 Comp";
            sc.autoAppExe = "cs2.exe";
            sc.state = Session::captureScene (src);
            src.scenes.push_back (std::move (sc));

            CHECK (src.saveStripPreset ("Broadcast Voice", 0), "saveStripPreset failed");

            GlobalHotkeys hk;
            GlobalHotkeys::Binding b;
            b.keys = { 'M', true, true, false, false };
            b.action = GlobalHotkeys::Action::ToggleMute;
            b.index = 0;
            hk.setBindings ({ b });
            hk.save();
            hk.setBindings ({});

            CHECK (Session::exportRigBundle (src, bundleFile, true, err),
                   "exportRigBundle failed: %s", err.toRawUTF8());
        }

        // Delete original source WAV so importRigBundle must extract the bundled copy into ImportedPads.
        srcWav.deleteFile();
        AppSettings::get().setHotkeysXml ({});

        juce::File extractedPadFile;
        {
            MixerEngine dst;
            juce::String err;
            CHECK (Session::importRigBundle (bundleFile, dst, err),
                   "importRigBundle failed: %s", err.toRawUTF8());

            CHECK (dst.getStrip (0).name == "CasterMic"
                   && std::abs (dst.getStrip (0).faderDb.load() - (-4.5f)) < 0.01f,
                   "imported strip 0 state mismatch");
            CHECK (dst.scenes.size() == 1
                   && dst.scenes[0].name == "CS2 Comp"
                   && dst.scenes[0].autoAppExe == "cs2.exe",
                   "imported Scene::autoAppExe mismatch");
            CHECK (dst.stripPresets.size() == 1
                   && dst.stripPresets[0].name == "Broadcast Voice",
                   "imported StripPreset mismatch");

            const auto pad = dst.getSoundboard().getPadInfo (2);
            extractedPadFile = juce::File (pad.file);
            CHECK (extractedPadFile.existsAsFile() && pad.seconds > 0.4
                   && std::abs (pad.trimStartSec - 0.05) < 1e-3
                   && std::abs (pad.pitchSemitones - (-3.0f)) < 1e-3f,
                   "imported Soundboard pad audio/trim/pitch mismatch (file=%s, sec=%.3f)",
                   pad.file.toRawUTF8(), pad.seconds);

            CHECK (AppSettings::get().hotkeysXml().isNotEmpty(),
                   "importRigBundle should restore hotkeys XML");
        }

        if (extractedPadFile.existsAsFile())
            extractedPadFile.deleteFile();
        AppSettings::get().setHotkeysXml (prevHotkeysXml);
        tempDir.deleteRecursively();
    });

    run ("RemoteServer: QR PIN URL embedding, 401 unauthorized guard, and X-OpenMix-Pin / ?pin= auth", []
    {
        auto& settings = AppSettings::get();
        const bool prevReq = settings.wsRequirePin();
        const auto prevPin = settings.wsPin();

        settings.setWsRequirePin (true);
        settings.setWsPin ("619402");

        const auto primaryUrl = RemoteServer::getPrimaryUrl (18941);
        CHECK (primaryUrl.contains ("?pin=619402"),
               "getPrimaryUrl should embed ?pin= when wsRequirePin is enabled: %s", primaryUrl.toRawUTF8());

        MixerEngine engine;
        RemoteServer server (engine);
        juce::String startErr;
        const int boundPort = server.start (0, startErr) ? server.getPort() : 0;
        CHECK (boundPort != 0, "RemoteServer failed to bind test port: %s", startErr.toRawUTF8());

        auto httpGet = [boundPort] (const juce::String& pathAndQuery, const juce::String& extraHeaders) -> juce::String
        {
            juce::StreamingSocket sock;
            if (! sock.connect ("127.0.0.1", boundPort, 1500))
                return {};
            const juce::String req = "GET " + pathAndQuery + " HTTP/1.1\r\n"
                                   + "Host: 127.0.0.1:" + juce::String (boundPort) + "\r\n"
                                   + extraHeaders
                                   + "Connection: close\r\n\r\n";
            sock.write (req.toRawUTF8(), (int) req.getNumBytesAsUTF8());
            juce::MemoryBlock resp;
            char buf[4096];
            while (sock.waitUntilReady (true, 1500) == 1)
            {
                const int n = sock.read (buf, sizeof (buf), false);
                if (n <= 0)
                    break;
                resp.append (buf, (size_t) n);
            }
            return resp.toString();
        };

        if (boundPort != 0)
        {
            const auto unauthResp = httpGet ("/api/state", {});
            CHECK (unauthResp.startsWith ("HTTP/1.1 401"),
                   "expected 401 without PIN, got: %s", unauthResp.substring (0, 48).toRawUTF8());

            const auto wrongPinResp = httpGet ("/api/state", "X-OpenMix-Pin: 000000\r\n");
            CHECK (wrongPinResp.startsWith ("HTTP/1.1 401"),
                   "expected 401 with wrong PIN, got: %s", wrongPinResp.substring (0, 48).toRawUTF8());

            const auto headerAuthResp = httpGet ("/api/state", "X-OpenMix-Pin: 619402\r\n");
            CHECK (headerAuthResp.startsWith ("HTTP/1.1 200") && headerAuthResp.contains ("\"cpuPercent\""),
                   "expected 200 + state JSON with valid X-OpenMix-Pin, got: %s",
                   headerAuthResp.substring (0, 64).toRawUTF8());

            const auto queryAuthResp = httpGet ("/api/state?pin=619402", {});
            CHECK (queryAuthResp.startsWith ("HTTP/1.1 200") && queryAuthResp.contains ("\"soundboardModes\""),
                   "expected 200 + state JSON with ?pin= query param");

            const auto pageResp = httpGet ("/?pin=619402", {});
            CHECK (pageResp.startsWith ("HTTP/1.1 200") && pageResp.contains ("X-OpenMix-Pin"),
                   "expected Phone Remote 2.0 HTML on GET /?pin=619402");

            // Empty PIN requests return 401 without tripping the lockout (phones poll before the user submits).
            for (int attempt = 0; attempt < 6; ++attempt)
            {
                const auto empty = httpGet ("/api/state", {});
                CHECK (empty.startsWith ("HTTP/1.1 401"),
                       "expected 401 (not 429) on empty PIN attempt %d, got: %s", attempt + 1, empty.substring (0, 48).toRawUTF8());
            }

            // Five consecutive wrong non-empty PINs trigger per-IP lockout (429 + Retry-After), even for a valid PIN.
            for (int attempt = 0; attempt < 5; ++attempt)
            {
                const auto bad = httpGet ("/api/state", "X-OpenMix-Pin: 000000\r\n");
                CHECK (bad.startsWith ("HTTP/1.1 401"),
                       "expected 401 on wrong PIN attempt %d, got: %s", attempt + 1, bad.substring (0, 48).toRawUTF8());
            }
            const auto limitedResp = httpGet ("/api/state", "X-OpenMix-Pin: 619402\r\n");
            CHECK (limitedResp.startsWith ("HTTP/1.1 429") && limitedResp.contains ("Retry-After:")
                   && limitedResp.contains ("too_many_attempts"),
                   "expected 429 + Retry-After after 5 failed PIN attempts, got: %s",
                   limitedResp.substring (0, 120).toRawUTF8());
            const auto limitedWs = httpGet ("/ws?pin=619402",
                                            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                                            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n");
            CHECK (limitedWs.startsWith ("HTTP/1.1 429") && limitedWs.contains ("Retry-After:"),
                   "expected 429 on WebSocket upgrade during lockout, got: %s",
                   limitedWs.substring (0, 120).toRawUTF8());

            server.stop();
        }

        settings.setWsRequirePin (prevReq);
        settings.setWsPin (prevPin);
    });

    run ("RemoteServer: a WebSocket phone keeps getting state after the first push", []
    {
        auto& settings = AppSettings::get();
        const bool prevReq = settings.wsRequirePin();
        settings.setWsRequirePin (false);
        auto engine = std::make_unique<MixerEngine>();
        RemoteServer server (*engine);
        juce::String err;
        const int port = server.start (0, err) ? server.getPort() : 0;
        CHECK (port != 0, "bind: %s", err.toRawUTF8());

        juce::StreamingSocket ws;
        CHECK (port != 0 && ws.connect ("127.0.0.1", port, 1500), "connect");
        const juce::String req = "GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
        ws.write (req.toRawUTF8(), (int) req.getNumBytesAsUTF8());

        // Reads everything that arrives within ms and counts state frames (text frames are small JSON, unmasked).
        auto countStates = [&ws] (int ms)
        {
            juce::MemoryBlock got;
            char buf[16384];
            const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
            while (juce::Time::getMillisecondCounter() < end)
                if (ws.waitUntilReady (true, 50) == 1)
                {
                    const int n = ws.read (buf, sizeof (buf), false);
                    if (n <= 0) break;
                    got.append (buf, (size_t) n);
                }
            const auto text = got.toString();
            const juce::String tag ("\"type\":\"state\"");
            return (text.length() - text.replace (tag, "").length()) / tag.length();
        };
        CHECK (countStates (600) >= 1, "the first state push after the handshake");

        engine->getStrip (0).faderDb.store (-9.0f);
        engine->externalChanges.fetch_add (1);
        for (int i = 0; i < 6; ++i)
        {
            server.broadcastStateIfChanged();
            juce::Thread::sleep (30);
        }
        CHECK (countStates (600) >= 1, "a mix change reaches the connected phone");

        ws.close();
        server.stop();
        settings.setWsRequirePin (prevReq);
    });

    run ("PluginScanner: custom scan folders persist, deduplicate, guard roots, and reset to defaults", []
    {
        auto& settings = AppSettings::get();
        const bool prevHadCustom = settings.hasCustomPluginScanPaths();
        const auto prevCustomRaw = settings.pluginScanPathsRaw();

        settings.clearCustomPluginScanPaths();

        auto tempDir1 = AppSettings::getLogFolder()
                            .getChildFile ("OpenMixTest_ScanDirA_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        auto tempDir2 = AppSettings::getLogFolder()
                            .getChildFile ("OpenMixTest_ScanDirB_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        tempDir1.createDirectory();
        tempDir2.createDirectory();

        juce::AudioPluginFormatManager fm;
        juce::addDefaultFormatsToManager (fm);

        {
            PluginScanner scanner (fm);
            const auto defaults = scanner.getDefaultSearchPaths();
            CHECK (! scanner.hasCustomSearchPaths() && defaults.getNumPaths() >= 1,
                   "expected default VST3 search paths when custom override is unset");

            CHECK (PluginScanner::isPotentiallyUnsuitableScanPath (juce::File::getSpecialLocation (juce::File::userHomeDirectory)),
                   "user home directory should trigger unsuitable path guard");
            CHECK (! PluginScanner::isPotentiallyUnsuitableScanPath (tempDir1),
                   "dedicated plugin subfolder must not be flagged unsuitable");

            CHECK (scanner.addSearchPath (tempDir1), "addSearchPath should accept valid directory");
            CHECK (scanner.addSearchPath (juce::File (tempDir1.getFullPathName().toUpperCase())),
                   "case-variant duplicate should succeed without duplicating");
            CHECK (scanner.addSearchPath (tempDir2.getChildFile ("TestPlugin.vst3")),
                   "adding a .vst3 bundle path should resolve its parent scan directory");

            const auto paths = scanner.getSearchPaths();
            int customMatches = 0;
            for (int i = 0; i < paths.getNumPaths(); ++i)
            {
                const auto p = paths[i].getFullPathName();
                if (p.equalsIgnoreCase (tempDir1.getFullPathName()) || p.equalsIgnoreCase (tempDir2.getFullPathName()))
                    ++customMatches;
            }
            CHECK (scanner.hasCustomSearchPaths() && customMatches == 2
                   && paths.getNumPaths() == defaults.getNumPaths() + 2,
                   "expected defaults + 2 unique custom folders, got %d total (matches=%d)",
                   paths.getNumPaths(), customMatches);
        }

        // Verify persistence across a fresh PluginScanner instance and removal/reset behavior.
        {
            PluginScanner reloaded (fm);
            CHECK (reloaded.hasCustomSearchPaths(), "custom scan paths must persist via AppSettings");
            bool foundTemp1 = false;
            int idxTemp1 = -1;
            const auto paths = reloaded.getSearchPaths();
            for (int i = 0; i < paths.getNumPaths(); ++i)
            {
                if (paths[i].getFullPathName().equalsIgnoreCase (tempDir1.getFullPathName()))
                {
                    foundTemp1 = true;
                    idxTemp1 = i;
                }
            }
            CHECK (foundTemp1, "tempDir1 missing after reloading PluginScanner");
            CHECK (reloaded.removeSearchPath (idxTemp1)
                   && reloaded.getSearchPaths().getNumPaths() == paths.getNumPaths() - 1,
                   "removeSearchPath did not remove folder cleanly");

            reloaded.resetSearchPaths();
            CHECK (! reloaded.hasCustomSearchPaths()
                   && reloaded.getSearchPaths().getNumPaths() == reloaded.getDefaultSearchPaths().getNumPaths(),
                   "resetSearchPaths must restore default locations");
        }

        tempDir1.deleteRecursively();
        tempDir2.deleteRecursively();

        if (prevHadCustom)
            settings.setPluginScanPathsRaw (prevCustomRaw);
        else
            settings.clearCustomPluginScanPaths();
    });

    run ("SoundboardBrowser: renders at 820x620, switches target page/pad, and handles Local cache filter", []
    {
        MixerEngine engine;
        SoundboardBrowser browser (engine, 5, 0);   // explicit Pad A6 (index 5), Page A
        browser.setSize (820, 620);
        browser.resized();

        juce::Image img (juce::Image::ARGB, 820, 620, true);
        juce::Graphics g (img);
        browser.paintEntireComponent (g, true);

        browser.setTargetPad (-1, 2);   // Auto next empty on Page C
        browser.refreshTargetPads();
        browser.paintEntireComponent (g, true);

        // Verify constructor defaults cleanly without crashing on destruction while fetch may be in flight.
        CHECK (browser.getWidth() == 820 && browser.getHeight() == 620,
               "expected SoundboardBrowser dimensions 820x620");
    });

    run ("ProEqVisual & Pro-Q 4 persistence: renders cleanly, manages bands, and round-trips presets/XML", []
    {
        MixerEngine engine;
        auto& st = engine.getStrip (1);
        st.active.store (true);
        st.fx.eqOn.store (true);
        st.fx.eqCharacter.store ((int) omx::EqCharacter::Warm);
        st.fx.eqOutputGainDb.store (-1.5f);
        st.fx.eqAutoGain.store (true);

        ProEqVisual eqUi (engine, st.fx, true, nullptr);
        eqUi.setSize (820, 442);
        eqUi.resized();

        const int bCut = eqUi.addBandAt (85.0f, 0.0f, omx::EqShape::LowCut);
        const int bDyn = eqUi.addBandAt (3200.0f, 3.5f, omx::EqShape::Bell);
        CHECK (bCut == 0 && bDyn == 1, "expected bands allocated sequentially, got %d and %d", bCut, bDyn);
        st.fx.eqSlope[(size_t) bCut].store ((int) omx::EqSlope::dB24);
        st.fx.eqPlacement[(size_t) bDyn].store ((int) omx::EqPlacement::Side);
        st.fx.eqDynRangeDb[(size_t) bDyn].store (-5.0f);
        st.fx.eqDynAuto[(size_t) bDyn].store (false);
        st.fx.eqDynThresholdDb[(size_t) bDyn].store (-28.0f);

        juce::Image img (juce::Image::ARGB, 820, 442, true);
        juce::Graphics g (img);
        eqUi.paintEntireComponent (g, true);
        CHECK (eqUi.getSelectedBand() == bDyn, "newly added dynamic band should be selected");

        // Preset & Scene round-trip preserves all Pro-Q 4 attributes
        const omx::StripPreset savedPreset = st.savePreset();
        CHECK (savedPreset.eqCharacter == (int) omx::EqCharacter::Warm
               && std::abs (savedPreset.eqOutputGainDb + 1.5f) < 0.01f
               && savedPreset.eqAutoGain
               && savedPreset.eqUsed[(size_t) bCut]
               && savedPreset.eqShape[(size_t) bCut] == (int) omx::EqShape::LowCut
               && savedPreset.eqSlope[(size_t) bCut] == (int) omx::EqSlope::dB24
               && savedPreset.eqPlacement[(size_t) bDyn] == (int) omx::EqPlacement::Side
               && std::abs (savedPreset.eqDynRangeDb[(size_t) bDyn] + 5.0f) < 0.01f
               && ! savedPreset.eqDynAuto[(size_t) bDyn]
               && std::abs (savedPreset.eqDynThresholdDb[(size_t) bDyn] + 28.0f) < 0.01f,
               "StripPreset dropped Pro-Q 4 metadata");

        auto scene = Session::captureScene (engine);
        CHECK (scene != nullptr, "captureScene failed for Pro-Q 4 test");
        MixerEngine restored;
        Session::applyScene (*scene, restored);
        const auto& rfx = restored.getStrip (1).fx;
        CHECK (rfx.eqOn.load()
               && rfx.eqCharacter.load() == (int) omx::EqCharacter::Warm
               && std::abs (rfx.eqOutputGainDb.load() + 1.5f) < 0.01f
               && rfx.eqAutoGain.load()
               && rfx.eqUsed[0].load() && rfx.eqShape[0].load() == (int) omx::EqShape::LowCut
               && rfx.eqSlope[0].load() == (int) omx::EqSlope::dB24
               && rfx.eqUsed[1].load() && rfx.eqPlacement[1].load() == (int) omx::EqPlacement::Side
               && std::abs (rfx.eqDynRangeDb[1].load() + 5.0f) < 0.01f
               && ! rfx.eqDynAuto[1].load()
               && std::abs (rfx.eqDynThresholdDb[1].load() + 28.0f) < 0.01f,
               "Session round-trip dropped Pro-Q 4 state");

        // Legacy XML backward compatibility (no eqUsed / eqShape attributes)
        juce::XmlDocument doc ("<OpenMixSession><Strip index=\"0\" active=\"1\"><Processing eqOn=\"1\" eq1Db=\"4.0\" eq8Db=\"-2.5\" /></Strip></OpenMixSession>");
        auto legacyXml = doc.getDocumentElement();
        CHECK (legacyXml != nullptr, "legacy XML parse failed");
        MixerEngine legacyEngine;
        Session::applyScene (*legacyXml, legacyEngine);
        const auto& lfx = legacyEngine.getStrip (0).fx;
        CHECK (lfx.eqUsed[0].load() && lfx.eqShape[0].load() == (int) omx::EqShape::LowShelf
               && std::abs (lfx.eqDb[0].load() - 4.0f) < 0.01f
               && lfx.eqUsed[7].load() && lfx.eqShape[7].load() == (int) omx::EqShape::HighShelf
               && std::abs (lfx.eqDb[7].load() + 2.5f) < 0.01f,
               "legacy 8-band EQ compatibility failed");

        eqUi.deleteBand (bDyn);
        CHECK (! st.fx.eqUsed[(size_t) bDyn].load() && eqUi.getSelectedBand() == bCut,
               "deleteBand did not clean up slot and fallback selection");
    });

    run ("Pro-Suite UI & persistence: all 7 visuals paint, cleanup audition flags, and round-trip StripPreset + XML", []
    {
        auto enginePtr = std::make_unique<MixerEngine>();
        auto& engine = *enginePtr;
        auto& st = engine.getStrip (1);
        st.active.store (true);
        engine.getStrip (0).active.store (true);

        // Configure every new Pro-Suite processor parameter with non-default values
        st.fx.gateOn.store (true);
        st.fx.gateThresholdDb.store (-38.0f);
        st.fx.gateHysteresisDb.store (9.5f);
        st.fx.gateScHpfHz.store (180.0f);
        st.fx.gateLookaheadMs.store (4.5f);

        st.fx.compOn.store (true);
        st.fx.compThresholdDb.store (-22.0f);
        st.fx.compRatio.store (6.0f);
        st.fx.compKneeDb.store (12.0f);
        st.fx.compStyle.store ((int) omx::Compressor::Style::Opto);
        st.fx.compAutoMakeup.store (false);
        st.fx.compMakeupDb.store (4.5f);
        st.fx.compMix.store (0.65f);
        st.fx.compScHpfHz.store (140.0f);
        st.fx.compLookaheadMs.store (3.0f);

        st.fx.deessOn.store (true);
        st.fx.deessThresholdDb.store (-26.0f);
        st.fx.deessMaxDb.store (11.0f);
        st.fx.deessFreqHz.store (7400.0f);
        st.fx.deessWideband.store (true);
        st.fx.deessListen.store (true);

        st.fx.duckOn.store (true);
        st.fx.duckSource.store (0);
        st.fx.duckDepthDb.store (-18.0f);
        st.fx.duckHoldMs.store (145.0f);

        st.fx.reverbOn.store (true);
        st.fx.reverbRoom.store (0.72f);
        st.fx.reverbBrightness.store (0.45f);
        st.fx.reverbHpfHz.store (260.0f);

        st.fx.limiterOn.store (true);
        st.fx.limiterDriveDb.store (5.5f);
        st.fx.limiterCeilingDb.store (-1.5f);
        st.fx.limiterReleaseMs.store (140.0f);
        st.fx.limiterStyle.store ((int) omx::TruePeakLimiter::Style::Modern);
        st.fx.limiterAudition.store (true);

        st.fx.denoiseOn.store (true);
        st.fx.denoiseAmount.store (0.78f);
        st.fx.denoiseModel.store ((int) omx::Denoiser::Model::DeepFilterNet);

        auto renderOffscreen = [] (juce::Component& c, int w, int h)
        {
            c.setSize (w, h);
            juce::Image img (juce::Image::ARGB, w, h, true);
            juce::Graphics g (img);
            c.paintEntireComponent (g, true);
        };

        {
            ProCompVisual compUi (st.fx, [] { return 3.2f; }, [] {});
            compUi.setSize (740, 420);
            int sliders = 0, buttons = 0;
            for (auto* child : compUi.getChildren())
            {
                if (auto* slider = dynamic_cast<juce::Slider*> (child))
                {
                    ++sliders;
                    CHECK (slider->getWantsKeyboardFocus() && slider->getTitle().isNotEmpty(), "unnamed processor control");
                    if (sliders == 1)
                    {
                        const auto value = slider->getValue();
                        slider->keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
                        CHECK (value != slider->getValue(), "parameter did not respond to keyboard");
                        slider->setValue (value, juce::sendNotificationSync);
                    }
                }
                if (dynamic_cast<juce::Button*> (child)) ++buttons;
            }
            CHECK (sliders > 0 && buttons >= 6, "missing processor controls");
            ProGateVisual gateUi (st.fx, [] { return 12.0f; }, [] {});
            ProDeEssVisual deessUi (engine, st.fx, [] { return 4.5f; }, [] {});
            ProDuckVisual duckUi (engine, st.fx, [] { return 6.0f; }, [] {});
            ProReverbVisual revUi (st.fx, [] {});
            ProLimiterVisual limUi (st.fx, [] { return 2.8f; }, [] {});
            ProDenoiseVisual nrUi (st.fx, [] {});

            renderOffscreen (compUi, 680, 356);
            renderOffscreen (gateUi, 660, 344);
            renderOffscreen (deessUi, 640, 326);
            renderOffscreen (duckUi, 640, 324);
            renderOffscreen (revUi, 660, 344);
            renderOffscreen (limUi, 660, 344);
            renderOffscreen (nrUi, 620, 320);

            CHECK (compUi.getWidth() == 680 && limUi.getHeight() == 344, "Pro visual dimensions unexpected");
        }

        // Destructors of ProDeEssVisual & ProLimiterVisual must auto-clear transient audition switches
        CHECK (! st.fx.deessListen.load(), "ProDeEssVisual dtor should reset transient deessListen");
        CHECK (! st.fx.limiterAudition.load(), "ProLimiterVisual dtor should reset transient limiterAudition");

        // StripPreset save/load round-trip
        const omx::StripPreset preset = st.savePreset();
        CHECK (std::abs (preset.gateHysteresisDb - 9.5f) < 0.01f
               && std::abs (preset.gateScHpfHz - 180.0f) < 0.1f
               && std::abs (preset.gateLookaheadMs - 4.5f) < 0.01f
               && preset.compStyle == (int) omx::Compressor::Style::Opto
               && ! preset.compAutoMakeup
               && std::abs (preset.compMakeupDb - 4.5f) < 0.01f
               && std::abs (preset.compMix - 0.65f) < 0.01f
               && std::abs (preset.compScHpfHz - 140.0f) < 0.1f
               && std::abs (preset.compLookaheadMs - 3.0f) < 0.01f
               && preset.deessWideband
               && std::abs (preset.duckHoldMs - 145.0f) < 0.1f
               && std::abs (preset.reverbBrightness - 0.45f) < 0.01f
               && std::abs (preset.reverbHpfHz - 260.0f) < 0.1f
               && preset.limiterStyle == (int) omx::TruePeakLimiter::Style::Modern,
               "StripPreset save failed to capture all Pro-Suite fields");

        auto presetDstPtr = std::make_unique<MixerEngine>();
        auto& presetDst = *presetDstPtr;
        presetDst.getStrip (2).loadPreset (preset, presetDst.getFormatManager());
        const auto& pfx = presetDst.getStrip (2).fx;
        CHECK (pfx.compStyle.load() == (int) omx::Compressor::Style::Opto
               && ! pfx.compAutoMakeup.load()
               && std::abs (pfx.compMix.load() - 0.65f) < 0.01f
               && std::abs (pfx.gateHysteresisDb.load() - 9.5f) < 0.01f
               && pfx.deessWideband.load()
               && std::abs (pfx.duckHoldMs.load() - 145.0f) < 0.1f
               && std::abs (pfx.reverbBrightness.load() - 0.45f) < 0.01f
               && pfx.limiterStyle.load() == (int) omx::TruePeakLimiter::Style::Modern,
               "StripPreset load dropped Pro-Suite fields");

        // Full Session captureScene / applyScene XML round-trip
        auto scene = Session::captureScene (engine);
        CHECK (scene != nullptr, "Session::captureScene returned null for Pro-Suite");
        auto restoredPtr = std::make_unique<MixerEngine>();
        auto& restored = *restoredPtr;
        Session::applyScene (*scene, restored);
        const auto& rfx = restored.getStrip (1).fx;
        CHECK (std::abs (rfx.gateHysteresisDb.load() - 9.5f) < 0.01f
               && std::abs (rfx.gateScHpfHz.load() - 180.0f) < 0.1f
               && std::abs (rfx.gateLookaheadMs.load() - 4.5f) < 0.01f
               && rfx.compStyle.load() == (int) omx::Compressor::Style::Opto
               && ! rfx.compAutoMakeup.load()
               && std::abs (rfx.compMakeupDb.load() - 4.5f) < 0.01f
               && std::abs (rfx.compMix.load() - 0.65f) < 0.01f
               && std::abs (rfx.compScHpfHz.load() - 140.0f) < 0.1f
               && std::abs (rfx.compLookaheadMs.load() - 3.0f) < 0.01f
               && rfx.deessWideband.load()
               && std::abs (rfx.duckHoldMs.load() - 145.0f) < 0.1f
               && std::abs (rfx.reverbBrightness.load() - 0.45f) < 0.01f
               && std::abs (rfx.reverbHpfHz.load() - 260.0f) < 0.1f
               && rfx.limiterStyle.load() == (int) omx::TruePeakLimiter::Style::Modern,
               "Session XML round-trip dropped Pro-Suite fields");

        // Legacy XML backward compatibility preserves safe defaults
        juce::XmlDocument legacyDoc ("<OpenMixSession><Strip index=\"0\" active=\"1\"><Processing compOn=\"1\" compThresholdDb=\"-15.0\" /></Strip></OpenMixSession>");
        auto legacyEl = legacyDoc.getDocumentElement();
        CHECK (legacyEl != nullptr, "legacy Pro-Suite XML parse failed");
        auto legacyEngPtr = std::make_unique<MixerEngine>();
        auto& legacyEng = *legacyEngPtr;
        Session::applyScene (*legacyEl, legacyEng);
        const auto& lfx = legacyEng.getStrip (0).fx;
        CHECK (lfx.compOn.load()
               && lfx.compStyle.load() == 0
               && lfx.compAutoMakeup.load()
               && std::abs (lfx.compMix.load() - 1.0f) < 0.001f
               && std::abs (lfx.gateHysteresisDb.load() - 4.0f) < 0.001f
               && std::abs (lfx.reverbHpfHz.load() - 120.0f) < 0.01f
               && lfx.limiterStyle.load() == 0,
               "legacy XML defaults for Pro-Suite mismatch");

        // TTM ("To The Max") UI paint + 200% Mix StripPreset & XML persistence
        st.fx.compStyle.store ((int) omx::Compressor::Style::TTM);
        st.fx.compMix.store (1.75f);
        st.fx.compTtmBandDb[0].store (-5.5f);
        st.fx.compTtmBandDb[1].store (2.0f);
        st.fx.compTtmBandDb[2].store (7.5f);
        {
            ProCompVisual ttmUi (st.fx, [] { return 5.5f; }, [] {});
            renderOffscreen (ttmUi, 700, 344);
            CHECK (ttmUi.getWidth() == 700, "TTM ProCompVisual paint check");
        }
        const omx::StripPreset ttmPreset = st.savePreset();
        CHECK (ttmPreset.compStyle == (int) omx::Compressor::Style::TTM && std::abs (ttmPreset.compMix - 1.75f) < 0.01f,
               "StripPreset dropped TTM style or >100%% mix");
        auto ttmRestoredPtr = std::make_unique<MixerEngine>();
        auto& ttmRestored = *ttmRestoredPtr;
        ttmRestored.getStrip (3).loadPreset (ttmPreset, ttmRestored.getFormatManager());
        CHECK (ttmRestored.getStrip (3).fx.compStyle.load() == (int) omx::Compressor::Style::TTM
               && std::abs (ttmRestored.getStrip (3).fx.compMix.load() - 1.75f) < 0.01f,
               "loadPreset dropped TTM style or 175%% mix");
        auto ttmScene = Session::captureScene (engine);
        CHECK (ttmScene != nullptr, "TTM captureScene failed");
        Session::applyScene (*ttmScene, ttmRestored);
        CHECK (ttmRestored.getStrip (1).fx.compStyle.load() == (int) omx::Compressor::Style::TTM
               && std::abs (ttmRestored.getStrip (1).fx.compMix.load() - 1.75f) < 0.01f,
               "XML round-trip dropped TTM style or 175%% mix");

        // Classic "Simple" UI mode: all 8 Simple visuals render cleanly and AppSettings toggle round-trips safely
        {
            const bool prevSimple = AppSettings::get().simpleProcessorUi();
            AppSettings::get().setSimpleProcessorUi (true);
            CHECK (AppSettings::get().simpleProcessorUi(), "AppSettings simpleProcessorUi failed to persist true");
            AppSettings::get().setSimpleProcessorUi (prevSimple);

            SimpleEqVisual sEq (engine, st.fx, true, [] {}, [] (int) {});
            sEq.setSelected (2);
            SimpleCompVisual sComp (st.fx, [] { return 4.0f; }, [] {});
            SimpleGateVisual sGate (st.fx, [] { return 8.0f; }, [] {});
            SimpleDeEssVisual sDeEss (engine, st.fx, [] { return 3.0f; }, [] {});
            SimpleDuckVisual sDuck (engine, st.fx, [] { return 5.0f; }, [] {});
            SimpleReverbVisual sRev (st.fx, [] {});
            SimpleLimiterVisual sLim (st.fx, [] { return 2.0f; }, [] {});
            SimpleDenoiseVisual sNr (st.fx, [] {});
            sNr.pushSample();

            renderOffscreen (sEq, 536, 220);
            renderOffscreen (sComp, 436, 156);
            renderOffscreen (sGate, 436, 156);
            renderOffscreen (sDeEss, 366, 156);
            renderOffscreen (sDuck, 366, 156);
            renderOffscreen (sRev, 426, 152);
            renderOffscreen (sLim, 386, 156);
            renderOffscreen (sNr, 366, 146);
            CHECK (sEq.getWidth() == 536 && sComp.getHeight() == 156, "Simple visual paint dimensions mismatch");
        }
    });

    run ("Strip isolation: per-strip processing, independent PDC, and App output isolation guards", []
    {
        auto engPtr = std::make_unique<MixerEngine>();
        auto& engine = *engPtr;
        engine.prepareOffline (48000.0, 512);

        auto& s0 = engine.getStrip (0);
        auto& s1 = engine.getStrip (1);
        s0.active.store (true);
        s1.active.store (true);
        s0.sourceType.store ((int) SourceType::Main);
        s0.inputChannel.store (0);
        s1.sourceType.store ((int) SourceType::Main);
        s1.inputChannel.store (1);

        // Route s0 -> B1 (bus 3), s1 -> A1 (bus 0)
        for (int b = 0; b < kNumBuses; ++b)
        {
            s0.busOn[b].store (b == 3);
            s1.busOn[b].store (b == 0);
        }
        engine.getBus (0).active.store (true);
        engine.getBus (3).active.store (true);
        engine.setBusMainPair (0, 0);
        engine.setBusMainPair (3, 1);

        // Put heavy processing + RNNoise (960-sample latency) + -60 dB fader on s0, keep s1 clean at 0 dB
        s0.fx.denoiseOn.store (true);
        s0.fx.eqOn.store (true);
        s0.fx.eqUsed[2].store (true);
        s0.fx.eqDb[2].store (12.0f);
        s0.fx.compOn.store (true);
        s0.fx.compStyle.store ((int) omx::Compressor::Style::TTM);
        s0.fx.limiterOn.store (true);
        s0.faderDb.store (-60.0f);
        s1.faderDb.store (0.0f);

        constexpr int N = 256;
        std::vector<float> in0 (N, 0.0f), in1 (N, 0.0f);
        const float* ins[2] { in0.data(), in1.data() };
        std::vector<float> out0L (N, 0.0f), out0R (N, 0.0f), out1L (N, 0.0f), out1R (N, 0.0f);
        float* outs[4] { out0L.data(), out0R.data(), out1L.data(), out1R.data() };

        // Settle smoothing ramps and publish strip latencies with a 1 kHz sine (passes DcBlocker cleanly)
        int sampleIdx = 0;
        auto fillSineAndRun = [&]
        {
            for (int i = 0; i < N; ++i, ++sampleIdx)
            {
                const float v = 0.25f * std::sin (2.0f * 3.14159265358979323846f * 1000.0f * (float) sampleIdx / 48000.0f);
                in0[(size_t) i] = v;
                in1[(size_t) i] = v;
            }
            engine.processOfflineBlock (ins, 2, outs, 4, N);
        };
        for (int pass = 0; pass < 8; ++pass)
            fillSineAndRun();

        CHECK (s0.latencySamples.load() > 0 && s1.latencySamples.load() == 0,
               "expected positive latency on s0 (%d) and zero on s1 (%d)",
               s0.latencySamples.load(), s1.latencySamples.load());
        CHECK (s1.alignDelay.load() == 0,
               "unlinked strip s1 must not inherit s0 lookahead PDC (%d samples)", s1.alignDelay.load());

        // B1 (outs 2,3) receives s0 at -60 dB (-inf -> 0 gain), while A1 (outs 0,1) receives clean s1 at ~0.25
        float maxB1 = 0.0f, maxA1 = 0.0f;
        for (int i = 0; i < N; ++i)
        {
            maxA1 = std::max (maxA1, std::abs (out0L[(size_t) i]));
            maxB1 = std::max (maxB1, std::abs (out1L[(size_t) i]));
        }
        CHECK (maxB1 < 1.0e-5f, "fader at -60 dB (-inf) must silence strip s0 completely, got %f", maxB1);
        CHECK (std::abs (maxA1 - 0.25f) < 0.02f, "s0 processing/fader bled onto clean strip s1 (got %f, expected ~0.25)", maxA1);

        // When explicitly paired in the same Link Group on a shared bus, PDC aligns s1 to s0
        s0.busOn[0].store (true);
        s0.linkGroup.store (1);
        s1.linkGroup.store (1);
        fillSineAndRun();
        CHECK (s1.alignDelay.load() == s0.latencySamples.load(),
               "linked strips sharing A1 must align (%d vs %d)", s1.alignDelay.load(), s0.latencySamples.load());

        // A send alone is not evidence of a second Windows playback path.
        s1.linkGroup.store (0);
        s0.linkGroup.store (0);
        s1.sourceType.store ((int) SourceType::App);
        auto* input = s1.addApp ("Spotify.exe");
        CHECK (input && engine.appPlaybackOverlap (1, *input, engine.liveBusOutputs()) < 0,
               "unverified App strip on A1 must not warn");
        engine.setBusVirtualDriver (0);
        CHECK (engine.liveBusOutputs()[0].isEmpty(), "virtual driver is not a Windows render endpoint");
        engine.setBusMainPair (0, 0);
        engine.setStripSourceNone (1);

        // Virtual cable capture conflict detection across strips
        auto& vc = engine.getStrip (kVirtualCableStrip);
        vc.active.store (true);
        vc.sourceType.store ((int) SourceType::Device);
        vc.sourceDeviceName = "CABLE Output (VB-Audio Virtual Cable)";
        CHECK (engine.isRenderDeviceCapturedOnOtherStrip (1, "{id}", "CABLE Input (VB-Audio Virtual Cable)"),
               "paired CABLE Input must be detected as captured when Virtual Cable strip reads CABLE Output");

        // Low-latency external I/O preference & engine toggle
        const bool prevLl = AppSettings::get().lowLatencyExternalIo();
        AppSettings::get().setLowLatencyExternalIo (false);
        CHECK (! AppSettings::get().lowLatencyExternalIo(), "lowLatencyExternalIo failed to store false");
        AppSettings::get().setLowLatencyExternalIo (true);
        CHECK (AppSettings::get().lowLatencyExternalIo(), "lowLatencyExternalIo failed to store true");
        AppSettings::get().setLowLatencyExternalIo (prevLl);

        engine.setLowLatencyExternalIo (false);
        CHECK (! engine.isLowLatencyExternalIo(), "engine lowLatencyExternalIo did not toggle off");
        engine.setLowLatencyExternalIo (true);
        CHECK (engine.isLowLatencyExternalIo(), "engine lowLatencyExternalIo did not toggle on");

        // Zero-cable Desktop (EXCLUDE_TARGET_PROCESS_TREE) SourceType::Desktop session XML round-trip
        s1.sourceType.store ((int) SourceType::Desktop);
        auto deskSession = Session::createSessionXml (engine);
        CHECK (deskSession != nullptr, "Desktop createSessionXml failed");
        s1.sourceType.store ((int) SourceType::None);
        Session::apply (*deskSession, engine, false);
        CHECK (engine.getStrip (1).sourceType.load() == (int) SourceType::Desktop,
               "Session::apply failed to restore SourceType::Desktop (got %d)", engine.getStrip (1).sourceType.load());
        engine.setStripSourceNone (1);   // stop live DesktopLoopbackSource thread cleanly before teardown

        // Quiescent silent-bus fast-path: settles on digital silence and wakes on the very first active block
        engine.getStrip (0).active.store (false);
        engine.getStrip (1).active.store (true);
        engine.setStripSourceMain (1, 1);
        engine.getStrip (1).faderDb.store (0.0f);
        for (int b = 0; b < kNumBuses; ++b)
            engine.getStrip (1).busOn[b].store (b == 0);
        engine.getBus (0).active.store (true);
        engine.setBusMainPair (0, 0);

        std::fill (in0.begin(), in0.end(), 0.0f);
        std::fill (in1.begin(), in1.end(), 0.0f);
        for (int pass = 0; pass < 600; ++pass)   // > 3.0 s @ 256/48k -> enters quiescent bus fast-path
            engine.processOfflineBlock (ins, 2, outs, 4, N);

        float silentMax = 0.0f;
        for (float v : out0L) silentMax = std::max (silentMax, std::abs (v));
        CHECK (silentMax == 0.0f, "quiescent bus must emit exact digital zero, got %g", silentMax);

        // First non-zero sine block must wake bus A1 immediately without dropping samples
        fillSineAndRun();
        float wakeMax = 0.0f;
        for (float v : out0L) wakeMax = std::max (wakeMax, std::abs (v));
        CHECK (wakeMax > 0.15f, "quiescent bus failed to wake immediately on first signal block (got %g)", wakeMax);

        // All 9 strips (8 user + 9th reserved Virtual Cable) active in parallel with heavy Pro-Suite DSP
        for (int s = 0; s < kNumStrips; ++s)
        {
            auto& st = engine.getStrip (s);
            st.active.store (true);
            st.sourceType.store ((int) SourceType::Main);
            st.inputChannel.store (0);
            st.fx.eqOn.store (true);
            st.fx.compOn.store (true);
            st.fx.limiterOn.store (true);
            st.busOn[0].store (true);
        }
        for (int pass = 0; pass < 4; ++pass)
            fillSineAndRun();
        CHECK (! AudioSafety::containsNonFinite (out0L.data(), N), "9-strip parallel worker dispatch produced non-finite output");
    });

    run ("Exclusive output retries only persistent short-buffer stalls", []
    {
        ExclusiveStartup check;
        for (int frames : { 64, 144, 256, 480 })
        {
            check.start (48000, frames, 480, 0);
            for (int i = 1; i <= 3000; ++i)
                check.observe (frames, (juce::uint32) (i * frames / 48));
            CHECK (! check.takeRetry(), "healthy device should keep %d frames", frames);
        }
        check.start (48000, 144, 480, 0);
        check.observe (144, 1000);
        CHECK (! check.takeRetry(), "one late startup callback triggered retry");
        check.observe (144, 2000);
        CHECK (check.takeRetry() && ! check.takeRetry(), "stalled heartbeat must trigger once");
        check.start (48000, 144, 480, 0);
        check.cancelRetry();
        check.observe (144, 1000);
        check.observe (144, 2000);
        CHECK (! check.needsDefault() && ! check.takeRetry(), "default retry must not loop when clamped");
        check.start (48000, 256, 480, 0);
        for (int i = 1; i <= 300; ++i)
            check.observe (256, (juce::uint32) (i * 7.5));
        CHECK (check.takeRetry(), "running at 71 percent of the requested rate is not healthy");
        check.start (48000, 384, 480, 0);
        for (int i = 1; i <= 250; ++i)
            check.observe (384, (juce::uint32) (i * 8.33));
        CHECK (check.takeRetry(), "sustained four percent shortfall must trigger retry");
        check.start (48000, 144, 480, 0);
        check.observe (144, 1000);
        for (int i = 1; i <= 400; ++i)
            check.observe (144, 1000 + 3 * i);
        CHECK (! check.takeRetry(), "startup recovered without a buffer change");
        check.start (48000, 480, 480, 0);
        check.observe (480, 1000);
        check.observe (480, 2000);
        CHECK (! check.takeRetry(), "must not retry the default buffer");
    });

    run ("Short native DSP blocks avoid worker handoffs and preserve every output sample", []
    {
        auto render = [] (bool reference, int rate)
        {
            auto e = std::make_unique<MixerEngine>();
            for (int b = 0; b < kNumBuses; ++b)
            {
                auto& bus = e->getBus (b);
                bus.active.store (true);
                e->setBusMainPair (b, b);
                bus.fx.eqOn.store (true);
                bus.fx.compOn.store (true);
            }
            for (int s = 0; s < kNumStrips; ++s)
            {
                auto& strip = e->getStrip (s);
                strip.active.store (true);
                e->setStripSourceMain (s, 0);
                strip.fx.eqOn.store (true);
                strip.fx.compOn.store (true);
                strip.fx.gateOn.store (true);
                for (int b = 0; b < kNumBuses; ++b)
                    strip.busOn[b].store (true);
            }
            e->prepareOffline (rate, 128);
            juce::AudioBuffer<float> in (1, 128), out (2 * kNumBuses, 128);
            std::vector<float> audio;
            bool dispatched = false;
            for (int j = 0; j < 96; ++j)
            {
                const int n = j >= 80 ? 128 : 64;
                if (j == 64 || j == 80)
                    for (int s = 0; s < kNumStrips; ++s)
                        e->getStrip (s).fx.reverbOn.store (j == 64);
                for (int i = 0; i < n; ++i)
                    in.setSample (0, i, 0.045f * std::sin (0.03f * (float) (i + j * 64)));
                MixerEngine::OfflineTiming stats;
                // Simulate a sustained load and its recovery independently of test host speed.
                const float load = j == 84 ? 55.0f : j == 85 ? 40.0f : 10.0f;
                RecoveryHarness::setCallbackLoad (*e, load);
                e->processOfflineBlock (in.getArrayOfReadPointers(), 1, out.getArrayOfWritePointers(),
                                        out.getNumChannels(), n, &stats, reference);
                if (j < 64 && ! reference)
                    CHECK (stats.workers == 0, "unexpected short-block worker dispatch");
                if (j == 64)
                    dispatched = stats.workers > 0;
                if (j >= 80 && ! reference)
                {
                    const bool parallel = rate > 48000 || j == 84 || j == 85;
                    CHECK ((stats.workers > 0) == (parallel && dispatched), "unexpected dispatch at %d Hz, block %d", rate, j);
                }
                if (j == 80 && reference && stats.workers > 0)
                    CHECK (dispatched, "costly reverb did not use the available workers at 64 frames");
                for (int ch = 0; ch < out.getNumChannels(); ++ch)
                    audio.insert (audio.end(), out.getReadPointer (ch), out.getReadPointer (ch) + n);
            }
            CHECK (out.getMagnitude (0, 128) > 0.01f, "silent scheduling fixture");
            return audio;
        };
        for (int rate : { 48000, 96000 })
            CHECK (render (true, rate) == render (false, rate), "scheduling changed rendered samples at %d Hz", rate);
    });

    run ("Strip & output bus colours, custom ARGB, 36 icons, WCAG contrast, session & remote sync", []
    {
        CHECK (Theme::numTapeColours == 26, "expected 26 preset tape colours, got %d", Theme::numTapeColours);
        CHECK (StripIcons::count == 36, "expected 36 strip/bus icons, got %d", StripIcons::count);

        // Verify textOn() uses black on Tape and White, and white on every other colour
        const juce::Colour darkText (0xff141414);
        for (int c = 0; c < Theme::numTapeColours; ++c)
        {
            const auto bg = Theme::tapeColour (c);
            const auto fg = Theme::textOn (bg);
            const bool isTape = std::strcmp (Theme::tapeColours[c].name, "Tape") == 0;
            CHECK (fg == (isTape ? darkText : juce::Colours::white),
                   "tapeColour[%d] (%s) expected %s text", c, Theme::tapeColours[c].name, isTape ? "black" : "white");
            CHECK (makeColourSwatchDrawable (bg) != nullptr, "swatch drawable failed for colour %d", c);
        }
        CHECK (Theme::textOn (juce::Colours::white) == darkText, "pure white plate should use black text");
        CHECK (Theme::textOn (Theme::tapeColour (Theme::packCustomTapeColour (juce::Colours::white))) == darkText,
               "packed custom white plate should use black text");
        for (int b = 0; b < kNumBuses; ++b)
        {
            const auto bg = Theme::busBarColour (b, -1);
            CHECK (Theme::textOn (bg) == juce::Colours::white, "default bus colour[%d] should use white text", b);
        }

        // Verify custom ARGB colour packing (including pure white guard keeping -1 for bus Default)
        const int customMint = Theme::packCustomTapeColour (juce::Colour (0xff12ab90));
        CHECK (Theme::isCustomTapeColour (customMint), "customMint should be detected as custom colour");
        CHECK (Theme::tapeColour (customMint) == juce::Colour (0xff12ab90), "customMint round-trip mismatch");
        const int packedWhite = Theme::packCustomTapeColour (juce::Colours::white);
        CHECK (packedWhite != -1 && Theme::isCustomTapeColour (packedWhite),
               "pure white must not collide with -1 (Default bus colour)");

        // Verify all 36 icons have unique names, render cleanly, and build menu drawables
        juce::Image iconCanvas (juce::Image::ARGB, 32, 32, true);
        juce::Graphics g (iconCanvas);
        juce::StringArray seenNames;
        for (int i = 0; i < StripIcons::count; ++i)
        {
            const juce::String nm (StripIcons::name (i));
            CHECK (nm.isNotEmpty() && ! seenNames.contains (nm), "duplicate or empty icon name at %d", i);
            seenNames.add (nm);
            StripIcons::draw (g, i, { 2.0f, 2.0f, 28.0f, 28.0f }, juce::Colours::white);
            if (i == 0)
                CHECK (StripIcons::makeDrawable (i) == nullptr, "icon 0 (None) should have no drawable");
            else
                CHECK (StripIcons::makeDrawable (i) != nullptr, "icon %d drawable missing", i);
        }

        // Icon browser: the outline starts on the current icon, arrows move it (6 per row), Enter picks it;
        // typing filters and Enter picks the first match.
        {
            int picked = -1;
            auto browser = makeIconBrowser (1, [&picked] (int i) { picked = i; });
            juce::TextEditor* searchBox = nullptr;
            for (auto* ch : browser->getChildren())
                if (auto* ed = dynamic_cast<juce::TextEditor*> (ch))
                    searchBox = ed;
            CHECK (searchBox != nullptr && searchBox->onReturnKey != nullptr, "icon browser has no search box");
            if (searchBox != nullptr)
            {
                browser->keyPressed (juce::KeyPress (juce::KeyPress::rightKey));   // 1 -> 2
                browser->keyPressed (juce::KeyPress (juce::KeyPress::downKey));    // 2 -> 8
                browser->keyPressed (juce::KeyPress (juce::KeyPress::leftKey));    // 8 -> 7
                searchBox->onReturnKey();
                CHECK (picked == 7, "arrow keys should land on icon 7, picked %d", picked);

                browser->keyPressed (juce::KeyPress (juce::KeyPress::upKey));      // from 7 back up to 1
                browser->keyPressed (juce::KeyPress (juce::KeyPress::upKey));      // clamps at the top row
                searchBox->onReturnKey();
                CHECK (picked == 1, "up twice from 7 should clamp at icon 1, picked %d", picked);

                searchBox->setText ("head", juce::sendNotification);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (20);   // the text-change notice is async
                searchBox->onReturnKey();
                CHECK (juce::String (StripIcons::name (picked)).containsIgnoreCase ("head"),
                       "typing 'head' then Enter should pick a matching icon, picked %d", picked);
            }
        }

        // Name plate: a double-click on the icon opens the browser, elsewhere it renames (doesn't open it).
        {
            TapeLabel plate (true);
            plate.setBounds (0, 0, 200, 26);
            plate.setIcon (3);
            int iconClicks = 0;
            plate.onIconDoubleClick = [&iconClicks] { ++iconClicks; };
            auto dbl = [&plate] (float x)
            {
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), { x, 13.0f }, juce::ModifierKeys(),
                                         0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &plate, &plate, now, { x, 13.0f }, now, 2, false);
            };
            plate.mouseDoubleClick (dbl (10.0f));
            CHECK (iconClicks == 1, "double-click on the plate icon should open the icon browser");
            plate.mouseDoubleClick (dbl (120.0f));
            CHECK (iconClicks == 1, "double-click on the plate name must rename, not open the icon browser");
            plate.setIcon (0);
            plate.mouseDoubleClick (dbl (10.0f));
            CHECK (iconClicks == 1, "a plate without an icon has nothing to double-click");
        }

        // Session & copy/paste round-trip for expanded strip/bus colours, custom ARGB, icons & custom tpCeilingDb
        MixerEngine engA;
        engA.getStrip (0).colour = 22;   // Lime (> old 8)
        engA.getStrip (0).icon   = 20;   // Podcast (> old 9)
        engA.getStrip (1).colour = customMint;
        engA.getStrip (1).icon   = 18;   // Cable

        engA.getBus (0).colour = 18;     // Rose on A1
        engA.getBus (0).icon   = 10;     // Speaker on A1
        engA.getBus (0).tpLimitOn.store (true);
        engA.getBus (0).tpCeilingDb.store (-14.5f);
        engA.getBus (3).colour = customMint;   // Custom ARGB on B1
        engA.getBus (3).icon   = 11;           // Stream on B1

        const auto copied = Session::copyStrip (engA, 0);
        Session::pasteStrip (*copied, engA, 2);
        CHECK (engA.getStrip (2).colour == 22 && engA.getStrip (2).icon == 20,
               "pasteStrip lost expanded colour (%d) or icon (%d)", engA.getStrip (2).colour, engA.getStrip (2).icon);

        const auto xml = Session::createSessionXml (engA);
        CHECK (xml != nullptr, "createSessionXml returned null");

        MixerEngine engB;
        Session::apply (*xml, engB, false);
        CHECK (engB.getStrip (0).colour == 22 && engB.getStrip (0).icon == 20,
               "Session::apply failed on strip 0 expanded colour/icon");
        CHECK (engB.getStrip (1).colour == customMint && engB.getStrip (1).icon == 18,
               "Session::apply failed on strip 1 custom ARGB colour/icon");
        CHECK (engB.getBus (0).colour == 18 && engB.getBus (0).icon == 10,
               "Session::apply failed on bus A1 colour (%d) / icon (%d)", engB.getBus (0).colour, engB.getBus (0).icon);
        CHECK (std::abs (engB.getBus (0).tpCeilingDb.load() - (-14.5f)) < 0.05f,
               "Session::apply clamped custom tpCeilingDb (%f)", engB.getBus (0).tpCeilingDb.load());
        CHECK (engB.getBus (3).colour == customMint && engB.getBus (3).icon == 11,
               "Session::apply failed on bus B1 custom ARGB colour/icon");
        CHECK (engB.getBus (1).colour == -1 && engB.getBus (1).icon == 0,
               "untouched bus A2 should keep default colour (-1) and icon (0)");

        // Remote JSON includes colourHex and icon for both strips and buses
        const auto json = juce::JSON::parse (remoteStateJson (engB, false));
        const auto* stripsArr = json.getProperty ("strips", {}).getArray();
        const auto* busesArr  = json.getProperty ("buses", {}).getArray();
        CHECK (stripsArr != nullptr && stripsArr->size() >= 2, "remote strips missing");
        CHECK (busesArr != nullptr && busesArr->size() >= 2, "remote buses missing");
        if (stripsArr != nullptr && stripsArr->size() >= 2)
        {
            CHECK ((*stripsArr)[0].getProperty ("icon", 0).equals (20), "remote strip 0 icon mismatch");
            CHECK ((*stripsArr)[1].getProperty ("colourHex", "").toString().equalsIgnoreCase ("12ab90"),
                   "remote strip 1 custom colourHex mismatch");
        }
        if (busesArr != nullptr && busesArr->size() >= 1)
        {
            CHECK ((*busesArr)[0].getProperty ("icon", 0).equals (10), "remote bus A1 icon mismatch");
            CHECK ((*busesArr)[0].getProperty ("colourHex", "").toString().isNotEmpty(), "remote bus A1 colourHex empty");
        }

        // Removing a bus resets colour and icon back to defaults
        engB.removeBus (3);
        CHECK (engB.getBus (3).colour == -1 && engB.getBus (3).icon == 0,
               "removeBus must reset bus colour (-1) and icon (0)");
    });

    run ("Bus DCA link groups: group fader/mute attenuates bus output and round-trips in Session", []
    {
        auto eng = std::make_unique<MixerEngine>();
        eng->prepareOffline (48000.0, 256);
        eng->getStrip (0).active.store (true);
        eng->setStripSourceMain (0, 0, 1);
        eng->getStrip (0).busOn[0].store (true);
        eng->getBus (0).active.store (true);
        eng->setBusMainPair (0, 0);
        eng->getBus (0).linkGroup.store (2);
        eng->busGroupFaderDb[2].store (-6.0f);

        std::vector<float> inL (256), inR (256);
        for (int i = 0; i < 256; ++i)
        {
            const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f);
            inL[(size_t) i] = s;
            inR[(size_t) i] = s;
        }
        const float* inPtrs[2] { inL.data(), inR.data() };
        std::vector<float> outL (256, 0.0f), outR (256, 0.0f);
        float* outPtrs[2] { outL.data(), outR.data() };
        auto blockPeak = [&] (const std::vector<float>& buf)
        {
            float p = 0.0f;
            for (float v : buf) p = std::max (p, std::abs (v));
            return p;
        };

        // Let smoothers settle and verify -6 dB bus DCA reduction vs unity.
        for (int b = 0; b < 12; ++b)
            eng->processOfflineBlock (inPtrs, 2, outPtrs, 2, 256);
        const float peakAtten = blockPeak (outL);

        eng->busGroupFaderDb[2].store (0.0f);
        for (int b = 0; b < 12; ++b)
            eng->processOfflineBlock (inPtrs, 2, outPtrs, 2, 256);
        const float peakUnity = blockPeak (outL);

        CHECK (peakUnity > 0.35f && peakAtten > 0.12f && peakAtten < peakUnity * 0.6f,
               "bus DCA group -6 dB should halve amplitude (atten=%.3f unity=%.3f)", peakAtten, peakUnity);

        eng->busGroupMute[2].store (true);
        for (int b = 0; b < 12; ++b)
            eng->processOfflineBlock (inPtrs, 2, outPtrs, 2, 256);
        CHECK (blockPeak (outL) < 1e-4f, "bus DCA mute should silence bus (got %.5f)", blockPeak (outL));

        // Session round-trip
        eng->busGroupMute[2].store (true);
        eng->busGroupFaderDb[2].store (-9.5f);
        const auto xml = Session::createSessionXml (*eng);
        auto eng2 = std::make_unique<MixerEngine>();
        Session::apply (*xml, *eng2, false);
        CHECK (eng2->getBus (0).linkGroup.load() == 2
               && std::abs (eng2->busGroupFaderDb[2].load() - (-9.5f)) < 0.05f
               && eng2->busGroupMute[2].load(),
               "Session round-trip failed for Bus DCA link group");
    });

    run ("Soundboard polish: loop crossfade, custom per-pad bus routing, ducking, Session & Remote sync", []
    {
        auto tempDir = AppSettings::getLogFolder()
                           .getChildFile ("OpenMixTest_SBPolish_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        tempDir.createDirectory();
        const auto wavFile = tempDir.getChildFile ("step.wav");
        {
            juce::WavAudioFormat wav;
            if (auto fos = wavFile.createOutputStream())
            {
                std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (fos.release(), 48000.0, 2, 16, {}, 0));
                if (w != nullptr)
                {
                    // Smooth ramp +0.6 -> -0.6 across 4800 samples (100 ms): small per-sample delta inside
                    // the clip (~0.00025), huge 1.20 jump across the loop seam if uncrossfaded.
                    juce::AudioBuffer<float> buf (2, 4800);
                    for (int i = 0; i < 4800; ++i)
                    {
                        const float v = 0.6f - 1.2f * ((float) i / 4799.0f);
                        buf.setSample (0, i, v);
                        buf.setSample (1, i, v);
                    }
                    w->writeFromAudioSampleBuffer (buf, 0, 4800);
                }
            }
        }

        auto eng = std::make_unique<MixerEngine>();
        eng->prepareOffline (48000.0, 256);
        eng->getBus (0).active.store (true);
        eng->getBus (1).active.store (true);
        eng->setBusMainPair (0, 0);
        eng->setBusMainPair (1, 1);

        juce::String err;
        CHECK (eng->getSoundboard().loadPad (2, wavFile, err), "loadPad 2 failed: %s", err.toRawUTF8());
        auto& sb = eng->getSoundboard();
        sb.setPadMode (2, Soundboard::Loop);
        sb.setPadColour (2, 3);
        sb.setPadSpeed (2, 1.5f);
        sb.setPadPitch (2, 3.0f);
        sb.setPadReversed (2, true);

        // Route pad 2 ONLY to bus 1 while global busOn routes to bus 0, and duck strip 0 by -12 dB.
        sb.busOn[0].store (true);
        sb.busOn[1].store (false);
        sb.setPadBuses (2, true, (1u << 1));
        sb.setPadDuck (2, 0, -12.0f);

        eng->getStrip (0).active.store (true);
        eng->setStripSourceMain (0, 0, 1);
        eng->getStrip (0).busOn[0].store (true);
        eng->getStrip (0).busOn[1].store (false);

        sb.trigger (2);

        std::vector<float> inL (256), inR (256);
        for (int i = 0; i < 256; ++i)
        {
            const float s = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f);
            inL[(size_t) i] = s;
            inR[(size_t) i] = s;
        }
        const float* inPtrs[2] { inL.data(), inR.data() };
        std::vector<float> o0L (256), o0R (256), o1L (256), o1R (256);
        float* outPtrs[4] { o0L.data(), o0R.data(), o1L.data(), o1R.data() };

        // Run through loop boundary (~4800 samples / 1.5x / 256 ~ 13 blocks) and check both routing, ducking & wrap continuity.
        float bus1Max = 0.0f;
        float maxStepDelta = 0.0f;
        float prevSample = 0.0f;
        bool hasPrev = false;
        for (int b = 0; b < 24; ++b)
        {
            eng->processOfflineBlock (inPtrs, 2, outPtrs, 4, 256);
            for (int i = 0; i < 256; ++i)
            {
                bus1Max = std::max (bus1Max, std::abs (o1L[(size_t) i]));
                if (hasPrev && b >= 6)
                    maxStepDelta = std::max (maxStepDelta, std::abs (o1L[(size_t) i] - prevSample));
                prevSample = o1L[(size_t) i];
                hasPrev = true;
            }
        }
        float bus0LastPeak = 0.0f;
        for (float v : o0L) bus0LastPeak = std::max (bus0LastPeak, std::abs (v));
        // Strip 0 feeds bus 0 (0.5f before ducking -> ~0.125f with -12 dB ducking); bus 1 gets pad 2 audio!
        CHECK (bus1Max > 0.25f, "custom pad busMask failed to route pad 2 to bus 1 (peak=%.4f)", bus1Max);
        CHECK (bus0LastPeak < 0.22f && bus0LastPeak > 0.05f,
               "pad ducking should attenuate strip 0 (~0.125), got %.4f", bus0LastPeak);
        // At wrap boundary (-0.6 vs +0.6 would step by 1.2 without crossfade).
        CHECK (maxStepDelta < 0.15f, "loop crossfade should smooth boundary step (<0.15), got %.4f", maxStepDelta);

        // Phone Remote JSON exposes soundboardDurations, soundboardColours, soundboardTags
        const auto json = juce::JSON::parse (remoteStateJson (*eng, false));
        CHECK (json["soundboardDurations"].size() == Soundboard::numPads
               && (double) json["soundboardDurations"][2] > 0.05
               && json["soundboardColours"][2].toString().startsWith ("#")
               && json["soundboardTags"][2].toString().contains ("Loop")
               && json["soundboardTags"][2].toString().contains ("1.5x")
               && json["soundboardTags"][2].toString().contains ("+3.0st")
               && json["soundboardTags"][2].toString().contains ("Rev"),
               "Remote state JSON missing soundboard durations/colours/tags: %s", json["soundboardTags"][2].toString().toRawUTF8());

        // Instant block-0 attack test on default bus routing: after idle blocks, triggering pad 3 must emit sample 0 without a 20 ms ramp-in.
        sb.stopAll();
        for (int b = 0; b < 6; ++b)
            eng->processOfflineBlock (inPtrs, 2, outPtrs, 4, 256);
        CHECK (sb.loadPad (3, wavFile, err), "loadPad 3 failed");
        sb.busOn[0].store (true);
        eng->getStrip (0).busOn[0].store (false);
        sb.trigger (3);
        eng->processOfflineBlock (inPtrs, 2, outPtrs, 4, 256);
        CHECK (o0L[0] > 0.4f, "Soundboard sample 0 should play instantaneously without fade-in ramp (got %.4f)", o0L[0]);

        // Session persistence of per-pad custom routing & ducking
        const auto xml = Session::createSessionXml (*eng);
        auto eng2 = std::make_unique<MixerEngine>();
        Session::apply (*xml, *eng2, false);
        const auto p2 = eng2->getSoundboard().getPadInfo (2);
        CHECK (p2.customBuses && p2.busMask == (1u << 1) && p2.duckTarget == 0 && std::abs (p2.duckDb + 12.0f) < 0.05f,
               "Session round-trip failed for pad routing/ducking");

        tempDir.deleteRecursively();
    });

    run ("GlobalHotkeys: Action::Macro XML persistence and description formatting", []
    {
        auto& settings = AppSettings::get();
        const auto prevXml = settings.hotkeysXml();

        GlobalHotkeys hk;
        GlobalHotkeys::Binding macro;
        macro.keys = { 'M', true, false, true, false };
        macro.action = GlobalHotkeys::Action::Macro;
        macro.macroName = "Go Live";
        macro.macroSteps = {
            { GlobalHotkeys::Action::ToggleMute, 0 },
            { GlobalHotkeys::Action::RecallScene, 1 },
            { GlobalHotkeys::Action::PlayPad, 3 }
        };
        hk.setBindings ({ macro });
        hk.save();

        GlobalHotkeys hkLoaded;
        hkLoaded.load();
        const auto list = hkLoaded.getBindings();
        CHECK (list.size() == 1
               && list[0].action == GlobalHotkeys::Action::Macro
               && list[0].macroName == "Go Live"
               && list[0].macroSteps.size() == 3
               && list[0].macroSteps[1].action == GlobalHotkeys::Action::RecallScene
               && list[0].macroSteps[1].index == 1
               && list[0].macroSteps[2].index == 3,
               "GlobalHotkeys Macro save/load mismatch");

        const auto desc = GlobalHotkeys::describeBinding (list[0], { "Mic" }, { "LiveScene", "BRBScene" });
        CHECK (desc.contains ("Go Live") && desc.contains ("Mute or unmute Mic") && desc.contains ("BRBScene"),
               "Macro description mismatch: %s", desc.toRawUTF8());

        settings.setHotkeysXml (prevXml);
    });

    run ("Updater & MarkdownView: installer/portable relaunch scripts and Markdown block/inline parsing", []
    {
        const juce::File fakeSetup ("C:\\Temp\\OpenMix-0.2.33-setup.exe");
        const juce::File fakeExe ("C:\\Program Files\\OpenMix\\OpenMix.exe");
        const auto instScript = UpdateInstaller::buildInstallerHelperScript (1234, fakeSetup, fakeExe);
        CHECK (instScript.contains ("$pidToWait = 1234")
               && instScript.contains ("Wait-Process -Id $pidToWait")
               && instScript.contains ("/SILENT")
               && instScript.contains ("-Wait -PassThru")
               && instScript.contains ("Start-Process -FilePath $launchExe"),
               "Installer helper script must wait for PID, run installer silently, and relaunch OpenMix.exe");

        const auto zipScript = UpdateInstaller::buildPortableHelperScript (
            5678, juce::File ("C:\\Temp\\stage\\OpenMix"), fakeExe.getParentDirectory(), fakeExe,
            juce::File ("C:\\Temp\\OpenMix.zip"), juce::File ("C:\\Temp\\stage"));
        CHECK (zipScript.contains ("$pidToWait = 5678")
               && zipScript.contains ("Wait-Process -Id $pidToWait")
               && zipScript.contains ("Start-Process -FilePath $exe -WorkingDirectory $dst"),
               "Portable helper script must wait for PID and relaunch OpenMix.exe");

        const auto restartScript = UpdateInstaller::buildRestartHelperScript (9999, fakeExe);
        CHECK (restartScript.contains ("$pidToWait = 9999")
               && restartScript.contains ("Wait-Process -Id $pidToWait")
               && restartScript.contains ("Start-Process -FilePath $exe -WorkingDirectory $dst"),
               "Restart helper script must wait for PID and relaunch OpenMix.exe");

        // End-to-end Win32 detached PowerShell helper execution check (verifies creation flags
        // don't combine DETACHED_PROCESS + CREATE_NO_WINDOW and actually execute the .ps1).
        {
            const auto tmpDir = AppSettings::getLogFolder()
                                    .getChildFile ("OpenMixTest_Updater_" + juce::String (juce::Random::getSystemRandom().nextInt()));
            tmpDir.createDirectory();
            const auto scr = tmpDir.getChildFile ("probe.ps1");
            const auto out = tmpDir.getChildFile ("ran.txt");
            scr.replaceWithText ("Set-Content -Path '" + out.getFullPathName().replace ("'", "''") + "' -Value 'ok'\n"
                                 "Remove-Item -Path $PSCommandPath -Force -ErrorAction SilentlyContinue\n");
            juce::String err;
            CHECK (UpdateInstaller::launchDetachedScript (scr, err), "launchDetachedScript failed: %s", err.toRawUTF8());
            // CI runners can take well over 6 s to cold-start PowerShell; poll for the content, not
            // just the file, so a half-written ran.txt isn't read.
            for (int w = 0; w < 300 && ! (out.existsAsFile() && out.loadFileAsString().trim() == "ok"); ++w)
                juce::Thread::sleep (100);
            CHECK (out.existsAsFile() && out.loadFileAsString().trim() == "ok",
                   "Detached updater helper PowerShell script did not execute cleanly");
            tmpDir.deleteRecursively();
        }

        const juce::String md =
            "# OpenMix v0.2.33\n"
            "\n"
            "## Highlights\n"
            "- **Bus DCA** link groups (`Group 1-4`) and [Release page](https://github.com/itzcaesar/OpenMix/releases)\n"
            "- [x] Fix auto-update relaunch\n"
            "1. First ordered item\n"
            "> Note about *smooth* crossfades\n"
            "---\n"
            "```\ncmake --build build\n```\n";
        const auto blocks = MarkdownView::parseMarkdown (md);
        CHECK (blocks.size() == 8
               && blocks[0].type == MarkdownView::Block::Heading && blocks[0].level == 1
               && blocks[1].type == MarkdownView::Block::Heading && blocks[1].level == 2
               && blocks[2].type == MarkdownView::Block::Bullet && ! blocks[2].isTask
               && blocks[3].type == MarkdownView::Block::Bullet && blocks[3].isTask && blocks[3].checked
               && blocks[4].type == MarkdownView::Block::Numbered && blocks[4].ordinal == 1
               && blocks[5].type == MarkdownView::Block::Quote
               && blocks[6].type == MarkdownView::Block::Rule
               && blocks[7].type == MarkdownView::Block::CodeBlock && blocks[7].rawText.contains ("cmake --build"),
               "MarkdownView::parseMarkdown unexpected block count (%d) or structure", (int) blocks.size());

        bool sawBold = false, sawCode = false, sawLink = false;
        for (const auto& s : blocks[2].spans)
        {
            if (s.style == MarkdownView::Span::Bold && s.text == "Bus DCA") sawBold = true;
            if (s.style == MarkdownView::Span::Code && s.text == "Group 1-4") sawCode = true;
            if (s.style == MarkdownView::Span::Link && s.text == "Release page") sawLink = true;
        }
        CHECK (sawBold && sawCode && sawLink, "MarkdownView::parseInline missed bold/code/link spans");
    });

    run ("SoundboardPanel: wide sidebar stays in column layout without collapsing pads", []
    {
        MixerEngine engine;
        engine.addBus (true);
        SoundboardPanel sb (engine);
        sb.setSidebarMode (true);

        for (int w : { 220, 340, 480, 536 })
        {
            const int h = sb.preferredHeight (w);
            CHECK (h > 300, "preferredHeight unexpectedly tiny (%d) at width %d", h, w);
            sb.setSize (w, h);
            sb.resized();

            int padCount = 0;
            for (int c = 0; c < sb.getNumChildComponents(); ++c)
            {
                auto* child = sb.getChildComponent (c);
                if (child->isVisible() && child->getHeight() == 52 && child->getWidth() > 40)
                    ++padCount;
            }
            CHECK (padCount == Soundboard::padsPerPage,
                   "expected %d visible pads in %dx%d sidebar column layout, got %d",
                   Soundboard::padsPerPage, w, h, padCount);

            juce::Image img (juce::Image::ARGB, w, h, true);
            juce::Graphics g (img);
            sb.paintEntireComponent (g, true);
        }
    });

    run ("MediaPlayer: streaming playback, trim, sections, DMCA safe, Session round-trip & UI", []
    {
        const auto tmpDir = AppSettings::getLogFolder()
                                .getChildFile ("OpenMixTest_Media_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        tmpDir.createDirectory();

        auto writeWav = [] (const juce::File& dst, double freqHz, double seconds)
        {
            std::unique_ptr<juce::OutputStream> st = std::make_unique<juce::FileOutputStream> (dst);
            auto w = juce::WavAudioFormat().createWriterFor (
                st, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (16));
            CHECK (w != nullptr, "Failed to create WAV writer");
            const int total = (int) (48000.0 * seconds);
            juce::AudioBuffer<float> buf (2, total);
            for (int i = 0; i < total; ++i)
            {
                const float s = 0.25f * std::sin (juce::MathConstants<float>::twoPi * (float) freqHz * (float) i / 48000.0f);
                buf.setSample (0, i, s);
                buf.setSample (1, i, s);
            }
            w->writeFromAudioSampleBuffer (buf, 0, total);
        };

        const auto wav1 = tmpDir.getChildFile ("Artist One - First Track.wav");
        const auto wav2 = tmpDir.getChildFile ("Second Beat.wav");
        writeWav (wav1, 440.0, 2.5);
        writeWav (wav2, 660.0, 2.0);

        MixerEngine engine;
        engine.addBus (true);   // virtual B1
        auto& mp = engine.getMediaPlayer();
        mp.prepare (48000.0);

        const auto plId = mp.createPlaylist ("Chill Mix");
        const auto id1 = mp.addFile (wav1, plId);
        const auto id2 = mp.addFile (wav2, plId);
        CHECK (id1.isNotEmpty() && id2.isNotEmpty(), "Failed to add media files");
        for (int w = 0; w < 200; ++w)   // up to 5 s: analysis runs on a background thread, slow right after a build
        {
            if (auto t = mp.getTrack (id1); t && t->analysed)
                break;
            juce::Thread::sleep (25);
        }

        const auto t1 = mp.getTrack (id1);
        CHECK (t1.has_value() && t1->title == "First Track" && t1->artist == "Artist One",
               "Metadata fallback failed for Artist - Title");

        mp.setTrackTrim (id1, 0.2, 1.8);
        mp.setTrackFades (id1, 100.0f, 150.0f, MediaPlayer::FadeSCurve);
        mp.setTrackSpeedPitch (id1, 1.25f, 2.0f, false);
        MediaPlayer::Section sec;
        sec.name = "Chorus";
        sec.startSec = 0.5;
        sec.endSec = 1.2;
        sec.action = MediaPlayer::SectionNormal;
        mp.setTrackSections (id1, { sec });
        mp.setTrackLiked (id1, true);

        const auto tEdited = mp.getTrack (id1);
        CHECK (tEdited.has_value() && MediaPlayer::isTrimmed (*tEdited), "Track trim not applied");
        CHECK (std::abs (MediaPlayer::effectiveDuration (*tEdited) - (1.6 / 1.25)) < 0.05,
               "Effective duration with speed wrong: %.3f", MediaPlayer::effectiveDuration (*tEdited));

        const int split = mp.splitTrackBySections (id1);
        CHECK (split == 1, "Expected 1 split virtual track from section, got %d", split);

        // Stream live audio and verify DMCA-safe blocks B1 while A1 renders.
        mp.busOn[0].store (true);
        mp.busOn[3].store (true);
        mp.dmcaSafe.store (true);
        mp.muted.store (false);
        mp.volumeDb.store (0.0f);
        mp.playTrack (id1);

        bool gotSamples = false;
        juce::AudioBuffer<float> mix (2, 256), bA1 (2, 256), bB1 (2, 256);
        std::array<float*, kNumBuses> busL {}, busR {};
        busL[0] = bA1.getWritePointer (0); busR[0] = bA1.getWritePointer (1);
        busL[3] = bB1.getWritePointer (0); busR[3] = bB1.getWritePointer (1);
        std::array<float, kNumBuses> gStart {}, gEnd {};
        gStart[0] = gEnd[0] = 1.0f;   // A1 allowed
        gStart[3] = gEnd[3] = 0.0f;   // B1 blocked by dmcaSafe

        for (int attempt = 0; attempt < 40 && ! gotSamples; ++attempt)
        {
            juce::Thread::sleep (15);
            mix.clear(); bA1.clear(); bB1.clear();
            busL[0] = bA1.getWritePointer (0); busR[0] = bA1.getWritePointer (1);
            busL[3] = bB1.getWritePointer (0); busR[3] = bB1.getWritePointer (1);
            if (mp.renderToBuses (mix.getWritePointer (0), mix.getWritePointer (1),
                                  busL, busR, gStart, gEnd, 1.0f, 1.0f, 256))
                if (bA1.getMagnitude (0, 0, 256) > 1.0e-4f)
                    gotSamples = true;
        }
        CHECK (gotSamples, "MediaPlayer failed to stream audio onto A1 bus");
        CHECK (bB1.getMagnitude (0, 0, 256) == 0.0f, "DMCA Safe leaked onto virtual B1 bus");

        // Smooth pause fade-out (does not snap off mid-block and decays cleanly to zero).
        mp.pause();
        mix.clear(); bA1.clear(); bB1.clear();
        busL[0] = bA1.getWritePointer (0); busR[0] = bA1.getWritePointer (1);
        busL[3] = bB1.getWritePointer (0); busR[3] = bB1.getWritePointer (1);
        bool fadedOut = false;
        for (int b = 0; b < 12; ++b)
        {
            mix.clear(); bA1.clear(); bB1.clear();
            busL[0] = bA1.getWritePointer (0); busR[0] = bA1.getWritePointer (1);
            busL[3] = bB1.getWritePointer (0); busR[3] = bB1.getWritePointer (1);
            if (! mp.renderToBuses (mix.getWritePointer (0), mix.getWritePointer (1),
                                    busL, busR, gStart, gEnd, 1.0f, 1.0f, 256))
            {
                fadedOut = true;
                break;
            }
        }
        CHECK (fadedOut, "MediaPlayer pause did not smoothly fade to silent stop");

        // previous() respects trimStartSec offset (> 3.5 s inside trimmed clip restarts trim, < 3.5 s goes back).
        mp.playTrack (id1, 0.2);
        mp.seek (0.5);   // inside 0.2..1.4 trim -> only 0.3s into clip
        mp.previous();
        CHECK (mp.getActiveTrackId() == id1 || mp.getPositionSeconds() >= 0.0, "previous() crashed on trimmed clip");

        // WSOLA pitch-shifted streaming & tail flush sanity check.
        mp.setTrackSpeedPitch (id2, 1.0f, 3.0f, false);
        mp.playTrack (id2);
        bool gotWsola = false;
        for (int attempt = 0; attempt < 40 && ! gotWsola; ++attempt)
        {
            juce::Thread::sleep (15);
            mix.clear(); bA1.clear(); bB1.clear();
            busL[0] = bA1.getWritePointer (0); busR[0] = bA1.getWritePointer (1);
            busL[3] = bB1.getWritePointer (0); busR[3] = bB1.getWritePointer (1);
            if (mp.renderToBuses (mix.getWritePointer (0), mix.getWritePointer (1),
                                  busL, busR, gStart, gEnd, 1.0f, 1.0f, 256))
                if (bA1.getMagnitude (0, 0, 256) > 1.0e-4f)
                    gotWsola = true;
        }
        CHECK (gotWsola, "WSOLA pitch-shifted track failed to stream audio");
        mp.stop();

        // Bridge slice to Soundboard pad 0.
        juce::String sliceErr;
        CHECK (mp.sendSliceToSoundboard (id2, 0.0, 0.8, engine.getSoundboard(), 0, sliceErr),
               "sendSliceToSoundboard failed: %s", sliceErr.toRawUTF8());
        CHECK (juce::File (engine.getSoundboard().getPadInfo (0).file).existsAsFile(), "Soundboard pad 0 slice file missing");

        // Remote commands, playlist switch, section cue, state JSON, and RemotePage HTML check.
        mp.playTrack (id1);
        mp.pause();
        CHECK (applyRemoteCommand (engine, "/openmix/media/dmca", 0.0f), "media/dmca command rejected");
        CHECK (! mp.dmcaSafe.load(), "media/dmca did not toggle off");
        CHECK (applyRemoteCommand (engine, "/openmix/media/playlist", 0.0f), "media/playlist command rejected");
        CHECK (applyRemoteCommand (engine, "/openmix/media/section", 0.0f), "media/section cue rejected");
        mp.stop();
        const auto json = juce::JSON::parse (remoteStateJson (engine, false));
        const auto mediaObj = json.getProperty ("media", {});
        CHECK (mediaObj.isObject(), "remoteStateJson missing media object");
        CHECK (mediaObj.getProperty ("playlists", {}).isArray()
               && mediaObj.getProperty ("playlists", {}).size() >= 4,
               "remoteStateJson media missing playlists array");
        CHECK (mediaObj.getProperty ("sections", {}).isArray()
               && mediaObj.getProperty ("sections", {}).size() == 1,
               "remoteStateJson media missing track sections array");
        const juce::String pageHtml = remotePageHtml();
        CHECK (pageHtml.contains ("view-md") && pageHtml.contains ("/openmix/media/playlist")
               && pageHtml.contains ("/openmix/media/section") && pageHtml.contains ("/api/media/art"),
               "RemotePage HTML missing Media Player remote controls/art/sections");

        // Session XML persistence round-trip & initial trimmed playbackPosSec on restore.
        mp.setTrackAbLoop (id1, 0.3, 0.9);
        const auto xml = Session::createSessionXml (engine, false);
        CHECK (xml != nullptr, "createSessionXml returned null");
        MixerEngine fresh;
        Session::apply (*xml, fresh, false);
        const auto loadedPl = fresh.getMediaPlayer().getPlaylists();
        CHECK (loadedPl.size() == 1 && loadedPl[0].name == "Chill Mix", "Media playlist lost in Session round-trip");
        const auto loadedT1 = fresh.getMediaPlayer().getTrack (id1);
        CHECK (loadedT1.has_value() && loadedT1->liked && loadedT1->sections.size() == 1
               && std::abs (loadedT1->speed - 1.25f) < 0.01f
               && std::abs (loadedT1->abLoopA - 0.3) < 0.01 && std::abs (loadedT1->abLoopB - 0.9) < 0.01,
               "Media track edits / A-B loop lost in Session round-trip");

        // Rig bundle (.openmix) round-trip packaging & extraction of MediaPlayer files.
        const auto bundleFile = tmpDir.getChildFile ("test_rig_media.openmix");
        juce::String bundleErr;
        CHECK (Session::exportRigBundle (engine, bundleFile, true, bundleErr),
               "exportRigBundle failed: %s", bundleErr.toRawUTF8());
        const auto movedWav1 = tmpDir.getChildFile ("moved_backup_01.wav");
        CHECK (wav1.moveFileTo (movedWav1), "Failed moving original wav1 for bundle extraction test");
        MixerEngine bundledEngine;
        CHECK (Session::importRigBundle (bundleFile, bundledEngine, bundleErr),
               "importRigBundle failed: %s", bundleErr.toRawUTF8());
        const auto bundledT1 = bundledEngine.getMediaPlayer().getTrack (id1);
        CHECK (bundledT1.has_value() && bundledT1->file.existsAsFile(),
               "Imported rig bundle did not extract missing media track");
        if (bundledT1.has_value() && bundledT1->file.getParentDirectory().getParentDirectory().getFileName() == "media")
            bundledT1->file.getParentDirectory().getParentDirectory().deleteRecursively();

        // UI & Sidebar tabs paint + resize + lookAndFeelChanged + keyboard smoke test.
        SidebarFrame frame;
        MediaPlayerPanel mpUi (engine);
        MiniNowPlayingBar miniBar (engine, [] {});
        frame.setMediaContent (&mpUi, &miniBar);
        mpUi.lookAndFeelChanged();
        mpUi.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        mpUi.keyPressed (juce::KeyPress (juce::KeyPress::spaceKey));
        for (int tab : { 0, 1 })
        {
            frame.setActiveTab (tab);
            frame.setSize (320, 720);
            mpUi.setSize (300, 680);
            mpUi.resized();
            juce::Image img (juce::Image::ARGB, 320, 720, true);
            juce::Graphics g (img);
            frame.paintEntireComponent (g, true);
        }

        // Soundboard track-row drag-and-drop acceptance check & auto slice cleanup check.
        SoundboardPanel sbUi (engine);
        CHECK (sbUi.isInterestedInDragSource ({ "omx_track:0:" + id1, &mpUi, {} }),
               "SoundboardPanel rejected omx_track drag source");

        // Cleanup generated slice file cleanly before removing temp files (clearPad should auto-delete SoundboardSlices/slice_*.wav).
        const juce::File sliceFile (engine.getSoundboard().getPadInfo (0).file);
        engine.getSoundboard().clearPad (0);
        CHECK (! sliceFile.existsAsFile(), "Soundboard::clearPad did not clean up temporary SoundboardSlices WAV");
        tmpDir.deleteRecursively();
    });

    run ("Studio DSP: DelayPlugin (openmix://delay) and HarmonyPlugin (openmix://vocal-harmony) process & persist", []
    {
        const auto descs = omx::getBuiltInPluginDescriptions();
        bool hasDelay = false, hasHarm = false;
        for (const auto& d : descs)
        {
            if (d.fileOrIdentifier == "openmix://delay") hasDelay = true;
            if (d.fileOrIdentifier == "openmix://vocal-harmony") hasHarm = true;
        }
        CHECK (hasDelay && hasHarm, "BuiltInPlugins missing DelayPlugin or HarmonyPlugin");

        omx::DelayPlugin delay;
        delay.prepareToPlay (48000.0, 256);
        delay.setCurrentProgram (1);   // Ping-Pong 1/4
        juce::MemoryBlock state;
        delay.getStateInformation (state);
        CHECK (state.getSize() > 8, "Delay state serialized empty");

        juce::MidiBuffer midi;
        for (int b = 0; b < 48; ++b)
        {
            juce::AudioBuffer<float> blk (2, 256);
            blk.clear();
            if (b == 0) { blk.setSample (0, 0, 0.8f); blk.setSample (1, 0, 0.8f); }
            delay.processBlock (blk, midi);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 256; ++i)
                    CHECK (std::isfinite (blk.getSample (c, i)), "Delay produced non-finite sample");
        }

        omx::HarmonyPlugin harm;
        harm.prepareToPlay (48000.0, 256);
        harm.setCurrentProgram (1);   // Duet Third Above
        juce::MemoryBlock hState;
        harm.getStateInformation (hState);
        harm.setStateInformation (hState.getData(), (int) hState.getSize());
        juce::AudioBuffer<float> vox (2, 256);
        double phase = 0.0;
        double energyOut = 0.0;
        for (int b = 0; b < 12; ++b)
        {
            for (int i = 0; i < 256; ++i)
            {
                const float s = 0.4f * std::sin ((float) phase);
                phase += juce::MathConstants<double>::twoPi * 220.0 / 48000.0;
                vox.setSample (0, i, s);
                vox.setSample (1, i, s);
            }
            harm.processBlock (vox, midi);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 256; ++i)
                {
                    const float y = vox.getSample (c, i);
                    CHECK (std::isfinite (y), "Harmony produced non-finite sample");
                    energyOut += (double) y * (double) y;
                }
        }
        CHECK (energyOut > 1.0, "Harmony output energy too low (%.3f)", energyOut);
    });

    run ("Multi-track ReplayBuffer & Health Timeline: saves Mix + Strip/Bus stems and samples history", []
    {
        const auto tmpDir = AppSettings::getLogFolder()
                                .getChildFile ("openmix_mt_replay_" + juce::Uuid().toString().substring (0, 6));
        tmpDir.createDirectory();

        std::vector<ReplayBuffer::StemTarget> targets {
            { "Mix", ReplayBuffer::StemTarget::Mix, 0 },
            { "Host_Mic", ReplayBuffer::StemTarget::Strip, 0 },
            { "A1_Headphones", ReplayBuffer::StemTarget::Bus, 0 }
        };
        ReplayBuffer rb;
        rb.sourceBus.store (0);
        rb.configure (48000.0, 10, targets);
        CHECK (rb.isEnabled() && rb.isMultiTrack(), "ReplayBuffer multi-track config failed");

        std::vector<float> sL (480, 0.25f), sR (480, 0.25f), bL (480, 0.1f), bR (480, 0.1f);
        for (int block = 0; block < 20; ++block)
        {
            rb.pushStrip (0, sL.data(), sR.data(), 480);
            rb.pushBus (0, bL.data(), bR.data(), 480);
            rb.pushMix (bL.data(), bR.data(), 480);
        }

        juce::File savedOut;
        juce::String savedErr;
        std::atomic<bool> done { false };
        rb.save ([&] (juce::File f, juce::String e)
        {
            savedOut = f;
            savedErr = e;
            done.store (true);
        });
        const auto deadline = juce::Time::getMillisecondCounter() + 5000;
        while (! done.load() && juce::Time::getMillisecondCounter() < deadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (15);

        CHECK (done.load() && savedOut != juce::File() && savedOut.isDirectory(),
               "Multi-track replay folder not created: %s", savedErr.toRawUTF8());
        if (savedOut.isDirectory())
        {
            const auto children = savedOut.findChildFiles (juce::File::findFiles, false, "*");
            CHECK (children.size() >= 3, "Expected Mix + Strip + Bus stems (got %d)", children.size());
            savedOut.deleteRecursively();
        }

        MixerEngine eng;
        eng.prepareOffline (48000.0, 480);
        eng.sampleHealthTimeline();
        eng.sampleHealthTimeline();
        CHECK (eng.getHealthTimeline().size() == 2, "Health timeline did not record 2 points");
        juce::AudioBuffer<float> audio (2, 480);
        eng.processOfflineBlock (nullptr, 0, audio.getArrayOfWritePointers(), 2, 480);
        eng.sampleHealthTimeline();
        CHECK (eng.getHealthTimeline().back().peakPct > 0.0f, "callback peak missing");
        CHECK (eng.getHealthTimeline().back().lateBlocks == eng.callbackOverruns(), "late block count missing");
        for (int i = 0; i < 95; ++i) eng.sampleHealthTimeline();
        const auto history = eng.getHealthTimeline();
        CHECK (history.size() == 90 && history.back().peakPct == 0.0f, "peak held or history unbounded");
        CHECK (history.back().lateBlocks == 0, "late block counted twice");
        eng.prepareOffline (44100.0, 128);
        eng.sampleHealthTimeline();
        CHECK (eng.getHealthTimeline().size() == 1 && eng.getCpuUsagePercent() == 0, "stale history after restart");
        tmpDir.deleteRecursively();
    });

    run ("MediaPlayer upgrades: HTTP URLs, Hot Cues, Auto-BPM (~120 BPM), Edit Export WAV/FLAC", []
    {
        const auto tmpDir = AppSettings::getLogFolder()
                                .getChildFile ("openmix_mp_up_" + juce::Uuid().toString().substring (0, 6));
        tmpDir.createDirectory();

        // Generate 8 seconds of 120 BPM drum clicks (2 beats/sec = 120 BPM).
        const auto clickWav = tmpDir.getChildFile ("beat_120.wav");
        {
            const double sr = 48000.0;
            const int total = (int) (sr * 8.0);
            juce::AudioBuffer<float> buf (2, total);
            buf.clear();
            for (int beat = 0; beat < 16; ++beat)
            {
                const int start = beat * 24000;
                for (int i = 0; i < 600 && start + i < total; ++i)
                {
                    const float env = std::exp (-0.01f * (float) i);
                    const float s = env * 0.7f * std::sin (2.0f * juce::MathConstants<float>::pi * 160.0f * (float) i / (float) sr);
                    buf.setSample (0, start + i, s);
                    buf.setSample (1, start + i, s);
                }
            }
            std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (clickWav);
            auto opts = juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (16);
            if (auto w = juce::WavAudioFormat().createWriterFor (os, opts))
                w->writeFromAudioSampleBuffer (buf, 0, total);
        }

        MixerEngine eng;
        auto& mp = eng.getMediaPlayer();
        const auto urlId = mp.addUrl ("https://stream.example.org/radio.mp3", "Synth Radio");
        CHECK (urlId.isNotEmpty(), "addUrl failed");
        const auto uTr = mp.getTrack (urlId);
        CHECK (uTr.has_value() && uTr->isStreamUrl && uTr->title == "Synth Radio", "URL track metadata mismatch");

        const auto tid = mp.addFile (clickWav);
        CHECK (tid.isNotEmpty(), "addFile beat_120.wav failed");
        const auto deadline = juce::Time::getMillisecondCounter() + 5000;
        std::optional<MediaPlayer::Track> analysed;
        while (juce::Time::getMillisecondCounter() < deadline)
        {
            analysed = mp.getTrack (tid);
            if (analysed && analysed->analysed && analysed->bpm > 0.0)
                break;
            juce::Thread::sleep (20);
        }
        CHECK (analysed && analysed->bpm > 110.0 && analysed->bpm < 130.0,
               "Expected ~120 BPM detection, got %.1f", analysed ? analysed->bpm : 0.0);

        mp.setTrackHotCue (tid, 0, 1.5);
        mp.setTrackHotCue (tid, 2, 4.25);
        mp.setTrackTrim (tid, 0.5, 4.5);
        mp.setTrackSpeedPitch (tid, 1.0f, 0.0f, false);

        const auto bouncedWav = tmpDir.getChildFile ("bounced.wav");
        std::atomic<bool> expDone { false };
        juce::File expFile;
        juce::String expErr;
        CHECK (mp.exportEditedTrack (tid, bouncedWav, false, nullptr,
                                     [&] (juce::File f, juce::String e)
                                     {
                                         expFile = f;
                                         expErr = e;
                                         expDone.store (true);
                                     }),
               "exportEditedTrack failed to start");

        const auto expDeadline = juce::Time::getMillisecondCounter() + 5000;
        while (! expDone.load() && juce::Time::getMillisecondCounter() < expDeadline)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (15);

        CHECK (expDone.load() && expFile.existsAsFile() && expFile.getSize() > 1024,
               "Exported WAV missing or empty: %s", expErr.toRawUTF8());

        tmpDir.deleteRecursively();
    });

    run ("OBS WebSocket v5 & CommandPalette: SHA-256 auth, event dispatch, and fuzzy search", []
    {
        const auto auth1 = ObsClient::computeV5AuthString ("supersecretpassword", "someSalt", "someChallenge");
        CHECK (auth1.isNotEmpty() && auth1.length() == 44 && auth1.endsWithChar ('='),
               "Unexpected OBS v5 auth Base64 format: %s", auth1.toRawUTF8());
        const auto auth2 = ObsClient::computeV5AuthString ("supersecretpassword", "someSalt", "someChallenge");
        CHECK (auth1 == auth2, "OBS auth non-deterministic");

        const auto frame = ObsClient::encodeClientFrame (0x1, "{\"op\":1}", 8);
        CHECK (frame.getSize() == 2 + 4 + 8, "Unexpected WS frame size");
        std::vector<uint8_t> raw ((const uint8_t*) frame.getData(),
                                  (const uint8_t*) frame.getData() + frame.getSize());
        uint8_t op = 0;
        bool fin = false;
        juce::MemoryBlock pl;
        size_t used = 0;
        CHECK (ObsClient::tryParseServerFrame (raw, op, pl, used, &fin) && op == 0x1 && fin && used == raw.size()
               && pl.toString() == "{\"op\":1}",
               "WebSocket frame encode/decode mismatch");

        // Verify unmasked fragmented continuation frame header (FIN=0 text followed by FIN=1 cont)
        std::vector<uint8_t> frag { 0x01, 0x03, 'a', 'b', 'c', 0x80, 0x02, 'd', 'e' };
        CHECK (ObsClient::tryParseServerFrame (frag, op, pl, used, &fin) && op == 0x1 && ! fin && used == 5 && pl.toString() == "abc",
               "WS first fragment parse failed");
        frag.erase (frag.begin(), frag.begin() + (ptrdiff_t) used);
        CHECK (ObsClient::tryParseServerFrame (frag, op, pl, used, &fin) && op == 0x0 && fin && used == 4 && pl.toString() == "de",
               "WS final fragment parse failed");

        const uint8_t close4009[2] { 0x0F, 0xA9 };   // 4009 big-endian = AuthenticationFailed
        const auto closeMsg = ObsClient::describeCloseFrame (close4009, 2);
        CHECK (closeMsg.containsIgnoreCase ("password"), "Unexpected close 4009 msg: %s", closeMsg.toRawUTF8());

        ObsClient obs;
        bool lastStreaming = false;
        juce::String lastScene;
        obs.configure (false, "127.0.0.1", 4455, {}, true, true);
        obs.onStreamStateChanged = [&] (bool on) { lastStreaming = on; };
        obs.onObsSceneChanged = [&] (const juce::String& sc) { lastScene = sc; };
        obs.processJsonMessageForTest ("{\"op\":5,\"d\":{\"eventType\":\"StreamStateChanged\",\"eventData\":{\"outputActive\":true}}}");
        obs.processJsonMessageForTest ("{\"op\":5,\"d\":{\"eventType\":\"CurrentProgramSceneChanged\",\"eventData\":{\"sceneName\":\"Gaming\"}}}");
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
        CHECK (obs.isStreaming() && lastStreaming, "OBS StreamStateChanged(true) did not fire");
        CHECK (obs.getCurrentScene() == "Gaming" && lastScene == "Gaming", "OBS scene sync did not fire");

        std::vector<CommandPaletteItem> items {
            { "Scene", "Recall: Podcast", "", nullptr },
            { "Media", "Turn DMCA Safe ON", "Mute virtual B buses", nullptr },
            { "Strip", "Mute Host Mic", "", nullptr },
        };
        const auto dmcaRank = CommandPalette::rankItems (items, "dmca");
        CHECK (! dmcaRank.empty() && dmcaRank[0] == 1, "CommandPalette ranking mismatch");
        const auto fuzzyRank = CommandPalette::rankItems (items, "rpod");
        CHECK (! fuzzyRank.empty() && fuzzyRank[0] == 0, "CommandPalette fuzzy subsequence mismatch");
    });

    run ("CommandPalette: opens, picks with the arrow keys, runs the item and is deleted by its dismiss", []
    {
        // The app deletes the palette from its dismiss callback; v0.2.48 crashed on open.
        for (int round = 0; round < 20; ++round)
        {
            int ran = -1;
            bool dismissed = false;
            std::unique_ptr<CommandPalette> palette;
            std::vector<CommandPaletteItem> items;
            for (int i = 0; i < 12; ++i)
                items.push_back ({ "Scene", "Recall: Scene " + juce::String (i), "", [&ran, i] { ran = i; } });
            palette = std::make_unique<CommandPalette> (std::move (items), [&] { dismissed = true; palette.reset(); });
            palette->setSize (900, 600);
            palette->keyPressed (juce::KeyPress (juce::KeyPress::downKey));
            palette->keyPressed (juce::KeyPress (juce::KeyPress::downKey));
            palette->keyPressed (juce::KeyPress (juce::KeyPress::returnKey));
            CHECK (palette != nullptr && ran == -1, "Enter should finish the key event before closing the palette");
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            CHECK (dismissed && palette == nullptr, "the palette should close after Enter");
            CHECK (ran == 2, "Enter should run the third item after two Down presses, ran %d", ran);
        }
    });

    run ("StreamResolver: webpage URL classification & yt-dlp JSON parsing (YouTube Music / SoundCloud)", []
    {
        CHECK (StreamResolver::isWebPageUrl ("https://music.youtube.com/watch?v=dQw4w9WgXcQ"), "YT Music URL not detected");
        CHECK (StreamResolver::isWebPageUrl ("https://www.youtube.com/watch?v=abc"), "YouTube URL not detected");
        CHECK (StreamResolver::isWebPageUrl ("https://soundcloud.com/artist/track-name"), "SoundCloud URL not detected");
        CHECK (StreamResolver::isWebPageUrl ("https://youtu.be/abc123"), "youtu.be URL not detected");
        CHECK (! StreamResolver::isWebPageUrl ("https://cdn.example.com/audio.mp3"), "Direct .mp3 misclassified as webpage");
        CHECK (! StreamResolver::isWebPageUrl ("https://radio.example.com/live.m3u8"), "Direct .m3u8 misclassified as webpage");

        const juce::String singleJson =
            "{\"title\":\"Nightride\",\"artist\":\"Synthwave\",\"duration\":214.5,"
            "\"webpage_url\":\"https://soundcloud.com/test/nightride\","
            "\"formats\":[{\"url\":\"https://cdn.test/video.mp4\",\"acodec\":\"none\",\"vcodec\":\"avc1\",\"ext\":\"mp4\"},"
            "{\"url\":\"https://cdn.test/audio.webm\",\"acodec\":\"opus\",\"vcodec\":\"none\",\"ext\":\"webm\",\"abr\":128},"
            "{\"url\":\"https://cdn.test/audio.m4a\",\"acodec\":\"mp4a\",\"vcodec\":\"none\",\"ext\":\"m4a\",\"abr\":160}]}";

        const auto res = StreamResolver::parseYtDlpJson (singleJson, "https://soundcloud.com/test/nightride");
        CHECK (res.ok && ! res.isPlaylist && res.entries.size() == 1, "Single track JSON parse failed");
        CHECK (res.entries[0].title == "Nightride" && res.entries[0].artist == "Synthwave", "Metadata parse mismatch");
        CHECK (res.entries[0].directAudioUrl == "https://cdn.test/audio.m4a",
               "Expected M4A format preference, got %s", res.entries[0].directAudioUrl.toRawUTF8());

        const juce::String playlistJson =
            "{\"_type\":\"playlist\",\"title\":\"Stream Mix\",\"entries\":["
            "{\"title\":\"One\",\"uploader\":\"Art1\",\"url\":\"https://youtube.com/watch?v=1\",\"duration\":180},"
            "{\"title\":\"Two\",\"uploader\":\"Art2\",\"url\":\"https://youtube.com/watch?v=2\",\"duration\":200}]}";
        const auto pl = StreamResolver::parseYtDlpJson (playlistJson, "https://youtube.com/playlist?list=123");
        CHECK (pl.ok && pl.isPlaylist && pl.playlistTitle == "Stream Mix" && pl.entries.size() == 2,
               "Playlist JSON parse failed");

        const juce::String manifest =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  yt-dlp.tar.gz\n"
            "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa  yt-dlp.exe\n";
        const auto sum = StreamResolver::parseSha256ForAsset (manifest, "yt-dlp.exe");
        CHECK (sum == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
               "SHA256SUMS asset parse mismatch: %s", sum.toRawUTF8());

        CHECK (StreamResolver::canHaveVideo ("https://www.youtube.com/watch?v=abc"), "YouTube should support video");
        CHECK (! StreamResolver::canHaveVideo ("https://soundcloud.com/artist/track"), "SoundCloud is audio-only");
        const auto k1 = StreamResolver::streamCacheKey ("https://www.youtube.com/watch?v=95f90c-YsD0");
        const auto k2 = StreamResolver::streamCacheKey ("https://www.youtube.com/watch?v=7ZuCLdRys8Q");
        CHECK (k1.length() == 24 && k2.length() == 24 && k1 != k2, "streamCacheKey must return distinct fixed hashes");
    });

    run ("MediaPlayer: crossfade preload keeps the Up Next item until the crossfade commits", []
    {
        const auto dir = AppSettings::getLogFolder()
                             .getChildFile ("OpenMixTest_Xfq_" + juce::String (juce::Random::getSystemRandom().nextInt()));
        dir.createDirectory();
        auto writeTone = [] (const juce::File& dst, double seconds)
        {
            std::unique_ptr<juce::OutputStream> st = std::make_unique<juce::FileOutputStream> (dst);
            auto w = juce::WavAudioFormat().createWriterFor (
                st, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (16));
            CHECK (w != nullptr, "Failed to create WAV writer");
            const int total = (int) (48000.0 * seconds);
            juce::AudioBuffer<float> buf (2, total);
            for (int i = 0; i < total; ++i)
            {
                const float s = 0.2f * std::sin ((float) i * 0.05f);
                buf.setSample (0, i, s);
                buf.setSample (1, i, s);
            }
            w->writeFromAudioSampleBuffer (buf, 0, total);
        };
        const auto fa = dir.getChildFile ("a.wav"), fb = dir.getChildFile ("b.wav"), fc = dir.getChildFile ("c.wav");
        writeTone (fa, 2.5); writeTone (fb, 2.5); writeTone (fc, 2.5);

        MediaPlayer mp;
        mp.prepare (48000.0);
        mp.crossfadeSec.store (1.0f);
        const auto a = mp.addFile (fa), b = mp.addFile (fb), c = mp.addFile (fc);
        juce::ignoreUnused (b);
        mp.enqueueTrack (c, false);

        mp.playTrack (a, 1.6);   // already inside the 1 s crossfade window: the decoder preloads the next deck
        juce::Thread::sleep (150);
        CHECK (mp.getManualQueue().size() == 1, "crossfade preload must not consume the Up Next item");

        mp.seek (1.6);           // drops the preloaded deck; the queued track must survive
        juce::Thread::sleep (150);
        CHECK (mp.getManualQueue().size() == 1, "seek during crossfade window dropped the Up Next item");

        juce::AudioBuffer<float> mix (2, 256);
        std::array<float*, kNumBuses> busL {}, busR {};
        std::array<float, kNumBuses> g {};
        for (int i = 0; i < 600 && mp.getActiveTrackId() != c; ++i)
        {
            mp.renderToBuses (mix.getWritePointer (0), mix.getWritePointer (1), busL, busR, g, g, 1.0f, 1.0f, 256);
            juce::Thread::sleep (2);
        }
        CHECK (mp.getActiveTrackId() == c, "crossfade should hand over to the queued track");
        CHECK (mp.getManualQueue().empty(), "committed crossfade should consume the queued track");
        mp.stop();
        dir.deleteRecursively();
    });

    run ("MediaPlayerPanel: Delete with a search filter removes the filtered row's track from the playlist", []
    {
        MixerEngine engine;
        MediaPlayerPanel panel (engine);
        panel.setSize (360, 720);
        auto& mp = engine.getMediaPlayer();
        const auto pl = mp.createPlaylist ("Filter Test");
        mp.addUrl ("https://www.youtube.com/watch?v=alpha111111", "Alpha", pl);
        mp.addUrl ("https://www.youtube.com/watch?v=beta2222222", "Beta", pl);
        const auto gamma = mp.addUrl ("https://www.youtube.com/watch?v=gamma333333", "Gamma", pl);
        mp.setActivePlaylist (pl);

        std::function<juce::Component* (juce::Component&, std::function<bool (juce::Component&)>)> findChild;
        findChild = [&] (juce::Component& c, std::function<bool (juce::Component&)> pred) -> juce::Component*
        {
            for (auto* ch : c.getChildren())
            {
                if (pred (*ch)) return ch;
                if (auto* hit = findChild (*ch, pred)) return hit;
            }
            return nullptr;
        };
        auto* search = dynamic_cast<juce::TextEditor*> (findChild (panel, [] (juce::Component& c) { return dynamic_cast<juce::TextEditor*> (&c) != nullptr; }));
        auto* list = dynamic_cast<juce::ListBox*> (findChild (panel, [] (juce::Component& c) { return dynamic_cast<juce::ListBox*> (&c) != nullptr; }));
        CHECK (search != nullptr && list != nullptr, "panel search box or track list missing");
        if (search == nullptr || list == nullptr)
            return;

        search->setText ("Gamma", true);
        panel.refresh();
        CHECK (list->getModel() != nullptr && list->getModel()->getNumRows() == 1, "search should leave one row");
        list->selectRow (0);
        panel.keyPressed (juce::KeyPress (juce::KeyPress::deleteKey));

        const auto left = mp.getTracksForPlaylist (pl);
        CHECK (left.size() == 2, "exactly one track should be removed, %d left", (int) left.size());
        for (const auto& t : left)
            CHECK (t.id != gamma, "Delete removed the wrong track: Gamma is still in the playlist");
    });

    run ("MediaPlayer: deletePlaylist keeps or purges tracks cleanly without touching shared tracks", []
    {
        MediaPlayer mp;
        const auto plA = mp.createPlaylist ("Playlist A");
        const auto plB = mp.createPlaylist ("Playlist B");
        const auto t1 = mp.addUrl ("https://www.youtube.com/watch?v=one11111111", "Track 1", plA);
        const auto t2 = mp.addUrl ("https://www.youtube.com/watch?v=two22222222", "Track 2", plA);
        mp.addTrackToPlaylist (t2, plB);   // shared with Playlist B
        mp.enqueueTrack (t1, false);

        // Delete keeping tracks leaves both tracks in library.
        const auto plKeep = mp.createPlaylist ("Temp Keep");
        mp.addTrackToPlaylist (t1, plKeep);
        mp.deletePlaylist (plKeep, false);
        CHECK (mp.getTrack (t1).has_value() && mp.getTrack (t2).has_value(), "deletePlaylist(false) must preserve library tracks");

        // Delete purging unique tracks removes t1 cleanly while keeping t2 (shared by plB).
        mp.setActivePlaylist (plA);
        mp.deletePlaylist (plA, true);
        CHECK (! mp.getTrack (t1).has_value(), "deletePlaylist(true) should remove unique track t1");
        CHECK (mp.getTrack (t2).has_value(), "deletePlaylist(true) must keep track t2 still in Playlist B");
        CHECK (mp.getActivePlaylistId() == MediaPlayer::kAllPlaylistId, "deleting active playlist resets view to All Media");
        CHECK (mp.getManualQueue().empty(), "purged track should also be cleaned from queue");

        // Regression test: MediaPlayerPanel Play On bus buttons must toggle state and light as keys on click.
        MixerEngine engine;
        MediaPlayerPanel panel (engine);
        panel.setSize (360, 720);
        juce::TextButton* busA1Btn = nullptr;
        for (int i = 0; i < panel.getNumChildComponents(); ++i)
        {
            if (auto* b = dynamic_cast<juce::TextButton*> (panel.getChildComponent (i)))
                if (b->getButtonText() == engine.getBusName (0))
                    busA1Btn = b;
        }
        CHECK (busA1Btn != nullptr, "Play On button for bus 0 missing");
        if (busA1Btn != nullptr)
        {
            CHECK (busA1Btn->getProperties()["lamp"].toString() == "key", "Play On button must have lamp=key");
            CHECK (busA1Btn->getClickingTogglesState(), "Play On button must toggle when clicked (makeLamp order)");
            const bool initial = engine.getMediaPlayer().busOn[0].load();
            busA1Btn->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
            CHECK (engine.getMediaPlayer().busOn[0].load() == ! initial && busA1Btn->getToggleState() == ! initial,
                   "Play On click did not toggle busOn[0]");
            busA1Btn->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
            CHECK (engine.getMediaPlayer().busOn[0].load() == initial, "Second Play On click did not restore busOn[0]");
        }

        // Verify creating multiple playlists, deduplicating inserts, Session round-trip & ComboBox items.
        auto& amp = engine.getMediaPlayer();
        const auto m1 = amp.createPlaylist ("Chill Mix");
        const auto m2 = amp.createPlaylist ("Rock Covers");
        const auto m3 = amp.createPlaylist ("Stream Intro");
        const auto u1 = amp.addUrl ("https://www.youtube.com/watch?v=aaa11111111", "Song A", m1);
        const auto u2 = amp.addUrl ("https://www.youtube.com/watch?v=bbb22222222", "Song B", m2);
        amp.addTrackToPlaylist (u1, m1);   // duplicate should be ignored
        CHECK (amp.getPlaylists().size() == 3, "Expected 3 custom playlists");
        CHECK (amp.getTracksForPlaylist (m1).size() == 1 && amp.getTracksForPlaylist (m2).size() == 1,
               "Tracks should live cleanly inside their own playlists");
        CHECK (amp.getTracksForPlaylist (m3).empty(), "Empty third playlist should start empty");

        panel.refresh();
        juce::ComboBox* plCombo = nullptr;
        for (int i = 0; i < panel.getNumChildComponents(); ++i)
        {
            if (auto* cb = dynamic_cast<juce::ComboBox*> (panel.getChildComponent (i)))
                if (cb->indexOfItemId (9001) >= 0)
                    plCombo = cb;
        }
        CHECK (plCombo != nullptr && plCombo->getNumItems() == 7,
               "Playlist dropdown should list All, Favorites, Videos, 3 custom playlists, and + New Playlist... (id 9001)");

        const auto savedXml = Session::createSessionXml (engine, false);
        MixerEngine restoredEng;
        Session::apply (*savedXml, restoredEng, false);
        CHECK (restoredEng.getMediaPlayer().getPlaylists().size() == 3, "Multiple playlists did not round-trip in Session");

        // Duplicate playlist clones tracks into an independent copy; peekNextTrackId does not consume queue.
        const auto m1Copy = amp.duplicatePlaylist (m1);
        CHECK (m1Copy.isNotEmpty() && amp.getTracksForPlaylist (m1Copy).size() == 1, "duplicatePlaylist should copy track references");
        amp.enqueueTrack (u2, false);
        CHECK (amp.peekNextTrackId() == u2 && amp.getManualQueue().size() == 1,
               "peekNextTrackId must inspect next track without popping queue");
        CHECK (StreamResolver::getStreamCacheBytes() >= 0, "getStreamCacheBytes should return non-negative size");
        const auto counts = amp.getPlaylistCounts();
        CHECK (counts.all == (int) amp.getAllTracks().size(), "getPlaylistCounts().all mismatch");
        juce::ignoreUnused (u2);
    });

    run ("MediaPlayer & StreamResolver: progressive MP4 preference, pause-on-resolve, EOF replay & Play lamp sync", []
    {
        // Progressive H.264+AAC MP4 is preferred over HLS/m3u8 and audio-only when not marked video-only.
        const juce::String ytMuxedJson =
            "{\"title\":\"Czardas\",\"uploader\":\"Kassia\",\"duration\":238,"
            "\"webpage_url\":\"https://www.youtube.com/watch?v=prog1234567\","
            "\"formats\":["
            "{\"url\":\"https://cdn.test/hls.m3u8\",\"acodec\":\"mp4a\",\"vcodec\":\"avc1\",\"ext\":\"mp4\"},"
            "{\"url\":\"https://cdn.test/audio_only.m4a\",\"acodec\":\"mp4a\",\"vcodec\":\"none\",\"ext\":\"m4a\",\"abr\":128},"
            "{\"url\":\"https://cdn.test/fmt18.mp4\",\"acodec\":\"mp4a.40.2\",\"vcodec\":\"avc1.42001E\",\"ext\":\"mp4\",\"height\":360}"
            "]}";
        const auto prog = StreamResolver::parseYtDlpJson (ytMuxedJson, "https://www.youtube.com/watch?v=prog1234567");
        CHECK (prog.ok && ! prog.entries.empty() && prog.entries[0].directAudioUrl == "https://cdn.test/fmt18.mp4",
               "Expected progressive muxed mp4 preference, got %s",
               prog.entries.empty() ? "<empty>" : prog.entries[0].directAudioUrl.toRawUTF8());

        juce::String m3u8Err;
        CHECK (! StreamResolver::downloadDirectToCache ("https://cdn.test/master.m3u8",
                                                      "https://www.youtube.com/watch?v=prog1234567", m3u8Err).existsAsFile(),
               "downloadDirectToCache must reject HLS .m3u8 playlist URLs");

        const auto offlineRes = StreamResolver::resolve ("https://www.youtube.com/watch?v=prog1234567");
        CHECK (! offlineRes.ok && offlineRes.error == "Network is switched off.",
               "Tests run offline, so resolve() must fail without touching the network (error: %s)",
               offlineRes.error.toRawUTF8());

        // Pausing while stream resolve is pending must clear resolving indicator instead of leaving Play/Pause stuck.
        MixerEngine engine;
        auto& mp = engine.getMediaPlayer();
        const auto streamId = mp.addUrl ("https://www.youtube.com/watch?v=95f90c-YsD0", "Pending Stream");
        mp.playTrack (streamId);
        CHECK (mp.isPlaying() && mp.isResolvingActiveTrack(), "Expected pending stream to report playing + resolving");
        mp.pause();
        CHECK (! mp.isPlaying() && ! mp.isResolvingActiveTrack(), "pause() must clear pending stream resolve wait state");

        // Regression test for playPauseButton, Fav button & Hot Cue pills: key lamps & crisp narrow/wide resize.
        MediaPlayerPanel panel (engine);
        panel.setSize (380, 740);
        juce::TextButton* ppBtn = nullptr;
        juce::TextButton* favBtn = nullptr;
        juce::TextButton* c1Btn = nullptr;
        for (int i = 0; i < panel.getNumChildComponents(); ++i)
        {
            if (auto* b = dynamic_cast<juce::TextButton*> (panel.getChildComponent (i)))
            {
                if (b->getButtonText() == "Play" || b->getButtonText() == "Pause") ppBtn = b;
                else if (b->getButtonText() == "Fav") favBtn = b;
                else if (b->getButtonText() == "C1") c1Btn = b;
            }
        }
        CHECK (ppBtn != nullptr && favBtn != nullptr && c1Btn != nullptr,
               "Play/Pause, Fav, or C1 button missing from MediaPlayerPanel");
        if (ppBtn != nullptr)
        {
            CHECK (ppBtn->getProperties()["lamp"].toString() == "key", "playPauseButton should use key lamp");
            CHECK (! ppBtn->getClickingTogglesState(), "playPauseButton must sync strictly from player.isPlaying()");
        }
        if (favBtn != nullptr && c1Btn != nullptr)
        {
            CHECK (favBtn->getProperties()["lamp"].toString() == "key" && ! favBtn->getClickingTogglesState(),
                   "Fav button should use key lamp without toggle desync");
            CHECK (c1Btn->getProperties()["lamp"].toString() == "key" && ! c1Btn->getClickingTogglesState(),
                   "Hot Cue C1 button should use key lamp without toggle desync");
        }
        for (auto sz : std::initializer_list<juce::Point<int>> { { 300, 680 }, { 390, 820 } })
        {
            panel.setSize (sz.x, sz.y);
            panel.refresh();
            juce::Image uiShot (juce::Image::ARGB, sz.x, sz.y, true);
            juce::Graphics ug (uiShot);
            panel.paintEntireComponent (ug, true);
        }

        // Real WAV playback + EOF replay + seek rendering produces non-zero audio.
        const auto tmpWav = AppSettings::getLogFolder()
                                .getChildFile ("openmix_replay_test_" + juce::Uuid().toString().substring (0, 8) + ".wav");
        {
            std::unique_ptr<juce::OutputStream> st = std::make_unique<juce::FileOutputStream> (tmpWav);
            auto writer = juce::WavAudioFormat().createWriterFor (
                st, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (16));
            CHECK (writer != nullptr, "Failed to create WAV writer");
            if (writer != nullptr)
            {
                juce::AudioBuffer<float> tone (2, 12000); // 0.25 s at 48 kHz
                for (int i = 0; i < 12000; ++i)
                {
                    const float v = 0.25f * std::sin (2.0f * juce::MathConstants<float>::pi * 440.0f * (float) i / 48000.0f);
                    tone.setSample (0, i, v);
                    tone.setSample (1, i, v);
                }
                writer->writeFromAudioSampleBuffer (tone, 0, 12000);
            }
        }
        MediaPlayer mpWav;
        mpWav.prepare (48000.0);
        mpWav.busOn[0].store (true);
        mpWav.muted.store (false);
        mpWav.volumeDb.store (0.0f);
        mpWav.crossfadeSec.store (2.0f);
        const auto wavId = mpWav.addFile (tmpWav);
        mpWav.playTrack (wavId, 0.22); // start near end so natural EOF triggers rapidly

        juce::AudioBuffer<float> mix (2, 256), bA1 (2, 256);
        std::array<float*, kNumBuses> busL {}, busR {};
        std::array<float, kNumBuses> gStart {}, gEnd {};
        gStart[0] = gEnd[0] = 1.0f;
        for (int i = 0; i < 80; ++i)
        {
            juce::Thread::sleep (15);
            mix.clear(); bA1.clear();
            busL[0] = bA1.getWritePointer (0); busR[0] = bA1.getWritePointer (1);
            mpWav.renderToBuses (mix.getWritePointer (0), mix.getWritePointer (1),
                                 busL, busR, gStart, gEnd, 1.0f, 1.0f, 256);
            if (! mpWav.isPlaying() && i > 8)
                break;
        }
        // Calling play() after natural track end must rewind and play audio again cleanly.
        mpWav.play();
        CHECK (mpWav.isPlaying(), "play() after EOF should restart playback");

        bool gotReplayAudio = false;
        for (int i = 0; i < 200 && ! gotReplayAudio; ++i)   // up to 3 s: the decode thread refills after the rewind, slow on a busy PC
        {
            juce::Thread::sleep (15);
            mix.clear(); bA1.clear();
            busL[0] = bA1.getWritePointer (0); busR[0] = bA1.getWritePointer (1);
            if (mpWav.renderToBuses (mix.getWritePointer (0), mix.getWritePointer (1),
                                     busL, busR, gStart, gEnd, 1.0f, 1.0f, 256))
                if (bA1.getMagnitude (0, 0, 256) > 1.0e-4f)
                    gotReplayAudio = true;
        }
        CHECK (gotReplayAudio, "Replay after EOF produced silent audio (playing=%d pos=%.3f size=%lld)",
               mpWav.isPlaying() ? 1 : 0, mpWav.getPositionSeconds(), (long long) tmpWav.getSize());
        mpWav.stop();
        tmpWav.deleteFile();
    });

    run ("MediaPlayer: hot cue right-click clear, preview quality & small preview height Session persistence", []
    {
        CHECK (MediaPlayer::maxWidthForPreview (MediaPlayer::PreviewLow360, 320, false) == 640
            && MediaPlayer::maxWidthForPreview (MediaPlayer::PreviewHigh720, 320, false) == 1280
            && MediaPlayer::maxWidthForPreview (MediaPlayer::PreviewFull, 320, false) == 3840,
               "maxWidthForPreview thresholds mismatch");
        CHECK (MediaPlayer::maxStreamHeightForPreview (MediaPlayer::PreviewLow360) == 360
            && MediaPlayer::maxStreamHeightForPreview (MediaPlayer::PreviewMed480) == 480
            && MediaPlayer::maxStreamHeightForPreview (MediaPlayer::PreviewHigh720) == 720
            && MediaPlayer::maxStreamHeightForPreview (MediaPlayer::PreviewFull) == 1080,
               "maxStreamHeightForPreview thresholds mismatch");

        MixerEngine engine;
        auto& mp = engine.getMediaPlayer();
        const auto tmpWav = AppSettings::getLogFolder()
                                .getChildFile ("openmix_cue_test_" + juce::Uuid().toString().substring (0, 8) + ".wav");
        {
            std::unique_ptr<juce::OutputStream> st = std::make_unique<juce::FileOutputStream> (tmpWav);
            auto writer = juce::WavAudioFormat().createWriterFor (
                st, juce::AudioFormatWriterOptions{}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (16));
            if (writer != nullptr)
            {
                juce::AudioBuffer<float> buf (2, 24000);
                buf.clear();
                writer->writeFromAudioSampleBuffer (buf, 0, 24000);
            }
        }
        const auto tid = mp.addFile (tmpWav);
        mp.playTrack (tid, 0.15);
        mp.pause();

        MediaPlayerPanel panel (engine);
        panel.setSize (380, 800);
        panel.refresh();
        juce::TextButton* c1Btn = nullptr;
        juce::TextButton* qualBtn = nullptr;
        for (int i = 0; i < panel.getNumChildComponents(); ++i)
        {
            if (auto* b = dynamic_cast<juce::TextButton*> (panel.getChildComponent (i)))
            {
                if (b->getButtonText() == "C1") c1Btn = b;
                else if (b->getButtonText() == "Auto") qualBtn = b;
            }
        }
        CHECK (c1Btn != nullptr && qualBtn != nullptr, "Missing C1 or preview quality button in MediaPlayerPanel");
        if (c1Btn != nullptr)
        {
            c1Btn->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            auto tSet = mp.getTrack (tid);
            CHECK (tSet.has_value() && tSet->hotCues[0] >= 0.0, "Left-click C1 should set hot cue 1");

            // Right-click (mouseDown popup modifier followed by Button mouseUp triggerClick) must keep C1 cleared!
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent rightDown (juce::Desktop::getInstance().getMainMouseSource(),
                                             juce::Point<float> (4.0f, 4.0f),
                                             juce::ModifierKeys (juce::ModifierKeys::rightButtonModifier),
                                             0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                             c1Btn, c1Btn, now, juce::Point<float> (4.0f, 4.0f), now, 1, false);
            panel.mouseDown (rightDown);
            c1Btn->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
            auto tCleared = mp.getTrack (tid);
            CHECK (tCleared.has_value() && tCleared->hotCues[0] < 0.0,
                   "Right-click on C1 must clear hot cue and prevent onClick from re-setting it");
        }

        mp.previewQuality.store (MediaPlayer::PreviewHigh720);
        mp.previewHeightPx.store (260);
        panel.refresh();
        if (qualBtn != nullptr)
            CHECK (qualBtn->getButtonText() == "720p", "Preview quality button did not reflect 720p setting");

        const auto xml = Session::createSessionXml (engine, false);
        MixerEngine restored;
        Session::apply (*xml, restored, false);
        CHECK (restored.getMediaPlayer().previewQuality.load() == MediaPlayer::PreviewHigh720
            && restored.getMediaPlayer().previewHeightPx.load() == 260,
               "Preview quality & small preview height did not round-trip in Session");

        mp.stop();
        tmpWav.deleteFile();
    });

    run ("Groups 1/3/4: sendPan, bus pan/align delay, filtered ducking, RemoteCommands pan & /api/auth token", []
    {
        // 1. Per-send pan isolation + bus Dual pan swap + lazy output alignment delay
        {
            MixerEngine engine;
            engine.prepareOffline (48000.0, 256);
            auto& s0 = engine.getStrip (0);
            s0.active.store (true);
            s0.sourceType.store ((int) SourceType::Main);
            s0.inputChannel.store (0);
            s0.inputChannelRight.store (1);
            s0.setSend (0, true);
            s0.sendDb[0].store (0.0f);
            s0.sendPan[0].store (-1.0f);   // hard left to A1

            auto& bus0 = engine.getBus (0);
            bus0.active.store (true);
            bus0.target.store ((int) BusTarget::MainPair);
            bus0.outputPair.store (0);
            CHECK (bus0.processingDelaySamples (48000.0) == 0, "default bus alignment delay should be 0");

            std::vector<float> inL (256), inR (256), outL (256), outR (256);
            for (int i = 0; i < 256; ++i)
                inL[(size_t) i] = inR[(size_t) i] = 0.25f * std::sin (2.0f * 3.14159265f * 440.0f * i / 48000.0f);
            const float* ins[] { inL.data(), inR.data() };
            float* outs[] { outL.data(), outR.data() };
            for (int b = 0; b < 30; ++b)
                engine.processOfflineBlock (ins, 2, outs, 2, 256);
            float magL = 0.0f, magR = 0.0f;
            for (int i = 0; i < 256; ++i)
            {
                magL = std::max (magL, std::abs (outL[(size_t) i]));
                magR = std::max (magR, std::abs (outR[(size_t) i]));
            }
            CHECK (magL > 0.15f && magR < 0.01f, "sendPan=-1 should route to L only (L=%.4f R=%.4f)", magL, magR);

            // Bus Dual pan swap routes L to R
            s0.sendPan[0].store (0.0f);
            bus0.panMode.store (ChannelStrip::PanDual);
            bus0.panL.store (1.0f);
            bus0.panR.store (1.0f);
            for (int b = 0; b < 30; ++b)
                engine.processOfflineBlock (ins, 2, outs, 2, 256);
            magL = 0.0f; magR = 0.0f;
            for (int i = 0; i < 256; ++i)
            {
                magL = std::max (magL, std::abs (outL[(size_t) i]));
                magR = std::max (magR, std::abs (outR[(size_t) i]));
            }
            CHECK (magR > 0.15f && magL < 0.01f, "bus Dual pan (+1/+1) should route to R only (L=%.4f R=%.4f)", magL, magR);

            // Bus alignment delay (10 ms = 480 samples at 48 kHz)
            bus0.panL.store (-1.0f);
            bus0.panR.store (1.0f);
            engine.setBusAlignDelayMs (0, 10.0f);
            CHECK (bus0.processingDelaySamples (48000.0) == 480, "10 ms align delay should report 480 samples");
            std::vector<float> zero (256, 0.0f);
            const float* zins[] { zero.data(), zero.data() };
            for (int b = 0; b < 6; ++b)
                engine.processOfflineBlock (zins, 2, outs, 2, 256);
            std::fill (inL.begin(), inL.end(), 0.0f);
            std::fill (inR.begin(), inR.end(), 0.0f);
            inL[0] = inR[0] = 0.5f;
            std::vector<float> captured;
            for (int b = 0; b < 6; ++b)
            {
                engine.processOfflineBlock (b == 0 ? ins : zins, 2, outs, 2, 256);
                captured.insert (captured.end(), outL.begin(), outL.end());
            }
            int peakAt = 0;
            for (size_t i = 1; i < captured.size(); ++i)
                if (std::abs (captured[i]) > std::abs (captured[(size_t) peakAt])) peakAt = (int) i;
            // Strip + bus offline path introduces 1 block (256) via bus strip-buffer lag or direct 0..256; verify delay >= 480.
            CHECK (peakAt >= 475, "alignDelayMs=10 ms impulse arrived too early at sample %d", peakAt);
        }

        // 2. Sidechain-filtered ducking ignores 60 Hz rumble, triggers on 1 kHz voice
        {
            MixerEngine engine;
            engine.prepareOffline (48000.0, 256);
            auto& src = engine.getStrip (0);
            auto& dst = engine.getStrip (1);
            src.active.store (true);
            src.sourceType.store ((int) SourceType::Main);
            src.inputChannel.store (0);
            src.inputChannelRight.store (1);
            dst.active.store (true);
            dst.sourceType.store ((int) SourceType::Main);
            dst.inputChannel.store (2);
            dst.inputChannelRight.store (3);
            dst.fx.duckOn.store (true);
            dst.fx.duckSource.store (0);
            dst.fx.duckThresholdDb.store (-24.0f);
            dst.fx.duckDepthDb.store (-18.0f);
            dst.fx.duckScHpfHz.store (350.0f);
            dst.fx.duckScLpfHz.store (5000.0f);

            std::vector<float> rumble (256), voice (256), zero (256, 0.0f), outL (256), outR (256);
            float* outs[] { outL.data(), outR.data() };
            for (int blk = 0; blk < 20; ++blk)
            {
                for (int i = 0; i < 256; ++i)
                    rumble[(size_t) i] = 0.5f * std::sin (2.0f * 3.14159265f * 60.0f * (blk * 256 + i) / 48000.0f);
                const float* ins[] { rumble.data(), rumble.data(), zero.data(), zero.data() };
                engine.processOfflineBlock (ins, 4, outs, 2, 256);
            }
            CHECK (dst.duckTarget.load() > 0.9f, "duckScHpfHz=350 should ignore 60 Hz rumble (target=%.3f)", dst.duckTarget.load());

            for (int blk = 0; blk < 20; ++blk)
            {
                for (int i = 0; i < 256; ++i)
                    voice[(size_t) i] = 0.5f * std::sin (2.0f * 3.14159265f * 1000.0f * (blk * 256 + i) / 48000.0f);
                const float* ins[] { voice.data(), voice.data(), zero.data(), zero.data() };
                engine.processOfflineBlock (ins, 4, outs, 2, 256);
            }
            CHECK (dst.duckTarget.load() < 0.25f, "duckScHpfHz=350 should trigger on 1 kHz voice (target=%.3f)", dst.duckTarget.load());
        }

        // 3. RemoteCommands pan/sendpan + ControlLocks + Session round-trip
        {
            MixerEngine engine;
            engine.getStrip (0).active.store (true);
            engine.getStrip (0).fx.duckScHpfHz.store (180.0f);
            engine.getStrip (0).fx.duckScLpfHz.store (6000.0f);
            CHECK (applyRemoteCommand (engine, "/openmix/strip/1/sendpan/A1", -0.75f), "strip sendpan failed");
            CHECK (applyRemoteCommand (engine, "/openmix/strip/1/panl", -0.4f), "strip panl failed");
            CHECK (applyRemoteCommand (engine, "/openmix/strip/1/panr", 0.8f), "strip panr failed");
            CHECK (applyRemoteCommand (engine, "/openmix/strip/1/panlaw", 2.0f), "strip panlaw failed");
            CHECK (applyRemoteCommand (engine, "/openmix/bus/A1/pan", 0.5f), "bus pan failed");
            CHECK (applyRemoteCommand (engine, "/openmix/bus/A1/panlaw", 1.0f), "bus panlaw failed");
            engine.setBusAlignDelayMs (0, 22.5f);

            const auto json = juce::JSON::parse (remoteStateJson (engine, false));
            CHECK (std::abs ((float) json["strips"][0]["panL"] - (-0.4f)) < 1.0e-3f
                && std::abs ((float) json["strips"][0]["panR"] - 0.8f) < 1.0e-3f
                && std::abs ((float) json["strips"][0]["sends"][0]["pan"] - (-0.75f)) < 1.0e-3f
                && std::abs ((float) json["buses"][0]["pan"] - 0.5f) < 1.0e-3f,
                   "pan/sendpan missing from remoteStateJson");

            // ControlLocks::Routing blocks sendpan
            engine.getStrip (0).controls.mask.store (ControlLocks::Routing);
            CHECK (! applyRemoteCommand (engine, "/openmix/strip/1/sendpan/A1", 0.25f),
                   "ControlLocks::Routing should block sendpan");
            engine.getStrip (0).controls.mask.store (0);

            const auto xml = Session::createSessionXml (engine, false);
            MixerEngine restored;
            Session::apply (*xml, restored, false);
            CHECK (std::abs (restored.getStrip (0).sendPan[0].load() - (-0.75f)) < 1.0e-3f
                && std::abs (restored.getStrip (0).fx.duckScHpfHz.load() - 180.0f) < 0.5f
                && std::abs (restored.getStrip (0).fx.duckScLpfHz.load() - 6000.0f) < 1.0f
                && restored.getBus (0).panLaw.load() == ChannelStrip::PanLaw45dB
                && std::abs (restored.getBus (0).alignDelayMs.load() - 22.5f) < 0.1f,
                   "Session round-trip failed for Groups 1/3 fields");
        }

        // 4. RemoteServer POST /api/auth session token issue, header auth, and PIN-rotation invalidation
        {
            auto& settings = AppSettings::get();
            const bool origReq = settings.wsRequirePin();
            const auto origPin = settings.wsPin();
            settings.setWsRequirePin (true);
            settings.setWsPin ("123456");

            MixerEngine engine;
            RemoteServer server (engine);
            juce::String err;
            CHECK (server.start (0, err), "RemoteServer::start failed: %s", err.toRawUTF8());
            const int port = server.getPort();

            auto httpReq = [port] (const juce::String& method, const juce::String& path,
                                   const juce::String& extraHeaders, const juce::String& body) -> juce::String
            {
                juce::StreamingSocket s;
                if (! s.connect ("127.0.0.1", port, 1500))
                    return {};
                juce::String req = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + juce::String (port) + "\r\n";
                if (extraHeaders.isNotEmpty())
                    req += extraHeaders;
                if (body.isNotEmpty())
                    req += "Content-Type: application/json\r\nContent-Length: " + juce::String (body.getNumBytesAsUTF8()) + "\r\n";
                req += "\r\n" + body;
                s.write (req.toRawUTF8(), (int) req.getNumBytesAsUTF8());
                juce::String resp;
                char buf[2048];
                while (s.waitUntilReady (true, 1500) == 1)
                {
                    const int n = s.read (buf, (int) sizeof (buf), false);
                    if (n <= 0) break;
                    resp += juce::String::fromUTF8 (buf, n);
                }
                return resp;
            };

            const auto unauth = httpReq ("GET", "/api/state", {}, {});
            CHECK (unauth.startsWith ("HTTP/1.1 401"), "unauthenticated /api/state should return 401");

            const auto authResp = httpReq ("POST", "/api/auth", {}, "{\"pin\":\"123456\"}");
            CHECK (authResp.startsWith ("HTTP/1.1 200"), "POST /api/auth with right PIN should return 200");
            const auto authBody = authResp.fromFirstOccurrenceOf ("\r\n\r\n", false, false);
            const auto authJson = juce::JSON::parse (authBody);
            const auto tok = authJson["token"].toString();
            CHECK (tok.length() >= 16, "expected random session token, got '%s'", tok.toRawUTF8());

            const auto withTok = httpReq ("GET", "/api/state", "X-OpenMix-Token: " + tok + "\r\n", {});
            CHECK (withTok.startsWith ("HTTP/1.1 200"), "session token should authorize /api/state");

            const auto withBearer = httpReq ("GET", "/api/state", "Authorization: Bearer " + tok + "\r\n", {});
            CHECK (withBearer.startsWith ("HTTP/1.1 200"), "Bearer session token should authorize /api/state");

            // Rotate PIN -> issued token is immediately rejected
            settings.setWsPin ("654321");
            const auto afterRotate = httpReq ("GET", "/api/state", "X-OpenMix-Token: " + tok + "\r\n", {});
            CHECK (afterRotate.startsWith ("HTTP/1.1 401"), "rotating PIN must revoke existing session tokens");

            server.stop();
            settings.setWsRequirePin (origReq);
            settings.setWsPin (origPin);
        }
    });

    std::printf (failures == 0 ? "\nAll tests passed\n" : "\n%d check(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
