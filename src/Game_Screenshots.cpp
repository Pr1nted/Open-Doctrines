#include "Game.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GoodsMarket.h"
#include "menu/MenuRuntime.h"
#include "menu/MenuEditorState.h"
#include "Palette.h"
#include "net/Host.h"
#include "net/Lobby.h"
#include "TouchKeyboard.h"
#include <ctime>
#include "Game_Gdtl.h"
#include "GameInternals.h"
#include "Audio.h"
#include "MapEditor.h"
#include "mods/ModManager.h"

#include <algorithm>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// ─── Scripted screenshot tour ────────────────────────────
// `OpenDoctrines --screenshots <dir> [save.odsv]`
//
// Walks a fixed list of screens, waits for each to settle, and writes a PNG.
// Documentation images are the first thing to go stale in a project that keeps
// moving, and they go stale silently -- a screenshot does not fail to compile.
// The only fix that holds is being able to retake all of them with one command.
//
// HOW IT HOOKS IN
//
// One call at the bottom of Game::run(). The tour does not own a loop, does not
// draw, and does not know what any screen looks like: it sets the same state
// the menus set, lets the real frame happen, and captures the result. So a
// screen that changes is photographed as it now is, and a screen that is broken
// photographs as broken rather than as whatever the tour imagined.
//
// SETTLING
//
// Shots are taken several frames after the state is set, never on the same
// frame. Backgrounds scroll, panels animate open, and the map's border texture
// is built on first draw -- capturing immediately catches a screen mid-assembly.

namespace {

struct Shot {
    const char* name;      // file stem; the PNG is <dir>/<name>.png
    int settleFrames;      // frames to let it settle before capturing
    bool needsWorld;       // requires the save to have been loaded
};

// Order matters: everything before the first needsWorld shot is photographed
// while no world is loaded, which is also the cheapest time to photograph it.
const Shot SHOTS[] = {
    {"main-menu",     30, false},
    // The four outward links, photographed because they are the only route
    // from the game to anywhere else and a wrong one is invisible until a
    // player presses it.
    {"community",     30, false},
    // The achievement collection, with its "closest to unlocking" strip.
    {"achievements",  30, false},
    // The opening conversation, where it actually plays: on the menu,
    // with no world under it.
    {"menu-intro",   150, false},
    // The sign-off: on the menu, Pr1nted back on the link.
    {"outro",        340, false},
    // The sign-off reached the way it is reached in play: through
    // act=to_menu, which unloads the world under the open dialogue.
    {"outro-live",   340, false},
    // The language picker, over the menu it is opened from.
    {"language",      20, false},
    // ...and the same list where a player already in a game finds it.
    {"language-settings", 20, false},
    // Where a player switches the goods economy on: Experimental, as it ships.
    {"goods-settings", 20, false},
    // The menu in a language that is not English, which is the only way to see
    // whether the table, the atlas and the layout actually work together.
    {"menu-de",       20, false},
    {"menu-ja",       20, false},
    {"menu-uk",       20, false},
    {"menu-hi",       20, false},
    {"menu-ar",       20, false},
    {"menu-ko",       20, false},
    {"menu-bg",       20, false},
    {"menu-tr",       20, false},
    {"menu-ur",       20, false},
    {"language-uk",   20, false},
    {"mods",          20, false},
    {"multiplayer",   20, false},
    {"map-editor",    45, false},
    // ...and the editor with a real map open, on the Districts tools.
    {"editor-districts", 90, false},
    // The translation layer, in a build that has it with the option switched
    // on -- see the skip in tickScreenshotTour. Before the world shots because
    // they need no world, and loading one costs seconds.
    {"gdtl-info",        20, false},
    {"gdtl-warning",     20, false},
    {"gdtl-destination", 20, false},
    {"gdtl-result",      20, false},
    // The other half of the feature: the card that reads a map back IN,
    // which lives on the Custom tab and so is not in any shot above.
    {"gdtl-import",      20, false},

    // The tutorial world, to prove its own flags and ships load. It is a
    // different map from the tour's, so it is loaded on its own.
    {"tutorial-world", 60, false},
    {"world-map",     45, true},
    // The same map with Brighter Countries on (Settings -> Accessibility,
    // and part of High Contrast): side by side with the one above.
    {"world-map-bright", 45, true},
    // The globe, through the game's own UI rather than a preview harness: the
    // same renderer, the same overlay code, the same labels. The three unroll
    // shots hold the switch a quarter, half and three quarters of the way: the
    // tour draws as fast as it can, so a frame count is not a time.
    {"globe",         60, true},
    // Every overlay, on the sphere. These exist because the overlays are the
    // half of the globe nobody looks at while building it, and a stack that
    // composites correctly on a flat quad can still be wrong wrapped: ship
    // markers, resource icons and the population ramp all place themselves
    // through the projection seam rather than the map.
    {"globe-population", 60, true},
    {"globe-industry",   60, true},
    {"globe-navy",       60, true},
    {"globe-resources",  60, true},
    {"globe-close",      60, true},
    // Space, on the globe. The flat map flies to the selected province and sizes
    // the zoom to it; this asks for the same thing through the same call and
    // photographs where it lands.
    {"globe-zoomto",     70, true},
    // Straddling the antimeridian, where the map wraps and the composited patch
    // does not -- so it goes in as two pieces, and a seam here is the failure
    // that costs nothing to look for and is invisible everywhere else.
    {"globe-dateline",   60, true},
    // Looking straight down a pole -- the one view where an equirectangular
    // sheet is minified many times over and any filtering mistake shows as a
    // pinwheel. Nothing else in the tour points a camera here.
    {"globe-pole",       60, true},
    // Land at NIGHT, with countries on it: the only view that shows whether the
    // dark side is still a map you could govern from.
    {"globe-night",      60, true},
    {"globe-orders",     40, true},
    {"globe-orders-navy",40, true},
    {"globe-names",   60, true},
    {"globe-unroll-a",20, true},
    {"globe-unroll-b",20, true},
    {"globe-unroll-c",20, true},
    // The same map with the names written the way another language writes
    // them: the proof that a generated name is transliterated rather than left
    // in Latin among Cyrillic.
    {"world-map-uk",  45, true},
    // ── THE CLAIMS TABS, IN A LANGUAGE THAT DOES NOT FIT ──
    //
    // These sat on a fixed 140 px pitch and overlapped in every language whose
    // words are longer than English's, which is most of them. Nobody saw it
    // because the claims screen had no shot at all -- so it gets one, and it
    // gets one in Ukrainian, where the two long labels are what break it.
    {"claims-uk",     25, true},
    {"claims",        25, true},
    // The Districts tab: an inline map painted by district, the budget they
    // divide, and the shares. Photographed because it is a new screen and
    // because every layout fault this session was found in a screenshot.
    {"districts",     25, true},
    // The country profile, opened on the player's own country so the published
    // figures are togglable and the flag strip has something in it.
    {"country-profile", 25, true},
    // A FOREIGN country's profile, with mail on: the one that carries "Write
    // to them". The shot above is the player's own, where it must not appear.
    {"profile-mail",  25, true},
    {"world-map-ja",  45, true},
    {"province",      20, true},
    // The army view: the garrison list, whose stacks are sharing the ground,
    // and the buttons that act on them. It is the screen unit types are FOR,
    // and it was built without anybody being able to look at it -- so it is
    // photographed every time these are retaken.
    {"army",          20, true},
    // The recruit picker, which only appears once a country has researched a
    // formation -- so the shot grants them, because "invisible until you have
    // the tech" is exactly the thing that would otherwise never be photographed.
    {"army-kinds",    20, true},
    // The same province with MECHANISED selected. Two shots that differ only in
    // the picked kind are the proof that the manpower rule is live: the same
    // people raise a quarter as many of them, and cost more money doing it.
    {"army-mech",     20, true},
    // The army research tab, which is where the Formations branch lives. Its
    // first draft was drawn straight through the navy column; nothing but a
    // picture of it would have said so.
    {"research-army", 25, true},
    // The Orders option, which hangs off Process Turn -- lit, with something to
    // show -- on a desktop canvas and on a phone. Both, because the request was
    // for a control that works on a phone AND does not look odd on a computer,
    // and neither half of that can be checked by reasoning about it.
    {"orders-desktop", 30, true},
    {"orders-portrait", 30, true},
    // The between-turns phase itself: banner, the one button, and a map with
    // everybody's orders on it. A phase that waits for a person is a hang for
    // anything that does not have one, so the tour sets the state directly
    // rather than processing a turn to reach it.
    {"orders-phase",  30, true},
    {"orders-zoom",   20, true},
    {"policies",      20, true},
    // The same screen with industry in state hands. A separate shot because
    // what it has to show is a RAMP part-way up -- a row at 0% and a row at
    // 100% are the two states that photograph as if there were no ramp at all.
    {"state-industry", 20, true},
    {"economy",       20, true},
    {"economy-local", 20, true},
    {"research",      20, true},
    {"research-portrait", 20, true},
    // The comms window over the map. Photographed like everything else here:
    // by setting the state the F9 key sets and letting the real frame happen,
    // so a broken filter photographs as broken.
    {"comms",         40, true},
    // The link coming up and going down. Both are a fifth of a second, so the
    // settle counts ARE the shot: three frames in the tube is still opening,
    // and forty-one is after the static has peaked and the picture has begun
    // to fold back into the line it came out of.
    {"comms-arrive",   6, true},
    {"comms-leave",   41, true},
    {"tutorial",      110, true},
    // Further in, where the script hands over to a different speaker: the one
    // moment that proves the cast and the dropout between them.
    {"tutorial-swap", 135, true},
    {"tutorial-unknown", 110, true},
    // The intro script, for the markup: it is the only page that
    // carries an action, a strike and an accent run at once.
    {"intro-markup", 150, true},
    // The choice page, waiting for a pick.
    {"intro-choice", 260, true},
    // Two people on the link at once, which is what a conversation is.
    {"intro-two",    260, true},
    // The specialised topic menu, and the speaker plate.
    {"specifics",    260, true},
    // The diplomacy topic, mid-walkthrough.
    {"diplomacy",    260, true},
    // The relations panel on a foreign country: the act buttons at both
    // widths, and the "Cancel <act>" form that is the longest label they hold.
    {"diplo-acts",    60, true},
    {"diplo-pending", 60, true},
    // The ceasefire and trade table, opened on the same neighbour: two columns
    // of terms over an inline map, the densest panel the game draws.
    {"ceasefire",     60, true},
    // The population overlay on the player's most mixed province, a community
    // chosen; the Remembrance record over it; and a historical event popup.
    {"population",    60, true},
    {"remembrance",   60, true},
    {"history-popup", 60, true},
    // The country finder, with a query typed into it: the list, the highlight
    // and the country names in the player's own script.
    {"find-country",  60, true},
    // The main menu on a phone-shaped canvas.
    {"menu-portrait", 40, false},
    {"world-portrait", 60, true},
    // Every "I know the basics" topic, opened for real: the shot is the proof
    // that the script parses, the speaker resolves and the first page draws.
    {"topic-ships",    120, true},
    {"topic-research", 120, true},
    {"topic-economy",  120, true},
    {"topic-unrest",   120, true},
    // The way out of the tutorial, where somebody looking for one goes.
    {"tutorial-stop", 150, true},
    // The tutorial pointer: a ringed tab, and the input gate on.
    {"pointer-rect", 150, true},
    {"pointer-round", 150, true},
    // The same ring after the window has changed size, which is where
    // it used to drift away from what it points at.
    {"pointer-resized", 200, true},
    // A small target, and a deliberately wrong name.
    {"pointer-small", 150, true},
    {"pointer-miss",  150, true},
    // The lesson page that names four keybinds by lookup.
    {"tutorial-keys", 300, true},
    // A page held open by its `until`: the waiting mark, not the ▼.
    {"tutorial-waiting", 300, true},
    // The turn button before the lesson has introduced it.
    {"turn-locked",   200, true},
    // The report form, with a report half written in it and the diagnostics
    // box ticked -- the layout is all hand-computed, and the chip row wraps.
    {"feedback",      60, true},
    // The same form showing the diagnostics in full, which is the promise the
    // feature makes and the one thing worth checking by eye.
    {"feedback-diag", 60, true},
    // The rating prompt, in its corner.
    {"rating",        60, true},
    // The post: a correspondence with letters both ways, one still unsent.
    {"mail",          60, true},
    {"mail-list",     60, true},
    // The mail settings, and the dialog for reporting a letter.
    {"mail-settings", 60, true},
    // The setup screen as a player with NO module actually reaches it: through
    // Experimental > AI Correspondents, with nothing configured and no Mail
    // button anywhere on screen. This is the state the feature was unreachable
    // in, so it is the state worth photographing.
    {"llm-setup",    120, true},
    // The SIDEBAR with a model configured, which is where the Mail button has
    // to appear. It did not: availability was recomputed only when the "use a
    // language model" checkbox was toggled, so a player who pulled a model --
    // never touching that box again -- got no button at all.
    {"mail-button",   60, true},
    // THE SEQUENCE THAT BROKE IT: open the setup from the settings menu, close
    // it, then press Mail. The setup flag used to survive the Close and the
    // post opened on the runner installer.
    {"mail-after-setup", 60, true},
    // The picker with its filter, and the caret sitting where the text ends.
    {"mail-pick",     60, true},
    // A room with three countries in it, opened by its owner: the member strip
    // and the remove controls only they can see.
    {"mail-group",    60, true},
    {"mail-caret",    60, true},
    {"mail-report",   60, true},
    // The developer queue, with one report opened for a decision.
    {"dev-reports",   40, false},
    // The board's editing view: what is up, and writing the next one.
    {"admin-announce", 40, false},
    {"dev-lookup",    40, false},
    // LAST, because it sets a tax and a subsidy that would otherwise change
    // the income figures in every shot taken after it. One tax and one
    // subsidy, so the rows show what a rate does rather than dashes.
    {"economy-sectors", 20, true},
    // The goods economy's two screens: the Goods tab, and the factory button
    // on a province panel. The tour's world is a money world, so these LEND it
    // a goods economy for the player and give it back before the next shot --
    // see "goods" below. Leaves nothing behind, so placement does not matter.
    {"goods",         20, true},
    {"goods-factory", 20, true},
    // Economy > Market and > Factories, and the goods map view.
    {"goods-market",    20, true},
    {"goods-factories", 20, true},
    {"goods-map",       30, true},
    // The trade table in a goods world: stockpiles on both sides.
    {"goods-deal",      60, true},
    // The multiplayer lobby as a host sees it with players seated and a voice
    // link offered, and the country picker over it: search, list and the
    // host's own map. A NetHost that is never opened -- no socket, no account --
    // with members admitted by hand, so the shot needs nothing but a world.
    {"mp-lobby",      30, true},
    {"mp-picker",     30, true},
    // The keyboard the game draws for itself, which on Android is the only one
    // there is. Last two, because it is switched on for the shot and stays on.
    {"keyboard",      20, false},
    // ...and the one panel that has to share the screen with it: the country
    // finder, which on a phone is typed into and tapped, and which used to sit
    // half underneath the keyboard. The plain `find-country` shot above is the
    // desktop one; this is the same panel with the keyboard up. Needs a world.
    {"find-country-keyboard", 20, true},
    // Monuments: the screen that decides which are switched on, the province
    // tab that builds them, and the two the map draws -- flat, and standing up
    // on the globe. Four shots because they are four different pictures and a
    // layout test cannot see any of them.
    {"monuments-panel",   20, true},
    {"monuments-province", 20, true},
    {"monuments-map",     20, true},
    // 90, NOT 40. The flat-to-globe morph is 0.70s -- about 42 frames -- and
    // every map overlay is suppressed while it runs, because the projection is
    // ambiguous mid-morph. Settling 40 frames captured the globe two frames
    // before it became one: the shot came out with no monuments on it at all,
    // and looked exactly like a working globe with nothing built.
    {"monuments-globe",   90, true},
    // The Army panel: the military budget at the bill, and the same screen
    // with the army underpaid and the navy overpaid, so both halves of what a
    // slider does are on the page. Last, so they leave nothing open for others.
    // The air view first, because it is what builds the airfields and AA
    // sites the two Army panel shots after it then account for.
    {"air-view",          40, true},
    {"army-panel",        20, true},
    {"army-panel-funded", 20, true},
    {"air-designer",      20, true},
    {"air-production",    20, true},
    {"air-missions",      30, true},
    {"air-resolve",       30, true},
    // The Modern Day map's own starting air forces (tools/generate_air.py),
    // in a fresh world rather than the tour's save, which predates them.
    // Skipped under OD_NO_MAP_AIR, which loads none.
    {"air-world",         60, false},
    // The Menu style drawer, and the visual editor it opens
    // (Game_MenuDrawer.cpp, Game_MenuEditor.cpp). The editor shot makes a
    // theme in data/themes/ to edit, so run the tour on a scratch data dir.
    {"menu-drawer",       30, false},
    {"menu-no-sound",     30, false},
    {"menu-editor",       40, false},
    // The screens a theme draws since Phase 3 of the .odmenu plan, so a
    // theme's change to any of them can be seen (and Classic checked against
    // the drawing it replaced).
    {"singleplayer-menu", 30, false},
    {"campaigns-menu",    30, false},
    {"credits-menu",      30, false},
    {"pause-menu",        30, true},
    {"settings-menu",     30, false},
    {"settings-ingame",   30, true},
    {"settings-audio",    30, false},
    {"settings-keybinds", 30, false},
    {"settings-ar",       30, false},
    {"account-menu",      30, false},
    {"mp-join",           30, false},
    {"mp-host",           30, false},
    {"mp-board",          30, false},
    {"load-world",        30, false},
    // The loading screens, stopped part-way: opening a save, and a turn.
    {"loading",           10, false},
    {"turn-loading",      10, true},
    // The splash, stopped at four moments of its animation (the theme's).
    {"splash-1",           2, false},
    {"splash-2",           2, false},
    {"splash-3",           2, false},
    {"splash-4",           2, false},
    {"new-world",         30, false},
    // A player whose country has fallen and who leads its government in exile:
    // the popup that offers it, then the panel in both of the game's looks.
    // Last, because exile-classic leaves the Classic theme applied.
    // Breaking news (a template story, then one a model wrote), and the
    // Pledges & Information screen in both looks.
    {"news",              20, true},
    {"news-ai",           20, true},
    {"news-classic",      20, true},
    {"docs",              20, false},
    {"docs-classic",      20, false},
    // A campaign, from the save the tour was given (a campaign's save): its
    // objectives and meters over the player's country, framed on it, and --
    // with OD_SHOT_DIALOG=name -- one of the campaign's own conversations open.
    {"campaign-live",    240, true},
    {"exile-popup",       25, true},
    {"exile",             25, true},
    {"exile-classic",     25, true},
    // Classic's splash at three moments: P., opening, the whole credit.
    {"splash-classic-1",   2, false},
    {"splash-classic-2",   2, false},
    {"splash-classic-3",   2, false},
    // A campaign: objectives, meters and a faceless speaker asking a question
    // (OD/MapEngine/6), in both looks, and the end-of-campaign popup.
    {"campaign",         130, true},
    {"campaign-classic", 130, true},
    {"campaign-end",      20, true},
};
const int SHOT_COUNT = (int)(sizeof(SHOTS) / sizeof(SHOTS[0]));

// A shot that only exists when the feature does.
bool isGdtlShot(const char* name) {
    return std::string(name).rfind("gdtl-", 0) == 0;
}

}  // namespace

// ─── MEASURING, FOR tools/i18n_fit.py ─────────────────────────────────────
//
// Grouped by language and switched once per group: setLanguage rebuilds the
// glyph atlas, which is the expensive part, and doing it per line turned a
// two-second job into minutes.
bool Game::measureTextJobs(const std::string& inPath, const std::string& outPath) {
    std::ifstream in(inPath);
    if (!in) {
        fprintf(stderr, "[MEASURE] cannot read %s\n", inPath.c_str());
        return false;
    }
    struct Job { std::string lang; int size; std::string text; };
    std::vector<Job> jobs;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        const size_t a = line.find('\t');
        if (a == std::string::npos) continue;
        const size_t b = line.find('\t', a + 1);
        if (b == std::string::npos) continue;
        jobs.push_back({line.substr(0, a),
                        atoi(line.substr(a + 1, b - a - 1).c_str()),
                        line.substr(b + 1)});
    }
    std::stable_sort(jobs.begin(), jobs.end(),
                     [](const Job& x, const Job& y) { return x.lang < y.lang; });

    std::ofstream out(outPath);
    if (!out) {
        fprintf(stderr, "[MEASURE] cannot write %s\n", outPath.c_str());
        return false;
    }
    std::string current;
    for (const Job& j : jobs) {
        if (j.lang != current) {
            applyLanguageForShot(j.lang.c_str());
            current = j.lang;
        }
        // MeasureText is shadowed to odText::measureText, which is the same
        // call every widget makes -- so this is the width the button sees,
        // not a reconstruction of it.
        out << j.lang << '\t' << j.size << '\t'
            << MeasureText(j.text.c_str(), j.size) << '\t' << j.text << '\n';
    }
    printf("[MEASURE] %zu string(s) measured\n", jobs.size());
    return true;
}

void Game::beginScreenshotTour(const std::string& outDir, const std::string& savePath) {
    m_shotTour  = true;
    // THE LANGUAGE THE TOUR IS BEING RUN IN.
    //
    // The menu-<code> shots change it and used to leave it changed, so every
    // shot after the last of them was photographed in whatever language came
    // last in the array rather than in the configured one -- the whole
    // in-world half of the set, silently, including the pictures that ship.
    // It also made the OD_I18N_FIT sweep useless: five languages were asked
    // for and the same one answered.
    m_shotBaseLang = od::i18n::language();
    // Tells Config::save to refuse for the rest of this process. The tour
    // mutates the live config for each shot, and a save from anywhere would
    // make those permanent -- see the note in Config::save.
#if defined(_WIN32)
    _putenv_s("OD_SHOT_TOUR", "1");
#else
    setenv("OD_SHOT_TOUR", "1", 1);
#endif
    m_shotDir   = outDir;
    m_shotSave  = savePath;
    m_shotIndex = 0;
    m_shotFrame = 0;
    if (!m_shotDir.empty() && m_shotDir.back() == '/') m_shotDir.pop_back();
    // Same reason as the GIF export in Game_History.cpp: "mkdir -p" is a POSIX
    // command that cmd.exe does not have, and it spawns a shell to do what one
    // library call does on every platform.
    {
        std::error_code ec;
        std::filesystem::create_directories(m_shotDir, ec);
        if (ec)
            fprintf(stderr, "[SHOT] could not create %s: %s\n",
                    m_shotDir.c_str(), ec.message().c_str());
    }

    // The tour starts on the main menu, never on the splash: the splash is a
    // timed fade, so shooting it means racing it.
    m_currentScreen = SCREEN_MENU;
    m_inSettings = false;
    printf("[SHOT] %d screens -> %s\n", SHOT_COUNT, m_shotDir.c_str());
}

// Everything the world shots share: the save loaded, on the map, with a
// province worth looking at already selected. Run once, before the first of
// them, because loading a save costs seconds and the shots differ only in
// which panel is open over it.
//
// Returns false if the world could not be loaded, which fails the tour rather
// than quietly producing four pictures of an empty map.
static bool g_worldReady = false;

// setLanguage + the redraws applyLanguage does, WITHOUT saving the config: the
// tour must not leave the player in Japanese because it photographed a map.
void Game::applyLanguageForShot(const char* code) {
    od::i18n::setLanguage(code, m_dataDir);
    reloadFonts();
    if (m_renderer && !m_countryLabels.empty()) {
        computeCountryLabels();
        m_renderer->setCountryLabels(&m_countryLabels);
    }
}

bool Game::tickScreenshotTour() {
    if (m_shotIndex >= SHOT_COUNT) {
        printf("[SHOT] done\n");
        return false;
    }
    const Shot& shot = SHOTS[m_shotIndex];

    // OD_SHOT_ONLY=a,b photographs just those screens. A development aid for
    // working on one of them: the tour is eighty pictures and several minutes,
    // and most of that is loading the same save over and over. Shots that lean
    // on a world a previous shot loaded will not stand up on their own, so
    // this is for looking at one screen, not for producing the set.
    if (const char* only = std::getenv("OD_SHOT_ONLY")) {
        const std::string list = std::string(",") + only + ",";
        if (list.find(std::string(",") + shot.name + ",") == std::string::npos) {
            ++m_shotIndex;
            m_shotFrame = 0;
            return true;
        }
    }

    if (shot.name == std::string("air-world") && std::getenv("OD_NO_MAP_AIR")) {
        ++m_shotIndex;
        m_shotFrame = 0;
        return true;
    }

    // Skip whole screens the build does not have rather than photographing a
    // browser with no button on it.
    if (isGdtlShot(shot.name) && !(m_config.gdtl && Gdtl::available())) {
        ++m_shotIndex;
        m_shotFrame = 0;
        return true;
    }

    // ── frame 0: put the game on the screen this shot wants ──
    if (m_shotFrame == 0) {
        // Back to the tour's own language unless this shot is one of the ones
        // whose whole point is a different one. See m_shotBaseLang.
        m_shotLoading = false;
        const bool ownsLanguage = (shot.name == std::string("language-uk")) ||
                                  (shot.name == std::string("settings-ar")) ||
                                  (std::string(shot.name).rfind("menu-", 0) == 0 &&
                                   std::string(shot.name).size() == 7);
        if (!ownsLanguage && od::i18n::language() != m_shotBaseLang)
            applyLanguageForShot(m_shotBaseLang.c_str());
        // Likewise the map colours: only world-map-bright changes them.
        if (shot.name != std::string("world-map-bright") &&
            odTheme::g_brightCountries != m_config.brightCountries) {
            odTheme::setBrightCountries(m_config.brightCountries);
            generatePoliticalTexture();
        }
        // A world shot means the MAP is on screen, every time -- not merely
        // the first time one is asked for.
        //
        // SCREEN_PLAYING used to be set only inside the load below, so a shot
        // that changed the screen (the menu, the map editor, the tutorial
        // sign-off) left it changed and every world shot after it quietly
        // photographed whatever that was. pointer-small came back as a
        // picture of the map editor's front page.
        if (shot.needsWorld && g_worldReady) {
            m_currentScreen = SCREEN_PLAYING;
            m_paused = false;
            m_inSettings = false;
            // ...and NO COUNTRY PROFILE over it. The same fault as the screen
            // and the globe, in its third form: the profile shots set
            // m_profileCountryId and nothing put it back, so every world shot
            // after them photographed a profile page. `policies` has been a
            // picture of the United States' published figures rather than of
            // the doctrine screen, which is the shot the store page uses.
            // A shot that wants a profile sets it in its own branch below.
            m_profileCountryId = 0;
            // And the FLAT map, every time, unless this shot asked for the
            // globe. Exactly the fault described above, in its second form: the
            // globe shots left the view turned and every world shot after them
            // quietly photographed a sphere. orders-desktop came back as a
            // picture of the planet.
            if (m_renderer && std::string(shot.name).rfind("globe-", 0) != 0) {
                m_renderer->snapViewMode(MapRenderer::ViewMode::Flat);
                // ── AND THE CAMERA THE FLAT SHOTS EXPECT ──
                //
                // Leaving the globe carries its zoom back to the flat map, which
                // is right for a player -- you return to the scale you were
                // looking at -- and wrong for a fixture, because it means every
                // flat shot after a globe shot is framed by whatever the globe
                // shots did. world-map-uk quietly went from Europe filling the
                // frame to the whole world.
                //
                // So the first world shot's camera is remembered and handed back
                // to every later one. The globe shots set their own.
                static bool haveFlatCam = false;
                static float flatX = 0.0f, flatY = 0.0f, flatZoom = 1.0f;
                if (!haveFlatCam) {
                    flatX = m_renderer->getCameraTarget().x;
                    flatY = m_renderer->getCameraTarget().y;
                    flatZoom = m_renderer->getZoom();
                    haveFlatCam = true;
                } else {
                    m_renderer->snapTo(flatX, flatY, flatZoom);
                }
            }
        }
        if (shot.needsWorld && !g_worldReady) {
            if (m_shotSave.empty()) {
                fprintf(stderr, "[SHOT] %s needs a save and none was given\n", shot.name);
                return false;
            }
            printf("[SHOT] loading %s\n", m_shotSave.c_str());
            startLoadedGame(m_shotSave);
            // Same hand-cranking as the simulation: the loader normally runs a
            // step per frame from run(), and we are inside that frame already.
            while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE) {
                if (WindowShouldClose()) return false;
                updateLoading();
            }
            if (m_loadingFailed) {
                fprintf(stderr, "[SHOT] could not load %s\n", m_shotSave.c_str());
                return false;
            }
            hideLoadingScreen();
            m_currentScreen = SCREEN_PLAYING;
            // The reset above runs only once a world is READY, so the shot that
            // loads one skipped it: world-map, first after tutorial-world,
            // photographed the pause menu the tutorial shot had left open.
            m_paused = false;
            m_inSettings = false;

            // Play as the country holding the most ground, so the panels have
            // real numbers in them. A spectator (country 0) renders the same
            // map with every player-facing panel empty, which is a picture of
            // the UI not working.
            {
                std::vector<int> byCountry;
                for (int owner : m_provinceCountryLookup) {
                    if (owner <= 0 || owner >= REBEL_CID_MIN) continue;
                    if ((int)byCountry.size() <= owner) byCountry.resize(owner + 1, 0);
                    byCountry[owner]++;
                }
                int best = 0, bestN = 0;
                for (int cid = 1; cid < (int)byCountry.size(); ++cid)
                    if (byCountry[cid] > bestN) { bestN = byCountry[cid]; best = cid; }
                // A campaign is played as one country, and its HUD is that
                // country's: photograph it as the campaign is played.
                // OD_SHOT_ISO names it where the save does not (a save's
                // own metadata does not carry the campaign's player).
                std::string camp = m_mapPlayerIso;
                if (const char* iso = std::getenv("OD_SHOT_ISO")) camp = iso;
                if (!camp.empty()) {
                    const int c = cidForIso(camp);
                    if (c > 0) { best = c; bestN = c < (int)byCountry.size() ? byCountry[c] : 0; }
                }
                m_playerCountryId = best;
                fogPlayerChanged();
                printf("[SHOT] playing as country %d (%d provinces)\n", best, bestN);

                // The most populous province we own: the province panel is
                // mostly numbers, and an empty tundra tile shows none of them.
                int pick = 0;
                long bestPop = -1;
                for (auto& [pid, pop] : m_provincePopulations) {
                    if (pid <= 0 || (size_t)pid >= m_provinceCountryLookup.size()) continue;
                    if (m_provinceCountryLookup[pid] != best) continue;
                    if ((long)pop > bestPop) { bestPop = (long)pop; pick = pid; }
                }
                m_shotProvince = pick;

                // A province somebody ELSE owns, for the diplomacy shots.
                //
                // The act buttons only exist for a country that is not yours,
                // and they lay out two to a row -- so a target offering one
                // action photographs a full-width button and a target offering
                // five photographs the HALF-width one, which is the narrow box
                // the long labels actually overflow. The tour had only ever
                // seen the wide one, which is why sweeping five languages for
                // overflow found nothing: the tight geometry was never drawn.
                int fpick = 0; long fbestPop = -1;
                for (auto& [pid, pop] : m_provincePopulations) {
                    if (pid <= 0 || (size_t)pid >= m_provinceCountryLookup.size()) continue;
                    const int owner = m_provinceCountryLookup[pid];
                    if (owner <= 0 || owner == best || owner >= REBEL_CID_MIN) continue;
                    if ((long)pop > fbestPop) { fbestPop = (long)pop; fpick = pid; }
                }
                m_shotForeignProvince = fpick;
            }
            g_worldReady = true;
        }

        // Every shot starts from a clean slate, so an overlay left open by the
        // previous one cannot end up in this one's picture.
        m_inResearch = m_inEconomy = m_inPolitics = m_inClaims = false;
        // Both finder shots keep it open; everything else starts closed.
        if (std::string(shot.name).rfind("find-country", 0) != 0) m_findOpen = false;
        if (std::string(shot.name) != "ceasefire") m_inCeasefireScreen = false;
        m_popActionsPid = 0;
        m_showRemembrance = false;
        m_activeSidebarTab = 0;
        m_inSettings = false;

        // THE GOODS SHOTS BORROW A GOODS ECONOMY AND GIVE IT BACK. Switching it
        // on and running production passes writes four things -- factory
        // outputs, stockpiles, production, and the treasury (auto-sale, the raw
        // market) -- so all four are kept and restored by the first shot that
        // is not a goods one. Otherwise every later shot would be of a
        // different world, with a different balance in its corner.
        static bool goodsLent = false;
        static bool savedGoods = false;
        static int savedResIdx = 0;
        static std::unordered_map<int, double> savedTreasuries;
        static std::decay_t<decltype(m_provinceIndustry)> savedIndustry;
        static std::decay_t<decltype(m_countryStockpiles)> savedStockpiles;
        static std::decay_t<decltype(m_countryProduction)> savedProduction;
        static std::decay_t<decltype(m_goodsPriority)> savedPriority;
        static std::decay_t<decltype(m_marketAutoFill)> savedAutoFill;
        const bool goodsShot = std::string(shot.name).rfind("goods", 0) == 0 && shot.needsWorld;
        if (goodsShot && !goodsLent && m_countries.getCountry(m_playerCountryId)) {
            savedGoods = m_goodsEconomy;
            savedResIdx = m_activeResourceIdx;
            savedTreasuries.clear();
            for (const auto& [cid, c] : m_countries.getAll()) savedTreasuries[cid] = c.treasury;
            savedIndustry = m_provinceIndustry;
            savedStockpiles = m_countryStockpiles;
            savedProduction = m_countryProduction;
            savedPriority = m_goodsPriority;
            savedAutoFill = m_marketAutoFill;
            m_goodsEconomy = true;
            // Three passes for every country, so the piles hold something,
            // Cover reads as a number, and the market has a world to price
            // and a trend to draw.
            for (int i = 0; i < 3; ++i) {
                for (const auto& [cid, c] : m_countries.getAll())
                    if (cid != UNC_CID && cid != BLC_CID && cid != SPC_CID) processProduction(cid);
                updateGoodsMarket();
            }
            goodsLent = true;
        } else if (!goodsShot && goodsLent) {
            m_goodsEconomy = savedGoods;
            m_activeResourceIdx = savedResIdx;
            for (const auto& [cid, t] : savedTreasuries)
                if (Country* c = m_countries.getCountry(cid)) c->treasury = t;
            m_provinceIndustry = std::move(savedIndustry);
            m_countryStockpiles = std::move(savedStockpiles);
            m_countryProduction = std::move(savedProduction);
            m_goodsPriority = std::move(savedPriority);
            m_marketAutoFill = std::move(savedAutoFill);
            m_marketOrders.clear();
            m_goodsPriceSet = false;
            m_goodsPriceHist.clear();
            m_goodsStockHist.clear();
            m_resourceTableIdx = -1;
            goodsLent = false;
        }

        // Which province the panels talk about. Cleared for the map shot,
        // because that one is meant to show the map and nothing over it.
        //
        // The selection lives on the RENDERER: update() copies it into
        // m_lastSelectedProvince every frame, so setting the Game-side field
        // alone is undone before anything is drawn.
        if (shot.needsWorld) {
            const std::string sn = shot.name;
            const int pid = (sn == "world-map" || sn == "world-map-bright") ? 0
                          : (sn.rfind("diplo-", 0) == 0) ? m_shotForeignProvince
                          : m_shotProvince;
            if (m_renderer) m_renderer->setSelectedProvince(pid);
            m_lastSelectedProvince = pid;
            if (pid > 0) buildCountryProvinceList(pid);
        }

        const std::string name = shot.name;
        // OD_SHOT_SIZE=1280x720 takes the whole tour in another window.
        int shotW = 1600, shotH = 900;
        if (const char* sz = std::getenv("OD_SHOT_SIZE"))
            if (std::sscanf(sz, "%dx%d", &shotW, &shotH) != 2) { shotW = 1600; shotH = 900; }
        if (name != "pointer-resized" && name != "menu-portrait" &&
            name != "world-portrait" && name != "orders-portrait" &&
            (GetScreenWidth() != shotW || GetScreenHeight() != shotH))
            SetWindowSize(shotW, shotH);   // undo the resize shot, for everyone after it
        // The no-sound panel never opens by itself on the tour (CI has no sound
        // either, and it would cover every menu shot); this one shot forces it.
        m_noSoundPanel = false;
        m_noSoundAsked = true;
        if (name == "menu-no-sound") {
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            m_menuDrawerOpen = false;
            m_menuEditorOpen = false;
            m_noSoundPanel = true;
        } else if (name == "tutorial-world") {
            // The tour photographs one save; this shot needs a different map
            // entirely, so it loads it the way the menu button does and then
            // hand-cranks the loader, exactly as the world shots do.
            m_tutorialMode = true;
            startNewGameWithName(m_dataDir + "STDmaps/tutorial.odmap", "TutorialShot");
            m_loadingShouldCreateSave = false;
            m_quickStartPending = true;
            m_forcedStartIso = "ASH";    // exactly as startTutorialWorld does
            while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE) {
                if (WindowShouldClose()) return false;
                updateLoading();
            }
            hideLoadingScreen();
            m_currentScreen = SCREEN_PLAYING;
            m_activeViewTab = 0;
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            if (m_dialogOpen) endDialogue();
            // The same framing the lesson opens on.
            m_tutorialPending = true;
            updateDialogue(0.016f);
            if (m_dialogOpen) endDialogue();
        } else if (name == "air-world") {
            // Loaded like tutorial-world: a new game, hand-cranked, as France,
            // which has several airfields close enough to share one frame.
            startNewGameWithName(m_dataDir + "STDmaps/map.odmap", "AirShot");
            m_loadingShouldCreateSave = false;
            m_quickStartPending = true;
            // OD_SHOT_ISO=<ISO> plays somebody else (UKR shows all three AA
            // colours: its own, its allies', and Russia's, which it is at war
            // with). OD_SHOT_PALETTE=<0-3> forces a colourblind palette for
            // this shot without touching the config.
            m_forcedStartIso = std::getenv("OD_SHOT_ISO") ? std::getenv("OD_SHOT_ISO") : "FRA";
            if (const char* pal = std::getenv("OD_SHOT_PALETTE")) odPalette::setMode(std::atoi(pal));
            while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE) {
                if (WindowShouldClose()) return false;
                updateLoading();
            }
            hideLoadingScreen();
            m_currentScreen = SCREEN_PLAYING;
            m_paused = false;
            m_inSettings = false;
            m_inArmyPanel = m_inResearch = m_inEconomy = m_inPolitics = m_inClaims = false;
            if (m_dialogOpen) endDialogue();
            m_activeSidebarTab = 0;
            m_activeViewTab = 10;
            // The player's fullest airfield, selected, so the panel lists what
            // is parked on it.
            int pid = 0, best = -1;
            for (const auto& [p, st] : m_provinceAir) {
                const Province* pr = m_provinces.getProvinceById(p);
                if (!pr || pr->countryId != m_playerCountryId || st.kind != odair::AIRFIELD) continue;
                const int n = aircraftBasedAt(p);
                if (n > best || (n == best && p < pid)) { best = n; pid = p; }
            }
            printf("[SHOT] air-world: %zu structures, player %d, airfield %d (%d aircraft)\n",
                   m_provinceAir.size(), m_playerCountryId, pid, best);
            if (pid > 0 && m_renderer) {
                m_renderer->setSelectedProvince(pid);
                m_lastSelectedProvince = pid;
                buildCountryProvinceList(pid);
                auto cit = m_provinceCenters.find(pid);
                if (cit != m_provinceCenters.end()) {
                    m_renderer->setViewMode(MapRenderer::ViewMode::Flat);
                    m_renderer->flyTo(cit->second.x, cit->second.y,
                                      m_renderer->getMinZoom() * 3.0f, 1000.0f);
                }
            }
        } else if (name == "singleplayer-menu") {
            m_currentScreen = SCREEN_SINGLEPLAYER;
            m_inSettings = false;
            m_menuIndex = 0;
        } else if (name == "campaigns-menu") {
            m_currentScreen = SCREEN_CAMPAIGNS;
            m_inSettings = false;
        } else if (name == "credits-menu") {
            if (!m_creditsLoaded) loadCredits();
            m_creditsScroll = 0.0f;
            m_currentScreen = SCREEN_CREDITS;
            m_inSettings = false;
        } else if (name == "pause-menu") {
            m_currentScreen = SCREEN_PLAYING;
            m_paused = true;
            m_inSettings = false;
            m_menuIndex = 0;
        } else if (name.rfind("settings-", 0) == 0) {
            // Settings from the menu (Display, Audio, Keybinds, and Display in
            // Arabic, which mirrors) and from a game.
            if (name == "settings-ar") applyLanguageForShot("ar");
            m_currentScreen = name == "settings-ingame" ? SCREEN_PLAYING : SCREEN_MENU;
            m_paused = name == "settings-ingame";
            m_inSettings = true;
            m_settingsTab = name == "settings-audio" ? 2 : name == "settings-keybinds" ? 3 : 0;
            m_settingsIndex = 0;
            m_settingsScroll = 0;
        } else if (name == "menu-drawer") {
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            m_menuEditorOpen = false;
            openMenuDrawer();
            m_menuDrawerT = 1.0f;
        } else if (name == "menu-editor") {
            m_currentScreen = SCREEN_MENU;
            m_menuDrawerOpen = false;
            m_menuDrawerT = 0.0f;
            if (m_menuThemes) {
                std::string err;
                if (!m_menuThemes->find("Tour Theme")) m_menuThemes->create("Tour Theme", "Classic", err);
                applyMenuTheme("Tour Theme");
                openMenuEditor();
                if (m_menuEd && m_menuRt) {
                    odmenu::Screen& sc = m_menuRt->themeMut().screens["main"];
                    sc.id = "main";
                    if (!odmenu::findElement(sc, "main.tour")) {
                        odmenu::Element e;
                        e.id = "main.tour"; e.tmpl = odmenu::Template::Button;
                        e.text = "{account.nickname}"; e.action = "open:account";
                        e.style = "primary"; e.anchor = odmenu::Anchor::Center;
                        e.w = odmenu::Len::pt(320); e.h = odmenu::Len::pt(50);
                        sc.elements.push_back(e);
                        odmenu::Element t;
                        t.id = "main.tour.title"; t.tmpl = odmenu::Template::Label;
                        t.text = "My menu"; t.style = "title"; t.anchor = odmenu::Anchor::Top; t.y = odmenu::Len::pt(90);
                        sc.elements.push_back(t);
                    }
                    m_menuEd->sel = "main.tour";
                    m_menuRt->relayout();
                }
            }
        } else if (name == "main-menu") {
            m_currentScreen = SCREEN_MENU;
        } else if (name == "community") {
            m_currentScreen = SCREEN_COMMUNITY;
        } else if (name == "achievements") {
            m_achBack = SCREEN_MENU;
            m_achScroll = 0;
            m_currentScreen = SCREEN_ACHIEVEMENTS;
        } else if (name == "menu-intro") {
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            // beginDialogue, not startTutorial: the tour must not go on to
            // load the tutorial world when the script ends.
            // Page 0 deliberately: the first face on the link must be
            // Pr1nted's, and that is the thing worth photographing.
            beginDialogue("intro");
        } else if (name == "language") {
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            m_languageOpen = true;
        } else if (name == "language-settings") {
            m_currentScreen = SCREEN_MENU;
            m_inSettings = true;
            m_settingsTab = LANGUAGE_TAB;
            m_settingsIndex = 0;
            m_settingsScroll = 0;
        } else if (name == "goods-settings") {
            // The row a player is sent to, as they find it: the tour's config
            // leaves the goods economy off, which is how it ships.
            m_currentScreen = SCREEN_MENU;
            m_inSettings = true;
            m_settingsTab = 5;      // Experimental
            m_settingsIndex = 4;    // Goods Economy -- see EXPERIMENTAL_ITEMS
            m_settingsScroll = 0;
        } else if (name == "world-map-uk" || name == "world-map-ja") {
            applyLanguageForShot(name == "world-map-uk" ? "uk" : "ja");
            m_activeViewTab = 8;   // Country Names: the view these labels are for
            if (m_renderer) m_renderer->setSelectedProvince(0);
        } else if (name == "profile-mail") {
            m_config.llmEnabled  = true;
            m_config.llmEndpoint = "http://127.0.0.1:11434/v1";
            m_config.llmModel    = "llama3.1:8b";
            m_config.mailPolicy  = (int)mail::Policy::Everyone;
            m_llmAvailable = true;
            m_mailOpen = false;
            m_inCountryProfile = true;
            m_profileScroll = 0;
            m_profileCountryId = 0;
            for (const auto& [cid2, c2] : m_countries.getAll()) {
                (void)c2;
                if (cid2 > 0 && cid2 != m_playerCountryId && cid2 < REBEL_CID_MIN) {
                    m_profileCountryId = cid2; break;
                }
            }
        } else if (name == "country-profile") {
            m_inCountryProfile = true;
            m_profileCountryId = m_playerCountryId;
            m_profileScroll = 0;
            // OD_SHOT_PROFILE=<ISO> photographs somebody else's profile: under
            // fog, what the player is allowed to know about a stranger.
            if (const char* iso = std::getenv("OD_SHOT_PROFILE"))
                for (const auto& [ocid, oc] : m_countries.getAll())
                    if (oc.isoA3 == iso) { m_profileCountryId = ocid; break; }
            // A history to show: two eras, so the strip is not a single flag.
            if (Country* pc2 = m_countries.getCountry(m_playerCountryId)) {
                if (pc2->flagHistory.empty()) {
                    pc2->flagHistory.push_back({0, pc2->flagActual, pc2->flagCensored});
                    pc2->flagHistory.push_back({14, pc2->flagActual, pc2->flagCensored});
                }
                pc2->foundedTurn = std::max(0, m_turnNumber - 38);
            }
            m_countryDisclosure[m_playerCountryId] =
                DISCLOSE_EXPENSES | DISCLOSE_TREASURY | DISCLOSE_DISTRICT_LAWS |
                DISCLOSE_DOCTRINES;
            m_treasuryLastTurn[m_playerCountryId] = 4210.0;
            // Divided, and governing the halves differently -- the profile
            // shows the division to anybody, and the LAW only because this
            // country publishes it. A shot of one undivided district with no
            // law would prove neither.
            {
                ensureDefaultDistrict(m_playerCountryId);
                auto& ds2 = m_districts[m_playerCountryId];
                if (ds2.size() == 1 && ds2[0].provinces.size() >= 4) {
                    auto all = ds2[0].provinces;
                    const size_t half = all.size() / 2;
                    ds2[0].provinces.assign(all.begin(), all.begin() + half);
                    ds2[0].sharePct = 65;
                    District d2;
                    d2.id = 2;
                    // Through uniqueDistrictName, like the real one: the two
                    // halves of one country often suggest the same name, and
                    // the first shot of this had two districts both called
                    // "Central Prefecture".
                    // GROUND FIRST. Both the suggested name and the fallback
                    // that picks a direction instead of a numeral are computed
                    // FROM the provinces, so naming a district before giving it
                    // any produced "British Empire II" where the real path
                    // produces "Eastern British Empire".
                    d2.provinces.assign(all.begin() + half, all.end());
                    d2.name = uniqueDistrictName(
                        m_playerCountryId,
                        suggestDistrictName(m_playerCountryId, d2.provinces),
                        -1, d2.provinces);
                    d2.sharePct = 35;
                    d2.r = 120; d2.g = 180; d2.b = 140;
                    ds2.push_back(std::move(d2));
                }
                if (!m_districtLaws.empty() && ds2.size() >= 2) {
                    ds2[0].policies.push_back(m_districtLaws.front().id);
                    if (m_districtLaws.size() > 2)
                        ds2[1].policies.push_back(m_districtLaws[2].id);
                }
            }
            // Twelve turns of history, or every graph on the screen says "not
            // enough turns yet" and the shot proves only that the boxes exist.
            {
                auto& h = m_incomeHistory[m_playerCountryId];
                if (h.size() < 8) {
                    auto base = computeCountryIncome(m_playerCountryId);
                    base.population = countryPopulation(m_playerCountryId);
                    h.clear();
                    for (int k = 0; k < 12; ++k) {
                        auto v = base;
                        const float t = 0.72f + 0.03f * k;
                        v.total      *= t;
                        v.expenses   *= 0.85f + 0.02f * k;
                        v.net         = v.total - v.expenses;
                        v.population  = (long long)(base.population * (0.90 + 0.01 * k));
                        h.push_back(v);
                    }
                }
            }
        } else if (name == "districts") {
            m_activeSidebarTab = 1;
            m_inPolitics = true;
            m_policyTab = 5;
            // Three districts, so the shares, the colours and the map all have
            // something to show. Carved off the front of what the country owns.
            ensureDefaultDistrict(m_playerCountryId);
            auto& ds = m_districts[m_playerCountryId];
            if (ds.size() == 1 && ds[0].provinces.size() >= 9) {
                auto all = ds[0].provinces;
                ds[0].provinces.assign(all.begin(), all.begin() + all.size() / 3);
                for (int k = 1; k <= 2; ++k) {
                    District d;
                    d.id = k + 1;
                    const Color c = ColorFromHSV((float)((d.id * 67) % 360), 0.55f, 0.85f);
                    d.r = c.r; d.g = c.g; d.b = c.b;
                    const size_t a = all.size() * k / 3, b = all.size() * (k + 1) / 3;
                    d.provinces.assign(all.begin() + a, all.begin() + b);
                    // Named the way the paint handler names one: after the
                    // ground, once it has some. Hard-coding "District 2" here
                    // photographed a state the game never produces.
                    d.name = uniqueDistrictName(
                        m_playerCountryId,
                        suggestDistrictName(m_playerCountryId, d.provinces), -1, d.provinces);
                    ds.push_back(std::move(d));
                }
                splitDistrictSharesEqually(m_playerCountryId);
                m_districtOverlayDirty = true;
            }
        } else if (name == "claims-uk" || name == "claims") {
            applyLanguageForShot(name == "claims" ? "en" : "uk");
            openClaims();
            // OD_SHOT_CLAIMS_TAB=<0-2>: mine, on me, disputed.
            m_claimsTab = std::getenv("OD_SHOT_CLAIMS_TAB") ? std::atoi(std::getenv("OD_SHOT_CLAIMS_TAB")) : 0;
            // One claim being staked and one being dropped, which is the page.
            m_claimsPendingAdd.clear();
            m_claimsPendingDrop.clear();
            if (const Country* me = m_countries.getCountry(m_playerCountryId); me && m_claims.count(me->isoA3)) {
                const auto& held = m_claims[me->isoA3];
                m_claimsPendingDrop.push_back(held.front());
                const Province* f = m_provinces.getProvinceById(held.front());
                if (f) for (int pid : provincesOf(f->countryId))
                    if (std::find(held.begin(), held.end(), pid) == held.end()) { m_claimsPendingAdd.push_back(pid); break; }
            }
        } else if (name == "language-uk") {
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            applyLanguageForShot("uk");
            m_languageOpen = true;
        } else if (name.rfind("menu-", 0) == 0 && name.size() == 7) {
            // menu-<code>: the main menu in one language. Every script the game
            // can draw has a shot here, because the scripts that need shaping
            // fail SILENTLY -- Devanagari without a shaper draws the halant as
            // a visible mark, which looks like a font choice rather than a bug
            // unless somebody who reads it looks, or unless there is a picture.
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            m_languageOpen = false;
            // setLanguage + reloadFonts rather than applyLanguage: the tour
            // must not write the player's config on its way past.
            applyLanguageForShot(name.substr(5).c_str());
        } else if (name == "mods") {
            m_modIndex = m_modScroll = 0;
            m_modAdvancedFor = m_modDeleteFor = m_modAiWarnFor = -1;
            ModManager::get().rescan();
            m_currentScreen = SCREEN_MODS;
            // OD_SHOT_MOD_PERMS=<row> photographs the permissions popup over the
            // list instead of the list alone.
            //
            // A development aid with a specific job: that panel's size is
            // derived from how many capabilities the build has (see PermLayout),
            // so every release that adds one changes its shape -- and the way it
            // breaks is a toggle that is drawn under the Close button, which
            // reads perfectly well in a screenshot of the list and cannot be
            // clicked. This is how you look at it without a human at the
            // keyboard.
            if (const char* mp = std::getenv("OD_SHOT_MOD_PERMS")) {
                const int row = std::atoi(mp);
                if (row >= 0 && row < (int)ModManager::get().mods().size())
                    m_modAdvancedFor = row;
            }
        } else if (name == "multiplayer") {
            openMultiplayerMenu();
        } else if (name.rfind("splash-classic-", 0) == 0) {
            static const float kAt[] = {0.3f, 0.95f, 2.0f};
            applyMenuTheme(std::string(odmenu::kClassic));
            m_popupQueue.clear();
            m_currentScreen = SCREEN_SPLASH;
            m_splashTimer = kAt[std::clamp(name.back() - '1', 0, 2)];
        } else if (name.rfind("splash-", 0) == 0) {
            static const float kAt[] = {0.55f, 1.45f, 2.35f, 3.1f};
            m_currentScreen = SCREEN_SPLASH;
            m_splashTimer = kAt[std::clamp(name.back() - '1', 0, 3)];
        } else if (name == "loading" || name == "turn-loading") {
            // Drawn over the frame by endFrame (m_shotLoading): the real one
            // is on screen only while the game is busy.
            m_shotLoading = true;
            m_currentScreen = name == "loading" ? SCREEN_MENU : SCREEN_PLAYING;
            m_loadingProgress = name == "loading" ? 0.45f : 0.62f;
            m_loadingStatus = T(name == "loading" ? "Loading provinces and countries..." : "Processing turn...");
            m_loadingSavePath = name == "loading" ? m_currentSavePath : std::string();
            if (name == "loading" && m_loadingSavePath.empty()) m_loadingOdmPath = m_dataDir + "STDmaps/1939.odmap";
        } else if (name == "load-world") {
            m_currentScreen = SCREEN_MENU;
            openLoadWorld();
        } else if (name == "new-world") {
            loadMapEntries();
            m_mapTabIndex = 0;
            m_mapIndex = 0;
            m_mapScroll = 0;
            m_currentScreen = SCREEN_MAP_SELECT;
        } else if (name == "account-menu") {
            openAccountMenu();
        } else if (name == "mp-join" || name == "mp-host" || name == "mp-board") {
            openMultiplayerMenu();
            m_mpPage = name == "mp-join" ? MpPage::Join : name == "mp-host" ? MpPage::HostSetup : MpPage::Board;
        } else if (name == "map-editor") {
            if (!m_mapEditor) {
                // Loads synchronously on this thread, exactly as the menu does.
                Audio::BlockingCall quiet;
                m_mapEditor = new MapEditor();
                m_mapEditor->init(m_screenW, m_screenH, m_dataDir);
            }
            m_currentScreen = SCREEN_MAP_EDITOR;
        } else if (name == "editor-districts") {
            if (!m_mapEditor) {
                Audio::BlockingCall quiet;
                m_mapEditor = new MapEditor();
                m_mapEditor->init(m_screenW, m_screenH, m_dataDir);
            }
            {
                Audio::BlockingCall quiet;
                // 1914 rather than the modern map: fewer, larger countries, so
                // the two districts are legible at the tour's zoom.
                if (const char* bench = std::getenv("OD_EDITOR_BENCH"))
                    m_mapEditor->runBench(*bench ? std::string(bench) : m_dataDir + "STDmaps/map.odmap");
                if (!m_mapEditor->shotSeedDistricts(m_dataDir + "STDmaps/1914.odmap"))
                    printf("  (editor-districts: map would not load, shot skipped)\n");
                else if (std::getenv("OD_EDITOR_PROVINCE_SHOT"))
                    m_mapEditor->shotProvincePanel();
            }
            m_currentScreen = SCREEN_MAP_EDITOR;
        } else if (name == "gdtl-info") {
            // The map browser, with the info panel open on the first world --
            // which is where the Translate button lives.
            loadMapEntries();
            m_mapTabIndex = 0;
            m_currentScreen = SCREEN_MAP_SELECT;
            m_gdtlStage = GdtlStage::None;
            m_showMapInfoPopup = true;
            m_mapInfoIndex = 0;
        } else if (name == "gdtl-warning") {
            m_showMapInfoPopup = false;
            m_mapInfoIndex = -1;
            m_gdtlMapIndex = 0;
            m_gdtlStage = GdtlStage::Warning;
        } else if (name == "gdtl-destination") {
            m_gdtlStage = GdtlStage::Destination;
        } else if (name == "gdtl-import") {
            // The custom worlds tab, where the import card is the last entry.
            loadMapEntries();
            m_gdtlStage = GdtlStage::None;
            m_showMapInfoPopup = false;
            m_mapInfoIndex = -1;
            m_mapTabIndex = 1;
            // The card is the last entry, so on a machine with custom maps
            // already in it the tab opens above the thing being photographed.
            // The draw clamps this to the real maximum, so asking for far more
            // scroll than exists is how you say "the bottom" from here.
            m_mapScroll = 9999;
            m_currentScreen = SCREEN_MAP_SELECT;
        } else if (name == "gdtl-result") {
            // Not a mock-up: this runs the conversion the button runs, through
            // the same method, and photographs whatever it actually reported.
            const std::string out = m_shotDir + "/gdtl-translated-map";
            std::filesystem::remove_all(out);
            gdtlTranslateTo(out);
            printf("[SHOT] gdtl: ok=%d notes=%zu %s\n", (int)m_gdtlOk, m_gdtlNotes.size(),
                   m_gdtlMessage.c_str());
        } else if (name == "research-army") {
            m_activeSidebarTab = 4;
            m_inResearch = true;
            m_researchTab = 2;              // Army; see catKeys[] in Game_Research.cpp
            // OD_SHOT_RESEARCH_TAB=<n> photographs another tree (8 = intelligence, 7 = air;
            // fog worlds only).
            if (const char* rt = std::getenv("OD_SHOT_RESEARCH_TAB")) m_researchTab = std::atoi(rt);
            m_researchZoom = 0.75f;
            m_researchCamX = 0; m_researchCamY = 40;
        } else if (name == "army-kinds" || name == "army-mech") {
            m_activeViewTab = 5;
            // Grant the three formation technologies to the player so the
            // picker has something to offer.
            //
            // m_countryResearched, NOT Country::research -- there are two
            // stores and hasResearched() reads the first. Granting the second
            // photographed a panel with no picker on it, which is the shot
            // doing its job: an invisible feature and a broken one look
            // identical from the outside.
            for (const char* id : {"militia_levy", "assault_doctrine", "mechanisation"})
                m_countryResearched[m_playerCountryId].insert(id);
            int best = -1; long long bestPop = -1;
            for (const auto& [pid, pop] : m_provincePopulations) {
                const Province* p = m_provinces.getProvinceById(pid);
                if (!p || p->countryId != m_playerCountryId) continue;
                if (pop > bestPop) { bestPop = pop; best = pid; }
            }
            if (best > 0 && m_renderer) m_renderer->setSelectedProvince(best);
            m_recruitType = (name == "army-mech") ? TROOP_MECHANISED : TROOP_LINE;
        } else if (name == "orders-desktop" || name == "orders-portrait" ||
                   name == "orders-phase" || name.rfind("globe-orders", 0) == 0 ||
                   name == "globe-close" || name == "globe-dateline" ||
                   name == "globe-night" || name == "globe-zoomto" ||
                   name == "globe-pole") {
            // The strip is greyed until a turn has resolved, and a loaded save
            // has no order log (it is per-turn display state, not saved). So
            // put a plausible turn in it: the option lit, the overlay drawn,
            // and the arrows over real provinces.
            m_activeSidebarTab = 0;
            m_activeViewTab = 5;
            m_turnOrderLog.clear();
            m_turnOrderLogTurn = m_turnNumber;
            {
                // ── ORDERS BETWEEN PROVINCES THAT TOUCH ──
                //
                // This used to pair mine[k] with mine[k+1] -- two entries of a
                // hash map, in whatever order it happened to iterate. Every
                // photograph it produced was therefore a spray of arrows
                // between random continents, Norway to Australia and Peru to
                // Siberia, which is not a thing the game can draw and not a
                // thing anyone could check. A fixture that fabricates nonsense
                // cannot catch a regression in what it photographs: the arrows
                // were unreadable, so nobody could see whether they were right.
                //
                // So each order now runs to a province that ACTUALLY ADJOINS
                // its source, and carries the detail a real order carries.
                std::vector<int> mine;
                for (const auto& [pid, units] : m_provinceArmies) {
                    const Province* p = m_provinces.getProvinceById(pid);
                    if (p && p->countryId > 0) mine.push_back(pid);
                    if (mine.size() > 400) break;
                }
                std::sort(mine.begin(), mine.end());   // and in a stable order
                int made = 0;
                const int pcts[] = {25, 50, 75, 100};
                for (size_t k = 0; k < mine.size() && made < 22; ++k) {
                    const Province* p = m_provinces.getProvinceById(mine[k]);
                    if (!p) continue;
                    int dst = -1;
                    for (size_t j = 0; j < mine.size() && dst < 0; ++j)
                        if (j != k && provincesAdjacent(mine[k], mine[j])) dst = mine[j];
                    if (dst < 0) continue;
                    TurnOrderMark m;
                    m.kind = (made % 3 == 0) ? TurnOrderMark::Kind::Artillery
                                             : TurnOrderMark::Kind::ArmyMove;
                    m.countryId = p->countryId;
                    m.fromProvince = mine[k];
                    m.toProvince = dst;
                    m.detail = (m.kind == TurnOrderMark::Kind::ArmyMove)
                                   ? std::to_string(pcts[made % 4]) + "%"
                                   : "he";
                    m_turnOrderLog.push_back(std::move(m));
                    ++made;
                }
                // A carrier working over a coast, so the shot covers the one
                // kind of attack that starts at a hull rather than a province.
                for (size_t k = 0; k < m_ships.size() && k < 3; ++k) {
                    int dst = -1;
                    for (int pid : mine) {
                        auto c = m_provinceCenters.find(pid);
                        if (c == m_provinceCenters.end()) continue;
                        dst = pid; break;
                    }
                    if (dst < 0) break;
                    TurnOrderMark m;
                    m.kind = TurnOrderMark::Kind::NavalBombard;
                    m.countryId = m_ships[k].countryId;
                    m.fromLon = m_ships[k].lon; m.fromLat = m_ships[k].lat;
                    m.fromProvince = -1;
                    m.toProvince = dst;
                    m.detail = "heavy";
                    m_turnOrderLog.push_back(std::move(m));
                }

                // And the two kinds that stand still, so the shot covers them.
                const size_t stride = std::max<size_t>(1, mine.size() / 7);
                for (size_t k = 0, done = 0; k < mine.size() && done < 6; k += stride, ++done) {
                    const Province* p = m_provinces.getProvinceById(mine[k]);
                    if (!p) continue;
                    TurnOrderMark m;
                    m.countryId = p->countryId;
                    m.fromProvince = m.toProvince = mine[k];
                    if (done % 2 == 0) {
                        m.kind = TurnOrderMark::Kind::Recruit;
                        m.detail = "12.0k Line Infantry";
                    } else {
                        m.kind = TurnOrderMark::Kind::Build;
                        m.detail = "industry";
                    }
                    m_turnOrderLog.push_back(std::move(m));
                }
            }
            if (name == "orders-portrait") SetWindowSize(402, 874);
            // The same fabricated turn, seen from orbit. Tab 5 is where the
            // guns are read and tab 6 is where the hulls are, so the two arcs
            // need a shot each -- the artillery one and the carrier one are
            // different code paths and only look alike.
            if (name.rfind("globe-orders", 0) == 0) {
                const bool navy = (name == "globe-orders-navy");
                m_activeViewTab = navy ? 6 : 5;
                // Centred on a shot that was actually fired, and close in. From
                // orbit a battery's arc is two pixels of a planet and the
                // picture proves nothing -- which is the same reason the flat
                // tour has an orders-zoom beside its orders-desktop.
                const auto kind = navy ? TurnOrderMark::Kind::NavalBombard
                                       : TurnOrderMark::Kind::Artillery;
                Vector2 at{(float)m_landSea.getWidth() * 0.5f,
                           (float)m_landSea.getHeight() * 0.34f};
                for (const auto& m2 : m_turnOrderLog) {
                    if (m2.kind != kind) continue;
                    auto c = m_provinceCenters.find(m2.toProvince);
                    if (c == m_provinceCenters.end()) continue;
                    at = c->second;
                    break;
                }
                m_renderer->snapViewMode(MapRenderer::ViewMode::Flat);
                m_renderer->snapTo(at.x, at.y, m_renderer->getMinZoom() * 8.0f);
                m_renderer->snapViewMode(MapRenderer::ViewMode::Globe);
                m_renderer->zoomGlobe(5.0f);   // down to just above the surface
            }
            if (name == "globe-zoomto" && m_shotProvince > 0) {
                auto zt = m_provinceCenters.find(m_shotProvince);
                if (zt != m_provinceCenters.end()) {
                    m_renderer->setSelectedProvince(m_shotProvince);
                    m_renderer->rebuildSelectionGlow();
                    const float r = m_provinceRadius[m_shotProvince];
                    float tz = std::min((float)m_screenW, (float)m_screenH) * 0.4f
                             / std::max(r * 2.0f, 1.0f);
                    tz = std::clamp(tz, m_renderer->getMinZoom(), 3.0f);
                    m_renderer->flyTo(zt->second.x, zt->second.y, tz, m_config.flySpeed);
                }
            }
            if (name == "globe-close" || name == "globe-dateline" ||
                name == "globe-night" || name == "globe-pole") {
                // Right down on the surface: the view where the composited
                // texture's resolution is what you are actually looking at.
                m_activeViewTab = 0;
                m_renderer->snapViewMode(MapRenderer::ViewMode::Flat);
                // The Bering strait for the dateline shot: land on BOTH sides
                // of the wrap, which is the only place a seam in the two-piece
                // composite would actually be visible. Open ocean under cloud
                // proves nothing, and was the first thing this pointed at.
                const bool dl = (name == "globe-dateline");
                const bool ni = (name == "globe-night");
                const bool po = (name == "globe-pole");
                m_renderer->snapTo((float)m_landSea.getWidth()  * (po ? 0.50f : ni ? 0.90f : dl ? 0.992f : 0.53f),
                                   (float)m_landSea.getHeight() * (po ? 0.035f : ni ? 0.22f : dl ? 0.16f : 0.30f),
                                   m_renderer->getMinZoom() * 8.0f);
                m_renderer->snapViewMode(MapRenderer::ViewMode::Globe);
                m_renderer->zoomGlobe(po ? 2.5f : ni ? 3.5f : 6.0f);
            }
            // ONLY THE ORDERS SHOTS. Setting this for every shot in the
            // block put the Viewing Orders banner across the economy screen.
            m_turnState = TURN_VIEWING_ORDERS;
            // ── AND ONE OF THEM IS ZOOMED IN ──
            //
            // The standing orders -- a levy raised, a works going up -- are
            // deliberately not drawn at world zoom, so the world-zoom shot
            // proves only that the clutter is gone. It cannot show the cues
            // are RIGHT, which is the half that can silently break. This one
            // flies to a province that has one and photographs it.
            if (name == "orders-zoom" && m_renderer && !m_turnOrderLog.empty()) {
                int pid = -1;
                for (const auto& m2 : m_turnOrderLog)
                    if (m2.kind == TurnOrderMark::Kind::Recruit) { pid = m2.fromProvince; break; }
                auto cit = m_provinceCenters.find(pid);
                if (cit != m_provinceCenters.end())
                    m_renderer->flyTo(cit->second.x, cit->second.y,
                                      m_renderer->getMinZoom() * 6.0f, 1000.0f);
            }
        } else if (name == "menu-portrait") {
            // A phone held upright. The menu had never been measured against a
            // canvas narrower than it is tall, and the title ran off both
            // edges; this is the shot that would have caught it.
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            m_languageOpen = false;
            SetWindowSize(402, 874);          // iPhone 16 Pro, logical points
        } else if (name == "world-portrait") {
            // The map and its panels on the same phone canvas. The menu is a
            // column and survives being narrow; this is the screen that has a
            // province panel down the left, four tabs down the right and eight
            // view tabs along the bottom, all at fixed pixel offsets.
            m_activeSidebarTab = 0;
            m_activeViewTab = 0;
            SetWindowSize(402, 874);
        } else if (name == "find-country") {
            if (m_dialogOpen) endDialogue();
            m_activeSidebarTab = 0;
            m_activeViewTab = 0;
            m_findOpen = true;
            m_findQuery = "ind";        // enough to show ranking, short enough to type
            m_findIndex = 0;
            rebuildFindMatches();
        } else if (name == "diplo-acts") {
            // The relations panel on somebody else's country: the act buttons,
            // laid out two to a row. The tutorial box from the diplomacy shot
            // before this one covers exactly the corner they sit in.
            if (m_dialogOpen) endDialogue();
            m_activeSidebarTab = 0;
            m_activeViewTab = 4;
            m_pendingDiplomaticActions.clear();
        } else if (name == "diplo-pending") {
            if (m_dialogOpen) endDialogue();
            // The same panel with a request already sent, which is the form
            // that overflows: the label becomes "Cancel <the whole act name>"
            // and it is the longest string the button ever holds.
            m_activeSidebarTab = 0;
            m_activeViewTab = 4;
            m_pendingDiplomaticActions.clear();
            const Country* pc = m_countries.getCountry(m_playerCountryId);
            const int tcid = (m_shotForeignProvince > 0 &&
                              (size_t)m_shotForeignProvince < m_provinceCountryLookup.size())
                                 ? m_provinceCountryLookup[m_shotForeignProvince] : 0;
            const Country* tc = m_countries.getCountry(tcid);
            if (pc && tc) {
                PendingDiplomaticAction pda;
                pda.sourceIso = pc->isoA3;
                pda.targetIso = tc->isoA3;
                pda.action    = "request_alliance";
                m_pendingDiplomaticActions.push_back(pda);
            }
        } else if (name == "population" || name == "remembrance") {
            if (m_dialogOpen) endDialogue();
            // The player's province with the largest minority.
            int best = 0; long long bestPeople = 0; std::string group;
            const std::string& titular = titularGroupOf(m_playerCountryId);
            for (int pid : provincesOf(m_playerCountryId)) {
                auto it = m_provinceMinorities.find(pid);
                if (it == m_provinceMinorities.end()) continue;
                for (const auto& mg : it->second)
                    if (mg.name != titular && groupPopIn(pid, mg.name) > bestPeople) {
                        bestPeople = groupPopIn(pid, mg.name); best = pid; group = mg.name;
                    }
            }
            m_popActionsPid = best;
            m_popActionsGroup = group;
            m_popActionsKind = 0;
            if (name == "remembrance") {
                // A record to show: what a turn of play would have written.
                RemembranceEntry e;
                e.turn = m_turnNumber; e.date = m_mapDate; e.kind = POPA_RELOCATE; e.pid = best;
                if (const Country* c = m_countries.getCountry(m_playerCountryId)) {
                    e.perpetratorIso = c->isoA3; e.perpetrator = c->name;
                }
                e.group = group;
                if (const Province* p = m_provinces.getProvinceById(best)) e.place = p->name;
                e.dead = bestPeople / 10; e.displaced = bestPeople * 7 / 10;
                m_remembrance = {e};
                m_showRemembrance = true;
            }
        } else if (name == "history-popup") {
            if (m_dialogOpen) endDialogue();
            pushPopup(PopupType::HISTORY, T(historicalEventTitle("holocaust1941")),
                      T(historicalEventText("holocaust1941")), m_playerCountryId, "holocaust1941");
        } else if (name == "ceasefire" || name == "goods-deal") {
            if (m_dialogOpen) endDialogue();
            m_pendingDiplomaticActions.clear();
            m_activeSidebarTab = 0;
            m_activeViewTab = 4;
            int tcid = (m_shotForeignProvince > 0 &&
                        (size_t)m_shotForeignProvince < m_provinceCountryLookup.size())
                           ? m_provinceCountryLookup[m_shotForeignProvince] : 0;
            // A map with no populated foreign province (UX_map) still has
            // other countries: the first one that owns land.
            for (size_t pid = 1; tcid <= 0 && pid < m_provinceCountryLookup.size(); ++pid) {
                const int o = m_provinceCountryLookup[pid];
                if (o > 0 && o != m_playerCountryId && o < REBEL_CID_MIN && o != UNC_CID && o != BLC_CID &&
                    m_countries.getCountry(o))
                    tcid = o;
            }
            if (const Country* tc = m_countries.getCountry(tcid)) {
                // What the relations panel's button does, as a trade: a trade
                // is offered whether or not the two are at war, and it is the
                // same table.
                openDeal(tc->isoA3, true);
                if (name == "goods-deal") {
                    // Machinery for munitions, within what each holds.
                    const auto& mine = m_countryStockpiles[m_playerCountryId];
                    const auto& theirs = m_countryStockpiles[tcid];
                    m_dealGoods[0][GOOD_MACHINERY] = std::floor(mine.goods[GOOD_MACHINERY] * 0.5f);
                    m_dealGoods[1][GOOD_MUNITIONS] = std::floor(theirs.goods[GOOD_MUNITIONS]);
                }
                // An offer half made: the land either side of the border.
                for (int pid : provincesOf(m_playerCountryId)) {
                    auto nb = m_provinceNeighbors.find(pid);
                    if (nb == m_provinceNeighbors.end() || m_ceasefireTheirProvs.size() >= 3) continue;
                    for (int n : nb->second)
                        if (const Province* np = m_provinces.getProvinceById(n); np && np->countryId == tcid) {
                            if (m_ceasefireOurProvs.empty()) toggleDealProvince(1, pid);
                            if (std::find(m_ceasefireTheirProvs.begin(), m_ceasefireTheirProvs.end(), n) == m_ceasefireTheirProvs.end())
                                toggleDealProvince(3, n);
                        }
                }
                if (m_ceasefireTheirProvs.empty() && !provincesOf(tcid).empty()) toggleDealProvince(3, provincesOf(tcid).front());
                m_ceasefireOurMoney = (int)(std::max(0.0, (double)m_countries.getCountry(m_playerCountryId)->treasury) / 4);
                // OD_SHOT_DEAL_TAB=<0-2>: provinces, claims, nations.
                m_dealTab = std::getenv("OD_SHOT_DEAL_TAB") ? std::atoi(std::getenv("OD_SHOT_DEAL_TAB")) : 0;
                // OD_SHOT_DEAL_TO=<ISO>: the demanded ground goes to that country.
                // OD_SHOT_DEAL_PICK=1: the recipient chooser open over the deal.
                if (const char* to = std::getenv("OD_SHOT_DEAL_TO")) m_ceasefireTheirProvsTo = to;
                // OD_SHOT_DEAL_EXCHANGE=1: the deal includes a population exchange.
                m_ceasefirePopExchange = std::getenv("OD_SHOT_DEAL_EXCHANGE") != nullptr;
                if (std::getenv("OD_SHOT_DEAL_PICK")) m_dealRecipientPick = 2;
            }
        } else if (name == "world-map" || name == "world-map-bright") {
            m_activeViewTab = 0;          // no panel: this shot is the map itself
            if (name == "world-map-bright") {
                odTheme::setBrightCountries(true);
                generatePoliticalTexture();
            }
        } else if (name == "campaign-live") {
            m_activeViewTab = 0;
            // Framed on the player's country: the middle of its provinces.
            float sx = 0.0f, sy = 0.0f;
            int n = 0;
            for (auto& [pid, prov] : m_provinces.getAllProvinces()) {
                if (prov.countryId != m_playerCountryId) continue;
                auto c = m_provinceCenters.find(pid);
                if (c == m_provinceCenters.end()) continue;
                sx += c->second.x; sy += c->second.y; ++n;
            }
            float zoom = 6.0f;
            if (const char* z = std::getenv("OD_SHOT_ZOOM")) zoom = (float)std::atof(z);
            if (n > 0 && m_renderer)
                m_renderer->snapTo(sx / n, sy / n, m_renderer->getMinZoom() * zoom);
            if (const char* d = std::getenv("OD_SHOT_DIALOG")) {
                // OD_SHOT_DIALOG_PAGE=N opens it at page N (from 0), so a
                // question on the last page can be photographed.
                if (*d && beginMapDialogue(d))
                    if (const char* pg = std::getenv("OD_SHOT_DIALOG_PAGE"))
                        m_dialog.jumpTo(std::atoi(pg));
            }
        } else if (name == "globe" || name == "globe-names" ||
                   name.rfind("globe-unroll", 0) == 0 ||
                   name.rfind("globe-", 0) == 0) {
            // Tab 8 IS the country-names overlay -- update() re-derives the
            // renderer flag from this every frame, so setting the flag directly
            // here would be overwritten before the shot was taken.
            // Tabs are 1-based, 0 being "no overlay". update() re-derives the
            // renderer's country-names flag from this every frame, so setting
            // that flag directly here would be overwritten before the capture.
            m_activeViewTab = (name == "globe-population") ? 1
                            : (name == "globe-industry")   ? 2
                            : (name == "globe-navy")       ? 6
                            : (name == "globe-resources")  ? 7
                            : (name == "globe-names")      ? 8
                                                           : 0;
            // Start from flat every time, then make the ordinary switch: these
            // shots have to photograph the path the F7 key takes, and asking a
            // globe to become a globe is a no-op that would quietly produce five
            // identical stills.
            m_renderer->snapViewMode(MapRenderer::ViewMode::Flat);
            // Pinned, because the globe takes its longitude from wherever the
            // flat camera happens to be and the flat camera is left wherever the
            // previous shot put it. Without this the same shot points at a
            // different ocean run to run, and a missing fleet reads as a bug in
            // the markers rather than as the camera looking somewhere else.
            m_renderer->snapTo((float)m_landSea.getWidth() * 0.50f,
                               (float)m_landSea.getHeight() * 0.34f,
                               m_renderer->getMinZoom());
            m_renderer->setViewMode(MapRenderer::ViewMode::Globe);
            // A known height, every time. The globe keeps its zoom across a
            // switch -- which is right for a player and wrong for a fixture:
            // shots were inheriting whatever the previous one had zoomed to, so
            // the same shot framed a different view run to run, and twice I read
            // that as a rendering fault.
            m_renderer->setGlobeDistance(2.6f);
            if (name.rfind("globe-unroll-", 0) == 0)
                m_renderer->holdSwitch(0.25f * (float)(name.back() - 'a' + 1));
            else
                m_renderer->snapViewMode(MapRenderer::ViewMode::Globe);
        } else if (name == "province") {
            m_activeViewTab = 2;          // industry: the busiest of the tabs
            // OD_SHOT_PID=<id> photographs that province instead; "fogged"
            // picks one the player saw once and can no longer see.
            if (const char* sp = std::getenv("OD_SHOT_PID"); sp && m_renderer) {
                int pick = std::atoi(sp);
                if (std::string(sp) == "fogged") {
                    for (const auto& [pid, p] : m_provinces.getAllProvinces()) {
                        const odfog::ProvinceIntel* in = intel(m_playerCountryId, pid);
                        if (fogHides(pid) && in && in->seenTurn != odfog::kNeverSeen &&
                            in->garrison > 0) { pick = pid; break; }
                    }
                }
                if (pick > 0) m_renderer->setSelectedProvince(pick);
            }
        } else if (name == "army") {
            // Tab 5 is the army view, and the shot wants a province with troops
            // in it -- the most populous one we own is the tour's selection and
            // is very likely garrisoned, but pick the biggest garrison outright
            // rather than hope.
            m_activeViewTab = 5;
            int best = -1; long long bestMen = -1;
            for (const auto& [pid, units] : m_provinceArmies) {
                const Province* p = m_provinces.getProvinceById(pid);
                if (!p || p->countryId != m_playerCountryId) continue;
                long long n = 0;
                for (const auto& u : units) n += u.count;
                if (n > bestMen) { bestMen = n; best = pid; }
            }
            if (best > 0 && m_renderer) m_renderer->setSelectedProvince(best);
        } else if (name == "policies") {
            m_activeSidebarTab = 1;
            m_inPolitics = true;
            // With every folder collapsed this photographs five headers and
            // nothing else -- the doctrines, their gains and their costs are
            // the whole subject of the screen. Opened here rather than left to
            // whatever the last session happened to leave expanded, so the shot
            // is the same every time it is retaken.
            m_openFolders.insert("Left");
            m_openFolders.insert("Right");
            m_policyScroll = 0;
            // OD_SHOT_POLICY_TAB=<0-5> photographs another of its tabs.
            m_policyTab = std::getenv("OD_SHOT_POLICY_TAB") ? std::atoi(std::getenv("OD_SHOT_POLICY_TAB")) : 0;
        } else if (name == "state-industry") {
            m_activeSidebarTab = 1;
            m_inPolitics = true;
            m_policyTab = 3;            // Analysis, where the country dials are
            m_policyScroll = 0;
            // Two holdings, deliberately at different points on the ramp: one
            // most of the way up and one just taken. A shot of two identical
            // rows would not show that the bar means anything.
            if (nationalisationOn()) {
                m_nationalised[m_playerCountryId] = {
                    {"Oil",   0.8f, true},
                    {"Metal", 0.15f, true},
                };
            }
        } else if (name == "economy") {
            m_activeSidebarTab = 2;
            m_inEconomy = true;
            m_turnState = TURN_NORMAL;
        } else if (name == "mp-lobby" || name == "mp-picker") {
            m_inEconomy = m_inPolitics = m_inResearch = false;
            m_mailOpen = m_reportOpen = m_devReportsOpen = false;
            m_ratingPromptOpen = m_feedbackOpen = false;
            if (m_dialogOpen) endDialogue();
            if (!m_netHost) {
                m_netHost = new NetHost();
                Lobby& lobby = m_netHost->lobby();
                // Three people and a watcher. Admitted as the official issuer
                // would vouch for them, which is all admit() asks.
                lobby.admit(2, "psid_shot_neptune", "Kaiserin Neptune", "", "", true);
                lobby.admit(3, "psid_shot_exodus", "OPERATION NEW EXODUS", "", "", true);
                lobby.admit(4, "psid_shot_weimar", "Weimar1920", "", "", true);
                mpPublishCountries();
                if (m_playableCountryIds.size() > 6) {
                    lobby.claimCountry(2, (uint16_t)m_playableCountryIds[3]);
                    lobby.claimCountry(3, (uint16_t)m_playableCountryIds[6]);
                }
            }
            m_mpVoiceLink = "https://discord.gg/opendoctrines";
            openMultiplayerMenu();
            m_mpPage = MpPage::Lobby;
            m_mpPickingCountry = (name == "mp-picker");
            m_mpCountrySearch = m_mpPickingCountry ? "a" : "";
            m_mpFocus = m_mpPickingCountry ? 10 : -1;
        } else if (name == "keyboard") {
            // The lobby shots leave a host that was never opened; it is not
            // this shot's, and a book written beside the tour's save would be.
            if (m_netHost) { delete m_netHost; m_netHost = nullptr; }
            m_mpPickingCountry = false;
            m_mpVoiceLink.clear();
            // On the join screen, where the thing being typed is an invite
            // code -- the one piece of text every multiplayer player has to
            // enter, and the reason a phone needed a keyboard at all.
            m_currentScreen = SCREEN_MENU;
            m_inEconomy = m_inPolitics = m_inResearch = false;
            m_mailOpen = m_reportOpen = m_devReportsOpen = false;
            m_ratingPromptOpen = m_feedbackOpen = false;
            if (m_dialogOpen) endDialogue();
            openMultiplayerMenu();
            m_mpPage = MpPage::Join;
            m_mpFocus = 1;              // the invite code field, not the address
            m_mpCodeField = "TEST-GA";
            osk::forceForShot(true);
        } else if (name == std::string("air-view")) {
            // Airfields and AA sites at every level, one damaged and one out
            // of service, because those are the three states the map has to
            // tell apart -- and the province panel on the damaged one, which
            // is the only shot of the repair button.
            osk::forceForShot(false);
            m_findOpen = false;
            m_inMonuments = m_inEconomy = m_inPolitics = m_inResearch = m_inClaims = false;
            m_inArmyPanel = false;
            m_activeSidebarTab = 0;
            for (const char* n : {"air1", "air2", "air3", "aa1", "aa2", "aa3"})
                m_countryResearched[m_playerCountryId].insert(n);
            const std::vector<int> mine = provincesOf(m_playerCountryId);
            m_provinceAir.clear();
            const odair::Structure seeds[] = {
                {odair::AIRFIELD, 3, 0.0f}, {odair::AIRFIELD, 2, 0.3f}, {odair::AIRFIELD, 1, 0.0f},
                {odair::AA, 3, 0.0f},       {odair::AA, 2, 0.6f},       {odair::AA, 1, 0.0f},
            };
            // CLUSTERED, around one province with enough of its own ground near
            // it: six structures spread over a whole empire are six specks at
            // any zoom that shows more than one of them.
            int base = mine.empty() ? 0 : mine.front();
            std::vector<int> near;
            for (int p : mine) {
                std::vector<int> own;
                for (int q : provincesWithin(p, 3)) {
                    const Province* pq = m_provinces.getProvinceById(q);
                    if (pq && pq->countryId == m_playerCountryId) own.push_back(q);
                }
                if (own.size() >= 12) { base = p; near = own; break; }
            }
            if (near.empty()) near = mine;
            std::sort(near.begin(), near.end());
            const size_t stride = std::max<size_t>(1, near.size() / 6);
            int damagedAirfield = base;
            for (size_t i = 0; i < sizeof(seeds) / sizeof(seeds[0]); ++i) {
                if (i * stride >= near.size()) break;
                m_provinceAir[near[i * stride]] = seeds[i];
                if (i == 1) damagedAirfield = near[i * stride];
            }
            // OD_SHOT_GROUND=aa or empty: the panel on one of those instead.
            if (const char* g = std::getenv("OD_SHOT_GROUND")) {
                for (int q : near)
                    if (std::string(g) == "aa" ? m_provinceAir.count(q) && m_provinceAir[q].kind == odair::AA : !m_provinceAir.count(q)) { damagedAirfield = q; break; }
            }
            m_activeViewTab = 10;
            if (base > 0) {
                const int pid = damagedAirfield;
                if (m_renderer) m_renderer->setSelectedProvince(pid);
                m_lastSelectedProvince = pid;
                buildCountryProvinceList(pid);
                auto cit = m_provinceCenters.find(base);
                if (m_renderer && cit != m_provinceCenters.end()) {
                    m_renderer->setViewMode(MapRenderer::ViewMode::Flat);
                    m_renderer->flyTo(cit->second.x, cit->second.y,
                                      m_renderer->getMinZoom() * 6.0f, 1000.0f);
                }
            }
        } else if (std::string(name).rfind("army-panel", 0) == 0) {
            // find-country-keyboard leaves the keyboard forced up and the
            // finder open; neither belongs on this screen.
            osk::forceForShot(false);
            m_findOpen = false;
            m_inMonuments = m_inEconomy = m_inPolitics = m_inResearch = m_inClaims = false;
            m_activeViewTab = 0;
            m_inArmyPanel = true;
            m_activeSidebarTab = 6;
            m_armyPanelTab = 0;
            const bool funded = (name == std::string("army-panel-funded"));
            setMilitaryFunding(m_playerCountryId, odmil::BRANCH_ARMY, funded ? 0.6f : 1.0f);
            setMilitaryFunding(m_playerCountryId, odmil::BRANCH_NAVY, funded ? 1.3f : 1.0f);
        } else if (std::string(name).rfind("air-", 0) == 0 && name != std::string("air-view")) {
            // The designer and the production page. Every part researched,
            // one saved design per role (from the auto-designer, so the shot
            // also shows what it suggests), and for production a stocked
            // airfield and two orders -- one of them waiting on the airfield
            // the air-view shot left damaged.
            osk::forceForShot(false);
            m_findOpen = false;
            m_inMonuments = m_inEconomy = m_inPolitics = m_inResearch = m_inClaims = false;
            m_activeViewTab = 0;
            m_inArmyPanel = true;
            m_activeSidebarTab = 6;
            m_armyPanelScroll = 0;
            auto& res = m_countryResearched[m_playerCountryId];
            for (const ResearchNode& n : m_researchNodes)
                if (n.category == "air" || n.subcategory == "airfields") res.insert(n.id);
            if (!m_countryAirDesigns.count(m_playerCountryId)) {
                auto has = [&](const std::string& r) { return airResearchHas(m_playerCountryId, r); };
                for (int r = 0; r < odair::R_COUNT; ++r) {
                    odair::Design d;
                    if (!odair::autoDesign((odair::Role)r, has, d)) continue;
                    d.name = std::string(odair::roleNoun((odair::Role)r)) + " " + std::to_string(r + 1);
                    saveAirDesign(m_playerCountryId, d);
                }
            }
            const auto& designs = m_countryAirDesigns[m_playerCountryId];
            if (name == std::string("air-resolve")) {
                // The missions the shot before queued, flown: the patrol
                // stays up, the strike flies and reports. Printed as well,
                // so the tour's log is a record of what resolution did.
                m_airPlanning = false;
                m_activeViewTab = 10;
                const int before = m_airMissions.empty() ? 0 : (int)m_airMissions.size();
                resolveAirMissions();
                printf("[SHOT] air-resolve: %d missions before, %zu after\n", before, m_airMissions.size());
                for (const std::string& r : m_airMissionReports) printf("[SHOT] air-resolve: %s\n", r.c_str());
            } else if (name == std::string("air-missions")) {
                // A patrol up over the main airfield, a bombing run already
                // ordered, and a second one being planned -- with an enemy AA
                // site on the way so the heatmap has something to show.
                m_inArmyPanel = false;
                m_activeSidebarTab = 0;
                m_activeViewTab = 10;
                int base = 0;
                for (const auto& [pid, sq] : m_provinceAircraft)
                    for (const odair::Squadron& q : sq)
                        if (q.countryId == m_playerCountryId) base = pid;
                int enemyCid = 0;
                for (const auto& [cid2, c] : m_countries.getAll())
                    if (cid2 != m_playerCountryId && atWarCids(m_playerCountryId, cid2)) { enemyCid = cid2; break; }
                // THE FRONT, not wherever the production shot stocked: a
                // base out of reach of every enemy has no heat to show. The
                // own province nearest any enemy one gets a level 3 field.
                if (base > 0 && enemyCid > 0) {
                    float best = 1e9f;
                    int front = 0;
                    const std::vector<int> mine2 = provincesOf(m_playerCountryId);
                    std::vector<int> enemy;
                    for (const auto& [pid, p] : m_provinces.getAllProvinces())
                        if (p.countryId > 0 && atWarCids(m_playerCountryId, p.countryId)) enemy.push_back(pid);
                    for (int a : mine2)
                        for (int q : provincesWithin(a, 2))
                            if (std::find(enemy.begin(), enemy.end(), q) != enemy.end()) {
                                const float d = provinceDistanceKm(a, q);
                                if (d < best) { best = d; front = a; }
                            }
                    if (front > 0) {
                        m_provinceAir[front] = {odair::AIRFIELD, 3, 0.0f};
                        m_provinceAircraft.erase(base);
                        base = front;
                    }
                }
                if (base > 0 && enemyCid > 0) {
                    // Aircraft to fly: the interceptors and bombers based there,
                    // and the nearest enemy provinces to hit.
                    // In reach of the bombers: a heatmap with nothing in
                    // range is a picture of nothing.
                    float reach = 0.0f;
                    for (const odair::Design& d : designs)
                        if (odair::designStats(d).cls == odair::C_BOMBER)
                            reach = std::max(reach, odair::designStats(d).range * 0.5f);
                    std::vector<std::pair<float, int>> targets;
                    for (const auto& [pid, p] : m_provinces.getAllProvinces())
                        if (atWarCids(m_playerCountryId, p.countryId) && provinceDistanceKm(base, pid) <= reach)
                            targets.push_back({provinceDistanceKm(base, pid), pid});
                    std::sort(targets.begin(), targets.end());
                    m_provinceAircraft[base] = {};
                    for (const odair::Design& d : designs)
                        m_provinceAircraft[base].push_back({m_playerCountryId, d.id, 10});
                    if (targets.size() >= 6) {
                        m_provinceAir[targets[1].second] = {odair::AA, 3, 0.0f};
                        m_provinceAir[targets[4].second] = {odair::AA, 2, 0.0f};
                    }
                    m_airMissions.clear();
                    odair::Mission patrol;
                    patrol.countryId = m_playerCountryId;
                    patrol.type = odair::M_PATROL;
                    patrol.basePid = base;
                    patrol.targetPid = base;
                    patrol.flights = {{designs[0].id, 6}};
                    queueAirMission(patrol);
                    for (const odair::Design& d : designs)
                        if (odair::designStats(d).cls == odair::C_BOMBER && !targets.empty()) {
                            odair::Mission strike;
                            strike.countryId = m_playerCountryId;
                            strike.type = odair::M_BOMB;
                            strike.basePid = base;
                            strike.targetPid = targets[std::min<size_t>(2, targets.size() - 1)].second;
                            strike.flights = {{d.id, 4}};
                            queueAirMission(strike);
                            break;
                        }
                    beginAirPlanning(base);
                    fillAirPlanPackage(odair::M_BOMB);
                    if (targets.size() > 5) m_airPlan.targetPid = targets[5].second;
                    if (m_renderer) {
                        m_renderer->setSelectedProvince(base);
                        m_lastSelectedProvince = base;
                        auto cit = m_provinceCenters.find(base);
                        if (cit != m_provinceCenters.end() && !targets.empty()) {
                            auto tc = m_provinceCenters.find(targets[std::min<size_t>(5, targets.size() - 1)].second);
                            const Vector2 mid = tc != m_provinceCenters.end()
                                ? Vector2{(cit->second.x + tc->second.x) / 2, (cit->second.y + tc->second.y) / 2}
                                : cit->second;
                            m_renderer->setViewMode(MapRenderer::ViewMode::Flat);
                            m_renderer->flyTo(mid.x, mid.y, m_renderer->getMinZoom() * 10.0f, 1000.0f);
                        }
                    }
                } else {
                    printf("[SHOT] air-missions: no based aircraft (%d) or no war (%d)\n", base, enemyCid);
                }
            } else if (name == std::string("air-designer")) {
                m_armyPanelTab = 1;
                // The bomber, so the role-fit bars show a trade-off rather
                // than the interceptor's single tall bar.
                for (const odair::Design& d : designs)
                    if (odair::designStats(d).cls == odair::C_BOMBER) { m_airDraft = d; m_airDraftFrom = d.id; break; }
                m_airDesignMsg.clear();
            } else {
                m_armyPanelTab = 2;
                int big = 0, hurt = 0;
                for (const auto& [pid, st] : m_provinceAir) {
                    const Province* p = m_provinces.getProvinceById(pid);
                    if (st.kind != odair::AIRFIELD || !p || p->countryId != m_playerCountryId) continue;
                    if (st.level == 3 && odair::usable(st)) big = pid;
                    if (!odair::usable(st) || st.damage > 0.0f) hurt = pid;
                }
                if (big > 0 && designs.size() >= 2 && m_airOrders.empty()) {
                    m_countries.getAll()[m_playerCountryId].treasury += 2000.0;
                    m_provinceAircraft[big] = {{m_playerCountryId, designs[0].id, 8},
                                               {m_playerCountryId, designs[2 % designs.size()].id, 4}};
                    queueAirOrder(m_playerCountryId, designs[1].id, 6, big);
                    if (hurt > 0) {
                        m_provinceAir[hurt].damage = 0.6f;   // out of service: the order waits
                        m_provinceAir[hurt].level = 2;
                        odair::Order o;
                        o.id = m_nextAirOrderId++;
                        o.countryId = m_playerCountryId;
                        o.designId = designs[0].id;
                        o.quantity = 4;
                        o.pid = hurt;
                        o.turnsLeft = 2;
                        o.paid = odair::designStats(designs[0]).cost * 4;
                        m_airOrders.push_back(o);
                    }
                    // A rebase in the air, so the queue shows both kinds of
                    // row. Any other usable field of ours will do; when none is
                    // in reach the shot simply has no rebase row.
                    for (const auto& [pid, st] : m_provinceAir)
                        if (pid != big && pid != hurt && st.kind == odair::AIRFIELD && odair::usable(st) &&
                            rebaseAircraft(m_playerCountryId, big, designs[0].id, 2, pid))
                            break;
                    m_airLastOrder = {designs[1].id, 6, big};
                    m_airOrderField = big;
                }
            }
        } else if (std::string(name).rfind("monuments", 0) == 0) {
            // The keyboard shot before these leaves the keyboard forced up and
            // the country finder open over every monument shot.
            osk::forceForShot(false);
            m_findOpen = false;
            // A world with monuments in it, built here rather than played to:
            // the tour has no turns to spend reaching a country that has three.
            // Different kinds, different levels, and ONE SWITCHED OFF, because
            // the off state is a state the picture has to show.
            m_inEconomy = m_inPolitics = m_inResearch = false;
            m_mailOpen = m_reportOpen = m_devReportsOpen = false;
            if (m_dialogOpen) endDialogue();

            const std::vector<int> mine = provincesOf(m_playerCountryId);
            // RESEARCHED, or the province tab photographs its empty state:
            // "Research one in the Monuments tree first" is the correct thing
            // for it to say and a picture of nothing. The tour has no turns to
            // spend on a research tree, so the nodes are granted here.
            for (int k = 0; k < odmon::kKindCount; ++k)
                m_countryResearched[m_playerCountryId].insert(
                    odmon::unlockNode((odmon::Kind)k));
            m_countryResearched[m_playerCountryId].insert("mon_basics");

            // ALL ELEVEN, one per province: eleven buildings that are meant
            // to be distinguishable can only be checked side by side, and the
            // map shots are the only check there is on how they look.
            m_monuments.clear();
            for (size_t i = 0; i < mine.size() && i < (size_t)odmon::kKindCount; ++i) {
                odmon::Holding h;
                h.provinceId = mine[i];
                h.kind = (odmon::Kind)i;
                h.level = 1 + (int)(i % 3);
                h.active = (i != 2);          // one switched off, which is a state too
                m_monuments[h.provinceId] = h;
            }
            rebuildMonumentEffects();

            if (name == std::string("monuments-panel")) {
                m_inMonuments = true;
                m_activeSidebarTab = 5;
                // OD_SHOT_MONUMENT_TAB=<0-1>: built, all kinds.
                m_monumentTab = std::getenv("OD_SHOT_MONUMENT_TAB") ? std::atoi(std::getenv("OD_SHOT_MONUMENT_TAB")) : 0;
            } else if (name == std::string("monuments-province")) {
                m_inMonuments = false;
                m_activeSidebarTab = 0;
                m_activeViewTab = 9;
                if (!mine.empty()) {
                    // The one WITHOUT a monument, so the shot shows the list of
                    // what could be built rather than a single row -- and near
                    // enough that the province it is about is on screen.
                    // OD_SHOT_GROUND=built: one that has.
                    const size_t at = std::getenv("OD_SHOT_GROUND") ? 1 : (size_t)odmon::kKindCount + 1;
                    const int empty = mine.size() > at ? mine[at] : mine.front();
                    if (m_renderer) m_renderer->setSelectedProvince(empty);
                    m_lastSelectedProvince = empty;
                    buildCountryProvinceList(empty);
                    auto cit = m_provinceCenters.find(empty);
                    if (m_renderer && cit != m_provinceCenters.end())
                        m_renderer->flyTo(cit->second.x, cit->second.y,
                                          m_renderer->getMinZoom() * 5.0f, 1000.0f);
                }
            } else {
                // The two MAP shots. Both look at a monument rather than at
                // the world: an icon eleven pixels across on a world map is
                // a picture of nothing, and the globe one has to be near
                // enough that a figure standing on the ground reads as one.
                m_inMonuments = false;
                m_activeSidebarTab = 0;
                m_activeViewTab = 9;
                const bool globe = (name == std::string("monuments-globe"));
                if (m_renderer) {
                    m_renderer->setViewMode(globe ? MapRenderer::ViewMode::Globe
                                                  : MapRenderer::ViewMode::Flat);
                    if (!m_monuments.empty()) {
                        auto cit = m_provinceCenters.find(m_monuments.begin()->first);
                        if (cit != m_provinceCenters.end())
                            m_renderer->flyTo(cit->second.x, cit->second.y,
                                              m_renderer->getMinZoom() * (globe ? 9.0f : 7.0f),
                                              1000.0f);
                    }
                }
            }
        } else if (name == "find-country-keyboard") {
            // WITH THE KEYBOARD UP, because that is the case that was broken:
            // the panel is placed from the bottom of the screen and the rows
            // at the bottom of it were under the keys. A tap on a row now
            // picks that country, which is the only way to use this list on a
            // machine with no arrow keys and no Enter.
            m_inEconomy = m_inPolitics = m_inResearch = false;
            m_mailOpen = m_reportOpen = m_devReportsOpen = false;
            m_ratingPromptOpen = m_feedbackOpen = false;
            if (m_dialogOpen) endDialogue();
            osk::forceForShot(true);
            m_activeSidebarTab = 0;
            m_activeViewTab = 0;
            m_findOpen = true;
            m_findQuery = "b";     // a short query, so the list is full of rows
            m_findIndex = 0;
            rebuildFindMatches();
        } else if (name == "economy-sectors") {
            // Taken after the mail and admin shots, whose windows stay open.
            m_mailOpen = m_mailSettingsOpen = m_reportOpen = false;
            m_devReportsOpen = m_ratingPromptOpen = m_feedbackOpen = false;
            m_inResearch = m_inPolitics = false;
            if (m_dialogOpen) endDialogue();
            m_comms.tuneOut();
            m_comms2.tuneOut();
            m_tutorialMode = false;
            m_activeSidebarTab = 2;
            m_inEconomy = true;
            m_economyTab = 2;   // Sector Taxes
            m_turnState = TURN_NORMAL;
            setSpecTaxPct(m_playerCountryId, specResourceIndex("Oil"), 20.0f);
            setSpecTaxPct(m_playerCountryId, specResourceIndex("Metal"), -15.0f);
            // Four turns in, so both rows are still on their way and show it.
            for (int t = 0; t < 4; ++t) advanceSpecTaxes();
        } else if (name == "goods") {
            // The goods economy was lent above; this only opens the tab.
            m_activeSidebarTab = 2;
            m_inEconomy = true;
            m_economyTab = 3;   // Goods
            m_turnState = TURN_NORMAL;
        } else if (name == "goods-market") {
            // A buy, a sale and a standing auto-buy, so every column has
            // something in it. The orders are cleared with the loan.
            m_activeSidebarTab = 2;
            m_inEconomy = true;
            m_economyTab = 4;   // Market
            m_turnState = TURN_NORMAL;
            m_marketOrders.clear();
            queueMarketOrder(m_playerCountryId, odmarket::itemOfGood(GOOD_FUEL), 20.0f);
            queueMarketOrder(m_playerCountryId, RAW_METAL, -10.0f);
            setMarketAutoFill(m_playerCountryId, GOOD_CONSUMER, true);
        } else if (name == "goods-factories") {
            m_activeSidebarTab = 2;
            m_inEconomy = true;
            m_economyTab = 5;   // Factories
            m_goodsFactoryScroll = 0;
            m_turnState = TURN_NORMAL;
        } else if (name == "goods-map") {
            // Resources view, consumer goods: who is short, who has plenty.
            m_activeViewTab = 7;
            m_activeResourceIdx = 5;
            m_resourceTableIdx = -1;
            m_turnState = TURN_NORMAL;
        } else if (name == "goods-factory") {
            // The Industry view of the player's most industrial province, where
            // the "Direct this factory" button sits under Specialize.
            m_activeViewTab = 2;
            int best = 0, bestLevel = 0;
            for (const auto& [pid, ind] : m_provinceIndustry) {
                if (pid <= 0 || (size_t)pid >= m_provinceCountryLookup.size()) continue;
                if (m_provinceCountryLookup[pid] != m_playerCountryId) continue;
                if (ind.level > bestLevel) { bestLevel = ind.level; best = pid; }
            }
            if (best > 0) {
                if (m_renderer) m_renderer->setSelectedProvince(best);
                m_lastSelectedProvince = best;
                buildCountryProvinceList(best);
            }
        } else if (name == "economy-local") {
            // The half with the country's own books in it -- the breakdown, the
            // two pies and the three graphs. The tour only ever photographed
            // the global league tables, so every layout fault on this side
            // (a legend drawn through the pies, the second pie drawn through
            // the first one's legend) went unseen for as long as it existed.
            m_activeSidebarTab = 2;
            m_inEconomy = true;
            m_economyTab = 1;   // Local
            m_turnState = TURN_NORMAL;
            // Two turns of history, so the graphs have something to draw.
            auto& h = m_incomeHistory[m_playerCountryId];
            if (h.size() < 6) {
                auto cs = computeCountryIncome(m_playerCountryId);
                cs.nationalValue = countryNationalValue(m_playerCountryId);
                cs.population    = countryPopulation(m_playerCountryId);
                for (int k = (int)h.size(); k < 6; ++k) {
                    auto v = cs;
                    v.total          *= 0.80f + 0.04f * k;
                    v.expenses       *= 0.90f + 0.02f * k;
                    v.net             = v.total - v.expenses;
                    v.nationalValue  *= 0.70f + 0.06f * k;
                    h.push_back(v);
                }
            }
        } else if (name == "research" || name == "research-portrait") {
            m_activeSidebarTab = 4;
            m_inResearch = true;
            // The phone canvas, where the cards cannot sit beside the economy
            // slider and drop to a row of their own. Photographed because the
            // alternative -- the fit loop skipping all three -- puts the whole
            // research system out of reach with nothing on screen saying so.
            if (name == "research-portrait") SetWindowSize(402, 874);
            // THREE LIVE CARDS, so the shot covers the controls and not three
            // locked placeholders. Whether this country really earns three
            // groups depends on the save; the panel is what is being
            // photographed, so the cards are put in the state they are drawn in.
            for (int g = 0; g < RESEARCH_GROUPS_MAX; ++g) {
                auto& grp = m_researchGroups[g];
                grp.sharePct = (g == 2) ? 34 : 33;
                grp.autoAdvance = (g == 1);
                for (size_t i = 0; i < m_researchNodes.size(); ++i) {
                    const auto& n = m_researchNodes[i];
                    if (n.researched || n.inProgress) continue;
                    if (!isNodeAvailableFor(n, m_playerCountryId)) continue;
                    bool taken = false;
                    for (int k = 0; k < g; ++k) taken |= (m_researchGroups[k].activeNode == (int)i);
                    if (taken) continue;
                    grp.activeNode = (int)i;
                    m_researchNodes[i].inProgress = true;
                    m_researchNodes[i].invested = m_researchNodes[i].cost / (g + 3);
                    break;
                }
            }
        } else if (name == "intro-markup") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            // Unconditionally: a shot earlier in the tour leaves the
            // tutorial dialogue open, and "if not already open" then quietly
            // photographs THAT script instead of this one.
            beginDialogue("intro");
            m_dialog.jumpTo(2);          // "never ran a country before?"
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "feedback" || name == "feedback-diag") {
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_paused = false;
            // NOT opened here. This runs after endFrame(), so a form opened now
            // has never had a frame drawn behind it and would photograph on
            // black -- which is not what a player sees. Opened at frame 20
            // below, once the world has drawn and been captured.
            m_feedbackKind = feedback::Kind::Bug;
            m_feedbackCategory = feedback::Category::Scripting;
            m_feedbackTitle = "Districts panel draws over the minimap";
            m_feedbackBody = "At 1280x720 the districts list overlaps the minimap\n"
                             "in the bottom right. It is fine at 1600x900.";
            m_feedbackAttach = true;
            m_feedbackPreview = (name == "feedback-diag");
            m_feedbackPreviewScroll = 0;
        } else if (name == "mail-group") {
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_config.llmEnabled  = true;
            m_config.llmEndpoint = "http://127.0.0.1:11434/v1";
            m_config.llmModel    = "llama3.1:8b";
            m_config.mailPolicy  = (int)mail::Policy::Everyone;
            m_llmAvailable = true;
            m_mail.clear();
            m_mailGroups.clear();
            std::vector<int> picks;
            for (const auto& [cid2, c2] : m_countries.getAll()) {
                (void)c2;
                if (cid2 > 0 && cid2 != m_playerCountryId && cid2 < REBEL_CID_MIN) {
                    picks.push_back(cid2);
                    if (picks.size() >= 3) break;
                }
            }
            const int gid = createMailGroup(m_playerCountryId, "The Entente", picks);
            mailbox(m_playerCountryId).writeToGroup(m_playerCountryId, gid,
                "Shall we settle the Balkan question together?", m_turnNumber);
            mailbox(m_playerCountryId).deliver(m_turnNumber);
            // Delivered into the members' boxes the way a turn would. NOT
            // runAdvisors(): that opens network requests, and a screenshot tour
            // that waits on a language model is a tour that hangs on a machine
            // with no runner.
            deliverMail();
            openMail();
            m_mailGroupThread = gid;
            m_mailThread = 0;
        } else if (name == "mail-pick" || name == "mail-caret") {
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_config.llmEnabled  = true;
            m_config.llmEndpoint = "http://127.0.0.1:11434/v1";
            m_config.llmModel    = "llama3.1:8b";
            m_config.mailPolicy  = (int)mail::Policy::Everyone;
            m_llmAvailable = true;
            m_mail.clear();
            mailbox(m_playerCountryId);
            openMail();
            if (name == "mail-pick") {
                m_mailPicking = true;
                m_mailPickerQuery = "ge";      // a filter with something to show
            } else {
                // The caret must sit at the END of the typed line, not at the
                // start of the line below it.
                m_mailPicking = false;
                m_mailThread = 0;
                for (const auto& [cid, c] : m_countries.getAll()) {
                    (void)c;
                    if (cid > 0 && cid != m_playerCountryId && cid < REBEL_CID_MIN) {
                        m_mailThread = cid; break;
                    }
                }
                // A SHORT pending letter: the case where the footer and the
                // edit/discard controls used to be drawn on top of each other.
                mailbox(m_playerCountryId).write(m_playerCountryId, m_mailThread,
                                                 "hello???", m_turnNumber);
                m_mailDraft.clear();
                m_mailComposeFocus = true;
            }
        } else if (name == "mail-after-setup") {
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_config.llmEnabled  = true;
            m_config.llmEndpoint = "http://127.0.0.1:11434/v1";
            m_config.llmModel    = "llama3.1:8b";
            m_config.mailPolicy  = (int)mail::Policy::Everyone;
            m_llmAvailable = true;
            mailbox(m_playerCountryId);          // a box to land in
            openLlmSetup();                      // 1. the setup, from settings
            closeMail();                         // 2. Close
            openMail();                          // 3. press Mail
        } else if (name == "mail-button") {
            // Exactly the state a player is in after pulling a model: enabled,
            // a real endpoint, a real model name, and the checkbox untouched
            // since. The SIDEBAR is the subject, so every panel must be shut --
            // an earlier shot leaves Mail open, and this one then photographed
            // that instead, byte-identical to the shot before it.
            m_mailOpen = false;
            m_mailSettingsOpen = false;
            m_hostReportsOpen = false;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_config.llmEnabled  = true;
            m_config.llmEndpoint = "http://127.0.0.1:11434/v1";
            m_config.llmModel    = "llama3.1:8b";
            m_config.mailPolicy  = (int)mail::Policy::Everyone;
            m_config.llmModel    = "llama3.1:8b";
        } else if (name == "llm-setup") {
            // DELIBERATELY LEAVES m_llmAvailable false and llmEnabled off.
            // Going through openLlmSetup() is the whole point: openMail()
            // refuses in this state, and an earlier version of this row called
            // it and silently rendered nothing.
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_mail.clear();
            // Ticked, but nothing installed and no endpoint: the state a player
            // is in the moment they go looking for the installer. The install
            // button lives behind this checkbox, so an unticked shot would
            // photograph the one screen that does NOT answer "where do I
            // install it".
            m_config.llmEnabled = true;
            // NOT cleared here any more. The endpoint and model come from the
            // real loaded config, so this shot also proves the legacy-default
            // migration and the install-implies-address fill, rather than
            // photographing a state the harness manufactured.
            // Players-only in a single-player game: the combination that
            // produces no Mail button at all and used to say nothing about it.
            m_config.mailPolicy = (int)mail::Policy::PlayersOnly;
            m_config.llmEndpoint = "http://127.0.0.1:11434/v1";
            m_config.llmModel    = "llama3.1:8b";
            openLlmSetup();
        } else if (name == "mail" || name == "mail-list" ||
                   name == "mail-settings" || name == "mail-report") {
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_llmAvailable = true;            // so the button and a bot exist
            m_config.mailPolicy = (int)mail::Policy::Everyone;
            m_mail.clear();
            {
                // A conversation worth photographing: something sent, an answer
                // from a machine correspondent, and one still on the desk.
                mail::Box& mine = mailbox(m_playerCountryId);
                const int other = (m_playerCountryId == 5) ? 1 : 5;
                mine.write(m_playerCountryId, other,
                           "Your fleet movements in the Channel are noted. Are we to "
                           "understand these as exercises?", m_turnNumber - 2);
                mine.deliver(m_turnNumber - 1);
                mail::Message reply;
                reply.id = 9001;
                reply.fromCountry = other;
                reply.toCountry = m_playerCountryId;
                reply.body = "Exercises, nothing more. We would sooner discuss the "
                             "tariff question, which troubles us far more than your "
                             "coastline does.";
                reply.writtenTurn = m_turnNumber - 1;
                reply.deliverTurn = m_turnNumber;
                reply.status = mail::Status::Delivered;
                reply.author = mail::Author::Bot;
                mine.receive(reply);
                mine.write(m_playerCountryId, other,
                           "Then let us talk tariffs. I will send terms next turn.",
                           m_turnNumber);
                m_mailThread = (name == "mail-list") ? 0 : other;
            }
            m_mailOpen = true;
            m_mailScroll = m_mailListScroll = 0;
            m_mailSettingsOpen = (name == "mail-settings");
            if (name == "mail-settings") m_config.llmEnabled = true;
            if (name == "mail-report") {
                // Photographed on the advisor's letter, which is the one a
                // player would actually be reporting.
                m_mailSettingsOpen = false;
                m_reportOpen = true;
                m_reportMessageId = 9001;
                m_reportCountry = m_mailThread;
                m_reportReason = 1;
                m_reportNote = "They kept at it after being asked to stop.";
                m_reportWithContext = true;
            }
        } else if (name == "admin-announce") {
            // The board's editing view, stood up the same way the reports rows
            // are: the real screen asks the account service, and a screenshot
            // run has no account. What is being photographed is the SCREEN.
            m_currentScreen = SCREEN_MENU;
            m_devReportsOpen = true;
            m_adminTab = AdminTab::Announcements;
            m_adminAnnouncements.clear();
            odnews::Item live;
            live.id = "tourney-1"; live.title = "Autumn Tournament";
            m_adminAnnouncements.push_back(live);
            odnews::Item down;
            down.id = "patch-112"; down.title = "1.1.2a is out";
            m_adminAnnouncements.push_back(down);
            m_adminAnnHidden = {false, true};
            m_annId = "tourney-2";
            m_annTitle = "Winter Tournament";
            m_annBody = "**Thirty-two seats**, and a {accent}new map{/accent}.";
            m_annBtnAction = 1;
            m_annBtnLabel = "Join the lobby";
            m_annBtnParam = "ODT-2K7X";
            m_annTimeStyle = 2;
            m_annEventIn = "3d 6h";
            // FOCUS THE BODY, so the caret is in the picture.
            //
            // Without this the shot photographed the screen with no field
            // focused and therefore no caret -- so when the caret came out at
            // the left margin one line BELOW the text, this shot looked
            // exactly the same as it always had. The same bug had already been
            // found and fixed once in the mail composer, which does have a
            // caret shot ("mail-caret"); this screen did not, and that is how
            // it survived here. Both fields now draw through drawFieldText.
            m_adminField = 2;
        } else if (name == "dev-reports" || name == "dev-lookup") {
            // Rows stood up directly: the real screen fetches them from the
            // account service, which a screenshot run has no account for.
            m_currentScreen = SCREEN_MENU;
            m_devReports.clear();
            DevReport a;
            a.id = "r1"; a.accused = "Troublemaker"; a.reporter = "Kaiserin";
            a.reason = "harassment"; a.server = "Vlad's evening game";
            a.note = "They kept at it after being asked to stop.";
            a.message = "you are worthless and should quit";
            a.context = {"I would rather not discuss the border tonight.",
                         "You never want to discuss anything.",
                         "That is not fair. We spoke about it last turn.",
                         "And you lied about it last turn.",
                         "I did not lie. My fleet moved for the exercises I announced.",
                         "Nobody believes that.",
                         "Please stop.",
                         "Or what? You will write me another letter?"};
            a.status = "open";
            m_devReports.push_back(a);
            DevReport b;
            b.id = "r2"; b.accused = "Someone"; b.reporter = "Anna";
            b.reason = "spam"; b.message = "join my server join my server join my";
            b.status = "actioned"; b.outcome = "timeout 7d";
            m_devReports.push_back(b);
            m_devReportsOpen = true;
            m_devReportSelected = 0;
            if (name == "dev-lookup") {
                m_devTab = ReportTab::Lookup;
                m_devReportSelected = -1;
                m_devLookupText = "TestTroublemaker";
                DevProfile p;
                p.valid = true;
                p.id = "acct-test-troublemaker";
                p.nickname = "TestTroublemaker";
                p.linkedCount = 1;
                p.banned = true;
                p.bannedUntil = (long long)time(nullptr) + 36 * 3600;
                p.banReason = "Conduct towards other players.";
                p.against = { m_devReports[0] };
                DevReport filed = m_devReports[1];
                filed.reason = "spam";
                p.filed = { filed };
                m_devProfile = p;
            }
        } else if (name == "rating") {
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_feedbackOpen = false;
            m_ratingPromptOpen = true;
        } else if (name == "turn-locked") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            m_tutorialMode = true;
            m_tutorialTurnUnlocked = false;
            beginDialogue("tutorial");
            m_dialog.jumpTo(1);
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "tutorial-waiting") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;   // so open:economy is FALSE
            m_activeViewTab = 0;
            beginDialogue("tutorial");
            m_dialog.jumpTo(8);          // "open the economy" -- waits for the tab
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "tutorial-keys") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            beginDialogue("tutorial");
            m_dialog.jumpTo(9);          // artillery and the ship orders
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "comms-arrive") {
            // Straight from beginDialogue, which is what tunes a speaker in.
            if (m_dialogOpen) endDialogue();
            m_comms.tuneOut();
            m_comms2.tuneOut();
            for (int i = 0; i < 200; ++i) { m_comms.update(0.016f); m_comms2.update(0.016f); }
            beginDialogue("tutorial");
        } else if (name == "comms-leave") {
            // And the way one leaves: the same call act=tune_out makes.
            if (!m_dialogOpen) beginDialogue("tutorial");
            for (int i = 0; i < 120; ++i) { m_comms.update(0.016f); m_comms2.update(0.016f); }
            commsHangUp();
        } else if (name == "outro-live") {
            // THE HANDOVER, exactly as play performs it -- ON A REAL WORLD.
            //
            // The first version of this shot never loaded one, set the screen
            // to PLAYING by hand and then called update(): it crashed on a
            // renderer that had never existed, which looks exactly like the
            // reported crash and proves nothing about it. So the world is
            // loaded here the way the tutorial button loads it, and the
            // lesson's last page is allowed to hand over on its own.
            m_tutorialMode = true;
            startNewGameWithName(m_dataDir + "STDmaps/tutorial.odmap", "OutroShot");
            m_loadingShouldCreateSave = false;
            m_quickStartPending = true;
            m_forcedStartIso = "ASH";
            while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE) {
                if (WindowShouldClose()) return false;
                updateLoading();
            }
            hideLoadingScreen();
            m_currentScreen = SCREEN_PLAYING;
            m_activeViewTab = 0;
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            if (m_dialogOpen) endDialogue();
            m_tutorialTurnUnlocked = true;

            beginDialogue("tutorial");
            m_dialog.jumpTo(m_dialog.pageCount() - 1);   // act=then:outro
            updateDialogue(1.0f / 60.0f);                // the page change runs it
            endDialogue();                               // hands to the outro
            update(1.0f / 60.0f);                        // first full frame of it
            m_dialog.jumpTo(2);                          // Pr1nted asks
            // Let him finish asking: the box only takes an answer once the
            // page has finished typing itself out, so a single frame here
            // means commitChoice does nothing and the shot proves nothing.
            for (int i = 0; i < 600 && !m_dialog.awaitingChoice(); ++i)
                updateDialogue(1.0f / 60.0f);

            // AND TAKE THE ANSWER THAT CRASHED.
            //
            // "Go back down and cover something specific" is world:specifics:
            // it unloads the world and starts loading another one, from inside
            // updateDialogue, from inside update() -- and everything below
            // that call is the playing-screen update, which then ran against a
            // renderer that had just been deleted. That is the reported crash,
            // and this is the frame it happened on.
            m_dialog.commitChoice();
            update(1.0f / 60.0f);

            // Then let the world it asked for come up, exactly as run() does.
            while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE) {
                if (WindowShouldClose()) return false;
                updateLoading();
            }
            hideLoadingScreen();
            // The world must actually be back. Forcing SCREEN_PLAYING with no
            // renderer is how the first version of this shot manufactured a
            // crash of its own and sent the hunt after the wrong bug.
            if (!m_renderer) {
                fprintf(stderr, "[SHOT] outro-live: the world never came back\n");
                return false;
            }
            m_currentScreen = SCREEN_PLAYING;
            for (int i = 0; i < 4; ++i) update(1.0f / 60.0f);
        } else if (name == "outro") {
            m_currentScreen = SCREEN_MENU;
            m_inSettings = false;
            beginDialogue("outro");
            m_dialog.jumpTo(2);          // Pr1nted asks
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "tutorial-stop") {
            // The button only exists during a tutorial, so the shot has to be
            // in one. Not startTutorial: that would load the tutorial world
            // out from under the tour. The pause and the settings are set
            // AFTER the reset above, which is what clears them for everyone
            // else.
            m_tutorialMode = true;
            m_paused = true;
            m_inSettings = true;
            m_settingsTab = 0;
            m_settingsScroll = 0;
        } else if (name.rfind("topic-", 0) == 0) {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            beginDialogue("tut_" + name.substr(6));
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "diplomacy") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 4;         // relations, which the page asks for
            beginDialogue("tut_diplomacy");
            m_dialog.jumpTo(6);          // "all of it is greyed"
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "specifics") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            beginDialogue("specifics");
            // OD_SHOT_DIALOG=<script>[:page] photographs another script here
            // (e.g. tut_fog:4) without a step of its own.
            if (const char* d = std::getenv("OD_SHOT_DIALOG")) {
                const std::string spec = d;
                const size_t colon = spec.find(':');
                beginDialogue(spec.substr(0, colon));
                if (colon != std::string::npos) m_dialog.jumpTo(std::atoi(spec.c_str() + colon + 1));
            }
            m_dialogPage = m_dialog.pageIndex();
            // The box grows per option, so the shot is also the check that
            // five of them still fit under the question.
        } else if (name == "pointer-resized") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            SetWindowSize(1280, 720);
            beginDialogue("tutorial_pointer");
            m_dialog.jumpTo(0);          // the ringed, gated economy tab
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "pointer-rect" || name == "pointer-round" ||
                   name == "pointer-small" || name == "pointer-miss") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            beginDialogue("tutorial_pointer");
            m_dialog.jumpTo(name == "pointer-rect"  ? 0
                          : name == "pointer-round" ? 1
                          : name == "pointer-small" ? 2 : 6);
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "intro-two") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            beginDialogue("intro");
            m_dialog.jumpTo(5);          // Pr1nted, before Mia answers
            commsSpeaker("Pr1nted");
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "intro-choice") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            beginDialogue("intro");
            m_dialog.jumpTo(11);         // "tell us now," + the two options
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "tutorial-unknown") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            beginDialogue("markup_demo");
            m_dialog.jumpTo(6);          // the Cryptographer's intercept
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "tutorial-swap") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            beginDialogue("markup_demo");
            m_dialog.jumpTo(4);          // the Signals Officer's page
            if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
            m_dialogPage = m_dialog.pageIndex();
        } else if (name == "tutorial") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            beginDialogue("tutorial");
        } else if (name == "campaign" || name == "campaign-classic" || name == "campaign-end") {
            applyMenuTheme(name == "campaign" ? std::string("New Age") : std::string(odmenu::kClassic));
            m_popupQueue.clear();
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            if (m_dialogOpen) endDialogue();
            resetCampaignState();
            m_scriptObjectives.push_back({"prepare", "Mobilise before the border opens", 1});
            m_scriptObjectives.push_back({"hold", "Hold the capital for six turns", 0});
            m_scriptObjectives.push_back({"talks", "Keep the talks from collapsing", 2});
            m_scriptMeters.push_back({"aid", "Foreign aid", 62, 100});
            m_scriptMeters.push_back({"morale", "Morale", 21, 100});
            if (name == "campaign-end") {
                scriptEndCampaign(true, T("The capital held. The invasion has failed, and the "
                                          "border is where it was."));
            } else {
                // Through the real path: a map's cast and dialogue, out of
                // the archive's bytes, played by beginMapDialogue.
                m_odmJsonData["comms/cast.json"] =
                    R"({"characters": {"Envoy": {"display": "The Envoy", "role": "Opposing delegation", "faceless": true}}})";
                m_odmJsonData["dialog/en/shot_talks.oddlg"] =
                    "@Envoy\nOur terms have not changed. The east, and your neutrality.\n"
                    "> Refuse -> refuse\n> Give up the east -> cede\n> Promise neutrality -> neutral\n";
                beginMapDialogue("shot_talks");
            }
        } else if (name == "news" || name == "news-ai" || name == "news-classic") {
            applyMenuTheme(name == "news-classic" ? std::string(odmenu::kClassic) : std::string("New Age"));
            m_popupQueue.clear();
            NewsStory story;
            story.masthead = T("The Daily Doctrine");
            const int me = m_playerCountryId;
            const std::string meName = newsName(me);
            // A real place on this map: the player's most populous province
            // that borders another country, and that country.
            int pid = 0, other = 0;
            long long best = -1;
            for (const auto& [id, pr] : m_provinces.getAllProvinces()) {
                if (pr.countryId != me) continue;
                auto nb = m_provinceNeighbors.find(id);
                if (nb == m_provinceNeighbors.end()) continue;
                for (int q : nb->second) {
                    const Province* o = m_provinces.getProvinceById(q);
                    if (!o || o->countryId == me || o->countryId <= 0 || o->countryId == UNC_CID || o->countryId == BLC_CID) continue;
                    auto pop = m_provincePopulations.find(id);
                    const long long n = pop == m_provincePopulations.end() ? 0 : pop->second;
                    if (n > best) { best = n; pid = id; other = o->countryId; }
                    break;
                }
            }
            const Province* pr = m_provinces.getProvinceById(pid);
            const std::string place = pr && !pr->name.empty() ? od::i18n::properName(pr->name) : std::string(TextFormat(T("province %d"), pid));
            const std::string them = newsName(other);
            story.pid = pid;
            story.place = place + ", " + meName;
            if (name != "news-ai" && pid && other) {
                // The real desk, on a real change: the ledger is told the
                // province used to be the neighbour's, and the desk finds out.
                m_newsForce = true;
                newsSnapshot(m_newsLedger);
                m_newsLedger.owner[pid] = other;
                m_newsLedger.provinces[me]--;
                m_newsLedger.provinces[other]++;
                newsAfterTurn();
                m_newsForce = false;
            } else if (name == "news-ai") {
                // What a model's edition looks like; the words are this file's.
                story.ai = true;
                story.headline = TextFormat("%s Ministry of Maps Admits It Has Been Holding Them Upside Down", meName.c_str());
                story.body = "Officials say the error explains several recent campaigns. "
                             "The army has been asked to turn around.";
                story.fact = TextFormat(T("The two armies face each other across the border at %s."), place.c_str());
            } else {
                story.headline = TextFormat(T("%s and %s are at war"), meName.c_str(), them.c_str());
                story.body = T("Both governments insist the other one started it. Historians have been asked to settle the matter in about two hundred years.");
                story.fact = TextFormat(T("The two armies face each other across the border at %s."), place.c_str());
            }
            if (m_popupQueue.empty()) {
                const bool was = m_config.breakingNews;
                m_config.breakingNews = true;
                pushNewsStory(story);
                m_config.breakingNews = was;
            }
        } else if (name == "docs" || name == "docs-classic") {
            m_popupQueue.clear();
            applyMenuTheme(name == "docs-classic" ? std::string(odmenu::kClassic) : std::string("New Age"));
            openDocs();
            m_docIndex = name == "docs" ? 6 : 0;   // the AI pledge; the README
        } else if (name == "exile-popup" || name == "exile" || name == "exile-classic") {
            m_popupQueue.clear();
            m_currentScreen = SCREEN_PLAYING;
            m_paused = false;
            m_inSettings = false;
            applyMenuTheme(name == "exile-classic" ? std::string(odmenu::kClassic) : std::string("New Age"));
            const int me = m_playerCountryId;
            if (!m_exiles.count(me)) {
                // The player's whole country taken by its largest neighbour,
                // the way the exile seed occupies one in training.
                m_exileWorld = true;
                exileSnapshotHomes();
                const std::vector<int> home = exileHomeland(me);
                std::map<int, int> nb;
                for (int pid : home)
                    if (auto nIt = m_provinceNeighbors.find(pid); nIt != m_provinceNeighbors.end())
                        for (int nid : nIt->second)
                            if (const Province* np = m_provinces.getProvinceById(nid);
                                np && np->countryId != me && np->countryId > 0 && np->countryId < REBEL_CID_MIN &&
                                np->countryId != UNC_CID && np->countryId != BLC_CID)
                                nb[np->countryId] = (int)provincesOf(np->countryId).size();
                int occ = 0;
                for (const auto& [cid, n] : nb) if (!occ || n > nb[occ]) occ = cid;
                if (occ > 0 && !home.empty()) {
                    for (int pid : home) {
                        transferProvinceOwnership(pid, me, occ);
                        m_provinceOccupationAnger[pid] = OCCUPATION_SHOCK;
                        m_conqueredProvincePrevOwner[pid] = me;
                    }
                    // One province stirred to the edge, so Rise is offered.
                    m_provinceOccupationAnger[home.front()] = MINORITY_DRIFT_LIMIT;
                    generatePoliticalTexture();
                    computeCountryLabels();
                    beginExile(me);
                    if (auto it = m_exiles.find(me); it != m_exiles.end()) it->second.standing = 42;
                    if (m_renderer) m_renderer->setSelectedProvince(home.front());
                }
            }
            if (name != "exile-popup") m_popupQueue.clear();
        } else if (name == "comms") {
            m_activeSidebarTab = 0;
            m_inResearch = m_inEconomy = m_inPolitics = false;
            m_activeViewTab = 0;
            if (!m_commsOpen) toggleComms();
        }
    }

    // A shot that needs something to happen PARTWAY through its settle. The
    // two-speaker window is the case: driving both page changes in frame 0
    // tests a sequence the game never performs, because in play there are
    // seconds of frames between one person speaking and the next.
    if (std::string(shot.name) == "pointer-resized" && m_shotFrame == 120) {
        // Resize AGAIN part-way through, so the capture is of a window that
        // has just moved rather than one that settled minutes ago.
        SetWindowSize(1500, 820);
    }
    if ((std::string(shot.name) == "feedback" || std::string(shot.name) == "feedback-diag") &&
        m_shotFrame == 20) {
        // Now: the world is on screen and endFrame has a picture of it.
        // Set directly rather than through openFeedbackForm(), which refuses
        // when the build has no reporting endpoint -- the shot is of the form,
        // not of the refusal.
        m_feedbackOpen = true;
        m_feedbackSwallowClick = true;
        m_feedbackDiag = feedbackDiagnostics();
    }
    if (std::string(shot.name) == "intro-two" && m_shotFrame == 90) {
        m_dialog.jumpTo(6);          // Mia answers; both are now on the link
        if (const dlg::Page* pg = m_dialog.currentPage()) commsSpeaker(pg->speaker);
        m_dialogPage = m_dialog.pageIndex();
    }

    // ── settle, then capture ──
    if (++m_shotFrame < shot.settleFrames) return true;


    // An ABSOLUTE path, always. raylib 6 writes a relative name under its own
    // base path, and that is not the same directory on every backend: the
    // working directory on GLFW, but the executable's directory on SDL
    // (SDL_GetBasePath). (5.5 was worse: it kept only the file name and wrote
    // it into the working directory whatever it was handed.) An absolute path
    // is written where it says on all of them.
    std::error_code ec;
    const std::string path =
        std::filesystem::absolute(m_shotDir + "/" + shot.name + ".png", ec).string();
    // Captured by the NEXT endFrame, before its swap -- see m_frameCapturePath.
    // This tick runs after the swap, when the back buffer is undefined.
    if (!m_shotAsked) {
        m_frameCapturePath = path;
        m_shotAsked = true;
        return true;
    }
    if (!m_frameCapturePath.empty()) return true;   // that frame has not ended yet
    m_shotAsked = false;
    if (ec || !FileExists(path.c_str())) {
        fprintf(stderr, "[SHOT] could not write %s\n", path.c_str());
        return false;
    }
    printf("[SHOT] %s\n", path.c_str());
    fflush(stdout);

    m_shotIndex++;
    m_shotFrame = 0;
    return m_shotIndex < SHOT_COUNT;
}
