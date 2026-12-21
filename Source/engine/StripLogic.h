#pragma once

// JUCE-free strip logic, so it can be unit-tested by tests/CoreTests.cpp (plain C++,
// no JUCE) and shared by the engine: solo-safe audibility, latency composition,
// and the plain-data strip preset (ChannelStrip converts to/from its atomics).
//
// A strip preset is the strip's *sound*: gain, fader, mono/polarity, solo-safe,
// all built-in processing (incl. HPF/LPF), bus sends, the VoicePad, and the insert
// slots (plugin identifiers + bypass + wet/dry). It deliberately does NOT carry
// the strip's name, colour, source/routing, mute, solo or active state: those are
// identity and mix state, not sound, and applying a preset to another strip must
// never re-route it, rename it or mute it. Plugin *state* blobs are not stored
// either (see StripPluginSlot): a preset re-loads each plugin by identifier and
// a missing plugin is skipped, never fatal.

#include "dsp/EqBands.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace omx
{
    // Windows numbers a second endpoint of the same model, and often the same mic moved to another
    // USB port: "Microphone (USB Audio)" comes back as "Microphone (2- USB Audio)". Drops those "N- ".
    inline std::string withoutEndpointIndex (const std::string& name)
    {
        std::string out;
        out.reserve (name.size());
        for (size_t i = 0; i < name.size(); ++i)
        {
            out += name[i];
            if (name[i] != '(')
                continue;
            size_t j = i + 1;
            while (j < name.size() && name[j] >= '0' && name[j] <= '9')
                ++j;
            if (j > i + 1 && j + 1 < name.size() && name[j] == '-' && name[j + 1] == ' ')
                i = j + 1;   // skip the digits, '-' and ' '
        }
        return out;
    }

    // The index of the one device in `available` that is `saved` apart from that number, or -1
    // when there is none or more than one (two identical mics: don't guess).
    inline int findRenamedEndpoint (const std::vector<std::string>& available, const std::string& saved)
    {
        const auto key = withoutEndpointIndex (saved);
        int found = -1;
        for (size_t i = 0; i < available.size(); ++i)
        {
            if (withoutEndpointIndex (available[i]) != key)
                continue;
            if (found >= 0)
                return -1;
            found = (int) i;
        }
        return found;
    }

    constexpr int kPresetNumBuses = 8;      // must match kNumBuses (ChannelStrip.h)
    constexpr int kPresetNumSlots = 6;      // must match kNumSlots (PluginChain.h)
    constexpr int kPresetNumPadModes = 5;   // must match VoicePadParams::numModes (VoicePad.h)
    constexpr int kPresetNumPadSnaps = 4;   // must match VoicePadParams::numSnapshots (VoicePad.h)

    // Bus groups are slot-based, never name-based (see isVirtualBusSlot):
    // slots 0-2 and 6 (A4) are the Hardware (A) group, slots 3-5 and 7 (B4) the Virtual (B) group.
    // A bus keeps its group when it is renamed, so a custom name can never
    // move a bus between groups.
    constexpr int kHardwareBusFirst = 0, kVirtualBusFirst = 3;
    inline bool isVirtualBusSlot (int slot) noexcept { return slot >= kVirtualBusFirst && slot != 6; }
    inline int firstSlotInGroup (bool virtualGroup) noexcept
    {
        return virtualGroup ? kVirtualBusFirst : kHardwareBusFirst;
    }

    //==========================================================================
    // Solo-safe: while anything is soloed, the monitor bus plays only soloed strips
    // -- except solo-safe ones, which are never muted by the solo action. A solo-safe
    // strip keeps its normal monitor-bus routing: it is heard only if it is routed
    // to the monitor bus (busOn), at its normal send level (a soloed strip is heard
    // at unity instead). Other buses are never affected by solo at all.
    inline bool stripAudibleOnMonitorBus (bool soloed, bool soloSafe, bool busOn) noexcept
    {
        return soloed || (soloSafe && busOn);
    }

    //==========================================================================
    // One insert slot in a preset: plugin identity + bypass/mix + Base64 state blob.
    // Older presets without `stateBase64` keep loading plugins at defaults; missing
    // plugins are skipped cleanly (counted by loadPreset).
    struct StripPluginSlot
    {
        std::string identifier;   // PluginDescription::fileOrIdentifier (e.g. the .vst3 path)
        std::string name;         // display name, for matching / diagnostics only
        std::string format;       // e.g. "VST3" or "OpenMix"
        bool bypass = false;
        float mix = 1.0f;         // wet/dry, 0..1 (1 = fully wet)
        std::string stateBase64;  // optional Base64 plugin state from getStateInformation()
    };

    // Pan laws for dual / stereo pan: 0 = -3 dB (constant power), 1 = -4.5 dB, 2 = -6 dB (linear).
    inline void panLawGains (float pan, int law, float& gL, float& gR) noexcept
    {
        const float u = std::clamp ((pan + 1.0f) * 0.5f, 0.0f, 1.0f);
        if (u <= 0.0f) { gL = 1.0f; gR = 0.0f; return; }
        if (u >= 1.0f) { gL = 0.0f; gR = 1.0f; return; }
        constexpr float halfPi = 1.5707963267948966f;
        if (law == 2)
        {
            gL = 1.0f - u;
            gR = u;
        }
        else if (law == 1)
        {
            const float c = std::max (0.0f, std::cos (u * halfPi));
            const float s = std::max (0.0f, std::sin (u * halfPi));
            gL = std::pow (c, 1.5f);
            gR = std::pow (s, 1.5f);
        }
        else
        {
            gL = std::max (0.0f, std::cos (u * halfPi));
            gR = std::max (0.0f, std::sin (u * halfPi));
        }
    }

    struct StripPreset
    {
        float gainDb = 0.0f, faderDb = 0.0f;
        bool mono = false, invertPolarity = false, soloSafe = false;
        int panMode = 1, panLaw = 0;   // 0 = Balance, 1 = Dual (Stereo Pan); 0 = -3 dB, 1 = -4.5 dB, 2 = -6 dB
        float panL = -1.0f, panR = 1.0f;

        // Built-in processing (mirrors ProcessingParams; HPF/LPF included).
        bool denoiseOn = false;   float denoiseAmount = 1.0f; int denoiseModel = 0;
        bool gateOn = false;      float gateThresholdDb = -50.0f, gateRangeDb = -40.0f;
        float gateAttackMs = 1.0f, gateHoldMs = 80.0f, gateReleaseMs = 120.0f;
        float gateHysteresisDb = 4.0f, gateScHpfHz = 20.0f, gateLookaheadMs = 0.0f;
        bool eqOn = false;
        std::array<float, kEqBands> eqDb {}, eqHz = kEqDefaultHz, eqQ { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f,
                                                                        1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        std::array<bool,  kEqBands> eqUsed {};
        std::array<bool,  kEqBands> eqBandOn { true, true, true, true, true, true, true, true,
                                               true, true, true, true, true, true, true, true };
        std::array<int,   kEqBands> eqShape {
            (int) EqShape::LowShelf, (int) EqShape::Bell, (int) EqShape::Bell, (int) EqShape::Bell,
            (int) EqShape::Bell,     (int) EqShape::Bell, (int) EqShape::Bell, (int) EqShape::Bell,
            (int) EqShape::Bell,     (int) EqShape::Bell, (int) EqShape::Bell, (int) EqShape::Bell,
            (int) EqShape::Bell,     (int) EqShape::Bell, (int) EqShape::Bell, (int) EqShape::HighShelf
        };
        std::array<int,   kEqBands> eqSlope { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
        std::array<int,   kEqBands> eqPlacement {};
        std::array<float, kEqBands> eqDynRangeDb {};
        std::array<float, kEqBands> eqDynThresholdDb { -24.0f, -24.0f, -24.0f, -24.0f, -24.0f, -24.0f, -24.0f, -24.0f,
                                                       -24.0f, -24.0f, -24.0f, -24.0f, -24.0f, -24.0f, -24.0f, -24.0f };
        std::array<bool,  kEqBands> eqDynAuto { true, true, true, true, true, true, true, true,
                                                true, true, true, true, true, true, true, true };
        int eqCharacter = 0;
        float eqOutputGainDb = 0.0f;
        bool eqAutoGain = false;
        bool compOn = false;      float compThresholdDb = -18.0f, compRatio = 3.0f;
        float compKneeDb = 6.0f;
        float compAttackMs = 5.0f, compReleaseMs = 120.0f;
        int compStyle = 0; bool compAutoMakeup = true; float compMakeupDb = 0.0f, compMix = 1.0f, compScHpfHz = 20.0f, compLookaheadMs = 0.0f;
        bool deessOn = false;     float deessThresholdDb = -30.0f, deessMaxDb = 10.0f;
        float deessFreqHz = 6500.0f; bool deessWideband = false;
        bool breathOn = false;    float breathDb = -12.0f;   bool plosiveOn = false, clickOn = false;
        bool duckOn = false;      int duckSource = -1;   // strip index, -1 = none
        float duckDepthDb = -12.0f, duckThresholdDb = -40.0f;
        float duckAttackMs = 8.0f, duckHoldMs = 60.0f, duckReleaseMs = 200.0f;
        float duckScHpfHz = 20.0f, duckScLpfHz = 20000.0f;
        bool reverbOn = false;    float reverbRoom = 0.45f, reverbDamp = 0.50f, reverbPreDelayMs = 15.0f, reverbWidth = 1.0f, reverbMix = 0.20f;
        float reverbBrightness = 0.0f, reverbHpfHz = 120.0f;
        bool limiterOn = false;   float limiterDriveDb = 0.0f, limiterCeilingDb = -1.0f, limiterReleaseMs = 100.0f;
        int limiterStyle = 0;
        bool hpfOn = false;       float hpfHz = 80.0f;    // 20..1000 Hz
        bool lpfOn = false;       float lpfHz = 18000.0f; // 1k..20k Hz

        // Bus sends (busOn / level / pre-fader), indexed as kBusNames.
        std::array<bool,  kPresetNumBuses> busOn  { true, false, false, false, false, false, false, false };
        std::array<float, kPresetNumBuses> sendDb {};
        std::array<float, kPresetNumBuses> sendPan {};
        std::array<bool,  kPresetNumBuses> sendPre {};

        // VoicePad (x = pan/tone, y, mode + per-mode saved coordinates + 4 snapshot slots + glide).
        float padX = 0.0f, padY = -1.0f;
        int padMode = 0;   // VoicePadParams::Mode
        std::array<float, kPresetNumPadModes> padModeX { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        std::array<float, kPresetNumPadModes> padModeY { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };
        float padGlideSec = 0.5f;
        int padActiveSnap = -1;
        std::array<bool, kPresetNumPadSnaps> padSnapSaved { false, false, false, false };
        std::array<int, kPresetNumPadSnaps> padSnapMode { 0, 0, 0, 0 };
        std::array<std::array<float, kPresetNumPadModes>, kPresetNumPadSnaps> padSnapX { {
            { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f },
            { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f }
        } };
        std::array<std::array<float, kPresetNumPadModes>, kPresetNumPadSnaps> padSnapY { {
            { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f },
            { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f },
            { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f },
            { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f }
        } };

        // Insert slots, packed (numSlots entries of `slots` are used).
        std::array<StripPluginSlot, kPresetNumSlots> slots {};
        int numSlots = 0;
    };
}
