#include "ui/SimpleProcessorsVisual.h"
#include "engine/MixerEngine.h"
#include "dsp/Biquad.h"
#include "dsp/Dynamics.h"
#include "dsp/Denoiser.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <cmath>
#include <numbers>

namespace
{
    struct OverviewItem
    {
        juce::String label, value;
        bool highlight = false;
    };

    float freqToX (float hz, float x0, float w, float fMin, float fMax) noexcept
    {
        const float norm = std::log (std::clamp (hz, fMin, fMax) / fMin) / std::log (fMax / fMin);
        return x0 + norm * w;
    }

    float xToFreq (float x, float x0, float w, float fMin, float fMax) noexcept
    {
        const float norm = std::clamp ((x - x0) / std::max (1.0f, w), 0.0f, 1.0f);
        return fMin * std::pow (fMax / fMin, norm);
    }

    float dbToY (float db, float y0, float h, float dbMin, float dbMax) noexcept
    {
        const float norm = std::clamp ((db - dbMin) / std::max (0.01f, dbMax - dbMin), 0.0f, 1.0f);
        return y0 + (1.0f - norm) * h;
    }

    float yToDb (float y, float y0, float h, float dbMin, float dbMax) noexcept
    {
        const float norm = std::clamp (1.0f - (y - y0) / std::max (1.0f, h), 0.0f, 1.0f);
        return dbMin + norm * (dbMax - dbMin);
    }

    float linearToX (float v, float x0, float w, float vMin, float vMax) noexcept
    {
        const float norm = std::clamp ((v - vMin) / std::max (0.01f, vMax - vMin), 0.0f, 1.0f);
        return x0 + norm * w;
    }

    float xToLinear (float x, float x0, float w, float vMin, float vMax) noexcept
    {
        const float norm = std::clamp ((x - x0) / std::max (1.0f, w), 0.0f, 1.0f);
        return vMin + norm * (vMax - vMin);
    }

    juce::String formatHzShort (float hz)
    {
        if (hz >= 1000.0f)
            return juce::String (hz / 1000.0f, hz >= 10000.0f ? 0 : 1) + "k";
        return juce::String (juce::roundToInt (hz));
    }

    juce::String formatSignedDb (float db)
    {
        if (std::abs (db) < 0.05f)
            return "0.0";
        return (db > 0.0f ? "+" : "") + juce::String (db, 1);
    }

    juce::Rectangle<int> drawVisualFrame (juce::Graphics& g, juce::Rectangle<int> bounds,
                                          std::initializer_list<OverviewItem> items, bool active)
    {
        const auto& t = Theme::p();
        const auto outer = bounds.toFloat();
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (outer, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (outer.reduced (0.5f), Theme::controlRadius, 1.0f);

        auto overview = bounds.removeFromTop (24).reduced (8, 0);
        g.setColour (t.line);
        g.fillRect (bounds.getX() + 1, bounds.getY(), bounds.getWidth() - 2, 1);

        const int badgeW = 54;
        auto badgeArea = overview.removeFromRight (badgeW);
        const auto badgeRect = badgeArea.withSizeKeepingCentre (50, 15).toFloat();
        g.setColour (active ? t.accent.withAlpha (0.18f) : t.raised.withAlpha (0.7f));
        g.fillRoundedRectangle (badgeRect, 3.0f);
        g.setColour (active ? t.accent : t.textFaint);
        g.setFont (Theme::ui (9.5f, true).withExtraKerningFactor (0.04f));
        g.drawText (active ? "ACTIVE" : "BYPASS", badgeRect, juce::Justification::centred);

        const int count = (int) items.size();
        if (count > 0 && overview.getWidth() > 40)
        {
            const int cellW = overview.getWidth() / count;
            for (const auto& item : items)
            {
                auto cell = overview.removeFromLeft (cellW);
                const int lblW = juce::jmin (cell.getWidth() / 2,
                                             juce::GlyphArrangement::getStringWidthInt (Theme::ui (9.5f, true), item.label) + 4);
                g.setFont (Theme::ui (9.5f, true));
                g.setColour (t.textFaint);
                g.drawText (item.label, cell.removeFromLeft (lblW), juce::Justification::centredLeft, true);

                g.setFont (Theme::mono (10.0f));
                g.setColour (! active ? t.textFaint : (item.highlight ? t.accent : t.text));
                g.drawText (item.value, cell, juce::Justification::centredLeft, true);
            }
        }

        return bounds.reduced (10, 7);
    }

    void drawNodeHandle (juce::Graphics& g, juce::Point<float> pt, const juce::String& tag,
                         bool active, bool hovered, bool dragging, bool diamond = false)
    {
        const auto& t = Theme::p();
        const auto col = active ? t.accent : t.textDim;
        const float r = dragging ? 6.5f : (hovered ? 6.0f : 5.0f);

        if (hovered || dragging)
        {
            g.setColour (col.withAlpha (0.26f));
            g.fillEllipse (pt.x - (r + 3.5f), pt.y - (r + 3.5f), (r + 3.5f) * 2.0f, (r + 3.5f) * 2.0f);
        }

        if (diamond)
        {
            juce::Path d;
            d.startNewSubPath (pt.x, pt.y - r);
            d.lineTo (pt.x + r, pt.y);
            d.lineTo (pt.x, pt.y + r);
            d.lineTo (pt.x - r, pt.y);
            d.closeSubPath();
            g.setColour (dragging ? col : t.panel);
            g.fillPath (d);
            g.setColour (col);
            g.strokePath (d, juce::PathStrokeType (1.5f));
        }
        else
        {
            g.setColour (dragging ? col : t.panel);
            g.fillEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
            g.setColour (col);
            g.drawEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, 1.6f);
        }

        if (tag.isNotEmpty())
        {
            g.setFont (Theme::ui (9.5f, true));
            g.setColour (dragging ? t.onAccent : (active ? t.text : t.textDim));
            g.drawText (tag, juce::Rectangle<float> (pt.x - 10.0f, pt.y - r - 12.0f, 20.0f, 11.0f),
                        juce::Justification::centred);
        }
    }

    void drawFloatingTag (juce::Graphics& g, juce::Rectangle<float> plot, juce::Point<float> anchor,
                          const juce::String& text)
    {
        const auto& t = Theme::p();
        const auto font = Theme::mono (10.0f);
        const int w = juce::GlyphArrangement::getStringWidthInt (font, text) + 10;
        const int h = 16;
        float x = anchor.x + 10.0f;
        if (x + (float) w > plot.getRight())
            x = anchor.x - 10.0f - (float) w;
        float y = anchor.y - 22.0f;
        if (y < plot.getY())
            y = anchor.y + 8.0f;

        const juce::Rectangle<float> box (x, y, (float) w, (float) h);
        g.setColour (t.panel.withAlpha (0.94f));
        g.fillRoundedRectangle (box, 3.0f);
        g.setColour (t.accent);
        g.drawRoundedRectangle (box, 3.0f, 1.0f);
        g.setFont (font);
        g.setColour (t.text);
        g.drawText (text, box, juce::Justification::centred);
    }

    void drawRightReductionBar (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& title,
                                float reductionDb, float maxDb, bool active, const juce::Colour& barCol)
    {
        const auto& t = Theme::p();
        g.setFont (Theme::ui (9.5f, true));
        g.setColour (t.textFaint);
        g.drawText (title, area.removeFromTop (12), juce::Justification::centred);

        auto readout = area.removeFromBottom (14);
        auto track = area.reduced (12, 3).toFloat();
        g.setColour (t.well);
        g.fillRoundedRectangle (track, 2.0f);
        g.setColour (t.line);
        g.drawRoundedRectangle (track.reduced (0.5f), 2.0f, 1.0f);

        const float frac = juce::jlimit (0.0f, 1.0f, reductionDb / std::max (1.0f, maxDb));
        if (frac > 0.005f)
        {
            auto inner = track.reduced (1.0f);
            g.setColour (active ? barCol : barCol.withAlpha (0.4f));
            g.fillRoundedRectangle (inner.withHeight (inner.getHeight() * frac), 1.5f);
        }

        g.setFont (Theme::mono (10.0f));
        g.setColour (active && reductionDb > 0.1f ? barCol : t.textFaint);
        g.drawText (reductionDb < 0.05f ? juce::String ("0.0") : "-" + juce::String (reductionDb, 1),
                    readout, juce::Justification::centred);
    }

    juce::String simpleEqTag (int band, omx::EqShape sh)
    {
        if (sh == omx::EqShape::LowShelf) return "LS";
        if (sh == omx::EqShape::HighShelf) return "HS";
        return juce::String (band + 1);
    }
}

//==============================================================================
// SimpleEqVisual

SimpleEqVisual::SimpleEqVisual (MixerEngine& e, ProcessingParams& p, bool hasFilters,
                                std::function<void()> onEdit, std::function<void (int)> onSelectBand)
    : engine (e), fx (p), showFilters (hasFilters), notifyEdit (std::move (onEdit)), onSelect (std::move (onSelectBand))
{
    rtaDb.fill (kRtaFloorDb);
    fx.eqRtaActive.fetch_add (1, std::memory_order_relaxed);
    makeClickable (*this);
    setTooltip ("Eight bands over the live sound. Drag a handle to move it, scroll to change its width, "
                "double-click to reset it.");
    startTimerHz (25);
}

SimpleEqVisual::~SimpleEqVisual()
{
    stopTimer();
    fx.eqRtaActive.fetch_sub (1, std::memory_order_relaxed);
}

void SimpleEqVisual::setSelected (int band)
{
    selected = juce::jlimit (0, omx::kEqLegacyBands - 1, band);
    repaint();
}

void SimpleEqVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool active = fx.eqOn.load();
    const bool hpfOn = showFilters && fx.hpfOn.load();
    const bool lpfOn = showFilters && fx.lpfOn.load();
    const size_t sb = (size_t) selected;
    const float selDb = fx.eqDb[sb].load(), selHz = fx.eqHz[sb].load(), selQ = fx.eqQ[sb].load();
    const auto selShape = (omx::EqShape) std::clamp (fx.eqShape[sb].load(), 0, (int) omx::EqShape::FlatTilt);
    const bool selBell = selShape == omx::EqShape::Bell;

    juce::Rectangle<int> inner;
    if (showFilters)
        inner = drawVisualFrame (g, getLocalBounds(),
            {
                { "HPF",  hpfOn ? formatHzShort (fx.hpfHz.load()) + " Hz" : "Off", hpfOn },
                { "BAND", simpleEqTag (selected, selShape), true },
                { "GAIN", formatSignedDb (selDb) + " dB", std::abs (selDb) >= 0.1f },
                { "FREQ", formatHzShort (selHz) + " Hz", false },
                { "Q",    selBell ? juce::String (selQ, 2) : juce::String (omx::eqShapeShortName (selShape)), false },
                { "LPF",  lpfOn ? formatHzShort (fx.lpfHz.load()) + " Hz" : "Off", lpfOn }
            }, active || hpfOn || lpfOn);
    else
        inner = drawVisualFrame (g, getLocalBounds(),
            {
                { "BAND", simpleEqTag (selected, selShape), true },
                { "GAIN", formatSignedDb (selDb) + " dB", std::abs (selDb) >= 0.1f },
                { "FREQ", formatHzShort (selHz) + " Hz", false },
                { "Q",    selBell ? juce::String (selQ, 2) : juce::String (omx::eqShapeShortName (selShape)), false }
            }, active);

    inner.removeFromBottom (13);
    inner.removeFromLeft (24);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    const float fGrid[] { 30.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f };
    for (const float f : fGrid)
    {
        const float x = freqToX (f, plot.getX(), plot.getWidth(), kFMin, kFMax);
        g.setColour (t.line.withAlpha (f == 100.0f || f == 1000.0f || f == 10000.0f ? 0.55f : 0.25f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
    }
    const std::pair<float, const char*> fLabels[] {
        { 50.0f, "50" }, { 100.0f, "100" }, { 500.0f, "500" },
        { 1000.0f, "1k" }, { 5000.0f, "5k" }, { 10000.0f, "10k" }
    };
    g.setFont (Theme::mono (10.0f));
    g.setColour (t.textFaint);
    for (const auto& [f, lbl] : fLabels)
    {
        const float x = freqToX (f, plot.getX(), plot.getWidth(), kFMin, kFMax);
        g.drawText (lbl, juce::Rectangle<float> (x - 16.0f, plot.getBottom() + 2.0f, 32.0f, 11.0f),
                    juce::Justification::centred);
    }

    for (const float db : { -12.0f, -6.0f, 0.0f, 6.0f, 12.0f })
    {
        const float y = dbToY (db, plot.getY(), plot.getHeight(), kDbMin, kDbMax);
        g.setColour (db == 0.0f ? t.controlEdge.withAlpha (0.55f) : t.line.withAlpha (0.3f));
        g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);
        if (db == -12.0f || db == 0.0f || db == 12.0f)
        {
            g.setColour (t.textFaint);
            g.drawText (db > 0 ? "+12" : db < 0 ? "-12" : "0",
                        juce::Rectangle<float> (plot.getX() - 25.0f, y - 6.0f, 22.0f, 12.0f),
                        juce::Justification::centredRight);
        }
    }

    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
    struct BandEval
    {
        std::array<Biquad, omx::ParametricEq::kMaxStagesPerBand> st {};
        int count = 0;
        bool on = true;
    };
    std::array<BandEval, omx::kEqBands> bands;
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        const auto bi = (size_t) b;
        bands[bi].on = fx.eqBandOn[bi].load();
        const auto sh = (omx::EqShape) std::clamp (fx.eqShape[bi].load(), 0, (int) omx::EqShape::FlatTilt);
        const auto sl = (omx::EqSlope) std::clamp (fx.eqSlope[bi].load(), 0, (int) omx::EqSlope::dB96);
        bands[bi].count = bands[bi].on
            ? omx::ParametricEq::buildBandStages (bands[bi].st, sr, fx.eqDb[bi].load(),
                                                  fx.eqHz[bi].load(), fx.eqQ[bi].load(), sh, sl)
            : 0;
    }
    Biquad qHpf, qLpf;
    if (hpfOn) qHpf.setHighPass (sr, fx.hpfHz.load());
    if (lpfOn) qLpf.setLowPass (sr, fx.lpfHz.load());

    const int steps = std::clamp ((int) plot.getWidth(), 80, 300);
    const float zeroY = dbToY (0.0f, plot.getY(), plot.getHeight(), kDbMin, kDbMax);
    juce::Path totalCurve, fillArea, selectedCurve;
    const bool showSelected = active && bands[sb].count > 0;

    for (int i = 0; i <= steps; ++i)
    {
        const float frac = (float) i / (float) steps;
        const float x = plot.getX() + frac * plot.getWidth();
        const float hz = kFMin * std::pow (kFMax / kFMin, frac);

        float totalDb = active ? fx.eqOutputGainDb.load() : 0.0f;
        if (active)
            for (const auto& b : bands)
                totalDb += omx::ParametricEq::evalStagesDb (b.st, b.count, hz, sr);
        if (hpfOn) totalDb += omx::ParametricEq::evalBiquadDb (qHpf, hz, sr);
        if (lpfOn) totalDb += omx::ParametricEq::evalBiquadDb (qLpf, hz, sr);

        const float y = dbToY (std::clamp (totalDb, kDbMin, kDbMax), plot.getY(), plot.getHeight(), kDbMin, kDbMax);
        const float ys = dbToY (std::clamp (omx::ParametricEq::evalStagesDb (bands[sb].st, bands[sb].count, hz, sr),
                                            kDbMin, kDbMax),
                                plot.getY(), plot.getHeight(), kDbMin, kDbMax);
        if (i == 0)
        {
            totalCurve.startNewSubPath (x, y);
            fillArea.startNewSubPath (x, zeroY);
            fillArea.lineTo (x, y);
            selectedCurve.startNewSubPath (x, ys);
        }
        else
        {
            totalCurve.lineTo (x, y);
            fillArea.lineTo (x, y);
            selectedCurve.lineTo (x, ys);
        }
    }
    fillArea.lineTo (plot.getRight(), zeroY);
    fillArea.closeSubPath();

    g.saveState();
    g.reduceClipRegion (plot.toNearestInt());

    if (hasRtaSignal)
    {
        juce::Path rtaFill, rtaStroke;
        for (int i = 0; i < kRtaPoints; ++i)
        {
            const float frac = (float) i / (float) (kRtaPoints - 1);
            const float rx = plot.getX() + frac * plot.getWidth();
            const float norm = juce::jlimit (0.0f, 1.0f, (rtaDb[(size_t) i] - kRtaFloorDb) / (0.0f - kRtaFloorDb));
            const float ry = plot.getBottom() - norm * plot.getHeight();
            if (i == 0)
            {
                rtaFill.startNewSubPath (rx, plot.getBottom());
                rtaFill.lineTo (rx, ry);
                rtaStroke.startNewSubPath (rx, ry);
            }
            else
            {
                rtaFill.lineTo (rx, ry);
                rtaStroke.lineTo (rx, ry);
            }
        }
        rtaFill.lineTo (plot.getRight(), plot.getBottom());
        rtaFill.closeSubPath();

        const auto rtaCol = t.meterLow.interpolatedWith (t.accent, 0.28f);
        g.setColour (rtaCol.withAlpha (t.dark ? 0.14f : 0.11f));
        g.fillPath (rtaFill);
        g.setColour (rtaCol.withAlpha (t.dark ? 0.44f : 0.36f));
        g.strokePath (rtaStroke, juce::PathStrokeType (1.15f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    const auto curveCol = (active || hpfOn || lpfOn) ? t.accent : t.textFaint;
    g.setColour (curveCol.withAlpha (active ? 0.16f : 0.08f));
    g.fillPath (fillArea);

    if (showSelected)
    {
        g.setColour (t.accent.withAlpha (0.30f));
        g.strokePath (selectedCurve, juce::PathStrokeType (1.0f));
    }

    g.setColour (curveCol);
    g.strokePath (totalCurve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.restoreState();

    if (hpfOn) drawNodeHandle (g, nodePos (kHpf), "HP", true, hovered == kHpf, dragging == kHpf, true);
    if (lpfOn) drawNodeHandle (g, nodePos (kLpf), "LP", true, hovered == kLpf, dragging == kLpf, true);
    for (int b = 0; b < omx::kEqLegacyBands; ++b)
    {
        if (b != selected)
        {
            const auto sh = (omx::EqShape) std::clamp (fx.eqShape[(size_t) b].load(), 0, (int) omx::EqShape::FlatTilt);
            drawNodeHandle (g, nodePos (b), simpleEqTag (b, sh), active, hovered == b, dragging == b);
        }
    }
    drawNodeHandle (g, nodePos (selected), simpleEqTag (selected, selShape), active, true, dragging == selected);

    if (dragging != kNone)
    {
        juce::String readout;
        if (dragging == kHpf)      readout = "HPF " + formatHzShort (fx.hpfHz.load()) + " Hz";
        else if (dragging == kLpf) readout = "LPF " + formatHzShort (fx.lpfHz.load()) + " Hz";
        else readout = formatHzShort (fx.eqHz[(size_t) dragging].load()) + " Hz  "
                     + formatSignedDb (fx.eqDb[(size_t) dragging].load()) + " dB";
        drawFloatingTag (g, plot, nodePos (dragging), readout);
    }
}

void SimpleEqVisual::mouseMove (const juce::MouseEvent& e)
{
    const auto h = hitTestNode (e.position);
    if (h != hovered) { hovered = h; repaint(); }
}

void SimpleEqVisual::mouseExit (const juce::MouseEvent&)
{
    if (hovered != kNone) { hovered = kNone; repaint(); }
}

void SimpleEqVisual::mouseDown (const juce::MouseEvent& e)
{
    const int hit = hitTestNode (e.position);
    if (e.mods.isPopupMenu())
    {
        if (hit == kNone)
            return;
        juce::Component::SafePointer<SimpleEqVisual> safe (this);
        const auto targetRect = localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20));
        if (hit == kHpf || hit == kLpf)
        {
            const bool isHpf = (hit == kHpf);
            showCustomValuePopup (
                this, targetRect,
                isHpf ? "High-pass cutoff" : "Low-pass cutoff",
                juce::String (juce::roundToInt (isHpf ? fx.hpfHz.load() : fx.lpfHz.load())) + " Hz",
                isHpf ? "20 .. 1000 Hz" : "1k .. 20k Hz",
                [safe, isHpf] (const juce::String& txt)
                {
                    if (safe == nullptr) return;
                    const auto t = txt.trim();
                    double v = t.getDoubleValue();
                    if (t.containsIgnoreCase ("k") || (! isHpf && v > 0.0 && v < 100.0)) v *= 1000.0;
                    if (isHpf) safe->fx.hpfHz.store (std::clamp ((float) v, 20.0f, 1000.0f));
                    else       safe->fx.lpfHz.store (std::clamp ((float) v, 1000.0f, 20000.0f));
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                },
                [safe, isHpf]
                {
                    if (safe == nullptr) return;
                    if (isHpf) safe->fx.hpfHz.store (80.0f);
                    else       safe->fx.lpfHz.store (18000.0f);
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                });
        }
        else if (hit >= 0 && hit < omx::kEqLegacyBands)
        {
            select (hit);
            showCustomValuePopup (
                this, targetRect,
                "Band " + juce::String (hit + 1) + " gain",
                juce::String (fx.eqDb[(size_t) hit].load(), 1) + " dB",
                "-24 .. +24 dB",
                [safe, hit] (const juce::String& txt)
                {
                    if (safe == nullptr) return;
                    safe->fx.eqUsed[(size_t) hit].store (true);
                    safe->fx.eqBandOn[(size_t) hit].store (true);
                    safe->fx.eqDb[(size_t) hit].store (std::clamp (txt.trim().trimCharactersAtStart ("+ ").getFloatValue(),
                                                                   -omx::kEqMaxDb, omx::kEqMaxDb));
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                },
                [safe, hit]
                {
                    if (safe == nullptr) return;
                    safe->fx.eqDb[(size_t) hit].store (0.0f);
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                });
        }
        return;
    }

    dragging = hit;
    hovered = dragging;
    if (dragging >= 0 && dragging < omx::kEqLegacyBands)
        select (dragging);
    if (dragging != kNone)
        applyDrag (e.position);
}

void SimpleEqVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging != kNone)
        applyDrag (e.position);
}

void SimpleEqVisual::mouseUp (const juce::MouseEvent&)
{
    if (dragging != kNone) { dragging = kNone; repaint(); }
}

void SimpleEqVisual::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    int band = hitTestNode (e.position);
    if (band < 0 || band >= omx::kEqLegacyBands)
        band = selected;
    if (wheel.deltaY == 0.0f)
        return;
    select (band);
    fx.eqUsed[(size_t) band].store (true);
    fx.eqBandOn[(size_t) band].store (true);
    auto& q = fx.eqQ[(size_t) band];
    q.store (std::clamp (q.load() * std::pow (1.25f, wheel.deltaY * 4.0f), omx::kEqMinQ, omx::kEqMaxQ));
    if (notifyEdit) notifyEdit();
    repaint();
}

void SimpleEqVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    const int node = hitTestNode (e.position);
    if (node == kNone)
        return;
    if (node == kHpf)      fx.hpfHz.store (80.0f);
    else if (node == kLpf) fx.lpfHz.store (18000.0f);
    else if (node >= 0 && node < omx::kEqLegacyBands)
    {
        fx.eqDb[(size_t) node].store (0.0f);
        fx.eqHz[(size_t) node].store (omx::kEqDefaultHz[(size_t) node]);
        fx.eqQ[(size_t) node].store (omx::kEqDefaultQ);
    }
    if (notifyEdit) notifyEdit();
    repaint();
}

void SimpleEqVisual::timerCallback()
{
    if (fx.eqRtaRing == nullptr)
        return;
    const auto& ring = *fx.eqRtaRing;
    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
    const int wp = fx.eqRtaWritePos.load (std::memory_order_acquire) & (ProcessingParams::kRtaRingSize - 1);
    fftData.fill (0.0f);
    float peak = 0.0f;
    for (int i = 0; i < kFftSize; ++i)
    {
        const float s = ring[(size_t) ((wp - kFftSize + i) & (ProcessingParams::kRtaRingSize - 1))];
        fftData[(size_t) i] = s;
        peak = std::max (peak, std::abs (s));
    }

    if (peak < 1.0e-5f)
    {
        if (! hasRtaSignal)
            return;
        bool anyAbove = false;
        for (float& v : rtaDb)
        {
            v = std::max (kRtaFloorDb, v - 2.4f);
            anyAbove = anyAbove || v > kRtaFloorDb + 0.5f;
        }
        hasRtaSignal = anyAbove;
        repaint();
        return;
    }

    rtaWindow.multiplyWithWindowingTable (fftData.data(), (size_t) kFftSize);
    rtaFft.performFrequencyOnlyForwardTransform (fftData.data());

    const int numBins = kFftSize / 2;
    const float normScale = 2.0f / (float) kFftSize;
    for (int p = 0; p < kRtaPoints; ++p)
    {
        const float f0 = kFMin * std::pow (kFMax / kFMin, (float) p / (float) kRtaPoints);
        const float f1 = kFMin * std::pow (kFMax / kFMin, (float) (p + 1) / (float) kRtaPoints);
        const int b0 = std::clamp ((int) std::floor (f0 * (float) kFftSize / (float) sr), 1, numBins - 1);
        const int b1 = std::clamp ((int) std::ceil  (f1 * (float) kFftSize / (float) sr), b0, numBins - 1);
        float mag = 0.0f;
        for (int b = b0; b <= b1; ++b)
            mag = std::max (mag, fftData[(size_t) b] * normScale);

        const float fc = std::sqrt (f0 * f1);
        const float tiltDb = 3.0f * std::log2 (std::max (fc, 20.0f) / 1000.0f);
        const float target = std::clamp (juce::Decibels::gainToDecibels (mag, kRtaFloorDb) + tiltDb, kRtaFloorDb, 0.0f);
        const float cur = rtaDb[(size_t) p];
        rtaDb[(size_t) p] = target > cur ? (cur + 0.58f * (target - cur))
                                         : std::max (kRtaFloorDb, cur - 1.9f);
    }
    hasRtaSignal = true;
    repaint();
}

void SimpleEqVisual::select (int band)
{
    if (band == selected)
        return;
    selected = band;
    if (onSelect) onSelect (band);
    repaint();
}

juce::Point<float> SimpleEqVisual::nodePos (int n) const noexcept
{
    if (n == kHpf || n == kLpf)
        return { freqToX ((n == kHpf ? fx.hpfHz : fx.lpfHz).load(), plot.getX(), plot.getWidth(), kFMin, kFMax),
                 dbToY (-3.0f, plot.getY(), plot.getHeight(), kDbMin, kDbMax) };
    if (n < 0 || n >= omx::kEqLegacyBands)
        return {};
    return { freqToX (fx.eqHz[(size_t) n].load(), plot.getX(), plot.getWidth(), kFMin, kFMax),
             dbToY (fx.eqDb[(size_t) n].load(), plot.getY(), plot.getHeight(), kDbMin, kDbMax) };
}

int SimpleEqVisual::hitTestNode (juce::Point<float> pt) const noexcept
{
    if (plot.isEmpty())
        return kNone;
    int best = kNone;
    float bestD = 14.0f;
    auto test = [&] (int n)
    {
        const float d = pt.getDistanceFrom (nodePos (n));
        if (d < bestD) { bestD = d; best = n; }
    };
    test (selected);
    for (int b = 0; b < omx::kEqLegacyBands; ++b)
        if (b != selected) test (b);
    if (showFilters && fx.hpfOn.load()) test (kHpf);
    if (showFilters && fx.lpfOn.load()) test (kLpf);
    return best;
}

void SimpleEqVisual::applyDrag (juce::Point<float> pt)
{
    auto quantize = [] (float v, float step) { return std::round (v / step) * step; };
    const float hz = xToFreq (pt.x, plot.getX(), plot.getWidth(), kFMin, kFMax);
    if (dragging == kHpf)
        fx.hpfHz.store (std::clamp (quantize (hz, 1.0f), 20.0f, 1000.0f));
    else if (dragging == kLpf)
        fx.lpfHz.store (std::clamp (quantize (hz, 10.0f), 1000.0f, 20000.0f));
    else if (dragging >= 0 && dragging < omx::kEqLegacyBands)
    {
        fx.eqUsed[(size_t) dragging].store (true);
        fx.eqBandOn[(size_t) dragging].store (true);
        fx.eqHz[(size_t) dragging].store (std::clamp (quantize (hz, hz >= 1000.0f ? 10.0f : 1.0f),
                                                      omx::eqMinHz (dragging), omx::eqMaxHz (dragging)));
        fx.eqDb[(size_t) dragging].store (std::clamp (quantize (yToDb (pt.y, plot.getY(), plot.getHeight(), kDbMin, kDbMax), 0.1f),
                                                      -omx::kEqMaxDb, omx::kEqMaxDb));
    }
    else
        return;
    if (notifyEdit) notifyEdit();
    repaint();
}

//==============================================================================
// SimpleCompVisual

SimpleCompVisual::SimpleCompVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
{
    makeClickable (*this);
    setTooltip ("Drag T sideways for the threshold, or R up and down for the ratio. The knobs below set how fast it reacts.");
}

void SimpleCompVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool active = fx.compOn.load();
    omx::Compressor c;
    fx.syncToComp (c);
    const bool isTtm = c.style == (int) omx::Compressor::Style::TTM;
    const float thr = c.thresholdDb, ratio = c.ratio, knee = c.kneeDb;
    const float makeup = c.makeupDb();
    const float gr = getGrDb ? getGrDb() : 0.0f;

    auto inner = drawVisualFrame (g, getLocalBounds(),
        {
            { "THR",    juce::String (thr, 1) + " dB", false },
            { "RATIO",  juce::String (ratio, 1) + ":1", false },
            { "KNEE",   juce::String (knee, 1) + " dB", false },
            { "MAKEUP", formatSignedDb (makeup) + " dB", std::abs (makeup) > 0.2f }
        }, active);

    auto grCol = inner.removeFromRight (44);
    drawRightReductionBar (g, grCol, "GR", gr, 24.0f, active, t.meterMid);

    inner.removeFromRight (6);
    inner.removeFromBottom (12);
    inner.removeFromLeft (24);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    for (const float db : { -48.0f, -36.0f, -24.0f, -12.0f, 0.0f })
    {
        const float x = linearToX (db, plot.getX(), plot.getWidth(), kInMin, kInMax);
        g.setColour (t.line.withAlpha (db == -18.0f ? 0.5f : 0.3f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
        g.setFont (Theme::mono (9.5f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, plot.getBottom() + 1.0f, 24.0f, 11.0f),
                    juce::Justification::centred);
    }
    for (const float db : { -48.0f, -24.0f, 0.0f, 12.0f })
    {
        const float y = dbToY (db, plot.getY(), plot.getHeight(), kOutMin, kOutMax);
        g.setColour (db == 0.0f ? t.controlEdge.withAlpha (0.5f) : t.line.withAlpha (0.3f));
        g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);
        if (db == -48.0f || db == -24.0f || db == 0.0f)
        {
            g.setFont (Theme::mono (9.5f));
            g.setColour (t.textFaint);
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (plot.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f),
                        juce::Justification::centredRight);
        }
    }

    {
        const float x0 = linearToX (-60.0f, plot.getX(), plot.getWidth(), kInMin, kInMax);
        const float y0 = dbToY (-60.0f, plot.getY(), plot.getHeight(), kOutMin, kOutMax);
        const float x1 = linearToX (0.0f, plot.getX(), plot.getWidth(), kInMin, kInMax);
        const float y1 = dbToY (0.0f, plot.getY(), plot.getHeight(), kOutMin, kOutMax);
        g.setColour (t.line.withAlpha (0.65f));
        g.drawLine (x0, y0, x1, y1, 1.0f);
    }

    const float tx = linearToX (thr, plot.getX(), plot.getWidth(), kInMin, kInMax);
    g.setColour (t.accent.withAlpha (0.25f));
    g.fillRect (tx, plot.getY(), 1.0f, plot.getHeight());

    juce::Path curve;
    constexpr int N = 72;
    for (int i = 0; i <= N; ++i)
    {
        const float inDb = kInMin + (kInMax - kInMin) * ((float) i / (float) N);
        const float baseDb = ! active ? inDb
                           : isTtm    ? omx::Compressor::staticTtmOutputDb (inDb, thr, ratio, knee) + makeup
                                      : (inDb - omx::Compressor::staticReductionDb (inDb, thr, ratio, knee) + makeup);
        const float x = linearToX (inDb, plot.getX(), plot.getWidth(), kInMin, kInMax);
        const float y = dbToY (std::clamp (baseDb, kOutMin, kOutMax), plot.getY(), plot.getHeight(), kOutMin, kOutMax);
        if (i == 0) curve.startNewSubPath (x, y);
        else        curve.lineTo (x, y);
    }

    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (curve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    drawNodeHandle (g, threshNodePos(), "T", active, hovered == Node::Thresh, dragging == Node::Thresh);
    drawNodeHandle (g, ratioNodePos(),  "R", active, hovered == Node::Ratio,  dragging == Node::Ratio, true);

    if (dragging != Node::None)
    {
        drawFloatingTag (g, plot, dragging == Node::Thresh ? threshNodePos() : ratioNodePos(),
                         dragging == Node::Thresh
                            ? ("Thresh " + juce::String (thr, 1) + " dB")
                            : ("Ratio " + juce::String (ratio, 1) + ":1"));
    }
}

void SimpleCompVisual::mouseMove (const juce::MouseEvent& e)
{
    const auto h = hitTestNode (e.position);
    if (h != hovered) { hovered = h; repaint(); }
}

void SimpleCompVisual::mouseExit (const juce::MouseEvent&)
{
    if (hovered != Node::None) { hovered = Node::None; repaint(); }
}

void SimpleCompVisual::mouseDown (const juce::MouseEvent& e)
{
    const auto hit = hitTestNode (e.position);
    if (e.mods.isPopupMenu())
    {
        const bool editRatio = (hit == Node::Ratio);
        juce::Component::SafePointer<SimpleCompVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
            editRatio ? "Compressor ratio" : "Compressor threshold",
            editRatio ? (juce::String (fx.compRatio.load(), 1) + ":1") : (juce::String (fx.compThresholdDb.load(), 1) + " dB"),
            editRatio ? "1.0 .. 20.0 : 1" : "-60 .. 0 dB",
            [safe, editRatio] (const juce::String& txt)
            {
                if (safe == nullptr) return;
                const float v = txt.trim().getFloatValue();
                if (editRatio) safe->fx.compRatio.store (std::clamp (v, 1.0f, 20.0f));
                else           safe->fx.compThresholdDb.store (std::clamp (v, -60.0f, 0.0f));
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            },
            [safe, editRatio]
            {
                if (safe == nullptr) return;
                if (editRatio) safe->fx.compRatio.store (3.0f);
                else           safe->fx.compThresholdDb.store (-18.0f);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            });
        return;
    }

    dragging = hit;
    hovered = dragging;
    dragStartY = e.position.y;
    dragStartRatio = fx.compRatio.load();
    if (dragging == Node::Thresh)
        applyDrag (e.position);
}

void SimpleCompVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging != Node::None)
        applyDrag (e.position);
}

void SimpleCompVisual::mouseUp (const juce::MouseEvent&)
{
    if (dragging != Node::None) { dragging = Node::None; repaint(); }
}

void SimpleCompVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto h = hitTestNode (e.position);
    if (h == Node::Thresh)      fx.compThresholdDb.store (-18.0f);
    else if (h == Node::Ratio)  fx.compRatio.store (3.0f);
    else return;
    if (notifyEdit) notifyEdit();
    repaint();
}

float SimpleCompVisual::evalOutDb (float inDb) const noexcept
{
    omx::Compressor c;
    fx.syncToComp (c);
    const float baseDb = (c.style == (int) omx::Compressor::Style::TTM)
        ? omx::Compressor::staticTtmOutputDb (inDb, c.thresholdDb, c.ratio, c.kneeDb) + c.makeupDb()
        : (inDb - omx::Compressor::staticReductionDb (inDb, c.thresholdDb, c.ratio, c.kneeDb) + c.makeupDb());
    return std::clamp (baseDb, kOutMin, kOutMax);
}

juce::Point<float> SimpleCompVisual::threshNodePos() const noexcept
{
    const float thr = fx.compThresholdDb.load();
    return { linearToX (thr, plot.getX(), plot.getWidth(), kInMin, kInMax),
             dbToY (evalOutDb (thr), plot.getY(), plot.getHeight(), kOutMin, kOutMax) };
}

juce::Point<float> SimpleCompVisual::ratioNodePos() const noexcept
{
    const float rx = std::min (-2.0f, fx.compThresholdDb.load() + 14.0f);
    return { linearToX (rx, plot.getX(), plot.getWidth(), kInMin, kInMax),
             dbToY (evalOutDb (rx), plot.getY(), plot.getHeight(), kOutMin, kOutMax) };
}

SimpleCompVisual::Node SimpleCompVisual::hitTestNode (juce::Point<float> pt) const noexcept
{
    if (plot.isEmpty()) return Node::None;
    const float dt = pt.getDistanceFrom (threshNodePos());
    const float dr = pt.getDistanceFrom (ratioNodePos());
    if (dt < 18.0f && dt <= dr) return Node::Thresh;
    if (dr < 18.0f) return Node::Ratio;
    return Node::None;
}

void SimpleCompVisual::applyDrag (juce::Point<float> pt)
{
    if (dragging == Node::Thresh)
    {
        const float thr = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), kInMin, kInMax) * 2.0f) * 0.5f;
        fx.compThresholdDb.store (std::clamp (thr, -60.0f, 0.0f));
    }
    else if (dragging == Node::Ratio)
    {
        const float dy = pt.y - dragStartY;
        const float next = std::round (std::clamp (dragStartRatio * std::pow (1.022f, dy), 1.0f, 20.0f) * 10.0f) * 0.1f;
        fx.compRatio.store (next);
    }
    if (notifyEdit) notifyEdit();
    repaint();
}

//==============================================================================
// SimpleGateVisual

SimpleGateVisual::SimpleGateVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
{
    makeClickable (*this);
    setTooltip ("Drag T sideways for when the gate opens, or F up and down for how far it closes. The knobs set its timing.");
}

void SimpleGateVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool active = fx.gateOn.load();
    const float thr = fx.gateThresholdDb.load();
    const float hyst = std::clamp (fx.gateHysteresisDb.load(), 0.0f, 18.0f);
    const float range = fx.gateRangeDb.load();
    const float red = getGrDb ? getGrDb() : 0.0f;
    const bool closed = active && red > 1.0f;

    auto inner = drawVisualFrame (g, getLocalBounds(),
        {
            { "THR",   juce::String (thr, 1) + " dB", false },
            { "HYST",  juce::String (thr - hyst, 1) + " dB", false },
            { "RANGE", juce::String (range, 1) + " dB", false },
            { "GATE",  ! active ? "OFF" : (closed ? "CLOSED" : "OPEN"), active }
        }, active);

    auto grCol = inner.removeFromRight (44);
    drawRightReductionBar (g, grCol, "ATTEN", red, 24.0f, active, closed ? t.accent : t.meterLow);

    inner.removeFromRight (6);
    inner.removeFromBottom (12);
    inner.removeFromLeft (24);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    for (const float db : { -60.0f, -40.0f, -20.0f, 0.0f })
    {
        const float x = linearToX (db, plot.getX(), plot.getWidth(), kMinDb, kMaxDb);
        const float y = dbToY (db, plot.getY(), plot.getHeight(), kMinDb, kMaxDb);
        g.setColour (t.line.withAlpha (0.3f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
        g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);
        g.setFont (Theme::mono (9.5f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, plot.getBottom() + 1.0f, 24.0f, 11.0f),
                    juce::Justification::centred);
        if (db != 0.0f)
            g.drawText (juce::String ((int) db), juce::Rectangle<float> (plot.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f),
                        juce::Justification::centredRight);
    }

    const float xClose = linearToX (std::max (kMinDb, thr - hyst), plot.getX(), plot.getWidth(), kMinDb, kMaxDb);
    const float xOpen  = linearToX (thr, plot.getX(), plot.getWidth(), kMinDb, kMaxDb);
    g.setColour (t.accent.withAlpha (0.14f));
    g.fillRect (xClose, plot.getY(), std::max (2.0f, xOpen - xClose), plot.getHeight());

    const float leftOut = std::max (kMinDb, kMinDb + range);
    const float preThrOut = std::clamp (thr + range, kMinDb, kMaxDb);
    juce::Path p;
    p.startNewSubPath (linearToX (kMinDb, plot.getX(), plot.getWidth(), kMinDb, kMaxDb),
                       dbToY (active ? leftOut : kMinDb, plot.getY(), plot.getHeight(), kMinDb, kMaxDb));
    p.lineTo (xOpen, dbToY (active ? preThrOut : thr, plot.getY(), plot.getHeight(), kMinDb, kMaxDb));
    p.lineTo (xOpen, dbToY (thr, plot.getY(), plot.getHeight(), kMinDb, kMaxDb));
    p.lineTo (linearToX (kMaxDb, plot.getX(), plot.getWidth(), kMinDb, kMaxDb),
              dbToY (kMaxDb, plot.getY(), plot.getHeight(), kMinDb, kMaxDb));

    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (p, juce::PathStrokeType (2.0f));

    drawNodeHandle (g, threshPos(), "T", active, hovered == Node::Thresh, dragging == Node::Thresh);
    drawNodeHandle (g, rangePos(),  "F", active, hovered == Node::Range,  dragging == Node::Range, true);

    if (dragging != Node::None)
    {
        drawFloatingTag (g, plot, dragging == Node::Thresh ? threshPos() : rangePos(),
                         dragging == Node::Thresh
                            ? ("Thresh " + juce::String (thr, 1) + " dB")
                            : ("Range " + juce::String (range, 1) + " dB"));
    }
}

void SimpleGateVisual::mouseMove (const juce::MouseEvent& e)
{
    const auto h = hitTestNode (e.position);
    if (h != hovered) { hovered = h; repaint(); }
}

void SimpleGateVisual::mouseExit (const juce::MouseEvent&)
{
    if (hovered != Node::None) { hovered = Node::None; repaint(); }
}

void SimpleGateVisual::mouseDown (const juce::MouseEvent& e)
{
    const auto hit = hitTestNode (e.position);
    if (e.mods.isPopupMenu())
    {
        const bool editRange = (hit == Node::Range);
        juce::Component::SafePointer<SimpleGateVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
            editRange ? "Gate range" : "Gate threshold",
            juce::String (editRange ? fx.gateRangeDb.load() : fx.gateThresholdDb.load(), 1) + " dB",
            "-80 .. 0 dB",
            [safe, editRange] (const juce::String& txt)
            {
                if (safe == nullptr) return;
                const float v = std::clamp (txt.trim().getFloatValue(), -80.0f, 0.0f);
                if (editRange) safe->fx.gateRangeDb.store (v);
                else           safe->fx.gateThresholdDb.store (v);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            },
            [safe, editRange]
            {
                if (safe == nullptr) return;
                if (editRange) safe->fx.gateRangeDb.store (-40.0f);
                else           safe->fx.gateThresholdDb.store (-50.0f);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            });
        return;
    }

    dragging = hit;
    hovered = dragging;
    dragStartY = e.position.y;
    dragStartRange = fx.gateRangeDb.load();
    if (dragging == Node::Thresh)
        applyDrag (e.position);
}

void SimpleGateVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging != Node::None)
        applyDrag (e.position);
}

void SimpleGateVisual::mouseUp (const juce::MouseEvent&)
{
    if (dragging != Node::None) { dragging = Node::None; repaint(); }
}

void SimpleGateVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    const auto h = hitTestNode (e.position);
    if (h == Node::Thresh)     fx.gateThresholdDb.store (-50.0f);
    else if (h == Node::Range) fx.gateRangeDb.store (-40.0f);
    else return;
    if (notifyEdit) notifyEdit();
    repaint();
}

juce::Point<float> SimpleGateVisual::threshPos() const noexcept
{
    const float thr = fx.gateThresholdDb.load();
    return { linearToX (thr, plot.getX(), plot.getWidth(), kMinDb, kMaxDb),
             dbToY (thr, plot.getY(), plot.getHeight(), kMinDb, kMaxDb) };
}

juce::Point<float> SimpleGateVisual::rangePos() const noexcept
{
    const float thr = fx.gateThresholdDb.load();
    const float rx = std::max (-76.0f, thr - 14.0f);
    const float ry = std::clamp (rx + fx.gateRangeDb.load(), kMinDb, kMaxDb);
    return { linearToX (rx, plot.getX(), plot.getWidth(), kMinDb, kMaxDb),
             dbToY (ry, plot.getY(), plot.getHeight(), kMinDb, kMaxDb) };
}

SimpleGateVisual::Node SimpleGateVisual::hitTestNode (juce::Point<float> pt) const noexcept
{
    if (plot.isEmpty()) return Node::None;
    const float dt = pt.getDistanceFrom (threshPos());
    const float dr = pt.getDistanceFrom (rangePos());
    if (dt < 18.0f && dt <= dr) return Node::Thresh;
    if (dr < 18.0f) return Node::Range;
    return Node::None;
}

void SimpleGateVisual::applyDrag (juce::Point<float> pt)
{
    if (dragging == Node::Thresh)
    {
        const float thr = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), kMinDb, kMaxDb) * 2.0f) * 0.5f;
        fx.gateThresholdDb.store (std::clamp (thr, -80.0f, 0.0f));
    }
    else if (dragging == Node::Range)
    {
        const float dDb = (pt.y - dragStartY) / std::max (1.0f, plot.getHeight()) * (kMaxDb - kMinDb);
        const float next = std::round ((dragStartRange - dDb) * 2.0f) * 0.5f;
        fx.gateRangeDb.store (std::clamp (next, -80.0f, 0.0f));
    }
    if (notifyEdit) notifyEdit();
    repaint();
}

//==============================================================================
// SimpleDeEssVisual

SimpleDeEssVisual::SimpleDeEssVisual (MixerEngine& e, ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : engine (e), fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
{
    makeClickable (*this);
    setTooltip ("Drag the node up or down for the most it may cut, or the left marker for when it reacts. The knob picks the frequency.");
}

void SimpleDeEssVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool active = fx.deessOn.load();
    const float thr = fx.deessThresholdDb.load();
    const float maxCut = fx.deessMaxDb.load();
    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
    const float detectHz = omx::DeEsser::clampDetectorHz (fx.deessFreqHz.load(), sr);
    const float shelfHz = omx::DeEsser::shelfFrequencyFor (detectHz);
    const float liveCut = getGrDb ? std::min (maxCut, getGrDb()) : 0.0f;

    auto inner = drawVisualFrame (g, getLocalBounds(),
        {
            { "DETECT", formatHzShort (detectHz) + " BP", false },
            { "THR",    juce::String (thr, 1) + " dB", false },
            { "MAX",    "-" + juce::String (maxCut, 1) + " dB", false },
            { "CUT",    liveCut < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (liveCut, 1) + " dB", liveCut > 0.2f }
        }, active);

    threshLane = inner.removeFromLeft (38).toFloat();
    {
        g.setFont (Theme::ui (9.5f, true));
        g.setColour (t.textFaint);
        g.drawText ("THR", threshLane.withHeight (11.0f), juce::Justification::centred);
        auto lane = threshLane.withTrimmedTop (13.0f).withTrimmedBottom (13.0f).reduced (11.0f, 2.0f);
        g.setColour (t.well);
        g.fillRoundedRectangle (lane, 2.0f);
        const float ty = dbToY (thr, lane.getY(), lane.getHeight(), -60.0f, 0.0f);
        g.setColour (active ? t.accent : t.textFaint);
        g.fillRoundedRectangle (lane.getX() - 3.0f, ty - 2.0f, lane.getWidth() + 6.0f, 4.0f, 1.5f);
        g.setFont (Theme::mono (10.0f));
        g.setColour (t.textDim);
        g.drawText (juce::String (thr, 0), threshLane.withTop (threshLane.getBottom() - 12.0f), juce::Justification::centred);
    }

    inner.removeFromLeft (6);
    inner.removeFromBottom (12);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    for (const float f : { 1000.0f, 2000.0f, 4500.0f, 6500.0f, 10000.0f })
    {
        const float x = freqToX (f, plot.getX(), plot.getWidth(), kFMin, kFMax);
        g.setColour (t.line.withAlpha (0.3f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
        g.setFont (Theme::mono (9.5f));
        g.setColour (t.textFaint);
        g.drawText (formatHzShort (f), juce::Rectangle<float> (x - 14.0f, plot.getBottom() + 1.0f, 28.0f, 11.0f),
                    juce::Justification::centred);
    }
    const float detectorX = freqToX (detectHz, plot.getX(), plot.getWidth(), kFMin, kFMax);
    g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.32f));
    g.fillRect (detectorX, plot.getY(), 1.0f, plot.getHeight());
    const float zeroY = dbToY (0.0f, plot.getY(), plot.getHeight(), kDbMin, kDbMax);
    g.setColour (t.controlEdge.withAlpha (0.45f));
    g.fillRect (plot.getX(), zeroY, plot.getWidth(), 1.0f);

    Biquad bp, maxShelf, liveShelf;
    bp.setBandPass (sr, detectHz, 1.4);
    maxShelf.setHighShelf (sr, shelfHz, -maxCut);
    liveShelf.setHighShelf (sr, shelfHz, active ? -liveCut : 0.0);

    juce::Path bpArea, maxCurve, liveCurve, liveFill;
    constexpr int N = 96;
    for (int i = 0; i <= N; ++i)
    {
        const float frac = (float) i / (float) N;
        const float x = plot.getX() + frac * plot.getWidth();
        const float hz = kFMin * std::pow (kFMax / kFMin, frac);

        const float bpWeight = std::clamp ((omx::ParametricEq::evalBiquadDb (bp, hz, sr) + 18.0f) / 18.0f, 0.0f, 1.0f);
        const float by = plot.getBottom() - bpWeight * (plot.getHeight() * 0.25f);
        const float my = dbToY (std::clamp (omx::ParametricEq::evalBiquadDb (maxShelf, hz, sr), kDbMin, kDbMax),
                                plot.getY(), plot.getHeight(), kDbMin, kDbMax);
        const float ly = dbToY (std::clamp (omx::ParametricEq::evalBiquadDb (liveShelf, hz, sr), kDbMin, kDbMax),
                                plot.getY(), plot.getHeight(), kDbMin, kDbMax);

        if (i == 0)
        {
            bpArea.startNewSubPath (x, plot.getBottom());
            bpArea.lineTo (x, by);
            maxCurve.startNewSubPath (x, my);
            liveCurve.startNewSubPath (x, ly);
            liveFill.startNewSubPath (x, zeroY);
            liveFill.lineTo (x, ly);
        }
        else
        {
            bpArea.lineTo (x, by);
            maxCurve.lineTo (x, my);
            liveCurve.lineTo (x, ly);
            liveFill.lineTo (x, ly);
        }
    }
    bpArea.lineTo (plot.getRight(), plot.getBottom());
    bpArea.closeSubPath();
    liveFill.lineTo (plot.getRight(), zeroY);
    liveFill.closeSubPath();

    g.saveState();
    g.reduceClipRegion (plot.toNearestInt());
    g.setColour (t.textFaint.withAlpha (0.14f));
    g.fillPath (bpArea);

    g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.45f));
    g.strokePath (maxCurve, juce::PathStrokeType (1.2f));

    g.setColour (t.accent.withAlpha (active ? 0.24f : 0.08f));
    g.fillPath (liveFill);
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (liveCurve, juce::PathStrokeType (2.0f));
    g.restoreState();

    drawNodeHandle (g, maxPos(), "M", active, hovered, dragging == DragPart::MaxCut);
    if (dragging != DragPart::None)
    {
        drawFloatingTag (g, plot, dragging == DragPart::MaxCut ? maxPos() : juce::Point<float> (plot.getX() + 8.0f, plot.getCentreY()),
                         dragging == DragPart::MaxCut
                            ? ("Max cut -" + juce::String (maxCut, 1) + " dB")
                            : ("Thresh " + juce::String (thr, 1) + " dB"));
    }
}

void SimpleDeEssVisual::mouseMove (const juce::MouseEvent& e)
{
    const bool h = plot.contains (e.position) && e.position.getDistanceFrom (maxPos()) < 18.0f;
    if (h != hovered) { hovered = h; repaint(); }
}

void SimpleDeEssVisual::mouseExit (const juce::MouseEvent&)
{
    if (hovered) { hovered = false; repaint(); }
}

void SimpleDeEssVisual::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        const bool editThresh = threshLane.contains (e.position);
        juce::Component::SafePointer<SimpleDeEssVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
            editThresh ? "De-esser threshold" : "De-esser max cut",
            juce::String (editThresh ? fx.deessThresholdDb.load() : fx.deessMaxDb.load(), 1) + " dB",
            editThresh ? "-60 .. 0 dB" : "0 .. 20 dB",
            [safe, editThresh] (const juce::String& txt)
            {
                if (safe == nullptr) return;
                const float v = txt.trim().getFloatValue();
                if (editThresh) safe->fx.deessThresholdDb.store (std::clamp (v, -60.0f, 0.0f));
                else            safe->fx.deessMaxDb.store (std::clamp (std::abs (v), 0.0f, 20.0f));
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            },
            [safe, editThresh]
            {
                if (safe == nullptr) return;
                if (editThresh) safe->fx.deessThresholdDb.store (-30.0f);
                else            safe->fx.deessMaxDb.store (10.0f);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            });
        return;
    }

    if (threshLane.contains (e.position))
        dragging = DragPart::Thresh;
    else if (plot.contains (e.position))
        dragging = DragPart::MaxCut;
    else
        dragging = DragPart::None;

    if (dragging != DragPart::None)
        applyDrag (e.position);
}

void SimpleDeEssVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging != DragPart::None)
        applyDrag (e.position);
}

void SimpleDeEssVisual::mouseUp (const juce::MouseEvent&)
{
    if (dragging != DragPart::None) { dragging = DragPart::None; repaint(); }
}

void SimpleDeEssVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (threshLane.contains (e.position))
        fx.deessThresholdDb.store (-30.0f);
    else if (plot.contains (e.position))
        fx.deessMaxDb.store (10.0f);
    else
        return;
    if (notifyEdit) notifyEdit();
    repaint();
}

juce::Point<float> SimpleDeEssVisual::maxPos() const noexcept
{
    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
    const float detectHz = omx::DeEsser::clampDetectorHz (fx.deessFreqHz.load(), sr);
    return { freqToX (omx::DeEsser::shelfFrequencyFor (detectHz), plot.getX(), plot.getWidth(), kFMin, kFMax),
             dbToY (-fx.deessMaxDb.load(), plot.getY(), plot.getHeight(), kDbMin, kDbMax) };
}

void SimpleDeEssVisual::applyDrag (juce::Point<float> pt)
{
    if (dragging == DragPart::Thresh)
    {
        auto lane = threshLane.withTrimmedTop (13.0f).withTrimmedBottom (13.0f);
        const float thr = std::round (yToDb (pt.y, lane.getY(), lane.getHeight(), -60.0f, 0.0f) * 2.0f) * 0.5f;
        fx.deessThresholdDb.store (std::clamp (thr, -60.0f, 0.0f));
    }
    else if (dragging == DragPart::MaxCut)
    {
        const float cut = std::round ((-yToDb (pt.y, plot.getY(), plot.getHeight(), kDbMin, kDbMax)) * 2.0f) * 0.5f;
        fx.deessMaxDb.store (std::clamp (cut, 0.0f, 20.0f));
    }
    if (notifyEdit) notifyEdit();
    repaint();
}

//==============================================================================
// SimpleDuckVisual

SimpleDuckVisual::SimpleDuckVisual (MixerEngine& e, ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : engine (e), fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
{
    makeClickable (*this);
    setTooltip ("Drag the node sideways for how loud the trigger must be, up or down for how far it dips. Double-click to reset.");
}

void SimpleDuckVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool active = fx.duckOn.load();
    const int src = fx.duckSource.load();
    juce::String srcName = "None";
    float srcDb = -80.0f;
    if (juce::isPositiveAndBelow (src, kNumStrips) && engine.getStrip (src).active.load())
    {
        auto& s = engine.getStrip (src);
        srcName = engine.getStripName (src);
        srcDb = std::max (-80.0f, juce::Decibels::gainToDecibels (s.sidechainLevel.load(), -80.0f));
    }

    const float thr = fx.duckThresholdDb.load();
    const float depth = fx.duckDepthDb.load();
    const float gr = getGrDb ? getGrDb() : 0.0f;

    auto inner = drawVisualFrame (g, getLocalBounds(),
        {
            { "SRC",   srcName, src >= 0 },
            { "THR",   juce::String (thr, 1) + " dB", false },
            { "DEPTH", juce::String (depth, 1) + " dB", false },
            { "DUCK",  gr < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (gr, 1) + " dB", gr > 0.2f }
        }, active);

    inner.removeFromBottom (12);
    inner.removeFromLeft (24);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    for (const float db : { -60.0f, -40.0f, -20.0f, 0.0f })
    {
        const float x = linearToX (db, plot.getX(), plot.getWidth(), -80.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.3f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
        g.setFont (Theme::mono (9.5f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, plot.getBottom() + 1.0f, 24.0f, 11.0f),
                    juce::Justification::centred);
    }
    for (const float db : { -40.0f, -20.0f, 0.0f })
    {
        const float y = dbToY (db, plot.getY(), plot.getHeight(), -40.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.3f));
        g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);
        g.setFont (Theme::mono (9.5f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (plot.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f),
                    juce::Justification::centredRight);
    }

    if (src >= 0)
    {
        const float sx = linearToX (srcDb, plot.getX(), plot.getWidth(), -80.0f, 0.0f);
        const bool triggered = active && srcDb >= thr;
        g.setColour ((triggered ? t.accent : t.meterLow).withAlpha (0.24f));
        g.fillRect (plot.getX(), plot.getY(), sx - plot.getX(), plot.getHeight());
        g.setColour (triggered ? t.accent : t.meterLow);
        g.fillRect (sx - 1.0f, plot.getY(), 2.0f, plot.getHeight());
    }

    const float tx = linearToX (thr, plot.getX(), plot.getWidth(), -80.0f, 0.0f);
    const float y0 = dbToY (0.0f, plot.getY(), plot.getHeight(), -40.0f, 0.0f);
    const float yd = dbToY (active ? depth : 0.0f, plot.getY(), plot.getHeight(), -40.0f, 0.0f);

    juce::Path p;
    p.startNewSubPath (plot.getX(), y0);
    p.lineTo (tx, y0);
    p.lineTo (tx, yd);
    p.lineTo (plot.getRight(), yd);
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (p, juce::PathStrokeType (2.0f));

    const auto node = nodePos();
    drawNodeHandle (g, node, "D", active, hovered, dragging);
    if (dragging)
        drawFloatingTag (g, plot, node, juce::String (thr, 1) + " dB  " + juce::String (depth, 1) + " dB");
}

void SimpleDuckVisual::mouseMove (const juce::MouseEvent& e)
{
    const bool h = ! plot.isEmpty() && e.position.getDistanceFrom (nodePos()) < 18.0f;
    if (h != hovered) { hovered = h; repaint(); }
}

void SimpleDuckVisual::mouseExit (const juce::MouseEvent&)
{
    if (hovered) { hovered = false; repaint(); }
}

void SimpleDuckVisual::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        juce::Component::SafePointer<SimpleDuckVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
            "Ducking depth",
            juce::String (fx.duckDepthDb.load(), 1) + " dB",
            "-40 .. 0 dB",
            [safe] (const juce::String& txt)
            {
                if (safe == nullptr) return;
                float v = txt.trim().getFloatValue();
                if (v > 0.0f) v = -v;
                safe->fx.duckDepthDb.store (std::clamp (v, -40.0f, 0.0f));
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            },
            [safe]
            {
                if (safe == nullptr) return;
                safe->fx.duckDepthDb.store (-12.0f);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            });
        return;
    }

    if (plot.contains (e.position))
    {
        dragging = true;
        applyDrag (e.position);
    }
}

void SimpleDuckVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging)
        applyDrag (e.position);
}

void SimpleDuckVisual::mouseUp (const juce::MouseEvent&)
{
    if (dragging) { dragging = false; repaint(); }
}

void SimpleDuckVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! plot.contains (e.position)) return;
    fx.duckThresholdDb.store (-40.0f);
    fx.duckDepthDb.store (-12.0f);
    if (notifyEdit) notifyEdit();
    repaint();
}

juce::Point<float> SimpleDuckVisual::nodePos() const noexcept
{
    return { linearToX (fx.duckThresholdDb.load(), plot.getX(), plot.getWidth(), -80.0f, 0.0f),
             dbToY (fx.duckDepthDb.load(), plot.getY(), plot.getHeight(), -40.0f, 0.0f) };
}

void SimpleDuckVisual::applyDrag (juce::Point<float> pt)
{
    const float thr = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), -80.0f, 0.0f) * 2.0f) * 0.5f;
    const float depth = std::round (yToDb (pt.y, plot.getY(), plot.getHeight(), -40.0f, 0.0f) * 2.0f) * 0.5f;
    fx.duckThresholdDb.store (std::clamp (thr, -80.0f, 0.0f));
    fx.duckDepthDb.store (std::clamp (depth, -40.0f, 0.0f));
    if (notifyEdit) notifyEdit();
    repaint();
}

//==============================================================================
// SimpleReverbVisual

SimpleReverbVisual::SimpleReverbVisual (ProcessingParams& p, std::function<void()> onEdit)
    : fx (p), notifyEdit (std::move (onEdit))
{
    makeClickable (*this);
    setTooltip ("Drag sideways for room size, up or down for how much reverb. Double-click to reset.");
}

void SimpleReverbVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool active = fx.reverbOn.load();
    const float room = std::clamp (fx.reverbRoom.load(), 0.0f, 1.0f);
    const float damp = std::clamp (fx.reverbDamp.load(), 0.0f, 1.0f);
    const float preMs = std::clamp (fx.reverbPreDelayMs.load(), 0.0f, 100.0f);
    const float mix = std::clamp (fx.reverbMix.load(), 0.0f, 1.0f);

    auto inner = drawVisualFrame (g, getLocalBounds(),
        {
            { "MIX",  juce::String (juce::roundToInt (mix * 100.0f)) + "%", mix > 0.01f },
            { "ROOM", juce::String (juce::roundToInt (room * 100.0f)) + "%", false },
            { "DAMP", juce::String (juce::roundToInt (damp * 100.0f)) + "%", false },
            { "PRE",  juce::String (juce::roundToInt (preMs)) + " ms", false }
        }, active);

    inner.removeFromBottom (12);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    for (const float frac : { 0.25f, 0.5f, 0.75f })
    {
        const float x = plot.getX() + plot.getWidth() * frac;
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
    }

    const float prePx = (preMs / 100.0f) * plot.getWidth() * 0.22f;
    const float startX = plot.getX() + prePx;
    const float baseLineY = plot.getBottom() - 2.0f;
    const float peakY = baseLineY - mix * (plot.getHeight() - 8.0f);
    const float tailSpan = std::max (20.0f, (plot.getRight() - startX) * (0.25f + 0.75f * room));
    const float decayRate = 2.6f + 4.2f * damp;

    juce::Path env, fill;
    env.startNewSubPath (plot.getX(), baseLineY);
    env.lineTo (plot.getX(), plot.getY() + 6.0f);
    env.lineTo (plot.getX() + 2.0f, baseLineY);

    fill.startNewSubPath (startX, baseLineY);
    env.startNewSubPath (startX, baseLineY);
    constexpr int steps = 40;
    for (int i = 0; i <= steps; ++i)
    {
        const float u = (float) i / (float) steps;
        const float x = startX + u * tailSpan;
        const float amp = std::exp (-u * decayRate);
        const float y = baseLineY - amp * (baseLineY - peakY);
        env.lineTo (x, y);
        fill.lineTo (x, y);
    }
    fill.lineTo (startX + tailSpan, baseLineY);
    fill.closeSubPath();

    g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.18f));
    g.fillPath (fill);
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (env, juce::PathStrokeType (1.8f));

    const auto node = nodePos();
    drawNodeHandle (g, node, "R", active, hovered, dragging);
    if (dragging)
        drawFloatingTag (g, plot, node,
            "Room " + juce::String (juce::roundToInt (room * 100.0f)) + "%  Mix " + juce::String (juce::roundToInt (mix * 100.0f)) + "%");
}

void SimpleReverbVisual::mouseMove (const juce::MouseEvent& e)
{
    const bool h = ! plot.isEmpty() && e.position.getDistanceFrom (nodePos()) < 18.0f;
    if (h != hovered) { hovered = h; repaint(); }
}

void SimpleReverbVisual::mouseExit (const juce::MouseEvent&)
{
    if (hovered) { hovered = false; repaint(); }
}

void SimpleReverbVisual::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        juce::Component::SafePointer<SimpleReverbVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
            "Reverb wet mix",
            juce::String (juce::roundToInt (fx.reverbMix.load() * 100.0f)) + " %",
            "0 .. 100 %",
            [safe] (const juce::String& txt)
            {
                if (safe == nullptr) return;
                safe->fx.reverbMix.store (std::clamp (txt.trim().getFloatValue() * 0.01f, 0.0f, 1.0f));
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            },
            [safe]
            {
                if (safe == nullptr) return;
                safe->fx.reverbMix.store (0.20f);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            });
        return;
    }

    if (plot.contains (e.position))
    {
        dragging = true;
        applyDrag (e.position);
    }
}

void SimpleReverbVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging)
        applyDrag (e.position);
}

void SimpleReverbVisual::mouseUp (const juce::MouseEvent&)
{
    if (dragging) { dragging = false; repaint(); }
}

void SimpleReverbVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! plot.contains (e.position)) return;
    fx.reverbRoom.store (0.45f);
    fx.reverbMix.store (0.20f);
    if (notifyEdit) notifyEdit();
    repaint();
}

juce::Point<float> SimpleReverbVisual::nodePos() const noexcept
{
    return { linearToX (fx.reverbRoom.load(), plot.getX(), plot.getWidth(), 0.0f, 1.0f),
             dbToY (fx.reverbMix.load(), plot.getY(), plot.getHeight(), 0.0f, 1.0f) };
}

void SimpleReverbVisual::applyDrag (juce::Point<float> pt)
{
    const float room = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), 0.0f, 1.0f) * 100.0f) * 0.01f;
    const float mix  = std::round (yToDb (pt.y, plot.getY(), plot.getHeight(), 0.0f, 1.0f) * 100.0f) * 0.01f;
    fx.reverbRoom.store (std::clamp (room, 0.0f, 1.0f));
    fx.reverbMix.store (std::clamp (mix, 0.0f, 1.0f));
    if (notifyEdit) notifyEdit();
    repaint();
}

//==============================================================================
// SimpleLimiterVisual

SimpleLimiterVisual::SimpleLimiterVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
    : fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
{
    makeClickable (*this);
    setTooltip ("Drag sideways to push the level up, up or down for the ceiling. Double-click to reset.");
}

void SimpleLimiterVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool active = fx.limiterOn.load();
    const float drive = std::clamp (fx.limiterDriveDb.load(), 0.0f, 24.0f);
    const float ceil  = std::clamp (fx.limiterCeilingDb.load(), -24.0f, -0.1f);
    const float rel   = std::clamp (fx.limiterReleaseMs.load(), 10.0f, 500.0f);
    const float gr    = getGrDb ? getGrDb() : 0.0f;

    auto inner = drawVisualFrame (g, getLocalBounds(),
        {
            { "DRIVE", "+" + juce::String (drive, 1) + " dB", drive > 0.05f },
            { "CEIL",  juce::String (ceil, 1) + " dB", false },
            { "REL",   juce::String (juce::roundToInt (rel)) + " ms", false },
            { "GR",    gr < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (gr, 1) + " dB", gr > 0.2f }
        }, active);

    inner.removeFromBottom (12);
    inner.removeFromLeft (24);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    for (const float db : { -24.0f, -18.0f, -12.0f, -6.0f, 0.0f })
    {
        const float x = linearToX (db, plot.getX(), plot.getWidth(), -30.0f, 0.0f);
        const float y = dbToY (db, plot.getY(), plot.getHeight(), -30.0f, 0.0f);
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
        g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);
        g.setFont (Theme::mono (9.0f));
        g.setColour (t.textFaint);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (x - 12.0f, plot.getBottom() + 1.0f, 24.0f, 11.0f),
                    juce::Justification::centred);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> (plot.getX() - 25.0f, y - 5.0f, 22.0f, 10.0f),
                    juce::Justification::centredRight);
    }

    g.setColour (t.line);
    g.drawLine (plot.getX(), plot.getBottom(), plot.getRight(), plot.getY(), 1.0f);

    const float ceilY = dbToY (ceil, plot.getY(), plot.getHeight(), -30.0f, 0.0f);
    g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.45f));
    g.drawLine (plot.getX(), ceilY, plot.getRight(), ceilY, 1.0f);

    juce::Path p;
    constexpr int steps = 40;
    for (int i = 0; i <= steps; ++i)
    {
        const float inDb = -30.0f + 30.0f * (float) i / (float) steps;
        const float outDb = active ? std::min (ceil, inDb + drive) : inDb;
        const float x = linearToX (inDb, plot.getX(), plot.getWidth(), -30.0f, 0.0f);
        const float y = dbToY (outDb, plot.getY(), plot.getHeight(), -30.0f, 0.0f);
        if (i == 0) p.startNewSubPath (x, y);
        else        p.lineTo (x, y);
    }
    g.setColour (active ? t.accent : t.textFaint);
    g.strokePath (p, juce::PathStrokeType (2.0f));

    const auto node = nodePos();
    drawNodeHandle (g, node, "L", active, hovered, dragging);
    if (dragging)
        drawFloatingTag (g, plot, node, "+" + juce::String (drive, 1) + " dB  " + juce::String (ceil, 1) + " dB");
}

void SimpleLimiterVisual::mouseMove (const juce::MouseEvent& e)
{
    const bool h = ! plot.isEmpty() && e.position.getDistanceFrom (nodePos()) < 18.0f;
    if (h != hovered) { hovered = h; repaint(); }
}

void SimpleLimiterVisual::mouseExit (const juce::MouseEvent&)
{
    if (hovered) { hovered = false; repaint(); }
}

void SimpleLimiterVisual::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        juce::Component::SafePointer<SimpleLimiterVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
            "Limiter ceiling",
            juce::String (fx.limiterCeilingDb.load(), 1) + " dB",
            "-24.0 .. -0.1 dB",
            [safe] (const juce::String& txt)
            {
                if (safe == nullptr) return;
                safe->fx.limiterCeilingDb.store (std::clamp (txt.trim().getFloatValue(), -24.0f, -0.1f));
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            },
            [safe]
            {
                if (safe == nullptr) return;
                safe->fx.limiterCeilingDb.store (-1.0f);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            });
        return;
    }

    if (plot.contains (e.position))
    {
        dragging = true;
        applyDrag (e.position);
    }
}

void SimpleLimiterVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging)
        applyDrag (e.position);
}

void SimpleLimiterVisual::mouseUp (const juce::MouseEvent&)
{
    if (dragging) { dragging = false; repaint(); }
}

void SimpleLimiterVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! plot.contains (e.position)) return;
    fx.limiterDriveDb.store (0.0f);
    fx.limiterCeilingDb.store (-1.0f);
    if (notifyEdit) notifyEdit();
    repaint();
}

juce::Point<float> SimpleLimiterVisual::nodePos() const noexcept
{
    return { linearToX (fx.limiterDriveDb.load(), plot.getX(), plot.getWidth(), 0.0f, 24.0f),
             dbToY (fx.limiterCeilingDb.load(), plot.getY(), plot.getHeight(), -24.0f, -0.1f) };
}

void SimpleLimiterVisual::applyDrag (juce::Point<float> pt)
{
    const float drive = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), 0.0f, 24.0f) * 2.0f) * 0.5f;
    const float ceil  = std::round (yToDb (pt.y, plot.getY(), plot.getHeight(), -24.0f, -0.1f) * 10.0f) * 0.1f;
    fx.limiterDriveDb.store (std::clamp (drive, 0.0f, 24.0f));
    fx.limiterCeilingDb.store (std::clamp (ceil, -24.0f, -0.1f));
    if (notifyEdit) notifyEdit();
    repaint();
}

//==============================================================================
// SimpleDenoiseVisual

SimpleDenoiseVisual::SimpleDenoiseVisual (ProcessingParams& p, std::function<void()> onEdit)
    : fx (p), notifyEdit (std::move (onEdit))
{
    makeClickable (*this);
    setTooltip ("Shows speech against steady noise. Drag across the amount lane to set how much noise it removes.");
}

void SimpleDenoiseVisual::pushSample()
{
    const float vp = fx.denoiseOn.load() && ! fx.denoiseUnavailable.load()
        ? juce::jlimit (0.0f, 1.0f, fx.voiceProbability.load()) : 0.0f;
    history[(size_t) head] = vp;
    head = (head + 1) % kHist;
    repaint();
}

void SimpleDenoiseVisual::paint (juce::Graphics& g)
{
    const Theme::ScopedDarkPalette dark;   // the whole visual is a meter window
    const auto& t = Theme::p();
    const bool unavail = fx.denoiseUnavailable.load();
    const bool loading = fx.denoiseLoading.load();
    const bool deepFilter = fx.denoiseModel.load() != (int) omx::Denoiser::Model::RNNoise;
    const bool active = fx.denoiseOn.load() && ! unavail;
    const int pct = juce::roundToInt (fx.denoiseAmount.load() * 100.0f);
    const int voicePct = juce::roundToInt (fx.voiceProbability.load() * 100.0f);

    auto inner = drawVisualFrame (g, getLocalBounds(),
        {
            { "MODEL", unavail ? (deepFilter ? "NO MODEL" : "ERR")
                                : loading ? "LOADING" : deepFilter ? "DFN3" : "RNNoise", ! unavail && ! loading },
            { "AMT",   juce::String (pct) + "%", active },
            { "ACT",   active ? (juce::String (voicePct) + "%") : "--", active && voicePct >= 40 },
            { "LAT",   juce::String (fx.denoiseLatencyMs.load()) + " ms", false }
        }, active);

    amountLane = inner.removeFromRight (46).toFloat();
    {
        g.setFont (Theme::ui (9.5f, true));
        g.setColour (t.textFaint);
        g.drawText ("AMT", amountLane.withHeight (11.0f), juce::Justification::centred);
        auto track = amountLane.withTrimmedTop (13.0f).withTrimmedBottom (13.0f).reduced (14.0f, 2.0f);
        g.setColour (t.well);
        g.fillRoundedRectangle (track, 2.0f);
        g.setColour (t.line);
        g.drawRoundedRectangle (track.reduced (0.5f), 2.0f, 1.0f);
        const float amt = fx.denoiseAmount.load();
        const float fillH = track.getHeight() * amt;
        if (amt > 0.005f)
        {
            g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.85f));
            g.fillRoundedRectangle (track.getX() + 1.0f, track.getBottom() - fillH + 1.0f,
                                    track.getWidth() - 2.0f, std::max (2.0f, fillH - 2.0f), 1.5f);
        }
        g.setFont (Theme::mono (10.0f));
        g.setColour (active ? t.text : t.textFaint);
        g.drawText (juce::String (pct) + "%", amountLane.withTop (amountLane.getBottom() - 12.0f), juce::Justification::centred);
    }

    inner.removeFromRight (8);
    inner.removeFromBottom (12);
    plot = inner.toFloat();
    if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
        return;

    for (const float pctMark : { 0.25f, 0.50f, 0.75f })
    {
        const float y = plot.getBottom() - pctMark * plot.getHeight();
        g.setColour (t.line.withAlpha (pctMark == 0.50f ? 0.45f : 0.25f));
        g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);
    }
    g.setFont (Theme::ui (9.5f, true));
    g.setColour (t.textFaint);
    g.drawText ("VOICE ACTIVITY ESTIMATE",
                juce::Rectangle<float> (plot.getX(), plot.getBottom() + 1.0f, plot.getWidth(), 11.0f),
                juce::Justification::centredLeft);

    juce::Path curve, fill;
    for (int i = 0; i < kHist; ++i)
    {
        const int idx = (head + i) % kHist;
        const float v = history[(size_t) idx];
        const float x = plot.getX() + ((float) i / (float) (kHist - 1)) * plot.getWidth();
        const float y = plot.getBottom() - v * plot.getHeight();
        if (i == 0)
        {
            curve.startNewSubPath (x, y);
            fill.startNewSubPath (x, plot.getBottom());
            fill.lineTo (x, y);
        }
        else
        {
            curve.lineTo (x, y);
            fill.lineTo (x, y);
        }
    }
    fill.lineTo (plot.getRight(), plot.getBottom());
    fill.closeSubPath();

    g.setColour ((active ? t.meterLow : t.textFaint).withAlpha (0.22f));
    g.fillPath (fill);
    g.setColour (active ? t.meterLow : t.textFaint);
    g.strokePath (curve, juce::PathStrokeType (1.8f));
}

void SimpleDenoiseVisual::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        juce::Component::SafePointer<SimpleDenoiseVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 10, (int) e.position.y - 10, 20, 20)),
            "Noise removal amount",
            juce::String (juce::roundToInt (fx.denoiseAmount.load() * 100.0f)) + " %",
            "0 .. 100 %",
            [safe] (const juce::String& txt)
            {
                if (safe == nullptr) return;
                safe->fx.denoiseAmount.store (std::clamp (txt.trim().getFloatValue() * 0.01f, 0.0f, 1.0f));
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            },
            [safe]
            {
                if (safe == nullptr) return;
                safe->fx.denoiseAmount.store (1.0f);
                if (safe->notifyEdit) safe->notifyEdit();
                safe->repaint();
            });
        return;
    }

    if (amountLane.contains (e.position) || plot.contains (e.position))
    {
        dragging = true;
        applyDrag (e.position);
    }
}

void SimpleDenoiseVisual::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging)
        applyDrag (e.position);
}

void SimpleDenoiseVisual::mouseUp (const juce::MouseEvent&) { dragging = false; }

void SimpleDenoiseVisual::mouseDoubleClick (const juce::MouseEvent&)
{
    fx.denoiseAmount.store (1.0f);
    if (notifyEdit) notifyEdit();
    repaint();
}

void SimpleDenoiseVisual::applyDrag (juce::Point<float> pt)
{
    auto track = amountLane.withTrimmedTop (13.0f).withTrimmedBottom (13.0f);
    const float amt = std::clamp (1.0f - (pt.y - track.getY()) / std::max (1.0f, track.getHeight()), 0.0f, 1.0f);
    fx.denoiseAmount.store (std::round (amt * 100.0f) * 0.01f);
    if (notifyEdit) notifyEdit();
    repaint();
}
