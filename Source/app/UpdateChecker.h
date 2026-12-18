#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <functional>

struct UpdateReleaseInfo
{
    juce::String version;
    juce::String name;
    juce::String notes;
    juce::String publishedAt;
    juce::String pageUrl;
    juce::String installerUrl;
    juce::String installerName;
    juce::int64  installerBytes = 0;
    juce::String zipUrl;
    juce::String zipName;
    juce::int64  zipBytes = 0;
    juce::String checksumsUrl;   // SHA256SUMS.txt published by CI next to the packages

    bool isValid() const noexcept { return version.isNotEmpty() && pageUrl.isNotEmpty(); }
    bool hasDownload() const noexcept { return installerUrl.isNotEmpty() || zipUrl.isNotEmpty(); }
};

// Polls GitHub Releases for newer OpenMix builds and downloads + launches the installer or
// portable package in-app. Contacts only api.github.com / github.com release assets.
class UpdateChecker : private juce::Thread
{
public:
    UpdateChecker();
    ~UpdateChecker() override;

    std::function<void (const UpdateReleaseInfo&)> onUpdateAvailable;
    std::function<void (bool hasUpdate, const UpdateReleaseInfo& info, const juce::String& error)> onCheckFinished;

    void checkInBackground (bool manual = false);
    bool isChecking() const noexcept { return isThreadRunning(); }

    // Stable release order, including v0.2.73 -> v0.1.74. Missing parts count as 0.
    static bool isNewer (const juce::String& candidate, const juce::String& current);
    static bool isTrustedReleaseUrl (const juce::String& url);
    static UpdateReleaseInfo parseReleaseJson (const juce::String& jsonText);
    // Fallback when the API refuses (403/429: its 60-an-hour limit per IP is shared on VPNs and
    // NATs): the newest entry of github.com/.../releases.atom, with the asset URLs CI always uses.
    static UpdateReleaseInfo parseReleaseAtom (const juce::String& atomText);

    // True when OpenMix sits alongside Inno Setup's unins000.exe.
    static bool isInstalledViaSetup();
    static juce::File getStagingRoot();

private:
    void run() override;

    std::atomic<bool> manualRequest { false };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};

// Downloads the preferred update package in a background thread and applies/launches it.
class UpdateInstaller : private juce::Thread
{
public:
    enum class State { Idle, Downloading, Preparing, ReadyToLaunch, Failed };

    UpdateInstaller();
    ~UpdateInstaller() override;

    void startDownloadAndInstall (const UpdateReleaseInfo& release);
    void cancel();

    std::function<void (double progress, juce::int64 received, juce::int64 total, const juce::String& status)> onProgress;
    std::function<void (bool ok, const juce::String& message, bool shouldQuitNow)> onComplete;

    // Writes the helper script and launches it (detached) for either Inno Setup installer or portable ZIP,
    // ensuring OpenMix is cleanly closed, updated, and relaunched afterwards.
    static bool launchDownloadedUpdate (const juce::File& downloadedFile, bool isInstaller, juce::String& error);
    static bool launchDetachedScript (const juce::File& scriptFile, juce::String& error);
    static juce::String buildRestartHelperScript (juce::uint32 pid, const juce::File& currentExe);
    static juce::String buildInstallerHelperScript (juce::uint32 pid, const juce::File& setupFile, const juce::File& currentExe);
    static juce::String buildPortableHelperScript (juce::uint32 pid, const juce::File& payloadDir,
                                                   const juce::File& targetDir, const juce::File& currentExe,
                                                   const juce::File& zipFile, const juce::File& stageDir);

    // Writes `in` to `target` and closes the file before returning, so it can be run straight away.
    // Fails (with `error` set) on a read/write error or a file under 100 KB.
    static bool saveDownload (juce::InputStream& in, const juce::File& target, const std::function<bool()>& shouldStop,
                              const std::function<void (juce::int64)>& onBytes, juce::String& error);

    // Lower-case SHA-256 hex for `fileName` from `sha256sum`-style text ("<hex>  <name>" or
    // "<hex> *<name>" per line); empty if absent or malformed.
    static juce::String findChecksum (const juce::String& sumsText, const juce::String& fileName);

private:
    void run() override;

    UpdateReleaseInfo releaseInfo;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};
