#pragma once

// Real-time monophonic vocal pitch correction and auto-tune DSP.
//
// Pipeline:
//  - O(N log N) FFT-accelerated YIN (de Cheveigné & Kawahara, 2002) with CMNDF
//    thresholding, parabolic lag interpolation, 3-frame median outlier rejection,
//    and high-frequency noise gating (preserves unvoiced sibilants cleanly)
//  - Note hysteresis + time-domain retune slewing + sustained-note Humanizer
//  - Epoch-tracked (glottal pitch-mark) Normalized TD-PSOLA synthesis with
//    4-point Catmull-Rom interpolation, anti-aliased resampling, and
//    per-sample smooth voiced/unvoiced dry-wet crossfading
//
// Licensed under GNU AGPLv3 as part of OpenMix.

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace omx
{
    enum class ScaleType : int
    {
        Chromatic = 0,
        Major,
        NaturalMinor,
        HarmonicMinor,
        PentatonicMajor,
        PentatonicMinor,
        Blues,
        Dorian,
        Custom
    };

    inline constexpr const char* kScaleNames[] {
        "Chromatic", "Major", "Natural Minor", "Harmonic Minor",
        "Pentatonic Major", "Pentatonic Minor", "Blues", "Dorian", "Custom"
    };

    inline constexpr const char* kNoteNames[] {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };

    // Note mask is C-based: index 0 = C, 1 = C#, ..., 9 = A, 10 = A#, 11 = B.
    std::array<bool, 12> notesForScale (int rootKeyC0, ScaleType scale) noexcept;

    struct PitchCorrectionSettings
    {
        int   rootKeyC0 = 0;                   // 0 = C .. 11 = B (used for Robot fixed note & preset helper)
        std::array<int, 12> noteMask {         // 1 = snap, -1 = out of scale (0 = C .. 11 = B)
            1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1
        };
        float retuneSpeedMs = 20.0f;           // 0..400 ms (0 = hard T-Pain snap)
        float amount = 1.0f;                   // 0..1 correction strength
        float humanize = 0.25f;                // 0..1 relaxes hold on sustained notes
        bool  formantPreserve = true;          // preserve vocal timbre when shifting
        float formantShiftSemitones = 0.0f;    // -12..+12 st independent timbre shift
        float transposeSemitones = 0.0f;       // -12..+12 st pitch shift
        float vibratoDepth = 0.0f;             // 0..1 LFO pitch depth
        float vibratoRateHz = 5.5f;            // 0.5..12 Hz LFO rate
        bool  robotMode = false;               // pull onto fixed root pitch
        float concertAHz = 440.0f;             // 415..465 Hz reference
        float mix = 1.0f;                      // 0..1 phase-aligned dry/wet mix
    };

    class PitchCorrector
    {
    public:
        PitchCorrector() = default;

        void prepare (double sampleRate, bool lowLatencyMode);
        void reset() noexcept;

        // Audio thread, allocation-free, zero NaN/Inf output guarantees.
        void process (float* left, float* right, int numSamples, const PitchCorrectionSettings& settings) noexcept;

        int getLatencySamples() const noexcept { return latencySamples; }
        bool isPrepared() const noexcept { return prepared; }

        // Lock-free telemetry for editor UI (MIDI note numbers: A4 = 69.0, C4 = 60.0).
        std::atomic<float> detectedMidiNote { 69.0f };
        std::atomic<float> correctedMidiNote { 69.0f };
        std::atomic<float> centsError { 0.0f };
        std::atomic<float> voicedConfidence { 0.0f };

    private:
        struct ChannelState
        {
            std::vector<float> cbAudio;
            std::vector<float> cbOut;

            void allocate (int size);
            void clear() noexcept;
        };

        void detectPitchAndUpdateTargets (int activeChannels, const PitchCorrectionSettings& settings) noexcept;
        void advanceEpochs (int activeChannels) noexcept;
        void scheduleOutputGrain (int activeChannels, bool formantPreserve) noexcept;

        double fs = 48000.0;
        bool lowLatency = true;
        bool prepared = false;

        int cbSize = 4096;
        int cbMask = 4095;
        int inLookahead = 640;
        int outLookahead = 640;
        int latencySamples = 1280;
        int yinHalf = 640;
        int fftSize = 2048;
        int hopSize = 128;
        int nMin = 16;
        int nMax = 620;

        std::unique_ptr<juce::dsp::FFT> fft;
        std::vector<float> fftBufA, fftBufB, yinDet, yinDiff, yinCmndf;
        std::vector<double> yinCumSq;

        int64_t sampleCounter = 0;
        double lastEpochPos = 0.0;
        bool epochLocked = false;
        std::array<double, 64> epochs {};
        int epochWrite = 0;
        int epochCount = 0;
        double nextOutGrainCenter = 0.0;
        std::vector<float> cbWeight;

        std::array<float, 3> pitchHist {};
        int pitchHistCount = 0;
        bool isVoiced = false;
        bool wasVoiced = false;
        int lockedTargetMidi = 69;
        bool hasLockedTarget = false;
        int robotOctave = 0;
        bool hasRobotOctave = false;

        float inPitch = 0.0f;
        float outPitch = 0.0f;
        float conf = 0.0f;
        float smoothedDeltaSemi = 0.0f;
        float sustainedEnv = 0.0f;
        float lfoPhase = 0.0f;

        double targetInPeriod = 120.0;
        double curInPeriod = 120.0;
        double targetPitchRatio = 1.0;
        double curPitchRatio = 1.0;
        double targetFormantRatio = 1.0;
        double curFormantRatio = 1.0;
        float targetWetBlend = 0.0f;
        float curWetBlend = 0.0f;

        double paramSlewCoeff = 0.01;
        float wetSlewCoeff = 0.005f;

        std::array<ChannelState, 2> channels;
    };
}
