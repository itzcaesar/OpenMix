#pragma once

// True peak (BS.1770-4 Annex 2): the peak of the signal between samples, estimated by 4x
// oversampling. A DAC or a lossy encoder rebuilds that waveform, so a file whose samples stay
// under 0 dBFS can still clip after it; streaming platforms ask for -1 dBTP.
// Plain C++, no JUCE: covered by CoreTests.

#include <algorithm>
#include <array>
#include <cmath>

namespace omx
{
    // 4x polyphase interpolator for one channel. push() takes one sample and returns the largest
    // absolute value of the 4 interpolated points it produces. Those points sit `delay` samples
    // back, between x[n - delay] and x[n - delay + 1] (phase 0 is x[n - delay] itself).
    class TruePeakDetector
    {
    public:
        static constexpr int taps = 49, phases = 4, delay = (taps - 1) / (2 * phases);   // 6 samples

        TruePeakDetector()
        {
            // Windowed sinc, cutoff at the original Nyquist (Blackman window).
            constexpr double pi = 3.14159265358979323846;
            for (int k = 0; k < taps; ++k)
            {
                const double t = (k - (taps - 1) / 2.0) / phases;
                const double sinc = t == 0.0 ? 1.0 : std::sin (pi * t) / (pi * t);
                const double w = 0.42 - 0.5 * std::cos (2.0 * pi * k / (taps - 1)) + 0.08 * std::cos (4.0 * pi * k / (taps - 1));
                coeffs[(size_t) k] = (float) (sinc * w);
            }
        }

        void reset() noexcept { hist.fill (0.0f); pos = 0; }

        float push (float x) noexcept
        {
            pos = (pos + 1) & histMask;
            hist[(size_t) pos] = x;
            float peak = 0.0f;
            for (int p = 0; p < phases; ++p)
            {
                float y = 0.0f;
                for (int j = 0, k = p; k < taps; ++j, k += phases)
                    y += coeffs[(size_t) k] * hist[(size_t) ((pos - j) & histMask)];
                peak = std::max (peak, std::abs (y));
            }
            return peak;
        }

    private:
        static constexpr int histSize = 16, histMask = histSize - 1;
        std::array<float, taps> coeffs {};
        std::array<float, histSize> hist {};
        int pos = 0;
    };

    // Highest true peak of a stereo signal since the last reset.
    class TruePeakMeter
    {
    public:
        void reset() noexcept { l.reset(); r.reset(); maxPeak = 0.0f; }

        void push (const float* left, const float* right, int numSamples) noexcept
        {
            for (int i = 0; i < numSamples; ++i)
                maxPeak = std::max ({ maxPeak, l.push (left[i]), r.push (right[i]) });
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
            float minGain = 1.0f;
            float maxOut = 0.0f;

            for (int i = 0; i < numSamples; ++i)
            {
                const float l = std::isfinite (left[i]) ? left[i] : 0.0f;
                const float r = std::isfinite (right[i]) ? right[i] : 0.0f;
                const float peak = std::max (dl.push (l), dr.push (r));

                targets[(size_t) (pos % 3)] = peak > ceiling ? ceiling / peak : 1.0f;
                const float target = std::min ({ targets[0], targets[1], targets[2] });

                // Style-adaptive dual/fast release envelope while never exceeding ceiling.
                if (st == Style::Modern || st == Style::Dynamic)
                {
                    const float gSlow = target < slowGain ? target : target + (slowGain - target) * slowRelease;
                    slowGain = gSlow;
                    const float effRel = (st == Style::Modern) ? release : fastRelease;
                    const float gFast = target < gain ? target : target + (gain - target) * effRel;
                    gain = std::min (gFast, std::max (gSlow, target));
                }
                else
                {
                    gain = target < gain ? target : target + (gain - target) * release;
                }

                const int slot = pos % latency;
                const float outL = delayed[0][(size_t) slot], outR = delayed[1][(size_t) slot];
                delayed[0][(size_t) slot] = l;
                delayed[1][(size_t) slot] = r;
                const float fl = std::clamp (outL * gain, -ceiling, ceiling);
                const float fr = std::clamp (outR * gain, -ceiling, ceiling);
                left[i]  = fl;
                right[i] = fr;
                maxOut = std::max ({ maxOut, std::abs (fl), std::abs (fr) });
                minGain = std::min (minGain, gain);
                pos = (pos + 1) % (3 * latency);
            }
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
