#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"

// One remote-control language for the phone page, the HTTP API and the WebSocket
// (and so the Stream Deck plugin): a fader moved from any of them does the same thing.
//
// Paths (a leading "/" is optional):
//   strip/<n>/fader <dB -60..12>   strip/<n>/gain <dB -24..24>
//   strip/<n>/mute <0|1>           strip/<n>/solo <0|1>
//   strip/<n>/send/<bus> <0|1>     strip/<n>/sendlevel/<bus> <dB -60..12>
//   bus/<name>/fader <dB>          bus/<name>/mute <0|1>
//   soundboard/<n>/play            record <0|1>
//   marker/add <1>
//   replay/save                    scene/<n>   (1-based, recalls a scene)
//
// Returns true if the command changed something in the mixer.
struct RemoteCallbacks
{
    std::function<void (bool)> onRecord;         // UI decides what to record
    std::function<void()> onSaveReplay;
    std::function<void (int scene)> onRecallScene;   // 0-based
    std::function<void()> onMarker;
};

// "A1".."B4", or "B5".. for a virtual bus in a borrowed hardware slot (any case) -> bus index,
// or -1. A borrowed slot still answers to its slot name too (A4...), so older mappings keep working.
inline int busIndexFromName (const MixerEngine& engine, const juce::String& name)
{
    for (int b = 0; b < kNumBuses; ++b)
        if (engine.getBus (b).borrowed.load() && engine.getBus (b).active.load() && name.equalsIgnoreCase (engine.borrowedBusName (b)))
            return b;
    for (int b = 0; b < kNumBuses; ++b)
        if (name.equalsIgnoreCase (kBusNames[b]))
            return b;
    return -1;
}

bool applyRemoteCommand (MixerEngine&, const juce::String& path, float value,
                         const RemoteCallbacks& callbacks = {});

// The mixer's state as JSON, for the phone remote and the WebSocket API.
// Strips and buses carry their fader, mute and (for strips) solo; the
// soundboard carries which pads are playing; scenes are listed by name.
// includeMeters = false leaves out the peak levels, which change on every block:
// that version is what the server compares to decide whether the mix changed.
// Message thread only (it reads strip and scene names).
struct RemoteMediaCache
{
    juce::uint64 revision = UINT64_MAX;
    juce::String playlist, track;
    int activeIndex = -1;
    juce::var titles, durations;
};

juce::String remoteStateJson (MixerEngine&, bool includeMeters = true,
                              RemoteMediaCache* cache = nullptr, bool includeCatalog = true);
