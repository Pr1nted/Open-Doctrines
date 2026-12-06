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

}  // namespace

// ── THE CREDIT ──────────────────────────────────────────────────────────────
//
// "Pr1nted presents", set in whatever face the theme's own wordmark is in, and
// opening the way the wordmark does: "P." first, then the P opens into
// "Pr1nted" and "presents" follows it in. A SplashFace measures and draws one
// character; both splashes give it the pixel wordmark (pixelFace).
namespace {
struct SplashFace {
    float (*width)(const void* ctx, const char* ch);
    void (*draw)(const void* ctx, const char* ch, float x, float y, Color c);
    const void* ctx;
};

float faceWidth(const SplashFace& f, const char* s) {
    float w = 0;
    for (const char* q = s; *q; ++q) { const char ch[2] = {*q, 0}; w += f.width(f.ctx, ch); }
    return w;
}
void faceDraw(const SplashFace& f, const char* s, float x, float y, Color c) {
    for (const char* q = s; *q; ++q) {
        const char ch[2] = {*q, 0};
        f.draw(f.ctx, ch, x, y, c);
        x += f.width(f.ctx, ch);
    }
}
// The pixel wordmark face: the font the Classic menu draws "OpenDoctrines" in,
// with the font's own spacing. The splash is ALWAYS in it, in every theme and
// whatever the UI font is set to -- it is the game's mark, not interface text.
struct Pixel { Font font; float fs, sp; };
Pixel pixelAt(const Font& def, float fs) {
    const Font& f = def.texture.id > 0 ? def : GetFontDefault();
    const float base = f.baseSize > 0 ? (float)f.baseSize : 10.0f;
    return Pixel{f, fs, fs / base};
}
SplashFace pixelFace(const Pixel& px) {
    return SplashFace{
        [](const void* c, const char* ch) {
            const auto* p = static_cast<const Pixel*>(c);
            return MeasureTextEx(p->font, ch, p->fs, p->sp).x + p->sp;
        },
        [](const void* c, const char* ch, float x, float y, Color col) {
            const auto* p = static_cast<const Pixel*>(c);
            DrawTextEx(p->font, ch, {std::floor(x), std::floor(y)}, p->fs, p->sp, col);
        },
        &px};
}

// t from 0: the letters arrive, open, and the second word comes in.
void drawCredit(const SplashFace& f, Vector2 mid, float fs, float t, float a, float pace, Color first, Color second) {
    const float letters = easeOut(t / (0.35f * pace));
    const float open = easeInOut((t - 0.55f * pace) / (0.7f * pace));
    const float dot = 1.0f - clamp01((t - 0.35f * pace) / (0.2f * pace));   // gone before the P opens
    const float word = easeOut((t - 1.15f * pace) / (0.45f * pace));
    const float wP = faceWidth(f, "P"), wDot = faceWidth(f, "."), wRest = faceWidth(f, "r1nted");
    const float wSp = faceWidth(f, " "), wWord = faceWidth(f, "presents");
    // Centred on what is showing: "P.", then "Pr1nted", then the whole line.
    const float closedW = wP + wDot;
    const float w = closedW + (wP + wRest - closedW) * open + (wSp + wWord) * word;
    const float x0 = mid.x - w / 2;
    const float y = mid.y - fs / 2 + (1.0f - letters) * fs * 0.25f;
    faceDraw(f, "P", x0, y, ColorAlpha(first, a * letters));
    const float x = x0 + wP;
    if (dot > 0.0f) faceDraw(f, ".", x, y, ColorAlpha(first, a * letters * dot));
    const float gap = wDot + (wRest - wDot) * open;
    if (open > 0.0f) {
        BeginScissorMode((int)x, (int)(y - fs * 0.2f), (int)std::ceil(gap), (int)(fs * 1.4f));
        faceDraw(f, "r1nted", x - (1.0f - open) * wRest * 0.6f, y, ColorAlpha(first, a * open));
        EndScissorMode();
    }
    if (word > 0.0f)
        faceDraw(f, "presents", x + gap + wSp + (1.0f - word) * fs * 0.4f, y, ColorAlpha(second, a * word));
}
}  // namespace

// ── CLASSIC: "Pr1nted presents" in the pixel wordmark ───────────────────────
void Game::drawSplashPresents(Rectangle r, float t, float total) {
    const float out = clamp01((t - (total - 0.7f)) / 0.7f);   // the last 0.7 s reveals the menu
    DrawRectangleRec(r, ColorAlpha(BLACK, 1.0f - out));
    float fs = std::max(28.0f, std::floor(r.width / 22.0f));
    auto fit = [&](float size) {
        const Pixel px = pixelAt(m_defaultFont, size);
        return MeasureTextEx(px.font, "Pr1nted presents", size, px.sp).x + px.sp;
    };
    while (fs > 18 && fit(fs) > r.width - 40) fs -= 2;
    const Pixel px = pixelAt(m_defaultFont, fs);
    const SplashFace face = pixelFace(px);
    drawCredit(face, {r.x + r.width / 2, r.y + r.height / 2}, fs, t, 1.0f - out, 1.0f,
               hexToColor(m_config.accent()), WHITE);
}

// ── NEW DOCTRINE: the credit, then O.D. opening into the name ──────────────
void Game::drawSplashOD(Rectangle r, float t, float total) {
    const float out = clamp01((t - (total - 0.6f)) / 0.6f);
    DrawRectangleRec(r, ColorAlpha(Color{8, 10, 14, 255}, 1.0f - out));
    const float a = 1.0f - out;
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mid{r.x + r.width / 2, r.y + r.height / 2};

    // 0 - 1.7 s: the credit, opening the way the name is about to, in the
    // pixel wordmark, quicker than Classic's.
    if (t < 1.7f) {
        const float fade = 1.0f - clamp01((t - 1.35f) / 0.35f);
        const int cfs = std::max(26, (int)(r.height / 13));
        const Pixel px = pixelAt(m_defaultFont, (float)cfs);
        const SplashFace face = pixelFace(px);
        drawCredit(face, mid, (float)cfs, t, a * fade, 0.55f, accent, Color{200, 206, 214, 255});
        return;
    }

    // From 1.7 s: "O.D." -- two letters and their stops -- then each letter
    // opens into its word: O into Open, D into Doctrines.
    const float u = t - 1.7f;
    const int fs = std::max(48, (int)(r.height / 6));
    const float letters = easeOut(u / 0.35f);                 // the letters arrive
    const float open = easeInOut((u - 0.55f) / 0.7f);         // and open
    const float dots = 1.0f - clamp01((u - 0.45f) / 0.25f);   // the stops go as they open

    // A glyph at a time in the pixel wordmark, with the font's own air between
    // them: measured and drawn whole, the pieces ran together into one block.
    const Pixel px = pixelAt(m_defaultFont, (float)fs);
    const SplashFace face = pixelFace(px);
    const float track = px.sp;
    auto widthOf = [&](const char* str) { return faceWidth(face, str); };
    auto drawSpaced = [&](const char* str, float x, float y, Color col) { faceDraw(face, str, x, y, col); };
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
