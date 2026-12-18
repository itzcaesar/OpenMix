#pragma once

// Loopback capture: one app's audio (process loopback, Windows 10 2004 / build 19041+), or
// everything an output device plays (device loopback).
// Plain C++ on purpose: the Win32/COM details stay inside AppCapture.cpp.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class ClockBridge;

struct AudioApp
{
    uint32_t pid = 0;
    std::wstring exeName;       // e.g. "Spotify.exe"
    bool active = false;        // currently playing sound
};

// Apps that have an audio session on any active output device, sorted by name.
std::vector<AudioApp> listAudioApps();

// Share one Windows session and process scan across all inputs in a reconnect pass.
class AudioAppSnapshot
{
public:
    AudioAppSnapshot();
    uint32_t rootPid (const std::wstring& exeName) const;  // includes quiet apps
    std::vector<uint32_t> allPids (const std::wstring& exeName) const;
    bool hasSession (uint32_t pid) const noexcept;

    struct Process
    {
        uint32_t pid = 0, parentPid = 0;
        std::wstring exeName;
    };

private:
    std::vector<AudioApp> sessions;
    std::vector<Process> procs;
};

bool isProcessAlive (uint32_t pid);

// Foreground app .exe name (e.g. "VALORANT-Win64-Shipping.exe"), or empty if none / self.
std::wstring getForegroundAppExeName();
// Sorted unique list of visible top-level window .exe names (for scene auto-switch rules).
std::vector<std::wstring> listRunningWindowExes();

// Output devices, for choosing where an app's own sound goes.
struct RenderDevice
{
    std::wstring id;     // MMDevice endpoint ID
    std::wstring name;   // friendly name
};
std::vector<RenderDevice> listRenderDevices();

// A read-only Windows render-session scan. Keep each endpoint separate even if the
// same process has streams on several devices. No COM objects cross threads.
struct AppPlaybackSnapshot
{
    struct Session
    {
        uint32_t pid;
        bool active, muted;
        float volume;
        float peak = 0.0f; // Unknown meters provide no evidence of playback.
    };
    struct Output
    {
        RenderDevice device;
        std::vector<Session> sessions;
    };

    static AppPlaybackSnapshot scan();
    bool containsProcess (uint32_t captureRoot, uint32_t pid) const;
    bool hasSignal (uint32_t captureRoot) const;
    std::wstring isolationMismatch (uint32_t captureRoot, const std::wstring& expectedId) const;
    std::vector<std::wstring> sharedOutputs (uint32_t captureRoot) const;

    uint32_t mixerPid = 0;
    std::vector<AudioAppSnapshot::Process> processes;
    std::vector<Output> outputs;
};

// Points one app's own output at another device (empty id = back to the Windows default).
// Used so a captured app isn't heard twice: OpenMix captures it, and its direct output goes to
// a device nobody listens to. This is the per-app device setting from Windows' Sound settings;
// the interface behind it is undocumented, so this returns false with an error rather than
// guessing if the running Windows build doesn't offer it.
bool setAppOutputDevice (uint32_t pid, const std::wstring& deviceId, std::string& error);
bool setAppOutputDevices (const std::vector<uint32_t>& pids, const std::wstring& deviceId,
                          std::vector<uint32_t>& appliedPids, std::string& error);

class AppCapture
{
public:
    static constexpr double sampleRate = 48000.0;

    AppCapture();
    ~AppCapture();

    // Starts capturing everything `pid` (and its child processes) plays, pushing stereo
    // 48 kHz float audio into `target`. Returns false and fills `error` on failure.
    bool start (uint32_t pid, ClockBridge& target, std::string& error, bool lowLatency = false);

    // Captures all desktop audio on the PC except OpenMix's own process tree
    // (PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE, zero virtual cable needed).
    bool startDesktopExcludeSelf (ClockBridge& target, std::string& error, bool lowLatency = false);

    // Starts capturing everything the output device `endpointId` plays (WASAPI loopback).
    bool startDevice (const std::wstring& endpointId, ClockBridge& target, std::string& error, bool lowLatency = false);

    void stop();

    // True once the capture stream has died (e.g. Windows invalidated it after a device change).
    bool hasFailed() const noexcept;

private:
    bool launch (uint32_t pid, bool excludeSelf, const std::wstring& endpointId,
                 ClockBridge& target, bool lowLatency, std::string& error);
    struct Impl;
    std::unique_ptr<Impl> impl;
};
