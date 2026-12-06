#pragma once

#include <JuceHeader.h>
#include "engine/ChannelStrip.h"   // kNumBuses
#include "dsp/Metering.h"

// 32 sound pads (the panel shows them in pages of 8). Files are decoded and resampled to the device rate when loaded (message
// thread) or when the sample rate changes (device thread), never on the audio thread.
// Each pad has its own volume, colour and play mode (see Mode).
class Soundboard
{
public:
    static constexpr int numPads = 40;
    static constexpr int padsPerPage = 10;   // keys 1-9 and 0
    // Pads were 8 a page before 0.2.29: where an old pad number lands now (same page, same slot).
    static int padFromEightPerPage (int i) noexcept { return i < 0 ? i : (i / 8) * padsPerPage + i % 8; }
    // The key that plays a slot (0-based): 1-9, then 0.
    static int keyForSlot (int slot) noexcept { return slot == 9 ? '0' : '1' + slot; }
    static constexpr double maxSeconds = 60.0;

    // What a press does.
    enum Mode
    {
        OneShot = 0,   // play once; press again to stop
        Restart = 1,   // play once; press again to start over
        Loop    = 2,   // play over and over; press again to stop
        Hold    = 3    // play while the pad (or its key) is held
    };
    static constexpr int numModes = 4;
    static constexpr int maxRegions = 16;

    struct PadInfo
    {
        struct Region
        {
            double startSec = 0.0;
            double endSec = 0.0;
            float speed = 1.0f;           // 0.25 .. 4.00 x multiplier
            float pitchSemitones = 0.0f;  // -12 .. +12 semitone offset
        };

        juce::String name, file;
        double seconds = 0.0;
        float volumeDb = 0.0f;
        int mode = OneShot;
        int colour = -1;            // index into the panel's palette; -1 = by position
        double trimStartSec = 0.0;  // 0 .. seconds
        double trimEndSec = 0.0;    // <= 0 or >= seconds means play to end
        float fadeInMs = 0.0f;      // 0 .. 2000 ms
        float fadeOutMs = 0.0f;     // 0 .. 2000 ms
        float pitchSemitones = 0.0f;// -12 .. +12 semitones
        float speed = 1.0f;         // 0.25 .. 2.00 x playback speed
        bool reversed = false;
        bool customBuses = false;
        uint32_t busMask = 0;       // per-pad bus bits (0..kNumBuses-1) when customBuses is true
        int duckTarget = -1;        // -1 = off, -2 = all non-talkback strips, 0..kNumStrips-1 = one strip
        float duckDb = -12.0f;      // -24 .. -3 dB strip attenuation while playing
        std::vector<Region> regions;
    };

    static constexpr juce::uint32 padAccents[8] {
        0xfff0a23b, 0xffe5484d, 0xff3ec46d, 0xff5b9ef0,
        0xffefb3c6, 0xfff3d36b, 0xffa7d7a0, 0xff8f8f9a
    };
    static juce::uint32 padAccentArgb (int padIndex, int colourChoice) noexcept
    {
        const int ci = colourChoice >= 0 ? (colourChoice % 8) : (juce::jmax (0, padIndex) % 8);
        return padAccents[(size_t) ci];
    }

    static double trimmedSeconds (const PadInfo& info) noexcept
    {
        if (info.seconds <= 0.0)
            return 0.0;
        const double s0 = juce::jlimit (0.0, info.seconds * 0.99, info.trimStartSec);
        const double s1 = (info.trimEndSec <= 0.0 || info.trimEndSec > info.seconds)
                            ? info.seconds
                            : juce::jlimit (s0 + juce::jmin (0.01, info.seconds * 0.01), info.seconds, info.trimEndSec);
        return std::max (0.0, s1 - s0);
    }

    static bool isTrimmed (const PadInfo& info) noexcept
    {
        return info.seconds > 0.0 && (info.trimStartSec > 0.01
               || (info.trimEndSec > 0.0 && info.trimEndSec < info.seconds - 0.01));
    }

    static double effectiveSeconds (const PadInfo& info) noexcept;

    Soundboard();

    // Message thread.
    bool loadPad (int pad, const juce::File&, juce::String& error);
    void clearPad (int pad);
    void renamePad (int pad, const juce::String& name);
    PadInfo getPadInfo (int pad) const;
    void setPadVolume (int pad, float db);
    void setPadMode (int pad, int mode);
    void setPadColour (int pad, int colour);
    void setPadTrim (int pad, double startSec, double endSec);
    void setPadFades (int pad, float fadeInMs, float fadeOutMs);
    void setPadPitch (int pad, float semitones);
    void setPadSpeed (int pad, float speed);
    void setPadReversed (int pad, bool reversed);
    void setPadRegions (int pad, const std::vector<PadInfo::Region>& regions);
    void setPadBuses (int pad, bool custom, uint32_t busMask);
    void setPadDuck (int pad, int target, float duckDb);
    float normalizePad (int pad, float targetDbfs = -0.5f);   // returns new volumeDb
    bool getWaveformPeaks (int pad, std::vector<float>& minPeaks, std::vector<float>& maxPeaks, int numPoints) const;
    void trigger (int pad);                     // a press: what it does depends on the pad's mode
    void release (int pad);                     // the press ended (stops a Hold pad)
    void stopAll();
    bool isPlaying (int pad) const noexcept     { return pads[(size_t) pad].playingFlag.load(); }
    float getProgress (int pad) const noexcept  { return pads[(size_t) pad].progress.load(); }   // 0..1

    // Audition a sound file on the monitor bus without touching any pad.
    bool previewFile (const juce::File&, juce::String& error);
    void stopPreview();
    bool isPreviewPlaying() const noexcept      { return previewPad.playingFlag.load() || previewPad.command.load() == 1; }

    // Device thread (before audio starts).
    void prepare (double sampleRate);

    // Audio thread: adds the pads (or preview) into left/right (which the caller cleared).
    // Returns false if nothing is playing (the caller can skip the mix).
    bool hasActivePads() const noexcept;
    bool hasActivePreview() const noexcept;
    void getStripDuckGains (std::array<float, kNumStrips>& outGains, int talkStrip) const noexcept;
    bool render (float* left, float* right, int numSamples) noexcept;
    bool renderToBuses (float* mixL, float* mixR, float* scratchL, float* scratchR,
                        const std::array<float*, kNumBuses>& busL,
                        const std::array<float*, kNumBuses>& busR,
                        const std::array<float, kNumBuses>& defaultBusStartGain,
                        const std::array<float, kNumBuses>& defaultBusEndGain,
                        int numSamples) noexcept;
    bool renderPreview (float* left, float* right, int numSamples) noexcept;

    std::atomic<float> volumeDb { 0.0f };
    std::atomic<bool>  busOn[kNumBuses] {};
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    std::atomic<float> rmsL { 0.0f }, rmsR { 0.0f };

private:
    static constexpr int kClipSlots = 4;

    struct Pad
    {
        PadInfo info;
        juce::AudioBuffer<float> original;      // as decoded (message/device threads only)
        double originalRate = 0.0;

        // Wait-free 4-slot clip ring published from message/device thread to audio thread.
        std::array<juce::AudioBuffer<float>, kClipSlots> clipSlots;
        int nextWriteSlot = 0;
        std::atomic<int> activeSlot { -1 };
        std::atomic<uint32_t> clipEpoch { 0 };

        std::atomic<int> command { 0 };         // 1 = start, 2 = stop (message -> audio)
        std::atomic<bool> playingFlag { false };// audio -> UI
        std::atomic<bool> stoppingFlag { false };// true while manual 5 ms stop fade is running
        std::atomic<float> progress { 0.0f };   // audio -> UI
        std::atomic<float> gainLin { 1.0f };    // message -> audio (from info.volumeDb)
        std::atomic<int> mode { OneShot };      // message -> audio
        std::atomic<float> trimStartNorm { 0.0f };
        std::atomic<float> trimEndNorm   { 1.0f };
        std::atomic<float> fadeInMs      { 0.0f };
        std::atomic<float> fadeOutMs     { 0.0f };
        std::atomic<float> pitchRatio    { 1.0f };
        std::atomic<float> speedRatio    { 1.0f };
        std::atomic<bool>  reversed      { false };
        std::atomic<bool>  customBuses   { false };
        std::atomic<uint32_t> busMask    { 0 };
        std::atomic<int>   duckTarget    { -1 };
        std::atomic<float> duckDb        { -12.0f };

        struct AudioRegion
        {
            float startNorm = 0.0f;
            float endNorm = 0.0f;
            float speed = 1.0f;
            float pitchRatio = 1.0f;
        };
        struct RegionTable
        {
            int count = 0;
            std::array<AudioRegion, maxRegions> items {};
        };
        std::array<std::unique_ptr<RegionTable>, 2> regionTables;
        int nextRegionSlot = 0;
        std::atomic<const RegionTable*> activeRegionTable { nullptr };

        // Audio-thread-only playback state (never mutated from message thread)
        uint32_t audioSeenEpoch = 0;
        double playPos = 0.0;
        double grainPhase = 0.0;
        double smoothSpeed = 1.0;
        double smoothPitch = 1.0;
        bool playing = false;
        int fadeOut = 0;                        // samples left of a manual stop fade
    };

    void syncPadAtomics (Pad&) noexcept;
    void makePlayable (Pad&, double targetRate);
    bool decodeToPad (Pad&, const juce::File&, juce::String& error);
    bool renderPad (Pad&, float* left, float* right, int numSamples) noexcept;

    std::array<Pad, numPads> pads;
    Pad previewPad;
    mutable juce::CriticalSection metaLock;     // message vs device thread only; NEVER acquired on audio thread
    juce::AudioFormatManager formats;
    juce::SmoothedValue<float> gain;
    juce::SmoothedValue<float> previewGain;
    omx::RmsMeter rmsMeterL, rmsMeterR;
    std::atomic<double> atomicRate { 48000.0 };
    double rate = 48000.0;
};
