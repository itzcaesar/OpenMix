#pragma once

#include <JuceHeader.h>
#include <mutex>
#include "engine/ChannelStrip.h"   // kNumBuses, kNumStrips
#include "dsp/Metering.h"
#include "creator/MediaDecode.h"

class Soundboard;

// Dual-deck lock-free streaming media player (audio + hardware-accelerated video) with playlists,
// Up Next queue, DJ crossfade, Auto-LUFS normalization, non-destructive trims/fades/sections,
// variable speed/pitch, per-bus routing (DMCA-safe toggle), and strip-driven Auto-Ducking.
class MediaPlayer
{
public:
    static constexpr int kPeakBuckets = 1024;
    static constexpr int maxSections = 24;

    enum RepeatMode { RepeatOff = 0, RepeatPlaylist = 1, RepeatTrack = 2 };
    enum FadeCurve  { FadeLinear = 0, FadeSCurve = 1, FadeLog = 2 };
    enum SectionAction { SectionNormal = 0, SectionAutoSkip = 1, SectionLoop = 2 };

    static constexpr juce::uint32 sectionAccents[8] {
        0xfff0a23b, 0xff5b9ef0, 0xff3ec46d, 0xffe5484d,
        0xffefb3c6, 0xfff3d36b, 0xffa7d7a0, 0xffa68ef0
    };

    struct Section
    {
        juce::String name;
        double startSec = 0.0;
        double endSec = 0.0;
        int action = SectionNormal;
        float speed = 1.0f;           // 0.25 .. 2.00 multiplier on top of track speed
        float pitchSemitones = 0.0f;  // -12 .. +12 additional offset
        float gainDb = 0.0f;          // -12 .. +12 dB
        juce::uint32 colourArgb = 0xfff0a23b;
    };

    // Everything about a track except its waveform peaks; list snapshots copy only this part.
    struct TrackInfo
    {
        juce::String id;
        juce::File file;
        bool isStreamUrl = false;
        bool allowPlaylistExpand = true;
        juce::String streamUrl;
        juce::String resolvedStreamUrl;
        juce::int64 resolvedAtMs = 0;
        juce::String thumbnailUrl;
        juce::String title, artist, album;
        double durationSec = 0.0;
        double bpm = 0.0;             // auto-detected BPM (0 = unknown / unanalysed)
        bool hasVideo = false;
        int videoWidth = 0, videoHeight = 0;
        double fps = 0.0;
        bool liked = false;
        bool missing = false;
        bool analysed = false;
        juce::int64 addedOrder = 0;

        float gainDb = 0.0f;          // -36 .. +12 dB manual clip gain
        float lufsGainDb = 0.0f;      // auto-calculated gain to match ~-14 LUFS
        double trimStartSec = 0.0;    // 0 .. durationSec
        double trimEndSec = 0.0;      // <= 0 or >= durationSec means end of file
        float fadeInMs = 0.0f;        // 0 .. 10000 ms
        float fadeOutMs = 0.0f;       // 0 .. 10000 ms
        int fadeCurve = FadeSCurve;
        float speed = 1.0f;           // 0.25 .. 2.00 x
        float pitchSemitones = 0.0f;  // -12 .. +12 st
        bool linkPitchToSpeed = false;
        double abLoopA = -1.0;        // < 0 = disabled
        double abLoopB = -1.0;
        std::array<double, 4> hotCues { -1.0, -1.0, -1.0, -1.0 };
        std::vector<Section> sections;
        juce::Image artwork;
    };

    struct Track : TrackInfo
    {
        // Cached waveform peaks (populated on background AnalysisThread). Empty in playlist/queue snapshots.
        std::vector<float> minPeaks, maxPeaks;
    };

    struct Playlist
    {
        juce::String id;
        juce::String name;
        juce::uint32 colourArgb = 0xfff0a23b;
        std::vector<juce::String> trackIds;
    };

    static constexpr const char* kAllPlaylistId      = "__all__";
    static constexpr const char* kFavoritesPlaylistId = "__fav__";
    static constexpr const char* kVideosPlaylistId    = "__video__";

    static bool isSupportedMediaFile (const juce::File&);
    static bool isSupportedStreamUrl (const juce::String& url) noexcept;
    static double effectiveTrimStart (const Track&) noexcept;
    static double effectiveTrimEnd (const Track&) noexcept;
    static double elapsedSeconds (const Track& t, double position) noexcept
    {
        return juce::jlimit (0.0, effectiveDuration (t),
            (position - effectiveTrimStart (t)) / (double) juce::jlimit (0.25f, 2.0f, t.speed));
    }
    static double effectiveDuration (const Track&) noexcept;
    static bool isTrimmed (const Track&) noexcept;

    MediaPlayer();
    ~MediaPlayer();

    // Device / audio lifecycle.
    void prepare (double sampleRate);
    bool hasActiveAudio() const noexcept;
    bool renderToBuses (float* mixL, float* mixR,
                        const std::array<float*, kNumBuses>& busL,
                        const std::array<float*, kNumBuses>& busR,
                        const std::array<float, kNumBuses>& busStartGain,
                        const std::array<float, kNumBuses>& busEndGain,
                        float duckGainStart, float duckGainEnd,
                        int numSamples) noexcept;

    // Transport (message / UI / remote thread).
    void playTrack (const juce::String& trackId, double startAtSec = -1.0);
    void togglePlayPause();
    void play();
    void pause();
    void stop();
    void next (bool userInitiated = true);
    void previous();
    void seek (double seconds);
    void setActivePlaylist (const juce::String& playlistId);

    bool isPlaying() const noexcept { return playingFlag.load (std::memory_order_acquire); }
    bool isResolvingActiveTrack() const;
    double getPositionSeconds() const noexcept { return playbackPosSec.load (std::memory_order_relaxed); }
    juce::String getActiveTrackId() const;
    std::optional<Track> getActiveTrack() const;
    juce::String getActivePlaylistId() const;
    juce::String peekNextTrackId() const;

    // Playback modes.
    void setRepeatMode (int mode);
    int getRepeatMode() const noexcept { return repeatMode.load (std::memory_order_relaxed); }
    void setShuffle (bool enabled);
    bool isShuffle() const noexcept { return shuffleEnabled.load (std::memory_order_relaxed); }

    // Library & playlists (thread-safe snapshot access).
    juce::String addFile (const juce::File&, const juce::String& playlistId = {}, int insertIndex = -1);
    juce::String addUrl (const juce::String& url, const juce::String& title = {},
                         const juce::String& playlistId = {}, int insertIndex = -1);
    int addFiles (const juce::Array<juce::File>&, const juce::String& playlistId = {}, int insertIndex = -1);
    int addFolder (const juce::File& folder, const juce::String& playlistId = {});
    void removeTrack (const juce::String& trackId);
    juce::String duplicateVirtualTrack (const juce::String& trackId, const juce::String& newTitle, double startSec, double endSec);
    int splitTrackBySections (const juce::String& trackId);

    juce::String createPlaylist (const juce::String& name);
    juce::String duplicatePlaylist (const juce::String& playlistId);
    void renamePlaylist (const juce::String& playlistId, const juce::String& newName);
    void deletePlaylist (const juce::String& playlistId, bool removeTracksFromLibrary = false);
    void addTrackToPlaylist (const juce::String& trackId, const juce::String& playlistId, int insertIndex = -1);
    void removeTrackFromPlaylist (int trackIndexInPlaylist, const juce::String& playlistId);
    void moveTrackInPlaylist (const juce::String& playlistId, int fromIndex, int toIndex);
    bool importM3U (const juce::File&, const juce::String& playlistName = {});
    bool exportM3U (const juce::File&, const juce::String& playlistId) const;

    struct PlaylistCounts { int all = 0; int favorites = 0; int videos = 0; };
    PlaylistCounts getPlaylistCounts() const;
    std::vector<Playlist> getPlaylists() const;
    std::vector<Track> getAllTracks() const;
    std::vector<Track> getTracksForPlaylist (const juce::String& playlistId, const juce::String& filter = {}) const;
    std::optional<Track> getTrack (const juce::String& trackId) const;

    // Manual queue ("Up Next").
    void enqueueTrack (const juce::String& trackId, bool playNext = false);
    void moveQueueItem (int fromIndex, int toIndex);
    void removeQueueItem (int index);
    void clearQueue();
    std::vector<juce::String> getManualQueue() const;
    std::vector<Track> getUpNextTracks (int limit = 24) const;

    // Track edits (re-sync live decoder automatically).
    void setTrackMetadata (const juce::String& trackId, const juce::String& title, const juce::String& artist);
    void setTrackLiked (const juce::String& trackId, bool liked);
    void setTrackFile (const juce::String& trackId, const juce::File& newFile);
    void setTrackTrim (const juce::String& trackId, double startSec, double endSec);
    void setTrackFades (const juce::String& trackId, float fadeInMs, float fadeOutMs, int curve);
    void setTrackGain (const juce::String& trackId, float gainDb);
    float normalizeTrack (const juce::String& trackId, float targetLufs = -14.0f);
    void setTrackSpeedPitch (const juce::String& trackId, float speed, float pitchSemitones, bool linkPitch);
    void setTrackAbLoop (const juce::String& trackId, double loopA, double loopB);
    void setTrackHotCue (const juce::String& trackId, int slotIndex, double timeSec);
    void triggerHotCue (int slotIndex);
    void setTrackSections (const juce::String& trackId, const std::vector<Section>& sections);

    // Bridge slice (<= 60 s) onto a Soundboard pad cleanly.
    bool sendSliceToSoundboard (const juce::String& trackId, double startSec, double endSec,
                                Soundboard& board, int padIndex, juce::String& error);
    // Offline bounce of trim + fades + speed/pitch + gain + auto-LUFS + sections to WAV or FLAC.
    bool exportEditedTrack (const juce::String& trackId, const juce::File& outFile, bool isFlac,
                            std::function<void (double)> progressCb,
                            std::function<void (juce::File, juce::String)> doneCb);

    enum PreviewQuality
    {
        PreviewAuto    = 0,
        PreviewLow360  = 1,
        PreviewMed480  = 2,
        PreviewHigh720 = 3,
        PreviewFull    = 4
    };

    static int maxWidthForPreview (int quality, int displayWidth, bool cinema) noexcept;
    static int maxStreamHeightForPreview (int quality) noexcept;

    // Video helper for the currently playing / active video track.
    VideoFrames& getVideoFrames() noexcept { return video; }
    const VideoFrames& getVideoFrames() const noexcept { return video; }
    void syncVideoToPlayback (bool isViewingVideo, int maxDisplayWidth, bool highPriority = false, double audioLatencySec = 0.0);

    // Session XML import/export & snapshot notification counter for UI refresh.
    void clearLibrary();
    void restoreState (std::vector<Track> tracks, std::vector<Playlist> playlists,
                       std::vector<juce::String> queue, const juce::String& activePlaylist,
                       const juce::String& activeTrack);
    juce::uint64 getChangeCounter() const noexcept { return changeCounter.load (std::memory_order_acquire); }
    std::function<void()> onStateChanged;
    std::function<void (const juce::String&)> onError;

    // Mixer & broadcast routing atomics.
    std::atomic<float> volumeDb { -6.0f };
    std::atomic<bool>  muted { false };
    std::atomic<bool>  dmcaSafe { false };     // blocks virtual B buses cleanly
    std::atomic<bool>  autoLufs { true };
    std::atomic<float> crossfadeSec { 3.0f };  // 0..12 s equal-power track crossfade
    std::atomic<int>   duckStrip { -1 };       // -1 = off, 0..kNumStrips-1 = duck under this strip
    std::atomic<float> duckDb { -12.0f };      // -24..-3 dB attenuation while strip talks
    std::atomic<bool>  busOn[kNumBuses] {};    // defaults busOn[0] = true (monitor headphones)
    std::atomic<int>   previewQuality { PreviewAuto };
    std::atomic<int>   previewHeightPx { 0 };  // 0 = auto 16:9, else user-resized stage height (72..480)
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };
    std::atomic<float> rmsL { 0.0f }, rmsR { 0.0f };

    // Live FFT bins (optional lightweight visualizer on audio-only tracks).
    static constexpr int kSpectrumBins = 24;
    float getSpectrumBin (int bin) const noexcept
    {
        return juce::isPositiveAndBelow (bin, kSpectrumBins)
            ? spectrumBins[(size_t) bin].load (std::memory_order_relaxed) : 0.0f;
    }

private:
    class DecodeThread;
    class AnalysisThread;
    struct Deck;

    std::unique_ptr<juce::AudioFormatReader> openAudioReader (const juce::File&) const;
    std::unique_ptr<juce::AudioFormatReader> openTrackReader (const Track&, bool allowNetwork = true) const;
    static std::unique_ptr<juce::AudioFormatReader> openNetworkReader (const Track&);
    void markTrackUpdated (const juce::String& trackId, bool affectsDecode = true);
    void notifyStateChanged();
    void notifyError (const juce::String& message);
    void enqueueAnalysisPriority (const juce::String& trackId);
    void enqueueAnalysisPrefetch (const juce::String& trackId);
    juce::String pickNextTrackId (bool userInitiated, bool allowRepeatTrack, bool consumeQueue = true);
    bool isPlayableLocked (const juce::String& trackId) const;
    void consumeQueuedLocked (const juce::String& trackId);
    juce::String pickPreviousTrackId();
    void rebuildShuffleOrderLocked();
    void startTransitionLocked (const juce::String& trackId, double startAtSec, bool crossfade);
    bool isWaitingStreamResolve() const;
    void advanceFromDecoder (const juce::String& trackId);
    static void loadCachedAnalysis (Track& track, const juce::File& sourceFile = {});
    static void saveCachedAnalysis (const Track& track, const juce::File& sourceFile = {});

    mutable juce::AudioFormatManager formats;
    mutable juce::CriticalSection lock;
    std::vector<Track> library;
    std::vector<Playlist> playlists;
    std::vector<juce::String> manualQueue;
    std::vector<juce::String> shuffleOrder;
    std::vector<juce::String> playHistory;
    juce::String activePlaylistId { kAllPlaylistId };
    juce::String activeTrackId;
    juce::String pendingPlayAfterResolveId;
    double pendingPlayAfterResolveStartSec = -1.0;
    juce::int64 nextAddedOrder = 1;

    std::atomic<double> outputSampleRate { 48000.0 };
    std::atomic<bool> playingFlag { false };
    std::atomic<int> repeatMode { RepeatPlaylist };
    std::atomic<bool> shuffleEnabled { false };
    std::atomic<double> playbackPosSec { 0.0 };
    std::atomic<juce::uint64> changeCounter { 0 };
    std::atomic<bool> spectrumOn { false };
    std::array<std::atomic<float>, kSpectrumBins> spectrumBins {};
    // Detached helper threads lock this and check `alive` before touching the player, so the destructor
    // (which clears it under the same lock) never races a late library update.
    struct AliveToken { std::mutex m; bool alive = true; };
    std::shared_ptr<AliveToken> aliveFlag { std::make_shared<AliveToken>() };

    std::array<std::unique_ptr<Deck>, 2> decks;
    std::atomic<int> primaryDeck { 0 };
    std::atomic<int> crossfadeDeck { -1 };
    juce::SmoothedValue<float> masterGain;
    omx::RmsMeter meterL, meterR;

    // Cross-deck & smooth play/pause transition state (audio thread only).
    float playPauseEnv = 0.0f;
    double manualXfadeProgress = 1.0;
    double manualXfadeStep = 0.0;
    bool nextAutoTriggered = false;
    juce::String preloadedNextId;

    VideoFrames video;
    juce::String videoTrackId;
    bool videoOpen = false;
    juce::int64 lastHighPriVideoSyncMs = 0;

    std::unique_ptr<DecodeThread> decoder;
    std::unique_ptr<AnalysisThread> analyzer;
};
