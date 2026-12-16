#pragma once

#include "ui/ProcessorVisibility.h"
#include "ui/Widgets.h"
#include "ui/Theme.h"

// A single modal callout stays open while the user edits several rows.
class BuiltInControlsPanel final : public juce::Component
{
public:
    using Group = ProcessorVisibility::Group;
    std::function<void (bool bus, int bits, bool hide)> onChange;

    BuiltInControlsPanel (Group strips, Group buses) : groups { strips, buses }
    {
        setTitle ("Built-in controls");
        for (int col = 0; col < 2; ++col)
        {
            const auto scope = juce::String (col ? " on all buses" : " on all strips");
            for (int row = 0; row < rowCount; ++row)
            {
                const auto& control = ProcessorVisibility::controls[row];
                const int bit = col ? control.bus : control.strip;
                if (! bit) continue;
                auto& button = cells[row][col];
                makeLamp (button, "accent");
                button.setClickingTogglesState (false);
                button.setTitle (control.name + scope);
                button.onClick = [this, col, bit] { change (col, bit, (groups[col].anyHidden & bit) == 0); };
                addAndMakeVisible (button);
            }
            for (int action = 0; action < 2; ++action)
            {
                auto& button = actions[col][action];
                button.setButtonText (action ? "Hide all" : "Show all");
                button.setTitle (button.getButtonText() + " controls" + scope);
                makeClickable (button);
                button.onClick = [this, col, action]
                {
                    change (col, col ? ProcessorVisibility::busControls : ProcessorVisibility::stripControls, action != 0);
                };
                addAndMakeVisible (button);
            }
            refresh (col);
        }
        setSize (440, top + rowCount * pitch + 53);
    }

    void resized() override
    {
        for (int col = 0; col < 2; ++col)
        {
            const int x = left + col * column;
            for (int row = 0; row < rowCount; ++row)
                cells[row][col].setBounds (x, top + row * pitch, column - 10, pitch - 5);
            for (int action = 0; action < 2; ++action)
                actions[col][action].setBounds (x + 66 * action, getHeight() - 39, 62, 24);
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        g.fillAll (t.panel);
        g.setColour (t.text);
        g.setFont (Theme::ui (15.0f, true));
        g.drawText ("Built-in controls", 16, 9, 400, 23, juce::Justification::centredLeft);
        g.setFont (Theme::ui (12.0f));
        g.setColour (t.textDim);
        g.drawText ("Hiding controls doesn't change the sound.", 16, 33, 410, 18, juce::Justification::centredLeft);
        g.setFont (Theme::ui (11.5f, true));
        for (int col = 0; col < 2; ++col)
            g.drawText (col ? "All buses" : "All strips", left + col * column, top - 25, column - 10, 20,
                        juce::Justification::centred);
        g.setFont (Theme::ui (12.5f));
        for (int row = 0; row < rowCount; ++row)
        {
            const auto& control = ProcessorVisibility::controls[row];
            const int y = top + row * pitch;
            g.setColour (t.text);
            g.drawText (control.name, 16, y, left - 22, pitch - 5, juce::Justification::centredLeft);
            g.setColour (t.textFaint);
            if (! control.strip || ! control.bus)
                g.drawText ("-", left + (control.strip ? column : 0), y, column - 10, pitch - 5, juce::Justification::centred);
        }
        g.setColour (t.line);
        g.fillRect (16, getHeight() - 49, getWidth() - 32, 1);
    }

private:
    static constexpr int rowCount = (int) std::size (ProcessorVisibility::controls);
    static constexpr int top = 82, pitch = 29, left = 158, column = 138;
    Group groups[2];
    juce::TextButton cells[rowCount][2], actions[2][2];

    void change (int col, int bits, bool hide)
    {
        auto& group = groups[col];
        group.anyHidden = ProcessorVisibility::setHidden (group.anyHidden, bits, hide);
        group.allHidden = ProcessorVisibility::setHidden (group.allHidden, bits, hide);
        refresh (col);
        if (onChange) onChange (col != 0, bits, hide);
    }

    void refresh (int col)
    {
        for (int row = 0; row < rowCount; ++row)
        {
            const auto& control = ProcessorVisibility::controls[row];
            const int bit = col ? control.bus : control.strip;
            if (! bit) continue;
            const bool shown = (groups[col].anyHidden & bit) == 0;
            auto& button = cells[row][col];
            button.setButtonText (shown ? "Shown" : (groups[col].allHidden & bit) ? "Hidden" : "Mixed");
            button.setToggleState (shown, juce::dontSendNotification);
            button.setTooltip (juce::String (shown ? "Hide " : "Show ") + control.name + (col ? " on all buses" : " on all strips"));
        }
    }
};
