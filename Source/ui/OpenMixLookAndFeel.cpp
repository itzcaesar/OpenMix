#include "ui/OpenMixLookAndFeel.h"
#include "ui/Theme.h"
#include "app/AppSettings.h"
#include "ui/Widgets.h"

OpenMixLookAndFeel::OpenMixLookAndFeel()
{
    applyPalette();
}

juce::Typeface::Ptr OpenMixLookAndFeel::getTypefaceForFont (const juce::Font& font)
{
    if (auto tf = Fonts::defaultTypefaceFor (font))
        return tf;
    return LookAndFeel_V4::getTypefaceForFont (font);
}

void OpenMixLookAndFeel::applyPalette()
{
    const auto& t = Theme::p();

    setColourScheme ({ t.window, t.panel, t.panel, t.controlEdge, t.text, t.text, t.text, t.raised, t.text });

    setColour (juce::ResizableWindow::backgroundColourId, t.window);
    setColour (juce::DocumentWindow::textColourId, t.text);

    setColour (juce::TextButton::buttonColourId, t.raised);
    setColour (juce::TextButton::buttonOnColourId, t.raised);
    setColour (juce::TextButton::textColourOffId, t.text);
    setColour (juce::TextButton::textColourOnId, t.text);

    setColour (juce::Slider::thumbColourId, t.raised);
    setColour (juce::Slider::trackColourId, t.textDim);
    setColour (juce::Slider::backgroundColourId, t.well);
    setColour (juce::Slider::rotarySliderFillColourId, t.text);
    setColour (juce::Slider::rotarySliderOutlineColourId, t.controlEdge);
    setColour (juce::Slider::textBoxTextColourId, t.textDim);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxHighlightColourId, t.text.withAlpha (0.25f));

    setColour (juce::Label::textColourId, t.text);
    setColour (juce::Label::textWhenEditingColourId, t.text);
    setColour (juce::Label::backgroundWhenEditingColourId, t.selBg);
    setColour (juce::Label::outlineWhenEditingColourId, t.focus);
    setColour (juce::TextEditor::backgroundColourId, t.selBg);
    setColour (juce::TextEditor::textColourId, t.text);
    setColour (juce::TextEditor::outlineColourId, t.line.interpolatedWith (t.controlEdge, t.dark ? 0.36f : 0.45f));
    setColour (juce::TextEditor::focusedOutlineColourId, t.focus);
    setColour (juce::TextEditor::highlightColourId, t.text.withAlpha (0.25f));
    setColour (juce::TextEditor::highlightedTextColourId, t.text);
    setColour (juce::CaretComponent::caretColourId, t.text);

    setColour (juce::PopupMenu::backgroundColourId, t.raised);
    setColour (juce::PopupMenu::textColourId, t.text);
    setColour (juce::PopupMenu::headerTextColourId, t.textFaint);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, t.text.withAlpha (t.dark ? 0.14f : 0.10f));
    setColour (juce::PopupMenu::highlightedTextColourId, t.text);

    setColour (juce::ComboBox::backgroundColourId, t.selBg);
    setColour (juce::ComboBox::textColourId, t.text);
    setColour (juce::ComboBox::outlineColourId, t.controlEdge);
    setColour (juce::ComboBox::arrowColourId, t.textDim);
    setColour (juce::ComboBox::focusedOutlineColourId, t.focus);
    setColour (juce::ListBox::backgroundColourId, t.selBg);
    setColour (juce::ListBox::textColourId, t.text);
    setColour (juce::ListBox::outlineColourId, t.controlEdge);
    setColour (juce::ScrollBar::thumbColourId, t.controlEdge);
    setColour (juce::TooltipWindow::backgroundColourId, t.raised);
    setColour (juce::TooltipWindow::textColourId, t.text);
    setColour (juce::TooltipWindow::outlineColourId, t.controlEdge);
    setColour (juce::ToggleButton::textColourId, t.text);
    setColour (juce::ToggleButton::tickColourId, t.text);
    setColour (juce::ToggleButton::tickDisabledColourId, t.textFaint);
    setColour (juce::AlertWindow::backgroundColourId, t.panel);
    setColour (juce::AlertWindow::textColourId, t.text);
    setColour (juce::AlertWindow::outlineColourId, t.controlEdge);
    setColour (juce::BubbleComponent::backgroundColourId, t.selBg);
    setColour (juce::BubbleComponent::outlineColourId, t.controlEdge);
    setColour (juce::GroupComponent::outlineColourId, t.line);
    setColour (juce::GroupComponent::textColourId, t.textDim);
}

//==============================================================================
// Custom window chrome (graphite title bar + crisp vector window buttons)

void OpenMixLookAndFeel::drawWindowButton (juce::Graphics& g, juce::Rectangle<float> bounds, int kind, bool maximised,
                                           bool highlighted, bool down, bool focused)
{
    const auto& t = Theme::p();
    const auto key = bounds.withSizeKeepingCentre ((float) windowButtonW, (float) windowButtonH);
    const bool close = kind == 2;

    if (highlighted || down)
    {
        const auto fill = close ? t.mute : t.raised;
        g.setColour (down ? fill.darker (0.15f) : fill);
        g.fillRoundedRectangle (key, Theme::controlRadius);
    }

    g.setColour (close && (highlighted || down) ? t.onMute : highlighted || down ? t.text : t.textDim);
    const auto c = key.getCentre();
    const float s = 5.0f, stroke = 1.2f;

    // Glyphs snapped to the pixel grid so the strokes stay crisp.
    const float x0 = std::round (c.x - s), x1 = std::round (c.x + s);
    const float y0 = std::round (c.y - s), y1 = std::round (c.y + s), ym = std::round (c.y);
    if (close)
    {
        g.drawLine (x0, y0, x1, y1, stroke);
        g.drawLine (x1, y0, x0, y1, stroke);
    }
    else if (kind == 0)
    {
        g.fillRect (x0, ym, x1 - x0, 1.0f);
    }
    else if (maximised)
    {
        // Restore: a front square and the corner of the one behind it.
        g.drawRect (juce::Rectangle<float> (x0, y0 + 2.0f, x1 - x0 - 2.0f, y1 - y0 - 2.0f), stroke);
        g.fillRect (x0 + 2.0f, y0, x1 - x0 - 2.0f, 1.0f);
        g.fillRect (x1 - 1.0f, y0, 1.0f, y1 - y0 - 2.0f);
    }
    else
    {
        g.drawRect (juce::Rectangle<float> (x0, y0, x1 - x0, y1 - y0), stroke);
    }

    if (focused)
        Theme::drawFocusRing (g, key.expanded (1.0f));
}

// Dialog title-bar buttons: the same drawing as the main window's header buttons.
class OpenMixWindowButton : public juce::Button
{
public:
    OpenMixWindowButton (const juce::String& name, int type) : juce::Button (name), buttonType (type) {}

    void paintButton (juce::Graphics& g, bool isHighlighted, bool isDown) override
    {
        const int kind = buttonType == juce::DocumentWindow::closeButton ? 2
                       : buttonType == juce::DocumentWindow::minimiseButton ? 0 : 1;
        OpenMixLookAndFeel::drawWindowButton (g, getLocalBounds().toFloat(), kind, getToggleState(),
                                              isHighlighted, isDown, hasKeyboardFocus (false));
    }

private:
    int buttonType;
};

juce::Button* OpenMixLookAndFeel::createDocumentWindowButton (int buttonType)
{
    if (buttonType == juce::DocumentWindow::closeButton)    return new OpenMixWindowButton ("Close", buttonType);
    if (buttonType == juce::DocumentWindow::minimiseButton) return new OpenMixWindowButton ("Minimise", buttonType);
    if (buttonType == juce::DocumentWindow::maximiseButton) return new OpenMixWindowButton ("Maximise", buttonType);
    return nullptr;
}

void OpenMixLookAndFeel::positionDocumentWindowButtons (juce::DocumentWindow&,
                                                        int titleBarX, int titleBarY, int titleBarW, int titleBarH,
                                                        juce::Button* minimiseButton, juce::Button* maximiseButton,
                                                        juce::Button* closeButton, bool onLeft)
{
    // Same key size and spacing as the main window's header buttons.
    const int btnW = windowButtonW + 2, margin = 6;
    int x = onLeft ? titleBarX + margin : titleBarX + titleBarW - margin - btnW;
    if (closeButton != nullptr)
    {
        closeButton->setBounds (x, titleBarY, btnW, titleBarH);
        x += onLeft ? btnW : -btnW;
    }
    if (onLeft)
        std::swap (minimiseButton, maximiseButton);
    if (maximiseButton != nullptr)
    {
        maximiseButton->setBounds (x, titleBarY, btnW, titleBarH);
        x += onLeft ? btnW : -btnW;
    }
    if (minimiseButton != nullptr)
        minimiseButton->setBounds (x, titleBarY, btnW, titleBarH);
}

void OpenMixLookAndFeel::drawDocumentWindowTitleBar (juce::DocumentWindow& window, juce::Graphics& g,
                                                     int w, int h, int titleSpaceX, int titleSpaceW,
                                                     const juce::Image* icon, bool drawTitleTextOnLeft)
{
    if (w * h == 0)
        return;

    const auto& t = Theme::p();
    const auto top = t.dark ? juce::Colour (0xff303035) : juce::Colour (0xffe6e6e8);
    g.setGradientFill (juce::ColourGradient::vertical (top, 0.0f, t.panel, (float) h));
    g.fillRect (0, 0, w, h);
    g.setColour (t.line);
    g.fillRect (0, h - 1, w, 1);

    const auto font = Theme::ui (juce::jlimit (12.0f, 13.5f, (float) h * 0.46f), true);
    g.setFont (font);

    int iconW = 0;
    const int iconSize = juce::jlimit (14, 18, h - 10);
    if (icon != nullptr && icon->isValid())
        iconW = iconSize + 8;

    const int textW = juce::jmin (titleSpaceW, juce::GlyphArrangement::getStringWidthInt (font, window.getName()) + iconW);
    int textX = drawTitleTextOnLeft ? juce::jmax (10, titleSpaceX)
                                    : juce::jmax (titleSpaceX, (w - textW) / 2);
    if (textX + textW > titleSpaceX + titleSpaceW)
        textX = titleSpaceX + titleSpaceW - textW;

    const bool active = window.isActiveWindow();
    if (icon != nullptr && icon->isValid())
    {
        g.setOpacity (active ? 1.0f : 0.65f);
        g.drawImageWithin (*icon, textX, (h - iconSize) / 2, iconSize, iconSize,
                           juce::RectanglePlacement::centred, false);
        g.setOpacity (1.0f);
        textX += iconW;
    }

    g.setColour (active ? t.text : t.textDim);
    g.drawText (window.getName(), textX, 0, juce::jmax (0, titleSpaceX + titleSpaceW - textX), h,
                juce::Justification::centredLeft, true);
}

//==============================================================================
// Buttons

namespace
{
    juce::Path makeButtonPath (juce::Rectangle<float> bounds, float radius, int connectedEdges)
    {
        const bool flatL = (connectedEdges & juce::Button::ConnectedOnLeft)   != 0;
        const bool flatR = (connectedEdges & juce::Button::ConnectedOnRight)  != 0;
        const bool flatT = (connectedEdges & juce::Button::ConnectedOnTop)    != 0;
        const bool flatB = (connectedEdges & juce::Button::ConnectedOnBottom) != 0;

        juce::Path p;
        p.addRoundedRectangle (bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(),
                               radius, radius,
                               ! flatL && ! flatT,
                               ! flatR && ! flatT,
                               ! flatL && ! flatB,
                               ! flatR && ! flatB);
        return p;
    }

    juce::Colour subtleBorder (const Theme::Palette& t, bool highlighted)
    {
        return highlighted ? t.controlEdge.interpolatedWith (t.text, 0.24f) : t.controlEdge;
    }
}

void OpenMixLookAndFeel::drawLamp (juce::Graphics& g, juce::Rectangle<float> area, bool on, juce::Colour lampColour)
{
    const auto& t = Theme::p();
    if (on)
    {
        if (t.dark)
        {
            g.setColour (lampColour.withAlpha (0.24f));
            g.fillRoundedRectangle (area.expanded (2.0f), 3.5f);
        }
        g.setColour (lampColour);
        g.fillRoundedRectangle (area, 2.2f);
    }
    else
    {
        g.setColour (t.dark ? t.well : t.panel.darker (0.04f));
        g.fillRoundedRectangle (area, 2.2f);
    }
    // The outline keeps the lamp shape crisp on both dark and light surfaces.
    g.setColour (on ? (t.dark ? lampColour.brighter (0.25f).withAlpha (0.75f) : t.accentEdge)
                    : subtleBorder (t, false));
    g.drawRoundedRectangle (area.reduced (0.5f), 2.2f, 1.0f);
}

juce::Font OpenMixLookAndFeel::getTextButtonFont (juce::TextButton& button, int buttonHeight)
{
    if (button.getProperties()["micro"])
        return Theme::mono (10.5f);
    const float sz = buttonHeight <= 20 ? 11.0f
                   : buttonHeight <= 25 ? 12.0f
                                        : 12.5f;
    return Theme::ui (sz, true);
}

void OpenMixLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                               bool isHighlighted, bool isDown)
{
    const auto& t = Theme::p();
    const int edges = button.getConnectedEdgeFlags();
    auto bounds = button.getLocalBounds().toFloat();
    bounds = bounds.withTrimmedLeft   ((edges & juce::Button::ConnectedOnLeft)   ? 0.0f : 0.5f)
                   .withTrimmedRight  ((edges & juce::Button::ConnectedOnRight)  ? 0.5f : 0.5f)
                   .withTrimmedTop    ((edges & juce::Button::ConnectedOnTop)    ? 0.0f : 0.5f)
                   .withTrimmedBottom ((edges & juce::Button::ConnectedOnBottom) ? 0.5f : 0.5f);

    if (bounds.isEmpty())
        return;

    const float radius = juce::jmin (Theme::controlRadius, bounds.getHeight() * 0.35f);
    const auto lamp = button.getProperties()["lamp"].toString();
    const auto variant = button.getProperties()["variant"].toString();
    const bool on = button.getToggleState();
    const bool enabled = button.isEnabled();
    const float alpha = enabled ? 1.0f : 0.48f;

    // Header menu-bar buttons ("Mixer", "View", "Setup"): sleek framed pill + chevron.
    if (button.getProperties()["menubar"])
    {
        juce::Colour topFill, bottomFill, borderCol;
        if (on || isDown)
        {
            topFill = bottomFill = t.dark ? t.accent.withAlpha (0.18f) : t.accent.withAlpha (0.22f);
            borderCol = t.accent.withAlpha (0.60f);
        }
        else if (isHighlighted)
        {
            topFill    = t.dark ? juce::Colour (0xff454550) : juce::Colours::white;
            bottomFill = t.dark ? juce::Colour (0xff363640) : juce::Colour (0xffe8e8ee);
            borderCol  = subtleBorder (t, true);
        }
        else
        {
            topFill    = t.dark ? juce::Colour (0xff27272d) : t.selBg;
            bottomFill = t.dark ? juce::Colour (0xff232329) : t.selBg.darker (0.03f);
            borderCol  = t.line.interpolatedWith (t.controlEdge, t.dark ? 0.25f : 0.35f);
        }

        g.setGradientFill (juce::ColourGradient::vertical (topFill.withMultipliedAlpha (alpha), bounds.getY(),
                                                           bottomFill.withMultipliedAlpha (alpha), bounds.getBottom()));
        g.fillRoundedRectangle (bounds, radius);
        g.setColour (borderCol.withMultipliedAlpha (alpha));
        g.drawRoundedRectangle (bounds, radius, 1.0f);

        const auto chev = bounds.withLeft (bounds.getRight() - 20.0f).withSizeKeepingCentre (7.0f, 4.0f);
        juce::Path p;
        p.startNewSubPath (chev.getX(), chev.getY());
        p.lineTo (chev.getCentreX(), chev.getBottom());
        p.lineTo (chev.getRight(), chev.getY());
        g.setColour ((isHighlighted || on ? t.text : t.textDim).withMultipliedAlpha (alpha));
        g.strokePath (p, juce::PathStrokeType (1.45f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (button.hasKeyboardFocus (false))
            Theme::drawFocusRing (g, bounds.expanded (0.5f), radius);
        return;
    }

    // Flat buttons: pill only when hovered, pressed or toggled on.
    if (button.getProperties()["flat"])
    {
        if (on || isDown || isHighlighted)
        {
            auto fill = on ? (t.dark ? t.accent.withAlpha (0.16f) : t.accent.withAlpha (0.22f))
                      : isDown ? (t.dark ? t.raised.darker (0.08f) : t.raised.darker (0.06f))
                               : (t.dark ? t.raised.withAlpha (0.75f) : t.raised);
            g.setColour (fill.withMultipliedAlpha (alpha));
            g.fillPath (makeButtonPath (bounds, radius, edges));
            if (on)
            {
                g.setColour (t.accent.withAlpha (t.dark ? 0.45f : 0.65f));
                g.strokePath (makeButtonPath (bounds, radius, edges), juce::PathStrokeType (1.0f));
            }
        }
        if (button.hasKeyboardFocus (false))
            Theme::drawFocusRing (g, bounds.expanded (0.5f), radius);
        return;
    }

    const auto shape = makeButtonPath (bounds, radius, edges);
    const bool isLitKey = on && (lamp == "key" || lamp == "mutekey" || lamp == "solokey");
    const bool isUnlitKey = ! on && (lamp == "key" || lamp == "mutekey" || lamp == "solokey");
    const bool isPrimary = (variant == "primary") && ! isLitKey;
    const bool isDanger  = (variant == "danger")  && ! isLitKey;
    const bool isSubtle  = (variant == "subtle")  && ! isLitKey;

    // Tactile 1 px drop shadow beneath standard/primary raised buttons when not pressed.
    if (enabled && ! isDown && ! isSubtle && bounds.getHeight() >= 22.0f && edges == 0)
    {
        g.setColour (juce::Colours::black.withAlpha (t.dark ? 0.28f : 0.08f));
        g.fillRoundedRectangle (bounds.translated (0.0f, 1.0f), radius);
    }

    juce::Colour topFill, bottomFill, edge;
    bool drawSheen = ! isDown && enabled;

    if (isLitKey || isPrimary)
    {
        const juce::Colour base = (isLitKey && lamp == "mutekey") ? t.mute
                                : (isLitKey && lamp == "solokey") ? t.meterMid
                                                                  : t.accent;
        if (isDown)
        {
            topFill = base.darker (0.14f);
            bottomFill = base.darker (0.06f);
        }
        else if (isHighlighted)
        {
            topFill = base.brighter (0.14f);
            bottomFill = base;
        }
        else
        {
            topFill = base.brighter (0.06f);
            bottomFill = base.darker (0.08f);
        }
        edge = t.dark ? base.brighter (0.22f).withAlpha (0.72f) : t.accentEdge;
    }
    else if (isDanger)
    {
        const auto tint = t.mute;
        if (isDown)
        {
            topFill = bottomFill = t.raised.interpolatedWith (tint, 0.28f).darker (0.08f);
        }
        else if (isHighlighted)
        {
            topFill = t.raised.interpolatedWith (tint, 0.24f).brighter (t.dark ? 0.06f : 0.0f);
            bottomFill = t.raised.interpolatedWith (tint, 0.18f);
        }
        else
        {
            topFill = t.raised.interpolatedWith (tint, 0.12f);
            bottomFill = t.raised.interpolatedWith (tint, 0.08f).darker (0.04f);
        }
        edge = tint.withAlpha (isHighlighted ? 0.80f : 0.48f);
    }
    else if (isSubtle)
    {
        drawSheen = false;
        if (isDown)
            topFill = bottomFill = t.selBg.darker (0.06f);
        else if (isHighlighted)
            topFill = bottomFill = t.raised;
        else
            topFill = bottomFill = t.selBg.interpolatedWith (t.panel, 0.35f);
        edge = subtleBorder (t, isHighlighted);
    }
    else if (isUnlitKey)
    {
        if (isDown)
        {
            topFill = bottomFill = t.dark ? juce::Colour (0xff25252b) : t.panel.darker (0.08f);
        }
        else if (isHighlighted)
        {
            topFill = t.dark ? juce::Colour (0xff43434c) : juce::Colours::white;
            bottomFill = t.dark ? juce::Colour (0xff373740) : juce::Colour (0xffe6e6eb);
        }
        else
        {
            topFill = t.dark ? juce::Colour (0xff373740) : juce::Colour (0xfff4f4f6);
            bottomFill = t.dark ? juce::Colour (0xff2e2e35) : juce::Colour (0xffe4e4e9);
        }
        edge = subtleBorder (t, isHighlighted);
    }
    else
    {
        // Standard sculpted action button
        if (isDown)
        {
            topFill = bottomFill = t.dark ? juce::Colour (0xff2b2b32) : juce::Colour (0xffdcdce2);
        }
        else if (isHighlighted)
        {
            topFill = t.dark ? juce::Colour (0xff4c4c57) : juce::Colours::white;
            bottomFill = t.dark ? juce::Colour (0xff3d3d46) : juce::Colour (0xffe6e6ec);
        }
        else
        {
            topFill = t.dark ? juce::Colour (0xff42424c) : juce::Colours::white;
            bottomFill = t.dark ? juce::Colour (0xff34343c) : juce::Colour (0xffececf1);
        }
        edge = subtleBorder (t, isHighlighted);
    }

    g.setGradientFill (juce::ColourGradient::vertical (topFill.withMultipliedAlpha (alpha), bounds.getY(),
                                                       bottomFill.withMultipliedAlpha (alpha), bounds.getBottom()));
    g.fillPath (shape);

    if (drawSheen && bounds.getWidth() > 12.0f)
    {
        const float sheenAlpha = (isLitKey || isPrimary) ? 0.24f : (t.dark ? 0.08f : 0.65f);
        g.setColour (juce::Colours::white.withAlpha (sheenAlpha));
        const float inset = (edges & (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight)) ? 1.5f : radius * 0.75f;
        g.fillRect (bounds.getX() + inset, bounds.getY() + 0.8f, juce::jmax (0.0f, bounds.getWidth() - inset * 2.0f), 1.0f);
    }

    g.setColour (edge.withMultipliedAlpha (alpha));
    g.strokePath (shape, juce::PathStrokeType (1.0f));

    if (lamp == "accent" || lamp == "mute")
    {
        const auto lampArea = juce::Rectangle<float> (7.5f, 7.5f)
                                  .withCentre ({ bounds.getX() + 11.5f, bounds.getCentreY() });
        drawLamp (g, lampArea, on, lamp == "mute" ? t.mute : t.accent);
    }

    if (button.hasKeyboardFocus (false))
        Theme::drawFocusRing (g, bounds.expanded (0.5f), radius);
}

// Transport glyphs for buttons with a "glyph" property (prev, next, shuffle, repeat, repeat1).
// The button text stays as the accessible name; only the drawing changes.
static void drawButtonGlyph (juce::Graphics& g, const juce::String& name, juce::Rectangle<float> box)
{
    const float s = box.getHeight();
    auto P = [&] (float x, float y) { return juce::Point<float> (box.getX() + x * s, box.getY() + y * s); };
    auto arrowHead = [&] (juce::Point<float> tip, float dir)   // dir +1 points right, -1 left
    {
        juce::Path a;
        a.addTriangle (tip, tip + juce::Point<float> (-dir * s * 0.24f, -s * 0.16f), tip + juce::Point<float> (-dir * s * 0.24f, s * 0.16f));
        g.fillPath (a);
    };
    const juce::PathStrokeType stroke (juce::jmax (1.4f, s * 0.11f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    if (name == "prev" || name == "next")
    {
        const bool next = name == "next";
        auto x = [&] (float v) { return next ? 1.0f - v : v; };
        g.fillRect (juce::Rectangle<float> (P (x (next ? 0.24f : 0.12f), 0.16f), P (x (next ? 0.12f : 0.24f), 0.84f)));
        juce::Path tri;
        tri.addTriangle (P (x (0.90f), 0.16f), P (x (0.90f), 0.84f), P (x (0.28f), 0.5f));
        g.fillPath (tri);
    }
    else if (name == "shuffle")
    {
        juce::Path a, b;
        a.startNewSubPath (P (0.04f, 0.26f)); a.cubicTo (P (0.48f, 0.26f), P (0.46f, 0.74f), P (0.84f, 0.74f));
        b.startNewSubPath (P (0.04f, 0.74f)); b.cubicTo (P (0.48f, 0.74f), P (0.46f, 0.26f), P (0.84f, 0.26f));
        g.strokePath (a, stroke);
        g.strokePath (b, stroke);
        arrowHead (P (1.0f, 0.26f), 1.0f);
        arrowHead (P (1.0f, 0.74f), 1.0f);
    }
    else if (name == "repeat" || name == "repeat1")
    {
        juce::Path top, bottom;
        top.startNewSubPath (P (0.08f, 0.56f)); top.lineTo (P (0.08f, 0.42f));
        top.quadraticTo (P (0.08f, 0.22f), P (0.28f, 0.22f)); top.lineTo (P (0.80f, 0.22f));
        bottom.startNewSubPath (P (0.92f, 0.44f)); bottom.lineTo (P (0.92f, 0.58f));
        bottom.quadraticTo (P (0.92f, 0.78f), P (0.72f, 0.78f)); bottom.lineTo (P (0.20f, 0.78f));
        g.strokePath (top, stroke);
        g.strokePath (bottom, stroke);
        arrowHead (P (0.96f, 0.22f), 1.0f);
        arrowHead (P (0.04f, 0.78f), -1.0f);
        if (name == "repeat1")
        {
            g.setFont (Theme::ui (s * 0.46f, true));
            g.drawText ("1", juce::Rectangle<float> (P (0.2f, 0.26f), P (0.8f, 0.76f)), juce::Justification::centred);
        }
    }
}

void OpenMixLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& button, bool isHighlighted, bool)
{
    const auto& t = Theme::p();
    const auto lamp = button.getProperties()["lamp"].toString();
    const auto variant = button.getProperties()["variant"].toString();
    const bool on = button.getToggleState();
    const bool isLitKey = on && (lamp == "key" || lamp == "mutekey" || lamp == "solokey");

    auto area = button.getLocalBounds();
    if (button.getProperties()["menubar"])
        area = area.withTrimmedLeft (11).withTrimmedRight (21);
    else if (lamp == "accent" || lamp == "mute")
        area = area.withTrimmedLeft (20).withTrimmedRight (6);
    else
        area = area.reduced (6, 0);

    g.setFont (getTextButtonFont (button, button.getHeight()));

    juce::Colour textCol = t.text;
    if (button.getProperties()["flat"] && on)
        textCol = t.dark ? t.accent : t.text;
    else if (isLitKey && lamp == "mutekey")
        textCol = t.onMute;
    else if (isLitKey || variant == "primary")
        textCol = t.onAccent;
    else if (variant == "danger")
        textCol = t.dark ? juce::Colour (0xffff8589) : juce::Colour (0xffb42328);
    else if (lamp.isNotEmpty() && ! on)
        textCol = isHighlighted ? t.text : t.textDim;

    if (! button.isEnabled())
        textCol = t.textFaint.withMultipliedAlpha (0.75f);

    g.setColour (textCol);
    if (const auto glyph = button.getProperties()["glyph"].toString(); glyph.isNotEmpty())
    {
        const float size = juce::jmin (16.0f, button.getHeight() * 0.52f);
        drawButtonGlyph (g, glyph, button.getLocalBounds().toFloat().withSizeKeepingCentre (size, size));
        return;
    }
    if (isLitKey && (lamp == "mutekey" || lamp == "solokey"))
    {
        // A second state cue when the red and amber fills are hard to distinguish.
        const float x = (float) button.getWidth() * 0.5f;
        g.fillRoundedRectangle (x - 5.0f, (float) button.getHeight() - 5.0f, 10.0f, 2.0f, 1.0f);
        area.removeFromBottom (3);
    }
    g.drawFittedText (button.getButtonText(), area, juce::Justification::centred, 1);
}

void OpenMixLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool isHighlighted, bool isDown)
{
    const auto& t = Theme::p();
    const bool on = button.getToggleState();
    const bool enabled = button.isEnabled();
    const float alpha = enabled ? 1.0f : 0.5f;
    const auto box = juce::Rectangle<float> (17.0f, 17.0f).withCentre ({ 10.5f, (float) button.getHeight() * 0.5f });

    drawTickBox (g, button, box.getX(), box.getY(), box.getWidth(), box.getHeight(),
                 on, enabled, isHighlighted, isDown);

    g.setColour ((enabled ? t.text : t.textFaint).withMultipliedAlpha (enabled ? 1.0f : alpha));
    g.setFont (Theme::ui (13.0f));
    g.drawFittedText (button.getButtonText(), button.getLocalBounds().withTrimmedLeft (28), juce::Justification::centredLeft, 2);

    if (button.hasKeyboardFocus (false))
        Theme::drawFocusRing (g, box.expanded (2.5f));
}

void OpenMixLookAndFeel::drawTickBox (juce::Graphics& g, juce::Component&, float x, float y, float w, float h,
                                      bool ticked, bool isEnabled, bool shouldDrawButtonAsHighlighted, bool isDown)
{
    const auto& t = Theme::p();
    const auto box = juce::Rectangle<float> (x, y, w, h).withSizeKeepingCentre (juce::jmin (w, 17.0f), juce::jmin (h, 17.0f));
    const float alpha = isEnabled ? 1.0f : 0.48f;

    juce::Colour fill = ticked ? t.accent : t.selBg;
    if (isDown)
        fill = fill.darker (0.10f);
    else if (shouldDrawButtonAsHighlighted)
        fill = ticked ? fill.brighter (0.10f) : (t.dark ? t.raised : t.selBg.darker (0.04f));

    g.setColour (fill.withMultipliedAlpha (alpha));
    g.fillRoundedRectangle (box, 4.0f);

    const auto edge = ticked ? (t.dark ? t.accent.brighter (0.2f).withAlpha (0.75f) : t.accentEdge)
                             : subtleBorder (t, shouldDrawButtonAsHighlighted);
    g.setColour (edge.withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (box.reduced (0.5f), 4.0f, 1.0f);

    if (ticked)
    {
        juce::Path tick;
        tick.startNewSubPath (box.getX() + 3.8f, box.getCentreY() + 0.3f);
        tick.lineTo (box.getX() + 7.0f, box.getBottom() - 4.2f);
        tick.lineTo (box.getRight() - 3.6f, box.getY() + 4.3f);
        g.setColour (t.onAccent.withMultipliedAlpha (alpha));
        g.strokePath (tick, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

void OpenMixLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool isButtonDown,
                                       int, int, int, int, juce::ComboBox& box)
{
    const auto& t = Theme::p();
    const auto r = juce::Rectangle<int> (width, height).toFloat().reduced (0.5f);
    const float alpha = box.isEnabled() ? 1.0f : 0.5f;

    auto fill = t.selBg;
    if (isButtonDown)              fill = fill.darker (0.08f);
    else if (box.isMouseOver())    fill = t.dark ? t.selBg.brighter (0.12f) : t.selBg.darker (0.03f);
    g.setColour (fill.withMultipliedAlpha (alpha));
    g.fillRoundedRectangle (r, Theme::controlRadius);

    const bool focused = box.hasKeyboardFocus (false);
    g.setColour ((focused ? t.focus : subtleBorder (t, box.isMouseOver())).withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (r, Theme::controlRadius, focused ? 1.6f : 1.0f);

    const auto chev = r.withLeft (r.getRight() - 22.0f).withSizeKeepingCentre (8.0f, 4.5f);
    juce::Path p;
    p.startNewSubPath (chev.getX(), chev.getY());
    p.lineTo (chev.getCentreX(), chev.getBottom());
    p.lineTo (chev.getRight(), chev.getY());
    g.setColour (box.isEnabled() ? t.textDim : t.textFaint);
    g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

juce::Font OpenMixLookAndFeel::getComboBoxFont (juce::ComboBox& box)
{
    return Theme::ui (juce::jlimit (11.0f, 13.0f, (float) box.getHeight() * 0.6f));   // small combos (bus strips) get smaller text
}

void OpenMixLookAndFeel::fillTextEditorBackground (juce::Graphics& g, int width, int height, juce::TextEditor& ed)
{
    const auto r = juce::Rectangle<int> (width, height).toFloat().reduced (0.5f);
    const float radius = juce::jmin (Theme::controlRadius, r.getHeight() * 0.35f);
    const float alpha = ed.isEnabled() ? 1.0f : 0.5f;
    g.setColour (ed.findColour (juce::TextEditor::backgroundColourId).withMultipliedAlpha (alpha));
    g.fillRoundedRectangle (r, radius);
}

void OpenMixLookAndFeel::drawTextEditorOutline (juce::Graphics& g, int width, int height, juce::TextEditor& ed)
{
    const auto& t = Theme::p();
    const auto r = juce::Rectangle<int> (width, height).toFloat().reduced (0.5f);
    const float radius = juce::jmin (Theme::controlRadius, r.getHeight() * 0.35f);
    const float alpha = ed.isEnabled() ? 1.0f : 0.5f;
    const bool focused = ed.isEnabled() && ed.hasKeyboardFocus (true) && ! ed.isReadOnly();
    const auto col = focused ? ed.findColour (juce::TextEditor::focusedOutlineColourId)
                             : subtleBorder (t, ed.isMouseOver() && ! ed.isReadOnly());
    g.setColour (col.withMultipliedAlpha (alpha));
    g.drawRoundedRectangle (r, radius, focused ? 1.5f : 1.0f);
}

void OpenMixLookAndFeel::drawAlertBox (juce::Graphics& g, juce::AlertWindow& alert,
                                       const juce::Rectangle<int>& textArea, juce::TextLayout& textLayout)
{
    const auto& t = Theme::p();
    const auto bounds = alert.getLocalBounds().toFloat();
    g.setColour (t.panel);
    g.fillRoundedRectangle (bounds, Theme::panelRadius);
    g.setColour (t.controlEdge);
    g.drawRoundedRectangle (bounds.reduced (0.5f), Theme::panelRadius, 1.0f);

    g.setColour (t.text);
    textLayout.draw (g, textArea.toFloat().reduced (8.0f, 6.0f).withHeight (textLayout.getHeight()));
}

int OpenMixLookAndFeel::getAlertWindowButtonHeight()  { return 28; }

// JUCE leaves a large gap between the message and the buttons; size message boxes (no text
// fields) to their text plus one button row instead.
std::unique_ptr<juce::AlertWindow> OpenMixLookAndFeel::createAlertWindowForOptions (const juce::MessageBoxOptions& opt)
{
    auto aw = LookAndFeel_V4::createAlertWindowForOptions (opt);
    if (aw == nullptr || aw->getNumCustomComponents() > 0)
        return aw;

    juce::AttributedString text;
    text.append (opt.getTitle(), getAlertWindowTitleFont());
    if (opt.getMessage().isNotEmpty())
        text.append ("\n\n" + opt.getMessage(), getAlertWindowMessageFont());
    juce::TextLayout layout;
    layout.createLayout (text, (float) (aw->getWidth() - 36));

    juce::Array<juce::Button*> buttons;
    for (auto* c : aw->getChildren())
        if (auto* b = dynamic_cast<juce::Button*> (c))
            buttons.add (b);

    const int buttonH = getAlertWindowButtonHeight();
    const int h = 16 + (int) std::ceil (layout.getHeight()) + 22 + (buttons.isEmpty() ? 0 : buttonH + 16);
    aw->setSize (aw->getWidth(), juce::jmin (aw->getHeight(), h));

    // Buttons centred along the bottom.
    int total = -12;
    for (auto* b : buttons)
        total += b->getWidth() + 12;
    int x = (aw->getWidth() - total) / 2;
    for (auto* b : buttons)
    {
        b->setTopLeftPosition (x, aw->getHeight() - 16 - b->getHeight());
        x += b->getWidth() + 12;
    }
    return aw;
}
juce::Font OpenMixLookAndFeel::getAlertWindowTitleFont()   { return Theme::ui (15.0f, true); }
juce::Font OpenMixLookAndFeel::getAlertWindowMessageFont() { return Theme::ui (13.0f); }
juce::Font OpenMixLookAndFeel::getAlertWindowFont()        { return Theme::ui (13.0f); }

int OpenMixLookAndFeel::getDefaultScrollbarWidth() { return 8; }

void OpenMixLookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height,
                                        bool isScrollbarVertical, int thumbStartPosition, int thumbSize,
                                        bool isMouseOver, bool isMouseDown)
{
    const auto& t = Theme::p();
    const auto track = juce::Rectangle<int> (x, y, width, height).toFloat();
    g.setColour (t.well.withAlpha (0.45f));
    g.fillRoundedRectangle (track.reduced (1.0f), 3.0f);

    const auto thumb = isScrollbarVertical
        ? juce::Rectangle<int> (x, thumbStartPosition, width, thumbSize).toFloat().reduced (1.5f, 1.0f)
        : juce::Rectangle<int> (thumbStartPosition, y, thumbSize, height).toFloat().reduced (1.0f, 1.5f);

    if (thumb.isEmpty())
        return;

    g.setColour (isMouseDown ? t.accent : isMouseOver ? t.textDim : t.controlEdge);
    g.fillRoundedRectangle (thumb, 3.0f);
}

void OpenMixLookAndFeel::drawBubble (juce::Graphics& g, juce::BubbleComponent&,
                                     const juce::Point<float>&, const juce::Rectangle<float>& body)
{
    const auto& t = Theme::p();
    g.setColour (t.selBg);
    g.fillRoundedRectangle (body, Theme::controlRadius);
    g.setColour (t.controlEdge);
    g.drawRoundedRectangle (body.reduced (0.5f), Theme::controlRadius, 1.0f);
}

void OpenMixLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    const auto& t = Theme::p();
    g.fillAll (t.raised);
    g.setColour (t.controlEdge);
    g.drawRect (0, 0, width, height, 1);
}

void OpenMixLookAndFeel::drawPopupMenuSectionHeader (juce::Graphics& g, const juce::Rectangle<int>& area,
                                                     const juce::String& sectionName)
{
    const auto& t = Theme::p();
    g.setFont (Theme::ui (10.5f, true).withExtraKerningFactor (0.08f));
    g.setColour (t.textFaint);
    g.drawText (sectionName.toUpperCase(), area.reduced (10, 0), juce::Justification::centredLeft, true);
    g.setColour (t.line);
    g.fillRect (area.getX() + 8, area.getBottom() - 1, area.getWidth() - 16, 1);
}

void OpenMixLookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area,
                                            bool isSeparator, bool isActive, bool isHighlighted, bool isTicked,
                                            bool hasSubMenu, const juce::String& text, const juce::String& shortcutKeyText,
                                            const juce::Drawable* icon, const juce::Colour* textColour)
{
    const auto& t = Theme::p();
    if (isSeparator)
    {
        g.setColour (t.text.withAlpha (t.dark ? 0.14f : 0.13f));
        g.fillRect (area.getX() + 10, area.getCentreY(), area.getWidth() - 20, 1);
        return;
    }

    if (isHighlighted && isActive)
    {
        g.setColour (t.accent);
        g.fillRoundedRectangle (area.reduced (4, 1).toFloat(), Theme::controlRadius);
    }

    const auto fg = (isHighlighted && isActive) ? t.onAccent
                  : (textColour != nullptr ? *textColour : t.text).withMultipliedAlpha (isActive ? 1.0f : 0.45f);

    auto r = area.reduced (10, 0);
    auto tickArea = r.removeFromLeft (18).toFloat();
    if (isTicked)
    {
        juce::Path tick;
        const float cx = tickArea.getCentreX(), cy = tickArea.getCentreY();
        tick.startNewSubPath (cx - 4.0f, cy);
        tick.lineTo (cx - 1.0f, cy + 3.0f);
        tick.lineTo (cx + 4.5f, cy - 3.5f);
        g.setColour (isHighlighted && isActive ? t.onAccent : t.accent);
        g.strokePath (tick, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    if (icon != nullptr)
    {
        auto swatchArea = (isTicked ? r.removeFromLeft (20).toFloat() : tickArea);
        if (isTicked)
            r.removeFromLeft (2);
        icon->drawWithin (g, swatchArea.withSizeKeepingCentre (15.0f, 15.0f),
                          juce::RectanglePlacement::centred, isActive ? 1.0f : 0.45f);
    }

    if (hasSubMenu)
    {
        auto chev = r.removeFromRight (10).toFloat().withSizeKeepingCentre (5.0f, 8.0f);
        juce::Path p;
        p.startNewSubPath (chev.getX(), chev.getY());
        p.lineTo (chev.getRight(), chev.getCentreY());
        p.lineTo (chev.getX(), chev.getBottom());
        g.setColour (fg);
        g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    if (shortcutKeyText.isNotEmpty())
    {
        g.setFont (Theme::mono (11.0f));
        g.setColour (fg.withAlpha (0.7f));
        g.drawText (shortcutKeyText, r.removeFromRight (juce::GlyphArrangement::getStringWidthInt (Theme::mono (11.0f), shortcutKeyText) + 8),
                    juce::Justification::centredRight, false);
    }

    g.setFont (Theme::ui (13.5f));
    g.setColour (fg);
    g.drawFittedText (text, r, juce::Justification::centredLeft, 1);
}

void OpenMixLookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                                    int& idealWidth, int& idealHeight)
{
    if (isSeparator)
    {
        idealWidth = 60;
        idealHeight = 10;
        return;
    }

    const auto font = getPopupMenuFont();
    idealHeight = standardMenuItemHeight > 0 ? juce::jmax (24, standardMenuItemHeight) : 26;
    idealWidth = juce::GlyphArrangement::getStringWidthInt (font, text) + 68;
}

//==============================================================================
// Knob: raised cap with printed tick scale, pointer line.

void OpenMixLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                           float pos, float startAngle, float endAngle, juce::Slider& slider)
{
    const auto& t = Theme::p();
    const auto bounds = juce::Rectangle<int> (x, y, width, height).toFloat().reduced (1.5f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float ringW = radius >= 12.0f ? 3.0f : 2.5f;
    const float ringR = radius - ringW * 0.5f;
    const bool off = slider.getProperties()["off"];
    const float alpha = slider.isEnabled() ? 1.0f : 0.45f;

    // Ring: the full travel in the recessed colour, the value in green (grey while off).
    // Gain controls (property "bipolar") light from 0 dB, others from the start.
    juce::Path track;
    track.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f, startAngle, endAngle, true);
    g.setColour (t.meterWell.withMultipliedAlpha (alpha));
    g.strokePath (track, juce::PathStrokeType (ringW, juce::PathStrokeType::curved, juce::PathStrokeType::butt));

    const float angle = startAngle + pos * (endAngle - startAngle);
    const bool bipolar = slider.getProperties()["bipolar"];
    const float from = bipolar ? startAngle + (float) slider.valueToProportionOfLength (0.0) * (endAngle - startAngle) : startAngle;
    if (std::abs (angle - from) > 0.01f)
    {
        juce::Path value;
        value.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f, juce::jmin (from, angle), juce::jmax (from, angle), true);
        // Gain (bipolar) reads as a neutral amount, filters and sends as "engaged" green.
        g.setColour ((off ? t.textFaint : bipolar ? t.text : t.meterLow).withMultipliedAlpha (alpha));
        g.strokePath (value, juce::PathStrokeType (ringW, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
    }

    // Cap and pointer.
    const float capR = ringR - ringW * 0.5f - 2.0f;
    const auto cap = juce::Rectangle<float> (capR * 2.0f, capR * 2.0f).withCentre (centre);
    g.setGradientFill (juce::ColourGradient::vertical (t.raised.brighter (t.dark ? 0.12f : 0.4f).withMultipliedAlpha (alpha), cap.getY(),
                                                       t.raised.darker (t.dark ? 0.12f : 0.06f).withMultipliedAlpha (alpha), cap.getBottom()));
    g.fillEllipse (cap);
    g.setColour (t.controlEdge.withMultipliedAlpha (0.6f * alpha));
    g.drawEllipse (cap.reduced (0.5f), 1.0f);
    g.setColour (t.text.withMultipliedAlpha (alpha));
    g.drawLine ({ centre.getPointOnCircumference (capR * 0.25f, angle), centre.getPointOnCircumference (capR * 0.95f, angle) }, 1.8f);

    if (slider.hasKeyboardFocus (false))
    {
        g.setColour (t.focus);
        g.drawEllipse (bounds.expanded (1.0f), 1.5f);
    }
}

//==============================================================================
// Fader: recessed slot, raised cap with a grip line.

void OpenMixLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                                           float sliderPos, float minSliderPos, float maxSliderPos,
                                           juce::Slider::SliderStyle style, juce::Slider& slider)
{
    const auto& t = Theme::p();
    const auto area = juce::Rectangle<int> (x, y, width, height).toFloat();

    if (style == juce::Slider::LinearHorizontal)
    {
        const float cy = area.getCentreY();
        const auto track = juce::Rectangle<float> (area.getX(), cy - 3.0f, area.getWidth(), 6.0f);
        g.setColour (t.well);
        g.fillRoundedRectangle (track, 2.5f);
        g.setColour (t.line);
        g.drawRoundedRectangle (track.reduced (0.5f), 2.5f, 1.0f);

        const float capW = 12.0f, capH = juce::jmin (18.0f, area.getHeight() - 2.0f);
        const float cx = juce::jlimit (track.getX() + capW * 0.5f, track.getRight() - capW * 0.5f, sliderPos);
        const auto cap = juce::Rectangle<float> (capW, capH).withCentre ({ cx, cy });
        const float alpha = slider.isEnabled() ? 1.0f : 0.45f;
        g.setColour (juce::Colours::black.withAlpha ((t.dark ? 0.45f : 0.18f) * alpha));
        g.fillRoundedRectangle (cap.translated (0.0f, 1.5f), Theme::controlRadius);
        const auto top = (t.dark ? t.raised.brighter (0.16f) : juce::Colours::white).withMultipliedAlpha (alpha);
        const auto bottom = (t.dark ? t.raised.darker (0.06f) : juce::Colour (0xffdcdce0)).withMultipliedAlpha (alpha);
        g.setGradientFill (juce::ColourGradient (top, cap.getX(), cap.getY(), bottom, cap.getX(), cap.getBottom(), false));
        g.fillRoundedRectangle (cap, Theme::controlRadius);
        g.setColour (t.controlEdge.withMultipliedAlpha (alpha));
        g.drawRoundedRectangle (cap.reduced (0.5f), Theme::controlRadius, 1.0f);

        if (slider.hasKeyboardFocus (false))
            Theme::drawFocusRing (g, cap.expanded (2.5f), Theme::controlRadius + 1.5f);
        return;
    }

    if (style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos, minSliderPos, maxSliderPos, style, slider);
        return;
    }

    const float cx = area.getCentreX();

    // Recessed fader well + subtle ticks + centre groove (mockup style)
    g.setColour (t.well);
    g.fillRoundedRectangle (area.reduced (1.0f, 0.0f), Theme::controlRadius);
    g.setColour (t.line);
    g.drawRoundedRectangle (area.reduced (1.5f, 0.5f), Theme::controlRadius, 1.0f);

    const auto slot = juce::Rectangle<float> (cx - 2.0f, area.getY() + 6.0f, 4.0f, juce::jmax (4.0f, area.getHeight() - 12.0f));
    g.setColour (t.meterWell.withAlpha (t.dark ? 0.75f : 0.35f));
    g.fillRoundedRectangle (slot, 2.0f);

    // Sculpted cap with grip grooves + bright centre index line
    const float capW = juce::jmin (36.0f, area.getWidth() - 6.0f), capH = 22.0f;
    const auto cap = juce::Rectangle<float> (capW, capH).withCentre ({ cx, sliderPos });
    g.setColour (juce::Colours::black.withAlpha (t.dark ? 0.55f : 0.22f));
    g.fillRoundedRectangle (cap.translated (0.0f, 2.0f), Theme::controlRadius);

    if (AppSettings::get().creamFaderCaps())
    {
        // Cream cap with a dark index line: the same cap as the app icon, in both themes.
        const auto cream = juce::Colour (0xffe9e3d2);
        g.setGradientFill (juce::ColourGradient (cream.brighter (0.25f), cap.getX(), cap.getY(),
                                                 cream.darker (0.14f), cap.getX(), cap.getBottom(), false));
        g.fillRoundedRectangle (cap, Theme::controlRadius);
        g.setColour (juce::Colours::white.withAlpha (0.7f));
        g.fillRect (cap.getX() + 3.0f, cap.getY() + 1.0f, cap.getWidth() - 6.0f, 1.0f);
        g.setColour (juce::Colours::black.withAlpha (t.dark ? 0.55f : 0.35f));
        g.drawRoundedRectangle (cap.reduced (0.5f), Theme::controlRadius, 1.0f);

        g.setColour (juce::Colour (0xff1a1a1e).withAlpha (0.14f));
        g.fillRect (cap.getX() + 5.0f, cap.getY() + 5.0f, cap.getWidth() - 10.0f, 1.0f);
        g.fillRect (cap.getX() + 5.0f, cap.getBottom() - 6.0f, cap.getWidth() - 10.0f, 1.0f);
        g.setColour (juce::Colour (0xff1a1a1e));
        g.fillRect (cap.getX() + 4.0f, cap.getCentreY() - 1.0f, cap.getWidth() - 8.0f, 2.0f);
    }
    else
    {
        // Graphite cap with grip grooves and a bright index line.
        const auto top = t.dark ? t.raised.brighter (0.18f) : juce::Colours::white;
        const auto bottom = t.dark ? t.raised.darker (0.08f) : juce::Colour (0xffd9d9de);
        g.setGradientFill (juce::ColourGradient (top, cap.getX(), cap.getY(), bottom, cap.getX(), cap.getBottom(), false));
        g.fillRoundedRectangle (cap, Theme::controlRadius);
        g.setColour (t.controlEdge);
        g.drawRoundedRectangle (cap.reduced (0.5f), Theme::controlRadius, 1.0f);

        g.setColour (t.controlEdge.withAlpha (0.55f));
        g.fillRect (cap.getX() + 5.0f, cap.getY() + 5.0f, cap.getWidth() - 10.0f, 1.0f);
        g.fillRect (cap.getX() + 5.0f, cap.getBottom() - 6.0f, cap.getWidth() - 10.0f, 1.0f);
        g.setColour (t.text);
        g.fillRect (cap.getX() + 4.0f, cap.getCentreY() - 1.0f, cap.getWidth() - 8.0f, 2.0f);
    }

    if (slider.hasKeyboardFocus (false))
        Theme::drawFocusRing (g, cap.expanded (3.0f), Theme::controlRadius + 2.0f);
}

juce::Label* OpenMixLookAndFeel::createSliderTextBox (juce::Slider& slider)
{
    class SliderValueLabel final : public juce::Label
    {
    public:
        explicit SliderValueLabel (juce::Slider& owner) : ownerSlider (owner) {}

        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}

        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
        {
            return createIgnoredAccessibilityHandler (*this);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
            {
                if (! ownerSlider.isEnabled())
                    return;
                if (auto* db = dynamic_cast<DbSlider*> (&ownerSlider))
                    db->showCustomValueEditor();
                else if (isEditableOnSingleClick() || isEditableOnDoubleClick())
                    showEditor();
                return;
            }
            juce::Label::mouseDown (e);
        }

    private:
        juce::Slider& ownerSlider;
    };

    auto* label = new SliderValueLabel (slider);
    label->setJustificationType (juce::Justification::centred);
    label->setKeyboardType (juce::TextInputTarget::decimalKeyboard);
    label->setFont (Theme::mono (12.0f));
    label->setColour (juce::Label::textColourId, slider.findColour (juce::Slider::textBoxTextColourId).isTransparent()
                                                     ? Theme::p().text : Theme::p().text);
    label->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    label->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    label->setColour (juce::TextEditor::textColourId, Theme::p().text);
    label->setColour (juce::TextEditor::backgroundColourId, Theme::p().selBg);
    label->setColour (juce::TextEditor::outlineColourId, Theme::p().focus);
    label->setColour (juce::TextEditor::highlightColourId, Theme::p().text.withAlpha (0.25f));
    return label;
}

void OpenMixLookAndFeel::drawCallOutBoxBackground (juce::CallOutBox&, juce::Graphics& g, const juce::Path& path, juce::Image&)
{
    // Popover panels: elevated floating surface with soft shadow and crisp border.
    const auto& t = Theme::p();
    juce::DropShadow (juce::Colours::black.withAlpha (t.dark ? 0.58f : 0.24f), 16, { 0, 4 }).drawForPath (g, path);
    g.setColour (t.panel);
    g.fillPath (path);
    g.setColour (t.line.interpolatedWith (t.controlEdge, 0.55f));
    g.strokePath (path, juce::PathStrokeType (1.0f));
}

juce::Font OpenMixLookAndFeel::getLabelFont (juce::Label& label)
{
    return label.getFont();
}

juce::Font OpenMixLookAndFeel::getPopupMenuFont()
{
    return Theme::ui (14.0f);
}

void OpenMixLookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height)
{
    const auto& t = Theme::p();
    const auto area = juce::Rectangle<int> (width, height).toFloat();
    g.setColour (t.raised);
    g.fillRoundedRectangle (area, Theme::controlRadius);
    g.setColour (t.controlEdge);
    g.drawRoundedRectangle (area.reduced (0.5f), Theme::controlRadius, 1.0f);
    g.setColour (t.text);
    g.setFont (Theme::ui (13.0f));
    g.drawFittedText (text, area.toNearestInt().reduced (8, 4), juce::Justification::centredLeft, 6);
}

juce::Rectangle<int> OpenMixLookAndFeel::getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos,
                                                           juce::Rectangle<int> parentArea)
{
    juce::AttributedString s;
    s.append (tipText, Theme::ui (13.0f));
    juce::TextLayout layout;
    layout.createLayout (s, 360.0f);
    const int w = (int) std::ceil (layout.getWidth()) + 18;
    const int h = (int) std::ceil (layout.getHeight()) + 10;

    return juce::Rectangle<int> (screenPos.x > parentArea.getCentreX() ? screenPos.x - (w + 12) : screenPos.x + 24,
                                 screenPos.y > parentArea.getCentreY() ? screenPos.y - (h + 6) : screenPos.y + 6,
                                 w, h).constrainedWithin (parentArea);
}
