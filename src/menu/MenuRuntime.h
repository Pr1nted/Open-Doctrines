#pragma once
// ─── .odmenu AT RUN TIME ──────────────────────────────────────────────────
//
// Draws one screen of a theme and answers its input. Knows nothing about the
// game: everything it needs from it comes through Hooks -- what an action
// does, what a display reads, whether a condition holds, what a native widget
// looks like, where the tutorial is told an element is. src/Game_MenuTheme.cpp
// fills them in. So the same runtime drives every screen, in the game and in
// the editor's preview.
//
// Colours go through raylib's draw calls, which src/Theme.h shadows for high
// contrast, and text through the game's DrawText, which handles every script;
// a theme inherits both without knowing they exist.
#include "MenuAnim.h"
#include "MenuLayout.h"
#include "MenuThemes.h"

#include "raylib.h"

#include <functional>
#include <map>
#include <string>
#include <unordered_map>

namespace odmenu {

struct Hooks {
    /// The game's translation of a theme string (the theme's own strings
    /// table is consulted first, by the runtime).
    std::function<std::string(const std::string&)> translate;
    /// The live value behind "{key}" in any text: "account.nickname", ...
    /// False for a key the game does not offer; the text then keeps "{key}"
    /// showing, so a theme author sees the typo instead of a blank.
    std::function<bool(const std::string& key, std::string& value)> display;
    /// Run an action. False if the game has no such action.
    std::function<bool(const std::string& action)> runAction;
    /// Whether an action exists and can run now (a button for one that
    /// cannot is drawn disabled).
    std::function<bool(const std::string& action)> actionEnabled;
    /// An element's `visible` condition.
    std::function<bool(const std::string& cond)> condition;
    /// Tell the tutorial where an element is this frame.
    std::function<void(const std::string& id, Rectangle r)> offerTarget;
    /// Draw a native widget, and let it take its own input.
    std::function<void(const std::string& widget, Rectangle r, const Element& e, bool inputLive)> native;
    /// Settings a toggle, slider or dropdown is bound to by `value`.
    std::function<bool(const std::string& key)> getBool;
    std::function<void(const std::string& key, bool v)> setBool;
    std::function<float(const std::string& key)> getFloat;          // 0..1
    std::function<void(const std::string& key, float v)> setFloat;
    std::function<std::vector<std::string>(const std::string& key)> choices;
    std::function<int(const std::string& key)> getChoice;
    std::function<void(const std::string& key, int i)> setChoice;
    /// Points -> pixels for the theme's own sizes. 1 in the game, whose UI
    /// scale already magnifies everything drawn in its LOGICAL coordinates.
    std::function<float()> uiScale;
    /// The screen in the game's logical coordinates, and the pointer in them.
    std::function<Vector2()> screenSize;
    std::function<Vector2()> mouse;
    std::function<bool()> reduceMotion;
    std::function<std::string()> language;   // for the theme's own strings table
    /// The player's accent colour, for a theme colour written "accent".
    std::function<Color()> accent;
};

class Runtime {
public:
    Hooks hooks;

    /// Swap the theme. Textures of the old one are released.
    void setTheme(Theme t, Assets a);
    const Theme& theme() const { return m_theme; }
    /// The visual editor changes the theme in place; call relayout() after.
    Theme& themeMut() { return m_theme; }
    /// Restart the current screen's enter animations (the editor's Preview).
    void replay() { m_ms = 0; }
    bool hasScreen(const std::string& id) const { return m_theme.screen(id) != nullptr; }

    /// Show a screen: its enter animations start now.
    void enter(const std::string& screenId);
    const std::string& current() const { return m_screen; }
    /// Ask the current screen to leave; `then` runs when its exit animations
    /// are done (at once if it has none, or under reduced motion).
    void leave(std::function<void()> then);
    bool leaving() const { return m_leaving; }

    /// One frame. `released` must already be the game's clickReleasedHere(),
    /// so a press on another screen never activates anything here. Returns
    /// true if the pointer is over something of this screen's.
    bool update(float dt, Vector2 mouse, bool pressed, bool down, bool released);
    void draw();

    const std::vector<Placed>& placed() const { return m_placed; }
    /// The text an element shows: translated, then its {keys} filled in.
    std::string textOf(const Element& e) const;
    /// For the editor: lay out again now (after a change).
    void relayout();
    void unloadTextures();

private:
    struct State { float hover = 0, press = 0; };
    Theme m_theme;
    Assets m_assets;
    std::string m_screen;
    float m_ms = 0;            // since enter
    bool m_leaving = false;
    float m_leaveMs = 0;
    std::function<void()> m_then;
    std::vector<Placed> m_placed;
    std::unordered_map<std::string, State> m_state;
    std::unordered_map<std::string, Texture2D> m_textures;
    std::string m_openDropdown, m_dragSlider, m_pressedId;
    float m_lastW = 0, m_lastH = 0, m_lastScale = 0;
    bool m_inputLive = false;

    const Screen* screen() const { return m_theme.screen(m_screen); }
    bool shown(const Element& e) const;
    bool motion() const { return !(hooks.reduceMotion && hooks.reduceMotion()); }
    Transform transformOf(const Element& e) const;
    Texture2D* texture(const std::string& asset);
    void drawElement(const Placed& p);
    void drawText(const std::string& s, Rectangle r, const Style& st, Color c, bool fit) const;
    void measure(const Element& e, float maxW, float& w, float& h) const;
    Color color(const std::optional<Rgba>& c, Color fallback) const;
};

}  // namespace odmenu
