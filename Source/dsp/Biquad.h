#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#if defined (_M_X64) || defined (__x86_64__) || defined (__SSE2__)
 #include <emmintrin.h>
 #define OMX_BIQUAD_SSE2 1
#else
 #define OMX_BIQUAD_SSE2 0
#endif

// Allocation-free stereo biquad (RBJ cookbook), safe to retune on the audio thread.
// Supports both single-channel scalar filtering and dual-channel SSE2 stereo filtering
// sharing the exact same (z1[0..1], z2[0..1]) delay registers.
struct Biquad
{
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1[2] {}, z2[2] {};

    void reset() noexcept { z1[0] = z1[1] = z2[0] = z2[1] = 0.0f; }

    float process (float x, int ch) noexcept
    {
        const float y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return y;
    }

    void processStereo (float& l, float& r) noexcept
    {
#if OMX_BIQUAD_SSE2
        const __m128 vx  = _mm_set_ps (0.0f, 0.0f, r, l);
        const __m128 vb0 = _mm_set1_ps (b0);
        const __m128 vb1 = _mm_set1_ps (b1);
        const __m128 vb2 = _mm_set1_ps (b2);
        const __m128 va1 = _mm_set1_ps (a1);
        const __m128 va2 = _mm_set1_ps (a2);
        __m128 vz1 = _mm_loadl_pi (_mm_setzero_ps(), reinterpret_cast<const __m64*> (z1));
        __m128 vz2 = _mm_loadl_pi (_mm_setzero_ps(), reinterpret_cast<const __m64*> (z2));

        const __m128 vy = _mm_add_ps (_mm_mul_ps (vb0, vx), vz1);
        vz1 = _mm_add_ps (_mm_sub_ps (_mm_mul_ps (vb1, vx), _mm_mul_ps (va1, vy)), vz2);
        vz2 = _mm_sub_ps (_mm_mul_ps (vb2, vx), _mm_mul_ps (va2, vy));

        _mm_storel_pi (reinterpret_cast<__m64*> (z1), vz1);
        _mm_storel_pi (reinterpret_cast<__m64*> (z2), vz2);
        alignas (8) float out[2];
        _mm_storel_pi (reinterpret_cast<__m64*> (out), vy);
        l = out[0];
        r = out[1];
#else
        l = process (l, 0);
        r = process (r, 1);
#endif
    }

    void processBlockStereo (float* l, float* r, int n) noexcept
    {
        if (n <= 0)
            return;
#if OMX_BIQUAD_SSE2
        const __m128 vb0 = _mm_set1_ps (b0);
        const __m128 vb1 = _mm_set1_ps (b1);
        const __m128 vb2 = _mm_set1_ps (b2);
        const __m128 va1 = _mm_set1_ps (a1);
        const __m128 va2 = _mm_set1_ps (a2);
        __m128 vz1 = _mm_loadl_pi (_mm_setzero_ps(), reinterpret_cast<const __m64*> (z1));
        __m128 vz2 = _mm_loadl_pi (_mm_setzero_ps(), reinterpret_cast<const __m64*> (z2));
        alignas (8) float out[2];

        for (int i = 0; i < n; ++i)
        {
            const __m128 vx = _mm_set_ps (0.0f, 0.0f, r[i], l[i]);
            const __m128 vy = _mm_add_ps (_mm_mul_ps (vb0, vx), vz1);
            vz1 = _mm_add_ps (_mm_sub_ps (_mm_mul_ps (vb1, vx), _mm_mul_ps (va1, vy)), vz2);
            vz2 = _mm_sub_ps (_mm_mul_ps (vb2, vx), _mm_mul_ps (va2, vy));
            _mm_storel_pi (reinterpret_cast<__m64*> (out), vy);
            l[i] = out[0];
            r[i] = out[1];
        }

        _mm_storel_pi (reinterpret_cast<__m64*> (z1), vz1);
        _mm_storel_pi (reinterpret_cast<__m64*> (z2), vz2);
#else
        for (int i = 0; i < n; ++i)
        {
            l[i] = process (l[i], 0);
            r[i] = process (r[i], 1);
        }
#endif
    }

    void setPeak (double fs, double freq, double q, double gainDb) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.025, q));
        set (1.0 + alpha * A, -2.0 * cw, 1.0 - alpha * A,
             1.0 + alpha / A, -2.0 * cw, 1.0 - alpha / A);
    }

    // Symmetric constant-Q peaking EQ (bilinear transform with A = 10^(dB/20) scaling
    // the numerator bandpass term on boost and the denominator term on cut).
    void setSymmetricPeak (double fs, double freq, double q, double gainDb) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double A = std::pow (10.0, gainDb / 20.0);
        const double k = std::tan (std::numbers::pi * f / rate);
        const double k2 = k * k;
        const double kq = k / std::max (0.025, q);

        const double nb0 = 1.0 + (A < 1.0 ? kq : kq * A) + k2;
        const double nb2 = 1.0 - (A < 1.0 ? kq : kq * A) + k2;
        const double na0 = 1.0 + (A < 1.0 ? kq / A : kq) + k2;
        const double na2 = 1.0 - (A < 1.0 ? kq / A : kq) + k2;
        const double b1a1 = 2.0 * (k2 - 1.0);
        set (nb0, b1a1, nb2, na0, b1a1, na2);
    }

    void setLowShelf (double fs, double freq, double gainDb, double q = 0.707) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.1, q));
        const double k = 2.0 * std::sqrt (A) * alpha;
        set (A * ((A + 1) - (A - 1) * cw + k),
             2 * A * ((A - 1) - (A + 1) * cw),
             A * ((A + 1) - (A - 1) * cw - k),
             (A + 1) + (A - 1) * cw + k,
             -2 * ((A - 1) + (A + 1) * cw),
             (A + 1) + (A - 1) * cw - k);
    }

    void setHighShelf (double fs, double freq, double gainDb, double q = 0.707) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.1, q));
        const double k = 2.0 * std::sqrt (A) * alpha;
        set (A * ((A + 1) + (A - 1) * cw + k),
             -2 * A * ((A - 1) + (A + 1) * cw),
             A * ((A + 1) + (A - 1) * cw - k),
             (A + 1) - (A - 1) * cw + k,
             2 * ((A - 1) - (A + 1) * cw),
             (A + 1) - (A - 1) * cw - k);
    }

    // Band-pass with 0 dB peak gain (RBJ "constant 0 dB peak gain"), used as a detector.
    void setBandPass (double fs, double freq, double q) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.1, q));
        set (alpha, 0.0, -alpha, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
    }

    // RBJ high-pass / low-pass (Q = 0.707 is Butterworth, -3 dB at the cutoff).
    // The cutoff is clamped inside (0, Nyquist) so retuning can never go unstable.
    void setHighPass (double fs, double freq, double q = 0.707) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.1, q));
        set ((1.0 + cw) / 2.0, -(1.0 + cw), (1.0 + cw) / 2.0,
             1.0 + alpha, -2.0 * cw, 1.0 - alpha);
    }

    void setLowPass (double fs, double freq, double q = 0.707) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.1, q));
        set ((1.0 - cw) / 2.0, 1.0 - cw, (1.0 - cw) / 2.0,
             1.0 + alpha, -2.0 * cw, 1.0 - alpha);
    }

    // RBJ 2nd-order all-pass: flat magnitude with phase matching a Linkwitz-Riley 4th-order split at `freq`.
    void setAllPass (double fs, double freq, double q = 0.70710678) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.1, q));
        set (1.0 - alpha, -2.0 * cw, 1.0 + alpha,
             1.0 + alpha, -2.0 * cw, 1.0 - alpha);
    }

    // First-order 6 dB/oct filters and notch filter (bilinear transform / RBJ).
    void setFirstOrderHighPass (double fs, double freq) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double k = std::tan (std::numbers::pi * f / rate);
        const double inv = 1.0 / (1.0 + k);
        b0 = (float) inv;
        b1 = (float) (-inv);
        b2 = 0.0f;
        a1 = (float) ((k - 1.0) * inv);
        a2 = 0.0f;
    }

    void setFirstOrderLowPass (double fs, double freq) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double k = std::tan (std::numbers::pi * f / rate);
        const double inv = 1.0 / (1.0 + k);
        b0 = (float) (k * inv);
        b1 = (float) (k * inv);
        b2 = 0.0f;
        a1 = (float) ((k - 1.0) * inv);
        a2 = 0.0f;
    }

    void setFirstOrderLowShelf (double fs, double freq, double gainDb) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double g = std::pow (10.0, gainDb / 20.0);
        const double k = std::tan (std::numbers::pi * f / rate);
        const double sqrtG = std::sqrt (g);
        const double kNum = k / sqrtG;
        const double kDen = k * sqrtG;
        set (g * (1.0 + kNum), g * (kNum - 1.0), 0.0,
             1.0 + kDen,       kDen - 1.0,       0.0);
    }

    void setFirstOrderHighShelf (double fs, double freq, double gainDb) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double g = std::pow (10.0, gainDb / 20.0);
        const double k = std::tan (std::numbers::pi * f / rate);
        const double sqrtG = std::sqrt (g);
        const double kNum = k * sqrtG;
        const double kDen = k / sqrtG;
        set (g + kNum, -(g - kNum), 0.0,
             1.0 + kDen, -(1.0 - kDen), 0.0);
    }

    void setNotch (double fs, double freq, double q) noexcept
    {
        const double rate = fs > 0.0 ? fs : 48000.0;
        const double f = std::clamp (freq, 10.0, rate * 0.45);
        const double w = 2.0 * std::numbers::pi * f / rate;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * std::max (0.025, q));
        set (1.0, -2.0 * cw, 1.0,
             1.0 + alpha, -2.0 * cw, 1.0 - alpha);
    }

    // Single-channel block processing on channel slot `ch` (0 or 1), keeping Left/Right or Mid/Side isolated.
    void processBlockMono (float* x, int n, int ch = 0) noexcept
    {
        for (int i = 0; i < n; ++i)
            x[i] = process (x[i], ch);
    }

    // Channel-specific sample access for detector sidechains.
    float processMonoCh (float x, int ch) noexcept { return process (x, ch); }

private:
    void set (double nb0, double nb1, double nb2, double na0, double na1, double na2) noexcept
    {
        b0 = (float) (nb0 / na0); b1 = (float) (nb1 / na0); b2 = (float) (nb2 / na0);
        a1 = (float) (na1 / na0); a2 = (float) (na2 / na0);
    }
};
