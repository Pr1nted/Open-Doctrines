// The .odmenu model, without a window: parsing and validation, inheritance,
// the writer, layout and animation. See docs/design/odmenu-plan.md.
//
// Build target: MenuModelTest.
#include "menu/MenuAnim.h"
#include "menu/MenuJson.h"
#include "menu/MenuLayout.h"
#include "menu/MenuThemes.h"

#include "miniz.h"

#include <filesystem>
#include <fstream>

#include <cmath>
#include <cstdio>
#include <string>

using nlohmann::json;
using namespace odmenu;

static int g_checks = 0, g_failed = 0;
static void ok(bool c, const std::string& w) {
    ++g_checks;
    if (c) return;
    ++g_failed;
    printf("  FAIL  %s\n", w.c_str());
}
static void section(const char* n) { printf("\n== %s ==\n", n); }
static bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }

static json classic() {
    return json::parse(R"({
      "format": 1, "name": "Classic", "author": "OpenDoctrines",
      "styles": { "primary": { "fill": "#1e202cdc", "text": "#ebebf0", "fontSize": 30 },
                  "dim":     { "text": "#888" } },
      "screens": { "main": {
        "background": "native:menu_background",
        "elements": [
          { "id": "main.title", "template": "label", "text": "OpenDoctrines",
            "anchor": "top", "y": 80, "style": "primary" },
          { "id": "main.buttons", "template": "panel", "anchor": "center", "w": 320, "h": 400,
            "stack": { "dir": "v", "gap": 10 },
            "children": [
              { "id": "main.single", "template": "button", "text": "Play Singleplayer",
                "action": "open:singleplayer", "w": 320, "h": 50, "style": "primary",
                "anim": { "enter": { "from": { "x": 140, "alpha": 0 }, "ms": 450, "delay": 60 } } },
              { "id": "main.multi", "template": "button", "text": "Play Multiplayer",
                "action": "open:multiplayer", "w": 320, "h": 50, "style": "primary" },
              { "id": "main.quit", "template": "button", "text": "Quit",
                "action": "quit", "w": 320, "h": 50 }
            ] },
          { "id": "main.version", "template": "display", "text": "{version}",
            "anchor": "bottom-right", "x": -8, "y": -8, "style": "dim" }
        ] } }
    })");
}

int main(int argc, char** argv) {
    printf("odmenu model\n");

    section("small parsers");
    {
        Rgba c;
        ok(parseColor("#ff8000", c) && c.r == 255 && c.g == 128 && c.b == 0 && c.a == 255, "#rrggbb");
        ok(parseColor("#ff800080", c) && c.a == 128, "#rrggbbaa");
        ok(parseColor("#fff", c) && c.r == 255 && c.b == 255, "#rgb");
        ok(!parseColor("ff8000", c) && !parseColor("#ggg", c) && !parseColor("#12345", c), "bad colours refused");
        ok(parseColor("accent", c) && c.accent && c.a == 255 && colorString(c) == "accent", "the player's accent");
        ok(parseColor("accent40", c) && c.accent && c.a == 0x40 && colorString(c) == "accent40", "with an alpha");
        ok(!parseColor("accentz", c) && !parseColor("accent4", c), "a bad accent alpha is refused");
        ok(colorString(Rgba{255, 128, 0, 255}) == "#ff8000" && colorString(Rgba{1, 2, 3, 4}) == "#01020304",
           "colours write back");
        Len l;
        ok(parseLen("12", l) && l.kind == Len::Points && l.v == 12, "points");
        ok(parseLen("50%", l) && l.kind == Len::Percent && l.v == 50, "percent");
        ok(parseLen("auto", l) && l.kind == Len::Auto, "auto");
        ok(!parseLen("12px", l) && !parseLen("%", l) && !parseLen("", l), "bad lengths refused");
        Anchor a;
        ok(parseAnchor("bottom-right", a) && a == Anchor::BottomRight && anchorFx(a) == 1 && anchorFy(a) == 1,
           "anchors");
        ok(parseAnchor("centre", a) && a == Anchor::Center, "centre is center");
        Template t; std::string nat;
        ok(parseTemplate("native:server_list", t, nat) && t == Template::Native && nat == "server_list",
           "native templates");
        ok(!parseTemplate("native", t, nat) && !parseTemplate("buton", t, nat), "bare native and typos refused");
    }

    section("a valid theme parses");
    Theme th;
    {
        Problems p;
        ok(parse(classic(), th, p), "classic parses");
        for (auto& e : p.errors) printf("    %s\n", e.c_str());
        ok(p.warnings.empty(), "and has no warnings");
        const Screen* m = th.screen("main");
        ok(m && m->elements.size() == 3, "three top-level elements");
        const Element* single = m ? findElement(*m, "main.single") : nullptr;
        ok(single && single->tmpl == Template::Button && single->action == "open:singleplayer",
           "a child is found by id");
        ok(single && near(single->anim.enter.ms, 450) && single->anim.enter.pose.dx && *single->anim.enter.pose.dx == 140,
           "its enter animation");
        Style s = resolveStyle(th, *single);
        ok(s.fontSize && *s.fontSize == 30 && s.text && s.text->r == 235, "its named style");
        ok(s.radius && s.padding && s.border, "and the defaults for the rest");
    }

    section("validation collects every problem");
    {
        json j = classic();
        j.erase("name");
        j["format"] = 9;
        auto& els = j["screens"]["main"]["elements"];
        els.push_back({{"id", "main.title"}, {"template", "label"}});                // duplicate id
        els.push_back({{"id", "x1"}, {"template", "buton"}});                        // bad template
        els.push_back({{"id", "x2"}, {"template", "label"}, {"anchor", "nowhere"}}); // bad anchor
        els.push_back({{"id", "x3"}, {"template", "label"}, {"style", "missing"}});  // unknown style
        els.push_back({{"id", "x4"}, {"template", "label"}, {"styleOverride", {{"fill", "red"}}}});
        els.push_back({{"id", "x5"}, {"template", "label"}, {"children", json::array()}}); // not a container
        els.push_back({{"id", "x6"}, {"template", "label"}, {"wobble", 3}});         // unknown key: warning
        Theme t; Problems p;
        ok(!parse(j, t, p), "refused");
        auto has = [&](const std::string& s) {
            for (auto& e : p.errors) if (e.find(s) != std::string::npos) return true;
            return false;
        };
        ok(has("no name"), "missing name");
        ok(has("newer than this game reads"), "a newer format");
        ok(has("used twice"), "a duplicate id");
        ok(has("unknown template \"buton\""), "a misspelt template");
        ok(has("unknown anchor"), "a bad anchor");
        ok(has("no style called \"missing\""), "an undefined style");
        ok(has("is not a colour"), "a bad colour");
        ok(has("only a panel can hold children"), "children on a label");
        ok(p.warnings.size() == 1 && p.warnings[0].find("wobble") != std::string::npos,
           "an unknown key is a warning, not an error");
    }

    section("inheritance: a theme lists only what it changes");
    {
        json child = json::parse(R"({
          "format": 1, "name": "Mine", "base": "Classic",
          "styles": { "primary": { "fill": "#ff0000" } },
          "screens": { "main": { "elements": [
            { "id": "main.buttons", "children": [
                { "id": "main.multi", "text": "Online" },
                { "id": "main.discord", "template": "button", "text": "Discord",
                  "action": "url:https://example.org", "after": "main.multi" },
                { "id": "main.quit", "remove": true } ] },
            { "id": "main.title", "y": 120 } ] } }
        })");
        Theme t; Problems p;
        ok(parse(merge(classic(), child), t, p), "the merge parses");
        for (auto& e : p.errors) printf("    %s\n", e.c_str());
        ok(t.name == "Mine" && t.base == "Classic", "the child's own fields");
        const Style& pr = t.styles["primary"];
        ok(pr.fill && pr.fill->r == 255 && pr.fontSize && *pr.fontSize == 30,
           "a style overrides one field and keeps the rest");
        const Screen* m = t.screen("main");
        const Element* multi = m ? findElement(*m, "main.multi") : nullptr;
        ok(multi && multi->text == "Online" && multi->action == "open:multiplayer",
           "an element overrides its text and keeps its action");
        ok(m && !findElement(*m, "main.quit"), "remove deletes a base element");
        const Element* panel = m ? findElement(*m, "main.buttons") : nullptr;
        ok(panel && panel->children.size() == 3 && panel->children[1].id == "main.multi" &&
           panel->children[2].id == "main.discord", "a new element goes where \"after\" says");
        const Element* title = m ? findElement(*m, "main.title") : nullptr;
        ok(title && title->y == Len::pt(120) && title->text == "OpenDoctrines", "a nudge keeps the rest");
        ok(m && findElement(*m, "main.version"), "what the child never mentions is inherited");
    }

    section("the writer round-trips");
    {
        json w = write(th);
        Theme back; Problems p;
        ok(parse(w, back, p), "written theme parses");
        ok(write(back) == w, "write(parse(write(t))) == write(t)");
        ok(!w["screens"]["main"]["elements"][0].contains("hidden") &&
           !w["screens"]["main"]["elements"][0].contains("anim"), "defaults are not written");
    }

    section("right to left");
    {
        Screen sc;
        Element col; col.id = "col"; col.tmpl = Template::Panel; col.w = Len::pt(400); col.h = Len::pt(100);
        Element full; full.id = "full"; full.tmpl = Template::Panel; full.w = Len::pct(100); full.h = Len::pct(100);
        sc.elements = {col, full};
        LayoutInput in; in.screenW = 1600; in.screenH = 900;
        const auto ltr = layout(sc, in);
        in.mirror = true;
        const auto rtl = layout(sc, in);
        ok(ltr[0].rect.x == 0 && rtl[0].rect.x == 1200, "a column on the left goes to the right");
        ok(rtl[1].rect.x == 0 && rtl[1].rect.w == 1600, "a full-width part does not move (Classic is unchanged)");
        json j = classic();
        Theme t; Problems p;
        ok(parse(j, t, p) && t.mirrorRtl, "themes mirror by default");
        j["rtl"] = "keep";
        Theme k; Problems p2;
        ok(parse(j, k, p2) && !k.mirrorRtl && write(k)["rtl"] == "keep", "\"rtl\": \"keep\" turns it off, and is written");
        j["rtl"] = "sideways";
        Theme b; Problems p3;
        parse(j, b, p3);
        ok(!p3.errors.empty(), "anything else is an error");
    }

    section("chrome");
    {
        json j = classic();
        j["chrome"] = {{"tint", "#2a4a70"}, {"tintAmount", 0.4}, {"panelOpacity", 1.7}, {"textLift", 0.4}, {"corners", 0}, {"lists", "ledger"}};
        Theme t; Problems p;
        ok(parse(j, t, p), "a theme with chrome parses");
        ok(t.chrome.tint && t.chrome.tint->b == 0x70 && t.chrome.tintAmount && near(*t.chrome.tintAmount, 0.4f),
           "its fields");
        ok(t.chrome.panelOpacity && near(*t.chrome.panelOpacity, 1.0f) && !p.warnings.empty(),
           "out of range is clamped, with a warning");
        ok(t.chrome.corners && *t.chrome.corners == 0.0f, "corners: 0 squares the game's own boxes");
        ok(t.chrome.ledgerLists && *t.chrome.ledgerLists, "lists: ledger");
        ok(!t.chrome.textScale, "a field it does not set stays unset");
        Theme back; Problems p2;
        ok(parse(write(t), back, p2) && write(back) == write(t), "and round-trips");
        Theme none; Problems p3;
        ok(parse(classic(), none, p3) && none.chrome.empty() && !write(none).contains("chrome"),
           "no chrome is written as none");
    }

    section("layout");
    {
        const Screen& m = *th.screen("main");
        LayoutInput in;
        in.screenW = 1600; in.screenH = 900; in.scale = 1.0f;
        in.measure = [](const Element& e, float, float& w, float& h) { w = 10.0f * (float)e.text.size(); h = 20; };
        auto placed = layout(m, in);
        auto at = [&](const std::string& id) -> const Placed* {
            for (auto& p : placed) if (p.el->id == id) return &p;
            return nullptr;
        };
        const Placed* title = at("main.title");
        ok(title && near(title->rect.w, 130) && near(title->rect.x, 800 - 65) && near(title->rect.y, 80),
           "anchor top: centred, measured, 80 down");
        const Placed* panel = at("main.buttons");
        ok(panel && near(panel->rect.x, 640) && near(panel->rect.y, 250), "anchor center");
        const Placed* single = at("main.single"), *multi = at("main.multi"), *quit = at("main.quit");
        // 3 x 50 + 2 x 10 = 170 of 400, centred: starts 115 into the panel.
        ok(single && near(single->rect.y, 250 + 115) && near(single->rect.x, 640), "a stack starts centred");
        ok(multi && near(multi->rect.y, single->rect.y + 60), "the gap");
        ok(quit && quit->depth == 1 && quit->parent == panel->el, "children know their panel");
        const Placed* ver = at("main.version");
        ok(ver && near(ver->rect.x + ver->rect.w, 1592) && near(ver->rect.y + ver->rect.h, 892),
           "anchor bottom-right with a negative offset");
        // Draw order: a child after its panel.
        int ip = -1, ic = -1;
        for (int i = 0; i < (int)placed.size(); ++i) {
            if (placed[i].el->id == "main.buttons") ip = i;
            if (placed[i].el->id == "main.single") ic = i;
        }
        ok(ip >= 0 && ic > ip, "a child draws after its panel");

        // UI scale multiplies points, not percentages.
        in.scale = 2.0f;
        placed = layout(m, in);
        ok(at("main.single") && near(at("main.single")->rect.h, 100), "scale multiplies points");

        // A hidden element takes no room in its stack.
        in.scale = 1.0f;
        in.shown = [](const Element& e) { return e.id != "main.multi"; };
        placed = layout(m, in);
        ok(!at("main.multi") && at("main.quit") && near(at("main.quit")->rect.y, at("main.single")->rect.y + 60),
           "a hidden element closes up");
        in.shown = nullptr;

        // Hit test: the topmost.
        placed = layout(m, in);
        const Placed* hit = hitTest(placed, 700, at("main.single")->rect.y + 5);
        ok(hit && hit->el->id == "main.single", "the button over its panel");
        const Placed* btn = hitTest(placed, 700, at("main.single")->rect.y + 5,
                                    [](const Element& e) { return e.tmpl == Template::Panel; });
        ok(btn && btn->el->id == "main.buttons", "a filter skips what is not wanted");

        // Percent, and a pivot that differs from the anchor.
        Screen s;
        Element e;
        e.id = "half"; e.tmpl = Template::Panel;
        e.w = Len::pct(50); e.h = Len::pct(10); e.anchor = Anchor::TopLeft; e.pivot = Anchor::Center;
        e.x = Len::pct(50); e.y = Len::pt(100);
        s.elements.push_back(e);
        placed = layout(s, in);
        ok(placed.size() == 1 && near(placed[0].rect.w, 800) && near(placed[0].rect.h, 90) &&
           near(placed[0].rect.x, 400) && near(placed[0].rect.y, 55), "percentages and a centre pivot");
    }

    section("animation");
    {
        ok(near(ease(Ease::Linear, 0.25f), 0.25f) && near(ease(Ease::OutCubic, 1), 1) && near(ease(Ease::InQuad, 0.5f), 0.25f),
           "easings");
        bool ends = true;
        for (int e = 0; e < 9; ++e)
            ends = ends && near(ease((Ease)e, 0), 0, 1e-4f) && near(ease((Ease)e, 1), 1, 1e-4f);
        ok(ends, "every easing starts at 0 and ends at 1");
        const Element& single = *findElement(*th.screen("main"), "main.single");
        Transform t0 = sampleEnter(single.anim.enter, 0);
        ok(near(t0.dx, 140) && near(t0.alpha, 0), "enter starts at its pose (during the delay)");
        Transform t1 = sampleEnter(single.anim.enter, 60 + 450);
        ok(near(t1.dx, 0) && near(t1.alpha, 1), "and ends at rest");
        Transform mid = sampleEnter(single.anim.enter, 60 + 225);
        ok(mid.dx > 0 && mid.dx < 140, "and is between them in the middle");
        ok(near(enterDoneMs(*th.screen("main")), 510), "input waits for the last enter to finish");
        Tween hover; hover.ms = 120; hover.pose.scale = 1.1f;
        ok(near(sampleHeld(hover, 1).scale, 1.1f) && near(sampleHeld(hover, 0).scale, 1), "hover");
        Tween idle; idle.ms = 1000; idle.pose.dy = -10; idle.loop = true; idle.yoyo = true; idle.ease = Ease::Linear;
        ok(near(sampleIdle(idle, 500).dy, -10) && near(sampleIdle(idle, 1000).dy, 0) &&
           near(sampleIdle(idle, 250).dy, -5), "an idle yoyo goes there and back");
        Transform a; a.dx = 5; a.scale = 2; a.alpha = 0.5f;
        Transform b; b.dx = 3; b.scale = 1.5f; b.alpha = 0.5f;
        a.compose(b);
        ok(near(a.dx, 8) && near(a.scale, 3) && near(a.alpha, 0.25f), "phases compose");
    }

    section("themes on disk");
    {
        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / "odmenu_test_themes";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir / "Classic.odmenu" / "screens", ec);
        fs::create_directories(dir / "Classic.odmenu" / "assets", ec);
        // Classic as a FOLDER: theme.json plus a screen file plus an asset.
        json c = classic();
        json mainScreen = c["screens"]["main"];
        c.erase("screens");
        std::ofstream(dir / "Classic.odmenu" / "theme.json") << c.dump(2);
        std::ofstream(dir / "Classic.odmenu" / "screens" / "main.json") << mainScreen.dump(2);
        std::ofstream(dir / "Classic.odmenu" / "assets" / "logo.png") << "CLASSIC";
        std::ofstream(dir / "Classic.odmenu" / "assets" / "bg.png") << "BG";

        // Classic SHIPS (dir/); the player's themes go to user/.
        const fs::path user = dir / "user";
        ThemeSet set(dir.string(), user.string());
        set.scan();
        ok(set.entries().size() == 1 && set.find("classic") && set.find("Classic")->builtIn &&
           set.find("Classic")->folder, "a folder theme is found, by name in any case");

        // A child as an ARCHIVE, overriding one asset and one text.
        ThemeFiles child;
        child.doc = {{"format", 1}, {"name", "Neo"}, {"base", "Classic"},
                     {"screens", {{"main", {{"elements", json::array({
                         {{"id", "main.title"}, {"text", "NEO"}}})}}}}}};
        child.assets["assets/logo.png"] = {'N', 'E', 'O'};
        std::string err;
        ok(writeThemeArchive((user / "Neo.odmenu").string(), child, err), "an archive is written");
        set.scan();
        ok(set.entries().size() == 2 && set.find("Neo") && !set.find("Neo")->folder && !set.find("Neo")->builtIn,
           "and found, as the player's");

        Theme t; Assets as; Problems p;
        ok(set.load("Neo", t, as, p), "the child loads through its base");
        for (auto& e : p.errors) printf("    %s\n", e.c_str());
        const Screen* m = t.screen("main");
        ok(m && findElement(*m, "main.title")->text == "NEO" && findElement(*m, "main.single"),
           "its change, and its base's elements");
        ok(t.name == "Neo" && t.base == "Classic", "the loaded theme is the child");
        ok(as.count("assets/logo.png") && as["assets/logo.png"].size() == 3 && as.count("assets/bg.png"),
           "assets layer: the child's logo, the base's background");

        // install: from anywhere, validated, renamed on a clash.
        const fs::path outside = fs::temp_directory_path() / "odmenu_test_import.odmenu";
        ok(writeThemeArchive(outside.string(), child, err), "an archive to import");
        std::string got;
        Problems ip;
        ok(set.install(outside.string(), got, ip) && got == "Neo (2)", "imported under a free name");
        ok(set.find("Neo (2)") != nullptr && fs::exists(user / "Neo (2).odmenu"), "and installed in the player's folder");
        ThemeFiles bad = child;
        bad.doc["screens"]["main"]["elements"][0]["template"] = "buton";
        bad.doc["screens"]["main"]["elements"][0]["id"] = "main.new";
        ok(writeThemeArchive(outside.string(), bad, err), "a broken one to import");
        Problems bp;
        ok(!set.install(outside.string(), got, bp) && !bp.errors.empty(), "a broken theme is refused");
        ThemeFiles orphan = child;
        orphan.doc["base"] = "Nowhere";
        ok(writeThemeArchive(outside.string(), orphan, err), "an orphan to import");
        Problems op;
        ok(!set.install(outside.string(), got, op), "a theme whose base is missing is refused");

        // create, remove.
        ok(set.create("Mine", "Neo", err) && set.find("Mine") && set.find("Mine")->folder &&
           set.find("Mine")->base == "Neo" && fs::is_directory(user / "Mine.odmenu"),
           "create makes an empty child folder, in the player's folder");
        Theme mt; Assets ma; Problems mp;
        ok(set.load("Mine", mt, ma, mp) && findElement(*mt.screen("main"), "main.title")->text == "NEO",
           "which loads as its base");
        ok(!set.remove("Classic", err), "a built-in theme cannot be deleted");
        ok(!set.remove("Neo", err) && err.find("Mine") != std::string::npos, "nor a theme another builds on");
        ok(set.remove("Mine", err) && !set.find("Mine"), "a leaf can");
        ok(set.remove("Neo", err) && !set.find("Neo"), "and then its base");

        // A cycle is refused, not followed forever.
        ThemeFiles a1 = child, a2 = child;
        a1.doc["name"] = "A"; a1.doc["base"] = "B";
        a2.doc["name"] = "B"; a2.doc["base"] = "A";
        writeThemeArchive((user / "A.odmenu").string(), a1, err);
        writeThemeArchive((user / "B.odmenu").string(), a2, err);
        set.scan();
        Theme ct; Assets ca; Problems cp;
        ok(!set.load("A", ct, ca, cp) && !cp.errors.empty() && cp.errors[0].find("circle") != std::string::npos,
           "a circle of bases is refused");

        // An archive entry that climbs out of the folder is refused on read.
        {
            mz_zip_archive z{};
            const std::string evil = (dir / "Evil.odmenu").string();
            mz_zip_writer_init_file(&z, evil.c_str(), 0);
            const std::string th = R"({"format":1,"name":"Evil"})";
            mz_zip_writer_add_mem(&z, "theme.json", th.data(), th.size(), 0);
            mz_zip_writer_add_mem(&z, "../escape.txt", "x", 1, 0);
            mz_zip_writer_finalize_archive(&z);
            mz_zip_writer_end(&z);
            ThemeFiles ef;
            ok(!readThemeFiles(evil, ef, err) && err.find("unsafe") != std::string::npos, "an escaping entry is refused");
        }
        fs::remove_all(dir, ec);
        fs::remove(outside, ec);
    }

    // THE SHIPPED THEMES, through the real parser: a typo in data/menus/
    // would otherwise load as "no theme" and fall back to the game's own
    // drawing, which looks fine and hides the break.
    if (argc > 1) {
        section("the shipped themes parse");
        namespace fs = std::filesystem;
        const std::string shipped = std::string(argv[1]) + "/menus";
        const fs::path scratch = fs::temp_directory_path() / "odmenu_test_shipped_user";
        ThemeSet set(shipped, scratch.string());
        set.scan();
        ok(set.find("Classic") != nullptr, "Classic is shipped");
        for (const std::string& pr : set.problems()) ok(false, "unreadable: " + pr);
        for (const ThemeEntry& e : set.entries()) {
            Theme t; Assets as; Problems p;
            const bool loaded = set.load(e.name, t, as, p);
            ok(loaded, "\"" + e.name + "\" loads");
            for (const auto& er : p.errors) printf("    %s\n", er.c_str());
            for (const auto& w : p.warnings) printf("    warning: %s\n", w.c_str());
            if (e.name == "New Doctrine") {
                ok(p.warnings.empty(), "\"New Doctrine\" loads without a warning");
                ok(!t.chrome.empty(), "\"New Doctrine\" has chrome");
                ok(t.screen("main") && t.screen("hud") && t.screen("settings"),
                   "\"New Doctrine\" has every screen, from Classic where it changes nothing");
                // Settings as a ledger: the categories in a column of their own,
                // in the menu and in a game, or the panel keeps its tab bar.
                for (const char* sid : {"settings", "settings_ingame"}) {
                    bool tabs = false, body = false;
                    if (const Screen* sc = t.screen(sid))
                        forEach(sc->elements, [&](const Element& el) {
                            if (el.tmpl == Template::Native && el.native == "settings_tabs") tabs = true;
                            if (el.tmpl == Template::Native && el.native == "settings_body") body = true;
                        });
                    ok(tabs && body, std::string("\"New Doctrine\" ") + sid + " has the tabs column and the body");
                }
            }
            if (e.name == "Classic")
                for (const char* sid : {"main", "singleplayer", "campaigns", "credits", "community", "pause",
                                         "settings", "settings_ingame", "multiplayer", "account", "mods",
                                         "world_browser", "file_browser", "map_browser", "country_select",
                                         "achievements", "hud", "hud_top", "map_editor", "splash", "loading"})
                    ok(t.screen(sid) != nullptr, std::string("Classic has the \"") + sid + "\" screen");
        }
        std::error_code ec;
        fs::remove_all(scratch, ec);
    }

    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
