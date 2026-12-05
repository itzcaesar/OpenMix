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

    struct PadInfo
    {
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
    };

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
    bool render (float* left, float* right, int numSamples) noexcept;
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
        std::atomic<float> progress { 0.0f };   // audio -> UI
        std::atomic<float> gainLin { 1.0f };    // message -> audio (from info.volumeDb)
        std::atomic<int> mode { OneShot };      // message -> audio
        std::atomic<float> trimStartNorm { 0.0f };
        std::atomic<float> trimEndNorm   { 1.0f };
        std::atomic<float> fadeInMs      { 0.0f };
        std::atomic<float> fadeOutMs     { 0.0f };
        std::atomic<float> pitchRatio    { 1.0f };

        // Audio-thread-only playback state (never mutated from message thread)
        uint32_t audioSeenEpoch = 0;
        double playPos = 0.0;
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
