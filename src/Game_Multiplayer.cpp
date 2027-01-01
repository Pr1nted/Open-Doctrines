// The multiplayer screens: pick a server, host one, sit in a lobby.
//
// Like the account screen, everything here draws what the net layer reports and
// turns clicks into calls. `NetHost` and `NetSession` are non-blocking and know
// nothing about raylib, so a host that cannot be reached makes this screen say
// so rather than stalling a frame.
//
// WHAT THIS SCREEN IS RESPONSIBLE FOR SAYING OUT LOUD
//
// Two things the player cannot discover for themselves, and cannot undo:
//
//   - Joining a game reveals your IP address to whoever is hosting. There is no
//     relay in the middle by design, so this is not something the game can fix.
//     The join page states it and requires an acknowledgement.
//   - Hosting reveals YOUR address to everyone who joins, unless you put a
//     tunnel in front. The host page says so and names free options.
//
// Neither is buried in a policy nobody reads. See net/PRIVACY.md.

#include "Game.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>   // odDiscordInvite bridge, see shell.html
#endif
#include "BuildCosts.h"
#include "MpWidgets.h"
#include "TextInput.h"

#include <cstring>
#include <fstream>
#include <iterator>
#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
  #include <arpa/inet.h>
  #include <ifaddrs.h>
  #include <net/if.h>
  #include <netinet/in.h>
  // For the two secret sidecars: the host's `.odkey` and a joiner's `.odjoin`.
  #include <sys/stat.h>
#endif
#include "Audio.h"
#include "GameInternals.h"
#include "StreamSafe.h"
#include "net/AccountClient.h"
#include "net/BadgeStyle.h"
#include "net/Host.h"
#include "net/HttpClient.h"
#include "net/ServerBook.h"
#include "net/Session.h"
#include "net/TurnRunner.h"
#include "net/TurnClock.h"
#include "net/LobbyMap.h"
#include "net/Socks5.h"
#include "net/TorClient.h"
#include "util/OpenLink.h"
#include <unordered_set>
#include "map/Province.h"
#include "net/HostBook.h"
#include "net/Tunnel.h"
#include "net/WebSocket.h"
#include "net/TurnSeal.h"
#include "net/TurnStore.h"
#include "net/TurnStoreRunner.h"
#include "util/Async.h"
#ifdef OD_ENABLE_ODMCL
#include "ui/CrossPlayPanel.h"
#endif
#include "net/WorldSync.h"
#include "SaveManager.h"

#include <algorithm>
#include <ctime>

namespace {

Color rgba(uint32_t v) {
    return Color{static_cast<unsigned char>(v >> 24), static_cast<unsigned char>(v >> 16),
                 static_cast<unsigned char>(v >> 8),  static_cast<unsigned char>(v)};
}

/** Badges travel comma-separated on the wire; BadgeStyle wants them apart. */
std::vector<std::string> splitBadges(const std::string& csv) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < csv.size()) {
        const size_t comma = csv.find(',', at);
        const std::string one = csv.substr(at, comma == std::string::npos
                                               ? std::string::npos : comma - at);
        if (!one.empty()) out.push_back(one);
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    return out;
}

/**
 * The colour a peer's name is drawn in.
 *
 * A badge from an unofficial issuer gets NO colour. A server configured against
 * a third-party account provider can mint whatever badges it likes, so rendering
 * those identically to real ones would turn the badge into a lie anyone can
 * tell. See BadgeStyle.h.
 */
Color peerNameColor(const std::string& badgesCsv, bool officialIssuer) {
    if (!officialIssuer) return Color{205, 210, 220, 255};
    return rgba(badgeNameColor(splitBadges(badgesCsv)));
}

/**
 * Draws a peer's badge tags right-aligned, returning the new right edge.
 * Unofficial badges are marked as such rather than quietly shown.
 */
int drawBadgeTags(const std::string& badgesCsv, bool officialIssuer, int rightX, int y) {
    const std::vector<std::string> badges = splitBadges(badgesCsv);
    for (size_t i = badges.size(); i-- > 0;) {
        std::string tag = badgeTag(badges[i]);
        if (!officialIssuer) tag += " (unverified)";
        rightX -= MeasureText(tag.c_str(), 13);
        DrawText(tag.c_str(), rightX, y, 13,
                 officialIssuer ? rgba(badgeTagColor(badges[i]))
                                : Color{170, 150, 120, 255});
        rightX -= 8;
    }
    return rightX;
}

// MpButton, buttonAt, drawButton, drawField and wrapText now live in
// src/MpWidgets.h, because the looking-for-a-game board draws with them too.

int drawWrapped(const std::string& text, int x, int y, int width, int fontSize,
                Color color) {
    return wrapText(text, x, y, width, fontSize, color, true);
}

/**
 * The height the same text would occupy, without drawing it.
 *
 * A panel drawn at a guessed height and then filled with text that wraps
 * further is a panel with its own contents sitting on the border -- which is
 * exactly what the join screen's warning did.
 */
int measureWrapped(const std::string& text, int width, int fontSize) {
    return wrapText(text, 0, 0, width, fontSize, BLANK, false);
}

/**
 * Seconds as a person would say them.
 *
 * A long-form campaign is measured in days, and "172800 seconds per turn" is
 * a number nobody can check at a glance -- which matters, because a typo here
 * is a game that either rushes everyone or never ends. The largest sensible
 * unit is used, with the remainder when there is one.
 */
std::string durationWords(int seconds) {
    if (seconds <= 0) return "no countdown at all";

    struct Unit { const char* one; const char* many; int size; };
    static const Unit units[] = {
        {"year",   "years",   365 * 24 * 3600},
        {"day",    "days",    24 * 3600},
        {"hour",   "hours",   3600},
        {"minute", "minutes", 60},
        {"second", "seconds", 1},
    };

    for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); i++) {
        const Unit& u = units[i];
        if (seconds < u.size) continue;
        const int whole = seconds / u.size;
        const int rest  = seconds % u.size;
        std::string out = std::to_string(whole) + " " + (whole == 1 ? u.one : u.many);
        // One level of remainder only: "2 days 6 hours" is useful, and
        // "2 days 6 hours 3 minutes 9 seconds" is a serial number.
        if (rest > 0 && i + 1 < sizeof(units) / sizeof(units[0])) {
            const Unit& n = units[i + 1];
            const int sub = rest / n.size;
            if (sub > 0)
                out += " " + std::to_string(sub) + " " + (sub == 1 ? n.one : n.many);
        }
        return out;
    }
    return "no countdown at all";
}

const char* phaseWords(NetSession::Phase p) {
    switch (p) {
        case NetSession::Phase::Idle:        return "";
        case NetSession::Phase::Connecting:  return "Connecting to the server...";
        case NetSession::Phase::Fetching:    return "Checking the game...";
        case NetSession::Phase::Minting:     return "Getting permission to join...";
        case NetSession::Phase::Handshaking: return "Joining...";
        case NetSession::Phase::Lobby:       return "In the lobby";
        case NetSession::Phase::InGame:      return "In game";
        case NetSession::Phase::Closed:      return "Disconnected";
    }
    return "";
}

}  // namespace

// --------------------------------------------------------------------- open --

void Game::openMultiplayerMenu() {
    m_currentScreen = SCREEN_MULTIPLAYER;
    m_mpPage = MpPage::Hub;
    m_mpFocus = -1;
    m_mpNote.clear();
    m_mpNoteTimer = 0.0f;
    m_mpSelected = -1;
    m_mpIpWarningAccepted = false;
    m_mpPlayersTab = false;

    tunnelSetToolsDir(mpToolsDir());

    if (!m_serverBook) {
        m_serverBook = new ServerBook();
        m_serverBook->load(m_dataDir + "/servers.json");
    }
    m_serverBook->sort();

    if (m_mpNameField.empty()) {
        const AccountInfo info = AccountClient::get().account();
        m_mpNameField = info.nickname.empty() ? "OpenDoctrines game"
                                              : info.nickname + "'s game";
    }
    if (m_mpPortField.empty()) m_mpPortField = "27015";
    // Long-form (0, no timer) needs orders sealed, and a build without the
    // sealing code cannot host one; see mpStartHosting. Five minutes there,
    // so the default is a game it can actually open.
    if (m_mpTurnField.empty()) m_mpTurnField = turnSealAvailable() ? "0" : "300";

    // Asked once, on the way in, so the hub can say how many games are open
    // instead of offering a board that might be empty. It is not polled from
    // the hub -- only the board itself does that, and only while it is open.
    lfgRefresh(false);
}

int Game::mpTurnSeconds() const {
    // Thirty days. Long enough for the slowest campaign anybody would run,
    // short enough that a typo cannot set a deadline beyond a lifetime.
    return std::clamp(atoi(m_mpTurnField.c_str()), 0, 2592000);
}

std::string Game::mpToolsDir() const { return m_dataDir + "tools"; }

void Game::mpRefreshSaves() {
    m_mpSavePaths.clear();
    m_mpSaveNames.clear();
    const std::string dir = m_dataDir + "saves/multiplayer/";
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!e.is_regular_file(ec)) continue;
        const std::string path = e.path().string();
        if (path.size() < 5 || path.compare(path.size() - 5, 5, ".odsv") != 0) continue;
        m_mpSavePaths.push_back(path);
        m_mpSaveNames.push_back(e.path().stem().string());
    }
    // Newest first: the campaign somebody is actually running is the one they
    // touched last, and making them scroll to it is the wrong default.
    std::vector<size_t> order(m_mpSavePaths.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        std::error_code e1, e2;
        const auto ta = std::filesystem::last_write_time(m_mpSavePaths[a], e1);
        const auto tb = std::filesystem::last_write_time(m_mpSavePaths[b], e2);
        return ta > tb;
    });
    std::vector<std::string> paths, names;
    for (size_t i : order) { paths.push_back(m_mpSavePaths[i]); names.push_back(m_mpSaveNames[i]); }
    m_mpSavePaths.swap(paths);
    m_mpSaveNames.swap(names);
    // Not std::clamp: with nothing saved the upper bound is -1, and clamping to
    // a range that ends before it starts is undefined -- it happened to return
    // -1 here and could as well have returned 0, which indexes an empty vector.
    // An empty list has no valid index, and -1 is what the readers check for.
    m_mpSaveIndex = m_mpSavePaths.empty()
                        ? -1
                        : std::min(std::max(m_mpSaveIndex, 0),
                                   (int)m_mpSavePaths.size() - 1);
}

void Game::mpSaveSeats() {
    // Only the host holds the authoritative roster, and only it owns the save.
    if (!m_netHost || m_currentSavePath.empty()) return;

    HostBook book;
    book.mapId = m_mpMapId;
    book.turnNumber = (uint32_t)std::max(0, m_turnNumber);

    // Bans outlive the process, or they are not bans. Somebody barred on
    // Tuesday must not simply walk back in when the campaign resumes.
    book.bans = m_netHost->lobby().bans();

    // And the table's own rules, so continuing plays as it played.
    book.settings.turnSeconds = (uint32_t)mpTurnSeconds();
    book.settings.maxPlayers  = (uint8_t)std::clamp(m_mpMaxPlayers, 2, 32);
    book.settings.lateJoin    = (uint8_t)(m_mpLateJoin ? 1 : 0);
    book.settings.absent      = (uint8_t)(m_mpAbsent ? 1 : 0);
    book.settings.assignment  = (uint8_t)(m_mpAssignment ? 1 : 0);
    book.settings.bindAll     = m_mpBindAll;
    book.settings.listed      = m_mpListed;
    book.settings.port        = (uint16_t)std::clamp(atoi(m_mpPortField.c_str()), 0, 65535);
    book.settings.voiceLink   = netVoiceLinkValid(m_mpVoiceLink) ? m_mpVoiceLink : "";
    for (const NetPeer& p : m_netHost->lobby().roster()) {
        if (p.psid.empty() || p.countryId == 0) continue;
        // Written whether or not they are connected right now: somebody who
        // closed the game an hour ago is exactly who this is for.
        const LobbyMember* m = m_netHost->lobby().findByPsid(p.psid);
        book.seats.push_back({p.psid, p.name, p.countryId, m && m->awayIdle});
    }

    // Where the campaign is, so a restart carries on rather than starts over.
    book.campaign.inGame = m_netHost->lobby().state() == NetSessionState::Game;
    if (book.campaign.inGame && m_mpTurns && m_mpTurns->running()) {
        book.campaign.openTurn = m_mpTurns->turnNumber();
        book.campaign.turnDeadlineMs = m_mpTurnDeadlineEpochMs;
    } else if (m_mpResumeTurn != 0) {
        // Resumed but the turn has not reopened yet: the deadline read back is
        // still the one that applies, and must survive another restart now.
        book.campaign.openTurn = m_mpResumeTurn;
        book.campaign.turnDeadlineMs = m_mpResumeDeadlineMs;
    }
    book.campaign.sessionCode = m_netHost->code().empty() ? m_mpReopenCode
                                                          : m_netHost->code();
    book.save(m_currentSavePath);
    m_mpCheckpointDirty = true;
}

void Game::mpSavePendingOrders() {
    if (!m_netHost || m_currentSavePath.empty() || !m_mpTurns || !m_mpTurns->running())
        return;
    const uint32_t turn = m_mpTurns->turnNumber();
    PendingOrdersBook book;
    book.turn = turn;
    for (const LobbyMember& m : m_netHost->lobby().members()) {
        if (m.spectator || m.countryId == 0 || m.psid.empty()) continue;
        if (m.submittedTurn != turn || (!m.submitted && !m.malformed)) continue;
        // The host's own seat submits an empty payload: its orders are already
        // in this world. Kept anyway, so "the host was ready" survives too.
        book.entries.push_back({m.psid, m.malformed, m.orders});
    }
    m_mpCheckpointDirty = true;
    if (book.entries.empty()) { PendingOrdersBook::remove(m_currentSavePath); return; }
    book.save(m_currentSavePath);
}

TurnStoreKind Game::mpStoreKind() const {
    // Ordered so the default is first: the session's own storage needs nothing
    // enabled and no third party, which is the right answer for almost everyone.
    switch (m_mpStore) {
        case 1:  return TurnStoreKind::JsonBlob;
        case 2:  return TurnStoreKind::R2;
        case 3:  return TurnStoreKind::Manual;
        default: return TurnStoreKind::DurableObject;
    }
}

void Game::mpNote(const std::string& text, bool error) {
    m_mpNote = text;
    m_mpNoteError = error;
    m_mpNoteTimer = 6.0f;
    // A dedicated server has no screen to show this on, and these are exactly
    // the lines its operator is waiting for: a campaign resumed, a code that
    // changed, a relay that dropped. Into the log instead.
    if (m_headless) {
        std::printf("[%s] %s\n", error ? "host WARN" : "host", text.c_str());
        std::fflush(stdout);
    }
}

// ------------------------------------------------------------------ actions --

void Game::mpStartHosting() {
    // Said before anything is registered or opened. A long-form game seals
    // every player's orders (TurnSeal.h), and a build without mbedTLS has
    // nothing to seal with, so the key could never be made -- which used to
    // surface as "could not create the key" after the whole game was set up.
    // The web build links mbedcrypto for this (OD_WEB_SEAL), so it passes.
    if (mpTurnSeconds() == 0 && !turnSealAvailable()) {
        mpNote(T("This build can only host games with timed turns. Set the seconds per turn on the Turns tab."), true);
        return;
    }
    AccountClient& account = AccountClient::get();
    if (account.status() != AccountClient::Status::SignedIn) {
        mpNote(T("Please log in to proceed"), true);
        return;
    }

    // A server credential is what makes per-player pseudonyms on this server
    // stable. It is issued once and kept; registering again would make every
    // returning player look like a stranger, so it is cached in the config.
    if (m_config.serverCredential.empty()) {
        if (m_mpRegisterState.load() == MpRegister::Working) return;

        mpNote(T("Registering this server with the account service..."));
        m_mpHostAfterRegister = true;
        m_mpRegisterState.store(MpRegister::Working);
        if (m_mpRegisterThread.joinable()) m_mpRegisterThread.join();

        const std::string issuer = account.issuer();
        const std::string token = account.sessionToken();
        auto registerServer = [this, issuer, token] {
            HttpRequest req;
            req.method = "POST";
            req.url = issuer + "/server/register";
            req.bearer = token;
            req.allowInsecure = issuer.rfind("http://localhost", 0) == 0 ||
                                issuer.rfind("http://127.0.0.1", 0) == 0;
            const HttpResponse res = httpRequest(req);
            const std::string credential =
                httpJsonString(res.body, "serverCredential", 4096);
            {
                std::lock_guard<std::mutex> lock(m_mpRegisterMutex);
                if (res.ok() && !credential.empty()) {
                    m_mpRegisterResult = credential;
                } else {
                    const std::string why = !res.error.empty() ? res.error
                        : httpJsonString(res.body, "message", 512);
                    m_mpRegisterError = why.empty()
                        ? "Could not register this server with the account service."
                        : why;
                }
            }
            m_mpRegisterState.store(m_mpRegisterResult.empty() ? MpRegister::Failed
                                                               : MpRegister::Done);
        };
#if defined(OD_NO_THREADS)
        registerServer();   // no threads (DOS): inline, and it fails at once offline
#elif defined(__EMSCRIPTEN__)
        // No threads in a browser either, but a network: queued for odasync,
        // whose request hands the tab back while it waits. Picked up in
        // updateMultiplayerMenu() exactly as the thread's result is.
        odasync::run(std::move(registerServer));
#else
        m_mpRegisterThread = std::thread(std::move(registerServer));
#endif
        return;     // picked up in updateMultiplayerMenu()
    }

    mpOpenHost();
}

void Game::mpOpenHost() {
    AccountClient& account = AccountClient::get();
    if (!m_netHost) m_netHost = new NetHost();
    m_mpOpenFailed = false;      // a fresh attempt gets a fresh complaint

    // The code this campaign had last time, read BEFORE the session is opened
    // so the account service can be asked for it again. Players saved it; a
    // new one every restart is a server nobody can find a second time.
    {
        std::string bookPath;
        if (m_mpWorldPreloaded) bookPath = m_currentSavePath;
        else if (m_mpResume && m_mpSaveIndex >= 0 && m_mpSaveIndex < (int)m_mpSavePaths.size())
            bookPath = m_mpSavePaths[(size_t)m_mpSaveIndex];
        HostBook book;
        if (!bookPath.empty() && HostBook::load(bookPath, book))
            m_mpReopenCode = book.campaign.sessionCode;
    }

    NetHost::Config cfg;
    cfg.issuer = account.issuer();
    cfg.token = account.sessionToken();
    cfg.serverCredential = m_config.serverCredential;
    cfg.sessionName = m_mpNameField.empty() ? "OpenDoctrines game" : m_mpNameField;
    {
        // Who is hosting, from the signed-in account. Without this the host's
        // own row is blank and every joiner is told the server has no name.
        const AccountInfo me = account.account();
        cfg.hostName = me.nickname;
        std::string badges;
        for (const std::string& b : me.badges) {
            if (!badges.empty()) badges += ",";
            badges += b;
        }
        cfg.hostBadges = badges;
    }
    cfg.gameVersion = OD_VERSION_STRING;
    // The mods a joiner has to match. Never set before, on either host path,
    // so NetHost::Config::requiredMods was always empty and the check at
    // Host.cpp's modAttestDecode had nothing to compare against -- the whole
    // feature was wired end to end except for this line.
    cfg.requiredMods = m_mpRequiredMods;
    cfg.listed = m_mpListed;
    cfg.showBadges = true;
    cfg.turnSeconds = (uint32_t)mpTurnSeconds();
    cfg.anonymous = m_mpAnonymous;
    cfg.dedicated = m_mpDedicated;
    cfg.viaRelay  = m_mpViaRelay;
    cfg.store = mpStoreKind();
    // A dedicated server, or anything with turns an hour or longer, is a game
    // people leave and come back to: the session must survive its host
    // restarting, and it keeps its code when it does.
    cfg.durable = m_mpDedicated || cfg.turnSeconds >= 3600;
    cfg.reopenCode = m_mpReopenCode;
    cfg.freshToken = [] { return AccountClient::get().sessionToken(); };

    // Long-form needs a key to seal orders with, and the SAME key every time
    // this campaign resumes: orders submitted while the host was away were
    // sealed with whatever it was, and a fresh one would open none of them --
    // which the turn logic would faithfully report as everybody having sent
    // nothing. So it is loaded if this save already has one, and only minted
    // when it does not.
    //
    // Kept out of the `.odhost` sidecar deliberately. See TurnSeal.h: that file
    // sits beside a save people share, and this is the one secret here.
    if (longFormNeedsSealKey(cfg.turnSeconds, cfg.store)) {
        TurnSealKey key;
        if (!turnSealKeyLoad(m_currentSavePath, key)) {
            if (!turnSealKeyGenerate(key)) {
                mpNote("Could not create the key that keeps orders private. "
                       "This game cannot be hosted long-form.", true);
                return;
            }
            if (!m_currentSavePath.empty() && !turnSealKeySave(m_currentSavePath, key)) {
                // Refused rather than played. Hosting with a key that will not
                // survive the process means every submission made after the
                // host next closes opens as nothing, days later, with no
                // visible cause -- far worse than not starting.
                mpNote("Could not save the order key beside this game. Long-form "
                       "needs it to survive the host closing, so hosting stopped.",
                       true);
                return;
            }
        }
        cfg.sealKey = key.toText();
        // The host opens its own players' submissions, so it keeps the key
        // too -- and the store kind, which until now only the setup screen
        // knew about.
        m_mpSealKey   = key;
        m_mpStoreKind = cfg.store;
    }

    cfg.lobby.assignment = m_mpAssignment == 0 ? NetAssignment::HostAssigns
                                               : NetAssignment::PlayersPick;
    cfg.lobby.lateJoin = m_mpLateJoin == 0 ? NetLateJoin::Refuse : NetLateJoin::Spectate;
    cfg.lobby.absent   = m_mpAbsent == 0 ? NetAbsent::Ai : NetAbsent::Idle;
    cfg.lobby.chat     = m_mpChat;
    cfg.bindAll = m_mpBindAll;
    cfg.port = (uint16_t)std::clamp(atoi(m_mpPortField.c_str()), 0, 65535);
    cfg.lobby.maxPlayers = (uint8_t)m_mpMaxPlayers;

    if (!m_netHost->open(cfg)) {
        mpNote(m_netHost->error().empty() ? "Could not start hosting."
                                          : m_netHost->error(), true);
        return;
    }
    m_netHost->setMapName(m_mpMapId);
    mpRefreshSessionInfo();
    m_mpPage = MpPage::Lobby;

    // A tunnel, if the host wants one and has one. Started here rather than
    // before the listener so it publishes a port that is already accepting.
    tunnelSetToolsDir(mpToolsDir());
    tunnelSetStateDir(m_dataDir);     // an onion's keys ARE its address; keep them
    const std::vector<TunnelProvider> providers = tunnelProvidersAvailable();
    // A relayed host binds no port, so there is nothing for a tunnel to reach:
    // starting one would publish an address that answers nothing.
    //
    // NOT WHEN THERE IS NO HOST SCREEN. m_mpUseTunnel is a checkbox on that
    // screen and defaults to on, and serverBegin maps eleven config fields onto
    // these m_mp* members -- bindAll and relay among them -- but not this one.
    // So the dedicated server started a cloudflared tunnel here on every
    // session, then reported "no tunnel is running" from its own block, which
    // correctly honoured `tunnel: off`, and announced the address five seconds
    // later. An operator who set the flag specifically to stay off the public
    // internet was published to it and told they were not.
    //
    // The condition is m_headless rather than a new flag because the dedicated
    // server owns tunnels through ServerConfig::tunnel and starts them itself,
    // for every mode -- so nothing headless should ever open one HERE, and
    // there is no assignment left for a future config field to forget. It also
    // stops `tunnel: auto` starting two.
    const TunnelWanted want{m_mpUseTunnel, m_headless, m_mpBindAll, m_mpViaRelay};
    if (tunnelWantedByHost(want) && !providers.empty()) {
        // Tor only when the host ticked it; otherwise the best of the rest.
        TunnelProvider p = TunnelProvider::None;
        for (TunnelProvider q : providers)
            if (m_mpUseTor ? q == TunnelProvider::Tor : q != TunnelProvider::Tor) { p = q; break; }
        if (p == TunnelProvider::None) p = providers.front();

        // Being installed is not being usable. Starting something that cannot
        // get an address wastes the host half a minute and then fails, so it is
        // only started when it was chosen on purpose.
        if (!tunnelProviderWorksUnattended(p) && m_mpTunnelChoice == 0) {
            mpNote("No tunnel was started: nothing installed here can open one on "
                   "its own. Install cloudflared from the host screen, or forward "
                   "a port.", true);
        } else {
        if (!m_mpTunnel) m_mpTunnel = new Tunnel();
        std::string why;
        if (!m_mpTunnel->start(p, m_netHost->listenPort(), why)) {
            // Not fatal: the game is still hosted, just not published. A host
            // on a LAN or with a forwarded port needs no tunnel at all.
            mpNote(why, true);
        } else {
            mpNote(std::string("Opening a tunnel via ") + tunnelProviderName(p) + "...");
        }
        }
    }

    // ── A WORLD THAT IS ALREADY HERE ──
    //
    // The dedicated server loads its world itself, before it opens anything,
    // so that a bad map or a broken save is found before a session exists.
    // This function then started a SECOND load of the same map -- which
    // unloaded the first and was never driven to completion, because nothing
    // on a server calls updateLoading() after startup. Every dedicated session
    // ran on an unloaded world and published no countries.
    if (m_mpWorldPreloaded) {
        m_mpWorldPreloaded = false;
        mpHostWorldReady();
        return;
    }

    // Load the world NOW rather than when the game starts: the lobby needs real
    // countries to offer, and starting is then instant instead of every player
    // waiting on the host's disk.
    if (m_mpResume) {
        // Continuing a campaign. The world comes off disk complete -- turns
        // already replayed by the ordinary save loader -- so there is no map to
        // resolve and nothing to generate. Seats are restored once it lands, in
        // mpOnWorldLoaded, because the lobby has to exist first.
        if (m_mpSaveIndex < 0 || m_mpSaveIndex >= (int)m_mpSavePaths.size()) {
            mpNote(T("Pick a saved game to continue first."), true);
            return;
        }
        const std::string savePath = m_mpSavePaths[(size_t)m_mpSaveIndex];
        HostBook book;
        if (HostBook::load(savePath, book)) {
            // The rules this table was played by. Restored before anyone can
            // connect, so the first joiner meets the game as it was, not as
            // whatever this screen happened to be showing.
            m_mpTurnField  = std::to_string(book.settings.turnSeconds);
            m_mpMaxPlayers = std::clamp((int)book.settings.maxPlayers, 2, 32);
            m_mpLateJoin   = book.settings.lateJoin;
            m_mpAbsent     = book.settings.absent;
            m_mpAssignment = book.settings.assignment;
            m_mpBindAll    = book.settings.bindAll;
            m_mpListed     = book.settings.listed;
            if (!book.settings.voiceLink.empty()) m_mpVoiceLink = book.settings.voiceLink;
            if (book.settings.port != 0)
                m_mpPortField = std::to_string(book.settings.port);
        }
        if (!book.mapId.empty()) {
            // Joiners are told a map NAME and find it themselves, so a resumed
            // game must announce the same one the original did.
            m_mpMapId = book.mapId;
            m_netHost->setMapName(m_mpMapId);
        }
        m_mpLoad = MpLoad::HostOpen;
        mpNote("Continuing " + m_mpSaveNames[(size_t)m_mpSaveIndex] + "...");
        startLoadingSave(savePath);
        m_currentScreen = SCREEN_LOADING;
        return;
    }

    std::string path, name;
    if (!mpResolveMap(m_mpMapId, path, name)) {
        mpNote(T("Could not find that map on this machine."), true);
        return;
    }
    m_mpLoad = MpLoad::HostOpen;
    mpNote("Loading " + name + "...");
    m_newWorldFog = m_config.fogOfWarWorlds && m_mpFog;
    m_newWorldAtrocities = m_mpAtrocities;
    // startNewGameWithName, NOT startNewGame: the latter loads synchronously
    // and ends by putting the player straight onto the map, which for a host is
    // exactly wrong -- they should land back in the lobby waiting for people.
    // This one loads a step per frame and finishes in LOAD_FINALIZE, where
    // mpOnWorldLoaded() decides where to go. It also creates the auto-save, and
    // the host needs that: the snapshot and every turn delta are read from it.
    startNewGameWithName(path, m_mpNameField.empty() ? name : m_mpNameField);
}

void Game::mpBeginJoin(const std::string& address, const std::string& code) {
    // ── CLEAR THE LAST COMPLAINT BEFORE MAKING A NEW ATTEMPT ──
    //
    // The note survives until something replaces it, so a failure from a
    // previous try stayed on screen while the player fixed the thing it was
    // complaining about. "that is not a usable WebSocket address" sat under a
    // join that no longer had an address in it at all -- the message was true
    // when written and a lie by the time it was read, which is worse than no
    // message, because it points at the attempt in front of you.
    mpNote(T(""));
    m_mpBridgeJoin = false;

    AccountClient& account = AccountClient::get();
    if (account.status() != AccountClient::Status::SignedIn) {
        // ── A JOIN CANNOT START WITHOUT AN ACCOUNT, SO SEND THEM TO MAKE ONE ──
        //
        // Joining goes through the account service, which vouches for the
        // player to the host -- so with no account there is nothing to try. It
        // used to stop here with a one-line note, which on a blank-address
        // relay join read as a dead button: the player clicks Join and, as far
        // as they can tell, nothing happens. Carry the code and open the
        // Account screen instead, so the next step is in front of them.
        m_pendingJoinCode = code;
        mpNote(T("Sign in first -- your account vouches for you on the server."), true);
        m_currentScreen = SCREEN_ACCOUNT;
        return;
    }
    if (!ServerBook::validCode(code)) {
        mpNote(T("That invite code does not look right."), true);
        return;
    }

    // ── AN EMPTY ADDRESS IS NOT A MISTAKE ANY MORE ──
    //
    // It used to be refused with "Enter the server's address.", which made the
    // code alone useless -- and left a browser with no way in at all, since a
    // Discord Activity may only reach the hosts in its URL mappings and cannot
    // open a socket to a home connection or a tunnel whatever is typed.
    //
    // No address now means "go through the account service's relay", which the
    // code alone is enough to name. Handing NetSession an empty list is how
    // that is asked for; see the relay note in Session.cpp.
    std::vector<std::string> candidates;
    if (!address.empty()) {
        // Every plausible route, in order. A host is often reachable by one
        // address from outside and a different one from the same network, and
        // the player has no way to know which applies to them.
        const bool schemed = address.rfind("ws://", 0) == 0 || address.rfind("wss://", 0) == 0;
        const bool onion = address.size() > 6 &&
                           address.compare(address.size() - 6, 6, ".onion") == 0;
        if (!schemed && !onion && address.find(':') == std::string::npos &&
            address.find('.') != std::string::npos &&
            address.find_first_not_of("0123456789.") != std::string::npos) {
            // A bare host NAME -- "mygame.onrender.com", a tunnel's address --
            // is almost always behind TLS on 443. Dialled as plain ws:// on
            // port 80 it met an HTTPS redirect and failed. Tried first, then
            // the old guesses, so a LAN name still works.
            candidates.push_back("wss://" + address);
        }
        candidates.push_back(address);
        if (!schemed && address.find(':') == std::string::npos) {
            // No port given: try the default before giving up on the address.
            candidates.push_back(address + ":27015");
        }
    }

    m_mpRejoin = MpRejoin{};
    m_mpWelcomedOnce = false;
    if (!mpStartSession(candidates, code)) return;
    m_mpPage = MpPage::Lobby;
    mpNote(T("Connecting..."));
}

bool Game::mpStartSession(const std::vector<std::string>& candidates,
                          const std::string& code) {
    AccountClient& account = AccountClient::get();
    // A session is single-use: once it has closed it refuses to join again,
    // which is why a player whose connection dropped could not get back in
    // without first pressing Leave on a lobby page they were no longer on.
    if (m_netSession && m_netSession->phase() != NetSession::Phase::Idle) {
        m_netSession->leave();
        delete m_netSession;
        m_netSession = nullptr;
    }
    if (!m_netSession) m_netSession = new NetSession();
    m_mpLastJoinCandidates = candidates;
    m_mpLastJoinCode = code;
    // A cross-play join dials the local Mygrant bridge, which needs no account.
    const std::string issuer = m_mpBridgeJoin ? "mygrant" : account.issuer();
    const std::string token = m_mpBridgeJoin ? "local" : account.sessionToken();
    if (!m_netSession->join(candidates, issuer, code,
                            token, OD_VERSION_STRING, "")) {
        mpNote(m_netSession->error().empty() ? "Could not start joining."
                                             : m_netSession->error(), true);
        return false;
    }
    return true;
}

void Game::mpUpdateRejoin() {
    if (!m_mpRejoin.active) return;
    const double now = GetTime();
    // Still trying the last attempt.
    if (m_netSession && m_netSession->phase() != NetSession::Phase::Closed &&
        m_netSession->phase() != NetSession::Phase::Idle)
        return;
    if (now < m_mpRejoin.nextAt) return;
    m_mpRejoin.attempt++;
    // 2, 4, 8, 16 seconds, then every 30: a server restarting takes a minute,
    // and a player who walked away should not come back to a thousand tries.
    m_mpRejoin.nextAt = now + std::min(30.0, 2.0 * (1 << std::min(m_mpRejoin.attempt, 4)));
    mpStartSession(m_mpLastJoinCandidates, m_mpLastJoinCode);
}

void Game::mpJoinSaved(size_t index) {
    if (!m_serverBook || index >= m_serverBook->entries().size()) return;
    const ServerEntry e = m_serverBook->entries()[index];
    m_mpCodeField = e.code;
    m_mpAddressField = e.address;
    m_mpJoinEntryName = e.name;
    if (e.oneClick()) {
        // Nothing to ask: the code is known and either there is no address
        // (the relay) or the player already accepted showing it their IP.
        m_mpIpWarningAccepted = true;
        mpBeginJoin(e.address, e.code);
        return;
    }
    // Something is missing -- no code yet, or an address never agreed to --
    // so the form, filled in, says what.
    m_mpPage = MpPage::Join;
    m_mpIpWarningAccepted = false;
    m_mpFocus = e.code.empty() ? 1 : 0;
}

void Game::drawMpRejoinBanner() {
    if (!m_mpRejoin.active) return;
    const int w = std::min(m_screenW - 40, 720), h = 64;
    const Rectangle r{(float)(m_screenW - w) / 2, 52.0f, (float)w, (float)h};
    DrawRectangleRounded(r, 0.15f, 8, Color{52, 30, 26, 240});
    DrawRectangleRoundedLines(r, 0.15f, 8, Color{210, 140, 110, 230});
    const double left = std::max(0.0, m_mpRejoin.nextAt - GetTime());
    const bool trying = m_netSession && m_netSession->phase() != NetSession::Phase::Closed &&
                        m_netSession->phase() != NetSession::Phase::Idle;
    const std::string line1 = T("Lost the connection to the server. Your country is kept for you.");
    const std::string line2 = trying
        ? std::string(T("Reconnecting..."))
        : TextFormat(T("Trying again in %d s (attempt %d)."), (int)left + 1, m_mpRejoin.attempt + 1);
    DrawText(line1.c_str(), (int)r.x + 14, (int)r.y + 10, 16, Color{240, 210, 195, 255});
    DrawText(line2.c_str(), (int)r.x + 14, (int)r.y + 36, 14, Color{210, 180, 165, 255});
    const Vector2 mouse = getMouse();
    const bool click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
    const MpButton now = buttonAt(r.x + r.width - 250, r.y + 15, 120, 34, mouse);
    drawButton(now, "Retry now", 14, Color{60, 44, 36, 230}, Color{200, 150, 120, 220});
    if (click && now.hovered && !trying) m_mpRejoin.nextAt = 0.0;
    const MpButton leave = buttonAt(r.x + r.width - 122, r.y + 15, 108, 34, mouse);
    drawButton(leave, "Leave", 14, Color{60, 36, 36, 230}, Color{190, 120, 120, 220});
    if (click && leave.hovered) {
        m_mpRejoin = MpRejoin{};
        mpLeave();
        unloadGameData();
        m_paused = false;
        m_currentScreen = SCREEN_MENU;
    }
}

void Game::mpLeave() {
#ifdef OD_ENABLE_ODMCL
    crossplay::stop();   // the bridge lives only as long as the game it carries
#endif
    m_mpBridgeJoin = false;
    // The tunnel goes with the game that opened it: an orphan would keep a port
    // published after there is nothing behind it.
    if (m_mpTunnel) { m_mpTunnel->stop(); delete m_mpTunnel; m_mpTunnel = nullptr; }
    if (m_netSession) { m_netSession->leave(); delete m_netSession; m_netSession = nullptr; }
    // Before the host goes: seats claimed since the last turn resolved would
    // otherwise be lost, and re-picking is exactly what this is meant to spare.
    if (m_netHost)    { mpSaveSeats(); m_netHost->close(); delete m_netHost; m_netHost = nullptr; }
    // ── THE TURN CLOCK BELONGS TO THE GAME THAT STARTED IT ──
    //
    // It used to survive until the process exited, so hosting a SECOND game in
    // one sitting inherited the first one's turn number, its turn length and
    // its deadline. Because it was still `running()`, the new game never began
    // a turn at all: no TurnBegin reached anybody, and the stale deadline was
    // already long past, so the first frame resolved a turn nobody had played
    // and broadcast whatever delta that number happened to name.
    if (m_mpTurns)    { delete m_mpTurns;    m_mpTurns = nullptr; }
    m_mpDeadlineMs.clear();
    // What belonged to that session: its map, its voice link, its deadline.
    m_mpLobbyMap = LobbyMap{};
    m_mpLobbyMapTexKey.clear();
    if (m_mpLobbyMapTex.id != 0) { UnloadTexture(m_mpLobbyMapTex); m_mpLobbyMapTex = Texture2D{}; }
    m_mpVoiceLink.clear();
    m_mpTurnDeadlineEpochMs = 0;
    m_mpPickingCountry = false;
    m_mpAssignTarget = 0;
    m_mpPage = MpPage::Hub;
    m_mpPlayersTab = false;
    m_mpIpWarningAccepted = false;
}

void Game::mpShutdown() {
    // Deleting these in Game.cpp would be deleting through a forward
    // declaration -- the destructors would not run at all. They are deleted
    // here, where every type is complete.
    mpLeave();
    // The game's own Tor, if it started one. It would exit by itself once
    // this process is gone (__OwningControllerProcess); this is just sooner.
    torclient::shutdown();
    if (m_mpRegisterThread.joinable()) m_mpRegisterThread.join();
    if (m_serverBook) { delete m_serverBook; m_serverBook = nullptr; }
    if (m_mpTurns)    { delete m_mpTurns;    m_mpTurns = nullptr; }
    // Its destructor joins the worker, so this blocks until any request in
    // flight finishes. That is the point: a half-sent set of orders is worse
    // than a slow exit.
    if (m_mpStoreRunner)    { delete m_mpStoreRunner;    m_mpStoreRunner = nullptr; }
    if (m_mpTunnel)   { delete m_mpTunnel;   m_mpTunnel = nullptr; }
    if (m_mpTunnelInstaller) {
        m_mpTunnelInstaller->shutdown();
        delete m_mpTunnelInstaller;
        m_mpTunnelInstaller = nullptr;
    }
    if (m_mpReachProbe) { m_mpReachProbe->close(); delete m_mpReachProbe;
                          m_mpReachProbe = nullptr; }
}

void Game::mpDrainModMessages() {
    NetModMsg m;
    if (m_netHost)
        while (m_netHost->nextModMessage(m)) {
            if (m_mpModInbox.size() >= 256) m_mpModInbox.pop_front();
            m_mpModInbox.push_back(m);
        }
    if (m_netSession)
        while (m_netSession->nextModMessage(m)) {
            if (m_mpModInbox.size() >= 256) m_mpModInbox.pop_front();
            m_mpModInbox.push_back(m);
        }
}

void Game::mpDrainEvents() {
    // ── AN OPEN THAT FAILED AFTER open() RETURNED ──
    //
    // Opening a session is asynchronous: open() starts a worker that posts to
    // the account service and only then goes Live. The check at the call site
    // reads its SYNCHRONOUS return, which catches "you are not signed in" and
    // nothing else -- so a refusal that arrives a second later was never shown
    // anywhere, and the lobby sat on "Opening the game..." for ever.
    //
    // What was hiding behind it: "That server credential is not valid." The
    // message was in m_netHost->error() the whole time.
    if (m_netHost && !m_mpOpenFailed &&
        m_netHost->phase() == NetHost::Phase::Closed) {
        m_mpOpenFailed = true;
        const std::string why = m_netHost->error();
        mpNote(why.empty() ? "The game could not be opened." : why, true);

        // A CREDENTIAL THAT IS NO LONGER GOOD IS NOT A PERMANENT CONDITION.
        //
        // It is registered once and cached in config.json, and the register
        // step only runs when that field is EMPTY -- so once the stored one
        // stopped being valid, every future attempt reused it and failed the
        // same way, with no route back short of hand-editing the file.
        // Clearing it here means the next attempt registers again.
        if (why.find("credential") != std::string::npos) {
            m_config.serverCredential.clear();
            m_config.save(m_configPath);
            mpNote("This server's registration had expired; it will register "
                   "again next time you host.");
        }
    }

    if (m_mpTunnel) {
        const Tunnel::State before = m_mpTunnel->state();
        m_mpTunnel->update();
        const Tunnel::State now = m_mpTunnel->state();
        if (before != now && now == Tunnel::State::Up) {
            mpNote(T("Tunnel open. Players can use the address shown above."));
        } else if (before != now && now == Tunnel::State::Failed) {
            mpNote(m_mpTunnel->error().empty()
                       ? "The tunnel stopped; players may not be able to reach you."
                       : m_mpTunnel->error(), true);
        }
    }
    if (m_netHost) {
        m_netHost->update();
        // Who the host's model answers for depends on who is seated, and the
        // players are told whether it answers at all. Both cheap when nothing
        // has moved.
        refreshLlmAvailability();
        mpRefreshSessionInfo();
        mpSaveMailIfChanged();   // the post on disk; see Game.h
        NetHostEvent e;
        while (m_netHost->nextEvent(e)) {
            switch (e.kind) {
                case NetHostEvent::Kind::Mail:
                    mpHostTakeMail(e.peerId, e.mail);
                    break;
                case NetHostEvent::Kind::WorldWanted:
                    // A player who cannot follow the turns any more. Sending
                    // the world back is the only repair; the alternative is a
                    // player quietly playing a different game.
                    if (m_netHost->lobby().state() == NetSessionState::Game && e.peerId) {
                        if (m_fogOfWar) {
                            if (fogSendSnapshot(e.peerId, mpCountryOfPeer(e.peerId)))
                                mpSendMailHistory(e.peerId);
                        } else if (!m_netHost->sendSnapshot(e.peerId, (uint32_t)m_turnNumber,
                                                     mpSnapshotForJoiner()))
                            mpNote(T("A player asked for the world and it is too large to send."),
                                   true);
                        else {
                            mpSendTurnStateTo(e.peerId);
                            mpSendMailHistory(e.peerId);
                        }
                    }
                    break;

                case NetHostEvent::Kind::PeerJoined:
                    // ── SOMEBODY ARRIVING INTO A GAME THAT IS RUNNING ──
                    //
                    // A reconnect after a dropped connection, or a late joiner
                    // taking a seat that was kept for them. Either way they
                    // have nothing: the world only ever went out from the
                    // Start button, so they sat on an empty map and the next
                    // delta was applied to a world that was not there.
                    if (m_netHost->lobby().state() == NetSessionState::Game && e.peerId &&
                        e.peerId != m_netHost->lobby().hostPeerId()) {
                        if (m_fogOfWar ? fogSendSnapshot(e.peerId, mpCountryOfPeer(e.peerId))
                                       : m_netHost->sendSnapshot(e.peerId, (uint32_t)m_turnNumber,
                                                                 mpSnapshotForJoiner())) {
                            mpSendTurnStateTo(e.peerId);
                            mpSendMailHistory(e.peerId);
                        }
                    }
                    mpNote(TextFormat(T("%s joined"), e.text.c_str()));
                    break;

                case NetHostEvent::Kind::RelayLost:
                    mpNote("Lost the relay (" + e.text + "). Reconnecting; players "
                           "keep their seats.", true);
                    break;
                case NetHostEvent::Kind::RelayRestored:
                    mpNote(T("Relay connection restored."));
                    break;
                case NetHostEvent::Kind::AwayPolicyChanged:
                    if (m_mpLoad == MpLoad::None) mpSaveSeats();
                    break;
                case NetHostEvent::Kind::CodeChanged:
                    m_mpReopenCode = e.text;
                    mpNote("The invite code is now " + e.text + ". Share the new one.", true);
                    mpSaveSeats();
                    break;
                case NetHostEvent::Kind::Opened:
                    // Remembered beside the save, so the next start asks for
                    // this same code back.
                    m_mpReopenCode = e.text;
                    // Not while a world is still loading: m_currentSavePath is
                    // the PREVIOUS world's until it lands, and a book written
                    // beside the wrong save is worse than one written late.
                    if (m_mpLoad == MpLoad::None) mpSaveSeats();
                    if (!m_netHost->listenNote().empty()) mpNote(m_netHost->listenNote(), true);
                    mpNote("Game open. Share the code: " + e.text);
                    // The session code only exists once the service has issued
                    // it, so this is the first moment the host can address its
                    // own store.
                    if (mpTurnSeconds() == 0) {
                        m_mpSessionCode = m_netHost->code();
                        mpConfigureStore();
                    }
                    break;
                case NetHostEvent::Kind::PeerLeft:
                    mpNote(T("A player disconnected"));
                    break;
                case NetHostEvent::Kind::OrdersReceived:
                    if (e.text == "malformed") {
                        // Discarded whole, and recorded as unreadable -- a
                        // different state from "nothing arrived", and it earns
                        // a different explanation when the turn resolves.
                        mpNote("A player's orders could not be read; the AI will "
                               "play that turn for them.", true);
                    }
                    // On disk the moment they arrive: a server switched off an
                    // hour before the deadline must not forget who was on time.
                    mpSavePendingOrders();
                    break;
                case NetHostEvent::Kind::PlayerReport: {
                    // Held for the host to read, not acted on automatically.
                    // A host kicking somebody because a stranger asked is a
                    // host who can be made to kick anybody.
                    HostReport hr;
                    hr.fromPeer = e.report.fromPeerId;
                    hr.aboutPeer = e.report.aboutPeer;
                    hr.reason = e.report.reason;
                    hr.note = e.report.note;
                    hr.message = e.report.message;
                    hr.atTurn = m_turnNumber;
                    if (m_hostReports.size() >= 200) m_hostReports.erase(m_hostReports.begin());
                    m_hostReports.push_back(std::move(hr));
                    m_hostReportUnread = true;
                    Audio::get().playSfx("notify");
                    break;
                }
                case NetHostEvent::Kind::Chat:
                    // A PLAYER's line, as the host sees it. (The host's own
                    // lines are shown when it sends them; see updateMpChat.)
                    pushChatLine(chatNameOf(e.chat.fromPeerId), e.chat.text);
                    // A dedicated server has no chat panel; its operator reads
                    // the log.
                    if (m_headless)
                        printf("[chat] %s: %s\n", chatNameOf(e.chat.fromPeerId).c_str(),
                               e.chat.text.c_str());
                    if (m_headless) fflush(stdout);
                    break;
                case NetHostEvent::Kind::JoinRefused:
                    // Into the lobby chat, which only the host is reading at
                    // this point, and NOT broadcast: who tried and failed to
                    // get in is the host's business and nobody else's.
                    pushChatLine("", TextFormat(T("%s tried to join and was turned away."), e.text.c_str()));
                    break;
                case NetHostEvent::Kind::Failed:
                    mpNote(e.text, true);
                    break;
                case NetHostEvent::Kind::Closed:
                    mpNote(T("The game closed."), true);
                    break;
                default:
                    break;
            }
        }
    }

    if (m_netSession) {
        m_netSession->update();
        // After the roster has been read, because that is where the host's
        // acknowledgement of our orders arrives.
        mpCheckOrdersAcked();
        NetSessionEvent e;
        while (m_netSession->nextEvent(e)) {
            switch (e.kind) {
                case NetSessionEvent::Kind::Welcomed: {
                    const NetWelcome& w = m_netSession->welcome();
                    m_mpWelcomedOnce = true;
                    // Every welcome, rejoins included: the host keeps it only
                    // as long as the connection, so it is simply told again.
                    // Only when ON: this is a per-install setting, so a second
                    // device that never ticked it must not switch it off for
                    // everyone. Unticking is sent at the moment it happens.
                    if (m_config.mpAwayIdle) m_netSession->sendAwayPolicy(true);
                    if (m_mpRejoin.active) {
                        // Back. The host sends the world again, and the game
                        // reloads it and drops us into our own country.
                        m_mpRejoin = MpRejoin{};
                        mpNote(T("Reconnected."));
                        break;
                    }
                    mpNote("Joined " + w.sessionName);
                    // Remember where this was, so the next evening is one click.
                    if (m_serverBook) {
                        ServerEntry entry;
                        entry.name = !m_mpJoinEntryName.empty() ? m_mpJoinEntryName
                                   : w.sessionName.empty() ? m_mpAddressField : w.sessionName;
                        entry.issuer = AccountClient::get().issuer();
                        entry.code = m_mpCodeField;
                        entry.lastJoined = (long long)time(nullptr);
                        entry.lastHostName = w.host.name;
                        // WHERE it was, not only what it was called. Without
                        // this a rejoin goes to the relay, and a host reached
                        // over a tunnel is not there: the lobby answers "the
                        // host left" and then deletes the session, so nobody
                        // can get back in at all. Empty for a relayed game,
                        // which is exactly right -- that is where it was.
                        entry.address = m_mpAddressField;
                        m_serverBook->addOrUpdate(entry);
                        // Set outright, empty included: a server that moved
                        // from a tunnel to the relay must stop being dialled
                        // at the tunnel. And the IP warning this player just
                        // accepted for this address is not asked again.
                        const int idx = m_serverBook->find(entry.issuer, entry.name);
                        if (idx >= 0) {
                            m_serverBook->setAddress((size_t)idx, m_mpAddressField);
                            m_serverBook->setIpConsent((size_t)idx, m_mpIpWarningAccepted);
                        }
                        m_serverBook->save();
                    }
                    m_mpJoinEntryName.clear();
                    break;
                }
                case NetSessionEvent::Kind::Rejected: {
                    const NetReject why = m_netSession->rejectReason();
                    // A connection that was working and then stopped -- the
                    // server restarting, a laptop changing networks, a relay
                    // redeploying -- is retried by itself. A refusal on
                    // purpose (a kick, a ban, a full game) is not.
                    const bool retry = m_mpWelcomedOnce &&
                        (why == NetReject::Unknown || why == NetReject::ServerShuttingDown);
                    if (retry && !m_mpRejoin.active) {
                        m_mpRejoin.active = true;
                        m_mpRejoin.attempt = 0;
                        m_mpRejoin.since = GetTime();
                        m_mpRejoin.nextAt = GetTime() + 2.0;
                        m_mpRejoin.why = m_netSession->error();
                    } else if (m_mpRejoin.active && !retry &&
                               why != NetReject::Unknown && why != NetReject::ServerShuttingDown) {
                        // Refused on the way back in: say why, and stop.
                        m_mpRejoin = MpRejoin{};
                        mpNote(netRejectAdvice(why, m_netSession->error()), true);
                    } else if (!m_mpRejoin.active) {
                        mpNote(netRejectAdvice(why, m_netSession->error()), true);
                    }
                    break;
                }
                case NetSessionEvent::Kind::Snapshot:
                    mpApplySnapshot(e.payload);
                    break;
                case NetSessionEvent::Kind::Delta:
                    mpApplyDelta(e.turnNumber, e.payload);
                    break;
                case NetSessionEvent::Kind::TurnOrders:
                    // Display only. A payload that does not parse leaves the
                    // last turn's overlay alone rather than half-drawing this
                    // one, and is worth no message to the player: they did not
                    // ask for it and nothing about their game changed.
                    mpApplyTurnOrders(e.payload, (int)e.turnNumber);
                    break;
                case NetSessionEvent::Kind::TurnState:
                    mpApplyTurnState(e.turnNumber, e.payload);
                    break;
                case NetSessionEvent::Kind::LobbyMapKnown: {
                    const std::vector<uint8_t> bytes = m_netSession->lobbyMap();
                    LobbyMap map;
                    if (LobbyMap::decode(bytes.data(), bytes.size(), map)) {
                        m_mpLobbyMap = std::move(map);
                        m_mpLobbyMapDirty = true;
                    }
                    break;
                }
                case NetSessionEvent::Kind::SessionInfoKnown: {
                    const NetSessionInfo info = m_netSession->sessionInfo();
                    m_mpVoiceLink = info.voiceLink;
                    m_mpHostLlm = info.llmAnswers;
                    m_mpHostMailPolicy = info.mailPolicy;
                    break;
                }
                case NetSessionEvent::Kind::Mail:
                    mpClientTakeMail(e.mail);
                    break;
                case NetSessionEvent::Kind::TurnBegan:
                    m_mpWaitingForTurn = false;
                    // Anchored the moment it arrives, so a client shows the
                    // same countdown the host does instead of "no timer".
                    m_mpTurnEndsAtMs = e.deadlineMs > 0
                        ? (long long)(GetTime() * 1000.0) + (long long)e.deadlineMs
                        : 0;
                    mpNote(TextFormat(T("Turn %d has begun."), (int)e.turnNumber));
                    break;
                case NetSessionEvent::Kind::TurnStoreKnown: {
                    // Long-form: the host said where turns live and handed over
                    // the key. Everything needed to play on while it is offline
                    // arrives in this one message.
                    const NetTurnStoreInfo info = m_netSession->turnStore();
                    TurnStoreKind kind = TurnStoreKind::DurableObject;
                    if (!turnStoreKindFromWire(info.store, kind)) {
                        // A host newer than this build. Said plainly, because
                        // the alternative is a game that silently never
                        // receives another turn.
                        mpNote("This game stores its turns somewhere this version "
                               "does not know about. Update the game to play it.",
                               true);
                        break;
                    }
                    m_mpStoreKind   = kind;
                    m_mpSessionCode = info.sessionCode;
                    if (!info.sealKey.empty() &&
                        !TurnSealKey::fromText(info.sealKey, m_mpSealKey)) {
                        mpNote("The host sent a key this game could not read. "
                               "Orders cannot be submitted while away.", true);
                        break;
                    }
                    // This machine's own pseudonym, which addresses its orders
                    // AND is sealed into them -- orders bound to the wrong psid
                    // open as nothing.
                    for (const NetPeer& p : m_netSession->roster()) {
                        if (p.peerId == m_netSession->welcome().peerId) {
                            m_mpMyPsid = p.psid;
                            break;
                        }
                    }
                    mpConfigureStore();
                    mpSaveJoinedSession();
                    break;
                }
                case NetSessionEvent::Kind::Chat:
                    // peer 0 is the server speaking -- a refusal meant for this
                    // player, or the host's own line.
                    pushChatLine(chatNameOf(e.chat.fromPeerId), e.chat.text,
                                 e.chat.fromPeerId == 0);
                    break;
                case NetSessionEvent::Kind::Notice:
                    // "The AI played X because ..." -- said out loud, always.
                    if (!e.notice.text.empty()) mpNote(e.notice.text);
                    break;
                case NetSessionEvent::Kind::Disconnected:
                    if (m_mpWelcomedOnce && !m_mpRejoin.active) {
                        m_mpRejoin.active = true;
                        m_mpRejoin.attempt = 0;
                        m_mpRejoin.since = GetTime();
                        m_mpRejoin.nextAt = GetTime() + 2.0;
                        m_mpRejoin.why = m_netSession->error();
                    } else if (!m_mpRejoin.active) {
                        mpNote(m_netSession->error().empty() ? "Disconnected."
                                                             : m_netSession->error(), true);
                    }
                    break;
                default:
                    break;
            }
        }
    }

    // A dropped connection, being dialled again.
    mpUpdateRejoin();

    // The turn store, which answers on its own thread and on its own schedule.
    // Pumped here so a turn or a set of orders that arrived through it is
    // handled by the same frame, and the same code, as one that came down the
    // connection.
    mpStoreUpdate();

    // Last, so a message that arrived in the updates above is readable by a mod
    // this frame rather than the next one.
    mpDrainModMessages();
}

// ------------------------------------------------------------------- update --

void Game::updateMultiplayerMenu() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "multiplayer", "multiplayer_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    const float dt = GetFrameTime();
    if (m_mpNoteTimer > 0.0f) m_mpNoteTimer -= dt;
    // The player's own preference, read once from the config it was saved
    // to. Done here rather than at load because the config is read before
    // the field exists on some paths.
    static bool chatPrefRead = false;
    if (!chatPrefRead) { chatPrefRead = true; m_chatShown = m_config.lobbyChatShown; }
    updateMpChat();   // the lobby chat field, when it has focus

    // Collect a finished server registration, and carry on where the click
    // left off.
    const MpRegister reg = m_mpRegisterState.load();
    if (reg == MpRegister::Done || reg == MpRegister::Failed) {
        if (m_mpRegisterThread.joinable()) m_mpRegisterThread.join();
        m_mpRegisterState.store(MpRegister::Idle);

        std::string credential, error;
        {
            std::lock_guard<std::mutex> lock(m_mpRegisterMutex);
            credential.swap(m_mpRegisterResult);
            error.swap(m_mpRegisterError);
        }
        if (!credential.empty()) {
            m_config.serverCredential = credential;
            m_config.save(m_dataDir + "/config.json");
            if (m_mpHostAfterRegister) mpOpenHost();
        } else {
            mpNote(error.empty() ? "Could not register this server." : error, true);
        }
        m_mpHostAfterRegister = false;
    }

    mpDrainEvents();
    mpUpdateReachTest();
    pumpLfg();

    // Typing goes to whichever box has focus. Fields are indexed so one
    // handler serves every page. Not while the lobby chat has it.
    if (m_chatFocus) m_mpFocus = -1;
    if (m_mpFocus >= 0) {
        std::string* target = nullptr;
        size_t limit = 128;
        switch (m_mpFocus) {
            case 0: target = &m_mpAddressField; limit = 128; break;
            case 1: target = &m_mpCodeField;    limit = 24;  break;
            case 2: target = &m_mpNameField;    limit = 48;  break;
            case 3: target = &m_mpPortField;    limit = 5;   break;
            case 4: target = &m_mpTurnField;    limit = 7;   break;
            case 5: target = &m_mpMapSearch;    limit = 32;  break;
            // The looking-for-a-game board's boxes. Indexed into the same
            // handler as everything else so one place knows about typing.
            case 6: target = &m_lfgDraft.map;   limit = odlfg::Limits::kMapChars;  break;
            case 7: target = &m_lfgReportNote;  limit = 240; break;
            case 8: target = &m_lfgDraft.note;  limit = odlfg::Limits::kNoteChars; break;
            // Where a listening host can be reached. Typed, because a host who
            // forwarded a port has an address the game cannot work out for
            // itself -- only a tunnel's address is known here.
            case 9: target = &m_lfgDraft.address;
                    limit = odlfg::Limits::kAddressChars; break;
            // The country picker's search box.
            case 10: target = &m_mpCountrySearch; limit = 40; break;
            // The host's voice chat link.
            case 11: target = &m_mpVoiceLink; limit = 200; break;
            default: break;
        }
        if (target) {
            int c = GetCharPressed();
            while (c > 0) {
                // Every character the field takes. Jittered, because a
                // typed word is a run of distinct taps, not one tap looped.
                Audio::get().playSfx("key_type", 0.12f);
                const bool digitsOnly = (m_mpFocus == 3 || m_mpFocus == 4);
                const bool ok = c >= 32 && c < 127 &&
                                (!digitsOnly || (c >= '0' && c <= '9'));
                if (ok && target->size() < limit) *target += (char)c;
                c = GetCharPressed();
            }
            odTextEditKeys(*target, (size_t)limit);
            // Tab moves within the page's own boxes. Cycling through all of
            // them would land the caret in a field that is not on screen,
            // which reads as the key doing nothing.
            if (IsKeyPressed(KEY_TAB)) {
                if (m_mpPage == MpPage::Post) {
                    m_mpFocus = m_mpFocus == 6 ? 8 : (m_mpFocus == 8 ? 9 : 6);
                } else if (m_mpPage == MpPage::Board) {
                    m_mpFocus = 7;
                } else if (m_mpFocus == 10 || m_mpFocus == 11) {
                    // One box each: nowhere to tab to.
                } else {
                    m_mpFocus = (m_mpFocus + 1) % 6;
                }
            }
        }
    }

#ifdef OD_ENABLE_ODMCL
    // The cross-play panel closes itself on Esc; the page under it stays put.
    if (crossplay::isOpen()) { m_mpFocus = -1; return; }
#endif
    if (IsKeyPressed(KEY_ESCAPE) && m_mpPickingCountry && m_mpPage == MpPage::Lobby) {
        // Esc closes the picker, not the lobby: leaving a game because you
        // changed your mind about Belgium is not what the key meant.
        m_mpPickingCountry = false;
        m_mpAssignTarget = 0;
        if (m_mpFocus == 10) m_mpFocus = -1;
    } else if (IsKeyPressed(KEY_ESCAPE)) {
        if (m_mpPage == MpPage::Hub) {
            m_currentScreen = SCREEN_MENU;
        } else if (m_mpPage == MpPage::Lobby) {
            mpLeave();
        } else {
            m_mpPage = MpPage::Hub;
            m_mpFocus = -1;
        }
    }
}

// --------------------------------------------------------------------- draw --

void Game::drawMultiplayerMenu() {
    // The theme's "multiplayer" screen if it has one (Classic: the game's own drawing,
    // below, over the whole window); else exactly that, directly.
    if (drawThemedScreen("multiplayer")) return;
    drawMenuBackground(true);
    drawMultiplayerMenuBody();
}

void Game::drawMultiplayerMenuBody() {

    const Vector2 mouse = getMouse();
#ifdef OD_ENABLE_ODMCL
    // The cross-play panel is modal: the page under it hears no clicks.
    const bool click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON) && !crossplay::isOpen();
#else
    const bool click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);
#endif

    const char* title = m_mpPage == MpPage::Hub       ? "Multiplayer"
                      : m_mpPage == MpPage::Join      ? "Join a game"
                      : m_mpPage == MpPage::HostSetup ? "Host a game"
                      : m_mpPage == MpPage::Board     ? "Looking for a game"
                      : m_mpPage == MpPage::Post      ? "Post your game"
                                                      : "Lobby";
    DrawText(title, m_screenW / 2 - MeasureText(title, 40) / 2, 60, 40, RAYWHITE);

    switch (m_mpPage) {
        case MpPage::Hub:       drawMpHub(mouse, click); break;
        case MpPage::Join:      drawMpJoin(mouse, click); break;
        case MpPage::HostSetup: drawMpHostSetup(mouse, click); break;
        case MpPage::Board:     drawMpBoard(mouse, click); break;
        case MpPage::Post:      drawMpPost(mouse, click); break;
        case MpPage::Lobby: {
            // The country picker is MODAL. Everything under it is drawn but
            // hears no clicks -- a press meant for a country in the list used
            // to fall through to whatever lobby widget sat beneath it.
            const bool under = click && !m_mpPickingCountry;
            // Open BEFORE this frame's lobby was drawn. The click that opens
            // the picker must not also be the picker's first click: the
            // "Choose a country" button lies over the picker's own map, so
    // Auto-start for OD_MP_HOST: once the world is loaded and we are in the
    // lobby, start the game after a short delay so peers can connect.
    // OD_MP_WAIT=1: wait until at least one non-host peer has claimed a
    // country before starting the countdown (for bridge/cross-play).
    if (m_mpPage == MpPage::Lobby && m_netHost &&
        m_netHost->phase() == NetHost::Phase::Live && std::getenv("OD_MP_HOST")) {
        static int autoStartFrames = -1;
        // OD_MP_COUNTRY=<country id>: seat the host's own player before the
        // game starts, so a local test game has a human on each side.
        static bool hostSeated = false;
        if (!hostSeated) {
            hostSeated = true;
            const char* want = std::getenv("OD_MP_COUNTRY");
            if (want && want[0]) {
                mpPickCountry((uint16_t)std::atoi(want));
                std::printf("[OD] Host seated as country %s\n", want);
            }
        }
        const bool waitForPeer = std::getenv("OD_MP_WAIT") != nullptr;
        if (waitForPeer && autoStartFrames < 0) {
            bool anyPicked = false;
            const uint16_t hostPeer = m_netHost->lobby().hostPeerId();
            for (const auto& m : m_netHost->lobby().members()) {
                if (m.peerId != hostPeer && m.countryId != 0 && !m.spectator)
                    anyPicked = true;
            }
            if (!anyPicked) {
                static int waitLog = 0;
                if (waitLog++ % 300 == 0)
                    std::printf("[OD] Waiting for a peer to pick a country...\n");
            } else {
                autoStartFrames = 180;  // ~3 seconds after pick
                std::printf("[OD] Peer picked a country, auto-start in ~3 s\n");
            }
        } else if (!waitForPeer && autoStartFrames < 0) {
            autoStartFrames = 300;   // ~5 seconds at 60 fps
            std::printf("[OD] Auto-start in ~5 seconds...\n");
        }
        if (autoStartFrames > 0) --autoStartFrames;
        if (autoStartFrames == 0) {
            autoStartFrames = -2;    // only once
            std::printf("[OD] Auto-starting game\n");
            std::string why;
            if (!mpHostStartGame(true, why))
                std::fprintf(stderr, "[OD] Auto-start failed: %s\n", why.c_str());
        }
    }

            // that same press landed inside it and the picker shut at once.
            const bool pickerWasOpen = m_mpPickingCountry;
            drawMpLobby(mouse, under);
            // Down the right-hand side, out of the way of the roster.
            if (m_netHost || m_netSession) {
                const int cw = 300;
                drawMpChat(m_screenW - cw - 24, 150, cw, m_screenH - 240, mouse, under);
            }
            if (m_mpPickingCountry && m_mpPage == MpPage::Lobby &&
                (m_netHost || m_netSession))
                drawMpCountryPicker(mouse, click && pickerWasOpen);
            break;
        }
    }

    if (m_mpNoteTimer > 0.0f && !m_mpNote.empty()) {
        const Color c = m_mpNoteError ? Color{230, 150, 130, 255}
                                      : Color{150, 210, 170, 255};
        const int w = MeasureText(m_mpNote.c_str(), 18);
        DrawText(m_mpNote.c_str(), m_screenW / 2 - w / 2, m_screenH - 96, 18, c);
    }

    drawMpRejoinBanner();

#ifdef OD_ENABLE_ODMCL
    // Cross-play with Greater Diplomacy 5 (Mygrant): a modal panel over the page.
    crossplay::draw(m_screenW, m_screenH, mouse,
                    IsMouseButtonPressed(MOUSE_LEFT_BUTTON));
    if (m_mpPage == MpPage::Lobby && !crossplay::isOpen()) {
        const std::string xp = crossplay::statusLine();
        if (!xp.empty())
            DrawText(TextFormat(T("Greater Diplomacy 5: %s"), xp.c_str()), 24, m_screenH - 70, 15,
                     Color{150, 200, 175, 255});
    }
#endif

    const char* hint = m_mpPage == MpPage::Hub ? "Esc  back to menu" : "Esc  back";
    DrawText(hint, m_screenW / 2 - MeasureText(hint, 15) / 2, m_screenH - 42, 15,
             Color{130, 135, 150, 255});
}

// ---------------------------------------------------------------------- hub --

void Game::drawMpHub(Vector2 mouse, bool click) {
    const int centerX = m_screenW / 2;
    const int listW = 560;
    int y = 140;

    DrawText(T("Your servers"), centerX - listW / 2, y, 20, Color{170, 180, 200, 255});
    y += 32;

    // A static empty list rather than `new` per frame: that leaked one
    // vector every frame the hub was open without a book.
    static const std::vector<ServerEntry> kNone;
    const auto& entries = m_serverBook ? m_serverBook->entries() : kNone;
    if (entries.empty()) {
        DrawText(T("No servers yet. Join one by code, or host your own."),
                 centerX - listW / 2, y, 17, Color{130, 135, 150, 255});
        y += 40;
    } else {
        for (size_t i = 0; i < entries.size() && i < 6; i++) {
            const ServerEntry& e = entries[i];
            const MpButton row = buttonAt((float)(centerX - listW / 2), (float)y,
                                          (float)listW, 46.0f, mouse);
            const bool selected = (int)i == m_mpSelected;
            DrawRectangleRounded(row.rect, 0.12f, 8,
                selected ? Color{40, 52, 68, 230}
                         : row.hovered ? Color{32, 36, 46, 220} : Color{24, 26, 34, 200});
            DrawRectangleRoundedLines(row.rect, 0.12f, 8,
                selected ? Color{120, 160, 200, 220} : Color{70, 75, 90, 180});
            DrawText(e.name.c_str(), (int)row.rect.x + 14, (int)row.rect.y + 6, 19, RAYWHITE);

            std::string sub = e.code.empty() ? "no code yet" : "code " + e.code;
            if (!e.lastHostName.empty()) sub += "  ·  hosted by " + e.lastHostName;
            DrawText(sub.c_str(), (int)row.rect.x + 14, (int)row.rect.y + 27, 14,
                     Color{140, 145, 160, 255});

            // Two small actions at the right end: edit (the join form, filled
            // in -- for a new code) and forget. Tested BEFORE the row, which
            // covers them, so pressing one does not also join.
            const MpButton forget = buttonAt(row.rect.x + row.rect.width - 40, row.rect.y + 9,
                                             30.0f, 28.0f, mouse);
            const MpButton edit = buttonAt(row.rect.x + row.rect.width - 76, row.rect.y + 9,
                                           30.0f, 28.0f, mouse);
            drawButton(edit, "...", 14, Color{36, 40, 52, 220}, Color{100, 110, 130, 200});
            drawButton(forget, "x", 15, Color{48, 32, 32, 220}, Color{150, 100, 100, 200});
            const std::string hint = e.oneClick() ? T("click to join")
                                   : e.code.empty() ? T("needs a code") : T("confirm first");
            DrawText(hint.c_str(), (int)(edit.rect.x) - MeasureText(hint.c_str(), 13) - 10,
                     (int)row.rect.y + 16, 13, e.oneClick() ? Color{140, 200, 160, 255}
                                                            : Color{190, 170, 130, 255});
            if (click && forget.hovered) {
                m_serverBook->remove(i);
                m_serverBook->save();
                return;   // the vector moved under us, and see the join below
            }
            if (click && edit.hovered) {
                m_mpSelected = (int)i;
                m_mpCodeField = e.code;
                m_mpAddressField = e.address;
                m_mpJoinEntryName = e.name;
                m_mpPage = MpPage::Join;
                m_mpIpWarningAccepted = e.ipConsent;
                m_mpFocus = 1;
            } else if (click && row.hovered) {
                // ONE CLICK. This row used to open the join form with the
                // fields filled in, so getting back into a game you play every
                // day was a click, a checkbox and another click -- and the
                // checkbox reset each time. Now it joins, and only asks when
                // there is something it genuinely does not know.
                m_mpSelected = (int)i;
                mpJoinSaved(i);
                // Return, not break: a break skipped `y += 52` below, so the
                // board was laid out ON this row for the rest of the frame,
                // the same click landed on it, and joining opened the board.
                return;
            }
            y += 52;
        }
    }

    y += 20;

    // ── THE WAY TO MEET SOMEBODY ──
    //
    // Above Join and Host, because both of those assume you already know who
    // you are playing with. This is the one that answers "I have nobody to
    // play with", which was the thing this screen could not answer at all.
    {
        const int boardH = 58;
        const MpButton board = buttonAt((float)(centerX - listW / 2), (float)y,
                                        (float)listW, (float)boardH, mouse);
        DrawRectangleRounded(board.rect, 0.12f, 8,
                             board.hovered ? Color{44, 56, 74, 235} : Color{34, 44, 60, 220});
        DrawRectangleRoundedLines(board.rect, 0.12f, 8, Color{120, 160, 200, 210});
        DrawText(T("Looking for a game"), (int)board.rect.x + 16, (int)board.rect.y + 10, 20,
                 RAYWHITE);

        // The count is the whole invitation: "3 games open" is a reason to
        // press, "browse the board" is a chore. Nothing is claimed when the
        // board has not answered yet.
        const size_t open = m_lfgListings.size();
        const std::string sub =
            open == 0 ? std::string("See who is playing, or post your own game")
                      : (std::to_string(open) + (open == 1 ? " game open right now"
                                                           : " games open right now"));
        DrawText(sub.c_str(), (int)board.rect.x + 16, (int)board.rect.y + 34, 14,
                 open == 0 ? Color{140, 148, 165, 255} : Color{150, 200, 165, 255});
        if (board.hovered && IsMouseButtonPressed(MOUSE_LEFT_BUTTON))
            Audio::get().playSfx("click_heavy");
        if (click && board.hovered) lfgOpenBoard();
        y += boardH + 22;
    }

    // Both builds offer both now. The browser used to be told it could not
    // host, because NetHost::open() began by binding a listening socket and a
    // tab cannot accept a connection. It hosts through the relay instead --
    // everyone, host included, dials out to the account service -- so the
    // only thing a browser host lacks is the option to listen, which nobody
    // there could have used anyway. See docs/multiplayer.md.
    //
    // Side by side where there is room for two, stacked on a phone.
    const int btnW = 260, btnH = 52, gap = 16;
    const bool stack = GetScreenWidth() < 2 * btnW + gap + 40;
    const MpButton join = buttonAt(stack ? (float)(centerX - btnW / 2)
                                         : (float)(centerX - btnW - gap / 2),
                                   (float)y, (float)btnW, (float)btnH, mouse);
    drawButton(join, T("Join by code"), 20, Color{40, 52, 68, 230}, Color{120, 150, 190, 210});
    if (click && join.hovered) {
#ifdef __EMSCRIPTEN__
        m_mpCodeField.clear();
        m_mpAddressField.clear();
#endif
        m_mpJoinEntryName.clear();
        m_mpPage = MpPage::Join;
        m_mpIpWarningAccepted = false;
        m_mpFocus = 0;
    }
    if (stack) y += btnH + gap;

    const MpButton host = buttonAt(stack ? (float)(centerX - btnW / 2)
                                         : (float)(centerX + gap / 2),
                                   (float)y, (float)btnW, (float)btnH, mouse);
    drawButton(host, T("Host a game"), 20, Color{44, 62, 50, 230}, Color{130, 190, 140, 210});
    if (click && host.hovered) {
        m_mpPage = MpPage::HostSetup;
        m_mpFocus = 2;
    }
    y += btnH;

    // The way out.
    //
    // Escape has always done this (see updateMultiplayerMenu), and Join and
    // Host Setup have both had a Back button all along. This page -- the one
    // every other one is reached FROM -- had neither, so the only way back to
    // the main menu was a key that a phone does not have and that the itch.io
    // embed swallows. On those two, which is most of the people who open this
    // game, the multiplayer screen was somewhere you could get into and not
    // out of.
    //
    // Drawn after the #endif so both builds get it, and positioned from `y`,
    // which each branch above leaves just below its own content.
    y += 26;
    const int backW = 200, backH = 46;
    const MpButton leave = buttonAt((float)(centerX - backW / 2), (float)y,
                                    (float)backW, (float)backH, mouse);
    drawButton(leave, T("Back to Menu"), 19, Color{34, 36, 44, 220},
               Color{90, 95, 110, 190});
    if (click && leave.hovered) m_currentScreen = SCREEN_MENU;
}

// --------------------------------------------------------------------- join --

void Game::drawMpJoin(Vector2 mouse, bool click) {
    const int centerX = m_screenW / 2;
    const int fieldW = 460, fieldH = 46;
    int y = 120;

    DrawText(T("Server address"), centerX - fieldW / 2, y, 16, Color{160, 170, 190, 255});
    y += 22;
    const Rectangle addr{(float)(centerX - fieldW / 2), (float)y, (float)fieldW, (float)fieldH};
    drawField(addr.x, addr.y, addr.width, addr.height, m_mpAddressField,
              "example.trycloudflare.com  or  1.2.3.4:27015", m_mpFocus == 0);
    if (click && CheckCollisionPointRec(mouse, addr)) m_mpFocus = 0;
    y += fieldH + 16;

    DrawText(T("Invite code"), centerX - fieldW / 2, y, 16, Color{160, 170, 190, 255});
    y += 22;
    const Rectangle code{(float)(centerX - fieldW / 2), (float)y, (float)fieldW, (float)fieldH};
    drawField(code.x, code.y, code.width, code.height, m_mpCodeField,
              "ABCD-EFGH", m_mpFocus == 1);
    if (click && CheckCollisionPointRec(mouse, code)) m_mpFocus = 1;
    y += fieldH + 26;

    // ── THE WARNING IS ABOUT A DIRECT CONNECTION, SO IT IS SHOWN FOR ONE ──
    //
    // Leaving an address blank goes through the account service's relay, and
    // then the host does not see the player's address at all -- the relay is
    // the middleman the text below says does not exist. Showing it anyway, and
    // demanding the tickbox, would be asking somebody to accept a disclosure
    // that is not happening.
    const bool onionAddr = m_mpAddressField.find(".onion") != std::string::npos;
    // Through Tor -- by choice, or because an onion can only be reached that
    // way -- the host sees a Tor relay, and the disclosure below is not made.
    const bool viaTor = !m_mpAddressField.empty() && (m_config.torRouteAll || onionAddr);
    const bool direct = !m_mpAddressField.empty() && !viaTor;

#ifndef __EMSCRIPTEN__
    // ── HIDING THE PLAYER'S OWN ADDRESS ──
    //
    // A browser cannot open a SOCKS connection, so this is desktop only.
    {
        const MpButton torBox = buttonAt((float)(centerX - fieldW / 2), (float)y,
                                         24.0f, 24.0f, mouse);
        DrawRectangleRounded(torBox.rect, 0.2f, 6,
                             m_config.torRouteAll ? Color{110, 80, 140, 240} : Color{30, 32, 40, 230});
        DrawRectangleRoundedLines(torBox.rect, 0.2f, 6, Color{150, 160, 175, 200});
        if (m_config.torRouteAll) DrawText("x", (int)torBox.rect.x + 8, (int)torBox.rect.y + 3, 17, WHITE);
        DrawText(T("Hide my IP: connect through Tor"), (int)torBox.rect.x + 34,
                 (int)torBox.rect.y + 4, 15, Color{200, 195, 215, 255});
        if (click && torBox.hovered) {
            m_config.torRouteAll = !m_config.torRouteAll;
            socks5::setRouteAll(m_config.torRouteAll);
            m_config.save(m_configPath);
        }
        y += 30;
        if (m_config.torRouteAll || onionAddr) {
            y = drawWrapped(onionAddr && !m_config.torRouteAll
                    ? "That is an onion address: it is reached through Tor, so the host "
                      "will not see your IP. The game starts Tor itself if it is not "
                      "already running; the first connection can take a minute."
                    : "Everything the game connects to goes through Tor while this is on, "
                      "sign-in included. The game starts Tor itself if it is not already "
                      "running. It is slower, and some servers and networks refuse Tor.",
                    centerX - fieldW / 2, y, fieldW, 13, Color{190, 180, 210, 255}) + 10;
        }
    }
#endif

    // The one thing about joining that cannot be taken back afterwards. It is
    // stated here, before connecting, rather than left to the privacy policy.
    const std::string warnText =
        "Your game connects straight to that server -- there is no middleman by "
        "design, so we cannot hide it. It roughly indicates where you are and who "
        "your internet provider is. Use a VPN if you would rather the host did "
        "not see it.";
    if (viaTor) {
        DrawText(T("Through Tor: the host sees a Tor relay, not you"),
                 centerX - fieldW / 2, y, 16, Color{180, 165, 215, 255});
        y += 30;
    } else if (!direct) {
        // Said plainly, because "no address" looks like something forgotten.
        DrawText(T("No address: joining through the account service"),
                 centerX - fieldW / 2, y, 16, Color{150, 195, 165, 255});
        DrawText(T("The host will not see your IP address."),
                 centerX - fieldW / 2, y + 22, 15, Color{150, 158, 172, 255});
        y += 52;
    }

    if (direct) {
        // Measured, not guessed: the box is sized to what it will hold.
        const float boxH = 12.0f + 26.0f +
                           (float)measureWrapped(warnText, fieldW, 15) + 10.0f;
        const Rectangle box{(float)(centerX - fieldW / 2 - 10), (float)y - 8,
                            (float)fieldW + 20, boxH};
        DrawRectangleRounded(box, 0.08f, 8, Color{40, 34, 26, 210});
        DrawRectangleRoundedLines(box, 0.08f, 8, Color{170, 140, 90, 200});

        int ty = y + 2;
        DrawText(T("The host will see your IP address"), centerX - fieldW / 2, ty, 18,
                 Color{235, 200, 140, 255});
        ty += 26;
        drawWrapped(warnText, centerX - fieldW / 2, ty, fieldW, 15,
                    Color{200, 190, 175, 255});

        // Below the panel, never on its edge.
        const MpButton ack = buttonAt((float)(centerX - fieldW / 2),
                                      box.y + box.height + 12.0f, 26.0f, 26.0f, mouse);
        DrawRectangleRounded(ack.rect, 0.2f, 6,
                             m_mpIpWarningAccepted ? Color{80, 130, 90, 240} : Color{30, 32, 40, 230});
        DrawRectangleRoundedLines(ack.rect, 0.2f, 6, Color{150, 160, 175, 200});
        if (m_mpIpWarningAccepted) DrawText("x", (int)ack.rect.x + 9, (int)ack.rect.y + 4, 18, WHITE);
        DrawText(T("I understand"), (int)ack.rect.x + 36, (int)ack.rect.y + 5, 16,
                 Color{200, 205, 215, 255});
        if (click && ack.hovered) m_mpIpWarningAccepted = !m_mpIpWarningAccepted;

        y = (int)ack.rect.y + 56;
    } else {
        y += 8;
    }
    const int btnW = 220, btnH = 50, gap = 16;
    const MpButton back = buttonAt((float)(centerX - btnW - gap / 2), (float)y,
                                   (float)btnW, (float)btnH, mouse);
    drawButton(back, T("Back"), 19, Color{34, 36, 44, 220}, Color{90, 95, 110, 190});
    if (click && back.hovered) { m_mpPage = MpPage::Hub; m_mpFocus = -1; }

    // An address is optional now; the tickbox is only asked for when there is
    // one, because it acknowledges a disclosure that only a direct join makes.
    const bool ready = !m_mpCodeField.empty() && (!direct || m_mpIpWarningAccepted);
    // Signed out, the button says so rather than pretending it will join: the
    // click still goes through mpBeginJoin, which sends them to the Account
    // screen. The label is the only honest thing to show before that happens.
    const bool signedIn =
        AccountClient::get().status() == AccountClient::Status::SignedIn;
    const MpButton go = buttonAt((float)(centerX + gap / 2), (float)y,
                                 (float)btnW, (float)btnH, mouse);
    drawButton(go, signedIn ? T("Join") : T("Sign in to join"), 19,
               Color{40, 60, 48, 230}, Color{130, 190, 140, 210}, ready);
    if (click && go.hovered && ready) mpBeginJoin(m_mpAddressField, m_mpCodeField);

#ifdef OD_ENABLE_ODMCL
    // A game of the other kind: Greater Diplomacy 5, through Mygrant.
    {
        const MpButton xp = buttonAt((float)(centerX - btnW - gap / 2), (float)(y + btnH + 18),
                                     (float)(2 * btnW + gap), 44.0f, mouse);
        drawButton(xp, "Join a Greater Diplomacy 5 game", 17, Color{52, 44, 66, 230},
                   Color{170, 140, 200, 210});
        if (click && xp.hovered) mpOpenCrossPlay(false);
    }
#endif
}

// ---------------------------------------------------------------- host setup --

void Game::drawMpHostSetup(Vector2 mouse, bool click) {
    const int centerX = m_screenW / 2;
    const int fieldW = 460, fieldH = 42;
    int y = 108;

    // Three pages, because the whole set does not fit on one screen and a host
    // should not have to scroll past rules they are not changing to reach the
    // button. Basics is what everyone touches; the rest is for fiddling.
    const char* tabs[3] = {"Game", "Rules", "Turns"};
    for (int i = 0; i < 3; i++) {
        const MpButton t = buttonAt((float)(centerX - fieldW / 2 + i * (fieldW / 3)),
                                    (float)y, (float)(fieldW / 3 - 4), 32.0f, mouse);
        drawButton(t, tabs[i], 16,
                   m_mpSetupTab == i ? Color{44, 54, 70, 235} : Color{26, 28, 36, 210},
                   Color{100, 120, 150, 200});
        if (click && t.hovered) { m_mpSetupTab = i; m_mpFocus = -1; }
    }
    y += 44;

    if (m_mpSetupTab == 0) {
        // ---- what is being played, and where -----------------------------
        // New world, or carry on with one. A campaign is the reason turn
        // deltas exist; until now hosting could only ever start from turn 0.
        {
            const MpButton nw = buttonAt((float)(centerX - fieldW / 2), (float)y,
                                         (float)(fieldW / 2 - 4), 30.0f, mouse);
            drawButton(nw, T("New world"), 15,
                       m_mpResume ? Color{28, 32, 40, 220} : Color{40, 60, 46, 235},
                       m_mpResume ? Color{80, 88, 104, 190} : Color{110, 170, 130, 210});
            if (click && nw.hovered) m_mpResume = false;

            const MpButton cont = buttonAt((float)(centerX + 4), (float)y,
                                           (float)(fieldW / 2 - 4), 30.0f, mouse);
            drawButton(cont, T("Continue a game"), 15,
                       m_mpResume ? Color{40, 60, 46, 235} : Color{28, 32, 40, 220},
                       m_mpResume ? Color{110, 170, 130, 210} : Color{80, 88, 104, 190});
            if (click && cont.hovered) { m_mpResume = true; mpRefreshSaves(); }
            y += 38;
        }

        if (m_mpResume) {
            DrawText(T("Saved game"), centerX - fieldW / 2, y, 15,
                     Color{160, 170, 190, 255});
            y += 19;
            if (m_mpSavePaths.empty()) {
                y = drawWrapped("No multiplayer games have been saved yet. Start a "
                                "new world -- it is saved from the first turn, and "
                                "will appear here next time.",
                                centerX - fieldW / 2, y, fieldW, 13,
                                Color{200, 190, 175, 255}) + 6;
            } else {
                m_mpSaveIndex = std::clamp(m_mpSaveIndex, 0,
                                           (int)m_mpSavePaths.size() - 1);
                const int total = (int)m_mpSavePaths.size();
                const int rowH = 32, visible = std::min(total, 5);
                m_mpSaveScroll = std::clamp(m_mpSaveScroll, 0,
                                            std::max(0, total - visible));
                const Rectangle listBox{(float)(centerX - fieldW / 2), (float)y,
                                        (float)fieldW, (float)(rowH * visible + 8)};
                DrawRectangleRounded(listBox, 0.06f, 8, Color{18, 20, 26, 240});
                DrawRectangleRoundedLines(listBox, 0.06f, 8, Color{90, 100, 120, 200});
                if (CheckCollisionPointRec(mouse, listBox)) {
                    const float w = odScrollWheel(listBox);
                    if (w != 0.0f) m_mpSaveScroll -= (int)w;
                    m_mpSaveScroll = std::clamp(m_mpSaveScroll, 0,
                                                std::max(0, total - visible));
                }

                for (int i = 0; i < visible && m_mpSaveScroll + i < total; i++) {
                    const int idx = m_mpSaveScroll + i;
                    const Rectangle row{listBox.x + 4, listBox.y + 4 + i * (float)rowH,
                                        listBox.width - 8, (float)rowH};
                    const bool chosen = idx == m_mpSaveIndex;
                    const bool hovered = CheckCollisionPointRec(mouse, row);
                    if (chosen)
                        DrawRectangleRounded(row, 0.2f, 6, Color{40, 60, 46, 220});
                    else if (hovered)
                        DrawRectangleRounded(row, 0.2f, 6, Color{34, 38, 48, 200});
                    DrawText(m_mpSaveNames[(size_t)idx].c_str(), (int)row.x + 8,
                             (int)row.y + 8, 15,
                             chosen ? Color{170, 220, 185, 255}
                                    : Color{200, 205, 215, 255});

                    // Delete asks twice, and the second press is a different
                    // word in a different colour -- deleting somebody's
                    // campaign on a mis-click is not recoverable.
                    const bool arming = m_mpSaveDeleting == idx;
                    const float dw = arming ? 74.0f : 54.0f;
                    const MpButton del = buttonAt(row.x + row.width - dw - 6,
                                                  row.y + 4, dw, 24.0f, mouse);
                    drawButton(del, arming ? "Really?" : "Delete", 13,
                               arming ? Color{78, 34, 34, 235} : Color{44, 34, 34, 220},
                               arming ? Color{215, 120, 120, 220}
                                      : Color{130, 100, 100, 190});
                    if (click && del.hovered) {
                        if (arming) {
                            std::error_code ec;
                            std::filesystem::remove(m_mpSavePaths[(size_t)idx], ec);
                            // The seating sidecar goes with it; leaving it
                            // behind would hold countries for a world that no
                            // longer exists.
                            std::filesystem::remove(
                                HostBook::pathFor(m_mpSavePaths[(size_t)idx]), ec);
                            m_mpSaveDeleting = -1;
                            mpRefreshSaves();
                            m_mpSaveScroll = 0;
                            // NOT index 0: that was a lie whenever the list is
                            // now empty, and everything below indexes off it.
                            // mpRefreshSaves has already put it somewhere real.
                        } else {
                            m_mpSaveDeleting = idx;
                        }
                        break;
                    }
                    if (click && hovered && !del.hovered) {
                        m_mpSaveIndex = idx;
                        m_mpSaveDeleting = -1;
                    }
                }
                y += (int)listBox.height + 6;
                if (total > visible) {
                    const std::string more =
                        std::to_string(m_mpSaveScroll + 1) + "-" +
                        std::to_string(std::min(total, m_mpSaveScroll + visible)) +
                        " of " + std::to_string(total) + "   (scroll)";
                    DrawText(more.c_str(), centerX - fieldW / 2, y, 12,
                             Color{130, 140, 155, 255});
                    y += 16;
                }

                // What continuing actually restores, said before it happens.
                // Re-checked rather than assumed: a Delete above can empty the
                // list halfway through this very frame, and the index that was
                // valid at the top of the block then points at nothing.
                HostBook book;
                const bool haveSave = m_mpSaveIndex >= 0 &&
                                      m_mpSaveIndex < (int)m_mpSavePaths.size();
                if (haveSave &&
                    HostBook::load(m_mpSavePaths[(size_t)m_mpSaveIndex], book)) {
                    std::string sum = "Turn " + std::to_string(book.turnNumber);
                    if (!book.seats.empty()) {
                        sum += ".  " + std::to_string(book.seats.size()) +
                               " player(s) keep their country when they rejoin: ";
                        for (size_t i = 0; i < book.seats.size() && i < 6; i++)
                            sum += (i ? ", " : "") +
                                   (book.seats[i].name.empty() ? std::string("someone")
                                                               : book.seats[i].name);
                        if (book.seats.size() > 6) sum += ", ...";
                    } else {
                        sum += ".  Nobody's seat was recorded, so everyone picks "
                               "a country again.";
                    }
                    y = drawWrapped(sum, centerX - fieldW / 2, y, fieldW, 13,
                                    Color{150, 190, 170, 255}) + 6;
                } else if (haveSave) {
                    y = drawWrapped("No seating was recorded beside this save, so "
                                    "everyone picks a country again. The world "
                                    "itself is unaffected.",
                                    centerX - fieldW / 2, y, fieldW, 13,
                                    Color{175, 180, 195, 255}) + 6;
                }
            }
        } else {
            // Braced now. It used to read `} else` with no braces, so the else
            // swallowed only the loadMapEntries() call and everything below it
            // ran unconditionally -- the map picker drew underneath the save
            // list, and rewrote m_mpMapId every frame while resuming. A saved
            // campaign carries its own map; there is nothing here to choose.
            if (m_mapEntries.empty()) loadMapEntries();
            DrawText(T("Map"), centerX - fieldW / 2, y, 15, Color{160, 170, 190, 255});
            y += 19;
            if (m_mapEntries.empty()) {
                y = drawWrapped("No maps are installed.", centerX - fieldW / 2, y,
                                fieldW, 13, Color{200, 190, 175, 255}) + 6;
            } else {
                // A search box rather than a cycle button: with the standard maps
                // and a folder of custom ones, "press until it comes round again"
                // stops being a way to find anything.
                const Rectangle sb{(float)(centerX - fieldW / 2), (float)y,
                                   (float)fieldW, 32.0f};
                drawField(sb.x, sb.y, sb.width, sb.height, m_mpMapSearch,
                          "search maps...", m_mpFocus == 5);
                if (click && CheckCollisionPointRec(mouse, sb)) m_mpFocus = 5;
                y += 38;

                // Matched on name AND id, because a map people call by its folder
                // name is a map they will type the folder name for.
                auto lower = [](std::string t) {
                    for (char& c : t) c = (char)std::tolower((unsigned char)c);
                    return t;
                };
                const std::string needle = lower(m_mpMapSearch);
                std::vector<int> shown;
                for (int i = 0; i < (int)m_mapEntries.size(); i++) {
                    const MapEntry& e = m_mapEntries[(size_t)i];
                    if (needle.empty() ||
                        lower(e.name).find(needle) != std::string::npos ||
                        lower(e.id).find(needle) != std::string::npos)
                        shown.push_back(i);
                }

                const int total = (int)shown.size();
                const int rowH = 30, visible = std::min(total, 5);
                m_mpMapScroll = std::clamp(m_mpMapScroll, 0, std::max(0, total - visible));
                const Rectangle lb{(float)(centerX - fieldW / 2), (float)y, (float)fieldW,
                                   (float)(rowH * std::max(1, visible) + 8)};
                DrawRectangleRounded(lb, 0.06f, 8, Color{18, 20, 26, 240});
                DrawRectangleRoundedLines(lb, 0.06f, 8, Color{90, 100, 120, 200});
                if (CheckCollisionPointRec(mouse, lb)) {
                    const float w = odScrollWheel(lb);
                    if (w != 0.0f) m_mpMapScroll -= (int)w;
                    m_mpMapScroll = std::clamp(m_mpMapScroll, 0, std::max(0, total - visible));
                }

                if (total == 0) {
                    DrawText(T("Nothing matches that."), (int)lb.x + 10, (int)lb.y + 10, 14,
                             Color{150, 140, 130, 255});
                }
                for (int i = 0; i < visible && m_mpMapScroll + i < total; i++) {
                    const int idx = shown[(size_t)(m_mpMapScroll + i)];
                    const MapEntry& e = m_mapEntries[(size_t)idx];
                    const Rectangle row{lb.x + 4, lb.y + 4 + i * (float)rowH,
                                        lb.width - 8, (float)rowH};
                    const bool chosen = idx == m_mpMapIndex;
                    const bool hovered = CheckCollisionPointRec(mouse, row);
                    if (chosen)      DrawRectangleRounded(row, 0.2f, 6, Color{40, 60, 46, 220});
                    else if (hovered) DrawRectangleRounded(row, 0.2f, 6, Color{34, 38, 48, 200});
                    DrawText((e.name.empty() ? e.id : e.name).c_str(), (int)row.x + 8,
                             (int)row.y + 7, 15,
                             chosen ? Color{170, 220, 185, 255} : Color{200, 205, 215, 255});
                    // Where it came from, because a custom map is one the other
                    // players may simply not have.
                    const char* origin = e.isStandard ? "standard" : "custom";
                    DrawText(origin, (int)(row.x + row.width) - MeasureText(origin, 12) - 8,
                             (int)row.y + 9, 12,
                             e.isStandard ? Color{120, 132, 150, 255}
                                          : Color{160, 145, 110, 255});
                    if (click && hovered) {
                        m_mpMapIndex = idx;
                        m_mpMapId = e.id;
                    }
                }
                m_mpMapIndex = std::clamp(m_mpMapIndex, 0, (int)m_mapEntries.size() - 1);
                m_mpMapId = m_mapEntries[(size_t)m_mpMapIndex].id;
                y += (int)lb.height + 4;
                if (total > visible) {
                    const std::string more =
                        std::to_string(m_mpMapScroll + 1) + "-" +
                        std::to_string(std::min(total, m_mpMapScroll + visible)) +
                        " of " + std::to_string(total) + "   (scroll)";
                    DrawText(more.c_str(), centerX - fieldW / 2, y, 12,
                             Color{130, 140, 155, 255});
                    y += 16;
                }
            }
        }
        y += 8;

        DrawText(T("Game name"), centerX - fieldW / 2, y, 15, Color{160, 170, 190, 255});
        y += 19;
        const Rectangle name{(float)(centerX - fieldW / 2), (float)y, (float)fieldW, (float)fieldH};
        drawField(name.x, name.y, name.width, name.height, m_mpNameField, "My game",
                  m_mpFocus == 2);
        if (click && CheckCollisionPointRec(mouse, name)) m_mpFocus = 2;
        y += fieldH + 12;

        // ── WHO CAN REACH IT, AND HOW ──
        //
        // One button, three answers, because the page has no room for a fourth
        // row and they are one question anyway:
        //
        //   This computer only   the host listens on loopback; a tunnel the
        //                        game opens makes it reachable (the default)
        //   Anyone on my network listens on every interface: a LAN, or a
        //                        forwarded port
        //   Through the account  everyone, the host included, dials OUT to the
        //   service              relay: no port, nothing to install, the code is
        //                        the whole invite, and the only way in for a
        //                        player inside a Discord Activity. The game then
        //                        needs the account service while it runs.
        //
        // Listening is the default because game traffic then never touches the
        // account service -- the decision docs/multiplayer-hosting.md opens
        // with. The relay used to be a checkbox on the Rules page. A browser
        // tab cannot listen at all, so there it is the only answer.
#ifdef __EMSCRIPTEN__
        m_mpViaRelay = true;
#endif
        if (!m_mpViaRelay)
            DrawText(T("Port|the network port the host listens on"), centerX - fieldW / 2, y, 15,
                     Color{160, 170, 190, 255});
        const int reachX = m_mpViaRelay ? 0 : 150;
        DrawText(T("Who can reach it"), centerX - fieldW / 2 + reachX, y, 15,
                 Color{160, 170, 190, 255});
        y += 19;
        if (!m_mpViaRelay) {
            const Rectangle port{(float)(centerX - fieldW / 2), (float)y, 130.0f, (float)fieldH};
            drawField(port.x, port.y, port.width, port.height, m_mpPortField, "27015",
                      m_mpFocus == 3);
            if (click && CheckCollisionPointRec(mouse, port)) m_mpFocus = 3;
        }

        const MpButton reach = buttonAt((float)(centerX - fieldW / 2 + reachX), (float)y,
                                        (float)(fieldW - reachX), (float)fieldH, mouse);
        const char* reachLabel = m_mpViaRelay ? T("Anyone, through the account service (no port)")
                               : m_mpBindAll  ? "Anyone on my network"
                                              : "This computer only (use a tunnel)";
        drawButton(reach, reachLabel, 15, Color{34, 40, 52, 230}, Color{100, 120, 150, 200});
#ifndef __EMSCRIPTEN__
        if (click && reach.hovered) {
            if (m_mpViaRelay)     { m_mpViaRelay = false; m_mpBindAll = false; }
            else if (m_mpBindAll) { m_mpViaRelay = true;  m_mpBindAll = false; }
            else                  { m_mpBindAll = true; }
        }
#endif
        y += fieldH + 14;

        const MpButton fewer = buttonAt((float)(centerX - fieldW / 2), (float)y, 38.0f, 34.0f, mouse);
        drawButton(fewer, T("-"), 18, Color{34, 36, 44, 220}, Color{90, 95, 110, 190});
        if (click && fewer.hovered) m_mpMaxPlayers = std::max(2, m_mpMaxPlayers - 1);
        const std::string players = std::to_string(m_mpMaxPlayers) + " players";
        DrawText(players.c_str(), centerX - fieldW / 2 + 48, y + 9, 17, RAYWHITE);
        const MpButton more = buttonAt((float)(centerX - fieldW / 2 + 148), (float)y, 38.0f, 34.0f, mouse);
        drawButton(more, T("+"), 18, Color{34, 36, 44, 220}, Color{90, 95, 110, 190});
        if (click && more.hovered) m_mpMaxPlayers = std::min(32, m_mpMaxPlayers + 1);

        const MpButton listed = buttonAt((float)(centerX + 20), (float)y, 24.0f, 24.0f, mouse);
        DrawRectangleRounded(listed.rect, 0.2f, 6,
                             m_mpListed ? Color{80, 130, 90, 240} : Color{30, 32, 40, 230});
        DrawRectangleRoundedLines(listed.rect, 0.2f, 6, Color{150, 160, 175, 200});
        if (m_mpListed) DrawText("x", (int)listed.rect.x + 8, (int)listed.rect.y + 3, 17, WHITE);
        DrawText(T("List publicly"), (int)listed.rect.x + 32, (int)listed.rect.y + 4, 15,
                 Color{200, 205, 215, 255});
        if (click && listed.hovered) m_mpListed = !m_mpListed;
        // Fog of war for a NEW world (a resumed one keeps the fog it was made
        // with). Behind the same Experimental switch as single-player fog.
        if (m_config.fogOfWarWorlds) {
            const MpButton fog = buttonAt((float)(centerX + 20), (float)y + 30, 24.0f, 24.0f, mouse);
            DrawRectangleRounded(fog.rect, 0.2f, 6,
                                 m_mpFog ? Color{80, 130, 90, 240} : Color{30, 32, 40, 230});
            DrawRectangleRoundedLines(fog.rect, 0.2f, 6, Color{150, 160, 175, 200});
            if (m_mpFog) DrawText("x", (int)fog.rect.x + 8, (int)fog.rect.y + 3, 17, WHITE);
            DrawText(T("Fog of war"), (int)fog.rect.x + 32, (int)fog.rect.y + 4, 15,
                     Color{200, 205, 215, 255});
            if (click && fog.hovered) m_mpFog = !m_mpFog;
            y += 30;
        }
        {   // Atrocities, for a new world: see Game_Population.cpp.
            const MpButton atr = buttonAt((float)(centerX + 20), (float)y + 30, 24.0f, 24.0f, mouse);
            DrawRectangleRounded(atr.rect, 0.2f, 6,
                                 m_mpAtrocities ? Color{130, 80, 70, 240} : Color{30, 32, 40, 230});
            DrawRectangleRoundedLines(atr.rect, 0.2f, 6, Color{150, 160, 175, 200});
            if (m_mpAtrocities) DrawText("x", (int)atr.rect.x + 8, (int)atr.rect.y + 3, 17, WHITE);
            const char* al = T("Atrocities");
            DrawText(al, (int)atr.rect.x + 32, (int)atr.rect.y + 4, 15, Color{200, 205, 215, 255});
            drawPopHelp(atr.rect.x + 40 + MeasureText(al, 15), atr.rect.y + 2, 20);
            drawPopHelpTip();
            if (click && atr.hovered) m_mpAtrocities = !m_mpAtrocities;
            y += 30;
        }
        y += 46;

        // ---- the tunnel, which is what makes "this computer only" reachable --
        //
        // Only relevant when bound to loopback. Binding to the network is the
        // other way to be reachable, and offering both at once invites a host
        // to turn on something that does nothing.
        if (!m_mpBindAll && !m_mpViaRelay) {
            tunnelSetToolsDir(mpToolsDir());
            const std::vector<TunnelProvider> providers = tunnelProvidersAvailable();
            const bool haveAuto = !providers.empty() && providers[0] != TunnelProvider::Tor &&
                                  tunnelProviderWorksUnattended(providers[0]);

            const MpButton use = buttonAt((float)(centerX - fieldW / 2), (float)y,
                                          24.0f, 24.0f, mouse);
            DrawRectangleRounded(use.rect, 0.2f, 6,
                                 m_mpUseTunnel ? Color{80, 130, 90, 240}
                                               : Color{30, 32, 40, 230});
            DrawRectangleRoundedLines(use.rect, 0.2f, 6, Color{150, 160, 175, 200});
            if (m_mpUseTunnel)
                DrawText("x", (int)use.rect.x + 8, (int)use.rect.y + 3, 17, WHITE);
            DrawText(T("Open a tunnel so people outside can reach me"),
                     (int)use.rect.x + 32, (int)use.rect.y + 4, 15,
                     Color{200, 205, 215, 255});
            if (click && use.hovered) m_mpUseTunnel = !m_mpUseTunnel;
            y += 34;

            // ── OR TOR, FOR A HOST WHO TRUSTS NOBODY IN THE MIDDLE ──
            //
            // Offered only when tor is installed, never chosen by default, and
            // with its cost said before it is ticked: every player then needs
            // Tor running to join at all.
            int torIndex = -1;
            for (size_t i = 0; i < providers.size(); ++i)
                if (providers[i] == TunnelProvider::Tor) torIndex = (int)i;
            const bool torChosen = torIndex >= 0 && m_mpUseTor;
            if (m_mpUseTunnel && torIndex >= 0) {
                const MpButton tor = buttonAt((float)(centerX - fieldW / 2 + 24), (float)y,
                                              22.0f, 22.0f, mouse);
                DrawRectangleRounded(tor.rect, 0.2f, 6,
                                     torChosen ? Color{110, 80, 140, 240} : Color{30, 32, 40, 230});
                DrawRectangleRoundedLines(tor.rect, 0.2f, 6, Color{150, 160, 175, 200});
                if (torChosen) DrawText("x", (int)tor.rect.x + 7, (int)tor.rect.y + 2, 16, WHITE);
                DrawText(T("Publish as a Tor onion service instead"), (int)tor.rect.x + 30,
                         (int)tor.rect.y + 3, 14, Color{200, 195, 215, 255});
                if (click && tor.hovered) m_mpUseTor = !m_mpUseTor;
                y += 28;
                if (torChosen)
                    y = drawWrapped("Nobody in the middle, and neither you nor any player sees "
                                    "the other's IP. Every player joins through Tor (the "
                                    "game starts it for them), which is slower, and some "
                                    "networks block Tor -- some of your "
                                    "players may not be able to connect at all. Tell them "
                                    "before the game.",
                                    centerX - fieldW / 2, y, fieldW, 13,
                                    Color{215, 185, 150, 255}) + 6;
            }

            const TunnelProvider chosen = torChosen ? TunnelProvider::Tor
                : (providers.empty() ? TunnelProvider::None : providers[0]);
            if (m_mpUseTunnel && (haveAuto || torChosen)) {
                const std::string ready = std::string("Ready: ") +
                    tunnelProviderName(chosen) +
                    ". A public address appears in the lobby once you start.";
                y = drawWrapped(ready, centerX - fieldW / 2, y, fieldW, 13,
                                Color{150, 200, 165, 255}) + 6;

            } else if (m_mpUseTunnel) {
                const TunnelInstallStatus st = m_mpTunnelInstaller
                    ? m_mpTunnelInstaller->status() : TunnelInstallStatus{};

                if (st.busy()) {
                    y = drawWrapped(st.message, centerX - fieldW / 2, y, fieldW, 13,
                                    Color{200, 200, 150, 255}) + 6;
                } else if (st.phase == TunnelInstallStatus::Phase::Done) {
                    y = drawWrapped(st.message, centerX - fieldW / 2, y, fieldW, 13,
                                    Color{150, 210, 170, 255}) + 6;
                } else {
                    y = drawWrapped(providers.empty()
                            ? "Nothing on this computer can open a tunnel yet."
                            : "Nothing here can open one on its own. ssh is present, "
                              "but an anonymous localhost.run tunnel no longer gets "
                              "an address.",
                            centerX - fieldW / 2, y, fieldW, 13,
                            Color{205, 195, 175, 255}) + 6;

                    if (TunnelInstaller::supported()) {
                        const MpButton get = buttonAt((float)(centerX - fieldW / 2),
                                                      (float)y, 210.0f, 32.0f, mouse);
                        drawButton(get, T("Install cloudflared"), 15,
                                   Color{40, 52, 68, 230}, Color{120, 150, 190, 210});
                        if (click && get.hovered) {
                            if (!m_mpTunnelInstaller)
                                m_mpTunnelInstaller = new TunnelInstaller();
                            m_mpTunnelInstaller->begin(mpToolsDir());
                        }
                        y += 38;
                        // Exactly what pressing that does. A download that then
                        // gets executed deserves describing before it happens,
                        // not after.
                        y = drawWrapped(TunnelInstaller::describe(),
                                        centerX - fieldW / 2, y, fieldW, 12,
                                        Color{135, 143, 157, 255}) + 4;
                    }
                    if (st.phase == TunnelInstallStatus::Phase::Failed &&
                        !st.message.empty()) {
                        y = drawWrapped(st.message, centerX - fieldW / 2, y, fieldW, 13,
                                        Color{225, 165, 140, 255}) + 4;
                    }
                }
            }
        }

    } else if (m_mpSetupTab == 1) {
        // ---- the rules of the table --------------------------------------
        auto choice = [&](const char* label, const char* value, const char* why,
                          int& field, int options) {
            DrawText(label, centerX - fieldW / 2, y, 15, Color{160, 170, 190, 255});
            y += 19;
            const MpButton b = buttonAt((float)(centerX - fieldW / 2), (float)y,
                                        (float)fieldW, (float)fieldH, mouse);
            drawButton(b, value, 16, Color{34, 40, 52, 230}, Color{100, 120, 150, 200});
            if (click && b.hovered) field = (field + 1) % options;
            y += fieldH + 3;
            y = drawWrapped(why, centerX - fieldW / 2, y, fieldW, 13,
                            Color{130, 138, 152, 255}) + 8;
        };

        choice("Who picks countries",
               m_mpAssignment == 0 ? "I assign them" : "Players pick their own",
               m_mpAssignment == 0
                   ? "You allocate a country to each player from the lobby."
                   : "Players claim from the map. One country each either way, and "
                     "the server refuses a country somebody already holds.",
               m_mpAssignment, 2);

        choice("Someone arriving after the start",
               m_mpLateJoin == 0 ? "Turn them away" : "Let them spectate",
               m_mpLateJoin == 0
                   ? "The game is closed once it begins."
                   : "They see the world and the player list, hold no country, and "
                     "anything they submit is discarded rather than merely ignored.",
               m_mpLateJoin, 2);

        choice("A player who submits nothing",
               m_mpAbsent == 0 ? "The AI plays their turn" : "Their country sits idle",
               m_mpAbsent == 0
                   ? "Everyone is told which countries the AI played, and why."
                   : "Nothing happens for them that turn. A country that never moves "
                     "is easier to exploit than one the AI defends.",
               m_mpAbsent, 2);

        // ── THE HOST'S SWITCH ──
        //
        // Separate from the player's own Hide chat, and they are different
        // kinds of thing: this decides whether anybody may talk in this game at
        // all, and it is enforced on the host where a client cannot argue with
        // it. Rate limiting comes with it either way -- see src/net/ChatRules.h
        // -- because an eight-player lobby fans every line out eight times and
        // that was unrated for as long as the feature has existed.
        {
            int mode = m_mpChat ? 0 : 1;
            choice("Players talking to each other",
                   m_mpChat ? "Chat is on" : "Chat is off",
                   m_mpChat
                       ? "Anyone in the lobby can write to everybody. Each player "
                         "can hide the window for themselves."
                       : "Nothing sent is passed on, and whoever sent it is told so.",
                   mode, 2);
            m_mpChat = (mode == 0);
        }

        // ── VOICE, SOMEWHERE ELSE ──
        //
        // The game carries no audio and never will: a voice service is a
        // moderation, privacy and law-enforcement responsibility of its own.
        // What it can do is hand every player the host's invite to one that
        // already does that job -- a Discord server, a TeamSpeak link -- one
        // click from the lobby and the turn panel.
        {
            DrawText(T("Voice chat link (optional)"), centerX - fieldW / 2, y, 15,
                     Color{160, 170, 190, 255});
            y += 19;
            const Rectangle vf{(float)(centerX - fieldW / 2), (float)y, (float)fieldW, 34.0f};
            drawField(vf.x, vf.y, vf.width, vf.height, m_mpVoiceLink,
                      "https://discord.gg/...", m_mpFocus == 11, 15);
            if (click && CheckCollisionPointRec(mouse, vf)) m_mpFocus = 11;
            y += 38;
            const bool bad = !m_mpVoiceLink.empty() && !netVoiceLinkValid(m_mpVoiceLink);
            y = drawWrapped(bad ? "That is not an https:// link this game will offer players."
                                : "Players get a button that opens it in their browser. "
                                  "The call happens there, not in the game.",
                            centerX - fieldW / 2, y, fieldW, 13,
                            bad ? Color{220, 150, 130, 255} : Color{130, 138, 152, 255}) + 8;
        }

        const MpButton anon = buttonAt((float)(centerX - fieldW / 2), (float)y, 24.0f, 24.0f, mouse);
        DrawRectangleRounded(anon.rect, 0.2f, 6,
                             m_mpAnonymous ? Color{80, 130, 90, 240} : Color{30, 32, 40, 230});
        DrawRectangleRoundedLines(anon.rect, 0.2f, 6, Color{150, 160, 175, 200});
        if (m_mpAnonymous) DrawText("x", (int)anon.rect.x + 8, (int)anon.rect.y + 3, 17, WHITE);
        DrawText(T("Host without showing my name"), (int)anon.rect.x + 32,
                 (int)anon.rect.y + 4, 15, Color{200, 205, 215, 255});
        if (click && anon.hovered) m_mpAnonymous = !m_mpAnonymous;
        y += 28;
        y = drawWrapped("Players are still told the server is hosted anonymously -- "
                        "that is different from a server that says nothing, which "
                        "clients refuse outright.",
                        centerX - fieldW / 2, y, fieldW, 13, Color{130, 138, 152, 255}) + 6;

        const MpButton ded = buttonAt((float)(centerX - fieldW / 2), (float)y, 24.0f, 24.0f, mouse);
        DrawRectangleRounded(ded.rect, 0.2f, 6,
                             m_mpDedicated ? Color{80, 130, 90, 240} : Color{30, 32, 40, 230});
        DrawRectangleRoundedLines(ded.rect, 0.2f, 6, Color{150, 160, 175, 200});
        if (m_mpDedicated) DrawText("x", (int)ded.rect.x + 8, (int)ded.rect.y + 3, 17, WHITE);
        DrawText(T("Host only -- I am not playing"), (int)ded.rect.x + 32,
                 (int)ded.rect.y + 4, 15, Color{200, 205, 215, 255});
        if (click && ded.hovered) m_mpDedicated = !m_mpDedicated;
        y += 30;

        // ── Mail and advisors, for the host who decides them ──
        //
        // The same pane the settings menu opens. Here because who may write on
        // a server, and whether countries answer their own post, are the
        // host's calls and are made while setting the server up -- not found
        // later inside the post itself, which is where they used to live.
        {
            const int bw = MeasureText(T("Mail and AI correspondents"), 14) + 28;
            const Rectangle b{(float)(centerX - bw / 2), (float)y, (float)bw, 28};
            const bool hov = CheckCollisionPointRec(mouse, b);
            DrawRectangleRounded(b, 0.2f, 6, hov ? Color{44, 48, 62, 240} : Color{26, 28, 38, 225});
            DrawRectangleRoundedLines(b, 0.2f, 6, Color{90, 96, 118, 200});
            DrawText(T("Mail and AI correspondents"), (int)b.x + 14, (int)b.y + 7, 14,
                     Color{200, 205, 225, 255});
            if (click && hov) {
                openLlmSetup();
                Audio::get().playSfx("panel_open");
            }
            y += 36;
        }

    } else {
        // ---- turns, and where they are stored -----------------------------
        DrawText(T("Seconds per turn"), centerX - fieldW / 2, y, 15, Color{160, 170, 190, 255});
        y += 19;
        const Rectangle turn{(float)(centerX - fieldW / 2), (float)y, 150.0f, (float)fieldH};
        drawField(turn.x, turn.y, turn.width, turn.height, m_mpTurnField,
                  "0 = no timer", m_mpFocus == 4);
        if (click && CheckCollisionPointRec(mouse, turn)) m_mpFocus = 4;
        if (mpTurnSeconds() != 0) m_mpConfirmSlow = false;

        // Typed, so it is read back the same way it will be used.
        const int seconds = mpTurnSeconds();
        const std::string summary = seconds == 0
            ? std::string("Long-form: no countdown at all.")
            : durationWords(seconds) + " per turn.";
        DrawText(summary.c_str(), (int)turn.x + 164, (int)turn.y + 12, 15,
                 seconds == 0 ? Color{205, 190, 140, 255} : Color{170, 180, 200, 255});
        y += fieldH + 6;
        y = drawWrapped(seconds == 0
                ? "This is the SLOW kind of game. Nothing resolves until every "
                  "single player has submitted -- there is no deadline forcing "
                  "it -- so one person who stops playing stops the campaign for "
                  "everyone until you release their seat. Ideal over weeks; "
                  "wrong for an evening."
                : "The turn resolves when everyone has submitted, or when the "
                  "time runs out -- whichever comes first. Anyone who submitted "
                  "nothing is handled by the rule on the Rules tab.",
                centerX - fieldW / 2, y, fieldW, 13, Color{130, 138, 152, 255}) + 10;

        // Where turns live between sessions.
        DrawText(T("Where turns are stored"), centerX - fieldW / 2, y, 15,
                 Color{160, 170, 190, 255});
        y += 19;
        const TurnStoreKind kind = mpStoreKind();
        const MpButton store = buttonAt((float)(centerX - fieldW / 2), (float)y,
                                        (float)fieldW, (float)fieldH, mouse);
        drawButton(store, turnStoreName(kind), 16, Color{34, 40, 52, 230},
                   Color{100, 120, 150, 200});
        if (click && store.hovered) m_mpStore = (m_mpStore + 1) % 4;
        y += fieldH + 6;

        // The store's OWN warning text, verbatim. Two copies of "what this
        // costs you" would drift, and the one people read would be the wrong
        // one -- so there is exactly one, in TurnStore.cpp.
        const TurnStoreWarning w = turnStoreWarning(kind);
        for (const std::string& line : w.forHost) {
            const bool loud = line.find("READ THIS") != std::string::npos;
            y = drawWrapped(line, centerX - fieldW / 2, y, fieldW, 13,
                            loud ? Color{235, 170, 130, 255}
                                 : (w.noGuarantee ? Color{200, 180, 155, 255}
                                                  : Color{140, 148, 162, 255})) + 4;
            if (y > m_screenH - 150) break;   // the rest is in the docs
        }
    }

    // The buttons sit at a fixed height so they do not move as a tab's content
    // changes length -- a Start button that jumps under the cursor is a Start
    // button somebody presses by accident.
    const int btnY = m_screenH - 120;
    const int btnW = 220, btnH = 48, gap = 16;
    const MpButton back = buttonAt((float)(centerX - btnW - gap / 2), (float)btnY,
                                   (float)btnW, (float)btnH, mouse);
    drawButton(back, T("Back"), 19, Color{34, 36, 44, 220}, Color{90, 95, 110, 190});
    if (click && back.hovered) { m_mpPage = MpPage::Hub; m_mpFocus = -1; }

    // No timer is a legitimate choice and the right one for a campaign, but it
    // is not the choice most people mean by "0" -- so it is said once, plainly,
    // and then got out of the way rather than nagged about.
    if (m_mpConfirmSlow) {
        const std::string warn =
            "No turn timer: nothing resolves until EVERY player has submitted. "
            "One person who stops playing halts the campaign for everyone until "
            "you release their seat in the lobby. Good over weeks, wrong for an "
            "evening -- set a time on the Turns tab if you want one.";
        const int wrapW = 470;
        const float wh = (float)measureWrapped(warn, wrapW, 14) + 20.0f;
        const Rectangle wb{(float)(centerX - wrapW / 2 - 12), (float)(btnY - wh - 16),
                           (float)wrapW + 24, wh};
        DrawRectangleRounded(wb, 0.08f, 8, Color{44, 36, 26, 225});
        DrawRectangleRoundedLines(wb, 0.08f, 8, Color{175, 145, 95, 200});
        drawWrapped(warn, centerX - wrapW / 2, (int)wb.y + 10, wrapW, 14,
                    Color{225, 205, 170, 255});
    }

    const MpButton start = buttonAt((float)(centerX + gap / 2), (float)btnY,
                                    (float)btnW, (float)btnH, mouse);
    drawButton(start, m_mpConfirmSlow ? "Start anyway" : "Start hosting", 19,
               m_mpConfirmSlow ? Color{62, 52, 34, 235} : Color{40, 60, 48, 230},
               m_mpConfirmSlow ? Color{190, 160, 110, 220} : Color{130, 190, 140, 210},
               !m_mpNameField.empty());
    if (click && start.hovered && !m_mpNameField.empty()) {
        if (mpTurnSeconds() == 0 && !m_mpConfirmSlow) {
            m_mpConfirmSlow = true;      // say it, then let them through
        } else {
            m_mpConfirmSlow = false;
            mpStartHosting();
        }
    }
}

// -------------------------------------------------------------------- lobby --

void Game::mpPickCountry(uint16_t countryId) {
    const bool hosting = m_netHost != nullptr;
    if (hosting) {
        Lobby& lobby = m_netHost->lobby();
        const uint16_t me = lobby.hostPeerId();
        const uint16_t target = m_mpAssignTarget ? m_mpAssignTarget : me;
        LobbyDenial d;
        if (target == me) {
            d = lobby.claimCountry(me, countryId);
        } else {
            const LobbyMember* who = lobby.find(target);
            if (who && who->spectator)
                d = lobby.seatSpectator(target, countryId);
            else
                d = lobby.assignCountry(me, target, countryId);
        }
        if (d != LobbyDenial::None) { mpNote(lobbyDenialText(d), true); return; }
        m_netHost->broadcastLobby();
        mpSaveSeats();
    } else if (m_netSession) {
        // The server decides; a refusal comes back as a notice.
        m_netSession->claimCountry(countryId);
    }
    m_mpPickingCountry = false;
    m_mpAssignTarget = 0;
    if (m_mpFocus == 10) m_mpFocus = -1;
}

void Game::mpRefreshLobbyMapTexture(uint16_t hover, uint16_t mine,
                                    const std::vector<uint16_t>& taken) {
    if (m_mpLobbyMap.empty()) return;
    std::string key = std::to_string(hover) + "/" + std::to_string(mine);
    for (uint16_t t : taken) key += "," + std::to_string(t);
    if (!m_mpLobbyMapDirty && key == m_mpLobbyMapTexKey && m_mpLobbyMapTex.id != 0) return;
    m_mpLobbyMapDirty = false;
    m_mpLobbyMapTexKey = key;

    const LobbyMap& m = m_mpLobbyMap;
    Image img = GenImageColor(m.width, m.height, Color{18, 28, 42, 255});
    auto* px = (Color*)img.data;
    std::unordered_map<uint16_t, Color> swatch;
    for (const auto& c : m.colors) swatch[c.countryId] = Color{c.r, c.g, c.b, 255};
    std::unordered_set<uint16_t> gone(taken.begin(), taken.end());
    for (int y = 0; y < m.height; ++y) {
        for (int x = 0; x < m.width; ++x) {
            const size_t i = (size_t)y * m.width + x;
            const uint16_t id = m.cells[i];
            if (id == 0) continue;                       // sea
            Color c = swatch.count(id) ? swatch[id] : Color{90, 90, 90, 255};
            if (gone.count(id)) {
                // Somebody has it: still on the map, so the world reads, but
                // greyed back so the free countries stand out.
                const int g = (c.r + c.g + c.b) / 3;
                c = Color{(uint8_t)(g / 2 + 30), (uint8_t)(g / 2 + 30), (uint8_t)(g / 2 + 34), 255};
            }
            if (id == hover || id == mine) {
                c.r = (uint8_t)std::min(255, c.r + 70);
                c.g = (uint8_t)std::min(255, c.g + 70);
                c.b = (uint8_t)std::min(255, c.b + 70);
            }
            // A border where the neighbour belongs to someone else, so two
            // countries in similar colours are still two countries.
            const bool edge = (x + 1 < m.width && m.cells[i + 1] != id) ||
                              (y + 1 < m.height && m.cells[i + m.width] != id);
            if (edge) { c.r = (uint8_t)(c.r * 0.55f); c.g = (uint8_t)(c.g * 0.55f); c.b = (uint8_t)(c.b * 0.55f); }
            px[i] = c;
        }
    }
    if (m_mpLobbyMapTex.id != 0) UnloadTexture(m_mpLobbyMapTex);
    m_mpLobbyMapTex = LoadTextureFromImage(img);
    SetTextureFilter(m_mpLobbyMapTex, TEXTURE_FILTER_POINT);
    UnloadImage(img);
}

void Game::drawMpCountryPicker(Vector2 mouse, bool click) {
    const bool hosting = m_netHost != nullptr;

    // What can be chosen, and who has what.
    std::vector<std::pair<uint16_t, std::string>> choices;
    if (hosting) {
        for (int cid : m_playableCountryIds) {
            const Country* c = m_countries.getCountry(cid);
            choices.emplace_back((uint16_t)cid, c ? c->name : std::to_string(cid));
        }
    } else if (m_netSession) {
        for (const auto& e : m_netSession->countries()) choices.emplace_back(e.id, e.name);
    }
    const std::vector<NetPeer> roster = hosting ? m_netHost->lobby().roster()
                                      : m_netSession ? m_netSession->roster()
                                                     : std::vector<NetPeer>{};
    const uint16_t myPeer = hosting ? m_netHost->lobby().hostPeerId()
                          : m_netSession ? m_netSession->welcome().peerId : 0;
    const uint16_t forPeer = (hosting && m_mpAssignTarget) ? m_mpAssignTarget : myPeer;
    uint16_t mine = 0;
    std::string forName;
    std::vector<uint16_t> taken;
    std::unordered_map<uint16_t, std::string> holder;
    for (const NetPeer& p : roster) {
        if (p.peerId == forPeer) { mine = p.countryId; forName = p.name; }
        else if (p.countryId != 0) {
            taken.push_back(p.countryId);
            holder[p.countryId] = p.name.empty() ? "someone" : p.name;
        }
    }
    std::unordered_map<uint16_t, std::string> nameOf;
    for (const auto& c : choices) nameOf[c.first] = c.second;
    auto isTaken = [&](uint16_t id) { return holder.count(id) != 0; };

    // ── the panel ──
    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 150});
    const float W = (float)std::min(m_screenW - 60, 1180);
    const float H = (float)std::min(m_screenH - 110, 660);
    const Rectangle panel{(m_screenW - W) / 2, (m_screenH - H) / 2 + 10, W, H};
    DrawRectangleRounded(panel, 0.03f, 8, Color{20, 23, 30, 248});
    DrawRectangleRoundedLines(panel, 0.03f, 8, Color{100, 115, 140, 220});
    const std::string title = (hosting && m_mpAssignTarget)
        ? "Give " + (forName.empty() ? std::string("this player") : forName) + " a country"
        : std::string(T("Choose your country"));
    DrawText(title.c_str(), (int)panel.x + 20, (int)panel.y + 16, 24, RAYWHITE);

    // A click outside the panel closes it and does nothing else.
    if (click && !CheckCollisionPointRec(mouse, panel)) {
        m_mpPickingCountry = false;
        m_mpAssignTarget = 0;
        if (m_mpFocus == 10) m_mpFocus = -1;
        return;
    }

    // ── search and list, on the left ──
    const float listX = panel.x + 20, listW = 300.0f;
    const Rectangle search{listX, panel.y + 56, listW, 38};
    drawField(search.x, search.y, search.width, search.height, m_mpCountrySearch,
              T("Search countries..."), m_mpFocus == 10, 17);
    if (click && CheckCollisionPointRec(mouse, search)) m_mpFocus = 10;

    std::vector<std::string> names;
    names.reserve(choices.size());
    for (const auto& c : choices) names.push_back(c.second);
    const std::vector<size_t> shown = lobbyCountryFilter(names, m_mpCountrySearch);

    const int rowH = 26;
    const Rectangle box{listX, search.y + search.height + 10, listW,
                        panel.y + panel.height - (search.y + search.height + 10) - 64};
    const int visible = std::max(1, (int)((box.height - 8) / rowH));
    const int total = (int)shown.size();
    if (CheckCollisionPointRec(mouse, box)) {
        const float wheel = odScrollWheel(box);
        if (wheel != 0.0f) m_mpCountryScroll -= (int)wheel;
    }
    m_mpCountryScroll = std::clamp(m_mpCountryScroll, 0, std::max(0, total - visible));
    DrawRectangleRounded(box, 0.03f, 8, Color{14, 16, 22, 240});
    uint16_t listHover = 0;
    for (int i = 0; i < visible && m_mpCountryScroll + i < total; i++) {
        const auto& entry = choices[shown[(size_t)(m_mpCountryScroll + i)]];
        const Rectangle row{box.x + 4, box.y + 4 + i * (float)rowH, box.width - 8, (float)rowH};
        const bool hovered = CheckCollisionPointRec(mouse, row);
        const bool gone = isTaken(entry.first);
        const bool isMine = entry.first == mine;
        if (hovered) listHover = entry.first;
        if (hovered && !gone) DrawRectangleRounded(row, 0.2f, 6, Color{40, 52, 68, 220});
        if (isMine) DrawRectangleRounded(row, 0.2f, 6, Color{36, 64, 48, 220});
        // The holder's name at the right, and the country's cut to what is
        // left -- a long name ran straight through it.
        int nameW = (int)row.width - 16;
        if (gone) {
            int hfs = 12;
            const std::string t = odText::fitToWidth(holder[entry.first], 110, hfs, 10);
            const int tw = MeasureText(t.c_str(), hfs);
            DrawText(t.c_str(), (int)(row.x + row.width) - tw - 8, (int)row.y + 7, hfs,
                     Color{150, 120, 110, 255});
            nameW -= tw + 10;
        }
        int nfs = 15;
        const std::string shownName = odText::fitToWidth(entry.second, nameW, nfs, 11);
        DrawText(shownName.c_str(), (int)row.x + 8, (int)row.y + 5, nfs,
                 gone ? Color{95, 100, 112, 255}
                      : isMine ? Color{160, 220, 180, 255}
                               : (hovered ? RAYWHITE : Color{195, 200, 210, 255}));
        if (click && hovered && !gone) { mpPickCountry(entry.first); return; }
    }
    if (total == 0)
        DrawText(T("No country matches that."), (int)box.x + 10, (int)box.y + 10, 14,
                 Color{150, 155, 170, 255});
    const std::string count = std::to_string(total) + " of " + std::to_string(choices.size());
    DrawText(count.c_str(), (int)box.x, (int)(box.y + box.height) + 6, 13,
             Color{130, 140, 155, 255});

    // Enter takes the best match, so "fra" + Enter is France.
    if (m_mpFocus == 10 && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER))) {
        for (size_t i : shown) {
            if (!isTaken(choices[i].first)) { mpPickCountry(choices[i].first); return; }
        }
    }

    // ── the map, on the right ──
    const Rectangle area{listX + listW + 20, panel.y + 56,
                         panel.x + panel.width - (listX + listW + 20) - 20,
                         panel.height - 56 - 64};
    uint16_t mapHover = 0;
    if (!m_mpLobbyMap.empty()) {
        const float aspect = (float)m_mpLobbyMap.width / (float)m_mpLobbyMap.height;
        float mw = area.width, mh = area.width / aspect;
        if (mh > area.height) { mh = area.height; mw = mh * aspect; }
        const Rectangle dst{area.x + (area.width - mw) / 2, area.y + (area.height - mh) / 2, mw, mh};
        if (CheckCollisionPointRec(mouse, dst)) {
            const uint16_t id = m_mpLobbyMap.countryAt((mouse.x - dst.x) / dst.width,
                                                       (mouse.y - dst.y) / dst.height);
            if (nameOf.count(id)) mapHover = id;
        }
        mpRefreshLobbyMapTexture(mapHover ? mapHover : listHover, mine, taken);
        DrawTexturePro(m_mpLobbyMapTex,
                       Rectangle{0, 0, (float)m_mpLobbyMapTex.width, (float)m_mpLobbyMapTex.height},
                       dst, Vector2{0, 0}, 0.0f, WHITE);
        DrawRectangleLinesEx(dst, 1.0f, Color{80, 95, 120, 220});

        // Your country's name on it, so where you are reads at a glance.
        float lu = 0, lv = 0;
        if (mine && nameOf.count(mine) && m_mpLobbyMap.labelPoint(mine, lu, lv)) {
            const std::string& n = nameOf[mine];
            const int tx = (int)(dst.x + lu * dst.width) - MeasureText(n.c_str(), 14) / 2;
            const int ty = (int)(dst.y + lv * dst.height) - 7;
            DrawText(n.c_str(), tx + 1, ty + 1, 14, BLACK);
            DrawText(n.c_str(), tx, ty, 14, Color{220, 255, 230, 255});
        }
        if (mapHover) {
            std::string tip = nameOf[mapHover];
            if (mapHover == mine) tip += "  (yours)";
            else if (isTaken(mapHover)) tip += "  (" + holder[mapHover] + ")";
            const int tw = MeasureText(tip.c_str(), 16) + 16;
            const float tx = std::min(mouse.x + 14, (float)(m_screenW - tw - 4));
            DrawRectangleRounded(Rectangle{tx, mouse.y + 12, (float)tw, 26}, 0.3f, 6,
                                 Color{10, 12, 16, 235});
            DrawText(tip.c_str(), (int)tx + 8, (int)mouse.y + 17, 16,
                     isTaken(mapHover) ? Color{200, 160, 150, 255} : RAYWHITE);
            if (click && !isTaken(mapHover)) { mpPickCountry(mapHover); return; }
            if (click && isTaken(mapHover) && mapHover != mine)
                mpNote(T("Somebody already has that country."), true);
        }
    } else {
        const char* t = T("This host did not send a map. Use the list.");
        DrawText(t, (int)(area.x + area.width / 2) - MeasureText(t, 16) / 2,
                 (int)(area.y + area.height / 2), 16, Color{150, 155, 170, 255});
    }
    m_mpMapHover = mapHover;

    // ── the bottom row ──
    const float by = panel.y + panel.height - 50;
    const MpButton cancel = buttonAt(panel.x + panel.width - 160, by, 140, 34, mouse);
    drawButton(cancel, "Close", 15, Color{50, 40, 40, 230}, Color{160, 120, 120, 200});
    if (click && cancel.hovered) {
        m_mpPickingCountry = false;
        m_mpAssignTarget = 0;
        if (m_mpFocus == 10) m_mpFocus = -1;
        return;
    }
    if (hosting && m_mpAssignTarget && mine) {
        const MpButton clear = buttonAt(panel.x + panel.width - 320, by, 150, 34, mouse);
        drawButton(clear, "Take it away", 15, Color{50, 40, 40, 230}, Color{160, 120, 120, 200});
        if (click && clear.hovered) {
            const LobbyDenial d = m_netHost->lobby().assignCountry(
                m_netHost->lobby().hostPeerId(), m_mpAssignTarget, 0);
            if (d != LobbyDenial::None) mpNote(lobbyDenialText(d), true);
            else { m_netHost->broadcastLobby(); mpSaveSeats(); }
            m_mpPickingCountry = false;
            m_mpAssignTarget = 0;
            return;
        }
    }
    const std::string youAre = mine && nameOf.count(mine)
        ? std::string(T("Currently: ")) + nameOf[mine] : std::string(T("No country chosen yet."));
    DrawText(youAre.c_str(), (int)listX, (int)by + 9, 16,
             mine ? Color{160, 220, 180, 255} : Color{200, 180, 140, 255});
}

void Game::drawMpLobby(Vector2 mouse, bool click) {
    const int panelW = 620;
    int centerX = m_screenW / 2;
    // The chat runs down the right-hand side, 300 wide (drawMultiplayerMenuBody).
    // Where the screen is too narrow for both centred -- a small window, or a
    // menu theme's side panel -- the roster moves left to clear it.
    if ((m_netHost || m_netSession) && m_chatShown)
        centerX = std::max(panelW / 2 + 16, std::min(centerX, m_screenW - 24 - 300 - 16 - panelW / 2));
    int y = 120;

    const bool hosting = m_netHost != nullptr;
    const Lobby* lobby = hosting ? &m_netHost->lobby() : nullptr;

    // What to give people, and whatever the transport had to say about it.
    if (hosting) {
        const std::string code = m_netHost->code();
        if (!code.empty()) {
            // ── THE CODE IS A KEY, AND IT IS ON SCREEN FOR THE WHOLE LOBBY ──
            //
            // Anybody reading it off a stream can walk into a private game.
            // During a tournament that IS the tournament, so in stream mode it
            // is masked -- the host still has it (it is in their own clipboard
            // via the copy button, and on their own screen with the mode off),
            // the camera does not.
            const std::string shown = m_config.streamSafe ? streamsafe::maskSecret(code) : code;
            const std::string line = "Invite code:  " + shown;
            DrawText(line.c_str(), centerX - MeasureText(line.c_str(), 24) / 2, y, 24,
                     Color{200, 220, 240, 255});
            y += 32;
            // What to actually give people. The tunnel address when there is
            // one, because that is the thing that works from outside -- a host
            // reading out "port 27015" to a friend on another continent is a
            // host whose game nobody joins.
            //
            // A RELAYED HOST HAS NO ADDRESS AT ALL, and saying "Listening on
            // port 0" is worse than saying nothing: it reads as a broken
            // server rather than as the one arrangement where there is nothing
            // to forward and nothing to read out. The code is the whole invite.
            if (m_mpViaRelay) {
                // THE ONE LINK WITH NOTHING ELSE TO SHOW FOR IT. A listening
                // host proves itself by its port; a relayed one proves nothing
                // until somebody joins, and if its socket never came up the
                // service quietly reclaims the session -- leaving a host
                // reading out a code that stopped working, with no way to tell.
                const NetHost::RelayState rs = m_netHost->relayState();
                const char* line =
                    rs == NetHost::RelayState::Connected  ? "Relay: connected -- the game is reachable."
                  : rs == NetHost::RelayState::Failed     ? "Relay: NOT connected. Nobody can join."
                                                          : "Relay: connecting...";
                const Color col =
                    rs == NetHost::RelayState::Connected  ? Color{150, 195, 165, 255}
                  : rs == NetHost::RelayState::Failed     ? Color{225, 140, 130, 255}
                                                          : Color{215, 200, 140, 255};
                DrawText(line, centerX - MeasureText(line, 15) / 2, y, 15, col);
                y += 22;
                const char* how = "Players join with the code alone.";
                DrawText(how, centerX - MeasureText(how, 15) / 2, y, 15,
                         Color{150, 195, 165, 255});
                y += 22;
                const char* why = "No address to forward, and the only way in for web players.";
                DrawText(why, centerX - MeasureText(why, 14) / 2, y, 14,
                         Color{130, 140, 155, 255});
                y += 24;
            } else if (m_mpTunnel && m_mpTunnel->state() == Tunnel::State::Up) {
                // A route to this machine, and one that outlives the session.
                const std::string addr = "Address:  " +
                    (m_config.streamSafe ? streamsafe::maskSecret(m_mpTunnel->address())
                                         : m_mpTunnel->address());
                DrawText(addr.c_str(), centerX - MeasureText(addr.c_str(), 19) / 2, y, 19,
                         Color{170, 220, 180, 255});
                y += 26;
                const std::string via = std::string("via ") +
                    tunnelProviderName(m_mpTunnel->provider()) +
                    "  ·  local port " + std::to_string(m_netHost->listenPort());
                DrawText(via.c_str(), centerX - MeasureText(via.c_str(), 14) / 2, y, 14,
                         Color{130, 140, 155, 255});
                y += 24;
            } else if (m_mpTunnel && m_mpTunnel->state() == Tunnel::State::Starting) {
                const char* w = "Opening a tunnel...";
                DrawText(w, centerX - MeasureText(w, 15) / 2, y, 15,
                         Color{200, 190, 140, 255});
                y += 24;
            } else {
                const std::string port = "Listening on port " +
                                         std::to_string(m_netHost->listenPort()) +
                                         (m_mpBindAll ? " (open to your network)"
                                                      : " (this computer only)");
                DrawText(port.c_str(), centerX - MeasureText(port.c_str(), 15) / 2, y, 15,
                         Color{140, 150, 165, 255});
                y += 24;
            }
        } else {
            DrawText(T("Opening the game..."), centerX - MeasureText(T("Opening the game..."), 18) / 2,
                     y, 18, Color{170, 180, 200, 255});
            y += 30;
        }
        // Copy, and "can anyone actually get here". Both are things a host
        // otherwise has to guess at.
        {
            // As wide as the longer label needs, in this language: "Can others
            // reach me?" ran past a fixed 150 even in English.
            const int bw = std::max(150, std::max(MeasureText(T("Copy invite"), 15),
                                                  MeasureText(T("Can others reach me?"), 15)) + 24);
            const int bh = 28;
            const MpButton copy = buttonAt((float)(centerX - bw - 6), (float)y,
                                           (float)bw, (float)bh, mouse);
            drawButton(copy, T("Copy invite"), 15, Color{40, 52, 68, 230},
                       Color{120, 150, 190, 210});
            if (click && copy.hovered) {
                SetClipboardText(mpInviteText().c_str());
                mpNote(T("Invite copied -- the link, and the code behind it."));
            }

            // ── INSIDE DISCORD, A CLIPBOARD IS THE WRONG TOOL ──
            //
            // The copy button hands over a link, which is right everywhere the
            // host might paste it -- except inside an Activity, where everyone
            // who could read it is already in Discord and a link cannot put
            // them into THIS voice channel's instance anyway. Discord's own
            // invite does exactly that, so when it is available it is offered
            // instead of asked for.
            //
            // Drawn only when the SDK can actually take it: on desktop, on
            // itch.io, or in a browser tab this returns 0 and the row keeps the
            // two buttons it always had.
#ifdef __EMSCRIPTEN__
            if (EM_ASM_INT({ return window.odDiscordCanInvite ? window.odDiscordCanInvite() : 0; })) {
                const MpButton dbtn = buttonAt((float)(centerX - bw - 6), (float)(y + bh + 6),
                                               (float)(bw * 2 + 12), (float)bh, mouse);
                drawButton(dbtn, T("Invite this voice channel"), 15,
                           Color{54, 44, 84, 235}, Color{130, 120, 200, 220});
                if (click && dbtn.hovered) {
                    if (EM_ASM_INT({ return window.odDiscordInvite(); }))
                        mpNote(T("Discord is asking who to invite."));
                    else
                        mpNote(T("Discord would not open the invite."), true);
                }
            }
#endif

            const MpButton test = buttonAt((float)(centerX + 6), (float)y,
                                           (float)bw, (float)bh, mouse);
            drawButton(test, m_mpReach == MpReach::Testing ? "Checking..."
                                                           : "Can others reach me?",
                       15, Color{40, 46, 60, 230}, Color{120, 140, 170, 210},
                       m_mpReach != MpReach::Testing);
            if (click && test.hovered && m_mpReach != MpReach::Testing)
                mpBeginReachTest();
            y += bh + 6;

            // ── WHERE A HOST ACTUALLY IS WHEN THEY WANT PLAYERS ──
            //
            // Sitting in an empty lobby, with the code on screen and nobody to
            // give it to. Asking them to leave this page, find the board and
            // retype what the lobby already knows is asking most people to
            // give up instead. The listing is filled in from this lobby and
            // shown for editing, not posted behind their back.
            {
                const bool listed = !m_lfgMineId.empty();
                // A LISTING IS ITS INVITE CODE. Until the account service has
                // answered there is none, and the form the button opens can
                // never be posted -- it says "no invite code yet" and disables
                // its own Post. So the button waits with the code, which is
                // also the two or three seconds in which pressing it used to
                // read the lobby while the opener thread was still filling it.
                const bool ready = m_netHost && !m_netHost->code().empty() &&
                                   !m_config.accountIssuer.empty();
                const MpButton advertise = buttonAt((float)(centerX - bw - 6), (float)y,
                                                    (float)(bw * 2 + 12), (float)bh, mouse);
                // Both labels on one line: tools/i18n_extract.py reads the
                // literals off the drawButton call, and one pushed onto a
                // continuation line is a button that is English in every
                // language while the report says the file is done.
                drawButton(advertise, listed ? "Take my listing down" : "Find players for this game",
                           15, listed ? Color{58, 40, 40, 230} : Color{44, 62, 50, 230},
                           listed ? Color{190, 130, 130, 210} : Color{130, 190, 140, 210},
                           ready || listed);
                if (click && advertise.hovered && (ready || listed)) {
                    if (listed) {
                        lfgCloseMine();
                    } else if (!AccountClient::get().account().valid()) {
                        mpNote(T("Sign in first -- a listing is posted under your nickname."), true);
                    } else {
                        lfgDraftFromLobby();
                        // Remembered, so posting puts the host back in their
                        // own lobby rather than on the board: the lobby is
                        // where the chat is and where the game is started
                        // from, and there was no way back to it.
                        m_lfgPostFromLobby = true;
                        m_mpPage = MpPage::Post;
                        m_mpFocus = -1;
                    }
                }
                y += bh + 6;
            }

            if (!m_mpReachNote.empty()) {
                const Color c = m_mpReach == MpReach::Reachable ? Color{150, 210, 170, 255}
                              : m_mpReach == MpReach::Testing   ? Color{200, 200, 150, 255}
                                                                : Color{225, 175, 140, 255};
                y = drawWrapped(m_mpReachNote, centerX - panelW / 2, y, panelW, 14, c) + 4;
            }
        }

        const std::string note = m_netHost->listenNote();
        if (!note.empty()) {
            y = drawWrapped(note, centerX - panelW / 2, y, panelW, 15,
                            Color{235, 200, 140, 255}) + 6;
        }
    } else if (m_netSession) {
        const char* words = phaseWords(m_netSession->phase());
        std::string line = words;
        if (m_netSession->phase() == NetSession::Phase::Connecting &&
            m_netSession->addressCount() > 1) {
            line += "  (" + std::to_string(m_netSession->addressAttempt()) + " of " +
                    std::to_string(m_netSession->addressCount()) + ")";
        }
        DrawText(line.c_str(), centerX - MeasureText(line.c_str(), 20) / 2, y, 20,
                 Color{190, 200, 215, 255});
        y += 34;
        // The game's own Tor connecting can take a minute; say so rather than
        // sit on "Connecting..." with nothing moving.
        const std::string tor = torclient::status();
        if (!tor.empty()) {
            DrawText(tor.c_str(), centerX - MeasureText(tor.c_str(), 16) / 2, y, 16,
                     Color{180, 160, 215, 255});
            y += 26;
        }

        const NetWelcome& w = m_netSession->welcome();
        if (!w.sessionName.empty()) {
            DrawText(w.sessionName.c_str(),
                     centerX - MeasureText(w.sessionName.c_str(), 22) / 2, y, 22, RAYWHITE);
            y += 30;
            // Who is hosting: always declared, so "chose not to be named" and
            // "would not answer" look different here.
            const bool official =
                badgeIssuerIsOfficial(w.host.issuer, AccountClient::get().issuer());
            const std::string host = w.host.name.empty()
                ? std::string("Hosted by someone who chose not to be named")
                : "Hosted by " + w.host.name;
            DrawText(host.c_str(), centerX - MeasureText(host.c_str(), 15) / 2, y, 15,
                     w.host.name.empty() ? Color{150, 155, 170, 255}
                                         : peerNameColor(w.host.badges, official));
            y += 22;

            // A server using someone else's account service is a decision the
            // player should see, not a detail. Badges from it mean nothing.
            if (!official && !w.host.issuer.empty()) {
                const std::string warn =
                    "Accounts here come from " + w.host.issuer + ", not the usual service";
                DrawText(warn.c_str(), centerX - MeasureText(warn.c_str(), 14) / 2, y, 14,
                         Color{225, 185, 130, 255});
                y += 20;
            }
            y += 6;
        }
    }

    y += 10;

    // Two tabs: who is here, and which countries are played by whom.
    const int tabW = 140;
    const MpButton peopleTab = buttonAt((float)(centerX - tabW - 4), (float)y,
                                        (float)tabW, 34.0f, mouse);
    drawButton(peopleTab, T("People"), 17,
               m_mpPlayersTab ? Color{28, 30, 38, 210} : Color{44, 54, 70, 230},
               Color{100, 120, 150, 200});
    if (click && peopleTab.hovered) m_mpPlayersTab = false;

    const MpButton countriesTab = buttonAt((float)(centerX + 4), (float)y,
                                           (float)tabW, 34.0f, mouse);
    drawButton(countriesTab, T("Players"), 17,
               m_mpPlayersTab ? Color{44, 54, 70, 230} : Color{28, 30, 38, 210},
               Color{100, 120, 150, 200});
    if (click && countriesTab.hovered) m_mpPlayersTab = true;
    y += 46;

    const std::vector<NetPeer> roster = hosting ? m_netHost->lobby().roster()
                                  : m_netSession ? m_netSession->roster()
                                                 : std::vector<NetPeer>{};

    if (roster.empty()) {
        DrawText(T("Nobody else here yet."), centerX - MeasureText(T("Nobody else here yet."), 17) / 2,
                 y + 10, 17, Color{130, 135, 150, 255});
        y += 44;
    } else {
        // Scrolled rather than run off the bottom of the screen: eight seats is
        // an ordinary game and thirty-two is allowed, and the buttons below
        // must stay reachable in both.
        const int total = (int)roster.size();
        const int visibleRows = std::min(total, 6);
        m_mpRosterScroll = std::clamp(m_mpRosterScroll, 0,
                                      std::max(0, total - visibleRows));
        const Rectangle listArea{(float)(centerX - panelW / 2), (float)y,
                                 (float)panelW, (float)(visibleRows * 44)};
        if (CheckCollisionPointRec(mouse, listArea)) {
            const float wheel = odScrollWheel(listArea);
            if (wheel != 0.0f) m_mpRosterScroll -= (int)wheel;
            m_mpRosterScroll = std::clamp(m_mpRosterScroll, 0,
                                          std::max(0, total - visibleRows));
        }

        for (int ri = 0; ri < visibleRows && m_mpRosterScroll + ri < total; ri++) {
            const NetPeer& p = roster[(size_t)(m_mpRosterScroll + ri)];
            const Rectangle row{(float)(centerX - panelW / 2), (float)y, (float)panelW, 38.0f};
            DrawRectangleRounded(row, 0.12f, 8, Color{24, 26, 34, 190});
            DrawText(p.name.c_str(), (int)row.x + 14, (int)row.y + 10, 18,
                     peerNameColor(p.badges, p.officialIssuer));
            // What they hold, beside who they are, on the People tab too: the
            // question a lobby is asked most is "who is France".
            if (!m_mpPlayersTab && p.countryId != 0) {
                std::string cname;
                if (hosting) {
                    if (const Country* c = m_countries.getCountry((int)p.countryId)) cname = c->name;
                } else if (m_netSession) {
                    for (const auto& e : m_netSession->countries())
                        if (e.id == p.countryId) { cname = e.name; break; }
                }
                if (!cname.empty()) {
                    int cfs = 14;
                    const std::string fit = odText::fitToWidth(cname, 190, cfs, 10);
                    DrawText(fit.c_str(), (int)row.x + 24 + MeasureText(p.name.c_str(), 18),
                             (int)row.y + 12, cfs, Color{150, 200, 170, 255});
                }
            }

            int rightX = (int)(row.x + row.width) - 14;
            if (!m_mpPlayersTab) {
                if (!p.connected) {
                    // A seat held from a previous session has never had a
                    // connection this time, so its peer id is still 0. Saying
                    // "disconnected" about somebody who simply has not opened
                    // the game yet would misdescribe them.
                    const bool heldOver = p.peerId == 0;

                    // Only the host may give a seat up, only in the lobby, and
                    // only for somebody who is not here. Doing it mid-game
                    // would hand away a country the AI is currently playing.
                    if (hosting && m_netHost && lobby &&
                        lobby->state() == NetSessionState::Lobby && !p.psid.empty()) {
                        const MpButton rel = buttonAt((float)(rightX - 84),
                                                      (float)(row.y + 6), 84.0f, 26.0f,
                                                      mouse);
                        drawButton(rel, T("Release seat"), 13, Color{46, 36, 36, 230},
                                   Color{150, 105, 105, 200});
                        if (click && rel.hovered) {
                            if (m_netHost->lobby().releaseSeat(p.psid)) {
                                m_netHost->broadcastLobby();
                                // Written through, or the seat returns on the
                                // next resume and the host has to do it again.
                                mpSaveSeats();
                                mpNote(std::string("Released ") +
                                       (p.name.empty() ? "that seat" : p.name) +
                                       "'s seat. Their country is free and somebody "
                                       "else can take it.");
                            }
                            // `roster` is a snapshot, so finishing the loop is
                            // safe -- but one release per click is the honest
                            // reading of one press.
                            break;
                        }
                        rightX -= 96;
                    }

                    const char* conn = heldOver ? "seat held" : "disconnected";
                    rightX -= MeasureText(conn, 14);
                    DrawText(conn, rightX, (int)row.y + 12, 14,
                             heldOver ? Color{190, 175, 130, 255}
                                      : Color{200, 140, 130, 255});
                    rightX -= 12;
                } else if (hosting && m_netHost && lobby && p.peerId != lobby->hostPeerId() &&
                           lobby->state() == NetSessionState::Lobby) {
                    // ── THE HOST SEATS PEOPLE ──
                    //
                    // "I assign them" was a setting with no way to assign: the
                    // lobby rule existed and nothing called it, so a host who
                    // chose it left every player stuck on "only the host can do
                    // that". This opens the same picker, choosing for them --
                    // a spectator included, which is how a watcher becomes a
                    // player.
                    const MpButton seat = buttonAt((float)(rightX - 92), (float)(row.y + 6),
                                                   92.0f, 26.0f, mouse);
                    drawButton(seat, p.countryId ? T("Change...") : T("Give country"), 13,
                               Color{36, 46, 60, 230}, Color{110, 140, 180, 200});
                    if (click && seat.hovered) {
                        m_mpPickingCountry = true;
                        m_mpAssignTarget = p.peerId;
                        m_mpCountryScroll = 0;
                        m_mpCountrySearch.clear();
                        m_mpFocus = 10;
                    }
                    rightX -= 104;
                    if (p.spectator) {
                        DrawText("spectating", rightX - MeasureText("spectating", 14),
                                 (int)row.y + 12, 14, Color{160, 170, 190, 255});
                        rightX -= MeasureText("spectating", 14) + 12;
                    }
                }
            } else {
                // Which country, and whether a person or the AI is playing it.
                // A disconnected player's country is played by the AI, which is
                // the thing everyone else in the game actually needs to know.
                const std::string who = p.spectator ? std::string("spectating")
                    : p.countryId == 0 ? std::string("no country yet")
                    : (p.connected ? "played by " + p.name : "AI is standing in");
                rightX -= MeasureText(who.c_str(), 14);
                DrawText(who.c_str(), rightX, (int)row.y + 12, 14,
                         p.connected ? Color{150, 200, 165, 255} : Color{200, 175, 130, 255});
                rightX -= 12;
            }
            drawBadgeTags(p.badges, p.officialIssuer, rightX, (int)row.y + 13);
            y += 44;
        }
        if (total > visibleRows) {
            const std::string more =
                std::to_string(m_mpRosterScroll + 1) + "-" +
                std::to_string(std::min(total, m_mpRosterScroll + visibleRows)) +
                " of " + std::to_string(total) + "   (scroll)";
            DrawText(more.c_str(), centerX - panelW / 2, y, 12,
                     Color{130, 140, 155, 255});
            y += 16;
        }
    }

    // ---- voice, if the host offers it ---------------------------------------
    if (!m_mpVoiceLink.empty()) {
        y += 6;
        const std::string label = std::string(T("Join voice chat")) + "  (" +
                                  netVoiceLinkHost(m_mpVoiceLink) + ")";
        const MpButton v = buttonAt((float)(centerX - panelW / 2), (float)y, 300.0f, 30.0f, mouse);
        drawButton(v, label.c_str(), 14, Color{40, 38, 66, 230}, Color{140, 130, 200, 210});
        DrawText(T("opens in your browser; not part of the game"),
                 centerX - panelW / 2 + 312, y + 9, 13, Color{130, 138, 152, 255});
        if (click && v.hovered) odlink::open(m_mpVoiceLink);
        y += 36;
    }

    // ---- pick a country -----------------------------------------------------
    //
    // The list comes from the host: a joining client has not loaded the map and
    // cannot know what this world contains. The host reads its own world.
    y += 8;
    std::vector<std::pair<uint16_t, std::string>> choices;
    if (hosting) {
        for (int cid : m_playableCountryIds) {
            const Country* c = m_countries.getCountry(cid);
            choices.emplace_back((uint16_t)cid, c ? c->name : std::to_string(cid));
        }
    } else if (m_netSession) {
        for (const auto& e : m_netSession->countries()) choices.emplace_back(e.id, e.name);
    }

    uint16_t myCountry = 0;
    const uint16_t myPeer = hosting ? m_netHost->lobby().hostPeerId()
                        : m_netSession ? m_netSession->welcome().peerId : 0;
    for (const NetPeer& p : roster) if (p.peerId == myPeer) myCountry = p.countryId;

    if (!choices.empty()) {
        // Which countries are already spoken for. A picker that lets you choose
        // a taken country only to be refused is a picker that looks broken.
        std::string mine = "not chosen yet";
        for (const auto& c : choices) if (c.first == myCountry) mine = c.second;
        const std::string label = T("Your country:  ") + mine;
        DrawText(label.c_str(), centerX - panelW / 2, y, 16,
                 myCountry ? Color{170, 210, 180, 255} : Color{200, 180, 140, 255});
        y += 24;

        // Which countries are already spoken for. A picker that lets you choose
        // a taken country only to be refused is a picker that looks broken.
        std::vector<uint16_t> taken;
        for (const NetPeer& p : roster)
            if (p.countryId != 0 && p.peerId != myPeer) taken.push_back(p.countryId);
        auto isTaken = [&](uint16_t id) {
            return std::find(taken.begin(), taken.end(), id) != taken.end();
        };
        const bool spectating = !hosting && m_netSession && m_netSession->spectating();
        const bool hostAssigns = hosting
            ? m_netHost->lobby().settings().assignment == NetAssignment::HostAssigns
            : (m_netSession && m_netSession->assignment() == NetAssignment::HostAssigns);
        (void)isTaken;

        if (spectating) {
            DrawText(T("You are watching this game. The host can seat you in a country."),
                     centerX - panelW / 2, y + 8, 15, Color{170, 180, 200, 255});
            y += 40;
        } else if (hostAssigns && !hosting) {
            DrawText(T("The host assigns countries in this game."),
                     centerX - panelW / 2, y + 8, 15, Color{170, 180, 200, 255});
            y += 40;
        } else {
            const MpButton pick = buttonAt((float)(centerX - panelW / 2), (float)y,
                                           220.0f, 32.0f, mouse);
            drawButton(pick, myCountry == 0 ? "Choose a country" : "Change country",
                       15, Color{40, 52, 68, 230}, Color{120, 150, 190, 210});
            if (click && pick.hovered) {
                m_mpPickingCountry = true;
                m_mpAssignTarget = 0;
                m_mpCountryScroll = 0;
                m_mpCountrySearch.clear();
                m_mpFocus = 10;
            }
            const bool haveMap = !m_mpLobbyMap.empty();
            DrawText(haveMap ? T("search by name, or click it on the map")
                             : T("search the list by name"),
                     (int)(centerX - panelW / 2) + 232, y + 9, 14,
                     Color{140, 150, 165, 255});
            y += 40;
        }
    }

    // ---- what the host can still change, with people already sitting here ----
    //
    // These were setup-only, which made every reconsideration cost a closed
    // lobby and a re-sent invite. Nothing here can be changed once the game is
    // running -- `live` is false then -- because moving the goalposts mid-turn
    // is a different thing entirely.
    if (hosting && m_netHost && lobby) {
        const int sx = centerX - panelW / 2;
        DrawText(T("Settings"), sx, y, 15, Color{160, 170, 190, 255});
        y += 20;

        const bool inLobby = lobby->state() == NetSessionState::Lobby;

        // Turn length, as a box rather than a cycle: on a live campaign the
        // useful values are hours and days, which no sane list would enumerate.
        DrawText(T("Turn seconds (0 = no limit)"), sx, y + 8, 14,
                 Color{175, 182, 196, 255});
        const Rectangle tf{(float)(sx + 230), (float)y, 90.0f, 30.0f};
        drawField(tf.x, tf.y, tf.width, tf.height, m_mpTurnField, "0", m_mpFocus == 4);
        if (click && CheckCollisionPointRec(mouse, tf)) m_mpFocus = 4;
        y += 38;

        auto toggle = [&](const char* label, bool on, int px, int py) {
            const MpButton b = buttonAt((float)px, (float)py, 24.0f, 24.0f, mouse);
            DrawRectangleRounded(b.rect, 0.2f, 6,
                                 on ? Color{80, 130, 90, 240} : Color{30, 32, 40, 230});
            DrawRectangleRoundedLines(b.rect, 0.2f, 6, Color{150, 160, 175, 200});
            if (on) DrawText("x", (int)b.rect.x + 8, (int)b.rect.y + 3, 17, WHITE);
            DrawText(label, (int)b.rect.x + 32, (int)b.rect.y + 4, 14,
                     Color{200, 205, 215, 255});
            return click && b.hovered;
        };

        // Public listing is deliberately NOT here. It is arranged with the
        // account service when hosting begins, and a toggle that quietly did
        // nothing until the next session would be worse than no toggle. It
        // stays on the host screen, where it is true.
        bool changed = false;
        if (toggle(m_mpLateJoin == 0 ? "Latecomers refused" : "Latecomers may watch",
                   m_mpLateJoin != 0, sx, y)) {
            m_mpLateJoin = m_mpLateJoin == 0 ? 1 : 0;
            changed = true;
        }
        if (toggle(m_mpAbsent == 0 ? "Absent: AI plays them"
                                   : "Absent: their country idles",
                   m_mpAbsent == 0, sx + 250, y)) {
            m_mpAbsent = m_mpAbsent == 0 ? 1 : 0;
            changed = true;
        }
        y += 34;

        // Seats. Lowering below the people already here would be a promise the
        // lobby cannot keep, so it stops at the current count.
        if (inLobby) {
            const int seated = (int)roster.size();
            DrawText(("Seats: " + std::to_string(m_mpMaxPlayers)).c_str(), sx, y + 8,
                     15, RAYWHITE);
            const MpButton fewer = buttonAt((float)(sx + 110), (float)y, 30.0f, 30.0f, mouse);
            drawButton(fewer, T("-"), 17, Color{34, 36, 44, 220}, Color{90, 95, 110, 190},
                       m_mpMaxPlayers > std::max(2, seated));
            if (click && fewer.hovered && m_mpMaxPlayers > std::max(2, seated)) {
                m_mpMaxPlayers--;
                changed = true;
            }
            const MpButton more = buttonAt((float)(sx + 146), (float)y, 30.0f, 30.0f, mouse);
            drawButton(more, T("+"), 17, Color{34, 36, 44, 220}, Color{90, 95, 110, 190},
                       m_mpMaxPlayers < 32);
            if (click && more.hovered && m_mpMaxPlayers < 32) {
                m_mpMaxPlayers++;
                changed = true;
            }
            y += 38;
        }

        if (changed) {
            // Push it into the lobby and tell everyone, so what players see is
            // what the host just chose rather than what they joined under.
            LobbySettings ls = lobby->settings();
            ls.maxPlayers = (uint8_t)m_mpMaxPlayers;
            ls.lateJoin = m_mpLateJoin == 0 ? NetLateJoin::Refuse : NetLateJoin::Spectate;
            ls.absent   = m_mpAbsent == 0 ? NetAbsent::Ai : NetAbsent::Idle;
            m_netHost->lobby().configure(ls);
            m_netHost->broadcastLobby();
        }
    }

    y += 12;
    const int btnW = 200, btnH = 48, gap = 16;

    if (hosting) {
        const MpButton start = buttonAt((float)(centerX - btnW - gap / 2), (float)y,
                                        (float)btnW, (float)btnH, mouse);
        const bool live = m_netHost->phase() == NetHost::Phase::Live;
        const bool anyChoosing = !m_netHost->lobby().stillChoosing().empty();
        drawButton(start,
                   (m_mpConfirmStart && anyChoosing) ? "Start without them"
                                                     : "Start game",
                   19,
                   (m_mpConfirmStart && anyChoosing) ? Color{62, 52, 34, 235}
                                                     : Color{40, 60, 48, 230},
                   (m_mpConfirmStart && anyChoosing) ? Color{190, 160, 110, 220}
                                                     : Color{130, 190, 140, 210},
                   live);
        // Somebody still choosing is not a reason the host cannot start -- it
        // is a reason to be told who, and to have to mean it. Said once, then
        // the second press goes through.
        const std::vector<std::string> choosing = m_netHost->lobby().stillChoosing();
        if (choosing.empty()) m_mpConfirmStart = false;
        if (m_mpConfirmStart && !choosing.empty()) {
            std::string names;
            for (size_t i = 0; i < choosing.size() && i < 5; i++)
                names += (i ? ", " : "") + choosing[i];
            if (choosing.size() > 5) names += ", ...";
            const std::string warn =
                "Still choosing: " + names + ".  Starting now makes them "
                "spectators -- they keep watching and can take a country later "
                "if latecomers are allowed, but they will not play this turn.";
            const int wrapW = panelW - 20;
            const float wh = (float)measureWrapped(warn, wrapW, 13) + 18.0f;
            const Rectangle wb{(float)(centerX - panelW / 2), (float)(y - wh - 10),
                               (float)panelW, wh};
            DrawRectangleRounded(wb, 0.06f, 8, Color{44, 36, 26, 228});
            DrawRectangleRoundedLines(wb, 0.06f, 8, Color{175, 145, 95, 200});
            drawWrapped(warn, centerX - panelW / 2 + 10, (int)wb.y + 9, wrapW, 13,
                        Color{225, 205, 170, 255});
        }
        if (click && start.hovered && live) {
            const bool force = m_mpConfirmStart;
            if (!choosing.empty() && !force) {
                m_mpConfirmStart = true;   // say who first
                return;
            }
            m_mpConfirmStart = false;
            std::string why;
            if (!mpHostStartGame(force, why)) mpNote(why, true);
        }
    }

    const MpButton leave = buttonAt((float)(hosting ? centerX + gap / 2 : centerX - btnW / 2),
                                    (float)y, (float)btnW, (float)btnH, mouse);
    drawButton(leave, hosting ? "Close game" : "Leave", 19,
               Color{50, 34, 34, 230}, Color{170, 110, 110, 200});
    if (click && leave.hovered) {
        // RETURN, do not fall through. mpLeave() deletes the host, which
        // invalidates BOTH `m_netHost` and `lobby` -- and `hosting` was read
        // once at the top of this function, so it still says true. Everything
        // below this point would be reading a freed object through a stale
        // pointer, which is exactly what it did.
        mpLeave();
        return;
    }

    if (hosting && m_netHost && lobby && m_netHost->unauthenticatedCount() > 0) {
        const std::string s = std::to_string(m_netHost->unauthenticatedCount()) +
                              " connecting...";
        DrawText(s.c_str(), centerX - MeasureText(s.c_str(), 14) / 2, y + btnH + 10, 14,
                 Color{130, 135, 150, 255});
    }
}

// ---------------------------------------------------- the lobby -> game bridge --
//
// The world is loaded asynchronously and the loader is shared with
// singleplayer, so each of these sets up state, kicks off a load, and is
// resumed by mpOnWorldLoaded() when the loader reaches LOAD_FINALIZE.

bool Game::mpResolveMap(const std::string& id, std::string& pathOut, std::string& nameOut) {
    // A map travels as an ID, never a path: the host's directory layout means
    // nothing on anyone else's machine, and a path from the network is a path
    // someone else chose.
    if (m_mapEntries.empty()) loadMapEntries();
    for (const MapEntry& e : m_mapEntries) {
        if (e.id != id) continue;
        pathOut = e.directory + e.filename;
        nameOut = e.name.empty() ? e.id : e.name;
        return true;
    }
    return false;
}

void Game::mpPublishCountries() {
    if (!m_netHost) return;

    NetCountryList list;
    list.countries.reserve(m_playableCountryIds.size());
    for (int cid : m_playableCountryIds) {
        const Country* c = m_countries.getCountry(cid);
        NetCountryList::Entry e;
        e.id = (uint16_t)cid;
        e.name = c ? c->name : std::to_string(cid);
        list.countries.push_back(std::move(e));
    }
    m_netHost->setCountries(list);

    // And a map to pick them from. Built from THIS world, so a resumed
    // campaign shows today's borders, not the scenario's. See LobbyMap.h.
    m_mpLobbyMap = mpBuildLobbyMap();
    m_mpLobbyMapDirty = true;
    if (!m_mpLobbyMap.empty()) m_netHost->setLobbyMap(m_mpLobbyMap.encode());
}

LobbyMap Game::mpBuildLobbyMap() const {
    const int iw = m_provinces.getWidth(), ih = m_provinces.getHeight();
    if (!m_provinces.hasPixels() || iw <= 0 || ih <= 0) return {};
    std::unordered_set<int> playable(m_playableCountryIds.begin(), m_playableCountryIds.end());
    // 512 across is enough to click a small country and small enough to send:
    // tens of kilobytes once run-length encoded.
    const uint16_t w = 512;
    const uint16_t h = (uint16_t)std::clamp((int)(512LL * ih / iw), 64,
                                            (int)LobbyMap::kMaxHeight);
    return LobbyMap::build(w, h,
        [&](float u, float v) -> uint16_t {
            const int x = std::min(iw - 1, (int)(u * iw));
            const int y = std::min(ih - 1, (int)(v * ih));
            const int pid = m_provinces.idAt(x, y);
            if (pid <= 0 || (size_t)pid >= m_provinceCountryLookup.size()) return 0;
            const int cid = m_provinceCountryLookup[(size_t)pid];
            // Land nobody can take is drawn, but as nobody's: grey, unclickable.
            if (cid <= 0 || cid > 0xFFFF) return 0;
            return playable.count(cid) ? (uint16_t)cid : (uint16_t)0xFFFE;
        },
        [&](uint16_t id) -> uint32_t {
            if (id == 0xFFFE) return 0x5A5A5Au;
            const Country* c = m_countries.getCountry(id);
            if (!c) return 0x808080u;
            return ((uint32_t)c->color.r << 16) | ((uint32_t)c->color.g << 8) | c->color.b;
        });
}

void Game::mpHostWorldReady() {
    // The post as it stood when this host last stopped, over the older copy
    // state.json had. Nothing when the world is new.
    mpLoadMail();
    // The world is open so the lobby can offer real countries. Back to the
    // lobby rather than into the game: nobody has joined yet.
    mpPublishCountries();

    // Whoever was playing before gets their country held for them. This is
    // not a second way to join: reserveSeat leaves a member that admit()
    // recognises by psid, so returning after a week and returning after a
    // dropped packet are the same path through the same code.
    int held = 0;
    HostBook book;
    const bool haveBook = m_netHost && HostBook::load(m_currentSavePath, book);
    if (haveBook) {
        // Before any seat is held: somebody barred is not somebody whose
        // seat should be waiting for them.
        for (const std::string& psid : book.bans) m_netHost->lobby().ban(psid);
        for (const SeatRecord& seat : book.seats) {
            if (m_netHost->lobby().reserveSeat(seat.psid, seat.name, seat.countryId,
                                               seat.awayIdle))
                held++;
        }
        if (held) m_netHost->broadcastLobby();

        // The turn that was open when the host stopped: its deadline and the
        // orders already in. Only if it is still the NEXT turn of this world --
        // a book from a save that has since moved on describes another turn.
        const uint32_t next = (uint32_t)m_turnNumber + 1;
        if (book.campaign.openTurn == next) {
            m_mpResumeTurn = next;
            m_mpResumeDeadlineMs = book.campaign.turnDeadlineMs;
        }
        auto orders = std::make_unique<PendingOrdersBook>();
        if (PendingOrdersBook::load(m_currentSavePath, *orders) && orders->turn == next)
            m_mpResumeOrders = std::move(orders);
    }

    // ── A CAMPAIGN STOPPED MID-GAME GOES BACK INTO THE GAME ──
    //
    // A host at the keyboard presses Start again and that is fine. A server
    // with nobody at it would sit in a lobby nobody can start -- every seat is
    // held for somebody who is not connected yet -- so it resumes the game
    // itself, and players arriving are dropped straight back into their
    // country with the world sent to them.
    if (haveBook && book.campaign.inGame && m_mpDedicated && m_netHost) {
        std::string why;
        if (mpHostStartGame(/*force=*/true, why)) {
            mpNote("Resumed the campaign at turn " + std::to_string(m_turnNumber + 1) + ".");
            return;
        }
        mpNote("Could not resume the game: " + why, true);
    }

    m_currentScreen = SCREEN_MULTIPLAYER;
    m_mpPage = MpPage::Lobby;
    if (held) {
        mpNote(std::to_string(held) + " seat(s) are being held for players from "
               "last time. They keep their country when they rejoin.");
    } else {
        mpNote(T("World loaded. Share the code and start when everyone is ready."));
    }
}

bool Game::mpHostStartGame(bool force, std::string& why) {
    if (!m_netHost || !m_netHost->startGame(why, force)) return false;
    // Everyone gets the world before the host disappears into it. The
    // dedicated server's start used to skip this, so everybody connected at
    // the moment of the start sat on an empty map waiting for a world nothing
    // was going to send.
    // A fog world has no shared snapshot: each seat is sent its own.
    m_fogMirrors.clear();
    const std::vector<uint8_t>& snapshot = m_fogOfWar ? m_mpSnapshotCache : mpSnapshotForJoiner();
    for (const NetPeer& p : m_netHost->lobby().roster()) {
        if (p.peerId == m_netHost->lobby().hostPeerId() || !p.connected || p.peerId == 0)
            continue;
        const bool sent = m_fogOfWar ? fogSendSnapshot(p.peerId, p.countryId)
                                     : m_netHost->sendSnapshot(p.peerId, (uint32_t)m_turnNumber, snapshot);
        if (sent) {
            mpSendTurnStateTo(p.peerId);
            mpSendMailHistory(p.peerId);
        }
    }
    uint16_t mine = 0;
    for (const NetPeer& p : m_netHost->lobby().roster())
        if (p.peerId == m_netHost->lobby().hostPeerId()) mine = p.countryId;
    if (!m_headless) mpEnterGame(mine);
    mpSaveSeats();
    return true;
}

void Game::mpOnWorldLoaded() {
    const MpLoad purpose = m_mpLoad;
    m_mpLoad = MpLoad::None;

    // A long-form game this machine JOINED, reopened. The store details and the
    // order key came over a connection that is not there any more, so they are
    // read back from beside the save -- which is what makes submitting a turn
    // and collecting the ones played meanwhile possible with the host away.
    if (purpose != MpLoad::HostOpen && !m_currentSavePath.empty()) {
        if (mpLoadJoinedSession(m_currentSavePath)) {
            m_mpWaitingForTurn = true;   // so the first poll asks for the next turn
            mpNote("This is a long-form game. Checking the turn store for "
                   "anything played while you were away...");
        }
    }

    if (purpose == MpLoad::HostOpen) {
        mpHostWorldReady();
        return;
    }

    if (purpose == MpLoad::JoinApply) {
        // The map is loaded; now move it to where the host's world actually is.
        NetWorldSnapshot snap;
        std::string joinState;
        if (NetWorldSnapshot::decode(m_mpPendingSnapshot.data(),
                                     m_mpPendingSnapshot.size(), snap)) {
            // The map is loaded at its starting state. Replaying the host's
            // turns moves it to now -- the same operation a save load performs,
            // through the same function, because a delta means the same thing
            // whether it came off disk or off a socket.
            // A fog world says so in its state. Known BEFORE the replay, so
            // what this seat has seen is rebuilt turn by turn the way the host
            // built it -- the same recompute on the same world, so the same
            // memory -- rather than starting the joiner with no history.
            bool fogWorld = false;
            if (!snap.stateJson.empty()) {
                try {
                    const auto sj = nlohmann::json::parse(snap.stateJson);
                    fogWorld = sj.value("fogOfWar", false);
                } catch (...) {}
            }
            if (fogWorld) {
                m_fogOfWar = true;
                fogBeginWorld();
            }
            int applied = 0;
            for (const NetTurnDelta& t : snap.turns) {
                TurnDelta delta;
                if (!SaveManager::unpackTurn(t.packed.data(), t.packed.size(), delta)) {
                    mpNote(T("That server sent a turn this build could not read."), true);
                    break;
                }
                applyTurnDelta(delta, false);   // the host's sliders are not ours
                if (fogWorld) {
                    m_turnNumber = (int)t.turn;
                    recomputeFog();
                }
                applied++;
            }
            // Province owners have moved, so the pixel ownership and border
            // gradient are stale until rebuilt.
            if (applied) {
                synthesizeMissingRebels();
                rebuildOwnershipPixels();
            }
            if (!snap.stateJson.empty()) loadStateJson(snap.stateJson);
            m_turnNumber = (int)snap.turnNumber;
            joinState = snap.stateJson;
            // A fog seat's snapshot carries what it has seen; it had no turns
            // to rebuild that from.
            if (fogWorld) fogTakeSeatMemory(snap.stateJson);
            reloadBorders();
        }
        m_mpPendingSnapshot.clear();
        mpEnterGame(m_mpMyCountry);
        // Our own country's budgets and research as the host has them. Until
        // this, the sliders read whatever this install last played -- and the
        // first orders sent would have handed those to the host.
        if (!joinState.empty()) {
            const nlohmann::json st = nlohmann::json::parse(joinState, nullptr, false);
            if (st.is_object()) {
                try { mpMirrorOwnCountryRows(st); } catch (const std::exception&) {}
            }
        }
        // Turns that arrived while all that was loading. They were held rather
        // than applied to the world being replaced; now there is one to apply
        // them to, and mpApplyDelta drops the ones this world already has.
        mpDrainQueuedDeltas();
        // What the snapshot cannot say -- the rebel states -- and anything that
        // came for a turn the queue has just reached.
        mpApplyHeldTurnState();
        return;
    }
}

void Game::mpRefreshSessionInfo() {
    if (!m_netHost) return;
    NetSessionInfo info;
    if (netVoiceLinkValid(m_mpVoiceLink)) info.voiceLink = m_mpVoiceLink;
    info.llmAnswers = m_llmAvailable;
    info.mailPolicy = (uint8_t)std::clamp(m_config.mailPolicy, 0, 3);
    // m_newWorldFog too: the lobby opens while the world is still loading,
    // and a joiner let in during that second would be let in for good.
    info.fogOfWar = m_fogOfWar || m_newWorldFog;
    // A fog world is refused to a build that would draw it without fog.
    m_netHost->setRequireFogCap(info.fogOfWar);
    const std::string seen = info.voiceLink + "\x1f" + (info.llmAnswers ? "1" : "0") +
                             std::to_string(info.mailPolicy) + (info.fogOfWar ? "f" : "");
    if (seen == m_mpSessionInfoSent) return;
    m_mpSessionInfoSent = seen;
    m_netHost->setSessionInfo(info);
    m_mpVoiceLinkSent = m_mpVoiceLink;
}

const std::vector<uint8_t>& Game::mpSnapshotForJoiner() {
    // Rebuilt when the world has moved on, and not otherwise: several people
    // arriving between two turns are sent the same bytes.
    if (m_mpSnapshotTurn != m_turnNumber || m_mpSnapshotCache.empty()) {
        m_mpSnapshotCache = mpBuildSnapshot();
        m_mpSnapshotTurn = m_turnNumber;
    }
    return m_mpSnapshotCache;
}

std::vector<uint8_t> Game::mpBuildSnapshot() {
    NetWorldSnapshot snap;
    snap.mapName = m_mpMapId;
    snap.turnNumber = (uint32_t)m_turnNumber;
    snap.stateJson = saveStateJson();
    // ── NO MAIL IN THE SNAPSHOT ──
    // One snapshot is cached and sent to every joiner, and saveStateJson holds
    // every country's letters -- so a joiner could read everybody's post.
    // Each player is sent their own country's instead (mpSendMailHistory).
    if (!snap.stateJson.empty()) {
        try {
            nlohmann::json j = nlohmann::json::parse(snap.stateJson);
            // Nor anybody's unanswered diplomacy, for the same reason: what a
            // seat has been asked is between it and whoever asked.
            const bool cut = j.erase("mail") + j.erase("mpInbox") > 0;
            if (cut) snap.stateJson = j.dump();
        } catch (...) {}
    }

    // Every turn played so far, so a joiner can be brought to now rather than
    // to the start. A game that has not begun has none, and the map's own
    // initial state is already right.
    if (!m_currentSavePath.empty()) {
        // ONE OPEN, not one per turn. SaveManager::readTurn opens the archive
        // and sorts its whole central directory every call, so a long game
        // spent that once per turn played -- on the frame thread, with nothing
        // pumping the sockets meanwhile.
        SaveReader reader(m_currentSavePath);
        for (int t = 1; reader.ok() && t <= m_turnNumber; t++) {
            TurnDelta delta = reader.readTurn(t);
            std::vector<uint8_t> packed = SaveManager::packTurn(delta);
            if (packed.empty()) continue;
            snap.turns.push_back(NetTurnDelta{(uint32_t)t, std::move(packed)});
        }
    }
    return snap.encode();
}

std::vector<uint8_t> Game::mpTurnStatePayload() {
    // Never in a fog world: this is everybody's state, and fog seats are each
    // sent only what they can see.
    if (m_fogOfWar) return {};
    nlohmann::json state = nlohmann::json::parse(saveStateJson(), nullptr, false);
    if (state.is_discarded() || !state.is_object()) return {};
    // ── WHAT IS LEFT OUT, AND WHY ──
    // mail: private, sent to each player separately. pending*, claimsPending*,
    // withdraws: orders for the turn now open -- a client cleared its own when
    // the delta landed, and the loader APPENDS these, so sending them would
    // stack a copy onto the client every turn. loadedWith: also appended.
    // simRng, turnNumber, fogOfWar: the host's, or already known.
    for (auto it = state.begin(); it != state.end();) {
        const std::string& k = it.key();
        // mpInbox: every seat's unanswered requests; each seat is sent its
        // own, beside the state, by mpResolveTurn.
        const bool drop = k == "mail" || k.rfind("pending", 0) == 0 ||
                          k.rfind("claimsPending", 0) == 0 || k == "withdraws" ||
                          k == "loadedWith" || k == "simRng" || k == "turnNumber" ||
                          k == "fogOfWar" || k == "mpInbox" || k == "mpInboxSeq";
        it = drop ? state.erase(it) : std::next(it);
    }
    nlohmann::json out = nlohmann::json::object();
    out["state"] = std::move(state);
    // ── EVERY TREASURY ──
    // Money lives on the country record, which neither a delta nor the state
    // carries, so a player's own treasury stayed at whatever it was when they
    // joined while their income came and went on the host.
    nlohmann::json money = nlohmann::json::object();
    for (const auto& [cid, c] : m_countries.getAll())
        money[std::to_string(cid)] = c.treasury;
    out["treasuries"] = std::move(money);
    const std::string rebels = buildRebelsJson();
    if (!rebels.empty()) {
        nlohmann::json r = nlohmann::json::parse(rebels, nullptr, false);
        if (!r.is_discarded()) out["rebels"] = std::move(r);
    }
    const std::string text = out.dump();
    return std::vector<uint8_t>(text.begin(), text.end());
}

void Game::mpSendTurnStateTo(uint16_t peerId) {
    if (!m_netHost || m_fogOfWar) return;
    std::vector<uint8_t> payload = mpTurnStatePayload();
    // A seat coming back is owed what it was asked while it was gone.
    if (const LobbyMember* m = m_netHost->lobby().find(peerId))
        if (m->countryId) mpWithInbox(payload, m->countryId);
    if (!payload.empty()) m_netHost->sendTurnStateTo(peerId, (uint32_t)m_turnNumber, payload);
}

void Game::mpWithInbox(std::vector<uint8_t>& payload, int countryId) const {
    // Spliced into the text rather than re-parsed: the payload is one JSON
    // object that mpTurnStatePayload has just written, its last byte is the
    // closing brace, and parsing a whole world's state again per player to add
    // one key would cost more than the turn did.
    const nlohmann::json inbox = mpInboxJsonFor(countryId);
    if (inbox.empty() || payload.size() < 2 || payload.back() != '}') return;
    const std::string add = std::string(",\"inbox\":") + inbox.dump() + "}";
    payload.pop_back();
    payload.insert(payload.end(), add.begin(), add.end());
}

void Game::mpApplyTurnState(uint32_t turnNumber, const std::vector<uint8_t>& payload) {
    if (mpIsHost()) return;
    // A fog seat is sent no world state -- its own delta is all it may see --
    // but it is still asked things, and those come as a TurnState holding
    // nothing else. Read at once: a request does not depend on the turn.
    if (m_fogOfWar) {
        nlohmann::json j = nlohmann::json::parse(payload.begin(), payload.end(), nullptr, false);
        if (j.is_object() && j.contains("inbox")) mpTakeInbox(j["inbox"]);
        return;
    }
    // Held, not applied: it describes the world AT this turn, and the delta
    // that brings this client there may still be queued behind a load.
    m_mpHeldTurnStateTurn = turnNumber;
    m_mpHeldTurnState = payload;
    mpApplyHeldTurnState();
}

void Game::mpApplyHeldTurnState() {
    if (m_mpHeldTurnState.empty()) return;
    if (m_mpLoad != MpLoad::None || m_provinceCountryLookup.empty()) return;
    if ((int)m_mpHeldTurnStateTurn > m_turnNumber) return;   // its delta is not here yet
    const std::vector<uint8_t> bytes = std::move(m_mpHeldTurnState);
    m_mpHeldTurnState.clear();
    if ((int)m_mpHeldTurnStateTurn < m_turnNumber) return;   // overtaken by a later turn

    nlohmann::json j = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return;

    // ── FLAGS: THE PATTERN ARRIVES, THE PICTURE HAS TO BE DRAWN ──
    // A change of government restyles a flag (politid::applyFlag), and the
    // state carries the new pattern -- but the textures are drawn from
    // patterns only on a save load (replaySaveTurns), never here, so a
    // country renamed "Cooperative of Ukraine" kept flying its old flag.
    // Dirty already means the join snapshot restyled flags: draw them all
    // once. After that, only the ones this state changes.
    const bool redrawAll = m_identityFlagsDirty;
    std::unordered_map<int, std::string> flagsBefore;
    if (!redrawAll)
        for (const auto& [cid, c] : m_countries.getAll())
            flagsBefore[cid] = flagPatternToJsonString(c.flagActual);

    // Rebels first: relations and identities name them by ISO, and until the
    // real record replaces the placeholder its ISO is an invented "R04".
    // Only the ones that are new or changed: restoring every rebel state every
    // turn re-drew each flag to a texture, and replaced records whose ORIGINAL
    // name (rootName) the identity pass restyles from -- which could stack.
    bool rebelsChanged = false;
    if (j.contains("rebels") && j["rebels"].is_object()) {
        nlohmann::json changed = nlohmann::json::object();
        std::unordered_map<int, Country> roots;   // what to keep from records we replace
        for (auto& [key, r] : j["rebels"].items()) {
            const int cid = std::atoi(key.c_str());
            const Country* have = m_countries.getCountry(cid);
            if (have && have->name == r.value("name", std::string()) &&
                r.contains("flag_actual") &&
                flagPatternToJsonString(have->flagActual) == r["flag_actual"].dump())
                continue;
            if (have && have->rootSaved) roots[cid] = *have;
            changed[key] = r;
        }
        if (!changed.empty()) {
            restoreRebelsJson(changed.dump(), std::string());
            for (const auto& [cid, was] : roots)
                if (Country* c = m_countries.getCountry(cid)) {
                    c->rootName = was.rootName;
                    c->rootFlag = was.rootFlag;
                    c->rootFlagCensored = was.rootFlagCensored;
                    c->rootSaved = true;
                }
            rebelsChanged = true;
        }
    }
    if (j.contains("treasuries") && j["treasuries"].is_object()) {
        for (auto& [key, v] : j["treasuries"].items()) {
            if (!v.is_number()) continue;
            if (Country* c = m_countries.getCountry(std::atoi(key.c_str())))
                c->treasury = v.get<double>();
        }
    }
    if (j.contains("state") && j["state"].is_object()) {
        // The loader overwrites what it is given and leaves the rest -- and
        // these are written sparsely, so an entry that ENDED (a peace, a
        // cooldown run out) is simply absent and would otherwise outlive it.
        m_relations.clear();
        m_provinceRebellionCooldown.clear();
        m_provinceConquestTurn.clear();
        m_conqueredProvincePrevOwner.clear();
        m_provinceOccupationAnger.clear();
        m_countryWarWeariness.clear();
        // Claims and governments are written sparsely too: the last claim
        // dropped, or a government back at the centre, is an ABSENT key, and
        // the client kept the old claims and the restyled name and flag.
        const auto& st = j["state"];
        if (!st.contains("claims")) { m_claims.clear(); m_claimsByProvince.clear(); }
        for (auto& [cid, c] : m_countries.getAll()) {
            if (!c.rootSaved || c.identityQuadrant == 0) continue;
            c.name = c.rootName;
            c.flagActual = c.rootFlag;
            c.flagCensored = c.rootFlagCensored;
            c.identityQuadrant = 0;
            c.identityIntensity = 0;
        }
        // ── THE FIRST STATE FOR A TURN IS THE HOST'S WORD; A SECOND IS NOT ──
        //
        // The one that follows a turn's delta carries what the host decided
        // with this player's choices -- a budget cut for bankruptcy, a node
        // finished, a doctrine refused -- and is copied into the player's own
        // sliders (mpMirrorOwnCountryRows). A second one for the same turn
        // comes from a resync, part-way through a turn the player is still
        // playing, and replacing their screen with the host's would undo
        // everything they have chosen since and not yet sent. So the three
        // tables the loader replaces wholesale are kept for our own country,
        // and the doctrines we have enacted or repealed are put back on.
        const int me = m_playerCountryId;
        const bool firstForTurn = m_mpMirroredTurn != m_turnNumber;
        bool keepDisc = false, keepDist = false, keepEth = false;
        unsigned disc = 0;
        std::vector<District> dist;
        std::unordered_map<std::string, std::vector<int>> eth;
        // Monuments are built and switched at once, so ours are a choice too.
        std::vector<odmon::Holding> mons;
        std::vector<MonumentMove> moves;
        if (!firstForTurn && me > 0) {
            mons = monumentsOf(me);
            for (const MonumentMove& m : m_pendingMonumentMoves) if (m.countryId == me) moves.push_back(m);
            if (auto d = m_countryDisclosure.find(me); d != m_countryDisclosure.end()) { disc = d->second; }
            keepDisc = true;
            if (auto d = m_districts.find(me); d != m_districts.end()) { dist = d->second; keepDist = true; }
            if (auto e = m_ethnicPolicies.find(me); e != m_ethnicPolicies.end()) { eth = e->second; keepEth = true; }
        }
        loadStateJson(st.dump());
        if (me > 0 && firstForTurn) {
            try { mpMirrorOwnCountryRows(st); } catch (const std::exception&) {}
        } else if (me > 0) {
            if (keepDisc) { if (disc) m_countryDisclosure[me] = disc; else m_countryDisclosure.erase(me); }
            if (keepDist) m_districts[me] = std::move(dist);
            if (keepEth) m_ethnicPolicies[me] = std::move(eth);
            for (const odmon::Holding& h : monumentsOf(me)) m_monuments.erase(h.provinceId);
            for (const odmon::Holding& h : mons) if (monumentOwnerOf(h.provinceId) == me) m_monuments[h.provinceId] = h;
            rebuildMonumentEffects();
            m_pendingMonumentMoves = std::move(moves);
            for (const MpPolicyOp& op : m_mpPolicyOps) {
                // Straight onto the list, not through enactPolicy: that would
                // record the op a second time and send it twice.
                if (op.enact) {
                    const Policy* def = nullptr;
                    for (const Policy& p : m_allPolicies) if (p.id == op.id) { def = &p; break; }
                    if (!def || modCountryHasPolicy(me, op.id)) continue;
                    ActivePolicy ap;
                    ap.policyId = op.id;
                    ap.countryId = me;
                    ap.turnsRemaining = def->implementationTurns;
                    ap.targetProvince = op.province;
                    ap.targetMinority = op.minority;
                    countryActivePolicyIndices()[me].push_back((int)activePolicies().size());
                    activePolicies().push_back(ap);
                } else {
                    for (ActivePolicy& ap : activePolicies())
                        if (ap.countryId == me && ap.policyId == op.id && ap.turnsRemaining != -1) {
                            ap.turnsRemaining = -1;
                            break;
                        }
                }
            }
        }
    }
    // What this seat is being asked, if anything -- and, by its absence, what
    // it is no longer being asked. After the state, which the popups' words
    // (who is at war with whom) are drawn from.
    if (m_playerCountryId > 0)
        mpTakeInbox(j.contains("inbox") ? j["inbox"] : nlohmann::json::array());
    if (redrawAll) {
        rebuildFlags();
    } else if (!m_headless) {
        const bool actual = showsActualFlags();
        for (const auto& [cid, c] : m_countries.getAll()) {
            auto was = flagsBefore.find(cid);
            if (was != flagsBefore.end() && was->second == flagPatternToJsonString(c.flagActual))
                continue;   // unchanged, or a rebel restoreRebelsJson already drew
            if (was == flagsBefore.end() && cid >= REBEL_CID_MIN) continue;
            auto tex = m_countryFlags.find(cid);
            if (tex != m_countryFlags.end() && tex->second.id > 0) UnloadTexture(tex->second);
            m_countryFlags[cid] = FlagRenderer::render(actual ? c.flagActual : c.flagCensored,
                                                       256, 128, m_dataDir, &m_odmJsonData);
        }
    }
    if (m_renderer) m_renderer->setCountryFlags(&m_countryFlags);
    m_identityFlagsDirty = false;
    // The delta already redrew ownership and borders for this turn; only a
    // new rebel record (a new colour) needs it again.
    if (rebelsChanged || redrawAll) {
        rebuildOwnershipPixels();
        reloadBorders();
    }
    m_labelsDirty = true;
}

void Game::mpApplySnapshot(const std::vector<uint8_t>& payload) {
    NetWorldSnapshot snap;
    if (!NetWorldSnapshot::decode(payload.data(), payload.size(), snap)) {
        mpNote(T("That server sent a world this build could not read."), true);
        return;
    }

    std::string path, name;
    if (!mpResolveMap(snap.mapName, path, name)) {
        // Name the map. "Could not join" leaves someone with nothing to do;
        // "you need this map" is something they can act on.
        mpNote("You do not have the map this game uses: " + snap.mapName +
               ". Install it and join again.", true);
        return;
    }

    // Which country the server gave us. The server decides; the client only
    // reads the roster it was sent.
    m_mpMyCountry = 0;
    if (m_netSession) {
        const uint16_t me = m_netSession->welcome().peerId;
        for (const NetPeer& p : m_netSession->roster())
            if (p.peerId == me) m_mpMyCountry = p.countryId;
    }

    m_mpPendingSnapshot = payload;
    m_mpLoad = MpLoad::JoinApply;
    mpNote("Loading " + name + "...");
    // Async, for the same reason as the host: a joiner belongs in the game when
    // the world is ready, not the moment the file opens.
    const std::string worldName = m_netSession && !m_netSession->welcome().sessionName.empty()
        ? m_netSession->welcome().sessionName : name;
    startNewGameWithName(path, worldName);
}

void Game::mpEnterGame(uint16_t countryId) {
    achNote("mp_games_joined");
    achWorldStarted(false);
    if (countryId != 0 && m_countries.getCountry(countryId)) {
        m_playerCountryId = (int)countryId;
        for (auto& n : m_researchNodes) n.researched = hasResearched(n.id, m_playerCountryId);
    } else {
        // A spectator, or a seat with no country yet. The world is still shown.
        m_playerCountryId = 0;
    }

    if (m_renderer) {
        m_renderer->setBlockLeftPan(false);
        m_renderer->setShowCountryNames(false);
    }
    buildCountryProvinceList(m_playerCountryId);
    recordIncomeSnapshot();
    if (m_fogOfWar) recomputeFog();
    fogPlayerChanged();
    m_currentScreen = SCREEN_PLAYING;
}

// ------------------------------------------------------------- the turn loop --
//
// The host resolves turns; nobody else does. A client that ran processTurn()
// locally would compute its OWN answer to what happened, and the two machines
// would quietly diverge -- which is the failure mode this whole design exists
// to avoid. So a client submits orders and applies the delta the host produced.

bool Game::mpIsHost() const {
    return m_netHost && m_netHost->phase() == NetHost::Phase::Live;
}

bool Game::mpIsClient() const {
    return m_netSession &&
           (m_netSession->phase() == NetSession::Phase::InGame ||
            m_netSession->phase() == NetSession::Phase::Lobby);
}

// --------------------------------------------------------------- ownership --

std::vector<uint8_t> Game::mpSerializeOrders(int countryId) const {
    nlohmann::json j;

    // The lookup table rather than getProvinceById(): this is a const method,
    // and ownership is exactly what that table holds.
    auto ownsProvince = [&](int pid) {
        return pid > 0 && (size_t)pid < m_provinceCountryLookup.size() &&
               m_provinceCountryLookup[pid] == countryId;
    };
    auto ownsShip = [&](int idx) {
        return idx >= 0 && idx < (int)m_ships.size() && m_ships[idx].countryId == countryId;
    };

    for (auto& u : m_pendingUpgrades) if (ownsProvince(u.provinceId)) {
        j["pendingUpgrades"].push_back({{"provinceId", u.provinceId}, {"type", u.type},
                                        {"targetLevel", u.targetLevel},
                                        {"turnsRemaining", u.turnsRemaining}});
    }
    for (auto& s : m_pendingSpecializations) if (ownsProvince(s.provinceId)) {
        j["pendingSpecializations"].push_back({{"provinceId", s.provinceId},
                                               {"specialization", s.specialization},
                                               {"turnsRemaining", s.turnsRemaining}});
    }
    // All five, zeros included: a rate put back to nothing has to reach the
    // host too, or its copy keeps the old one.
    for (int r = 0; r < 5; ++r) {
        const float pct = m_specTax.target(countryId, r);
        j["specTax"].push_back({{"resource", SPEC_RESOURCES[r]}, {"pct", (int)std::lround(pct)}});
    }
    // ── MONUMENTS ──
    //
    // The WHOLE SET this country holds, not a list of changes. A monument is
    // built, upgraded, switched and dismantled straight away rather than
    // queued, so there is no pending order to send -- and a diff would need
    // the client to know what the host thinks it has, which is the thing that
    // goes wrong first. The set is at most a few dozen entries of four small
    // fields, and sending it whole means a client that reconnects is right
    // again on its next turn rather than permanently out of step.
    // Sorted by province id. m_monuments is an unordered_map, and pushing its
    // iteration straight into an array would order the payload by hash bucket --
    // which differs between machines and between builds, so the same board would
    // serialize to different bytes on the host and on a client. The host reads
    // monuments by province, so the order never changed the result, but a wire
    // that is byte-for-byte stable is one a seal or a diff can trust, and it
    // keeps this payload deterministic like every other list in it.
    {
        std::vector<int> monProvinces;
        for (const auto& [pid, h] : m_monuments)
            if (ownsProvince(pid)) monProvinces.push_back(pid);
        std::sort(monProvinces.begin(), monProvinces.end());
        for (int pid : monProvinces) {
            const auto& h = m_monuments.at(pid);
            j["monuments"].push_back({{"province", pid}, {"kind", odmon::kindKey(h.kind)},
                                      {"level", h.level}, {"active", h.active}});
        }
    }
    for (const MonumentMove& m : m_pendingMonumentMoves)
        if (m.countryId == countryId) j["pendingMonumentMoves"].push_back({{"from", m.from}, {"to", m.to}});

    for (auto& r : m_pendingRecruitments) if (ownsProvince(r.provinceId)) {
        j["pendingRecruitments"].push_back({{"provinceId", r.provinceId}, {"count", r.count},
                                            {"turnsRemaining", r.turnsRemaining},
                                            {"troopType", (int)r.type}});
    }
    for (auto& m : m_pendingMoveOrders) if (m.countryId == countryId) {
        j["pendingMoveOrders"].push_back({{"fromProvince", m.fromProvince},
                                          {"toProvince", m.toProvince}, {"pct", m.pct},
                                          {"countryId", m.countryId},
                                          {"troopType", m.troopType}});
    }
    for (auto& d : m_pendingDisbandOrders) if (ownsProvince(d.provinceId)) {
        j["pendingDisbandOrders"].push_back({{"provinceId", d.provinceId}, {"count", d.count}});
    }
    // Withdrawals. NOT filtered by ownsProvince, and that is the whole point:
    // a battle is fought over ground somebody else owns, so the province a
    // player is withdrawing FROM is by definition not theirs. The host checks
    // the only thing that matters instead -- that a battle of that country's
    // actually stands there -- when it applies them.
    // Sent as OBJECTS, not bare integers: the host's `each` helper skips any
    // array entry that is not an object, so a plain [12, 34] would have been
    // dropped in silence at the far end -- an order that vanishes without a
    // refusal is the worst shape a bug in this layer can take.
    for (int pid : m_pendingWithdraws)
        if (battleAt(pid, countryId))
            j["pendingWithdraws"].push_back({{"provinceId", pid}});
    for (auto& sb : m_pendingShipBuilds) if (ownsProvince(sb.provinceId)) {
        j["pendingShipBuilds"].push_back({{"provinceId", sb.provinceId}, {"type", sb.type},
                                          {"turnsRemaining", sb.turnsRemaining}});
    }
    for (auto& ss : m_pendingScrapShips) if (ownsShip(ss.shipIndex)) {
        j["pendingScrapShips"].push_back({{"shipIndex", ss.shipIndex}});
    }
    for (auto& e : m_pendingEmbarkations) if (ownsProvince(e.provinceId)) {
        j["pendingEmbarkations"].push_back({{"provinceId", e.provinceId}, {"count", e.count},
                                            {"turnsRemaining", e.turnsRemaining}});
    }
    for (auto& a : m_pendingArtilleryOrders) if (ownsProvince(a.fromProvince)) {
        j["pendingArtilleryOrders"].push_back({{"fromProvince", a.fromProvince},
                                               {"targetProvince", a.targetProvince},
                                               {"ammoType", a.ammoType}});
    }
    for (auto& sm : m_pendingShipMoveOrders) if (ownsShip(sm.shipIndex)) {
        j["pendingShipMoveOrders"].push_back({{"shipIndex", sm.shipIndex},
                                              {"destLon", sm.destLon}, {"destLat", sm.destLat}});
    }
    for (auto& se : m_pendingShipEngageOrders) if (ownsShip(se.shipIndex)) {
        j["pendingShipEngageOrders"].push_back({{"shipIndex", se.shipIndex},
                                                {"targetIndex", se.targetIndex}});
    }
    for (auto& sb : m_pendingShipBombardOrders) if (ownsShip(sb.shipIndex)) {
        j["pendingShipBombardOrders"].push_back({{"shipIndex", sb.shipIndex},
                                                 {"targetProvince", sb.targetProvince},
                                                 {"ammoType", sb.ammoType}});
    }
    // Landings. Omitting these is why a boat ordered ashore in a hosted game
    // never moved: the order lived only on the client that gave it and never
    // reached the host that resolves the turn. The host validates range, the
    // entry rule and the assault itself in processShipDisembarks, exactly as it
    // does for a land march, so nothing here is trusted beyond "this is my ship".
    for (auto& sd : m_pendingShipDisembarks) if (ownsShip(sd.shipIndex)) {
        j["pendingShipDisembarks"].push_back({{"shipIndex", sd.shipIndex},
                                              {"targetProvince", sd.targetProvince}});
    }

    // WHAT THIS INSTALL'S RULE TABLES COME TO.
    //
    // Carried with the orders rather than at the door, for two reasons: it is
    // then INSIDE the seal (mpPublishOrders binds the whole payload to this
    // turn and this player), so it cannot be stripped or swapped in transit;
    // and it is checked every turn rather than once, so editing a table after
    // joining is not a way past it. An unknown key costs an older host nothing
    // -- mpApplyOrders reads the keys it knows and ignores the rest -- so this
    // needs no protocol version.
    if (const unsigned long long seal = const_cast<Game*>(this)->tableSeal())
        j["seal"] = seal;

    // And what this player decided about their country rather than the map:
    // budgets, research, doctrines, diplomacy and the rest. See
    // Game_MpChoices.cpp for the keys and the rules they are read by.
    mpSerializeChoices(countryId, j);
    // Market orders, auto-buys, the priority dial and directed factories
    // (Game_Goods.cpp). Goods worlds only.
    mpWriteGoodsOrders(countryId, j);

    // Still guarded: with no orders and no seal to add, `j` is null, and
    // dumping that gives "null" -- which mpApplyOrders discards as not an
    // object. An empty turn is a legitimate thing to submit.
    const std::string text = j.is_null() ? "{}" : j.dump();
    return std::vector<uint8_t>(text.begin(), text.end());
}

void Game::mpApplyOrders(int countryId, const std::vector<uint8_t>& payload) {
    if (countryId == 0 || payload.empty()) return;

    // ── the submission is hostile until proven otherwise ──
    //
    // This runs on the HOST, over bytes a remote machine chose. The client that
    // sent them is not the game: it is whatever the person on the other end is
    // running, which may be a modified build, a script, or something written
    // specifically to see what this function will accept. Everything below is
    // written on that assumption.
    //
    // nlohmann's parser recurses on nesting, so a payload of ten thousand open
    // brackets is a stack overflow -- a crash reachable by anybody holding a
    // seat. The depth cap is checked before parsing rather than caught after,
    // because by the time it throws the stack is already gone.
    {
        int depth = 0, maxDepth = 0;
        for (uint8_t c : payload) {
            if (c == '{' || c == '[') { if (++depth > maxDepth) maxDepth = depth; }
            else if (c == '}' || c == ']') --depth;
        }
        // Orders are two levels deep: an object of arrays of flat objects.
        // Sixteen is room for a format that grows and nowhere near a stack.
        if (maxDepth > 16) {
            printf("  Rejected orders from country %d: nesting depth %d\n",
                   countryId, maxDepth);
            return;
        }
    }

    nlohmann::json j;
    try {
        j = nlohmann::json::parse(std::string(payload.begin(), payload.end()));
    } catch (...) {
        return;                 // discarded whole; the lobby records it as malformed
    }
    if (!j.is_object()) return;

    // ── DO BOTH ENDS HOLD THE SAME RULE BOOK ──
    //
    // Read before anything is applied, and it never changes what IS applied:
    // the host resolves the turn from its own tables either way, so a client
    // with edited doctrines already gains nothing at resolution. What this
    // catches is the client editing them to plan against numbers nobody else
    // is playing by -- and, more usefully, it says out loud that the person is
    // running altered data at all.
    //
    // RECORDED, NOT PUNISHED. A mismatch is also what a mid-release data patch
    // or a half-finished mod looks like, and dropping somebody's turn over it
    // would be the reliance guard/odseal.h warns against. The host is told and
    // decides. The player is not told, because the one fact that turns a
    // refusal into a tuning signal is knowing which attempt registered.
    if (const unsigned long long ourSeal = tableSeal()) {
        const unsigned long long theirs =
            j.contains("seal") && j["seal"].is_number_unsigned()
                ? j["seal"].get<unsigned long long>() : 0ull;
        // Absent means a client older than this field, which is not evidence of
        // anything. Present and different is.
        if (theirs != 0ull && theirs != ourSeal) {
            bool seen = false;
            for (const auto& m : m_tableSealMismatches)
                if (m.countryId == countryId && m.turn == m_turnNumber + 1) { seen = true; break; }
            if (!seen) {
                m_tableSealMismatches.push_back({countryId, m_turnNumber + 1, theirs, ourSeal});
                printf("  Country %d is playing from different rule tables than this host"
                       " (%llu, expected %llu).\n", countryId, theirs, ourSeal);
            }
        }
    }

    // THE authoritative check. A peer may submit anything; only orders over
    // provinces and ships that ITS country owns are kept. Nothing here trusts a
    // countryId sent by the client -- ownership is read from this world.
    auto ownsProvince = [&](int pid) {
        const Province* p = m_provinces.getProvinceById(pid);
        return p && p->countryId == countryId;
    };
    auto ownsShip = [&](int idx) {
        return idx >= 0 && idx < (int)m_ships.size() && m_ships[idx].countryId == countryId;
    };

    /**
     * Every number a client sends comes through here.
     *
     * Out of range is REFUSED, not clamped, and the caller drops that order.
     * Clamping would turn "recruit two billion men" into "recruit as many as
     * the game allows", which is a cheat that succeeded rather than one that
     * failed -- and it would look, in the resulting world, exactly like a
     * legitimate order.
     *
     * Floats are checked for finiteness first. A NaN compares false against
     * every bound, so an unchecked NaN passes a range test written the obvious
     * way and then propagates through the economy until every figure it touches
     * is NaN.
     */
    bool rejected = false;
    auto intIn = [&](const nlohmann::json& e, const char* k, long long lo, long long hi,
                     long long fallback) -> long long {
        if (!e.contains(k)) return fallback;
        const nlohmann::json& v = e[k];
        if (!v.is_number()) { rejected = true; return fallback; }
        if (v.is_number_float()) {
            const double d = v.get<double>();
            if (!std::isfinite(d) || d < (double)lo || d > (double)hi) {
                rejected = true;
                return fallback;
            }
            return (long long)d;
        }
        const long long n = v.get<long long>();
        if (n < lo || n > hi) { rejected = true; return fallback; }
        return n;
    };
    /**
     * A short text field, from a fixed set of words the caller checks.
     *
     * PendingShipBuild::type and PendingSpecialization::specialization are
     * std::string, and both were being read with the NUMBER reader -- which
     * compiles, because assigning an int to a std::string picks
     * operator=(char), and quietly stored one control character. So every ship
     * built or province specialised over the network came out with a type no
     * branch in the resolver matches. Long-standing, and invisible: the order
     * was accepted, the money was taken, and nothing was ever built.
     */
    auto textIn = [&](const nlohmann::json& e, const char* k) -> std::string {
        if (!e.contains(k) || !e[k].is_string()) return {};
        std::string s = e[k].get<std::string>();
        if (s.size() > 64) { rejected = true; return {}; }   // no field here is a paragraph
        return s;
    };
    auto realIn = [&](const nlohmann::json& e, const char* k, double lo, double hi,
                      double fallback) -> double {
        if (!e.contains(k)) return fallback;
        const nlohmann::json& v = e[k];
        if (!v.is_number()) { rejected = true; return fallback; }
        const double d = v.get<double>();
        if (!std::isfinite(d) || d < lo || d > hi) { rejected = true; return fallback; }
        return d;
    };

    // Replace this country's existing orders rather than piling onto them: a
    // resubmission is a correction, not an addition.
    auto dropOwned = [&](auto& vec, auto pred) {
        vec.erase(std::remove_if(vec.begin(), vec.end(), pred), vec.end());
    };
    // Only orders placed THIS turn are replaced, and their price goes back with
    // them (the re-queue below charges again). A build already under way is
    // neither: it was paid for and started, and a resubmission is not a reason
    // to lose it -- which is what it was, silently, for every multi-turn build.
    {
        auto cit = m_countries.getAll().find(countryId);
        dropOwned(m_pendingUpgrades, [&](const auto& o){
            if (!o.fresh || !ownsProvince(o.provinceId)) return false;
            if (cit != m_countries.getAll().end()) cit->second.treasury += o.paid;
            if (o.machinery > 0.0f) {
                CountryStockpile& sp = m_countryStockpiles[countryId];
                sp.goods[GOOD_MACHINERY] = std::min(STOCKPILE_CAP, sp.goods[GOOD_MACHINERY] + o.machinery);
            }
            return true;
        });
    }
    // The same rule for every build that takes turns: this turn's orders are
    // replaced and paid back, work already under way stays.
    {
        auto cit = m_countries.getAll().find(countryId);
        auto payBack = [&](float money) {
            if (cit != m_countries.getAll().end()) cit->second.treasury += money;
        };
        dropOwned(m_pendingSpecializations, [&](const auto& o){
            if (!o.fresh || !ownsProvince(o.provinceId)) return false;
            payBack(o.paid);
            return true;
        });
        dropOwned(m_pendingRecruitments, [&](const auto& o){
            if (!o.fresh || !ownsProvince(o.provinceId)) return false;
            payBack(o.paid);
            refundWarMaterials(countryId, WarPrice{0.0f, o.fuel, o.munitions});
            return true;
        });
    }
    dropOwned(m_pendingMoveOrders,     [&](const auto& o){ return o.countryId == countryId; });
    dropOwned(m_pendingDisbandOrders,  [&](const auto& o){ return ownsProvince(o.provinceId); });
    {
        auto cit = m_countries.getAll().find(countryId);
        dropOwned(m_pendingShipBuilds, [&](const auto& o){
            if (!o.fresh || !ownsProvince(o.provinceId)) return false;
            if (cit != m_countries.getAll().end()) cit->second.treasury += o.paid;
            return true;
        });
    }
    dropOwned(m_pendingScrapShips,     [&](const auto& o){ return ownsShip(o.shipIndex); });
    dropOwned(m_pendingEmbarkations,   [&](const auto& o){ return ownsProvince(o.provinceId); });
    dropOwned(m_pendingArtilleryOrders,[&](const auto& o){ return ownsProvince(o.fromProvince); });
    dropOwned(m_pendingShipMoveOrders, [&](const auto& o){ return ownsShip(o.shipIndex); });
    dropOwned(m_pendingShipEngageOrders,[&](const auto& o){ return ownsShip(o.shipIndex); });
    dropOwned(m_pendingShipBombardOrders,[&](const auto& o){ return ownsShip(o.shipIndex); });
    dropOwned(m_pendingShipDisembarks, [&](const auto& o){ return ownsShip(o.shipIndex); });
    // What this host charged for the moves it is replacing goes back with them.
    for (size_t i = m_pendingMonumentMoves.size(); i-- > 0;)
        if (i < m_pendingMonumentMoves.size() && m_pendingMonumentMoves[i].countryId == countryId)
            cancelMonumentMove(countryId, m_pendingMonumentMoves[i].from);
    // A withdrawal whose battle has already ended is stale, not hostile.
    dropOwned(m_pendingWithdraws, [&](int pid){ return battleAt(pid, countryId) != nullptr; });

    // A country cannot have more orders of one kind than it has provinces or
    // ships to issue them from, so anything beyond that is padding -- and a
    // million-entry array inside a legal 1 MB payload is a denial of service
    // aimed at the host, not a move.
    const size_t kMaxEntries = m_provinces.getAllProvinces().size() + m_ships.size() + 64;
    size_t dropped = 0;
    auto each = [&](const char* key, auto fn) {
        if (!j.contains(key) || !j[key].is_array()) return;
        size_t n = 0;
        for (const auto& e : j[key]) {
            if (++n > kMaxEntries) { dropped += j[key].size() - kMaxEntries; break; }
            if (!e.is_object()) continue;
            rejected = false;
            fn(e);
        }
    };

    // Ranges below are the widest a legal order can be, not guesses: province
    // ids index a raster of PROVINCE_ID_MAX, turn counters are small, and a
    // percentage is a percentage.
    constexpr long long kMaxProvinceId = 0xFFFFFF;   // Province::colorToId is 24-bit
    constexpr long long kMaxTurns = 1000;
    constexpr long long kMaxTroops = 100000000LL;

    // ── builds: quoted and PAID FOR by this machine ──
    //
    // The client sends only WHERE and WHAT. The level, the build time and the
    // price all come from upgradeQuote() against this world, and queueUpgrade()
    // takes the money -- so a client cannot ask for level 999, cannot ask for
    // it to be finished next turn, and cannot have it for free.
    //
    // It used to send all three. `{"type":"industry","targetLevel":999,
    // "turnsRemaining":1}` was a level-999 factory next turn at no cost,
    // because processUpgrades() assigns targetLevel directly and the price was
    // only ever deducted in Game_Render.cpp, on the machine that clicked.
    each("pendingUpgrades", [&](const nlohmann::json& e) {
        const long long pid = intIn(e, "provinceId", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince((int)pid)) return;
        std::string type = e.contains("type") && e["type"].is_string()
                               ? e["type"].get<std::string>() : std::string();
        if (type != "industry" && type != "fortification" && type != "port" &&
            type != "airfield" && type != "aa" && type != "air_repair") return;
        // Quotes, checks the caps and the research gate, charges the treasury,
        // and pushes with ITS OWN level and turn count.
        queueUpgrade((int)pid, type.c_str(), countryId);
    });

    // Specialising costs 1.5x the province's current industry level, and it is
    // charged here for the same reason a build is: queueSpecialization is the
    // only place that knows the price, and it was only ever reached from the
    // panel. It also resolves the resource itself -- an empty string means
    // "whatever pays best here", which a client does not get to decide.
    each("pendingSpecializations", [&](const nlohmann::json& e) {
        const long long pid = intIn(e, "provinceId", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince((int)pid)) return;
        const std::string want = textIn(e, "specialization");
        if (rejected) return;
        queueSpecialization((int)pid, want.c_str(), countryId);
    });

    // Sector tax rates. setSpecTaxPct snaps to the step and clamps to what
    // THIS country's doctrines allow on the host, so a client cannot set a
    // rate its own screen would have refused.
    each("specTax", [&](const nlohmann::json& e) {
        const std::string resource = textIn(e, "resource");
        const long long pct = intIn(e, "pct", -(long long)kSpecTaxRoomMax, (long long)kSpecTaxRoomMax, 0);
        if (rejected) return;
        const int res = specResourceIndex(resource);
        if (res >= 0) setSpecTaxPct(countryId, res, (float)pct);
    });

    // Monuments, re-checked on the host rather than believed.
    //
    // The client sends what it has; the host builds its own copy from that,
    // through the same canBuildMonument that the panel uses -- so a client
    // cannot place one in a province it does not own, one it has not
    // researched, a second in the same province, or a port monument inland.
    // The LEVEL is clamped to the catalogue for the same reason.
    //
    // Cleared first, because an absence is a decision: a monument the client
    // dismantled is gone from the message, and a host that only ever added
    // would keep charging its owner for a slot they no longer have.
    {
        std::vector<int> mine;
        for (const auto& [pid, h] : m_monuments)
            if (ownsProvince(pid)) mine.push_back(pid);
        for (int pid : mine) m_monuments.erase(pid);
    }
    each("monuments", [&](const nlohmann::json& e) {
        const int pid = (int)intIn(e, "province", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince(pid)) return;
        const std::string key = textIn(e, "kind");
        int kind = -1;
        for (int k = 0; k < odmon::kKindCount; ++k)
            if (key == odmon::kindKey((odmon::Kind)k)) { kind = k; break; }
        if (kind < 0) return;
        if (!hasResearched(odmon::unlockNode((odmon::Kind)kind), countryId)) return;
        if (odmon::spec((odmon::Kind)kind).needsPort && !isProvinceCoastal(pid)) return;
        odmon::Holding h;
        h.provinceId = pid;
        h.kind = (odmon::Kind)kind;
        h.level = (int)intIn(e, "level", 1, odmon::spec(h.kind).maxLevel, 1);
        h.active = e.contains("active") && e["active"].is_boolean() ? e["active"].get<bool>() : true;
        m_monuments[pid] = h;
    });
    rebuildMonumentEffects();
    // Checked and charged here, by the order the player's own panel gives.
    each("pendingMonumentMoves", [&](const nlohmann::json& e) {
        const int from = (int)intIn(e, "from", 1, kMaxProvinceId, 0), to = (int)intIn(e, "to", 1, kMaxProvinceId, 0);
        if (!rejected) orderMonumentMove(countryId, from, to);
    });

    // Recruitment is charged here for the same reason builds are: the price,
    // (count / 10000) with a floor of 1, was only ever deducted in the panel
    // that drew the button (Game_Render.cpp), so over the network the count was
    // free and unbounded.
    each("pendingRecruitments", [&](const nlohmann::json& e) {
        PendingRecruitment o;
        o.provinceId = (int)intIn(e, "provinceId", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince(o.provinceId)) return;
        o.count = (int)intIn(e, "count", 1, kMaxTroops, 0);
        o.turnsRemaining = (int)intIn(e, "turnsRemaining", 1, kMaxTurns, 1);
        // WHICH KIND, and the host checks the country actually researched it --
        // ownership of the province is not authority to raise mechanised
        // divisions. Bounded first so a hostile value cannot index TROOP_TYPES,
        // then checked against unlockedTroopTypes, which is the same reader the
        // panel offers from.
        const int rawType = (int)intIn(e, "troopType", 0, (int)TROOP_TYPE_COUNT - 1, 0);
        if (rejected) return;
        o.type = (TroopType)rawType;
        // Checked, priced and queued by orderRecruitment, which Gearbox's
        // order_recruit shares, so a mod and a client meet one rule.
        orderRecruitment(countryId, o.provinceId, o.count, o.type, o.turnsRemaining);
    });

    each("pendingMoveOrders", [&](const nlohmann::json& e) {
        PendingMoveOrder o;
        o.fromProvince = (int)intIn(e, "fromProvince", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince(o.fromProvince)) return;
        o.toProvince = (int)intIn(e, "toProvince", 1, kMaxProvinceId, 0);
        o.pct = (int)intIn(e, "pct", 0, 100, 50);
        // -1 (the whole garrison) or a real kind. Bounded like everything else
        // off the wire: an out-of-range type would index TROOP_TYPES.
        o.troopType = (int)intIn(e, "troopType", -1, (int)TROOP_TYPE_COUNT - 1, -1);
        if (rejected) return;
        // Re-attributed, never taken from the wire: a client does not get to
        // say which country issued its orders.
        o.countryId = countryId;
        m_pendingMoveOrders.push_back(o);
    });

    each("pendingDisbandOrders", [&](const nlohmann::json& e) {
        PendingDisbandOrder o;
        o.provinceId = (int)intIn(e, "provinceId", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince(o.provinceId)) return;
        o.count = (int)intIn(e, "count", 0, kMaxTroops, 0);
        if (rejected) return;
        traceDisband("PUSH-clientOrders", o.provinceId, o.count, countryId);
        m_pendingDisbandOrders.push_back(o);
    });

    // A withdrawal names ground the client does NOT own -- a battle is fought
    // over somebody else's province -- so ownsProvince is the wrong check and
    // would refuse every legitimate order. What the host verifies instead is
    // the thing that actually authorises it: that a battle belonging to THIS
    // country stands in that province. A client cannot withdraw somebody else's
    // army, and cannot invent a battle that is not there.
    each("pendingWithdraws", [&](const nlohmann::json& e) {
        const int pid = (int)intIn(e, "provinceId", 1, kMaxProvinceId, 0);
        if (rejected) return;
        orderWithdraw(countryId, pid);              // refused if nothing of theirs fights there
    });

    // A hull costs money and needs a port big enough to lay it down in: $15 and
    // port level 2 for a destroyer, $40 and level 3 for a carrier, three turns
    // either way. Those figures lived only in the province panel
    // (Game_Render.cpp), so over the network a fleet was free, instant, and
    // buildable in a landlocked province.
    each("pendingShipBuilds", [&](const nlohmann::json& e) {
        PendingShipBuild o;
        o.provinceId = (int)intIn(e, "provinceId", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince(o.provinceId)) return;
        o.type = textIn(e, "type");
        if (rejected) return;

        float price = 0.0f;
        int needPort = 0;
        if (o.type == "destroyer")   { price = 15.0f; needPort = 2; }
        else if (o.type == "carrier"){ price = 40.0f; needPort = 3; }
        else return;                          // not a hull this game builds

        auto portIt = m_provincePorts.find(o.provinceId);
        const int portLevel = (portIt != m_provincePorts.end()) ? portIt->second.level : 0;
        if (portLevel < needPort) return;

        // One yard, one hull. The panel enforces this; without it here a client
        // could stack a whole navy on a single port.
        for (const PendingShipBuild& sb : m_pendingShipBuilds)
            if (sb.provinceId == o.provinceId) return;

        auto cit = m_countries.getAll().find(countryId);
        if (cit == m_countries.getAll().end() || cit->second.treasury < price) return;
        cit->second.treasury -= price;

        o.turnsRemaining = 3;                 // set here, never taken from the wire
        m_pendingShipBuilds.push_back(o);
    });

    each("pendingScrapShips", [&](const nlohmann::json& e) {
        PendingScrapShip o;
        o.shipIndex = (int)intIn(e, "shipIndex", 0, (long long)m_ships.size() - 1, -1);
        if (rejected || !ownsShip(o.shipIndex)) return;
        m_pendingScrapShips.push_back(o);
    });

    // Embarking is FREE -- the panel says so in as many words ("Embark Army
    // (free, 1t)") -- so there is nothing to charge. What there is to check is
    // the count: it moves troops that must actually be standing there, and the
    // wire figure was taken whole. Capped at this country's own garrison, so a
    // client cannot embark an army it does not have.
    each("pendingEmbarkations", [&](const nlohmann::json& e) {
        PendingEmbark o;
        o.provinceId = (int)intIn(e, "provinceId", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince(o.provinceId)) return;
        o.count = (int)intIn(e, "count", 1, kMaxTroops, 0);
        if (rejected || o.count <= 0) return;

        int garrison = 0;
        auto ait = m_provinceArmies.find(o.provinceId);
        if (ait != m_provinceArmies.end())
            for (const ArmyUnit& u : ait->second)
                if (u.countryId == countryId) garrison += u.count;
        if (garrison <= 0) return;
        if (o.count > garrison) o.count = garrison;

        o.turnsRemaining = 1;                 // the panel's figure, set here
        m_pendingEmbarkations.push_back(o);
    });

    each("pendingArtilleryOrders", [&](const nlohmann::json& e) {
        PendingArtilleryOrder o;
        o.fromProvince = (int)intIn(e, "fromProvince", 1, kMaxProvinceId, 0);
        if (rejected || !ownsProvince(o.fromProvince)) return;
        o.targetProvince = (int)intIn(e, "targetProvince", 1, kMaxProvinceId, 0);
        o.ammoType = (int)intIn(e, "ammoType", 0, 64, 0);
        if (rejected) return;
        m_pendingArtilleryOrders.push_back(o);
    });

    // Longitude and latitude, in degrees. Outside those a destination is not a
    // place on this world, and the pathing that consumes it has no answer for
    // one -- which is how an infinity here became a hang rather than a refusal.
    each("pendingShipMoveOrders", [&](const nlohmann::json& e) {
        PendingShipMoveOrder o;
        o.shipIndex = (int)intIn(e, "shipIndex", 0, (long long)m_ships.size() - 1, -1);
        if (rejected || !ownsShip(o.shipIndex)) return;
        o.destLon = (float)realIn(e, "destLon", -180.0, 180.0, 0.0);
        o.destLat = (float)realIn(e, "destLat", -90.0, 90.0, 0.0);
        if (rejected) return;
        m_pendingShipMoveOrders.push_back(o);
    });

    each("pendingShipEngageOrders", [&](const nlohmann::json& e) {
        PendingShipEngageOrder o;
        o.shipIndex = (int)intIn(e, "shipIndex", 0, (long long)m_ships.size() - 1, -1);
        if (rejected || !ownsShip(o.shipIndex)) return;
        // A target is any ship on the map, including somebody else's -- that is
        // the point of engaging -- but it has to BE a ship.
        o.targetIndex = (int)intIn(e, "targetIndex", 0, (long long)m_ships.size() - 1, -1);
        if (rejected || o.targetIndex < 0 || o.targetIndex >= (int)m_ships.size()) return;
        m_pendingShipEngageOrders.push_back(o);
    });

    each("pendingShipBombardOrders", [&](const nlohmann::json& e) {
        PendingShipBombardOrder o;
        o.shipIndex = (int)intIn(e, "shipIndex", 0, (long long)m_ships.size() - 1, -1);
        if (rejected || !ownsShip(o.shipIndex)) return;
        o.targetProvince = (int)intIn(e, "targetProvince", 1, kMaxProvinceId, 0);
        o.ammoType = (int)intIn(e, "ammoType", 0, 64, 0);
        if (rejected) return;
        m_pendingShipBombardOrders.push_back(o);
    });

    each("pendingShipDisembarks", [&](const nlohmann::json& e) {
        PendingShipDisembark o;
        o.shipIndex = (int)intIn(e, "shipIndex", 0, (long long)m_ships.size() - 1, -1);
        if (rejected || !ownsShip(o.shipIndex)) return;
        o.targetProvince = (int)intIn(e, "targetProvince", 1, kMaxProvinceId, 0);
        if (rejected) return;
        m_pendingShipDisembarks.push_back(o);
    });

    // The choices that are not orders (Game_MpChoices.cpp). Last, so a
    // doctrine's cost is weighed against the treasury the builds above have
    // already drawn on, as it would be on the player's own screen. Caught,
    // because that reader is written not to throw and a host must not be one
    // missed type check away from dying on somebody else's bytes.
    try {
        mpApplyChoices(countryId, j, kMaxEntries);
        mpReadGoodsOrders(countryId, j);
    } catch (const std::exception& ex) {
        printf("  Rejected the rest of country %d's choices: %s\n", countryId, ex.what());
    }

    // Said out loud, because a client that keeps sending impossible numbers is
    // either broken or being driven by somebody testing this function, and a
    // host running unattended has no other way to notice either.
    if (dropped > 0)
        printf("  Country %d sent %zu orders beyond what it could possibly issue;"
               " ignored.\n", countryId, dropped);
}

// ------------------------------------------------------------ driving turns --

void Game::mpSubmitTurn() {
    // A client never resolves a turn. It says what it wants and waits for the
    // world the host actually produced.
    const uint32_t turn = (uint32_t)m_turnNumber + 1;
    const std::vector<uint8_t> orders = mpSerializeOrders(m_playerCountryId);

    // Sent down the connection when there is one. In long-form there often is
    // not: the host is away, which is the mode working as intended rather than
    // anything being wrong.
    // Refused rather than sent when they are too large for a turn to carry:
    // the host would decode nothing, call the submission malformed and let the
    // AI play this country, and the player would be told none of it.
    if (m_netSession && !m_netSession->submitOrders(turn, orders) &&
        !m_netSession->error().empty() && !mpLongForm()) {
        mpNote("Your orders could not be sent: " + m_netSession->error(), true);
        return;
    }

    // In long-form, ALSO through the store -- sealed. The socket copy is what
    // makes the turn resolve now if the host happens to be here; the store
    // copy is what makes it resolve at all if it is not, and it is the only
    // one that survives this player closing the game. Publishing both is not
    // waste: the host counts the first to arrive and the lobby's submission
    // state makes the second a no-op.
    if (mpLongForm() && mpPublishOrders(turn, orders)) {
        m_mpWaitingForTurn = true;
        mpNote("Orders sent. You can close the game -- the turn resolves when "
               "the host next runs.");
        return;
    }

    // Not long-form, or the store would not take them. With no connection
    // either, nothing has been sent anywhere and saying so is the only honest
    // answer -- a player who believes they have moved and has not is the worst
    // outcome this code can produce.
    if (!m_netSession) {
        mpNote("Your orders could not be sent: this game is not connected and "
               "has no turn store to leave them in.", true);
        return;
    }

    m_mpWaitingForTurn = true;
    m_mpSentOrders = orders;
    m_mpSentOrdersTurn = turn;
    m_mpSentOrdersAtMs = (long long)(GetTime() * 1000.0);
    m_mpResentOrders = false;
    mpNote(T("Orders sent. Waiting for the other players..."));
}

Game::OrdersAck Game::mpOrdersAckStep(bool submitted, bool alreadyResent,
                                      long long waitedMs) {
    // Six seconds, twice. Long enough that an ordinary turn's roster update
    // has arrived, short enough to still be inside the turn it is about.
    constexpr long long kResendAfterMs = 6000;
    if (submitted) return OrdersAck::Settled;
    if (waitedMs < kResendAfterMs) return OrdersAck::Waiting;
    return alreadyResent ? OrdersAck::GiveUp : OrdersAck::Resend;
}

void Game::mpCheckOrdersAcked() {
    if (!m_netSession || m_mpSentOrders.empty()) return;

    // The host says who has submitted, every time the lobby changes. Our own
    // row is the acknowledgement; there is no other.
    bool submitted = false;
    const uint16_t me = m_netSession->welcome().peerId;
    for (const NetPeer& p : m_netSession->roster())
        if (p.peerId == me) { submitted = p.submitted; break; }

    const long long nowMs = (long long)(GetTime() * 1000.0);
    switch (mpOrdersAckStep(submitted, m_mpResentOrders, nowMs - m_mpSentOrdersAtMs)) {
        case OrdersAck::Settled:
            m_mpSentOrders.clear();
            break;
        case OrdersAck::Waiting:
            break;
        case OrdersAck::Resend:
            m_mpResentOrders = true;
            m_mpSentOrdersAtMs = nowMs;
            if (!m_netSession->submitOrders(m_mpSentOrdersTurn, m_mpSentOrders))
                mpNote("Your orders could not be sent: " + m_netSession->error(), true);
            break;
        case OrdersAck::GiveUp:
            // Twice is enough to stop pretending. The turn may still resolve
            // with the AI playing this country, and a player who knows that
            // can act; one who is told "waiting for the other players" cannot.
            m_mpSentOrders.clear();
            mpNote("The host has not acknowledged your orders. If the turn resolves "
                   "without them, your country will be played for you.", true);
            break;
    }
}

long long Game::mpDeadlineLeft(uint16_t peerId, long long nowMs) const {
    if (mpTurnSeconds() <= 0) return -1;            // no timer at all
    const auto it = m_mpDeadlineMs.find(peerId);
    if (it == m_mpDeadlineMs.end()) return -1;
    return std::max(0LL, it->second - nowMs);
}

bool Game::mpAmReady() const {
    if (mpIsClient()) return m_mpWaitingForTurn;
    if (mpIsHost() && m_mpTurns && m_mpTurns->running()) {
        const LobbyMember* me =
            m_netHost->lobby().find(m_netHost->lobby().hostPeerId());
        return me && me->submitted &&
               me->submittedTurn == m_mpTurns->turnNumber();
    }
    return false;
}

void Game::mpUnready() {
    if (mpIsClient()) {
        m_netSession->withdrawOrders((uint32_t)m_turnNumber + 1);
        m_mpWaitingForTurn = false;
        mpNote("Not ready. Your orders were taken back -- change them and press "
               "Ready again.");
        return;
    }
    if (mpIsHost() && m_mpTurns && m_mpTurns->running()) {
        m_netHost->lobby().withdrawOrders(m_netHost->lobby().hostPeerId(),
                                          m_mpTurns->turnNumber());
        m_netHost->broadcastLobby();
        mpNote(T("Not ready. The turn will wait for you again."));
    }
}

void Game::mpHostReady() {
    if (!mpIsHost() || !m_mpTurns) { mpHostTurnUpdate(); return; }
    if (m_netHost->lobby().state() != NetSessionState::Game) return;

    // Recorded against the host's own seat, with an EMPTY payload: the host's
    // orders were applied to this world as they were given, so there is
    // nothing to replay. What was missing was the lobby being told, which is
    // what everyone else's "waiting for..." is computed from.
    const uint16_t me = m_netHost->lobby().hostPeerId();
    const uint32_t turn = m_mpTurns->turnNumber();
    if (m_netHost->lobby().find(me))
        m_netHost->lobby().submitOrders(me, turn, {});
    m_netHost->broadcastLobby();

    mpHostTurnUpdate();
    if (m_netHost && m_mpTurns && m_mpTurns->running()) {
        const std::vector<uint16_t> waiting =
            m_netHost->lobby().missingSubmissions(m_mpTurns->turnNumber());
        if (!waiting.empty())
            mpNote("Your orders are in. Waiting for " +
                   std::to_string(waiting.size()) + " more player(s).");
    }
}

void Game::mpForceResolve() {
    if (!mpIsHost() || !m_mpTurns || !m_mpTurns->running()) return;
    // The host's own orders count as given -- pressing this IS the host
    // saying so -- and everyone still missing is handled by the substitution
    // rule, exactly as a timer running out would have handled them.
    const uint16_t me = m_netHost->lobby().hostPeerId();
    if (m_netHost->lobby().find(me))
        m_netHost->lobby().submitOrders(me, m_mpTurns->turnNumber(), {});
    mpNote(T("Resolving now without the remaining players."));
    mpResolveTurn();
}

Game::TurnRunnerConfig Game::mpTurnRunnerConfig() const {
    // WHAT THE HOST ACTUALLY CHOSE. `absent` was left at its default, so the
    // AI played for a missing player in every game ever hosted -- while the
    // rules tab said "their country sits idle", the lobby carried that answer
    // to every client in the welcome, and every client's screen repeated it.
    return {(uint32_t)mpTurnSeconds(), m_mpAbsent == 0 ? 0 : 1};
}

void Game::mpHostTurnUpdate() {
    if (!mpIsHost()) return;
    if (m_netHost->lobby().state() != NetSessionState::Game) return;

    if (!m_mpTurns) {
        m_mpTurns = new TurnRunner();
        const TurnRunnerConfig want = mpTurnRunnerConfig();
        TurnRunner::Config c;
        c.turnSeconds = want.turnSeconds;
        c.absent = want.absentIsIdle ? NetAbsent::Idle : NetAbsent::Ai;
        m_mpTurns->configure(c);
    }

    const long long nowMs = (long long)(GetTime() * 1000.0);

    if (!m_mpTurns->running()) {
        const uint32_t next = (uint32_t)m_turnNumber + 1;
        const int secs = mpTurnSeconds();

        // ── HOW LONG THIS TURN GETS, IN REAL TIME ──
        //
        // A turn that was open when the server stopped keeps the deadline it
        // was announced with: a restart gives nobody an extra day. One that
        // ran out meanwhile gets a short grace for people to reconnect and is
        // then resolved once. Otherwise the schedule decides -- a plain
        // interval, or a fixed time of day. See TurnClock.h.
        const int64_t wallNow = turnclock::nowEpochMs();
        int64_t remaining = 0;
        if (secs > 0) {
            const int64_t resumed = m_mpResumeTurn == next
                ? turnclock::resumeRemainingMs(m_mpResumeDeadlineMs, wallNow, m_mpResumeGraceMs)
                : -1;
            remaining = resumed >= 0
                ? resumed
                : turnclock::nextDeadline(wallNow, (uint32_t)secs, m_mpTurnAnchor) - wallNow;
        }
        m_mpResumeTurn = 0;
        m_mpResumeDeadlineMs = 0;

        m_mpTurns->beginTurnWithRemaining(next, nowMs, remaining);
        m_mpTurnDeadlineEpochMs = secs > 0 ? wallNow + remaining : 0;
        m_netHost->beginTurn(next, turnclock::clampForWire(m_mpTurns->remainingMs(nowMs)));
        // Everyone starts this turn with what the turn has.
        m_mpDeadlineMs.clear();
        if (secs > 0)
            for (const NetPeer& p : m_netHost->lobby().roster())
                if (!p.spectator && p.countryId != 0)
                    m_mpDeadlineMs[p.peerId] = nowMs + remaining;

        // Orders that were in before the restart. AFTER beginTurn, which
        // clears every submission as a new turn should.
        if (m_mpResumeOrders && m_mpResumeOrders->turn == next) {
            int restored = 0;
            for (const PendingOrder& o : m_mpResumeOrders->entries)
                if (m_netHost->lobby().restoreSubmission(o.psid, next, o.orders, o.malformed))
                    restored++;
            if (restored) m_netHost->broadcastLobby();
        }
        m_mpResumeOrders.reset();
        mpSaveSeats();
        mpSavePendingOrders();
        return;
    }

    // Somebody who arrived after the turn opened gets the whole allowance from
    // when they arrived, not what happens to be left of everyone else's.
    if (mpTurnSeconds() > 0) {
        for (const NetPeer& p : m_netHost->lobby().roster()) {
            if (p.spectator || p.countryId == 0) continue;
            if (m_mpDeadlineMs.find(p.peerId) == m_mpDeadlineMs.end())
                m_mpDeadlineMs[p.peerId] = nowMs + (long long)mpTurnSeconds() * 1000;
        }
    }

    // Resolve as soon as everyone has spoken, rather than sitting out the rest
    // of a countdown nobody is waiting on.
    const uint32_t turn = m_mpTurns->turnNumber();
    const std::vector<uint16_t> missing = m_netHost->lobby().missingSubmissions(turn);

    // Everyone is either in, or has run out of their own time. Waiting on
    // somebody whose clock expired ten minutes ago helps nobody -- and with
    // per-player clocks the last one to expire is what the turn waits for,
    // which is not the same as one shared countdown.
    bool allSettled = true;
    for (const uint16_t peer : missing) {
        const long long left = mpDeadlineLeft(peer, nowMs);
        if (left != 0) { allSettled = false; break; }
    }
    const bool timeUp = mpTurnSeconds() > 0 && m_mpTurns->due(nowMs);
    if (allSettled || timeUp) mpResolveTurn();
}

void Game::mpResolveTurn() {
    if (!mpIsHost() || !m_mpTurns) return;

    const uint32_t turn = m_mpTurns->turnNumber();

    // What each seat gets: its own orders, or the AI standing in. TurnRunner
    // decides, and says WHY, so the announcement is not guesswork.
    const std::vector<TurnResolution> resolutions =
        m_mpTurns->resolve(m_netHost->lobby(), turn);

    for (const TurnResolution& r : resolutions) {
        if (r.countryId == 0) continue;
        if (r.usePlayerOrders) {
            mpApplyOrders(r.countryId, r.orders);
        }
        // Anything substituted is ANNOUNCED, with the reason TurnRunner gave.
        // A country that silently behaves differently is worse than one that
        // explains itself -- and "the AI played you" is the single thing a
        // player most needs told.
        if (r.substitution != NetSubstitution::None) {
            m_netHost->announceSubstitution(r.countryId, r.substitution, r.announcement);
        }
    }

    // What nobody answered. After every seat's orders, so an answer that came
    // is applied rather than overtaken; before processTurn, so a call to arms
    // that lapses does so before the war it was about is fought again.
    {
        std::unordered_map<int, bool> aiPlays;
        for (const TurnResolution& r : resolutions)
            if (r.countryId != 0) aiPlays[r.countryId] = r.aiPlays;
        mpExpireInbox(aiPlays);
    }

    // Every seat the AI is NOT standing in for, so processTurn leaves those
    // countries to their players (or, under "absent: idle", to nobody).
    m_mpHumanCids.clear();
    for (const TurnResolution& r : resolutions)
        if (r.countryId != 0 && !r.aiPlays) m_mpHumanCids.insert(r.countryId);

    // The host's own orders are already in this world; it never submitted them
    // to itself.
    m_mpTurns->stop();
    processTurn();
    m_mpHumanCids.clear();

    // processTurn() appended the delta to the save; send exactly that, so what
    // players apply is what the host recorded rather than a second computation
    // of the same turn.
    if (!m_currentSavePath.empty()) {
        const TurnDelta delta = SaveManager::readTurn(m_currentSavePath, (int)turn);
        std::vector<uint8_t> packed = SaveManager::packTurn(delta);
        if (!packed.empty() && m_fogOfWar) {
            // Fog of war: no broadcast. Each seat is sent what it can see, and
            // nothing goes to the long-form store, which anyone can read.
            fogSendTurn(turn, delta);
            // What a fog seat was asked, alone in a TurnState of its own: the
            // world state is everybody's, the requests are its.
            for (const NetPeer& p : m_netHost->lobby().roster()) {
                if (!p.connected || p.countryId == 0 ||
                    p.peerId == m_netHost->lobby().hostPeerId())
                    continue;
                const nlohmann::json inbox = mpInboxJsonFor(p.countryId);
                if (inbox.empty()) continue;
                const std::string text = nlohmann::json{{"inbox", inbox}}.dump();
                m_netHost->sendTurnStateTo(p.peerId, turn,
                                           std::vector<uint8_t>(text.begin(), text.end()));
            }
            mpPostMailToPlayers(m_turnNumber);
        } else if (!packed.empty()) {
            m_netHost->broadcastDelta(turn, packed);
            // The middle-state overlay's data for the same turn, in its own
            // message so an older client simply ignores it. Sent after the
            // delta: it describes the turn the delta just applied, and a client
            // that has not applied it has nothing to draw the orders on.
            {
                std::vector<uint8_t> orders = mpSerializeTurnOrders();
                if (!orders.empty()) m_netHost->broadcastTurnOrders(turn, orders);
            }
            // And what the delta does not carry: wars, peace, identities,
            // rebel states. After the delta, which it describes the result of.
            //
            // ONE STATE PER PLAYER PER TURN, NEVER TWO. A client holds a single
            // TurnState and the second would replace the first, so a seat that
            // has been asked something gets the state WITH its requests in
            // place of the broadcast -- and when nobody has been asked
            // anything, the broadcast goes out exactly as it always did.
            {
                const std::vector<uint8_t> state = mpTurnStatePayload();
                bool anyAsked = false;
                for (const NetPeer& p : m_netHost->lobby().roster())
                    if (p.connected && p.countryId && m_mpInbox.count(p.countryId) &&
                        !m_mpInbox[p.countryId].empty())
                        anyAsked = true;
                bool sent = !state.empty();
                if (sent && !anyAsked) {
                    sent = m_netHost->broadcastTurnState(turn, state);
                } else if (sent) {
                    for (const NetPeer& p : m_netHost->lobby().roster()) {
                        if (!p.connected || p.peerId == m_netHost->lobby().hostPeerId()) continue;
                        std::vector<uint8_t> mine = state;
                        if (p.countryId) mpWithInbox(mine, p.countryId);
                        // Too big with the requests in: the state without them,
                        // rather than nothing. The requests lapse; the world is
                        // still right.
                        if (!m_netHost->sendTurnStateTo(p.peerId, turn, mine) &&
                            !m_netHost->sendTurnStateTo(p.peerId, turn, state))
                            sent = false;
                    }
                }
                if (!state.empty() && !sent)
                    mpNote("This turn's diplomacy was too large to send to players.", true);
            }
            // The post, after the turn it arrived on: each letter to the one
            // player whose country it is addressed to.
            mpPostMailToPlayers(m_turnNumber);
            // And to the store, for everyone who was not connected to hear it.
            // Long-form only, and the same bytes -- a player who catches up
            // next week applies exactly what the players who were here did.
            mpPublishTurn(turn, packed);
        }
    }
    m_netHost->lobby().clearSubmissions();
    m_mpDeadlineMs.clear();
    m_mpTurnDeadlineEpochMs = 0;
    // Those orders are in the world now; keeping them would replay them into
    // the next turn after a restart.
    PendingOrdersBook::remove(m_currentSavePath);

    // Asked for during the turn, done now: the world has just been written and
    // every player has the same delta, so this is the one moment when going
    // back to the lobby loses nobody anything.
    if (m_mpReturnAfterTurn) {
        m_mpReturnAfterTurn = false;
        // The world was already written by the turn that just resolved --
        // appendTurn does it as part of resolving -- so only the seating needs
        // saying, and it is what makes "Continue a game" find these players.
        mpSaveSeats();
        m_netHost->returnToLobby();
        m_mpPage = MpPage::Lobby;
        m_currentScreen = SCREEN_MULTIPLAYER;
        mpNote("Back in the lobby, and the game is saved. Continue it later "
               "from Host a game -> Continue a game.");
    }

    // Who holds what, written beside the save every turn. A campaign is
    // abandoned far more often than it is closed politely -- a crash, a closed
    // laptop -- so this cannot wait until shutdown to be durable.
    mpSaveSeats();
}

Game::DeltaStep Game::mpDeltaStep(bool worldLoading, bool haveWorld,
                                  uint32_t arrived, int currentTurn) {
    // A world on its way: hold the turn rather than applying it to the world
    // being replaced, or dropping it because the new one is not here yet.
    if (worldLoading) return DeltaStep::Queue;
    if (!haveWorld) return DeltaStep::Resync;
    const uint32_t expected = (uint32_t)currentTurn + 1;
    if (arrived == expected) return DeltaStep::Apply;
    // Already played: a duplicate, or one the snapshot we were just sent
    // already contained. Applying it again would move every army twice.
    if (arrived <= (uint32_t)currentTurn) return DeltaStep::Ignore;
    // A gap. Nothing here can reconstruct what is missing, so ask for the
    // world rather than carry on in a game of our own.
    return DeltaStep::Resync;
}

void Game::mpDrainQueuedDeltas() {
    if (m_mpQueuedDeltas.empty()) return;
    // In turn order, whatever order they arrived in.
    std::sort(m_mpQueuedDeltas.begin(), m_mpQueuedDeltas.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    auto queued = std::move(m_mpQueuedDeltas);
    m_mpQueuedDeltas.clear();
    for (auto& [turn, bytes] : queued) mpApplyDelta(turn, bytes);
}

void Game::mpApplyDelta(uint32_t turnNumber, const std::vector<uint8_t>& payload) {
    switch (mpDeltaStep(m_mpLoad != MpLoad::None, !m_provinceCountryLookup.empty(),
                        turnNumber, m_turnNumber)) {
        case DeltaStep::Apply:
            break;
        case DeltaStep::Queue:
            // Bounded: a client that is loading for long enough to fall this
            // far behind is going to ask for the world anyway.
            if (m_mpQueuedDeltas.size() < 64)
                m_mpQueuedDeltas.emplace_back(turnNumber, payload);
            return;
        case DeltaStep::Ignore:
            return;
        case DeltaStep::Resync: {
            // Once every few seconds at most, and the host answers at most as
            // often (see NetMsg::ResyncRequest).
            const double now = GetTime();
            if (m_netSession && now - m_mpLastResyncAsk > 5.0) {
                m_mpLastResyncAsk = now;
                m_netSession->requestWorld();
                mpNote("This turn does not follow the last one, so the world has "
                       "been asked for again.", true);
            }
            return;
        }
    }

    TurnDelta delta;
    if (!SaveManager::unpackTurn(payload.data(), payload.size(), delta)) {
        mpNote(T("The server sent a turn this build could not read."), true);
        return;
    }
    applyTurnDelta(delta, false);   // see applyTurnDelta: the trailer is the host's
    synthesizeMissingRebels();
    rebuildOwnershipPixels();
    reloadBorders();

    m_turnNumber = (int)turnNumber;
    m_mpWaitingForTurn = false;
    // What this seat can see now. The host computed the same for itself; a
    // client never runs processTurn, so it is done here.
    recomputeFog();
    // A client never runs processTurn; this is its end of turn.
    achTurnSnapshot(true);
    // Our own letters went with it: the host posted its copies, and these
    // are history now -- no longer ours to change.
    if (m_playerCountryId > 0) mailbox(m_playerCountryId).deliver(m_turnNumber);

    // The orders just resolved; they are not pending any more.
    //
    // ── AND A VOYAGE STILL ENDS HERE, WHICH IS THE ONE PLACE IT SHOULD NOT ──
    //
    // A ship move order now carries a route and survives the turn, so locally a
    // single click sails a fleet across an ocean over as many turns as it
    // takes. A remote player gets the routing -- the host plans and follows the
    // path when it ingests the order, so the fleet rounds coasts instead of
    // grinding at them -- but not the persistence: this line drops the order,
    // so they must re-click each turn exactly as they do today. No regression,
    // and the gap is deliberate rather than overlooked.
    //
    // Keeping the order across a turn instead is not safe as things stand.
    // Orders name a hull by INDEX into m_ships, and applyTurnDelta above has
    // just replaced m_ships wholesale from the host -- so an order held over
    // would be pointing into a list that has been renumbered underneath it,
    // which is the same class of bug forgetShipOrders exists to prevent
    // locally. The two honest fixes are a stable per-hull id, or the host
    // returning the surviving orders in the turn delta (a wire-format change,
    // and SaveManager::packTurn is versioned). Either is a change to the
    // protocol and belongs with one, not smuggled in here.
    m_pendingMoveOrders.clear();
    m_pendingMonumentMoves.clear();
    m_pendingDisbandOrders.clear();
    m_pendingWithdraws.clear();
    m_pendingArtilleryOrders.clear();
    m_pendingShipMoveOrders.clear();
    m_pendingShipEngageOrders.clear();
    m_pendingShipBombardOrders.clear();
    m_pendingScrapShips.clear();
    // Market orders settled on the host with the turn; auto-buys and the dial
    // stay, and come back in the state behind this.
    m_marketOrders.clear();
    // And the choices that went with them: doctrines, diplomacy, claims and
    // answers. Whatever the host made of them is in the TurnState behind this.
    mpClearSentChoices();

    recordIncomeSnapshot();
    // The rest of this turn, if it arrived before the turn itself did.
    mpApplyHeldTurnState();
}

// ------------------------------------------------- inviting, and being found --

namespace {

/**
 * This machine's address on the local network, or empty.
 *
 * Only ever used to fill in an invite the host is about to hand out
 * deliberately. Nothing sends it anywhere on its own.
 */
std::string localNetworkAddress() {
#if defined(__EMSCRIPTEN__) || defined(_WIN32)
    return {};
#else
    struct ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0 || !list) return {};

    std::string found;
    for (struct ifaddrs* a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
        if (!(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
        char buf[INET_ADDRSTRLEN] = {0};
        const auto* in = reinterpret_cast<struct sockaddr_in*>(a->ifa_addr);
        if (!inet_ntop(AF_INET, &in->sin_addr, buf, sizeof(buf))) continue;
        // Skip link-local self-assigned addresses: they mean the interface
        // never got a lease, and handing one out sends players nowhere.
        if (strncmp(buf, "169.254.", 8) == 0) continue;
        found = buf;
        break;
    }
    freeifaddrs(list);
    return found;
#endif
}

}  // namespace

std::string Game::mpInviteText() const {
    if (!m_netHost) return {};

    // ── A RELAYED GAME HAS NO ADDRESS, AND MUST NOT INVENT ONE ──
    //
    // This pasted "Address: 127.0.0.1:0" for a relayed host -- a loopback
    // address and a port that was never bound, because nothing is listening.
    // Anyone handed that either fails to connect or, worse, types it in and is
    // told their input is malformed, which points at them rather than at the
    // invite. The code alone IS the invite here, so that is all it says.
    if (m_mpViaRelay) {
        // ── A LINK FIRST, BECAUSE MOST PEOPLE PASTED THIS DO NOT HAVE THE GAME ──
        //
        // A code alone is only usable by somebody who already owns it, has it
        // open, and knows where the join screen is. The link opens the browser
        // build with the code filled in, so the invite works on a stranger --
        // which is the only version of this that grows anything.
        //
        // Only for a RELAYED game. A direct-address game would have to carry
        // the host's address in a URL that gets pasted into group chats, and
        // the panel elsewhere in this file exists precisely to warn about
        // handing that out. The code still follows, for anyone who has it
        // installed already.
        const std::string code = m_netHost->code();
        return "Join my OpenDoctrines game\n"
               "https://opendoctrines.pages.dev/play/?join=" + code + "\n"
               "\n"
               "That link opens it in a browser with the code already in it -- "
               "nothing to install.\n"
               "Already have the game? Code: " + code + ", and leave the address "
               "blank.\n";
    }

    // Both halves, because either alone is useless: the address says WHERE and
    // the code says WHICH GAME. A host pasting only one of them into a chat is
    // the most likely way this goes wrong, so the button hands over both.
    std::string address;
    if (m_mpTunnel && m_mpTunnel->state() == Tunnel::State::Up) {
        address = m_mpTunnel->address();
    } else if (m_mpBindAll) {
        // The real address, not a placeholder. This used to paste the literal
        // text "<your address>", which is no use to anybody in a chat window.
        const std::string lan = localNetworkAddress();
        address = (lan.empty() ? std::string("<this computer's address>") : lan) +
                  ":" + std::to_string(m_netHost->listenPort());
    } else {
        address = "127.0.0.1:" + std::to_string(m_netHost->listenPort());
    }

    std::string out = "Join my OpenDoctrines game\n"
                      "Address: " + address + "\n"
                      "Code:    " + m_netHost->code() + "\n";

    // Somebody on this same machine -- a second client, a playtest -- needs
    // loopback, which is never the address above.
    if (m_mpBindAll)
        out += "\nOn this computer: 127.0.0.1:" +
               std::to_string(m_netHost->listenPort()) + "\n";
    return out;
}

void Game::mpBeginReachTest() {
    if (!m_netHost) return;
    if (m_mpReach == MpReach::Testing) return;

    std::string address;
    if (m_mpTunnel && m_mpTunnel->state() == Tunnel::State::Up)
        address = m_mpTunnel->address();

    if (address.empty()) {
        // Nothing published, so nothing to test. Said plainly rather than
        // reporting a failure that would read as "the game is broken".
        m_mpReach = MpReach::Unreachable;
        m_mpReachNote = m_mpBindAll
            ? "Open to your own network only. People elsewhere cannot reach this "
              "unless you forward the port on your router."
            : "Not published at all -- this is bound to your own computer. Turn on "
              "the tunnel, or forward a port.";
        return;
    }

    if (m_mpReachProbe) { delete m_mpReachProbe; m_mpReachProbe = nullptr; }
    m_mpReachProbe = new WebSocket();

    // Dialled the same way a player would, over the public address. That is the
    // point: it exercises DNS, TLS, the tunnel and this listener, in that order,
    // rather than asserting they are fine.
    if (!m_mpReachProbe->connect(address + "/", false)) {
        m_mpReach = MpReach::Unreachable;
        m_mpReachNote = m_mpReachProbe->error().empty()
            ? "Could not reach the published address." : m_mpReachProbe->error();
        delete m_mpReachProbe;
        m_mpReachProbe = nullptr;
        return;
    }
    m_mpReach = MpReach::Testing;
    m_mpReachNote = T("Checking from outside...");
    m_mpReachTimer = 0.0f;
}

void Game::mpUpdateReachTest() {
    if (m_mpReach != MpReach::Testing || !m_mpReachProbe) return;

    m_mpReachTimer += GetFrameTime();
    const WsState s = m_mpReachProbe->state();

    if (s == WsState::Open) {
        // The handshake completed, which means a stranger's connection would
        // have too. Dropped immediately: this was a question, not a player.
        m_mpReach = MpReach::Reachable;
        m_mpReachNote = T("Reachable from outside. Anyone with the address and code can join.");
    } else if (s == WsState::Closed) {
        m_mpReach = MpReach::Unreachable;
        m_mpReachNote = m_mpReachProbe->error().empty()
            ? T("The published address did not answer. The tunnel may still be starting; try again in a moment.")
            : m_mpReachProbe->error();
    } else if (m_mpReachTimer > 20.0f) {
        m_mpReach = MpReach::Unreachable;
        m_mpReachNote = T("No answer from the published address within 20 seconds.");
    } else {
        return;   // still trying
    }

    m_mpReachProbe->close();
    delete m_mpReachProbe;
    m_mpReachProbe = nullptr;
}

// -------------------------------------------------- who the turn waits on ----
//
// A network turn that has not moved is either waiting on somebody or broken,
// and from the outside those look identical. This says which, by name, with
// the time left -- and gives the host the one control that was missing: go
// now, without the stragglers.

void Game::drawMpTurnPanel(int x, int bottomY) {
    const bool host = mpIsHost();
    if (!host && !mpIsClient()) return;

    const std::vector<NetPeer> roster = host ? m_netHost->lobby().roster()
                                             : m_netSession->roster();
    if (roster.empty()) return;

    // Rows for players only. A spectator is not somebody the turn waits on.
    std::vector<const NetPeer*> players;
    for (const NetPeer& p : roster)
        if (!p.spectator && p.countryId != 0) players.push_back(&p);
    if (players.empty()) return;

    const int rowH = 20, w = 320;
    const int headH = 46;
    const bool voice = !m_mpVoiceLink.empty();
    const int hostRow = (host || voice) ? 30 : 0;
    // A player's own say in what happens to their country while they are away.
    const bool seated = !host && m_playerCountryId > 0;
    const int awayRow = seated ? 24 : 0;
    const int h = headH + (int)players.size() * rowH + 8 + awayRow + hostRow;
    const int top = bottomY - h;

    DrawRectangleRounded({(float)x, (float)top, (float)w, (float)h}, 0.06f, 8,
                         Color{16, 18, 24, 232});
    DrawRectangleRoundedLines({(float)x, (float)top, (float)w, (float)h}, 0.06f, 8,
                              Color{70, 80, 100, 190});

    // The clock, in words rather than a raw count -- a long-form game's
    // remaining time is hours, and "6142" is not a number anyone can read.
    // A client's turn length is NOT its own config -- that belongs to whoever
    // is hosting. It comes from the host with the turn, anchored on arrival.
    const long long nowMs = (long long)(GetTime() * 1000.0);
    std::string clock;
    if (host && m_mpTurns && m_mpTurns->running() && mpTurnSeconds() > 0) {
        const int left = (int)(m_mpTurns->remainingMs(nowMs) / 1000);
        clock = left > 0 ? durationWords(left) + " left" : "time is up";
    } else if (!host && m_mpTurnEndsAtMs > 0) {
        const long long ms = m_mpTurnEndsAtMs - nowMs;
        clock = ms > 0 ? durationWords((int)(ms / 1000)) + " left" : "time is up";
    } else {
        clock = "No timer -- waiting for everyone";
    }
    const bool noTimer = clock.rfind("No timer", 0) == 0;
    DrawText(T("This turn"), x + 10, top + 8, 15, Color{200, 210, 225, 255});
    DrawText(clock.c_str(), x + 10, top + 26, 13,
             noTimer ? Color{195, 180, 135, 255} : Color{150, 190, 205, 255});

    int ry = top + headH;
    const uint32_t turn = host && m_mpTurns ? m_mpTurns->turnNumber()
                                            : (uint32_t)m_turnNumber + 1;
    for (const NetPeer* p : players) {
        const bool in = p->submitted;
        const Country* c = m_countries.getCountry((int)p->countryId);
        std::string label = p->name.empty() ? std::string("someone") : p->name;
        if (c) label += "  (" + c->name + ")";

        // Disconnected but submitted is DONE, not missing: they did their part
        // and closed the game, which with a long turn is ordinary.
        //
        // Everyone else shows THEIR OWN remaining time. A latecomer's clock
        // started when they arrived, so one shared countdown would have
        // reported a deadline that was never theirs.
        std::string mark;
        Color markColor;
        if (in) {
            mark = "ready";
            markColor = Color{130, 195, 150, 255};
        } else {
            const long long left =
                host ? mpDeadlineLeft(p->peerId, nowMs)
                     : (m_mpTurnEndsAtMs > 0
                            ? std::max(0LL, m_mpTurnEndsAtMs - nowMs) : -1);
            if (left == 0) {
                mark = "out of time";
                markColor = Color{205, 155, 125, 255};
            } else if (left > 0) {
                mark = durationWords((int)(left / 1000)) + " left";
                markColor = left < 30000 ? Color{215, 175, 120, 255}
                                         : Color{165, 180, 200, 255};
            } else {
                mark = p->connected ? "thinking" : "away";
                markColor = p->connected ? Color{170, 175, 190, 255}
                                         : Color{195, 150, 130, 255};
            }
        }
        // The name gets what the mark leaves. A fixed 30 characters ran a long
        // one -- "Printed (Cooperative of Ukraine)" -- under "16 seconds left".
        const int markW = MeasureText(mark.c_str(), 12);
        const int room = w - 20 - markW - 10;
        if (MeasureText(label.c_str(), 13) > room) {
            int n = odText::charCount(label);
            while (n > 4 && MeasureText((odText::firstChars(label, n) + "...").c_str(), 13) > room) --n;
            label = odText::firstChars(label, n) + "...";
        }
        DrawText(label.c_str(), x + 10, ry + 3, 13,
                 in ? Color{150, 200, 165, 255} : Color{200, 200, 210, 255});
        DrawText(mark.c_str(), x + w - markW - 10, ry + 4, 12, markColor);
        ry += rowH;
    }
    (void)turn;

    // ── IF I MISS THE DEADLINE ──
    //
    // The host's rule hands a missed turn to its AI, which then declares wars
    // and moves armies in your name. This is the player's way out of that for
    // their own country: missed turns leave it idle instead. Pressing Ready
    // with no orders already means "do nothing this turn"; this is for the
    // turns you are not there to press it. Sent to the host (AwayPolicy) and
    // kept with the seat across a server restart.
    if (seated) {
        const Rectangle row{(float)(x + 8), (float)(ry + 2), (float)(w - 16), 20.0f};
        const bool hov = !m_paused && CheckCollisionPointRec(getMouse(), row);
        const Rectangle box{row.x + 2, row.y + 4, 12.0f, 12.0f};
        const Color accent = hexToColor(m_config.accent());
        DrawRectangleRoundedLines(box, 0.2f, 4,
            m_config.mpAwayIdle ? accent : Color{120, 130, 150, 200});
        if (m_config.mpAwayIdle)
            DrawRectangleRounded({box.x + 2, box.y + 2, box.width - 4, box.height - 4},
                                 0.2f, 4, accent);
        DrawText(T("If I miss the deadline, do nothing"), (int)(box.x + 18), (int)row.y + 5, 12,
                 hov ? WHITE : Color{190, 196, 210, 255});
        if (hov) m_uiHint = T("Otherwise the host's AI plays your country for any turn you miss");
        if (hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            Audio::get().playSfx("click_soft");
            m_config.mpAwayIdle = !m_config.mpAwayIdle;
            m_config.save(m_configPath);
            if (m_netSession) m_netSession->sendAwayPolicy(m_config.mpAwayIdle);
        }
        ry += awayRow;
    }

    // ── the buttons along the bottom ──
    //
    // Host: resolve now, and the host tools (kick, ban, release a seat, seat a
    // spectator) which were written in full and never reachable in game. Every
    // player: the voice chat the host offers, if any.
    const Vector2 bm = getMouse();
    const bool released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && !m_paused;
    float bx = (float)(x + 10);
    const float bw = host && voice ? (w - 30) / 3.0f : host ? (w - 25) / 2.0f : (float)(w - 20);
    auto smallButton = [&](const char* label, Color fill, Color line) {
        const Rectangle r{bx, (float)(ry + 4), bw, 24.0f};
        const bool hov = CheckCollisionPointRec(bm, r);
        DrawRectangleRounded(r, 0.15f, 6, hov ? ColorBrightness(fill, 0.25f) : fill);
        DrawRectangleRoundedLines(r, 0.15f, 6, line);
        int fs = 12;
        const std::string fit = odText::fitToWidth(label, (int)r.width - 8, fs, 9);
        DrawText(fit.c_str(), (int)r.x + ((int)r.width - MeasureText(fit.c_str(), fs)) / 2,
                 (int)r.y + 6, fs, Color{225, 225, 230, 255});
        bx += bw + 5;
        return hov && released;
    };
    if (host) {
        if (smallButton(m_mpHostConsoleOpen ? "Close host tools" : "Host tools",
                        Color{36, 46, 62, 228}, Color{110, 140, 180, 190}))
            m_mpHostConsoleOpen = !m_mpHostConsoleOpen;
    }
    if (voice) {
        // Opens the host's own voice server in the browser. The game carries
        // no audio and has no part in the call -- see docs/tournaments.md.
        if (smallButton(("Voice: " + netVoiceLinkHost(m_mpVoiceLink)).c_str(),
                        Color{40, 38, 66, 228}, Color{140, 130, 200, 190}))
            odlink::open(m_mpVoiceLink);
    }
    if (host && m_mpHostConsoleOpen) drawMpHostConsole(x + w + 10, std::max(60, top - 120));

    if (host) {
        const Vector2 m = getMouse();
        const Rectangle go{bx, (float)(ry + 4), bw, 24.0f};
        const bool hov = CheckCollisionPointRec(m, go);
        DrawRectangleRounded(go, 0.15f, 6, hov ? Color{78, 62, 36, 235}
                                               : Color{52, 44, 30, 225});
        DrawRectangleRoundedLines(go, 0.15f, 6, Color{170, 140, 90, 190});
        const char* t = "Resolve now";
        odText::fitAudit(t, (int)go.width - 8, 12, "mp resolve-now button");
        int mfs_mp_resolve_now_button = 12;
        const std::string mfit_mp_resolve_now_button = odText::fitToWidth(t, (int)go.width - 8, mfs_mp_resolve_now_button, 9);
        DrawText(mfit_mp_resolve_now_button.c_str(), (int)go.x + ((int)go.width - MeasureText(mfit_mp_resolve_now_button.c_str(), mfs_mp_resolve_now_button)) / 2,
                 (int)go.y + 6, mfs_mp_resolve_now_button, Color{225, 205, 165, 255});
        if (hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && !m_paused)
            mpForceResolve();
    }
}

// ------------------------------------------------------ the host's console ---
//
// Everything a host needs in order to answer "what is my server doing, and
// who is on it" without leaving the game -- and the two controls that only
// make sense mid-game: give up a seat nobody is coming back to, and stop
// waiting.
//
// Deliberately read-mostly. Settings that change how the table is played
// belong in the lobby, where everyone can see them change; this panel is for
// running the thing.

void Game::drawMpHostConsole(int x, int top) {
    if (!m_netHost) return;

    const int w = 380;
    const std::vector<NetPeer> roster = m_netHost->lobby().roster();
    const long long nowMs = (long long)(GetTime() * 1000.0);

    const int rowH = 22;
#ifdef OD_ENABLE_ODMCL
    const int xpH = 44;     // the cross-play button below
#else
    const int xpH = 0;
#endif
    const int h = 186 + (int)roster.size() * rowH + 162 + xpH;
    DrawRectangleRounded({(float)x, (float)top, (float)w, (float)h}, 0.04f, 8,
                         Color{14, 16, 22, 238});
    DrawRectangleRoundedLines({(float)x, (float)top, (float)w, (float)h}, 0.04f, 8,
                              Color{75, 88, 110, 200});

    int y = top + 12;
    DrawText(T("Your server"), x + 14, y, 19, Color{205, 218, 235, 255});
    y += 26;

    // ---- what this server is ------------------------------------------------
    auto line = [&](const std::string& label, const std::string& value, Color c) {
        DrawText(label.c_str(), x + 14, y, 13, Color{135, 145, 162, 255});
        DrawText(value.c_str(), x + 150, y, 13, c);
        y += 18;
    };

    line("Invite code", m_netHost->code().empty() ? "--"
             : (m_config.streamSafe ? streamsafe::maskSecret(m_netHost->code())
                                    : m_netHost->code()),
         Color{200, 215, 235, 255});

    std::string where;
    Color whereColor{190, 200, 215, 255};
    if (m_mpTunnel && m_mpTunnel->state() == Tunnel::State::Up) {
        where = m_mpTunnel->address();
        whereColor = Color{150, 205, 170, 255};
    } else if (m_mpBindAll) {
        where = "your network, port " + std::to_string(m_netHost->listenPort());
    } else {
        where = "this computer only, port " + std::to_string(m_netHost->listenPort());
        whereColor = Color{200, 185, 140, 255};
    }
    if (odText::charCount(where) > 34) where = odText::firstChars(where, 33) + "...";
    line("Reachable at", where, whereColor);

    line("Turn", std::to_string(m_turnNumber), Color{190, 200, 215, 255});
    line("Turn length", mpTurnSeconds() == 0 ? "no timer"
                                             : durationWords(mpTurnSeconds()),
         mpTurnSeconds() == 0 ? Color{200, 185, 140, 255}
                              : Color{190, 200, 215, 255});

    int seated = 0, here = 0;
    for (const NetPeer& p : roster) {
        if (p.countryId != 0 && !p.spectator) seated++;
        if (p.connected) here++;
    }
    line("Players", std::to_string(here) + " here of " + std::to_string(seated) +
                    " seated  (max " + std::to_string(m_mpMaxPlayers) + ")",
         Color{190, 200, 215, 255});

    const std::vector<const LobbyMember*> watching = m_netHost->lobby().spectators();
    line("Watching", watching.empty() ? "nobody"
                                      : std::to_string(watching.size()) +
                                        (watching.size() == 1 ? " spectator"
                                                              : " spectators"),
         watching.empty() ? Color{135, 145, 162, 255} : Color{175, 195, 215, 255});

    if (!m_netHost->lobby().bans().empty())
        line("Barred", std::to_string(m_netHost->lobby().bans().size()) + " account(s)",
             Color{190, 155, 145, 255});

    y += 6;
    DrawRectangle(x + 14, y, w - 28, 1, Color{60, 70, 88, 180});
    y += 8;

    // ---- who is on it -------------------------------------------------------
    const Vector2 mouse = getMouse();
    const bool pressed = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);

    for (const NetPeer& p : roster) {
        const Country* c = m_countries.getCountry((int)p.countryId);
        std::string name = p.name.empty() ? std::string("someone") : p.name;
        if (c) name += "  (" + c->name + ")";
        if (odText::charCount(name) > 26) name = odText::firstChars(name, 25) + "...";
        DrawText(name.c_str(), x + 14, y + 4, 13,
                 p.connected ? Color{205, 212, 225, 255} : Color{150, 156, 170, 255});

        // Moderation, at the row it applies to. Kick and ban are deliberately
        // two buttons: one is "leave", the other is "and stay gone", and a
        // host who only had the second would stop using either.
        // The host's own row has no moderation. Looked up rather than assumed:
        // a dedicated host holds no seat, and find() then returns nothing --
        // dereferenced, that was a crash on the first frame this panel drew.
        const LobbyMember* hostSeat = m_netHost->lobby().find(m_netHost->lobby().hostPeerId());
        if ((!hostSeat || p.psid != hostSeat->psid) && !p.psid.empty() && p.connected) {
            const bool armed = m_mpArmedBan == p.psid;
            const Rectangle kb{(float)(x + w - 128), (float)(y + 1), 54.0f, 19.0f};
            const bool kh = CheckCollisionPointRec(mouse, kb);
            DrawRectangleRounded(kb, 0.2f, 6, kh ? Color{64, 52, 36, 235}
                                                 : Color{42, 38, 30, 215});
            DrawRectangleRoundedLines(kb, 0.2f, 6, Color{140, 120, 90, 185});
            DrawText("kick", (int)kb.x + 13, (int)kb.y + 4, 11,
                     Color{215, 200, 170, 255});
            if (kh && pressed) {
                // Told why, and told they may return: a player who is simply
                // gone assumes the game broke.
                m_netHost->kick(p.peerId,
                    "The host asked you to leave this game. You can rejoin.");
                m_netHost->lobby().evict(p.peerId);
                m_netHost->broadcastLobby();
                m_mpArmedBan.clear();
            }

            const Rectangle bb{(float)(x + w - 70), (float)(y + 1),
                               armed ? 60.0f : 54.0f, 19.0f};
            const bool bh = CheckCollisionPointRec(mouse, bb);
            DrawRectangleRounded(bb, 0.2f, 6,
                                 armed ? (bh ? Color{96, 40, 40, 240}
                                             : Color{76, 34, 34, 232})
                                       : (bh ? Color{62, 40, 40, 235}
                                             : Color{42, 34, 34, 215}));
            DrawRectangleRoundedLines(bb, 0.2f, 6,
                                      armed ? Color{225, 120, 120, 225}
                                            : Color{140, 105, 105, 185});
            DrawText(armed ? "sure?" : "ban", (int)bb.x + (armed ? 11 : 16),
                     (int)bb.y + 4, 11,
                     armed ? Color{245, 190, 190, 255} : Color{215, 175, 175, 255});
            if (bh && pressed) {
                if (armed) {
                    m_netHost->kick(p.peerId,
                        "The host has barred you from this game.");
                    m_netHost->lobby().ban(p.psid);
                    m_netHost->broadcastLobby();
                    mpSaveSeats();
                    m_mpArmedBan.clear();
                } else {
                    m_mpArmedBan = p.psid;   // ask twice; a ban is not undoable by them
                }
            }
            y += rowH;
            continue;
        }

        // A seat nobody is coming back to can be given up from here too --
        // the lobby is not reachable without ending the game.
        if (!p.connected && !p.psid.empty()) {
            const Rectangle rel{(float)(x + w - 84), (float)(y + 1), 70.0f, 19.0f};
            const bool hov = CheckCollisionPointRec(mouse, rel);
            DrawRectangleRounded(rel, 0.2f, 6, hov ? Color{72, 40, 40, 235}
                                                   : Color{44, 34, 34, 215});
            DrawRectangleRoundedLines(rel, 0.2f, 6, Color{140, 105, 105, 190});
            DrawText("release", (int)rel.x + 12, (int)rel.y + 4, 11,
                     Color{215, 175, 175, 255});
            if (hov && pressed && m_netHost->lobby().releaseSeat(p.psid)) {
                m_netHost->broadcastLobby();
                mpSaveSeats();
            }
        } else {
            const long long left = mpDeadlineLeft(p.peerId, nowMs);
            std::string state = p.submitted ? "ready"
                              : left == 0   ? "out of time"
                              : left > 0    ? durationWords((int)(left / 1000)) + " left"
                                            : "thinking";
            DrawText(state.c_str(), x + w - MeasureText(state.c_str(), 12) - 14,
                     y + 5, 12,
                     p.submitted ? Color{135, 195, 155, 255}
                                 : Color{170, 178, 195, 255});
        }
        y += rowH;
    }

    // ---- a seat nobody holds, and somebody who would take it ---------------
    //
    // How a game survives losing a player: the country is not retired, it is
    // offered to whoever has been watching. Countries with no holder come from
    // the world, not the lobby -- the lobby only knows who holds what.
    if (!watching.empty()) {
        std::vector<uint16_t> freeCountries;
        for (const int cid : m_playableCountryIds)
            if (!m_netHost->lobby().holderOf((uint16_t)cid))
                freeCountries.push_back((uint16_t)cid);

        if (!freeCountries.empty()) {
            // WHO, and WHICH -- both chosen, neither assumed. Handing a
            // country to whoever happens to be first in a list is how the
            // wrong person ends up with somebody's empire.
            m_mpSeatWho = std::clamp(m_mpSeatWho, 0, (int)watching.size() - 1);
            m_mpSeatWhich = std::clamp(m_mpSeatWhich, 0, (int)freeCountries.size() - 1);
            const LobbyMember* who = watching[(size_t)m_mpSeatWho];
            const uint16_t cid = freeCountries[(size_t)m_mpSeatWhich];
            const Country* c = m_countries.getCountry((int)cid);

            auto cycler = [&](const std::string& text, float bx, float bw,
                              int& index, int count) {
                const Rectangle r{bx, (float)(y + 6), bw, 22.0f};
                const bool h = CheckCollisionPointRec(mouse, r);
                DrawRectangleRounded(r, 0.18f, 6, h ? Color{40, 48, 62, 238}
                                                    : Color{28, 33, 43, 226});
                DrawRectangleRoundedLines(r, 0.18f, 6, Color{100, 118, 145, 190});
                std::string t = text;
                if (count > 1) t += "  " + std::to_string(index + 1) + "/" +
                                    std::to_string(count);
                if (odText::charCount(t) > 20) t = odText::firstChars(t, 19) + "...";
                DrawText(t.c_str(), (int)r.x + 8, (int)r.y + 5, 11,
                         Color{195, 205, 220, 255});
                if (h && pressed && count > 1) index = (index + 1) % count;
            };

            cycler(who->name.empty() ? "a spectator" : who->name,
                   (float)(x + 14), (float)(w / 2 - 20), m_mpSeatWho,
                   (int)watching.size());
            cycler(c ? c->name : std::to_string(cid),
                   (float)(x + w / 2 + 2), (float)(w / 2 - 16), m_mpSeatWhich,
                   (int)freeCountries.size());
            y += 28;

            const Rectangle sb{(float)(x + 14), (float)(y + 4), (float)(w - 28), 22.0f};
            const bool sh = CheckCollisionPointRec(mouse, sb);
            DrawRectangleRounded(sb, 0.15f, 6, sh ? Color{40, 66, 48, 238}
                                                  : Color{32, 50, 38, 226});
            DrawRectangleRoundedLines(sb, 0.15f, 6, Color{110, 170, 130, 195});
            const char* t = "Seat them";
            odText::fitAudit(t, (int)sb.width - 8, 12, "mp seat button");
            int mfs_mp_seat_button = 12;
            const std::string mfit_mp_seat_button = odText::fitToWidth(t, (int)sb.width - 8, mfs_mp_seat_button, 9);
            DrawText(mfit_mp_seat_button.c_str(), (int)sb.x + ((int)sb.width - MeasureText(mfit_mp_seat_button.c_str(), mfs_mp_seat_button)) / 2,
                     (int)sb.y + 5, mfs_mp_seat_button, Color{190, 225, 200, 255});
            if (sh && pressed &&
                m_netHost->lobby().seatSpectator(who->peerId, cid) ==
                    LobbyDenial::None) {
                m_netHost->broadcastLobby();
                mpSaveSeats();
                mpNote((who->name.empty() ? std::string("A spectator") : who->name) +
                       " is now playing " + (c ? c->name : "that country") + ".");
                m_mpSeatWho = 0;
                m_mpSeatWhich = 0;
            }
            y += 28;
        }
    }

    // ---- stop waiting -------------------------------------------------------
    if (m_mpTurns && m_mpTurns->running()) {
        const Rectangle go{(float)(x + 14), (float)(y + 8), (float)(w - 28), 26.0f};
        const bool hov = CheckCollisionPointRec(mouse, go);
        DrawRectangleRounded(go, 0.15f, 6, hov ? Color{80, 64, 38, 240}
                                               : Color{54, 46, 32, 228});
        DrawRectangleRoundedLines(go, 0.15f, 6, Color{175, 145, 95, 195});
        const char* t = "Resolve this turn now";
        odText::fitAudit(t, (int)go.width - 8, 13, "mp resolve-turn button");
        int mfs_mp_resolve_turn_button = 13;
        const std::string mfit_mp_resolve_turn_button = odText::fitToWidth(t, (int)go.width - 8, mfs_mp_resolve_turn_button, 9);
        DrawText(mfit_mp_resolve_turn_button.c_str(), (int)go.x + ((int)go.width - MeasureText(mfit_mp_resolve_turn_button.c_str(), mfs_mp_resolve_turn_button)) / 2,
                 (int)go.y + 7, mfs_mp_resolve_turn_button, Color{228, 208, 168, 255});
        if (hov && pressed) mpForceResolve();
        y += 32;

        // Stopping AFTER the turn, never during it: orders people have already
        // given would otherwise be thrown away, and they gave them in good
        // faith. The world is written by the resolve either way.
        const Rectangle rb{(float)(x + 14), (float)(y + 6), (float)(w - 28), 24.0f};
        const bool rh = CheckCollisionPointRec(mouse, rb);
        DrawRectangleRounded(rb, 0.15f, 6,
                             m_mpReturnAfterTurn ? Color{44, 60, 76, 238}
                                                 : (rh ? Color{40, 46, 58, 235}
                                                       : Color{30, 34, 44, 224}));
        DrawRectangleRoundedLines(rb, 0.15f, 6,
                                  m_mpReturnAfterTurn ? Color{130, 175, 215, 210}
                                                      : Color{95, 108, 130, 185});
        const char* r = m_mpReturnAfterTurn
            ? "Stopping after this turn (press to cancel)"
            : "Everyone to the lobby after this turn";
        odText::fitAudit(r, (int)rb.width - 8, 12, "mp return-to-lobby button");
        int rfs = 12;
        const std::string rfit = odText::fitToWidth(r, (int)rb.width - 8, rfs, 9);
        DrawText(rfit.c_str(), (int)rb.x + ((int)rb.width - MeasureText(rfit.c_str(), rfs)) / 2,
                 (int)rb.y + 6, rfs,
                 m_mpReturnAfterTurn ? Color{190, 220, 245, 255}
                                     : Color{190, 200, 215, 255});
        if (rh && pressed) m_mpReturnAfterTurn = !m_mpReturnAfterTurn;
    }

#ifdef OD_ENABLE_ODMCL
    // Seat a Greater Diplomacy 5 player: a Mygrant session against this host.
    {
        const MpButton xp = buttonAt((float)(x + 14), (float)(top + h - xpH), (float)(w - 28), 30.0f,
                                     mouse);
        drawButton(xp, crossplay::sessionRunning() ? "Greater Diplomacy 5 player: invite and status"
                                                   : "Seat a Greater Diplomacy 5 player",
                   14, Color{52, 44, 66, 230}, Color{170, 140, 200, 210});
        if (pressed && xp.hovered) mpOpenCrossPlay(true);
    }
#endif
}

// ============================================================== long form ====
//
// A long-form game moves its turns through a store instead of over the
// connection, because the host is expected to be AWAY between them -- for days,
// over a weekend. Players connect straight to the host, so while it is gone
// there is no lobby to reach; the store is the only thing both sides can see.
//
// The asymmetry is the whole design, and it is why there are two paths here
// rather than one:
//
//   the host publishes a turn   PUBLIC and written once. Anyone may read it,
//                               which is what lets people spectate.
//   a player publishes orders   SEALED first, with the session key, so the
//                               store holds ciphertext it cannot read and the
//                               host cannot read early either.
//
// Nothing here decides anything about the game. It moves bytes and hands what
// arrives to the same `Lobby::submitOrders` and `mpApplyDelta` the connected
// path uses -- so a turn that came through the store resolves by exactly the
// code that resolves one that came down a socket.

bool Game::mpLongForm() const {
    if (mpIsHost()) return mpTurnSeconds() == 0;

    // For a player, HOLDING the store details is the answer, because the host
    // only ever sends them for a long-form game. Asking the connection instead
    // would be asking the one thing that is not there when it matters most --
    // the host being away is the whole mode.
    return !m_mpSessionCode.empty() && !m_mpMyPsid.empty();
}

void Game::mpConfigureStore() {
    if (!m_mpStoreRunner) m_mpStoreRunner = new TurnStoreRunner();

    TurnStoreClient::Config c;
    c.kind        = m_mpStoreKind;
    c.issuer      = AccountClient::get().issuer();
    c.token       = AccountClient::get().sessionToken();
    c.sessionCode = m_mpSessionCode;
    m_mpStoreRunner->configure(c);
}

void Game::mpPublishTurn(uint32_t turnNumber, const std::vector<uint8_t>& packed) {
    if (!mpIsHost() || !mpLongForm() || packed.empty()) return;
    if (m_mpStoreKind == TurnStoreKind::Manual) {
        mpManualOfferTurn(turnNumber, packed);
        return;
    }
    if (!m_mpStoreRunner) mpConfigureStore();
    m_mpStoreRunner->publishTurn(turnNumber, packed);
}

bool Game::mpPublishOrders(uint32_t turnNumber, const std::vector<uint8_t>& orders) {
    if (!mpLongForm()) return false;
    if (m_mpMyPsid.empty() || !m_mpSealKey.valid()) return false;

    // Sealed HERE, before it goes anywhere. The store is a bucket that anyone
    // holding a URL can read, and on some backends overwrite -- so what leaves
    // this machine is ciphertext bound to this turn and this player, and a
    // blob that fails to open is treated as no submission rather than
    // half-applied. See TurnSeal.h.
    std::vector<uint8_t> sealed;
    if (!turnSeal(m_mpSealKey, turnNumber, m_mpMyPsid, orders, sealed)) return false;

    // Manual: the same sealed bytes, carried by the player instead of by us.
    // Sealing happens either way -- whatever they paste it into can see it.
    if (m_mpStoreKind == TurnStoreKind::Manual) {
        mpManualOfferOrders(turnNumber, sealed);
        return true;
    }

    if (!m_mpStoreRunner) mpConfigureStore();
    m_mpStoreRunner->publishOrders(turnNumber, m_mpMyPsid, sealed);
    return true;
}

void Game::mpPollStore() {
    if (!m_mpStoreRunner || !mpLongForm()) return;
    if (m_mpStoreKind == TurnStoreKind::Manual) return;

    // Polled on a timer rather than every frame. A store is somebody's server
    // and a turn takes hours; asking sixty times a second would be rude at
    // best, and on the free tier it would spend a day's budget in an afternoon.
    constexpr double kPollSeconds = 5.0;
    const double now = GetTime();
    if (now < m_mpStoreNextPoll) return;
    m_mpStoreNextPoll = now + kPollSeconds;

    // Nothing is asked for twice while the first ask is still out.
    if (m_mpStoreRunner->pending() > 0) return;

    TurnStoreClient probe;
    probe.configure(m_mpStoreRunner->config());

    if (mpIsHost()) {
        // Collect what arrived while nobody was connected. Only seats with no
        // submission yet are asked about -- a player who sent orders over the
        // socket has already been counted, and asking again would spend a
        // request to learn what the lobby already knows.
        if (!m_mpTurns || !m_mpTurns->running()) return;
        const uint32_t turn = m_mpTurns->turnNumber();
        if (turn != m_mpStorePollTurn) {
            m_mpStorePollTurn = turn;
            m_mpStoreAsked.clear();
        }
        // `missingSubmissions` is the lobby's own answer to "who still owes
        // orders for this turn", which is the same question the deadline and
        // the waiting-for list are computed from. Asking it here rather than
        // re-deriving it means the store path and the socket path can never
        // disagree about who has moved.
        for (uint16_t peerId : m_netHost->lobby().missingSubmissions(turn)) {
            const LobbyMember* m = m_netHost->lobby().find(peerId);
            if (!m || m->psid.empty()) continue;
            if (m_mpStoreAsked.count(m->psid)) continue;
            const TurnStoreRef ref = probe.ordersRef(turn, m->psid);
            if (ref.empty()) continue;          // JsonBlob: ids cannot be derived
            m_mpStoreAsked.insert(m->psid);
            m_mpStoreRunner->fetchOrders(turn, m->psid, ref);
        }
        return;
    }

    // A client waiting on a turn the host may have published while this machine
    // was closed. Asking for the NEXT one is what lets a player catch up
    // without the host being online at all.
    if (m_mpWaitingForTurn) {
        const uint32_t want = (uint32_t)m_turnNumber + 1;
        const TurnStoreRef ref = probe.turnRef(want);
        if (!ref.empty()) m_mpStoreRunner->fetchTurn(want, ref);
    }
}

void Game::mpHandleStoreResult(const TurnStoreResult& result) {
    switch (result.kind) {
        case TurnStoreResult::Kind::TurnPublished:
            if (!result.ok) {
                // Worth saying out loud: the turn resolved and everyone
                // connected has it, but anybody who was away will not find it.
                mpNote("This turn was played, but could not be published to the "
                       "turn store. Players who were away will not see it: " +
                       result.error, true);
            }
            return;

        case TurnStoreResult::Kind::OrdersPublished:
            if (result.ok) {
                m_mpWaitingForTurn = true;
                mpNote("Orders submitted. You can close the game; the turn will "
                       "resolve when the host next runs.");
            } else {
                // The player thinks they have moved. They have not.
                mpNote("Your orders could not be submitted: " + result.error, true);
            }
            return;

        case TurnStoreResult::Kind::TurnFetched: {
            // "Not there yet" is the ordinary answer in long-form and is not
            // worth a word to anyone; the host simply has not played it.
            if (!result.ok) return;
            // Already unwrapped: TurnStoreClient::fetchTurn strips the blob
            // envelope and hands back the bytes the host packed.
            if ((uint32_t)m_turnNumber + 1 != result.turnNumber) return;
            mpApplyDelta(result.turnNumber, result.payload);
            mpNote(TextFormat(T("Turn %d has been played."), (int)result.turnNumber));
            return;
        }

        case TurnStoreResult::Kind::OrdersFetched: {
            if (!result.ok || !mpIsHost()) return;

            // Opened here and nowhere else. A submission that will not open is
            // NO SUBMISSION -- not partly applied, not guessed at -- and the
            // reason is never reported to anyone: which check failed is an
            // oracle, and half a player's intent is worse than none of it.
            std::vector<uint8_t> orders;
            if (!turnOpen(m_mpSealKey, result.turnNumber, result.psid,
                          result.payload, orders)) {
                return;
            }
            const LobbyMember* m = m_netHost->lobby().findByPsid(result.psid);
            if (!m) return;
            // The same door the socket path uses, so a turn collected from the
            // store resolves by exactly the code that resolves a connected one.
            m_netHost->lobby().submitOrders(m->peerId, result.turnNumber, orders);
            m_netHost->broadcastLobby();
            return;
        }
    }
}

void Game::mpStoreUpdate() {
    if (!m_mpStoreRunner) return;
    TurnStoreResult result;
    while (m_mpStoreRunner->nextResult(result)) mpHandleStoreResult(result);
    mpPollStore();
}

// ------------------------------------------------- a joined game, remembered --
//
// The host is the authority and it is expected to be away. Players connect
// straight to it, so while it is gone there is no lobby to ask anything -- and
// the store details and the order key arrived only over that connection. A
// player who joined on Monday and reopened the game on Thursday would otherwise
// hold a world and a country and have no way to submit, and no way to find the
// turns played in between.
//
// So it is written down. It holds the session key, which makes this the second
// secret file in the design and it gets the same treatment as the host's: see
// TurnSeal.h for why that is not in the sidecar next to it.

std::string Game::mpJoinedSessionPath(const std::string& savePath) {
    return savePath + ".odjoin";
}

void Game::mpSaveJoinedSession() const {
    if (m_currentSavePath.empty() || m_mpSessionCode.empty()) return;
    if (m_mpMyPsid.empty()) return;

    const std::string path = mpJoinedSessionPath(m_currentSavePath);

    // Created empty and restricted BEFORE anything is written, so the key is
    // never briefly world-readable. Same pattern as turnSealKeySave.
    { std::ofstream create(path, std::ios::binary | std::ios::trunc); }
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    ::chmod(path.c_str(), S_IRUSR | S_IWUSR);
#endif

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << "{\"store\":" << (int)m_mpStoreKind
        << ",\"code\":\"" << httpJsonEscape(m_mpSessionCode) << "\""
        << ",\"psid\":\"" << httpJsonEscape(m_mpMyPsid) << "\""
        << ",\"key\":\"" << httpJsonEscape(m_mpSealKey.toText()) << "\""
        << ",\"turn\":" << m_turnNumber << "}\n";
}

bool Game::mpLoadJoinedSession(const std::string& savePath) {
    if (savePath.empty()) return false;
    std::ifstream f(mpJoinedSessionPath(savePath), std::ios::binary);
    if (!f) return false;

    const std::string json((std::istreambuf_iterator<char>(f)),
                            std::istreambuf_iterator<char>());
    if (json.empty()) return false;

    const std::string code = httpJsonString(json, "code", NetLimits::kSessionCode);
    const std::string psid = httpJsonString(json, "psid", NetLimits::kPsid);
    const std::string key  = httpJsonString(json, "key",  NetLimits::kSealKey);
    if (code.empty() || psid.empty()) return false;

    // The store kind is checked rather than cast: this file may have been
    // written by a newer build that knew a store this one does not.
    TurnStoreKind kind = TurnStoreKind::DurableObject;
    if (!turnStoreKindFromWire((uint8_t)httpJsonNumber(json, "store", 0), kind)) {
        return false;
    }

    m_mpStoreKind   = kind;
    m_mpSessionCode = code;
    m_mpMyPsid      = psid;
    if (!key.empty()) TurnSealKey::fromText(key, m_mpSealKey);

    mpConfigureStore();
    return true;
}

// ----------------------------------------------------------------- manual ----
//
// No infrastructure at all: a block of text out, a block of text back. The
// players carry it between themselves however they like -- a chat, an email, a
// forum thread -- and whatever they use sees the bytes.
//
// That is safe for the same reason every other store is: ORDERS ARE ALREADY
// SEALED when they get here, and a turn bundle is public by design. So this is
// a swap of transport and not a second set of rules, and the two blocks below
// are the same bytes the automatic stores would have moved.
//
// WHOSE ORDERS THESE ARE travels in the text's own label. `turnStoreEncodeText`
// writes `--- OpenDoctrines <what> turn <n> ---`, and the decoder hands `what`
// back whole -- so "orders <psid>" round-trips without touching the format. The
// host needs it: it cannot open a submission without knowing who sealed it, and
// unlike every other store there is no URL here to carry that.

void Game::mpManualOfferTurn(uint32_t turnNumber, const std::vector<uint8_t>& packed) {
    m_mpManualOut  = turnStoreEncodeText("turn", turnNumber, packed);
    m_mpManualOpen = true;
    mpNote(TextFormat(T("Turn %d is ready to send. Copy the block and give it to your players."), (int)turnNumber));
}

void Game::mpManualOfferOrders(uint32_t turnNumber, const std::vector<uint8_t>& sealed) {
    const std::string what = "orders " + m_mpMyPsid;
    m_mpManualOut  = turnStoreEncodeText(what.c_str(), turnNumber, sealed);
    m_mpManualOpen = true;
    mpNote(T("Your orders are ready to send. Copy the block and give it to the host."));
}

void Game::mpManualApplyPasted() {
    std::string what;
    uint32_t turn = 0;
    std::vector<uint8_t> payload;
    const bool decoded = turnStoreDecodeText(m_mpManualIn, what, turn, payload);

    // WHO the block is from, needed before the routing can say whether we know
    // them. Empty for anything that is not an orders block, which classifyPaste
    // never asks about.
    const std::string psid = pasteOrdersPsid(what);
    const LobbyMember* from =
        (!psid.empty() && mpIsHost() && m_netHost) ? m_netHost->lobby().findByPsid(psid)
                                                   : nullptr;

    // The routing lives in TurnStore.h, where a test can reach it without a
    // lobby or a window. Everything below is the part that needs them.
    switch (classifyPaste(decoded, what, turn, mpIsHost(),
                          (uint32_t)m_turnNumber, from != nullptr)) {
        case PasteAction::NotABlock:
            mpNote("That is not an OpenDoctrines turn block. Copy the whole thing, "
                   "including the --- lines.", true);
            return;

        case PasteAction::TurnIsForPlayers:
            mpNote("That is a turn block. The host produces those; paste a "
                   "player's orders here instead.", true);
            return;

        case PasteAction::TurnNotNext:
            // The single most likely mistake, and invisible without this: last
            // week's block pasted again, which would otherwise silently do
            // nothing or replay a turn already played.
            mpNote("That is turn " + std::to_string(turn) + ", and this game is "
                   "waiting for turn " + std::to_string(m_turnNumber + 1) + ".", true);
            return;

        case PasteAction::ApplyTurn:
            mpApplyDelta(turn, payload);
            m_mpManualIn.clear();
            mpNote(TextFormat(T("Turn %d applied."), (int)turn));
            return;

        case PasteAction::OrdersAreForHost:
            mpNote(T("Those are somebody's orders. Only the host applies those."), true);
            return;

        case PasteAction::OrdersFromStranger:
            mpNote(T("Those orders are from somebody who is not in this game."), true);
            return;

        case PasteAction::OpenOrders: {
            // Opened here, and a failure is NO SUBMISSION -- never half-applied,
            // and the reason is not reported: which check failed is an oracle,
            // and a player told "wrong turn" versus "wrong key" learns something
            // they should not.
            std::vector<uint8_t> orders;
            if (!turnOpen(m_mpSealKey, turn, psid, payload, orders)) {
                mpNote("Those orders could not be read, so they do not count. The "
                       "player should send them again.", true);
                return;
            }
            m_netHost->lobby().submitOrders(from->peerId, turn, orders);
            m_netHost->broadcastLobby();
            m_mpManualIn.clear();
            mpNote(std::string("Orders from ") + from->name + " accepted for turn " +
                   std::to_string(turn) + ".");
            return;
        }

        case PasteAction::Unknown:
            break;
    }
    mpNote(T("That block is not something this game knows how to apply."), true);
}

void Game::mpDrawManualExchange(int screenW, int screenH) {
    if (!m_mpManualOpen) return;

    const Vector2 mouse = GetMousePosition();
    const bool click = IsMouseButtonPressed(MOUSE_LEFT_BUTTON);

    const int panelW = std::min(620, screenW - 80);
    const int panelH = 300;
    const int x = (screenW - panelW) / 2;
    const int y = (screenH - panelH) / 2;

    DrawRectangle(0, 0, screenW, screenH, Color{0, 0, 0, 170});
    DrawRectangleRounded({(float)x, (float)y, (float)panelW, (float)panelH},
                         0.04f, 8, Color{22, 25, 32, 245});
    DrawRectangleRoundedLines({(float)x, (float)y, (float)panelW, (float)panelH},
                              0.04f, 8, Color{90, 100, 125, 220});

    int cy = y + 18;
    DrawText(T("Manual turn exchange"), x + 20, cy, 20, Color{225, 220, 210, 255});
    cy += 30;

    cy = drawWrapped(
        m_mpManualOut.empty()
            ? "Nothing to send right now. When a turn is ready it appears here."
            : "There is a block ready to send. Copy it and pass it to the "
              "other side however you have agreed.",
        x + 20, cy, panelW - 40, 14, Color{150, 158, 172, 255}) + 10;

    const int btnW = (panelW - 60) / 2;
    const MpButton copy = buttonAt((float)(x + 20), (float)cy, (float)btnW, 36, mouse);
    drawButton(copy, T("Copy what I must send"), 15, Color{34, 44, 60, 235},
               Color{100, 130, 170, 200}, !m_mpManualOut.empty());
    if (click && copy.hovered && !m_mpManualOut.empty()) {
        SetClipboardText(m_mpManualOut.c_str());
        mpNote(T("Copied. Paste it wherever you and the other players agreed."));
    }

    const MpButton paste =
        buttonAt((float)(x + 40 + btnW), (float)cy, (float)btnW, 36, mouse);
    drawButton(paste, T("Paste what I was sent"), 15, Color{34, 44, 60, 235},
               Color{100, 130, 170, 200});
    if (click && paste.hovered) {
        const char* clip = GetClipboardText();
        m_mpManualIn = clip ? clip : "";
        // Applied straight away rather than parked behind a second button: the
        // paste IS the intent, and a block sitting in a box nobody pressed
        // Apply on is a turn somebody thinks they submitted.
        if (m_mpManualIn.empty()) mpNote(T("There was nothing on the clipboard."), true);
        else mpManualApplyPasted();
    }
    cy += 48;

    // A preview, so it is obvious something real is there without showing
    // kilobytes of base64 nobody can read anyway.
    if (!m_mpManualOut.empty()) {
        const std::string head = m_mpManualOut.substr(0, m_mpManualOut.find('\n'));
        DrawText(head.c_str(), x + 20, cy, 12, Color{120, 128, 140, 255});
        cy += 20;
        DrawText(TextFormat(T("%d characters in the block"), (int)m_mpManualOut.size()),
                 x + 20, cy, 12, Color{120, 128, 140, 255});
        cy += 24;
    }

    const MpButton close =
        buttonAt((float)(x + panelW - 140), (float)(y + panelH - 52), 120, 36, mouse);
    drawButton(close, T("Close"), 15, Color{40, 34, 34, 235}, Color{140, 110, 110, 200});
    if (click && close.hovered) m_mpManualOpen = false;
}

// ─── The middle state, over the wire ────────────────────────────────────────
//
// See Game::mpSerializeTurnOrders in Game.h. The host is the only machine that
// runs every country's turn, so it is the only one that can record what every
// country ordered; a client is told.

namespace {

// Little-endian, fixed width, no padding. Written by hand rather than by
// memcpy-ing the struct: TurnOrderMark holds a std::string and a vector, and a
// struct with a heap pointer in it is not a wire format.
void putU8(std::vector<uint8_t>& v, uint8_t x) { v.push_back(x); }
void putU32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x & 0xFF));         v.push_back((uint8_t)((x >> 8) & 0xFF));
    v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}
void putI32(std::vector<uint8_t>& v, int32_t x) { putU32(v, (uint32_t)x); }
// Coordinates as fixed-point hundredths of a degree, not doubles: a route is
// most of this payload, sixteen bytes a waypoint is most of a route, and no
// overlay needs a hull placed to a millionth of a degree.
void putCoord(std::vector<uint8_t>& v, double deg) {
    putI32(v, (int32_t)llround(deg * 100.0));
}

struct Rd {
    const uint8_t* p; size_t n; size_t i = 0; bool bad = false;
    Rd(const uint8_t* d, size_t s) : p(d), n(s) {}
    uint8_t u8()  { if (i + 1 > n) { bad = true; return 0; } return p[i++]; }
    uint32_t u32() {
        if (i + 4 > n) { bad = true; return 0; }
        uint32_t x = (uint32_t)p[i] | ((uint32_t)p[i+1] << 8) |
                     ((uint32_t)p[i+2] << 16) | ((uint32_t)p[i+3] << 24);
        i += 4; return x;
    }
    int32_t i32() { return (int32_t)u32(); }
    double coord() { return (double)i32() / 100.0; }
};

// What a turn can carry. A hostile or corrupt host must not be able to make a
// client allocate on the strength of a length field; these are generous against
// what a real turn produces (a 12-turn eval peaked at 418 marks and 78 voyages)
// and mean nothing can run away.
constexpr uint32_t kMaxMarks = 20000;
constexpr uint32_t kMaxRouteLegs = 4096;

}  // namespace

std::vector<uint8_t> Game::mpSerializeTurnOrders(int fogSeat) const {
    std::vector<uint8_t> v;
    uint32_t shown = 0;
    for (const auto& m : m_turnOrderLog)
        if (fogSeat <= 0 || fogMarkSeenBy(fogSeat, m)) ++shown;
    putU32(v, shown);
    for (const auto& m : m_turnOrderLog) {
        if (fogSeat > 0 && !fogMarkSeenBy(fogSeat, m)) continue;
        putU8(v, (uint8_t)m.kind);
        putI32(v, m.countryId);
        putI32(v, m.fromProvince);
        putI32(v, m.toProvince);
        if (m.kind == TurnOrderMark::Kind::ShipVoyage) {
            putCoord(v, m.fromLon); putCoord(v, m.fromLat);
            putCoord(v, m.destLon); putCoord(v, m.destLat);
            const uint32_t legs = (uint32_t)std::min<size_t>(m.route.size(), kMaxRouteLegs);
            putU32(v, legs);
            for (uint32_t i = 0; i < legs; ++i) {
                putCoord(v, m.route[i].first);
                putCoord(v, m.route[i].second);
            }
        }
        // `detail` is not sent. It is the ammo type or the share of a garrison,
        // and the overlay draws neither -- an arrow says who and where, which is
        // what was asked for. Adding it later is additive within this payload.
    }
    return v;
}

bool Game::mpApplyTurnOrders(const std::vector<uint8_t>& payload, int turnNumber) {
    Rd r(payload.data(), payload.size());
    const uint32_t count = r.u32();
    if (r.bad || count > kMaxMarks) return false;

    // Built to the side and swapped in only if the WHOLE payload parsed, so a
    // truncated message cannot leave half a turn drawn on the map.
    std::vector<TurnOrderMark> parsed;
    parsed.reserve(count);
    for (uint32_t k = 0; k < count; ++k) {
        TurnOrderMark m;
        const uint8_t kind = r.u8();
        if (kind > (uint8_t)TurnOrderMark::Kind::ShipVoyage) return false;
        m.kind = (TurnOrderMark::Kind)kind;
        m.countryId    = r.i32();
        m.fromProvince = r.i32();
        m.toProvince   = r.i32();
        if (m.kind == TurnOrderMark::Kind::ShipVoyage) {
            m.fromLon = r.coord(); m.fromLat = r.coord();
            m.destLon = r.coord(); m.destLat = r.coord();
            const uint32_t legs = r.u32();
            if (r.bad || legs > kMaxRouteLegs) return false;
            m.route.reserve(legs);
            for (uint32_t i = 0; i < legs; ++i) {
                const double lon = r.coord(), lat = r.coord();
                m.route.emplace_back(lon, lat);
            }
        }
        if (r.bad) return false;
        parsed.push_back(std::move(m));
    }
    if (r.bad || r.i != r.n) return false;   // trailing bytes are a mismatch

    m_turnOrderLog = std::move(parsed);
    m_turnOrderLogTurn = turnNumber;
    // ── AND SHOW THEM, AS A LOCAL GAME DOES ──
    // The phase that draws these is entered at the end of processTurn(), which
    // a player in a hosted game never runs -- the host does. So "Show orders"
    // was ticked, the orders arrived every turn, and nothing was ever drawn.
    // The same conditions as processTurn: somebody holding a country, the tick
    // on, and something to show.
    if (!mpIsHost() && m_playerCountryId > 0 && !m_config.skipViewingOrders &&
        !m_turnOrderLog.empty())
        m_turnState = TURN_VIEWING_ORDERS;
    return true;
}

// ─────────────────────────────────────────────────────────── lobby chat ────
//
// The wire for this was written years before the screen: a client sends Chat,
// the host stamps who it came from and broadcasts ChatFrom, and the client
// decoded it into an event that NOTHING READ. Chat has been arriving and
// falling out of a switch statement this whole time.
//
// Two switches over it, and they are different kinds of thing. The HOST's is a
// rule about the game -- see LobbySettings::chat, enforced in Host.cpp, where
// it is also rate limited. The PLAYER's is about their own screen, is local,
// and never stops anybody else talking: somebody who does not want a chat
// window should not have to leave the game to be rid of it.

std::string Game::chatNameOf(uint16_t peerId) const {
    if (peerId == 0) return "Server";
    // The roster is the only place a peer id becomes a person, and it changes
    // under us -- so the name is resolved when the line ARRIVES and stored,
    // rather than looked up when it is drawn. A player who leaves mid-game
    // should not turn every line they wrote into "unknown".
    if (m_netHost) {
        for (const NetPeer& p : m_netHost->lobby().roster())
            if (p.peerId == peerId) return p.name;
    }
    if (m_netSession) {
        for (const NetPeer& p : m_netSession->roster())
            if (p.peerId == peerId) return p.name;
    }
    return "Someone";
}

void Game::pushChatLine(const std::string& who, const std::string& text, bool system) {
    if (text.empty()) return;
    m_chatLog.push_back(ChatLine{who, text, system});
    // A ceiling, because a lobby left open overnight is a lobby with an
    // unbounded vector in it.
    constexpr size_t kMaxLines = 200;
    if (m_chatLog.size() > kMaxLines)
        m_chatLog.erase(m_chatLog.begin(), m_chatLog.begin() + (m_chatLog.size() - kMaxLines));
    m_chatScroll = 0;   // a new line pulls the view to the bottom
}

void Game::updateMpChat() {
    if (!m_chatShown || !m_chatFocus) return;
    int k = GetCharPressed();
    while (k > 0) {
        // 512 is NetLimits::kChat; stopping here means the host never has to
        // refuse a line for length, which is a refusal nobody can act on.
        if (k >= 32 && m_chatDraft.size() + 4 <= 512) odText::utf8Append(m_chatDraft, k);
        k = GetCharPressed();
    }
    if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) &&
        !m_chatDraft.empty())
        odText::utf8PopBack(m_chatDraft);

    if (IsKeyPressed(KEY_ENTER) && !m_chatDraft.empty()) {
        if (m_netSession) {
            // Not connected (reconnecting, or not in yet): the line used to be
            // dropped and the field cleared, so it simply vanished. Kept, and
            // said so -- Enter again sends it once the connection is back.
            if (!m_netSession->sendChat(m_chatDraft)) {
                pushChatLine("", T("Not connected, so that was not sent. Press Enter to try again."),
                             true);
                return;
            }
        } else if (m_netHost) {
            // ── THE HOST'S OWN LINE IS SHOWN HERE ──
            //
            // This used to assume the host saw its own line come back "through
            // the same broadcast every player gets". It does not: a broadcast
            // goes to the players' sockets, and the host has none. So everyone
            // saw what the host wrote except the host.
            m_netHost->sendChat(m_chatDraft);
            pushChatLine(chatNameOf(m_netHost->lobby().hostPeerId()), m_chatDraft);
        }
        m_chatDraft.clear();
    }
}

void Game::drawMpChat(int x, int y, int w, int h, Vector2 mouse, bool click) {
    const Color accent = hexToColor(m_config.accent());

    // The player's own switch, drawn whether or not the panel is open, because
    // a control that disappears when you use it cannot be undone.
    const Rectangle tog = {(float)(x + w - 92), (float)(y - 26), 92, 22};
    const bool th = CheckCollisionPointRec(mouse, tog);
    DrawRectangleRounded(tog, 0.3f, 6, th ? Color{44, 48, 66, 240} : Color{26, 28, 38, 220});
    DrawRectangleRoundedLines(tog, 0.3f, 6, Color{90, 96, 130, 200});
    DrawText(m_chatShown ? T("Hide chat") : T("Show chat"), (int)tog.x + 10,
             (int)tog.y + 5, 11, WHITE);
    if (th && click) {
        m_chatShown = !m_chatShown;
        m_chatFocus = false;
        m_config.lobbyChatShown = m_chatShown;
        m_config.save(m_configPath);
        Audio::get().playSfx("click_soft");
    }
    if (!m_chatShown) return;

    const int inputH = 26;
    const Rectangle view = {(float)x, (float)y, (float)w, (float)(h - inputH - 6)};
    DrawRectangleRec(view, Color{11, 12, 17, 235});
    DrawRectangleLinesEx(view, 1, Color{50, 54, 72, 180});

    BeginScissorMode((int)view.x, (int)view.y, (int)view.width, (int)view.height);
    // Drawn from the bottom up, so the newest line is always the one you can
    // see and a long backlog scrolls off the top where it belongs.
    // Wrapped, not fitted: fitToWidth shrank a long line to 9 px and then cut
    // it with an ellipsis, so anything longer than a greeting lost its end and
    // there was no way to read the rest.
    const int textW = (int)view.width - 16;
    int bottom = (int)(view.y + view.height) - 4 + m_chatScroll;
    int total = 0;
    for (auto it = m_chatLog.rbegin(); it != m_chatLog.rend(); ++it) {
        const std::string line = it->system ? it->text : (it->who + ": " + it->text);
        const int lh = odText::measureWrapped(line.c_str(), textW, 12);
        total += lh + 4;
        if (bottom < view.y) continue;   // above the view: counted, not drawn
        const int top = bottom - lh;
        if (top < view.y + view.height)
            odText::drawWrapped(line.c_str(), (int)view.x + 8, top, textW, 12,
                                it->system ? Color{210, 170, 120, 255}
                                           : Color{206, 212, 232, 255});
        bottom = top - 4;
    }
    EndScissorMode();
    if (CheckCollisionPointRec(mouse, view)) {
        const float wheel = odScrollWheel(view);
        if (wheel != 0.0f)
            m_chatScroll = std::clamp(m_chatScroll + (int)(wheel * 32), 0,
                                      std::max(0, total - (int)view.height + 8));
    }

    const Rectangle field = {(float)x, (float)(y + h - inputH), (float)w, (float)inputH};
    const bool fh = CheckCollisionPointRec(mouse, field);
    DrawRectangleRec(field, m_chatFocus ? Color{22, 25, 34, 255} : Color{15, 17, 23, 255});
    DrawRectangleLinesEx(field, 1, m_chatFocus ? accent : Color{60, 64, 84, 200});
    // One box has the keyboard at a time. The lobby's own fields (the country
    // search, the voice link) keep a focus of their own, and used to keep it
    // while chat was being typed in -- so a Backspace or an Enter meant for
    // chat went to both.
    if (fh && click) { m_chatFocus = true; m_mpFocus = -1; }
    else if (click && !fh) m_chatFocus = false;

    if (m_chatDraft.empty() && !m_chatFocus) {
        DrawText(T("Say something to the lobby"), (int)field.x + 8, (int)field.y + 7, 12,
                 Color{96, 100, 118, 255});
    } else {
        int fs = 12;
        const std::string fit = odText::fitToWidth(m_chatDraft, (int)field.width - 20, fs, 9);
        DrawText(fit.c_str(), (int)field.x + 8, (int)field.y + 7, 12, WHITE);
        if (m_chatFocus && (int)(GetTime() * 2) % 2)
            DrawRectangle((int)field.x + 10 + MeasureText(fit.c_str(), 12),
                          (int)field.y + 6, 2, 14, WHITE);
    }
}

// The country a connected peer holds, 0 for a spectator or nobody.
int Game::mpCountryOfPeer(uint16_t peerId) const {
    if (!m_netHost) return 0;
    for (const NetPeer& p : m_netHost->lobby().roster())
        if (p.peerId == peerId) return p.countryId;
    return 0;
}
