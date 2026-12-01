#include "app/RemoteServer.h"
#include "app/AppSettings.h"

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
            if (! s.isConnected() || s.waitUntilReady (false, 5000) != 1)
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

bool RemoteServer::start (int newPort, juce::String& error)
{
    if (running.load() && newPort == port)
        return true;   // already serving there: connected phones stay connected

    stop();
    refreshCachedState();
    listener = std::make_unique<juce::StreamingSocket>();
    if (! listener->createListener (newPort, "0.0.0.0"))
    {
        error = "Couldn't listen on TCP port " + juce::String (newPort) + ". Another program may be using it.";
        listener.reset();
        return false;
    }
    port = newPort;
    shouldStop.store (false);
    running.store (true);
    listenerThread = std::thread ([this] { listenLoop(); });
    juce::Logger::writeToLog ("Remote server listening on http://0.0.0.0:" + juce::String (newPort) + "/");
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
        if (! threads->done.wait_for (lk, std::chrono::seconds (5), [this] { return threads->active == 0; }))
            juce::Logger::writeToLog ("Remote server: a connection didn't close in time");
    }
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
    const auto json = remoteStateJson (engine);
    const std::lock_guard<std::mutex> sl (stateLock);
    cachedStateJson = json;
}

juce::String RemoteServer::getCachedState() const
{
    const std::lock_guard<std::mutex> sl (stateLock);
    return cachedStateJson;
}

RemoteCallbacks RemoteServer::makeSafeCallbacks() const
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
    if (onSaveReplay)
    {
        auto fn = onSaveReplay;
        cb.onSaveReplay = [a, fn]
        {
            juce::MessageManager::callAsync ([a, fn] { if (a->load()) fn(); });
        };
    }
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
        auto client = std::make_shared<Client>();
        client->socket.reset (raw);
        {
            const std::lock_guard<std::mutex> sl (clientsLock);
            if (clients.size() >= 64)
            {
                raw->close();
                delete raw;
                continue;
            }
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

void RemoteServer::broadcast (const juce::String& text)
{
    std::vector<std::shared_ptr<Client>> targets, revoked;
    const bool requirePin = AppSettings::get().wsRequirePin();
    const juce::String expectedPin = requirePin ? AppSettings::get().wsPin() : juce::String();
    {
        const std::lock_guard<std::mutex> sl (clientsLock);
        for (auto& c : clients)
        {
            if (! c->isWebSocket)
                continue;
            if (requirePin && ! constantTimeEquals (c->authPin, expectedPin))
                revoked.push_back (c);
            else
                targets.push_back (c);
        }
    }
    for (auto& r : revoked)
    {
        sendText (*r, "{\"type\":\"auth_error\"}");
        removeClient (r);
    }
    for (auto& c : targets)
        sendText (*c, text);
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

    const auto mix = remoteStateJson (engine, false);
    const auto full = getCachedState();
    const bool mixChanged = (mix != lastBroadcastMix);
    const bool metersChanged = hasWs && (++meterTickCounter >= 2) && (full != lastBroadcastFull);
    if (! mixChanged && ! metersChanged)
        return;

    lastBroadcastMix = mix;
    lastBroadcastFull = full;
    meterTickCounter = 0;
    if (hasWs)
        broadcast ("{\"type\":\"state\",\"state\":" + full + "}");
}

juce::String RemoteServer::httpResponse (int code, const juce::String& contentType, const juce::String& body) const
{
    const juce::String status = code == 200 ? "OK"
                              : code == 401 ? "Unauthorized"
                              : code == 403 ? "Forbidden"
                              : code == 404 ? "Not Found" : "Bad Request";
    return "HTTP/1.1 " + juce::String (code) + " " + status + "\r\n"
         + "Content-Type: " + contentType + "\r\n"
         + "Cache-Control: no-store\r\n"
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
    const auto providedPin = extractProvidedPin (head, query);

    // WebSocket upgrade.
    if (headerValue (head, "Upgrade").equalsIgnoreCase ("websocket"))
    {
        if (! isPinAuthorized (providedPin))
        {
            const auto response = httpResponse (401, "application/json", "{\"error\":\"pin_required\"}");
            const std::lock_guard<std::mutex> wl (client->sendLock);
            writeAll (socket, response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
            return;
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
        client->authPin = providedPin;
        client->isWebSocket = true;
        sendText (*client, "{\"type\":\"state\",\"state\":" + getCachedState() + "}");

        // Frame loop: masked client frames, text only, one message per frame.
        while (! shouldStop.load() && socket.isConnected())
        {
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

            if (! isPinAuthorized (client->authPin))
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
            const auto cb = makeSafeCallbacks();
            const bool ok = applyRemoteCommand (engine, obj->getProperty ("path").toString(),
                                                (float) obj->getProperty ("value"), cb);
            sendText (*client, ok ? "{\"type\":\"ok\"}" : "{\"type\":\"error\",\"error\":\"unknown path\"}");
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
    if (method == "GET" && path == "/")
    {
        body = phonePage();
        contentType = "text/html; charset=utf-8";
    }
    else if ((path == "/api/state" || path == "/api/command") && ! isPinAuthorized (providedPin))
    {
        code = 401;
        body = "{\"error\":\"pin_required\"}";
        contentType = "application/json";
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
    return R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="theme-color" content="#16181d">
<title>OpenMix Console Remote</title>
<style>
:root{--bg:#15171c;--panel:#1f222a;--panel2:#272b35;--well:#111317;--line:#323744;--edge:#495063;--text:#f0f2f7;--dim:#959eae;--faint:#656e80;--amber:#f0a23b;--red:#e5484d;--green:#3ec46d;--yellow:#eac545;--mono:ui-monospace,"JetBrains Mono",Consolas,monospace}
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent;user-select:none}
body{font-family:Inter,system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text);margin:0;padding:0 0 calc(28px + env(safe-area-inset-bottom));touch-action:manipulation}
header{position:sticky;top:0;z-index:30;background:rgba(31,34,42,.95);backdrop-filter:blur(10px);border-bottom:1px solid var(--line);padding:calc(8px + env(safe-area-inset-top)) 12px 9px}
.top{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:8px}
.brand{display:flex;align-items:center;gap:8px;font-weight:700;font-size:15px;letter-spacing:-.01em}
.bars{display:inline-flex;align-items:flex-end;gap:2px;height:14px}
.bars i{width:3px;background:var(--amber);border-radius:1.5px;display:block}
.bars i:nth-child(1){height:8px}.bars i:nth-child(2){height:14px}.bars i:nth-child(3){height:11px}
.tele{display:flex;align-items:center;gap:6px;font-size:11.5px}
.badge{display:inline-flex;align-items:center;gap:5px;padding:3px 8px;border-radius:999px;background:var(--well);border:1px solid var(--line);color:var(--dim);font-family:var(--mono);font-size:11px;font-variant-numeric:tabular-nums}
.dot{width:7px;height:7px;border-radius:50%;background:var(--red)}
.dot.ok{background:var(--green);box-shadow:0 0 6px rgba(62,196,109,.6)}
.ctrlbar{display:grid;grid-template-columns:repeat(6,1fr);gap:5px}
button{background:var(--panel2);color:var(--text);border:1px solid var(--edge);border-radius:7px;padding:7px 8px;font-size:12px;font-weight:600;cursor:pointer;transition:background .1s,border-color .1s}
button:active{transform:scale(.97)}
button.subtle{background:var(--well);border-color:var(--line);color:var(--dim)}
button.on{background:var(--amber);color:#141414;border-color:var(--amber)}
button.mute.on{background:var(--red);color:#fff;border-color:var(--red)}
button.solo.on{background:var(--yellow);color:#141414;border-color:var(--yellow)}
button.rec.on{background:var(--red);color:#fff;border-color:var(--red);animation:pulse 1.4s infinite}
@keyframes pulse{0%,100%{opacity:1}50%{opacity:.72}}
.ctrlbar button{padding:7px 4px;font-size:11px;white-space:nowrap}
.tabs{display:grid;grid-template-columns:repeat(4,1fr);gap:6px;padding:8px 12px 6px;position:sticky;top:82px;z-index:25;background:rgba(21,23,28,.95);backdrop-filter:blur(8px);border-bottom:1px solid rgba(50,55,68,.55)}
.tab{text-align:center;padding:8px 4px;background:var(--panel);border:1px solid var(--line);border-radius:8px;font-size:12px;color:var(--dim)}
.tab.active{background:#2b303c;color:var(--text);border-color:var(--amber)}
main{padding:6px 12px;max-width:1080px;margin:0 auto}
.view{display:none}.view.active{display:block}
.mixcols{display:grid;grid-template-columns:1fr;gap:14px}
@media(min-width:740px){.mixcols{grid-template-columns:1.15fr .85fr;align-items:start}}
h2{font-size:11px;letter-spacing:.08em;text-transform:uppercase;color:var(--dim);margin:10px 0 8px;display:flex;align-items:center;justify-content:space-between}
.card{position:relative;background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:10px 12px 10px 15px;margin-bottom:8px;overflow:hidden}
.tape{position:absolute;left:0;top:0;bottom:0;width:4px;background:var(--amber)}
.chead{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:6px}
.cname{font-weight:650;font-size:14px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;display:flex;align-items:center;gap:6px}
.ctag{font-size:9.5px;font-family:var(--mono);padding:1px 5px;border-radius:4px;background:var(--well);border:1px solid var(--line);color:var(--amber)}
.dbwrap{display:flex;align-items:center;gap:4px}
.nudge{padding:3px 7px;font-size:11px;font-family:var(--mono);border-radius:5px;background:var(--well);border-color:var(--line);color:var(--dim)}
.db{font-family:var(--mono);font-variant-numeric:tabular-nums;font-size:12px;color:var(--text);min-width:62px;text-align:right;cursor:pointer;padding:2px 4px;border-radius:4px}
.db:active{background:var(--well)}
.meter{position:relative;height:6px;background:var(--well);border:1px solid rgba(255,255,255,.05);border-radius:3px;overflow:hidden;margin-bottom:8px}
.mrms{position:absolute;left:0;top:0;bottom:0;width:0%;background:rgba(62,196,109,.38);transition:width .09s linear}
.mfill{position:absolute;left:0;top:0;bottom:0;width:0%;background:linear-gradient(90deg,var(--green) 0%,var(--green) 70%,var(--amber) 86%,var(--red) 100%);transition:width .07s linear}
.mclip{position:absolute;right:0;top:0;bottom:0;width:5px;background:transparent}
.mclip.hot{background:var(--red)}
.srow{display:flex;align-items:center;gap:7px}
input[type=range]{flex:1;height:30px;accent-color:var(--amber);margin:0}
.krow{display:flex;gap:5px;margin-top:8px;flex-wrap:wrap}
.krow button{flex:1;min-width:48px;padding:6px 6px;font-size:11px}
.fxdrawer{display:none;margin-top:8px;padding-top:8px;border-top:1px solid var(--line)}
.fxdrawer.open{display:block}
.fxrow{display:grid;grid-template-columns:repeat(5,1fr);gap:5px;margin-top:6px}
.fxrow button{padding:6px 3px;font-size:10.5px}
.gainbox{display:flex;align-items:center;gap:7px;font-size:11px;color:var(--dim)}
.pills{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:10px}
.pill{position:relative;padding:7px 12px;border-radius:999px;font-size:12px}
.pill.has::after{content:'';position:absolute;top:4px;right:5px;width:5px;height:5px;border-radius:50%;background:var(--amber)}
.pill.on.has::after{background:#111}
.padwrap{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:12px;margin-top:8px}
.modes{display:grid;grid-template-columns:repeat(5,1fr);gap:5px;margin-bottom:10px}
.modes button{position:relative;padding:7px 3px;font-size:11px}
.modes button.has::after{content:'';position:absolute;top:4px;right:4px;width:5px;height:5px;border-radius:50%;background:var(--amber)}
.modes button.on.has::after{background:#111}
.xy{position:relative;width:100%;max-width:340px;aspect-ratio:1/1;margin:0 auto;background:var(--well);border:1px solid var(--line);border-radius:10px;touch-action:none;overflow:hidden}
.xy::before,.xy::after{content:'';position:absolute;background:var(--line);pointer-events:none}
.xy::before{left:50%;top:0;bottom:0;width:1px}
.xy::after{top:50%;left:0;right:0;height:1px}
.xyring{position:absolute;left:12%;top:12%;right:12%;bottom:12%;border:1px dashed rgba(240,162,59,.35);border-radius:50%;pointer-events:none;display:none}
.xylbl{position:absolute;font-size:9.5px;font-weight:700;letter-spacing:.05em;color:var(--faint);pointer-events:none}
.xylbl.tl{top:7px;left:9px}.xylbl.tc{top:7px;left:50%;transform:translateX(-50%)}.xylbl.tr{top:7px;right:9px}
.xylbl.bl{bottom:7px;left:9px}.xylbl.bc{bottom:7px;left:50%;transform:translateX(-50%)}.xylbl.br{bottom:7px;right:9px}
.puck{position:absolute;width:24px;height:24px;border-radius:50%;background:var(--amber);border:2px solid #fff;transform:translate(-50%,-50%);box-shadow:0 2px 10px rgba(0,0,0,.6);pointer-events:none}
.readcards{display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-top:10px}
.rcard{background:var(--well);border:1px solid var(--line);border-radius:7px;padding:6px 9px}
.rcard b{display:block;font-size:9.5px;color:var(--faint);letter-spacing:.05em}
.rcard span{font-family:var(--mono);font-size:12px;color:var(--text)}
.snaprow{display:flex;gap:5px;margin-top:10px;align-items:center;flex-wrap:wrap}
.snaprow button{flex:1;min-width:44px;position:relative;padding:7px 4px}
.snaprow button.has::after{content:'';position:absolute;top:4px;right:5px;width:5px;height:5px;border-radius:50%;background:var(--amber)}
.snaprow button.on.has::after{background:#111}
select{background:var(--panel2);color:var(--text);border:1px solid var(--edge);border-radius:7px;padding:7px 8px;font-size:11px;font-weight:600}
.padgrid{display:grid;grid-template-columns:repeat(2,1fr);gap:8px}
@media(min-width:640px){.padgrid{grid-template-columns:repeat(4,1fr)}}
.padbtn{position:relative;min-height:64px;padding:10px 8px 14px;text-align:center;word-break:break-word;overflow:hidden;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:3px}
.padmode{font-size:9.5px;font-family:var(--mono);color:var(--dim);text-transform:uppercase}
.padbtn.on .padmode{color:#222}
.padprog{position:absolute;left:0;bottom:0;height:3px;background:var(--amber);width:0%}
.padbtn.on .padprog{background:#111}
.scenegrid{display:grid;grid-template-columns:repeat(2,1fr);gap:8px}
.scbtn{padding:12px 10px;text-align:left;display:flex;align-items:center;justify-content:space-between}
#pinModal{position:fixed;inset:0;z-index:100;background:rgba(12,14,18,.94);backdrop-filter:blur(10px);display:none;align-items:center;justify-content:center;padding:20px}
#pinModal.show{display:flex}
.pinbox{width:100%;max-width:320px;background:var(--panel);border:1px solid var(--line);border-radius:14px;padding:20px;text-align:center}
.pinbox h3{margin:0 0 6px;font-size:17px}
.pinbox p{margin:0 0 14px;font-size:12.5px;color:var(--dim)}
.pinbox input{width:100%;padding:11px;font-family:var(--mono);font-size:20px;letter-spacing:.25em;text-align:center;background:var(--well);color:var(--text);border:1px solid var(--edge);border-radius:8px;margin-bottom:12px}
</style></head>
<body>
<div id="pinModal">
  <div class="pinbox">
    <h3>Enter Pairing PIN</h3>
    <p>Check <b>Settings &gt; Phone Remote</b> in OpenMix (or scan the QR code to pair automatically).</p>
    <input id="pinInput" type="tel" inputmode="numeric" maxlength="8" placeholder="000000">
    <button class="on" style="width:100%;padding:10px" onclick="submitPin()">Unlock Console</button>
  </div>
</div>
<header>
  <div class="top">
    <div class="brand"><span class="bars"><i></i><i></i><i></i></span><span>OpenMix</span></div>
    <div class="tele">
      <span id="cpuBadge" class="badge" style="display:none">CPU 0%</span>
      <span class="badge"><span id="wsdot" class="dot"></span><span id="status">Connecting</span></span>
    </div>
  </div>
  <div class="ctrlbar">
    <button id="btnTalk" onclick="toggleCtrl('/openmix/talkback',state&&state.talkback)">Talk</button>
    <button id="btnDim" onclick="toggleCtrl('/openmix/monitor/dim',state&&state.monitorDim)">Dim</button>
    <button id="btnMono" onclick="toggleCtrl('/openmix/monitor/mono',state&&state.monitorMono)">Mono</button>
    <button id="btnAlt" onclick="toggleCtrl('/openmix/monitor/alt',state&&state.monitorAlt)">Alt</button>
    <button id="btnRec" class="rec" onclick="toggleCtrl('/openmix/record',state&&state.recording)">Rec</button>
    <button onclick="cmd('/openmix/replay/save',1)">Replay</button>
  </div>
</header>
<div class="tabs">
  <button class="tab active" onclick="setTab('mix',this)">Mixer</button>
  <button class="tab" onclick="setTab('pad',this)">Sends &amp; Pad</button>
  <button class="tab" onclick="setTab('sb',this)">Soundboard</button>
  <button class="tab" onclick="setTab('sc',this)">Scenes</button>
</div>
<main>
  <div id="view-mix" class="view active">
    <div class="mixcols">
      <div><h2><span>Inputs</span><span id="inCount" style="font-family:var(--mono)"></span></h2><div id="strips"></div></div>
      <div><h2><span>Outputs</span><span id="outCount" style="font-family:var(--mono)"></span></h2><div id="buses"></div></div>
    </div>
  </div>
  <div id="view-pad" class="view">
    <h2>Channel</h2><div id="padTargets" class="pills"></div>
    <div id="sendsBox" class="card" style="display:none;padding-left:12px"><h2 style="margin-top:0">Bus Sends <span style="font-weight:400;text-transform:none">(double-tap dB for 0.0)</span></h2><div id="sendsList"></div></div>
    <div class="padwrap">
      <div class="modes">
        <button id="m0" onclick="setPadMode(0)">Voice</button>
        <button id="m1" onclick="setPadMode(1)">Pan</button>
        <button id="m2" onclick="setPadMode(2)">Color</button>
        <button id="m3" onclick="setPadMode(3)">Space</button>
        <button id="m4" onclick="setPadMode(4)">3D 7.1</button>
      </div>
      <div id="xyPad" class="xy">
        <div id="xyRing" class="xyring"></div>
        <span id="lblTL" class="xylbl tl"></span><span id="lblTC" class="xylbl tc"></span><span id="lblTR" class="xylbl tr"></span>
        <span id="lblBL" class="xylbl bl"></span><span id="lblBC" class="xylbl bc"></span><span id="lblBR" class="xylbl br"></span>
        <div id="xyPuck" class="puck" style="left:50%;top:100%"></div>
      </div>
      <div class="readcards">
        <div class="rcard"><b id="rcLblA">X AXIS</b><span id="rcValA">Flat</span></div>
        <div class="rcard"><b id="rcLblB">Y AXIS</b><span id="rcValB">0%</span></div>
      </div>
      <div class="snaprow">
        <button id="sn0" onclick="tapSnap(0)">S1</button>
        <button id="sn1" onclick="tapSnap(1)">S2</button>
        <button id="sn2" onclick="tapSnap(2)">S3</button>
        <button id="sn3" onclick="tapSnap(3)">S4</button>
        <button id="btnSaveArm" class="subtle" onclick="toggleSnapMode('save')">Save</button>
        <button id="btnClrArm" class="subtle" onclick="toggleSnapMode('clear')">Clear</button>
      </div>
      <div class="srow" style="margin-top:8px;justify-content:space-between">
        <div style="display:flex;align-items:center;gap:6px">
          <span style="font-size:11px;color:var(--dim)">Glide</span>
          <select id="glideSel" onchange="setGlide(this.value)">
            <option value="0">Instant</option>
            <option value="0.25">0.25 s</option>
            <option value="0.5" selected>0.5 s</option>
            <option value="1">1.0 s</option>
            <option value="2">2.0 s</option>
            <option value="4">4.0 s</option>
          </select>
        </div>
        <button class="subtle" onclick="resetPad()">Reset Pad</button>
      </div>
    </div>
  </div>
  <div id="view-sb" class="view">
    <div class="card" style="padding-left:12px">
      <div class="srow" style="margin-bottom:8px">
        <span class="cname" style="font-size:12px">Master Vol</span>
        <input id="sbVol" type="range" min="-60" max="12" step="0.5" value="0">
        <span id="sbVolDb" class="db" onclick="cmd('/openmix/soundboard/volume',0)">0.0 dB</span>
      </div>
      <div class="srow" style="justify-content:space-between">
        <div style="display:flex;gap:6px">
          <button class="on" id="pg0" onclick="setSbPage(0)">A</button>
          <button id="pg1" onclick="setSbPage(1)">B</button>
          <button id="pg2" onclick="setSbPage(2)">C</button>
          <button id="pg3" onclick="setSbPage(3)">D</button>
        </div>
        <button class="mute on" onclick="cmd('/openmix/soundboard/stop',1)">Stop All</button>
      </div>
    </div>
    <div id="pads" class="padgrid"></div>
  </div>
  <div id="view-sc" class="view">
    <h2>Saved Mix Scenes</h2>
    <div id="scenes" class="scenegrid"></div>
  </div>
</main>
<script>
const TAPE=['#14969c','#e09b32','#d95b5b','#8e64d9','#3d82d9','#3ca861','#c95998','#6e7a8a'];
const MODE_NAMES=['1x','Restart','Loop','Hold'];
let ws=null,state=null,pollTimer=null,activeDrag=null,sbPage=0,selTarget='strip:1',snapArm='';
const openDrawers=new Set();
let pin=(()=>{
  const u=new URL(location.href);
  const qp=u.searchParams.get('pin');
  if(qp){localStorage.setItem('omx_pin',qp);u.searchParams.delete('pin');history.replaceState(null,'',u.pathname+u.search);}
  return localStorage.getItem('omx_pin')||'';
})();
function authHeaders(){const h={'Content-Type':'application/json'};if(pin)h['X-OpenMix-Pin']=pin;return h;}
function showPinModal(){document.getElementById('pinModal').classList.add('show');}
function submitPin(){
  pin=document.getElementById('pinInput').value.trim();
  localStorage.setItem('omx_pin',pin);
  document.getElementById('pinModal').classList.remove('show');
  if(ws){try{ws.close();}catch(e){}}
  connectWs();poll();
}
document.getElementById('pinInput').addEventListener('keydown',e=>{if(e.key==='Enter')submitPin();});

function fmtDb(v){return v<=-59.9?'-inf dB':(v>0?'+':'')+v.toFixed(1)+' dB';}
function meterPct(db){return db<=-60?0:Math.max(0,Math.min(100,(db+60)/60*100));}
function cmd(path,value){
  const m=JSON.stringify({path,value});
  if(ws&&ws.readyState===1)ws.send(m);
  else fetch('/api/command',{method:'POST',headers:authHeaders(),body:m}).then(r=>{if(r.status===401)showPinModal();});
}
function toggleCtrl(path,cur){cmd(path,cur?0:1);}
function setTab(id,btn){
  document.querySelectorAll('.view').forEach(v=>v.classList.remove('active'));
  document.querySelectorAll('.tab').forEach(b=>b.classList.remove('active'));
  document.getElementById('view-'+id).classList.add('active');
  btn.classList.add('active');
}
function bindSlider(rng,key,onChange){
  rng.dataset.drag=key;
  const start=()=>{activeDrag=key;};
  const end=()=>{if(activeDrag===key)activeDrag=null;};
  rng.addEventListener('pointerdown',start);rng.addEventListener('pointerup',end);rng.addEventListener('pointercancel',end);
  rng.addEventListener('touchstart',start,{passive:true});rng.addEventListener('touchend',end);
  rng.addEventListener('input',e=>onChange(parseFloat(e.target.value)));
}
function setSliderVal(rng,key,val){if(activeDrag!==key)rng.value=val;}
function setSbPage(p){
  sbPage=p;
  for(let i=0;i<4;i++)document.getElementById('pg'+i).classList.toggle('on',i===p);
  renderSoundboard();
}
function selectedPadPath(){
  const [k,id]=selTarget.split(':');
  return k==='strip'?('/openmix/strip/'+id+'/pad'):('/openmix/bus/'+id+'/pad');
}
function setPadMode(m){cmd(selectedPadPath()+'/mode',m);}
function resetPad(){cmd(selectedPadPath()+'/reset',1);}
function toggleSnapMode(m){
  snapArm=(snapArm===m)?'':m;
  document.getElementById('btnSaveArm').classList.toggle('on',snapArm==='save');
  document.getElementById('btnClrArm').classList.toggle('on',snapArm==='clear');
}
function tapSnap(i){
  const cur=getCurTarget();
  const saved=cur&&cur.obj.pad&&cur.obj.pad.savedSnapshots&&cur.obj.pad.savedSnapshots[i];
  if(snapArm==='save'){cmd(selectedPadPath()+'/save',i+1);toggleSnapMode('');return;}
  if(snapArm==='clear'){cmd(selectedPadPath()+'/clear',i+1);toggleSnapMode('');return;}
  cmd(selectedPadPath()+(saved?'/snapshot':'/save'),i+1);
}
function setGlide(v){cmd(selectedPadPath()+'/glide',parseFloat(v));}
function getCurTarget(){
  if(!state)return null;
  const [k,id]=selTarget.split(':');
  if(k==='strip')return {obj:(state.strips||[]).find(s=>String(s.index)===id)};
  return {obj:(state.buses||[]).find(b=>b.name===id)};
}
function padReadoutFor(mode,x,y){
  const y01=(y+1)*0.5;
  if(mode===0){
    const t=x<-0.06?'Lo '+Math.round(-x*100)+'%':x>0.06?'Hi '+Math.round(x*100)+'%':'Flat';
    return ['TONE TILT',t,y01<=0.5?'BRIGHTNESS':'SLAPBACK ECHO',Math.round((y01<=0.5?y01:y01-0.5)*200)+'%'];
  }
  const pan=Math.round(x*100);
  const pTxt=pan===0?'Center':(pan<0?'L ':'R ')+Math.abs(pan);
  if(mode===2){
    const u=(x+1)*0.5,v=y01;
    const w=[[1-u,1-v,'Warm'],[u,1-v,'Bright'],[1-u,v,'Radio'],[u,v,'Close']].map(c=>[c[0]*c[1],c[2]]).sort((a,b)=>b[0]-a[0]);
    return ['PRIMARY',w[0][1]+' '+Math.round(w[0][0]*100)+'%','SECONDARY',w[1][1]+' '+Math.round(w[1][0]*100)+'%'];
  }
  if(mode===3)return ['PLACEMENT',pTxt,'ROOM DISTANCE',Math.round(y01*100)+'%'];
  if(mode===4){
    const fr=-y,mag=Math.hypot(x,fr);
    if(mag<0.08)return ['AZIMUTH','In-head','SURROUND STAGE','Center'];
    const deg=Math.round(Math.atan2(x,fr)*180/Math.PI),ad=Math.abs(deg);
    const az=ad<=4?'Center 0\u00b0':ad>=176?'Rear 180\u00b0':(deg<0?'L ':'R ')+ad+'\u00b0';
    const sp=ad<=18?'C':ad<=62?(deg<0?'FL':'FR'):ad<=118?(deg<0?'SL':'SR'):ad<=165?(deg<0?'RL':'RR'):'RC';
    return ['AZIMUTH',az,'SURROUND STAGE',sp+' \u00b7 '+(fr>0.25?'Front':fr<-0.25?'Rear':'Side')];
  }
  return ['PAN',pTxt,'STEREO WIDTH',Math.round(100+y01*100)+'%'];
}
function updatePadLegends(mode){
  const L=(id,t)=>document.getElementById(id).textContent=t;
  document.getElementById('xyRing').style.display=(mode===4)?'block':'none';
  if(mode===2){L('lblTL','RADIO');L('lblTC','');L('lblTR','CLOSE MIC');L('lblBL','WARM');L('lblBC','');L('lblBR','BRIGHT');}
  else if(mode===4){L('lblTL','REAR L');L('lblTC','REAR 180\u00b0');L('lblTR','REAR R');L('lblBL','FRONT L');L('lblBC','CENTER');L('lblBR','FRONT R');}
  else if(mode===0){L('lblTL','');L('lblTC','SLAPBACK ECHO');L('lblTR','');L('lblBL','LO');L('lblBC','');L('lblBR','HI');}
  else if(mode===3){L('lblTL','');L('lblTC','DISTANT ROOM');L('lblTR','');L('lblBL','LEFT');L('lblBC','');L('lblBR','RIGHT');}
  else{L('lblTL','');L('lblTC','WIDE (200%)');L('lblTR','');L('lblBL','LEFT');L('lblBC','');L('lblBR','RIGHT');}
}
function updatePuck(x,y,mode){
  const p=document.getElementById('xyPuck');
  p.style.left=((x+1)*50)+'%';
  p.style.top=((1-y)*50)+'%';
  const cur=getCurTarget();
  const m=mode!==undefined?mode:(cur&&cur.obj.pad?cur.obj.pad.mode:0);
  updatePadLegends(m);
  const [la,va,lb,vb]=padReadoutFor(m,x,y);
  document.getElementById('rcLblA').textContent=la;document.getElementById('rcValA').textContent=va;
  document.getElementById('rcLblB').textContent=lb;document.getElementById('rcValB').textContent=vb;
}
function sendXy(cx,cy){
  const el=document.getElementById('xyPad').getBoundingClientRect();
  const x=Math.max(-1,Math.min(1,((cx-el.left)/el.width)*2-1));
  const y=Math.max(-1,Math.min(1,1-((cy-el.top)/el.height)*2));
  const base=selectedPadPath();
  cmd(base+'/x',x);cmd(base+'/y',y);
  updatePuck(x,y);
}
(()=>{
  const xy=document.getElementById('xyPad');let down=false;
  xy.addEventListener('pointerdown',e=>{down=true;xy.setPointerCapture(e.pointerId);sendXy(e.clientX,e.clientY);});
  xy.addEventListener('pointermove',e=>{if(down)sendXy(e.clientX,e.clientY);});
  xy.addEventListener('pointerup',()=>{down=false;});
  xy.addEventListener('dblclick',resetPad);
  const sb=document.getElementById('sbVol');
  bindSlider(sb,'sbVol',v=>{cmd('/openmix/soundboard/volume',v);document.getElementById('sbVolDb').textContent=fmtDb(v);});
})();
function syncStripCard(parent,st){
  const key='s'+st.index;
  let el=parent.querySelector('[data-k="'+key+'"]');
  const fxKeys=[['hpf','HPF'],['lpf','LPF'],['nr','NR'],['gate','Gate'],['eq','EQ'],['comp','Comp'],['deess','DS'],['duck','Duck'],['rev','Rev'],['lim','Lim']];
  if(!el){
    el=document.createElement('div');el.className='card';el.dataset.k=key;
    el.innerHTML='<div class="tape"></div>'
      +'<div class="chead"><span class="cname"></span><div class="dbwrap">'
      +'<button class="nudge" data-d="-0.5">-</button><span class="db" title="Tap to reset 0.0 dB"></span><button class="nudge" data-d="0.5">+</button></div></div>'
      +'<div class="meter"><div class="mrms"></div><div class="mfill"></div><div class="mclip"></div></div>'
      +'<div class="srow"><input type="range" class="fdr" min="-60" max="12" step="0.5"></div>'
      +'<div class="krow"><button class="mute">Mute</button><button class="solo">Solo</button><button class="mono">Mono</button><button class="inv">\u00d8</button><button class="fxbtn subtle">FX \u25be</button></div>'
      +'<div class="fxdrawer"><div class="gainbox"><span>Gain</span><input type="range" class="gn" min="-24" max="24" step="0.5"><span class="gdb db"></span></div>'
      +'<div class="fxrow">'+fxKeys.map(k=>'<button data-fx="'+k[0]+'">'+k[1]+'</button>').join('')+'</div></div>';
    bindSlider(el.querySelector('.fdr'),key+'f',v=>{cmd('/openmix/strip/'+st.index+'/fader',v);el.querySelector('.chead .db').textContent=fmtDb(v);});
    bindSlider(el.querySelector('.gn'),key+'g',v=>{cmd('/openmix/strip/'+st.index+'/gain',v);el.querySelector('.gdb').textContent=fmtDb(v);});
    el.querySelector('.chead .db').onclick=()=>cmd('/openmix/strip/'+st.index+'/fader',0);
    el.querySelector('.gdb').onclick=()=>cmd('/openmix/strip/'+st.index+'/gain',0);
    el.querySelectorAll('.nudge').forEach(nb=>{
      nb.onclick=()=>{const cur=parseFloat(el.querySelector('.fdr').value)||0;cmd('/openmix/strip/'+st.index+'/fader',Math.max(-60,Math.min(12,cur+parseFloat(nb.dataset.d))));};
    });
    el.querySelector('.mute').onclick=()=>cmd('/openmix/strip/'+st.index+'/mute',el.dataset.mute==='1'?0:1);
    el.querySelector('.solo').onclick=()=>cmd('/openmix/strip/'+st.index+'/solo',el.dataset.solo==='1'?0:1);
    el.querySelector('.mono').onclick=()=>cmd('/openmix/strip/'+st.index+'/mono',el.dataset.mono==='1'?0:1);
    el.querySelector('.inv').onclick=()=>cmd('/openmix/strip/'+st.index+'/invert',el.dataset.inv==='1'?0:1);
    el.querySelector('.fxbtn').onclick=()=>{
      if(openDrawers.has(key))openDrawers.delete(key);else openDrawers.add(key);
      el.querySelector('.fxdrawer').classList.toggle('open',openDrawers.has(key));
    };
    el.querySelectorAll('[data-fx]').forEach(b=>{
      b.onclick=()=>cmd('/openmix/strip/'+st.index+'/fx/'+b.dataset.fx,b.classList.contains('on')?0:1);
    });
    parent.appendChild(el);
  }
  el.dataset.mute=st.mute?'1':'0';el.dataset.solo=st.solo?'1':'0';el.dataset.mono=st.mono?'1':'0';el.dataset.inv=st.invert?'1':'0';
  el.querySelector('.tape').style.background=TAPE[(st.colour||0)%TAPE.length];
  el.querySelector('.cname').textContent=st.name;
  if(activeDrag!==key+'f')el.querySelector('.chead .db').textContent=fmtDb(st.faderDb);
  setSliderVal(el.querySelector('.fdr'),key+'f',st.faderDb);
  if(activeDrag!==key+'g')el.querySelector('.gdb').textContent=fmtDb(st.gainDb);
  setSliderVal(el.querySelector('.gn'),key+'g',st.gainDb);
  const pk=st.peakDb??-100,rm=st.rmsDb??-100;
  el.querySelector('.mfill').style.width=meterPct(pk)+'%';
  el.querySelector('.mrms').style.width=meterPct(rm)+'%';
  el.querySelector('.mclip').classList.toggle('hot',pk>=-0.2);
  el.querySelector('.mute').classList.toggle('on',!!st.mute);
  el.querySelector('.solo').classList.toggle('on',!!st.solo);
  el.querySelector('.mono').classList.toggle('on',!!st.mono);
  el.querySelector('.inv').classList.toggle('on',!!st.invert);
  let activeFx=0;
  if(st.fx){
    el.querySelectorAll('[data-fx]').forEach(b=>{const on=!!st.fx[b.dataset.fx];if(on)activeFx++;b.classList.toggle('on',on);});
  }
  const fxb=el.querySelector('.fxbtn');
  fxb.textContent='FX'+(activeFx?' ('+activeFx+')':'')+' '+(openDrawers.has(key)?'\u25b4':'\u25be');
  fxb.classList.toggle('on',activeFx>0);
  el.querySelector('.fxdrawer').classList.toggle('open',openDrawers.has(key));
}
function syncBusCard(parent,bs){
  const key='b_'+bs.name;
  let el=parent.querySelector('[data-k="'+key+'"]');
  if(!el){
    el=document.createElement('div');el.className='card';el.dataset.k=key;
    el.innerHTML='<div class="tape"></div>'
      +'<div class="chead"><span class="cname"></span><div class="dbwrap">'
      +'<button class="nudge" data-d="-0.5">-</button><span class="db" title="Tap to reset 0.0 dB"></span><button class="nudge" data-d="0.5">+</button></div></div>'
      +'<div class="meter"><div class="mrms"></div><div class="mfill"></div><div class="mclip"></div></div>'
      +'<div class="srow"><input type="range" class="fdr" min="-60" max="12" step="0.5"></div>'
      +'<div class="krow"><button class="mute">Mute</button><button class="beq">EQ</button><button class="bcmp">Comp</button><button class="norm">Norm</button><button class="tpl">-1 dBTP</button></div>';
    bindSlider(el.querySelector('.fdr'),key+'f',v=>{cmd('/openmix/bus/'+bs.name+'/fader',v);el.querySelector('.chead .db').textContent=fmtDb(v);});
    el.querySelector('.chead .db').onclick=()=>cmd('/openmix/bus/'+bs.name+'/fader',0);
    el.querySelectorAll('.nudge').forEach(nb=>{
      nb.onclick=()=>{const cur=parseFloat(el.querySelector('.fdr').value)||0;cmd('/openmix/bus/'+bs.name+'/fader',Math.max(-60,Math.min(12,cur+parseFloat(nb.dataset.d))));};
    });
    el.querySelector('.mute').onclick=()=>cmd('/openmix/bus/'+bs.name+'/mute',el.dataset.mute==='1'?0:1);
    el.querySelector('.beq').onclick=()=>cmd('/openmix/bus/'+bs.name+'/fx/eq',el.dataset.eq==='1'?0:1);
    el.querySelector('.bcmp').onclick=()=>cmd('/openmix/bus/'+bs.name+'/fx/comp',el.dataset.cmp==='1'?0:1);
    el.querySelector('.norm').onclick=()=>cmd('/openmix/bus/'+bs.name+'/norm',el.dataset.norm==='1'?0:1);
    el.querySelector('.tpl').onclick=()=>cmd('/openmix/bus/'+bs.name+'/truepeak',el.dataset.tpl==='1'?0:1);
    parent.appendChild(el);
  }
  el.dataset.mute=bs.mute?'1':'0';el.dataset.eq=bs.eqOn?'1':'0';el.dataset.cmp=bs.compOn?'1':'0';el.dataset.norm=bs.normOn?'1':'0';el.dataset.tpl=bs.truePeakLimit?'1':'0';
  el.querySelector('.tape').style.background=bs.isVirtual?'#d95b5b':'#a8982c';
  const cn=el.querySelector('.cname');
  cn.innerHTML='';
  const tSpan=document.createElement('span');tSpan.textContent=bs.displayName||bs.name;cn.appendChild(tSpan);
  if(bs.isMonitor){const tg=document.createElement('span');tg.className='ctag';tg.textContent='MON';cn.appendChild(tg);}
  if(activeDrag!==key+'f')el.querySelector('.chead .db').textContent=fmtDb(bs.faderDb);
  setSliderVal(el.querySelector('.fdr'),key+'f',bs.faderDb);
  const pk=bs.peakDb??-100,rm=bs.rmsDb??-100;
  el.querySelector('.mfill').style.width=meterPct(pk)+'%';
  el.querySelector('.mrms').style.width=meterPct(rm)+'%';
  el.querySelector('.mclip').classList.toggle('hot',pk>=-0.2);
  el.querySelector('.mute').classList.toggle('on',!!bs.mute);
  el.querySelector('.beq').classList.toggle('on',!!bs.eqOn);
  el.querySelector('.bcmp').classList.toggle('on',!!bs.compOn);
  el.querySelector('.norm').classList.toggle('on',!!bs.normOn);
  el.querySelector('.tpl').classList.toggle('on',!!bs.truePeakLimit);
}
function renderPadView(){
  if(!state)return;
  const tp=document.getElementById('padTargets');tp.innerHTML='';
  const targets=[];
  (state.strips||[]).forEach(st=>targets.push({id:'strip:'+st.index,label:st.name,obj:st,isStrip:true}));
  (state.buses||[]).forEach(bs=>targets.push({id:'bus:'+bs.name,label:bs.displayName||bs.name,obj:bs,isStrip:false}));
  if(!targets.some(t=>t.id===selTarget)&&targets.length)selTarget=targets[0].id;
  let cur=targets.find(t=>t.id===selTarget);
  targets.forEach(t=>{
    const anyPad=t.obj.pad&&(t.obj.pad.activeModes||[]).some(Boolean);
    const b=document.createElement('button');b.className='pill'+(t.id===selTarget?' on':'')+(anyPad?' has':'');
    b.textContent=t.label;b.onclick=()=>{selTarget=t.id;renderPadView();};tp.appendChild(b);
  });
  const sb=document.getElementById('sendsBox'),sl=document.getElementById('sendsList');
  if(cur&&cur.isStrip&&cur.obj.sends){
    sb.style.display='block';
    const wantKeys=cur.obj.sends.map(x=>'snd_'+cur.id+'_'+x.bus);
    Array.from(sl.children).forEach(ch=>{if(!wantKeys.includes(ch.dataset.k))ch.remove();});
    cur.obj.sends.forEach(sn=>{
      const k='snd_'+cur.id+'_'+sn.bus;
      let row=sl.querySelector('[data-k="'+k+'"]');
      if(!row){
        row=document.createElement('div');row.className='srow';row.style.marginBottom='6px';row.dataset.k=k;
        row.innerHTML='<button style="min-width:60px"></button><input type="range" min="-60" max="12" step="0.5"><span class="db" style="min-width:56px"></span>';
        row.querySelector('button').onclick=()=>cmd('/openmix/strip/'+cur.obj.index+'/send/'+sn.bus,row.dataset.on==='1'?0:1);
        row.querySelector('.db').onclick=()=>cmd('/openmix/strip/'+cur.obj.index+'/sendlevel/'+sn.bus,0);
        bindSlider(row.querySelector('input'),k,v=>{cmd('/openmix/strip/'+cur.obj.index+'/sendlevel/'+sn.bus,v);row.querySelector('.db').textContent=fmtDb(v);});
        sl.appendChild(row);
      }
      row.dataset.on=sn.on?'1':'0';
      const btn=row.querySelector('button');btn.textContent=sn.displayName||sn.bus;btn.classList.toggle('on',!!sn.on);
      setSliderVal(row.querySelector('input'),k,sn.db);
      if(activeDrag!==k)row.querySelector('.db').textContent=fmtDb(sn.db);
    });
  }else{sb.style.display='none';}
  if(cur&&cur.obj.pad){
    const p=cur.obj.pad;
    for(let m=0;m<5;m++){
      const mb=document.getElementById('m'+m);
      if(!mb)continue;
      mb.classList.toggle('on',p.mode===m);
      mb.classList.toggle('has',!!(p.activeModes&&p.activeModes[m]));
    }
    for(let s=0;s<4;s++){
      const sb=document.getElementById('sn'+s);
      const saved=!!(p.savedSnapshots&&p.savedSnapshots[s]);
      sb.classList.toggle('has',saved);
      sb.classList.toggle('on',saved&&p.activeSnapshot===s);
    }
    const gs=document.getElementById('glideSel');
    if(gs&&document.activeElement!==gs){
      const gv=p.glideSec??0.5;
      gs.value=gv<0.05?'0':gv<0.35?'0.25':gv<0.75?'0.5':gv<1.5?'1':gv<3?'2':'4';
    }
    updatePuck(p.x||0,p.y??-1,p.mode||0);
  }
}
function renderSoundboard(){
  if(!state)return;
  const vol=state.soundboardVolumeDb??0;
  setSliderVal(document.getElementById('sbVol'),'sbVol',vol);
  if(activeDrag!=='sbVol')document.getElementById('sbVolDb').textContent=fmtDb(vol);
  const p=document.getElementById('pads');
  const names=state.soundboardNames||[],playing=state.soundboardPlaying||[],modes=state.soundboardModes||[],prog=state.soundboardProgress||[];
  const base=sbPage*8;
  if(p.children.length!==8){
    p.innerHTML='';
    for(let i=0;i<8;i++){
      const btn=document.createElement('button');
      btn.className='padbtn';
      btn.innerHTML='<span class="plbl"></span><span class="padmode"></span><div class="padprog"></div>';
      btn.addEventListener('pointerdown',e=>{
        btn.setPointerCapture(e.pointerId);
        cmd('/openmix/soundboard/'+(sbPage*8+i+1)+'/play',1);
      });
      const rel=()=>cmd('/openmix/soundboard/'+(sbPage*8+i+1)+'/release',1);
      btn.addEventListener('pointerup',rel);
      btn.addEventListener('pointercancel',rel);
      p.appendChild(btn);
    }
  }
  for(let i=0;i<8;i++){
    const idx=base+i,btn=p.children[i];
    const hasName=names[idx]&&names[idx].length>0;
    btn.classList.toggle('on',!!playing[idx]);
    btn.querySelector('.plbl').textContent=hasName?names[idx]:('Pad '+(idx+1));
    btn.querySelector('.padmode').textContent=hasName?(MODE_NAMES[modes[idx]||0]||'1x'):'Empty';
    btn.querySelector('.padprog').style.width=playing[idx]?Math.round((prog[idx]||0)*100)+'%':'0%';
  }
}
function render(){
  if(!state)return;
  document.getElementById('btnTalk').classList.toggle('on',!!state.talkback);
  document.getElementById('btnDim').classList.toggle('on',!!state.monitorDim);
  document.getElementById('btnMono').classList.toggle('on',!!state.monitorMono);
  document.getElementById('btnAlt').classList.toggle('on',!!state.monitorAlt);
  document.getElementById('btnRec').classList.toggle('on',!!state.recording);
  if(typeof state.cpuPercent==='number'){
    const cb=document.getElementById('cpuBadge');
    cb.style.display='inline-flex';
    cb.textContent='CPU '+state.cpuPercent+'%';
  }

  const strips=state.strips||[],buses=state.buses||[];
  document.getElementById('inCount').textContent=strips.length+' ch';
  document.getElementById('outCount').textContent=buses.length+' bus';

  const sDiv=document.getElementById('strips');
  const sKeys=strips.map(st=>'s'+st.index);
  Array.from(sDiv.children).forEach(ch=>{if(!sKeys.includes(ch.dataset.k))ch.remove();});
  strips.forEach(st=>syncStripCard(sDiv,st));

  const bDiv=document.getElementById('buses');
  const bKeys=buses.map(bs=>'b_'+bs.name);
  Array.from(bDiv.children).forEach(ch=>{if(!bKeys.includes(ch.dataset.k))ch.remove();});
  buses.forEach(bs=>syncBusCard(bDiv,bs));

  renderPadView();
  renderSoundboard();

  const sc=document.getElementById('scenes');sc.innerHTML='';
  const scenes=state.scenes||[];
  if(!scenes.length){
    const d=document.createElement('div');d.style.color='var(--dim)';d.style.fontSize='13px';
    d.textContent='No scenes saved yet. Click New in the OpenMix header to save one.';
    sc.appendChild(d);
  }else{
    scenes.forEach((name,i)=>{
      const active=state.currentScene===i;
      const btn=document.createElement('button');btn.className='scbtn'+(active?' on':'');
      const sp=document.createElement('span');sp.textContent=name;btn.appendChild(sp);
      if(active){const tg=document.createElement('span');tg.style.fontSize='10px';tg.textContent='ACTIVE';btn.appendChild(tg);}
      btn.onclick=()=>cmd('/openmix/scene/'+(i+1),1);
      sc.appendChild(btn);
    });
  }
}
function setConn(ok,txt){
  document.getElementById('wsdot').classList.toggle('ok',ok);
  document.getElementById('status').textContent=txt;
}
function startPolling(){if(!pollTimer)pollTimer=setInterval(poll,900);}
function poll(){
  fetch('/api/state',{headers:authHeaders()}).then(r=>{
    if(r.status===401){showPinModal();throw new Error('auth');}
    return r.json();
  }).then(j=>{
    document.getElementById('pinModal').classList.remove('show');
    state=j;render();if(!ws||ws.readyState!==1)setConn(true,'HTTP');
  }).catch(e=>{if(e.message!=='auth')setConn(false,'Offline');});
}
function connectWs(){
  try{
    const q=pin?('?pin='+encodeURIComponent(pin)):'';
    ws=new WebSocket('ws://'+location.host+'/ws'+q);
    ws.onopen=()=>{document.getElementById('pinModal').classList.remove('show');setConn(true,'WS Live');};
    ws.onmessage=e=>{
      const m=JSON.parse(e.data);
      if(m.type==='auth_error'){showPinModal();ws.close();return;}
      if(m.type==='state'){state=m.state;render();}
    };
    ws.onclose=()=>{setConn(false,'Reconnecting');startPolling();setTimeout(connectWs,2000);};
    ws.onerror=()=>startPolling();
  }catch(e){startPolling();}
}
connectWs();poll();
</script></body></html>)HTML";
}
