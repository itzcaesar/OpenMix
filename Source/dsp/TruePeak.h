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

    // Stereo-linked true-peak limiter with a short lookahead (TruePeakDetector::delay + 1
    // samples, about 0.15 ms at 48 kHz). Each output sample's gain covers the true peaks on
    // both sides of it, so the rebuilt waveform stays at or under the ceiling.
    class TruePeakLimiter
    {
    public:
        static constexpr int latency = TruePeakDetector::delay + 1;

        void prepare (double sampleRate, float releaseSeconds = 0.15f) noexcept
        {
            sr = (sampleRate > 0.0 && std::isfinite (sampleRate)) ? sampleRate : 48000.0;
            currentReleaseSec = std::clamp (releaseSeconds, 0.005f, 2.0f);
            release = (float) std::exp (-1.0 / (currentReleaseSec * sr));
            reset();
        }

        void setReleaseSeconds (float releaseSeconds) noexcept
        {
            const float clamped = std::clamp (releaseSeconds, 0.005f, 2.0f);
            if (std::abs (clamped - currentReleaseSec) > 1.0e-4f && sr > 0.0)
            {
                currentReleaseSec = clamped;
                release = (float) std::exp (-1.0 / (currentReleaseSec * sr));
            }
        }

        void reset() noexcept
        {
            dl.reset(); dr.reset();
            for (auto& b : delayed) b.fill (0.0f);
            targets.fill (1.0f);
            pos = 0;
            gain = 1.0f;
        }

        // In place. Returns the smallest gain used in this block (1 = no limiting).
        float process (float* left, float* right, int numSamples, float ceiling) noexcept
        {
            float minGain = 1.0f;
            for (int i = 0; i < numSamples; ++i)
            {
                const float l = std::isfinite (left[i]) ? left[i] : 0.0f;
                const float r = std::isfinite (right[i]) ? right[i] : 0.0f;
                const float peak = std::max (dl.push (l), dr.push (r));

                // Targets of the last 3 interpolation windows: the one after the output
                // sample, the one before it, and one more for the gain step itself.
                targets[(size_t) (pos % 3)] = peak > ceiling ? ceiling / peak : 1.0f;
                const float target = std::min ({ targets[0], targets[1], targets[2] });
                gain = target < gain ? target : target + (gain - target) * release;

                const int slot = pos % latency;
                const float outL = delayed[0][(size_t) slot], outR = delayed[1][(size_t) slot];
                delayed[0][(size_t) slot] = l;
                delayed[1][(size_t) slot] = r;
                left[i]  = std::clamp (outL * gain, -ceiling, ceiling);
                right[i] = std::clamp (outR * gain, -ceiling, ceiling);
                minGain = std::min (minGain, gain);
                pos = (pos + 1) % (3 * latency);   // a multiple of both 3 and latency
            }
            return minGain;
        }

    private:
        TruePeakDetector dl, dr;
        std::array<std::array<float, latency>, 2> delayed {};
        std::array<float, 3> targets { 1.0f, 1.0f, 1.0f };
        int pos = 0;
        double sr = 48000.0;
        float currentReleaseSec = 0.15f;
        float release = 0.9998f, gain = 1.0f;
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
