#pragma once

// Built-in strip processors: gate, compressor, 8-band EQ, de-esser.
// Plain C++, allocation-free in process(), so they are real-time safe and unit-testable.
// Each process() works in place on a stereo pair and returns its lowest gain in the block
// (1 = untouched), which the UI shows as a gain-reduction meter.

#include "dsp/Biquad.h"
#include "dsp/EqBands.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace omx
{
    inline float toDb (float gain) noexcept    { return 20.0f * std::log10 (std::max (gain, 1.0e-6f)); }
    inline float toGain (float db) noexcept    { return std::pow (10.0f, db / 20.0f); }
    inline float coeff (double fs, double ms)  { return (float) std::exp (-1.0 / (0.001 * ms * fs)); }

    // Fast IEEE-754 log2/exp2 for per-sample dB/gain inner loops (error < ~0.002 dB).
    inline float fastLog2 (float x) noexcept
    {
        const uint32_t bits = std::bit_cast<uint32_t> (std::max (x, 1.0e-6f));
        const int exp = (int) ((bits >> 23) & 0xff) - 127;
        const float m = std::bit_cast<float> ((bits & 0x007fffffu) | 0x3f800000u);
        // Minimax cubic on [1, 2]
        const float y = m - 1.0f;
        const float log2m = y * (1.442695f + y * (-0.721347f + y * (0.480898f - 0.1640f * y)));
        return (float) exp + log2m;
    }

    inline float fastPow2 (float p) noexcept
    {
        p = std::clamp (p, -24.0f, 24.0f);
        const float fl = std::floor (p);
        const float f = p - fl;
        const float pow2f = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + 0.0096181f * f)));
        const uint32_t expBits = (uint32_t) ((int) fl + 127) << 23;
        return std::bit_cast<float> (expBits) * pow2f;
    }

    inline float fastToDb (float gain) noexcept { return 6.0205999f * fastLog2 (gain); }
    inline float fastToGain (float db) noexcept { return fastPow2 (db * 0.166096405f); }

    //==========================================================================
    // Pro-G style noise gate with adjustable hysteresis, sidechain HPF, hold, and lookahead.
    class Gate
    {
    public:
        static constexpr int kMaxLookahead = 512;

        float thresholdDb  = -50.0f;   // opens above this
        float hysteresisDb = 4.0f;     // close threshold gap below thresholdDb (default 4 dB)
        float rangeDb      = -40.0f;   // attenuation while closed
        float attackMs     = 1.0f;     // gain rise time after opening
        float holdMs       = 80.0f;    // stay open after detector drops below close threshold
        float releaseMs    = 120.0f;   // gain fall time after closing
        float scHpfHz      = 20.0f;    // 20..500 Hz sidechain HPF (<= 25 Hz bypassed)
        float lookaheadMs  = 0.0f;     // 0..10 ms pre-open lookahead
        float lastInputDb  = -100.0f;  // telemetry for UI scrolling meter

        void prepare (double fs)
        {
            sampleRate = fs > 0.0 ? fs : 48000.0;
            envAttack  = coeff (sampleRate, 0.5);
            envRelease = coeff (sampleRate, 60.0);
            configuredAttackMs = configuredHoldMs = configuredReleaseMs = -1.0f;
            configuredScHpfHz = -1.0f;
            updateTiming();
            reset();
        }

        void reset() noexcept
        {
            env = 0.0f;
            gain = 1.0f;
            holdCount = 0;
            open = true;
            lastInputDb = -100.0f;
            scHpf.reset();
            laBuf[0].fill (0.0f);
            laBuf[1].fill (0.0f);
            laPos = 0;
        }

        float process (float* l, float* r, int n) noexcept
        {
            updateTiming();
            const float hyst = std::clamp (std::isfinite (hysteresisDb) ? hysteresisDb : 4.0f, 0.0f, 18.0f);
            const float openLevel  = toGain (thresholdDb);
            const float closeLevel = toGain (thresholdDb - hyst);
            const float floorGain  = toGain (rangeDb);
            const bool useScHpf = configuredScHpfHz > 25.0f;
            const int laSamples = std::clamp ((int) std::lround (std::clamp (lookaheadMs, 0.0f, 10.0f) * 0.001 * sampleRate),
                                              0, kMaxLookahead - 1);
            float minGain = 1.0f;
            float blockPeak = 0.0f;

            for (int i = 0; i < n; ++i)
            {
                const float inL = l[i], inR = r[i];
                float scMono = 0.5f * (inL + inR);
                if (useScHpf)
                    scMono = scHpf.processMonoCh (scMono, 0);

                const float peak = useScHpf ? std::abs (scMono) : std::max (std::abs (inL), std::abs (inR));
                blockPeak = std::max (blockPeak, peak);
                const float c = peak > env ? envAttack : envRelease;
                env = c * env + (1.0f - c) * peak;

                if (env > openLevel)        { open = true; holdCount = holdSamples; }
                else if (env < closeLevel)  { if (holdCount > 0) --holdCount; else open = false; }

                const float target = open ? 1.0f : floorGain;
                const float g = target > gain ? openCoef : closeCoef;
                gain = g * gain + (1.0f - g) * target;

                float outL = inL, outR = inR;
                if (laSamples > 0)
                {
                    laBuf[0][(size_t) laPos] = inL;
                    laBuf[1][(size_t) laPos] = inR;
                    const int rIdx = (laPos - laSamples + kMaxLookahead) & (kMaxLookahead - 1);
                    outL = laBuf[0][(size_t) rIdx];
                    outR = laBuf[1][(size_t) rIdx];
                    laPos = (laPos + 1) & (kMaxLookahead - 1);
                }

                l[i] = outL * gain;
                r[i] = outR * gain;
                minGain = std::min (minGain, gain);
            }
            lastInputDb = toDb (blockPeak);
            return minGain;
        }

    private:
        void updateTiming() noexcept
        {
            const float nextAttackMs = std::clamp (std::isfinite (attackMs) ? attackMs : 1.0f, 0.1f, 100.0f);
            const float nextHoldMs = std::clamp (std::isfinite (holdMs) ? holdMs : 80.0f, 0.0f, 500.0f);
            const float nextReleaseMs = std::clamp (std::isfinite (releaseMs) ? releaseMs : 120.0f, 10.0f, 1000.0f);
            const float nextScHz = std::clamp (std::isfinite (scHpfHz) ? scHpfHz : 20.0f, 20.0f, 500.0f);
            if (nextAttackMs != configuredAttackMs)
            {
                openCoef = coeff (sampleRate, nextAttackMs);
                configuredAttackMs = nextAttackMs;
            }
            if (nextHoldMs != configuredHoldMs)
            {
                holdSamples = (int) std::lround (sampleRate * 0.001 * nextHoldMs);
                holdCount = std::min (holdCount, holdSamples);
                configuredHoldMs = nextHoldMs;
            }
            if (nextReleaseMs != configuredReleaseMs)
            {
                closeCoef = coeff (sampleRate, nextReleaseMs);
                configuredReleaseMs = nextReleaseMs;
            }
            if (std::abs (nextScHz - configuredScHpfHz) > 0.5f)
            {
                if (nextScHz > 25.0f)
                    scHpf.setHighPass (sampleRate, nextScHz, 0.707);
                else
                    scHpf.reset();
                configuredScHpfHz = nextScHz;
            }
        }

        double sampleRate = 48000.0;
        float configuredAttackMs = -1.0f, configuredHoldMs = -1.0f, configuredReleaseMs = -1.0f, configuredScHpfHz = -1.0f;
        float envAttack = 0, envRelease = 0, openCoef = 0, closeCoef = 0;
        float env = 0, gain = 1;
        int holdSamples = 0, holdCount = 0;
        bool open = true;
        Biquad scHpf;
        std::array<std::array<float, kMaxLookahead>, 2> laBuf {};
        int laPos = 0;
    };

    //==========================================================================
    // Pro-C 2/3 style stereo-linked compressor: selectable Styles (Clean / Classic / Vocal / Opto / Punch / TTM),
    // sidechain HPF, lookahead, auto or manual make-up gain, and parallel Wet/Dry mix (0..200%).
    // TTM ("To The Max") runs a 3-band Linkwitz-Riley (90 Hz / 2.5 kHz) downward + upward multiband stage.
    class Compressor
    {
    public:
        static constexpr int kMaxLookahead = 512;

        enum class Style : int
        {
            Clean = 0,
            Classic = 1,
            Vocal = 2,
            Opto = 3,
            Punch = 4,
            TTM = 5
        };

        float thresholdDb    = -18.0f;
        float ratio          = 3.0f;
        float kneeDb         = 6.0f;
        float attackMs       = 5.0f;
        float releaseMs      = 120.0f;
        int   style          = (int) Style::Clean;
        bool  autoMakeup     = true;
        float manualMakeupDb = 0.0f;
        float mix            = 1.0f;
        float scHpfHz        = 20.0f;     // 20..300 Hz (<= 25 Hz bypassed)
        float lookaheadMs    = 0.0f;      // 0..10 ms
        float lastInputDb    = -100.0f;   // UI scrolling meter telemetry
        std::array<float, 3> ttmBandDb {}; // TTM per-band net gain in dB (+upward, -downward)

        void prepare (double fs)
        {
            sampleRate = fs > 0.0 ? fs : 48000.0;
            configuredAttackMs = configuredReleaseMs = configuredScHpfHz = -1.0f;
            configuredStyle = -1;
            configureTtmCrossover();
            updateTiming();
            reset();
        }

        void reset() noexcept
        {
            grDb = 0.0f;
            slowGrDb = 0.0f;
            lastInputDb = -100.0f;
            ttmBandDb.fill (0.0f);
            ttmDownGr.fill (0.0f);
            ttmUpBoost.fill (0.0f);
            scHpf.reset();
            resetTtmFilters();
            laBuf[0].fill (0.0f);
            laBuf[1].fill (0.0f);
            laPos = 0;
        }

        static float staticReductionDb (float inputDb, float thresholdDb, float ratio, float kneeDb = 6.0f) noexcept
        {
            return reductionForKnee (inputDb, thresholdDb, ratio, safeKneeDb (kneeDb));
        }

        static float staticTtmUpwardDb (float inputDb, float thresholdDb, float ratio) noexcept
        {
            const float upThr = std::max (-52.0f, thresholdDb - 14.0f);
            if (inputDb >= upThr || inputDb <= -64.0f)
                return 0.0f;
            const float t = std::clamp ((inputDb + 64.0f) / 10.0f, 0.0f, 1.0f);
            const float smoothTaper = t * t * (3.0f - 2.0f * t);
            const float upSlope = std::clamp ((1.0f - 1.0f / std::max (1.25f, ratio)) * 0.78f, 0.25f, 0.72f);
            return std::min (16.0f, (upThr - inputDb) * upSlope) * smoothTaper;
        }

        static float staticTtmOutputDb (float inputDb, float thresholdDb, float ratio, float kneeDb = 6.0f) noexcept
        {
            return inputDb
                 - staticReductionDb (inputDb, thresholdDb, ratio, kneeDb)
                 + staticTtmUpwardDb (inputDb, thresholdDb, ratio);
        }

        float makeupDb() const noexcept
        {
            if (! autoMakeup)
                return std::clamp (std::isfinite (manualMakeupDb) ? manualMakeupDb : 0.0f, -12.0f, 18.0f);
            if (std::clamp (style, 0, (int) Style::TTM) == (int) Style::TTM)
                return std::clamp (-thresholdDb * (1.0f - 1.0f / std::max (1.0f, ratio)) * 0.28f, 0.0f, 8.0f);
            return std::clamp (-thresholdDb * (1.0f - 1.0f / std::max (1.0f, ratio)) * 0.5f, 0.0f, 12.0f);
        }

        float process (float* l, float* r, int n) noexcept
        {
            updateTiming();
            const float makeup = makeupDb();
            const float activeKneeDb = safeKneeDb (kneeDb);
            const float kneeStartGain = fastToGain (thresholdDb - activeKneeDb * 0.5f);
            const float wetMix = std::clamp (std::isfinite (mix) ? mix : 1.0f, 0.0f, 2.0f);
            const bool useScHpf = configuredScHpfHz > 25.0f;
            const int laSamples = std::clamp ((int) std::lround (std::clamp (lookaheadMs, 0.0f, 10.0f) * 0.001 * sampleRate),
                                              0, kMaxLookahead - 1);
            const Style st = (Style) std::clamp (style, 0, (int) Style::TTM);

            if (st == Style::TTM)
                return processTtm (l, r, n, makeup, activeKneeDb, wetMix, useScHpf, laSamples);

            float maxGr = 0.0f;
            float blockPeak = 0.0f;

            for (int i = 0; i < n; ++i)
            {
                const float inL = l[i], inR = r[i];
                float peak = std::max (std::abs (inL), std::abs (inR));
                if (useScHpf)
                    peak = std::abs (scHpf.processMonoCh (0.5f * (inL + inR), 0));
                blockPeak = std::max (blockPeak, peak);

                const float target = (peak <= kneeStartGain) ? 0.0f
                                   : reductionForKnee (fastToDb (peak), thresholdDb, ratio, activeKneeDb);

                if (st == Style::Classic)
                {
                    const float c = target > grDb ? attack : release;
                    grDb = c * grDb + (1.0f - c) * target;
                    slowGrDb = slowRelease * slowGrDb + (1.0f - slowRelease) * grDb;
                }
                else if (st == Style::Opto)
                {
                    const float c = target > grDb ? attack : optoRelease;
                    grDb = c * grDb + (1.0f - c) * target;
                }
                else
                {
                    const float c = target > grDb ? attack : release;
                    grDb = c * grDb + (1.0f - c) * target;
                }

                const float effectiveGr = (st == Style::Classic) ? (0.55f * grDb + 0.45f * slowGrDb) : grDb;
                const float g = fastToGain (makeup - effectiveGr);

                float srcL = inL, srcR = inR;
                if (laSamples > 0)
                {
                    laBuf[0][(size_t) laPos] = inL;
                    laBuf[1][(size_t) laPos] = inR;
                    const int rIdx = (laPos - laSamples + kMaxLookahead) & (kMaxLookahead - 1);
                    srcL = laBuf[0][(size_t) rIdx];
                    srcR = laBuf[1][(size_t) rIdx];
                    laPos = (laPos + 1) & (kMaxLookahead - 1);
                }

                const float compL = srcL * g;
                const float compR = srcR * g;
                l[i] = srcL + wetMix * (compL - srcL);
                r[i] = srcR + wetMix * (compR - srcR);
                maxGr = std::max (maxGr, effectiveGr);
            }
            ttmBandDb.fill (0.0f);
            lastInputDb = toDb (blockPeak);
            return fastToGain (-maxGr);
        }

    private:
        float processTtm (float* l, float* r, int n, float makeup, float activeKneeDb,
                          float wetMix, bool useScHpf, int laSamples) noexcept
        {
            constexpr int kChunk = 64;
            alignas (16) float lowL[kChunk], lowR[kChunk];
            alignas (16) float midL[kChunk], midR[kChunk];
            alignas (16) float highL[kChunk], highR[kChunk];

            float maxDownGr = 0.0f;
            float blockPeak = 0.0f;
            std::array<float, 3> lastBandNet {};
            const float downFloorDb = thresholdDb - 0.5f * safeKneeDb (activeKneeDb);

            for (int offset = 0; offset < n; offset += kChunk)
            {
                const int cn = std::min (kChunk, n - offset);
                float* lp = l + offset;
                float* rp = r + offset;

                // Phase-coherent 3-band Linkwitz-Riley LR4 crossover (90 Hz & 2.5 kHz) via SSE2 block biquads
                std::memcpy (lowL, lp, (size_t) cn * sizeof (float));
                std::memcpy (lowR, rp, (size_t) cn * sizeof (float));
                lp90a.processBlockStereo (lowL, lowR, cn);
                lp90b.processBlockStereo (lowL, lowR, cn);
                ap2k5.processBlockStereo (lowL, lowR, cn);

                std::memcpy (midL, lp, (size_t) cn * sizeof (float));
                std::memcpy (midR, rp, (size_t) cn * sizeof (float));
                hp90a.processBlockStereo (midL, midR, cn);
                hp90b.processBlockStereo (midL, midR, cn);

                std::memcpy (highL, midL, (size_t) cn * sizeof (float));
                std::memcpy (highR, midR, (size_t) cn * sizeof (float));

                lp2k5a.processBlockStereo (midL, midR, cn);
                lp2k5b.processBlockStereo (midL, midR, cn);

                hp2k5a.processBlockStereo (highL, highR, cn);
                hp2k5b.processBlockStereo (highL, highR, cn);

                for (int i = 0; i < cn; ++i)
                {
                    const float inL = lp[i], inR = rp[i];
                    blockPeak = std::max (blockPeak, std::max (std::abs (inL), std::abs (inR)));

                    const float bL[3] { lowL[i], midL[i], highL[i] };
                    const float bR[3] { lowR[i], midR[i], highR[i] };
                    float sumL = 0.0f, sumR = 0.0f;

                    for (int b = 0; b < 3; ++b)
                    {
                        float peak = std::max (std::abs (bL[b]), std::abs (bR[b]));
                        if (useScHpf)
                            peak = std::abs (ttmScHpf[(size_t) b].processMonoCh (0.5f * (bL[b] + bR[b]), 0));

                        const float levelDb = fastToDb (peak);
                        const float targetDown = (levelDb <= downFloorDb) ? 0.0f
                                               : reductionForKnee (levelDb, thresholdDb, ratio, activeKneeDb);
                        const float targetUp   = (levelDb >= thresholdDb || levelDb <= -68.0f) ? 0.0f
                                               : staticTtmUpwardDb (levelDb, thresholdDb, ratio);

                        const float cd = targetDown > ttmDownGr[(size_t) b] ? ttmAttack : release;
                        ttmDownGr[(size_t) b] = cd * ttmDownGr[(size_t) b] + (1.0f - cd) * targetDown;

                        const float cu = targetUp > ttmUpBoost[(size_t) b] ? ttmUpAttack : ttmUpRelease;
                        ttmUpBoost[(size_t) b] = cu * ttmUpBoost[(size_t) b] + (1.0f - cu) * targetUp;

                        const float bandMod = ttmUpBoost[(size_t) b] - ttmDownGr[(size_t) b];
                        const float g = fastToGain (makeup + bandMod);
                        sumL += bL[b] * g;
                        sumR += bR[b] * g;
                        maxDownGr = std::max (maxDownGr, ttmDownGr[(size_t) b]);
                        lastBandNet[(size_t) b] = bandMod;
                    }

                    float srcL = inL, srcR = inR;
                    if (laSamples > 0)
                    {
                        laBuf[0][(size_t) laPos] = inL;
                        laBuf[1][(size_t) laPos] = inR;
                        const int rIdx = (laPos - laSamples + kMaxLookahead) & (kMaxLookahead - 1);
                        srcL = laBuf[0][(size_t) rIdx];
                        srcR = laBuf[1][(size_t) rIdx];
                        laPos = (laPos + 1) & (kMaxLookahead - 1);
                    }

                    lp[i] = srcL + wetMix * (sumL - srcL);
                    rp[i] = srcR + wetMix * (sumR - srcR);
                }
            }

            ttmBandDb = lastBandNet;
            lastInputDb = toDb (blockPeak);
            return fastToGain (-maxDownGr);
        }

        void configureTtmCrossover() noexcept
        {
            constexpr double qLr = 0.70710678;
            lp90a.setLowPass   (sampleRate, 90.0,   qLr);
            lp90b.setLowPass   (sampleRate, 90.0,   qLr);
            hp90a.setHighPass  (sampleRate, 90.0,   qLr);
            hp90b.setHighPass  (sampleRate, 90.0,   qLr);
            ap2k5.setAllPass   (sampleRate, 2500.0, qLr);
            lp2k5a.setLowPass  (sampleRate, 2500.0, qLr);
            lp2k5b.setLowPass  (sampleRate, 2500.0, qLr);
            hp2k5a.setHighPass (sampleRate, 2500.0, qLr);
            hp2k5b.setHighPass (sampleRate, 2500.0, qLr);
        }

        void resetTtmFilters() noexcept
        {
            lp90a.reset(); lp90b.reset(); hp90a.reset(); hp90b.reset();
            ap2k5.reset();
            lp2k5a.reset(); lp2k5b.reset(); hp2k5a.reset(); hp2k5b.reset();
            for (auto& f : ttmScHpf) f.reset();
        }

        static float safeKneeDb (float value) noexcept
        {
            return std::clamp (std::isfinite (value) ? value : 6.0f, 0.0f, 18.0f);
        }

        static float reductionForKnee (float inputDb, float thresholdDb, float ratio, float kneeDb) noexcept
        {
            const float over = inputDb - thresholdDb;
            const float slope = 1.0f - 1.0f / std::max (1.0f, ratio);
            if (kneeDb <= 0.0f)
                return std::max (0.0f, slope * over);
            if (2.0f * over < -kneeDb)               return 0.0f;
            if (2.0f * std::abs (over) <= kneeDb)    return slope * (over + kneeDb * 0.5f) * (over + kneeDb * 0.5f) / (2.0f * kneeDb);
            return slope * over;
        }

        void updateTiming() noexcept
        {
            const float safeAttackMs  = std::clamp (std::isfinite (attackMs) ? attackMs : 5.0f, 0.1f, 100.0f);
            const float safeReleaseMs = std::clamp (std::isfinite (releaseMs) ? releaseMs : 120.0f, 10.0f, 1000.0f);
            const float safeScHz      = std::clamp (std::isfinite (scHpfHz) ? scHpfHz : 20.0f, 20.0f, 300.0f);
            const int safeStyle       = std::clamp (style, 0, (int) Style::TTM);

            if (safeStyle == (int) Style::TTM && configuredStyle != (int) Style::TTM)
            {
                resetTtmFilters();
                ttmDownGr.fill (0.0f);
                ttmUpBoost.fill (0.0f);
                ttmBandDb.fill (0.0f);
            }

            if (safeAttackMs != configuredAttackMs || safeStyle != configuredStyle)
            {
                double effAtk = safeAttackMs;
                if (safeStyle == (int) Style::Vocal) effAtk *= 0.55;
                else if (safeStyle == (int) Style::Punch) effAtk = std::max (effAtk * 1.45, 4.0);
                attack      = coeff (sampleRate, std::max (0.1, effAtk));
                ttmAttack   = coeff (sampleRate, std::max (0.1, safeAttackMs * 0.65));
                ttmUpAttack = coeff (sampleRate, std::max (3.5, safeAttackMs * 1.35));
                configuredAttackMs = safeAttackMs;
            }
            if (safeReleaseMs != configuredReleaseMs || safeStyle != configuredStyle)
            {
                double effRel = safeReleaseMs;
                if (safeStyle == (int) Style::Punch) effRel *= 0.72;
                release      = coeff (sampleRate, std::max (10.0, effRel));
                slowRelease  = coeff (sampleRate, std::max (80.0, effRel * 3.0));
                optoRelease  = coeff (sampleRate, std::max (60.0, effRel * 2.1));
                ttmUpRelease = coeff (sampleRate, std::max (15.0, safeReleaseMs * 1.15));
                configuredReleaseMs = safeReleaseMs;
            }
            configuredStyle = safeStyle;

            if (std::abs (safeScHz - configuredScHpfHz) > 0.5f)
            {
                if (safeScHz > 25.0f)
                {
                    scHpf.setHighPass (sampleRate, safeScHz, 0.707);
                    for (auto& f : ttmScHpf) f.setHighPass (sampleRate, safeScHz, 0.707);
                }
                else
                {
                    scHpf.reset();
                    for (auto& f : ttmScHpf) f.reset();
                }
                configuredScHpfHz = safeScHz;
            }
        }

        double sampleRate = 48000.0;
        float configuredAttackMs = -1.0f, configuredReleaseMs = -1.0f, configuredScHpfHz = -1.0f;
        int configuredStyle = -1;
        float attack = 0, release = 0, slowRelease = 0, optoRelease = 0, grDb = 0, slowGrDb = 0;
        float ttmAttack = 0, ttmUpAttack = 0, ttmUpRelease = 0;
        Biquad scHpf;
        Biquad lp90a, lp90b, hp90a, hp90b, ap2k5, lp2k5a, lp2k5b, hp2k5a, hp2k5b;
        std::array<Biquad, 3> ttmScHpf;
        std::array<float, 3> ttmDownGr {}, ttmUpBoost {};
        std::array<std::array<float, kMaxLookahead>, 2> laBuf {};
        int laPos = 0;
    };

    //==========================================================================
    // Pro-Q 4 style 16-band parametric EQ (see dsp/EqBands.h):
    //   * Per-band filter shape (Bell, Low/High Shelf, Low/High Cut, Notch, Band Pass, Tilt, Flat Tilt)
    //   * Variable slopes up to 96 dB/oct (Brickwall) using cascaded Butterworth / multi-stage sections
    //   * Per-band Stereo placement (Stereo, Left, Right, Mid, Side)
    //   * Per-band Dynamic EQ with Auto-Threshold or Manual Threshold
    //   * Character saturation modes (Clean, Subtle, Warm), Auto Gain, Output Trim, and Band Solo
    // Allocation-free & lock-free in process(), preserving 0 dB bit-transparent bypass.
    class ParametricEq
    {
    public:
        static constexpr int kMaxStagesPerBand = 8;

        std::array<float, kEqBands>       db {}, hz = kEqDefaultHz, q = defaultQ();
        std::array<bool, kEqBands>        bandOn = defaultTrue();
        std::array<EqShape, kEqBands>     shape = defaultShapes();
        std::array<EqSlope, kEqBands>     slope = defaultSlopes();
        std::array<EqPlacement, kEqBands> placement = defaultPlacements();
        std::array<float, kEqBands>       dynRangeDb {}, dynThresholdDb = defaultDynThreshold();
        std::array<bool, kEqBands>        dynAuto = defaultTrue();
        std::array<float, kEqBands>       dynAppliedDb {};

        EqCharacter character = EqCharacter::Clean;
        float outputGainDb = 0.0f;
        bool autoGain = false;
        int soloBand = -1;

        void prepare (double sampleRate)
        {
            fs = sampleRate > 0.0 ? sampleRate : 48000.0;
            dynAtkCoeff = coeff (fs, 6.0);
            dynRelCoeff = coeff (fs, 110.0);
            dynSlowAtkCoeff = coeff (fs, 450.0);
            dynSlowRelCoeff = coeff (fs, 900.0);
            reset();
            forceCoeffRefresh();
        }

        void reset() noexcept
        {
            for (auto& bandStages : stages)
                for (auto& st : bandStages)
                    st.reset();
            for (auto& det : dynDet) det.reset();
            for (auto& sf : soloStages) sf.reset();
            stageCount.fill (0);
            active.fill (false);
            dynActive.fill (false);
            dynFastEnv.fill (1.0e-5f);
            dynSlowEnv.fill (1.0e-5f);
            dynAppliedDb.fill (0.0f);
            lastSoloBand = -1;
            smoothedOutGain = 1.0f;
            autoGainTargetDb = 0.0f;
            autoGainDirty = true;
        }

        static float evalBiquadDb (const Biquad& bq, double freqHz, double fs) noexcept
        {
            const double rate = fs > 0.0 ? fs : 48000.0;
            const double f = std::clamp (freqHz, 10.0, rate * 0.48);
            const double w = 2.0 * std::numbers::pi * f / rate;
            const double cw = std::cos (w), c2w = std::cos (2.0 * w);
            const double b0 = bq.b0, b1 = bq.b1, b2 = bq.b2, a1 = bq.a1, a2 = bq.a2;
            const double num = b0 * b0 + b1 * b1 + b2 * b2 + 2.0 * (b0 * b1 + b1 * b2) * cw + 2.0 * b0 * b2 * c2w;
            const double den = 1.0     + a1 * a1 + a2 * a2 + 2.0 * (a1      + a1 * a2) * cw + 2.0 * a2 * c2w;
            return (float) (10.0 * std::log10 (std::max (1.0e-12, num / std::max (1.0e-12, den))));
        }

        static float evalStagesDb (const std::array<Biquad, kMaxStagesPerBand>& st, int count,
                                   double freqHz, double fs) noexcept
        {
            float sum = 0.0f;
            for (int i = 0; i < count; ++i)
                sum += evalBiquadDb (st[(size_t) i], freqHz, fs);
            return sum;
        }

        // Backward-compatible single-stage helper (still used by legacy call sites/tests).
        static void design (Biquad& f, int band, double fs, float gainDb, float freq, float bandQ) noexcept
        {
            std::array<Biquad, kMaxStagesPerBand> tmp;
            const int cnt = buildBandStages (tmp, fs, gainDb, freq, bandQ, eqDefaultShape (band), EqSlope::dB12);
            f = cnt > 0 ? tmp[0] : Biquad {};
        }

        // Exact Pro-Q 4 filter stage synthesis (shared between audio engine and UI curve plotter).
        static int buildBandStages (std::array<Biquad, kMaxStagesPerBand>& out, double fs,
                                    float gainDb, float freq, float bandQ,
                                    EqShape sh, EqSlope sl) noexcept
        {
            const double rate = fs > 0.0 ? fs : 48000.0;
            const double fc = std::clamp ((double) freq, 10.0, rate * 0.46);
            const double qSafe = std::clamp ((double) bandQ, (double) kEqMinQ, (double) kEqMaxQ);
            const int sIdx = std::clamp ((int) sl, 0, (int) EqSlope::dB96);

            auto clearTail = [&] (int used)
            {
                for (int i = used; i < kMaxStagesPerBand; ++i)
                    out[(size_t) i] = Biquad {};
                return used;
            };

            auto buildCut = [&] (bool lowCut) -> int
            {
                static constexpr int kPoles[] { 1, 2, 3, 4, 6, 8, 12, 16 };
                const int poles = kPoles[sIdx];
                const double resScale = std::clamp (qSafe / 0.70710678, 0.45, 5.0);
                int count = 0;
                if (poles == 1)
                {
                    if (lowCut) out[0].setFirstOrderHighPass (rate, fc);
                    else        out[0].setFirstOrderLowPass  (rate, fc);
                    return clearTail (1);
                }
                if (poles == 3)
                {
                    if (lowCut)
                    {
                        out[0].setFirstOrderHighPass (rate, fc);
                        out[1].setHighPass (rate, fc, 1.0 * resScale);
                    }
                    else
                    {
                        out[0].setFirstOrderLowPass (rate, fc);
                        out[1].setLowPass (rate, fc, 1.0 * resScale);
                    }
                    return clearTail (2);
                }
                const int pairs = std::min (poles / 2, kMaxStagesPerBand);
                for (int k = 0; k < pairs; ++k)
                {
                    const double angle = std::numbers::pi * (double) (2 * k + 1) / (2.0 * (double) (pairs * 2));
                    double qk = 1.0 / (2.0 * std::cos (angle));
                    if (k == pairs - 1)
                        qk *= resScale;
                    if (lowCut) out[(size_t) count++].setHighPass (rate, fc, qk);
                    else        out[(size_t) count++].setLowPass  (rate, fc, qk);
                }
                return clearTail (count);
            };

            switch (sh)
            {
                case EqShape::LowCut:  return buildCut (true);
                case EqShape::HighCut: return buildCut (false);

                case EqShape::Notch:
                {
                    const int stagesN = sIdx >= (int) EqSlope::dB24 ? 2 : 1;
                    for (int k = 0; k < stagesN; ++k)
                        out[(size_t) k].setNotch (rate, fc, qSafe);
                    return clearTail (stagesN);
                }

                case EqShape::BandPass:
                {
                    const int stagesN = std::clamp (1 + sIdx / 2, 1, 4);
                    for (int k = 0; k < stagesN; ++k)
                        out[(size_t) k].setBandPass (rate, fc, qSafe);
                    return clearTail (stagesN);
                }

                case EqShape::Bell:
                {
                    if (std::abs (gainDb) < 0.005f)
                        return clearTail (0);
                    if (sIdx == 0)
                    {
                        out[0].setPeak (rate, fc, std::clamp (qSafe * 0.62, (double) kEqMinQ, (double) kEqMaxQ), gainDb);
                        return clearTail (1);
                    }
                    if (sIdx == 1)
                    {
                        out[0].setPeak (rate, fc, qSafe, gainDb);
                        return clearTail (1);
                    }
                    // Steep Pro-Q higher-slope bell: staggered symmetric peaks normalized to exact centre gain.
                    const int count = sIdx <= 2 ? 2 : (sIdx <= 4 ? 3 : 4);
                    const double spread = std::pow (2.0, 0.24 / (qSafe * 0.75 + 0.35));
                    const double gSub = (double) gainDb / (double) count;
                    for (int k = 0; k < count; ++k)
                    {
                        const double t = count > 1 ? ((double) k / (double) (count - 1) - 0.5) * 2.0 : 0.0;
                        const double fk = std::clamp (fc * std::pow (spread, t * 0.45), 10.0, rate * 0.45);
                        out[(size_t) k].setPeak (rate, fk, std::clamp (qSafe * (1.25 + 0.15 * count), 0.15, (double) kEqMaxQ), gSub);
                    }
                    const float peak = evalStagesDb (out, count, fc, rate);
                    if (std::abs (peak) > 0.05f && std::abs (gainDb) > 0.05f)
                    {
                        const double corr = std::clamp ((double) gainDb / (double) peak, 0.35, 1.85);
                        for (int k = 0; k < count; ++k)
                        {
                            const double t = count > 1 ? ((double) k / (double) (count - 1) - 0.5) * 2.0 : 0.0;
                            const double fk = std::clamp (fc * std::pow (spread, t * 0.45), 10.0, rate * 0.45);
                            out[(size_t) k].setPeak (rate, fk, std::clamp (qSafe * (1.25 + 0.15 * count), 0.15, (double) kEqMaxQ), gSub * corr);
                        }
                    }
                    return clearTail (count);
                }

                case EqShape::LowShelf:
                case EqShape::HighShelf:
                {
                    if (std::abs (gainDb) < 0.005f)
                        return clearTail (0);
                    const bool low = (sh == EqShape::LowShelf);
                    const double shelfQ = std::clamp (qSafe * 0.70710678, 0.22, 8.0);
                    if (sIdx == 0)
                    {
                        if (low) out[0].setFirstOrderLowShelf (rate, fc, gainDb);
                        else     out[0].setFirstOrderHighShelf (rate, fc, gainDb);
                        return clearTail (1);
                    }
                    if (sIdx == 1)
                    {
                        if (low) out[0].setLowShelf  (rate, fc, gainDb, shelfQ);
                        else     out[0].setHighShelf (rate, fc, gainDb, shelfQ);
                        return clearTail (1);
                    }
                    const int count = sIdx == 2 ? 2 : (sIdx == 3 ? 2 : (sIdx == 4 ? 3 : 4));
                    const double perG = (double) gainDb / (double) count;
                    if (sIdx == 2)
                    {
                        if (low)
                        {
                            out[0].setFirstOrderLowShelf (rate, fc, perG);
                            out[1].setLowShelf (rate, fc, perG, shelfQ * 1.15);
                        }
                        else
                        {
                            out[0].setFirstOrderHighShelf (rate, fc, perG);
                            out[1].setHighShelf (rate, fc, perG, shelfQ * 1.15);
                        }
                        return clearTail (2);
                    }
                    for (int k = 0; k < count; ++k)
                    {
                        const double qk = std::clamp (shelfQ * (0.65 + 0.35 * (double) k), 0.25, 8.0);
                        if (low) out[(size_t) k].setLowShelf  (rate, fc, perG, qk);
                        else     out[(size_t) k].setHighShelf (rate, fc, perG, qk);
                    }
                    return clearTail (count);
                }

                case EqShape::TiltShelf:
                {
                    if (std::abs (gainDb) < 0.005f)
                        return clearTail (0);
                    const double shelfQ = std::clamp (qSafe * 0.65, 0.22, 6.0);
                    out[0].setLowShelf  (rate, fc, -0.5 * (double) gainDb, shelfQ);
                    out[1].setHighShelf (rate, fc, +0.5 * (double) gainDb, shelfQ);
                    return clearTail (2);
                }

                case EqShape::FlatTilt:
                {
                    if (std::abs (gainDb) < 0.005f)
                        return clearTail (0);
                    const double loF = std::clamp (fc * 0.22, 15.0, rate * 0.42);
                    const double hiF = std::clamp (fc * 4.5,  15.0, rate * 0.45);
                    out[0].setLowShelf  (rate, loF, -0.32 * (double) gainDb, 0.42);
                    out[1].setLowShelf  (rate, fc,  -0.18 * (double) gainDb, 0.42);
                    out[2].setHighShelf (rate, fc,  +0.18 * (double) gainDb, 0.42);
                    out[3].setHighShelf (rate, hiF, +0.32 * (double) gainDb, 0.42);
                    return clearTail (4);
                }
            }
            return clearTail (0);
        }

        void process (float* l, float* r, int n) noexcept
        {
            if (n <= 0 || l == nullptr || r == nullptr)
                return;

            // Solo audition overrides normal EQ pass temporarily while headphone button / Alt-drag is held.
            if (soloBand >= 0 && soloBand < kEqBands)
            {
                processSolo (l, r, n);
                return;
            }
            lastSoloBand = -1;

            bool anyDyn = false;
            bool anySplit = false;
            int activeList[kEqBands], numActive = 0;

            for (int b = 0; b < kEqBands; ++b)
            {
                const size_t sb = (size_t) b;
                const EqShape sh = shape[sb];
                const bool enabled = bandOn[sb];
                const bool hasDyn = enabled && eqShapeUsesGain (sh) && std::abs (dynRangeDb[sb]) >= 0.05f;
                const bool hasWork = enabled && (
                    sh == EqShape::LowCut || sh == EqShape::HighCut || sh == EqShape::Notch || sh == EqShape::BandPass
                    || std::abs (db[sb]) >= 0.01f
                    || hasDyn);

                if (! hasWork)
                {
                    active[sb] = false;
                    dynActive[sb] = false;
                    dynAppliedDb[sb] = 0.0f;
                    stageCount[sb] = 0;
                    continue;
                }

                if (hasDyn) anyDyn = true;
                if (placement[sb] != EqPlacement::Stereo) anySplit = true;

                if (! active[sb])
                {
                    for (auto& st : stages[sb]) st.reset();
                    active[sb] = true;
                    lastStatic[sb].forceDirty = true;
                }

                if (hasDyn && ! dynActive[sb])
                {
                    dynDet[sb].reset();
                    dynFastEnv[sb] = 1.0e-5f;
                    dynSlowEnv[sb] = 1.0e-5f;
                    dynDetLastHz[sb] = -1.0f;
                    dynDetLastQ[sb] = -1.0f;
                    dynLastModDb[sb] = 999.0f;
                    dynActive[sb] = true;
                }
                else if (! hasDyn)
                {
                    dynActive[sb] = false;
                    dynAppliedDb[sb] = 0.0f;
                }

                updateStatic (b);
                activeList[numActive++] = b;
            }

            if (numActive == 0 && character == EqCharacter::Clean && std::abs (outputGainDb) < 0.01f && ! autoGain)
                return;

            // Update static Auto-Gain compensation estimate only when static params changed.
            if (autoGain && autoGainDirty)
            {
                autoGainTargetDb = computeAutoGainDb();
                autoGainDirty = false;
            }
            else if (! autoGain)
            {
                autoGainTargetDb = 0.0f;
            }

            const float totalOutDb = std::clamp (outputGainDb + (autoGain ? autoGainTargetDb : 0.0f), -24.0f, 24.0f);
            const float targetOutGain = toGain (totalOutDb);

            if (! anyDyn && ! anySplit)
            {
                // Ultra-fast block path: all bands are static Stereo.
                for (int k = 0; k < numActive; ++k)
                {
                    const size_t sb = (size_t) activeList[k];
                    const int cnt = stageCount[sb];
                    for (int st = 0; st < cnt; ++st)
                        stages[sb][(size_t) st].processBlockStereo (l, r, n);
                }
                applyCharacterAndTrim (l, r, n, targetOutGain);
                return;
            }

            // Sub-chunk path for Dynamic EQ and/or L/R/M/S placement (zero heap allocations).
            const int maxChunk = anyDyn ? 64 : 512;
            for (int offset = 0; offset < n; offset += maxChunk)
            {
                const int cn = std::min (maxChunk, n - offset);
                float* lp = l + offset;
                float* rp = r + offset;

                if (anyDyn)
                    updateDynamicBands (lp, rp, cn, activeList, numActive);

                bool needMs = false;
                for (int k = 0; k < numActive; ++k)
                {
                    const size_t sb = (size_t) activeList[k];
                    const EqPlacement pl = placement[sb];
                    const int cnt = stageCount[sb];
                    if (cnt <= 0) continue;

                    if (pl == EqPlacement::Stereo)
                    {
                        for (int st = 0; st < cnt; ++st)
                            stages[sb][(size_t) st].processBlockStereo (lp, rp, cn);
                    }
                    else if (pl == EqPlacement::Left)
                    {
                        for (int st = 0; st < cnt; ++st)
                            stages[sb][(size_t) st].processBlockMono (lp, cn, 0);
                    }
                    else if (pl == EqPlacement::Right)
                    {
                        for (int st = 0; st < cnt; ++st)
                            stages[sb][(size_t) st].processBlockMono (rp, cn, 1);
                    }
                    else
                    {
                        needMs = true;
                    }
                }

                if (needMs)
                {
                    constexpr float kInvSqrt2 = 0.70710678f;
                    float midBuf[512], sideBuf[512];
                    for (int i = 0; i < cn; ++i)
                    {
                        midBuf[i]  = (lp[i] + rp[i]) * kInvSqrt2;
                        sideBuf[i] = (lp[i] - rp[i]) * kInvSqrt2;
                    }
                    for (int k = 0; k < numActive; ++k)
                    {
                        const size_t sb = (size_t) activeList[k];
                        const EqPlacement pl = placement[sb];
                        if (pl != EqPlacement::Mid && pl != EqPlacement::Side)
                            continue;
                        const int cnt = stageCount[sb];
                        for (int st = 0; st < cnt; ++st)
                        {
                            if (pl == EqPlacement::Mid)
                                stages[sb][(size_t) st].processBlockMono (midBuf, cn, 0);
                            else
                                stages[sb][(size_t) st].processBlockMono (sideBuf, cn, 1);
                        }
                    }
                    for (int i = 0; i < cn; ++i)
                    {
                        lp[i] = (midBuf[i] + sideBuf[i]) * kInvSqrt2;
                        rp[i] = (midBuf[i] - sideBuf[i]) * kInvSqrt2;
                    }
                }

                applyCharacterAndTrim (lp, rp, cn, targetOutGain);
            }
        }

    private:
        struct LastBandState
        {
            float db = 0.0f, hz = 0.0f, q = 0.0f;
            EqShape shape = EqShape::Bell;
            EqSlope slope = EqSlope::dB12;
            bool forceDirty = true;
        };

        void forceCoeffRefresh() noexcept
        {
            for (auto& l : lastStatic) l.forceDirty = true;
            dynDetLastHz.fill (-1.0f);
            dynDetLastQ.fill (-1.0f);
            dynLastModDb.fill (999.0f);
            autoGainDirty = true;
        }

        static std::array<float, kEqBands> defaultQ() { std::array<float, kEqBands> a; a.fill (kEqDefaultQ); return a; }
        static std::array<bool, kEqBands> defaultTrue() { std::array<bool, kEqBands> a; a.fill (true); return a; }
        static std::array<EqSlope, kEqBands> defaultSlopes() { std::array<EqSlope, kEqBands> a; a.fill (EqSlope::dB12); return a; }
        static std::array<EqPlacement, kEqBands> defaultPlacements() { std::array<EqPlacement, kEqBands> a; a.fill (EqPlacement::Stereo); return a; }
        static std::array<float, kEqBands> defaultDynThreshold() { std::array<float, kEqBands> a; a.fill (-24.0f); return a; }
        static std::array<EqShape, kEqBands> defaultShapes()
        {
            std::array<EqShape, kEqBands> a;
            for (int b = 0; b < kEqBands; ++b) a[(size_t) b] = eqDefaultShape (b);
            return a;
        }

        void updateStatic (int b) noexcept
        {
            const size_t sb = (size_t) b;
            auto& l = lastStatic[sb];
            const bool isDyn = dynActive[sb];
            if (! l.forceDirty && l.db == db[sb] && l.hz == hz[sb] && l.q == q[sb] && l.shape == shape[sb] && l.slope == slope[sb])
                return;

            l = { db[sb], hz[sb], q[sb], shape[sb], slope[sb], false };
            autoGainDirty = true;
            if (! isDyn)
                stageCount[sb] = buildBandStages (stages[sb], fs, db[sb], hz[sb], q[sb], shape[sb], slope[sb]);
        }

        void updateDynamicBands (const float* l, const float* r, int cn, const int* activeList, int numActive) noexcept
        {
            for (int k = 0; k < numActive; ++k)
            {
                const int b = activeList[k];
                const size_t sb = (size_t) b;
                if (! dynActive[sb])
                    continue;

                const float fHz = std::clamp (hz[sb], 20.0f, (float) (fs * 0.45));
                const float detQ = std::clamp (q[sb], 0.6f, 6.0f);
                if (dynDetLastHz[sb] != fHz || dynDetLastQ[sb] != detQ)
                {
                    dynDet[sb].setBandPass (fs, fHz, detQ);
                    dynDetLastHz[sb] = fHz;
                    dynDetLastQ[sb] = detQ;
                }

                auto& det = dynDet[sb];
                float fast = dynFastEnv[sb];
                float slow = dynSlowEnv[sb];
                const EqPlacement pl = placement[sb];
                constexpr float kInvSqrt2 = 0.70710678f;

                for (int i = 0; i < cn; ++i)
                {
                    float sc = 0.0f;
                    if      (pl == EqPlacement::Left)  sc = l[i];
                    else if (pl == EqPlacement::Right) sc = r[i];
                    else if (pl == EqPlacement::Mid)   sc = (l[i] + r[i]) * kInvSqrt2;
                    else if (pl == EqPlacement::Side)  sc = (l[i] - r[i]) * kInvSqrt2;
                    else                               sc = 0.5f * (l[i] + r[i]);

                    const float bandSig = std::abs (det.processMonoCh (sc, 0));
                    const float cF = bandSig > fast ? dynAtkCoeff : dynRelCoeff;
                    fast = cF * fast + (1.0f - cF) * bandSig;

                    const float cS = fast > slow ? dynSlowAtkCoeff : dynSlowRelCoeff;
                    slow = cS * slow + (1.0f - cS) * fast;
                }
                dynFastEnv[sb] = fast;
                dynSlowEnv[sb] = slow;

                const float fastDb = toDb (fast);
                const float thrDb = dynAuto[sb] ? (toDb (slow) + 1.5f) : dynThresholdDb[sb];
                const float overDb = fastDb - thrDb;
                const float ratioFrac = std::clamp (overDb / 14.0f, 0.0f, 1.0f);
                const float modDb = std::clamp (dynRangeDb[sb], -kEqDynMaxDb, kEqDynMaxDb) * ratioFrac;
                dynAppliedDb[sb] = modDb;

                if (std::abs (modDb - dynLastModDb[sb]) > 0.03f || lastStatic[sb].forceDirty)
                {
                    const float effDb = std::clamp (db[sb] + modDb, -kEqMaxDb - kEqDynMaxDb, kEqMaxDb + kEqDynMaxDb);
                    stageCount[sb] = buildBandStages (stages[sb], fs, effDb, hz[sb], q[sb], shape[sb], slope[sb]);
                    dynLastModDb[sb] = modDb;
                }
            }
        }

        float computeAutoGainDb() const noexcept
        {
            double sumDb = 0.0;
            constexpr int kProbes = 14;
            for (int i = 0; i < kProbes; ++i)
            {
                const double f = 80.0 * std::pow (10000.0 / 80.0, (double) i / (double) (kProbes - 1));
                float bandDb = 0.0f;
                for (int b = 0; b < kEqBands; ++b)
                {
                    const size_t sb = (size_t) b;
                    if (! bandOn[sb] || ! eqShapeUsesGain (shape[sb]) || std::abs (db[sb]) < 0.01f)
                        continue;
                    bandDb += evalStagesDb (stages[sb], stageCount[sb], f, fs);
                }
                sumDb += (double) bandDb;
            }
            const float avgDb = (float) (sumDb / (double) kProbes);
            return std::clamp (-avgDb, -12.0f, 12.0f);
        }

        void applyCharacterAndTrim (float* l, float* r, int n, float targetOutGain) noexcept
        {
            if (character == EqCharacter::Clean && std::abs (targetOutGain - 1.0f) < 1.0e-4f
                && std::abs (smoothedOutGain - 1.0f) < 1.0e-4f)
                return;

            const float startGain = smoothedOutGain;
            const float invN = n > 0 ? (1.0f / (float) n) : 0.0f;

            if (character == EqCharacter::Clean)
            {
                for (int i = 0; i < n; ++i)
                {
                    const float g = startGain + (targetOutGain - startGain) * ((float) i * invN);
                    l[i] *= g;
                    r[i] *= g;
                }
            }
            else
            {
                const float drive = (character == EqCharacter::Warm) ? 1.15f : 0.45f;
                const float invNorm = 1.0f / std::tanh (drive);
                const float wet = (character == EqCharacter::Warm) ? 0.65f : 0.28f;
                for (int i = 0; i < n; ++i)
                {
                    const float g = startGain + (targetOutGain - startGain) * ((float) i * invN);
                    const float xl = l[i], xr = r[i];
                    const float sl = std::tanh (xl * drive) * invNorm;
                    const float sr = std::tanh (xr * drive) * invNorm;
                    l[i] = (xl + wet * (sl - xl)) * g;
                    r[i] = (xr + wet * (sr - xr)) * g;
                }
            }
            smoothedOutGain = targetOutGain;
        }

        void processSolo (float* l, float* r, int n) noexcept
        {
            const size_t sb = (size_t) soloBand;
            if (lastSoloBand != soloBand)
            {
                for (auto& sf : soloStages) sf.reset();
                lastSoloBand = soloBand;
            }

            const double fc = std::clamp ((double) hz[sb], 20.0, fs * 0.45);
            const double sq = std::clamp ((double) q[sb], 0.4, 24.0);
            const EqShape sh = shape[sb];

            int numSolo = 1;
            if (sh == EqShape::LowCut || sh == EqShape::LowShelf)
            {
                soloStages[0].setLowPass (fs, fc, 0.707);
                soloStages[1].setLowPass (fs, fc, 0.707);
                numSolo = (sh == EqShape::LowCut) ? 2 : 1;
            }
            else if (sh == EqShape::HighCut || sh == EqShape::HighShelf)
            {
                soloStages[0].setHighPass (fs, fc, 0.707);
                soloStages[1].setHighPass (fs, fc, 0.707);
                numSolo = (sh == EqShape::HighCut) ? 2 : 1;
            }
            else
            {
                soloStages[0].setBandPass (fs, fc, sq);
                soloStages[1].setBandPass (fs, fc, sq);
                numSolo = 2;
            }

            const EqPlacement pl = placement[sb];
            if (pl == EqPlacement::Left)
            {
                for (int s = 0; s < numSolo; ++s) soloStages[(size_t) s].processBlockMono (l, n, 0);
                std::copy (l, l + n, r);
            }
            else if (pl == EqPlacement::Right)
            {
                for (int s = 0; s < numSolo; ++s) soloStages[(size_t) s].processBlockMono (r, n, 1);
                std::copy (r, r + n, l);
            }
            else if (pl == EqPlacement::Mid || pl == EqPlacement::Side)
            {
                constexpr float kInvSqrt2 = 0.70710678f;
                for (int i = 0; i < n; ++i)
                {
                    float mono = (pl == EqPlacement::Mid ? (l[i] + r[i]) : (l[i] - r[i])) * kInvSqrt2;
                    for (int s = 0; s < numSolo; ++s) mono = soloStages[(size_t) s].processMonoCh (mono, 0);
                    l[i] = mono;
                    r[i] = mono;
                }
            }
            else
            {
                for (int s = 0; s < numSolo; ++s)
                    soloStages[(size_t) s].processBlockStereo (l, r, n);
            }
        }

        double fs = 48000.0;
        std::array<std::array<Biquad, kMaxStagesPerBand>, kEqBands> stages {};
        std::array<int, kEqBands> stageCount {};
        std::array<LastBandState, kEqBands> lastStatic {};
        std::array<bool, kEqBands> active {};

        std::array<Biquad, kEqBands> dynDet {};
        std::array<bool, kEqBands> dynActive {};
        std::array<float, kEqBands> dynFastEnv {}, dynSlowEnv {}, dynDetLastHz {}, dynDetLastQ {}, dynLastModDb {};
        float dynAtkCoeff = 0.99f, dynRelCoeff = 0.999f, dynSlowAtkCoeff = 0.9999f, dynSlowRelCoeff = 0.9999f;

        std::array<Biquad, 2> soloStages {};
        int lastSoloBand = -1;

        float smoothedOutGain = 1.0f;
        float autoGainTargetDb = 0.0f;
        bool autoGainDirty = true;
    };

    //==========================================================================
    // Pro-DS style de-esser: Split (high-shelf) or Wideband reduction + Sibilance Listen audition.
    class DeEsser
    {
    public:
        float thresholdDb     = -30.0f;
        float maxReductionDb  = 10.0f;
        float detectorHz      = 6500.0f;
        bool  wideband        = false;    // false = Split high shelf (default), true = Single-band wideband
        bool  listen          = false;    // Audition only the sidechain sibilance filter band
        float lastSidechainDb = -100.0f;

        static float clampDetectorHz (float hz, double sampleRate) noexcept
        {
            const float maxHz = (float) std::min (12000.0, (sampleRate > 0.0 ? sampleRate : 48000.0) * 0.45);
            const float minHz = std::min (2500.0f, maxHz);
            return std::clamp (std::isfinite (hz) ? hz : 6500.0f, minHz, maxHz);
        }

        static float shelfFrequencyFor (float detectorFrequency) noexcept
        {
            const float safeHz = std::isfinite (detectorFrequency) ? detectorFrequency : 6500.0f;
            return safeHz * (4500.0f / 6500.0f);
        }

        void prepare (double sampleRate)
        {
            fs = sampleRate > 0.0 ? sampleRate : 48000.0;
            configuredDetectorHz = -1.0f;
            updateDetector();
            attack = coeff (fs, 1.0);
            release = coeff (fs, 60.0);
            reset();
        }

        void reset() noexcept
        {
            detector.reset(); shelf.reset();
            env = 0.0f; reductionDb = 0.0f; appliedDb = -1.0f; appliedShelfHz = -1.0f;
            lastSidechainDb = -100.0f;
        }

        float process (float* l, float* r, int n) noexcept
        {
            updateDetector();
            const float shelfHz = shelfFrequencyFor (configuredDetectorHz);
            float maxRed = 0.0f;
            float blockScPeak = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const float detSig = detector.process (0.5f * (l[i] + r[i]), 0);
                const float band = std::abs (detSig);
                blockScPeak = std::max (blockScPeak, band);
                const float c = band > env ? attack : release;
                env = c * env + (1.0f - c) * band;

                reductionDb = std::clamp (fastToDb (env) - thresholdDb, 0.0f, maxReductionDb);

                if (listen)
                {
                    l[i] = detSig;
                    r[i] = detSig;
                    maxRed = std::max (maxRed, reductionDb);
                    continue;
                }

                if (wideband)
                {
                    const float g = fastToGain (-reductionDb);
                    l[i] *= g;
                    r[i] *= g;
                    maxRed = std::max (maxRed, reductionDb);
                }
                else
                {
                    if ((i & 31) == 0 && (std::abs (reductionDb - appliedDb) > 0.1f || shelfHz != appliedShelfHz))
                    {
                        shelf.setHighShelf (fs, shelfHz, -reductionDb);
                        appliedDb = reductionDb;
                        appliedShelfHz = shelfHz;
                    }

                    shelf.processStereo (l[i], r[i]);
                    maxRed = std::max (maxRed, appliedDb);
                }
            }
            lastSidechainDb = toDb (blockScPeak);
            return fastToGain (-maxRed);
        }

    private:
        void updateDetector() noexcept
        {
            const float nextHz = clampDetectorHz (detectorHz, fs);
            if (nextHz != configuredDetectorHz)
            {
                detector.setBandPass (fs, nextHz, 1.4);
                detector.reset();
                configuredDetectorHz = nextHz;
                env = 0.0f;
                appliedDb = -1.0f;
                appliedShelfHz = -1.0f;
            }
        }

        double fs = 48000.0;
        Biquad detector, shelf;
        float configuredDetectorHz = -1.0f, appliedShelfHz = -1.0f;
        float attack = 0, release = 0, env = 0, reductionDb = 0, appliedDb = -1;
    };
}
