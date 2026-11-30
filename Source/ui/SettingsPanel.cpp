#include "ui/SettingsPanel.h"
#include "ui/Widgets.h"
#include "ui/Panels.h"
#include "app/AppSettings.h"
#include "app/Session.h"
#include "app/RemoteServer.h"
#include "creator/Recorder.h"
#include "ui/Theme.h"

namespace
{
    constexpr int kSidebarW = 198;
    constexpr int kHeaderH  = 54;
    constexpr int kPad      = 16;
    constexpr int kCardPad  = 14;
    constexpr int kCardGap  = 12;
    constexpr int kLegendH  = 18;
    constexpr int kRowH     = 28;
    constexpr int kRowGap   = 8;

    const char* tabTitle (SettingsPanel::Tab tab)
    {
        switch (tab)
        {
            case SettingsPanel::Tab::General: return "General";
            case SettingsPanel::Tab::Console: return "Console & UI";
            case SettingsPanel::Tab::Audio:   return "Audio & Recording";
            case SettingsPanel::Tab::Plugins: return "Plugins";
            case SettingsPanel::Tab::Remote:  return "Remote & MIDI";
            case SettingsPanel::Tab::About:   return "Updates & About";
        }
        return "";
    }

    const char* tabSubtitle (SettingsPanel::Tab tab)
    {
        switch (tab)
        {
            case SettingsPanel::Tab::General: return "Startup behavior, tray mode, window options, and session backups.";
            case SettingsPanel::Tab::Console: return "Theme, desk density, meter peak hold, scene fades, and monitoring.";
            case SettingsPanel::Tab::Audio:   return "Audio driver recovery, multi-track WAV recording, and instant replay.";
            case SettingsPanel::Tab::Plugins: return "VST3 plugin scanner, folders, crash probing, and worker sandboxing.";
            case SettingsPanel::Tab::Remote:  return "Browser/phone remote, Open Sound Control (OSC), and MIDI mapping.";
            case SettingsPanel::Tab::About:   return "Release checks, diagnostic logs, data directories, and version info.";
        }
        return "";
    }

    void drawTabIcon (juce::Graphics& g, SettingsPanel::Tab tab, juce::Rectangle<float> area, juce::Colour col)
    {
        const auto box = area.withSizeKeepingCentre (15.0f, 15.0f);
        const float x = box.getX(), y = box.getY(), w = box.getWidth(), h = box.getHeight();
        const float cx = box.getCentreX(), cy = box.getCentreY();
        const juce::PathStrokeType stroke (1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour (col);
        juce::Path p;

        switch (tab)
        {
            case SettingsPanel::Tab::General:
            {
                // Three horizontal sliders
                for (int i = 0; i < 3; ++i)
                {
                    const float ry = y + 2.5f + (float) i * 5.0f;
                    const float kx = x + (i == 1 ? 0.68f : i == 0 ? 0.32f : 0.48f) * w;
                    p.startNewSubPath (x + 1.0f, ry);
                    p.lineTo (x + w - 1.0f, ry);
                    g.fillEllipse (kx - 2.0f, ry - 2.0f, 4.0f, 4.0f);
                }
                g.strokePath (p, stroke);
                break;
            }
            case SettingsPanel::Tab::Console:
            {
                // Three console channel columns
                for (int i = 0; i < 3; ++i)
                {
                    const float rx = x + 1.0f + (float) i * 5.0f;
                    g.drawRoundedRectangle (rx, y + 1.5f, 3.4f, h - 3.0f, 1.0f, 1.3f);
                }
                break;
            }
            case SettingsPanel::Tab::Audio:
            {
                // Audio waveform bars
                const float heights[] { 0.35f, 0.75f, 1.0f, 0.60f, 0.40f };
                for (int i = 0; i < 5; ++i)
                {
                    const float bh = h * heights[i];
                    const float bx = x + 1.2f + (float) i * 3.1f;
                    g.fillRoundedRectangle (bx, cy - bh * 0.5f, 1.8f, bh, 0.9f);
                }
                break;
            }
            case SettingsPanel::Tab::Plugins:
            {
                // Audio plug / module block
                p.addRoundedRectangle (x + 2.5f, y + 4.5f, w - 5.0f, h - 6.0f, 2.0f);
                p.startNewSubPath (x + 5.0f, y + 1.5f); p.lineTo (x + 5.0f, y + 4.5f);
                p.startNewSubPath (x + w - 5.0f, y + 1.5f); p.lineTo (x + w - 5.0f, y + 4.5f);
                p.startNewSubPath (cx, y + h - 1.5f); p.lineTo (cx, y + h + 0.5f);
                g.strokePath (p, stroke);
                break;
            }
            case SettingsPanel::Tab::Remote:
            {
                // Broadcast / network waves + node
                g.fillEllipse (cx - 1.8f, y + h - 4.5f, 3.6f, 3.6f);
                p.addCentredArc (cx, y + h - 2.7f, 5.2f, 5.2f, 0.0f, -0.75f, 0.75f, true);
                p.addCentredArc (cx, y + h - 2.7f, 9.0f, 9.0f, 0.0f, -0.75f, 0.75f, true);
                g.strokePath (p, stroke);
                break;
            }
            case SettingsPanel::Tab::About:
            {
                // Circle with 'i'
                g.drawEllipse (box.reduced (1.0f), 1.4f);
                g.fillEllipse (cx - 1.0f, y + 3.8f, 2.0f, 2.0f);
                g.fillRoundedRectangle (cx - 0.9f, y + 7.0f, 1.8f, 4.6f, 0.8f);
                break;
            }
        }
    }
}

class SettingsPanel::NavButton : public juce::Button
{
public:
    NavButton (Tab t, const char* label) : juce::Button (label), tab (t)
    {
        makeClickable (*this);
        setWantsKeyboardFocus (true);
    }

    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        const auto& t = Theme::p();
        const bool active = getToggleState();
        const auto r = getLocalBounds().toFloat().reduced (0.5f);

        if (active || highlighted || down)
        {
            auto fill = active ? (t.dark ? t.raised.withAlpha (0.95f) : juce::Colours::white)
                      : down   ? t.raised.darker (0.06f)
                               : (t.dark ? t.raised.withAlpha (0.48f) : t.panel.brighter (0.04f));
            g.setColour (fill);
            g.fillRoundedRectangle (r, Theme::controlRadius);

            if (active)
            {
                g.setColour (t.line.interpolatedWith (t.controlEdge, 0.35f));
                g.drawRoundedRectangle (r, Theme::controlRadius, 1.0f);
                g.setColour (t.accent);
                g.fillRoundedRectangle (r.getX() + 3.0f, r.getCentreY() - 8.0f, 3.0f, 16.0f, 1.5f);
            }
        }

        const auto fg = active ? t.text : highlighted ? t.text : t.textDim;
        const auto iconCol = active ? t.accent : fg;
        auto inner = getLocalBounds().reduced (12, 0);
        drawTabIcon (g, tab, inner.removeFromLeft (18).toFloat(), iconCol);
        inner.removeFromLeft (8);

        g.setFont (Theme::ui (13.0f, active));
        g.setColour (fg);
        g.drawText (getButtonText(), inner, juce::Justification::centredLeft, true);

        if (hasKeyboardFocus (false))
            Theme::drawFocusRing (g, r);
    }

    Tab tab;
};

SettingsPanel::SettingsPanel (MixerEngine& e, Callbacks callbacks, MidiControl* midi,
                              bool updateAvailable, juce::String updateVersion, Tab initialTab)
    : engine (e), midiControl (midi), cb (std::move (callbacks)),
      activeTab (initialTab), availableVersion (std::move (updateVersion)), hasAvailableUpdate (updateAvailable)
{
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    content.setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    for (int i = 0; i < numTabs; ++i)
    {
        const auto t = (Tab) i;
        auto btn = std::make_unique<NavButton> (t, tabTitle (t));
        btn->setTitle (juce::String (tabTitle (t)) + " settings");
        btn->onClick = [this, t] { selectTab (t); };
        addAndMakeVisible (*btn);
        navButtons[(size_t) i] = std::move (btn);
    }

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    addAndMakeVisible (viewport);

    auto& s = AppSettings::get();

    // --- Tab 0: General ---
    startWithWindows.setToggleState (s.startWithWindows(), juce::dontSendNotification);
    startWithWindows.onClick = [this] { AppSettings::get().setStartWithWindows (startWithWindows.getToggleState()); };

    startMinimized.setToggleState (s.startMinimized(), juce::dontSendNotification);
    startMinimized.onClick = [this] { AppSettings::get().setStartMinimized (startMinimized.getToggleState()); };

    closeToTray.setToggleState (s.closeToTray(), juce::dontSendNotification);
    closeToTray.onClick = [this] { AppSettings::get().setCloseToTray (closeToTray.getToggleState()); };

    alwaysOnTop.setToggleState (s.alwaysOnTop(), juce::dontSendNotification);
    alwaysOnTop.onClick = [this]
    {
        AppSettings::get().setAlwaysOnTop (alwaysOnTop.getToggleState());
        if (cb.appearanceChanged) cb.appearanceChanged();
    };

    lockControls.setToggleState (s.lockControls(), juce::dontSendNotification);
    lockControls.onClick = [this]
    {
        AppSettings::get().setLockControls (lockControls.getToggleState());
        if (cb.appearanceChanged) cb.appearanceChanged();
    };

    confirmDestructive.setToggleState (s.confirmDestructiveActions(), juce::dontSendNotification);
    confirmDestructive.onClick = [this] { AppSettings::get().setConfirmDestructiveActions (confirmDestructive.getToggleState()); };

    for (auto* t : { &startWithWindows, &startMinimized, &closeToTray, &alwaysOnTop, &lockControls, &confirmDestructive })
    {
        makeClickable (*t);
        content.addChildComponent (t);
    }

    startupSessionBox.setReadOnly (true);
    startupSessionBox.setFont (Theme::mono (11.5f));
    startupSessionBox.setIndents (7, 5);
    startupSessionBox.setTitle ("Startup session path");
    content.addChildComponent (startupSessionBox);

    makeClickable (chooseStartupBtn);
    chooseStartupBtn.setTooltip ("Choose an OpenMix .xml session file to load at every launch.");
    chooseStartupBtn.onClick = [this]
    {
        fileChooser = std::make_unique<juce::FileChooser> ("Choose startup OpenMix session", juce::File(), "*.xml");
        juce::Component::SafePointer<SettingsPanel> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                  [safe] (const juce::FileChooser& fc)
        {
            if (safe == nullptr) return;
            const auto f = fc.getResult();
            if (f == juce::File()) return;
            if (! Session::isSessionFile (f))
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                    "Invalid session file", f.getFileName() + " is not an OpenMix session file.");
                return;
            }
            AppSettings::get().setStartupSessionFile (f);
            safe->updateStartupSessionUi();
        });
    };
    content.addChildComponent (chooseStartupBtn);

    makeButtonVariant (clearStartupBtn, "subtle");
    clearStartupBtn.setTooltip ("Restore the last active mix automatically on startup.");
    clearStartupBtn.onClick = [this]
    {
        AppSettings::get().setStartupSessionFile ({});
        updateStartupSessionUi();
    };
    content.addChildComponent (clearStartupBtn);
    updateStartupSessionUi();

    makeClickable (importSessionBtn);
    importSessionBtn.onClick = [this] { if (cb.importSession) cb.importSession(); };
    makeClickable (exportSessionBtn);
    exportSessionBtn.onClick = [this] { if (cb.exportSession) cb.exportSession(); };
    makeButtonVariant (resetSessionBtn, "danger");
    resetSessionBtn.onClick = [this] { if (cb.resetSession) cb.resetSession(); };
    for (auto* b : { &importSessionBtn, &exportSessionBtn, &resetSessionBtn })
        content.addChildComponent (b);

    // --- Tab 1: Console & UI ---
    darkThemeBtn.setConnectedEdges (juce::Button::ConnectedOnRight);
    lightThemeBtn.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &darkThemeBtn, &lightThemeBtn })
    {
        makeLamp (*b, "key");
        content.addChildComponent (b);
    }
    auto syncThemeBtns = [this]
    {
        darkThemeBtn.setToggleState (Theme::isDark(), juce::dontSendNotification);
        lightThemeBtn.setToggleState (! Theme::isDark(), juce::dontSendNotification);
    };
    syncThemeBtns();
    darkThemeBtn.onClick = [this, syncThemeBtns]
    {
        if (! Theme::isDark())
        {
            Theme::setDark (true);
            if (cb.applyTheme) cb.applyTheme();
        }
        syncThemeBtns();
        repaint();
        content.repaint();
    };
    lightThemeBtn.onClick = [this, syncThemeBtns]
    {
        if (Theme::isDark())
        {
            Theme::setDark (false);
            if (cb.applyTheme) cb.applyTheme();
        }
        syncThemeBtns();
        repaint();
        content.repaint();
    };

    standardDeskBtn.setConnectedEdges (juce::Button::ConnectedOnRight);
    compactDeskBtn.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &standardDeskBtn, &compactDeskBtn })
    {
        makeLamp (*b, "key");
        content.addChildComponent (b);
    }
    auto syncDensityBtns = [this]
    {
        const bool compact = AppSettings::get().compactMode();
        standardDeskBtn.setToggleState (! compact, juce::dontSendNotification);
        compactDeskBtn.setToggleState (compact, juce::dontSendNotification);
    };
    syncDensityBtns();
    standardDeskBtn.onClick = [this, syncDensityBtns]
    {
        AppSettings::get().setCompactMode (false);
        Theme::setCompact (false);
        syncDensityBtns();
        if (cb.appearanceChanged) cb.appearanceChanged();
    };
    compactDeskBtn.onClick = [this, syncDensityBtns]
    {
        AppSettings::get().setCompactMode (true);
        Theme::setCompact (true);
        syncDensityBtns();
        if (cb.appearanceChanged) cb.appearanceChanged();
    };

    showSoundboard.setToggleState (s.soundboardShown(), juce::dontSendNotification);
    showSoundboard.onClick = [this]
    {
        AppSettings::get().setSoundboardShown (showSoundboard.getToggleState());
        if (cb.appearanceChanged) cb.appearanceChanged();
    };
    makeClickable (showSoundboard);
    content.addChildComponent (showSoundboard);

    modernFontBtn.setConnectedEdges (juce::Button::ConnectedOnRight);
    systemFontBtn.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &modernFontBtn, &systemFontBtn })
    {
        makeLamp (*b, "key");
        content.addChildComponent (b);
    }
    auto syncFontBtns = [this]
    {
        const bool mod = AppSettings::get().modernFont();
        modernFontBtn.setToggleState (mod, juce::dontSendNotification);
        systemFontBtn.setToggleState (! mod, juce::dontSendNotification);
    };
    syncFontBtns();
    modernFontBtn.onClick = [this, syncFontBtns]
    {
        AppSettings::get().setModernFont (true);
        Fonts::setModernFontEnabled (true);
        syncFontBtns();
        if (cb.appearanceChanged) cb.appearanceChanged();
        repaint();
        content.repaint();
    };
    systemFontBtn.onClick = [this, syncFontBtns]
    {
        AppSettings::get().setModernFont (false);
        Fonts::setModernFontEnabled (false);
        syncFontBtns();
        if (cb.appearanceChanged) cb.appearanceChanged();
        repaint();
        content.repaint();
    };

    smoothAaBtn.setConnectedEdges (juce::Button::ConnectedOnRight);
    hintedFontBtn.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &smoothAaBtn, &hintedFontBtn })
    {
        makeLamp (*b, "key");
        content.addChildComponent (b);
    }
    auto syncAaBtns = [this]
    {
        const bool sm = AppSettings::get().smoothFontAA();
        smoothAaBtn.setToggleState (sm, juce::dontSendNotification);
        hintedFontBtn.setToggleState (! sm, juce::dontSendNotification);
    };
    syncAaBtns();
    smoothAaBtn.onClick = [this, syncAaBtns]
    {
        AppSettings::get().setSmoothFontAA (true);
        Fonts::setSmoothAntiAliasing (true);
        syncAaBtns();
        if (cb.appearanceChanged) cb.appearanceChanged();
        repaint();
        content.repaint();
    };
    hintedFontBtn.onClick = [this, syncAaBtns]
    {
        AppSettings::get().setSmoothFontAA (false);
        Fonts::setSmoothAntiAliasing (false);
        syncAaBtns();
        if (cb.appearanceChanged) cb.appearanceChanged();
        repaint();
        content.repaint();
    };

    meterHoldBox.addItem ("Off (live peak only)", 1);
    meterHoldBox.addItem ("Standard (1.5 s)", 2);
    meterHoldBox.addItem ("Long (4.0 s)", 3);
    meterHoldBox.addItem ("Infinite (click meter to clear)", 4);
    meterHoldBox.setSelectedId (s.meterPeakHoldMode() + 1, juce::dontSendNotification);
    meterHoldBox.setTitle ("Meter peak hold");
    makeClickable (meterHoldBox);
    meterHoldBox.onChange = [this]
    {
        AppSettings::get().setMeterPeakHoldMode (meterHoldBox.getSelectedId() - 1);
    };
    content.addChildComponent (meterHoldBox);

    silenceAlert.setToggleState (s.silenceAlertEnabled(), juce::dontSendNotification);
    silenceAlert.onClick = [this] { AppSettings::get().setSilenceAlertEnabled (silenceAlert.getToggleState()); };
    makeClickable (silenceAlert);
    content.addChildComponent (silenceAlert);

    static constexpr int kFadeChoicesMs[] { 0, 250, 500, 1000, 2000, 5000 };
    const char* const kFadeLabels[] { "Instant (0 s)", "0.25 s", "0.5 s", "1.0 s", "2.0 s", "5.0 s" };
    int fadeSel = 1;
    for (int i = 0; i < 6; ++i)
    {
        sceneFadeBox.addItem (kFadeLabels[i], i + 1);
        if (s.sceneFadeMs() == kFadeChoicesMs[i])
            fadeSel = i + 1;
    }
    sceneFadeBox.setSelectedId (fadeSel, juce::dontSendNotification);
    sceneFadeBox.setTitle ("Scene crossfade time");
    makeClickable (sceneFadeBox);
    sceneFadeBox.onChange = [this]
    {
        const int idx = sceneFadeBox.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (idx, 6))
            AppSettings::get().setSceneFadeMs (kFadeChoicesMs[idx]);
    };
    content.addChildComponent (sceneFadeBox);

    soloAflBtn.setConnectedEdges (juce::Button::ConnectedOnRight);
    soloPflBtn.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &soloAflBtn, &soloPflBtn })
    {
        makeLamp (*b, "key");
        content.addChildComponent (b);
    }
    auto syncSoloBtns = [this]
    {
        const bool pfl = engine.soloPreFader.load();
        soloAflBtn.setToggleState (! pfl, juce::dontSendNotification);
        soloPflBtn.setToggleState (pfl, juce::dontSendNotification);
    };
    syncSoloBtns();
    soloAflBtn.onClick = [this, syncSoloBtns]
    {
        engine.soloPreFader.store (false);
        Session::save (engine);
        syncSoloBtns();
    };
    soloPflBtn.onClick = [this, syncSoloBtns]
    {
        engine.soloPreFader.store (true);
        Session::save (engine);
        syncSoloBtns();
    };

    static constexpr float kDimDbChoices[] { -10.0f, -15.0f, -20.0f, -30.0f, -40.0f };
    int dimSel = 3;
    for (int i = 0; i < 5; ++i)
    {
        monitorDimBox.addItem (juce::String ((int) kDimDbChoices[i]) + " dB", i + 1);
        if (std::abs (engine.monitorDimDb.load() - kDimDbChoices[i]) < 0.5f)
            dimSel = i + 1;
    }
    monitorDimBox.setSelectedId (dimSel, juce::dontSendNotification);
    monitorDimBox.setTitle ("Monitor dim attenuation");
    makeClickable (monitorDimBox);
    monitorDimBox.onChange = [this]
    {
        const int idx = monitorDimBox.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (idx, 5))
        {
            engine.monitorDimDb.store (kDimDbChoices[idx]);
            Session::save (engine);
        }
    };
    content.addChildComponent (monitorDimBox);

    hotkeysButton.setTooltip ("Global hotkeys for mute, push to talk, soundboard pads, recording and scenes.");
    hotkeysButton.onClick = [this] { if (cb.openHotkeys) cb.openHotkeys(); };
    makeButtonVariant (hotkeysButton, "primary");
    content.addChildComponent (hotkeysButton);

    routingButton.setTooltip ("Open the full strip-to-bus and bus-to-bus routing matrix.");
    routingButton.onClick = [this] { if (cb.openRouting) cb.openRouting(); };
    makeClickable (routingButton);
    content.addChildComponent (routingButton);

    // --- Tab 2: Audio & Recording ---
    makeButtonVariant (audioSettingsBtn, "primary");
    audioSettingsBtn.onClick = [this] { if (cb.openAudioSettings) cb.openAudioSettings(); };
    content.addChildComponent (audioSettingsBtn);

    makeClickable (restartEngineBtn);
    restartEngineBtn.onClick = [this]
    {
        if (cb.restartAudioEngine) cb.restartAudioEngine();
        updateAudioSummary();
    };
    content.addChildComponent (restartEngineBtn);

    autoRestartBox.addItem ("Off (manual restart only)", 1);
    autoRestartBox.addItem ("When the main audio device stops", 2);
    autoRestartBox.addItem ("Whenever Windows audio devices change", 3);
    autoRestartBox.setSelectedId (s.autoRestart() + 1, juce::dontSendNotification);
    autoRestartBox.setTitle ("Auto-restart audio engine");
    makeClickable (autoRestartBox);
    autoRestartBox.onChange = [this] { AppSettings::get().setAutoRestart (autoRestartBox.getSelectedId() - 1); };
    content.addChildComponent (autoRestartBox);

    recordWhatBox.addItem ("Every active bus (one WAV each)", 1);
    recordWhatBox.addItem ("Every active strip (one WAV each)", 2);
    recordWhatBox.addItem ("All active buses and strips", 3);
    recordWhatBox.setSelectedId (s.recordWhat() + 1, juce::dontSendNotification);
    recordWhatBox.setTitle ("Recording tracks");
    makeClickable (recordWhatBox);
    recordWhatBox.onChange = [this]
    {
        AppSettings::get().setRecordWhat (recordWhatBox.getSelectedId() - 1);
        if (cb.recordingChanged) cb.recordingChanged();
    };
    content.addChildComponent (recordWhatBox);

    recordBitDepthBox.addItem ("16-bit PCM", 1);
    recordBitDepthBox.addItem ("24-bit PCM (recommended)", 2);
    recordBitDepthBox.addItem ("32-bit IEEE Float", 3);
    recordBitDepthBox.setSelectedId (s.recordBitDepth() == 16 ? 1 : s.recordBitDepth() == 32 ? 3 : 2, juce::dontSendNotification);
    recordBitDepthBox.setTitle ("Recording WAV bit depth");
    makeClickable (recordBitDepthBox);
    recordBitDepthBox.onChange = [this]
    {
        const int id = recordBitDepthBox.getSelectedId();
        AppSettings::get().setRecordBitDepth (id == 1 ? 16 : id == 3 ? 32 : 24);
        if (cb.recordingChanged) cb.recordingChanged();
    };
    content.addChildComponent (recordBitDepthBox);

    recordingsFolderBox.setReadOnly (true);
    recordingsFolderBox.setFont (Theme::mono (11.5f));
    recordingsFolderBox.setIndents (7, 5);
    recordingsFolderBox.setTitle ("Recordings directory");
    content.addChildComponent (recordingsFolderBox);

    makeClickable (browseRecFolderBtn);
    browseRecFolderBtn.onClick = [this]
    {
        fileChooser = std::make_unique<juce::FileChooser> ("Choose recordings folder", Recorder::getRecordingsFolder());
        juce::Component::SafePointer<SettingsPanel> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe] (const juce::FileChooser& fc)
        {
            if (safe == nullptr) return;
            const auto dir = fc.getResult();
            if (dir == juce::File()) return;
            AppSettings::get().setRecordingsFolder (dir);
            safe->updateRecordingsFolderUi();
            if (safe->cb.recordingChanged) safe->cb.recordingChanged();
        });
    };
    content.addChildComponent (browseRecFolderBtn);

    makeButtonVariant (resetRecFolderBtn, "subtle");
    resetRecFolderBtn.onClick = [this]
    {
        AppSettings::get().setRecordingsFolder ({});
        updateRecordingsFolderUi();
        if (cb.recordingChanged) cb.recordingChanged();
    };
    content.addChildComponent (resetRecFolderBtn);

    makeClickable (openRecFolderBtn);
    openRecFolderBtn.onClick = []
    {
        auto dir = Recorder::getRecordingsFolder();
        dir.createDirectory();
        dir.startAsProcess();
    };
    content.addChildComponent (openRecFolderBtn);
    updateRecordingsFolderUi();

    static constexpr int kReplayChoicesSec[] { 0, 15, 30, 60, 120, 300 };
    const char* const kReplayLabels[] { "Off", "Last 15 seconds", "Last 30 seconds", "Last 60 seconds", "Last 2 minutes", "Last 5 minutes" };
    int replaySel = 1;
    for (int i = 0; i < 6; ++i)
    {
        replaySecondsBox.addItem (kReplayLabels[i], i + 1);
        if (s.replaySeconds() == kReplayChoicesSec[i])
            replaySel = i + 1;
    }
    replaySecondsBox.setSelectedId (replaySel, juce::dontSendNotification);
    replaySecondsBox.setTitle ("Instant replay duration");
    makeClickable (replaySecondsBox);
    replaySecondsBox.onChange = [this]
    {
        const int idx = replaySecondsBox.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (idx, 6))
        {
            AppSettings::get().setReplaySeconds (kReplayChoicesSec[idx]);
            if (cb.recordingChanged) cb.recordingChanged();
        }
    };
    content.addChildComponent (replaySecondsBox);

    replayBusBox.setTitle ("Replay source bus");
    makeClickable (replayBusBox);
    replayBusBox.onChange = [this]
    {
        const int id = replayBusBox.getSelectedId();
        if (id > 0)
        {
            AppSettings::get().setReplayBus (id - 1);
            if (cb.recordingChanged) cb.recordingChanged();
        }
    };
    content.addChildComponent (replayBusBox);
    refreshReplayBuses();
    updateAudioSummary();

    // --- Tab 3: Plugins ---
    makeButtonVariant (scanButton, "primary");
    scanButton.onClick  = [this] { engine.getScanner().startScan (false); updateScanText(); };
    makeClickable (retryButton);
    retryButton.onClick = [this] { engine.getScanner().startScan (true);  updateScanText(); };
    makeClickable (presetsFolderBtn);
    presetsFolderBtn.onClick = []
    {
        auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("OpenMix Presets");
        dir.createDirectory();
        dir.startAsProcess();
    };
    makeClickable (pluginsFolderBtn);
    pluginsFolderBtn.onClick = []
    {
        juce::File ("C:\\Program Files\\Common Files\\VST3").startAsProcess();
#if OPENMIX_VST2_ENABLED
        juce::File ("C:\\Program Files\\Steinberg\\VstPlugins").startAsProcess();
        juce::File ("C:\\Program Files\\VstPlugins").startAsProcess();
#endif
    };
    for (auto* b : { &scanButton, &retryButton, &presetsFolderBtn, &pluginsFolderBtn })
        content.addChildComponent (b);

    pluginProbe.setToggleState (s.pluginProbeEnabled(), juce::dontSendNotification);
    pluginProbe.onClick = [this] { AppSettings::get().setPluginProbeEnabled (pluginProbe.getToggleState()); };
    makeClickable (pluginProbe);
    content.addChildComponent (pluginProbe);

    pluginSandbox.setToggleState (s.pluginSandboxEnabled(), juce::dontSendNotification);
    pluginSandbox.setTooltip ("Runs plugin audio in isolated child processes. Off by default for zero IPC latency and lower CPU/RAM.");
    pluginSandbox.onClick = [this]
    {
        const bool on = pluginSandbox.getToggleState();
        AppSettings::get().setPluginSandboxEnabled (on);
        engine.setPluginSandboxEnabled (on);
    };
    makeClickable (pluginSandbox);
    content.addChildComponent (pluginSandbox);

    // --- Tab 4: Remote & MIDI ---
    for (auto* port : { &oscPort, &wsPort })
    {
        port->setFont (Theme::mono (12.5f));
        port->setIndents (7, 5);
    }

    wsEnabled.setToggleState (s.wsEnabled(), juce::dontSendNotification);
    wsEnabled.onClick = [this]
    {
        AppSettings::get().setWsEnabled (wsEnabled.getToggleState());
        if (cb.remoteChanged) cb.remoteChanged();
        updatePhoneLinkUi();
    };
    makeClickable (wsEnabled);
    content.addChildComponent (wsEnabled);

    wsPort.setFont (Theme::mono (12.0f));
    wsPort.setIndents (8, 5);
    wsPort.setText (juce::String (s.wsPort()), false);
    wsPort.setInputRestrictions (5, "0123456789");
    wsPort.setTitle ("WebSocket / phone remote port");
    wsPort.setJustification (juce::Justification::centredLeft);
    auto commitWsPort = [this]
    {
        const int port = wsPort.getText().getIntValue();
        if (port < 1024 || port > 65535)
        {
            wsPort.setText (juce::String (AppSettings::get().wsPort()), false);
            return;
        }
        if (port != AppSettings::get().wsPort())
        {
            AppSettings::get().setWsPort (port);
            if (cb.remoteChanged) cb.remoteChanged();
            updatePhoneLinkUi();
        }
    };
    wsPort.onReturnKey = commitWsPort;
    wsPort.onFocusLost = commitWsPort;
    content.addChildComponent (wsPort);

    wsUrlBox.setReadOnly (true);
    wsUrlBox.setFont (Theme::mono (12.0f));
    wsUrlBox.setIndents (7, 5);
    wsUrlBox.setTitle ("Phone remote URL");
    content.addChildComponent (wsUrlBox);

    makeClickable (copyPhoneUrlButton);
    copyPhoneUrlButton.onClick = [this]
    {
        const auto url = RemoteServer::getPrimaryUrl (AppSettings::get().wsPort());
        juce::SystemClipboard::copyTextToClipboard (url);
        copyPhoneUrlButton.setButtonText ("Copied!");
        juce::Component::SafePointer<SettingsPanel> safe (this);
        juce::Timer::callAfterDelay (1400, [safe]
        {
            if (safe != nullptr)
                safe->copyPhoneUrlButton.setButtonText ("Copy link");
        });
    };
    content.addChildComponent (copyPhoneUrlButton);

    makeButtonVariant (qrPhoneButton, "primary");
    qrPhoneButton.onClick = [this]
    {
        const auto port = AppSettings::get().wsPort();
        const auto urls = RemoteServer::getReachableUrls (port);
        auto panel = std::make_unique<PhoneRemotePanel> (urls, AppSettings::get().wsEnabled(), port);
        auto* top = getTopLevelComponent();
        if (top != nullptr)
            juce::CallOutBox::launchAsynchronously (std::move (panel), top->getLocalArea (&qrPhoneButton, qrPhoneButton.getLocalBounds()), top);
    };
    content.addChildComponent (qrPhoneButton);
    updatePhoneLinkUi();

    oscEnabled.setToggleState (s.oscEnabled(), juce::dontSendNotification);
    oscEnabled.onClick = [this]
    {
        AppSettings::get().setOscEnabled (oscEnabled.getToggleState());
        if (cb.remoteChanged) cb.remoteChanged();
    };
    makeClickable (oscEnabled);
    content.addChildComponent (oscEnabled);

    oscPort.setFont (Theme::mono (12.0f));
    oscPort.setIndents (8, 5);
    oscPort.setText (juce::String (s.oscPort()), false);
    oscPort.setInputRestrictions (5, "0123456789");
    oscPort.setTitle ("OSC UDP port");
    oscPort.setJustification (juce::Justification::centredLeft);
    auto commitOscPort = [this]
    {
        const int port = oscPort.getText().getIntValue();
        if (port < 1024 || port > 65535)
        {
            oscPort.setText (juce::String (AppSettings::get().oscPort()), false);
            return;
        }
        if (port != AppSettings::get().oscPort())
        {
            AppSettings::get().setOscPort (port);
            if (cb.remoteChanged) cb.remoteChanged();
        }
    };
    oscPort.onReturnKey = commitOscPort;
    oscPort.onFocusLost = commitOscPort;
    content.addChildComponent (oscPort);

    midiEnabled.setToggleState (s.midiEnabled(), juce::dontSendNotification);
    midiEnabled.onClick = [this]
    {
        AppSettings::get().setMidiEnabled (midiEnabled.getToggleState());
        if (cb.remoteChanged) cb.remoteChanged();
    };
    makeClickable (midiEnabled);
    content.addChildComponent (midiEnabled);

    makeButtonVariant (midiRefreshButton, "subtle");
    midiRefreshButton.setTooltip ("Rescan connected USB/MIDI controllers.");
    midiRefreshButton.onClick = [this] { refreshMidiDevices(); };
    content.addChildComponent (midiRefreshButton);

    midiDeviceBox.setTitle ("MIDI device");
    makeClickable (midiDeviceBox);
    midiDeviceBox.onChange = [this]
    {
        const int id = midiDeviceBox.getSelectedId();
        if (id > 0 && juce::isPositiveAndBelow (id - 1, midiDevices.size()))
        {
            AppSettings::get().setMidiDevice (midiDevices[id - 1].identifier);
            if (cb.remoteChanged) cb.remoteChanged();
        }
    };
    content.addChildComponent (midiDeviceBox);
    refreshMidiDevices();

    auto addLearnTarget = [this] (const juce::String& label, const juce::String& targetPath)
    {
        midiLearnPaths.push_back (targetPath);
        midiLearnTarget.addItem (label, (int) midiLearnPaths.size());
    };
    for (int sIdx = 0; sIdx < kNumStrips; ++sIdx)
    {
        const auto n = juce::String (sIdx + 1);
        midiLearnTarget.addSectionHeading ("Strip " + n);
        addLearnTarget ("Strip " + n + " fader", "strip/" + n + "/fader");
        addLearnTarget ("Strip " + n + " gain",  "strip/" + n + "/gain");
        addLearnTarget ("Strip " + n + " mute",  "strip/" + n + "/mute");
        addLearnTarget ("Strip " + n + " solo",  "strip/" + n + "/solo");
        for (int b = 0; b < kNumBuses; ++b)
        {
            const juce::String bn (kBusNames[b]);
            addLearnTarget ("Strip " + n + " send to " + bn + " (on/off)", "strip/" + n + "/send/" + bn);
            addLearnTarget ("Strip " + n + " send level to " + bn,         "strip/" + n + "/sendlevel/" + bn);
        }
    }
    midiLearnTarget.addSectionHeading ("Buses");
    for (int b = 0; b < kNumBuses; ++b)
    {
        const juce::String bn (kBusNames[b]);
        addLearnTarget ("Bus " + bn + " fader", "bus/" + bn + "/fader");
        addLearnTarget ("Bus " + bn + " mute",  "bus/" + bn + "/mute");
        addLearnTarget ("Bus " + bn + " loudness normalisation (on/off)", "bus/" + bn + "/norm");
    }
    midiLearnTarget.addSectionHeading ("Soundboard, recording and scenes");
    for (int p = 0; p < Soundboard::numPads; ++p)
        addLearnTarget ("Soundboard pad " + juce::String (p + 1), "soundboard/" + juce::String (p + 1) + "/play");
    addLearnTarget ("Record", "record");
    addLearnTarget ("Save replay", "replay/save");
    for (int sc = 0; sc < 8; ++sc)
        addLearnTarget ("Scene " + juce::String (sc + 1), "scene/" + juce::String (sc + 1));
    midiLearnTarget.setSelectedId (1, juce::dontSendNotification);
    makeClickable (midiLearnTarget);
    content.addChildComponent (midiLearnTarget);

    makeLamp (midiLearnButton, "key");
    midiLearnButton.setClickingTogglesState (false);
    midiLearnButton.onClick = [this]
    {
        if (midiControl == nullptr)
            return;
        if (midiControl->isLearning())
        {
            midiControl->cancelLearn();
            midiLearnButton.setButtonText ("Learn...");
            midiLearnButton.setToggleState (false, juce::dontSendNotification);
            updateMidiText();
            return;
        }
        const int index = midiLearnTarget.getSelectedId() - 1;
        if (! juce::isPositiveAndBelow (index, (int) midiLearnPaths.size()))
            return;
        const auto target = midiLearnPaths[(size_t) index];
        if (midiControl->startLearn (target))
        {
            midiLearnButton.setButtonText ("Listening...");
            midiLearnButton.setToggleState (true, juce::dontSendNotification);
            midiText = "Move a knob, fader or key on your MIDI controller to bind " + target + ".";
            content.repaint (midiTextArea);
        }
    };
    content.addChildComponent (midiLearnButton);

    makeButtonVariant (midiClearButton, "danger");
    midiClearButton.onClick = [this]
    {
        if (midiControl == nullptr)
            return;
        midiControl->clearMappings();
        AppSettings::get().setMidiMappings (juce::String());
        updateMidiText();
    };
    content.addChildComponent (midiClearButton);
    updateMidiText();

    // --- Tab 5: Updates & About ---
    checkUpdates.setToggleState (s.checkForUpdates(), juce::dontSendNotification);
    checkUpdates.onClick = [this] { AppSettings::get().setCheckForUpdates (checkUpdates.getToggleState()); };
    makeClickable (checkUpdates);
    content.addChildComponent (checkUpdates);

    makeButtonVariant (checkNowButton, "primary");
    checkNowButton.onClick = [this]
    {
        if (hasAvailableUpdate && cb.openUpdater)
        {
            cb.openUpdater();
            return;
        }
        updateStatusText = "Checking GitHub Releases for updates...";
        content.repaint (updateStatusBox);
        if (cb.checkUpdatesNow)
            cb.checkUpdatesNow();
    };
    content.addChildComponent (checkNowButton);

    makeClickable (logsButton);
    logsButton.onClick = [] { auto dir = AppSettings::getLogFolder(); dir.createDirectory(); dir.startAsProcess(); };
    content.addChildComponent (logsButton);

    makeClickable (aboutRecFolderBtn);
    aboutRecFolderBtn.onClick = [] { auto dir = Recorder::getRecordingsFolder(); dir.createDirectory(); dir.startAsProcess(); };
    content.addChildComponent (aboutRecFolderBtn);

    makeButtonVariant (githubButton, "subtle");
    githubButton.onClick = [] { juce::URL ("https://github.com/itzcaesar/OpenMix").launchInDefaultBrowser(); };
    content.addChildComponent (githubButton);

    auto* app = juce::JUCEApplication::getInstance();
    const juce::String appVer = app != nullptr ? app->getApplicationVersion() : juce::String (JUCE_APPLICATION_VERSION_STRING);
    setUpdateStatus (hasAvailableUpdate ? ("Update " + availableVersion + " is ready to install.")
                                        : ("Installed version: v" + appVer),
                     hasAvailableUpdate, availableVersion);

    engine.getScanner().addChangeListener (this);
    engine.getDeviceManager().addChangeListener (this);
    updateScanText();
    selectTab (activeTab);
    startTimerHz (2);
    setSize (preferredWidth, preferredHeight);
}

SettingsPanel::~SettingsPanel()
{
    stopTimer();
    if (midiControl != nullptr && midiControl->isLearning())
        midiControl->cancelLearn();
    engine.getScanner().removeChangeListener (this);
    engine.getDeviceManager().removeChangeListener (this);
}

void SettingsPanel::changeListenerCallback (juce::ChangeBroadcaster* src)
{
    if (src == &engine.getScanner())
        updateScanText();
    else if (src == &engine.getDeviceManager())
        updateAudioSummary();
}

void SettingsPanel::timerCallback()
{
    if (midiControl != nullptr
        && ! midiControl->isLearning()
        && midiLearnButton.getButtonText().startsWith ("Listening"))
    {
        midiLearnButton.setButtonText ("Learn...");
        midiLearnButton.setToggleState (false, juce::dontSendNotification);
        updateMidiText();
    }
}

void SettingsPanel::selectTab (Tab tab)
{
    if (midiControl != nullptr && midiControl->isLearning() && tab != Tab::Remote)
    {
        midiControl->cancelLearn();
        midiLearnButton.setButtonText ("Learn...");
        midiLearnButton.setToggleState (false, juce::dontSendNotification);
    }

    activeTab = tab;
    for (int i = 0; i < numTabs; ++i)
        navButtons[(size_t) i]->setToggleState ((Tab) i == activeTab, juce::dontSendNotification);

    if (activeTab == Tab::Audio)
    {
        refreshReplayBuses();
        updateAudioSummary();
        updateRecordingsFolderUi();
    }
    else if (activeTab == Tab::General)
    {
        updateStartupSessionUi();
    }
    else if (activeTab == Tab::Console)
    {
        showSoundboard.setToggleState (AppSettings::get().soundboardShown(), juce::dontSendNotification);
    }

    updateVisibilityForTab();
    viewport.setViewPosition (0, 0);
    resized();
    repaint();
    content.repaint();
}

void SettingsPanel::updateVisibilityForTab()
{
    for (auto* c : content.getChildren())
        c->setVisible (false);

    auto showAll = [] (std::initializer_list<juce::Component*> list)
    {
        for (auto* c : list)
            c->setVisible (true);
    };

    switch (activeTab)
    {
        case Tab::General:
            showAll ({ &startWithWindows, &startMinimized, &closeToTray,
                       &alwaysOnTop, &lockControls, &confirmDestructive,
                       &startupSessionBox, &chooseStartupBtn, &clearStartupBtn,
                       &importSessionBtn, &exportSessionBtn, &resetSessionBtn });
            break;

        case Tab::Console:
            showAll ({ &darkThemeBtn, &lightThemeBtn, &standardDeskBtn, &compactDeskBtn,
                       &modernFontBtn, &systemFontBtn, &smoothAaBtn, &hintedFontBtn,
                       &showSoundboard, &meterHoldBox, &silenceAlert,
                       &sceneFadeBox, &soloAflBtn, &soloPflBtn, &monitorDimBox,
                       &hotkeysButton, &routingButton });
            break;

        case Tab::Audio:
            showAll ({ &audioSettingsBtn, &restartEngineBtn, &autoRestartBox,
                       &recordWhatBox, &recordBitDepthBox,
                       &recordingsFolderBox, &browseRecFolderBtn, &resetRecFolderBtn, &openRecFolderBtn,
                       &replaySecondsBox, &replayBusBox });
            break;

        case Tab::Plugins:
            showAll ({ &scanButton, &retryButton, &pluginsFolderBtn, &presetsFolderBtn,
                       &pluginProbe, &pluginSandbox });
            break;

        case Tab::Remote:
            showAll ({ &wsEnabled, &wsPort, &wsUrlBox, &copyPhoneUrlButton, &qrPhoneButton,
                       &oscEnabled, &oscPort,
                       &midiEnabled, &midiRefreshButton, &midiDeviceBox,
                       &midiLearnTarget, &midiLearnButton, &midiClearButton });
            break;

        case Tab::About:
            showAll ({ &checkUpdates, &checkNowButton, &logsButton, &aboutRecFolderBtn, &githubButton });
            break;
    }
}

void SettingsPanel::updateStartupSessionUi()
{
    const auto f = AppSettings::get().startupSessionFile();
    const bool hasCustom = f != juce::File();
    startupSessionBox.setText (hasCustom ? f.getFullPathName() : "Last active session (automatic)", false);
    startupSessionBox.applyColourToAllText (hasCustom ? Theme::p().text : Theme::p().textDim);
    startupSessionBox.setCaretPosition (0);
    clearStartupBtn.setEnabled (hasCustom);
}

void SettingsPanel::updateRecordingsFolderUi()
{
    const bool isCustom = AppSettings::get().recordingsFolder() != juce::File();
    const auto dir = Recorder::getRecordingsFolder();
    recordingsFolderBox.setText (dir.getFullPathName(), false);
    recordingsFolderBox.applyColourToAllText (isCustom ? Theme::p().text : Theme::p().textDim);
    recordingsFolderBox.setCaretPosition (0);
    resetRecFolderBtn.setEnabled (isCustom);
}

void SettingsPanel::refreshReplayBuses()
{
    replayBusBox.clear (juce::dontSendNotification);
    const int saved = juce::jlimit (0, kNumBuses - 1, AppSettings::get().replayBus());
    for (int b : engine.getBusDisplayOrder())
    {
        const bool active = engine.getBus (b).active.load();
        replayBusBox.addItem (engine.getBusName (b) + (active ? "" : " (inactive)"), b + 1);
    }
    replayBusBox.setSelectedId (saved + 1, juce::dontSendNotification);
}

void SettingsPanel::updateAudioSummary()
{
    if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice())
    {
        audioDeviceActive = true;
        audioDeviceTitle = dev->getTypeName() + juce::String::fromUTF8 ("  \xc2\xb7  ") + dev->getName();
        const double sr = dev->getCurrentSampleRate();
        const int bs = dev->getCurrentBufferSizeSamples();
        const double latMs = sr > 0.0
            ? 1000.0 * (bs + dev->getInputLatencyInSamples() + dev->getOutputLatencyInSamples()) / sr
            : 0.0;
        const int xruns = juce::jmax (0, dev->getXRunCount()) + engine.getLinkDropouts();
        audioDeviceSpecs = juce::String (sr / 1000.0, 1) + " kHz   |   "
                         + juce::String (bs) + " samples   |   "
                         + juce::String (latMs, 1) + " ms round-trip   |   "
                         + juce::String (xruns) + (xruns == 1 ? " dropout" : " dropouts");
    }
    else
    {
        audioDeviceActive = false;
        audioDeviceTitle = "No audio output device active";
        audioDeviceSpecs = "Open Audio Device Settings below to choose an ASIO or Windows Audio output.";
    }
    content.repaint (audioStatusBox);
}

void SettingsPanel::refreshMidiDevices()
{
    midiDeviceBox.clear();
    midiDevices = MidiControl::getDevices();
    const auto saved = AppSettings::get().midiDevice();
    for (int i = 0; i < midiDevices.size(); ++i)
    {
        midiDeviceBox.addItem (midiDevices[i].name, i + 1);
        if (midiDevices[i].identifier == saved || midiDevices[i].name == saved)
            midiDeviceBox.setSelectedId (i + 1, juce::dontSendNotification);
    }
    if (midiDevices.isEmpty())
        midiDeviceBox.addItem ("No MIDI controllers detected", -1);
    midiDeviceBox.setTextWhenNothingSelected ("Choose a MIDI controller");
}

void SettingsPanel::updateMidiText()
{
    if (midiControl == nullptr)
    {
        midiText = "MIDI subsystem is unavailable.";
    }
    else
    {
        const auto maps = midiControl->getMappings();
        if (maps.empty())
            midiText = "No MIDI mappings yet. Select a target above, click Learn, then move a fader, knob or pad.";
        else
        {
            juce::StringArray lines;
            for (const auto& m : maps)
                lines.add ((m.isNote ? "Note " : "CC ") + juce::String (m.number).paddedRight (' ', 4) + " ->  " + m.target);
            midiText = lines.joinIntoString ("\n");
        }
        AppSettings::get().setMidiMappings (MidiControl::mappingsToJson (maps));
    }
    if (content.getWidth() > 0 && activeTab == Tab::Remote)
        resized();
    content.repaint();
}

void SettingsPanel::updateScanText()
{
    auto& scanner = engine.getScanner();
    const int found = scanner.getPlugins().size();
    const int skipped = scanner.getSkippedFiles().size();

    if (scanner.isScanning())
        scanText = "Scanning plugins: " + juce::String (scanner.getNumDone()) + " of "
                 + juce::String (scanner.getNumToScan()) + " files checked...";
    else
        scanText = juce::String (found) + (found == 1 ? " VST3 plugin" : " VST3 plugins") + " ready"
                 + (skipped > 0 ? juce::String::fromUTF8 ("  \xc2\xb7  ") + juce::String (skipped) + " skipped after crashing or timing out during scan." : ".");

    retryButton.setEnabled (! scanner.isScanning() && skipped > 0);
    scanButton.setEnabled (! scanner.isScanning());
    content.repaint (scanStatusBox);
}

int SettingsPanel::midiBoxHeight() const
{
    const int lines = juce::jmax (3, midiControl != nullptr ? (int) midiControl->getMappings().size() : 3);
    return juce::jmax (64, lines * 18 + 14);
}

void SettingsPanel::updatePhoneLinkUi()
{
    const bool enabled = AppSettings::get().wsEnabled();
    const int port = AppSettings::get().wsPort();
    const auto primary = RemoteServer::getPrimaryUrl (port);
    wsUrlBox.setColour (juce::TextEditor::textColourId, enabled ? Theme::p().text : Theme::p().textDim);
    wsUrlBox.setText (primary, false);
    wsUrlBox.applyColourToAllText (enabled ? Theme::p().text : Theme::p().textDim);
    wsUrlBox.setCaretPosition (0);
    wsUrlBox.setTooltip (enabled ? primary : ("Enable above to serve " + primary));
    copyPhoneUrlButton.setEnabled (enabled);
    qrPhoneButton.setEnabled (enabled);
}

void SettingsPanel::setUpdateStatus (const juce::String& status, bool available, const juce::String& version)
{
    updateStatusText = status;
    hasAvailableUpdate = available;
    availableVersion = version;
    checkNowButton.setButtonText (available && version.isNotEmpty() ? ("Install " + version + "...") : "Check for updates");
    content.repaint (updateStatusBox);
}

void SettingsPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    // Sidebar surface + right divider
    g.setColour (t.panel);
    g.fillRect (sidebarArea);
    g.setColour (t.line);
    g.fillRect (sidebarArea.getRight() - 1, sidebarArea.getY(), 1, sidebarArea.getHeight());

    auto sideHead = sidebarArea.withHeight (40).reduced (14, 0);
    Theme::drawLegend (g, "Preferences", sideHead.withTrimmedTop (12));

    auto sideFoot = sidebarArea.withTop (sidebarArea.getBottom() - 32).reduced (16, 0);
    g.setFont (Theme::mono (11.0f));
    g.setColour (t.textFaint);
    g.drawText ("OpenMix v" + juce::JUCEApplication::getInstance()->getApplicationVersion(),
                sideFoot, juce::Justification::centredLeft);

    // Right pane page header
    auto headerBg = juce::Rectangle<int> (sidebarArea.getRight(), 0, getWidth() - sidebarArea.getRight(), kHeaderH);
    g.setColour (t.window);
    g.fillRect (headerBg);
    g.setColour (t.line);
    g.fillRect (headerBg.getX(), headerBg.getBottom() - 1, headerBg.getWidth(), 1);

    g.setFont (Theme::ui (16.5f, true));
    g.setColour (t.text);
    g.drawText (tabTitle (activeTab), headerTitleArea, juce::Justification::centredLeft, true);

    g.setFont (Theme::ui (12.0f));
    g.setColour (t.textDim);
    g.drawText (tabSubtitle (activeTab), headerSubtitleArea, juce::Justification::centredLeft, true);
}

void SettingsPanel::paintContent (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.window);

    for (const auto& card : cards)
    {
        Theme::drawFaceplate (g, card.bounds.toFloat());
        Theme::drawLegend (g, card.title, card.legend);
    }

    for (const auto& rl : rowLabels)
    {
        if (rl.subtitle.isEmpty())
        {
            g.setFont (Theme::ui (13.0f));
            g.setColour (t.text);
            g.drawText (rl.title, rl.bounds, juce::Justification::centredLeft, true);
        }
        else
        {
            auto b = rl.bounds;
            g.setFont (Theme::ui (13.0f, true));
            g.setColour (t.text);
            g.drawText (rl.title, b.removeFromTop (18), juce::Justification::centredLeft, true);
            g.setFont (Theme::ui (11.5f));
            g.setColour (t.textDim);
            g.drawFittedText (rl.subtitle, b, juce::Justification::topLeft, 2);
        }
    }

    for (const auto& n : notes)
    {
        g.setFont (Theme::ui (12.0f));
        g.setColour (n.accent ? t.accent : t.textDim);
        g.drawFittedText (n.text, n.bounds, juce::Justification::topLeft, 3);
    }

    if (activeTab == Tab::Audio && ! audioStatusBox.isEmpty())
    {
        const auto bf = audioStatusBox.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (bf, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (bf, Theme::controlRadius, 1.0f);

        auto inner = audioStatusBox.reduced (12, 8);
        auto topRow = inner.removeFromTop (18);
        g.setColour (audioDeviceActive ? t.meterLow : t.meterMid);
        g.fillEllipse (topRow.removeFromLeft (10).withSizeKeepingCentre (8, 8).toFloat());
        topRow.removeFromLeft (6);
        g.setFont (Theme::ui (12.5f, true));
        g.setColour (t.text);
        g.drawText (audioDeviceTitle, topRow, juce::Justification::centredLeft, true);

        inner.removeFromTop (3);
        g.setFont (Theme::mono (11.5f));
        g.setColour (t.textDim);
        g.drawText (audioDeviceSpecs, inner, juce::Justification::centredLeft, true);
    }

    if (activeTab == Tab::Plugins && ! scanStatusBox.isEmpty())
    {
        const auto bf = scanStatusBox.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (bf, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (bf, Theme::controlRadius, 1.0f);

        auto inner = scanStatusBox.reduced (12, 0);
        const bool scanning = engine.getScanner().isScanning();
        g.setColour (scanning ? t.accent : t.meterLow);
        g.fillEllipse (inner.removeFromLeft (10).withSizeKeepingCentre (7, 7).toFloat());
        inner.removeFromLeft (6);
        g.setFont (Theme::ui (12.5f));
        g.setColour (t.text);
        g.drawFittedText (scanText, inner, juce::Justification::centredLeft, 2);
    }

    if (activeTab == Tab::Remote)
    {
        g.setFont (Theme::ui (12.0f));
        g.setColour (t.textDim);
        if (! wsPortLabelArea.isEmpty())
            g.drawText ("TCP Port", wsPortLabelArea, juce::Justification::centredRight);
        if (! oscPortLabelArea.isEmpty())
            g.drawText ("UDP Port", oscPortLabelArea, juce::Justification::centredRight);

        if (! midiTextArea.isEmpty())
        {
            const auto mf = midiTextArea.toFloat().reduced (0.5f);
            g.setColour (t.selBg);
            g.fillRoundedRectangle (mf, Theme::controlRadius);
            g.setColour (t.line);
            g.drawRoundedRectangle (mf, Theme::controlRadius, 1.0f);
            g.setFont (Theme::mono (11.5f));
            g.setColour (t.textDim);
            const int maxLines = juce::jmax (3, juce::StringArray::fromLines (midiText).size());
            g.drawFittedText (midiText, midiTextArea.reduced (10, 7), juce::Justification::topLeft, maxLines);
        }
    }

    if (activeTab == Tab::About)
    {
        if (! updateStatusBox.isEmpty())
        {
            const auto uf = updateStatusBox.toFloat().reduced (0.5f);
            g.setColour (t.selBg);
            g.fillRoundedRectangle (uf, Theme::controlRadius);
            g.setColour (hasAvailableUpdate ? t.accent.withAlpha (0.65f) : t.line);
            g.drawRoundedRectangle (uf, Theme::controlRadius, 1.0f);

            auto inner = updateStatusBox.reduced (12, 0);
            g.setColour (hasAvailableUpdate ? t.accent : t.meterLow);
            g.fillEllipse (inner.removeFromLeft (10).withSizeKeepingCentre (7, 7).toFloat());
            inner.removeFromLeft (6);
            g.setFont (Theme::ui (12.5f, hasAvailableUpdate));
            g.setColour (hasAvailableUpdate ? t.accent : t.text);
            g.drawFittedText (updateStatusText, inner, juce::Justification::centredLeft, 2);
        }

        if (! aboutSummaryBox.isEmpty())
        {
            auto inner = aboutSummaryBox;
            g.setFont (Theme::ui (15.0f, true));
            g.setColour (t.text);
            g.drawText ("OpenMix " + juce::JUCEApplication::getInstance()->getApplicationVersion(),
                        inner.removeFromTop (22), juce::Justification::centredLeft);
            inner.removeFromTop (4);
            g.setFont (Theme::ui (12.5f));
            g.setColour (t.textDim);
            g.drawFittedText ("Low-latency digital broadcast and studio mixer for Windows. "
                              "Licensed under the GNU AGPLv3.\n"
                              "Built with JUCE 9 (AGPLv3), RNNoise (BSD-3-Clause), and DeepFilterNet 3 (MIT/Apache-2.0).",
                              inner, juce::Justification::topLeft, 4);
        }
    }
}

int SettingsPanel::measureAndLayout (bool applyBounds)
{
    if (applyBounds)
    {
        cards.clear();
        rowLabels.clear();
        notes.clear();
        audioStatusBox = scanStatusBox = midiTextArea = oscPortLabelArea = wsPortLabelArea = updateStatusBox = aboutSummaryBox = {};
    }

    const int totalW = juce::jmax (520, content.getWidth());
    const int innerX = kPad + kCardPad;
    const int innerW = totalW - (kPad + kCardPad) * 2;
    int y = kPad;

    struct CardBuilder
    {
        SettingsPanel& self;
        bool apply;
        int startY;
        int& curY;
        juce::String title;
        int innerX, innerW;

        CardBuilder (SettingsPanel& s, bool a, int& yRef, const juce::String& t, int ix, int iw)
            : self (s), apply (a), startY (yRef), curY (yRef), title (t), innerX (ix), innerW (iw)
        {
            curY += kCardPad + kLegendH + 6;
        }

        juce::Rectangle<int> take (int h, int gapAfter = kRowGap)
        {
            juce::Rectangle<int> r (innerX, curY, innerW, h);
            curY += h + gapAfter;
            return r;
        }

        void finish()
        {
            curY -= kRowGap;   // remove trailing gap inside card
            curY += kCardPad;
            if (apply)
            {
                const juce::Rectangle<int> cardRect (kPad, startY, innerW + kCardPad * 2, curY - startY);
                const juce::Rectangle<int> legendRect (innerX, startY + kCardPad, innerW, kLegendH);
                self.cards.push_back ({ cardRect, legendRect, title });
            }
            curY += kCardGap;
        }
    };

    auto placeRightControl = [&] (juce::Rectangle<int> row, const juce::String& title, const juce::String& sub,
                                  juce::Component& ctrl, int ctrlW)
    {
        if (! applyBounds) return;
        auto right = row.removeFromRight (ctrlW).withSizeKeepingCentre (ctrlW, kRowH);
        ctrl.setBounds (right);
        row.removeFromRight (12);
        rowLabels.push_back ({ row, title, sub });
    };

    auto placeSegmentedPair = [&] (juce::Rectangle<int> row, const juce::String& title, const juce::String& sub,
                                   juce::Component& a, juce::Component& b, int totalCtrlW)
    {
        if (! applyBounds) return;
        auto seg = row.removeFromRight (totalCtrlW).withSizeKeepingCentre (totalCtrlW, kRowH);
        const int half = seg.getWidth() / 2;
        a.setBounds (seg.removeFromLeft (half));
        b.setBounds (seg);
        row.removeFromRight (12);
        rowLabels.push_back ({ row, title, sub });
    };

    switch (activeTab)
    {
        case Tab::General:
        {
            {
                CardBuilder c (*this, applyBounds, y, "Startup & System Tray", innerX, innerW);
                auto r1 = c.take (26);
                auto r2 = c.take (26);
                auto r3 = c.take (26);
                if (applyBounds)
                {
                    startWithWindows.setBounds (r1);
                    startMinimized.setBounds (r2);
                    closeToTray.setBounds (r3);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Window & Console Safety", innerX, innerW);
                auto r1 = c.take (26);
                auto r2 = c.take (26);
                auto r3 = c.take (26);
                if (applyBounds)
                {
                    alwaysOnTop.setBounds (r1);
                    lockControls.setBounds (r2);
                    confirmDestructive.setBounds (r3);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Session & Backup", innerX, innerW);
                auto lbl = c.take (34, 6);
                auto pathRow = c.take (kRowH, 10);
                auto actionsRow = c.take (kRowH);
                if (applyBounds)
                {
                    rowLabels.push_back ({ lbl, "Startup session file",
                                           "Load a fixed template mix on every launch, or keep resuming your last active mix." });
                    clearStartupBtn.setBounds (pathRow.removeFromRight (98));
                    pathRow.removeFromRight (6);
                    chooseStartupBtn.setBounds (pathRow.removeFromRight (84));
                    pathRow.removeFromRight (6);
                    startupSessionBox.setBounds (pathRow);

                    const int bw = (actionsRow.getWidth() - 16) / 3;
                    importSessionBtn.setBounds (actionsRow.removeFromLeft (bw));
                    actionsRow.removeFromLeft (8);
                    exportSessionBtn.setBounds (actionsRow.removeFromLeft (bw));
                    actionsRow.removeFromLeft (8);
                    resetSessionBtn.setBounds (actionsRow);
                }
                c.finish();
            }
            break;
        }

        case Tab::Console:
        {
            {
                CardBuilder c (*this, applyBounds, y, "Appearance & Typography", innerX, innerW);
                placeSegmentedPair (c.take (36), "Color theme", "Switch between low-glare studio dark and high-contrast daylight.",
                                    darkThemeBtn, lightThemeBtn, 196);
                placeSegmentedPair (c.take (36), "Console density", "Compact narrows strips, buses and gaps so more channels fit side-by-side.",
                                    standardDeskBtn, compactDeskBtn, 196);
                placeSegmentedPair (c.take (36), "UI font family", "Embedded Inter + JetBrains Mono or classic Windows Segoe UI.",
                                    modernFontBtn, systemFontBtn, 224);
                placeSegmentedPair (c.take (36), "Font smoothing", "Smooth symmetric vector anti-aliasing or pixel-snapped hinting.",
                                    smoothAaBtn, hintedFontBtn, 224);
                auto sbRow = c.take (26);
                if (applyBounds)
                    showSoundboard.setBounds (sbRow);
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Metering & Input Alerts", innerX, innerW);
                placeRightControl (c.take (36), "Meter peak hold", "How long held peak segments and headroom readouts stay latched.",
                                   meterHoldBox, 224);
                auto silRow = c.take (26);
                if (applyBounds)
                    silenceAlert.setBounds (silRow);
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Mixing, Scenes & Shortcuts", innerX, innerW);
                placeRightControl (c.take (36), "Scene crossfade time", "Smoothly glides faders and send levels when recalling a scene.",
                                   sceneFadeBox, 180);
                placeSegmentedPair (c.take (36), "Solo listen mode", "Listen to soloed strips on the monitor bus after or before the fader.",
                                    soloAflBtn, soloPflBtn, 250);
                placeRightControl (c.take (36, 12), "Monitor dim attenuation", "Gain reduction applied to the monitor bus while Dim is active.",
                                   monitorDimBox, 140);
                auto btnRow = c.take (kRowH);
                if (applyBounds)
                {
                    const int bw = (btnRow.getWidth() - 8) / 2;
                    hotkeysButton.setBounds (btnRow.removeFromLeft (bw));
                    btnRow.removeFromLeft (8);
                    routingButton.setBounds (btnRow);
                }
                c.finish();
            }
            break;
        }

        case Tab::Audio:
        {
            {
                CardBuilder c (*this, applyBounds, y, "Audio Engine & Device Recovery", innerX, innerW);
                auto statusRect = c.take (54, 10);
                auto btnRow = c.take (kRowH, 10);
                placeRightControl (c.take (36), "Auto-restart audio engine", "Automatically reopen audio if a USB interface resets or reconnects.",
                                   autoRestartBox, 260);
                if (applyBounds)
                {
                    audioStatusBox = statusRect;
                    const int bw = (btnRow.getWidth() - 8) / 2;
                    audioSettingsBtn.setBounds (btnRow.removeFromLeft (bw));
                    btnRow.removeFromLeft (8);
                    restartEngineBtn.setBounds (btnRow);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Multi-track WAV Recording", innerX, innerW);
                placeRightControl (c.take (34), "Tracks to record", "Writes one time-aligned stereo WAV file per selected bus or strip.",
                                   recordWhatBox, 240);
                placeRightControl (c.take (34, 10), "WAV bit depth", "24-bit PCM suits most DAWs; 32-bit Float preserves headroom above 0 dBFS.",
                                   recordBitDepthBox, 240);
                auto folderLbl = c.take (18, 4);
                auto folderRow = c.take (kRowH);
                if (applyBounds)
                {
                    rowLabels.push_back ({ folderLbl, "Recordings directory", {} });
                    openRecFolderBtn.setBounds (folderRow.removeFromRight (60));
                    folderRow.removeFromRight (6);
                    resetRecFolderBtn.setBounds (folderRow.removeFromRight (68));
                    folderRow.removeFromRight (6);
                    browseRecFolderBtn.setBounds (folderRow.removeFromRight (82));
                    folderRow.removeFromRight (6);
                    recordingsFolderBox.setBounds (folderRow);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Instant Replay Buffer", innerX, innerW);
                placeRightControl (c.take (34), "Replay buffer length", "Keeps rolling audio in memory so Ctrl+Shift+S saves recent highlights.",
                                   replaySecondsBox, 210);
                placeRightControl (c.take (34), "Replay source bus", "Which output bus the rolling replay buffer records from.",
                                   replayBusBox, 210);
                c.finish();
            }
            break;
        }

        case Tab::Plugins:
        {
            {
                CardBuilder c (*this, applyBounds, y, "VST3 Plugin Scanner & Folders", innerX, innerW);
                auto st = c.take (38, 10);
                auto row1 = c.take (kRowH, 8);
                auto row2 = c.take (kRowH);
                if (applyBounds)
                {
                    scanStatusBox = st;
                    const int bw = (row1.getWidth() - 8) / 2;
                    scanButton.setBounds (row1.removeFromLeft (bw));
                    row1.removeFromLeft (8);
                    retryButton.setBounds (row1);

                    pluginsFolderBtn.setBounds (row2.removeFromLeft (bw));
                    row2.removeFromLeft (8);
                    presetsFolderBtn.setBounds (row2);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Crash Protection & Audio Sandboxing", innerX, innerW);
                auto p1 = c.take (26, 2);
                auto n1 = c.take (32, 10);
                auto p2 = c.take (26, 2);
                auto n2 = c.take (32);
                if (applyBounds)
                {
                    pluginProbe.setBounds (p1);
                    notes.push_back ({ n1.withTrimmedLeft (28),
                                       "Tests each plugin in a disposable child process first so a broken VST3 cannot crash your live session." });
                    pluginSandbox.setBounds (p2);
                    notes.push_back ({ n2.withTrimmedLeft (28),
                                       "Runs live plugin audio in isolated worker processes. Adds ~2 audio blocks of IPC latency per active chain." });
                }
                c.finish();
            }
            break;
        }

        case Tab::Remote:
        {
            {
                CardBuilder c (*this, applyBounds, y, "Phone / Browser Remote & WebSocket", innerX, innerW);
                auto topRow = c.take (kRowH, 8);
                auto linkRow = c.take (kRowH, 6);
                auto noteRow = c.take (32);
                if (applyBounds)
                {
                    wsPort.setBounds (topRow.removeFromRight (72));
                    topRow.removeFromRight (6);
                    wsPortLabelArea = topRow.removeFromRight (60);
                    topRow.removeFromRight (8);
                    wsEnabled.setBounds (topRow);

                    auto lr = linkRow.withTrimmedLeft (28);
                    qrPhoneButton.setBounds (lr.removeFromRight (92));
                    lr.removeFromRight (6);
                    copyPhoneUrlButton.setBounds (lr.removeFromRight (82));
                    lr.removeFromRight (6);
                    wsUrlBox.setBounds (lr);
                    wsUrlBox.setCaretPosition (0);

                    notes.push_back ({ noteRow.withTrimmedLeft (28),
                                       "Open this link on any phone or tablet on your LAN, or point Stream Deck / scripts to the WebSocket on this port." });
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Open Sound Control (OSC)", innerX, innerW);
                auto topRow = c.take (kRowH, 6);
                auto noteRow = c.take (32);
                if (applyBounds)
                {
                    oscPort.setBounds (topRow.removeFromRight (72));
                    topRow.removeFromRight (6);
                    oscPortLabelArea = topRow.removeFromRight (64);
                    topRow.removeFromRight (8);
                    oscEnabled.setBounds (topRow);

                    notes.push_back ({ noteRow.withTrimmedLeft (28),
                                       "Listens for UDP OSC commands starting with /openmix (TouchOSC, Bitfocus Companion, Stream Deck OSC)." });
                }
                c.finish();
            }
            {
                const int mH = midiBoxHeight();
                CardBuilder c (*this, applyBounds, y, "MIDI Hardware Controller", innerX, innerW);
                auto topRow = c.take (kRowH, 8);
                auto devRow = c.take (kRowH, 8);
                auto learnRow = c.take (kRowH, 8);
                auto mapArea = c.take (mH);
                if (applyBounds)
                {
                    midiRefreshButton.setBounds (topRow.removeFromRight (74));
                    topRow.removeFromRight (8);
                    midiEnabled.setBounds (topRow);

                    midiDeviceBox.setBounds (devRow);

                    midiClearButton.setBounds (learnRow.removeFromRight (84));
                    learnRow.removeFromRight (6);
                    midiLearnButton.setBounds (learnRow.removeFromRight (92));
                    learnRow.removeFromRight (6);
                    midiLearnTarget.setBounds (learnRow);

                    midiTextArea = mapArea;
                }
                c.finish();
            }
            break;
        }

        case Tab::About:
        {
            {
                CardBuilder c (*this, applyBounds, y, "Software Updates", innerX, innerW);
                auto r1 = c.take (26, 8);
                auto st = c.take (36, 10);
                auto btnRow = c.take (kRowH);
                if (applyBounds)
                {
                    checkUpdates.setBounds (r1);
                    updateStatusBox = st;
                    checkNowButton.setBounds (btnRow.removeFromLeft (180));
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Diagnostics & Data Folders", innerX, innerW);
                auto n = c.take (20, 8);
                auto btnRow = c.take (kRowH);
                if (applyBounds)
                {
                    notes.push_back ({ n, "Settings, crash reports and openmix.log are stored in %APPDATA%\\OpenMix." });
                    const int bw = (btnRow.getWidth() - 8) / 2;
                    logsButton.setBounds (btnRow.removeFromLeft (bw));
                    btnRow.removeFromLeft (8);
                    aboutRecFolderBtn.setBounds (btnRow);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "About OpenMix", innerX, innerW);
                auto info = c.take (72, 8);
                auto btnRow = c.take (kRowH);
                if (applyBounds)
                {
                    aboutSummaryBox = info;
                    githubButton.setBounds (btnRow.removeFromLeft (150));
                }
                c.finish();
            }
            break;
        }
    }

    return y - kCardGap + kPad;
}

void SettingsPanel::resized()
{
    auto r = getLocalBounds();
    sidebarArea = r.removeFromLeft (kSidebarW);

    // Layout sidebar navigation buttons
    {
        auto nav = sidebarArea.reduced (10, 0);
        nav.removeFromTop (40);
        nav.removeFromBottom (36);
        for (int i = 0; i < numTabs; ++i)
        {
            navButtons[(size_t) i]->setBounds (nav.removeFromTop (36));
            nav.removeFromTop (4);
        }
    }

    // Page header above scrollable content
    auto header = r.removeFromTop (kHeaderH).reduced (kPad, 6);
    headerTitleArea = header.removeFromTop (22);
    headerSubtitleArea = header;

    viewport.setBounds (r);
    const int contentW = juce::jmax (520, viewport.getMaximumVisibleWidth());
    content.setSize (contentW, 100);
    const int neededH = measureAndLayout (false);
    content.setSize (contentW, juce::jmax (viewport.getHeight(), neededH));
    layoutContent();
}

void SettingsPanel::layoutContent()
{
    measureAndLayout (true);
}
