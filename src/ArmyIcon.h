#pragma once
/**
 * The map's unit glyphs, in one place: the army view's soldier, the navy
 * view's hulls and the air view's plane.
 *
 * The map and the battle replay both draw them, so a change to how a unit
 * looks reaches both. Raylib shapes only, no state: the map calls it in
 * its batched shape pass, once per marker.
 */
#include "raylib.h"
#include "BuildCosts.h"
#include <cmath>
#include <string>

namespace od::army {

/// One colour per troop kind, ordered as TroopType. A display decision, kept out
/// of BuildCosts.h, which the resolver and the AI read.
inline const Color kTypeSwatch[TROOP_TYPE_COUNT] = {
    Color{210, 210, 220, 255},   // line      -- plain
    Color{150, 190, 140, 255},   // militia   -- green, cheap and local
    Color{225, 150, 90,  255},   // assault   -- orange, the sharp end
    Color{130, 175, 230, 255},   // mechanised-- steel blue
    Color{200, 160, 230, 255},   // paratrooper-- lilac, the sky
};

inline Color fade(Color c, float a) {
    c.a = (unsigned char)(c.a * (a < 0 ? 0 : a > 1 ? 1 : a));
    return c;
}

/**
 * Triangle body in the owner's colour, white outline and head, soft shadow.
 *
 * Vertices go shoulder-left, feet, shoulder-right: DrawTriangle wants them
 * counter-clockwise and rlgl culls the other winding, which is how the torso
 * once went undrawn and the soldier was a floating head.
 */
inline void drawSoldier(float sx, float topY, float botY, float bodyW, float headR, Color body,
                        float alpha = 1.0f) {
    DrawTriangle({sx - bodyW / 2 + 2, topY + 2}, {sx + 2, botY + 2}, {sx + bodyW / 2 + 2, topY + 2},
                 fade(Color{0, 0, 0, 80}, alpha));
    DrawTriangle({sx - bodyW / 2, topY}, {sx, botY}, {sx + bodyW / 2, topY}, fade(body, alpha));
    DrawTriangleLines({sx - bodyW / 2, topY}, {sx, botY}, {sx + bodyW / 2, topY}, fade(WHITE, alpha));
    DrawCircleV({sx, topY - headR * 0.3f}, headR, fade(WHITE, alpha));
    DrawCircleLinesV({sx, topY - headR * 0.3f}, headR, fade(Color{0, 0, 0, 120}, alpha));
}

/**
 * A hull, by type, `size` across, centred on `sp` -- the navy view's shapes:
 * a transport is a triangle, a destroyer a square, a carrier or frigate a ring,
 * a battleship a long box, anything else a diamond (so a new type is never
 * invisible).
 */
inline void drawShipHull(const std::string& type, Vector2 sp, float size, Color col, float alpha = 1.0f) {
    const Color c = fade(col, alpha), sh = fade(Color{0, 0, 0, 80}, alpha), w = fade(WHITE, alpha);
    if (type == "boat") {
        DrawTriangle({sp.x + 1, sp.y - size + 1}, {sp.x - size * 0.6f + 1, sp.y + size * 0.4f + 1},
                     {sp.x + size * 0.6f + 1, sp.y + size * 0.4f + 1}, sh);
        DrawTriangle({sp.x, sp.y - size}, {sp.x - size * 0.6f, sp.y + size * 0.4f},
                     {sp.x + size * 0.6f, sp.y + size * 0.4f}, c);
    } else if (type == "destroyer") {
        DrawRectangle((int)(sp.x - size * 0.5f + 1), (int)(sp.y - size * 0.5f + 1), (int)size, (int)size, sh);
        DrawRectangle((int)(sp.x - size * 0.5f), (int)(sp.y - size * 0.5f), (int)size, (int)size, c);
    } else if (type == "carrier" || type == "frigate") {
        DrawCircle((int)(sp.x + 1), (int)(sp.y + 1), size * 0.6f, sh);
        DrawCircle((int)sp.x, (int)sp.y, size * 0.6f, c);
        DrawCircleLines((int)sp.x, (int)sp.y, size * 0.6f, w);
    } else if (type == "battleship") {
        const float bw = size * 1.6f, bh = size * 0.9f;
        DrawRectangle((int)(sp.x - bw * 0.5f + 1), (int)(sp.y - bh * 0.5f + 1), (int)bw, (int)bh, sh);
        DrawRectangle((int)(sp.x - bw * 0.5f), (int)(sp.y - bh * 0.5f), (int)bw, (int)bh, c);
        DrawRectangleLines((int)(sp.x - bw * 0.5f), (int)(sp.y - bh * 0.5f), (int)bw, (int)bh, w);
    } else {
        const float r = size * 0.6f;
        const Vector2 d[4] = {{sp.x, sp.y - r}, {sp.x + r, sp.y}, {sp.x, sp.y + r}, {sp.x - r, sp.y}};
        DrawTriangle(d[0], d[3], d[1], c);
        DrawTriangle(d[1], d[3], d[2], c);
        DrawTriangleLines(d[0], d[3], d[1], w);
        DrawTriangleLines(d[1], d[3], d[2], w);
    }
}

/**
 * The air view's plane -- fuselage, wings, tailplane -- `u` being a tenth of
 * its span, turned to `heading` radians (0 = nose up, clockwise on screen).
 * Rotation keeps each triangle's winding, so rlgl's culling never eats a part.
 */
inline void drawPlane(Vector2 sp, float u, float heading, Color col) {
    const float cs = std::cos(heading), sn = std::sin(heading);
    auto at = [&](float lx, float ly) { return Vector2{sp.x + lx * cs - ly * sn, sp.y + lx * sn + ly * cs}; };
    const Vector2 f0 = at(-u * 0.9f, -u * 7.0f), f1 = at(-u * 0.9f, u * 6.0f), f2 = at(u * 0.9f, u * 6.0f),
                  f3 = at(u * 0.9f, -u * 7.0f);
    DrawTriangle(f0, f1, f2, col);
    DrawTriangle(f0, f2, f3, col);
    DrawTriangle(at(0, -u * 2.5f), at(-u * 7.5f, u * 1.8f), at(u * 7.5f, u * 1.8f), col);
    DrawTriangle(at(0, u * 3.2f), at(-u * 3.5f, u * 6.0f), at(u * 3.5f, u * 6.0f), col);
}

}  // namespace od::army
