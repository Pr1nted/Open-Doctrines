#pragma once
// ─── .odmenu: WHERE EVERYTHING GOES ───────────────────────────────────────
//
// Pure: a screen, the window and two callbacks in; a rectangle per element out,
// in draw order. The game's renderer draws what this places, the editor drags
// what this places, and tests/menu_model_test.cpp checks it without a window.
//
// THE RULES. An element hangs from its parent (the screen, inside the safe-area
// inset, or the panel it is in):
//   - its ANCHOR picks the point of the parent, its PIVOT (default: the same)
//     the point of itself that goes there, and x/y move it from there --
//     positive x is always right and positive y always down;
//   - w/h are points (times the UI scale), a percentage of the parent, or
//     "auto", which asks measure() how big the template wants to be;
//   - a panel with a STACK places its children one after another along an
//     axis, with a gap, aligned start/center/end; a child's x/y then nudge it
//     from its slot, and a hidden child takes no room.
// Siblings draw in z order, ties in file order; a child draws after its panel.
#include "MenuModel.h"

#include <functional>
#include <vector>

namespace odmenu {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct Placed {
    const Element* el = nullptr;
    Rect rect;
    int depth = 0;           // 0 for a screen's own elements, +1 per panel
    const Element* parent = nullptr;
};

struct LayoutInput {
    float screenW = 0, screenH = 0;
    float scale = 1.0f;      // the game's UI scale: points -> pixels
    Rect safe;               // the usable area; {0,0,screenW,screenH} when empty
    /// The size a template wants, in PIXELS, when w or h is "auto". `maxW` is
    /// the parent's width, for text that may wrap. May be null: auto is then
    /// 0, which is wrong but visible.
    std::function<void(const Element&, float maxW, float& w, float& h)> measure;
    /// Whether an element is shown at all: its `visible` condition and its
    /// `hidden` flag, as the game reads them. May be null: everything shown.
    std::function<bool(const Element&)> shown;
    /// Right to left: everything reflected about the middle of the safe area,
    /// once placed -- so anchors, x offsets and the order of a horizontal
    /// stack all turn round together, and a child stays inside its panel.
    bool mirror = false;
};

std::vector<Placed> layout(const Screen& s, const LayoutInput& in);

/// The topmost placed element under a point, or null. `want` filters.
const Placed* hitTest(const std::vector<Placed>& placed, float x, float y,
                      const std::function<bool(const Element&)>& want = nullptr);

}  // namespace odmenu
