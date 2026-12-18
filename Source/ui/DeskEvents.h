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
    inline std::function<void (int, int)> inspect;
    inline unsigned litStrips = 0, litBuses = 0;
    // A note with an Undo button for a few seconds (undo may be empty).
    inline std::function<void (const juce::String&, std::function<void()> undo)> toast;
    // A value bubble beside a control while it is dragged; empty text hides it.
    inline std::function<void (juce::Component&, const juce::String&)> valueBubble;

    inline juce::Component::SafePointer<juce::Component> hoverPlate;   // the name plate being hovered

    inline void setHover (int strip, int bus, juce::Component* plate = nullptr)
    {
        hoverPlate = plate;
        if (strip == hoverStrip && bus == hoverBus)
            return;
        hoverStrip = strip;
        hoverBus = bus;
        if (repaintDesk)
            repaintDesk();
    }

    // Called on the main window's timer: a plate the mouse has left (a missed exit event, a
    // drag, a menu) stops lighting up the desk.
    inline void checkHover()
    {
        if ((hoverStrip >= 0 || hoverBus >= 0) && (hoverPlate == nullptr || ! hoverPlate->isMouseOver (true)))
            setHover (-1, -1);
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

    // Routing highlights, in the signal green so they never read as a selection (amber):
    //   Source - the hovered column
    //   Target - a column it is routed to / from
    //   Drop   - the bus a dragged strip would be sent to
    enum class Glow { Source, Target, Drop };
    inline void drawGlow (juce::Graphics& g, juce::Rectangle<float> r, Glow kind)
    {
        const auto c = Theme::p().meterLow;
        r = r.reduced (3.0f);   // inside a selection outline, so both show
        const float fill = kind == Glow::Target ? 0.06f : 0.12f;
        g.setColour (c.withAlpha (fill));
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (c.withAlpha (kind == Glow::Target ? 0.65f : 1.0f));
        if (kind == Glow::Target)
        {
            juce::Path p, dashed;
            p.addRoundedRectangle (r.reduced (0.75f), 5.0f);
            const float dashes[] = { 5.0f, 3.0f };
            juce::PathStrokeType (1.5f).createDashedStroke (dashed, p, dashes, 2);
            g.fillPath (dashed);
        }
        else
        {
            g.drawRoundedRectangle (r.reduced (1.0f), 5.0f, kind == Glow::Drop ? 2.5f : 2.0f);
        }
    }
}
