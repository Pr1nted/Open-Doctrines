// The small parsers and helpers of the .odmenu model. See MenuModel.h.
#include "MenuModel.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace odmenu {

namespace {
int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
}  // namespace

bool parseColor(const std::string& s, Rgba& out) {
    if (s.rfind("accent", 0) == 0) {
        out = Rgba{};
        out.accent = 1;
        if (s.size() == 6) return true;
        if (s.size() != 8 || hexDigit(s[6]) < 0 || hexDigit(s[7]) < 0) return false;
        out.a = (uint8_t)(hexDigit(s[6]) * 16 + hexDigit(s[7]));
        return true;
    }
    if (s.size() < 4 || s[0] != '#') return false;
    std::vector<int> d;
    for (size_t i = 1; i < s.size(); ++i) {
        const int v = hexDigit(s[i]);
        if (v < 0) return false;
        d.push_back(v);
    }
    if (d.size() == 3) {
        out = {(uint8_t)(d[0] * 17), (uint8_t)(d[1] * 17), (uint8_t)(d[2] * 17), 255};
        return true;
    }
    if (d.size() == 6 || d.size() == 8) {
        out.r = (uint8_t)(d[0] * 16 + d[1]);
        out.g = (uint8_t)(d[2] * 16 + d[3]);
        out.b = (uint8_t)(d[4] * 16 + d[5]);
        out.a = d.size() == 8 ? (uint8_t)(d[6] * 16 + d[7]) : 255;
        return true;
    }
    return false;
}

std::string colorString(const Rgba& c) {
    char buf[12];
    if (c.accent) {
        if (c.a == 255) return "accent";
        std::snprintf(buf, sizeof buf, "accent%02x", c.a);
        return buf;
    }
    if (c.a == 255) std::snprintf(buf, sizeof buf, "#%02x%02x%02x", c.r, c.g, c.b);
    else            std::snprintf(buf, sizeof buf, "#%02x%02x%02x%02x", c.r, c.g, c.b, c.a);
    return buf;
}

bool parseLen(const std::string& in, Len& out) {
    const std::string s = lower(in);
    if (s == "auto") { out = Len::autoLen(); return true; }
    if (s.empty()) return false;
    const bool pct = s.back() == '%';
    const std::string num = pct ? s.substr(0, s.size() - 1) : s;
    if (num.empty()) return false;
    char* end = nullptr;
    const float v = std::strtof(num.c_str(), &end);
    if (!end || *end != '\0' || !(v == v)) return false;
    out = pct ? Len::pct(v) : Len::pt(v);
    return true;
}

std::string lenString(const Len& l) {
    if (l.kind == Len::Auto) return "auto";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g%s", l.v, l.kind == Len::Percent ? "%" : "");
    return buf;
}

namespace {
const char* kAnchors[] = {"top-left", "top", "top-right", "left", "center", "right",
                          "bottom-left", "bottom", "bottom-right"};
const char* kEases[] = {"linear", "in-quad", "out-quad", "in-out-quad", "in-cubic", "out-cubic",
                        "in-out-cubic", "out-back", "spring"};
const char* kTemplates[] = {"button", "toggle", "slider", "dropdown", "label", "image", "panel",
                            "display", "spacer", "native"};
}  // namespace

bool parseAnchor(const std::string& in, Anchor& out) {
    const std::string s = lower(in);
    for (int i = 0; i < 9; ++i)
        if (s == kAnchors[i]) { out = (Anchor)i; return true; }
    if (s == "centre" || s == "middle") { out = Anchor::Center; return true; }
    return false;
}
const char* anchorName(Anchor a) { return kAnchors[(int)a]; }

bool parseEase(const std::string& in, Ease& out) {
    const std::string s = lower(in);
    for (int i = 0; i < 9; ++i)
        if (s == kEases[i]) { out = (Ease)i; return true; }
    return false;
}
const char* easeName(Ease e) { return kEases[(int)e]; }

bool parseTemplate(const std::string& in, Template& out, std::string& nativeName) {
    const std::string s = lower(in);
    if (s.rfind("native:", 0) == 0 && s.size() > 7) {
        out = Template::Native;
        nativeName = s.substr(7);
        return true;
    }
    for (int i = 0; i < 9; ++i)   // "native" alone names no widget, so it is not accepted bare
        if (s == kTemplates[i]) { out = (Template)i; nativeName.clear(); return true; }
    return false;
}
const char* templateName(Template t) { return kTemplates[(int)t]; }

void Style::overlay(const Style& o) {
#define OD_OVER(f) if (o.f) f = o.f
    OD_OVER(fill); OD_OVER(fillHover); OD_OVER(fillPress); OD_OVER(fillDisabled);
    OD_OVER(border); OD_OVER(borderHover);
    OD_OVER(text); OD_OVER(textHover); OD_OVER(textDisabled);
    OD_OVER(borderWidth); OD_OVER(radius); OD_OVER(fontSize); OD_OVER(padding);
    OD_OVER(align); OD_OVER(font); OD_OVER(shadow); OD_OVER(shadowOffset);
#undef OD_OVER
}

const Element* findElement(const Screen& s, const std::string& id) {
    const Element* hit = nullptr;
    forEach(s.elements, [&](const Element& e) { if (!hit && e.id == id) hit = &e; });
    return hit;
}
Element* findElement(Screen& s, const std::string& id) {
    Element* hit = nullptr;
    forEach(s.elements, [&](Element& e) { if (!hit && e.id == id) hit = &e; });
    return hit;
}

Style resolveStyle(const Theme& t, const Element& e) {
    // THE DEFAULTS ARE CLASSIC'S BUTTON: the dark face and pale outline the
    // menus have always drawn. A theme that names no style for an element
    // gets something legible rather than invisible text on nothing.
    Style s;
    s.fill = Rgba{30, 32, 42, 220};
    s.fillHover = Rgba{48, 52, 68, 235};
    s.fillPress = Rgba{60, 66, 88, 240};
    s.fillDisabled = Rgba{26, 26, 32, 200};
    s.border = Rgba{90, 95, 110, 190};
    s.borderHover = Rgba{150, 160, 190, 230};
    s.text = Rgba{235, 235, 240, 255};
    s.textHover = Rgba{255, 255, 255, 255};
    s.textDisabled = Rgba{120, 120, 130, 255};
    s.borderWidth = 1.0f;
    s.radius = 0.2f;
    s.fontSize = 20.0f;
    s.padding = 10.0f;
    s.align = std::string("center");
    s.font = std::string();
    s.shadow = Rgba{0, 0, 0, 0};
    s.shadowOffset = 0.0f;
    if (!e.style.empty()) {
        auto it = t.styles.find(e.style);
        if (it != t.styles.end()) s.overlay(it->second);
    }
    s.overlay(e.styleOver);
    return s;
}

}  // namespace odmenu
