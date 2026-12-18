#include "ui/HotkeysPanel.h"
#include "ui/Widgets.h"
#include "ui/Theme.h"
#include "creator/Soundboard.h"

//==============================================================================
// One binding: what it does, its keys (click to change), Remove.

class HotkeysPanel::Row : public juce::Component
{
public:
    Row (const juce::String& action, const juce::String& keyText)
    {
        label.setText (action, juce::dontSendNotification);
        label.setFont (Theme::ui (13.5f));
        label.setColour (juce::Label::textColourId, Theme::p().text);
        addAndMakeVisible (label);

        keys.setButtonText (keyText);
        keys.setTitle ("Keys for " + action + ": " + keyText + ". Press to change.");
        keys.setTooltip ("Click, then press the new key combination.");
        makeClickable (keys);
        addAndMakeVisible (keys);

        remove.setTitle ("Remove the hotkey for " + action);
        makeButtonVariant (remove, "danger");
        addAndMakeVisible (remove);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 2);
        remove.setBounds (r.removeFromRight (80));
        r.removeFromRight (Theme::s2);
        keys.setBounds (r.removeFromRight (160));
        r.removeFromRight (Theme::s2);
        label.setBounds (r);
    }

    juce::Label label;
    juce::TextButton keys, remove { "Remove" };
};

//==============================================================================

HotkeysPanel::HotkeysPanel (GlobalHotkeys& h, juce::StringArray strips, juce::Array<int> active,
                            juce::StringArray scenes, juce::StringArray buses, juce::Array<int> actBuses)
    : hotkeys (h), stripNames (std::move (strips)), sceneNames (std::move (scenes)),
      busNames (std::move (buses)), activeStrips (std::move (active)), activeBuses (std::move (actBuses))
{
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    view.setViewedComponent (&list, false);
    view.setScrollBarsShown (false, false, true, false);
    view.setScrollBarThickness (0);
    addAndMakeVisible (view);

    addButton.setTooltip ("Pick what the hotkey does, then press its keys.");
    addButton.onClick = [this] { showAddMenu(); };
    makeButtonVariant (addButton, "primary");
    addAndMakeVisible (addButton);

    rebuild();
    setSize (600, 440);
}

HotkeysPanel::~HotkeysPanel()
{
    if (capturing)
        hotkeys.cancelCapture();
}

juce::String HotkeysPanel::actionText (const GlobalHotkeys::Binding& b) const
{
    return GlobalHotkeys::describeBinding (b, stripNames, sceneNames, busNames);
}

void HotkeysPanel::rebuild()
{
    rows.clear();
    juce::String firstWarning;
    const auto& bindings = hotkeys.getBindings();
    for (int i = 0; i < (int) bindings.size(); ++i)
    {
        const auto b = bindings[(size_t) i];
        auto row = std::make_unique<Row> (actionText (b), GlobalHotkeys::describe (b.keys));
        const auto warning = GlobalHotkeys::shortcutWarning (b.keys, bindings, i);
        if (warning.isNotEmpty())
        {
            const auto key = GlobalHotkeys::describe (b.keys);
            if (firstWarning.isEmpty()) firstWarning = key + " — " + warning;
            row->keys.setButtonText ("!  " + key);
            row->keys.setTitle (actionText (b) + " — " + key + ". " + warning);
            row->keys.setTooltip (warning + " Click to change.");
            row->keys.setColour (juce::TextButton::textColourOffId, Theme::p().accent);
        }
        row->keys.onClick = [this, b, i] { capture (b, i); };
        row->remove.onClick = [this, i]
        {
            auto all = hotkeys.getBindings();
            if (juce::isPositiveAndBelow (i, (int) all.size()))
                all.erase (all.begin() + i);
            hotkeys.setBindings (std::move (all));
            hotkeys.save();
            setNote ("Hotkey removed.");
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<HotkeysPanel> (this), i]
            {
                if (safe == nullptr)
                    return;
                safe->rebuild();
                if (! safe->isShowing())
                    return;
                if (! safe->rows.empty())
                {
                    const int nextIdx = juce::jmin (i, (int) safe->rows.size() - 1);
                    safe->rows[(size_t) nextIdx]->remove.grabKeyboardFocus();
                }
                else
                {
                    safe->addButton.grabKeyboardFocus();
                }
            });
        };
        list.addAndMakeVisible (*row);
        rows.push_back (std::move (row));
    }
    if (firstWarning.isNotEmpty()) setNote (firstWarning, true);
    resized();
    repaint();
}

namespace
{
    void populateSingleActionsMenu (juce::PopupMenu& menu,
                                    const juce::StringArray& stripNames, const juce::Array<int>& activeStrips,
                                    const juce::StringArray& sceneNames, const juce::StringArray& busNames,
                                    const juce::Array<int>& activeBuses,
                                    const std::function<void (GlobalHotkeys::Action, int)>& onPick)
    {
        using A = GlobalHotkeys::Action;
        juce::PopupMenu mute, ptt, padSnaps, pads, scenes;
        for (int s : activeStrips)
        {
            mute.addItem (stripNames[s], [onPick, s] { onPick (A::ToggleMute, s); });
            ptt.addItem  (stripNames[s], [onPick, s] { onPick (A::PushToTalk, s); });

            juce::PopupMenu sMenu;
            for (int sn = 0; sn < 4; ++sn)
            {
                const int enc = GlobalHotkeys::encodeStripPadSnapshot (s, sn);
                sMenu.addItem ("Snapshot S" + juce::String (sn + 1), [onPick, enc] { onPick (A::RecallPadSnapshot, enc); });
            }
            padSnaps.addSubMenu (stripNames[s], sMenu);
        }
        if (! activeBuses.isEmpty())
        {
            if (! activeStrips.isEmpty())
                padSnaps.addSeparator();
            for (int b : activeBuses)
            {
                const juce::String bLabel = juce::isPositiveAndBelow (b, busNames.size()) ? busNames[b] : ("Bus " + juce::String (b + 1));
                juce::PopupMenu bMenu;
                for (int sn = 0; sn < 4; ++sn)
                {
                    const int enc = GlobalHotkeys::encodeBusPadSnapshot (b, sn);
                    bMenu.addItem ("Snapshot S" + juce::String (sn + 1), [onPick, enc] { onPick (A::RecallPadSnapshot, enc); });
                }
                padSnaps.addSubMenu ("Bus " + bLabel, bMenu);
            }
        }
        menu.addSubMenu ("Mute or unmute", mute);
        menu.addSubMenu ("Push to talk (muted when you let go)", ptt);
        menu.addSubMenu ("Recall Voice Pad snapshot (S1-S4)", padSnaps);
        menu.addSeparator();
        for (int p = 0; p < Soundboard::numPads; ++p)
        {
            if (p > 0 && p % Soundboard::padsPerPage == 0)
                pads.addColumnBreak();
            pads.addItem ("Pad " + juce::String (p + 1), [onPick, p] { onPick (A::PlayPad, p); });
        }
        menu.addSubMenu ("Play soundboard pad", pads);
        menu.addItem ("Stop all sounds", [onPick] { onPick (A::StopSounds, 0); });
        menu.addSeparator();
        menu.addItem ("Media player: play or pause", [onPick] { onPick (A::MediaPlayPause, 0); });
        menu.addItem ("Media player: next track", [onPick] { onPick (A::MediaNext, 0); });
        menu.addItem ("Media player: previous track", [onPick] { onPick (A::MediaPrev, 0); });
        menu.addItem ("Media player: toggle DMCA safe", [onPick] { onPick (A::MediaDmcaToggle, 0); });
        menu.addSeparator();
        menu.addItem ("Start or stop recording", [onPick] { onPick (A::ToggleRecord, 0); });
        menu.addItem ("Add recording marker", [onPick] { onPick (A::AddMarker, 0); });
        menu.addItem ("Save replay", [onPick] { onPick (A::SaveReplay, 0); });
        menu.addSeparator();
        menu.addItem ("Talkback (while held)", [onPick] { onPick (A::Talkback, 0); });
        menu.addItem ("Dim the monitor bus", [onPick] { onPick (A::ToggleDim, 0); });
        menu.addSeparator();
        if (sceneNames.isEmpty())
            scenes.addItem ("No scenes yet (save one from the Scene menu in the header)", false, false, nullptr);
        for (int i = 0; i < sceneNames.size(); ++i)
            scenes.addItem (sceneNames[i], [onPick, i] { onPick (A::RecallScene, i); });
        menu.addSubMenu ("Recall scene", scenes);
    }

    class MacroBuilderPanel final : public juce::Component
    {
    public:
        MacroBuilderPanel (const juce::StringArray& strips, const juce::Array<int>& actStrips,
                           const juce::StringArray& scenes, const juce::StringArray& buses,
                           const juce::Array<int>& actBuses,
                           std::function<void (const juce::String& name, std::vector<GlobalHotkeys::MacroStep>)> onAccept)
            : stripNames (strips), activeStrips (actStrips), sceneNames (scenes),
              busNames (buses), activeBuses (actBuses), accept (std::move (onAccept))
        {
            nameEdit.setTextToShowWhenEmpty ("Macro name (optional, e.g. Go live)", Theme::p().textFaint);
            nameEdit.setFont (Theme::ui (13.0f));
            addAndMakeVisible (nameEdit);

            view.setViewedComponent (&listComp, false);
            view.setScrollBarsShown (false, false, true, false);
            view.setScrollBarThickness (0);
            addAndMakeVisible (view);

            addStepBtn.setButtonText ("+ Add step");
            makeButtonVariant (addStepBtn, "subtle");
            addStepBtn.onClick = [this]
            {
                juce::PopupMenu menu;
                populateSingleActionsMenu (menu, stripNames, activeStrips, sceneNames, busNames, activeBuses,
                                           [this] (GlobalHotkeys::Action a, int idx)
                                           {
                                               steps.push_back ({ a, idx });
                                               rebuild();
                                           });
                menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addStepBtn));
            };
            addAndMakeVisible (addStepBtn);

            saveBtn.setButtonText ("Assign keys...");
            makeButtonVariant (saveBtn, "primary");
            saveBtn.setEnabled (false);
            saveBtn.onClick = [this]
            {
                if (steps.empty())
                    return;
                auto cb = accept;
                auto name = nameEdit.getText().trim();
                auto outSteps = steps;
                if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                    box->exitModalState (0);
                if (cb)
                    cb (name, std::move (outSteps));
            };
            addAndMakeVisible (saveBtn);

            setSize (420, 320);
            rebuild();
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.panel);
            g.setFont (Theme::ui (13.5f, true));
            g.setColour (t.text);
            g.drawText ("Build a multi-action macro", titleArea, juce::Justification::centredLeft);

            g.setColour (t.well);
            g.fillRoundedRectangle (listWell.toFloat(), Theme::controlRadius);
            g.setColour (t.line);
            g.drawRoundedRectangle (listWell.toFloat().reduced (0.5f), Theme::controlRadius, 1.0f);

            if (steps.empty())
            {
                g.setFont (Theme::ui (12.0f));
                g.setColour (t.textDim);
                g.drawFittedText ("Click \"+ Add step\" below to chain actions (e.g. mute mic + recall scene + play sound).",
                                  listWell.reduced (14), juce::Justification::centred, 3);
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            titleArea = r.removeFromTop (22);
            r.removeFromTop (6);
            nameEdit.setBounds (r.removeFromTop (28));
            r.removeFromTop (8);

            auto bot = r.removeFromBottom (28);
            addStepBtn.setBounds (bot.removeFromLeft (110));
            saveBtn.setBounds (bot.removeFromRight (120));
            r.removeFromBottom (8);

            listWell = r;
            view.setBounds (r.reduced (4));
            const int w = view.getMaximumVisibleWidth();
            const int rowH = 30;
            listComp.setSize (w, juce::jmax (1, (int) stepRows.size() * rowH));
            for (int i = 0; i < (int) stepRows.size(); ++i)
                stepRows[(size_t) i]->setBounds (2, i * rowH, w - 4, rowH);
        }

    private:
        struct StepRow : public juce::Component
        {
            StepRow (const juce::String& labelText)
            {
                label.setText (labelText, juce::dontSendNotification);
                label.setFont (Theme::ui (12.5f));
                addAndMakeVisible (label);
                up.setButtonText ("Up");
                del.setButtonText ("Remove");
                makeButtonVariant (up, "subtle");
                makeButtonVariant (del, "subtle");
                addAndMakeVisible (up);
                addAndMakeVisible (del);
            }
            void resized() override
            {
                auto r = getLocalBounds().reduced (2);
                del.setBounds (r.removeFromRight (64));
                r.removeFromRight (4);
                up.setBounds (r.removeFromRight (38));
                r.removeFromRight (6);
                label.setBounds (r);
            }
            juce::Label label;
            juce::TextButton up, del;
        };

        void rebuild()
        {
            stepRows.clear();
            for (int i = 0; i < (int) steps.size(); ++i)
            {
                const auto& st = steps[(size_t) i];
                const juce::String txt = juce::String (i + 1) + ". "
                                       + GlobalHotkeys::describeAction (st.action, st.index, stripNames, sceneNames, busNames);
                auto row = std::make_unique<StepRow> (txt);
                row->up.setEnabled (i > 0);
                row->up.onClick = [this, i]
                {
                    if (i > 0)
                    {
                        std::swap (steps[(size_t) i], steps[(size_t) i - 1]);
                        rebuild();
                    }
                };
                row->del.onClick = [this, i]
                {
                    steps.erase (steps.begin() + i);
                    rebuild();
                };
                listComp.addAndMakeVisible (*row);
                stepRows.push_back (std::move (row));
            }
            saveBtn.setEnabled (! steps.empty());
            resized();
            repaint();
        }

        juce::StringArray stripNames, sceneNames, busNames;
        juce::Array<int> activeStrips, activeBuses;
        std::function<void (const juce::String&, std::vector<GlobalHotkeys::MacroStep>)> accept;
        std::vector<GlobalHotkeys::MacroStep> steps;
        juce::TextEditor nameEdit;
        juce::Viewport view;
        juce::Component listComp;
        std::vector<std::unique_ptr<StepRow>> stepRows;
        juce::TextButton addStepBtn, saveBtn;
        juce::Rectangle<int> titleArea, listWell;
    };
}

void HotkeysPanel::showAddMenu()
{
    using A = GlobalHotkeys::Action;
    auto add = [this] (A action, int index) { capture ({ {}, action, index, {}, {} }, -1); };

    juce::PopupMenu menu;
    populateSingleActionsMenu (menu, stripNames, activeStrips, sceneNames, busNames, activeBuses, add);
    menu.addSeparator();
    menu.addItem ("Macro (multiple actions)...", [this]
    {
        juce::Component::SafePointer<HotkeysPanel> safe (this);
        auto panel = std::make_unique<MacroBuilderPanel> (
            stripNames, activeStrips, sceneNames, busNames, activeBuses,
            [safe] (const juce::String& name, std::vector<GlobalHotkeys::MacroStep> steps)
            {
                if (safe == nullptr)
                    return;
                GlobalHotkeys::Binding b;
                b.action = A::Macro;
                b.macroName = name;
                b.macroSteps = std::move (steps);
                safe->capture (std::move (b), -1);
            });
        auto* top = getTopLevelComponent();
        juce::CallOutBox::launchAsynchronously (std::move (panel),
                                                top != nullptr ? top->getLocalArea (&addButton, addButton.getLocalBounds())
                                                               : addButton.getScreenBounds(),
                                                top);
    });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addButton));
}

void HotkeysPanel::capture (GlobalHotkeys::Binding binding, int replaceIndex)
{
    if (capturing)
        hotkeys.cancelCapture();
    capturing = true;
    setNote ("Press the keys for \"" + actionText (binding) + "\" now. Escape cancels.");
    addButton.setEnabled (false);

    juce::Component::SafePointer<HotkeysPanel> safe (this);
    hotkeys.captureNext ([safe, binding, replaceIndex] (GlobalHotkeys::Keys keys) mutable
    {
        if (safe == nullptr)
            return;
        safe->capturing = false;
        safe->addButton.setEnabled (true);

        if (! keys.isValid())
        {
            safe->setNote ("Cancelled.");
            return;
        }

        auto all = safe->hotkeys.getBindings();
        for (int i = 0; i < (int) all.size(); ++i)
            if (i != replaceIndex && all[(size_t) i].keys == keys)
            {
                safe->setNote (GlobalHotkeys::describe (keys) + " is already used for \"" + safe->actionText (all[(size_t) i])
                               + "\". Pick other keys.", true);
                return;
            }

        binding.keys = keys;
        if (juce::isPositiveAndBelow (replaceIndex, (int) all.size()))
            all[(size_t) replaceIndex] = binding;
        else
            all.push_back (binding);

        safe->hotkeys.setBindings (std::move (all));
        safe->hotkeys.save();
        safe->setNote (GlobalHotkeys::describe (keys) + ": " + safe->actionText (binding) + ".");
        safe->rebuild();
    });
}

void HotkeysPanel::setNote (const juce::String& text, bool problem)
{
    note = text;
    noteIsProblem = problem;
    repaint (noteArea);
}

void HotkeysPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.panel);

    g.setColour (t.textDim);
    g.setFont (Theme::ui (13.0f));
    g.drawFittedText ("These work in any app, also while a game is in front. The keys still reach that app, "
                      "so pick combinations it doesn't use (for example with Ctrl+Alt).",
                      helpArea, juce::Justification::topLeft, 3);

    const auto wellBounds = view.getBounds().toFloat().expanded (4.0f);
    g.setColour (t.well);
    g.fillRoundedRectangle (wellBounds, Theme::controlRadius);
    g.setColour (t.line);
    g.drawRoundedRectangle (wellBounds.reduced (0.5f), Theme::controlRadius, 1.0f);

    if (rows.empty())
    {
        g.setColour (t.textDim);
        g.drawFittedText ("No hotkeys yet. Add one for mute, push to talk, Voice Pad snapshots, the soundboard, recording or a scene.",
                          emptyArea, juce::Justification::centred, 2);
    }

    if (note.isNotEmpty())
    {
        if (noteIsProblem)
        {
            g.setColour (t.mute);
            g.fillRect (noteArea.withWidth (3));
        }
        g.setColour (t.text);
        g.drawFittedText (note, noteArea.withTrimmedLeft (noteIsProblem ? 10 : 0), juce::Justification::centredLeft, 2);
    }
}

void HotkeysPanel::resized()
{
    auto r = getLocalBounds().reduced (Theme::s4);
    helpArea = r.removeFromTop (40);
    r.removeFromTop (Theme::s2);

    auto bottom = r.removeFromBottom (32);
    addButton.setBounds (bottom.removeFromLeft (140));
    bottom.removeFromLeft (Theme::s3);
    noteArea = bottom;
    r.removeFromBottom (Theme::s3);

    view.setBounds (r.reduced (4));
    emptyArea = view.getBounds();

    const int rowH = 34;
    const int w = view.getMaximumVisibleWidth();
    list.setSize (w, juce::jmax (1, (int) rows.size() * rowH));
    for (int i = 0; i < (int) rows.size(); ++i)
        rows[(size_t) i]->setBounds (Theme::s2, i * rowH, w - 2 * Theme::s2, rowH);
}
