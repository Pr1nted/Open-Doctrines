// Cross-play with Greater Diplomacy 5 through Mygrant: the Game side of the
// panel in ui/CrossPlayPanel.cpp. Only built with OD_ENABLE_ODMCL.
#ifdef OD_ENABLE_ODMCL

#include "Game.h"

#include <filesystem>

#include "net/Host.h"
#include "ui/CrossPlayPanel.h"

namespace {
std::string normalSlashes(std::string s) {
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}
}  // namespace

void Game::mpOpenCrossPlay(bool host) {
    crossplay::Context ctx;
    // m_dataDir is "<install>/data/": the install is what the converter reads.
    std::string data = m_dataDir;
    while (!data.empty() && (data.back() == '/' || data.back() == '\\')) data.pop_back();
    ctx.odDir = normalSlashes(std::filesystem::path(data).parent_path().string());
    ctx.workDir = normalSlashes(m_dataDir) + "crossplay";
    ctx.gd5Dir = m_config.gd5Dir;
    ctx.playerName = m_mpNameField;
    ctx.hostPort = (host && m_netHost) ? (int)m_netHost->listenPort() : 0;
    ctx.saveGd5Dir = [this](const std::string& dir) {
        m_config.gd5Dir = normalSlashes(dir);
        m_config.save(m_configPath);
    };
    ctx.connectLocal = [this](const std::string& url) { mpJoinBridge(url); };
    m_mpFocus = -1;
    if (host) crossplay::openHost(ctx); else crossplay::openJoin(ctx);
}

// The bridge is a minimal OD server on this computer. The ordinary join, with
// no account: NetSession knows the "mygrant" issuer (see Session.cpp).
void Game::mpJoinBridge(const std::string& localUrl) {
    mpNote(T(""));
    m_mpBridgeJoin = true;
    m_mpRejoin = MpRejoin{};
    m_mpWelcomedOnce = false;
    if (!mpStartSession({localUrl}, "ODMCL")) {
        m_mpBridgeJoin = false;
        return;
    }
    m_mpPage = MpPage::Lobby;
    mpNote(T("Connecting..."));
}

#endif
