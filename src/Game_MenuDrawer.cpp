// ─── THE MENU STYLE BUTTON AND ITS DRAWER ─────────────────────────────────
//
// The ONE control no theme can move, restyle or hide (docs/design/
// odmenu-plan.md): "Menu style", above Tutorial in the main menu's corner. It
// opens a drawer that slides in from the right and lists every theme -- apply
// one with a click, import an .odmenu, make a new one (which opens the visual
// editor), delete one of your own.
//
// Hard-coded on purpose: a theme that broke its own buttons, or hid them, must
// never strand the player in it. So this is drawn by the game, in the game's
// colours, over whatever the theme drew -- the same reasoning that keeps the
// mod menu's switch-off reachable whatever a mod does.
#include "Game.h"
#include "GameInternals.h"
#include "Audio.h"
#include "MpWidgets.h"
#include "TextInput.h"
#include "menu/MenuRuntime.h"
#include "util/FileDialog.h"
#include "util/OpenLink.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kRowH = 62.0f;
}

// The button: as tall as Tutorial's and stacked directly above it, so the two
// read as one group in the corner; as wide as the wider of the two labels.
Rectangle Game::menuStyleButtonRect() const {
    const Rectangle t = tutorialButtonRect();
    const float label = (float)MeasureText(T("Menu style"), 19);
    const float w = std::max(t.width, 26.0f + 22.0f + label + 26.0f);
    return Rectangle{t.x + t.width - w, t.y - t.height - 10.0f, w, t.height};
}

void Game::drawMenuStyleButton() {
    const Rectangle r = menuStyleButtonRect();
    const bool hover = !m_menuDrawerOpen && CheckCollisionPointRec(getMouse(), r);
    const Color accent = hexToColor(m_config.accent());
    DrawRectangleRounded(r, 0.28f, 8, Color{16, 18, 24, hover ? (unsigned char)235 : (unsigned char)190});
    DrawRectangleRoundedLines(r, 0.28f, 8, ColorAlpha(accent, hover ? 0.95f : 0.55f));
    // A swatch of three colours, the mark for "how it looks".
    const float cy = r.y + r.height * 0.5f, cx = r.x + 26.0f;
    const Color sw[3] = {accent, Color{90, 140, 200, 255}, Color{200, 120, 90, 255}};
    for (int i = 0; i < 3; ++i)
        DrawCircleV({cx - 6.0f + i * 6.0f, cy + (i == 1 ? -5.0f : 3.0f)}, 5.5f, ColorAlpha(sw[i], hover ? 1.0f : 0.8f));
    const char* label = T("Menu style");
    DrawText(label, (int)(cx + 22.0f), (int)(cy - 9.5f), 19, hover ? WHITE : ColorAlpha(accent, 0.9f));
    offerUiTarget("menu.style", r);
}

// True if the button took the click (the drawer is then open).
bool Game::updateMenuStyleButton() {
    if (m_menuDrawerOpen || !clickReleasedHere()) return false;
    if (!CheckCollisionPointRec(getMouse(), menuStyleButtonRect())) return false;
    openMenuDrawer();
    return true;
}

void Game::openMenuDrawer() {
    if (!m_menuThemes) return;
    m_menuThemes->scan();
    m_menuDrawerOpen = true;
    m_menuDrawerScroll = 0;
    m_menuDrawerConfirmDelete.clear();
    m_menuDrawerNaming = false;
    Audio::get().playSfx("click_light");
}

void Game::menuDrawerNote(const std::string& msg, bool bad) {
    m_menuDrawerMsg = msg;
    m_menuDrawerMsgBad = bad;
    m_menuDrawerMsgT = bad ? 9.0f : 5.0f;
}

Rectangle Game::menuDrawerRect() const {
    const float w = std::min(460.0f, m_screenW * 0.92f);
    // Slides in: eased, and instant under reduced motion.
    const float t = m_config.reduceMotion ? 1.0f : 1.0f - std::pow(1.0f - m_menuDrawerT, 3.0f);
    return Rectangle{m_screenW - w * t, 0, w, (float)m_screenH};
}

void Game::drawMenuDrawer() {
    if (!m_menuDrawerOpen && m_menuDrawerT <= 0.0f) return;
    const float dt = GetFrameTime();
    m_menuDrawerT = std::clamp(m_menuDrawerT + (m_menuDrawerOpen ? dt : -dt) / 0.22f, 0.0f, 1.0f);
    if (m_menuDrawerMsgT > 0) m_menuDrawerMsgT -= dt;
    if (!m_menuDrawerOpen && m_menuDrawerT <= 0.0f) return;

    DrawRectangle(0, 0, m_screenW, m_screenH, Color{0, 0, 0, (unsigned char)(120 * m_menuDrawerT)});
    const Rectangle d = menuDrawerRect();
    const Vector2 mouse = getMouse();
    const Color accent = hexToColor(m_config.accent());
    DrawRectangleRec(d, Color{16, 18, 26, 248});
    DrawRectangle((int)d.x, 0, 2, m_screenH, ColorAlpha(accent, 0.6f));
    const float x = d.x + 20, w = d.width - 40;
    float y = 22;
    DrawText(T("Menu style"), (int)x, (int)y, 26, WHITE);
    const MpButton close = buttonAt(d.x + d.width - 46, y - 2, 30, 30, mouse);
    drawButton(close, "X", 16, Color{34, 36, 44, 220}, Color{90, 95, 110, 190});
    y += 36;
    // Wrapped, and the list starts below however many lines it took: the
    // drawer is narrow and the sentence is long in most languages.
    y = (float)wrapText(T("How the menus look. Classic is always here; anything else can be removed."),
                        (int)x, (int)y, (int)w, 14, Color{150, 155, 170, 255}, true) + 8;
    m_menuDrawerListTop = y;

    // ── the themes ──
    const float footerH = m_menuDrawerNaming ? 150.0f : 110.0f;
    const float listTop = y, listH = m_screenH - footerH - listTop - 10;
    const std::string current = m_menuRt ? m_menuRt->theme().name : std::string();
    const auto& entries = m_menuThemes->entries();
    BeginScissorMode((int)d.x, (int)listTop, (int)d.width, (int)listH);
    float ry = listTop - m_menuDrawerScroll;
    for (const odmenu::ThemeEntry& e : entries) {
        const Rectangle row{x, ry, w, kRowH - 6};
        const bool isCur = e.name == current;
        const bool hov = CheckCollisionPointRec(mouse, row) && mouse.y >= listTop && mouse.y < listTop + listH;
        DrawRectangleRounded(row, 0.12f, 6, isCur ? Color{34, 44, 40, 235} : hov ? Color{32, 34, 46, 235} : Color{24, 26, 34, 220});
        DrawRectangleRoundedLines(row, 0.12f, 6, isCur ? ColorAlpha(accent, 0.9f) : Color{60, 64, 80, 200});
        DrawText(e.name.c_str(), (int)(row.x + 12), (int)(row.y + 9), 19, WHITE);
        std::string sub = e.builtIn ? std::string(T("Built in")) : std::string(T("Yours"));
        if (!e.author.empty()) sub += "  -  " + e.author;
        if (isCur) sub = std::string(T("In use")) + "  -  " + sub;
        DrawText(sub.c_str(), (int)(row.x + 12), (int)(row.y + 33), 13, Color{140, 150, 165, 255});
        if (!e.builtIn) {
            const bool confirming = m_menuDrawerConfirmDelete == e.name;
            const MpButton del = buttonAt(row.x + row.width - 92, row.y + 13, 80, 28, mouse);
            drawButton(del, confirming ? "Sure?" : "Delete", 14,
                       confirming ? Color{90, 30, 30, 230} : Color{44, 30, 32, 220}, Color{170, 90, 90, 200});
            const MpButton ed = buttonAt(row.x + row.width - 180, row.y + 13, 80, 28, mouse);
            drawButton(ed, "Edit", 14, Color{30, 38, 52, 220}, Color{110, 140, 190, 200});
        }
        ry += kRowH;
    }
    EndScissorMode();
    const float contentH = entries.size() * kRowH;
    if (contentH > listH) {
        const float bar = listH * listH / contentH;
        const float at = listTop + (listH - bar) * (m_menuDrawerScroll / (contentH - listH));
        DrawRectangleRounded({d.x + d.width - 8, at, 4, bar}, 1.0f, 4, Color{90, 95, 110, 200});
    }

    // ── the footer ──
    float fy = m_screenH - footerH;
    if (!m_menuDrawerMsg.empty() && m_menuDrawerMsgT > 0)
        DrawText(m_menuDrawerMsg.c_str(), (int)x, (int)(fy - 20), 14,
                 m_menuDrawerMsgBad ? Color{230, 120, 110, 255} : Color{140, 210, 160, 255});
    else if (!m_menuThemeProblems.empty())
        DrawText(m_menuThemeProblems.front().c_str(), (int)x, (int)(fy - 20), 13, Color{230, 120, 110, 255});
    else if (!m_menuThemes->problems().empty())
        DrawText(m_menuThemes->problems().front().c_str(), (int)x, (int)(fy - 20), 13, Color{230, 170, 110, 255});
    if (m_menuDrawerNaming) {
        DrawText(T("Name the new theme. It starts as a copy of the one in use."), (int)x, (int)fy, 14,
                 Color{150, 155, 170, 255});
        drawField(x, fy + 22, w, 38, m_menuDrawerName, T("Theme name"), true, 18);
        fy += 70;
        const MpButton ok = buttonAt(x, fy, w / 2 - 6, 36, mouse);
        drawButton(ok, "Create and edit", 16, Color{40, 60, 48, 230}, Color{130, 190, 140, 210},
                   !m_menuDrawerName.empty());
        const MpButton cancel = buttonAt(x + w / 2 + 6, fy, w / 2 - 6, 36, mouse);
        drawButton(cancel, "Cancel", 16, Color{34, 36, 44, 220}, Color{90, 95, 110, 190});
    } else {
        const float bw = (w - 16) / 3;
        drawButton(buttonAt(x, fy, bw, 38, mouse), "New", 16, Color{40, 60, 48, 230}, Color{130, 190, 140, 210});
        drawButton(buttonAt(x + bw + 8, fy, bw, 38, mouse), "Import...", 16, Color{30, 38, 52, 220},
                   Color{110, 140, 190, 200}, fileDialog::available());
        drawButton(buttonAt(x + (bw + 8) * 2, fy, bw, 38, mouse), "Open folder", 16, Color{34, 36, 44, 220},
                   Color{90, 95, 110, 190});
        wrapText(T("Your themes are kept in data/themes/. Edit a folder theme by hand and the menu updates as you save."),
                 (int)x, (int)(fy + 48), (int)w, 12, Color{120, 125, 140, 255}, true);
    }
}

// The drawer is modal while open: true means it took this frame's input.
bool Game::updateMenuDrawer() {
    if (!m_menuDrawerOpen) return false;
    const Vector2 mouse = getMouse();
    const bool click = clickReleasedHere();
    const Rectangle d = menuDrawerRect();
    const float x = d.x + 20, w = d.width - 40;

    if (m_menuDrawerNaming) {
        odTextEditKeys(m_menuDrawerName, 60, OD_FILENAME_FORBIDDEN);
        if (IsKeyPressed(KEY_ESCAPE)) { m_menuDrawerNaming = false; return true; }
    } else if (IsKeyPressed(KEY_ESCAPE)) {
        m_menuDrawerOpen = false;
        return true;
    }

    // Scroll.
    const float footerH = m_menuDrawerNaming ? 150.0f : 110.0f;
    const float listTop = m_menuDrawerListTop, listH = m_screenH - footerH - listTop - 10;
    const float contentH = m_menuThemes->entries().size() * kRowH;
    if (CheckCollisionPointRec(mouse, d))
        m_menuDrawerScroll = std::clamp(m_menuDrawerScroll - GetMouseWheelMove() * 40.0f, 0.0f,
                                        std::max(0.0f, contentH - listH));
    if (!click) return true;

    // Outside the drawer: close it.
    if (!CheckCollisionPointRec(mouse, d)) { m_menuDrawerOpen = false; return true; }
    if (CheckCollisionPointRec(mouse, {d.x + d.width - 46, 20, 30, 30})) { m_menuDrawerOpen = false; return true; }

    // The footer.
    float fy = m_screenH - footerH;
    if (m_menuDrawerNaming) {
        fy += 70;
        if (CheckCollisionPointRec(mouse, {x, fy, w / 2 - 6, 36}) && !m_menuDrawerName.empty()) {
            const std::string from = m_menuRt ? m_menuRt->theme().name : std::string(odmenu::kClassic);
            std::string err;
            const std::string name = m_menuThemes->freeName(m_menuDrawerName);
            if (m_menuThemes->create(name, from, err) && applyMenuTheme(name)) {
                m_config.menuTheme = name;
                m_config.save(m_configPath);
                m_menuDrawerNaming = false;
                m_menuDrawerOpen = false;
                openMenuEditor();
            } else {
                menuDrawerNote(err.empty() ? std::string(T("Could not create the theme.")) : err, true);
            }
        } else if (CheckCollisionPointRec(mouse, {x + w / 2 + 6, fy, w / 2 - 6, 36})) {
            m_menuDrawerNaming = false;
        }
        return true;
    }
    const float bw = (w - 16) / 3;
    if (CheckCollisionPointRec(mouse, {x, fy, bw, 38})) {
        m_menuDrawerNaming = true;
        const std::string from = m_menuRt ? m_menuRt->theme().name : std::string(odmenu::kClassic);
        m_menuDrawerName = from + " " + T("copy");
        return true;
    }
    if (CheckCollisionPointRec(mouse, {x + bw + 8, fy, bw, 38}) && fileDialog::available()) {
        const std::string path = fileDialog::open(T("Import a menu theme"), {"odmenu"});
        if (!path.empty()) {
            std::string name;
            odmenu::Problems p;
            if (m_menuThemes->install(path, name, p))
                menuDrawerNote(std::string(T("Imported")) + " \"" + name + "\".", false);
            else
                menuDrawerNote(p.errors.empty() ? std::string(T("That is not a menu theme.")) : p.errors.front(), true);
        }
        return true;
    }
    if (CheckCollisionPointRec(mouse, {x + (bw + 8) * 2, fy, bw, 38})) {
        odlink::open("file://" + m_menuThemes->dir());
        return true;
    }

    // A row: its buttons, or the row itself to apply it.
    if (mouse.y < listTop || mouse.y >= listTop + listH) return true;
    const auto entries = m_menuThemes->entries();   // a copy: delete rescans
    float ry = listTop - m_menuDrawerScroll;
    for (const odmenu::ThemeEntry& e : entries) {
        const Rectangle row{x, ry, w, kRowH - 6};
        ry += kRowH;
        if (!CheckCollisionPointRec(mouse, row)) continue;
        if (!e.builtIn && CheckCollisionPointRec(mouse, {row.x + row.width - 92, row.y + 13, 80, 28})) {
            if (m_menuDrawerConfirmDelete != e.name) { m_menuDrawerConfirmDelete = e.name; return true; }
            std::string err;
            const bool wasCurrent = m_menuRt && m_menuRt->theme().name == e.name;
            if (m_menuThemes->remove(e.name, err)) {
                menuDrawerNote(std::string(T("Deleted")) + " \"" + e.name + "\".", false);
                if (wasCurrent) {
                    applyMenuTheme(odmenu::kClassic);
                    m_config.menuTheme = odmenu::kClassic;
                    m_config.save(m_configPath);
                }
            } else {
                menuDrawerNote(err, true);
            }
            m_menuDrawerConfirmDelete.clear();
            return true;
        }
        m_menuDrawerConfirmDelete.clear();
        if (!e.builtIn && CheckCollisionPointRec(mouse, {row.x + row.width - 180, row.y + 13, 80, 28})) {
            if (applyMenuTheme(e.name)) {
                m_config.menuTheme = e.name;
                m_config.save(m_configPath);
                m_menuDrawerOpen = false;
                openMenuEditor();
            }
            return true;
        }
        if (applyMenuTheme(e.name)) {
            if (e.name != m_config.menuTheme) achNote("themes_switched");
            m_config.menuTheme = e.name;
            m_config.save(m_configPath);
            Audio::get().playSfx("click_light");
            menuDrawerNote(std::string(T("Now using")) + " \"" + e.name + "\".", false);
        } else {
            menuDrawerNote(m_menuThemeProblems.empty() ? std::string(T("That theme does not load."))
                                                       : m_menuThemeProblems.front(), true);
        }
        return true;
    }
    return true;
}
