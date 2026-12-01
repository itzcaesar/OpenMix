#include "ui/Panels.h"
#include "app/QrCode.h"
#include "ui/Theme.h"
#include "dsp/Biquad.h"
#include "dsp/Dynamics.h"
#include "app/AppSettings.h"
#include <juce_cryptography/juce_cryptography.h>

#include <array>
#include <atomic>
#include <cmath>
#include <numbers>

juce::String processorShortName (Processor p)
{
    switch (p)
    {
        case Processor::Denoise: return "NR";
        case Processor::Gate:    return "Gate";
        case Processor::Eq:      return "EQ";
        case Processor::Comp:    return "Comp";
        case Processor::DeEss:   return "DS";
        case Processor::Duck:    return "Duck";
        case Processor::Reverb:  return "Rev";
        case Processor::Limiter: return "Lim";
    }
    return {};
}

juce::String processorName (Processor p)
{
    switch (p)
    {
        case Processor::Denoise: return "Noise removal";
        case Processor::Gate:    return "Noise gate";
        case Processor::Eq:      return "EQ";
        case Processor::Comp:    return "Compressor";
        case Processor::DeEss:   return "De-esser";
        case Processor::Duck:    return "Ducking";
        case Processor::Reverb:  return "Reverb";
        case Processor::Limiter: return "Limiter";
    }
    return {};
}

std::atomic<bool>& processorOn (ProcessingParams& fx, Processor p)
{
    switch (p)
    {
        case Processor::Denoise: return fx.denoiseOn;
        case Processor::Gate:    return fx.gateOn;
        case Processor::Eq:      return fx.eqOn;
        case Processor::Comp:    return fx.compOn;
        case Processor::DeEss:   return fx.deessOn;
        case Processor::Duck:    return fx.duckOn;
        case Processor::Reverb:  return fx.reverbOn;
        case Processor::Limiter: return fx.limiterOn;
    }
    return fx.gateOn;
}

namespace
{
    constexpr char deepFilterModelUrl[] =
        "https://raw.githubusercontent.com/Rikorose/DeepFilterNet/v0.5.6/models/DeepFilterNet3_onnx.tar.gz";
    constexpr char deepFilterModelSha256[] = "c94d91f70911001c946e0fabb4aa9adc37045f45a03b56008cb0c8244cb63616";
    constexpr juce::int64 deepFilterModelSize = 7983136;
    std::atomic<bool> deepFilterModelDownloadClaimed { false };

    juce::File deepFilterModelInstallPath()
    {
        return AppSettings::getLogFolder().getChildFile ("Models").getChildFile ("DeepFilterNet3_onnx.tar.gz");
    }

    bool isOfficialDeepFilterModelArchive (const juce::File& file)
    {
        if (! file.existsAsFile() || file.getSize() != deepFilterModelSize)
            return false;

        return juce::SHA256 (file).toHexString().equalsIgnoreCase (deepFilterModelSha256);
    }

    enum class ModelInstallResult { installed, invalidArchive, fileError };

    ModelInstallResult installDeepFilterModelArchive (const juce::File& source)
    {
        const auto folder = deepFilterModelInstallPath().getParentDirectory();
        if (! folder.createDirectory())
            return ModelInstallResult::fileError;

        const auto staging = folder.getChildFile ("DeepFilterNet3_onnx.tar.gz.installing");
        staging.deleteFile();
        if (! source.copyFileTo (staging))
            return ModelInstallResult::fileError;

        if (! isOfficialDeepFilterModelArchive (staging))
        {
            staging.deleteFile();
            return ModelInstallResult::invalidArchive;
        }

        if (! staging.replaceFileIn (deepFilterModelInstallPath()))
        {
            staging.deleteFile();
            return ModelInstallResult::fileError;
        }

        return ModelInstallResult::installed;
    }

    struct OverviewItem
    {
        juce::String label;
        juce::String value;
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

    float biquadDbAt (const Biquad& q, double freqHz, double fs) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freqHz, 10.0, rate * 0.45);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w);
        const double c2w = std::cos (2.0 * w);
        const double b0 = q.b0, b1 = q.b1, b2 = q.b2;
        const double a1 = q.a1, a2 = q.a2;
        const double num = b0 * b0 + b1 * b1 + b2 * b2 + 2.0 * (b0 * b1 + b1 * b2) * cw + 2.0 * b0 * b2 * c2w;
        const double den = 1.0 + a1 * a1 + a2 * a2 + 2.0 * (a1 + a1 * a2) * cw + 2.0 * a2 * c2w;
        const double mag2 = den > 1.0e-18 ? std::max (num / den, 1.0e-12) : 1.0e-12;
        return (float) (10.0 * std::log10 (mag2));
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

    //==========================================================================
    // Interactive EQ visual (RBJ biquads + draggable band nodes + overview)

    class EqVisual final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
    {
    public:
        // onSelect: a band's handle was clicked or dragged (the panel's knobs follow it).
        EqVisual (MixerEngine& e, ProcessingParams& p, bool hasFilters, std::function<void()> onEdit,
                  std::function<void (int)> onSelectBand)
            : engine (e), fx (p), showFilters (hasFilters), notifyEdit (std::move (onEdit)), onSelect (std::move (onSelectBand))
        {
            rtaDb.fill (kRtaFloorDb);
            fx.eqRtaActive.fetch_add (1, std::memory_order_relaxed);
            makeClickable (*this);
            setTooltip ("Live post-EQ RTA spectrum behind 8 draggable bands. Drag a handle for frequency and gain, "
                        "scroll to adjust bell Q, or double-click a handle to reset.");
            startTimerHz (25);
        }

        ~EqVisual() override
        {
            stopTimer();
            fx.eqRtaActive.fetch_sub (1, std::memory_order_relaxed);
        }

        void setSelected (int band) { selected = band; repaint(); }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            const bool active = fx.eqOn.load();
            const bool hpfOn = showFilters && fx.hpfOn.load();
            const bool lpfOn = showFilters && fx.lpfOn.load();
            const size_t sb = (size_t) selected;
            const float selDb = fx.eqDb[sb].load(), selHz = fx.eqHz[sb].load(), selQ = fx.eqQ[sb].load();
            const bool selBell = omx::eqBandType (selected) == omx::EqBandType::bell;

            juce::Rectangle<int> inner;
            if (showFilters)
                inner = drawVisualFrame (g, getLocalBounds(),
                    {
                        { "HPF",  hpfOn ? formatHzShort (fx.hpfHz.load()) + " Hz" : "Off", hpfOn },
                        { "BAND", juce::String (omx::eqBandShortName (selected)), true },
                        { "GAIN", formatSignedDb (selDb) + " dB", std::abs (selDb) >= 0.1f },
                        { "FREQ", formatHzShort (selHz) + " Hz", false },
                        { "Q",    selBell ? juce::String (selQ, 2) : juce::String ("shelf"), false },
                        { "LPF",  lpfOn ? formatHzShort (fx.lpfHz.load()) + " Hz" : "Off", lpfOn }
                    }, active || hpfOn || lpfOn);
            else
                inner = drawVisualFrame (g, getLocalBounds(),
                    {
                        { "BAND", juce::String (omx::eqBandShortName (selected)), true },
                        { "GAIN", formatSignedDb (selDb) + " dB", std::abs (selDb) >= 0.1f },
                        { "FREQ", formatHzShort (selHz) + " Hz", false },
                        { "Q",    selBell ? juce::String (selQ, 2) : juce::String ("shelf"), false }
                    }, active);

            inner.removeFromBottom (13);   // X frequency axis labels
            inner.removeFromLeft (24);     // Y dB axis labels
            plot = inner.toFloat();
            if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
                return;

            // Grid: frequency verticals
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

            // Grid: dB horizontals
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

            // The same coefficients the audio uses (omx::ParametricEq::design).
            const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
            std::array<Biquad, omx::kEqBands> bands;
            for (int b = 0; b < omx::kEqBands; ++b)
                omx::ParametricEq::design (bands[(size_t) b], b, sr, fx.eqDb[(size_t) b].load(),
                                           fx.eqHz[(size_t) b].load(), fx.eqQ[(size_t) b].load());
            Biquad qHpf, qLpf;
            if (hpfOn) qHpf.setHighPass (sr, fx.hpfHz.load());
            if (lpfOn) qLpf.setLowPass (sr, fx.lpfHz.load());

            const int steps = std::clamp ((int) plot.getWidth(), 80, 300);
            const float zeroY = dbToY (0.0f, plot.getY(), plot.getHeight(), kDbMin, kDbMax);
            juce::Path totalCurve, fillArea, selectedCurve;
            const bool showSelected = active && std::abs (selDb) > 0.1f;

            for (int i = 0; i <= steps; ++i)
            {
                const float frac = (float) i / (float) steps;
                const float x = plot.getX() + frac * plot.getWidth();
                const float hz = kFMin * std::pow (kFMax / kFMin, frac);

                float totalDb = 0.0f;
                if (active)
                    for (const auto& b : bands)
                        totalDb += biquadDbAt (b, hz, sr);
                if (hpfOn) totalDb += biquadDbAt (qHpf, hz, sr);
                if (lpfOn) totalDb += biquadDbAt (qLpf, hz, sr);

                const float y = dbToY (std::clamp (totalDb, kDbMin, kDbMax), plot.getY(), plot.getHeight(), kDbMin, kDbMax);
                const float ys = dbToY (std::clamp (biquadDbAt (bands[sb], hz, sr), kDbMin, kDbMax),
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

            // Live post-EQ RTA spectrum backdrop (-78 .. 0 dBFS mapped across the plot)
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

            // The selected band's own shape, faint, so you see what it contributes.
            if (showSelected)
            {
                g.setColour (t.accent.withAlpha (0.30f));
                g.strokePath (selectedCurve, juce::PathStrokeType (1.0f));
            }

            g.setColour (curveCol);
            g.strokePath (totalCurve, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.restoreState();

            // Handles: filters, then the bands (the selected one drawn last, on top).
            if (hpfOn) drawNodeHandle (g, nodePos (kHpf), "HP", true, hovered == kHpf, dragging == kHpf, true);
            if (lpfOn) drawNodeHandle (g, nodePos (kLpf), "LP", true, hovered == kLpf, dragging == kLpf, true);
            for (int b = 0; b < omx::kEqBands; ++b)
                if (b != selected)
                    drawNodeHandle (g, nodePos (b), omx::eqBandShortName (b), active, hovered == b, dragging == b);
            drawNodeHandle (g, nodePos (selected), omx::eqBandShortName (selected), active, true, dragging == selected);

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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto h = hitTestNode (e.position);
            if (h != hovered) { hovered = h; repaint(); }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hovered != kNone) { hovered = kNone; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragging = hitTestNode (e.position);
            hovered = dragging;
            if (dragging >= 0)
                select (dragging);
            if (dragging != kNone)
                applyDrag (e.position);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging != kNone)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging != kNone) { dragging = kNone; repaint(); }
        }

        // Scroll over a bell (or anywhere, for the selected bell) to change its width.
        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
        {
            int band = hitTestNode (e.position);
            if (band < 0)
                band = selected;
            if (omx::eqBandType (band) != omx::EqBandType::bell || wheel.deltaY == 0.0f)
                return;
            select (band);
            auto& q = fx.eqQ[(size_t) band];
            q.store (std::clamp (q.load() * std::pow (1.25f, wheel.deltaY * 4.0f), omx::kEqMinQ, omx::kEqMaxQ));
            if (notifyEdit) notifyEdit();
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const int node = hitTestNode (e.position);
            if (node == kNone)
                return;
            if (node == kHpf)      fx.hpfHz.store (80.0f);
            else if (node == kLpf) fx.lpfHz.store (18000.0f);
            else
            {
                fx.eqDb[(size_t) node].store (0.0f);
                fx.eqHz[(size_t) node].store (omx::kEqDefaultHz[(size_t) node]);
                fx.eqQ[(size_t) node].store (omx::kEqDefaultQ);
            }
            if (notifyEdit) notifyEdit();
            repaint();
        }

    private:
        static constexpr int kNone = -1, kHpf = 100, kLpf = 101;
        static constexpr int kFftOrder = 11, kFftSize = 1 << kFftOrder, kRtaPoints = 96;
        static constexpr float kFMin = 20.0f, kFMax = 20000.0f, kDbMin = -16.0f, kDbMax = 16.0f;
        static constexpr float kRtaFloorDb = -78.0f;

        void timerCallback() override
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
                const int idx = (wp - kFftSize + i + ProcessingParams::kRtaRingSize) & (ProcessingParams::kRtaRingSize - 1);
                const float s = ring[(size_t) idx];
                fftData[(size_t) i] = s;
                peak = std::max (peak, std::abs (s));
            }

            if (peak < 1.0e-6f)
            {
                bool anyAbove = false;
                for (auto& d : rtaDb)
                {
                    d = std::max (kRtaFloorDb, d - 2.6f);
                    if (d > kRtaFloorDb + 0.2f)
                        anyAbove = true;
                }
                if (hasRtaSignal || anyAbove)
                {
                    hasRtaSignal = anyAbove;
                    repaint();
                }
                return;
            }

            rtaWindow.multiplyWithWindowingTable (fftData.data(), kFftSize);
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

                // +3 dB/octave pink tilt so voice/music spectrum reads naturally across 20 Hz..20 kHz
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

        void select (int band)
        {
            if (band == selected)
                return;
            selected = band;
            if (onSelect) onSelect (band);
            repaint();
        }

        juce::Point<float> nodePos (int n) const noexcept
        {
            if (n == kHpf || n == kLpf)
                return { freqToX ((n == kHpf ? fx.hpfHz : fx.lpfHz).load(), plot.getX(), plot.getWidth(), kFMin, kFMax),
                         dbToY (-3.0f, plot.getY(), plot.getHeight(), kDbMin, kDbMax) };
            if (n < 0 || n >= omx::kEqBands)
                return {};
            return { freqToX (fx.eqHz[(size_t) n].load(), plot.getX(), plot.getWidth(), kFMin, kFMax),
                     dbToY (fx.eqDb[(size_t) n].load(), plot.getY(), plot.getHeight(), kDbMin, kDbMax) };
        }

        int hitTestNode (juce::Point<float> pt) const noexcept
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
            test (selected);   // the selected band wins ties
            for (int b = 0; b < omx::kEqBands; ++b)
                if (b != selected) test (b);
            if (showFilters && fx.hpfOn.load()) test (kHpf);
            if (showFilters && fx.lpfOn.load()) test (kLpf);
            return best;
        }

        void applyDrag (juce::Point<float> pt)
        {
            auto quantize = [] (float v, float step) { return std::round (v / step) * step; };
            const float hz = xToFreq (pt.x, plot.getX(), plot.getWidth(), kFMin, kFMax);
            if (dragging == kHpf)
                fx.hpfHz.store (std::clamp (quantize (hz, 1.0f), 20.0f, 1000.0f));
            else if (dragging == kLpf)
                fx.lpfHz.store (std::clamp (quantize (hz, 10.0f), 1000.0f, 20000.0f));
            else if (dragging >= 0)
            {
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

        MixerEngine& engine;
        ProcessingParams& fx;
        bool showFilters;
        std::function<void()> notifyEdit;
        std::function<void (int)> onSelect;
        juce::Rectangle<float> plot;
        int hovered = kNone, dragging = kNone, selected = omx::kEqLegacyMid;
        juce::dsp::FFT rtaFft { kFftOrder };
        juce::dsp::WindowingFunction<float> rtaWindow { (size_t) kFftSize, juce::dsp::WindowingFunction<float>::hann };
        std::array<float, kFftSize * 2> fftData {};
        std::array<float, kRtaPoints> rtaDb {};
        bool hasRtaSignal = false;
    };

    //==========================================================================
    // Interactive Compressor visual (transfer curve + threshold/ratio + live GR)

    class CompVisual final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        CompVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
            : fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
        {
            makeClickable (*this);
            setTooltip ("Drag T left/right for Threshold, or R up/down for Ratio. Set Knee, Attack and Release with the knobs below.");
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            const bool active = fx.compOn.load();
            const float thr = fx.compThresholdDb.load();
            const float ratio = fx.compRatio.load();
            const float knee = fx.compKneeDb.load();
            omx::Compressor c;
            c.thresholdDb = thr;
            c.ratio = ratio;
            c.kneeDb = knee;
            const float makeup = c.makeupDb();
            const float gr = getGrDb ? getGrDb() : 0.0f;

            auto inner = drawVisualFrame (g, getLocalBounds(),
                {
                    { "THR",    juce::String (thr, 1) + " dB", false },
                    { "RATIO",  juce::String (ratio, 1) + ":1", false },
                    { "KNEE",   juce::String (knee, 1) + " dB", false },
                    { "MAKEUP", "+" + juce::String (makeup, 1) + " dB", makeup > 0.2f }
                }, active);

            auto grCol = inner.removeFromRight (44);
            drawRightReductionBar (g, grCol, "GR", gr, 24.0f, active, t.meterMid);

            inner.removeFromRight (6);
            inner.removeFromBottom (12);
            inner.removeFromLeft (24);
            plot = inner.toFloat();
            if (plot.getWidth() < 40.0f || plot.getHeight() < 30.0f)
                return;

            // Grid (-60..0 in, -60..+12 out)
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

            // 1:1 unity reference
            {
                const float x0 = linearToX (-60.0f, plot.getX(), plot.getWidth(), kInMin, kInMax);
                const float y0 = dbToY (-60.0f, plot.getY(), plot.getHeight(), kOutMin, kOutMax);
                const float x1 = linearToX (0.0f, plot.getX(), plot.getWidth(), kInMin, kInMax);
                const float y1 = dbToY (0.0f, plot.getY(), plot.getHeight(), kOutMin, kOutMax);
                g.setColour (t.line.withAlpha (0.65f));
                g.drawLine (x0, y0, x1, y1, 1.0f);
            }

            // Threshold guide
            const float tx = linearToX (thr, plot.getX(), plot.getWidth(), kInMin, kInMax);
            g.setColour (t.accent.withAlpha (0.25f));
            g.fillRect (tx, plot.getY(), 1.0f, plot.getHeight());

            // Transfer curve + fill above/below
            juce::Path curve;
            constexpr int N = 72;
            for (int i = 0; i <= N; ++i)
            {
                const float inDb = kInMin + (kInMax - kInMin) * ((float) i / (float) N);
                const float outDb = active
                    ? (inDb - omx::Compressor::staticReductionDb (inDb, thr, ratio, knee) + makeup)
                    : inDb;
                const float x = linearToX (inDb, plot.getX(), plot.getWidth(), kInMin, kInMax);
                const float y = dbToY (std::clamp (outDb, kOutMin, kOutMax), plot.getY(), plot.getHeight(), kOutMin, kOutMax);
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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto h = hitTestNode (e.position);
            if (h != hovered) { hovered = h; repaint(); }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hovered != Node::None) { hovered = Node::None; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragging = hitTestNode (e.position);
            hovered = dragging;
            dragStartY = e.position.y;
            dragStartRatio = fx.compRatio.load();
            if (dragging == Node::Thresh)
                applyDrag (e.position);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging != Node::None)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging != Node::None) { dragging = Node::None; repaint(); }
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const auto h = hitTestNode (e.position);
            if (h == Node::Thresh)      fx.compThresholdDb.store (-18.0f);
            else if (h == Node::Ratio)  fx.compRatio.store (3.0f);
            else return;
            if (notifyEdit) notifyEdit();
            repaint();
        }

    private:
        enum class Node { None, Thresh, Ratio };
        static constexpr float kInMin = -60.0f, kInMax = 0.0f, kOutMin = -60.0f, kOutMax = 12.0f;

        float evalOutDb (float inDb) const noexcept
        {
            omx::Compressor c;
            c.thresholdDb = fx.compThresholdDb.load();
            c.ratio = fx.compRatio.load();
            c.kneeDb = fx.compKneeDb.load();
            return std::clamp (inDb - omx::Compressor::staticReductionDb (inDb, c.thresholdDb, c.ratio, c.kneeDb) + c.makeupDb(), kOutMin, kOutMax);
        }

        juce::Point<float> threshNodePos() const noexcept
        {
            const float thr = fx.compThresholdDb.load();
            return { linearToX (thr, plot.getX(), plot.getWidth(), kInMin, kInMax),
                     dbToY (evalOutDb (thr), plot.getY(), plot.getHeight(), kOutMin, kOutMax) };
        }

        juce::Point<float> ratioNodePos() const noexcept
        {
            const float rx = std::min (-2.0f, fx.compThresholdDb.load() + 14.0f);
            return { linearToX (rx, plot.getX(), plot.getWidth(), kInMin, kInMax),
                     dbToY (evalOutDb (rx), plot.getY(), plot.getHeight(), kOutMin, kOutMax) };
        }

        Node hitTestNode (juce::Point<float> pt) const noexcept
        {
            if (plot.isEmpty()) return Node::None;
            const float dt = pt.getDistanceFrom (threshNodePos());
            const float dr = pt.getDistanceFrom (ratioNodePos());
            if (dt < 18.0f && dt <= dr) return Node::Thresh;
            if (dr < 18.0f) return Node::Ratio;
            return Node::None;
        }

        void applyDrag (juce::Point<float> pt)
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

        ProcessingParams& fx;
        std::function<float()> getGrDb;
        std::function<void()> notifyEdit;
        juce::Rectangle<float> plot;
        Node hovered = Node::None, dragging = Node::None;
        float dragStartY = 0.0f, dragStartRatio = 3.0f;
    };

    //==========================================================================
    // Interactive Gate visual (hysteresis band + range floor + open/closed state)

    class GateVisual final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        GateVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
            : fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
        {
            makeClickable (*this);
            setTooltip ("Drag T left/right for Threshold, or F up/down for Range floor. Set Attack, Hold and Release with the knobs below.");
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            const bool active = fx.gateOn.load();
            const float thr = fx.gateThresholdDb.load();
            const float range = fx.gateRangeDb.load();
            const float red = getGrDb ? getGrDb() : 0.0f;
            const bool closed = active && red > 1.0f;

            auto inner = drawVisualFrame (g, getLocalBounds(),
                {
                    { "THR",   juce::String (thr, 1) + " dB", false },
                    { "HYST",  juce::String (thr - 4.0f, 1) + " dB", false },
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

            // 4 dB hysteresis band [thr - 4, thr]
            const float xClose = linearToX (std::max (kMinDb, thr - 4.0f), plot.getX(), plot.getWidth(), kMinDb, kMaxDb);
            const float xOpen  = linearToX (thr, plot.getX(), plot.getWidth(), kMinDb, kMaxDb);
            g.setColour (t.accent.withAlpha (0.14f));
            g.fillRect (xClose, plot.getY(), std::max (2.0f, xOpen - xClose), plot.getHeight());

            // Transfer line (gated below thr, 1:1 above thr)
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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto h = hitTestNode (e.position);
            if (h != hovered) { hovered = h; repaint(); }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hovered != Node::None) { hovered = Node::None; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            dragging = hitTestNode (e.position);
            hovered = dragging;
            dragStartY = e.position.y;
            dragStartRange = fx.gateRangeDb.load();
            if (dragging == Node::Thresh)
                applyDrag (e.position);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging != Node::None)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging != Node::None) { dragging = Node::None; repaint(); }
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            const auto h = hitTestNode (e.position);
            if (h == Node::Thresh)     fx.gateThresholdDb.store (-50.0f);
            else if (h == Node::Range) fx.gateRangeDb.store (-40.0f);
            else return;
            if (notifyEdit) notifyEdit();
            repaint();
        }

    private:
        enum class Node { None, Thresh, Range };
        static constexpr float kMinDb = -80.0f, kMaxDb = 0.0f;

        juce::Point<float> threshPos() const noexcept
        {
            const float thr = fx.gateThresholdDb.load();
            return { linearToX (thr, plot.getX(), plot.getWidth(), kMinDb, kMaxDb),
                     dbToY (thr, plot.getY(), plot.getHeight(), kMinDb, kMaxDb) };
        }

        juce::Point<float> rangePos() const noexcept
        {
            const float thr = fx.gateThresholdDb.load();
            const float rx = std::max (-76.0f, thr - 14.0f);
            const float ry = std::clamp (rx + fx.gateRangeDb.load(), kMinDb, kMaxDb);
            return { linearToX (rx, plot.getX(), plot.getWidth(), kMinDb, kMaxDb),
                     dbToY (ry, plot.getY(), plot.getHeight(), kMinDb, kMaxDb) };
        }

        Node hitTestNode (juce::Point<float> pt) const noexcept
        {
            if (plot.isEmpty()) return Node::None;
            const float dt = pt.getDistanceFrom (threshPos());
            const float dr = pt.getDistanceFrom (rangePos());
            if (dt < 18.0f && dt <= dr) return Node::Thresh;
            if (dr < 18.0f) return Node::Range;
            return Node::None;
        }

        void applyDrag (juce::Point<float> pt)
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

        ProcessingParams& fx;
        std::function<float()> getGrDb;
        std::function<void()> notifyEdit;
        juce::Rectangle<float> plot;
        Node hovered = Node::None, dragging = Node::None;
        float dragStartY = 0.0f, dragStartRange = -40.0f;
    };

    //==========================================================================
    // Interactive De-esser visual (configurable detector + linked high shelf)

    class DeEssVisual final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        DeEssVisual (MixerEngine& e, ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
            : engine (e), fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
        {
            makeClickable (*this);
            setTooltip ("Drag the Max cut node vertically, or drag the left Threshold marker. Set the detector frequency with the knob below.");
        }

        void paint (juce::Graphics& g) override
        {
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

            // Left interactive Threshold column (-60..0 dB)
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

                const float bpWeight = std::clamp ((biquadDbAt (bp, hz, sr) + 18.0f) / 18.0f, 0.0f, 1.0f);
                const float by = plot.getBottom() - bpWeight * (plot.getHeight() * 0.25f);
                const float my = dbToY (std::clamp (biquadDbAt (maxShelf, hz, sr), kDbMin, kDbMax),
                                        plot.getY(), plot.getHeight(), kDbMin, kDbMax);
                const float ly = dbToY (std::clamp (biquadDbAt (liveShelf, hz, sr), kDbMin, kDbMax),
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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const bool h = plot.contains (e.position) && e.position.getDistanceFrom (maxPos()) < 18.0f;
            if (h != hovered) { hovered = h; repaint(); }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hovered) { hovered = false; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (threshLane.contains (e.position))
                dragging = DragPart::Thresh;
            else if (plot.contains (e.position))
                dragging = DragPart::MaxCut;
            else
                dragging = DragPart::None;

            if (dragging != DragPart::None)
                applyDrag (e.position);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging != DragPart::None)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging != DragPart::None) { dragging = DragPart::None; repaint(); }
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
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

    private:
        enum class DragPart { None, Thresh, MaxCut };
        static constexpr float kFMin = 500.0f, kFMax = 20000.0f, kDbMin = -22.0f, kDbMax = 4.0f;

        juce::Point<float> maxPos() const noexcept
        {
            const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
            const float detectHz = omx::DeEsser::clampDetectorHz (fx.deessFreqHz.load(), sr);
            return { freqToX (omx::DeEsser::shelfFrequencyFor (detectHz), plot.getX(), plot.getWidth(), kFMin, kFMax),
                     dbToY (-fx.deessMaxDb.load(), plot.getY(), plot.getHeight(), kDbMin, kDbMax) };
        }

        void applyDrag (juce::Point<float> pt)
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

        MixerEngine& engine;
        ProcessingParams& fx;
        std::function<float()> getGrDb;
        std::function<void()> notifyEdit;
        juce::Rectangle<float> plot, threshLane;
        bool hovered = false;
        DragPart dragging = DragPart::None;
    };

    //==========================================================================
    // Interactive Ducking visual (sidechain trigger curve + live sidechain input)

    class DuckVisual final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        DuckVisual (MixerEngine& e, ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
            : engine (e), fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
        {
            makeClickable (*this);
            setTooltip ("Drag the node left/right for Threshold and up/down for Depth. Double-click to reset.");
        }

        void paint (juce::Graphics& g) override
        {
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

            // Live sidechain level bar
            if (src >= 0)
            {
                const float sx = linearToX (srcDb, plot.getX(), plot.getWidth(), -80.0f, 0.0f);
                const bool triggered = active && srcDb >= thr;
                g.setColour ((triggered ? t.accent : t.meterLow).withAlpha (0.24f));
                g.fillRect (plot.getX(), plot.getY(), sx - plot.getX(), plot.getHeight());
                g.setColour (triggered ? t.accent : t.meterLow);
                g.fillRect (sx - 1.0f, plot.getY(), 2.0f, plot.getHeight());
            }

            // Step curve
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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const bool h = ! plot.isEmpty() && e.position.getDistanceFrom (nodePos()) < 18.0f;
            if (h != hovered) { hovered = h; repaint(); }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hovered) { hovered = false; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (plot.contains (e.position))
            {
                dragging = true;
                applyDrag (e.position);
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging) { dragging = false; repaint(); }
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (! plot.contains (e.position)) return;
            fx.duckThresholdDb.store (-40.0f);
            fx.duckDepthDb.store (-12.0f);
            if (notifyEdit) notifyEdit();
            repaint();
        }

    private:
        juce::Point<float> nodePos() const noexcept
        {
            return { linearToX (fx.duckThresholdDb.load(), plot.getX(), plot.getWidth(), -80.0f, 0.0f),
                     dbToY (fx.duckDepthDb.load(), plot.getY(), plot.getHeight(), -40.0f, 0.0f) };
        }

        void applyDrag (juce::Point<float> pt)
        {
            const float thr = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), -80.0f, 0.0f) * 2.0f) * 0.5f;
            const float depth = std::round (yToDb (pt.y, plot.getY(), plot.getHeight(), -40.0f, 0.0f) * 2.0f) * 0.5f;
            fx.duckThresholdDb.store (std::clamp (thr, -80.0f, 0.0f));
            fx.duckDepthDb.store (std::clamp (depth, -40.0f, 0.0f));
            if (notifyEdit) notifyEdit();
            repaint();
        }

        MixerEngine& engine;
        ProcessingParams& fx;
        std::function<float()> getGrDb;
        std::function<void()> notifyEdit;
        juce::Rectangle<float> plot;
        bool hovered = false, dragging = false;
    };

    //==========================================================================
    // Interactive Reverb decay visual (pre-delay + decay envelope; X = Room, Y = Mix)

    class ReverbVisual final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        ReverbVisual (ProcessingParams& p, std::function<void()> onEdit)
            : fx (p), notifyEdit (std::move (onEdit))
        {
            makeClickable (*this);
            setTooltip ("Drag left/right for Room size and up/down for Wet mix. Double-click to reset.");
        }

        void paint (juce::Graphics& g) override
        {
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

            // Early impulse + pre-delay gap + exponential room decay tail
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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const bool h = ! plot.isEmpty() && e.position.getDistanceFrom (nodePos()) < 18.0f;
            if (h != hovered) { hovered = h; repaint(); }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hovered) { hovered = false; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (plot.contains (e.position))
            {
                dragging = true;
                applyDrag (e.position);
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging) { dragging = false; repaint(); }
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (! plot.contains (e.position)) return;
            fx.reverbRoom.store (0.45f);
            fx.reverbMix.store (0.20f);
            if (notifyEdit) notifyEdit();
            repaint();
        }

    private:
        juce::Point<float> nodePos() const noexcept
        {
            return { linearToX (fx.reverbRoom.load(), plot.getX(), plot.getWidth(), 0.0f, 1.0f),
                     dbToY (fx.reverbMix.load(), plot.getY(), plot.getHeight(), 0.0f, 1.0f) };
        }

        void applyDrag (juce::Point<float> pt)
        {
            const float room = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), 0.0f, 1.0f) * 100.0f) * 0.01f;
            const float mix  = std::round (yToDb (pt.y, plot.getY(), plot.getHeight(), 0.0f, 1.0f) * 100.0f) * 0.01f;
            fx.reverbRoom.store (std::clamp (room, 0.0f, 1.0f));
            fx.reverbMix.store (std::clamp (mix, 0.0f, 1.0f));
            if (notifyEdit) notifyEdit();
            repaint();
        }

        ProcessingParams& fx;
        std::function<void()> notifyEdit;
        juce::Rectangle<float> plot;
        bool hovered = false, dragging = false;
    };

    //==========================================================================
    // Interactive Strip Limiter visual (transfer curve with Drive + Ceiling + GR)

    class LimiterVisual final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        LimiterVisual (ProcessingParams& p, std::function<float()> grFn, std::function<void()> onEdit)
            : fx (p), getGrDb (std::move (grFn)), notifyEdit (std::move (onEdit))
        {
            makeClickable (*this);
            setTooltip ("Drag left/right for Drive and up/down for Ceiling. Double-click to reset.");
        }

        void paint (juce::Graphics& g) override
        {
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

            // Unity reference diagonal
            g.setColour (t.line);
            g.drawLine (plot.getX(), plot.getBottom(), plot.getRight(), plot.getY(), 1.0f);

            // Ceiling line
            const float ceilY = dbToY (ceil, plot.getY(), plot.getHeight(), -30.0f, 0.0f);
            g.setColour ((active ? t.accent : t.textFaint).withAlpha (0.45f));
            g.drawLine (plot.getX(), ceilY, plot.getRight(), ceilY, 1.0f);

            // Driven + brickwall limited transfer curve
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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const bool h = ! plot.isEmpty() && e.position.getDistanceFrom (nodePos()) < 18.0f;
            if (h != hovered) { hovered = h; repaint(); }
        }

        void mouseExit (const juce::MouseEvent&) override
        {
            if (hovered) { hovered = false; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (plot.contains (e.position))
            {
                dragging = true;
                applyDrag (e.position);
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (dragging) { dragging = false; repaint(); }
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (! plot.contains (e.position)) return;
            fx.limiterDriveDb.store (0.0f);
            fx.limiterCeilingDb.store (-1.0f);
            if (notifyEdit) notifyEdit();
            repaint();
        }

    private:
        juce::Point<float> nodePos() const noexcept
        {
            return { linearToX (fx.limiterDriveDb.load(), plot.getX(), plot.getWidth(), 0.0f, 24.0f),
                     dbToY (fx.limiterCeilingDb.load(), plot.getY(), plot.getHeight(), -24.0f, -0.1f) };
        }

        void applyDrag (juce::Point<float> pt)
        {
            const float drive = std::round (xToLinear (pt.x, plot.getX(), plot.getWidth(), 0.0f, 24.0f) * 2.0f) * 0.5f;
            const float ceil  = std::round (yToDb (pt.y, plot.getY(), plot.getHeight(), -24.0f, -0.1f) * 10.0f) * 0.1f;
            fx.limiterDriveDb.store (std::clamp (drive, 0.0f, 24.0f));
            fx.limiterCeilingDb.store (std::clamp (ceil, -24.0f, -0.1f));
            if (notifyEdit) notifyEdit();
            repaint();
        }

        ProcessingParams& fx;
        std::function<float()> getGrDb;
        std::function<void()> notifyEdit;
        juce::Rectangle<float> plot;
        bool hovered = false, dragging = false;
    };

    //==========================================================================
    // Interactive Noise Removal visual (live voice-activity sparkline + amount)

    class DenoiseVisual final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        DenoiseVisual (ProcessingParams& p, std::function<void()> onEdit)
            : fx (p), notifyEdit (std::move (onEdit))
        {
            makeClickable (*this);
            setTooltip ("Shows live activity estimate vs steady noise. Drag across the amount lane to set suppression.");
        }

        void pushSample()
        {
            const float vp = fx.denoiseOn.load() && ! fx.denoiseUnavailable.load()
                ? juce::jlimit (0.0f, 1.0f, fx.voiceProbability.load()) : 0.0f;
            history[(size_t) head] = vp;
            head = (head + 1) % kHist;
            repaint();
        }

        void paint (juce::Graphics& g) override
        {
            const auto& t = Theme::p();
            const bool unavail = fx.denoiseUnavailable.load();
            const bool loading = fx.denoiseLoading.load();
            const bool deepFilter = fx.denoiseModel.load() == (int) omx::Denoiser::Model::DeepFilterNet;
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

            // Right interactive Amount column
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

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (amountLane.contains (e.position) || plot.contains (e.position))
            {
                dragging = true;
                applyDrag (e.position);
            }
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (dragging)
                applyDrag (e.position);
        }

        void mouseUp (const juce::MouseEvent&) override { dragging = false; }

        void mouseDoubleClick (const juce::MouseEvent&) override
        {
            fx.denoiseAmount.store (1.0f);
            if (notifyEdit) notifyEdit();
            repaint();
        }

    private:
        void applyDrag (juce::Point<float> pt)
        {
            auto track = amountLane.withTrimmedTop (13.0f).withTrimmedBottom (13.0f);
            const float amt = std::clamp (1.0f - (pt.y - track.getY()) / std::max (1.0f, track.getHeight()), 0.0f, 1.0f);
            fx.denoiseAmount.store (std::round (amt * 100.0f) * 0.01f);
            if (notifyEdit) notifyEdit();
            repaint();
        }

        static constexpr int kHist = 96;
        ProcessingParams& fx;
        std::function<void()> notifyEdit;
        std::array<float, kHist> history {};
        int head = 0;
        juce::Rectangle<float> plot, amountLane;
        bool dragging = false;
    };
}

//==============================================================================
// PanelBase

PanelBase::PanelBase (const juce::String& t, std::atomic<bool>* flag) : title (t), onFlag (flag)
{
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    setTitle (t);

    if (onFlag != nullptr)
    {
        makeLamp (onButton, "accent");
        onButton.setToggleState (onFlag->load(), juce::dontSendNotification);
        onButton.setTitle (t + " on");
        onButton.onClick = [this]
        {
            onFlag->store (onButton.getToggleState());
            repaintVisual();
            if (onChange) onChange();
        };
        addAndMakeVisible (onButton);
    }

    startTimerHz (30);
}

void PanelBase::addKnob (const KnobSpec& spec)
{
    Knob k;
    k.label = spec.label;
    k.target = &spec.target;
    k.scale = spec.scale;
    k.slider = std::make_unique<DbSlider> (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
    auto* s = k.slider.get();

    s->setRange (spec.min, spec.max, spec.step);
    if (spec.skewMid > 0.0)
        s->setSkewFactorFromMidPoint (spec.skewMid);
    s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 72, 18);
    const auto suffix = spec.suffix;
    s->textFromValueFunction = [suffix] (double v)
    {
        const bool whole = std::abs (v) >= 100.0 || suffix == " %";
        return juce::String (v, whole ? 0 : 1) + suffix;
    };
    if (suffix == " Hz")
    {
        s->valueFromTextFunction = [] (const juce::String& txt)
        {
            const double v = txt.getDoubleValue();
            return txt.containsIgnoreCase ("k") ? v * 1000.0 : v;
        };
    }
    const double span = spec.max - spec.min;
    s->keyStep  = spec.suffix == " dB" ? 1.0 : juce::jmax (spec.step, span / 50.0);
    s->pageStep = spec.suffix == " dB" ? 6.0 : span / 10.0;
    s->homeValue = spec.min <= 0.0 && spec.max >= 0.0 && spec.suffix == " dB" ? 0.0
                 : spec.skewMid > 0.0 ? spec.skewMid : spec.max;
    s->setDoubleClickReturnValue (true, s->homeValue);

    s->setValue (spec.target.load() * spec.scale, juce::dontSendNotification);
    s->updateText();
    s->setTitle (title + " " + spec.label);
    s->setWantsKeyboardFocus (true);
    makeClickable (*s);

    auto* target = &spec.target;
    const double scale = spec.scale;
    s->onValueChange = [this, s, target, scale]
    {
        target->store ((float) (s->getValue() / scale));
        repaintVisual();
        if (onChange) onChange();
    };

    addAndMakeVisible (s);
    knobs.push_back (std::move (k));
}

void PanelBase::syncKnobsFromTargets()
{
    for (auto& k : knobs)
    {
        if (k.target != nullptr && k.slider != nullptr)
        {
            k.slider->setValue (k.target->load() * k.scale, juce::dontSendNotification);
            k.slider->updateText();
        }
    }
}

void PanelBase::setMeter (std::atomic<float>* gainMeter, const juce::String& label)
{
    meterSource = gainMeter;
    meterLabel = label;
}

void PanelBase::setVisual (std::unique_ptr<juce::Component> v, int height)
{
    visual = std::move (v);
    visualHeight = height;
    if (visual != nullptr)
        addAndMakeVisible (*visual);
}

void PanelBase::repaintVisual()
{
    if (visual != nullptr)
        visual->repaint();
}

void PanelBase::timerCallback()
{
    if (meterSource != nullptr)
    {
        const float reduction = -juce::Decibels::gainToDecibels (meterSource->exchange (1.0f), -60.0f);
        meterDb = juce::jmax (reduction, meterDb * 0.85f);
        repaint (meterArea);
    }
    tick();
}

void PanelBase::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();

    g.setColour (t.text);
    g.setFont (Theme::ui (15.0f, true));
    g.drawText (title, titleArea, juce::Justification::centredLeft);

    g.setFont (Theme::ui (11.5f, true).withExtraKerningFactor (0.04f));
    g.setColour (t.textFaint);
    for (const auto& k : knobs)
        g.drawText (k.label.toUpperCase(), k.slider->getBounds().withHeight (16).translated (0, -16),
                    juce::Justification::centred);

    if (meterSource != nullptr)
    {
        auto r = meterArea;
        g.setFont (Theme::ui (11.5f, true));
        g.setColour (t.textFaint);
        g.drawText (meterLabel.toUpperCase(), r.removeFromLeft (110), juce::Justification::centredLeft);

        auto readout = r.removeFromRight (60);
        auto bar = r.toFloat().withSizeKeepingCentre ((float) r.getWidth(), 8.0f);
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (bar, 2.0f);
        g.setColour (t.meterMid);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, meterDb / 24.0f)), 2.0f);

        g.setFont (Theme::mono (12.0f));
        g.setColour (t.textDim);
        g.drawText (meterDb < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (meterDb, 1) + " dB",
                    readout, juce::Justification::centredRight);
    }

    if (help.isNotEmpty())
    {
        g.setFont (Theme::ui (12.0f));
        g.setColour (t.textDim);
        g.drawFittedText (help, helpArea, juce::Justification::topLeft, 3);
    }
}

void PanelBase::resized()
{
    auto r = getLocalBounds().reduced (Theme::s3);

    auto top = r.removeFromTop (30);
    if (onFlag != nullptr)
        onButton.setBounds (top.removeFromRight (64));
    titleArea = top;
    r.removeFromTop (Theme::s2);

    if (visual != nullptr && visualHeight > 0)
    {
        visual->setBounds (r.removeFromTop (visualHeight));
        r.removeFromTop (Theme::s2);
    }

    layoutExtra (r);

    if (! knobs.empty())
    {
        r.removeFromTop (16);   // knob labels
        auto row = r.removeFromTop (76);
        const int w = row.getWidth() / (int) knobs.size();
        for (auto& k : knobs)
            k.slider->setBounds (row.removeFromLeft (w).reduced (4, 0));
        r.removeFromTop (Theme::s2);
    }

    meterArea = meterSource != nullptr ? r.removeFromTop (20) : juce::Rectangle<int>();
    if (meterSource != nullptr)
        r.removeFromTop (Theme::s2);
    helpArea = r;
}

//==============================================================================
// ProcessorPanel

ProcessorPanel::ProcessorPanel (MixerEngine& e, ProcessingParams& params, Processor p, int strip)
    : PanelBase (processorName (p), &processorOn (params, p)),
      engine (e), fx (params), kind (p), stripIndex (strip),
      deepFilterModelProgressBar (deepFilterModelProgressValue)
{
    const bool onBus = stripIndex < 0;
    auto onVisualEdit = [this] { syncFromVisual(); };
    auto grFn = [this] { return getSmoothedReductionDb(); };

    int width = 390;
    int height = 390;

    switch (p)
    {
        case Processor::Denoise:
            setVisual (std::make_unique<DenoiseVisual> (fx, onVisualEdit), 146);
            addKnob ({ "Amount", 0, 100, 1, " %", fx.denoiseAmount, 0.0, 100.0 });
            setMeter (nullptr, {});

            denoiseModel.addItem ("RNNoise", (int) omx::Denoiser::Model::RNNoise + 1);
            denoiseModel.addItem ("DeepFilterNet 3", (int) omx::Denoiser::Model::DeepFilterNet + 1);
            denoiseModel.setSelectedId (juce::jlimit (0, 1, fx.denoiseModel.load()) + 1, juce::dontSendNotification);
            denoiseModel.setTitle ("Noise removal model");
            denoiseModel.setTooltip ("RNNoise is lightweight. DeepFilterNet 3 gives higher quality at higher CPU and latency.");
            denoiseModel.onChange = [this]
            {
                fx.denoiseModel.store (denoiseModel.getSelectedId() - 1);
                repaintVisual();
                if (onChange) onChange();
            };
            makeClickable (denoiseModel);
            addAndMakeVisible (denoiseModel);

            getDeepFilterModelButton.setButtonText ("Download");
            getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 model.");
            getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 model");
            getDeepFilterModelButton.onClick = [this]
            {
                if (deepFilterDownloadActive)
                    cancelDeepFilterModelDownload();
                else
                    startDeepFilterModelDownload();
            };
            addAndMakeVisible (getDeepFilterModelButton);

            deepFilterModelProgressBar.setPercentageDisplay (true);
            deepFilterModelProgressBar.setTextToDisplay ("Downloading model");
            deepFilterModelProgressBar.setTooltip ("Verifies the pinned model archive before replacing the installed copy.");
            addAndMakeVisible (deepFilterModelProgressBar);
            deepFilterModelProgressBar.setVisible (false);

            installDeepFilterModelButton.setTooltip ("Install a downloaded DeepFilterNet3_onnx.tar.gz model archive.");
            installDeepFilterModelButton.setTitle ("Install DeepFilterNet 3 model archive");
            installDeepFilterModelButton.onClick = [this]
            {
                deepFilterModelChooser = std::make_unique<juce::FileChooser> (
                    "Select the official DeepFilterNet 3 model archive", juce::File(), "*.tar.gz");
                juce::Component::SafePointer<ProcessorPanel> safe (this);
                deepFilterModelChooser->launchAsync (
                    juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe] (const juce::FileChooser& chooser)
                    {
                        if (safe == nullptr || chooser.getResult() == juce::File())
                            return;

                        const auto result = installDeepFilterModelArchive (chooser.getResult());
                        if (result != ModelInstallResult::installed)
                        {
                            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                "Model not installed",
                                result == ModelInstallResult::invalidArchive
                                    ? "This file doesn't match the pinned official DeepFilterNet 3 model archive."
                                    : "OpenMix couldn't copy the model archive into its Models folder.");
                            return;
                        }

                        omx::Denoiser::refreshDeepFilterNetAvailability();
                        safe->repaintVisual();
                        safe->setHelp ("DeepFilterNet 3 model installed. Select DeepFilterNet 3 above; it loads on a worker thread.");
                        if (safe->onChange) safe->onChange();
                    });
            };
            addAndMakeVisible (installDeepFilterModelButton);

            setHelp ("RNNoise is lightweight. DeepFilterNet 3 gives higher quality with more CPU and about 100 ms latency. "
                     "Download installs the verified official model. Install... imports a local copy. Amount blends processed audio with delayed dry audio.");
            height = 430;
            break;

        case Processor::Gate:
            width = 460;
            setVisual (std::make_unique<GateVisual> (fx, grFn, onVisualEdit), 156);
            addKnob ({ "Threshold", -80, 0, 0.5, " dB", fx.gateThresholdDb });
            addKnob ({ "Range", -80, 0, 0.5, " dB", fx.gateRangeDb });
            addKnob ({ "Attack", 0.1, 100, 0.1, " ms", fx.gateAttackMs, 1.0 });
            addKnob ({ "Hold", 0, 500, 1, " ms", fx.gateHoldMs, 80.0 });
            addKnob ({ "Release", 10, 1000, 1, " ms", fx.gateReleaseMs, 120.0 });
            setMeter (&fx.gateGain, "Reduction");
            setHelp ("Attack: 0.1-100 ms. Hold: 0-500 ms. Release: 10-1000 ms. Controls how quickly the gate opens, waits, and closes. Threshold has 4 dB hysteresis; Range sets the closed level.");
            height = 410;
            break;

        case Processor::Eq:
            width = 460;
            width = 560;
            setVisual (std::make_unique<EqVisual> (engine, fx, ! onBus, onVisualEdit, [this] (int b) { selectEqBand (b); }), 220);
            {
                for (int b = 0; b < omx::kEqBands; ++b)
                {
                    auto& key = eqBandKeys[(size_t) b];
                    key.setButtonText (omx::eqBandShortName (b));
                    makeLamp (key, "key");
                    key.setTitle (b == 0 ? "Low shelf" : b == omx::kEqBands - 1 ? "High shelf" : "Band " + juce::String (b + 1));
                    key.onClick = [this, b] { selectEqBand (b); };
                    addAndMakeVisible (key);
                }

                auto setupKnob = [this] (DbSlider& k, juce::Label& label, const juce::String& text)
                {
                    k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
                    k.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 72, 18);
                    k.setWantsKeyboardFocus (true);
                    makeClickable (k);
                    addAndMakeVisible (k);
                    label.setText (text, juce::dontSendNotification);
                    label.setFont (Theme::ui (11.5f, true));
                    label.setColour (juce::Label::textColourId, Theme::p().textFaint);
                    label.setJustificationType (juce::Justification::centred);
                    addAndMakeVisible (label);
                };
                setupKnob (eqGainKnob, eqGainLabel, "GAIN");
                setupKnob (eqFreqKnob, eqFreqLabel, "FREQ");
                setupKnob (eqQKnob, eqQLabel, "Q");

                eqGainKnob.setRange (-omx::kEqMaxDb, omx::kEqMaxDb, 0.1);
                eqGainKnob.getProperties().set ("bipolar", true);
                eqGainKnob.setDoubleClickReturnValue (true, 0.0);
                eqGainKnob.textFromValueFunction = [] (double v) { return (v > 0.05 ? "+" : "") + juce::String (v, 1) + " dB"; };
                eqGainKnob.onValueChange = [this]
                {
                    fx.eqDb[(size_t) eqBand].store ((float) eqGainKnob.getValue());
                    repaintVisual();
                    if (onChange) onChange();
                };

                eqFreqKnob.textFromValueFunction = [] (double v) { return v >= 1000.0 ? juce::String (v / 1000.0, 2) + " kHz" : juce::String (juce::roundToInt (v)) + " Hz"; };
                eqFreqKnob.valueFromTextFunction = [] (const juce::String& s) { const double v = s.getDoubleValue(); return s.containsIgnoreCase ("k") ? v * 1000.0 : v; };
                eqFreqKnob.onValueChange = [this]
                {
                    fx.eqHz[(size_t) eqBand].store ((float) eqFreqKnob.getValue());
                    repaintVisual();
                };

                eqQKnob.setRange (omx::kEqMinQ, omx::kEqMaxQ, 0.01);
                eqQKnob.setSkewFactorFromMidPoint (1.5);
                eqQKnob.setDoubleClickReturnValue (true, omx::kEqDefaultQ);
                eqQKnob.homeValue = omx::kEqDefaultQ;
                eqQKnob.keyStep = 0.1; eqQKnob.pageStep = 1.0;
                eqQKnob.textFromValueFunction = [] (double v) { return juce::String (v, 2); };
                eqQKnob.onValueChange = [this]
                {
                    fx.eqQ[(size_t) eqBand].store ((float) eqQKnob.getValue());
                    repaintVisual();
                };

                selectEqBand (eqBand);
            }
            setHelp ("Eight bands: a low shelf (LS), six bells (2 to 7) and a high shelf (HS). Pick a band with its key "
                     "or its handle; drag handles on the graph, scroll over one to change its width.");
            height = 466;
            if (! onBus)
            {
                makeLamp (hpfToggle, "key");
                hpfToggle.setClickingTogglesState (true);
                hpfToggle.setToggleState (fx.hpfOn.load(), juce::dontSendNotification);
                hpfToggle.setTitle ("High-pass filter");
                hpfToggle.setTooltip ("High-pass filter: cut rumble below the cutoff.");
                hpfToggle.onClick = [this]
                {
                    const bool enabled = hpfToggle.getToggleState();
                    fx.hpfOn.store (enabled);
                    hpfCutoffSlider.setEnabled (enabled);
                    hpfCutoffSlider.setAlpha (enabled ? 1.0f : 0.45f);
                    repaintVisual();
                    if (onChange) onChange();
                };
                addAndMakeVisible (hpfToggle);

                hpfCutoffSlider.setRange (20.0, 1000.0, 1.0);
                hpfCutoffSlider.setSkewFactorFromMidPoint (80.0);
                hpfCutoffSlider.setDoubleClickReturnValue (true, 80.0);
                hpfCutoffSlider.textFromValueFunction = [] (double v) { return juce::String ((int) v) + " Hz"; };
                hpfCutoffSlider.setValue (fx.hpfHz.load(), juce::dontSendNotification);
                hpfCutoffSlider.setEnabled (fx.hpfOn.load());
                hpfCutoffSlider.setAlpha (fx.hpfOn.load() ? 1.0f : 0.45f);
                hpfCutoffSlider.setTitle ("High-pass filter cutoff");
                hpfCutoffSlider.setTooltip ("High-pass filter cutoff. Double-click for 80 Hz.");
                hpfCutoffSlider.setWantsKeyboardFocus (true);
                makeClickable (hpfCutoffSlider);
                hpfCutoffSlider.onValueChange = [this]
                {
                    fx.hpfHz.store ((float) hpfCutoffSlider.getValue());
                    repaintVisual();
                };
                addAndMakeVisible (hpfCutoffSlider);

                makeLamp (lpfToggle, "key");
                lpfToggle.setClickingTogglesState (true);
                lpfToggle.setToggleState (fx.lpfOn.load(), juce::dontSendNotification);
                lpfToggle.setTitle ("Low-pass filter");
                lpfToggle.setTooltip ("Low-pass filter: cut hiss above the cutoff.");
                lpfToggle.onClick = [this]
                {
                    const bool enabled = lpfToggle.getToggleState();
                    fx.lpfOn.store (enabled);
                    lpfCutoffSlider.setEnabled (enabled);
                    lpfCutoffSlider.setAlpha (enabled ? 1.0f : 0.45f);
                    repaintVisual();
                    if (onChange) onChange();
                };
                addAndMakeVisible (lpfToggle);

                lpfCutoffSlider.setRange (1000.0, 20000.0, 10.0);
                lpfCutoffSlider.setSkewFactorFromMidPoint (8000.0);
                lpfCutoffSlider.setDoubleClickReturnValue (true, 18000.0);
                lpfCutoffSlider.textFromValueFunction = [] (double v) { return juce::String (v / 1000.0, 1) + " kHz"; };
                lpfCutoffSlider.valueFromTextFunction = [] (const juce::String& s)
                {
                    const double v = s.getDoubleValue();
                    return (s.containsIgnoreCase ("k") || (v > 0.0 && v < 100.0)) ? v * 1000.0 : v;
                };
                lpfCutoffSlider.setValue (fx.lpfHz.load(), juce::dontSendNotification);
                lpfCutoffSlider.setEnabled (fx.lpfOn.load());
                lpfCutoffSlider.setAlpha (fx.lpfOn.load() ? 1.0f : 0.45f);
                lpfCutoffSlider.setTitle ("Low-pass filter cutoff");
                lpfCutoffSlider.setTooltip ("Low-pass filter cutoff. Double-click for 18 kHz.");
                lpfCutoffSlider.setWantsKeyboardFocus (true);
                makeClickable (lpfCutoffSlider);
                lpfCutoffSlider.onValueChange = [this]
                {
                    fx.lpfHz.store ((float) lpfCutoffSlider.getValue());
                    repaintVisual();
                };
                addAndMakeVisible (lpfCutoffSlider);

                height = 532;
            }
            break;

        case Processor::Comp:
            width = 460;
            setVisual (std::make_unique<CompVisual> (fx, grFn, onVisualEdit), 156);
            addKnob ({ "Threshold", -60, 0, 0.5, " dB", fx.compThresholdDb });
            addKnob ({ "Ratio", 1, 20, 0.1, ":1", fx.compRatio, 4.0 });
            addKnob ({ "Knee", 0, 18, 0.5, " dB", fx.compKneeDb, 6.0 });
            addKnob ({ "Attack", 0.1, 100, 0.1, " ms", fx.compAttackMs, 5.0 });
            addKnob ({ "Release", 10, 1000, 1, " ms", fx.compReleaseMs, 120.0 });
            setMeter (&fx.compGain, "Reduction");
            setHelp (onBus ? "Knee: 0-18 dB. Attack: 0.1-100 ms. Release: 10-1000 ms. Attack sets response speed; Release sets recovery. Automatic make-up stays on; the safety limiter catches peaks after it."
                           : "Knee: 0-18 dB. Attack: 0.1-100 ms. Release: 10-1000 ms. Knee shapes the transition; Attack sets response speed; Release sets recovery. Automatic make-up stays on.");
            height = 410;
            break;

        case Processor::DeEss:
            setVisual (std::make_unique<DeEssVisual> (engine, fx, grFn, onVisualEdit), 156);
            addKnob ({ "Threshold", -60, 0, 0.5, " dB", fx.deessThresholdDb });
            addKnob ({ "Max cut", 0, 20, 0.5, " dB", fx.deessMaxDb });
            addKnob ({ "Detect Hz", 2500, 12000, 50, " Hz", fx.deessFreqHz, 6500.0 });
            setMeter (&fx.deessGain, "Reduction");
            setHelp ("Moves the sibilance detector from 2.5 to 12 kHz; the high-shelf cut starts just below the selected frequency. Threshold sets when it reacts; Max cut caps the reduction.");
            height = 410;
            break;

        case Processor::Duck:
            setVisual (std::make_unique<DuckVisual> (engine, fx, grFn, onVisualEdit), 156);
            addKnob ({ "Depth", -40, 0, 0.5, " dB", fx.duckDepthDb });
            addKnob ({ "Threshold", -80, 0, 0.5, " dB", fx.duckThresholdDb });
            setMeter (&fx.duckGain, "Ducking");
            setHelp ("Ducks this strip while the selected sidechain strip rises above Threshold.");

            duckLabel.setText ("Duck under", juce::dontSendNotification);
            duckLabel.setFont (Theme::ui (13.0f));
            addAndMakeVisible (duckLabel);

            duckSource.addItem ("Nothing", 1);
            for (int s = 0; s < kNumStrips; ++s)
            {
                auto& other = engine.getStrip (s);
                if (other.active.load() && s != stripIndex)
                    duckSource.addItem (engine.getStripName (s), s + 2);
            }
            duckSource.setSelectedId (fx.duckSource.load() + 2, juce::dontSendNotification);
            if (duckSource.getSelectedId() == 0)
                duckSource.setSelectedId (1, juce::dontSendNotification);
            duckSource.setTitle ("Duck under which strip");
            duckSource.onChange = [this]
            {
                fx.duckSource.store (duckSource.getSelectedId() - 2);
                repaintVisual();
                if (onChange) onChange();
            };
            makeClickable (duckSource);
            addAndMakeVisible (duckSource);
            height = 450;
            break;

        case Processor::Reverb:
            width = 450;
            setVisual (std::make_unique<ReverbVisual> (fx, onVisualEdit), 152);
            addKnob ({ "Mix", 0, 100, 1, " %", fx.reverbMix, 0.0, 100.0 });
            addKnob ({ "Room", 0, 100, 1, " %", fx.reverbRoom, 0.0, 100.0 });
            addKnob ({ "Damping", 0, 100, 1, " %", fx.reverbDamp, 0.0, 100.0 });
            addKnob ({ "Pre-delay", 0, 100, 1, " ms", fx.reverbPreDelayMs, 20.0 });
            addKnob ({ "Width", 0, 100, 1, " %", fx.reverbWidth, 0.0, 100.0 });
            setMeter (nullptr, {});
            setHelp ("Stereo room reverb after inserts. Pre-delay separates speech clarity from the tail; Damping rolls off high frequencies.");
            height = 400;
            break;

        case Processor::Limiter:
            width = 410;
            setVisual (std::make_unique<LimiterVisual> (fx, grFn, onVisualEdit), 156);
            addKnob ({ "Drive", 0, 24, 0.5, " dB", fx.limiterDriveDb });
            addKnob ({ "Ceiling", -24, -0.1, 0.1, " dB", fx.limiterCeilingDb });
            addKnob ({ "Release", 10, 500, 1, " ms", fx.limiterReleaseMs, 100.0 });
            setMeter (&fx.limiterGain, "Reduction");
            setHelp ("4x-oversampled true-peak lookahead limiter (~0.15 ms latency). Drive boosts into Ceiling so peaks stay clean without clipping.");
            height = 410;
            break;
    }

    setSize (width, height);
}

ProcessorPanel::~ProcessorPanel()
{
    deepFilterDownloadGeneration.fetch_add (1, std::memory_order_acq_rel);
    deepFilterDownloadActive = false;
    deepFilterDownloadTask.reset();
    deepFilterDownloadFile.deleteFile();

    if (ownsDeepFilterDownloadSlot)
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
}

void ProcessorPanel::progress (juce::URL::DownloadTask*, juce::int64 bytesDownloaded, juce::int64 totalLength)
{
    deepFilterDownloadBytes.store (bytesDownloaded, std::memory_order_relaxed);
    deepFilterDownloadTotal.store (totalLength, std::memory_order_relaxed);
}

void ProcessorPanel::finished (juce::URL::DownloadTask* task, bool success)
{
    const auto statusCode = task != nullptr ? task->statusCode() : -1;
    const auto file = task != nullptr ? task->getTargetLocation() : juce::File();
    const auto generation = deepFilterDownloadGeneration.load (std::memory_order_acquire);
    juce::Component::SafePointer<ProcessorPanel> safe (this);

    juce::MessageManager::callAsync ([safe, generation, success, statusCode, file]
    {
        if (safe != nullptr)
            safe->finishDeepFilterModelDownload (generation, success, statusCode, file);
    });
}

void ProcessorPanel::startDeepFilterModelDownload()
{
    bool expected = false;
    if (! deepFilterModelDownloadClaimed.compare_exchange_strong (expected, true, std::memory_order_acq_rel))
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon,
            "Model download already running", "Another Noise removal panel is downloading the model.");
        return;
    }

    ownsDeepFilterDownloadSlot = true;
    const auto folder = deepFilterModelInstallPath().getParentDirectory();
    if (! folder.createDirectory())
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            "Model download failed", "OpenMix couldn't create its Models folder.");
        return;
    }

    deepFilterDownloadFile = folder.getChildFile ("DeepFilterNet3_onnx.tar.gz.download");
    if (! deepFilterDownloadFile.deleteFile() && deepFilterDownloadFile.existsAsFile())
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            "Model download failed", "OpenMix couldn't clear an incomplete previous download.");
        return;
    }

    const auto generation = deepFilterDownloadGeneration.fetch_add (1, std::memory_order_acq_rel) + 1;
    juce::ignoreUnused (generation);
    deepFilterDownloadBytes.store (0, std::memory_order_relaxed);
    deepFilterDownloadTotal.store (deepFilterModelSize, std::memory_order_relaxed);
    deepFilterModelProgressValue = 0.0;
    deepFilterLastProgressPercent = -1;
    deepFilterDownloadActive = true;
    deepFilterModelProgressBar.setVisible (true);
    getDeepFilterModelButton.setButtonText ("Cancel");
    getDeepFilterModelButton.setTooltip ("Cancel the model download. The installed model will be kept.");
    getDeepFilterModelButton.setTitle ("Cancel DeepFilterNet 3 model download");
    setHelp ("Downloading the pinned DeepFilterNet 3 model. Cancel keeps the currently installed model.");

    const auto options = juce::URL::DownloadTaskOptions().withListener (this);
    deepFilterDownloadTask = juce::URL (deepFilterModelUrl).downloadToFile (deepFilterDownloadFile, options);
    if (deepFilterDownloadTask == nullptr)
    {
        deepFilterDownloadActive = false;
        deepFilterDownloadFile.deleteFile();
        deepFilterModelProgressBar.setVisible (false);
        getDeepFilterModelButton.setButtonText ("Download");
        getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 model.");
        getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 model");
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
            "Model download failed", "OpenMix couldn't start the download. Check your network connection and retry.");
    }
}

void ProcessorPanel::cancelDeepFilterModelDownload()
{
    if (! deepFilterDownloadActive)
        return;

    deepFilterDownloadGeneration.fetch_add (1, std::memory_order_acq_rel);
    deepFilterDownloadActive = false;
    deepFilterDownloadTask.reset();
    deepFilterDownloadFile.deleteFile();
    deepFilterModelProgressValue = 0.0;
    deepFilterModelProgressBar.setVisible (false);
    getDeepFilterModelButton.setButtonText ("Download");
    getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 model.");
    getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 model");
    setHelp ("Model download cancelled. The previous model, if installed, is unchanged.");

    if (ownsDeepFilterDownloadSlot)
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
    }
}

void ProcessorPanel::finishDeepFilterModelDownload (std::uint64_t generation, bool success,
                                                    int statusCode, const juce::File& file)
{
    if (generation != deepFilterDownloadGeneration.load (std::memory_order_acquire))
        return;

    deepFilterDownloadTask.reset();
    deepFilterDownloadActive = false;
    deepFilterModelProgressValue = success && statusCode == 200 ? 1.0 : 0.0;
    deepFilterModelProgressBar.setVisible (false);
    getDeepFilterModelButton.setButtonText ("Download");
    getDeepFilterModelButton.setTooltip ("Download and install the pinned official DeepFilterNet 3 model.");
    getDeepFilterModelButton.setTitle ("Download DeepFilterNet 3 model");

    const auto result = success && statusCode == 200 && file.getSize() == deepFilterModelSize
                      ? installDeepFilterModelArchive (file)
                      : ModelInstallResult::invalidArchive;
    file.deleteFile();

    if (ownsDeepFilterDownloadSlot)
    {
        deepFilterModelDownloadClaimed.store (false, std::memory_order_release);
        ownsDeepFilterDownloadSlot = false;
    }

    if (result == ModelInstallResult::installed)
    {
        omx::Denoiser::refreshDeepFilterNetAvailability();
        denoiseModel.setSelectedId ((int) omx::Denoiser::Model::DeepFilterNet + 1, juce::sendNotification);
        setHelp ("DeepFilterNet 3 is installed and selected. Turn Noise removal on to use it.");
        repaintVisual();
        return;
    }

    const auto message = result == ModelInstallResult::invalidArchive
        ? (statusCode == 200 && success
            ? "The downloaded file didn't match the pinned model checksum. Your previous model is unchanged."
            : "The upstream download failed (HTTP " + juce::String (statusCode) + "). Retry when the network is available.")
        : "OpenMix couldn't install the model. Your previous model is unchanged.";
    setHelp (message);
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
        "Model download failed", message);
}

void ProcessorPanel::selectEqBand (int band)
{
    eqBand = juce::jlimit (0, omx::kEqBands - 1, band);
    for (int b = 0; b < omx::kEqBands; ++b)
        eqBandKeys[(size_t) b].setToggleState (b == eqBand, juce::dontSendNotification);

    eqFreqKnob.setRange (omx::eqMinHz (eqBand), omx::eqMaxHz (eqBand), 1.0);
    eqFreqKnob.setSkewFactorFromMidPoint (std::sqrt ((double) omx::eqMinHz (eqBand) * omx::eqMaxHz (eqBand)));
    eqFreqKnob.setDoubleClickReturnValue (true, omx::kEqDefaultHz[(size_t) eqBand]);
    eqFreqKnob.homeValue = omx::kEqDefaultHz[(size_t) eqBand];
    eqFreqKnob.keyStep = 10.0; eqFreqKnob.pageStep = 100.0;

    // Shelves have a fixed slope: no width control.
    const bool bell = omx::eqBandType (eqBand) == omx::EqBandType::bell;
    eqQKnob.setEnabled (bell);
    eqQKnob.setAlpha (bell ? 1.0f : 0.45f);

    const auto name = eqBandKeys[(size_t) eqBand].getTitle();
    eqGainKnob.setTitle (name + " gain");
    eqFreqKnob.setTitle (name + " frequency");
    eqQKnob.setTitle (name + " width (Q)");

    syncEqKnobs();
    if (auto* v = dynamic_cast<EqVisual*> (getVisual()))
        v->setSelected (eqBand);
}

void ProcessorPanel::syncEqKnobs()
{
    const auto b = (size_t) eqBand;
    eqGainKnob.setValue (fx.eqDb[b].load(), juce::dontSendNotification);
    eqFreqKnob.setValue (fx.eqHz[b].load(), juce::dontSendNotification);
    eqQKnob.setValue (fx.eqQ[b].load(), juce::dontSendNotification);
    for (auto* k : { &eqGainKnob, &eqFreqKnob, &eqQKnob })
        k->updateText();
}

void ProcessorPanel::syncFromVisual()
{
    syncKnobsFromTargets();
    if (kind == Processor::Eq)
        syncEqKnobs();
    if (kind == Processor::Eq && stripIndex >= 0)
    {
        hpfCutoffSlider.setValue (fx.hpfHz.load(), juce::dontSendNotification);
        hpfCutoffSlider.updateText();
        lpfCutoffSlider.setValue (fx.lpfHz.load(), juce::dontSendNotification);
        lpfCutoffSlider.updateText();
    }
    if (onChange)
        onChange();
}

void ProcessorPanel::layoutExtra (juce::Rectangle<int>& r)
{
    if (kind == Processor::Denoise)
    {
        auto row = r.removeFromTop (30);
        row.removeFromLeft (46);
        denoiseModel.setBounds (row.removeFromLeft (128));
        row.removeFromLeft (4);
        getDeepFilterModelButton.setBounds (row.removeFromLeft (78));
        row.removeFromLeft (4);
        installDeepFilterModelButton.setBounds (row.removeFromLeft (78));
        r.removeFromTop (Theme::s3);
        auto progressRow = r.removeFromTop (16);
        progressRow.removeFromLeft (46);
        deepFilterModelProgressBar.setBounds (progressRow);
        return;
    }

    if (kind == Processor::Duck)
    {
        auto row = r.removeFromTop (30);
        duckLabel.setBounds (row.removeFromLeft (90));
        duckSource.setBounds (row);
        r.removeFromTop (Theme::s3);
        return;
    }

    if (kind == Processor::Eq)
    {
        // Band keys, then the selected band's Gain / Freq / Q.
        auto keys = r.removeFromTop (24);
        const int kw = (keys.getWidth() - (omx::kEqBands - 1) * 4) / omx::kEqBands;
        for (auto& key : eqBandKeys)
        {
            key.setBounds (keys.removeFromLeft (kw));
            keys.removeFromLeft (4);
        }
        r.removeFromTop (Theme::s2);
        auto labels = r.removeFromTop (16);
        auto knobsRow = r.removeFromTop (76);
        const int w = knobsRow.getWidth() / 3;
        juce::Label* ls[] { &eqGainLabel, &eqFreqLabel, &eqQLabel };
        DbSlider* ks[] { &eqGainKnob, &eqFreqKnob, &eqQKnob };
        for (int i = 0; i < 3; ++i)
        {
            ls[i]->setBounds (labels.removeFromLeft (w));
            ks[i]->setBounds (knobsRow.removeFromLeft (w).reduced (4, 0));
        }
        r.removeFromTop (Theme::s2);
    }

    if (kind == Processor::Eq && stripIndex >= 0)
    {
        auto row = r.removeFromTop (28);
        hpfToggle.setBounds (row.removeFromLeft (56));
        row.removeFromLeft (6);
        hpfCutoffSlider.setBounds (row);
        r.removeFromTop (4);
        auto row2 = r.removeFromTop (28);
        lpfToggle.setBounds (row2.removeFromLeft (56));
        row2.removeFromLeft (6);
        lpfCutoffSlider.setBounds (row2);
        r.removeFromTop (Theme::s2);
    }
}

void ProcessorPanel::tick()
{
    if (kind == Processor::Denoise && deepFilterDownloadActive)
    {
        const auto bytes = deepFilterDownloadBytes.load (std::memory_order_relaxed);
        const auto total = deepFilterDownloadTotal.load (std::memory_order_relaxed);
        deepFilterModelProgressValue = total > 0
            ? juce::jlimit (0.0, 1.0, (double) bytes / (double) total) : 0.0;
        deepFilterModelProgressBar.repaint();

        const int percent = juce::roundToInt (deepFilterModelProgressValue * 100.0);
        if (percent != deepFilterLastProgressPercent)
        {
            deepFilterLastProgressPercent = percent;
            setHelp ("Downloading DeepFilterNet 3 model: " + juce::String (percent) + "%. Cancel keeps the currently installed model.");
        }
    }
    else if (kind == Processor::Denoise && fx.denoiseOn.load() && ! fx.denoiseUnavailable.load())
    {
        const auto voice = juce::roundToInt (fx.voiceProbability.load() * 100.0f);
        setHelp ("Removes steady background noise from voice. Adds "
                 + juce::String (fx.denoiseLatencyMs.load()) + " ms latency. Voice detected: "
                 + juce::String (voice) + "%.");
    }

    // Repaint dynamic meters/histories inside visuals smoothly at 30 Hz.
    if (auto* dv = dynamic_cast<DenoiseVisual*> (getVisual()))
        dv->pushSample();
    else if (kind != Processor::Eq)
        repaintVisual();
}

//==============================================================================
// SlotMixPanel

SlotMixPanel::SlotMixPanel (const juce::String& pluginName, std::atomic<float>& mix)
    : PanelBase (pluginName + ": wet/dry", nullptr)
{
    addKnob ({ "Mix", 0, 100, 1, " %", mix, 0.0, 100.0 });
    setHelp ("100% is the plugin only. Lower values blend in the dry signal, delayed to match the "
             "plugin's latency (parallel compression, subtle reverb).");
    setSize (300, 210);
}

//==============================================================================
// SendPanel

SendPanel::SendPanel (MixerEngine& e, int stripIndex, int busIndex)
    : PanelBase ("Send to " + e.getBusName (busIndex), &e.getStrip (stripIndex).busOn[busIndex]),
      strip (e.getStrip (stripIndex)), bus (busIndex)
{
    addKnob ({ "Level", -60, 12, 0.1, " dB", strip.sendDb[busIndex], -12.0 });

    makeLamp (preButton, "accent");
    preButton.setToggleState (strip.sendPre[busIndex].load(), juce::dontSendNotification);
    preButton.setTitle ("Pre-fader send");
    preButton.onClick = [this]
    {
        strip.sendPre[bus].store (preButton.getToggleState());
        if (onChange) onChange();
    };
    addAndMakeVisible (preButton);

    setHelp ("Pre-fader: this send ignores the strip's fader, so you can give this bus "
             "(for example Discord) its own mix.");
    setSize (300, 230);
}

void SendPanel::layoutExtra (juce::Rectangle<int>& r)
{
    preButton.setBounds (r.removeFromTop (30).withWidth (120));
    r.removeFromTop (Theme::s3);
}

//==============================================================================
// PhoneRemotePanel

struct PhoneRemotePanel::QrCanvas : public juce::Component
{
    omx::QrMatrix qr;

    void paint (juce::Graphics& g) override
    {
        auto box = getLocalBounds().toFloat();
        g.setColour (juce::Colours::white);
        g.fillRoundedRectangle (box, 6.0f);
        g.setColour (Theme::p().line);
        g.drawRoundedRectangle (box.reduced (0.5f), 6.0f, 1.0f);

        if (qr.size <= 0)
            return;

        constexpr int quiet = 3;
        const int total = qr.size + quiet * 2;
        const float cell = juce::jmin (box.getWidth(), box.getHeight()) / (float) total;
        const float ox = box.getCentreX() - 0.5f * cell * (float) total;
        const float oy = box.getCentreY() - 0.5f * cell * (float) total;

        g.setColour (juce::Colours::black);
        for (int y = 0; y < qr.size; ++y)
            for (int x = 0; x < qr.size; ++x)
                if (qr.isDark (x, y))
                    g.fillRect (ox + (float) (x + quiet) * cell, oy + (float) (y + quiet) * cell,
                                std::ceil (cell), std::ceil (cell));
    }
};

PhoneRemotePanel::PhoneRemotePanel (const juce::StringArray& urlsIn, bool running, int port, std::function<void()> onOpenSettings)
    : urls (urlsIn), serverRunning (running), serverPort (port), openSettings (std::move (onOpenSettings))
{
    qrCanvas = std::make_unique<QrCanvas>();
    addAndMakeVisible (*qrCanvas);

    for (int i = 0; i < urls.size(); ++i)
        urlBox.addItem (urls[i], i + 1);
    if (urls.size() > 0)
        urlBox.setSelectedId (1, juce::dontSendNotification);
    urlBox.onChange = [this]
    {
        urlReadout.setText (selectedUrl(), false);
        rebuildQr();
    };
    addChildComponent (urlBox);
    urlBox.setVisible (urls.size() > 1);

    urlReadout.setReadOnly (true);
    urlReadout.setFont (Theme::mono (12.0f));
    urlReadout.setText (selectedUrl(), false);
    addAndMakeVisible (urlReadout);

    makeClickable (copyButton);
    copyButton.onClick = [this]
    {
        const auto u = selectedUrl();
        if (u.isNotEmpty())
        {
            juce::SystemClipboard::copyTextToClipboard (u);
            copyButton.setButtonText ("Copied!");
            juce::Component::SafePointer<PhoneRemotePanel> safe (this);
            juce::Timer::callAfterDelay (1400, [safe]
            {
                if (safe != nullptr)
                    safe->copyButton.setButtonText ("Copy link");
            });
        }
    };
    addAndMakeVisible (copyButton);

    makeClickable (openButton);
    openButton.onClick = [this]
    {
        const auto u = selectedUrl();
        if (u.isNotEmpty())
            juce::URL (u).launchInDefaultBrowser();
    };
    addAndMakeVisible (openButton);

    makeClickable (settingsButton);
    settingsButton.onClick = [this]
    {
        if (openSettings)
            openSettings();
    };
    addChildComponent (settingsButton);
    settingsButton.setVisible (openSettings != nullptr);

    hintLabel.setFont (Theme::ui (11.5f));
    hintLabel.setColour (juce::Label::textColourId, serverRunning ? Theme::p().textDim : Theme::p().mute);
    hintLabel.setText (serverRunning
        ? "Scan with your phone camera (same Wi-Fi / LAN) or open the link below."
        : ("Server is not listening on TCP port " + juce::String (serverPort) + ". Enable Phone remote in Settings."),
        juce::dontSendNotification);
    addAndMakeVisible (hintLabel);

    rebuildQr();
    setSize (310, 316 + (urls.size() > 1 ? 30 : 0) + (openSettings != nullptr ? 30 : 0));
}

juce::String PhoneRemotePanel::selectedUrl() const
{
    if (urls.isEmpty())
        return "http://localhost:" + juce::String (serverPort) + "/";
    const int idx = juce::jlimit (0, urls.size() - 1, urlBox.getSelectedId() - 1);
    return urls[idx];
}

void PhoneRemotePanel::rebuildQr()
{
    qrCanvas->qr = omx::encodeQr (selectedUrl().toStdString());
    qrCanvas->repaint();
}

void PhoneRemotePanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    g.fillAll (t.panel);
    g.setFont (Theme::ui (14.0f, true));
    g.setColour (t.text);
    g.drawText ("Phone & browser remote", getLocalBounds().reduced (12, 10).removeFromTop (20), juce::Justification::centredLeft);
}

void PhoneRemotePanel::resized()
{
    auto r = getLocalBounds().reduced (12);
    r.removeFromTop (24);
    hintLabel.setBounds (r.removeFromTop (32));
    r.removeFromTop (6);

    qrCanvas->setBounds (r.removeFromTop (168).withSizeKeepingCentre (168, 168));
    r.removeFromTop (8);

    if (urlBox.isVisible())
    {
        urlBox.setBounds (r.removeFromTop (24));
        r.removeFromTop (6);
    }

    urlReadout.setBounds (r.removeFromTop (24));
    r.removeFromTop (8);

    auto row = r.removeFromTop (26);
    const int bw = (row.getWidth() - 8) / 2;
    copyButton.setBounds (row.removeFromLeft (bw));
    row.removeFromLeft (8);
    openButton.setBounds (row);

    if (settingsButton.isVisible())
    {
        r.removeFromTop (6);
        settingsButton.setBounds (r.removeFromTop (24));
    }
}
