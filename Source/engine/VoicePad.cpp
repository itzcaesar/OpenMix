#include "engine/VoicePad.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

//==============================================================================
// DSP

static float toUnitY (float y) noexcept
{
    return juce::jlimit (0.0f, 1.0f, (y + 1.0f) * 0.5f);
}

void VoicePadProcessor::prepare (double sampleRate, int)
{
    fs = sampleRate;

    const float vx = params.modeX[VoicePadParams::Voice].load();
    const float vy01 = toUnitY (params.modeY[VoicePadParams::Voice].load());
    smVoiceX.reset (sampleRate, 0.05);
    smVoiceY.reset (sampleRate, 0.05);
    smVoiceX.setCurrentAndTargetValue (vx);
    smVoiceY.setCurrentAndTargetValue (vy01);
    voiceLow.reset(); voiceMid.reset(); voiceHigh.reset();
    lastVoiceX = lastVoiceY = 99.0f;

    const auto voiceMaxDelay = (size_t) std::max (1.0, sampleRate * 0.25);
    voiceEchoBuf.assign (voiceMaxDelay, 0.0f);
    voiceWritePos = 0;
    voiceEchoLp = 0.0f;
    voiceEchoSlewTick = 0;
    voiceEchoCurDelay = (vy01 > 0.5f && voiceMaxDelay > 1)
                      ? juce::jlimit (0, (int) voiceMaxDelay - 1, (int) (sampleRate * (vy01 * 0.04f)))
                      : 0;

    const float cx = params.modeX[VoicePadParams::Color].load();
    const float cy01 = toUnitY (params.modeY[VoicePadParams::Color].load());
    smColorX.reset (sampleRate, 0.05);
    smColorY.reset (sampleRate, 0.05);
    smColorMix.reset (sampleRate, 0.05);
    smColorX.setCurrentAndTargetValue (cx);
    smColorY.setCurrentAndTargetValue (cy01);
    smColorMix.setCurrentAndTargetValue (params.isModeActive (VoicePadParams::Color) ? 1.0f : 0.0f);
    colorLow.reset(); colorMid.reset(); colorPres.reset(); colorHigh.reset();
    lastColorX = lastColorY = 99.0f;

    const float sx = params.modeX[VoicePadParams::Space].load();
    const float sy01 = toUnitY (params.modeY[VoicePadParams::Space].load());
    smSpaceX.reset (sampleRate, 0.05);
    smSpaceY.reset (sampleRate, 0.05);
    smSpaceMix.reset (sampleRate, 0.05);
    smSpaceX.setCurrentAndTargetValue (sx);
    smSpaceY.setCurrentAndTargetValue (sy01);
    smSpaceMix.setCurrentAndTargetValue (params.isModeActive (VoicePadParams::Space) ? 1.0f : 0.0f);
    spaceDark.reset();
    lastSpaceY = 99.0f;
    const auto spaceMaxDelay = (size_t) std::max (1.0, sampleRate * 0.1);
    spaceDelayL.assign (spaceMaxDelay, 0.0f);
    spaceDelayR.assign (spaceMaxDelay, 0.0f);
    spaceWritePos = 0;

    smPanX.reset (sampleRate, 0.05);
    smPanY.reset (sampleRate, 0.05);
    smPanX.setCurrentAndTargetValue (params.modeX[VoicePadParams::Pan].load());
    smPanY.setCurrentAndTargetValue (toUnitY (params.modeY[VoicePadParams::Pan].load()));
}

void VoicePadProcessor::reset() noexcept
{
    voiceLow.reset(); voiceMid.reset(); voiceHigh.reset();
    std::fill (voiceEchoBuf.begin(), voiceEchoBuf.end(), 0.0f);
    voiceWritePos = 0;
    voiceEchoLp = 0.0f;
    voiceEchoCurDelay = 0;
    voiceEchoSlewTick = 0;

    colorLow.reset(); colorMid.reset(); colorPres.reset(); colorHigh.reset();
    spaceDark.reset();
    std::fill (spaceDelayL.begin(), spaceDelayL.end(), 0.0f);
    std::fill (spaceDelayR.begin(), spaceDelayR.end(), 0.0f);
    spaceWritePos = 0;
}

void VoicePadProcessor::updateVoiceFilters (float x, float y01) noexcept
{
    if (std::abs (x - lastVoiceX) < 1.0e-3f && std::abs (y01 - lastVoiceY) < 1.0e-3f)
        return;

    lastVoiceX = x; lastVoiceY = y01;
    // Voicemeeter Banana Voice Color Panel curves:
    // Color_x in [-0.5, +0.5], Color_y in [0.0, 1.0].
    const float vmX = juce::jlimit (-0.5f, 0.5f, x * 0.5f);
    const float vmY = juce::jlimit (0.0f, 1.0f, std::abs (y01));
    const bool atHome = (vmX == 0.0f && vmY == 0.0f);

    const float gain80  = atHome ? 0.0f : vmX * -36.0f;
    const float gain1k  = atHome ? 0.0f : vmX *  24.0f;
    const float gain10k = atHome ? 0.0f : (vmY < 0.5f ? vmY * 24.0f : 12.0f);

    voiceLow.setSymmetricPeak  (fs,    80.0, 0.70,  gain80);
    voiceMid.setSymmetricPeak  (fs,  1000.0, 0.75,  gain1k);
    voiceHigh.setSymmetricPeak (fs, 10000.0, 0.375, gain10k);
}

// Color: bilinear blend of four voice characters (gains in dB for low shelf 200 Hz,
// mid bell 1.5 kHz, presence bell 4 kHz, high shelf 8 kHz).
void VoicePadProcessor::updateColorFilters (float x, float y01) noexcept
{
    if (std::abs (x - lastColorX) < 1.0e-3f && std::abs (y01 - lastColorY) < 1.0e-3f)
        return;
    lastColorX = x; lastColorY = y01;

    struct Character { float low, mid, pres, high; };
    static constexpr Character warm   { 4.0f,  0.0f, -1.0f, -3.0f };   // bottom left
    static constexpr Character bright { -2.0f, 0.0f,  2.0f,  4.0f };   // bottom right
    static constexpr Character radio  { -12.0f, 5.0f, 0.0f, -12.0f };  // top left
    static constexpr Character close  { 3.0f,  0.0f,  3.0f,  2.0f };   // top right

    const float u = (x + 1.0f) * 0.5f, v = y01;
    const float wBL = (1 - u) * (1 - v), wBR = u * (1 - v), wTL = (1 - u) * v, wTR = u * v;
    auto mix = [&] (float Character::* f) { return wBL * warm.*f + wBR * bright.*f + wTL * radio.*f + wTR * close.*f; };

    colorLow.setLowShelf   (fs, 200.0,  mix (&Character::low));
    colorMid.setPeak       (fs, 1500.0, 0.8, mix (&Character::mid));
    colorPres.setPeak      (fs, 4000.0, 1.0, mix (&Character::pres));
    colorHigh.setHighShelf (fs, 8000.0, mix (&Character::high));
}

// Space: further away = darker (high shelf down to -8 dB at 4 kHz).
void VoicePadProcessor::updateSpaceFilter (float y01) noexcept
{
    if (std::abs (y01 - lastSpaceY) < 1.0e-3f)
        return;
    lastSpaceY = y01;
    spaceDark.setHighShelf (fs, 4000.0, -8.0 * y01);
}

void VoicePadProcessor::process (juce::AudioBuffer<float>& stereo, int numSamples) noexcept
{
    auto* L = stereo.getWritePointer (0);
    auto* R = stereo.getWritePointer (1);

    // 1. Voice (Voicemeeter Banana Voice Color Panel: 3-band EQ + low-passed slapback echo)
    smVoiceX.setTargetValue (params.modeX[VoicePadParams::Voice].load());
    smVoiceY.setTargetValue (toUnitY (params.modeY[VoicePadParams::Voice].load()));
    const bool voiceBypass = std::abs (smVoiceX.getCurrentValue()) < 1.0e-4f
                          && smVoiceY.getCurrentValue() < 1.0e-4f
                          && ! smVoiceX.isSmoothing() && ! smVoiceY.isSmoothing()
                          && voiceEchoCurDelay == 0;
    if (! voiceBypass && ! voiceEchoBuf.empty())
    {
        const auto delaySize = (int) voiceEchoBuf.size();
        for (int i = 0; i < numSamples; ++i)
        {
            const float x = smVoiceX.getNextValue();
            const float y01 = smVoiceY.getNextValue();

            if ((i & 31) == 0)
                updateVoiceFilters (x, y01);

            const float eqL = voiceHigh.process (voiceMid.process (voiceLow.process (L[i], 0), 0), 0);
            const float eqR = voiceHigh.process (voiceMid.process (voiceLow.process (R[i], 1), 1), 1);

            const bool echoOn = (y01 > 0.5f);
            const float wet = echoOn ? (y01 - 0.5f) * 0.9f : 0.0f;
            const int targetDelay = echoOn
                                  ? juce::jlimit (0, delaySize - 1, (int) (fs * (y01 * 0.04f)))
                                  : 0;

            const float mono = 0.5f * (eqL + eqR);
            voiceEchoLp = 0.5f * mono + 0.5f * voiceEchoLp;
            voiceEchoBuf[(size_t) voiceWritePos] = voiceEchoLp;

            const int readPos = (voiceWritePos - voiceEchoCurDelay + delaySize) % delaySize;
            const float delayed = voiceEchoBuf[(size_t) readPos];

            voiceWritePos = (voiceWritePos + 1) % delaySize;
            if ((voiceEchoSlewTick++ & 7) == 0)
            {
                if (voiceEchoCurDelay < targetDelay)      ++voiceEchoCurDelay;
                else if (voiceEchoCurDelay > targetDelay) --voiceEchoCurDelay;
            }

            L[i] = eqL + wet * delayed;
            R[i] = eqR + wet * delayed;
        }
    }
    else
    {
        smVoiceX.skip (numSamples);
        smVoiceY.skip (numSamples);
    }

    // 2. Color (4-corner voice character EQ; transparent when at home)
    smColorX.setTargetValue (params.modeX[VoicePadParams::Color].load());
    smColorY.setTargetValue (toUnitY (params.modeY[VoicePadParams::Color].load()));
    smColorMix.setTargetValue (params.isModeActive (VoicePadParams::Color) ? 1.0f : 0.0f);
    if (smColorMix.getCurrentValue() > 1.0e-5f || smColorMix.isSmoothing())
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const float x = smColorX.getNextValue();
            const float y01 = smColorY.getNextValue();
            const float mix = smColorMix.getNextValue();
            if ((i & 31) == 0)
                updateColorFilters (x, y01);

            const float eqL = colorHigh.process (colorPres.process (colorMid.process (colorLow.process (L[i], 0), 0), 0), 0);
            const float eqR = colorHigh.process (colorPres.process (colorMid.process (colorLow.process (R[i], 1), 1), 1), 1);
            L[i] += mix * (eqL - L[i]);
            R[i] += mix * (eqR - R[i]);
        }
    }
    else
    {
        smColorX.skip (numSamples);
        smColorY.skip (numSamples);
        smColorMix.skip (numSamples);
    }

    // 3. Space (pan + distance + short room reflections; transparent when at home)
    smSpaceX.setTargetValue (params.modeX[VoicePadParams::Space].load());
    smSpaceY.setTargetValue (toUnitY (params.modeY[VoicePadParams::Space].load()));
    smSpaceMix.setTargetValue (params.isModeActive (VoicePadParams::Space) ? 1.0f : 0.0f);
    if ((smSpaceMix.getCurrentValue() > 1.0e-5f || smSpaceMix.isSmoothing()) && ! spaceDelayL.empty())
    {
        const auto delaySize = (int) spaceDelayL.size();
        const int reflL = juce::jlimit (1, delaySize - 1, (int) (fs * 0.017));
        const int reflR = juce::jlimit (1, delaySize - 1, (int) (fs * 0.023));
        const bool panSteady = ! smSpaceX.isSmoothing();
        const float steadyTheta = (smSpaceX.getCurrentValue() + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        const float steadyGl = std::cos (steadyTheta) * juce::MathConstants<float>::sqrt2;
        const float steadyGr = std::sin (steadyTheta) * juce::MathConstants<float>::sqrt2;

        for (int i = 0; i < numSamples; ++i)
        {
            const float x = smSpaceX.getNextValue();
            const float d = smSpaceY.getNextValue();
            const float mix = smSpaceMix.getNextValue();
            if ((i & 31) == 0)
                updateSpaceFilter (d);

            const float level = juce::Decibels::decibelsToGain (-9.0f * d);
            const float mono = 0.5f * (L[i] + R[i]);
            const float dark = spaceDark.process (mono, 0) * level;

            int idxA = spaceWritePos - reflL; if (idxA < 0) idxA += delaySize;
            int idxB = spaceWritePos - reflR; if (idxB < 0) idxB += delaySize;
            const float reflA = spaceDelayL[(size_t) idxA];
            const float reflB = spaceDelayR[(size_t) idxB];
            spaceDelayL[(size_t) spaceWritePos] = dark * 0.5f * d + reflB * 0.25f;
            spaceDelayR[(size_t) spaceWritePos] = dark * 0.5f * d + reflA * 0.25f;
            if (++spaceWritePos >= delaySize) spaceWritePos = 0;

            float gl = steadyGl, gr = steadyGr;
            if (! panSteady)
            {
                const float theta = (x + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
                gl = std::cos (theta) * juce::MathConstants<float>::sqrt2;
                gr = std::sin (theta) * juce::MathConstants<float>::sqrt2;
            }
            const float spL = dark * gl + reflA * 0.7f;
            const float spR = dark * gr + reflB * 0.7f;
            L[i] += mix * (spL - L[i]);
            R[i] += mix * (spR - R[i]);
        }
    }
    else
    {
        smSpaceX.skip (numSamples);
        smSpaceY.skip (numSamples);
        smSpaceMix.skip (numSamples);
    }

    // 4. Pan (stereo width + constant-power pan)
    smPanX.setTargetValue (params.modeX[VoicePadParams::Pan].load());
    smPanY.setTargetValue (toUnitY (params.modeY[VoicePadParams::Pan].load()));
    const bool panBypass = std::abs (smPanX.getCurrentValue()) < 1.0e-4f
                        && smPanY.getCurrentValue() < 1.0e-4f
                        && ! smPanX.isSmoothing() && ! smPanY.isSmoothing();
    if (! panBypass)
    {
        const bool panSteady = ! smPanX.isSmoothing();
        const float steadyTheta = (smPanX.getCurrentValue() + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        const float steadyGl = std::cos (steadyTheta) * juce::MathConstants<float>::sqrt2;
        const float steadyGr = std::sin (steadyTheta) * juce::MathConstants<float>::sqrt2;

        for (int i = 0; i < numSamples; ++i)
        {
            const float x = smPanX.getNextValue();
            const float width = 1.0f + smPanY.getNextValue();   // 1 .. 2

            const float mid  = 0.5f * (L[i] + R[i]);
            const float side = 0.5f * (L[i] - R[i]) * width;

            float gl = steadyGl, gr = steadyGr;
            if (! panSteady)
            {
                const float theta = (x + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
                gl = std::cos (theta) * juce::MathConstants<float>::sqrt2;
                gr = std::sin (theta) * juce::MathConstants<float>::sqrt2;
            }

            L[i] = (mid + side) * gl;
            R[i] = (mid - side) * gr;
        }
    }
    else
    {
        smPanX.skip (numSamples);
        smPanY.skip (numSamples);
    }
}

//==============================================================================
// UI

VoicePadComponent::VoicePadComponent (VoicePadParams& p, const juce::String& ownerName) : params (p)
{
    // Two-key mode switch; the selected key lights up like a lit hardware key.
    voiceButton.setConnectedEdges (juce::Button::ConnectedOnRight);
    panButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    colorButton.setConnectedEdges (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    spaceButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &voiceButton, &panButton, &colorButton, &spaceButton })
    {
        makeLamp (*b, "key");
        addAndMakeVisible (b);
    }
    colorButton.setTitle (ownerName + " pad mode: color");
    spaceButton.setTitle (ownerName + " pad mode: space");
    colorButton.setTooltip ("Color: blend between four voice characters. Warm and bright at the bottom, radio and close mic at the top.");
    spaceButton.setTooltip ("Space: left/right places the voice, up moves it further away into a small room.");
    colorButton.onClick = [this] { setMode (VoicePadParams::Color); };
    spaceButton.onClick = [this] { setMode (VoicePadParams::Space); };

    voiceButton.setTitle (ownerName + " pad mode: voice");
    panButton.setTitle (ownerName + " pad mode: pan");
    voiceButton.setTooltip ("Voice: left/right tilts 80 Hz and 1 kHz (Lo to Hi). Bottom half adds 10 kHz brightness; top half adds a low-passed slapback echo.");
    panButton.setTooltip ("Pan: left/right places the sound, up makes it wider.");
    voiceButton.onClick = [this] { setMode (VoicePadParams::Voice); };
    panButton.onClick   = [this] { setMode (VoicePadParams::Pan); };

    setTitle (ownerName + " voice pad");
    setWantsKeyboardFocus (true);
    makeClickable (*this);
    setTooltip ("Drag the puck, or use the arrow keys (Shift for fine steps). Double-click or Home resets it.");
    refreshFromParams();
}

void VoicePadComponent::refreshFromParams()
{
    const int m = params.mode.load();
    voiceButton.setToggleState (m == VoicePadParams::Voice, juce::dontSendNotification);
    panButton.setToggleState   (m == VoicePadParams::Pan,   juce::dontSendNotification);
    colorButton.setToggleState (m == VoicePadParams::Color, juce::dontSendNotification);
    spaceButton.setToggleState (m == VoicePadParams::Space, juce::dontSendNotification);
    setDescription (readout());
    repaint();
}

void VoicePadComponent::setMode (int m)
{
    params.setModeAndSync (m);
    refreshFromParams();
}

void VoicePadComponent::resized()
{
    auto top = getLocalBounds().removeFromTop (headerHeight - 4);
    const int w = top.getWidth() / 4;
    voiceButton.setBounds (top.removeFromLeft (w));
    panButton.setBounds (top.removeFromLeft (w));
    colorButton.setBounds (top.removeFromLeft (w));
    spaceButton.setBounds (top);
}

void VoicePadComponent::paintOverChildren (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const int activeMode = params.mode.load();
    juce::TextButton* buttons[VoicePadParams::numModes] {
        &voiceButton, &panButton, &colorButton, &spaceButton
    };
    for (int m = 0; m < VoicePadParams::numModes; ++m)
    {
        if (! params.isModeActive (m))
            continue;
        const auto b = buttons[m]->getBounds().toFloat();
        g.setColour (m == activeMode ? t.text : t.accent);
        g.fillEllipse (b.getRight() - 8.5f, b.getY() + 4.0f, 4.5f, 4.5f);
    }
}

juce::Rectangle<float> VoicePadComponent::padArea() const
{
    return getLocalBounds().withTrimmedTop (headerHeight).toFloat().reduced (0.5f);
}

juce::String VoicePadComponent::readout() const
{
    const float x = params.x.load();
    const float y01 = (params.y.load() + 1.0f) * 0.5f;

    if (params.mode.load() == VoicePadParams::Voice)
    {
        const juce::String color = x < -0.08f ? "Lo " + juce::String (juce::roundToInt (-x * 100.0f)) + "%"
                                 : x > 0.08f ? "Hi " + juce::String (juce::roundToInt (x * 100.0f)) + "%"
                                             : "Flat";
        const juce::String yText = y01 <= 0.5f ? "Brightness " + juce::String (juce::roundToInt (y01 * 200.0f)) + "%"
                                               : "Echo " + juce::String (juce::roundToInt ((y01 - 0.5f) * 200.0f)) + "%";
        return color + "  " + yText;
    }

    const int pan = juce::roundToInt (x * 100.0f);
    const juce::String panText = pan == 0 ? juce::String ("C") : (pan < 0 ? "L" : "R") + juce::String (std::abs (pan));

    if (params.mode.load() == VoicePadParams::Color)
    {
        const float u = (x + 1.0f) * 0.5f, v = y01;
        const float w[4] { (1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v };
        const char* names[4] { "Warm", "Bright", "Radio", "Close" };
        int a = 0;
        for (int i = 1; i < 4; ++i) if (w[i] > w[a]) a = i;
        int b = a == 0 ? 1 : 0;
        for (int i = 0; i < 4; ++i) if (i != a && w[i] > w[b]) b = i;
        return juce::String (names[a]) + " " + juce::String (juce::roundToInt (w[a] * 100)) + "%  "
             + names[b] + " " + juce::String (juce::roundToInt (w[b] * 100)) + "%";
    }

    if (params.mode.load() == VoicePadParams::Space)
        return "Pan " + panText + "  Distance " + juce::String (juce::roundToInt (y01 * 100.0f)) + "%";

    return "Pan " + panText + "  Width " + juce::String (juce::roundToInt (100.0f + y01 * 100.0f)) + "%";
}

void VoicePadComponent::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto area = padArea();
    const int padMode = params.mode.load();

    // Recessed rubber pad
    g.setColour (t.well);
    g.fillRoundedRectangle (area, Theme::controlRadius);
    g.setColour (isMouseOverOrDragging() || hasKeyboardFocus (false) ? t.controlEdge : t.line);
    g.drawRoundedRectangle (area, Theme::controlRadius, 1.0f);

    const auto inner = area.reduced (10.0f);

    // Centre axes and edge ticks: position references, not a background grid.
    g.setColour (t.line);
    g.drawVerticalLine ((int) inner.getCentreX(), inner.getY(), inner.getBottom());
    if (padMode != VoicePadParams::Color)
        g.drawHorizontalLine ((int) inner.getCentreY(), inner.getX(), inner.getRight());
    g.setColour (t.textFaint);
    for (int i = 1; i < 4; ++i)
    {
        const float fx = inner.getX() + inner.getWidth() * (float) i / 4.0f;
        const float fy = inner.getY() + inner.getHeight() * (float) i / 4.0f;
        g.drawVerticalLine ((int) fx, area.getBottom() - 5.0f, area.getBottom() - 1.0f);
        g.drawHorizontalLine ((int) fy, area.getX() + 1.0f, area.getX() + 5.0f);
    }

    // Legends
    g.setFont (Theme::ui (11.5f, true));
    g.setColour (t.textFaint);
    const auto legends = area.reduced (8.0f, 5.0f).toNearestInt();
    if (padMode == VoicePadParams::Color)
    {
        g.drawText ("RADIO", legends, juce::Justification::topLeft);
        g.drawText ("CLOSE", legends, juce::Justification::topRight);
        g.drawText ("WARM", legends.withTrimmedBottom (20), juce::Justification::bottomLeft);
        g.drawText ("BRIGHT", legends.withTrimmedBottom (20), juce::Justification::bottomRight);
    }
    else
    {
        const bool space = padMode == VoicePadParams::Space;
        g.drawText (padMode == VoicePadParams::Voice ? "FX ECHO" : space ? "FAR" : "WIDE", legends, juce::Justification::centredTop);
        if (padMode == VoicePadParams::Voice)
        {
            const juce::Rectangle<int> midLabel (legends.getX(), (int) inner.getCentreY() - 16, legends.getWidth(), 14);
            g.drawText ("BRIGHTNESS", midLabel, juce::Justification::centred);
        }
        g.drawText (padMode == VoicePadParams::Voice ? "LO" : "L", legends.withTrimmedBottom (20), juce::Justification::bottomLeft);
        g.drawText (padMode == VoicePadParams::Voice ? "HI" : "R", legends.withTrimmedBottom (20), juce::Justification::bottomRight);
        if (padMode == VoicePadParams::Voice)
            g.drawText ("FLAT", legends.withTrimmedBottom (20), juce::Justification::centredBottom);
    }

    // Readout: what the position does, in numbers. It is two values, drawn
    // left- and right-aligned on the bottom line so the puck -- which rests
    // at bottom centre -- sits between them instead of on top of the text
    // (a centred readout ran straight under the puck and the two halves
    // looked overlapped). The corner legends sit 20 px above this line.
    g.setFont (Theme::mono (10.0f));
    g.setColour (dragging ? t.text : t.textDim);
    const auto readoutText = readout();
    const int split = readoutText.indexOf ("  ");
    if (split > 0)
    {
        g.drawText (readoutText.substring (0, split), legends, juce::Justification::bottomLeft);
        g.drawText (readoutText.substring (split).trimStart(), legends, juce::Justification::bottomRight);
    }
    else
    {
        g.drawText (readoutText, legends, juce::Justification::centredBottom);
    }

    // Puck (raised, so it gets the small shadow)
    const float px = juce::jmap (params.x.load(), -1.0f, 1.0f, inner.getX(), inner.getRight());
    const float py = juce::jmap (params.y.load(), -1.0f, 1.0f, inner.getBottom(), inner.getY());
    const float r = 7.5f;
    g.setColour (juce::Colours::black.withAlpha (t.dark ? 0.45f : 0.2f));
    g.fillEllipse (px - r, py - r + 1.5f, r * 2.0f, r * 2.0f);
    g.setColour (t.accent);
    g.fillEllipse (px - r, py - r, r * 2.0f, r * 2.0f);
    g.setColour (t.dark ? t.accent.darker (0.5f) : t.accentEdge);
    g.drawEllipse (px - r, py - r, r * 2.0f, r * 2.0f, 1.5f);

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, area.expanded (1.0f));
}

void VoicePadComponent::setFromMouse (juce::Point<float> pos)
{
    const auto inner = padArea().reduced (10.0f);
    params.setPosition (juce::jmap (pos.x, inner.getX(), inner.getRight(), -1.0f, 1.0f),
                        juce::jmap (pos.y, inner.getBottom(), inner.getY(), -1.0f, 1.0f));
    setDescription (readout());
    repaint();
}

void VoicePadComponent::nudge (float dx, float dy)
{
    params.setPosition (params.x.load() + dx, params.y.load() + dy);
    setDescription (readout());
    repaint();
}

bool VoicePadComponent::keyPressed (const juce::KeyPress& k)
{
    const float step = k.getModifiers().isShiftDown() ? 0.02f : 0.1f;
    if (k.isKeyCode (juce::KeyPress::leftKey))  { nudge (-step, 0.0f); return true; }
    if (k.isKeyCode (juce::KeyPress::rightKey)) { nudge (step, 0.0f);  return true; }
    if (k.isKeyCode (juce::KeyPress::upKey))    { nudge (0.0f, step);  return true; }
    if (k.isKeyCode (juce::KeyPress::downKey))  { nudge (0.0f, -step); return true; }
    if (k.isKeyCode (juce::KeyPress::homeKey))
    {
        params.setPosition (0.0f, -1.0f);
        refreshFromParams();
        return true;
    }
    return false;
}

void VoicePadComponent::mouseDown (const juce::MouseEvent& e)
{
    if (padArea().contains (e.position))
    {
        dragging = true;
        setFromMouse (e.position);
    }
}

void VoicePadComponent::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging)
        setFromMouse (e.position);
}

void VoicePadComponent::mouseUp (const juce::MouseEvent&)
{
    dragging = false;
    repaint();
}

void VoicePadComponent::mouseDoubleClick (const juce::MouseEvent&)
{
    params.setPosition (0.0f, -1.0f);
    refreshFromParams();
}
