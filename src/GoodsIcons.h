#pragma once
// Icons for the goods economy: the five deposits and the four goods.
//
// Drawn from shapes in code rather than shipped as files, like the toolbar
// icons in Game_Loading.cpp, so a map archive, a mod and the server carry
// nothing for them. Unlike those, each pixel is supersampled, so the edges
// are smooth at the 16-24 pixels a table row gives them.
//
// No raylib here: alpha() returns coverage only, and the game turns it into a
// texture (Game::drawGoodsIcon). That keeps this file testable on its own and off
// the server's raylib stubs.

#include <vector>

namespace odicons {

enum Id {
    ICON_OIL = 0,
    ICON_METAL,
    ICON_RUBBER,
    ICON_GEMSTONES,
    ICON_GOLD,
    ICON_CONSUMER,
    ICON_MACHINERY,
    ICON_FUEL,
    ICON_MUNITIONS,
    COUNT
};

struct Rgb { unsigned char r, g, b; };

/// Coverage, row by row, size*size bytes: 0 outside the shape, 255 inside.
std::vector<unsigned char> alpha(Id id, int size);

/// The colour each icon is drawn in. The deposits keep the colours the
/// resource and industry views already use for them.
Rgb tint(Id id);

/// Stable name ("oil", "machinery"), for tests and file names.
const char* key(Id id);

/// GoodId (GameStructs.h) -> icon, and RawId -> icon. Out of range gives COUNT.
Id forGood(int good);
Id forRaw(int raw);

}  // namespace odicons
