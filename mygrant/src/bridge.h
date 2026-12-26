#pragma once
#include "od_codec.h"
#include "gd5_codec.h"
#include <string>
#include <functional>

namespace mygrant {

enum class BridgeMode {
    ODMCL,  // OD client -> GD5 server
    GDMCL,  // GD5 client -> OD server
};

struct BridgeConfig {
    BridgeMode mode;
    std::string listen_host = "127.0.0.1";
    uint16_t    listen_port = 0;      // 0 = auto
    std::string upstream_host;
    uint16_t    upstream_port;
    std::string id_map_path;          // province/country ID mapping JSON
    // GD5-specific (ODMCL mode)
    std::string gd5_invite;           // gd5rt: invite string
    std::string player_name = "Player"; // display name for the local side
    // OD-specific (GDMCL mode)
    std::string od_server_url;        // wss://... OD server
};

// The bridge. Owns both connections and the translation state.
class Bridge {
public:
    explicit Bridge(BridgeConfig config);
    ~Bridge();

    // Start the bridge. Blocks until shutdown.
    int run();

    // Request graceful shutdown.
    void shutdown();

private:
    BridgeConfig m_config;

    // Translation state (loaded from id_map_path)
    // These will call into the Fahr translation core via FFI.
    // Placeholder until Fahr compiler is ready.

    void handle_od_to_gd5(const OdFrame& frame);
    void handle_gd5_to_od(const Gd5Message& msg);
};

} // namespace mygrant
