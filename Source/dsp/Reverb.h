#pragma once

// Pro-R style stereo Schroeder/Freeverb reverb for input strips: 8 parallel lowpass-damped combs +
// 4 series allpasses per channel, adjustable wet-path HPF (default 120 Hz) + wet post-EQ Brightness
// high-shelf shaping (-1..+1), 0..100 ms pre-delay, stereo width matrix, smoothed mix, and denormal flushing.
// Plain C++, no JUCE: covered by CoreTests.

#include "dsp/Biquad.h"
#include "dsp/AudioSafety.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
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
            const bool badIn = AudioSafety::containsNonFinite (left, numSamples)
                            || AudioSafety::containsNonFinite (right, numSamples);
            constexpr float kWetGain = 0.035f;
            constexpr float kAntiDenorm = 1.0e-25f;
            constexpr int kChunk = 64;

            float pdChunkL[kChunk], pdChunkR[kChunk];
            float wetChunkL[kChunk], wetChunkR[kChunk];
            float dryChunkL[kChunk], dryChunkR[kChunk];

            const float hpc = hpCoeff, oneMinusHpc = 1.0f - hpCoeff;
            float hpL = hpState[0], hpR = hpState[1];
            int pdPos = preDelayPos;
            float* pdBuf0 = preDelayBuf[0].data();
            float* pdBuf1 = preDelayBuf[1].data();

            for (int offset = 0; offset < numSamples; offset += kChunk)
            {
                const int cn = std::min (kChunk, numSamples - offset);
                float* lp = left + offset;
                float* rp = right + offset;

                // 1. Input sanitize + 1st-order wet HPF + pre-delay line
                for (int i = 0; i < cn; ++i)
                {
                    float dl = lp[i], dr = rp[i];
                    if (badIn)
                    {
                        if (! std::isfinite (dl)) dl = 0.0f;
                        if (! std::isfinite (dr)) dr = 0.0f;
                    }
                    dryChunkL[i] = dl;
                    dryChunkR[i] = dr;

                    hpL = hpL * hpc + dl * oneMinusHpc + kAntiDenorm;
                    hpR = hpR * hpc + dr * oneMinusHpc + kAntiDenorm;
                    pdBuf0[pdPos] = dl - hpL;
                    pdBuf1[pdPos] = dr - hpR;

                    int readPos = pdPos - preDelaySamples;
                    if (readPos < 0) readPos += pdBufSize;
                    pdChunkL[i] = pdBuf0[readPos];
                    pdChunkR[i] = pdBuf1[readPos];
                    if (++pdPos >= pdBufSize) pdPos = 0;
                }

                // 2. 8 parallel damped combs per channel: 4-wide SSE2 XMM register groups
                // overlap all 16 comb feedback/damper chains simultaneously without pointer chasing.
               #if OMX_SAFETY_SSE2
                {
                    float* bL[kNumCombs], *bR[kNumCombs];
                    int szL[kNumCombs], szR[kNumCombs], pL[kNumCombs], pR[kNumCombs];
                    for (int c = 0; c < kNumCombs; ++c)
                    {
                        bL[c] = combs[0][(size_t) c].buf.data(); szL[c] = (int) combs[0][(size_t) c].buf.size(); pL[c] = combs[0][(size_t) c].pos;
                        bR[c] = combs[1][(size_t) c].buf.data(); szR[c] = (int) combs[1][(size_t) c].buf.size(); pR[c] = combs[1][(size_t) c].pos;
                    }

                    const __m128 fbVec = _mm_set1_ps (combs[0][0].feedback);
                    const __m128 d1Vec = _mm_set1_ps (combs[0][0].damp1);
                    const __m128 d2Vec = _mm_set1_ps (combs[0][0].damp2);
                    const __m128 antiV = _mm_set1_ps (kAntiDenorm);

                    __m128 fsL0 = _mm_setr_ps (combs[0][0].filterStore, combs[0][1].filterStore, combs[0][2].filterStore, combs[0][3].filterStore);
                    __m128 fsL1 = _mm_setr_ps (combs[0][4].filterStore, combs[0][5].filterStore, combs[0][6].filterStore, combs[0][7].filterStore);
                    __m128 fsR0 = _mm_setr_ps (combs[1][0].filterStore, combs[1][1].filterStore, combs[1][2].filterStore, combs[1][3].filterStore);
                    __m128 fsR1 = _mm_setr_ps (combs[1][4].filterStore, combs[1][5].filterStore, combs[1][6].filterStore, combs[1][7].filterStore);

                    alignas (16) float wL0[4], wL1[4], wR0[4], wR1[4];
                    for (int i = 0; i < cn; ++i)
                    {
                        const __m128 oL0 = _mm_setr_ps (bL[0][pL[0]], bL[1][pL[1]], bL[2][pL[2]], bL[3][pL[3]]);
                        const __m128 oL1 = _mm_setr_ps (bL[4][pL[4]], bL[5][pL[5]], bL[6][pL[6]], bL[7][pL[7]]);
                        const __m128 oR0 = _mm_setr_ps (bR[0][pR[0]], bR[1][pR[1]], bR[2][pR[2]], bR[3][pR[3]]);
                        const __m128 oR1 = _mm_setr_ps (bR[4][pR[4]], bR[5][pR[5]], bR[6][pR[6]], bR[7][pR[7]]);

                        fsL0 = _mm_add_ps (_mm_add_ps (_mm_mul_ps (oL0, d2Vec), _mm_mul_ps (fsL0, d1Vec)), antiV);
                        fsL1 = _mm_add_ps (_mm_add_ps (_mm_mul_ps (oL1, d2Vec), _mm_mul_ps (fsL1, d1Vec)), antiV);
                        fsR0 = _mm_add_ps (_mm_add_ps (_mm_mul_ps (oR0, d2Vec), _mm_mul_ps (fsR0, d1Vec)), antiV);
                        fsR1 = _mm_add_ps (_mm_add_ps (_mm_mul_ps (oR1, d2Vec), _mm_mul_ps (fsR1, d1Vec)), antiV);

                        const __m128 inLV = _mm_set1_ps (pdChunkL[i]);
                        const __m128 inRV = _mm_set1_ps (pdChunkR[i]);
                        _mm_store_ps (wL0, _mm_add_ps (inLV, _mm_mul_ps (fsL0, fbVec)));
                        _mm_store_ps (wL1, _mm_add_ps (inLV, _mm_mul_ps (fsL1, fbVec)));
                        _mm_store_ps (wR0, _mm_add_ps (inRV, _mm_mul_ps (fsR0, fbVec)));
                        _mm_store_ps (wR1, _mm_add_ps (inRV, _mm_mul_ps (fsR1, fbVec)));

                        bL[0][pL[0]] = wL0[0]; bL[1][pL[1]] = wL0[1]; bL[2][pL[2]] = wL0[2]; bL[3][pL[3]] = wL0[3];
                        bL[4][pL[4]] = wL1[0]; bL[5][pL[5]] = wL1[1]; bL[6][pL[6]] = wL1[2]; bL[7][pL[7]] = wL1[3];
                        bR[0][pR[0]] = wR0[0]; bR[1][pR[1]] = wR0[1]; bR[2][pR[2]] = wR0[2]; bR[3][pR[3]] = wR0[3];
                        bR[4][pR[4]] = wR1[0]; bR[5][pR[5]] = wR1[1]; bR[6][pR[6]] = wR1[2]; bR[7][pR[7]] = wR1[3];

                        for (int c = 0; c < kNumCombs; ++c)
                        {
                            if (++pL[c] >= szL[c]) pL[c] = 0;
                            if (++pR[c] >= szR[c]) pR[c] = 0;
                        }

                        __m128 sumL = _mm_add_ps (oL0, oL1);
                        sumL = _mm_add_ps (sumL, _mm_movehl_ps (sumL, sumL));
                        sumL = _mm_add_ss (sumL, _mm_shuffle_ps (sumL, sumL, 1));
                        wetChunkL[i] = _mm_cvtss_f32 (sumL) * kWetGain;

                        __m128 sumR = _mm_add_ps (oR0, oR1);
                        sumR = _mm_add_ps (sumR, _mm_movehl_ps (sumR, sumR));
                        sumR = _mm_add_ss (sumR, _mm_shuffle_ps (sumR, sumR, 1));
                        wetChunkR[i] = _mm_cvtss_f32 (sumR) * kWetGain;
                    }

                    _mm_store_ps (wL0, fsL0); _mm_store_ps (wL1, fsL1);
                    _mm_store_ps (wR0, fsR0); _mm_store_ps (wR1, fsR1);
                    for (int c = 0; c < 4; ++c)
                    {
                        combs[0][(size_t) c].filterStore = flushDenormal (wL0[c]);
                        combs[0][(size_t) (c + 4)].filterStore = flushDenormal (wL1[c]);
                        combs[1][(size_t) c].filterStore = flushDenormal (wR0[c]);
                        combs[1][(size_t) (c + 4)].filterStore = flushDenormal (wR1[c]);
                    }
                    for (int c = 0; c < kNumCombs; ++c)
                    {
                        combs[0][(size_t) c].pos = pL[c];
                        combs[1][(size_t) c].pos = pR[c];
                    }
                }
               #else
                std::memset (wetChunkL, 0, (size_t) cn * sizeof (float));
                std::memset (wetChunkR, 0, (size_t) cn * sizeof (float));
                for (int i = 0; i < kNumCombs; ++i)
                {
                    combs[0][(size_t) i].processAccumulate (pdChunkL, wetChunkL, cn);
                    combs[1][(size_t) i].processAccumulate (pdChunkR, wetChunkR, cn);
                }
                for (int i = 0; i < cn; ++i)
                {
                    wetChunkL[i] *= kWetGain;
                    wetChunkR[i] *= kWetGain;
                }
               #endif

                // 3. 4 series allpasses per channel, processed in contiguous L1 spans
                for (int i = 0; i < kNumAllpasses; ++i)
                {
                    allpasses[0][(size_t) i].processInPlace (wetChunkL, cn);
                    allpasses[1][(size_t) i].processInPlace (wetChunkR, cn);
                }

                // 4. Optional Brightness shelf (SSE2 block biquad) + smoothed stereo width mix
                if (useBright)
                    brightShelf.processBlockStereo (wetChunkL, wetChunkR, cn);

                float sm = smoothedMix;
                const float ma = mixAlpha;
                for (int i = 0; i < cn; ++i)
                {
                    sm += (targetMix - sm) * ma;
                    const float wl = wetChunkL[i], wr = wetChunkR[i];
                    const float outL = dryChunkL[i] * (1.0f - sm) + (wl * wet1 + wr * wet2) * sm;
                    const float outR = dryChunkR[i] * (1.0f - sm) + (wr * wet1 + wl * wet2) * sm;
                    lp[i] = flushDenormal (outL);
                    rp[i] = flushDenormal (outR);
                }
                smoothedMix = sm;
            }

            hpState[0] = flushDenormal (hpL);
            hpState[1] = flushDenormal (hpR);
            preDelayPos = pdPos;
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

            void processAccumulate (const float* __restrict in, float* __restrict accum, int count) noexcept
            {
                float* __restrict b = buf.data();
                const int sz = (int) buf.size();
                int p = pos;
                float fs = filterStore;
                const float fb = feedback, d1 = damp1, d2 = damp2;
                constexpr float kAntiDenorm = 1.0e-25f;

                int k = 0;
                while (k < count)
                {
                    const int span = std::min (count - k, sz - p);
                    for (int s = 0; s < span; ++s)
                    {
                        const float output = b[p + s];
                        accum[k + s] += output;
                        fs = output * d2 + fs * d1 + kAntiDenorm;
                        b[p + s] = in[k + s] + fs * fb;
                    }
                    p += span;
                    if (p >= sz) p = 0;
                    k += span;
                }
                pos = p;
                filterStore = flushDenormal (fs);
            }
        };

        struct Allpass
        {
            std::vector<float> buf;
            int pos = 0;

            void processInPlace (float* __restrict io, int count) noexcept
            {
                float* __restrict b = buf.data();
                const int sz = (int) buf.size();
                int p = pos;
                constexpr float kAntiDenorm = 1.0e-25f;

                int k = 0;
                while (k < count)
                {
                    const int span = std::min (count - k, sz - p);
                    for (int s = 0; s < span; ++s)
                    {
                        const float input = io[k + s];
                        const float bufOut = b[p + s];
                        io[k + s] = bufOut - input;
                        b[p + s] = input + bufOut * 0.5f + kAntiDenorm;
                    }
                    p += span;
                    if (p >= sz) p = 0;
                    k += span;
                }
                pos = p;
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
