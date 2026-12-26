#pragma once

// Platform abstraction for socket calls.
//
// The bridge is a standalone CLI process that speaks both OD (WebSocket) and
// GD5 (TLS TCP). It runs on every platform OD ships a desktop build on:
//
//   macOS   arm64 + x86_64
//   Windows x64
//   Linux   x64
//
// It does NOT run on Emscripten (wasm32): a browser page cannot open a raw TCP
// listener or connect to an arbitrary TLS host, so the bridge is excluded from
// web builds entirely (see CMakeLists.txt). An OD web client that wants to
// cross-play would need a server-side bridge instance.

#if defined(__EMSCRIPTEN__)
#error "The Mygrant bridge cannot be built for Emscripten — no raw socket access."
#endif

#if defined(_WIN32)
// NOMINMAX before winsock2.h, which drags in windows.h: without it `min` and
// `max` become macros and break every STL header.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

// Winsock uses SOCKET (unsigned) not int, and closesocket() not close().
using sock_t = SOCKET;
static constexpr sock_t INVALID_SOCK = INVALID_SOCKET;

inline int sock_close(sock_t s)         { return closesocket(s); }
inline int sock_errno()                 { return WSAGetLastError(); }

// Winsock recv/send take char*, not void*; the cast is here so call sites
// can use uint8_t* uniformly.
inline int sock_recv(sock_t s, void* buf, size_t len, int flags) {
    return ::recv(s, static_cast<char*>(buf), (int)len, flags);
}
inline int sock_send(sock_t s, const void* buf, size_t len, int flags) {
    return ::send(s, static_cast<const char*>(buf), (int)len, flags);
}

// WinSock init/cleanup — call once at process start.
struct WinsockInit {
    WinsockInit()  { WSADATA d; WSAStartup(MAKEWORD(2,2), &d); }
    ~WinsockInit() { WSACleanup(); }
};

#else  // POSIX (macOS, Linux)

#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netdb.h>
#include <unistd.h>

using sock_t = int;
static constexpr sock_t INVALID_SOCK = -1;

inline int sock_close(sock_t s)         { return ::close(s); }
inline int sock_errno()                 { return errno; }

inline ssize_t sock_recv(sock_t s, void* buf, size_t len, int flags) {
    return ::recv(s, buf, len, flags);
}
inline ssize_t sock_send(sock_t s, const void* buf, size_t len, int flags) {
    return ::send(s, buf, len, flags);
}

struct WinsockInit {};  // no-op on POSIX

#endif
