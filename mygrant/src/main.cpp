// Mygrant — Cross-Game Multiplayer Compatibility Layer
// ODMCL (Open Doctrines) / GDMCL (Greater Diplomacy 5)

#include "bridge.h"
#include "transport.h"
#include "transport_platform.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>

static void usage(const char* prog) {
    std::fprintf(stderr,
        "Usage: %s <mode> [options]\n"
        "\n"
        "Modes:\n"
        "  odmcl     OD client connects to a GD5 server\n"
        "  gdmcl     GD5 client connects to an OD server\n"
        "  gd5test   Test GD5 client (connects to bridge/server)\n"
        "\n"
        "Options:\n"
        "  --invite <gd5rt:...>   GD5 invite string (odmcl mode)\n"
        "  --server <wss://...>   OD server URL (gdmcl mode)\n"
        "  --id-map <path>        Province/country ID mapping JSON\n"
        "  --port <n>             Local listen port (default: auto)\n"
        "  --name <name>          Player display name (default: Player)\n"
        "  --host <addr>          Host to connect to (gd5test, default: 127.0.0.1)\n"
        "\n", prog);
}

static int runGd5TestClient(const char* host, uint16_t port, const char* name) {
    std::printf("GD5 test client connecting to %s:%u\n", host, port);
    mygrant::Gd5TlsClient client;
    if (!client.connect(host, port, "")) {
        std::fprintf(stderr, "Connect failed: %s\n", client.error().c_str());
        return 1;
    }
    std::printf("Connected via TLS\n");

    // Send GD5 handshake
    std::string hello = "{\"type\":\"hello\",\"version\":\"5.0\",\"name\":\"";
    hello += name;
    hello += "\"}";
    client.sendFrame(hello);
    std::printf("Sent: %s\n", hello.c_str());

    // Receive loop — the test client reacts to lobby_state by picking a country
    // and to turn deltas by logging them. This makes it a minimal but functional
    // GD5 player for cross-play testing.
    bool pickedCountry = false;
    int turnCount = 0;
    for (int i = 0; i < 2000; i++) {
        std::string frame = client.recvFrame();
        if (frame.empty()) {
            std::printf("Connection closed\n");
            break;
        }
        if (frame.size() > 500) {
            std::printf("Recv [%zu bytes]: %.100s...\n", frame.size(), frame.c_str());
            // Dump first large turn envelope.
            static bool dumped = false;
            if (!dumped && frame.size() > 1000) {
                dumped = true;
                FILE* f = std::fopen("/tmp/mygrant_envelope.json", "w");
                if (f) { std::fwrite(frame.data(), 1, frame.size(), f); std::fclose(f); }
            }
            if (frame.find("\"turn\":") != std::string::npos) {
                turnCount++;
                if (turnCount % 10 == 0)
                    std::printf("  [%d turns received]\n", turnCount);
            }
        } else {
            std::printf("Recv: %s\n", frame.c_str());
        }

        // React to lobby_state in ANY frame size: pick country.
        if (!pickedCountry && frame.find("\"lobby_state\"") != std::string::npos) {
            std::string pick = "{\"type\":\"select_country\",\"payload\":{\"country_id\":\"1\"}}";
            client.sendFrame(pick);
            std::printf("Sent: %s (picking country 1)\n", pick.c_str());
            pickedCountry = true;
        }

        // Auto-submit empty orders on TurnBegin so the game advances.
        if (pickedCountry && frame.find("\"turn_begin\"") != std::string::npos) {
            // Extract turn number from envelope.
            std::string turnStr = "0";
            size_t tp = frame.find("\"turn\":");
            if (tp != std::string::npos) {
                tp += 7;
                size_t te = frame.find_first_not_of("0123456789", tp);
                if (te != std::string::npos) turnStr = frame.substr(tp, te - tp);
                else turnStr = frame.substr(tp);
            }
            std::string submit = "{\"type\":\"submit\",\"payload\":{\"turn\":\"" +
                turnStr + "\",\"orders\":[]}}";
            client.sendFrame(submit);
            std::printf("Sent: %s\n", submit.c_str());
        }
    }
    return 0;
}

int main(int argc, char* argv[]) {
    std::setbuf(stdout, nullptr);
    std::setbuf(stderr, nullptr);
    WinsockInit wsInit;  // no-op on POSIX
    (void)wsInit;

    if (argc < 2) { usage(argv[0]); return 1; }

    mygrant::BridgeConfig config{};

    if (std::strcmp(argv[1], "gd5test") == 0) {
        const char* host = "127.0.0.1";
        uint16_t port = 38475;
        const char* name = "GD5TestClient";
        for (int i = 2; i < argc; ++i) {
            if (std::strcmp(argv[i], "--host") == 0 && i + 1 < argc)
                host = argv[++i];
            else if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc)
                port = (uint16_t)std::atoi(argv[++i]);
            else if (std::strcmp(argv[i], "--name") == 0 && i + 1 < argc)
                name = argv[++i];
        }
        return runGd5TestClient(host, port, name);
    }

    if (std::strcmp(argv[1], "odmcl") == 0)
        config.mode = mygrant::BridgeMode::ODMCL;
    else if (std::strcmp(argv[1], "gdmcl") == 0)
        config.mode = mygrant::BridgeMode::GDMCL;
    else { usage(argv[0]); return 1; }

    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--invite") == 0 && i + 1 < argc)
            config.gd5_invite = argv[++i];
        else if (std::strcmp(argv[i], "--server") == 0 && i + 1 < argc)
            config.od_server_url = argv[++i];
        else if (std::strcmp(argv[i], "--id-map") == 0 && i + 1 < argc)
            config.id_map_path = argv[++i];
        else if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc)
            config.listen_port = static_cast<uint16_t>(std::atoi(argv[++i]));
        else if (std::strcmp(argv[i], "--host") == 0 && i + 1 < argc)
            config.listen_host = argv[++i];
        else if (std::strcmp(argv[i], "--name") == 0 && i + 1 < argc)
            config.player_name = argv[++i];
        else if (std::strcmp(argv[i], "--upstream") == 0 && i + 1 < argc) {
            std::string up = argv[++i];
            auto colon = up.rfind(':');
            if (colon != std::string::npos) {
                config.upstream_host = up.substr(0, colon);
                config.upstream_port = static_cast<uint16_t>(std::atoi(up.substr(colon + 1).c_str()));
            } else {
                config.upstream_host = up;
            }
        }
    }

    mygrant::Bridge bridge(config);
    return bridge.run();
}
