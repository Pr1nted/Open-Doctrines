#pragma once

// Transport layer: OD WebSocket and GD5 TLS TCP connections.
//
// The bridge is a proxy that speaks both protocols. Each side is a pair of
// callbacks: one to receive a message, one to send. The bridge's job is to
// translate between them.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <mutex>
#include <deque>

namespace mygrant {

// A raw binary message from either side.
struct RawMessage {
    std::vector<uint8_t> data;
};

// Callback when a message arrives from one side.
using OnMessage = std::function<void(RawMessage msg)>;
// Callback when the connection drops.
using OnClose = std::function<void(const std::string& reason)>;

// --- OD side: WebSocket (RFC 6455 over TLS) --------------------------------

// Minimal WebSocket client. Connects to an OD server (wss://).
class WsClient {
public:
    WsClient();
    ~WsClient();

    bool connect(const std::string& url);
    void send(const std::vector<uint8_t>& data);
    void sendText(const std::string& text);
    bool poll(std::vector<uint8_t>& out);
    bool pollText(std::string& out);
    void close();
    bool isOpen() const;
    std::string error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// Minimal WebSocket server. Accepts one OD client connection.
class WsServer {
public:
    WsServer();
    ~WsServer();

    bool listen(const std::string& host, uint16_t port);
    bool accept(); // blocks until a client connects
    void send(const std::vector<uint8_t>& data);
    void sendText(const std::string& text);
    bool poll(std::vector<uint8_t>& out);
    bool pollText(std::string& out);
    void close();
    bool isOpen() const;
    uint16_t port() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// --- GD5 side: TLS TCP with length-prefixed JSON ---------------------------

// GD5 TLS TCP client. Connects to a GD5 server with certificate pinning.
class Gd5TlsClient {
public:
    Gd5TlsClient();
    ~Gd5TlsClient();

    // Connect with SHA-256 fingerprint pinning (from the gd5rt: invite).
    bool connect(const std::string& host, uint16_t port,
                 const std::string& expectedFingerprint);

    // Send a length-prefixed JSON frame.
    bool sendFrame(const std::string& json);

    // Receive a length-prefixed JSON frame. Blocks until one arrives.
    // Returns empty string on error/close.
    std::string recvFrame();

    void close();
    bool isOpen() const;
    std::string error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// GD5 TLS TCP server. Listens for one GD5 client with a self-signed cert.
class Gd5TlsServer {
public:
    Gd5TlsServer();
    ~Gd5TlsServer();

    // Generate a self-signed ECDSA P-256 cert and start listening.
    bool listen(const std::string& host, uint16_t port);

    // The SHA-256 fingerprint of the generated certificate (hex, lowercase).
    std::string fingerprint() const;

    bool accept(); // blocks
    void reaccept(); // close client, accept next
    bool sendFrame(const std::string& json);
    std::string recvFrame();
    void close();
    bool isOpen() const;
    uint16_t port() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// --- Thread-safe message queue ---------------------------------------------

class MessageQueue {
public:
    void push(RawMessage msg);
    bool pop(RawMessage& out);
    bool empty() const;

private:
    mutable std::mutex m_mutex;
    std::deque<RawMessage> m_queue;
};

} // namespace mygrant
