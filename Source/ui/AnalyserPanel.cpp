#include "ui/AnalyserPanel.h"
#include "ui/Widgets.h"
#include "ui/Theme.h"

static juce::String lufsText (double v)
{
    return std::isfinite (v) ? juce::String (v, 1) + " LUFS" : juce::String ("no signal");
}

//==============================================================================
// MiniSpectrum

MiniSpectrum::MiniSpectrum (std::shared_ptr<BusAnalysis> a) : analysis (std::move (a))
{
    bands.fill (-100.0f);
    setWantsKeyboardFocus (true);
    makeClickable (*this);
    setTooltip ("Live spectrum of this bus. Click (or Enter) for the full analyser and loudness.");
}

void MiniSpectrum::update()
{
    const auto& h = analysis->history;
    const int n = (int) h.size();
    const int mask = n - 1;
    float maxAbs = 0.0f;
    for (int i = 0; i < fftSize; ++i)
    {
        const float s = h[(size_t) ((analysis->historyPos - fftSize + i) & mask)];
        fftData[(size_t) i] = s;
        maxAbs = juce::jmax (maxAbs, std::abs (s));
    }

    if (maxAbs < 1.0e-6f)
    {
        if (wasSilent)
            return;
        bool anyAboveFloor = false;
        for (int b = 0; b < numBands; ++b)
        {
            bands[(size_t) b] = juce::jmax (-100.0f, bands[(size_t) b] - 3.0f);
            if (bands[(size_t) b] > -72.0f)
                anyAboveFloor = true;
        }
        wasSilent = ! anyAboveFloor;
        repaint();
        return;
    }
    wasSilent = false;

    std::fill (fftData.begin() + fftSize, fftData.end(), 0.0f);
    window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
    fft.performFrequencyOnlyForwardTransform (fftData.data());

    const double sr = analysis->sampleRate > 0.0 ? analysis->sampleRate : 48000.0;
    if (sr != cachedSr)
    {
        cachedSr = sr;
        for (int b = 0; b < numBands; ++b)
        {
            const double lo = 30.0 * std::pow (600.0, (double) b / numBands);
            const double hi = 30.0 * std::pow (600.0, (double) (b + 1) / numBands);
            binLo[(size_t) b] = juce::jlimit (1, fftSize / 2 - 1, (int) (lo * fftSize / sr));
            binHi[(size_t) b] = juce::jlimit (binLo[(size_t) b], fftSize / 2 - 1, (int) (hi * fftSize / sr));
        }
    }

    for (int b = 0; b < numBands; ++b)
    {
        float peak = 0.0f;
        for (int i = binLo[(size_t) b]; i <= binHi[(size_t) b]; ++i)
            peak = juce::jmax (peak, fftData[(size_t) i]);
        const float db = juce::Decibels::gainToDecibels (peak * 4.0f / (float) fftSize, -100.0f);
        bands[(size_t) b] = juce::jmax (db, bands[(size_t) b] - 3.0f);
    }
    repaint();
}

void MiniSpectrum::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    auto outer = getLocalBounds().toFloat();
    g.setColour (t.meterWell);
    g.fillRoundedRectangle (outer, Theme::controlRadius);
    g.setColour (isMouseOver() ? t.line.interpolatedWith (t.controlEdge, 0.65f) : t.line);
    g.drawRoundedRectangle (outer.reduced (0.5f), Theme::controlRadius, 1.0f);

    auto r = outer.reduced (5.0f, 5.0f);
    if (r.getWidth() < 16.0f || r.getHeight() < 16.0f)
        return;

    // Subtle dB horizontal guides (-12, -24, -36, -48, -60 dB) + octave vertical guides (100, 1k, 10k Hz)
    g.setColour (t.line.withAlpha (0.38f));
    for (int gy = 1; gy < 6; ++gy)
    {
        const float y = r.getY() + r.getHeight() * (float) gy / 6.0f;
        g.fillRect (r.getX(), std::round (y), r.getWidth(), 1.0f);
    }
    for (double hz : { 100.0, 1000.0, 10000.0 })
    {
        const float frac = (float) (std::log (hz / 30.0) / std::log (600.0));
        const float gx = r.getX() + frac * r.getWidth();
        g.setColour (t.line.withAlpha (0.28f));
        g.fillRect (std::round (gx), r.getY(), 1.0f, r.getHeight());
    }

    // 32 log-spaced spectrum bars (-72 .. 0 dB) with unlit track, vertical level gradient, and crisp peak cap
    const float bw = r.getWidth() / (float) numBands;
    const float barW = juce::jmax (1.2f, bw - 1.2f);
    for (int b = 0; b < numBands; ++b)
    {
        const float db = bands[(size_t) b];
        const float prop = juce::jlimit (0.0f, 1.0f, (db + 72.0f) / 72.0f);
        const float h = prop * r.getHeight();
        const float bx = r.getX() + (float) b * bw + (bw - barW) * 0.5f;

        g.setColour (t.meterLow.withAlpha (0.09f));
        g.fillRect (bx, r.getY(), barW, r.getHeight());

        if (h > 0.8f)
        {
            const auto topCol = db > -6.0f ? t.meterMid : t.meterLow;
            g.setGradientFill (juce::ColourGradient::vertical (topCol, r.getBottom() - h,
                                                               t.meterLow.withAlpha (0.72f), r.getBottom()));
            g.fillRect (bx, r.getBottom() - h, barW, h);

            g.setColour (topCol.brighter (0.25f));
            g.fillRect (bx, r.getBottom() - h, barW, juce::jmin (1.8f, h));
        }
    }

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, getLocalBounds().toFloat());
}

bool MiniSpectrum::keyPressed (const juce::KeyPress& k)
{
    if ((k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey) && onClick)
    {
        onClick();
        return true;
    }
    return false;
}

//==============================================================================
// AnalyserPanel

AnalyserPanel::AnalyserPanel (const juce::String& busName, std::shared_ptr<BusAnalysis> a)
    : title (busName + ": analyser and loudness"), analysis (std::move (a))
{
    analysis->activeAnalysers.fetch_add (1, std::memory_order_relaxed);
    setTitle (title);
    levels.fill (-100.0f);

    resetButton.setTooltip ("Start measuring integrated loudness and the highest true peak from now.");
    resetButton.onClick = [this] { analysis->loudness.reset(); analysis->truePeak.reset(); repaint(); };
    makeClickable (resetButton);
    addAndMakeVisible (resetButton);

    setSize (580, 330);
    startTimerHz (30);
}

AnalyserPanel::~AnalyserPanel()
{
    analysis->activeAnalysers.fetch_sub (1, std::memory_order_relaxed);
}

void AnalyserPanel::timerCallback()
{
    // Copy the newest fftSize samples (oldest first), window them, transform.
    const auto& h = analysis->history;
    const int n = (int) h.size();
    for (int i = 0; i < fftSize; ++i)
        fftData[(size_t) i] = h[(size_t) ((analysis->historyPos - fftSize + i + n * 2) % n)];
    std::fill (fftData.begin() + fftSize, fftData.end(), 0.0f);
    window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
    fft.performFrequencyOnlyForwardTransform (fftData.data());

    for (int i = 0; i < fftSize / 2; ++i)
    {
        // Hann window loses 6 dB; scale so a full-scale sine reads about 0 dB.
        const float db = juce::Decibels::gainToDecibels (fftData[(size_t) i] * 4.0f / (float) fftSize, -100.0f);
        levels[(size_t) i] = juce::jmax (db, levels[(size_t) i] - 1.5f);   // peak with gentle fall
    }
    repaint();
}

void AnalyserPanel::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();

    g.setColour (t.text);
    g.setFont (Theme::ui (15.0f, true));
    g.drawText (title, titleArea, juce::Justification::centredLeft);

    // Plot: log frequency 20 Hz .. 20 kHz, -90 .. 0 dB
    const auto plot = plotArea.toFloat();
    g.setColour (t.meterWell);
    g.fillRoundedRectangle (plot, Theme::controlRadius);

    const double sr = analysis->sampleRate > 0.0 ? analysis->sampleRate : 48000.0;
    auto xForHz = [&] (double hz) { return plot.getX() + plot.getWidth() * (float) (std::log10 (hz / 20.0) / 3.0); };
    auto yForDb = [&] (float db)  { return plot.getY() + plot.getHeight() * juce::jlimit (0.0f, 1.0f, -db / 90.0f); };

    g.setFont (Theme::mono (10.5f));
    for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
    {
        const float x = xForHz (hz);
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawVerticalLine ((int) x, plot.getY(), plot.getBottom());
        g.setColour (t.textFaint);
        g.drawText (hz >= 1000.0 ? juce::String ((int) (hz / 1000)) + "k" : juce::String ((int) hz),
                    juce::Rectangle<float> (x - 20, plot.getBottom() + 2, 40, 14), juce::Justification::centred);
    }
    for (float db : { -20.0f, -40.0f, -60.0f, -80.0f })
    {
        g.setColour (juce::Colours::white.withAlpha (0.08f));
        g.drawHorizontalLine ((int) yForDb (db), plot.getX(), plot.getRight());
    }

    juce::Path spectrum;
    bool started = false;
    for (int i = 1; i < fftSize / 2; ++i)
    {
        const double hz = i * sr / fftSize;
        if (hz < 20.0 || hz > 20000.0)
            continue;
        const float x = xForHz (hz), y = yForDb (levels[(size_t) i]);
        if (! started) { spectrum.startNewSubPath (x, y); started = true; }
        else           spectrum.lineTo (x, y);
    }
    g.setColour (t.meterLow);
    g.strokePath (spectrum, juce::PathStrokeType (1.5f));

    // Loudness numbers
    auto r = numbersArea;
    const auto& l = analysis->loudness;
    const std::pair<const char*, double> values[] { { "Momentary", l.momentary() }, { "Short-term", l.shortTerm() }, { "Integrated", l.integrated() } };
    const int w = r.getWidth() / 5;
    for (const auto& [label, value] : values)
    {
        auto cell = r.removeFromLeft (w);
        Theme::drawLegend (g, label, cell.removeFromTop (16));
        g.setColour (t.text);
        g.setFont (Theme::mono (14.0f));
        g.drawText (lufsText (value), cell, juce::Justification::centredLeft);
    }

    // True peak since the reset (streaming asks for -1 dBTP or lower) and phase correlation.
    {
        auto cell = r.removeFromLeft (w);
        Theme::drawLegend (g, "True peak", cell.removeFromTop (16));
        const double tp = analysis->truePeak.peakDb();
        g.setColour (t.text);
        g.setFont (Theme::mono (14.0f));
        g.drawText (tp <= -99.0 ? juce::String ("--") : juce::String (tp, 1) + " dBTP", cell, juce::Justification::centredLeft);
    }
    {
        auto cell = r;
        Theme::drawLegend (g, "Correlation", cell.removeFromTop (16));
        const double c = analysis->correlation.value();
        g.setColour (t.text);
        g.setFont (Theme::mono (14.0f));
        g.drawText ((c >= 0.0 ? "+" : "") + juce::String (c, 2), cell, juce::Justification::centredLeft);
    }
}

void AnalyserPanel::resized()
{
    auto r = getLocalBounds().reduced (Theme::s3);
    auto top = r.removeFromTop (30);
    resetButton.setBounds (top.removeFromRight (140));
    titleArea = top;
    r.removeFromTop (Theme::s2);
    numbersArea = r.removeFromBottom (40);
    r.removeFromBottom (Theme::s3 + 14);
    plotArea = r;
}
