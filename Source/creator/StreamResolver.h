#pragma once

#include <JuceHeader.h>
#include <vector>

// Resolves browser webpage URLs (YouTube, YouTube Music, SoundCloud, Bandcamp, Mixcloud,
// Twitch VODs, etc.) into direct audio stream URLs, track metadata, cover art, and playlists
// via yt-dlp (auto-located or downloaded on demand to %APPDATA%\OpenMix\tools\yt-dlp.exe).
class StreamResolver
{
public:
    struct Entry
    {
        juce::String pageUrl;
        juce::String directAudioUrl;
        juce::String title;
        juce::String artist;
        juce::String album;
        juce::String thumbnailUrl;
        double durationSec = 0.0;
        bool isLive = false;
    };

    struct Result
    {
        bool ok = false;
        bool isPlaylist = false;
        juce::String playlistTitle;
        juce::String error;
        std::vector<Entry> entries;
    };

    // Fast heuristic: true for YouTube, YouTube Music, SoundCloud, Bandcamp, Mixcloud, Twitch, etc.
    static bool isWebPageUrl (const juce::String& url) noexcept;

    // True when a webpage source can contain video frames (YouTube, Twitch, Vimeo, TikTok, Bilibili...).
    static bool canHaveVideo (const juce::String& url) noexcept;

    // Local MediaCache helpers for downloaded VOD webpage tracks (fast seeking, zero HTTP drops, video+audio).
    static juce::File getStreamCacheFolder();
    static juce::String streamCacheKey (const juce::String& pageUrl);
    static juce::File findCachedAudio (const juce::String& pageUrl);
    static juce::File findCachedVideo (const juce::String& pageUrl);
    static juce::File downloadAudioToCache (const juce::String& pageUrl, juce::String& outError);
    static juce::File downloadDirectToCache (const juce::String& directUrl, const juce::String& pageUrl, juce::String& outError);
    static juce::File downloadVideoToCache (const juce::String& pageUrl, juce::String& outError, int maxHeight = 0);
    static juce::int64 getStreamCacheBytes();
    static void clearStreamCache (const juce::StringArray& keepUrls = {});
    static void pruneStreamCache (juce::int64 maxBytes = 400ll * 1024 * 1024, const juce::StringArray& keepUrls = {});

    // Locate an existing yt-dlp executable (next to OpenMix, in %APPDATA%\OpenMix\tools, or PATH).
    static juce::File findYtDlp();

    // Tests switch this on: every network call then fails after a short pretend delay (cut short when the
    // calling thread is asked to exit), so nothing is downloaded and no stream lookup outlives its player.
    static void setOffline (bool offline) noexcept;
    static bool isOffline() noexcept;

    // Return existing yt-dlp executable or download the official release binary on first use.
    static juce::File ensureYtDlp (juce::String& outError);

    // Resolve single track/video or playlist webpage URL into playable CDN stream URL(s) + metadata.
    static Result resolve (const juce::String& url, bool expandPlaylists = true);

    // Parse raw yt-dlp JSON (-j / -J) cleanly (exposed for unit testing).
    static Result parseYtDlpJson (const juce::String& jsonText, const juce::String& sourceUrl);

    // Select best Windows Media Foundation friendly audio stream URL from a parsed yt-dlp object.
    static juce::String pickBestStreamUrl (const juce::var& itemObj);

    // Parse raw yt-dlp SHA2-256SUMS manifest line for a filename (exposed for testing).
    static juce::String parseSha256ForAsset (const juce::String& shaSumsText, const juce::String& fileName);

    // Run `yt-dlp.exe -U` if present in OpenMix's tools folder.
    static bool updateYtDlp (juce::String& outError);

    // Fetch a remote thumbnail/cover image over HTTP/HTTPS (returns invalid Image on failure).
    static juce::Image fetchThumbnail (const juce::String& imageUrl);
};
