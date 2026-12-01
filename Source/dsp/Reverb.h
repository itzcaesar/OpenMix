#pragma once

// Pro-R style stereo Schroeder/Freeverb reverb for input strips: 8 parallel lowpass-damped combs +
// 4 series allpasses per channel, adjustable wet-path HPF (default 120 Hz) + wet post-EQ Brightness
// high-shelf shaping (-1..+1), 0..100 ms pre-delay, stereo width matrix, smoothed mix, and denormal flushing.
// Plain C++, no JUCE: covered by CoreTests.

#include "dsp/Biquad.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace omx
{
    class Reverb
    {
    public:
        static constexpr int kNumCombs = 8;
        static constexpr int kNumAllpasses = 4;

        float roomSize   = 0.45f;   // 0..1
        float damping    = 0.50f;   // 0..1
        float preDelayMs = 15.0f;   // 0..100 ms
        float width      = 1.0f;    // 0..1
        float mix        = 0.20f;   // 0..1
        float brightness = 0.0f;    // -1 (dark) .. +1 (airy)
        float hpfHz      = 120.0f;  // 20..500 Hz input HPF on wet feed

        void prepare (double sampleRateIn)
        {
            sampleRate = (std::isfinite (sampleRateIn) && sampleRateIn > 0.0)
                             ? std::clamp (sampleRateIn, 8000.0, 192000.0)
                             : 48000.0;

            static constexpr int combTunings[kNumCombs] { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
            static constexpr int allpassTunings[kNumAllpasses] { 556, 441, 341, 225 };
            const double scale = sampleRate / 44100.0;
            const int preDelaySize = (int) std::ceil (sampleRate * 0.105) + 4;

            for (int ch = 0; ch < 2; ++ch)
            {
                preDelayBuf[(size_t) ch].assign ((size_t) preDelaySize, 0.0f);
                const int spread = (ch == 1) ? std::max (1, (int) std::lround (23.0 * scale)) : 0;
                for (int i = 0; i < kNumCombs; ++i)
                    combs[(size_t) ch][(size_t) i].buf.assign (
                        (size_t) std::max (1, (int) std::lround (combTunings[i] * scale) + spread), 0.0f);
                for (int i = 0; i < kNumAllpasses; ++i)
                    allpasses[(size_t) ch][(size_t) i].buf.assign (
                        (size_t) std::max (1, (int) std::lround (allpassTunings[i] * scale) + spread), 0.0f);
            }

            mixAlpha = (float) (1.0 - std::exp (-1.0 / (0.020 * sampleRate)));
            configuredBrightness = -99.0f;
            configuredHpfHz = -1.0f;

            updateCoefficients();
            reset();
            prepared = true;
        }

        void reset() noexcept
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                std::fill (preDelayBuf[(size_t) ch].begin(), preDelayBuf[(size_t) ch].end(), 0.0f);
                hpState[(size_t) ch] = 0.0f;
                for (auto& comb : combs[(size_t) ch])
                {
                    std::fill (comb.buf.begin(), comb.buf.end(), 0.0f);
                    comb.pos = 0;
                    comb.filterStore = 0.0f;
                }
                for (auto& ap : allpasses[(size_t) ch])
                {
                    std::fill (ap.buf.begin(), ap.buf.end(), 0.0f);
                    ap.pos = 0;
                }
            }
            brightShelf.reset();
            preDelayPos = 0;
            smoothedMix = std::clamp (mix, 0.0f, 1.0f);
        }

        void process (float* left, float* right, int numSamples) noexcept
        {
            if (! prepared || left == nullptr || right == nullptr || numSamples <= 0)
                return;

            updateCoefficients();

            const int pdBufSize = (int) preDelayBuf[0].size();
            const int pdMax = std::max (0, pdBufSize - 2);
            const int preDelaySamples = std::clamp ((int) std::lround (std::clamp (preDelayMs, 0.0f, 100.0f) * 0.001 * sampleRate),
                                                    0, pdMax);
            const float w = std::clamp (width, 0.0f, 1.0f);
            const float wet1 = 0.5f * (1.0f + w);
            const float wet2 = 0.5f * (1.0f - w);
            const float targetMix = std::clamp (mix, 0.0f, 1.0f);
            const bool useBright = std::abs (configuredBrightness) > 0.02f;
            constexpr float kWetGain = 0.035f;

            for (int n = 0; n < numSamples; ++n)
            {
                smoothedMix += (targetMix - smoothedMix) * mixAlpha;

                const float dryL = std::isfinite (left[n]) ? left[n] : 0.0f;
                const float dryR = std::isfinite (right[n]) ? right[n] : 0.0f;

                // 1st-order HPF on wet feed keeps low-end mud out of the reverb tail.
                const float lpL = flushDenormal (hpState[0] * hpCoeff + dryL * (1.0f - hpCoeff));
                const float lpR = flushDenormal (hpState[1] * hpCoeff + dryR * (1.0f - hpCoeff));
                hpState[0] = lpL;
                hpState[1] = lpR;
                const float inL = dryL - lpL;
                const float inR = dryR - lpR;

                preDelayBuf[0][(size_t) preDelayPos] = inL;
                preDelayBuf[1][(size_t) preDelayPos] = inR;
                int readPos = preDelayPos - preDelaySamples;
                if (readPos < 0)
                    readPos += pdBufSize;
                const float pdL = preDelayBuf[0][(size_t) readPos];
                const float pdR = preDelayBuf[1][(size_t) readPos];
                if (++preDelayPos >= pdBufSize)
                    preDelayPos = 0;

                float wetL = 0.0f;
                float wetR = 0.0f;
                for (int i = 0; i < kNumCombs; ++i)
                {
                    wetL += combs[0][(size_t) i].process (pdL);
                    wetR += combs[1][(size_t) i].process (pdR);
                }
                wetL *= kWetGain;
                wetR *= kWetGain;

                for (int i = 0; i < kNumAllpasses; ++i)
                {
                    wetL = allpasses[0][(size_t) i].process (wetL);
                    wetR = allpasses[1][(size_t) i].process (wetR);
                }

                if (useBright)
                    brightShelf.processStereo (wetL, wetR);

                const float m = smoothedMix;
                const float outL = dryL * (1.0f - m) + (wetL * wet1 + wetR * wet2) * m;
                const float outR = dryR * (1.0f - m) + (wetR * wet1 + wetL * wet2) * m;
                left[n]  = flushDenormal (outL);
                right[n] = flushDenormal (outR);
            }
        }

        bool isPrepared() const noexcept { return prepared; }

    private:
        static float flushDenormal (float v) noexcept
        {
            return std::abs (v) < 1.0e-18f ? 0.0f : v;
        }

        struct Comb
        {
            std::vector<float> buf;
            int pos = 0;
            float filterStore = 0.0f;
            float feedback = 0.84f;
            float damp1 = 0.5f;
            float damp2 = 0.5f;

            float process (float input) noexcept
            {
                const float output = buf[(size_t) pos];
                filterStore = flushDenormal (output * damp2 + filterStore * damp1);
                buf[(size_t) pos] = flushDenormal (input + filterStore * feedback);
                if (++pos >= (int) buf.size())
                    pos = 0;
                return output;
            }
        };

        struct Allpass
        {
            std::vector<float> buf;
            int pos = 0;

            float process (float input) noexcept
            {
                const float bufOut = buf[(size_t) pos];
                const float output = -input + bufOut;
                buf[(size_t) pos] = flushDenormal (input + bufOut * 0.5f);
                if (++pos >= (int) buf.size())
                    pos = 0;
                return output;
            }
        };

        void updateCoefficients() noexcept
        {
            const float r = std::clamp (roomSize, 0.0f, 1.0f);
            const float d = std::clamp (damping, 0.0f, 1.0f);
            const float fb = 0.70f + 0.28f * r;
            const float damp2 = 1.0f - d;
            for (int ch = 0; ch < 2; ++ch)
            {
                for (auto& comb : combs[(size_t) ch])
                {
                    comb.feedback = fb;
                    comb.damp1 = d;
                    comb.damp2 = damp2;
                }
            }

            const float nextHpf = std::clamp (std::isfinite (hpfHz) ? hpfHz : 120.0f, 20.0f, 500.0f);
            if (std::abs (nextHpf - configuredHpfHz) > 0.5f)
            {
                constexpr double twoPi = 6.28318530717958647692;
                hpCoeff = (float) std::exp (-twoPi * (double) nextHpf / sampleRate);
                configuredHpfHz = nextHpf;
            }

            const float nextBr = std::clamp (std::isfinite (brightness) ? brightness : 0.0f, -1.0f, 1.0f);
            if (std::abs (nextBr - configuredBrightness) > 0.01f)
            {
                brightShelf.setHighShelf (sampleRate, 3200.0, (double) nextBr * 7.5, 0.65);
                configuredBrightness = nextBr;
            }
        }

        double sampleRate = 48000.0;
        bool prepared = false;
        float hpCoeff = 0.984f;
        float mixAlpha = 0.001f;
        float smoothedMix = 0.20f;
        float configuredHpfHz = -1.0f;
        float configuredBrightness = -99.0f;
        std::array<float, 2> hpState {};
        Biquad brightShelf;
        std::array<std::vector<float>, 2> preDelayBuf;
        int preDelayPos = 0;
        std::array<std::array<Comb, kNumCombs>, 2> combs;
        std::array<std::array<Allpass, kNumAllpasses>, 2> allpasses;
    };
}
