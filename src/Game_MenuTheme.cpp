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
#include "GameInternals.h"
#include "Audio.h"
#include "menu/MenuRuntime.h"
#include "mods/ModManager.h"
#include "net/AccountClient.h"
#include "i18n/Locale.h"
#include "util/OdEnv.h"
#include "rlgl.h"

#include <ctime>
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
    h.offerTarget = [this](const std::string& id, Rectangle r) { offerUiTarget(id, r); };
    h.native = [this](const std::string& w, Rectangle r, const odmenu::Element&, bool) {
        if (w == "menu_background") { drawMenuBackground(); return; }
        if (w == "menu_background_dimmed") { drawMenuBackground(true); return; }
        // The main menu's parts (Game_Menus.cpp, drawMainMenuParts). Each draws
        // as if `r` were the screen, and takes its clicks where it is drawn.
        static const std::pair<const char*, unsigned> kMain[] = {
            {"main_backdrop", MMP_BACKDROP}, {"main_header", MMP_HEADER}, {"main_board", MMP_BOARD},
            {"main_items", MMP_ITEMS}, {"main_odstate_message", MMP_ODSTATE}, {"main_corner_icons", MMP_ICONS},
            {"main_tutorial", MMP_TUTORIAL}, {"main_version", MMP_VERSION}, {"main_load_error", MMP_LOAD_ERROR},
            {"main_update_badge", MMP_UPDATE}, {"main_feedback", MMP_FEEDBACK}};
        for (const auto& [name, part] : kMain)
            if (w == name) { drawMainMenuParts(r, part); return; }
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
    m_menuRt->draw();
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
        // Drawn as if `r` were the screen: the size for the call, the origin
        // by the matrix. Classic gives the whole window, which changes nothing.
        ScreenScope scope(this, r);
        const Vector2 oldOrigin = m_inputOrigin;
        m_inputOrigin = Vector2{oldOrigin.x + r.x, oldOrigin.y + r.y};   // hover tests inside the body
        rlPushMatrix();
        rlTranslatef(r.x, r.y, 0);
        (this->*fn)();
        rlPopMatrix();
        m_inputOrigin = oldOrigin;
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
