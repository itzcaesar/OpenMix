#pragma once

#include <JuceHeader.h>
#include "dsp/Biquad.h"
#include "dsp/Reverb.h"

// Shared state between the pad UI (message thread) and the DSP (audio thread).
struct VoicePadParams
{
    enum Mode { Voice = 0, Pan = 1, Color = 2, Space = 3, Binaural = 4 };
    static constexpr int numModes = 5;
    static constexpr int numSnapshots = 4;

    struct Snapshot
    {
        std::atomic<bool> saved { false };
        std::atomic<int>  mode  { Voice };
        std::array<std::atomic<float>, numModes> x {};
        std::array<std::atomic<float>, numModes> y {};

        Snapshot()
        {
            for (int m = 0; m < numModes; ++m)
            {
                x[(size_t) m].store (0.0f);
                y[(size_t) m].store (-1.0f);
            }
        }
    };

    VoicePadParams()
    {
        for (int i = 0; i < numModes; ++i)
        {
            modeX[(size_t) i].store (0.0f);
            modeY[(size_t) i].store (-1.0f);
            glideStartX[(size_t) i].store (0.0f);
            glideStartY[(size_t) i].store (-1.0f);
            glideTargetX[(size_t) i].store (0.0f);
            glideTargetY[(size_t) i].store (-1.0f);
        }
    }

    std::atomic<float> x { 0.0f };   // active mode's X (-1 .. +1)
    std::atomic<float> y { -1.0f };  // active mode's Y (-1 .. +1)
    std::atomic<int>   mode { Voice };

    // Saved per-mode circle coordinates so switching between Voice / Pan / Color / Space
    // preserves each mode's own position rather than dragging the previous mode's circle along.
    std::array<std::atomic<float>, numModes> modeX;
    std::array<std::atomic<float>, numModes> modeY;

    // 4 snapshot slots + smooth glide automation across all 4 modes.
    std::array<Snapshot, numSnapshots> snapshots;
    std::atomic<float> glideSec { 0.5f };      // 0..10 s
    std::atomic<int>   activeSnapshot { -1 };
    std::atomic<bool>  gliding { false };
    std::atomic<float> glideProgress { 0.0f };
    std::atomic<float> glideDuration { 0.0f };
    std::array<std::atomic<float>, numModes> glideStartX;
    std::array<std::atomic<float>, numModes> glideStartY;
    std::array<std::atomic<float>, numModes> glideTargetX;
    std::array<std::atomic<float>, numModes> glideTargetY;

    void cancelGlide() noexcept
    {
        gliding.store (false, std::memory_order_release);
    }

    void setModeAndSync (int newMode) noexcept
    {
        const int next = juce::jlimit (0, numModes - 1, newMode);
        const int cur = juce::jlimit (0, numModes - 1, mode.load());
        if (! gliding.load (std::memory_order_relaxed))
        {
            modeX[(size_t) cur].store (x.load());
            modeY[(size_t) cur].store (y.load());
        }
        x.store (modeX[(size_t) next].load());
        y.store (modeY[(size_t) next].load());
        mode.store (next);
    }

    void setPosition (float nx, float ny) noexcept
    {
        cancelGlide();
        const float cx = juce::jlimit (-1.0f, 1.0f, nx);
        const float cy = juce::jlimit (-1.0f, 1.0f, ny);
        const int cur = juce::jlimit (0, numModes - 1, mode.load());
        modeX[(size_t) cur].store (cx);
        modeY[(size_t) cur].store (cy);
        x.store (cx);
        y.store (cy);
    }

    void setModePosition (int m, float nx, float ny) noexcept
    {
        if (! juce::isPositiveAndBelow (m, numModes))
            return;
        cancelGlide();
        const float cx = juce::jlimit (-1.0f, 1.0f, nx);
        const float cy = juce::jlimit (-1.0f, 1.0f, ny);
        modeX[(size_t) m].store (cx);
        modeY[(size_t) m].store (cy);
        if (m == mode.load())
        {
            x.store (cx);
            y.store (cy);
        }
    }

    void saveSnapshot (int index) noexcept
    {
        if (! juce::isPositiveAndBelow (index, numSnapshots))
            return;
        const int cur = juce::jlimit (0, numModes - 1, mode.load());
        modeX[(size_t) cur].store (x.load());
        modeY[(size_t) cur].store (y.load());
        auto& snap = snapshots[(size_t) index];
        snap.mode.store (cur);
        for (int m = 0; m < numModes; ++m)
        {
            snap.x[(size_t) m].store (modeX[(size_t) m].load());
            snap.y[(size_t) m].store (modeY[(size_t) m].load());
        }
        snap.saved.store (true);
        activeSnapshot.store (index);
    }

    void clearSnapshot (int index) noexcept
    {
        if (! juce::isPositiveAndBelow (index, numSnapshots))
            return;
        auto& snap = snapshots[(size_t) index];
        snap.saved.store (false);
        snap.mode.store (Voice);
        for (int m = 0; m < numModes; ++m)
        {
            snap.x[(size_t) m].store (0.0f);
            snap.y[(size_t) m].store (-1.0f);
        }
        if (activeSnapshot.load() == index)
            activeSnapshot.store (-1);
    }

    bool triggerSnapshot (int index) noexcept
    {
        if (! juce::isPositiveAndBelow (index, numSnapshots))
            return false;
        const auto& snap = snapshots[(size_t) index];
        if (! snap.saved.load())
            return false;

        cancelGlide();
        const float dur = juce::jlimit (0.0f, 10.0f, glideSec.load());
        activeSnapshot.store (index);

        if (dur <= 0.005f)
        {
            for (int m = 0; m < numModes; ++m)
            {
                modeX[(size_t) m].store (snap.x[(size_t) m].load());
                modeY[(size_t) m].store (snap.y[(size_t) m].load());
            }
            const int cur = juce::jlimit (0, numModes - 1, mode.load());
            x.store (modeX[(size_t) cur].load());
            y.store (modeY[(size_t) cur].load());
            return true;
        }

        for (int m = 0; m < numModes; ++m)
        {
            glideStartX[(size_t) m].store (modeX[(size_t) m].load());
            glideStartY[(size_t) m].store (modeY[(size_t) m].load());
            glideTargetX[(size_t) m].store (snap.x[(size_t) m].load());
            glideTargetY[(size_t) m].store (snap.y[(size_t) m].load());
        }
        glideDuration.store (dur);
        glideProgress.store (0.0f);
        gliding.store (true, std::memory_order_release);
        return true;
    }

    void advanceGlide (double dtSeconds) noexcept
    {
        if (! gliding.load (std::memory_order_acquire))
            return;
        const float dur = glideDuration.load();
        if (dur <= 1.0e-5f || dtSeconds <= 0.0)
        {
            for (int m = 0; m < numModes; ++m)
            {
                modeX[(size_t) m].store (glideTargetX[(size_t) m].load());
                modeY[(size_t) m].store (glideTargetY[(size_t) m].load());
            }
            const int cur = juce::jlimit (0, numModes - 1, mode.load());
            x.store (modeX[(size_t) cur].load());
            y.store (modeY[(size_t) cur].load());
            gliding.store (false, std::memory_order_release);
            return;
        }

        const float nextP = juce::jlimit (0.0f, 1.0f, glideProgress.load() + (float) (dtSeconds / (double) dur));
        glideProgress.store (nextP);
        const float eased = nextP * nextP * (3.0f - 2.0f * nextP);
        for (int m = 0; m < numModes; ++m)
        {
            const float sx = glideStartX[(size_t) m].load();
            const float sy = glideStartY[(size_t) m].load();
            const float tx = glideTargetX[(size_t) m].load();
            const float ty = glideTargetY[(size_t) m].load();
            modeX[(size_t) m].store (sx + eased * (tx - sx));
            modeY[(size_t) m].store (sy + eased * (ty - sy));
        }
        const int cur = juce::jlimit (0, numModes - 1, mode.load());
        x.store (modeX[(size_t) cur].load());
        y.store (modeY[(size_t) cur].load());
        if (nextP >= 1.0f)
            gliding.store (false, std::memory_order_release);
    }

    bool isModeActive (int m) const noexcept
    {
        if (! juce::isPositiveAndBelow (m, numModes))
            return false;
        return std::abs (modeX[(size_t) m].load()) > 1.0e-3f
            || modeY[(size_t) m].load() > -1.0f + 1.0e-3f;
    }

    void reset() noexcept
    {
        cancelGlide();
        for (int i = 0; i < numModes; ++i)
        {
            modeX[(size_t) i].store (0.0f);
            modeY[(size_t) i].store (-1.0f);
        }
        x.store (0.0f);
        y.store (-1.0f);
        mode.store (Voice);
        activeSnapshot.store (-1);
    }

    void resetAllSnapshots() noexcept
    {
        for (int s = 0; s < numSnapshots; ++s)
            clearSnapshot (s);
    }
};

// All five modules run persistently in series (Voice -> Color -> Space -> Pan -> Binaural) using each
// module's saved (modeX, modeY); switching tabs only changes which pad the UI edits.
// Voice mode:    X = tone tilt (Lo <-> Hi: 80 Hz +/-18 dB, 1 kHz -/+12 dB).
//                Y lower half = brightness (10 kHz 0..+12 dB); upper half = low-passed echo (20..40 ms, up to 0.45 mix).
// Pan mode:      X = constant-power pan, Y = stereo width (100% .. 200%).
// Color mode:    the four corners are voice characters (warm, bright, radio, close mic);
//                the puck blends between them (transparent at home).
// Space mode:    X = pan, Y = distance: inverse-distance level, air absorption, short reflections and a
//                room tail whose share grows with distance (direct-to-reverb ratio falls; transparent at home).
// Binaural mode: 5.1/7.1 virtual surround stage (Front LCR at bottom, Side Ls/Rs at middle, Rear Lrs/Rrs at top)
//                with spherical-head ITD, head-shadow ILD, front/rear pinna concha cues, and a sparse pinna +
//                early-reflection stage run as direct taps (transparent at home).
class VoicePadProcessor
{
public:
    explicit VoicePadProcessor (VoicePadParams& p) : params (p) {}

    void prepare (double sampleRate, int maxBlockSize);
    void reset() noexcept;   // clears filter + echo state (audio thread safe, no allocation)
    void process (juce::AudioBuffer<float>& stereo, int numSamples) noexcept;

private:
    void updateVoiceFilters (float x, float y01) noexcept;
    void updateColorFilters (float x, float y01) noexcept;
    void updateSpaceFilter (float y01) noexcept;
    void updateBinauralFilters (float lat, float fbk) noexcept;
    void processBinauralStage (float* l, float* r, int numSamples) noexcept;

    VoicePadParams& params;
    double fs = 48000.0;

    // Voice module state
    juce::SmoothedValue<float> smVoiceX, smVoiceY;
    float lastVoiceX = 99.0f, lastVoiceY = 99.0f;
    Biquad voiceLow, voiceMid, voiceHigh;
    std::vector<float> voiceEchoBuf;
    int voiceWritePos = 0;
    float voiceEchoLp = 0.0f;
    int voiceEchoCurDelay = 0;
    int voiceEchoSlewTick = 0;

    // Color module state
    juce::SmoothedValue<float> smColorX, smColorY, smColorMix;
    float lastColorX = 99.0f, lastColorY = 99.0f;
    Biquad colorLow, colorMid, colorPres, colorHigh;

    // Space module state
    juce::SmoothedValue<float> smSpaceX, smSpaceY, smSpaceMix;
    float lastSpaceY = 99.0f;
    Biquad spaceDark;
    std::vector<float> spaceDelayL, spaceDelayR;
    int spaceWritePos = 0;
    omx::Reverb spaceVerb;
    bool spaceVerbRunning = false;

    // Pan module state
    juce::SmoothedValue<float> smPanX, smPanY;

    // Binaural 5.1/7.1 surround + HRTF convolution state
    juce::SmoothedValue<float> smBinX, smBinY, smBinMix;
    float lastBinLat = 99.0f, lastBinFbk = 99.0f;
    Biquad binShadowL, binShadowR, binPinnaNotch, binPinnaRim;
    std::vector<float> binDelayBuf;
    int binWritePos = 0;
    juce::AudioBuffer<float> binConvBuf;
    // Pinna + early-reflection stage: a few delayed taps, the reflections through a 1-pole low-pass.
    struct BinTap { int delay; float gainL, gainR; bool room; };
    std::array<BinTap, 11> binTaps {};
    int binNumTaps = 0;
    std::vector<float> binStageL, binStageR;
    int binStagePos = 0;
    float binRoomCoeff = 0.0f, binRoomLpL = 0.0f, binRoomLpR = 0.0f;
    // ITD/ILD for the last lateral position (they only change while the puck moves).
    float binCacheLat = 99.0f, binAbsSin = 0.0f, binItd = 0.0f, binIldL = 1.0f, binIldR = 1.0f;
};

class VoicePadComponent : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    static constexpr int preferredWidth  = 324;
    static constexpr int preferredHeight = 420;
    static constexpr int headerHeight    = 70;   // kept for compatibility if referenced

    VoicePadComponent (VoicePadParams& p, const juce::String& ownerName);
    ~VoicePadComponent() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { repaint(); }
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost (FocusChangeType) override   { repaint(); }

    void refreshFromParams();

    // Shows the Presets button when set; called with the button to anchor a menu on.
    std::function<void (juce::Component& anchor)> onPresets;

private:
    juce::Rectangle<float> padArea() const;
    juce::Rectangle<float> travelArea() const;
    void setFromMouse (juce::Point<float>);
    void nudge (float dx, float dy);
    void setMode (int m);
    void handleSnapshotClick (int idx, bool forceSave);
    void showSnapshotMenu (int idx);
    void showCustomAxisPopup (bool isYAxis);
    void showCustomGlidePopup();
    void timerCallback() override;
    juce::String readout() const;
    std::pair<juce::String, juce::String> readoutLabels() const;
    std::pair<juce::String, juce::String> readoutValues() const;

    VoicePadParams& params;
    juce::String ownerTitle;
    juce::TextButton voiceButton { "Voice" }, panButton { "Pan" }, colorButton { "Color" },
                     spaceButton { "Space" }, binauralButton { "3D 7.1" };
    juce::TextButton resetModeButton { "Reset" }, resetAllButton { "Reset all" }, presetsButton { "Presets" };
    std::array<juce::TextButton, VoicePadParams::numSnapshots> snapButtons;
    juce::ComboBox glideBox;
    juce::Rectangle<int> titleRowArea, padBoundsArea, readoutRowArea, snapshotRowArea;
    bool dragging = false;
    bool wasGliding = false;
    float lastTimerX = 0.0f, lastTimerY = -1.0f;
    int lastTimerMode = 0, lastTimerSnap = -1;
};
