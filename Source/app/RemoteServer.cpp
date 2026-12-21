#include "app/RemoteServer.h"
#include "app/AppSettings.h"
#include "app/RemotePage.h"

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
 #include <iphlpapi.h>
 #include <shellapi.h>
 #include <netfw.h>
 #include <bcrypt.h>
 #pragma comment (lib, "ole32.lib")
 #pragma comment (lib, "oleaut32.lib")
 #pragma comment (lib, "bcrypt.lib")
#endif

// SHA-1, for the WebSocket handshake (RFC 6455). JUCE 9 no longer ships a
// SHA-1 class, and the handshake needs exactly SHA-1, so this is a small
// self-contained implementation (FIPS 180-1). Test vector: SHA1("abc") =
// a9993e364706816aba3e25717850c26c9cd0d89d.
namespace
{
    struct Sha1
    {
        static juce::MemoryBlock hash (const juce::String& text)
        {
            const auto bytes = text.toRawUTF8();
            const size_t len = std::strlen (bytes);
            uint32_t h[5] { 0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u };

            auto processBlock = [&h] (const uint8_t* block)
            {
                uint32_t w[80];
                for (int i = 0; i < 16; ++i)
                    w[i] = ((uint32_t) block[i * 4] << 24) | ((uint32_t) block[i * 4 + 1] << 16)
                         | ((uint32_t) block[i * 4 + 2] << 8) | (uint32_t) block[i * 4 + 3];
                for (int i = 16; i < 80; ++i)
                {
                    const uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
                    w[i] = (x << 1) | (x >> 31);
                }
                uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
                for (int i = 0; i < 80; ++i)
                {
                    uint32_t f = 0, k = 0;
                    if (i < 20)      { f = (b & c) | (~b & d);            k = 0x5A827999u; }
                    else if (i < 40) { f = b ^ c ^ d;                     k = 0x6ED9EBA1u; }
                    else if (i < 60) { f = (b & c) | (b & d) | (c & d);   k = 0x8F1BBCDCu; }
                    else              { f = b ^ c ^ d;                     k = 0xCA62C1D6u; }
                    const uint32_t temp = ((a << 5) | (a >> 27)) + f + e + k + w[i];
                    e = d; d = c; c = (b << 30) | (b >> 2); b = a; a = temp;
                }
                h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
            };

            // Padded message: data, 0x80, zeros, 64-bit big-endian bit length.
            std::vector<uint8_t> msg (bytes, bytes + len);
            const uint64_t bitLen = (uint64_t) len * 8;
            msg.push_back (0x80);
            while (msg.size() % 64 != 56)
                msg.push_back (0);
            for (int i = 7; i >= 0; --i)
                msg.push_back ((uint8_t) (bitLen >> (i * 8)));
            for (size_t i = 0; i < msg.size(); i += 64)
                processBlock (msg.data() + i);

            juce::MemoryBlock out;
            out.setSize (20);
            for (int i = 0; i < 5; ++i)
                for (int j = 0; j < 4; ++j)
                    ((uint8_t*) out.getData())[i * 4 + j] = (uint8_t) (h[i] >> (24 - j * 8));
            return out;
        }
    };

    bool readExact (juce::StreamingSocket& s, void* dest, int numBytes)
    {
        auto* p = (uint8_t*) dest;
        int got = 0;
        while (got < numBytes)
        {
            const int n = s.read (p + got, numBytes - got, true);
            if (n <= 0)
                return false;
            got += n;
        }
        return true;
    }

    bool writeAll (juce::StreamingSocket& s, const void* src, int totalBytes)
    {
        const auto* p = static_cast<const uint8_t*> (src);
        int sent = 0;
        while (sent < totalBytes)
        {
            // No waitUntilReady here: it only try-locks the socket's read lock, which the client's own
            // thread holds while it waits in read(), so every broadcast to an idle WebSocket failed.
            // A stalled client is bounded by the send timeout set at accept instead.
            if (! s.isConnected())
                return false;
            const int n = s.write (p + sent, totalBytes - sent);
            if (n <= 0)
                return false;
            sent += n;
        }
        return true;
    }

    juce::String headerValue (const juce::String& headers, const juce::String& name)
    {
        for (auto line : juce::StringArray::fromLines (headers))
        {
            if (line.startsWithIgnoreCase (name + ":"))
                return line.fromFirstOccurrenceOf (":", false, false).trim();
        }
        return {};
    }

    juce::String queryParam (const juce::String& query, const juce::String& key)
    {
        for (auto pair : juce::StringArray::fromTokens (query, "&", ""))
        {
            const auto k = pair.upToFirstOccurrenceOf ("=", false, false);
            if (k == key)
                return juce::URL::removeEscapeChars (pair.fromFirstOccurrenceOf ("=", false, false));
        }
        return {};
    }

    bool constantTimeEquals (const juce::String& a, const juce::String& b) noexcept
    {
        const auto* ua = a.toRawUTF8();
        const auto* ub = b.toRawUTF8();
        const size_t la = std::strlen (ua);
        const size_t lb = std::strlen (ub);
        size_t diff = la ^ lb;
        const size_t n = std::min (la, lb);
        for (size_t i = 0; i < n; ++i)
            diff |= (size_t) ((uint8_t) ua[i] ^ (uint8_t) ub[i]);
        return diff == 0;
    }

    juce::String extractProvidedToken (const juce::String& head, const juce::String& query)
    {
        auto token = headerValue (head, "X-OpenMix-Token");
        if (token.isEmpty())
        {
            const auto auth = headerValue (head, "Authorization");
            if (auth.startsWithIgnoreCase ("Bearer "))
                token = auth.substring (7).trim();
        }
        if (token.isEmpty())
            token = queryParam (query, "token");
        return token.trim();
    }

    juce::String extractProvidedPin (const juce::String& head, const juce::String& query)
    {
        auto pin = headerValue (head, "X-OpenMix-Pin");
        if (pin.isEmpty())
        {
            const auto auth = headerValue (head, "Authorization");
            if (auth.startsWithIgnoreCase ("Bearer "))
                pin = auth.substring (7).trim();
        }
        if (pin.isEmpty())
            pin = queryParam (query, "pin");
        return pin.trim();
    }

    bool isPinAuthorized (const juce::String& providedPin)
    {
        if (! AppSettings::get().wsRequirePin())
            return true;
        const auto expected = AppSettings::get().wsPin();
        return expected.isNotEmpty() && constantTimeEquals (providedPin, expected);
    }

    juce::String generateRandomHexToken()
    {
        uint8_t bytes[16] {};
       #ifdef _WIN32
        if (BCryptGenRandom (nullptr, bytes, (ULONG) sizeof (bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
       #endif
        {
            auto& rng = juce::Random::getSystemRandom();
            for (auto& b : bytes)
                b = (uint8_t) rng.nextInt (256);
        }
        return juce::String::toHexString (bytes, (int) sizeof (bytes), 0);
    }
}

RemoteServer::RemoteServer (MixerEngine& e) : engine (e) {}
RemoteServer::~RemoteServer()
{
    alive->store (false);
    stop();
}

juce::StringArray RemoteServer::getReachableUrls (int portNumber)
{
    juce::StringArray preferred, secondary;
    const int p = juce::jlimit (1, 65535, portNumber);
    const juce::String suffix = AppSettings::get().wsRequirePin()
                              ? ("/?pin=" + AppSettings::get().wsPin())
                              : "/";
    auto makeUrl = [p, &suffix] (const juce::String& host) { return "http://" + host + ":" + juce::String (p) + suffix; };

   #ifdef _WIN32
    ULONG bufLen = 16384;
    std::vector<uint8_t> buf (bufLen);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*> (buf.data());
    ULONG ret = GetAdaptersAddresses (AF_INET,
                                      GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                      nullptr, addrs, &bufLen);
    if (ret == ERROR_BUFFER_OVERFLOW)
    {
        buf.resize (bufLen);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*> (buf.data());
        ret = GetAdaptersAddresses (AF_INET,
                                    GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                    nullptr, addrs, &bufLen);
    }

    if (ret == NO_ERROR)
    {
        for (auto* a = addrs; a != nullptr; a = a->Next)
        {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
                continue;

            const juce::String desc = a->Description != nullptr ? juce::String (a->Description) : juce::String();
            const juce::String friendly = a->FriendlyName != nullptr ? juce::String (a->FriendlyName) : juce::String();
            const bool virtualIf = desc.containsIgnoreCase ("Hyper-V")
                                || desc.containsIgnoreCase ("WSL")
                                || desc.containsIgnoreCase ("VMware")
                                || desc.containsIgnoreCase ("VirtualBox")
                                || desc.containsIgnoreCase ("Loopback")
                                || friendly.containsIgnoreCase ("vEthernet")
                                || friendly.containsIgnoreCase ("WSL");
            const bool physLan = (a->IfType == IF_TYPE_IEEE80211 || a->IfType == IF_TYPE_ETHERNET_CSMACD) && ! virtualIf;

            for (auto* ua = a->FirstUnicastAddress; ua != nullptr; ua = ua->Next)
            {
                if (ua->Address.lpSockaddr == nullptr || ua->Address.lpSockaddr->sa_family != AF_INET)
                    continue;
                const auto* sin = reinterpret_cast<const sockaddr_in*> (ua->Address.lpSockaddr);
                char ipStr[INET_ADDRSTRLEN] {};
                if (inet_ntop (AF_INET, &sin->sin_addr, ipStr, sizeof (ipStr)) == nullptr)
                    continue;
                const juce::String ip (ipStr);
                if (ip.startsWith ("127.") || ip.startsWith ("169.254.") || ip == "0.0.0.0")
                    continue;
                (physLan ? preferred : secondary).addIfNotAlreadyThere (makeUrl (ip));
            }
        }
    }
   #endif

    for (const auto& u : secondary)
        preferred.addIfNotAlreadyThere (u);

    const auto hostName = juce::SystemStats::getComputerName().trim();
    if (hostName.isNotEmpty())
        preferred.addIfNotAlreadyThere (makeUrl (hostName));

    if (preferred.isEmpty())
        preferred.add (makeUrl ("localhost"));

    return preferred;
}

juce::String RemoteServer::getPrimaryUrl (int portNumber)
{
    const auto urls = getReachableUrls (portNumber);
    return urls.isEmpty() ? ("http://localhost:" + juce::String (portNumber) + "/") : urls[0];
}

RemoteServer::FirewallStatus RemoteServer::getFirewallStatus()
{
   #ifdef _WIN32
    // Reads Windows Firewall through its COM API: is the firewall on for the active network, and
    // do enabled inbound rules for this exe allow it (a Block rule always wins, as in Windows)?
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
    const HRESULT init = CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);
    const bool uninit = SUCCEEDED (init);
    FirewallStatus result = FirewallStatus::unknown;
    {
        INetFwPolicy2* policy = nullptr;
        if (SUCCEEDED (CoCreateInstance (__uuidof (NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER,
                                         __uuidof (INetFwPolicy2), (void**) &policy)) && policy != nullptr)
        {
            long profiles = 0;
            policy->get_CurrentProfileTypes (&profiles);
            bool anyOn = false;
            for (long bit : { (long) NET_FW_PROFILE2_DOMAIN, (long) NET_FW_PROFILE2_PRIVATE, (long) NET_FW_PROFILE2_PUBLIC })
            {
                VARIANT_BOOL on = VARIANT_FALSE;
                if ((profiles & bit) != 0 && SUCCEEDED (policy->get_FirewallEnabled ((NET_FW_PROFILE_TYPE2) bit, &on)) && on == VARIANT_TRUE)
                    anyOn = true;
            }

            bool allow = false, block = false;
            INetFwRules* rules = nullptr;
            if (anyOn && SUCCEEDED (policy->get_Rules (&rules)) && rules != nullptr)
            {
                IUnknown* unk = nullptr;
                IEnumVARIANT* it = nullptr;
                if (SUCCEEDED (rules->get__NewEnum (&unk)) && unk != nullptr
                    && SUCCEEDED (unk->QueryInterface (__uuidof (IEnumVARIANT), (void**) &it)) && it != nullptr)
                {
                    VARIANT v;
                    VariantInit (&v);
                    while (it->Next (1, &v, nullptr) == S_OK)
                    {
                        INetFwRule* rule = nullptr;
                        if (v.vt == VT_DISPATCH && v.pdispVal != nullptr
                            && SUCCEEDED (v.pdispVal->QueryInterface (__uuidof (INetFwRule), (void**) &rule)) && rule != nullptr)
                        {
                            BSTR app = nullptr;
                            VARIANT_BOOL enabled = VARIANT_FALSE;
                            NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_OUT;
                            NET_FW_ACTION action = NET_FW_ACTION_BLOCK;
                            long ruleProfiles = 0;
                            rule->get_ApplicationName (&app);
                            rule->get_Enabled (&enabled);
                            rule->get_Direction (&dir);
                            rule->get_Action (&action);
                            rule->get_Profiles (&ruleProfiles);
                            if (app != nullptr && enabled == VARIANT_TRUE && dir == NET_FW_RULE_DIR_IN
                                && (ruleProfiles & profiles) != 0 && exe.equalsIgnoreCase (juce::String (app)))
                                (action == NET_FW_ACTION_ALLOW ? allow : block) = true;
                            if (app != nullptr)
                                SysFreeString (app);
                            rule->Release();
                        }
                        VariantClear (&v);
                    }
                    it->Release();
                }
                if (unk != nullptr)
                    unk->Release();
                rules->Release();
            }
            result = ! anyOn ? FirewallStatus::allowed
                   : block   ? FirewallStatus::blocked
                   : allow   ? FirewallStatus::allowed
                             : FirewallStatus::noRule;
            policy->Release();
        }
    }
    if (uninit)
        CoUninitialize();
    return result;
   #else
    return FirewallStatus::allowed;
   #endif
}

bool RemoteServer::allowThroughFirewall()
{
   #ifdef _WIN32
    // Replace every rule for this exe (a dismissed Windows prompt leaves a Block rule, which beats
    // any Allow) with one inbound Allow on Private and Domain networks (keep Public Wi-Fi blocked).
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
    const juce::String args = "/c netsh advfirewall firewall delete rule name=all program=\"" + exe + "\" >nul & "
                              "netsh advfirewall firewall add rule name=\"OpenMix Remote\" dir=in action=allow "
                              "program=\"" + exe + "\" enable=yes profile=private,domain";
    WCHAR sysDir[MAX_PATH] {};
    juce::String cmdExe = "cmd.exe";
    if (GetSystemDirectoryW (sysDir, MAX_PATH) > 0)
    {
        const auto full = juce::File (juce::String (sysDir)).getChildFile ("cmd.exe");
        if (full.existsAsFile())
            cmdExe = full.getFullPathName();
    }
    SHELLEXECUTEINFOW sei {};
    sei.cbSize = sizeof (sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = cmdExe.toWideCharPointer();
    sei.lpParameters = args.toWideCharPointer();
    sei.nShow = SW_HIDE;
    if (! ShellExecuteExW (&sei) || sei.hProcess == nullptr)
        return false;   // UAC declined
    WaitForSingleObject (sei.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess (sei.hProcess, &code);
    CloseHandle (sei.hProcess);
    return code == 0;
   #else
    return true;
   #endif
}

bool RemoteServer::start (int newPort, juce::String& error)
{
    if (running.load() && newPort == port)
        return true;   // already serving there: connected phones stay connected

    stop();
    {
        const std::lock_guard<std::mutex> lk (pinLimitLock);
        pinAttempts.clear();
    }
    clearAuthTokens();
    refreshCachedState();
    listener = std::make_unique<juce::StreamingSocket>();
    const juce::String address = AppSettings::hasTemporaryProfile() ? "127.0.0.1" : "0.0.0.0";
    if (! listener->createListener (newPort, address))
    {
        error = "Couldn't listen on TCP port " + juce::String (newPort) + ". Another program may be using it.";
        listener.reset();
        return false;
    }
    port = newPort == 0 ? listener->getBoundPort() : newPort;
    shouldStop.store (false);
    running.store (true);
    listenerThread = std::thread ([this] { listenLoop(); });
    juce::Logger::writeToLog ("Remote server listening on http://" + address + ":" + juce::String (port) + "/");
    return true;
}

void RemoteServer::stop()
{
    if (! running.load() && listenerThread.joinable() == false)
        return;
    shouldStop.store (true);
    running.store (false);
    // Wake the listener thread out of accept() with a dummy connection, so
    // the join below can't hang: closing a listening socket from another
    // thread does not reliably unblock accept() on Windows.
    if (port > 0)
    {
        juce::StreamingSocket wakeup;
        if (wakeup.connect ("127.0.0.1", port, 500))
            wakeup.close();
    }
    if (listenerThread.joinable())
        listenerThread.join();
    if (listener != nullptr)
        listener->close();

    // Close every connection (that unblocks their reads), then wait for their threads:
    // they use this object, so none may still be running once stop() returns.
    std::vector<std::shared_ptr<Client>> open;
    {
        const std::lock_guard<std::mutex> sl (clientsLock);
        open.swap (clients);
    }
    for (auto& c : open)
    {
        const std::lock_guard<std::mutex> wl (c->sendLock);
        if (c->socket != nullptr)
            c->socket->close();
    }
    {
        std::unique_lock<std::mutex> lk (threads->lock);
        threads->done.wait (lk, [this] { return threads->active == 0; });
    }
    clearAuthTokens();
    listener.reset();
}

bool RemoteServer::originAllowed (const juce::String& head)
{
    // Non-browser clients (Stream Deck plugins, scripts, curl) send no Origin. A browser
    // always does: only the page this server serves itself may talk to it.
    const auto origin = headerValue (head, "Origin");
    if (origin.isEmpty())
        return true;
    const auto host = headerValue (head, "Host");
    const auto originHost = origin.fromFirstOccurrenceOf ("://", false, false).upToFirstOccurrenceOf ("/", false, false);
    return host.isNotEmpty() && originHost.equalsIgnoreCase (host);
}

void RemoteServer::removeClient (const std::shared_ptr<Client>& client)
{
    {
        const std::lock_guard<std::mutex> wl (client->sendLock);   // stop() may be closing it too
        if (client->socket != nullptr)
            client->socket->close();
    }
    const std::lock_guard<std::mutex> sl (clientsLock);
    clients.erase (std::remove (clients.begin(), clients.end(), client), clients.end());
}

void RemoteServer::refreshCachedState()
{
    const auto json = remoteStateJson (engine, true, &mediaCache);
    const std::lock_guard<std::mutex> sl (stateLock);
    cachedStateJson = json;
}

juce::String RemoteServer::getCachedState() const
{
    const std::lock_guard<std::mutex> sl (stateLock);
    return cachedStateJson;
}

RemoteCallbacks RemoteServer::makeSafeCallbacks (std::weak_ptr<Client> recipient, int requestId) const
{
    RemoteCallbacks cb;
    auto a = alive;
    if (onRecord)
    {
        auto fn = onRecord;
        cb.onRecord = [a, fn] (bool on)
        {
            juce::MessageManager::callAsync ([a, fn, on] { if (a->load()) fn (on); });
        };
    }
    auto withResult = [a, recipient, requestId] (auto fn, const char* type)
    {
        return [a, fn, recipient, requestId, type]
        {
            juce::MessageManager::callAsync ([a, fn, recipient, requestId, type]
            {
                if (! a->load()) return;
                fn ([recipient, requestId, type] (bool ok, const juce::String& error)
                {
                    if (auto c = recipient.lock())
                    {
                        juce::DynamicObject::Ptr reply = new juce::DynamicObject();
                        reply->setProperty ("type", type);
                        reply->setProperty ("id", requestId);
                        reply->setProperty ("ok", ok);
                        reply->setProperty ("error", error);
                        const std::lock_guard<std::mutex> guard (c->queueLock);
                        if (c->replies.size() < 32) c->replies.add (juce::JSON::toString (juce::var (reply.get()), true));
                    }
                });
            });
        };
    };
    if (onSaveReplay) cb.onSaveReplay = withResult (onSaveReplay, "replayResult");
    if (onMarker) cb.onMarker = withResult (onMarker, "markerResult");
    if (onRecallScene)
    {
        auto fn = onRecallScene;
        cb.onRecallScene = [a, fn] (int scene)
        {
            juce::MessageManager::callAsync ([a, fn, scene] { if (a->load()) fn (scene); });
        };
    }
    return cb;
}

void RemoteServer::listenLoop()
{
    while (! shouldStop.load())
    {
        auto* raw = listener != nullptr ? listener->waitForNextConnection() : nullptr;
        if (shouldStop.load())
        {
            delete raw;
            break;
        }
        if (raw == nullptr)
        {
            juce::Thread::sleep (50);
            continue;
        }
       #ifdef _WIN32
        const DWORD sendTimeoutMs = 5000;   // a phone that stops reading can't block the UI thread's broadcast
        setsockopt ((SOCKET) raw->getRawSocketHandle(), SOL_SOCKET, SO_SNDTIMEO, (const char*) &sendTimeoutMs, sizeof (sendTimeoutMs));
       #endif
        auto client = std::make_shared<Client>();
        client->socket.reset (raw);
        {
            const std::lock_guard<std::mutex> sl (clientsLock);
            if (clients.size() >= 64)
                continue;   // client already owns the socket
            clients.push_back (client);
        }

        // The thread is counted, and stop() waits for the count to reach zero. The count
        // lives in a shared object, so signing off never touches this server.
        {
            const std::lock_guard<std::mutex> lk (threads->lock);
            ++threads->active;
        }
        std::thread ([this, client, t = threads]
        {
            handleClient (client);
            {
                const std::lock_guard<std::mutex> lk (t->lock);
                --t->active;
            }
            t->done.notify_all();
        }).detach();
    }
}

bool RemoteServer::sendText (Client& client, const juce::String& text)
{
    const std::lock_guard<std::mutex> wl (client.sendLock);
    if (client.socket == nullptr || ! client.socket->isConnected())
        return false;
    const auto bytes = text.toRawUTF8();
    const size_t len = std::strlen (bytes);
    std::vector<uint8_t> frame;
    frame.push_back (0x81);   // FIN + text opcode
    if (len < 126)
        frame.push_back ((uint8_t) len);
    else if (len < 65536)
    {
        frame.push_back (126);
        frame.push_back ((uint8_t) (len >> 8));
        frame.push_back ((uint8_t) len);
    }
    else
    {
        frame.push_back (127);
        for (int i = 7; i >= 0; --i)
            frame.push_back ((uint8_t) (len >> (i * 8)));
    }
    frame.insert (frame.end(), bytes, bytes + len);
    return writeAll (*client.socket, frame.data(), (int) frame.size());
}

void RemoteServer::broadcast (const juce::String& full, const juce::String& compact)
{
    const bool requirePin = AppSettings::get().wsRequirePin();
    const auto expectedPin = requirePin ? AppSettings::get().wsPin() : juce::String();
    const std::lock_guard<std::mutex> sl (clientsLock);
    for (const auto& c : clients)
    {
        if (! c->isWebSocket) continue;
        const bool ok = ! requirePin
                     || (c->authToken.isNotEmpty() && isAuthTokenValid (c->authToken, expectedPin))
                     || (expectedPin.isNotEmpty() && c->authPin.isNotEmpty() && constantTimeEquals (c->authPin, expectedPin));
        const std::lock_guard<std::mutex> guard (c->queueLock);
        if (! ok)
        {
            c->revoked = true;
            c->pendingState.clear();
            continue;
        }
        c->pendingState = c->compact && c->sentRevision == mediaCache.revision ? compact : full;
        c->pendingRevision = mediaCache.revision;
    }
}

void RemoteServer::broadcastStateIfChanged()
{
    if (! running.load())
        return;

    bool anyClients = false;
    bool hasWs = false;
    {
        const std::lock_guard<std::mutex> sl (clientsLock);
        anyClients = ! clients.empty();
        for (const auto& c : clients)
            if (c->isWebSocket) { hasWs = true; break; }
    }
    if (! anyClients)
        return;

    // Refresh at ~10 Hz, or at once after a remote change. Broadcast immediately on mix changes,
    // and push live meter updates (~6 Hz) while WebSocket phones are connected.
    const int changes = engine.externalChanges.load();
    const bool externalChanged = changes != lastExternalChanges;
    if (! externalChanged && ++stateRefreshTicks < 3)
        return;

    stateRefreshTicks = 0;
    lastExternalChanges = changes;
    refreshCachedState();
    const auto revision = mediaCache.revision;

    const auto mix = remoteStateJson (engine, false, &mediaCache, false);
    const auto full = getCachedState();
    const bool mixChanged = (mix != lastBroadcastMix);
    const bool metersChanged = hasWs && (++meterTickCounter >= 2) && (full != lastBroadcastFull);
    if (! mixChanged && ! metersChanged)
        return;

    const auto compact = hasWs ? remoteStateJson (engine, true, &mediaCache, false) : juce::String();
    if (revision != mediaCache.revision)
    {
        // Track analysis changed the catalog between snapshots. Send a matching
        // pair on the next tick before advancing any connection's revision.
        lastExternalChanges = -1;
        return;
    }
    lastBroadcastMix = mix;
    lastBroadcastFull = full;
    meterTickCounter = 0;
    if (hasWs)
    {
        broadcast ("{\"type\":\"state\",\"state\":" + full + "}",
                   "{\"type\":\"state\",\"state\":" + compact + "}");
    }
}

std::string RemoteServer::peerAddress (const juce::StreamingSocket& socket)
{
    auto normalize = [] (juce::String ip) -> std::string
    {
        if (ip.startsWithIgnoreCase ("::ffff:") && ip.substring (7).containsChar ('.'))
            ip = ip.substring (7);
        return ip.isNotEmpty() ? ip.toStdString() : std::string ("unknown");
    };
   #ifdef _WIN32
    sockaddr_storage addr {};
    int addrLen = (int) sizeof (addr);
    const SOCKET s = (SOCKET) socket.getRawSocketHandle();
    if (s != INVALID_SOCKET && getpeername (s, reinterpret_cast<sockaddr*> (&addr), &addrLen) == 0)
    {
        char host[NI_MAXHOST] {};
        if (getnameinfo (reinterpret_cast<const sockaddr*> (&addr), addrLen,
                         host, (DWORD) sizeof (host), nullptr, 0, NI_NUMERICHOST) == 0)
            return normalize (juce::String (host));
    }
   #endif
    return normalize (socket.getHostName());
}

int RemoteServer::checkPinRateLimit (const std::string& ip)
{
    if (! AppSettings::get().wsRequirePin())
        return 0;

    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const std::lock_guard<std::mutex> lk (pinLimitLock);
    const auto it = pinAttempts.find (ip);
    if (it == pinAttempts.end() || it->second.blockedUntilSec <= now)
        return 0;
    return juce::jmax (1, (int) std::ceil (it->second.blockedUntilSec - now));
}

void RemoteServer::recordPinResult (const std::string& ip, bool ok)
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const std::lock_guard<std::mutex> lk (pinLimitLock);
    if (ok)
    {
        pinAttempts.erase (ip);
        return;
    }

    auto it = pinAttempts.find (ip);
    if (it == pinAttempts.end() && pinAttempts.size() >= kMaxPinTrackEntries)
    {
        // Prune idle entries first; if the table is still full, evict the oldest entry.
        for (auto p = pinAttempts.begin(); p != pinAttempts.end();)
        {
            if (p->second.blockedUntilSec <= now && now - p->second.lastSeenSec > 600.0)
                p = pinAttempts.erase (p);
            else
                ++p;
        }
        if (pinAttempts.size() >= kMaxPinTrackEntries)
        {
            auto oldest = pinAttempts.begin();
            for (auto p = pinAttempts.begin(); p != pinAttempts.end(); ++p)
                if (p->second.lastSeenSec < oldest->second.lastSeenSec)
                    oldest = p;
            if (oldest != pinAttempts.end())
                pinAttempts.erase (oldest);
        }
    }

    auto& entry = pinAttempts[ip];
    entry.lastSeenSec = now;
    ++entry.failures;
    if (entry.failures >= kPinMaxFreeFailures)
    {
        const int shift = juce::jmin (entry.failures - kPinMaxFreeFailures, 6);
        entry.blockedUntilSec = now + juce::jmin (300.0, 5.0 * (double) (1 << shift));
    }
}

juce::String RemoteServer::issueAuthToken (const juce::String& currentPin)
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const auto token = generateRandomHexToken();
    const std::lock_guard<std::mutex> lk (authTokenLock);
    for (auto it = authTokens.begin(); it != authTokens.end();)
    {
        if (it->second.expiresAtSec <= now || ! constantTimeEquals (it->second.createdPin, currentPin))
            it = authTokens.erase (it);
        else
            ++it;
    }
    if (authTokens.size() >= kMaxAuthTokens)
    {
        auto oldest = authTokens.begin();
        for (auto it = authTokens.begin(); it != authTokens.end(); ++it)
            if (it->second.expiresAtSec < oldest->second.expiresAtSec)
                oldest = it;
        if (oldest != authTokens.end())
            authTokens.erase (oldest);
    }
    authTokens[token.toStdString()] = { currentPin, now + kAuthTokenTtlSec };
    return token;
}

bool RemoteServer::isAuthTokenValid (const juce::String& token, const juce::String& currentPin)
{
    if (token.isEmpty() || currentPin.isEmpty())
        return false;
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const std::lock_guard<std::mutex> lk (authTokenLock);
    const auto it = authTokens.find (token.toStdString());
    if (it == authTokens.end())
        return false;
    if (it->second.expiresAtSec <= now || ! constantTimeEquals (it->second.createdPin, currentPin))
    {
        authTokens.erase (it);
        return false;
    }
    return true;
}

void RemoteServer::clearAuthTokens()
{
    const std::lock_guard<std::mutex> lk (authTokenLock);
    authTokens.clear();
}

bool RemoteServer::isClientAuthorized (const Client& client)
{
    if (! AppSettings::get().wsRequirePin())
        return true;
    const auto expected = AppSettings::get().wsPin();
    if (expected.isEmpty())
        return false;
    if (client.authToken.isNotEmpty() && isAuthTokenValid (client.authToken, expected))
        return true;
    return client.authPin.isNotEmpty() && constantTimeEquals (client.authPin, expected);
}

juce::String RemoteServer::httpResponse (int code, const juce::String& contentType, const juce::String& body,
                                         int retryAfterSec) const
{
    const juce::String status = code == 200 ? "OK"
                              : code == 401 ? "Unauthorized"
                              : code == 403 ? "Forbidden"
                              : code == 404 ? "Not Found"
                              : code == 429 ? "Too Many Requests" : "Bad Request";
    juce::String headers = "HTTP/1.1 " + juce::String (code) + " " + status + "\r\n"
                         + "Content-Type: " + contentType + "\r\n"
                         + "Cache-Control: no-store\r\n";
    if (retryAfterSec > 0)
        headers += "Retry-After: " + juce::String (retryAfterSec) + "\r\n";
    return headers
         + "Content-Length: " + juce::String (body.getNumBytesAsUTF8()) + "\r\n"
         + "Connection: close\r\n\r\n" + body;
}

void RemoteServer::handleClient (std::shared_ptr<Client> client)
{
    struct ClientCleanup
    {
        RemoteServer& server;
        std::shared_ptr<Client> c;
        ~ClientCleanup() { server.removeClient (c); }
    } cleanup { *this, client };

    auto& socket = *client->socket;

    // Read the HTTP request head (up to 8 KB) as raw bytes; whatever arrived after the
    // blank line is the start of the body. Text is decoded as UTF-8 (names can be any
    // language).
    std::string raw;
    size_t headEnd = std::string::npos;
    {
        char buf[1024];
        while (raw.size() < 8192 && (headEnd = raw.find ("\r\n\r\n")) == std::string::npos)
        {
            if (socket.waitUntilReady (true, 5000) != 1)
                return;
            const int n = socket.read (buf, (int) sizeof (buf), false);
            if (n <= 0)
                return;
            raw.append (buf, (size_t) n);
        }
    }
    if (headEnd == std::string::npos)
        return;
    const auto head = juce::String::fromUTF8 (raw.data(), (int) headEnd + 4);
    std::string bodyBytes = raw.substr (headEnd + 4);

    // Browsers: only the page this server serves. Anything else gets nothing.
    if (! originAllowed (head))
    {
        const auto response = httpResponse (403, "text/plain", "Forbidden: requests from other websites are refused.");
        const std::lock_guard<std::mutex> wl (client->sendLock);
        writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
        return;
    }

    const auto firstLine = head.upToFirstOccurrenceOf ("\r\n", false, false);
    const auto method = firstLine.upToFirstOccurrenceOf (" ", false, false);
    const auto rawTarget = firstLine.fromFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf (" ", false, false);
    const auto path = rawTarget.containsChar ('?') ? rawTarget.upToFirstOccurrenceOf ("?", false, false) : rawTarget;
    const auto query = rawTarget.containsChar ('?') ? rawTarget.fromFirstOccurrenceOf ("?", false, false) : juce::String();
    const auto providedToken = extractProvidedToken (head, query);
    const auto providedPin = extractProvidedPin (head, query);
    const auto peerIp = peerAddress (socket);
    const bool pinRequired = AppSettings::get().wsRequirePin();
    const auto expectedPin = pinRequired ? AppSettings::get().wsPin() : juce::String();
    const bool tokenOk = ! pinRequired || (providedToken.isNotEmpty() && isAuthTokenValid (providedToken, expectedPin));
    const bool pinOk = ! pinRequired || (expectedPin.isNotEmpty() && providedPin.isNotEmpty() && constantTimeEquals (providedPin, expectedPin));
    const bool reqAuthorized = ! pinRequired || tokenOk || pinOk;
    const bool hasCredential = providedToken.isNotEmpty() || providedPin.isNotEmpty();

    // WebSocket upgrade.
    if (headerValue (head, "Upgrade").equalsIgnoreCase ("websocket"))
    {
        if (pinRequired)
        {
            if (const int waitSec = checkPinRateLimit (peerIp); waitSec > 0)
            {
                const auto body = "{\"error\":\"too_many_attempts\",\"retryAfterSec\":" + juce::String (waitSec) + "}";
                const auto response = httpResponse (429, "application/json", body, waitSec);
                const std::lock_guard<std::mutex> wl (client->sendLock);
                writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
                return;
            }
            if (! reqAuthorized)
            {
                if (hasCredential)
                    recordPinResult (peerIp, false);
                const auto response = httpResponse (401, "application/json", "{\"error\":\"pin_required\"}");
                const std::lock_guard<std::mutex> wl (client->sendLock);
                writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
                return;
            }
            recordPinResult (peerIp, true);
        }
        const auto key = headerValue (head, "Sec-WebSocket-Key");
        if (key.isEmpty())
            return;
        const auto hash = Sha1::hash (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
        const auto accept = juce::Base64::toBase64 (hash.getData(), hash.getSize());
        const juce::String response =
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
        {
            const std::lock_guard<std::mutex> wl (client->sendLock);
            if (! writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8()))
                return;
        }
        {
            const std::lock_guard<std::mutex> guard (clientsLock);
            client->authToken = tokenOk ? providedToken : juce::String();
            client->authPin = pinOk ? providedPin : juce::String();
            client->compact = juce::StringArray::fromTokens (query, "&", "").contains ("compact=1");
            client->isWebSocket = true;
        }
        if (! sendText (*client, "{\"type\":\"state\",\"state\":" + getCachedState() + "}")) return;

        // The connection thread owns writes. A slow peer can only block itself.
        while (! shouldStop.load() && socket.isConnected())
        {
            juce::String update;
            juce::StringArray replies;
            bool revoked = false;
            {
                const std::lock_guard<std::mutex> guard (client->queueLock);
                revoked = client->revoked;
                replies.swapWith (client->replies);
                std::swap (update, client->pendingState);
                if (update.isNotEmpty()) client->sentRevision = client->pendingRevision;
            }
            if (revoked)
            {
                sendText (*client, "{\"type\":\"auth_error\"}");
                break;
            }
            for (const auto& reply : replies)
                if (! sendText (*client, reply)) return;
            if (update.isNotEmpty() && ! sendText (*client, update)) break;
            const int ready = socket.waitUntilReady (true, 15);
            if (ready < 0) break;
            if (ready == 0) continue;
            uint8_t hdr[2];
            if (! readExact (socket, hdr, 2))
                break;
            const int opcode = hdr[0] & 0x0F;
            const bool masked = (hdr[1] & 0x80) != 0;
            uint64_t len = hdr[1] & 0x7F;
            if (len == 126)
            {
                uint8_t ext[2];
                if (! readExact (socket, ext, 2)) break;
                len = ((uint64_t) ext[0] << 8) | ext[1];
            }
            else if (len == 127)
            {
                uint8_t ext[8];
                if (! readExact (socket, ext, 8)) break;
                len = 0;
                for (int i = 0; i < 8; ++i) len = (len << 8) | ext[i];
            }
            if (len > 1024 * 1024)
                break;
            uint8_t mask[4] { 0, 0, 0, 0 };
            if (masked && ! readExact (socket, mask, 4))
                break;
            std::vector<uint8_t> payload ((size_t) len);
            if (len > 0 && ! readExact (socket, payload.data(), (int) len))
                break;
            if (masked)
                for (size_t i = 0; i < payload.size(); ++i)
                    payload[i] ^= mask[i % 4];

            if (opcode == 8)   // close
                break;
            if (opcode == 9)   // ping -> pong (RFC 6455: control frames max 125 bytes)
            {
                if (len > 125)
                    break;
                std::vector<uint8_t> pong { 0x8A, (uint8_t) len };
                pong.insert (pong.end(), payload.begin(), payload.end());
                const std::lock_guard<std::mutex> wl (client->sendLock);
                socket.write (pong.data(), (int) pong.size());
                continue;
            }
            if (opcode != 1)
                continue;

            if (! isClientAuthorized (*client))
            {
                sendText (*client, "{\"type\":\"auth_error\"}");
                break;
            }

            const auto text = juce::String::fromUTF8 ((const char*) payload.data(), (int) payload.size());
            juce::var parsed;
            if (juce::JSON::parse (text, parsed).failed() || ! parsed.isObject())
                continue;
            auto* obj = parsed.getDynamicObject();
            if (obj == nullptr)
                continue;
            const int requestId = (int) obj->getProperty ("id");
            const auto cb = makeSafeCallbacks (client, requestId);
            const bool ok = applyRemoteCommand (engine, obj->getProperty ("path").toString(),
                                                (float) obj->getProperty ("value"), cb);
            const auto idField = requestId > 0 ? ",\"id\":" + juce::String (requestId) : juce::String();
            sendText (*client, (ok ? "{\"type\":\"ok\"" : "{\"type\":\"error\",\"error\":\"unknown path\"") + idField + "}");
            if (ok)
            {
                auto a = alive;
                juce::MessageManager::callAsync ([this, a] { if (a->load()) broadcastStateIfChanged(); });
            }
        }
        return;
    }

    // Plain HTTP.
    juce::String body, contentType = "text/plain";
    int code = 200;
    const bool isApiPath = (path == "/api/state" || path == "/api/command" || path == "/api/media/art");
    if (isApiPath && pinRequired)
    {
        if (const int waitSec = checkPinRateLimit (peerIp); waitSec > 0)
        {
            const auto limitBody = "{\"error\":\"too_many_attempts\",\"retryAfterSec\":" + juce::String (waitSec) + "}";
            const auto response = httpResponse (429, "application/json", limitBody, waitSec);
            const std::lock_guard<std::mutex> wl (client->sendLock);
            writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
            return;
        }
        if (! reqAuthorized)
        {
            if (hasCredential)
                recordPinResult (peerIp, false);
            const auto response = httpResponse (401, "application/json", "{\"error\":\"pin_required\"}");
            const std::lock_guard<std::mutex> wl (client->sendLock);
            writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
            return;
        }
        recordPinResult (peerIp, true);
    }

    if (method == "POST" && path == "/api/auth")
    {
        contentType = "application/json";
        if (pinRequired)
        {
            if (const int waitSec = checkPinRateLimit (peerIp); waitSec > 0)
            {
                const auto limitBody = "{\"error\":\"too_many_attempts\",\"retryAfterSec\":" + juce::String (waitSec) + "}";
                const auto response = httpResponse (429, "application/json", limitBody, waitSec);
                const std::lock_guard<std::mutex> wl (client->sendLock);
                writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
                return;
            }
            const int contentLength = headerValue (head, "Content-Length").getIntValue();
            if (contentLength > 4096)
            {
                code = 400;
                body = "{\"error\":\"bad_request\"}";
            }
            else
            {
                if (contentLength > 0)
                {
                    while ((int) bodyBytes.size() < contentLength)
                    {
                        if (socket.waitUntilReady (true, 5000) != 1)
                            break;
                        char buf[1024];
                        const int n = socket.read (buf, juce::jmin ((int) sizeof (buf), contentLength - (int) bodyBytes.size()), false);
                        if (n <= 0) break;
                        bodyBytes.append (buf, (size_t) n);
                    }
                }
                juce::String candidatePin = providedPin;
                if (contentLength > 0)
                {
                    const auto jsonBody = juce::String::fromUTF8 (bodyBytes.data(), juce::jmin ((int) bodyBytes.size(), contentLength));
                    juce::var parsed;
                    if (! juce::JSON::parse (jsonBody, parsed).failed() && parsed.isObject())
                    {
                        if (auto* obj = parsed.getDynamicObject(); obj != nullptr && obj->hasProperty ("pin"))
                            candidatePin = obj->getProperty ("pin").toString().trim();
                    }
                }
                if (isPinAuthorized (candidatePin))
                {
                    recordPinResult (peerIp, true);
                    const auto tok = issueAuthToken (expectedPin);
                    body = "{\"token\":\"" + tok + "\",\"authRequired\":true,\"expiresInSec\":"
                         + juce::String ((int) kAuthTokenTtlSec) + "}";
                }
                else
                {
                    if (candidatePin.isNotEmpty())
                        recordPinResult (peerIp, false);
                    code = 401;
                    body = "{\"error\":\"pin_required\"}";
                }
            }
        }
        else
        {
            body = "{\"token\":\"\",\"authRequired\":false,\"expiresInSec\":0}";
        }
    }
    else if (method == "GET" && path == "/")
    {
        body = phonePage();
        contentType = "text/html; charset=utf-8";
    }
    else if (method == "GET" && path == "/api/media/art")
    {
        const auto tr = engine.getMediaPlayer().getActiveTrack();
        if (tr.has_value() && tr->artwork.isValid())
        {
            juce::MemoryOutputStream png;
            if (juce::PNGImageFormat().writeImageToStream (tr->artwork, png) && png.getDataSize() > 0)
            {
                const juce::String hdr =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: image/png\r\n"
                    "Cache-Control: private, max-age=30\r\n"
                    "Content-Length: " + juce::String ((int) png.getDataSize()) + "\r\n"
                    "Connection: close\r\n\r\n";
                const std::lock_guard<std::mutex> wl (client->sendLock);
                writeAll (socket, hdr.toRawUTF8(), (int) hdr.getNumBytesAsUTF8());
                writeAll (socket, png.getData(), (int) png.getDataSize());
                return;
            }
        }
        code = 404;
        body = "No artwork";
    }
    else if (method == "GET" && path == "/api/state")
    {
        body = getCachedState();
        contentType = "application/json";
    }
    else if (method == "POST" && path == "/api/command")
    {
        const int contentLength = headerValue (head, "Content-Length").getIntValue();
        if (contentLength <= 0 || contentLength > 64 * 1024)
        {
            code = 400;
            body = "{\"ok\":false}";
            contentType = "application/json";
        }
        else
        {
            while ((int) bodyBytes.size() < contentLength)
            {
                if (socket.waitUntilReady (true, 5000) != 1)
                    break;
                char buf[1024];
                const int n = socket.read (buf, juce::jmin ((int) sizeof (buf), contentLength - (int) bodyBytes.size()), false);
                if (n <= 0) break;
                bodyBytes.append (buf, (size_t) n);
            }
            const auto jsonBody = juce::String::fromUTF8 (bodyBytes.data(), juce::jmin ((int) bodyBytes.size(), contentLength));
            juce::var parsed;
            bool ok = false;
            if (! juce::JSON::parse (jsonBody, parsed).failed() && parsed.isObject())
            {
                auto* obj = parsed.getDynamicObject();
                const auto cb = makeSafeCallbacks();
                ok = obj != nullptr && applyRemoteCommand (engine, obj->getProperty ("path").toString(),
                                                           (float) obj->getProperty ("value"), cb);
            }
            body = ok ? "{\"ok\":true}" : "{\"ok\":false}";
            contentType = "application/json";
            if (ok)
            {
                auto a = alive;
                juce::MessageManager::callAsync ([this, a] { if (a->load()) broadcastStateIfChanged(); });
            }
        }
    }
    else
    {
        code = 404;
        body = "Not found. Try / for the phone remote, or /api/state.";
    }

    const auto response = httpResponse (code, contentType, body);
    const std::lock_guard<std::mutex> wl (client->sendLock);
    writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
}

juce::String RemoteServer::phonePage()
{
    return remotePageHtml();
}
