#pragma once

#include <JuceHeader.h>
#include "ui/Fonts.h"

// Design tokens for both themes. Components read Theme::p() at paint time, so switching theme
// is just setDark() + repaint. Direction and reasons: docs/DESIGN.md.
//
// Contrast (WCAG, checked with the antislop contrast script):
//   dark:  text/panel 13.9, textDim/panel 7.5, textFaint/panel 5.0, textFaint/window 5.7,
//          onAccent/accent 8.2 (amber, the only accent), name plates 4.5+ (textOn),
//          white/mute 4.5, controlEdge/panel 3.8 (3:1 bar)
//   light: text/panel 14.3, textDim/panel 8.1, textFaint/panel 5.7, textFaint/window 4.7,
//          onAccent/accent 8.2, name plates 4.5+ (textOn), white/mute 4.5, controlEdge/panel 3.6 (3:1 bar)
namespace Theme
{
    struct Palette
    {
        bool dark;

        juce::Colour window;       // desk surround
        juce::Colour panel;        // channel faceplate
        juce::Colour well;         // recessed areas: pad, fader slot
        juce::Colour meterWell;    // LED meter window (dark in both themes)
        juce::Colour selBg;        // recessed readout / selector surface
        juce::Colour raised;       // button / cap body
        juce::Colour line;         // decorative separators (not a control boundary)
        juce::Colour controlEdge;  // control boundary, >= 3:1 against panel

        juce::Colour text, textDim, textFaint;

        juce::Colour tape;                       // tray icon highlight

        juce::Colour accent, onAccent, accentEdge;   // lamp amber
        juce::Colour mute, onMute;
        juce::Colour focus;

        juce::Colour meterLow, meterMid, meterHigh;
    };

    inline const Palette& darkPalette()
    {
        static const Palette p {
            true,
            juce::Colour (0xff232327), juce::Colour (0xff2b2b30), juce::Colour (0xff1d1d21),
            juce::Colour (0xff101013), juce::Colour (0xff1a1a1e), juce::Colour (0xff3a3a41),
            juce::Colour (0xff3d3d44), juce::Colour (0xff787884),
            juce::Colour (0xffececf0), juce::Colour (0xffb9b9c2), juce::Colour (0xff9696a1),
            juce::Colour (0xffe6dfcc),
            juce::Colour (0xfff0a23b), juce::Colour (0xff1a1a1a), juce::Colour (0xfff0a23b),
            juce::Colour (0xffd9383e), juce::Colour (0xffffffff),
            juce::Colour (0xffececf0),
            juce::Colour (0xff43d13d), juce::Colour (0xfff5c518), juce::Colour (0xffe5484d)
        };
        return p;
    }

    inline const Palette& lightPalette()
    {
        static const Palette p {
            false,
            juce::Colour (0xffcfcfd2), juce::Colour (0xffdedee0), juce::Colour (0xffc4c4c8),
            juce::Colour (0xff16161a), juce::Colour (0xfff4f4f6), juce::Colour (0xffefeff1),
            juce::Colour (0xffb9b9be), juce::Colour (0xff6d6d76),
            juce::Colour (0xff1c1c20), juce::Colour (0xff45454c), juce::Colour (0xff55555e),
            juce::Colour (0xfffbf6e6),
            // Amber is low-contrast on the light panel, so "on" states also get a dark edge.
            juce::Colour (0xfff0a23b), juce::Colour (0xff1a1a1a), juce::Colour (0xff1c1c20),
            juce::Colour (0xffd9383e), juce::Colour (0xffffffff),
            juce::Colour (0xff1c1c20),
            juce::Colour (0xff43d13d), juce::Colour (0xfff5c518), juce::Colour (0xffe5484d)
        };
        return p;
    }

    // The live palette is a copy of the dark or light template. Components read
    // p() at paint time, so switching theme is setDark() + repaint, with no
    // per-component state.
    inline Palette& current()
    {
        static Palette cur = darkPalette();
        return cur;
    }

    inline const Palette& p()                { return current(); }
    inline bool isDark()                     { return p().dark; }

    inline void setDark (bool shouldBeDark)
    {
        current() = shouldBeDark ? darkPalette() : lightPalette();
    }

    // Compact density: narrower strips and buses, tighter gaps, shorter plugin rows.
    // Layout code reads the widths and gaps from here at layout time, so toggling it
    // is setCompact() + a relayout.
    inline bool& compactStorage()            { static bool c = false; return c; }
    inline bool isCompact()                  { return compactStorage(); }
    inline void setCompact (bool compact)    { compactStorage() = compact; }

    // Fold mode: every strip and bus shrinks to its fader, meter, name plate and mute key.
    // A desk-wide view mode like compact (View > Fold the desk, Ctrl+Shift+F, the Fold key).
    inline bool& foldStorage()               { static bool f = false; return f; }
    inline bool isDeskFolded()               { return foldStorage(); }
    inline void setDeskFolded (bool folded)  { foldStorage() = folded; }

    // Name-plate colours a user can pick per channel or output bus (identification, see DESIGN.md).
    // The plate is a solid bar; textOn() picks black or white text for >= 4.5:1 contrast on each one.
    // Indices 0..8 preserve original session ordering; custom RGB colours pack as opaque 0xffRRGGBB (< -1).
    struct TapeColour { const char* name; juce::uint32 argb; };
    inline const TapeColour tapeColours[] {
        { "Grey",     0xff55555d },
        { "Teal",     0xff13808a },
        { "Blue",     0xff2846c8 },
        { "Purple",   0xff6a2ab8 },
        { "Pink",     0xffc0287f },
        { "Olive",    0xff7a7a1a },
        { "Orange",   0xffb0561a },
        { "Red",      0xffc42a2a },
        { "Green",    0xff267f3c },
        { "Charcoal", 0xff2b2b33 },
        { "Slate",    0xff3b506b },
        { "Navy",     0xff1e3a8a },
        { "Cyan",     0xff0e9fb8 },
        { "Sky",      0xff4ab3f4 },
        { "Indigo",   0xff4338ca },
        { "Violet",   0xff8b2fc9 },
        { "Lavender", 0xffb494f6 },
        { "Magenta",  0xffa81c83 },
        { "Rose",     0xfff46890 },
        { "Crimson",  0xff8f1d2c },
        { "Coral",    0xfff46d3b },
        { "Amber",    0xffe8a317 },
        { "Lime",     0xff6da817 },
        { "Mint",     0xff1fb88a },
        { "Brown",    0xff734626 },
        { "Tape",     0xffe6dfcc },
    };
    constexpr int numTapeColours = (int) std::size (tapeColours);

    inline bool isCustomTapeColour (int value) noexcept
    {
        return value < -1 && (((juce::uint32) value & 0xff000000u) == 0xff000000u);
    }

    inline int packCustomTapeColour (juce::Colour c) noexcept
    {
        juce::uint32 argb = c.withAlpha ((juce::uint8) 0xff).getARGB();
        if (argb == 0xffffffffu)
            argb = 0xfffffffeu;   // keep -1 reserved for "Default" on output buses
        return (int) argb;
    }

    inline int sanitizeStripColour (int raw, int fallback = 0) noexcept
    {
        return (isCustomTapeColour (raw) || juce::isPositiveAndBelow (raw, numTapeColours)) ? raw : fallback;
    }

    inline int sanitizeBusColour (int raw, int fallback = -1) noexcept
    {
        return raw == -1 ? -1 : sanitizeStripColour (raw, fallback);
    }

    inline juce::Colour tapeColour (int index)
    {
        if (isCustomTapeColour (index))
            return juce::Colour ((juce::uint32) index);
        return juce::Colour (tapeColours[juce::isPositiveAndBelow (index, numTapeColours) ? index : 0].argb);
    }
    inline juce::Colour nameBarColour (int index) { return tapeColour (index); }

    // WCAG relative luminance, for picking text colours by measured contrast.
    inline double luminance (juce::Colour c)
    {
        auto lin = [] (float v) { return v <= 0.03928f ? v / 12.92 : std::pow ((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * lin (c.getFloatRed()) + 0.7152 * lin (c.getFloatGreen()) + 0.0722 * lin (c.getFloatBlue());
    }

    // White text on every plate colour except Tape and White, which use black text.
    inline juce::Colour textOn (juce::Colour background)
    {
        const auto argb = background.withAlpha ((juce::uint8) 0xff).getARGB();
        const bool isTapeOrWhite = (argb == 0xffe6dfccu || argb == 0xffffffffu || argb == 0xfffffffeu);
        return isTapeOrWhite ? juce::Colour (0xff141414) : juce::Colours::white;
    }

    // Bus name bars: default saturated hues per slot, echoing the mockup
    // (A1 dark gold, B1 red, B2 green). Users can override any bus with tapeColours or a custom colour.
    inline const juce::Colour busColours[] {
        juce::Colour (0xff7a6c12), juce::Colour (0xff8a6d1f), juce::Colour (0xff5f5610),
        juce::Colour (0xffc22e2e), juce::Colour (0xff1e7a4c), juce::Colour (0xff1e5f8a),
        juce::Colour (0xff6f5c16), juce::Colour (0xff5c358a),
    };
    inline juce::Colour busColour (int index)
    {
        return busColours[(size_t) juce::jlimit (0, (int) std::size (busColours) - 1, index)];
    }
    inline juce::Colour busBarColour (int slotIndex, int colourChoice)
    {
        return colourChoice == -1 ? busColour (slotIndex) : tapeColour (colourChoice);
    }

    // Spacing scale and shapes
    constexpr int s1 = 4, s2 = 8, s3 = 12, s4 = 16, s5 = 24;
    constexpr float controlRadius = 4.5f;
    constexpr float panelRadius = 6.0f;

    // Typography (embedded Inter + JetBrains Mono with smooth Direct2D outline AA)
    inline juce::Font ui (float size, bool semibold = false)
    {
        return Fonts::ui (size, semibold);
    }

    inline juce::Font mono (float size)
    {
        return Fonts::mono (size);
    }

    // Small-caps section legend ("INPUT", "INSERT")
    inline void drawLegend (juce::Graphics& g, const juce::String& label, juce::Rectangle<int> area,
                            juce::Justification just = juce::Justification::centredLeft)
    {
        g.setColour (p().textFaint);
        g.setFont (ui (10.0f, true).withExtraKerningFactor (0.04f));
        g.drawFittedText (label.toUpperCase(), area, just, 1, 0.75f);   // squeezes a little before it shortens
    }

    // Clickable collapsible section header with vector disclosure chevron and active-state dot when collapsed.
    inline void drawCollapsibleLegend (juce::Graphics& g, const juce::String& label, juce::Rectangle<int> area,
                                       bool collapsed, bool hovered = false, bool hasActiveSummary = false,
                                       int centreX = -1)   // >= 0: centre the label on this x (the column's middle) where it fits
    {
        if (area.isEmpty())
            return;
        const auto& t = p();
        if (hovered)
        {
            g.setColour (t.text.withAlpha (t.dark ? 0.07f : 0.05f));
            g.fillRoundedRectangle (area.toFloat(), 3.0f);
        }

        const auto chevBox = area.withWidth (12).toFloat().withSizeKeepingCentre (6.0f, 6.0f);
        juce::Path chev;
        if (collapsed)
        {
            chev.startNewSubPath (chevBox.getX() + 1.5f, chevBox.getY() + 0.5f);
            chev.lineTo (chevBox.getRight() - 1.0f, chevBox.getCentreY());
            chev.lineTo (chevBox.getX() + 1.5f, chevBox.getBottom() - 0.5f);
        }
        else
        {
            chev.startNewSubPath (chevBox.getX() + 0.5f, chevBox.getY() + 1.5f);
            chev.lineTo (chevBox.getCentreX(), chevBox.getBottom() - 1.0f);
            chev.lineTo (chevBox.getRight() - 0.5f, chevBox.getY() + 1.5f);
        }
        g.setColour (hovered ? t.text : t.textDim);
        g.strokePath (chev, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (hovered ? t.text : (collapsed ? t.textDim : t.textFaint));
        g.setFont (ui (10.0f, true).withExtraKerningFactor (0.04f));
        auto textArea = area.reduced (13, 0);
        if (centreX >= 0)
        {
            const int w = juce::jmin (textArea.getWidth(), (int) std::ceil (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), label.toUpperCase())) + 2);
            const int x = juce::jlimit (textArea.getX(), textArea.getRight() - w, centreX - w / 2);
            textArea = textArea.withX (x).withWidth (w);
        }
        g.drawText (label.toUpperCase(), textArea, juce::Justification::centred, true);

        if (collapsed && hasActiveSummary)
        {
            const auto dot = area.withLeft (area.getRight() - 11).toFloat().withSizeKeepingCentre (5.5f, 5.5f);
            g.setColour (t.accent);
            g.fillEllipse (dot);
        }
    }

    // 2 px focus ring in the theme's focus colour (R-32)
    inline void drawFocusRing (juce::Graphics& g, juce::Rectangle<float> area, float radius = controlRadius)
    {
        g.setColour (p().focus);
        g.drawRoundedRectangle (area.reduced (1.0f), radius, 2.0f);
    }

    // Module panel behind a strip, bus or the soundboard: flat, with a one-pixel edge.
    inline void drawFaceplate (juce::Graphics& g, juce::Rectangle<float> area)
    {
        const auto& t = p();
        g.setColour (t.panel);
        g.fillRoundedRectangle (area, panelRadius - 1.0f);
        if (t.dark && area.getHeight() > 24.0f)
        {
            g.setColour (juce::Colours::white.withAlpha (0.03f));
            g.fillRect (area.getX() + 4.0f, area.getY() + 1.0f, juce::jmax (0.0f, area.getWidth() - 8.0f), 1.0f);
        }
        g.setColour (t.line);
        g.drawRoundedRectangle (area.reduced (0.5f), panelRadius - 1.0f, 1.0f);
    }
}
