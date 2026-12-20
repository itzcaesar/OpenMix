#pragma once

// Stereo delay line for latency compensation. Allocates only in prepare(); process() is
// real-time safe. Plain C++ so it can be unit-tested without JUCE.

#include <algorithm>
#include <bit>
#include <cstring>
#include <vector>

class DelayLine
{
public:
    void prepare (int maxDelaySamples)
    {
        maxDelay = std::max (0, maxDelaySamples);
        size = (int) std::bit_ceil ((size_t) std::max (1, maxDelay + 1));
        mask = size - 1;
        for (auto& b : buf)
            b.assign ((size_t) size, 0.0f);
        pos = 0;
        lastDelay = -1;
    }

    void clear() noexcept
    {
        for (auto& b : buf)
            std::fill (b.begin(), b.end(), 0.0f);
        lastDelay = -1;
    }

    int getMaxDelay() const noexcept { return maxDelay; }
    bool isUndelayed() const noexcept { return lastDelay <= 0; }

    // Delays left/right in place by `delay` samples (clamped to the prepared maximum).
    // Crossfades across the block when `delay` changes so latency jumps never click.
    void process (float* left, float* right, int numSamples, int delay) noexcept
    {
        if (buf[0].empty() || numSamples <= 0)
            return;

        delay = std::clamp (delay, 0, maxDelay);
        if (lastDelay < 0)
            lastDelay = delay;

        float* data[2] { left, right };
        const bool crossfade = delay != lastDelay;

        // Zero-delay steady state: keep ring buffer warm via block memcpy without touching output.
        if (delay == 0 && ! crossfade)
        {
            int done = 0;
            while (done < numSamples)
            {
                const int chunk = std::min (numSamples - done, size - pos);
                std::memcpy (buf[0].data() + pos, left + done, (size_t) chunk * sizeof (float));
                std::memcpy (buf[1].data() + pos, right + done, (size_t) chunk * sizeof (float));
                pos = (pos + chunk) & mask;
                done += chunk;
            }
            return;
        }

        const float invN = crossfade ? 1.0f / (float) numSamples : 0.0f;
        int p = pos;
        if (! crossfade)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const int readNew = (p - delay) & mask;
                const float inL = left[i], inR = right[i];
                buf[0][(size_t) p] = inL;
                buf[1][(size_t) p] = inR;
                left[i]  = buf[0][(size_t) readNew];
                right[i] = buf[1][(size_t) readNew];
                p = (p + 1) & mask;
            }
        }
        else
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const int readNew = (p - delay) & mask;
                const int readOld = (p - lastDelay) & mask;
                const float mix = (float) i * invN;

                for (int ch = 0; ch < 2; ++ch)
                {
                    buf[ch][(size_t) p] = data[ch][i];
                    const float yNew = buf[ch][(size_t) readNew];
                    const float yOld = buf[ch][(size_t) readOld];
                    data[ch][i] = yOld + mix * (yNew - yOld);
                }
                p = (p + 1) & mask;
            }
        }
        pos = p;
        lastDelay = delay;
    }

private:
    std::vector<float> buf[2];
    int size = 0, mask = 0, maxDelay = 0, pos = 0, lastDelay = -1;
};
