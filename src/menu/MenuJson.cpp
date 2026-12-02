// .odmenu <-> JSON. See MenuJson.h.
#include "MenuJson.h"

#include <algorithm>
#include <set>

namespace odmenu {

using nlohmann::json;

// ─── merge ──────────────────────────────────────────────────────────────────

namespace {

json mergeList(const json& base, const json& child);

json mergeValue(const json& base, const json& child, const std::string& key) {
    if (base.is_object() && child.is_object()) return merge(base, child);
    if ((key == "elements" || key == "children") && base.is_array() && child.is_array())
        return mergeList(base, child);
    return child;
}

int indexOfId(const json& arr, const std::string& id) {
    for (size_t i = 0; i < arr.size(); ++i)
        if (arr[i].is_object() && arr[i].value("id", std::string()) == id) return (int)i;
    return -1;
}

json mergeList(const json& base, const json& child) {
    json out = base;
    for (const json& c : child) {
        if (!c.is_object()) { out.push_back(c); continue; }
        const std::string id = c.value("id", std::string());
        const int at = id.empty() ? -1 : indexOfId(out, id);
        if (c.value("remove", false)) {
            if (at >= 0) out.erase(out.begin() + at);
            continue;
        }
        if (at >= 0) {
            json m = merge(out[(size_t)at], c);
            m.erase("after"); m.erase("before");
            out[(size_t)at] = m;
            continue;
        }
        json n = c;
        const std::string after = c.value("after", std::string());
        const std::string before = c.value("before", std::string());
        n.erase("after"); n.erase("before");
        int pos = (int)out.size();
        if (!after.empty()) { const int a = indexOfId(out, after); if (a >= 0) pos = a + 1; }
        else if (!before.empty()) { const int b = indexOfId(out, before); if (b >= 0) pos = b; }
        out.insert(out.begin() + pos, n);
    }
    return out;
}

}  // namespace

json merge(const json& base, const json& child) {
    if (!base.is_object() || !child.is_object()) return child;
    json out = base;
    for (auto it = child.begin(); it != child.end(); ++it) {
        const std::string& k = it.key();
        auto bt = out.find(k);
        out[k] = bt == out.end() ? *it : mergeValue(*bt, *it, k);
    }
    return out;
}

// ─── parse ──────────────────────────────────────────────────────────────────

namespace {

struct Ctx {
    Problems& p;
    void err(const std::string& path, const std::string& m) { p.errors.push_back(path + ": " + m); }
    void warn(const std::string& path, const std::string& m) { p.warnings.push_back(path + ": " + m); }

    void unknownKeys(const json& j, const std::string& path, std::initializer_list<const char*> known) {
        for (auto it = j.begin(); it != j.end(); ++it) {
            bool k = false;
            for (const char* n : known) if (it.key() == n) { k = true; break; }
            // A newer build's field: not ours to refuse, but worth a line.
            if (!k && it.key().rfind("$", 0) != 0) warn(path, "unknown key \"" + it.key() + "\"");
        }
    }
    bool str(const json& j, const char* k, std::string& out, const std::string& path) {
        auto it = j.find(k);
        if (it == j.end()) return false;
        if (!it->is_string()) { err(path + "." + k, "expected a string"); return false; }
        out = it->get<std::string>();
        return true;
    }
    bool num(const json& j, const char* k, float& out, const std::string& path) {
        auto it = j.find(k);
        if (it == j.end()) return false;
        if (!it->is_number()) { err(path + "." + k, "expected a number"); return false; }
        out = it->get<float>();
        if (!(out == out)) { err(path + "." + k, "not a number"); return false; }
        return true;
    }
    void color(const json& j, const char* k, std::optional<Rgba>& out, const std::string& path) {
        std::string s;
        if (!str(j, k, s, path)) return;
        Rgba c;
        if (!parseColor(s, c)) { err(path + "." + k, "\"" + s + "\" is not a colour (#rrggbb or #rrggbbaa)"); return; }
        out = c;
    }
    void fnum(const json& j, const char* k, std::optional<float>& out, const std::string& path) {
        float v;
        if (num(j, k, v, path)) out = v;
    }
    void len(const json& j, const char* k, Len& out, const std::string& path) {
        auto it = j.find(k);
        if (it == j.end()) return;
        if (it->is_number()) { out = Len::pt(it->get<float>()); return; }
        if (it->is_string() && parseLen(it->get<std::string>(), out)) return;
        err(path + "." + k, "expected points, \"50%\" or \"auto\"");
    }

    void style(const json& j, Style& s, const std::string& path) {
        if (!j.is_object()) { err(path, "expected an object"); return; }
        unknownKeys(j, path, {"fill", "fillHover", "fillPress", "fillDisabled", "border", "borderHover",
                              "text", "textHover", "textDisabled", "borderWidth", "radius", "fontSize",
                              "padding", "align", "font", "shadow", "shadowOffset"});
        color(j, "fill", s.fill, path); color(j, "fillHover", s.fillHover, path);
        color(j, "fillPress", s.fillPress, path); color(j, "fillDisabled", s.fillDisabled, path);
        color(j, "border", s.border, path); color(j, "borderHover", s.borderHover, path);
        color(j, "text", s.text, path); color(j, "textHover", s.textHover, path);
        color(j, "textDisabled", s.textDisabled, path);
        fnum(j, "borderWidth", s.borderWidth, path); fnum(j, "radius", s.radius, path);
        fnum(j, "fontSize", s.fontSize, path); fnum(j, "padding", s.padding, path);
        std::string a;
        if (str(j, "align", a, path)) {
            if (a == "left" || a == "center" || a == "right") s.align = a;
            else err(path + ".align", "expected left, center or right");
        }
        std::string f;
        if (str(j, "font", f, path)) s.font = f;
        color(j, "shadow", s.shadow, path);
        fnum(j, "shadowOffset", s.shadowOffset, path);
    }

    void pose(const json& j, Pose& po, const std::string& path) {
        if (!j.is_object()) { err(path, "expected an object"); return; }
        unknownKeys(j, path, {"x", "y", "scale", "rotation", "alpha", "tint"});
        fnum(j, "x", po.dx, path); fnum(j, "y", po.dy, path);
        fnum(j, "scale", po.scale, path); fnum(j, "rotation", po.rotation, path);
        fnum(j, "alpha", po.alpha, path);
        color(j, "tint", po.tint, path);
    }

    void tween(const json& j, Tween& t, const std::string& path) {
        if (!j.is_object()) { err(path, "expected an object"); return; }
        unknownKeys(j, path, {"from", "to", "ms", "delay", "ease", "loop", "yoyo"});
        if (j.contains("from")) pose(j["from"], t.pose, path + ".from");
        if (j.contains("to")) pose(j["to"], t.pose, path + ".to");
        num(j, "ms", t.ms, path);
        num(j, "delay", t.delayMs, path);
        if (t.ms < 0 || t.delayMs < 0) err(path, "times cannot be negative");
        std::string e;
        if (str(j, "ease", e, path) && !parseEase(e, t.ease)) err(path + ".ease", "unknown easing \"" + e + "\"");
        t.loop = j.value("loop", false);
        t.yoyo = j.value("yoyo", false);
    }

    void element(const json& j, Element& e, const std::string& path, std::set<std::string>& ids) {
        if (!j.is_object()) { err(path, "expected an object"); return; }
        unknownKeys(j, path, {"id", "template", "text", "tooltip", "action", "value", "options", "image",
                              "style", "styleOverride", "anchor", "pivot", "x", "y", "w", "h", "visible",
                              "hidden", "fitText", "z", "anim", "stack", "children", "remove"});
        if (!str(j, "id", e.id, path) || e.id.empty()) err(path, "every element needs an id");
        const std::string p = path + " (" + e.id + ")";
        if (!e.id.empty() && !ids.insert(e.id).second) err(p, "the id is used twice in this screen");
        std::string t;
        if (!str(j, "template", t, p)) err(p, "no template");
        else if (!parseTemplate(t, e.tmpl, e.native)) err(p + ".template", "unknown template \"" + t + "\"");
        str(j, "text", e.text, p); str(j, "tooltip", e.tooltip, p);
        str(j, "action", e.action, p); str(j, "value", e.value, p);
        str(j, "image", e.image, p); str(j, "style", e.style, p);
        str(j, "visible", e.visible, p);
        if (j.contains("options")) {
            if (!j["options"].is_array()) err(p + ".options", "expected a list");
            else for (const json& o : j["options"]) if (o.is_string()) e.options.push_back(o.get<std::string>());
        }
        if (j.contains("styleOverride")) style(j["styleOverride"], e.styleOver, p + ".styleOverride");
        std::string a;
        if (str(j, "anchor", a, p) && !parseAnchor(a, e.anchor)) err(p + ".anchor", "unknown anchor \"" + a + "\"");
        if (str(j, "pivot", a, p)) {
            Anchor pv;
            if (parseAnchor(a, pv)) e.pivot = pv;
            else err(p + ".pivot", "unknown anchor \"" + a + "\"");
        }
        len(j, "x", e.x, p); len(j, "y", e.y, p); len(j, "w", e.w, p); len(j, "h", e.h, p);
        if (e.x.kind == Len::Auto || e.y.kind == Len::Auto) err(p, "x and y cannot be \"auto\"");
        e.hidden = j.value("hidden", false);
        e.fitText = j.value("fitText", false);
        float z = 0;
        if (num(j, "z", z, p)) e.z = (int)z;
        if (j.contains("anim")) {
            const json& an = j["anim"];
            if (!an.is_object()) err(p + ".anim", "expected an object");
            else {
                unknownKeys(an, p + ".anim", {"enter", "exit", "hover", "press", "idle"});
                if (an.contains("enter")) tween(an["enter"], e.anim.enter, p + ".anim.enter");
                if (an.contains("exit")) tween(an["exit"], e.anim.exit, p + ".anim.exit");
                if (an.contains("hover")) tween(an["hover"], e.anim.hover, p + ".anim.hover");
                if (an.contains("press")) tween(an["press"], e.anim.press, p + ".anim.press");
                if (an.contains("idle")) tween(an["idle"], e.anim.idle, p + ".anim.idle");
            }
        }
        if (j.contains("stack")) {
            const json& st = j["stack"];
            if (!st.is_object()) err(p + ".stack", "expected an object");
            else {
                unknownKeys(st, p + ".stack", {"dir", "gap", "align"});
                e.stack.on = true;
                const std::string dir = st.value("dir", std::string("v"));
                if (dir == "h" || dir == "horizontal") e.stack.horizontal = true;
                else if (dir != "v" && dir != "vertical") err(p + ".stack.dir", "expected v or h");
                num(st, "gap", e.stack.gap, p + ".stack");
                str(st, "align", e.stack.align, p + ".stack");
                if (e.stack.align != "start" && e.stack.align != "center" && e.stack.align != "end")
                    err(p + ".stack.align", "expected start, center or end");
            }
        }
        if (j.contains("children")) {
            if (!isContainer(e.tmpl)) err(p + ".children", "only a panel can hold children");
            else if (!j["children"].is_array()) err(p + ".children", "expected a list");
            else {
                int i = 0;
                for (const json& c : j["children"]) {
                    Element ce;
                    element(c, ce, p + ".children[" + std::to_string(i++) + "]", ids);
                    e.children.push_back(std::move(ce));
                }
            }
        }
        if (e.tmpl == Template::Button && e.action.empty() && e.native.empty())
            warn(p, "a button with no action does nothing");
        if (e.tmpl == Template::Dropdown && e.options.empty() && e.value.empty())
            err(p, "a dropdown needs options or a value to read them from");
        if (e.tmpl == Template::Image && e.image.empty()) err(p, "an image needs an image");
    }

    void transition(const json& j, Transition& t, const std::string& path) {
        if (!j.is_object()) { err(path, "expected an object"); return; }
        unknownKeys(j, path, {"kind", "ms", "ease"});
        str(j, "kind", t.kind, path);
        num(j, "ms", t.ms, path);
        std::string e;
        if (str(j, "ease", e, path) && !parseEase(e, t.ease)) err(path + ".ease", "unknown easing \"" + e + "\"");
    }

    void screen(const json& j, Screen& s, const std::string& path) {
        if (!j.is_object()) { err(path, "expected an object"); return; }
        unknownKeys(j, path, {"id", "background", "textScale", "duration", "transition", "elements"});
        str(j, "background", s.background, path);
        fnum(j, "textScale", s.textScale, path);
        fnum(j, "duration", s.durationMs, path);
        if (s.textScale && (*s.textScale < 0.8f || *s.textScale > 1.5f)) {
            warn(path + ".textScale", "kept between 0.8 and 1.5");
            s.textScale = std::clamp(*s.textScale, 0.8f, 1.5f);
        }
        if (j.contains("transition")) {
            const json& t = j["transition"];
            if (t.is_object()) {
                if (t.contains("in")) transition(t["in"], s.in, path + ".transition.in");
                if (t.contains("out")) transition(t["out"], s.out, path + ".transition.out");
            }
        }
        std::set<std::string> ids;
        if (j.contains("elements")) {
            if (!j["elements"].is_array()) { err(path + ".elements", "expected a list"); return; }
            int i = 0;
            for (const json& e : j["elements"]) {
                Element el;
                element(e, el, path + ".elements[" + std::to_string(i++) + "]", ids);
                s.elements.push_back(std::move(el));
            }
        }
    }
};

}  // namespace

bool parse(const json& j, Theme& out, Problems& p) {
    Ctx c{p};
    out = Theme{};
    if (!j.is_object()) { c.err("theme", "expected an object"); return false; }
    c.unknownKeys(j, "theme", {"format", "name", "author", "licence", "description", "version", "base",
                               "styles", "chrome", "rtl", "screens", "strings"});
    float f = 0;
    if (!c.num(j, "format", f, "theme")) c.err("theme", "no \"format\"");
    out.format = (int)f;
    if (out.format > kFormat)
        c.err("theme.format", "format " + std::to_string(out.format) + " is newer than this game reads (" +
                              std::to_string(kFormat) + ")");
    if (!c.str(j, "name", out.name, "theme") || out.name.empty()) c.err("theme", "no name");
    c.str(j, "author", out.author, "theme"); c.str(j, "licence", out.licence, "theme");
    c.str(j, "description", out.description, "theme"); c.str(j, "version", out.version, "theme");
    c.str(j, "base", out.base, "theme");
    if (j.contains("styles")) {
        if (!j["styles"].is_object()) c.err("theme.styles", "expected an object");
        else for (auto it = j["styles"].begin(); it != j["styles"].end(); ++it)
            c.style(*it, out.styles[it.key()], "styles." + it.key());
    }
    {
        std::string rtl;
        if (c.str(j, "rtl", rtl, "theme")) {
            if (rtl == "keep") out.mirrorRtl = false;
            else if (rtl != "mirror") c.err("theme.rtl", "\"" + rtl + "\" is not \"mirror\" or \"keep\"");
        }
    }
    if (j.contains("chrome")) {
        const json& ch = j["chrome"];
        if (!ch.is_object()) c.err("theme.chrome", "expected an object");
        else {
            c.unknownKeys(ch, "chrome", {"tint", "tintAmount", "panelOpacity", "textLift", "textScale", "corners", "lists"});
            c.color(ch, "tint", out.chrome.tint, "chrome");
            // Out of range is clamped, with a line: a theme should still load.
            auto ranged = [&](const char* k, std::optional<float>& v, float lo, float hi) {
                c.fnum(ch, k, v, "chrome");
                if (v && (*v < lo || *v > hi)) {
                    c.warn(std::string("chrome.") + k, "kept between " + std::to_string(lo).substr(0, 3) +
                                                           " and " + std::to_string(hi).substr(0, 3));
                    v = std::clamp(*v, lo, hi);
                }
            };
            ranged("tintAmount", out.chrome.tintAmount, 0.0f, 1.0f);
            ranged("panelOpacity", out.chrome.panelOpacity, 0.0f, 1.0f);
            ranged("textLift", out.chrome.textLift, 0.0f, 1.0f);
            ranged("textScale", out.chrome.textScale, 0.8f, 1.5f);
            ranged("corners", out.chrome.corners, 0.0f, 1.0f);
            std::string lists;
            if (c.str(ch, "lists", lists, "chrome")) {
                if (lists == "ledger") out.chrome.ledgerLists = true;
                else if (lists == "boxed") out.chrome.ledgerLists = false;
                else c.err("chrome.lists", "\"" + lists + "\" is not \"ledger\" or \"boxed\"");
            }
        }
    }
    if (j.contains("screens")) {
        if (!j["screens"].is_object()) c.err("theme.screens", "expected an object");
        else for (auto it = j["screens"].begin(); it != j["screens"].end(); ++it) {
            Screen s;
            s.id = it.key();
            c.screen(*it, s, "screens." + it.key());
            out.screens[s.id] = std::move(s);
        }
    }
    if (j.contains("strings") && j["strings"].is_object())
        for (auto lt = j["strings"].begin(); lt != j["strings"].end(); ++lt)
            if (lt->is_object())
                for (auto st = lt->begin(); st != lt->end(); ++st)
                    if (st->is_string()) out.strings[lt.key()][st.key()] = st->get<std::string>();
    // A named style an element asks for and nobody defines is a typo, not a
    // look: it would silently render as the defaults.
    for (const auto& [sid, s] : out.screens)
        forEach(s.elements, [&](const Element& e) {
            if (!e.style.empty() && !out.styles.count(e.style))
                c.err("screens." + sid + " (" + e.id + ")", "no style called \"" + e.style + "\"");
        });
    return p.ok();
}

// ─── write ──────────────────────────────────────────────────────────────────

namespace {

void putColor(json& j, const char* k, const std::optional<Rgba>& c) { if (c) j[k] = colorString(*c); }
void putNum(json& j, const char* k, const std::optional<float>& v) { if (v) j[k] = *v; }
json lenJson(const Len& l) { return l.kind == Len::Points ? json(l.v) : json(lenString(l)); }

json styleJson(const Style& s) {
    json j = json::object();
    putColor(j, "fill", s.fill); putColor(j, "fillHover", s.fillHover);
    putColor(j, "fillPress", s.fillPress); putColor(j, "fillDisabled", s.fillDisabled);
    putColor(j, "border", s.border); putColor(j, "borderHover", s.borderHover);
    putColor(j, "text", s.text); putColor(j, "textHover", s.textHover);
    putColor(j, "textDisabled", s.textDisabled);
    putNum(j, "borderWidth", s.borderWidth); putNum(j, "radius", s.radius);
    putNum(j, "fontSize", s.fontSize); putNum(j, "padding", s.padding);
    if (s.align) j["align"] = *s.align;
    if (s.font) j["font"] = *s.font;
    putColor(j, "shadow", s.shadow); putNum(j, "shadowOffset", s.shadowOffset);
    return j;
}

json poseJson(const Pose& p) {
    json j = json::object();
    putNum(j, "x", p.dx); putNum(j, "y", p.dy); putNum(j, "scale", p.scale);
    putNum(j, "rotation", p.rotation); putNum(j, "alpha", p.alpha);
    putColor(j, "tint", p.tint);
    return j;
}

json tweenJson(const Tween& t, const char* poseKey) {
    json j = json::object();
    json po = poseJson(t.pose);
    if (!po.empty()) j[poseKey] = po;
    if (t.ms > 0) j["ms"] = t.ms;
    if (t.delayMs > 0) j["delay"] = t.delayMs;
    if (t.ease != Ease::OutCubic) j["ease"] = easeName(t.ease);
    if (t.loop) j["loop"] = true;
    if (t.yoyo) j["yoyo"] = true;
    return j;
}

json transitionJson(const Transition& t) {
    json j = json::object();
    j["kind"] = t.kind;
    if (t.ms > 0) j["ms"] = t.ms;
    if (t.ease != Ease::OutCubic) j["ease"] = easeName(t.ease);
    return j;
}

}  // namespace

json writeElement(const Element& e) {
    json j = json::object();
    j["id"] = e.id;
    j["template"] = e.tmpl == Template::Native ? "native:" + e.native : std::string(templateName(e.tmpl));
    if (!e.text.empty()) j["text"] = e.text;
    if (!e.tooltip.empty()) j["tooltip"] = e.tooltip;
    if (!e.action.empty()) j["action"] = e.action;
    if (!e.value.empty()) j["value"] = e.value;
    if (!e.options.empty()) j["options"] = e.options;
    if (!e.image.empty()) j["image"] = e.image;
    if (!e.style.empty()) j["style"] = e.style;
    json so = styleJson(e.styleOver);
    if (!so.empty()) j["styleOverride"] = so;
    if (e.anchor != Anchor::TopLeft) j["anchor"] = anchorName(e.anchor);
    if (e.pivot) j["pivot"] = anchorName(*e.pivot);
    if (!(e.x == Len::pt(0))) j["x"] = lenJson(e.x);
    if (!(e.y == Len::pt(0))) j["y"] = lenJson(e.y);
    if (!(e.w == Len::autoLen())) j["w"] = lenJson(e.w);
    if (!(e.h == Len::autoLen())) j["h"] = lenJson(e.h);
    if (!e.visible.empty()) j["visible"] = e.visible;
    if (e.hidden) j["hidden"] = true;
    if (e.fitText) j["fitText"] = true;
    if (e.z != 0) j["z"] = e.z;
    json an = json::object();
    if (e.anim.enter.set()) an["enter"] = tweenJson(e.anim.enter, "from");
    if (e.anim.exit.set()) an["exit"] = tweenJson(e.anim.exit, "to");
    if (e.anim.hover.set()) an["hover"] = tweenJson(e.anim.hover, "to");
    if (e.anim.press.set()) an["press"] = tweenJson(e.anim.press, "to");
    if (e.anim.idle.set()) an["idle"] = tweenJson(e.anim.idle, "to");
    if (!an.empty()) j["anim"] = an;
    if (e.stack.on) {
        json st = json::object();
        st["dir"] = e.stack.horizontal ? "h" : "v";
        if (e.stack.gap != 0) st["gap"] = e.stack.gap;
        if (e.stack.align != "center") st["align"] = e.stack.align;
        j["stack"] = st;
    }
    if (!e.children.empty()) {
        json ch = json::array();
        for (const Element& c : e.children) ch.push_back(writeElement(c));
        j["children"] = ch;
    }
    return j;
}

json writeScreen(const Screen& s) {
    json j = json::object();
    if (!s.background.empty()) j["background"] = s.background;
    if (s.textScale) j["textScale"] = *s.textScale;
    if (s.durationMs) j["duration"] = *s.durationMs;
    if (s.in.ms > 0 || s.out.ms > 0) {
        j["transition"]["in"] = transitionJson(s.in);
        j["transition"]["out"] = transitionJson(s.out);
    }
    json els = json::array();
    for (const Element& e : s.elements) els.push_back(writeElement(e));
    j["elements"] = els;
    return j;
}

json write(const Theme& t) {
    json j = json::object();
    j["format"] = t.format;
    j["name"] = t.name;
    if (!t.author.empty()) j["author"] = t.author;
    if (!t.licence.empty()) j["licence"] = t.licence;
    if (!t.description.empty()) j["description"] = t.description;
    if (!t.version.empty()) j["version"] = t.version;
    if (!t.base.empty()) j["base"] = t.base;
    if (!t.styles.empty()) {
        json st = json::object();
        for (const auto& [k, s] : t.styles) st[k] = styleJson(s);
        j["styles"] = st;
    }
    if (!t.mirrorRtl) j["rtl"] = "keep";
    if (!t.chrome.empty()) {
        json ch = json::object();
        if (t.chrome.tint) ch["tint"] = colorString(*t.chrome.tint);
        if (t.chrome.tintAmount) ch["tintAmount"] = *t.chrome.tintAmount;
        if (t.chrome.panelOpacity) ch["panelOpacity"] = *t.chrome.panelOpacity;
        if (t.chrome.textLift) ch["textLift"] = *t.chrome.textLift;
        if (t.chrome.textScale) ch["textScale"] = *t.chrome.textScale;
        if (t.chrome.corners) ch["corners"] = *t.chrome.corners;
        if (t.chrome.ledgerLists) ch["lists"] = *t.chrome.ledgerLists ? "ledger" : "boxed";
        j["chrome"] = ch;
    }
    if (!t.screens.empty()) {
        json sc = json::object();
        for (const auto& [k, s] : t.screens) sc[k] = writeScreen(s);
        j["screens"] = sc;
    }
    if (!t.strings.empty()) j["strings"] = t.strings;
    return j;
}

}  // namespace odmenu
