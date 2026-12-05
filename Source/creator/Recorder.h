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
    double getSampleRate() const noexcept { return startedAtRate; }
    juce::File getLastFolder() const { return lastFolder; }
    int getCurrentSegment() const noexcept { return currentPart; }
    static juce::File getRecordingsFolder();

    // Message thread (call ~1 Hz from UI timer while recording): checks free disk space and rolls
    // WAV stems to _part2.wav, _part3.wav... before hitting the 4 GB RIFF 32-bit size limit.
    // Returns true if `message` was populated (`stoppedOut` = true if recording had to stop).
    bool checkMaintenance (juce::String& message, bool& stoppedOut);

    // For automated tests: override the WAV rollover threshold (0 resets to kDefaultMaxWavBytes).
    void setMaxWavBytesForTesting (uint64_t maxBytes) noexcept { maxWavBytesOverride = maxBytes; }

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
    std::atomic<bool> recording { false };
    juce::uint32 startedAtMs = 0;
    double startedAtRate = 0.0;
    Format activeFormat = Format::Wav;
    int activeBits = 24;
    int currentPart = 1;
    bool warnedLowDisk = false;
    uint64_t maxWavBytesOverride = 0;
    juce::File lastFolder;
};

// Keeps the last N seconds of one bus in memory using a wait-free 2-slot ring with guard margin;
// saves it as WAV or FLAC on request without ever blocking or dropping audio on the audio thread.
class ReplayBuffer
{
public:
    void configure (double sampleRate, double seconds);
    bool isEnabled() const noexcept { return enabled.load (std::memory_order_relaxed); }
    double getSeconds() const noexcept { return configuredSeconds; }

    // Audio thread (100% wait-free, zero locks).
    void push (const float* left, const float* right, int numSamples) noexcept;

    // Message thread: snapshots the active ring and writes it on a background thread.
    void save (std::function<void (juce::File, juce::String)> onDone);

    std::atomic<int> sourceBus { 0 };

private:
    static constexpr int kGuardSamples = 16384;   // ~340 ms write-ahead guard so save() never tears

    struct RingSlot
    {
        juce::AudioBuffer<float> ring;
        std::atomic<uint64_t> totalWritten { 0 };
        int keepSamples = 0;
        double rate = 48000.0;
    };

    juce::CriticalSection configLock;             // serializes configure() vs save() on message thread only
    std::array<RingSlot, 2> slots;
    std::atomic<int> activeSlot { -1 };
    double configuredSeconds = 0.0;
    std::atomic<bool> enabled { false };
};
