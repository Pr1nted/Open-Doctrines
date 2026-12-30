// The menu's weather, on the days that have any: see MenuWeather.h for what it
// does and data/splashes.json for when. This file is the game's half -- which
// parts of the menu it can lie on, and what it looks like.
//
// It is drawn in two halves. Behind the menu go the far flakes; in front of it the near ones and whatever has
// settled on the menu itself, because a button painted over its own snow has
// none. Screens other than the main menu draw all of it behind: they are full
// of things to read.
#include "Game.h"
#include "GameInternals.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

void Game::addWeatherLedge(const std::string& name, Rectangle r, bool catches, bool hangs, float deepest) {
    if (m_weather.kind() == odweather::Kind::None || m_menuIntro < 1.0f || r.width < 1.0f) return;
    odweather::Ledge l;
    l.id = odweather::ledgeId(name);
    l.x = r.x; l.top = r.y; l.w = r.width; l.bottom = r.y + r.height;
    l.catches = catches && r.y > 16.0f;     // a panel up against the top has no top
    l.hangs = hangs && r.y + r.height < (float)m_screenH - 16.0f;
    l.deepest = deepest;
    m_weatherLedges.push_back(l);
}

// A ledge for every letter, at the height of its ink: snow lies on an "e" lower
// than on a "D".
void Game::addWeatherWord(const std::string& name, const Font& font, const char* text,
                          Vector2 at, float size, float spacing) {
    if (m_weather.kind() == odweather::Kind::None || font.baseSize <= 0) return;
    const float k = size / (float)font.baseSize;
    float x = at.x;
    for (int i = 0; text[i]; ++i) {
        const int g = GetGlyphIndex(font, text[i]);
        const GlyphInfo& info = font.glyphs[g];
        const Image& im = info.image;
        int left = im.width, right = -1, top = im.height, bottom = -1;
        for (int py = 0; im.data && py < im.height; ++py)
            for (int px = 0; px < im.width; ++px) {
                const Color c = GetImageColor(im, px, py);
                if (c.a < 100 || (im.format == PIXELFORMAT_UNCOMPRESSED_GRAYSCALE && c.r < 100)) continue;
                left = std::min(left, px); right = std::max(right, px);
                top = std::min(top, py);   bottom = std::max(bottom, py);
            }
        if (right < 0) { left = 0; right = (int)font.recs[g].width - 1; top = 0; bottom = font.baseSize - 1; }
        addWeatherLedge(name + std::to_string(i),
                        {x + (float)(info.offsetX + left) * k, at.y + (float)(info.offsetY + top) * k,
                         (float)(right - left + 1) * k, (float)(bottom - top + 1) * k});
        x += (info.advanceX > 0 ? (float)info.advanceX : font.recs[g].width) * k + spacing;
    }
}

void Game::updateFallingParticles() {
    if (m_weather.kind() == odweather::Kind::None) return;
    // Taken, not copied: a screen that names no ledges has none.
    std::vector<odweather::Ledge> ledges;
    ledges.swap(m_weatherLedges);
    if (m_config.reduceMotion) return;
    const Vector2 mouse = getMouse();
    const bool here = mouse.x > 0 && mouse.y > 0 && mouse.x < m_screenW - 1 && mouse.y < m_screenH - 1;
    // OD_SPLASH_WARMUP=<seconds>: that much weather up front, to look at a drift
    // without waiting for one. Over twenty frames, since the menu slides in.
    static const float warmup = [] { const char* s = std::getenv("OD_SPLASH_WARMUP");
                                     return s ? std::clamp((float)std::atof(s), 0.0f, 900.0f) : 0.0f; }();
    static int warmFrames = warmup > 0.0f ? 20 : 0;
    if (warmFrames > 0 && !ledges.empty()) {
        --warmFrames;
        for (float t = 0; t < warmup / 20.0f; t += 1.0f / 30.0f)
            m_weather.step(1.0f / 30.0f, (float)m_screenW, (float)m_screenH, ledges, 0, 0, false);
    }
    m_weather.step(GetFrameTime(), (float)m_screenW, (float)m_screenH, ledges, mouse.x, mouse.y, here);
}

namespace {

void drawMote(const odweather::Mote& m, bool snow) {
    const unsigned char a = (unsigned char)(std::min(1.0f, m.age * 2.0f) * (m.front ? 225.0f : 130.0f));
    const Color c{m.r, m.g, m.b, a};
    if (snow) { DrawPoly({m.x, m.y}, 6, m.size, 0.0f, c); return; }
    // Paper turning over as it falls: its height goes to nothing and back.
    const float turn = std::fabs(std::cos(m.age * 5.0f + m.spin));
    const Rectangle r{m.x, m.y, m.size * 2.0f, std::max(0.8f, m.size * 1.2f * turn)};
    DrawRectanglePro(r, {r.width * 0.5f, r.height * 0.5f}, m.spin * RAD2DEG, c);
}

void drawSnow(const odweather::Pile& p) {
    const int n = (int)p.snow.size();
    const float cw = p.at.w / (float)n;
    auto edge = [&](int i) {
        if (i <= 0) return p.snow.front() * 0.5f;
        if (i >= n) return p.snow.back() * 0.5f;
        return (p.snow[(size_t)i - 1] + p.snow[(size_t)i]) * 0.5f;
    };
    for (int i = 0; i < n; ++i) {
        const float a = edge(i), b = edge(i + 1);
        if (a < 0.35f && b < 0.35f) continue;
        const float x0 = p.at.x + (float)i * cw, x1 = x0 + cw, y = p.at.top;
        const Color body{214, 226, 243, 255};
        DrawTriangle({x0, y - a}, {x0, y}, {x1, y}, body);
        DrawTriangle({x0, y - a}, {x1, y}, {x1, y - b}, body);
        DrawLineEx({x0, y - a}, {x1, y - b}, std::min(2.0f, 0.6f + std::max(a, b) * 0.3f), Color{247, 250, 255, 255});
    }
}

void drawScraps(const odweather::Pile& p) {
    for (const odweather::Scrap& s : p.scraps) {
        // Lying down: nearly flat, each a little off it in its own way.
        const Rectangle r{p.at.x + s.x, p.at.top - s.y - 0.8f, s.size * 2.0f, std::max(1.4f, s.size * 0.6f)};
        DrawRectanglePro(r, {r.width * 0.5f, r.height * 0.5f}, std::sin(s.spin * 3.0f) * 20.0f,
                         Color{s.r, s.g, s.b, 245});
    }
}

// Lighter than a bat: the menu behind it is nearly black.
constexpr Color kBatWing{150, 124, 180, 255}, kBatBody{186, 162, 214, 255};

void drawBat(const odweather::Bat& b) {
    const float s = b.size;
    // raylib draws one winding only, and a mirrored wing has the other.
    auto tri = [](Vector2 p, Vector2 q, Vector2 r, Color c) {
        if ((q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x) > 0) std::swap(q, r);
        DrawTriangle(p, q, r, c);
    };
    if (b.roosting) {
        // Upside down in its own wings, swinging a little.
        const float sway = std::sin(b.phase) * 0.5f;
        const float x = b.x, y = b.y;
        tri({x - s * 0.62f, y + s * 0.5f}, {x + s * 0.62f, y + s * 0.5f}, {x + sway, y + s * 2.3f}, kBatWing);
        tri({x - s * 0.62f, y + s * 0.5f}, {x, y - 0.5f}, {x + s * 0.62f, y + s * 0.5f}, kBatWing);
        const float hy = y + s * 2.1f, hx = x + sway;
        tri({hx - s * 0.4f, hy}, {hx - s * 0.05f, hy}, {hx - s * 0.36f, hy + s * 0.75f}, kBatBody);
        tri({hx + s * 0.4f, hy}, {hx + s * 0.05f, hy}, {hx + s * 0.36f, hy + s * 0.75f}, kBatBody);
        DrawPoly({hx, hy}, 8, s * 0.4f, 0.0f, kBatBody);
        return;
    }
    const float beat = std::sin(b.phase);
    for (float side : {-1.0f, 1.0f}) {
        const Vector2 shoulder{b.x + side * s * 0.25f, b.y - s * 0.1f};
        const Vector2 wrist{b.x + side * s * 1.15f, b.y - s * (0.35f + 0.75f * beat)};
        const Vector2 tip{b.x + side * s * 2.3f, b.y - s * (0.05f + 0.95f * beat)};
        const Vector2 mid{b.x + side * s * 1.35f, b.y + s * (0.35f - 0.3f * beat)};
        const Vector2 hip{b.x + side * s * 0.2f, b.y + s * 0.5f};
        tri(shoulder, wrist, hip, kBatWing);
        tri(wrist, mid, hip, kBatWing);
        tri(wrist, tip, mid, kBatWing);
        tri({b.x + side * s * 0.4f, b.y - s * 0.3f}, {b.x, b.y - s * 0.4f},
            {b.x + side * s * 0.38f, b.y - s * 0.95f}, kBatBody);
    }
    DrawEllipse((int)std::lround(b.x), (int)std::lround(b.y), s * 0.36f, s * 0.62f, kBatBody);
}

}  // namespace

void Game::drawFallingParticles(bool front) {
    using odweather::Kind;
    if (m_weather.kind() == Kind::None || m_config.reduceMotion) return;
    const bool split = m_currentScreen == SCREEN_MENU && !m_inSettings && !m_menuEditorOpen;
    if (front && !split) return;
    auto mine = [&](bool isFront) { return !split || isFront == front; };

    const bool snow = m_weather.kind() == Kind::Snow;
    for (const auto& [id, p] : m_weather.piles()) {
        if (!mine(true)) continue;
        if (snow) drawSnow(p);
        else if (m_weather.kind() == Kind::Confetti) drawScraps(p);
    }
    for (const odweather::Mote& m : m_weather.motes())
        if (mine(m.front)) drawMote(m, snow);
    for (const odweather::Bat& b : m_weather.bats())
        if (mine(true)) drawBat(b);
}
