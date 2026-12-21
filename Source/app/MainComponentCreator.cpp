#include "app/MainComponent.h"
#include "ui/DeskEvents.h"
#include <juce_opengl/juce_opengl.h>
#include "ui/RoutingPanel.h"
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
#include "ui/SetupWizard.h"
#include "engine/AppCapture.h"
#include <cstring>
#include <thread>
#include "app/MainComponentHelpers.h"

//==============================================================================
// Creator tools

void MainComponent::setFloatingShown (FloatingMetersView::Kind kind, bool show)
{
    auto& slot = kind == FloatingMetersView::Kind::Mini ? miniWindow : metersWindow;
    if (! show)
    {
        if (slot != nullptr)
            slot->closeButtonPressed();
        return;
    }
    if (slot != nullptr)
    {
        slot->toFront (true);
        return;
    }
    slot = std::make_unique<FloatingMetersWindow> (kind, engine, [this] (int b) -> std::shared_ptr<BusAnalysis>
    {
        return juce::isPositiveAndBelow (b, kNumBuses) ? console->buses[(size_t) b]->getAnalysis() : nullptr;
    });
    juce::Component::SafePointer<MainComponent> safe (this);
    slot->onClosed = [safe, kind]
    {
        // Deleted after the close click has finished with the window.
        juce::MessageManager::callAsync ([safe, kind]
        {
            if (safe != nullptr)
                (kind == FloatingMetersView::Kind::Mini ? safe->miniWindow : safe->metersWindow).reset();
        });
    };
}

void MainComponent::setSpillGroup (int group)
{
    console->spillGroup = juce::jlimit (0, ChannelStrip::numLinkGroups, group);
    console->relayout();
    showNote (group > 0 ? "Showing group " + juce::String (group) + " only. Mixer > Spill a fader group > Every strip shows the rest."
                        : juce::String ("Showing every strip"));
}

void MainComponent::setDeskFolded (bool folded)
{
    Theme::setDeskFolded (folded);
    AppSettings::get().setDeskFolded (folded);
    foldButton.setToggleState (folded, juce::dontSendNotification);
    for (auto& s : console->strips) { s->resized(); s->repaint(); }
    for (auto& b : console->buses)  { b->resized(); b->repaint(); }
    resized();
    console->relayout();   // after the window layout, so the columns slide to their new widths
}

void MainComponent::showSetupWizard()
{
    if (setupWizardWindow != nullptr)
    {
        setupWizardWindow->toFront (true);
        return;
    }
    juce::Component::SafePointer<MainComponent> safe (this);
    auto wizard = std::make_unique<SetupWizard> (engine, [safe]
    {
        if (safe == nullptr)
            return;
        if (safe->setupWizardWindow != nullptr)
            delete safe->setupWizardWindow.getComponent();
        if (safe->console != nullptr)
        {
            for (auto& s : safe->console->strips) s->refreshFromStrip();
            for (auto& b : safe->console->buses)  b->refreshFromBus();
        }
        safe->updateStatus();
    });
    juce::DialogWindow::LaunchOptions o;
    o.dialogTitle = "OpenMix Setup Wizard";
    o.dialogBackgroundColour = Theme::p().window;
    o.content.setOwned (wizard.release());
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = false;
    o.resizable = false;
    setupWizardWindow = o.launchAsync();
}

void MainComponent::showShortcuts()
{
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Shortcuts and gestures",
                          juce::String ("Keys\n"
                          "  Ctrl+Z / Ctrl+Y: Undo / redo the mix\n"
                          "  Ctrl+R: Restart the audio engine\n"
                          "  Ctrl+Shift+R: Start / stop recording\n"
                          "  Ctrl+Shift+M: Add recording marker\n"
                          "  Ctrl+Shift+S: Save a replay\n"
                          "  Ctrl+Shift+F: Fold the desk\n"
                          "  Ctrl+K: Command Palette (quick jump)\n"
                          "  Ctrl+B: Show or hide the sidebar\n"
                          "  1-9, 0: Soundboard pads (when shown)\n"
                          "  ?: This list\n\n"
                          "On a fader or knob\n"
                          "  Double-click or Home: Back to 0 dB (faders stick at 0 dB as you pass it)\n"
                          "  Right-click: Type an exact value\n"
                          "  Arrows / Page Up/Down: 1 dB / 6 dB steps (Shift for 0.1 dB)\n\n"
                          "On the desk\n"
                          "  Drag a name plate: Move a strip or bus\n"
                          "  Drop a strip on a bus: Send it there (or stop sending)\n"
                          "  Hover a name plate: See where it goes / what feeds it\n"
                          "  Double-click a plate: Rename\n"
                          "  Click a section header: Collapse it (Alt+click: every strip)\n"
                          "  Right-click a header: Collapse or hide it here or everywhere\n"
                          "  Drag across M / S keys: Switch many strips at once"), "Close", this);
}

void MainComponent::showFirstRunHints (int step)
{
    // A few tips, one after another, the first time OpenMix opens (View > Show the tips again).
    StripView* first = nullptr;
    for (int s : engine.getStripDisplayOrder())
        if (s < kNumUserStrips && console->strips[(size_t) s]->isShowing())
        {
            first = console->strips[(size_t) s].get();
            break;
        }
    juce::Rectangle<int> target;
    juce::String text;
    if (step == 0 && first != nullptr)
    {
        target = getLocalArea (first, first->getLocalBounds().removeFromTop (54));
        text = "Select your audio device in Setup, choose your microphone here and speak. Look for movement on the input meter.";
    }
    else if (step <= 1 && console->buses[0]->isShowing())
    {
        step = 1;
        auto* monitor = console->buses[0].get();
        target = getLocalArea (monitor, monitor->getLocalBounds().removeFromTop (54));
        text = "Choose your headphones on A1. Turn on the mic's A1 send and raise its fader slowly.";
    }
    else if (step <= 2 && console->buses[3]->isShowing())
    {
        step = 2;
        auto* stream = console->buses[3].get();
        target = getLocalArea (stream, stream->getLocalBounds().removeFromTop (54));
        text = "B1 is your stream mix. Send the mic to B1 and listen to a test recording in your streaming app before going live.";
    }
    else if (step <= 3 && first != nullptr)
    {
        step = 3;
        target = getLocalArea (first, first->getLocalBounds().removeFromBottom (30));
        text = "Drag a name plate to move a strip, or drop it on a bus to send it there. Hover it to see where it goes.";
    }
    else if (step <= 4 && first != nullptr && ! Theme::isDeskFolded())
    {
        step = 4;
        target = getLocalArea (first, first->getLocalBounds().withHeight (first->getHeight() / 3).withTrimmedTop (first->getHeight() / 6));
        text = "Click a section header to collapse it. Right-click it to hide it, here or on every strip.";
    }
    else if (step <= 5)
    {
        step = 5;
        target = getLocalArea (&foldButton, foldButton.getLocalBounds());
        text = "Fold squeezes the desk down to faders and meters. Press ? any time for every shortcut.";
    }
    else
    {
        AppSettings::get().setFloatingValue ("hintsShown", "1");
        return;
    }

    juce::AttributedString s;
    s.append (text, Theme::ui (13.0f), Theme::p().text);
    s.setWordWrap (juce::AttributedString::byWord);
    hint.setColour (juce::BubbleComponent::backgroundColourId, Theme::p().panel);
    hint.setColour (juce::BubbleComponent::outlineColourId, Theme::p().accent);
    hint.toFront (false);
    hint.showAt (target, s, 7000, true, false);
    juce::Timer::callAfterDelay (7300, [safe = juce::Component::SafePointer<MainComponent> (this), step]
    {
        if (safe != nullptr)
            safe->showFirstRunHints (step + 1);
    });
}

void MainComponent::showNote (const juce::String& text)
{
    note = text;
    noteUntilMs = juce::Time::getMillisecondCounter() + 8000;
    updateStatus();
}

void MainComponent::updateRecordButton()
{
    auto& rec = engine.getRecorder();
    const bool on = rec.isRecording();
    recordButton.setToggleState (on, juce::dontSendNotification);

    if (on)
    {
        const int secs = (int) rec.getElapsedSeconds();
        recordButton.setButtonText ("Rec " + juce::String (secs / 60).paddedLeft ('0', 2) + ":" + juce::String (secs % 60).paddedLeft ('0', 2));
        recordButton.setTitle ("Stop recording");
        recordButton.setTooltip (lastRecordingLoss.isNotEmpty() ? lastRecordingLoss
                                                               : juce::String ("Recording. Click (or Ctrl+Shift+R) to stop."));
    }
    else
    {
        static const char* what[] { "every bus", "every strip", "buses and strips" };
        static const char* fmts[] { "WAV", "FLAC", "MP3" };
        const int fmtIdx = juce::jlimit (0, 2, AppSettings::get().recordFormat());
        recordButton.setButtonText ("Record");
        recordButton.setTitle ("Start recording");
        recordButton.setTooltip (juce::String ("Record ") + what[juce::jlimit (0, 2, AppSettings::get().recordWhat())]
                                 + (AppSettings::get().recordMixdown() ? " + combined Mix" : "")
                                 + " to " + fmts[fmtIdx] + " files (Ctrl+Shift+R). Right-click or the dots for options.");
    }

    auto& replay = engine.getReplay();
    replayButton.setEnabled (replay.isEnabled());
    replayButton.setButtonText (replay.isEnabled() ? "Replay " + juce::String ((int) replay.getSeconds()) + " s" : "Replay off");
    replayButton.setTitle (replay.isEnabled() ? "Save the last " + juce::String ((int) replay.getSeconds()) + " seconds" : "Replay buffer is off");
    replayButton.setTooltip (replay.isEnabled()
        ? "Save the last " + juce::String ((int) replay.getSeconds()) + " seconds of "
              + (replay.isMultiTrack() ? juce::String ("Mix, strips and buses") : engine.getBusName (replay.sourceBus.load()))
              + " (Ctrl+Shift+S)."
        : juce::String ("Turn on the replay buffer in the recording options (the dots next to Record)."));
}

bool MainComponent::addRecordingMarker (const juce::String& label, RemoteServer::ReplayResult done)
{
    auto& recorder = engine.getRecorder();
    juce::String error;
    const bool ok = recorder.addMarker (label, error);
    showNote (ok ? "Saved recording marker " + juce::String (recorder.markerCount()) : error);
    if (done) done (ok, error);
    return ok;
}

void MainComponent::toggleRecording()
{
    auto& rec = engine.getRecorder();
    if (rec.isRecording())
    {
        rec.stop();
        const auto loss = rec.lostAudioReport();
        const auto folder = rec.getLastFolder().getFullPathName();
        if (loss.isEmpty())
            showNote ("Recording saved to " + folder);
        else
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                    "Recording contains gaps", loss + "\n" + folder);
        juce::Logger::writeToLog ((loss.isEmpty() ? juce::String ("Recording saved") : loss) + " in " + folder);
    }
    else
    {
        startRecording();
    }
    updateRecordButton();
}

void MainComponent::startRecording()
{
    lastRecordingLoss.clear();
    const int what = AppSettings::get().recordWhat();
    std::vector<Recorder::Target> targets;

    if (what == 0 || what == 2)
        for (int b : engine.getBusDisplayOrder())
            if (engine.getBus (b).active.load())
            {
                const auto custom = engine.getBus (b).customName;
                const auto label = juce::String ("Bus ") + kBusNames[b] + (custom.isNotEmpty() ? " " + custom : juce::String());
                targets.push_back ({ label, true, b });
            }

    if (what == 1 || what == 2)
        for (int s : engine.getStripDisplayOrder())
        {
            auto& strip = engine.getStrip (s);
            if (strip.active.load())
                targets.push_back ({ juce::String (s + 1) + " " + engine.getStripName (s), false, s });
        }

    if (AppSettings::get().recordMixdown())
        targets.push_back ({ "Mix", false, -1, true });

    juce::String error;
    if (! engine.getRecorder().start (targets, engine.getSampleRate(), error))
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't start recording", error);
    else if (error.isNotEmpty())
        showNote ("Recording, but: " + error);
}

void MainComponent::showRecordMenu()
{
    auto& settings = AppSettings::get();
    juce::PopupMenu menu;

    menu.addItem ("Preflight check...", [this] { runPreflight(); });
    menu.addItem ("Add recording marker\tCtrl+Shift+M", engine.getRecorder().isRecording(), false, [this] { addRecordingMarker(); });
    menu.addSectionHeader ("Record (one stem file each)");
    const char* choices[] { "Every bus", "Every strip", "Buses and strips" };
    for (int i = 0; i < 3; ++i)
        menu.addItem (choices[i], ! engine.getRecorder().isRecording(), settings.recordWhat() == i, [this, i]
        {
            AppSettings::get().setRecordWhat (i);
            updateRecordButton();
        });
    menu.addItem ("Also record combined Mix file", ! engine.getRecorder().isRecording(), settings.recordMixdown(), [this]
    {
        AppSettings::get().setRecordMixdown (! AppSettings::get().recordMixdown());
        updateRecordButton();
    });

    juce::PopupMenu fmtMenu;
    fmtMenu.addItem ("WAV (16/24-bit PCM or 32-bit float, auto-splits >3.8 GB)", ! engine.getRecorder().isRecording(),
                     settings.recordFormat() == 0, [this]
    {
        AppSettings::get().setRecordFormat (0);
        updateRecordButton();
    });
    fmtMenu.addItem ("FLAC (Lossless 16/24-bit, ~55% smaller files)", ! engine.getRecorder().isRecording(),
                     settings.recordFormat() == 1, [this]
    {
        AppSettings::get().setRecordFormat (1);
        updateRecordButton();
    });
    fmtMenu.addItem ("MP3 (320 kbps, compact)", ! engine.getRecorder().isRecording(),
                     settings.recordFormat() == 2, [this]
    {
        AppSettings::get().setRecordFormat (2);
        updateRecordButton();
    });
    menu.addSubMenu ("Recording format", fmtMenu);

    menu.addSectionHeader ("Replay buffer (save the last seconds on demand)");
    const int curReplaySec = settings.replaySeconds();
    const bool customReplaySec = curReplaySec > 0 && curReplaySec != 30 && curReplaySec != 60 && curReplaySec != 120;
    for (int secs : { 0, 30, 60, 120 })
        menu.addItem (secs == 0 ? juce::String ("Off") : "Keep the last " + juce::String (secs) + " seconds", true,
                      curReplaySec == secs, [this, secs]
        {
            AppSettings::get().setReplaySeconds (secs);
            applyReplaySettings();
        });
    menu.addItem (customReplaySec ? ("Custom (" + juce::String (curReplaySec) + " s)...") : juce::String ("Custom duration..."),
                  true, customReplaySec, [this]
    {
        const int cur = AppSettings::get().replaySeconds();
        juce::Component::SafePointer<MainComponent> safe (this);
        showCustomValuePopup (&recordMenuButton, recordMenuButton.getScreenBounds(),
                              "Replay buffer (seconds)", juce::String (cur > 0 ? cur : 60), "0 .. 600 s",
                              [safe] (const juce::String& txt)
                              {
                                  if (safe == nullptr) return;
                                  const int sec = txt.equalsIgnoreCase ("off") ? 0 : juce::jlimit (0, 600, txt.getIntValue());
                                  AppSettings::get().setReplaySeconds (sec);
                                  safe->applyReplaySettings();
                              },
                              [safe]
                              {
                                  if (safe == nullptr) return;
                                  AppSettings::get().setReplaySeconds (60);
                                  safe->applyReplaySettings();
                              });
    });

    juce::PopupMenu source;
    for (int b : engine.getBusDisplayOrder())
        if (engine.getBus (b).active.load())
            source.addItem (engine.getBusName (b), true, settings.replayBus() == b, [this, b]
            {
                AppSettings::get().setReplayBus (b);
                applyReplaySettings();
            });
    menu.addSubMenu ("Replay listens to", source);

    menu.addItem ("Multi-track replay stems (Mix + strips + buses)", true, settings.replayMultiTrack(), [this]
    {
        AppSettings::get().setReplayMultiTrack (! AppSettings::get().replayMultiTrack());
        applyReplaySettings();
    });

    menu.addSeparator();
    menu.addItem ("Open recordings folder", []
    {
        auto dir = Recorder::getRecordingsFolder();
        dir.createDirectory();
        dir.startAsProcess();
    });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (recordMenuButton));
}

juce::String MainComponent::computeReplayStemSignature() const
{
    juce::String sig;
    auto& eng = const_cast<MixerEngine&> (engine);
    for (int s : eng.getStripDisplayOrder())
        if (eng.getStrip (s).active.load())
            sig << "S" << s << ":" << eng.getStripName (s) << "|";
    for (int b : eng.getBusDisplayOrder())
        if (eng.getBus (b).active.load())
            sig << "B" << b << ":" << eng.getBusName (b) << "|";
    return sig;
}

void MainComponent::applyReplaySettings()
{
    auto& replay = engine.getReplay();
    replay.sourceBus.store (juce::jlimit (0, kNumBuses - 1, AppSettings::get().replayBus()));
    std::vector<ReplayBuffer::StemTarget> stems;
    if (AppSettings::get().replayMultiTrack())
    {
        stems.push_back ({ "Mix", ReplayBuffer::StemTarget::Mix, 0 });
        for (int s : engine.getStripDisplayOrder())
            if (engine.getStrip (s).active.load())
                stems.push_back ({ engine.getStripName (s), ReplayBuffer::StemTarget::Strip, s });
        for (int b : engine.getBusDisplayOrder())
            if (engine.getBus (b).active.load())
                stems.push_back ({ engine.getBusName (b), ReplayBuffer::StemTarget::Bus, b });
        lastReplayStemSignature = computeReplayStemSignature();
    }
    else
    {
        lastReplayStemSignature.clear();
    }
    replay.configure (engine.getSampleRate(), AppSettings::get().replaySeconds(), std::move (stems));
    updateRecordButton();
}

void MainComponent::saveReplay (RemoteServer::ReplayResult done)
{
    if (! engine.getReplay().isEnabled())
    {
        if (done) done (false, "Replay is off.");
        showNote ("The replay buffer is off. Turn it on in the recording options.");
        return;
    }

    juce::Component::SafePointer<MainComponent> safe (this);
    engine.getReplay().save ([safe, done] (juce::File file, juce::String error)
    {
        if (done) done (file != juce::File() && error.isEmpty(), error);
        if (safe == nullptr)
            return;
        if (file == juce::File())
            safe->showNote ("Replay not saved: " + error);
        else if (error.isNotEmpty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Incomplete replay", error + "\n" + file.getFullPathName());
        else if (file.isDirectory())
            safe->showNote ("Replay stems saved: " + file.getFileName());
        else
            safe->showNote ("Replay saved: " + file.getFileName());
    });
}

void MainComponent::setSoundboardShown (bool shown)
{
    AppSettings::get().setSoundboardShown (shown);
    sidebar.setShown ("soundboard", shown);
    if (shown && ! sidebarView.isVisible() && ! getBounds().isEmpty())
        setSidebarShown (true);   // turning the soundboard on shows where it is
    else if (! getBounds().isEmpty())
        resized();                // its height changed
}

void MainComponent::setGpuRendering (bool on)
{
    // The whole window is drawn with OpenGL: slides, meters and drags stay smooth on a big desk.
    if (on == (gl != nullptr))
        return;
    if (on)
    {
        gl = std::make_unique<juce::OpenGLContext>();
        gl->setComponentPaintingEnabled (true);
        gl->setContinuousRepainting (false);
        // On the window, not this component: call-out boxes (voice pad, EQ, sends) are children of
        // the window and would sit behind this component's GL surface, unseen but still modal.
        gl->attachTo (*getTopLevelComponent());
    }
    else
    {
        gl->detach();
        gl.reset();
    }
    AppSettings::get().setFloatingValue ("gpu", on ? "1" : "0");
    repaint();
}

void MainComponent::parentHierarchyChanged()
{
    // Added to the window after the constructor attached GPU rendering to this component: move it.
    if (gl != nullptr && gl->getTargetComponent() != getTopLevelComponent())
    {
        gl->detach();
        gl->attachTo (*getTopLevelComponent());
    }
    applyMediaKeys();
}

void MainComponent::moveScene (int from, int to)
{
    const int n = (int) engine.scenes.size();
    if (! juce::isPositiveAndBelow (from, n) || ! juce::isPositiveAndBelow (to, n) || from == to)
        return;
    auto moved = std::move (engine.scenes[(size_t) from]);
    engine.scenes.erase (engine.scenes.begin() + from);
    engine.scenes.insert (engine.scenes.begin() + to, std::move (moved));

    // Where each old index went, so the current scene and scene hotkeys stay with their scene.
    auto remap = [from, to] (int i)
    {
        if (i == from) return to;
        if (from < to && i > from && i <= to) return i - 1;
        if (from > to && i >= to && i < from) return i + 1;
        return i;
    };
    if (engine.currentScene >= 0)
        engine.currentScene = remap (engine.currentScene);
    auto bindings = hotkeys.getBindings();
    for (auto& b : bindings)
        if (b.action == GlobalHotkeys::Action::RecallScene)
            b.index = remap (b.index);
    hotkeys.setBindings (std::move (bindings));
    hotkeys.save();
    updateSceneButton();
    Session::save (engine);
}

void MainComponent::giveAppAStrip (const juce::String& exe)
{
    const int s = engine.addStrip();
    if (s < 0)
    {
        showNote ("Every strip is in use. Remove one, or pick the app on an existing strip.");
        return;
    }
    juce::String error;
    if (! engine.setStripSourceApp (s, exe, error))
    {
        engine.removeStrip (s);
        showNote ("Couldn't capture " + exe + ": " + error);
        return;
    }
    const bool remembered = Session::recallAppMemory (engine, s);
    if (! remembered)
        engine.getStrip (s).name = exe.upToLastOccurrenceOf (".", false, true);
    console->strips[(size_t) s]->refreshFromStrip();
    console->relayout();
    Session::save (engine);
    DeskEvents::showToast (exe.upToLastOccurrenceOf (".", false, true) + (remembered ? " is back on a strip, as you had it"
                                                                                     : " has a strip"),
                           [this, s] { engine.removeStrip (s); console->relayout(); Session::save (engine); });
}

bool MainComponent::forSelectedStrips (const std::function<void (ChannelStrip&)>& fn)
{
    bool any = false;
    for (auto& v : console->strips)
        if (v->isVisible() && v->isSelected() && ! engine.getStrip (v->getIndex()).locked.load())
        {
            fn (engine.getStrip (v->getIndex()));
            any = true;
        }
    if (any)
        engine.externalChanges.fetch_add (1);   // the desk shows it
    return any;
}

bool MainComponent::stepStripSelection (int direction)
{
    std::vector<StripView*> order;
    for (int s : engine.getStripDisplayOrder())
        if (auto* v = console->strips[(size_t) s].get(); v->isVisible())
            order.push_back (v);
    if (order.empty())
        return false;
    int at = -1;
    for (int i = 0; i < (int) order.size(); ++i)
        if (order[(size_t) i]->isSelected())
            at = i;   // the last selected one
    const int next = at < 0 ? (direction > 0 ? 0 : (int) order.size() - 1)
                            : juce::jlimit (0, (int) order.size() - 1, at + direction);
    auto* v = order[(size_t) next];
    v->selectOnly();
    // Keep it in view when the desk scrolls.
    const auto b = v->getBoundsInParent();
    auto view = consoleView.getViewArea();
    if (b.getX() < view.getX())             consoleView.setViewPosition (b.getX(), view.getY());
    else if (b.getRight() > view.getRight()) consoleView.setViewPosition (b.getRight() - view.getWidth(), view.getY());
    return true;
}

void MainComponent::setSidebarShown (bool shown, bool animate)
{
    AppSettings::get().setSidebarShown (shown);
    sidebarPinned = shown;   // asked for by hand: shown even on a narrow window
    const bool wasShown = sidebarView.isVisible();
    const auto consoleFrom = consoleView.getBounds();
    resized();
    if (! animate || wasShown == sidebarView.isVisible() || ! isShowing())
        return;

    // The sidebar slides in from the right edge (or the desk widens over where it was).
    auto& animator = juce::Desktop::getInstance().getAnimator();
    const auto consoleTo = consoleView.getBounds();
    consoleView.setBounds (consoleFrom);
    animator.animateComponent (&consoleView, consoleTo, 1.0f, 180, false, 1.0, 0.4);
    if (sidebarView.isVisible())
    {
        const auto to = sidebarView.getBounds();
        sidebarView.setBounds (to.translated (to.getWidth() / 2, 0));
        sidebarView.setAlpha (0.0f);
        animator.animateComponent (&sidebarView, to, 1.0f, 180, false, 1.0, 0.4);
    }
}

void MainComponent::applyRemote()
{
    auto& settings = AppSettings::get();

    if (! settings.wsEnabled())
    {
        remoteServer.stop();
    }
    else
    {
        juce::String error;
        if (! remoteServer.start (settings.wsPort(), error))
            showNote ("Phone / WebSocket remote is off: " + error);
    }
}

void MainComponent::applyObs()
{
    auto& s = AppSettings::get();
    obsClient.configure (s.obsEnabled(), s.obsHost(), s.obsPort(), s.obsPassword(),
                         s.obsAutoDmca(), s.obsSyncScenes());
}

void MainComponent::applyMediaKeys()
{
    const bool en = AppSettings::get().mediaKeysEnabled();
    hotkeys.setMediaKeysEnabled (en);
    void* native = (getPeer() != nullptr) ? getPeer()->getNativeHandle() : nullptr;
    mediaKeys.attach (native, en);
    if (en && mediaKeys.isAttached())
    {
        const auto tr = engine.getMediaPlayer().getActiveTrack();
        mediaKeys.updateMetadata (tr ? tr->title : juce::String(),
                                  tr ? tr->artist : juce::String(),
                                  tr ? tr->album : juce::String(),
                                  tr.has_value(), engine.getMediaPlayer().isPlaying());
    }
}

void MainComponent::handleMediaTransport (WindowsMediaKeys::Command cmd)
{
    if (! AppSettings::get().mediaKeysEnabled())
        return;
    const auto now = juce::Time::getMillisecondCounter();
    if (now - lastMediaKeyMs < 140)
        return;   // dedupe between SMTC ButtonPressed and raw VK_MEDIA_* hook on the same tap
    lastMediaKeyMs = now;

    auto& mp = engine.getMediaPlayer();
    switch (cmd)
    {
        case WindowsMediaKeys::Command::Play:
            if (! mp.isPlaying()) mp.play();
            else mp.pause();
            break;
        case WindowsMediaKeys::Command::Pause:
            if (mp.isPlaying()) mp.pause();
            else mp.play();
            break;
        case WindowsMediaKeys::Command::Stop:     mp.stop(); break;
        case WindowsMediaKeys::Command::Next:     mp.next (true); break;
        case WindowsMediaKeys::Command::Previous: mp.previous(); break;
    }
    engine.externalChanges.fetch_add (1);
}

void MainComponent::showCommandPalette()
{
    std::vector<CommandPaletteItem> items;

    // 1. Scenes
    for (int i = 0; i < (int) engine.scenes.size(); ++i)
    {
        const auto& sc = engine.scenes[(size_t) i];
        items.push_back ({ "Scene", "Recall: " + sc.name,
                           (engine.currentScene == i ? "Active" : ""),
                           [this, i] { recallScene (i); } });
    }

    // 2. Media Player Transport & Tracks
    items.push_back ({ "Media", engine.getMediaPlayer().isPlaying() ? "Pause Media Player" : "Play Media Player", "Space",
                       [this] { engine.getMediaPlayer().togglePlayPause(); engine.externalChanges.fetch_add (1); } });
    items.push_back ({ "Media", "Next Track", "", [this] { engine.getMediaPlayer().next (true); engine.externalChanges.fetch_add (1); } });
    items.push_back ({ "Media", "Previous Track", "", [this] { engine.getMediaPlayer().previous(); engine.externalChanges.fetch_add (1); } });
    items.push_back ({ "Media", engine.getMediaPlayer().dmcaSafe.load() ? "Turn DMCA Safe OFF" : "Turn DMCA Safe ON",
                       "Mute virtual B buses",
                       [this] { auto& mp = engine.getMediaPlayer(); mp.dmcaSafe.store (! mp.dmcaSafe.load()); engine.externalChanges.fetch_add (1); } });
    for (const auto& tr : engine.getMediaPlayer().getTracksForPlaylist ({}))   // list copies, no waveform peaks
    {
        items.push_back ({ "Track", tr.title,
                           tr.artist.isNotEmpty() ? tr.artist : (tr.isStreamUrl ? "Stream" : tr.file.getFileName()),
                           [this, id = tr.id] { engine.getMediaPlayer().playTrack (id); sidebarView.setActiveTab (1); setSidebarShown (true); } });
    }

    // 3. Soundboard Pads
    items.push_back ({ "Sound", "Stop All Sounds", "", [this] { engine.getSoundboard().stopAll(); } });
    for (int p = 0; p < Soundboard::numPads; ++p)
    {
        const auto info = engine.getSoundboard().getPadInfo (p);
        if (info.file.isEmpty()) continue;
        const char pg = (char) ('A' + p / Soundboard::padsPerPage);
        const int slot = (p % Soundboard::padsPerPage + 1) % 10;
        items.push_back ({ "Sound", "Trigger Pad: " + (info.name.isNotEmpty() ? info.name : juce::File (info.file).getFileNameWithoutExtension()),
                           juce::String::charToString (pg) + juce::String (slot),
                           [this, p] { engine.getSoundboard().trigger (p); } });
    }

    // 4. Active Strips & Buses
    for (int s : engine.getStripDisplayOrder())
    {
        if (! engine.getStrip (s).active.load()) continue;
        const auto name = engine.getStripName (s);
        if (! engine.getStrip (s).editLocked (ControlLocks::Mute))
            items.push_back ({ "Strip", (engine.getStrip (s).mute.load() ? "Unmute " : "Mute ") + name, "",
                           [this, s] { auto& st = engine.getStrip (s); if (st.editLocked (ControlLocks::Mute)) return; st.mute.store (! st.mute.load()); engine.externalChanges.fetch_add (1); } });
        if (! engine.getStrip (s).editLocked (ControlLocks::Solo))
            items.push_back ({ "Strip", (engine.getStrip (s).solo.load() ? "Unsolo " : "Solo ") + name, "",
                           [this, s] { auto& st = engine.getStrip (s); if (st.editLocked (ControlLocks::Solo)) return; st.solo.store (! st.solo.load()); engine.externalChanges.fetch_add (1); } });
    }
    for (int b : engine.getBusDisplayOrder())
    {
        if (! engine.getBus (b).active.load()) continue;
        const auto name = engine.getBusName (b);
        if (! engine.getBus (b).controls.has (ControlLocks::Mute))
            items.push_back ({ "Bus", (engine.getBus (b).mute.load() ? "Unmute " : "Mute ") + name, "",
                           [this, b] { auto& bs = engine.getBus (b); if (bs.controls.has (ControlLocks::Mute)) return; bs.mute.store (! bs.mute.load()); engine.externalChanges.fetch_add (1); } });
    }

    // 5. Console & App Actions
    items.push_back ({ "App", engine.getRecorder().isRecording() ? "Stop Recording" : "Start Recording", "Ctrl+Shift+R", [this] { toggleRecording(); } });
    if (engine.getRecorder().isRecording())
        items.push_back ({ "App", "Add Recording Marker", "Ctrl+Shift+M", [this] { addRecordingMarker(); } });
    items.push_back ({ "App", "Save Replay Buffer", "Ctrl+Shift+S", [this] { saveReplay(); } });
    items.push_back ({ "App", Theme::isDeskFolded() ? "Unfold Desk Strips" : "Fold Desk Strips", "Ctrl+Shift+F", [this] { setDeskFolded (! Theme::isDeskFolded()); } });
    items.push_back ({ "App", "Open Media Cinema Window", "", [this] { if (mediaPanel != nullptr) mediaPanel->openCinemaWindow(); } });
    items.push_back ({ "App", "Open Routing Matrix", "", [this] { showRouting(); } });
    items.push_back ({ "App", "Preflight check", "", [this] { runPreflight(); } });
    items.push_back ({ "App", "Audio Health Dashboard", "", [this] { showAudioHealth(); } });
    items.push_back ({ "App", "Open Global Hotkeys", "", [this] { showHotkeys(); } });
    items.push_back ({ "App", "Open Settings", "", [this] { showSettings(); } });
    items.push_back ({ "App", "Toggle Dark / Light Theme", "", [this] { toggleTheme(); } });

    commandPalette = std::make_unique<CommandPalette> (std::move (items), [this] { hideCommandPalette(); });
    addAndMakeVisible (*commandPalette);
    commandPalette->setBounds (getLocalBounds());
    commandPalette->toFront (true);
    commandPalette->focusSearch();
}

void MainComponent::hideCommandPalette()
{
    if (commandPalette != nullptr)
    {
        removeChildComponent (commandPalette.get());
        commandPalette.reset();
        grabKeyboardFocus();
    }
}
