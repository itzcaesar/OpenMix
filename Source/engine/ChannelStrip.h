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
#include "dsp/VoiceCleanup.h"
#include "dsp/AcousticEcho.h"

// Capacity. Slots 0..kNumUserStrips-1 are the 8 regular input strips; the last slot
// (kVirtualCableStrip) is reserved solely for the temporary Workaround #1 virtual-cable
// desktop input until OpenMix can afford EV driver signing for Phase 7's native driver.
// All strips are allocated up front (real-time safe) and switched on/off by the user.
constexpr int kNumUserStrips     = 8;
constexpr int kVirtualCableStrip = 8;
constexpr int kNumStrips         = kNumUserStrips + 1;
constexpr int kNumBuses          = 8;                     // A1-A4 hardware, B1-B4 virtual
// A4 and B4 came later, so they take the last slots: saved sessions, scenes, hotkeys and
// remote commands keep pointing at the same buses. Show buses in kBusOrder.
inline const char* const kBusNames[kNumBuses] { "A1", "A2", "A3", "B1", "B2", "B3", "A4", "B4" };
inline constexpr int kBusOrder[kNumBuses] { 0, 1, 2, 6, 3, 4, 5, 7 };
constexpr int kDefaultStrips     = 3;
inline bool isDefaultBus (int b) { return b == 0 || b == 1 || b == 3; }   // A1, A2, B1
inline bool isReservedVirtualStrip (int s) noexcept { return s == kVirtualCableStrip; }

// Fader/gain dB to gain; -60 dB and below is silence.
inline float dbToGain (float db) noexcept { return db <= -60.0f ? 0.0f : juce::Decibels::decibelsToGain (db); }

// Desk and remote edit guards. Never consulted by the audio callback,
// scene recall, hotkeys, or automatic device recovery.
struct ControlLocks
{
    enum Bit { Fader = 1, Mute = 2, Routing = 4, Processing = 8, Device = 16, Gain = 32, Solo = 64 };
    static constexpr int busMask = Fader | Mute | Routing | Processing | Device;
    static constexpr int stripMask = busMask | Gain | Solo;
    std::atomic<int> mask { 0 };
    bool has (int bits) const noexcept { return (mask.load() & bits) != 0; }
    bool blocksRemote (const juce::String& key) const
    {
        if (key == "fader") return has (Fader);
        if (key == "mute") return has (Mute);
        if (key == "solo") return has (Solo);
        if (key == "gain") return has (Gain);
        if (key == "send" || key == "sendlevel" || key == "sendpan") return has (Routing);
        return has (Processing);
    }
};

// Where a strip's audio comes from.
enum class SourceType : int
{
    None     = 0,
    Main     = 1,   // a channel (or stereo pair) of the main (ASIO/WASAPI) device
    Device   = 2,   // a second Windows input device
    App      = 3,   // one application's audio (process loopback)
    Loopback = 4,   // everything a Windows output device plays (device loopback)
    Desktop  = 5,   // all desktop apps except OpenMix itself (exclude-self process loopback)
    AsioReturn = 6  // stereo pair from the OpenMix ASIO driver's DAW outputs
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
    std::atomic<float> gateHysteresisDb { 4.0f };
    std::atomic<float> gateScHpfHz { 20.0f };
    std::atomic<float> gateLookaheadMs { 0.0f };

    ProcessingParams() noexcept { resetEq(); }

    std::atomic<bool>  eqOn { false };
    // 16 Pro-Q 4 bands (dsp/EqBands.h). Default init sets slots 0..15 safely via resetEq().
    std::array<std::atomic<float>, omx::kEqBands> eqDb {};
    std::array<std::atomic<float>, omx::kEqBands> eqHz {};
    std::array<std::atomic<float>, omx::kEqBands> eqQ {};
    std::array<std::atomic<bool>,  omx::kEqBands> eqUsed {};
    std::array<std::atomic<bool>,  omx::kEqBands> eqBandOn {};
    std::array<std::atomic<int>,   omx::kEqBands> eqShape {};
    std::array<std::atomic<int>,   omx::kEqBands> eqSlope {};
    std::array<std::atomic<int>,   omx::kEqBands> eqPlacement {};
    std::array<std::atomic<float>, omx::kEqBands> eqDynRangeDb {};
    std::array<std::atomic<float>, omx::kEqBands> eqDynThresholdDb {};
    std::array<std::atomic<bool>,  omx::kEqBands> eqDynAuto {};
    std::array<std::atomic<float>, omx::kEqBands> eqDynAppliedDb {};

    std::atomic<int>   eqCharacter { 0 };
    std::atomic<float> eqOutputGainDb { 0.0f };
    std::atomic<bool>  eqAutoGain { false };
    std::atomic<int>   eqSoloBand { -1 };

    void resetEq() noexcept
    {
        for (int b = 0; b < omx::kEqBands; ++b)
        {
            const auto sb = (size_t) b;
            eqDb[sb].store (0.0f);
            eqHz[sb].store (omx::kEqDefaultHz[sb]);
            eqQ[sb].store (omx::kEqDefaultQ);
            eqUsed[sb].store (false);
            eqBandOn[sb].store (true);
            eqShape[sb].store ((int) omx::eqDefaultShape (b));
            eqSlope[sb].store ((int) omx::EqSlope::dB12);
            eqPlacement[sb].store ((int) omx::EqPlacement::Stereo);
            eqDynRangeDb[sb].store (0.0f);
            eqDynThresholdDb[sb].store (-24.0f);
            eqDynAuto[sb].store (true);
            eqDynAppliedDb[sb].store (0.0f);
        }
        eqCharacter.store (0);
        eqOutputGainDb.store (0.0f);
        eqAutoGain.store (false);
        eqSoloBand.store (-1);
    }

    // Audio-thread helper shared by ChannelStrip and MixerEngine bus EQ.
    void syncToEq (omx::ParametricEq& eq) const noexcept
    {
        for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
        {
            eq.db[b]             = eqDb[b].load (std::memory_order_relaxed);
            eq.hz[b]             = eqHz[b].load (std::memory_order_relaxed);
            eq.q[b]              = eqQ[b].load (std::memory_order_relaxed);
            eq.bandOn[b]         = eqBandOn[b].load (std::memory_order_relaxed);
            eq.shape[b]          = (omx::EqShape) std::clamp (eqShape[b].load (std::memory_order_relaxed), 0, (int) omx::EqShape::FlatTilt);
            eq.slope[b]          = (omx::EqSlope) std::clamp (eqSlope[b].load (std::memory_order_relaxed), 0, (int) omx::EqSlope::dB96);
            eq.placement[b]      = (omx::EqPlacement) std::clamp (eqPlacement[b].load (std::memory_order_relaxed), 0, (int) omx::EqPlacement::Side);
            eq.dynRangeDb[b]     = eqDynRangeDb[b].load (std::memory_order_relaxed);
            eq.dynThresholdDb[b] = eqDynThresholdDb[b].load (std::memory_order_relaxed);
            eq.dynAuto[b]        = eqDynAuto[b].load (std::memory_order_relaxed);
        }
        eq.character    = (omx::EqCharacter) std::clamp (eqCharacter.load (std::memory_order_relaxed), 0, (int) omx::EqCharacter::Warm);
        eq.outputGainDb = eqOutputGainDb.load (std::memory_order_relaxed);
        eq.autoGain     = eqAutoGain.load (std::memory_order_relaxed);
        eq.soloBand     = eqSoloBand.load (std::memory_order_relaxed);
    }

    void publishEqTelemetry (const omx::ParametricEq& eq) noexcept
    {
        for (size_t b = 0; b < (size_t) omx::kEqBands; ++b)
            eqDynAppliedDb[b].store (eq.dynAppliedDb[b], std::memory_order_relaxed);
    }

    std::atomic<bool>  compOn { false };
    std::atomic<float> compThresholdDb { -18.0f };
    std::atomic<float> compRatio { 3.0f };
    std::atomic<float> compKneeDb { 6.0f };
    std::atomic<float> compAttackMs { 5.0f };
    std::atomic<float> compReleaseMs { 120.0f };
    std::atomic<int>   compStyle { 0 };
    std::atomic<bool>  compAutoMakeup { true };
    std::atomic<float> compMakeupDb { 0.0f };
    std::atomic<float> compMix { 1.0f };
    std::atomic<float> compScHpfHz { 20.0f };
    std::atomic<float> compLookaheadMs { 0.0f };

    std::atomic<bool>  deessOn { false };
    std::atomic<float> deessThresholdDb { -30.0f };
    std::atomic<float> deessMaxDb { 10.0f };
    std::atomic<float> deessFreqHz { 6500.0f };
    std::atomic<bool>  deessWideband { false };
    std::atomic<bool>  deessListen { false };

    // Clean-up (after noise removal, before the gate): breaths, plosives, mouth clicks.
    std::atomic<bool>  breathOn { false };
    std::atomic<float> breathDb { -12.0f };   // -24..0 dB
    std::atomic<bool>  plosiveOn { false };
    std::atomic<bool>  clickOn { false };
    // Capture only built-in processing, without reading the plugin chain or audio buffers.
    void copyToPreset (omx::StripPreset&) const;

    bool anyCleanup() const noexcept
    {
        return breathOn.load (std::memory_order_relaxed) || plosiveOn.load (std::memory_order_relaxed)
            || clickOn.load (std::memory_order_relaxed);
    }

    // HPF/LPF, before the EQ (see ChannelStrip::process). Cutoffs are clamped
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
    std::atomic<float> duckAttackMs { 8.0f };
    std::atomic<float> duckHoldMs { 60.0f };
    std::atomic<float> duckReleaseMs { 200.0f };
    std::atomic<float> duckScHpfHz { 20.0f };      // 20..500 Hz (20 = off)
    std::atomic<float> duckScLpfHz { 20000.0f };   // 1k..20k Hz (20k = off)

    // Built-in stereo reverb (post-inserts, pre-limiter).
    std::atomic<bool>  reverbOn { false };
    std::atomic<float> reverbRoom { 0.45f };        // 0..1
    std::atomic<float> reverbDamp { 0.50f };        // 0..1
    std::atomic<float> reverbPreDelayMs { 15.0f };  // 0..100 ms
    std::atomic<float> reverbWidth { 1.0f };        // 0..1
    std::atomic<float> reverbMix { 0.20f };         // 0..1
    std::atomic<float> reverbBrightness { 0.0f };   // -1..+1
    std::atomic<float> reverbHpfHz { 120.0f };      // 20..500 Hz

    // Built-in 4x-oversampled true-peak limiter (post-reverb, pre-ducking).
    std::atomic<bool>  limiterOn { false };
    std::atomic<float> limiterDriveDb { 0.0f };     // 0..24 dB
    std::atomic<float> limiterCeilingDb { -1.0f };  // -24..-0.1 dB
    std::atomic<float> limiterReleaseMs { 100.0f }; // 10..500 ms
    std::atomic<int>   limiterStyle { 0 };          // omx::TruePeakLimiter::Style
    std::atomic<bool>  limiterAudition { false };   // 1:1 gain-matched distortion audition

    // Meters for the UI: lowest gain since the UI last read it (1 = nothing happening), plus input/output levels.
    std::atomic<float> gateGain { 1.0f }, compGain { 1.0f }, deessGain { 1.0f }, cleanupGain { 1.0f }, duckGain { 1.0f }, limiterGain { 1.0f };
    std::atomic<float> gateInDb { -100.0f }, compInDb { -100.0f }, deessScDb { -100.0f }, duckScDb { -100.0f }, limiterOutDb { -100.0f };
    std::array<std::atomic<float>, 3> compTtmBandDb {};
    std::atomic<float> voiceProbability { 0.0f };

    void syncToGate (omx::Gate& g) const noexcept
    {
        g.thresholdDb  = gateThresholdDb.load (std::memory_order_relaxed);
        g.rangeDb      = gateRangeDb.load (std::memory_order_relaxed);
        g.attackMs     = gateAttackMs.load (std::memory_order_relaxed);
        g.holdMs       = gateHoldMs.load (std::memory_order_relaxed);
        g.releaseMs    = gateReleaseMs.load (std::memory_order_relaxed);
        g.hysteresisDb = gateHysteresisDb.load (std::memory_order_relaxed);
        g.scHpfHz      = gateScHpfHz.load (std::memory_order_relaxed);
        g.lookaheadMs  = gateLookaheadMs.load (std::memory_order_relaxed);
    }

    void syncToComp (omx::Compressor& c) const noexcept
    {
        c.thresholdDb    = compThresholdDb.load (std::memory_order_relaxed);
        c.ratio          = compRatio.load (std::memory_order_relaxed);
        c.kneeDb         = compKneeDb.load (std::memory_order_relaxed);
        c.attackMs       = compAttackMs.load (std::memory_order_relaxed);
        c.releaseMs      = compReleaseMs.load (std::memory_order_relaxed);
        c.style          = compStyle.load (std::memory_order_relaxed);
        c.autoMakeup     = compAutoMakeup.load (std::memory_order_relaxed);
        c.manualMakeupDb = compMakeupDb.load (std::memory_order_relaxed);
        c.mix            = compMix.load (std::memory_order_relaxed);
        c.scHpfHz        = compScHpfHz.load (std::memory_order_relaxed);
        c.lookaheadMs    = compLookaheadMs.load (std::memory_order_relaxed);
    }

    void publishCompTelemetry (const omx::Compressor& c) noexcept
    {
        compInDb.store (c.lastInputDb, std::memory_order_relaxed);
        for (size_t b = 0; b < 3; ++b)
            compTtmBandDb[b].store (c.ttmBandDb[b], std::memory_order_relaxed);
    }

    void syncToDeEsser (omx::DeEsser& d) const noexcept
    {
        d.thresholdDb    = deessThresholdDb.load (std::memory_order_relaxed);
        d.maxReductionDb = deessMaxDb.load (std::memory_order_relaxed);
        d.detectorHz     = deessFreqHz.load (std::memory_order_relaxed);
        d.wideband       = deessWideband.load (std::memory_order_relaxed);
        d.listen         = deessListen.load (std::memory_order_relaxed);
    }

    void syncToReverb (omx::Reverb& rev) const noexcept
    {
        rev.roomSize   = std::clamp (reverbRoom.load (std::memory_order_relaxed), 0.0f, 1.0f);
        rev.damping    = std::clamp (reverbDamp.load (std::memory_order_relaxed), 0.0f, 1.0f);
        rev.preDelayMs = std::clamp (reverbPreDelayMs.load (std::memory_order_relaxed), 0.0f, 100.0f);
        rev.width      = std::clamp (reverbWidth.load (std::memory_order_relaxed), 0.0f, 1.0f);
        rev.mix        = std::clamp (reverbMix.load (std::memory_order_relaxed), 0.0f, 1.0f);
        rev.brightness = std::clamp (reverbBrightness.load (std::memory_order_relaxed), -1.0f, 1.0f);
        rev.hpfHz      = std::clamp (reverbHpfHz.load (std::memory_order_relaxed), 20.0f, 500.0f);
    }
    std::atomic<bool>  denoiseUnavailable { false }; // selected denoiser or model isn't available
    std::atomic<bool>  denoiseLoading { false };
    std::atomic<int>   denoiseLatencyMs { 20 };      // for the panel text

    // Lock-free pre/post-EQ RTA rings (heap-allocated once at construction so MixerEngine stays small;
    // zero cost on the audio thread when eqRtaActive == 0).
    static constexpr int kRtaRingSize = 4096;
    std::atomic<int> eqRtaActive { 0 };
    std::atomic<int> eqPreRtaWritePos { 0 };
    std::atomic<int> eqRtaWritePos { 0 };
    std::unique_ptr<std::array<float, kRtaRingSize>> eqPreRtaRing = std::make_unique<std::array<float, kRtaRingSize>>();
    std::unique_ptr<std::array<float, kRtaRingSize>> eqRtaRing = std::make_unique<std::array<float, kRtaRingSize>>();

    void pushEqPreRta (const float* l, const float* r, int n) noexcept
    {
        if (eqRtaActive.load (std::memory_order_relaxed) <= 0 || n <= 0 || eqPreRtaRing == nullptr)
            return;
        auto& ring = *eqPreRtaRing;
        int wp = eqPreRtaWritePos.load (std::memory_order_relaxed) & (kRtaRingSize - 1);
        for (int i = 0; i < n; ++i)
        {
            ring[(size_t) wp] = 0.5f * (l[i] + r[i]);
            wp = (wp + 1) & (kRtaRingSize - 1);
        }
        eqPreRtaWritePos.store (wp, std::memory_order_release);
    }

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
    // Built-in processing only (denoise..limiter, HPF/LPF): leaves fader, sends, ducking, pad and inserts alone.
    void loadProcessing (const omx::StripPreset&);
    int cleanupLookaheadSamples() const noexcept { return cleanup.lookaheadSamples(); }   // Clicks stage, ~2 ms
    // isBlocked (optional): plugin files known to crash (the scanner's skip list) are
    // skipped and counted as missing instead of being loaded into the mixer.
    int loadPreset (const omx::StripPreset&, juce::AudioPluginFormatManager& formats,
                    const std::function<bool (const juce::String& file)>& isBlocked = {});

    // Audio thread. Writes the post-fader signal into `out` and the pre-fader (post-mute) signal
    // into `preOut` (both 2 channels). inL/inR may be the same pointer (mono source) or nullptr.
    // preMuteOut (optional): the signal before mute and fader, for talkback.
    void process (const float* inL, const float* inR, juce::AudioBuffer<float>& out,
                  juce::AudioBuffer<float>& preOut, int numSamples,
                  juce::AudioBuffer<float>* preMuteOut = nullptr,
                  juce::AudioBuffer<float>* directOut = nullptr) noexcept;   // directOut: see directMonitor

    // Audio thread: pulls from the external source, if any. Returns false if there's none.
    // mono: the source has one channel (r then holds a copy of l).
    bool pullExternal (float* l, float* r, int numSamples, double sampleRate, bool& monoSource) noexcept;

    // Message-thread only. An active Windows session can be paused. Require
    // independent meter evidence AND no packet progress at three fresh scans.
    struct CaptureWatch
    {
        uint64_t id = 0, frames = 0;
        juce::uint32 lastScan = 0, attemptedAt = 0;
        int evidence = 0;
        bool attempted = false;

        bool observe (const ClockBridge& bridge, bool signal, juce::uint32 now)
        {
            const auto current = bridge.framesWritten();
            const bool continuous = id == bridge.connectionId && current == frames
                                 && now - lastScan <= 4500u && now - lastScan >= 1000u;
            lastScan = now;
            id = bridge.connectionId;
            frames = current;
            if (! signal || ! continuous || (attempted && now - attemptedAt < 60000u))
            {
                evidence = 0;
                return false;
            }
            return ++evidence >= 3;
        }
        void markAttempt (juce::uint32 now) { attempted = true; attemptedAt = now; evidence = 0; }
    };

    // One process tree per executable. Membership and capture swaps are message-thread operations.
    struct AppInput
    {
        explicit AppInput (juce::String name, float db, bool muted)
            : exe (std::move (name)), gainDb (db), mute (muted) {}

        const juce::String exe;
        std::atomic<float> gainDb;
        std::atomic<bool> mute;
        std::vector<uint32_t> redirectedPids;
        CaptureWatch watch;
        bool routeFailed = false;
        // Windows output observations belong to this app, never to the entire strip.
        juce::String otherOutput;
        bool isolationChanged = false;
        bool isolationOffered = false;
        juce::uint32 lastIsolationNotice = 0;
        void observeIsolation (const juce::String& output)
        {
            if (output != otherOutput) isolationOffered = false;
            isolationChanged = output.isNotEmpty() && otherOutput == output;
            otherOutput = output;
        }
        juce::StringArray sharedOutputs; // last observed Windows playback overlap, message thread only
        ExternalSource* capture() const noexcept { return source.get(); }

    private:
        friend class ChannelStrip;
        std::unique_ptr<ExternalSource> source;
        juce::SmoothedValue<float> gain;
        double gainRate = 0.0;
        uint64_t gainConnection = 0;
    };

    const auto& getApps() const noexcept { return apps; }
    AppInput* findApp (const juce::String& exe) const noexcept;
    juce::String firstAppExe() const { return apps.empty() ? juce::String() : apps.front()->exe; }
    AppInput* addApp (const juce::String& exe, float db = 0.0f, bool muted = false);
    void removeApp (AppInput&);
    void setAppCapture (AppInput&, std::unique_ptr<ExternalSource>);
    std::unique_ptr<ExternalSource> detachDevice()
    {
        const juce::ScopedLock lock (sourceLock);
        sourceDelaySamples.store (0);
        auto result = std::move (external);
        publishSources();
        return result;
    }
    void setExternalSource (std::unique_ptr<ExternalSource>);  // also clears any app inputs
    void setBridgeRunning (bool start)
    {
        const juce::ScopedLock lock (sourceLock);
        forEachExternalSource ([start] (ExternalSource& input, const auto&)
        {
            if (start) input.bridge.deviceStarting();
            else input.bridge.deviceStopped();
        });
    }
    ExternalSource* getExternalSource() const noexcept;        // first connected input
    template <typename Fn> void forEachExternalSource (Fn visit) const
    {
        if (external != nullptr) visit (*external, juce::String());
        for (const auto& app : apps)
            if (app->source != nullptr)
                visit (*app->source, app->exe);
    }

    // Audio thread: true when the most recent process() block left out / preOut digitally silent.
    bool isOutputSilent() const noexcept    { return lastOutputSilent.load (std::memory_order_relaxed); }
    bool isPreOutputSilent() const noexcept { return lastPreOutputSilent.load (std::memory_order_relaxed); }
    bool isQuiescent() const noexcept       { return quiescentFlag.load (std::memory_order_relaxed); }

    // Back to a fresh strip (used when the user removes it).
    void resetToDefaults();

    //==========================================================================
    std::atomic<bool> active { false };      // shown and processed

    PluginChain inserts;                     // VST3 inserts (slots, bypass, wet/dry)

    // Message thread only
    juce::String name;                  // user-editable label
    juce::String note;                  // free text shown on the name plate's tooltip (message thread)
    // A/B compare (message thread): the processing setup not playing now, and which one is playing.
    std::unique_ptr<juce::XmlElement> processingOther;
    bool processingIsB = false;
    int colour = 0;                     // tape colour index (Theme::tapeColours)
    int icon = 0;                       // name plate icon (StripIcons), 0 = none
    int viewMask = -1;                  // StripView's folded / hidden parts and width, -1 = not set yet (message thread)
    juce::String sourceDeviceName;      // for SourceType::Device
    juce::String loopbackId, loopbackName;   // for SourceType::Loopback (endpoint ID, friendly name)
    juce::String appOutputDeviceId;     // where the captured app's own output goes ("" = leave it)
    juce::String appOutputDeviceName;
    bool appOutputAutoAssigned = false; // true when OpenMix auto-picked an unused virtual cable

    std::atomic<int> sourceType { (int) SourceType::Main };

    // Latency compensation. The strip reports its latency (plugins incl. bypassed ones, plus
    // noise removal); the engine delays every strip to match the slowest.
    std::atomic<int> latencySamples { 0 };
    std::atomic<int> alignDelay { 0 };
    std::atomic<int> sourceDelaySamples { 0 };   // device/app source sync buffer (audio thread writes)
    // Sync delay: extra delay to line this strip up with video (e.g. a camera that runs late).
    static constexpr float maxSyncDelayMs = 1000.0f;
    std::atomic<float> syncDelayMs { 0.0f };

    // Direct monitoring: the monitor bus hears this strip straight after its input gain (no noise
    // removal, processing, plugins or alignment, so no added delay), still following its mute and
    // fader. Every other bus gets the processed sound.
    std::atomic<bool> directMonitor { false };

    // AEC belongs to the mic / speaker wiring, separate from sound presets.
    std::atomic<int> echoBus { -1 }, echoStrength { 100 };
    enum EchoStatus : int { Waiting = -1, SelfRoute = -2, NeedMono = -3, NoSpeaker = -4, NoMic = -5 };
    std::atomic<int> echoStatus { Waiting }; // non-negative = estimated acoustic delay in ms
    int activeEchoBus = -1;                  // audio thread only
    omx::AcousticEcho echo;
    void selectEchoBus (int busOrStatus) noexcept;

    // Automix (gain sharing between open mics, see omx::Automixer): the engine sets
    // automixTarget each block from every member's automixLevel (mean square before ducking).
    std::atomic<bool>  automix { false };
    std::atomic<float> automixTarget { 1.0f };
    std::atomic<float> automixLevel { 0.0f };

    // Link group (message thread / UI): 0 = none, 1-4. Strips in the same group move their
    // faders together (keeping their balance) and mute together.
    std::atomic<int> linkGroup { 0 };
    static constexpr int numLinkGroups = 4;
    // Off: the voice pad is bypassed on this strip (and its button hidden).
    std::atomic<bool> padEnabled { true };
    ControlLocks controls;
    bool editLocked (int bits) const noexcept { return locked.load() || controls.has (bits); }
    std::atomic<bool> locked { false };   // the desk and the phone can't change it (unlock from its menu); hotkeys and scenes still can
    // The group fader (DCA) offset for this strip, added to faderDb; the engine sets it each block.
    std::atomic<float> groupDb { 0.0f };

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

    // Strip pan: Balance (single knob, synced with Voice Pad Pan X) or Dual / Stereo Pan
    // (independent L and R channel positions across the stereo field, GP Mix-Lite style).
    enum PanMode : int { PanBalance = 0, PanDual = 1 };
    enum PanLaw  : int { PanLaw3dB = 0, PanLaw45dB = 1, PanLaw6dB = 2 };
    std::atomic<int>   panMode { PanDual };
    std::atomic<int>   panLaw  { PanLaw3dB };
    std::atomic<float> panL    { -1.0f };
    std::atomic<float> panR    {  1.0f };

    // Session policy, independent of scenes, presets and mix history. One bit per bus slot.
    std::atomic<unsigned> protectedBuses { 0 };
    bool protects (int b) const noexcept { return (protectedBuses.load() & (1u << b)) != 0; }
    void setSend (int b, bool on) noexcept { busOn[b].store (on && ! protects (b)); }
    std::atomic<bool>  busOn[kNumBuses] {};
    std::atomic<float> sendDb[kNumBuses] {};      // send level, 0 dB = unity
    std::atomic<float> sendPan[kNumBuses] {};     // per-send pan, -1 left .. +1 right (0 = unchanged)
    std::atomic<bool>  sendPre[kNumBuses] {};     // pre-fader send (independent of the fader)

    VoicePadParams   pad;
    ProcessingParams fx;

    // Set by the engine each block (audio thread): ducking target gain for this strip.
    std::atomic<float> duckTarget { 1.0f };

    // Metering (written by audio thread)
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    std::atomic<float> rmsL { 0.0f }, rmsR { 0.0f };   // sustained level, for the RMS meter
    std::atomic<float> sidechainLevel { 0.0f };

    // Level history graph: own peak/min holds so it never steals the panel meters' resets.
    // Audio thread holds the extreme since the last read; StripHistoryPanel exchanges them back.
    struct History
    {
        std::atomic<float> inPeak { 0.0f }, outPeak { 0.0f }, gateGain { 1.0f }, compGain { 1.0f };
    } history;
    std::atomic<bool> inputClipped { false };   // the raw source hit full scale; latched until the UI clears it
    std::atomic<float> inputPeak { -1.0f };   // raw source peak since the UI last reset it to -1; stays -1 with no source   // pre-fader peak of the last block, for ducking

private:
    static void storeMin (std::atomic<float>& meter, float value) noexcept
    {
        if (value < meter.load (std::memory_order_relaxed))
            meter.store (value, std::memory_order_relaxed);
    }

    std::vector<std::unique_ptr<AppInput>> apps;
    juce::AudioBuffer<float> appScratch;
    std::unique_ptr<ExternalSource> external;
    friend struct RecoveryHarness;
    juce::CriticalSection sourceLock;

    // One audio reader per strip. Only the control thread edits ownership.
    // Publish a complete list so an unrelated app reconnect cannot blank a strip.
    struct SourceView
    {
        struct Input { AppInput* app; ExternalSource* source; };
        std::vector<Input> inputs;
        ExternalSource* device = nullptr;
    };
    SourceView sources[2];
    std::atomic<unsigned> sourceState { 0 }; // bit 0 selects the view, bit 1 marks a read
    void publishSources();

    VoicePadProcessor padProcessor { pad };
    bool padWasEnabled = true;   // audio thread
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
    omx::VoiceCleanup cleanup;
    bool cleanupWasOn = false;
    omx::Reverb reverb;
    bool eqWasOn = false;
    bool compWasOn = false;
    bool reverbWasOn = false;
    omx::TruePeakLimiter stripLimiter;
    juce::SmoothedValue<float> limiterDriveGain;
    bool denoiseWasOn = false;
    omx::Denoiser::Model denoiseWasModel = omx::Denoiser::Model::RNNoise;

    DelayLine alignLine;                            // strip-level latency alignment
    juce::SmoothedValue<float> inGain, muteGain, faderGain, duckGain, smPanL, smPanR;
    float duckEnvGain = 1.0f, duckHoldDepth = 1.0f;
    int duckHoldCount = 0;

    double sampleRate = 48000.0;
    int silentInputSamples = 0;
    std::atomic<bool> lastOutputSilent { false };
    std::atomic<bool> lastPreOutputSilent { false };
    std::atomic<bool> quiescentFlag { false };
};
