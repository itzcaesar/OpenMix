#include "app/MainComponent.h"
#include "ui/DeskEvents.h"
#include "ui/AudioHealthPanel.h"
#include <juce_opengl/juce_opengl.h>
#include "ui/RoutingPanel.h"
#include "ui/SetupWizard.h"
#include "ui/Panels.h"
#include "ui/UpdatePanel.h"
#include "app/Session.h"
#include "app/AppSettings.h"
#include "ui/Theme.h"
#include "ui/OpenMixLookAndFeel.h"
#include "ui/SettingsPanel.h"
#include "ui/TrayIcon.h"
#include "ui/HotkeysPanel.h"
#include "ui/SoundboardBrowser.h"
#include "engine/AppCapture.h"
#include <cstring>
#include <thread>
#include "app/MainComponentHelpers.h"

// For restartApp; declared here to keep <windows.h> out of this file (as Main.cpp does).
extern "C" __declspec (dllimport) unsigned long __stdcall GetCurrentProcessId();

// Windows 11 window corners (DWM): rounded normally, square while maximised.
#pragma comment (lib, "dwmapi.lib")
extern "C" __declspec (dllimport) long __stdcall DwmSetWindowAttribute (void* hwnd, unsigned long attribute, const void* value, unsigned long size);

static void setRoundCorners (juce::Component& window, bool round)
{
    if (auto* peer = window.getPeer())
    {
        const int preference = round ? 2 : 1;   // DWMWCP_ROUND : DWMWCP_DONOTROUND
        DwmSetWindowAttribute (peer->getNativeHandle(), 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &preference, sizeof (preference));
    }
}

//==============================================================================
// MainComponent

MainComponent::MainComponent()
{
    const auto session = Session::load();
    const bool firstRun = session == nullptr;

    if (session != nullptr)
        Theme::setDark (session->getStringAttribute ("theme", "dark") != "light");

    // Appearance & typography preferences (AppSettings).
    Theme::setDeskFolded (AppSettings::get().deskFolded());
    Fonts::setModernFontEnabled (AppSettings::get().modernFont());
    Fonts::setSmoothAntiAliasing (AppSettings::get().smoothFontAA());
    applyTheme();

    engine.setPluginSandboxEnabled (AppSettings::get().pluginSandboxEnabled());
    engine.setLowLatencyExternalIo (AppSettings::get().lowLatencyExternalIo());
    engine.start (session != nullptr ? session->getChildByName ("DEVICESETUP") : nullptr);

    // Crash guard: this marker exists only while plugins are being restored. If it's still
    // there at startup, a plugin crashed OpenMix last time, so start without plugins.
    const auto sessionFile = Session::getFile();
    engine.openEventHistory (sessionFile.getSiblingFile ("audio-events.xml"));
    const auto restoreMarker = sessionFile.getSiblingFile ("restoring-plugins.lock");
    bool safeMode = false;

    if (session != nullptr)
    {
        safeMode = restoreMarker.existsAsFile();
        restoredSafely = ! safeMode;
        if (safeMode)
            sessionFile.copyFileTo (sessionFile.getSiblingFile ("session-before-crash.xml"));

        sessionFile.getParentDirectory().createDirectory();
        restoreMarker.create();
        Session::apply (*session, engine, ! safeMode);
        restoreMarker.deleteFile();

        // First launch after adding the temporary reserved virtual-cable strip: show it unless the
        // user has already saved a session that knows about it (and could have chosen to hide it).
        if (! session->getBoolAttribute ("virtualCableMigrated", false))
            engine.setVirtualCableStripActive (true);
    }

    if (safeMode)
        juce::MessageManager::callAsync ([backup = sessionFile.getSiblingFile ("session-before-crash.xml")]
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Started without plugins",
                "OpenMix closed unexpectedly while loading your plugins last time, so it started without them.\n\n"
                "Your previous setup, with plugins, is saved here:\n" + backup.getFullPathName()
                + "\n\nAdd plugins back one at a time to find the one that crashes.");
        });

    if (firstRun)
        for (int s = 0; s < kNumUserStrips; ++s)
            engine.setStripSourceNone (s);

    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    // The window itself holds focus at start (no ring), so the first Tab has somewhere to
    // start from; keyPressed() then moves it to the first control.
    setWantsKeyboardFocus (true);
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
    {
        if (safe != nullptr && safe->isShowing())
            safe->grabKeyboardFocus();
    });

    statusDisplay.onClick = [this] { showAudioSettings(); };
    addAndMakeVisible (statusDisplay);
    statusBar.onEngineClicked = [this] { showAudioSettings(); };
    statusBar.onCpuClicked = [this] { showAudioHealth(); };
    statusBar.onDeviceClicked = [this]
    {
        restartAudioEngine (true);
        engine.maintainSources();
        for (auto& s : console->strips) s->refreshDevice();
        for (auto& b : console->buses)  b->refreshDevice();
        updateStatus();
    };
    statusBar.onLockClicked = [this]
    {
        AppSettings::get().setLockControls (false);
        applyLock();
        showNote ("Controls unlocked");
    };
    statusBar.onServiceClicked = [this] (const juce::String& id, juce::Rectangle<int> chipBounds)
    {
        if (id == "Phone")
        {
            const int port = remoteServer.isRunning() ? remoteServer.getPort() : AppSettings::get().wsPort();
            const auto urls = RemoteServer::getReachableUrls (port);
            auto panel = std::make_unique<PhoneRemotePanel> (
                urls, remoteServer.isRunning(), port,
                [this] { showSettings (SettingsPanel::Tab::Remote); });
            juce::CallOutBox::launchAsynchronously (std::move (panel), getLocalArea (&statusBar, chipBounds), this);
        }
        else
        {
            showSettings (SettingsPanel::Tab::Remote);
        }
    };

    // Window buttons (the header is the window's title bar).
    minimiseDot.onClick = [this] { if (auto* w = window()) w->setMinimised (true); };
    maximiseDot.onClick = [this] { toggleMaximised(); };
    closeDot.onClick = [this] { if (auto* w = window()) w->closeButtonPressed(); };
    for (auto* d : { &minimiseDot, &maximiseDot, &closeDot })
        addAndMakeVisible (*d);

    // Menu bar: Mixer / View / Setup, framed toolbar menu pills with chevrons.
    for (auto* b : { &mixerMenuButton, &viewMenuButton, &setupMenuButton })
    {
        b->getProperties().set ("menubar", true);
        makeClickable (*b);
        addAndMakeVisible (*b);
    }
    mixerMenuButton.setTooltip ("Add strips and buses, scenes, hotkeys.");
    mixerMenuButton.onClick = [this] { showMixerMenu(); };
    viewMenuButton.setTooltip ("Soundboard, light or dark theme, fold the desk.");
    viewMenuButton.onClick = [this] { showViewMenu(); };
    setupMenuButton.setTooltip ("Audio device, settings, hotkeys, recordings folder.");
    setupMenuButton.onClick = [this] { showSetupMenu(); };

    // Scene stepper: previous / picker / next, Store (update the current scene), New.
    scenePrevButton.setTitle ("Previous scene");
    scenePrevButton.setTooltip ("Switch to the previous scene.");
    scenePrevButton.onClick = [this] { stepScene (-1); };
    sceneNextButton.setTitle ("Next scene");
    sceneNextButton.setTooltip ("Switch to the next scene.");
    sceneNextButton.onClick = [this] { stepScene (1); };
    sceneStoreButton.setTooltip ("Store the current mix into the selected scene.");
    sceneStoreButton.onClick = [this] { saveScene (engine.currentScene); };
    sceneNewButton.setTooltip ("Save the current mix as a new scene.");
    sceneNewButton.onClick = [this] { saveScene (-1); };
    for (auto* b : { &scenePrevButton, &sceneNextButton, &sceneStoreButton, &sceneNewButton })
    {
        makeClickable (*b);
        addAndMakeVisible (*b);
    }

    // Bottom status bar: device / rate / buffer / engine CPU / LIVE.
    addAndMakeVisible (statusBar);

    console = std::make_unique<ConsoleContent> (engine);
    console->onSizeChanged = [this] { if (! getBounds().isEmpty()) resized(); };
    consoleView.setViewedComponent (console.get(), false);
    applyLock();
    juce::Desktop::getInstance().addFocusChangeListener (this);
    StripView::onPasteStep = [this] (const juce::Array<int>& strips, bool) { history.offer (captureMixText (strips)); };

    // Desk-wide hooks: routing glow on hover, the Undo toast, the value bubble.
    addChildComponent (toast);
    addChildComponent (bubble);
    addChildComponent (hint);
    DeskEvents::repaintDesk = [this] { console->repaint(); };
    DeskEvents::inspect = [this] (int strip, int bus)
    {
        showAudioHealth();
        if (auto* panel = dynamic_cast<AudioHealthPanel*> (healthWindow->getContentComponent()))
            panel->inspect (strip, bus);
    };
    DeskEvents::toast = [this] (const juce::String& text, std::function<void()> undo)
    {
        if (! undo && toast.hasUndo())
        {
            if (note != text || juce::Time::getMillisecondCounter() >= noteUntilMs) showNote (text);
            return;
        }
        toast.show (text, std::move (undo), { getWidth() / 2, statusBar.getY() - 10 });
    };
    DeskEvents::valueBubble = [this] (juce::Component&, const juce::String& text)
    {
        if (text.isEmpty())
            bubble.setVisible (false);
        else
            bubble.show (text, getLocalPoint (nullptr, juce::Desktop::getMousePosition()));
    };
    if (firstRun && ! AppSettings::get().setupWizardCompleted())
        juce::Timer::callAfterDelay (600, [safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe != nullptr)
                safe->showSetupWizard();
        });
    else if (AppSettings::get().floatingValue ("hintsShown") != "1")
        juce::Timer::callAfterDelay (1500, [safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe != nullptr)
                safe->showFirstRunHints();
        });
    consoleView.setScrollBarsShown (false, false, true, true);
    consoleView.setScrollBarThickness (0);
    addAndMakeVisible (consoleView);

    engine.getDeviceManager().addChangeListener (this);
    engine.getScanner().addChangeListener (this);
    engine.getScanner().startScan();   // background, crash-safe; only new or changed plugins

    // Talkback: on while the button is held (or the Talkback hotkey).
    makeLamp (talkButton, "solokey");
    talkButton.setClickingTogglesState (false);
    talkButton.setTitle ("Talkback");
    talkButton.setTooltip ("Hold to talk to the buses picked in each bus's menu (Talkback goes to this bus). "
                           "The talkback mic is set in a strip's menu.");
    talkButton.onStateChange = [this]
    {
        const bool down = talkButton.isDown();
        if (down != talkHeld)
        {
            talkHeld = down;
            engine.talkbackOn.store (down);
        }
        talkButton.setToggleState (engine.talkbackOn.load(), juce::dontSendNotification);
    };
    addChildComponent (talkButton);
    talkButton.setVisible (engine.talkbackStrip.load() >= 0);

    // Creator tools in the header
    makeLamp (recordButton, "mute");
    recordButton.setClickingTogglesState (false);
    recordButton.onClick = [this] { toggleRecording(); };
    recordButton.onSecondary = [this] { showRecordMenu(); };
    addAndMakeVisible (recordButton);

    recordMenuButton.setTitle ("Recording options");
    recordMenuButton.setTooltip ("What to record, the replay buffer, and the recordings folder.");
    recordMenuButton.onClick = [this] { showRecordMenu(); };
    addAndMakeVisible (recordMenuButton);

    replayButton.onClick = [this] { saveReplay(); };
    makeClickable (replayButton);
    addAndMakeVisible (replayButton);

    makeLamp (soundboardButton, "key");
    soundboardButton.setClickingTogglesState (false);
    soundboardButton.setButtonText ("Sidebar");
    soundboardButton.setTitle ("Show the sidebar");
    soundboardButton.setTooltip ("Show or hide the sidebar on the right (Ctrl+B): the soundboard, eight pads you can play into any bus.");
    soundboardButton.onClick = [this] { setSidebarShown (! sidebarView.isVisible()); };
    addAndMakeVisible (soundboardButton);

    makeLamp (foldButton, "key");
    foldButton.setClickingTogglesState (false);
    foldButton.setTitle ("Fold the desk");
    foldButton.setTooltip ("Fold every strip and bus down to its fader, meter, name and mute (Ctrl+Shift+F). Click again to unfold.");
    foldButton.onClick = [this] { setDeskFolded (! Theme::isDeskFolded()); };
    foldButton.setToggleState (Theme::isDeskFolded(), juce::dontSendNotification);

    // Floating windows left open last time come back.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
    {
        if (safe == nullptr)
            return;
        if (AppSettings::get().floatingValue ("mini_open") == "1")   safe->setFloatingShown (FloatingMetersView::Kind::Mini, true);
        if (AppSettings::get().floatingValue ("meters_open") == "1") safe->setFloatingShown (FloatingMetersView::Kind::BigMeters, true);
    });
    addAndMakeVisible (foldButton);
    console->soundboard.onChanged = [this] { Session::save (engine); };
    console->soundboard.onOpenBrowser = [this] (int pad, int page) { showSoundboardBrowser (pad, page); };
    console->soundboard.onDropMediaTrack = [this] (const juce::String& trackId, int padIndex)
    {
        auto& mp = engine.getMediaPlayer();
        if (const auto tr = mp.getTrack (trackId))
        {
            juce::String err;
            if (mp.sendSliceToSoundboard (trackId, MediaPlayer::effectiveTrimStart (*tr),
                                          MediaPlayer::effectiveTrimEnd (*tr),
                                          engine.getSoundboard(), padIndex, err))
            {
                console->soundboard.refresh();
                Session::save (engine);
            }
            else if (err.isNotEmpty())
            {
                showNote (err);
            }
        }
    };
    mediaPanel = std::make_unique<MediaPlayerPanel> (engine);
    mediaPanel->onChanged = [this] { Session::save (engine); };
    mediaPanel->onSoundboardModified = [this] { console->soundboard.refresh(); Session::save (engine); };
    engine.getMediaPlayer().onError = [this] (const juce::String& msg) { showNote (msg); };
    miniMediaBar = std::make_unique<MiniNowPlayingBar> (engine, [this] { sidebarView.setActiveTab (1); });

    sidebarView.setViewedComponent (&sidebar, false);
    sidebarView.setScrollBarsShown (false, false, true, false);
    sidebarView.setScrollBarThickness (0);
    sidebarView.setMediaContent (mediaPanel.get(), miniMediaBar.get());
    sidebarView.isMediaPlayingFn = [this] { return engine.getMediaPlayer().isPlaying(); };
    sidebarView.onTabChanged = [this] (int tab)
    {
        AppSettings::get().setFloatingValue ("sidebar_tab", juce::String (tab));
        resized();
    };
    sidebarView.onWidthChanged = [this] { resized(); };
    sidebarView.setActiveTab (AppSettings::get().floatingValue ("sidebar_tab").getIntValue());
    addChildComponent (sidebarView);
    // Sidebar sections. The soundboard and scenes show at first; right-click a title for the rest.
    sidebarHooks.recallScene = [this] (int i) { recallScene (i); };
    sidebarHooks.storeScene  = [this] (int i) { saveScene (i); };
    sidebarHooks.renameScene = [this] (int i) { renameScene (i); };
    sidebarHooks.deleteScene = [this] (int i) { deleteScene (i); };
    sidebarHooks.newScene    = [this] { saveScene (-1); };
    sidebarHooks.moveScene   = [this] (int from, int to) { moveScene (from, to); };
    sidebarHooks.addMarker = [this] (const juce::String& label) { return addRecordingMarker (label); };
    sidebarHooks.toggleRecording = [this] { toggleRecording(); };
    sidebarHooks.showRecordMenu  = [this] { showRecordMenu(); };
    sidebarHooks.saveReplay  = [this] { saveReplay(); };
    sidebarHooks.openSoundboardBrowser = [this] { showSoundboardBrowser (-1, console->soundboard.getPage()); };
    sidebarHooks.onSoundboardChanged   = [this] { console->soundboard.refresh(); Session::save (engine); };
    sidebarHooks.analysisFor = [this] (int b) -> std::shared_ptr<BusAnalysis>
    {
        return juce::isPositiveAndBelow (b, kNumBuses) ? console->buses[(size_t) b]->getAnalysis() : nullptr;
    };
    sidebarHooks.giveAppAStrip = [this] (const juce::String& exe) { giveAppAStrip (exe); };
    sidebarHooks.editHotkeys = [this] { showHotkeys(); };
    sidebarHooks.stripNames  = [this] { return stripNames(); };
    sidebarHooks.sceneNames  = [this] { return sceneNames(); };

    // Migrate default sidebar from Scenes to Soundboard Browser once for existing users.
    if (AppSettings::get().floatingValue ("sidebar_v2_browser").isEmpty())
    {
        AppSettings::get().setFloatingValue ("sidebar_v2_browser", "1");
        const auto prevShown = AppSettings::get().floatingValue ("sidebar_shown");
        if (prevShown == "soundboard,scenes" || prevShown == "scenes")
            AppSettings::get().setFloatingValue ("sidebar_shown", prevShown == "scenes" ? "browser" : "soundboard,browser");
    }

    sidebar.onLayoutChanged = [this] { resized(); };
    console->soundboard.setSidebarMode (true);
    sidebar.addSection ("soundboard", "Soundboard", console->soundboard,
                        [this] (int w) { return console->soundboard.preferredHeight (w); }, AppSettings::get().soundboardShown());
    auto addPanel = [this] (const char* id, const char* title, std::unique_ptr<SidebarPanel> p, bool shown)
    {
        p->onHeightChanged = [this] { resized(); };
        auto* raw = p.get();
        sidebar.addSection (id, title, *raw, [raw] (int w) { return raw->preferredHeight (w); }, shown);
        sidebarPanels.push_back (std::move (p));
    };
    addPanel ("browser",  "Soundboard browser", std::make_unique<SoundboardBrowserPanel> (engine, sidebarHooks), true);
    addPanel ("scenes",   "Scenes",             std::make_unique<ScenesPanel>            (engine, sidebarHooks), false);
    addPanel ("recorder", "Recorder",       std::make_unique<RecorderPanel>    (engine, sidebarHooks), false);
    addPanel ("routing",  "Routing",        std::make_unique<RoutingGrid>      (engine, sidebarHooks), false);
    addPanel ("loudness", "Loudness",       std::make_unique<LoudnessPanel>    (engine, sidebarHooks), false);
    addPanel ("miccheck", "Mic check",      std::make_unique<MicCheckPanel>    (engine, sidebarHooks), false);
    addPanel ("apps",     "Apps",           std::make_unique<AppsPanel>        (engine, sidebarHooks), false);
    addPanel ("notes",    "Notes",          std::make_unique<NotesPanel>       (engine, sidebarHooks), false);
    addPanel ("hotkeys",  "Hotkeys",        std::make_unique<HotkeysPanelSide> (engine, sidebarHooks, hotkeys), false);
    setGpuRendering (AppSettings::get().floatingValue ("gpu") != "0");

    makeLamp (updateButton, "accent");
    updateButton.setToggleState (true, juce::dontSendNotification);
    updateButton.setClickingTogglesState (false);
    updateButton.onClick = [this] { showUpdateDialog(); };
    addChildComponent (updateButton);
    updater.onUpdateAvailable = [this] (const UpdateReleaseInfo& info)
    {
        latestUpdate = info;
        updateButton.setButtonText ("Update: " + info.version);
        updateButton.setTooltip ("OpenMix " + info.version + " is available. Click to view release notes and install.");
        if (! updateButton.isVisible())
            showNote ("OpenMix " + info.version + " is available. Click Update in the top bar to install.");
        updateButton.setVisible (true);
        if (auto* sp = dynamic_cast<SettingsPanel*> (settingsPanelRef.getComponent()))
            sp->setUpdateStatus ("Update " + info.version + " is ready to install.", true, info.version);
        resized();
    };
    updater.onCheckFinished = [this] (bool hasUpdate, const UpdateReleaseInfo& info, const juce::String& error)
    {
        auto* sp = dynamic_cast<SettingsPanel*> (settingsPanelRef.getComponent());
        if (error.isNotEmpty())
        {
            if (sp != nullptr)
                sp->setUpdateStatus (error, latestUpdate.isValid(), latestUpdate.version);
            else
                showNote ("Update check failed: " + error);
            return;
        }
        if (! hasUpdate)
        {
            const auto msg = "Up to date (v" + juce::String (JUCE_APPLICATION_VERSION_STRING)
                           + (info.version.isNotEmpty() ? ", latest " + info.version : "") + ").";
            if (sp != nullptr)
                sp->setUpdateStatus (msg, false, {});
            else
                showNote (msg);
        }
    };
    if (AppSettings::get().checkForUpdates())
        updater.checkInBackground (false);

    remoteServer.onRecord = [this] (bool on) { if (on != engine.getRecorder().isRecording()) toggleRecording(); };
    remoteServer.onMarker = [this] (RemoteServer::ReplayResult done) { addRecordingMarker ({}, std::move (done)); };
    remoteServer.onSaveReplay = [this] (RemoteServer::ReplayResult done) { saveReplay (std::move (done)); };
    remoteServer.onRecallScene = [this] (int index) { recallScene (index); };
    applyRemote();

    obsClient.onStatusChanged = [this]
    {
        updateStatus();
    };
    obsClient.onStreamStateChanged = [this] (bool streaming)
    {
        if (! AppSettings::get().obsAutoDmca())
            return;
        auto& mp = engine.getMediaPlayer();
        if (streaming)
        {
            if (! obsStreamOverrodeDmca)
            {
                dmcaBeforeObsStream = mp.dmcaSafe.load();
                obsStreamOverrodeDmca = true;
            }
            if (! mp.dmcaSafe.load())
            {
                mp.dmcaSafe.store (true);
                if (mediaPanel != nullptr) mediaPanel->refresh();
                showNote ("OBS live: DMCA Safe enabled on virtual B buses");
            }
        }
        else if (obsStreamOverrodeDmca)
        {
            obsStreamOverrodeDmca = false;
            mp.dmcaSafe.store (dmcaBeforeObsStream);
            if (mediaPanel != nullptr) mediaPanel->refresh();
            showNote (dmcaBeforeObsStream ? "OBS stream stopped" : "OBS stream stopped: DMCA Safe restored off");
        }
    };
    obsClient.onObsSceneChanged = [this] (const juce::String& sceneName)
    {
        if (! AppSettings::get().obsSyncScenes())
            return;
        for (int i = 0; i < (int) engine.scenes.size(); ++i)
        {
            if (engine.scenes[(size_t) i].name.equalsIgnoreCase (sceneName) && engine.currentScene != i)
            {
                recallScene (i);
                break;
            }
        }
    };
    applyObs();

    // Scenes and global hotkeys
    sceneButton.setTooltip ("Scenes: saved mixes (levels, mutes, sends, processing) you can switch between.");
    sceneButton.onClick = [this] { showSceneMenu(); };
    addAndMakeVisible (sceneButton);
    updateSceneButton();

    mediaKeys.onCommand = [this] (WindowsMediaKeys::Command cmd) { handleMediaTransport (cmd); };
    hotkeys.onAction = [this] (const GlobalHotkeys::Binding& b, bool down) { handleHotkey (b, down); };
    hotkeys.onMediaKey = [this] (GlobalHotkeys::MediaKey mk)
    {
        using C = WindowsMediaKeys::Command;
        switch (mk)
        {
            case GlobalHotkeys::MediaKey::PlayPause:
                handleMediaTransport (engine.getMediaPlayer().isPlaying() ? C::Pause : C::Play);
                break;
            case GlobalHotkeys::MediaKey::Next: handleMediaTransport (C::Next); break;
            case GlobalHotkeys::MediaKey::Prev: handleMediaTransport (C::Previous); break;
            case GlobalHotkeys::MediaKey::Stop: handleMediaTransport (C::Stop); break;
        }
    };
    hotkeys.load();
    applyMediaKeys();
    applyReplaySettings();
    updateRecordButton();

    changeListenerCallback (&engine.getDeviceManager());
    startTimerHz (30);

    setSize (1520, 968);
}

MainComponent::~MainComponent()
{
    setGpuRendering (false);   // before anything it paints goes away
    juce::Desktop::getInstance().removeFocusChangeListener (this);
    StripView::onPasteStep = nullptr;
    DeskEvents::repaintDesk = nullptr;
    DeskEvents::toast = nullptr;
    DeskEvents::inspect = nullptr;
    DeskEvents::setHover (-1, -1);
    DeskEvents::litStrips = DeskEvents::litBuses = 0;
    DeskEvents::valueBubble = nullptr;
    engine.getRecorder().stop();
    stopTimer();
    engine.getScanner().removeChangeListener (this);
    engine.getDeviceManager().removeChangeListener (this);
    Session::save (engine);
    Session::flush();
    engine.saveEventHistory (true);
    auto* device = engine.getDeviceManager().getCurrentAudioDevice();
    if (restoredSafely && device != nullptr && device->isPlaying() && ! engine.mainCallbackStalled()
        && Session::takeError().isEmpty()
        && ! Session::saveWorkingSession (Session::getFile(), Session::getWorkingFolder(), juce::Time::getCurrentTime()))
        juce::Logger::writeToLog ("Could not save the working session backup.");

    // Close plugin editors and floating dialogs before the engine (and the plugins) go away.
    if (setupWizardWindow != nullptr)
        delete setupWizardWindow.getComponent();
    if (soundboardBrowserWindow != nullptr)
        delete soundboardBrowserWindow.getComponent();
    consoleView.setViewedComponent (nullptr, false);
    console.reset();
}

//==============================================================================

void MainComponent::applyTheme()
{
    if (auto* laf = dynamic_cast<OpenMixLookAndFeel*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
        laf->applyPalette();

    if (auto* window = dynamic_cast<juce::DocumentWindow*> (getTopLevelComponent()))
    {
        window->setBackgroundColour (Theme::p().window);
        window->repaint();
    }

    if (setupWizardWindow != nullptr)
    {
        setupWizardWindow->setBackgroundColour (Theme::p().window);
        setupWizardWindow->sendLookAndFeelChange();
    }
    if (soundboardBrowserWindow != nullptr)
    {
        soundboardBrowserWindow->setBackgroundColour (Theme::p().window);
        soundboardBrowserWindow->sendLookAndFeelChange();
        soundboardBrowserWindow->repaint();
    }

    if (healthWindow != nullptr)
    {
        healthWindow->setBackgroundColour (Theme::p().window);
        healthWindow->sendLookAndFeelChange();
        healthWindow->repaint();
    }

    for (auto* ref : { settingsPanelRef.getComponent(), routingPanelRef.getComponent() })
    {
        if (ref != nullptr)
        {
            if (auto* dlg = ref->findParentComponentOfClass<juce::DialogWindow>())
            {
                dlg->setBackgroundColour (Theme::p().window);
                dlg->sendLookAndFeelChange();
                dlg->repaint();
            }
        }
    }

    sendLookAndFeelChange();
    repaint();
}

void MainComponent::toggleTheme()
{
    Theme::setDark (! Theme::isDark());
    applyTheme();
    Session::save (engine);
}

void MainComponent::showSettings (SettingsPanel::Tab initialTab)
{
    if (auto* existing = settingsPanelRef.getComponent())
    {
        if (auto* sp = dynamic_cast<SettingsPanel*> (existing))
            sp->selectTab (initialTab);
        if (auto* dlg = existing->findParentComponentOfClass<juce::DialogWindow>())
            dlg->toFront (true);
        return;
    }

    SettingsPanel::Callbacks callbacks;
    callbacks.applyTheme = [this]
    {
        applyTheme();
        Session::save (engine);
    };
    callbacks.appearanceChanged = [this]
    {
        if (auto* w = window())
            w->setAlwaysOnTop (AppSettings::get().alwaysOnTop());
        applyLock();
        setSoundboardShown (AppSettings::get().soundboardShown());
        applyTheme();
        resized();
        updateStatus();
    };
    callbacks.remoteChanged = [this]
    {
        applyRemote();
        updateStatus();
    };
    callbacks.recordingChanged = [this]
    {
        applyReplaySettings();
        updateRecordButton();
    };
    callbacks.openAudioSettings  = [this] { showAudioSettings(); };
    callbacks.restartAudioEngine = [this] { restartAudioEngine (true); };
    callbacks.openHotkeys        = [this] { showHotkeys(); };
    callbacks.openRouting        = [this] { showRouting(); };
    callbacks.importSession      = [this] { loadSettings(); };
    callbacks.exportSession      = [this] { saveSettings(); };
    callbacks.importRigBundle    = [this] { importRigBundle(); };
    callbacks.exportRigBundle    = [this] { exportRigBundle(); };
    callbacks.resetSession       = [this] { resetSettings(); };
    callbacks.checkUpdatesNow    = [this] { updater.checkInBackground (true); };
    callbacks.openUpdater        = [this] { showUpdateDialog(); };
    callbacks.obsChanged         = [this] { applyObs(); updateStatus(); };
    callbacks.mediaKeysChanged   = [this] { applyMediaKeys(); };
    callbacks.getObsStatus       = [this] () -> std::tuple<juce::String, juce::String, bool, bool>
    {
        if (! obsClient.isEnabled())
            return { "OBS WebSocket disabled", "Default obs-websocket v5 port is 4455 (OBS -> Tools -> WebSocket Server Settings).", false, false };
        if (obsClient.isConnected())
        {
            const bool live = obsClient.isStreaming();
            const auto sc = obsClient.getCurrentScene();
            const juce::String title = live ? "Connected to OBS - STREAMING LIVE" : "Connected to OBS Studio";
            const juce::String detail = (sc.isNotEmpty() ? ("Program Scene: " + sc) : juce::String ("Ready"))
                                      + (AppSettings::get().obsAutoDmca() ? "  |  Auto-DMCA armed" : "");
            return { title, detail, true, live };
        }
        return { "Connecting to OBS WebSocket...",
                 obsClient.getLastError().isNotEmpty() ? obsClient.getLastError() : juce::String ("Retrying every 3 seconds..."),
                 false, false };
    };

    auto* panel = new SettingsPanel (engine, std::move (callbacks),
                                     latestUpdate.isValid(), latestUpdate.version, initialTab);
    settingsPanelRef = panel;

    const auto inside = getScreenBounds().reduced (24, 36);
    panel->setSize (juce::jmin (SettingsPanel::preferredWidth, juce::jmax (700, inside.getWidth())),
                    juce::jmin (SettingsPanel::preferredHeight, juce::jmax (460, inside.getHeight() - 28)));

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Settings";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showPhoneRemote (juce::Component* anchor)
{
    const int port = remoteServer.isRunning() ? remoteServer.getPort() : AppSettings::get().wsPort();
    const auto urls = RemoteServer::getReachableUrls (port);
    auto panel = std::make_unique<PhoneRemotePanel> (
        urls, remoteServer.isRunning(), port,
        [this] { showSettings (SettingsPanel::Tab::Remote); });

    const auto targetBounds = anchor != nullptr
        ? getLocalArea (anchor, anchor->getLocalBounds().withLeft (juce::jmax (0, anchor->getWidth() - 180)))
        : getLocalBounds().withSizeKeepingCentre (10, 10);
    juce::CallOutBox::launchAsynchronously (std::move (panel), targetBounds, this);
}

void MainComponent::showUpdateDialog()
{
    if (! latestUpdate.isValid())
    {
        updater.checkInBackground (true);
        return;
    }

    if (updateWindow != nullptr)
    {
        updateWindow->toFront (true);
        return;
    }

    auto* panel = new UpdatePanel (latestUpdate, [this]
    {
        if (updateWindow != nullptr)
            updateWindow->exitModalState (0);
    });

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Update OpenMix";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    updateWindow = o.launchAsync();
    if (updateWindow != nullptr)
        updateWindow->setResizeLimits (460, 360, 1100, 860);
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &engine.getDeviceManager())
    {
        // The WAV headers carry the old rate: carrying on would play back at the wrong speed.
        auto& rec = engine.getRecorder();
        if (rec.isRecording() && std::abs (rec.getSampleRate() - engine.getSampleRate()) > 0.5)
        {
            toggleRecording();
            showNote ("Recording stopped: the sample rate changed. Saved to " + rec.getLastFolder().getFullPathName());
        }

        for (auto& s : console->strips) s->refreshDevice();
        for (auto& b : console->buses)  b->refreshDevice();
    }
    updateStatus();
}

void MainComponent::updateStatus()
{
    statusSegments.clearQuick();
    auto& dm = engine.getDeviceManager();
    StatusDisplay::State audioState;

    if (auto* device = dm.getCurrentAudioDevice(); device != nullptr && device->isOpen())
    {
        const double sr = device->getCurrentSampleRate();
        const int bs = device->getCurrentBufferSizeSamples();
        const int reportedLatSamples = device->getInputLatencyInSamples() + device->getOutputLatencyInSamples();
        const double latencyMs = sr > 0.0 ? 1000.0 * (reportedLatSamples > 0 ? reportedLatSamples : bs) / sr : 0.0;
        const int reportedDropouts = engine.deviceDropouts();
        const int devDropouts = juce::jmax (0, reportedDropouts);
        const auto deviceCount = reportedDropouts < 0 ? juce::String ("unavailable") : juce::String (devDropouts);
        const int linkDropouts = engine.getLinkDropouts();
        const int dropouts = devDropouts + linkDropouts;

        audioState.active      = true;
        audioState.driverBadge = compactDriverName (device->getTypeName());
        audioState.deviceName  = device->getName();
        audioState.rateAndBuf  = juce::String (sr / 1000.0, std::fmod (sr, 1000.0) == 0.0 ? 0 : 1) + " kHz / " + juce::String (bs);
        audioState.latency     = (reportedLatSamples > 0 ? "" : "~") + juce::String (latencyMs, 1) + " ms";
        audioState.dropouts    = AppSettings::get().showDropoutBadge() ? dropouts : 0;

        statusSegments.add (device->getTypeName() + " " + device->getName());
        statusSegments.add (audioState.rateAndBuf);
        statusSegments.add (audioState.latency);
        statusSegments.add ("Callback p99.9 ~" + juce::String (engine.callbackP999Us()) + " us, max "
                            + juce::String (engine.longestCallbackUs()) + " us, over budget "
                            + juce::String ((juce::int64) engine.callbackOverruns()));
        if (dropouts > 0)
        {
            const auto bridgeInfo = engine.getDropoutBreakdown();
            statusSegments.add (juce::String (dropouts) + (dropouts == 1 ? " xrun" : " xruns")
                                + " (device: " + deviceCount
                                + (bridgeInfo.isNotEmpty() ? ", links: " + bridgeInfo : juce::String()) + ")");
        }
        else
        {
            statusSegments.add ("0 xruns");
        }
    }
    else
    {
        audioState.active = false;
        statusSegments.add ("No audio device. Click to open Audio settings.");
    }

    const auto notice = ! audioState.active ? AudioNotice::missing
                       : engine.mainDeviceHasSplitClocks() ? AudioNotice::split : AudioNotice::none;
    if (notice == AudioNotice::split)
        statusSegments.add ("Separate input and output clocks can cause clicks. Select the mic on a strip instead.");

    // Startup can be hidden in the tray. Wait for the desk and leave any Undo action intact.
    if (notice != shownAudioNotice)
    {
        toast.dismissDeviceNotice();
        shownAudioNotice = AudioNotice::none;
        if (notice != AudioNotice::none && ! toast.isVisible() && isShowing() && ! statusBar.getBounds().isEmpty()
            && juce::ModalComponentManager::getInstance()->getNumModalComponents() == 0)
        {
            toast.showDeviceNotice (notice == AudioNotice::missing, [this] { showAudioSettings(); },
                                    { getWidth() / 2, statusBar.getY() - 10 });
            shownAudioNotice = notice;
        }
    }

    statusDisplay.setAudioState (audioState);
    statusDisplay.setTitle ("Audio settings. " + statusSegments.joinIntoString (", "));
    statusDisplay.setTooltip ("Click to configure audio driver, device, sample rate and buffer.\n"
                              + statusSegments.joinIntoString (juce::String::fromUTF8 ("  \xc2\xb7  ")));

    auto& settings = AppSettings::get();
    StatusBar::Telemetry tel;
    tel.live = audioState.active;
    tel.locked = settings.lockControls();
    tel.cpuPercent = audioState.active ? juce::roundToInt (engine.getCpuUsagePercent()) : 0;

    if (engine.getRecorder().isRecording())
    {
        const int elapsed = (int) engine.getRecorder().getElapsedSeconds();
        tel.recBadge = "REC " + juce::String (elapsed / 60).paddedLeft ('0', 2) + ":"
                     + juce::String (elapsed % 60).paddedLeft ('0', 2);
    }

    auto& scanner = engine.getScanner();
    if (scanner.isScanning() && scanner.getNumToScan() > 0)
        tel.scanBadge = "Scan " + juce::String (scanner.getNumDone()) + "/" + juce::String (scanner.getNumToScan());

    {
        // Strip inputs and bus outputs on a device that dropped out (unplugged, moved to another
        // port, stalled). maintainSources() reconnects them; until then this stays red.
        const auto lost = engine.getDisconnectedDevices();
        for (const auto& name : lost)
            if (! lostDevices.contains (name))
            {
                note = "Reconnects when it's back, or click the red badge to restart.";
                noteUntilMs = juce::Time::getMillisecondCounter() + 8000;
                break;
            }
        lostDevices = lost;

        if (lost.size() == 1)
            tel.deviceBadge = "Disconnected: " + lost[0];
        else if (lost.size() > 1)
            tel.deviceBadge = juce::String (lost.size()) + " devices disconnected";
    }

    if (note.isNotEmpty() && juce::Time::getMillisecondCounter() < noteUntilMs)
        tel.noteText = note;

    statusBar.setTelemetry (tel);

    std::vector<StatusBar::Service> services;
    if (settings.wsEnabled())
    {
        services.push_back ({
            "Phone", "Web",
            remoteServer.isRunning() ? ":" + juce::String (remoteServer.getPort()) : juce::String ("Port busy"),
            remoteServer.isRunning() ? StatusBar::ServiceState::Running : StatusBar::ServiceState::Error
        });
    }
    if (settings.obsEnabled())
    {
        services.push_back ({
            "OBS", "OBS",
            obsClient.isConnected() ? (obsClient.isStreaming() ? juce::String ("LIVE") : juce::String ("Ready"))
                                    : juce::String ("Offline"),
            obsClient.isConnected() ? StatusBar::ServiceState::Running : StatusBar::ServiceState::Standby
        });
    }
    statusBar.setServices (std::move (services));

    // Keep the audio capsule width matched to its exact content so there's never an awkward gap or collision.
    if (! statusBar.getBounds().isEmpty())
    {
        auto bar = statusBar.getBounds();
        const int maxRight = juce::jmin (580, bar.getWidth() * 50 / 100);
        const int pillW = statusDisplay.idealWidth (maxRight);
        const bool showAudioPill = bar.getWidth() > 380;
        statusDisplay.setVisible (showAudioPill);
        if (showAudioPill)
        {
            const auto target = bar.withLeft (bar.getRight() - consolePad() - pillW)
                                   .withRight (bar.getRight() - consolePad())
                                   .withSizeKeepingCentre (pillW, 26);
            if (statusDisplay.getBounds() != target)
                statusDisplay.setBounds (target);
            statusBar.setReservedRight (pillW + 16);
        }
        else
        {
            statusBar.setReservedRight (0);
        }
    }
}

namespace
{
inline void hashCombine (uint64_t& h, uint64_t v) noexcept
{
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
}

inline void hashFloat (uint64_t& h, float f) noexcept
{
    uint32_t bits = 0;
    std::memcpy (&bits, &f, sizeof (bits));
    hashCombine (h, bits);
}

inline void hashString (uint64_t& h, const juce::String& s) noexcept
{
    for (auto p = s.getCharPointer(); ! p.isEmpty(); ++p)
        hashCombine (h, (uint64_t) p.getAndAdvance());
    hashCombine (h, 0xff);
}

uint64_t fastMixHash (const MixerEngine& engine) noexcept
{
    uint64_t h = 14695981039346656037ULL;
    hashCombine (h, (uint64_t) engine.soloPreFader.load());
    hashCombine (h, (uint64_t) engine.talkbackStrip.load());
    hashCombine (h, (uint64_t) engine.monitorAltPair.load());
    hashFloat (h, engine.monitorDimDb.load());
    for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
    {
        hashFloat (h, engine.groupFaderDb[(size_t) g].load());
        hashCombine (h, (uint64_t) engine.groupMute[(size_t) g].load());
        hashFloat (h, engine.busGroupFaderDb[(size_t) g].load());
        hashCombine (h, (uint64_t) engine.busGroupMute[(size_t) g].load());
    }
    hashCombine (h, (uint64_t) engine.monitorDim.load());
    hashCombine (h, (uint64_t) engine.monitorMono.load());
    hashCombine (h, (uint64_t) engine.monitorAlt.load());

    auto& nonConstEngine = const_cast<MixerEngine&> (engine);
    auto hashEq = [&] (const ProcessingParams& fx)
    {
        hashCombine (h, (uint64_t) fx.eqOn.load());
        hashCombine (h, (uint64_t) fx.eqCharacter.load());
        hashFloat   (h, fx.eqOutputGainDb.load());
        hashCombine (h, (uint64_t) fx.eqAutoGain.load());
        for (int k = 0; k < omx::kEqBands; ++k)
        {
            const size_t sk = (size_t) k;
            hashFloat   (h, fx.eqDb[sk].load());
            hashFloat   (h, fx.eqHz[sk].load());
            hashFloat   (h, fx.eqQ[sk].load());
            hashCombine (h, (uint64_t) fx.eqUsed[sk].load());
            hashCombine (h, (uint64_t) fx.eqBandOn[sk].load());
            hashCombine (h, (uint64_t) fx.eqShape[sk].load());
            hashCombine (h, (uint64_t) fx.eqSlope[sk].load());
            hashCombine (h, (uint64_t) fx.eqPlacement[sk].load());
            hashFloat   (h, fx.eqDynRangeDb[sk].load());
            hashFloat   (h, fx.eqDynThresholdDb[sk].load());
            hashCombine (h, (uint64_t) fx.eqDynAuto[sk].load());
        }
    };
    auto hashComp = [&] (const ProcessingParams& fx)
    {
        hashCombine (h, (uint64_t) fx.compOn.load());
        hashFloat   (h, fx.compThresholdDb.load());
        hashFloat   (h, fx.compRatio.load());
        hashFloat   (h, fx.compKneeDb.load());
        hashFloat   (h, fx.compAttackMs.load());
        hashFloat   (h, fx.compReleaseMs.load());
        hashCombine (h, (uint64_t) fx.compStyle.load());
        hashCombine (h, (uint64_t) fx.compAutoMakeup.load());
        hashFloat   (h, fx.compMakeupDb.load());
        hashFloat   (h, fx.compMix.load());
        hashFloat   (h, fx.compScHpfHz.load());
        hashFloat   (h, fx.compLookaheadMs.load());
    };
    for (int s = 0; s < kNumStrips; ++s)
    {
        const auto& st = nonConstEngine.getStrip (s);
        hashCombine (h, (uint64_t) st.active.load());
        if (! st.active.load())
            continue;
        for (const auto& app : st.getApps())
        {
            hashString (h, app->exe);
            hashFloat (h, app->gainDb.load());
            hashCombine (h, (uint64_t) app->mute.load());
        }
        hashFloat (h, st.gainDb.load());
        hashFloat (h, st.faderDb.load());
        hashCombine (h, (uint64_t) st.mute.load());
        hashCombine (h, (uint64_t) st.solo.load());
        hashCombine (h, (uint64_t) st.soloSafe.load());
        hashCombine (h, (uint64_t) st.mono.load());
        hashCombine (h, (uint64_t) st.invertPolarity.load());
        hashCombine (h, (uint64_t) st.automix.load());
        hashCombine (h, (uint64_t) st.linkGroup.load());
        hashFloat (h, st.syncDelayMs.load());
        hashString (h, st.name);
        hashCombine (h, (uint64_t) st.colour);
        hashCombine (h, (uint64_t) st.icon);
        hashCombine (h, st.protectedBuses.load());
        hashCombine (h, (uint64_t) st.echoBus.load());
        hashCombine (h, (uint64_t) st.echoStrength.load());
        hashCombine (h, (uint64_t) (uint32_t) st.viewMask);
        for (int b = 0; b < kNumBuses; ++b)
        {
            hashCombine (h, (uint64_t) st.busOn[b].load());
            hashFloat (h, st.sendDb[b].load());
            hashCombine (h, (uint64_t) st.sendPre[b].load());
        }
        hashFloat (h, st.pad.x.load());
        hashFloat (h, st.pad.y.load());
        hashCombine (h, (uint64_t) st.pad.mode.load());
        hashCombine (h, (uint64_t) st.fx.denoiseOn.load());
        hashFloat (h, st.fx.denoiseAmount.load());
        hashCombine (h, (uint64_t) st.fx.denoiseModel.load());
        hashCombine (h, (uint64_t) st.fx.gateOn.load());
        hashFloat (h, st.fx.gateThresholdDb.load());
        hashFloat (h, st.fx.gateRangeDb.load());
        hashFloat (h, st.fx.gateAttackMs.load());
        hashFloat (h, st.fx.gateHoldMs.load());
        hashFloat (h, st.fx.gateReleaseMs.load());
        hashFloat (h, st.fx.gateHysteresisDb.load());
        hashFloat (h, st.fx.gateScHpfHz.load());
        hashFloat (h, st.fx.gateLookaheadMs.load());
        hashCombine (h, (uint64_t) st.fx.hpfOn.load());
        hashFloat (h, st.fx.hpfHz.load());
        hashCombine (h, (uint64_t) st.fx.lpfOn.load());
        hashFloat (h, st.fx.lpfHz.load());
        hashEq (st.fx);
        hashComp (st.fx);
        hashCombine (h, (uint64_t) st.fx.deessOn.load());
        hashFloat (h, st.fx.deessThresholdDb.load());
        hashFloat (h, st.fx.deessMaxDb.load());
        hashFloat (h, st.fx.deessFreqHz.load());
        hashCombine (h, (uint64_t) st.fx.deessWideband.load());
        hashCombine (h, (uint64_t) st.fx.breathOn.load());
        hashFloat (h, st.fx.breathDb.load());
        hashCombine (h, (uint64_t) st.fx.plosiveOn.load());
        hashCombine (h, (uint64_t) st.fx.clickOn.load());
        hashCombine (h, (uint64_t) st.fx.duckOn.load());
        hashCombine (h, (uint64_t) st.fx.duckSource.load());
        hashFloat (h, st.fx.duckDepthDb.load());
        hashFloat (h, st.fx.duckThresholdDb.load());
        hashFloat (h, st.fx.duckAttackMs.load());
        hashFloat (h, st.fx.duckHoldMs.load());
        hashFloat (h, st.fx.duckReleaseMs.load());
        hashCombine (h, (uint64_t) st.fx.reverbOn.load());
        hashFloat (h, st.fx.reverbRoom.load());
        hashFloat (h, st.fx.reverbDamp.load());
        hashFloat (h, st.fx.reverbPreDelayMs.load());
        hashFloat (h, st.fx.reverbWidth.load());
        hashFloat (h, st.fx.reverbMix.load());
        hashFloat (h, st.fx.reverbBrightness.load());
        hashFloat (h, st.fx.reverbHpfHz.load());
        hashCombine (h, (uint64_t) st.fx.limiterOn.load());
        hashFloat (h, st.fx.limiterDriveDb.load());
        hashFloat (h, st.fx.limiterCeilingDb.load());
        hashFloat (h, st.fx.limiterReleaseMs.load());
        hashCombine (h, (uint64_t) st.fx.limiterStyle.load());
    }

    for (int b = 0; b < kNumBuses; ++b)
    {
        const auto& bus = engine.getBus (b);
        hashCombine (h, (uint64_t) bus.active.load());
        if (! bus.active.load())
            continue;
        hashCombine (h, (uint64_t) bus.monitor.load());
        hashString (h, bus.customName);
        hashCombine (h, (uint64_t) bus.colour);
        hashCombine (h, (uint64_t) bus.icon);
        hashCombine (h, (uint64_t) (uint32_t) bus.viewMask);
        hashFloat (h, bus.faderDb.load());
        hashCombine (h, (uint64_t) bus.mute.load());
        hashCombine (h, (uint64_t) bus.normOn.load());
        hashFloat (h, bus.normTargetLufs.load());
        hashCombine (h, (uint64_t) bus.tpLimitOn.load());
        hashFloat (h, bus.tpCeilingDb.load());
        hashCombine (h, (uint64_t) engine.talkbackBus[(size_t) b].load());
        for (int d = 0; d < kNumBuses; ++d)
        {
            hashCombine (h, (uint64_t) bus.feedOn[(size_t) d].load());
            hashFloat (h, bus.feedDb[(size_t) d].load());
        }
        hashEq (bus.fx);
        hashComp (bus.fx);
        hashFloat (h, bus.pad.x.load());
        hashFloat (h, bus.pad.y.load());
        hashCombine (h, (uint64_t) bus.pad.mode.load());
        for (int m = 0; m < VoicePadParams::numModes; ++m)
        {
            hashFloat (h, bus.pad.modeX[(size_t) m].load());
            hashFloat (h, bus.pad.modeY[(size_t) m].load());
        }
    }
    return h;
}
} // namespace

void MainComponent::audioWarning (const juce::String& text, const juce::String& action, std::function<void()> fn)
{
    if (toast.isVisible() || ! isShowing() || juce::ModalComponentManager::getInstance()->getNumModalComponents() != 0)
    {
        showNote (text);
        return;
    }
    toast.show (text, std::move (fn), { getWidth() / 2, statusBar.getY() - 10 }, action);
}

void MainComponent::reportDropouts (const MixerEngine::DropoutReport& report)
{
    const auto now = juce::Time::getMillisecondCounter();
    if (alertGeneration != engine.deviceGeneration())
    {
        alertGeneration = engine.deviceGeneration();
        recentAlerts.clear();
        if (toast.showingDropouts()) toast.setVisible (false);
    }
    const bool updating = toast.showingDropouts();
    for (auto& a : recentAlerts)
        if (! updating && a.pending && (a.shown || now - a.time > 15000u)) a.pending = false;
    std::erase_if (recentAlerts, [now] (const auto& a) { return now - a.time >= 60000u; });
    const auto add = [&] (const juce::String& key, const juce::String& source, int count)
    {
        for (auto& a : recentAlerts)
            if (a.key == key)
            {
                a.count += count;
                return;
            }
        recentAlerts.push_back ({ key, source, now, count, true });
    };
    if (report.device > 0) add ("main", "Main device", report.device);
    for (const auto& row : report.links)
        add (juce::String (row.connectionId), row.name, row.underruns + row.overruns);
    if (report.device > 0 || ! report.links.empty())
        juce::Logger::writeToLog (juce::Time::getCurrentTime().toString (false, true, true, true)
            + " new device dropouts " + juce::String (report.device) + " (link totals: " + engine.getDropoutBreakdown (true) + ")");

    if (! updating && (toast.isVisible() || ! isShowing()
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() != 0
        || engine.getDeviceManager().getCurrentAudioDevice() == nullptr)) return;
    int total = 0, sources = 0;
    juce::String first;
    for (auto& a : recentAlerts)
        if (a.pending)
        {
            if (++sources == 1) first = a.source;
            total += a.count;
            a.shown = true;
        }
    if (! total) return;
    auto message = juce::String (total) + (total == 1 ? " dropout on " : " dropouts on ") + first;
    if (sources > 1) message << " and " << (sources - 1) << " more";
    const juce::Point<int> anchor { getWidth() / 2, statusBar.getY() - 10 };
    if (updating) toast.updateMessage (message, anchor);
    else toast.show (message, [this]
    {
        showAudioHealth();
        if (auto* panel = dynamic_cast<AudioHealthPanel*> (healthWindow->getContentComponent()))
            panel->showEvents (true);
    }, anchor, "View events");
}

void MainComponent::offerIsolationRepair()
{
    const auto now = juce::Time::getMillisecondCounter();
    for (int i = 0; i < kNumUserStrips; ++i)
    {
        auto& strip = engine.getStrip (i);
        if (! strip.active.load() || strip.editLocked (ControlLocks::Device)) continue;
        for (auto& app : strip.getApps())
        {
            if (! app->isolationChanged || app->isolationOffered || (app->lastIsolationNotice && now - app->lastIsolationNotice < 60000u))
                continue;
            app->isolationOffered = true;
            app->lastIsolationNotice = now;
            toast.show (app->exe + " moved to " + app->otherOutput + ". Restore " + strip.appOutputDeviceName + "?",
                        [this, i, exe = app->exe, id = strip.appOutputDeviceId]
                        {
                            if (! AppSettings::get().lockControls()) showNote (engine.repairIsolation (i, exe, id));
                        }, { getWidth() / 2, statusBar.getY() - 10 }, "Restore");
            return;
        }
    }
}

void MainComponent::audioResumed()
{
    // Windows broadcasts resume to multiple top-level windows. Coalesce them
    // and give endpoint enumeration and regular callbacks time to recover.
    wakePending = true;
    resumedAt = juce::Time::getMillisecondCounter();
    playbackScanExpired = true;
    engine.pollCaptureRecovery (true);
    engine.pollDeviceRecovery (true);
    engine.pollMainRecovery (true);
    engine.updateAppPlayback ({});
    recentAlerts.clear();
}

void MainComponent::timerCallback()
{
    stepSceneGlide();
    const auto* peer = getPeer();
    const bool visible = isShowing() && (! peer || ! peer->isMinimised());
    const bool restored = visible && ! deskVisible;
    deskVisible = visible;
    if (visible)
    {
        DeskEvents::checkHover();
        for (auto& s : console->strips) if (s->isVisible()) s->tick();
        for (auto& b : console->buses)  if (b->isVisible()) b->tick();
        const auto route = engine.traceRoutes (DeskEvents::hoverStrip, DeskEvents::hoverBus);
        if (route.strips != DeskEvents::litStrips || route.buses != DeskEvents::litBuses)
        {
            DeskEvents::litStrips = route.strips;
            DeskEvents::litBuses = route.buses;
            if (DeskEvents::repaintDesk) DeskEvents::repaintDesk();
        }
        if (restored)
        {
            for (auto& s : console->strips) if (s->isVisible()) s->refreshDevice();
            for (auto& b : console->buses) if (b->isVisible()) b->refreshDevice();
        }
    }

    ++ticks;
    if (restored || (visible && ticks % 15 == 0))
    {
        updateStatus();
        updateRecordButton();
    }

    if (ticks % 30 == 0)
    {
        const auto report = engine.sampleHealthTimeline();
        engine.saveEventHistory();
        if (! wakePending) reportDropouts (report);
        if (restoreHealth && isShowing())
        {
            restoreHealth = false;
            showAudioHealth();
        }
        if (const auto error = Session::takeError(); error.isNotEmpty())
            showNote (error);
        if (engine.getReplay().takeRestartNotice())
            showNote ("Audio restarted. Replay is buffering again with your selected tracks.");
        if (const auto loss = engine.getRecorder().lostAudioReport();
            engine.getRecorder().isRecording() && loss.isNotEmpty())
        {
            if (loss != lastRecordingLoss) showNote (loss);
            lastRecordingLoss = loss;
            recordButton.setTooltip (loss);
        }
        else
            lastRecordingLoss.clear();
        if (engine.getReplay().isMultiTrack())
        {
            const auto sig = computeReplayStemSignature();
            if (sig != lastReplayStemSignature)
                applyReplaySettings();
        }
        if (engine.getRecorder().isRecording())
        {
            juce::String maintMsg;
            bool stoppedRec = false;
            if (engine.getRecorder().checkMaintenance (maintMsg, stoppedRec))
            {
                updateRecordButton();
                updateStatus();
                if (stoppedRec)
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Recording stopped", maintMsg);
                else if (maintMsg.isNotEmpty())
                    showNote (maintMsg);
            }
        }
        checkAutoSceneSwitch();
        offerExclusiveOutput();
    }

    // Changes made remotely (phone, WebSocket, hotkeys): refresh what's on screen.
    if (const int ext = engine.externalChanges.load(); visible && ext != lastExternalChanges)
    {
        lastExternalChanges = ext;
        for (auto& s : console->strips) if (s->isVisible()) s->refreshFromStrip();
        for (auto& b : console->buses)  if (b->isVisible()) b->refreshFromBus();
        console->soundboard.refresh();
        if (mediaPanel != nullptr)
            mediaPanel->refresh();
        updateSceneButton();
        if (const bool show = engine.talkbackStrip.load() >= 0; show != talkButton.isVisible())
        {
            talkButton.setVisible (show);
            resized();
        }
        talkButton.setToggleState (engine.talkbackOn.load(), juce::dontSendNotification);
    }

    if (visible) sidebarView.setShowMiniBar (engine.getMediaPlayer().getActiveTrack().has_value() || engine.getMediaPlayer().isPlaying());

    if (AppSettings::get().mediaKeysEnabled() && mediaKeys.isAttached())
    {
        const auto tr = engine.getMediaPlayer().getActiveTrack();
        const bool pl = engine.getMediaPlayer().isPlaying();
        const auto tid = tr ? tr->id : juce::String();
        if (tid != lastSmtcTrackId || pl != lastSmtcPlaying)
        {
            lastSmtcTrackId = tid;
            lastSmtcPlaying = pl;
            mediaKeys.updateMetadata (tr ? tr->title : juce::String(),
                                      tr ? tr->artist : juce::String(),
                                      tr ? tr->album : juce::String(),
                                      tr.has_value(), pl);
        }
    }

    // A mic or device input that gives digital silence for 10 s is unplugged, muted at the
    // device or blocked by Windows privacy. Quiet rooms still have a noise floor above this.
    if (! AppSettings::get().silenceAlertEnabled())
    {
        silentTicks.fill (0);
    }
    else
    {
        for (int s = 0; s < kNumStrips; ++s)
        {
            auto& strip = engine.getStrip (s);
            const int src = strip.sourceType.load();
            const float peak = strip.inputPeak.exchange (-1.0f);
            auto& silent = silentTicks[(size_t) s];
            const bool hardware = src == (int) SourceType::Main || src == (int) SourceType::Device;
            if (! strip.active.load() || strip.mute.load() || ! hardware || peak < 0.0f || peak > 1.0e-5f)
            {
                silent = 0;
                continue;
            }
            if (++silent == 300)
                audioWarning (engine.getStripName (s) + " has had no signal for 10 seconds.",
                              "Check signal", [s] { if (DeskEvents::inspect) DeskEvents::inspect (s, -1); });
        }
    }

    // Undo history: a new step whenever the mix changed, but not mid-drag.
    if (ticks % 10 == 0 && sceneGlide.empty() && ! juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown())
    {
        const uint64_t h = fastMixHash (engine);
        if (! hasMixHash || h != lastMixHash)
        {
            lastMixHash = h;
            hasMixHash = true;
            history.offer (captureMixText());
        }
    }

    // Push the new state to phone / WebSocket clients.
    remoteServer.broadcastStateIfChanged();

    // Re-check GitHub every ~30 minutes while running so new releases show up live.
    if (ticks % (30 * 60 * 30) == 0 && AppSettings::get().checkForUpdates())
        updater.checkInBackground (false);

    // Windows session enumeration may stall inside a device driver. Poll a single
    // read-only worker for all app strips, without waiting in the UI or audio callback.
    engine.pollDeviceRecovery();
    if (const auto outcome = engine.pollMainRecovery(); outcome.isNotEmpty()) showNote (outcome);
    engine.pollCaptureRecovery();
    if (playbackScan.valid() && ticks % 6 == 0
        && playbackScan.wait_for (std::chrono::milliseconds (0)) == std::future_status::ready)
    {
        const auto playback = playbackScan.get();
        if (! playbackScanExpired)
        {
            engine.updateAppPlayback (playback);
            if (visible && ! toast.isVisible() && ! AppSettings::get().lockControls())
                offerIsolationRepair();
            if (visible) for (auto& strip : console->strips) strip->refreshDevice();
        }
    }

    if (wakePending && juce::Time::getMillisecondCounter() - resumedAt >= 2500u)
    {
        wakePending = false;
        const auto outcome = engine.checkAfterWake (true);
        if (outcome.isNotEmpty()) showNote (outcome);
        updateStatus();
    }
    else if (! wakePending && ticks % 60 == 0)
    {
        if (const auto recovery = engine.recoverExclusiveOutput(); recovery.isNotEmpty())
        {
            juce::Logger::writeToLog (recovery);
            showNote (recovery);
        }
        engine.maintainSources (true);

        if (playbackScan.valid())
        {
            playbackScanExpired = true;
            engine.updateAppPlayback ({}); // never keep a warning based on stale evidence
        }
        else
        {
            for (int s = 0; s < kNumUserStrips; ++s)
            {
                const auto& strip = engine.getStrip (s);
                if (! strip.active.load() || strip.getApps().empty() || ! strip.getExternalSource()) continue;
                playbackScanExpired = false;
                playbackScan = std::async (std::launch::async, AppPlaybackSnapshot::scan);
                break;
            }
        }

        const int mode = AppSettings::get().autoRestart();
        const bool stalled = engine.mainCallbackStalled();
        if (stalled && ! reportedCallbackStall)
        {
            juce::Logger::writeToLog ("Main device is playing but no audio callbacks arrived for 1.5 seconds.");
            if (mode == 0 || engine.getRecorder().isRecording())
                audioWarning ("Main audio callbacks stopped. Press Ctrl+R to restart audio.",
                              "Audio settings", [this] { showAudioSettings(); });
        }
        reportedCallbackStall = stalled;
        if (mode > 0)
        {
            const auto setup = engine.getDeviceManager().getAudioDeviceSetup();
            auto* device = engine.getDeviceManager().getCurrentAudioDevice();
            const bool restart = (setup.outputDeviceName.isNotEmpty() || setup.inputDeviceName.isNotEmpty())
                              && (device == nullptr || ! device->isPlaying()
                                  || (stalled && ! engine.getRecorder().isRecording()));
            if (restart && ! engine.getRecorder().isRecording())
            {
                if (! engine.beginMainRecovery()) restartAudioEngine (false);
            }
            else if (mode == 2 && ! deviceScanInFlight.exchange (true))
            {
                juce::Component::SafePointer<MainComponent> safe (this);
                std::thread ([safe]
                {
                    juce::String list;
                    if (auto type = std::unique_ptr<juce::AudioIODeviceType> (
                            juce::AudioIODeviceType::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::shared)))
                    {
                        type->scanForDevices();
                        list = type->getDeviceNames (true).joinIntoString ("|") + "#"
                             + type->getDeviceNames (false).joinIntoString ("|");
                    }
                    juce::MessageManager::callAsync ([safe, list]
                    {
                        if (safe == nullptr)
                            return;
                        safe->deviceScanInFlight.store (false);
                        if (list.isNotEmpty())
                        {
                            const bool changed = safe->lastDeviceList.isNotEmpty() && list != safe->lastDeviceList;
                            safe->lastDeviceList = list;
                            if (changed && ! safe->wakePending && ! safe->engine.getRecorder().isRecording())
                                if (! safe->engine.beginMainRecovery (true)) safe->restartAudioEngine (false);
                        }
                    });
                }).detach();
            }
        }
        if (visible)
        {
            for (auto& s : console->strips) s->refreshDevice();
            for (auto& b : console->buses) b->refreshDevice();
        }
    }

    if (ticks % 300 == 0)
        Session::save (engine, true);   // plugin state refreshed at most once a minute here
}

//==============================================================================

void MainComponent::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    // Header rail with subtle vertical surface gradient (mockup menu-bar style)
    const auto headerTop = t.dark ? juce::Colour (0xff303035) : juce::Colour (0xffe6e6e8);
    g.setGradientFill (juce::ColourGradient::vertical (headerTop, (float) headerArea.getY(), t.panel, (float) headerArea.getBottom()));
    g.fillRect (headerArea);
    g.setColour (t.line);
    g.fillRect (headerArea.withTop (headerArea.getBottom() - 1));

    // App icon + name + clean vertical divider before Mixer / View / Setup
    auto brand = headerArea.reduced (consolePad(), 0).removeFromLeft (114);
    static const auto icon = TrayIcon::makeIcon (48);
    g.drawImage (icon, brand.removeFromLeft (24).withSizeKeepingCentre (24, 24).toFloat(), juce::RectanglePlacement::centred);
    brand.removeFromLeft (Theme::s2);
    g.setColour (t.text);
    g.setFont (Theme::ui (15.5f, true));
    g.drawText ("OpenMix", brand, juce::Justification::centredLeft, false);

    g.setColour (t.line);
    g.fillRect (consolePad() + 114, headerArea.getCentreY() - 10, 1, 20);

    // Divider between the transport group (record, replay) and the window tools.
    if (transportDividerX > 0)
    {
        g.setColour (t.line);
        g.fillRect (transportDividerX, headerArea.getCentreY() - 12, 1, 24);
    }
}

bool MainComponent::keyStateChanged (bool isKeyDown)
{
    if (! isKeyDown)
        console->soundboard.releaseKeys();   // Hold pads stop when their key is let go
    return false;
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    // Shortcuts while OpenMix is focused. If a global hotkey just fired for this key press,
    // it has already been handled: don't act twice.
    if (juce::Time::getMillisecondCounter() - hotkeys.getLastFireMs() < 250)
        return true;

    const auto mods = key.getModifiers();
    const int code = juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) key.getKeyCode());
    if (key.getTextCharacter() == '?' && ! mods.isCtrlDown() && ! mods.isAltDown())
    {
        showShortcuts();
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isAltDown() && (code == 'Z' || code == 'Y'))
    {
        undoMix (code == 'Y' || mods.isShiftDown());   // Ctrl+Y or Ctrl+Shift+Z redo
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isShiftDown() && ! mods.isAltDown() && code == 'R')
    {
        restartAudioEngine (true);
        return true;
    }
    if (mods.isCtrlDown() && mods.isShiftDown() && (key.getKeyCode() == 'R' || key.getKeyCode() == 'r'))
    {
        toggleRecording();
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isShiftDown() && ! mods.isAltDown() && code == 'B')
    {
        setSidebarShown (! sidebarView.isVisible());
        return true;
    }
    if (mods.isCtrlDown() && mods.isShiftDown() && ! mods.isAltDown() && code == 'M')
    {
        addRecordingMarker();
        return true;
    }
    if (mods.isCtrlDown() && mods.isShiftDown() && ! mods.isAltDown() && code == 'F')
    {
        setDeskFolded (! Theme::isDeskFolded());
        return true;
    }
    if (mods.isCtrlDown() && mods.isShiftDown() && (key.getKeyCode() == 'S' || key.getKeyCode() == 's'))
    {
        saveReplay();
        return true;
    }
    if (mods.isCtrlDown() && ! mods.isShiftDown() && ! mods.isAltDown() && code == 'K')
    {
        if (commandPalette != nullptr)
            hideCommandPalette();
        else
            showCommandPalette();
        return true;
    }

    // Keyboard mixing: Left / Right pick a strip, Up / Down move its fader (Shift: 0.1 dB),
    // M mutes, S solos. Only keys no focused control used reach here.
    if (! mods.isCtrlDown() && ! mods.isAltDown())
    {
        if (key.isKeyCode (juce::KeyPress::leftKey) || key.isKeyCode (juce::KeyPress::rightKey))
            return stepStripSelection (key.isKeyCode (juce::KeyPress::rightKey) ? 1 : -1);
        if (key.isKeyCode (juce::KeyPress::upKey) || key.isKeyCode (juce::KeyPress::downKey))
        {
            const float step = (key.isKeyCode (juce::KeyPress::upKey) ? 1.0f : -1.0f) * (mods.isShiftDown() ? 0.1f : 1.0f);
            if (forSelectedStrips ([step] (ChannelStrip& st) { if (st.controls.has (ControlLocks::Fader)) return; st.faderDb.store (juce::jlimit (-60.0f, 12.0f, st.faderDb.load() + step)); }))
                return true;
        }
        if (! mods.isShiftDown() && (code == 'M' || code == 'S'))
            if (forSelectedStrips ([code] (ChannelStrip& st) { if (st.controls.has (code == 'M' ? ControlLocks::Mute : ControlLocks::Solo)) return; auto& k = code == 'M' ? st.mute : st.solo; k.store (! k.load()); }))
                return true;
    }

    // 1-9 and 0 play the soundboard page's pads while it's shown (text fields keep their digits).
    if (console->soundboard.isShowing() && console->soundboard.pressKey (key))
        return true;

    // Tab arrives here from children too (unhandled keys bubble up). Only step in when the
    // window itself has focus, otherwise let JUCE's normal focus order work.
    if (key.isKeyCode (juce::KeyPress::tabKey) && hasKeyboardFocus (false))
    {
        if (auto traverser = createKeyboardFocusTraverser())
        {
            auto all = traverser->getAllComponents (this);
            if (! all.empty())
                (key.getModifiers().isShiftDown() ? all.back() : all.front())->grabKeyboardFocus();
        }
        return true;
    }
    return false;
}

// The header doubles as the title bar: drag it to move the window, double-click to maximise.
void MainComponent::mouseDown (const juce::MouseEvent& e)
{
    draggingWindow = headerArea.contains (e.getPosition()) && window() != nullptr && restoreBounds.isEmpty();
    if (draggingWindow)
        windowDragger.startDraggingComponent (window(), e.getEventRelativeTo (window()));
}

void MainComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (draggingWindow)
        windowDragger.dragComponent (window(), e.getEventRelativeTo (window()), nullptr);
}

void MainComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (headerArea.contains (e.getPosition()))
        toggleMaximised();
}

void MainComponent::saveWorkspace()
{
    auto& prefs = AppSettings::get();
    if (auto* desk = window())
        prefs.setFloatingValue ("desk_bounds", restoreBounds.isEmpty() ? desk->getWindowStateAsString()
                                                                       : restoreBounds.toString());
    prefs.setFloatingValue ("desk_max", restoreBounds.isEmpty() ? "0" : "1");
    prefs.setFloatingValue ("desk_x", juce::String (consoleView.getViewPositionX()));
    prefs.setFloatingValue ("desk_y", juce::String (consoleView.getViewPositionY()));
    prefs.setFloatingValue ("sidebar_y", juce::String (sidebarView.scrollPosition()));
    prefs.setFloatingValue ("health_open", restoreHealth || (healthWindow && healthWindow->isVisible()) ? "1" : "0");
    if (healthWindow)
    {
        prefs.setFloatingValue ("health_bounds", healthWindow->getWindowStateAsString());
        if (auto* panel = dynamic_cast<AudioHealthPanel*> (healthWindow->getContentComponent()))
        {
            prefs.setFloatingValue ("health_paths", panel->showingEvents() ? "2" : panel->showingPaths() ? "1" : "0");
            prefs.setFloatingValue ("health_y", juce::String (panel->scrollPosition()));
        }
    }
}

void MainComponent::restoreWorkspace()
{
    const auto& prefs = AppSettings::get();
    if (auto* desk = window())
    {
        desk->restoreWindowStateFromString (prefs.floatingValue ("desk_bounds"));
        if (prefs.floatingValue ("desk_max") == "1") toggleMaximised();
    }
    consoleView.setViewPosition (prefs.floatingValue ("desk_x").getIntValue(),
                                 prefs.floatingValue ("desk_y").getIntValue());
    sidebarView.restoreScroll (prefs.floatingValue ("sidebar_y").getIntValue());
    restoreHealth = prefs.floatingValue ("health_open") == "1";
}

void MainComponent::toggleMaximised()
{
    if (auto* w = window())
    {
        // Maximise to the screen's work area, so the Windows taskbar stays visible
        // (JUCE's full-screen would cover it, and the status bar under it).
        if (! restoreBounds.isEmpty())
        {
            w->getProperties().set ("maximised", false);
            w->setBounds (restoreBounds);
            restoreBounds = {};
        }
        else if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (w->getScreenBounds()))
        {
            restoreBounds = w->getBounds();
            w->getProperties().set ("maximised", true);
            w->setBounds (display->userBounds.toNearestInt());
        }
        const bool maximised = ! restoreBounds.isEmpty();
        setRoundCorners (*w, ! maximised);
        w->resized();
        maximiseDot.setMaximised (maximised);
        maximiseDot.setTooltip (maximised ? "Restore" : "Maximise");
    }
}

juce::String MainComponent::captureMixText (const juce::Array<int>& fullStrips)
{
    // A scene plus each strip's name plate, so undoing a paste or a rename restores it too
    // (scenes themselves leave names alone).
    auto xml = Session::captureScene (engine);
    for (auto* x : xml->getChildWithTagNameIterator ("Strip"))
    {
        const auto& strip = engine.getStrip (x->getIntAttribute ("index"));
        x->setAttribute ("name", strip.name);
        x->setAttribute ("colour", strip.colour);
        x->setAttribute ("icon", strip.icon);
    }
    for (auto* x : xml->getChildWithTagNameIterator ("Bus"))
    {
        const auto& bus = engine.getBus (x->getIntAttribute ("index"));
        x->setAttribute ("customName", bus.customName);
        x->setAttribute ("colour", bus.colour);
        x->setAttribute ("icon", bus.icon);
    }
    auto text = xml->toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
    if (! fullStrips.isEmpty())
    {
        juce::XmlElement copies ("Strips");
        for (int s : fullStrips)
            if (auto c = Session::copyStrip (engine, s))
            {
                c->setAttribute ("index", s);
                copies.addChildElement (c.release());
            }
        text << MixHistory::fullMarker << copies.toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
    }
    return text;
}

// Each slot's plugin and state, to tell whether undo has to reload a strip's plugins.
static juce::String chainKey (const juce::XmlElement& stripCopy)
{
    juce::String key;
    for (auto* xp : stripCopy.getChildWithTagNameIterator ("Slot"))
    {
        juce::PluginDescription d;
        if (auto* pd = xp->getChildElement (0); pd != nullptr && d.loadFromXml (*pd))
            key << xp->getIntAttribute ("index") << ':' << d.createIdentifierString() << ':' << xp->getStringAttribute ("state") << ';';
    }
    return key;
}

static juce::String chainKey (PluginChain& chain)
{
    juce::String key;
    for (int s = 0; s < kNumSlots; ++s)
        if (auto* p = chain.getPlugin (s))
        {
            juce::MemoryBlock state;
            p->getStateInformation (state);
            key << s << ':' << p->getPluginDescription().createIdentifierString() << ':' << state.toBase64Encoding() << ';';
        }
    return key;
}

void MainComponent::undoMix (bool redo)
{
    history.offer (captureMixText());   // a change from the last few hundred ms is a step too
    const auto state = redo ? history.redo() : history.undo();
    auto xml = juce::parseXML (MixHistory::mixPart (state));
    if (xml == nullptr)
    {
        showNote (redo ? "Nothing to redo" : "Nothing to undo");
        return;
    }
    // A paste step: put back each strip as it was then, plugins and their state included.
    if (auto copies = juce::parseXML (MixHistory::fullPart (state)))
    {
        for (auto* c : copies->getChildIterator())
        {
            const int s = c->getIntAttribute ("index", -1);
            if (! juce::isPositiveAndBelow (s, kNumStrips))
                continue;
            if (chainKey (*c) == chainKey (engine.getStrip (s).inserts))
                continue;   // same plugins in the same state: nothing to reload
            console->strips[(size_t) s]->closePluginEditors();
            Session::pasteStrip (*c, engine, s);
        }
        Session::save (engine);
    }
    Session::applyScene (*xml, engine);
    for (auto* x : xml->getChildWithTagNameIterator ("Strip"))
    {
        auto& strip = engine.getStrip (juce::jlimit (0, kNumStrips - 1, x->getIntAttribute ("index")));
        strip.name = x->getStringAttribute ("name", strip.name);
        strip.colour = x->getIntAttribute ("colour", strip.colour);
        strip.icon = juce::jlimit (0, StripIcons::count - 1, x->getIntAttribute ("icon", strip.icon));
    }
    for (auto* x : xml->getChildWithTagNameIterator ("Bus"))
    {
        auto& bus = engine.getBus (juce::jlimit (0, kNumBuses - 1, x->getIntAttribute ("index")));
        bus.customName = x->getStringAttribute ("customName", bus.customName);
        bus.colour = x->getIntAttribute ("colour", bus.colour);
        bus.icon = juce::jlimit (0, StripIcons::count - 1, x->getIntAttribute ("icon", bus.icon));
    }
    for (auto& s : console->strips) if (s->isVisible()) s->refreshFromStrip();
    for (auto& b : console->buses)  if (b->isVisible()) b->refreshFromBus();
    history.settle (captureMixText());
    showNote (redo ? "Redo" : "Undo");
}

void MainComponent::restartAudioEngine (bool fromUser)
{
    const auto error = engine.restartAudioDevices();
    engine.resetDropoutCounters();
    if (error.isNotEmpty())
        showNote ("Couldn't reopen the audio device: " + error);
    else
        showNote (fromUser ? "Audio engine restarted" : "Audio engine restarted automatically");
}

void MainComponent::globalFocusChanged (juce::Component* focused)
{
    if (focused != nullptr && AppSettings::get().lockControls() && console->isParentOf (focused))
        grabKeyboardFocus();
}

void MainComponent::applyLock()
{
    const bool locked = AppSettings::get().lockControls();
    console->setInterceptsMouseClicks (! locked, ! locked);   // the desk still scrolls
    if (locked && console->hasKeyboardFocus (true))
        grabKeyboardFocus();
}

// Load / Reset settings restart OpenMix: the file is applied at the next start (Session::load),
// so a half-loaded mix is never possible. A hidden PowerShell waits for this process to exit.
void MainComponent::restartApp()
{
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    const auto root = UpdateChecker::getStagingRoot();
    root.createDirectory();
    const auto scriptFile = root.getChildFile ("restart-openmix.ps1");

    juce::uint32 pid = 0;
   #ifdef _WIN32
    pid = (juce::uint32) GetCurrentProcessId();
   #endif

    juce::String err;
    if (! scriptFile.replaceWithText (UpdateInstaller::buildRestartHelperScript (pid, exe))
        || ! UpdateInstaller::launchDetachedScript (scriptFile, err))
    {
        showNote ("Couldn't restart OpenMix by itself. Close it and open it again.");
    }
    juce::JUCEApplication::getInstance()->systemRequestedQuit();
}

void MainComponent::loadSettings()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Load OpenMix settings", juce::File(), "*.xml");
    settingsChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        loadSessionFile (file, file.getFileName());
    });
}

void MainComponent::loadSessionFile (const juce::File& file, const juce::String& what)
{
    const auto xml = juce::parseXML (file);
    if (xml == nullptr || ! xml->hasTagName ("OpenMixSession"))
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Not an OpenMix settings file",
                                                file.getFileName() + " isn't a file saved by OpenMix.");
        return;
    }
    if (file.getParentDirectory() == Session::getWorkingFolder()
        && ! AppSettings::get().confirmDestructiveActions() && ! engine.getRecorder().isRecording())
    {
        if (Session::queueForNextStart (xml.get())) restartApp();
        else showNote ("Could not prepare the backup. Your current mix is unchanged.");
        return;
    }
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon).withTitle ("Load " + what + "?")
            .withMessage ("OpenMix restarts to load it. Your current settings are kept as session-backup.xml next to the session file.")
            .withButton ("Restart and load", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
        [safe, copy = std::make_shared<juce::XmlElement> (*xml)] (int result)
        {
            if (safe == nullptr || result != 1)
                return;
            if (Session::queueForNextStart (copy.get()))
                safe->restartApp();
            else
                safe->showNote ("Couldn't prepare the settings file");
        });
}

void MainComponent::offerExclusiveOutput()
{
    auto* main = engine.getDeviceManager().getCurrentAudioDevice();
    // ASIO or exclusive WASAPI: the main device plays within a few ms, so a shared output can't keep up.
    if (main == nullptr || ! (main->getTypeName().containsIgnoreCase ("ASIO") || main->getTypeName().containsIgnoreCase ("Exclusive"))
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0)
        return;

    const auto declined = AppSettings::get().exclusiveOfferDeclined();
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = engine.getBus (b);
        const auto device = bus.deviceName;
        if (! bus.active.load() || (BusTarget) bus.target.load() != BusTarget::Device || bus.exclusive
            || bus.sink == nullptr || isVirtualCableDeviceName (device)
            || declined.contains (device) || exclusiveOffered.contains (device))
            continue;

        exclusiveOffered.add (device);
        const auto busName = engine.getBusName (b);
        juce::Component::SafePointer<MainComponent> safe (this);
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon)
                .withTitle ("Try exclusive mode on " + busName + "?")
                .withMessage (device + " currently uses shared audio. Exclusive mode may reduce delay, "
                              "but other apps cannot play directly to this device while OpenMix uses it. "
                              "You can switch back in the output menu.")
                .withButton ("Try exclusive", 1).withButton ("Don't ask again", 2)
                .withButton ("Not now", 0).withAssociatedComponent (this),
            [safe, b, device, busName] (int result)
            {
                if (safe == nullptr) return;
                auto& target = safe->engine.getBus (b);
                if (target.deviceName != device || ! target.active.load()
                    || (BusTarget) target.target.load() != BusTarget::Device) return;
                if (result == 2) AppSettings::get().addExclusiveOfferDeclined (device);
                if (result != 1) return;
                if (! safe->engine.setBusExclusive (b, true))
                    safe->showNote (busName + (target.sink ? " is using shared audio." : " is disconnected. Check the output device."));
                for (auto& view : safe->console->buses)
                    view->refreshDevice();
                Session::save (safe->engine);
            });
        return;   // one question at a time
    }
}

void MainComponent::saveSettings()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Save OpenMix settings",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("OpenMix settings.xml"), "*.xml");
    settingsChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        Session::save (engine);
        Session::flush();
        showNote (Session::getFile().copyFileTo (file.withFileExtension ("xml")) ? "Settings saved to " + file.getFileName()
                                                                                 : "Couldn't save " + file.getFileName());
    });
}

void MainComponent::exportRigBundle()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Export OpenMix Rig Bundle (.openmix)",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("OpenMix Rig.openmix"), "*.openmix");
    settingsChooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [this] (const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File())
            return;
        if (! file.hasFileExtension (".openmix"))
            file = file.withFileExtension (".openmix");
        juce::String err;
        if (Session::exportRigBundle (engine, file, true, err))
            showNote ("Exported rig bundle: " + file.getFileName());
        else
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export failed", err);
    });
}

void MainComponent::importRigBundle()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Import OpenMix Rig Bundle (.openmix)",
        juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.openmix");
    settingsChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        juce::String err;
        if (Session::importRigBundle (file, engine, err))
        {
            hotkeys.load();
            console->relayout();
            for (auto& s : console->strips) s->refreshFromStrip();
            for (auto& b : console->buses)  b->refreshFromBus();
            console->soundboard.refresh();
            updateSceneButton();
            updateStatus();
            showNote ("Imported rig bundle: " + file.getFileName());
        }
        else
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Import failed", err);
        }
    });
}

void MainComponent::checkAutoSceneSwitch()
{
    if (! AppSettings::get().autoSceneSwitchEnabled() || engine.scenes.empty())
        return;

    bool anyRule = false;
    for (const auto& sc : engine.scenes)
        if (sc.autoAppExe.isNotEmpty())
            anyRule = true;
    if (! anyRule)
        return;

    const auto wexe = getForegroundAppExeName();
    if (wexe.empty())
        return;

    const juce::String fgExe (wexe.c_str());
    if (fgExe.equalsIgnoreCase (lastForegroundExe)
        || fgExe.equalsIgnoreCase ("explorer.exe")
        || fgExe.equalsIgnoreCase ("SearchHost.exe"))
        return;

    lastForegroundExe = fgExe;
    for (int i = 0; i < (int) engine.scenes.size(); ++i)
    {
        if (engine.scenes[(size_t) i].autoAppExe.equalsIgnoreCase (fgExe))
        {
            if (engine.currentScene != i)
            {
                recallScene (i);
                showNote ("Auto-scene \"" + engine.scenes[(size_t) i].name + "\" (" + fgExe + ")");
            }
            break;
        }
    }
}

void MainComponent::chooseSceneAutoApp (int sceneIndex)
{
    if (! juce::isPositiveAndBelow (sceneIndex, (int) engine.scenes.size()))
        return;

    const auto& sc = engine.scenes[(size_t) sceneIndex];
    auto* w = new juce::AlertWindow ("Auto-switch scene \"" + sc.name + "\"",
                                     "Enter the game or application executable name (e.g. VALORANT-Win64-Shipping.exe or obs64.exe). "
                                     "Leave blank to turn off automatic switching for this scene.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("exe", sc.autoAppExe, "Executable (.exe)");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, sceneIndex] (int result)
    {
        if (safe == nullptr || result != 1 || ! juce::isPositiveAndBelow (sceneIndex, (int) safe->engine.scenes.size()))
            return;
        auto exe = w->getTextEditorContents ("exe").trim();
        if (exe.isNotEmpty() && ! exe.endsWithIgnoreCase (".exe"))
            exe += ".exe";
        safe->engine.scenes[(size_t) sceneIndex].autoAppExe = exe;
        Session::save (safe->engine);
        safe->showNote (exe.isNotEmpty()
                            ? ("Scene \"" + safe->engine.scenes[(size_t) sceneIndex].name + "\" linked to " + exe)
                            : ("Cleared auto-app link on \"" + safe->engine.scenes[(size_t) sceneIndex].name + "\""));
    }), true);
}

void MainComponent::chooseStartupSettings()
{
    settingsChooser = std::make_unique<juce::FileChooser> ("Settings to load on startup", juce::File(), "*.xml");
    settingsChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [this] (const juce::FileChooser& fc)
    {
        const auto file = fc.getResult();
        if (file == juce::File())
            return;
        if (! Session::isSessionFile (file))
        {
            showNote (file.getFileName() + " isn't an OpenMix settings file");
            return;
        }
        AppSettings::get().setStartupSessionFile (file);
        showNote ("OpenMix will start with " + file.getFileName());
    });
}

void MainComponent::resetSettings()
{
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon).withTitle ("Reset settings?")
            .withMessage ("OpenMix restarts with a fresh desk: default strips and buses, no plugins or scenes. "
                          "Your current settings are kept as session-backup.xml, so you can load them again.")
            .withButton ("Restart and reset", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
        [safe] (int result)
        {
            if (safe == nullptr || result != 1)
                return;
            if (Session::queueForNextStart (nullptr))
                safe->restartApp();
            else
                safe->showNote ("Couldn't reset the settings");
        });
}

void MainComponent::stepScene (int delta)
{
    const int n = (int) engine.scenes.size();
    if (n == 0)
    {
        showNote ("No scenes yet. Press New to save the current mix as one.");
        return;
    }
    const int from = juce::isPositiveAndBelow (engine.currentScene, n) ? engine.currentScene : (delta > 0 ? -1 : n);
    recallScene ((from + delta + n) % n);
}

void MainComponent::showHotkeys()
{
    juce::Array<int> active;
    for (int s : engine.getStripDisplayOrder())
        if (engine.getStrip (s).active.load())
            active.add (s);

    juce::StringArray bNames;
    for (int b = 0; b < kNumBuses; ++b)
        bNames.add (engine.getBusName (b));

    juce::Array<int> activeBuses;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            activeBuses.add (b);

    auto* panel = new HotkeysPanel (hotkeys, stripNames(), active, sceneNames(), bNames, activeBuses);

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Hotkeys";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = false;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showSoundboardBrowser (int targetPad, int page)
{
    if (soundboardBrowserWindow != nullptr)
    {
        if (auto* browser = dynamic_cast<SoundboardBrowser*> (soundboardBrowserWindow->getContentComponent()))
            browser->setTargetPad (targetPad, page);
        soundboardBrowserWindow->toFront (true);
        return;
    }

    auto* panel = new SoundboardBrowser (engine, targetPad, page, [this]
    {
        if (console != nullptr)
            console->soundboard.refresh();
        Session::save (engine);
    });

    const auto inside = getScreenBounds().reduced (24, 40);
    panel->setSize (juce::jmin (820, inside.getWidth()),
                    juce::jmin (620, inside.getHeight() - 30));

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Soundboard Browser - Myinstants & Cache";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    soundboardBrowserWindow = o.launchAsync();
}

void MainComponent::resized()
{
    auto r = getLocalBounds();

    // Menu bar, left to right: name | Mixer View Setup | scene stepper (centre) |
    // Record, its options, Replay, Soundboard, update (right).
    headerArea = r.removeFromTop (44);
    auto header = headerArea.reduced (consolePad(), 0);
    constexpr int h = 28;
    header.removeFromLeft (126);

    for (auto* b : { &mixerMenuButton, &viewMenuButton, &setupMenuButton })
    {
        const int w = textWidthPx (Theme::ui (12.0f, true), b->getButtonText()) + 34;
        b->setBounds (header.removeFromLeft (w).withSizeKeepingCentre (w, h));
        header.removeFromLeft (6);
    }
    header.removeFromLeft (Theme::s2);

    const bool narrowHeader = getWidth() < 1140;
    const int updateW     = narrowHeader ? 104 : 124;
    const int soundboardW = narrowHeader ? 92  : 104;
    const int replayW     = narrowHeader ? 88  : 100;
    const int recordW     = narrowHeader ? 80  : 92;
    for (auto* d : { &closeDot, &maximiseDot, &minimiseDot })
    {
        const int w = OpenMixLookAndFeel::windowButtonW + 2;
        d->setBounds (header.removeFromRight (w).withSizeKeepingCentre (w, OpenMixLookAndFeel::windowButtonH));
        header.removeFromRight (d == &minimiseDot ? Theme::s3 : 0);
    }
    if (updateButton.isVisible())
    {
        updateButton.setBounds (header.removeFromRight (updateW).withSizeKeepingCentre (updateW, h));
        header.removeFromRight (Theme::s1);
    }
    soundboardButton.setBounds (header.removeFromRight (soundboardW).withSizeKeepingCentre (soundboardW, h));
    header.removeFromRight (Theme::s3);
    transportDividerX = header.getRight() + Theme::s3 / 2;
    replayButton.setBounds (header.removeFromRight (replayW).withSizeKeepingCentre (replayW, h));
    header.removeFromRight (Theme::s1);
    recordMenuButton.setBounds (header.removeFromRight (h).withSizeKeepingCentre (h, h));
    header.removeFromRight (2);
    recordButton.setBounds (header.removeFromRight (recordW).withSizeKeepingCentre (recordW, h));
    header.removeFromRight (Theme::s3);
    const int foldW = narrowHeader ? 52 : 60;
    foldButton.setBounds (header.removeFromRight (foldW).withSizeKeepingCentre (foldW, h));
    header.removeFromRight (Theme::s3);
    if (talkButton.isVisible())
    {
        const int talkW = narrowHeader ? 56 : 64;
        talkButton.setBounds (header.removeFromRight (talkW).withSizeKeepingCentre (talkW, h));
        header.removeFromRight (Theme::s3);
    }

    // Scene stepper in the middle of what's left.
    const int minStepperW = 2 * h + 80 + 2 * 56 + 4 * Theme::s1 + Theme::s2;
    const bool showStepper = header.getWidth() >= minStepperW;
    for (auto* b : std::initializer_list<juce::Component*> { &scenePrevButton, &sceneButton, &sceneNextButton, &sceneStoreButton, &sceneNewButton })
        b->setVisible (showStepper);
    if (showStepper)
    {
        const int sceneW = juce::jlimit (80, 220, header.getWidth() - 2 * h - 2 * 56 - 4 * Theme::s1 - Theme::s2);
        const int stepperW = h + Theme::s1 + sceneW + Theme::s1 + h + Theme::s2 + 56 + Theme::s1 + 56;
        auto stepper = header.withSizeKeepingCentre (juce::jmin (stepperW, header.getWidth()), h);
        scenePrevButton.setBounds (stepper.removeFromLeft (h));
        stepper.removeFromLeft (Theme::s1);
        sceneButton.setBounds (stepper.removeFromLeft (sceneW));
        stepper.removeFromLeft (Theme::s1);
        sceneNextButton.setBounds (stepper.removeFromLeft (h));
        stepper.removeFromLeft (Theme::s2);
        sceneStoreButton.setBounds (stepper.removeFromLeft (56));
        stepper.removeFromLeft (Theme::s1);
        sceneNewButton.setBounds (stepper.removeFromLeft (56));
    }
    r.removeFromTop (Theme::s2);

    // Bottom status bar: LIVE pill, CPU load meter, status badges, clickable remote service chips,
    // and the right-aligned audio device capsule (opens Audio settings).
    {
        auto bar = r.removeFromBottom (40);
        statusBar.setBounds (bar);
        if (toast.isVisible())
            toast.positionAbove ({ getWidth() / 2, bar.getY() - 10 });
        const int maxRight = juce::jmin (580, bar.getWidth() * 50 / 100);
        const int pillW = statusDisplay.idealWidth (maxRight);
        const bool showAudioPill = bar.getWidth() > 380;
        statusDisplay.setVisible (showAudioPill);
        if (showAudioPill)
        {
            statusDisplay.setBounds (bar.withLeft (bar.getRight() - consolePad() - pillW)
                                        .withRight (bar.getRight() - consolePad())
                                        .withSizeKeepingCentre (pillW, 26));
            statusDisplay.toFront (false);
            statusBar.setReservedRight (pillW + 16);
        }
        else
        {
            statusBar.setReservedRight (0);
        }
    }
    r.removeFromBottom (Theme::s2);

    // Sidebar: shown when wanted and the desk still fits beside it (else the window is too
    // narrow and it steps aside, unless it was opened by hand there). When a widened sidebar
    // would crowd a narrowed window, fit it back toward minW before hiding or cramping the desk.
    {
        auto& animator = juce::Desktop::getInstance().getAnimator();
        animator.cancelAnimation (&consoleView, false);
        animator.cancelAnimation (&sidebarView, false);
        sidebarView.setAlpha (1.0f);
        const int prefSideW = SideBar::width();
        const int minDeskW = console->minimumWidth();
        const int margin = 2 * Theme::s2;
        const bool roomAtMin = r.getWidth() - SideBar::minW - margin >= minDeskW;
        if (r.getWidth() - prefSideW - margin >= minDeskW)
            sidebarPinned = false;
        const bool show = AppSettings::get().sidebarShown() && (roomAtMin || sidebarPinned);
        sidebarView.setVisible (show);
        soundboardButton.setToggleState (show, juce::dontSendNotification);
        if (show)
        {
            const int sideW = roomAtMin
                ? juce::jlimit (SideBar::minW, prefSideW, r.getWidth() - minDeskW - margin)
                : juce::jmin (prefSideW, juce::jmax (SideBar::minW, (r.getWidth() - margin) * 58 / 100));
            // A panel floating clear of the desk, the header, the status bar and the window's edge.
            const auto area = r.removeFromRight (juce::jmin (sideW, r.getWidth() - Theme::s2) + Theme::s2).withTrimmedRight (Theme::s2);
            r.removeFromRight (Theme::s2);
            sidebarView.setBounds (area);
            const int vpH = sidebarView.viewportAvailableHeight (area.getHeight());
            const int contentH = sidebar.contentHeight (area.getWidth());
            const bool scroll = contentH > vpH;
            sidebar.setSize (area.getWidth() - (scroll ? sidebarView.getScrollBarThickness() + 2 : 0),
                             juce::jmax (vpH, contentH));
            sidebar.resized();   // a section may have been switched on or off at the same size
        }
    }
    consoleView.setBounds (r);
    const int minW = console->minimumWidth();
    console->setSize (juce::jmax (r.getWidth() - (r.getHeight() < console->minimumHeight() ? consoleView.getScrollBarThickness() : 0), minW),
                      juce::jmax (r.getHeight() - (r.getWidth() < minW ? consoleView.getScrollBarThickness() : 0),
                                  console->minimumHeight()));
    if (commandPalette != nullptr)
        commandPalette->setBounds (getLocalBounds());
}
