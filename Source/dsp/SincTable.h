#pragma once

// Windowed-sinc interpolation for resampling (16 taps, Blackman window, 128 phases with linear
// interpolation between phases). Used by the clock bridge and the noise remover.
// design() computes coefficients without allocating, so it may run on the audio thread.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
 #include <emmintrin.h>
 #define OMX_HAVE_SSE2 1
#else
 #define OMX_HAVE_SSE2 0
#endif

namespace omx
{
    class SincTable
    {
    public:
        static constexpr int taps = 16;      // samples idx-7 .. idx+8
        static constexpr int phases = 128;

        SincTable() { design (0.45); }

        // cutoff: in cycles per *source* sample (0.5 = source Nyquist). Use
        // 0.45 * min (1, targetRate / sourceRate) so downsampling doesn't alias.
        void design (double cutoff) noexcept
        {
            constexpr double half = taps / 2.0;
            for (int p = 0; p <= phases; ++p)
            {
                const double t = (double) p / phases;
                double sum = 0.0;
                for (int k = 0; k < taps; ++k)
                {
                    const double x = (k - (taps / 2 - 1)) - t;   // distance from the read position
                    const double arg = 2.0 * cutoff * x;
                    const double sinc = std::abs (arg) < 1.0e-9 ? 1.0 : std::sin (std::numbers::pi * arg) / (std::numbers::pi * arg);
                    const double w = std::abs (x) >= half ? 0.0
                                   : 0.42 + 0.5 * std::cos (std::numbers::pi * x / half) + 0.08 * std::cos (2.0 * std::numbers::pi * x / half);
                    coef[p][k] = (float) (2.0 * cutoff * sinc * w);
                    sum += coef[p][k];
                }
                for (int k = 0; k < taps; ++k)          // unity gain at DC for every phase
                    coef[p][k] = (float) (coef[p][k] / sum);
            }
        }

        // Value at position idx + t (0 <= t < 1) in a power-of-two ring buffer.
        float at (const float* ring, uint64_t mask, int64_t idx, float t) const noexcept
        {
            const float pf = t * (float) phases;
            const int p = std::min ((int) pf, phases - 1);
            const float frac = pf - (float) p;
            const float* c0 = coef[p];
            const float* c1 = coef[p + 1];
            const uint64_t start = (uint64_t) (idx - (taps / 2 - 1)) & mask;

           #if OMX_HAVE_SSE2
            if (start + (uint64_t) taps <= mask + 1)
            {
                const __m128 vfrac = _mm_set1_ps (frac);
                __m128 sum = _mm_setzero_ps();
                for (int k = 0; k < taps; k += 4)
                {
                    const __m128 s = _mm_loadu_ps (ring + start + k);
                    const __m128 a = _mm_loadu_ps (c0 + k);
                    const __m128 b = _mm_loadu_ps (c1 + k);
                    const __m128 c = _mm_add_ps (a, _mm_mul_ps (vfrac, _mm_sub_ps (b, a)));
                    sum = _mm_add_ps (sum, _mm_mul_ps (s, c));
                }
                const __m128 shuf = _mm_shuffle_ps (sum, sum, _MM_SHUFFLE (2, 3, 0, 1));
                const __m128 sums = _mm_add_ps (sum, shuf);
                const __m128 shuf2 = _mm_movehl_ps (sums, sums);
                return _mm_cvtss_f32 (_mm_add_ss (sums, shuf2));
            }
           #endif

            float acc = 0.0f;
            for (int k = 0; k < taps; ++k)
            {
                const float s = ring[(uint64_t) (idx - (taps / 2 - 1) + k) & mask];
                acc += s * (c0[k] + frac * (c1[k] - c0[k]));
            }
            return acc;
        }

    private:
        alignas (16) float coef[phases + 1][taps] {};
    };
}
