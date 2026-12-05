#pragma once

#include <JuceHeader.h>
#include "ui/Theme.h"

// Desk-wide state and hooks shared by strips, buses and the main window, so a strip can light
// up the buses it feeds without knowing where they are. The main window fills in the hooks.
namespace DeskEvents
{
    inline int hoverStrip = -1;   // name plate under the mouse: the buses it feeds light up
    inline int hoverBus   = -1;   // bus plate under the mouse: the strips feeding it light up
    inline int dropBus    = -1;   // bus under a dragged strip: letting go there routes the strip to it

    inline std::function<void()> repaintDesk;
    // A note with an Undo button for a few seconds (undo may be empty).
    inline std::function<void (const juce::String&, std::function<void()> undo)> toast;
    // A value bubble beside a control while it is dragged; empty text hides it.
    inline std::function<void (juce::Component&, const juce::String&)> valueBubble;

    inline void setHover (int strip, int bus)
    {
        if (strip == hoverStrip && bus == hoverBus)
            return;
        hoverStrip = strip;
        hoverBus = bus;
        if (repaintDesk)
            repaintDesk();
    }

    inline void setDropBus (int bus)
    {
        if (bus == dropBus)
            return;
        dropBus = bus;
        if (repaintDesk)
            repaintDesk();
    }

    inline void showToast (const juce::String& text, std::function<void()> undo = {})
    {
        if (toast)
            toast (text, std::move (undo));
    }

    // Smooth collapse: remember where a column's controls are, change the layout, then
    // slide them from there to their new places (ones that appear fade in).
    struct LayoutSnapshot
    {
        std::vector<std::pair<juce::Component::SafePointer<juce::Component>, juce::Rectangle<int>>> items;

        void add (juce::Component& parent)
        {
            for (auto* c : parent.getChildren())
                items.push_back ({ c, c->isVisible() ? c->getBounds() : juce::Rectangle<int>() });
        }

        void slide() const
        {
            auto& animator = juce::Desktop::getInstance().getAnimator();
            for (auto& [c, from] : items)
            {
                if (c == nullptr || ! c->isShowing())
                    continue;
                const auto to = c->getBounds();
                if (to.isEmpty() || from == to)
                    continue;
                if (from.isEmpty())
                {
                    c->setAlpha (0.0f);
                    animator.animateComponent (c, to, 1.0f, 170, false, 1.0, 0.4);
                }
                else
                {
                    c->setBounds (from);
                    animator.animateComponent (c, to, 1.0f, 170, false, 1.0, 0.4);
                }
            }
        }
    };

    // The glow on a column that a hovered plate is routed to (strong: a dragged strip is over it).
    inline void drawGlow (juce::Graphics& g, juce::Rectangle<float> r, bool strong)
    {
        const auto accent = Theme::p().accent;
        g.setColour (accent.withAlpha (strong ? 0.16f : 0.07f));
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (accent.withAlpha (strong ? 1.0f : 0.7f));
        g.drawRoundedRectangle (r.reduced (1.0f), 6.0f, strong ? 2.5f : 1.5f);
    }
}
