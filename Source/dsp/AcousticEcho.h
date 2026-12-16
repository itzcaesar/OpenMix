#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace omx
{
    // A mono microphone and the actual loudspeaker mix. Each callback processes
    // the microphone first, then appends the matching block of speaker audio.
    class AcousticEcho
    {
    public:
        void prepare (double rate, int maxBlock)
        {
            sampleRate = std::clamp (rate, 8000.0, 384000.0);
            stride = std::max (2, (int) std::lround (sampleRate / 4000.0));
            minLag = std::max (1, maxBlock);
            int size = 1;
            while (size < minLag + lags * stride + taps + 1) size *= 2;
            mask = size - 1;
            speaker.assign ((size_t) size * 2, 0.0f);
            envelope = (float) (1.0 - std::exp (-1.0 / (0.008 * sampleRate)));
            reset();
        }

        void reset() noexcept
        {
            // Do not clear the full delay line on a routing change. No old sample
            // is used before it has been replaced by this reference.
            writePos = available = phase = points = 0;
            lag = -1;
            micSum = refSum = prevMic = prevRef = micEnergy = 0;
            stale = 0;
            decimated.fill (0);
            cross.fill (0);
            energy.fill (0);
            resetFilter();
        }

        int delayMs() const noexcept
        {
            return lag < 0 ? -1 : (int) std::lround (1000.0 * lag / sampleRate);
        }

        void pushSpeaker (const float* left, const float* right, int n) noexcept
        {
            if (speaker.empty()) return;
            for (int i = 0; i < n; ++i)
            {
                const float x = 0.5f * (left[i] + right[i]);
                speaker[(size_t) writePos] = speaker[(size_t) (writePos + mask + 1)]
                    = std::isfinite (x) ? std::clamp (x, -2.0f, 2.0f) : 0.0f;
                writePos = (writePos + 1) & mask;
            }
            available = std::min (mask + 1, available + n);
        }

        void process (float* mic, int n, float strength) noexcept
        {
            if (speaker.empty() || n > minLag) return;
            strength = std::clamp (strength, 0.0f, 1.0f);
            for (int i = 0; i < n; ++i)
            {
                const float voice = std::isfinite (mic[i]) ? std::clamp (mic[i], -8.0f, 8.0f) : 0;
                const int clock = writePos + i;
                observe (voice, available + i >= minLag ? speaker[(size_t) ((clock - minLag) & mask)] : 0.0f);
                if (lag < 0 || available + i < lag + taps) continue;

                // Mirrored storage makes the adaptive FIR contiguous even at wrap.
                const int start = ((clock - lag + lead - taps + 1) & mask);
                const auto* ref = speaker.data() + start;
                float predicted = 0, power = 0;
                for (int k = 0; k < taps; ++k)
                {
                    predicted += weights[(size_t) k] * ref[k];
                    power += ref[k] * ref[k];
                }
                const float error = voice - predicted;
                predictedPower += envelope * (predicted * predicted - predictedPower);
                residualPower += envelope * (error * error - residualPower);
                micPower += envelope * (voice * voice - micPower);
                if (predictedPower > 1.0e-7f && residualPower < predictedPower * 0.25f)
                    trained = true;
                // Freeze adaptation on double-talk. Near-end speech is never gated.
                const bool doubleTalk = trained && residualPower > 0.5f * predictedPower;
                if (! doubleTalk && power > 1.0e-6f && micPower > 1.0e-10f)
                {
                    const float gain = (trained ? 0.12f : 0.48f) * error / (power + 0.001f);
                    for (int k = 0; k < taps; ++k)
                        weights[(size_t) k] += gain * ref[k];
                }
                // Do not inject an old echo estimate into a quiet or disconnected mic.
                const bool safe = predictedPower < 1.6f * micPower && residualPower < 1.2f * micPower;
                blend += envelope * ((safe ? strength : 0.0f) - blend);
                if (safe && strength > 0.0f && voice != 0.0f && power > 1.0e-8f)
                    mic[i] = voice - blend * std::clamp (predicted, -4.0f, 4.0f);
            }
        }

    private:
        // Downsample to about 4 kHz for a bounded search over 250 ms of
        // playback delay. Follow it with a full-rate filter for early reflections.
        static constexpr int lags = 1024, taps = 384;
        int stride = 12, minLag = 1, mask = 0, phase = 0, points = 0, writePos = 0, available = 0;
        int lag = -1, lead = 0, stale = 0;
        double sampleRate = 48000.0;
        std::vector<float> speaker;
        std::array<float, lags> decimated {}, cross {}, energy {};
        std::array<float, taps> weights {};
        float micSum = 0, refSum = 0, prevMic = 0, prevRef = 0, micEnergy = 0;
        float envelope = 0, predictedPower = 0, residualPower = 0, micPower = 0, blend = 0;
        bool trained = false;

        void resetFilter() noexcept
        {
            weights.fill (0);
            predictedPower = residualPower = micPower = blend = 0;
            trained = false;
        }

        void observe (float voice, float ref) noexcept
        {
            micSum += voice;
            refSum += ref;
            if (++phase < stride) return;
            phase = 0;
            // First differences reduce the broad correlation peaks of voiced audio.
            const float x = micSum - prevMic;
            const float y = refSum - prevRef;
            prevMic = micSum;
            prevRef = refSum;
            micSum = refSum = 0;
            micEnergy += x * x;
            for (int k = lags - 1; k > 0; --k)
                decimated[(size_t) k] = decimated[(size_t) k - 1];
            decimated[0] = y;
            for (size_t k = 0; k < decimated.size(); ++k)
            {
                cross[k] += x * decimated[k];
                energy[k] += decimated[k] * decimated[k];
            }
            if (++points < 384) return;
            points = 0;

            float score = 0;
            int best = -1;
            for (size_t k = 0; k < cross.size(); ++k)
            {
                if (energy[k] < 0.0001f || micEnergy < 0.0001f) continue;
                const float v = (cross[k] * cross[k]) / (micEnergy * energy[k]);
                if (v > score) { score = v; best = (int) k; }
            }
            if (score > 0.13f)
            {
                const int next = minLag + best * stride;
                if (lag < 0 || std::abs (next - lag) > std::max (stride * 2, 48))
                {
                    lag = next;
                    lead = std::min (lag - minLag, 80);
                    resetFilter();
                }
                stale = 0;
            }
            else if (lag >= 0 && ++stale >= 6)
            {
                lag = -1;
                resetFilter();
            }
            cross.fill (0);
            energy.fill (0);
            micEnergy = 0;
        }
    };
}
