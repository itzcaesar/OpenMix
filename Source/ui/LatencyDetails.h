#pragma once

#include "engine/MixerEngine.h"

// Read the same processing delays as the meter labels, only when requested.
namespace LatencyDetails
{
    inline juce::String timeText (int samples, double rate)
    {
        return juce::String (1000.0 * samples / rate, 1) + " ms";
    }

    inline juce::StringArray parts (const ProcessingParams& fx, const PluginChain& chain,
                                    bool limiter, double rate, const ChannelStrip* strip = nullptr)
    {
        juce::StringArray lines;
        const auto add = [&] (const juce::String& label, int samples)
        {
            if (samples > 0) lines.add (label + "  " + timeText (samples, rate));
        };
        const auto ahead = [rate] (float ms, int capacity)
        {
            return juce::jmin (capacity - 1, (int) std::lround (juce::jlimit (0.0f, 10.0f, ms) * 0.001 * rate));
        };
        if (strip)
        {
            if (fx.denoiseOn.load() && ! fx.denoiseUnavailable.load() && fx.denoiseLatencyMs.load() > 0)
                lines.add ("Noise removal  " + juce::String (fx.denoiseLatencyMs.load()) + " ms");
            if (fx.clickOn.load()) add ("Click removal", strip->cleanupLookaheadSamples());
            if (fx.gateOn.load()) add ("Gate lookahead", ahead (fx.gateLookaheadMs.load(), omx::Gate::kMaxLookahead));
        }
        if (fx.compOn.load()) add ("Compressor lookahead", ahead (fx.compLookaheadMs.load(), omx::Compressor::kMaxLookahead));
        int remaining = chain.latencySamples.load();
        for (int i = 0; i < kNumSlots && remaining > 0; ++i)
        {
            const int delay = chain.slotLatency (i);
            if (delay <= 0 || delay > remaining || chain.slotFault[(size_t) i].load()) continue;
            if (auto* plugin = chain.getPlugin (i))
            {
                add ("Insert " + juce::String (i + 1) + "  " + plugin->getName().substring (0, 28), delay);
                remaining -= delay;
            }
        }
        add (chain.isSandboxEnabled() ? "Plug-in sandbox" : "Plug-ins", remaining);
        if (limiter) add ("True-peak limiter", omx::TruePeakLimiter::latency);
        if (lines.isEmpty()) lines.add ("No processing delay");
        return lines;
    }

    inline juce::String stripTip (const ChannelStrip& strip, double rate)
    {
        if (rate <= 0) return "Audio offline";
        auto lines = parts (strip.fx, strip.inserts, strip.fx.limiterOn.load(), rate, &strip);
        lines.insert (0, "Strip processing  " + timeText (strip.latencySamples.load(), rate));
        if (const int align = strip.alignDelay.load(); align > 0)
            lines.add ("Additional alignment and sync  " + timeText (align, rate));
        if (strip.directMonitor.load()) lines.add ("Direct monitoring skips strip processing");
        lines.add ("Click for device buffers and output paths");
        return lines.joinIntoString ("\n");
    }

    inline juce::String busTip (const Bus& bus, double rate)
    {
        if (rate <= 0) return "Audio offline";
        auto lines = parts (bus.fx, bus.inserts, bus.tpLimitOn.load(), rate);
        lines.insert (0, "Bus processing  " + timeText (bus.processingDelaySamples (rate), rate));
        return lines.joinIntoString ("\n");
    }
}
