#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <tlhelp32.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <avrt.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <future>
#include <optional>
#include <thread>
#include <vector>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
 #define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#include "engine/AppCapture.h"
#include "engine/AppPacketStream.h"

using Microsoft::WRL::ComPtr;

namespace
{
    // Initializes COM for the current thread if it isn't already (any apartment is fine).
    struct ComScope
    {
        ComScope()  { const HRESULT hr = CoInitializeEx (nullptr, COINIT_MULTITHREADED); owns = SUCCEEDED (hr); }
        ~ComScope() { if (owns) CoUninitialize(); }
        bool owns = false;
    };

    std::wstring exeNameForPid (DWORD pid)
    {
        std::wstring result;
        if (HANDLE h = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            wchar_t path[MAX_PATH] {};
            DWORD size = MAX_PATH;
            if (QueryFullProcessImageNameW (h, 0, path, &size))
            {
                std::wstring full (path, size);
                const auto slash = full.find_last_of (L"\\/");
                result = slash == std::wstring::npos ? full : full.substr (slash + 1);
            }
            CloseHandle (h);
        }
        return result;
    }

    bool equalsIgnoreCase (const std::wstring& a, const std::wstring& b)
    {
        return a.size() == b.size()
            && std::equal (a.begin(), a.end(), b.begin(),
                           [] (wchar_t x, wchar_t y) { return std::towlower (x) == std::towlower (y); });
    }

    using ProcEntry = AudioAppSnapshot::Process;

    std::vector<ProcEntry> snapshotProcesses()
    {
        std::vector<ProcEntry> out;
        HANDLE snap = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE)
            return out;

        PROCESSENTRY32W pe {};
        pe.dwSize = sizeof (pe);
        if (Process32FirstW (snap, &pe))
        {
            do
            {
                ProcEntry e;
                e.pid = (uint32_t) pe.th32ProcessID;
                e.parentPid = (uint32_t) pe.th32ParentProcessID;
                e.exeName = pe.szExeFile;
                out.push_back (std::move (e));
            }
            while (Process32NextW (snap, &pe));
        }
        CloseHandle (snap);
        return out;
    }

    uint32_t findRootPidSameExe (uint32_t startPid, const std::wstring& exeName, const std::vector<ProcEntry>& procs)
    {
        if (startPid == 0)
            return 0;

        const uint32_t self = (uint32_t) GetCurrentProcessId();
        uint32_t cur = startPid;

        for (int hop = 0; hop < 16; ++hop)
        {
            const auto it = std::find_if (procs.begin(), procs.end(), [cur] (const ProcEntry& p) { return p.pid == cur; });
            if (it == procs.end() || it->parentPid == 0 || it->parentPid == cur || it->parentPid == self)
                break;

            const uint32_t parentPid = it->parentPid;
            const auto pit = std::find_if (procs.begin(), procs.end(), [parentPid] (const ProcEntry& p) { return p.pid == parentPid; });
            if (pit == procs.end() || ! equalsIgnoreCase (pit->exeName, exeName) || ! isProcessAlive (parentPid))
                break;

            cur = parentPid;
        }
        return cur;
    }

    class ActivationHandler
        : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                              Microsoft::WRL::FtmBase,
                                              IActivateAudioInterfaceCompletionHandler>
    {
    public:
        ActivationHandler()  { done = CreateEventW (nullptr, TRUE, FALSE, nullptr); }
        ~ActivationHandler() override { if (done != nullptr) CloseHandle (done); }

        STDMETHOD (ActivateCompleted) (IActivateAudioInterfaceAsyncOperation* op) override
        {
            HRESULT activateResult = E_FAIL;
            ComPtr<IUnknown> unknown;
            const HRESULT hr = op->GetActivateResult (&activateResult, &unknown);

            if (FAILED (hr))                  result = hr;
            else if (FAILED (activateResult)) result = activateResult;
            else                              result = unknown.As (&client);

            SetEvent (done);
            return S_OK;
        }

        HANDLE done = nullptr;
        HRESULT result = E_FAIL;
        ComPtr<IAudioClient> client;
    };

    std::string hrToString (const char* what, HRESULT hr)
    {
        char buf[96];
        sprintf_s (buf, "%s failed (0x%08lX)", what, (unsigned long) hr);
        return buf;
    }
}

//==============================================================================
namespace
{
    template <typename Visit>
    void visitSessions (IMMDevice& device, Visit visit)
    {
        ComPtr<IAudioSessionManager2> manager;
        ComPtr<IAudioSessionEnumerator> sessions;
        if (FAILED (device.Activate (__uuidof (IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**) manager.GetAddressOf()))
            || FAILED (manager->GetSessionEnumerator (&sessions)))
            return;

        int count = 0;
        sessions->GetCount (&count);
        for (int i = 0; i < count; ++i)
        {
            ComPtr<IAudioSessionControl> control;
            ComPtr<IAudioSessionControl2> details;
            if (FAILED (sessions->GetSession (i, &control)) || FAILED (control.As (&details))
                || details->IsSystemSoundsSession() == S_OK)
                continue;

            DWORD pid = 0;
            const auto owner = details->GetProcessId (&pid);
            AudioSessionState state = AudioSessionStateExpired;
            if (FAILED (owner) || pid == 0 || FAILED (details->GetState (&state)) || state == AudioSessionStateExpired)
                continue;

            visit (pid, state == AudioSessionStateActive, owner == S_OK, control);
        }
    }
}

std::vector<AudioApp> listAudioApps()
{
    ComScope com;
    std::vector<AudioApp> apps;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> devices;
    if (FAILED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS (&enumerator)))
        || FAILED (enumerator->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, &devices)))
        return apps;

    UINT count = 0;
    devices->GetCount (&count);
    const DWORD self = GetCurrentProcessId();
    for (UINT d = 0; d < count; ++d)
    {
        ComPtr<IMMDevice> device;
        if (FAILED (devices->Item (d, &device))) continue;
        visitSessions (*device.Get(), [&] (DWORD pid, bool active, bool, const auto&)
        {
            if (pid == self) return;
            auto existing = std::find_if (apps.begin(), apps.end(), [pid] (const AudioApp& a) { return a.pid == pid; });
            if (existing != apps.end())
            {
                existing->active = existing->active || active;
                return;
            }

            AudioApp app;
            app.pid = pid;
            app.exeName = exeNameForPid (pid);
            app.active = active;
            if (! app.exeName.empty())
                apps.push_back (std::move (app));
        });
    }

    std::sort (apps.begin(), apps.end(), [] (const AudioApp& a, const AudioApp& b)
    {
        return _wcsicmp (a.exeName.c_str(), b.exeName.c_str()) < 0;
    });
    return apps;
}

AppPlaybackSnapshot AppPlaybackSnapshot::scan()
{
    ComScope com;
    AppPlaybackSnapshot result;
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS (&enumerator))))
        return result;

    result.mixerPid = GetCurrentProcessId();
    result.processes = snapshotProcesses();
    for (auto& endpoint : listRenderDevices())
    {
        auto& output = result.outputs.emplace_back();
        output.device = std::move (endpoint);
        ComPtr<IMMDevice> device;
        if (FAILED (enumerator->GetDevice (output.device.id.c_str(), &device))) continue;
        visitSessions (*device.Get(), [&] (DWORD pid, bool active, bool singleOwner, const ComPtr<IAudioSessionControl>& control)
        {
            // A shared session's initial PID doesn't prove which process is rendering.
            if (! active || ! singleOwner) return;
            ComPtr<ISimpleAudioVolume> volume;
            BOOL muted = TRUE;
            float level = 0.0f;
            if (SUCCEEDED (control.As (&volume)) && SUCCEEDED (volume->GetMute (&muted))
                && SUCCEEDED (volume->GetMasterVolume (&level)))
            {
                ComPtr<IAudioMeterInformation> meter;
                float peak = 0.0f;
                if (! muted && level > 0 && SUCCEEDED (control.As (&meter)) && FAILED (meter->GetPeakValue (&peak)))
                    peak = 0.0f;
                output.sessions.push_back ({ (uint32_t) pid, active, muted != FALSE, level, peak });
            }
        });
    }
    return result;
}

bool AppPlaybackSnapshot::containsProcess (uint32_t captureRoot, uint32_t pid) const
{
    if (! captureRoot || ! mixerPid || captureRoot == mixerPid) return false;
    for (size_t hop = 0; pid != 0 && hop < processes.size(); ++hop)
    {
        auto it = std::find_if (processes.begin(), processes.end(), [pid] (const auto& p) { return p.pid == pid; });
        if (it == processes.end() || pid == mixerPid) break;
        if (pid == captureRoot) return true;
        if (pid == it->parentPid) break;
        pid = it->parentPid;
    }
    return false;
}

bool AppPlaybackSnapshot::hasSignal (uint32_t captureRoot) const
{
    for (const auto& output : outputs)
        for (const auto& s : output.sessions)
            if (s.active && ! s.muted && s.volume > 0 && s.peak > 0.0001f && containsProcess (captureRoot, s.pid))
                return true;
    return false;
}

// A game can split chat and gameplay. If the assigned endpoint still has an
// active session, leave the split alone. Require actual signal on the other end.
std::wstring AppPlaybackSnapshot::isolationMismatch (uint32_t root, const std::wstring& expectedId) const
{
    if (expectedId.empty() || ! root) return {};
    bool available = false;
    std::wstring elsewhere;
    for (const auto& output : outputs)
    {
        if (output.device.id.empty()) continue;
        const bool expected = equalsIgnoreCase (output.device.id, expectedId);
        available |= expected;
        for (const auto& session : output.sessions)
        {
            if (! session.active || session.muted || session.volume <= 0.0f || ! containsProcess (root, session.pid)) continue;
            if (expected) return {};
            if (session.peak > 0.0001f && ! output.device.name.empty()) elsewhere = output.device.name;
        }
    }
    return available ? elsewhere : std::wstring();
}

std::vector<std::wstring> AppPlaybackSnapshot::sharedOutputs (uint32_t captureRoot) const
{
    std::vector<std::wstring> names;
    for (const auto& output : outputs)
    {
        bool app = false, mixer = false;
        for (const auto& session : output.sessions)
        {
            if (! session.active || session.muted || ! (session.volume > 0.0f)) continue;
            if (session.pid == mixerPid) mixer = true;
            else if (! app) app = containsProcess (captureRoot, session.pid);
        }
        if (! mixer || ! app || output.device.id.empty() || output.device.name.empty()) continue;

        // Both sessions were observed on this exact endpoint ID. JUCE exposes the
        // output by friendly name, so decline ambiguous mappings to mixer buses.
        if (std::count_if (outputs.begin(), outputs.end(), [&] (const auto& other)
            { return equalsIgnoreCase (other.device.name, output.device.name); }) == 1)
            names.push_back (output.device.name);
    }
    return names;
}

AudioAppSnapshot::AudioAppSnapshot() : sessions (listAudioApps()), procs (snapshotProcesses()) {}

uint32_t AudioAppSnapshot::rootPid (const std::wstring& exeName) const
{
    uint32_t best = 0;
    for (const auto& app : sessions)
        if (equalsIgnoreCase (app.exeName, exeName))
        {
            if (app.active)
            {
                best = app.pid;
                break;
            }
            if (best == 0)
                best = app.pid;
        }
    if (best != 0)
        return findRootPidSameExe (best, exeName, procs);

    // No audio session yet: the app is quiet (after a restart, or a browser that closed its audio
    // process when idle). Process-tree loopback still works on the app's main process and picks up
    // the audio process it starts later, so attach to that rather than show the app as not running.
    const uint32_t self = (uint32_t) GetCurrentProcessId();
    uint32_t root = 0;
    size_t rootChildren = 0;
    for (const auto& p : procs)
    {
        if (p.pid == 0 || p.pid == self || ! equalsIgnoreCase (p.exeName, exeName))
            continue;
        const auto parent = std::find_if (procs.begin(), procs.end(), [&p] (const ProcEntry& q) { return q.pid == p.parentPid; });
        if (parent != procs.end() && equalsIgnoreCase (parent->exeName, exeName))
            continue;   // a child of the same app, not its main process
        const auto children = (size_t) std::count_if (procs.begin(), procs.end(), [&p] (const ProcEntry& q) { return q.parentPid == p.pid; });
        if (isProcessAlive (p.pid) && (root == 0 || children > rootChildren))
        {
            root = p.pid;
            rootChildren = children;
        }
    }
    return root;
}

bool AudioAppSnapshot::hasSession (uint32_t pid) const noexcept
{
    return std::any_of (sessions.begin(), sessions.end(), [pid] (const auto& s) { return s.pid == pid; });
}

std::vector<uint32_t> AudioAppSnapshot::allPids (const std::wstring& exeName) const
{
    std::vector<uint32_t> pids;
    if (exeName.empty())
        return pids;

    const uint32_t self = (uint32_t) GetCurrentProcessId();
    for (const auto& p : procs)
        if (p.pid != 0 && p.pid != self && equalsIgnoreCase (p.exeName, exeName) && isProcessAlive (p.pid))
            pids.push_back (p.pid);

    for (const auto& app : sessions)
        if (app.pid != 0 && app.pid != self && equalsIgnoreCase (app.exeName, exeName) && isProcessAlive (app.pid))
            pids.push_back (app.pid);

    std::sort (pids.begin(), pids.end());
    pids.erase (std::unique (pids.begin(), pids.end()), pids.end());
    return pids;
}

bool isProcessAlive (uint32_t pid)
{
    HANDLE h = OpenProcess (SYNCHRONIZE, FALSE, pid);
    if (h == nullptr)
        return false;
    const bool alive = WaitForSingleObject (h, 0) == WAIT_TIMEOUT;
    CloseHandle (h);
    return alive;
}

std::wstring getForegroundAppExeName()
{
    HWND fg = GetForegroundWindow();
    if (fg == nullptr)
        return {};
    DWORD pid = 0;
    GetWindowThreadProcessId (fg, &pid);
    if (pid == 0 || pid == GetCurrentProcessId())
        return {};
    return exeNameForPid (pid);
}

std::vector<std::wstring> listRunningWindowExes()
{
    std::vector<std::wstring> names;
    const DWORD selfPid = GetCurrentProcessId();
    struct Ctx { std::vector<std::wstring>* out; DWORD self; } ctx { &names, selfPid };

    EnumWindows ([] (HWND hwnd, LPARAM lp) -> BOOL
    {
        auto* c = reinterpret_cast<Ctx*> (lp);
        if (! IsWindowVisible (hwnd) || GetWindowTextLengthW (hwnd) <= 0)
            return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId (hwnd, &pid);
        if (pid == 0 || pid == c->self)
            return TRUE;
        auto exe = exeNameForPid (pid);
        if (exe.empty() || _wcsicmp (exe.c_str(), L"explorer.exe") == 0
            || _wcsicmp (exe.c_str(), L"ApplicationFrameHost.exe") == 0)
            return TRUE;
        for (const auto& existing : *c->out)
            if (_wcsicmp (existing.c_str(), exe.c_str()) == 0)
                return TRUE;
        c->out->push_back (std::move (exe));
        return TRUE;
    }, reinterpret_cast<LPARAM> (&ctx));

    for (const auto& a : listAudioApps())
    {
        if (a.exeName.empty() || a.pid == selfPid)
            continue;
        bool seen = false;
        for (const auto& existing : names)
            if (_wcsicmp (existing.c_str(), a.exeName.c_str()) == 0)
                seen = true;
        if (! seen)
            names.push_back (a.exeName);
    }

    std::sort (names.begin(), names.end(), [] (const std::wstring& a, const std::wstring& b)
    {
        return _wcsicmp (a.c_str(), b.c_str()) < 0;
    });
    return names;
}

//==============================================================================
struct AppCapture::Impl
{
    std::thread thread;
    std::atomic<bool> stopRequested { false };
    std::atomic<bool> failed { false };

    // Device loopback: an ordinary audio client on the render endpoint, opened in loopback mode.
    static HRESULT activateDevice (const std::wstring& endpointId, ComPtr<IAudioClient>& client)
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS (&enumerator));
        if (FAILED (hr))
            return hr;

        ComPtr<IMMDevice> device;
        if (FAILED (hr = enumerator->GetDevice (endpointId.c_str(), &device)))
            return hr;

        return device->Activate (__uuidof (IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**> (client.GetAddressOf()));
    }

    void run (uint32_t pid, bool excludeSelf, std::wstring endpointId, ClockBridge* target,
              bool lowLatency, std::promise<std::string> ready)
    {
        ComScope com;
        const bool deviceMode = ! endpointId.empty();
        ComPtr<IAudioClient> client;
        HRESULT hr = S_OK;

        if (deviceMode)
        {
            if (FAILED (hr = activateDevice (endpointId, client)))
                return ready.set_value (hrToString ("Opening the output device", hr));
        }
        else
        {
        // 1. Activate a process-loopback audio client (either include target process tree, or exclude OpenMix itself).
        AUDIOCLIENT_ACTIVATION_PARAMS params {};
        params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
        params.ProcessLoopbackParams.TargetProcessId = excludeSelf ? GetCurrentProcessId() : pid;
        params.ProcessLoopbackParams.ProcessLoopbackMode = excludeSelf
            ? PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE
            : PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;

        PROPVARIANT pv {};
        pv.vt = VT_BLOB;
        pv.blob.cbSize = sizeof (params);
        pv.blob.pBlobData = reinterpret_cast<BYTE*> (&params);

        auto handler = Microsoft::WRL::Make<ActivationHandler>();
        ComPtr<IActivateAudioInterfaceAsyncOperation> op;
        hr = ActivateAudioInterfaceAsync (VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof (IAudioClient),
                                                  &pv, handler.Get(), &op);
        if (FAILED (hr))
            return ready.set_value (hrToString ("ActivateAudioInterfaceAsync", hr));

        // Don't let a stuck activation hang the app (the handler is ref-counted, so it's safe
        // for Windows to complete it later).
        if (WaitForSingleObject (handler->done, 3000) != WAIT_OBJECT_0)
            return ready.set_value ("Windows didn't respond to the app-capture request in time");
        if (FAILED (handler->result))
            return ready.set_value (hrToString ("Process loopback activation", handler->result));

        client = handler->client;
        }

        // 2. Ask for 48 kHz stereo float (Windows converts); fall back to 16-bit, and for a
        //    device, to its own mix format (any rate and channel count, float).
        WAVEFORMATEX fmt {};
        fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = (DWORD) AppCapture::sampleRate;
        fmt.wBitsPerSample = 32;
        fmt.nBlockAlign = (WORD) (fmt.nChannels * fmt.wBitsPerSample / 8);
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;

        const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK
                          | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        double captureRate = AppCapture::sampleRate;
        int channels = 2;

        // A mono device (VB-Audio cables are often set to 1 channel): capture it as mono and copy it
        // to both sides below, instead of leaving the mono-to-stereo split to Windows' converter,
        // which can put it on the left only.
        if (deviceMode)
        {
            WAVEFORMATEX* mix = nullptr;
            if (SUCCEEDED (client->GetMixFormat (&mix)) && mix != nullptr)
            {
                if (mix->nChannels == 1)
                {
                    channels = fmt.nChannels = 1;
                    fmt.nBlockAlign = (WORD) (fmt.nChannels * fmt.wBitsPerSample / 8);
                    fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
                }
                CoTaskMemFree (mix);
            }
        }
        // Give Windows room to retain packets through a delayed thread wakeup.
        // Capacity is not pre-roll: every event still drains all packets immediately.
        const bool processMode = ! deviceMode && ! excludeSelf;
        const REFERENCE_TIME bufferDuration = processMode ? 1000000 : (lowLatency ? 200000 : 400000);

        bool isFloat = true;
        hr = client->Initialize (AUDCLNT_SHAREMODE_SHARED, flags, bufferDuration, 0, &fmt, nullptr);
        if (FAILED (hr))
        {
            isFloat = false;
            fmt.wFormatTag = WAVE_FORMAT_PCM;
            fmt.wBitsPerSample = 16;
            fmt.nBlockAlign = (WORD) (fmt.nChannels * fmt.wBitsPerSample / 8);
            fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
            hr = client->Initialize (AUDCLNT_SHAREMODE_SHARED, flags, bufferDuration, 0, &fmt, nullptr);
        }
        if (FAILED (hr) && deviceMode)
        {
            // Some drivers refuse conversion in loopback: take the device's own (float) format.
            WAVEFORMATEX* mix = nullptr;
            if (SUCCEEDED (client->GetMixFormat (&mix)) && mix != nullptr)
            {
                const bool mixFloat = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT
                    || (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE
                        && reinterpret_cast<WAVEFORMATEXTENSIBLE*> (mix)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
                if (mixFloat && mix->wBitsPerSample == 32)
                {
                    hr = client->Initialize (AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                             bufferDuration, 0, mix, nullptr);
                    if (SUCCEEDED (hr))
                    {
                        isFloat = true;
                        captureRate = (double) mix->nSamplesPerSec;
                        channels = std::max (1, (int) mix->nChannels);
                    }
                }
                CoTaskMemFree (mix);
            }
        }
        if (FAILED (hr))
            return ready.set_value (hrToString ("IAudioClient::Initialize", hr));

        // Allocate before Start, including drivers that grant a larger buffer
        // than requested. A delayed wake must never resize the scratch arrays.
        UINT32 capacity = 0;
        client->GetBufferSize (&capacity);
        const size_t scratch = std::max<size_t> (capacity, (size_t) std::max (4096.0, captureRate * (processMode ? 0.10 : 0.08)));
        std::vector<float> left (scratch), right (scratch);
        HANDLE event = CreateEventW (nullptr, FALSE, FALSE, nullptr);
        ComPtr<IAudioCaptureClient> capture;
        if (FAILED (hr = client->SetEventHandle (event))
            || FAILED (hr = client->GetService (IID_PPV_ARGS (&capture)))
            || FAILED (hr = client->Start()))
        {
            CloseHandle (event);
            return ready.set_value (hrToString ("Starting capture", hr));
        }

        ready.set_value ({});   // success

        // 3. Capture loop
        DWORD taskIndex = 0;
        HANDLE mmcss = AvSetMmThreadCharacteristicsW (L"Pro Audio", &taskIndex);

        std::optional<AppPacketStream> app;
        if (processMode)
            app.emplace (*target, lowLatency);
        else
        {
            const double seedSec = lowLatency ? 0.004 : 0.015;
            const int seedFrames = std::clamp ((int) std::llround (captureRate * seedSec), 64, (int) left.size());
            const float* silent[2] { left.data(), right.data() };
            target->write (silent, 2, seedFrames, captureRate, true);
        }

        HANDLE wakeTimer = CreateWaitableTimerExW (nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (wakeTimer == nullptr)
            wakeTimer = CreateWaitableTimerW (nullptr, FALSE, nullptr);

        auto lastRealPacket = std::chrono::steady_clock::now();
        auto lastWriteTime  = lastRealPacket;

        while (! stopRequested.load() && ! failed.load())
        {
            // WASAPI events always win. Shorten the watchdog only when a
            // playing app is running low, never busy-poll an idle process.
            const int waitMs = app ? app->watchdogMs (lowLatency) : (lowLatency ? 5 : 10);
            if (wakeTimer != nullptr)
            {
                LARGE_INTEGER due {};
                due.QuadPart = -10000LL * waitMs;
                HANDLE handles[2] { event, wakeTimer };
                if (SetWaitableTimer (wakeTimer, &due, 0, nullptr, nullptr, FALSE))
                    WaitForMultipleObjects (2, handles, FALSE, waitMs + 5);
                else
                    WaitForSingleObject (event, waitMs);
            }
            else
            {
                WaitForSingleObject (event, waitMs);
            }

            if (stopRequested.load() || failed.load())
                break;

            UINT32 packet = 0;
            uint64_t realFramesThisTurn = 0;
            if (app) target->capturePolled();
            for (;;)
            {
                if (FAILED (capture->GetNextPacketSize (&packet)))
                {
                    failed = true;   // stream invalidated; the engine will reconnect
                    break;
                }
                if (packet == 0)
                    break;

                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD bufferFlags = 0;
                const auto result = capture->GetBuffer (&data, &frames, &bufferFlags, nullptr, nullptr);
                if (result == AUDCLNT_S_BUFFER_EMPTY)
                    break;
                if (FAILED (result))
                {
                    failed = true;
                    break;
                }

                const bool silent = (bufferFlags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr;
                for (UINT32 offset = 0; offset < frames;)
                {
                    const auto count = std::min (frames - offset, (UINT32) scratch);
                    if (! silent && isFloat)
                    {
                        const auto* f = reinterpret_cast<const float*> (data) + channels * offset;
                        const int rightCh = channels > 1 ? 1 : 0;
                        for (UINT32 i = 0; i < count; ++i) { left[i] = f[channels * i]; right[i] = f[channels * i + rightCh]; }
                    }
                    else if (! silent)
                    {
                        const auto* s = reinterpret_cast<const int16_t*> (data) + channels * offset;
                        const int rightCh = channels > 1 ? 1 : 0;
                        for (UINT32 i = 0; i < count; ++i) { left[i] = s[channels * i] / 32768.0f; right[i] = s[channels * i + rightCh] / 32768.0f; }
                    }
                    if (app)
                        app->push (left.data(), right.data(), (int) count, silent,
                                   offset == 0 && (bufferFlags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0);
                    else
                    {
                        const float* chans[2] { silent ? nullptr : left.data(), silent ? nullptr : right.data() };
                        target->write (chans, 2, (int) count, captureRate);
                    }
                    offset += count;
                }
                realFramesThisTurn += frames;
                if (FAILED (capture->ReleaseBuffer (frames)))
                {
                    failed = true;
                    break;
                }
                if (frames == 0) break;
            }

            const auto now = std::chrono::steady_clock::now();
            if (realFramesThisTurn > 0)
            {
                lastRealPacket = now;
                lastWriteTime  = now;
                continue;
            }

            const double gapSinceReal = std::chrono::duration<double> (now - lastRealPacket).count();
            if (app)
            {
                app->pollEmpty (gapSinceReal);
                continue;
            }
            // Desktop and device loopback keep their original timer clock.
            const double dt = std::chrono::duration<double> (now - lastWriteTime).count();
            if (gapSinceReal >= 0.022 && dt >= 0.008)
            {
                const int maxFrames = std::min ((int) left.size(), std::max (64, (int) (captureRate * 0.06)));
                const int frames = std::clamp ((int) std::llround (dt * captureRate), 1, maxFrames);
                std::fill (left.begin(), left.begin() + frames, 0.0f);
                std::fill (right.begin(), right.begin() + frames, 0.0f);
                const float* silent[2] { left.data(), right.data() };
                const int chunk = std::max (128, target->getWriterBlock());
                for (int offset = 0; offset < frames; offset += chunk)
                    target->write (silent, 2, std::min (chunk, frames - offset), captureRate, true);

                const auto stepNs = std::chrono::nanoseconds ((int64_t) std::llround ((double) frames / captureRate * 1.0e9));
                lastWriteTime += stepNs;
                if (now - lastWriteTime > std::chrono::milliseconds (100))
                    lastWriteTime = now;
            }
        }

        if (wakeTimer != nullptr)
            CloseHandle (wakeTimer);
        client->Stop();
        if (mmcss != nullptr)
            AvRevertMmThreadCharacteristics (mmcss);
        CloseHandle (event);
    }
};

AppCapture::AppCapture() : impl (std::make_unique<Impl>()) {}

AppCapture::~AppCapture()
{
    stop();
}

bool AppCapture::hasFailed() const noexcept
{
    return impl->failed.load();
}

bool AppCapture::start (uint32_t pid, ClockBridge& target, std::string& error, bool lowLatency)
{
    return launch (pid, false, {}, target, lowLatency, error);
}

bool AppCapture::startDesktopExcludeSelf (ClockBridge& target, std::string& error, bool lowLatency)
{
    return launch (0, true, {}, target, lowLatency, error);
}

bool AppCapture::startDevice (const std::wstring& endpointId, ClockBridge& target, std::string& error, bool lowLatency)
{
    return launch (0, false, endpointId, target, lowLatency, error);
}

bool AppCapture::launch (uint32_t pid, bool excludeSelf, const std::wstring& endpointId,
                         ClockBridge& target, bool lowLatency, std::string& error)
{
    stop();
    impl->stopRequested = false;
    impl->failed = false;

    std::promise<std::string> ready;
    auto result = ready.get_future();
    impl->thread = std::thread ([this, pid, excludeSelf, endpointId, &target, lowLatency, p = std::move (ready)]() mutable
    {
        impl->run (pid, excludeSelf, endpointId, &target, lowLatency, std::move (p));
    });

    error = result.get();
    if (! error.empty())
    {
        impl->thread.join();
        return false;
    }
    return true;
}

void AppCapture::stop()
{
    impl->stopRequested = true;
    if (impl->thread.joinable())
        impl->thread.join();
}
