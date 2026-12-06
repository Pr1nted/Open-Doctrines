#pragma once
// The one flag generator: breakaway states, released nations, procedurally
// generated maps and the map editor's "regenerate" all design their flags here.
//
// There used to be three, each with its own palette rules and its own idea of
// contrast -- the rebel one picked an emblem colour from the AVERAGE of the
// flag's two colours, so a white star could land on a white stripe. This one
// builds a flag from a small grammar (a layout, a two-or-three colour palette,
// optionally a charge), checks every pair of colours that touch and every
// charge against the colour it actually sits on (src/renderer/FlagColor.h),
// scores several candidates for contrast, simplicity and how unlike the flags
// already in the world they are, and keeps the best.
//
// Deterministic in its seed and nothing else: it draws from its own generator,
// never the game's shared one, so designing a flag cannot shift the world.

#include "renderer/FlagRenderer.h"
#include <cstdint>
#include <functional>
#include <vector>

namespace flaggen {

struct Input {
    // Political compass, -100..100 each. Picks the palette's mood and the
    // charge vocabulary: red and tools on the left, dark and swords on the
    // authoritarian right, gold and suns for libertarians.
    float econ   = 0.0f;
    float social = 0.0f;
    // A colour the flag should lean toward -- a generated country's map colour.
    // Alpha 0 means none.
    Color base{0, 0, 0, 0};
    // The colours of the flag this one descends from. At most ONE is borrowed,
    // and only sometimes: a nod to the parent, never a recolour of it.
    std::vector<Color> parentColors;
    // Pattern flags already flying. A design too close to any of them is
    // rejected, which is what keeps a breakaway from re-issuing its parent's.
    const std::vector<FlagPattern>* existing = nullptr;
    // Optional: whether a finished design LOOKS like a flag already flying,
    // image flags included (see flag/FlagLookalike.h). A candidate it accepts
    // is rejected.
    std::function<bool(const FlagPattern&)> looksTaken;
    // Stars in a constellation or a ring take this as their count.
    int provinces = 0;
    // Only an extreme radical may draw a hate symbol, and then rarely; the
    // censored build always takes a clean charge instead.
    bool allowHate = false;
    float hateChance = 0.03f;
    // Whether a charge is required (a SOLID field is always charged).
    bool alwaysCharge = false;
};

struct Result {
    FlagPattern actual;
    FlagPattern censored;
    Color primary{};       // the flag's main colour: what a new country is painted in on the map
};

Result generate(const Input& in, uint32_t seed);

/** Whether a symbol is one the censored build must replace. */
bool isHateSymbol(const FlagSymbol& s);

}  // namespace flaggen
