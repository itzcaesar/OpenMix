#include "creator/StreamResolver.h"
#include "app/AppSettings.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace
{
    juce::CriticalSection ytDlpLock;

    std::atomic<bool> offlineMode { false };

    // True when offline: waits ~300 ms first, like a slow network, so callers see a pending state.
    bool failOffline (juce::String* outError = nullptr)
    {
        if (! offlineMode.load())
            return false;
        for (int i = 0; i < 30 && ! juce::Thread::currentThreadShouldExit(); ++i)
            juce::Thread::sleep (10);
        if (outError != nullptr)
            *outError = "Network is switched off.";
        return true;
    }

    juce::File getToolsFolder()
    {
        return AppSettings::getLogFolder().getChildFile ("tools");
    }

    bool runHiddenProcess (const juce::StringArray& args, juce::String& stdOut, int timeoutMs,
                           int* outExitCode = nullptr, bool requireStdOut = true)
    {
        juce::ChildProcess proc;
        if (! proc.start (args, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
            return false;

        std::mutex killLock;
        std::condition_variable cv;
        bool finished = false;
        bool timedOut = false;

        // Also kill the child when the calling JUCE thread is asked to exit, so stopThread() never has to force-kill it.
        auto* caller = juce::Thread::getCurrentThread();
        std::thread watchdog ([&]
        {
            std::unique_lock<std::mutex> lk (killLock);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (timeoutMs);
            while (! finished)
            {
                const bool cancelled = caller != nullptr && caller->threadShouldExit();
                if (cancelled || std::chrono::steady_clock::now() >= deadline)
                {
                    timedOut = true;
                    proc.kill();   // breaks blocking pipe read immediately on stalled child process
                    break;
                }
                cv.wait_for (lk, std::chrono::milliseconds (50));
            }
        });

        stdOut = proc.readAllProcessOutput();
        proc.waitForProcessToFinish (2000);

        {
            std::lock_guard<std::mutex> lk (killLock);
            finished = true;
        }
        cv.notify_one();
        if (watchdog.joinable())
            watchdog.join();

        const int code = proc.getExitCode();
        if (outExitCode != nullptr)
            *outExitCode = code;
        return ! timedOut && code == 0 && (! requireStdOut || stdOut.trim().isNotEmpty());
    }

    // Like writeFromInputStream, but stops early (cancelled = true) when the calling thread is asked to exit.
    juce::int64 copyUnlessCancelled (juce::InputStream& in, juce::OutputStream& out, bool& cancelled)
    {
        juce::HeapBlock<char> buf (65536);
        juce::int64 total = 0;
        cancelled = false;
        for (;;)
        {
            if (juce::Thread::currentThreadShouldExit())
            {
                cancelled = true;
                break;
            }
            const int n = in.read (buf, 65536);
            if (n <= 0 || ! out.write (buf, (size_t) n))
                break;
            total += n;
        }
        return total;
    }

    juce::String summarizeYtDlpError (const juce::String& output)
    {
        const auto lines = juce::StringArray::fromLines (output);
        for (int i = lines.size() - 1; i >= 0; --i)
        {
            const auto l = lines[i].trim();
            if (l.startsWithIgnoreCase ("ERROR:"))
                return l.fromFirstOccurrenceOf ("ERROR:", false, false).trim().substring (0, 120);
        }
        return "Could not extract playable stream from link.";
    }

    juce::String extractUrlFromFormats (const juce::var& formatsVar)
    {
        const auto* arr = formatsVar.getArray();
        if (arr == nullptr)
            return {};

        juce::String bestUrl;
        int bestScore = -100000;

        for (const auto& f : *arr)
        {
            if (! f.isObject())
                continue;
            const auto u = f.getProperty ("url", "").toString().trim();
            if (! u.startsWithIgnoreCase ("http"))
                continue;

            const auto acodec = f.getProperty ("acodec", "").toString().toLowerCase();
            const auto vcodec = f.getProperty ("vcodec", "").toString().toLowerCase();
            const auto ext    = f.getProperty ("ext", "").toString().toLowerCase();
            const double abr  = (double) f.getProperty ("abr", 0.0);
            const double tbr  = (double) f.getProperty ("tbr", 0.0);

            if (acodec == "none")
                continue;   // video-only DASH stream has no audio

            int score = 0;
            if ((ext == "mp4") && vcodec.isNotEmpty() && vcodec != "none" && ! u.containsIgnoreCase (".m3u8"))
                score += 950;   // progressive muxed H.264+AAC .mp4 (e.g. YouTube fmt 18) gives audio+video in 1 file
            if (vcodec == "none" || vcodec.isEmpty()) score += 500;
            if (ext == "m4a" || ext == "aac" || ext == "mp4") score += 300;
            else if (ext == "mp3") score += 280;
            else if (ext == "wav" || ext == "flac") score += 260;
            else if (ext == "webm" || ext == "opus") score += 80;
            if (! u.containsIgnoreCase (".m3u8")) score += 60;
            score += juce::jlimit (0, 200, (int) (abr > 0.0 ? abr : tbr));

            if (score > bestScore)
            {
                bestScore = score;
                bestUrl = u;
            }
        }
        return bestUrl;
    }

    StreamResolver::Entry parseEntryObj (const juce::var& obj, const juce::String& fallbackUrl)
    {
        StreamResolver::Entry e;
        e.title = obj.getProperty ("title", "").toString().trim();
        e.artist = obj.getProperty ("artist", "").toString().trim();
        if (e.artist.isEmpty())
            e.artist = obj.getProperty ("creator", "").toString().trim();
        if (e.artist.isEmpty())
            e.artist = obj.getProperty ("uploader", "").toString().trim();
        if (e.artist.isEmpty())
            e.artist = obj.getProperty ("channel", "").toString().trim();
        e.album = obj.getProperty ("album", "").toString().trim();
        e.thumbnailUrl = obj.getProperty ("thumbnail", "").toString().trim();

        const bool isLive = (bool) obj.getProperty ("is_live", false);
        e.isLive = isLive;
        e.durationSec = isLive ? 0.0 : juce::jmax (0.0, (double) obj.getProperty ("duration", 0.0));

        auto wp = obj.getProperty ("webpage_url", "").toString().trim();
        if (wp.isEmpty())
            wp = obj.getProperty ("url", "").toString().trim();
        e.pageUrl = wp.startsWithIgnoreCase ("http") ? wp : fallbackUrl;
        e.directAudioUrl = StreamResolver::pickBestStreamUrl (obj);
        return e;
    }
}

bool StreamResolver::isWebPageUrl (const juce::String& url) noexcept
{
    const auto lower = url.trim().toLowerCase();
    if (! (lower.startsWith ("http://") || lower.startsWith ("https://")))
        return false;

    const auto pathOnly = lower.upToFirstOccurrenceOf ("?", false, false);
    static const char* const directExts[] {
        ".mp3", ".aac", ".m4a", ".wav", ".flac", ".ogg", ".opus", ".aiff", ".aif", ".wma", ".m3u", ".m3u8", ".pls"
    };
    for (const auto* ext : directExts)
        if (pathOnly.endsWith (ext))
            return false;

    static const char* const webDomains[] {
        "youtube.com/", "youtu.be/", "music.youtube.com/", "soundcloud.com/", "on.soundcloud.com/",
        "bandcamp.com/", "mixcloud.com/", "twitch.tv/", "vimeo.com/", "dailymotion.com/",
        "tiktok.com/", "kick.com/", "bilibili.com/", "nicovideo.jp/"
    };
    for (const auto* d : webDomains)
        if (lower.contains (d))
            return true;

    return false;
}

bool StreamResolver::canHaveVideo (const juce::String& url) noexcept
{
    const auto lower = url.trim().toLowerCase();
    static const char* const videoDomains[] {
        "youtube.com/", "youtu.be/", "music.youtube.com/", "twitch.tv/",
        "vimeo.com/", "dailymotion.com/", "tiktok.com/", "kick.com/", "bilibili.com/", "nicovideo.jp/"
    };
    for (const auto* d : videoDomains)
        if (lower.contains (d))
            return true;
    return false;
}

juce::File StreamResolver::getStreamCacheFolder()
{
    return AppSettings::getLogFolder().getChildFile ("MediaCache").getChildFile ("streams");
}

juce::String StreamResolver::streamCacheKey (const juce::String& pageUrl)
{
    const auto utf8 = pageUrl.trim().toUTF8();
    return juce::SHA256 (utf8.getAddress(), utf8.sizeInBytes() - 1).toHexString().toLowerCase().substring (0, 24);
}

juce::File StreamResolver::findCachedAudio (const juce::String& pageUrl)
{
    const auto clean = pageUrl.trim();
    if (clean.isEmpty())
        return {};
    const auto dir = getStreamCacheFolder();
    if (! dir.isDirectory())
        return {};
    const auto key = streamCacheKey (clean);
    static const char* const exts[] { ".m4a", ".mp3", ".mp4", ".aac", ".opus", ".webm", ".ogg", ".wav" };
    for (const auto* ext : exts)
    {
        const auto f = dir.getChildFile (key + ext);
        if (f.existsAsFile() && f.getSize() > 4096)
            return f;
    }
    return {};
}

static bool isBrokenDashMp4 (const juce::File& f)
{
    if (! f.existsAsFile() || f.getFileExtension().toLowerCase() != ".mp4" || f.getSize() < 16)
        return false;
    char hdr[16] {};
    if (auto in = f.createInputStream())
    {
        if (in->read (hdr, 12) == 12 && std::memcmp (hdr + 4, "ftyp", 4) == 0 && std::memcmp (hdr + 8, "dash", 4) == 0)
            return true;
    }
    return false;
}

static void appendYouTubeClientArgs (juce::StringArray& args, const juce::String& url)
{
    const auto lower = url.toLowerCase();
    if (lower.contains ("youtube.com") || lower.contains ("youtu.be"))
    {
        args.add ("--extractor-args");
        args.add ("youtube:player_client=android,web");
    }
}

juce::File StreamResolver::findCachedVideo (const juce::String& pageUrl)
{
    const auto clean = pageUrl.trim();
    if (clean.isEmpty())
        return {};
    const auto dir = getStreamCacheFolder();
    if (! dir.isDirectory())
        return {};
    const auto key = streamCacheKey (clean);
    static const char* const exts[] { ".mp4", ".mov", ".m4v", ".webm" };
    for (const auto* ext : exts)
    {
        auto f = dir.getChildFile (key + "_vid" + ext);
        if (f.existsAsFile())
        {
            if (isBrokenDashMp4 (f))
            {
                f.deleteFile();
                continue;
            }
            if (f.getSize() > 4096)
                return f;
        }
    }
    // Progressive muxed .mp4 downloaded as the single cached stream contains both audio and H.264 video.
    auto audMp4 = dir.getChildFile (key + ".mp4");
    if (audMp4.existsAsFile() && audMp4.getSize() > 4096 && ! isBrokenDashMp4 (audMp4))
        return audMp4;
    return {};
}

juce::int64 StreamResolver::getStreamCacheBytes()
{
    const auto dir = getStreamCacheFolder();
    if (! dir.isDirectory())
        return 0;
    juce::int64 total = 0;
    for (const auto& f : dir.findChildFiles (juce::File::findFiles, false))
        total += f.getSize();
    return total;
}

void StreamResolver::clearStreamCache (const juce::StringArray& keepUrls)
{
    pruneStreamCache (0, keepUrls);
}

void StreamResolver::pruneStreamCache (juce::int64 maxBytes, const juce::StringArray& keepUrls)
{
    const auto dir = getStreamCacheFolder();
    if (! dir.isDirectory())
        return;

    juce::StringArray keepKeys;
    for (const auto& u : keepUrls)
        if (u.trim().isNotEmpty())
            keepKeys.add (streamCacheKey (u));

    auto files = dir.findChildFiles (juce::File::findFiles, false);
    juce::int64 totalBytes = 0;
    for (const auto& f : files)
        totalBytes += f.getSize();
    if (totalBytes <= maxBytes)
        return;

    struct Item { juce::File f; juce::int64 mtime; juce::int64 size; };
    std::vector<Item> candidates;
    for (const auto& f : files)
    {
        const auto name = f.getFileNameWithoutExtension();
        const auto baseKey = name.endsWith ("_vid") ? name.dropLastCharacters (4) : name;
        if (keepKeys.contains (baseKey))
            continue;
        candidates.push_back ({ f, f.getLastModificationTime().toMilliseconds(), f.getSize() });
    }
    std::sort (candidates.begin(), candidates.end(), [] (const Item& a, const Item& b) { return a.mtime < b.mtime; });
    for (const auto& c : candidates)
    {
        if (totalBytes <= maxBytes)
            break;
        if (c.f.deleteFile())
            totalBytes -= c.size;
    }
}

juce::File StreamResolver::downloadAudioToCache (const juce::String& pageUrl, juce::String& outError)
{
    const auto clean = pageUrl.trim();
    if (clean.isEmpty())
        return {};
    if (auto existing = findCachedAudio (clean); existing.existsAsFile())
    {
        existing.setLastModificationTime (juce::Time::getCurrentTime());
        return existing;
    }

    const auto exe = ensureYtDlp (outError);
    if (! exe.existsAsFile())
        return {};

    const auto dir = getStreamCacheFolder();
    if (! dir.createDirectory())
    {
        outError = "Could not create OpenMix stream cache folder.";
        return {};
    }

    const auto key = streamCacheKey (clean);
    const auto outTmpl = dir.getChildFile (key + ".%(ext)s").getFullPathName();
    juce::String out;
    int code = -1;
    juce::StringArray args {
        exe.getFullPathName(),
        // No --no-part: yt-dlp must write to .part and rename at the end, so a timed-out or in-progress
        // download never sits under the final name that findCachedAudio() treats as complete.
        "--no-warnings", "--ignore-config", "--no-playlist",
        "-f", "18/best[vcodec^=avc1][acodec!=none][ext=mp4]/bestaudio[ext=m4a]/bestaudio[ext=mp3]/best[ext=mp4]/bestaudio/best",
        "-o", outTmpl
    };
    appendYouTubeClientArgs (args, clean);
    args.add ("--");
    args.add (clean);
    if (! runHiddenProcess (args, out, 45000, &code, false))
    {
        outError = summarizeYtDlpError (out);
        return {};
    }
    if (auto f = findCachedAudio (clean); f.existsAsFile())
    {
        f.setLastModificationTime (juce::Time::getCurrentTime());
        pruneStreamCache (400ll * 1024 * 1024, { clean });
        return f;
    }
    outError = "Cached audio stream was not created.";
    return {};
}

juce::File StreamResolver::downloadDirectToCache (const juce::String& directUrl, const juce::String& pageUrl, juce::String& outError)
{
    const auto cleanDirect = directUrl.trim();
    const auto cleanPage = pageUrl.trim();
    if (cleanDirect.isEmpty() || cleanPage.isEmpty() || cleanDirect.containsIgnoreCase (".m3u8"))
        return {};
    if (auto existing = findCachedAudio (cleanPage); existing.existsAsFile())
    {
        existing.setLastModificationTime (juce::Time::getCurrentTime());
        return existing;
    }
    if (failOffline (&outError))
        return {};

    const auto dir = getStreamCacheFolder();
    if (! dir.createDirectory())
        return {};

    auto stream = juce::URL (cleanDirect).createInputStream (
        juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs (8000)
            .withNumRedirectsToFollow (6));
    if (stream == nullptr)
        return {};

    const auto lowerUrl = cleanDirect.toLowerCase();
    const juce::String ext = lowerUrl.contains ("mime=audio%2fmp4") || lowerUrl.contains (".m4a") ? ".m4a"
                           : lowerUrl.contains (".mp3") ? ".mp3"
                           : lowerUrl.contains (".webm") ? ".webm"
                           : ".mp4";
    const auto key = streamCacheKey (cleanPage);
    const auto tmpFile = dir.getChildFile (key + ".tmp");
    const auto targetFile = dir.getChildFile (key + ext);
    tmpFile.deleteFile();

    const auto expectedBytes = stream->getTotalLength();
    juce::int64 written = 0;
    bool cancelled = false;
    {
        juce::FileOutputStream out (tmpFile);
        if (out.failedToOpen())
            return {};
        written = copyUnlessCancelled (*stream, out, cancelled);
        out.flush();
    }
    // A dropped connection ends the stream early: never cache a truncated file as complete.
    const bool truncated = cancelled || (expectedBytes > 0 && written != expectedBytes);
    if (truncated || tmpFile.getSize() <= 4096 || isBrokenDashMp4 (tmpFile) || ! tmpFile.moveFileTo (targetFile))
    {
        tmpFile.deleteFile();
        outError = "Direct stream download incomplete.";
        return {};
    }
    targetFile.setLastModificationTime (juce::Time::getCurrentTime());
    pruneStreamCache (400ll * 1024 * 1024, { cleanPage });
    return targetFile;
}

juce::File StreamResolver::downloadVideoToCache (const juce::String& pageUrl, juce::String& outError, int maxHeight)
{
    const auto clean = pageUrl.trim();
    if (clean.isEmpty() || ! canHaveVideo (clean))
        return {};
    if (auto existing = findCachedVideo (clean); existing.existsAsFile())
    {
        existing.setLastModificationTime (juce::Time::getCurrentTime());
        return existing;
    }

    const auto exe = ensureYtDlp (outError);
    if (! exe.existsAsFile())
        return {};

    const auto dir = getStreamCacheFolder();
    if (! dir.createDirectory())
        return {};

    const juce::File ffmpegExe = [&]
    {
        const auto local = getToolsFolder().getChildFile ("ffmpeg.exe");
        if (local.existsAsFile()) return local;
#ifdef _WIN32
        juce::String p;
        if (runHiddenProcess ({ "where.exe", "ffmpeg.exe" }, p, 1500))
        {
            const juce::File f (juce::StringArray::fromLines (p)[0].trim());
            if (f.existsAsFile()) return f;
        }
#endif
        return juce::File();
    }();

    const int h = maxHeight > 0 ? juce::jlimit (240, 2160, maxHeight) : 720;
    const juce::String fmt = (ffmpegExe.existsAsFile() && h != 360)
        ? ("bestvideo[height<=" + juce::String (h) + "][vcodec^=avc1][ext=mp4]+bestaudio[ext=m4a]/best[height<="
           + juce::String (h) + "][vcodec^=avc1][acodec!=none][ext=mp4]/18/best[ext=mp4]")
        : ("best[height<=" + juce::String (h) + "][vcodec^=avc1][acodec!=none][ext=mp4]/18/"
           "best[vcodec^=avc1][acodec!=none][ext=mp4]/best[ext=mp4]");

    const auto key = streamCacheKey (clean);
    const auto outTmpl = dir.getChildFile (key + "_vid.%(ext)s").getFullPathName();
    juce::String out;
    int code = -1;
    juce::StringArray args {
        exe.getFullPathName(),
        "--no-warnings", "--ignore-config", "--no-playlist",   // .part until complete, see downloadAudioToCache
        "-f", fmt,
        "-o", outTmpl
    };
    if (ffmpegExe.existsAsFile() && h != 360)
    {
        args.add ("--merge-output-format"); args.add ("mp4");
        args.add ("--ffmpeg-location");     args.add (ffmpegExe.getParentDirectory().getFullPathName());
    }
    else
    {
        appendYouTubeClientArgs (args, clean);
    }
    args.add ("--");
    args.add (clean);
    if (! runHiddenProcess (args, out, 60000, &code, false))
    {
        outError = summarizeYtDlpError (out);
        return {};
    }
    if (auto f = findCachedVideo (clean); f.existsAsFile())
    {
        f.setLastModificationTime (juce::Time::getCurrentTime());
        pruneStreamCache (400ll * 1024 * 1024, { clean });
        return f;
    }
    outError = "Cached video stream was not created.";
    return {};
}

juce::File StreamResolver::findYtDlp()
{
    static juce::CriticalSection findLock;
    static juce::File cachedExe;
    {
        const juce::ScopedLock sl (findLock);
        if (cachedExe.existsAsFile())
            return cachedExe;
    }

    auto remember = [] (const juce::File& f)
    {
        if (f.existsAsFile())
        {
            const juce::ScopedLock sl (findLock);
            cachedExe = f;
        }
        return f;
    };

    const auto appSibling = juce::File::getSpecialLocation (juce::File::currentApplicationFile)
                                .getParentDirectory().getChildFile ("yt-dlp.exe");
    if (appSibling.existsAsFile())
        return remember (appSibling);

    const auto toolExe = getToolsFolder().getChildFile ("yt-dlp.exe");
    if (toolExe.existsAsFile() && toolExe.getSize() > 100000)
        return remember (toolExe);

#ifdef _WIN32
    juce::String pathOut;
    if (runHiddenProcess ({ "where.exe", "yt-dlp.exe" }, pathOut, 2500))
    {
        const auto lines = juce::StringArray::fromLines (pathOut);
        for (const auto& l : lines)
        {
            const juce::File f (l.trim());
            if (f.existsAsFile())
                return remember (f);
        }
    }
#endif
    return {};
}

juce::String StreamResolver::parseSha256ForAsset (const juce::String& shaSumsText, const juce::String& fileName)
{
    for (const auto& raw : juce::StringArray::fromLines (shaSumsText))
    {
        const auto line = raw.trim();
        if (line.isEmpty()) continue;
        const auto parts = juce::StringArray::fromTokens (line, " \t", "");
        if (parts.size() >= 2)
        {
            const auto hash = parts[0].trim().toLowerCase();
            const auto name = parts[parts.size() - 1].trim().fromLastOccurrenceOf ("/", false, false);
            if (hash.length() == 64 && hash.containsOnly ("0123456789abcdef") && name == fileName)
                return hash;
        }
    }
    return {};
}

void StreamResolver::setOffline (bool offline) noexcept { offlineMode.store (offline); }
bool StreamResolver::isOffline() noexcept                 { return offlineMode.load(); }

juce::File StreamResolver::ensureYtDlp (juce::String& outError)
{
    if (failOffline (&outError))
        return {};
    const juce::ScopedLock sl (ytDlpLock);
    if (auto existing = findYtDlp(); existing.existsAsFile())
        return existing;

    const auto dir = getToolsFolder();
    if (! dir.createDirectory())
    {
        outError = "Could not create OpenMix tools directory.";
        return {};
    }

    // 1. Fetch official release SHA2-256SUMS manifest first so we cryptographically verify yt-dlp.exe.
    const juce::URL sumsUrl ("https://github.com/yt-dlp/yt-dlp/releases/latest/download/SHA2-256SUMS");
    auto sumsStream = sumsUrl.createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                                   .withConnectionTimeoutMs (10000)
                                                   .withNumRedirectsToFollow (8));
    if (sumsStream == nullptr)
    {
        outError = "Failed to fetch yt-dlp SHA-256 manifest from GitHub Releases.";
        return {};
    }
    const auto expectedSha = parseSha256ForAsset (sumsStream->readEntireStreamAsString(), "yt-dlp.exe");
    if (expectedSha.isEmpty())
    {
        outError = "Official yt-dlp SHA-256 entry missing in release manifest.";
        return {};
    }

    const auto tmpFile = dir.getChildFile ("yt-dlp.exe.tmp");
    const auto targetExe = dir.getChildFile ("yt-dlp.exe");
    tmpFile.deleteFile();

    const juce::URL dlUrl ("https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe");
    auto stream = dlUrl.createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                               .withConnectionTimeoutMs (15000)
                                               .withNumRedirectsToFollow (8));
    if (stream == nullptr)
    {
        outError = "Failed to download yt-dlp helper from GitHub Releases.";
        return {};
    }

    bool cancelled = false;
    {
        juce::FileOutputStream out (tmpFile);
        if (out.failedToOpen())
        {
            outError = "Failed to write yt-dlp.exe helper.";
            return {};
        }
        copyUnlessCancelled (*stream, out, cancelled);
        out.flush();
    }
    if (cancelled)
    {
        tmpFile.deleteFile();
        outError = "yt-dlp download cancelled.";
        return {};
    }

    // Verify PE signature ('MZ'), sane size, and exact SHA-256 checksum before committing.
    bool validPe = tmpFile.getSize() > 1024 * 1024;
    if (validPe)
    {
        char magic[2] {};
        if (auto in = tmpFile.createInputStream())
            validPe = in->read (magic, 2) == 2 && magic[0] == 'M' && magic[1] == 'Z';
        else
            validPe = false;
    }

    const auto actualSha = validPe ? juce::SHA256 (tmpFile).toHexString().toLowerCase() : juce::String();
    if (! validPe || actualSha != expectedSha || ! tmpFile.moveFileTo (targetExe))
    {
        tmpFile.deleteFile();
        outError = actualSha != expectedSha
            ? "Downloaded yt-dlp checksum mismatch (verification aborted)."
            : "Downloaded yt-dlp binary failed verification.";
        return {};
    }
    return targetExe;
}

bool StreamResolver::updateYtDlp (juce::String& outError)
{
    if (failOffline (&outError))
        return false;
    const juce::ScopedLock sl (ytDlpLock);
    const auto exe = getToolsFolder().getChildFile ("yt-dlp.exe");
    if (! exe.existsAsFile())
    {
        outError = "Managed yt-dlp.exe not present.";
        return false;
    }
    juce::String out;
    int code = -1;
    if (! runHiddenProcess ({ exe.getFullPathName(), "-U" }, out, 35000, &code))
    {
        outError = summarizeYtDlpError (out);
        return false;
    }
    return true;
}

juce::String StreamResolver::pickBestStreamUrl (const juce::var& itemObj)
{
    if (! itemObj.isObject())
        return {};

    // Check top-level resolved URL first if it's NOT just back-pointing to webpage_url.
    const auto webUrl = itemObj.getProperty ("webpage_url", "").toString().trim();
    const auto topUrl = itemObj.getProperty ("url", "").toString().trim();

    if (auto fmtUrl = extractUrlFromFormats (itemObj.getProperty ("formats", juce::var())); fmtUrl.isNotEmpty())
        return fmtUrl;

    if (const auto* reqDl = itemObj.getProperty ("requested_downloads", juce::var()).getArray())
    {
        for (const auto& rd : *reqDl)
        {
            if (rd.isObject())
            {
                const auto u = rd.getProperty ("url", "").toString().trim();
                if (u.startsWithIgnoreCase ("http"))
                    return u;
            }
        }
    }

    if (topUrl.startsWithIgnoreCase ("http") && topUrl != webUrl && ! isWebPageUrl (topUrl))
        return topUrl;

    return {};
}

StreamResolver::Result StreamResolver::parseYtDlpJson (const juce::String& jsonText, const juce::String& sourceUrl)
{
    Result res;
    const auto parsed = juce::JSON::parse (jsonText);
    if (! parsed.isObject())
    {
        res.error = "Invalid resolver response.";
        return res;
    }

    const auto type = parsed.getProperty ("_type", "").toString();
    const auto* entriesArr = parsed.getProperty ("entries", juce::var()).getArray();

    if (type == "playlist" && entriesArr != nullptr && entriesArr->size() > 0)
    {
        res.isPlaylist = true;
        res.playlistTitle = parsed.getProperty ("title", "").toString().trim();
        const int limit = juce::jmin (200, entriesArr->size());
        for (int i = 0; i < limit; ++i)
        {
            const auto& item = entriesArr->getReference (i);
            if (! item.isObject())
                continue;
            auto e = parseEntryObj (item, sourceUrl);
            if (e.pageUrl.isNotEmpty())
                res.entries.push_back (std::move (e));
        }
        res.ok = ! res.entries.empty();
        if (! res.ok)
            res.error = "Playlist had no playable entries.";
        return res;
    }

    auto single = parseEntryObj (parsed, sourceUrl);
    if (single.directAudioUrl.isNotEmpty())
    {
        res.entries.push_back (std::move (single));
        res.ok = true;
    }
    else
    {
        res.error = "No direct audio stream URL found.";
    }
    return res;
}

StreamResolver::Result StreamResolver::resolve (const juce::String& url, bool expandPlaylists)
{
    Result res;
    const auto cleanUrl = url.trim();
    if (! (cleanUrl.startsWithIgnoreCase ("http://") || cleanUrl.startsWithIgnoreCase ("https://")))
    {
        res.error = "Unsupported URL scheme.";
        return res;
    }

    juce::String toolErr;
    const auto exe = ensureYtDlp (toolErr);
    if (! exe.existsAsFile())
    {
        res.error = toolErr.isNotEmpty() ? toolErr : "yt-dlp not available.";
        return res;
    }

    const juce::String fmt = "18/best[vcodec^=avc1][acodec!=none][ext=mp4]/bestaudio[ext=m4a]/bestaudio[ext=mp3]/best[ext=mp4]/bestaudio/best";
    if (expandPlaylists)
    {
        juce::String flatOut;
        juce::StringArray flatArgs { exe.getFullPathName(), "--no-warnings", "--ignore-config", "--flat-playlist", "-J", "-f", fmt };
        appendYouTubeClientArgs (flatArgs, cleanUrl);
        flatArgs.add ("--");
        flatArgs.add (cleanUrl);
        if (runHiddenProcess (flatArgs, flatOut, 20000))
        {
            auto parsed = parseYtDlpJson (flatOut, cleanUrl);
            if (parsed.ok)
                return parsed;
        }
    }

    juce::String singleOut;
    juce::StringArray singleArgs { exe.getFullPathName(), "--no-warnings", "--ignore-config", "--no-playlist", "-J", "-f", fmt };
    appendYouTubeClientArgs (singleArgs, cleanUrl);
    singleArgs.add ("--");
    singleArgs.add (cleanUrl);
    int code = -1;
    if (! runHiddenProcess (singleArgs, singleOut, 25000, &code))
    {
        // One-shot self-update retry if OpenMix manages yt-dlp.exe and extraction failed (e.g. YouTube signature change).
        static std::atomic<bool> selfUpdatedOnce { false };
        juce::String updErr;
        if (! selfUpdatedOnce.exchange (true) && exe.getParentDirectory() == getToolsFolder() && updateYtDlp (updErr))
        {
            singleOut.clear();
            if (runHiddenProcess (singleArgs, singleOut, 25000, &code))
                return parseYtDlpJson (singleOut, cleanUrl);
        }
        res.error = summarizeYtDlpError (singleOut);
        return res;
    }

    return parseYtDlpJson (singleOut, cleanUrl);
}

juce::Image StreamResolver::fetchThumbnail (const juce::String& imageUrl)
{
    const auto clean = imageUrl.trim();
    if (! (clean.startsWithIgnoreCase ("http://") || clean.startsWithIgnoreCase ("https://")) || failOffline())
        return {};

    auto stream = juce::URL (clean).createInputStream (
        juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs (6000)
            .withNumRedirectsToFollow (4));
    if (stream == nullptr)
        return {};

    juce::MemoryBlock mb;
    stream->readIntoMemoryBlock (mb, 4 * 1024 * 1024);
    if (mb.getSize() == 0)
        return {};
    return juce::ImageFileFormat::loadFrom (mb.getData(), mb.getSize());
}
