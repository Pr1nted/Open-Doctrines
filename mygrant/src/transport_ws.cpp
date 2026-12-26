#include "transport.h"
#include "transport_platform.h"
#include "../../src/net/WsHandshake.h"
#include <cstdio>
#include <cstring>

#include <mbedtls/ssl.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/sha1.h>
#include <mbedtls/base64.h>
#include <mbedtls/error.h>

namespace mygrant {

// --- Minimal RFC 6455 helpers ----------------------------------------------

// WS opcodes.
static constexpr uint8_t WS_TEXT   = 0x01;
static constexpr uint8_t WS_BIN    = 0x02;
static constexpr uint8_t WS_CLOSE  = 0x08;
static constexpr uint8_t WS_PING   = 0x09;
static constexpr uint8_t WS_PONG   = 0x0A;

// RFC 6455 magic GUID for the Sec-WebSocket-Accept header.
static const char* kWsGuid = "258EAFA5-E914-47DA-95CA-5AB5ADF35AD0";

// Base64 encode (uses mbedtls).
static std::string base64Encode(const uint8_t* data, size_t len) {
    size_t olen = 0;
    mbedtls_base64_encode(nullptr, 0, &olen, data, len);
    std::string out(olen, '\0');
    mbedtls_base64_encode((uint8_t*)out.data(), olen, &olen, data, len);
    if (olen > 0 && out[olen - 1] == '\0') olen--;
    out.resize(olen);
    return out;
}

// SHA-1 hash (for WebSocket handshake only — not used for security).
static void sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
    mbedtls_sha1(data, len, out);
}

// Read exactly n bytes from a plain TCP socket.
static bool sockReadExact(sock_t fd, uint8_t* buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        auto ret = sock_recv(fd, buf + got, n - got, 0);
        if (ret <= 0) return false;
        got += (size_t)ret;
    }
    return true;
}

// Read a line (up to \r\n) from a socket. Returns false on error.
static bool sockReadLine(sock_t fd, std::string& line, size_t maxLen = 4096) {
    line.clear();
    char c;
    while (line.size() < maxLen) {
        auto ret = sock_recv(fd, &c, 1, 0);
        if (ret <= 0) return false;
        line += c;
        if (line.size() >= 2 && line[line.size() - 2] == '\r' && line[line.size() - 1] == '\n') {
            line.resize(line.size() - 2);
            return true;
        }
    }
    return false;
}

// Encode a WebSocket frame (server -> client, no masking).
static std::vector<uint8_t> wsEncodeFrame(uint8_t opcode, const uint8_t* data, size_t len) {
    std::vector<uint8_t> frame;
    frame.push_back(0x80 | opcode); // FIN + opcode
    if (len < 126) {
        frame.push_back((uint8_t)len);
    } else if (len < 65536) {
        frame.push_back(126);
        frame.push_back((uint8_t)(len >> 8));
        frame.push_back((uint8_t)(len & 0xFF));
    } else {
        frame.push_back(127);
        for (int i = 7; i >= 0; i--)
            frame.push_back((uint8_t)(len >> (i * 8)));
    }
    frame.insert(frame.end(), data, data + len);
    return frame;
}

// Decode a WebSocket frame from a socket. Client frames are masked.
// Returns false on error/close.
static bool wsDecodeFrame(sock_t fd, uint8_t& opcode, std::vector<uint8_t>& payload) {
    uint8_t hdr[2];
    if (!sockReadExact(fd, hdr, 2)) return false;

    opcode = hdr[0] & 0x0F;
    bool masked = (hdr[1] & 0x80) != 0;
    uint64_t len = hdr[1] & 0x7F;

    if (len == 126) {
        uint8_t ext[2];
        if (!sockReadExact(fd, ext, 2)) return false;
        len = ((uint64_t)ext[0] << 8) | ext[1];
    } else if (len == 127) {
        uint8_t ext[8];
        if (!sockReadExact(fd, ext, 8)) return false;
        len = 0;
        for (int i = 0; i < 8; i++)
            len = (len << 8) | ext[i];
    }

    if (len > 16 * 1024 * 1024) return false; // 16 MB limit

    uint8_t mask[4] = {};
    if (masked) {
        if (!sockReadExact(fd, mask, 4)) return false;
    }

    payload.resize((size_t)len);
    if (len > 0 && !sockReadExact(fd, payload.data(), (size_t)len)) return false;

    if (masked) {
        for (size_t i = 0; i < len; i++)
            payload[i] ^= mask[i & 3];
    }
    return true;
}

// --- WsServer (accepts one OD client) --------------------------------------

struct WsServer::Impl {
    sock_t listenFd = INVALID_SOCK;
    sock_t clientFd = INVALID_SOCK;
    bool clientOpen = false;
    uint16_t boundPort = 0;
    std::deque<std::vector<uint8_t>> binQueue;
    std::deque<std::string> textQueue;
};

WsServer::WsServer() : m_impl(std::make_unique<Impl>()) {}
WsServer::~WsServer() { close(); }

bool WsServer::listen(const std::string& host, uint16_t port) {
    struct addrinfo hints{}, *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    char portStr[8];
    std::snprintf(portStr, sizeof(portStr), "%u", port);
    if (getaddrinfo(host.c_str(), portStr, &hints, &res) != 0) return false;

    m_impl->listenFd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (m_impl->listenFd == INVALID_SOCK) { freeaddrinfo(res); return false; }

    int opt = 1;
    setsockopt(m_impl->listenFd, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&opt), sizeof(opt));

    if (bind(m_impl->listenFd, res->ai_addr, (socklen_t)res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        sock_close(m_impl->listenFd);
        m_impl->listenFd = INVALID_SOCK;
        return false;
    }
    freeaddrinfo(res);

    if (::listen(m_impl->listenFd, 1) != 0) {
        sock_close(m_impl->listenFd);
        m_impl->listenFd = INVALID_SOCK;
        return false;
    }

    struct sockaddr_in addr;
    socklen_t addrLen = sizeof(addr);
    getsockname(m_impl->listenFd, (struct sockaddr*)&addr, &addrLen);
    m_impl->boundPort = ntohs(addr.sin_port);
    return true;
}

bool WsServer::accept() {
    if (m_impl->listenFd == INVALID_SOCK) return false;

    struct sockaddr_in addr;
    socklen_t addrLen = sizeof(addr);
    m_impl->clientFd = ::accept(m_impl->listenFd, (struct sockaddr*)&addr, &addrLen);
    if (m_impl->clientFd == INVALID_SOCK) return false;

    // WebSocket upgrade handshake.
    std::string wsKey;
    std::string line;
    while (sockReadLine(m_impl->clientFd, line)) {
        if (line.empty()) break;
        // Find Sec-WebSocket-Key header.
        const char* prefix = "Sec-WebSocket-Key: ";
        size_t prefixLen = std::strlen(prefix);
        if (line.size() > prefixLen) {
            bool match = true;
            for (size_t i = 0; i < prefixLen && match; i++) {
                char a = line[i], b = prefix[i];
                if (a >= 'A' && a <= 'Z') a += 32;
                if (b >= 'A' && b <= 'Z') b += 32;
                if (a != b) match = false;
            }
            if (match) wsKey = line.substr(prefixLen);
        }
    }

    if (wsKey.empty()) {
        sock_close(m_impl->clientFd);
        m_impl->clientFd = INVALID_SOCK;
        return false;
    }

    // Use OD's own wsAcceptFor so the two sides always agree.
    std::string acceptKey = wsAcceptFor(wsKey);

    std::string response =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + acceptKey + "\r\n"
        "\r\n";
    sock_send(m_impl->clientFd, response.data(), response.size(), 0);

    m_impl->clientOpen = true;
    return true;
}

void WsServer::send(const std::vector<uint8_t>& data) {
    if (!m_impl->clientOpen) return;
    auto frame = wsEncodeFrame(WS_BIN, data.data(), data.size());
    sock_send(m_impl->clientFd, frame.data(), frame.size(), 0);
}

void WsServer::sendText(const std::string& text) {
    if (!m_impl->clientOpen) return;
    auto frame = wsEncodeFrame(WS_TEXT, (const uint8_t*)text.data(), text.size());
    sock_send(m_impl->clientFd, frame.data(), frame.size(), 0);
}

bool WsServer::poll(std::vector<uint8_t>& out) {
    if (!m_impl->clientOpen) return false;
    // Non-blocking check.
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(m_impl->clientFd, &fds);
    struct timeval tv = {0, 0};
    if (select(m_impl->clientFd + 1, &fds, nullptr, nullptr, &tv) <= 0) return false;

    uint8_t opcode;
    std::vector<uint8_t> payload;
    if (!wsDecodeFrame(m_impl->clientFd, opcode, payload)) {
        m_impl->clientOpen = false;
        return false;
    }

    if (opcode == WS_CLOSE) {
        auto frame = wsEncodeFrame(WS_CLOSE, nullptr, 0);
        sock_send(m_impl->clientFd, frame.data(), frame.size(), 0);
        m_impl->clientOpen = false;
        return false;
    }
    if (opcode == WS_PING) {
        auto frame = wsEncodeFrame(WS_PONG, payload.data(), payload.size());
        sock_send(m_impl->clientFd, frame.data(), frame.size(), 0);
        return false;
    }
    if (opcode == WS_TEXT) {
        m_impl->textQueue.push_back(std::string(payload.begin(), payload.end()));
        return false;
    }
    if (opcode == WS_BIN) {
        out = std::move(payload);
        return true;
    }
    return false;
}

bool WsServer::pollText(std::string& out) {
    if (m_impl->textQueue.empty()) return false;
    out = std::move(m_impl->textQueue.front());
    m_impl->textQueue.pop_front();
    return true;
}

void WsServer::close() {
    if (m_impl->clientFd != INVALID_SOCK) {
        sock_close(m_impl->clientFd);
        m_impl->clientFd = INVALID_SOCK;
    }
    if (m_impl->listenFd != INVALID_SOCK) {
        sock_close(m_impl->listenFd);
        m_impl->listenFd = INVALID_SOCK;
    }
    m_impl->clientOpen = false;
}

bool WsServer::isOpen() const { return m_impl->clientOpen; }
uint16_t WsServer::port() const { return m_impl->boundPort; }

// --- WsClient (connects to an OD server) -----------------------------------

struct WsClient::Impl {
    mbedtls_net_context    server_fd;
    mbedtls_ssl_context    ssl;
    mbedtls_ssl_config     conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt       cacert;
    bool open = false;
    bool useTls = true;
    sock_t plainFd = INVALID_SOCK; // for ws:// only
    std::string err;
    std::deque<std::string> textQueue;
};

WsClient::WsClient() : m_impl(std::make_unique<Impl>()) {
    mbedtls_net_init(&m_impl->server_fd);
    mbedtls_ssl_init(&m_impl->ssl);
    mbedtls_ssl_config_init(&m_impl->conf);
    mbedtls_entropy_init(&m_impl->entropy);
    mbedtls_ctr_drbg_init(&m_impl->ctr_drbg);
    mbedtls_x509_crt_init(&m_impl->cacert);
}

WsClient::~WsClient() { close(); }

bool WsClient::connect(const std::string& url) {
    // Parse ws:// or wss:// URL.
    std::string host;
    uint16_t port;
    std::string path = "/";
    bool secure = true;

    size_t start = 0;
    if (url.size() > 6 && url[0] == 'w' && url[1] == 's' && url[2] == 's'
        && url[3] == ':' && url[4] == '/' && url[5] == '/') {
        secure = true; start = 6; port = 443;
    } else if (url.size() > 5 && url[0] == 'w' && url[1] == 's'
               && url[2] == ':' && url[3] == '/' && url[4] == '/') {
        secure = false; start = 5; port = 80;
    } else {
        m_impl->err = "Invalid WebSocket URL";
        return false;
    }

    size_t hostEnd = url.find('/', start);
    if (hostEnd == std::string::npos) hostEnd = url.size();
    std::string hostPort = url.substr(start, hostEnd - start);
    if (hostEnd < url.size()) path = url.substr(hostEnd);

    size_t colon = hostPort.find(':');
    if (colon != std::string::npos) {
        host = hostPort.substr(0, colon);
        port = (uint16_t)std::stoi(hostPort.substr(colon + 1));
    } else {
        host = hostPort;
    }

    m_impl->useTls = secure;

    int ret;
    const char* pers = "mygrant_ws_client";
    ret = mbedtls_ctr_drbg_seed(&m_impl->ctr_drbg, mbedtls_entropy_func,
                                 &m_impl->entropy, (const uint8_t*)pers,
                                 std::strlen(pers));
    if (ret != 0) { m_impl->err = "ctr_drbg_seed failed"; return false; }

    char portStr[8];
    std::snprintf(portStr, sizeof(portStr), "%u", port);
    ret = mbedtls_net_connect(&m_impl->server_fd, host.c_str(), portStr,
                              MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) { m_impl->err = "TCP connect failed"; return false; }

    if (secure) {
        ret = mbedtls_ssl_config_defaults(&m_impl->conf, MBEDTLS_SSL_IS_CLIENT,
                                           MBEDTLS_SSL_TRANSPORT_STREAM,
                                           MBEDTLS_SSL_PRESET_DEFAULT);
        if (ret != 0) { m_impl->err = "ssl defaults failed"; return false; }

        mbedtls_ssl_conf_authmode(&m_impl->conf, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_rng(&m_impl->conf, mbedtls_ctr_drbg_random,
                             &m_impl->ctr_drbg);

        ret = mbedtls_ssl_setup(&m_impl->ssl, &m_impl->conf);
        if (ret != 0) { m_impl->err = "ssl_setup failed"; return false; }

        mbedtls_ssl_set_hostname(&m_impl->ssl, host.c_str());
        mbedtls_ssl_set_bio(&m_impl->ssl, &m_impl->server_fd,
                            mbedtls_net_send, mbedtls_net_recv, nullptr);

        while ((ret = mbedtls_ssl_handshake(&m_impl->ssl)) != 0) {
            if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
                m_impl->err = "TLS handshake failed";
                return false;
            }
        }
    }

    // Generate a random WebSocket key.
    uint8_t keyBytes[16];
    mbedtls_ctr_drbg_random(&m_impl->ctr_drbg, keyBytes, 16);
    std::string wsKey = base64Encode(keyBytes, 16);

    // Send HTTP upgrade request.
    std::string req =
        "GET " + path + " HTTP/1.1\r\n"
        "Host: " + host + "\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "Sec-WebSocket-Key: " + wsKey + "\r\n"
        "\r\n";

    auto writeAll = [&](const void* data, size_t len) -> bool {
        if (secure) {
            return mbedtls_ssl_write(&m_impl->ssl, (const uint8_t*)data, len) == (int)len;
        } else {
            return sock_send(m_impl->server_fd.fd, data, len, 0) > 0;
        }
    };

    if (!writeAll(req.data(), req.size())) {
        m_impl->err = "Failed to send upgrade request";
        return false;
    }

    // Read the HTTP response (101 Switching Protocols).
    // Simple: read until we see \r\n\r\n.
    std::string response;
    char c;
    for (int i = 0; i < 8192; i++) {
        int r;
        if (secure)
            r = mbedtls_ssl_read(&m_impl->ssl, (uint8_t*)&c, 1);
        else
            r = (int)sock_recv(m_impl->server_fd.fd, &c, 1, 0);
        if (r <= 0) { m_impl->err = "Failed reading upgrade response"; return false; }
        response += c;
        if (response.size() >= 4 &&
            response[response.size()-4] == '\r' && response[response.size()-3] == '\n' &&
            response[response.size()-2] == '\r' && response[response.size()-1] == '\n')
            break;
    }

    // Check for 101.
    if (response.find("101") == std::string::npos) {
        m_impl->err = "Server did not accept WebSocket upgrade";
        return false;
    }

    m_impl->open = true;
    return true;
}

void WsClient::send(const std::vector<uint8_t>& data) {
    if (!m_impl->open) return;
    // Client frames must be masked (RFC 6455).
    uint8_t mask[4];
    mbedtls_ctr_drbg_random(&m_impl->ctr_drbg, mask, 4);

    std::vector<uint8_t> frame;
    frame.push_back(0x80 | WS_BIN);
    if (data.size() < 126) {
        frame.push_back(0x80 | (uint8_t)data.size());
    } else if (data.size() < 65536) {
        frame.push_back(0x80 | 126);
        frame.push_back((uint8_t)(data.size() >> 8));
        frame.push_back((uint8_t)(data.size() & 0xFF));
    } else {
        frame.push_back(0x80 | 127);
        for (int i = 7; i >= 0; i--)
            frame.push_back((uint8_t)(data.size() >> (i * 8)));
    }
    frame.insert(frame.end(), mask, mask + 4);
    for (size_t i = 0; i < data.size(); i++)
        frame.push_back(data[i] ^ mask[i & 3]);

    if (m_impl->useTls)
        mbedtls_ssl_write(&m_impl->ssl, frame.data(), frame.size());
    else
        sock_send(m_impl->server_fd.fd, frame.data(), frame.size(), 0);
}

void WsClient::sendText(const std::string& text) {
    if (!m_impl->open) return;
    uint8_t mask[4];
    mbedtls_ctr_drbg_random(&m_impl->ctr_drbg, mask, 4);

    std::vector<uint8_t> frame;
    frame.push_back(0x80 | WS_TEXT);
    if (text.size() < 126) {
        frame.push_back(0x80 | (uint8_t)text.size());
    } else if (text.size() < 65536) {
        frame.push_back(0x80 | 126);
        frame.push_back((uint8_t)(text.size() >> 8));
        frame.push_back((uint8_t)(text.size() & 0xFF));
    } else {
        frame.push_back(0x80 | 127);
        for (int i = 7; i >= 0; i--)
            frame.push_back((uint8_t)(text.size() >> (i * 8)));
    }
    frame.insert(frame.end(), mask, mask + 4);
    for (size_t i = 0; i < text.size(); i++)
        frame.push_back((uint8_t)text[i] ^ mask[i & 3]);

    if (m_impl->useTls)
        mbedtls_ssl_write(&m_impl->ssl, frame.data(), frame.size());
    else
        sock_send(m_impl->server_fd.fd, frame.data(), frame.size(), 0);
}

bool WsClient::poll(std::vector<uint8_t>& out) {
    if (!m_impl->open) return false;
    // Non-blocking check.
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(m_impl->server_fd.fd, &fds);
    struct timeval tv = {0, 0};
    if (select(m_impl->server_fd.fd + 1, &fds, nullptr, nullptr, &tv) <= 0) return false;

    uint8_t hdr[2];
    int r;
    if (m_impl->useTls)
        r = mbedtls_ssl_read(&m_impl->ssl, hdr, 2);
    else
        r = (int)sock_recv(m_impl->server_fd.fd, hdr, 2, 0);
    if (r != 2) { m_impl->open = false; return false; }

    uint8_t opcode = hdr[0] & 0x0F;
    bool masked = (hdr[1] & 0x80) != 0;
    uint64_t len = hdr[1] & 0x7F;

    auto readExact = [&](uint8_t* buf, size_t n) -> bool {
        size_t got = 0;
        while (got < n) {
            int ret;
            if (m_impl->useTls)
                ret = mbedtls_ssl_read(&m_impl->ssl, buf + got, n - got);
            else
                ret = (int)sock_recv(m_impl->server_fd.fd, buf + got, n - got, 0);
            if (ret <= 0) return false;
            got += (size_t)ret;
        }
        return true;
    };

    if (len == 126) {
        uint8_t ext[2];
        if (!readExact(ext, 2)) { m_impl->open = false; return false; }
        len = ((uint64_t)ext[0] << 8) | ext[1];
    } else if (len == 127) {
        uint8_t ext[8];
        if (!readExact(ext, 8)) { m_impl->open = false; return false; }
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | ext[i];
    }

    if (len > 16 * 1024 * 1024) { m_impl->open = false; return false; }

    uint8_t mask[4] = {};
    if (masked) {
        if (!readExact(mask, 4)) { m_impl->open = false; return false; }
    }

    std::vector<uint8_t> payload((size_t)len);
    if (len > 0 && !readExact(payload.data(), (size_t)len)) {
        m_impl->open = false;
        return false;
    }
    if (masked) {
        for (size_t i = 0; i < len; i++) payload[i] ^= mask[i & 3];
    }

    if (opcode == WS_CLOSE) { m_impl->open = false; return false; }
    if (opcode == WS_PING) {
        // Send pong. Server frames are unmasked.
        // But we're a client, so we mask.
        // For simplicity, just ignore pings in polling for now.
        return false;
    }
    if (opcode == WS_TEXT) {
        m_impl->textQueue.push_back(std::string(payload.begin(), payload.end()));
        return false;
    }
    if (opcode == WS_BIN) {
        out = std::move(payload);
        return true;
    }
    return false;
}

bool WsClient::pollText(std::string& out) {
    if (m_impl->textQueue.empty()) return false;
    out = std::move(m_impl->textQueue.front());
    m_impl->textQueue.pop_front();
    return true;
}

void WsClient::close() {
    if (m_impl->open) {
        if (m_impl->useTls)
            mbedtls_ssl_close_notify(&m_impl->ssl);
        m_impl->open = false;
    }
    mbedtls_net_free(&m_impl->server_fd);
    mbedtls_ssl_free(&m_impl->ssl);
    mbedtls_ssl_config_free(&m_impl->conf);
    mbedtls_x509_crt_free(&m_impl->cacert);
    mbedtls_ctr_drbg_free(&m_impl->ctr_drbg);
    mbedtls_entropy_free(&m_impl->entropy);
}

bool WsClient::isOpen() const { return m_impl->open; }
std::string WsClient::error() const { return m_impl->err; }

} // namespace mygrant
