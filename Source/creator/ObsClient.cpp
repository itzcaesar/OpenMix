#include "creator/ObsClient.h"

namespace
{
    juce::String sha256Base64 (const juce::String& input)
    {
        const juce::SHA256 hash (input.toUTF8());
        const auto bytes = hash.getRawData();
        return juce::Base64::toBase64 (bytes.getData(), (size_t) bytes.getSize());
    }

    juce::String buildHttpUpgradeRequest (const juce::String& host, int port)
    {
        juce::Random rng;
        uint8_t keyBytes[16] {};
        for (auto& b : keyBytes)
            b = (uint8_t) rng.nextInt (256);
        const auto secKey = juce::Base64::toBase64 (keyBytes, sizeof (keyBytes));

        juce::String req;
        req << "GET / HTTP/1.1\r\n"
            << "Host: " << host << ":" << port << "\r\n"
            << "Upgrade: websocket\r\n"
            << "Connection: Upgrade\r\n"
            << "Sec-WebSocket-Key: " << secKey << "\r\n"
            << "Sec-WebSocket-Version: 13\r\n\r\n";
        return req;
    }

    void sendVarAsync (std::function<void()> fn)
    {
        if (! fn)
            return;
        if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
            juce::MessageManager::callAsync (std::move (fn));
        else
            fn();
    }
}

ObsClient::ObsClient() : juce::Thread ("OpenMix OBS WebSocket") {}

ObsClient::~ObsClient()
{
    signalThreadShouldExit();
    {
        const juce::ScopedLock sl (txLock);
        if (socket != nullptr)
            socket->close();
    }
    stopThread (3000);
}

void ObsClient::configure (bool enabled, juce::String host, int port, juce::String password,
                           bool autoDmcaOnStream, bool syncScenes)
{
    {
        const juce::ScopedLock sl (lock);
        cfgEnabled    = enabled;
        cfgHost       = host.trim().isEmpty() ? juce::String ("127.0.0.1") : host.trim();
        cfgPort       = juce::jlimit (1, 65535, port);
        cfgPassword   = password;
        cfgAutoDmca   = autoDmcaOnStream;
        cfgSyncScenes = syncScenes;
        ++configGeneration;
        lastError.clear();
    }
    enabledFlag.store (enabled, std::memory_order_release);

    if (enabled)
    {
        {
            const juce::ScopedLock sl (txLock);
            if (socket != nullptr)
                socket->close();   // nudge existing loop immediately when endpoint changes
        }
        if (! isThreadRunning())
            startThread (juce::Thread::Priority::background);
        else
            notify();
    }
    else
    {
        connectedFlag.store (false, std::memory_order_release);
        streamingFlag.store (false, std::memory_order_release);
        signalThreadShouldExit();
        {
            const juce::ScopedLock sl (txLock);
            if (socket != nullptr)
                socket->close();
        }
        stopThread (2000);
        notifyStatus();
    }
}

juce::String ObsClient::getCurrentScene() const
{
    const juce::ScopedLock sl (lock);
    return currentScene;
}

juce::String ObsClient::getLastError() const
{
    const juce::ScopedLock sl (lock);
    return lastError;
}

juce::String ObsClient::computeV5AuthString (const juce::String& password,
                                             const juce::String& salt,
                                             const juce::String& challenge)
{
    const juce::String secret = sha256Base64 (password + salt);
    return sha256Base64 (secret + challenge);
}

juce::MemoryBlock ObsClient::encodeClientFrame (uint8_t opcode, const void* payload, size_t len)
{
    juce::MemoryBlock frame;
    const uint8_t b0 = (uint8_t) (0x80u | (opcode & 0x0fu));
    frame.append (&b0, 1);

    if (len < 126)
    {
        const uint8_t b1 = (uint8_t) (0x80u | len);
        frame.append (&b1, 1);
    }
    else if (len <= 0xffffu)
    {
        const uint8_t b1 = (uint8_t) (0x80u | 126u);
        const uint8_t ext[2] { (uint8_t) ((len >> 8) & 0xffu), (uint8_t) (len & 0xffu) };
        frame.append (&b1, 1);
        frame.append (ext, 2);
    }
    else
    {
        const uint8_t b1 = (uint8_t) (0x80u | 127u);
        uint8_t ext[8] {};
        const uint64_t l64 = (uint64_t) len;
        for (int i = 0; i < 8; ++i)
            ext[i] = (uint8_t) ((l64 >> ((7 - i) * 8)) & 0xffu);
        frame.append (&b1, 1);
        frame.append (ext, 8);
    }

    uint8_t mask[4] { 0x37, 0x52, 0x9b, 0xc4 };
    frame.append (mask, 4);

    if (len > 0 && payload != nullptr)
    {
        std::vector<uint8_t> masked (len);
        const auto* src = static_cast<const uint8_t*> (payload);
        for (size_t i = 0; i < len; ++i)
            masked[i] = src[i] ^ mask[i & 3];
        frame.append (masked.data(), len);
    }
    return frame;
}

bool ObsClient::tryParseServerFrame (const std::vector<uint8_t>& rxBuf, uint8_t& outOpcode,
                                     juce::MemoryBlock& outPayload, size_t& outConsumed,
                                     bool* outFin)
{
    outConsumed = 0;
    outPayload.reset();
    if (rxBuf.size() < 2)
        return false;

    if (outFin != nullptr)
        *outFin = (rxBuf[0] & 0x80u) != 0;
    outOpcode = (uint8_t) (rxBuf[0] & 0x0fu);
    const bool masked = (rxBuf[1] & 0x80u) != 0;
    uint64_t payloadLen = (uint64_t) (rxBuf[1] & 0x7fu);
    size_t hdrLen = 2;

    if (payloadLen == 126)
    {
        if (rxBuf.size() < 4) return false;
        payloadLen = ((uint64_t) rxBuf[2] << 8) | (uint64_t) rxBuf[3];
        hdrLen = 4;
    }
    else if (payloadLen == 127)
    {
        if (rxBuf.size() < 10) return false;
        payloadLen = 0;
        for (int i = 0; i < 8; ++i)
            payloadLen = (payloadLen << 8) | (uint64_t) rxBuf[2 + i];
        hdrLen = 10;
    }

    if (payloadLen > 16ull * 1024 * 1024)
        return false;

    const size_t maskLen = masked ? 4 : 0;
    const size_t total = hdrLen + maskLen + (size_t) payloadLen;
    if (rxBuf.size() < total)
        return false;

    if (payloadLen > 0)
    {
        outPayload.setSize ((size_t) payloadLen);
        auto* dst = static_cast<uint8_t*> (outPayload.getData());
        const uint8_t* src = rxBuf.data() + hdrLen + maskLen;
        if (masked)
        {
            const uint8_t* mask = rxBuf.data() + hdrLen;
            for (size_t i = 0; i < (size_t) payloadLen; ++i)
                dst[i] = src[i] ^ mask[i & 3];
        }
        else
        {
            std::memcpy (dst, src, (size_t) payloadLen);
        }
    }

    outConsumed = total;
    return true;
}

juce::String ObsClient::describeCloseFrame (const void* payload, size_t len)
{
    if (payload == nullptr || len < 2)
        return "OBS closed WebSocket connection.";
    const auto* b = static_cast<const uint8_t*> (payload);
    const int code = ((int) b[0] << 8) | (int) b[1];
    switch (code)
    {
        case 4008: return "OBS rejected Identify payload.";
        case 4009: return "OBS password incorrect (check Tools -> WebSocket Server Settings).";
        case 4010: return "OBS WebSocket RPC version mismatch.";
        case 4011: return "OBS WebSocket session invalidated.";
        default:   break;
    }
    if (len > 2)
    {
        const auto reason = juce::String::fromUTF8 (reinterpret_cast<const char*> (b + 2), (int) (len - 2)).trim();
        if (reason.isNotEmpty())
            return "OBS closed (" + juce::String (code) + "): " + reason;
    }
    return "OBS closed connection (" + juce::String (code) + ").";
}

void ObsClient::sendSwitchScene (const juce::String& sceneName)
{
    if (sceneName.isEmpty() || ! isConnected())
        return;
    {
        const juce::ScopedLock sl (lock);
        if (! cfgSyncScenes)
            return;
        if (sceneName == suppressEchoScene)
        {
            suppressEchoScene.clear();   // consume one-shot OBS-originated echo guard
            return;
        }
        suppressEchoScene.clear();
        currentScene = sceneName;
    }

    auto* root = new juce::DynamicObject();
    root->setProperty ("op", 6);
    auto* d = new juce::DynamicObject();
    d->setProperty ("requestType", "SetCurrentProgramScene");
    d->setProperty ("requestId", juce::String (nextReqId.fetch_add (1)));
    auto* reqData = new juce::DynamicObject();
    reqData->setProperty ("sceneName", sceneName);
    d->setProperty ("requestData", juce::var (reqData));
    root->setProperty ("d", juce::var (d));
    sendJson (juce::var (root));
}

void ObsClient::processJsonMessageForTest (const juce::String& jsonText)
{
    handleServerText (jsonText);
}

void ObsClient::setError (const juce::String& err)
{
    const juce::ScopedLock sl (lock);
    lastError = err;
}

void ObsClient::notifyStatus()
{
    sendVarAsync (onStatusChanged);
}

bool ObsClient::sendRawFrame (uint8_t opcode, const void* data, size_t size)
{
    const auto frame = encodeClientFrame (opcode, data, size);
    const juce::ScopedLock sl (txLock);
    if (socket == nullptr || ! socket->isConnected())
        return false;
    const int n = socket->write (frame.getData(), (int) frame.getSize());
    return n == (int) frame.getSize();
}

bool ObsClient::sendJson (const juce::var& obj)
{
    const auto text = juce::JSON::toString (obj, true);
    return sendRawFrame (0x1, text.toRawUTF8(), text.getNumBytesAsUTF8());
}

bool ObsClient::connectAndHandshake()
{
    juce::String host;
    int port = 4455;
    {
        const juce::ScopedLock sl (lock);
        host = cfgHost;
        port = cfgPort;
    }

    auto sock = std::make_unique<juce::StreamingSocket>();
    if (! sock->connect (host, port, 2500))
    {
        setError ("Offline (waiting for OBS at " + host + ":" + juce::String (port) + ")");
        notifyStatus();
        return false;
    }

    const auto req = buildHttpUpgradeRequest (host, port);
    if (sock->write (req.toRawUTF8(), (int) req.getNumBytesAsUTF8()) <= 0)
    {
        setError ("OBS handshake write failed.");
        sock->close();
        notifyStatus();
        return false;
    }

    // Read HTTP 101 response header up to "\r\n\r\n" + save any leftover WS bytes.
    std::vector<uint8_t> leftover;
    juce::String hdr;
    char tmp[1024] {};
    const auto deadline = juce::Time::getMillisecondCounter() + 3000;
    while (! threadShouldExit() && juce::Time::getMillisecondCounter() < deadline)
    {
        const int ready = sock->waitUntilReady (true, 200);
        if (ready < 0)
            break;
        if (ready == 0)
            continue;
        const int got = sock->read (tmp, sizeof (tmp), false);
        if (got <= 0)
            break;
        const int prevLen = hdr.length();
        hdr << juce::String::fromUTF8 (tmp, got);
        const int endHdr = hdr.indexOf ("\r\n\r\n");
        if (endHdr >= 0)
        {
            const int headerBytes = endHdr + 4 - prevLen;
            if (headerBytes < got)
                leftover.insert (leftover.end(), reinterpret_cast<uint8_t*> (tmp + headerBytes),
                                 reinterpret_cast<uint8_t*> (tmp + got));
            break;
        }
    }

    if (! hdr.contains ("101"))
    {
        setError ("OBS rejected WebSocket upgrade.");
        sock->close();
        notifyStatus();
        return false;
    }

    {
        const juce::ScopedLock sl (txLock);
        socket = std::move (sock);
    }

    std::vector<uint8_t> rxBuf = std::move (leftover);
    std::vector<uint8_t> fragText;
    uint8_t chunk[8192] {};

    while (! threadShouldExit())
    {
        // Drain complete frames already buffered
        for (;;)
        {
            uint8_t op = 0;
            bool fin = true;
            juce::MemoryBlock pl;
            size_t consumed = 0;
            if (! tryParseServerFrame (rxBuf, op, pl, consumed, &fin))
                break;
            rxBuf.erase (rxBuf.begin(), rxBuf.begin() + (ptrdiff_t) consumed);

            if (op == 0x8)   // Close
            {
                setError (describeCloseFrame (pl.getData(), pl.getSize()));
                notifyStatus();
                return false;
            }
            if (op == 0x9)   // Ping -> Pong
            {
                sendRawFrame (0xA, pl.getData(), pl.getSize());
                continue;
            }
            if (op == 0x1)   // Text frame start (possibly fragmented)
            {
                if (fin && fragText.empty())
                {
                    if (pl.getSize() > 0)
                        handleServerText (juce::String::fromUTF8 (static_cast<const char*> (pl.getData()), (int) pl.getSize()));
                }
                else
                {
                    fragText.clear();
                    const auto* p = static_cast<const uint8_t*> (pl.getData());
                    fragText.insert (fragText.end(), p, p + pl.getSize());
                    if (fin && ! fragText.empty())
                    {
                        handleServerText (juce::String::fromUTF8 (reinterpret_cast<const char*> (fragText.data()), (int) fragText.size()));
                        fragText.clear();
                    }
                }
            }
            else if (op == 0x0)   // Continuation frame
            {
                const auto* p = static_cast<const uint8_t*> (pl.getData());
                fragText.insert (fragText.end(), p, p + pl.getSize());
                if (fragText.size() > 8ull * 1024 * 1024)
                    return false;
                if (fin && ! fragText.empty())
                {
                    handleServerText (juce::String::fromUTF8 (reinterpret_cast<const char*> (fragText.data()), (int) fragText.size()));
                    fragText.clear();
                }
            }
        }

        int ready = 0;
        {
            const juce::ScopedLock sl (txLock);
            if (socket == nullptr || ! socket->isConnected())
                break;
            // Short wait: txLock is held here, and sendSwitchScene() on the message thread needs it,
            // so a long wait stalled the UI on every scene switch.
            ready = socket->waitUntilReady (true, 20);
        }
        if (ready < 0)
            break;
        if (ready == 0)
            continue;

        int got = 0;
        {
            const juce::ScopedLock sl (txLock);
            if (socket == nullptr)
                break;
            got = socket->read (chunk, sizeof (chunk), false);
        }
        if (got <= 0)
            break;
        rxBuf.insert (rxBuf.end(), chunk, chunk + got);
        if (rxBuf.size() > 8ull * 1024 * 1024)
            break;
    }

    return true;
}

void ObsClient::handleServerText (const juce::String& jsonText)
{
    const auto parsed = juce::JSON::parse (jsonText);
    if (! parsed.isObject())
        return;

    const int op = (int) parsed.getProperty ("op", -1);
    const auto d = parsed.getProperty ("d", juce::var());
    if (! d.isObject())
        return;

    if (op == 0)   // Hello -> send Identify (op: 1)
    {
        juce::String pass;
        {
            const juce::ScopedLock sl (lock);
            pass = cfgPassword;
        }

        auto* resp = new juce::DynamicObject();
        resp->setProperty ("op", 1);
        auto* idData = new juce::DynamicObject();
        idData->setProperty ("rpcVersion", 1);
        idData->setProperty ("eventSubscriptions", (1 << 0) | (1 << 2) | (1 << 6));   // General + Scenes + Outputs

        const auto authObj = d.getProperty ("authentication", juce::var());
        if (authObj.isObject())
        {
            const auto salt = authObj.getProperty ("salt", "").toString();
            const auto chal = authObj.getProperty ("challenge", "").toString();
            if (salt.isNotEmpty() && chal.isNotEmpty())
                idData->setProperty ("authentication", computeV5AuthString (pass, salt, chal));
        }

        resp->setProperty ("d", juce::var (idData));
        sendJson (juce::var (resp));
    }
    else if (op == 2)   // Identified
    {
        connectedFlag.store (true, std::memory_order_release);
        setError ({});
        notifyStatus();

        // Query initial stream & scene state
        auto query = [&] (const juce::String& type, const juce::String& reqId)
        {
            auto* root = new juce::DynamicObject();
            root->setProperty ("op", 6);
            auto* qd = new juce::DynamicObject();
            qd->setProperty ("requestType", type);
            qd->setProperty ("requestId", reqId);
            root->setProperty ("d", juce::var (qd));
            sendJson (juce::var (root));
        };
        query ("GetStreamStatus", "init_stream");
        query ("GetCurrentProgramScene", "init_scene");
    }
    else if (op == 5)   // Event
    {
        const auto evType = d.getProperty ("eventType", "").toString();
        const auto evData = d.getProperty ("eventData", juce::var());
        if (! evData.isObject())
            return;

        if (evType == "StreamStateChanged")
        {
            const bool active = (bool) evData.getProperty ("outputActive", false);
            const bool prev = streamingFlag.exchange (active, std::memory_order_acq_rel);
            if (active != prev)
            {
                bool notifyDmca = false;
                {
                    const juce::ScopedLock sl (lock);
                    notifyDmca = cfgAutoDmca;
                }
                if (notifyDmca && onStreamStateChanged)
                    sendVarAsync ([cb = onStreamStateChanged, active] { cb (active); });
            }
            notifyStatus();
        }
        else if (evType == "CurrentProgramSceneChanged")
        {
            const auto sc = evData.getProperty ("sceneName", "").toString();
            if (sc.isNotEmpty())
            {
                bool wantSync = false;
                {
                    const juce::ScopedLock sl (lock);
                    currentScene = sc;
                    wantSync = cfgSyncScenes;
                    suppressEchoScene = sc;
                }
                if (wantSync && onObsSceneChanged)
                    sendVarAsync ([cb = onObsSceneChanged, sc] { cb (sc); });
                notifyStatus();
            }
        }
    }
    else if (op == 7)   // RequestResponse
    {
        const auto reqType = d.getProperty ("requestType", "").toString();
        const auto reqStatus = d.getProperty ("requestStatus", juce::var());
        if (! (bool) reqStatus.getProperty ("result", false))
            return;
        const auto resData = d.getProperty ("responseData", juce::var());
        if (! resData.isObject())
            return;

        if (reqType == "GetStreamStatus")
        {
            const bool active = (bool) resData.getProperty ("outputActive", false);
            streamingFlag.store (active, std::memory_order_release);
            bool wantDmca = false;
            {
                const juce::ScopedLock sl (lock);
                wantDmca = cfgAutoDmca;
            }
            if (wantDmca && active && onStreamStateChanged)
                sendVarAsync ([cb = onStreamStateChanged] { cb (true); });
            notifyStatus();
        }
        else if (reqType == "GetCurrentProgramScene")
        {
            const auto sc = resData.getProperty ("currentProgramSceneName", "").toString();
            if (sc.isNotEmpty())
            {
                const juce::ScopedLock sl (lock);
                currentScene = sc;
            }
            notifyStatus();
        }
    }
}

void ObsClient::run()
{
    while (! threadShouldExit())
    {
        if (! enabledFlag.load (std::memory_order_acquire))
            break;

        connectAndHandshake();
        connectedFlag.store (false, std::memory_order_release);
        streamingFlag.store (false, std::memory_order_release);
        {
            const juce::ScopedLock sl (txLock);
            if (socket != nullptr)
            {
                socket->close();
                socket.reset();
            }
        }
        notifyStatus();

        if (! threadShouldExit() && enabledFlag.load (std::memory_order_acquire))
            wait (3000);
    }
}
