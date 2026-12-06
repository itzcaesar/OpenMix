#include "creator/MyinstantsClient.h"

#include <algorithm>
#include <cstdint>
#include <set>

namespace
{
    constexpr const char* kBaseUrl = "https://www.myinstants.com";
    constexpr const char* kUserAgentHeaders =
        "User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
        "(KHTML, like Gecko) Chrome/130.0.0.0 Safari/537.36\r\n"
        "Accept-Language: en-US,en;q=0.9";
    // Wikimedia and Openverse require a descriptive application User-Agent (generic desktop
    // Chrome UAs are throttled with HTTP 429 by Wikimedia APIs).
    constexpr const char* kApiUserAgentHeaders =
        "User-Agent: OpenMix/0.2.34 (https://github.com/itzcaesar/OpenMix)\r\n"
        "Accept: application/json,*/*";
    constexpr juce::int64 kMaxHtmlBytes = 4 * 1024 * 1024;
    constexpr juce::int64 kMaxAudioBytes = 20 * 1024 * 1024;

    bool isApiUserAgentHost (const juce::String& url)
    {
        const auto low = url.toLowerCase();
        return low.contains ("wikimedia.org") || low.contains ("wikipedia.org") || low.contains ("openverse.org");
    }

    juce::String sourceLabelForUrl (const juce::String& url)
    {
        const auto low = url.toLowerCase();
        if (low.contains ("wikimedia.org")) return "Wikimedia Commons";
        if (low.contains ("openverse.org")) return "Openverse";
        if (low.contains ("myinstants.com")) return "Myinstants";
        const auto domain = juce::URL (url).getDomain();
        return domain.isNotEmpty() ? domain : juce::String ("Sound source");
    }

    juce::String appendPageParam (const juce::String& url, int page)
    {
        if (page <= 1 || url.containsIgnoreCase ("page="))
            return url;
        return url + (url.containsChar ('?') ? "&page=" : "?page=") + juce::String (page);
    }

    juce::String findHeaderCaseInsensitive (const juce::StringPairArray& headers, const juce::String& name)
    {
        const auto& keys = headers.getAllKeys();
        const auto& vals = headers.getAllValues();
        for (int i = 0; i < keys.size(); ++i)
            if (keys[i].equalsIgnoreCase (name))
                return vals[i].trim();
        return {};
    }

    // Resolve HTTP 3xx manually because JUCE's Windows WebInputStream rewrites root-relative
    // Location headers with query strings (e.g. "/en/trending/us/?page=2") into "%3Fpage%3D2".
    std::unique_ptr<juce::InputStream> openHttpStreamFollowingRedirects (const juce::String& initialUrl,
                                                                         int timeoutMs,
                                                                         int& outStatusCode,
                                                                         juce::String& outFinalUrl,
                                                                         std::atomic<bool>* cancelFlag)
    {
        outStatusCode = 0;
        outFinalUrl = initialUrl;
        auto currentUrl = initialUrl;

        for (int hop = 0; hop <= 5; ++hop)
        {
            if (cancelFlag != nullptr && cancelFlag->load (std::memory_order_acquire))
                return nullptr;

            int statusCode = 0;
            juce::StringPairArray responseHeaders;
            const auto opts = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                  .withConnectionTimeoutMs (timeoutMs)
                                  .withExtraHeaders (isApiUserAgentHost (currentUrl) ? kApiUserAgentHeaders : kUserAgentHeaders)
                                  .withStatusCode (&statusCode)
                                  .withResponseHeaders (&responseHeaders)
                                  .withNumRedirectsToFollow (0);

            auto stream = juce::URL (currentUrl).createInputStream (opts);
            outStatusCode = statusCode;
            outFinalUrl = currentUrl;

            const bool isRedirect = (statusCode == 301 || statusCode == 302 || statusCode == 303
                                     || statusCode == 307 || statusCode == 308);
            if (! isRedirect)
                return stream;

            const auto loc = findHeaderCaseInsensitive (responseHeaders, "Location");
            const auto nextUrl = MyinstantsClient::resolveRedirectUrl (currentUrl, loc);
            const auto nextLower = nextUrl.toLowerCase();
            if (nextUrl.isEmpty() || nextUrl == currentUrl
                || (! nextLower.startsWith ("https://") && ! nextLower.startsWith ("http://")))
                return stream;

            currentUrl = nextUrl;
        }

        return nullptr;
    }

    bool hasSupportedAudioExtension (const juce::String& urlOrPath)
    {
        const auto clean = urlOrPath.upToFirstOccurrenceOf ("?", false, false)
                                    .upToFirstOccurrenceOf ("#", false, false)
                                    .toLowerCase();
        return clean.endsWith (".mp3") || clean.endsWith (".wav") || clean.endsWith (".ogg")
            || clean.endsWith (".flac") || clean.endsWith (".aif") || clean.endsWith (".aiff");
    }

    int lastCharBefore (const juce::String& s, int beforeIndex, juce::juce_wchar c)
    {
        return s.substring (0, juce::jlimit (0, s.length(), beforeIndex)).lastIndexOfChar (c);
    }

    int lastSubstringBefore (const juce::String& s, int beforeIndex, const juce::String& needle)
    {
        return s.substring (0, juce::jlimit (0, s.length(), beforeIndex)).lastIndexOf (needle);
    }

    juce::String stripHtmlTags (const juce::String& raw)
    {
        juce::String out;
        out.preallocateBytes ((size_t) raw.getNumBytesAsUTF8());
        bool inTag = false;
        for (auto it = raw.getCharPointer(); ! it.isEmpty(); ++it)
        {
            const auto c = *it;
            if (c == '<')       inTag = true;
            else if (c == '>')  inTag = false;
            else if (! inTag)   out << juce::String::charToString (c);
        }
        return out;
    }

    juce::String extractAttr (const juce::String& tag, const juce::String& attrName)
    {
        const auto lower = tag.toLowerCase();
        const auto needle = attrName.toLowerCase() + "=";
        int pos = 0;
        while (true)
        {
            pos = lower.indexOf (pos, needle);
            if (pos < 0)
                return {};
            if (pos > 0)
            {
                const auto prev = lower[pos - 1];
                if (juce::CharacterFunctions::isLetterOrDigit (prev) || prev == '-' || prev == '_')
                {
                    pos += needle.length();
                    continue;
                }
            }
            int vStart = pos + needle.length();
            while (vStart < tag.length() && juce::CharacterFunctions::isWhitespace (tag[vStart]))
                ++vStart;
            if (vStart >= tag.length())
                return {};
            const auto quote = tag[vStart];
            if (quote == '"' || quote == '\'')
            {
                const int vEnd = tag.indexOfChar (vStart + 1, quote);
                if (vEnd > vStart)
                    return tag.substring (vStart + 1, vEnd);
                return {};
            }
            int vEnd = vStart;
            while (vEnd < tag.length() && ! juce::CharacterFunctions::isWhitespace (tag[vEnd]) && tag[vEnd] != '>')
                ++vEnd;
            return tag.substring (vStart, vEnd);
        }
    }

    juce::String extractPlayAudioPath (const juce::String& onclick)
    {
        const int playIdx = onclick.indexOfIgnoreCase ("play(");
        if (playIdx < 0)
            return {};
        int p = playIdx + 5;
        while (p < onclick.length() && juce::CharacterFunctions::isWhitespace (onclick[p]))
            ++p;
        if (p >= onclick.length())
            return {};
        const auto quote = onclick[p];
        if (quote != '\'' && quote != '"')
            return {};
        ++p;
        juce::String out;
        while (p < onclick.length())
        {
            const auto c = onclick[p];
            if (c == '\\' && p + 1 < onclick.length())
            {
                out << juce::String::charToString (onclick[p + 1]);
                p += 2;
                continue;
            }
            if (c == quote)
                return out.trim();
            out << juce::String::charToString (c);
            ++p;
        }
        return {};
    }

    bool isHexDigitChar (juce::juce_wchar c) noexcept
    {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }

    bool parseHexColourFromStyle (const juce::String& block, juce::uint32& outArgb)
    {
        const int bgIdx = block.indexOfIgnoreCase ("background-color");
        if (bgIdx < 0)
            return false;
        const int hashIdx = block.indexOfChar (bgIdx, '#');
        if (hashIdx < 0 || hashIdx - bgIdx > 32)
            return false;
        int end = hashIdx + 1;
        while (end < block.length() && isHexDigitChar (block[end]))
            ++end;
        const auto hex = block.substring (hashIdx + 1, end);
        if (hex.length() == 6)
        {
            outArgb = 0xff000000u | (juce::uint32) hex.getHexValue32();
            return true;
        }
        if (hex.length() == 3)
        {
            const auto r = (juce::uint32) juce::String::charToString (hex[0]).getHexValue32();
            const auto g = (juce::uint32) juce::String::charToString (hex[1]).getHexValue32();
            const auto b = (juce::uint32) juce::String::charToString (hex[2]).getHexValue32();
            outArgb = 0xff000000u | ((r * 17u) << 16) | ((g * 17u) << 8) | (b * 17u);
            return true;
        }
        return false;
    }

    juce::String resolveUrl (const juce::String& raw, const juce::String& baseUrl)
    {
        const auto trimmed = MyinstantsClient::decodeHtmlEntities (raw).trim();
        if (trimmed.isEmpty())
            return {};
        const auto lower = trimmed.toLowerCase();
        if (lower.startsWith ("javascript:") || lower.startsWith ("data:") || lower.startsWith ("file:"))
            return {};
        if (lower.startsWith ("https://") || lower.startsWith ("http://"))
            return trimmed;
        if (trimmed.startsWith ("//"))
            return "https:" + trimmed;

        auto cleanBase = baseUrl.trim();
        while (cleanBase.endsWithChar ('/'))
            cleanBase = cleanBase.dropLastCharacters (1);
        if (cleanBase.isEmpty())
            cleanBase = kBaseUrl;

        if (trimmed.startsWithChar ('/'))
            return cleanBase + trimmed;
        return cleanBase + "/" + trimmed;
    }

    juce::String slugFromPagePath (const juce::String& pageUrl)
    {
        auto path = pageUrl.upToFirstOccurrenceOf ("?", false, false)
                           .upToFirstOccurrenceOf ("#", false, false);
        while (path.endsWithChar ('/'))
            path = path.dropLastCharacters (1);
        const int lastSlash = path.lastIndexOfChar ('/');
        return lastSlash >= 0 ? path.substring (lastSlash + 1) : path;
    }

    juce::String sanitizeFileBase (const juce::String& raw)
    {
        juce::String out;
        bool lastDash = false;
        for (int i = 0; i < raw.length() && out.length() < 64; ++i)
        {
            const auto c = raw[i];
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                         || (c >= '0' && c <= '9') || c == '_' || c == '-';
            if (ok)
            {
                out << juce::String::charToString (c);
                lastDash = false;
            }
            else if (! lastDash && out.isNotEmpty())
            {
                out << '-';
                lastDash = true;
            }
        }
        out = out.trimCharactersAtEnd ("-_");
        return out.isNotEmpty() ? out : "sound";
    }

    std::uint32_t fnv1a32 (const juce::String& s)
    {
        std::uint32_t h = 2166136261u;
        const auto utf8 = s.toRawUTF8();
        for (size_t i = 0; utf8[i] != '\0'; ++i)
        {
            h ^= (std::uint8_t) utf8[i];
            h *= 16777619u;
        }
        return h;
    }

    juce::File metadataIndexFile (const juce::File& cacheDir)
    {
        return cacheDir.getChildFile ("index.json");
    }

    juce::var loadMetadataIndex (const juce::File& cacheDir)
    {
        const auto f = metadataIndexFile (cacheDir);
        if (! f.existsAsFile())
            return {};
        const auto parsed = juce::JSON::parse (f);
        return parsed.isObject() ? parsed : juce::var();
    }

    bool readStreamWithCancel (juce::InputStream& stream,
                               juce::OutputStream& out,
                               juce::int64 maxBytes,
                               std::atomic<bool>* cancelFlag,
                               juce::String& outError)
    {
        char buffer[16384];
        juce::int64 total = 0;
        while (! stream.isExhausted())
        {
            if (cancelFlag != nullptr && cancelFlag->load (std::memory_order_acquire))
            {
                outError = "Cancelled.";
                return false;
            }
            const int n = (int) stream.read (buffer, sizeof (buffer));
            if (n < 0)
            {
                outError = "Network read failed.";
                return false;
            }
            if (n == 0)
                break;
            total += n;
            if (total > maxBytes)
            {
                outError = "Response exceeded size limit.";
                return false;
            }
            if (! out.write (buffer, (size_t) n))
            {
                outError = "Couldn't write downloaded data.";
                return false;
            }
        }
        return true;
    }
}

const std::vector<MyinstantsClient::FeedInfo>& MyinstantsClient::getFeeds()
{
    static const std::vector<FeedInfo> feeds {
        { Feed::Trending,      "Trending (US)",     "/en/index/us/" },
        { Feed::BestOfAllTime, "Best of All Time",  "/en/best_of_all_time/us/" },
        { Feed::Recent,        "Recent",            "/en/recent/" },
        { Feed::Memes,         "Memes",             "/en/categories/memes/" },
        { Feed::Games,         "Games",             "/en/categories/games/" },
        { Feed::SoundEffects,  "Sound Effects",     "/en/categories/sound%20effects/" },
        { Feed::AnimeAndManga, "Anime & Manga",     "/en/categories/anime%20&%20manga/" },
        { Feed::Movies,        "Movies",            "/en/categories/movies/" },
        { Feed::Music,         "Music",             "/en/categories/music/" },
        { Feed::Reactions,     "Reactions",         "/en/categories/reactions/" },
        { Feed::Pranks,        "Pranks",            "/en/categories/pranks/" },
        { Feed::Viral,         "Viral",             "/en/categories/viral/" },
        { Feed::TikTokTrends,  "TikTok Trends",     "/en/categories/tiktok%20trends/" },
    };
    return feeds;
}

juce::String MyinstantsClient::buildFeedUrl (Feed feed, int page)
{
    return buildFeedUrl (Source::Myinstants, feed, page);
}

juce::String MyinstantsClient::buildFeedUrl (Source source, Feed feed, int page)
{
    if (source == Source::Wikimedia)
    {
        const char* term = "sound effect";
        switch (feed)
        {
            case Feed::Trending:      term = "sound effect"; break;
            case Feed::BestOfAllTime: term = "bell chime"; break;
            case Feed::Recent:        term = "notification"; break;
            case Feed::Memes:         term = "laugh applause"; break;
            case Feed::Games:         term = "video game"; break;
            case Feed::SoundEffects:  term = "explosion whoosh"; break;
            case Feed::AnimeAndManga: term = "synth"; break;
            case Feed::Movies:        term = "thunder rain"; break;
            case Feed::Music:         term = "piano chord"; break;
            case Feed::Reactions:     term = "drum roll"; break;
            case Feed::Pranks:        term = "horn siren"; break;
            case Feed::Viral:         term = "bird nature"; break;
            case Feed::TikTokTrends:  term = "electronic beat"; break;
        }
        return buildSearchUrl (Source::Wikimedia, term, page);
    }

    if (source == Source::Openverse)
    {
        const char* term = "sound effect";
        switch (feed)
        {
            case Feed::Trending:      term = "sound effect"; break;
            case Feed::BestOfAllTime: term = "chime bell"; break;
            case Feed::Recent:        term = "ui click"; break;
            case Feed::Memes:         term = "horn"; break;
            case Feed::Games:         term = "arcade game"; break;
            case Feed::SoundEffects:  term = "whoosh impact"; break;
            case Feed::AnimeAndManga: term = "laser"; break;
            case Feed::Movies:        term = "cinematic"; break;
            case Feed::Music:         term = "drum loop"; break;
            case Feed::Reactions:     term = "applause"; break;
            case Feed::Pranks:        term = "siren"; break;
            case Feed::Viral:         term = "comedy"; break;
            case Feed::TikTokTrends:  term = "bass drop"; break;
        }
        return buildSearchUrl (Source::Openverse, term, page);
    }

    if (feed == Feed::Trending && page > 1)
        return appendPageParam (juce::String (kBaseUrl) + "/en/trending/us/", page);

    const auto& feeds = getFeeds();
    for (const auto& f : feeds)
        if (f.feed == feed)
            return appendPageParam (juce::String (kBaseUrl) + f.path, page);
    return appendPageParam (juce::String (kBaseUrl) + "/en/index/us/", page);
}

juce::String MyinstantsClient::buildSearchUrl (const juce::String& query, int page)
{
    return buildSearchUrl (Source::Myinstants, query, page);
}

juce::String MyinstantsClient::buildSearchUrl (Source source, const juce::String& query, int page)
{
    const auto q = query.trim();
    const int p = juce::jmax (1, page);
    if (source == Source::Wikimedia)
    {
        const auto escaped = juce::URL::addEscapeChars ("filetype:audio " + q, true);
        const int offset = (p - 1) * 20;
        return "https://commons.wikimedia.org/w/api.php?action=query&generator=search&gsrnamespace=6"
               "&gsrsearch=" + escaped + "&gsrlimit=20&gsroffset=" + juce::String (offset)
             + "&prop=imageinfo&iiprop=url|mime&format=json";
    }
    if (source == Source::Openverse)
    {
        const auto escaped = juce::URL::addEscapeChars (q, true);
        // Openverse anonymous API limits page_size to <= 20 (higher values return HTTP 401).
        return "https://api.openverse.org/v1/audio/?q=" + escaped
             + "&page=" + juce::String (p) + "&page_size=20&format=json";
    }
    const auto escaped = juce::URL::addEscapeChars (q, true);
    return appendPageParam (juce::String (kBaseUrl) + "/en/search/?name=" + escaped, p);
}

juce::String MyinstantsClient::resolveRedirectUrl (const juce::String& currentUrl, const juce::String& locationHeader)
{
    const auto loc = locationHeader.trim();
    if (loc.isEmpty())
        return {};

    const auto lower = loc.toLowerCase();
    if (lower.startsWith ("https://") || lower.startsWith ("http://"))
        return loc;

    const int schemeEnd = currentUrl.indexOf ("://");
    if (schemeEnd < 0)
        return {};

    const auto scheme = currentUrl.substring (0, schemeEnd);
    if (loc.startsWith ("//"))
        return scheme + ":" + loc;

    const int authStart = schemeEnd + 3;
    const int slashPos = currentUrl.indexOfChar (authStart, '/');
    const int queryPos = currentUrl.indexOfChar (authStart, '?');
    int authEnd = currentUrl.length();
    if (slashPos >= 0) authEnd = juce::jmin (authEnd, slashPos);
    if (queryPos >= 0) authEnd = juce::jmin (authEnd, queryPos);
    const auto origin = currentUrl.substring (0, authEnd);

    if (loc.startsWithChar ('/'))
        return origin + loc;

    const auto baseNoQuery = currentUrl.upToFirstOccurrenceOf ("?", false, false);
    if (loc.startsWithChar ('?'))
        return baseNoQuery + loc;

    const int lastSlash = baseNoQuery.lastIndexOfChar ('/');
    if (lastSlash >= authEnd)
        return baseNoQuery.substring (0, lastSlash + 1) + loc;

    return origin + "/" + loc;
}

juce::String MyinstantsClient::resolveInputUrl (const juce::String& rawInput, int page, bool& isDirectAudio)
{
    return resolveInputUrl (Source::Myinstants, rawInput, page, isDirectAudio);
}

juce::String MyinstantsClient::resolveInputUrl (Source source, const juce::String& rawInput, int page, bool& isDirectAudio)
{
    isDirectAudio = false;
    auto input = rawInput.trim();
    if (input.isEmpty())
        return {};

    const auto lower = input.toLowerCase();
    const bool looksLikeDomain = lower.startsWith ("myinstants.com/") || lower.startsWith ("www.myinstants.com/");
    const bool hasScheme = lower.contains ("://");

    if (hasScheme || looksLikeDomain)
    {
        if (looksLikeDomain)
            input = "https://" + input;
        const auto normalizedLower = input.toLowerCase();
        if (! normalizedLower.startsWith ("https://") && ! normalizedLower.startsWith ("http://"))
            return {};

        input = input.upToFirstOccurrenceOf ("#", false, false);
        if (hasSupportedAudioExtension (input))
        {
            isDirectAudio = true;
            return input;
        }
        return appendPageParam (input, page);
    }

    return buildSearchUrl (source, input, page);
}

juce::String MyinstantsClient::decodeHtmlEntities (const juce::String& text)
{
    if (! text.containsChar ('&'))
        return text;

    juce::String out;
    out.preallocateBytes ((size_t) text.getNumBytesAsUTF8());

    int i = 0;
    while (i < text.length())
    {
        if (text[i] == '&')
        {
            const int semi = text.indexOfChar (i + 1, ';');
            if (semi > i + 1 && semi - i <= 12)
            {
                const auto ent = text.substring (i + 1, semi);
                if      (ent == "amp")                  { out << "&";  i = semi + 1; continue; }
                else if (ent == "lt")                   { out << "<";  i = semi + 1; continue; }
                else if (ent == "gt")                   { out << ">";  i = semi + 1; continue; }
                else if (ent == "quot")                 { out << "\""; i = semi + 1; continue; }
                else if (ent == "apos" || ent == "#39") { out << "'";  i = semi + 1; continue; }
                else if (ent == "nbsp")                 { out << " ";  i = semi + 1; continue; }
                else if (ent.startsWith ("#x") || ent.startsWith ("#X"))
                {
                    const int cp = ent.substring (2).getHexValue32();
                    if (cp > 0 && cp <= 0x10ffff)
                    {
                        out << juce::String::charToString ((juce::juce_wchar) cp);
                        i = semi + 1;
                        continue;
                    }
                }
                else if (ent.startsWithChar ('#'))
                {
                    const int cp = ent.substring (1).getIntValue();
                    if (cp > 0 && cp <= 0x10ffff)
                    {
                        out << juce::String::charToString ((juce::juce_wchar) cp);
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        out << juce::String::charToString (text[i]);
        ++i;
    }
    return out;
}

MyinstantsSound MyinstantsClient::makeDirectSound (const juce::String& audioUrl, const juce::String& titleOverride)
{
    MyinstantsSound s;
    s.audioUrl = audioUrl.trim();
    s.audioPath = juce::URL (s.audioUrl).getSubPath();
    auto filePart = s.audioUrl.upToFirstOccurrenceOf ("?", false, false)
                              .fromLastOccurrenceOf ("/", false, false);
    filePart = filePart.upToLastOccurrenceOf (".", false, false);
    filePart = juce::URL::removeEscapeChars (filePart).replaceCharacter ('-', ' ').replaceCharacter ('_', ' ').trim();
    s.title = titleOverride.isNotEmpty() ? titleOverride : (filePart.isNotEmpty() ? filePart : "Sound");
    s.slug = sanitizeFileBase (filePart);
    return s;
}

std::vector<MyinstantsSound> MyinstantsClient::parsePageHtml (const juce::String& html,
                                                              const juce::String& baseUrl,
                                                              const juce::String& sourcePageUrl)
{
    std::vector<MyinstantsSound> results;
    std::set<juce::String> seenAudioUrls;

    // 1) Single-instant hero button (when user opens/pastes an /en/instant/<slug>/ URL).
    {
        const int btnIdx = html.indexOf ("instant-page-button-element");
        if (btnIdx >= 0)
        {
            const int tagStart = lastCharBefore (html, btnIdx, '<');
            const int tagEnd = html.indexOfChar (btnIdx, '>');
            if (tagStart >= 0 && tagEnd > tagStart)
            {
                const auto btnTag = html.substring (tagStart, tagEnd + 1);
                auto audioPath = extractAttr (btnTag, "data-url");
                if (audioPath.isEmpty())
                    audioPath = extractPlayAudioPath (extractAttr (btnTag, "onclick"));
                const auto audioUrl = resolveUrl (audioPath, baseUrl);
                if (audioUrl.isNotEmpty())
                {
                    MyinstantsSound hero;
                    hero.audioPath = audioPath;
                    hero.audioUrl = audioUrl;
                    hero.pageUrl = sourcePageUrl;
                    hero.slug = slugFromPagePath (sourcePageUrl);

                    const int titleIdx = html.indexOf ("instant-page-title");
                    if (titleIdx >= 0)
                    {
                        const int gt = html.indexOfChar (titleIdx, '>');
                        const int lt = gt >= 0 ? html.indexOf (gt, "</h1>") : -1;
                        if (gt >= 0 && lt > gt)
                            hero.title = decodeHtmlEntities (stripHtmlTags (html.substring (gt + 1, lt))).trim();
                    }
                    if (hero.title.isEmpty())
                        hero.title = decodeHtmlEntities (extractAttr (btnTag, "title")).trim();
                    if (hero.title.isEmpty())
                        hero.title = makeDirectSound (audioUrl).title;

                    const int bgIdx = juce::jmax (0, btnIdx - 300);
                    hero.hasColour = parseHexColourFromStyle (html.substring (bgIdx, btnIdx), hero.colourArgb);
                    seenAudioUrls.insert (hero.audioUrl);
                    results.push_back (std::move (hero));
                }
            }
        }
    }

    // 2) Standard <div class="instant"> cards (search, trending, categories, user soundboards).
    int searchFrom = 0;
    while (true)
    {
        int cardStart = html.indexOf (searchFrom, "<div class=\"instant\"");
        if (cardStart < 0)
            cardStart = html.indexOf (searchFrom, "<div class='instant'");
        if (cardStart < 0)
            break;

        int nextCard = html.indexOf (cardStart + 20, "<div class=\"instant\"");
        const int nextSingleQuote = html.indexOf (cardStart + 20, "<div class='instant'");
        if (nextCard < 0 || (nextSingleQuote >= 0 && nextSingleQuote < nextCard))
            nextCard = nextSingleQuote;

        const int cardEnd = nextCard >= 0 ? nextCard : juce::jmin (html.length(), cardStart + 4096);
        const auto card = html.substring (cardStart, cardEnd);
        searchFrom = cardStart + 20;

        // Find onclick="play(...)" inside the card.
        juce::String audioPath;
        int onPos = 0;
        while (audioPath.isEmpty())
        {
            const int onclickIdx = card.indexOfIgnoreCase (onPos, "onclick=");
            if (onclickIdx < 0)
                break;
            const int tagStart = lastCharBefore (card, onclickIdx, '<');
            const int tagEnd = card.indexOfChar (onclickIdx, '>');
            if (tagStart >= 0 && tagEnd > tagStart)
            {
                const auto tag = card.substring (tagStart, tagEnd + 1);
                audioPath = extractPlayAudioPath (extractAttr (tag, "onclick"));
            }
            onPos = onclickIdx + 8;
        }

        const auto audioUrl = resolveUrl (audioPath, baseUrl);
        if (audioUrl.isEmpty() || ! seenAudioUrls.insert (audioUrl).second)
            continue;

        MyinstantsSound sound;
        sound.audioPath = audioPath;
        sound.audioUrl = audioUrl;
        sound.hasColour = parseHexColourFromStyle (card, sound.colourArgb);

        // Find <a ... class="instant-link...">Title</a>.
        const int linkMarker = card.indexOf ("instant-link");
        if (linkMarker >= 0)
        {
            const int aStart = lastSubstringBefore (card, linkMarker, "<a");
            const int aGt = card.indexOfChar (linkMarker, '>');
            const int aEnd = aGt >= 0 ? card.indexOf (aGt, "</a>") : -1;
            if (aStart >= 0 && aGt > aStart && aEnd > aGt)
            {
                const auto aTag = card.substring (aStart, aGt + 1);
                sound.pageUrl = resolveUrl (extractAttr (aTag, "href"), baseUrl);
                sound.slug = slugFromPagePath (sound.pageUrl);
                sound.title = decodeHtmlEntities (stripHtmlTags (card.substring (aGt + 1, aEnd))).trim();
            }
        }

        if (sound.title.isEmpty())
            sound.title = makeDirectSound (audioUrl).title;
        if (sound.slug.isEmpty())
            sound.slug = makeDirectSound (audioUrl).slug;

        results.push_back (std::move (sound));
    }

    // 3) Generic HTML audio links (<audio>, <source>, <a href="...mp3|wav|ogg|flac|aiff">) for any webpage URL.
    if (results.empty())
    {
        auto tryAddLink = [&] (const juce::String& rawHref, const juce::String& labelText)
        {
            if (! hasSupportedAudioExtension (rawHref))
                return;
            const auto audioUrl = resolveUrl (rawHref, baseUrl);
            if (audioUrl.isEmpty() || ! seenAudioUrls.insert (audioUrl).second)
                return;
            auto s = makeDirectSound (audioUrl, decodeHtmlEntities (stripHtmlTags (labelText)).trim());
            s.pageUrl = sourcePageUrl;
            s.colourArgb = 0xff5b9ef0;
            s.hasColour = true;
            results.push_back (std::move (s));
        };

        int pos = 0;
        while (pos < html.length() && results.size() < 60)
        {
            const int lt = html.indexOfChar (pos, '<');
            if (lt < 0) break;
            const int gt = html.indexOfChar (lt + 1, '>');
            if (gt < 0) break;
            const auto tag = html.substring (lt, gt + 1);
            const auto tagLower = tag.toLowerCase();
            if (tagLower.startsWith ("<audio") || tagLower.startsWith ("<source"))
            {
                tryAddLink (extractAttr (tag, "src"), extractAttr (tag, "title"));
            }
            else if (tagLower.startsWith ("<a ") || tagLower.startsWith ("<a\t"))
            {
                const auto href = extractAttr (tag, "href");
                if (hasSupportedAudioExtension (href))
                {
                    const int closeA = html.indexOfIgnoreCase (gt + 1, "</a>");
                    const auto inner = (closeA > gt && closeA - gt < 256) ? html.substring (gt + 1, closeA) : juce::String();
                    tryAddLink (href, inner.isNotEmpty() ? inner : extractAttr (tag, "title"));
                }
            }
            pos = gt + 1;
        }
    }

    return results;
}

std::vector<MyinstantsSound> MyinstantsClient::parseWikimediaJson (const juce::String& jsonText)
{
    std::vector<MyinstantsSound> results;
    const auto parsed = juce::JSON::parse (jsonText);
    auto* root = parsed.getDynamicObject();
    auto* query = root != nullptr ? root->getProperty ("query").getDynamicObject() : nullptr;
    auto* pages = query != nullptr ? query->getProperty ("pages").getDynamicObject() : nullptr;
    if (pages == nullptr)
        return results;

    std::set<juce::String> seen;
    for (const auto& kv : pages->getProperties())
    {
        auto* page = kv.value.getDynamicObject();
        if (page == nullptr)
            continue;
        const auto* infoArr = page->getProperty ("imageinfo").getArray();
        if (infoArr == nullptr || infoArr->isEmpty())
            continue;
        auto* ii = (*infoArr)[0].getDynamicObject();
        if (ii == nullptr)
            continue;
        const auto url = ii->getProperty ("url").toString().trim();
        if (url.isEmpty() || ! hasSupportedAudioExtension (url) || ! seen.insert (url).second)
            continue;

        auto title = page->getProperty ("title").toString().trim();
        if (title.startsWithIgnoreCase ("File:"))
            title = title.substring (5);
        title = title.upToLastOccurrenceOf (".", false, false).replaceCharacter ('_', ' ').trim();

        auto sound = makeDirectSound (url, title);
        sound.pageUrl = "https://commons.wikimedia.org/wiki/" + juce::URL::addEscapeChars (page->getProperty ("title").toString().replaceCharacter (' ', '_'), false);
        sound.colourArgb = 0xff3ec46d;
        sound.hasColour = true;
        results.push_back (std::move (sound));
    }
    return results;
}

std::vector<MyinstantsSound> MyinstantsClient::parseOpenverseJson (const juce::String& jsonText)
{
    std::vector<MyinstantsSound> results;
    const auto parsed = juce::JSON::parse (jsonText);
    auto* root = parsed.getDynamicObject();
    const auto* arr = root != nullptr ? root->getProperty ("results").getArray() : nullptr;
    if (arr == nullptr)
        return results;

    std::set<juce::String> seen;
    for (const auto& item : *arr)
    {
        auto* obj = item.getDynamicObject();
        if (obj == nullptr)
            continue;
        auto url = obj->getProperty ("url").toString().trim();
        if (! hasSupportedAudioExtension (url))
        {
            if (const auto* alts = obj->getProperty ("alt_files").getArray())
                for (const auto& alt : *alts)
                    if (auto* ao = alt.getDynamicObject())
                        if (const auto altUrl = ao->getProperty ("url").toString().trim(); hasSupportedAudioExtension (altUrl))
                        {
                            url = altUrl;
                            break;
                        }
        }
        if (url.isEmpty() || ! hasSupportedAudioExtension (url) || ! seen.insert (url).second)
            continue;

        const auto title = obj->getProperty ("title").toString().trim();
        auto sound = makeDirectSound (url, title);
        sound.pageUrl = obj->getProperty ("foreign_landing_url").toString().trim();
        sound.colourArgb = 0xff5b9ef0;
        sound.hasColour = true;
        results.push_back (std::move (sound));
    }
    return results;
}

juce::File MyinstantsClient::getDefaultCacheFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("OpenMix")
        .getChildFile ("SoundboardCache");
}

juce::File MyinstantsClient::cacheFileFor (const MyinstantsSound& sound, const juce::File& cacheDir)
{
    const auto baseSource = sound.slug.isNotEmpty() ? sound.slug
                          : (sound.title.isNotEmpty() ? sound.title : makeDirectSound (sound.audioUrl).slug);
    const auto cleanBase = sanitizeFileBase (baseSource);
    const auto hashHex = juce::String::toHexString ((int) fnv1a32 (sound.audioUrl)).paddedLeft ('0', 8);

    auto ext = sound.audioUrl.upToFirstOccurrenceOf ("?", false, false)
                             .upToFirstOccurrenceOf ("#", false, false)
                             .fromLastOccurrenceOf (".", true, false)
                             .toLowerCase();
    if (ext != ".mp3" && ext != ".wav" && ext != ".ogg" && ext != ".flac" && ext != ".aif" && ext != ".aiff")
        ext = ".mp3";

    return cacheDir.getChildFile (cleanBase + "-" + hashHex + ext);
}

void MyinstantsClient::rememberCachedMetadata (const MyinstantsSound& sound,
                                               const juce::File& localFile,
                                               const juce::File& cacheDir)
{
    if (! cacheDir.createDirectory())
        return;

    auto root = loadMetadataIndex (cacheDir);
    if (! root.isObject())
        root = new juce::DynamicObject();

    if (auto* obj = root.getDynamicObject())
    {
        auto entry = std::make_unique<juce::DynamicObject>();
        entry->setProperty ("title", sound.title);
        entry->setProperty ("audioUrl", sound.audioUrl);
        entry->setProperty ("pageUrl", sound.pageUrl);
        entry->setProperty ("slug", sound.slug);
        if (sound.hasColour)
            entry->setProperty ("colour", (juce::int64) sound.colourArgb);
        obj->setProperty (localFile.getFileName(), juce::var (entry.release()));
        metadataIndexFile (cacheDir).replaceWithText (juce::JSON::toString (root, true));
    }
}

std::vector<MyinstantsSound> MyinstantsClient::listCachedSounds (const juce::File& cacheDir)
{
    std::vector<MyinstantsSound> out;
    if (! cacheDir.isDirectory())
        return out;

    const auto index = loadMetadataIndex (cacheDir);
    auto* indexObj = index.getDynamicObject();

    juce::Array<juce::File> files;
    cacheDir.findChildFiles (files, juce::File::findFiles, false, "*.mp3;*.wav;*.ogg;*.flac;*.aif;*.aiff");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
    {
        return a.getLastModificationTime() > b.getLastModificationTime();
    });

    for (const auto& f : files)
    {
        if (f.getSize() <= 0)
            continue;
        MyinstantsSound s;
        s.audioUrl = f.getFullPathName();
        s.audioPath = f.getFileName();
        s.slug = f.getFileNameWithoutExtension();
        s.title = s.slug.replaceCharacter ('-', ' ').replaceCharacter ('_', ' ').trim();

        if (indexObj != nullptr)
        {
            const auto entry = indexObj->getProperty (f.getFileName());
            if (auto* meta = entry.getDynamicObject())
            {
                const auto metaTitle = meta->getProperty ("title").toString().trim();
                if (metaTitle.isNotEmpty()) s.title = metaTitle;
                const auto metaUrl = meta->getProperty ("audioUrl").toString().trim();
                if (metaUrl.isNotEmpty()) s.audioUrl = metaUrl;
                s.pageUrl = meta->getProperty ("pageUrl").toString();
                s.slug = meta->getProperty ("slug").toString();
                if (meta->hasProperty ("colour"))
                {
                    s.colourArgb = (juce::uint32) (juce::int64) meta->getProperty ("colour");
                    s.hasColour = true;
                }
            }
        }
        out.push_back (std::move (s));
    }

    return out;
}

bool MyinstantsClient::fetchSoundsFromUrl (const juce::String& url,
                                           std::vector<MyinstantsSound>& outSounds,
                                           juce::String& outError,
                                           std::atomic<bool>* cancelFlag,
                                           int* outHttpStatus)
{
    outSounds.clear();
    outError.clear();
    if (outHttpStatus != nullptr)
        *outHttpStatus = 0;

    const auto lower = url.trim().toLowerCase();
    if (! lower.startsWith ("https://") && ! lower.startsWith ("http://"))
    {
        outError = "Only http:// and https:// URLs are supported.";
        return false;
    }

    int statusCode = 0;
    juce::String finalUrl = url;
    auto stream = openHttpStreamFollowingRedirects (url, 12000, statusCode, finalUrl, cancelFlag);
    if (outHttpStatus != nullptr)
        *outHttpStatus = statusCode;
    if (cancelFlag != nullptr && cancelFlag->load (std::memory_order_acquire))
    {
        outError = "Cancelled.";
        return false;
    }
    const auto srcName = sourceLabelForUrl (finalUrl.isNotEmpty() ? finalUrl : url);
    if (stream == nullptr)
    {
        outError = statusCode == 403 || statusCode == 429
                 ? srcName + " temporarily limited the request (HTTP " + juce::String (statusCode) + ")."
                 : (statusCode != 0
                    ? srcName + " returned HTTP " + juce::String (statusCode) + "."
                    : "Couldn't connect to " + srcName + " (check your internet connection).");
        return false;
    }
    if (statusCode != 0 && statusCode != 200)
    {
        outError = srcName + " returned HTTP " + juce::String (statusCode) + ".";
        return false;
    }

    juce::MemoryOutputStream mem;
    if (! readStreamWithCancel (*stream, mem, kMaxHtmlBytes, cancelFlag, outError))
        return false;

    const auto body = mem.toString();
    if (body.contains ("cf-browser-verification") || body.contains ("Just a moment..."))
    {
        outError = "Source returned an anti-bot challenge page instead of sound listings.";
        return false;
    }

    const auto lowerFinal = finalUrl.toLowerCase();
    if (body.trimStart().startsWithChar ('{'))
    {
        if (lowerFinal.contains ("wikimedia.org"))
            outSounds = parseWikimediaJson (body);
        else if (lowerFinal.contains ("openverse.org"))
            outSounds = parseOpenverseJson (body);
        else
        {
            outSounds = parseOpenverseJson (body);
            if (outSounds.empty())
                outSounds = parseWikimediaJson (body);
        }
        return true;
    }

    const int schemeEnd = finalUrl.indexOf ("://");
    int originEnd = finalUrl.length();
    if (schemeEnd >= 0)
    {
        const int slash = finalUrl.indexOfChar (schemeEnd + 3, '/');
        if (slash >= 0) originEnd = slash;
    }
    const auto origin = schemeEnd >= 0 ? finalUrl.substring (0, originEnd) : juce::String (kBaseUrl);
    outSounds = parsePageHtml (body, origin, finalUrl);
    return true;
}

bool MyinstantsClient::downloadSound (const MyinstantsSound& sound,
                                      const juce::File& cacheDir,
                                      juce::File& outFile,
                                      juce::String& outError,
                                      std::atomic<bool>* cancelFlag)
{
    outError.clear();

    // Already local (e.g. from Downloaded cache feed).
    if (juce::File::isAbsolutePath (sound.audioUrl))
    {
        const juce::File local (sound.audioUrl);
        if (local.existsAsFile() && local.getSize() > 128)
        {
            outFile = local;
            return true;
        }
    }

    if (! cacheDir.createDirectory())
    {
        outError = "Couldn't create cache folder: " + cacheDir.getFullPathName();
        return false;
    }

    const auto target = cacheFileFor (sound, cacheDir);
    if (target.existsAsFile() && target.getSize() > 128)
    {
        outFile = target;
        rememberCachedMetadata (sound, target, cacheDir);
        return true;
    }

    const auto lower = sound.audioUrl.trim().toLowerCase();
    if (! lower.startsWith ("https://") && ! lower.startsWith ("http://"))
    {
        outError = "Invalid audio URL.";
        return false;
    }

    int statusCode = 0;
    juce::String finalAudioUrl;
    auto stream = openHttpStreamFollowingRedirects (sound.audioUrl, 15000, statusCode, finalAudioUrl, cancelFlag);
    if (cancelFlag != nullptr && cancelFlag->load (std::memory_order_acquire))
    {
        outError = "Cancelled.";
        return false;
    }
    if (stream == nullptr || (statusCode != 0 && statusCode != 200))
    {
        outError = "Couldn't download " + sound.title
                 + (statusCode != 0 ? " (HTTP " + juce::String (statusCode) + ")." : ".");
        return false;
    }

    const auto staging = target.getSiblingFile (target.getFileName() + ".downloading");
    staging.deleteFile();
    {
        juce::FileOutputStream fos (staging);
        if (! fos.openedOk())
        {
            outError = "Couldn't write " + staging.getFullPathName();
            return false;
        }
        if (! readStreamWithCancel (*stream, fos, kMaxAudioBytes, cancelFlag, outError))
        {
            staging.deleteFile();
            return false;
        }
        fos.flush();
    }

    if (staging.getSize() <= 128)
    {
        staging.deleteFile();
        outError = "Downloaded file for " + sound.title + " was empty or invalid.";
        return false;
    }

    if (! staging.moveFileTo (target))
    {
        staging.deleteFile();
        outError = "Couldn't save " + target.getFileName();
        return false;
    }

    rememberCachedMetadata (sound, target, cacheDir);
    outFile = target;
    return true;
}
