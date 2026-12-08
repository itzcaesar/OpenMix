#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <functional>
#include <vector>

// Connects to OBS Studio's built-in obs-websocket v5 server (default localhost:4455).
// Automatically engages DMCA-Safe bus muting when OBS goes live and optionally
// mirrors program scene changes between OBS and OpenMix.
class ObsClient : private juce::Thread
{
public:
    ObsClient();
    ~ObsClient() override;

    void configure (bool enabled, juce::String host, int port, juce::String password,
                    bool autoDmcaOnStream, bool syncScenes);

    bool isEnabled() const noexcept { return enabledFlag.load (std::memory_order_acquire); }
    bool isConnected() const noexcept { return connectedFlag.load (std::memory_order_acquire); }
    bool isStreaming() const noexcept { return streamingFlag.load (std::memory_order_acquire); }
    juce::String getCurrentScene() const;
    juce::String getLastError() const;

    // Tell OBS to switch its active Program scene (used when OpenMix switches scenes).
    void sendSwitchScene (const juce::String& sceneName);

    // Callbacks (always delivered asynchronously on the JUCE Message thread).
    std::function<void()> onStatusChanged;
    std::function<void (bool streaming)> onStreamStateChanged;
    std::function<void (const juce::String& sceneName)> onObsSceneChanged;

    // Protocol & framing helpers (exposed cleanly for unit testing).
    static juce::String computeV5AuthString (const juce::String& password,
                                             const juce::String& salt,
                                             const juce::String& challenge);
    static juce::MemoryBlock encodeClientFrame (uint8_t opcode, const void* payload, size_t len);
    static bool tryParseServerFrame (const std::vector<uint8_t>& rxBuf, uint8_t& outOpcode,
                                     juce::MemoryBlock& outPayload, size_t& outConsumed,
                                     bool* outFin = nullptr);
    static juce::String describeCloseFrame (const void* payload, size_t len);
    void processJsonMessageForTest (const juce::String& jsonText);

private:
    void run() override;
    bool connectAndHandshake();
    void handleServerText (const juce::String& jsonText);
    bool sendJson (const juce::var& obj);
    bool sendRawFrame (uint8_t opcode, const void* data, size_t size);
    void setError (const juce::String& err);
    void notifyStatus();

    mutable juce::CriticalSection lock;
    bool cfgEnabled = false;
    juce::String cfgHost { "127.0.0.1" };
    int cfgPort = 4455;
    juce::String cfgPassword;
    bool cfgAutoDmca = true;
    bool cfgSyncScenes = false;
    juce::uint64 configGeneration = 0;

    juce::String currentScene;
    juce::String lastError;
    juce::String suppressEchoScene;

    std::atomic<bool> enabledFlag { false };
    std::atomic<bool> connectedFlag { false };
    std::atomic<bool> streamingFlag { false };
    std::atomic<int> nextReqId { 1 };

    juce::CriticalSection txLock;
    std::unique_ptr<juce::StreamingSocket> socket;
};
