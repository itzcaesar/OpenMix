#include "ui/ProEqVisual.h"
#include "engine/MixerEngine.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace
{
    juce::Colour bandPaletteColour (int b) noexcept
    {
        static constexpr juce::uint32 cols[8] {
            0xfff0a23b, // golden amber
            0xff38bdf8, // electric cyan
            0xfffb7185, // coral rose
            0xff34d399, // emerald mint
            0xffa78bfa, // soft violet
            0xff60a5fa, // sky blue
            0xffa3e635, // chartreuse lime
            0xfff472b6  // magenta pink
        };
        return juce::Colour (cols[(size_t) (b & 7)]);
    }

    juce::String formatHzCompact (float hz)
    {
        if (hz >= 10000.0f) return juce::String (hz / 1000.0f, 1) + " k";
        if (hz >= 1000.0f)  return juce::String (hz / 1000.0f, 2) + " k";
        if (hz >= 100.0f)   return juce::String (juce::roundToInt (hz)) + " Hz";
        return juce::String (hz, 1) + " Hz";
    }

    juce::String formatHzAxis (float hz)
    {
        if (hz >= 1000.0f) return juce::String (juce::roundToInt (hz / 1000.0f)) + "k";
        return juce::String (juce::roundToInt (hz));
    }

    juce::String formatSigned (float db, int dec = 1)
    {
        if (std::abs (db) < 0.05f) return "0.0";
        return (db > 0.0f ? "+" : "") + juce::String (db, dec);
    }

    juce::String formatNoteName (float hz)
    {
        static constexpr const char* kNotes[12] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        const float clamped = std::max (16.0f, hz);
        const float midiFloat = 69.0f + 12.0f * std::log2 (clamped / 440.0f);
        const int midi = juce::roundToInt (midiFloat);
        const int cents = juce::roundToInt ((midiFloat - (float) midi) * 100.0f);
        const int noteIdx = ((midi % 12) + 12) % 12;
        const int octave = (midi / 12) - 1;
        juce::String out = juce::String (kNotes[noteIdx]) + juce::String (octave);
        if (cents != 0)
            out += " " + juce::String (cents > 0 ? "+" : "") + juce::String (cents) + "c";
        return out;
    }

    float evalBiquadGridDb (const Biquad& bq, double cw, double c2w) noexcept
    {
        const double b0 = bq.b0, b1 = bq.b1, b2 = bq.b2, a1 = bq.a1, a2 = bq.a2;
        const double num = b0 * b0 + b1 * b1 + b2 * b2 + 2.0 * (b0 * b1 + b1 * b2) * cw + 2.0 * b0 * b2 * c2w;
        const double den = 1.0 + a1 * a1 + a2 * a2 + 2.0 * (a1 + a1 * a2) * cw + 2.0 * a2 * c2w;
        return (float) (10.0 * std::log10 (std::max (1.0e-12, num / std::max (1.0e-12, den))));
    }

    void drawShapeGlyph (juce::Graphics& g, juce::Rectangle<float> r, omx::EqShape shape, juce::Colour col)
    {
        g.setColour (col);
        const float x0 = r.getX(), x1 = r.getRight();
        const float cy = r.getCentreY();
        const float top = r.getY() + 2.0f, bot = r.getBottom() - 2.0f;
        const float cx = r.getCentreX();

        juce::Path p;
        switch (shape)
        {
            case omx::EqShape::Bell:
                p.startNewSubPath (x0, cy + 2.5f);
                p.cubicTo (cx - 4.0f, cy + 2.5f, cx - 2.5f, top, cx, top);
                p.cubicTo (cx + 2.5f, top, cx + 4.0f, cy + 2.5f, x1, cy + 2.5f);
                break;
            case omx::EqShape::LowShelf:
                p.startNewSubPath (x0, top + 1.0f);
                p.cubicTo (cx - 2.0f, top + 1.0f, cx, bot - 1.5f, x1, bot - 1.5f);
                break;
            case omx::EqShape::HighShelf:
                p.startNewSubPath (x0, bot - 1.5f);
                p.cubicTo (cx, bot - 1.5f, cx + 2.0f, top + 1.0f, x1, top + 1.0f);
                break;
            case omx::EqShape::LowCut:
                p.startNewSubPath (x0 + 1.0f, bot);
                p.cubicTo (cx - 1.5f, bot - 1.0f, cx - 1.0f, top + 2.0f, x1, top + 2.0f);
                break;
            case omx::EqShape::HighCut:
                p.startNewSubPath (x0, top + 2.0f);
                p.cubicTo (cx + 1.0f, top + 2.0f, cx + 1.5f, bot - 1.0f, x1 - 1.0f, bot);
                break;
            case omx::EqShape::Notch:
                p.startNewSubPath (x0, top + 2.0f);
                p.lineTo (cx - 3.0f, top + 2.0f);
                p.lineTo (cx, bot);
                p.lineTo (cx + 3.0f, top + 2.0f);
                p.lineTo (x1, top + 2.0f);
                break;
            case omx::EqShape::BandPass:
                p.startNewSubPath (x0, bot);
                p.cubicTo (cx - 3.0f, bot, cx - 2.5f, top, cx, top);
                p.cubicTo (cx + 2.5f, top, cx + 3.0f, bot, x1, bot);
                break;
            case omx::EqShape::TiltShelf:
                p.startNewSubPath (x0, bot - 1.5f);
                p.cubicTo (cx - 1.0f, bot - 1.5f, cx + 1.0f, top + 1.5f, x1, top + 1.5f);
                break;
            case omx::EqShape::FlatTilt:
                p.startNewSubPath (x0, bot - 1.0f);
                p.lineTo (x1, top + 1.0f);
                break;
        }
        g.strokePath (p, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void drawPowerIcon (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col)
    {
        g.setColour (col);
        const float s = std::min (r.getWidth(), r.getHeight()) * 0.56f;
        const float cx = r.getCentreX(), cy = r.getCentreY();
        juce::Path arc;
        arc.addCentredArc (cx, cy + 0.5f, s * 0.5f, s * 0.5f, 0.0f, 0.65f, 2.0f * std::numbers::pi_v<float> - 0.65f, true);
        g.strokePath (arc, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.drawLine (cx, cy - s * 0.6f, cx, cy - 0.5f, 1.5f);
    }

    void drawHeadphoneIcon (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour col)
    {
        g.setColour (col);
        const float cx = r.getCentreX(), cy = r.getCentreY();
        juce::Path arc;
        arc.addCentredArc (cx, cy + 1.0f, 5.0f, 5.2f, 0.0f, -std::numbers::pi_v<float> * 0.52f, std::numbers::pi_v<float> * 0.52f, true);
        g.strokePath (arc, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.fillRoundedRectangle (cx - 6.0f, cy, 2.4f, 5.0f, 1.0f);
        g.fillRoundedRectangle (cx + 3.6f, cy, 2.4f, 5.0f, 1.0f);
    }

    bool isBlackPianoKey (int midi) noexcept
    {
        const int n = ((midi % 12) + 12) % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }
}

ProEqVisual::ProEqVisual (MixerEngine& e, ProcessingParams& p, bool hasFilters, std::function<void()> onEdit)
    : engine (e), fx (p), showFilters (hasFilters), notifyEdit (std::move (onEdit))
{
    postRtaDb.fill (kRtaFloorDb);
    preRtaDb.fill (kRtaFloorDb);
    peakHoldDb.fill (kRtaFloorDb);
    collRtaDb.fill (kRtaFloorDb);

    fx.eqRtaActive.fetch_add (1, std::memory_order_relaxed);
    setWantsKeyboardFocus (true);
    makeClickable (*this);
    setTooltip ("Double-click to add a band, drag it to move it, scroll to change its width. "
                "Ctrl+drag makes it dynamic, Alt+drag plays it alone, right-click for its shape and slope.");

    // Select first currently used band if one exists (keeps existing sessions immediately editable).
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        if (fx.eqUsed[(size_t) b].load())
        {
            selectedBand = b;
            break;
        }
    }
    snapA = captureSnapshot();
    snapB = snapA;

    startTimerHz (30);
}

ProEqVisual::~ProEqVisual()
{
    stopTimer();
    fx.eqSoloBand.store (-1);
    setCollisionTarget (-1);
    fx.eqRtaActive.fetch_sub (1, std::memory_order_relaxed);
}

void ProEqVisual::syncFromParams()
{
    if (selectedBand >= 0 && selectedBand < omx::kEqBands && ! fx.eqUsed[(size_t) selectedBand].load())
    {
        selectedBand = kNone;
        for (int b = 0; b < omx::kEqBands; ++b)
            if (fx.eqUsed[(size_t) b].load()) { selectedBand = b; break; }
    }
    else if (selectedBand == kNone)
    {
        for (int b = 0; b < omx::kEqBands; ++b)
            if (fx.eqUsed[(size_t) b].load()) { selectedBand = b; break; }
    }
    repaint();
}

void ProEqVisual::resized()
{
    auto r = getLocalBounds().toFloat();
    bottomBarRect = r.removeFromBottom (34.0f);
    r.removeFromBottom (4.0f);
    if (showPianoRoll)
    {
        pianoRect = r.removeFromBottom (18.0f);
        r.removeFromBottom (2.0f);
    }
    else
    {
        pianoRect = {};
    }

    auto frame = r;
    auto inner = frame.reduced (8.0f, 6.0f);
    inner.removeFromBottom (14.0f);   // freq labels
    inner.removeFromLeft (28.0f);     // left dB scale
    inner.removeFromRight (8.0f);
    plot = inner;
    rangePillRect = { frame.getX() + 2.0f, plot.getY(), 26.0f, 16.0f };

    // Floating band inspector HUD (anchored cleanly near bottom center of plot)
    const float hudW = std::min (plot.getWidth() - 16.0f, 650.0f);
    const float hudH = 34.0f;
    hudRect = { plot.getCentreX() - hudW * 0.5f, plot.getBottom() - hudH - 6.0f, hudW, hudH };

    {
        auto h = hudRect.reduced (7.0f, 4.0f);
        hzZones.bypass   = h.removeFromLeft (22.0f); h.removeFromLeft (4.0f);
        hzZones.badge    = h.removeFromLeft (22.0f); h.removeFromLeft (6.0f);
        hzZones.shape    = h.removeFromLeft (86.0f); h.removeFromLeft (4.0f);
        hzZones.slope    = h.removeFromLeft (56.0f); h.removeFromLeft (4.0f);
        hzZones.stereo   = h.removeFromLeft (36.0f); h.removeFromLeft (8.0f);

        hzZones.del      = h.removeFromRight (22.0f); h.removeFromRight (4.0f);
        hzZones.solo     = h.removeFromRight (24.0f); h.removeFromRight (8.0f);

        // Split middle readouts proportionally: Gain, Freq, Q, Dyn
        const float rem = std::max (120.0f, h.getWidth());
        const float gap = 4.0f;
        const float wUnit = (rem - gap * 3.0f) / 4.25f;
        hzZones.gain     = h.removeFromLeft (wUnit * 0.95f); h.removeFromLeft (gap);
        hzZones.freq     = h.removeFromLeft (wUnit * 1.15f); h.removeFromLeft (gap);
        hzZones.q        = h.removeFromLeft (wUnit * 0.85f); h.removeFromLeft (gap);
        auto dynAll      = h;
        hzZones.dynAuto  = dynAll.removeFromRight (18.0f);
        dynAll.removeFromRight (2.0f);
        hzZones.dynRange = dynAll;
    }

    // Bottom Utility Bar layout
    {
        auto b = bottomBarRect.reduced (4.0f, 4.0f);
        barZones.add = b.removeFromLeft (48.0f); b.removeFromLeft (6.0f);
        if (showFilters)
        {
            barZones.hpf = b.removeFromLeft (42.0f); b.removeFromLeft (3.0f);
            barZones.lpf = b.removeFromLeft (42.0f); b.removeFromLeft (6.0f);
        }
        else
        {
            barZones.hpf = {};
            barZones.lpf = {};
        }

        // Right cluster (Analyzer, Character, AutoGain, Out Gain, Range)
        barZones.range    = b.removeFromRight (52.0f); b.removeFromRight (4.0f);
        barZones.outGain  = b.removeFromRight (64.0f); b.removeFromRight (4.0f);
        barZones.autoGain = b.removeFromRight (44.0f); b.removeFromRight (4.0f);
        barZones.character= b.removeFromRight (58.0f); b.removeFromRight (4.0f);
        barZones.analyzer = b.removeFromRight (78.0f); b.removeFromRight (8.0f);

        // Center-left utility buttons (Presets, A/B, Copy, Undo, Redo, Clear)
        barZones.reset    = b.removeFromRight (48.0f); b.removeFromRight (4.0f);
        barZones.redo     = b.removeFromRight (26.0f); b.removeFromRight (3.0f);
        barZones.undo     = b.removeFromRight (26.0f); b.removeFromRight (5.0f);
        barZones.abCopy   = b.removeFromRight (28.0f); b.removeFromRight (3.0f);
        barZones.ab       = b.removeFromRight (36.0f); b.removeFromRight (4.0f);
        barZones.presets  = b.removeFromRight (72.0f); b.removeFromRight (8.0f);

        // Leftover middle-left space: quick active band dot pills
        barZones.bandPills.fill ({});
        float px = b.getX();
        for (int idx = 0; idx < omx::kEqBands; ++idx)
        {
            if (px + 18.0f > b.getRight())
                break;
            if (fx.eqUsed[(size_t) idx].load())
            {
                barZones.bandPills[(size_t) idx] = { px, b.getY() + 2.0f, 18.0f, b.getHeight() - 4.0f };
                px += 20.0f;
            }
        }
    }
}

float ProEqVisual::activeRangeMaxDb() const noexcept
{
    static constexpr float kRanges[3] { 6.0f, 12.0f, 30.0f };
    return kRanges[std::clamp (displayRangeIdx, 0, 2)];
}

void ProEqVisual::cycleDisplayRange (int dir)
{
    displayRangeIdx = (displayRangeIdx + dir + 3) % 3;
    repaint();
}

float ProEqVisual::freqToX (float hz) const noexcept
{
    const float norm = std::log (std::clamp (hz, kFMin, kFMax) / kFMin) / std::log (kFMax / kFMin);
    return plot.getX() + norm * plot.getWidth();
}

float ProEqVisual::xToFreq (float x) const noexcept
{
    const float norm = std::clamp ((x - plot.getX()) / std::max (1.0f, plot.getWidth()), 0.0f, 1.0f);
    return kFMin * std::pow (kFMax / kFMin, norm);
}

float ProEqVisual::dbToY (float db) const noexcept
{
    const float maxD = activeRangeMaxDb();
    const float norm = std::clamp ((db + maxD) / (2.0f * maxD), 0.0f, 1.0f);
    return plot.getY() + (1.0f - norm) * plot.getHeight();
}

float ProEqVisual::yToDb (float y) const noexcept
{
    const float maxD = activeRangeMaxDb();
    const float norm = std::clamp (1.0f - (y - plot.getY()) / std::max (1.0f, plot.getHeight()), 0.0f, 1.0f);
    return -maxD + norm * (2.0f * maxD);
}

void ProEqVisual::updateRta (const std::array<float, ProcessingParams::kRtaRingSize>& ring,
                             const std::atomic<int>& writePos, std::array<float, kRtaPoints>& destDb,
                             bool& hasSignalFlag, double sr)
{
    const int wp = writePos.load (std::memory_order_acquire) & (ProcessingParams::kRtaRingSize - 1);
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
        for (auto& d : destDb)
        {
            d = std::max (kRtaFloorDb, d - 2.2f);
            if (d > kRtaFloorDb + 0.25f) anyAbove = true;
        }
        hasSignalFlag = anyAbove;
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
        const float fc = std::sqrt (f0 * f1);
        const float binExact = fc * (float) kFftSize / (float) sr;
        const int b0 = std::clamp ((int) std::floor (f0 * (float) kFftSize / (float) sr), 1, numBins - 1);
        const int b1 = std::clamp ((int) std::ceil  (f1 * (float) kFftSize / (float) sr), b0, numBins - 1);

        float mag = 0.0f;
        if (b1 == b0)
        {
            // Linear interpolation between adjacent FFT bins for razor-smooth sub-100 Hz resolution
            const int bLow = std::clamp ((int) std::floor (binExact), 1, numBins - 2);
            const float frac = std::clamp (binExact - (float) bLow, 0.0f, 1.0f);
            const float m0 = fftData[(size_t) bLow];
            const float m1 = fftData[(size_t) (bLow + 1)];
            mag = (m0 + frac * (m1 - m0)) * normScale;
        }
        else
        {
            for (int b = b0; b <= b1; ++b)
                mag = std::max (mag, fftData[(size_t) b] * normScale);
        }

        const float tiltDb = rtaTiltDbPerOct * std::log2 (std::max (fc, 20.0f) / 1000.0f);
        const float target = std::clamp (juce::Decibels::gainToDecibels (mag, kRtaFloorDb) + tiltDb, kRtaFloorDb, 0.0f);
        const float cur = destDb[(size_t) p];
        destDb[(size_t) p] = target > cur ? (cur + 0.52f * (target - cur))
                                          : std::max (kRtaFloorDb, cur - 1.6f);
    }
    hasSignalFlag = true;
}

ProcessingParams* ProEqVisual::findCollisionFx() const noexcept
{
    if (collisionTargetId >= 0 && collisionTargetId < kNumStrips)
    {
        auto& st = engine.getStrip (collisionTargetId);
        return (&st.fx != &fx && st.active.load()) ? &st.fx : nullptr;
    }
    if (collisionTargetId >= 100 && collisionTargetId < 100 + kNumBuses)
    {
        auto& bus = engine.getBus (collisionTargetId - 100);
        return (&bus.fx != &fx && bus.active.load()) ? &bus.fx : nullptr;
    }
    return nullptr;
}

void ProEqVisual::setCollisionTarget (int targetId)
{
    if (collisionTargetId == targetId)
        return;
    if (auto* prev = findCollisionFx())
        prev->eqRtaActive.fetch_sub (1, std::memory_order_relaxed);

    collisionTargetId = targetId;
    collRtaDb.fill (kRtaFloorDb);
    hasCollRta = false;

    if (auto* next = findCollisionFx())
        next->eqRtaActive.fetch_add (1, std::memory_order_relaxed);
    else
        collisionTargetId = -1;
}

void ProEqVisual::timerCallback()
{
    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;

    if (! frozenRta)
    {
        if (showPostRta && fx.eqRtaRing != nullptr)
            updateRta (*fx.eqRtaRing, fx.eqRtaWritePos, postRtaDb, hasPostRta, sr);
        if (showPreRta && fx.eqPreRtaRing != nullptr)
            updateRta (*fx.eqPreRtaRing, fx.eqPreRtaWritePos, preRtaDb, hasPreRta, sr);

        if (showPeakHold && showPostRta)
        {
            bool peakMoved = false;
            for (size_t i = 0; i < (size_t) kRtaPoints; ++i)
            {
                if (postRtaDb[i] > peakHoldDb[i])
                {
                    peakHoldDb[i] = postRtaDb[i];
                    peakMoved = true;
                }
                else
                {
                    peakHoldDb[i] = std::max (kRtaFloorDb, peakHoldDb[i] - 0.14f);
                }
            }
            if (peakMoved) peakHoldAge = 0;
            else           ++peakHoldAge;
        }
    }

    if (auto* colFx = findCollisionFx())
    {
        if (colFx->eqRtaRing != nullptr)
            updateRta (*colFx->eqRtaRing, colFx->eqRtaWritePos, collRtaDb, hasCollRta, sr);
    }

    bool anyDyn = false;
    for (int b = 0; b < omx::kEqBands; ++b)
        if (fx.eqUsed[(size_t) b].load() && fx.eqBandOn[(size_t) b].load() && std::abs (fx.eqDynRangeDb[(size_t) b].load()) >= 0.05f)
            anyDyn = true;

    if (hasPostRta || hasPreRta || hasCollRta || anyDyn)
        repaint();
}

ProEqVisual::Snapshot ProEqVisual::captureSnapshot() const noexcept
{
    Snapshot s;
    s.eqOn = fx.eqOn.load();
    s.character = fx.eqCharacter.load();
    s.outDb = fx.eqOutputGainDb.load();
    s.autoGain = fx.eqAutoGain.load();
    for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
    {
        s.db[b]        = fx.eqDb[b].load();
        s.hz[b]        = fx.eqHz[b].load();
        s.q[b]         = fx.eqQ[b].load();
        s.used[b]      = fx.eqUsed[b].load();
        s.bandOn[b]    = fx.eqBandOn[b].load();
        s.shape[b]     = fx.eqShape[b].load();
        s.slope[b]     = fx.eqSlope[b].load();
        s.placement[b] = fx.eqPlacement[b].load();
        s.dynRange[b]  = fx.eqDynRangeDb[b].load();
        s.dynThresh[b] = fx.eqDynThresholdDb[b].load();
        s.dynAuto[b]   = fx.eqDynAuto[b].load();
    }
    return s;
}

void ProEqVisual::applySnapshot (const Snapshot& s, bool recordUndo)
{
    if (recordUndo)
        pushUndo();

    fx.eqOn.store (s.eqOn);
    fx.eqCharacter.store (s.character);
    fx.eqOutputGainDb.store (s.outDb);
    fx.eqAutoGain.store (s.autoGain);
    for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
    {
        fx.eqDb[b].store (s.db[b]);
        fx.eqHz[b].store (s.hz[b]);
        fx.eqQ[b].store (s.q[b]);
        fx.eqUsed[b].store (s.used[b]);
        fx.eqBandOn[b].store (s.bandOn[b]);
        fx.eqShape[b].store (s.shape[b]);
        fx.eqSlope[b].store (s.slope[b]);
        fx.eqPlacement[b].store (s.placement[b]);
        fx.eqDynRangeDb[b].store (s.dynRange[b]);
        fx.eqDynThresholdDb[b].store (s.dynThresh[b]);
        fx.eqDynAuto[b].store (s.dynAuto[b]);
    }
    syncFromParams();
    resized();
    if (notifyEdit) notifyEdit();
    repaint();
}

void ProEqVisual::pushUndo()
{
    const auto cur = captureSnapshot();
    if (! undoStack.empty() && undoStack.back() == cur)
        return;
    undoStack.push_back (cur);
    if (undoStack.size() > 40)
        undoStack.erase (undoStack.begin());
    redoStack.clear();
}

void ProEqVisual::performUndo()
{
    if (undoStack.empty()) return;
    redoStack.push_back (captureSnapshot());
    const auto prev = undoStack.back();
    undoStack.pop_back();
    applySnapshot (prev, false);
}

void ProEqVisual::performRedo()
{
    if (redoStack.empty()) return;
    undoStack.push_back (captureSnapshot());
    const auto next = redoStack.back();
    redoStack.pop_back();
    applySnapshot (next, false);
}

int ProEqVisual::findFirstFreeBand() const noexcept
{
    for (int b = 0; b < omx::kEqBands; ++b)
        if (! fx.eqUsed[(size_t) b].load())
            return b;
    return -1;
}

omx::EqShape ProEqVisual::suggestShapeAt (float hz, float db) const noexcept
{
    const float maxD = activeRangeMaxDb();
    if (hz < 42.0f && db < -0.35f * maxD)  return omx::EqShape::LowCut;
    if (hz < 95.0f && std::abs (db) > 1.0f) return omx::EqShape::LowShelf;
    if (hz > 11000.0f && db < -0.35f * maxD) return omx::EqShape::HighCut;
    if (hz > 6500.0f && std::abs (db) > 1.0f) return omx::EqShape::HighShelf;
    return omx::EqShape::Bell;
}

int ProEqVisual::addBandAt (float hz, float db, omx::EqShape shape)
{
    const int idx = findFirstFreeBand();
    if (idx < 0)
        return -1;
    pushUndo();

    const size_t sb = (size_t) idx;
    const bool isCut = (shape == omx::EqShape::LowCut || shape == omx::EqShape::HighCut);
    const float initQ = isCut ? 0.707f : 1.0f;
    const float initDb = omx::eqShapeUsesGain (shape) ? std::clamp (db, -omx::kEqMaxDb, omx::kEqMaxDb) : 0.0f;

    fx.eqUsed[sb].store (true);
    fx.eqBandOn[sb].store (true);
    fx.eqShape[sb].store ((int) shape);
    fx.eqSlope[sb].store (isCut ? (int) omx::EqSlope::dB18 : (int) omx::EqSlope::dB12);
    fx.eqPlacement[sb].store ((int) omx::EqPlacement::Stereo);
    fx.eqHz[sb].store (std::clamp (hz, omx::eqMinHz (idx), omx::eqMaxHz (idx)));
    fx.eqDb[sb].store (initDb);
    fx.eqQ[sb].store (initQ);
    fx.eqDynRangeDb[sb].store (0.0f);
    fx.eqDynThresholdDb[sb].store (-24.0f);
    fx.eqDynAuto[sb].store (true);
    fx.eqOn.store (true);

    selectBand (idx);
    resized();
    if (notifyEdit) notifyEdit();
    repaint();
    return idx;
}

void ProEqVisual::deleteBand (int band)
{
    if (band < 0 || band >= omx::kEqBands)
        return;
    pushUndo();
    const size_t sb = (size_t) band;
    fx.eqUsed[sb].store (false);
    fx.eqBandOn[sb].store (true);
    fx.eqDb[sb].store (0.0f);
    fx.eqHz[sb].store (omx::kEqDefaultHz[sb]);
    fx.eqQ[sb].store (omx::kEqDefaultQ);
    fx.eqShape[sb].store ((int) omx::eqDefaultShape (band));
    fx.eqSlope[sb].store ((int) omx::EqSlope::dB12);
    fx.eqPlacement[sb].store ((int) omx::EqPlacement::Stereo);
    fx.eqDynRangeDb[sb].store (0.0f);
    fx.eqDynThresholdDb[sb].store (-24.0f);
    fx.eqDynAuto[sb].store (true);
    if (fx.eqSoloBand.load() == band)
        fx.eqSoloBand.store (-1);

    if (selectedBand == band)
    {
        selectedBand = kNone;
        for (int i = band - 1; i >= 0; --i)
            if (fx.eqUsed[(size_t) i].load()) { selectedBand = i; break; }
        if (selectedBand == kNone)
            for (int i = band + 1; i < omx::kEqBands; ++i)
                if (fx.eqUsed[(size_t) i].load()) { selectedBand = i; break; }
    }
    resized();
    if (notifyEdit) notifyEdit();
    repaint();
}

void ProEqVisual::selectBand (int band)
{
    if (band >= 0 && band < omx::kEqBands && fx.eqUsed[(size_t) band].load())
        selectedBand = band;
    else if (band < 0)
        selectedBand = kNone;
    repaint();
}

void ProEqVisual::loadPresetIndex (int idx)
{
    pushUndo();
    fx.resetEq();
    fx.eqOn.store (idx != 0);

    auto setB = [&] (int b, omx::EqShape sh, float hz, float db, float q,
                     omx::EqSlope sl = omx::EqSlope::dB12,
                     omx::EqPlacement pl = omx::EqPlacement::Stereo,
                     float dyn = 0.0f)
    {
        const size_t sb = (size_t) b;
        fx.eqUsed[sb].store (true);
        fx.eqBandOn[sb].store (true);
        fx.eqShape[sb].store ((int) sh);
        fx.eqSlope[sb].store ((int) sl);
        fx.eqPlacement[sb].store ((int) pl);
        fx.eqHz[sb].store (hz);
        fx.eqDb[sb].store (db);
        fx.eqQ[sb].store (q);
        fx.eqDynRangeDb[sb].store (dyn);
        fx.eqDynAuto[sb].store (true);
    };

    switch (idx)
    {
        case 0: // Default Flat
            selectedBand = kNone;
            break;
        case 1: // Broadcast Voice Clarity
            setB (0, omx::EqShape::LowCut,   85.0f,    0.0f, 0.71f, omx::EqSlope::dB18);
            setB (1, omx::EqShape::Bell,     240.0f,  -2.5f, 1.4f);
            setB (2, omx::EqShape::Bell,     3200.0f,  2.8f, 1.2f);
            setB (3, omx::EqShape::HighShelf,9500.0f,  2.0f, 0.8f);
            selectedBand = 2;
            break;
        case 2: // Warm Podcast
            setB (0, omx::EqShape::LowCut,   80.0f,    0.0f, 0.71f, omx::EqSlope::dB18);
            setB (1, omx::EqShape::LowShelf, 150.0f,   2.2f, 0.9f);
            setB (2, omx::EqShape::Bell,     410.0f,  -3.0f, 1.8f);
            setB (3, omx::EqShape::Bell,     6400.0f,  0.0f, 2.8f, omx::EqSlope::dB12, omx::EqPlacement::Stereo, -4.5f);
            fx.eqCharacter.store ((int) omx::EqCharacter::Subtle);
            selectedBand = 1;
            break;
        case 3: // De-Mud + Air
            setB (0, omx::EqShape::Bell,     270.0f,  -2.0f, 1.3f, omx::EqSlope::dB12, omx::EqPlacement::Stereo, -3.5f);
            setB (1, omx::EqShape::FlatTilt, 1000.0f,  2.0f, 1.0f);
            selectedBand = 0;
            break;
        case 4: // Sibilance Tamer (Dyn)
            setB (0, omx::EqShape::Bell,     6700.0f, -1.0f, 3.5f, omx::EqSlope::dB12, omx::EqPlacement::Stereo, -6.5f);
            setB (1, omx::EqShape::HighShelf,11000.0f, 1.5f, 0.8f);
            selectedBand = 0;
            break;
        case 5: // Tight Bass (Mid/Side)
            setB (0, omx::EqShape::LowCut,   135.0f,   0.0f, 0.71f, omx::EqSlope::dB24, omx::EqPlacement::Side);
            setB (1, omx::EqShape::Bell,     85.0f,    2.0f, 1.1f, omx::EqSlope::dB12, omx::EqPlacement::Mid);
            setB (2, omx::EqShape::HighShelf,8500.0f,  2.2f, 0.8f, omx::EqSlope::dB12, omx::EqPlacement::Side);
            selectedBand = 0;
            break;
        case 6: // Radio / Telephone
            setB (0, omx::EqShape::LowCut,   360.0f,   0.0f, 0.85f, omx::EqSlope::dB24);
            setB (1, omx::EqShape::Bell,     1450.0f,  4.5f, 1.3f);
            setB (2, omx::EqShape::HighCut,  3400.0f,  0.0f, 0.85f, omx::EqSlope::dB24);
            fx.eqCharacter.store ((int) omx::EqCharacter::Warm);
            selectedBand = 1;
            break;
    }

    resized();
    if (notifyEdit) notifyEdit();
    repaint();
}

juce::Point<float> ProEqVisual::nodePos (int n) const noexcept
{
    if (n == kHpfNode)
        return { freqToX (fx.hpfHz.load()), dbToY (-3.0f) };
    if (n == kLpfNode)
        return { freqToX (fx.lpfHz.load()), dbToY (-3.0f) };
    if (n < 0 || n >= omx::kEqBands)
        return {};
    const size_t sb = (size_t) n;
    const auto sh = (omx::EqShape) fx.eqShape[sb].load();
    const float yVal = omx::eqShapeUsesGain (sh) ? fx.eqDb[sb].load() : 0.0f;
    return { freqToX (fx.eqHz[sb].load()), dbToY (yVal) };
}

int ProEqVisual::hitTestNode (juce::Point<float> pt, bool* hitDynRingOut) const noexcept
{
    if (hitDynRingOut != nullptr) *hitDynRingOut = false;
    if (plot.isEmpty())
        return kNone;

    int best = kNone;
    float bestD = 15.0f;
    bool bestDyn = false;

    auto test = [&] (int n)
    {
        const auto pos = nodePos (n);
        const float d = pt.getDistanceFrom (pos);
        if (n >= 0 && n < omx::kEqBands)
        {
            const bool hasDyn = std::abs (fx.eqDynRangeDb[(size_t) n].load()) >= 0.05f;
            const bool checkRing = (n == selectedBand) || hasDyn;
            if (checkRing && d >= 10.5f && d <= 17.5f && best == kNone)
            {
                best = n;
                bestD = d;
                bestDyn = true;
                return;
            }
        }
        if (d < bestD)
        {
            best = n;
            bestD = d;
            bestDyn = false;
        }
    };

    if (selectedBand >= 0 && fx.eqUsed[(size_t) selectedBand].load())
        test (selectedBand);
    for (int b = 0; b < omx::kEqBands; ++b)
        if (b != selectedBand && fx.eqUsed[(size_t) b].load())
            test (b);
    if (showFilters && fx.hpfOn.load()) test (kHpfNode);
    if (showFilters && fx.lpfOn.load()) test (kLpfNode);

    if (hitDynRingOut != nullptr) *hitDynRingOut = bestDyn;
    return best;
}

ProEqVisual::HitZone ProEqVisual::hitTestZones (juce::Point<float> pt, int& outBandPill) const noexcept
{
    outBandPill = -1;
    if (selectedBand >= 0 && hudRect.contains (pt))
    {
        if (hzZones.bypass.contains (pt))   return HitZone::HudBypass;
        if (hzZones.shape.contains (pt))    return HitZone::HudShape;
        if (hzZones.slope.contains (pt))    return HitZone::HudSlope;
        if (hzZones.stereo.contains (pt))   return HitZone::HudStereo;
        if (hzZones.gain.contains (pt))     return HitZone::HudGain;
        if (hzZones.freq.contains (pt))     return HitZone::HudFreq;
        if (hzZones.q.contains (pt))        return HitZone::HudQ;
        if (hzZones.dynAuto.contains (pt))  return HitZone::HudDynAuto;
        if (hzZones.dynRange.contains (pt)) return HitZone::HudDynRange;
        if (hzZones.solo.contains (pt))     return HitZone::HudSolo;
        if (hzZones.del.contains (pt))      return HitZone::HudDelete;
        return HitZone::None;
    }

    if (rangePillRect.contains (pt)) return HitZone::PlotRangePill;
    if (! pianoRect.isEmpty() && pianoRect.contains (pt)) return HitZone::PianoBar;

    if (bottomBarRect.contains (pt))
    {
        if (barZones.add.contains (pt))       return HitZone::BarAdd;
        if (showFilters && barZones.hpf.contains (pt)) return HitZone::BarHpf;
        if (showFilters && barZones.lpf.contains (pt)) return HitZone::BarLpf;
        if (barZones.presets.contains (pt))   return HitZone::BarPresets;
        if (barZones.ab.contains (pt))        return HitZone::BarAB;
        if (barZones.abCopy.contains (pt))    return HitZone::BarABCopy;
        if (barZones.undo.contains (pt))      return HitZone::BarUndo;
        if (barZones.redo.contains (pt))      return HitZone::BarRedo;
        if (barZones.reset.contains (pt))     return HitZone::BarReset;
        if (barZones.analyzer.contains (pt))  return HitZone::BarAnalyzer;
        if (barZones.character.contains (pt)) return HitZone::BarChar;
        if (barZones.autoGain.contains (pt))  return HitZone::BarAutoGain;
        if (barZones.outGain.contains (pt))   return HitZone::BarOutGain;
        if (barZones.range.contains (pt))     return HitZone::BarRange;
        for (int b = 0; b < omx::kEqBands; ++b)
            if (! barZones.bandPills[(size_t) b].isEmpty() && barZones.bandPills[(size_t) b].contains (pt))
            {
                outBandPill = b;
                return (HitZone) ((int) HitZone::BarBandPillBase + b);
            }
    }
    return HitZone::None;
}

void ProEqVisual::mouseMove (const juce::MouseEvent& e)
{
    hoverPlotPos = e.position;
    mouseInsidePlot = plot.contains (e.position);
    int pill = -1;
    const auto z = hitTestZones (e.position, pill);
    bool dynRing = false;
    const int nh = (z == HitZone::None) ? hitTestNode (e.position, &dynRing) : kNone;

    if (nh != hoveredNode || dynRing != hoveredDynRing || z != hoveredZone || pill != hoveredPillBand || mouseInsidePlot)
    {
        hoveredNode = nh;
        hoveredDynRing = dynRing;
        hoveredZone = z;
        hoveredPillBand = pill;
        setMouseCursor ((nh != kNone || z != HitZone::None) ? juce::MouseCursor::PointingHandCursor
                                                             : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void ProEqVisual::mouseExit (const juce::MouseEvent&)
{
    mouseInsidePlot = false;
    hoveredNode = kNone;
    hoveredDynRing = false;
    hoveredZone = HitZone::None;
    hoveredPillBand = -1;
    setMouseCursor (juce::MouseCursor::NormalCursor);
    repaint();
}

void ProEqVisual::mouseDown (const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    commitInlineEdit();

    int pill = -1;
    const auto zone = hitTestZones (e.position, pill);

    // Handle active band pills in bottom bar
    if (pill >= 0 && pill < omx::kEqBands)
    {
        if (e.mods.isPopupMenu())
            openBandContextMenu (pill);
        else
            selectBand (pill);
        return;
    }

    // Handle Floating HUD controls
    if (zone != HitZone::None && zone != HitZone::PlotRangePill && zone != HitZone::PianoBar
        && (int) zone < (int) HitZone::BarAdd)
    {
        if (selectedBand < 0 || selectedBand >= omx::kEqBands)
            return;
        const size_t sb = (size_t) selectedBand;
        switch (zone)
        {
            case HitZone::HudBypass:
                pushUndo();
                fx.eqBandOn[sb].store (! fx.eqBandOn[sb].load());
                if (notifyEdit) notifyEdit();
                repaint();
                return;
            case HitZone::HudShape:   openShapeMenu();  return;
            case HitZone::HudSlope:   openSlopeMenu();  return;
            case HitZone::HudStereo:  openStereoMenu(); return;
            case HitZone::HudSolo:
                fx.eqSoloBand.store (fx.eqSoloBand.load() == selectedBand ? -1 : selectedBand);
                repaint();
                return;
            case HitZone::HudDelete:
                deleteBand (selectedBand);
                return;
            case HitZone::HudDynAuto:
                pushUndo();
                fx.eqDynAuto[sb].store (! fx.eqDynAuto[sb].load());
                if (notifyEdit) notifyEdit();
                repaint();
                return;
            case HitZone::HudGain:
                if (! omx::eqShapeUsesGain ((omx::EqShape) fx.eqShape[sb].load())) return;
                if (e.mods.isPopupMenu()) { beginInlineEdit (HitZone::HudGain); return; }
                dragTarget = DragTarget::HudGain;
                dragStartVal = fx.eqDb[sb].load();
                dragStartPos = e.position;
                dragPushedUndo = false;
                return;
            case HitZone::HudFreq:
                if (e.mods.isPopupMenu()) { beginInlineEdit (HitZone::HudFreq); return; }
                dragTarget = DragTarget::HudFreq;
                dragStartVal = fx.eqHz[sb].load();
                dragStartPos = e.position;
                dragPushedUndo = false;
                return;
            case HitZone::HudQ:
                if (e.mods.isPopupMenu()) { beginInlineEdit (HitZone::HudQ); return; }
                dragTarget = DragTarget::HudQ;
                dragStartVal = fx.eqQ[sb].load();
                dragStartPos = e.position;
                dragPushedUndo = false;
                return;
            case HitZone::HudDynRange:
                if (e.mods.isPopupMenu())
                {
                    if (e.mods.isCtrlDown() && ! fx.eqDynAuto[sb].load())
                    {
                        juce::Component::SafePointer<ProEqVisual> safe (this);
                        showCustomValuePopup (
                            this, localAreaToGlobal (hzZones.dynRange.toNearestInt()),
                            "Dynamic threshold", juce::String (fx.eqDynThresholdDb[sb].load(), 1) + " dB", "-60 .. 0 dB",
                            [safe, sb] (const juce::String& txt)
                            {
                                if (safe == nullptr) return;
                                safe->pushUndo();
                                safe->fx.eqDynThresholdDb[sb].store (std::clamp (txt.trim().getFloatValue(), -60.0f, 0.0f));
                                if (safe->notifyEdit) safe->notifyEdit();
                                safe->repaint();
                            },
                            [safe, sb]
                            {
                                if (safe == nullptr) return;
                                safe->pushUndo();
                                safe->fx.eqDynThresholdDb[sb].store (-24.0f);
                                if (safe->notifyEdit) safe->notifyEdit();
                                safe->repaint();
                            });
                    }
                    else
                    {
                        beginInlineEdit (HitZone::HudDynRange);
                    }
                    return;
                }
                dragTarget = e.mods.isCtrlDown() && ! fx.eqDynAuto[sb].load() ? DragTarget::HudDynThresh : DragTarget::HudDynRange;
                dragStartVal = dragTarget == DragTarget::HudDynThresh ? fx.eqDynThresholdDb[sb].load() : fx.eqDynRangeDb[sb].load();
                dragStartPos = e.position;
                dragPushedUndo = false;
                return;
            default: break;
        }
    }

    // Ignore empty clicks inside the floating HUD capsule so they don't fall through to the plot
    if (selectedBand >= 0 && hudRect.contains (e.position))
        return;

    // Plot range & Piano roll & Bottom bar clicks
    if (zone == HitZone::PlotRangePill || zone == HitZone::BarRange)
    {
        cycleDisplayRange (e.mods.isRightButtonDown() ? -1 : 1);
        return;
    }
    if (zone == HitZone::PianoBar)
    {
        const float hz = xToFreq (e.position.x);
        const float snappedMidi = std::round (69.0f + 12.0f * std::log2 (hz / 440.0f));
        const float noteHz = std::clamp (440.0f * std::pow (2.0f, (snappedMidi - 69.0f) / 12.0f), 20.0f, 20000.0f);
        if (selectedBand >= 0 && fx.eqUsed[(size_t) selectedBand].load())
        {
            pushUndo();
            fx.eqHz[(size_t) selectedBand].store (noteHz);
            if (notifyEdit) notifyEdit();
            repaint();
        }
        else
        {
            addBandAt (noteHz, 0.0f, omx::EqShape::Bell);
        }
        return;
    }
    if (zone == HitZone::BarAdd)
    {
        // Smart stagger center frequency so multiple "+ Band" clicks don't stack on top of each other
        static constexpr float kStagger[] { 1000.0f, 250.0f, 3200.0f, 120.0f, 6500.0f, 550.0f, 12000.0f, 60.0f };
        const int freeB = findFirstFreeBand();
        const float hz = kStagger[freeB >= 0 ? (freeB & 7) : 0];
        addBandAt (hz, 0.0f, omx::EqShape::Bell);
        return;
    }
    if (zone == HitZone::BarHpf && showFilters)
    {
        if (e.mods.isPopupMenu())
        {
            juce::Component::SafePointer<ProEqVisual> safe (this);
            showCustomValuePopup (
                this, localAreaToGlobal (barZones.hpf.toNearestInt()),
                "High-pass filter cutoff",
                fx.hpfOn.load() ? juce::String (juce::roundToInt (fx.hpfHz.load())) + " Hz" : juce::String ("80 Hz"),
                "20 .. 1000 Hz (off)",
                [safe] (const juce::String& txt)
                {
                    if (safe == nullptr) return;
                    const auto t = txt.trim();
                    if (t.equalsIgnoreCase ("off"))
                        safe->fx.hpfOn.store (false);
                    else
                    {
                        double v = t.getDoubleValue();
                        if (t.containsIgnoreCase ("k")) v *= 1000.0;
                        safe->fx.hpfHz.store (std::clamp ((float) v, 20.0f, 1000.0f));
                        safe->fx.hpfOn.store (true);
                    }
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                },
                [safe]
                {
                    if (safe == nullptr) return;
                    safe->fx.hpfHz.store (80.0f);
                    safe->fx.hpfOn.store (false);
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                });
            return;
        }
        fx.hpfOn.store (! fx.hpfOn.load());
        if (notifyEdit) notifyEdit();
        repaint();
        return;
    }
    if (zone == HitZone::BarLpf && showFilters)
    {
        if (e.mods.isPopupMenu())
        {
            juce::Component::SafePointer<ProEqVisual> safe (this);
            showCustomValuePopup (
                this, localAreaToGlobal (barZones.lpf.toNearestInt()),
                "Low-pass filter cutoff",
                fx.lpfOn.load() ? juce::String (juce::roundToInt (fx.lpfHz.load())) + " Hz" : juce::String ("18000 Hz"),
                "1k .. 20k Hz (off)",
                [safe] (const juce::String& txt)
                {
                    if (safe == nullptr) return;
                    const auto t = txt.trim();
                    if (t.equalsIgnoreCase ("off"))
                        safe->fx.lpfOn.store (false);
                    else
                    {
                        double v = t.getDoubleValue();
                        if (t.containsIgnoreCase ("k") || (v > 0.0 && v < 100.0)) v *= 1000.0;
                        safe->fx.lpfHz.store (std::clamp ((float) v, 1000.0f, 20000.0f));
                        safe->fx.lpfOn.store (true);
                    }
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                },
                [safe]
                {
                    if (safe == nullptr) return;
                    safe->fx.lpfHz.store (18000.0f);
                    safe->fx.lpfOn.store (false);
                    if (safe->notifyEdit) safe->notifyEdit();
                    safe->repaint();
                });
            return;
        }
        fx.lpfOn.store (! fx.lpfOn.load());
        if (notifyEdit) notifyEdit();
        repaint();
        return;
    }
    if (zone == HitZone::BarPresets)   { openPresetMenu(); return; }
    if (zone == HitZone::BarAB)
    {
        if (activeSlotB) { snapB = captureSnapshot(); activeSlotB = false; applySnapshot (snapA, true); }
        else             { snapA = captureSnapshot(); activeSlotB = true;  applySnapshot (snapB, true); }
        return;
    }
    if (zone == HitZone::BarABCopy)
    {
        if (activeSlotB) snapA = captureSnapshot();
        else             snapB = captureSnapshot();
        repaint();
        return;
    }
    if (zone == HitZone::BarUndo)      { performUndo(); return; }
    if (zone == HitZone::BarRedo)      { performRedo(); return; }
    if (zone == HitZone::BarReset)     { loadPresetIndex (0); return; }
    if (zone == HitZone::BarAnalyzer)  { openAnalyzerMenu(); return; }
    if (zone == HitZone::BarChar)      { openCharacterMenu(); return; }
    if (zone == HitZone::BarAutoGain)
    {
        pushUndo();
        fx.eqAutoGain.store (! fx.eqAutoGain.load());
        if (notifyEdit) notifyEdit();
        repaint();
        return;
    }
    if (zone == HitZone::BarOutGain)
    {
        if (e.mods.isPopupMenu())
        {
            beginInlineEdit (HitZone::BarOutGain);
            return;
        }
        dragTarget = DragTarget::BottomOutGain;
        dragStartVal = fx.eqOutputGainDb.load();
        dragStartPos = e.position;
        dragPushedUndo = false;
        return;
    }

    // Node hit-testing inside plot
    bool hitRing = false;
    int node = hitTestNode (e.position, &hitRing);

    if (e.mods.isPopupMenu() && (node == kHpfNode || node == kLpfNode))
    {
        const bool isHpf = (node == kHpfNode);
        juce::Component::SafePointer<ProEqVisual> safe (this);
        showCustomValuePopup (
            this, localAreaToGlobal (juce::Rectangle<int> ((int) e.position.x - 8, (int) e.position.y - 8, 16, 16)),
            isHpf ? "High-pass filter cutoff" : "Low-pass filter cutoff",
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
        return;
    }

    if (e.mods.isPopupMenu() && node >= 0 && node < omx::kEqBands)
    {
        selectBand (node);
        openBandContextMenu (node);
        return;
    }
    if (e.mods.isMiddleButtonDown() && node >= 0 && node < omx::kEqBands)
    {
        deleteBand (node);
        return;
    }

    // Ctrl+Click empty plot adds a band right under cursor immediately
    if (node == kNone && plot.contains (e.position) && e.mods.isCtrlDown())
    {
        const float hz = xToFreq (e.position.x);
        const float db = yToDb (e.position.y);
        node = addBandAt (hz, db, suggestShapeAt (hz, db));
        if (node < 0) return;
    }

    if (node == kNone)
    {
        if (e.mods.isPopupMenu() && plot.contains (e.position))
            openAnalyzerMenu();
        return;
    }

    draggingNode = node;
    hoveredNode = node;
    dragStartPos = e.position;
    dragPushedUndo = false;

    if (node >= 0 && node < omx::kEqBands)
    {
        selectBand (node);
        if (hitRing || e.mods.isCtrlDown())
        {
            dragTarget = DragTarget::NodeDynRing;
            dragStartVal = fx.eqDynRangeDb[(size_t) node].load();
        }
        else
        {
            dragTarget = DragTarget::NodeFreqGain;
            if (e.mods.isAltDown())
            {
                altSoloDragging = true;
                fx.eqSoloBand.store (node);
            }
        }
    }
    else
    {
        dragTarget = DragTarget::NodeFreqGain;
    }

    applyNodeDrag (e.position, e.mods);
}

void ProEqVisual::mouseDrag (const juce::MouseEvent& e)
{
    hoverPlotPos = e.position;
    if (dragTarget == DragTarget::NodeFreqGain || dragTarget == DragTarget::NodeDynRing)
        applyNodeDrag (e.position, e.mods);
    else if (dragTarget != DragTarget::None)
        applyHudValueDrag (e.position, e.mods);
}

void ProEqVisual::mouseUp (const juce::MouseEvent&)
{
    if (altSoloDragging)
    {
        altSoloDragging = false;
        fx.eqSoloBand.store (-1);
    }
    dragTarget = DragTarget::None;
    draggingNode = kNone;
    dragPushedUndo = false;
    repaint();
}

void ProEqVisual::mouseDoubleClick (const juce::MouseEvent& e)
{
    int pill = -1;
    const auto z = hitTestZones (e.position, pill);
    if (z == HitZone::HudGain || z == HitZone::HudFreq || z == HitZone::HudQ || z == HitZone::HudDynRange || z == HitZone::BarOutGain)
    {
        beginInlineEdit (z);
        return;
    }

    const int node = hitTestNode (e.position);
    if (node == kHpfNode) { fx.hpfHz.store (80.0f); if (notifyEdit) notifyEdit(); repaint(); return; }
    if (node == kLpfNode) { fx.lpfHz.store (18000.0f); if (notifyEdit) notifyEdit(); repaint(); return; }
    if (node >= 0 && node < omx::kEqBands)
    {
        pushUndo();
        fx.eqDb[(size_t) node].store (0.0f);
        fx.eqDynRangeDb[(size_t) node].store (0.0f);
        if (notifyEdit) notifyEdit();
        repaint();
        return;
    }

    if (plot.contains (e.position) && z == HitZone::None)
    {
        const float hz = xToFreq (e.position.x);
        const float db = yToDb (e.position.y);
        addBandAt (hz, db, suggestShapeAt (hz, db));
    }
}

void ProEqVisual::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (wheel.deltaY == 0.0f) return;
    int pill = -1;
    const auto z = hitTestZones (e.position, pill);

    if (z == HitZone::BarOutGain)
    {
        pushUndo();
        const float step = e.mods.isShiftDown() ? 0.1f : 0.5f;
        fx.eqOutputGainDb.store (std::clamp (fx.eqOutputGainDb.load() + (wheel.deltaY > 0 ? step : -step),
                                             -omx::kEqOutMaxDb, omx::kEqOutMaxDb));
        if (notifyEdit) notifyEdit();
        repaint();
        return;
    }

    int band = hitTestNode (e.position);
    if (band < 0 || band >= omx::kEqBands)
        band = selectedBand;
    if (band < 0 || band >= omx::kEqBands || ! fx.eqUsed[(size_t) band].load())
        return;

    selectBand (band);
    const size_t sb = (size_t) band;

    if (z == HitZone::HudGain && omx::eqShapeUsesGain ((omx::EqShape) fx.eqShape[sb].load()))
    {
        pushUndo();
        const float step = e.mods.isShiftDown() ? 0.1f : 0.5f;
        fx.eqDb[sb].store (std::clamp (fx.eqDb[sb].load() + (wheel.deltaY > 0 ? step : -step), -omx::kEqMaxDb, omx::kEqMaxDb));
    }
    else if (z == HitZone::HudFreq)
    {
        pushUndo();
        const float mul = std::pow (e.mods.isShiftDown() ? 1.006f : 1.035f, wheel.deltaY * 4.0f);
        fx.eqHz[sb].store (std::clamp (fx.eqHz[sb].load() * mul, omx::eqMinHz (band), omx::eqMaxHz (band)));
    }
    else if (z == HitZone::HudDynRange || e.mods.isCtrlDown())
    {
        pushUndo();
        const float step = e.mods.isShiftDown() ? 0.2f : 1.0f;
        fx.eqDynRangeDb[sb].store (std::clamp (fx.eqDynRangeDb[sb].load() + (wheel.deltaY > 0 ? step : -step),
                                               -omx::kEqDynMaxDb, omx::kEqDynMaxDb));
    }
    else
    {
        pushUndo();
        const float expFactor = e.mods.isShiftDown() ? 1.05f : 1.24f;
        auto& q = fx.eqQ[sb];
        q.store (std::clamp (q.load() * std::pow (expFactor, wheel.deltaY * 4.0f), omx::kEqMinQ, omx::kEqMaxQ));
    }

    if (notifyEdit) notifyEdit();
    repaint();
}

bool ProEqVisual::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress ('z', juce::ModifierKeys::ctrlModifier, 0)) { performUndo(); return true; }
    if (key == juce::KeyPress ('y', juce::ModifierKeys::ctrlModifier, 0)) { performRedo(); return true; }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        if (selectedBand >= 0 && fx.eqUsed[(size_t) selectedBand].load())
        {
            deleteBand (selectedBand);
            return true;
        }
    }
    if (key.getTextCharacter() == 'b' || key.getTextCharacter() == 'B')
    {
        if (selectedBand >= 0 && fx.eqUsed[(size_t) selectedBand].load())
        {
            pushUndo();
            fx.eqBandOn[(size_t) selectedBand].store (! fx.eqBandOn[(size_t) selectedBand].load());
            if (notifyEdit) notifyEdit();
            repaint();
            return true;
        }
    }
    if (key.getTextCharacter() == 's' || key.getTextCharacter() == 'S')
    {
        if (selectedBand >= 0 && fx.eqUsed[(size_t) selectedBand].load())
        {
            fx.eqSoloBand.store (fx.eqSoloBand.load() == selectedBand ? -1 : selectedBand);
            repaint();
            return true;
        }
    }
    if (key.getTextCharacter() == 'p' || key.getTextCharacter() == 'P')
    {
        showPianoRoll = ! showPianoRoll;
        resized();
        repaint();
        return true;
    }
    if (key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F')
    {
        frozenRta = ! frozenRta;
        repaint();
        return true;
    }
    return false;
}

void ProEqVisual::applyNodeDrag (juce::Point<float> pt, const juce::ModifierKeys& mods)
{
    if (! dragPushedUndo)
    {
        pushUndo();
        dragPushedUndo = true;
    }

    auto quantize = [] (float v, float step) { return std::round (v / step) * step; };
    const float sens = mods.isShiftDown() ? 0.18f : 1.0f;

    if (dragTarget == DragTarget::NodeDynRing && draggingNode >= 0 && draggingNode < omx::kEqBands)
    {
        const float dy = (dragStartPos.y - pt.y) * sens;
        const float nextDyn = std::clamp (quantize (dragStartVal + dy * 0.18f, 0.1f), -omx::kEqDynMaxDb, omx::kEqDynMaxDb);
        fx.eqDynRangeDb[(size_t) draggingNode].store (nextDyn);
        if (notifyEdit) notifyEdit();
        repaint();
        return;
    }

    const juce::Point<float> effPt = mods.isShiftDown()
        ? juce::Point<float> (dragStartPos.x + (pt.x - dragStartPos.x) * sens,
                              dragStartPos.y + (pt.y - dragStartPos.y) * sens)
        : pt;

    const float hz = xToFreq (effPt.x);
    if (draggingNode == kHpfNode)
    {
        fx.hpfHz.store (std::clamp (quantize (hz, 1.0f), 20.0f, 1000.0f));
    }
    else if (draggingNode == kLpfNode)
    {
        fx.lpfHz.store (std::clamp (quantize (hz, 10.0f), 1000.0f, 20000.0f));
    }
    else if (draggingNode >= 0 && draggingNode < omx::kEqBands)
    {
        const size_t sb = (size_t) draggingNode;
        const float stepHz = hz >= 1000.0f ? (mods.isShiftDown() ? 1.0f : 5.0f) : (mods.isShiftDown() ? 0.2f : 1.0f);
        fx.eqHz[sb].store (std::clamp (quantize (hz, stepHz), omx::eqMinHz (draggingNode), omx::eqMaxHz (draggingNode)));
        const auto sh = (omx::EqShape) fx.eqShape[sb].load();
        if (omx::eqShapeUsesGain (sh))
        {
            const float rawDb = yToDb (effPt.y);
            fx.eqDb[sb].store (std::clamp (quantize (rawDb, 0.1f), -omx::kEqMaxDb, omx::kEqMaxDb));
        }
        else
        {
            // For Cuts/Notch/BandPass: vertical drag adjusts Q cleanly
            const float dy = (dragStartPos.y - effPt.y) * 0.015f;
            const float newQ = std::clamp (0.707f * std::exp (dy), omx::kEqMinQ, omx::kEqMaxQ);
            fx.eqQ[sb].store (newQ);
        }
    }

    if (notifyEdit) notifyEdit();
    repaint();
}

void ProEqVisual::applyHudValueDrag (juce::Point<float> pt, const juce::ModifierKeys& mods)
{
    if (! dragPushedUndo)
    {
        pushUndo();
        dragPushedUndo = true;
    }

    const float dy = (dragStartPos.y - pt.y) * (mods.isShiftDown() ? 0.18f : 1.0f);
    if (dragTarget == DragTarget::BottomOutGain)
    {
        fx.eqOutputGainDb.store (std::clamp (std::round ((dragStartVal + dy * 0.12f) * 10.0f) * 0.1f,
                                             -omx::kEqOutMaxDb, omx::kEqOutMaxDb));
        if (notifyEdit) notifyEdit();
        repaint();
        return;
    }

    if (selectedBand < 0 || selectedBand >= omx::kEqBands) return;
    const size_t sb = (size_t) selectedBand;

    switch (dragTarget)
    {
        case DragTarget::HudGain:
            fx.eqDb[sb].store (std::clamp (std::round ((dragStartVal + dy * 0.15f) * 10.0f) * 0.1f, -omx::kEqMaxDb, omx::kEqMaxDb));
            break;
        case DragTarget::HudFreq:
            fx.eqHz[sb].store (std::clamp (dragStartVal * std::pow (1.012f, dy), omx::eqMinHz (selectedBand), omx::eqMaxHz (selectedBand)));
            break;
        case DragTarget::HudQ:
            fx.eqQ[sb].store (std::clamp (dragStartVal * std::pow (1.015f, dy), omx::kEqMinQ, omx::kEqMaxQ));
            break;
        case DragTarget::HudDynRange:
            fx.eqDynRangeDb[sb].store (std::clamp (std::round ((dragStartVal + dy * 0.15f) * 10.0f) * 0.1f, -omx::kEqDynMaxDb, omx::kEqDynMaxDb));
            break;
        case DragTarget::HudDynThresh:
            fx.eqDynThresholdDb[sb].store (std::clamp (std::round ((dragStartVal + dy * 0.25f) * 2.0f) * 0.5f, -60.0f, 0.0f));
            break;
        default: break;
    }

    if (notifyEdit) notifyEdit();
    repaint();
}

void ProEqVisual::beginInlineEdit (HitZone zone)
{
    if (zone != HitZone::BarOutGain && (selectedBand < 0 || selectedBand >= omx::kEqBands))
        return;

    juce::Rectangle<float> box;
    juce::String initial;
    if (zone == HitZone::HudGain)      { box = hzZones.gain; initial = juce::String (fx.eqDb[(size_t) selectedBand].load(), 1); }
    else if (zone == HitZone::HudFreq) { box = hzZones.freq; initial = juce::String (fx.eqHz[(size_t) selectedBand].load(), 1); }
    else if (zone == HitZone::HudQ)    { box = hzZones.q;    initial = juce::String (fx.eqQ[(size_t) selectedBand].load(), 2); }
    else if (zone == HitZone::HudDynRange) { box = hzZones.dynRange; initial = juce::String (fx.eqDynRangeDb[(size_t) selectedBand].load(), 1); }
    else if (zone == HitZone::BarOutGain)  { box = barZones.outGain;  initial = juce::String (fx.eqOutputGainDb.load(), 1); }
    else return;

    inlineEditZone = zone;
    inlineEditor = std::make_unique<juce::TextEditor>();
    inlineEditor->setFont (Theme::mono (11.5f));
    inlineEditor->setJustification (juce::Justification::centred);
    inlineEditor->setText (initial, false);
    inlineEditor->selectAll();
    inlineEditor->setBounds (box.toNearestInt());
    inlineEditor->onReturnKey = [safe = juce::Component::SafePointer<ProEqVisual> (this)] { if (safe) safe->commitInlineEdit(); };
    inlineEditor->onEscapeKey = [safe = juce::Component::SafePointer<ProEqVisual> (this)] { if (safe) safe->cancelInlineEdit(); };
    inlineEditor->onFocusLost = [safe = juce::Component::SafePointer<ProEqVisual> (this)] { if (safe) safe->commitInlineEdit(); };
    addAndMakeVisible (*inlineEditor);
    inlineEditor->grabKeyboardFocus();
}

void ProEqVisual::commitInlineEdit()
{
    if (inlineEditor == nullptr)
        return;
    const auto txt = inlineEditor->getText().trim();
    const auto zone = inlineEditZone;
    inlineEditor.reset();
    inlineEditZone = HitZone::None;

    if (txt.isEmpty())
        return;

    double val = txt.getDoubleValue();
    if (txt.containsIgnoreCase ("k"))
        val *= 1000.0;

    pushUndo();
    if (zone == HitZone::BarOutGain)
    {
        fx.eqOutputGainDb.store (std::clamp ((float) val, -omx::kEqOutMaxDb, omx::kEqOutMaxDb));
    }
    else if (selectedBand >= 0 && selectedBand < omx::kEqBands)
    {
        const size_t sb = (size_t) selectedBand;
        if (zone == HitZone::HudGain)
            fx.eqDb[sb].store (std::clamp ((float) val, -omx::kEqMaxDb, omx::kEqMaxDb));
        else if (zone == HitZone::HudFreq)
            fx.eqHz[sb].store (std::clamp ((float) val, omx::eqMinHz (selectedBand), omx::eqMaxHz (selectedBand)));
        else if (zone == HitZone::HudQ)
            fx.eqQ[sb].store (std::clamp ((float) val, omx::kEqMinQ, omx::kEqMaxQ));
        else if (zone == HitZone::HudDynRange)
            fx.eqDynRangeDb[sb].store (std::clamp ((float) val, -omx::kEqDynMaxDb, omx::kEqDynMaxDb));
    }
    if (notifyEdit) notifyEdit();
    repaint();
}

void ProEqVisual::cancelInlineEdit()
{
    inlineEditor.reset();
    inlineEditZone = HitZone::None;
}

void ProEqVisual::openShapeMenu()
{
    if (selectedBand < 0 || selectedBand >= omx::kEqBands) return;
    juce::PopupMenu m;
    const int cur = fx.eqShape[(size_t) selectedBand].load();
    for (int s = 0; s <= (int) omx::EqShape::FlatTilt; ++s)
        m.addItem (s + 1, omx::eqShapeName ((omx::EqShape) s), true, s == cur);

    const int band = selectedBand;
    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (hzZones.shape.toNearestInt())),
        [safe = juce::Component::SafePointer<ProEqVisual> (this), band] (int res)
        {
            if (safe == nullptr || res <= 0) return;
            safe->pushUndo();
            const auto sh = (omx::EqShape) (res - 1);
            safe->fx.eqShape[(size_t) band].store ((int) sh);
            if ((sh == omx::EqShape::LowCut || sh == omx::EqShape::HighCut) && safe->fx.eqQ[(size_t) band].load() == omx::kEqDefaultQ)
                safe->fx.eqQ[(size_t) band].store (0.707f);
            if (safe->notifyEdit) safe->notifyEdit();
            safe->repaint();
        });
}

void ProEqVisual::openSlopeMenu()
{
    if (selectedBand < 0 || selectedBand >= omx::kEqBands) return;
    juce::PopupMenu m;
    const int cur = fx.eqSlope[(size_t) selectedBand].load();
    for (int s = 0; s <= (int) omx::EqSlope::dB96; ++s)
        m.addItem (s + 1, omx::eqSlopeName ((omx::EqSlope) s), true, s == cur);

    const int band = selectedBand;
    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (hzZones.slope.toNearestInt())),
        [safe = juce::Component::SafePointer<ProEqVisual> (this), band] (int res)
        {
            if (safe == nullptr || res <= 0) return;
            safe->pushUndo();
            safe->fx.eqSlope[(size_t) band].store (res - 1);
            if (safe->notifyEdit) safe->notifyEdit();
            safe->repaint();
        });
}

void ProEqVisual::openStereoMenu()
{
    if (selectedBand < 0 || selectedBand >= omx::kEqBands) return;
    juce::PopupMenu m;
    const int cur = fx.eqPlacement[(size_t) selectedBand].load();
    for (int p = 0; p <= (int) omx::EqPlacement::Side; ++p)
        m.addItem (p + 1, omx::eqPlacementShortName ((omx::EqPlacement) p), true, p == cur);

    const int band = selectedBand;
    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (hzZones.stereo.toNearestInt())),
        [safe = juce::Component::SafePointer<ProEqVisual> (this), band] (int res)
        {
            if (safe == nullptr || res <= 0) return;
            safe->pushUndo();
            safe->fx.eqPlacement[(size_t) band].store (res - 1);
            if (safe->notifyEdit) safe->notifyEdit();
            safe->repaint();
        });
}

void ProEqVisual::openBandContextMenu (int band)
{
    if (band < 0 || band >= omx::kEqBands) return;
    const size_t sb = (size_t) band;
    juce::PopupMenu m;
    m.addItem (1, "Enabled", true, fx.eqBandOn[sb].load());
    m.addItem (2, "Solo (Audition)", true, fx.eqSoloBand.load() == band);
    m.addItem (3, std::abs (fx.eqDynRangeDb[sb].load()) >= 0.05f ? "Clear Dynamic EQ" : "Make Dynamic (-4 dB)");
    m.addSeparator();

    juce::PopupMenu shapeSub, slopeSub, stSub;
    const int curShape = fx.eqShape[sb].load(), curSlope = fx.eqSlope[sb].load(), curSt = fx.eqPlacement[sb].load();
    for (int s = 0; s <= (int) omx::EqShape::FlatTilt; ++s)
        shapeSub.addItem (100 + s, omx::eqShapeName ((omx::EqShape) s), true, s == curShape);
    for (int s = 0; s <= (int) omx::EqSlope::dB96; ++s)
        slopeSub.addItem (200 + s, omx::eqSlopeName ((omx::EqSlope) s), true, s == curSlope);
    for (int p = 0; p <= (int) omx::EqPlacement::Side; ++p)
        stSub.addItem (300 + p, omx::eqPlacementShortName ((omx::EqPlacement) p), true, p == curSt);

    m.addSubMenu ("Shape", shapeSub);
    m.addSubMenu ("Slope", slopeSub);
    m.addSubMenu ("Stereo Placement", stSub);
    m.addSeparator();
    m.addItem (4, "Reset Gain & Dynamic");
    m.addItem (5, "Delete Band");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (juce::Rectangle<int> ((int) hoverPlotPos.x, (int) hoverPlotPos.y, 1, 1))),
        [safe = juce::Component::SafePointer<ProEqVisual> (this), band] (int id)
        {
            if (safe == nullptr || id <= 0) return;
            const size_t s = (size_t) band;
            if (id == 1)
            {
                safe->pushUndo();
                safe->fx.eqBandOn[s].store (! safe->fx.eqBandOn[s].load());
            }
            else if (id == 2)
            {
                safe->fx.eqSoloBand.store (safe->fx.eqSoloBand.load() == band ? -1 : band);
            }
            else if (id == 3)
            {
                safe->pushUndo();
                const bool clear = std::abs (safe->fx.eqDynRangeDb[s].load()) >= 0.05f;
                safe->fx.eqDynRangeDb[s].store (clear ? 0.0f : -4.0f);
            }
            else if (id == 4)
            {
                safe->pushUndo();
                safe->fx.eqDb[s].store (0.0f);
                safe->fx.eqDynRangeDb[s].store (0.0f);
            }
            else if (id == 5)
            {
                safe->deleteBand (band);
                return;
            }
            else if (id >= 100 && id < 120)
            {
                safe->pushUndo();
                safe->fx.eqShape[s].store (id - 100);
            }
            else if (id >= 200 && id < 220)
            {
                safe->pushUndo();
                safe->fx.eqSlope[s].store (id - 200);
            }
            else if (id >= 300 && id < 310)
            {
                safe->pushUndo();
                safe->fx.eqPlacement[s].store (id - 300);
            }
            if (safe->notifyEdit) safe->notifyEdit();
            safe->repaint();
        });
}

juce::String ProEqVisual::getTooltip()
{
    const auto p = getMouseXYRelative().toFloat();
    const auto& z = barZones;
    if (z.add.contains (p))       return "Add a band.";
    if (z.hpf.contains (p))       return "Low cut: removes rumble below its frequency. Right-click to type the frequency.";
    if (z.lpf.contains (p))       return "High cut: removes hiss above its frequency. Right-click to type the frequency.";
    if (z.presets.contains (p))   return "Built-in starting points. Your own saved presets are under Presets at the top.";
    if (z.ab.contains (p))        return "Keep two versions of these settings, A and B, and switch between them to compare.";
    if (z.abCopy.contains (p))    return "Copy the version you're on over the other one.";
    if (z.undo.contains (p))      return "Undo";
    if (z.redo.contains (p))      return "Redo";
    if (z.reset.contains (p))     return "Back to a flat EQ.";
    if (z.analyzer.contains (p))  return "What the background spectrum shows.";
    if (z.character.contains (p)) return "The EQ's sound: clean, or with some colour.";
    if (z.autoGain.contains (p))  return "Keeps the overall level steady while you boost or cut, so louder doesn't fool you.";
    if (z.outGain.contains (p))   return "Level after the EQ. Drag to change it, right-click to type a value.";
    if (z.range.contains (p))     return "How tall the graph is in dB. Click for more, right-click for less.";
    return juce::SettableTooltipClient::getTooltip();
}

void ProEqVisual::openPresetMenu()
{
    juce::PopupMenu m;
    m.addItem (1, "Default Flat (Reset)");
    m.addSeparator();
    m.addItem (2, "Broadcast Voice Clarity");
    m.addItem (3, "Warm Podcast");
    m.addItem (4, "De-Mud + Air");
    m.addItem (5, "Sibilance Tamer (Dyn)");
    m.addItem (6, "Tight Bass (Mid / Side)");
    m.addItem (7, "Radio / Telephone");
    m.addSeparator();
    m.addItem (100, "Import AutoEQ / REW (.txt)...");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (barZones.presets.toNearestInt())),
        [safe = juce::Component::SafePointer<ProEqVisual> (this)] (int res)
        {
            if (safe == nullptr || res <= 0)
                return;
            if (res == 100)
                safe->importAutoEqFile();
            else
                safe->loadPresetIndex (res - 1);
        });
}

void ProEqVisual::importAutoEqFile()
{
    fileChooser = std::make_unique<juce::FileChooser> ("Import AutoEQ / REW Parametric EQ",
                                                       juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                       "*.txt");
    juce::Component::SafePointer<ProEqVisual> safe (this);
    fileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safe] (const juce::FileChooser& chooser)
        {
            if (safe == nullptr)
                return;
            const auto file = chooser.getResult();
            if (! file.existsAsFile())
                return;
            const auto text = file.loadFileAsString();
            const auto profile = omx::parseAutoEqText (text.toStdString());
            if (profile.numBands == 0 && ! profile.hasPreamp)
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                        "No EQ filters found",
                                                        "Expected AutoEQ or REW ParametricEQ.txt lines such as:\n"
                                                        "Preamp: -4.2 dB\nFilter 1: ON PK Fc 105 Hz Gain -3.1 dB Q 1.41");
                return;
            }
            safe->pushUndo();
            safe->fx.resetEq();
            safe->fx.eqOn.store (true);
            if (profile.hasPreamp)
                safe->fx.eqOutputGainDb.store (juce::jlimit (-omx::kEqOutMaxDb, omx::kEqOutMaxDb, profile.preampDb));
            const int count = juce::jmin (profile.numBands, omx::kEqBands);
            for (int b = 0; b < count; ++b)
            {
                const auto& band = profile.bands[(size_t) b];
                const size_t sb = (size_t) b;
                safe->fx.eqUsed[sb].store (true);
                safe->fx.eqBandOn[sb].store (true);
                safe->fx.eqShape[sb].store ((int) band.shape);
                safe->fx.eqSlope[sb].store ((int) omx::EqSlope::dB12);
                safe->fx.eqPlacement[sb].store ((int) omx::EqPlacement::Stereo);
                safe->fx.eqHz[sb].store (juce::jlimit (omx::eqMinHz (b), omx::eqMaxHz (b), band.hz));
                safe->fx.eqDb[sb].store (juce::jlimit (-omx::kEqMaxDb, omx::kEqMaxDb, band.db));
                safe->fx.eqQ[sb].store (juce::jlimit (omx::kEqMinQ, omx::kEqMaxQ, band.q));
                safe->fx.eqDynRangeDb[sb].store (0.0f);
                safe->fx.eqDynAuto[sb].store (true);
            }
            safe->selectedBand = count > 0 ? 0 : kNone;
            if (safe->notifyEdit)
                safe->notifyEdit();
            safe->repaint();
        });
}

void ProEqVisual::openAnalyzerMenu()
{
    juce::PopupMenu m;
    m.addItem (1, "Post-EQ Spectrum", true, showPostRta);
    m.addItem (2, "Pre-EQ Ghost Spectrum", true, showPreRta);
    m.addItem (3, "Peak Hold Trace", true, showPeakHold);
    m.addItem (4, "Freeze Spectrum (F)", true, frozenRta);
    m.addItem (5, "Piano Roll Axis (P)", true, showPianoRoll);
    m.addSeparator();

    juce::PopupMenu tiltMenu;
    tiltMenu.addItem (20, "0 dB/oct (Flat)",   true, std::abs (rtaTiltDbPerOct) < 0.5f);
    tiltMenu.addItem (21, "3.0 dB/oct (Pink)", true, std::abs (rtaTiltDbPerOct - 3.0f) < 0.5f);
    tiltMenu.addItem (22, "4.5 dB/oct (pink noise)",true, std::abs (rtaTiltDbPerOct - 4.5f) < 0.5f);
    m.addSubMenu ("Analyzer Tilt", tiltMenu);

    juce::PopupMenu collMenu;
    collMenu.addItem (100, "None", true, collisionTargetId == -1);
    for (int s = 0; s < kNumStrips; ++s)
    {
        auto& st = engine.getStrip (s);
        if (st.active.load() && &st.fx != &fx)
            collMenu.addItem (110 + s, "Strip: " + engine.getStripName (s), true, collisionTargetId == s);
    }
    for (int b = 0; b < kNumBuses; ++b)
    {
        auto& bus = engine.getBus (b);
        if (bus.active.load() && &bus.fx != &fx)
            collMenu.addItem (210 + b, "Bus: " + engine.getBusName (b), true, collisionTargetId == (100 + b));
    }
    m.addSubMenu ("Spectrum Collision", collMenu);

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (barZones.analyzer.toNearestInt())),
        [safe = juce::Component::SafePointer<ProEqVisual> (this)] (int id)
        {
            if (safe == nullptr || id <= 0) return;
            if (id == 1) safe->showPostRta = ! safe->showPostRta;
            else if (id == 2) safe->showPreRta = ! safe->showPreRta;
            else if (id == 3) safe->showPeakHold = ! safe->showPeakHold;
            else if (id == 4) safe->frozenRta = ! safe->frozenRta;
            else if (id == 5) { safe->showPianoRoll = ! safe->showPianoRoll; safe->resized(); }
            else if (id == 20) safe->rtaTiltDbPerOct = 0.0f;
            else if (id == 21) safe->rtaTiltDbPerOct = 3.0f;
            else if (id == 22) safe->rtaTiltDbPerOct = 4.5f;
            else if (id == 100) safe->setCollisionTarget (-1);
            else if (id >= 110 && id < 110 + kNumStrips) safe->setCollisionTarget (id - 110);
            else if (id >= 210 && id < 210 + kNumBuses)  safe->setCollisionTarget (100 + (id - 210));
            safe->repaint();
        });
}

void ProEqVisual::openCharacterMenu()
{
    juce::PopupMenu m;
    const int cur = fx.eqCharacter.load();
    for (int c = 0; c <= (int) omx::EqCharacter::Warm; ++c)
        m.addItem (c + 1, omx::eqCharacterName ((omx::EqCharacter) c), true, c == cur);

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (barZones.character.toNearestInt())),
        [safe = juce::Component::SafePointer<ProEqVisual> (this)] (int res)
        {
            if (safe == nullptr || res <= 0) return;
            safe->pushUndo();
            safe->fx.eqCharacter.store (res - 1);
            if (safe->notifyEdit) safe->notifyEdit();
            safe->repaint();
        });
}

void ProEqVisual::drawGrid (juce::Graphics& g) const
{
    const auto& t = Theme::p();
    const float fGrid[] { 20.0f, 30.0f, 50.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f, 20000.0f };
    for (const float f : fGrid)
    {
        const float x = freqToX (f);
        const bool major = (f == 100.0f || f == 1000.0f || f == 10000.0f);
        g.setColour (t.line.withAlpha (major ? 0.55f : 0.24f));
        g.fillRect (x, plot.getY(), 1.0f, plot.getHeight());
    }

    const std::pair<float, const char*> fLabels[] {
        { 30.0f, "30" }, { 50.0f, "50" }, { 100.0f, "100" }, { 200.0f, "200" }, { 500.0f, "500" },
        { 1000.0f, "1k" }, { 2000.0f, "2k" }, { 5000.0f, "5k" }, { 10000.0f, "10k" }, { 20000.0f, "20k" }
    };
    g.setFont (Theme::mono (9.5f));
    g.setColour (t.textFaint);
    for (const auto& [f, lbl] : fLabels)
    {
        const float x = freqToX (f);
        g.drawText (lbl, juce::Rectangle<float> (x - 16.0f, plot.getBottom() + 2.0f, 32.0f, 12.0f),
                    juce::Justification::centred);
    }

    const float maxD = activeRangeMaxDb();
    const float step = maxD <= 6.5f ? 3.0f : (maxD <= 12.5f ? 6.0f : 10.0f);
    for (float db = -maxD; db <= maxD + 0.01f; db += step)
    {
        if (std::abs (db) > maxD - 0.1f && std::abs (db - maxD) > 0.1f && std::abs (db + maxD) > 0.1f)
            continue;
        const float y = dbToY (db);
        const bool zero = std::abs (db) < 0.05f;
        g.setColour (zero ? t.controlEdge.withAlpha (0.65f) : t.line.withAlpha (0.28f));
        g.fillRect (plot.getX(), y, plot.getWidth(), 1.0f);

        if (zero || (std::abs (db) > 0.5f && db < maxD - 0.1f))   // the range pill already says the top value
        {
            g.setColour (t.textFaint);
            const juce::String lbl = zero ? "0" : ((db > 0.0f ? "+" : "") + juce::String (juce::roundToInt (db)));
            g.drawText (lbl, juce::Rectangle<float> (plot.getX() - 27.0f, y - 6.0f, 24.0f, 12.0f),
                        juce::Justification::centredRight);
        }
    }

    // Top-left interactive range pill (+/- 12 dB etc.)
    const auto plusMinus = juce::String::fromUTF8 ("\xc2\xb1");
    g.setColour (hoveredZone == HitZone::PlotRangePill ? t.raised : t.well.withAlpha (0.85f));
    g.fillRoundedRectangle (rangePillRect, 3.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (rangePillRect.reduced (0.5f), 3.0f, 1.0f);
    g.setFont (Theme::mono (9.0f));
    g.setColour (t.textDim);
    g.drawText (plusMinus + juce::String (juce::roundToInt (maxD)), rangePillRect, juce::Justification::centred);
}

void ProEqVisual::drawSpectrum (juce::Graphics& g) const
{
    const auto& t = Theme::p();
    auto buildTrace = [&] (const std::array<float, kRtaPoints>& src, juce::Path& fill, juce::Path& stroke)
    {
        for (int i = 0; i < kRtaPoints; ++i)
        {
            const float frac = (float) i / (float) (kRtaPoints - 1);
            const float rx = plot.getX() + frac * plot.getWidth();
            const float norm = juce::jlimit (0.0f, 1.0f, (src[(size_t) i] - kRtaFloorDb) / (0.0f - kRtaFloorDb));
            const float ry = plot.getBottom() - norm * plot.getHeight();
            if (i == 0)
            {
                fill.startNewSubPath (rx, plot.getBottom());
                fill.lineTo (rx, ry);
                stroke.startNewSubPath (rx, ry);
            }
            else
            {
                fill.lineTo (rx, ry);
                stroke.lineTo (rx, ry);
            }
        }
        fill.lineTo (plot.getRight(), plot.getBottom());
        fill.closeSubPath();
    };

    if (showPreRta && hasPreRta)
    {
        juce::Path pf, ps;
        buildTrace (preRtaDb, pf, ps);
        g.setColour (t.textFaint.withAlpha (0.28f));
        g.strokePath (ps, juce::PathStrokeType (1.0f));
    }

    if (showPostRta && hasPostRta)
    {
        juce::Path rf, rs;
        buildTrace (postRtaDb, rf, rs);
        const auto rtaCol = t.meterLow.interpolatedWith (t.accent, 0.25f);
        g.setColour (rtaCol.withAlpha (t.dark ? 0.13f : 0.10f));
        g.fillPath (rf);
        g.setColour (rtaCol.withAlpha (t.dark ? 0.45f : 0.38f));
        g.strokePath (rs, juce::PathStrokeType (1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    if (showPeakHold && showPostRta && hasPostRta)
    {
        juce::Path pk;
        for (int i = 0; i < kRtaPoints; ++i)
        {
            const float frac = (float) i / (float) (kRtaPoints - 1);
            const float rx = plot.getX() + frac * plot.getWidth();
            const float norm = juce::jlimit (0.0f, 1.0f, (peakHoldDb[(size_t) i] - kRtaFloorDb) / (0.0f - kRtaFloorDb));
            const float ry = plot.getBottom() - norm * plot.getHeight();
            if (i == 0) pk.startNewSubPath (rx, ry);
            else        pk.lineTo (rx, ry);
        }
        g.setColour (t.textDim.withAlpha (0.30f));
        g.strokePath (pk, juce::PathStrokeType (0.9f));
    }

    // Inter-strip/bus spectrum collision highlight (red overlap zones where other channel competes)
    if (collisionTargetId >= 0 && hasCollRta && hasPostRta)
    {
        for (int i = 0; i < kRtaPoints - 1; ++i)
        {
            const float overlap = std::min (postRtaDb[(size_t) i], collRtaDb[(size_t) i]);
            if (overlap > -46.0f)
            {
                const float x0 = plot.getX() + ((float) i / (float) (kRtaPoints - 1)) * plot.getWidth();
                const float x1 = plot.getX() + ((float) (i + 1) / (float) (kRtaPoints - 1)) * plot.getWidth();
                const float intensity = juce::jlimit (0.0f, 1.0f, (overlap + 46.0f) / 30.0f);
                g.setColour (t.meterHigh.withAlpha (0.28f * intensity));
                g.fillRect (x0, plot.getY(), std::max (1.5f, x1 - x0), plot.getHeight());
            }
        }
    }
}

void ProEqVisual::drawEqCurves (juce::Graphics& g) const
{
    const auto& t = Theme::p();
    const double sr = engine.getSampleRate() > 0.0 ? engine.getSampleRate() : 48000.0;
    const bool globalOn = fx.eqOn.load();
    const bool hpfOn = showFilters && fx.hpfOn.load();
    const bool lpfOn = showFilters && fx.lpfOn.load();

    struct StageSet
    {
        bool active = false;
        bool bandOn = true;
        bool hasDyn = false;
        std::array<Biquad, omx::ParametricEq::kMaxStagesPerBand> staticSt {};
        int staticCount = 0;
        std::array<Biquad, omx::ParametricEq::kMaxStagesPerBand> liveSt {};
        int liveCount = 0;
        std::array<Biquad, omx::ParametricEq::kMaxStagesPerBand> dynExtSt {};
        int dynExtCount = 0;
    };

    std::array<StageSet, omx::kEqBands> sets {};
    bool anyDynActive = false;
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        const size_t sb = (size_t) b;
        if (! fx.eqUsed[sb].load())
            continue;
        auto& st = sets[sb];
        st.active = true;
        st.bandOn = fx.eqBandOn[sb].load();
        const float db = fx.eqDb[sb].load();
        const float hz = fx.eqHz[sb].load();
        const float q  = fx.eqQ[sb].load();
        const auto sh  = (omx::EqShape) fx.eqShape[sb].load();
        const auto sl  = (omx::EqSlope) fx.eqSlope[sb].load();
        const float dynR = fx.eqDynRangeDb[sb].load();
        const float dynA = globalOn && st.bandOn ? fx.eqDynAppliedDb[sb].load() : 0.0f;

        st.staticCount = omx::ParametricEq::buildBandStages (st.staticSt, sr, db, hz, q, sh, sl);
        if (omx::eqShapeUsesGain (sh) && std::abs (dynR) >= 0.05f)
        {
            st.hasDyn = true;
            anyDynActive = true;
            st.dynExtCount = omx::ParametricEq::buildBandStages (st.dynExtSt, sr, db + dynR, hz, q, sh, sl);
            st.liveCount = omx::ParametricEq::buildBandStages (st.liveSt, sr, db + dynA, hz, q, sh, sl);
        }
        else
        {
            st.liveSt = st.staticSt;
            st.liveCount = st.staticCount;
        }
    }

    Biquad qHpf, qLpf;
    if (hpfOn) qHpf.setHighPass (sr, fx.hpfHz.load());
    if (lpfOn) qLpf.setLowPass  (sr, fx.lpfHz.load());

    const int steps = std::clamp ((int) (plot.getWidth() * 0.5f), 140, 360);
    const float maxD = activeRangeMaxDb();
    const float zeroY = dbToY (0.0f);

    juce::Path totalCurve, totalFill, liveDynCurve;
    std::array<juce::Path, omx::kEqBands> bandFill, bandLine;
    std::array<juce::Path, omx::kEqBands> dynTargetLine;

    for (int b = 0; b < omx::kEqBands; ++b)
    {
        if (sets[(size_t) b].active)
        {
            bandFill[(size_t) b].preallocateSpace (steps + 4);
            bandLine[(size_t) b].preallocateSpace (steps + 2);
        }
    }

    for (int i = 0; i <= steps; ++i)
    {
        const float frac = (float) i / (float) steps;
        const float x = plot.getX() + frac * plot.getWidth();
        const double fHz = std::clamp ((double) (kFMin * std::pow (kFMax / kFMin, frac)), 10.0, sr * 0.46);
        const double w = 2.0 * std::numbers::pi * fHz / sr;
        const double cw = std::cos (w), c2w = std::cos (2.0 * w);

        float totalStaticDb = 0.0f;
        float totalLiveDb = 0.0f;

        for (int b = 0; b < omx::kEqBands; ++b)
        {
            const size_t sb = (size_t) b;
            const auto& st = sets[sb];
            if (! st.active) continue;

            float bStatic = 0.0f;
            for (int s = 0; s < st.staticCount; ++s)
                bStatic += evalBiquadGridDb (st.staticSt[(size_t) s], cw, c2w);

            float bLive = bStatic;
            if (st.hasDyn)
            {
                bLive = 0.0f;
                for (int s = 0; s < st.liveCount; ++s)
                    bLive += evalBiquadGridDb (st.liveSt[(size_t) s], cw, c2w);
            }

            if (globalOn && st.bandOn)
            {
                totalStaticDb += bStatic;
                totalLiveDb   += bLive;
            }

            const float yb = dbToY (std::clamp (bStatic, -maxD, maxD));
            if (i == 0)
            {
                bandFill[sb].startNewSubPath (x, zeroY);
                bandFill[sb].lineTo (x, yb);
                bandLine[sb].startNewSubPath (x, yb);
            }
            else
            {
                bandFill[sb].lineTo (x, yb);
                bandLine[sb].lineTo (x, yb);
            }

            if (st.hasDyn)
            {
                float bExt = 0.0f;
                for (int s = 0; s < st.dynExtCount; ++s)
                    bExt += evalBiquadGridDb (st.dynExtSt[(size_t) s], cw, c2w);
                const float ye = dbToY (std::clamp (bExt, -maxD, maxD));
                if (i == 0) dynTargetLine[sb].startNewSubPath (x, ye);
                else        dynTargetLine[sb].lineTo (x, ye);
            }
        }

        if (hpfOn)
        {
            const float d = evalBiquadGridDb (qHpf, cw, c2w);
            totalStaticDb += d;
            totalLiveDb   += d;
        }
        if (lpfOn)
        {
            const float d = evalBiquadGridDb (qLpf, cw, c2w);
            totalStaticDb += d;
            totalLiveDb   += d;
        }

        const float yt = dbToY (std::clamp (totalStaticDb, -maxD, maxD));
        const float yl = dbToY (std::clamp (totalLiveDb,   -maxD, maxD));
        if (i == 0)
        {
            totalFill.startNewSubPath (x, zeroY);
            totalFill.lineTo (x, yt);
            totalCurve.startNewSubPath (x, yt);
            liveDynCurve.startNewSubPath (x, yl);
        }
        else
        {
            totalFill.lineTo (x, yt);
            totalCurve.lineTo (x, yt);
            liveDynCurve.lineTo (x, yl);
        }
    }
    totalFill.lineTo (plot.getRight(), zeroY);
    totalFill.closeSubPath();

    // Draw individual band translucent fills & subtle colored strokes
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        const size_t sb = (size_t) b;
        if (! sets[sb].active) continue;
        bandFill[sb].lineTo (plot.getRight(), zeroY);
        bandFill[sb].closeSubPath();

        const bool isSel = (b == selectedBand || b == hoveredNode);
        const auto col = bandPaletteColour (b);
        const float alphaMult = (globalOn && sets[sb].bandOn) ? 1.0f : 0.35f;

        g.setColour (col.withAlpha ((isSel ? 0.22f : 0.08f) * alphaMult));
        g.fillPath (bandFill[sb]);
        if (isSel)
        {
            g.setColour (col.withAlpha (0.65f * alphaMult));
            g.strokePath (bandLine[sb], juce::PathStrokeType (1.25f));
        }

        if (sets[sb].hasDyn)
        {
            float dash[2] { 4.0f, 3.0f };
            juce::Path dashed;
            juce::PathStrokeType (1.1f).createDashedStroke (dashed, dynTargetLine[sb], dash, 2);
            g.setColour (col.withAlpha (0.55f * alphaMult));
            g.fillPath (dashed);
        }
    }

    // Total response fill + amber master curve
    const auto curveCol = (globalOn || hpfOn || lpfOn) ? t.accent : t.textFaint;
    g.setColour (curveCol.withAlpha (globalOn ? 0.14f : 0.06f));
    g.fillPath (totalFill);

    if (anyDynActive && globalOn)
    {
        g.setColour (t.accent.withAlpha (0.45f));
        g.strokePath (totalCurve, juce::PathStrokeType (1.3f));
        g.setColour (t.accent);
        g.strokePath (liveDynCurve, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    else
    {
        g.setColour (curveCol);
        g.strokePath (totalCurve, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

void ProEqVisual::drawNodes (juce::Graphics& g) const
{
    const auto& t = Theme::p();
    const bool globalOn = fx.eqOn.load();

    auto drawFilterPin = [&] (int n, const char* tag)
    {
        const auto pt = nodePos (n);
        const bool hot = (hoveredNode == n || draggingNode == n);
        g.setColour (t.accent.withAlpha (hot ? 0.28f : 0.16f));
        g.fillEllipse (pt.x - 10.0f, pt.y - 10.0f, 20.0f, 20.0f);
        g.setColour (t.raised);
        g.fillEllipse (pt.x - 6.5f, pt.y - 6.5f, 13.0f, 13.0f);
        g.setColour (t.accent);
        g.drawEllipse (pt.x - 6.5f, pt.y - 6.5f, 13.0f, 13.0f, 1.5f);
        g.setFont (Theme::ui (8.5f, true));
        g.drawText (tag, juce::Rectangle<float> (pt.x - 12.0f, pt.y - 20.0f, 24.0f, 11.0f), juce::Justification::centred);
    };

    if (showFilters && fx.hpfOn.load()) drawFilterPin (kHpfNode, "HPF");
    if (showFilters && fx.lpfOn.load()) drawFilterPin (kLpfNode, "LPF");

    auto drawOneBand = [&] (int b)
    {
        const size_t sb = (size_t) b;
        if (! fx.eqUsed[sb].load())
            return;

        const auto pt = nodePos (b);
        const bool isSel = (b == selectedBand);
        const bool isHot = (b == hoveredNode || b == draggingNode);
        const bool bOn = globalOn && fx.eqBandOn[sb].load();
        const bool solo = (fx.eqSoloBand.load() == b);
        const float dynR = fx.eqDynRangeDb[sb].load();
        const float dynA = fx.eqDynAppliedDb[sb].load();
        const auto col = bandPaletteColour (b);
        const auto drawCol = bOn ? col : t.textFaint;

        // Outer dynamic range ring / animated deflection arc
        if (isSel || std::abs (dynR) >= 0.05f || (isHot && hoveredDynRing))
        {
            const float ringR = 13.5f;
            g.setColour (drawCol.withAlpha (std::abs (dynR) >= 0.05f ? 0.35f : 0.18f));
            g.drawEllipse (pt.x - ringR, pt.y - ringR, ringR * 2.0f, ringR * 2.0f, 1.2f);

            if (std::abs (dynR) >= 0.05f)
            {
                const float span = std::clamp (dynR / 18.0f, -1.0f, 1.0f) * std::numbers::pi_v<float> * 0.85f;
                juce::Path dynArc;
                dynArc.addCentredArc (pt.x, pt.y, ringR, ringR, 0.0f, 0.0f, span, true);
                g.setColour (drawCol.withAlpha (0.85f));
                g.strokePath (dynArc, juce::PathStrokeType (2.0f));

                if (std::abs (dynA) >= 0.05f)
                {
                    const float curY = dbToY (std::clamp (fx.eqDb[sb].load() + dynA, -activeRangeMaxDb(), activeRangeMaxDb()));
                    g.setColour (drawCol.withAlpha (0.9f));
                    g.drawLine (pt.x, pt.y, pt.x, curY, 2.2f);
                    g.fillEllipse (pt.x - 2.5f, curY - 2.5f, 5.0f, 5.0f);
                }
            }
        }

        if (isSel || isHot || solo)
        {
            g.setColour ((solo ? t.accent : drawCol).withAlpha (0.28f));
            g.fillEllipse (pt.x - 11.0f, pt.y - 11.0f, 22.0f, 22.0f);
        }

        const float r = (isSel || isHot) ? 8.0f : 6.5f;
        g.setColour (bOn ? drawCol : t.well);
        g.fillEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f);
        g.setColour (isSel ? juce::Colours::white : drawCol.brighter (0.25f));
        g.drawEllipse (pt.x - r, pt.y - r, r * 2.0f, r * 2.0f, isSel ? 1.8f : 1.0f);

        // Inside number when selected/hovered, tiny M/S/L/R tag above if split stereo
        if (isSel || isHot)
        {
            g.setFont (Theme::ui (9.0f, true));
            g.setColour (bOn ? juce::Colour (0xff121216) : t.textDim);
            g.drawText (omx::eqBandShortName (b), juce::Rectangle<float> (pt.x - 9.0f, pt.y - 7.0f, 18.0f, 14.0f),
                        juce::Justification::centred);
        }

        const auto pl = (omx::EqPlacement) fx.eqPlacement[sb].load();
        if (pl != omx::EqPlacement::Stereo)
        {
            g.setFont (Theme::ui (8.0f, true));
            g.setColour (drawCol);
            g.drawText (omx::eqPlacementTiny (pl), juce::Rectangle<float> (pt.x - 10.0f, pt.y - 22.0f, 20.0f, 10.0f),
                        juce::Justification::centred);
        }
    };

    for (int b = 0; b < omx::kEqBands; ++b)
        if (b != selectedBand)
            drawOneBand (b);
    if (selectedBand >= 0)
        drawOneBand (selectedBand);

    // Ghost hover dot on empty canvas
    if (mouseInsidePlot && hoveredNode == kNone && draggingNode == kNone
        && ! (selectedBand >= 0 && hudRect.contains (hoverPlotPos)) && ! rangePillRect.contains (hoverPlotPos))
    {
        g.setColour (t.accent.withAlpha (0.45f));
        g.drawEllipse (hoverPlotPos.x - 5.5f, hoverPlotPos.y - 5.5f, 11.0f, 11.0f, 1.2f);
        g.drawLine (hoverPlotPos.x - 3.0f, hoverPlotPos.y, hoverPlotPos.x + 3.0f, hoverPlotPos.y, 1.2f);
        g.drawLine (hoverPlotPos.x, hoverPlotPos.y - 3.0f, hoverPlotPos.x, hoverPlotPos.y + 3.0f, 1.2f);
    }
}

void ProEqVisual::drawFloatingHud (juce::Graphics& g) const
{
    const auto& t = Theme::p();
    if (selectedBand < 0 || selectedBand >= omx::kEqBands || ! fx.eqUsed[(size_t) selectedBand].load())
    {
        // Hint only on an empty graph; the help line under the panel covers the rest.
        for (const auto& used : fx.eqUsed)
            if (used.load())
                return;
        const auto hint = hudRect.withSizeKeepingCentre (330.0f, 24.0f);
        g.setColour (t.well.withAlpha (0.78f));
        g.fillRoundedRectangle (hint, 12.0f);
        g.setColour (t.line.withAlpha (0.8f));
        g.drawRoundedRectangle (hint.reduced (0.5f), 12.0f, 1.0f);
        g.setFont (Theme::ui (10.5f));
        g.setColour (t.textFaint);
        g.drawText ("Double-click the graph or click + Band to add a band", hint, juce::Justification::centred);
        return;
    }

    const size_t sb = (size_t) selectedBand;
    const auto col = bandPaletteColour (selectedBand);
    const bool bOn = fx.eqBandOn[sb].load();
    const bool solo = (fx.eqSoloBand.load() == selectedBand);
    const auto sh = (omx::EqShape) fx.eqShape[sb].load();
    const auto sl = (omx::EqSlope) fx.eqSlope[sb].load();
    const auto pl = (omx::EqPlacement) fx.eqPlacement[sb].load();
    const bool gainUsed = omx::eqShapeUsesGain (sh);
    const bool slopeUsed = omx::eqShapeUsesSlope (sh);
    const float db = fx.eqDb[sb].load();
    const float hz = fx.eqHz[sb].load();
    const float q  = fx.eqQ[sb].load();
    const float dynR = fx.eqDynRangeDb[sb].load();
    const bool dynAuto = fx.eqDynAuto[sb].load();

    // Dark glass floating capsule
    g.setColour (t.panel.withAlpha (0.94f));
    g.fillRoundedRectangle (hudRect, 8.0f);
    g.setColour (col.withAlpha (0.55f));
    g.drawRoundedRectangle (hudRect.reduced (0.5f), 8.0f, 1.1f);

    auto drawPill = [&] (juce::Rectangle<float> r, HitZone z, bool enabled = true)
    {
        const bool hot = (hoveredZone == z);
        g.setColour (hot && enabled ? t.raised : t.well.withAlpha (enabled ? 0.72f : 0.35f));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (t.line.withAlpha (enabled ? 0.85f : 0.35f));
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 0.9f);
    };

    // Bypass & band badge
    drawPill (hzZones.bypass, HitZone::HudBypass);
    drawPowerIcon (g, hzZones.bypass, bOn ? col : t.textFaint);

    g.setColour (bOn ? col : t.raised);
    g.fillRoundedRectangle (hzZones.badge.reduced (1.0f), 4.0f);
    g.setFont (Theme::ui (10.5f, true));
    g.setColour (bOn ? juce::Colour (0xff121216) : t.textDim);
    g.drawText (omx::eqBandShortName (selectedBand), hzZones.badge, juce::Justification::centred);

    // Shape, Slope, Stereo dropdown pills
    drawPill (hzZones.shape, HitZone::HudShape);
    {
        auto r = hzZones.shape.reduced (4.0f, 2.0f);
        drawShapeGlyph (g, r.removeFromLeft (18.0f), sh, col);
        r.removeFromLeft (4.0f);
        g.setFont (Theme::ui (10.5f, true));
        g.setColour (t.text);
        g.drawText (omx::eqShapeShortName (sh), r, juce::Justification::centredLeft, true);
    }

    drawPill (hzZones.slope, HitZone::HudSlope, slopeUsed);
    g.setFont (Theme::mono (10.0f));
    g.setColour (slopeUsed ? t.textDim : t.textFaint);
    g.drawText (slopeUsed ? omx::eqSlopeShortName (sl) : "--", hzZones.slope, juce::Justification::centred);

    drawPill (hzZones.stereo, HitZone::HudStereo);
    g.setFont (Theme::ui (10.0f, true));
    g.setColour (pl == omx::EqPlacement::Stereo ? t.textDim : col);
    g.drawText (omx::eqPlacementTiny (pl), hzZones.stereo, juce::Justification::centred);

    // Gain, Freq, Q, Dyn numeric pills
    auto drawVal = [&] (juce::Rectangle<float> r, HitZone z, const char* lbl, const juce::String& val, bool enabled, juce::Colour valCol)
    {
        drawPill (r, z, enabled);
        auto top = r.removeFromTop (10.0f);
        g.setFont (Theme::ui (8.0f, true));
        g.setColour (t.textFaint);
        g.drawText (lbl, top, juce::Justification::centred);
        g.setFont (Theme::mono (10.5f));
        g.setColour (enabled ? valCol : t.textFaint);
        g.drawText (val, r.translated (0.0f, -1.0f), juce::Justification::centred, true);
    };

    drawVal (hzZones.gain, HitZone::HudGain, "GAIN", gainUsed ? (formatSigned (db) + " dB") : "--",
             gainUsed, std::abs (db) >= 0.05f ? col : t.text);
    drawVal (hzZones.freq, HitZone::HudFreq, "FREQ", formatHzCompact (hz), true, t.text);
    drawVal (hzZones.q,    HitZone::HudQ,    "Q",    juce::String (q, 2), true, t.textDim);

    const bool hasDyn = gainUsed && std::abs (dynR) >= 0.05f;
    drawVal (hzZones.dynRange, HitZone::HudDynRange, "DYN",
             ! gainUsed ? "--" : (hasDyn ? (formatSigned (dynR) + " dB") : "OFF"),
             gainUsed, hasDyn ? col : t.textFaint);

    drawPill (hzZones.dynAuto, HitZone::HudDynAuto, gainUsed);
    g.setFont (Theme::ui (9.0f, true));
    g.setColour (! gainUsed ? t.textFaint : (dynAuto ? t.accent : t.textDim));
    g.drawText (dynAuto ? "A" : "M", hzZones.dynAuto, juce::Justification::centred);

    // Solo Headphones & Delete
    drawPill (hzZones.solo, HitZone::HudSolo);
    if (solo)
    {
        g.setColour (t.accent.withAlpha (0.28f));
        g.fillRoundedRectangle (hzZones.solo, 4.0f);
    }
    drawHeadphoneIcon (g, hzZones.solo, solo ? t.accent : t.textDim);

    drawPill (hzZones.del, HitZone::HudDelete);
    {
        g.setColour (hoveredZone == HitZone::HudDelete ? t.meterHigh : t.textDim);
        const float cx = hzZones.del.getCentreX(), cy = hzZones.del.getCentreY();
        g.drawLine (cx - 4.0f, cy - 4.0f, cx + 4.0f, cy + 4.0f, 1.5f);
        g.drawLine (cx + 4.0f, cy - 4.0f, cx - 4.0f, cy + 4.0f, 1.5f);
    }
}

void ProEqVisual::drawPianoRoll (juce::Graphics& g) const
{
    if (pianoRect.isEmpty())
        return;
    const auto& t = Theme::p();
    g.setColour (t.well);
    g.fillRoundedRectangle (pianoRect, 3.0f);

    g.saveState();
    g.reduceClipRegion (pianoRect.toNearestInt());
    for (int midi = 12; midi <= 126; ++midi)
    {
        const float hzLow  = 440.0f * std::pow (2.0f, ((float) midi - 0.5f - 69.0f) / 12.0f);
        const float hzHigh = 440.0f * std::pow (2.0f, ((float) midi + 0.5f - 69.0f) / 12.0f);
        if (hzHigh < kFMin || hzLow > kFMax) continue;
        const float x0 = freqToX (std::max (kFMin, hzLow));
        const float x1 = freqToX (std::min (kFMax, hzHigh));
        const bool black = isBlackPianoKey (midi);
        g.setColour (black ? juce::Colour (0xff15151a) : juce::Colour (0xffdcdce2).withAlpha (t.dark ? 0.75f : 0.92f));
        g.fillRect (x0, pianoRect.getY(), std::max (1.0f, x1 - x0 - 0.4f), black ? pianoRect.getHeight() * 0.62f : pianoRect.getHeight());
        if (midi % 12 == 0)
        {
            g.setColour (t.textFaint.withAlpha (0.85f));
            g.fillRect (x0, pianoRect.getY(), 1.0f, pianoRect.getHeight());
        }
    }
    g.restoreState();
    g.setColour (t.line);
    g.drawRoundedRectangle (pianoRect.reduced (0.5f), 3.0f, 1.0f);
}

void ProEqVisual::drawBottomBar (juce::Graphics& g) const
{
    const auto& t = Theme::p();
    g.setColour (t.well.withAlpha (0.65f));
    g.fillRoundedRectangle (bottomBarRect, 5.0f);
    g.setColour (t.line);
    g.drawRoundedRectangle (bottomBarRect.reduced (0.5f), 5.0f, 1.0f);

    auto drawBtn = [&] (juce::Rectangle<float> r, HitZone z, const juce::String& label, bool active = false, bool enabled = true)
    {
        if (r.isEmpty()) return;
        const bool hot = (hoveredZone == z);
        g.setColour (! enabled ? t.well.withAlpha (0.35f)
                    : active   ? t.accent.withAlpha (t.dark ? 0.20f : 0.38f)
                    : hot      ? t.raised
                               : t.raised.withAlpha (0.45f));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (active ? t.accent : t.line);
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 0.9f);
        g.setFont (Theme::ui (10.0f, active));
        g.setColour (! enabled ? t.textFaint : (active ? (t.dark ? t.accent : t.text) : t.textDim));
        g.drawText (label, r, juce::Justification::centred, true);
    };

    drawBtn (barZones.add, HitZone::BarAdd, "+ Band");
    if (showFilters)
    {
        drawBtn (barZones.hpf, HitZone::BarHpf, "HPF", fx.hpfOn.load());
        drawBtn (barZones.lpf, HitZone::BarLpf, "LPF", fx.lpfOn.load());
    }

    // Active band quick-select dots
    for (int b = 0; b < omx::kEqBands; ++b)
    {
        const auto r = barZones.bandPills[(size_t) b];
        if (r.isEmpty()) continue;
        const auto col = bandPaletteColour (b);
        const bool sel = (b == selectedBand);
        const bool hot = (hoveredPillBand == b);
        const bool bOn = fx.eqBandOn[(size_t) b].load();
        g.setColour (sel ? col : (hot ? col.withAlpha (0.45f) : t.raised.withAlpha (0.6f)));
        g.fillRoundedRectangle (r, 3.5f);
        g.setColour (bOn ? col : t.line);
        g.drawRoundedRectangle (r.reduced (0.5f), 3.5f, 1.0f);
        g.setFont (Theme::ui (9.5f, true));
        g.setColour (sel ? juce::Colour (0xff121216) : (bOn ? t.text : t.textFaint));
        g.drawText (omx::eqBandShortName (b), r, juce::Justification::centred);
    }

    drawBtn (barZones.presets, HitZone::BarPresets, "Factory");   // built-in; the header's Presets holds saved ones
    drawBtn (barZones.ab,      HitZone::BarAB, activeSlotB ? "A / [B]" : "[A] / B", true);
    drawBtn (barZones.abCopy,  HitZone::BarABCopy, activeSlotB ? "B>A" : "A>B");
    drawBtn (barZones.undo,    HitZone::BarUndo, "<", false, ! undoStack.empty());
    drawBtn (barZones.redo,    HitZone::BarRedo, ">", false, ! redoStack.empty());
    drawBtn (barZones.reset,   HitZone::BarReset, "Reset");

    drawBtn (barZones.analyzer,  HitZone::BarAnalyzer, frozenRta ? "Analyzer*" : "Analyzer", frozenRta || collisionTargetId >= 0);
    const auto ch = (omx::EqCharacter) fx.eqCharacter.load();
    drawBtn (barZones.character, HitZone::BarChar, omx::eqCharacterName (ch), ch != omx::EqCharacter::Clean);
    drawBtn (barZones.autoGain,  HitZone::BarAutoGain, "Auto", fx.eqAutoGain.load());

    const float outDb = fx.eqOutputGainDb.load();
    drawBtn (barZones.outGain, HitZone::BarOutGain,
             "Out " + formatSigned (outDb), std::abs (outDb) >= 0.05f);

    const auto plusMinus = juce::String::fromUTF8 ("\xc2\xb1");
    drawBtn (barZones.range, HitZone::BarRange, plusMinus + juce::String (juce::roundToInt (activeRangeMaxDb())) + " dB");
}

void ProEqVisual::drawHoverTag (juce::Graphics& g) const
{
    if (draggingNode != kNone)
    {
        const auto pt = nodePos (draggingNode);
        juce::String readout;
        if (draggingNode == kHpfNode)      readout = "HPF  " + formatHzCompact (fx.hpfHz.load());
        else if (draggingNode == kLpfNode) readout = "LPF  " + formatHzCompact (fx.lpfHz.load());
        else
        {
            const size_t sb = (size_t) draggingNode;
            const auto sh = (omx::EqShape) fx.eqShape[sb].load();
            const float f = fx.eqHz[sb].load();
            readout = formatHzCompact (f) + " (" + formatNoteName (f) + ")  ";
            if (dragTarget == DragTarget::NodeDynRing)
                readout += "Dyn " + formatSigned (fx.eqDynRangeDb[sb].load()) + " dB";
            else if (omx::eqShapeUsesGain (sh))
                readout += formatSigned (fx.eqDb[sb].load()) + " dB";
            else
                readout += "Q " + juce::String (fx.eqQ[sb].load(), 2);
        }

        const auto& t = Theme::p();
        const auto font = Theme::mono (10.5f);
        const float w = (float) juce::GlyphArrangement::getStringWidthInt (font, readout) + 14.0f;
        float tx = std::clamp (pt.x - w * 0.5f, plot.getX() + 4.0f, plot.getRight() - w - 4.0f);
        float ty = pt.y - 34.0f;
        if (ty < plot.getY() + 4.0f) ty = pt.y + 18.0f;
        const juce::Rectangle<float> tag (tx, ty, w, 20.0f);
        g.setColour (t.panel.withAlpha (0.94f));
        g.fillRoundedRectangle (tag, 4.0f);
        g.setColour (t.accent);
        g.drawRoundedRectangle (tag.reduced (0.5f), 4.0f, 1.0f);
        g.setFont (font);
        g.setColour (t.text);
        g.drawText (readout, tag, juce::Justification::centred);
        return;
    }

    if (mouseInsidePlot && hoveredNode == kNone && hoveredZone == HitZone::None)
    {
        const auto& t = Theme::p();
        const float hz = xToFreq (hoverPlotPos.x);
        const float db = yToDb (hoverPlotPos.y);
        const juce::String txt = formatHzCompact (hz) + " (" + formatNoteName (hz) + ")  " + formatSigned (db) + " dB";
        const auto font = Theme::mono (9.5f);
        const float w = (float) juce::GlyphArrangement::getStringWidthInt (font, txt) + 12.0f;
        const juce::Rectangle<float> corner (plot.getRight() - w - 4.0f, plot.getY() + 4.0f, w, 17.0f);
        g.setColour (t.well.withAlpha (0.80f));
        g.fillRoundedRectangle (corner, 3.5f);
        g.setFont (font);
        g.setColour (t.textDim);
        g.drawText (txt, corner, juce::Justification::centred);
    }
}

void ProEqVisual::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto frame = getLocalBounds().toFloat().withBottom (bottomBarRect.getY() - 4.0f);
    {
        const Theme::ScopedDarkPalette dark;
        g.setColour (t.meterWell);
        g.fillRoundedRectangle (frame, Theme::controlRadius);
        g.setColour (t.line);
        g.drawRoundedRectangle (frame.reduced (0.5f), Theme::controlRadius, 1.0f);

        if (plot.getWidth() >= 40.0f && plot.getHeight() >= 40.0f)
        {
            drawGrid (g);
            g.saveState();
            g.reduceClipRegion (plot.toNearestInt());
            drawSpectrum (g);
            drawEqCurves (g);
            g.restoreState();

            drawNodes (g);
            drawFloatingHud (g);
            drawHoverTag (g);
        }

        drawPianoRoll (g);
    }
    drawBottomBar (g);
}
