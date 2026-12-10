#pragma once

#include <JuceHeader.h>

// Windows Media Foundation decoding for what JUCE's own readers don't open: MP4, M4A, AAC,
// WMA, MOV, MKV, AVI, WMV and the audio of any other container Windows can play.

struct MediaMetadata
{
    juce::String title, artist, album;
    double durationSec = 0.0;
    bool hasVideo = false;
    int videoWidth = 0, videoHeight = 0;
    double fps = 0.0;
    juce::Image artwork;
};

// Probes duration, audio/video presence, frame dimensions, tags and optional embedded cover art.
bool inspectMediaFile (const juce::File& file, MediaMetadata& out, bool loadArtwork = true);

// An AudioFormatReader for the file's first audio stream (32-bit float), or nullptr.
std::unique_ptr<juce::AudioFormatReader> createMediaFoundationReader (const juce::File&);
// Same for HTTP/HTTPS direct audio streams, Icecast/Shoutcast, or HLS (.m3u8) URLs.
std::unique_ptr<juce::AudioFormatReader> createMediaFoundationUrlReader (const juce::String& url);

// Decodes the frame at a given time of a video file on its own thread, with hardware-accelerated
// Media Foundation transforms when available. Supports smooth audio-clocked playback and instant
// scrub seeks for trim/timeline preview.
class VideoFrames : private juce::Thread
{
public:
    VideoFrames();
    ~VideoFrames() override;

    bool open (const juce::File&);   // false when the file has no video stream
    void close();
    bool hasVideo() const noexcept { return reader != nullptr; }
    int getVideoWidth() const noexcept { return naturalW.load (std::memory_order_relaxed); }
    int getVideoHeight() const noexcept { return naturalH.load (std::memory_order_relaxed); }
    double getDurationSeconds() const noexcept { return durationSec.load (std::memory_order_relaxed); }

    void setMaxDisplayWidth (int px) noexcept { maxDisplayWidth.store (juce::jlimit (160, 1920, px), std::memory_order_relaxed); }
    void setTime (double seconds) noexcept { target.store (seconds, std::memory_order_relaxed); notify(); }
    void seek (double seconds) noexcept;
    juce::uint64 getFrameSequence() const noexcept { return frameSeq.load (std::memory_order_acquire); }
    juce::Image getFrame() const;

private:
    void run() override;

    struct Reader;
    static bool readGeometry (Reader&);
    std::unique_ptr<Reader> reader;
    std::atomic<double> target { 0.0 };
    std::atomic<bool> forceSeek { false };
    std::atomic<int> maxDisplayWidth { 480 };
    std::atomic<int> naturalW { 0 }, naturalH { 0 };
    std::atomic<double> durationSec { 0.0 };
    std::atomic<juce::uint64> frameSeq { 0 };
    mutable juce::CriticalSection frameLock;
    juce::Image frame;
};
