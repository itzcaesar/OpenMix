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
#include "engine/AppCapture.h"
#include <cstring>
#include <thread>
#include "app/MainComponentHelpers.h"

//==============================================================================
// Scenes

juce::StringArray MainComponent::stripNames() const
{
    juce::StringArray names;
    for (int s = 0; s < kNumStrips; ++s)
        names.add (const_cast<MixerEngine&> (engine).getStripName (s));
    return names;
}

juce::StringArray MainComponent::sceneNames() const
{
    juce::StringArray names;
    for (const auto& s : engine.scenes)
        names.add (s.name);
    return names;
}

void MainComponent::updateSceneButton()
{
    const bool has = juce::isPositiveAndBelow (engine.currentScene, (int) engine.scenes.size());
    const auto text = has ? engine.scenes[(size_t) engine.currentScene].name
                          : engine.scenes.empty() ? juce::String ("Save a scene") : juce::String ("None");
    sceneButton.setContent ("SCENE", text, false);
    sceneButton.setTitle ("Scene: " + text + ". Opens the scene menu.");
}

void MainComponent::recallScene (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
        return;

    // Scene fade: remember the levels now, apply the scene, then glide from the old levels to
    // the new ones in the timer. Everything else (mutes, routing, processing) switches at once.
    const int ownFade = engine.scenes[(size_t) index].fadeMs;
    const int fadeMs = ownFade >= 0 ? ownFade : AppSettings::get().sceneFadeMs();
    std::vector<Glide> glide;
    if (fadeMs > 0)
    {
        for (int s = 0; s < kNumStrips; ++s)
        {
            auto& strip = engine.getStrip (s);
            glide.push_back ({ &strip.faderDb, strip.faderDb.load(), 0.0f });
            for (int b = 0; b < kNumBuses; ++b)
                glide.push_back ({ &strip.sendDb[b], strip.sendDb[b].load(), 0.0f });
        }
        for (int b = 0; b < kNumBuses; ++b)
            glide.push_back ({ &engine.getBus (b).faderDb, engine.getBus (b).faderDb.load(), 0.0f });
    }

    Session::applyScene (*engine.scenes[(size_t) index].state, engine, engine.scenes[(size_t) index].recall);

    sceneGlide.clear();
    for (auto g : glide)
    {
        g.to = g.value->load();
        if (g.to == g.from)
            continue;
        g.value->store (g.from);
        sceneGlide.push_back (g);
    }
    sceneGlideStart = juce::Time::getMillisecondCounter();
    sceneGlideMs = (juce::uint32) fadeMs;
    engine.currentScene = index;
    updateSceneButton();
    if (AppSettings::get().obsSyncScenes())
        obsClient.sendSwitchScene (engine.scenes[(size_t) index].name);
    showNote ("Scene: " + engine.scenes[(size_t) index].name);
}

void MainComponent::stepSceneGlide()
{
    if (sceneGlide.empty())
        return;
    const float t = juce::jlimit (0.0f, 1.0f, (float) (juce::Time::getMillisecondCounter() - sceneGlideStart) / (float) juce::jmax (1u, sceneGlideMs));
    for (const auto& g : sceneGlide)
        g.value->store (g.from + (g.to - g.from) * t);   // dB, like a moving fader
    if (t >= 1.0f)
        sceneGlide.clear();
    engine.externalChanges.fetch_add (1);   // the faders on screen follow
}

void MainComponent::saveScene (int index)
{
    if (juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
    {
        engine.scenes[(size_t) index].state = Session::captureScene (engine);
        engine.currentScene = index;
        updateSceneButton();
        showNote ("Scene \"" + engine.scenes[(size_t) index].name + "\" updated");
        Session::save (engine);
        return;
    }

    auto* w = new juce::AlertWindow ("Save the current mix as a scene",
                                     "Levels, mutes, sends, processing and plugin bypass are saved. "
                                     "Sources, devices and plugins stay as they are when you switch.",
                                     juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", "Scene " + juce::String ((int) engine.scenes.size() + 1), "Name");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        const auto name = w->getTextEditorContents ("name").trim();
        auto& engine = safe->engine;
        engine.scenes.push_back ({ name.isNotEmpty() ? name : "Scene " + juce::String ((int) engine.scenes.size() + 1),
                                   Session::captureScene (engine) });
        engine.currentScene = (int) engine.scenes.size() - 1;
        safe->updateSceneButton();
        Session::save (engine);
    }), true);
}

void MainComponent::renameScene (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
        return;

    auto* w = new juce::AlertWindow ("Rename scene", {}, juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor ("name", engine.scenes[(size_t) index].name, "Name");
    w->addButton ("Rename", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, index] (int result)
    {
        if (safe == nullptr || result != 1 || ! juce::isPositiveAndBelow (index, (int) safe->engine.scenes.size()))
            return;
        const auto name = w->getTextEditorContents ("name").trim();
        if (name.isNotEmpty())
            safe->engine.scenes[(size_t) index].name = name;
        safe->updateSceneButton();
        Session::save (safe->engine);
    }), true);
}

void MainComponent::deleteScene (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) engine.scenes.size()))
        return;

    const auto name = engine.scenes[(size_t) index].name;
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::QuestionIcon).withTitle ("Delete scene \"" + name + "\"?")
            .withMessage ("The mix as it is now doesn't change. Hotkeys and remote buttons for later scenes move up with them.")
            .withButton ("Delete", 1).withButton ("Cancel", 0).withAssociatedComponent (this),
        [safe, index] (int result)
        {
            if (safe == nullptr || result != 1 || ! juce::isPositiveAndBelow (index, (int) safe->engine.scenes.size()))
                return;
            auto& engine = safe->engine;
            engine.scenes.erase (engine.scenes.begin() + index);
            if (engine.currentScene == index)     engine.currentScene = -1;
            else if (engine.currentScene > index) --engine.currentScene;

            // Hotkeys that recall scenes keep pointing at the same scenes.
            auto bindings = safe->hotkeys.getBindings();
            std::vector<GlobalHotkeys::Binding> kept;
            for (auto b : bindings)
            {
                if (b.action == GlobalHotkeys::Action::RecallScene)
                {
                    if (b.index == index) continue;
                    if (b.index > index)  --b.index;
                }
                kept.push_back (b);
            }
            safe->hotkeys.setBindings (std::move (kept));
            safe->hotkeys.save();

            safe->updateSceneButton();
            Session::save (engine);
        });
}

void MainComponent::showSceneMenu()
{
    juce::PopupMenu menu;
    const int n = (int) engine.scenes.size();

    if (n == 0)
        menu.addItem ("No scenes yet. Save the current mix to make one.", false, false, nullptr);
    for (int i = 0; i < n; ++i)
    {
        const auto& sc = engine.scenes[(size_t) i];
        const juce::String label = sc.autoAppExe.isNotEmpty() ? (sc.name + "  [" + sc.autoAppExe + "]") : sc.name;
        menu.addItem (label, true, i == engine.currentScene, [this, i] { recallScene (i); });
    }

    menu.addSeparator();
    menu.addItem ("Save current mix as a new scene...", [this] { saveScene (-1); });

    if (juce::isPositiveAndBelow (engine.currentScene, n))
    {
        const int c = engine.currentScene;
        const auto name = engine.scenes[(size_t) c].name;
        menu.addItem ("Update \"" + name + "\" with the current mix", [this, c] { saveScene (c); });
        menu.addItem ("Rename \"" + name + "\"...", [this, c] { renameScene (c); });
        menu.addItem ("Delete \"" + name + "\"...", [this, c] { deleteScene (c); });

        juce::PopupMenu recallMenu;
        const int recall = engine.scenes[(size_t) c].recall;
        for (const auto& [bit, label] : { std::pair<int, const char*> { Session::RecallFaders, "Faders and gain" },
                                          { Session::RecallMutes, "Mutes and solo" },
                                          { Session::RecallSends, "Sends and routing" },
                                          { Session::RecallProcessing, "Processing, plugins and voice pad" } })
            recallMenu.addItem (label, true, (recall & bit) != 0, [this, c, bit = bit]
            {
                if (! juce::isPositiveAndBelow (c, (int) engine.scenes.size()))
                    return;
                auto& r = engine.scenes[(size_t) c].recall;
                if ((r & ~bit) == 0 && (r & bit) != 0)
                {
                    showNote ("A scene has to recall something");
                    return;
                }
                r ^= bit;
                Session::save (engine);
            });
        menu.addSubMenu ("What \"" + name + "\" recalls", recallMenu);

        juce::PopupMenu fadeMenu;
        const int own = engine.scenes[(size_t) c].fadeMs;
        const auto fadeText = [] (int ms) { return ms == 0 ? juce::String ("Off (switch at once)")
                                                           : juce::String (ms / 1000.0, ms % 1000 == 0 ? 0 : 1) + " s"; };
        fadeMenu.addItem ("The default (" + fadeText (AppSettings::get().sceneFadeMs()) + ")", true, own < 0, [this, c]
        {
            if (juce::isPositiveAndBelow (c, (int) engine.scenes.size())) { engine.scenes[(size_t) c].fadeMs = -1; Session::save (engine); }
        });
        for (const int ms : { 0, 500, 1000, 2000, 5000, 10000 })
            fadeMenu.addItem (fadeText (ms), true, own == ms, [this, c, ms]
            {
                if (juce::isPositiveAndBelow (c, (int) engine.scenes.size())) { engine.scenes[(size_t) c].fadeMs = ms; Session::save (engine); }
            });
        menu.addSubMenu ("Fade into \"" + name + "\"", fadeMenu);
    }

    if (n > 0)
    {
        juce::PopupMenu autoMenu;
        const bool autoEnabled = AppSettings::get().autoSceneSwitchEnabled();
        autoMenu.addItem ("Enable automatic foreground app switching", true, autoEnabled, [autoEnabled]
        {
            AppSettings::get().setAutoSceneSwitchEnabled (! autoEnabled);
        });
        autoMenu.addSeparator();

        const auto runningExes = listRunningWindowExes();
        for (int i = 0; i < n; ++i)
        {
            const auto& sc = engine.scenes[(size_t) i];
            juce::PopupMenu scAppMenu;
            scAppMenu.addItem ("None (manual recall only)", true, sc.autoAppExe.isEmpty(), [this, i]
            {
                if (juce::isPositiveAndBelow (i, (int) engine.scenes.size()))
                {
                    engine.scenes[(size_t) i].autoAppExe.clear();
                    Session::save (engine);
                }
            });
            scAppMenu.addItem ("Type .exe name manually...", [this, i] { chooseSceneAutoApp (i); });
            if (! runningExes.empty())
            {
                scAppMenu.addSeparator();
                for (const auto& wexe : runningExes)
                {
                    const juce::String exeStr (wexe.c_str());
                    const bool isCur = sc.autoAppExe.equalsIgnoreCase (exeStr);
                    scAppMenu.addItem (exeStr, true, isCur, [this, i, exeStr]
                    {
                        if (juce::isPositiveAndBelow (i, (int) engine.scenes.size()))
                        {
                            engine.scenes[(size_t) i].autoAppExe = exeStr;
                            Session::save (engine);
                            showNote ("Scene \"" + engine.scenes[(size_t) i].name + "\" linked to " + exeStr);
                        }
                    });
                }
            }
            const juce::String subTitle = sc.autoAppExe.isNotEmpty()
                                        ? (sc.name + " (" + sc.autoAppExe + ")")
                                        : sc.name;
            autoMenu.addSubMenu (subTitle, scAppMenu);
        }
        menu.addSubMenu ("Auto-switch scene for active app/game", autoMenu);
    }

    juce::PopupMenu fade;
    for (const int ms : { 0, 500, 1000, 2000, 5000 })
        fade.addItem (ms == 0 ? juce::String ("Off (switch at once)") : juce::String (ms / 1000.0, ms % 1000 == 0 ? 0 : 1) + " s",
                      true, AppSettings::get().sceneFadeMs() == ms, [ms] { AppSettings::get().setSceneFadeMs (ms); });
    menu.addSubMenu ("Fade time (faders and send levels)", fade);

    menu.addSeparator();
    menu.addItem ("Hotkeys...", [this] { showHotkeys(); });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sceneButton).withMinimumWidth (sceneButton.getWidth()));
}

//==============================================================================
// Global hotkeys

void MainComponent::handleHotkey (const GlobalHotkeys::Binding& b, bool down)
{
    using A = GlobalHotkeys::Action;
    auto runSingle = [&] (A action, int idx)
    {
        auto strip = [&]() -> ChannelStrip* { return juce::isPositiveAndBelow (idx, kNumStrips) ? &engine.getStrip (idx) : nullptr; };

        switch (action)
        {
            case A::ToggleMute:
                if (! down) return;
                if (auto* s = strip()) s->mute.store (! s->mute.load());
                break;

            case A::PushToTalk:
                // Open while the key is held, muted again when it's released.
                if (auto* s = strip()) s->mute.store (! down);
                break;

            case A::PlayPad:
                if (down) engine.getSoundboard().trigger (idx);
                else      engine.getSoundboard().release (idx);   // ends a Hold pad
                break;

            case A::StopSounds:
                if (down) engine.getSoundboard().stopAll();
                break;

            case A::ToggleRecord:
                if (down) toggleRecording();
                break;

            case A::AddMarker:
                if (down) addRecordingMarker();
                break;

            case A::SaveReplay:
                if (down) saveReplay();
                break;

            case A::RecallScene:
                if (down) recallScene (idx);
                break;

            case A::Talkback:
                engine.talkbackOn.store (down);
                break;

            case A::ToggleDim:
                if (! down) return;
                engine.monitorDim.store (! engine.monitorDim.load());
                break;

            case A::RecallPadSnapshot:
            {
                if (! down) return;
                bool isBus = false;
                int target = 0, snap = 0;
                GlobalHotkeys::decodePadSnapshot (idx, isBus, target, snap);
                if (! juce::isPositiveAndBelow (snap, VoicePadParams::numSnapshots))
                    return;
                if (isBus)
                {
                    if (juce::isPositiveAndBelow (target, kNumBuses) && engine.getBus (target).active.load())
                        engine.getBus (target).pad.triggerSnapshot (snap);
                }
                else
                {
                    if (juce::isPositiveAndBelow (target, kNumStrips) && engine.getStrip (target).active.load())
                        engine.getStrip (target).pad.triggerSnapshot (snap);
                }
                break;
            }

            case A::Macro:
                break;

            case A::MediaPlayPause:
                if (down) engine.getMediaPlayer().togglePlayPause();
                break;

            case A::MediaNext:
                if (down) engine.getMediaPlayer().next (true);
                break;

            case A::MediaPrev:
                if (down) engine.getMediaPlayer().previous();
                break;

            case A::MediaDmcaToggle:
                if (down) engine.getMediaPlayer().dmcaSafe.store (! engine.getMediaPlayer().dmcaSafe.load());
                break;
        }
    };

    if (b.action == A::Macro)
    {
        for (const auto& step : b.macroSteps)
            if (step.action != A::Macro)
                runSingle (step.action, step.index);
    }
    else
    {
        runSingle (b.action, b.index);
    }

    engine.externalChanges.fetch_add (1);   // mute changes show on the strip
}
