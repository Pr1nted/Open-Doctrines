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
 * One glyph per troop kind, so a kind reads by its shape and not only by the
 * swatch under it: line infantry carry a rifle, militia a cloth cap and no
 * rifle, assault infantry a helmet and a fixed bayonet, mechanised troops are
 * a tank, paratroopers hang under a canopy. Same box as drawSoldier, so a
 * caller swaps one for the other without moving anything.
 */
inline void drawTroop(int kind, float sx, float topY, float botY, float bodyW, float headR, Color body,
                      float alpha = 1.0f) {
    const Color w = fade(WHITE, alpha), ink = fade(Color{20, 20, 24, 255}, alpha);
    const Color sw = fade(kTypeSwatch[(kind >= 0 && kind < (int)TROOP_TYPE_COUNT) ? kind : 0], alpha);
    const float th = std::max(1.0f, bodyW * 0.07f);
    const float headY = topY - headR * 0.3f;
    switch (kind) {
    case TROOP_MECHANISED: {
        // A tank in the same box: tracks, hull, turret, gun.
        const float h = botY - topY + headR;
        const float y0 = topY - headR * 0.6f;
        const float trackH = h * 0.30f, hullH = h * 0.30f, turH = h * 0.24f;
        const float tw = bodyW * 1.15f;
        const Rectangle track{sx - tw / 2, y0 + h - trackH, tw, trackH};
        const Rectangle hull{sx - tw * 0.42f, track.y - hullH, tw * 0.84f, hullH};
        const Rectangle tur{sx - tw * 0.22f, hull.y - turH, tw * 0.40f, turH};
        DrawRectangleRounded({track.x + 2, track.y + 2, track.width, track.height}, 0.9f, 6,
                             fade(Color{0, 0, 0, 80}, alpha));
        DrawRectangleRounded(track, 0.9f, 6, ink);
        DrawRectangleRoundedLines(track, 0.9f, 6, w);
        for (int i = 0; i < 4; ++i)
            DrawCircleV({track.x + track.width * (0.2f + 0.2f * i), track.y + trackH / 2}, trackH * 0.22f, sw);
        DrawRectangleRec(hull, fade(body, alpha));
        DrawRectangleLinesEx(hull, 1.0f, w);
        DrawRectangleRec(tur, fade(body, alpha));
        DrawRectangleLinesEx(tur, 1.0f, w);
        DrawLineEx({tur.x + tur.width, tur.y + turH * 0.45f}, {sx + tw * 0.62f, tur.y + turH * 0.45f},
                   std::max(1.5f, turH * 0.28f), w);
        return;
    }
    case TROOP_PARATROOPER: {
        // The canopy over the soldier, cords to the shoulders.
        const float cr = bodyW * 0.62f;
        const Vector2 cc{sx, headY - headR - cr * 0.35f};
        DrawCircleSector(cc, cr, 180, 360, 14, sw);
        DrawCircleSectorLines(cc, cr, 180, 360, 14, w);
        DrawLineEx({cc.x - cr, cc.y}, {sx - bodyW / 2, topY}, 1.0f, w);
        DrawLineEx({cc.x + cr, cc.y}, {sx + bodyW / 2, topY}, 1.0f, w);
        drawSoldier(sx, topY, botY, bodyW, headR, body, alpha);
        return;
    }
    case TROOP_MILITIA: {
        // No rifle; a cloth cap with a brim, in the militia green.
        drawSoldier(sx, topY, botY, bodyW * 0.92f, headR * 0.95f, body, alpha);
        DrawRectangleRec({sx - headR * 1.05f, headY - headR * 0.95f, headR * 2.1f, headR * 0.55f}, sw);
        DrawRectangleRec({sx - headR * 0.2f, headY - headR * 0.5f, headR * 1.5f, headR * 0.25f}, sw);
        return;
    }
    case TROOP_ASSAULT: {
        // Rifle levelled forward with a bayonet, a helmet over the head.
        drawSoldier(sx, topY, botY, bodyW, headR, body, alpha);
        const Vector2 a{sx - bodyW * 0.15f, topY + (botY - topY) * 0.30f};
        const Vector2 b{sx + bodyW * 0.85f, topY + (botY - topY) * 0.05f};
        DrawLineEx(a, b, th * 1.4f, ink);
        DrawLineEx({b.x, b.y}, {b.x + bodyW * 0.25f, b.y - bodyW * 0.06f}, th, w);
        DrawCircleSector({sx, headY}, headR * 1.25f, 180, 360, 10, sw);
        DrawCircleSectorLines({sx, headY}, headR * 1.25f, 180, 360, 10, ink);
        return;
    }
    default: {
        // Line infantry: rifle on the shoulder.
        drawSoldier(sx, topY, botY, bodyW, headR, body, alpha);
        DrawLineEx({sx + bodyW * 0.36f, topY + (botY - topY) * 0.30f},
                   {sx + bodyW * 0.62f, topY - (botY - topY) * 0.42f}, th * 1.3f, ink);
        return;
    }
    }
}

/// The kind with the most men, which is the glyph a mixed marker shows.
inline int dominantKind(const long long* byType) {
    int best = 0;
    for (int t = 1; t < (int)TROOP_TYPE_COUNT; ++t)
        if (byType[t] > byType[best]) best = t;
    return best;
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
