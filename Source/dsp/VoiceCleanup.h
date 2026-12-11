#pragma once

#include "dsp/Biquad.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Spoken-voice clean-up, three independent stages, allocation-free on the audio thread:
//  - Plosives: a "p"/"b" pop is a burst where the band below ~150 Hz dwarfs everything above
//    300 Hz. Only the low band is turned down (complementary split: bit-exact when idle).
//  - Mouth clicks: a burst above 3 kHz, far over that band's recent RMS, that is over within
//    1 ms. Sustained onsets ("s", "t") last longer and are left alone. Needs ~2 ms lookahead,
//    so this stage alone adds latency (latencySamples()).
//  - Breaths: HF-dominant sound well below the recent speech level, lasting longer than a
//    fricative (120 ms), is turned down by breathDb.
// Detection runs on the mid (L+R)/2 signal with dedicated filters; gains go to both channels.
namespace omx
{
    class VoiceCleanup
    {
    public:
        bool  breathOn = false;
        float breathDb = -12.0f;   // -24..0 dB
        bool  plosiveOn = false;
        bool  clickOn = false;

        void prepare (double sampleRate)
        {
            fs = sampleRate > 0.0 ? sampleRate : 48000.0;
            const auto coef = [this] (double ms) { return (float) std::exp (-1000.0 / (ms * fs)); };
            aFast = coef (1.0);    rFast = coef (20.0);
            aBand = coef (0.5);    rBand = coef (25.0);
            rSpeech = coef (3000.0);
            aClickRms = coef (15.0);
            aGp = coef (0.5);      rGp = coef (60.0);
            cGc = coef (0.1);
            aGb = coef (15.0);     rGb = coef (40.0);
            clickMaxLen = std::max (1, (int) (0.001 * fs));
            clickPad = std::max (1, (int) (0.0005 * fs));
            delay = clickMaxLen + clickPad + 4;
            breathMinLen = std::max (1, (int) (0.120 * fs));
            ringL.assign ((size_t) delay + 1, 0.0f); ringR = ringL; ringHpL = ringL; ringHpR = ringL;
            reset();
        }

        void reset() noexcept
        {
            for (auto* b : { &lowSplit, &clickHp, &plosiveDetHp, &voiceDetLp, &airDetHp })
                b->reset();
            lowSplit.setLowPass (fs, 150.0);
            clickHp.setHighPass (fs, 3000.0);
            plosiveDetHp.setHighPass (fs, 300.0);
            voiceDetLp.setLowPass (fs, 900.0);
            airDetHp.setHighPass (fs, 1500.0);
            envFast = envLow = envHigh = envVoice = envAir = 0.0f;
            speechRef = 0.0f; clickMs2 = 0.0f;
            gp = gc = gb = 1.0f;
            breathRun = 0; clickRun = 0; clickRunStart = 0;
            markFrom = markTo = -1;
            pos = 0; ringPos = 0;
            std::fill (ringL.begin(), ringL.end(), 0.0f);
            std::fill (ringR.begin(), ringR.end(), 0.0f);
            std::fill (ringHpL.begin(), ringHpL.end(), 0.0f);
            std::fill (ringHpR.begin(), ringHpR.end(), 0.0f);
        }

        // Only the click stage looks ahead; the strip adds this to its latency while it is on.
        int latencySamples() const noexcept { return clickOn ? delay : 0; }
        int lookaheadSamples() const noexcept { return delay; }

        // Returns the lowest breath x plosive gain in the block, for a reduction meter.
        float process (float* L, float* R, int n) noexcept
        {
            if (clickOn != clickWasOn)   // the delay line comes in or out: start it clean
            {
                std::fill (ringL.begin(), ringL.end(), 0.0f);
                std::fill (ringR.begin(), ringR.end(), 0.0f);
                std::fill (ringHpL.begin(), ringHpL.end(), 0.0f);
                std::fill (ringHpR.begin(), ringHpR.end(), 0.0f);
                markFrom = markTo = -1;
                clickRun = 0;
                clickWasOn = clickOn;
            }
            const bool useDelay = clickOn && ! ringL.empty();
            const int ringSize = (int) ringL.size();

            const float breathTarget = std::pow (10.0f, std::clamp (breathDb, -24.0f, 0.0f) / 20.0f);
            float minGain = 1.0f;
            for (int i = 0; i < n; ++i, ++pos)
            {
                const float l = L[i], r = R[i];
                const float m = 0.5f * (l + r);

                const float lowL = lowSplit.process (l, 0), lowR = lowSplit.process (r, 1);
                follow (envFast, std::abs (m), aFast, rFast);
                speechRef = std::max (envFast, speechRef * rSpeech);

                // Plosive: low band far above everything over 300 Hz.
                float gpTarget = 1.0f;
                if (plosiveOn)
                {
                    const float lowM = 0.5f * (lowL + lowR);
                    follow (envLow, std::abs (lowM), aBand, rBand);
                    follow (envHigh, std::abs (plosiveDetHp.process (m, 0)), aBand, rBand);
                    const float limit = 4.0f * envHigh;   // 12 dB
                    if (envLow > 0.03f && envLow > limit)
                        gpTarget = std::max (0.125f, limit / envLow);   // at most -18 dB
                }
                gp = gpTarget < gp ? gpTarget + aGp * (gp - gpTarget) : gpTarget + rGp * (gp - gpTarget);

                // Breath: quiet, airy and long enough not to be a fricative.
                float gbTarget = 1.0f;
                if (breathOn)
                {
                    follow (envVoice, std::abs (voiceDetLp.process (m, 0)), aBand, rBand);
                    follow (envAir, std::abs (airDetHp.process (m, 0)), aBand, rBand);
                    const bool quiet = speechRef > 0.003f && envFast < 0.3f * speechRef;   // > 10 dB under speech
                    const bool airy = envAir > envVoice;
                    breathRun = (quiet && airy) ? std::min (breathRun + 1, breathMinLen) : 0;
                    if (breathRun >= breathMinLen)
                        gbTarget = breathTarget;
                }
                gb = gbTarget < gb ? gbTarget + aGb * (gb - gbTarget) : gbTarget + rGb * (gb - gbTarget);

                const float yL = gb * (l - (1.0f - gp) * lowL);
                const float yR = gb * (r - (1.0f - gp) * lowR);
                minGain = std::min (minGain, gb * gp);

                if (! useDelay)
                {
                    L[i] = yL;
                    R[i] = yR;
                    continue;
                }

                // Click: detect on the live signal, repair the delayed one.
                const float hpL = gb * clickHp.process (l, 0), hpR = gb * clickHp.process (r, 1);
                const float hpM = 0.5f * (hpL + hpR);
                const float e = hpM * hpM;
                const bool above = std::abs (hpM) > 0.01f && e > 25.0f * clickMs2 + 1.0e-7f;   // 14 dB over the HF RMS
                if (above)
                {
                    if (clickRun == 0)
                        clickRunStart = pos;
                    ++clickRun;
                }
                else
                {
                    if (clickRun > 0 && clickRun <= clickMaxLen)
                    {
                        const auto from = clickRunStart - clickPad, to = pos + clickPad;
                        const bool stale = markTo < 0 || markTo < pos - delay;   // previous region already played out
                        markFrom = stale ? from : std::min (markFrom, from);
                        markTo = std::max (markTo, to);
                    }
                    clickRun = 0;
                }
                // Always tracks, so a sustained sound soon stops counting as "above" (and ends as a long
                // run, never a click); a 1 ms spike barely moves this 15 ms average.
                clickMs2 = e + aClickRms * (clickMs2 - e);

                ringL[(size_t) ringPos] = yL;     ringR[(size_t) ringPos] = yR;
                ringHpL[(size_t) ringPos] = hpL;  ringHpR[(size_t) ringPos] = hpR;
                int readPos = ringPos - delay;
                if (readPos < 0) readPos += ringSize;
                if (++ringPos >= ringSize) ringPos = 0;

                const auto outPos = pos - delay;
                const float gcTarget = (outPos >= markFrom && outPos <= markTo) ? 0.15f : 1.0f;
                gc = gcTarget + cGc * (gc - gcTarget);
                L[i] = ringL[(size_t) readPos] - (1.0f - gc) * ringHpL[(size_t) readPos];
                R[i] = ringR[(size_t) readPos] - (1.0f - gc) * ringHpR[(size_t) readPos];
            }
            return minGain;
        }

    private:
        static void follow (float& env, float x, float a, float r) noexcept
        {
            env = x > env ? x + a * (env - x) : x + r * (env - x);
        }

        double fs = 48000.0;
        Biquad lowSplit, clickHp, plosiveDetHp, voiceDetLp, airDetHp;
        float aFast = 0, rFast = 0, aBand = 0, rBand = 0, rSpeech = 0, aClickRms = 0;
        float aGp = 0, rGp = 0, cGc = 0, aGb = 0, rGb = 0;
        float envFast = 0, envLow = 0, envHigh = 0, envVoice = 0, envAir = 0;
        float speechRef = 0, clickMs2 = 0;
        float gp = 1, gc = 1, gb = 1;
        int breathRun = 0, breathMinLen = 1;
        int clickRun = 0, clickMaxLen = 1, clickPad = 1, delay = 1;
        bool clickWasOn = false;
        std::int64_t pos = 0, clickRunStart = 0, markFrom = -1, markTo = -1;
        std::vector<float> ringL, ringR, ringHpL, ringHpR;
        int ringPos = 0;
    };
}
