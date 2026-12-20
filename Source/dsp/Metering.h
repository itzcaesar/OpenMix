#pragma once

// RMS metering and loudness normalisation. Plain C++, no JUCE: covered by CoreTests.
//
// RMS: a 300 ms one-pole smoothing of the block mean-square, so the meter
// reads the sustained level, not the loudest sample. Peak meters show
// transients; RMS shows how loud something actually sounds, which is what
// a streamer checks when a mic and music need to sit together.
//
// Loudness normalisation: a slow gain that pulls a bus towards a target loudness
// (streaming platforms normalise to about -14 LUFS). The bus is measured the way
// BS.1770 does it: K-weighted (a high shelf and a high-pass), both channels summed,
// over a ~3 s window, so the target matches the LUFS readout and the analyser. It
// measures its own input (before the bus fader), so the fader still trims the result.
// The gain is clamped to +/-12 dB and moves with a ~0.5 s time constant, so it never
// pumps on a drum hit; below -60 LUFS it holds its last gain instead of turning the
// noise floor up. Switched off, it glides back to unity rather than jumping.

#include <algorithm>
#include <cmath>
#include "dsp/Loudness.h"   // KWeighting

namespace omx
{
    inline double blockMeanSquare (const float* x, int numSamples) noexcept
    {
        if (x == nullptr || numSamples <= 0)
            return 0.0;

        int i = 0;
        double sum = 0.0;
       #if OMX_LOUDNESS_SSE2
        __m128d acc0 = _mm_setzero_pd();
        __m128d acc1 = _mm_setzero_pd();
        for (; i + 4 <= numSamples; i += 4)
        {
            const __m128 vf = _mm_loadu_ps (x + i);
            const __m128d d0 = _mm_cvtps_pd (vf);
            const __m128d d1 = _mm_cvtps_pd (_mm_movehl_ps (vf, vf));
            acc0 = _mm_add_pd (acc0, _mm_mul_pd (d0, d0));
            acc1 = _mm_add_pd (acc1, _mm_mul_pd (d1, d1));
        }
        alignas (16) double tmp[2];
        _mm_store_pd (tmp, _mm_add_pd (acc0, acc1));
        sum = tmp[0] + tmp[1];
       #endif
        for (; i < numSamples; ++i)
            sum += (double) x[i] * (double) x[i];
        return sum / (double) numSamples;
    }

    inline float blockRms (const float* x, int numSamples) noexcept
    {
        return (float) std::sqrt (blockMeanSquare (x, numSamples));
    }

    // Smoothed RMS level for one channel. Audio thread only.
    class RmsMeter
    {
    public:
        void prepare (double sampleRate) noexcept
        {
            fs = sampleRate > 0.0 ? sampleRate : 48000.0;
            levelSq = 0.0;
            lastN = -1;
        }

        // Pass nullptr for known silence to decay the meter without reading the block.
        float push (const float* x, int numSamples) noexcept
        {
            if (numSamples <= 0)
                return level();
            if (numSamples != lastN)
            {
                lastN = numSamples;
                const double blockMs = 1000.0 * numSamples / fs;
                cachedAlpha = 1.0 - std::exp (-blockMs / 300.0);   // ~300 ms time constant
            }
            const double ms = blockMeanSquare (x, numSamples);
            levelSq = levelSq + cachedAlpha * (ms - levelSq);
            return (float) std::sqrt (std::max (0.0, levelSq));
        }

        float level() const noexcept { return (float) std::sqrt (std::max (0.0, levelSq)); }
        void reset() noexcept { levelSq = 0.0; }

    private:
        double fs = 48000.0;
        double levelSq = 0.0;
        double cachedAlpha = 0.01;
        int lastN = -1;
    };

    // Slow gain that pulls a stereo signal towards a target loudness. Audio thread only.
    class LoudnessNormaliser
    {
    public:
        void prepare (double sampleRate) noexcept
        {
            fs = sampleRate > 0.0 ? sampleRate : 48000.0;
            kWeighting.prepare (fs);   // the same BS.1770 filters as the LUFS meter
            reset();
        }

        void reset() noexcept
        {
            gain = 1.0f;
            targetGain = 1.0f;
            meanSquare = 0.0;
            kWeighting.reset();
        }

        // Measures this block (left/right, before the gain is applied) and returns the gain
        // for the end of the block; the caller ramps from currentGain() (read before this
        // call) to it. active = false glides the gain back to unity but keeps measuring, so
        // switching it back on starts from a warm reading.
        // targetLufs: e.g. -14 for streaming, -23 for broadcast (EBU R128).
        float process (const float* left, const float* right, int numSamples, float targetLufs, bool active) noexcept
        {
            if (numSamples <= 0)
                return gain;

            if (! active && std::abs (gain - 1.0f) < 1.0e-5f)
            {
                if (wasActive)
                {
                    wasActive = false;
                    gain = 1.0f;
                }
                return 1.0f;
            }
            if (active && ! wasActive)
            {
                kWeighting.reset();
                meanSquare = 0.0;
            }
            wasActive = active;

            const double sum = kWeighting.processBlockSumSq (left, right, numSamples);

            // Only blocks with real signal (above -60 LUFS) count, like BS.1770's absolute
            // gate: pauses and silence neither lower the reading nor push the gain up.
            const double blockSeconds = numSamples / fs;
            const double blockMeanSquare = sum / numSamples;
            if (toLufs (blockMeanSquare) > -60.0)
                meanSquare += (1.0 - std::exp (-blockSeconds / 3.0)) * (blockMeanSquare - meanSquare);   // ~short-term window

            if (! active)
                targetGain = 1.0f;
            else if (const double lufs = measuredLufs(); lufs > -60.0)
                targetGain = (float) std::pow (10.0, std::clamp (targetLufs - lufs, -12.0, 12.0) / 20.0);
            // else: no signal measured yet, hold the last target

            gain = (float) (gain + (1.0 - std::exp (-blockSeconds / 0.5)) * (targetGain - gain));
            return gain;
        }

        float currentGain() const noexcept { return gain; }
        double measuredLufs() const noexcept { return toLufs (meanSquare); }

    private:
        static double toLufs (double ms) noexcept { return ms > 0.0 ? -0.691 + 10.0 * std::log10 (ms) : -100.0; }

        double fs = 48000.0;
        KWeighting kWeighting;
        double meanSquare = 0.0;
        float gain = 1.0f, targetGain = 1.0f;
        bool wasActive = false;
    };
}
