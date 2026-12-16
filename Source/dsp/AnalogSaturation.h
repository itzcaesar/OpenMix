#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace omx
{
    // Smooth changes in linear gain. Each channel has its own filter history.
    class AnalogSaturation
    {
    public:
        void prepare (double sampleRate) noexcept
        {
            const auto pole = [sampleRate] (double hz)
            {
                return (float) (1.0 - std::exp (-6.28318530718 * hz / std::max (8000.0, sampleRate)));
            };
            smoothing = pole (20);
            dc = pole (8);
            toneFilter = pole (1900);
            tapeFilter = pole (8500);
            reset();
        }
        void reset() noexcept { state = {}; initial = true; }

        void process (float* left, float* right, int n, int mode, float driveDb, float tonePct,
                      float mixPct, float trimDb) noexcept
        {
            const float drive = std::pow (10.0f, std::clamp (driveDb, 0.0f, 24.0f) / 20.0f);
            const float trim = std::pow (10.0f, std::clamp (trimDb, -24.0f, 12.0f) / 20.0f);
            const std::array<float, 6> targets { drive, std::clamp (tonePct, -100.0f, 100.0f) * 0.008f,
                std::clamp (mixPct, 0.0f, 100.0f) * 0.01f, trim, mode == 0 ? 1.0f : 0.0f, mode == 1 ? 1.0f : 0.0f };
            if (initial) { values = targets; initial = false; }
            for (int i = 0; i < n; ++i)
            {
                for (size_t k = 0; k < values.size(); ++k)
                    values[k] += smoothing * (targets[k] - values[k]);
                const float makeup = 1.0f / std::sqrt (values[0]);
                left[i] = sample (state[0], left[i], makeup);
                if (right != nullptr) right[i] = sample (state[1], right[i], makeup);
            }
        }

    private:
        struct Channel { float previous = 0, tape = 0, low = 0, bias = 0; };
        std::array<Channel, 2> state {};
        std::array<float, 6> values {};
        bool initial = true;
        float dc = 0, smoothing = 0, toneFilter = 0, tapeFilter = 0;

        float sample (Channel& c, float x, float makeup) noexcept
        {
            if (! std::isfinite (x)) { c = {}; return 0; }
            // Average x/sqrt(1+x*x) over the linear path between adjacent samples.
            // The rationalised antiderivative also works when both endpoints coincide.
            const float b = std::clamp (x * values[0], -32.0f, 32.0f);
            const float a = c.previous;
            c.previous = b;
            const auto soft = [] (float u, float v)
            {
                return (u + v) / (std::sqrt (1.0f + u*u) + std::sqrt (1.0f + v*v));
            };
            constexpr float bias = 0.35f;
            const float tube = soft (a + bias, b + bias) - bias / std::sqrt (1.0f + bias*bias);
            c.tape += tapeFilter * (soft (a, b) - c.tape);
            const auto consoleKnee = [] (float u)
            {
                const float v = std::clamp (u * 0.75f, -1.0f, 1.0f);
                return 1.3333333f * v * (1.0f - v*v / 3.0f);
            };
            const float console = 0.25f * (consoleKnee (a) + 2 * consoleKnee (0.5f * (a+b)) + consoleKnee (b));
            float wet = makeup * (console + values[4] * (tube - console) + values[5] * (c.tape - console));
            c.bias += dc * (wet - c.bias);
            wet -= c.bias;
            c.low += toneFilter * (wet - c.low);
            wet += values[1] * (wet - 1.5f * c.low);
            return values[3] * (x + values[2] * (wet - x));
        }
    };
}
