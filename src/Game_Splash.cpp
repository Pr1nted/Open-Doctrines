// The startup splash: what plays before the main menu.
//
// A theme's "splash" screen decides it (data/menus/*/screens/splash.json):
// Classic places native:splash_presents, New Doctrine native:splash_od, and
// the screen's "duration" is how long it plays before the menu takes over. A
// theme with no splash screen gets the presents card at its default length.
//
// Both natives draw from m_splashTimer and the splash's total, so they fade
// themselves out over the menu background in their last moments -- the menu
// is underneath the whole time, as it always was.

#include "Game.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "menu/MenuRuntime.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr float kDefaultSplash = 3.0f;   // seconds, the old fade-in/hold/fade-out

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float easeOut(float t) { t = clamp01(t); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }
float easeInOut(float t) { t = clamp01(t); return t < 0.5f ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3.0f) / 2; }
// A drop that overshoots and settles: the hat landing.
float easeBack(float t) {
    t = clamp01(t);
    const float c1 = 1.70158f, c3 = c1 + 1.0f;
    return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
}
Color grey(int v, float a) { return Color{(unsigned char)v, (unsigned char)v, (unsigned char)v, (unsigned char)(255 * clamp01(a))}; }

Vector2 rot(Vector2 p, Vector2 o, float rad) {
    const float c = std::cos(rad), s = std::sin(rad);
    const float x = p.x - o.x, y = p.y - o.y;
    return {o.x + x * c - y * s, o.y + x * s + y * c};
}
// Either winding: the fill must show whichever way round the points came.
void tri(Vector2 a, Vector2 b, Vector2 c, Color col) { DrawTriangle(a, b, c, col); DrawTriangle(a, c, b, col); }
void fillPoly(const std::vector<Vector2>& p, Color col) {
    for (size_t i = 1; i + 1 < p.size(); ++i) tri(p[0], p[i], p[i + 1], col);
}
void strokePoly(const std::vector<Vector2>& p, float w, Color col, bool closed = true) {
    for (size_t i = 0; i + 1 < p.size(); ++i) DrawLineEx(p[i], p[i + 1], w, col);
    if (closed && p.size() > 2) DrawLineEx(p.back(), p.front(), w, col);
}
std::vector<Vector2> ellipsePts(Vector2 c, float rx, float ry, int n = 48) {
    std::vector<Vector2> out;
    for (int i = 0; i < n; ++i) {
        const float a = (float)i / n * 2.0f * PI;
        out.push_back({c.x + rx * std::cos(a), c.y + ry * std::sin(a)});
    }
    return out;
}

}  // namespace

// ── THE MARK ────────────────────────────────────────────────────────────────
//
// Pr1nted's fedora and sunglasses, as line art in black and white: no one
// wearing them, just the two of them set down together. Drawn, not loaded --
// it scales to any window and needs no asset. `c` is the spot they rest on.
// `hatDrop` 0..1 sets the hat down, `glasses` 0..1 slides the folded
// sunglasses in beside it, and `glint` 0..1 runs a light across the lenses.
void Game::drawPr1ntedMark(Vector2 c, float R, float alpha, float hatDrop, float glasses, float glint) {
    const float lw = std::max(2.0f, R * 0.06f);
    const Color ink = grey(235, alpha);          // the outline, on a dark ground

    // The shadow they rest on, firming up as the hat lands.
    const float land = clamp01(hatDrop);
    fillPoly(ellipsePts({c.x + R * 0.15f, c.y + R * 0.16f}, R * 1.55f, R * 0.16f), grey(70, alpha * 0.45f * land));

    // The fedora, set down: from above, tilted, settling level.
    const float d = easeBack(hatDrop);
    const float lift = (1.0f - d) * R * 1.8f;
    const float tilt = (1.0f - d) * -0.35f;
    const Vector2 o{c.x - R * 0.2f, c.y - lift};      // the brim's centre
    const float ha = alpha * clamp01(hatDrop * 4.0f);
    auto P = [&](float x, float y) { return rot({o.x + x * R, o.y + y * R}, o, tilt); };
    std::vector<Vector2> brim;
    for (int i = 0; i < 48; ++i) {
        const float an = (float)i / 48 * 2.0f * PI;
        brim.push_back(P(1.28f * std::cos(an), 0.22f * std::sin(an)));
    }
    // Crown: a tapered block with a pinch at the top.
    std::vector<Vector2> crown = {P(-0.70f, -0.02f), P(-0.60f, -0.74f), P(-0.30f, -0.92f), P(0.0f, -0.78f),
                                  P(0.30f, -0.92f), P(0.60f, -0.74f), P(0.70f, -0.02f)};
    fillPoly(brim, grey(22, ha));
    strokePoly(brim, lw, grey(235, ha));
    fillPoly(crown, grey(30, ha));
    strokePoly(crown, lw, grey(235, ha), false);
    std::vector<Vector2> band = {P(-0.69f, -0.06f), P(-0.665f, -0.26f), P(0.665f, -0.26f), P(0.69f, -0.06f)};
    fillPoly(band, grey(190, ha));
    strokePoly(band, lw * 0.7f, grey(235, ha));
    // The front of the brim, over the crown's foot.
    std::vector<Vector2> front;
    for (int i = 0; i <= 24; ++i) {
        const float an = (float)i / 24 * PI;
        front.push_back(P(1.28f * std::cos(an), 0.22f * std::sin(an)));
    }
    strokePoly(front, lw, grey(235, ha), false);

    // The sunglasses, folded, sliding in to lie against the brim's front.
    if (glasses > 0.0f) {
        const float g = easeOut(glasses);
        const Vector2 gc{c.x + R * 0.42f + (1.0f - g) * R * 1.6f, c.y + R * 0.22f};
        const float gt = -0.06f - (1.0f - g) * 0.25f;
        const float ga = alpha * clamp01(glasses * 3.0f);
        const float lwid = R * 0.66f, lh = R * 0.38f;
        auto Q = [&](float x, float y) { return rot({gc.x + x * R, gc.y + y * R}, gc, gt); };
        auto lensPts = [&](float cx) {
            // A wayfarer lens: wider at the top than the bottom.
            const float hw = lwid / R / 2, hh = lh / R / 2;
            return std::vector<Vector2>{Q(cx - hw, -hh), Q(cx + hw, -hh), Q(cx + hw * 0.82f, hh), Q(cx - hw * 0.78f, hh)};
        };
        const float off = (lwid / R) / 2 + 0.06f;
        const std::vector<Vector2> L = lensPts(-off), Rr = lensPts(off);
        // The folded arms, behind the lenses.
        DrawLineEx(Q(-off - lwid / R / 2, -0.10f), Q(off + 0.05f, -0.02f), lw * 0.7f, grey(150, ga));
        fillPoly(L, grey(6, ga));
        fillPoly(Rr, grey(6, ga));
        strokePoly(L, lw * 0.85f, grey(235, ga));
        strokePoly(Rr, lw * 0.85f, grey(235, ga));
        DrawLineEx(Q(-0.07f, -0.10f), Q(0.07f, -0.10f), lw * 0.85f, grey(235, ga));   // bridge
        // A light across the lenses.
        if (glint > 0.0f && glint < 1.0f) {
            const float x = -off - lwid / R / 2 + (2 * off + lwid / R) * glint;
            for (const auto* lens : {&L, &Rr}) {
                const float lx0 = (*lens)[0].x, lx1 = (*lens)[1].x;
                const Vector2 p = Q(x, 0);
                if (p.x < std::min(lx0, lx1) || p.x > std::max(lx0, lx1)) continue;
                DrawLineEx(Q(x - 0.06f, 0.11f), Q(x + 0.06f, -0.11f), lw * 1.4f, grey(255, ga * 0.9f));
            }
        }
    }
}

// ── CLASSIC: "Pr1nted presents" ─────────────────────────────────────────────
void Game::drawSplashPresents(Rectangle r, float t, float total) {
    const float out = clamp01((t - (total - 0.7f)) / 0.7f);   // the last 0.7 s reveals the menu
    DrawRectangleRec(r, ColorAlpha(BLACK, 1.0f - out));
    const float a = 1.0f - out;
    const float R = std::max(26.0f, std::min(r.width, r.height) * 0.085f);
    const Vector2 c{r.x + r.width / 2, r.y + r.height * 0.44f};
    // The hat is set down, the sunglasses slide in beside it, a glint.
    drawPr1ntedMark(c, R, a, t / 0.6f, (t - 0.6f) / 0.4f, (t - 1.2f) / 0.45f);
    // "Pr1nted presents", typed out under it.
    const char* line = "Pr1nted presents";
    const int fs = std::max(20, (int)(r.width / 34));
    const int n = (int)std::strlen(line);
    const int shown = std::clamp((int)((t - 0.9f) / 0.045f), 0, n);
    const int full = MeasureText(line, fs);
    const std::string part(line, (size_t)shown);
    const int tx = (int)(r.x + r.width / 2) - full / 2;
    const int ty = (int)(c.y + R * 1.0f);
    DrawText(part.c_str(), tx, ty, fs, ColorAlpha(WHITE, a));
    if (shown < n || std::fmod(t, 0.8f) < 0.4f) {
        const int cx = tx + MeasureText(part.c_str(), fs) + 4;
        if (t > 0.9f && t < total - 0.9f) DrawRectangle(cx, ty, std::max(2, fs / 10), fs, ColorAlpha(WHITE, a * 0.8f));
    }
}

// ── NEW DOCTRINE: the mark, then O.D. opening into the name ────────────────
void Game::drawSplashOD(Rectangle r, float t, float total) {
    const float out = clamp01((t - (total - 0.6f)) / 0.6f);
    DrawRectangleRec(r, ColorAlpha(Color{8, 10, 14, 255}, 1.0f - out));
    const float a = 1.0f - out;
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mid{r.x + r.width / 2, r.y + r.height / 2};

    // 0 - 1.5 s: the mark and the credit, smaller and quicker than Classic's.
    if (t < 1.7f) {
        const float fade = 1.0f - clamp01((t - 1.35f) / 0.35f);
        const float R = std::max(22.0f, std::min(r.width, r.height) * 0.06f);
        const Vector2 c{mid.x, mid.y};
        drawPr1ntedMark(c, R, a * fade, t / 0.45f, (t - 0.45f) / 0.3f, (t - 0.9f) / 0.4f);
        const char* by = "Pr1nted presents";
        const int fs = std::max(16, (int)(r.width / 52));
        DrawText(by, (int)mid.x - MeasureText(by, fs) / 2, (int)(c.y + R * 1.0f), fs,
                 ColorAlpha(Color{200, 206, 214, 255}, a * fade * clamp01((t - 0.5f) / 0.3f)));
        return;
    }

    // From 1.7 s: "O.D." -- two letters and their stops -- then each letter
    // opens into its word: O into Open, D into Doctrines.
    const float u = t - 1.7f;
    const int fs = std::max(48, (int)(r.height / 6));
    const float letters = easeOut(u / 0.35f);                 // the letters arrive
    const float open = easeInOut((u - 0.55f) / 0.7f);         // and open
    const float dots = 1.0f - clamp01((u - 0.45f) / 0.25f);   // the stops go as they open

    // TRACKED: drawn a glyph at a time with air between them. Measured and
    // drawn whole, the pieces ran together into one block of letters.
    const float track = fs * 0.12f;
    auto widthOf = [&](const char* str) {
        float w = 0;
        for (const char* q = str; *q; ++q) { const char ch[2] = {*q, 0}; w += MeasureText(ch, fs) + track; }
        return w;
    };
    auto drawSpaced = [&](const char* str, float x, float y, Color col) {
        for (const char* q = str; *q; ++q) {
            const char ch[2] = {*q, 0};
            DrawText(ch, (int)x, (int)y, fs, col);
            x += MeasureText(ch, fs) + track;
        }
    };
    const float wO = widthOf("O"), wD = widthOf("D"), wDot = widthOf(".");
    const float wPen = widthOf("pen"), wOct = widthOf("octrines");
    // Closed: "O.D." centred. Open: "OpenDoctrines" centred.
    const float closedW = wO + wDot + wD + wDot - track;
    const float openW = wO + wPen + wD + wOct - track;
    const float w = closedW + (openW - closedW) * open;
    const float x0 = mid.x - w / 2;
    const float y = mid.y - fs / 2.0f + (1.0f - letters) * fs * 0.25f;
    const Color white = ColorAlpha(WHITE, a * letters);
    const Color acc = ColorAlpha(accent, a * letters);

    // O, then what grows out of it: "pen" while open, the stop while not.
    drawSpaced("O", x0, y, acc);
    float x = x0 + wO;
    const float gap1 = wDot + (wPen - wDot) * open;
    if (dots > 0.0f) drawSpaced(".", x, y, ColorAlpha(accent, a * letters * dots));
    if (open > 0.0f) {
        BeginScissorMode((int)x, (int)(y - fs * 0.2f), (int)std::ceil(gap1), (int)(fs * 1.4f));
        drawSpaced("pen", x - (1.0f - open) * wPen * 0.6f, y, ColorAlpha(accent, a * open));
        EndScissorMode();
    }
    x += gap1;
    drawSpaced("D", x, y, white);
    x += wD;
    const float gap2 = wDot + (wOct - wDot) * open;
    if (dots > 0.0f) drawSpaced(".", x, y, ColorAlpha(WHITE, a * letters * dots));
    if (open > 0.0f) {
        BeginScissorMode((int)x, (int)(y - fs * 0.2f), (int)std::ceil(gap2), (int)(fs * 1.4f));
        drawSpaced("octrines", x - (1.0f - open) * wOct * 0.6f, y, ColorAlpha(WHITE, a * open));
        EndScissorMode();
    }
    // A rule drawing itself under the name once it is whole.
    const float rule = easeOut((u - 1.2f) / 0.45f);
    if (rule > 0.0f) {
        const float rw = openW * rule;
        DrawRectangleRec({mid.x - rw / 2, y + fs * 1.12f, rw, std::max(2.0f, fs / 22.0f)}, ColorAlpha(accent, a));
    }
}

float Game::splashTotal() const {
    if (m_menuRt)
        if (const odmenu::Screen* s = m_menuRt->theme().screen("splash"); s && s->durationMs)
            return std::clamp(*s->durationMs / 1000.0f, 0.5f, 8.0f);
    return kDefaultSplash;
}
