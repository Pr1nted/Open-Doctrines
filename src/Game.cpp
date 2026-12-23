#include "GameUpdates.h"
#include "util/LoadLog.h"
#include "Palette.h"
#include "mods/ModProtected.h"
#include "mods/ModManager.h"
#include "DevLink.h"
#include "Game.h"
#include "menu/MenuRuntime.h"   // complete types for ~Game
#include "menu/MenuEditorState.h"
#include "Access.h"
#include "DateSystems.h"
#include "renderer/EffectPass.h"
#include "net/Socks5.h"
#include "net/TorClient.h"
#include "util/SoftwareGlRelaunch.h"
#if defined(__ANDROID__)
#include <android/log.h>
#endif
#include "TouchKeyboard.h"

#include "util/Async.h"
// The shaped-Devanagari pipeline. Not reached through Game.h like the rest of
// the language layer: it owns a font and an atlas of its own, and only this
// file starts it.
#include "i18n/Devanagari.h"
#include "i18n/ArabicShape.h"
#include "odseal.h"
#include "Game_Gdtl.h"
#include "OdFile.h"
#include "util/WebPersist.h"
#include "util/OsVersion.h"
#include "util/DesktopEntry.h"
#if defined(PLATFORM_ANDROID)
#include <unistd.h>          // ::chdir, in the Android branch of init() only
#endif
#include "WinFatalDialog.h"
#include "Audio.h"
#include "net/AccountClient.h"
#include "net/ServerBook.h"   // validCode, for the ?join= link
#include "net/HttpClient.h"   // netSetWaitHook: the frame drawn while a request waits
#include "SaveManager.h"
#include "Keybinds.h"
#include "ai/AISystem.h"
#include "ai/AITrace.h"
#include "renderer/FlagRenderer.h"
#include "miniz.h"
#include "miniz_zip.h"
#include "raymath.h"
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>

// Size the canvas BACKING STORE to device pixels (innerWidth x devicePixelRatio)
// while leaving its CSS box at layout pixels, so the page occupies the same
// space but the framebuffer behind it is dense. Returns the backing size, in
// device pixels, which is the screen size the game then lays out for. See the
// long note in Game::init().
//
// devicePixelRatio IS applied now, and that is the whole point: on a phone
// (dpr 2-3) a CSS-pixel backing store laid the UI out against ~390 logical
// pixels, so every panel and glyph was huge ("too zoomed in"), and the browser
// then upscaled that small buffer to the physical screen, so it was blurry too.
// The earlier worry -- that a denser backing store would make the pointer lie --
// does not hold: GLFW-emscripten delivers the cursor in device pixels and
// raylib's touch callback normalises taps to the screen size, so with screen ==
// backing store a click and a tap both land where the UI is drawn. This agrees
// with the raylib web resize callback (tools/patch_raylib_web_dpi.py), which
// does the same sizing for genuine resize events.
//
// dpr is clamped to [1, 2]: 1 keeps unchanged behaviour on ordinary displays,
// and 2 caps the backing store. A 3x phone panel at full density made the
// default framebuffer ~9x the CSS box, and on a 4 GB iPhone that extra GPU
// memory, on top of the map textures and the wasm heap, was enough to get the
// tab killed on map load. 2x is already past what the eye resolves on a map.
EM_JS(int, odFitCanvasJS, (), {
    var c = document.getElementById('canvas');
    if (!c) return 0;
    var dpr = window.devicePixelRatio || 1;
    if (dpr < 1) dpr = 1;
    if (dpr > 2) dpr = 2;
    var cssW = window.innerWidth | 0, cssH = window.innerHeight | 0;
    if (cssW < 1) cssW = 1;
    if (cssH < 1) cssH = 1;
    var w = (cssW * dpr + 0.5) | 0, h = (cssH * dpr + 0.5) | 0;
    if (c.width !== w || c.height !== h) { c.width = w; c.height = h; }
    // CSS box in explicit layout pixels, not 100vw/100vh: those are resolved
    // against the viewport and can disagree with innerWidth when a scrollbar
    // appears, which is one more way for the two boxes to drift apart.
    c.style.width = cssW + 'px';
    c.style.height = cssH + 'px';
    return (w << 16) | h;
});
#endif
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <algorithm>
#include <chrono>
#include <cstdarg>   // va_list, for the Windows GL trace-log interceptor
#include <cstdio>
#include <cstring>   // strstr, likewise
#include <sstream>
#include <string>
#include <unordered_set>
#ifdef _WIN32
#include <direct.h>
#endif
#include <sys/stat.h>
#include <ctime>
#include <random>
#include <thread>
#include <deque>
#ifdef _WIN32
// windows.h IS needed here -- samplePerformance() uses FILETIME,
// GetProcessTimes, GetCurrentProcess and ULARGE_INTEGER to measure CPU time --
// but it must not be included raw. NOGDI and NOUSER are what make it safe:
//
//   wingdi.h  declares a function named Rectangle, which collides with
//             raylib's Rectangle STRUCT -- "redefinition; different type
//             modifiers", on a file that is mostly Rectangles.
//   winuser.h defines DrawText as a MACRO expanding to DrawTextA, so every
//             raylib DrawText() call became a call to a GDI text routine:
//             "cannot convert argument 1 from 'const char *' to 'HDC'".
//   NOMINMAX  stops min/max becoming macros and breaking std::min.
//
// Everything this file wants (FILETIME, the process-time calls) lives in the
// kernel32 headers, which NOGDI/NOUSER do not touch. Deleting the include
// instead was the wrong fix and broke the Windows build a different way.
#define NOGDI
#define NOUSER
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <sys/resource.h>
#endif
#if defined(OD_DESKTOP_SDL) && !defined(OD_SDL2)
// SDL_InitSubSystem and SDL_GetError, ahead of InitWindow (see Game::init).
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_hints.h>
#endif
#include "GameInternals.h"
#include "FontValidate.h"
// odEnsureAsset(): the full font is fetched, not preloaded. See reloadFonts().
#include "util/WebAssets.h"
#include "Usage.h"

std::string formatPop(long long pop) {
    struct Step { long long div; const char* suffix; };
    // A conquer-the-world save reached 9.4e20 people in one ethnic group, which
    // printed as "942814789632.0M" because the panel ladder stopped at M. long
    // long tops out near 9.2e18, so q (1e18) is the last rung that can ever be
    // reached; past that the number itself would overflow before the label did.
    static const Step steps[] = {{1000000000000000000LL, "q"}, {1000000000000000LL, "p"},
                                 {1000000000000LL, "t"}, {1000000000, "b"},
                                 {1000000, "m"}, {1000, "k"}};
    for (auto& s : steps) {
        if (pop >= s.div) {
            double val = (double)pop / s.div;
            if (val == (long long)val) return std::to_string((long long)val) + s.suffix;
            char buf[32]; snprintf(buf, sizeof(buf), "%.1f%s", val, s.suffix); return buf;
        }
    }
    return std::to_string(pop);
}

// Garrison strength, which is stored in men but shown a hundred to the number.
// Truncating that division reported every unit under 100 men as "0 soldiers" --
// and combat deliberately manufactures those: a beaten attacker leaves at least
// one survivor behind (processMoveOrders), and a bombarded garrison is whatever
// the shelling left of it. A unit that is standing there has to read as
// something, so anything that rounds away is "<1" rather than nothing.
std::string formatTroops(long long men) {
    if (men <= 0) return "0";
    long long shown = men / 100;
    return shown > 0 ? formatPop(shown) : "<1";
}

// Report sits above Quit rather than below it: Quit stays last, where every
// player already expects the way out to be.
//
// TIMELAPSE IS HERE BECAUSE NOBODY WAS FINDING IT. The export existed, and was
// reachable only from a per-save gear dialog inside the save browser -- five
// steps from anywhere, and none of them on the path a player actually walks.
// The GIF is the most shareable thing this project makes, and it was being
// made almost never. This puts it where somebody who has just played a game
// will see it, which is the only place it was ever going to be used from.
const char* MENU_ITEMS[] = {"Continue", "Settings", "Save", "Timelapse",
                            "Achievements", "Report a problem", "Quit to Menu"};
const int MENU_COUNT = 7;
// .odstate is on every build, not just the web one. The browser is where it is
// indispensable -- data/ there is an Emscripten MEMFS that dies with the tab --
// but "put my whole setup on a stick and carry it to another machine" is not a
// web-only wish, and a menu that differs per platform is one more thing for a
// player to be told about. See OdState.h.
// Quick Start is first because it is the only item a first-time player should
// have to read. Everything below it assumes you already know what the game is;
// it answers the scenario and country questions itself and starts a turn. See
// Game::startQuickStart.
// "Reports" is LAST and conditional: it exists only for an account carrying the
// developer badge, and mainMenuCount() simply stops counting before it for
// everybody else. Last rather than somewhere sensible precisely so hiding it is
// a subtraction and cannot renumber anything above it.
const char* MAIN_MENU_ITEMS[] = {"Quick Start", "Play Singleplayer", "Campaigns", "Play Multiplayer", "Looking for a Game", "Map Editor", "Mod Menu", "Community", "Account", "Credits", "Pledges & Information", "Save .odstate", "Load .odstate", "Admin"};
const int MAIN_MENU_COUNT = 14;
const char* SINGLEPLAYER_ITEMS[] = {"New World", "Load World"};
const int SINGLEPLAYER_COUNT = 2;

// Game version: major.minor.patch + state (a=alpha, b=beta, r=release, s=snapshot).
//
// Injected by CMake from the ./VERSION file, which tools/release.py bumps. Do
// not hardcode it here: the displayed version and the packaged version must be
// the same string, and they were not while this was a separate literal.
#ifndef OD_VERSION_STRING
#define OD_VERSION_STRING "0.0.0-dev"   // building without CMake, e.g. a stray IDE target
#endif
const char* GAME_VERSION = OD_VERSION_STRING;

const char* TAB_NAMES[] = {"Display", "Controls", "Audio", "Keybinds", "Advanced", "Experimental", "Language", "Accessibility"};
const int TAB_COUNT = 8;

const int RESOLUTIONS[][2] = {{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}, {2560, 1440}};
const int RES_COUNT = 5;

// The resource limiter deliberately does NOT live here. It is a control you
// want while something is running -- watching the CPU graph react as you drag
// it -- not a preference you set once in a menu. F10 / Ctrl+L opens it in
// place, in game and in the trainer alike.
// UI Scale is APPENDED rather than slotted next to Max Zoom where it belongs
// by subject. The rows are addressed by index in fourteen places -- the
// resolution row draws wider, the FPS row cycles, the accent row opens a
// picker -- and every one of those is a bare `i == 5`. Inserting in the
// middle moves all of them. "Back" is found by label, so the end is free.
const Setting DISPLAY_ITEMS[] = {{"Fullscreen", false, -1}, {"Show Actual Flags", false, -1}, {"Debug Mode", false, -1}, {"Max Zoom", true, -1}, {"Resolution", false, -1}, {"FPS", false, -1}, {"Accent Color", false, -1}, {"AI Difficulty", false, -1}, {"UI Scale", false, -1}, {"Colourblind Colours", false, -1}, {"Font", true, -1}, {"Mod Screen Effects", true, -1}, {"Date System", true, -1}, {"Breaking News", true, -1}, {"Back", false, -1}};
const int DISPLAY_COUNT = 15;

const char* AI_DIFFICULTY_NAMES[] = {"Easy", "Normal", "Hard", "Insane"};

// The colour-blind palettes, in the order the settings row cycles them and
// the order they are stored in the config. Named for the condition rather
// than "Mode 1", because a player who needs one knows which they have.
const char* COLOURBLIND_NAMES[] = {"Off", "Deuteranopia (red-green)",
                                   "Protanopia (red-green)", "Tritanopia (blue-yellow)"};
const int COLOURBLIND_COUNT = 4;
const int AI_DIFFICULTY_COUNT = 4;

const int ACCENT_PRESETS[] = {
    0xFFD700, // Gold
    0x0096FF, // Blue
    0x00FF64, // Green
    0xFF3232, // Red
    0xC832FF, // Purple
    0xFF9600, // Orange
    0xFF6496, // Pink
    0x64FFFF, // Cyan
    0xFFFFFF, // White
    0xC8C8C8, // Silver
};
const int ACCENT_PRESETS_COUNT = 10;
const Setting CONTROLS_ITEMS[] = {{"Fly Speed", true, -1}, {"Order Input", false, -1}, {"Back", false, -1}};
const int CONTROLS_COUNT = 3;
// isValue stays false on the volume rows even though they hold numbers. That
// flag routes a click into the type-a-number editor, which is right for Max
// Zoom and wrong here: a volume is dragged or nudged, never typed. The two
// settings screens special-case these rows via isVolumeSetting() instead.
const Setting AUDIO_ITEMS[] = {
    {"Master Volume", false, -1},
    {"Music Volume", false, -1},
    {"Sound Effects", false, -1},
    {"Now Playing Toast", false, -1},
    {"Map Atmosphere", false, -1},
    {"Output Device", false, -1},
    {"Audio System", false, -1},
    {"Back", false, -1},
};
const int AUDIO_COUNT = 8;

// Defaults live here rather than in Config so the reset button and a fresh
// config cannot drift apart.
const float VOLUME_DEFAULTS[] = {0.8f, 0.6f, 0.8f};

bool isVolumeSetting(int tab, int index) {
    return tab == AUDIO_TAB && index >= 0 && index < VOLUME_COUNT;
}

float* volumeSettingPtr(Config& cfg, int tab, int index) {
    if (!isVolumeSetting(tab, index)) return nullptr;
    switch (index) {
        case 0:  return &cfg.masterVolume;
        case 1:  return &cfg.musicVolume;
        default: return &cfg.sfxVolume;
    }
}

void applyVolumes(const Config& cfg) {
    Audio::get().setMasterVolume(cfg.masterVolume);
    Audio::get().setMusicVolume(cfg.musicVolume);
    Audio::get().setSfxVolume(cfg.sfxVolume);
    Audio::get().setMapAtmosphere(cfg.mapAtmosphere);
}

// Keybinds items — isValue=false; handled specially via m_waitingForKey
const Setting KEYBINDS_ITEMS[] = {
    {"-- Navigation --", false, -1},
    {ACTION_NAMES[0], false, 0},
    {ACTION_NAMES[1], false, 1},
    {ACTION_NAMES[2], false, 2},
    {ACTION_NAMES[3], false, 3},
    {ACTION_NAMES[4], false, 4},
    {"-- Selection --", false, -1},
    {ACTION_NAMES[5], false, 5},
    {"-- Combat --", false, -1},
    {ACTION_NAMES[6], false, 6},
    {ACTION_NAMES[15], false, 15},
    {"-- View Tabs --", false, -1},
    {ACTION_NAMES[7], false, 7},
    {ACTION_NAMES[8], false, 8},
    {ACTION_NAMES[9], false, 9},
    {ACTION_NAMES[10], false, 10},
    {ACTION_NAMES[11], false, 11},
    {ACTION_NAMES[12], false, 12},
    {ACTION_NAMES[13], false, 13},
    {ACTION_NAMES[14], false, 14},
    {"-- Navy --", false, -1},
    {ACTION_NAMES[16], false, 16},
    {ACTION_NAMES[17], false, 17},
    {ACTION_NAMES[18], false, 18},
    // The controller, which is READ-ONLY and says so by having no key to bind.
    // Its buttons are not rebindable because they are not bindings: the pad
    // presses the ACTION above, and whichever key that action carries moves with
    // it (see Gamepad.h). What this section answers is the question a player
    // with a pad in their hands actually has -- which button does what -- and
    // whether the game can see the pad at all, which until now nothing said.
    {"-- Controller --", false, -1},
    {"Controller", false, -1},
    {"Pointer", false, -1},
    {"Click, select", false, -1},
    {"Cancel, back", false, -1},
    {"Menus", false, -1},
    {"Zoom, scroll", false, -1},
    {"Army move (hold)", false, -1},
    {"Artillery wheel (hold)", false, -1},
    {"Ship move (hold)", false, -1},
    {"Ship artillery wheel (hold)", false, -1},
    {"Box select (hold)", false, -1},
    {"Back", false, -1},
};
const int KEYBINDS_COUNT = sizeof(KEYBINDS_ITEMS) / sizeof(KEYBINDS_ITEMS[0]);

const Setting ADVANCED_ITEMS[] = {
    {"Display FPS", false, -1},
    {"Display Zoom", false, -1},
    {"Console Window", false, -1},
    {"AI Debug", false, -1},
    // Off by default and left that way unless the player asks. It is the only
    // outbound request the game makes, and it goes to a URL a MOD AUTHOR
    // controls -- turning it on tells that author this player runs their mod.
    // Even on, the game only looks: it never downloads or installs anything.
    {"Check mods for updates", false, -1},
    // On by default. Asks the game's own release host about the game itself,
    // which is a different disclosure from the mod check above.
    {"Check for game updates", false, -1},
    // Playing in front of an audience. Hides invite codes, tunnel addresses,
    // the account id and the real name inside a file path, and forces censored
    // flags whatever "Show Actual Flags" says. See src/StreamSafe.h.
    {"Stream-safe mode", false, -1},
    // OFF, and off after every update. The one piece of usage reporting in the
    // game: one coarse duration per play session, nothing that identifies the
    // player or links two reports. See Config::usageReports and PRIVACY.md.
    {"Report how long I play", false, -1},
    // The stream's chat votes on this player's orders. A PREFERENCE: it needs a
    // country, so the game starts it when a game starts and stops it when the
    // game ends. Until this row existed there was no way to switch the feature
    // on at all -- startChatPlays() had no caller anywhere.
    {"Chat plays my country", false, -1},
    // isValue: this one is TYPED, not toggled. Without it the channel could
    // only be set by editing config.json by hand, which made the toggle above
    // useless to anybody who had not been told about the file.
    {"Chat channel", true, -1},
    {"Back", false, -1},
};
const int ADVANCED_COUNT = 11;

// Experimental: behaviour that changes how the game plays rather than how it
// looks. "AI Learning" moved here from Advanced and now defaults OFF — it runs
// reinforcement-learning updates on every AI decision during a normal session,
// which costs time. It writes a per-install ai/model.local.bin (seeded once
// from the shared model), NOT data/ai/model.bin, so a player's learning never
// mutates the shipped model self-play training is building. See the player-game
// AISystem construction in Game_TurnLogic.cpp.
const Setting EXPERIMENTAL_ITEMS[] = {
    {"AI Learning", false, -1},
    // Greater Diplomacy translation layer. Off by default: it writes maps for
    // a second game out of worlds built for this one, and what survives the
    // crossing depends on the map. Every use of it warns first.
    {"GDTL", false, -1},
    // The language-model correspondents, and -- the point of putting it HERE
    // -- the only route to installing the runner. It used to live behind the
    // Mail button, which appears only once a runner is already configured, so
    // a player with no module had no way in at all. A setup screen reachable
    // only after setup is finished is not a setup screen.
    {"AI Correspondents", false, -1},
    // Bots lean towards what their country actually did, where the map says so.
    // Experimental for two reasons: the AI's published rating is measured with
    // it off, and a scenario that replays its own history is a different game
    // from the balanced one. A map with no history.json shows this as having no
    // effect, because it has none.
    {"Historical AI", false, -1},
    // The goods economy: deposits produce consumer/machinery/fuel/munitions
    // goods that feed population and gate building, instead of industry emitting
    // money directly. Experimental because every price was tuned against the
    // money economy, so a goods world is a different balance -- and because its
    // UI and tutorial only mean anything once it is on.
    {"Goods Economy", false, -1},
    // Opt-in only, and only with Goods Economy on: each turn our surplus goods
    // flow to allies who are short, the same redistribution the AI already does.
    // Off by default so a human's goods never leave the country unasked.
    {"Trade Surplus with Allies", false, -1},
    // Free the province image after its texture is built -- the only thing that
    // lets a memory-starved phone browser hold a world. Borders, selection, the
    // claim tint and district overlay are all rebuilt from the compact id
    // lookup, so normal play is unchanged. Turn-rewind and the timelapse export
    // repaint from the full raster, so they rebuild it on demand (exact, from
    // the compact lookup; ProvinceMap::ensureFullImage) for the duration of that
    // one heavy operation and drop it again after. See Config::riskyRamOps.
    {"Risky RAM", false, -1},
    // Offers fog of war in the New World map popup. Behind a switch while it is
    // built phase by phase; see docs/design/fog-of-war-plan.md.
    {"Fog of War worlds", false, -1},
    {"Back", false, -1},
};
const int EXPERIMENTAL_COUNT = 9;

// THE LANGUAGE TAB HAS NO ROWS.
//
// Everything else on this screen is a list of Setting structs -- a label, a
// type and an action -- and a language is none of those: it is a flag, a name
// written in its own script, and a warning about who translated it. So the tab
// declares zero items, the row loop draws nothing, and drawLanguageList fills
// the space instead. The alternative was a second kind of row understood by
// every loop on this screen, for one tab.
const Setting LANGUAGE_ITEMS[] = {{"", false, -1}};
const int LANGUAGE_COUNT = 0;

// Settings -> Accessibility. Every row is a toggle, or (Text Size) a cycle, so
// one click does it: see Game::activateAccessibilityRow. ACCESSIBILITY.md
// describes each for players; src/Theme.h and src/Access.h say how.
const Setting ACCESSIBILITY_ITEMS[] = {
    {"High Contrast", false, -1}, {"Text Size", false, -1}, {"Reduce Motion", false, -1},
    {"Confirm Actions", false, -1}, {"Longer Messages", false, -1}, {"Sound Cues", false, -1},
    {"Colourblind Colours", false, -1}, {"Back", false, -1}};
const int ACCESSIBILITY_COUNT = 8;

const Setting* TAB_ITEMS[] = {DISPLAY_ITEMS, CONTROLS_ITEMS, AUDIO_ITEMS, KEYBINDS_ITEMS, ADVANCED_ITEMS, EXPERIMENTAL_ITEMS, LANGUAGE_ITEMS, ACCESSIBILITY_ITEMS};
const int TAB_ITEM_COUNTS[] = {DISPLAY_COUNT, CONTROLS_COUNT, AUDIO_COUNT, KEYBINDS_COUNT, ADVANCED_COUNT, EXPERIMENTAL_COUNT, LANGUAGE_COUNT, ACCESSIBILITY_COUNT};

const char* keyName(int key) {
    if (key == 0) return "\xe2\x80\x94"; // em dash
    switch (key) {
        case KEY_SPACE: return "Space";
        case KEY_ENTER: return "Enter";
        case KEY_ESCAPE: return "Escape";
        case KEY_BACKSPACE: return "Backspace";
        case KEY_DELETE: return "Delete";
        case KEY_TAB: return "Tab";
        case KEY_LEFT: return "Left Arrow";
        case KEY_RIGHT: return "Right Arrow";
        case KEY_UP: return "Up Arrow";
        case KEY_DOWN: return "Down Arrow";
        case KEY_LEFT_SHIFT: case KEY_RIGHT_SHIFT: return "Shift";
        case KEY_LEFT_CONTROL: case KEY_RIGHT_CONTROL: return "Ctrl";
        case KEY_LEFT_ALT: case KEY_RIGHT_ALT: return "Alt";
        // i18n-begin: translated where they are drawn
        case MOUSE_BUTTON_LEFT: return "Left Mouse";
        case MOUSE_BUTTON_RIGHT: return "Right Mouse";
        case MOUSE_BUTTON_MIDDLE: return "Middle Mouse";
        case MOUSE_BUTTON_SIDE: return "Side Mouse";
        case MOUSE_BUTTON_EXTRA: return "Extra Mouse";
        case MOUSE_BUTTON_FORWARD: return "Forward Mouse";
        case MOUSE_BUTTON_BACK: return "Back Mouse";
        // i18n-end
        case '=': return "=";
        case '-': return "-";
        case '[': return "[";
        case ']': return "]";
        case ';': return ";";
        case '\'': return "'";
        case ',': return ",";
        case '.': return ".";
        case '/': return "/";
        case '\\': return "\\";
        case '`': return "`";
        default:
            if (key >= 32 && key <= 126) {
                static char buf[2];
                buf[0] = (char)key;
                buf[1] = 0;
                return buf;
            }
            return "?";
    }
}

Color hexToColor(int hex) {
    return {
        (unsigned char)((hex >> 16) & 0xFF),
        (unsigned char)((hex >> 8) & 0xFF),
        (unsigned char)(hex & 0xFF),
        255
    };
}

float FLY_SPEED_VALS[] = {0.5f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
const int FLY_SPEED_COUNT = 6;
float MAX_ZOOM_VALS[] = {2.0f, 3.0f, 5.0f, 8.0f, 10.0f, 15.0f, 20.0f};
const int MAX_ZOOM_COUNT = 7;

// Every *_COUNT above is written by hand, and a settings menu that walks past
// the end of its array reads a row that was never initialised -- which is how
// the Keybinds tab came to dereference a null label. These tie each count to
// the array it counts, so adding a row and forgetting to bump the count is a
// compile error rather than a crash in the menu.
#define OD_COUNT_OF(a) (int)(sizeof(a) / sizeof((a)[0]))
static_assert(MENU_COUNT           == OD_COUNT_OF(MENU_ITEMS),          "MENU_COUNT");
static_assert(MAIN_MENU_COUNT      == OD_COUNT_OF(MAIN_MENU_ITEMS),     "MAIN_MENU_COUNT");
static_assert(SINGLEPLAYER_COUNT   == OD_COUNT_OF(SINGLEPLAYER_ITEMS),  "SINGLEPLAYER_COUNT");
static_assert(TAB_COUNT            == OD_COUNT_OF(TAB_NAMES),           "TAB_COUNT");
static_assert(RES_COUNT            == OD_COUNT_OF(RESOLUTIONS),         "RES_COUNT");
static_assert(DISPLAY_COUNT        == OD_COUNT_OF(DISPLAY_ITEMS),       "DISPLAY_COUNT");
static_assert(AI_DIFFICULTY_COUNT  == OD_COUNT_OF(AI_DIFFICULTY_NAMES), "AI_DIFFICULTY_COUNT");
static_assert(ACCENT_PRESETS_COUNT == OD_COUNT_OF(ACCENT_PRESETS),      "ACCENT_PRESETS_COUNT");
static_assert(CONTROLS_COUNT       == OD_COUNT_OF(CONTROLS_ITEMS),      "CONTROLS_COUNT");
static_assert(AUDIO_COUNT          == OD_COUNT_OF(AUDIO_ITEMS),         "AUDIO_COUNT");
static_assert(VOLUME_COUNT         == OD_COUNT_OF(VOLUME_DEFAULTS),     "VOLUME_DEFAULTS");
static_assert(ACCESSIBILITY_COUNT  == OD_COUNT_OF(ACCESSIBILITY_ITEMS), "ACCESSIBILITY_COUNT");
// The volume rows are the first VOLUME_COUNT of the Audio tab, and "Back" has
// to stay after them: isVolumeSetting() decides by index alone.
static_assert(VOLUME_COUNT         <  AUDIO_COUNT,                      "Audio tab needs a Back row");
static_assert(KEYBINDS_COUNT       == OD_COUNT_OF(KEYBINDS_ITEMS),      "KEYBINDS_COUNT");
static_assert(ADVANCED_COUNT       == OD_COUNT_OF(ADVANCED_ITEMS),      "ADVANCED_COUNT");
static_assert(EXPERIMENTAL_COUNT   == OD_COUNT_OF(EXPERIMENTAL_ITEMS),  "EXPERIMENTAL_COUNT");
static_assert(FLY_SPEED_COUNT      == OD_COUNT_OF(FLY_SPEED_VALS),      "FLY_SPEED_COUNT");
static_assert(MAX_ZOOM_COUNT       == OD_COUNT_OF(MAX_ZOOM_VALS),       "MAX_ZOOM_COUNT");
static_assert(TAB_COUNT            == OD_COUNT_OF(TAB_ITEMS),           "TAB_ITEMS vs TAB_COUNT");
static_assert(TAB_COUNT            == OD_COUNT_OF(TAB_ITEM_COUNTS),     "TAB_ITEM_COUNTS vs TAB_COUNT");
#undef OD_COUNT_OF

int fpsTargetToIndex(int target) {
    if (target == -1) return 0;
    if (target == 0) return 13;
    if (target >= 10 && target <= 120) return 1 + (target - 10) / 10;
    return 13;
}

int indexToFpsTarget(int idx) {
    if (idx <= 0) return -1;
    if (idx >= 13) return 0;
    return 10 + (idx - 1) * 10;
}

static const char* fpsLabel(int target) {
    if (target == -1) return "Unlimited";
    if (target == 0) return "VSync";
    static char buf[8];
    snprintf(buf, sizeof(buf), "%d", target);
    return buf;
}

// ── Resource limiter ──
// Not a member of Config because applyFpsTarget is a free function that several
// callers reach without a Config in hand (the trainer, the window setup path).
static float g_resourceBudget = 1.0f;

void setResourceBudget(float budget) {
    g_resourceBudget = std::clamp(budget, RESOURCE_BUDGET_MIN, 1.0f);
}
float resourceBudget() { return g_resourceBudget; }

int budgetedFpsCeiling() {
    if (g_resourceBudget >= 0.999f) return 0; // unlimited: don't touch pacing
    int hz = GetMonitorRefreshRate(GetCurrentMonitor());
    if (hz <= 0) hz = 60; // headless / driver won't say
    // Floor of 15: below that the window stops feeling like software, and the
    // limiter is meant to free the machine up, not to break the game.
    return std::max(15, (int)lroundf((float)hz * g_resourceBudget));
}


// ANGLE's OpenGL backend on macOS presents through a layer and ignores the swap
// interval: measured at ~3,900 fps with VSync on. There VSync has to be a frame
// cap at the display's rate, or the GPU runs flat out behind a 120 Hz screen.
static bool odSwapIntervalIgnored() {
#if defined(OD_ANGLE) && defined(__APPLE__)
    const char* b = getenv("OD_ANGLE_BACKEND");
    return b && std::strcmp(b, "opengl") == 0;
#else
    return false;
#endif
}

void applyFpsTarget(int target) {
    ClearWindowState(FLAG_VSYNC_HINT);
    SetTargetFPS(0);
    const int ceiling = budgetedFpsCeiling();
    if (target == 0) {
        // VSync and a frame cap are mutually exclusive here: VSync would block
        // on the swap at the monitor's rate and the cap would never be reached.
        // A budget below 100% is an explicit request to run slower than the
        // display, so it wins.
        if (ceiling > 0) SetTargetFPS(ceiling);
        else if (odSwapIntervalIgnored()) SetTargetFPS(std::max(30, GetMonitorRefreshRate(GetCurrentMonitor())));
        else SetWindowState(FLAG_VSYNC_HINT);
    } else if (target > 0) {
        SetTargetFPS(ceiling > 0 ? std::min(target, ceiling) : target);
    } else if (ceiling > 0) {
        SetTargetFPS(ceiling); // "unlimited" still respects the budget
    }
    // target == -1 with no budget = unlimited, already set above
}

int nearestIndex(float val, float* vals, int count) {
    int best = 0;
    float bestDist = fabsf(val - vals[0]);
    for (int i = 1; i < count; ++i) {
        float d = fabsf(val - vals[i]);
        if (d < bestDist) { bestDist = d; best = i; }
    }
    return best;
}

// What the Controller section shows on the right of each of its rows.
//
// The four action buttons are asked for rather than written down here, so that
// moving one in PAD_ACTIONS moves the screen with it. The rest are fixed parts
// of the scheme (Gamepad.h) rather than mappings, and are stated plainly.
// nullptr means "this row has no value" -- the section header and Back.
static const char* padRowValue(const char* label) {
    if (strcmp(label, "Controller") == 0) {
        const char* n = odPad::name();
        if (!n || !n[0]) return odPad::present() ? "connected" : "none detected";
        // Pads report names like "Wireless Controller (Vendor: 054c Product:
        // 0ce6)". The rows are centred, so a long one grows out of BOTH ends of
        // the panel; the vendor ids are not what anyone came here to read.
        static char buf[36];
        snprintf(buf, sizeof(buf), "%s", n);
        if (strlen(n) >= sizeof(buf)) { buf[sizeof(buf) - 4] = '\0'; strcat(buf, "..."); }
        return buf;
    }
    if (strcmp(label, "Pointer") == 0)      return "Left stick";
    if (strcmp(label, "Click, select") == 0) return "A";
    if (strcmp(label, "Cancel, back") == 0) return "B";
    if (strcmp(label, "Menus") == 0)        return "D-pad";
    if (strcmp(label, "Zoom, scroll") == 0) return "Right stick / LB / RB";
    // X is not in PAD_ACTIONS: it is the pad's RIGHT MOUSE BUTTON, and the army
    // drag accepts right mouse whatever ACTION_ARMY_MOVE is bound to. So it is
    // stated here rather than looked up, and it does not change with a rebind.
    if (strcmp(label, "Army move (hold)") == 0)             return "X";
    if (strcmp(label, "Artillery wheel (hold)") == 0)       return odPad::buttonName(ACTION_ARTILLERY_WHEEL);
    if (strcmp(label, "Ship move (hold)") == 0)             return odPad::buttonName(ACTION_SHIP_MOVE);
    if (strcmp(label, "Ship artillery wheel (hold)") == 0)  return odPad::buttonName(ACTION_SHIP_WHEEL);
    if (strcmp(label, "Box select (hold)") == 0)            return odPad::buttonName(ACTION_BOX_SELECT);
    return nullptr;
}

/// ": On" / ": Off", in the player's language.
//
// The settings rows are built as "<label>: <value>" and drawn as one string,
// so neither half was ever looked up -- the whole screen was English while
// every other menu around it was translated. The labels come from const
// tables at namespace scope, where T() cannot go: it would run before a
// language is loaded and freeze the English in. So both halves are translated
// HERE, at the moment the row is built.
static std::string onOff(bool on) {
    return std::string(": ") + od::i18n::tr(on ? "On" : "Off");
}

bool settingUsesArrows(int tab, int index) {
    if (tab < 0 || tab >= TAB_COUNT) return false;
    if (index < 0 || index >= TAB_ITEM_COUNTS[tab]) return false;
    if (TAB_ITEMS[tab][index].isValue) return true;
    if (isVolumeSetting(tab, index)) return true;
    // Display rows 4 through 9 -- resolution, FPS, accent, difficulty, UI
    // scale, colourblind palette -- all step through a list of values, and
    // every one of them has a LEFT/RIGHT handler further down the screen's
    // update. The range is the whole run from the first such row to the last,
    // so adding one inside it needs nothing here.
    if (tab == 0 && index >= 4 && index <= 9) return true;
    return false;
}

// i18n anchor: the date-system names and the HUD label words, written as literal
// tr() calls so tools/i18n_extract.py collects them into data/lang/en.json. The
// game translates them at runtime -- makeSettingLabel below via tr(systemName()),
// and the HUD via the function pointer handed to od::yearField (src/DateSystems.cpp
// takes a pointer precisely so it need not link i18n). This is never called; it
// exists only to be scanned, which is why the strings are not drawn here.
[[maybe_unused]] static void od_date_system_i18n_anchor() {
    od::i18n::tr("BC / AD");              od::i18n::tr("BCE / CE");
    od::i18n::tr("Ab urbe condita");     od::i18n::tr("Chinese (sexagenary)");
    od::i18n::tr("Japanese (Kōki)");     od::i18n::tr("Korean (Juche)");
    od::i18n::tr("Hebrew (Anno Mundi)"); od::i18n::tr("Holocene Era");
    od::i18n::tr("BCE"); od::i18n::tr("CE");
    od::i18n::tr("AUC"); od::i18n::tr("AM"); od::i18n::tr("HE");
    od::i18n::tr("Kōki"); od::i18n::tr("Juche");
}

std::string makeSettingLabel(int tab, int index, const Config& cfg) {
    const Setting& s = TAB_ITEMS[tab][index];
    std::string label = od::i18n::tr(s.label);
    if (tab == ACCESSIBILITY_TAB) {
        switch (index) {
            case 0: return label + onOff(cfg.highContrast);
            case 1: { char b[32]; snprintf(b, sizeof b, ": %d%%", (int)lroundf(cfg.textScale * 100.0f));
                      return label + b; }
            case 2: return label + onOff(cfg.reduceMotion);
            // One tr() per line: the i18n extractor reads a single line, so a
            // label on a wrapped ternary's continuation would never be collected.
            case 3:
                if (cfg.confirmMode == 2) return label + ": " + od::i18n::tr("Click twice");
                if (cfg.confirmMode == 1) return label + ": " + od::i18n::tr("Hold");
                return label + ": " + od::i18n::tr("Off");
            case 4: return label + onOff(cfg.longMessages);
            case 5: return label + onOff(cfg.soundCues);
            case 6: return label + ": " + od::i18n::tr(COLOURBLIND_NAMES[
                        (cfg.colourBlindMode < 0 || cfg.colourBlindMode >= COLOURBLIND_COUNT)
                            ? 0 : cfg.colourBlindMode]);
            default: return label;
        }
    }
    if (tab == 1 && index == 1) {   // Controls -> Order Input
        label += std::string(": ") + od::i18n::tr(cfg.wheelClickMode ? "Click" : "Hold");
    } else if (tab == 0 && index == 0) {
        label += onOff(cfg.fullscreen);
    } else if (tab == 0 && index == 1) {
        label += onOff(cfg.showActualFlags);
        // Stream-safe mode censors flags whatever this says. The row used to
        // read "On" over censored flags, with nothing to say why.
        if (cfg.showActualFlags && cfg.streamSafe)
            label += std::string(" (") + od::i18n::tr("Stream-safe mode") + ")";
    } else if (tab == 0 && index == 2) {
        label += onOff(cfg.debugMode);
    } else if (tab == 0 && index == 3) {
        char b[64]; snprintf(b, sizeof(b), ": %.1f", cfg.maxZoom); label += b;
    } else if (tab == 0 && index == 4) {
        char b[64]; snprintf(b, sizeof(b), ": %dx%d", cfg.screenW, cfg.screenH); label += b;
    } else if (tab == 0 && index == 5) {
        label += std::string(": ") + fpsLabel(cfg.fpsTarget);
        // ── AND SAY SO WHEN THE BUDGET IS OVERRULING IT ──
        //
        // The resource limiter caps every frame-rate choice: an explicit target
        // becomes min(target, ceiling) and "Unlimited" becomes the ceiling
        // outright. At the default 60 Hz and a budget of 78% that is 47 fps, so
        // a player who picks Unlimited gets something a shade under their
        // refresh rate and reads it as the VSync setting they just moved away
        // from -- which is exactly how it was reported.
        //
        // The cap is deliberate; being invisible is not. The row now names the
        // number actually in force and what is imposing it.
        {
            const int ceiling = budgetedFpsCeiling();
            if (ceiling > 0 && (cfg.fpsTarget < 0 || cfg.fpsTarget > ceiling)) {
                char note[96];
                snprintf(note, sizeof note, "  (capped to %d by Resource Budget %d%%)",
                         ceiling, (int)lroundf(resourceBudget() * 100.0f));
                label += note;
            }
        }
    } else if (tab == 0 && index == 6) {
        char b[16]; snprintf(b, sizeof(b), ": #%06X", cfg.accent()); label += b;
    } else if (tab == 0 && index == 7) {
        int d = cfg.aiDifficulty < 0 ? 0 : (cfg.aiDifficulty >= AI_DIFFICULTY_COUNT ? AI_DIFFICULTY_COUNT - 1 : cfg.aiDifficulty);
        label += std::string(": ") + od::i18n::tr(AI_DIFFICULTY_NAMES[d]);
    } else if (tab == 0 && index == 8) {
        char b[32]; snprintf(b, sizeof(b), ": %d%%", (int)lroundf(cfg.uiScale * 100.0f));
        label += b;
    } else if (tab == 0 && index == 9) {
        label += std::string(": ") + od::i18n::tr(COLOURBLIND_NAMES[
            (cfg.colourBlindMode < 0 || cfg.colourBlindMode >= COLOURBLIND_COUNT)
                ? 0 : cfg.colourBlindMode]);
    } else if (tab == 0 && index == 10) {
        // The current font: the two built-ins get friendly names, an imported
        // file shows its own filename.
        const std::string& fc = cfg.fontChoice;
        label += ": " + (fc == "pixel" ? std::string("Pixel")
                       : fc == "readable" ? std::string("Readable")
                       : fc == "hyperlegible" ? std::string("Hyperlegible") : fc);
    } else if (tab == 0 && index == 13) {
        label += onOff(cfg.breakingNews);
    } else if (tab == 0 && index == 11) {
        label += onOff(cfg.modScreenEffects);
    } else if (tab == 0 && index == 12) {
        // The calendar the date is read in. systemName is English; it is
        // translated here like every other value on this screen.
        label += std::string(": ") + od::i18n::tr(od::systemName(od::systemFromToken(cfg.dateSystem)));
    } else if (tab == 1 && index == 0) {
        char b[64]; snprintf(b, sizeof(b), ": %.1f", cfg.flySpeed); label += b;
    } else if (isVolumeSetting(tab, index)) {
        const float* v = volumeSettingPtr(const_cast<Config&>(cfg), tab, index);
        char b[16]; snprintf(b, sizeof(b), ": %d%%", (int)lroundf(*v * 100.0f)); label += b;
    } else if (tab == AUDIO_TAB && index == VOLUME_COUNT) {
        label += onOff(cfg.nowPlayingToast);
    } else if (tab == AUDIO_TAB && index == VOLUME_COUNT + 1) {
        label += onOff(cfg.mapAtmosphere);
    } else if (tab == AUDIO_TAB && index == VOLUME_COUNT + 2) {
        // The saved choice, not what opened: if the choice is gone the line
        // under the list says what the sound actually went to.
        std::string v = cfg.audioDevice.empty() ? std::string(T("System default")) : cfg.audioDevice;
        if (v.size() > 42) v = v.substr(0, 40) + "...";
        label += ": " + v;
    } else if (tab == AUDIO_TAB && index == VOLUME_COUNT + 3) {
        label += ": " + (cfg.audioBackend.empty() ? std::string(T("Automatic")) : cfg.audioBackend);
    } else if (tab == 4 && index == 0) {
        label += onOff(cfg.showFps);
    } else if (tab == 4 && index == 1) {
        label += onOff(cfg.showZoom);
    } else if (tab == 4 && index == 2) {
        label += onOff(cfg.showConsole);
    } else if (tab == 4 && index == 3) {
        label += onOff(cfg.aiDebug);
    } else if (tab == 4 && index == 4) {
        label += onOff(cfg.modUpdateChecks);
    } else if (tab == 4 && index == 5) {
        label += onOff(cfg.gameUpdateChecks);
    } else if (tab == 4 && index == 6) {
        label += onOff(cfg.streamSafe);
    } else if (tab == 4 && index == 7) {
        label += onOff(cfg.usageReports);
    } else if (tab == 4 && index == 8) {
        // The channel is part of the label: "on" with nowhere to read from is
        // a setting that looks enabled and does nothing.
        label += cfg.chatPlays
            ? (cfg.streamChatChannel.empty() ? std::string(": on, but no channel set")
                                             : ": " + cfg.streamChatChannel)
            : std::string(": Off");
    } else if (tab == 4 && index == 9) {
        label += ": " + (cfg.streamChatChannel.empty()
                             ? std::string("(not set)") : cfg.streamChatChannel);
    } else if (tab == 5 && index == 0) {
        label += onOff(cfg.aiLearning);
    } else if (tab == 5 && index == 3) {
        // Just on or off. Whether the map in front of you actually carries a
        // history is said when the switch is thrown -- this is a free function
        // and has no game to ask.
        label += onOff(cfg.historicalAi);
    } else if (tab == 5 && index == 1) {
        // A BUILD WITHOUT THE LIBRARY SAYS SO, rather than saying "On".
        //
        // Every GDTL feature is gated on `m_config.gdtl && Gdtl::available()`,
        // so a config that carries gdtl:true into a build compiled without
        // -DOD_ENABLE_GDTL showed "GDTL: On" over a feature that does not
        // exist -- no import button, no export, nothing -- and the toggle
        // refused to turn it off because it checked availability first. On,
        // useless, and stuck that way.
        label += Gdtl::available() ? onOff(cfg.gdtl)
                                   : std::string(": ") + od::i18n::tr("Unavailable");
    } else if (tab == 5 && index == 4) {
        label += onOff(cfg.goodsEconomy);
    } else if (tab == 5 && index == 5) {
        // On is meaningless without the economy it feeds, and saying so in the
        // row is clearer than a switch that silently does nothing.
        label += cfg.goodsEconomy ? onOff(cfg.autoTradeSurplus)
                                  : std::string(": ") + od::i18n::tr("needs Goods Economy");
    } else if (tab == 5 && index == 6) {
        label += onOff(cfg.riskyRamOps);
    } else if (tab == 5 && index == 7) {
        label += onOff(cfg.fogOfWarWorlds);
    } else if (tab == 3 && s.actionId >= 0) {
        label += std::string(": ") + keyName(cfg.keybinds[s.actionId]);
    } else if (tab == 3) {
        const char* v = padRowValue(s.label);
        if (v) label += std::string(": ") + v;
    }
    return label;
}

template<typename F>
static Texture2D makeIcon(int w, int h, F drawFn) {
    Image img = GenImageColor(w, h, {0, 0, 0, 0});
    drawFn(img);
    Texture2D tex = LoadTextureFromImage(img);
    SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    UnloadImage(img);
    return tex;
}

void forceWindowResize(int w, int h) {
#ifndef __EMSCRIPTEN__
    SetWindowSize(w, h);
    SetWindowSize(w, h);
    PollInputEvents();
    int mon = GetCurrentMonitor();
    int mw = GetMonitorWidth(mon);
    int mh = GetMonitorHeight(mon);
    SetWindowPosition((mw - w) / 2, (mh - h) / 2);
#endif
}

void setFullscreenAttrs(bool fullscreen, int* x, int* y, int* w, int* h) {
    if (fullscreen) {
        SetWindowState(FLAG_WINDOW_UNDECORATED);
        int mon = GetCurrentMonitor();
        *w = GetMonitorWidth(mon);
        *h = GetMonitorHeight(mon);
        SetWindowSize(*w, *h);
        SetWindowPosition(0, 0);
    } else {
        ClearWindowState(FLAG_WINDOW_UNDECORATED);
        SetWindowSize(*w, *h);
        if (*x == 0 && *y == 0) {
            int mon = GetCurrentMonitor();
            *x = (GetMonitorWidth(mon) - *w) / 2;
            *y = (GetMonitorHeight(mon) - *h) / 2;
        }
        SetWindowPosition(*x, *y);
    }
}

static Color blendColor(Color base, float t) {
    uint8_t r = (uint8_t)std::min(255, std::max(0, (int)(base.r * (1.0f - t * 0.4f) + 40.0f * t * 0.3f)));
    uint8_t g = (uint8_t)std::min(255, std::max(0, (int)(base.g * (1.0f - t * 0.4f) + 40.0f * t * 0.3f)));
    uint8_t b = (uint8_t)std::min(255, std::max(0, (int)(base.b * (1.0f - t * 0.4f) + 40.0f * t * 0.3f)));
    return {r, g, b, 255};
}

std::string Game::formatBalance(float val) {
    if (fabsf(val) >= 1000000000.0f)
        return TextFormat("%.2fb", val / 1000000000.0f);
    if (fabsf(val) >= 1000000.0f)
        return TextFormat("%.2fm", val / 1000000.0f);
    if (fabsf(val) >= 1000.0f)
        return TextFormat("%.2fk", val / 1000.0f);
    return TextFormat("%.2f", val);
}

Game::Game() = default;

Game::~Game() {
    shutdown();
}

static Texture2D loadBorderTexture(const std::string& path) {
    Texture2D tex{};
    if (FileExists(path.c_str())) {
        Image img = LoadImage(path.c_str());
        if (img.data) {
            tex = LoadTextureFromImage(img);
            UnloadImage(img);
        }
    }
    return tex;
}

static Texture2D loadBorderTextureFromMemory(const void* data, int size) {
    Texture2D tex{};
    Image img = LoadImageFromMemory(".png", static_cast<const unsigned char*>(data), size);
    if (img.data) {
        tex = LoadTextureFromImage(img);
        UnloadImage(img);
    }
    return tex;
}

static void unloadBorderTexture(Texture2D& tex) {
    if (tex.id > 0) {
        UnloadTexture(tex);
        tex = {};
    }
}

#ifdef __EMSCRIPTEN__
// The frame drawn while an account request is waiting.
//
// Installed as the network layer's wait hook (NetWaitHook in HttpClient.h). The
// web build runs account jobs inline on the frame thread, so during a sign-in
// the frame loop is not running and nothing else can repaint -- this is the
// only thing between the player and a frozen canvas.
//
// Deliberately NOT a game frame: no update(), no screen dispatch, nothing that
// touches state the job in progress is halfway through changing. It polls
// input, paints, and offers a way out. Safe to call with no frame open, which
// is the case here -- account jobs start from updateAccountMenu(), before
// BeginDrawing.
static Game* g_waitHookGame = nullptr;

void Game::odAccountWaitFrame(double elapsedMs) {
    if (!g_waitHookGame) return;
    // Short requests are not worth a screen. The sign-in poll runs one request
    // every two seconds from update(), and painting this over the account
    // screen each time would strobe a panel over the very buttons the player is
    // being asked to use. Only a request that is genuinely dragging gets shown.
    if (elapsedMs < 600.0) return;

    const Color accent = hexToColor(g_waitHookGame->m_config.accent());
    const int w = GetScreenWidth(), h = GetScreenHeight();
    BeginDrawing();
    ClearBackground(Color{10, 12, 18, 255});

    const char* title = "Signing in...";
    const char* line1 = "Finish in the tab that opened, then come back here.";
    const char* line2 = "Esc  cancel";
    const int ts = 28, ls = 16;
    DrawText(title, w / 2 - MeasureText(title, ts) / 2, h / 2 - 44, ts, accent);
    DrawText(line1, w / 2 - MeasureText(line1, ls) / 2, h / 2 + 4, ls,
             Color{170, 175, 190, 255});
    DrawText(line2, w / 2 - MeasureText(line2, ls) / 2, h / 2 + 34, ls,
             Color{130, 135, 150, 255});

    // Something moving, so a slow reply reads as waiting rather than hung.
    const float t = (float)GetTime();
    for (int i = 0; i < 3; ++i) {
        const float a = 0.35f + 0.65f * (0.5f + 0.5f * sinf(t * 3.0f - i * 0.6f));
        DrawCircle(w / 2 - 18 + i * 18, h / 2 - 78, 4.0f, ColorAlpha(accent, a));
    }
    EndDrawing();

    // IsKeyDown, not IsKeyPressed. EndDrawing polls input itself, so the
    // press/release edge this loop sees is not the one a frame loop would --
    // an Esc could land entirely between two polls and be missed. For a cancel,
    // "is it held" is the question that actually gets answered reliably.
    if (IsKeyDown(KEY_ESCAPE)) AccountClient::get().cancelSignIn();
}

void Game::odFitCanvasToWindow() {
    int packed = odFitCanvasJS();
    if (packed <= 0) return;
    int w = (packed >> 16) & 0xFFFF, h = packed & 0xFFFF;
    if (w < 1 || h < 1) return;

    // raylib caches its own screen size and does not notice the canvas being
    // resized from JavaScript, so it is told twice over: once through the
    // canvas element, once through its own API. Without the second call
    // GetScreenWidth() keeps reporting the old size and the UI is laid out for
    // a canvas that no longer exists.
    emscripten_set_canvas_element_size("#canvas", w, h);
    SetWindowSize(w, h);

    // And then the part that actually moves the GL viewport.
    //
    // SetWindowSize() on web is one line -- glfwSetWindowSize() -- and that
    // does not touch raylib's own viewport or its cached screen size. The
    // function that does is EmscriptenResizeCallback(), which is static, and
    // which raylib registers for the window's real resize event. That is
    // exactly why a genuine user resize fixed this and nothing else did: a
    // synthetic 'resize' event is untrusted and never reaches it.
    //
    // SetWindowMinSize() is the way in. It is public API, and with
    // FLAG_WINDOW_RESIZABLE set -- which init() does -- its last act is to
    // call EmscriptenResizeCallback() directly, which re-reads
    // window.innerWidth/innerHeight, resizes the canvas, calls SetupViewport()
    // and updates CORE.Window.screen. Everything this function was trying to
    // achieve by hand, done by the code that owns those fields.
    //
    // 1x1 because the argument is a real minimum that would clamp every later
    // resize, and nothing else in this game sets one. A minimum of one pixel
    // constrains nothing; the call is here for its side effect, which is worth
    // saying out loud rather than leaving as a mystery.
    //
    // Kept even though the bug it targets could not be reproduced here -- see
    // init() -- because it is cheap, it cannot make a correct canvas wrong,
    // and it makes the viewport follow the canvas by construction rather than
    // by the browser happening to agree.
    SetWindowMinSize(1, 1);

    // Read back rather than assumed: if the callback clamped or the browser
    // disagreed, the game should lay out for what raylib actually has.
    const int actualW = GetScreenWidth(), actualH = GetScreenHeight();
    m_screenW = (actualW > 0) ? actualW : w;
    m_screenH = (actualH > 0) ? actualH : h;
}
#endif

#ifdef _WIN32
// Why this exists when init() already checks IsWindowReady() further down.
//
// When WGL refuses an OpenGL context, raylib logs the GLFW error as a warning
// and then FAULTS INSIDE InitWindow(). It never returns, so IsWindowReady() is
// never reached and the explanation written just after it never runs. On a
// GUI-subsystem binary, which has no console, the player sees the game do
// nothing whatsoever: no window, no error, no crash dialog. Indistinguishable
// from a corrupt download, and the single most likely way for a Windows player
// with an old driver to meet this game.
//
// So it has to be said from inside raylib's own log, while there is still a
// process to say it with. Matching on message text is unpleasant, but raylib
// offers no other signal: InitWindow() returns void, and the failure is a
// LOG_WARNING rather than a return code.
//
// The strings are the ones tools/qualify.sh already matches for this exact
// purpose. KEEP THE TWO LISTS IN STEP.
namespace {
void odWindowsGlTraceLog(int level, const char* text, va_list args) {
    (void)level;
    char line[1024];
    vsnprintf(line, sizeof(line), text, args);
    std::fprintf(stderr, "%s\n", line);

    if (std::strstr(line, "does not appear to support OpenGL") ||
        std::strstr(line, "Failed to find a suitable pixel format") ||
        std::strstr(line, "Failed to initialize GLFW")
#if defined(OD_DESKTOP_SDL)
        // The SDL backend words the same two failures its own way: no video
        // subsystem at all, or a window/GL context it could not create.
        || std::strstr(line, "SDL: Failed to initialize SDL")
        || std::strstr(line, "PLATFORM: Failed to initialize graphics device")
#endif
        ) {
        // odFatalDialog, not MessageBoxA: this file includes <windows.h> with
        // NOUSER, which removes it. See src/WinFatalDialog.h.
        odFatalDialog("OpenDoctrines",
            "OpenDoctrines could not open a window.\n\n"
            "This computer's graphics driver does not provide OpenGL 3.3, "
            "which the game needs in order to draw anything.\n\n"
            "The usual causes are a missing or very old graphics driver, a "
            "virtual machine without 3D acceleration, or a remote desktop "
            "session that does not forward OpenGL.\n\n"
            "Updating the graphics driver is the first thing to try.");
        // Leave now rather than return. raylib faults immediately after this
        // warning, and that crash would replace the message just shown with
        // Windows' own, which explains nothing.
        ExitProcess(1);
    }
}
} // namespace
#endif

#ifndef _WIN32
// The same failure, on everything that is not Windows, and for the same
// reason: raylib logs the GLFW error as a warning and then faults inside
// InitWindow(), so init()'s IsWindowReady() check below is never reached.
//
// The macOS form of it is a benchmark story rather than a player one. A
// process with no display attachment -- a detached session, ssh, a CI runner --
// gets "Failed to determine Monitor to center Window" from GLFW, no GL context,
// and then a SIGSEGV inside rlglInit() calling through a null GL function
// pointer. That is exit 139 and nothing else: no message, no hint that the
// cause is a missing display rather than a broken game. Crash reports going
// back to 2026-09-28 all carry the same three frames.
//
// KEEP IN STEP with odWindowsGlTraceLog above and with tools/qualify.sh.
namespace {
void odGlTraceLog(int level, const char* text, va_list args) {
    char line[1024];
    vsnprintf(line, sizeof(line), text, args);

#if defined(__ANDROID__)
    // ANDROID HAS NO stderr ANYBODY CAN READ.
    //
    // Installing this callback replaces raylib's own logging, and raylib's own
    // logging on Android is the only thing that reaches logcat -- it calls
    // __android_log_vprint with the "raylib" tag. Writing to stderr instead
    // sends every line to a file descriptor nothing collects, so the whole of
    // raylib's startup went silent on the one platform where that is the only
    // diagnostic there is.
    //
    // The visible symptom was three checks in tools/android_emulator_test.sh --
    // "raylib initialised inside the app", "the Android backend came up", "it
    // got a GL context" -- failing against an app that was demonstrably
    // running and drawing a real frame. The checks were right and the game was
    // mute. The part that matters is not the checks: a GL failure on a real
    // phone would have produced exactly the same silence.
    //
    // So the line goes to logcat as well, under the tag raylib would have used.
    int prio = ANDROID_LOG_INFO;
    switch (level) {
        case LOG_TRACE:   prio = ANDROID_LOG_VERBOSE; break;
        case LOG_DEBUG:   prio = ANDROID_LOG_DEBUG;   break;
        case LOG_INFO:    prio = ANDROID_LOG_INFO;    break;
        case LOG_WARNING: prio = ANDROID_LOG_WARN;    break;
        case LOG_ERROR:   prio = ANDROID_LOG_ERROR;   break;
        case LOG_FATAL:   prio = ANDROID_LOG_FATAL;   break;
        default: break;
    }
    __android_log_write(prio, "raylib", line);
#else
    (void)level;
#endif
    std::fprintf(stderr, "%s\n", line);

    // TWO DIFFERENT FAILURES WEARING THE SAME WARNING.
    //
    // "no monitor" / "GLFW would not initialise" mean there is no display at
    // all -- a headless or detached session -- and software rendering cannot
    // help, because GLFW still needs a display to put a window on. "no suitable
    // pixel format" / "does not support OpenGL" mean a display IS there and it
    // is the GL CAPABILITY that is missing -- a VM without 3D, an old driver --
    // which llvmpipe can supply. Only the second kind is worth a software retry.
    //
    // On the SDL backend the same split, in SDL's words: SDL_Init failing means
    // no video at all (no display), and a window or GL context it could not
    // create after that means the display is there and GL is what is missing.
    // GLFW logs "graphics device" too, but only after its own lines, so it is
    // matched on SDL builds alone and GLFW builds decide exactly as before.
    const bool noDisplay =
        std::strstr(line, "Failed to determine Monitor") ||
        std::strstr(line, "Failed to initialize GLFW")
#if defined(OD_DESKTOP_SDL)
        || std::strstr(line, "SDL: Failed to initialize SDL")
#endif
        ;
    const bool noGl =
        std::strstr(line, "Failed to find a suitable pixel format") ||
        std::strstr(line, "does not appear to support OpenGL")
#if defined(OD_DESKTOP_SDL)
        || std::strstr(line, "PLATFORM: Failed to initialize graphics device")
#endif
        ;

    if (noGl && !noDisplay) {
        // Never returns on success: the process is replaced by one that draws
        // in software. Only falls through when software was already tried (then
        // the real problem is below) or there is nothing to re-exec.
        odTrySoftwareGlRelaunch();
    }

    if (noDisplay || noGl) {
        if (odSoftwareGlAlreadyTried()) {
            std::fprintf(stderr,
                "\nOpenDoctrines could not open a window, even in software.\n"
                "Software rendering (llvmpipe) was tried and still found no way "
                "to draw, which points at a missing display rather than the "
                "graphics driver: this looks like a headless or detached "
                "session -- ssh without a forwarded display, a CI runner, or a "
                "process started outside a logged-in desktop.\n"
                "The headless modes need no window and do work here: --simulate, "
                "--eval-ai, --train-ai.\n");
        } else {
            std::fprintf(stderr,
                "\nOpenDoctrines could not open a window.\n"
                "The windowing system found no display to open it on, so there is no OpenGL "
                "context and the next call inside raylib would fault.\n"
                "This is what a headless or detached session looks like: ssh "
                "without a forwarded display, a CI runner, a launchd job, or a "
                "process started outside a logged-in desktop session.\n"
                "The headless modes need no window and do work here: --simulate, "
                "--eval-ai, --train-ai.\n");
        }
        // Leave now rather than return, exactly as the Windows path does: the
        // fault lands immediately after this warning and would bury it.
        std::_Exit(3);
    }
}
} // namespace

#endif

// The console's sink, for LoadLog's static hook. A file-scope pointer because
// the hook is a plain function pointer and has no Game to reach through.
static Game* s_consoleOwner = nullptr;

// The rule tables this install holds, folded to one word. See guard/odseal.h.
//
// COMPUTED HERE RATHER THAN IN init(), and the difference matters: the server
// build never calls init() -- that is the whole point of it, no window -- so a
// headless host, which is exactly what long-form is built around, would have
// had no word to compare against and would silently have checked nothing. Read
// on first use and cached, so it is right on both binaries without either of
// them having to remember to ask.
unsigned long long Game::tableSeal() {
#ifdef OD_HAS_T4
    if (m_tableSeal == 0ull && !m_dataDir.empty())
        m_tableSeal = od_t4(m_dataDir.c_str());
#endif
    // Zero when this build links an odseal older than od_t4, which every
    // caller already treats as "no opinion": the word is simply not sent, and
    // a host that has none records nothing. A missing check is silent; a
    // missing check that flagged everybody would not be.
    return m_tableSeal;
}

bool Game::init(int screenW, int screenH, const char* title) {
#if defined(PLATFORM_ANDROID)
    // Set below, AFTER InitWindow -- see the note there.
#elif defined(__EMSCRIPTEN__)
    // On Emscripten, GetApplicationDirectory() returns a URL, not a filesystem path.
    // Data is preloaded into the virtual FS at /data/ via --preload-file.
    m_dataDir = "/data/";
#else
    // data/ sits beside the executable. That is not a preference: the updater
    // refuses an archive whose binary and data/ are not siblings and then
    // unpacks it into the executable's own directory (GameUpdates::runUpdate),
    // and tools/package.py builds the zips that way.
    //
    // The macOS bundle is the exception in shape only. Its executable lives in
    // OpenDoctrines.app/Contents/MacOS/, and its data one level up at
    // Contents/data/, so both places are tried in that order.
    //
    // What is looked for is data/fonts, not data/ -- a build tree can hold a
    // build/data/ left behind by the map generator, a directory with the right
    // name and none of the right contents. Choosing that one starts the game
    // with no fonts, no audio and no maps, and it DOES start, which is exactly
    // how a wrong data directory goes unnoticed.
    std::string appDir = odApplicationDirectory();
    if (!appDir.empty() && appDir.back() != '/' && appDir.back() != '\\')
        appDir += '/';
    m_dataDir = appDir + "../data/";
    bool foundData = false;
    for (const char* rel : {"data/", "../data/"}) {
        if (DirectoryExists((appDir + rel + "fonts").c_str())) {
            m_dataDir = appDir + rel;
            foundData = true;
            break;
        }
    }

    (void)foundData;   // the probe's answer is not the final one; see below

    // A second copy of the game on the same machine needs its own account,
    // config and saves -- otherwise the two instances fight over one
    // account.json and the second sign-in evicts the first. Testing
    // multiplayer alone is the whole reason this exists.
    if (const char* over = getenv("OD_DATA_DIR")) {
        std::string d = over;
        if (!d.empty()) {
            if (d.back() != '/') d += '/';
            m_dataDir = d;
            LoadLog() << "Data directory overridden: " << m_dataDir << std::endl;
        }
    }

    // Seal the data directory before anything reads a translation out of it.
    // od_k9 walks the language files and ends the process if one of them is a
    // localization this build does not carry; on a clean pass it returns a
    // token folded into the run below. The call is not optional and not
    // behind a flag -- the whole point of a seal is that it is always checked.
    m_localeSeal = od_k9(m_dataDir.c_str());
    if (m_localeSeal == 0ull) std::abort();


    // Write down where this game is, so anything wanting to translate a map
    // into it does not have to go looking. Best effort, never fatal, and it
    // says only where the game is -- see Game_Gdtl.h.
    //
    // Unconditional, and deliberately not behind the GDTL option: the file is
    // for the OTHER program to read, and a player who has never opened this
    // game's Experimental tab still benefits from Greater Diplomacy 5 finding
    // this one. It is rewritten every launch, which is what makes a moved
    // install correct itself.
    {
        std::string root = m_dataDir;
        // The game's root, not its data folder: strip a trailing "data/".
        while (!root.empty() && root.back() == '/') root.pop_back();
        const size_t cut = root.rfind("/data");
        if (cut != std::string::npos && cut + 5 == root.size()) root.resize(cut);
        Gdtl::writeLocator(root);
    }

    // ...and now say so if the directory actually chosen has no data in it.
    //
    // AFTER the override, and testing the FINAL directory rather than the
    // probe's answer. Checking the probe was wrong twice: a run with
    // OD_DATA_DIR set has a perfectly good data directory that the probe never
    // looked at, so every such run was told its data was missing -- and on
    // Windows that meant a modal dialog on a machine with nobody to dismiss it.
    // The CI job did not fail, it HUNG, until the thirty-minute timeout killed
    // it. A message about a missing folder is worth having; one that can stop
    // an automated run dead is not.
    //
    // Not fatal even now. A copy with no data is useless, but refusing to start
    // on a guess is worse than starting and explaining, and there may be
    // layouts neither probe anticipates.
    if (!DirectoryExists((m_dataDir + "fonts").c_str())) {
        const std::string msg =
            "OpenDoctrines could not find its data folder.\n\n"
            "It looked for one beside the program and one level up, and neither "
            "contained the game's fonts and maps. The game will start, but it "
            "will have no scenarios, fonts or audio.\n\n"
            "Looked in:\n  " + appDir + "data\n  " + appDir + "../data\n"
            "Using:\n  " + m_dataDir + "\n\n"
            "This usually means the download was extracted without its data "
            "folder, or the program was moved out of the folder it came in. "
            "OpenDoctrines and data must stay together.";
        LoadLog() << msg << "\n";
        odFatalDialog("OpenDoctrines", msg.c_str());
    }
#endif
    m_configPath = m_dataDir + "config.json";

    // Bring back whatever the last session left in IndexedDB, BEFORE the config
    // is read a few lines below -- a restore that landed afterwards would be a
    // restore nobody could see. No-op off the web. See util/WebPersist.h.
    odPersistInit(m_dataDir);

    // Tell the updater where the game actually lives before it does anything.
    // GetApplicationDirectory() is the executable's own directory, which is
    // what an update must replace; the working directory can be anywhere when
    // the game is launched by double-clicking it.
    GameUpdates::setInstallDir(odApplicationDirectory());

    // Sweep up after any update that installed on the previous run: the
    // staging directory and the binary that was displaced to make room. Both
    // are safe to remove now, because nothing is running from them.
    GameUpdates::cleanUpAfterUpdate();
    m_config.load(m_configPath);
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(__FreeBSD__) || \
    defined(__OpenBSD__) || defined(__NetBSD__)
    // The launcher entry GNOME needs to show the icon (util/DesktopEntry.h).
    // Not for a copy run against another data folder -- a test, a screenshot
    // tour, a developer's scratch dir -- which is not the copy a player opens.
    if (m_config.desktopEntry && !getenv("OD_DATA_DIR")) {
        const std::string icon = m_dataDir + "Icon/icon.png";
        char* real = ::realpath(icon.c_str(), nullptr);   // POSIX 2008: allocates
        const std::string iconAbs = real ? real : "";
        std::free(real);
        if (!iconAbs.empty() &&
            od::ensureDesktopEntry(odExecutablePath(), iconAbs, m_config.desktopEntryWritten)) {
            LoadLog() << "Wrote the launcher entry for this copy (desktopEntry: false in config.json stops it)" << std::endl;
            if (!m_config.desktopEntryWritten) {
                m_config.desktopEntryWritten = true;
                m_config.save(m_configPath);
            }
        }
    }
#endif
    socks5::setRouteAll(m_config.torRouteAll);
    socks5::setPort(m_config.torSocksPort);
    torclient::setDataDir(m_dataDir);
    // The pad presses actions, so it needs to know what they are bound to.
    odPad::setBindings(m_config.keybinds, ACTION_COUNT);

    // Mods are scanned here but never started: instantiation only ever happens
    // from the mod menu (docs/modding.md, "Lifecycle rules").
    initModSystem();

    srand((unsigned int)time(nullptr));

    m_screenW = m_config.screenW;
    m_screenH = m_config.screenH;

#if defined(__ANDROID__)
    // ── THE PANEL'S RESOLUTION, BECAUSE ANDROID HAS NO RESOLUTION SETTING ──
    //
    // config.screenW/H default to 1600x900 and nothing on Android ever changed
    // them, so the game asked raylib for a 1600x900 screen on every device and
    // raylib said so in logcat:
    //
    //   DISPLAY: Upscaling required: Screen size (1600x900) smaller than
    //            display size (1920x1080)
    //
    // Everything was then drawn once and stretched -- the map, the interface
    // and the text -- on hardware that could have drawn it sharp. It is the
    // same defect FLAG_WINDOW_HIGHDPI exists to prevent on a desktop panel,
    // arriving by a different route, and nobody saw it because nothing had
    // ever run the APK: CI inspects the zip.
    //
    // 0,0 asks raylib for the native window, which on Android is the display.
    // There is no setting to respect here -- a phone's panel is its panel.
    m_screenW = 0;
    m_screenH = 0;
#elif defined(__vita__)
    // The Vita's panel, whatever the config says: SDL's Vita window is the
    // whole screen, and a 1600x900 request would only be cropped by it.
    m_screenW = 960;
    m_screenH = 544;
#endif

    int winFlags = FLAG_WINDOW_RESIZABLE;
    if (m_config.fpsTarget == 0) winFlags |= FLAG_VSYNC_HINT;
    // ── DRAW AT THE PANEL'S RESOLUTION, NOT THE WINDOW'S ──
    //
    // Without this the framebuffer is the window's LOGICAL size and the system
    // stretches it to the display, so on a 2x panel every pixel of the map, the
    // interface and the text is drawn once and shown as four. Reported as a
    // blurry font, and the font was only the part that showed it first.
    //
    // COORDINATE-TRANSPARENT, which is the reason this is a flag and not a
    // rewrite. Since raylib 6 the framebuffer and the ortho projection are both
    // the content-scaled size, BeginDrawing multiplies everything drawn by the
    // content scale (CORE.Window.screenScale), and the pointer arrives in
    // logical units -- macOS hands them back that way, and elsewhere the GLFW
    // backend calls SetMouseScale(1/scale). (raylib 5.5 reached the same place
    // on macOS by a different route, an __APPLE__ branch in SetupViewport.) So
    // every draw call and every hit test keeps the numbers it already uses, and
    // only the resolution they are rasterised at changes.
#if defined(OD_DESKTOP_SDL)
    // ── ON SDL, PHYSICAL PIXELS INSTEAD ──
    //
    // raylib 6.2's SDL backend does not size the framebuffer from the drawable
    // (render size = window size at InitWindow, and FLAG_WINDOW_HIGHDPI only
    // half-applies on a later resize), so the flag there would ask SDL for a
    // high-density drawable that raylib then draws a window-sized viewport
    // into. Instead the window, the framebuffer and the pointer are all in
    // physical pixels: sharp, and one coordinate space. X11 already works that
    // way, and so does Windows under SDL3, which declares per-monitor-v2 DPI
    // awareness itself unless told otherwise. The interface scales from the
    // window's pixel height (UiScale), so a dense panel gets a larger
    // interface rather than a smaller one.
    (void)m_config.highDpi;
#elif defined(PLATFORM_WEB) || defined(__EMSCRIPTEN__)
    // ── ON WEB, THE SCREEN IS ALREADY DEVICE PIXELS ──
    //
    // tools/patch_raylib_web_dpi.py sizes the canvas backing store to the DEVICE
    // resolution (innerWidth*dpr), so GetScreenWidth()/GetScreenHeight() -- what
    // the UI lays itself out against -- are device pixels, and the GL framebuffer
    // is the same size. There is no logical->device scale left, which is exactly
    // what FLAG_WINDOW_HIGHDPI asserts there IS. Setting it was harmless for
    // drawing and input (GetMousePosition uses Mouse.scale, not the DPI) but it
    // is read by ONE thing: BeginScissorMode, which then multiplies the clip rect
    // by GetWindowScaleDPI() (= devicePixelRatio) a SECOND time -- doubling and
    // offsetting every scissor. That is issue #58: the Politics tab's Available,
    // Analysis and Ethnic lists (the three sections that clip with
    // BeginScissorMode) drew outside their mis-scaled clip and vanished, while
    // hit-testing -- which scissor does not touch -- still worked, so a click
    // landed on an invisible row. Not setting the flag makes BeginScissorMode
    // take its unscaled branch, which is correct when screen == framebuffer.
    // Desktop keeps the flag below: there the framebuffer really is denser and
    // the scale is genuinely needed.
    (void)m_config.highDpi;
#elif defined(PLATFORM_ANDROID)
    // ── ANDROID TOO: THE SCREEN IS THE FRAMEBUFFER ──
    //
    // The same double scaling as web's issue #58, by a bigger factor. On
    // Android the flag changes nothing in drawing -- raylib's window is the
    // native surface, in device pixels -- but BeginScissorMode reads it and
    // multiplies every clip rectangle by GetWindowScaleDPI(), which here is
    // the screen's density/160: about 3 on a modern phone. Every clipped list
    // drew into a rectangle three times too big and too far down. 1.4.0b's New
    // World browser was the first screen to clip its main list, and on an
    // Android 13 phone the Standard Worlds came out blank above the bottom
    // third. pointerScale() answers 1 here explicitly, since it no longer
    // gets there through the flag.
    (void)m_config.highDpi;
#else
    if (m_config.highDpi) winFlags |= FLAG_WINDOW_HIGHDPI;
#endif
    SetConfigFlags(winFlags);
    // Before InitWindow, because the failure it catches happens inside it and
    // never comes back out. See odWindowsGlTraceLog / odGlTraceLog above.
#ifdef _WIN32
    SetTraceLogCallback(odWindowsGlTraceLog);
#else
    SetTraceLogCallback(odGlTraceLog);
#endif
#ifdef OD_HEADLESS_SDL
    // Built on raylib's SDL backend for headless rendering: default SDL to its
    // offscreen video driver, which gives a GL context with no display at all.
    // Left overridable -- a developer can set SDL_VIDEODRIVER=x11 to watch this
    // build in a window -- but unset means headless, which is what this
    // configuration exists for. Read by SDL_Init, inside InitWindow below.
    if (!getenv("SDL_VIDEODRIVER")) setenv("SDL_VIDEODRIVER", "offscreen", 1);
#endif
#if defined(OD_DESKTOP_SDL) && !defined(OD_SDL2)
    // NO DISPLAY, SAID AS SUCH. raylib 6.2's SDL backend checks SDL_Init the
    // SDL2 way, `result < 0`; SDL3 returns false on failure, which is never
    // below zero, so a session with no display at all sails past it and fails
    // later creating the GL context -- the line that means "a display, but no
    // GL", which would send a headless session into a pointless software-GL
    // relaunch. So video is brought up here first and a failure is reported in
    // the words the trace-log callback reads as no display. SDL counts
    // initialisations, so raylib's own SDL_Init inside InitWindow is unaffected.
    // Not on SDL2 (SerenityOS): there SDL_Init does return < 0, and raylib's
    // check already says no display in the right words.
#if !defined(__APPLE__) && !defined(_WIN32)
    // THE WINDOW'S APPLICATION ID: Wayland's app_id, X11's WM_CLASS. A Wayland
    // compositor finds the window's icon and name through it -- the desktop
    // entry of the same name -- and with none set SDL says "SDL_App", so KDE
    // drew its generic "W". The Flatpak's id, so the Flatpak's desktop entry
    // matches; a player's own SDL_APP_ID still wins. Must precede SDL_Init.
    if (!getenv("SDL_APP_ID")) SDL_SetHint(SDL_HINT_APP_ID, "io.github.Pr1nted.OpenDoctrines");
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
        TraceLog(LOG_WARNING, "SDL: Failed to initialize SDL (%s)", SDL_GetError());
#endif
#if defined(OD_ANGLE)
    // THE BACKEND LADDER (experimental, OD_ANGLE builds). Native API first, then
    // Vulkan, then OpenGL, then SwiftShader -- ANGLE's Vulkan on the CPU, for a
    // machine whose GPU driver offers none of them. A backend this machine
    // lacks fails at eglInitialize and InitWindow() returns without a window
    // (tools/patch_raylib_angle.py makes sure it fails rather than quietly
    // becoming ANGLE's default), so the next is tried. A backend the player
    // named in OD_ANGLE_BACKEND goes first, and the ladder still stands behind it.
    {
#if defined(__APPLE__)
        static const char* const kLadder[] = {"metal", "vulkan", "opengl", "swiftshader"};
#elif defined(_WIN32)
        static const char* const kLadder[] = {"d3d11", "vulkan", "opengl", "d3d9", "swiftshader"};
#else
        static const char* const kLadder[] = {"vulkan", "opengl", "swiftshader"};
#endif
        std::vector<std::string> order;
        if (const char* want = getenv("OD_ANGLE_BACKEND"); want && *want) order.push_back(want);
        for (const char* b : kLadder)
            if (order.empty() || order[0] != b) order.push_back(b);
        for (const std::string& b : order) {
#ifdef _WIN32
            _putenv_s("OD_ANGLE_BACKEND", b.c_str());
#else
            setenv("OD_ANGLE_BACKEND", b.c_str(), 1);
#endif
            InitWindow(m_screenW, m_screenH, title);
            if (IsWindowReady()) {
                TraceLog(LOG_INFO, "ANGLE: rendering through %s", b.c_str());
                break;
            }
            TraceLog(LOG_WARNING, "ANGLE: %s is not available here, trying the next backend", b.c_str());
        }
    }
#else
    InitWindow(m_screenW, m_screenH, title);
#endif
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(__FreeBSD__) || defined(__OpenBSD__) || \
    defined(__NetBSD__) || defined(__sun) || defined(__HAIKU__)
    // THE WINDOW ICON. Windows takes it from the .exe's resource and macOS from
    // the app bundle; a Linux or BSD window has neither, so it is set here. On
    // X11 that is _NET_WM_ICON; on Wayland SDL3 sends it over
    // xdg-toplevel-icon, which KDE Plasma 6 shows in the title bar and task
    // bar (GNOME does not implement it and goes by the app id above). 256px:
    // the 1024px original is 4 MB of pixels to hand a compositor that will
    // scale it to 32 anyway. Desktop systems only, named: the console and DOS
    // ports stub SetWindowIcon out and should not decode a 1024px PNG for it.
    if (IsWindowReady()) {
        Image icon = LoadImage((m_dataDir + "Icon/icon.png").c_str());
        if (icon.data) {
            ImageFormat(&icon, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            ImageResize(&icon, 256, 256);
#if defined(OD_DESKTOP_SDL)
            // raylib's SDL SetWindowIcon describes RGBA8 pixels with the masks
            // R=0xFF000000 ... A=0x000000FF, which is a PACKED format: on a
            // little-endian CPU SDL reads the bytes back to front, so red and
            // alpha trade places, and green and blue. Measured against SDL
            // 3.2 on KWin 6.4: r200 g50 b10 a255 arrived as r255 g10 b50 a200.
            // Reversing each pixel first lands it the right way round. GLFW
            // takes plain RGBA bytes and needs none of this.
            {
                const uint32_t one = 1u;
                if (*reinterpret_cast<const unsigned char*>(&one) == 1u) {
                    auto* p = static_cast<unsigned char*>(icon.data);
                    for (int i = 0, n = icon.width * icon.height; i < n; ++i, p += 4) {
                        std::swap(p[0], p[3]);
                        std::swap(p[1], p[2]);
                    }
                }
            }
#endif
            SetWindowIcon(icon);
            UnloadImage(icon);
        }
    }
#endif
    if (getenv("OD_DPI_PROBE")) {
        const Vector2 sc = GetWindowScaleDPI();
        printf("[DPI] highdpi_flag=%d  scale=%.2f,%.2f  screen=%dx%d  render=%dx%d  monitor=%dx%d\n",
               IsWindowState(FLAG_WINDOW_HIGHDPI) ? 1 : 0,
               sc.x, sc.y, GetScreenWidth(), GetScreenHeight(),
               GetRenderWidth(), GetRenderHeight(),
               GetMonitorWidth(GetCurrentMonitor()), GetMonitorHeight(GetCurrentMonitor()));
    }

#if defined(PLATFORM_ANDROID)
    // AFTER InitWindow, AND IT MUST BE. raylib does not have an asset manager
    // until InitWindow calls InitAssetManager, and android_fopen locks a mutex
    // inside it without checking -- so extracting any earlier is not a silent
    // failure, it is a SIGSEGV in pthread_mutex_lock on the first asset read.
    // Verified on the emulator: crash in android_fopen <- LoadFileData <-
    // odFile::readAll <- extractAssetsOnce <- Game::init, before a window ever
    // appeared.
    //
    // AN APK'S ASSETS CANNOT BE LISTED, and an APK cannot be written to. The
    // save browser, the map browser and the mod list all walk directories, and
    // settings and saves have to go somewhere, so everything the game ships is
    // copied out to internal storage the first time this build runs and the
    // whole game then works against an ordinary filesystem. See OdFile.h.
    //
    // The stamp is the version string, so installing an update re-extracts
    // rather than leaving the player on the previous release's maps and model.
    odFile::extractAssetsOnce(OD_VERSION_STRING);
    // RELATIVE, DELIBERATELY. android_fopen resolves a name itself: it tries
    // AAssetManager first and otherwise prepends the app's internal storage
    // path. Handing it an ABSOLUTE path therefore produces
    // /data/.../files//data/.../files/STDmaps/map.odmap and every open fails --
    // verified on the emulator, where the extraction reported 798 files written
    // and the game then could not read one of them.
    //
    // Empty means "STDmaps/map.odmap" reaches the APK asset directly, and
    // anything the game has WRITTEN shadows it out of internal storage, which
    // is what saves and settings need.
    m_dataDir = "";
    // AND MAKE INTERNAL STORAGE THE WORKING DIRECTORY.
    //
    // Relative paths fix file OPENS, because android_fopen resolves them
    // itself. They do not fix anything that asks the FILESYSTEM a question:
    // DirectoryExists("fonts") is how this game locates its data folder, and an
    // APK's assets are not a directory, so that probe failed and the game
    // carried on believing it had no fonts, maps or audio. Enumeration -- the
    // save browser, the map browser -- has the same problem.
    //
    // chdir into the extracted copy and both work: relative opens still reach
    // the APK through android_fopen, and everything that walks the filesystem
    // now walks a real one containing everything the game ships.
    if (::chdir(odFile::writableRoot("").c_str()) != 0)
        TraceLog(LOG_WARNING, "could not chdir to internal storage");
    TraceLog(LOG_INFO, "working directory: %s", GetWorkingDirectory());

#endif  // PLATFORM_ANDROID: asset extraction and working directory

    // ── How much bigger the interface can be made without losing any of it ──
    //
    // Magnifying the UI shrinks the LOGICAL canvas it lays out in, so scale is
    // bought with content. Measured on the emulator: a 1.25x scale on a
    // 900-row screen left 720 logical rows, and the main menu -- nine items --
    // ran off the bottom with "Load .odstate" gone entirely.
    //
    // So the bound is what the layout needs, not what the pixels allow.
    // UI_MIN_ROWS is the shortest logical canvas every screen still fits in;
    // the scale is whatever is left over above that. A 900-row display gets
    // 1.0 and looks exactly as it did before, a 1080-row phone gets 1.2, a
    // 1440-row tablet 1.6 -- and none of them lose a menu item.
    //
    // This is a bound, not a solution. On a six-inch phone 1.2x is still small
    // type, and going further needs the layouts themselves to adapt (scrolling
    // lists, reflowed panels) rather than a single magnifying glass over all of
    // them. See the Android task.
    //
    // ── ANDROID AND WEB SHARE THIS; A NATIVE DESKTOP DOES NOT ──
    //
    // On both, GetScreenHeight() is in DEVICE pixels: the web build sizes the
    // canvas backing store to innerHeight x devicePixelRatio (odFitCanvasJS,
    // top of this file). So a 2x laptop in a browser lays the UI out against
    // ~1600 rows and every panel and glyph comes out half-size -- reported on a
    // Retina MacBook, where the previous "1.0 for web" left the interface tiny.
    // A native desktop keeps LOGICAL coordinates (raylib's HIGHDPI leaves the
    // ortho in logical units), so its layout is already the right physical size
    // and the base scale stays 1.0, the player's to raise.
    {
        constexpr float UI_MIN_ROWS = 900.0f;
        const float rows = (float)::GetScreenHeight();
        float want = (rows > 0.0f) ? rows / UI_MIN_ROWS : 1.0f;
        if (want < 1.0f) want = 1.0f;      // never shrink; small screens keep 1:1
        if (want > 2.5f) want = 2.5f;
#if defined(PLATFORM_ANDROID) || defined(__EMSCRIPTEN__)
        m_uiScaleBase = want;
#else
        (void)want;                        // desktop asks for nothing; see above
        m_uiScaleBase = 1.0f;
#endif
    }
    applyUiScale();
    TraceLog(LOG_INFO, "ui scale: %.2f (%.0f device rows, %.0f logical)",
             odUi::scale(), (float)::GetScreenHeight(),
             (float)::GetScreenHeight() / odUi::scale());

    odPalette::setMode(m_config.colourBlindMode);
    applyAccessibility();

    // InitWindow cannot fail loudly -- it returns void, logs a warning, and
    // leaves the process running with no window and no GL context. Everything
    // after this point then dereferences state that was never created, so the
    // first symptom is a SEGMENTATION FAULT several calls later with nothing
    // in it that names the real problem.
    //
    // This is not only a CI concern. A machine with no GPU driver, a broken
    // one, an unsupported OpenGL version, or a remote session with no
    // compositor all land here, and "it crashes on launch" is the worst
    // possible way to tell somebody their graphics stack cannot run the game.
    if (!IsWindowReady()) {
        // i18n-ignore: printed before a window, a font or a language exists.
        static const char* kNoWindow =
            "OpenDoctrines could not open a window.\n\n"
            "The graphics driver did not provide an OpenGL 3.3 context. That "
            "usually means no GPU driver, a headless session with no display, "
            "or a remote desktop or virtual machine that does not forward "
            "OpenGL.";
        LoadLog() << kNoWindow << "\n";

        // ...and on Windows, say it somewhere a player can actually see.
        //
        // The Windows build is a GUI-subsystem binary, which means it has no
        // console attached and the line above goes nowhere at all. The effect
        // is that the one failure most in need of an explanation was the one
        // nobody could read: the player double-clicks the game and NOTHING
        // happens. No window, no error, no crash dialog -- indistinguishable
        // from the executable being corrupt.
        //
        // A message box needs no console, no log file and no instructions.
        // Redirecting stdout to a file does reach this text, but only if you
        // already know to try, which is precisely the knowledge somebody hitting
        // this does not have.
#ifdef _WIN32
        odFatalDialog("OpenDoctrines", kNoWindow);
#endif
        return false;
    }
#ifdef _WIN32
    // The window exists, so the interceptor has done its job. Hand logging back
    // to raylib's default, which the console redirect below then picks up --
    // the callback writes to C stderr and would bypass it.
    SetTraceLogCallback(nullptr);
#endif
    SetExitKey(0);
    m_dpiScale = pointerScale();

    // Redirect stdout/stderr to in-game console
    m_consoleBuf = new ConsoleBuf(this);
    m_origCout = std::cout.rdbuf(m_consoleBuf);
    m_origCerr = std::cerr.rdbuf(m_consoleBuf);
    // LoadLog does not go through std::cout, so the console has to be told
    // about it separately or the in-game console goes silent.
    //
    // Straight into the streambuf, NOT through std::cout: routing it back
    // through the stream would put the formatting layer -- the very thing
    // LoadLog exists to avoid -- back under every log line, and the web build
    // trapped again the moment it did.
    // addConsoleLine directly: a plain member call. Going through the
    // streambuf instead put a virtual dispatch under every log line and the
    // web build trapped on it, which is the same class of failure LoadLog
    // exists to avoid.
    s_consoleOwner = this;
    LoadLog::setSink([](const char* line) {
        if (!s_consoleOwner) return;
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        if (!l.empty()) s_consoleOwner->addConsoleLine(l);
    });

    // Audio comes up here rather than at the end of init(): it depends on
    // nothing below -- not the map, not the fonts -- and anything down there
    // that fails would otherwise take the sound down with it. After the console
    // redirect, so the device report lands in the in-game console too. A
    // machine with no output device leaves this silent and carries on.
    Audio::setOutputChoice(m_config.audioBackend, m_config.audioDevice);
    Audio::get().init(m_dataDir);
    applyVolumes(m_config);

    // The account service. An empty issuer means this build offers no sign-in,
    // which the Account screen reports rather than failing at a request.
    AccountClient::get().init(m_config.accountIssuer, m_dataDir + "account.json");

    // Restore the session NOW, not on the first visit to the Account screen.
    // It runs on a worker, so it costs nothing here -- and hosting before ever
    // opening that screen used to publish an EMPTY nickname, which is why the
    // host's own row in its own lobby read "someone".
    AccountClient::get().bootstrap();

    // Menu themes (.odmenu): the set in data/menus/ and the one in use.
    initMenuThemes();

    // The page cannot know what the player chose until it is told, and the
    // setting is loaded by now. Pushed again whenever it is toggled, so
    // switching it off takes effect immediately rather than at next launch.
    odUsagePushConsent(m_config);

#ifndef __EMSCRIPTEN__
    {
        int mon = GetCurrentMonitor();
        int mw = GetMonitorWidth(mon);
        int mh = GetMonitorHeight(mon);
        // NEVER LARGER THAN THE SCREEN. The default window is 1600x900 and a
        // Steam Deck's panel is 1280x800, so on the Deck's desktop -- and on
        // any small laptop -- the window opened past the screen's edges and
        // was centred at a negative position, its title bar and the bottom of
        // the interface out of reach. A window that does not fit is shrunk to
        // 90% of the screen, keeping its shape; one that fits is left alone.
        if (mw > 0 && mh > 0 && (m_screenW > mw || m_screenH > mh)) {
            const float k = std::min(0.9f * mw / m_screenW, 0.9f * mh / m_screenH);
            m_screenW = std::max(640, (int)(m_screenW * k));
            m_screenH = std::max(400, (int)(m_screenH * k));
        }
        SetWindowSize(m_screenW, m_screenH);
        SetWindowSize(m_screenW, m_screenH);
        PollInputEvents();
        SetWindowPosition((mw - m_screenW) / 2, (mh - m_screenH) / 2);
    }
#else
    // THE CANVAS HAS THREE SIZES AND THEY MUST ALL BE THE SAME ONE.
    //
    //   canvas.width/height   the backing store raylib renders into
    //   canvas.style          the CSS box the browser paints it in
    //   GetScreenWidth()      what the game lays its UI out against
    //
    // shell.html asks for width:100vw;height:100vh, which sets only the CSS
    // box. The backing store keeps whatever size it was created at, so the
    // browser stretches one onto the other -- per axis, by different amounts.
    // Emscripten then converts every mouse event by canvas.width/rect.width,
    // so the pointer is scaled by those same two different factors. Measured
    // on a stretched canvas: a click at CSS (300,445) reached the game as
    // (1083,743) -- x multiplied by 3.61, y by 1.67. The player clicks a menu
    // item and the game hit-tests somewhere else entirely, which is the click
    // offset.
    //
    // Fixing the CSS alone would leave the render distorted; fixing the
    // backing store alone would leave it mismatched again on the next resize.
    // So all three are set together, here and on every resize.
    odFitCanvasToWindow();

    // Gives the network layer something to repaint with while it blocks the
    // frame thread. See odAccountWaitFrame() above.
    g_waitHookGame = this;
    netSetWaitHook(&Game::odAccountWaitFrame);

    // Closing the tab is how a web player loses everything, and nothing about
    // the game says so: data/ is a MEMFS that exists only while the page does,
    // so saving "works", reports success, and is gone on reload. This is the
    // one moment it can still be said.
    //
    // The text is the browser's, not ours -- every current browser replaced the
    // page-supplied message with a generic one years ago, to stop pages using
    // it to bully people into staying. Setting returnValue is what still asks
    // for the prompt at all. Browsers also require the player to have
    // interacted with the page first, so this cannot fire on a tab nobody
    // touched. Both are why the dialog is a warning and .odstate is the actual
    // answer.
    // Silence the music before the dialog appears, and only then ask for it.
    //
    // Audio::pump() explains why a stalled main thread loops a fragment of a
    // track: the web build has no threads, so miniaudio's drain callback runs
    // on the same thread, and the browser replays whatever it last received.
    // pump() fixes that for OUR blocking loops by yielding to the browser.
    //
    // It cannot fix this one. A beforeunload dialog blocks the main thread from
    // outside: no game code runs at all while it is up, so there is nothing left
    // that could yield, and the last fragment loops under the dialog for as long
    // as the player reads it. The only moment left to act is this handler, which
    // runs BEFORE the browser shows the prompt.
    //
    // Suspending the AudioContext stops the graph rather than starving it, so
    // the result is silence instead of a stuck loop. Only contexts that were
    // actually running are touched, and only those are resumed, so a device the
    // game had already suspended stays that way. If the player cancels, focus
    // comes back to the page and the music resumes where it left off.
    emscripten_run_script(
        "window.__odSuspendedAudio=[];"
        "window.__odAudioSuspend=function(){try{"
        "var d=(window.miniaudio&&window.miniaudio.devices)||[];"
        "window.__odSuspendedAudio=[];"
        "for(var i=0;i<d.length;i++){var x=d[i];"
        "if(x&&x.webaudio&&x.webaudio.state==='running'){"
        "x.webaudio.suspend();window.__odSuspendedAudio.push(x.webaudio);}}"
        "}catch(e){}};"
        "window.__odAudioResume=function(){try{"
        "var s=window.__odSuspendedAudio||[];"
        "for(var i=0;i<s.length;i++){s[i].resume();}"
        "window.__odSuspendedAudio=[];"
        "}catch(e){}};"
        "window.addEventListener('beforeunload',function(e){"
        "window.__odAudioSuspend();"
        "e.preventDefault();e.returnValue='';return '';});"
        "window.addEventListener('focus',function(){window.__odAudioResume();});"
        "document.addEventListener('visibilitychange',function(){"
        "if(!document.hidden)window.__odAudioResume();});"
    );

    // KNOWN BUG: on first load the game renders into a ~400x300 corner of a
    // full-size canvas, and becomes correct the moment the window is resized.
    //
    // The mechanism is now understood, and odFitCanvasToWindow() acts on it --
    // read the note there before touching this. In short: the canvas was never
    // wrong, raylib's GL viewport was, and SetWindowMinSize() is the only
    // public call that reaches the code which moves it.
    //
    // NOT CONFIRMED FIXED, and that is worth stating plainly rather than
    // leaving the next person to assume. The symptom would not reproduce in
    // Chromium at all: a plain page, a reload, and an iframe started at
    // 400x300 and grown to 1000x700 after load -- the itch shape -- all
    // rendered correctly WITHOUT the change, canvas framebuffer, CSS box and
    // window.innerWidth agreeing at every step. So the fix is reasoned rather
    // than demonstrated, and whoever sees the bug in the wild is the one who
    // can say whether it worked. If it recurs, the next thing to learn is
    // which browser and which embed show it, because this machine could not.
    //
    // What has been ruled out, so a later attempt does not start from zero:
    //   - the canvas element is fine. The framebuffer is the CSS box times
    //     devicePixelRatio and the CSS box tracks window.innerWidth/innerHeight
    //     (see odFitCanvasJS); the two follow each other by construction.
    //   - SetWindowSize() is glfwSetWindowSize() on web and touches no
    //     viewport, which is why calling it here changed nothing.
    //   - a synthetic 'resize' event is untrusted and never reaches raylib's
    //     EmscriptenResizeCallback. A real user resize does, and works.
    m_screenW = GetScreenWidth();
    m_screenH = GetScreenHeight();
    TraceLog(LOG_INFO, ("[OD] GetScreen: " + std::to_string(GetScreenWidth()) + "x" + std::to_string(GetScreenHeight())).c_str());
    TraceLog(LOG_INFO, ("[OD] m_screen: " + std::to_string(m_screenW) + "x" + std::to_string(m_screenH)).c_str());
#endif

    // UNDER GAMESCOPE, FULLSCREEN. Gamescope -- the compositor of a Steam
    // Deck's Game Mode, and of SteamOS on anything -- shows one game at a time
    // across the whole panel, so a window there is only ever scaled up from
    // whatever size it asked for: 1600x900 drawn and then squeezed onto
    // 1280x800. Fullscreen draws at the panel's own resolution instead. Not
    // written to the config: the same install started from the Deck's
    // desktop, or on a PC, keeps the player's own choice.
    const bool underGamescope =
        getenv("GAMESCOPE_WAYLAND_DISPLAY") != nullptr ||
        (getenv("XDG_CURRENT_DESKTOP") && std::strcmp(getenv("XDG_CURRENT_DESKTOP"), "gamescope") == 0);
    if (m_config.fullscreen || underGamescope) {
        int mon = GetCurrentMonitor();
        m_windowedW = m_screenW;
        m_windowedH = m_screenH;
        m_windowedX = (int)GetWindowPosition().x;
        m_windowedY = (int)GetWindowPosition().y;
        SetWindowState(FLAG_WINDOW_UNDECORATED);
        m_screenW = GetMonitorWidth(mon);
        m_screenH = GetMonitorHeight(mon);
        SetWindowSize(m_screenW, m_screenH);
        SetWindowPosition(0, 0);
    }
    // The size the window settled on, after fitting and fullscreen -- the
    // [DPI] line above is from before either. Not its position: raylib's copy
    // of that is only refreshed by a window event, and printed here it still
    // says where the window was before it was moved.
    if (getenv("OD_DPI_PROBE"))
        printf("[WINDOW] %dx%d  fullscreen=%d gamescope=%d  monitor=%dx%d\n",
               m_screenW, m_screenH,
               (m_config.fullscreen || underGamescope) ? 1 : 0, underGamescope ? 1 : 0,
               GetMonitorWidth(GetCurrentMonitor()), GetMonitorHeight(GetCurrentMonitor()));

    // Budget first: applyFpsTarget reads it, so setting it afterwards would
    // leave the first frames running unthrottled.
    setResourceBudget(m_config.resourceBudget);
    applyFpsTarget(m_config.fpsTarget);
    // Open the CPU-budget window HERE rather than at the first throttle call.
    // Everything before that first call -- window creation, loading, generating
    // the first map -- is real CPU this process spent, and starting the clock
    // afterwards silently exempted it. On a short run that exemption was the
    // whole remaining gap between the budget and the measured share.
    m_budgetEpochWall = GetTime();
    m_budgetEpochCpu = processCpuSeconds();

    initMenuBackground();

    srand((unsigned int)time(nullptr));

    // Cache default raylib font reference
    m_defaultFont = GetFontDefault();

    // THE LANGUAGE BEFORE THE ATLAS, because the atlas is built out of it.
    //
    // A language whose file has gone missing falls back to English rather than
    // to a half-translated interface, and the config is corrected so the next
    // run does not try again and print the same complaint.
    // Called even for English, which needs no file: the glyph list it builds
    // carries every language's own name for the picker, and skipping the call
    // left an English build with no 日本語 in the atlas to offer.
    // What campaigns say, in their own archives and in the cards of the
    // Campaigns list, has to be drawable too; see setExtraTextSource.
    od::i18n::setExtraTextSource([](const std::string& code, const std::string& dataDir) {
        std::vector<std::string> out;
        const std::string index = odFile::readAll(dataDir + "STDmaps/campaigns_index.json");
        if (index.empty()) return out;
        try {
            for (const auto& e : nlohmann::json::parse(index)) {
                if (e.contains("i18n") && e["i18n"].contains(code)) out.push_back(e["i18n"][code].dump());
                const std::string zipData = odFile::readAll(dataDir + "STDmaps/" + e.value("filename", ""));
                mz_zip_archive zip{};
                if (zipData.empty() || !mz_zip_reader_init_mem(&zip, zipData.data(), zipData.size(), 0)) continue;
                const std::string lang = "lang/" + code + ".json", dlg = "dialog/" + code + "/";
                for (mz_uint i = 0, n = mz_zip_reader_get_num_files(&zip); i < n; ++i) {
                    char name[512];
                    mz_zip_reader_get_filename(&zip, i, name, sizeof name);
                    const std::string nm = name;
                    if (nm != lang && nm.compare(0, dlg.size(), dlg) != 0) continue;
                    size_t sz = 0;
                    if (void* d = mz_zip_reader_extract_to_heap(&zip, i, &sz, 0)) {
                        out.emplace_back((const char*)d, sz);
                        mz_free(d);
                    }
                }
                mz_zip_reader_end(&zip);
            }
        } catch (...) {
            LoadLog() << "[i18n] campaigns_index.json is unreadable; campaign text may lack glyphs" << std::endl;
        }
        return out;
    });
    const std::string want = m_config.language.empty() ? "en" : m_config.language;
    if (!od::i18n::setLanguage(want, m_dataDir)) {
        LoadLog() << "  falling back to English" << std::endl;
        m_config.language = "en";
        od::i18n::setLanguage("en", m_dataDir);
    }

    // The atlas the interface is drawn from, built for the language it is in.
    // See reloadFonts(): the glyph list is no longer fixed, because a fixed one
    // cannot spell 日本語.
    reloadFonts();

    loadCredits();
    // The line beside the title, and whether anything falls past it today.
    // Beside loadCredits() because both are menu furniture read once from the
    // data directory, and both must be harmless if the file is missing.
    loadSplashes();

    // Reaches the browser console too: emscripten routes stdout to console.log,
    // which is why none of these need an emscripten_run_script of their own.
    LoadLog() << "OpenDoctrines initialized. " << m_screenW << "x" << m_screenH << std::endl;
    m_running = true;
    m_currentScreen = SCREEN_SPLASH;
    m_splashTimer = 0.0f;
    initMenuBackground(); // ready so the splash's fade-out can reveal it
    m_menuBgScroll = 0;
    // After AccountClient::init above: the tracker asks it who is signed in.
    achInit();
    return true;
}

/**
 * Build the text atlas for the language the game is currently in.
 *
 * WHY THIS IS NOT A FIXED LIST ANY MORE. It used to rasterise Latin, Latin
 * Extended-A and Cyrillic -- about six hundred codepoints chosen once, for
 * licence text -- and a Japanese or Chinese interface drawn with that is a
 * screen of empty boxes. od::i18n::glyphs() answers with those same ranges
 * PLUS every character that actually occurs in the loaded language file, so a
 * language costs exactly the glyphs it uses and nothing pays for scripts it
 * does not write in.
 *
 * Called again whenever the language changes. The old atlas is unloaded here
 * rather than left to leak: it is a texture per language change, and a player
 * trying all fourteen would otherwise leave fourteen of them on the card.
 */
/**
 * Change the interface language, for good.
 *
 * Three things have to move together and this is the only place they do: the
 * table the words come from, the atlas they are drawn with, and the config so
 * the choice survives the game being closed. Doing any one of them without the
 * others gives a player either boxes or a language that forgets itself.
 */
/// Where the language tab's list lives. Asked by both the drawing and the
/// clicking, because two copies of this arithmetic is one copy too many.
Rectangle Game::settingsLanguageArea() const {
    const float w = std::min(760.0f, (float)m_screenW - 120.0f);
    return {(m_screenW - w) * 0.5f, 200.0f, w, (float)m_screenH - 260.0f};
}

bool Game::applyLanguage(const std::string& code) {
    if (code == od::i18n::language()) return true;
    if (!od::i18n::setLanguage(code, m_dataDir)) return false;
    reloadFonts();
    // The map's own writing. Country labels are computed once from the name
    // and then drawn from that copy, so a language change has to redo them or
    // the map stays in the alphabet it was loaded in while every panel around
    // it changes. Only when there is a world; on the menu there are none.
    if (m_renderer && !m_countryLabels.empty()) {
        computeCountryLabels();
        m_renderer->setCountryLabels(&m_countryLabels);
    }
    m_config.language = code;
    m_config.save(m_configPath);
    return true;
}

void Game::applyUiScale() {
    // ── A SCALE IS BOUGHT WITH ROOM, SO IT STOPS WHERE THE ROOM RUNS OUT ──
    //
    // Every panel lays out in the physical height divided by the scale. At
    // UI Scale 2 in a 720-row browser window that is 360 rows, and the sidebar
    // alone needs more: it ran off the top and the bottom (GitHub issue #17).
    // So the scale is held to what leaves at least kMinLogicalRows to lay out
    // in -- 720, the smallest window the desktop layout is built for -- and
    // never below 1, so a small window is never shrunk. Recomputed on every
    // resize, so a bigger window gets the asked-for scale back.
    constexpr float kMinLogicalRows = 720.0f;
    const float physicalRows = (float)GetScreenHeight() * odUi::scale();
    const float roomFor = std::max(1.0f, physicalRows / kMinLogicalRows);
    odUi::setScale(std::min(m_uiScaleBase * m_config.uiScale, std::max(m_uiScaleBase, roomFor)));
    // Push the active interface skin to the process-wide slot free draw helpers
    // read (drawButton etc.). Harmless to redo here; 1.4.0b's settings picker
    // will also call setActiveTheme on apply so a style change needs no resize.
    odUi::setActiveTheme(themeOf(m_config));
    m_screenW = GetScreenWidth();
    m_screenH = GetScreenHeight();
}

// U+XXXX rather than a decimal, because a codepoint written in decimal is a
// codepoint nobody can look up. LoadLog has no hex manipulator -- it is
// deliberately not an iostream; see util/LoadLog.h.
static std::string odCodepointName(int cp) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out = "U+";
    for (int shift = 12; shift >= 0; shift -= 4) out += kHex[(cp >> shift) & 0xF];
    return out;
}

// Characters that draw nothing even in a font that has them, and so are no
// evidence either way about coverage.
//
// U+00A0 is the one that mattered: a no-break space is a space, unifont gives
// it no outline and no advance, and every language's glyph list contains one --
// so before it was listed here EVERY language, English included, was reported
// one glyph short of covered. On the web that is an 11 MB download triggered
// for a character nobody can see.
static bool odIsBlankCodepoint(int cp) {
    if (cp <= 0x20) return true;                      // control codes and space
    // DEL and the C1 controls. Unifont draws a HEX BOX for every one of them,
    // which is a replacement glyph and not coverage -- so counting them as
    // present is the exact false reading this function exists to stop.
    if (cp == 0x7F) return true;                      // DEL
    if (cp >= 0x80 && cp <= 0x9F) return true;        // C1 controls
    if (cp == 0x00A0) return true;                    // no-break space
    if (cp == 0x00AD) return true;                    // soft hyphen
    if (cp >= 0x2000 && cp <= 0x200F) return true;    // spaces, zero-width, marks
    if (cp >= 0x2028 && cp <= 0x202E) return true;    // separators, bidi controls
    if (cp == 0x2060 || cp == 0xFEFF) return true;    // word joiner, BOM
    if (cp == 0x3000) return true;                    // ideographic space
    return false;
}

// How many of the codepoints an atlas was asked for the font could not supply.
//
// raylib fills a GlyphInfo from stbtt ONLY when the codepoint is in the file --
// rtext.c guards the whole thing with `if (index > 0)` and has a standing TODO
// where the fallback glyph would go -- so a character the font has never heard
// of arrives here exactly as it was zero-initialised: no advance, no pixels.
// GenImageFontAtlas then copies that zero width straight into recs[].
//
// BOTH are tested, because either alone has an innocent reading. A combining
// mark -- a Devanagari matra, say -- is real and carries pixels but advances
// the pen by nothing. An atlas that runs out of room zeroes the RECTS of the
// glyphs it could not place, which were really there. Only the pair means the
// file has nothing to draw.
//
// Codepoints that are legitimately blank are skipped rather than counted as
// evidence, or every language would look uncovered.
static int odFontGlyphsMissing(const Font& f, const std::vector<int>& want,
                               const std::vector<int>& only,
                               int* firstMissing = nullptr) {
    if (f.glyphs == nullptr || f.recs == nullptr) return 0;
    // BY CODEPOINT, NOT BY POSITION. A merged atlas (odLoadMergedFont) keeps
    // one entry per requested codepoint with a missing one zeroed in place, but
    // raylib 6's LoadFontEx -- the fallback below -- packs only the glyphs the
    // face has, so position i is no longer codepoint i. Asking "does the atlas
    // hold a drawn glyph for this value" is right for both.
    std::unordered_set<int> drawn;
    drawn.reserve((size_t)f.glyphCount);
    for (int i = 0; i < f.glyphCount; ++i)
        if (f.glyphs[i].advanceX != 0 || f.recs[i].width != 0) drawn.insert(f.glyphs[i].value);
    int missing = 0;
    for (const int cp : want) {
        if (odIsBlankCodepoint(cp)) continue;
        // `only` is sorted; `want` is not, so this is a search.
        if (!std::binary_search(only.begin(), only.end(), cp)) continue;
        if (!drawn.count(cp)) {
            if (firstMissing && missing == 0) *firstMissing = cp;
            ++missing;
        }
    }
    return missing;
}

// ── ONE ATLAS OUT OF TWO FACES ───────────────────────────────────────────────
//
// WHY. Unifont is a BITMAP face -- a 16x16 cell per glyph, one pixel of stem --
// and the interface asks for 12 px, 13 px, 20 px. Two rounds of work went into
// making that legible and neither could: point filtering deleted the strokes,
// bilinear smeared them, and rasterising the atlas at 32 produced a sharper
// copy of the same hairlines. "The characters are so thin that it is basically
// unreadable, especially when buttons are small enough" is not a filter setting
// or an atlas size. It is the FACE.
//
// Unifont is here for COVERAGE, which is the one thing it is extraordinary at:
// it has the whole BMP, which is why Japanese, Chinese and Korean draw at all.
// DejaVuSans has been sitting in the same directory the whole time as the
// if-nothing-loads fallback, and it covers every Latin, Cyrillic, Greek,
// Armenian, Georgian and Vietnamese language in the game as real outlines with
// real stem weights, rasterised at whatever size is asked for.
//
// SO BOTH, AND PER GLYPH. The alternative considered first was to pick one file
// per language, and it fails in the picker: a Ukrainian session draws every
// other language's name in its own script, so choosing DejaVu for Ukrainian
// blanks the Japanese, Chinese and Korean entries -- a regression, measured, in
// the one screen whose whole job is to be readable to somebody who cannot read
// the current language. Merging has no such case: each codepoint is drawn by
// whichever face has it, the atlas is one Font, and not one call site changes.
//
// This is what LoadFontEx does, with a second pass in the middle. Faithful to
// rtext.c's own sequence -- the padding, the atlas, and re-pointing each glyph
// image into it -- because the Font handed back is used by raylib's own
// drawing and measuring code and has to be the shape those expect.
// ── ONE GLYPH PER REQUESTED CODEPOINT, IN ORDER ──
//
// Everything below reads LoadFontData's array as ALIGNED with the codepoints it
// asked for: entry i is codepoint i, and a codepoint the face does not have is
// an all-zero entry at its own index (that is how a missing glyph is found and
// then borrowed from the cover face). raylib 5.5 returned it that way. raylib
// 6.x does not: it stores only the glyphs the face HAS, packed, and reports how
// many in a new glyphCount argument -- so taken as it comes, every glyph after
// the first missing one would land on the wrong character and nothing would be
// missing any more. The new argument is the only reason that was a build error
// and not a garbled font.
//
// So it is realigned here. raylib fills its packed array walking the request in
// order and skipping only misses, which makes a lockstep walk exact, duplicates
// included. Allocated with MemAlloc so UnloadFontData frees it like its own.
static GlyphInfo* odLoadGlyphsAligned(const unsigned char* data, int dataSize, int size,
                                      const int* codepoints, int n) {
    int got = 0;
    GlyphInfo* packed = LoadFontData(data, dataSize, size, codepoints, n, FONT_DEFAULT, &got);
    if (packed == nullptr) return nullptr;
    GlyphInfo* aligned = (GlyphInfo*)MemAlloc((unsigned int)(n * sizeof(GlyphInfo)));   // zeroed
    int k = 0;
    for (int i = 0; i < n; ++i) {
        if (k < got && packed[k].value == codepoints[i]) aligned[i] = packed[k++];
        else aligned[i].value = codepoints[i];   // missing: zero, as 5.5 left it
    }
    for (; k < got; ++k) UnloadImage(packed[k].image);   // never happens; never leaks
    MemFree(packed);
    return aligned;
}

static Font odLoadMergedFont(const std::string& primaryPath,
                             const std::string& coverPath,
                             int size, const std::vector<int>& codepoints,
                             int* fromCover = nullptr) {
    Font font{};
    if (fromCover) *fromCover = 0;
    const int n = (int)codepoints.size();
    if (n <= 0) return font;

    std::vector<int> cps = codepoints;
    int pSize = 0;
    unsigned char* pData = LoadFileData(primaryPath.c_str(), &pSize);
    if (pData == nullptr) return font;
    GlyphInfo* glyphs = odLoadGlyphsAligned(pData, pSize, size, cps.data(), n);
    UnloadFileData(pData);
    if (glyphs == nullptr) return font;

    // What the primary could not supply. raylib leaves a codepoint the file has
    // never heard of exactly as it was zero-initialised -- rtext.c guards the
    // whole fill with `if (index > 0)` -- so no advance and no pixels is the
    // signal, and it is the same pair odFontGlyphsMissing reads.
    std::vector<int> missing;
    std::vector<int> missingAt;
    for (int i = 0; i < n; ++i) {
        if (odIsBlankCodepoint(codepoints[i])) continue;
        if (glyphs[i].advanceX == 0 && glyphs[i].image.width == 0) {
            missing.push_back(codepoints[i]);
            missingAt.push_back(i);
        }
    }
    if (!missing.empty()) {
        int cSize = 0;
        unsigned char* cData = LoadFileData(coverPath.c_str(), &cSize);
        if (cData != nullptr) {
            GlyphInfo* cover = odLoadGlyphsAligned(cData, cSize, size, missing.data(),
                                                   (int)missing.size());
            UnloadFileData(cData);
            if (cover != nullptr) {
                for (size_t k = 0; k < missing.size(); ++k) {
                    const int i = missingAt[k];
                    UnloadImage(glyphs[i].image);
                    glyphs[i] = cover[k];
                    // The image moved rather than being copied, so the cover
                    // array must not free it underneath the atlas. Freeing a
                    // null data pointer is what UnloadFontData does with it.
                    cover[k].image.data = nullptr;
                }
                if (fromCover) *fromCover = (int)missing.size();
                UnloadFontData(cover, (int)missing.size());
            }
        }
    }

    font.baseSize = size;
    font.glyphCount = n;
    font.glyphs = glyphs;
    font.glyphPadding = 4;            // FONT_TTF_DEFAULT_CHARS_PADDING
    Image atlas = GenImageFontAtlas(font.glyphs, &font.recs, font.glyphCount,
                                    font.baseSize, font.glyphPadding, 0);
    font.texture = LoadTextureFromImage(atlas);
    // Each glyph's own image re-pointed into the atlas, exactly as LoadFontEx
    // leaves it: ImageDrawText reads them and a dangling one is a crash with no
    // connection to fonts in its backtrace.
    for (int i = 0; i < font.glyphCount; ++i) {
        UnloadImage(font.glyphs[i].image);
        const Rectangle r = font.recs[i];
        if (r.width <= 0 || r.height <= 0) {
            // A glyph with no ink (combining marks, zero-width joiners): it has
            // no pixels to copy, and asking raylib for a 0x0 cut-out only buys
            // an "ImageFromImage(), rectangle provided not valid" per glyph.
            font.glyphs[i].image = Image{};
            continue;
        }
        if (r.x < 0 || r.y < 0 || r.x + r.width > atlas.width || r.y + r.height > atlas.height)
            std::cerr << "  Font atlas: U+" << std::hex << font.glyphs[i].value << std::dec
                      << " lies outside the " << atlas.width << "x" << atlas.height << " atlas\n";
        font.glyphs[i].image = ImageFromImage(atlas, r);
    }
    UnloadImage(atlas);
    return font;
}

void Game::reloadFonts() {
    const std::vector<int>& want = od::i18n::glyphs();
    std::vector<int> codepoints = want;
    if (codepoints.empty()) {
        // Nothing has set a language yet -- the ranges the game has always had.
        for (int c = 32; c <= 255; ++c) codepoints.push_back(c);
        for (int c = 0x100; c <= 0x17F; ++c) codepoints.push_back(c);
        for (int c = 0x400; c <= 0x4FF; ++c) codepoints.push_back(c);
        for (int c : {0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0xA9, 0xAE})
            codepoints.push_back(c);
    }

    // FILTERED, NOT ENLARGED.
    //
    // Unifont is a 16-pixel bitmap font and the interface asks for 12, 13, 14,
    // 18, 20... Drawn from a 16-pixel atlas with point filtering, every size
    // that is not exactly 16 drops whole rows of pixels out of each glyph --
    // and what a row of pixels IS, in a 16-pixel Cyrillic face, is the bar of a
    // Б, the crossbar of a т, the dot of an і. The Ukrainian warning came out
    // reading "Ьільшу ... тох ... буду⌐ь", which is not a missing glyph or a
    // bad translation: it is the right glyph with its thin strokes deleted by
    // the scaler, and it took a screenshot to see.
    //
    // The fix WAS the filter, and it stopped being the whole of it. Bilinear
    // on a 16-pixel atlas does not drop the strokes any more -- it blends them
    // -- but blending is what "blurry on a big display" means, and that is the
    // complaint now: at 20 px, and again at whatever the framebuffer scales it
    // by, every glyph is a 16-pixel bitmap being smeared to fit.
    //
    // Rasterising at 32 was tried before and reverted, and the reason it was
    // reverted is worth keeping: it quadrupled EVERY atlas, and after a dozen
    // world loads the game wedged inside raylib's image conversion during a map
    // load. That is a real failure and this must not reproduce it.
    //
    // So the size is chosen against a BUDGET rather than set to a constant, and
    // the budget is the biggest atlas the game already builds. Measured, at 16:
    //
    //     de / uk / bg / tr / ar / hi / ur   ~900-1150 glyphs   1024x512   2 MB
    //     ko                                  1615 glyphs       1024x1024  4 MB
    //     ja                                  1956 glyphs       2048x1024  8 MB
    //
    // A language may have 32-pixel glyphs when they still fit inside that 8 MB
    // -- so Cyrillic, Latin, Greek, Arabic, Devanagari and Korean all sharpen,
    // and Japanese and Chinese, whose glyph sets are several times larger, stay
    // where they are. The guarantee is the point: NO ATLAS IS EVER BIGGER THAN
    // ONE THIS GAME ALREADY SHIPS, so no machine that can run the game today is
    // asked for memory it was not already asked for.
    //
    // MEASURED, NOT ESTIMATED. The first attempt predicted the packed size as
    // glyphs x (size + padding)^2 rounded to raylib's next power of two, and it
    // was wrong in the direction that matters: it cleared Japanese and Korean
    // for 32 and both came back at 2048x2048 -- 16 MB, twice the budget the
    // estimate existed to enforce. raylib's packer is simply less dense than
    // that arithmetic assumes, and modelling somebody else's packer is a thing
    // that is right until they change it.
    //
    // So the atlas is BUILT at 32, its real texture is measured, and if it
    // exceeds the budget it is thrown away and rebuilt at 16. That costs one
    // wasted build, at load, only for the languages that fall back -- and it
    // cannot be wrong about the number it is enforcing, because it is reading
    // the number rather than predicting it.
    constexpr int kAtlasBudgetBytes = 8 * 1024 * 1024;
    auto atlasBytes = [](const Font& f) {
        return (long long)f.texture.width * f.texture.height * 4;
    };
    int kAtlasSize = 32;

    // ─── WHICH FILE, AND WHY THERE ARE TWO ────────────────────────────────
    //
    // On every platform but the web, fonts/unifont.ttf is the whole 11 MB
    // font and there is nothing to decide. On the web it is a 147 KB SUBSET
    // (tools/subset_font.py) holding Latin, Greek, Cyrillic and punctuation --
    // which was the entire interface when that script was written, and stopped
    // being it when the game grew to twenty-one languages. Japanese, Chinese,
    // Korean and Arabic have not one glyph between them in that file, so
    // choosing one of them drew a screen of blanks: unreadable, and unreadable
    // in a way that hides the way back to a language you can read.
    //
    // So the whole font ships beside the page as unifont-full.ttf, out of the
    // preload, and is fetched the first time a language actually needs it --
    // the arrangement the scenarios, the music and the AI model already use.
    // Nobody who reads a Latin or Cyrillic script ever downloads it.
    //
    // ASKED OF THE FONT, NOT OF A LIST OF LANGUAGES. The alternative was a
    // table of "these codes need the big file", which is the kind of list that
    // is right on the day it is written; building the atlas and counting what
    // came back empty cannot go stale, and it reports a number worth logging.
    const std::string basePath = m_dataDir + "fonts/unifont.ttf";
    const std::string fullPath = m_dataDir + "fonts/unifont-full.ttf";

    // The outline face. Primary for every codepoint it has; unifont covers the
    // rest. See odLoadMergedFont.
    const std::string outlinePath = fontOutlinePath();

    Font built{};
    // Already here means already answered: a desktop install, or a web session
    // that fetched it earlier and should not ask twice.
    std::string fontPath = FileExists(fullPath.c_str()) ? fullPath : basePath;
    if (FileExists(fontPath.c_str())) {
        int covered = 0;
        built = odLoadMergedFont(outlinePath, fontPath, kAtlasSize, codepoints, &covered);
        if (built.texture.id > 0) {
            LoadLog() << "  Font: " << (codepoints.size() - (size_t)covered)
                      << " glyph(s) from DejaVuSans outlines, " << covered
                      << " from unifont" << std::endl;
        } else {
            // The merge needs BOTH files readable. If the outline font is not
            // there, unifont alone is what the game has always drawn with.
            built = LoadFontEx(fontPath.c_str(), kAtlasSize,
                               codepoints.data(), (int)codepoints.size());
        }
    }

    // MEASURED OVER THIS LANGUAGE'S OWN TEXT, not over the whole atlas.
    //
    // The atlas also carries every OTHER language's name, because the picker
    // writes each in its own script -- so asking "is the atlas fully covered"
    // answers no in an English session too, and answering it with an 11 MB
    // download would put that download in front of every visitor. The cost of
    // measuring the narrower set is that a CJK name in the picker stays blank
    // until somebody actually chooses that language; its flag and its English
    // name are drawn beside it, which is how it stays findable.
    if (built.texture.id > 0 && fontPath != fullPath &&
        !od::i18n::contentGlyphs().empty()) {
        int firstMissing = 0;
        const int missing = odFontGlyphsMissing(built, codepoints,
                                                od::i18n::contentGlyphs(), &firstMissing);
        if (missing > 0) {
            LoadLog() << "  Font: " << missing << " of " << codepoints.size()
                      << " glyphs for \"" << od::i18n::language()
                      << "\" are not in " << fontPath
                      << " (first " << odCodepointName(firstMissing) << ")" << std::endl;
            // BLOCKS while it downloads, and on a phone that is a few seconds
            // of a still screen. It is once per session, and the thing it is
            // replacing is a language the player cannot read at all.
            if (odEnsureAsset(fullPath)) {
                Font whole = odLoadMergedFont(outlinePath, fullPath, kAtlasSize,
                                              codepoints);
                if (whole.texture.id > 0) {
                    UnloadFont(built);
                    built = whole;
                    fontPath = fullPath;
                    LoadLog() << "  Font: fell back to the complete unifont"
                              << std::endl;
                } else {
                    // Better a subset that draws most of the interface than no
                    // atlas at all, so the one already built stays.
                    LoadLog() << "  Font: " << fullPath << " arrived but would "
                                 "not load; keeping the subset" << std::endl;
                }
            }
        }
    }

    // ── AND IF 32 COST TOO MUCH, IT IS NOT KEPT ──
    //
    // Checked after the fallback to the complete unifont above, because that is
    // the build whose size actually ships: the subset and the full font pack
    // differently, and measuring the one that gets thrown away would answer
    // about the wrong atlas.
    if (built.texture.id > 0 && kAtlasSize > 16 &&
        atlasBytes(built) > kAtlasBudgetBytes) {
        const long long was = atlasBytes(built);
        Font small = odLoadMergedFont(outlinePath, fontPath, 16, codepoints);
        if (small.texture.id > 0) {
            UnloadFont(built);
            built = small;
            kAtlasSize = 16;
            LoadLog() << "  Font atlas: 32 px would have cost "
                      << (was / (1024 * 1024)) << " MB for \""
                      << od::i18n::language() << "\"; kept 16 px" << std::endl;
        }
    }

    // LAST RESORT: unifont would not load at all. The outline font on its own
    // draws the interface and leaves CJK blank, which is worse than the merge
    // and far better than no atlas -- with no atlas, non-ASCII does not draw
    // ANYWHERE, including the language picker that is the way back out.
    if (built.texture.id == 0 && FileExists(outlinePath.c_str())) {
        fontPath = outlinePath;
        built = LoadFontEx(fontPath.c_str(), kAtlasSize, codepoints.data(), (int)codepoints.size());
    }
    if (built.texture.id == 0) {
        LoadLog() << "  No font could be loaded -- non-ASCII text will not draw" << std::endl;
        return;
    }
    SetTextureFilter(built.texture, TEXTURE_FILTER_BILINEAR);

    // Swap, THEN unload: odText and the dialogue box both hold the old one, and
    // unloading first leaves a frame drawn from a texture that is gone.
    const Font old = m_gameFont;
    m_gameFont = built;
    odText::setFont(m_gameFont);
    // The shaped-Devanagari pipeline, if this build has a shaper. Loaded once
    // and independent of the atlas above: it carries its own font and its own
    // glyph cache, because its glyphs are chosen by id rather than codepoint.
    odDeva::load(m_dataDir + "fonts/NotoSansDevanagari-Regular.ttf");
    // The shaped Arabic path for Urdu; same pipeline, right to left.
    odArab::load(m_dataDir + "fonts/NotoNaskhArabic-Regular.ttf");
    m_dialog.setFonts(m_defaultFont, m_gameFont);
    // ── AND THE MAP, which held the old one by value ──
    //
    // MapRenderer keeps its own copy of this Font for the country labels, and
    // only applyLanguage()'s two callers ever pushed it -- at load. So
    // changing language mid-session unloaded the atlas underneath it and left
    // the renderer drawing from a destroyed texture.
    //
    // The symptom was specific enough to be misleading: country names
    // VANISHED, but only in a language that is not written in ASCII. Latin
    // names survived because the label loop sends ASCII to GetFontDefault(),
    // which is always valid, and only reaches for this font on the first
    // non-ASCII codepoint -- so Ukrainian lost every label on the map and
    // German lost none.
    //
    // Here rather than in applyLanguage(): this is the function that
    // invalidates the font, so this is where handing out the new one cannot
    // be forgotten.
    if (m_renderer) m_renderer->setFallbackFont(m_gameFont);
    if (old.texture.id > 0 && old.texture.id != built.texture.id) UnloadFont(old);

    LoadLog() << "  Font atlas: " << built.glyphCount << " glyphs for \""
              << od::i18n::language() << "\"" << std::endl;
    // The two numbers that decide whether this is sharp and whether it fits.
    LoadLog() << "  Font atlas: rasterised at " << kAtlasSize << " px, "
              << built.texture.width << "x" << built.texture.height << " ("
              << (atlasBytes(built) / (1024 * 1024)) << " MB)" << std::endl;
    if (getenv("OD_DPI_PROBE"))
        printf("[FONTATLAS] lang=%s size=%d glyphs=%d texture=%dx%d (%.1f MB rgba)\n",
               od::i18n::language().c_str(), kAtlasSize, built.glyphCount,
               built.texture.width, built.texture.height,
               built.texture.width * built.texture.height * 4.0 / (1024.0 * 1024.0));

    // The atlas just changed. Re-point DrawText's default at whichever font the
    // player chose. MUST be after the UnloadFont(old) above: if readableFont is
    // on, the default was pointing at the font just freed, and this re-aims it
    // at the fresh m_gameFont before anything draws.
    applyFontStyle();
}

// Added to raylib by tools/patch_raylib_default_font.py; not in raylib.h. C
// linkage, because raylib is compiled as C.
extern "C" void SetFontDefault(Font font);

void Game::applyFontStyle() {
    // m_defaultFont is raylib's built-in bitmap, captured at init before any
    // swap; m_gameFont is the vector atlas reloadFonts built from the chosen
    // outline (DejaVuSans, or an imported font). "pixel" keeps the bitmap for
    // ASCII; every other choice points the default at m_gameFont -- which
    // reaches all 276 ASCII call sites and drawHybridText's ASCII path, with no
    // change to any of them.
    if (m_config.fontChoice != "pixel" && m_gameFont.texture.id > 0)
        SetFontDefault(m_gameFont);
    else if (m_defaultFont.texture.id > 0)
        SetFontDefault(m_defaultFont);
}

std::string Game::fontOutlinePath() const {
    // The outline face that m_gameFont merges with Unifont. "pixel" and
    // "readable" both use the bundled DejaVuSans (pixel differs only in that
    // applyFontStyle keeps the bitmap for ASCII). Any other value is an
    // imported file under data/fonts/custom/, used only if it is still there
    // and still passes validation -- otherwise fall back to DejaVuSans rather
    // than leave the interface with no font.
    const std::string& c = m_config.fontChoice;
    // Atkinson Hyperlegible: the Braille Institute's face for low vision, every
    // letter shaped to differ from its neighbours (I/l/1, O/0, b/d). Latin
    // only, like DejaVuSans's role here; Unifont still fills in everything
    // else. See NOTICE.md and ACCESSIBILITY.md.
    if (c == "hyperlegible") {
        const std::string hl = m_dataDir + "fonts/AtkinsonHyperlegible-Regular.ttf";
        if (FileExists(hl.c_str())) return hl;
    }
    if (c != "pixel" && c != "readable" && c != "hyperlegible") {
        const std::string custom = m_dataDir + "fonts/custom/" + c;
        std::string why;
        if (FileExists(custom.c_str()) && odfont::validate(custom, why))
            return custom;
        TraceLog(LOG_WARNING, "font '%s' unavailable (%s); using the default",
                 c.c_str(), why.empty() ? "missing" : why.c_str());
    }
    return m_dataDir + "fonts/DejaVuSans.ttf";
}

std::vector<std::string> Game::availableFonts() const {
    // The ones the Font setting cycles through: the three built-ins, then every
    // validated file in data/fonts/custom/. Scanned fresh so a font dropped in
    // while the game runs appears without a restart.
    std::vector<std::string> list = {"pixel", "readable", "hyperlegible"};
    const std::string dir = m_dataDir + "fonts/custom";
    if (DirectoryExists(dir.c_str())) {
        FilePathList files = LoadDirectoryFiles(dir.c_str());
        for (unsigned i = 0; i < files.count; ++i) {
            // IsFileExtension is raylib's own, case-insensitive and portable
            // (strcasecmp is _stricmp on Windows).
            if (!IsFileExtension(files.paths[i], ".ttf") &&
                !IsFileExtension(files.paths[i], ".otf")) continue;
            std::string why;
            if (odfont::validate(files.paths[i], why))
                list.push_back(GetFileName(files.paths[i]));
            else
                TraceLog(LOG_INFO, "font '%s' rejected: %s",
                         GetFileName(files.paths[i]), why.c_str());
        }
        UnloadDirectoryFiles(files);
    }
    return list;
}

void Game::shutdown() {
    // Before the textures below: closing the device stops the streaming thread,
    // and it must not still be reading a Music that the unload is freeing.
    Audio::get().shutdown();

    // Joins any in-flight account request before the process goes away.
    AccountClient::get().shutdown();

    // Same for multiplayer. A live host keeps a listening socket and a
    // registration may be mid-flight; an unjoined std::thread at destruction
    // terminates the process, which would turn a clean quit into a crash.
    mpShutdown();

    // A model runner WE started goes with us. It is a detached server in its
    // own session, so nothing else would ever stop it: quitting the game would
    // leave a process the player never launched, holding a port and a couple of
    // gigabytes, with nothing on screen that mentions it. A runner the player
    // was already running is theirs and is untouched -- see m_llmServerPid.
    stopLlmServer();

    // Save the AI model on quit (unloadGameData also does this on world exit)
    if (m_ai) { delete m_ai; m_ai = nullptr; }
    // The mod effect shader, if a mod ever asked for one. Compiled on first
    // use, so a session that never loaded an effect mod has nothing to free.
    odeffect::unloadPass();
    if (m_fxTarget.id != 0) { UnloadRenderTexture(m_fxTarget); m_fxTarget = RenderTexture2D{}; }
    // m_politicalTex is the renderer's painted layer, freed with the renderer.
    for (auto& [cid, tex] : m_countryFlags) {
        if (tex.id > 0) UnloadTexture(tex);
    }
    m_countryFlags.clear();
    for (auto& [path, tex] : m_thumbCache) {
        if (tex.id > 0) UnloadTexture(tex);
    }
    m_thumbCache.clear();
    m_iconPopulation = m_iconIndustry = m_iconDefence = m_iconRelations = m_iconArmyNav = m_iconNavy = m_iconResources = m_iconCountryNames = m_iconPolicies = m_iconEconomy = m_iconClaims = m_iconResearch = m_iconMonuments = m_iconArmyBudget = m_iconAir = {};
    if (m_renderer) { delete m_renderer; m_renderer = nullptr; }
    if (m_gameFont.texture.id > 0) UnloadFont(m_gameFont);
    m_gameFont = {};
    if (m_menuBgTex.id > 0) UnloadTexture(m_menuBgTex);
    if (m_menuBgSource.data) { UnloadImage(m_menuBgSource); m_menuBgSource = Image{}; }
    m_menuBgTex = {};
}

void Game::loadSaveAndStart(const std::string& savePath) {
    m_currentSavePath = savePath;
    startLoadingSave(savePath);
    m_currentScreen = SCREEN_LOADING;
}

void Game::buildCountryShipList(int shipIdx) {
    m_countryShipIndices.clear();
    m_countryShipIndex = -1;
    int targetCid = m_playerCountryId;
    if (shipIdx >= 0 && shipIdx < (int)m_ships.size()) {
        targetCid = m_ships[shipIdx].countryId;
    }
    for (int i = 0; i < (int)m_ships.size(); i++) {
        if (m_ships[i].countryId == targetCid) {
            // A foreign fleet's cycle list would hand over its size and, by
            // flying to each entry, where every hull is.
            if (i != shipIdx && fogHidesShip(i)) continue;
            m_countryShipIndices.push_back(i);
            if (i == shipIdx) m_countryShipIndex = (int)m_countryShipIndices.size() - 1;
        }
    }
    if (m_countryShipIndex < 0 && !m_countryShipIndices.empty()) {
        m_countryShipIndex = 0;
    }
}

void Game::flyToShip(int shipIndex) {
    if (!m_renderer || shipIndex < 0 || shipIndex >= (int)m_ships.size()) return;
    const NavyShip& s = m_ships[(size_t)shipIndex];
    int px = 0, py = 0;
    m_landSea.lonLatToPixel((float)s.lon, (float)s.lat, px, py);

    // Fixed rather than derived: a ship has no extent to frame the way a
    // province does, so there is nothing to size the zoom against. Floored at
    // the whole-map zoom so this can never ask to pull further out than the
    // map itself allows.
    const float minZoom = std::max(m_screenW / (float)m_provinces.getWidth(),
                                   m_screenH / (float)m_provinces.getHeight());
    m_renderer->flyTo((float)px, (float)py, std::max(2.0f, minZoom), m_config.flySpeed);
}

void Game::cycleShip(int direction) {
    if (m_countryShipIndices.empty()) return;
    int newIdx = m_countryShipIndex + direction;
    if (newIdx < 0) newIdx = (int)m_countryShipIndices.size() - 1;
    if (newIdx >= (int)m_countryShipIndices.size()) newIdx = 0;
    m_countryShipIndex = newIdx;
    int shipIdx = m_countryShipIndices[m_countryShipIndex];
    if (shipIdx >= 0 && shipIdx < (int)m_ships.size()) {
        m_selectedShipIndices = {shipIdx};
        Audio::get().playSfx("select_province", 0.05f);
        flyToShip(shipIdx);
    }
}

void Game::addConsoleLine(const std::string& line) {
    std::lock_guard<std::mutex> lock(m_console.mutex);
    m_console.lines.push_back(line);
    m_console.scrollOffset = 0;
    if (m_console.lines.size() > 500) {
        m_console.lines.erase(m_console.lines.begin(), m_console.lines.begin() + (m_console.lines.size() - 500));
    }
}

bool Game::isMouseOverConsole() {
    if (!m_config.showConsole) return false;
    Vector2 mouse = getMouse();
    return CheckCollisionPointRec(mouse, m_console.rect);
}

// A one-line reason, under the cursor, for whatever it is resting on that
// will not respond. Drawn after everything else and cleared as it is drawn,
// so a control that stops setting it stops showing one.
// ─── FIND A COUNTRY ────────────────────────────────────────────────────────

/// The most populous province a country owns -- where "go to Brazil" means.
///
/// Not the capital: the map has no capital concept, and the biggest province
/// is both easy to compute and the one worth looking at.
int Game::largestProvinceOf(int countryId) const {
    int best = 0;
    long long bestPop = -1;
    for (const auto& [pid, p] : m_provinces.getAllProvinces()) {
        if (p.countryId != countryId) continue;
        auto it = m_provincePopulations.find(pid);
        const long long pop = (it != m_provincePopulations.end()) ? (long long)it->second : 0;
        if (pop > bestPop) { bestPop = pop; best = pid; }
    }
    return best;
}

/// Match on what the player can SEE and on what they might type.
///
/// properName() is the name on screen, which in Japanese is katakana -- so a
/// player typing Latin would match nothing if that were the only haystack.
/// The English name and the ISO code come too, which also makes "USA" work.
/// A prefix match sorts above a match in the middle, so typing "ind" offers
/// India before British India.
void Game::rebuildFindMatches() {
    m_findMatches.clear();
    // foldLower, and not a byte-wise std::tolower: that leaves every
    // non-ASCII letter exactly as it found it, so a lower-case Cyrillic or
    // Greek query could never match the name it was typed for.
    const std::string q = od::i18n::foldLower(m_findQuery);
    std::vector<std::pair<int, int>> scored;   // (rank, cid); rank 0 sorts first
    for (const auto& [cid, c] : m_countries.getAll()) {
        if (cid <= 0 || cid == UNC_CID || cid == BLC_CID) continue;
        const std::string shown = od::i18n::foldLower(od::i18n::properName(c.name));
        const std::string plain = od::i18n::foldLower(c.name);
        const std::string iso   = od::i18n::foldLower(c.isoA3);
        if (q.empty()) { scored.push_back({1, cid}); continue; }
        int rank = -1;
        if (shown.rfind(q, 0) == 0 || plain.rfind(q, 0) == 0 || iso.rfind(q, 0) == 0) rank = 0;
        else if (shown.find(q) != std::string::npos || plain.find(q) != std::string::npos) rank = 1;
        // ── AND IN ANY OTHER LANGUAGE ──
        //
        // The three above are the CURRENT language, the English name and the
        // ISO code, so "Sov" finds Радянський Союз and "Радянський" finds
        // nothing -- and neither does the Polish or German name of a country
        // somebody knows under that name. The other nineteen name tables are
        // read once on the first search and matched here.
        if (rank != 0) {
            for (const std::string& alias : od::i18n::searchAliases(c.name)) {
                if (alias.rfind(q, 0) == 0) { rank = 0; break; }
                if (rank < 0 && alias.find(q) != std::string::npos) rank = 1;
            }
        }
        if (rank >= 0) scored.push_back({rank, cid});
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [&](const std::pair<int, int>& a, const std::pair<int, int>& b) {
                         if (a.first != b.first) return a.first < b.first;
                         const Country* ca = m_countries.getCountry(a.second);
                         const Country* cb = m_countries.getCountry(b.second);
                         return (ca && cb) ? ca->name < cb->name : false;
                     });
    for (const auto& [rank, cid] : scored) m_findMatches.push_back(cid);
    if (m_findIndex >= (int)m_findMatches.size()) m_findIndex = 0;
}

void Game::findGeometry(int& x, int& y, int& w, int& h) const {
    const int rows = std::min((int)m_findMatches.size(), 8);
    w = 460;
    h = 92 + rows * 26;
    x = (m_screenW - w) / 2;
    y = (m_screenH - h) / 3;
    // ── ABOVE THE KEYBOARD, WHEN THERE IS ONE ──
    //
    // On a phone the keyboard covers the bottom of the screen, and this panel
    // is the one thing on the screen that is being typed into -- so the rows a
    // player is trying to read were the rows underneath it. Lifted just clear,
    // and never off the top.
    if (osk::visible()) {
        const int top = (int)osk::topFor((float)m_screenH);
        if (y + h > top - 8) y = std::max(8, top - 8 - h);
    }
}

// Which entry the list starts at. In two places -- the drawing and the hit
// test -- and they have to agree or a tap lands on a different country than
// the one under the finger.
int Game::findFirstVisible() const {
    const int rows = std::min((int)m_findMatches.size(), 8);
    return m_findIndex >= rows ? m_findIndex - rows + 1 : 0;
}

Rectangle Game::findRowRect(int visibleRow) const {
    int x, y, w, h;
    findGeometry(x, y, w, h);
    return {(float)(x + 12), (float)(y + 78 + visibleRow * 26 - 4), (float)(w - 24), 24.0f};
}

// Go to a country in the list. Shared by the Enter key and by a tap on the row,
// which had no handler at all: on a phone, with no keyboard and no Enter, that
// left the finder with nothing a player could do but close it.
void Game::findChoose(int index) {
    if (index < 0 || index >= (int)m_findMatches.size()) return;
    const int cid = m_findMatches[index];
    const int pid = largestProvinceOf(cid);
    // Closed BEFORE the fly: update() returns early while it is open, and the
    // camera animates in the ordinary update.
    m_findOpen = false;
    if (pid > 0) {
        if (m_renderer) m_renderer->setSelectedProvince(pid);
        m_lastSelectedProvince = pid;
        buildCountryProvinceList(pid);
        flyToProvince(pid);
    }
}

Rectangle Game::findBackRect() const {
    int x, y, w, h;
    findGeometry(x, y, w, h);
    return {(float)(x + w - 16 - 64), (float)(y + 10), 64.0f, 24.0f};
}

void Game::updateCountryFinder() {
    // Where the theme drew this part (.odmenu phase 5). Hidden, only Escape.
    MenuInputScope inBody(this, "hud_top", "hud_country_finder");
    if (!inBody.live && !IsKeyPressed(KEY_ESCAPE)) return;
    if (IsKeyPressed(KEY_ESCAPE)) { m_findOpen = false; return; }

    // A WAY OUT THAT IS NOT A KEY.
    //
    // Escape was the only one, and this screen swallows everything else:
    // update() returns here while it is open, so nothing else in the game gets
    // a frame. On a touch screen or a browser tab that is not a shortcut
    // nobody found, it is a dead end with no way back to the map.
    //
    // Clicking the dim area outside the panel closes it too, which is what a
    // player tries first and what every other overlay in the game already
    // allows.
    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
        const Vector2 m = getMouse();
        int x, y, w, h;
        findGeometry(x, y, w, h);
        const Rectangle panel = {(float)x, (float)y, (float)w, (float)h};
        // A ROW, WHICH IS HOW THIS IS USED WITHOUT A KEYBOARD. The list could
        // only ever be driven by the arrow keys and Enter, so on a phone the
        // panel opened, showed eight countries, and responded to nothing.
        const int rows = std::min((int)m_findMatches.size(), 8);
        const int first = findFirstVisible();
        for (int i = 0; i < rows; ++i) {
            if (first + i >= (int)m_findMatches.size()) break;
            if (!CheckCollisionPointRec(m, findRowRect(i))) continue;
            findChoose(first + i);
            return;
        }
        // THE KEYBOARD IS NOT "OUTSIDE". It is drawn over the bottom of the
        // screen, so every key is outside this panel -- and closing on an
        // outside tap meant the first letter typed shut the thing being typed
        // into. See osk::overKeyboard.
        const bool onKeyboard = osk::overKeyboard(m.x, m.y);
        if (CheckCollisionPointRec(m, findBackRect()) ||
            (!CheckCollisionPointRec(m, panel) && !onKeyboard)) {
            m_findOpen = false;
            return;
        }
    }

    int ch;
    while ((ch = GetCharPressed()) != 0) {
        // ASCII only, deliberately: the atlas can draw any script but raylib
        // gives no IME, so a Japanese player types the Latin name. Both are
        // in the haystack for exactly that reason.
        if (ch >= 32 && ch < 127 && m_findQuery.size() < 32) {
            m_findQuery += (char)ch;
            m_findIndex = 0;
        }
    }
    if (IsKeyPressed(KEY_BACKSPACE) && !m_findQuery.empty()) {
        m_findQuery.pop_back();
        m_findIndex = 0;
    }
    // Searched again only when something it depends on moved: the query, the
    // language names are shown in, or the countries (a count and the turn,
    // which is when countries appear, rename and fall). It used to run every
    // frame -- every name folded, nineteen alias tables matched, then sorted.
    {
        std::string key = m_findQuery;
        key += '\x1f'; key += od::i18n::language();
        key += '\x1f'; key += std::to_string(m_countries.getAll().size());
        key += '\x1f'; key += std::to_string(m_turnNumber);
        if (key != m_findMatchesKey) { m_findMatchesKey = key; rebuildFindMatches(); }
    }

    const int n = (int)m_findMatches.size();
    if (n > 0) {
        if (IsKeyPressed(KEY_DOWN)) m_findIndex = (m_findIndex + 1) % n;
        if (IsKeyPressed(KEY_UP))   m_findIndex = (m_findIndex - 1 + n) % n;
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) findChoose(m_findIndex);
    }
}

void Game::drawCountryFinder() {
    if (!m_findOpen) return;
    const int rows = std::min((int)m_findMatches.size(), 8);
    int x, y, w, h;
    findGeometry(x, y, w, h);

    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 120});
    DrawRectangleRounded({(float)x, (float)y, (float)w, (float)h}, 0.04f, 8,
                         Color{18, 18, 26, 245});
    DrawRectangleRoundedLines({(float)x, (float)y, (float)w, (float)h}, 0.04f, 8,
                              hexToColor(m_config.accent()));

    DrawText(T("Find country"), x + 16, y + 14, 16, hexToColor(m_config.accent()));

    // Back, beside the title. See updateCountryFinder for why it exists.
    {
        const Rectangle back = findBackRect();
        const bool hov = CheckCollisionPointRec(getMouse(), back);
        DrawRectangleRounded(back, 0.25f, 6,
                             hov ? Color{70, 70, 96, 255} : Color{40, 40, 56, 230});
        DrawRectangleRoundedLines(back, 0.25f, 6,
                                  hov ? Color{120, 120, 150, 255} : Color{80, 80, 105, 200});
        const char* lbl = T("Back");
        const int lw = MeasureText(lbl, 14);
        DrawText(lbl, (int)(back.x + (back.width - lw) / 2), (int)back.y + 5, 14,
                 hov ? WHITE : Color{200, 200, 215, 255});
    }

    Rectangle box = {(float)(x + 16), (float)(y + 40), (float)(w - 32), 26};
    DrawRectangleRec(box, Color{30, 30, 42, 230});
    DrawRectangleLinesEx(box, 1, Color{70, 70, 95, 220});
    if (m_findQuery.empty()) {
        DrawText(T("Type a name"), (int)box.x + 8, (int)box.y + 6, 14, Color{120, 120, 140, 255});
    } else {
        DrawText(m_findQuery.c_str(), (int)box.x + 8, (int)box.y + 6, 14, WHITE);
    }
    if (((int)(GetTime() * 2.0) % 2) == 0) {
        DrawText("_", (int)box.x + 10 + MeasureText(m_findQuery.c_str(), 14),
                 (int)box.y + 6, 14, WHITE);
    }

    if (m_findMatches.empty()) {
        DrawText(T("No country matches"), x + 20, y + 78, 14, Color{170, 130, 130, 255});
        return;
    }

    // The highlighted row is kept in view rather than the list scrolled by the
    // mouse: the whole point is that the keyboard alone gets you there.
    const int first = findFirstVisible();
    const Vector2 mouse = getMouse();
    for (int i = 0; i < rows; ++i) {
        const int idx = first + i;
        if (idx >= (int)m_findMatches.size()) break;
        const Country* c = m_countries.getCountry(m_findMatches[idx]);
        if (!c) continue;
        const int ry = y + 78 + i * 26;
        const Rectangle row = findRowRect(i);
        // Hovered as well as selected, so a row looks like something to press
        // rather than like a line of a report.
        const bool sel = (idx == m_findIndex) || CheckCollisionPointRec(mouse, row);
        if (sel) DrawRectangleRounded(row, 0.2f, 6, Color{255, 255, 255, 20});
        DrawText(od::i18n::properName(c->name).c_str(), x + 20, ry, 15,
                 sel ? WHITE : Color{190, 190, 205, 255});
    }
}
void Game::drawUiHint() {
    if (m_uiHint.empty()) return;
    const std::string text = m_uiHint;
    m_uiHint.clear();

    const int fs = 13;
    const int tw = MeasureText(text.c_str(), fs);
    const int pad = 8;
    const int w = tw + pad * 2, h = fs + pad * 2;
    Vector2 m = getMouse();
    // Below and right of the cursor, but flipped rather than pushed off the
    // edge: a hint that is half off the screen explains nothing.
    int x = (int)m.x + 14, y = (int)m.y + 18;
    if (x + w > m_screenW - 8) x = (int)m.x - w - 8;
    if (y + h > m_screenH - 8) y = (int)m.y - h - 8;
    if (x < 4) x = 4;
    if (y < 4) y = 4;

    DrawRectangleRounded({(float)x, (float)y, (float)w, (float)h}, 0.15f, 6,
                         Color{18, 18, 26, 240});
    DrawRectangleRoundedLines({(float)x, (float)y, (float)w, (float)h}, 0.15f, 6,
                              Color{90, 90, 120, 200});
    DrawText(text.c_str(), x + pad, y + pad, fs, Color{225, 225, 235, 255});
}

void Game::drawNotifications() {
    if (m_notifications.empty() || fullScreenViewOpen()) return;   // held; see updateNotifications
    int y = 60;
    int maxW = 500;
    for (auto& n : m_notifications) {
        float alpha = std::min(1.0f, n.timer / n.duration * 2.0f);
        if (n.timer < 1.0f) alpha = n.timer / 1.0f;
        int x = m_screenW - maxW - 20;
        Color bg = {0, 0, 0, (unsigned char)(180 * alpha)};
        Color fg = n.color;
        fg.a = (unsigned char)(255 * alpha);
        int tw = MeasureText(n.message.c_str(), 14);
        int pw = std::min(tw + 24, maxW);
        int ph = 36;
        DrawRectangleRounded({(float)x, (float)y, (float)pw, (float)ph}, 0.08f, 6, bg);
        DrawRectangleRoundedLines({(float)x, (float)y, (float)pw, (float)ph}, 0.08f, 6, {60, 60, 80, (unsigned char)(120 * alpha)});
        DrawText(n.message.c_str(), x + 12, y + 10, 14, fg);
        y += ph + 6;
    }
}

void Game::drawConsoleWindow() {
    ConsoleWindow& c = m_console;
    Vector2 mouse = getMouse();

    bool leftDown = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    bool leftReleased = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);

    // ── Resize handles (check BEFORE title bar drag) ──
    float handleSize = 12;
    Rectangle rightEdge = {c.rect.x + c.rect.width - handleSize, c.rect.y + 24, handleSize, c.rect.height - 24};
    Rectangle bottomEdge = {c.rect.x, c.rect.y + c.rect.height - handleSize, c.rect.width, handleSize};
    Rectangle corner    = {c.rect.x + c.rect.width - handleSize, c.rect.y + c.rect.height - handleSize, handleSize, handleSize};

    int resizeEdge = 0;
    if (CheckCollisionPointRec(mouse, corner)) resizeEdge = 3;
    else if (CheckCollisionPointRec(mouse, rightEdge)) resizeEdge = 1;
    else if (CheckCollisionPointRec(mouse, bottomEdge)) resizeEdge = 2;

    if (leftDown && resizeEdge && !c.resizing) {
        c.resizing = true;
        c.resizeEdge = resizeEdge;
        c.dragOffset = {mouse.x, mouse.y};
    }
    if (c.resizing) {
        if (leftDown) {
            float dx = mouse.x - c.dragOffset.x;
            float dy = mouse.y - c.dragOffset.y;
            if (c.resizeEdge == 1 || c.resizeEdge == 3) {
                c.rect.width = std::max(200.0f, c.rect.width + dx);
                c.dragOffset.x = mouse.x;
            }
            if (c.resizeEdge == 2 || c.resizeEdge == 3) {
                c.rect.height = std::max(100.0f, c.rect.height + dy);
                c.dragOffset.y = mouse.y;
            }
        } else {
            c.resizing = false;
            c.resizeEdge = 0;
        }
    }

    // ── Title bar drag ──
    Rectangle titleBar = {c.rect.x, c.rect.y, c.rect.width - handleSize, 24};
    if (leftDown && CheckCollisionPointRec(mouse, titleBar) && !c.dragging && !c.resizing) {
        c.dragging = true;
        c.dragOffset = {mouse.x - c.rect.x, mouse.y - c.rect.y};
    }
    if (c.dragging) {
        if (leftDown) {
            c.rect.x = mouse.x - c.dragOffset.x;
            c.rect.y = mouse.y - c.dragOffset.y;
        } else {
            c.dragging = false;
        }
    }

    // ── Background ──
    DrawRectangleRounded(c.rect, 0.08f, 8, {15, 15, 25, 230});
    DrawRectangleRoundedLines(c.rect, 0.08f, 8, {100, 100, 140, 200});

    // ── Title bar ──
    DrawRectangle(c.rect.x + 2, c.rect.y + 2, c.rect.width - 4, 24, {30, 30, 50, 255});
    DrawText(T("Console"), (int)c.rect.x + 6, (int)c.rect.y + 4, 14, {180, 180, 200, 255});

    // Close button (X) in title bar
    float closeX = c.rect.x + c.rect.width - 24;
    Rectangle closeBtn = {closeX, c.rect.y + 2, 22, 22};
    bool closeHov = CheckCollisionPointRec(mouse, closeBtn);
    if (closeHov) DrawRectangleRounded(closeBtn, 0.3f, 6, {180, 40, 40, 200});
    DrawText("x", (int)closeX + 6, (int)c.rect.y + 4, 14, closeHov ? WHITE : Color{180, 180, 200, 200});
    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(mouse, closeBtn)) {
        m_config.showConsole = false;
    }

    // ── Content area (log lines) ──
    float contentY = c.rect.y + 28;
    float contentH = c.rect.height - 28 - 4;
    float lineH = 14;
    int maxLines = (int)(contentH / lineH);

    // Scroll wheel
    float wheel = odMouseWheel();
    if (CheckCollisionPointRec(mouse, {c.rect.x, contentY, c.rect.width, contentH})) {
        c.scrollOffset = std::max(0, c.scrollOffset - (int)wheel);
    }

    int drawFrom, totalLines;
    std::vector<std::string> linesCopy;
    {
        std::lock_guard<std::mutex> lock(c.mutex);
        totalLines = (int)c.lines.size();
        int maxScroll = std::max(0, totalLines - maxLines);
        c.scrollOffset = std::clamp(c.scrollOffset, 0, maxScroll);
        drawFrom = totalLines - maxLines - c.scrollOffset;
        int startIdx = std::max(0, drawFrom);
        int endIdx = std::min(totalLines, drawFrom + maxLines);
        if (startIdx < endIdx) {
            linesCopy.assign(c.lines.begin() + startIdx, c.lines.begin() + endIdx);
        }
    }

    BeginScissorMode((int)c.rect.x + 2, (int)contentY, (int)c.rect.width - 4, (int)contentH);
    for (int i = 0; i < (int)linesCopy.size(); ++i) {
        float ly = contentY + i * lineH;
        DrawText(linesCopy[i].c_str(), (int)c.rect.x + 6, (int)ly, 12, {180, 200, 180, 220});
    }
    EndScissorMode();
}

void Game::drawDebugOverlay() {
    // The resource panel is a system control, not a debug tool, so it draws
    // before the debugMode gate below. Every one of this function's ~15 call
    // sites used to be wrapped in `if (m_config.debugMode)`, which meant the
    // panel was invisible in a normal session no matter what F10 did — the
    // gate now lives here so the two cannot drift apart again.
    drawResourcePanel();
    // Attach/detach the decision-trace sink to match the overlay state, so the
    // AI only pays for tracing while someone is looking (and play/bench stay
    // byte-identical otherwise). Cheap: it touches the sink only on a change.
    syncAiTraceSink();
    if (!m_config.debugMode) return;

    // Show FPS with GetFPS() when enabled
    if (m_config.showFps) {
        int fps = GetFPS();
        const char* fpsStr = TextFormat(T("FPS: %d"), fps);
        Color fpsColor = fps >= 55 ? Color{100, 255, 100, 220} : (fps >= 30 ? Color{255, 255, 100, 220} : Color{255, 100, 100, 220});
        // drawHybridText, not DrawText: every one of these is a TRANSLATED
        // string, and raylib's default font carries ASCII 32-126 and nothing
        // else -- so in Ukrainian the overlay read "?????????: 1298". The
        // hybrid renderer sends each character to a font that has it.
        drawHybridText(10, 10, 18, fpsStr, fpsColor);
    }

    if (m_config.showZoom) {
        int provCount = (int)m_provinces.getAllProvinces().size();
        float zoom = m_renderer ? m_renderer->getZoom() : 1.0f;
        drawHybridText(10, 32, 14, TextFormat(T("Provinces: %d"), provCount), Color{180, 220, 255, 200});
        drawHybridText(10, 48, 14, TextFormat(T("Zoom: %.2f"), zoom), Color{180, 220, 255, 200});
        drawHybridText(10, 64, 14, TextFormat(T("DPI: %.2f"), m_dpiScale), Color{140, 160, 180, 160});
        // The fog's own count of what the player sees, before anything draws it.
        if (m_fogOfWar) DrawText(fogDebugLine().c_str(), 10, 1 + 64 + 16, 12, Color{150, 190, 230, 210});
    }

    // Build vs machine: which download is running, and on what. Amber when
    // they differ -- the 32-bit build on a 64-bit system, which on Linux runs
    // silent without 32-bit sound libraries. Computed once; neither can change.
    int y = m_config.showZoom ? (m_fogOfWar ? 100 : 84) : (m_config.showFps ? 32 : 10);
    {
        static const std::string build = od::buildArch();
        static const std::string machine = od::machineArch();
        static const bool mismatch = !od::buildMismatchNote().empty();
        drawHybridText(10, y, 14,
                       TextFormat(T("Build: %s, machine: %s"), build.c_str(),
                                  machine.empty() ? "?" : machine.c_str()),
                       mismatch ? Color{255, 190, 90, 235} : Color{140, 160, 180, 160});
        y += 16;
        if (mismatch) {
            drawHybridText(10, y, 14,
                           T("Wrong download for this machine: the 64-bit or native build fits it (details in the log)."),
                           Color{255, 190, 90, 235});
            y += 16;
        }
        y += 2;
    }

    // AI decision feed: last decisions from the ring buffer, newest first
    if (m_config.aiDebug && m_ai) {
        // Translated, and the em dash is already non-ASCII in English.
        drawHybridText(10, y, 14,
                       TextFormat(T("AI decisions (turn, country, module, action) — %d this turn"),
                                  m_ai->decisionsThisTurn()), {255, 220, 140, 230});
        y += 18;
        for (const auto& line : m_ai->debugLines(24)) {
            DrawText(line.c_str(), 10, y, 12, {220, 220, 180, 210});
            y += 14;
        }
        drawAiTracePanel();
        drawAiNeuronPanel();
    }
}

void Game::syncAiTraceSink() {
    if (!m_ai) return;
    // Only while the AI-debug overlay is actually on screen.
    const bool want = m_config.aiDebug && m_config.debugMode;
    if (want) {
        if (!m_aiTrace) m_aiTrace = std::make_unique<AITraceRing>();
        if (!m_aiTraceAttached) { m_ai->setTraceSink(m_aiTrace.get()); m_aiTraceAttached = true; }
    } else if (m_aiTraceAttached) {
        // Detach only the sink we attached. A file sink from OD_AI_TRACE set
        // before we ever attached is left alone (it is replaced only in the
        // rare case of toggling the overlay on then off in the same session).
        m_ai->setTraceSink(nullptr);
        m_aiTraceAttached = false;
    }
}

// The neuron field: the actual layer activations of one decision, drawn as grids
// of cells (azure = negative, amber = positive, brightness = magnitude, each
// layer normalised to its own peak so raw features and logits are legible beside
// the tanh layers). It replays the recent-decision ring at a few frames a second
// so the neurons visibly fire even on the player's own turn. The data is the
// same trunkActs/policyActs the trace records (AITrace.h) -- drawing only, no AI
// state touched. Shows, among other things, how hard the shared trunk saturates.
void Game::drawAiNeuronPanel() {
    // Cleared up front so the close-x hotspot never lingers on a frame the
    // panel does not draw (empty ring, no AI): update() keys off this rect.
    m_aiDebugCloseBtn = {0, 0, 0, 0};
    if (!m_ai || !m_aiTrace) return;
    const std::vector<AIDecisionTrace> ring = m_aiTrace->recent(64);
    if (ring.empty()) return;

    // Replay clock: ~4 frames/sec through the ring, newest-first order reversed
    // so it reads oldest -> newest like a filmstrip.
    m_neuronAnimT += GetFrameTime();
    const int n = (int)ring.size();
    const int step = (int)(m_neuronAnimT * 4.0f) % n;
    const AIDecisionTrace& d = ring[(size_t)(n - 1 - step)];
    static const char* MODN[] = {"econ", "pol", "war", "navy"};

    // Panel geometry: a bottom band on the left, clear of the top-left feed and
    // the top-right trace panel.
    const int pw = (int)fminf((float)m_screenW * 0.60f, 660.0f);
    const int ph = 232;
    const int px = 10;
    const int py = m_screenH - ph - 14;
    DrawRectangleRounded({(float)px, (float)py, (float)pw, (float)ph}, 0.03f, 6,
                         Color{14, 14, 22, 235});
    DrawRectangleRoundedLines({(float)px, (float)py, (float)pw, (float)ph}, 0.03f, 6,
                              hexToColor(m_config.accent()));
    const int ix = px + 12;
    int iy = py + 10;
    const Country* c = m_countries.getCountry(d.cid);
    const char* mn = (d.module >= 0 && d.module < 4) ? MODN[d.module] : "?";
    drawHybridText(ix, iy, 14, "Neural activity", {255, 220, 140, 235});
    DrawText(TextFormat("replaying decision %d / %d   (F8 or x closes)", step + 1, n),
             ix + 150, iy + 2, 11, Color{150, 150, 170, 200});
    // Legend (shifted left to clear the close-x in the corner).
    DrawRectangle(px + pw - 152, iy + 1, 10, 10, Color{90, 160, 235, 230});
    DrawText("-", px + pw - 138, iy, 12, Color{150, 150, 170, 210});
    DrawRectangle(px + pw - 128, iy + 1, 10, 10, Color{255, 200, 110, 235});
    DrawText("+ activation", px + pw - 114, iy, 11, Color{150, 150, 170, 210});
    // Close x: top-right corner, clicking it turns the whole overlay off
    // (consumed in update()). Hover-lit so it reads as a control.
    m_aiDebugCloseBtn = {(float)(px + pw - 24), (float)(py + 4), 20.0f, 20.0f};
    const bool xHover = CheckCollisionPointRec(getMouse(), m_aiDebugCloseBtn);
    const Color xcol = xHover ? Color{255, 190, 130, 255} : Color{185, 190, 205, 220};
    const float xl = (float)(px + pw - 19), xt = (float)(py + 8), xs = 10.0f;
    DrawLineEx({xl, xt}, {xl + xs, xt + xs}, 1.8f, xcol);
    DrawLineEx({xl + xs, xt}, {xl, xt + xs}, 1.8f, xcol);
    iy += 20;
    drawHybridText(ix, iy, 12,
                   TextFormat("t%d  %s  [%s]", d.turn, c ? c->name.c_str() : "?", mn),
                   Color{205, 220, 250, 225});
    iy += 18;

    // The layers to draw, in order, each a (label, pointer-to-activation-vector).
    struct LayerView { const char* label; const std::vector<float>* v; int sel; };
    std::vector<LayerView> layers;
    if (d.trunkActs.size() >= 1) layers.push_back({"input", &d.trunkActs.front(), -1});
    if (d.trunkActs.size() >= 3) layers.push_back({"hidden", &d.trunkActs[1], -1});
    if (!d.trunkActs.empty())    layers.push_back({"embedding", &d.trunkActs.back(), -1});
    if (!d.policyActs.empty())   layers.push_back({"head", &d.policyActs.back(), d.action});

    if (layers.empty()) {
        DrawText("(this pick had no net activations -- book/script/random)",
                 ix, iy + 6, 12, Color{150, 150, 165, 205});
        return;
    }

    const int blockTop = iy + 4;
    const int blockH = py + ph - 14 - blockTop;
    const int gap = 16;
    const int blockW = (pw - 24 - gap * ((int)layers.size() - 1)) / (int)layers.size();

    for (int li = 0; li < (int)layers.size(); ++li) {
        const LayerView& L = layers[(size_t)li];
        const std::vector<float>& v = *L.v;
        const int N = (int)v.size();
        const int bx = ix + li * (blockW + gap);
        // Label with the count.
        DrawText(TextFormat("%s %d", L.label, N), bx, blockTop, 11,
                 Color{170, 175, 190, 215});
        const int gridTop = blockTop + 16;
        const int gridH = blockH - 16;
        if (N <= 0 || gridH <= 0) continue;

        // Per-layer normalisation to its own peak magnitude.
        float peak = 1e-6f;
        for (float x : v) { const float a = fabsf(x); if (a > peak) peak = a; }
        const float inv = 1.0f / peak;

        // Cell grid sized to fill the block.
        int cols = (int)ceilf(sqrtf((float)N * (float)blockW / (float)gridH));
        if (cols < 1) cols = 1;
        int rows = (N + cols - 1) / cols;
        float cell = fminf((float)blockW / (float)cols, (float)gridH / (float)rows);
        if (cell < 2.0f) cell = 2.0f;
        const float pad = cell > 5.0f ? 1.0f : 0.5f;
        for (int i = 0; i < N; ++i) {
            const int cx = i % cols, cy = i / cols;
            const float fx = bx + cx * cell;
            const float fy = gridTop + cy * cell;
            float nrm = v[(size_t)i] * inv;
            if (nrm > 1.0f) nrm = 1.0f; else if (nrm < -1.0f) nrm = -1.0f;
            const float mag = fabsf(nrm);
            // azure for negative, amber for positive, lifted from the dark base.
            const float tr = nrm >= 0 ? 255.0f : 90.0f;
            const float tg = nrm >= 0 ? 200.0f : 160.0f;
            const float tb = nrm >= 0 ? 110.0f : 235.0f;
            Color cc{ (unsigned char)(18 + (tr - 18) * mag),
                      (unsigned char)(19 + (tg - 19) * mag),
                      (unsigned char)(27 + (tb - 27) * mag), 255 };
            DrawRectangle((int)fx, (int)fy, (int)(cell - pad), (int)(cell - pad), cc);
            if (i == L.sel)  // the chosen action, outlined
                DrawRectangleLinesEx({fx - 1, fy - 1, cell + 1, cell + 1}, 1.0f,
                                     Color{255, 255, 255, 230});
        }
    }
}

// The "Decision timeline" view (REWORK_PLAN.md, 1.3.4b): the newest AI module
// decision with its masked action distribution, value estimate and who chose,
// plus a short scroll of the ones before it. Drawn on the right so it clears
// the text feed on the left. Reads only a snapshot copy of the ring.
void Game::drawAiTracePanel() {
    if (!m_ai || !m_aiTrace) return;
    const std::vector<AIDecisionTrace> recent = m_aiTrace->recent(10);
    static const char* MODN[] = {"econ", "pol", "war", "navy"};

    const int pw = 380;
    const int px = m_screenW - pw - 12;
    int py = 84;
    const int ph = 316;
    DrawRectangleRounded({(float)px, (float)py, (float)pw, (float)ph}, 0.03f, 6,
                         Color{14, 14, 22, 235});
    DrawRectangleRoundedLines({(float)px, (float)py, (float)pw, (float)ph}, 0.03f, 6,
                              hexToColor(m_config.accent()));
    const int ix = px + 12;
    int iy = py + 10;
    drawHybridText(ix, iy, 14, "AI decision trace", {255, 220, 140, 235});
    iy += 22;

    // Fast player-adaptation read (OD_AI_ADAPT), when it has seen the human seat.
    if (const float pa = m_ai->playerAggressionEstimate(); pa >= 0.0f) {
        drawHybridText(ix, iy, 11, TextFormat("player aggression (adapt): %.2f", pa),
                       Color{235, 170, 150, 215});
        iy += 15;
    }

    if (recent.empty()) {
        DrawText("(no decisions yet — advance a turn)", ix, iy, 12, Color{150, 150, 165, 210});
        return;
    }

    // Human label for a traced decision, from the parallel Decision log.
    auto labelFor = [&](const AIDecisionTrace& d) -> std::string {
        for (const auto& dec : m_ai->decisions())
            if (dec.turn == d.turn && dec.cid == d.cid &&
                dec.module == d.module && dec.action == d.action)
                return dec.label;
        return std::string("action ") + std::to_string(d.action);
    };

    // ── Newest decision: header + distribution bars ──
    const AIDecisionTrace& d = recent.front();
    const Country* c = m_countries.getCountry(d.cid);
    const char* mn = (d.module >= 0 && d.module < 4) ? MODN[d.module] : "?";
    drawHybridText(ix, iy, 13,
                   TextFormat("t%d  %s  [%s]  val %.2f  (%s)", d.turn,
                              c ? c->name.c_str() : "?", mn, d.valueEstimate,
                              d.source ? d.source : "policy"),
                   Color{210, 225, 255, 230});
    iy += 18;
    drawHybridText(ix, iy, 13, (std::string("-> ") + labelFor(d)).c_str(),
                   hexToColor(m_config.accent()));
    iy += 18;
    // Personality, when the experimental system has assigned one (src/Personality.h).
    if (c && c->personality.set) {
        drawHybridText(ix, iy, 11,
                       TextFormat("agg %.2f  tact %.2f  mind %.2f  par %.2f",
                                  c->personality.aggressiveness, c->personality.tactfulness,
                                  c->personality.mindfulness, c->personality.paranoia),
                       Color{205, 180, 140, 215});
        iy += 15;
    }
    iy += 2;

    if (d.probs.empty()) {
        DrawText("(not a net decision — no distribution)", ix, iy, 12,
                 Color{150, 150, 165, 200});
    } else {
        // "What moved the choice": the steering (qbias) added to each action's
        // raw logit -- stance, coalition, the LLM advisor, the search and the
        // critic, summed. When the chosen action took a push, say so up front:
        // it is the difference between "the policy wanted this" and "we leaned
        // it here". Green pushes an action up, red holds it down.
        auto steerFor = [&](int i) -> float {
            return (i >= 0 && i < (int)d.qbias.size()) ? d.qbias[i] : 0.0f;
        };
        const float chosenSteer = steerFor(d.action);
        if (!d.qbias.empty() && std::fabs(chosenSteer) > 0.001f) {
            drawHybridText(ix, iy, 11,
                           TextFormat("steering on chosen: %+.2f  (stance+coalition+LLM+search+critic)",
                                      chosenSteer),
                           chosenSteer >= 0 ? Color{150, 220, 160, 220}
                                            : Color{230, 160, 150, 220});
            iy += 15;
        } else if (!d.qbias.empty()) {
            // Raw DrawText like the sibling debug hints below: an aiDebug-only
            // overlay string, not part of the translated UI.
            DrawText("steering: none on the chosen action (policy's own pick)",
                     ix, iy, 11, Color{150, 160, 175, 200});
            iy += 15;
        }
        const int barW = pw - 24 - 54 - 46;   // index + bar + percent + steer tag
        for (int i = 0; i < (int)d.probs.size() && iy < py + ph - 80; ++i) {
            const bool legal = i < (int)d.valid.size() ? d.valid[i] : true;
            if (!legal) continue;
            const bool chosen = (i == d.action);
            const float p = d.probs[i] < 0 ? 0 : (d.probs[i] > 1 ? 1 : d.probs[i]);
            DrawText(TextFormat("%2d", i), ix, iy + 1, 11, Color{150, 150, 170, 210});
            const int bx = ix + 24;
            DrawRectangle(bx, iy, barW, 10, Color{34, 34, 46, 220});
            Color bar = chosen ? hexToColor(m_config.accent()) : Color{90, 110, 150, 220};
            DrawRectangle(bx, iy, (int)(barW * p), 10, bar);
            DrawText(TextFormat("%3.0f%%", p * 100.0f), bx + barW + 6, iy, 11,
                     chosen ? Color{255, 255, 255, 230} : Color{170, 170, 190, 200});
            // The steering tag: how much this action was leaned, if at all.
            const float s = steerFor(i);
            if (std::fabs(s) > 0.001f)
                DrawText(TextFormat("%+.2f", s), bx + barW + 6 + 40, iy, 11,
                         s >= 0 ? Color{140, 210, 150, 210} : Color{225, 150, 140, 210});
            iy += 13;
        }
    }

    // ── A short history of the ones before it ──
    iy = py + ph - 64;
    DrawLine(ix, iy - 4, px + pw - 12, iy - 4, Color{60, 60, 80, 180});
    for (size_t k = 1; k < recent.size() && iy < py + ph - 4; ++k) {
        const AIDecisionTrace& e = recent[k];
        const Country* ec = m_countries.getCountry(e.cid);
        const char* emn = (e.module >= 0 && e.module < 4) ? MODN[e.module] : "?";
        drawHybridText(ix, iy, 11,
                       TextFormat("t%d %s [%s] a%d (%s)", e.turn,
                                  ec ? ec->name.c_str() : "?", emn, e.action,
                                  e.source ? e.source : "policy"),
                       Color{175, 175, 195, 195});
        iy += 13;
    }
}

// Read once. On web there is no environment to speak of, so the page URL's
// query string (?od_pointer_probe) turns it on as well.
static bool odPointerProbeOn() {
    static const int on = [] {
        if (getenv("OD_POINTER_PROBE")) return 1;
#if defined(__EMSCRIPTEN__)
        // No regex: EM_ASM goes through a C string, which turns \b into a backspace.
        return EM_ASM_INT({ return new URLSearchParams(location.search).has('od_pointer_probe') ? 1 : 0; });
#else
        return 0;
#endif
    }();
    return on != 0;
}

void Game::run() {
#if defined(__EMSCRIPTEN__)
    // ─── ?autostart=1 : ENTER A WORLD WITHOUT A CLICK ─────────────────────
    //
    // A development hook, for the same reason ?devlog=1 exists. The failure
    // being chased only happens when a world loads, and no synthetic mouse or
    // keyboard event reaches raylib through the automation available here --
    // hovering a menu item does not even highlight it. Without this the only
    // way to exercise the load path on the web build is to ask a person with
    // a phone, which is a slow way to test a wasm trap.
    //
    // Off unless the URL asks, exactly like the log hook, so a shipped build
    // is untouched.
    if (EM_ASM_INT({
            return new URLSearchParams(location.search).get('autostart') === '1' ? 1 : 0;
        })) {
        printf("[autostart] entering a world\n");
        fflush(stdout);
        startQuickStart();
    }

    // ─── ?join=CODE : AN INVITE SOMEBODY CAN CLICK ────────────────────────
    //
    // The invite used to be text: a code to read, paste and type. That only
    // works for somebody who ALREADY has the game -- which is everybody the
    // host could have invited anyway, so it grew nothing. A link opens the
    // browser build with the code already in it, so a friend who has never
    // heard of this lands on the join screen rather than on a download page.
    //
    // MARSHALLED A CHARACTER AT A TIME, deliberately. Pulling a string out of
    // JS wants stringToUTF8 or EM_ASM_PTR and neither is known to be exported
    // by this build -- UTF8ToString is the only direction proven here. Invite
    // codes are A-Z, 0-9 and dashes (ServerBook::validCode), so charCodeAt is
    // exact for them and the mask below cannot mangle anything legitimate.
    {
        EM_ASM({
            window.__odJoin = new URLSearchParams(location.search).get('join') || "";
        });
        const int n = EM_ASM_INT({ return window.__odJoin.length; });
        if (n > 0 && n <= 20) {
            std::string joinCode;
            for (int i = 0; i < n; ++i)
                joinCode.push_back((char)(EM_ASM_INT({
                    return window.__odJoin.charCodeAt($0) & 0x7F;
                }, i)));
            // Validated before it reaches the UI: a junk ?join= must land on an
            // ordinary menu, not on a join screen primed to fail.
            if (ServerBook::validCode(joinCode)) {
                printf("[join] invite code from the URL\n");
                fflush(stdout);
                openMultiplayerMenu();
                m_mpPage = MpPage::Join;
                m_mpAddressField.clear();   // a link is always a relayed game
                m_mpCodeField = joinCode;
            }
        }
    }
#endif
    while (m_running && !WindowShouldClose()) {
        // The editor's pointer and keys, read once at the top of the frame so
        // that every question asked below this line gets a consistent answer.
        // A no-op unless OD_DEV_VIEW is set and something is sending.
        devinput::poll();
        float dt = GetFrameTime();
        pumpAccount();   // sign-in replies land on every screen, not only Account's
        if (m_currentScreen != SCREEN_PLAYING) menuThemeTick(dt);   // live reload of an edited theme

        // ── WHICH SCREEN WAS THE BUTTON PRESSED ON? ──
        //
        // Some screens act on IsMouseButtonPressed and some on
        // IsMouseButtonReleased, and a press that CHANGES the screen hands the
        // release to whatever is drawn at the same point on the next one. One
        // physical click then does two things on two screens.
        //
        // It is not hypothetical: the mod menu's "Back" sits at
        // (W-140, H-52, 100x36) and acts on PRESS; the main menu's "Tutorial"
        // sits at (W-170, H-66, 148x44) and acts on RELEASE. The two overlap
        // almost entirely, so leaving the mod menu started the tutorial.
        //
        // Recorded here rather than guarded at each call site, because the
        // bug belongs to the pair and not to either button -- and the next
        // pair would otherwise be found the same way this one was.
        if (IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) m_pressScreen = m_currentScreen;

        // ── POINTER PROBE (OD_POINTER_PROBE, or ?od_pointer_probe on web) ──
        // One line per left press: where the OS said the pointer was, and where
        // the game's own getMouse() puts it. tests/web_pointer_probe.mjs clicks
        // at known spots and fails if got*ui (screen px) is not the click. That
        // is the regression 9b05bd28 fixed: pointerScale() silently became dpr
        // on web and every click landed at 1/dpr of the cursor.
        if (odPointerProbeOn() && IsMouseButtonPressed(MOUSE_LEFT_BUTTON)) {
            const Vector2 raw = GetMousePosition(), got = getMouse();
            printf("[POINTER] raw=%.1f,%.1f got=%.1f,%.1f dpi=%.3f ui=%.3f screen=%dx%d render=%dx%d\n",
                   raw.x, raw.y, got.x, got.y, m_dpiScale, odUi::scale(),
                   GetScreenWidth(), GetScreenHeight(), GetRenderWidth(), GetRenderHeight());
            fflush(stdout);
        }

        // ── ABOVE EVERY EARLY-OUT IN THIS LOOP, WHICH IS THE WHOLE POINT ──
        //
        // Web: one queued request per frame, where the stack is shallow and
        // ASYNCIFY can unwind cheaply. A no-op on desktop, where the same work
        // is already running on threads. See util/Async.h.
        //
        // This used to sit sixty lines further down, below the popup, admin and
        // host-report branches -- each of which `continue`s. So opening the
        // Admin screen queued its fetch and then took a branch that skipped the
        // only thing that could ever run it: the panel sat on "Fetching..."
        // forever, and every later request queued behind it. Anything that
        // draws a modal and continues would have done the same, so the fix is
        // the position, not a pump() in each branch.
        odasync::pump();

        // Before anything reads input. The pad's virtual cursor and its
        // synthetic buttons are what getMouse() and the shims in
        // GameInternals.h hand to every screen, so they have to be current for
        // this frame before the first screen asks.
        //
        // IN RAW POINTER PIXELS. Both cursors hold what the device reported,
        // and getMouse() divides by the UI scale afterwards; m_screenW/H are
        // the LOGICAL size. Clamping one against the other pinned every touch
        // on a 1.2x phone to the left 5/6 and top 5/6 of the screen, so the
        // menu's corner buttons, the sidebar and Process Turn took no taps.
        const float rawPerLogical = odUi::scale() / (m_dpiScale > 0.0f ? m_dpiScale : 1.0f);
        const int rawW = (int)lroundf((float)m_screenW * rawPerLogical);
        const int rawH = (int)lroundf((float)m_screenH * rawPerLogical);
        odTouch::setRawPerLogical(rawPerLogical);
        odPad::update(dt, rawW, rawH);
        // After the pad, so a device with both lets the last thing touched win.
        odTouch::update(dt, rawW, rawH);
        osk::setTouchDriving(odTouch::active());

        // Above the popup early-out below: the music stream has to be fed on
        // every frame, and a popup is exactly when it must not stutter.
        Audio::get().update(dt);
        updateMusic(dt);
        // Beside them and for the same reason: the mod bus is mixed on the
        // audio thread and reads its gains from here, so this has to run on
        // every frame and on every screen. Game::update() was the wrong home
        // -- it is only called on the gameplay branch, so a mod's sound went
        // unmixed at the menu, which is exactly where a mod load plays one.
        pumpModAudio();
        advanceModEffects();
        // Also above the early-out: the resource panel is a system control, not
        // a game screen, so it has to answer F10 even with a popup up.
        samplePerformance();
        updateResourcePanel();

        // A network game has to be pumped every frame, not only while the
        // multiplayer screen is up -- it spends its life on the map, and a host
        // that stopped listening there would drop every player the moment the
        // game began.
        if (m_netHost || m_netSession) {
            mpDrainEvents();
            mpHostTurnUpdate();
        }

        // Web only, and cheap unless something actually changed: writes the
        // player's state back to IndexedDB so a reload does not lose it. Above
        // the popup early-out, so a session that sits on a diplomacy popup
        // still gets saved. See util/WebPersist.h.
        odPersistTick(m_dataDir);

        updateNotifications();
        achFrame();
        updatePopup();
        // Block all other update when popup is active (draw popup overlay on any screen)
        if (!m_popupQueue.empty()) {
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            // Still NOT drawInner(): it draws and takes clicks in one pass, so
            // the world behind would answer presses meant for the popup. The
            // captured frame gives the same picture and cannot be clicked.
            if (m_popupBackdrop.id != 0) {
                // POSITIVE height. LoadImageFromScreen() already returns the
                // frame the right way up -- raylib's rlReadScreenPixels flips
                // the bottom-up rows glReadPixels hands it. The negative
                // source height here flipped it a SECOND time, so the world
                // drawn behind every popup was upside down. (A negative height
                // is what a RenderTexture needs; a screen grab is not one.)
                DrawTexturePro(m_popupBackdrop,
                               {0, 0, (float)m_popupBackdrop.width, (float)m_popupBackdrop.height},
                               {0, 0, (float)m_screenW, (float)m_screenH},
                               {0, 0}, 0.0f, WHITE);
            }
            drawPopup();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
            // A popup takes the whole frame, including the walk's own tick --
            // so the walk answers it here or waits for a click that is never
            // coming. See Game_TutorialWalk.cpp.
            if (m_walk) walkDismissPopup();
            if (m_ojhFps) m_popupQueue.clear();
            // And the screenshot tour, for the same reason: a shot of a popup
            // (exile-popup) would otherwise wait here for ever.
            if (m_shotTour && !tickScreenshotTour()) m_running = false;
            continue;
        }
        // The queue is empty: the picture has done its job.
        if (m_popupBackdrop.id != 0) {
            UnloadTexture(m_popupBackdrop);
            m_popupBackdrop = Texture2D{};
        }

        // The report form takes the frame, exactly as a popup does. Not because
        // it is urgent -- it is not -- but because it is a text field, and a
        // keystroke that also reaches the screen underneath is how a player
        // typing "settlement" ends up somewhere else entirely.
        // One grace frame before the form becomes modal, when nothing has been
        // captured yet: the screen behind draws normally and endFrame -- which
        // takes the picture before it draws the form -- gets the world rather
        // than the black this branch would otherwise have just cleared to.
        //
        // In play this never runs: the form is opened from update(), so the
        // frame it opens on already draws the screen. It is for the callers
        // that open it from outside a drawn frame, the screenshot tour being
        // the one that does.
        // Mail, on the same terms as the report form and for the same reason:
        // it is a text field, and a keystroke that also reaches the map is how
        // a letter mentioning "next" also steps to the next province.
        if (m_devReportsOpen && !m_feedbackOpen) {
            m_screenW = GetScreenWidth();
            m_screenH = GetScreenHeight();
            updateDevReports();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            if (m_currentScreen == SCREEN_MENU) drawMenuBackground();
            endFrame();
            if (m_shotTour && !tickScreenshotTour()) m_running = false;
            if (m_ojhFps && !tickOjhFps()) m_running = false;
            if (m_llmLetter && !tickLlmLetterWalk()) m_running = false;
            continue;
        }

        if (m_hostReportsOpen && !m_feedbackOpen) {
            m_screenW = GetScreenWidth();
            m_screenH = GetScreenHeight();
            updateHostReports();
            if (m_currentScreen == SCREEN_PLAYING) { drawInner(); endFrame(); }
            else { BeginDrawing(); ClearBackground(BLACK); endFrame(); }
            if (m_shotTour && !tickScreenshotTour()) m_running = false;
            if (m_ojhFps && !tickOjhFps()) m_running = false;
            if (m_llmLetter && !tickLlmLetterWalk()) m_running = false;
            continue;
        }

        // Whether there is anybody to write to can change without the Mail
        // screen being open at all -- a model finishes pulling, a runner is
        // started, an endpoint is typed. Reconciled here, before anything
        // draws, because the sidebar button is the thing that has to notice.
        refreshLlmAvailability();
        // Keeps the runner up for as long as the game is. Self-throttled to a
        // probe every 3s and a restart attempt at most every 15s.
        pumpLlmServer();
        // Chat's socket, pumped every frame. Does nothing until a streamer has
        // pointed it at a channel; see Game_ChatPlays.cpp.
        // ── STARTING IT, WHICH NOTHING USED TO DO ──
        //
        // startChatPlays() had no caller anywhere in the game: the reader, the
        // vote tally, the overlay feed and the viewer link were all written and
        // unreachable. It needs a country, so the earliest honest moment is
        // here -- a game is running and the player holds a seat.
        if (m_config.chatPlays && !m_config.streamChatChannel.empty() &&
            m_currentScreen == SCREEN_PLAYING && m_playerCountryId > 0 &&
            !chatPlaysActive()) {
            startChatPlays(m_config.streamChatChannel, m_playerCountryId);
        }
        // And stopping it when there is no longer a country to play.
        if (chatPlaysActive() &&
            (m_currentScreen != SCREEN_PLAYING || !m_config.chatPlays)) {
            stopChatPlays();
        }
        pumpChatPlays();
        // What Discord shows under this player's name.
        pumpDiscordPresence();
        // The main-menu board: asks the service once per run, and collects the
        // reply whenever it lands. No service configured or no internet means
        // no board, which is the whole of the offline behaviour.
        if (m_currentScreen == SCREEN_MENU) pumpAnnouncements();

        if (m_mailOpen && !m_feedbackOpen) {
            m_screenW = GetScreenWidth();
            m_screenH = GetScreenHeight();
            updateMail();
            updateReportDialog();
            if (m_currentScreen == SCREEN_PLAYING) { drawInner(); endFrame(); }
            else { BeginDrawing(); ClearBackground(BLACK); endFrame(); }
            if (m_shotTour && !tickScreenshotTour()) m_running = false;
            if (m_ojhFps && !tickOjhFps()) m_running = false;
            if (m_llmLetter && !tickLlmLetterWalk()) m_running = false;
            continue;
        }

        if (m_feedbackOpen && m_feedbackBackdropTried) {
            // The size FIRST. This branch does not go through draw(), which is
            // where m_screenW/H are normally re-read -- so without this the
            // form lays itself out against whatever the window was before it
            // opened, and stays wrong for as long as it is up.
            m_screenW = GetScreenWidth();
            m_screenH = GetScreenHeight();
            updateFeedbackForm();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            if (m_feedbackBackdrop.id != 0) {
                DrawTexturePro(m_feedbackBackdrop,
                               {0, 0, (float)m_feedbackBackdrop.width,
                                (float)m_feedbackBackdrop.height},
                               {0, 0, (float)m_screenW, (float)m_screenH},
                               {0, 0}, 0.0f, WHITE);
            }
            endFrame();   // endFrame draws the form itself
            // The tour photographs this form, and its tick is below the
            // `continue`. Without this the tour stops dead on that shot.
            if (m_shotTour && !tickScreenshotTour()) m_running = false;
            if (m_ojhFps && !tickOjhFps()) m_running = false;
            if (m_llmLetter && !tickLlmLetterWalk()) m_running = false;
            continue;
        }
        if (m_feedbackBackdropTried) {
            if (m_feedbackBackdrop.id != 0) {
                UnloadTexture(m_feedbackBackdrop);
                m_feedbackBackdrop = Texture2D{};
            }
            m_feedbackBackdropTried = false;
        }
        
#ifdef __EMSCRIPTEN__
        // Before IsWindowResized() is consulted, not after: the browser window
        // is the authority on the web, and re-fitting here is what turns a
        // browser resize into a raylib resize at all. Cheap -- the JS side only
        // touches the canvas when the numbers actually differ.
        if (GetScreenWidth() != m_screenW || GetScreenHeight() != m_screenH ||
            m_odCanvasCheck-- <= 0) {
            m_odCanvasCheck = 30;          // ~twice a second, to catch a resize
            odFitCanvasToWindow();          // the game was never told about
        }
#endif

        if (IsWindowResized()) {
            applyUiScale();   // sets m_screenW/H; the scale may fit a new size differently
            if (m_renderer) m_renderer->resize(m_screenW, m_screenH);
            m_dpiScale = pointerScale();
            if (m_renderer) m_renderer->setDpiScale(m_dpiScale);
            if (m_currentScreen == SCREEN_MENU || m_currentScreen == SCREEN_SINGLEPLAYER) {
                // THE SAME HEIGHT GUARD AS EVERY OTHER SCREEN BELOW, and the
                // reason it was missing here is that the per-frame check
                // further down was fixed and this one was not. They are two
                // routes to the same rebuild, and the main menu -- the screen
                // a phone actually sits on -- took this one.
                //
                // A phone reports a resize continuously: the reported width
                // jitters by a pixel from frame to frame, so IsWindowResized()
                // is true forever and this branch had no condition on it. From
                // an iPhone's devlog, on the main menu, doing nothing:
                //
                //     12:13:49.159  Menu background: 1398x699
                //     12:13:50.366  Menu background: 1398x699
                //     12:13:51.574  Menu background: 1398x699
                //     ...
                //
                // One rebuild every 1.2 seconds, for ever, each one decoding
                // an 8192x4096 PNG -- 128 MB allocated and handed straight
                // back. That is the heap being churned by 100 MB/s before a
                // world has been touched, and it is why the heap figure at the
                // start of a load was never the same twice.
                //
                // The scroll reset moves inside for the same reason: resetting
                // it every frame is what stopped the background scrolling.
                if (m_screenH != m_menuBgInitScreenH) {
                    initMenuBackground();
                    m_menuBgScroll = 0;
                }
            } else if (m_currentScreen == SCREEN_FILE_BROWSER || m_currentScreen == SCREEN_MAP_SELECT || m_currentScreen == SCREEN_COUNTRY_SELECT || m_currentScreen == SCREEN_CREDITS || m_currentScreen == SCREEN_ACHIEVEMENTS || m_currentScreen == SCREEN_DOCS || m_currentScreen == SCREEN_COMMUNITY || m_currentScreen == SCREEN_CAMPAIGNS || m_currentScreen == SCREEN_MAP_EDITOR || m_currentScreen == SCREEN_MODS || m_currentScreen == SCREEN_ACCOUNT ||
                       m_currentScreen == SCREEN_MULTIPLAYER) {
                // HEIGHT ONLY. See the note on the per-frame check below.
                if (m_screenH != m_menuBgInitScreenH) {
                    initMenuBackground();
                }
            }
        }

        // On entering any menu screen, re-init background if screen size changed
        // (covers transitions back from gameplay/country-select without a resize event)
        // Handle all menu screen types, but only init once per resize
        if ((m_currentScreen == SCREEN_MENU || m_currentScreen == SCREEN_SINGLEPLAYER ||
             m_currentScreen == SCREEN_FILE_BROWSER || m_currentScreen == SCREEN_MAP_SELECT || m_currentScreen == SCREEN_CREDITS || m_currentScreen == SCREEN_ACHIEVEMENTS || m_currentScreen == SCREEN_DOCS || m_currentScreen == SCREEN_COMMUNITY || m_currentScreen == SCREEN_CAMPAIGNS || m_currentScreen == SCREEN_MAP_EDITOR || m_currentScreen == SCREEN_MODS || m_currentScreen == SCREEN_ACCOUNT ||
                       m_currentScreen == SCREEN_MULTIPLAYER) &&
            !IsWindowResized() &&
            // HEIGHT ONLY, and this is not a tidy-up.
            //
            // initMenuBackground() derives everything from m_screenH: bgH IS
            // the screen height and bgW comes from it and the image's aspect.
            // The width never enters into it. But this guard compared the
            // width too, and on a phone the reported width jitters by a pixel
            // from frame to frame -- so the condition was true forever and the
            // menu rebuilt its background EVERY FRAME.
            //
            // Each rebuild decodes an 8192x4096 image: 128 MB allocated and
            // handed back, about 1.2 seconds of work, on repeat. On a desktop
            // that is a slow menu; on an iPhone it is a dead tab, and it was
            // killing the tab before a world was ever loaded. Measured at 126
            // rebuilds in one phone session against 5 on the desktop.
            m_screenH != m_menuBgInitScreenH) {
            initMenuBackground();
        }

        if (m_currentScreen == SCREEN_SPLASH) {
            updateSplashScreen(dt);
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawSplashScreen();
            endFrame();
        } else if (m_currentScreen == SCREEN_MENU) {
            if (m_inSettings) {
                updateMenuBackground();
                updateSettingsFromMenu();
                BeginDrawing();
                ClearBackground(BLACK);
                beginFrameCapture();
                drawSettingsFromMenu();
                if (m_config.showConsole) drawConsoleWindow();
                drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
                endFrame();
            } else {
                updateMenuBackground();
                // The tutorial's opening conversation runs HERE, on the menu,
                // with no world under it -- Pr1nted is talking to the player,
                // not to a country, and there is nothing to load until he has
                // handed over. updateMainMenu is skipped while it is up so the
                // menu behind does not take the same clicks the box does.
                if (m_dialogOpen) {
                    updateDialogue(dt);
                    updateComms(dt);   // BEFORE BeginDrawing: it owns a render target
                } else {
                    updateMainMenu();
                }
                BeginDrawing();
                ClearBackground(BLACK);
                beginFrameCapture();
                drawMainMenu();
                if (m_dialogOpen) { drawComms(); drawDialogue(); }
                if (m_config.showConsole) drawConsoleWindow();
                drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
                endFrame();
            }
        } else if (m_currentScreen == SCREEN_SINGLEPLAYER) {
            updateMenuBackground();
            updateSingleplayerMenu();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawSingleplayerMenu();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_CAMPAIGNS) {
            updateMenuBackground();
            updateCampaignsMenu();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawCampaignsMenu();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_FILE_BROWSER) {
            if (m_inHistory) {
                // Turn History opened from a save's World Settings takes over
                // the whole screen until closed.
                updateHistoryScreen();
                BeginDrawing();
                ClearBackground(BLACK);
                beginFrameCapture();
                drawHistoryScreen();
                if (m_config.showConsole) drawConsoleWindow();
                endFrame();
            } else if (m_browsingSaves) {
                updateMenuBackground();
                updateWorldBrowser();
                BeginDrawing();
                ClearBackground(BLACK);
                beginFrameCapture();
                drawWorldBrowser();
                if (m_config.showConsole) drawConsoleWindow();
                drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
                endFrame();
            } else {
                updateMenuBackground();
                updateFileBrowser();
                BeginDrawing();
                ClearBackground(BLACK);
                beginFrameCapture();
                drawFileBrowser();
                if (m_config.showConsole) drawConsoleWindow();
                drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
                endFrame();
            }
        } else if (m_currentScreen == SCREEN_MAP_SELECT) {
            updateMenuBackground();
            updateMapBrowser();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawMapBrowser();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_LOADING) {
            // Throttled work: run at most one loading phase per ~33ms (30fps) so the
            // throbber gets a chance to render between heavy steps.  Draw happens
            // BEFORE work so the current throbber frame is presented before the next
            // blocking step.  (Note: no EndDrawing here during loading — raylib on
            // macOS auto-presents on the next BeginDrawing, which keeps the loading
            // screen visible.)
            double now = GetTime();
            if (now - m_lastLoadingWork >= 0.033) {
                m_lastLoadingWork = now;
                if (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE && !m_loadingFailed) {
                    // One loading phase is six to nine seconds of blocking work
                    // at worst, during which nothing here refills the music.
                    // The helper thread does it instead; the brackets are tight
                    // around the call so it cannot outlive the stall.
                    Audio::get().beginBackgroundPump();
                    updateLoading();
                    Audio::get().endBackgroundPump();
                }
            }
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            if (m_showLoadingScreen) {
                drawLoadingScreen();
            } else {
                // Loading completed — present one final frame then transition
                endFrame();
                if (m_loadingFailed) {
                    // LOAD_FINALIZE never ran, so it never cleared this. An
                    // armed Quick Start outliving the load that armed it would
                    // pick a country for whatever the player opened next.
                    m_quickStartPending = false;
                    m_currentScreen = SCREEN_MENU;
                } else if (m_currentScreen == SCREEN_LOADING) {
                    // LOAD_FINALIZE didn't set a screen (old path), default to country select
                    m_currentScreen = SCREEN_COUNTRY_SELECT;
                }
            }
        } else if (m_currentScreen == SCREEN_COUNTRY_SELECT) {
            updateCountrySelect();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawCountrySelect();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_ACHIEVEMENTS) {
            updateMenuBackground();
            updateAchievements();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawAchievements();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();
            endFrame();
        } else if (m_currentScreen == SCREEN_DOCS) {
            updateMenuBackground();
            updateDocs();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawDocs();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();
            endFrame();
        } else if (m_currentScreen == SCREEN_CREDITS) {
            updateMenuBackground();
            updateCredits();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawCredits();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_COMMUNITY) {
            updateMenuBackground();
            updateCommunityMenu();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawCommunityMenu();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_MODS) {
            updateMenuBackground();
            updateModsMenu();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawModsMenu();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_MULTIPLAYER) {
            updateMultiplayerMenu();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawMultiplayerMenu();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_ACCOUNT) {
            updateAccountMenu();
            BeginDrawing();
            ClearBackground(BLACK);
            beginFrameCapture();
            drawAccountMenu();
            if (m_config.showConsole) drawConsoleWindow();
            drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
            endFrame();
        } else if (m_currentScreen == SCREEN_MAP_EDITOR) {
            if (m_mapEditor) {
                // The editor's toolbar can ask for the settings screen. Game
                // owns that screen, so the editor only raises the request and
                // this decides what to run -- the editor keeps drawing behind
                // it, which is what makes it read as an overlay on the work
                // rather than as having left the project.
                if (m_mapEditor->consumeSettingsRequest()) {
                    m_inSettings = true;
                    Audio::get().playSfx("click_light");
                    m_settingsTab = AUDIO_TAB;
                    m_settingsIndex = 0;
                    m_settingsScroll = 0;
                }
                if (m_inSettings) updateSettingsFromMenu();
                else updateMapEditor();
                BeginDrawing();
                ClearBackground(BLACK);
                beginFrameCapture();
                drawMapEditor();
                if (m_inSettings) drawPauseMenu();
                if (m_config.showConsole) drawConsoleWindow();
                drawDebugOverlay();  // self-gates on debugMode; the resource panel is not gated
                endFrame();
            } else {
                m_currentScreen = SCREEN_MENU;
            }
        } else {
            update(dt);
            draw();
        }

        // Last thing in the frame, so a shot is always of a screen that has
        // just been drawn rather than one that is about to be. Inert unless
        // --screenshots asked for a tour; see Game_Screenshots.cpp.
        if (m_shotTour && !tickScreenshotTour()) m_running = false;
        if (m_ojhFps && !tickOjhFps()) m_running = false;
        // Same place, same reason: the walk asks what the frame just drew.
        if (m_walk && !tickTutorialWalk()) m_running = false;
        if (m_llmLetter && !tickLlmLetterWalk()) m_running = false;
    }
}



// ────────────────────────────────────────────────────────────────────────────
// Music selection
// ────────────────────────────────────────────────────────────────────────────

namespace {
// Long enough to read a title and an author without looking for it, short
// enough that it is gone before it becomes part of the screen.
constexpr float TOAST_SECONDS = 4.5f;
constexpr float TOAST_FADE    = 0.45f;
}  // namespace

Mood Game::currentMood() {
    const double now = GetTime();
    if (m_moodStamp >= 0.0 && now - m_moodStamp < 0.5) return m_mood;
    m_moodStamp = now;

    Mood m;
    if (m_currentScreen == SCREEN_MAP_EDITOR) {
        // Building something, with nothing at stake.
        m = { 0.10f, 0.35f, 0.15f };
    } else if (m_currentScreen != SCREEN_PLAYING) {
        // Menus, browsers, loading. NOT neutral, which was the first guess and
        // the wrong one: neutral is closest to whatever the calmest track in the
        // library happens to be, so the main theme would never play on the main
        // menu. A title screen is poised and ceremonial -- about to begin rather
        // than at rest -- and this is the point that says so.
        m = { 0.35f, 0.45f, -0.15f };
    } else {
        const Country* pc = m_countries.getCountry(m_playerCountryId);
        if (!pc) { m_mood = { 0.2f, 0.4f, 0.0f }; return m_mood; }

        int wars = 0;
        std::vector<std::string> enemies;
        auto rel = m_relations.find(pc->isoA3);
        if (rel != m_relations.end())
            for (const auto& [other, r] : rel->second)
                if (r.war) { ++wars; enemies.push_back(other); }

        // One pass over the map serves three questions: how much the player
        // holds, how much each enemy holds, and how close to revolt the
        // player's own provinces are. Walking it three times would be the same
        // answer for three times the cost.
        int mine = 0;
        float unrest = 0.0f;
        std::unordered_map<int, int> provsByCid;
        for (const auto& [id, p] : m_provinces.getAllProvinces()) {
            ++provsByCid[p.countryId];
            if (p.countryId == m_playerCountryId) {
                ++mine;
                unrest += getProvinceRebellionChance(id, m_playerCountryId);
            }
        }

        // Re-baseline on a different country: a new game, a loaded save or a
        // country switch all change who "we" are, and comparing the new holding
        // against the old one would read as a catastrophic loss.
        if (m_moodBaselineCid != m_playerCountryId) {
            m_moodBaselineCid = m_playerCountryId;
            m_moodBaseline = mine;
        }

        // One war is already the difference in kind; further wars only deepen
        // it. Scaling linearly from zero would have a single desperate war
        // scoring calmer than peace does in the menus.
        m.tension = (wars == 0) ? 0.15f
                                : std::clamp(0.55f + 0.15f * (float)(wars - 1), 0.0f, 1.0f);
        m.energy  = 0.30f + 0.50f * m.tension;

        // Whether the empire has grown since this country was picked up. The
        // x10 is what makes losing a tenth of it read as fully bleak rather
        // than as a rounding error.
        const float trend = (m_moodBaseline > 0)
            ? (float)(mine - m_moodBaseline) / (float)m_moodBaseline : 0.0f;
        m.valence = std::clamp(trend * 10.0f, -1.0f, 1.0f);

        // Money trouble. Deliberately measured as RUNWAY -- how many turns the
        // reserve survives the current bleed -- rather than as a treasury
        // number, because "broke" means nothing without knowing the burn rate:
        // a small country with a small deficit is fine, a large one haemorrhaging
        // is not, and the raw balance cannot tell them apart.
        float trouble = 0.0f;
        if (pc->treasury < 0.0) {
            trouble = 1.0f;                      // already in the red
        } else {
            const CountryIncomeSnapshot inc = computeCountryIncome(m_playerCountryId);
            const float net = inc.gross + inc.resource + inc.pop - inc.expenses;
            if (net < 0.0f) {
                const float runway = (float)(pc->treasury / -net);
                // Forty turns of reserve is comfortable; none is total.
                trouble = std::clamp(1.0f - runway / 40.0f, 0.0f, 1.0f);
            }
        }
        if (trouble > 0.0f) {
            // Bleak without being martial: the threat is that nothing can be
            // paid for, not that anything is attacking.
            m.valence = std::clamp(m.valence - 0.70f * trouble, -1.0f, 1.0f);
            m.energy  = std::clamp(m.energy  - 0.15f * trouble, 0.0f, 1.0f);
            m.tension = std::clamp(m.tension + 0.15f * trouble, 0.0f, 1.0f);
        }

        // ── Who are we fighting? ──────────────────────────────────────────
        // A rebellion or a far smaller neighbour is a different experience from
        // a peer war: still loud, but not frightening. Rebel CIDs start at
        // REBEL_CID_MIN, so a breakaway is recognisable without comparing sizes
        // at all; everyone else is judged on how much of the map they hold.
        float asymmetry = 0.0f;   // 0 peer or stronger .. 1 far weaker
        if (wars > 0 && mine > 0) {
            int biggestEnemy = 0;
            bool allRebels = true;
            for (const std::string& iso : enemies) {
                const Country* ec = m_countries.getCountryByCode(iso);
                if (!ec) continue;
                if (ec->id < REBEL_CID_MIN) allRebels = false;
                auto it = provsByCid.find(ec->id);
                if (it != provsByCid.end()) biggestEnemy = std::max(biggestEnemy, it->second);
            }
            const float ratio = (float)biggestEnemy / (float)mine;
            // Even odds is 0; a quarter of our size or less is total.
            asymmetry = std::clamp(1.0f - ratio / 0.75f, 0.0f, 1.0f);
            if (allRebels) asymmetry = std::max(asymmetry, 0.8f);
        }
        // Being the bigger country is not the same as winning. An empire coming
        // apart is usually at war with something small -- its own breakaways --
        // and reading that as confidence is exactly backwards, so the whole
        // effect is scaled by how the map is actually going.
        if (m.valence < 0.0f) asymmetry *= std::max(0.0f, 1.0f + m.valence);

        if (asymmetry > 0.0f) {
            // Confident rather than threatened: the noise stays, the fear goes.
            // Tension drops only a little on purpose -- dropping it far landed
            // the mood on top of the research theme, and a one-sided war is
            // still a war, which is the whole distinction being drawn here.
            m.tension = std::clamp(m.tension - 0.12f * asymmetry, 0.0f, 1.0f);
            m.energy  = std::clamp(m.energy  + 0.20f * asymmetry, 0.0f, 1.0f);
            m.valence = std::clamp(m.valence + 0.45f * asymmetry, -1.0f, 1.0f);
        }

        // ── Politics ──────────────────────────────────────────────────────
        // Treaties standing rather than wars declared: alliances, pacts and
        // guarantees are the whole of what a country does with its neighbours
        // when it is not fighting them, so how many it holds is how far the
        // situation has become a diplomatic one.
        if (wars == 0 && rel != m_relations.end()) {
            int treaties = 0;
            for (const auto& [other, r] : rel->second)
                if (!r.war && (r.alliance || r.nonAggression || r.guarantee))
                    ++treaties;
            // The first two are subtracted, not counted: a pact with each
            // neighbour is ordinary, and starting the scale at zero would make
            // every country at peace a political one. Eight is a web.
            const float politics = std::clamp((float)(treaties - 2) / 6.0f, 0.0f, 1.0f);
            m.tension = std::clamp(m.tension + 0.15f * politics, 0.0f, 1.0f);
            m.energy  = std::clamp(m.energy  + 0.13f * politics, 0.0f, 1.0f);
            m.valence = std::clamp(m.valence + 0.20f * politics, -1.0f, 1.0f);
        }

        // ── Rebuilding ────────────────────────────────────────────────────
        // Peace right after a war does not look different from any other peace
        // in a snapshot, so the last war has to be remembered.
        if (wars > 0) m_moodLastWarTurn = m_turnCount;
        if (wars == 0 && m_moodLastWarTurn >= 0) {
            const int since = m_turnCount - m_moodLastWarTurn;
            const float recent = std::clamp(1.0f - (float)since / 40.0f, 0.0f, 1.0f);
            m.energy  = std::clamp(m.energy  + 0.20f * recent, 0.0f, 1.0f);
            m.valence = std::clamp(m.valence + 0.35f * recent, -1.0f, 1.0f);
        }

        // ── Arming ────────────────────────────────────────────────────────
        // Army and navy upkeep as a share of income, and only while at peace:
        // a country spending heavily on forces it is not using is preparing to.
        if (wars == 0) {
            const CountryIncomeSnapshot mil = computeCountryIncome(m_playerCountryId);
            const float income = mil.gross + mil.resource + mil.pop;
            if (income > 1.0f) {
                const float share = (mil.armyExpenses + mil.navyExpenses) / income;
                // A third of the budget on forces is already a war footing.
                const float arming = std::clamp((share - 0.10f) / 0.25f, 0.0f, 1.0f);
                m.tension = std::clamp(m.tension + 0.30f * arming, 0.0f, 1.0f);
                m.energy  = std::clamp(m.energy  + 0.30f * arming, 0.0f, 1.0f);
                m.valence = std::clamp(m.valence + 0.10f * arming, -1.0f, 1.0f);
            }
        }

        // ── Something about to go wrong ───────────────────────────────────
        // Rebellion pressure across the player's own provinces. This is the one
        // signal that rises BEFORE anything visible happens, which is why it
        // raises tension while LOWERING energy -- dread, not alarm.
        if (mine > 0) {
            const float avgUnrest = unrest / (float)mine;
            // The loyalty floor is what a province must exceed to revolt at all,
            // so it is the natural zero point for "is this becoming a problem".
            const float risk = std::clamp((avgUnrest - REBELLION_LOYALTY_FLOOR) / 6.0f, 0.0f, 1.0f);
            m.tension = std::clamp(m.tension + 0.35f * risk, 0.0f, 1.0f);
            m.energy  = std::clamp(m.energy  - 0.25f * risk, 0.0f, 1.0f);
            m.valence = std::clamp(m.valence - 0.35f * risk, -1.0f, 1.0f);
        }

        // ── Research ──────────────────────────────────────────────────────
        // An active research project is the one thing the player can be busy
        // with that the map does not show. Scaled by how much of the budget is
        // actually committed, so a token allocation is a nudge and a real push
        // is what moves the music -- at the default quarter this barely
        // registers, and near full commitment it takes over.
        bool anyProject = false;
        for (const auto& g : m_researchGroups) anyProject |= (g.activeNode >= 0);
        if (anyProject) {
            const float commit = std::clamp(m_researchAllocation, 0.0f, 1.0f);
            m.energy  = std::clamp(m.energy  + 0.35f * commit, 0.0f, 1.0f);
            m.valence = std::clamp(m.valence + 0.45f * commit, -1.0f, 1.0f);
        }
    }

    m_mood = m;
    return m_mood;
}

float Game::mapAtmosphereIntensity() const {
    float zoom = 0.0f, minZoom = 0.0f;
    if (m_currentScreen == SCREEN_PLAYING && m_renderer) {
        zoom = m_renderer->getZoom();
        minZoom = m_renderer->getMinZoom();
    } else if (m_currentScreen == SCREEN_MAP_EDITOR && m_mapEditor) {
        zoom = m_mapEditor->getZoom();
        minZoom = m_mapEditor->getMinZoom();
    } else {
        return 0.0f;   // menus and everything else stay dry
    }
    if (zoom <= 0.0f || minZoom <= 0.0f) return 0.0f;

    // Zoom is multiplicative, so "how far in are we" is a ratio and the curve
    // has to be logarithmic. Measured against the fit-to-screen level rather
    // than a fixed number, because what counts as zoomed out depends on the map
    // and the window. Dry once the view is ZOOM_DRY_RATIO times closer than
    // that, which on a world map is roughly continent-sized.
    constexpr float ZOOM_DRY_RATIO = 8.0f;
    const float t = std::log(zoom / minZoom) / std::log(ZOOM_DRY_RATIO);
    return 1.0f - std::clamp(t, 0.0f, 1.0f);
}

void Game::updateMusic(float dt) {
    // Consumed unconditionally, then shown only if the option is on. Leaving
    // the flag set while the toast is disabled would make the next track the
    // player enables it for pop up instantly and out of context.
    TrackInfo changed;
    if (Audio::get().takeTrackChange(changed) && m_config.nowPlayingToast) {
        m_toast = changed;
        m_toastTimer = TOAST_SECONDS;
    }
    if (m_toastTimer > 0.0f) m_toastTimer -= dt;

    Audio::get().setAtmosphereIntensity(mapAtmosphereIntensity());

    // playForContext returns immediately when the context has not changed, so
    // this runs unconditionally rather than tracking screen transitions here.
    switch (m_currentScreen) {
        case SCREEN_SPLASH:
            // Whatever silence the game started in. Opening a logo fade over a
            // track that starts mid-phrase sounds like a mistake.
            break;
        case SCREEN_PLAYING:
            Audio::get().playForContext("game", currentMood());
            break;
        case SCREEN_MAP_EDITOR:
            Audio::get().playForContext("editor", currentMood());
            break;
        default:
            // Every menu, browser and loading screen is one context. They are
            // places the player passes through rather than sits in, and a track
            // restarting on each hop between them would be worse than one that
            // carries across.
            Audio::get().playForContext("menu", currentMood());
            break;
    }
}

// ────────────────────────────────────────────────────────────────────────────
// Now-playing toast
// ────────────────────────────────────────────────────────────────────────────

void Game::showNowPlayingToast() {
    TrackInfo t = Audio::get().nowPlaying();
    if (t.title.empty()) return;
    m_toast = t;
    m_toastTimer = TOAST_SECONDS;
}

void Game::drawNowPlayingToast() {
    if (m_toastTimer <= 0.0f || m_toast.title.empty()) return;

    // Eased at both ends so it never blinks out mid-frame.
    float alpha = 1.0f;
    const float shown = TOAST_SECONDS - m_toastTimer;
    if (shown < TOAST_FADE)         alpha = shown / TOAST_FADE;
    else if (m_toastTimer < TOAST_FADE) alpha = m_toastTimer / TOAST_FADE;
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    const auto A = [&](int v) { return (unsigned char)std::clamp((int)(v * alpha), 0, 255); };

    // The toast draws on every screen, including ones reached before the
    // Unicode atlas exists, and raylib's built-in font has no glyph for a
    // musical note or an em dash -- which is why the decoration here is plain
    // ASCII and always will be.
    //
    // The WORDS are translated, but only when there is a font able to draw
    // them: without the atlas a translated label would come out as a row of
    // boxes, which is worse than reading it in English. The song's own title
    // and the artist's name are never translated -- they are names.
    const bool canDrawUnicode = odText::ready();
    const char* kicker = canDrawUnicode ? T("NOW PLAYING") : "NOW PLAYING";
    const std::string title = m_toast.title;
    const std::string author =
        m_toast.author.empty()
            ? std::string()
            : TextFormat(canDrawUnicode ? T("by %s") : "by %s", m_toast.author.c_str());

    const int kickerSize = 12, titleSize = 22, authorSize = 14;
    const int padX = 16, padY = 12, accentW = 3;

    int textW = std::max(MeasureText(kicker, kickerSize), MeasureText(title.c_str(), titleSize));
    if (!author.empty()) textW = std::max(textW, MeasureText(author.c_str(), authorSize));

    const int boxW = textW + padX * 2 + accentW;
    const int boxH = padY * 2 + kickerSize + 6 + titleSize + (author.empty() ? 0 : 4 + authorSize);
    // Bottom-left: notifications already own the top-right corner. The margin
    // clears the version string the main menu draws at screenH - 24 in 14px,
    // which the toast otherwise sits directly on top of.
    const int x = 24;
    const int y = m_screenH - boxH - 46;

    const Color accent = hexToColor(m_config.accent());
    DrawRectangleRounded({ (float)x, (float)y, (float)boxW, (float)boxH }, 0.12f, 8,
                         Color{ 12, 12, 18, A(225) });
    DrawRectangleRoundedLines({ (float)x, (float)y, (float)boxW, (float)boxH }, 0.12f, 8,
                              Color{ accent.r, accent.g, accent.b, A(90) });
    // Accent spine down the left edge, inset so the rounding does not clip it.
    DrawRectangle(x + 1, y + 8, accentW, boxH - 16, Color{ accent.r, accent.g, accent.b, A(230) });

    int ty = y + padY;
    const int tx = x + accentW + padX;
    DrawText(kicker, tx, ty, kickerSize, Color{ accent.r, accent.g, accent.b, A(215) });
    ty += kickerSize + 6;
    DrawText(title.c_str(), tx, ty, titleSize, Color{ 245, 245, 250, A(255) });
    if (!author.empty()) {
        ty += titleSize + 4;
        DrawText(author.c_str(), tx, ty, authorSize, Color{ 170, 170, 185, A(200) });
    }
}

void Game::endFrame() {
    // FIRST: the frame itself, if a mod redirected it. Everything below this
    // line is the always-on-top layer and is drawn clean, on purpose -- see
    // Game::beginFrameCapture.
    endFrameCapture();
    // Everything that has to sit above all other drawing goes here. run() has
    // fifteen separate draw blocks, one per screen state, and threading a new
    // overlay through each of them is how one of them ends up missing it.
    drawNowPlayingToast();
    drawAchievementToast();
    // Manual long-form: a block of text to carry between players by hand. It
    // belongs here rather than on one screen because the moment it appears --
    // a turn resolving, orders being submitted -- can land while the player is
    // on the map or in the lobby, and a turn nobody was shown is a turn nobody
    // sent.
    mpDrawManualExchange(m_screenW, m_screenH);

    // The report form, above everything, on every screen -- the menu, the map,
    // the map editor. Captured BEFORE it draws, so the picture behind it is the
    // screen the player is reporting rather than the form itself.
    if (m_feedbackOpen && !m_feedbackBackdropTried) {
        m_feedbackBackdropTried = true;
        Image shot = LoadImageFromScreen();
        if (shot.data) {
            m_feedbackBackdrop = LoadTextureFromImage(shot);
            UnloadImage(shot);
        }
    }
    drawDevReports();
    drawMail();
    drawMailNotice();
    drawReportDialog();   // over the mail, since it is opened from it
    drawHostReports();
    drawFeedbackForm();
    drawFeedbackNotice();   // over the form, not under it
    drawUsagePrompt();
    drawPersistWarning();
    drawRatingPrompt();
    drawMpInvite();       // self-gates on the main menu
    drawSupportPrompt();  // same corner, same gate, stands down for the invite
    drawPadCursor();

    // --- the live modding loop, off unless OD_DEV_WATCH / OD_DEV_VIEW ---
    //
    // Here rather than in the mods menu because a modder watching their change
    // take effect is looking at the GAME, not at a list of mods. The frame is
    // published before EndDrawing, which is the last moment the back buffer
    // still holds it.
    if (devlink::modsChanged(ModManager::get().modsDir())) {
        syncModNetContext();   // setNetContext must precede reloadAll
        ModManager::get().reloadAll();
        clearModThumbnails();
        m_modFeedback = "Reloaded: a mod file changed";
        m_modFeedbackTimer = 2.0f;
        // Said out loud as well as on screen: the feedback toast only shows in
        // the mod menu, and the person waiting for this is usually looking at
        // their editor rather than at the game.
        std::fprintf(stderr, "[devlink] a mod file changed -- modloader reloaded\n");
        std::fflush(stderr);
    }
    if (devlink::focusRequested()) SetWindowFocused();
    devlink::publishFrame();

    // LAST, over everything: it is a keyboard, and a keyboard is in front of
    // the thing being typed into. It draws nothing unless a field asked for a
    // character during this frame -- see TouchKeyboard.h.
    // The refusal marker for Sound Cues, at the pointer (src/Access.h).
    odAccess::drawCue(getMouse());

    osk::draw();
    osk::endFrame();

    if (m_shotLoading) {
        if (m_currentScreen == SCREEN_PLAYING && m_popupBackdrop.id == 0) {
            Image shot = LoadImageFromScreen();
            if (shot.data) { m_popupBackdrop = LoadTextureFromImage(shot); UnloadImage(shot); }
        }
        drawLoadingContents();
    }

    // A requested capture (the screenshot tour, the letter check): taken here,
    // over everything, while the back buffer still holds this frame. Flushed
    // first, since raylib only sends its batch to the framebuffer at EndDrawing.
    if (!m_frameCapturePath.empty()) {
        rlDrawRenderBatchActive();
        TakeScreenshot(m_frameCapturePath.c_str());
        m_frameCapturePath.clear();
    }

    EndDrawing();

#ifdef __EMSCRIPTEN__
    // Take down the HTML boot screen, ONCE, and only now.
    //
    // This is the first moment there is something behind it worth showing. The
    // earlier signals all lie by some margin: the runtime is initialised before
    // main() runs, and main() then opens a window, rasterises a font and
    // decodes the menu background before it draws anything -- seconds during
    // which dismissing the overlay reveals a black canvas, which is the exact
    // failure the overlay was added to remove.
    //
    // In endFrame rather than in run(), because run() presents frames from two
    // places: the popup path draws and continues without reaching the bottom of
    // the loop, and a build that opens on a popup would never have fired this.
    static bool bootDismissed = false;
    if (!bootDismissed) {
        bootDismissed = true;
        EM_ASM({ if (window.odBootDone) window.odBootDone(); });
    }
#endif
}

// The controller's cursor, which the operating system is not drawing because as
// far as it is concerned nothing is pointing at anything. A stick that moves an
// invisible pointer is not a control scheme, and this is the whole difference
// between the pad being usable and being a mystery -- so it is drawn last, over
// every screen, and only while the pad is the thing holding the pointer.
void Game::drawPadCursor() {
    if (!odPad::active()) return;
    const Vector2 c = odPad::cursor();
    const Color accent = hexToColor(m_config.accent());
    // An arrow, not a dot: a dot on this map reads as a unit marker. Outlined in
    // black so it stays visible over the accent-coloured UI as well as the sea.
    const Vector2 tip   = { c.x, c.y };
    const Vector2 tail  = { c.x + 11.0f, c.y + 15.0f };
    const Vector2 wing  = { c.x + 1.5f,  c.y + 18.0f };
    DrawTriangle(tip, wing, tail, BLACK);
    DrawTriangle({tip.x + 1, tip.y + 2}, {wing.x, wing.y - 3}, {tail.x - 3, tail.y - 1}, accent);
}

// ────────────────────────────────────────────────────────────────────────────
// Settings > Audio sliders
// ────────────────────────────────────────────────────────────────────────────

namespace {
constexpr float SLIDER_W = 320.0f;
constexpr float SLIDER_H = 8.0f;
// Under the label, not beside it. The label is centred and its width changes
// as the percentage does ("9%" to "100%"), so a bar beside it would shift.
constexpr float SLIDER_DY = 44.0f;
}  // namespace

Rectangle Game::sliderBarRect(int y, int centerX) const {
    return { (float)centerX - SLIDER_W / 2.0f, (float)y + SLIDER_DY, SLIDER_W, SLIDER_H };
}

void Game::drawSliderWidget(Rectangle bar, float t, bool active, int steps) const {
    const Color accent = hexToColor(m_config.accent());
    t = std::clamp(t, 0.0f, 1.0f);

    DrawRectangleRounded(bar, 1.0f, 6, Color{255, 255, 255, 36});
    Rectangle fill = bar;
    fill.width = bar.width * t;
    // Below one bar-height the rounded rect degenerates into a smear.
    if (fill.width >= SLIDER_H) DrawRectangleRounded(fill, 1.0f, 6, accent);

    // Stops are drawn from the same fraction the thumb and the hit test use.
    // They disagreed before: ticks at i/(n-1), thumb at (i+0.5)/n, so the
    // handle never once sat on the stop it was reporting.
    if (steps > 1) {
        for (int i = 0; i < steps; ++i) {
            const float f = (float)i / (float)(steps - 1);
            const int tx = (int)(bar.x + bar.width * f);
            const int th = (i == 0 || i == steps - 1) ? 12 : 6;
            DrawRectangle(tx, (int)(bar.y + bar.height) + 2, 2, th,
                          Color{140, 140, 140, 200});
        }
    }

    const int kx = (int)(bar.x + bar.width * t);
    const int ky = (int)(bar.y + bar.height * 0.5f);
    const float kr = active ? 9.0f : 7.0f;
    DrawCircle(kx, ky, kr, accent);
    DrawCircle(kx, ky, kr - 3.0f, Color{20, 20, 28, 255});
}

bool Game::sliderInteract(Rectangle bar, int steps, float& t, bool& owns) {
    const Vector2 mouse = getMouse();
    // Eight pixels of bar is not a mouse target; the grab band is the row.
    const Rectangle grab = { bar.x - 10.0f, bar.y - 16.0f,
                             bar.width + 20.0f, bar.height + 32.0f };

    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
        CheckCollisionPointRec(mouse, grab)) {
        owns = true;
        m_sliderDragT = -1.0f;   // nothing reported yet this drag
        Audio::get().playSfx("slider_grab");
    }
    if (owns && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
        owns = false;
        Audio::get().playSfx("slider_release");
    }
    if (!owns || !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) return false;

    float nt = std::clamp((mouse.x - bar.x) / bar.width, 0.0f, 1.0f);
    if (steps > 1) {
        const int idx = std::clamp((int)roundf(nt * (float)(steps - 1)), 0, steps - 1);
        nt = (float)idx / (float)(steps - 1);
    } else {
        // Whole percent. The labels read as integer percentages anyway, and a
        // raw mouse position never repeats, so without this the slider had no
        // notion of "not moved" at all.
        nt = roundf(nt * 100.0f) / 100.0f;
    }
    // Against the last reported value, not the caller's -- see m_sliderDragT.
    if (nt == m_sliderDragT) return false;

    // Hitting either stop is its own sound: a slider that ticks identically
    // forever gives no feedback that it has run out of travel.
    const bool wasEnd = (m_sliderDragT >= 0.0f &&
                         (m_sliderDragT <= 0.0f || m_sliderDragT >= 1.0f));
    const bool isEnd  = (nt <= 0.0f || nt >= 1.0f);
    m_sliderDragT = nt;
    t = nt;
    if (isEnd && !wasEnd) {
        Audio::get().playSfx("slider_end");
    } else if (GetTime() - m_lastSliderTick > 0.03) {
        // Rate-limited: a continuous drag would otherwise fire one per frame.
        m_lastSliderTick = GetTime();
        Audio::get().playSfx("slider_tick", 0.08f);
    }
    return true;
}

// Settings -> Audio: step "Output Device" or "Audio System" to its next
// choice and reopen the device on it. "" (the system's own pick) comes first.
// The list is read fresh each time, so a headset plugged in since startup is
// there to pick.
void Game::cycleAudioOutput(bool device) {
    std::vector<std::string> choices{""};
    for (const std::string& c : device ? Audio::get().outputDevices() : Audio::backends())
        choices.push_back(c);
    std::string& cur = device ? m_config.audioDevice : m_config.audioBackend;
    size_t at = 0;
    for (size_t i = 0; i < choices.size(); ++i) if (choices[i] == cur) { at = i; break; }
    cur = choices[(at + 1) % choices.size()];
    // A device name belongs to one backend; on another it means nothing.
    if (!device) m_config.audioDevice.clear();
    Audio::get().reopen(m_config.audioBackend, m_config.audioDevice);
    applyVolumes(m_config);
    Audio::get().setMapAtmosphere(m_config.mapAtmosphere);
    m_config.save(m_configPath);
    Audio::get().playSfx("toggle_on");
}

void Game::adjustVolume(int index, float delta) {
    float* v = volumeSettingPtr(m_config, AUDIO_TAB, index);
    if (!v) return;

    // Whole percent. The label shows an integer percentage, and without the
    // rounding a drag would write 0.7999999 into config.json and then read it
    // back as a value the label disagrees with.
    float nv = roundf(std::clamp(*v + delta, 0.0f, 1.0f) * 100.0f) / 100.0f;
    if (nv == *v) return;
    *v = nv;
    applyVolumes(m_config);

    // Master and Effects are otherwise silent to adjust: with nothing playing
    // there is no way to hear what was just set. Music needs no preview because
    // moving it changes what is already audible. Rate-limited because a drag
    // would otherwise fire one click per frame.
    if (index != 1 && GetTime() - m_lastSliderTick > 0.03) {
        m_lastSliderTick = GetTime();
        Audio::get().playSfx("slider_tick", 0.08f);
    }
}

bool Game::updateVolumeSliders(int startY, int itemH, int centerX, int effScroll) {
    if (m_settingsTab != AUDIO_TAB) { m_draggingVolume = -1; return false; }
    // Once per drag, not once per frame of it. Leaving the settings screen saves
    // too, but a player who drags a slider and then quits from the window's
    // close button never reaches that.
    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && m_draggingVolume >= 0)
        m_config.save(m_configPath);

    const Vector2 mouse = getMouse();
    bool over = false;
    for (int i = 0; i < VOLUME_COUNT; ++i) {
        const float* v = volumeSettingPtr(m_config, AUDIO_TAB, i);
        if (!v) continue;
        const int rowY = startY + (i - effScroll) * itemH;
        // A drag already under way is allowed to finish if the row scrolls;
        // only a new grab needs the row to be where the player can see it.
        if (!settingsRowOnScreen(rowY, startY, m_screenH) && m_draggingVolume != i) continue;
        const Rectangle bar = sliderBarRect(rowY, centerX);
        const Rectangle grab = { bar.x - 10.0f, bar.y - 16.0f,
                                 bar.width + 20.0f, bar.height + 32.0f };
        if (CheckCollisionPointRec(mouse, grab)) over = true;

        bool owns = (m_draggingVolume == i);
        float t = *v;
        const bool changed = sliderInteract(bar, /*steps=*/0, t, owns);
        if (owns) { m_draggingVolume = i; m_settingsIndex = i; }
        else if (m_draggingVolume == i) m_draggingVolume = -1;
        if (changed) adjustVolume(i, t - *v);
    }
    return over || m_draggingVolume >= 0;
}

void Game::drawVolumeSlider(int index, int y, int centerX, bool selected) {
    const float* v = volumeSettingPtr(m_config, AUDIO_TAB, index);
    if (!v) return;
    drawSliderWidget(sliderBarRect(y, centerX), *v,
                     selected || m_draggingVolume == index, /*steps=*/0);
}

// ────────────────────────────────────────────────────────────────────────────
// Settings > Display > Resource Limit
// ────────────────────────────────────────────────────────────────────────────

float Game::resourceBudgetSliderT(float budget) {
    return std::clamp((budget - RESOURCE_BUDGET_MIN) / (1.0f - RESOURCE_BUDGET_MIN),
                      0.0f, 1.0f);
}

float Game::resourceBudgetFromSliderT(float t) {
    float b = RESOURCE_BUDGET_MIN + std::clamp(t, 0.0f, 1.0f) * (1.0f - RESOURCE_BUDGET_MIN);
    // Whole percent, for the same reason the volumes round: the label reads as
    // an integer percentage and config.json must not disagree with it.
    return std::clamp(roundf(b * 100.0f) / 100.0f, RESOURCE_BUDGET_MIN, 1.0f);
}

void Game::setSessionResourceLimit(float budget) {
    // Deliberately does NOT call m_config.save(). A limit asked for on the
    // command line describes this run; writing it back would leave the next
    // ordinary game quietly capped at whatever an overnight trainer wanted, and
    // the player would have no idea why the game felt slow.
    m_config.resourceBudget = std::clamp(budget, RESOURCE_BUDGET_MIN, 1.0f);
    applyResourceBudget();
    printf("[LIMIT] This session is capped at %d%% of the machine\n",
           (int)lroundf(m_config.resourceBudget * 100.0f));
}

void Game::applyResourceBudget() {
    setResourceBudget(m_config.resourceBudget);
    applyFpsTarget(m_config.fpsTarget);
    // Restart the measurement window: a slider move should take effect from
    // now, not be blended with several seconds of usage under the old setting.
    m_budgetEpochWall = 0.0;
}


// ────────────────────────────────────────────────────────────────────────────
// Runtime resource panel (F10)
// ────────────────────────────────────────────────────────────────────────────

double Game::processCpuSeconds() {
    // The honest measurement. Timing our own loops would only ever count the
    // work we remembered to instrument, and would miss the driver, the audio
    // thread and the whole render path; the OS already knows the real number.
#if defined(_WIN32)
    FILETIME creation, exit, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
        return -1.0;
    auto toSec = [](const FILETIME& ft) {
        ULARGE_INTEGER v; v.LowPart = ft.dwLowDateTime; v.HighPart = ft.dwHighDateTime;
        return (double)v.QuadPart / 1.0e7; // 100ns ticks
    };
    return toSec(kernel) + toSec(user);
#elif defined(__EMSCRIPTEN__)
    return -1.0; // no per-process accounting in the browser
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return -1.0;
    return (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1.0e6 +
           (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec / 1.0e6;
#endif
}

void Game::samplePerformance() {
    const double now = GetTime();
    if (m_perfLastWall <= 0.0) {          // first call: establish the baseline
        m_perfLastWall = now;
        m_perfLastCpu = processCpuSeconds();
        return;
    }
    const double dWall = now - m_perfLastWall;
    if (dWall < PERF_SAMPLE_SECONDS) return;

    const double cpu = processCpuSeconds();
    float share = 0.0f;
    if (cpu >= 0.0 && m_perfLastCpu >= 0.0 && dWall > 0.0)
        share = (float)((cpu - m_perfLastCpu) / dWall);
    m_perfLastWall = now;
    m_perfLastCpu = cpu;

    m_perfHistory.push_back({share, m_config.resourceBudget, m_lastTurnMs});
    while (m_perfHistory.size() > PERF_HISTORY) m_perfHistory.pop_front();
}

bool Game::updateResourcePanel() {
    // Two ways in. F10 is the conventional one, but on a Mac laptop the
    // function row is media keys by default, so reaching it means holding fn --
    // and a control you have to look up how to press is a control nobody uses.
    // Ctrl+L needs no modifier gymnastics and cannot collide with typing.
    const bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    if (IsKeyPressed(KEY_F10) || (ctrl && IsKeyPressed(KEY_L))) {
        m_showResourcePanel = !m_showResourcePanel;
        if (!m_showResourcePanel) {
            m_draggingPanelSlider = false;
            m_config.save(m_configPath);
        }
    }
    if (!m_showResourcePanel) return false;

    const Rectangle panel = resourcePanelRect();
    const Rectangle bar = { panel.x + 16, panel.y + 58, panel.width - 32, 8 };
    const bool wasDragging = m_draggingPanelSlider;
    float t = resourceBudgetSliderT(m_config.resourceBudget);
    if (sliderInteract(bar, /*steps=*/0, t, m_draggingPanelSlider)) {
        m_config.resourceBudget = resourceBudgetFromSliderT(t);
        applyResourceBudget();
    }
    if (wasDragging && !m_draggingPanelSlider) m_config.save(m_configPath);

    // Swallow clicks anywhere on the panel so dragging the slider does not also
    // select a province through it.
    return m_draggingPanelSlider || CheckCollisionPointRec(getMouse(), panel);
}

Rectangle Game::resourcePanelRect() const {
    const float w = 300.0f;
    // Taller when a mod has actually used Core.Protected, and only then: an
    // empty section every session would train the eye to skip the panel.
    const float h = 224.0f + (float)protectedRowsHeight();
    return { (float)m_screenW - w - 16.0f, 16.0f, w, h };
}

// ── WHAT MODS HAVE ASKED ABOUT THE MACHINE ──
//
// Core.Protected is the one capability that reports the host rather than the
// world, so what uses it is worth being able to see. Drawn here because this
// panel is already the "what is this program doing right now" view, and it
// opens with F10 in game and in the trainer alike.
//
// A MOD CANNOT TELL THIS PANEL IS OPEN. The counters it reads are incremented
// on every call whether or not anything is drawing them -- see
// odprotected::record. If recording depended on the panel being open, a mod
// could detect that it was being watched and behave differently while it was,
// which is the whole reason to have the panel. It also cannot time the
// difference: a mod's clock_time_get returns the turn number.
int Game::protectedRowsHeight() const {
    const int n = (int)odprotected::usage().size();
    return n == 0 ? 0 : 26 + n * 16;
}

void Game::drawProtectedRows(float x, float y, float w) const {
    const std::vector<odprotected::Usage> rows = odprotected::usage();
    if (rows.empty()) return;
    DrawText(T("MODS READING THE PROCESS"), (int)x, (int)y, 12,
             Color{235, 185, 95, 255});
    int ry = (int)y + 16;
    for (const odprotected::Usage& u : rows) {
        // The id, not the display name: the name is author-chosen and two mods
        // may share one, and this is a line a player may act on.
        DrawText(u.modId.c_str(), (int)x, ry, 11, Color{200, 205, 215, 255});
        const std::string calls = std::to_string(u.total());
        const int cw = MeasureText(calls.c_str(), 11);
        DrawText(calls.c_str(), (int)(x + w) - cw, ry, 11,
                 Color{150, 155, 170, 255});
        ry += 16;
    }
}

void Game::drawResourcePanel() {
    if (!m_showResourcePanel) return;
    const Rectangle p = resourcePanelRect();
    const Color accent = hexToColor(m_config.accent());

    DrawRectangleRounded(p, 0.06f, 8, Color{14, 16, 22, 232});
    DrawRectangleRoundedLines(p, 0.06f, 8, Color{255, 255, 255, 40});
    DrawText(T("RESOURCE LIMIT"), (int)p.x + 16, (int)p.y + 12, 16, accent);
    DrawText("F10", (int)(p.x + p.width) - 32, (int)p.y + 13, 12, Color{140, 145, 160, 200});

    // Current setting + what it actually caps the frame rate at.
    {
        const int ceiling = budgetedFpsCeiling();
        std::string label = m_config.resourceBudget >= 0.999f
            ? std::string("Unlimited")
            : TextFormat(T("%d%%   frame cap %d fps"),
                         (int)lroundf(m_config.resourceBudget * 100.0f), ceiling);
        DrawText(label.c_str(), (int)p.x + 16, (int)p.y + 34, 14, RAYWHITE);
    }

    const Rectangle bar = { p.x + 16, p.y + 58, p.width - 32, 8 };
    drawSliderWidget(bar, resourceBudgetSliderT(m_config.resourceBudget),
                     m_draggingPanelSlider, /*steps=*/0);

    // Below the graph, so the panel's usual contents keep their positions and
    // a session with no mod reading the process looks exactly as it did.
    drawProtectedRows(p.x + 16, p.y + 224.0f - 16.0f, p.width - 32);

    // ── History graph ──
    const Rectangle g = { p.x + 16, p.y + 88, p.width - 32, 90 };
    DrawRectangleRec(g, Color{255, 255, 255, 10});
    DrawRectangleLinesEx(g, 1, Color{255, 255, 255, 26});

    // The vertical scale is CPU share of ONE core, headroom to the number of
    // cores actually present — a share above 1.0 is real and worth seeing, not
    // a bug, and clamping it at 100% would hide exactly the case the limiter
    // exists for.
    float peak = 1.0f;
    for (const auto& s : m_perfHistory) peak = std::max(peak, s.cpuShare);
    peak = std::ceil(peak * 2.0f) / 2.0f; // snap to half-core marks

    for (int i = 1; i < 4; ++i) {
        const float y = g.y + g.height * i / 4.0f;
        DrawLineV({g.x, y}, {g.x + g.width, y}, Color{255, 255, 255, 14});
    }

    if (m_perfHistory.size() >= 2) {
        const float dx = g.width / (float)(PERF_HISTORY - 1);
        const float x0 = g.x + g.width - dx * (m_perfHistory.size() - 1);
        Vector2 prevCpu{}, prevBudget{};
        for (size_t i = 0; i < m_perfHistory.size(); ++i) {
            const auto& s = m_perfHistory[i];
            const float x = x0 + dx * i;
            const Vector2 cpuPt = {x, g.y + g.height * (1.0f - std::min(s.cpuShare, peak) / peak)};
            // The limit is drawn on the same axis as the measurement, so
            // "did the cap actually bite?" is answerable by looking.
            const Vector2 budPt = {x, g.y + g.height * (1.0f - std::min(s.budget, peak) / peak)};
            if (i) {
                DrawLineEx(prevCpu, cpuPt, 1.6f, Color{120, 220, 160, 235});
                DrawLineV(prevBudget, budPt, Color{255, 200, 90, 150});
            }
            prevCpu = cpuPt; prevBudget = budPt;
        }
    } else {
        DrawText(T("sampling..."), (int)g.x + 8, (int)(g.y + g.height / 2 - 5), 12,
                 Color{150, 150, 160, 180});
    }
    DrawText(TextFormat(T("%.1f cores"), peak), (int)g.x + 4, (int)g.y + 3, 10,
             Color{170, 175, 190, 190});

    // Legend + live readouts
    const int ly = (int)(g.y + g.height) + 8;
    DrawRectangle((int)g.x, ly + 5, 10, 2, Color{120, 220, 160, 235});
    DrawText(T("cpu used"), (int)g.x + 14, ly, 11, Color{170, 180, 190, 210});
    DrawRectangle((int)g.x + 82, ly + 5, 10, 2, Color{255, 200, 90, 190});
    DrawText("limit", (int)g.x + 96, ly, 11, Color{170, 180, 190, 210});

    const float share = m_perfHistory.empty() ? 0.0f : m_perfHistory.back().cpuShare;
    std::string live = TextFormat(T("now %.0f%% of a core"), share * 100.0f);
    if (m_lastTurnMs > 0.0f) live += TextFormat(T("   turn %.0f ms"), m_lastTurnMs);
    if (m_lastSaveMs > 0.0f) live += TextFormat(T("   save %.0f ms"), m_lastSaveMs);
    DrawText(live.c_str(), (int)g.x, ly + 18, 12, Color{200, 205, 215, 225});
}

void Game::throttleForBudget(double workSeconds, double maxSleepSeconds) {
#ifdef __EMSCRIPTEN__
    // Blocking the browser's main thread does not yield the CPU to anything,
    // it just freezes the page. The frame cap is the only lever in a web build.
    (void)workSeconds; (void)maxSleepSeconds;
    return;
#else
    const float b = resourceBudget();
    if (b >= 0.999f) { m_budgetEpochWall = 0.0; return; }

    // CLOSED loop, against measured process CPU.
    //
    // This used to size the sleep from the turn's own duration alone: work for
    // `b` of the time, idle for the rest. That is only correct if the turn is
    // the only thing burning CPU, and it is not — the render loop runs between
    // turns, and the learning step now spreads across four worker threads, so
    // CPU time accrues faster than the one-thread-at-a-time model assumed. The
    // result was a process measured at 94% of a core while the limiter was set
    // to 77% and believed it was holding.
    //
    // Asking the OS how much CPU we have actually consumed, and sleeping until
    // the ratio comes back under the budget, targets the number the panel
    // graphs — every thread, render included — instead of a proxy for it.
    const double nowWall = GetTime();
    const double nowCpu = processCpuSeconds();
    if (nowCpu < 0.0) {
        // No per-process accounting (web builds): fall back to the old
        // open-loop estimate rather than not throttling at all.
        if (workSeconds <= 0.0) return;
        const double s = std::min(workSeconds * (1.0 / (double)b - 1.0), maxSleepSeconds);
        if (s > 0.0005) std::this_thread::sleep_for(std::chrono::duration<double>(s));
        return;
    }
    if (m_budgetEpochWall <= 0.0) {          // window not open yet (see init)
        m_budgetEpochWall = nowWall;
        m_budgetEpochCpu = nowCpu;
        return;
    }

    const double dCpu = nowCpu - m_budgetEpochCpu;
    const double dWall = nowWall - m_budgetEpochWall;
    // Wall time that much CPU is allowed to have taken at this budget, minus
    // what has already elapsed: the sleep this loop still OWES.
    const double owed = dCpu / (double)b - dWall;

    // The debt is carried, never forgiven. An earlier version rolled the
    // window on a timer, which reset the baseline to "now" and wiped whatever
    // overshoot had built up since the last sleep — and because CPU keeps
    // accruing after each throttle point (the dashboard draw, the next turn's
    // work), there is always some. That leak was worth a consistent ~20%:
    // 0.48 cores measured against a 0.40 budget, 0.94 against 0.77.
    if (owed > 0.0005)
        std::this_thread::sleep_for(std::chrono::duration<double>(
            std::min(owed, maxSleepSeconds)));

    // Credit, on the other hand, is bounded. Without this an idle stretch
    // would bank unlimited entitlement and the next burst would run
    // unthrottled for as long as the idling lasted.
    if (owed < -BUDGET_WINDOW_SECONDS) {
        m_budgetEpochWall = GetTime();
        m_budgetEpochCpu = processCpuSeconds();
    }
#endif
}

void Game::drawPauseMenu() {
    // The pause list is the theme's "pause" screen (Classic: this body, over
    // the whole window, with no background -- the world shows through). The
    // settings it opens are Phase 4 and still drawn directly.
    if (!m_inSettings && drawThemedScreen("pause")) return;
    // In game, settings are their own screen: drawn over the world, so with
    // no background. From the main menu they are "settings" (Game_Menus.cpp).
    if (m_inSettings && m_currentScreen == SCREEN_PLAYING && drawThemedScreen("settings_ingame")) return;
    drawPauseBody();
}

Rectangle Game::settingsRowRect(int i, int y, int tw, int itemH) const {
    // The ledger: every row the panel's width, its borders overlapping the
    // next one's into a single line.
    if (settingsLedger()) return {32.0f, (float)(y - 10), (float)(m_screenW - 64), (float)(itemH + 1)};
    const int cx = m_screenW / 2;
    if (m_settingsTab == 0 && i == 5) return {(float)(cx - 180), (float)(y - 5), 360.0f, (float)(itemH - 10)};
    return {(float)(cx - tw / 2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10)};
}

Rectangle Game::settingsResetRect(int i, int y, int tw) const {
    if (settingsLedger()) {
        // At the row's far end, in the reading direction, centred on the row.
        const float x = menuMirrored() ? 32.0f + 12.0f : (float)m_screenW - 32.0f - 12.0f - 32.0f;
        return {x, (float)(y + 14), 32.0f, 32.0f};
    }
    const int cx = m_screenW / 2;
    const float rx = (m_settingsTab == 0 && i == 5) ? (float)(cx + 175) : (float)(cx + tw / 2 + 14);
    return {rx, (float)(y + 5), (float)(MeasureText("R", 24) + 16), 32.0f};
}

void Game::drawSettingsLedgerRow(int i, int y, int itemH, const std::string& label, bool sel, bool hov,
                                 bool editing, bool reset, bool resetHov, bool slider) {
    MainItemSkin k = settingsRowSkin();
    // A value is being looked at here, not a page opened: the outline and the
    // value in the accent colour are enough, whatever the tabs' selection is.
    if (k.fillSel.a > 200) k.fillSel = Color{255, 255, 255, 20};
    const Color accent = hexToColor(m_config.accent());
    const bool rtl = menuMirrored();
    const Rectangle r = settingsRowRect(i, y, 0, itemH);
    DrawRectangleRec(r, (sel || editing) ? k.fillSel : hov ? k.fillHover : k.fill);
    if (k.borderW > 0) DrawRectangleLinesEx(r, k.borderW, sel ? accent : hov ? k.borderHover : k.border);

    // "Name: value" -> the name on the leading side, the value on the trailing.
    std::string name = label, value;
    const size_t c = label.find(": ");
    if (c != std::string::npos) {
        name = label.substr(0, c);
        value = label.substr(c + 2);
        while (!name.empty() && name.back() == ' ') name.pop_back();   // "Nom : valeur"
    }
    const int fs = k.fontSize;
    const int ty = slider ? y + 2 : (int)(r.y + (r.height - fs) / 2);
    const int pad = k.pad + 12;
    const int nw = MeasureText(name.c_str(), fs);
    DrawText(name.c_str(), rtl ? (int)(r.x + r.width) - pad - nw : (int)r.x + pad, ty, fs,
             sel ? WHITE : hov ? k.textHover : k.text);

    const Rectangle rr = settingsResetRect(i, y, 0);
    int vEdge = rtl ? (reset ? (int)(rr.x + rr.width) + 14 : (int)r.x + pad)
                    : (reset ? (int)rr.x - 14 : (int)(r.x + r.width) - pad);
    if (!value.empty()) {
        const int vw = MeasureText(value.c_str(), fs);
        const int vx = rtl ? vEdge : vEdge - vw;
        DrawText(value.c_str(), vx, ty, fs, sel || editing ? accent : hov ? k.textHover : Color{160, 170, 184, 255});
        if (m_settingsTab == 0 && i == 6) {   // the accent colour, as a swatch beside its hex
            const float sw = (float)fs;
            const float sx = rtl ? (float)(vx + vw + 10) : (float)(vx - 10) - sw;
            DrawRectangleRec({sx, (float)ty, sw, sw}, accent);
            DrawRectangleLinesEx({sx, (float)ty, sw, sw}, 1, Color{200, 210, 224, 255});
        }
    }
    if (reset) {
        // A circular arrow rather than an "R": the same in every language.
        const Color rc = resetHov ? accent : Color{150, 160, 174, 255};
        if (resetHov) DrawRectangleRec(rr, Color{255, 255, 255, 18});
        DrawRectangleLinesEx(rr, 1, resetHov ? accent : Color{60, 66, 78, 255});
        const Vector2 o{rr.x + rr.width / 2, rr.y + rr.height / 2};
        DrawRing(o, 6.0f, 8.0f, 60.0f, 360.0f, 24, rc);
        const Vector2 tip{o.x + 7.0f * cosf(60.0f * DEG2RAD), o.y + 7.0f * sinf(60.0f * DEG2RAD)};
        DrawTriangle({tip.x + 5, tip.y - 3}, {tip.x - 5, tip.y - 3}, {tip.x, tip.y + 4}, rc);
    }
}

Rectangle Game::pauseItemRect(int i) const {
    const MainItemSkin& k = m_pauseItemSkin;
    if (!k.on) {   // Classic: the word, centred, 30pt in 50pt rows
        const int itemH = 50, y = m_screenH / 2 - (MENU_COUNT * itemH) / 2 + i * itemH;
        const int tw = MeasureText(T(MENU_ITEMS[i]), 30);
        return {(float)(m_screenW / 2 - tw / 2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10)};
    }
    // As buttons: the same geometry rules as the main menu's (mainMenuLayout).
    int widest = 0;
    for (int j = 0; j < MENU_COUNT; ++j) widest = std::max(widest, MeasureText(T(MENU_ITEMS[j]), k.fontSize));
    const int itemH = k.fontSize + 2 * k.pad + k.gap;
    const int fill = k.align != 0 ? m_screenW - 2 * kSkinMargin : 0;
    const int itemW = std::min(std::max({widest + 2 * k.pad + 12, k.minW, fill}), std::max(80, m_screenW - 32));
    // Leaving stands apart from everything that keeps you here.
    const int y = m_screenH / 2 - (MENU_COUNT * itemH) / 2 + i * itemH + (i == MENU_COUNT - 1 ? k.pad + 8 : 0);
    int align = k.align;
    if (menuMirrored() && align != 0) align = 3 - align;
    const int x = align == 1 ? kSkinMargin : align == 2 ? m_screenW - kSkinMargin - itemW : m_screenW / 2 - itemW / 2;
    return {(float)x, (float)y, (float)itemW, (float)(itemH - k.gap)};
}

void Game::drawPauseBody() {
    // A theme that styles the list brings its own veil (its screen's panels).
    if (m_inSettings ? !settingsLedger() : !m_pauseItemSkin.on) DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 160});

    int centerX = m_screenW / 2;
    int centerY = m_screenH / 2;
    int fontSize = 30;

    // Save feedback popup
    if (m_saveFeedbackTimer > 0 && !m_saveFeedback.empty()) {
        int fbW = MeasureText(m_saveFeedback.c_str(), 20);
        DrawRectangle(centerX - fbW / 2 - 20, m_screenH - 120, fbW + 40, 40, {40, 120, 80, 220});
        DrawRectangleRoundedLines({(float)(centerX - fbW / 2 - 20), (float)(m_screenH - 120), (float)(fbW + 40), 40}, 0.1f, 8, {100, 200, 150, 255});
        DrawText(m_saveFeedback.c_str(), centerX - fbW / 2, m_screenH - 110, 20, WHITE);
    }

    if (m_inSettings) {
        int itemH = 80;
        int tabY = 100;
        int startY = tabY + 70;
        int maxVisible = std::max(1, (m_screenH - startY - 20) / itemH);

        // Draw tab bar
        int tabSpacing = 200;
        int visibleTabs = 0;
        for (int t = 0; t < TAB_COUNT; ++t) {
            if (t == 4 && !m_config.debugMode) continue;
            ++visibleTabs;
        }
        int tabStartX = centerX - (visibleTabs * tabSpacing) / 2 + tabSpacing / 2;
        int tabIdx = 0;
        for (int t = 0; t < TAB_COUNT && !settingsTabsOutside(); ++t) {
            if (t == 4 && !m_config.debugMode) continue;
            int tx = tabStartX + tabIdx * tabSpacing;
            bool active = (t == m_settingsTab);
            Color tc = active ? hexToColor(m_config.accent()) : LIGHTGRAY;
            DrawText(T(TAB_NAMES[t]), tx - MeasureText(T(TAB_NAMES[t]), fontSize) / 2, tabY, fontSize, tc);
            if (active) {
                int tw = MeasureText(T(TAB_NAMES[t]), fontSize);
                DrawRectangle(tx - tw / 2, tabY + fontSize + 4, tw, 3, tc);
            }
            ++tabIdx;
        }

        // Draw search box for keybinds tab (below tab bar, above items)
        if (m_settingsTab == 3) {
            int sbY = tabY + fontSize + 8;
            int sbW = 300;
            int sbH = 24;
            int sbX = centerX - sbW / 2;
            Color sbBg = m_keybindFilterActive ? Color{255, 255, 255, 30} : Color{255, 255, 255, 16};
            DrawRectangle(sbX, sbY, sbW, sbH, sbBg);
            Color sbBorder = m_keybindFilterActive ? ColorAlpha(hexToColor(m_config.accent()), 180.0f/255.0f) : Color{255, 255, 255, 50};
            DrawRectangleLines(sbX, sbY, sbW, sbH, sbBorder);
            std::string searchText = m_keybindFilter.empty() ? T("Search keybinds...") : m_keybindFilter;
            Color sc = m_keybindFilter.empty() ? Color{120, 120, 140, 180} : WHITE;
            DrawText(searchText.c_str(), sbX + 6, sbY + 5, 13, sc);
            if (m_keybindFilterActive && !m_keybindFilter.empty()) {
                int sw = MeasureText(m_keybindFilter.c_str(), 13);
                if ((int)(GetTime() * 2) % 2) DrawRectangle(sbX + 6 + sw, sbY + 5, 2, 13, WHITE);
            }
        }

        // The language tab's body, in the space its (absent) rows would fill.
        if (m_settingsTab == LANGUAGE_TAB) {
            const Rectangle area = settingsLanguageArea();
            drawLanguageList(area, /*withHeading=*/false);
            // NOT (n + 1) / 2: that hardcoded two columns, had already drifted
            // from rowsFor(), and at four would drop the disclaimer eleven
            // rows below the list it belongs to.
            const int rows = languageListRows();
            drawLanguageDisclaimer({area.x, area.y + rows * 46.0f + 14.0f, area.width, 64.0f});
        }

        // Draw settings items for current tab (compacted for filter/collapse)
        const Setting* items = TAB_ITEMS[m_settingsTab];
        int count = TAB_ITEM_COUNTS[m_settingsTab];

        Vector2 mouse = getMouse();
        int hovered = -1;
        int resetHovered = -1;

        // Build visible index list (skip collapsed/filtered items)
        std::vector<int> s_visible;
        auto isItemSkipped = [&](int idx) -> bool {
            const Setting& s = items[idx];
            if (m_settingsTab != 3) return false;
            if (s.actionId < 0 && s.label[0] == '-' && s.label[1] == '-') return false; // headers always shown
            // Check collapsed section
            for (int si = idx - 1; si >= 0; --si) {
                bool siHeader = (items[si].actionId < 0 && items[si].label[0] == '-' && items[si].label[1] == '-');
                if (siHeader) {
                    if (m_collapsedSections.count(si) > 0) return true;
                    break;
                }
            }
            // Check search filter
            if (!m_keybindFilter.empty()) {
                std::string lower = s.label;
                std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                std::string filter = m_keybindFilter;
                std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);
                if (lower.find(filter) == std::string::npos) {
                    if (s.actionId >= 0) {
                        std::string kn = keyName(m_config.keybinds[s.actionId]);
                        std::transform(kn.begin(), kn.end(), kn.begin(), ::tolower);
                        if (kn.find(filter) == std::string::npos) return true;
                    } else return true;
                }
            }
            return false;
        };
        for (int i = 0; i < count; ++i)
            if (!isItemSkipped(i)) s_visible.push_back(i);
        int visCount = (int)s_visible.size();
        int maxVisScroll = std::max(0, visCount - maxVisible);
        int effScroll = std::min(m_settingsScroll, maxVisScroll);

        // Hover detection over visible items
        for (int vi = 0; vi < visCount; ++vi) {
            int i = s_visible[vi];
            int y = startY + (vi - effScroll) * itemH;
            if (!settingsRowOnScreen(y, startY, m_screenH)) continue;
            bool isHeader = (items[i].actionId < 0 && items[i].label[0] == '-' && items[i].label[1] == '-');
            std::string label;
            if (isHeader && m_settingsTab == 3) {
                // Use same label as draw for accurate hover rect
                bool collapsed = m_collapsedSections.count(i) > 0;
                // Translate FIRST, then take the marker off: "+ 2" skipped
                // two bytes of the English "-- Navigation --", so a translated
                // header would have had two bytes of its own first character
                // cut off instead.
                std::string head = od::i18n::tr(items[i].label);
                if (head.rfind("-- ", 0) == 0) head.erase(0, 3);
                if (head.size() > 3 && head.compare(head.size() - 3, 3, " --") == 0)
                    head.erase(head.size() - 3);
                label = std::string(collapsed ? "[+] " : "[-] ") + head;
            } else {
                label = (m_editingValue && i == m_settingsIndex)
                    ? m_editBuffer + ((int)(GetTime() * 2) % 2 ? "_" : " ")
                    : makeSettingLabel(m_settingsTab, i, m_config);
            }
            int hoverFont = (isHeader && m_settingsTab == 3) ? 16 : fontSize;
            int tw = MeasureText(label.c_str(), hoverFont);
            Rectangle rect = settingsRowRect(i, y, tw, itemH);
            if (CheckCollisionPointRec(mouse, rect)) { hovered = i; }
            // Reset button hover
            if (!m_editingValue && (TAB_ITEMS[m_settingsTab][i].isValue || 
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "Fullscreen") == 0 ||
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "Show Actual Flags") == 0 ||
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "Debug Mode") == 0 ||
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "UI Scale") == 0 ||
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "Colourblind Colours") == 0 ||
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "FPS") == 0 ||
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "Now Playing Toast") == 0 ||
                strcmp(TAB_ITEMS[m_settingsTab][i].label, "Map Atmosphere") == 0 ||
                isVolumeSetting(m_settingsTab, i) ||
                (m_settingsTab == 3 && TAB_ITEMS[m_settingsTab][i].actionId >= 0))) {
                if (CheckCollisionPointRec(mouse, settingsResetRect(i, y, tw))) resetHovered = i;
            }
        }

        // Draw visible items
        for (int vi = 0; vi < visCount; ++vi) {
            int i = s_visible[vi];
            int y = startY + (vi - effScroll) * itemH;
            if (!settingsRowOnScreen(y, startY, m_screenH)) continue;

            bool isHeader = (items[i].actionId < 0 && items[i].label[0] == '-' && items[i].label[1] == '-');

            if (isHeader) {
                bool collapsed = m_collapsedSections.count(i) > 0;
                const char* arrow = collapsed ? "[+]" : "[-]";
                // Same as the hover rect above: translate, then strip.
                std::string head = od::i18n::tr(items[i].label);
                if (head.rfind("-- ", 0) == 0) head.erase(0, 3);
                if (head.size() > 3 && head.compare(head.size() - 3, 3, " --") == 0)
                    head.erase(head.size() - 3);
                std::string headerLabel = std::string(arrow) + " " + head;
                if (settingsLedger()) {   // a section caption over its rows
                    const Color hc = hovered == i ? WHITE : Color{150, 160, 174, 255};
                    const int hw = MeasureText(headerLabel.c_str(), 16);
                    DrawText(headerLabel.c_str(), menuMirrored() ? m_screenW - 44 - hw : 44, y + 34, 16, hc);
                } else {
                DrawText(headerLabel.c_str(), centerX - MeasureText(headerLabel.c_str(), 16) / 2, y + 6, 16, Color{180, 180, 200, 180});
                DrawLine(centerX - 260, y + itemH - 2, centerX + 260, y + itemH - 2, Color{180, 180, 200, 40});
                }
                if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && hovered == i) {
                    if (collapsed) m_collapsedSections.erase(i);
                    else m_collapsedSections.insert(i);
                }
                continue;
            }

            bool isSelected = (i == m_settingsIndex);
            bool isHovered = (i == hovered);
            bool isEditing = m_editingValue && i == m_settingsIndex;

            Color textColor = isSelected ? hexToColor(m_config.accent()) : (isHovered ? WHITE : LIGHTGRAY);
            Color bgColor = isEditing ? Color{255, 255, 255, 20} : (isHovered ? Color{255, 255, 255, 16} : BLANK);

            std::string label;
            if (m_waitingForKey && m_rebindingAction >= 0 && items[i].actionId == m_rebindingAction) {
                label = std::string(items[i].label) + ": ...";
            } else if (isEditing) {
                label = makeSettingLabel(m_settingsTab, i, m_config);
                size_t colon = label.find(':');
                if (colon != std::string::npos) {
                    label = label.substr(0, colon + 2) + "[" + m_editBuffer + ((int)(GetTime() * 2) % 2 ? "_" : " ") + "]";
                } else {
                    label = "[" + m_editBuffer + ((int)(GetTime() * 2) % 2 ? "_" : " ") + "]";
                }
            } else {
                label = makeSettingLabel(m_settingsTab, i, m_config);
            }

            int tw = MeasureText(label.c_str(), fontSize);
            const bool hasReset = !isEditing && (items[i].isValue ||
                strcmp(items[i].label, "Fullscreen") == 0 ||
                strcmp(items[i].label, "Show Actual Flags") == 0 ||
                strcmp(items[i].label, "Debug Mode") == 0 ||
                strcmp(items[i].label, "UI Scale") == 0 ||
                strcmp(items[i].label, "Colourblind Colours") == 0 ||
                strcmp(items[i].label, "Accent Color") == 0 ||
                strcmp(items[i].label, "Display FPS") == 0 ||
                strcmp(items[i].label, "Display Zoom") == 0 ||
                strcmp(items[i].label, "Console Window") == 0 ||
                strcmp(items[i].label, "AI Debug") == 0 ||
                strcmp(items[i].label, "AI Learning") == 0 ||
                strcmp(items[i].label, "Risky RAM") == 0 ||
                strcmp(items[i].label, "Fog of War worlds") == 0 ||
                strcmp(items[i].label, "AI Difficulty") == 0 ||
                strcmp(items[i].label, "Resolution") == 0 ||
                strcmp(items[i].label, "FPS") == 0 ||
                strcmp(items[i].label, "Now Playing Toast") == 0 ||
                strcmp(items[i].label, "Map Atmosphere") == 0 ||
                isVolumeSetting(m_settingsTab, i) ||
                (m_settingsTab == 3 && items[i].actionId >= 0));
            if (settingsLedger()) {
                const bool slider = isVolumeSetting(m_settingsTab, i) || (m_settingsTab == 0 && i == 5);
                drawSettingsLedgerRow(i, y, itemH, label, isSelected, isHovered, isEditing, hasReset,
                                      resetHovered == i, slider);
                if (isVolumeSetting(m_settingsTab, i)) drawVolumeSlider(i, y, centerX, isSelected);
            } else {
            const Rectangle rect = settingsRowRect(i, y, tw, itemH);
            DrawRectangleRounded(rect, 0.1f, 8, bgColor);
            DrawText(label.c_str(), centerX - tw / 2, y, fontSize, textColor);
            // The volume rows get a bar instead of the selection underline --
            // the two sit four pixels apart and read as one smudged double
            // line. Selection shows as the knob growing instead.
            if (isVolumeSetting(m_settingsTab, i)) {
                drawVolumeSlider(i, y, centerX, isSelected);
            } else if (isSelected && !isEditing) {
                int lineW = (m_settingsTab == 0 && i == 5) ? 320 : tw + 20;
                DrawRectangle(centerX - lineW / 2, y + fontSize + 4, lineW, 2, hexToColor(m_config.accent()));
            }

            // Draw accent color swatch
            if (m_settingsTab == 0 && i == 6) {
                int swatchSize = 28;
                int swatchX = centerX + tw / 2 + 14;
                int swatchY = y + (itemH - swatchSize) / 2;
                Color ac = hexToColor(m_config.accent());
                DrawRectangle(swatchX, swatchY, swatchSize, swatchSize, ac);
                DrawRectangleLines(swatchX, swatchY, swatchSize, swatchSize, LIGHTGRAY);
            }

            // Draw reset button for value/toggle items
            if (hasReset) {
                int smFont = 24;
                const char* rl = "R";
                Color rc = (resetHovered == i) ? hexToColor(m_config.accent()) : Color{180, 180, 180, 255};
                const Rectangle rr = settingsResetRect(i, y, tw);
                const float rx = rr.x, ry = rr.y;
                DrawRectangleRounded(rr, 0.2f, 6, Color{255, 255, 255, 12});
                DrawText(rl, (int)(rx + 5), (int)(ry + 2), smFont, rc);
            }

            }

            // FPS slider -- the same widget as the volumes, stepped rather
            // than continuous. It used to be a second implementation with its
            // own geometry, and a thumb drawn at (idx+0.5)/14 over ticks laid
            // out at idx/13, so the handle never sat on a stop.
            if (m_settingsTab == 0 && i == 5) {
                const Rectangle bar = sliderBarRect(y, centerX);
                const int idx = fpsTargetToIndex(m_config.fpsTarget);
                drawSliderWidget(bar, (float)idx / (float)(FPS_STEPS - 1),
                                 m_settingsIndex == i || m_draggingFpsSlider,
                                 FPS_STEPS);
                const int lbl = 14;
                if (settingsLedger()) {   // either side of the bar: under it is the row's edge
                    const int ly = (int)(bar.y + bar.height / 2) - lbl / 2;
                    DrawText(T("Unlimited"), (int)bar.x - 14 - MeasureText(T("Unlimited"), lbl), ly, lbl,
                             Color{180, 180, 180, 200});
                    DrawText(T("VSync"), (int)(bar.x + bar.width) + 14, ly, lbl, Color{180, 180, 180, 200});
                } else {
                const int ly = (int)(bar.y + bar.height) + 16;
                DrawText(T("Unlimited"), (int)bar.x, ly, lbl, Color{180, 180, 180, 200});
                DrawText(T("VSync"), (int)(bar.x + bar.width) - MeasureText(T("VSync"), lbl),
                         ly, lbl, Color{180, 180, 180, 200});
                }
            }

        }

        // ── Which output the sound is going to ──
        //
        // A Linux player (1.3.4b, Arch + KDE + PipeWire) had the now-playing
        // toast naming a track and no sound, and no stream from the game in
        // the system mixer. A clean Arch + PipeWire install gets miniaudio's
        // PulseAudio backend and a stream in that mixer, so on that machine
        // PulseAudio was not reached and miniaudio went on to ALSA, which can
        // open a sound card directly -- past PipeWire, past the mixer, and
        // possibly not the card the speakers are on. raylib reports which
        // backend it got only in its log, so it is said here, where somebody
        // looking for the sound will be looking.
        if (m_settingsTab == AUDIO_TAB) {
            const int fs = 15, maxW = std::min(620, m_screenW - 80);
            struct Line { std::string text; bool warn; };
            std::vector<Line> lines;
            auto wrap = [&](const std::string& msg, bool warn) {
                std::string cur, word;
                std::istringstream words(msg);
                while (words >> word) {
                    const std::string next = cur.empty() ? word : cur + " " + word;
                    if (!cur.empty() && MeasureText(next.c_str(), fs) > maxW) { lines.push_back({cur, warn}); cur = word; }
                    else cur = next;
                }
                if (!cur.empty()) lines.push_back({cur, warn});
            };
            const std::string backend = Audio::get().backendName();
            if (!Audio::get().available() || backend.empty()) {
                wrap(T("Sound output: none (no audio device opened)"), true);
            } else if (Audio::get().silentBackend()) {
                wrap(T("Sound output: none. No sound system could be loaded, so the game is silent."), true);
#if defined(__linux__) && !defined(__ANDROID__)
                if (sizeof(void*) == 4)
                    wrap(T("This is the 32-bit game: install the 32-bit sound libraries (Arch: lib32-libpulse, lib32-alsa-lib) or use the 64-bit (x64) download."), true);
#endif
            } else {
                const std::string dev = Audio::get().deviceName();
                wrap(T("Sound output:") + std::string(" ") + backend + (dev.empty() ? "" : " - " + dev), false);
            }
#if defined(__linux__) && !defined(__ANDROID__)
            if (Audio::get().available() && backend.find("ALSA") != std::string::npos && m_config.audioBackend.empty())
                wrap(T("Not going through your sound server (PipeWire or PulseAudio), so the sound may be on another card. Set Audio System to PulseAudio to see why it was not used."), true);
#endif
            // miniaudio's own reasons, which used to go nowhere (see
            // tools/patch_raylib_audio_device.py). The last few, newest last.
            const std::string probs = Audio::get().problems();
            if (!probs.empty()) {
                std::vector<std::string> pl;
                std::istringstream ps(probs);
                for (std::string l; std::getline(ps, l);)
                    // The Null-backend note is already said above, in the player's language.
                    if (!l.empty() && l.find("silent Null backend") == std::string::npos) pl.push_back(l);
                // The game's own one-line verdicts ("Output X is not there")
                // first, then miniaudio's detail, which is what gets cut when
                // the screen is short.
                std::stable_partition(pl.begin(), pl.end(), [](const std::string& l) { return l.rfind("miniaudio:", 0) != 0; });
                for (size_t k = 0; k < pl.size() && k < 4; ++k) wrap(pl[k], true);
            }
            // As many lines as fit under the list; a long failure goes on in
            // the console and the log (raylib's trace), never off the screen.
            int ny = startY + (visCount - effScroll) * itemH + 14;
            const int lineH = fs + 4;
            const int room = std::max(1, (m_screenH - 8 - ny) / lineH);
            for (size_t k = 0; k < lines.size() && (int)k < room; ++k) {
                Line l = lines[k];
                if ((int)k == room - 1 && lines.size() > (size_t)room) l = {T("(more problems were reported; run the game from a terminal to see them all)"), true};
                const Color c = l.warn ? Color{235, 170, 90, 255} : Color{150, 150, 165, 255};
                DrawText(l.text.c_str(), centerX - MeasureText(l.text.c_str(), fs) / 2, ny, fs, c);
                ny += lineH;
            }
        }

        // ── Leaving the tutorial ────────────────────────────────────────
        //
        // In the settings, in the accent colour, and ONLY during a tutorial.
        //
        // It is here because this is where somebody goes when they want out
        // and cannot find the way: the tutorial takes the map, the tabs and
        // most of the clicks, so the ordinary "back to menu" route reads as
        // unavailable even where it is not. The accent makes it the one
        // coloured thing on a grey panel.
        if (m_tutorialMode) {
            const Color accent = hexToColor(m_config.accent());
            const char* label = "Stop the tutorial";
            const int fs = 20;
            const int w = MeasureText(label, fs) + 44;
            // Bottom left. Everywhere else on this screen already belongs to
            // something: the centre column is the settings list (which has
            // its own "Back" row), the top strip is the tab bar, and the top
            // right is the communication window -- which is open, because a
            // tutorial is what put this button here. Both of those were tried
            // and both were drawn over.
            const Rectangle btn{40.0f, (float)m_screenH - 104.0f, (float)w, 42.0f};
            m_tutorialStopRect = btn;
            const bool hover = CheckCollisionPointRec(getMouse(), btn);
            DrawRectangleRounded(btn, 0.2f, 8, ColorAlpha(accent, hover ? 0.30f : 0.16f));
            DrawRectangleRoundedLines(btn, 0.2f, 8, ColorAlpha(accent, hover ? 1.0f : 0.75f));
            DrawText(label, (int)btn.x + 22, (int)btn.y + 11, fs, hover ? WHITE : accent);
            const char* sub = "nothing here is saved";
            DrawText(sub, (int)(btn.x + btn.width - MeasureText(sub, 14)), (int)btn.y + 48, 14,
                     ColorAlpha(accent, 0.55f));
        } else {
            m_tutorialStopRect = {0, 0, 0, 0};
        }
    } else {
        // Main pause menu
        const int count = MENU_COUNT;
        Vector2 mouse = getMouse();
        int hovered = -1;
        for (int i = 0; i < count; ++i)
            if (CheckCollisionPointRec(mouse, pauseItemRect(i))) { hovered = i; break; }

        for (int i = 0; i < count; ++i) {
            const Rectangle rect = pauseItemRect(i);
            bool isSelected = (i == m_menuIndex);
            bool isHovered = (i == hovered);
            if (m_pauseItemSkin.on) {
                drawSkinnedItem(m_pauseItemSkin, rect, T(MENU_ITEMS[i]), m_pauseItemSkin.fontSize,
                                isSelected, isHovered);
                continue;
            }
            const int y = (int)rect.y + 5;
            Color textColor = isSelected ? hexToColor(m_config.accent()) : (isHovered ? WHITE : LIGHTGRAY);
            Color bgColor = isHovered ? Color{255, 255, 255, 16} : BLANK;

            int tw = MeasureText(T(MENU_ITEMS[i]), fontSize);
            DrawRectangleRounded(rect, 0.1f, 8, bgColor);
            DrawText(T(MENU_ITEMS[i]), centerX - tw / 2, y, fontSize, textColor);

            if (isSelected) {
                int lineW = tw + 20;
                DrawRectangle(centerX - lineW / 2, y + fontSize + 4, lineW, 2, hexToColor(m_config.accent()));
            }
        }
    }

    // Unsaved changes warning dialog (drawn on top of pause menu)
    if (m_showUnsavedWarning) {
        DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
        int dlgW = 600, dlgH = 220;   // the three buttons span 560
        int dlgX = (m_screenW - dlgW) / 2;
        int dlgY = (m_screenH - dlgH) / 2;
        DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

        const char* msg = "You have unsaved changes!";
        int msgW = MeasureText(msg, 26);
        DrawText(msg, centerX - msgW / 2, dlgY + 20, 26, hexToColor(m_config.accent()));

        const char* sub = "Quitting to the main menu will lose your progress.";
        int subW = MeasureText(sub, 16);
        DrawText(sub, centerX - subW / 2, dlgY + 58, 16, LIGHTGRAY);

        const char* sub2 = "What would you like to do?";
        int sub2W = MeasureText(sub2, 16);
        DrawText(sub2, centerX - sub2W / 2, dlgY + 82, 16, LIGHTGRAY);

        if (m_quitSaveFailed)
            DrawText(m_saveFeedback.c_str(), centerX - MeasureText(m_saveFeedback.c_str(), 20) / 2,
                     dlgY + 116, 20, Color{255, 110, 100, 255});

        // Buttons
        const char* choices[] = {"Save and Quit", "Quit Without Saving", "Cancel"};
        int btnW = 180, btnH = 40;
        int btnY = dlgY + dlgH - 58;
        Vector2 mouse = getMouse();

        for (int c = 0; c < 3; ++c) {
            int bx = centerX - ((3 * btnW + 20) / 2) + c * (btnW + 10);
            Rectangle btn = {(float)bx, (float)btnY, (float)btnW, (float)btnH};
            bool hover = CheckCollisionPointRec(mouse, btn);
            bool active = (c == m_unsavedChoice);

            Color bg;
            if (c == 0) bg = active ? (hover ? Color{50, 130, 80, 255} : Color{40, 100, 60, 255}) : (hover ? Color{40, 100, 60, 200} : Color{30, 70, 45, 200});
            else if (c == 1) bg = active ? (hover ? Color{180, 60, 60, 255} : Color{130, 40, 40, 255}) : (hover ? Color{130, 40, 40, 200} : Color{90, 30, 30, 200});
            else bg = active ? (hover ? Color{80, 80, 90, 255} : Color{60, 60, 70, 255}) : (hover ? Color{60, 60, 70, 200} : Color{40, 40, 50, 200});

            DrawRectangleRounded(btn, 0.15f, 6, bg);
            odText::fitAudit(choices[c], btnW - 8, 16, "confirm dialog button");
            int cfs = 16;
            const std::string cfit = odText::fitToWidth(choices[c], btnW - 8, cfs, 12);
            DrawText(cfit.c_str(), bx + (btnW - MeasureText(cfit.c_str(), cfs)) / 2, btnY + 12, cfs, WHITE);

            if (active && m_unsavedChoice == c) {
                DrawRectangleRoundedLines(btn, 0.15f, 6, ColorAlpha(hexToColor(m_config.accent()), 200.0f/255.0f));
            }
        }
    }
}

void Game::drawHybridText(int x, int y, int fontSize, const char* text, Color color) {
    if (!text) return;
    Font defFont = GetFontDefault();
    int penX = x;
    for (const char* p = text; *p; ) {
        int codepoint = 0;
        int sz = 1;
        unsigned char c = (unsigned char)*p;
        if (c < 0x80) { codepoint = c; sz = 1; }
        else if (c < 0xE0 && p[1]) { codepoint = ((c & 0x1F) << 6) | (p[1] & 0x3F); sz = 2; }
        else if (c < 0xF0 && p[1] && p[2]) { codepoint = ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); sz = 3; }
        else if (p[1] && p[2] && p[3]) { codepoint = ((c & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); sz = 4; }
        bool isAscii = (codepoint >= 32 && codepoint <= 126);
        Font& f = isAscii ? defFont : m_gameFont;
        if (f.texture.id <= 0) f = defFont;
        int gi = GetGlyphIndex(f, codepoint);
        float advance = 0;
        float scale = f.baseSize > 0 ? (float)fontSize / (float)f.baseSize : 1.0f;
        if (gi >= 0 && gi < f.glyphCount) {
            // Both advanceX and the fallback glyph width are in the font's BASE
            // units and must be scaled to fontSize -- exactly as raylib's own
            // DrawTextEx does. The old code scaled the width path but used the
            // raw advanceX. That was harmless while the default font was the
            // bitmap one (its advanceX is 0, so the width path ran), but the
            // readable vector font has a real advanceX, so every glyph advanced
            // by base-size units instead of pixels and the text bunched up.
            advance = (float)f.glyphs[gi].advanceX * scale;
            if (advance <= 0) advance = (float)f.recs[gi].width * scale;
        }
        if (advance <= 0) advance = (float)fontSize * 0.6f;
        DrawTextCodepoint(f, codepoint, {(float)penX, (float)y}, (float)fontSize, color);
        penX += (int)(advance + 1);
        p += sz;
    }
}

float Game::glyphAdvance(Font font, int glyphIndex, int fontSize) {
    if (glyphIndex >= 0 && glyphIndex < font.glyphCount) {
        float adv = (float)font.glyphs[glyphIndex].advanceX;
        if (adv > 0) return adv * fontSize / (float)font.baseSize;
        return (float)font.recs[glyphIndex].width * fontSize / (float)font.baseSize;
    }
    return (float)fontSize * 0.6f;
}

std::string flagPatternToSvg(const FlagPattern& fp, int w, int h, const std::unordered_map<std::string, std::string>* odmData) {
    std::string svg;
    svg += "<svg xmlns='http://www.w3.org/2000/svg' width='" + std::to_string(w) + "' height='" + std::to_string(h) + "'>";
    Color col{100, 100, 100, 255};
    if (!fp.colors.empty()) col = fp.colors[0];
    char buf[64];
    snprintf(buf, sizeof(buf), "<rect width='%d' height='%d' fill='#%02x%02x%02x'/>", w, h, col.r, col.g, col.b);
    svg += buf;
    svg += "</svg>";
    return svg;
}

// The inverse of CountryMap's parseFlag(), so a flag that only exists at
// runtime -- a rebel's -- can be written into a save and come back as itself.
// Names must match parseFlag/parseSymbolType exactly; anything they cannot read
// silently degrades to a solid colour, which is how a breakaway state ends up
// looking like a grey box.
std::string flagPatternToJsonString(const FlagPattern& fp) {
    nlohmann::json f;
    if (!fp.imagePath.empty()) { f["image"] = fp.imagePath; f["censored"] = fp.censored; return f.dump(); }

    const char* tn = "solid";
    switch (fp.type) {
        case FlagType::HSTRIPES_2:      tn = "hstripes_2"; break;
        case FlagType::HSTRIPES_3:      tn = "hstripes_3"; break;
        case FlagType::HSTRIPES_N:      tn = "hstripes_n"; break;
        case FlagType::VSTRIPES_2:      tn = "vstripes_2"; break;
        case FlagType::VSTRIPES_3:      tn = "vstripes_3"; break;
        case FlagType::VSTRIPES_N:      tn = "vstripes_n"; break;
        case FlagType::DIAGONAL_L:      tn = "diagonal_l"; break;
        case FlagType::DIAGONAL_R:      tn = "diagonal_r"; break;
        case FlagType::TRIANGLE:        tn = "triangle"; break;
        case FlagType::TRIANGLE_DOUBLE: tn = "triangle_double"; break;
        case FlagType::QUARTERED:       tn = "quartered"; break;
        case FlagType::SALTIR:          tn = "saltir"; break;
        case FlagType::CANTON:          tn = "canton"; break;
        case FlagType::PALE:            tn = "pale"; break;
        case FlagType::FESS:            tn = "fess"; break;
        case FlagType::CROSS_NORDIC:    tn = "cross_nordic"; break;
        case FlagType::CROSS_GREEK:     tn = "cross_greek"; break;
        case FlagType::STRIPED_EDGE:    tn = "striped_edge"; break;
        case FlagType::SUNBURST:        tn = "sunburst"; break;
        case FlagType::PALL:            tn = "pall"; break;
        case FlagType::SERRATED:        tn = "serrated"; break;
        case FlagType::BEND:            tn = "bend"; break;
        case FlagType::TRIBAND_FIMBRIATED: tn = "triband_fimbriated"; break;
        case FlagType::SOLID: default:  tn = "solid"; break;
    }
    f["type"] = tn;
    f["censored"] = fp.censored;
    f["starCount"] = fp.starCount;

    auto hexOf = [](Color c) {
        char buf[8]; snprintf(buf, sizeof(buf), "#%02x%02x%02x", c.r, c.g, c.b);
        return std::string(buf);
    };
    nlohmann::json cols = nlohmann::json::array();
    for (auto& c : fp.colors) cols.push_back(hexOf(c));
    f["colors"] = cols;

    if (!fp.symbols.empty()) {
        nlohmann::json syms = nlohmann::json::array();
        for (auto& sym : fp.symbols) {
            const char* st = nullptr;
            switch (sym.type) {
                case SymbolType::STAR_5:         st = "star_5"; break;
                case SymbolType::STAR_6:         st = "star_6"; break;
                case SymbolType::STAR_7:         st = "star_7"; break;
                case SymbolType::STARS_CIRCLE:   st = "stars_circle"; break;
                case SymbolType::STARS_GRID:     st = "stars_grid"; break;
                case SymbolType::CRESCENT:       st = "crescent"; break;
                case SymbolType::CRESCENT_STAR:  st = "crescent_star"; break;
                case SymbolType::SUN:            st = "sun"; break;
                case SymbolType::SUN_RAYS:       st = "sun_rays"; break;
                case SymbolType::CROSS_LATIN:    st = "cross_latin"; break;
                case SymbolType::CROSS_SALTIR:   st = "cross_saltir"; break;
                case SymbolType::CROSS_MALTESE:  st = "cross_maltese"; break;
                case SymbolType::CIRCLE:         st = "circle"; break;
                case SymbolType::DISC:           st = "disc"; break;
                case SymbolType::TRIANGLE:       st = "triangle"; break;
                case SymbolType::DIAMOND:        st = "diamond"; break;
                case SymbolType::GEAR:           st = "gear"; break;
                case SymbolType::WREATH: st = "wreath"; break;
                case SymbolType::HAMMER: st = "hammer"; break;
                case SymbolType::LIGHTNING: st = "lightning"; break;
                case SymbolType::SUN_SPLENDOUR: st = "sun_splendour"; break;
                case SymbolType::ANCHOR:          st = "anchor"; break;
                case SymbolType::TORCH:           st = "torch"; break;
                case SymbolType::ROSE:            st = "rose"; break;
                case SymbolType::FASCES:          st = "fasces"; break;
                case SymbolType::CROSS_PATTEE:    st = "cross_pattee"; break;
                case SymbolType::STAR_4:          st = "star_4"; break;
                case SymbolType::STAR_OF_DAVID:   st = "star_of_david"; break;
                case SymbolType::HAMMER_SICKLE:  st = "hammer_sickle"; break;
                case SymbolType::SWASTIKA:       st = "swastika"; break;
                case SymbolType::SWORD:          st = "sword"; break;
                case SymbolType::CROSSED_SWORDS: st = "crossed_swords"; break;
                case SymbolType::MOUNTAIN:       st = "mountain"; break;
                case SymbolType::TREE:           st = "tree"; break;
                case SymbolType::TEXT_BLOCK:     st = "text_block"; break;
                case SymbolType::COAT_ARMS:      st = "coat_arms"; break;
                case SymbolType::CENSOR_BAR:     st = "censor_bar"; break;
                // A rebel's charge is usually an SVG by path. With no name
                // here it was dropped from every save, and a breakaway state
                // reloaded with a bare field.
                case SymbolType::SVG_FILE:       st = "svg_file"; break;
                default: break;   // NONE and anything new: nothing to write
            }
            if (!st) continue;
            nlohmann::json s;
            s["type"] = st;
            s["count"] = sym.count;
            s["text"] = sym.text;
            s["x"] = sym.x;
            s["y"] = sym.y;
            s["size"] = sym.size;
            s["rotation"] = sym.rotation;
            if (sym.layout != SymbolLayout::SINGLE) {
                const char* ln = "single";
                switch (sym.layout) {
                    case SymbolLayout::ROW: ln = "row"; break;
                    case SymbolLayout::ARC: ln = "arc"; break;
                    case SymbolLayout::CIRCLE: ln = "circle"; break;
                    case SymbolLayout::GRID: ln = "grid"; break;
                    case SymbolLayout::ESCORTED: ln = "escorted"; break;
                    default: break;
                }
                s["layout"] = ln;
            }
            if (sym.autoContrast) s["autoContrast"] = true;
            nlohmann::json sc = nlohmann::json::array();
            for (auto& c : sym.colors) sc.push_back(hexOf(c));
            s["colors"] = sc;
            syms.push_back(s);
        }
        f["symbols"] = syms;
    }
    return f.dump();
}

void Game::runMapScripts() {
    if (!m_loadedMapHasScripts) return;
    // The new-game loader runs scripts BEFORE buildPopulationLookups builds the
    // code -> id index, and the rules a script now goes through look countries
    // up by code: a war declared at turn zero found no guarantors and a peace
    // sent no armies home, silently. The countries are final here, so the
    // index is built here -- in the one place every loader passes through.
    rebuildIsoIndex();
    if (m_scriptEngine) delete m_scriptEngine;
    m_scriptEngine = new ScriptEngine(this);
    m_scriptErrors.clear();
    // A fresh run starts a fresh campaign. Loading a save re-runs the scripts
    // only to rebuild turn zero, so it does so SILENTLY -- no conversation, no
    // briefing the player has already read -- and state.json then puts back
    // where the campaign had got to.
    resetCampaignState();
    m_scriptReplaying = !m_loadingSavePath.empty();
    bool ok = m_scriptEngine->runScripts(m_odmJsonData);
    m_scriptReplaying = false;
    if (!ok) {
        m_scriptErrors = m_scriptEngine->getErrors();
        m_scriptErrorTimer = 3.0f; // show for 3 seconds
        for (auto& e : m_scriptErrors)
            printf("[SCRIPT] Failed to load: %s.txt error: %s (line %d)\n", e.scriptName.c_str(), e.message.c_str(), e.lineNum);
    }
}

void Game::drawScriptErrors() {
    if (m_scriptErrorTimer <= 0 || m_scriptErrors.empty()) return;
    m_scriptErrorTimer -= GetFrameTime();
    if (m_scriptErrorTimer <= 0) return;

    int y = m_screenH - 20;
    for (int i = (int)m_scriptErrors.size() - 1; i >= 0 && y > 60; i--) {
        auto& e = m_scriptErrors[i];
        std::string msg = "Failed to load script: " + e.scriptName + ".txt error: " + e.message;
        if (e.lineNum > 0) msg += " (line " + std::to_string(e.lineNum) + ")";
        int tw = MeasureText(msg.c_str(), 12);
        DrawRectangle(m_screenW - tw - 16, y - 14, tw + 12, 18, {0, 0, 0, 200});
        DrawText(msg.c_str(), m_screenW - tw - 10, y - 12, 12, {255, 100, 100, 255});
        y -= 20;
    }
}



