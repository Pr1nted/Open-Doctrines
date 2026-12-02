#pragma once
// ─── .odmenu: THE DATA MODEL ───────────────────────────────────────────────
//
// A menu theme as plain data: what each screen holds, where each element sits,
// how it looks and how it moves. See docs/design/odmenu-plan.md for the whole
// design; the one rule that shapes this file is that BEHAVIOUR IS NOT HERE.
// A button names an action ("open:multiplayer"); a display names a value
// ("{account.nickname}"); a native widget names a piece of the game's own UI
// ("native:server_list"). The game owns what those names do, so a theme can
// move, restyle, hide and animate anything and still never break it.
//
// Pure: no raylib, no Game. Parsing is MenuJson.h, layout MenuLayout.h,
// animation MenuAnim.h, and tests/menu_model_test.cpp links them alone.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace odmenu {

/// The version of the format this build reads and writes. A theme declaring a
/// newer one is refused rather than half-read.
inline constexpr int kFormat = 1;

// ── Colours: 0xRRGGBBAA ──
struct Rgba {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    /// 1: THE PLAYER'S ACCENT COLOUR (Settings > Accent Color), with this
    /// alpha. Classic draws its title and the selected item in it, so a theme
    /// that follows the player's choice must be able to say so.
    uint8_t accent = 0;
    bool operator==(const Rgba& o) const {
        return r == o.r && g == o.g && b == o.b && a == o.a && accent == o.accent;
    }
};
/// "#rgb", "#rrggbb", "#rrggbbaa", or "accent" / "accentAA" (the player's
/// accent colour, optionally with a hex alpha). False for anything else.
bool parseColor(const std::string& s, Rgba& out);
std::string colorString(const Rgba& c);

// ── Lengths: points, or a share of the parent ──
//
// Points are UI points: the game's UI scale multiplies them, so a theme laid
// out at scale 1 is the same layout at any scale. "auto" asks the template to
// measure itself (a button sized to its text).
struct Len {
    enum Kind : uint8_t { Points, Percent, Auto } kind = Points;
    float v = 0.0f;
    static Len pt(float x) { return {Points, x}; }
    static Len pct(float x) { return {Percent, x}; }
    static Len autoLen() { return {Auto, 0.0f}; }
    bool operator==(const Len& o) const { return kind == o.kind && v == o.v; }
};
/// 12, "12", "50%", "auto". False for anything else.
bool parseLen(const std::string& s, Len& out);
std::string lenString(const Len& l);

/// Nine points on a rectangle. An element's ANCHOR is the point of its parent
/// it hangs from; its PIVOT the point of itself that is put there. Both
/// default to the same, which is what "anchor: bottom-right" means to anyone.
enum class Anchor : uint8_t { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };
bool parseAnchor(const std::string& s, Anchor& out);
const char* anchorName(Anchor a);
/// 0, 0.5 or 1 on each axis.
inline float anchorFx(Anchor a) { return (float)((int)a % 3) * 0.5f; }
inline float anchorFy(Anchor a) { return (float)((int)a / 3) * 0.5f; }

// ── Styles ──
//
// Every field optional, so a theme overriding one colour of "primary" changes
// that colour and inherits the rest -- from its base theme's "primary", and in
// the end from classic's. resolve() fills what is still empty with defaults.
struct Style {
    std::optional<Rgba> fill, fillHover, fillPress, fillDisabled;
    std::optional<Rgba> border, borderHover;
    std::optional<Rgba> text, textHover, textDisabled;
    std::optional<float> borderWidth, radius, fontSize, padding;
    std::optional<std::string> align;     // "left", "center", "right"
    std::optional<std::string> font;      // a font in the theme's assets, or "" for the game's
    std::optional<Rgba> shadow;
    std::optional<float> shadowOffset;
    /// `o`'s set fields over this one's.
    void overlay(const Style& o);
};

// ── Animation ──
//
// A pose is an offset from where layout put the element: moved, scaled,
// turned, faded, tinted. ENTER and EXIT animate FROM/TO a pose and back to
// rest; HOVER and PRESS animate TO a pose while they last; IDLE loops.
struct Pose {
    std::optional<float> dx, dy, scale, rotation, alpha;
    std::optional<Rgba> tint;
};
enum class Ease : uint8_t { Linear, InQuad, OutQuad, InOutQuad, InCubic, OutCubic, InOutCubic, OutBack, Spring };
bool parseEase(const std::string& s, Ease& out);
const char* easeName(Ease e);
struct Tween {
    Pose pose;
    float ms = 0.0f;
    float delayMs = 0.0f;
    Ease ease = Ease::OutCubic;
    bool loop = false;   // idle: repeat
    bool yoyo = false;   // idle: there and back
    bool set() const { return ms > 0.0f || delayMs > 0.0f; }
};
struct Anim {
    Tween enter, exit, hover, press, idle;
};

// ── Elements ──
//
// The templates a theme can use. A NATIVE element is one of the game's own
// widgets placed by the theme: `tmpl` is "native" and `native` names it.
enum class Template : uint8_t { Button, Toggle, Slider, Dropdown, Label, Image, Panel, Display, Spacer, Native };
bool parseTemplate(const std::string& s, Template& out, std::string& nativeName);
const char* templateName(Template t);
/// Templates that can hold children.
inline bool isContainer(Template t) { return t == Template::Panel; }

struct Stack {
    bool on = false;
    bool horizontal = false;
    float gap = 0.0f;
    /// "start", "center", "end" across the stacking axis.
    std::string align = "center";
};

struct Element {
    std::string id;             // stable: the tutorial and the editor find it by this
    Template tmpl = Template::Label;
    std::string native;         // for Template::Native
    std::string text;           // may hold {display.keys}; translated through the game
    std::string tooltip;
    std::string action;         // "open:multiplayer", "quit", ...
    std::string value;          // what a toggle/slider/dropdown reads and writes, "setting:fps"
    std::vector<std::string> options;   // a dropdown's choices
    std::string image;          // a path inside the theme's assets
    std::string style;          // a named style
    Style styleOver;            // inline overrides on top of it
    Anchor anchor = Anchor::TopLeft;
    std::optional<Anchor> pivot;
    Len x, y, w = Len::autoLen(), h = Len::autoLen();
    std::string visible;        // "" always; else a condition the game evaluates ("dev", "signed_in", "!web")
    bool hidden = false;        // the theme switched it off; the tutorial still finds its id
    bool fitText = false;       // shrink the text until every language fits
    int z = 0;
    Anim anim;
    Stack stack;                // for a panel laying out its children
    std::vector<Element> children;
};

// ── Screens and the theme ──
struct Transition {
    std::string kind = "fade";  // "none", "fade", "slide-left", "slide-up", ...
    float ms = 0.0f;
    Ease ease = Ease::OutCubic;
};

struct Screen {
    std::string id;             // "main", "singleplayer", "settings", "ingame.sidepanel", ...
    std::string background;     // "" none; "native:menu_background"; an asset image; "#rrggbbaa"
    std::optional<float> textScale;   // this screen's text, times this (0.8..1.5), on top of the theme's
    std::optional<float> durationMs;  // a screen that hands on by itself (the splash): how long it plays
    Transition in, out;
    std::vector<Element> elements;
};

/**
 * How the game's OWN drawing looks under this theme: the panels, lists and
 * text the native widgets draw, which a theme cannot restyle element by
 * element. Applied at the draw calls (src/Theme.h, the same place high
 * contrast is), only while a native part draws, so the world map is never
 * touched. Every field is optional; a theme with none of them -- Classic --
 * leaves the game's colours exactly as they are.
 */
struct Chrome {
    std::optional<Rgba> tint;          // the hue dark surfaces lean toward
    std::optional<float> tintAmount;   // 0..1: how far they lean
    std::optional<float> panelOpacity; // 0..1: the least a dark panel lets the map through
    std::optional<float> textLift;     // 0..1: grey text moved this far toward white
    std::optional<float> textScale;    // every font size, times this (with the player's own text size)
    std::optional<float> corners;      // 0..1: rounded corners' radius, times this (0 = square)
    std::optional<bool> ledgerLists;   // "lists": "ledger" -- the game's lists as hairline-ruled rows
    bool empty() const { return !tint && !tintAmount && !panelOpacity && !textLift && !textScale && !corners && !ledgerLists; }
};

struct Theme {
    int format = kFormat;
    std::string name, author, licence, description, version;
    std::string base;           // the theme this one inherits from; "" only for classic
    std::map<std::string, Style> styles;
    Chrome chrome;
    /// In a right-to-left language (Arabic, Urdu) the theme is laid out
    /// mirrored: a column on the left goes to the right, text aligned left
    /// aligns right, a slide in from the left comes from the right. "rtl":
    /// "keep" in theme.json turns that off for a theme that is symmetric, or
    /// that means its sides.
    bool mirrorRtl = true;
    std::map<std::string, Screen> screens;
    /// The theme's own strings: lang code -> English -> translation.
    std::map<std::string, std::map<std::string, std::string>> strings;

    const Screen* screen(const std::string& id) const {
        auto it = screens.find(id);
        return it == screens.end() ? nullptr : &it->second;
    }
};

/// Depth-first visit of every element of a screen, parents before children.
template <class F> void forEach(const std::vector<Element>& els, F&& f) {
    for (const Element& e : els) { f(e); forEach(e.children, f); }
}
template <class F> void forEach(std::vector<Element>& els, F&& f) {
    for (Element& e : els) { f(e); forEach(e.children, f); }
}
/// The element with this id anywhere in the screen, or null.
const Element* findElement(const Screen& s, const std::string& id);
Element* findElement(Screen& s, const std::string& id);

/// A style with nothing missing: the theme's named style, its base chain
/// already folded in by the loader, then the element's inline overrides, then
/// the defaults for anything still unset.
Style resolveStyle(const Theme& t, const Element& e);

}  // namespace odmenu
