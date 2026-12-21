#include "engine/VoicePad.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <charconv>
#include <cmath>
#include <cstring>
#include <mutex>

//==============================================================================
// DSP

namespace
{
    // Compact stereo pinna + 7.1 virtual control-room early reflections (~24 ms), so positioned
    // sources externalize outside the head. Pinna taps are plain; the room taps (after 3 ms) go
    // through a gentle 1-pole air/surface HF absorption (~5.5 kHz).
    struct BinauralTap { double ms; float gainL; float gainR; };
    constexpr BinauralTap binauralTaps[] {
        // Asymmetric pinna cavum conchae & tragus micro-diffraction
        { 0.36,  0.34f,  0.31f },
        { 0.71, -0.22f, -0.19f },
        { 1.18,  0.16f,  0.18f },
        { 1.67,  0.09f, -0.08f },
        // Virtual 7.1 control-room early lateral/floor reflections (decorrelated L/R)
        { 5.80,  0.14f,  0.06f },
        { 6.45,  0.05f,  0.14f },
        { 10.90, -0.09f, 0.04f },
        { 11.75, 0.04f, -0.09f },
        { 16.40, 0.06f, -0.03f },
        { 17.60, -0.03f, 0.06f },
        { 21.80, 0.035f, 0.025f }
    };
}

static float toUnitY (float y) noexcept
{
    return juce::jlimit (0.0f, 1.0f, (y + 1.0f) * 0.5f);
}

void VoicePadProcessor::prepare (double sampleRate, int maxBlockSize)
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
    // A small, slightly dark room; the wet share is set per block from the distance.
    spaceVerb.roomSize = 0.55f; spaceVerb.damping = 0.55f; spaceVerb.preDelayMs = 6.0f;
    spaceVerb.width = 0.8f; spaceVerb.brightness = -0.3f; spaceVerb.hpfHz = 150.0f; spaceVerb.mix = 0.0f;
    spaceVerb.prepare (sampleRate);
    spaceVerbRunning = false;

    smPanX.reset (sampleRate, 0.05);
    smPanY.reset (sampleRate, 0.05);
    smPanX.setCurrentAndTargetValue (params.modeX[VoicePadParams::Pan].load());
    smPanY.setCurrentAndTargetValue (toUnitY (params.modeY[VoicePadParams::Pan].load()));

    const float bx = params.modeX[VoicePadParams::Binaural].load();
    const float by = params.modeY[VoicePadParams::Binaural].load();
    smBinX.reset (sampleRate, 0.04);
    smBinY.reset (sampleRate, 0.04);
    smBinMix.reset (sampleRate, 0.04);
    smBinX.setCurrentAndTargetValue (bx);
    smBinY.setCurrentAndTargetValue (by);
    smBinMix.setCurrentAndTargetValue (params.isModeActive (VoicePadParams::Binaural) ? 1.0f : 0.0f);
    binShadowL.reset(); binShadowR.reset(); binPinnaNotch.reset(); binPinnaRim.reset();
    lastBinLat = lastBinFbk = 99.0f;

    const auto binMaxDelay = (size_t) std::max (16.0, sampleRate * 0.005);   // up to 5 ms fractional ITD line
    binDelayBuf.assign (binMaxDelay, 0.0f);
    binWritePos = 0;

    const int convBlock = juce::jmax (64, maxBlockSize);
    binConvBuf.setSize (4, convBlock, false, true, false);

    const double stageRate = std::max (8000.0, sampleRate);
    const int stageLen = juce::jmax (64, (int) std::round (stageRate * 0.024));
    binNumTaps = 0;
    for (const auto& tap : binauralTaps)
    {
        const int idx = (int) std::round (tap.ms * 0.001 * stageRate);
        if (juce::isPositiveAndBelow (idx, stageLen))
            binTaps[(size_t) binNumTaps++] = { idx, tap.gainL, tap.gainR, idx >= (int) std::round (0.003 * stageRate) };
    }
    binRoomCoeff = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 5500.0 / stageRate);
    binStageL.assign ((size_t) stageLen, 0.0f);
    binStageR.assign ((size_t) stageLen, 0.0f);
    binStagePos = 0;
    binRoomLpL = binRoomLpR = 0.0f;
    binCacheLat = 99.0f;
}

// y = pinna taps + low-passed room taps, per ear (what convolving with the stage's impulse gives).
void VoicePadProcessor::processBinauralStage (float* l, float* r, int numSamples) noexcept
{
    const int cap = (int) binStageL.size();
    if (cap == 0)
        return;
    const float c = binRoomCoeff;
    for (int k = 0; k < numSamples; ++k)
    {
        binStageL[(size_t) binStagePos] = l[k];
        binStageR[(size_t) binStagePos] = r[k];
        float pinnaL = 0.0f, pinnaR = 0.0f, roomL = 0.0f, roomR = 0.0f;
        for (int t = 0; t < binNumTaps; ++t)
        {
            const auto& tap = binTaps[(size_t) t];
            int p = binStagePos - tap.delay;
            if (p < 0)
                p += cap;
            const float xl = binStageL[(size_t) p] * tap.gainL;
            const float xr = binStageR[(size_t) p] * tap.gainR;
            if (tap.room) { roomL += xl; roomR += xr; }
            else          { pinnaL += xl; pinnaR += xr; }
        }
        binRoomLpL = (1.0f - c) * roomL + c * binRoomLpL;
        binRoomLpR = (1.0f - c) * roomR + c * binRoomLpR;
        l[k] = pinnaL + binRoomLpL;
        r[k] = pinnaR + binRoomLpR;
        if (++binStagePos == cap)
            binStagePos = 0;
    }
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
    spaceVerb.reset();
    spaceVerbRunning = false;

    binShadowL.reset(); binShadowR.reset(); binPinnaNotch.reset(); binPinnaRim.reset();
    std::fill (binDelayBuf.begin(), binDelayBuf.end(), 0.0f);
    binWritePos = 0;
    std::fill (binStageL.begin(), binStageL.end(), 0.0f);
    std::fill (binStageR.begin(), binStageR.end(), 0.0f);
    binStagePos = 0;
    binRoomLpL = binRoomLpR = 0.0f;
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

// Binaural 5.1/7.1: Brown-Duda spherical head shadow + front/rear pinna spectral cues.
// lat in [-1, +1] (Left <-> Right), fbk in [-1, +1] (Rear -1 <-> Front +1).
void VoicePadProcessor::updateBinauralFilters (float lat, float fbk) noexcept
{
    if (std::abs (lat - lastBinLat) < 1.0e-3f && std::abs (fbk - lastBinFbk) < 1.0e-3f)
        return;
    lastBinLat = lat;
    lastBinFbk = fbk;

    // Contralateral acoustic head shadow above ~1.8 kHz; slight proximal pinna lift on ipsilateral ear.
    const double dbL = lat >= 0.0f ? -9.5 * (double) lat :  2.2 * (double) (-lat);
    const double dbR = lat <= 0.0f ? -9.5 * (double) (-lat) : 2.2 * (double) lat;
    binShadowL.setHighShelf (fs, 1800.0, dbL);
    binShadowR.setHighShelf (fs, 1800.0, dbR);

    // Pinna front vs rear cues (resolves front/back cone of confusion for 5.1/7.1 rear speakers):
    // Rear hemisphere introduces the ~7.2 kHz pinna concha notch and helix rim shadow above 4.2 kHz.
    const double rearAmt  = juce::jlimit (0.0, 1.0, (double) -fbk);
    const double frontAmt = juce::jlimit (0.0, 1.0, (double)  fbk);
    binPinnaNotch.setPeak      (fs, 7200.0, 2.2, -7.0 * rearAmt + 1.4 * frontAmt);
    binPinnaRim.setHighShelf   (fs, 4200.0,      -4.5 * rearAmt + 1.6 * frontAmt);
}

void VoicePadProcessor::process (juce::AudioBuffer<float>& stereo, int numSamples, bool includePanX) noexcept
{
    if (numSamples <= 0 || fs <= 0.0)
        return;

    if (params.gliding.load (std::memory_order_relaxed))
        params.advanceGlide ((double) numSamples / fs);

    auto* L = stereo.getWritePointer (0);
    auto* R = stereo.getWritePointer (1);

    // 1. Voice (Voicemeeter Banana Voice Color Panel: 3-band EQ + low-passed slapback echo)
    smVoiceX.setTargetValue (params.modeX[VoicePadParams::Voice].load (std::memory_order_relaxed));
    smVoiceY.setTargetValue (toUnitY (params.modeY[VoicePadParams::Voice].load (std::memory_order_relaxed)));
    const bool voiceBypass = std::abs (smVoiceX.getCurrentValue()) < 1.0e-4f
                          && smVoiceY.getCurrentValue() < 1.0e-4f
                          && ! smVoiceX.isSmoothing() && ! smVoiceY.isSmoothing()
                          && voiceEchoCurDelay == 0;
    if (! voiceBypass && ! voiceEchoBuf.empty())
    {
        const auto delaySize = (int) voiceEchoBuf.size();
        // Fast SSE2 block path when settled and slapback echo is off (y01 <= 0.5)
        if (! smVoiceX.isSmoothing() && ! smVoiceY.isSmoothing()
            && smVoiceY.getCurrentValue() <= 0.5f && voiceEchoCurDelay == 0)
        {
            updateVoiceFilters (smVoiceX.getCurrentValue(), smVoiceY.getCurrentValue());
            voiceLow.processBlockStereo (L, R, numSamples);
            voiceMid.processBlockStereo (L, R, numSamples);
            voiceHigh.processBlockStereo (L, R, numSamples);

            // Keep echo history warm in case user drags Y > 0.5 later
            float lp = voiceEchoLp;
            int wp = voiceWritePos;
            float* eb = voiceEchoBuf.data();
            for (int i = 0; i < numSamples; ++i)
            {
                lp = 0.25f * (L[i] + R[i]) + 0.5f * lp;
                eb[wp] = lp;
                if (++wp >= delaySize) wp = 0;
            }
            voiceEchoLp = std::abs (lp) < 1.0e-18f ? 0.0f : lp;
            voiceWritePos = wp;
        }
        else
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const float x = smVoiceX.getNextValue();
                const float y01 = smVoiceY.getNextValue();

                if ((i & 31) == 0)
                    updateVoiceFilters (x, y01);

                float eqL = L[i], eqR = R[i];
                voiceLow.processStereo (eqL, eqR);
                voiceMid.processStereo (eqL, eqR);
                voiceHigh.processStereo (eqL, eqR);

                const bool echoOn = (y01 > 0.5f);
                const float wet = echoOn ? (y01 - 0.5f) * 0.9f : 0.0f;
                const int targetDelay = echoOn
                                      ? juce::jlimit (0, delaySize - 1, (int) (fs * (y01 * 0.04f)))
                                      : 0;

                const float mono = 0.5f * (eqL + eqR);
                voiceEchoLp = 0.5f * mono + 0.5f * voiceEchoLp;
                voiceEchoBuf[(size_t) voiceWritePos] = voiceEchoLp;

                int readPos = voiceWritePos - voiceEchoCurDelay;
                if (readPos < 0) readPos += delaySize;
                const float delayed = voiceEchoBuf[(size_t) readPos];

                if (++voiceWritePos >= delaySize) voiceWritePos = 0;
                if ((voiceEchoSlewTick++ & 7) == 0)
                {
                    if (voiceEchoCurDelay < targetDelay)      ++voiceEchoCurDelay;
                    else if (voiceEchoCurDelay > targetDelay) --voiceEchoCurDelay;
                }

                L[i] = eqL + wet * delayed;
                R[i] = eqR + wet * delayed;
            }
        }
    }
    else
    {
        smVoiceX.skip (numSamples);
        smVoiceY.skip (numSamples);
    }

    // 2. Color (4-corner voice character EQ; transparent when at home)
    smColorX.setTargetValue (params.modeX[VoicePadParams::Color].load (std::memory_order_relaxed));
    smColorY.setTargetValue (toUnitY (params.modeY[VoicePadParams::Color].load (std::memory_order_relaxed)));
    smColorMix.setTargetValue (params.isModeActive (VoicePadParams::Color) ? 1.0f : 0.0f);
    if (smColorMix.getCurrentValue() > 1.0e-5f || smColorMix.isSmoothing())
    {
        if (! smColorX.isSmoothing() && ! smColorY.isSmoothing()
            && ! smColorMix.isSmoothing() && smColorMix.getCurrentValue() >= 0.9999f)
        {
            updateColorFilters (smColorX.getCurrentValue(), smColorY.getCurrentValue());
            colorLow.processBlockStereo (L, R, numSamples);
            colorMid.processBlockStereo (L, R, numSamples);
            colorPres.processBlockStereo (L, R, numSamples);
            colorHigh.processBlockStereo (L, R, numSamples);
        }
        else
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const float x = smColorX.getNextValue();
                const float y01 = smColorY.getNextValue();
                const float mix = smColorMix.getNextValue();
                if ((i & 31) == 0)
                    updateColorFilters (x, y01);

                float eqL = L[i], eqR = R[i];
                colorLow.processStereo (eqL, eqR);
                colorMid.processStereo (eqL, eqR);
                colorPres.processStereo (eqL, eqR);
                colorHigh.processStereo (eqL, eqR);
                L[i] += mix * (eqL - L[i]);
                R[i] += mix * (eqR - R[i]);
            }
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

            // Inverse-distance law from 1 m (home) to 4 m: -12 dB direct at the top of the pad
            // (the room tail's crossfade below lowers it a few dB more and fills in the level).
            const float level = 1.0f / (1.0f + 3.0f * d);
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

        // Room tail: the reverberant field stays roughly constant while the direct sound falls,
        // so its share rises with distance. Started clean so an old tail can't come back.
        if (! spaceVerbRunning)
        {
            spaceVerb.reset();
            spaceVerbRunning = true;
        }
        spaceVerb.mix = 0.45f * smSpaceY.getCurrentValue() * smSpaceMix.getCurrentValue();
        spaceVerb.process (L, R, numSamples);
    }
    else
    {
        smSpaceX.skip (numSamples);
        smSpaceY.skip (numSamples);
        smSpaceMix.skip (numSamples);
        spaceVerbRunning = false;
    }

    // 4. Pan (stereo width + constant-power pan)
    processPan (stereo, numSamples, true, includePanX);

    // 5. Binaural 5.1/7.1 surround positioning (Woodworth spherical-head ITD + head-shadow ILD
    //    + front/rear pinna notch + juce::dsp::Convolution HRIR stage; transparent at home).
    smBinX.setTargetValue (params.modeX[VoicePadParams::Binaural].load());
    smBinY.setTargetValue (params.modeY[VoicePadParams::Binaural].load());
    smBinMix.setTargetValue (params.isModeActive (VoicePadParams::Binaural) ? 1.0f : 0.0f);
    if ((smBinMix.getCurrentValue() > 1.0e-5f || smBinMix.isSmoothing()) && ! binDelayBuf.empty() && numSamples > 0)
    {
        const int delayCap = (int) binDelayBuf.size();
        const int maxConvSamples = binConvBuf.getNumSamples();

        int offset = 0;
        while (offset < numSamples)
        {
            const int chunk = maxConvSamples > 0 ? juce::jmin (numSamples - offset, maxConvSamples) : (numSamples - offset);
            const bool canConv = (maxConvSamples >= chunk && binConvBuf.getNumChannels() >= 4);
            float* convL   = canConv ? binConvBuf.getWritePointer (0) : nullptr;
            float* convR   = canConv ? binConvBuf.getWritePointer (1) : nullptr;
            float* dirEarL = canConv ? binConvBuf.getWritePointer (2) : nullptr;
            float* dirEarR = canConv ? binConvBuf.getWritePointer (3) : nullptr;
            float avgRadial = 0.0f;

            for (int k = 0; k < chunk; ++k)
            {
                const int i = offset + k;
                const float x = smBinX.getNextValue();
                const float y = smBinY.getNextValue();
                const float front = -y;   // y = -1 -> Front (+1), y = 0 -> Side (0), y = +1 -> Rear (-1)

                const float mag = std::sqrt (x * x + front * front);
                const float radial = juce::jmin (1.0f, mag);
                const float invMag = mag > 1.0f ? (1.0f / mag) : 1.0f;
                const float lat = x * invMag;
                const float fbk = front * invMag;
                avgRadial += radial;

                if ((k & 31) == 0)
                    updateBinauralFilters (lat, fbk);

                // Mono virtual source shaped by front/rear pinna cues before splitting to ears
                const float srcMono = 0.5f * (L[i] + R[i]);
                const float pinnaShaped = binPinnaRim.process (binPinnaNotch.process (srcMono, 0), 0);
                binDelayBuf[(size_t) binWritePos] = pinnaShaped;

                // Woodworth-Schlosberg spherical-head ITD: tau = (a / c) * (theta + sin(theta)), a = 8.75 cm.
                // ITD and ILD depend only on lat, so they're recomputed only while the puck moves.
                if (lat != binCacheLat)
                {
                    binCacheLat = lat;
                    binAbsSin = juce::jlimit (0.0f, 1.0f, std::abs (lat));
                    binItd = 0.0002551f * (std::asin (binAbsSin) + binAbsSin) * (float) fs;
                    binIldL = juce::Decibels::decibelsToGain (lat > 0.0f ? -4.5f * lat : 1.2f * (-lat));
                    binIldR = juce::Decibels::decibelsToGain (lat < 0.0f ? -4.5f * (-lat) : 1.2f * lat);
                }
                const float absSin = binAbsSin;
                const float itdSamples = binItd;
                const float maxFrac = (float) (delayCap - 3);
                const float dL = juce::jlimit (1.0f, maxFrac, 1.5f + (lat > 0.0f ? itdSamples : 0.0f));
                const float dR = juce::jlimit (1.0f, maxFrac, 1.5f + (lat < 0.0f ? itdSamples : 0.0f));

                auto readFrac = [&] (float delaySamp) noexcept -> float
                {
                    const int dInt = (int) delaySamp;
                    const float frac = delaySamp - (float) dInt;
                    int p0 = binWritePos - dInt;     while (p0 < 0) p0 += delayCap;
                    int p1 = p0 - 1;                 if (p1 < 0)    p1 += delayCap;
                    return binDelayBuf[(size_t) p0] * (1.0f - frac) + binDelayBuf[(size_t) p1] * frac;
                };

                const float rawEarL = readFrac (dL);
                const float rawEarR = readFrac (dR);
                if (++binWritePos >= delayCap)
                    binWritePos = 0;

                // Broadband ILD + frequency-dependent spherical head shadow + subtle stereo side retention near front
                const float ildL = binIldL;
                const float ildR = binIldR;
                const float sideKeep = 0.25f * (L[i] - R[i]) * (1.0f - 0.65f * absSin);

                const float earL = binShadowL.process (rawEarL, 0) * ildL + sideKeep;
                const float earR = binShadowR.process (rawEarR, 1) * ildR - sideKeep;

                if (canConv)
                {
                    convL[k]   = earL;
                    convR[k]   = earR;
                    dirEarL[k] = earL;
                    dirEarR[k] = earR;
                }
                else
                {
                    const float mix = smBinMix.getNextValue();
                    L[i] += mix * (earL - L[i]);
                    R[i] += mix * (earR - R[i]);
                }
            }

            if (canConv)
            {
                const float wetStage = 0.20f * (avgRadial / (float) chunk);
                processBinauralStage (convL, convR, chunk);

                for (int k = 0; k < chunk; ++k)
                {
                    const int i = offset + k;
                    const float outL = dirEarL[k] + wetStage * convL[k];
                    const float outR = dirEarR[k] + wetStage * convR[k];
                    const float mix = smBinMix.getNextValue();
                    L[i] += mix * (outL - L[i]);
                    R[i] += mix * (outR - R[i]);
                }
            }
            offset += chunk;
        }
    }
    else
    {
        smBinX.skip (numSamples);
        smBinY.skip (numSamples);
        smBinMix.skip (numSamples);
    }
}

void VoicePadProcessor::processPan (juce::AudioBuffer<float>& stereo, int numSamples, bool includeWidth, bool includePanX) noexcept
{
    if (stereo.getNumChannels() < 2 || numSamples <= 0)
        return;

    float* L = stereo.getWritePointer (0);
    float* R = stereo.getWritePointer (1);
    if (includePanX)
        smPanX.setTargetValue (params.modeX[VoicePadParams::Pan].load (std::memory_order_relaxed));
    if (includeWidth)
        smPanY.setTargetValue (toUnitY (params.modeY[VoicePadParams::Pan].load (std::memory_order_relaxed)));

    const bool panActive = includePanX && (std::abs (smPanX.getCurrentValue()) >= 1.0e-4f || smPanX.isSmoothing());
    const bool widthActive = includeWidth && (smPanY.getCurrentValue() >= 1.0e-4f || smPanY.isSmoothing());
    if (! panActive && ! widthActive)
    {
        if (includePanX)
            smPanX.skip (numSamples);
        if (includeWidth)
            smPanY.skip (numSamples);
        return;
    }

    const bool panSteady = ! includePanX || ! smPanX.isSmoothing();
    const float steadyTheta = includePanX ? ((smPanX.getCurrentValue() + 1.0f) * juce::MathConstants<float>::pi * 0.25f)
                                          : juce::MathConstants<float>::pi * 0.25f;
    const float steadyGl = std::cos (steadyTheta) * juce::MathConstants<float>::sqrt2;
    const float steadyGr = std::sin (steadyTheta) * juce::MathConstants<float>::sqrt2;

    for (int i = 0; i < numSamples; ++i)
    {
        const float x = includePanX ? smPanX.getNextValue() : 0.0f;
        const float width = includeWidth ? (1.0f + smPanY.getNextValue()) : 1.0f;   // 1 .. 2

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

//==============================================================================
// UI

namespace
{
    // The cards and the editor use the same scale, including the two halves of Voice Y.
    struct PadAxis
    {
        enum Kind { percent, tilt, pan, brightness, echo, width, azimuth, radius };

        juce::String label;
        Kind kind;
        float value;

        static juce::String number (float v)
        {
            return juce::String (v, 2).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
        }

        juce::String text() const
        {
            const auto amount = number (std::abs (value));
            if (kind == tilt)
                return amount == "0" ? juce::String ("Flat") : (value < 0 ? "Lo " : "Hi ") + amount + "%";
            if (kind == pan || kind == azimuth)
            {
                const auto unit = kind == azimuth ? juce::String::fromUTF8 ("\xc2\xb0") : juce::String ("%");
                if (amount == "0") return kind == pan ? juce::String ("Center") : "0" + unit;
                if (kind == azimuth && amount == "180") return amount + unit;
                return (value < 0 ? "L " : "R ") + amount + unit;
            }
            return amount + "%";
        }

        juce::String hint() const
        {
            if (kind == tilt) return "Lo -100 .. Hi +100%";
            if (kind == pan) return "L -100 .. R +100%";
            if (kind == width) return "100 .. 200 %";
            if (kind == azimuth) return juce::String::fromUTF8 ("-180 .. +180\xc2\xb0");
            return "0 .. 100 %";
        }

        bool apply (const juce::String& input, juce::Point<float>& pos, bool vertical) const
        {
            auto t = input.trim();
            if (t.equalsIgnoreCase (text())) return false;  // don't quantise a dragged or recalled point
            t = t.toLowerCase();
            const bool directional = kind == tilt || kind == pan || kind == azimuth;
            if (directional && (t == "flat" || t == "center")) t = "0";

            int direction = 0;
            if (directional)
                for (auto prefix : { "left", "right", "lo", "hi", "l", "r" })
                    if (t.startsWith (prefix))
                    {
                        direction = prefix[0] == 'l' ? -1 : 1;
                        t = t.substring ((int) std::strlen (prefix)).trimStart();
                        break;
                    }

            if (t.endsWithChar (kind == azimuth ? 0xb0 : '%')) t = t.dropLastCharacters (1).trimEnd();
            if (t.startsWith ("+-")) return false;
            if (t.startsWithChar ('+')) t = t.substring (1);
            const auto* first = t.toRawUTF8();
            const auto* last = first + t.getNumBytesAsUTF8();
            float v = 0;
            const auto result = std::from_chars (first, last, v, std::chars_format::fixed);
            if (result.ec != std::errc() || result.ptr != last || ! std::isfinite (v)) return false;
            if (direction != 0) v = (float) direction * std::abs (v);

            if (kind == azimuth)
            {
                const float angle = juce::degreesToRadians (juce::jlimit (-180.0f, 180.0f, v));
                const juce::Point<float> ray { std::sin (angle), -std::cos (angle) };
                const float distance = distanceFromCentre (pos);
                pos = ray * ((distance > 0 ? distance : 1.0f) / distanceFromCentre (ray));
            }
            else if (kind == radius)
            {
                const float oldDistance = distanceFromCentre (pos);
                const float newDistance = juce::jlimit (0.0f, 100.0f, v) / 100.0f;
                pos = oldDistance > 0 ? (pos / oldDistance) * newDistance : juce::Point<float> (0, -newDistance);
            }
            else
            {
                const float pct = juce::jlimit (0.0f, 100.0f, kind == width ? v - 100.0f : v);
                if (directional)             pos.x = juce::jlimit (-100.0f, 100.0f, v) / 100.0f;
                else if (kind == brightness) pos.y = pct / 100.0f - 1.0f;
                else if (kind == echo)       pos.y = pct / 100.0f;
                else (vertical ? pos.y : pos.x) = pct / 50.0f - 1.0f;
            }
            return true;
        }

        // Fraction of the way from the listener to the pad edge on this bearing.
        static float distanceFromCentre (juce::Point<float> p)
        {
            return juce::jmax (std::abs (p.x), std::abs (p.y));
        }
    };

    std::pair<PadAxis, PadAxis> padAxes (int mode, float x, float y)
    {
        const float height = (y + 1.0f) * 50.0f;
        if (mode == VoicePadParams::Voice)
            return { { "TONE TILT", PadAxis::tilt, x * 100.0f },
                     y <= 0 ? PadAxis { "BRIGHTNESS", PadAxis::brightness, (y + 1.0f) * 100.0f }
                            : PadAxis { "SLAPBACK ECHO", PadAxis::echo, y * 100.0f } };

        if (mode == VoicePadParams::Color)
            return { { "LEFT TO RIGHT", PadAxis::percent, (x + 1.0f) * 50.0f },
                     { "BOTTOM TO TOP", PadAxis::percent, height } };

        if (mode == VoicePadParams::Binaural)
        {
            const float dist = PadAxis::distanceFromCentre ({ x, y });
            const float angle = dist > 0 ? juce::radiansToDegrees (std::atan2 (x, -y)) : 0.0f;
            const float a = std::abs (angle);
            const char* speaker = dist == 0 ? "CENTER" : a <= 18 ? "C" : a <= 62 ? (x < 0 ? "FL" : "FR")
                                : a <= 118 ? (x < 0 ? "SL" : "SR") : a <= 165 ? (x < 0 ? "RL" : "RR") : "RC";
            return { { "AZIMUTH", PadAxis::azimuth, angle },
                     { juce::String ("DISTANCE / ") + speaker, PadAxis::radius, dist * 100.0f } };
        }

        if (mode == VoicePadParams::Space)
            return { { "PLACEMENT", PadAxis::pan, x * 100.0f }, { "ROOM DISTANCE", PadAxis::percent, height } };

        return { { "PAN", PadAxis::pan, x * 100.0f }, { "STEREO WIDTH", PadAxis::width, 100.0f + height } };
    }
}

VoicePadComponent::VoicePadComponent (VoicePadParams& p, const juce::String& ownerName)
    : params (p), ownerTitle (ownerName)
{
    // Connected 5-tab mode selector; selected tab lights up cleanly.
    voiceButton.setConnectedEdges    (juce::Button::ConnectedOnRight);
    panButton.setConnectedEdges      (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    colorButton.setConnectedEdges    (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    spaceButton.setConnectedEdges    (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
    binauralButton.setConnectedEdges (juce::Button::ConnectedOnLeft);
    for (auto* b : { &voiceButton, &panButton, &colorButton, &spaceButton, &binauralButton })
    {
        makeLamp (*b, "key");
        addAndMakeVisible (b);
    }

    colorButton.setTitle    (ownerName + " pad mode: color");
    spaceButton.setTitle    (ownerName + " pad mode: space");
    binauralButton.setTitle (ownerName + " pad mode: 3D 7.1 binaural");
    colorButton.setTooltip    ("Color: blend between four voice characters. Warm and bright at the bottom, radio and close mic at the top.");
    spaceButton.setTooltip    ("Space: left/right places the voice, up moves it further away into a small room.");
    binauralButton.setTooltip ("3D 7.1 (Binaural): position the sound around a 5.1/7.1 surround stage (Front, Side, Rear) using HRTF convolution, head shadow, and interaural delay.");
    colorButton.onClick    = [this] { setMode (VoicePadParams::Color); };
    spaceButton.onClick    = [this] { setMode (VoicePadParams::Space); };
    binauralButton.onClick = [this] { setMode (VoicePadParams::Binaural); };

    voiceButton.setTitle (ownerName + " pad mode: voice");
    panButton.setTitle   (ownerName + " pad mode: pan");
    voiceButton.setTooltip ("Voice: left/right tilts 80 Hz and 1 kHz (Lo to Hi). Bottom half adds 10 kHz brightness; top half adds a low-passed slapback echo.");
    panButton.setTooltip   ("Pan: left/right places the sound, up widens the stereo image up to 200%.");
    voiceButton.onClick = [this] { setMode (VoicePadParams::Voice); };
    panButton.onClick   = [this] { setMode (VoicePadParams::Pan); };

    makeButtonVariant (resetModeButton, "subtle");
    resetModeButton.setTitle ("Reset current mode");
    resetModeButton.setTooltip ("Reset this tab back to its neutral home position (Home or double-click pad).");
    resetModeButton.onClick = [this]
    {
        params.setPosition (0.0f, -1.0f);
        refreshFromParams();
    };
    addAndMakeVisible (resetModeButton);

    makeButtonVariant (resetAllButton, "subtle");
    resetAllButton.setTitle ("Reset all Voice Pad modes");
    resetAllButton.setTooltip ("Reset Voice, Pan, Color, Space and 3D 7.1 back to flat/bypass.");
    resetAllButton.onClick = [this]
    {
        const int cur = params.mode.load();
        params.reset();
        params.setModeAndSync (cur);
        refreshFromParams();
    };
    addAndMakeVisible (resetAllButton);

    makeButtonVariant (presetsButton, "subtle");
    presetsButton.setTitle ("Voice Pad presets");
    presetsButton.setTooltip ("Save this Voice Pad (all modes, snapshots and glide) as a preset, or load one.");
    presetsButton.onClick = [this] { if (onPresets) onPresets (presetsButton); };
    addAndMakeVisible (presetsButton);

    for (int s = 0; s < VoicePadParams::numSnapshots; ++s)
    {
        auto& sb = snapButtons[(size_t) s];
        sb.setButtonText ("S" + juce::String (s + 1));
        sb.setTitle ("Voice pad snapshot " + juce::String (s + 1));
        sb.setTooltip ("Click to recall (or store if empty). Shift+click or right-click to save/clear.");
        makeLamp (sb, "key");
        sb.onClick = [this, s]
        {
            const bool shiftDown = juce::ModifierKeys::currentModifiers.isShiftDown();
            handleSnapshotClick (s, shiftDown);
        };
        sb.addMouseListener (this, false);
        addAndMakeVisible (sb);
    }

    glideBox.setTitle ("Snapshot glide automation time");
    glideBox.setTooltip ("Smooth glide time when recalling Voice Pad snapshots. Right-click or choose Custom for any duration.");
    glideBox.addItem ("Instant", 1);
    glideBox.addItem ("0.25 s",  2);
    glideBox.addItem ("0.5 s",   3);
    glideBox.addItem ("1.0 s",   4);
    glideBox.addItem ("2.0 s",   5);
    glideBox.addItem ("4.0 s",   6);
    glideBox.addItem ("Custom...", 7);
    makeClickable (glideBox);
    glideBox.addMouseListener (this, true);
    glideBox.onChange = [this]
    {
        if (glideBox.getSelectedId() == 7)
        {
            refreshFromParams();
            showCustomGlidePopup();
            return;
        }
        static constexpr float kTimes[6] { 0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };
        const int idx = glideBox.getSelectedId() - 1;
        if (juce::isPositiveAndBelow (idx, 6))
            params.glideSec.store (kTimes[idx]);
    };
    addAndMakeVisible (glideBox);

    setTitle (ownerName + " voice pad");
    setWantsKeyboardFocus (true);
    makeClickable (*this);
    setTooltip ("Drag the puck, or use the arrow keys (Shift for fine steps). Double-click the pad or press Home to reset.");
    setSize (preferredWidth, preferredHeight);
    refreshFromParams();
    startTimerHz (30);
}

VoicePadComponent::~VoicePadComponent()
{
    stopTimer();
    glideBox.removeMouseListener (this);
    for (auto& sb : snapButtons)
        sb.removeMouseListener (this);
}

void VoicePadComponent::timerCallback()
{
    const bool nowGliding = params.gliding.load (std::memory_order_acquire);
    const float curX = params.x.load (std::memory_order_relaxed);
    const float curY = params.y.load (std::memory_order_relaxed);
    const int curMode = params.mode.load (std::memory_order_relaxed);
    const int curSnap = params.activeSnapshot.load (std::memory_order_relaxed);
    const bool extChanged = curX != lastTimerX || curY != lastTimerY
                         || curMode != lastTimerMode
                         || curSnap != lastTimerSnap;

    if (nowGliding || wasGliding || extChanged)
    {
        wasGliding = nowGliding;
        refreshFromParams();
    }
}

void VoicePadComponent::handleSnapshotClick (int idx, bool forceSave)
{
    if (! juce::isPositiveAndBelow (idx, VoicePadParams::numSnapshots))
        return;

    if (forceSave || ! params.snapshots[(size_t) idx].saved.load())
        params.saveSnapshot (idx);
    else
        params.triggerSnapshot (idx);

    refreshFromParams();
}

void VoicePadComponent::showSnapshotMenu (int idx)
{
    if (! juce::isPositiveAndBelow (idx, VoicePadParams::numSnapshots))
        return;

    juce::PopupMenu menu;
    const bool saved = params.snapshots[(size_t) idx].saved.load();
    menu.addItem ("Recall snapshot S" + juce::String (idx + 1), saved, false, [this, idx]
    {
        params.triggerSnapshot (idx);
        refreshFromParams();
    });
    menu.addItem (saved ? "Overwrite snapshot S" + juce::String (idx + 1)
                        : "Save current pad to S" + juce::String (idx + 1),
                  [this, idx]
    {
        params.saveSnapshot (idx);
        refreshFromParams();
    });
    menu.addItem ("Clear snapshot S" + juce::String (idx + 1), saved, false, [this, idx]
    {
        params.clearSnapshot (idx);
        refreshFromParams();
    });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (snapButtons[(size_t) idx]));
}

void VoicePadComponent::refreshFromParams()
{
    const int m = params.mode.load();
    lastTimerX = params.x.load();
    lastTimerY = params.y.load();
    lastTimerMode = m;
    lastTimerSnap = params.activeSnapshot.load();

    voiceButton.setToggleState    (m == VoicePadParams::Voice,    juce::dontSendNotification);
    panButton.setToggleState      (m == VoicePadParams::Pan,      juce::dontSendNotification);
    colorButton.setToggleState    (m == VoicePadParams::Color,    juce::dontSendNotification);
    spaceButton.setToggleState    (m == VoicePadParams::Space,    juce::dontSendNotification);
    binauralButton.setToggleState (m == VoicePadParams::Binaural, juce::dontSendNotification);

    bool anyActive = false;
    for (int i = 0; i < VoicePadParams::numModes; ++i)
        anyActive = anyActive || params.isModeActive (i);
    resetModeButton.setEnabled (params.isModeActive (m));
    resetAllButton.setEnabled (anyActive);

    const int activeSnap = params.activeSnapshot.load();
    for (int s = 0; s < VoicePadParams::numSnapshots; ++s)
    {
        const bool isSaved = params.snapshots[(size_t) s].saved.load();
        snapButtons[(size_t) s].setToggleState (isSaved && activeSnap == s, juce::dontSendNotification);
    }

    const float gSec = params.glideSec.load();
    static constexpr float kGlidePresets[6] { 0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };
    int glideId = -1;
    for (int i = 0; i < 6; ++i)
        if (std::abs (gSec - kGlidePresets[i]) < 0.02f)
            glideId = i + 1;
    if (glideId > 0)
        glideBox.setSelectedId (glideId, juce::dontSendNotification);
    else
        glideBox.setText (juce::String (gSec, 2) + " s", juce::dontSendNotification);

    const auto [a, b] = padAxes (m, lastTimerX, lastTimerY);
    setDescription (a.label + " " + a.text() + "  " + b.label + " " + b.text());
    repaint();
}

void VoicePadComponent::setMode (int m)
{
    params.setModeAndSync (m);
    refreshFromParams();
}

void VoicePadComponent::resized()
{
    auto r = getLocalBounds().reduced (12);

    titleRowArea = r.removeFromTop (24);
    {
        auto header = titleRowArea;
        resetAllButton.setBounds  (header.removeFromRight (66).reduced (0, 1));
        header.removeFromRight (6);
        resetModeButton.setBounds (header.removeFromRight (52).reduced (0, 1));
        header.removeFromRight (6);
        presetsButton.setBounds (header.removeFromRight (60).reduced (0, 1));
    }
    r.removeFromTop (8);

    auto tabs = r.removeFromTop (28);
    {
        const int w = tabs.getWidth() / VoicePadParams::numModes;
        voiceButton.setBounds    (tabs.removeFromLeft (w));
        panButton.setBounds      (tabs.removeFromLeft (w));
        colorButton.setBounds    (tabs.removeFromLeft (w));
        spaceButton.setBounds    (tabs.removeFromLeft (w));
        binauralButton.setBounds (tabs);
    }
    r.removeFromTop (10);

    snapshotRowArea = r.removeFromBottom (26);
    r.removeFromBottom (8);

    readoutRowArea = r.removeFromBottom (38);
    r.removeFromBottom (8);

    {
        auto row = snapshotRowArea;
        glideBox.setBounds (row.removeFromRight (88));
        row.removeFromRight (8);
        const int gap = 4;
        const int sw = (row.getWidth() - gap * (VoicePadParams::numSnapshots - 1)) / VoicePadParams::numSnapshots;
        for (int s = 0; s < VoicePadParams::numSnapshots; ++s)
        {
            snapButtons[(size_t) s].setBounds (row.removeFromLeft (sw));
            row.removeFromLeft (gap);
        }
    }

    padBoundsArea = r;
}

void VoicePadComponent::paintOverChildren (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const int activeMode = lastTimerMode;
    juce::TextButton* buttons[VoicePadParams::numModes] {
        &voiceButton, &panButton, &colorButton, &spaceButton, &binauralButton
    };
    for (int m = 0; m < VoicePadParams::numModes; ++m)
    {
        if (! params.isModeActive (m))
            continue;
        const auto b = buttons[m]->getBounds().toFloat();
        g.setColour (m == activeMode ? t.onAccent : t.accent);
        g.fillEllipse (b.getRight() - 9.0f, b.getY() + 5.0f, 4.5f, 4.5f);
    }

    const int activeSnap = params.activeSnapshot.load();
    for (int s = 0; s < VoicePadParams::numSnapshots; ++s)
    {
        if (! params.snapshots[(size_t) s].saved.load())
            continue;
        const auto b = snapButtons[(size_t) s].getBounds().toFloat();
        g.setColour (activeSnap == s ? t.onAccent : t.accent);
        g.fillEllipse (b.getRight() - 7.5f, b.getY() + 4.5f, 4.0f, 4.0f);
    }
}

juce::Rectangle<float> VoicePadComponent::padArea() const
{
    if (! padBoundsArea.isEmpty())
        return padBoundsArea.toFloat().reduced (0.5f);
    return getLocalBounds().reduced (12).withTrimmedTop (70).withTrimmedBottom (48).toFloat().reduced (0.5f);
}

juce::Rectangle<float> VoicePadComponent::travelArea() const
{
    return padArea().reduced (24.0f, 24.0f);
}

void VoicePadComponent::paint (juce::Graphics& g)
{
    const auto& t = Theme::p();
    const auto area = padArea();
    const auto inner = travelArea();
    const int padMode = lastTimerMode;

    // Header title
    {
        auto titleLeft = titleRowArea.withTrimmedRight (194);
        g.setFont (Theme::ui (11.0f, true).withExtraKerningFactor (0.05f));
        g.setColour (t.textFaint);
        const int badgeW = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), "VOICE PAD") + 4;
        g.drawText ("VOICE PAD", titleLeft.removeFromLeft (badgeW), juce::Justification::centredLeft);

        if (ownerTitle.isNotEmpty())
        {
            titleLeft.removeFromLeft (4);
            g.setFont (Theme::ui (12.5f, true));
            g.setColour (t.text);
            g.drawText (ownerTitle, titleLeft, juce::Justification::centredLeft, true);
        }
    }

    // Recessed XY pad canvas
    const auto padBg = t.dark ? t.meterWell.interpolatedWith (t.well, 0.45f) : t.well;
    g.setColour (padBg);
    g.fillRoundedRectangle (area, Theme::panelRadius);
    g.setColour (isMouseOverOrDragging() || hasKeyboardFocus (false)
                     ? t.line.interpolatedWith (t.controlEdge, 0.7f)
                     : t.line);
    g.drawRoundedRectangle (area, Theme::panelRadius, 1.0f);

    // Subtle quarter guide grid + crisp center axes inside the travel zone
    g.setColour (t.line.withAlpha (0.24f));
    g.drawRoundedRectangle (inner, 3.0f, 1.0f);
    for (int i = 1; i < 4; ++i)
    {
        if (i == 2)
            continue;
        const float fx = inner.getX() + inner.getWidth() * (float) i * 0.25f;
        const float fy = inner.getY() + inner.getHeight() * (float) i * 0.25f;
        g.fillRect (fx - 0.5f, inner.getY(), 1.0f, inner.getHeight());
        g.fillRect (inner.getX(), fy - 0.5f, inner.getWidth(), 1.0f);
    }

    g.setColour (t.line.withAlpha (0.72f));
    g.fillRect (inner.getCentreX() - 0.5f, inner.getY(), 1.0f, inner.getHeight());
    g.fillRect (inner.getX(), inner.getCentreY() - 0.5f, inner.getWidth(), 1.0f);

    // Subtle home-origin marker at (0, -1)
    {
        const float hx = inner.getCentreX();
        const float hy = inner.getBottom();
        g.setColour (t.controlEdge.withAlpha (0.45f));
        g.drawEllipse (hx - 3.5f, hy - 3.5f, 7.0f, 7.0f, 1.0f);
    }

    // Corner & axis legends placed cleanly in the outer 24 px margin ring
    g.setFont (Theme::ui (10.0f, true).withExtraKerningFactor (0.05f));
    g.setColour (t.textFaint);
    const auto marginBox = area.reduced (10.0f, 6.0f).toNearestInt();

    if (padMode == VoicePadParams::Color)
    {
        g.drawText ("RADIO",     marginBox, juce::Justification::topLeft);
        g.drawText ("CLOSE MIC", marginBox, juce::Justification::topRight);
        g.drawText ("WARM",      marginBox, juce::Justification::bottomLeft);
        g.drawText ("BRIGHT",    marginBox, juce::Justification::bottomRight);
    }
    else if (padMode == VoicePadParams::Binaural)
    {
        // Subtle 7.1 surround ring + virtual speaker nodes inside the travel box
        const float ringX = inner.getWidth() * 0.46f, ringY = inner.getHeight() * 0.46f;
        const float cx = inner.getCentreX(), cy = inner.getCentreY();
        g.setColour (t.line.withAlpha (0.42f));
        g.drawEllipse (cx - ringX, cy - ringY, ringX * 2.0f, ringY * 2.0f, 1.0f);
        g.drawEllipse (cx - 4.0f, cy - 4.0f, 8.0f, 8.0f, 1.0f);   // listener head origin

        static constexpr float kAnglesDeg[7] { 0.0f, -30.0f, 30.0f, -90.0f, 90.0f, -145.0f, 145.0f };
        g.setColour (t.controlEdge.withAlpha (0.65f));
        for (float deg : kAnglesDeg)
        {
            const float rad = deg * (juce::MathConstants<float>::pi / 180.0f);
            const float sx = cx + std::sin (rad) * ringX;
            const float sy = cy + std::cos (rad) * ringY;   // 0 deg = Front (bottom)
            g.fillEllipse (sx - 2.3f, sy - 2.3f, 4.6f, 4.6f);
        }

        g.setColour (t.textFaint);
        g.drawText ("REAR L",   marginBox, juce::Justification::topLeft);
        g.drawText (juce::String::fromUTF8 ("REAR 180\xc2\xb0"), marginBox, juce::Justification::centredTop);
        g.drawText ("REAR R",   marginBox, juce::Justification::topRight);
        g.drawText ("FRONT L",  marginBox, juce::Justification::bottomLeft);
        g.drawText ("FRONT R",  marginBox, juce::Justification::bottomRight);
    }
    else
    {
        const bool isVoice = padMode == VoicePadParams::Voice;
        const bool isSpace = padMode == VoicePadParams::Space;
        g.drawText (isVoice ? "SLAPBACK ECHO" : isSpace ? "DISTANT ROOM" : "WIDE (200%)",
                    marginBox, juce::Justification::centredTop);

        if (isVoice)
        {
            const juce::String midText = "BRIGHTNESS";
            const int mw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), midText) + 10;
            const juce::Rectangle<float> pill (inner.getCentreX() - (float) mw * 0.5f,
                                               inner.getCentreY() - 15.0f, (float) mw, 13.0f);
            g.setColour (padBg.withAlpha (0.90f));
            g.fillRoundedRectangle (pill, 3.0f);
            g.setColour (t.textFaint);
            g.drawText (midText, pill, juce::Justification::centred);
        }

        g.drawText (isVoice ? "LO" : "LEFT",  marginBox, juce::Justification::bottomLeft);
        g.drawText (isVoice ? "HI" : "RIGHT", marginBox, juce::Justification::bottomRight);
    }

    // Puck + active crosshair projection lines
    const float px = juce::jmap (lastTimerX, -1.0f, 1.0f, inner.getX(), inner.getRight());
    const float py = juce::jmap (lastTimerY, -1.0f, 1.0f, inner.getBottom(), inner.getY());
    const bool active = params.isModeActive (padMode);

    if (active || dragging)
    {
        g.setColour (t.accent.withAlpha (dragging ? 0.30f : 0.14f));
        g.fillRect (px - 0.5f, inner.getY(), 1.0f, inner.getHeight());
        g.fillRect (inner.getX(), py - 0.5f, inner.getWidth(), 1.0f);
    }

    const float r = dragging ? 9.0f : 8.0f;
    if (active || dragging || isMouseOver())
    {
        g.setColour (t.accent.withAlpha (dragging ? 0.24f : 0.14f));
        g.fillEllipse (px - r * 1.9f, py - r * 1.9f, r * 3.8f, r * 3.8f);
    }
    g.setColour (juce::Colours::black.withAlpha (t.dark ? 0.50f : 0.22f));
    g.fillEllipse (px - r, py - r + 1.8f, r * 2.0f, r * 2.0f);
    g.setColour (t.accent);
    g.fillEllipse (px - r, py - r, r * 2.0f, r * 2.0f);
    g.setColour (t.dark ? juce::Colours::white.withAlpha (0.35f) : t.accentEdge);
    g.drawEllipse (px - r, py - r, r * 2.0f, r * 2.0f, 1.3f);
    g.setColour (t.onAccent.withAlpha (0.75f));
    g.fillEllipse (px - 2.2f, py - 2.2f, 4.4f, 4.4f);

    if (hasKeyboardFocus (false))
        Theme::drawFocusRing (g, area.expanded (1.5f), Theme::panelRadius);

    // Bottom parameter readout cards (outside the pad so labels never collide with the puck)
    if (! readoutRowArea.isEmpty())
    {
        const auto [a, b] = padAxes (padMode, lastTimerX, lastTimerY);

        auto row = readoutRowArea;
        const int cellW = (row.getWidth() - 8) / 2;
        auto cellA = row.removeFromLeft (cellW);
        row.removeFromLeft (8);
        auto cellB = row;

        auto drawCell = [&] (juce::Rectangle<int> cell, const juce::String& lbl, const juce::String& val)
        {
            const auto cf = cell.toFloat().reduced (0.5f);
            g.setColour (t.selBg);
            g.fillRoundedRectangle (cf, Theme::controlRadius);
            g.setColour (t.line);
            g.drawRoundedRectangle (cf, Theme::controlRadius, 1.0f);

            auto innerCell = cell.reduced (8, 4);
            g.setFont (Theme::ui (9.5f, true).withExtraKerningFactor (0.04f));
            g.setColour (t.textFaint);
            g.drawText (lbl, innerCell.removeFromTop (12), juce::Justification::centredLeft, true);

            g.setFont (Theme::mono (12.0f));
            g.setColour (active || dragging ? t.text : t.textDim);
            g.drawText (val, innerCell, juce::Justification::centredLeft, true);
        };

        drawCell (cellA, a.label, a.text());
        drawCell (cellB, b.label, b.text());
    }
}

void VoicePadComponent::setFromMouse (juce::Point<float> pos)
{
    const auto inner = travelArea();
    params.setPosition (juce::jmap (pos.x, inner.getX(), inner.getRight(), -1.0f, 1.0f),
                        juce::jmap (pos.y, inner.getBottom(), inner.getY(), -1.0f, 1.0f));
    refreshFromParams();
}

void VoicePadComponent::nudge (float dx, float dy)
{
    // Repeated arrow steps must land on the brightness/echo boundary exactly.
    const float y = params.y.load() + dy;
    params.setPosition (params.x.load() + dx, dy != 0 && std::abs (y) < 1.0e-6f ? 0.0f : y);
    refreshFromParams();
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

void VoicePadComponent::showCustomGlidePopup()
{
    juce::Component::SafePointer<VoicePadComponent> safe (this);
    showCustomValuePopup (
        &glideBox, glideBox.getScreenBounds(),
        "Snapshot glide time",
        juce::String (params.glideSec.load(), 2) + " s",
        "0.0 .. 10.0 s",
        [safe] (const juce::String& txt)
        {
            if (safe == nullptr) return;
            const auto t = txt.trim();
            const float sec = t.equalsIgnoreCase ("instant") || t.equalsIgnoreCase ("off")
                            ? 0.0f
                            : juce::jlimit (0.0f, 10.0f, t.getFloatValue());
            safe->params.glideSec.store (sec);
            safe->refreshFromParams();
        },
        [safe]
        {
            if (safe == nullptr) return;
            safe->params.glideSec.store (0.5f);
            safe->refreshFromParams();
        });
}

void VoicePadComponent::showCustomAxisPopup (bool isYAxis)
{
    const auto axes = padAxes (lastTimerMode, lastTimerX, lastTimerY);
    const auto& axis = isYAxis ? axes.second : axes.first;
    auto row = readoutRowArea;
    const auto first = row.removeFromLeft ((row.getWidth() - 8) / 2);
    row.removeFromLeft (8);

    juce::Component::SafePointer<VoicePadComponent> safe (this);
    showCustomValuePopup (
        this, localAreaToGlobal (isYAxis ? row : first), axis.label, axis.text(), axis.hint(),
        [safe, mode = lastTimerMode, axis, isYAxis] (const juce::String& txt)
        {
            if (safe == nullptr || safe->params.mode.load() != mode) return;
            juce::Point<float> pos { safe->params.x.load(), safe->params.y.load() };
            if (axis.apply (txt, pos, isYAxis))
            {
                safe->params.setPosition (pos.x, pos.y);
                safe->refreshFromParams();
            }
        },
        [safe, mode = lastTimerMode, isYAxis]
        {
            if (safe == nullptr || safe->params.mode.load() != mode) return;
            juce::Point<float> pos { safe->params.x.load(), safe->params.y.load() };
            if (mode == VoicePadParams::Binaural)
            {
                const auto distance = PadAxis::distanceFromCentre (pos);
                if (isYAxis && distance > 0) pos /= distance;
                else pos = { 0, isYAxis ? -1.0f : -distance };
            }
            else if (isYAxis) pos.y = -1.0f;
            else              pos.x = 0.0f;
            safe->params.setPosition (pos.x, pos.y);
            safe->refreshFromParams();
        });
}

void VoicePadComponent::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (e.eventComponent == &glideBox || glideBox.isParentOf (e.eventComponent))
        {
            showCustomGlidePopup();
            return;
        }
        for (int s = 0; s < VoicePadParams::numSnapshots; ++s)
        {
            if (e.eventComponent == &snapButtons[(size_t) s])
            {
                showSnapshotMenu (s);
                return;
            }
        }
        if (e.eventComponent == this && readoutRowArea.contains (e.getPosition()))
        {
            showCustomAxisPopup (e.getPosition().x >= readoutRowArea.getCentreX());
            return;
        }
        if (e.eventComponent == this && padArea().contains (e.position))
        {
            showCustomAxisPopup (false);
            return;
        }
        return;
    }

    if (e.eventComponent == this && padArea().contains (e.position))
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

void VoicePadComponent::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        return;
    if (readoutRowArea.contains (e.getPosition()))
    {
        showCustomAxisPopup (e.getPosition().x >= readoutRowArea.getCentreX());
        return;
    }
    if (padArea().contains (e.position))
    {
        params.setPosition (0.0f, -1.0f);
        refreshFromParams();
    }
}
