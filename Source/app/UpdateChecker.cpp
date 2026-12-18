#include "app/UpdateChecker.h"
#include <array>
#include <optional>

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

namespace
{
    bool hasMagic (const juce::File& file, const char a, const char b)
    {
        juce::FileInputStream in (file);
        if (! in.openedOk())
            return false;
        char hdr[2] {};
        return in.read (hdr, 2) == 2 && hdr[0] == a && hdr[1] == b;
    }

    juce::String formatMegabytes (juce::int64 bytes)
    {
        return juce::String ((double) bytes / (1024.0 * 1024.0), 1) + " MB";
    }
}

UpdateChecker::UpdateChecker() : juce::Thread ("OpenMix update check") {}

UpdateChecker::~UpdateChecker()
{
    alive->store (false);
    stopThread (10000);
}

void UpdateChecker::checkInBackground (bool manual)
{
    manualRequest.store (manual || manualRequest.load());
    if (! isThreadRunning())
        startThread (juce::Thread::Priority::low);
}

bool UpdateChecker::isNewer (const juce::String& candidate, const juce::String& current)
{
    using Version = std::array<int, 3>;
    const auto parse = [] (juce::String text) -> std::optional<Version>
    {
        text = text.trim();
        if (text.startsWithIgnoreCase ("v")) text = text.substring (1);
        const auto parts = juce::StringArray::fromTokens (text, ".", "");
        if (parts.isEmpty() || parts.size() > 3) return {};

        Version value {};
        for (int i = 0; i < parts.size(); ++i)
        {
            const auto& part = parts[i];
            // Both the GitHub API and Atom fallback must identify a stable release.
            if (part.isEmpty() || part.length() > 9 || ! part.containsOnly ("0123456789"))
                return {};
            value[(size_t) i] = part.getIntValue();
        }
        return value;
    };

    const auto next = parse (candidate), installed = parse (current);
    if (! next || ! installed) return false;

    // v0.2.73 shipped the updater for the return to v0.1.74. Reverse only
    // the comparison between those two ranges, including stale feed entries.
    const auto legacy = [] (const Version& v) { return v[0] == 0 && v[1] == 2 && v[2] <= 73; };
    const auto resumed = [] (const Version& v) { return v[0] == 0 && v[1] == 1 && v[2] >= 74; };
    if (legacy (*installed) && resumed (*next)) return true;
    if (resumed (*installed) && legacy (*next)) return false;
    return *next > *installed;
}

bool UpdateChecker::isTrustedReleaseUrl (const juce::String& url)
{
    return url.startsWithIgnoreCase ("https://github.com/itzcaesar/OpenMix/")
        || url.startsWithIgnoreCase ("https://objects.githubusercontent.com/")
        || url.startsWithIgnoreCase ("https://release-assets.githubusercontent.com/");
}

UpdateReleaseInfo UpdateChecker::parseReleaseJson (const juce::String& jsonText)
{
    UpdateReleaseInfo info;
    const auto json = juce::JSON::parse (jsonText);
    if (! json.isObject())
        return info;

    info.version     = json["tag_name"].toString().trim();
    info.name        = json["name"].toString().trim();
    info.notes       = json["body"].toString().trim();
    info.publishedAt = json["published_at"].toString().upToFirstOccurrenceOf ("T", false, false);

    const auto page = json["html_url"].toString().trim();
    if (isTrustedReleaseUrl (page))
        info.pageUrl = page;

    if (const auto* assets = json["assets"].getArray())
    {
        for (const auto& item : *assets)
        {
            const auto assetName = item["name"].toString().trim();
            const auto dlUrl     = item["browser_download_url"].toString().trim();
            const auto sizeBytes = (juce::int64) item["size"];
            if (! isTrustedReleaseUrl (dlUrl))
                continue;

            if (assetName.equalsIgnoreCase ("SHA256SUMS.txt"))
                info.checksumsUrl = dlUrl;
            else if (assetName.endsWithIgnoreCase ("-setup.exe"))
            {
                info.installerName  = assetName;
                info.installerUrl   = dlUrl;
                info.installerBytes = sizeBytes;
            }
            else if (assetName.equalsIgnoreCase ("OpenMix-windows-x64.zip")
                     || (assetName.endsWithIgnoreCase (".zip") && info.zipUrl.isEmpty()))
            {
                info.zipName  = assetName;
                info.zipUrl   = dlUrl;
                info.zipBytes = sizeBytes;
            }
        }
    }
    return info;
}

UpdateReleaseInfo UpdateChecker::parseReleaseAtom (const juce::String& atomText)
{
    UpdateReleaseInfo info;
    const auto feed = juce::XmlDocument::parse (atomText);
    auto* entry = feed != nullptr ? feed->getChildByName ("entry") : nullptr;
    if (entry == nullptr)
        return info;

    juce::String page;
    for (auto* link : entry->getChildWithTagNameIterator ("link"))
        if (link->getStringAttribute ("rel", "alternate") == "alternate")
            page = link->getStringAttribute ("href").trim();
    const auto tag = page.fromLastOccurrenceOf ("/tag/", false, false);
    if (! isTrustedReleaseUrl (page) || tag.isEmpty() || tag.containsAnyOf ("/?#\\ "))
        return info;

    info.version = tag;
    info.pageUrl = page;
    if (auto* title = entry->getChildByName ("title"))
        info.name = title->getAllSubText().trim();
    if (auto* updated = entry->getChildByName ("updated"))
        info.publishedAt = updated->getAllSubText().upToFirstOccurrenceOf ("T", false, false);

    // The feed carries the notes as HTML: convert common blocks/inline formatting to Markdown.
    if (auto* content = entry->getChildByName ("content"))
    {
        juce::String html = content->getAllSubText();
        html = html.replace ("<h1", "\n# <h1").replace ("<h2", "\n## <h2").replace ("<h3", "\n### <h3")
                   .replace ("<h4", "\n#### <h4").replace ("<li", "\n- <li")
                   .replace ("<blockquote>", "\n> ").replace ("</blockquote>", "\n")
                   .replace ("<pre><code>", "\n```\n").replace ("</code></pre>", "\n```\n")
                   .replace ("<pre>", "\n```\n").replace ("</pre>", "\n```\n")
                   .replace ("<code>", "`").replace ("</code>", "`")
                   .replace ("<strong>", "**").replace ("</strong>", "**")
                   .replace ("<b>", "**").replace ("</b>", "**")
                   .replace ("<em>", "*").replace ("</em>", "*")
                   .replace ("<i>", "*").replace ("</i>", "*")
                   .replace ("<hr>", "\n---\n").replace ("<hr/>", "\n---\n").replace ("<hr />", "\n---\n");
        for (auto* blockEnd : { "</p>", "</li>", "</h1>", "</h2>", "</h3>", "</h4>", "<br>", "<br/>", "<br />" })
            html = html.replace (blockEnd, "\n");
        juce::String text;
        bool inTag = false;
        for (auto c : html)
        {
            if (c == '<')      inTag = true;
            else if (c == '>') inTag = false;
            else if (! inTag)  text << c;
        }
        info.notes = text.replace ("&amp;", "&").replace ("&lt;", "<").replace ("&gt;", ">").replace ("&quot;", "\"")
                         .replace ("&#39;", "'").trim();
    }

    const juce::String base = "https://github.com/itzcaesar/OpenMix/releases/download/" + tag + "/";
    const auto version = tag.trimCharactersAtStart ("vV");
    info.installerName = "OpenMix-" + version + "-setup.exe";
    info.installerUrl  = base + info.installerName;
    info.zipName       = "OpenMix-windows-x64.zip";
    info.zipUrl        = base + info.zipName;
    info.checksumsUrl  = base + "SHA256SUMS.txt";
    return info;
}

bool UpdateChecker::isInstalledViaSetup()
{
    const auto exeDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory();
    return exeDir.getChildFile ("unins000.exe").existsAsFile();
}

juce::File UpdateChecker::getStagingRoot()
{
    return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("OpenMixUpdate");
}

void UpdateChecker::run()
{
    const bool manual = manualRequest.exchange (false);
    const auto guard = alive;

    auto fetch = [] (const char* address, const char* accept, int& status) -> juce::String
    {
        status = 0;
        auto stream = juce::URL (address).createInputStream (
            juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                .withConnectionTimeoutMs (8000)
                .withNumRedirectsToFollow (5)
                .withStatusCode (&status)
                .withExtraHeaders (juce::String ("User-Agent: OpenMix-updater\r\nAccept: ") + accept));
        return stream != nullptr && status < 400 ? stream->readEntireStreamAsString() : juce::String();
    };

    int statusCode = 0;
    auto info = parseReleaseJson (fetch ("https://api.github.com/repos/itzcaesar/OpenMix/releases/latest",
                                         "application/vnd.github+json", statusCode));
    if (threadShouldExit() || ! guard->load())
        return;

    // The API said no (rate limit, outage) or sent nothing usable: read the public releases feed instead.
    if (! info.isValid())
    {
        int feedStatus = 0;
        const auto fromFeed = parseReleaseAtom (fetch ("https://github.com/itzcaesar/OpenMix/releases.atom",
                                                       "application/atom+xml", feedStatus));
        if (fromFeed.isValid())
            info = fromFeed;
        else if (feedStatus > 0)
            statusCode = feedStatus;
        if (threadShouldExit() || ! guard->load())
            return;
    }

    if (! info.isValid() && (statusCode == 0 || statusCode >= 400))
    {
        if (manual)
        {
            const auto err = statusCode == 403 || statusCode == 429
                ? juce::String ("GitHub is limiting update checks from this network right now. Try again in an hour, or get the release from the website.")
                : statusCode > 0
                ? "GitHub returned HTTP " + juce::String (statusCode) + "."
                : juce::String ("Could not reach GitHub to check for updates.");
            juce::MessageManager::callAsync ([this, guard, err]
            {
                if (guard->load() && onCheckFinished)
                    onCheckFinished (false, {}, err);
            });
        }
        return;
    }

    if (! info.isValid())
    {
        if (manual)
        {
            juce::MessageManager::callAsync ([this, guard]
            {
                if (guard->load() && onCheckFinished)
                    onCheckFinished (false, {}, "No release information found on GitHub.");
            });
        }
        return;
    }

   #ifdef JUCE_APPLICATION_VERSION_STRING
    const bool newer = isNewer (info.version, JUCE_APPLICATION_VERSION_STRING);
   #else
    const bool newer = isNewer (info.version, "0.0.0");
   #endif
    juce::MessageManager::callAsync ([this, guard, info, newer, manual]
    {
        if (! guard->load())
            return;
        if (newer && onUpdateAvailable)
            onUpdateAvailable (info);
        if (manual && onCheckFinished)
            onCheckFinished (newer, info, {});
    });
}

//==============================================================================
UpdateInstaller::UpdateInstaller() : juce::Thread ("OpenMix update download") {}

UpdateInstaller::~UpdateInstaller()
{
    alive->store (false);
    signalThreadShouldExit();
    stopThread (10000);
}

void UpdateInstaller::startDownloadAndInstall (const UpdateReleaseInfo& release)
{
    cancel();
    releaseInfo = release;
    startThread (juce::Thread::Priority::normal);
}

void UpdateInstaller::cancel()
{
    signalThreadShouldExit();
    stopThread (5000);
}

namespace
{
    juce::String psEscape (const juce::String& s)
    {
        return s.replace ("'", "''");
    }
}

bool UpdateInstaller::launchDetachedScript (const juce::File& scriptFile, juce::String& error)
{
   #ifdef _WIN32
    WCHAR sysDir[MAX_PATH] {};
    juce::String psExe = "powershell.exe";
    if (GetSystemDirectoryW (sysDir, MAX_PATH) > 0)
    {
        const auto full = juce::File (juce::String (sysDir))
                              .getChildFile ("WindowsPowerShell\\v1.0\\powershell.exe");
        if (full.existsAsFile())
            psExe = full.getFullPathName();
    }

    const juce::String cmdLine =
        "\"" + psExe + "\" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \""
        + scriptFile.getFullPathName() + "\"";
    const wchar_t* wide = cmdLine.toWideCharPointer();
    std::vector<wchar_t> cmdBuf (wide, wide + std::wcslen (wide) + 1);

    STARTUPINFOW si {};
    si.cb = sizeof (si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi {};
    // Note: never combine DETACHED_PROCESS with CREATE_NO_WINDOW on PowerShell 5.1;
    // on Windows 10/11 that causes CreateProcessW to succeed while powershell.exe exits silently before running the script.
    if (! CreateProcessW (nullptr, cmdBuf.data(), nullptr, nullptr, FALSE,
                          CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW,
                          nullptr, scriptFile.getParentDirectory().getFullPathName().toWideCharPointer(),
                          &si, &pi))
    {
        error = "Could not launch update helper process (Windows error "
              + juce::String ((int) GetLastError()) + ").";
        return false;
    }
    CloseHandle (pi.hThread);
    CloseHandle (pi.hProcess);
    return true;
   #else
    juce::StringArray cmd {
        "powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-WindowStyle", "Hidden",
        "-File", scriptFile.getFullPathName()
    };
    juce::ChildProcess helper;
    if (! helper.start (cmd, 0))
    {
        error = "Could not launch update helper process.";
        return false;
    }
    return true;
   #endif
}

juce::String UpdateInstaller::buildRestartHelperScript (juce::uint32 pid, const juce::File& currentExe)
{
    const auto exeDir = currentExe.getParentDirectory();
    return
        "param()\n"
        "$ErrorActionPreference = 'Continue'\n"
        "$pidToWait = " + juce::String ((juce::int64) pid) + "\n"
        "$exe = '" + psEscape (currentExe.getFullPathName()) + "'\n"
        "$dst = '" + psEscape (exeDir.getFullPathName()) + "'\n"
        "if ($pidToWait -gt 0) { Wait-Process -Id $pidToWait -Timeout 60 -ErrorAction SilentlyContinue }\n"
        "Start-Sleep -Milliseconds 350\n"
        "if (Test-Path $exe) {\n"
        "    Start-Process -FilePath $exe -WorkingDirectory $dst\n"
        "}\n"
        "Remove-Item -Path $PSCommandPath -Force -ErrorAction SilentlyContinue\n";
}

juce::String UpdateInstaller::buildInstallerHelperScript (juce::uint32 pid, const juce::File& setupFile,
                                                           const juce::File& currentExe)
{
    // Wait for OpenMix to exit cleanly first, run the Inno Setup installer silently and wait for it
    // to finish, then relaunch the updated OpenMix.exe (looking up Uninstall InstallLocation first
    // in case the user customized the folder during install).
    return
        "param()\n"
        "$ErrorActionPreference = 'Continue'\n"
        "$pidToWait = " + juce::String ((juce::int64) pid) + "\n"
        "$setup = '" + psEscape (setupFile.getFullPathName()) + "'\n"
        "$exe = '" + psEscape (currentExe.getFullPathName()) + "'\n"
        "if ($pidToWait -gt 0) { Wait-Process -Id $pidToWait -Timeout 30 -ErrorAction SilentlyContinue }\n"
        "Start-Sleep -Milliseconds 350\n"
        "$exitCode = 1\n"
        "try {\n"
        "    $proc = Start-Process -FilePath $setup -ArgumentList '/SP-','/SILENT','/CLOSEAPPLICATIONS','/SUPPRESSMSGBOXES','/NORESTART' -Wait -PassThru -ErrorAction Stop\n"
        "    if ($null -ne $proc) { $exitCode = $proc.ExitCode }\n"
        "} catch {\n"
        "    $exitCode = 1\n"
        "}\n"
        "if ($exitCode -eq 0) {\n"
        "    $launchExe = $exe\n"
        "    foreach ($regPath in @(\n"
        "        'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{6B0F4C1E-8C2B-4F5B-9B65-4E0D8E7A51C3}_is1',\n"
        "        'HKLM:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{6B0F4C1E-8C2B-4F5B-9B65-4E0D8E7A51C3}_is1',\n"
        "        'HKLM:\\Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{6B0F4C1E-8C2B-4F5B-9B65-4E0D8E7A51C3}_is1'\n"
        "    )) {\n"
        "        if (Test-Path $regPath) {\n"
        "            $loc = (Get-ItemProperty -Path $regPath -Name InstallLocation -ErrorAction SilentlyContinue).InstallLocation\n"
        "            if ($loc) {\n"
        "                $cand = Join-Path $loc 'OpenMix.exe'\n"
        "                if (Test-Path $cand) { $launchExe = $cand; break }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    if (Test-Path $launchExe) {\n"
        "        Start-Sleep -Milliseconds 350\n"
        "        Start-Process -FilePath $launchExe -WorkingDirectory (Split-Path -Path $launchExe -Parent)\n"
        "    }\n"
        "    Remove-Item -Path $setup -Force -ErrorAction SilentlyContinue\n"
        "}\n"
        "Remove-Item -Path $PSCommandPath -Force -ErrorAction SilentlyContinue\n";
}

juce::String UpdateInstaller::buildPortableHelperScript (juce::uint32 pid, const juce::File& payloadDir,
                                                          const juce::File& targetDir, const juce::File& currentExe,
                                                          const juce::File& zipFile, const juce::File& stageDir)
{
    return
        "param()\n"
        "$ErrorActionPreference = 'Stop'\n"
        "$pidToWait = " + juce::String ((juce::int64) pid) + "\n"
        "$src = '" + psEscape (payloadDir.getFullPathName()) + "'\n"
        "$dst = '" + psEscape (targetDir.getFullPathName()) + "'\n"
        "$exe = '" + psEscape (currentExe.getFullPathName()) + "'\n"
        "$zip = '" + psEscape (zipFile.getFullPathName()) + "'\n"
        "$stage = '" + psEscape (stageDir.getFullPathName()) + "'\n"
        "if ($pidToWait -gt 0) { Wait-Process -Id $pidToWait -Timeout 30 -ErrorAction SilentlyContinue }\n"
        "Start-Sleep -Milliseconds 350\n"
        "$copied = $false\n"
        "for ($attempt = 0; $attempt -lt 20; $attempt++) {\n"
        "    try {\n"
        "        Copy-Item -Path (Join-Path $src '*') -Destination $dst -Recurse -Force -ErrorAction Stop\n"
        "        $copied = $true\n"
        "        break\n"
        "    } catch {\n"
        "        Start-Sleep -Milliseconds 250\n"
        "    }\n"
        "}\n"
        "if ($copied -and (Test-Path $exe)) {\n"
        "    Start-Sleep -Milliseconds 250\n"
        "    Start-Process -FilePath $exe -WorkingDirectory $dst\n"
        "}\n"
        "Remove-Item -Path $stage -Recurse -Force -ErrorAction SilentlyContinue\n"
        "Remove-Item -Path $zip -Force -ErrorAction SilentlyContinue\n"
        "Remove-Item -Path $PSCommandPath -Force -ErrorAction SilentlyContinue\n";
}

bool UpdateInstaller::launchDownloadedUpdate (const juce::File& downloadedFile, bool isInstaller, juce::String& error)
{
    if (! downloadedFile.existsAsFile())
    {
        error = "Update package is missing.";
        return false;
    }

    const auto exeFile = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    const auto root = UpdateChecker::getStagingRoot();
    root.createDirectory();

    juce::uint32 pid = 0;
   #ifdef _WIN32
    pid = (juce::uint32) GetCurrentProcessId();
   #endif

    if (isInstaller)
    {
        if (! hasMagic (downloadedFile, 'M', 'Z'))
        {
            error = "Downloaded installer file appears invalid.";
            return false;
        }

        // Launch the installer via a detached helper that waits for OpenMix to quit, runs
        // setup silently to completion, and then relaunches the updated OpenMix.exe.
        const auto scriptFile = root.getChildFile ("apply-installer.ps1");
        if (! scriptFile.replaceWithText (buildInstallerHelperScript (pid, downloadedFile, exeFile)))
        {
            error = "Could not write installer launcher script.";
            return false;
        }
        return launchDetachedScript (scriptFile, error);
    }

    // Portable zip self-update: verify and extract in C++ first, then spawn a detached PowerShell
    // helper that waits for this process to close, swaps files, and relaunches OpenMix.exe.
    if (! hasMagic (downloadedFile, 'P', 'K'))
    {
        error = "Downloaded zip archive appears invalid.";
        return false;
    }

    juce::ZipFile zip (downloadedFile);
    if (zip.getNumEntries() <= 0)
    {
        error = "Downloaded zip archive is empty.";
        return false;
    }

    const auto stageDir = root.getChildFile ("staged");
    stageDir.deleteRecursively();
    stageDir.createDirectory();

    const auto res = zip.uncompressTo (stageDir, true);
    if (res.failed())
    {
        error = "Failed to extract update: " + res.getErrorMessage();
        return false;
    }

    // Support both flat zip contents and a single top-level directory inside the zip.
    juce::File payloadDir = stageDir;
    if (! payloadDir.getChildFile ("OpenMix.exe").existsAsFile())
    {
        for (const auto& entry : stageDir.findChildFiles (juce::File::findDirectories, false))
        {
            if (entry.getChildFile ("OpenMix.exe").existsAsFile())
            {
                payloadDir = entry;
                break;
            }
        }
    }

    if (! payloadDir.getChildFile ("OpenMix.exe").existsAsFile())
    {
        error = "Update archive does not contain OpenMix.exe.";
        return false;
    }

    const auto targetDir = exeFile.getParentDirectory();
    const auto scriptFile = root.getChildFile ("apply-update.ps1");
    if (! scriptFile.replaceWithText (buildPortableHelperScript (pid, payloadDir, targetDir, exeFile, downloadedFile, stageDir)))
    {
        error = "Could not write update helper script.";
        return false;
    }

    return launchDetachedScript (scriptFile, error);
}

bool UpdateInstaller::saveDownload (juce::InputStream& in, const juce::File& target,
                                    const std::function<bool()>& shouldStop,
                                    const std::function<void (juce::int64)>& onBytes, juce::String& error)
{
    // The stream is closed before this returns: Windows won't run an .exe that is still open
    // for writing (sharing violation), which made every installer update fail to start.
    juce::FileOutputStream out (target);
    if (! out.openedOk())
    {
        error = "Could not create temporary file: " + target.getFullPathName();
        return false;
    }

    char buf[32768];
    juce::int64 received = 0;
    while (! (shouldStop && shouldStop()))
    {
        const int n = in.read (buf, (int) sizeof (buf));
        if (n < 0)
        {
            error = "Network error while downloading update.";
            return false;
        }
        if (n == 0)
            break;
        if (! out.write (buf, (size_t) n))
        {
            error = "Disk write failed while saving update.";
            return false;
        }
        received += n;
        if (onBytes)
            onBytes (received);
    }

    out.flush();
    if (out.getStatus().failed())
    {
        error = "Disk write failed while saving update.";
        return false;
    }
    if (received < 100 * 1024)
    {
        error = "Downloaded update file was incomplete.";
        return false;
    }
    return true;
}

juce::String UpdateInstaller::findChecksum (const juce::String& sumsText, const juce::String& fileName)
{
    for (const auto& rawLine : juce::StringArray::fromLines (sumsText))
    {
        const auto line = rawLine.trim();
        const auto hex  = line.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
        auto name = line.fromFirstOccurrenceOf (" ", false, false).trim();
        if (name.startsWithChar ('*'))
            name = name.substring (1);
        if (hex.length() == 64 && hex.containsOnly ("0123456789abcdef") && name.equalsIgnoreCase (fileName))
            return hex;
    }
    return {};
}

void UpdateInstaller::run()
{
    const auto guard = alive;
    const bool preferInstaller = UpdateChecker::isInstalledViaSetup() && releaseInfo.installerUrl.isNotEmpty();
    const bool useInstaller    = preferInstaller || releaseInfo.zipUrl.isEmpty();

    const juce::String dlUrl   = useInstaller ? releaseInfo.installerUrl : releaseInfo.zipUrl;
    const juce::String fileNm  = useInstaller
        ? (releaseInfo.installerName.isNotEmpty() ? releaseInfo.installerName : "OpenMix-setup.exe")
        : (releaseInfo.zipName.isNotEmpty()       ? releaseInfo.zipName       : "OpenMix-windows-x64.zip");
    const juce::int64 expected = useInstaller ? releaseInfo.installerBytes : releaseInfo.zipBytes;

    auto fail = [this, guard] (const juce::String& msg)
    {
        juce::MessageManager::callAsync ([this, guard, msg]
        {
            if (guard->load() && onComplete)
                onComplete (false, msg, false);
        });
    };

    if (! UpdateChecker::isTrustedReleaseUrl (dlUrl))
    {
        fail ("Update download URL is missing or untrusted.");
        return;
    }

    // Fetch the checksum first: a release without one (or without a line for this package) is
    // never installed, so a corrupted or swapped download can't be run.
    juce::String expectedSha;
    if (UpdateChecker::isTrustedReleaseUrl (releaseInfo.checksumsUrl))
    {
        int sumsStatus = 0;
        if (auto sums = juce::URL (releaseInfo.checksumsUrl).createInputStream (
                juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                    .withConnectionTimeoutMs (15000)
                    .withNumRedirectsToFollow (5)
                    .withStatusCode (&sumsStatus)
                    .withExtraHeaders ("User-Agent: OpenMix-updater\r\nAccept: application/octet-stream"));
            sums != nullptr && sumsStatus < 400)
        {
            juce::MemoryBlock text;
            sums->readIntoMemoryBlock (text, 64 * 1024);
            expectedSha = findChecksum (text.toString(), fileNm);
        }
    }
    if (threadShouldExit())
        return;
    if (expectedSha.isEmpty())
    {
        fail ("This release has no checksum for " + fileNm + ", so it can't be verified. "
              "Download it from the release page instead.");
        return;
    }

    const auto root = UpdateChecker::getStagingRoot();
    root.createDirectory();
    for (const auto& stale : root.findChildFiles (juce::File::findFiles, false))
        if (stale.hasFileExtension ("exe;zip;ps1"))
            stale.deleteFile();
    const auto targetFile = root.getChildFile (fileNm);
    targetFile.deleteFile();

    int statusCode = 0;
    auto in = juce::URL (dlUrl).createInputStream (
        juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
            .withConnectionTimeoutMs (15000)
            .withNumRedirectsToFollow (5)
            .withStatusCode (&statusCode)
            .withExtraHeaders ("User-Agent: OpenMix-updater\r\nAccept: application/octet-stream"));

    if (threadShouldExit())
        return;

    if (in == nullptr || statusCode >= 400)
    {
        fail (statusCode > 0 ? "Download failed (HTTP " + juce::String (statusCode) + ")."
                             : "Could not download the update package.");
        return;
    }

    const juce::int64 total = expected > 0 ? expected : in->getTotalLength();
    juce::uint32 lastUiMs = 0;
    juce::String saveErr;
    const bool saved = saveDownload (*in, targetFile, [this] { return threadShouldExit(); },
        [&] (juce::int64 got)
        {
            const auto now = juce::Time::getMillisecondCounter();
            if (now - lastUiMs < 80 && got != total)
                return;
            lastUiMs = now;
            const double p = total > 0 ? juce::jlimit (0.0, 1.0, (double) got / (double) total) : -1.0;
            const auto status = total > 0
                ? ("Downloading " + fileNm + " (" + formatMegabytes (got) + " / " + formatMegabytes (total) + ")...")
                : ("Downloading " + fileNm + " (" + formatMegabytes (got) + ")...");
            juce::MessageManager::callAsync ([this, guard, p, got, total, status]
            {
                if (guard->load() && onProgress)
                    onProgress (p, got, total, status);
            });
        }, saveErr);

    if (threadShouldExit())
    {
        targetFile.deleteFile();
        return;
    }
    if (! saved)
    {
        targetFile.deleteFile();
        fail (saveErr);
        return;
    }

    juce::MessageManager::callAsync ([this, guard, fileNm]
    {
        if (guard->load() && onProgress)
            onProgress (1.0, 1, 1, "Verifying " + fileNm + "...");
    });

    if (juce::SHA256 (targetFile).toHexString().toLowerCase() != expectedSha)
    {
        targetFile.deleteFile();
        fail ("The downloaded " + fileNm + " doesn't match the release checksum, so it was deleted. "
              "Try again, or download it from the release page.");
        return;
    }

    juce::String launchErr;
    if (! launchDownloadedUpdate (targetFile, useInstaller, launchErr))
    {
        fail (launchErr);
        return;
    }

    juce::MessageManager::callAsync ([this, guard]
    {
        if (guard->load() && onComplete)
            onComplete (true, "Installing update and restarting OpenMix...", true);
    });
}
