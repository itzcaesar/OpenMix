#include "app/DocShots.h"
#include "app/MainComponent.h"
#include "ui/OpenMixLookAndFeel.h"
#include "ui/Panels.h"
#include "engine/ExternalIO.h"
#include <cmath>

namespace
{
constexpr double kRate = 48000.0;
constexpr int kBlock = 480;
constexpr int kTicks = 120;   // x 30 ms of audio: enough for the 3 s loudness window
constexpr int kColumn = 140, kColumnHeight = 860;   // a strip on a full-HD window (the app sizes them 84-200)
constexpr double kTwoPi = juce::MathConstants<double>::twoPi;

const juce::String interfaceName ("USB Audio Interface");
const juce::String streamCable ("CABLE Input (VB-Audio Virtual Cable)");
const juce::String callCable ("CABLE-A Input (VB-Audio Cable A)");

// A stand-in for an ASIO interface and two virtual cables. Its devices never call back: the audio
// goes through MixerEngine::processOfflineBlock instead, so nothing reaches real hardware.
struct StandInDevice : juce::AudioIODevice
{
    StandInDevice (const juce::String& name, juce::StringArray ins, juce::StringArray outs)
        : juce::AudioIODevice (name, "ASIO"), inNames (std::move (ins)), outNames (std::move (outs)) {}

    juce::StringArray getOutputChannelNames() override     { return outNames; }
    juce::StringArray getInputChannelNames() override      { return inNames; }
    juce::Array<double> getAvailableSampleRates() override { return { kRate }; }
    juce::Array<int> getAvailableBufferSizes() override    { return { 128 }; }
    int getDefaultBufferSize() override                    { return 128; }
    juce::String open (const juce::BigInteger& ins, const juce::BigInteger& outs, double, int) override
    {
        activeIns = ins;   activeIns.setRange (inNames.size(), 64, false);
        activeOuts = outs; activeOuts.setRange (outNames.size(), 64, false);
        opened = true;
        return {};
    }
    void close() override                                     { opened = false; }
    bool isOpen() override                                    { return opened; }
    void start (juce::AudioIODeviceCallback*) override        { playing = true; }
    void stop() override                                      { playing = false; }
    bool isPlaying() override                                 { return playing; }
    juce::String getLastError() override                      { return {}; }
    int getCurrentBufferSizeSamples() override                { return 128; }
    double getCurrentSampleRate() override                    { return kRate; }
    int getCurrentBitDepth() override                         { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { return activeOuts; }
    juce::BigInteger getActiveInputChannels() const override  { return activeIns; }
    int getOutputLatencyInSamples() override                  { return 0; }
    int getInputLatencyInSamples() override                   { return 0; }

    juce::StringArray inNames, outNames;
    juce::BigInteger activeIns, activeOuts;
    bool opened = false, playing = false;
};

struct StandInType : juce::AudioIODeviceType
{
    StandInType() : juce::AudioIODeviceType ("ASIO") {}
    void scanForDevices() override {}
    juce::StringArray getDeviceNames (bool) const override { return { interfaceName, streamCable, callCable }; }
    int getDefaultDeviceIndex (bool) const override        { return 0; }
    int getIndexOfDevice (juce::AudioIODevice* d, bool asInput) const override
    {
        return d != nullptr ? getDeviceNames (asInput).indexOf (d->getName()) : -1;
    }
    bool hasSeparateInputsAndOutputs() const override      { return false; }
    juce::AudioIODevice* createDevice (const juce::String& out, const juce::String& in) override
    {
        const auto name = out.isNotEmpty() ? out : in;
        if (name == interfaceName)
            return new StandInDevice (name, { "Mic 1", "Mic 2", "Line 3", "Line 4" }, { "Out 1", "Out 2", "Out 3", "Out 4" });
        if (name == streamCable || name == callCable)
            return new StandInDevice (name, {}, { "Left", "Right" });
        return nullptr;
    }
};

// An app capture stand-in: the doc shots write the app's audio into its clock bridge.
struct StagedApp : ExternalSource
{
    bool isHealthy() const override { return true; }
};

// Voice-like test signal: a buzz with vowel-ish harmonics and a little breath, in syllables.
struct Voice
{
    double f0, syllablesPerSec, phase = 0.0, t = 0.0;
    float level;
    juce::Random rng { 11 };

    float next()
    {
        t += 1.0 / kRate;
        phase += f0 * (1.0 + 0.05 * std::sin (kTwoPi * 0.6 * t)) / kRate;
        phase -= std::floor (phase);
        float buzz = 0.0f;
        for (int k = 1; k <= 16; ++k)
            buzz += (float) (std::sin (kTwoPi * k * phase) / (k + (k == 3 || k == 4 ? 0.0 : 2.0)));
        const double syllable = std::pow (std::abs (std::sin (juce::MathConstants<double>::pi * syllablesPerSec * t)), 1.5);
        const double phrase = 0.55 + 0.45 * std::sin (kTwoPi * 0.23 * t);
        return level * (float) (syllable * phrase) * (0.3f * buzz + 0.12f * (rng.nextFloat() * 2.0f - 1.0f));
    }
};

// Music-like test signal at 120 bpm: kick, bass, an A minor chord and hi-hats, in stereo.
struct Band
{
    double t = 0.0;
    juce::Random rng { 5 };

    void next (float& l, float& r)
    {
        t += 1.0 / kRate;
        const double beat = std::fmod (t, 0.5), eighth = std::fmod (t, 0.25);
        const float kick = (float) (std::sin (kTwoPi * (48.0 + 90.0 * std::exp (-beat * 35.0)) * beat) * std::exp (-beat * 7.0));
        const float bass = (float) (0.22 * std::sin (kTwoPi * 110.0 * t) * (0.55 + 0.45 * std::exp (-beat * 5.0)));
        float chord = 0.0f;
        for (const double f : { 220.0, 261.63, 329.63, 440.0 })
            chord += (float) (std::sin (kTwoPi * f * t) + 0.35 * std::sin (kTwoPi * 2.0 * f * t) + 0.15 * std::sin (kTwoPi * 3.0 * f * t));
        chord *= 0.045f * (float) (0.8 + 0.2 * std::sin (kTwoPi * 0.5 * t));
        const float hat = (rng.nextFloat() * 2.0f - 1.0f) * (float) std::exp (-eighth * 70.0) * 0.18f;
        l = 0.45f * kick + bass + chord + 0.7f * hat;
        r = 0.45f * kick + bass + 0.85f * chord + hat;
    }
};

// Game-like test signal: an engine rumble, wind and a shot now and then.
struct GameSound
{
    double t = 0.0;
    float lowL = 0.0f, lowR = 0.0f;
    juce::Random rng { 9 };

    void next (float& l, float& r)
    {
        t += 1.0 / kRate;
        lowL += 0.02f * ((rng.nextFloat() * 2.0f - 1.0f) - lowL);
        lowR += 0.02f * ((rng.nextFloat() * 2.0f - 1.0f) - lowR);
        const float rumble = (float) (0.12 * std::sin (kTwoPi * 62.0 * t) * (0.7 + 0.3 * std::sin (kTwoPi * 0.4 * t)));
        const double shot = std::fmod (t + 0.3, 1.7);
        const float bang = (rng.nextFloat() * 2.0f - 1.0f) * (float) (0.5 * std::exp (-shot * 18.0));
        l = rumble + 1.6f * lowL + bang;
        r = rumble + 1.6f * lowR + 0.8f * bang;
    }
};

// Soundboard pad sounds, one shape each so the pads' waveforms differ.
juce::AudioBuffer<float> padSound (int kind)
{
    const double seconds[] { 3.0, 1.6, 2.4, 0.6, 2.0, 2.6, 3.0, 2.8, 3.0, 1.2 };
    const int n = (int) (seconds[kind % 10] * kRate);
    juce::AudioBuffer<float> b (2, n);
    juce::Random rng (kind + 1);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / kRate, u = (double) i / n;
        const float noise = rng.nextFloat() * 2.0f - 1.0f;
        float v = 0.0f;
        switch (kind)
        {
            case 0:  v = noise * (float) (std::sin (juce::MathConstants<double>::pi * u) * (0.6 + 0.4 * std::abs (std::sin (kTwoPi * 7.0 * t)))); break;
            case 1:  v = (float) (0.5 * std::sin (kTwoPi * 466.0 * t) + 0.3 * std::sin (kTwoPi * 587.0 * t)) * (float) std::min (1.0, (1.0 - u) * 6.0); break;
            case 2:  v = noise * (float) (u * std::exp (-std::fmod (t, 0.06) * 60.0)); break;
            case 3:  v = noise * (float) std::exp (-t * 25.0); break;
            case 4:  v = (float) std::sin (kTwoPi * 300.0 * t) * (float) std::abs (std::sin (kTwoPi * 4.0 * t)) * (float) (1.0 - u); break;
            case 5:  v = (float) std::sin (kTwoPi * (311.0 - 25.0 * std::floor (u * 4.0)) * t) * (float) (0.8 - 0.4 * u); break;
            case 6:  v = (float) std::sin (kTwoPi * (200.0 + 600.0 * u) * t) * (float) std::min (u * 4.0, 1.0) * 0.8f; break;
            case 7:  v = (float) std::sin (kTwoPi * (700.0 - 500.0 * u) * t) * (float) (1.0 - u) * 0.8f; break;
            case 8:  v = noise * 0.2f * (float) (std::fmod (t, 0.45) < 0.08 ? 1.0 : 0.05); break;
            default: v = (float) std::sin (kTwoPi * 1320.0 * t) * (float) std::exp (-t * 4.0); break;
        }
        b.setSample (0, i, 0.7f * v);
        b.setSample (1, i, 0.7f * v);
    }
    return b;
}

bool writePng (juce::Component& c, const juce::File& file)
{
    constexpr float scale = 2.0f;   // sharp on high-DPI screens
    juce::Image img (juce::Image::RGB, juce::roundToInt ((float) c.getWidth() * scale), juce::roundToInt ((float) c.getHeight() * scale), true);
    {
        juce::Graphics g (img);
        g.addTransform (juce::AffineTransform::scale (scale));
        g.fillAll (Theme::p().window);
        c.paintEntireComponent (g, true);
    }
    file.deleteFile();
    juce::FileOutputStream out (file);
    return out.openedOk() && juce::PNGImageFormat().writeImageToStream (img, out);
}
} // namespace

struct DocShots::Staging
{
    MixerEngine engine;
    StandInType* deviceType = nullptr;
    std::vector<int> stripIdx, busIdx;
    std::vector<StagedApp*> apps;   // owned by their strips
    juce::File padFolder;

    juce::Component hero;   // the desk and the status bar under it
    juce::OwnedArray<StripView> strips;
    juce::OwnedArray<BusView> buses;
    std::unique_ptr<StatusBar> statusBar;
    std::unique_ptr<StatusDisplay> statusDisplay;
    std::unique_ptr<SoundboardPanel> soundboard;
    std::unique_ptr<ProcessorPanel> comp, eq, denoise;

    Voice mic { 135.0, 3.8, 0.0, 0.0, 0.85f };
    Voice friendVoice { 210.0, 4.4, 0.0, 0.0, 0.75f };
    Band band;
    GameSound game;
    juce::AudioBuffer<float> inputs { 4, kBlock }, outputs { 4, kBlock };
    std::array<juce::AudioBuffer<float>, 3> appAudio { juce::AudioBuffer<float> (2, kBlock), juce::AudioBuffer<float> (2, kBlock),
                                                        juce::AudioBuffer<float> (2, kBlock) };

    Staging()
    {
        auto& dm = engine.getDeviceManager();
        auto type = std::make_unique<StandInType>();
        deviceType = type.get();
        dm.addAudioDeviceType (std::move (type));   // the only type, so JUCE adds no real ones
        dm.initialise (4, 4, nullptr, true, interfaceName);

        // The engine's start opens OpenMix's shared virtual-driver section; a running OpenMix owns it,
        // so let go of it again and never send a bus to the virtual driver.
        engine.prepareOffline (kRate, kBlock);
        engine.getDriverBridge().close();

        stageStrips();
        stageBuses();
        stagePads();

        int x = 8;
        for (int strip : stripIdx)
        {
            auto* v = strips.add (new StripView (engine, strip));
            hero.addAndMakeVisible (v);
            v->setBounds (x, 8, kColumn, kColumnHeight);
            x += kColumn + 6;
        }
        x += 12;
        for (int b : busIdx)
        {
            auto* v = buses.add (new BusView (engine, b));
            hero.addAndMakeVisible (v);
            v->setBounds (x, 8, kColumn, kColumnHeight);
            x += kColumn + 6;
        }
        hero.setSize (x + 2, 8 + kColumnHeight + 8 + 40);
        buildStatusBar();

        // Built now so the compressor and the meters gather a few seconds of history.
        auto& micFx = engine.getStrip (stripIdx.front()).fx;
        comp = std::make_unique<ProcessorPanel> (engine, micFx, Processor::Comp, stripIdx.front());
        eq = std::make_unique<ProcessorPanel> (engine, micFx, Processor::Eq, stripIdx.front());
        denoise = std::make_unique<ProcessorPanel> (engine, micFx, Processor::Denoise, stripIdx.front());
        soundboard = std::make_unique<SoundboardPanel> (engine);
        soundboard->setBounds (0, 0, 300, juce::jlimit (200, 900, soundboard->preferredHeight (300)));
    }

    ~Staging()
    {
        padFolder.deleteRecursively();
    }

    void stageStrips()
    {
        struct S { const char* name; int colour, icon; SourceType source; const char* app; float faderDb; std::initializer_list<int> sends; };
        // Mic to the stream and the call; everything else to the headphones and the stream (not the call: no echo).
        const S list[] { { "Mic",     1, 1, SourceType::Main, "",            0.0f, { 3, 4 } },
                         { "Music",   2, 3, SourceType::App,  "Spotify.exe", -8.0f, { 0, 3 } },
                         { "Game",    3, 4, SourceType::App,  "Game.exe",    -4.0f, { 0, 3 } },
                         { "Discord", 4, 5, SourceType::App,  "Discord.exe", -2.0f, { 0, 3 } } };
        for (const auto& it : list)
        {
            const int next = (int) stripIdx.size();
            const int strip = engine.getStrip (next).active.load() ? next : engine.addStrip();
            if (strip < 0)
                continue;
            auto& st = engine.getStrip (strip);
            st.name = it.name;
            st.colour = it.colour;
            st.icon = it.icon;
            st.faderDb.store (it.faderDb);
            st.viewMask = 0;   // the app's default; unset, the view would take the fold state from the user's settings
            for (int b = 0; b < kNumBuses; ++b)
                st.busOn[b].store (false);
            for (int b : it.sends)
                st.busOn[b].store (true);
            if (it.source == SourceType::Main)
            {
                engine.setStripSourceMain (strip, 0);
            }
            else
            {
                auto* input = st.addApp (it.app);
                st.appOutputDeviceId = "staged";   // isolated: its sound only reaches you through OpenMix
                st.sourceType.store ((int) SourceType::App);
                auto app = std::make_unique<StagedApp>();
                juce::AudioBuffer<float> silence (2, 8 * kBlock);
                silence.clear();
                app->bridge.write (silence.getArrayOfReadPointers(), 2, silence.getNumSamples(), kRate);   // primes the bridge
                apps.push_back (app.get());
                st.setAppCapture (*input, std::move (app));
            }
            stripIdx.push_back (strip);
        }

        auto& fx = engine.getStrip (stripIdx.front()).fx;
        for (auto* on : { &fx.denoiseOn, &fx.gateOn, &fx.eqOn, &fx.compOn, &fx.hpfOn, &fx.deessOn })
            on->store (true);
        fx.gateThresholdDb.store (-45.0f);
        fx.hpfHz.store (90.0f);
    }

    void stageBuses()
    {
        struct B { int slot; const char* name; int icon; const juce::String* cable; };
        const B list[] { { 0, "Phones", 2, nullptr }, { 3, "Stream", 11, &streamCable }, { 4, "Call", 16, &callCable } };
        for (int b = 0; b < kNumBuses; ++b)
            if (engine.getBus (b).active.load() && std::none_of (std::begin (list), std::end (list), [b] (const B& x) { return x.slot == b; }))
                engine.removeBus (b);
        for (const auto& it : list)
        {
            if (! engine.getBus (it.slot).active.load())
                engine.addBus (it.slot);
            auto& bus = engine.getBus (it.slot);
            engine.setBusName (it.slot, it.name);
            bus.icon = it.icon;
            bus.viewMask = 0;
            if (it.cable == nullptr)
            {
                bus.target.store ((int) BusTarget::MainPair);
                bus.outputPair.store (0);
            }
            else
            {
                juce::String error;
                auto sink = DeviceOutputSink::open (nullptr, nullptr, *deviceType, *it.cable, kRate, false, error);
                const juce::ScopedLock sl (bus.sinkLock);
                bus.deviceName = *it.cable;
                bus.sink = std::move (sink);
                bus.target.store ((int) BusTarget::Device);
            }
            busIdx.push_back (it.slot);
        }
    }

    void stagePads()
    {
        padFolder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("OpenMix-doc-shots");
        padFolder.deleteRecursively();
        padFolder.createDirectory();
        const char* names[] { "Applause", "Airhorn", "Drumroll", "Rimshot", "Laugh", "Sad trombone", "Intro", "Outro", "Crickets", "Ding" };
        auto& sb = engine.getSoundboard();
        for (int p = 0; p < 10; ++p)
        {
            const auto file = padFolder.getChildFile (juce::String (names[p]) + ".wav");
            const auto audio = padSound (p);
            {
                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
                const auto opts = juce::AudioFormatWriterOptions{}.withSampleRate (kRate).withNumChannels (2).withBitsPerSample (16);
                auto writer = juce::WavAudioFormat().createWriterFor (stream, opts);
                if (writer == nullptr)
                    continue;
                writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
            }
            juce::String error;
            if (sb.loadPad (p, file, error))
                sb.renamePad (p, names[p]);
        }
        sb.setPadMode (1, Soundboard::Hold);
        sb.setPadMode (2, Soundboard::Loop);
        sb.setPadMode (8, Soundboard::Loop);
    }

    void buildStatusBar()
    {
        statusBar = std::make_unique<StatusBar>();
        statusDisplay = std::make_unique<StatusDisplay>();
        StatusBar::Telemetry tel;
        tel.live = true;
        tel.cpuPercent = 6;
        statusBar->setTelemetry (tel);
        statusBar->setServices ({ { "Phone", "Web", ":8080", StatusBar::ServiceState::Running },
                                  { "OBS", "OBS", "Ready", StatusBar::ServiceState::Running } });
        StatusDisplay::State audio;
        audio.active = true;
        audio.driverBadge = "ASIO";
        audio.deviceName = interfaceName;
        audio.rateAndBuf = juce::String::fromUTF8 ("48.0 kHz \xc2\xb7 128");
        audio.latency = "5.3 ms";
        audio.dropouts = 0;
        statusDisplay->setAudioState (audio);
        const int w = hero.getWidth(), y = hero.getHeight() - 40;
        statusBar->setBounds (0, y, w, 40);
        const int pillW = statusDisplay->idealWidth (w / 2);
        statusDisplay->setBounds (w - 12 - pillW, y + 7, pillW, 26);
        statusBar->setReservedRight (pillW + 16);
        hero.addAndMakeVisible (*statusBar);
        hero.addAndMakeVisible (*statusDisplay);
    }

    void process (int blocks)
    {
        for (int blk = 0; blk < blocks; ++blk)
        {
            inputs.clear();
            for (int i = 0; i < kBlock; ++i)
            {
                inputs.setSample (0, i, mic.next());
                float l, r;
                band.next (l, r);
                appAudio[0].setSample (0, i, 0.8f * l);
                appAudio[0].setSample (1, i, 0.8f * r);
                game.next (l, r);
                appAudio[1].setSample (0, i, l);
                appAudio[1].setSample (1, i, r);
                const float v = friendVoice.next();
                appAudio[2].setSample (0, i, v);
                appAudio[2].setSample (1, i, v);
            }
            for (size_t a = 0; a < apps.size() && a < appAudio.size(); ++a)
                apps[a]->bridge.write (appAudio[a].getArrayOfReadPointers(), 2, kBlock, kRate);
            engine.processOfflineBlock (inputs.getArrayOfReadPointers(), 4, outputs.getArrayOfWritePointers(), 4, kBlock);
        }
    }

    std::vector<CommandPaletteItem> paletteItems() const
    {
        std::vector<CommandPaletteItem> items;
        for (const char* scene : { "Just chatting", "Gaming", "Be right back" })
            items.push_back ({ "Scene", "Recall: " + juce::String (scene), juce::String (scene) == "Gaming" ? "Active" : "", {} });
        items.push_back ({ "Sound", "Trigger Pad: Applause", "A1", {} });
        items.push_back ({ "Sound", "Trigger Pad: Airhorn", "A2", {} });
        items.push_back ({ "Strip", "Mute Mic", "", {} });
        items.push_back ({ "Strip", "Solo Mic", "", {} });
        items.push_back ({ "Bus", "Mute Stream", "", {} });
        items.push_back ({ "App", "Start Recording", "Ctrl+Shift+R", {} });
        items.push_back ({ "App", "Save Replay Buffer", "Ctrl+Shift+S", {} });
        items.push_back ({ "App", "Open Settings", "", {} });
        items.push_back ({ "App", "Toggle Dark / Light Theme", "", {} });
        return items;
    }
};

DocShots::DocShots (juce::File folder, std::function<void (int)> onDone)
    : s (std::make_unique<Staging>()), dir (std::move (folder)), done (std::move (onDone))
{
    startTimer (30);
}

DocShots::~DocShots() = default;

void DocShots::timerCallback()
{
    s->process (3);   // 30 ms of audio per 30 ms tick, so the meters and the compressor history move as in the app
    for (auto* v : s->strips) v->tick();
    for (auto* v : s->buses)  v->tick();
    if (ticks == kTicks - 25)
        s->engine.getSoundboard().trigger (0);   // Applause, playing when the shots are taken
    if (++ticks < kTicks)
        return;

    stopTimer();
    done (renderAll() ? 0 : 1);
}

bool DocShots::renderAll()
{
    bool ok = dir.createDirectory().wasOk();
    const bool wasDark = Theme::isDark();
    auto applyTheme = [] (bool dark)
    {
        Theme::setDark (dark);
        if (auto* laf = dynamic_cast<OpenMixLookAndFeel*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
            laf->applyPalette();
    };

    applyTheme (true);
    s->hero.sendLookAndFeelChange();
    ok = writePng (s->hero, dir.getChildFile ("openmix-desk.png")) && ok;

    {   // Ctrl+K over the desk, as it opens in the app
        CommandPalette palette (s->paletteItems(), {});
        s->hero.addAndMakeVisible (palette);
        palette.setBounds (s->hero.getLocalBounds());
        ok = writePng (s->hero, dir.getChildFile ("command-palette.png")) && ok;
        s->hero.removeChildComponent (&palette);
    }

    for (auto [panel, name] : { std::pair<juce::Component*, const char*> { s->comp.get(), "editor-compressor.png" },
                                { s->eq.get(), "editor-eq.png" }, { s->denoise.get(), "editor-noise-removal.png" },
                                { s->soundboard.get(), "soundboard.png" } })
        ok = writePng (*panel, dir.getChildFile (name)) && ok;

    {   // the Console & UI tab: no PIN, address or folder paths on it
        SettingsPanel settings (s->engine, SettingsPanel::Callbacks {}, false, juce::String(), SettingsPanel::Tab::Console);
        settings.setSize (SettingsPanel::preferredWidth, SettingsPanel::preferredHeight);
        ok = writePng (settings, dir.getChildFile ("settings.png")) && ok;
    }

    applyTheme (false);
    s->hero.removeChildComponent (s->statusBar.get());
    s->hero.removeChildComponent (s->statusDisplay.get());
    s->buildStatusBar();   // takes its colours when built
    s->hero.sendLookAndFeelChange();
    for (auto* v : s->strips) v->tick();
    for (auto* v : s->buses)  v->tick();
    ok = writePng (s->hero, dir.getChildFile ("openmix-desk-light.png")) && ok;

    applyTheme (wasDark);
    return ok;
}
