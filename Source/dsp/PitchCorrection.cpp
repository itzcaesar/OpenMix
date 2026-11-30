#include "dsp/PitchCorrection.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace omx
{
namespace
{
    int wrapMod12 (int x) noexcept
    {
        const int r = x % 12;
        return r < 0 ? r + 12 : r;
    }

    float flushDenormal (float v) noexcept
    {
        return (std::abs (v) < 1.0e-18f || ! std::isfinite (v)) ? 0.0f : v;
    }

    float median3 (float a, float b, float c) noexcept
    {
        return std::max (std::min (a, b), std::min (std::max (a, b), c));
    }

    float catmullRom (const std::vector<float>& buf, int mask, double pos) noexcept
    {
        const double fl = std::floor (pos);
        const int64_t i1 = (int64_t) fl;
        const float t = (float) (pos - fl);

        const float y0 = buf[(size_t) ((i1 - 1) & mask)];
        const float y1 = buf[(size_t) (i1 & mask)];
        const float y2 = buf[(size_t) ((i1 + 1) & mask)];
        const float y3 = buf[(size_t) ((i1 + 2) & mask)];

        const float t2 = t * t;
        const float t3 = t2 * t;
        return 0.5f * ((2.0f * y1)
                       + (-y0 + y2) * t
                       + (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3) * t2
                       + (-y0 + 3.0f * y1 - 3.0f * y2 + y3) * t3);
    }
}

std::array<bool, 12> notesForScale (int rootKeyC0, ScaleType scale) noexcept
{
    std::array<bool, 12> notes {};
    if (scale == ScaleType::Chromatic || scale == ScaleType::Custom)
    {
        notes.fill (true);
        return notes;
    }

    const int root = wrapMod12 (rootKeyC0);
    auto setIntervals = [&] (std::initializer_list<int> steps)
    {
        for (int s : steps)
            notes[(size_t) wrapMod12 (root + s)] = true;
    };

    switch (scale)
    {
        case ScaleType::Major:           setIntervals ({ 0, 2, 4, 5, 7, 9, 11 }); break;
        case ScaleType::NaturalMinor:    setIntervals ({ 0, 2, 3, 5, 7, 8, 10 }); break;
        case ScaleType::HarmonicMinor:   setIntervals ({ 0, 2, 3, 5, 7, 8, 11 }); break;
        case ScaleType::PentatonicMajor: setIntervals ({ 0, 2, 4, 7, 9 });        break;
        case ScaleType::PentatonicMinor: setIntervals ({ 0, 3, 5, 7, 10 });       break;
        case ScaleType::Blues:           setIntervals ({ 0, 3, 5, 6, 7, 10 });    break;
        case ScaleType::Dorian:          setIntervals ({ 0, 2, 3, 5, 7, 9, 10 }); break;
        case ScaleType::Chromatic:
        case ScaleType::Custom:
            notes.fill (true);
            break;
    }
    return notes;
}

void PitchCorrector::ChannelState::allocate (int size)
{
    cbAudio.assign ((size_t) size, 0.0f);
    cbOut.assign ((size_t) size, 0.0f);
}

void PitchCorrector::ChannelState::clear() noexcept
{
    std::fill (cbAudio.begin(), cbAudio.end(), 0.0f);
    std::fill (cbOut.begin(), cbOut.end(), 0.0f);
}

void PitchCorrector::prepare (double sampleRate, bool lowLatencyMode)
{
    fs = (std::isfinite (sampleRate) && sampleRate > 0.0)
             ? std::clamp (sampleRate, 16000.0, 192000.0)
             : 48000.0;
    lowLatency = lowLatencyMode;

    const int rateScale = (fs >= 140000.0) ? 4 : (fs >= 70000.0 ? 2 : 1);
    cbSize = 4096 * rateScale;
    cbMask = cbSize - 1;

    if (lowLatency)
    {
        yinHalf = 640 * rateScale;
        fftSize = 2048 * rateScale;
        inLookahead = 640 * rateScale;
        outLookahead = 640 * rateScale;
        nMax = std::min (yinHalf - 2, (int) std::floor (fs / 75.0));
    }
    else
    {
        yinHalf = 1024 * rateScale;
        fftSize = 4096 * rateScale;
        inLookahead = 1024 * rateScale;
        outLookahead = 1024 * rateScale;
        nMax = std::min (yinHalf - 2, (int) std::floor (fs / 48.0));
    }

    latencySamples = inLookahead + outLookahead;
    hopSize = 128 * rateScale;
    nMin = std::clamp ((int) std::ceil (fs / 950.0), 4, std::max (4, nMax - 2));

    const int fftOrder = (int) std::bit_width ((unsigned) fftSize) - 1;
    fft = std::make_unique<juce::dsp::FFT> (fftOrder);
    fftBufA.assign ((size_t) (2 * fftSize), 0.0f);
    fftBufB.assign ((size_t) (2 * fftSize), 0.0f);
    yinDet.assign ((size_t) (2 * yinHalf), 0.0f);
    yinCumSq.assign ((size_t) (2 * yinHalf + 1), 0.0);
    yinDiff.assign ((size_t) yinHalf, 0.0f);
    yinCmndf.assign ((size_t) yinHalf, 1.0f);
    cbWeight.assign ((size_t) cbSize, 0.0f);

    paramSlewCoeff = 1.0 - std::exp (-1.0 / (0.0018 * fs));
    wetSlewCoeff   = (float) (1.0 - std::exp (-1.0 / (0.0040 * fs)));

    for (auto& ch : channels)
        ch.allocate (cbSize);

    reset();
    prepared = true;
}

void PitchCorrector::reset() noexcept
{
    std::fill (cbWeight.begin(), cbWeight.end(), 0.0f);
    for (auto& ch : channels)
        ch.clear();

    sampleCounter = 0;
    lastEpochPos = -(double) inLookahead;
    epochLocked = false;
    epochs.fill (0.0);
    epochWrite = 0;
    epochCount = 0;
    nextOutGrainCenter = (double) outLookahead;

    pitchHist.fill (0.0f);
    pitchHistCount = 0;
    isVoiced = false;
    wasVoiced = false;
    lockedTargetMidi = 69;
    hasLockedTarget = false;
    robotOctave = 0;
    hasRobotOctave = false;

    inPitch = 0.0f;
    outPitch = 0.0f;
    conf = 0.0f;
    smoothedDeltaSemi = 0.0f;
    sustainedEnv = 0.0f;
    lfoPhase = 0.0f;

    targetInPeriod = std::clamp (fs / 220.0, (double) nMin, (double) nMax);
    curInPeriod = targetInPeriod;
    targetPitchRatio = 1.0;
    curPitchRatio = 1.0;
    targetFormantRatio = 1.0;
    curFormantRatio = 1.0;
    targetWetBlend = 0.0f;
    curWetBlend = 0.0f;

    detectedMidiNote.store (69.0f, std::memory_order_relaxed);
    correctedMidiNote.store (69.0f, std::memory_order_relaxed);
    centsError.store (0.0f, std::memory_order_relaxed);
    voicedConfidence.store (0.0f, std::memory_order_relaxed);
}

void PitchCorrector::detectPitchAndUpdateTargets (int activeChannels, const PitchCorrectionSettings& settings) noexcept
{
    const int winLen = 2 * yinHalf;
    const int64_t startPos = sampleCounter - winLen + 1;

    double mean = 0.0;
    if (activeChannels == 1)
    {
        for (int j = 0; j < winLen; ++j)
        {
            const float x = channels[0].cbAudio[(size_t) ((startPos + j) & cbMask)];
            yinDet[(size_t) j] = x;
            mean += x;
        }
    }
    else
    {
        for (int j = 0; j < winLen; ++j)
        {
            const size_t idx = (size_t) ((startPos + j) & cbMask);
            const float x = 0.5f * (channels[0].cbAudio[idx] + channels[1].cbAudio[idx]);
            yinDet[(size_t) j] = x;
            mean += x;
        }
    }

    const float meanF = (float) (mean / (double) winLen);
    for (int j = 0; j < winLen; ++j)
        yinDet[(size_t) j] -= meanF;

    double sigSq = 0.0;
    double diffSq = 0.0;
    for (int j = yinHalf; j < winLen; ++j)
    {
        const float cur = yinDet[(size_t) j];
        const float d = cur - yinDet[(size_t) (j - 1)];
        sigSq += (double) cur * (double) cur;
        diffSq += (double) d * (double) d;
    }

    const float rms = (float) std::sqrt (sigSq / (double) yinHalf);
    const float hfRatio = (float) (diffSq / (sigSq + 1.0e-12));

    yinCumSq[0] = 0.0;
    for (int j = 0; j < winLen; ++j)
    {
        const double v = (double) yinDet[(size_t) j];
        yinCumSq[(size_t) (j + 1)] = yinCumSq[(size_t) j] + v * v;
    }

    const double E0 = yinCumSq[(size_t) yinHalf];
    const float aref = std::clamp (settings.concertAHz, 400.0f, 480.0f);

    float medSemi = inPitch;
    bool detectedNow = false;
    float confNow = 0.0f;

    if (rms >= 1.5e-4f && hfRatio < 0.60f && E0 >= 1.0e-9)
    {
        std::fill (fftBufA.begin(), fftBufA.end(), 0.0f);
        std::fill (fftBufB.begin(), fftBufB.end(), 0.0f);
        std::copy_n (yinDet.data(), yinHalf, fftBufA.data());
        std::copy_n (yinDet.data(), winLen, fftBufB.data());

        fft->performRealOnlyForwardTransform (fftBufA.data(), true);
        fft->performRealOnlyForwardTransform (fftBufB.data(), true);

        const int halfBins = fftSize / 2 + 1;
        for (int k = 0; k < halfBins; ++k)
        {
            const float ar = fftBufA[(size_t) (2 * k)];
            const float ai = fftBufA[(size_t) (2 * k + 1)];
            const float br = fftBufB[(size_t) (2 * k)];
            const float bi = fftBufB[(size_t) (2 * k + 1)];
            fftBufA[(size_t) (2 * k)]     = ar * br + ai * bi;
            fftBufA[(size_t) (2 * k + 1)] = ar * bi - ai * br;
        }
        std::fill (fftBufA.begin() + 2 * halfBins, fftBufA.end(), 0.0f);
        fft->performRealOnlyInverseTransform (fftBufA.data());

        if (std::abs ((double) fftBufA[0]) > 1.0e-12)
        {
            const double corrScale = E0 / (double) fftBufA[0];
            double runSum = 0.0;
            yinDiff[0] = 0.0f;
            yinCmndf[0] = 1.0f;

            const int maxTau = std::min (yinHalf - 1, nMax + 1);
            for (int tau = 1; tau <= maxTau; ++tau)
            {
                const double Etau = yinCumSq[(size_t) (tau + yinHalf)] - yinCumSq[(size_t) tau];
                const double Rtau = (double) fftBufA[(size_t) tau] * corrScale;
                const float d = (float) std::max (0.0, E0 + Etau - 2.0 * Rtau);
                yinDiff[(size_t) tau] = d;
                runSum += (double) d;
                yinCmndf[(size_t) tau] = (runSum > 1.0e-12) ? (float) ((double) d * (double) tau / runSum) : 1.0f;
            }

            constexpr float kYinThresh = 0.15f;
            int bestTau = -1;
            for (int tau = nMin; tau <= nMax; ++tau)
            {
                if (yinCmndf[(size_t) tau] < kYinThresh)
                {
                    while (tau + 1 <= nMax && yinCmndf[(size_t) (tau + 1)] <= yinCmndf[(size_t) tau])
                        ++tau;
                    bestTau = tau;
                    break;
                }
            }

            if (bestTau < 0)
            {
                float minVal = 1.0f;
                int minTau = nMin;
                for (int tau = nMin; tau <= nMax; ++tau)
                {
                    if (yinCmndf[(size_t) tau] < minVal)
                    {
                        minVal = yinCmndf[(size_t) tau];
                        minTau = tau;
                    }
                }
                if (minVal < 0.28f)
                    bestTau = minTau;
            }

            if (bestTau >= nMin && bestTau <= nMax)
            {
                // Octave/subharmonic stability check: when already voiced, avoid locking onto 2x or 0.5x
                // period glitches if the previous period neighborhood has strong CMNDF support.
                if (wasVoiced && curInPeriod >= (double) nMin && curInPeriod <= (double) nMax)
                {
                    const double ratio = (double) bestTau / curInPeriod;
                    if (ratio > 1.85 && ratio < 2.15)
                    {
                        const int center = std::clamp ((int) std::lround (curInPeriod), nMin, maxTau);
                        int altTau = -1;
                        float altMin = 1.0f;
                        for (int t = std::max (nMin, center - 4); t <= std::min (nMax, center + 4); ++t)
                        {
                            if (yinCmndf[(size_t) t] < altMin)
                            {
                                altMin = yinCmndf[(size_t) t];
                                altTau = t;
                            }
                        }
                        if (altTau >= nMin && altMin < std::min (0.24f, yinCmndf[(size_t) bestTau] + 0.08f))
                            bestTau = altTau;
                    }
                }

                double refinedLag = (double) bestTau;
                if (bestTau > 1 && bestTau < maxTau)
                {
                    const float d0 = yinDiff[(size_t) (bestTau - 1)];
                    const float d1 = yinDiff[(size_t) bestTau];
                    const float d2 = yinDiff[(size_t) (bestTau + 1)];
                    const float denom = 2.0f * (d0 - 2.0f * d1 + d2);
                    if (denom > 1.0e-12f)
                    {
                        const float delta = std::clamp ((d0 - d2) / denom, -0.5f, 0.5f);
                        refinedLag = std::clamp ((double) bestTau + (double) delta, (double) nMin, (double) nMax);
                    }
                }

                confNow = std::clamp (1.0f - yinCmndf[(size_t) bestTau], 0.0f, 1.0f);
                const float rawSemi = (float) (12.0 * std::log2 ((fs / refinedLag) / (double) aref));
                if (std::isfinite (rawSemi))
                {
                    pitchHist[(size_t) (pitchHistCount % 3)] = rawSemi;
                    ++pitchHistCount;
                    medSemi = (pitchHistCount >= 3)
                                  ? median3 (pitchHist[0], pitchHist[1], pitchHist[2])
                                  : rawSemi;
                    detectedNow = std::isfinite (medSemi);
                }
            }
        }
    }

    if (! detectedNow)
    {
        pitchHistCount = 0;
        confNow = 0.0f;
    }

    isVoiced = detectedNow;
    conf = confNow;

    const float hopDt = (float) hopSize / (float) fs;
    const float amount = std::clamp (settings.amount, 0.0f, 1.0f);
    const float humanize = std::clamp (settings.humanize, 0.0f, 1.0f);
    const float transpose = std::clamp (settings.transposeSemitones, -12.0f, 12.0f);
    const float formantShift = std::clamp (settings.formantShiftSemitones, -12.0f, 12.0f);
    const float vibDepth = std::clamp (settings.vibratoDepth, 0.0f, 1.0f);
    const float vibRate = std::clamp (settings.vibratoRateHz, 0.5f, 15.0f);

    lfoPhase += vibRate * hopDt;
    if (lfoPhase >= 1.0f)
        lfoPhase -= std::floor (lfoPhase);
    const float lfoSemi = vibDepth * 0.5f * std::sin (2.0f * std::numbers::pi_v<float> * lfoPhase);

    targetFormantRatio = std::clamp (std::pow (2.0, (double) formantShift / 12.0), 0.25, 4.0);

    if (isVoiced)
    {
        inPitch = medSemi;
        targetInPeriod = std::clamp (fs / ((double) aref * std::pow (2.0, (double) inPitch / 12.0)),
                                     (double) nMin, (double) nMax);
        const float inMidi = 69.0f + inPitch;

        int prevTarget = lockedTargetMidi;
        float targetMidi = inMidi;

        if (settings.robotMode)
        {
            const int rootMidiBase = 60 + wrapMod12 (settings.rootKeyC0);
            if (! hasRobotOctave)
            {
                robotOctave = (int) std::lround ((inMidi - (float) rootMidiBase) / 12.0f);
                hasRobotOctave = true;
            }
            const int chosen = rootMidiBase + 12 * robotOctave;
            lockedTargetMidi = chosen;
            hasLockedTarget = true;
            targetMidi = (float) chosen;
        }
        else
        {
            hasRobotOctave = false;
            bool anyEnabled = false;
            for (int m = 0; m < 12; ++m)
                if (settings.noteMask[(size_t) m] >= 0) { anyEnabled = true; break; }

            auto noteEnabled = [&] (int pc) noexcept -> bool
            {
                return ! anyEnabled || settings.noteMask[(size_t) wrapMod12 (pc)] >= 0;
            };

            const int baseMidi = (int) std::floor (inMidi);
            int nearest = baseMidi;
            float bestDist = 1.0e9f;
            for (int m = baseMidi - 12; m <= baseMidi + 12; ++m)
            {
                if (! noteEnabled (m))
                    continue;
                const float d = std::abs ((float) m - inMidi);
                if (d < bestDist)
                {
                    bestDist = d;
                    nearest = m;
                }
            }

            int chosen = nearest;
            if (hasLockedTarget && noteEnabled (lockedTargetMidi))
            {
                const float lockedDist = std::abs ((float) lockedTargetMidi - inMidi);
                if (bestDist >= lockedDist - 0.16f)
                    chosen = lockedTargetMidi;
            }
            lockedTargetMidi = chosen;
            hasLockedTarget = true;
            targetMidi = (float) chosen;
        }

        if (wasVoiced && lockedTargetMidi == prevTarget)
            sustainedEnv += (1.0f - sustainedEnv) * (1.0f - std::exp (-hopDt / 0.060f));
        else
            sustainedEnv = 0.0f;

        float rawDelta = (targetMidi - inMidi) * amount;
        if (! settings.robotMode && std::abs (targetMidi - inMidi) < 0.40f)
        {
            const float devNorm = std::abs (targetMidi - inMidi) / 0.40f;
            const float relax = 1.0f - 0.55f * humanize * sustainedEnv * (1.0f - devNorm);
            rawDelta *= std::clamp (relax, 0.25f, 1.0f);
        }

        const float tau = std::max (0.0f, settings.retuneSpeedMs) * 0.001f + humanize * sustainedEnv * 0.180f;
        if (! wasVoiced)
        {
            smoothedDeltaSemi = (tau < 0.004f) ? rawDelta : rawDelta * 0.65f;
            curInPeriod = targetInPeriod;
        }
        else
        {
            const float alpha = (tau <= 0.0005f) ? 1.0f : (1.0f - std::exp (-hopDt / tau));
            smoothedDeltaSemi += alpha * (rawDelta - smoothedDeltaSemi);
        }

        const float totalShift = std::clamp (smoothedDeltaSemi + transpose + lfoSemi, -24.0f, 24.0f);
        outPitch = inPitch + totalShift;
        targetPitchRatio = std::clamp (std::pow (2.0, (double) totalShift / 12.0), 0.25, 4.0);

        if (! wasVoiced)
        {
            epochLocked = false;
            curPitchRatio = targetPitchRatio;
            curFormantRatio = targetFormantRatio;
        }

        const bool neutral = (amount < 1.0e-4f
                              && std::abs (transpose) < 1.0e-3f
                              && std::abs (formantShift) < 1.0e-3f
                              && vibDepth < 1.0e-4f
                              && ! settings.robotMode);
        const float userMix = std::clamp (settings.mix, 0.0f, 1.0f);
        targetWetBlend = neutral ? 0.0f : userMix;
    }
    else
    {
        sustainedEnv *= 0.5f;
        hasLockedTarget = false;
        epochLocked = false;
        targetPitchRatio = 1.0;
        targetWetBlend = 0.0f;
    }

    wasVoiced = isVoiced;

    detectedMidiNote.store (69.0f + inPitch, std::memory_order_relaxed);
    correctedMidiNote.store (69.0f + outPitch, std::memory_order_relaxed);
    centsError.store (std::clamp ((outPitch - inPitch) * 100.0f, -1200.0f, 1200.0f), std::memory_order_relaxed);
    voicedConfidence.store (conf, std::memory_order_relaxed);
}

void PitchCorrector::advanceEpochs (int activeChannels) noexcept
{
    if (lastEpochPos < (double) (sampleCounter - cbSize / 2) || lastEpochPos > (double) (sampleCounter - 4))
        lastEpochPos = (double) (sampleCounter - inLookahead) - curInPeriod;

    auto monoAt = [&] (int64_t idx) noexcept -> float
    {
        const size_t m = (size_t) (idx & cbMask);
        return activeChannels == 2
                   ? 0.5f * (channels[0].cbAudio[m] + channels[1].cbAudio[m])
                   : channels[0].cbAudio[m];
    };

    int safety = 0;
    while ((double) sampleCounter - lastEpochPos >= curInPeriod * 1.50 + 4.0 && safety++ < 8)
    {
        const double expected = lastEpochPos + curInPeriod;
        if (! isVoiced)
        {
            lastEpochPos = expected;
            continue;
        }

        if (! epochLocked)
        {
            const double searchBase = (double) (sampleCounter - inLookahead);
            const int halfRange = std::clamp ((int) (0.55 * curInPeriod), 2, inLookahead / 2);
            int64_t sLo = std::max (sampleCounter - cbSize + 8, (int64_t) std::floor (searchBase) - halfRange);
            int64_t sHi = std::min (sampleCounter - 3, (int64_t) std::ceil (searchBase) + halfRange);
            if (sLo >= sHi)
            {
                lastEpochPos = (double) (sampleCounter - inLookahead);
                epochLocked = true;
                continue;
            }

            int64_t bestIdx = (sLo + sHi) / 2;
            float bestVal = -1.0e9f;
            for (int64_t idx = sLo; idx <= sHi; ++idx)
            {
                const float v = monoAt (idx);
                if (v > bestVal)
                {
                    bestVal = v;
                    bestIdx = idx;
                }
            }

            double subDelta = 0.0;
            if (bestIdx > sLo && bestIdx < sHi)
            {
                const float y0 = monoAt (bestIdx - 1);
                const float y1 = monoAt (bestIdx);
                const float y2 = monoAt (bestIdx + 1);
                const float denom = 2.0f * (y0 - 2.0f * y1 + y2);
                if (std::abs (denom) > 1.0e-12f)
                    subDelta = std::clamp ((double) (y0 - y2) / (double) denom, -0.5, 0.5);
            }

            lastEpochPos = (double) bestIdx + subDelta;
            epochs[(size_t) epochWrite] = lastEpochPos;
            epochWrite = (epochWrite + 1) & 63;
            epochCount = std::min (epochCount + 1, 64);
            epochLocked = true;

            if (curWetBlend < 0.05f)
            {
                const double T_out = std::clamp (curInPeriod / curPitchRatio, 8.0, (double) (cbSize / 4));
                nextOutGrainCenter = std::clamp (lastEpochPos + (double) latencySamples,
                                                 (double) (sampleCounter + 2),
                                                 (double) (sampleCounter + outLookahead) + T_out);
            }
        }
        else
        {
            const int searchR = std::clamp ((int) (0.22 * curInPeriod), 2, 160);
            const int halfWin = std::clamp ((int) (0.25 * curInPeriod), 4, inLookahead / 3);
            const int step = std::max (1, (2 * halfWin) / 32);
            const int64_t prevCenter = (int64_t) std::llround (lastEpochPos);
            const int64_t expCenter = (int64_t) std::llround (expected);

            int bestD = 0;
            double bestScore = -1.0e30;
            const int64_t maxCand = sampleCounter - 3 - halfWin;
            const int64_t minCand = sampleCounter - cbSize + 8 + halfWin;

            for (int d = -searchR; d <= searchR; ++d)
            {
                const int64_t cand = expCenter + d;
                if (cand < minCand || cand > maxCand)
                    continue;

                double dot = 0.0;
                for (int w = -halfWin; w <= halfWin; w += step)
                    dot += (double) monoAt (prevCenter + w) * (double) monoAt (cand + w);

                const double normD = (double) d / (double) searchR;
                const double score = dot * (1.0 - 0.05 * normD * normD);
                if (score > bestScore)
                {
                    bestScore = score;
                    bestD = d;
                }
            }

            int64_t bestCand = std::clamp (expCenter + bestD, minCand, maxCand);
            double subDelta = 0.0;
            if (bestD > -searchR && bestD < searchR && bestCand > minCand && bestCand < maxCand)
            {
                auto corrAt = [&] (int64_t cand) noexcept -> double
                {
                    double dot = 0.0;
                    for (int w = -halfWin; w <= halfWin; w += step)
                        dot += (double) monoAt (prevCenter + w) * (double) monoAt (cand + w);
                    return dot;
                };
                const double c0 = corrAt (bestCand - 1);
                const double c1 = corrAt (bestCand);
                const double c2 = corrAt (bestCand + 1);
                const double denom = 2.0 * (c0 - 2.0 * c1 + c2);
                if (std::abs (denom) > 1.0e-12)
                    subDelta = std::clamp ((c0 - c2) / denom, -0.5, 0.5);
            }

            lastEpochPos = (double) bestCand + subDelta;
            epochs[(size_t) epochWrite] = lastEpochPos;
            epochWrite = (epochWrite + 1) & 63;
            epochCount = std::min (epochCount + 1, 64);
        }
    }
}

void PitchCorrector::scheduleOutputGrain (int activeChannels, bool formantPreserve) noexcept
{
    const double T_out = std::clamp (curInPeriod / curPitchRatio, 8.0, (double) (cbSize / 4));
    if (nextOutGrainCenter < (double) (sampleCounter + 2)
        || nextOutGrainCenter > (double) (sampleCounter + outLookahead) + T_out * 2.0)
    {
        nextOutGrainCenter = (double) (sampleCounter + outLookahead);
    }

    int safety = 0;
    while (nextOutGrainCenter <= (double) (sampleCounter + outLookahead) && safety++ < 16)
    {
        const double outCenter = nextOutGrainCenter;
        const double idealInCenter = outCenter - (double) latencySamples;

        double inCenter = idealInCenter;
        if (isVoiced && epochLocked && epochCount > 0)
        {
            double bestEp = idealInCenter;
            double bestDist = 1.0e30;
            for (int i = 0; i < epochCount; ++i)
            {
                const double ep = epochs[(size_t) i];
                const double d = std::abs (ep - idealInCenter);
                if (d < bestDist)
                {
                    bestDist = d;
                    bestEp = ep;
                }
            }
            if (bestDist <= curInPeriod * 1.25)
                inCenter = bestEp;
        }

        const double grainStep = std::clamp ((formantPreserve ? 1.0 : curPitchRatio) * curFormantRatio, 0.25, 4.0);
        const double maxPulseHalf = 1.18 * curInPeriod / grainStep;
        const double halfSpan = std::clamp (std::min (T_out, maxPulseHalf), 4.0, (double) (outLookahead - 4));
        const float energyComp = (T_out > maxPulseHalf * 1.05)
                                     ? (float) std::sqrt (std::min (2.0, T_out / halfSpan))
                                     : 1.0f;
        const float aaBlend = (float) std::clamp ((grainStep - 1.05) * 0.45, 0.0, 0.5);

        const int64_t idxStart = std::max (sampleCounter + 1, (int64_t) std::ceil (outCenter - halfSpan));
        const int64_t idxEnd   = (int64_t) std::floor (outCenter + halfSpan);
        const double minSrc = (double) (sampleCounter - cbSize + 8);
        const double maxSrc = (double) (sampleCounter - 3);

        for (int64_t outIdx = idxStart; outIdx <= idxEnd; ++outIdx)
        {
            const double rel = (double) outIdx - outCenter;
            const double u = rel / halfSpan;
            if (std::abs (u) >= 1.0)
                continue;

            const float w = 0.5f + 0.5f * std::cos ((float) (std::numbers::pi * u));
            const double srcPos = std::clamp (inCenter + rel * grainStep, minSrc, maxSrc);
            const size_t om = (size_t) (outIdx & cbMask);

            for (int c = 0; c < activeChannels; ++c)
            {
                auto& ch = channels[(size_t) c];
                float val = catmullRom (ch.cbAudio, cbMask, srcPos);
                if (aaBlend > 0.0f)
                {
                    const float vm = catmullRom (ch.cbAudio, cbMask, std::clamp (srcPos - 0.5 * grainStep, minSrc, maxSrc));
                    const float vp = catmullRom (ch.cbAudio, cbMask, std::clamp (srcPos + 0.5 * grainStep, minSrc, maxSrc));
                    val = val * (1.0f - aaBlend) + (0.25f * vm + 0.5f * val + 0.25f * vp) * aaBlend;
                }
                ch.cbOut[om] = flushDenormal (ch.cbOut[om] + val * w * energyComp);
            }
            cbWeight[om] += w;
        }

        nextOutGrainCenter += T_out;
    }
}

void PitchCorrector::process (float* left, float* right, int numSamples, const PitchCorrectionSettings& settings) noexcept
{
    if (! prepared || left == nullptr || right == nullptr || numSamples <= 0)
        return;

    bool stereoSeparate = (left != right);
    if (stereoSeparate)
    {
        stereoSeparate = false;
        for (int i = 0; i < numSamples; ++i)
        {
            if (std::abs (left[i] - right[i]) > 1.0e-7f)
            {
                stereoSeparate = true;
                break;
            }
        }
    }
    const int activeChannels = stereoSeparate ? 2 : 1;

    for (int sample = 0; sample < numSamples; ++sample)
    {
        const float rawL = std::isfinite (left[sample]) ? left[sample] : 0.0f;
        const float rawR = stereoSeparate && std::isfinite (right[sample]) ? right[sample] : rawL;

        const size_t wrMask = (size_t) (sampleCounter & cbMask);
        channels[0].cbAudio[wrMask] = rawL;
        if (activeChannels == 2)
            channels[1].cbAudio[wrMask] = rawR;

        if (((sampleCounter + 1) % hopSize) == 0 && (sampleCounter + 1) >= (int64_t) (2 * yinHalf))
            detectPitchAndUpdateTargets (activeChannels, settings);

        curInPeriod     += paramSlewCoeff * (targetInPeriod - curInPeriod);
        curPitchRatio   += paramSlewCoeff * (targetPitchRatio - curPitchRatio);
        curFormantRatio += paramSlewCoeff * (targetFormantRatio - curFormantRatio);
        curWetBlend     += wetSlewCoeff * (targetWetBlend - curWetBlend);

        if (sampleCounter >= (int64_t) inLookahead)
            advanceEpochs (activeChannels);

        if (curWetBlend > 1.0e-4f || targetWetBlend > 1.0e-4f)
            scheduleOutputGrain (activeChannels, settings.formantPreserve);

        const size_t rdMask = wrMask;
        const float wSum = cbWeight[rdMask];
        cbWeight[rdMask] = 0.0f;
        const float invW = 1.0f / std::max (wSum, 0.65f);
        const size_t dryMask = (size_t) ((sampleCounter - latencySamples) & cbMask);

        for (int c = 0; c < activeChannels; ++c)
        {
            auto& ch = channels[(size_t) c];
            const float wet = flushDenormal (ch.cbOut[rdMask] * invW);
            ch.cbOut[rdMask] = 0.0f;
            const float dry = (sampleCounter >= latencySamples) ? ch.cbAudio[dryMask] : 0.0f;
            const float out = flushDenormal (dry + curWetBlend * (wet - dry));
            if (c == 0)
                left[sample] = out;
            else
                right[sample] = out;
        }

        if (activeChannels == 1)
            right[sample] = left[sample];

        ++sampleCounter;
    }
}
}
