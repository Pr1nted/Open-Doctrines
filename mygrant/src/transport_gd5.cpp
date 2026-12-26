#include "transport.h"
#include "transport_platform.h"
#include <cstdio>
#include <cstring>

// mbedTLS headers
#include <mbedtls/ssl.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/error.h>

#ifdef MBEDTLS_VERSION_MAJOR
#if MBEDTLS_VERSION_MAJOR >= 3
#include <mbedtls/build_info.h>
#endif
#endif

namespace mygrant {

// Utility: SHA-256 hex digest of DER certificate bytes.
static std::string sha256Hex(const uint8_t* data, size_t len) {
    uint8_t hash[32];
    mbedtls_sha256(data, len, hash, 0);
    char hex[65];
    for (int i = 0; i < 32; i++)
        std::snprintf(hex + i * 2, 3, "%02x", hash[i]);
    return std::string(hex, 64);
}

// Read exactly n bytes from mbedtls SSL.
static bool sslReadExact(mbedtls_ssl_context* ssl, uint8_t* buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        int ret = mbedtls_ssl_read(ssl, buf + got, n - got);
        if (ret <= 0) return false;
        got += (size_t)ret;
    }
    return true;
}

// --- Gd5TlsClient ---------------------------------------------------------

struct Gd5TlsClient::Impl {
    mbedtls_net_context    server_fd;
    mbedtls_ssl_context    ssl;
    mbedtls_ssl_config     conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    bool open = false;
    std::string err;
};

Gd5TlsClient::Gd5TlsClient() : m_impl(std::make_unique<Impl>()) {
    mbedtls_net_init(&m_impl->server_fd);
    mbedtls_ssl_init(&m_impl->ssl);
    mbedtls_ssl_config_init(&m_impl->conf);
    mbedtls_entropy_init(&m_impl->entropy);
    mbedtls_ctr_drbg_init(&m_impl->ctr_drbg);
}

Gd5TlsClient::~Gd5TlsClient() { close(); }

bool Gd5TlsClient::connect(const std::string& host, uint16_t port,
                            const std::string& expectedFingerprint) {
    int ret;
    const char* pers = "mygrant_gd5_client";
    ret = mbedtls_ctr_drbg_seed(&m_impl->ctr_drbg, mbedtls_entropy_func,
                                 &m_impl->entropy, (const uint8_t*)pers,
                                 std::strlen(pers));
    if (ret != 0) { m_impl->err = "ctr_drbg_seed failed"; return false; }

    char portStr[8];
    std::snprintf(portStr, sizeof(portStr), "%u", port);
    ret = mbedtls_net_connect(&m_impl->server_fd, host.c_str(), portStr,
                              MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) { m_impl->err = "TCP connect failed"; return false; }

    ret = mbedtls_ssl_config_defaults(&m_impl->conf, MBEDTLS_SSL_IS_CLIENT,
                                       MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) { m_impl->err = "ssl_config_defaults failed"; return false; }

    // GD5 uses self-signed certs with fingerprint pinning — skip CA verification.
    mbedtls_ssl_conf_authmode(&m_impl->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&m_impl->conf, mbedtls_ctr_drbg_random,
                         &m_impl->ctr_drbg);

    ret = mbedtls_ssl_setup(&m_impl->ssl, &m_impl->conf);
    if (ret != 0) { m_impl->err = "ssl_setup failed"; return false; }

    ret = mbedtls_ssl_set_hostname(&m_impl->ssl, host.c_str());
    if (ret != 0) { m_impl->err = "ssl_set_hostname failed"; return false; }

    mbedtls_ssl_set_bio(&m_impl->ssl, &m_impl->server_fd,
                        mbedtls_net_send, mbedtls_net_recv, nullptr);

    // TLS handshake.
    while ((ret = mbedtls_ssl_handshake(&m_impl->ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            m_impl->err = "TLS handshake failed";
            return false;
        }
    }

    // Fingerprint pinning: SHA-256 of the peer's DER certificate.
    if (!expectedFingerprint.empty()) {
        const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&m_impl->ssl);
        if (!peer) { m_impl->err = "No peer certificate"; return false; }
        std::string fp = sha256Hex(peer->raw.p, peer->raw.len);
        // Case-insensitive compare.
        std::string expected = expectedFingerprint;
        for (auto& c : expected) c = (char)std::tolower((unsigned char)c);
        if (fp != expected) {
            m_impl->err = "Certificate fingerprint mismatch: got " + fp;
            return false;
        }
    }

    m_impl->open = true;
    return true;
}

bool Gd5TlsClient::sendFrame(const std::string& json) {
    if (!m_impl->open) return false;
    uint32_t len = htonl((uint32_t)json.size());
    int ret = mbedtls_ssl_write(&m_impl->ssl, (const uint8_t*)&len, 4);
    if (ret != 4) { m_impl->err = "Write length failed"; return false; }
    size_t sent = 0;
    while (sent < json.size()) {
        ret = mbedtls_ssl_write(&m_impl->ssl,
                                (const uint8_t*)json.data() + sent,
                                json.size() - sent);
        if (ret <= 0) { m_impl->err = "Write body failed"; return false; }
        sent += (size_t)ret;
    }
    return true;
}

std::string Gd5TlsClient::recvFrame() {
    if (!m_impl->open) return "";
    uint8_t lenBuf[4];
    if (!sslReadExact(&m_impl->ssl, lenBuf, 4)) {
        m_impl->err = "Read length failed";
        m_impl->open = false;
        return "";
    }
    uint32_t len = ntohl(*(uint32_t*)lenBuf);
    if (len > 64 * 1024 * 1024) {
        m_impl->err = "Frame too large";
        m_impl->open = false;
        return "";
    }
    std::string json(len, '\0');
    if (!sslReadExact(&m_impl->ssl, (uint8_t*)json.data(), len)) {
        m_impl->err = "Read body failed";
        m_impl->open = false;
        return "";
    }
    return json;
}

void Gd5TlsClient::close() {
    if (m_impl->open) {
        mbedtls_ssl_close_notify(&m_impl->ssl);
        m_impl->open = false;
    }
    mbedtls_net_free(&m_impl->server_fd);
    mbedtls_ssl_free(&m_impl->ssl);
    mbedtls_ssl_config_free(&m_impl->conf);
    mbedtls_ctr_drbg_free(&m_impl->ctr_drbg);
    mbedtls_entropy_free(&m_impl->entropy);
}

bool Gd5TlsClient::isOpen() const { return m_impl->open; }
std::string Gd5TlsClient::error() const { return m_impl->err; }

// --- Gd5TlsServer ---------------------------------------------------------

struct Gd5TlsServer::Impl {
    mbedtls_net_context    listen_fd;
    mbedtls_net_context    client_fd;
    mbedtls_ssl_context    ssl;
    mbedtls_ssl_config     conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt       cert;
    mbedtls_pk_context     key;
    bool clientConnected = false;
    uint16_t boundPort = 0;
    std::string fp;
};

Gd5TlsServer::Gd5TlsServer() : m_impl(std::make_unique<Impl>()) {
    mbedtls_net_init(&m_impl->listen_fd);
    mbedtls_net_init(&m_impl->client_fd);
    mbedtls_ssl_init(&m_impl->ssl);
    mbedtls_ssl_config_init(&m_impl->conf);
    mbedtls_entropy_init(&m_impl->entropy);
    mbedtls_ctr_drbg_init(&m_impl->ctr_drbg);
    mbedtls_x509_crt_init(&m_impl->cert);
    mbedtls_pk_init(&m_impl->key);
}

Gd5TlsServer::~Gd5TlsServer() { close(); }

bool Gd5TlsServer::listen(const std::string& host, uint16_t port) {
    int ret;
    const char* pers = "mygrant_gd5_server";
    ret = mbedtls_ctr_drbg_seed(&m_impl->ctr_drbg, mbedtls_entropy_func,
                                 &m_impl->entropy, (const uint8_t*)pers,
                                 std::strlen(pers));
    if (ret != 0) return false;

    // Generate ECDSA P-256 key pair.
    ret = mbedtls_pk_setup(&m_impl->key,
                           mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (ret != 0) return false;
    ret = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,
                              mbedtls_pk_ec(m_impl->key),
                              mbedtls_ctr_drbg_random, &m_impl->ctr_drbg);
    if (ret != 0) return false;

    // Self-signed certificate.
    mbedtls_x509write_cert crt;
    mbedtls_x509write_crt_init(&crt);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &m_impl->key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &m_impl->key);
    mbedtls_x509write_crt_set_subject_name(&crt,
        "CN=Greater Diplomacy 5 Real-Time,O=Mygrant Bridge");
    mbedtls_x509write_crt_set_issuer_name(&crt,
        "CN=Greater Diplomacy 5 Real-Time,O=Mygrant Bridge");

    mbedtls_mpi serial;
    mbedtls_mpi_init(&serial);
    mbedtls_mpi_lset(&serial, 1);
    mbedtls_x509write_crt_set_serial(&crt, &serial);
    mbedtls_x509write_crt_set_validity(&crt, "20260101000000", "20271231235959");

    uint8_t certBuf[4096];
    ret = mbedtls_x509write_crt_der(&crt, certBuf, sizeof(certBuf),
                                     mbedtls_ctr_drbg_random, &m_impl->ctr_drbg);
    mbedtls_x509write_crt_free(&crt);
    mbedtls_mpi_free(&serial);
    if (ret < 0) return false;

    // Parse our own certificate.
    size_t certLen = (size_t)ret;
    uint8_t* certStart = certBuf + sizeof(certBuf) - certLen;
    ret = mbedtls_x509_crt_parse_der(&m_impl->cert, certStart, certLen);
    if (ret != 0) return false;

    m_impl->fp = sha256Hex(certStart, certLen);

    // Bind.
    char portStr[8];
    std::snprintf(portStr, sizeof(portStr), "%u", port);
    ret = mbedtls_net_bind(&m_impl->listen_fd, host.c_str(), portStr,
                           MBEDTLS_NET_PROTO_TCP);
    if (ret != 0) return false;

    // Get the actual bound port.
    struct sockaddr_in addr;
    socklen_t addrLen = sizeof(addr);
    getsockname(m_impl->listen_fd.fd, (struct sockaddr*)&addr, &addrLen);
    m_impl->boundPort = ntohs(addr.sin_port);

    // TLS server config.
    ret = mbedtls_ssl_config_defaults(&m_impl->conf, MBEDTLS_SSL_IS_SERVER,
                                       MBEDTLS_SSL_TRANSPORT_STREAM,
                                       MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) return false;

    mbedtls_ssl_conf_authmode(&m_impl->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&m_impl->conf, mbedtls_ctr_drbg_random,
                         &m_impl->ctr_drbg);
    mbedtls_ssl_conf_own_cert(&m_impl->conf, &m_impl->cert, &m_impl->key);

    return true;
}

std::string Gd5TlsServer::fingerprint() const { return m_impl->fp; }

bool Gd5TlsServer::accept() {
    int ret = mbedtls_net_accept(&m_impl->listen_fd, &m_impl->client_fd,
                                  nullptr, 0, nullptr);
    if (ret != 0) return false;

    ret = mbedtls_ssl_setup(&m_impl->ssl, &m_impl->conf);
    if (ret != 0) return false;

    mbedtls_ssl_set_bio(&m_impl->ssl, &m_impl->client_fd,
                        mbedtls_net_send, mbedtls_net_recv, nullptr);

    while ((ret = mbedtls_ssl_handshake(&m_impl->ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE)
            return false;
    }
    m_impl->clientConnected = true;
    return true;
}

bool Gd5TlsServer::sendFrame(const std::string& json) {
    if (!m_impl->clientConnected) return false;
    uint32_t len = htonl((uint32_t)json.size());
    int ret = mbedtls_ssl_write(&m_impl->ssl, (const uint8_t*)&len, 4);
    if (ret != 4) {
        std::fprintf(stderr, "[GD5TLS] sendFrame length write failed: ret=%d (expected 4)\n", ret);
        return false;
    }
    size_t sent = 0;
    while (sent < json.size()) {
        ret = mbedtls_ssl_write(&m_impl->ssl,
                                (const uint8_t*)json.data() + sent,
                                json.size() - sent);
        if (ret <= 0) {
            std::fprintf(stderr, "[GD5TLS] sendFrame body write failed: ret=%d at offset %zu/%zu\n",
                         ret, sent, json.size());
            return false;
        }
        sent += (size_t)ret;
    }
    std::fprintf(stderr, "[GD5TLS] sendFrame OK: %zu bytes (type=%.30s)\n",
                 json.size(), json.c_str());
    return true;
}

std::string Gd5TlsServer::recvFrame() {
    if (!m_impl->clientConnected) return "";
    uint8_t lenBuf[4];
    if (!sslReadExact(&m_impl->ssl, lenBuf, 4)) {
        std::fprintf(stderr, "[GD5TLS] recvFrame length read failed\n");
        m_impl->clientConnected = false;
        return "";
    }
    uint32_t len = ntohl(*(uint32_t*)lenBuf);
    if (len > 64 * 1024 * 1024) {
        m_impl->clientConnected = false;
        return "";
    }
    std::string json(len, '\0');
    if (!sslReadExact(&m_impl->ssl, (uint8_t*)json.data(), len)) {
        m_impl->clientConnected = false;
        return "";
    }
    return json;
}

void Gd5TlsServer::reaccept() {
    if (m_impl->clientConnected) {
        mbedtls_ssl_close_notify(&m_impl->ssl);
        m_impl->clientConnected = false;
    }
    mbedtls_net_free(&m_impl->client_fd);
    mbedtls_ssl_free(&m_impl->ssl);
    mbedtls_net_init(&m_impl->client_fd);
    mbedtls_ssl_init(&m_impl->ssl);
    accept();
}

void Gd5TlsServer::close() {
    if (m_impl->clientConnected) {
        mbedtls_ssl_close_notify(&m_impl->ssl);
        m_impl->clientConnected = false;
    }
    mbedtls_net_free(&m_impl->client_fd);
    mbedtls_net_free(&m_impl->listen_fd);
    mbedtls_ssl_free(&m_impl->ssl);
    mbedtls_ssl_config_free(&m_impl->conf);
    mbedtls_x509_crt_free(&m_impl->cert);
    mbedtls_pk_free(&m_impl->key);
    mbedtls_ctr_drbg_free(&m_impl->ctr_drbg);
    mbedtls_entropy_free(&m_impl->entropy);
}

bool Gd5TlsServer::isOpen() const { return m_impl->clientConnected; }
uint16_t Gd5TlsServer::port() const { return m_impl->boundPort; }

// --- MessageQueue ----------------------------------------------------------

void MessageQueue::push(RawMessage msg) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_queue.push_back(std::move(msg));
}

bool MessageQueue::pop(RawMessage& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_queue.empty()) return false;
    out = std::move(m_queue.front());
    m_queue.pop_front();
    return true;
}

bool MessageQueue::empty() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_queue.empty();
}

} // namespace mygrant
