#pragma once

// Small, allocation-free building blocks that keep the signal path safe.
// Plain C++ (no JUCE) so they can be unit-tested on their own.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
 #define OMX_SAFETY_SSE2 1
 #include <emmintrin.h>
#else
 #define OMX_SAFETY_SSE2 0
#endif

namespace AudioSafety
{
    // True if any sample is NaN or infinite (e.g. a misbehaving plugin). Checks the exponent
    // bits directly with branchless 8-wide SSE2, so fast-math settings can't optimize it away.
    inline bool containsNonFinite (const float* data, int numSamples) noexcept
    {
        if (data == nullptr || numSamples <= 0)
            return false;

        int i = 0;
       #if OMX_SAFETY_SSE2
        const __m128i expMask = _mm_set1_epi32 (0x7f800000);
        __m128i anyBad = _mm_setzero_si128();
        for (; i + 8 <= numSamples; i += 8)
        {
            const __m128i v0 = _mm_castps_si128 (_mm_loadu_ps (data + i));
            const __m128i v1 = _mm_castps_si128 (_mm_loadu_ps (data + i + 4));
            anyBad = _mm_or_si128 (anyBad, _mm_cmpeq_epi32 (_mm_and_si128 (v0, expMask), expMask));
            anyBad = _mm_or_si128 (anyBad, _mm_cmpeq_epi32 (_mm_and_si128 (v1, expMask), expMask));
        }
        for (; i + 4 <= numSamples; i += 4)
        {
            const __m128i v0 = _mm_castps_si128 (_mm_loadu_ps (data + i));
            anyBad = _mm_or_si128 (anyBad, _mm_cmpeq_epi32 (_mm_and_si128 (v0, expMask), expMask));
        }
        if (_mm_movemask_epi8 (anyBad) != 0)
            return true;
       #endif
        for (; i < numSamples; ++i)
        {
            std::uint32_t bits;
            std::memcpy (&bits, data + i, sizeof (bits));
            if ((bits & 0x7f800000u) == 0x7f800000u)
                return true;
        }
        return false;
    }

    // One-pole DC blocker (high-pass at ~5 Hz): removes offset from cheap mics/interfaces
    // without touching anything audible.
    class DcBlocker
    {
    public:
        void prepare (double sampleRate) noexcept
        {
            r = (float) std::exp (-2.0 * 3.14159265358979323846 * 5.0 / sampleRate);
            reset();
        }

        void reset() noexcept { x1[0] = x1[1] = y1[0] = y1[1] = 0.0f; }

        void process (float* data, int numSamples, int channel) noexcept
        {
            float px = x1[channel], py = y1[channel];
            const float coeff = r;
            for (int i = 0; i < numSamples; ++i)
            {
                const float x = data[i];
                const float y = x - px + coeff * py;
                px = x;
                py = y;
                data[i] = y;
            }
            x1[channel] = px;
            y1[channel] = std::abs (py) < 1.0e-15f ? 0.0f : py;   // flush tiny tails (no denormals)
        }

        void processStereo (float* left, float* right, int numSamples) noexcept
        {
           #if OMX_SAFETY_SSE2
            __m128 px = _mm_setr_ps (x1[0], x1[1], 0.0f, 0.0f);
            __m128 py = _mm_setr_ps (y1[0], y1[1], 0.0f, 0.0f);
            const __m128 rc = _mm_set1_ps (r);
            for (int i = 0; i < numSamples; ++i)
            {
                const __m128 x = _mm_setr_ps (left[i], right[i], 0.0f, 0.0f);
                const __m128 y = _mm_add_ps (_mm_sub_ps (x, px), _mm_mul_ps (rc, py));
                px = x;
                py = y;
                left[i]  = _mm_cvtss_f32 (y);
                right[i] = _mm_cvtss_f32 (_mm_shuffle_ps (y, y, _MM_SHUFFLE (1, 1, 1, 1)));
            }
            alignas (16) float outX[4], outY[4];
            _mm_store_ps (outX, px);
            _mm_store_ps (outY, py);
            x1[0] = outX[0]; x1[1] = outX[1];
            y1[0] = std::abs (outY[0]) < 1.0e-15f ? 0.0f : outY[0];
            y1[1] = std::abs (outY[1]) < 1.0e-15f ? 0.0f : outY[1];
           #else
            process (left, numSamples, 0);
            process (right, numSamples, 1);
           #endif
        }

    private:
        float r = 0.9993f;
        float x1[2] {}, y1[2] {};
    };

    // Stereo-linked safety limiter for buses. Instant attack (the gain is applied to the same
    // sample that triggered it, so the output can never exceed the ceiling), smooth release.
    class SafetyLimiter
    {
    public:
        static constexpr float defaultCeiling = 0.9661f;   // -0.3 dBFS

        void prepare (double sampleRate, float releaseSeconds = 0.15f) noexcept
        {
            release = (float) std::exp (-1.0 / (releaseSeconds * sampleRate));
            gain = 1.0f;
        }

        // Returns the smallest gain used in this block (1 = no limiting).
        float process (float* left, float* right, int numSamples) noexcept
        {
            if (numSamples <= 0)
                return 1.0f;

           #if OMX_SAFETY_SSE2
            // Fast read-only SIMD scan when release envelope is at unity (99.9% of normal blocks):
            // if all samples are finite and <= ceiling, skip writing L/R completely.
            if (gain >= 0.999999f)
            {
                const __m128 signClear = _mm_castsi128_ps (_mm_set1_epi32 (0x7fffffff));
                const __m128i expMask  = _mm_set1_epi32 (0x7f800000);
                __m128 maxVec = _mm_setzero_ps();
                __m128i anyBad = _mm_setzero_si128();
                int i = 0;
                for (; i + 4 <= numSamples; i += 4)
                {
                    const __m128 vl = _mm_loadu_ps (left + i);
                    const __m128 vr = _mm_loadu_ps (right + i);
                    anyBad = _mm_or_si128 (anyBad, _mm_cmpeq_epi32 (_mm_and_si128 (_mm_castps_si128 (vl), expMask), expMask));
                    anyBad = _mm_or_si128 (anyBad, _mm_cmpeq_epi32 (_mm_and_si128 (_mm_castps_si128 (vr), expMask), expMask));
                    maxVec = _mm_max_ps (maxVec, _mm_max_ps (_mm_and_ps (vl, signClear), _mm_and_ps (vr, signClear)));
                }
                if (_mm_movemask_epi8 (anyBad) == 0)
                {
                    __m128 shuf = _mm_shuffle_ps (maxVec, maxVec, _MM_SHUFFLE (2, 3, 0, 1));
                    maxVec = _mm_max_ps (maxVec, shuf);
                    shuf   = _mm_shuffle_ps (maxVec, maxVec, _MM_SHUFFLE (1, 0, 3, 2));
                    float maxPeak = _mm_cvtss_f32 (_mm_max_ps (maxVec, shuf));
                    bool tailBad = false;
                    for (; i < numSamples; ++i)
                    {
                        std::uint32_t bl, br;
                        std::memcpy (&bl, left + i, 4);
                        std::memcpy (&br, right + i, 4);
                        if ((bl & 0x7f800000u) == 0x7f800000u || (br & 0x7f800000u) == 0x7f800000u)
                        {
                            tailBad = true;
                            break;
                        }
                        maxPeak = std::max ({ maxPeak, std::abs (left[i]), std::abs (right[i]) });
                    }
                    if (! tailBad && maxPeak <= ceiling)
                    {
                        gain = 1.0f;
                        return 1.0f;
                    }
                }
            }
           #endif

            float minGain = 1.0f;
            float g = gain;
            const float rel = release;
            const float ceilVal = ceiling;
            for (int i = 0; i < numSamples; ++i)
            {
                std::uint32_t bl, br;
                std::memcpy (&bl, left + i, 4);
                std::memcpy (&br, right + i, 4);
                const float l = ((bl & 0x7f800000u) != 0x7f800000u) ? left[i]  : 0.0f;
                const float r = ((br & 0x7f800000u) != 0x7f800000u) ? right[i] : 0.0f;
                const float peak = std::max (std::abs (l), std::abs (r));
                const float target = peak > ceilVal ? ceilVal / peak : 1.0f;

                g = target < g ? target : target + (g - target) * rel;

                left[i]  = std::clamp (l * g, -ceilVal, ceilVal);
                right[i] = std::clamp (r * g, -ceilVal, ceilVal);
                minGain = std::min (minGain, g);
            }
            gain = g;
            return minGain;
        }

        float ceiling = defaultCeiling;

    private:
        float release = 0.9998f;
        float gain = 1.0f;
    };
}
