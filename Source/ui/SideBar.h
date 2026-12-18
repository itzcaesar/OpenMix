#pragma once

#include <JuceHeader.h>
#include "ui/Theme.h"
#include "app/AppSettings.h"

// The sidebar on the right of the desk: titled sections stacked top to bottom. Click a title
// to collapse it, drag a title to move the section, right-click a title to pick which sections
// show, and drag the left edge to make the sidebar wider. The sidebar as a whole is toggled from
// the header (Sidebar key, Ctrl+B or View > Sidebar). Sections are owned elsewhere, only shown here.
// Order, collapsed and shown sections and the width are remembered (AppSettings).
class SideBar : public juce::Component
{
public:
    static int width()
    {
        const int saved = AppSettings::get().floatingValue ("sidebar_width").getIntValue();
        return saved > 0 ? juce::jlimit (minW, maxW, saved) : 300;
    }
    static constexpr int titleH = 26, minW = 240, maxW = 560, edgeW = 4, pad = 10;

    std::function<void()> onLayoutChanged;   // width or content height changed: the window lays out again

    // heightFor (width) gives the section's height; 0 or less = a fixed 160.
    void addSection (const juce::String& id, const juce::String& title, juce::Component& c,
                     std::function<int (int)> heightFor, bool shownByDefault)
    {
        Section s { id, title, &c, std::move (heightFor), {} };
        const auto shown = list ("sidebar_shown");
        s.shown = shown.isEmpty() ? shownByDefault : shown.contains (id);
        s.collapsed = list ("sidebar_collapsed").contains (id);
        sections.push_back (std::move (s));
        addChildComponent (c);
        c.setVisible (sections.back().shown && ! sections.back().collapsed);

        // The saved order, sections not in it at the end.
        const auto order = list ("sidebar_order");
        std::stable_sort (sections.begin(), sections.end(), [&order] (const Section& a, const Section& b)
        {
            const int ia = order.indexOf (a.id), ib = order.indexOf (b.id);
            return (ia < 0 ? 1000 : ia) < (ib < 0 ? 1000 : ib);
        });
    }

    bool isShown (const juce::String& id) const
    {
        for (auto& s : sections)
            if (s.id == id)
                return s.shown;
        return false;
    }

    void setShown (const juce::String& id, bool shown)
    {
        for (auto& s : sections)
            if (s.id == id)
            {
                s.shown = shown;
                if (shown)
                    s.collapsed = false;
            }
        changed();
    }

    // Each section with its title and whether it shows, for menus.
    std::vector<std::pair<juce::String, juce::String>> sectionList() const
    {
        std::vector<std::pair<juce::String, juce::String>> out;
        for (auto& s : sections)
            out.push_back ({ s.id, s.title });
        return out;
    }

    // The height all shown sections need at this width (the sidebar scrolls past the window).
    int contentHeight (int w) const
    {
        int h = 2 * pad;
        const int inner = w - edgeW - 2 * pad;
        for (auto& s : sections)
            if (s.shown)
                h += titleH + (s.collapsed ? 0 : bodyHeight (s, inner)) + Theme::s2;
        return juce::jmax (h, 80);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();   // the panel behind is SidebarFrame's
        bool any = false;
        for (auto& s : sections)
        {
            if (! s.shown)
                continue;
            any = true;
            auto r = s.title_;
            const bool hover = &s == hovered;
            if (hover || &s == dragging)
            {
                g.setColour (t.text.withAlpha (t.dark ? 0.07f : 0.05f));
                g.fillRoundedRectangle (r.toFloat(), 3.0f);
            }
            // Chevron, then the title.
            const auto chev = r.removeFromLeft (14).toFloat().withSizeKeepingCentre (6.0f, 6.0f);
            juce::Path p;
            if (s.collapsed)
            {
                p.startNewSubPath (chev.getX() + 1.5f, chev.getY());
                p.lineTo (chev.getRight() - 1.0f, chev.getCentreY());
                p.lineTo (chev.getX() + 1.5f, chev.getBottom());
            }
            else
            {
                p.startNewSubPath (chev.getX(), chev.getY() + 1.5f);
                p.lineTo (chev.getCentreX(), chev.getBottom() - 1.0f);
                p.lineTo (chev.getRight(), chev.getY() + 1.5f);
            }
            g.setColour (hover ? t.text : t.textDim);
            g.strokePath (p, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            r.removeFromLeft (4);
            Theme::drawLegend (g, s.title, r);
        }
        if (dropY >= 0)
        {
            g.setColour (t.accent);
            g.fillRect (0, dropY - 1, getWidth(), 2);
        }
        if (! any)
        {
            g.setColour (t.textFaint);
            g.setFont (Theme::ui (12.0f));
            g.drawFittedText ("Nothing in the sidebar. Right-click here to pick what shows.",
                              getLocalBounds().reduced (Theme::s3), juce::Justification::centredTop, 3);
        }
        // The left edge is a handle for the width: lit while the mouse is on it.
        if (edgeHover || resizing)
        {
            g.setColour (t.accent.withAlpha (0.7f));
            g.fillRect (1, 0, 2, getHeight());
        }
        // A line between sections.
        g.setColour (t.line);
        for (auto& s : sections)
            if (s.shown && s.title_.getY() > pad)
                g.fillRect (edgeW + pad, s.title_.getY() - Theme::s2 / 2 - 1, getWidth() - edgeW - 2 * pad, 1);
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedLeft (edgeW).reduced (pad, pad);
        for (auto& s : sections)
        {
            s.comp->setVisible (s.shown && ! s.collapsed);
            if (! s.shown)
            {
                s.title_ = {};
                continue;
            }
            s.title_ = r.removeFromTop (titleH);
            if (! s.collapsed)
                s.comp->setBounds (r.removeFromTop (bodyHeight (s, r.getWidth())));
            r.removeFromTop (Theme::s2);
        }
        repaint();
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const bool edge = e.x < edgeW;
        Section* h = edge ? nullptr : titleAt (e.y);
        if (edge != edgeHover || h != hovered)
        {
            edgeHover = edge;
            hovered = h;
            setMouseCursor (edge ? juce::MouseCursor::LeftRightResizeCursor
                                 : h != nullptr ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        edgeHover = false;
        hovered = nullptr;
        repaint();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        resizing = e.x < edgeW;
        widthAtDown = width();
        dragging = resizing ? nullptr : titleAt (e.y);
        if (e.mods.isPopupMenu())
        {
            showMenu();
            dragging = nullptr;
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (resizing)
        {
            // Dragging left makes it wider.
            const int w = juce::jlimit (minW, maxW, widthAtDown - e.getDistanceFromDragStartX());
            if (w != width())
            {
                AppSettings::get().setFloatingValue ("sidebar_width", juce::String (w));
                if (onLayoutChanged)
                    onLayoutChanged();
            }
            return;
        }
        if (dragging == nullptr || std::abs (e.getDistanceFromDragStartY()) < 5)
            return;
        dropY = dropLineFor (e.y);
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (resizing)
        {
            resizing = false;
            return;
        }
        auto* s = dragging;
        dragging = nullptr;
        if (s == nullptr || e.mods.isPopupMenu())
            return;
        if (dropY >= 0)
        {
            // Moved: it goes before the first shown section whose title is below the drop line.
            dropY = -1;
            const auto id = s->id;
            const int y = e.y;
            Section moved = *s;
            sections.erase (sections.begin() + (s - sections.data()));
            auto at = std::find_if (sections.begin(), sections.end(),
                                    [y] (const Section& o) { return o.shown && o.title_.getCentreY() > y; });
            sections.insert (at, moved);
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
            changed();
            return;
        }
        if (s->title_.contains (e.getPosition()))
        {
            s->collapsed = ! s->collapsed;
            changed();
        }
    }

private:
    struct Section
    {
        juce::String id, title;
        juce::Component* comp;
        std::function<int (int)> heightFor;
        juce::Rectangle<int> title_;
        bool shown = true, collapsed = false;
    };

    static juce::StringArray list (const juce::String& key)
    {
        return juce::StringArray::fromTokens (AppSettings::get().floatingValue (key), ",", {});
    }

    static int bodyHeight (const Section& s, int w)
    {
        const int h = s.heightFor ? s.heightFor (w) : 0;
        return h > 0 ? h : 160;
    }

    Section* titleAt (int y)
    {
        for (auto& s : sections)
            if (s.shown && y >= s.title_.getY() && y < s.title_.getBottom())
                return &s;
        return nullptr;
    }

    int dropLineFor (int y) const
    {
        int line = 0;
        for (auto& s : sections)
            if (s.shown)
            {
                if (s.title_.getCentreY() > y)
                    return s.title_.getY();
                line = getHeight();
            }
        return juce::jmin (line, getHeight() - 2);
    }

    void changed()
    {
        juce::StringArray order, shown, collapsed;
        for (auto& s : sections)
        {
            order.add (s.id);
            if (s.shown)     shown.add (s.id);
            if (s.collapsed) collapsed.add (s.id);
        }
        AppSettings::get().setFloatingValue ("sidebar_order", order.joinIntoString (","));
        AppSettings::get().setFloatingValue ("sidebar_shown", shown.isEmpty() ? juce::String ("none") : shown.joinIntoString (","));
        AppSettings::get().setFloatingValue ("sidebar_collapsed", collapsed.joinIntoString (","));
        hovered = dragging = nullptr;
        resized();
        if (onLayoutChanged)
            onLayoutChanged();
    }

    void showMenu()
    {
        juce::PopupMenu menu;
        menu.addSectionHeader ("Show in the sidebar");
        for (auto& s : sections)
        {
            const auto id = s.id;
            menu.addItem (s.title, true, s.shown, [this, id] { setShown (id, ! isShown (id)); });
        }
        menu.addSeparator();
        menu.addItem ("Expand all", [this] { for (auto& s : sections) s.collapsed = false; changed(); });
        menu.addItem ("Collapse all", [this] { for (auto& s : sections) s.collapsed = true; changed(); });
        menu.addItem ("Default width", [this]
        {
            AppSettings::get().setFloatingValue ("sidebar_width", {});
            if (onLayoutChanged)
                onLayoutChanged();
        });
        menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition());
    }

    std::vector<Section> sections;
    Section* hovered = nullptr;
    Section* dragging = nullptr;
    bool resizing = false, edgeHover = false;
    int widthAtDown = 0, dropY = -1;
};

// The sidebar's tabbed frame: floats clear of the window's edges with a pinned top tab bar
// ("Soundboard" | "Media Player"), scrolling body for Soundboard/utility sections on Tab 0,
// full-height Media Player workspace on Tab 1, and optional mini now-playing bar when on Tab 0.
class SidebarFrame : public juce::Component,
                     public juce::DragAndDropContainer,
                     public juce::DragAndDropTarget
{
public:
    static constexpr float radius = 8.0f;
    static constexpr int tabBarH = 30;
    static constexpr int miniBarH = 44;

    std::function<void (int)> onTabChanged;
    std::function<void()> onWidthChanged;
    std::function<bool()> isMediaPlayingFn;

    SidebarFrame()
    {
        addAndMakeVisible (viewport);
        for (int i = 0; i < 2; ++i)
        {
            auto& btn = tabButtons[(size_t) i];
            btn.setButtonText (i == 0 ? "Soundboard" : "Media Player");
            btn.setClickingTogglesState (false);
            btn.setMouseCursor (juce::MouseCursor::PointingHandCursor);
            btn.onClick = [this, i] { setActiveTab (i); };
            addAndMakeVisible (btn);
        }
    }

    void setViewedComponent (juce::Component* comp, bool del) { viewport.setViewedComponent (comp, del); }
    void setScrollBarsShown (bool v, bool h, bool wheelV = true, bool wheelH = false) { viewport.setScrollBarsShown (v, h, wheelV, wheelH); }
    void setScrollBarThickness (int t) { viewport.setScrollBarThickness (t); }
    int getScrollBarThickness() const { return viewport.getScrollBarThickness(); }
    int scrollPosition() const { return viewport.getViewPositionY(); }
    void restoreScroll (int y) { viewport.setViewPosition (0, y); }

    void setMediaContent (juce::Component* media, juce::Component* mini)
    {
        mediaContent = media;
        miniBar = mini;
        if (mediaContent != nullptr) addChildComponent (mediaContent);
        if (miniBar != nullptr)      addChildComponent (miniBar);
        updateVisibility();
        resized();
    }

    void setActiveTab (int tab)
    {
        const int clamped = juce::jlimit (0, 1, tab);
        if (activeTabIndex != clamped)
        {
            activeTabIndex = clamped;
            updateVisibility();
            resized();
            repaint();
            if (onTabChanged)
                onTabChanged (activeTabIndex);
        }
    }

    int activeTab() const noexcept { return activeTabIndex; }

    int viewportAvailableHeight (int frameHeight) const noexcept
    {
        int h = frameHeight - tabBarH - 6;
        if (activeTabIndex == 0 && miniBar != nullptr && showMiniBar)
            h -= (miniBarH + 6);
        return juce::jmax (80, h);
    }

    void setShowMiniBar (bool show)
    {
        if (showMiniBar == show) return;
        showMiniBar = show;
        updateVisibility();
        resized();
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (tabBarH).reduced (8, 4);
        const int half = (top.getWidth() - 4) / 2;
        tabButtons[0].setBounds (top.removeFromLeft (half));
        top.removeFromLeft (4);
        tabButtons[1].setBounds (top);

        if (activeTabIndex == 0)
        {
            if (miniBar != nullptr && showMiniBar)
            {
                auto mb = r.removeFromBottom (miniBarH + 6).reduced (8, 0).withTrimmedBottom (6);
                miniBar->setBounds (mb);
            }
            viewport.setBounds (r);
        }
        else if (mediaContent != nullptr)
        {
            mediaContent->setBounds (r.withTrimmedLeft (SideBar::edgeW).reduced (SideBar::pad, 6));
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = Theme::p();
        g.setColour (t.panel);
        g.fillRoundedRectangle (getLocalBounds().toFloat(), radius);

        g.setColour (t.line);
        g.fillRect (8, tabBarH - 1, getWidth() - 16, 1);

        for (int i = 0; i < 2; ++i)
        {
            const bool active = (i == activeTabIndex);
            auto b = tabButtons[(size_t) i].getBounds().toFloat();
            g.setColour (active ? t.accent : t.selBg);
            g.fillRoundedRectangle (b, 4.0f);
            g.setColour (active ? t.accentEdge : t.line);
            g.drawRoundedRectangle (b.reduced (0.5f), 4.0f, 1.0f);

            g.setColour (active ? t.onAccent : t.textDim);
            g.setFont (Theme::ui (11.5f, active));
            g.drawText (tabButtons[(size_t) i].getButtonText(), b, juce::Justification::centred);

            if (i == 1 && ! active && isMediaPlayingFn && isMediaPlayingFn())
            {
                g.setColour (t.accent);
                g.fillEllipse (b.getRight() - 10.0f, b.getCentreY() - 3.0f, 6.0f, 6.0f);
            }
        }

        if (edgeHover || resizingEdge)
        {
            g.setColour (t.accent.withAlpha (0.7f));
            g.fillRect (1, 0, 2, getHeight());
        }
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        g.setColour (Theme::p().line);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), radius, 1.0f);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const bool edge = e.x < SideBar::edgeW + 2;
        if (edge != edgeHover)
        {
            edgeHover = edge;
            setMouseCursor (edge ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::NormalCursor);
            repaint();
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (edgeHover) { edgeHover = false; setMouseCursor (juce::MouseCursor::NormalCursor); repaint(); }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        resizingEdge = e.x < SideBar::edgeW + 2;
        widthAtDown = SideBar::width();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! resizingEdge) return;
        const int w = juce::jlimit (SideBar::minW, SideBar::maxW, widthAtDown - e.getDistanceFromDragStartX());
        if (w != SideBar::width())
        {
            AppSettings::get().setFloatingValue ("sidebar_width", juce::String (w));
            if (onWidthChanged)
                onWidthChanged();
        }
    }

    void mouseUp (const juce::MouseEvent&) override { resizingEdge = false; }

    bool isInterestedInDragSource (const SourceDetails& d) override
    {
        return d.description.toString().startsWith ("omx_track:");
    }

    void itemDragMove (const SourceDetails& d) override
    {
        if (activeTabIndex == 1 && tabButtons[0].getBounds().contains (d.localPosition))
            setActiveTab (0);
    }

    void itemDropped (const SourceDetails&) override {}

private:
    class TabButton : public juce::TextButton
    {
    public:
        void paintButton (juce::Graphics&, bool, bool) override {}   // drawn by SidebarFrame cleanly
    };

    void updateVisibility()
    {
        viewport.setVisible (activeTabIndex == 0);
        if (mediaContent != nullptr) mediaContent->setVisible (activeTabIndex == 1);
        if (miniBar != nullptr)      miniBar->setVisible (activeTabIndex == 0 && showMiniBar);
    }

    juce::Viewport viewport;
    std::array<TabButton, 2> tabButtons;
    juce::Component* mediaContent = nullptr;
    juce::Component* miniBar = nullptr;
    int activeTabIndex = 0;
    bool showMiniBar = false;
    bool edgeHover = false, resizingEdge = false;
    int widthAtDown = 0;
};
