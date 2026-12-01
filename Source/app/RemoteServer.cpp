#include "app/RemoteServer.h"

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

    juce::String headerValue (const juce::String& headers, const juce::String& name)
    {
        for (auto line : juce::StringArray::fromLines (headers))
        {
            if (line.startsWithIgnoreCase (name + ":"))
                return line.fromFirstOccurrenceOf (":", false, false).trim();
        }
        return {};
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
    auto makeUrl = [p] (const juce::String& host) { return "http://" + host + ":" + juce::String (p) + "/"; };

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
    return client.socket->write (frame.data(), (int) frame.size()) == (int) frame.size();
}

void RemoteServer::broadcast (const juce::String& text)
{
    std::vector<std::shared_ptr<Client>> targets;
    {
        const std::lock_guard<std::mutex> sl (clientsLock);
        for (auto& c : clients)
            if (c->isWebSocket)
                targets.push_back (c);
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
    const juce::String status = code == 200 ? "OK" : code == 404 ? "Not Found" : code == 403 ? "Forbidden" : "Bad Request";
    return "HTTP/1.1 " + juce::String (code) + " " + status + "\r\n"
         + "Content-Type: " + contentType + "\r\n"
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
        socket.write (response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
        return;
    }

    const auto firstLine = head.upToFirstOccurrenceOf ("\r\n", false, false);
    const auto method = firstLine.upToFirstOccurrenceOf (" ", false, false);
    const auto path = firstLine.fromFirstOccurrenceOf (" ", false, false).upToFirstOccurrenceOf (" ", false, false);

    // WebSocket upgrade.
    if (headerValue (head, "Upgrade").equalsIgnoreCase ("websocket"))
    {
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
            if (socket.write (response.toRawUTF8(), (int) response.getNumBytesAsUTF8()) <= 0)
                return;
        }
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
        contentType = "text/html";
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
    socket.write (response.toRawUTF8(), (int) response.getNumBytesAsUTF8());
}

juce::String RemoteServer::phonePage()
{
    return R"HTML(<!doctype html>
<html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>OpenMix Remote</title>
<style>
:root{--bg:#121419;--panel:#1b1e25;--well:#14171d;--line:#2d323e;--text:#eef1f6;--dim:#8e96a6;--amber:#e09b32;--red:#e5484d;--green:#3ec46d;--yellow:#e9c440}
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:var(--bg);color:var(--text);margin:0;padding:0 0 24px;touch-action:manipulation}
header{position:sticky;top:0;z-index:20;background:var(--panel);border-bottom:1px solid var(--line);padding:10px 12px}
.top{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:8px}
.brand{display:flex;align-items:center;gap:8px;font-weight:700;font-size:15px}
.dot{width:8px;height:8px;border-radius:50%;background:var(--red)}
.dot.ok{background:var(--green)}
#status{font-size:12px;color:var(--dim)}
.ctrlbar{display:flex;gap:6px;flex-wrap:wrap}
button{background:#252933;color:var(--text);border:1px solid #394050;border-radius:7px;padding:7px 11px;font-size:12px;font-weight:600;cursor:pointer}
button:active{transform:scale(.97)}
button.on{background:var(--amber);color:#111;border-color:var(--amber)}
button.mute.on{background:var(--red);color:#fff;border-color:var(--red)}
button.solo.on{background:var(--yellow);color:#111;border-color:var(--yellow)}
button.rec.on{background:var(--red);color:#fff;border-color:var(--red)}
.tabs{display:flex;gap:6px;padding:10px 12px 2px;position:sticky;top:86px;z-index:15;background:var(--bg)}
.tab{flex:1;text-align:center;padding:8px 6px;background:var(--panel);border:1px solid var(--line);border-radius:8px;font-size:12px;color:var(--dim)}
.tab.active{background:#282d38;color:var(--text);border-color:var(--amber)}
main{padding:8px 12px}
.view{display:none}.view.active{display:block}
h2{font-size:11px;letter-spacing:.08em;text-transform:uppercase;color:var(--dim);margin:14px 0 8px}
.card{background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:10px 12px;margin-bottom:8px}
.chead{display:flex;align-items:center;justify-content:space-between;gap:8px;margin-bottom:6px}
.cname{font-weight:600;font-size:14px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.db{font-family:ui-monospace,Consolas,monospace;font-variant-numeric:tabular-nums;font-size:12px;color:var(--dim);min-width:60px;text-align:right}
.meter{height:4px;background:var(--well);border-radius:3px;overflow:hidden;margin-bottom:8px}
.mfill{height:100%;width:0%;background:linear-gradient(90deg,var(--green) 0%,var(--green) 72%,var(--amber) 88%,var(--red) 100%);transition:width .08s linear}
.srow{display:flex;align-items:center;gap:8px}
input[type=range]{flex:1;height:30px;accent-color:var(--amber);margin:0}
.krow{display:flex;gap:6px;margin-top:8px;flex-wrap:wrap}
.krow button{flex:1;min-width:56px;padding:6px 8px;font-size:11px}
.fxrow{display:grid;grid-template-columns:repeat(4,1fr);gap:5px;margin-top:7px}
.fxrow button{padding:5px 4px;font-size:11px}
.snaprow{display:flex;gap:6px;margin-top:8px;align-items:center}
.snaprow button{flex:1;position:relative;padding:6px 4px}
.snaprow button.has::after{content:'';position:absolute;top:4px;right:5px;width:5px;height:5px;border-radius:50%;background:var(--amber)}
.snaprow button.on.has::after{background:#111}
select{background:#252933;color:var(--text);border:1px solid #394050;border-radius:7px;padding:6px 8px;font-size:11px;font-weight:600}
.pills{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:10px}
.pill{padding:7px 11px;border-radius:999px;font-size:12px}
.padwrap{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:12px;margin-top:8px}
.modes{display:flex;gap:6px;margin-bottom:10px}
.modes button{flex:1;position:relative}
.modes button.has::after{content:'';position:absolute;top:5px;right:6px;width:6px;height:6px;border-radius:50%;background:var(--amber)}
.modes button.on.has::after{background:#111}
.xy{position:relative;width:100%;max-width:340px;aspect-ratio:1/1;margin:0 auto;background:var(--well);border:1px solid var(--line);border-radius:10px;touch-action:none;overflow:hidden}
.xy::before,.xy::after{content:'';position:absolute;background:var(--line);pointer-events:none}
.xy::before{left:50%;top:0;bottom:0;width:1px}
.xy::after{top:50%;left:0;right:0;height:1px}
.puck{position:absolute;width:24px;height:24px;border-radius:50%;background:var(--amber);border:2px solid #fff;transform:translate(-50%,-50%);box-shadow:0 2px 8px rgba(0,0,0,.5);pointer-events:none}
.padgrid{display:grid;grid-template-columns:repeat(2,1fr);gap:8px}
.padbtn{min-height:56px;padding:8px;text-align:center;word-break:break-word}
.scenegrid{display:grid;grid-template-columns:repeat(2,1fr);gap:8px}
.gainbox{display:flex;align-items:center;gap:8px;margin-top:6px;padding-top:6px;border-top:1px solid var(--line);font-size:11px;color:var(--dim)}
</style></head>
<body>
<header>
  <div class="top">
    <div class="brand"><span id="wsdot" class="dot"></span><span>OpenMix</span></div>
    <div id="status">Connecting...</div>
  </div>
  <div class="ctrlbar">
    <button id="btnTalk" onclick="toggleCtrl('/openmix/talkback',state&&state.talkback)">Talk</button>
    <button id="btnDim" onclick="toggleCtrl('/openmix/monitor/dim',state&&state.monitorDim)">Dim</button>
    <button id="btnMono" onclick="toggleCtrl('/openmix/monitor/mono',state&&state.monitorMono)">Mono</button>
    <button id="btnRec" class="rec" onclick="toggleCtrl('/openmix/record',state&&state.recording)">Record</button>
    <button onclick="cmd('/openmix/replay/save',1)">Save Replay</button>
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
    <h2>Inputs</h2><div id="strips"></div>
    <h2>Outputs</h2><div id="buses"></div>
  </div>
  <div id="view-pad" class="view">
    <h2>Channel</h2><div id="padTargets" class="pills"></div>
    <div id="sendsBox" class="card" style="display:none"><h2 style="margin-top:0">Sends</h2><div id="sendsList"></div></div>
    <div class="padwrap">
      <div class="modes">
        <button id="m0" onclick="setPadMode(0)">Voice</button>
        <button id="m1" onclick="setPadMode(1)">Pan</button>
        <button id="m2" onclick="setPadMode(2)">Color</button>
        <button id="m3" onclick="setPadMode(3)">Space</button>
        <button id="m4" onclick="setPadMode(4)">3D 7.1</button>
      </div>
      <div id="xyPad" class="xy"><div id="xyPuck" class="puck" style="left:50%;top:100%"></div></div>
      <div class="srow" style="margin-top:10px;justify-content:space-between">
        <span id="xyReadout" class="db" style="text-align:left">X 0.00  Y -1.00</span>
        <button onclick="resetPad()">Reset Pad</button>
      </div>
      <div class="snaprow">
        <button id="sn0" onclick="trigSnap(0)">S1</button>
        <button id="sn1" onclick="trigSnap(1)">S2</button>
        <button id="sn2" onclick="trigSnap(2)">S3</button>
        <button id="sn3" onclick="trigSnap(3)">S4</button>
        <select id="glideSel" onchange="setGlide(this.value)">
          <option value="0">Instant</option>
          <option value="0.25">0.25 s</option>
          <option value="0.5" selected>0.5 s</option>
          <option value="1">1.0 s</option>
          <option value="2">2.0 s</option>
          <option value="4">4.0 s</option>
        </select>
      </div>
    </div>
  </div>
  <div id="view-sb" class="view">
    <div class="card">
      <div class="srow" style="margin-bottom:8px">
        <span class="cname" style="font-size:12px">Soundboard Vol</span>
        <input id="sbVol" type="range" min="-60" max="12" step="0.5" value="0" data-drag="sbVol">
        <span id="sbVolDb" class="db">0.0 dB</span>
      </div>
      <div class="srow" style="justify-content:space-between">
        <div style="display:flex;gap:6px">
          <button class="on" id="pg0" onclick="setSbPage(0)">A</button>
          <button id="pg1" onclick="setSbPage(1)">B</button>
          <button id="pg2" onclick="setSbPage(2)">C</button>
          <button id="pg3" onclick="setSbPage(3)">D</button>
        </div>
        <button class="mute" onclick="cmd('/openmix/soundboard/stop',1)">Stop all</button>
      </div>
    </div>
    <div id="pads" class="padgrid"></div>
  </div>
  <div id="view-sc" class="view">
    <h2>Scenes</h2>
    <div id="scenes" class="scenegrid"></div>
  </div>
</main>
<script>
let ws=null,state=null,pollTimer=null,activeDrag=null,sbPage=0,selTarget='strip:1';
const sliders={};
function fmtDb(v){return v<=-59.9?'-inf dB':(v>0?'+':'')+v.toFixed(1)+' dB';}
function meterPct(db){return db<=-60?0:Math.max(0,Math.min(100,(db+60)/60*100));}
function cmd(path,value){
  const m=JSON.stringify({path,value});
  if(ws&&ws.readyState===1)ws.send(m);
  else fetch('/api/command',{method:'POST',headers:{'Content-Type':'application/json'},body:m});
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
  rng.addEventListener('pointerdown',()=>{activeDrag=key;});
  rng.addEventListener('pointerup',()=>{if(activeDrag===key)activeDrag=null;});
  rng.addEventListener('pointercancel',()=>{if(activeDrag===key)activeDrag=null;});
  rng.addEventListener('touchstart',()=>{activeDrag=key;},{passive:true});
  rng.addEventListener('touchend',()=>{if(activeDrag===key)activeDrag=null;});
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
function trigSnap(i){
  const cur=getCurTarget();
  const saved=cur&&cur.obj.pad&&cur.obj.pad.savedSnapshots&&cur.obj.pad.savedSnapshots[i];
  cmd(selectedPadPath()+(saved?'/snapshot':'/save'),i+1);
}
function setGlide(v){cmd(selectedPadPath()+'/glide',parseFloat(v));}
function getCurTarget(){
  if(!state)return null;
  const [k,id]=selTarget.split(':');
  if(k==='strip')return {obj:(state.strips||[]).find(s=>String(s.index)===id)};
  return {obj:(state.buses||[]).find(b=>b.name===id)};
}
function sendXy(cx,cy){
  const el=document.getElementById('xyPad').getBoundingClientRect();
  const x=Math.max(-1,Math.min(1,((cx-el.left)/el.width)*2-1));
  const y=Math.max(-1,Math.min(1,1-((cy-el.top)/el.height)*2));
  const base=selectedPadPath();
  cmd(base+'/x',x);cmd(base+'/y',y);
  updatePuck(x,y);
}
function updatePuck(x,y){
  const p=document.getElementById('xyPuck');
  p.style.left=((x+1)*50)+'%';
  p.style.top=((1-y)*50)+'%';
  document.getElementById('xyReadout').textContent='X '+x.toFixed(2)+'  Y '+y.toFixed(2);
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
function ensureCard(parent,key,html){
  let el=parent.querySelector('[data-k="'+key+'"]');
  if(!el){el=document.createElement('div');el.className='card';el.dataset.k=key;el.innerHTML=html;parent.appendChild(el);}
  return el;
}
function syncStripCard(parent,st){
  const key='s'+st.index;
  let el=parent.querySelector('[data-k="'+key+'"]');
  const fxKeys=[['nr','NR'],['gate','Gate'],['eq','EQ'],['comp','Comp'],['deess','DS'],['duck','Duck'],['rev','Rev'],['lim','Lim']];
  if(!el){
    el=document.createElement('div');el.className='card';el.dataset.k=key;
    el.innerHTML='<div class="chead"><span class="cname"></span><span class="db"></span></div>'
      +'<div class="meter"><div class="mfill"></div></div>'
      +'<div class="srow"><input type="range" class="fdr" min="-60" max="12" step="0.5"><button class="mute">Mute</button><button class="solo">Solo</button></div>'
      +'<div class="gainbox"><span>Gain</span><input type="range" class="gn" min="-24" max="24" step="0.5"><span class="gdb db"></span></div>'
      +'<div class="fxrow">'+fxKeys.map(k=>'<button data-fx="'+k[0]+'">'+k[1]+'</button>').join('')+'</div>';
    bindSlider(el.querySelector('.fdr'),key+'f',v=>{cmd('/openmix/strip/'+st.index+'/fader',v);el.querySelector('.chead .db').textContent=fmtDb(v);});
    bindSlider(el.querySelector('.gn'),key+'g',v=>{cmd('/openmix/strip/'+st.index+'/gain',v);el.querySelector('.gdb').textContent=fmtDb(v);});
    el.querySelector('.mute').onclick=()=>cmd('/openmix/strip/'+st.index+'/mute',el.dataset.mute==='1'?0:1);
    el.querySelector('.solo').onclick=()=>cmd('/openmix/strip/'+st.index+'/solo',el.dataset.solo==='1'?0:1);
    el.querySelectorAll('[data-fx]').forEach(b=>{
      b.onclick=()=>cmd('/openmix/strip/'+st.index+'/fx/'+b.dataset.fx,b.classList.contains('on')?0:1);
    });
    parent.appendChild(el);
  }
  el.dataset.mute=st.mute?'1':'0';el.dataset.solo=st.solo?'1':'0';
  el.querySelector('.cname').textContent=st.name;
  if(activeDrag!==key+'f')el.querySelector('.chead .db').textContent=fmtDb(st.faderDb);
  setSliderVal(el.querySelector('.fdr'),key+'f',st.faderDb);
  if(activeDrag!==key+'g')el.querySelector('.gdb').textContent=fmtDb(st.gainDb);
  setSliderVal(el.querySelector('.gn'),key+'g',st.gainDb);
  el.querySelector('.mfill').style.width=meterPct(st.peakDb??-100)+'%';
  el.querySelector('.mute').classList.toggle('on',!!st.mute);
  el.querySelector('.solo').classList.toggle('on',!!st.solo);
  if(st.fx)el.querySelectorAll('[data-fx]').forEach(b=>b.classList.toggle('on',!!st.fx[b.dataset.fx]));
}
function syncBusCard(parent,bs){
  const key='b_'+bs.name;
  let el=parent.querySelector('[data-k="'+key+'"]');
  if(!el){
    el=document.createElement('div');el.className='card';el.dataset.k=key;
    el.innerHTML='<div class="chead"><span class="cname"></span><span class="db"></span></div>'
      +'<div class="meter"><div class="mfill"></div></div>'
      +'<div class="srow"><input type="range" class="fdr" min="-60" max="12" step="0.5"><button class="mute">Mute</button></div>'
      +'<div class="krow"><button class="norm">Norm</button><button class="tpl">Limit</button></div>';
    bindSlider(el.querySelector('.fdr'),key+'f',v=>{cmd('/openmix/bus/'+bs.name+'/fader',v);el.querySelector('.chead .db').textContent=fmtDb(v);});
    el.querySelector('.mute').onclick=()=>cmd('/openmix/bus/'+bs.name+'/mute',el.dataset.mute==='1'?0:1);
    el.querySelector('.norm').onclick=()=>cmd('/openmix/bus/'+bs.name+'/norm',el.dataset.norm==='1'?0:1);
    el.querySelector('.tpl').onclick=()=>cmd('/openmix/bus/'+bs.name+'/truepeak',el.dataset.tpl==='1'?0:1);
    parent.appendChild(el);
  }
  el.dataset.mute=bs.mute?'1':'0';el.dataset.norm=bs.normOn?'1':'0';el.dataset.tpl=bs.truePeakLimit?'1':'0';
  el.querySelector('.cname').textContent=(bs.displayName||bs.name)+(bs.isMonitor?' [MON]':'');
  if(activeDrag!==key+'f')el.querySelector('.chead .db').textContent=fmtDb(bs.faderDb);
  setSliderVal(el.querySelector('.fdr'),key+'f',bs.faderDb);
  el.querySelector('.mfill').style.width=meterPct(bs.peakDb??-100)+'%';
  el.querySelector('.mute').classList.toggle('on',!!bs.mute);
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
    const b=document.createElement('button');b.className='pill'+(t.id===selTarget?' on':'');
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
        row.innerHTML='<button style="min-width:56px"></button><input type="range" min="-60" max="12" step="0.5"><span class="db" style="min-width:54px"></span>';
        row.querySelector('button').onclick=()=>cmd('/openmix/strip/'+cur.obj.index+'/send/'+sn.bus,row.dataset.on==='1'?0:1);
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
    updatePuck(p.x||0,p.y??-1);
  }
}
function renderSoundboard(){
  if(!state)return;
  const vol=state.soundboardVolumeDb??0;
  setSliderVal(document.getElementById('sbVol'),'sbVol',vol);
  if(activeDrag!=='sbVol')document.getElementById('sbVolDb').textContent=fmtDb(vol);
  const p=document.getElementById('pads');p.innerHTML='';
  const names=state.soundboardNames||[],playing=state.soundboardPlaying||[];
  const base=sbPage*8;
  for(let i=0;i<8;i++){
    const idx=base+i;
    const btn=document.createElement('button');
    btn.className='padbtn'+(playing[idx]?' on':'');
    btn.textContent=(names[idx]&&names[idx].length)?names[idx]:('Pad '+(idx+1));
    btn.onclick=()=>cmd('/openmix/soundboard/'+(idx+1)+'/play',1);
    p.appendChild(btn);
  }
}
function render(){
  if(!state)return;
  document.getElementById('btnTalk').classList.toggle('on',!!state.talkback);
  document.getElementById('btnDim').classList.toggle('on',!!state.monitorDim);
  document.getElementById('btnMono').classList.toggle('on',!!state.monitorMono);
  document.getElementById('btnRec').classList.toggle('on',!!state.recording);

  const sDiv=document.getElementById('strips');
  const sKeys=(state.strips||[]).map(st=>'s'+st.index);
  Array.from(sDiv.children).forEach(ch=>{if(!sKeys.includes(ch.dataset.k))ch.remove();});
  (state.strips||[]).forEach(st=>syncStripCard(sDiv,st));

  const bDiv=document.getElementById('buses');
  const bKeys=(state.buses||[]).map(bs=>'b_'+bs.name);
  Array.from(bDiv.children).forEach(ch=>{if(!bKeys.includes(ch.dataset.k))ch.remove();});
  (state.buses||[]).forEach(bs=>syncBusCard(bDiv,bs));

  renderPadView();
  renderSoundboard();

  const sc=document.getElementById('scenes');sc.innerHTML='';
  (state.scenes||[]).forEach((name,i)=>{
    const btn=document.createElement('button');btn.textContent=name;
    btn.onclick=()=>cmd('/openmix/scene/'+(i+1),1);sc.appendChild(btn);
  });
}
function setConn(ok,txt){
  document.getElementById('wsdot').classList.toggle('ok',ok);
  document.getElementById('status').textContent=txt;
}
function startPolling(){if(!pollTimer)pollTimer=setInterval(poll,800);}
function poll(){
  fetch('/api/state').then(r=>r.json()).then(j=>{state=j;render();if(!ws||ws.readyState!==1)setConn(true,'Connected (HTTP)');})
  .catch(()=>setConn(false,'Disconnected'));
}
function connectWs(){
  try{
    ws=new WebSocket('ws://'+location.host+'/ws');
    ws.onopen=()=>setConn(true,'Live (WebSocket)');
    ws.onmessage=e=>{const m=JSON.parse(e.data);if(m.type==='state'){state=m.state;render();}};
    ws.onclose=()=>{setConn(false,'Reconnecting...');startPolling();setTimeout(connectWs,2000);};
    ws.onerror=()=>startPolling();
  }catch(e){startPolling();}
}
connectWs();poll();
</script></body></html>)HTML";
}
