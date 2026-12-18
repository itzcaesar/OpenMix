#pragma once

#include "engine/MixerEngine.h"

// Message-thread plans. A preset only changes direct sends to the three chosen buses.
namespace RoutingPresets
{
    enum class Mode { Gaming = 1, Streaming, Podcast, VoiceCall };
    enum class Role { Keep = 1, Mic, App, Caller, Private };
    enum class Change { Keep, On, Off, Locked, Protected };

    inline Role suggest (const ChannelStrip& strip, juce::String name)
    {
        const auto source = (SourceType) strip.sourceType.load();
        if (source == SourceType::None) return Role::Keep;
        if (source == SourceType::Loopback || source == SourceType::Desktop) return Role::Private;
        if (source == SourceType::App)
        {
            for (const auto& app : strip.getApps()) name << " " << app->exe;
            for (auto* word : { "browser", "spotify", "msedge", "chrome", "firefox", "music" })
                if (name.containsIgnoreCase (word)) return Role::Private;
            for (auto* word : { "discord", "teams", "zoom", "guest", "caller" })
                if (name.containsIgnoreCase (word)) return Role::Caller;
            if (name.containsIgnoreCase ("game") || name.containsIgnoreCase ("demo")) return Role::App;
        }
        if ((source == SourceType::Device || source == SourceType::Main)
            && (name.containsIgnoreCase ("mic") || strip.sourceDeviceName.containsIgnoreCase ("microphone")))
            return Role::Mic;
        return Role::Keep;
    }

    // Headphones, outgoing call, capture. Callers never feed their own return.
    inline std::array<bool, 3> sends (Mode mode, Role role)
    {
        const bool stream = mode == Mode::Streaming;
        const bool podcast = mode == Mode::Podcast;
        if (role == Role::Mic)     return { false, true, stream || podcast };
        if (role == Role::App)     return { true, false, stream || mode == Mode::Gaming };
        if (role == Role::Caller)  return { true, false, stream || podcast };
        return { true, false, false };
    }

    struct Plan
    {
        Mode mode = Mode::Gaming;
        std::array<Role, kNumStrips> roles;
        std::array<int, 3> buses { -1, -1, -1 };
        Plan() { roles.fill (Role::Keep); }

        juce::String problem (MixerEngine& engine) const
        {
            bool any = false;
            for (size_t i = 0; i < buses.size(); ++i)
            {
                const int b = buses[i];
                if (b == -1) continue;
                if (! juce::isPositiveAndBelow (b, kNumBuses) || ! engine.getBus (b).active.load())
                    return "Choose an active bus.";
                if (std::count (buses.begin(), buses.end(), b) > 1) return "Choose a different bus for each destination.";
                for (int d = 0; d < kNumBuses; ++d)
                    if (engine.getBus (d).active.load() && (engine.getBus (b).feedOn[(size_t) d].load()
                                                            || engine.getBus (d).feedOn[(size_t) b].load()))
                        return engine.getBusId (b) + " has a bus feed. Review it in the matrix or skip this bus.";
                any = true;
            }
            return any ? juce::String() : juce::String ("Choose at least one destination.");
        }

        Change cell (MixerEngine& engine, int s, size_t column) const
        {
            const auto& strip = engine.getStrip (s);
            const int b = buses[column];
            const auto role = roles[(size_t) s];
            if (role == Role::Keep || ! strip.active.load() || ! juce::isPositiveAndBelow (b, kNumBuses)
                || ! engine.getBus (b).active.load()) return Change::Keep;
            if (strip.editLocked (ControlLocks::Routing)) return Change::Locked;
            if (engine.blockedDestination (s, b) >= 0) return Change::Protected;
            return sends (mode, role)[column] ? Change::On : Change::Off;
        }

        int changes (MixerEngine& engine, bool apply = false) const
        {
            if (problem (engine).isNotEmpty()) return 0;
            int count = 0;
            // Close old paths before opening new ones.
            for (const bool enable : { false, true })
                for (int s = 0; s < kNumStrips; ++s)
                    for (size_t i = 0; i < buses.size(); ++i)
                    {
                        if (cell (engine, s, i) != (enable ? Change::On : Change::Off)) continue;
                        auto& strip = engine.getStrip (s);
                        if (strip.busOn[buses[i]].load() == enable) continue;
                        ++count;
                        if (apply) strip.setSend (buses[i], enable);
                    }
            if (apply && count) engine.externalChanges.fetch_add (1);
            return count;
        }
    };
}
