#pragma once

#include <JuceHeader.h>
#include "engine/VoicePad.h"
#include "engine/ExternalIO.h"
#include "engine/PluginChain.h"
#include "engine/StripLogic.h"
#include "dsp/AudioSafety.h"
#include "dsp/DelayLine.h"
#include "dsp/Dynamics.h"
#include "dsp/Denoiser.h"
#include "dsp/Metering.h"
#include "dsp/Reverb.h"
#include "dsp/TruePeak.h"

// Capacity. Slots 0..kNumUserStrips-1 are the 8 regular input strips; the last slot
// (kVirtualCableStrip) is reserved solely for the temporary Workaround #1 virtual-cable
// desktop input until OpenMix can afford EV driver signing for Phase 7's native driver.
// All strips are allocated up front (real-time safe) and switched on/off by the user.
constexpr int kNumUserStrips     = 8;
constexpr int kVirtualCableStrip = 8;
constexpr int kNumStrips         = kNumUserStrips + 1;
constexpr int kNumBuses          = 8;                     // A1-A4 hardware, B1-B4 virtual
// A4 and B4 came later, so they take the last slots: saved sessions, scenes, hotkeys and
// OSC/MIDI mappings keep pointing at the same buses. Show buses in kBusOrder.
inline const char* const kBusNames[kNumBuses] { "A1", "A2", "A3", "B1", "B2", "B3", "A4", "B4" };
inline constexpr int kBusOrder[kNumBuses] { 0, 1, 2, 6, 3, 4, 5, 7 };
constexpr int kDefaultStrips     = 3;
inline bool isDefaultBus (int b) { return b == 0 || b == 1 || b == 3; }   // A1, A2, B1
inline bool isReservedVirtualStrip (int s) noexcept { return s == kVirtualCableStrip; }

// Names used by common virtual-cable drivers (VB-Audio Virtual Cable, VoiceMeeter, VAC, etc.).
inline bool isVirtualCableDeviceName (const juce::String& deviceName)
{
    const auto n = deviceName.toLowerCase();
    return n.contains ("cable") || n.contains ("vb-audio") || n.contains ("voicemeeter") || n.contains ("virtual");
}

// Fader/gain dB to gain; -60 dB and below is silence.
inline float dbToGain (float db) noexcept { return db <= -60.0f ? 0.0f : juce::Decibels::decibelsToGain (db); }

// Where a strip's audio comes from.
enum class SourceType : int
{
    None   = 0,
    Main   = 1,   // a channel (or stereo pair) of the main (ASIO/WASAPI) device
    Device = 2,   // a second Windows input device
    App    = 3,   // one application's audio (process loopback)
    Loopback = 4  // everything a Windows output device plays (device loopback)
};

// Settings of the built-in processors. Written by the UI, read by the audio thread.
struct ProcessingParams
{
    std::atomic<bool>  denoiseOn { false };
    std::atomic<float> denoiseAmount { 1.0f };      // 0..1
    std::atomic<int>   denoiseModel { 0 };           // omx::Denoiser::Model

    std::atomic<bool>  gateOn { false };
    std::atomic<float> gateThresholdDb { -50.0f };
    std::atomic<float> gateRangeDb { -40.0f };
    std::atomic<float> gateAttackMs { 1.0f };
    std::atomic<float> gateHoldMs { 80.0f };
    std::atomic<float> gateReleaseMs { 120.0f };

    std::atomic<bool>  eqOn { false };
    // 8 bands (dsp/EqBands.h): band 0 low shelf, 1..6 bells, 7 high shelf.
    std::array<std::atomic<float>, omx::kEqBands> eqDb {};
    std::array<std::atomic<float>, omx::kEqBands> eqHz { 120.0f, 200.0f, 400.0f, 1000.0f, 2000.0f, 3500.0f, 6000.0f, 8000.0f };
    std::array<std::atomic<float>, omx::kEqBands> eqQ { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    void resetEq() noexcept
    {
        for (int b = 0; b < omx::kEqBands; ++b)
        {
            eqDb[(size_t) b].store (0.0f);
            eqHz[(size_t) b].store (omx::kEqDefaultHz[(size_t) b]);
            eqQ[(size_t) b].store (omx::kEqDefaultQ);
        }
    }

    std::atomic<bool>  compOn { false };
    std::atomic<float> compThresholdDb { -18.0f };
    std::atomic<float> compRatio { 3.0f };
    std::atomic<float> compKneeDb { 6.0f };
    std::atomic<float> compAttackMs { 5.0f };
    std::atomic<float> compReleaseMs { 120.0f };

    std::atomic<bool>  deessOn { false };
    std::atomic<float> deessThresholdDb { -30.0f };
    std::atomic<float> deessMaxDb { 10.0f };
    std::atomic<float> deessFreqHz { 6500.0f };

    // HPF/LPF, before the 3-band EQ (see ChannelStrip::process). Cutoffs are clamped
    // by the setters to their useful ranges; the DSP clamps them again to Nyquist.
    std::atomic<bool>  hpfOn { false };
    std::atomic<float> hpfHz { 80.0f };       // 20..1000 Hz
    std::atomic<bool>  lpfOn { false };
    std::atomic<float> lpfHz { 18000.0f };    // 1k..20k Hz

    // Ducking: this strip gets quieter while another strip (e.g. the mic) has signal.
    std::atomic<bool>  duckOn { false };
    std::atomic<int>   duckSource { -1 };           // strip index
    std::atomic<float> duckDepthDb { -12.0f };
    std::atomic<float> duckThresholdDb { -40.0f };

    // Built-in stereo reverb (post-inserts, pre-limiter).
    std::atomic<bool>  reverbOn { false };
    std::atomic<float> reverbRoom { 0.45f };        // 0..1
    std::atomic<float> reverbDamp { 0.50f };        // 0..1
    std::atomic<float> reverbPreDelayMs { 15.0f };  // 0..100 ms
    std::atomic<float> reverbWidth { 1.0f };        // 0..1
    std::atomic<float> reverbMix { 0.20f };         // 0..1

    // Built-in 4x-oversampled true-peak limiter (post-reverb, pre-ducking).
    std::atomic<bool>  limiterOn { false };
    std::atomic<float> limiterDriveDb { 0.0f };     // 0..24 dB
    std::atomic<float> limiterCeilingDb { -1.0f };  // -24..-0.1 dB
    std::atomic<float> limiterReleaseMs { 100.0f }; // 10..500 ms

    // Meters for the UI: lowest gain since the UI last read it (1 = nothing happening).
    std::atomic<float> gateGain { 1.0f }, compGain { 1.0f }, deessGain { 1.0f }, duckGain { 1.0f }, limiterGain { 1.0f };
    std::atomic<float> voiceProbability { 0.0f };
    std::atomic<bool>  denoiseUnavailable { false }; // selected denoiser or model isn't available
    std::atomic<bool>  denoiseLoading { false };
    std::atomic<int>   denoiseLatencyMs { 20 };      // for the panel text

    // Lock-free post-EQ RTA ring (heap-allocated once at construction so MixerEngine stays small;
    // zero cost on the audio thread when eqRtaActive == 0).
    static constexpr int kRtaRingSize = 4096;
    std::atomic<int> eqRtaActive { 0 };
    std::atomic<int> eqRtaWritePos { 0 };
    std::unique_ptr<std::array<float, kRtaRingSize>> eqRtaRing = std::make_unique<std::array<float, kRtaRingSize>>();

    void pushEqRta (const float* l, const float* r, int n) noexcept
    {
        if (eqRtaActive.load (std::memory_order_relaxed) <= 0 || n <= 0 || eqRtaRing == nullptr)
            return;
        auto& ring = *eqRtaRing;
        int wp = eqRtaWritePos.load (std::memory_order_relaxed) & (kRtaRingSize - 1);
        for (int i = 0; i < n; ++i)
        {
            ring[(size_t) wp] = 0.5f * (l[i] + r[i]);
            wp = (wp + 1) & (kRtaRingSize - 1);
        }
        eqRtaWritePos.store (wp, std::memory_order_release);
    }
};

// One input strip. Signal flow (top to bottom, same as the UI):
// source -> gain -> polarity / mono -> DC blocker -> noise removal -> gate -> HPF/LPF
// -> EQ -> compressor -> de-esser -> VST3 inserts -> VoicePad -> ducking
// -> latency alignment -> [pre-fader tap] -> mute -> fader -> bus sends.
class ChannelStrip
{
public:
    ChannelStrip();
    ~ChannelStrip();

    void prepare (double sampleRate, int maxBlockSize);
    void release();

    // HPF/LPF (message thread). Cutoffs are clamped to 20..1000 Hz (HPF) and
    // 1k..20k Hz (LPF). Toggling is click-free: the filters keep running and the
    // wet/dry blend is smoothed over ~20 ms (see process()).
    void setHpfEnabled (bool enabled) noexcept { fx.hpfOn.store (enabled); }
    void setHpfCutoff (float hz) noexcept      { fx.hpfHz.store (juce::jlimit (20.0f, 1000.0f, hz)); }
    void setLpfEnabled (bool enabled) noexcept { fx.lpfOn.store (enabled); }
    void setLpfCutoff (float hz) noexcept      { fx.lpfHz.store (juce::jlimit (1000.0f, 20000.0f, hz)); }

    // Solo-safe (message thread): while anything is soloed, this strip is never
    // muted by the solo action on the monitor bus (see omx::stripAudibleOnMonitorBus).
    void setSoloSafe (bool safe) noexcept { soloSafe.store (safe); }
    bool isSoloSafe() const noexcept      { return soloSafe.load(); }

    // Strip preset (message thread): the strip's sound, see omx::StripPreset.
    // savePreset() snapshots the current settings; loadPreset() applies a preset
    // (to this strip or any other) and returns how many insert plugins could not
    // be found and were skipped (0 = all loaded; plugins load with defaults, no
    // state blobs are stored). Never touches name, colour, source, mute, solo or
    // active state. Safe to call with a preset whose plugins are missing.
    omx::StripPreset savePreset() const;
    // isBlocked (optional): plugin files known to crash (the scanner's skip list) are
    // skipped and counted as missing instead of being loaded into the mixer.
    int loadPreset (const omx::StripPreset&, juce::AudioPluginFormatManager& formats,
                    const std::function<bool (const juce::String& file)>& isBlocked = {});

    // Audio thread. Writes the post-fader signal into `out` and the pre-fader (post-mute) signal
    // into `preOut` (both 2 channels). inL/inR may be the same pointer (mono source) or nullptr.
    // preMuteOut (optional): the signal before mute and fader, for talkback.
    void process (const float* inL, const float* inR, juce::AudioBuffer<float>& out,
                  juce::AudioBuffer<float>& preOut, int numSamples,
                  juce::AudioBuffer<float>* preMuteOut = nullptr) noexcept;

    // Audio thread: pulls from the external source, if any. Returns false if there's none.
    bool pullExternal (float* l, float* r, int numSamples, double sampleRate) noexcept;

    // Message thread: replaces the external source (nullptr removes it).
    void setExternalSource (std::unique_ptr<ExternalSource>);
    ExternalSource* getExternalSource() const noexcept { return external.get(); }

    // Back to a fresh strip (used when the user removes it).
    void resetToDefaults();

    //==========================================================================
    std::atomic<bool> active { false };      // shown and processed

    PluginChain inserts;                     // VST3 inserts (slots, bypass, wet/dry)

    // Message thread only
    juce::String name;                  // user-editable label
    int colour = 0;                     // tape colour index (Theme::tapeColours)
    int icon = 0;                       // name plate icon (StripIcons), 0 = none
    juce::String sourceDeviceName;      // for SourceType::Device
    juce::String sourceAppExe;          // for SourceType::App, e.g. "Spotify.exe"
    juce::String loopbackId, loopbackName;   // for SourceType::Loopback (endpoint ID, friendly name)
    juce::String appOutputDeviceId;     // where the captured app's own output goes ("" = leave it)
    juce::String appOutputDeviceName;
    uint32_t redirectedPid = 0;         // the app process OpenMix rerouted (to undo it later)

    std::atomic<int> sourceType { (int) SourceType::Main };

    // Latency compensation. The strip reports its latency (plugins incl. bypassed ones, plus
    // noise removal); the engine delays every strip to match the slowest.
    std::atomic<int> latencySamples { 0 };
    std::atomic<int> alignDelay { 0 };
    // Sync delay: extra delay to line this strip up with video (e.g. a camera that runs late).
    static constexpr float maxSyncDelayMs = 1000.0f;
    std::atomic<float> syncDelayMs { 0.0f };

    // Automix (gain sharing between open mics, see omx::Automixer): the engine sets
    // automixTarget each block from every member's automixLevel (mean square before ducking).
    std::atomic<bool>  automix { false };
    std::atomic<float> automixTarget { 1.0f };
    std::atomic<float> automixLevel { 0.0f };

    // Link group (message thread / UI): 0 = none, 1-4. Strips in the same group move their
    // faders together (keeping their balance) and mute together.
    std::atomic<int> linkGroup { 0 };
    static constexpr int numLinkGroups = 4;

    // Parameters (written by UI, read by audio thread)
    std::atomic<int>   inputChannel { -1 };       // main device input, -1 = none
    std::atomic<int>   inputChannelRight { -1 };  // second channel for a stereo pair, -1 = mono
    std::atomic<float> gainDb   { 0.0f };
    std::atomic<float> faderDb  { 0.0f };
    std::atomic<bool>  mute     { false };
    std::atomic<bool>  solo     { false };        // listen on the monitor bus
    std::atomic<bool>  soloSafe { false };        // never muted by someone else's solo
    std::atomic<bool>  mono     { false };
    std::atomic<bool>  invertPolarity { false };

    std::atomic<bool>  busOn[kNumBuses] {};
    std::atomic<float> sendDb[kNumBuses] {};      // send level, 0 dB = unity
    std::atomic<bool>  sendPre[kNumBuses] {};     // pre-fader send (independent of the fader)

    VoicePadParams   pad;
    ProcessingParams fx;

    // Set by the engine each block (audio thread): ducking target gain for this strip.
    std::atomic<float> duckTarget { 1.0f };

    // Metering (written by audio thread)
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    std::atomic<float> rmsL { 0.0f }, rmsR { 0.0f };   // sustained level, for the RMS meter
    std::atomic<float> sidechainLevel { 0.0f };
    std::atomic<float> inputPeak { -1.0f };   // raw source peak since the UI last reset it to -1; stays -1 with no source   // pre-fader peak of the last block, for ducking

private:
    static void storeMin (std::atomic<float>& meter, float value) noexcept
    {
        if (value < meter.load (std::memory_order_relaxed))
            meter.store (value, std::memory_order_relaxed);
    }

    std::unique_ptr<ExternalSource> external;
    juce::CriticalSection sourceLock;

    VoicePadProcessor padProcessor { pad };
    AudioSafety::DcBlocker dcBlocker;
    omx::Denoiser denoiser;
    omx::RmsMeter rmsMeterL, rmsMeterR;
    omx::Gate gate;
    // HPF/LPF (before the EQ). The filters always run, so their state stays warm;
    // the smoothed wet/dry mixes make enabling/disabling click-free.
    Biquad hpf, lpf;
    juce::SmoothedValue<float> hpfMix, lpfMix;
    float lastHpfHz = -1.0f, lastLpfHz = -1.0f;   // -1 forces a coefficient update
    omx::ParametricEq eq;
    omx::Compressor comp;
    omx::DeEsser deesser;
    omx::Reverb reverb;
    bool reverbWasOn = false;
    omx::TruePeakLimiter stripLimiter;
    juce::SmoothedValue<float> limiterDriveGain;
    bool denoiseWasOn = false;
    omx::Denoiser::Model denoiseWasModel = omx::Denoiser::Model::RNNoise;

    DelayLine alignLine;                            // strip-level latency alignment
    juce::SmoothedValue<float> inGain, muteGain, faderGain, duckGain;

    double sampleRate = 48000.0;
    int silentInputSamples = 0;
};
