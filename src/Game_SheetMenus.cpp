// The world and map browsers, and the dialogs on them, in the sheets' look
// (New Doctrine's "lists": "ledger"). Classic keeps the drawing in
// Game_Browsers.cpp, untouched.
//
// Only the drawing moved. Each screen's update function answers its clicks,
// and it tests its own copies of the rectangles -- so every rectangle here is
// the old one, to the pixel. A button can change how it looks; it cannot move
// unless its update moves with it.

#include "Game.h"
#include "Sheet.h"
#include "Access.h"
#include "Theme.h"   // force-included in the client, not the server
#include "GameInternals.h"
#include "Game_Gdtl.h"
#include "util/NativeDialog.h"

#include <algorithm>
#include <cmath>
#include <sys/stat.h>

using namespace odSheet;

namespace {
constexpr Color kDanger{226, 92, 92, 255};
constexpr Color kRowOn{34, 42, 54, 255}, kRowHover{27, 33, 43, 255}, kRowIdle{17, 21, 28, 255};
bool exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}
}  // namespace

// ─── Shared pieces ──────────────────────────────────────────────────────────

bool Game::menuButton(Rectangle r, const char* label, MenuBtn kind, bool enabled, int fs) {
    const Color accent = hexToColor(m_config.accent());
    const Color hue = kind == MenuBtn::Primary ? accent : kind == MenuBtn::Danger ? kDanger
                    : kind == MenuBtn::Warn ? kWarn : kEdge;
    const bool hov = enabled && CheckCollisionPointRec(getMouse(), r);
    Color fill = kBand, edge = hue, ink = kInk;
    if (!enabled) {
        fill = kGround; edge = kRule; ink = Color{92, 100, 114, 255};
    } else if (kind == MenuBtn::Plain) {
        if (hov) { fill = Color{40, 49, 62, 255}; edge = accent; ink = WHITE; }
    } else if (hov) {
        fill = hue; ink = inkOn(hue);
    } else {
        fill = mix(kBand, hue, 0.16f);
    }
    DrawRectangleRec(r, fill);
    DrawRectangleLinesEx(r, 1, edge);
    const std::string t = odText::fitToWidth(label, (int)r.width - 12, fs, 10);
    DrawText(t.c_str(), (int)(r.x + (r.width - MeasureText(t.c_str(), fs)) / 2),
             (int)(r.y + (r.height - fs) / 2), fs, ink);
    return hov;
}

void Game::menuDialog(Rectangle box, const char* title, Color titleInk) {
    // Over the whole window, even from inside a body the theme placed in a
    // column: a dialog is modal, and a veil over half the screen says it is not.
    DrawRectangleRec({-m_inputOrigin.x, -m_inputOrigin.y, m_inputOrigin.x + 8192.0f, m_inputOrigin.y + 8192.0f},
                     Color{0, 0, 0, 170});
    DrawRectangleRec(box, kGround);
    DrawRectangleLinesEx(box, 1, kEdge);
    fitted(title, box.x + 24, box.y + 18, box.width - 48, 24, titleInk, 16);
    DrawRectangleRec({box.x + 1, box.y + 52, box.width - 2, 1}, kRule);
}

void Game::menuField(Rectangle r, const std::string& text) {
    const Color accent = hexToColor(m_config.accent());
    DrawRectangleRec(r, Color{16, 20, 27, 255});
    DrawRectangleLinesEx(r, 1, accent);
    DrawText(text.c_str(), (int)r.x + 10, (int)(r.y + (r.height - 20) / 2), 20, kInk);
    if ((int)(GetTime() * 2) % 2 == 0)
        DrawRectangle((int)r.x + 10 + MeasureText(text.c_str(), 20) + 1, (int)(r.y + (r.height - 20) / 2), 2, 20, accent);
}

void Game::menuHeading(const char* title, float x, float y) {
    DrawText(title, (int)x, (int)y, 32, kInk);
}

void Game::menuScrollbar(Rectangle track, int first, int shown, int total) {
    if (total <= shown || total <= 0) return;
    DrawRectangleRec(track, kTrack);
    const float h = std::max(24.0f, track.height * (float)shown / (float)total);
    const float y = track.y + (track.height - h) * (float)first / (float)std::max(1, total - shown);
    DrawRectangleRec({track.x, y, track.width, h}, kEdge);
}

// A small square button with a drawing in it: the world list's pin, delete
// and settings. Returns the colour to draw the drawing in.
static Color iconButton(Rectangle r, bool hov, Color accentEdge) {
    if (hov) {
        DrawRectangleRec(r, Color{40, 49, 62, 255});
        DrawRectangleLinesEx(r, 1, accentEdge);
    }
    return hov ? kInk : kDim;
}

// ─── Load World ─────────────────────────────────────────────────────────────

void Game::drawWorldBrowserSheet() {
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const float W = (float)m_screenW, H = (float)m_screenH;
    const int centerX = m_screenW / 2;

    menuHeading(T("Select World"), 32, 36);

    const Rectangle backRect = {20, H - 48, (float)(MeasureText(T("< Back"), 24) + 24), 36};
    const auto back = [&] { menuButton(backRect, T("Back")); };

    // ── The three dialogs (their buttons are answered in updateWorldBrowser) ──
    if (m_showDeleteConfirm) {
        const int dlgW = 500, dlgH = 180, dlgY = (m_screenH - dlgH) / 2;
        const Rectangle box = {(float)(m_screenW - dlgW) / 2, (float)dlgY, (float)dlgW, (float)dlgH};
        menuDialog(box, T("Delete this world permanently?"), kInk);
        fitted(m_worldInfos[m_deleteWorldIndex].worldName, box.x + 24, box.y + 70, box.width - 48, 20, accent, 12);
        DrawText(T("This cannot be undone."), (int)box.x + 24, (int)box.y + 98, 14, kDim);
        const int btnW = 120, btnH = 40, btnY = dlgY + dlgH - 60;
        const Rectangle del = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        menuButton(del, T("Delete"), MenuBtn::Danger);
        odAccess::drawHoldProgress(&odAccess::kDeleteWorld, del);
        menuButton({(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH}, T("Cancel"));
        return;
    }
    if (m_showWorldSettings) {
        const int dlgW = 500, dlgH = 340, dlgY = (m_screenH - dlgH) / 2;
        const Rectangle box = {(float)(m_screenW - dlgW) / 2, (float)dlgY, (float)dlgW, (float)dlgH};
        auto& wi = m_worldInfos[m_worldSettingsIndex];
        menuDialog(box, T("World Settings"));
        // Five ruled lines, tighter than a sheet's, above Turn History.
        float y = box.y + 62;
        const float fx = box.x + 24, fw = box.width - 48;
        const auto fact = [&](const char* k, const std::string& v, Color c) {
            DrawText(k, (int)fx, (int)y + 6, 15, kDim);
            const int kw = MeasureText(k, 15) + 16;
            int vfs = 16;
            const std::string t = odText::fitToWidth(v, (int)fw - kw, vfs, 11);
            right(t.c_str(), fx + fw, y + 5, vfs, c);
            DrawRectangleRec({fx, y + 27, fw, 1}, kRule);
            y += 28;
        };
        fact(T("Name"), wi.worldName, kInk);
        fact(T("File"), wi.filename, kDim);
        fact(T("Version"), wi.version, kDim);
        fact(T("Last played"), prettyPlayedAt(wi.lastPlayed), kDim);
        fact(T("Turns"), std::to_string(wi.turnCount), kDim);
        const int histW = 260, histH = 38, btnW = 120, btnH = 40, btnY = dlgY + dlgH - 55;
        menuButton({(float)(centerX - histW / 2), (float)(dlgY + dlgH - 108), (float)histW, (float)histH},
                   T("Turn History / Timelapse"), MenuBtn::Primary);
        menuButton({(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH}, T("Rename"));
        menuButton({(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH}, T("Close"));
        return;
    }
    if (m_showRenameDialog) {
        const int dlgW = 520, dlgH = 220, dlgX = (m_screenW - dlgW) / 2, dlgY = (m_screenH - dlgH) / 2;
        menuDialog({(float)dlgX, (float)dlgY, (float)dlgW, (float)dlgH}, T("Rename World"));
        DrawText(T("Enter new name:"), dlgX + 30, dlgY + 65, 16, kDim);
        menuField({(float)dlgX + 30, (float)dlgY + 90, (float)dlgW - 60, 36}, m_renameWorldNewName);
        const int btnW = 120, btnH = 40, btnY = dlgY + dlgH - 58;
        menuButton({(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH}, T("Rename"),
                   MenuBtn::Primary, !m_renameWorldNewName.empty());
        menuButton({(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH}, T("Cancel"));
        if (m_renameWorldNewName != m_renameWorldOldName && exists(m_dataDir + "saves/" + m_renameWorldNewName + ".odsv"))
            DrawText(T("A save with this name exists - will add (1), (2), etc."), dlgX + 30, dlgY + 132, 12, kWarn);
        return;
    }

    if (m_worldInfos.empty()) {
        odText::drawWrapped(T("No worlds found. Start a new game and save it!"), 32, 110, (int)W - 64, 18, kDim);
        back();
        return;
    }

    // ── The list: the same rows updateWorldBrowser tests ──
    const int count = (int)m_worldInfos.size();
    const int itemH = 72, startY = 90;
    const int maxVisible = std::max(1, (m_screenH - startY - 60) / itemH);
    const int maxScroll = std::max(0, count - maxVisible);
    m_fileScroll = std::clamp(m_fileScroll, 0, maxScroll);

    {   // Sort, top right: click to cycle (updateWorldBrowser)
        const std::string label = saveSortText();
        const int sw = MeasureText(label.c_str(), 16) + 24;
        menuButton({W - sw - 24, 48, (float)sw, 30}, label.c_str(), MenuBtn::Plain, true, 16);
    }

    m_worldHover = -1;
    for (int i = m_fileScroll; i < count && i < m_fileScroll + maxVisible; ++i) {
        const int y = startY + (i - m_fileScroll) * itemH;
        auto& wi = m_worldInfos[i];
        const Rectangle row = {20, (float)y, W - 40, (float)itemH};
        const bool sel = i == m_fileIndex, hov = CheckCollisionPointRec(mouse, row);
        if (hov) m_worldHover = i;
        DrawRectangleRec(row, sel ? kRowOn : hov ? kRowHover : kRowIdle);
        DrawRectangleLinesEx({row.x, row.y, row.width, row.height + 1}, 1, kRule);

        int nameX = 36;
        if (wi.campaign) {
            drawFlameIcon(46.0f, (float)(y + 17), 11.0f);
            nameX = 64;
        }
        const int btnSize = 32;
        const int gearX = m_screenW - 50 - btnSize - 10, gearY = y + (itemH - btnSize) / 2;
        const int delX = gearX - 10 - btnSize, pinX = delX - 10 - btnSize;
        fitted(wi.worldName, (float)nameX, (float)y + 12, (float)(pinX - nameX - 12), 22, sel ? WHITE : kInk, 14);

        std::string dates;
        if (!wi.version.empty() && wi.version != "unknown") dates = "v" + wi.version + "    ";
        if (!wi.lastPlayed.empty() && wi.lastPlayed != "unknown")
            dates += std::string(T("Last played")) + " " + prettyPlayedAt(wi.lastPlayed);
        DrawText(dates.c_str(), nameX, y + 42, 14, kDim);
        const std::string turns = wi.turnCount == 1 ? std::string(T("1 turn")) : std::string(TextFormat(T("%d turns"), wi.turnCount));
        DrawText(turns.c_str(), nameX + (dates.empty() ? 0 : MeasureText(dates.c_str(), 14) + 20), y + 42, 14, accent);

        // Pin, delete, settings: the rectangles updateWorldBrowser tests.
        const Rectangle pinR = {(float)pinX, (float)gearY, (float)btnSize, (float)btnSize};
        const Rectangle delR = {(float)delX, (float)gearY, (float)btnSize, (float)btnSize};
        const Rectangle gearR = {(float)gearX, (float)gearY, (float)btnSize, (float)btnSize};
        {
            const bool h = CheckCollisionPointRec(mouse, pinR);
            const Color c = wi.pinned ? accent : iconButton(pinR, h, accent);
            if (wi.pinned && h) iconButton(pinR, h, accent);
            const float pcx = pinR.x + 16, pcy = pinR.y + 14;
            if (wi.pinned) DrawCircleV({pcx, pcy}, 6.0f, c);
            else DrawCircleLinesV({pcx, pcy}, 6.0f, c);
            DrawLineEx({pcx, pcy + 5.0f}, {pcx + 5.0f, pcy + 12.0f}, 2.0f, c);
        }
        {
            const bool h = CheckCollisionPointRec(mouse, delR);
            const Color c = h ? kDanger : iconButton(delR, false, kDanger);
            if (h) iconButton(delR, true, kDanger);
            DrawLineEx({delR.x + 11, delR.y + 11}, {delR.x + 21, delR.y + 21}, 2.0f, c);
            DrawLineEx({delR.x + 21, delR.y + 11}, {delR.x + 11, delR.y + 21}, 2.0f, c);
        }
        {
            const bool h = CheckCollisionPointRec(mouse, gearR);
            const Color c = iconButton(gearR, h, accent);
            const float gx = gearR.x + 16, gy = gearR.y + 16;
            for (int t = 0; t < 8; ++t) {
                const float a = t * PI / 4;
                DrawCircleV({gx + 8.5f * cosf(a), gy + 8.5f * sinf(a)}, 2.4f, c);
            }
            DrawCircleV({gx, gy}, 7, c);
            DrawCircleV({gx, gy}, 3.5f, h ? Color{40, 49, 62, 255} : sel ? kRowOn : hov ? kRowHover : kRowIdle);
        }
        if (sel) DrawRectangleRec({row.x, row.y, 3, row.height}, accent);
    }
    menuScrollbar({W - 18, (float)startY, 4, (float)(maxVisible * itemH)}, m_fileScroll, maxVisible, count);
    back();
}

// ─── New World ──────────────────────────────────────────────────────────────

int Game::mapTabStartX() const {
    return odTheme::chromeLedger() ? 60 : m_screenW / 2 - 200;   // two tabs of 200
}

bool Game::drawMapBrowserSheet() {
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const float W = (float)m_screenW, H = (float)m_screenH;
    const int centerX = m_screenW / 2;

    menuHeading(T("New World"), 60, 28);

    // Tabs, square, under the heading (updateMapBrowser tests the same rectangles).
    const char* tabs[] = {T("Standard Worlds"), T("Custom Worlds")};
    for (int t = 0; t < 2; ++t) {
        const Rectangle r = {(float)(mapTabStartX() + t * 200), 80, 200, 36};
        const bool on = t == m_mapTabIndex, hov = CheckCollisionPointRec(mouse, r);
        DrawRectangleRec(r, on ? accent : hov ? Color{40, 49, 62, 255} : kBand);
        DrawRectangleLinesEx(r, 1, on || hov ? accent : kEdge);
        int tfs = 18;
        const std::string s = odText::fitToWidth(tabs[t], 188, tfs, 11);
        DrawText(s.c_str(), (int)(r.x + (r.width - MeasureText(s.c_str(), tfs)) / 2), 98 - tfs / 2, tfs, on ? inkOn(accent) : kInk);
    }
    DrawRectangleRec({60, 116, W - 120, 1}, kRule);

    // ── Dialogs drawn here and answered in updateMapBrowser ──
    const auto nameDialog = [&](const char* prompt, const std::string& name, const char* ok) {
        const int dlgW = 520, dlgH = 220, dlgX = (m_screenW - dlgW) / 2, dlgY = (m_screenH - dlgH) / 2;
        menuDialog({(float)dlgX, (float)dlgY, (float)dlgW, (float)dlgH}, T("Name Your World"));
        DrawText(prompt, dlgX + 30, dlgY + 65, 16, kDim);
        menuField({(float)dlgX + 30, (float)dlgY + 90, (float)dlgW - 60, 36}, name);
        const int btnW = 120, btnH = 40, btnY = dlgY + dlgH - 58;
        menuButton({(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH}, ok, MenuBtn::Primary, !name.empty());
        menuButton({(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH}, T("Cancel"));
        return Vector2{(float)dlgX, (float)dlgY};
    };
    if (m_showNewWorldDialog) {
        const Vector2 d = nameDialog(T("Enter a name for your world:"), m_newWorldName, T("Start"));
        if (exists(m_dataDir + "saves/" + m_newWorldName + ".odsv"))
            DrawText(T("A save with this name exists - will add (1), (2), etc."), (int)d.x + 30, (int)d.y + 132, 12, kWarn);
        // Under the field, not over it: the old dialog drew both lines through it.
        if (m_newWorldDialogFog)
            DrawText(T("Fog of war: on - fixed for the life of this world"), (int)d.x + 30, (int)d.y + 145, 14, accent);
        return true;
    }
    if (m_showImportNameDialog) {
        const Vector2 d = nameDialog(T("Enter a name for this map:"), m_importName, T("Create"));
        if (exists(m_dataDir + "custom_maps/" + m_importName)) {
            const std::string warn = "Warning: \"" + m_importName + "\" already exists -- will create a unique folder";
            DrawText(warn.c_str(), (int)d.x + 30, (int)d.y + 132, 12, kWarn);
        }
        return true;
    }
    if (m_showMapDeleteConfirm) {
        const int dlgW = 500, dlgH = 180, dlgY = (m_screenH - dlgH) / 2;
        const Rectangle box = {(float)(m_screenW - dlgW) / 2, (float)dlgY, (float)dlgW, (float)dlgH};
        menuDialog(box, T("Delete this custom map permanently?"), kInk);
        if (m_mapDeleteIndex >= 0 && m_mapDeleteIndex < (int)m_mapEntries.size())
            fitted(m_mapEntries[m_mapDeleteIndex].name, box.x + 24, box.y + 70, box.width - 48, 20, accent, 12);
        DrawText(T("This cannot be undone."), (int)box.x + 24, (int)box.y + 98, 14, kDim);
        const int btnW = 120, btnH = 40, btnY = dlgY + dlgH - 60;
        const Rectangle del = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        menuButton(del, T("Delete"), MenuBtn::Danger);
        odAccess::drawHoldProgress(&odAccess::kDeleteMap, del);
        menuButton({(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH}, T("Cancel"));
        return true;
    }
    return false;
}

// The list of maps, under the tabs, in the sheets' look. The same cards
// updateMapBrowser tests; drawn clipped above Back, which the old list was not.
void Game::drawMapListSheet(const std::vector<int>& visible, bool showImport, bool showGd5, bool showUnciv) {
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const float W = (float)m_screenW, H = (float)m_screenH;
    const int importIdx = (int)visible.size(), gd5Idx = importIdx + 1, uncivIdx = gd5Idx + (showGd5 ? 1 : 0);
    const int cardX = 60, cardW = m_screenW - 120, cardH = 100, cardGap = 8, listStartY = 130;
    const int total = (int)visible.size() + (showImport ? 1 : 0) + (showGd5 ? 1 : 0) + (showUnciv ? 1 : 0);
    const int maxVisible = std::max(1, (m_screenH - listStartY - 60) / (cardH + cardGap));
    const int maxScroll = std::max(0, total - maxVisible);
    m_mapScroll = std::clamp(m_mapScroll, 0, maxScroll);

    if (m_mapTabIndex == 0 && visible.empty()) {
        float y = listStartY + 20;
        DrawText(T("No scenarios found."), cardX, (int)y, 20, kDanger);
        y += 34;
        y += odText::drawWrapped(T("The game shipped with six, so its data folder is missing or was not extracted alongside the program. If you ran OpenDoctrines from inside the .zip, extract the whole folder first and run it from there."),
                                 cardX, (int)y, cardW, 16, kInk) + 12;
        const std::string where = "Looking in: " + m_dataDir + "STDmaps";
        DrawText(where.c_str(), cardX, (int)y, 14, kDim);
    }

    const int clipBottom = m_screenH - 56;
    // Scissor works in window pixels: the body may sit anywhere in the window.
    const Vector2 o = m_inputOrigin;
    BeginScissorMode((int)o.x, (int)o.y + listStartY - 2, m_screenW, std::max(0, clipBottom - listStartY + 2));
    for (int vi = m_mapScroll; vi < total; ++vi) {
        const int y = listStartY + (vi - m_mapScroll) * (cardH + cardGap);
        if (y > clipBottom) break;
        const Rectangle card = {(float)cardX, (float)y, (float)cardW, (float)cardH};
        const bool sel = vi == m_mapIndex, hov = CheckCollisionPointRec(mouse, card) && mouse.y < clipBottom;
        DrawRectangleRec(card, sel ? kRowOn : hov ? kRowHover : kRowIdle);
        DrawRectangleLinesEx(card, 1, sel ? accent : kRule);
        if (sel) DrawRectangleRec({card.x, card.y, 3, card.height}, accent);

        const bool isImport = showImport && vi == importIdx, isGd5 = showGd5 && vi == gd5Idx,
                   isUnciv = showUnciv && vi == uncivIdx;
        if (isImport || isGd5 || isUnciv) {
            const Color c = isImport ? accent : kWarn;
            const char* label = isImport ? T("Import .odmap") : isGd5 ? T("Import Greater Diplomacy 5 map") : T("Import Unciv map");
            const int lw = MeasureText(label, 20), cx = cardX + cardW / 2;
            DrawRectangleLinesEx({(float)(cx - lw / 2 - 44), (float)y + 32, 30, 30}, 1, c);
            DrawRectangle(cx - lw / 2 - 37, y + 46, 16, 2, c);
            DrawRectangle(cx - lw / 2 - 30, y + 39, 2, 16, c);
            DrawText(label, cx - lw / 2, y + 37, 20, hov ? WHITE : c);
            if (!isImport) DrawText(T("Experimental"), cx - lw / 2, y + 62, 13, kDim);
            continue;
        }

        auto& entry = m_mapEntries[visible[vi]];
        const Rectangle thumb = {(float)cardX + 12, (float)y + 10, 160, 80};
        Texture2D tex = getThumbTextureFromODM(entry.directory + entry.filename);
        if (tex.id == 0) tex = getThumbTexture(entry.thumbPath);
        if (tex.id > 0) DrawTexturePro(tex, {0, 0, (float)tex.width, (float)tex.height}, thumb, {0, 0}, 0, WHITE);
        else {
            DrawRectangleRec(thumb, kBand);
            DrawText(T("no preview"), (int)thumb.x + 30, (int)thumb.y + 32, 14, kDim);
        }
        DrawRectangleLinesEx(thumb, 1, kEdge);

        const int textX = (int)thumb.x + 176;
        const int textW = cardX + cardW - 64 - textX;
        fitted(entry.name, (float)textX, (float)y + 10, (float)textW - 60, 22, sel ? WHITE : kInk, 14);
        const std::string desc = entry.description.empty() ? std::string(T("(no description)")) : entry.description;
        const auto lines = wrapText(desc, 14, textW);
        int dy = y + 42;
        for (size_t li = 0; li < lines.size() && li < 3; ++li, dy += 18) {
            std::string line = lines[li];
            if (li == 2 && lines.size() > 3) { int f = 14; line = odText::fitToWidth(line + " ...", textW, f, 14); }
            DrawText(line.c_str(), textX, dy, 14, kDim);
        }

        // Details: the "i" at the right, the rectangle updateMapBrowser tests.
        const Rectangle info = {(float)(cardX + cardW - 40 - 14), (float)(y + cardH / 2 - 14), 28, 28};
        const bool ih = CheckCollisionPointRec(mouse, info);
        DrawRectangleRec(info, ih ? Color{40, 49, 62, 255} : kBand);
        DrawRectangleLinesEx(info, 1, ih ? accent : kEdge);
        DrawText("i", (int)(info.x + (28 - MeasureText("i", 18)) / 2), (int)info.y + 5, 18, ih ? WHITE : kInk);

        if (!entry.isStandard) {
            // An id that is a version reads as one; a generated folder name does not.
            if (entry.id.size() <= 10) {
                const std::string ver = "v" + entry.id;
                right(ver.c_str(), (float)(cardX + cardW - 14), (float)y + 12, 12, kDim);
            }
            const Rectangle del = {(float)(cardX + cardW - 44), (float)(y + cardH - 36), 30, 30};
            const bool dh = CheckCollisionPointRec(mouse, del);
            if (dh) { DrawRectangleRec(del, Color{40, 49, 62, 255}); DrawRectangleLinesEx(del, 1, kDanger); }
            const Color ink = dh ? kDanger : kDim;
            const int cx = (int)(del.x + del.width / 2), top = (int)(del.y + 9);
            DrawRectangle(cx - 8, top, 16, 2, ink);
            DrawRectangle(cx - 3, top - 3, 6, 2, ink);
            DrawRectangleLines(cx - 6, top + 3, 12, 11, ink);
            DrawRectangle(cx - 2, top + 5, 1, 7, ink);
            DrawRectangle(cx + 1, top + 5, 1, 7, ink);
        }
    }
    EndScissorMode();
    menuScrollbar({W - 48, (float)listStartY, 4, (float)(clipBottom - listStartY)}, m_mapScroll, maxVisible, total);
    menuButton({20, H - 44, (float)(MeasureText(T("< Back"), 24) + 24), 34}, T("Back"));
}

// ─── The file browser ───────────────────────────────────────────────────────

void Game::drawFileBrowserSheet() {
    const Color accent = hexToColor(m_config.accent());
    const Vector2 mouse = getMouse();
    const int centerX = m_screenW / 2;
    menuHeading(T("Load World"), 32, 56);
    DrawText(T("Select a save file or press ESC to go back"), 32, 100, 16, kDim);
    if (m_fileItems.empty()) {
        DrawText(T("No files found in this directory"), 32, 150, 18, kDim);
    } else {
        const int count = (int)m_fileItems.size(), itemH = 50, startY = 140;
        const int maxVisible = std::max(1, (m_screenH - startY - 30) / itemH);
        const int maxScroll = std::max(0, count - maxVisible);
        m_fileScroll = std::clamp(m_fileScroll, 0, maxScroll);
        for (int i = m_fileScroll; i < count && i < m_fileScroll + maxVisible; ++i) {
            const int y = startY + (i - m_fileScroll) * itemH;
            // updateFileBrowser hit-tests the old, text-wide box; the row is
            // drawn full width but only that box answers, so it lights with it.
            const int tw = MeasureText(m_fileItems[i].c_str(), 30);
            const bool hov = CheckCollisionPointRec(mouse, {(float)(centerX - tw / 2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10)});
            const Rectangle row = {20, (float)y - 5, (float)m_screenW - 40, (float)itemH - 2};
            const bool sel = i == m_fileIndex;
            DrawRectangleRec(row, sel ? kRowOn : hov ? kRowHover : kRowIdle);
            DrawRectangleLinesEx(row, 1, kRule);
            if (sel) DrawRectangleRec({row.x, row.y, 3, row.height}, accent);
            DrawText(m_fileItems[i].c_str(), centerX - tw / 2, y, 30, sel ? WHITE : kInk);
        }
        menuScrollbar({(float)m_screenW - 14, (float)startY, 4, (float)(maxVisible * itemH)}, m_fileScroll, maxVisible, count);
    }
    menuButton({20, (float)(m_screenH - 50), (float)(MeasureText(T("< Back"), 24) + 24), 36}, T("Back"));
}
