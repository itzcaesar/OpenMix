#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cstdint>

// Multitrack recording to WAV (16/24-bit PCM, 32-bit float) or lossless FLAC (16/24-bit) without
// touching disk from the audio thread: samples go into JUCE ThreadedWriter FIFOs drained on a
// dedicated background thread. Automatically splits WAV files before the ~4 GB RIFF boundary and
// monitors free disk space so drive exhaustion never corrupts recordings.
class Recorder
{
public:
    static constexpr int maxTargets = 32;
    static constexpr int64_t kStopFreeBytes = 128ll * 1024 * 1024;    // 128 MB hard safety floor
    static constexpr int64_t kWarnFreeBytes = 1024ll * 1024 * 1024;   // 1 GB low-disk warning
    static constexpr uint64_t kDefaultMaxWavBytes = 3800ull * 1024ull * 1024ull; // ~3.8 GB WAV split

    enum class Format : int { Wav = 0, Flac = 1, Mp3 = 2 };

    struct Target
    {
        juce::String name;   // stem name, e.g. "A1", "Mic", or "Mix"
        bool isBus = true;
        int index = 0;
        bool isMix = false;
    };

    Recorder();
    ~Recorder();

    // Message thread. Returns false + error if nothing could be opened or disk is critically full.
    bool start (const std::vector<Target>&, double sampleRate, juce::String& error);
    void stop();
    bool isRecording() const noexcept { return recording.load (std::memory_order_relaxed); }
    double getElapsedSeconds() const;
    // Message thread. Tab-separated point labels use recorded frames in this segment.
    bool addMarker (const juce::String& label, juce::String& error);
    int markerCount() const noexcept { return markers; }
    juce::String lostAudioReport() const;
    double getSampleRate() const noexcept { return startedAtRate; }
    juce::File getLastFolder() const { return lastFolder; }
    int getCurrentSegment() const noexcept { return currentPart; }
    static juce::File getRecordingsFolder();
    static int64_t diskSpace (const juce::File&);

    // Message thread (call ~1 Hz from UI timer while recording): checks free disk space and rolls
    // WAV stems to _part2.wav, _part3.wav... before hitting the 4 GB RIFF 32-bit size limit.
    // Returns true if `message` was populated (`stoppedOut` = true if recording had to stop).
    bool checkMaintenance (juce::String& message, bool& stoppedOut);

    // For automated tests: override the WAV rollover threshold (0 resets to kDefaultMaxWavBytes).
    void setMaxWavBytesForTesting (uint64_t maxBytes) noexcept { maxWavBytesOverride = maxBytes; }

    void setFreeBytesForTesting (int64_t bytes) noexcept { freeBytesOverride = bytes; }

    // Audio thread (real-time safe: lock-free FIFO writes, skipped while start/stop/rollover swaps).
    void writeBus (int bus, const float* left, const float* right, int numSamples) noexcept;
    void writeStrip (int strip, const float* left, const float* right, int numSamples) noexcept;
    void writeMix (const float* left, const float* right, int numSamples) noexcept;

private:
    void write (bool isBus, int index, bool isMix, const float* left, const float* right, int numSamples) noexcept;
    bool openPartWriters (int partNumber, juce::String& error);

    struct Slot
    {
        juce::String cleanStemName;
        bool isBus = true;
        int index = -1;
        bool isMix = false;
        std::atomic<uint64_t> framesInPart { 0 };
        std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;

        Slot() = default;
        Slot (Slot&& o) noexcept
            : cleanStemName (std::move (o.cleanStemName)),
              isBus (o.isBus),
              index (o.index),
              isMix (o.isMix),
              framesInPart (o.framesInPart.load (std::memory_order_relaxed)),
              writer (std::move (o.writer)) {}
        Slot& operator= (Slot&& o) noexcept
        {
            cleanStemName = std::move (o.cleanStemName);
            isBus = o.isBus;
            index = o.index;
            isMix = o.isMix;
            framesInPart.store (o.framesInPart.load (std::memory_order_relaxed), std::memory_order_relaxed);
            writer = std::move (o.writer);
            return *this;
        }
    };

    juce::TimeSliceThread diskThread { "OpenMix recorder" };
    juce::CriticalSection lock;
    std::vector<Target> activeTargets;
    std::vector<Slot> slots;
    // Mix, strips, buses. A failed try-lock must still be countable without touching slots.
    static constexpr int keyFor (bool bus, int index, bool mix) noexcept
    {
        return mix ? 0 : (bus ? maxTargets + 1 : 1) + index;
    }
    std::array<std::atomic<uint64_t>, 2 * maxTargets + 1> rejected {};
    std::atomic<bool> recording { false };
    juce::uint32 startedAtMs = 0;
    double startedAtRate = 0.0;
    Format activeFormat = Format::Wav;
    int activeBits = 24;
    int currentPart = 1, markers = 0;
    bool warnedLowDisk = false;
    int64_t availableBytes (const juce::File& folder) const;
    int64_t freeBytesOverride = -1;
    uint64_t maxWavBytesOverride = 0;
    juce::File lastFolder;
};

// Keeps the last N seconds of one bus—or isolated Mix, Strip, and Bus stems—in memory
// using a wait-free 2-slot ring with guard margin; saves WAV/FLAC without blocking audio.
class ReplayBuffer
{
public:
    struct StemTarget
    {
        enum Kind { Mix = 0, Strip = 1, Bus = 2 };
        juce::String name;
        int kind = Mix;
        int index = 0;
    };

    void prepareAfterRestart (double sampleRate);
    bool takeRestartNotice() { return restarted.exchange (false); }
    void configure (double sampleRate, double seconds, std::vector<StemTarget> multiStems = {});
    bool isEnabled() const noexcept { return enabled.load (std::memory_order_relaxed); }
    bool isMultiTrack() const noexcept { return multiTrack.load (std::memory_order_acquire); }
    double getSeconds() const noexcept { return configuredSeconds; }

    // Audio thread (100% wait-free, zero locks).
    void push (const float* left, const float* right, int numSamples) noexcept;
    void pushStrip (int strip, const float* left, const float* right, int numSamples) noexcept;
    void pushBus (int bus, const float* left, const float* right, int numSamples) noexcept;
    void pushMix (const float* left, const float* right, int numSamples) noexcept;

    // Capture the end frame on the message thread. Stream bounded chunks on a worker.
    void save (std::function<void (juce::File, juce::String)> onDone);

    std::atomic<int> sourceBus { 0 };

private:
    static constexpr int kGuardSamples = 16384;   // ~340 ms write-ahead guard so save() never tears
    static constexpr double kMaxMultiTrackSeconds = 120.0;

    struct StemRing
    {
        juce::String fileStemName;
        int kind = StemTarget::Mix;
        int index = 0;
        explicit StemRing (int capacity) : frames (std::make_unique<std::atomic<uint64_t>[]> ((size_t) capacity)), size (capacity) {}
        // Each stereo pair is published together. A slow export can detect an
        // overtake without locking the callback or reading concurrently modified floats.
        std::unique_ptr<std::atomic<uint64_t>[]> frames;
        int size;
        std::atomic<uint64_t> writingThrough { 0 }, totalWritten { 0 };
        void push (const float*, const float*, int) noexcept;
        bool read (uint64_t start, int count, juce::AudioBuffer<float>&) const noexcept;
    };

    struct RingSlot
    {
        std::vector<std::shared_ptr<StemRing>> stems;
        bool isMulti = false;
        int keepSamples = 0;
        double rate = 48000.0;
        std::atomic<int> users { 0 };   // audio-thread pushes in flight; configure() waits for 0 before rebuilding
    };

    struct SlotUse;
    std::shared_ptr<std::atomic<bool>> saving = std::make_shared<std::atomic<bool>> (false);
    void pushStem (int kind, int index, const float* left, const float* right, int numSamples) noexcept;

    juce::CriticalSection configLock;             // serializes configure() vs save() on message thread only
    std::array<RingSlot, 2> slots;
    std::atomic<int> activeSlot { -1 };
    std::vector<StemTarget> configuredStems;
    std::atomic<bool> restarted { false };
    std::atomic<double> configuredSeconds { 0.0 };
    std::atomic<bool> enabled { false };
    std::atomic<bool> multiTrack { false };
};
