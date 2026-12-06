#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <vector>

struct MyinstantsSound
{
    juce::String title;
    juce::String audioPath;
    juce::String audioUrl;
    juce::String pageUrl;
    juce::String slug;
    juce::uint32 colourArgb = 0xfff0a23b;
    bool hasColour = false;
};

// Pure HTML parser, URL builder, local cache manager, and WinHTTP/JUCE fetcher for Myinstants.
// HTML parsing and URL helpers have no network side effects so unit tests can exercise them directly.
class MyinstantsClient
{
public:
    enum class Source
    {
        Myinstants = 0,
        Wikimedia  = 1,
        Openverse  = 2
    };

    enum class Feed
    {
        Trending = 0,
        BestOfAllTime,
        Recent,
        Memes,
        Games,
        SoundEffects,
        AnimeAndManga,
        Movies,
        Music,
        Reactions,
        Pranks,
        Viral,
        TikTokTrends
    };

    struct FeedInfo
    {
        Feed feed;
        const char* label;
        const char* path;
    };

    static const std::vector<FeedInfo>& getFeeds();
    static juce::String buildFeedUrl (Feed feed, int page = 1);
    static juce::String buildFeedUrl (Source source, Feed feed, int page = 1);
    static juce::String buildSearchUrl (const juce::String& query, int page = 1);
    static juce::String buildSearchUrl (Source source, const juce::String& query, int page = 1);
    static juce::String resolveInputUrl (const juce::String& input, int page, bool& isDirectAudio);
    static juce::String resolveInputUrl (Source source, const juce::String& input, int page, bool& isDirectAudio);
    static juce::String resolveRedirectUrl (const juce::String& currentUrl, const juce::String& locationHeader);

    // Pure HTML & JSON parsing (tested offline).
    static juce::String decodeHtmlEntities (const juce::String& text);
    static std::vector<MyinstantsSound> parsePageHtml (const juce::String& html,
                                                       const juce::String& baseUrl = "https://www.myinstants.com",
                                                       const juce::String& sourcePageUrl = {});
    static std::vector<MyinstantsSound> parseWikimediaJson (const juce::String& json);
    static std::vector<MyinstantsSound> parseOpenverseJson (const juce::String& json);
    static MyinstantsSound makeDirectSound (const juce::String& audioUrl, const juce::String& titleOverride = {});

    // Local cache (%APPDATA%\OpenMix\SoundboardCache).
    static juce::File getDefaultCacheFolder();
    static juce::File cacheFileFor (const MyinstantsSound& sound, const juce::File& cacheDir);
    static std::vector<MyinstantsSound> listCachedSounds (const juce::File& cacheDir);
    static void rememberCachedMetadata (const MyinstantsSound& sound, const juce::File& localFile, const juce::File& cacheDir);

    // Blocking network operations (call from a background thread, never the message or audio thread).
    static bool fetchSoundsFromUrl (const juce::String& url,
                                    std::vector<MyinstantsSound>& outSounds,
                                    juce::String& outError,
                                    std::atomic<bool>* cancelFlag = nullptr,
                                    int* outHttpStatus = nullptr);

    static bool downloadSound (const MyinstantsSound& sound,
                               const juce::File& cacheDir,
                               juce::File& outFile,
                               juce::String& outError,
                               std::atomic<bool>* cancelFlag = nullptr);
};
