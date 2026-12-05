#pragma once
// What the in-game sheets share: their colours and a right-aligned DrawText.
// The frame itself is Game::drawGameSheet (Game_Sheet.cpp).

#include "i18n/Text.h"
#include "raylib.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace odSheet {
inline constexpr Color kGround{12, 15, 20, 255}, kBand{20, 26, 34, 255}, kRule{46, 53, 66, 255}, kEdge{74, 85, 102, 255};
inline constexpr Color kInk{232, 237, 243, 255}, kDim{146, 156, 171, 255};
inline constexpr Color kTrack{34, 41, 52, 255}, kWarn{226, 176, 92, 255};

inline void right(const char* s, float x, float y, int fs, Color c) {
    DrawText(s, (int)x - MeasureText(s, fs), (int)y, fs, c);
}
// Shrunk, then cut short, to fit `w`.
inline void fitted(const std::string& s, float x, float y, float w, int fs, Color c, int least = 11) {
    const std::string t = odText::fitToWidth(s, (int)w, fs, least);
    DrawText(t.c_str(), (int)x, (int)y, fs, c);
}
inline Color mix(Color a, Color b, float t) {
    auto m = [&](int x, int y) { return (unsigned char)(x + (y - x) * t); };
    return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255};
}
// One ruled line: a name, and what it is. Returns where the next one starts.
inline float sheetFact(const char* name, const std::string& v, float x, float y, float w, Color c = kInk) {
    const int vw = std::min(MeasureText(v.c_str(), 16), (int)(w * 0.62f));
    fitted(v, x + w - vw, y + 9, vw + 1, 16, c, 10);
    fitted(name, x, y + 10, w - vw - 12, 15, kDim, 10);
    DrawRectangleRec({x, y + 35, w, 1}, kRule);
    return y + 36;
}
// One line for each series on one scale (Game_Sheet.cpp): from nothing up, or
// for a figure that never comes near nothing, only the part it moves in.
void sheetPlot(Rectangle r, const std::vector<std::pair<const std::vector<float>*, Color>>& series, bool fromZero = true);
}  // namespace odSheet
