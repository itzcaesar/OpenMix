#pragma once

// True peak (BS.1770-4 Annex 2): the peak of the signal between samples, estimated by 4x
// oversampling. A DAC or a lossy encoder rebuilds that waveform, so a file whose samples stay
// under 0 dBFS can still clip after it; streaming platforms ask for -1 dBTP.
// Plain C++, no JUCE: covered by CoreTests.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
 #define OMX_TP_SSE2 1
 #include <emmintrin.h>
#else
 #define OMX_TP_SSE2 0
#endif

namespace omx
{
    // 4x polyphase interpolator for one or two channels.
    // Stores a 16-sample mirrored ring (hist[pos] == hist[pos + 16]) and 13 aligned 4-lane
    // phase coefficient vectors so SSE2 evaluates all 4 fractional phases simultaneously
    // without ring-masking or scalar phase loops.
    class TruePeakDetector
    {
    public:
        static constexpr int taps = 49, phases = 4, delay = (taps - 1) / (2 * phases);   // 6 samples
        static constexpr int numTapGroups = (taps + phases - 1) / phases;               // 13 groups (52 floats)

        TruePeakDetector()
        {
            // Windowed sinc, cutoff at the original Nyquist (Blackman window).
            constexpr double pi = 3.14159265358979323846;
            for (int k = 0; k < taps; ++k)
            {
                const double t = (k - (taps - 1) / 2.0) / phases;
                const double sinc = t == 0.0 ? 1.0 : std::sin (pi * t) / (pi * t);
                const double w = 0.42 - 0.5 * std::cos (2.0 * pi * k / (taps - 1)) + 0.08 * std::cos (4.0 * pi * k / (taps - 1));
                const float c = (float) (sinc * w);
                coeffs[(size_t) k] = c;
                phaseCoeffs[(size_t) (k / phases)][(size_t) (k % phases)] = c;
            }
        }

        void reset() noexcept
        {
            hist.fill (0.0f);
            pos = histSize - 1;
        }

        float push (float x) noexcept
        {
            pos = (pos == 0) ? (histSize - 1) : (pos - 1);
            hist[(size_t) pos] = x;
            hist[(size_t) (pos + histSize)] = x;

           #if OMX_TP_SSE2
            const float* h = hist.data() + pos;
            // Note: j = 0 and j = 12 have zero Blackman window on phases (or only tiny tail);
            // unroll all 13 tap groups into two independent SSE2 accumulators to hide mul/add latency.
            __m128 acc0 = _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[0]),  _mm_set1_ps (h[0]));
            __m128 acc1 = _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[1]),  _mm_set1_ps (h[1]));
            acc0 = _mm_add_ps (acc0, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[2]),  _mm_set1_ps (h[2])));
            acc1 = _mm_add_ps (acc1, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[3]),  _mm_set1_ps (h[3])));
            acc0 = _mm_add_ps (acc0, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[4]),  _mm_set1_ps (h[4])));
            acc1 = _mm_add_ps (acc1, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[5]),  _mm_set1_ps (h[5])));
            acc0 = _mm_add_ps (acc0, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[6]),  _mm_set1_ps (h[6])));
            acc1 = _mm_add_ps (acc1, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[7]),  _mm_set1_ps (h[7])));
            acc0 = _mm_add_ps (acc0, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[8]),  _mm_set1_ps (h[8])));
            acc1 = _mm_add_ps (acc1, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[9]),  _mm_set1_ps (h[9])));
            acc0 = _mm_add_ps (acc0, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[10]), _mm_set1_ps (h[10])));
            acc1 = _mm_add_ps (acc1, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[11]), _mm_set1_ps (h[11])));
            acc0 = _mm_add_ps (acc0, _mm_mul_ps (_mm_loadu_ps (phaseCoeffs[12]), _mm_set1_ps (h[12])));

            const __m128 signClear = _mm_castsi128_ps (_mm_set1_epi32 (0x7fffffff));
            __m128 m = _mm_and_ps (_mm_add_ps (acc0, acc1), signClear);
            m = _mm_max_ps (m, _mm_shuffle_ps (m, m, _MM_SHUFFLE (2, 3, 0, 1)));
            m = _mm_max_ps (m, _mm_shuffle_ps (m, m, _MM_SHUFFLE (1, 0, 3, 2)));
            return _mm_cvtss_f32 (m);
           #else
            const float* h = hist.data() + pos;
            float peak = 0.0f;
            for (int p = 0; p < phases; ++p)
            {
                float y = 0.0f;
                for (int j = 0, k = p; k < taps; ++j, k += phases)
                    y += coeffs[(size_t) k] * h[j];
                peak = std::max (peak, std::abs (y));
            }
            return peak;
           #endif
        }

        // Joint stereo true-peak evaluation: shares coefficient loads across L and R.
        static float pushStereo (TruePeakDetector& dl, TruePeakDetector& dr, float xl, float xr) noexcept
        {
           #if OMX_TP_SSE2
            dl.pos = (dl.pos == 0) ? (histSize - 1) : (dl.pos - 1);
            dr.pos = dl.pos;
            dl.hist[(size_t) dl.pos] = xl; dl.hist[(size_t) (dl.pos + histSize)] = xl;
            dr.hist[(size_t) dr.pos] = xr; dr.hist[(size_t) (dr.pos + histSize)] = xr;

            const float* hl = dl.hist.data() + dl.pos;
            const float* hr = dr.hist.data() + dr.pos;
            const auto& pc = dl.phaseCoeffs;

            const __m128 c0  = _mm_loadu_ps (pc[0]);
            const __m128 c1  = _mm_loadu_ps (pc[1]);
            __m128 al0 = _mm_mul_ps (c0, _mm_set1_ps (hl[0]));
            __m128 ar0 = _mm_mul_ps (c0, _mm_set1_ps (hr[0]));
            __m128 al1 = _mm_mul_ps (c1, _mm_set1_ps (hl[1]));
            __m128 ar1 = _mm_mul_ps (c1, _mm_set1_ps (hr[1]));

            #define OMX_TP_STEP_PAIR(J0, J1) \
                { \
                    const __m128 ca = _mm_loadu_ps (pc[J0]); \
                    const __m128 cb = _mm_loadu_ps (pc[J1]); \
                    al0 = _mm_add_ps (al0, _mm_mul_ps (ca, _mm_set1_ps (hl[J0]))); \
                    ar0 = _mm_add_ps (ar0, _mm_mul_ps (ca, _mm_set1_ps (hr[J0]))); \
                    al1 = _mm_add_ps (al1, _mm_mul_ps (cb, _mm_set1_ps (hl[J1]))); \
                    ar1 = _mm_add_ps (ar1, _mm_mul_ps (cb, _mm_set1_ps (hr[J1]))); \
                }
            OMX_TP_STEP_PAIR (2, 3)
            OMX_TP_STEP_PAIR (4, 5)
            OMX_TP_STEP_PAIR (6, 7)
            OMX_TP_STEP_PAIR (8, 9)
            OMX_TP_STEP_PAIR (10, 11)
            #undef OMX_TP_STEP_PAIR

            const __m128 c12 = _mm_loadu_ps (pc[12]);
            al0 = _mm_add_ps (al0, _mm_mul_ps (c12, _mm_set1_ps (hl[12])));
            ar0 = _mm_add_ps (ar0, _mm_mul_ps (c12, _mm_set1_ps (hr[12])));

            const __m128 signClear = _mm_castsi128_ps (_mm_set1_epi32 (0x7fffffff));
            const __m128 ml = _mm_and_ps (_mm_add_ps (al0, al1), signClear);
            const __m128 mr = _mm_and_ps (_mm_add_ps (ar0, ar1), signClear);
            __m128 m = _mm_max_ps (ml, mr);
            m = _mm_max_ps (m, _mm_shuffle_ps (m, m, _MM_SHUFFLE (2, 3, 0, 1)));
            m = _mm_max_ps (m, _mm_shuffle_ps (m, m, _MM_SHUFFLE (1, 0, 3, 2)));
            return _mm_cvtss_f32 (m);
           #else
            return std::max (dl.push (xl), dr.push (xr));
           #endif
        }

    private:
        static constexpr int histSize = 16;
        alignas (16) float phaseCoeffs[numTapGroups][phases] {};
        std::array<float, taps> coeffs {};
        std::array<float, histSize * 2> hist {};
        int pos = histSize - 1;
    };

    // Highest true peak of a stereo signal since the last reset.
    class TruePeakMeter
    {
    public:
        void reset() noexcept { l.reset(); r.reset(); maxPeak = 0.0f; }

        void push (const float* left, const float* right, int numSamples) noexcept
        {
            float mp = maxPeak;
            for (int i = 0; i < numSamples; ++i)
                mp = std::max (mp, TruePeakDetector::pushStereo (l, r, left[i], right[i]));
            maxPeak = mp;
        }

        float peak() const noexcept { return maxPeak; }
        double peakDb() const noexcept { return maxPeak > 0.0f ? 20.0 * std::log10 ((double) maxPeak) : -100.0; }

    private:
        TruePeakDetector l, r;
        float maxPeak = 0.0f;
    };

    // Pro-L 2 style stereo-linked true-peak limiter with 4x oversampled lookahead,
    // selectable limiting Style (Transparent / Punchy / Modern / Dynamic), and peak telemetry.
    class TruePeakLimiter
    {
    public:
        enum class Style : int { Transparent = 0, Punchy = 1, Modern = 2, Dynamic = 3 };

        static constexpr int latency = TruePeakDetector::delay + 1;

        int   style     = (int) Style::Transparent;
        float lastOutDb = -100.0f;

        void prepare (double sampleRate, float releaseSeconds = 0.15f) noexcept
        {
            sr = (sampleRate > 0.0 && std::isfinite (sampleRate)) ? sampleRate : 48000.0;
            currentReleaseSec = std::clamp (releaseSeconds, 0.005f, 2.0f);
            configuredStyle = -1;
            updateReleaseCoeff();
            reset();
        }

        void setReleaseSeconds (float releaseSeconds) noexcept
        {
            const float clamped = std::clamp (releaseSeconds, 0.005f, 2.0f);
            if ((std::abs (clamped - currentReleaseSec) > 1.0e-4f || style != configuredStyle) && sr > 0.0)
            {
                currentReleaseSec = clamped;
                updateReleaseCoeff();
            }
        }

        void reset() noexcept
        {
            dl.reset(); dr.reset();
            for (auto& b : delayed) b.fill (0.0f);
            targets.fill (1.0f);
            pos = 0;
            targetPos = 0;
            gain = 1.0f;
            slowGain = 1.0f;
            lastOutDb = -100.0f;
        }

        // In place. Returns the smallest gain used in this block (1 = no limiting).
        float process (float* left, float* right, int numSamples, float ceiling) noexcept
        {
            if (style != configuredStyle && sr > 0.0)
                updateReleaseCoeff();

            const Style st = (Style) std::clamp (style, 0, (int) Style::Dynamic);
            const bool dualStage = (st == Style::Modern || st == Style::Dynamic);
            const float effFastRel = (st == Style::Modern) ? release : fastRelease;
            const float rel = release, sRel = slowRelease;
            float g = gain, sg = slowGain;
            float minGain = 1.0f;
            float maxOut = 0.0f;
            int slot = pos;
            int tSlot = targetPos;

            for (int i = 0; i < numSamples; ++i)
            {
                std::uint32_t bl, br;
                std::memcpy (&bl, left + i, 4);
                std::memcpy (&br, right + i, 4);
                const float l = ((bl & 0x7f800000u) != 0x7f800000u) ? left[i]  : 0.0f;
                const float r = ((br & 0x7f800000u) != 0x7f800000u) ? right[i] : 0.0f;
                const float peak = TruePeakDetector::pushStereo (dl, dr, l, r);

                targets[(size_t) tSlot] = peak > ceiling ? ceiling / peak : 1.0f;
                if (++tSlot == 3) tSlot = 0;
                const float target = std::min (targets[0], std::min (targets[1], targets[2]));

                if (dualStage)
                {
                    sg = target < sg ? target : target + (sg - target) * sRel;
                    const float gFast = target < g ? target : target + (g - target) * effFastRel;
                    g = std::min (gFast, std::max (sg, target));
                }
                else
                {
                    g = target < g ? target : target + (g - target) * rel;
                }

                const float outL = delayed[0][(size_t) slot], outR = delayed[1][(size_t) slot];
                delayed[0][(size_t) slot] = l;
                delayed[1][(size_t) slot] = r;
                if (++slot == latency) slot = 0;

                const float fl = std::clamp (outL * g, -ceiling, ceiling);
                const float fr = std::clamp (outR * g, -ceiling, ceiling);
                left[i]  = fl;
                right[i] = fr;
                maxOut   = std::max (maxOut, std::max (std::abs (fl), std::abs (fr)));
                minGain  = std::min (minGain, g);
            }
            pos = slot;
            targetPos = tSlot;
            gain = g;
            slowGain = sg;
            lastOutDb = maxOut > 1.0e-5f ? (20.0f * std::log10 (maxOut)) : -100.0f;
            return minGain;
        }

    private:
        void updateReleaseCoeff() noexcept
        {
            double mult = 1.0;
            const int st = std::clamp (style, 0, (int) Style::Dynamic);
            if (st == (int) Style::Punchy)  mult = 1.45;
            else if (st == (int) Style::Modern) mult = 0.65;
            else if (st == (int) Style::Dynamic) mult = 0.45;

            release     = (float) std::exp (-1.0 / (std::max (0.005, (double) currentReleaseSec * mult) * sr));
            fastRelease = (float) std::exp (-1.0 / (0.018 * sr));
            slowRelease = (float) std::exp (-1.0 / (std::max (0.08, (double) currentReleaseSec * 2.5) * sr));
            configuredStyle = st;
        }

        TruePeakDetector dl, dr;
        std::array<std::array<float, latency>, 2> delayed {};
        std::array<float, 3> targets { 1.0f, 1.0f, 1.0f };
        int pos = 0;
        int targetPos = 0;
        double sr = 48000.0;
        float currentReleaseSec = 0.15f;
        int configuredStyle = -1;
        float release = 0.9998f, fastRelease = 0.998f, slowRelease = 0.9999f, gain = 1.0f, slowGain = 1.0f;
    };

    // Phase correlation of a stereo signal, smoothed over ~300 ms: +1 = mono (in phase),
    // 0 = unrelated (wide stereo), -1 = out of phase (cancels when summed to mono).
    class CorrelationMeter
    {
    public:
        void reset() noexcept { lr = ll = rr = 0.0; }

        void push (const float* left, const float* right, int numSamples, double sampleRate) noexcept
        {
            if (numSamples <= 0)
                return;
            double sLR = 0.0, sLL = 0.0, sRR = 0.0;
            for (int i = 0; i < numSamples; ++i)
            {
                sLR += (double) left[i] * right[i];
                sLL += (double) left[i] * left[i];
                sRR += (double) right[i] * right[i];
            }
            const double a = 1.0 - std::exp (-numSamples / (0.3 * (sampleRate > 0.0 ? sampleRate : 48000.0)));
            lr += a * (sLR / numSamples - lr);
            ll += a * (sLL / numSamples - ll);
            rr += a * (sRR / numSamples - rr);
        }

        // 0 while there's (almost) no signal.
        double value() const noexcept
        {
            const double d = std::sqrt (ll * rr);
            return d > 1.0e-10 ? std::clamp (lr / d, -1.0, 1.0) : 0.0;
        }

    private:
        double lr = 0.0, ll = 0.0, rr = 0.0;
    };
}
