#pragma once

// Gain-sharing automixer (the Dugan method) for several open mics. Each mic in the group gets
// a power gain of its level / the group's total level, so the power gains always add up to 1: the
// mic someone talks into stays near 0 dB, the others drop, and the room noise of the group
// stays the same however many mics are open. Plain C++, no JUCE: covered by CoreTests.

#include <algorithm>
#include <array>
#include <cmath>

namespace omx
{
    template <int N>
    class Automixer
    {
    public:
        void reset() noexcept { power.fill (0.0); }

        // meanSquare[i]: this block's mean-square level of mic i, before the automix gain.
        // in[i]: mic i takes part. gains[i] (amplitude) is set for every mic: 1 for those not in the group.
        void process (const float* meanSquare, const bool* in, double blockSeconds, float* gains) noexcept
        {
            const double a = 1.0 - std::exp (-blockSeconds / 0.05);   // ~50 ms level smoothing
            double total = 0.0;
            int members = 0;
            for (int i = 0; i < N; ++i)
            {
                power[(size_t) i] += a * ((in[i] ? (double) meanSquare[i] : 0.0) - power[(size_t) i]);
                if (in[i])
                {
                    total += power[(size_t) i];
                    ++members;
                }
            }
            for (int i = 0; i < N; ++i)
            {
                if (! in[i] || members < 2)
                    gains[i] = 1.0f;
                else if (total < 1.0e-12)   // digital silence: share evenly
                    gains[i] = (float) std::sqrt (1.0 / members);
                else
                    gains[i] = (float) std::sqrt (std::max (1.0e-6, power[(size_t) i] / total));   // floor at -60 dB
            }
        }

    private:
        std::array<double, N> power {};
    };
}
