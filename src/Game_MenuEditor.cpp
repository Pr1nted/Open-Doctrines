// ─── THE VISUAL MENU EDITOR ───────────────────────────────────────────────
//
// What "New" in the Menu style drawer opens (docs/design/odmenu-plan.md,
// Phase 2). The theme's own runtime draws the screen being edited -- the same
// code the menus use, so what you see is what the menu will be -- and the
// editor keeps every click for itself: select, drag, resize, edit in the
// inspector, add from the templates, undo, save.
//
// TWO RULES THAT ARE NOT OBVIOUS:
//   - Deleting an element the BASE theme defines HIDES it instead. A theme
//     lists only what it changes, and an element simply missing from it comes
//     back from the base; worse, the tutorial finds things by id. Hidden keeps
//     the id and keeps it gone. Elements this theme added are really removed.
//   - Positions stay in the units they were written in. Dragging an element
//     whose x is "25%" moves it in percent of its parent, so it still scales
//     with the window afterwards.
//
// Built-in themes are not edited; the drawer only offers Edit on the player's.
#include "Game.h"
#include "GameInternals.h"
#include "Audio.h"
#include "MpWidgets.h"
#include "TextInput.h"
#include "menu/MenuRuntime.h"
#include "menu/MenuEditorState.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>

using nlohmann::json;
namespace fs = std::filesystem;

namespace {

// The screens a theme can describe. Phase 3 onward draws them from the theme;
// until then the editor still lets a theme author lay them out.
const char* kScreens[] = {"main", "singleplayer", "campaigns", "credits", "community", "pause",
                          "splash", "loading", "turn"};

const char* kAnchorsCycle[] = {"top-left", "top", "top-right", "left", "center", "right",
                               "bottom-left", "bottom", "bottom-right"};

struct AnimPreset { const char* name; };
const char* kEnterPresets[] = {"none", "fade", "slide-left", "slide-right", "slide-up", "pop"};
const char* kHoverPresets[] = {"none", "grow", "lift"};

// A top-bar button's width: at least `minW`, and wide enough for its label in
// the language in use -- drawing and hit-testing both ask this, so they agree.
float menuBarW(const char* label, float minW) {
    return std::max(minW, (float)MeasureText(T(label), 14) + 18.0f);
}

constexpr float kInspectorW = 330.0f;
constexpr float kBarH = 52.0f;
constexpr size_t kUndoDepth = 100;

}  // namespace

// ─── helpers ────────────────────────────────────────────────────────────────

namespace {

odmenu::Screen& editScreen(odmenu::Runtime& rt, const std::string& id) {
    odmenu::Theme& t = rt.themeMut();
    odmenu::Screen& s = t.screens[id];
    s.id = id;
    if (s.background.empty()) s.background = "native:menu_background";
    return s;
}

// Remove an element (anywhere in the tree) by id.
bool eraseById(std::vector<odmenu::Element>& els, const std::string& id) {
    for (size_t i = 0; i < els.size(); ++i) {
        if (els[i].id == id) { els.erase(els.begin() + (long)i); return true; }
        if (eraseById(els[i].children, id)) return true;
    }
    return false;
}

// An undo/redo snapshot back into a Screen. Parsed through the real parser,
// against the theme's style names, so a snapshot is exactly what a save
// would write and a reload would read.
bool screenFromJson(const json& j, const odmenu::Theme& t, const std::string& id, odmenu::Screen& out) {
    json doc = {{"format", odmenu::kFormat}, {"name", "undo"}, {"styles", json::object()},
                {"screens", {{id, j}}}};
    for (const auto& [k, v] : t.styles) doc["styles"][k] = json::object();
    odmenu::Theme tmp;
    odmenu::Problems p;
    if (!odmenu::parse(doc, tmp, p)) return false;
    out = tmp.screens[id];
    return true;
}

std::string uniqueId(const odmenu::Screen& s, const std::string& stem) {
    for (int i = 1;; ++i) {
        const std::string id = s.id + "." + stem + std::to_string(i);
        if (!odmenu::findElement(s, id)) return id;
    }
}

void applyEnterPreset(odmenu::Element& e, int p) {
    e.anim.enter = odmenu::Tween{};
    if (p == 0) return;
    e.anim.enter.ms = 400;
    e.anim.enter.ease = odmenu::Ease::OutCubic;
    e.anim.enter.pose.alpha = 0.0f;
    if (p == 2) e.anim.enter.pose.dx = 120.0f;
    if (p == 3) e.anim.enter.pose.dx = -120.0f;
    if (p == 4) e.anim.enter.pose.dy = 60.0f;
    if (p == 5) { e.anim.enter.pose.scale = 0.6f; e.anim.enter.ease = odmenu::Ease::OutBack; }
}
int enterPresetOf(const odmenu::Element& e) {
    const odmenu::Tween& t = e.anim.enter;
    if (!t.set()) return 0;
    if (t.pose.scale) return 5;
    if (t.pose.dx) return *t.pose.dx > 0 ? 2 : 3;
    if (t.pose.dy) return 4;
    return 1;
}
void applyHoverPreset(odmenu::Element& e, int p) {
    e.anim.hover = odmenu::Tween{};
    if (p == 0) return;
    e.anim.hover.ms = 120;
    if (p == 1) e.anim.hover.pose.scale = 1.05f;
    if (p == 2) e.anim.hover.pose.dy = -4.0f;
}
int hoverPresetOf(const odmenu::Element& e) {
    const odmenu::Tween& t = e.anim.hover;
    if (!t.set()) return 0;
    return t.pose.dy ? 2 : 1;
}

}  // namespace

// ─── open, close, save ──────────────────────────────────────────────────────

void Game::openMenuEditor() {
    if (!m_menuRt || !m_menuThemes) return;
    const std::string name = m_menuRt->theme().name;
    const odmenu::ThemeEntry* e = m_menuThemes->find(name);
    if (!e || e->builtIn) return;
    m_menuEd = std::make_unique<MenuEditorState>();
    m_menuEd->themeName = name;
    // What the base defines, so a delete of one of those hides instead.
    if (!e->base.empty()) {
        odmenu::Theme bt; odmenu::Assets ba; odmenu::Problems bp;
        if (m_menuThemes->load(e->base, bt, ba, bp))
            for (const auto& [sid, s] : bt.screens)
                odmenu::forEach(s.elements, [&](const odmenu::Element& el) { m_menuEd->baseIds.insert(sid + "/" + el.id); });
    }
    // Open on a screen the theme has, else the main menu.
    m_menuEd->screenId = m_menuRt->theme().screens.empty() ? "main" : m_menuRt->theme().screens.begin()->first;
    if (m_menuRt->hasScreen("main")) m_menuEd->screenId = "main";
    editScreen(*m_menuRt, m_menuEd->screenId);
    m_menuRt->enter(m_menuEd->screenId);
    m_menuEditorOpen = true;
}

void Game::menuEditorSnapshot() {
    MenuEditorState& ed = *m_menuEd;
    ed.undo.push_back(odmenu::writeScreen(editScreen(*m_menuRt, ed.screenId)));
    if (ed.undo.size() > kUndoDepth) ed.undo.erase(ed.undo.begin());
    ed.redo.clear();
    ed.dirty = true;
}

// -1 undo, +1 redo.
void Game::menuEditorStep(int dir) {
    MenuEditorState& ed = *m_menuEd;
    std::vector<json>& from = dir < 0 ? ed.undo : ed.redo;
    std::vector<json>& to = dir < 0 ? ed.redo : ed.undo;
    if (from.empty()) return;
    odmenu::Screen& sc = editScreen(*m_menuRt, ed.screenId);
    odmenu::Screen back;
    if (!screenFromJson(from.back(), m_menuRt->theme(), ed.screenId, back)) { from.pop_back(); return; }
    to.push_back(odmenu::writeScreen(sc));
    from.pop_back();
    sc = back;
    sc.id = ed.screenId;
    if (!ed.sel.empty() && !odmenu::findElement(sc, ed.sel)) ed.sel.clear();
    ed.dirty = true;
    m_menuRt->relayout();
}

void Game::menuEditorNote(const std::string& m, bool bad) {
    m_menuEd->note = m;
    m_menuEd->noteBad = bad;
    m_menuEd->noteT = bad ? 8.0f : 4.0f;
}

bool Game::menuEditorSave() {
    MenuEditorState& ed = *m_menuEd;
    const odmenu::ThemeEntry* e = m_menuThemes->find(ed.themeName);
    if (!e || e->builtIn) { menuEditorNote(T("This theme cannot be saved."), true); return false; }
    // Every screen the theme now has, written in full; the theme.json (name,
    // base, styles) is left as it is.
    const odmenu::Theme& t = m_menuRt->theme();
    std::string err;
    if (e->folder) {
        std::error_code ec;
        fs::create_directories(fs::path(e->path) / "screens", ec);
        for (const auto& [sid, s] : t.screens) {
            std::ofstream f(fs::path(e->path) / "screens" / (sid + ".json"));
            f << odmenu::writeScreen(s).dump(2) << "\n";
            if (!f) err = "could not write screens/" + sid + ".json";
        }
    } else {
        odmenu::ThemeFiles files;
        if (odmenu::readThemeFiles(e->path, files, err)) {
            json sc = json::object();
            for (const auto& [sid, s] : t.screens) sc[sid] = odmenu::writeScreen(s);
            files.doc["screens"] = sc;
            odmenu::writeThemeArchive(e->path, files, err);
        }
    }
    if (!err.empty()) { menuEditorNote(err, true); return false; }
    ed.dirty = false;
    m_menuThemeStamp = m_menuThemes->stamp(ed.themeName);   // our own write is not an outside edit
    menuEditorNote(T("Saved."), false);
    achNote("themes_saved");
    return true;
}

void Game::closeMenuEditor() {
    if (!m_menuEd) return;
    const std::string name = m_menuEd->themeName;
    m_menuEd.reset();
    m_menuEditorOpen = false;
    // Unsaved changes live only in the runtime's copy: reload from disk so
    // the menu shows what is actually saved.
    applyMenuTheme(name);
}

// ─── a frame ────────────────────────────────────────────────────────────────

void Game::drawMenuEditor() {
    if (!m_menuEd || !m_menuRt) return;
    MenuEditorState& ed = *m_menuEd;
    const Vector2 mouse = getMouse();
    const Color accent = hexToColor(m_config.accent());

    // The canvas: the screen itself, input withheld from it.
    m_menuRt->update(GetFrameTime(), {-1, -1}, false, false, false);
    m_menuRt->draw();

    // Outline every element faintly, the selected one strongly.
    for (const odmenu::Placed& p : m_menuRt->placed()) {
        const Rectangle r{p.rect.x, p.rect.y, p.rect.w, p.rect.h};
        if (p.el->id == ed.sel) {
            DrawRectangleLinesEx(r, 2, accent);
            DrawRectangle((int)(r.x + r.width - 6), (int)(r.y + r.height - 6), 12, 12, accent);
            DrawText(p.el->id.c_str(), (int)r.x, (int)(r.y - 16), 13, accent);
        } else {
            DrawRectangleLinesEx(r, 1, Color{255, 255, 255, 40});
        }
    }

    // ── the top bar ──
    DrawRectangle(0, 0, m_screenW, (int)kBarH, Color{14, 16, 22, 245});
    DrawRectangle(0, (int)kBarH - 2, m_screenW, 2, ColorAlpha(accent, 0.6f));
    float bx = 10;
    auto bar = [&](const char* label, float w, bool enabled = true) {
        w = menuBarW(label, w);
        const MpButton b = buttonAt(bx, 10, w, 32, mouse);
        drawButton(b, label, 14, Color{30, 34, 46, 230}, Color{100, 110, 140, 200}, enabled);
        bx += w + 6;
    };
    DrawText(T("Screen"), (int)bx, 18, 14, Color{150, 155, 170, 255});
    bx += (float)MeasureText(T("Screen"), 14) + 8;
    bar("<", 28);
    DrawText(ed.screenId.c_str(), (int)bx + 4, 18, 16, WHITE);
    bx += 110;
    bar(">", 28);
    bx += 10;
    static const char* kAdd[] = {"Button", "Label", "Live value", "Image", "Panel", "Toggle", "Slider", "Dropdown"};
    DrawText(T("Add"), (int)bx, 18, 14, Color{150, 155, 170, 255});
    bx += (float)MeasureText(T("Add"), 14) + 8;
    for (const char* a : kAdd) bar(a, 0);
    bx += 10;
    bar("Undo", 60, !ed.undo.empty());
    bar("Redo", 60, !ed.redo.empty());
    bar("Preview", 76);
    bar(ed.dirty ? "Save*" : "Save", 64);
    bar("Close", 64);

    // ── the inspector ──
    const odmenu::Screen& sc = editScreen(*m_menuRt, ed.screenId);
    const odmenu::Element* e = ed.sel.empty() ? nullptr : odmenu::findElement(sc, ed.sel);
    const float ix = m_screenW - kInspectorW;
    DrawRectangle((int)ix, (int)kBarH, (int)kInspectorW, m_screenH - (int)kBarH, Color{16, 18, 26, 240});
    float iy = kBarH + 12;
    const float fx = ix + 110, fw = kInspectorW - 122;
    if (!e) {
        DrawText(T("Click an element to edit it."), (int)ix + 14, (int)iy, 15, Color{160, 165, 180, 255});
        iy += 26;
        DrawText(T("Drag to move, drag the corner to resize."), (int)ix + 14, (int)iy, 13, Color{120, 125, 140, 255});
        iy += 20;
        DrawText(T("Arrow keys nudge; Delete removes."), (int)ix + 14, (int)iy, 13, Color{120, 125, 140, 255});
        iy += 20;
        DrawText(m_menuRt->theme().name.c_str(), (int)ix + 14, (int)iy + 20, 18, accent);
    } else {
        DrawText(e->id.c_str(), (int)ix + 14, (int)iy, 17, WHITE);
        iy += 22;
        // The template's name as a theme file spells it -- an id, not a word.
        const std::string kind = e->tmpl == odmenu::Template::Native ? std::string("native:") + e->native
                                                                     : std::string(odmenu::templateName(e->tmpl));
        DrawText(kind.c_str(), (int)ix + 14, (int)iy, 13, Color{140, 150, 165, 255});
        iy += 26;
        auto row = [&](int idx, const char* label, const std::string& value) {
            DrawText(T(label), (int)ix + 14, (int)iy + 8, 14, Color{160, 165, 180, 255});
            const bool focused = ed.field == idx;
            drawField(fx, iy, fw, 30, focused ? ed.fieldText : value, "", focused, 15);
            iy += 36;
        };
        auto cyc = [&](const char* label, const std::string& value) {
            DrawText(T(label), (int)ix + 14, (int)iy + 8, 14, Color{160, 165, 180, 255});
            drawButton(buttonAt(fx, iy, fw, 30, mouse), value.c_str(), 14, Color{26, 30, 40, 230},
                       Color{90, 100, 130, 200});
            iy += 36;
        };
        row(0, "Text", e->text);
        row(1, "Action", e->action);
        cyc("Style", e->style.empty() ? std::string("-") : e->style);
        cyc("Anchor", odmenu::anchorName(e->anchor));
        row(2, "X", odmenu::lenString(e->x));
        row(3, "Y", odmenu::lenString(e->y));
        row(4, "Width", odmenu::lenString(e->w));
        row(5, "Height", odmenu::lenString(e->h));
        row(6, "Shown if", e->visible);
        cyc("Hidden", e->hidden ? T("yes") : T("no"));
        cyc("Enter", kEnterPresets[enterPresetOf(*e)]);
        cyc("Hover", kHoverPresets[hoverPresetOf(*e)]);
        cyc("Layer", std::to_string(e->z));
        iy += 6;
        drawButton(buttonAt(ix + 14, iy, kInspectorW - 28, 32, mouse), "Delete", 15, Color{60, 28, 30, 230},
                   Color{180, 90, 90, 210});
    }
    if (ed.noteT > 0) {
        ed.noteT -= GetFrameTime();
        DrawText(ed.note.c_str(), (int)ix + 14, m_screenH - 30, 14,
                 ed.noteBad ? Color{230, 120, 110, 255} : Color{140, 210, 160, 255});
    }
}

bool Game::updateMenuEditor() {
    if (!m_menuEd || !m_menuRt) return false;
    MenuEditorState& ed = *m_menuEd;
    const Vector2 mouse = getMouse();
    const bool pressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    const bool click = clickReleasedHere();
    const float scale = 1.0f;   // logical points: the UI scale magnifies them globally
    odmenu::Screen& sc = editScreen(*m_menuRt, ed.screenId);
    odmenu::Element* e = ed.sel.empty() ? nullptr : odmenu::findElement(sc, ed.sel);
    const float ix = m_screenW - kInspectorW;
    const float fx = ix + 110, fw = kInspectorW - 122;

    auto relayout = [&] { m_menuRt->relayout(); };
    auto commitField = [&] {
        if (ed.field < 0 || !e) { ed.field = -1; return; }
        menuEditorSnapshot();
        odmenu::Len l;
        switch (ed.field) {
            case 0: e->text = ed.fieldText; break;
            case 1: e->action = ed.fieldText; break;
            case 2: if (odmenu::parseLen(ed.fieldText, l) && l.kind != odmenu::Len::Auto) e->x = l; break;
            case 3: if (odmenu::parseLen(ed.fieldText, l) && l.kind != odmenu::Len::Auto) e->y = l; break;
            case 4: if (odmenu::parseLen(ed.fieldText, l)) e->w = l; break;
            case 5: if (odmenu::parseLen(ed.fieldText, l)) e->h = l; break;
            case 6: e->visible = ed.fieldText; break;
        }
        ed.field = -1;
        relayout();
    };

    // Typing in a field.
    if (ed.field >= 0) {
        odTextEditKeys(ed.fieldText, 200);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) { commitField(); return true; }
        if (IsKeyPressed(KEY_ESCAPE)) { ed.field = -1; return true; }
    } else {
        if (IsKeyPressed(KEY_ESCAPE)) {
            if (!ed.sel.empty()) ed.sel.clear();
            else closeMenuEditor();
            return true;
        }
        const bool cmd = IsKeyDown(KEY_LEFT_SUPER) || IsKeyDown(KEY_RIGHT_SUPER) ||
                         IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
        if (cmd && IsKeyPressed(KEY_S)) { menuEditorSave(); return true; }
        if (cmd && IsKeyPressed(KEY_Z)) { menuEditorStep(IsKeyDown(KEY_LEFT_SHIFT) ? +1 : -1); return true; }
        if (cmd && IsKeyPressed(KEY_Y)) { menuEditorStep(+1); return true; }
        // Nudge and delete.
        if (e) {
            const int nx = IsKeyPressed(KEY_RIGHT) - IsKeyPressed(KEY_LEFT);
            const int ny = IsKeyPressed(KEY_DOWN) - IsKeyPressed(KEY_UP);
            if ((nx || ny)) {
                menuEditorSnapshot();
                const float step = IsKeyDown(KEY_LEFT_SHIFT) ? 10.0f : 1.0f;
                if (e->x.kind == odmenu::Len::Points) e->x.v += nx * step;
                if (e->y.kind == odmenu::Len::Points) e->y.v += ny * step;
                relayout();
            }
            if (IsKeyPressed(KEY_DELETE) || IsKeyPressed(KEY_BACKSPACE)) {
                menuEditorSnapshot();
                if (ed.baseIds.count(ed.screenId + "/" + e->id)) e->hidden = true;
                else eraseById(sc.elements, e->id);
                ed.sel.clear();
                relayout();
                return true;
            }
        }
    }

    // ── dragging ──
    if (ed.drag && IsMouseButtonDown(MOUSE_BUTTON_LEFT) && e) {
        const float ddx = mouse.x - ed.dragFrom.x, ddy = mouse.y - ed.dragFrom.y;
        auto shift = [&](const odmenu::Len& from, float px, float parent) {
            odmenu::Len l = from;
            if (l.kind == odmenu::Len::Percent && parent > 0) l.v += px / parent * 100.0f;
            else { l.kind = odmenu::Len::Points; l.v += px / scale; }
            l.v = std::round(l.v * 10.0f) / 10.0f;
            return l;
        };
        if (ed.drag == 1) {
            e->x = shift(ed.x0, ddx, ed.parentW);
            e->y = shift(ed.y0, ddy, ed.parentH);
        } else {
            e->w = shift(ed.w0, ddx, ed.parentW);
            e->h = shift(ed.h0, ddy, ed.parentH);
            if (e->w.v < 4) e->w.v = 4;
            if (e->h.v < 4) e->h.v = 4;
        }
        relayout();
        return true;
    }
    if (ed.drag && !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
        ed.drag = 0;
        // A press that never moved was a selection, not an edit: drop the
        // snapshot it took, and the "unsaved" mark with it.
        if (!ed.undo.empty() && ed.undo.back() == odmenu::writeScreen(sc)) {
            ed.undo.pop_back();
            ed.dirty = ed.dirtyBefore;
        }
        return true;
    }

    // ── the top bar ──
    if (mouse.y < kBarH) {
        if (!click) return true;
        float bx = 10;
        auto hit = [&](const char* label, float w) {
            w = menuBarW(label, w);
            const bool h = CheckCollisionPointRec(mouse, {bx, 10, w, 32});
            bx += w + 6;
            return h;
        };
        bx += (float)MeasureText(T("Screen"), 14) + 8;
        const int n = (int)(sizeof(kScreens) / sizeof(kScreens[0]));
        int at = 0;
        for (int i = 0; i < n; ++i) if (ed.screenId == kScreens[i]) at = i;
        int go = 0;
        if (hit("<", 28)) go = -1;
        bx += 110;
        if (hit(">", 28)) go = 1;
        if (go) {
            commitField();
            ed.screenId = kScreens[(at + go + n) % n];
            ed.sel.clear();
            ed.undo.clear(); ed.redo.clear();
            editScreen(*m_menuRt, ed.screenId);
            m_menuRt->enter(ed.screenId);
            return true;
        }
        bx += 10;
        bx += (float)MeasureText(T("Add"), 14) + 8;
        static const odmenu::Template kAddT[] = {odmenu::Template::Button, odmenu::Template::Label,
            odmenu::Template::Display, odmenu::Template::Image, odmenu::Template::Panel, odmenu::Template::Toggle,
            odmenu::Template::Slider, odmenu::Template::Dropdown};
        static const char* kAdd[] = {"Button", "Label", "Live value", "Image", "Panel", "Toggle", "Slider", "Dropdown"};
        for (int i = 0; i < 8; ++i) {
            if (!hit(kAdd[i], 0)) continue;
            menuEditorSnapshot();
            odmenu::Element ne;
            ne.tmpl = kAddT[i];
            ne.id = uniqueId(sc, odmenu::templateName(ne.tmpl));
            ne.anchor = odmenu::Anchor::Center;
            ne.w = odmenu::Len::pt(ne.tmpl == odmenu::Template::Panel ? 300.0f : 240.0f);
            ne.h = odmenu::Len::pt(ne.tmpl == odmenu::Template::Panel ? 200.0f : 44.0f);
            ne.text = ne.tmpl == odmenu::Template::Display ? "{account.nickname}" : kAdd[i];
            if (ne.tmpl == odmenu::Template::Image) ne.image = "assets/image.png";
            if (ne.tmpl == odmenu::Template::Dropdown) ne.options = {"One", "Two"};
            if (m_menuRt->theme().styles.count("primary")) ne.style = "primary";
            sc.elements.push_back(ne);
            ed.sel = ne.id;
            relayout();
            return true;
        }
        bx += 10;
        if (hit("Undo", 60)) { menuEditorStep(-1); return true; }
        if (hit("Redo", 60)) { menuEditorStep(+1); return true; }
        if (hit("Preview", 76)) { m_menuRt->replay(); return true; }
        if (hit(ed.dirty ? "Save*" : "Save", 64)) { commitField(); menuEditorSave(); return true; }
        if (hit("Close", 64)) { commitField(); closeMenuEditor(); return true; }
        return true;
    }

    // ── the inspector ──
    if (mouse.x >= ix) {
        if (!click || !e) return true;
        float iy = kBarH + 12 + 22 + 26;
        auto rowHit = [&]() { const bool h = CheckCollisionPointRec(mouse, {fx, iy, fw, 30}); iy += 36; return h; };
        auto startField = [&](int idx, const std::string& v) { commitField(); ed.field = idx; ed.fieldText = v; };
        if (rowHit()) { startField(0, e->text); return true; }
        if (rowHit()) { startField(1, e->action); return true; }
        if (rowHit()) {   // style: cycle through the theme's styles and none
            commitField();
            menuEditorSnapshot();
            std::vector<std::string> names{""};
            for (const auto& [k, v] : m_menuRt->theme().styles) names.push_back(k);
            size_t i = 0;
            for (size_t k = 0; k < names.size(); ++k) if (names[k] == e->style) i = k;
            e->style = names[(i + 1) % names.size()];
            relayout();
            return true;
        }
        if (rowHit()) {
            commitField();
            menuEditorSnapshot();
            e->anchor = (odmenu::Anchor)(((int)e->anchor + 1) % 9);
            e->pivot.reset();
            relayout();
            return true;
        }
        if (rowHit()) { startField(2, odmenu::lenString(e->x)); return true; }
        if (rowHit()) { startField(3, odmenu::lenString(e->y)); return true; }
        if (rowHit()) { startField(4, odmenu::lenString(e->w)); return true; }
        if (rowHit()) { startField(5, odmenu::lenString(e->h)); return true; }
        if (rowHit()) { startField(6, e->visible); return true; }
        if (rowHit()) { commitField(); menuEditorSnapshot(); e->hidden = !e->hidden; relayout(); return true; }
        if (rowHit()) {
            commitField(); menuEditorSnapshot();
            applyEnterPreset(*e, (enterPresetOf(*e) + 1) % 6);
            m_menuRt->replay();
            return true;
        }
        if (rowHit()) { commitField(); menuEditorSnapshot(); applyHoverPreset(*e, (hoverPresetOf(*e) + 1) % 3); return true; }
        if (rowHit()) { commitField(); menuEditorSnapshot(); e->z = (e->z + 1) % 10; relayout(); return true; }
        iy += 6;
        if (CheckCollisionPointRec(mouse, {ix + 14, iy, kInspectorW - 28, 32})) {
            commitField();
            menuEditorSnapshot();
            if (ed.baseIds.count(ed.screenId + "/" + e->id)) e->hidden = true;
            else eraseById(sc.elements, e->id);
            ed.sel.clear();
            relayout();
        }
        return true;
    }

    // ── the canvas: select, and start a drag ──
    if (pressed) {
        commitField();
        // The resize handle of the selection first.
        for (const odmenu::Placed& p : m_menuRt->placed()) {
            if (p.el->id != ed.sel) continue;
            const Rectangle h{p.rect.x + p.rect.w - 8, p.rect.y + p.rect.h - 8, 16, 16};
            if (CheckCollisionPointRec(mouse, h)) {
                menuEditorSnapshot();
                ed.drag = 2;
                ed.dragFrom = mouse;
                odmenu::Element* se = odmenu::findElement(sc, ed.sel);
                // "auto" becomes points the moment it is resized.
                ed.w0 = se->w.kind == odmenu::Len::Auto ? odmenu::Len::pt(p.rect.w / scale) : se->w;
                ed.h0 = se->h.kind == odmenu::Len::Auto ? odmenu::Len::pt(p.rect.h / scale) : se->h;
                ed.parentW = (float)m_screenW; ed.parentH = (float)m_screenH;
                for (const odmenu::Placed& pp : m_menuRt->placed())
                    if (pp.el == p.parent) { ed.parentW = pp.rect.w; ed.parentH = pp.rect.h; }
                return true;
            }
        }
        const odmenu::Placed* hit = odmenu::hitTest(m_menuRt->placed(), mouse.x, mouse.y);
        if (!hit) { ed.sel.clear(); return true; }
        ed.sel = hit->el->id;
        ed.dirtyBefore = ed.dirty;
        menuEditorSnapshot();
        ed.drag = 1;
        ed.dragFrom = mouse;
        odmenu::Element* se = odmenu::findElement(sc, ed.sel);
        ed.x0 = se->x; ed.y0 = se->y;
        ed.parentW = (float)m_screenW; ed.parentH = (float)m_screenH;
        for (const odmenu::Placed& pp : m_menuRt->placed())
            if (pp.el == hit->parent) { ed.parentW = pp.rect.w; ed.parentH = pp.rect.h; }
    }
    return true;
}
