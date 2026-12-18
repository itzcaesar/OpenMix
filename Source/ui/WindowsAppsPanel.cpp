#include "ui/WindowsAppsPanel.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "ui/DeskEvents.h"
#include "app/AppSettings.h"
#include "engine/MixerEngine.h"
#include "engine/AppCapture.h"

juce::PopupMenu appOutputMenu (MixerEngine& engine, int index, std::function<void()> changed)
{
    const auto& strip = engine.getStrip (index);
    const auto own = engine.getOwnOutputDeviceNames();
    auto route = [&engine, index, changed] (juce::String id, juce::String name)
    {
        juce::String error;
        if (! engine.setStripAppOutput (index, id, name, error))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                    "Couldn't move Windows audio", error);
        if (changed) changed();
    };

    juce::PopupMenu menu;
    for (const auto& app : strip.getApps())
        if (app->isolationChanged)
            menu.addItem ("Restore " + app->exe + " to " + strip.appOutputDeviceName,
                          ! strip.editLocked (ControlLocks::Device), false,
                          [&engine, index, exe = app->exe, id = strip.appOutputDeviceId]
                          {
                              if (! AppSettings::get().lockControls())
                                  DeskEvents::showToast (engine.repairIsolation (index, exe, id));
                          });
    menu.addItem ("Use Windows default output", true, strip.appOutputDeviceId.isEmpty(),
                  [route] { route ({}, {}); });
    menu.addSectionHeader ("Isolate direct audio from all apps on this strip");
    for (const auto& d : listRenderDevices())
    {
        const juce::String id (d.id.c_str()), name (d.name.c_str());
        const bool used = own.contains (name);
        const bool captured = engine.isRenderDeviceCapturedOnOtherStrip (index, id, name);
        const auto label = used ? name + "  (OpenMix outputs here: won't isolate)"
                         : captured ? name + "  (captured on another strip: would mix there)" : name;
        menu.addItem (label, ! used, strip.appOutputDeviceId == id, [route, id, name] { route (id, name); });
    }
    return menu;
}

namespace
{
    constexpr int rowHeight = 52;

    class AppRow final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        AppRow (ChannelStrip& s, const juce::String& name, std::function<void()> onRemove)
            : exe (name), strip (s)
        {
            setTooltip (exe);
            level.setTitle (exe + " volume");
            level.setTooltip ("Double-click for 0 dB. Right-click to enter a level.");
            level.setSliderStyle (juce::Slider::LinearHorizontal);
            level.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
            level.setRange (-60.0, 12.0, 0.1);
            level.setSkewFactorFromMidPoint (-12.0);
            level.setDoubleClickReturnValue (true, 0.0);
            level.setTextValueSuffix (" dB");
            level.snapHome = true;
            level.setWantsKeyboardFocus (true);
            makeClickable (level);
            level.onValueChange = [this]
            {
                if (auto* app = strip.findApp (exe)) app->gainDb.store ((float) level.getValue());
                repaint();
            };
            makeLamp (mute, "mute");
            mute.setTitle ("Mute " + exe);
            mute.setTooltip ("Mute only " + exe + " in this mix.");
            mute.onClick = [this]
            {
                if (auto* app = strip.findApp (exe)) app->mute.store (mute.getToggleState());
                repaint();
            };
            makeButtonVariant (remove, "subtle");
            remove.setTitle ("Remove " + exe);
            remove.setTooltip ("Remove " + exe + " from this strip.");
            remove.onClick = std::move (onRemove);
            addAndMakeVisible (level);
            addAndMakeVisible (mute);
            addAndMakeVisible (remove);
        }

        void sync (const ChannelStrip::AppInput& app, int overlap, const MixerEngine::BusOutputs& outputs)
        {
            if (! level.isMouseButtonDown()) level.setValue (app.gainDb.load(), juce::dontSendNotification);
            mute.setToggleState (app.mute.load(), juce::dontSendNotification);
            if (overlap >= 0)
            {
                status = "APP 2X on " + juce::String (kBusNames[overlap]);
                setTooltip (exe + " and " + kBusNames[overlap] + " both play to " + outputs[(size_t) overlap]);
            }
            else if (app.isolationChanged)
            {
                status = "Output changed";
                setTooltip (exe + " plays on " + app.otherOutput + ". Choose Isolate > Restore.");
            }
            else
            {
                status = app.capture() == nullptr ? "Waiting for app" : app.routeFailed ? "Isolation failed" : "Connected";
                setTooltip (exe);
            }
            repaint();
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced (0, 12);
            remove.setBounds (area.removeFromRight (62));
            area.removeFromRight (6);
            mute.setBounds (area.removeFromRight (52));
            area.removeFromRight (66);
            level.setBounds (area.withTrimmedLeft (138));
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.setColour (t.line);
            g.drawHorizontalLine (0, 0.0f, (float) getWidth());
            g.setColour (t.text);
            g.setFont (Fonts::ui (14.0f, true));
            g.drawText (exe.dropLastCharacters (exe.endsWithIgnoreCase (".exe") ? 4 : 0),
                        0, 7, 132, 20, juce::Justification::centredLeft);
            g.setFont (Fonts::ui (12.0f));
            g.setColour (t.textDim);
            g.drawText (status, 0, 26, 132, 17, juce::Justification::centredLeft);
            g.setFont (Fonts::mono (12.0f));
            g.setColour (mute.getToggleState() ? t.textFaint : t.text);
            const auto db = level.getValue();
            g.drawText (db <= -60.0 ? "-inf dB" : juce::String (db, 1) + " dB",
                        level.getRight(), 0, 58, getHeight(), juce::Justification::centredRight);
        }

        const juce::String exe;

    private:
        ChannelStrip& strip;
        juce::String status;
        DbSlider level;
        juce::TextButton mute { "Mute" }, remove { "Remove" };
    };

    class WindowsAppsPanel final : public juce::Component, private juce::Timer
    {
    public:
        WindowsAppsPanel (MixerEngine& e, int s, std::function<void()> callback)
            : engine (e), index (s), strip (engine.getStrip (s)), changed (std::move (callback))
        {
            setTitle ("Windows apps on " + engine.getStripName (index));
            makeButtonVariant (add, "primary");
            add.onClick = [this] { chooseApp(); };
            addAndMakeVisible (add);
            makeClickable (isolate);
            isolate.onClick = [this]
            {
                appOutputMenu (engine, index, changed).showMenuAsync (juce::PopupMenu::Options().withTargetComponent (isolate));
            };
            addAndMakeVisible (isolate);
            viewport.setViewedComponent (&list, false);
            viewport.setScrollBarsShown (true, false);
            addAndMakeVisible (viewport);
            timerCallback();
            startTimerHz (5);
        }

        void resized() override
        {
            add.setBounds (getWidth() - 111, 13, 97, 29);
            isolate.setBounds (getWidth() - 111, getHeight() - 40, 97, 28);
            viewport.setBounds (14, 55, getWidth() - 28, getHeight() - 107);
            const int height = rows.size() * rowHeight;
            const int width = viewport.getWidth() - (height > viewport.getHeight() ? viewport.getScrollBarThickness() + 4 : 0);
            list.setSize (width, height);
            for (int i = 0; i < rows.size(); ++i)
                rows[i]->setBounds (0, rowHeight * i, width, rowHeight);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            g.fillAll (t.panel);
            g.setColour (t.text);
            g.setFont (Fonts::ui (17.0f, true));
            g.drawText ("Windows apps", 14, 8, 205, 22, juce::Justification::centredLeft);
            g.setFont (Fonts::ui (12.5f));
            g.setColour (t.textDim);
            g.drawText (engine.getStripName (index) + "  /  Shared effects and fader", 14, 30, getWidth() - 140, 17,
                        juce::Justification::centredLeft);
            if (rows.isEmpty())
            {
                const bool replace = (SourceType) strip.sourceType.load() != SourceType::None;
                g.setFont (Fonts::ui (14.0f));
                g.drawText (replace ? "Adding an app replaces the current input." : "Choose Add app to start mixing.",
                            viewport.getBounds(), juce::Justification::centred);
            }
            g.setColour (t.line);
            g.drawHorizontalLine (getHeight() - 52, 14.0f, (float) getWidth() - 14.0f);
            g.setColour (t.textDim);
            g.setFont (Fonts::ui (13.0f));
            const auto info = rows.isEmpty() ? juce::String ("Apps reconnect automatically when they reopen.")
                            : overlapMessage.isNotEmpty() ? overlapMessage
                            : strip.appOutputDeviceId.isEmpty() ? juce::String ("Direct output follows Windows settings.")
                            : "Isolation output: " + strip.appOutputDeviceName;
            g.drawText (info, 14, getHeight() - 52, getWidth() - (rows.isEmpty() ? 28 : 136), 52, juce::Justification::centredLeft);
        }

    private:
        void chooseApp()
        {
            juce::PopupMenu menu;
            auto safe = juce::Component::SafePointer<WindowsAppsPanel> (this);
            const auto names = listRunningWindowExes();
            if (names.empty()) menu.addItem ("Open an app and play sound, then try again.", false, false, nullptr);
            for (const auto& name : names)
            {
                const juce::String exe (name.c_str());
                const bool assigned = strip.findApp (exe) != nullptr;
                menu.addItem (exe, ! assigned, assigned, [safe, exe]
                {
                    if (safe == nullptr || ! safe->strip.active.load()) return;
                    juce::String error;
                    if (! safe->engine.addStripApp (safe->index, exe, error))
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't add " + exe, error);
                    safe->timerCallback();
                    safe->viewport.setViewPosition (0, safe->list.getHeight());
                    if (safe->changed) safe->changed();
                });
            }
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (add));
        }

        void timerCallback() override
        {
            const auto& apps = strip.getApps();
            if (getWidth() == 0 || (size_t) rows.size() != apps.size()
                || ! std::equal (apps.begin(), apps.end(), rows.begin(), [] (const auto& app, const auto* row) { return app->exe == row->exe; }))
            {
                rows.clear();
                for (const auto& app : apps)
                {
                    const auto exe = app->exe;
                    auto* row = rows.add (new AppRow (strip, exe, [this, exe]
                    {
                        engine.removeStripApp (index, exe);
                        if (changed) changed();
                        // Rebuild on the next timer tick, after this button callback returns.
                    }));
                    list.addAndMakeVisible (row);
                }
                isolate.setVisible (! rows.isEmpty());
                setSize (492, 107 + juce::jlimit (2, 5, rows.size()) * rowHeight);
                resized();
            }
            const auto outputs = engine.liveBusOutputs();
            overlapMessage.clear();
            for (int i = 0; i < rows.size(); ++i)
            {
                const auto& app = *apps[(size_t) i];
                const int b = engine.appPlaybackOverlap (index, app, outputs);
                rows[i]->sync (app, b, outputs);
                if (b >= 0 && overlapMessage.isEmpty())
                    overlapMessage = "Windows and " + juce::String (kBusNames[b]) + " both play to " + outputs[(size_t) b];
            }
            for (const auto& app : apps)
                if (app->isolationChanged)
                {
                    overlapMessage = app->exe + " changed output. Choose Isolate > Restore.";
                    break;
                }
            isolate.setTooltip (overlapMessage);
            repaint();
        }

        MixerEngine& engine;
        int index;
        ChannelStrip& strip;
        std::function<void()> changed;
        juce::String overlapMessage;
        juce::TextButton add { "+ Add app" }, isolate { "Isolate..." };
        juce::Component list;
        juce::Viewport viewport;
        juce::OwnedArray<AppRow> rows;
    };
}

std::unique_ptr<juce::Component> makeWindowsAppsPanel (MixerEngine& engine, int strip, std::function<void()> changed)
{
    return std::make_unique<WindowsAppsPanel> (engine, strip, std::move (changed));
}
