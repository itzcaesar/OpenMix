#include <JuceHeader.h>
#include "app/MainComponent.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"
#include "engine/PluginScanner.h"
#include "engine/BuiltInPlugins.h"
#include "ui/SidebarPanels.h"
#include "engine/PluginSandbox.h"
#include "app/AppSettings.h"
#include "ui/TrayIcon.h"
#include "ui/StripView.h"
#include "ui/WindowsAppsPanel.h"
#include "ui/BusView.h"
#include "ui/Widgets.h"
#include "ui/SoundboardPanel.h"
#include "ui/MediaPlayerPanel.h"
#include "ui/Panels.h"
#include "ui/AudioHealthPanel.h"
#include "ui/BuiltInControlsPanel.h"
#include "ui/RoutingPanel.h"
#include "ui/DeskEvents.h"
#include "app/DocShots.h"

// Windows 11 rounded window corners (DWM). Declared here to keep <windows.h> out of this file.
#pragma comment (lib, "dwmapi.lib")
extern "C" __declspec (dllimport) long __stdcall DwmSetWindowAttribute (void* hwnd, unsigned long attribute, const void* value, unsigned long size);

static bool isScanChild()
{
    return juce::JUCEApplicationBase::getCommandLineParameters().contains (PluginScanner::childFlag);
}

static bool isProbeChild()
{
    return juce::JUCEApplicationBase::getCommandLineParameters().contains (PluginScanner::probeFlag);
}

static bool isPluginAudioWorker()
{
    return juce::JUCEApplicationBase::getCommandLineParameters().contains (PluginSandbox::workerFlag);
}

// Dev aid: OpenMix.exe --ui-snapshot <folder> draws three strips and three buses offscreen in
// both themes and writes desk-dark.png / desk-light.png there. It uses its own MixerEngine with
// no audio device, and opens no window, tray icon, remote server or session.
static constexpr const char* uiSnapshotFlag = "--ui-snapshot";

static bool isUiSnapshot()
{
    return juce::JUCEApplicationBase::getCommandLineParameters().contains (uiSnapshotFlag);
}

static bool isDocShots()
{
    return juce::JUCEApplicationBase::getCommandLineParameters().contains (DocShots::flag);
}

class UiSnapshot : private juce::Timer
{
public:
    UiSnapshot (juce::File folder, std::function<void (int)> onDone)
        : dir (std::move (folder)), done (std::move (onDone))
    {
        const char* stripNames[] { "Mic", scaleMatrix ? "Background music and stream requests" : "Music", "Game" };
        const int stripColours[] { 1, 2, 3 };
        for (int i = 0; i < 3; ++i)
        {
            const int s = engine.getStrip (i).active.load() ? i : engine.addStrip();
            if (s < 0)
                continue;
            auto& st = engine.getStrip (s);
            st.name = stripNames[i];
            st.colour = stripColours[i];
            stripIdx.push_back (s);
        }
        auto& mic = engine.getStrip (stripIdx.front());
        mic.fx.denoiseOn.store (true); mic.fx.gateOn.store (true); mic.fx.eqOn.store (true);
        mic.fx.compOn.store (true);    mic.fx.hpfOn.store (true);  mic.busOn[0].store (true);
        if (stripIdx.size() > 1)
        {
            struct PreviewSource final : ExternalSource { bool isHealthy() const override { return true; } };
            auto& music = engine.getStrip (stripIdx[1]);
            music.setAppCapture (*music.addApp ("Spotify.exe", -6.0f), std::make_unique<PreviewSource>());
            music.setAppCapture (*music.addApp ("Discord.exe", -2.5f, true), std::make_unique<PreviewSource>());
            // Illustrate active, idle and waiting captures without opening Windows audio.
            std::array<float, 480> block {};
            const float* channels[] { block.data(), block.data() };
            block.fill (0.125f);
            music.findApp ("Spotify.exe")->capture()->bridge.write (channels, 2, 480, 48000);
            block.fill (0.0f);
            music.findApp ("Discord.exe")->capture()->bridge.write (channels, 2, 480, 48000, true);
            music.addApp ("chrome.exe");  // waiting for the app
            music.appOutputDeviceId = "preview";
            music.appOutputDeviceName = "Virtual Cable";
            music.sourceType.store ((int) SourceType::App);
        }
        if (stripIdx.size() >= 3)
        {
            engine.getStrip (stripIdx[1]).mute.store (true);
            engine.getStrip (stripIdx[2]).solo.store (true);
        }
        for (int b : { 0, 3, 4 })
        {
            if (! engine.getBus (b).active.load())
                engine.addBus (b, omx::isVirtualBusSlot (b));
            busIdx.push_back (b);
        }

        // Exercise full, odd and empty processor grids without writing user settings.
        using namespace ProcessorVisibility;
        mic.viewMask = 0;
        engine.getStrip (stripIdx[1]).viewMask = highPass | key (Processor::Denoise) | key (Processor::Gate) | key (Processor::DeEss);
        if (stripIdx.size() >= 3) engine.getStrip (stripIdx[2]).viewMask = stripControls;
        engine.getBus (0).viewMask = 0;
        engine.getBus (3).viewMask = key (Processor::Comp);
        engine.getBus (4).viewMask = busKeys | pad | busLoudness;
        engine.setRouteProtected (stripIdx[1], 3, true);
        engine.setBusFeed (4, 3, true);
        for (int s : stripIdx)
            desk.addAndMakeVisible (strips.add (new StripView (engine, s)));
        for (int b : busIdx)
            desk.addAndMakeVisible (buses.add (new BusView (engine, b)));
        layoutDesk (false);

        startTimer (30);   // let the meters pick up some level first
    }

private:
    // Second sheet: the sidebar's two tabs, two processor popups and a menu. Rebuilt per theme,
    // as the app builds a popup when it opens (some controls take their colours at construction).
    void buildSheet()
    {
        for (auto* c : std::initializer_list<juce::Component*> { soundboard.get(), media.get(), comp.get(), denoise.get(), eq.get() })
            if (c != nullptr)
                sheet.removeChildComponent (c);
        auto& mic = engine.getStrip (stripIdx.front());
        soundboard = std::make_unique<SoundboardPanel> (engine);
        media = std::make_unique<MediaPlayerPanel> (engine);
        comp = std::make_unique<ProcessorPanel> (engine, mic.fx, Processor::Comp, stripIdx.front());
        denoise = std::make_unique<ProcessorPanel> (engine, mic.fx, Processor::Denoise, stripIdx.front());
        soundboard->setBounds (8, 8, 300, juce::jlimit (200, 900, soundboard->preferredHeight (300)));
        media->setBounds (soundboard->getRight() + 12, 8, 320, 700);
        comp->setTopLeftPosition (media->getRight() + 12, 8);
        denoise->setTopLeftPosition (comp->getRight() + 12, 8);
        eq = std::make_unique<ProcessorPanel> (engine, mic.fx, Processor::Eq, stripIdx.front());
        eq->setTopLeftPosition (comp->getX(), juce::jmax (comp->getBottom(), denoise->getBottom()) + 16);
        for (auto* c : std::initializer_list<juce::Component*> { soundboard.get(), media.get(), comp.get(), denoise.get(), eq.get(), &menu })
            sheet.addAndMakeVisible (c);
        menu.setBounds (eq->getRight() + 16, eq->getY(), 230, 250);
        iconBrowser = makeIconBrowser (1, nullptr);   // Mic picked
        iconBrowser->setTopLeftPosition (menu.getX(), menu.getBottom() + 16);
        sheet.addAndMakeVisible (*iconBrowser);
        sheet.setSize (juce::jmax (denoise->getRight(), menu.getRight()) + 8,
                       juce::jmax (soundboard->getBottom(), media->getBottom(), iconBrowser->getBottom(), eq->getBottom()) + 8);
    }

    // Third sheet: the processor editors the second one leaves out, in a 3-column grid.
    void buildEditors()
    {
        editors.removeAllChildren();
        auto& mic = engine.getStrip (stripIdx.front());
        const Processor kinds[] { Processor::Gate, Processor::DeEss, Processor::Duck, Processor::Reverb, Processor::Limiter };
        int x = 8, y = 8, rowBottom = 0, right = 0;
        for (size_t i = 0; i < moreEditors.size(); ++i)
        {
            moreEditors[i] = std::make_unique<ProcessorPanel> (engine, mic.fx, kinds[i], stripIdx.front());
            if (i == 3) { x = 8; y = rowBottom + 16; }
            moreEditors[i]->setTopLeftPosition (x, y);
            editors.addAndMakeVisible (*moreEditors[i]);
            x = moreEditors[i]->getRight() + 12;
            rowBottom = juce::jmax (rowBottom, moreEditors[i]->getBottom());
            right = juce::jmax (right, moreEditors[i]->getRight());
        }
        editors.setSize (right + 8, rowBottom + 8);
    }

    // The bottom status bar (with a lost device, a recording and remote chips) and two Settings tabs.
    void buildChrome()
    {
        chrome.removeAllChildren();
        for (auto& s : settings) s.reset();
        statusBar = std::make_unique<StatusBar>();
        statusDisplay = std::make_unique<StatusDisplay>();
        StatusBar::Telemetry tel;
        tel.live = true; tel.cpuPercent = 7; tel.recBadge = "REC 01:24";
        tel.deviceBadge = "Disconnected: Microphone (USB Audio)";
        tel.noteText = "Reconnects when it's back, or click the red badge to restart.";
        statusBar->setTelemetry (tel);
        statusBar->setServices ({ { "Phone", "Web", ":8080", StatusBar::ServiceState::Running },
                                  { "OBS", "OBS", "Ready", StatusBar::ServiceState::Running } });
        StatusDisplay::State audio;
        audio.active = true; audio.driverBadge = "WASAPI"; audio.deviceName = "Speakers (Realtek(R) Audio)";
        audio.rateAndBuf = juce::String::fromUTF8 ("48.0 kHz \xc2\xb7 480"); audio.latency = "20.0 ms"; audio.dropouts = 3;
        statusDisplay->setAudioState (audio);
        const int w = 2 * SettingsPanel::preferredWidth + 12;
        statusBar->setBounds (0, 0, w, 40);
        const int pillW = statusDisplay->idealWidth (580);
        statusDisplay->setBounds (w - 12 - pillW, 7, pillW, 26);
        statusBar->setReservedRight (pillW + 16);
        chrome.addAndMakeVisible (*statusBar);
        chrome.addAndMakeVisible (*statusDisplay);

        using Tab = SettingsPanel::Tab;
        const Tab tabs[] { Tab::Console, Tab::Audio, Tab::General, Tab::Plugins, Tab::Remote, Tab::About };
        for (size_t i = 0; i < settings.size(); ++i)
        {
            settings[i] = std::make_unique<SettingsPanel> (engine, SettingsPanel::Callbacks {}, false, juce::String(), tabs[i]);
            settings[i]->setBounds ((int) (i % 2) * (SettingsPanel::preferredWidth + 12),
                                    52 + (int) (i / 2) * (SettingsPanel::preferredHeight + 12),
                                    SettingsPanel::preferredWidth, SettingsPanel::preferredHeight);
            chrome.addAndMakeVisible (*settings[i]);
        }
        chrome.setSize (w, settings.back()->getBottom());
    }

    void timerCallback() override
    {
        const float lv[] { 0.55f, 0.32f, 0.12f };
        for (size_t i = 0; i < stripIdx.size(); ++i)
        {
            auto& st = engine.getStrip (stripIdx[i]);
            st.peakL.store (lv[i % 3]); st.peakR.store (lv[i % 3] * 0.9f);
            st.rmsL.store (lv[i % 3] * 0.5f); st.rmsR.store (lv[i % 3] * 0.45f);
        }
        std::function<void (juce::Component&)> tickMeters = [&] (juce::Component& c)
        {
            if (auto* m = dynamic_cast<LevelMeter*> (&c))
                m->tick();
            for (auto* ch : c.getChildren())
                tickMeters (*ch);
        };
        tickMeters (desk);
        if (++ticks < 25)
            return;
        stopTimer();

        const bool wasDark = Theme::isDark();
        bool ok = dir.createDirectory().wasOk();
        for (const bool dark : { true, false })
        {
            Theme::setDark (dark);
            if (auto* laf = dynamic_cast<OpenMixLookAndFeel*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
                laf->applyPalette();
            desk.sendLookAndFeelChange();
            buildSheet();
            sheet.sendLookAndFeelChange();
            buildChrome();
            chrome.sendLookAndFeelChange();
            buildEditors();
            editors.sendLookAndFeelChange();
            AudioHealthPanel health (engine, {});
            auto apps = makeWindowsAppsPanel (engine, stripIdx.at (1), {});
            ProcessorVisibility::Group inputs, outputs;
            for (auto* v : strips) inputs.include (v->getCollapsedMask());
            for (auto* v : buses) outputs.include (v->getCollapsedMask());
            BuiltInControlsPanel controls (inputs, outputs);
            SidebarHooks hooks;
            RecorderPanel recorder (engine, hooks);
            recorder.setSize (280, recorder.preferredHeight (280));
            omx::SaturationPlugin saturation;
            std::unique_ptr<juce::AudioProcessorEditor> editor (saturation.createEditor());
            RoutingPanel routing (engine);
            routing.setSize (juce::jmax (540, routing.preferredWidth()), routing.preferredHeight());
            for (auto [shot, name] : { std::pair<juce::Component*, const char*> { &desk, "desk" }, { &sheet, "panels" }, { &chrome, "chrome" },
                                       { &editors, "editors" }, { &health, "health" }, { &routing, "routing" },
                                       { &recorder, "recorder" }, { editor.get(), "saturation" }, { &controls, "controls" }, { apps.get(), "apps" } })
            {
                ok = saveShot (*shot, name, dark, 200) && ok;
            }
            engine.setBusFeed (4, 3, false);
            auto& previewMic = engine.getStrip (stripIdx[0]);
            auto& previewGame = engine.getStrip (stripIdx[2]);
            const auto micType = previewMic.sourceType.exchange ((int) SourceType::Main);
            const auto gameType = previewGame.sourceType.exchange ((int) SourceType::App);
            routing.showPresets (true);
            ok = saveShot (routing, "routing-presets", dark, 200) && ok;
            routing.showPresets (false);
            previewMic.sourceType.store (micType);
            previewGame.sourceType.store (gameType);
            engine.setBusFeed (4, 3, true);
            health.showSignalPaths (true);
            ok = saveShot (health, "signal-paths", dark, 200) && ok;
            engine.getStrip (stripIdx.at (1)).findApp ("Spotify.exe")->capture()->bridge.underruns.fetch_add (1);
            engine.sampleHealthTimeline();
            health.inspect (stripIdx.at (1), -1);
            ok = saveShot (health, "silence", dark, 200) && ok;
            health.showEvents (true);
            ok = saveShot (health, "events", dark, 200) && ok;
            health.runPreflight();
            ok = saveShot (health, "preflight", dark, 200) && ok;
            // Show a live send and a protected bus without opening real endpoints.
            auto& music = engine.getStrip (stripIdx.at (1));
            const auto muted = music.mute.exchange (false);
            const auto solo = engine.getStrip (stripIdx.at (2)).solo.exchange (false);
            const auto send = music.busOn[0].exchange (true);
            routing.showDiagram (true, stripIdx.at (1));
            ok = saveShot (routing, "diagram", dark, 200) && ok;
            music.busOn[0].store (send);
            music.mute.store (muted);
            engine.getStrip (stripIdx.at (2)).solo.store (solo);
            ok = saveShot (*settings[0], "settings", dark, 200) && ok;
            ok = ! settings[0]->searchSettings ("no_match_xyz") && ok;
            ok = settings[0]->searchSettings ("instant replay") && ok;
            ok = saveShot (*settings[0], "search", dark, 200) && ok;
            {
                juce::Component setup;
                setup.setSize (700, 126);
                StatusDisplay selector;
                setup.addAndMakeVisible (selector);
                const auto w = selector.idealWidth (350);
                selector.setBounds (setup.getWidth() - w - 12, 90, w, 26);
                DeskToast notice;
                setup.addChildComponent (notice);
                notice.showDeviceNotice (true, [] {}, { 350, 76 });
                ok = saveShot (setup, "device-setup", dark, 200) && ok;
                selector.setAudioState ({ true, "WASAPI", "Headphones", "48 kHz / 480", "10.0 ms", 0 });
                const auto activeWidth = selector.idealWidth (440);
                selector.setBounds (setup.getWidth() - activeWidth - 12, 90, activeWidth, 26);
                notice.showDeviceNotice (false, [] {}, { 350, 76 });
                ok = saveShot (setup, "split-clocks", dark, 200) && ok;
                notice.dismissDeviceNotice();
                ok = ! notice.isVisible() && ok;
                notice.show ("1 dropout on Music", [] {}, { 350, 76 }, "View events");
                notice.updateMessage ("3 dropouts on Music and 1 more", { 350, 76 });
                ok = notice.showingDropouts() && ok;
                notice.show ("Undo test", [] {}, { 350, 76 });
                notice.show ("Repeated warning", {}, { 350, 76 });
                notice.dismissDeviceNotice();
                ok = notice.hasUndo() && ok;
            }
            if (scaleMatrix)
                for (int percent : { 100, 125, 150 })
                    ok = saveShot (desk, "desk", dark, percent) && ok;
            const int stripMask = strips[1]->getCollapsedMask(), busMask = buses[1]->getCollapsedMask();
            strips[1]->setCollapsedMask (stripMask | StripView::foldedBit);
            buses[1]->setCollapsedMask (busMask | BusView::foldedBit);
            layoutDesk (false);
            ok = strips[1]->isFolded() && ! strips[0]->isFolded() && buses[1]->isFolded() && ! buses[0]->isFolded() && ok;
            desk.highlight = true;
            ok = saveShot (desk, "mixed-fold", dark, 200) && ok;
            desk.highlight = false;
            strips[1]->setCollapsedMask (stripMask);
            buses[1]->setCollapsedMask (busMask);
            layoutDesk (true);
            ok = saveShot (desk, "folded", dark, 200) && ok;
            if (scaleMatrix)
                for (int percent : { 100, 125, 150 })
                    ok = saveShot (desk, "folded", dark, percent) && ok;
            layoutDesk (false);
        }
        Theme::setDark (wasDark);

        {   // every name-plate icon, as drawn in the strip menu
            juce::Image img (juce::Image::ARGB, StripIcons::count * 40, 40, true);
            {
                juce::Graphics g (img);
                g.fillAll (juce::Colour (0xff1c1c21));
                for (int i = 1; i < StripIcons::count; ++i)
                    if (auto d = StripIcons::makeDrawable (i))
                        d->drawWithin (g, juce::Rectangle<float> ((float) i * 40.0f + 4.0f, 4.0f, 32.0f, 32.0f),
                                       juce::RectanglePlacement::centred, 1.0f);
            }
            const auto file = dir.getChildFile ("icons.png");
            file.deleteFile();
            juce::FileOutputStream out (file);
            ok = ok && out.openedOk() && juce::PNGImageFormat().writeImageToStream (img, out);
        }
        done (ok ? 0 : 1);
    }

    juce::File dir;
    std::function<void (int)> done;
    MixerEngine engine;
    const bool scaleMatrix = juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--scale-matrix");

    void layoutDesk (bool folded)
    {
        Theme::setDeskFolded (folded);
        int x = 8;
        for (auto* v : strips)
        {
            const int sw = v->isFolded() ? StripView::foldedWidth (engine) : 124;
            v->setBounds (x, 8, sw, 900);
            v->resized();
            v->repaint();
            x += sw + 6;
        }
        x += 12;
        for (auto* v : buses)
        {
            const int bw = v->isFolded() ? BusView::foldedWidth (engine) : 128;
            v->setBounds (x, 8, bw, 900);
            v->resized();
            v->repaint();
            x += bw + 6;
        }
        desk.setSize (x + 2, 916);
    }

    bool saveShot (juce::Component& shot, const juce::String& name, bool dark, int percent)
    {
        const auto scale = (float) percent / 100.0f;
        juce::Image img (juce::Image::ARGB, (int) std::ceil (shot.getWidth() * scale),
                         (int) std::ceil (shot.getHeight() * scale), true);
        {
            juce::Graphics g (img);
            g.addTransform (juce::AffineTransform::scale (scale));
            g.fillAll (Theme::p().window);
            shot.paintEntireComponent (g, true);
        }
        const auto suffix = percent == 200 ? juce::String() : "-" + juce::String (percent);
        const auto file = dir.getChildFile (name + suffix + (dark ? "-dark.png" : "-light.png"));
        file.deleteFile();
        juce::FileOutputStream out (file);
        return out.openedOk() && juce::PNGImageFormat().writeImageToStream (img, out);
    }

    struct PreviewDesk : juce::Component
    {
        bool highlight = false;
        void paint (juce::Graphics& g) override
        {
            if (! highlight) return;
            DeskEvents::drawGlow (g, getChildComponent (0)->getBounds().toFloat(), DeskEvents::Glow::Source);
            DeskEvents::drawGlow (g, getChildComponent (3)->getBounds().toFloat(), DeskEvents::Glow::Target);
        }
    } desk;
    juce::OwnedArray<StripView> strips;
    juce::OwnedArray<BusView> buses;
    std::vector<int> stripIdx, busIdx;
    int ticks = 0;

    // A popup menu as the look-and-feel draws it (a real PopupMenu needs a desktop window).
    struct MenuSample : juce::Component
    {
        void paint (juce::Graphics& g) override
        {
            auto& laf = getLookAndFeel();
            laf.drawPopupMenuBackground (g, getWidth(), getHeight());
            struct Item { const char* text; bool sep, ticked, sub, hi; const char* key; };
            const Item items[] { { "Rename...", false, false, false, false, "F2" }, { "Colour", false, false, true, false, "" },
                                 { "", true, false, false, false, "" }, { "Show inserts", false, true, false, true, "" },
                                 { "Show sends", false, true, false, false, "" }, { "Compact strip", false, false, false, false, "" },
                                 { "", true, false, false, false, "" }, { "Copy settings", false, false, false, false, "Ctrl+C" },
                                 { "Remove strip", false, false, false, false, "" } };
            int y = 6;
            for (const auto& it : items)
            {
                const int h = it.sep ? 9 : 26;
                laf.drawPopupMenuItem (g, { 0, y, getWidth(), h }, it.sep, true, it.hi, it.ticked, it.sub,
                                       it.text, it.key, nullptr, nullptr);
                y += h;
            }
        }
    };

    juce::Component sheet, chrome, editors;
    std::unique_ptr<StatusBar> statusBar;
    std::unique_ptr<StatusDisplay> statusDisplay;
    std::array<std::unique_ptr<SettingsPanel>, 6> settings;
    std::unique_ptr<SoundboardPanel> soundboard;
    std::unique_ptr<MediaPlayerPanel> media;
    std::unique_ptr<ProcessorPanel> comp, denoise, eq;
    std::array<std::unique_ptr<ProcessorPanel>, 5> moreEditors;
    std::unique_ptr<juce::Component> iconBrowser;
    MenuSample menu;
};

// If OpenMix crashes, leave a stack trace next to the session so the cause can be found.
static void writeCrashReport (void*)
{
    const auto file = AppSettings::getLogFolder()
                          .getChildFile ("crash-" + juce::Time::getCurrentTime().formatted ("%Y-%m-%d_%H-%M-%S") + ".txt");
    file.getParentDirectory().createDirectory();
    file.replaceWithText ("OpenMix " + juce::String (JUCE_APPLICATION_VERSION_STRING) + " crashed.\n\n"
                          + juce::SystemStats::getStackBacktrace());
}

class OpenMixApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }

    // Scanner, probe and audio worker children run next to the main app.
    bool moreThanOneInstanceAllowed() override          { return isScanChild() || isProbeChild() || isPluginAudioWorker() || isUiSnapshot() || isDocShots(); }

    void initialise (const juce::String& commandLine) override
    {
        if ((isUiSnapshot() || isDocShots()) && ! AppSettings::useTemporaryProfile())
        {
            setApplicationReturnValue (1);
            quit();
            return;
        }
        if (isPluginAudioWorker())
        {
            const auto args = juce::StringArray::fromTokens (commandLine, true);
            const int i = args.indexOf (PluginSandbox::workerFlag);
            if (i >= 0 && i + 4 < args.size())
            {
                sandboxWorker = std::make_unique<PluginSandboxWorkerThread> (
                    args[i + 1].unquoted(), args[i + 2].unquoted(), juce::File (args[i + 3].unquoted()),
                    args[i + 4].getIntValue());
                sandboxWorker->startThread (juce::Thread::Priority::highest);
            }
            else
            {
                setApplicationReturnValue (2);
                quit();
            }
            return;
        }

        if (isProbeChild())
        {
            // OpenMix.exe --probe-plugin "<plugin file>"
            const auto args = juce::StringArray::fromTokens (commandLine, true);
            const int i = args.indexOf (PluginScanner::probeFlag);
            setApplicationReturnValue (i >= 0 && i + 1 < args.size()
                                           ? PluginScanner::runChildProbe (args[i + 1].unquoted())
                                           : 2);
            quit();
            return;
        }

        if (isScanChild())
        {
            // OpenMix.exe --scan-plugin "<plugin file>" "<output xml>"
            const auto args = juce::StringArray::fromTokens (commandLine, true);
            const int i = args.indexOf (PluginScanner::childFlag);
            if (i >= 0 && i + 2 < args.size())
            {
                const auto file = args[i + 1].unquoted();
                const auto output = juce::File (args[i + 2].unquoted());
                setApplicationReturnValue (PluginScanner::runChildScan (file, output));
            }
            else
            {
                setApplicationReturnValue (2);
            }
            quit();
            return;
        }

        if (isUiSnapshot())
        {
            const auto args = juce::StringArray::fromTokens (commandLine, true);
            const int i = args.indexOf (uiSnapshotFlag);
            juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);
            uiSnapshot = std::make_unique<UiSnapshot> (juce::File (i >= 0 && i + 1 < args.size() ? args[i + 1].unquoted() : juce::String()),
                                                       [this] (int code) { setApplicationReturnValue (code); quit(); });
            return;
        }

        if (isDocShots())
        {
            const auto args = juce::StringArray::fromTokens (commandLine, true);
            const int i = args.indexOf (DocShots::flag);
            const auto folder = i >= 0 && i + 1 < args.size() ? args[i + 1].unquoted().trim() : juce::String();
            if (folder.isEmpty())   // no folder (or ""): fail rather than write into the current one
            {
                setApplicationReturnValue (1);
                quit();
                return;
            }
            juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);
            // getChildFile keeps an absolute path and resolves a relative one from where it was run.
            docShots = std::make_unique<DocShots> (juce::File::getCurrentWorkingDirectory().getChildFile (folder),
                                                   [this] (int code) { setApplicationReturnValue (code); quit(); });
            return;
        }

        juce::SystemStats::setApplicationCrashHandler (writeCrashReport);
        logger.reset (juce::FileLogger::createDefaultAppLogger ("OpenMix", "openmix.log",
                                                                "OpenMix " + getApplicationVersion() + " started"));
        juce::Logger::setCurrentLogger (logger.get());
        PluginSandbox::cleanupOrphanedConfigs();

        juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

        tray = std::make_unique<TrayIcon>();
        tray->onShow = [this] { showWindow(); };
        tray->onQuit = [this] { systemRequestedQuit(); };

        // Started by Windows at login (--minimized) or set to start in the tray: stay hidden.
        const bool startHidden = commandLine.contains (AppSettings::minimizedFlag) || AppSettings::get().startMinimized();
        mainWindow = std::make_unique<MainWindow> (getApplicationName(), ! startHidden, [this] { windowClosed(); });
        mainWindow->setAlwaysOnTop (AppSettings::get().alwaysOnTop());
    }

    void shutdown() override
    {
        if (sandboxWorker != nullptr)
        {
            sandboxWorker->signalThreadShouldExit();
            sandboxWorker->stopThread (2000);
            sandboxWorker.reset();
        }
        uiSnapshot.reset();
        docShots.reset();
        if (mainWindow != nullptr)
            if (auto* desk = dynamic_cast<MainComponent*> (mainWindow->getContentComponent()))
                desk->saveWorkspace();
        mainWindow.reset();
        tray.reset();
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        juce::Logger::setCurrentLogger (nullptr);
        logger.reset();
    }

    void systemRequestedQuit() override { quit(); }

    void resumed() override
    {
        if (mainWindow != nullptr)
            if (auto* desk = dynamic_cast<MainComponent*> (mainWindow->getContentComponent()))
                desk->audioResumed();
    }

    // A second launch (e.g. from the Start menu while OpenMix sits in the tray) brings it up.
    void anotherInstanceStarted (const juce::String&) override { showWindow(); }

    class MainWindow : public juce::DocumentWindow
    {
    public:
        MainWindow (const juce::String& name, bool visible, std::function<void()> onCloseFn)
            : DocumentWindow (name, Theme::p().window, 0),
              onClose (std::move (onCloseFn))
        {
            // No title bar row: OpenMix's own header carries the name, dragging and the
            // window buttons (see MainComponent).
            setUsingNativeTitleBar (false);
            setTitleBarHeight (0);
            setIcon (TrayIcon::makeIcon (32));
            auto* desk = new MainComponent();
            setContentOwned (desk, true);
            setResizable (true, false);

            // Smallest size that still fits a 1366x768 laptop (taskbar and title bar included).
            setResizeLimits (960, 600, 8000, 5000);

            const auto display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
            const auto area = display != nullptr ? display->userBounds.toNearestInt() : juce::Rectangle<int> (1600, 1000);
            centreWithSize (juce::jmin (1520, area.getWidth() - 24), juce::jmin (968, area.getHeight() - 24));
            desk->restoreWorkspace();
            setVisible (visible);

            if (auto* peer = getPeer())
            {
                // OpenMix draws its own title bar, so ask Windows 11 for its rounded corners
                // (older Windows ignores this).
                const int roundCorners = 2;   // DWMWCP_ROUND
                DwmSetWindowAttribute (peer->getNativeHandle(), 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &roundCorners, sizeof (roundCorners));

                const auto engines = peer->getAvailableRenderingEngines();
                juce::Logger::writeToLog ("Renderer: " + engines[peer->getCurrentRenderingEngine()] + " (of " + engines.joinIntoString (", ") + ")");
            }
        }

        void closeButtonPressed() override
        {
            if (onClose) onClose();
        }

        // JUCE keeps a border round a maximised window without a native title bar, which shows
        // as a gap at the screen edge. Maximised, the content fills the window.
        juce::BorderSize<int> getBorderThickness() const override
        {
            const bool maximised = isFullScreen() || (bool) getProperties().getWithDefault ("maximised", false);
            return maximised ? juce::BorderSize<int>() : DocumentWindow::getBorderThickness();
        }

    private:
        std::function<void()> onClose;
    };

private:
    void windowClosed()
    {
        if (AppSettings::get().closeToTray() && tray != nullptr)
        {
            mainWindow->setVisible (false);
            tray->tellStillRunning();
        }
        else
        {
            systemRequestedQuit();
        }
    }

    void showWindow()
    {
        if (mainWindow == nullptr)
            return;

        mainWindow->setVisible (true);
        mainWindow->setMinimised (false);
        mainWindow->toFront (true);

        // Started hidden: the window never took focus, so give it focus now (for Tab).
        if (auto* content = mainWindow->getContentComponent(); content != nullptr && ! content->hasKeyboardFocus (true))
            content->grabKeyboardFocus();
    }

    OpenMixLookAndFeel lookAndFeel;
    std::unique_ptr<juce::FileLogger> logger;
    std::unique_ptr<TrayIcon> tray;
    std::unique_ptr<MainWindow> mainWindow;
    std::unique_ptr<PluginSandboxWorkerThread> sandboxWorker;
    std::unique_ptr<UiSnapshot> uiSnapshot;
    std::unique_ptr<DocShots> docShots;
};

START_JUCE_APPLICATION (OpenMixApplication)
