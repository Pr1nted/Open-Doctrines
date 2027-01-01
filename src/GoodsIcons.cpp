#include "GoodsIcons.h"

#include <cmath>

namespace odicons {
namespace {

// Every shape is an inside test on the unit square, y down. A pixel's
// coverage is the share of a 4x4 grid of points inside it.
struct P { float x, y; };

bool circle(P p, float cx, float cy, float r) {
    const float dx = p.x - cx, dy = p.y - cy;
    return dx * dx + dy * dy <= r * r;
}
bool ring(P p, float cx, float cy, float r0, float r1) {
    const float dx = p.x - cx, dy = p.y - cy, d = dx * dx + dy * dy;
    return d >= r0 * r0 && d <= r1 * r1;
}
bool box(P p, float x0, float y0, float x1, float y1) {
    return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1;
}
bool roundBox(P p, float x0, float y0, float x1, float y1, float r) {
    if (!box(p, x0, y0, x1, y1)) return false;
    const float cx = p.x < x0 + r ? x0 + r : (p.x > x1 - r ? x1 - r : p.x);
    const float cy = p.y < y0 + r ? y0 + r : (p.y > y1 - r ? y1 - r : p.y);
    return circle(p, cx, cy, r);
}
// A line segment with round ends, r thick either side.
bool capsule(P p, float ax, float ay, float bx, float by, float r) {
    const float vx = bx - ax, vy = by - ay, wx = p.x - ax, wy = p.y - ay;
    const float len2 = vx * vx + vy * vy;
    float t = len2 > 0.0f ? (wx * vx + wy * vy) / len2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return circle(p, ax + vx * t, ay + vy * t, r);
}
// Even-odd point in polygon.
bool poly(P p, const P* v, int n) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        if ((v[i].y > p.y) != (v[j].y > p.y) &&
            p.x < (v[j].x - v[i].x) * (p.y - v[i].y) / (v[j].y - v[i].y) + v[i].x)
            in = !in;
    }
    return in;
}
bool tri(P p, P a, P b, P c) {
    const P v[3] = {a, b, c};
    return poly(p, v, 3);
}

bool oil(P p) {
    // A drop: a round belly under a point, with a highlight cut out.
    const bool drop = circle(p, 0.5f, 0.62f, 0.27f) ||
                      tri(p, {0.5f, 0.06f}, {0.255f, 0.53f}, {0.745f, 0.53f});
    return drop && !capsule(p, 0.37f, 0.56f, 0.34f, 0.70f, 0.035f);
}

bool metal(P p) {
    // Three ingots, two below and one on top.
    auto ingot = [&](float cx, float y0) {
        const P v[4] = {{cx - 0.13f, y0}, {cx + 0.13f, y0},
                        {cx + 0.19f, y0 + 0.19f}, {cx - 0.19f, y0 + 0.19f}};
        return poly(p, v, 4);
    };
    return ingot(0.29f, 0.62f) || ingot(0.71f, 0.62f) || ingot(0.5f, 0.38f);
}

bool rubber(P p) {
    // A leaf on the diagonal, its midrib cut out, and a drop of latex.
    const float ax = 0.16f, ay = 0.70f, bx = 0.66f, by = 0.14f;
    const float mx = (ax + bx) / 2, my = (ay + by) / 2;
    const float dx = bx - ax, dy = by - ay, L = std::sqrt(dx * dx + dy * dy) / 2;
    const float nx = -dy / (2 * L), ny = dx / (2 * L);
    const float w = 0.15f, R = (L * L + w * w) / (2 * w), d = R - w;
    const bool leaf = circle(p, mx + nx * d, my + ny * d, R) &&
                      circle(p, mx - nx * d, my - ny * d, R);
    const bool rib = capsule(p, ax + dx * 0.18f, ay + dy * 0.18f, ax + dx * 0.86f,
                             ay + dy * 0.86f, 0.02f);
    const bool stem = capsule(p, ax, ay, ax - 0.07f, ay + 0.08f, 0.03f);
    const bool latex = circle(p, 0.76f, 0.78f, 0.10f) ||
                       tri(p, {0.76f, 0.54f}, {0.668f, 0.74f}, {0.852f, 0.74f});
    return ((leaf && !rib) || stem) || latex;
}

bool gemstones(P p) {
    const P v[5] = {{0.30f, 0.20f}, {0.70f, 0.20f}, {0.90f, 0.40f}, {0.50f, 0.88f}, {0.10f, 0.40f}};
    if (!poly(p, v, 5)) return false;
    const float t = 0.018f;
    const bool facet = capsule(p, 0.10f, 0.40f, 0.90f, 0.40f, t) ||
                       capsule(p, 0.41f, 0.20f, 0.35f, 0.40f, t) ||
                       capsule(p, 0.59f, 0.20f, 0.65f, 0.40f, t) ||
                       capsule(p, 0.35f, 0.40f, 0.50f, 0.88f, t) ||
                       capsule(p, 0.65f, 0.40f, 0.50f, 0.88f, t);
    return !facet;
}

bool gold(P p) {
    // A coin face up, with a ring struck into it, over a stack of two.
    const bool face = circle(p, 0.5f, 0.34f, 0.24f) && !ring(p, 0.5f, 0.34f, 0.155f, 0.185f);
    const bool stack = (roundBox(p, 0.18f, 0.60f, 0.82f, 0.73f, 0.06f) ||
                        roundBox(p, 0.18f, 0.76f, 0.82f, 0.89f, 0.06f));
    return (face || stack) && !box(p, 0.0f, 0.585f, 1.0f, 0.60f);
}

bool consumer(P p) {
    // A shopping bag: the body, and a handle over it.
    const P v[4] = {{0.20f, 0.36f}, {0.80f, 0.36f}, {0.86f, 0.90f}, {0.14f, 0.90f}};
    const bool body = poly(p, v, 4);
    const bool handle = p.y <= 0.36f && ring(p, 0.5f, 0.38f, 0.12f, 0.18f);
    const bool holes = circle(p, 0.35f, 0.47f, 0.035f) || circle(p, 0.65f, 0.47f, 0.035f);
    return (body && !holes) || handle;
}

bool machinery(P p) {
    const float cx = 0.5f, cy = 0.5f, dx = p.x - cx, dy = p.y - cy;
    const float r = std::sqrt(dx * dx + dy * dy);
    if (r <= 0.13f) return false;          // the axle hole
    if (r <= 0.31f) return true;
    if (r > 0.44f) return false;
    // Eight teeth: the distance to the nearest tooth's centre line.
    const float a = std::atan2(dy, dx);
    const float step = 6.2831853f / 8.0f;
    const float k = std::round(a / step);
    const float off = a - k * step;
    return std::fabs(r * std::sin(off)) <= 0.065f;
}

bool fuel(P p) {
    // A pump: body, window, foot, and a hose up to the nozzle.
    const bool body = roundBox(p, 0.20f, 0.16f, 0.60f, 0.86f, 0.05f) &&
                      !roundBox(p, 0.27f, 0.24f, 0.53f, 0.44f, 0.03f);
    const bool foot = box(p, 0.14f, 0.82f, 0.66f, 0.92f);
    const bool hose = capsule(p, 0.60f, 0.62f, 0.80f, 0.62f, 0.035f) ||
                      capsule(p, 0.80f, 0.62f, 0.80f, 0.32f, 0.035f) ||
                      capsule(p, 0.80f, 0.32f, 0.70f, 0.22f, 0.05f);
    return body || foot || hose;
}

bool munitions(P p) {
    // Two shells side by side: case, rounded nose, and a band.
    auto shell = [&](float cx) {
        const float hw = 0.11f, top = 0.44f;
        const bool body = box(p, cx - hw, top, cx + hw, 0.88f);
        const float ex = (p.x - cx) / hw, ey = (p.y - top) / 0.28f;
        const bool nose = p.y <= top && ex * ex + ey * ey <= 1.0f;
        const bool band = box(p, cx - hw, 0.74f, cx + hw, 0.775f);
        return (body || nose) && !band;
    };
    return shell(0.34f) || shell(0.66f);
}

bool inside(Id id, P p) {
    switch (id) {
        case ICON_OIL:       return oil(p);
        case ICON_METAL:     return metal(p);
        case ICON_RUBBER:    return rubber(p);
        case ICON_GEMSTONES: return gemstones(p);
        case ICON_GOLD:      return gold(p);
        case ICON_CONSUMER:  return consumer(p);
        case ICON_MACHINERY: return machinery(p);
        case ICON_FUEL:      return fuel(p);
        case ICON_MUNITIONS: return munitions(p);
        default:        return false;
    }
}

}  // namespace

std::vector<unsigned char> alpha(Id id, int size) {
    std::vector<unsigned char> out(size > 0 ? (size_t)size * size : 0, 0);
    if (size <= 0) return out;
    constexpr int kSub = 4;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            int hits = 0;
            for (int sy = 0; sy < kSub; ++sy)
                for (int sx = 0; sx < kSub; ++sx) {
                    const P p{(x + (sx + 0.5f) / kSub) / size, (y + (sy + 0.5f) / kSub) / size};
                    hits += inside(id, p) ? 1 : 0;
                }
            out[(size_t)y * size + x] = (unsigned char)(hits * 255 / (kSub * kSub));
        }
    return out;
}

Rgb tint(Id id) {
    switch (id) {
        case ICON_OIL:       return {185, 110, 235};
        case ICON_METAL:     return {205, 205, 215};
        case ICON_RUBBER:    return {80, 205, 90};
        case ICON_GEMSTONES: return {110, 205, 255};
        case ICON_GOLD:      return {245, 200, 60};
        case ICON_CONSUMER:  return {255, 170, 90};
        case ICON_MACHINERY: return {150, 175, 210};
        case ICON_FUEL:      return {240, 115, 75};
        case ICON_MUNITIONS: return {215, 190, 120};
        default:        return {255, 255, 255};
    }
}

const char* key(Id id) {
    switch (id) {
        case ICON_OIL:       return "oil";
        case ICON_METAL:     return "metal";
        case ICON_RUBBER:    return "rubber";
        case ICON_GEMSTONES: return "gemstones";
        case ICON_GOLD:      return "gold";
        case ICON_CONSUMER:  return "consumer";
        case ICON_MACHINERY: return "machinery";
        case ICON_FUEL:      return "fuel";
        case ICON_MUNITIONS: return "munitions";
        default:        return "";
    }
}

// GoodId and RawId orders are pinned in GameStructs.h; the test checks this
// mapping against the names those enums give.
Id forGood(int good) { return good >= 0 && good < 4 ? (Id)(ICON_CONSUMER + good) : COUNT; }
Id forRaw(int raw) { return raw >= 0 && raw < 4 ? (Id)(ICON_OIL + raw) : COUNT; }

}  // namespace odicons
