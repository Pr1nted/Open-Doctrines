#ifdef OD_ENABLE_ODMCL

#include "ui/CrossPlayPanel.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>

#include <mygrant/mygrant.h>

#include "i18n/Locale.h"
#include "MpWidgets.h"
#include "TextInput.h"
#include "json.hpp"

namespace crossplay {
namespace {

namespace fs = std::filesystem;

// Preparing converts the other game's map; tens of seconds, so a worker thread.
// Shared with that thread so the panel can be closed while it still runs.
struct Prep {
    std::atomic<int> state{0};   // 0 idle, 1 running, 2 done, 3 failed
    std::mutex       mutex;
    std::string      error;
};

struct Panel {
    Mode        mode = Mode::Closed;       // which panel is showing
    Mode        sessionMode = Mode::Closed; // which kind of session exists
    Context     ctx;
    std::string invite, folder;
    int         focus = 0;
    std::shared_ptr<Prep> prep = std::make_shared<Prep>();
    bool        startAfterPrep = false;
    mygrant_session* session = nullptr;
    std::string startError;
    // Last snapshot of the session, refreshed a few times a second.
    std::string state, message, localUrl, gd5Invite;
    double      nextPoll = 0.0;
    bool        connected = false;         // join: OD's client was pointed at local_url
    double      copiedAt = -10.0;
};

Panel g;

std::string markerPath() { return g.ctx.workDir + "/prepared.ok"; }
std::string markerText() { return g.ctx.odDir + "|" + g.folder; }

bool prepared() {
    std::ifstream in(markerPath());
    if (!in) return false;
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return s == markerText();
}

bool folderOk() {
    std::error_code ec;
    return !g.folder.empty() && fs::is_directory(g.folder, ec);
}

std::string takeError(char* err, const char* fallback) {
    std::string s = err ? err : fallback;
    if (err) mygrant_free_string(err);
    return s;
}

void freeSession() {
    if (!g.session) return;
    mygrant_stop(g.session);
    mygrant_free(g.session);
    g.session = nullptr;
    g.state.clear(); g.message.clear(); g.localUrl.clear(); g.gd5Invite.clear();
    g.connected = false;
    g.sessionMode = Mode::Closed;
}

void startPrepare() {
    if (g.prep->state.load() == 1) return;
    auto prep = std::make_shared<Prep>();
    prep->state.store(1);
    g.prep = prep;
    const std::string od = g.ctx.odDir, gd5 = g.folder, work = g.ctx.workDir;
    const std::string marker = markerPath(), text = markerText();
    // A Windows path must not break the JSON text it is carried in.
    nlohmann::json cfg = {{"od_dir", od}, {"gd5_dir", gd5}, {"data_dir", work}};
    const std::string cfgText = cfg.dump();
    // Detached on purpose: the panel may close, or the game quit, while the
    // converter runs. The thread owns everything it touches.
    std::thread([prep, cfgText, work, marker, text] {
        std::error_code ec;
        fs::create_directories(work, ec);
        char* err = nullptr;
        const int rc = mygrant_prepare(cfgText.c_str(), &err);
        if (rc == 0) {
            std::ofstream(marker, std::ios::trunc) << text;
            prep->state.store(2);
        } else {
            std::lock_guard<std::mutex> lock(prep->mutex);
            prep->error = err ? err : "Preparing failed.";
            prep->state.store(3);
        }
        if (err) mygrant_free_string(err);
    }).detach();
}

void startSession() {
    freeSession();
    g.startError.clear();
    nlohmann::json cfg = {{"data_dir", g.ctx.workDir}};
    if (!g.ctx.playerName.empty()) cfg["player_name"] = g.ctx.playerName;
    if (g.mode == Mode::Join) {
        cfg["mode"] = "join_gd5";
        cfg["gd5_invite"] = g.invite;
    } else {
        cfg["mode"] = "host_for_gd5";
        cfg["od_server"] = "ws://127.0.0.1:" + std::to_string(g.ctx.hostPort);
        cfg["listen_host"] = "0.0.0.0";   // players from other machines
    }
    char* err = nullptr;
    g.session = mygrant_start(cfg.dump().c_str(), &err);
    if (!g.session) {
        g.startError = takeError(err, "Could not start cross-play.");
        return;
    }
    g.sessionMode = g.mode;
    g.state = "starting";
    g.nextPoll = 0.0;
}

void poll() {
    if (!g.session) return;
    const double now = GetTime();
    if (now < g.nextPoll) return;
    g.nextPoll = now + 0.25;
    const char* raw = mygrant_status_json(g.session);
    if (!raw) return;
    const nlohmann::json j = nlohmann::json::parse(raw, nullptr, false);
    if (!j.is_object()) return;
    g.state = j.value("state", "");
    g.message = j.value("message", "");
    g.localUrl = j.value("local_url", "");
    g.gd5Invite = j.value("gd5_invite", "");
    // The bridge is ready for OD itself to dial it: do that once, through the
    // game's own address join, and get out of the way.
    if (g.sessionMode == Mode::Join && !g.connected && !g.localUrl.empty() &&
        (g.state == "waiting_for_game" || g.state == "playing")) {
        g.connected = true;
        g.mode = Mode::Closed;
        if (g.ctx.connectLocal) g.ctx.connectLocal(g.localUrl);
    }
}

std::string plainState() {
    if (!g.startError.empty()) return g.startError;
    if (g.state == "failed")
        return g.message.empty() ? std::string("Cross-play stopped working.") : g.message;
    if (!g.message.empty()) return g.message;
    if (g.state == "starting") return "Starting...";
    if (g.state == "connecting") return "Connecting...";
    if (g.state == "waiting_for_game") return "Waiting for the game to connect...";
    if (g.state == "playing") return "Playing.";
    return "";
}

bool focusField(std::string& field, size_t limit) {
    bool changed = false;
    int c = GetCharPressed();
    while (c > 0) {
        if (c >= 32 && c < 127 && field.size() < limit) { field += (char)c; changed = true; }
        c = GetCharPressed();
    }
    return odTextEditKeys(field, limit) || changed;
}

}  // namespace

bool isOpen() { return g.mode != Mode::Closed; }
bool sessionRunning() { return g.session != nullptr; }

static void open(Mode m, const Context& ctx) {
    g.ctx = ctx;
    g.folder = ctx.gd5Dir;
    g.mode = m;
    g.focus = m == Mode::Join ? 0 : 1;
    g.startError.clear();
    g.startAfterPrep = false;
    // Reopening a host panel keeps its session; anything else starts clean.
    if (g.session && g.sessionMode != m) freeSession();
    if (g.prep->state.load() >= 2) g.prep = std::make_shared<Prep>();
}

void openJoin(const Context& ctx) { open(Mode::Join, ctx); }
void openHost(const Context& ctx) { open(Mode::Host, ctx); }

void stop() {
    freeSession();
    g.mode = Mode::Closed;
    g.startAfterPrep = false;
}

std::string statusLine() {
    if (!g.session) return "";
    return plainState();
}

void draw(int screenW, int screenH, Vector2 mouse, bool click) {
    if (g.sessionMode != Mode::Closed || g.session) poll();
    if (g.mode == Mode::Closed) return;

    const bool join = g.mode == Mode::Join;
    const int prepState = g.prep->state.load();
    const bool ready = prepared() || prepState == 2;
    if (prepState == 2 && g.startAfterPrep && folderOk()) {
        g.startAfterPrep = false;
        startSession();
    }
    const bool busy = prepState == 1;
    const bool live = g.session != nullptr && g.state != "failed" && g.state != "stopped";

    DrawRectangle(0, 0, screenW, screenH, Color{0, 0, 0, 170});
    const int w = 600, h = 500;
    const int x = screenW / 2 - w / 2, top = std::max(20, screenH / 2 - h / 2);
    DrawRectangleRounded({(float)x, (float)top, (float)w, (float)h}, 0.03f, 8, Color{14, 16, 22, 245});
    DrawRectangleRoundedLines({(float)x, (float)top, (float)w, (float)h}, 0.03f, 8, Color{75, 88, 110, 220});

    const int ix = x + 24, iw = w - 48;
    int y = top + 18;
    DrawText(join ? T("Join a Greater Diplomacy 5 game") : T("Seat a Greater Diplomacy 5 player"),
             ix, y, 24, RAYWHITE);
    y += 34;
    y = wrapText(T("Mygrant carries orders and state between the two games. It adds no rules to either: "
                   "what the other game has no word for is left out, or said in chat."),
                 ix, y, iw, 14, Color{150, 158, 172, 255}, true) + 8;

    const bool lockFields = live || busy;
    if (join) {
        DrawText(T("Invite from the Greater Diplomacy 5 host"), ix, y, 15, Color{160, 170, 190, 255});
        y += 21;
        const Rectangle r{(float)ix, (float)y, (float)iw, 40.0f};
        drawField(r.x, r.y, r.width, r.height, g.invite, "gd5rt:...", g.focus == 0 && !lockFields);
        if (click && !lockFields && CheckCollisionPointRec(mouse, r)) g.focus = 0;
        y += 40 + 12;
    }
    DrawText(T("Greater Diplomacy 5 folder"), ix, y, 15, Color{160, 170, 190, 255});
    y += 21;
    {
        const Rectangle r{(float)ix, (float)y, (float)iw, 40.0f};
        drawField(r.x, r.y, r.width, r.height, g.folder, "/path/to/greater-diplomacy-5",
                  g.focus == 1 && !lockFields);
        if (click && !lockFields && CheckCollisionPointRec(mouse, r)) g.focus = 1;
        y += 40 + 4;
        if (!g.folder.empty() && !folderOk())
            DrawText(T("That folder does not exist."), ix, y, 13, Color{225, 150, 140, 255});
        y += 20;
    }

    // Typing, only while a field is free to take it.
    if (!lockFields) {
        if (g.focus == 0 && join) focusField(g.invite, 512);
        else if (g.focus == 1) {
            if (focusField(g.folder, 400)) {
                // Remembered as typed; a changed folder needs preparing again.
                if (g.ctx.saveGd5Dir) g.ctx.saveGd5Dir(g.folder);
            }
        }
        if (IsKeyPressed(KEY_TAB) && join) g.focus = 1 - g.focus;
    }

    // ---- the one-time data step ---------------------------------------------
    DrawRectangle(ix, y, iw, 1, Color{60, 70, 88, 180});
    y += 10;
    DrawText(T("Cross-play data"), ix, y, 15, Color{160, 170, 190, 255});
    if (busy) {
        DrawText(T("Preparing... this takes a minute, once."), ix + 150, y, 15, Color{225, 205, 140, 255});
    } else if (prepState == 3) {
        DrawText(T("Could not prepare it."), ix + 150, y, 15, Color{225, 150, 140, 255});
    } else if (ready) {
        DrawText(T("Ready"), ix + 150, y, 15, Color{150, 205, 165, 255});
    } else {
        DrawText(T("Not prepared yet"), ix + 150, y, 15, Color{200, 190, 150, 255});
    }
    y += 26;
    if (prepState == 3) {
        std::string e;
        { std::lock_guard<std::mutex> lock(g.prep->mutex); e = g.prep->error; }
        if (e.size() > 300) e = e.substr(0, 300) + "...";
        y = wrapText(e, ix, y, iw, 13, Color{225, 150, 140, 255}, true);
    }
    if (!ready && !busy) {
        const MpButton pb = buttonAt((float)ix, (float)y, 240.0f, 34.0f, mouse);
        drawButton(pb, "Prepare cross-play data", 16, Color{40, 52, 68, 230}, Color{120, 150, 190, 210},
                   folderOk() && !live);
        if (click && pb.hovered && folderOk() && !live) startPrepare();
    }
    y += 44;

    // ---- the session ---------------------------------------------------------
    const std::string line = plainState();
    if (!line.empty()) {
        const bool bad = !g.startError.empty() || g.state == "failed";
        DrawText(T("Status"), ix, y, 15, Color{160, 170, 190, 255});
        y = wrapText(line, ix + 150, y, iw - 150, 15,
                     bad ? Color{225, 150, 140, 255} : Color{190, 215, 200, 255}, true);
    }
    if (!join && !g.gd5Invite.empty()) {
        y += 6;
        DrawText(T("Invite for the Greater Diplomacy 5 player"), ix, y, 15, Color{160, 170, 190, 255});
        y += 21;
        const Rectangle r{(float)ix, (float)y, (float)(iw - 110), 40.0f};
        drawField(r.x, r.y, r.width, r.height, g.gd5Invite, "", false, 14);
        const MpButton cb = buttonAt((float)(ix + iw - 100), (float)y, 100.0f, 40.0f, mouse);
        drawButton(cb, GetTime() - g.copiedAt < 2.0 ? "Copied" : "Copy", 16,
                   Color{44, 62, 50, 230}, Color{130, 190, 140, 210});
        if (click && cb.hovered) { SetClipboardText(g.gd5Invite.c_str()); g.copiedAt = GetTime(); }
        y += 46;
        y = wrapText(T("They paste it into Greater Diplomacy 5's Join screen. It reaches this "
                       "computer on every network it is on; forward the port for players outside "
                       "your network."),
                     ix, y, iw, 13, Color{150, 158, 172, 255}, true);
    }

    // ---- buttons ----------------------------------------------------------------
    const int bw = 180, bh = 46, by = top + h - bh - 20;
    const MpButton close = buttonAt((float)(ix + iw - 2 * bw - 14), (float)by, (float)bw, (float)bh, mouse);
    const bool failed = !g.startError.empty() || g.state == "failed";
    drawButton(close, join && live ? "Cancel" : "Close", 18, Color{34, 36, 44, 220}, Color{90, 95, 110, 190});
    if ((click && close.hovered) || IsKeyPressed(KEY_ESCAPE)) {
        if (join) stop(); else g.mode = Mode::Closed;   // a host session outlives the panel
        return;
    }

    const MpButton go = buttonAt((float)(ix + iw - bw), (float)by, (float)bw, (float)bh, mouse);
    if (live && !join) {
        drawButton(go, "Stop", 18, Color{70, 38, 38, 230}, Color{200, 120, 120, 210});
        if (click && go.hovered) freeSession();
    } else {
        const bool inviteOk = !join || g.invite.rfind("gd5rt:", 0) == 0;
        const bool can = folderOk() && inviteOk && !busy && !live &&
                         (join || g.ctx.hostPort > 0);
        const char* label = failed ? "Try again" : (join ? "Join" : "Start");
        drawButton(go, label, 18, Color{40, 60, 48, 230}, Color{130, 190, 140, 210}, can);
        if (click && go.hovered && can) {
            if (!ready) { g.startAfterPrep = true; startPrepare(); }
            else startSession();
        }
        if (join && !inviteOk && !g.invite.empty())
            DrawText(T("The invite starts with gd5rt:"), ix, by + 14, 13, Color{225, 150, 140, 255});
    }
}

}  // namespace crossplay

#endif
