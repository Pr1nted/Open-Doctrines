#include "Game.h"
#include "Theme.h"   // a menu theme's chrome (force-included in the client, not the server)
#include "rlgl.h"
#include "menu/MenuRuntime.h"
#include "DateSystems.h"
#include <filesystem>
#include "util/LoadLog.h"
#include "Palette.h"
#include "ai/AISystem.h"   // s_scriptedControl, for startBenchSeat
#include "TextInput.h"
#include <cstring>
#include "Audio.h"
#include "GameInternals.h"
#include "mods/ModManager.h"
#include "mods/ModUpdates.h"
#include "GameUpdates.h"
#include "OdState.h"
#include "ScriptEngine.h"
#include "OdFile.h"
#include "i18n/Locale.h"
#include "SaveManager.h"
#include "miniz.h"
#include "miniz_zip.h"
#include "Keybinds.h"
#include "Game_Gdtl.h"
#include "Feedback.h"   // feedback::kSupportUrl, for the Community menu's Ko-fi entry
#include "raymath.h"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <string>
#include <cstdio>
#include <fstream>
#ifdef _WIN32
#include <direct.h>
#endif
#include <sys/stat.h>
#ifndef _WIN32
#endif
#include <ctime>
#include "util/OpenLink.h"
#include "Access.h"
#include "Theme.h"
#include "map/RasterScale.h"
#include "Usage.h"

namespace {

// Whether this build has a desktop to quit to.
//
// FALSE ON THE WEB, and everything that offers to leave the game asks this
// first. Leaving in a browser means closing the tab, which the page cannot do
// for you: all the game can do is stop its own frame loop, which leaves the
// canvas frozen on whatever it drew last with no way back but a reload. So the
// button and the Escape shortcut did not quit anything -- they broke the page,
// and looked like a crash while doing it.
#ifdef __EMSCRIPTEN__
constexpr bool kCanQuitToDesktop = false;
#else
constexpr bool kCanQuitToDesktop = true;
#endif

// Where the menu's top-right icons sit.
//
// Here rather than in each of the two functions that need them, because the
// drawing and the click handling work in different places and have to agree on
// the same rectangles -- and now also on how many there are.
constexpr int kMenuIconSize = 36;

Rectangle menuQuitIconRect(int screenW, int dy) {
    return { (float)(screenW - 16 - kMenuIconSize), (float)(16 + dy),
             (float)kMenuIconSize, (float)kMenuIconSize };
}

// The gear takes the corner when there is no quit icon beside it, rather than
// staying put and leaving a hole where the X used to be.
Rectangle menuGearIconRect(int screenW, int dy) {
    const float rightmost = (float)(screenW - 16 - kMenuIconSize);
    return { kCanQuitToDesktop ? rightmost - 16 - kMenuIconSize : rightmost,
             (float)(16 + dy), (float)kMenuIconSize, (float)kMenuIconSize };
}

// The language flag, immediately left of the gear.
//
// Not inside the settings list, or at least not only there: a player who does
// not read English cannot be asked to find "Settings" and then "Language" in a
// language they do not have. A flag in the corner is the one control on this
// screen that needs no words at all.
Rectangle menuLanguageIconRect(int screenW, int dy) {
    const Rectangle gear = menuGearIconRect(screenW, dy);
    return { gear.x - 16 - kMenuIconSize, gear.y, (float)kMenuIconSize, (float)kMenuIconSize };
}

// The collection, left of the language flag. An icon and not a menu row: the
// rows are numbered, and the web build's .odstate rows and the developer-only
// row at the end are addressed by those numbers.
Rectangle menuTrophyIconRect(int screenW, int dy) {
    const Rectangle lang = menuLanguageIconRect(screenW, dy);
    return { lang.x - 16 - kMenuIconSize, lang.y, (float)kMenuIconSize, (float)kMenuIconSize };
}

// The tutorial button, bottom right. Not in the list above it: a first-time
// player looking for help looks in the corner, and a menu entry between
// "Quick Start" and "Play Singleplayer" is something you only find if you
// were already reading every line.
Rectangle menuTutorialRect(int screenW, int screenH) {
    // WIDTH COMES FROM THE LABEL, not from a constant.
    //
    // 148 was measured against the English word and fits it. It does not fit
    // "الدرس التعليمي", which ran out of the left end of the button and over
    // the map -- and it is the button's LEFT edge that moves, because the
    // thing is pinned to the bottom-right corner, so the overflow lands in the
    // middle of the screen where it cannot be missed.
    //
    // The layout inside is fixed: the "?" sits 26 in from the left, the label
    // starts 22 after that, so the button is that offset plus the label plus
    // the same 26 of breathing room on the right.
    const float label = (float)MeasureText(T("Tutorial"), 19);
    const float w = std::max(148.0f, 26.0f + 22.0f + label + 26.0f);
    const float h = 44.0f, margin = 22.0f;
    return { (float)screenW - margin - w, (float)screenH - margin - h, w, h };
}

}  // namespace

// ────────────────────────────────────────────────────────────────────────────
// clearThumbCache
// ────────────────────────────────────────────────────────────────────────────

// ────────────────────────────────────────────────────────────────────────────
// initMenuBackground
// ────────────────────────────────────────────────────────────────────────────
void Game::initMenuBackground() {
    // Unload previous texture
    if (m_menuBgTex.id > 0) {
        UnloadTexture(m_menuBgTex);
        m_menuBgTex = {};
    }

    // Try loading from already-loaded m_landSea data first (set by loadFromODM)
    bool lsImgOwned = false;
    Image lsImg{};
    if (m_landSea.getImage().data != nullptr) {
        lsImg = m_landSea.getImage();
    } else if (m_menuBgSource.data != nullptr) {
        // Decoded once already. Every resize and every return to the menu
        // lands here, and each one used to decode the whole 8192x4096 map.
        lsImg = m_menuBgSource;
    } else {
        std::string landSeaPath = m_dataDir + "land_sea.png";
        struct stat st;
        if (stat(landSeaPath.c_str(), &st) == 0) {
            lsImg = LoadImage(landSeaPath.c_str());
            lsImgOwned = true;
        }
        // Fallback: a standalone copy of the same image, if one shipped.
        //
        // This exists for the web build, and it is the difference between a
        // menu that draws in a second and one that waits on a scenario. The
        // fallback below opens data/STDmaps/map.odmap purely to pull one PNG
        // out of it, and on the web that archive is no longer in the preload --
        // so reaching it would mean downloading a whole world to draw a
        // background. The web build stages this file instead (see the
        // ARCHIVE_EXTRACT step in CMakeLists.txt), extracted from that same
        // archive at build time, so the picture is identical and costs 150 KB
        // rather than a scenario. Absent everywhere else, where the archive is
        // already on disk and the fallback below is free.
        if (lsImg.data == nullptr) {
            std::string menuBgPath = m_dataDir + "menu_bg.png";
            struct stat mbSt;
            if (stat(menuBgPath.c_str(), &mbSt) == 0) {
                lsImg = LoadImage(menuBgPath.c_str());
                lsImgOwned = true;
            }
        }
        // Fallback: try loading land_sea.png from STDmaps/.odmap directly
        if (lsImg.data == nullptr) {
            std::string odmPath = m_dataDir + "STDmaps/map.odmap";
            struct stat odmSt;
            if (stat(odmPath.c_str(), &odmSt) == 0) {
                int dataSize = 0;
                unsigned char* zipData = LoadFileData(odmPath.c_str(), &dataSize);
                if (zipData) {
                    mz_zip_archive zip{};
                    if (mz_zip_reader_init_mem(&zip, zipData, dataSize, 0)) {
                        int idx = mz_zip_reader_locate_file(&zip, "land_sea.png", nullptr, 0);
                        if (idx >= 0) {
                            size_t sz = 0;
                            void* pngData = mz_zip_reader_extract_to_heap(&zip, idx, &sz, 0);
                            if (pngData && sz > 0) {
                                lsImg = LoadImageFromMemory(".png", (const unsigned char*)pngData, (int)sz);
                                lsImgOwned = true;
                            }
                            mz_free(pngData);
                        }
                        mz_zip_reader_end(&zip);
                    }
                    RL_FREE(zipData);
                }
            }
        }
    }
    // KEEP ONLY WHAT THE SILHOUETTE NEEDS. The source decodes to 128 MB of
    // RGBA to make a picture the height of the screen, and only its red
    // channel is ever read (the land test below). One channel at up to 4096
    // wide is 8 MB and still larger than any screen draws it. On a reduced
    // world (the small-memory platforms, map/RasterScale.h) narrower still:
    // their screens are 480 lines or fewer, and 8 MB is a tenth of a Wii.
    if (lsImgOwned && lsImg.data != nullptr) {
        Image small = ImageFromChannel(lsImg, 0);
        UnloadImage(lsImg);
        const int maxW = std::max(1024, 4096 / odmap::rasterDivisor());
        if (small.width > maxW) ImageResize(&small, maxW, (int)((long long)small.height * maxW / small.width));
        m_menuBgSource = small;
        lsImg = m_menuBgSource;
        lsImgOwned = false;
    }
    if (lsImg.data == nullptr) {
        // No land_sea.png available yet (will be loaded with first game)
        return;
    }

    // Resize to screen height (fills full vertical space)
    int bgH = m_screenH;
    float ratio = (float)bgH / lsImg.height;
    int bgW = (int)(lsImg.width * ratio);

    Image resized = ImageCopy(lsImg);
    ImageResize(&resized, bgW, bgH);

    // Create silhouette pixels
    Color* pixels = LoadImageColors(resized);
    m_menuBgPixelsW = bgW;
    m_menuBgPixelsH = bgH;
    m_menuBgLandPixels.resize(bgW * bgH, false);
    m_menuBgLandCoords.clear();

    Color* bgPixels = new Color[bgW * bgH];
    Color seaColor = {8, 14, 32, 255};
    Color landColor = {55, 58, 65, 255};
    for (int i = 0; i < bgW * bgH; ++i) bgPixels[i] = seaColor;

    for (int y = 0; y < bgH; ++y) {
        for (int x = 0; x < bgW; ++x) {
            int idx = y * bgW + x;
            bool isLand = pixels[idx].r > 128;
            m_menuBgLandPixels[idx] = isLand;
            if (isLand) {
                bgPixels[idx] = landColor;
                m_menuBgLandCoords.push_back({x, y});
            }
        }
    }
    m_menuBgLandCoords.shrink_to_fit();   // kept all session: drop push_back's slack

    // Create display texture
    Image bgImg{};
    bgImg.data = bgPixels;
    bgImg.width = bgW;
    bgImg.height = bgH;
    bgImg.mipmaps = 1;
    bgImg.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    m_menuBgTex = LoadTextureFromImage(bgImg);
    SetTextureFilter(m_menuBgTex, TEXTURE_FILTER_BILINEAR);
    m_menuBgTexW = bgW;
    m_menuBgTexH = bgH;

    UnloadImageColors(pixels);
    delete[] bgPixels;
    UnloadImage(resized);
    if (lsImgOwned) UnloadImage(lsImg);

    LoadLog() << "  Menu background: " << bgW << "x" << bgH
              << ", " << m_menuBgLandCoords.size() << " land pixels" << std::endl;
    m_menuBgInitScreenW = m_screenW;
    m_menuBgInitScreenH = m_screenH;
}

// ────────────────────────────────────────────────────────────────────────────
// drawMenuBackground
// ────────────────────────────────────────────────────────────────────────────
void Game::drawMenuBackground(bool dimmed) {
    if (m_menuBgTex.id > 0) {
        int bgW = m_menuBgTexW;
        int bgH = m_menuBgTexH;
        float scrollRatio = fmodf(m_menuBgScroll, (float)bgW) / (float)bgW;
        DrawTexturePro(m_menuBgTex,
            {0, 0, (float)bgW, (float)bgH},
            {-scrollRatio * m_screenW, (float)(m_screenH - bgH), (float)m_screenW, (float)bgH},
            {0, 0}, 0.0f, WHITE);
        DrawTexturePro(m_menuBgTex,
            {0, 0, (float)bgW, (float)bgH},
            {(1.0f - scrollRatio) * m_screenW, (float)(m_screenH - bgH), (float)m_screenW, (float)bgH},
            {0, 0}, 0.0f, WHITE);

        for (auto& p : m_menuParticles) {
            float sx = (p.tx / (float)bgW) * m_screenW - scrollRatio * m_screenW;
            float sy = m_screenH - bgH + p.ty;
            if (sx < -200) sx += m_screenW;
            if (sx > m_screenW + 200) sx -= m_screenW;
            if (sx < -200 || sx > m_screenW + 200) continue;

            float lifeRatio = p.lifetime > 0 ? std::min(1.0f, p.alpha / p.lifetime) : 0;
            float a = lifeRatio < 0.5f
                ? lifeRatio * 2.0f
                : (1.0f - lifeRatio) * 2.0f;
            unsigned char alpha = (unsigned char)(a * 160);
            float s = p.size;
            DrawCircleLines((int)sx, (int)sy, s, {255, 200, 100, alpha});
            DrawCircleLines((int)sx, (int)sy, s * 0.6f, {255, 160, 60, (unsigned char)(alpha * 0.6f)});
            if (lifeRatio < 0.3f) {
                float flashA = (1.0f - lifeRatio / 0.3f) * 200;
                DrawCircle((int)sx, (int)sy, s * 0.3f, {255, 220, 150, (unsigned char)flashA});
            }
        }

        // In front of the land and its explosions, behind the dimming: on a
        // dimmed menu the weather should dim with everything else rather than
        // floating over the top of a modal.
        drawFallingParticles();

        if (dimmed) {
            DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
        }
    }
}

// ────────────────────────────────────────────────────────────────────────────
// loadSplashes / the falling weather
// ────────────────────────────────────────────────────────────────────────────

void Game::loadSplashes() {
    m_splashes = {};
    m_splashLine.clear();
    m_splashFall.clear();

    std::ifstream f(m_dataDir + "splashes.json");
    if (f) {
        try {
            nlohmann::json j; f >> j;
            for (auto& l : j.value("any", nlohmann::json::array()))
                if (l.is_string()) m_splashes.any.push_back(l.get<std::string>());
            for (auto& o : j.value("occasions", nlohmann::json::array())) {
                odsplash::Occasion oc;
                oc.id   = o.value("id", "");
                oc.fall = o.value("fall", "");
                // "MM-DD", the only shape the file uses. A malformed one is
                // skipped rather than becoming 00-00, which would match nothing
                // and look like the occasion simply never fired.
                auto md = [](const std::string& v, int& M, int& D) {
                    if (v.size() != 5 || v[2] != '-') return false;
                    M = atoi(v.substr(0, 2).c_str());
                    D = atoi(v.substr(3, 2).c_str());
                    return M >= 1 && M <= 12 && D >= 1 && D <= 31;
                };
                if (!md(o.value("from", ""), oc.fromMonth, oc.fromDay)) continue;
                if (!md(o.value("to", ""),   oc.toMonth,   oc.toDay))   continue;
                for (auto& l : o.value("lines", nlohmann::json::array()))
                    if (l.is_string()) oc.lines.push_back(l.get<std::string>());
                m_splashes.occasions.push_back(std::move(oc));
            }
        } catch (...) {
            // A splash is decoration. A broken file costs the joke and nothing
            // else -- it must never be a reason the menu does not open.
            m_splashes = {};
        }
    }

    // TODAY, unless something says otherwise. OD_SPLASH_DATE=MM-DD forces a
    // date so the occasions can be SEEN without waiting for October -- which
    // is how the screenshots of them are taken, and how anyone editing the
    // file checks their line before shipping it.
    int month = 1, day = 1;
    if (const char* forced = std::getenv("OD_SPLASH_DATE");
        forced && strlen(forced) == 5 && forced[2] == '-') {
        month = atoi(std::string(forced).substr(0, 2).c_str());
        day   = atoi(std::string(forced).substr(3, 2).c_str());
    } else {
        std::time_t now = std::time(nullptr);
        if (std::tm* t = std::localtime(&now)) {
            month = t->tm_mon + 1;
            day   = t->tm_mday;
        }
    }

    // Seeded from the clock once, so the line holds for the whole launch.
    const uint32_t seed = (uint32_t)std::time(nullptr);
    m_splashLine = odsplash::pick(m_splashes, month, day, seed);
    m_splashFall = odsplash::fallFor(m_splashes, month, day);
}

void Game::updateFallingParticles() {
    if (m_splashFall.empty()) return;
    const float dt = GetFrameTime();

    // ── ALREADY FALLING WHEN THE MENU OPENS ──
    //
    // Spawning only from the top means the first two seconds of every visit
    // are an empty sky filling up, which reads as the effect starting rather
    // than as weather. So the first update seeds a screenful at random
    // heights and lets them continue from there.
    //
    // It is also what makes the effect photographable: the screenshot tour
    // captures at frame 30, about half a second in, by which time nothing
    // spawned from the top has travelled anywhere.
    if (!m_fallPrimed) {
        m_fallPrimed = true;
        for (int i = 0; i < 70; ++i) {
            spawnFallParticle();
            if (!m_fallParticles.empty()) {
                FallParticle& p = m_fallParticles.back();
                p.y = (float)(rand() % std::max(1, m_screenH));
                // Aged in proportion to how far down it already is, so the
                // fade-in does not restart for particles that are halfway home.
                p.age = 1.0f + (p.y / std::max(1, m_screenH)) * 4.0f;
            }
        }
    }

    for (auto it = m_fallParticles.begin(); it != m_fallParticles.end(); ) {
        it->age += dt;
        it->x += it->vx * dt;
        it->y += it->vy * dt;
        it->spin += it->spinRate * dt;
        // Off the bottom, or spent. Not wrapped: a wrapped particle drifts
        // into a column over time and the fall stops looking random.
        if (it->age > it->life || it->y > (float)m_screenH + 20.0f)
            it = m_fallParticles.erase(it);
        else ++it;
    }

    // A ceiling, because this runs on the menu of a machine that may also be
    // running four virtual machines.
    const size_t cap = 140;
    const float rate = (m_splashFall == "confetti") ? 34.0f : 22.0f;
    static float carry = 0.0f;
    carry += rate * dt;
    while (carry >= 1.0f && m_fallParticles.size() < cap) {
        carry -= 1.0f;
        spawnFallParticle();
    }
}

void Game::spawnFallParticle() {
    {
        FallParticle p{};
        p.x = (float)(rand() % std::max(1, m_screenW));
        p.y = -12.0f - (float)(rand() % 40);
        p.age = 0.0f;
        p.life = 14.0f;
        p.spin = (float)(rand() % 628) / 100.0f;
        if (m_splashFall == "snow") {
            p.vx = -14.0f + (float)(rand() % 28);
            p.vy = 26.0f + (float)(rand() % 34);
            p.size = 1.6f + (float)(rand() % 22) / 10.0f;
            p.spinRate = 0.0f;
            p.r = 235; p.g = 243; p.b = 255;
        } else if (m_splashFall == "confetti") {
            // The accent colour and two neighbours, so it belongs to the game
            // rather than looking like a stock party effect.
            static const unsigned char pal[5][3] = {
                {236, 199,  72}, {214,  92,  76}, { 92, 166, 214},
                {126, 196, 122}, {232, 232, 232}};
            const int k = rand() % 5;
            p.vx = -34.0f + (float)(rand() % 68);
            p.vy = 58.0f + (float)(rand() % 60);
            p.size = 3.0f + (float)(rand() % 30) / 10.0f;
            p.spinRate = -3.4f + (float)(rand() % 68) / 10.0f;
            p.r = pal[k][0]; p.g = pal[k][1]; p.b = pal[k][2];
        } else {                                    // bats
            p.vx = -26.0f + (float)(rand() % 52);
            p.vy = 34.0f + (float)(rand() % 40);
            p.size = 4.0f + (float)(rand() % 26) / 10.0f;
            p.spinRate = 0.0f;
            // A DUSK SILHOUETTE, NOT A BLACK ONE. The first version was
            // {24,20,32} -- the colour a bat actually is -- against a menu
            // that is nearly black, and the screenshot showed an empty sky.
            // Right instinct, wrong background.
            p.r = 178; p.g = 152; p.b = 205;
        }
        m_fallParticles.push_back(p);
    }
}

void Game::drawFallingParticles() {
    if (m_splashFall.empty()) return;
    for (const FallParticle& p : m_fallParticles) {
        // Fade in over the first second and out over the last two, so nothing
        // pops into or out of existence mid-screen.
        float a = 1.0f;
        if (p.age < 1.0f) a = p.age;
        else if (p.life - p.age < 2.0f) a = std::max(0.0f, (p.life - p.age) / 2.0f);
        const unsigned char alpha = (unsigned char)(a * 215.0f);
        const Color c{p.r, p.g, p.b, alpha};

        if (m_splashFall == "snow") {
            DrawCircleV({p.x, p.y}, p.size, c);
        } else if (m_splashFall == "confetti") {
            // A spinning rectangle, which reads as a tumbling paper square and
            // costs one draw call.
            Rectangle r{p.x, p.y, p.size * 2.2f, p.size};
            DrawRectanglePro(r, {r.width * 0.5f, r.height * 0.5f},
                             p.spin * 57.2958f, c);
        } else {
            // A bat: two arcs and a body. Wings beat with age rather than with
            // a global clock, so they are not all in step.
            const float beat = sinf(p.age * 7.0f + p.spin);
            const float w = p.size * 1.9f;
            const float h = p.size * (0.42f + 0.34f * beat);
            DrawTriangle({p.x, p.y}, {p.x - w, p.y - h}, {p.x - w * 0.45f, p.y + h * 0.5f}, c);
            DrawTriangle({p.x, p.y}, {p.x + w * 0.45f, p.y + h * 0.5f}, {p.x + w, p.y - h}, c);
            DrawCircleV({p.x, p.y}, p.size * 0.42f, c);
        }
    }
}

// ────────────────────────────────────────────────────────────────────────────
// updateMenuBackground
// ────────────────────────────────────────────────────────────────────────────
void Game::updateMenuBackground() {
    // ── Background scrolling ──
    float dt = GetFrameTime();
    m_menuBgScroll += dt * 30.0f; // scroll speed: 30 px/s

    updateFallingParticles();

    // ── Particle system ──
    for (auto it = m_menuParticles.begin(); it != m_menuParticles.end(); ) {
        it->alpha += dt;
        it->size = std::min(it->size + dt * 25.0f, it->maxSize);
        if (it->alpha > it->lifetime) {
            it = m_menuParticles.erase(it);
        } else {
            ++it;
        }
    }
    // Spawn chance per frame (~3% = roughly 2 per second at 60fps)
    if ((float)rand() / (float)RAND_MAX < 0.03f && !m_menuBgLandCoords.empty()) {
        int idx = rand() % (int)m_menuBgLandCoords.size();
        auto [px, py] = m_menuBgLandCoords[idx];
        int bgH = m_menuBgPixelsH;
        float sy = m_screenH - bgH + py;
        // Avoid very top bar area
        if (sy < 60) return;
        float sz = 8.0f + (rand() % 40) * 0.6f;
        BgParticle p;
        p.tx = (float)px;
        p.ty = (float)py;
        p.size = 2.0f;
        p.maxSize = sz;
        p.alpha = 0.0f;
        p.lifetime = 1.5f + (rand() % 10) * 0.2f;
        m_menuParticles.push_back(p);
    }
}

// ────────────────────────────────────────────────────────────────────────────
// loadCredits
// ────────────────────────────────────────────────────────────────────────────
void Game::loadCredits() {
    m_credits.clear();
    std::ifstream f(m_dataDir + "credits.txt");
    if (!f) { LoadLog() << "[CREDITS] File not found: data/credits.txt" << std::endl; return; }
    std::string line;
    while (std::getline(f, line)) {
        // Trim trailing whitespace
        while (!line.empty() && (line.back() == ' ' || line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        if (line.empty()) {
            m_credits.push_back({CreditEntry::SPACER, "", 40.0f});
            continue;
        }
        if (line[0] == '#') {
            m_credits.push_back({CreditEntry::ROLE, line.substr(1)});
        } else if (line[0] == '@') {
            m_credits.push_back({CreditEntry::NAME, line.substr(1)});
        } else if (line[0] == '$') {
            m_credits.push_back({CreditEntry::SMALL, line.substr(1)});
        } else if (line.find("---") != std::string::npos || line.find("---") != std::string::npos) {
            m_credits.push_back({CreditEntry::DIVIDER, ""});
        } else {
            // Treat unrecognized as name
            m_credits.push_back({CreditEntry::NAME, line});
        }
    }
    m_creditsLoaded = true;
    m_creditsScroll = 0.0f;
    LoadLog() << "[CREDITS] Loaded " << m_credits.size() << " entries" << std::endl;
}

// ────────────────────────────────────────────────────────────────────────────
// updateCredits
// ────────────────────────────────────────────────────────────────────────────
void Game::updateCredits() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "credits", "credits_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;
    float dt = GetFrameTime();
    m_creditsScroll += dt * m_creditsSpeed;

    // Close on ESC
    if (IsKeyPressed(KEY_ESCAPE))
        m_currentScreen = SCREEN_MENU;

    // Close on X button
    Vector2 mouse = getMouse();
    int xBtnSz = 36;
    Rectangle xBtn = {(float)(m_screenW - 16 - xBtnSz), 16, (float)xBtnSz, (float)xBtnSz};
    bool xHov = CheckCollisionPointRec(mouse, xBtn);
    if (xHov && clickReleasedHere())
        m_currentScreen = SCREEN_MENU;
}

// ────────────────────────────────────────────────────────────────────────────
// drawCredits
// ────────────────────────────────────────────────────────────────────────────
void Game::drawCredits() {
    // The theme's "credits" screen if it has one (Classic: the background, and
    // the body below over the whole window); else exactly that, directly.
    if (drawThemedScreen("credits")) return;
    drawMenuBackground();
    drawCreditsBody();
}

void Game::drawCreditsBody() {

    // Dim overlay so text is readable
    DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 160});

    // Precompute per-entry heights
    struct EntryH { float h; };
    std::vector<EntryH> entryHs;
    for (auto& e : m_credits) {
        float eh = 0;
        if (e.type == CreditEntry::ROLE) eh = 56;
        else if (e.type == CreditEntry::NAME) eh = 34;
        else if (e.type == CreditEntry::SMALL) eh = 28;
        else if (e.type == CreditEntry::DIVIDER) eh = 24;
        else if (e.type == CreditEntry::SPACER) eh = e.spacing;
        entryHs.push_back({eh});
    }
    float gap = (float)m_screenH; // gap between copies = one screen height to avoid duplicates

    int centerX = m_screenW / 2;

    // Compute how many copies to draw to fill the screen
    float copyH = gap;
    for (auto& eh : entryHs) copyH += eh.h;

    if (copyH <= 0) return;

    // Draw copies covering the screen — no wrapping, efficient range
    float baseY = (float)m_screenH - m_creditsScroll;
    float margin = copyH * 2.0f;
    int firstCopy = (int)floorf((-baseY - margin) / copyH);
    int lastCopy = (int)ceilf((-baseY + (float)m_screenH + margin) / copyH);
    for (int copy = firstCopy; copy <= lastCopy; ++copy) {
        float y = baseY + copy * copyH;
        for (size_t ei = 0; ei < m_credits.size(); ++ei) {
            auto& e = m_credits[ei];
            float eh = entryHs[ei].h;

            if (e.type == CreditEntry::ROLE) {
                int fs = 52;
                int tw = MeasureText(e.text.c_str(), fs);
                DrawText(e.text.c_str(), centerX - tw / 2, (int)(y + 4), fs, hexToColor(m_config.accent()));
            } else if (e.type == CreditEntry::NAME) {
                int fs = 24;
                int tw = MeasureText(e.text.c_str(), fs);
                DrawText(e.text.c_str(), centerX - tw / 2, (int)y, fs, WHITE);
            } else if (e.type == CreditEntry::SMALL) {
                int fs = 18;
                int tw = MeasureText(e.text.c_str(), fs);
                DrawText(e.text.c_str(), centerX - tw / 2, (int)y, fs, LIGHTGRAY);
            } else if (e.type == CreditEntry::DIVIDER) {
                DrawRectangle(centerX - 150, (int)y + 6, 300, 1, {160, 160, 170, 100});
            }
            // SPACER: nothing to draw, just advance y

            y += eh;
        }
    }

    // Close (X) button
    int xBtnSz = 36;
    Vector2 mouse = getMouse();
    Rectangle xBtn = {(float)(m_screenW - 16 - xBtnSz), 16, (float)xBtnSz, (float)xBtnSz};
    bool xHov = CheckCollisionPointRec(mouse, xBtn);
    Color xBg = xHov ? Color{255, 64, 64, 32} : BLANK;
    DrawRectangleRounded(xBtn, 0.2f, 8, xBg);
    int cx = (int)(xBtn.x + xBtnSz / 2);
    int cy = (int)(xBtn.y + xBtnSz / 2);
    Color xCol = xHov ? Color{255, 80, 80, 255} : Color{160, 160, 170, 200};
    DrawLine(cx - 8, cy - 8, cx + 8, cy + 8, xCol);
    DrawLine(cx + 8, cy - 8, cx - 8, cy + 8, xCol);

    // Hint
    DrawText(T("ESC to close"), 10, m_screenH - 24, 14, Color{80, 80, 90, 200});
}

// ────────────────────────────────────────────────────────────────────────────
// updateCommunityMenu
// ────────────────────────────────────────────────────────────────────────────
namespace {

/**
 * The Community menu's links, named once.
 *
 * The rectangles used to be computed twice -- once in updateCommunityMenu() to
 * decide what was clicked and once in drawCommunityMenu() to paint it -- from
 * two copies of the same arithmetic. That is fine until somebody adds a button,
 * which is when the copies disagree and a click opens the link above the one
 * under the cursor. Adding two links is exactly that change, so the arithmetic
 * moved here and both callers ask for it.
 *
 * ORDER IS DELIBERATE. Discord first because this screen is called Community
 * and that is the community. itch.io second because it is where a rating goes,
 * and a rating is the single most useful thing a player who liked this can do.
 * The website third, the source fourth: both matter to fewer people.
 *
 * Ko-fi is last, and that is the point rather than an oversight. It is the only
 * entry here that asks the player for something instead of offering them
 * something, and a game that is free because its licence forbids anyone else
 * charging for it can afford to put the collection tin by the door rather than
 * in the hallway. It is also, with Steam having no donate button and itch's
 * "Donate" pricing reaching only the minority who download rather than play in
 * a tab, the one route to it that a browser player ever sees.
 */
/**
 * THE LABELS ARE A `const char*[]` OF THEIR OWN, AND THAT IS NOT TIDINESS.
 *
 * tools/i18n_extract.py collects any `const char* x[] = {...}` by SHAPE, so
 * these four reach data/lang/en.json the day they are written. It deliberately
 * does NOT read struct tables -- widening it to those once swept in WASM
 * signatures and permission ids -- so a `label` field inside CommunityLink
 * below would be invisible to it, and the first version of this change silently
 * DROPPED "Discord" and "GitHub" from the catalogue of all twenty-one
 * languages while adding neither of the new two.
 *
 * Nor can they be wrapped in T() here, which is the documented answer for a
 * struct table: this array is at namespace scope and is initialised before a
 * language is loaded, so T() at this point freezes English in. They are looked
 * up at draw time instead, which is when a language exists. See docs/i18n.md.
 */
const char* kCommunityLabels[] = {"Discord", "itch.io", "Website", "GitHub", "Ko-fi"};

struct CommunityLink {
    const char* url;
    const char* icon;       ///< file under data/icons/links/, or nullptr
    Color       bg, bgHover, border, borderHover;
};

const CommunityLink kCommunityLinks[] = {
    // The same invite the looking-for-a-game board sends people to; see
    // odlfg::kDiscordInvite for why it is one constant and not two literals.
    {odlfg::kDiscordInvite, "discord.png",
     {40, 35, 55, 220}, {60, 50, 80, 240}, {100, 80, 140, 200}, {130, 100, 180, 255}},
    {"https://pr1nted.itch.io/open-doctrines", "itch.png",
     {58, 34, 38, 220}, {84, 46, 52, 240}, {170, 92, 100, 200}, {220, 120, 130, 255}},
    {"https://opendoctrines.pages.dev", "website.png",
     {52, 45, 28, 220}, {74, 63, 38, 240}, {150, 130, 70, 200}, {200, 172, 90, 255}},
    {"https://github.com/Pr1nted/Open-Doctrines", "github.png",
     {35, 35, 45, 220}, {50, 50, 60, 240}, {110, 110, 130, 200}, {150, 150, 170, 255}},
    // Teal rather than Ko-fi's own coral: itch.io above is already the red
    // button on this screen, and two red buttons in one column is a misclick
    // waiting to happen on the one pair where the wrong click costs the player
    // money instead of a page load.
    {feedback::kSupportUrl, "kofi.png",
     {28, 46, 52, 220}, {40, 66, 74, 240}, {80, 150, 170, 200}, {110, 195, 220, 255}},
};
constexpr int kCommunityLinkCount = (int)(sizeof(kCommunityLinks) / sizeof(kCommunityLinks[0]));
// Two arrays indexed by the same i. A mismatch is a wrong label on a right
// link, which reads as a bug in the menu rather than in this file, so it is a
// compile error instead.
static_assert(sizeof(kCommunityLabels) / sizeof(kCommunityLabels[0]) == (size_t)kCommunityLinkCount,
              "every community link needs exactly one label");

constexpr int kCommBtnW = 260, kCommBtnH = 64, kCommGap = 14, kCommBackH = 48;

int communityTotalH() {
    return kCommBtnH * kCommunityLinkCount + kCommGap * (kCommunityLinkCount - 1) + kCommBackH + 30;
}
int communityStartY(int screenH) { return (screenH - communityTotalH()) / 2; }

Rectangle communityLinkRect(int i, int screenW, int screenH) {
    const int y = communityStartY(screenH) + i * (kCommBtnH + kCommGap);
    return {(float)(screenW / 2 - kCommBtnW / 2), (float)y, (float)kCommBtnW, (float)kCommBtnH};
}
Rectangle communityBackRect(int screenW, int screenH) {
    const int y = communityStartY(screenH)
                + kCommunityLinkCount * kCommBtnH + (kCommunityLinkCount - 1) * kCommGap + 30;
    return {(float)(screenW / 2 - 80), (float)y, 160, (float)kCommBackH};
}

}  // namespace

void Game::updateCommunityMenu() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "community", "community_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;
    Vector2 mouse = getMouse();

    if (clickReleasedHere()) {
        // OpenURL, not system("open ..."). `open` is a macOS command: on Windows
        // the shell wants `start`, on Linux `xdg-open`, and under Emscripten
        // system() is a stub that returns without doing anything at all. So this
        // menu -- the only route from the game to the community -- worked on the
        // one platform it was written on and silently did nothing on the three
        // that account for almost every player. raylib's OpenURL covers all four,
        // and is what every other link in this codebase already uses.
        for (int i = 0; i < kCommunityLinkCount; ++i) {
            if (CheckCollisionPointRec(mouse, communityLinkRect(i, m_screenW, m_screenH))) {
                odlink::open(kCommunityLinks[i].url);
                return;
            }
        }
        if (CheckCollisionPointRec(mouse, communityBackRect(m_screenW, m_screenH))) {
            Audio::get().playSfx("back");
            m_currentScreen = SCREEN_MENU;
        }
    }

    if (IsKeyPressed(KEY_ESCAPE))
        m_currentScreen = SCREEN_MENU;
}

// ────────────────────────────────────────────────────────────────────────────
// drawCommunityMenu
// ────────────────────────────────────────────────────────────────────────────
void Game::drawCommunityMenu() {
    // The theme's "community" screen if it has one (Classic: the background, and
    // the body below over the whole window); else exactly that, directly.
    if (drawThemedScreen("community")) return;
    drawMenuBackground();
    drawCommunityBody();
}

void Game::drawCommunityBody() {
    DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 160});

    // Loaded once, and from m_dataDir like every other asset. These were the
    // only paths in the game that assumed the process working directory was the
    // project root, so they could resolve from a source checkout and never from
    // the .app bundle, where the CWD is wherever the user launched it from.
    //
    // FileExists first, and the icon field may be null. All four icons ARE in
    // the repository now -- an older version of this comment said they were
    // not, which was true when it was written and quietly stopped being true --
    // but a data directory is a thing players edit, and raylib logs a WARNING
    // per failed LoadTexture. A button whose icon is missing falls back to its
    // text label and stays usable, which is the behaviour worth keeping
    // whatever the reason for the absence.
    static bool linkIconsTried = false;
    static Texture2D linkIcons[kCommunityLinkCount] = {};
    if (!linkIconsTried) {
        linkIconsTried = true;
        for (int i = 0; i < kCommunityLinkCount; ++i) {
            if (!kCommunityLinks[i].icon) continue;
            const std::string path = m_dataDir + "icons/links/" + kCommunityLinks[i].icon;
            if (FileExists(path.c_str())) linkIcons[i] = LoadTexture(path.c_str());
        }
    }

    const Vector2 mouse = getMouse();
    const int centerX = m_screenW / 2;
    const int fontSize = 22;

    const char* title = "Community";
    DrawText(title, centerX - MeasureText(title, 48) / 2,
             communityStartY(m_screenH) - 90, 48, hexToColor(m_config.accent()));

    for (int i = 0; i < kCommunityLinkCount; ++i) {
        const CommunityLink& L = kCommunityLinks[i];
        const Rectangle r = communityLinkRect(i, m_screenW, m_screenH);
        const bool hover = CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.15f, 8, hover ? L.bgHover : L.bg);
        DrawRectangleRoundedLines(r, 0.15f, 8, hover ? L.borderHover : L.border);

        if (linkIcons[i].id > 0) {
            const float scale = 32.0f / linkIcons[i].height;
            const float iw = linkIcons[i].width * scale;
            DrawTexturePro(linkIcons[i],
                {0, 0, (float)linkIcons[i].width, (float)linkIcons[i].height},
                {r.x + 16, r.y + (kCommBtnH - 32) / 2.0f, iw, 32}, {0, 0}, 0, WHITE);
        }
        const char* label = T(kCommunityLabels[i]);
        DrawText(label, centerX - MeasureText(label, fontSize) / 2,
                 (int)r.y + kCommBtnH / 2 - fontSize / 2, fontSize, hover ? WHITE : LIGHTGRAY);
    }

    {
        const Rectangle r = communityBackRect(m_screenW, m_screenH);
        const bool hover = CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.15f, 8, hover ? Color{70, 70, 80, 240} : Color{50, 50, 60, 220});
        DrawRectangleRoundedLines(r, 0.15f, 8, hover ? Color{150, 150, 170, 255} : Color{110, 110, 130, 200});
        DrawText(T("Back"), centerX - MeasureText(T("Back"), 22) / 2,
                 (int)r.y + (kCommBackH - 22) / 2, 22, hover ? WHITE : LIGHTGRAY);
    }

    DrawText(T("ESC to go back"), 10, m_screenH - 24, 14, Color{80, 80, 90, 200});
}

// ────────────────────────────────────────────────────────────────────────────
// drawMainMenu
// ────────────────────────────────────────────────────────────────────────────

Rectangle Game::tutorialButtonRect() const { return menuTutorialRect(m_screenW, m_screenH); }

void Game::drawMainMenu() {
    // The visual editor takes the whole screen while it is open.
    if (m_menuEditorOpen) { drawMenuEditor(); return; }
    if (menuPreviewFrame()) {   // OD_MENU_PREVIEW; see Game_MenuTheme.cpp
        drawMenuStyleButton();
        drawMenuDrawer();
        return;
    }

    // ── Intro animation (after the splash): title slides in from the left,
    //    buttons from the right, icons from above, everything fading up.
    //    Purely visual -- updateMainMenu() ignores input until it finishes,
    //    so the click rects never disagree with the drawn positions. Advanced
    //    HERE, once a frame, and not in drawMainMenuParts: a theme draws the
    //    parts in several calls, and each would otherwise step it again. ──
    if (m_menuIntro < 1.0f) {
        m_menuIntro += GetFrameTime() / 0.45f;
        if (m_menuIntro > 1.0f) m_menuIntro = 1.0f;
    }

    // THE THEME DRAWS THE MENU when it has a main screen (Classic does: every
    // part below, over the whole window, in the order they were always drawn).
    // A theme with no main screen gets the parts directly, which is the same.
    m_mainMenuPartArea.clear();
    if (m_menuRt && m_menuRt->hasScreen("main")) {
        if (m_menuRt->current() != "main") m_menuRt->enter("main");
        // A theme's own buttons take clicks only when the menu itself would --
        // not under a prompt, a panel or the intro (see updateMainMenu).
        const bool live = m_mainMenuInputLive;
        m_menuRt->update(GetFrameTime(), getMouse(), live && IsMouseButtonPressed(MOUSE_BUTTON_LEFT),
                         IsMouseButtonDown(MOUSE_BUTTON_LEFT), live && clickReleasedHere());
        m_menuRt->draw();
    } else {
        drawMenuBackground();
        drawMainMenuParts(Rectangle{0, 0, (float)m_screenW, (float)m_screenH}, MMP_ALL);
    }
    m_mainMenuInputLive = false;
    drawMainMenuOverlays();
}

bool Game::mainMenuPartArea(unsigned part, Rectangle& out) const {
    auto it = m_mainMenuPartArea.find(part);
    if (it == m_mainMenuPartArea.end()) return false;
    out = it->second;
    return true;
}

std::vector<int> Game::mainMenuRows() const {
    // Account is row 8; a theme that puts an Account button on the screen
    // (New Age's, at the foot of the column) takes it out of the list,
    // as long as one of those buttons is showing right now.
    bool themeAccount = false;
    for (const std::string& c : m_themeAccountConds)
        if (c.empty() || menuCondition(c)) { themeAccount = true; break; }
    std::vector<int> rows;
    for (int i = 0; i < MAIN_MENU_COUNT; ++i) {
        if (i == MAIN_MENU_COUNT - 1 && !isDeveloper()) continue;   // Admin: the developer queue
        if (i == 8 && themeAccount) continue;
        rows.push_back(i);
    }
    return rows;
}

// Which group a main-menu item belongs to, when a theme draws the list as
// buttons: 0 playing, 1 making, 2 the people behind it, 3 the files.
int Game::mainMenuGroup(int item) {
    return item <= 4 ? 0 : item <= 6 ? 1 : item <= 10 ? 2 : 3;
}

Game::MainMenuLayout Game::mainMenuLayout() const {
    MainMenuLayout L;
    if (m_mainItemSkin.on) L.fontSize = m_mainItemSkin.fontSize;
    L.items = mainMenuRows();
    L.count = (int)L.items.size();
    L.centerX = m_screenW / 2;
    // ── NARROW SCREENS ───────────────────────────────────────────────────
    //
    // The menu already shrinks its title to fit the HEIGHT it is given. It
    // never looked at the width, because on a desktop window there is always
    // enough -- and on a phone held upright there is not. An iPhone reports
    // about 400 logical points across, "OpenDoctrines" at 60pt wants 430, and
    // the title ran off both edges of the screen.
    //
    // The items are measured too, and in EVERY language: "Play Singleplayer"
    // fits where "Jogar em um jogador" or "Мультиплеєр өткізу" may not, and
    // the widest one is what has to fit.
    //
    // ONE COMPUTATION FOR DRAWING AND CLICKING. updateMainMenu used to redo
    // this with a fixed 30pt font and 50pt rows, so on a narrow screen -- the
    // case this block exists for -- the click rectangles were not the drawn
    // ones and a tap landed on the wrong item.
    int widest = 0;
    for (int i = 0; i < L.count; ++i)
        widest = std::max(widest, MeasureText(T(MAIN_MENU_ITEMS[L.items[i]]), L.fontSize));
    // 16 is the floor. Below that the list stops being a menu and starts
    // being a paragraph, and the answer is to turn the phone sideways.
    while (L.fontSize > 16 && widest > m_screenW - 32) {
        L.fontSize -= 2;
        widest = 0;
        for (int i = 0; i < L.count; ++i)
            widest = std::max(widest, MeasureText(T(MAIN_MENU_ITEMS[L.items[i]]), L.fontSize));
    }
    // The row height follows the type, or a 16pt list keeps 50pt gaps and
    // walks off the bottom of the screen.
    L.itemH = std::max(26, L.fontSize + 20);
    if (m_mainItemSkin.on) {
        // Buttons: the type, the padding round it, and the air between.
        const MainItemSkin& k = m_mainItemSkin;
        //
        // ROOM BETWEEN THE GROUPS, not between every row: playing, making,
        // the people, the files. The list is as airy as the theme asks where
        // the window allows it and tightens where it does not, so a 720-line
        // window still shows every row under the title.
        const int groups = L.count > 0 ? mainMenuGroup(L.items.back()) : 0;
        const int room = m_screenH - 210 - 140;
        int pad = k.pad;
        L.groupGap = k.pad + 8;
        auto tall = [&] { return L.count * (L.fontSize + 2 * pad + k.gap) + groups * L.groupGap; };
        while (tall() > room && L.groupGap > 6) --L.groupGap;
        while (tall() > room && pad > 4) --pad;
        L.itemH = L.fontSize + 2 * pad + k.gap;
        // Centred, every button is as wide as the widest label needs; set to
        // one side, they fill the column the theme gave them, edge to edge.
        const int fill = k.align != 0 ? m_screenW - 2 * kSkinMargin : 0;
        L.itemW = std::min(std::max({widest + 2 * k.pad + 12, k.minW, fill}), std::max(80, m_screenW - 32));
    }
    L.startY = m_screenH / 2 - (L.count * L.itemH) / 2 + 30;
    if (m_mainItemSkin.on) {
        const int tall = L.count * L.itemH + (L.count > 0 ? mainMenuGroup(L.items.back()) : 0) * L.groupGap;
        // Under the title rather than adrift in the middle of a tall window.
        L.startY = 210 + std::clamp((m_screenH - 320 - tall) / 3, 0, 70);
    }
    return L;
}

Rectangle Game::mainMenuItemRect(const MainMenuLayout& L, int i) const {
    const int y = L.startY + i * L.itemH + (m_mainItemSkin.on ? mainMenuGroup(L.items[i]) * L.groupGap : 0);
    if (!m_mainItemSkin.on) {
        const int tw = MeasureText(T(MAIN_MENU_ITEMS[L.items[i]]), L.fontSize);
        return {(float)(L.centerX - tw / 2 - 20), (float)(y - 5), (float)(tw + 40), (float)(L.itemH - 10)};
    }
    int align = m_mainItemSkin.align;
    if (menuMirrored() && align != 0) align = 3 - align;   // left <-> right
    const int x = align == 1 ? kSkinMargin : align == 2 ? m_screenW - kSkinMargin - L.itemW : L.centerX - L.itemW / 2;
    return {(float)x, (float)y, (float)L.itemW, (float)(L.itemH - m_mainItemSkin.gap)};
}

// One or more parts of the main menu, drawn as if `area` were the screen.
void Game::drawMainMenuParts(Rectangle area, unsigned parts) {
    for (unsigned b = 1; b <= MMP_ALL; b <<= 1)
        if (parts & b) m_mainMenuPartArea[b] = area;
    // AS IF THE AREA WERE THE SCREEN: the code below was written against
    // m_screenW/m_screenH and the window's origin, and keeping it that way is
    // what keeps Classic pixel-identical. The size is swapped for the call and
    // the origin moved with the matrix.
    ScreenScope scope(this, area);
    const float aoX = area.x, aoY = area.y;
    rlPushMatrix();
    rlTranslatef(aoX, aoY, 0);

    const MainMenuLayout ML = mainMenuLayout();
    int centerX = ML.centerX;
    const int fontSize = ML.fontSize;
    const int itemH = ML.itemH;

    float e = 1.0f - powf(1.0f - m_menuIntro, 3.0f); // ease-out cubic
    float a = e;                                     // group alpha
    int titleDX = (int)((1.0f - e) * -140.0f);
    int btnDX   = (int)((1.0f - e) *  140.0f);
    int iconDY  = (int)((1.0f - e) *  -60.0f);
    auto fade = [&](Color c) { return ColorAlpha(c, a * (c.a / 255.0f)); };

    // (The background is the theme's, or drawMainMenu's: not a part.)

    // ── Where the buttons are, decided before anything above them is drawn ──
    //
    // The header used to be drawn at fixed y -- title 80, subtitle 150, rule
    // 180 -- while the button block is centred on the window. Those two agree
    // only on a tall window. The block is 9 items of 50px, so its top sits at
    // h/2 - 195, and anything shorter than about 790px puts the first menu item
    // through "A Grand Strategy Game": 720p windows, laptops with browser
    // chrome, and the itch.io page, whose iframe is wider than it is tall. It
    // is the first thing anybody sees of this game and it has been overlapping
    // itself in the store embed.
    //
    // So the header is laid out in the room the buttons leave, and gives that
    // room up in the order it can most afford to: position first, then title
    // size, then the subtitle, then the rule.
    const int startY = ML.startY;
    const int headerAvail = startY - 16;        // 16px of air above item one

    int titleSize = m_mainHeaderSkin.on ? m_mainHeaderSkin.titleSize : 60;
    const int subSize = 20;
    const bool showSub  = headerAvail >= 130;
    const bool showRule = headerAvail >= 150;

    auto blockHeight = [&] {
        return titleSize + (showSub ? 8 + subSize : 0) + (showRule ? 10 + 2 : 0);
    };
    // 26 is the floor: a title too small to read is worse than a tight one.
    while (titleSize > 26 && 10 + blockHeight() > headerAvail) titleSize -= 2;
    // And the same for the width, with a lower floor -- a title that does not
    // fit is not tight, it is cut in half.
    //
    // The logo is always drawn in the PIXEL font, whatever the UI font is set
    // to: it is the game's wordmark, and the readable vector face made it look
    // like body text. So measure it in that same font, or the shrink-to-fit
    // would be computed against the wrong glyph widths.
    const Font& logoFont = m_defaultFont.texture.id > 0 ? m_defaultFont : GetFontDefault();
    const float logoBase = logoFont.baseSize > 0 ? (float)logoFont.baseSize : 10.0f;
    auto logoWidth = [&](int sz) {
        return MeasureTextEx(logoFont, "OpenDoctrines", (float)sz, sz / logoBase).x;
    };
    while (titleSize > 18 && logoWidth(titleSize) > m_screenW - 24)
        titleSize -= 2;

    // min(80, ...) keeps the original position wherever there is room for it,
    // so nothing moves on a window that was never broken.
    const int titleY = std::min(80, std::max(10, headerAvail - blockHeight()));
    const int subY   = titleY + titleSize + 8;
    const int ruleY  = subY + (showSub ? subSize + 10 : 0);

    if (parts & MMP_BACKDROP) {
    // Dark gradient behind title (top area)
    DrawRectangleGradientV(0, 0, m_screenW, std::max(200, ruleY + 20),
                           fade({0, 0, 0, 200}), {0, 0, 0, 0});
    // Dark gradient behind buttons (center area)
    int btnStartY = startY - 20;
    int btnEndY = btnStartY + ML.count * itemH + 40;
    DrawRectangleGradientV(0, btnStartY, m_screenW, btnEndY - btnStartY, fade({0, 0, 0, 180}), {0, 0, 0, 0});
    DrawRectangleGradientV(0, btnStartY, m_screenW, btnEndY - btnStartY, {0, 0, 0, 0}, fade({0, 0, 0, 180}));
    // Solid dark strip for readability
    DrawRectangle(centerX - 250, btnStartY, 500, btnEndY - btnStartY, fade({0, 0, 0, 100}));
    }

    if (parts & MMP_HEADER) {
    // Title -- the pixel wordmark, independent of the UI font choice.
    const char* title = "OpenDoctrines";
    const float titleSp = titleSize / logoBase;
    int titleW = (int)MeasureTextEx(logoFont, title, (float)titleSize, titleSp).x;
    // Where the title's middle is: the area's centre (Classic), or held to one
    // side by the theme -- the reading side, so mirrored in Arabic and Urdu.
    // The subtitle, the rule and the splash all hang off it.
    int hcx = centerX;
    int splashDir = 1;   // the splash runs off the title's right end, or (mirrored) its left
    if (m_mainHeaderSkin.on && m_mainHeaderSkin.align != 0) {
        int al = m_mainHeaderSkin.align;
        if (menuMirrored()) { al = 3 - al; }
        hcx = al == 1 ? m_mainHeaderSkin.pad + titleW / 2 : m_screenW - m_mainHeaderSkin.pad - titleW / 2;
        if (al == 2) splashDir = -1;
    }
    DrawTextEx(logoFont, title,
               {(float)(hcx - titleW / 2 + titleDX), (float)titleY},
               (float)titleSize, titleSp, fade(hexToColor(m_config.accent())));

    // ── The splash, in the Minecraft tradition ──
    //
    // Off the end of the title, tilted, pulsing. Drawn from the same slide-in
    // offset and group alpha as the title so it arrives WITH it rather than
    // sitting still while the title moves.
    //
    // It is allowed to be clipped away rather than shrink indefinitely: on a
    // narrow window the title itself is already down to its floor, and a
    // splash competing with it for the last forty pixels makes both unreadable.
    if (!m_splashLine.empty()) {
        // ── IT HAS TO FIT, AND ROTATED TEXT IS WIDER THAN ITS MEASURE ──
        //
        // The first guard allowed sw * 0.9, on the reasoning that tilting the
        // line brings its far end back. It does the opposite: rotating about
        // the left edge swings the end out, so the width needed is
        // w*cos(t) + h*sin(t) -- wider than w, for any tilt. A forty-character
        // Halloween line ran clean off the edge of the screen.
        //
        // Measured at the size the PULSE reaches, not the base size, or it
        // would fit for half of every second. Shrunk rather than clipped, and
        // below the floor not drawn at all: on a window that narrow the title
        // is already at its own floor and a joke beside it helps nobody.
        const float rad = 16.0f * 3.14159265f / 180.0f;

        // ── ANCHORED BY ITS OWN CENTRE ──
        //
        // DrawTextPro's `origin` is both the rotation pivot and the point the
        // position refers to, and this passed {0,0} -- the top-left corner.
        // So the pulse grew the line DOWN AND RIGHT out of a fixed corner
        // instead of breathing in place, which is visible as a twitch at the
        // start of the text rather than a pulse of the whole line. Rotation
        // had the same corner problem: the far end swung, the near end did
        // not.
        //
        // Centre origin fixes both. `anchor` is then the middle of the line
        // and does not move, so every size the pulse passes through is drawn
        // around the same point.
        // ── THE CENTRE IS DERIVED FROM A PINNED LEFT END ──
        //
        // Anchoring the centre at a fixed point made the overlap depend on
        // how long the line is: "Trick or annex" sat squarely ON TOP of the
        // title's last letters while "Someone is always at war somewhere"
        // only grazed them, because a centred line grows both ways.
        //
        // So the LEFT END is the fixed thing -- the point where the splash
        // meets the title -- and the centre is worked out from it. Every
        // line, long or short, starts at the same place and runs off to the
        // right.
        //
        // From the BASE width, not the pulsed one. If the centre were
        // recomputed from the pulsing width it would slide left and right
        // once a second, which is the drift that makes a pulse look like a
        // wobble.
        // LOW ENOUGH TO CLEAR THE WORD, not to sit across it. 0.88 of the
        // title put the line through the middle of the last letters: the
        // shadow kept it readable but the title was not, which is the wrong
        // side of that trade. It hangs off the bottom-right corner now, and
        // the clamp below keeps the far end off the subtitle.
        const float leftX = (float)(hcx + titleDX) + (float)splashDir * (float)titleW * 0.42f;
        const float leftY = (float)titleY + (float)titleSize * 1.12f;

        // ── IT HAS TO FIT, AND ROTATED TEXT IS WIDER THAN ITS MEASURE ──
        //
        // The first guard allowed sw * 0.9, on the reasoning that tilting the
        // line brings its far end back. It does the opposite: rotating swings
        // the end out, so the half-width needed is (w/2)cos(t) + (h/2)sin(t)
        // -- measured from the centre now that the centre is the pivot. A
        // forty-character Halloween line ran clean off the edge of the screen
        // when this was wrong.
        //
        // Measured at the size the PULSE reaches, not the base size, or it
        // would fit for half of every second. Shrunk rather than clipped, and
        // below the floor not drawn at all: on a window that narrow the title
        // is already at its own floor and a joke beside it helps nobody.
        auto fits = [&](int sz) {
            const float w = (float)MeasureText(m_splashLine.c_str(), sz);
            // Right end, from the pinned left end: leftX + w cos + (h/2) sin.
            if (splashDir < 0)   // mirrored: its far end runs off to the left
                return leftX - w * cosf(rad) - (float)sz * 0.5f * sinf(rad) > 10.0f;
            return leftX + w * cosf(rad) + (float)sz * 0.5f * sinf(rad)
                   < (float)m_screenW - 10.0f;
        };
        int splashSize = std::max(10, titleSize / 4);
        while (splashSize > 9 && !fits((int)(splashSize * 1.08f))) --splashSize;

        if (fits((int)(splashSize * 1.08f))) {
            // 2 Hz, between 1.0 and about 1.08 -- enough to catch the eye and
            // not enough to be motion anybody has to look away from.
            const float pulse = 1.0f + 0.08f * fabsf(odAccess::wave(3.2f));
            const float sz = (float)splashSize * pulse;
            const float sp = sz / 10.0f;

            // Recomputed per frame BECAUSE it is the pulsed size: a half-width
            // taken at the base size would drift the centre as the line grew.
            // The centre, from the BASE half-width, so it does not move as
            // the line pulses -- the whole point of the origin below.
            const float wBase = (float)MeasureText(m_splashLine.c_str(), splashSize);
            const float anchorX = leftX + (float)splashDir * wBase * 0.5f * cosf(rad);
            const float anchorY = leftY - wBase * 0.5f * sinf(rad);

            // Origin is the middle of the text AS DRAWN, so it is the pulsed
            // width that matters here rather than the base one.
            //
            // SCALED, NOT RE-MEASURED. This was MeasureText(line, (int)sz), and
            // the cast is the bug: sz pulses CONTINUOUSLY while (int)sz steps,
            // so the width used to centre the line jumped a whole glyph's worth
            // every time the pulse crossed an integer -- while DrawTextPro drew
            // the glyphs at the smooth float sz. The line therefore slid left
            // and right as it breathed, which is the opposite of what the
            // anchor above exists to guarantee.
            //
            // raylib advances each glyph by advanceX * fontSize/baseSize, so
            // the drawn width is linear in fontSize and the base measurement
            // scales to it exactly -- continuously, with no step.
            const float w = wBase * (sz / (float)splashSize);
            const Vector2 origin = {w * 0.5f, sz * 0.5f};

            // A SHADOW OF ITSELF, and it is load-bearing rather than
            // decorative: the line is the accent colour now and it overlaps
            // the title, which is also the accent colour. Without something
            // between them the two run together into one unreadable smear
            // wherever they cross. Offset with the size so it stays a shadow
            // at every title size instead of a fixed smudge.
            const float off = std::max(2.0f, sz * 0.14f);
            DrawTextPro(GetFontDefault(), m_splashLine.c_str(),
                        {anchorX + off, anchorY + off}, origin, -16.0f * (float)splashDir, sz, sp,
                        fade({0, 0, 0, 170}));
            DrawTextPro(GetFontDefault(), m_splashLine.c_str(),
                        {anchorX, anchorY}, origin, -16.0f * (float)splashDir, sz, sp,
                        fade(hexToColor(m_config.accent())));
        }
    }

    if (showSub) {
        const char* subtitle = T("A Grand Strategy Game");
        int subW = MeasureText(subtitle, subSize);
        // Under the title's start when the title is held to one side.
        const int al = !m_mainHeaderSkin.on || !m_mainHeaderSkin.align ? 0
                       : menuMirrored() ? 3 - m_mainHeaderSkin.align : m_mainHeaderSkin.align;
        const int sx = al == 1 ? hcx - titleW / 2 : al == 2 ? hcx + titleW / 2 - subW : hcx - subW / 2;
        DrawText(subtitle, sx + titleDX, subY, subSize, fade(Color{160, 160, 170, 255}));
    }

    // Decorative line
    if (showRule && !(m_mainHeaderSkin.on && m_mainHeaderSkin.align)) {
        int lineW = 300;
        DrawRectangle(hcx - lineW / 2 + titleDX, ruleY, lineW, 2, fade(ColorAlpha(hexToColor(m_config.accent()), 100.0f/255.0f)));
        DrawRectangle(hcx - lineW / 2 + 1 + titleDX, ruleY + 1, lineW - 2, 1, fade(Color{100, 90, 50, 60}));
    }

    }

    // Buttons
    // The rows shown (mainMenuRows): Admin and, under some themes, Account
    // are left out without renumbering the actions behind the others.
    const int count = ML.count;

    Vector2 mouse = getMouse();
    mouse.x -= aoX;
    mouse.y -= aoY;
    int hovered = -1;
    if (m_menuIntro >= 1.0f) {
        for (int i = 0; i < count; ++i)
            if (CheckCollisionPointRec(mouse, mainMenuItemRect(ML, i))) { hovered = i; break; }
    }

    // ── THE ANNOUNCEMENT BOARD ──
    //
    // To the RIGHT of the items, in the space the menu column leaves. Drawn
    // before them so a hover highlight is never painted over the board, and
    // skipped entirely when there is nothing to say -- an empty frame sitting
    // on the main menu for ever is worse than no board at all.
    //
    // On a narrow window there is no room beside the column and it is simply
    // not shown: a phone held upright has about four hundred points across and
    // the menu already fills them.
    if (parts & MMP_BOARD) {
        const int boardW = std::min(340, m_screenW / 3);
        const int boardX = centerX + 230 + btnDX;
        const int boardH = std::min(460, m_screenH - startY - 60);
        if (boardX + boardW <= m_screenW - 24 && boardH > 120)
            drawAnnouncementBoard(boardX, startY - 10, boardW, boardH, mouse,
                                  clickReleasedHere());
    }

    if ((parts & MMP_ITEMS) && m_mainItemSkin.on) {
        // ── AS BUTTONS (a theme's style; see MainItemSkin) ──
        for (int i = 0; i < count; ++i) {
            Rectangle r = mainMenuItemRect(ML, i);
            r.x += (float)btnDX;
            offerUiTarget("menu." + std::to_string(ML.items[i]), Rectangle{r.x + aoX, r.y + aoY, r.width, r.height});
            drawSkinnedItem(m_mainItemSkin, r, T(MAIN_MENU_ITEMS[ML.items[i]]), fontSize,
                            i == m_menuIndex, i == hovered, a);
        }
    }

    if ((parts & MMP_ITEMS) && !m_mainItemSkin.on)
    for (int i = 0; i < count; ++i) {
        int y = startY + i * itemH;
        bool isSelected = (i == m_menuIndex);
        bool isHovered = (i == hovered);
        Color textColor = isSelected ? hexToColor(m_config.accent()) : (isHovered ? WHITE : LIGHTGRAY);
        Color bgColor = isHovered ? Color{255, 255, 255, 16} : BLANK;

        int tw = MeasureText(T(MAIN_MENU_ITEMS[ML.items[i]]), fontSize);
        Rectangle rect = { (float)(centerX - tw / 2 - 20 + btnDX), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10) };
        // Offered to the tutorial by INDEX, not by label: the words are what
        // the player reads and may be translated, the position is what the
        // entry is. "menu.1" is Load/Singleplayer wherever it says that.
        offerUiTarget("menu." + std::to_string(ML.items[i]), Rectangle{rect.x + aoX, rect.y + aoY, rect.width, rect.height});
        DrawRectangleRounded(rect, 0.1f, 8, fade(bgColor));
        DrawText(T(MAIN_MENU_ITEMS[ML.items[i]]), centerX - tw / 2 + btnDX, y, fontSize, fade(textColor));

        if (isSelected) {
            int underlineW = tw + 20;
            DrawRectangle(centerX - underlineW / 2 + btnDX, y + fontSize + 4, underlineW, 2, fade(hexToColor(m_config.accent())));
        }
    }

    // What just happened to the player's .odstate, under the buttons. It has to
    // be said somewhere: a save that silently failed and one that silently
    // succeeded look identical from in here.
    if ((parts & MMP_ODSTATE) && m_odStateMsgTimer > 0.0f && !m_odStateMsg.empty()) {
        int msgFs = 16;
        int msgW = MeasureText(m_odStateMsg.c_str(), msgFs);
        int msgY = startY + count * itemH + 10;
        float ma = m_odStateMsgTimer < 1.0f ? m_odStateMsgTimer : 1.0f;   // fade out
        Color msgCol = m_odStateMsgBad ? Color{235, 110, 110, 255} : Color{150, 210, 150, 255};
        DrawText(m_odStateMsg.c_str(), centerX - msgW / 2 + btnDX, msgY, msgFs,
                 fade(ColorAlpha(msgCol, ma)));
    }

    // Top-right icons: Settings (gear), and Quit (X) where there is somewhere
    // to quit to -- see kCanQuitToDesktop.

    if (parts & MMP_ICONS) {
    // The language flag, left of the gear.
    {
        Rectangle langRect = menuLanguageIconRect(m_screenW, iconDY);
        bool langHover = m_menuIntro >= 1.0f && CheckCollisionPointRec(mouse, langRect);
        DrawRectangleRounded(langRect, 0.3f, 6,
                             fade(langHover ? Color{255, 255, 255, 24} : BLANK));
        Texture2D flag = languageFlag(od::i18n::current().flagIso);
        const Rectangle dst{langRect.x + 3.0f, langRect.y + 8.0f,
                            (float)kMenuIconSize - 6.0f, (float)kMenuIconSize - 16.0f};
        if (flag.id > 0) {
            DrawTexturePro(flag, {0, 0, (float)flag.width, (float)flag.height}, dst,
                           {0, 0}, 0.0f, fade(WHITE));
            DrawRectangleLinesEx(dst, 1, fade(Color{0, 0, 0, 120}));
        }
    }

    // Trophy (achievements), with the confirmed count beside it.
    {
        const Rectangle r = menuTrophyIconRect(m_screenW, iconDY);
        const bool hov = m_menuIntro >= 1.0f && CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.3f, 6, fade(hov ? Color{255, 255, 255, 24} : BLANK));
        const Color c = fade(hov ? Color{232, 200, 90, 255} : Color{201, 162, 39, 220});
        const float cx = r.x + r.width / 2, top = r.y + 8;
        // Cup, handles, stem, base.
        DrawRectangleRounded({cx - 8, top, 16, 12}, 0.5f, 6, c);
        DrawRing({cx - 8, top + 5}, 3, 5, 90, 270, 12, c);
        DrawRing({cx + 8, top + 5}, 3, 5, -90, 90, 12, c);
        DrawRectangle((int)cx - 2, (int)top + 12, 4, 5, c);
        DrawRectangle((int)cx - 7, (int)top + 17, 14, 3, c);
        const int got = odach::Tracker::get().grantedCount();
        if (got > 0) {
            const char* n = TextFormat("%d", got);
            const int tw = MeasureText(n, 12);
            DrawRectangleRounded({r.x + r.width - tw - 6, r.y + r.height - 14, (float)tw + 8, 14}, 0.5f, 6,
                                 fade(Color{12, 15, 22, 230}));
            DrawText(n, (int)(r.x + r.width - tw - 2), (int)(r.y + r.height - 13), 12, c);
        }
        if (hov) {
            const char* tip = T("Achievements");
            DrawText(tip, (int)(r.x + r.width / 2 - MeasureText(tip, 16) / 2), (int)(r.y + r.height + 6), 16, fade(RAYWHITE));
        }
    }

    // Gear icon (settings) — reuse style from world browser
    {
        Rectangle gearRect = menuGearIconRect(m_screenW, iconDY);
        bool gearHover = m_menuIntro >= 1.0f && CheckCollisionPointRec(mouse, gearRect);
        Color gearBg = gearHover ? Color{255, 255, 255, 24} : BLANK;
        DrawRectangleRounded(gearRect, 0.3f, 6, fade(gearBg));

        int gcx = (int)gearRect.x + kMenuIconSize / 2;
        int gcy = (int)gearRect.y + kMenuIconSize / 2;
        Color gearColor = fade(gearHover ? Color{220, 220, 230, 255} : Color{160, 160, 170, 200});
        DrawCircle(gcx, gcy, 7, gearColor);
        for (int t = 0; t < 8; ++t) {
            float ang = t * 45.0f * DEG2RAD;
            int tx = gcx + (int)(cosf(ang) * 8);
            int ty = gcy + (int)(sinf(ang) * 8);
            DrawCircle(tx, ty, 2.5f, gearColor);
        }
    }

    // Quit X icon
    if constexpr (kCanQuitToDesktop) {
        Rectangle quitRect = menuQuitIconRect(m_screenW, iconDY);
        bool quitHover = m_menuIntro >= 1.0f && CheckCollisionPointRec(mouse, quitRect);
        Color quitBg = quitHover ? Color{255, 64, 64, 32} : BLANK;
        DrawRectangleRounded(quitRect, 0.2f, 8, fade(quitBg));

        int cx = (int)quitRect.x + kMenuIconSize / 2;
        int cy = (int)quitRect.y + kMenuIconSize / 2;
        int arm = 8;
        Color xColor = fade(quitHover ? Color{255, 80, 80, 255} : Color{160, 160, 170, 200});
        DrawLine(cx - arm, cy - arm, cx + arm, cy + arm, xColor);
        DrawLine(cx + arm, cy - arm, cx - arm, cy + arm, xColor);
    }
    }

    // ── the tutorial, in the corner where help belongs ──
    if (parts & MMP_TUTORIAL) {
        const Rectangle r = menuTutorialRect(m_screenW, m_screenH);
        const bool hover = CheckCollisionPointRec(mouse, r);
        const Color accent = hexToColor(m_config.accent());
        DrawRectangleRounded(r, 0.28f, 8, fade(Color{16, 18, 24, hover ? (unsigned char)235
                                                                      : (unsigned char)190}));
        DrawRectangleRoundedLines(r, 0.28f, 8, fade(ColorAlpha(accent, hover ? 0.95f : 0.55f)));

        // The mark first, then the word: the "?" is what is recognised across
        // the room, the label is what removes any doubt about which help.
        const float cy = r.y + r.height * 0.5f;
        const float qx = r.x + 26.0f;
        DrawCircleLinesV({qx, cy}, 13.0f, fade(ColorAlpha(accent, hover ? 1.0f : 0.7f)));
        const int qs = 20;
        // Centred on the "?" ITSELF, not on its line box. DrawText places the
        // box, and a glyph does not sit in the middle of one: the box carries
        // the ascent and descent of every OTHER glyph in the font too, so a
        // "?" -- which has no descender -- lands high and left of where the
        // arithmetic says it should. Hence the -1 fudge that used to be here,
        // which was right at one size and wrong at the rest.
        //
        // The glyph's own ink box is exact and the font will tell us it.
        {
            const Font& f = GetFontDefault();
            const GlyphInfo g = GetGlyphInfo(f, '?');
            const float k = (float)qs / (float)f.baseSize;
            const float inkX = g.offsetX * k, inkW = g.image.width * k;
            const float inkY = g.offsetY * k, inkH = g.image.height * k;
            DrawText("?", (int)std::lround(qx - inkX - inkW * 0.5f),
                          (int)std::lround(cy - inkY - inkH * 0.5f), qs,
                     fade(hover ? WHITE : ColorAlpha(accent, 0.9f)));
        }
        const int ts = 19;
        DrawText(T("Tutorial"), (int)(qx + 22), (int)cy - ts / 2, ts,
                 fade(hover ? WHITE : Color{190, 195, 205, 230}));
    }

    if (parts & MMP_VERSION)
        DrawText(TextFormat("v%s", GAME_VERSION), 10, m_screenH - 24, 14, fade(Color{80, 80, 90, 200}));

    // Why the last load failed, if it did.
    //
    // A failed load drops the player back here. Until this was drawn it did so
    // in complete silence: pick a scenario, watch the loading screen flicker,
    // end up on the menu with no idea why. That is what "scenarios do not load"
    // looks like from the outside, and it reads identically whether the map file
    // is missing, the download was truncated, or antivirus ate the data folder.
    // The reasons existed all along, on LoadLog(), which a Windows GUI build
    // does not have.
    //
    // Drawn above the menu's own text rather than over it, and cleared the
    // moment another load starts.
    if ((parts & MMP_LOAD_ERROR) && !m_loadError.empty()) {
        const int pad = 10;
        const int fs  = 15;
        // WRAPPED TO THE SCREEN, and this is not tidying.
        //
        // The box was sized to its widest line and then centred, so a message
        // wider than the window got a NEGATIVE x and ran off both edges. Every
        // one of these messages names a path, a path is the longest thing in
        // it, and the phone this was reported from is 390 points wide -- so on
        // the surface where the message matters most, the half that says WHICH
        // file was the half off the screen. wrapText() breaks on words and, for
        // a word longer than the line, on a UTF-8 boundary, which a path needs.
        const int maxW = std::max(120, m_screenW - 32 - pad * 2);
        std::vector<std::string> lines;
        {
            std::string cur;
            auto flush = [&]() {
                for (const std::string& piece : wrapText(cur, fs, maxW))
                    lines.push_back(piece);
                cur.clear();
            };
            for (char ch : m_loadError) {
                if (ch == '\n') flush();
                else cur += ch;
            }
            flush();
        }
        int wide = 0;
        for (const auto& l : lines) wide = std::max(wide, MeasureText(l.c_str(), fs));

        const int boxH = (int)lines.size() * (fs + 4) + pad * 2;
        const int boxW = std::min(wide + pad * 2, m_screenW - 32);
        const int boxX = std::max(16, m_screenW / 2 - boxW / 2);
        const int boxY = std::max(8, m_screenH - boxH - 40);

        DrawRectangle(boxX, boxY, boxW, boxH, ColorAlpha(Color{40, 10, 10, 255}, a * 0.92f));
        DrawRectangleLines(boxX, boxY, boxW, boxH, fade(Color{200, 70, 70, 255}));
        for (size_t i = 0; i < lines.size(); ++i)
            DrawText(lines[i].c_str(), boxX + pad,
                     boxY + pad + (int)i * (fs + 4), fs,
                     fade(Color{255, 190, 190, 255}));
    }

    // The "!" — only ever drawn when a newer release actually exists, so its
    // presence is information rather than decoration.
    if ((parts & MMP_UPDATE) && GameUpdates::get().updateAvailable()) {
        Rectangle r = updateBadgeRect();
        bool hov = m_menuIntro >= 1.0f && CheckCollisionPointRec(mouse, r);
        Color accent = hexToColor(m_config.accent());
        DrawRectangleRounded(r, 0.4f, 8, fade(ColorAlpha(accent, hov ? 0.35f : 0.20f)));
        DrawRectangleRoundedLines(r, 0.4f, 8, fade(ColorAlpha(accent, 0.8f)));
        // A gentle pulse, so it reads as new without demanding attention.
        float pulse = 0.75f + 0.25f * odAccess::wave(3.0f);
        const int badgeR = 7;
        const int dotX = (int)r.x + 14;
        const int dotY = (int)(r.y + r.height / 2);
        DrawCircle(dotX, dotY, (float)badgeR, fade(ColorAlpha(accent, pulse)));

        // The mark is DRAWN, not typed, and that is the fix rather than a
        // flourish.
        //
        // As text it never fitted. DrawText positions a glyph by the top-left
        // of its LINE BOX, and the box is as tall as the font size -- so a 16px
        // "!" in a circle 14px across overflowed it, and the ink sits high
        // inside its own box, so centring the box still left the mark high. The
        // old code answered both with a hand-tuned offset that was simply wrong
        // in a different direction, and at this size one pixel is visible.
        //
        // Two rectangles have none of those problems: the ink is exactly what
        // is asked for, it is symmetric about the circle's centre by
        // construction, and it stays crisp because the edges land on pixels
        // instead of on a scaled glyph. Sized from badgeR so the two cannot
        // drift apart if the badge ever changes.
        const Color ink = fade(Color{20, 20, 25, 255});
        const int barW = std::max(2, badgeR / 3);          // 2 at r=7
        const int barH = std::max(3, (badgeR * 5) / 7);    // 5 at r=7
        const int gap  = std::max(1, badgeR / 7);          // 1 at r=7
        // Whole ink height is barH + gap + barW, centred on dotY.
        const int inkTop = dotY - (barH + gap + barW) / 2;
        DrawRectangle(dotX - barW / 2, inkTop, barW, barH, ink);
        DrawRectangle(dotX - barW / 2, inkTop + barH + gap, barW, barW, ink);

        // The label sits on the same centre line, by the same rule.
        const int labelSize = 14;
        DrawText(T("Update available"), (int)r.x + 28, dotY - labelSize / 2, labelSize,
                 fade(hov ? WHITE : Color{200, 200, 210, 255}));
    }

    // Feedback message
    if ((parts & MMP_FEEDBACK) && m_menuFeedbackTimer > 0 && !m_menuFeedback.empty()) {
        int fbW = MeasureText(m_menuFeedback.c_str(), 16);
        DrawText(m_menuFeedback.c_str(), centerX - fbW / 2, m_screenH - 80, 16, ColorAlpha(hexToColor(m_config.accent()), std::min(1.0f, m_menuFeedbackTimer)));
    }

    rlPopMatrix();
}

// Over the whole menu, once a frame, whoever drew the parts. These used to sit
// at the end of drawMainMenuParts, which a theme calls once PER PART: eleven
// language pickers, each darkening the one before, came out black.
void Game::drawMainMenuOverlays() {
    // The one control no theme can take away, and the drawer it opens.
    drawMenuStyleButton();
    drawMenuDrawer();

    // The game's own panels, so in the theme's chrome like its other parts.
    odTheme::ChromeScope chromed;
    odTheme::g_chrome.screenArea = (float)m_screenW * (float)m_screenH;
    if (m_updatePanel) drawUpdatePanel();
    if (m_noSoundPanel) drawNoSoundPanel();
    // Above the menu and below the state prompt: it is modal, and the thing it
    // is modal over is the menu.
    if (m_languageOpen) drawLanguagePicker();
    // Last, so it covers everything above -- it owns the keyboard while it is
    // up and must look like it does.
    drawOdStatePrompt();
}

// ────────────────────────────────────────────────────────────────────────────
// Startup splash: "Pr1nted presents" fades in, holds, fades out, then hands
// off to the main menu. Any key/click skips straight to the menu.
// ────────────────────────────────────────────────────────────────────────────

void Game::updateSplashScreen(float dt) {
    m_splashTimer += dt;
    updateMenuBackground(); // keep the menu bg animating so the fade-out reveals it in motion
    bool skip = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) || IsKeyPressed(KEY_ESCAPE) ||
                IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    if (skip || m_splashTimer >= splashTotal()) {
        m_currentScreen = SCREEN_MENU;
        m_menuIntro = 0.0f; // play the menu's slide/fade-in instead of popping
    }
}

void Game::drawSplashScreen() {
    // The menu background sits underneath the whole time; the splash fades
    // its own ground away in its last moments, so it crossfades into the
    // real menu instead of hard-cutting.
    drawMenuBackground(false);
    // The theme's "splash" screen (Classic: the presents card; New Age:
    // O.D.). A theme without one gets the presents card.
    if (drawThemedScreen("splash")) return;
    drawSplashPresents({0, 0, (float)m_screenW, (float)m_screenH}, m_splashTimer, splashTotal());
}

// ────────────────────────────────────────────────────────────────────────────
// updateMainMenu
// ────────────────────────────────────────────────────────────────────────────
// ── The game updater's UI ──────────────────────────────────────────────────
//
// Geometry lives in one place so the drawing and the click handling cannot
// disagree about where anything is. That is not fussiness: a button drawn in
// one place and hit-tested in another is the classic way an update button
// becomes unclickable on somebody else's screen resolution.

namespace {

struct UpdatePanelLayout {
    Rectangle panel, primary, secondary;
};

UpdatePanelLayout updatePanelLayout(int screenW, int screenH) {
    UpdatePanelLayout L;
    const float w = 600, h = 320;
    L.panel = {(float)(screenW / 2) - w / 2, (float)(screenH / 2) - h / 2, w, h};
    float by = L.panel.y + h - 60;
    L.primary   = {L.panel.x + w - 380, by, 200, 40};
    L.secondary = {L.panel.x + w - 160, by, 120, 40};
    return L;
}

}  // namespace

// Declared in GameInternals.h, where the reasoning lives. Outside the
// anonymous namespace above because the map browser wraps text too, and two
// implementations of this is how one of them ends up being the one that
// splits a codepoint.
// One field's text and one caret. See GameInternals.h for why this is shared.
void drawFieldText(Rectangle box, const std::string& text, int fontSize,
                   int pad, int lineH, Color color, bool caret) {
    int ty = (int)box.y + pad;
    std::string line;

    // THE CARET IS CAPTURED INSIDE THE LOOP, WHILE THE LAST LINE STILL EXISTS.
    // Computing it afterwards is the bug this function exists to delete: by
    // then `line` is empty and `ty` has moved on by one row.
    int caretX = (int)box.x + pad;
    int caretY = ty;

    for (size_t i = 0; i <= text.size(); ++i) {
        const bool end = (i == text.size());
        if (!end && text[i] != '\n') {
            line += text[i];
            if (MeasureText(line.c_str(), fontSize) < box.width - pad * 2 - 4) continue;
        }
        if (end) {
            caretX = (int)box.x + pad + MeasureText(line.c_str(), fontSize);
            caretY = ty;
        }
        // Measured either way, drawn only where it fits: a row past the bottom
        // must still advance ty, or the caret lands on the wrong line.
        if (ty + lineH < box.y + box.height)
            DrawText(line.c_str(), (int)box.x + pad, ty, fontSize, color);
        ty += lineH;
        line.clear();
    }

    if (caret && (int)(GetTime() * 2) % 2)
        DrawRectangle(caretX, std::min(caretY, (int)(box.y + box.height - lineH - 2)),
                      2, fontSize + 2, WHITE);
}

std::vector<std::string> wrapText(const std::string& text, int fontSize, int maxW) {
    std::vector<std::string> lines;
    std::string line;
    auto flush = [&]() { lines.push_back(line); line.clear(); };
    std::string word;
    auto pushWord = [&]() {
        if (word.empty()) return;
        // A word too wide for a line of its own has to be broken somewhere, and
        // the only safe place is between characters. Scripts written without
        // spaces arrive here as one enormous word, so this is their only path.
        while (MeasureText(word.c_str(), fontSize) > maxW) {
            if (!line.empty()) flush();
            std::string piece;
            size_t i = 0;
            while (i < word.size()) {
                size_t next = i + 1;
                while (next < word.size() && (word[next] & 0xC0) == 0x80) ++next;
                std::string grown = piece + word.substr(i, next - i);
                if (!piece.empty() && MeasureText(grown.c_str(), fontSize) > maxW) break;
                piece = grown;
                i = next;
            }
            if (piece.empty()) break;  // narrower than one character: give up
            lines.push_back(piece);
            word.erase(0, piece.size());
        }
        if (word.empty()) return;
        std::string candidate = line.empty() ? word : line + " " + word;
        if (MeasureText(candidate.c_str(), fontSize) > maxW && !line.empty()) {
            flush();
            line = word;
        } else {
            line = candidate;
        }
        word.clear();
    };
    for (char c : text) {
        if (c == '\n') { pushWord(); flush(); }
        else if (c == ' ') pushWord();
        else word += c;
    }
    pushWord();
    if (!line.empty()) flush();
    return lines;
}

Rectangle Game::updateBadgeRect() const {
    return {6.0f, (float)m_screenH - 52.0f, 160.0f, 26.0f};
}

void Game::drawUpdatePanel() {
    using Stage = GameUpdates::Stage;
    GameUpdates::Status st = GameUpdates::get().status();
    UpdatePanelLayout L = updatePanelLayout(m_screenW, m_screenH);
    Color accent = hexToColor(m_config.accent());

    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 170});
    DrawRectangleRounded(L.panel, 0.04f, 8, Color{24, 24, 30, 250});
    DrawRectangleRoundedLines(L.panel, 0.04f, 8, ColorAlpha(accent, 0.6f));

    int x = (int)L.panel.x + 28;
    int y = (int)L.panel.y + 24;

    DrawText(T("A new version is available"), x, y, 24, accent);
    y += 38;

    DrawText(TextFormat(T("You have  v%s"), GAME_VERSION), x, y, 16,
             Color{170, 170, 180, 255});
    DrawText(TextFormat(T("Newest  v%s"), st.latest.c_str()), x + 260, y, 16, WHITE);
    y += 30;

    DrawLine(x, y, (int)(L.panel.x + L.panel.width) - 28, y,
             Color{60, 60, 70, 255});
    y += 14;

    // What the panel says in the middle depends entirely on where the update
    // has got to, so each stage gets its own words rather than a generic
    // "working…".
    const int notesW = (int)L.panel.width - 56;
    switch (st.stage) {
        case Stage::Downloading: {
            DrawText(TextFormat(T("Downloading…  %d%%"), st.percent), x, y, 16, WHITE);
            Rectangle bar = {(float)x, (float)y + 26, (float)notesW, 10};
            DrawRectangleRounded(bar, 0.5f, 6, Color{50, 50, 58, 255});
            Rectangle fill = bar;
            fill.width = bar.width * (float)st.percent / 100.0f;
            if (fill.width > 4) DrawRectangleRounded(fill, 0.5f, 6, accent);
            break;
        }
        case Stage::Installing:
            DrawText(T("Installing…"), x, y, 16, WHITE);
            DrawText(T("Your saves, worlds and mods are not touched."), x, y + 24, 14,
                     Color{150, 150, 160, 255});
            break;
        case Stage::Restart:
            DrawText(T("Installed."), x, y, 18, accent);
            DrawText(T("Quit and start OpenDoctrines again to play the new version."),
                     x, y + 28, 15, Color{200, 200, 210, 255});
            break;
        case Stage::OpenedPage:
            DrawText(T("Opened the download page in your browser."), x, y, 16, WHITE);
            odText::drawWrapped(
                T("Download the new version and replace this copy — macOS builds are not signed, so the game cannot replace itself here."),
                x, y + 26, 520, 14, Color{150, 150, 160, 255});
            break;
        case Stage::Managed:
            // Deliberately does NOT offer the download page. This copy is owned
            // by something else, and sending the player to a zip would have
            // them install a second, unmanaged copy beside the managed one.
            DrawText(T("This copy is updated for you."), x, y, 16, WHITE);
            // One sentence, wrapped here. It used to be three DrawText calls,
            // which made three half-sentences for a translator to guess at.
            odText::drawWrapped(
                T("It was installed by a package manager, a store or an installer, so updating it here would put the two out of step. Update it the same way you installed it."),
                x, y + 26, 520, 14, Color{150, 150, 160, 255});
            break;
        case Stage::Failed: {
            DrawText(T("The update did not finish."), x, y, 16, Color{235, 120, 120, 255});
            auto lines = wrapText(st.error, 14, notesW);
            for (size_t i = 0; i < lines.size() && i < 3; ++i)
                DrawText(lines[i].c_str(), x, y + 26 + (int)i * 18, 14,
                         Color{170, 170, 180, 255});
            DrawText(T("Nothing was changed. You can download it yourself instead."),
                     x, y + 26 + 3 * 18, 14, Color{150, 150, 160, 255});
            break;
        }
        default: {
            if (!st.notes.empty()) {
                auto lines = wrapText(st.notes, 15, notesW);
                for (size_t i = 0; i < lines.size() && i < 5; ++i)
                    DrawText(lines[i].c_str(), x, y + (int)i * 20, 15,
                             Color{190, 190, 200, 255});
            } else {
                DrawText(T("No release notes were published for this version."), x, y, 15,
                         Color{150, 150, 160, 255});
            }
            break;
        }
    }

    // Buttons. The primary one names what it will actually do — on macOS it
    // opens a page and says so, rather than saying "Update" and then not
    // updating anything.
    const char* primaryLabel = nullptr;
    switch (st.stage) {
        case Stage::Available:
            primaryLabel = GameUpdates::canSelfInstall() ? "Update now"
                                                         : "Open download page";
            break;
        case Stage::Failed:
            primaryLabel = T("Open download page");
            break;
        default:
            break;
    }

    Vector2 mouse = getMouse();
    if (primaryLabel) {
        bool hov = CheckCollisionPointRec(mouse, L.primary);
        DrawRectangleRounded(L.primary, 0.25f, 8,
                             ColorAlpha(accent, hov ? 0.85f : 0.6f));
        int tw = MeasureText(primaryLabel, 16);
        DrawText(primaryLabel, (int)(L.primary.x + L.primary.width / 2 - tw / 2),
                 (int)(L.primary.y + 12), 16, Color{20, 20, 25, 255});
    }

    const char* closeLabel = (st.stage == Stage::Restart ||
                              st.stage == Stage::OpenedPage ||
                              st.stage == Stage::Managed) ? "Close" : "Later";
    bool chov = CheckCollisionPointRec(mouse, L.secondary);
    DrawRectangleRounded(L.secondary, 0.25f, 8,
                         chov ? Color{255, 255, 255, 30} : Color{255, 255, 255, 14});
    int cw = MeasureText(closeLabel, 16);
    DrawText(closeLabel, (int)(L.secondary.x + L.secondary.width / 2 - cw / 2),
             (int)(L.secondary.y + 12), 16, chov ? WHITE : Color{200, 200, 210, 255});
}

// ── "No sound" ─────────────────────────────────────────────────────────────
//
// Shown once per session on the main menu when miniaudio could load no sound
// system and fell back to its silent Null backend. The game still plays, which
// is exactly why it needs saying: raylib reports "Device initialized
// successfully" either way, so a player otherwise finds out by wondering why
// the music the game claims to play is silent. Not shown when the player chose
// the Null backend themselves in Settings > Audio.

namespace {

struct NoSoundLayout {
    Rectangle panel, settings, never, ok;
};

// The two paragraphs, shared by the layout (which sizes the panel to them)
// and the drawing, so a long translation grows the panel instead of running
// under the buttons.
const char* noSoundBody() {
    return T("Sound output: none. No sound system could be loaded, so the game is silent.");
}
const char* noSoundHint(bool& warn) {
#if defined(__linux__)
    if (sizeof(void*) == 4) {
        warn = true;
        return T("This is the 32-bit game: install the 32-bit sound libraries (Arch: lib32-libpulse, lib32-alsa-lib) or use the 64-bit (x64) download.");
    }
#endif
    warn = false;
    return T("Everything else works. Settings > Audio lists the outputs the game can see, and the log says what failed.");
}
constexpr int kNoSoundW = 620, kNoSoundPad = 28;

NoSoundLayout noSoundLayout(int screenW, int screenH) {
    NoSoundLayout L;
    bool warn = false;
    const int textW = kNoSoundW - 2 * kNoSoundPad;
    const float w = (float)kNoSoundW;
    const float h = (float)(24 + 40 + odText::measureWrapped(noSoundBody(), textW, 16) + 10 +
                            odText::measureWrapped(noSoundHint(warn), textW, 15) + 8 + 24 + 40 + 20);
    L.panel = {(float)(screenW / 2) - w / 2, (float)(screenH / 2) - h / 2, w, h};
    const float by = L.panel.y + h - 60;
    L.settings = {L.panel.x + 28, by, 180, 40};
    L.never    = {L.panel.x + w - 360, by, 200, 40};
    L.ok       = {L.panel.x + w - 148, by, 120, 40};
    return L;
}

}  // namespace

void Game::drawNoSoundPanel() {
    NoSoundLayout L = noSoundLayout(m_screenW, m_screenH);
    Color accent = hexToColor(m_config.accent());

    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, 170});
    DrawRectangleRounded(L.panel, 0.04f, 8, Color{24, 24, 30, 250});
    DrawRectangleRoundedLines(L.panel, 0.04f, 8, ColorAlpha(accent, 0.6f));

    const int x = (int)L.panel.x + kNoSoundPad;
    int y = (int)L.panel.y + 24;
    const int textW = kNoSoundW - 2 * kNoSoundPad;

    DrawText(T("No sound"), x, y, 24, accent);
    y += 40;
    y += odText::drawWrapped(noSoundBody(), x, y, textW, 16, WHITE) + 10;
    bool warn = false;
    const char* hint = noSoundHint(warn);
    odText::drawWrapped(hint, x, y, textW, 15, warn ? Color{255, 200, 120, 255} : Color{170, 170, 180, 255});

    const Vector2 mouse = getMouse();
    auto button = [&](Rectangle r, const char* label, bool primary) {
        const bool hov = CheckCollisionPointRec(mouse, r);
        if (primary)
            DrawRectangleRounded(r, 0.25f, 8, ColorAlpha(accent, hov ? 0.85f : 0.6f));
        else
            DrawRectangleRounded(r, 0.25f, 8, hov ? Color{255, 255, 255, 30} : Color{255, 255, 255, 14});
        const int fs = MeasureText(label, 16) > (int)r.width - 16 ? 14 : 16;
        const int tw = MeasureText(label, fs);
        DrawText(label, (int)(r.x + r.width / 2 - tw / 2), (int)(r.y + r.height / 2 - fs / 2), fs,
                 primary ? Color{20, 20, 25, 255} : (hov ? WHITE : Color{200, 200, 210, 255}));
    };
    button(L.settings, T("Audio settings"), false);
    button(L.never, T("Don't warn again"), false);
    button(L.ok, T("OK"), true);
}

bool Game::noSoundPanelClick(Vector2 mouse) {
    NoSoundLayout L = noSoundLayout(m_screenW, m_screenH);
    if (CheckCollisionPointRec(mouse, L.ok)) { m_noSoundPanel = false; return true; }
    if (CheckCollisionPointRec(mouse, L.never)) {
        m_noSoundPanel = false;
        m_config.warnNoSound = false;
        m_config.save(m_configPath);
        return true;
    }
    if (CheckCollisionPointRec(mouse, L.settings)) {
        m_noSoundPanel = false;
        m_inSettings = true;
        m_settingsTab = 2;   // Audio, as in Game_Screenshots' settings-audio
        m_settingsIndex = 0;
        m_settingsScroll = 0;
        return true;
    }
    return CheckCollisionPointRec(mouse, L.panel);
}

// Returns true when the click was the panel's, so the caller can stop looking
// at the menu underneath it.
bool Game::updatePanelClick(Vector2 mouse) {
    using Stage = GameUpdates::Stage;
    UpdatePanelLayout L = updatePanelLayout(m_screenW, m_screenH);
    GameUpdates::Status st = GameUpdates::get().status();

    if (CheckCollisionPointRec(mouse, L.secondary)) {
        m_updatePanel = false;
        return true;
    }
    if (CheckCollisionPointRec(mouse, L.primary)) {
        if (st.stage == Stage::Available) {
            GameUpdates::get().beginUpdate();
            // macOS hands off to the browser rather than installing; see
            // GameUpdates.h for why.
            if (!GameUpdates::canSelfInstall() && !st.pageUrl.empty())
                odlink::open(st.pageUrl.c_str());
        } else if (st.stage == Stage::Failed && !st.pageUrl.empty()) {
            odlink::open(st.pageUrl.c_str());
        }
        return true;
    }
    // A click anywhere else inside the panel is swallowed, so the menu behind
    // it cannot be operated through it.
    return CheckCollisionPointRec(mouse, L.panel);
}

void Game::updateMainMenu() {
    if (isMouseOverConsole()) return;
    // The editor, then the drawer, are modal while open; then the one button
    // no theme can take away (Game_MenuDrawer.cpp).
    if (m_menuEditorOpen) { updateMenuEditor(); return; }
    if (updateMenuDrawer()) return;
    if (updateMenuStyleButton()) return;
    // The preview takes its own input, in drawMainMenu.
    if (OD_ENV("OD_MENU_PREVIEW") && m_menuRt && !m_menuRt->current().empty()) return;

    // The picker is modal: while it is up it takes every click, or a menu
    // entry behind it answers for the language the player was aiming at.
    if (m_languageOpen) { updateLanguagePicker(); return; }

    // One check per session, and only ever with the setting on. check() is
    // also a no-op when disabled, so the gate holds even if this call site is
    // ever moved somewhere that forgets to ask.
    if (!m_gameUpdateAsked) {
        m_gameUpdateAsked = true;
        GameUpdates::get().check(m_config.gameUpdateChecks);
    }
    // Once per session: say so when there is no sound at all -- unless the
    // player picked the silent backend themselves, or asked not to be told.
    if (!m_noSoundAsked) {
        m_noSoundAsked = true;
        m_noSoundPanel = m_config.warnNoSound && m_config.audioBackend != "Null" &&
                         Audio::get().silentBackend() && !m_shotTour;
    }

    // Ignore input while the intro slide is still playing — the drawn
    // positions are offset mid-animation, so a click would otherwise land on
    // a button that isn't visually there.
    if (m_menuIntro < 1.0f) return;

    // The panel is modal: while it is open it takes the input, so Enter does
    // not start a game behind it and Escape closes the panel rather than
    // quitting the game.
    if (m_updatePanel) {
        if (IsKeyPressed(KEY_ESCAPE)) { m_updatePanel = false; return; }
        if (clickReleasedHere()) updatePanelClick(getMouse());
        return;
    }
    if (m_noSoundPanel) {
        if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_ENTER)) { m_noSoundPanel = false; return; }
        if (clickReleasedHere()) noSoundPanelClick(getMouse());
        return;
    }

    Rectangle updArea;
    if (clickReleasedHere() && GameUpdates::get().updateAvailable() && mainMenuPartArea(MMP_UPDATE, updArea) &&
        [&] {
            ScreenScope scope(this, updArea);
            const Vector2 m = getMouse();
            return CheckCollisionPointRec(Vector2{m.x - updArea.x, m.y - updArea.y}, updateBadgeRect());
        }()) {
        m_updatePanel = true;
        return;
    }

    // A prompt owns the keyboard while it is up: the menu must not also act on
    // the Enter that dismisses it, or on the letters being typed into a
    // filename. Everything below this point is skipped until it closes.
    if (m_odStateMsgTimer > 0.0f) m_odStateMsgTimer -= GetFrameTime();
#ifdef __EMSCRIPTEN__
    pollOdStateImport();
#endif
    if (m_odStatePrompt != ODP_NONE) { updateOdStatePrompt(); return; }

    // The invitation to go and play with people, offered on the way out of a
    // solo game. It takes its own clicks so a press on it is not also a press
    // on the menu entry behind it. See Game_Lfg.cpp.
    if (updateMpInvite()) return;
    // And the tip jar, on the same terms and in the same corner. It stands
    // down whenever the invitation is up, so only one of these ever eats a
    // click meant for the menu behind them.
    if (updateSupportPrompt()) return;

    // The list is live from here: a theme's own buttons may take clicks this
    // frame too (drawMainMenu reads this).
    m_mainMenuInputLive = true;

    // Save headers for Load World and the Continue card, a little each frame.
    warmSaveMetaCache(3.0);

    // The rows shown (mainMenuRows): Admin and, under some themes, Account
    // are left out without renumbering the actions behind the others.
    const std::vector<int> rows = mainMenuRows();
    const int count = (int)rows.size();

    if (m_menuFeedbackTimer > 0) {
        m_menuFeedbackTimer -= GetFrameTime();
        if (m_menuFeedbackTimer < 0) m_menuFeedbackTimer = 0;
    }

    if (m_saveFeedbackTimer > 0) {
        m_saveFeedbackTimer -= GetFrameTime();
        if (m_saveFeedbackTimer < 0) m_saveFeedbackTimer = 0;
    }

    // ── Background scrolling (moved to updateMenuBackground, called from run()) ──

    // The d-pad walks the list the arrow keys already walk -- the menu half of
    // the hybrid scheme. The stick is left out on purpose: it drives the
    // cursor, and a stick that moved a selection AND a pointer would fight
    // itself on a screen that has both.
    if (IsKeyPressed(KEY_UP) || odPad::navUp()) { m_menuIndex = (m_menuIndex + count - 1) % count; Audio::get().playSfx("hover"); }
    if (IsKeyPressed(KEY_DOWN) || odPad::navDown()) { m_menuIndex = (m_menuIndex + 1) % count; Audio::get().playSfx("hover"); }
    if constexpr (kCanQuitToDesktop) {
        if (IsKeyPressed(KEY_ESCAPE)) { m_running = false; return; }
    }

    Vector2 mouse = getMouse();
    // Each part is clicked where it was last DRAWN: in its own area, as if
    // that were the screen. A part the theme does not draw takes no click.
    auto inPart = [&](unsigned part, const auto& test) -> bool {
        Rectangle A;
        if (!mainMenuPartArea(part, A)) return false;
        ScreenScope scope(this, A);
        return test(Vector2{mouse.x - A.x, mouse.y - A.y});
    };
    int hovered = -1;
    inPart(MMP_ITEMS, [&](Vector2 m) {
        const MainMenuLayout L = mainMenuLayout();
        for (int i = 0; i < count; ++i)
            if (CheckCollisionPointRec(m, mainMenuItemRect(L, i))) { hovered = i; break; }
        return hovered >= 0;
    });

    // On entering a row, not while sitting in it. m_lastMenuHover is what makes
    // this one sound per row rather than one per frame the pointer rests there.
    if (hovered != m_lastMenuHover) {
        if (hovered >= 0) Audio::get().playSfx("hover");
        m_lastMenuHover = hovered;
    }

    bool activate = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) || odPad::navActivate();
    // The release only activates a menu item if the PRESS was on the menu too.
    // Same guard as the top-right icons below (see m_pressScreen in Game::run()):
    // a press that changed the screen -- a back button on another screen that
    // transitions here on press -- hands its release to whatever the menu draws
    // under the cursor, and an item that happened to sit there would fire. The
    // tutorial pair was fixed this way; this closes the same hole for the list.
    if (clickReleasedHere() && hovered >= 0) {
        m_menuIndex = hovered;
        activate = true;
    }
    if (activate) Audio::get().playSfx("click_heavy");

    // Check top-right icon clicks. The quit icon is not drawn on the web, so
    // nothing here may answer for where it would have been -- an invisible
    // hitbox in the corner is worse than the button was.
    const bool gearHover = inPart(MMP_ICONS, [&](Vector2 m) { return CheckCollisionPointRec(m, menuGearIconRect(m_screenW, 0)); });
    const bool langHover = inPart(MMP_ICONS, [&](Vector2 m) { return CheckCollisionPointRec(m, menuLanguageIconRect(m_screenW, 0)); });
    const bool trophyHover = inPart(MMP_ICONS, [&](Vector2 m) { return CheckCollisionPointRec(m, menuTrophyIconRect(m_screenW, 0)); });
    const bool quitHover = kCanQuitToDesktop &&
        inPart(MMP_ICONS, [&](Vector2 m) { return CheckCollisionPointRec(m, menuQuitIconRect(m_screenW, 0)); });
    const bool tutorialHover =
        inPart(MMP_TUTORIAL, [&](Vector2 m) { return CheckCollisionPointRec(m, menuTutorialRect(m_screenW, m_screenH)); });

    if (activate) {
        m_menuIndex = std::clamp(m_menuIndex, 0, count - 1);
        // ONE IMPLEMENTATION PER ACTION, by name: a theme's buttons
        // (.odmenu) run exactly these, so the list and a theme cannot drift.
        // i18n-ignore -- action ids, never drawn.
        static const char* kItemAction[] = {
            "start:quickstart", "open:singleplayer", "open:campaigns", "open:multiplayer",
            "open:lfg", "open:map_editor", "open:mods", "open:community", "open:account",
            "open:credits", "open:docs", "odstate:save", "odstate:load", "open:dev_reports"};
        const int item = rows[m_menuIndex];
        if (item == 1) m_menuIndex = 0;   // Singleplayer opens on its first row
        runMenuAction(kItemAction[item]);
    }

    // Top-right icon actions (mouse-only)
    // The release only counts if the press happened on THIS screen. A press
    // that changed the screen hands its release to whatever the new one
    // draws under the cursor -- which is how leaving the mod menu started
    // the tutorial, the two buttons being all but on top of each other.
    // See m_pressScreen in Game::run().
    if (clickReleasedHere()) {
        if (gearHover) runMenuAction("open:settings");
        if (langHover) runMenuAction("open:language");
        if (trophyHover) runMenuAction("open:achievements");
        if (quitHover) runMenuAction("quit");
        if (tutorialHover) runMenuAction("start:tutorial");
    }
}

// ────────────────────────────────────────────────────────────────────────────
// .odstate — the player's whole data/ out of the game and back into it
// ────────────────────────────────────────────────────────────────────────────

void Game::setOdStateMsg(const std::string& msg, bool bad) {
    m_odStateMsg = msg;
    m_odStateMsgBad = bad;
    m_odStateMsgTimer = bad ? 9.0f : 6.0f;   // a failure is worth reading twice
}

void Game::openOdStateSave() {
    // The name is asked for rather than assumed. A player exporting three times
    // in an evening wants to tell them apart, and only they know what by.
    m_odStateName = OdState::suggestedFilename();
    m_odStatePrompt = ODP_SAVE_NAME;
    Audio::get().playSfx("click_light");
}

void Game::openOdStateLoad() {
#ifdef __EMSCRIPTEN__
    // The browser's own picker, opened from inside this click. A file dialog
    // raised outside a user gesture is blocked, so this cannot be deferred to a
    // later frame the way the desktop list can.
    OdState::webPickFile();
    setOdStateMsg("Choose a .odstate file to restore...", false);
    m_odStateMsgTimer = 20.0f;   // the player is off in a file dialog
#else
    // Desktop has no native file dialog here, and adding one would mean a
    // platform toolkit per platform. The game already lists its own files
    // everywhere else, so it lists these too.
    m_odStateFiles = OdState::findArchives(m_dataDir);
    m_odStatePick = 0;
    if (m_odStateFiles.empty()) {
        setOdStateMsg("No .odstate files in " + OdState::defaultSaveDir(m_dataDir), true);
        return;
    }
    m_odStatePrompt = ODP_PICK_FILE;
    Audio::get().playSfx("click_light");
#endif
}

void Game::applyOdStateLoad(const std::string& path, bool modsAccepted) {
    // Asked before unpacking, because after unpacking the mods are already in.
    if (!modsAccepted) {
        int mods = OdState::countMods(path);
        if (mods > 0) {
            m_odStatePending = path;
            m_odStatePendingMods = mods;
            m_odStatePrompt = ODP_MODS_WARNING;
            return;
        }
        if (mods < 0) { setOdStateMsg("That file is not a readable .odstate archive", true); return; }
    }

    std::string err;
    int n = 0;
    if (OdState::load(m_dataDir, path, err, &n)) {
        // config.json is read once during init(), so a restored one changes
        // nothing until it is read again -- the player would otherwise restore
        // their state and find their settings still at the defaults.
        m_config.load(m_configPath);
        // Same for mods: ModManager holds the list it scanned at startup, and a
        // restored mods/ that nothing rescans is a directory of files the game
        // does not know are there.
        ModManager::get().rescan();
        setOdStateMsg(err.empty() ? ("Restored " + std::to_string(n) + " files") : err,
                      !err.empty());
        Audio::get().playSfx("click_light");
    } else {
        setOdStateMsg(err, true);
    }
}

#ifdef __EMSCRIPTEN__
void Game::pollOdStateImport() {
    std::string incoming;
    if (!OdState::webTakeImport(incoming)) return;
    applyOdStateLoad(incoming, false);
    // Left in MEMFS while a mods warning is up: the answer still needs the file.
    if (m_odStatePrompt != ODP_MODS_WARNING) std::remove(incoming.c_str());
}
#endif

void Game::updateOdStatePrompt() {
    if (m_odStatePrompt == ODP_NONE) return;

    if (IsKeyPressed(KEY_ESCAPE)) {
        m_odStatePrompt = ODP_NONE;
        m_odStatePending.clear();
        Audio::get().playSfx("click_light");
        return;
    }

    if (m_odStatePrompt == ODP_SAVE_NAME) {
        int c = GetCharPressed();
        while (c > 0) {
            // A filename, not a path. A separator typed here would write
            // somewhere other than the directory the player was just shown.
            if (c >= 32 && c <= 126 &&
                std::strchr(OD_FILENAME_FORBIDDEN, c) == nullptr &&
                m_odStateName.size() < 64) {
                Audio::get().playSfx("key_type", 0.12f);
                m_odStateName += (char)c;
            }
            c = GetCharPressed();
        }
        odTextEditKeys(m_odStateName, 64, OD_FILENAME_FORBIDDEN);

        if (IsKeyPressed(KEY_ENTER)) {
            // A filename, so it has to be one on every platform. See
            // odSafeFileName(): typing cannot stop "CON" or a trailing dot,
            // and Windows stores neither where it was asked to.
            std::string name = odSafeFileName(m_odStateName);
            if (name.empty()) name = OdState::suggestedFilename();
            const std::string ext = ".odstate";
            if (name.size() < ext.size() ||
                name.compare(name.size() - ext.size(), ext.size(), ext) != 0)
                name += ext;

            std::string err;
            int n = 0;
#ifdef __EMSCRIPTEN__
            // Written inside MEMFS and handed to the browser second; nothing
            // here reaches the player's disk directly.
            const std::string tmp = "/odstate_out.odstate";
            if (OdState::save(m_dataDir, tmp, err, &n)) {
                achNote("odstate_saved");
                OdState::webDownload(tmp, name);
                std::remove(tmp.c_str());
                setOdStateMsg("Downloaded " + name + "  (" + std::to_string(n) + " files)", false);
            } else {
                setOdStateMsg(err, true);
            }
#else
            std::string dest = OdState::defaultSaveDir(m_dataDir) + "/" + name;
            if (OdState::save(m_dataDir, dest, err, &n)) {
                achNote("odstate_saved");
                setOdStateMsg("Saved " + dest + "  (" + std::to_string(n) + " files)", false);
            }
            else
                setOdStateMsg(err, true);
#endif
            m_odStatePrompt = ODP_NONE;
        }
        return;
    }

    if (m_odStatePrompt == ODP_PICK_FILE) {
        int count = (int)m_odStateFiles.size();
        if (count == 0) { m_odStatePrompt = ODP_NONE; return; }
        if (IsKeyPressed(KEY_UP))   { m_odStatePick = (m_odStatePick + count - 1) % count; Audio::get().playSfx("hover"); }
        if (IsKeyPressed(KEY_DOWN)) { m_odStatePick = (m_odStatePick + 1) % count;         Audio::get().playSfx("hover"); }
        if (IsKeyPressed(KEY_ENTER)) {
            std::string chosen = m_odStateFiles[m_odStatePick];
            m_odStatePrompt = ODP_NONE;
            applyOdStateLoad(chosen, false);   // may raise the mods warning
        }
        return;
    }

    if (m_odStatePrompt == ODP_MODS_WARNING) {
        // Enter is deliberately NOT the accept key. This prompt appears at the
        // end of a flow driven by Enter, and a player still pressing it would
        // accept executable content without having read anything.
        if (IsKeyPressed(KEY_Y)) {
            std::string path = m_odStatePending;
            m_odStatePending.clear();
            m_odStatePrompt = ODP_NONE;
            applyOdStateLoad(path, true);
#ifdef __EMSCRIPTEN__
            std::remove(path.c_str());
#endif
        } else if (IsKeyPressed(KEY_N)) {
            m_odStatePrompt = ODP_NONE;
            m_odStatePending.clear();
            setOdStateMsg("Restore cancelled", false);
        }
        return;
    }
}

void Game::drawOdStatePrompt() {
    if (m_odStatePrompt == ODP_NONE) return;

    // Over everything, and dark enough that the menu behind is plainly not what
    // the keyboard is talking to.
    DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 190});
    int boxW = 620, boxH = 190;
    if (m_odStatePrompt == ODP_PICK_FILE)
        boxH = 130 + std::min((int)m_odStateFiles.size(), 8) * 26;
    int boxX = m_screenW / 2 - boxW / 2;
    int boxY = m_screenH / 2 - boxH / 2;
    Color accent = hexToColor(m_config.accent());
    DrawRectangleRounded({(float)boxX, (float)boxY, (float)boxW, (float)boxH}, 0.05f, 8, {18, 18, 22, 245});
    DrawRectangleRoundedLines({(float)boxX, (float)boxY, (float)boxW, (float)boxH}, 0.05f, 8, accent);

    int pad = 22;
    int y = boxY + pad;

    if (m_odStatePrompt == ODP_SAVE_NAME) {
        DrawText(T("Save your progress as"), boxX + pad, y, 22, accent);
        y += 34;
#ifdef __EMSCRIPTEN__
        const char* where = "Your browser will download it. Keep it safe -- closing this tab loses everything else.";
#else
        static std::string whereBuf;
        whereBuf = "Written to " + OdState::defaultSaveDir(m_dataDir);
        const char* where = whereBuf.c_str();
#endif
        DrawText(where, boxX + pad, y, 14, Color{150, 150, 160, 255});
        y += 30;

        Rectangle field = {(float)(boxX + pad), (float)y, (float)(boxW - pad * 2), 34.0f};
        DrawRectangleRounded(field, 0.2f, 6, {30, 30, 36, 255});
        DrawRectangleRoundedLines(field, 0.2f, 6, Color{90, 90, 100, 255});
        std::string shown = m_odStateName;
        if (((int)(GetTime() * 2)) % 2 == 0) shown += "_";      // caret
        DrawText(shown.c_str(), boxX + pad + 8, y + 8, 18, WHITE);
        y += 46;
        DrawText(T("Enter to save     Esc to cancel"), boxX + pad, y, 14, Color{140, 140, 150, 255});
        return;
    }

    if (m_odStatePrompt == ODP_PICK_FILE) {
        DrawText(T("Restore which .odstate?"), boxX + pad, y, 22, accent);
        y += 36;
        int shown = std::min((int)m_odStateFiles.size(), 8);
        int first = std::max(0, std::min(m_odStatePick - shown + 1, (int)m_odStateFiles.size() - shown));
        for (int i = 0; i < shown; ++i) {
            int idx = first + i;
            bool sel = (idx == m_odStatePick);
            std::string base = m_odStateFiles[idx];
            auto slash = base.find_last_of('/');
            if (slash != std::string::npos) base = base.substr(slash + 1);
            if (sel) DrawRectangle(boxX + pad - 6, y - 3, boxW - pad * 2 + 12, 24, {255, 255, 255, 18});
            DrawText(base.c_str(), boxX + pad, y, 17, sel ? WHITE : Color{160, 160, 170, 255});
            y += 26;
        }
        y += 8;
        DrawText(T("Enter to restore     Esc to cancel"), boxX + pad, y, 14, Color{140, 140, 150, 255});
        return;
    }

    if (m_odStatePrompt == ODP_MODS_WARNING) {
        DrawText(T("This archive contains mods"), boxX + pad, y, 22, Color{240, 190, 90, 255});
        y += 34;
        DrawText(TextFormat(T("%d installed mod%s will be restored along with your saves."),
                            m_odStatePendingMods, m_odStatePendingMods == 1 ? "" : "s"),
                 boxX + pad, y, 16, Color{215, 215, 225, 255});
        y += 24;
        DrawText(T("Mods run code inside the game. Restore them only from an archive you trust."),
                 boxX + pad, y, 15, Color{190, 190, 200, 255});
        y += 34;
        DrawText(T("Y  restore everything        N  cancel"), boxX + pad, y, 16, WHITE);
        return;
    }
}

// ────────────────────────────────────────────────────────────────────────────
// drawSingleplayerMenu
// ────────────────────────────────────────────────────────────────────────────
void Game::drawSingleplayerMenu() {
    // The theme's "singleplayer" screen if it has one (Classic: the background, and
    // the body below over the whole window); else exactly that, directly.
    if (drawThemedScreen("singleplayer")) return;
    drawMenuBackground();
    drawSingleplayerBody();
}

void Game::drawSingleplayerBody() {
    int centerX = m_screenW / 2;
    int fontSize = 30;
    int itemH = 50;

    DrawRectangleGradientV(0, 0, m_screenW, 200, {0, 0, 0, 200}, {0, 0, 0, 0});

    // Title
    const char* title = "Play Singleplayer";
    int titleSize = 50;
    int titleW = MeasureText(title, titleSize);
    DrawText(title, centerX - titleW / 2, 120, titleSize, hexToColor(m_config.accent()));

    // Buttons
    int count = SINGLEPLAYER_COUNT;
    int startY = m_screenH / 2 - (count * itemH) / 2 + 30;

    Vector2 mouse = getMouse();
    int hovered = -1;
    for (int i = 0; i < count; ++i) {
        int y = startY + i * itemH;
        int tw = MeasureText(SINGLEPLAYER_ITEMS[i], fontSize);
        Rectangle rect = { (float)(centerX - tw / 2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10) };
        if (CheckCollisionPointRec(mouse, rect)) { hovered = i; break; }
    }

    for (int i = 0; i < count; ++i) {
        int y = startY + i * itemH;
        bool isSelected = (i == m_menuIndex);
        bool isHovered = (i == hovered);
        Color textColor = isSelected ? hexToColor(m_config.accent()) : (isHovered ? WHITE : LIGHTGRAY);
        Color bgColor = isHovered ? Color{255, 255, 255, 16} : BLANK;

        int tw = MeasureText(SINGLEPLAYER_ITEMS[i], fontSize);
        Rectangle rect = { (float)(centerX - tw / 2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10) };
        DrawRectangleRounded(rect, 0.1f, 8, bgColor);
        DrawText(SINGLEPLAYER_ITEMS[i], centerX - tw / 2, y, fontSize, textColor);

        if (isSelected) {
            int underlineW = tw + 20;
            DrawRectangle(centerX - underlineW / 2, y + fontSize + 4, underlineW, 2, hexToColor(m_config.accent()));
        }
    }

    // Back button
    int backY = m_screenH - 80;
    const char* backLabel = "Back";
    int backW = MeasureText(backLabel, 22);
    bool backHovered = CheckCollisionPointRec(mouse, { (float)(centerX - backW/2 - 15), (float)(backY - 5), (float)(backW + 30), 34 });
    Color backColor = backHovered ? WHITE : Color{160, 160, 170, 255};
    DrawText(backLabel, centerX - backW / 2, backY, 22, backColor);
}

// ────────────────────────────────────────────────────────────────────────────
// updateSingleplayerMenu
// ────────────────────────────────────────────────────────────────────────────
void Game::updateSingleplayerMenu() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "singleplayer", "singleplayer_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;
    int count = SINGLEPLAYER_COUNT;

    // This submenu is hand-rolled rather than drawn through drawMenuList, which
    // is why it was the one menu in the game that answered to nothing.
    if (IsKeyPressed(KEY_UP))   { m_menuIndex = (m_menuIndex + count - 1) % count; Audio::get().playSfx("hover"); }
    if (IsKeyPressed(KEY_DOWN)) { m_menuIndex = (m_menuIndex + 1) % count;         Audio::get().playSfx("hover"); }
    if (IsKeyPressed(KEY_ESCAPE)) { Audio::get().playSfx("back"); m_currentScreen = SCREEN_MENU; return; }

    Vector2 mouse = getMouse();
    int centerX = m_screenW / 2;
    int itemH = 50;
    int startY = m_screenH / 2 - (count * itemH) / 2 + 30;
    int hovered = -1;

    for (int i = 0; i < count; ++i) {
        int y = startY + i * itemH;
        int tw = MeasureText(SINGLEPLAYER_ITEMS[i], 30);
        if (CheckCollisionPointRec(mouse, { (float)(centerX - tw/2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10) }))
            { hovered = i; break; }
    }

    // Back button
    int backY = m_screenH - 80;
    const char* backLabel = "Back";
    int backW = MeasureText(backLabel, 22);
    bool backHovered = CheckCollisionPointRec(mouse, { (float)(centerX - backW/2 - 15), (float)(backY - 5), (float)(backW + 30), 34 });

    // On entering a row, not while sitting in it.
    const int hoverNow = backHovered ? 1000 : hovered;
    if (hoverNow != m_lastMenuHover) {
        if (hoverNow >= 0) Audio::get().playSfx("hover");
        m_lastMenuHover = hoverNow;
    }

    bool activate = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE);
    if (clickReleasedHere()) {
        if (backHovered) {
            Audio::get().playSfx("back");
            m_currentScreen = SCREEN_MENU;
            return;
        }
        if (hovered >= 0) {
            m_menuIndex = hovered;
            activate = true;
        }
    }
    if (activate) Audio::get().playSfx("click_heavy");

    if (activate) {
        m_menuIndex = std::clamp(m_menuIndex, 0, count - 1);
        switch (m_menuIndex) {
            case 0: // New World
                loadMapEntries();
                m_mapTabIndex = 0;
                m_mapIndex = 0;
                m_mapScroll = 0;
                m_currentScreen = SCREEN_MAP_SELECT;
                break;
            case 1: // Load World
                openLoadWorld();
                break;
        }
    }
}

// Load World: the saves list. Says so on the menu when there is nothing to load.
void Game::openLoadWorld() {
    m_worldPreview = m_worldPreviewSel = -1;
    scanDirectory(m_dataDir + "saves", ".odsv", m_fileItems);
    if (m_fileItems.empty()) {
        m_menuFeedback = "No worlds found in data/saves/. Start a new game and save first!";
        m_menuFeedbackTimer = 3.0f;
    } else {
        m_worldInfos.clear();
        for (auto& fn : m_fileItems) {
            const SaveMetadata& meta = saveMeta(fn);   // cached; see m_saveMetaCache
            SaveWorldInfo wi;
            wi.filename = fn;
            wi.worldName = meta.saveName.empty() ? fn : meta.saveName;
            wi.version = meta.version.empty() ? "unknown" : meta.version;
            wi.lastPlayed = meta.lastPlayed.empty() ? "unknown" : meta.lastPlayed;
            wi.turnCount = meta.turnCount;
            wi.campaign = !meta.campaignId.empty();
            wi.pinned = std::find(m_config.pinnedSaves.begin(),
                                  m_config.pinnedSaves.end(), fn)
                        != m_config.pinnedSaves.end();
            m_worldInfos.push_back(wi);
        }
        sortWorldInfos();
        m_browsingSaves = true;
        m_fileIndex = 0;
        m_fileScroll = 0;
        m_showDeleteConfirm = false;
        m_showWorldSettings = false;
        m_currentScreen = SCREEN_FILE_BROWSER;
    }
}

// ────────────────────────────────────────────────────────────────────────────
// drawCampaignsMenu / updateCampaignsMenu
//
// Hard, scripted scenarios, each played as one country. The list is
// data/STDmaps/campaigns_index.json -- written by tools/generate_scenario.py
// for every scenario with a "campaign" block -- so the screen draws without
// opening an archive, the way the new-world browser reads maps_index.json.
// A world started here carries the campaign's id, which is what puts the
// flame on it in Load World.
// ────────────────────────────────────────────────────────────────────────────
void Game::scanCampaigns() {
    m_campaignsScanned = true;
    m_campaignsLang = od::i18n::language();
    m_campaignEntries.clear();
    const std::string text = odFile::readAll(m_dataDir + "STDmaps/campaigns_index.json");
    if (text.empty()) return;
    try {
        for (const auto& e : nlohmann::json::parse(text)) {
            CampaignEntry c;
            c.id = e.value("id", "");
            c.name = e.value("name", "");
            c.file = e.value("filename", "");
            c.date = e.value("date", "");
            c.player = e.value("player", "");
            c.playerName = e.value("player_name", c.player);
            c.description = e.value("description", "");
            c.thumb = e.value("thumbnail", "");
            // The campaign's own translation of its card, copied into the
            // index from its lang/<code>.json when it was built: the screen
            // is drawn before any archive is opened.
            if (e.contains("i18n") && e["i18n"].contains(m_campaignsLang)) {
                const auto& t = e["i18n"][m_campaignsLang];
                c.name = t.value("name", c.name);
                c.date = t.value("date", c.date);
                c.playerName = t.value("player_name", c.playerName);
                c.description = t.value("description", c.description);
            }
            if (!c.file.empty() && !c.player.empty()) m_campaignEntries.push_back(std::move(c));
        }
    } catch (...) {
        LoadLog() << "[Campaigns] campaigns_index.json is unreadable" << std::endl;
        m_campaignEntries.clear();
    }
}

void Game::startCampaign(const CampaignEntry& e) {
    // Named for the campaign, numbered if played before, like Quick Start.
    std::string name = e.name;
    std::string savePath = m_dataDir + "saves/" + name + ".odsv";
    struct stat chkStat;
    for (int suffix = 1; stat(savePath.c_str(), &chkStat) == 0; ++suffix) {
        name = e.name + " (" + std::to_string(suffix) + ")";
        savePath = m_dataDir + "saves/" + name + ".odsv";
    }
    // Rides the Quick Start loader: country select is skipped and the
    // campaign's country committed and framed. The map's own "player" says
    // the same, so a campaign opened any other way is played the same way.
    m_quickStartPending = true;
    Audio::get().playSfx("confirm");
    startNewGameWithName(m_dataDir + "STDmaps/" + e.file, name);
    m_forcedStartIso = e.player;   // startNewGameWithName clears it
}

Rectangle Game::campaignCardRect(int i) const {
    const float w = std::min(760.0f, (float)m_screenW - 80.0f);
    const float h = 112.0f, gap = 14.0f;
    // Scrolled by whole cards (m_campaignFirst), so a card is never cut in half
    // and nothing has to be clipped in whatever space a theme draws the body.
    return {std::round((m_screenW - w) * 0.5f), 200.0f + (i - m_campaignFirst) * (h + gap), w, h};
}

// THE LIST SCROLLS. It used to stop drawing at the bottom of the window, and
// campaigns are not in the map browser, so at 1600x900 seven of the eleven
// could not be seen or started at all (Dec 2026).
int Game::campaignCardsVisible() const {
    const float h = 112.0f, gap = 14.0f;
    return std::max(1, (int)((m_screenH - 100.0f - 200.0f + gap) / (h + gap)));
}

void Game::drawCampaignsMenu() {
    // The theme's "campaigns" screen if it has one (Classic: the background, and
    // the body below over the whole window); else exactly that, directly.
    if (drawThemedScreen("campaigns")) return;
    drawMenuBackground();
    drawCampaignsBody();
}

void Game::drawCampaignsBody() {
    if (!m_campaignsScanned || m_campaignsLang != od::i18n::language()) scanCampaigns();
    int centerX = m_screenW / 2;

    DrawRectangleGradientV(0, 0, m_screenW, 200, {0, 0, 0, 200}, {0, 0, 0, 0});

    // Title, with a flame to tie it to the badge saves will carry.
    const char* title = T("Campaigns");
    int titleSize = 50;
    int titleW = MeasureText(title, titleSize);
    drawFlameIcon(centerX - titleW / 2 - 30, 110 + titleSize / 2, 24.0f);
    DrawText(title, centerX - titleW / 2, 110, titleSize, hexToColor(m_config.accent()));

    if (m_campaignEntries.empty()) {
        const char* line1 = T("No campaigns yet");
        const char* line2 = T("Challenging scenarios are coming soon.");
        int l1 = MeasureText(line1, 26);
        int l2 = MeasureText(line2, 18);
        DrawText(line1, centerX - l1 / 2, m_screenH / 2 - 20, 26, WHITE);
        DrawText(line2, centerX - l2 / 2, m_screenH / 2 + 16, 18, Color{160, 160, 170, 255});
    }

    const Color accent = hexToColor(m_config.accent());
    const Color dim{160, 160, 170, 255};
    Vector2 mouse = getMouse();
    for (int i = 0; i < (int)m_campaignEntries.size(); ++i) {
        const CampaignEntry& c = m_campaignEntries[i];
        if (i < m_campaignFirst) continue;
        const Rectangle r = campaignCardRect(i);
        if (r.y + r.height > m_screenH - 100) break;
        const bool hot = CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.08f, 8, hot ? Color{40, 40, 56, 235} : Color{24, 24, 34, 220});
        DrawRectangleRoundedLines(r, 0.08f, 8, hot ? accent : Color{70, 70, 90, 255});

        // The map as it starts, at the left.
        const Rectangle th{r.x + 12, r.y + 16, 160, 80};
        Texture2D tex = c.thumb.empty() ? Texture2D{} : getThumbTexture(m_dataDir + "STDmaps/" + c.thumb);
        if (tex.id > 0) {
            DrawTexturePro(tex, {0, 0, (float)tex.width, (float)tex.height}, th, {0, 0}, 0.0f, WHITE);
        } else {
            DrawRectangleRec(th, Color{40, 40, 52, 255});
        }
        DrawRectangleLinesEx(th, 1.0f, Color{70, 70, 90, 255});

        const float tx = th.x + th.width + 16, tw = r.x + r.width - tx - 16;
        DrawText(c.name.c_str(), (int)tx, (int)r.y + 14, 24, hot ? accent : WHITE);
        const std::string sub = TextFormat(T("%s -- play as %s"), c.date.c_str(),
                                           od::i18n::properName(c.playerName).c_str());
        DrawText(sub.c_str(), (int)tx, (int)r.y + 42, 15, dim);

        // The description, as many lines as fit, the last cut with "...".
        // wrapText, not a split on spaces: Japanese and Chinese have none, and
        // their descriptions ran straight off the right of the screen.
        const std::vector<std::string> lines = wrapText(c.description, 14, (int)tw);
        const int room = std::max(1, (int)((r.y + r.height - 6 - (r.y + 64)) / 17));
        for (int k = 0; k < (int)lines.size() && k < room; ++k) {
            std::string line = lines[k];
            if (k == room - 1 && k + 1 < (int)lines.size()) {
                // Room for the ellipsis: drop characters (whole UTF-8 ones) until it fits.
                while (!line.empty() && MeasureText((line + "...").c_str(), 14) > tw) {
                    size_t cut = line.size() - 1;
                    while (cut > 0 && (line[cut] & 0xC0) == 0x80) --cut;
                    line.erase(cut);
                }
                line += "...";
            }
            DrawText(line.c_str(), (int)tx, (int)(r.y + 64 + k * 17), 14, Color{200, 200, 210, 255});
        }
    }

    // More above or below: a caret at the list's edge, and "3 / 11" beside it.
    const int total = (int)m_campaignEntries.size(), shown = campaignCardsVisible();
    if (total > shown) {
        const Rectangle top = campaignCardRect(m_campaignFirst);
        const float cx = top.x + top.width + 22;
        const float y0 = top.y, y1 = top.y + shown * 126.0f - 14.0f;
        const Color on = accent, off{70, 70, 90, 255};
        const bool up = m_campaignFirst > 0, down = m_campaignFirst + shown < total;
        DrawTriangle({cx, y0}, {cx - 8, y0 + 12}, {cx + 8, y0 + 12}, up ? on : off);
        DrawTriangle({cx - 8, y1 - 12}, {cx, y1}, {cx + 8, y1 - 12}, down ? on : off);
        // The thumb: where the visible cards sit in the whole list.
        const float trackY = y0 + 18, trackH = (y1 - 18) - trackY;
        DrawRectangle((int)cx - 1, (int)trackY, 2, (int)trackH, off);
        const float th = std::max(12.0f, trackH * shown / total);
        const float ty = trackY + (trackH - th) * m_campaignFirst / std::max(1, total - shown);
        DrawRectangle((int)cx - 3, (int)ty, 6, (int)th, on);
    }

    // Back button (bottom-centre, matching the singleplayer submenu).
    int backY = m_screenH - 80;
    const char* backLabel = T("Back");
    int backW = MeasureText(backLabel, 22);
    bool backHovered = CheckCollisionPointRec(mouse, { (float)(centerX - backW/2 - 15), (float)(backY - 5), (float)(backW + 30), 34 });
    Color backColor = backHovered ? WHITE : Color{160, 160, 170, 255};
    DrawText(backLabel, centerX - backW / 2, backY, 22, backColor);
}

void Game::updateCampaignsMenu() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "campaigns", "campaigns_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;
    if (IsKeyPressed(KEY_ESCAPE)) {
        Audio::get().playSfx("back");
        m_campaignsScanned = false;   // re-read next time: a campaign may have been built since
        m_currentScreen = SCREEN_MENU;
        return;
    }
    if (!m_campaignsScanned) scanCampaigns();

    Vector2 mouse = getMouse();
    int centerX = m_screenW / 2;
    int backY = m_screenH - 80;
    const char* backLabel = T("Back");
    int backW = MeasureText(backLabel, 22);
    bool backHovered = CheckCollisionPointRec(mouse, { (float)(centerX - backW/2 - 15), (float)(backY - 5), (float)(backW + 30), 34 });

    {
        const int maxFirst = std::max(0, (int)m_campaignEntries.size() - campaignCardsVisible());
        int step = 0;
        const float wheel = GetMouseWheelMove();
        if (wheel < 0) step = 1; else if (wheel > 0) step = -1;
        if (IsKeyPressed(KEY_DOWN)) step = 1;
        if (IsKeyPressed(KEY_UP)) step = -1;
        if (IsKeyPressed(KEY_PAGE_DOWN)) step = campaignCardsVisible();
        if (IsKeyPressed(KEY_PAGE_UP)) step = -campaignCardsVisible();
        m_campaignFirst = std::clamp(m_campaignFirst + step, 0, maxFirst);   // and after a resize
    }

    int card = -1;
    for (int i = m_campaignFirst; i < (int)m_campaignEntries.size(); ++i) {
        const Rectangle r = campaignCardRect(i);
        if (r.y + r.height > m_screenH - 100) break;
        if (CheckCollisionPointRec(mouse, r)) { card = i; break; }
    }

    const int hoverNow = backHovered ? 1000 : card;
    if (hoverNow != m_lastMenuHover) {
        if (hoverNow >= 0) Audio::get().playSfx("hover");
        m_lastMenuHover = hoverNow;
    }

    if (clickReleasedHere()) {
        if (backHovered) {
            Audio::get().playSfx("back");
            m_campaignsScanned = false;
            m_currentScreen = SCREEN_MENU;
        } else if (card >= 0) {
            const CampaignEntry e = m_campaignEntries[card];   // a copy: the load clears state
            startCampaign(e);
        }
    }
}

// ────────────────────────────────────────────────────────────────────────────
// drawCountrySelect
// ────────────────────────────────────────────────────────────────────────────
void Game::drawCountrySelect() {
    // The theme's "country_select" screen if it has one (Classic: the game's own drawing,
    // below, over the whole window); else exactly that, directly.
    if (drawThemedScreen("country_select")) return;
    drawCountrySelectBody();
}

void Game::drawCountrySelectBody() {
    if (!m_renderer) return;
    // Render the political map as the background
    m_renderer->draw(m_landSea, m_provinces, m_countries);

    // Top gradient for title readability
    DrawRectangleGradientV(0, 0, m_screenW, 110, {0, 0, 0, 200}, {0, 0, 0, 0});

    int centerX = m_screenW / 2;

    // Title
    DrawText(T("SELECT YOUR COUNTRY"), centerX - MeasureText(T("SELECT YOUR COUNTRY"), 40) / 2, 15, 40, hexToColor(m_config.accent()));
    DrawText(T("Click on a country on the map to play, or use the button below"),
             centerX - MeasureText(T("Click on a country on the map to play, or use the button below"), 18) / 2, 60, 18, LIGHTGRAY);

    // "Continue as Spectator" button (bottom-right)
    const char* spectateText = "Continue as Spectator";
    int specBtnW = MeasureText(spectateText, 20) + 30;
    int specBtnH = 40;
    int specBtnX = m_screenW - specBtnW - 20;
    int specBtnY = m_screenH - specBtnH - 20;
    DrawRectangleRounded({(float)specBtnX, (float)specBtnY, (float)specBtnW, (float)specBtnH}, 0.3f, 8, {60, 60, 80, 200});
    DrawRectangleRoundedLines({(float)specBtnX, (float)specBtnY, (float)specBtnW, (float)specBtnH}, 0.3f, 8, {120, 120, 140, 200});
    int specTextW = MeasureText(spectateText, 20);
    DrawText(spectateText, specBtnX + (specBtnW - specTextW) / 2, specBtnY + (specBtnH - 20) / 2, 20, WHITE);

    // Confirmation popup
    if (m_pendingCountryId > 0) {
        const Country* c = m_countries.getCountry(m_pendingCountryId);
        if (c) {
            const CountryConfirmLayout L = countryConfirmLayout();

            // Dim background
            DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 120});

            DrawRectangleRounded(L.box, 0.2f, 8, {30, 30, 50, 255});
            DrawRectangleRoundedLines(L.box, 0.2f, 8, {100, 100, 160, 255});

            std::string question = "Play as " + c->name + "?";
            DrawText(question.c_str(),
                     (int)(L.box.x + (L.box.width - MeasureText(question.c_str(), 24)) / 2),
                     (int)L.questionY, 24, WHITE);

            // The flag keeps its own aspect ratio inside L.flag rather than
            // being stretched to fill it: a 3:2 ensign and a 2:1 banner are not
            // the same picture, and one of them was coming out wrong.
            auto fit = m_countryFlags.find(m_pendingCountryId);
            if (fit != m_countryFlags.end() && fit->second.id > 0 && fit->second.height > 0) {
                float scale = L.flag.height / (float)fit->second.height;
                float drawW = fit->second.width * scale;
                if (drawW > L.flag.width) {          // very wide ensign: fit by width instead
                    scale = L.flag.width / (float)fit->second.width;
                    drawW = L.flag.width;
                }
                const float drawH = fit->second.height * scale;
                DrawTexturePro(fit->second,
                    {0, 0, (float)fit->second.width, (float)fit->second.height},
                    {L.flag.x + (L.flag.width - drawW) / 2,
                     L.flag.y + (L.flag.height - drawH) / 2, drawW, drawH},
                    {0, 0}, 0, WHITE);
            } else {
                DrawRectangle((int)(L.flag.x + L.flag.width / 4), (int)L.flag.y,
                              (int)(L.flag.width / 2), (int)L.flag.height, c->color);
            }

            DrawRectangleRounded(L.yes, 0.3f, 6, {50, 180, 70, 255});
            DrawText(T("Yes"), (int)(L.yes.x + (L.yes.width - MeasureText(T("Yes"), 20)) / 2),
                     (int)(L.yes.y + (L.yes.height - 20) / 2), 20, WHITE);

            DrawRectangleRounded(L.no, 0.3f, 6, {200, 60, 60, 255});
            DrawText(T("No"), (int)(L.no.x + (L.no.width - MeasureText(T("No"), 20)) / 2),
                     (int)(L.no.y + (L.no.height - 20) / 2), 20, WHITE);
        }
    }

    // ESC hint
    const char* escHint = "ESC: back to menu";
    DrawText(escHint, centerX - MeasureText(escHint, 14) / 2, m_screenH - 8, 14, GRAY);
}

// ────────────────────────────────────────────────────────────────────────────
// countryConfirmLayout
// ────────────────────────────────────────────────────────────────────────────
Game::CountryConfirmLayout Game::countryConfirmLayout() const {
    // The box was 150 tall and could not hold what was put in it. The flag was
    // drawn at +60 with a height of 60, so it ended at +120; the buttons sat at
    // popH-35-20 = +95. Twenty-five pixels of overlap, which is why the flag
    // appeared to be behind Yes and No and looked enormous -- it was not
    // oversized so much as sharing its space with the buttons.
    constexpr float kW = 400, kH = 200;
    constexpr float kBtnW = 90, kBtnH = 38;

    CountryConfirmLayout L;
    L.box = {(float)((m_screenW - (int)kW) / 2), (float)((m_screenH - (int)kH) / 2), kW, kH};
    L.questionY = L.box.y + 24;

    // Between the question and the buttons, with room to spare on both sides.
    //
    // A confirmation, not a flag viewer. 66 tall filled most of the box and
    // read as the subject of the dialog rather than a label on it -- the
    // question is what the player is answering. 44 is enough to recognise a
    // flag by and leaves the box breathing room.
    L.flag = {L.box.x + 70, L.box.y + 60, kW - 140, 44};

    const float btnY = L.box.y + kH - kBtnH - 22;
    L.yes = {L.box.x + (kW / 2 - kBtnW) / 2, btnY, kBtnW, kBtnH};
    L.no  = {L.box.x + kW / 2 + (kW / 2 - kBtnW) / 2, btnY, kBtnW, kBtnH};
    return L;
}

// ────────────────────────────────────────────────────────────────────────────
// updateCountrySelect
// ────────────────────────────────────────────────────────────────────────────
void Game::updateCountrySelect() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "country_select", "country_select_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;
    if (m_playableCountryIds.empty()) {
        if (IsKeyPressed(KEY_ESCAPE)) { m_popupQueue.clear(); unloadGameData(); m_currentScreen = SCREEN_MENU; }
        return;
    }

    // Update renderer for fly-to animation
    m_renderer->update(GetFrameTime());

    Vector2 mouse = getMouse();
    int mx = (int)mouse.x;
    int my = (int)mouse.y;

    // Spectator button rect (must match drawCountrySelect)
    const char* spectateText = "Continue as Spectator";
    int specBtnW = MeasureText(spectateText, 20) + 30;
    int specBtnH = 40;
    Rectangle specBtnRect = {
        (float)(m_screenW - specBtnW - 20),
        (float)(m_screenH - specBtnH - 20),
        (float)specBtnW,
        (float)specBtnH
    };

    // From the one layout the popup is drawn with, so these cannot drift apart.
    const CountryConfirmLayout confirm = countryConfirmLayout();
    const Rectangle yesRect = confirm.yes;
    const Rectangle noRect  = confirm.no;

    // --- Hover detection ---
    if (m_pendingCountryId == 0) {
        int px, py;
        m_renderer->screenToPixel((float)mx, (float)my, px, py);
        int hoveredProv = 0;
        if (px >= 0 && px < m_landSea.getWidth() && py >= 0 && py < m_landSea.getHeight()) {
            const Province* prov = m_provinces.getProvince(px, py);
            if (prov) {
                // Check if this province's country is playable
                int cid = prov->countryId;
                if (cid != UNC_CID && cid != BLC_CID) {
                    auto it = std::find(m_playableCountryIds.begin(), m_playableCountryIds.end(), cid);
                    if (it != m_playableCountryIds.end()) {
                        hoveredProv = prov->id;
                    }
                }
            }
        }
        // Update selection glow only when hovered province changes (skip during fly-to lock)
        if (m_flyToLockTimer > 0) {
            m_flyToLockTimer--;
        } else if (hoveredProv != m_renderer->getSelectedProvinceId()) {
            m_renderer->setSelectedProvince(hoveredProv);
            m_renderer->rebuildSelectionGlow();
        }
    }

    // --- Click detection (only when no popup is active) ---
    if (m_pendingCountryId == 0) {
        // Left click on map → detect country
        if (clickReleasedHere() && !m_renderer->getWasDragged()) {
            // Check if we clicked on the spectator button
            if (CheckCollisionPointRec(mouse, specBtnRect)) {
                // Spectator mode
                m_playerCountryId = SPC_CID;
                achWorldStarted(false);
                // Sync per-country research
                for (auto& n : m_researchNodes)
                    n.researched = false;
                m_pendingCountryId = 0;
                LoadLog() << "  Player selected: SPECTATOR" << std::endl;
                if (!m_currentSavePath.empty()) {
                    SaveManager::updatePlayerCountry(m_currentSavePath, SPC_CID);
                }
                m_dpiScale = pointerScale();
                m_screenW = GetScreenWidth();
                m_screenH = GetScreenHeight();
                if (m_renderer) {
                    m_renderer->resize(m_screenW, m_screenH);
                    m_renderer->setDpiScale(m_dpiScale);
                    m_renderer->setBlockLeftPan(false);
                }
                m_currentScreen = SCREEN_PLAYING;
                return;
            }
            // Check if we clicked on the map (not on UI elements)
            bool onUI = CheckCollisionPointRec(mouse, {0, 0, (float)m_screenW, 110}) ||
                        CheckCollisionPointRec(mouse, specBtnRect);
            if (!onUI) {
                int px, py;
                m_renderer->screenToPixel((float)mx, (float)my, px, py);
                if (px >= 0 && px < m_landSea.getWidth() && py >= 0 && py < m_landSea.getHeight()) {
                    const Province* prov = m_provinces.getProvince(px, py);
                    if (prov) {
                        int cid = prov->countryId;
                        auto it = std::find(m_playableCountryIds.begin(), m_playableCountryIds.end(), cid);
                        if (it != m_playableCountryIds.end()) {
                            m_pendingCountryId = cid;
                        }
                    }
                }
            }
        }

        // ESC to go back to menu
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_renderer->setBlockLeftPan(false);
            m_renderer->setShowCountryNames(false);
            m_pendingCountryId = 0;
            unloadGameData();
            m_currentScreen = SCREEN_MENU;
        }
    } else {
        // --- Confirmation popup active ---
        if (clickReleasedHere()) {
            if (CheckCollisionPointRec(mouse, yesRect)) {
                // Confirm: play as this country. The work itself lives in
                // commitPlayerCountry, because Quick Start reaches gameplay
                // without ever drawing this popup and must arrive in exactly
                // the same state -- techs unlocked, save stamped, renderer
                // handed back to the player.
                commitPlayerCountry(m_pendingCountryId);
                m_pendingCountryId = 0;
            } else if (CheckCollisionPointRec(mouse, noRect)) {
                // Cancel
                m_pendingCountryId = 0;
            }
        }

        // ESC also cancels the popup
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_pendingCountryId = 0;
        }
    }
}

// ────────────────────────────────────────────────────────────────────────────
// commitPlayerCountry — take a country and enter gameplay as it
//
// Everything that has to be true the moment SCREEN_PLAYING starts. Two callers
// reach it: the country-select popup's Yes button, and Quick Start, which never
// shows that popup at all. It was inline in the popup handler, which meant the
// only way to start a game as somebody was to draw a dialog and click it.
// ────────────────────────────────────────────────────────────────────────────
void Game::commitPlayerCountry(int countryId) {
    m_playerCountryId = countryId;
    achPlayerChose(countryId);
    fogPlayerChanged();
    const Country* pc = m_countries.getCountry(m_playerCountryId);
    LoadLog() << "[DIAG] Player confirmed country " << m_playerCountryId
              << " (" << (pc ? pc->isoA3 : "?") << ")" << std::endl;
    auto compassIt = m_countryCompass.find(m_playerCountryId);
    if (compassIt != m_countryCompass.end()) {
        LoadLog() << "[DIAG]   Compass: econ=" << compassIt->second.economic
                  << " soc=" << compassIt->second.social << std::endl;
    } else {
        LoadLog() << "[DIAG]   NO COMPASS ENTRY!" << std::endl;
    }
    // Auto-unlock techs matching built industry/fort/port levels
    {
        int maxInd = 0, maxFort = 0, maxPort = 0;
        for (auto& [pid, p] : m_provinces.getAllProvinces()) {
            if (p.countryId != m_playerCountryId) continue;
            auto it = m_provinceIndustry.find(pid);
            if (it != m_provinceIndustry.end()) {
                if (it->second.level > maxInd) maxInd = it->second.level;
                if (it->second.fortification > maxFort) maxFort = it->second.fortification;
            }
            auto pt = m_provincePorts.find(pid);
            if (pt != m_provincePorts.end() && pt->second.level > maxPort)
                maxPort = pt->second.level;
        }
        std::function<void(const std::string&)> unlockRec;
        unlockRec = [&](const std::string& nodeId) {
            for (auto& n : m_researchNodes) {
                if (n.id == nodeId) {
                    if (m_countryResearched[m_playerCountryId].count(n.id)) return;
                    // Don't unlock if a mutex sibling is already researched
                    if (n.mutexGroup > 0) {
                        for (auto& sib : m_researchNodes) {
                            if (sib.id != nodeId && sib.mutexGroup == n.mutexGroup && m_countryResearched[m_playerCountryId].count(sib.id))
                                return;
                        }
                    }
                    m_countryResearched[m_playerCountryId].insert(n.id);
                    for (auto& dep : n.deps)
                        unlockRec(dep);
                    break;
                }
            }
        };
        for (auto& n : m_researchNodes) {
            if (n.industryLevel > 0 && n.industryLevel <= maxInd)
                unlockRec(n.id);
            if (n.fortLevel > 0 && n.fortLevel <= maxFort)
                unlockRec(n.id);
            if (n.portLevel > 0 && n.portLevel <= maxPort)
                unlockRec(n.id);
        }
        bool hasCarrier = false;
        for (auto& ship : m_ships) {
            if (ship.countryId == m_playerCountryId) {
                m_countryResearched[m_playerCountryId].insert("navy1");
                if (ship.type == "carrier") hasCarrier = true;
            }
        }
        if (hasCarrier) {
            m_countryResearched[m_playerCountryId].insert("arty1");
        }
    }
    // Sync per-country research into global research nodes
    for (auto& n : m_researchNodes)
        n.researched = hasResearched(n.id, m_playerCountryId);
    LoadLog() << "  Player selected: "
              << (pc ? pc->name : "ID " + std::to_string(m_playerCountryId)) << std::endl;
    if (!m_currentSavePath.empty()) {
        SaveManager::updatePlayerCountry(m_currentSavePath, m_playerCountryId);
    }
    if (m_scriptEngine) m_scriptEngine->onPlayerChosen();
    m_dpiScale = pointerScale();
    m_screenW = GetScreenWidth();
    m_screenH = GetScreenHeight();
    if (m_renderer) {
        m_renderer->resize(m_screenW, m_screenH);
        m_renderer->setDpiScale(m_dpiScale);
        m_renderer->setBlockLeftPan(false);
        m_renderer->setSelectedProvince(0);
        m_renderer->rebuildSelectionGlow();
        m_renderer->setShowCountryNames(false);
    }
    m_currentScreen = SCREEN_PLAYING;
}

// ────────────────────────────────────────────────────────────────────────────
// Quick Start
//
// WHY THIS EXISTS: reaching gameplay took four screens and five clicks — main
// menu, Play Singleplayer, New World, pick a scenario, name a world, then pick
// one country out of up to 185 on a map with no indication which of them is a
// reasonable first go. On the web build that is the whole of a first visit, and
// most visitors spent it in menus.
//
// This is the same code path a normal new game takes — startNewGameWithName,
// the async loader, commitPlayerCountry — with the three questions answered in
// advance rather than a second, shorter loader that could drift away from it.
// ────────────────────────────────────────────────────────────────────────────

// The scenario Quick Start opens. 1939 because it is the one the game's own
// audience arrives looking for, and because it is a world already in motion:
// claims, guarantees and armies are placed on turn one, so something happens
// whether or not the player has worked out what the buttons do yet.
static const char* kQuickStartMap = "STDmaps/1939.odmap";

// Countries to hand a first-time player, best first, by ISO A3.
//
// A first country wants to be recognisable, big enough to survive a mistake,
// and already in a situation — not a great power with nothing to fear and not a
// minor that is gone by turn thirty. The list is tried in order against
// whatever the loaded map actually contains, so a map that has never heard of
// these still gets a sensible answer from the fallback below.
static const char* kQuickStartCountries[] = {
    "FRA",  // industrialised, threatened, and has to choose who to trust
    "GBR",  // the naval game, and an empire that needs holding together
    "ITA",  // middling power with claims in reach and a decision to make
    "POL",  // hard, but the one everyone recognises the position of
    "USA",  // safe, rich, slow — the gentlest of them if nothing else matched
};

int Game::pickQuickStartCountry() const {
    if (m_playableCountryIds.empty()) return 0;

    // Somebody asked for a particular country -- the tutorial does, because
    // its script says the name out loud. An explicit request beats every
    // heuristic below it.
    if (!m_forcedStartIso.empty()) {
        const Country* c = m_countries.getCountryByCode(m_forcedStartIso.c_str());
        if (c && std::find(m_playableCountryIds.begin(), m_playableCountryIds.end(),
                           c->id) != m_playableCountryIds.end())
            return c->id;
        LoadLog() << "[QuickStart] asked for \"" << m_forcedStartIso
                  << "\" and it is not playable here" << std::endl;
    }

    for (const char* iso : kQuickStartCountries) {
        const Country* c = m_countries.getCountryByCode(iso);
        if (!c) continue;
        // Playable is not the same as present: a country can exist in the map's
        // country table and hold no provinces on this scenario's start date.
        if (std::find(m_playableCountryIds.begin(), m_playableCountryIds.end(),
                      c->id) == m_playableCountryIds.end()) continue;
        return c->id;
    }

    // Nothing on the list is here — a custom or generated map. Take the largest
    // country by province count, which on an unknown map is the one most likely
    // to still be standing in twenty turns.
    std::unordered_map<int, int> provCount;
    for (auto& [pid, p] : m_provinces.getAllProvinces()) provCount[p.countryId]++;
    int best = 0, bestN = -1;
    for (int cid : m_playableCountryIds) {
        const int n = provCount.count(cid) ? provCount.at(cid) : 0;
        if (n > bestN) { bestN = n; best = cid; }
    }
    return best;
}

// ────────────────────────────────────────────────────────────────────────────
// startBenchSeat — put a PERSON on the same seat the model is scored on
//
// The whole value of an absolute score is that a person can post one to the
// same scale, so the team knows what the AI's number is worth. That only holds
// if the two runs are the same experiment, which means three things and all of
// them matter:
//
//   the same map and the same country          -- m_forcedStartIso below
//   the same opposition                        -- s_scriptedControl, so every
//     other country plays the frozen hand-written rung rather than the model.
//     Without this a person would be scored against whatever model happens to
//     be on disk today, and their score would rot the moment it was retrained,
//     which is the disease the benchmark exists to cure.
//   the same length                            -- m_benchPlayUntilTurn, which
//     stops and reports rather than trusting anyone to count turns.
//
// See tools/od_bench.py for the seat list and what the number means.
// ────────────────────────────────────────────────────────────────────────────
void Game::startBenchSeat(const std::string& spec, int untilTurn) {
    // "map:ISO" or "map:ISO:rush" -- see tools/od_bench.py for the seat list.
    // A rush seat puts every other country on SCRIPT_BLITZ instead of the
    // ordinary rung, which is the half of the benchmark that measures whether
    // you can survive rather than whether you can play.
    std::string mapName = "1914", iso = spec, world = "rung";
    // A MAP BY PATH as well as by name: "some/where/custom.odmap:ISO[:world]".
    // Split after ".odmap", not at the first colon, so a path that holds a
    // colon itself (C:\\...) still parses. This is how an imported map is
    // played -- Open Fly's live viewer lets a person pick any .odmap.
    std::string seatPart;
    const size_t odmapEnd = spec.find(".odmap:");
    if (odmapEnd != std::string::npos) {
        mapName = spec.substr(0, odmapEnd + 6);
        seatPart = spec.substr(odmapEnd + 7);
    } else if (const size_t colon = spec.find(':'); colon != std::string::npos) {
        mapName = spec.substr(0, colon);
        seatPart = spec.substr(colon + 1);
    }
    if (!seatPart.empty() || odmapEnd != std::string::npos) {
        iso = seatPart;
        const size_t colon2 = seatPart.find(':');
        if (colon2 != std::string::npos) {
            world = seatPart.substr(colon2 + 1);
            iso = seatPart.substr(0, colon2);
        }
    }
    static const std::pair<const char*, const char*> kBenchMaps[] = {
        {"1914", "STDmaps/1914.odmap"}, {"1918", "STDmaps/1918.odmap"},
        {"1939", "STDmaps/1939.odmap"}, {"1945", "STDmaps/1945.odmap"},
        {"1962", "STDmaps/1962.odmap"}, {"modern", "STDmaps/map.odmap"},
    };
    std::string file;
    std::string saveLabel = mapName;
    for (const auto& [name, path] : kBenchMaps)
        if (mapName == name) { file = m_dataDir + path; break; }
    if (file.empty() && mapName.size() > 6 &&
        mapName.compare(mapName.size() - 6, 6, ".odmap") == 0) {
        // As given if it exists, otherwise relative to the data folder. The
        // save is named for the file's stem: a path in a save name would put
        // separators into a file name.
        std::error_code ec;
        file = std::filesystem::exists(mapName, ec) ? mapName : m_dataDir + mapName;
        saveLabel = std::filesystem::path(mapName).stem().string();
    }
    {
        std::error_code ec;
        if (file.empty() || !std::filesystem::exists(file, ec)) {
            LoadLog() << "[BENCH] no scenario named or found at \"" << mapName
                      << "\"" << std::endl;
            m_loadingFailed = true;
            return;
        }
    }

    m_forcedStartIso = iso;
    m_benchPlayUntilTurn = untilTurn;
    m_benchScoreShare = -1.0f;
    // Every other country on the frozen rung -- see the note above.
    AISystem::s_scriptedControl = true;
    // "rush" = the whole world attacks; "hood" = the seat's largest land
    // neighbour does and everyone else plays the rung. See tools/od_bench.py
    // for why one neighbour is the softer of the two, counter-intuitively.
    AISystem::s_exploitVariant =
        (world == "rush" || world == "hood") ? AISystem::SCRIPT_BLITZ : -1;
    m_benchRushNeighbours = (world == "hood") ? 1 : 0;
    // Rides the Quick Start loader so country select is skipped and the seat is
    // committed by pickQuickStartCountry, which honours m_forcedStartIso.
    m_quickStartPending = true;
    LoadLog() << "[BENCH] seat " << mapName << ":" << iso << " (" << world
              << ") for " << untilTurn << " turns, every other country "
              << (world == "rush" ? "ATTACKING without pause"
                  : world == "hood" ? "on the rung, except your largest neighbour"
                                    : "on the scripted rung")
              << std::endl;
    startNewGameWithName(file, "Bench " + saveLabel + " " + iso);
    // ...AND SET THE SEAT AGAIN, BECAUSE startNewGameWithName CLEARS IT.
    //
    // That function clears m_forcedStartIso on its first line -- deliberately,
    // since it is "the one door every new world comes through" and a stale
    // forced country would leak from a tutorial into a real game. The seat was
    // therefore assigned before the door and wiped by it, so --bench-agent has
    // always seated the map's DEFAULT country rather than the one asked for.
    //
    // It went unnoticed because the only seat anyone had played by hand is
    // 1914:FRA:rush, and FRA is 1914's default -- the bug and the intent agreed
    // by luck. Any other seat played the wrong country and reported its score
    // under the requested seat's name.
    m_forcedStartIso = iso;
}

void Game::startQuickStart() {
    achNote("quick_starts");
    // Named for the player, not for the file. Quick Start is the path taken by
    // someone who has not decided to keep anything yet, and "Quick Start" in a
    // world list a week later says what it was.
    std::string name = "Quick Start";
    std::string savePath = m_dataDir + "saves/" + name + ".odsv";
    struct stat chkStat;
    int suffix = 1;
    while (stat(savePath.c_str(), &chkStat) == 0) {
        name = "Quick Start (" + std::to_string(suffix) + ")";
        savePath = m_dataDir + "saves/" + name + ".odsv";
        suffix++;
    }

    // Read by LOAD_FINALIZE, which would otherwise stop at country select.
    // Cleared there, and on a failed load, so an abandoned Quick Start cannot
    // silently choose a country for the next world the player opens by hand.
    m_quickStartPending = true;

    Audio::get().playSfx("confirm");
    startNewGameWithName(m_dataDir + kQuickStartMap, name);
}

// ────────────────────────────────────────────────────────────────────────────
// drawMenuList
// ────────────────────────────────────────────────────────────────────────────
void Game::drawMenuList(const std::vector<std::string>& items, int selectedIndex) {
    DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 160});

    int centerX = m_screenW / 2;
    int centerY = m_screenH / 2;
    int itemH = 50;
    int totalH = (int)items.size() * itemH;
    int startY = centerY - totalH / 2;
    int fontSize = 30;

    Vector2 mouse = getMouse();
    int hovered = -1;
    for (int i = 0; i < (int)items.size(); ++i) {
        int y = startY + i * itemH;
        int textW = MeasureText(items[i].c_str(), fontSize);
        Rectangle rect = { (float)(centerX - textW / 2 - 20), (float)(y - 5), (float)(textW + 40), (float)(itemH - 10) };
        if (CheckCollisionPointRec(mouse, rect)) { hovered = i; break; }
    }

    for (int i = 0; i < (int)items.size(); ++i) {
        int y = startY + i * itemH;
        bool isSelected = (i == selectedIndex);
        bool isHovered = (i == hovered);
        Color textColor = isSelected ? hexToColor(m_config.accent()) : (isHovered ? WHITE : LIGHTGRAY);
        Color bgColor = isHovered ? Color{255, 255, 255, 16} : BLANK;

        int textW = MeasureText(items[i].c_str(), fontSize);
        Rectangle rect = { (float)(centerX - textW / 2 - 20), (float)(y - 5), (float)(textW + 40), (float)(itemH - 10) };
        DrawRectangleRounded(rect, 0.1f, 8, bgColor);
        DrawText(items[i].c_str(), centerX - textW / 2, y, fontSize, textColor);

        if (isSelected) {
            int lineW = textW + 20;
            DrawRectangle(centerX - lineW / 2, y + fontSize + 4, lineW, 2, hexToColor(m_config.accent()));
        }
    }
}

// ────────────────────────────────────────────────────────────────────────────
// drawSettingsFromMenu
// ────────────────────────────────────────────────────────────────────────────
void Game::drawSettingsFromMenu() {
    // The theme's "settings" screen if it has one (Classic: the dimmed
    // background and the settings body); else exactly that, directly.
    if (drawThemedScreen("settings")) return;
    // Draw the menu background with dimming
    drawMenuBackground(true);
    drawSettingsBody();
}

// The settings panel itself: the settings portion of the pause menu.
void Game::drawSettingsBody() {
    m_paused = true;
    drawPauseBody();
}

// ────────────────────────────────────────────────────────────────────────────
// updateSettingsFromMenu
// ────────────────────────────────────────────────────────────────────────────
// The UI scale ladder, in steps a player can tell apart. At file scope because
// two different paths step through it -- the arrow keys and the mouse -- and a
// second copy would be free to drift from this one.
static float UI_SCALE_VALS[] = {0.75f, 0.9f, 1.0f, 1.15f, 1.3f, 1.5f, 1.75f, 2.0f};
static const int   UI_SCALE_STEPS  = (int)(sizeof(UI_SCALE_VALS) / sizeof(UI_SCALE_VALS[0]));

void Game::applyAccessibility() {
    odTheme::setHighContrast(m_config.highContrast);
    odAccess::g_reduceMotion  = m_config.reduceMotion;
    odAccess::g_confirmMode   = m_config.confirmMode;
    odAccess::g_longMessages  = m_config.longMessages;
    odAccess::g_soundCues     = m_config.soundCues;
    odAccess::g_textScale     = m_config.textScale;
}

bool Game::activateAccessibilityRow(const char* label) {
    if (m_settingsTab != ACCESSIBILITY_TAB) return false;
    auto toggle = [&](bool& v) {
        v = !v;
        Audio::get().playSfx(v ? "toggle_on" : "toggle_off");
    };
    if      (strcmp(label, "High Contrast") == 0)   toggle(m_config.highContrast);
    else if (strcmp(label, "Reduce Motion") == 0)   toggle(m_config.reduceMotion);
    else if (strcmp(label, "Confirm Actions") == 0) {
        // Off -> Hold -> Click twice -> Off. One click advances it, like the
        // Colourblind Colours cycle two rows down.
        m_config.confirmMode = (m_config.confirmMode + 1) % 3;
        Audio::get().playSfx(m_config.confirmMode ? "toggle_on" : "toggle_off");
    }
    else if (strcmp(label, "Longer Messages") == 0) toggle(m_config.longMessages);
    else if (strcmp(label, "Sound Cues") == 0)      toggle(m_config.soundCues);
    else if (strcmp(label, "Text Size") == 0) {
        // Up to 120%, measured: the screens that place their titles at fixed
        // offsets (the economy tabs, for one) are clear at 110%, touch at 120%
        // and overlap at 130%. Bigger than that is UI Scale's job, which grows
        // the whole layout with the text.
        static const float steps[] = {1.0f, 1.1f, 1.2f};
        int i = 0;
        for (int k = 0; k < 3; ++k) if (fabsf(steps[k] - m_config.textScale) < 0.01f) i = k;
        m_config.textScale = steps[(i + 1) % 3];
        Audio::get().playSfx("slider_tick", 0.08f);
        // Every cached text measurement is stale now.
        reloadFonts();
    } else if (strcmp(label, "Colourblind Colours") == 0) {
        m_config.colourBlindMode = (m_config.colourBlindMode + 1) % COLOURBLIND_COUNT;
        odPalette::setMode(m_config.colourBlindMode);
        m_lastRelationsCountryId = -1;   // repaint the relations view (see the Display row)
        Audio::get().playSfx("slider_tick", 0.08f);
    } else {
        return false;
    }
    applyAccessibility();
    m_config.save(m_configPath);
    return true;
}

bool Game::stepDisplayValueRow(int index, int dir) {
    if (m_settingsTab != 0) return false;
    const int step = (dir >= 0) ? 1 : -1;
    if (index == 8) {
        int idx = nearestIndex(m_config.uiScale, UI_SCALE_VALS, UI_SCALE_STEPS);
        idx = (idx + step + UI_SCALE_STEPS) % UI_SCALE_STEPS;
        m_config.uiScale = UI_SCALE_VALS[idx];
        applyUiScale();
    } else if (index == 9) {
        m_config.colourBlindMode =
            (m_config.colourBlindMode + step + COLOURBLIND_COUNT) % COLOURBLIND_COUNT;
        odPalette::setMode(m_config.colourBlindMode);
        // The political map bakes the relation colours into a texture, so the
        // new palette is invisible until it is rebuilt. Only when a world is
        // up: with no map loaded the renderer is null, and this function ends
        // by dereferencing it -- the same crash Game_History.cpp records
        // hitting from the other direction.
        if (m_renderer) generatePoliticalTexture();
        // ...and the Relations view keeps its own overlay, rebuilt only when
        // the country under the cursor changes. Measured in game: after
        // switching to deuteranopia the legend changed and the map did not --
        // alliance still (54,205,64), the ordinary green -- until the view was
        // closed and reopened. -1 is the "stale" value every other invalidation
        // of it uses, so the next frame in that view repaints it.
        m_lastRelationsCountryId = -1;
    } else if (index == 11) {
        // A toggle rather than a cycle, handled here so the arrow keys, the
        // row's arrows and the reset button all reach it through one path.
        setModScreenEffects(!m_config.modScreenEffects);
    } else if (index == 10) {
        // Cycle the Font through the built-ins and every validated import.
        // reloadFonts rebuilds the atlas from the new outline and re-applies the
        // style, so a drop-in font takes effect the moment it is selected.
        std::vector<std::string> fonts = availableFonts();
        int cur = 0;
        for (size_t i = 0; i < fonts.size(); ++i)
            if (fonts[i] == m_config.fontChoice) { cur = (int)i; break; }
        cur = (cur + step + (int)fonts.size()) % (int)fonts.size();
        m_config.fontChoice = fonts[cur];
        reloadFonts();
    } else if (index == 12) {
        // Cycle the calendar the date is read in. Stored as a token so the
        // enum can be reordered later without rewriting anyone's config.
        const int n = (int)od::DateSystem::COUNT;
        int cur = (int)od::systemFromToken(m_config.dateSystem);
        cur = (cur + step + n) % n;
        m_config.dateSystem = od::systemToken((od::DateSystem)cur);
        achNote("calendar_changed");
    } else if (index == 13) {
        // The occasional newspaper (Game_News.cpp). A toggle, like row 11.
        m_config.breakingNews = !m_config.breakingNews;
    } else {
        return false;
    }
    Audio::get().playSfx("slider_tick", 0.08f);
    m_config.save(m_configPath);
    return true;
}

bool Game::resetDisplayValueRow(int index) {
    if (m_settingsTab != 0) return false;
    if (index == 8) {
        m_config.uiScale = 1.0f;
        applyUiScale();
    } else if (index == 9) {
        m_config.colourBlindMode = 0;
        odPalette::setMode(0);
        if (m_renderer) generatePoliticalTexture();
        m_lastRelationsCountryId = -1;   // see stepDisplayValueRow
    } else if (index == 11) {
        setModScreenEffects(true);
    } else if (index == 10) {
        m_config.fontChoice = "readable";
        reloadFonts();
    } else if (index == 12) {
        m_config.dateSystem = "bc_ad";
    } else if (index == 13) {
        m_config.breakingNews = true;
    } else {
        return false;
    }
    return true;
}

void Game::updateSettingsFromMenu() {
    if (isMouseOverConsole()) return;
    MenuInputScope inBody(this, "settings", "settings_body");
    if (!inBody.live) {
        if (IsKeyPressed(KEY_ESCAPE)) { m_inSettings = false; m_settingsScroll = 0; m_settingsIndex = 0; }
        return;
    }
    // ESC to go back to main menu
    if (IsKeyPressed(KEY_ESCAPE)) {
        if (m_editingValue) {
            m_editingValue = false;
        } else if (m_inSettings) {
            m_inSettings = false;
            m_settingsScroll = 0;
            m_settingsIndex = 0;
            m_config.save(m_configPath);
        }
        return;
    }

    // Keybind capture mode
    if (m_waitingForKey) {
        int pressed = GetKeyPressed();
        if (pressed != 0) {
            if (pressed == KEY_ESCAPE) {
                // Escape cancels
            } else if (pressed == KEY_BACKSPACE || pressed == KEY_DELETE) {
                m_config.keybinds[m_rebindingAction] = 0;
                m_config.save(m_configPath);
            } else {
                m_config.keybinds[m_rebindingAction] = pressed;
                m_config.save(m_configPath);
            }
            m_waitingForKey = false;
            m_rebindingAction = -1;
        }
        return;
    }

    // Debug: log keybinds when opening keybinds tab
    bool firstKeybindTab = false;
    // Keybind search input (keybinds tab only, only when active)
    if (m_keybindFilterActive && m_settingsTab == 3 && !m_waitingForKey && !m_editingValue) {
        int c = GetCharPressed();
        while (c > 0) {
            // Every character the field takes. Jittered, because a
            // typed word is a run of distinct taps, not one tap looped.
            Audio::get().playSfx("key_type", 0.12f);
            if (c >= 32 && c <= 126) m_keybindFilter += (char)c;
            c = GetCharPressed();
        }
        if (odTextEditKeys(m_keybindFilter, 64)) {
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_keybindFilterActive = false;
        }
    }

    // Only process keyboard/mouse when not editing a value
    if (m_editingValue) {
        // ── ONE FIELD HERE TAKES TEXT ──
        //
        // Everything else on this path is a number, and the loop below only
        // ever accepted digits and a decimal point. A channel name typed into
        // it would have produced an empty field and no way to tell why.
        const bool textField = (m_settingsTab == 4 &&
                                m_settingsIndex >= 0 &&
                                m_settingsIndex < TAB_ITEM_COUNTS[4] &&
                                strcmp(TAB_ITEMS[4][m_settingsIndex].label, "Chat channel") == 0);
        int c = GetCharPressed();
        while (c > 0) {
            // Every character the field takes. Jittered, because a
            // typed word is a run of distinct taps, not one tap looped.
            Audio::get().playSfx("key_type", 0.12f);
            if (textField) {
                // What a channel name can be on Twitch, YouTube and Kick
                // between them. A space cannot be part of one, and letting one
                // in produces a name the reader silently never matches.
                const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
                if (ok && m_editBuffer.size() < 64) m_editBuffer += (char)c;
            }
            else if (c >= '0' && c <= '9') m_editBuffer += (char)c;
            else if (c == '.' && m_editBuffer.find('.') == std::string::npos) m_editBuffer += '.';
            c = GetCharPressed();
        }
        // Paste is filtered the same way, so the clipboard cannot put a space
        // or a whole URL into a field typing would have refused.
        odTextEditKeys(m_editBuffer, textField ? 64 : 256,
                       textField ? " \t/:@#" : "");
        if (IsKeyPressed(KEY_ENTER)) {
            if (textField) {
                m_config.streamChatChannel = m_editBuffer;
                // Changing the channel while chat is being read has to take
                // effect; the reader is started with the old one.
                if (chatPlaysActive()) stopChatPlays();
                m_menuFeedback = m_editBuffer.empty()
                    ? "Channel cleared — chat will not be read"
                    : "Channel set to " + m_editBuffer;
                m_menuFeedbackTimer = 4.0f;
            } else {
                float val = std::strtof(m_editBuffer.c_str(), nullptr);
                if (m_settingsTab == 0 && m_settingsIndex == 2) {
                    m_config.maxZoom = std::clamp(val, 1.0f, 50.0f);
                } else if (m_settingsTab == 1 && m_settingsIndex == 0) {
                    m_config.flySpeed = std::clamp(val, 0.1f, 10.0f);
                }
            }
            m_editingValue = false;
        }
        if (IsKeyPressed(KEY_ESCAPE)) m_editingValue = false;
        return;
    }

    // Clamp tab
    if (m_settingsTab < 0 || m_settingsTab >= TAB_COUNT) m_settingsTab = 0;
    const Setting* items = TAB_ITEMS[m_settingsTab];
    int count = TAB_ITEM_COUNTS[m_settingsTab];
    int itemH = 80;
    int centerX = m_screenW / 2;
    int tabY = 100;
    int startY = tabY + 70;
    int maxVisible = std::max(1, (m_screenH - startY - 20) / itemH);
    int maxScroll = std::max(0, count - maxVisible);
    m_settingsScroll = std::clamp(m_settingsScroll, 0, maxScroll);

    // Mouse interaction
    Vector2 mouse = getMouse();
    int hovered = -1;
    int resetHovered = -1;

    int tabSpacing = 200;
    int tabStartX = centerX - (TAB_COUNT * tabSpacing) / 2 + tabSpacing / 2;

    // Tab click detection (not when the theme lists the tabs in a column)
    if (clickReleasedHere() && !settingsTabsOutside()) {
        int visibleTabs = 0;
        for (int t = 0; t < TAB_COUNT; ++t) {
            if (t == 4 && !m_config.debugMode) continue;
            ++visibleTabs;
        }
        int tabStartX2 = centerX - (visibleTabs * tabSpacing) / 2 + tabSpacing / 2;
        int tabIdx = 0;
        for (int t = 0; t < TAB_COUNT; ++t) {
            if (t == 4 && !m_config.debugMode) continue;
            int tx = tabStartX2 + tabIdx * tabSpacing;
            int tw = MeasureText(T(TAB_NAMES[t]), 30);
            Rectangle tabRect = { (float)(tx - tw/2), (float)tabY, (float)tw, (float)(30 + 10) };
            if (CheckCollisionPointRec(mouse, tabRect)) {
                m_settingsTab = t;
                m_settingsIndex = 0;
                m_settingsScroll = 0;
                m_keybindFilter.clear();
                m_keybindFilterActive = false;
                items = TAB_ITEMS[m_settingsTab];
                count = TAB_ITEM_COUNTS[m_settingsTab];
                maxScroll = std::max(0, count - maxVisible);
                break;
            }
            ++tabIdx;
        }
    }

    // The language tab answers its own clicks: its rows are flags and names
    // rather than Setting structs, so none of the row handling below knows
    // what to do with one.
    if (m_settingsTab == LANGUAGE_TAB && updateLanguageList(settingsLanguageArea(), false))
        return;

    // Scroll wheel
    float wheel = odScrollWheelScreen();
    if (wheel != 0) {
        m_settingsScroll -= (int)wheel;
        m_settingsScroll = std::clamp(m_settingsScroll, 0, maxScroll);
    }

    // Search box focus on click
    if (m_settingsTab == 3 && clickReleasedHere()) {
        int sbY = tabY + 30 + 8;
        int sbW = 300;
        int sbH = 24;
        int sbX = centerX - sbW / 2;
        bool overSearch = CheckCollisionPointRec(mouse, {(float)sbX, (float)sbY, (float)sbW, (float)sbH});
        m_keybindFilterActive = overSearch;
    }

    // Build visible index list for hover detection (compacted)
    std::vector<int> mmVisIdx;
    for (int i = 0; i < count; ++i) {
        bool isHeader = (items[i].actionId < 0 && items[i].label[0] == '-' && items[i].label[1] == '-');
        bool skip = false;
        if (!isHeader && m_settingsTab == 3) {
            for (int si = i - 1; si >= 0; --si) {
                bool siHeader = (items[si].actionId < 0 && items[si].label[0] == '-' && items[si].label[1] == '-');
                if (siHeader) { if (m_collapsedSections.count(si) > 0) skip = true; break; }
            }
            if (!skip && !m_keybindFilter.empty()) {
                std::string lower = items[i].label;
                std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                std::string filter = m_keybindFilter;
                std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);
                if (lower.find(filter) == std::string::npos) {
                    if (items[i].actionId >= 0) {
                        std::string kn = keyName(m_config.keybinds[items[i].actionId]);
                        std::transform(kn.begin(), kn.end(), kn.begin(), ::tolower);
                        if (kn.find(filter) == std::string::npos) skip = true;
                    } else skip = true;
                }
            }
        }
        if (!skip) mmVisIdx.push_back(i);
    }

    // Item hover and reset button detection (compacted)
    int mmVisCount = (int)mmVisIdx.size();
    int mmMaxVisScroll = std::max(0, mmVisCount - maxVisible);
    int mmEffScroll = std::min(m_settingsScroll, mmMaxVisScroll);
    for (int vi = 0; vi < mmVisCount; ++vi) {
        int i = mmVisIdx[vi];
        int y = startY + (vi - mmEffScroll) * itemH;
        if (!settingsRowOnScreen(y, startY, m_screenH)) continue;
        std::string label = makeSettingLabel(m_settingsTab, i, m_config);
        int tw = MeasureText(label.c_str(), 30);
        if (CheckCollisionPointRec(mouse, settingsRowRect(i, y, tw, itemH)))
            { hovered = i; }
        // Reset button
        if (items[i].isValue || (m_settingsTab == 0 && i <= 9) || (m_settingsTab == 3 && items[i].actionId >= 0) || (m_settingsTab == 4 && i < 6) || (m_settingsTab == 5 && (i < 2 || i == 3)) || isVolumeSetting(m_settingsTab, i)) {
            if (CheckCollisionPointRec(mouse, settingsResetRect(i, y, tw))) resetHovered = i;
        }
    }

    // Volume sliders. Runs before the activation block below, because a press
    // that lands on a slider must drag it and NOT also activate the row it sits
    // in -- the two hit-test the same rows.
    bool onVolumeSlider = updateVolumeSliders(startY, itemH, centerX, mmEffScroll);

    // Tab switching
    bool left = IsKeyPressed(KEY_LEFT);
    bool right = IsKeyPressed(KEY_RIGHT);
    // Volume rows count as values here even though their isValue is false: what
    // this gates is whether LEFT/RIGHT adjusts the row or flips to the next
    // tab, and on a volume row it has to adjust.
    bool onValue = m_settingsIndex >= 0 && m_settingsIndex < count &&
                   (items[m_settingsIndex].isValue || isVolumeSetting(m_settingsTab, m_settingsIndex));
    bool adjustsRow = settingUsesArrows(m_settingsTab, m_settingsIndex);

    if (left && !adjustsRow) {
        int newTab = m_settingsTab;
        do {
            newTab = (newTab + TAB_COUNT - 1) % TAB_COUNT;
        } while (newTab == 4 && !m_config.debugMode);
        m_settingsTab = newTab;
        m_settingsIndex = 0;
        m_settingsScroll = 0;
        m_keybindFilter.clear();
        m_keybindFilterActive = false;
    }
    if (right && !adjustsRow) {
        int newTab = m_settingsTab;
        do {
            newTab = (newTab + 1) % TAB_COUNT;
        } while (newTab == 4 && !m_config.debugMode);
        m_settingsTab = newTab;
        m_settingsIndex = 0;
        m_settingsScroll = 0;
        m_keybindFilter.clear();
        m_keybindFilterActive = false;
    }

    // Item navigation (skip collapsed items)
    auto isNavSkip = [&](int idx) -> bool {
        if (m_settingsTab != 3) return false;
        if (idx < 0 || idx >= count) return true;
        const Setting& s = items[idx];
        if (s.actionId < 0 && s.label[0] == '-' && s.label[1] == '-') return true;
        for (int si = idx - 1; si >= 0; --si) {
            bool siHeader = (items[si].actionId < 0 && items[si].label[0] == '-' && items[si].label[1] == '-');
            if (siHeader) return m_collapsedSections.count(si) > 0;
        }
        return false;
    };
    if (IsKeyPressed(KEY_UP)) {
        int ni = (m_settingsIndex + count - 1) % count;
        while (isNavSkip(ni) && ni != m_settingsIndex) ni = (ni + count - 1) % count;
        if (!isNavSkip(ni)) m_settingsIndex = ni;
        if (m_settingsIndex < m_settingsScroll) m_settingsScroll = m_settingsIndex;
    }
    if (IsKeyPressed(KEY_DOWN)) {
        int ni = (m_settingsIndex + 1) % count;
        while (isNavSkip(ni) && ni != m_settingsIndex) ni = (ni + 1) % count;
        if (!isNavSkip(ni)) m_settingsIndex = ni;
        if (m_settingsIndex >= m_settingsScroll + maxVisible) m_settingsScroll = m_settingsIndex - maxVisible + 1;
    }

    // Value cycling
    if ((left || right) && onValue) {
        int dir = right ? 1 : -1;
        if (m_settingsTab == 0 && m_settingsIndex == 3) {
            int idx = nearestIndex(m_config.maxZoom, MAX_ZOOM_VALS, MAX_ZOOM_COUNT);
            idx = (idx + dir + MAX_ZOOM_COUNT) % MAX_ZOOM_COUNT;
            m_config.maxZoom = MAX_ZOOM_VALS[idx];
        } else if (m_settingsTab == 1 && m_settingsIndex == 0) {
            int idx = nearestIndex(m_config.flySpeed, FLY_SPEED_VALS, FLY_SPEED_COUNT);
            idx = (idx + dir + FLY_SPEED_COUNT) % FLY_SPEED_COUNT;
            m_config.flySpeed = FLY_SPEED_VALS[idx];
        } else if (isVolumeSetting(m_settingsTab, m_settingsIndex)) {
            adjustVolume(m_settingsIndex, dir * 0.05f);
        }
    }

    // Resolution cycling
    if (m_settingsIndex == 4 && m_settingsTab == 0 && (left || right)) {
        int curIdx = -1;
        for (int r = 0; r < RES_COUNT; ++r)
            if (RESOLUTIONS[r][0] == m_screenW && RESOLUTIONS[r][1] == m_screenH) { curIdx = r; break; }
        if (curIdx < 0) curIdx = 0;
        curIdx = (curIdx + (right ? 1 : -1) + RES_COUNT) % RES_COUNT;
        m_screenW = RESOLUTIONS[curIdx][0];
        m_screenH = RESOLUTIONS[curIdx][1];
        m_config.screenW = m_screenW;
        m_config.screenH = m_screenH;
        forceWindowResize(m_screenW, m_screenH);
        PollInputEvents();
        m_screenW = GetScreenWidth();
        m_screenH = GetScreenHeight();
    }

    // FPS cycling
    if (m_settingsIndex == 5 && m_settingsTab == 0 && (left || right)) {
        int idx = fpsTargetToIndex(m_config.fpsTarget);
        idx = (idx + (right ? 1 : -1) + FPS_STEPS) % FPS_STEPS;
        m_config.fpsTarget = indexToFpsTarget(idx);
        applyFpsTarget(m_config.fpsTarget);
        Audio::get().playSfx("slider_tick", 0.08f);
    }

    // AI difficulty cycling
    // UI Scale, in steps a player can tell apart. Applied as it changes rather
    // than on leaving the screen, because the thing being adjusted is the size
    // of the row doing the adjusting.
    if ((left || right) && m_settingsTab == 0 &&
        stepDisplayValueRow(m_settingsIndex, right ? 1 : -1)) {
        return;
    }
    if (m_settingsIndex == 7 && m_settingsTab == 0 && (left || right)) {
        m_config.aiDifficulty = (m_config.aiDifficulty + (right ? 1 : -1) + AI_DIFFICULTY_COUNT) % AI_DIFFICULTY_COUNT;
    }

    // FPS slider drag -- the same control the volume rows use, so grabbing,
    // stepping and letting go sound and behave identically on both.
    const int fpsRowY = startY + (5 - m_settingsScroll) * itemH;
    if (m_settingsTab == 0 &&
        (settingsRowOnScreen(fpsRowY, startY, m_screenH) || m_draggingFpsSlider)) {
        const Rectangle bar = sliderBarRect(fpsRowY, centerX);
        float t = (float)fpsTargetToIndex(m_config.fpsTarget) / (float)(FPS_STEPS - 1);
        if (sliderInteract(bar, FPS_STEPS, t, m_draggingFpsSlider)) {
            m_config.fpsTarget =
                indexToFpsTarget((int)roundf(t * (float)(FPS_STEPS - 1)));
            applyFpsTarget(m_config.fpsTarget);
        }
    }

    // Activation
    bool activate = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE);
    if (clickReleasedHere()) {
        if (resetHovered >= 0) {
            m_settingsIndex = resetHovered;
            // Reset value
            if (m_settingsTab == 0 && m_settingsIndex == 0) {
                if (m_config.fullscreen) {
                    setFullscreenAttrs(false, &m_windowedX, &m_windowedY, &m_windowedW, &m_windowedH);
                    PollInputEvents();
                }
                m_config.fullscreen = false;
                m_screenW = GetScreenWidth();
                m_screenH = GetScreenHeight();
            } else if (m_settingsTab == 0 && m_settingsIndex == 1) { m_config.showActualFlags = true; }
            else if (m_settingsTab == 0 && m_settingsIndex == 2) { m_config.debugMode = false; }
            else if (m_settingsTab == 0 && m_settingsIndex == 3) { m_config.maxZoom = 5.0f; }
            else if (m_settingsTab == 0 && resetDisplayValueRow(m_settingsIndex)) { /* rows 8-9 */ }
            else if (m_settingsTab == 0 && m_settingsIndex == 4) { m_config.screenW = 1920; m_config.screenH = 1080; forceWindowResize(1920, 1080); }
            else if (m_settingsTab == 0 && m_settingsIndex == 5) { m_config.fpsTarget = 0; applyFpsTarget(m_config.fpsTarget); }
            else if (m_settingsTab == 0 && m_settingsIndex == 6) { m_config.accentColor = 0xFFD700; }
            else if (m_settingsTab == 0 && m_settingsIndex == 7) { m_config.aiDifficulty = 1; }
            else if (m_settingsTab == 1 && m_settingsIndex == 0) { m_config.flySpeed = 2.0f; }
            else if (m_settingsTab == 4 && m_settingsIndex == 0) { m_config.showFps = true; }
            else if (m_settingsTab == 4 && m_settingsIndex == 1) { m_config.showZoom = false; }
            else if (m_settingsTab == 4 && m_settingsIndex == 2) { m_config.showConsole = false; }
            else if (m_settingsTab == 4 && m_settingsIndex == 3) { m_config.aiDebug = false; }
            else if (m_settingsTab == 4 && m_settingsIndex == 4) {
                m_config.modUpdateChecks = false;
                ModUpdates::get().clear();
                m_modUpdatesAsked = false;
            }
            else if (m_settingsTab == 4 && m_settingsIndex == 5) { m_config.gameUpdateChecks = true; }
            else if (m_settingsTab == 4 && m_settingsIndex == 6) { m_config.streamSafe = false; }
            else if (m_settingsTab == 5 && m_settingsIndex == 0) { m_config.aiLearning = false; }
            else if (m_settingsTab == 5 && m_settingsIndex == 1) { m_config.gdtl = false; }
            else if (m_settingsTab == 5 && m_settingsIndex == 3) { m_config.historicalAi = false; }
            else if (m_settingsTab == 5 && m_settingsIndex == 6) { m_config.riskyRamOps = false; }
            else if (m_settingsTab == 5 && m_settingsIndex == 7) { m_config.fogOfWarWorlds = false; }
            else if (isVolumeSetting(m_settingsTab, m_settingsIndex)) {
                if (float* v = volumeSettingPtr(m_config, m_settingsTab, m_settingsIndex)) {
                    *v = VOLUME_DEFAULTS[m_settingsIndex];
                    applyVolumes(m_config);
                }
            }
            else if (m_settingsTab == AUDIO_TAB && m_settingsIndex == VOLUME_COUNT) { m_config.nowPlayingToast = true; }
            else if (m_settingsTab == AUDIO_TAB && m_settingsIndex == VOLUME_COUNT + 1) { m_config.mapAtmosphere = true; Audio::get().setMapAtmosphere(true); }
            else if (m_settingsTab == 3 && items[m_settingsIndex].actionId >= 0) { m_config.keybinds[items[m_settingsIndex].actionId] = DEFAULT_KEYBINDS[items[m_settingsIndex].actionId]; }
            m_config.save(m_configPath);
        } else if (hovered >= 0 && !onVolumeSlider) {
            m_settingsIndex = hovered;
            activate = true;
        }
    }

    if (activate && m_settingsIndex >= 0 && m_settingsIndex < count) {
        const Setting& s = items[m_settingsIndex];
        if (activateAccessibilityRow(s.label)) {
            // handled: Settings -> Accessibility
        } else if (strcmp(s.label, "Back") == 0) {
            m_inSettings = false;
            m_settingsScroll = 0;
            m_config.save(m_configPath);
        } else if (strcmp(s.label, "Order Input") == 0) {
            m_config.wheelClickMode = !m_config.wheelClickMode;
            Audio::get().playSfx(m_config.wheelClickMode ? "toggle_on" : "toggle_off");
        } else if (strcmp(s.label, "Mod Screen Effects") == 0) {
            setModScreenEffects(!m_config.modScreenEffects);
            Audio::get().playSfx(m_config.modScreenEffects ? "toggle_on" : "toggle_off");
        } else if (strcmp(s.label, "Fullscreen") == 0) {
            m_config.fullscreen = !m_config.fullscreen;
            Audio::get().playSfx(m_config.fullscreen ? "toggle_on" : "toggle_off");
            if (m_config.fullscreen) {
                m_windowedX = (int)GetWindowPosition().x;
                m_windowedY = (int)GetWindowPosition().y;
                m_windowedW = m_screenW;
                m_windowedH = m_screenH;
            }
            setFullscreenAttrs(m_config.fullscreen, &m_windowedX, &m_windowedY, &m_windowedW, &m_windowedH);
            PollInputEvents();
            m_screenW = GetScreenWidth();
            m_screenH = GetScreenHeight();
            m_config.screenW = m_screenW;
            m_config.screenH = m_screenH;
            initMenuBackground();
            m_menuBgScroll = 0;
        } else if (strcmp(s.label, "Show Actual Flags") == 0) {
            m_config.showActualFlags = !m_config.showActualFlags;
            Audio::get().playSfx(m_config.showActualFlags ? "toggle_on" : "toggle_off");
            rebuildFlags();
            if (m_renderer) m_renderer->setCountryFlags(&m_countryFlags);
        } else if (strcmp(s.label, "Debug Mode") == 0) {
            m_config.debugMode = !m_config.debugMode;
            Audio::get().playSfx(m_config.debugMode ? "toggle_on" : "toggle_off");
            if (!m_config.debugMode) {
                // Turn off debug overlays when debug mode is disabled
                m_config.showFps = false;
                m_config.showZoom = false;
                m_config.showConsole = false;
                if (m_settingsTab == 4) {
                    m_settingsTab = 0;
                    m_settingsIndex = 0;
                    m_settingsScroll = 0;
                }
            }
        } else if (strcmp(s.label, "Map Atmosphere") == 0) {
            m_config.mapAtmosphere = !m_config.mapAtmosphere;
            Audio::get().playSfx(m_config.mapAtmosphere ? "toggle_on" : "toggle_off");
            Audio::get().setMapAtmosphere(m_config.mapAtmosphere);
        } else if (strcmp(s.label, "Output Device") == 0) {
            cycleAudioOutput(true);
        } else if (strcmp(s.label, "Audio System") == 0) {
            cycleAudioOutput(false);
        } else if (strcmp(s.label, "Now Playing Toast") == 0) {
            m_config.nowPlayingToast = !m_config.nowPlayingToast;
            Audio::get().playSfx(m_config.nowPlayingToast ? "toggle_on" : "toggle_off");
            // Show one straight away when switching it on, so the setting
            // demonstrates itself instead of waiting for the next track.
            if (m_config.nowPlayingToast) showNowPlayingToast();
            else m_toastTimer = 0.0f;
        } else if (strcmp(s.label, "Display FPS") == 0) {
            m_config.showFps = !m_config.showFps;
            Audio::get().playSfx(m_config.showFps ? "toggle_on" : "toggle_off");
        } else if (strcmp(s.label, "Display Zoom") == 0) {
            m_config.showZoom = !m_config.showZoom;
            Audio::get().playSfx(m_config.showZoom ? "toggle_on" : "toggle_off");
        } else if (strcmp(s.label, "Console Window") == 0) {
            m_config.showConsole = !m_config.showConsole;
            Audio::get().playSfx(m_config.showConsole ? "toggle_on" : "toggle_off");
        } else if (strcmp(s.label, "AI Debug") == 0) {
            m_config.aiDebug = !m_config.aiDebug;
            Audio::get().playSfx(m_config.aiDebug ? "toggle_on" : "toggle_off");
        } else if (strcmp(s.label, "Check mods for updates") == 0) {
            m_config.modUpdateChecks = !m_config.modUpdateChecks;
            Audio::get().playSfx(m_config.modUpdateChecks ? "toggle_on" : "toggle_off");
            // Off has to mean off *now*, not from the next session: drop
            // whatever earlier checks returned so no "Can be updated" badge
            // outlives the setting that produced it. Clearing on the way on
            // too is what lets the toggle take effect without leaving and
            // re-entering the mods menu.
            ModUpdates::get().clear();
            m_modUpdatesAsked = false;
            // Say plainly what switching it on means. A player agreeing to
            // "check for updates" is not obviously agreeing to tell a stranger
            // which mods they run, so the message says so rather than assuming
            // they inferred it.
            m_menuFeedback = m_config.modUpdateChecks
                ? "On — each mod's author will see that you run their mod when the check runs"
                : "Off — no outbound requests";
            m_menuFeedbackTimer = 4.0f;
        } else if (strcmp(s.label, "Stream-safe mode") == 0) {
            m_config.streamSafe = !m_config.streamSafe;
            Audio::get().playSfx(m_config.streamSafe ? "toggle_on" : "toggle_off");
            // The flags follow at once, like the Show Actual Flags toggle.
            if (!m_countries.getAll().empty()) {
                rebuildFlags();
                if (m_renderer) m_renderer->setCountryFlags(&m_countryFlags);
            }
            // Flags are baked when a world loads, so a world already open keeps
            // the ones it has. Said out loud rather than left as a surprise
            // halfway through a stream.
            m_menuFeedback = m_config.streamSafe
                ? "On — codes, addresses, account ID and file paths are hidden, "
                  "and flags are censored"
                : "Off — everything is shown again";
            m_menuFeedbackTimer = 5.0f;
        } else if (strcmp(s.label, "Chat plays my country") == 0) {
            // Toggling it on with no channel is the one case worth catching
            // here: the feature would sit "on" and never read anything, which
            // is indistinguishable from it being broken.
            if (!m_config.chatPlays && m_config.streamChatChannel.empty()) {
                m_menuFeedback = "Set \"Chat channel\" below first — that is the "
                                 "channel whose chat votes";
                m_menuFeedbackTimer = 6.0f;
            } else {
                m_config.chatPlays = !m_config.chatPlays;
                Audio::get().playSfx(m_config.chatPlays ? "toggle_on" : "toggle_off");
                m_menuFeedback = m_config.chatPlays
                    ? "On — chat votes on your orders while a game is running"
                    : "Off — chat is not read";
                m_menuFeedbackTimer = 4.0f;
                if (!m_config.chatPlays) stopChatPlays();
            }
        } else if (strcmp(s.label, "Report how long I play") == 0) {
            m_config.usageReports = !m_config.usageReports;
            Audio::get().playSfx(m_config.usageReports ? "toggle_on" : "toggle_off");
            // Says what it sends, not just that it is on. "Usage data: On" is
            // the wording that gets switched on by people who would not have
            // agreed to the thing it actually does.
            m_menuFeedback = m_config.usageReports
                ? "On — at the end of a session the game sends how long it lasted, "
                  "as one of five ranges, and nothing else"
                : "Off — the game reports nothing about how you play";
            m_menuFeedbackTimer = 5.0f;
            odUsagePushConsent(m_config);
        } else if (strcmp(s.label, "Check for game updates") == 0) {
            m_config.gameUpdateChecks = !m_config.gameUpdateChecks;
            Audio::get().playSfx(m_config.gameUpdateChecks ? "toggle_on" : "toggle_off");
            m_menuFeedback = m_config.gameUpdateChecks
                ? "On — the game will ask its release host for new versions"
                : "Off — the game will not check for its own updates";
            m_menuFeedbackTimer = 4.0f;
        } else if (strcmp(s.label, "AI Learning") == 0) {
            // Never on while a mod is: a mod can change what the AI observes,
            // and training against that silently corrupts data/ai/model.bin.
            if (!m_config.aiLearning && ModManager::get().anyEnabled()) {
                m_menuFeedback = T("Disable all mods first — training with mods loaded corrupts the model");
                m_menuFeedbackTimer = 4.0f;
            } else {
                m_config.aiLearning = !m_config.aiLearning;
                Audio::get().playSfx(m_config.aiLearning ? "toggle_on" : "toggle_off");
            }
        } else if (strcmp(s.label, "Historical AI") == 0) {
            m_config.historicalAi = !m_config.historicalAi;
            Audio::get().playSfx(m_config.historicalAi ? "toggle_on" : "toggle_off");
            // Say plainly when the switch can do nothing here. The setting is
            // global and the data is per-map, so it is entirely possible to turn
            // this on and see no difference for a perfectly good reason.
            if (m_config.historicalAi && m_countryDoctrines.empty()) {
                m_menuFeedback = T("On — but this map carries no history, so nothing will change");
                m_menuFeedbackTimer = 5.0f;
            }
        } else if (strcmp(s.label, "Goods Economy") == 0) {
            // A structural choice, read when a world is built. Toggling it does
            // not re-run the economy under a game already in progress, so say
            // when it will actually take hold.
            m_config.goodsEconomy = !m_config.goodsEconomy;
            Audio::get().playSfx(m_config.goodsEconomy ? "toggle_on" : "toggle_off");
            m_menuFeedback = m_config.goodsEconomy
                ? T("On — starts with your next new world")
                : T("Off");
            m_menuFeedbackTimer = 4.0f;
        } else if (strcmp(s.label, "Trade Surplus with Allies") == 0) {
            if (!m_config.goodsEconomy) {
                m_menuFeedback = T("Turn on Goods Economy first");
                m_menuFeedbackTimer = 4.0f;
            } else {
                m_config.autoTradeSurplus = !m_config.autoTradeSurplus;
                m_autoTradeSurplus = m_config.autoTradeSurplus;  // live this turn
                Audio::get().playSfx(m_config.autoTradeSurplus ? "toggle_on" : "toggle_off");
            }
        } else if (strcmp(s.label, "GDTL") == 0) {
            // TURNING IT OFF IS ALWAYS ALLOWED. Only turning it ON needs the
            // library: this checked availability before either direction, so a
            // config carrying gdtl:true into a build without the layer could
            // not be switched back -- the one thing a player in that state
            // actually wants to do.
            if (m_config.gdtl) {
                m_config.gdtl = false;
                Audio::get().playSfx("toggle_off");
                m_menuFeedback = T("Off");
                m_menuFeedbackTimer = 4.0f;
            } else if (!Gdtl::available()) {
                m_menuFeedback = T("This build has no translation layer — rebuild with -DOD_ENABLE_GDTL=ON");
                m_menuFeedbackTimer = 5.0f;
            } else {
                m_config.gdtl = true;
                Audio::get().playSfx("toggle_on");
                m_menuFeedback = T("On — experimental. Worlds can be translated to Greater Diplomacy 5 maps");
                m_menuFeedbackTimer = 4.0f;
            }
        } else if (strcmp(s.label, "AI Correspondents") == 0) {
            // Opens the mail settings panel, which is where the runner is
            // installed, the endpoint set and a model pulled. Reached from
            // here BECAUSE it cannot be reached from Mail until it has already
            // been set up -- Mail's own button is hidden until a correspondent
            // exists, and the module is what creates one.
            openLlmSetup();
            m_inSettings = false;
        } else if (strcmp(s.label, "Risky RAM") == 0) {
            // Structural: the image is freed as a world loads, so the change
            // takes hold on the next world, not one already open.
            m_config.riskyRamOps = !m_config.riskyRamOps;
            Audio::get().playSfx(m_config.riskyRamOps ? "toggle_on" : "toggle_off");
            m_menuFeedback = m_config.riskyRamOps
                ? T("On — fits low-memory devices; turn-rewind and the timelapse rebuild the full map on demand. From your next new world.")
                : T("Off");
            m_menuFeedbackTimer = 6.0f;
        } else if (strcmp(s.label, "Fog of War worlds") == 0) {
            m_config.fogOfWarWorlds = !m_config.fogOfWarWorlds;
            Audio::get().playSfx(m_config.fogOfWarWorlds ? "toggle_on" : "toggle_off");
            m_menuFeedback = m_config.fogOfWarWorlds
                ? T("On — new worlds can be started with fog of war, from the map's info button. Still being built.")
                : T("Off");
            m_menuFeedbackTimer = 6.0f;
        } else if (strcmp(s.label, "AI Difficulty") == 0) {
            m_config.aiDifficulty = (m_config.aiDifficulty + 1) % AI_DIFFICULTY_COUNT;
        } else if (strcmp(s.label, "Accent Color") == 0) {
            int curIdx = 0;
            for (int p = 0; p < ACCENT_PRESETS_COUNT; ++p)
                if (ACCENT_PRESETS[p] == m_config.accent()) { curIdx = p; break; }
            curIdx = (curIdx + 1) % ACCENT_PRESETS_COUNT;
            m_config.accentColor = ACCENT_PRESETS[curIdx];
        } else if (strcmp(s.label, "Resolution") == 0) {
            int curIdx = -1;
            for (int r = 0; r < RES_COUNT; ++r)
                if (RESOLUTIONS[r][0] == m_screenW && RESOLUTIONS[r][1] == m_screenH) { curIdx = r; break; }
            curIdx = (curIdx + 1) % RES_COUNT;
            m_screenW = RESOLUTIONS[curIdx][0];
            m_screenH = RESOLUTIONS[curIdx][1];
            m_config.screenW = m_screenW;
            m_config.screenH = m_screenH;
            forceWindowResize(m_screenW, m_screenH);
            PollInputEvents();
            m_screenW = GetScreenWidth();
            m_screenH = GetScreenHeight();
        } else if (m_settingsTab == 0 && stepDisplayValueRow(m_settingsIndex, +1)) {
            // UI SCALE AND COLOUR BLINDNESS, ON A CLICK.
            //
            // Both rows were adjustable with LEFT/RIGHT and nothing else. A
            // click set `activate` and then fell through every branch here
            // without matching one, so clicking them did exactly nothing --
            // and an arrow-key-only control is not discoverable with a mouse
            // and unreachable on a touch screen. Clicking now steps to the
            // next value, which is what the resolution row above already does.
        } else if (m_settingsTab == 3 && items[m_settingsIndex].actionId >= 0) {
            m_rebindingAction = items[m_settingsIndex].actionId;
            m_waitingForKey = true;
        } else if (s.isValue) {
            // The chat channel is the one TEXT field here; everything else on
            // this path is a number. Seeded with what is already set so an
            // edit is a correction rather than a retype.
            if (m_settingsTab == 4 && strcmp(s.label, "Chat channel") == 0) {
                m_editBuffer = m_config.streamChatChannel;
            } else {
                float cur = (m_settingsTab == 0) ? m_config.maxZoom : (m_settingsTab == 1 ? m_config.flySpeed : 0);
                char buf[32]; snprintf(buf, sizeof(buf), "%.1f", cur);
                m_editBuffer = buf;
            }
            m_editingValue = true;
        }
    }
}

// ────────────────────────────────────────────────────────────────────────────
// flyToProvince
// ────────────────────────────────────────────────────────────────────────────
void Game::flyToProvince(int provinceId) {
    auto it = m_provinceCenters.find(provinceId);
    if (it == m_provinceCenters.end()) return;

    auto rit = m_provinceRadius.find(provinceId);
    float radius = (rit != m_provinceRadius.end()) ? rit->second : 100.0f;

    float targetZoom = (float)std::min(m_screenW, m_screenH) * 0.4f / std::max(radius * 2.0f, 1.0f);
    float minZoom = std::max(m_screenW / (float)m_provinces.getWidth(),
                             m_screenH / (float)m_provinces.getHeight());
    targetZoom = std::clamp(targetZoom, minZoom, 3.0f);

    m_renderer->flyTo(it->second.x, it->second.y, targetZoom, m_config.flySpeed);
}

// ────────────────────────────────────────────────────────────────────────────
// buildCountryProvinceList
// ────────────────────────────────────────────────────────────────────────────
void Game::buildCountryProvinceList(int provinceId) {
    const auto& all = m_provinces.getAllProvinces();
    auto it = all.find(provinceId);
    if (it == all.end()) return;
    int countryId = it->second.countryId;

    m_countryProvinceIds.clear();
    for (auto& [id, p] : all) {
        if (p.countryId == countryId) {
            m_countryProvinceIds.push_back(id);
        }
    }
    std::sort(m_countryProvinceIds.begin(), m_countryProvinceIds.end());

    m_countryProvinceIndex = -1;
    for (size_t i = 0; i < m_countryProvinceIds.size(); ++i) {
        if (m_countryProvinceIds[i] == provinceId) {
            m_countryProvinceIndex = (int)i;
            break;
        }
    }
}

// ────────────────────────────────────────────────────────────────────────────
// cycleProvince
// ────────────────────────────────────────────────────────────────────────────
void Game::cycleProvince(int direction) {
    if (m_countryProvinceIds.empty() || m_countryProvinceIndex < 0) return;
    int n = (int)m_countryProvinceIds.size();
    m_countryProvinceIndex = (m_countryProvinceIndex + direction + n) % n;
    int nextId = m_countryProvinceIds[m_countryProvinceIndex];
    m_lastSelectedProvince = nextId;
    // Same event as clicking one on the map -- the mouse path plays this in
    // Game_Update, and this path assigns the selection directly, so it was the
    // only way to change province without hearing it.
    Audio::get().playSfx("select_province", 0.05f);
    m_renderer->setSelectedProvince(nextId);
    m_renderer->rebuildSelectionGlow();
    flyToProvince(nextId);
}
