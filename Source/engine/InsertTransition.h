#pragma once

#include <JuceHeader.h>
#include "dsp/DelayLine.h"

// The dry tap must have the same age as the plugin output, even on the first
// block after a change of mix, bypass or fault. Both plugin hosts use this tap.
namespace omx
{
    inline void captureDry (DelayLine& delay, juce::AudioBuffer<float>& dry, const float* l,
                            const float* r, int n, int latency) noexcept
    {
        dry.copyFrom (0, 0, l, n);
        dry.copyFrom (1, 0, r, n);
        delay.process (dry.getWritePointer (0), dry.getWritePointer (1), n, latency);
    }

    // A missed worker block has no current wet samples. Bridge just the
    // boundary to dry audio. Replaying old wet samples can repeat a transient.
    inline void restoreDry (float* l, float* r, int n, const juce::AudioBuffer<float>& dry,
                            const float* previous) noexcept
    {
        float* channels[] { l, r };
        const int fade = previous != nullptr ? juce::jmin (16, n) : 0;
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* out = channels[ch];
            juce::FloatVectorOperations::copy (out, dry.getReadPointer (ch), n);
            for (int i = 0; i < fade; ++i)
                out[i] = previous[ch] + (out[i] - previous[ch]) * ((float) (i + 1) / fade);
        }
    }

    struct InsertTransition
    {
        bool running = false;
        bool audible = false;
        int priming = 0;

        // After a bypass, delayed wet samples still belong to the previous run.
        // Stay on the aligned dry tap until fresh wet audio has crossed the plugin.
        void blend (float* l, float* r, int n, const juce::AudioBuffer<float>& dry,
                    float mix, bool active, int latency) noexcept
        {
            if (active && ! running)
                priming = latency;
            running = active;
            const int skip = active ? juce::jmin (n, priming) : (audible ? 0 : n);
            if (skip > 0)
            {
                juce::FloatVectorOperations::copy (l, dry.getReadPointer (0), skip);
                juce::FloatVectorOperations::copy (r, dry.getReadPointer (1), skip);
                if (active) priming -= skip;
                if (skip == n) return;
            }

            const float wet = juce::jlimit (0.0f, 1.0f, mix);
            if (active && audible)
            {
                if (wet < 1.0f)
                {
                    juce::FloatVectorOperations::multiply (l, wet, n);
                    juce::FloatVectorOperations::multiply (r, wet, n);
                    juce::FloatVectorOperations::addWithMultiply (l, dry.getReadPointer (0), 1.0f - wet, n);
                    juce::FloatVectorOperations::addWithMultiply (r, dry.getReadPointer (1), 1.0f - wet, n);
                }
                return;
            }
            const float start = audible ? wet : 0.0f;
            const float end = active ? wet : 0.0f;
            float* channels[] { l, r };
            juce::AudioBuffer<float> out (channels, 2, n);
            out.applyGainRamp (skip, n - skip, start, end);
            for (int ch = 0; ch < 2; ++ch)
                out.addFromWithRamp (ch, skip, dry.getReadPointer (ch, skip), n - skip, 1.0f - start, 1.0f - end);
            audible = active;
        }
    };
}
