// ─── MENU THEMES: THE GAME'S SIDE OF THE CONTRACT ─────────────────────────
//
// src/menu/ is the engine, and knows nothing about the game. This file tells it
// what the game offers a theme (docs/design/odmenu-plan.md):
//
//   ACTIONS     what a button may do, by name. The main menu's own list and
//               icons run these same functions, so a theme's "Play
//               Multiplayer" and the classic one cannot drift apart.
//   DISPLAYS    the live values behind "{key}" in any text.
//   CONDITIONS  what an element's `visible` may ask.
//   NATIVES     the game's own widgets a theme places but does not redraw.
//
// Adding to any of these lists is adding to what every theme can do; removing
// from them breaks themes in the wild, so do not.
#include "Game.h"
#include "Theme.h"   // a menu theme's chrome (force-included in the client, not the server)
#include "Access.h"   // a theme's text scale
#include "GameInternals.h"
#include "Audio.h"
#include "menu/MenuRuntime.h"
#include "mods/ModManager.h"
#include "net/AccountClient.h"
#include "i18n/Locale.h"
#include "util/OdEnv.h"
#include "rlgl.h"
#include "SaveManager.h"
#include "miniz.h"
#include "miniz_zip.h"

#include <algorithm>
#include <ctime>
#include <functional>
#include <filesystem>
#include <map>

namespace {
#ifdef __EMSCRIPTEN__
constexpr bool kCanQuit = false;   // see kCanQuitToDesktop in Game_Menus.cpp
#else
constexpr bool kCanQuit = true;
#endif
}  // namespace

// ─── actions ────────────────────────────────────────────────────────────────

bool Game::runMenuAction(const std::string& a) {
    if (a == "start:quickstart") { startQuickStart(); return true; }
    if (a == "start:tutorial") { Audio::get().playSfx("click_heavy"); startTutorial(); return true; }
    if (a == "open:singleplayer") { m_currentScreen = SCREEN_SINGLEPLAYER; return true; }
    if (a == "open:campaigns") { m_currentScreen = SCREEN_CAMPAIGNS; Audio::get().playSfx("click_light"); return true; }
    if (a == "open:multiplayer") { openMultiplayerMenu(); return true; }
    if (a == "open:lfg") {
        // Straight to the board rather than the hub: this entry is for someone
        // who wants to play WITH somebody and has no game to join yet.
        openMultiplayerMenu();
        lfgOpenBoard();
        return true;
    }
    if (a == "open:map_editor") {
        if (!m_mapEditor) {
            m_mapEditor = new MapEditor();
            // Loads synchronously on the main thread, outside the loading
            // screen; keep the music fed for however long that takes.
            Audio::BlockingCall quiet;
            m_mapEditor->init(m_screenW, m_screenH, m_dataDir);
        }
        m_currentScreen = SCREEN_MAP_EDITOR;
        return true;
    }
    if (a == "open:mods") {
        m_modIndex = 0;
        m_modScroll = 0;
        m_modAdvancedFor = m_modDeleteFor = m_modAiWarnFor = -1;
        ModManager::get().rescan();
        m_currentScreen = SCREEN_MODS;
        Audio::get().playSfx("click_light");
        return true;
    }
    if (a == "open:community") { m_currentScreen = SCREEN_COMMUNITY; return true; }
    if (a == "open:dev_reports") {
        if (!isDeveloper()) return false;
        openDevReports();
        return true;
    }
    if (a == "open:account") { openAccountMenu(); return true; }
    if (a == "open:load_world") { openLoadWorld(); return true; }
    if (a == "open:credits") {
        if (!m_creditsLoaded) loadCredits();
        m_creditsScroll = 0.0f;
        m_currentScreen = SCREEN_CREDITS;
        return true;
    }
    if (a == "open:settings") {
        m_inSettings = true;
        Audio::get().playSfx("click_light");
        m_settingsIndex = 0;
        m_settingsScroll = 0;
        return true;
    }
    if (a == "open:language") { m_languageOpen = true; Audio::get().playSfx("click_light"); return true; }
    if (a == "open:docs") { openDocs(); return true; }
    if (a == "open:achievements") { Audio::get().playSfx("click_light"); openAchievements(SCREEN_MENU); return true; }
    if (a == "odstate:save") { openOdStateSave(); return true; }
    if (a == "odstate:load") { openOdStateLoad(); return true; }
    if (a == "back") { m_currentScreen = SCREEN_MENU; return true; }
    if (a == "quit") {
        if (!kCanQuit) return false;
        m_running = false;
        return true;
    }
    if (a == "theme:drawer") { openMenuDrawer(); return true; }
    // "url:<address>" opens only after the player has said yes to it; the
    // confirmation arrives with the screens that can carry one (Phase 3).
    return false;
}

bool Game::menuActionEnabled(const std::string& a) const {
    if (a == "quit") return kCanQuit;
    if (a == "open:dev_reports") return isDeveloper();
    if (a.rfind("url:", 0) == 0) return false;   // see runMenuAction
    return true;
}

// ─── displays and conditions ────────────────────────────────────────────────

bool Game::menuDisplay(const std::string& key, std::string& out) const {
    const AccountClient& ac = AccountClient::get();
    const bool in = ac.status() == AccountClient::Status::SignedIn;
    if (key == "version") { out = GAME_VERSION; return true; }
    if (key == "account.nickname") {
        // Under stream-safe mode the game shows a nickname but never the
        // account id; a theme can only ask for what is shown anyway.
        out = in ? ac.account().nickname : std::string();
        return true;
    }
    if (key == "account.status") {
        out = in ? od::i18n::tr("Signed in") : od::i18n::tr("Signed out");
        return true;
    }
    if (key == "language") { out = od::i18n::current().endonym; return true; }
    // The loading screens' own (samples in the editor, where nothing loads).
    if (key == "loading.status") {
        out = m_menuEditorOpen ? std::string(od::i18n::tr("Processing turn...")) : m_loadingStatus;
        return true;
    }
    if (key == "loading.percent") { out = std::to_string((int)(loadingShown() * 100.0f)) + "%"; return true; }
    if (key == "loading.tip") {
        out = m_loadingTips.empty() ? std::string()
                                    : std::string(od::i18n::tr(m_loadingTips[m_currentTipIndex % m_loadingTips.size()]));
        return true;
    }
    if (key == "loading.world") {
        if (!m_loadingWorldName.empty()) out = m_loadingWorldName;
        else if (!m_loadingSavePath.empty()) out = std::filesystem::path(m_loadingSavePath).stem().string();
        else out.clear();
        return true;
    }
    if (key == "world.date") {
        out = m_menuEditorOpen && m_mapDate.empty() ? std::string("August 1940") : shownMapDate();
        return true;
    }
    if (key == "settings.tab") {
        out = (m_settingsTab >= 0 && m_settingsTab < TAB_COUNT) ? od::i18n::tr(TAB_NAMES[m_settingsTab]) : "";
        return true;
    }
    if (key == "theme.name") { out = m_menuRt ? m_menuRt->theme().name : std::string(); return true; }
    if (key == "date") {
        const std::time_t t = std::time(nullptr);
        char buf[32];
        std::strftime(buf, sizeof buf, "%Y-%m-%d", std::localtime(&t));
        out = buf;
        return true;
    }
    return false;
}

bool Game::menuCondition(const std::string& c) const {
    if (!c.empty() && c[0] == '!') return !menuCondition(c.substr(1));
    if (c == "dev") return isDeveloper();
    if (c == "signed_in") return AccountClient::get().status() == AccountClient::Status::SignedIn;
    if (c == "can_quit") return kCanQuit;
#ifdef __EMSCRIPTEN__
    if (c == "web") return true;
#else
    if (c == "web") return false;
#endif
    // An unknown condition shows the element: hiding something because of a
    // typo is the harder mistake to notice.
    return true;
}

// ─── the theme set ──────────────────────────────────────────────────────────

void Game::initMenuThemes() {
    // data/menus/ ships (read-only built-ins); data/themes/ is the player's.
    m_menuThemes = std::make_unique<odmenu::ThemeSet>(m_dataDir + "menus/", m_dataDir + "themes/");
    m_menuThemes->scan();
    m_menuRt = std::make_unique<odmenu::Runtime>();
    odmenu::Hooks& h = m_menuRt->hooks;
    h.translate = [](const std::string& s) { return std::string(od::i18n::tr(s)); };
    h.display = [this](const std::string& k, std::string& v) { return menuDisplay(k, v); };
    h.runAction = [this](const std::string& a) { return runMenuAction(a); };
    h.actionEnabled = [this](const std::string& a) { return menuActionEnabled(a); };
    h.condition = [this](const std::string& c) { return menuCondition(c); };
    h.solid = [this](const std::string& id, Rectangle r) {
        // A small button often has a caption just above it: a dusting, no more.
        addWeatherLedge("theme." + id, r, true, true, r.width < 240.0f ? 4.0f : 13.0f);
    };
    h.offerTarget = [this](const std::string& id, Rectangle r) { offerUiTarget(id, r); };
    h.native = [this](const std::string& w, Rectangle r, const odmenu::Element& e, bool) {
        if (w == "menu_background") { drawMenuBackground(); return; }
        if (w == "menu_background_dimmed") { drawMenuBackground(true); return; }
        if (w == "loading_world") { drawLoadingWorld(r); return; }
        // The splash: its own drawing, untouched by the chrome (a square
        // corner on a pair of sunglasses is not a style).
        if (w == "splash_presents" || w == "splash_od") {
            // In the editor it plays round and round, or there is nothing to see.
            const float total = splashTotal();
            const float t = m_menuEditorOpen ? std::fmod((float)GetTime(), total) : m_splashTimer;
            if (w == "splash_od") drawSplashOD(r, t, total); else drawSplashPresents(r, t, total);
            return;
        }
        if (w == "loading_throbber" || w == "loading_bar") {
            // `text` is the moving part, `fill` the bar's empty track.
            const Color acc = hexToColor(m_config.accent());
            Color on = acc, track{40, 40, 50, 255};
            if (!e.style.empty() || e.styleOver.text || e.styleOver.fill) {
                const odmenu::Style st = odmenu::resolveStyle(m_menuRt->theme(), e);
                auto col = [&](const std::optional<odmenu::Rgba>& c, Color fb) {
                    return !c ? fb : c->accent ? Color{acc.r, acc.g, acc.b, c->a} : Color{c->r, c->g, c->b, c->a};
                };
                on = col(st.text, on);
                track = col(st.fill, track);
            }
            if (w == "loading_bar") drawLoadingBar(r, track, on); else drawLoadingThrobber(r, on);
            return;
        }
        // The game's own parts take the theme's chrome; the world behind them,
        // above, does not.
        odTheme::ChromeScope chromed;
        odTheme::g_chrome.screenArea = (float)m_screenW * (float)m_screenH;
        // The main menu's parts (Game_Menus.cpp, drawMainMenuParts). Each draws
        // as if `r` were the screen, and takes its clicks where it is drawn.
        static const std::pair<const char*, unsigned> kMain[] = {
            {"main_backdrop", MMP_BACKDROP}, {"main_header", MMP_HEADER}, {"main_board", MMP_BOARD},
            {"main_items", MMP_ITEMS}, {"main_odstate_message", MMP_ODSTATE}, {"main_corner_icons", MMP_ICONS},
            {"main_tutorial", MMP_TUTORIAL}, {"main_version", MMP_VERSION}, {"main_load_error", MMP_LOAD_ERROR},
            {"main_update_badge", MMP_UPDATE}, {"main_feedback", MMP_FEEDBACK}};
        for (const auto& [name, part] : kMain)
            if (w == name) { drawMainMenuParts(r, part); return; }
        if (w == "main_continue") { drawContinueCard(r, e); addWeatherLedge(w, r); return; }
        if (w == "main_news") { drawNewsCard(r); return; }
        if (w == "world_preview") { drawWorldPreview(r, e); return; }
        if (w == "settings_tabs") { drawSettingsTabs(r, e); return; }
        if (w == "map_editor_dialog") { if (m_mapEditor) m_mapEditor->drawDialogIn(r); return; }
        drawMenuScreenNative(w, r);
    };
    // 1: the game's UI scale (odUi) already magnifies everything drawn in its
    // logical coordinates, which is what the theme's points are.
    h.uiScale = [] { return 1.0f; };
    h.screenSize = [this] { return Vector2{(float)m_screenW, (float)m_screenH}; };
    h.mouse = [this] { return getMouse(); };
    h.reduceMotion = [this] { return m_config.reduceMotion; };
    h.language = [] { return std::string(od::i18n::current().code); };
    h.accent = [this] { return hexToColor(m_config.accent()); };
    // Mirrored in Arabic and Urdu; never in the editor, where a drag to the
    // right has to move the element right.
    h.rightToLeft = [this] { return !m_menuEditorOpen && od::i18n::isRightToLeft(od::i18n::current().code); };
    // "demo:" values live here and nowhere else: what the preview's toggle,
    // slider and dropdown change. Real settings are bound in Phase 4.
    static std::map<std::string, float> demo;
    h.getBool = [](const std::string& k) { return demo[k] > 0.5f; };
    h.setBool = [](const std::string& k, bool v) { demo[k] = v ? 1.0f : 0.0f; };
    h.getFloat = [](const std::string& k) { return demo[k]; };
    h.setFloat = [](const std::string& k, float v) { demo[k] = v; };
    h.getChoice = [](const std::string& k) { return (int)demo[k]; };
    h.setChoice = [](const std::string& k, int i) { demo[k] = (float)i; };
    if (!applyMenuTheme(m_config.menuTheme) && m_config.menuTheme != odmenu::kClassic)
        applyMenuTheme(odmenu::kClassic);
    // OD_MENU_LEGACY: a theme with no screens, so every menu takes the path it
    // takes for a theme that does not describe it -- the game's own drawing,
    // directly. For checking a theme's version of a screen against that.
    if (OD_ENV("OD_MENU_LEGACY")) m_menuRt->themeMut().screens.clear();
}

// ─── main-menu cards ────────────────────────────────────────────────────────

namespace {
// thumb.png from the map a save carries inside it: a zip (the .odmap) inside
// a zip (the .odsv). Nothing is written to disk.
// thumb.png out of an .odmap held in memory, at its own size -- not resized,
// so the pixels stay pixels when the card scales them up.
Texture2D thumbFromOdmapBytes(const void* bytes, size_t size) {
    Texture2D tex{};
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, bytes, size, 0)) return tex;
    size_t pngSize = 0;
    void* png = mz_zip_reader_extract_file_to_heap(&zip, "thumb.png", &pngSize, 0);
    if (png) {
        Image img = LoadImageFromMemory(".png", (const unsigned char*)png, (int)pngSize);
        if (img.data) {
            tex = LoadTextureFromImage(img);
            SetTextureFilter(tex, TEXTURE_FILTER_POINT);   // the board is pixels; so is its preview
            UnloadImage(img);
        }
        mz_free(png);
    }
    mz_zip_reader_end(&zip);
    return tex;
}
Texture2D thumbFromOdmap(const std::string& path) {
    int size = 0;
    unsigned char* data = LoadFileData(path.c_str(), &size);
    if (!data) return Texture2D{};
    const Texture2D t = thumbFromOdmapBytes(data, (size_t)size);
    UnloadFileData(data);
    return t;
}
Texture2D thumbFromSave(const std::string& savePath) {
    Texture2D tex{};
    int size = 0;
    unsigned char* data = LoadFileData(savePath.c_str(), &size);
    if (!data) return tex;
    mz_zip_archive outer{};
    if (mz_zip_reader_init_mem(&outer, data, (size_t)size, 0)) {
        size_t mapSize = 0;
        void* map = mz_zip_reader_extract_file_to_heap(&outer, "map.odmap", &mapSize, 0);
        if (map) {
            tex = thumbFromOdmapBytes(map, mapSize);
            mz_free(map);
        }
        mz_zip_reader_end(&outer);
    }
    UnloadFileData(data);
    return tex;
}
Color styleColor(const std::optional<odmenu::Rgba>& c, Color acc, Color fallback) {
    if (!c) return fallback;
    if (c->accent) return Color{acc.r, acc.g, acc.b, c->a};
    return Color{c->r, c->g, c->b, c->a};
}
}  // namespace

const SaveMetadata& Game::saveMeta(const std::string& file) {
    namespace fs = std::filesystem;
    const fs::path path = fs::path(m_dataDir) / "saves" / file;
    std::error_code ec;
    const long long mt = (long long)fs::last_write_time(path, ec).time_since_epoch().count();
    const unsigned long long sz = ec ? 0 : (unsigned long long)fs::file_size(path, ec);
    CachedSaveMeta& c = m_saveMetaCache[file];
    if (c.mtime != mt || c.size != sz || (mt == 0 && sz == 0)) {
        c.meta = SaveManager::readMetadata(path.string());
        c.mtime = mt;
        c.size = sz;
    }
    return c.meta;
}

void Game::warmSaveMetaCache(double budgetMs) {
    namespace fs = std::filesystem;
    // The queue is refilled at most every 10 s: listing the folder is cheap,
    // reading what is in it is what the budget is for.
    if (m_saveMetaQueue.empty() && GetTime() - m_saveMetaQueuedAt > 10.0) {
        m_saveMetaQueuedAt = GetTime();
        std::vector<std::string> files;
        scanDirectory(m_dataDir + "saves", ".odsv", files);
        for (const std::string& f : files) {
            auto it = m_saveMetaCache.find(f);
            std::error_code ec;
            const auto mt = (long long)fs::last_write_time(fs::path(m_dataDir) / "saves" / f, ec)
                                .time_since_epoch().count();
            if (it == m_saveMetaCache.end() || it->second.mtime != mt) m_saveMetaQueue.push_back(f);
        }
    }
    const double until = GetTime() + budgetMs / 1000.0;
    while (!m_saveMetaQueue.empty() && GetTime() < until) {
        saveMeta(m_saveMetaQueue.back());
        m_saveMetaQueue.pop_back();
    }
}

void Game::drawContinueCard(Rectangle r, const odmenu::Element& e) {
    // The newest save, by the file's own time -- a stat per save, not a zip:
    // opening all 800 to compare the dates inside them was a half-second
    // stall on the main menu every 5 s. Only the newest is then read.
    if (GetTime() - m_continueScanAt > 5.0) {
        namespace fs = std::filesystem;
        m_continueScanAt = GetTime();
        m_continue = ContinueInfo{};
        std::vector<std::string> files;
        scanDirectory(m_dataDir + "saves", ".odsv", files);
        std::vector<std::pair<long long, std::string>> byTime;
        for (const std::string& fn : files) {
            std::error_code ec;
            const long long t = (long long)fs::last_write_time(fs::path(m_dataDir) / "saves" / fn, ec)
                                    .time_since_epoch().count();
            if (!ec) byTime.push_back({t, fn});
        }
        // A copied or synced save has a new file time and an old game in it,
        // so the last few files are asked when they were really played.
        const size_t n = std::min<size_t>(5, byTime.size());
        std::partial_sort(byTime.begin(), byTime.begin() + n, byTime.end(), std::greater<>());
        for (size_t i = 0; i < n; ++i) {
            const SaveMetadata& meta = saveMeta(byTime[i].second);
            if (m_continue.has && meta.lastPlayed <= m_continue.when) continue;
            m_continue = {true, byTime[i].second, meta.saveName.empty() ? byTime[i].second : meta.saveName,
                          meta.lastPlayed, meta.turnCount};
        }
    }
    if (!m_continue.has) { drawFirstWorldCard(r, e); return; }
    if (m_continueThumbOf != m_continue.file) {
        if (m_continueThumb.id) UnloadTexture(m_continueThumb);
        m_continueThumb = thumbFromSave(m_dataDir + "saves/" + m_continue.file);
        m_continueThumbOf = m_continue.file;
    }
    offerUiTarget("main.continue", r);
    if (drawWorldCard(r, e, m_continueThumb, T("Continue"), m_continue.name, m_continue.turn, m_continue.when,
                      m_mainMenuInputLive && m_menuIntro >= 1.0f)) {
        Audio::get().playSfx("click");
        startLoadedGame(m_continue.file);
    }
}

std::string Game::prettyPlayedAt(const std::string& iso) {
    std::string when = iso.substr(0, 16);
    if (when.size() > 10 && when[10] == 'T') when[10] = ' ';
    return when;
}

bool Game::drawWorldCard(Rectangle r, const odmenu::Element& e, const Texture2D& thumb, const char* kicker,
                         const std::string& name, int turn, const std::string& when, bool live) {
    const odmenu::Style st = odmenu::resolveStyle(m_menuRt->theme(), e);
    const Color accent = hexToColor(m_config.accent());
    const Vector2 m = getMouse();
    const bool hov = live && CheckCollisionPointRec(m, r);
    const float rad = std::min(1.0f, *st.radius) * 0.25f;
    const Color fill = styleColor(hov ? st.fillHover : st.fill, accent, Color{20, 22, 30, 230});
    const Color edge = styleColor(hov ? st.borderHover : st.border, accent, Color{90, 95, 110, 190});
    const float bw = std::max(1.0f, *st.borderWidth);
    if (st.shadow && st.shadow->a > 0 && *st.shadowOffset > 0)
        DrawRectangleRounded({r.x + *st.shadowOffset, r.y + *st.shadowOffset, r.width, r.height}, rad, 8,
                             styleColor(st.shadow, accent, BLANK));
    DrawRectangleRounded(r, rad, 8, fill);

    // The world itself, as large as the card allows at its own shape.
    const float band = std::min(118.0f, r.height * 0.45f);
    const Rectangle pic{r.x + bw, r.y + bw, r.width - 2 * bw, r.height - 2 * bw};
    if (thumb.id) {
        const float tw = (float)thumb.width, th = (float)thumb.height;
        // Cover the card: crop the thumbnail to the card's shape, centred.
        float sw = tw, sh = tw * pic.height / pic.width;
        if (sh > th) { sh = th; sw = th * pic.width / pic.height; }
        const Rectangle src{(tw - sw) / 2, (th - sh) / 2, sw, sh};
        DrawTexturePro(thumb, src, pic, {0, 0}, 0, hov ? WHITE : Color{215, 215, 220, 255});
    }
    // Words over the picture need ground under them.
    DrawRectangleGradientV((int)pic.x, (int)(pic.y + pic.height - band - 40), (int)pic.width, 40,
                           Color{0, 0, 0, 0}, Color{8, 10, 14, 225});
    DrawRectangle((int)pic.x, (int)(pic.y + pic.height - band), (int)pic.width, (int)band, Color{8, 10, 14, 225});
    DrawRectangleRoundedLinesEx(r, rad, 8, bw, edge);

    const bool rtl = menuMirrored();
    const int pad = 22;
    const int innerW = (int)r.width - 2 * pad;
    auto line = [&](const std::string& s, int y, int size, Color c) {
        int fs = size;
        const std::string fit = odText::fitToWidth(s, innerW, fs, 11);
        const int tw = MeasureText(fit.c_str(), fs);
        const int x = rtl ? (int)(r.x + r.width) - pad - tw : (int)r.x + pad;
        DrawText(fit.c_str(), x, y, fs, c);
        return fs;
    };
    int y = (int)(pic.y + pic.height - band) + 16;
    y += line(kicker, y, 15, accent) + 8;
    y += line(name, y, 28, WHITE) + 10;
    char turnS[64];
    snprintf(turnS, sizeof turnS, T("Turn %d"), turn);
    std::string meta = turnS;
    if (!when.empty() && when != "unknown") meta += std::string("   ") + T("Last played") + " " + prettyPlayedAt(when);
    line(meta, y, 15, Color{175, 182, 194, 255});
    return hov && clickReleasedHere();
}

void Game::drawLoadingThrobber(Rectangle r, Color c) const {
    // Eight squares round a ring, the bright one walking clockwise.
    static const int at[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}};
    const float u = std::min(r.width, r.height) / 44.0f, sq = 12.0f * u, step = 16.0f * u;
    const float cx = r.x + r.width / 2, cy = r.y + r.height / 2;
    for (int i = 0; i < 8; ++i) {
        const float t = std::fmod((float)GetTime() / 1.2f + (float)i / 8.0f, 1.0f);
        DrawRectangleRec({cx + at[i][0] * step - sq / 2, cy + at[i][1] * step - sq / 2, sq, sq},
                         ColorAlpha(c, (1.0f - t) * (c.a / 255.0f)));
    }
}

void Game::drawLoadingBar(Rectangle r, Color track, Color fill) const {
    DrawRectangleRec(r, track);
    const float w = r.width * std::clamp(loadingShown(), 0.0f, 1.0f);
    DrawRectangleRec({menuMirrored() ? r.x + r.width - w : r.x, r.y, w, r.height}, fill);
}

void Game::drawLoadingWorld(Rectangle r) {
    Texture2D tex{};
    if (m_currentScreen == SCREEN_PLAYING) {
        tex = m_popupBackdrop;   // the frame as it was when Process Turn was pressed
    } else {
        const std::string& of = !m_loadingSavePath.empty() ? m_loadingSavePath : m_loadingOdmPath;
        if (!of.empty() && m_loadingWorldTexOf != of) {
            if (m_loadingWorldTex.id) UnloadTexture(m_loadingWorldTex);
            m_loadingWorldTex = Texture2D{};
            m_loadingWorldTexOf = of;
            // The preview is read out of the whole file, so not out of a huge
            // one: this is the screen that should make a load feel shorter.
            std::error_code ec;
            const auto size = std::filesystem::file_size(of, ec);
            if (!ec && size < 48u * 1024u * 1024u)
                m_loadingWorldTex = !m_loadingSavePath.empty() ? thumbFromSave(of) : thumbFromOdmap(of);
        }
        tex = m_loadingWorldTex;
    }
    if (!tex.id) {   // a map with no preview: the menu's world, if it is still loaded
        DrawRectangleRec(r, Color{10, 10, 15, 255});
        drawMenuBackground();
        return;
    }
    // Cover the rectangle, centred.
    const float tw = (float)tex.width, th = (float)tex.height;
    float sw = tw, sh = tw * r.height / r.width;
    if (sh > th) { sh = th; sw = th * r.width / r.height; }
    DrawTexturePro(tex, {(tw - sw) / 2, (th - sh) / 2, sw, sh}, r, {0, 0}, 0, WHITE);
}

void Game::drawWorldPreview(Rectangle r, const odmenu::Element& e) {
    // Not while the list has a dialog up (delete, settings, rename): that is
    // what the player is looking at, and the card would take its clicks.
    if (m_showDeleteConfirm || m_showWorldSettings || m_showRenameDialog) return;
    // The row last pointed at, so the card stays put while the pointer
    // travels to it; a keyboard move of the selection takes it over.
    if (m_fileIndex != m_worldPreviewSel) { m_worldPreviewSel = m_fileIndex; m_worldPreview = m_fileIndex; }
    if (m_worldHover >= 0) m_worldPreview = m_worldHover;
    const int idx = m_worldPreview;
    if (idx < 0 || idx >= (int)m_worldInfos.size()) return;
    const SaveWorldInfo& wi = m_worldInfos[idx];
    auto it = m_saveThumbs.find(wi.filename);
    if (it == m_saveThumbs.end()) {
        if (m_saveThumbs.size() >= 24) {   // a long list hovered end to end
            for (auto& [f, t] : m_saveThumbs) if (t.id) UnloadTexture(t);
            m_saveThumbs.clear();
        }
        it = m_saveThumbs.emplace(wi.filename, thumbFromSave(m_dataDir + "saves/" + wi.filename)).first;
    }
    offerUiTarget("world_browser.preview", r);
    if (drawWorldCard(r, e, it->second, T("Load World"), wi.worldName, wi.turnCount,
                      wi.lastPlayed, true)) {
        Audio::get().playSfx("click");
        SaveManager::updateLastPlayed(m_dataDir + "saves/" + wi.filename);
        startLoadedGame(wi.filename);
    }
}

// No save yet: the same place, offering the start instead of the return.
// The standard map's own preview, so the card is a picture of what you get.
void Game::drawFirstWorldCard(Rectangle r, const odmenu::Element& e) {
    offerUiTarget("main.continue", r);
    const odmenu::Style st = odmenu::resolveStyle(m_menuRt->theme(), e);
    const Color accent = hexToColor(m_config.accent());
    const Vector2 m = getMouse();
    const bool live = m_mainMenuInputLive && m_menuIntro >= 1.0f;
    const float rad = std::min(1.0f, *st.radius) * 0.25f;
    const float bw = std::max(1.0f, *st.borderWidth);
    if (st.shadow && st.shadow->a > 0 && *st.shadowOffset > 0)
        DrawRectangleRounded({r.x + *st.shadowOffset, r.y + *st.shadowOffset, r.width, r.height}, rad, 8,
                             styleColor(st.shadow, accent, BLANK));
    DrawRectangleRounded(r, rad, 8, styleColor(st.fill, accent, Color{20, 22, 30, 230}));
    const Rectangle pic{r.x + bw, r.y + bw, r.width - 2 * bw, r.height - 2 * bw};
    if (m_firstWorldThumbOf != "STDmaps/map.odmap") {
        m_firstWorldThumb = thumbFromOdmap(m_dataDir + "STDmaps/map.odmap");
        m_firstWorldThumbOf = "STDmaps/map.odmap";
    }
    const Texture2D t = m_firstWorldThumb;
    if (t.id) {
        const float tw = (float)t.width, th = (float)t.height;
        float sw = tw, sh = tw * pic.height / pic.width;
        if (sh > th) { sh = th; sw = th * pic.width / pic.height; }
        DrawTexturePro(t, {(tw - sw) / 2, (th - sh) / 2, sw, sh}, pic, {0, 0}, 0, Color{215, 215, 220, 255});
    }
    const float band = std::min(118.0f, r.height * 0.45f);
    DrawRectangleGradientV((int)pic.x, (int)(pic.y + pic.height - band - 40), (int)pic.width, 40,
                           Color{0, 0, 0, 0}, Color{8, 10, 14, 225});
    DrawRectangle((int)pic.x, (int)(pic.y + pic.height - band), (int)pic.width, (int)band, Color{8, 10, 14, 225});
    DrawRectangleRoundedLinesEx(r, rad, 8, bw, styleColor(st.border, accent, Color{90, 95, 110, 190}));

    const bool rtl = menuMirrored();
    const int pad = 22;
    const int top = (int)(pic.y + pic.height - band) + 16;
    int fs = 28;
    const std::string head = odText::fitToWidth(T("New World"), (int)r.width - 2 * pad, fs, 14);
    const int hw = MeasureText(head.c_str(), fs);
    DrawText(head.c_str(), rtl ? (int)(r.x + r.width) - pad - hw : (int)r.x + pad, top, fs, WHITE);

    // Two ways in, as buttons on the band: the quick one and the taught one.
    struct B { const char* label; const char* action; bool primary; };
    const B bs[] = {{"Quick Start", "start:quickstart", true}, {"Tutorial", "start:tutorial", false}};
    float bx = rtl ? r.x + r.width - pad : r.x + pad;
    const float by = (float)top + fs + 14, bh = 36;
    for (const B& b : bs) {
        const char* label = T(b.label);
        const float w = (float)MeasureText(label, 17) + 36;
        const Rectangle br{rtl ? bx - w : bx, by, w, bh};
        const bool hov = live && CheckCollisionPointRec(m, br);
        const Color face = b.primary ? (hov ? ColorBrightness(accent, -0.25f) : ColorBrightness(accent, -0.45f))
                                     : (hov ? Color{40, 46, 58, 255} : Color{24, 28, 36, 255});
        DrawRectangleRec(br, face);
        DrawRectangleLinesEx(br, 2, hov ? Color{200, 210, 224, 255} : (b.primary ? accent : Color{74, 85, 102, 255}));
        DrawText(label, (int)(br.x + 18), (int)(br.y + (bh - 17) / 2), 17, WHITE);
        offerUiTarget(std::string("main.continue.") + (b.primary ? "quickstart" : "tutorial"), br);
        if (hov && clickReleasedHere()) {
            Audio::get().playSfx("click");
            runMenuAction(b.action);
        }
        bx += rtl ? -(w + 12) : (w + 12);
    }
}

void Game::drawNewsCard(Rectangle r) {
    if (liveAnnouncements().empty()) return;
    const Color accent = hexToColor(m_config.accent());
    const char* head = T("Announcements");
    const int hx = menuMirrored() ? (int)(r.x + r.width) - MeasureText(head, 15) : (int)r.x;
    DrawText(head, hx, (int)r.y, 15, accent);
    const int top = 26;
    drawAnnouncementBoard((int)r.x, (int)r.y + top, (int)r.width, (int)r.height - top, getMouse(),
                          m_mainMenuInputLive && clickReleasedHere());
}

bool Game::menuMirrored() const { return m_menuRt && m_menuRt->mirrored(); }

// The main menu's list as buttons, when the theme gives main.items a style
// (Game_Menus.cpp, MainItemSkin). Read once per theme, because the clicking
// needs the same geometry as the drawing and has no element to ask.
void Game::applyMainItemSkin() {
    m_mainItemSkin = MainItemSkin{};
    m_mainHeaderSkin = MainHeaderSkin{};
    const odmenu::Screen* sc = m_menuRt->theme().screen("main");
    // The title block: its size and side, when the theme styles main.header.
    if (const odmenu::Element* h = sc ? odmenu::findElement(*sc, "main.header") : nullptr) {
        const odmenu::Style& o = h->styleOver;
        if (!h->style.empty() || o.fontSize || o.align || o.padding) {
            const odmenu::Style st = odmenu::resolveStyle(m_menuRt->theme(), *h);
            m_mainHeaderSkin.on = true;
            m_mainHeaderSkin.titleSize = std::clamp((int)std::lround(*st.fontSize), 26, 120);
            m_mainHeaderSkin.align = *st.align == "left" ? 1 : *st.align == "right" ? 2 : 0;
            m_mainHeaderSkin.pad = (int)std::lround(*st.padding);
        }
    }
    m_mainItemSkin = itemSkinFor("main", "main.items");
    // The theme's own Account buttons, so the list need not carry one too.
    m_themeAccountConds.clear();
    if (sc)
        odmenu::forEach(sc->elements, [&](const odmenu::Element& el) {
            if (!el.hidden && el.action == "open:account") m_themeAccountConds.push_back(el.visible);
        });
    m_pauseItemSkin = itemSkinFor("pause", "pause.body");
    // Settings' categories as their own column, when a screen places one.
    m_settingsTabSkin = MainItemSkin{};
    const char* kSettings[2] = {"settings", "settings_ingame"};
    for (int i = 0; i < 2; ++i) {
        m_settingsTabsOutside[i] = false;
        const odmenu::Screen* ss = m_menuRt->theme().screen(kSettings[i]);
        if (!ss) continue;
        odmenu::forEach(ss->elements, [&](const odmenu::Element& el) {
            if (el.tmpl != odmenu::Template::Native || el.native != "settings_tabs" || el.hidden) return;
            m_settingsTabsOutside[i] = true;
            if (!m_settingsTabSkin.on) m_settingsTabSkin = itemSkinFor(kSettings[i], el.id.c_str());
        });
    }
}

bool Game::settingsTabsOutside() const {
    if (!m_menuRt) return false;
    const std::string& cur = m_menuRt->current();
    if (cur == "settings") return m_settingsTabsOutside[0];
    if (cur == "settings_ingame") return m_settingsTabsOutside[1];
    return false;
}

void Game::selectSettingsTab(int t) {
    if (t == m_settingsTab) return;
    m_settingsTab = t;
    m_settingsIndex = 0;
    m_settingsScroll = 0;
    m_keybindFilter.clear();
    m_keybindFilterActive = false;
    Audio::get().playSfx("click_light");
}

Game::MainItemSkin Game::settingsRowSkin() const {
    MainItemSkin k = m_settingsTabSkin;
    if (!k.on) {   // unstyled: plain rows, so the column is never empty
        k.on = true;
        k.fill = BLANK; k.fillHover = Color{255, 255, 255, 18}; k.fillSel = Color{255, 255, 255, 26};
        k.border = Color{60, 66, 78, 255}; k.borderHover = Color{200, 210, 224, 255};
        k.text = Color{220, 225, 232, 255}; k.textHover = WHITE;
        k.radius = 0; k.borderW = 1; k.fontSize = 20; k.pad = 11; k.gap = -1; k.align = 1;
    }
    return k;
}

void Game::drawSettingsTabs(Rectangle r, const odmenu::Element&) {
    const MainItemSkin k = settingsRowSkin();
    const Vector2 m = getMouse();
    const bool busy = m_editingValue || m_waitingForKey;
    const int h = k.fontSize + 2 * k.pad;
    int row = 0;
    for (int t = 0; t < TAB_COUNT; ++t) {
        if (t == 4 && !m_config.debugMode) continue;   // Advanced: developers only
        const Rectangle b{r.x + 32, r.y + (float)(row * (h + k.gap)), r.width - 64, (float)h};
        ++row;
        if (b.y + b.height > r.y + r.height) break;
        const bool hov = !busy && CheckCollisionPointRec(m, b);
        offerUiTarget(std::string("settings.tab.") + std::to_string(t), b);
        drawSkinnedItem(k, b, T(TAB_NAMES[t]), k.fontSize, t == m_settingsTab, hov);
        if (hov && clickReleasedHere()) selectSettingsTab(t);
    }
}

Game::MainItemSkin Game::itemSkinFor(const char* screen, const char* id) const {
    MainItemSkin k;
    const odmenu::Screen* sc = m_menuRt->theme().screen(screen);
    const odmenu::Element* e = sc ? odmenu::findElement(*sc, id) : nullptr;
    if (!e) return k;
    const odmenu::Style& o = e->styleOver;
    const bool inline_ = o.fill || o.border || o.text || o.fontSize || o.padding || o.radius;
    if (e->style.empty() && !inline_) return k;   // Classic: the words, as always
    const odmenu::Style st = odmenu::resolveStyle(m_menuRt->theme(), *e);
    const Color acc = hexToColor(m_config.accent());
    auto col = [&](const std::optional<odmenu::Rgba>& c) {
        if (!c) return BLANK;
        if (c->accent) return Color{acc.r, acc.g, acc.b, c->a};
        return Color{c->r, c->g, c->b, c->a};
    };
    k.on = true;
    k.fill = col(st.fill); k.fillHover = col(st.fillHover); k.fillSel = col(st.fillPress);
    k.border = col(st.border); k.borderHover = col(st.borderHover);
    k.text = col(st.text); k.textHover = col(st.textHover);
    k.shadow = col(st.shadow); k.shadowOff = *st.shadowOffset;
    k.radius = *st.radius; k.borderW = *st.borderWidth;
    k.fontSize = (int)std::lround(*st.fontSize);
    k.pad = (int)std::lround(*st.padding);
    // stack.gap is the air between buttons; -1 overlaps their borders into
    // one hairline, a list rather than a pile.
    if (e->stack.on) k.gap = std::max(-2, (int)std::lround(e->stack.gap));
    const std::string al = *st.align;
    k.align = al == "left" ? 1 : al == "right" ? 2 : 0;
    return k;
}

void Game::drawSkinnedItem(const MainItemSkin& k, Rectangle r, const char* label, int fontSize,
                           bool sel, bool hov, float alpha) const {
    auto fade = [&](Color c) { return ColorAlpha(c, alpha * (c.a / 255.0f)); };
    const Color accent = hexToColor(m_config.accent());
    const bool rtl = menuMirrored();
    const float rad = std::min(1.0f, k.radius);
    if (k.shadow.a > 0 && k.shadowOff > 0)
        DrawRectangleRounded({r.x + k.shadowOff, r.y + k.shadowOff, r.width, r.height}, rad, 8, fade(k.shadow));
    DrawRectangleRounded(r, rad, 8, fade(sel ? k.fillSel : hov ? k.fillHover : k.fill));
    if (k.borderW > 0)
        DrawRectangleRoundedLinesEx(r, rad, 8, k.borderW, fade(sel ? accent : hov ? k.borderHover : k.border));
    // A solid selection says it by itself, in ink that reads on it. A faint
    // one gets a mark on its leading edge, in the reading direction.
    const bool solid = sel && k.fillSel.a > 200;
    if (sel && !solid) {
        const float bw = 4.0f, inset = std::max(4.0f, r.height * rad * 0.5f);
        DrawRectangleRec({rtl ? r.x + r.width - bw - 2 : r.x + 2, r.y + inset, bw, r.height - 2 * inset},
                         fade(accent));
    }
    const int tw = MeasureText(label, fontSize);
    int align = k.align;
    if (rtl && align != 0) align = 3 - align;
    const int tx = align == 1 ? (int)r.x + k.pad + 8
                 : align == 2 ? (int)(r.x + r.width) - k.pad - 8 - tw
                              : (int)(r.x + (r.width - tw) / 2);
    DrawText(label, tx, (int)(r.y + (r.height - fontSize) / 2), fontSize,
             fade(solid ? inkOn(k.fillSel) : sel ? WHITE : hov ? k.textHover : k.text));
}

// The theme's chrome (theme.json "chrome") into the draw-call transform
// (src/Theme.h) and the text size (src/Access.h). No chrome is the identity.
void Game::applyMenuChrome() {
    const odmenu::Chrome& c = m_menuRt->theme().chrome;
    odTheme::ChromeParams p;
    p.on = !c.empty();
    if (c.tint) {
        const int avg = (c.tint->r + c.tint->g + c.tint->b) / 3;
        p.tintR = c.tint->r - avg; p.tintG = c.tint->g - avg; p.tintB = c.tint->b - avg;
    }
    p.tintAmount = c.tintAmount.value_or(c.tint ? 1.0f : 0.0f);
    p.panelAlpha = (unsigned char)std::lround(255.0f * c.panelOpacity.value_or(0.0f));
    p.textLift = c.textLift.value_or(0.0f);
    p.corners = c.corners.value_or(1.0f);
    p.ledger = c.ledgerLists.value_or(false);
    odTheme::g_chrome = p;
    odAccess::g_themeTextScale = c.textScale.value_or(1.0f);
}

bool Game::applyMenuTheme(const std::string& name) {
    if (!m_menuThemes || !m_menuRt) return false;
    odmenu::Theme t;
    odmenu::Assets a;
    odmenu::Problems p;
    if (!m_menuThemes->load(name, t, a, p)) {
        m_menuThemeProblems = p.errors;
        for (const std::string& e : p.errors) LoadLog() << "[MENU] " << e << std::endl;
        return false;
    }
    for (const std::string& w : p.warnings) LoadLog() << "[MENU] warning: " << w << std::endl;
    m_menuThemeProblems.clear();
    const std::string screen = m_menuRt->current();
    m_menuRt->setTheme(std::move(t), std::move(a));
    m_menuBodyArea.clear();   // a part the new theme removed must not keep its old place
    applyMenuChrome();
    applyMainItemSkin();
    if (!screen.empty() && m_menuRt->hasScreen(screen)) m_menuRt->enter(screen);
    m_menuThemeStamp = m_menuThemes->stamp(name);
    return true;
}

void Game::menuThemeTick(float dt) {
    if (!m_menuThemes || !m_menuRt) return;
    m_menuThemeCheck += dt;
    if (m_menuThemeCheck < 1.0f) return;
    m_menuThemeCheck = 0.0f;
    const std::string& name = m_menuRt->theme().name;
    if (name.empty()) return;
    const long long st = m_menuThemes->stamp(name);
    if (st != 0 && st != m_menuThemeStamp) {
        m_menuThemeStamp = st;   // a broken edit is not retried every second
        if (applyMenuTheme(name)) LoadLog() << "[MENU] reloaded \"" << name << "\"" << std::endl;
    }
}

// ─── Phase 1 preview ────────────────────────────────────────────────────────
//
// OD_MENU_PREVIEW=<screen> draws that screen of the current theme on the main
// menu, with its actions live, so the engine can be seen working before any
// screen is ported (plan Phase 3). Absent, this is one branch per frame.
bool Game::menuPreviewFrame() {
    // "<screen>" on the current theme, or "<theme>:<screen>" -- split at the
    // LAST colon, because a theme name may hold anything but a path.
    static const std::string spec = OD_ENV("OD_MENU_PREVIEW") ? OD_ENV("OD_MENU_PREVIEW") : "";
    static bool applied = false;
    if (spec.empty() || !m_menuRt) return false;
    const size_t colon = spec.rfind(':');
    const std::string screen = colon == std::string::npos ? spec : spec.substr(colon + 1);
    if (!applied && colon != std::string::npos) {
        applied = true;
        applyMenuTheme(spec.substr(0, colon));
    }
    if (m_menuRt->current() != screen) {
        if (!m_menuRt->hasScreen(screen)) return false;
        m_menuRt->enter(screen);
    }
    const Vector2 mouse = getMouse();
    m_menuRt->update(GetFrameTime(), mouse, IsMouseButtonPressed(MOUSE_BUTTON_LEFT),
                     IsMouseButtonDown(MOUSE_BUTTON_LEFT), clickReleasedHere());
    m_menuRt->draw();
    return true;
}

// ─── themed screens (Phase 3) ───────────────────────────────────────────────

// This screen's parts say afresh, as they draw, where they are; a hidden one
// says nothing and so takes no input. ONLY this screen's: the pause menu is
// drawn over the HUD, and clearing everything there cost the HUD its input for
// the first frame after every unpause.
void Game::forgetNativeAreas(const std::string& id) {
    if (const odmenu::Screen* sc = m_menuRt->theme().screen(id))
        odmenu::forEach(sc->elements, [&](const odmenu::Element& e) {
            if (e.tmpl == odmenu::Template::Native) m_menuBodyArea.erase(e.native);
        });
}

bool Game::drawThemedScreen(const std::string& id) {
    if (!m_menuRt || !m_menuRt->hasScreen(id)) return false;
    forgetNativeAreas(id);
    if (m_menuRt->current() != id) m_menuRt->enter(id);
    m_menuRt->update(GetFrameTime(), getMouse(), IsMouseButtonPressed(MOUSE_BUTTON_LEFT),
                     IsMouseButtonDown(MOUSE_BUTTON_LEFT), clickReleasedHere());
    // The screen's own text size (screen "textScale"), for everything it
    // draws; MenuInputScope applies the same to its clicks.
    const float oldScale = odAccess::g_themeTextScale;
    if (const odmenu::Screen* sc = m_menuRt->theme().screen(id); sc && sc->textScale)
        odAccess::g_themeTextScale = oldScale * *sc->textScale;
    m_menuRt->draw();
    odAccess::g_themeTextScale = oldScale;
    return true;
}

void Game::drawMenuScreenNative(const std::string& name, Rectangle r) {
    static const std::pair<const char*, void (Game::*)()> kBodies[] = {
        {"singleplayer_body", &Game::drawSingleplayerBody},
        {"campaigns_body", &Game::drawCampaignsBody},
        {"community_body", &Game::drawCommunityBody},
        {"credits_body", &Game::drawCreditsBody},
        {"pause_body", &Game::drawPauseBody},
        // The in-game HUD's parts, "hud" and "hud_top" (Game_Render.cpp).
        {"hud_bottom_panel", &Game::drawBottomPanel},
        {"hud_bulk", &Game::drawHudBulk},
        {"hud_sidebar", &Game::drawSidebarButtons},
        {"hud_touch_menu", &Game::drawTouchMenuButton},
        {"hud_country_panel", &Game::drawHudCountryPanel},
        {"hud_turn_controls", &Game::drawTurnControls},
        {"hud_tab_panel", &Game::drawHudTabPanel},
        {"hud_country_profile", &Game::drawHudCountryProfile},
        {"hud_notifications", &Game::drawNotifications},
        {"hud_country_finder", &Game::drawCountryFinder},
        {"hud_ui_hint", &Game::drawUiHint},
        {"hud_ceasefire", &Game::drawHudCeasefire},
        {"world_browser_body", &Game::drawWorldBrowserBody},
        {"file_browser_body", &Game::drawFileBrowserBody},
        {"map_browser_body", &Game::drawMapBrowserBody},
        {"country_select_body", &Game::drawCountrySelectBody},
        {"achievements_body", &Game::drawAchievementsBody},
        {"mods_body", &Game::drawModsMenuBody},
        {"multiplayer_body", &Game::drawMultiplayerMenuBody},
        {"account_body", &Game::drawAccountMenuBody},
        {"settings_body", &Game::drawSettingsBody},
    };
    for (const auto& [n, fn] : kBodies) {
        if (name != n) continue;
        m_menuBodyArea[name] = r;
        const bool oldInPanel = m_bodyInPanel;
        m_bodyInPanel = r.width < (float)m_screenW - 1.0f;
        // Drawn as if `r` were the screen: the size for the call, the origin
        // by the matrix. Classic gives the whole window, which changes nothing.
        ScreenScope scope(this, r);
        // A veil is a fill over most of the area the part was GIVEN: a screen
        // body that dims its own panel is not a panel to make opaque.
        const float oldArea = odTheme::g_chrome.screenArea;
        odTheme::g_chrome.screenArea = r.width * r.height;
        const Vector2 oldOrigin = m_inputOrigin;
        m_inputOrigin = Vector2{oldOrigin.x + r.x, oldOrigin.y + r.y};   // hover tests inside the body
        rlPushMatrix();
        rlTranslatef(r.x, r.y, 0);
        (this->*fn)();
        rlPopMatrix();
        m_inputOrigin = oldOrigin;
        odTheme::g_chrome.screenArea = oldArea;
        m_bodyInPanel = oldInPanel;
        return;
    }
}

Game::MenuInputScope::MenuInputScope(Game* game, const std::string& screenId, const std::string& body) : g(game) {
    // The theme does not draw this screen: the old layout, untouched.
    if (!g->m_menuRt || !g->m_menuRt->hasScreen(screenId)) return;
    auto it = g->m_menuBodyArea.find(body);
    if (it == g->m_menuBodyArea.end()) {
        // Drawn by the theme, but without the body: nothing of it to click.
        // (The first frame of a screen, before anything is drawn, lands here
        // too, which costs one frame of input and nothing else.)
        live = false;
        return;
    }
    moved = true;
    oldTextScale = odAccess::g_themeTextScale;
    if (const odmenu::Screen* sc = g->m_menuRt->theme().screen(screenId); sc && sc->textScale)
        odAccess::g_themeTextScale = oldTextScale * *sc->textScale;
    oldOrigin = g->m_inputOrigin;
    ow = g->m_screenW;
    oh = g->m_screenH;
    const Rectangle r = it->second;
    g->m_inputOrigin = Vector2{oldOrigin.x + r.x, oldOrigin.y + r.y};
    g->m_screenW = (int)r.width;
    g->m_screenH = (int)r.height;
}

Game::MenuInputScope::~MenuInputScope() {
    if (!moved) return;
    odAccess::g_themeTextScale = oldTextScale;
    g->m_inputOrigin = oldOrigin;
    g->m_screenW = ow;
    g->m_screenH = oh;
}

// One of the in-game HUD's layers, "hud" or "hud_top", in its own runtime
// layer so it never disturbs the screen a menu is on. False when the theme has
// no such screen: drawInner then draws the parts itself, which is the same.
bool Game::drawHudLayer(const std::string& id) {
    if (!m_menuRt || !m_menuRt->hasScreen(id)) return false;
    forgetNativeAreas(id);
    m_menuRt->frameLayer(id, GetFrameTime(), getMouse(), IsMouseButtonPressed(MOUSE_BUTTON_LEFT),
                         IsMouseButtonDown(MOUSE_BUTTON_LEFT), clickReleasedHere());
    return true;
}
