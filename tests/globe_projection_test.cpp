// Do the globe's texture mapping and its picking agree?
//
// They are inverses of each other. If they ever drift apart a province selects
// in one place and draws in another -- which presents as a camera bug, or as
// "clicking is off near the poles", and is really a disagreement about where
// u = 0 is. So this is a round-trip test: every pixel that goes out through the
// mesh's UV convention must come back through the picking maths as itself.
//
// Nothing here touches the GPU. The geometry is deliberately split out of
// GlobeView for exactly that reason -- the part that has to be exact is the
// part that can be tested without a window.

#include "renderer/GlobeView.h"
#include "raymath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

static int checks = 0, fails = 0;
static void ok(bool c, const std::string& what) {
    ++checks;
    printf(c ? "  ok    %s\n" : "  FAIL  %s\n", what.c_str());
    if (!c) ++fails;
}
static void section(const char* t) { printf("\n== %s ==\n", t); }

// The shipped political raster.
static constexpr int MW = 8192, MH = 4096;

int main() {
    printf("Globe projection\n");

    section("a pixel survives the round trip");
    {
        // Sampled across the whole sheet rather than near the middle: the
        // interesting failures are at the edges and the poles.
        int worst = 0;
        const char* worstWhere = "";
        for (int py = 1; py < MH; py += 149) {
            for (int px = 0; px < MW; px += 293) {
                const Vector3 p = globe::unitFromPixel((float)px + 0.5f, (float)py + 0.5f, MW, MH);
                int bx = 0, by = 0;
                globe::pixelFromUnit(p, MW, MH, bx, by);
                const int dx = std::abs(bx - px), dy = std::abs(by - py);
                if (dx + dy > worst) { worst = dx + dy; worstWhere = "somewhere"; }
            }
        }
        (void)worstWhere;
        // One texel of slack for float rounding on an 8192-wide sheet; anything
        // larger is a real disagreement, not precision.
        ok(worst <= 1, "every sampled pixel returns within a texel (worst " +
                       std::to_string(worst) + ")");
    }

    section("the corners of the sheet mean what the map says they mean");
    {
        // Left edge is the antimeridian, top is the north pole. If these are
        // wrong the whole map is rotated or flipped and everything else still
        // round-trips perfectly.
        const Vector3 topLeft = globe::unitFromPixel(0.0f, 0.0f, MW, MH);
        ok(topLeft.y > 0.999f, "the top row is the north pole");

        const Vector3 bottom = globe::unitFromPixel(0.0f, (float)MH, MW, MH);
        ok(bottom.y < -0.999f, "the bottom row is the south pole");

        const Vector3 mid = globe::unitFromPixel((float)MW * 0.5f, (float)MH * 0.5f, MW, MH);
        ok(std::fabs(mid.y) < 0.001f, "the middle row is the equator");
        ok(mid.x > 0.999f, "and the middle column is longitude zero");
    }

    section("no pixel is ever out of bounds");
    {
        bool inRange = true;
        for (float u = -0.5f; u <= 1.5f; u += 0.07f) {
            for (float v = -0.5f; v <= 1.5f; v += 0.11f) {
                const Vector3 p = globe::unitFromPixel(u * MW, v * MH, MW, MH);
                int px = 0, py = 0;
                globe::pixelFromUnit(p, MW, MH, px, py);
                if (px < 0 || px >= MW || py < 0 || py >= MH) inRange = false;
            }
        }
        // Out of range here would index past the end of the province raster,
        // which is a read out of bounds and not a wrong colour.
        ok(inRange, "even coordinates off the sheet clamp inside the raster");
    }

    section("the far side of the planet is not drawn");
    {
        const float dist = 3.0f;
        // Facing the camera at lat 0, lon 0: that point is the sub-camera point.
        const Vector3 front = globe::unitFromPixel((float)MW * 0.5f, (float)MH * 0.5f, MW, MH);
        ok(globe::onNearSide(front, 0.0f, 0.0f, dist), "the point under the camera is visible");

        // The opposite meridian is directly behind the planet.
        const Vector3 back = globe::unitFromPixel(0.0f, (float)MH * 0.5f, MW, MH);
        ok(!globe::onNearSide(back, 0.0f, 0.0f, dist),
           "the antipode is hidden, so a marker there must not draw");

        // The horizon itself. For distance d the terminator of visibility sits
        // at dot == 1/d, so just inside and just outside must differ.
        const float horizonLon = acosf(1.0f / dist);
        const float eps = 0.02f;
        const Vector3 inside{cosf(horizonLon - eps), 0.0f, sinf(horizonLon - eps)};
        const Vector3 outside{cosf(horizonLon + eps), 0.0f, sinf(horizonLon + eps)};
        ok(globe::onNearSide(inside, 0.0f, 0.0f, dist), "just inside the limb is visible");
        ok(!globe::onNearSide(outside, 0.0f, 0.0f, dist), "just beyond it is not");
    }

    section("EAST IS TO THE RIGHT");
    {
        // The round trip cannot catch a mirrored world: flipping the direction
        // of longitude in both the mesh and the picking leaves them perfect
        // inverses of each other, and every check above still passes. What it
        // produces is a globe where Arabia sits west of Gibraltar.
        //
        // So this is checked in SCREEN space, which is the only place the error
        // exists. GetWorldToScreenEx is matrix arithmetic and opens no window.
        Camera3D cam{};
        cam.position   = globe::eyeFromOrbit(0.0f, 0.0f, 3.0f);
        cam.target     = {0.0f, 0.0f, 0.0f};
        cam.up         = {0.0f, 1.0f, 0.0f};
        cam.fovy       = 45.0f;
        cam.projection = CAMERA_PERSPECTIVE;

        const float mid = (float)MW * 0.5f;
        const float row = (float)MH * 0.5f;
        const float east = mid + (float)MW * (20.0f / 360.0f);   // 20 degrees east
        const float west = mid - (float)MW * (20.0f / 360.0f);
        const Vector2 e = GetWorldToScreenEx(globe::unitFromPixel(east, row, MW, MH), cam, 1000, 1000);
        const Vector2 w = GetWorldToScreenEx(globe::unitFromPixel(west, row, MW, MH), cam, 1000, 1000);
        ok(e.x > w.x, "a point 20 east draws right of one 20 west");

        // And north is up, for the same reason: a vertical flip is equally
        // self-consistent and equally wrong.
        const Vector2 n = GetWorldToScreenEx(globe::unitFromPixel(mid, row - MH * 0.15f, MW, MH), cam, 1000, 1000);
        const Vector2 sth = GetWorldToScreenEx(globe::unitFromPixel(mid, row + MH * 0.15f, MW, MH), cam, 1000, 1000);
        ok(n.y < sth.y, "and a northern point draws above a southern one");
    }

    section("the horizon widens as you pull back");
    {
        // A point 80 degrees round from the camera is over the horizon close in
        // and visible from far out. This is the property that makes markers pop
        // in as you zoom out rather than at a fixed ring.
        const float lon = 80.0f * DEG2RAD;
        const Vector3 p{cosf(lon), 0.0f, sinf(lon)};
        ok(!globe::onNearSide(p, 0.0f, 0.0f, 1.5f), "hidden from close in");
        ok(globe::onNearSide(p, 0.0f, 0.0f, 8.0f), "and visible from far out");
    }


    // Latitude and longitude of a map pixel, as GlobeView reads one.
    auto latOf = [](float py) { return PI * (0.5f - py / (float)MH); };
    auto lonOf = [](float px) { return PI * (2.0f * px / (float)MW - 1.0f); };

    section("the switch starts where the flat camera already was");
    {
        // Flat, the 3D camera must show EXACTLY what a 2D map camera at
        // (target, zoom) shows. Asserted rather than photographed: a screenshot
        // taken one frame after the switch is already part of the way through.
        const int SW = 1600, SH = 900;
        const float zoom = 1.0986f;
        float worst = 0.0f;
        // The second is beside the antimeridian: the sheet is cut behind the
        // viewer, not at a fixed place on the map.
        for (const Vector2 target : {Vector2{MW * 0.52f, MH * 0.32f}, Vector2{MW * 0.99f, MH * 0.6f}}) {
            const float latC = latOf(target.y), lonC = lonOf(target.x);
            Camera3D cam{};
            cam.position = globe::eyeFromOrbit(latC, lonC, 1.0f + globe::sheetHeight(zoom, MW, SH));
            cam.target = {0.0f, 0.0f, 0.0f};
            cam.up = {0.0f, 1.0f, 0.0f};
            cam.fovy = 45.0f;
            cam.projection = CAMERA_PERSPECTIVE;
            for (float sx : {0.0f, SW * 0.5f, (float)SW})
                for (float sy : {0.0f, SH * 0.5f, (float)SH}) {
                    const float px = target.x + (sx - SW * 0.5f) / zoom;
                    const float py = target.y + (sy - SH * 0.5f) / zoom;
                    const Vector2 v = GetWorldToScreenEx(
                        globe::unrolledPoint(latOf(py), lonOf(px), latC, lonC, 0.0f), cam, SW, SH);
                    worst = std::max({worst, fabsf(v.x - sx), fabsf(v.y - sy)});
                }
        }
        ok(worst < 2.0f, "the corners, edges and middle of the 2D view all match (worst " +
                         std::to_string(worst) + " px)");
    }

    section("and the world never passes through itself on the way");
    {
        float round = 0.0f, ball = 0.0f, centre = 0.0f, facing = 0.0f;
        for (float latC : {-1.3f, -0.4f, 0.0f, 0.7f}) for (float lonC : {-3.0f, 0.0f, 1.9f}) {
            const Vector3 c = globe::eyeFromOrbit(latC, lonC, 1.0f);
            for (float k : {0.1f, 0.3f, 0.5f, 0.8f, 1.0f}) {
                centre = std::max(centre, Vector3Distance(c, globe::unrolledPoint(latC, lonC, latC, lonC, k)));
                // Every point of it lies on one ball, of radius 1/k and touching
                // the planet at the centre, so no part can be inside another.
                const Vector3 mid = Vector3Scale(c, 1.0f - 1.0f / k);
                for (float lat = -1.5f; lat < 1.55f; lat += 0.25f)
                    for (float lon = -3.1f; lon < 3.14f; lon += 0.3f) {
                        const Vector3 p = globe::unrolledPoint(lat, lon, latC, lonC, k);
                        const Vector3 out = Vector3Subtract(p, mid);
                        ball = std::max(ball, fabsf(Vector3Length(out) * k - 1.0f));
                        facing = std::max(facing, Vector3Distance(Vector3Scale(out, k),
                                     globe::unrolledNormal(lat, lon, latC, lonC, k)));
                        if (k == 1.0f)
                            round = std::max(round, Vector3Distance(p, globe::eyeFromOrbit(lat, lon, 1.0f)));
                    }
            }
        }
        ok(ball < 1e-3f,   "at every stage it is a piece of one ball");
        ok(facing < 1e-3f, "and the ground faces outwards from it");
        ok(centre < 1e-4f, "the place being looked at does not move");
        ok(round < 1e-4f,  "and it ends as exactly the globe");
    }

    section("a drag turns the globe the way the hand goes");
    {
        // The globe turned the wrong way on BOTH axes for as long as it existed,
        // and no test could have caught it because none of them asked the only
        // question that matters: after a drag, has the ground under the cursor
        // moved with the cursor? Signs are easy to argue about and this sphere
        // has a reversed one in it (east is -Z), so the property is asserted
        // rather than the arithmetic reviewed.
        const int SW = 1600, SH = 900;
        const float dist = 2.6f;
        const float scale = 0.0045f * (dist / 3.0f);   // as GlobeView::orbit uses

        auto screenOf = [&](Vector3 p, float lat, float lon) {
            Camera3D c{};
            c.position = globe::eyeFromOrbit(lat, lon, dist);
            c.target = {0.0f, 0.0f, 0.0f};
            c.up = {0.0f, 1.0f, 0.0f};
            c.fovy = 45.0f;
            c.projection = CAMERA_PERSPECTIVE;
            return GetWorldToScreenEx(p, c, SW, SH);
        };

        struct { float lat, lon; } spots[] = {
            {20.0f, 10.0f}, {-35.0f, 150.0f}, {0.0f, -80.0f}, {60.0f, 0.0f},
        };
        bool right = true, down = true;
        for (const auto& s2 : spots) {
            const float lat = s2.lat * DEG2RAD, lon = s2.lon * DEG2RAD;
            const Vector3 p = globe::unitFromPixel((lon + PI) / (2.0f * PI) * MW,
                                                   (PI * 0.5f - lat) / PI * MH, MW, MH);
            const Vector2 before = screenOf(p, lat, lon);

            // The input path hands the mouse delta straight to orbit(), which
            // does lon -= dx*scale and lat += dy*scale.
            const float drag = 20.0f;
            const Vector2 afterX = screenOf(p, lat, lon - drag * scale);
            const Vector2 afterY = screenOf(p, lat + drag * scale, lon);
            if (!(afterX.x - before.x > 2.0f)) right = false;
            if (!(afterY.y - before.y > 2.0f)) down = false;
        }
        ok(right, "dragging right carries the ground right");
        ok(down, "dragging down carries the ground down");
    }

    printf("\n%d checks, %d failed\n", checks, fails);
    return fails == 0 ? 0 : 1;
}
