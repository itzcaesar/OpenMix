#include "app/MainComponent.h"
#include "ui/DeskEvents.h"
#include <juce_opengl/juce_opengl.h>
#include "ui/RoutingPanel.h"
#include "ui/AudioHealthPanel.h"
#include "ui/BuiltInControlsPanel.h"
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

//==============================================================================
// Fader groups (DCA): one master fader and mute per link group. It moves the group's level on top of
// each member's own fader, so the members keep their balance and their faders stay where they are.
namespace
{
    class FaderGroupsPanel : public juce::Component, private juce::Timer
    {
    public:
        std::function<int()> getSpill;          // the group spilled on the desk, 0 = none
        std::function<void (int)> setSpill;

        explicit FaderGroupsPanel (MixerEngine& e) : engine (e)
        {
            makeLamp (stripModeBtn, "key");
            makeLamp (busModeBtn,   "key");
            stripModeBtn.setButtonText ("Strip Groups");
            busModeBtn.setButtonText   ("Bus Groups");
            stripModeBtn.onClick = [this] { busMode = false; timerCallback(); resized(); repaint(); };
            busModeBtn.onClick   = [this] { busMode = true;  timerCallback(); resized(); repaint(); };
            addAndMakeVisible (stripModeBtn);
            addAndMakeVisible (busModeBtn);

            for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
            {
                auto& c = cols[(size_t) g - 1];
                c.fader.setRange (-60.0, 12.0, 0.1);
                c.fader.setSkewFactorFromMidPoint (-12.0);
                c.fader.setDoubleClickReturnValue (true, 0.0);
                c.fader.setTextBoxStyle (juce::Slider::TextBoxAbove, false, 56, 20);
                c.fader.setTextValueSuffix (" dB");
                c.fader.setTitle ("Group " + juce::String (g) + " fader");
                c.fader.setValue (engine.groupFaderDb[(size_t) g].load(), juce::dontSendNotification);
                c.fader.onValueChange = [this, g, &c]
                {
                    (busMode ? engine.busGroupFaderDb[(size_t) g] : engine.groupFaderDb[(size_t) g])
                        .store ((float) c.fader.getValue());
                };
                addAndMakeVisible (c.fader);

                makeLamp (c.mute, "mutekey");
                c.mute.setClickingTogglesState (true);
                c.mute.setTitle ("Mute group " + juce::String (g));
                c.mute.setToggleState (engine.groupMute[(size_t) g].load(), juce::dontSendNotification);
                c.mute.onClick = [this, g, &c]
                {
                    (busMode ? engine.busGroupMute[(size_t) g] : engine.groupMute[(size_t) g])
                        .store (c.mute.getToggleState());
                };
                addAndMakeVisible (c.mute);

                makeLamp (c.spill, "key");
                c.spill.setClickingTogglesState (false);
                c.spill.setTitle ("Spill group " + juce::String (g));
                c.spill.setTooltip ("Show only this group's strips on the desk. Click again to show every strip.");
                c.spill.onClick = [this, g]
                {
                    if (! busMode && getSpill && setSpill)
                        setSpill (getSpill() == g ? 0 : g);
                    timerCallback();
                };
                addAndMakeVisible (c.spill);
            }
            timerCallback();
            startTimerHz (4);
        }

        static int preferredWidth()  { return ChannelStrip::numLinkGroups * 96 + 24; }
        static int preferredHeight() { return 440; }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.window);
            g.setFont (Theme::ui (10.0f));
            g.setColour (t.textDim);
            g.drawFittedText (busMode
                                  ? "Put buses in a group from their menu (Link group). A bus group fader moves all its "
                                    "buses together, on top of their own faders."
                                  : "Put strips in a group from their menu (Link group). A group fader moves all its "
                                    "strips together, on top of their own faders.",
                              hint, juce::Justification::centredLeft, 2);
            for (int i = 0; i < ChannelStrip::numLinkGroups; ++i)
            {
                const auto& c = cols[(size_t) i];
                Theme::drawLegend (g, (busMode ? "Bus Group " : "Group ") + juce::String (i + 1), c.legend);
                g.setFont (Theme::ui (10.0f));
                g.setColour (c.members.isEmpty() ? t.textFaint : t.textDim);
                g.drawFittedText (c.members.isEmpty() ? juce::String (busMode ? "No buses" : "No strips") : c.members,
                                  c.namesArea, juce::Justification::centredTop, 3);
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            auto tabs = r.removeFromTop (24);
            stripModeBtn.setBounds (tabs.removeFromLeft (tabs.getWidth() / 2).reduced (0, 0));
            busModeBtn.setBounds   (tabs.withTrimmedLeft (4));
            r.removeFromTop (6);
            hint = r.removeFromTop (30);
            r.removeFromTop (6);
            const int w = r.getWidth() / ChannelStrip::numLinkGroups;
            for (auto& c : cols)
            {
                auto col = r.removeFromLeft (w).reduced (6, 0);
                c.legend = col.removeFromTop (22);
                c.namesArea = col.removeFromTop (40);
                c.mute.setBounds (col.removeFromBottom (24));
                if (! busMode)
                {
                    col.removeFromBottom (4);
                    c.spill.setVisible (true);
                    c.spill.setBounds (col.removeFromBottom (24));
                }
                else
                {
                    c.spill.setVisible (false);
                }
                col.removeFromBottom (6);
                c.fader.setBounds (col);
            }
        }

    private:
        void timerCallback() override
        {
            stripModeBtn.setToggleState (! busMode, juce::dontSendNotification);
            busModeBtn.setToggleState   (busMode,   juce::dontSendNotification);
            bool changed = false;
            for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
            {
                auto& c = cols[(size_t) g - 1];
                juce::StringArray names;
                if (busMode)
                {
                    for (int b : engine.getBusDisplayOrder())
                        if (engine.getBus (b).active.load() && engine.getBus (b).linkGroup.load() == g)
                            names.add (engine.getBusName (b));
                }
                else
                {
                    for (int s : engine.getStripDisplayOrder())
                        if (engine.getStrip (s).active.load() && engine.getStrip (s).linkGroup.load() == g)
                            names.add (engine.getStripName (s));
                }
                const auto text = names.joinIntoString (", ");
                changed |= text != c.members;
                c.members = text;
                const float faderVal = (busMode ? engine.busGroupFaderDb[(size_t) g] : engine.groupFaderDb[(size_t) g]).load();
                const bool muteVal   = (busMode ? engine.busGroupMute[(size_t) g]    : engine.groupMute[(size_t) g]).load();
                if (! c.fader.isMouseButtonDown())
                    c.fader.setValue (faderVal, juce::dontSendNotification);
                c.mute.setToggleState (muteVal, juce::dontSendNotification);
                c.spill.setToggleState (! busMode && getSpill && getSpill() == g, juce::dontSendNotification);
            }
            if (changed)
                repaint();
        }

        struct Column
        {
            DbSlider fader { juce::Slider::LinearVertical, juce::Slider::TextBoxAbove };
            StripKey mute { "M" }, spill { "Spill" };
            juce::Rectangle<int> legend, namesArea;
            juce::String members;
        };
        MixerEngine& engine;
        StripKey stripModeBtn, busModeBtn;
        bool busMode = false;
        std::array<Column, ChannelStrip::numLinkGroups> cols;
        juce::Rectangle<int> hint;
    };
}

void MainComponent::showFaderGroups()
{
    if (auto* existing = faderGroupsPanelRef.getComponent())
    {
        if (auto* dlg = existing->findParentComponentOfClass<juce::DialogWindow>())
            dlg->toFront (true);
        return;
    }
    auto* panel = new FaderGroupsPanel (engine);
    faderGroupsPanelRef = panel;
    panel->getSpill = [this] { return console->spillGroup; };
    panel->setSpill = [this] (int g) { setSpillGroup (g); };
    panel->setSize (FaderGroupsPanel::preferredWidth(), FaderGroupsPanel::preferredHeight());

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Fader groups";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::runPreflight()
{
    showAudioHealth();
    if (auto* panel = dynamic_cast<AudioHealthPanel*> (healthWindow->getContentComponent()))
        panel->runPreflight();
}

void MainComponent::showAudioHealth()
{
    if (healthWindow == nullptr)
    {
        juce::DialogWindow::LaunchOptions o;
        auto* panel = new AudioHealthPanel (engine, [this] { showAudioSettings(); });
        o.content.setOwned (panel);
        o.dialogTitle = "Audio health";
        o.dialogBackgroundColour = Theme::p().window;
        o.componentToCentreAround = this;
        o.resizable = true;
        o.useNativeTitleBar = false;
        o.escapeKeyTriggersCloseButton = true;
        // Keep the mixer usable while watching the effects of a change.
        healthWindow.reset (o.create());
        healthWindow->setResizeLimits (650, 540, 1800, 1200);
        const auto& prefs = AppSettings::get();
        healthWindow->restoreWindowStateFromString (prefs.floatingValue ("health_bounds"));
        if (prefs.floatingValue ("health_open") == "1")
        {
            const auto mode = prefs.floatingValue ("health_paths");
            if (mode == "2") panel->showEvents (true);
            else panel->showSignalPaths (mode == "1");
            panel->restoreScroll (prefs.floatingValue ("health_y").getIntValue());
        }
    }
    healthWindow->setVisible (true);
    healthWindow->toFront (true);
}

void MainComponent::showRouting()
{
    if (auto* existing = routingPanelRef.getComponent())
    {
        if (auto* dlg = existing->findParentComponentOfClass<juce::DialogWindow>())
            dlg->toFront (true);
        return;
    }

    auto* panel = new RoutingPanel (engine);
    routingPanelRef = panel;
    const auto inside = getScreenBounds().reduced (24, 40);
    panel->setSize (juce::jmin (juce::jmax (420, panel->preferredWidth()), inside.getWidth()),
                    juce::jmin (panel->preferredHeight(), inside.getHeight() - 30));

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (panel);
    o.dialogTitle = "Routing matrix";
    o.dialogBackgroundColour = Theme::p().window;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = true;
    o.componentToCentreAround = this;
    o.launchAsync();
}

void MainComponent::showMixerMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Channels & Buses");
    menu.addItem ("Add strip", engine.getNumActiveUserStrips() < kNumUserStrips, false, [this] { console->addStrip(); });
    menu.addItem ("Virtual Cable strip", true, engine.getStrip (kVirtualCableStrip).active.load(), [this]
    {
        engine.setVirtualCableStripActive (! engine.getStrip (kVirtualCableStrip).active.load());
        console->relayout();
        Session::save (engine);
    });
    menu.addItem ("Add bus...", engine.getNumActiveBuses() < kNumBuses, false, [this] { console->addBus(); });
    menu.addSeparator();

    menu.addSectionHeader ("Routing & Groups");
    menu.addItem ("Routing matrix...", [this] { showRouting(); });
    menu.addItem ("Fader groups...", [this] { showFaderGroups(); });
    {
        juce::PopupMenu spill;
        spill.addItem ("Every strip", true, console->spillGroup == 0, [this] { setSpillGroup (0); });
        spill.addSeparator();
        for (int g = 1; g <= ChannelStrip::numLinkGroups; ++g)
            spill.addItem ("Group " + juce::String (g) + " only", true, console->spillGroup == g, [this, g] { setSpillGroup (g); });
        menu.addSubMenu ("Spill a fader group", spill);
    }
    menu.addItem ("Solo before the fader (PFL)", true, engine.soloPreFader.load(), [this]
    {
        engine.soloPreFader.store (! engine.soloPreFader.load());
        showNote (engine.soloPreFader.load() ? "Solo: pre-fader listen (PFL)" : "Solo: after-fader listen (AFL)");
        Session::save (engine);
    });
    menu.addSeparator();

    history.offer (captureMixText());   // so a change made just now can be undone from the menu
    menu.addItem ("Undo (Ctrl+Z)", history.canUndo(), false, [this] { undoMix (false); });
    menu.addItem ("Redo (Ctrl+Y)", history.canRedo(), false, [this] { undoMix (true); });
    menu.addSeparator();

    menu.addSectionHeader ("Scenes & Controls");
    menu.addItem ("Save mix as a new scene...", [this] { saveScene (-1); });
    menu.addItem ("Scenes...", [this] { showSceneMenu(); });
    menu.addItem ("Hotkeys...", [this] { showHotkeys(); });
    menu.addSeparator();

    menu.addItem ("Export Rig Bundle (.openmix)...", [this] { exportRigBundle(); });
    menu.addItem ("Import Rig Bundle (.openmix)...", [this] { importRigBundle(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (mixerMenuButton));
}

void MainComponent::showViewMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Panels & Media");
    menu.addItem ("Command palette... (Ctrl+K)", [this] { showCommandPalette(); });
    menu.addSeparator();
    menu.addItem ("Sidebar (Ctrl+B)", true, sidebarView.isVisible(), [this] { setSidebarShown (! sidebarView.isVisible()); });
    menu.addItem ("Soundboard (in the sidebar)", true, sidebar.isShown ("soundboard") && sidebarView.isVisible(), [this]
    {
        setSoundboardShown (! (sidebar.isShown ("soundboard") && sidebarView.isVisible()));
    });
    menu.addItem ("Soundboard browser...", [this] { showSoundboardBrowser (-1, 0); });
    menu.addItem ("Media player (in the sidebar)", true, sidebarView.isVisible() && sidebarView.activeTab() == 1, [this]
    {
        if (! sidebarView.isVisible())
            setSidebarShown (true);
        sidebarView.setActiveTab (sidebarView.activeTab() == 1 ? 0 : 1);
    });
    menu.addItem ("Media cinema window...", [this] { if (mediaPanel != nullptr) mediaPanel->openCinemaWindow(); });
    menu.addSeparator();

    menu.addSectionHeader ("Appearance & Meters");
    menu.addItem ("Dark theme", true, Theme::isDark(), [this] { toggleTheme(); });
    menu.addItem ("Fold the desk (Ctrl+Shift+F)", true, Theme::isDeskFolded(), [this] { setDeskFolded (! Theme::isDeskFolded()); });
    menu.addSeparator();
    menu.addItem ("Mini window (mutes and meters, on top)", true, miniWindow != nullptr,
                  [this] { setFloatingShown (FloatingMetersView::Kind::Mini, miniWindow == nullptr); });
    menu.addItem ("Big meters window", true, metersWindow != nullptr,
                  [this] { setFloatingShown (FloatingMetersView::Kind::BigMeters, metersWindow == nullptr); });
    menu.addSeparator();

    menu.addSectionHeader ("Layout & Help");
    menu.addItem ("Built-in controls...", [this]
    {
        ProcessorVisibility::Group strips, buses;
        for (const auto& s : console->strips) strips.include (s->getCollapsedMask());
        for (const auto& b : console->buses)  buses.include (b->getCollapsedMask());
        auto panel = std::make_unique<BuiltInControlsPanel> (strips, buses);
        panel->onChange = [desk = juce::Component::SafePointer<ConsoleContent> (console.get())] (bool bus, int bits, bool hide)
        {
            if (desk == nullptr) return;
            // Include unused slots so a channel added later gets the same controls.
            const auto apply = [bits, hide] (auto& views)
            {
                for (auto& v : views)
                    v->setCollapsedMask (ProcessorVisibility::setHidden (v->getCollapsedMask(), bits, hide), false);
            };
            if (bus) apply (desk->buses);
            else     apply (desk->strips);
            desk->relayout();
        };
        auto* top = getTopLevelComponent();
        juce::CallOutBox::launchAsynchronously (std::move (panel),
            top->getLocalArea (&viewMenuButton, viewMenuButton.getLocalBounds()), top);
    });
    {
        juce::PopupMenu secs;
        secs.addItem ("Expand all sections", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() & ~0x0f, false);   // keeps hidden parts
            for (auto& b : console->buses)  b->setCollapsedMask (b->getCollapsedMask() & ~0x1f, false);
            console->relayout();
        });
        secs.addSeparator();
        secs.addItem ("Collapse all Processing", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() | StripView::SecProcessing, false);
            for (auto& b : console->buses)  b->setCollapsedMask (b->getCollapsedMask() | BusView::SecProcessing, false);
            console->relayout();
        });
        secs.addItem ("Collapse all Inserts", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() | StripView::SecInserts, false);
            for (auto& b : console->buses)  b->setCollapsedMask (b->getCollapsedMask() | BusView::SecInserts, false);
            console->relayout();
        });
        secs.addItem ("Collapse all Strip Sends", [this]
        {
            for (auto& s : console->strips) s->setCollapsedMask (s->getCollapsedMask() | StripView::SecSends, false);
            console->relayout();
        });
        secs.addItem ("Collapse all Bus Analysers & Loudness", [this]
        {
            for (auto& b : console->buses)
                b->setCollapsedMask (b->getCollapsedMask() | BusView::SecAnalyser | BusView::SecLoudness, false);
            console->relayout();
        });
        menu.addSubMenu ("Console sections", secs);
    }
    {
        // Desk layouts: order, colours, icons, folded strips and collapsed sections; not the mix.
        juce::PopupMenu layouts, remove;
        const auto files = Session::getLayoutFolder().findChildFiles (juce::File::findFiles, false, "*.xml");
        auto sorted = files;
        std::sort (sorted.begin(), sorted.end(), [] (const juce::File& a, const juce::File& b)
                   { return a.getFileNameWithoutExtension().compareIgnoreCase (b.getFileNameWithoutExtension()) < 0; });
        for (const auto& f : sorted)
        {
            layouts.addItem (f.getFileNameWithoutExtension(), [this, f] { loadLayout (f); });
            remove.addItem (f.getFileNameWithoutExtension(), [this, f]
            {
                f.moveToTrash();
                showNote ("Layout \"" + f.getFileNameWithoutExtension() + "\" moved to the Recycle Bin");
            });
        }
        if (sorted.isEmpty())
            layouts.addItem ("No saved layouts", false, false, [] {});
        layouts.addSeparator();
        layouts.addItem ("Save layout...", [this] { saveLayout(); });
        layouts.addSubMenu ("Delete layout", remove, ! sorted.isEmpty());
        menu.addSubMenu ("Desk layouts", layouts);
    }
    menu.addSeparator();
    menu.addItem ("Shortcuts and gestures (?)", [this] { showShortcuts(); });
    menu.addItem ("Show the tips again", [this] { showFirstRunHints(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (viewMenuButton));
}

void MainComponent::saveLayout()
{
    auto* w = new juce::AlertWindow ("Save desk layout",
                                     "Saves the order of strips and buses, their colours and icons, folded strips "
                                     "and collapsed sections. Levels, routing and plugins are not part of a layout.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", "", "Layout name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        const auto name = juce::File::createLegalFileName (w->getTextEditorContents ("name").trim());
        if (safe == nullptr || result != 1 || name.isEmpty())
            return;
        auto& self = *safe;
        juce::Array<int> stripMasks, busMasks;
        for (auto& s : self.console->strips) stripMasks.add (s->getCollapsedMask());
        for (auto& b : self.console->buses)  busMasks.add (b->getCollapsedMask());
        const auto file = Session::getLayoutFolder().getChildFile (name + ".xml");
        const auto write = [safe, file, stripMasks, busMasks]
        {
            if (safe == nullptr)
                return;
            file.getParentDirectory().createDirectory();
            const bool ok = Session::captureLayout (safe->engine, stripMasks, busMasks)->writeTo (file);
            safe->showNote (ok ? "Layout \"" + file.getFileNameWithoutExtension() + "\" saved"
                               : juce::String ("Could not save the layout"));
        };
        if (! file.existsAsFile())
            return write();
        juce::AlertWindow::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon)
                                          .withTitle ("Replace layout?")
                                          .withMessage ("A layout named \"" + name + "\" exists. Replace it?")
                                          .withButton ("Replace", 1).withButton ("Cancel", 0).withAssociatedComponent (&self),
                                      [write] (int r) { if (r == 1) write(); });
    }), true);
}

void MainComponent::loadLayout (const juce::File& file)
{
    const auto xml = juce::parseXML (file);
    juce::Array<int> stripMasks, busMasks;
    for (auto& s : console->strips) stripMasks.add (s->getCollapsedMask());
    for (auto& b : console->buses)  busMasks.add (b->getCollapsedMask());
    if (xml == nullptr || ! Session::applyLayout (*xml, engine, stripMasks, busMasks))
    {
        showNote ("\"" + file.getFileNameWithoutExtension() + "\" is not a desk layout");
        return;
    }
    for (int s = 0; s < kNumStrips; ++s) console->strips[(size_t) s]->setCollapsedMask (stripMasks[s], false);
    for (int b = 0; b < kNumBuses; ++b)  console->buses[(size_t) b]->setCollapsedMask (busMasks[b], false);
    if (xml->hasAttribute ("folded"))
        setDeskFolded (xml->getBoolAttribute ("folded"));
    console->relayout();   // also refreshes name plates (colour, icon)
    Session::save (engine);
    showNote ("Layout \"" + file.getFileNameWithoutExtension() + "\" loaded");
}

void MainComponent::showSetupMenu()
{
    auto& settings = AppSettings::get();
    juce::PopupMenu menu;
    menu.addSectionHeader ("Audio Engine");
    menu.addItem ("Setup wizard...", [this] { showSetupWizard(); });
    menu.addItem ("Audio device...", [this] { showAudioSettings(); });
    menu.addItem ("Preflight check...", [this] { runPreflight(); });
    menu.addItem ("Audio health...", [this] { showAudioHealth(); });
    menu.addItem ("Restart audio engine\tCtrl+R", [this] { restartAudioEngine (true); });
    menu.addItem ("GPU rendering (smoother animation)", true, gl != nullptr, [this] { setGpuRendering (gl == nullptr); });
    juce::PopupMenu autoRestart;
    const char* const modes[] { "Off", "When the main device stops", "When any device changes" };
    for (int m = 0; m < 3; ++m)
        autoRestart.addItem (modes[m], true, settings.autoRestart() == m, [m] { AppSettings::get().setAutoRestart (m); });
    menu.addSubMenu ("Auto restart audio engine", autoRestart);
    menu.addSeparator();

    menu.addSectionHeader ("Session & Backups");
    menu.addItem ("Load settings...", [this] { loadSettings(); });
    {
        juce::PopupMenu working;
        for (const auto& file : Session::getHistory (Session::getWorkingFolder()))
        {
            const auto label = Session::historyTime (file).formatted ("%d %b %Y  %H:%M:%S");
            working.addItem (label, [this, file, label] { loadSessionFile (file, "the working session from " + label); });
        }
        if (working.getNumItems() == 0)
            working.addItem ("Saved on exit when audio is running", false, false, [] {});
        menu.addSubMenu ("Restore working session", working);
    }
    {
        // Session history: autosaved copies, newest first.
        juce::PopupMenu historyMenu;
        const auto now = juce::Time::getCurrentTime();
        for (const auto& f : Session::getHistory (Session::getHistoryFolder()))
        {
            const auto when = Session::historyTime (f);
            const int mins = (int) (now - when).inMinutes();
            const juce::String ago = mins < 1 ? "just now" : mins < 60 ? juce::String (mins) + " min ago"
                                   : mins < 48 * 60 ? juce::String (mins / 60) + " h ago" : juce::String (mins / (24 * 60)) + " days ago";
            const auto label = when.formatted (when.toISO8601 (true).substring (0, 10) == now.toISO8601 (true).substring (0, 10)
                                                   ? "Today %H:%M" : "%d %b %H:%M") + "  (" + ago + ")";
            historyMenu.addItem (label, [this, f, label] { loadSessionFile (f, "the session from " + label); });
        }
        if (historyMenu.getNumItems() == 0)
            historyMenu.addItem ("No saved copies yet (one every 5 minutes while you change things)", false, false, [] {});
        historyMenu.addSeparator();
        historyMenu.addItem ("Open the history folder", [] { Session::getHistoryFolder().createDirectory(); Session::getHistoryFolder().startAsProcess(); });
        menu.addSubMenu ("Session history", historyMenu);
    }
    menu.addItem ("Save settings...", [this] { saveSettings(); });
    juce::PopupMenu onStartup;
    const auto startup = settings.startupSessionFile();
    onStartup.addItem ("Off (start with the last session)", true, startup == juce::File(), []
    {
        AppSettings::get().setStartupSessionFile ({});
    });
    if (startup != juce::File())
        onStartup.addItem (startup.getFileName(), false, true, nullptr);
    onStartup.addItem ("Choose file...", [this] { chooseStartupSettings(); });
    menu.addSubMenu ("Load settings on startup", onStartup);
    menu.addItem ("Reset settings...", [this] { resetSettings(); });
    menu.addSeparator();

    menu.addSectionHeader ("Preferences & Integrations");
    menu.addItem ("Settings...", [this] { showSettings(); });
    menu.addItem ("OBS WebSocket & Remote...", [this] { showSettings (SettingsPanel::Tab::Remote); });
    menu.addItem ("Plugin scan folders...", [this] { showSettings (SettingsPanel::Tab::Plugins); });
    menu.addItem ("Hotkeys...", [this] { showHotkeys(); });
    menu.addSeparator();

    menu.addSectionHeader ("Recording");
    menu.addItem ("Recording options...", [this] { showRecordMenu(); });
    menu.addItem ("Open recordings folder", []
    {
        auto dir = Recorder::getRecordingsFolder();
        dir.createDirectory();
        dir.startAsProcess();
    });
    menu.addSeparator();

    menu.addSectionHeader ("Window & Tray");
    menu.addItem ("Close to system tray", true, settings.closeToTray(), [] { AppSettings::get().setCloseToTray (! AppSettings::get().closeToTray()); });
    menu.addItem ("Run on Windows startup", true, settings.startWithWindows(), [] { AppSettings::get().setStartWithWindows (! AppSettings::get().startWithWindows()); });
    menu.addItem ("Show window on startup", true, ! settings.startMinimized(), [] { AppSettings::get().setStartMinimized (! AppSettings::get().startMinimized()); });
    menu.addItem ("Always on top", true, settings.alwaysOnTop(), [this]
    {
        AppSettings::get().setAlwaysOnTop (! AppSettings::get().alwaysOnTop());
        if (auto* w = window())
            w->setAlwaysOnTop (AppSettings::get().alwaysOnTop());
    });
    menu.addItem ("Lock controls", true, settings.lockControls(), [this]
    {
        AppSettings::get().setLockControls (! AppSettings::get().lockControls());
        applyLock();
        showNote (AppSettings::get().lockControls() ? "Controls locked (Setup > Lock controls to unlock)" : "Controls unlocked");
    });
    menu.addSeparator();
    menu.addItem ("About OpenMix...", [this] { showSettings (SettingsPanel::Tab::About); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (setupMenuButton));
}
