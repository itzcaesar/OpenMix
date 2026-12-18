#include "ui/SettingsPanel.h"
#include "ui/Widgets.h"
#include "ui/Panels.h"
#include "app/AppSettings.h"
#include "app/Session.h"
#include "app/RemoteServer.h"
#include "creator/Recorder.h"
#include "ui/Theme.h"

#ifdef _WIN32
 #include <windows.h>
 #include <shellapi.h>
#endif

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
            case SettingsPanel::Tab::Remote:  return "Remote & Integrations";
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
            case SettingsPanel::Tab::Remote:  return "Browser remote, OBS WebSocket v5 auto-sync, and Windows Media Controls.";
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

class SettingsPanel::ScanPathsList : public juce::Component,
                                     public juce::ListBoxModel,
                                     public juce::FileDragAndDropTarget
{
public:
    ScanPathsList()
    {
        list.setModel (this);
        list.setRowHeight (26);
        list.setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        list.setOutlineThickness (0);
        addAndMakeVisible (list);
    }

    ~ScanPathsList() override { list.setModel (nullptr); }

    void setPaths (const juce::FileSearchPath& currentPaths, const juce::FileSearchPath& defaults)
    {
        paths.clear();
        defaultFlags.clear();
        for (int i = 0; i < currentPaths.getNumPaths(); ++i)
        {
            const auto f = currentPaths[i];
            paths.add (f);
            bool isDef = false;
            const auto full = f.getFullPathName();
            for (int d = 0; d < defaults.getNumPaths(); ++d)
                if (defaults[d].getFullPathName().equalsIgnoreCase (full)) { isDef = true; break; }
            defaultFlags.add (isDef ? 1 : 0);
        }
        list.updateContent();
        if (list.getSelectedRow() >= paths.size())
            list.selectRow (paths.size() - 1);
        repaint();
    }

    int getSelectedIndex() const noexcept { return list.getSelectedRow(); }
    juce::File getSelectedDirectory() const
    {
        const int r = list.getSelectedRow();
        return juce::isPositiveAndBelow (r, paths.size()) ? paths[r] : juce::File();
    }

    std::function<void()> onSelectionChanged;
    std::function<void (int)> onRemoveIndex;
    std::function<void (const juce::StringArray&)> onDropFiles;

    void resized() override { list.setBounds (getLocalBounds().reduced (2)); }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (r, Theme::controlRadius);
        g.setColour (dragOver ? t.focus : t.line);
        g.drawRoundedRectangle (r, Theme::controlRadius, dragOver ? 1.5f : 1.0f);

        if (paths.isEmpty())
        {
            g.setFont (Theme::ui (12.0f));
            g.setColour (t.textDim);
            g.drawFittedText ("No scan folders configured. Click Add folder... or drop a plugin folder here.",
                              getLocalBounds().reduced (14), juce::Justification::centred, 2);
        }
    }

    int getNumRows() override { return paths.size(); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (! juce::isPositiveAndBelow (row, paths.size()))
            return;
        const auto& t = Theme::p();
        const auto& f = paths.getReference (row);
        const bool exists = f.isDirectory();
        const bool isDefault = defaultFlags[row] != 0;

        if (selected)
        {
            g.setColour (t.accent.withAlpha (0.14f));
            g.fillRect (2, 1, w - 4, h - 2);
            g.setColour (t.accent);
            g.fillRect (2, 4, 2, h - 8);
        }

        auto area = juce::Rectangle<int> (8, 0, w - 16, h);
        g.setColour (exists ? t.meterLow : t.meterMid);
        g.fillEllipse (area.removeFromLeft (10).withSizeKeepingCentre (6, 6).toFloat());
        area.removeFromLeft (6);

        const juce::String badge = ! exists ? "MISSING" : isDefault ? "DEFAULT" : "CUSTOM";
        auto badgeRect = area.removeFromRight (64).withSizeKeepingCentre (60, 17);
        const auto badgeCol = ! exists ? t.meterMid : isDefault ? t.textDim : t.accent;
        g.setColour (badgeCol.withAlpha (selected ? 0.22f : 0.14f));
        g.fillRoundedRectangle (badgeRect.toFloat(), 3.0f);
        g.setColour (t.dark ? badgeCol : badgeCol.darker (0.6f));   // yellow on pale needs darker text
        g.setFont (Theme::mono (9.5f));
        g.drawText (badge, badgeRect, juce::Justification::centred, false);

        area.removeFromRight (6);
        g.setFont (Theme::mono (11.5f));
        g.setColour (exists ? t.text : t.textDim);
        g.drawText (f.getFullPathName(), area, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged (int) override
    {
        if (onSelectionChanged) onSelectionChanged();
    }

    void deleteKeyPressed (int lastRowSelected) override
    {
        if (juce::isPositiveAndBelow (lastRowSelected, paths.size()) && onRemoveIndex)
            onRemoveIndex (lastRowSelected);
    }

    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override
    {
        if (juce::isPositiveAndBelow (row, paths.size()) && paths[row].isDirectory())
            paths[row].startAsProcess();
    }

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override
    {
        dragOver = false;
        repaint();
        if (onDropFiles) onDropFiles (files);
    }

private:
    juce::ListBox list { "Plugin scan folders", this };
    juce::Array<juce::File> paths;
    juce::Array<int> defaultFlags;
    bool dragOver = false;
};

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

SettingsPanel::SettingsPanel (MixerEngine& e, Callbacks callbacks,
                              bool updateAvailable, juce::String updateVersion, Tab initialTab)
    : engine (e), cb (std::move (callbacks)),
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
    viewport.setScrollBarsShown (false, false, true, false);
    viewport.setScrollBarThickness (0);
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
    makeClickable (importRigBtn);
    importRigBtn.setTooltip ("Import a portable .openmix Rig Bundle (session, scenes, presets, hotkeys, and soundboard clips).");
    importRigBtn.onClick = [this] { if (cb.importRigBundle) cb.importRigBundle(); };
    makeClickable (exportRigBtn);
    exportRigBtn.setTooltip ("Export the complete mixer setup, hotkeys, and soundboard clips into a single .openmix bundle.");
    exportRigBtn.onClick = [this] { if (cb.exportRigBundle) cb.exportRigBundle(); };
    makeButtonVariant (resetSessionBtn, "danger");
    resetSessionBtn.onClick = [this] { if (cb.resetSession) cb.resetSession(); };
    for (auto* b : { &importSessionBtn, &exportSessionBtn, &importRigBtn, &exportRigBtn, &resetSessionBtn })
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
    for (int i = 0; i < 6; ++i)
        sceneFadeBox.addItem (kFadeLabels[i], i + 1);
    sceneFadeBox.addItem ("Custom...", 7);
    sceneFadeBox.setTitle ("Scene crossfade time");
    sceneFadeBox.setTooltip ("Smooth crossfade time when switching scenes. Right-click or choose Custom for any duration.");
    makeClickable (sceneFadeBox);
    sceneFadeBox.addMouseListener (this, true);
    sceneFadeBox.onChange = [this]
    {
        if (sceneFadeBox.getSelectedId() == 7)
        {
            syncCustomComboValues();
            showCustomSceneFadePopup();
            return;
        }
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
    for (int i = 0; i < 5; ++i)
        monitorDimBox.addItem (juce::String ((int) kDimDbChoices[i]) + " dB", i + 1);
    monitorDimBox.addItem ("Custom...", 6);
    monitorDimBox.setTitle ("Monitor dim attenuation");
    monitorDimBox.setTooltip ("Attenuation applied when Monitor Dim is active. Right-click or choose Custom for any dB level.");
    makeClickable (monitorDimBox);
    monitorDimBox.addMouseListener (this, true);
    monitorDimBox.onChange = [this]
    {
        if (monitorDimBox.getSelectedId() == 6)
        {
            syncCustomComboValues();
            showCustomMonitorDimPopup();
            return;
        }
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
    makeClickable (hotkeysButton);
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

    lowLatencyExtToggle.setToggleState (s.lowLatencyExternalIo(), juce::dontSendNotification);
    lowLatencyExtToggle.setTooltip ("Uses Windows 10/11 IAudioClient3 low-latency periods (with automatic shared WASAPI fallback) and a ~4-5 ms ClockBridge target on wireless 2.4 GHz / USB mics, extra bus outputs, and app/desktop capture.");
    lowLatencyExtToggle.onClick = [this]
    {
        const bool on = lowLatencyExtToggle.getToggleState();
        AppSettings::get().setLowLatencyExternalIo (on);
        engine.setLowLatencyExternalIo (on);
        updateAudioSummary();
    };
    makeClickable (lowLatencyExtToggle);
    content.addChildComponent (lowLatencyExtToggle);

    recordWhatBox.addItem ("Every active bus (one stem each)", 1);
    recordWhatBox.addItem ("Every active strip (one stem each)", 2);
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

    recordFormatBox.addItem ("WAV (Uncompressed PCM / Float)", 1);
    recordFormatBox.addItem ("FLAC (Lossless ~55% smaller)", 2);
    recordFormatBox.addItem ("MP3 (320 kbps, compact)", 3);
    recordFormatBox.setSelectedId (s.recordFormat() + 1, juce::dontSendNotification);
    recordFormatBox.setTitle ("Recording file format");
    makeClickable (recordFormatBox);
    recordFormatBox.onChange = [this]
    {
        AppSettings::get().setRecordFormat (recordFormatBox.getSelectedId() - 1);
        if (cb.recordingChanged) cb.recordingChanged();
    };
    content.addChildComponent (recordFormatBox);

    recordMixdownToggle.setToggleState (s.recordMixdown(), juce::dontSendNotification);
    recordMixdownToggle.onClick = [this]
    {
        AppSettings::get().setRecordMixdown (recordMixdownToggle.getToggleState());
        if (cb.recordingChanged) cb.recordingChanged();
    };
    makeClickable (recordMixdownToggle);
    content.addChildComponent (recordMixdownToggle);

    makeButtonVariant (registerAsioBtn, "primary");
    registerAsioBtn.setTooltip ("Registers OpenMixASIO.dll under HKLM\\SOFTWARE\\ASIO\\OpenMix ASIO (prompts for Administrator).");
    registerAsioBtn.onClick = [this] { runAsioRegsvr (false); };
    content.addChildComponent (registerAsioBtn);

    makeButtonVariant (unregisterAsioBtn, "subtle");
    unregisterAsioBtn.setTooltip ("Removes the OpenMix ASIO COM registration from Windows.");
    unregisterAsioBtn.onClick = [this] { runAsioRegsvr (true); };
    content.addChildComponent (unregisterAsioBtn);
    updateAsioDriverUi();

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
    for (int i = 0; i < 6; ++i)
        replaySecondsBox.addItem (kReplayLabels[i], i + 1);
    replaySecondsBox.addItem ("Custom...", 7);
    replaySecondsBox.setTitle ("Instant replay duration");
    replaySecondsBox.setTooltip ("Rolling replay buffer length. Right-click or choose Custom to set any duration in seconds.");
    makeClickable (replaySecondsBox);
    replaySecondsBox.addMouseListener (this, true);
    replaySecondsBox.onChange = [this]
    {
        if (replaySecondsBox.getSelectedId() == 7)
        {
            syncCustomComboValues();
            showCustomReplaySecondsPopup();
            return;
        }
        const int idx = replaySecondsBox.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (idx, 6))
        {
            AppSettings::get().setReplaySeconds (kReplayChoicesSec[idx]);
            if (cb.recordingChanged) cb.recordingChanged();
        }
    };
    content.addChildComponent (replaySecondsBox);
    syncCustomComboValues();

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

    replayMultiTrackToggle.setToggleState (s.replayMultiTrack(), juce::dontSendNotification);
    replayMultiTrackToggle.setTooltip ("Saves a folder containing Mix plus isolated stems for every active strip and bus.");
    replayMultiTrackToggle.onClick = [this]
    {
        AppSettings::get().setReplayMultiTrack (replayMultiTrackToggle.getToggleState());
        if (cb.recordingChanged) cb.recordingChanged();
    };
    makeClickable (replayMultiTrackToggle);
    content.addChildComponent (replayMultiTrackToggle);

    makeButtonVariant (resetDropoutsBtn, "subtle");
    resetDropoutsBtn.setTooltip ("Clear cumulative underrun/overrun counters across every ClockBridge.");
    resetDropoutsBtn.onClick = [this]
    {
        engine.resetDropoutCounters();
        content.repaint();
    };
    content.addChildComponent (resetDropoutsBtn);

    showDropoutsToggle.setToggleState (s.showDropoutBadge(), juce::dontSendNotification);
    showDropoutsToggle.setTooltip ("Off hides the red xrun badge next to the device. Dropouts are still counted here and in the log.");
    showDropoutsToggle.onClick = [this] { AppSettings::get().setShowDropoutBadge (showDropoutsToggle.getToggleState()); };
    makeClickable (showDropoutsToggle);
    content.addChildComponent (showDropoutsToggle);

    updateAudioSummary();

    // --- Tab 3: Plugins ---
    scanPathsList = std::make_unique<ScanPathsList>();
    scanPathsList->onSelectionChanged = [this] { updateScanPathsUi(); };
    scanPathsList->onRemoveIndex = [this] (int idx)
    {
        if (engine.getScanner().removeSearchPath (idx))
        {
            updateScanPathsUi();
            updateScanText();
        }
    };
    scanPathsList->onDropFiles = [this] (const juce::StringArray& files) { confirmAndAddScanPaths (files); };
    content.addChildComponent (*scanPathsList);

    scanPathInput.setFont (Theme::mono (11.5f));
    scanPathInput.setIndents (7, 5);
    scanPathInput.setTextToShowWhenEmpty ("Paste or type a plugin folder path (or drag & drop above)...", Theme::p().textDim);
    scanPathInput.setTitle ("Custom plugin folder path");
    scanPathInput.onReturnKey = [this]
    {
        const auto raw = scanPathInput.getText().trim().unquoted();
        if (raw.isNotEmpty())
            confirmAndAddScanPaths ({ raw });
    };
    content.addChildComponent (scanPathInput);

    makeClickable (addScanPathBtn);
    addScanPathBtn.onClick = [this]
    {
        const auto raw = scanPathInput.getText().trim().unquoted();
        if (raw.isNotEmpty())
            confirmAndAddScanPaths ({ raw });
    };
    content.addChildComponent (addScanPathBtn);

    makeClickable (browseScanPathBtn);
    browseScanPathBtn.setTooltip ("Choose a custom folder of VST3 plugins to add to the scan list and scan immediately.");
    browseScanPathBtn.onClick = [this]
    {
        auto initialDir = juce::File ("C:\\Program Files\\Common Files\\VST3");
        if (scanPathsList != nullptr && scanPathsList->getSelectedDirectory().isDirectory())
            initialDir = scanPathsList->getSelectedDirectory();
        else
        {
            const auto cur = engine.getScanner().getSearchPaths();
            if (cur.getNumPaths() > 0 && cur[cur.getNumPaths() - 1].isDirectory())
                initialDir = cur[cur.getNumPaths() - 1];
        }

        fileChooser = std::make_unique<juce::FileChooser> ("Choose custom plugin folder to scan", initialDir);
        juce::Component::SafePointer<SettingsPanel> safe (this);
        fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe] (const juce::FileChooser& fc)
        {
            if (safe == nullptr) return;
            const auto dir = fc.getResult();
            if (dir != juce::File())
                safe->confirmAndAddScanPaths ({ dir.getFullPathName() });
        });
    };
    content.addChildComponent (browseScanPathBtn);

    makeClickable (removeScanPathBtn);
    removeScanPathBtn.setTooltip ("Remove the selected directory from OpenMix's plugin scan list.");
    removeScanPathBtn.onClick = [this]
    {
        if (scanPathsList != nullptr && engine.getScanner().removeSearchPath (scanPathsList->getSelectedIndex()))
        {
            updateScanPathsUi();
            updateScanText();
        }
    };
    content.addChildComponent (removeScanPathBtn);

    makeClickable (openScanFolderBtn);
    openScanFolderBtn.onClick = [this]
    {
        juce::File dir = scanPathsList != nullptr ? scanPathsList->getSelectedDirectory() : juce::File();
        if (! dir.isDirectory())
        {
            const auto paths = engine.getScanner().getSearchPaths();
            for (int i = 0; i < paths.getNumPaths(); ++i)
                if (paths[i].isDirectory()) { dir = paths[i]; break; }
        }
        if (! dir.isDirectory())
            dir = juce::File ("C:\\Program Files\\Common Files\\VST3");
        if (dir.isDirectory())
            dir.startAsProcess();
    };
    content.addChildComponent (openScanFolderBtn);

    makeButtonVariant (resetScanPathsBtn, "subtle");
    resetScanPathsBtn.setTooltip ("Restore the default system VST3/VST plugin scan directories.");
    resetScanPathsBtn.onClick = [this]
    {
        engine.getScanner().resetSearchPaths();
        updateScanPathsUi();
        updateScanText();
    };
    content.addChildComponent (resetScanPathsBtn);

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
    for (auto* b : { &scanButton, &retryButton, &presetsFolderBtn })
        content.addChildComponent (b);
    updateScanPathsUi();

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

    // --- Tab 4: Phone Remote ---
    wsPort.setFont (Theme::mono (12.5f));
    wsPort.setIndents (7, 5);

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

    wsRequirePin.setToggleState (s.wsRequirePin(), juce::dontSendNotification);
    wsRequirePin.onClick = [this]
    {
        AppSettings::get().setWsRequirePin (wsRequirePin.getToggleState());
        if (cb.remoteChanged) cb.remoteChanged();
        updatePhoneLinkUi();
    };
    makeClickable (wsRequirePin);
    content.addChildComponent (wsRequirePin);

    wsPinBox.setFont (Theme::mono (12.0f));
    wsPinBox.setIndents (8, 5);
    wsPinBox.setInputRestrictions (8, "0123456789");
    wsPinBox.setText (s.wsPin(), false);
    wsPinBox.setTitle ("Phone remote pairing PIN (4-8 digits)");
    auto commitWsPin = [this]
    {
        const auto clean = wsPinBox.getText().retainCharacters ("0123456789");
        if (clean.length() < 4)
        {
            wsPinBox.setText (AppSettings::get().wsPin(), false);
            return;
        }
        AppSettings::get().setWsPin (clean);
        wsPinBox.setText (AppSettings::get().wsPin(), false);
        if (cb.remoteChanged) cb.remoteChanged();
        updatePhoneLinkUi();
    };
    wsPinBox.onReturnKey = commitWsPin;
    wsPinBox.onFocusLost = commitWsPin;
    content.addChildComponent (wsPinBox);

    makeButtonVariant (regenPinButton, "subtle");
    regenPinButton.setTooltip ("Generate a new random 6-digit pairing PIN.");
    regenPinButton.onClick = [this]
    {
        wsPinBox.setText (AppSettings::get().regenerateWsPin(), false);
        if (cb.remoteChanged) cb.remoteChanged();
        updatePhoneLinkUi();
    };
    content.addChildComponent (regenPinButton);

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

    obsEnabledToggle.setToggleState (s.obsEnabled(), juce::dontSendNotification);
    obsEnabledToggle.onClick = [this]
    {
        AppSettings::get().setObsEnabled (obsEnabledToggle.getToggleState());
        if (cb.obsChanged) cb.obsChanged();
        content.repaint (obsStatusBox);
    };
    makeClickable (obsEnabledToggle);
    content.addChildComponent (obsEnabledToggle);

    obsAutoDmcaToggle.setToggleState (s.obsAutoDmca(), juce::dontSendNotification);
    obsAutoDmcaToggle.onClick = [this]
    {
        AppSettings::get().setObsAutoDmca (obsAutoDmcaToggle.getToggleState());
        if (cb.obsChanged) cb.obsChanged();
    };
    makeClickable (obsAutoDmcaToggle);
    content.addChildComponent (obsAutoDmcaToggle);

    obsSyncScenesToggle.setToggleState (s.obsSyncScenes(), juce::dontSendNotification);
    obsSyncScenesToggle.onClick = [this]
    {
        AppSettings::get().setObsSyncScenes (obsSyncScenesToggle.getToggleState());
        if (cb.obsChanged) cb.obsChanged();
    };
    makeClickable (obsSyncScenesToggle);
    content.addChildComponent (obsSyncScenesToggle);

    auto commitObsEndpoint = [this]
    {
        AppSettings::get().setObsHost (obsHostBox.getText());
        const int p = obsPortBox.getText().getIntValue();
        if (p >= 1 && p <= 65535)
            AppSettings::get().setObsPort (p);
        obsPortBox.setText (juce::String (AppSettings::get().obsPort()), false);
        AppSettings::get().setObsPassword (obsPassBox.getText());
        if (cb.obsChanged) cb.obsChanged();
        content.repaint (obsStatusBox);
    };
    obsHostBox.setFont (Theme::mono (12.0f));
    obsHostBox.setIndents (7, 5);
    obsHostBox.setText (s.obsHost(), false);
    obsHostBox.onReturnKey = commitObsEndpoint;
    obsHostBox.onFocusLost = commitObsEndpoint;
    content.addChildComponent (obsHostBox);

    obsPortBox.setFont (Theme::mono (12.0f));
    obsPortBox.setIndents (7, 5);
    obsPortBox.setInputRestrictions (5, "0123456789");
    obsPortBox.setText (juce::String (s.obsPort()), false);
    obsPortBox.onReturnKey = commitObsEndpoint;
    obsPortBox.onFocusLost = commitObsEndpoint;
    content.addChildComponent (obsPortBox);

    obsPassBox.setPasswordCharacter (0x2022);
    obsPassBox.setFont (Theme::mono (12.0f));
    obsPassBox.setIndents (7, 5);
    obsPassBox.setText (s.obsPassword(), false);
    obsPassBox.setTextToShowWhenEmpty ("Optional password", Theme::p().textFaint);
    obsPassBox.onReturnKey = commitObsEndpoint;
    obsPassBox.onFocusLost = commitObsEndpoint;
    content.addChildComponent (obsPassBox);

    mediaKeysToggle.setToggleState (s.mediaKeysEnabled(), juce::dontSendNotification);
    mediaKeysToggle.onClick = [this]
    {
        AppSettings::get().setMediaKeysEnabled (mediaKeysToggle.getToggleState());
        if (cb.mediaKeysChanged) cb.mediaKeysChanged();
    };
    makeClickable (mediaKeysToggle);
    content.addChildComponent (mediaKeysToggle);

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

    makeButtonVariant (authorGithubButton, "subtle");
    authorGithubButton.onClick = [] { juce::URL ("https://github.com/itzcaesar").launchInDefaultBrowser(); };
    content.addChildComponent (authorGithubButton);

    makeButtonVariant (releasesButton, "subtle");
    releasesButton.onClick = [] { juce::URL ("https://github.com/itzcaesar/OpenMix/releases").launchInDefaultBrowser(); };
    content.addChildComponent (releasesButton);

    auto* app = juce::JUCEApplication::getInstance();
    const juce::String appVer = app != nullptr ? app->getApplicationVersion() : juce::String (JUCE_APPLICATION_VERSION_STRING);
    setUpdateStatus (hasAvailableUpdate ? ("Update " + availableVersion + " is ready to install.")
                                        : ("Installed version: v" + appVer),
                     hasAvailableUpdate, availableVersion);

    engine.getScanner().addChangeListener (this);
    engine.getDeviceManager().addChangeListener (this);
    updateScanText();
    search.setTitle ("Search settings");
    search.setTextToShowWhenEmpty ("Search settings", Theme::p().textDim);
    search.setMultiLine (false);
    search.onTextChange = [this] { filterSettings(); };
    search.onEscapeKey = [this] { search.clear(); };
    search.onReturnKey = [this] { if (! hits.empty() && hits.front()->isEnabled()) hits.front()->onClick(); };
    addAndMakeVisible (search);
    resultView.setViewedComponent (&results, false);
    resultView.setScrollBarsShown (true, false);
    addChildComponent (resultView);
    indexSettings();
    selectTab (activeTab);
    setSize (preferredWidth, preferredHeight);
}

SettingsPanel::~SettingsPanel()
{
    stopTimer();
    sceneFadeBox.removeMouseListener (this);
    monitorDimBox.removeMouseListener (this);
    replaySecondsBox.removeMouseListener (this);
    engine.getScanner().removeChangeListener (this);
    engine.getDeviceManager().removeChangeListener (this);
}

void SettingsPanel::timerCallback()
{
    if (activeTab == Tab::Audio || activeTab == Tab::Remote)
        content.repaint();
}

void SettingsPanel::changeListenerCallback (juce::ChangeBroadcaster* src)
{
    if (src == &engine.getScanner())
    {
        updateScanPathsUi();
        updateScanText();
    }
    else if (src == &engine.getDeviceManager())
        updateAudioSummary();
}

void SettingsPanel::indexSettings()
{
    // Collect static labels from the real layouts. Never read editor text or selected values.
    const auto original = activeTab;
    for (int i = 0; i < numTabs; ++i)
    {
        activeTab = (Tab) i;
        updateVisibilityForTab();
        measureAndLayout (true);
        for (const auto& card : cards)
        {
            auto words = card.title + " " + tabTitle (activeTab);
            for (const auto& row : rowLabels)
                if (card.bounds.contains (row.bounds.getCentre()))
                    words << " " << row.title << " " << row.subtitle;
            for (auto* child : content.getChildren())
                if (child->isVisible() && card.bounds.contains (child->getBounds().getCentre()))
                {
                    words << " " << child->getTitle();
                    if (auto* b = dynamic_cast<juce::Button*> (child)) words << " " << b->getButtonText();
                }
            if (card.title.startsWith ("OBS")) words << " host password port";
            if (card.title.startsWith ("Phone")) words << " PIN port QR";
            searchIndex.push_back ({ activeTab, card.title, words });
        }
    }
    activeTab = original;
}

void SettingsPanel::layoutResults()
{
    const int w = juce::jmax (1, resultView.getWidth() - resultView.getScrollBarThickness());
    int y = 0;
    for (auto& hit : hits)
    {
        hit->setBounds (0, y, w, 62);
        y += 66;
    }
    results.setSize (w, y);
}

void SettingsPanel::filterSettings()
{
    struct Result : juce::TextButton
    {
        juce::String section;
        void paintButton (juce::Graphics& g, bool over, bool down) override
        {
            auto area = getLocalBounds();
            const auto& t = Theme::p();
            g.setColour (over || down || hasKeyboardFocus (false) ? t.raised : t.window);
            g.fillRoundedRectangle (area.toFloat(), Theme::controlRadius);
            area.reduce (8, 4);
            g.setColour (t.textDim);
            g.setFont (Theme::ui (11.0f, true));
            g.drawText (section, area.removeFromTop (17), juce::Justification::centredLeft);
            g.setColour (t.text);
            g.setFont (Theme::ui (12.0f));
            g.drawFittedText (getButtonText(), area, juce::Justification::centredLeft, 2);
        }
    };
    hits.clear();
    highlighted.clear();
    content.repaint();
    const auto query = search.getText().trim();
    for (auto& nav : navButtons) nav->setVisible (query.isEmpty());
    resultView.setVisible (query.isNotEmpty());
    if (query.isEmpty()) return;
    const auto terms = juce::StringArray::fromTokens (query, " ", "");
    for (const auto& entry : searchIndex)
    {
        if (! std::all_of (terms.begin(), terms.end(), [&] (const auto& term) { return entry.keywords.containsIgnoreCase (term); }))
            continue;
        auto hit = std::make_unique<Result>();
        hit->section = tabTitle (entry.tab);
        hit->setButtonText (entry.title);
        hit->setTitle (hit->section + " / " + entry.title);
        hit->onClick = [this, entry] { reveal (entry); };
        results.addAndMakeVisible (*hit);
        hits.push_back (std::move (hit));
    }
    if (hits.empty())
    {
        auto empty = std::make_unique<Result>();
        empty->section = "No results";
        empty->setButtonText ("Try another term or press Esc to clear.");
        empty->setEnabled (false);
        results.addAndMakeVisible (*empty);
        hits.push_back (std::move (empty));
    }
    layoutResults();
    resultView.setViewPosition (0, 0);
}

void SettingsPanel::reveal (const SearchEntry& entry)
{
    selectTab (entry.tab);
    highlighted = entry.title;
    for (const auto& card : cards)
        if (card.title == highlighted)
            viewport.setViewPosition (0, juce::jmax (0, card.bounds.getY() - 8));
    content.repaint();
}

bool SettingsPanel::searchSettings (const juce::String& query)
{
    search.setText (query, false);
    filterSettings();
    if (hits.empty() || ! hits.front()->isEnabled()) return false;
    hits.front()->onClick();
    return highlighted.isNotEmpty();
}

void SettingsPanel::selectTab (Tab tab)
{
    highlighted.clear();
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
    else if (activeTab == Tab::Plugins)
    {
        updateScanPathsUi();
        updateScanText();
    }

    updateVisibilityForTab();
    if (activeTab == Tab::Audio || activeTab == Tab::Remote)
        startTimerHz (1);
    else
        stopTimer();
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
                       &importSessionBtn, &exportSessionBtn, &importRigBtn, &exportRigBtn, &resetSessionBtn });
            break;

        case Tab::Console:
            showAll ({ &darkThemeBtn, &lightThemeBtn,
                       &modernFontBtn, &systemFontBtn, &smoothAaBtn, &hintedFontBtn,
                       &showSoundboard, &meterHoldBox, &silenceAlert,
                       &sceneFadeBox, &soloAflBtn, &soloPflBtn, &monitorDimBox,
                       &hotkeysButton, &routingButton });
            break;

        case Tab::Audio:
            showAll ({ &audioSettingsBtn, &restartEngineBtn, &autoRestartBox, &lowLatencyExtToggle,
                       &registerAsioBtn, &unregisterAsioBtn,
                       &recordWhatBox, &recordMixdownToggle, &recordFormatBox, &recordBitDepthBox,
                       &recordingsFolderBox, &browseRecFolderBtn, &resetRecFolderBtn, &openRecFolderBtn,
                       &replaySecondsBox, &replayBusBox, &replayMultiTrackToggle, &resetDropoutsBtn, &showDropoutsToggle });
            break;

        case Tab::Plugins:
            showAll ({ scanPathsList.get(), &scanPathInput, &addScanPathBtn, &browseScanPathBtn,
                       &removeScanPathBtn, &openScanFolderBtn, &resetScanPathsBtn,
                       &scanButton, &retryButton, &presetsFolderBtn,
                       &pluginProbe, &pluginSandbox });
            break;

        case Tab::Remote:
            showAll ({ &wsEnabled, &wsPort, &wsRequirePin, &wsPinBox, &regenPinButton,
                       &wsUrlBox, &copyPhoneUrlButton, &qrPhoneButton,
                       &obsEnabledToggle, &obsHostBox, &obsPortBox, &obsPassBox,
                       &obsAutoDmcaToggle, &obsSyncScenesToggle,
                       &mediaKeysToggle });
            break;

        case Tab::About:
            showAll ({ &checkUpdates, &checkNowButton, &logsButton, &aboutRecFolderBtn,
                       &githubButton, &authorGithubButton, &releasesButton });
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

void SettingsPanel::syncCustomComboValues()
{
    {
        static constexpr int kFadeChoicesMs[] { 0, 250, 500, 1000, 2000, 5000 };
        const int ms = AppSettings::get().sceneFadeMs();
        int sel = -1;
        for (int i = 0; i < 6; ++i)
            if (ms == kFadeChoicesMs[i])
                sel = i + 1;
        if (sel > 0)
            sceneFadeBox.setSelectedId (sel, juce::dontSendNotification);
        else
            sceneFadeBox.setText (juce::String (ms / 1000.0, 2) + " s", juce::dontSendNotification);
    }
    {
        static constexpr float kDimDbChoices[] { -10.0f, -15.0f, -20.0f, -30.0f, -40.0f };
        const float dim = engine.monitorDimDb.load();
        int sel = -1;
        for (int i = 0; i < 5; ++i)
            if (std::abs (dim - kDimDbChoices[i]) < 0.05f)
                sel = i + 1;
        if (sel > 0)
            monitorDimBox.setSelectedId (sel, juce::dontSendNotification);
        else
            monitorDimBox.setText (juce::String (dim, 1) + " dB", juce::dontSendNotification);
    }
    {
        static constexpr int kReplayChoicesSec[] { 0, 15, 30, 60, 120, 300 };
        const int sec = AppSettings::get().replaySeconds();
        int sel = -1;
        for (int i = 0; i < 6; ++i)
            if (sec == kReplayChoicesSec[i])
                sel = i + 1;
        if (sel > 0)
            replaySecondsBox.setSelectedId (sel, juce::dontSendNotification);
        else
            replaySecondsBox.setText ("Last " + juce::String (sec) + " seconds", juce::dontSendNotification);
    }
}

void SettingsPanel::showCustomSceneFadePopup()
{
    juce::Component::SafePointer<SettingsPanel> safe (this);
    showCustomValuePopup (
        &sceneFadeBox, sceneFadeBox.getScreenBounds(),
        "Scene crossfade time",
        juce::String (AppSettings::get().sceneFadeMs() / 1000.0, 2) + " s",
        "0.0 .. 30.0 s",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr) return;
            const auto t = txt.trim();
            const double v = (t.equalsIgnoreCase ("instant") || t.equalsIgnoreCase ("off")) ? 0.0 : t.getDoubleValue();
            const int ms = t.containsIgnoreCase ("ms") ? juce::roundToInt (v) : juce::roundToInt (v * 1000.0);
            AppSettings::get().setSceneFadeMs (juce::jlimit (0, 30000, ms));
            safe->syncCustomComboValues();
        },
        [safe]
        {
            if (safe == nullptr) return;
            AppSettings::get().setSceneFadeMs (0);
            safe->syncCustomComboValues();
        });
}

void SettingsPanel::showCustomMonitorDimPopup()
{
    juce::Component::SafePointer<SettingsPanel> safe (this);
    showCustomValuePopup (
        &monitorDimBox, monitorDimBox.getScreenBounds(),
        "Monitor dim attenuation",
        juce::String (engine.monitorDimDb.load(), 1) + " dB",
        "-60 .. -3 dB",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr) return;
            float db = txt.trim().getFloatValue();
            if (db > 0.0f) db = -db;
            safe->engine.monitorDimDb.store (juce::jlimit (-60.0f, -3.0f, db));
            Session::save (safe->engine);
            safe->syncCustomComboValues();
        },
        [safe]
        {
            if (safe == nullptr) return;
            safe->engine.monitorDimDb.store (-20.0f);
            Session::save (safe->engine);
            safe->syncCustomComboValues();
        });
}

void SettingsPanel::showCustomReplaySecondsPopup()
{
    juce::Component::SafePointer<SettingsPanel> safe (this);
    showCustomValuePopup (
        &replaySecondsBox, replaySecondsBox.getScreenBounds(),
        "Instant replay duration",
        juce::String (AppSettings::get().replaySeconds()) + " s",
        "0 .. 600 s",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr) return;
            const auto t = txt.trim();
            const int sec = t.equalsIgnoreCase ("off") ? 0 : juce::jlimit (0, 600, t.getIntValue());
            AppSettings::get().setReplaySeconds (sec);
            safe->syncCustomComboValues();
            if (safe->cb.recordingChanged) safe->cb.recordingChanged();
        },
        [safe]
        {
            if (safe == nullptr) return;
            AppSettings::get().setReplaySeconds (60);
            safe->syncCustomComboValues();
            if (safe->cb.recordingChanged) safe->cb.recordingChanged();
        });
}

void SettingsPanel::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu())
        return;
    if (e.eventComponent == &sceneFadeBox || sceneFadeBox.isParentOf (e.eventComponent))
        showCustomSceneFadePopup();
    else if (e.eventComponent == &monitorDimBox || monitorDimBox.isParentOf (e.eventComponent))
        showCustomMonitorDimPopup();
    else if (e.eventComponent == &replaySecondsBox || replaySecondsBox.isParentOf (e.eventComponent))
        showCustomReplaySecondsPopup();
}

void SettingsPanel::updateAudioSummary()
{
    if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice())
    {
        audioDeviceActive = true;
        audioDeviceTitle = dev->getTypeName() + juce::String::fromUTF8 ("  \xc2\xb7  ") + dev->getName();
        const double sr = dev->getCurrentSampleRate();
        const int bs = dev->getCurrentBufferSizeSamples();
        const int reportedLatSamples = dev->getInputLatencyInSamples() + dev->getOutputLatencyInSamples();
        const double latMs = sr > 0.0
            ? 1000.0 * (reportedLatSamples > 0 ? reportedLatSamples : bs) / sr
            : 0.0;
        const int xruns = juce::jmax (0, engine.deviceDropouts()) + engine.getLinkDropouts();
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

void SettingsPanel::updateScanText()
{
    auto& scanner = engine.getScanner();
    const int found = scanner.getPlugins().size();
    const int skipped = scanner.getSkippedFiles().size();
    const int numFolders = scanner.getSearchPaths().getNumPaths();

    if (scanner.isScanning())
    {
        const auto cur = scanner.getCurrentPluginName();
        scanText = "Scanning plugins: " + juce::String (scanner.getNumDone()) + " of "
                 + juce::String (scanner.getNumToScan()) + " files checked"
                 + (cur.isNotEmpty() ? " (" + cur + ")..." : "...");
    }
    else if (found == 0 && skipped == 0)
    {
        scanText = "No VST3 plugins found yet. Install some or add a folder, then Scan for new plugins.";
    }
    else
    {
        scanText = juce::String (found) + (found == 1 ? " plugin ready" : " plugins ready")
                 + " across " + juce::String (numFolders) + (numFolders == 1 ? " folder" : " folders")
                 + (skipped > 0 ? juce::String::fromUTF8 ("  \xc2\xb7  ") + juce::String (skipped) + " skipped after crashing or timing out during scan." : ".");
    }

    retryButton.setEnabled (! scanner.isScanning() && skipped > 0);
    scanButton.setEnabled (! scanner.isScanning());
    content.repaint (scanStatusBox);
}

void SettingsPanel::updateScanPathsUi()
{
    auto& scanner = engine.getScanner();
    if (scanPathsList != nullptr)
        scanPathsList->setPaths (scanner.getSearchPaths(), scanner.getDefaultSearchPaths());

    const int sel = scanPathsList != nullptr ? scanPathsList->getSelectedIndex() : -1;
    removeScanPathBtn.setEnabled (sel >= 0);
    resetScanPathsBtn.setEnabled (scanner.hasCustomSearchPaths());
    openScanFolderBtn.setEnabled (scanner.getSearchPaths().getNumPaths() > 0 || sel >= 0);
}

void SettingsPanel::confirmAndAddScanPaths (const juce::StringArray& rawPaths)
{
    juce::Array<juce::File> dirs;
    juce::StringArray missing;
    juce::StringArray risky;

    for (const auto& p : rawPaths)
    {
        const juce::File f (p);
        const auto dir = f.hasFileExtension (".vst3") ? f.getParentDirectory() : f;
        if (! dir.isDirectory())
        {
            missing.add (p);
            continue;
        }
        dirs.addIfNotAlreadyThere (dir);
        if (PluginScanner::isPotentiallyUnsuitableScanPath (dir))
            risky.add (dir.getFullPathName());
    }

    if (dirs.isEmpty())
    {
        if (! missing.isEmpty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                "Folder not found", "Could not find directory:\n" + missing[0]);
        return;
    }

    auto commit = [this, dirs]
    {
        bool anyAdded = false;
        for (const auto& d : dirs)
            if (engine.getScanner().addSearchPath (d))
                anyAdded = true;
        if (anyAdded)
        {
            scanPathInput.clear();
            updateScanPathsUi();
            engine.getScanner().startScan (false);
            updateScanText();
        }
    };

    if (! risky.isEmpty())
    {
        juce::Component::SafePointer<SettingsPanel> safe (this);
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon)
                .withTitle ("Plugin Scanning")
                .withMessage ("Scanning \"" + risky[0]
                              + "\" recursively includes OS or user folders and may take a long time.\n\nAdd and scan it anyway?")
                .withButton ("Add & Scan", 1)
                .withButton ("Cancel", 0)
                .withAssociatedComponent (this),
            [safe, commit] (int res) { if (safe != nullptr && res == 1) commit(); });
        return;
    }

    commit();
}

void SettingsPanel::updateAsioDriverUi()
{
    const auto dllFile = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("OpenMixASIO.dll");
    const bool dllPresent = dllFile.existsAsFile();
    asioRegistered = false;
    juce::String registeredPath;

#ifdef _WIN32
    HKEY hkAsio = nullptr;
    if (RegOpenKeyExW (HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO\\OpenMix ASIO", 0, KEY_READ, &hkAsio) == ERROR_SUCCESS)
    {
        wchar_t clsid[96] {};
        DWORD clsidBytes = sizeof (clsid);
        DWORD type = 0;
        if (RegQueryValueExW (hkAsio, L"CLSID", nullptr, &type, reinterpret_cast<LPBYTE> (clsid), &clsidBytes) == ERROR_SUCCESS && type == REG_SZ)
        {
            const juce::String keyPath = "CLSID\\" + juce::String (clsid) + "\\InprocServer32";
            HKEY hkSrv = nullptr;
            if (RegOpenKeyExW (HKEY_CLASSES_ROOT, keyPath.toWideCharPointer(), 0, KEY_READ, &hkSrv) == ERROR_SUCCESS)
            {
                wchar_t srvPath[MAX_PATH] {};
                DWORD srvCb = sizeof (srvPath);
                if (RegQueryValueExW (hkSrv, nullptr, nullptr, &type, reinterpret_cast<LPBYTE> (srvPath), &srvCb) == ERROR_SUCCESS)
                {
                    registeredPath = juce::String (srvPath);
                    asioRegistered = juce::File (registeredPath).existsAsFile();
                }
                RegCloseKey (hkSrv);
            }
        }
        RegCloseKey (hkAsio);
    }
#endif

    if (asioRegistered)
    {
        asioStatusTitle = "OpenMix ASIO registered for DAWs";
        asioStatusDetail = registeredPath;
    }
    else if (dllPresent)
    {
        asioStatusTitle = "OpenMixASIO.dll ready (not registered in Windows)";
        asioStatusDetail = dllFile.getFullPathName();
    }
    else
    {
        asioStatusTitle = "OpenMixASIO.dll not found next to OpenMix.exe";
        asioStatusDetail = dllFile.getFullPathName();
    }

    registerAsioBtn.setEnabled (dllPresent);
    registerAsioBtn.setButtonText (asioRegistered ? "Re-register ASIO Driver" : "Register ASIO Driver");
    unregisterAsioBtn.setEnabled (asioRegistered && dllPresent);
    content.repaint (asioStatusBox);
}

void SettingsPanel::runAsioRegsvr (bool unregister)
{
#ifdef _WIN32
    const auto dllFile = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("OpenMixASIO.dll");
    if (! dllFile.existsAsFile())
    {
        updateAsioDriverUi();
        return;
    }
    WCHAR sysDir[MAX_PATH] {};
    juce::String regsvr = "regsvr32.exe";
    if (GetSystemDirectoryW (sysDir, MAX_PATH) > 0)
    {
        const auto full = juce::File (juce::String (sysDir)).getChildFile ("regsvr32.exe");
        if (full.existsAsFile())
            regsvr = full.getFullPathName();
    }
    const juce::String args = (unregister ? "/u /s \"" : "/s \"") + dllFile.getFullPathName() + "\"";
    SHELLEXECUTEINFOW sei {};
    sei.cbSize = sizeof (sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = regsvr.toWideCharPointer();
    sei.lpParameters = args.toWideCharPointer();
    sei.nShow = SW_HIDE;
    if (ShellExecuteExW (&sei) && sei.hProcess != nullptr)
    {
        WaitForSingleObject (sei.hProcess, 5000);
        CloseHandle (sei.hProcess);
    }
#else
    juce::ignoreUnused (unregister);
#endif
    updateAsioDriverUi();
}

void SettingsPanel::updatePhoneLinkUi()
{
    const bool enabled = AppSettings::get().wsEnabled();
    const bool pinOn   = AppSettings::get().wsRequirePin();
    const int port = AppSettings::get().wsPort();
    const auto primary = RemoteServer::getPrimaryUrl (port);
    wsUrlBox.setColour (juce::TextEditor::textColourId, enabled ? Theme::p().text : Theme::p().textDim);
    wsUrlBox.setText (primary, false);
    wsUrlBox.applyColourToAllText (enabled ? Theme::p().text : Theme::p().textDim);
    wsUrlBox.setCaretPosition (0);
    wsUrlBox.setTooltip (enabled ? primary : ("Enable above to serve " + primary));
    const bool blocked = enabled && RemoteServer::getFirewallStatus() != RemoteServer::FirewallStatus::allowed;
    if (blocked != phoneFirewallBlocked)
    {
        phoneFirewallBlocked = blocked;
        resized();   // the note under the link says why phones can't connect
    }
    wsPinBox.setEnabled (pinOn);
    regenPinButton.setEnabled (pinOn);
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
        if (highlighted == card.title)
        {
            g.setColour (Theme::p().accent);
            g.drawRoundedRectangle (card.bounds.toFloat().reduced (1.0f), Theme::controlRadius, 2.0f);
        }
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

    if (activeTab == Tab::Audio && ! asioStatusBox.isEmpty())
    {
        const auto bf = asioStatusBox.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (bf, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (bf, Theme::controlRadius, 1.0f);

        auto inner = asioStatusBox.reduced (12, 8);
        auto topRow = inner.removeFromTop (18);
        g.setColour (asioRegistered ? t.meterLow : t.meterMid);
        g.fillEllipse (topRow.removeFromLeft (10).withSizeKeepingCentre (8, 8).toFloat());
        topRow.removeFromLeft (6);
        g.setFont (Theme::ui (12.5f, true));
        g.setColour (t.text);
        g.drawText (asioStatusTitle, topRow, juce::Justification::centredLeft, true);

        inner.removeFromTop (3);
        g.setFont (Theme::mono (11.0f));
        g.setColour (t.textDim);
        g.drawText (asioStatusDetail, inner, juce::Justification::centredLeft, true);
    }

    if (activeTab == Tab::Audio && ! healthChartBox.isEmpty())
    {
        const auto bf = healthChartBox.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (bf, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (bf, Theme::controlRadius, 1.0f);

        const auto pts = engine.getHealthTimeline();
        auto plot = healthChartBox.reduced (10, 8);
        auto hdr = plot.removeFromTop (16);
        g.setFont (Theme::ui (11.5f, true));
        g.setColour (t.textDim);
        const auto totalDrop = engine.getLinkDropouts();
        g.drawText ("Buffer Health Timeline (90 s)", hdr.removeFromLeft (200), juce::Justification::centredLeft);
        g.setFont (Theme::mono (11.0f));
        g.setColour (totalDrop > 0 ? t.meterMid : t.meterLow);
        g.drawText ("Total dropouts: " + juce::String (totalDrop), hdr, juce::Justification::centredRight);

        plot.removeFromTop (4);
        if (! pts.empty() && plot.getWidth() > 20 && plot.getHeight() > 16)
        {
            float maxMs = 20.0f;
            for (const auto& p : pts) maxMs = juce::jmax (maxMs, p.maxBridgeMs);
            const int n = (int) pts.size();
            const float stepX = (float) plot.getWidth() / (float) juce::jmax (1, n - 1);

            juce::Path path;
            for (int i = 0; i < n; ++i)
            {
                const float x = (float) plot.getX() + (float) i * stepX;
                const float norm = juce::jlimit (0.0f, 1.0f, pts[(size_t) i].maxBridgeMs / maxMs);
                const float py = (float) plot.getBottom() - norm * (float) plot.getHeight();
                if (i == 0) path.startNewSubPath (x, py);
                else        path.lineTo (x, py);

                if (pts[(size_t) i].dropoutDelta > 0)
                {
                    g.setColour (t.meterHigh.withAlpha (0.85f));
                    g.fillRect (x - 1.5f, (float) plot.getY(), 3.0f, (float) plot.getHeight());
                }
            }
            g.setColour (t.accent);
            g.strokePath (path, juce::PathStrokeType (1.6f));
        }
        else
        {
            g.setFont (Theme::ui (11.5f));
            g.setColour (t.textFaint);
            g.drawText ("Collecting telemetry...", plot, juce::Justification::centred);
        }
    }

    if (activeTab == Tab::Audio && ! healthRowsBox.isEmpty())
    {
        const auto rows = engine.getBridgeHealthRows();
        const auto bf = healthRowsBox.toFloat().reduced (0.5f);
        g.setColour (t.selBg);
        g.fillRoundedRectangle (bf, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (bf, Theme::controlRadius, 1.0f);

        auto area = healthRowsBox.reduced (10, 6);
        if (rows.empty())
        {
            g.setFont (Theme::ui (12.0f));
            g.setColour (t.textDim);
            g.drawText ("No active extra ClockBridges (hardware devices / app loops / ASIO).", area, juce::Justification::centredLeft);
        }
        else
        {
            for (const auto& r : rows)
            {
                if (area.getHeight() < 18) break;
                auto row = area.removeFromTop (20);
                g.setColour ((r.underruns + r.overruns) > 0 ? t.meterMid : t.meterLow);
                g.fillEllipse (row.removeFromLeft (10).withSizeKeepingCentre (6, 6).toFloat());
                row.removeFromLeft (6);
                g.setFont (Theme::ui (12.0f));
                g.setColour (t.text);
                g.drawText (r.name, row.removeFromLeft (190), juce::Justification::centredLeft, true);

                g.setFont (Theme::mono (11.0f));
                g.setColour (t.textDim);
                const auto stats = juce::String (r.delayMs, 1) + " ms  |  correction "
                                 + juce::String (r.ratioPpm >= 0 ? "+" : "") + juce::String (r.ratioPpm, 0) + " ppm  |  "
                                 + juce::String (r.underruns) + "u / " + juce::String (r.overruns) + "o";
                g.drawText (stats, row, juce::Justification::centredRight, true);
            }
        }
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
        const bool none = engine.getScanner().getPlugins().isEmpty();
        g.setColour (scanning || none ? t.accent : t.meterLow);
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
        if (! wsPinLabelArea.isEmpty())
            g.drawText ("PIN", wsPinLabelArea, juce::Justification::centredRight);
        if (! obsHostLabelArea.isEmpty())
            g.drawText ("Host", obsHostLabelArea, juce::Justification::centredRight);
        if (! obsPortLabelArea.isEmpty())
            g.drawText ("Port", obsPortLabelArea, juce::Justification::centredRight);
        if (! obsPassLabelArea.isEmpty())
            g.drawText ("Password", obsPassLabelArea, juce::Justification::centredRight);

        if (! obsStatusBox.isEmpty())
        {
            const auto bf = obsStatusBox.toFloat().reduced (0.5f);
            g.setColour (t.selBg);
            g.fillRoundedRectangle (bf, Theme::controlRadius);
            g.setColour (t.line);
            g.drawRoundedRectangle (bf, Theme::controlRadius, 1.0f);

            juce::String title = "OBS WebSocket disabled";
            juce::String detail = "Default obs-websocket v5 port is 4455 (OBS -> Tools -> WebSocket Server Settings).";
            bool conn = false, live = false;
            if (cb.getObsStatus)
                std::tie (title, detail, conn, live) = cb.getObsStatus();

            auto inner = obsStatusBox.reduced (12, 8);
            auto topRow = inner.removeFromTop (18);
            g.setColour (live ? t.meterHigh : conn ? t.meterLow : t.textDim);
            g.fillEllipse (topRow.removeFromLeft (10).withSizeKeepingCentre (8, 8).toFloat());
            topRow.removeFromLeft (6);
            g.setFont (Theme::ui (12.5f, true));
            g.setColour (t.text);
            g.drawText (title, topRow, juce::Justification::centredLeft, true);

            inner.removeFromTop (3);
            g.setFont (Theme::mono (11.0f));
            g.setColour (t.textDim);
            g.drawText (detail, inner, juce::Justification::centredLeft, true);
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
            auto* app = juce::JUCEApplication::getInstance();
            const juce::String ver = app != nullptr ? app->getApplicationVersion() : juce::String (JUCE_APPLICATION_VERSION_STRING);
            g.setFont (Theme::ui (15.5f, true));
            g.setColour (t.text);
            g.drawText ("OpenMix v" + ver,
                        inner.removeFromTop (22), juce::Justification::centredLeft);
            g.setFont (Theme::ui (12.5f, true));
            g.setColour (t.accent);
            g.drawText ("Created by Muhammad Caesar Rifqi (@itzcaesar)  |  github.com/itzcaesar",
                        inner.removeFromTop (20), juce::Justification::centredLeft);
            inner.removeFromTop (4);
            g.setFont (Theme::ui (12.0f));
            g.setColour (t.textDim);
            g.drawFittedText ("Low-latency digital broadcast, streaming, and studio audio mixer for Windows.\n"
                              "Repository: https://github.com/itzcaesar/OpenMix  |  License: GNU AGPLv3\n"
                              "Built with JUCE 9 (AGPLv3), RNNoise (BSD-3-Clause), DeepFilterNet 3 (MIT/Apache-2.0), "
                              "WSOLA, obs-websocket v5, Windows Media Foundation / SMTC, and yt-dlp.",
                              inner, juce::Justification::topLeft, 5);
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
        audioStatusBox = asioStatusBox = healthChartBox = healthRowsBox = scanStatusBox
            = wsPortLabelArea = wsPinLabelArea = obsStatusBox = obsHostLabelArea = obsPortLabelArea = obsPassLabelArea
            = updateStatusBox = aboutSummaryBox = {};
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
                CardBuilder c (*this, applyBounds, y, "Session & Rig Backup", innerX, innerW);
                auto lbl = c.take (34, 6);
                auto pathRow = c.take (kRowH, 10);
                auto rigRow = c.take (kRowH, 8);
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

                    const int rw = (rigRow.getWidth() - 8) / 2;
                    exportRigBtn.setBounds (rigRow.removeFromLeft (rw));
                    rigRow.removeFromLeft (8);
                    importRigBtn.setBounds (rigRow);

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
                placeRightControl (c.take (36, 10), "Auto-restart audio engine", "Automatically reopen audio if a USB interface resets or reconnects.",
                                   autoRestartBox, 260);
                auto llRow = c.take (26, 2);
                auto llNote = c.take (32);
                if (applyBounds)
                {
                    audioStatusBox = statusRect;
                    const int bw = (btnRow.getWidth() - 8) / 2;
                    audioSettingsBtn.setBounds (btnRow.removeFromLeft (bw));
                    btnRow.removeFromLeft (8);
                    restartEngineBtn.setBounds (btnRow);
                    lowLatencyExtToggle.setBounds (llRow);
                    notes.push_back ({ llNote.withTrimmedLeft (28),
                                       "About 12-18 ms less delay on wireless and USB mics, extra bus outputs and app capture. Bluetooth and older drivers fall back to normal mode by themselves." });
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "OpenMix Virtual ASIO Driver (DAWs)", innerX, innerW);
                auto st = c.take (52, 10);
                auto btnRow = c.take (kRowH);
                if (applyBounds)
                {
                    asioStatusBox = st;
                    unregisterAsioBtn.setBounds (btnRow.removeFromRight (116));
                    btnRow.removeFromRight (8);
                    registerAsioBtn.setBounds (btnRow);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Multi-track Stem Recording (WAV, FLAC & MP3)", innerX, innerW);
                placeRightControl (c.take (34), "Tracks to record", "Writes one time-aligned stereo stem per selected bus or strip.",
                                   recordWhatBox, 250);
                auto mixRow = c.take (26, 6);
                if (applyBounds)
                    recordMixdownToggle.setBounds (mixRow);
                placeRightControl (c.take (34), "Audio container", "WAV auto-splits safely before 4 GB; FLAC is lossless; MP3 is compact 320 kbps.",
                                   recordFormatBox, 250);
                placeRightControl (c.take (34, 10), "Sample bit depth", "24-bit PCM/FLAC suits most DAWs; 32-bit Float (WAV) preserves >0 dBFS peaks.",
                                   recordBitDepthBox, 250);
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
                auto mtRow = c.take (26);
                if (applyBounds) replayMultiTrackToggle.setBounds (mtRow);
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Buffer Health & Dropout Telemetry", innerX, innerW);
                auto chartRect = c.take (84, 8);
                auto rowsRect = c.take (104, 8);
                auto btnRow = c.take (kRowH);
                if (applyBounds)
                {
                    healthChartBox = chartRect;
                    healthRowsBox = rowsRect;
                    resetDropoutsBtn.setBounds (btnRow.removeFromRight (160));
                    btnRow.removeFromRight (12);
                    showDropoutsToggle.setBounds (btnRow);
                }
                c.finish();
            }
            break;
        }

        case Tab::Plugins:
        {
            {
                CardBuilder c (*this, applyBounds, y, "Plugin Scanner & Search Locations", innerX, innerW);
                auto st = c.take (38, 10);
                auto listRect = c.take (124, 8);
                auto addRow = c.take (kRowH, 8);
                auto dirBtnRow = c.take (kRowH, 10);
                auto scanRow = c.take (kRowH);
                if (applyBounds)
                {
                    scanStatusBox = st;
                    if (scanPathsList != nullptr)
                        scanPathsList->setBounds (listRect);

                    browseScanPathBtn.setBounds (addRow.removeFromRight (108));
                    addRow.removeFromRight (6);
                    addScanPathBtn.setBounds (addRow.removeFromRight (64));
                    addRow.removeFromRight (6);
                    scanPathInput.setBounds (addRow);

                    const int dbw = (dirBtnRow.getWidth() - 16) / 3;
                    removeScanPathBtn.setBounds (dirBtnRow.removeFromLeft (dbw));
                    dirBtnRow.removeFromLeft (8);
                    openScanFolderBtn.setBounds (dirBtnRow.removeFromLeft (dbw));
                    dirBtnRow.removeFromLeft (8);
                    resetScanPathsBtn.setBounds (dirBtnRow);

                    const int sbw = (scanRow.getWidth() - 16) / 3;
                    scanButton.setBounds (scanRow.removeFromLeft (sbw));
                    scanRow.removeFromLeft (8);
                    retryButton.setBounds (scanRow.removeFromLeft (sbw));
                    scanRow.removeFromLeft (8);
                    presetsFolderBtn.setBounds (scanRow);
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
                auto pinRow = c.take (kRowH, 8);
                auto linkRow = c.take (kRowH, 6);
                auto noteRow = c.take (32);
                if (applyBounds)
                {
                    wsPort.setBounds (topRow.removeFromRight (72));
                    topRow.removeFromRight (6);
                    wsPortLabelArea = topRow.removeFromRight (60);
                    topRow.removeFromRight (8);
                    wsEnabled.setBounds (topRow);

                    regenPinButton.setBounds (pinRow.removeFromRight (78));
                    pinRow.removeFromRight (6);
                    wsPinBox.setBounds (pinRow.removeFromRight (90));
                    pinRow.removeFromRight (6);
                    wsPinLabelArea = pinRow.removeFromRight (38);
                    pinRow.removeFromRight (8);
                    wsRequirePin.setBounds (pinRow);

                    auto lr = linkRow.withTrimmedLeft (28);
                    qrPhoneButton.setBounds (lr.removeFromRight (92));
                    lr.removeFromRight (6);
                    copyPhoneUrlButton.setBounds (lr.removeFromRight (82));
                    lr.removeFromRight (6);
                    wsUrlBox.setBounds (lr);
                    wsUrlBox.setCaretPosition (0);

                    notes.push_back ({ noteRow.withTrimmedLeft (28), phoneFirewallBlocked
                                       ? "Windows Firewall will block phones. Click QR / Open... and choose Allow through firewall."
                                       : "Scan the QR code on your phone to open (and auto-pair when PIN protection is enabled) over LAN Wi-Fi." });
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "OBS Studio WebSocket v5 Integration", innerX, innerW);
                auto about = c.take (34, 8);
                auto st = c.take (50, 8);
                auto topRow = c.take (26, 8);
                auto epRow = c.take (kRowH, 8);
                auto dRow = c.take (26, 6);
                auto sRow = c.take (26);
                if (applyBounds)
                {
                    notes.push_back ({ about, "Connects to OBS on this PC so OpenMix can show when you are live, switch OBS scenes "
                                              "with your OpenMix scenes, and turn on DMCA Safe while streaming. "
                                              "In OBS, enable Tools > WebSocket Server Settings and copy its port and password here." });
                    obsStatusBox = st;
                    obsEnabledToggle.setBounds (topRow);

                    obsHostLabelArea = epRow.removeFromLeft (36);
                    epRow.removeFromLeft (6);
                    obsHostBox.setBounds (epRow.removeFromLeft (150));
                    epRow.removeFromLeft (10);
                    obsPortLabelArea = epRow.removeFromLeft (34);
                    epRow.removeFromLeft (6);
                    obsPortBox.setBounds (epRow.removeFromLeft (64));
                    epRow.removeFromLeft (10);
                    obsPassLabelArea = epRow.removeFromLeft (64);
                    epRow.removeFromLeft (6);
                    obsPassBox.setBounds (epRow);

                    obsAutoDmcaToggle.setBounds (dRow);
                    obsSyncScenesToggle.setBounds (sRow);
                }
                c.finish();
            }
            {
                CardBuilder c (*this, applyBounds, y, "Windows Media Keys & SMTC Overlay", innerX, innerW);
                auto about = c.take (34, 8);
                auto r1 = c.take (26);
                if (applyBounds)
                {
                    notes.push_back ({ about, "Your keyboard's Play/Pause, Next, Previous and Stop keys control the OpenMix Media Player, "
                                              "and Windows shows the current track in its media overlay (volume pop-up and lock screen)." });
                    mediaKeysToggle.setBounds (r1);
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
                auto info = c.take (116, 10);
                auto rBtn1 = c.take (kRowH, 6);
                auto rBtn2 = c.take (kRowH, 6);
                auto rBtn3 = c.take (kRowH);
                if (applyBounds)
                {
                    aboutSummaryBox = info;
                    authorGithubButton.setBounds (rBtn1);
                    githubButton.setBounds (rBtn2);
                    releasesButton.setBounds (rBtn3);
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
        search.setBounds (nav.removeFromTop (40).reduced (0, 6));
        nav.removeFromBottom (36);
        resultView.setBounds (nav);
        layoutResults();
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
