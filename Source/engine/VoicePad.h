#pragma once

#include <JuceHeader.h>
#include "dsp/Biquad.h"

// Shared state between the pad UI (message thread) and the DSP (audio thread).
struct VoicePadParams
{
    enum Mode { Voice = 0, Pan = 1, Color = 2, Space = 3 };
    static constexpr int numModes = 4;

    VoicePadParams()
    {
        for (int i = 0; i < numModes; ++i)
        {
            modeX[(size_t) i].store (0.0f);
            modeY[(size_t) i].store (-1.0f);
        }
    }

    std::atomic<float> x { 0.0f };   // active mode's X (-1 .. +1)
    std::atomic<float> y { -1.0f };  // active mode's Y (-1 .. +1)
    std::atomic<int>   mode { Voice };

    // Saved per-mode circle coordinates so switching between Voice / Pan / Color / Space
    // preserves each mode's own position rather than dragging the previous mode's circle along.
    std::array<std::atomic<float>, numModes> modeX;
    std::array<std::atomic<float>, numModes> modeY;

    void setModeAndSync (int newMode) noexcept
    {
        const int next = juce::jlimit (0, numModes - 1, newMode);
        const int cur = juce::jlimit (0, numModes - 1, mode.load());
        modeX[(size_t) cur].store (x.load());
        modeY[(size_t) cur].store (y.load());
        x.store (modeX[(size_t) next].load());
        y.store (modeY[(size_t) next].load());
        mode.store (next);
    }

    void setPosition (float nx, float ny) noexcept
    {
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

    bool isModeActive (int m) const noexcept
    {
        if (! juce::isPositiveAndBelow (m, numModes))
            return false;
        return std::abs (modeX[(size_t) m].load()) > 1.0e-3f
            || modeY[(size_t) m].load() > -1.0f + 1.0e-3f;
    }

    void reset() noexcept
    {
        for (int i = 0; i < numModes; ++i)
        {
            modeX[(size_t) i].store (0.0f);
            modeY[(size_t) i].store (-1.0f);
        }
        x.store (0.0f);
        y.store (-1.0f);
        mode.store (Voice);
    }
};

// All four modules run persistently in series (Voice -> Color -> Space -> Pan) using each
// module's saved (modeX, modeY); switching tabs only changes which pad the UI edits.
// Voice mode: X = tone tilt (Lo <-> Hi: 80 Hz +/-18 dB, 1 kHz -/+12 dB).
//             Y lower half = brightness (10 kHz 0..+12 dB); upper half = low-passed echo (20..40 ms, up to 0.45 mix).
// Pan mode:   X = constant-power pan,     Y = stereo width (100% .. 200%).
// Color mode: the four corners are voice characters (warm, bright, radio, close mic);
//             the puck blends between them (transparent at home).
// Space mode: X = pan, Y = distance (quieter, darker, more short room reflections; transparent at home).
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

    // Pan module state
    juce::SmoothedValue<float> smPanX, smPanY;
};

class VoicePadComponent : public juce::Component, public juce::SettableTooltipClient
{
public:
    static constexpr int preferredWidth  = 324;
    static constexpr int preferredHeight = 376;
    static constexpr int headerHeight    = 70;   // kept for compatibility if referenced

    VoicePadComponent (VoicePadParams& p, const juce::String& ownerName);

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

private:
    juce::Rectangle<float> padArea() const;
    juce::Rectangle<float> travelArea() const;
    void setFromMouse (juce::Point<float>);
    void nudge (float dx, float dy);
    void setMode (int m);
    juce::String readout() const;
    std::pair<juce::String, juce::String> readoutLabels() const;
    std::pair<juce::String, juce::String> readoutValues() const;

    VoicePadParams& params;
    juce::String ownerTitle;
    juce::TextButton voiceButton { "Voice" }, panButton { "Pan" }, colorButton { "Color" }, spaceButton { "Space" };
    juce::TextButton resetModeButton { "Reset" }, resetAllButton { "Reset all" };
    juce::Rectangle<int> titleRowArea, padBoundsArea, readoutRowArea;
    bool dragging = false;
};
