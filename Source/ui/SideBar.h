#pragma once

#include <JuceHeader.h>
#include "ui/Theme.h"

// The sidebar on the right of the desk: titled sections stacked top to bottom (the soundboard
// for now). Each section keeps its own on/off; the sidebar as a whole is toggled from the header
// (Sidebar key, Ctrl+B or View > Sidebar). Sections are owned elsewhere, only shown here.
class SideBar : public juce::Component
{
public:
    static int width() { return Theme::isCompact() ? 280 : 300; }
    static constexpr int titleH = 26;   // the same height as the desk's legend row, so they line up

    // heightFor (width) gives the section's height; 0 or less fills what is left.
    void addSection (const juce::String& title, juce::Component& c, std::function<int (int)> heightFor = {})
    {
        sections.push_back ({ title, &c, std::move (heightFor), {} });
        addChildComponent (c);
    }

    // The height all visible sections need at this width (the sidebar scrolls past the window).
    int contentHeight (int w) const
    {
        int h = 0;
        for (auto& s : sections)
            if (s.comp->isVisible())
                h += titleH + juce::jmax (120, s.heightFor ? s.heightFor (w) : 0) + Theme::s3;
        return h;
    }

    void paint (juce::Graphics& g) override
    {
        bool any = false;
        for (auto& s : sections)
            if (s.comp->isVisible())
            {
                any = true;
                Theme::drawLegend (g, s.title, s.legend);
            }
        if (! any)
        {
            g.setColour (Theme::p().textFaint);
            g.setFont (Theme::ui (12.0f));
            g.drawFittedText ("Nothing in the sidebar. Turn on View > Soundboard.",
                              getLocalBounds().withTrimmedTop (titleH).reduced (Theme::s3), juce::Justification::centredTop, 3);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        for (auto& s : sections)
        {
            if (! s.comp->isVisible())
            {
                s.legend = {};
                continue;
            }
            s.legend = r.removeFromTop (titleH);
            const int h = s.heightFor ? s.heightFor (r.getWidth()) : 0;
            s.comp->setBounds (h > 0 ? r.removeFromTop (juce::jmin (h, r.getHeight())) : r);
            r.removeFromTop (Theme::s3);
        }
        repaint();
    }

private:
    struct Section
    {
        juce::String title;
        juce::Component* comp;
        std::function<int (int)> heightFor;
        juce::Rectangle<int> legend;
    };
    std::vector<Section> sections;
};
