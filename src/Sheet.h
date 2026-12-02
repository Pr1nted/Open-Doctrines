#pragma once
// What the in-game sheets share: their colours and a right-aligned DrawText.
// The frame itself is Game::drawGameSheet (Game_Sheet.cpp).

#include "i18n/Text.h"
#include "raylib.h"

namespace odSheet {
inline constexpr Color kGround{12, 15, 20, 255}, kBand{20, 26, 34, 255}, kRule{46, 53, 66, 255}, kEdge{74, 85, 102, 255};
inline constexpr Color kInk{232, 237, 243, 255}, kDim{146, 156, 171, 255};

inline void right(const char* s, float x, float y, int fs, Color c) {
    DrawText(s, (int)x - MeasureText(s, fs), (int)y, fs, c);
}
inline Color mix(Color a, Color b, float t) {
    auto m = [&](int x, int y) { return (unsigned char)(x + (y - x) * t); };
    return {m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255};
}
}  // namespace odSheet
