#pragma once

#include <JuceHeader.h>
#include "engine/MixerEngine.h"
#include "app/RemoteCommands.h"

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

// Phone / browser remote and WebSocket API. Off by default.
//
//   http://<this PC>:<port>/            phone remote (faders, mutes, soundboard, scenes)
//   GET  /api/state                   the mixer's state as JSON (see remoteStateJson)
//   POST /api/command  {"path": "/openmix/strip/1/fader", "value": -6}
//   ws://<this PC>:<port>/ws          WebSocket: send {"path": ..., "value": ...},
//                                      receive {"type": "state", "state": {...}}
//
// Paths are the ones in RemoteCommands.h; the Stream Deck plugin in streamdeck/
// talks to this WebSocket too.
// Only enable it on a network you trust: anyone on it can move faders and
// start recordings while it is on. Browsers are held to the page this server
// serves: a request carrying an Origin from any other site is refused, so a
// web page open on this PC can't drive the mixer through localhost.
//
// Threads: one listener thread plus one thread per connection. stop() closes
// every socket and waits for all of them, so none outlives the server.
class RemoteServer
{
public:
    explicit RemoteServer (MixerEngine&);
    ~RemoteServer();

    bool start (int port, juce::String& error);
    void stop();
    bool isRunning() const noexcept { return running.load(); }
    int getPort() const noexcept { return port; }

    // Discovers local LAN URLs (e.g. http://192.168.1.42:8080/) a phone can open.
    static juce::StringArray getReachableUrls (int port);
    static juce::String getPrimaryUrl (int port);

    // Adds an inbound Windows Firewall allow rule for this exe on Private and Domain networks
    // (UAC prompt). Public Wi-Fi stays blocked. Returns false if declined or netsh failed.
    static bool allowThroughFirewall();

    // Whether Windows Firewall lets phones reach this exe on the active network (message thread;
    // reads the rule list, a few ms). unknown if the firewall API can't be read.
    enum class FirewallStatus { allowed, noRule, blocked, unknown };
    static FirewallStatus getFirewallStatus();

    // Called from the UI timer: sends the state to every WebSocket client when the
    // mix changed, wherever it changed (desktop UI, hotkeys, another phone or WebSocket client).
    void broadcastStateIfChanged();

    std::function<void (bool)> onRecord;
    using ReplayResult = std::function<void (bool, juce::String)>;
    std::function<void (ReplayResult)> onSaveReplay, onMarker;
    std::function<void (int scene)> onRecallScene;

private:
    struct Client
    {
        std::unique_ptr<juce::StreamingSocket> socket;
        std::mutex sendLock;
        // Only the connection thread writes to its socket. Newer snapshots
        // replace stale ones, while command responses remain ordered.
        std::mutex queueLock;
        juce::String pendingState;
        juce::StringArray replies;
        bool isWebSocket = false, compact = false, revoked = false;
        juce::uint64 sentRevision = UINT64_MAX, pendingRevision = UINT64_MAX;
        juce::String authPin, authToken;
    };

    // Connection threads still running. Shared with the threads themselves, so the last
    // thread can sign off safely even while the server is being destroyed.
    struct ThreadCount
    {
        std::mutex lock;
        std::condition_variable done;
        int active = 0;
    };

    static constexpr int kPinMaxFreeFailures = 5;
    static constexpr size_t kMaxPinTrackEntries = 256;
    static constexpr size_t kMaxAuthTokens = 64;
    static constexpr double kAuthTokenTtlSec = 12.0 * 3600.0;

    struct PinAttempt
    {
        int failures = 0;
        double blockedUntilSec = 0.0;
        double lastSeenSec = 0.0;
    };

    struct AuthToken
    {
        juce::String createdPin;
        double expiresAtSec = 0.0;
    };

    int checkPinRateLimit (const std::string& ip);
    void recordPinResult (const std::string& ip, bool ok);
    juce::String issueAuthToken (const juce::String& currentPin);
    bool isAuthTokenValid (const juce::String& token, const juce::String& currentPin);
    void clearAuthTokens();
    bool isClientAuthorized (const Client& client);
    static std::string peerAddress (const juce::StreamingSocket& socket);

    void listenLoop();
    void handleClient (std::shared_ptr<Client>);
    static bool originAllowed (const juce::String& head);
    void removeClient (const std::shared_ptr<Client>&);
    void refreshCachedState();
    juce::String getCachedState() const;
    RemoteCallbacks makeSafeCallbacks (std::weak_ptr<Client> recipient = {}, int requestId = 0) const;
    bool sendText (Client&, const juce::String& text);
    void broadcast (const juce::String& full, const juce::String& compact);
    juce::String httpResponse (int code, const juce::String& contentType, const juce::String& body,
                               int retryAfterSec = 0) const;
    static juce::String phonePage();

    MixerEngine& engine;
    std::atomic<bool> running { false };
    std::atomic<bool> shouldStop { false };
    int port = 0;
    int lastExternalChanges = -1;
    int stateRefreshTicks = 0;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    std::unique_ptr<juce::StreamingSocket> listener;
    std::thread listenerThread;
    std::mutex clientsLock;
    std::vector<std::shared_ptr<Client>> clients;
    std::mutex pinLimitLock;
    std::unordered_map<std::string, PinAttempt> pinAttempts;
    std::mutex authTokenLock;
    std::unordered_map<std::string, AuthToken> authTokens;
    std::shared_ptr<ThreadCount> threads = std::make_shared<ThreadCount>();
    mutable std::mutex stateLock;
    juce::String cachedStateJson;
    RemoteMediaCache mediaCache;
    juce::String lastBroadcastMix;   // state without meters, as last sent (message thread)
    juce::String lastBroadcastFull;  // full state incl. meters, for live meter updates
    int meterTickCounter = 0;
};
