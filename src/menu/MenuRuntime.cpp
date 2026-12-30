// .odmenu at run time. See MenuRuntime.h.
#include "MenuRuntime.h"

#include "../i18n/Text.h"
#include "rlgl.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace odmenu {

namespace {


Color withAlpha(Color c, float a) {
    c.a = (unsigned char)std::clamp((float)c.a * a, 0.0f, 255.0f);
    return c;
}

Color lerp(Color a, Color b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return Color{(unsigned char)(a.r + (b.r - a.r) * t), (unsigned char)(a.g + (b.g - a.g) * t),
                 (unsigned char)(a.b + (b.b - a.b) * t), (unsigned char)(a.a + (b.a - a.a) * t)};
}

Rectangle toRect(const Rect& r) { return Rectangle{r.x, r.y, r.w, r.h}; }

}  // namespace

Color Runtime::color(const std::optional<Rgba>& c, Color fallback) const {
    if (!c) return fallback;
    if (c->accent) {
        Color a = hooks.accent ? hooks.accent() : Color{212, 175, 55, 255};
        a.a = c->a;
        return a;
    }
    return Color{c->r, c->g, c->b, c->a};
}

// ─── theme and screens ──────────────────────────────────────────────────────

void Runtime::unloadTextures() {
    for (auto& [k, t] : m_textures) if (t.id) UnloadTexture(t);
    m_textures.clear();
}

void Runtime::setTheme(Theme t, Assets a) {
    unloadTextures();
    m_theme = std::move(t);
    m_assets = std::move(a);
    m_layers.clear();   // every layer lays out again against the new theme
    if (!m_screen.empty() && !m_theme.screen(m_screen)) m_screen.clear();
}

void Runtime::enter(const std::string& screenId) {
    m_screen = screenId;
    m_layers[screenId] = Layer{};   // a fresh entrance: animations from the start
}

bool Runtime::frameLayer(const std::string& id, float dt, Vector2 mouse, bool pressed, bool down, bool released) {
    if (!m_theme.screen(id)) return false;
    const std::string keep = m_screen;
    m_screen = id;              // m_layers[id] is created on first use, at rest
    update(dt, mouse, pressed, down, released);
    draw();
    m_screen = keep;
    return true;
}

void Runtime::leave(std::function<void()> then) {
    const Screen* s = screen();
    if (!s || !motion() || exitDoneMs(*s) <= 0) {
        if (then) then();
        return;
    }
    L().leaving = true;
    L().leaveMs = 0;
    L().then = std::move(then);
}

bool Runtime::shown(const Element& e) const {
    if (e.hidden) return false;
    if (e.visible.empty() || !hooks.condition) return true;
    return hooks.condition(e.visible);
}

std::string Runtime::textOf(const Element& e) const {
    if (e.text.empty()) return {};
    // The theme's own strings first, then the game's: a theme that adds a
    // button can ship its own translations without touching the game's files.
    std::string s = e.text;
    bool own = false;
    if (hooks.language) {
        auto lt = m_theme.strings.find(hooks.language());
        if (lt != m_theme.strings.end()) {
            auto st = lt->second.find(e.text);
            if (st != lt->second.end() && !st->second.empty()) { s = st->second; own = true; }
        }
    }
    if (!own && hooks.translate) s = hooks.translate(e.text);
    // {key} -> the game's live value. An unknown key is left showing, so a
    // theme author sees the typo rather than a blank.
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '{') {
            const size_t close = s.find('}', i + 1);
            if (close != std::string::npos && close - i < 64) {
                const std::string key = s.substr(i + 1, close - i - 1);
                std::string v;
                if (hooks.display && hooks.display(key, v)) {
                    out += v;
                    i = close + 1;
                    continue;
                }
            }
        }
        out += s[i++];
    }
    return out;
}

void Runtime::measure(const Element& e, float maxW, float& w, float& h) const {
    const Style st = resolveStyle(m_theme, e);
    const float scale = hooks.uiScale ? hooks.uiScale() : 1.0f;
    const float pad = *st.padding * scale;
    const int fs = (int)std::lround(*st.fontSize * scale);
    switch (e.tmpl) {
        case Template::Image: {
            auto it = m_textures.find(e.image);
            if (it != m_textures.end()) { w = it->second.width * scale; h = it->second.height * scale; }
            else { w = h = 64 * scale; }
            return;
        }
        case Template::Toggle:
            w = (float)MeasureText(textOf(e).c_str(), fs) + fs * 1.6f + pad * 2;
            h = fs + pad * 2;
            return;
        case Template::Slider:
        case Template::Dropdown:
            w = std::min(maxW, 300.0f * scale);
            h = fs + pad * 2;
            return;
        case Template::Spacer:
        case Template::Panel:
        case Template::Native:
            w = h = 0;
            return;
        default: {
            const std::string t = textOf(e);
            int lines = 1, widest = 0;
            size_t start = 0;
            for (size_t i = 0; i <= t.size(); ++i)
                if (i == t.size() || t[i] == '\n') {
                    widest = std::max(widest, MeasureText(t.substr(start, i - start).c_str(), fs));
                    start = i + 1;
                    if (i < t.size()) ++lines;
                }
            w = std::min(maxW, (float)widest + pad * 2);
            h = (float)(lines * fs + (lines - 1) * fs / 4) + pad * 2;
        }
    }
}

void Runtime::relayout() {
    const Screen* s = screen();
    L().placed.clear();
    if (!s) return;
    LayoutInput in;
    const Vector2 sz = hooks.screenSize ? hooks.screenSize()
                                        : Vector2{(float)GetScreenWidth(), (float)GetScreenHeight()};
    in.screenW = sz.x;
    in.screenH = sz.y;
    in.scale = hooks.uiScale ? hooks.uiScale() : 1.0f;
    in.measure = [this](const Element& e, float maxW, float& w, float& h) { measure(e, maxW, w, h); };
    in.shown = [this](const Element& e) { return shown(e); };
    in.mirror = mirrored();
    L().placed = layout(*s, in);
    L().lastW = in.screenW; L().lastH = in.screenH; L().lastScale = in.scale;
}

// ─── animation ──────────────────────────────────────────────────────────────

Transform Runtime::transformOf(const Element& e) const {
    Transform t;
    if (!motion()) return t;
    t.compose(sampleEnter(e.anim.enter, L().ms));
    auto it = L().state.find(e.id);
    if (it != L().state.end()) {
        t.compose(sampleHeld(e.anim.hover, it->second.hover));
        t.compose(sampleHeld(e.anim.press, it->second.press));
    }
    t.compose(sampleIdle(e.anim.idle, L().ms));
    if (L().leaving) t.compose(sampleExit(e.anim.exit, L().leaveMs));
    if (mirrored()) { t.dx = -t.dx; t.rotation = -t.rotation; }   // a slide from the left comes from the right
    return t;
}

// ─── a frame ────────────────────────────────────────────────────────────────

bool Runtime::update(float dt, Vector2 mouse, bool pressed, bool down, bool released) {
    const Screen* s = screen();
    if (!s) return false;
    const float ms = dt * 1000.0f;
    L().ms += ms;
    if (L().leaving) {
        L().leaveMs += ms;
        if (L().leaveMs >= exitDoneMs(*s)) {
            L().leaving = false;
            auto then = std::move(L().then);
            L().then = nullptr;
            if (then) then();
            return true;
        }
    }
    // Every frame: a display's text, a condition or the window can change any
    // frame, and a screen is tens of elements -- layout is cheap.
    relayout();

    // INPUT WAITS FOR THE ENTRANCE, and for nothing while leaving.
    L().inputLive = !L().leaving && (!motion() || L().ms >= enterDoneMs(*s));

    // An open dropdown's list sits on top of everything and takes the click.
    bool overAny = false;
    if (!L().openDropdown.empty()) {
        for (const Placed& p : L().placed) {
            if (p.el->id != L().openDropdown) continue;
            const std::vector<std::string> opts =
                !p.el->options.empty() ? p.el->options
                : hooks.choices ? hooks.choices(p.el->value) : std::vector<std::string>{};
            const float rowH = p.rect.h;
            const Rect list{p.rect.x, p.rect.y + p.rect.h, p.rect.w, rowH * (float)opts.size()};
            if (released && L().inputLive) {
                if (list.contains(mouse.x, mouse.y)) {
                    const int i = (int)((mouse.y - list.y) / rowH);
                    if (hooks.setChoice) hooks.setChoice(p.el->value, i);
                    if (!p.el->action.empty() && hooks.runAction) hooks.runAction(p.el->action);
                }
                L().openDropdown.clear();
                return true;
            }
            if (list.contains(mouse.x, mouse.y)) overAny = true;
        }
    }

    const Placed* hot = hitTest(L().placed, mouse.x, mouse.y, [](const Element& e) {
        return e.tmpl == Template::Button || e.tmpl == Template::Toggle || e.tmpl == Template::Slider ||
               e.tmpl == Template::Dropdown || e.tmpl == Template::Native ||
               (e.tmpl == Template::Display && !e.action.empty()) ||
               (e.tmpl == Template::Image && !e.action.empty());
    });
    if (hot) overAny = true;

    // Hover and press ease in and out at the rate their tween asks for.
    for (const Placed& p : L().placed) {
        State& st = L().state[p.el->id];
        const bool isHot = L().inputLive && hot && hot->el == p.el;
        const float hs = p.el->anim.hover.ms > 0 ? ms / p.el->anim.hover.ms : 1.0f;
        const float ps = p.el->anim.press.ms > 0 ? ms / p.el->anim.press.ms : 1.0f;
        st.hover = std::clamp(st.hover + (isHot ? hs : -hs), 0.0f, 1.0f);
        const bool held = isHot && down && L().pressedId == p.el->id;
        st.press = std::clamp(st.press + (held ? ps : -ps), 0.0f, 1.0f);
    }

    if (!L().inputLive) return overAny;

    // A slider being dragged keeps the pointer until release.
    if (!L().dragSlider.empty()) {
        for (const Placed& p : L().placed)
            if (p.el->id == L().dragSlider && hooks.setFloat) {
                const float v = std::clamp((mouse.x - p.rect.x) / std::max(1.0f, p.rect.w), 0.0f, 1.0f);
                hooks.setFloat(p.el->value, v);
            }
        if (!down) L().dragSlider.clear();
        return true;
    }

    if (pressed && hot) {
        L().pressedId = hot->el->id;
        if (hot->el->tmpl == Template::Slider) L().dragSlider = hot->el->id;
    }
    if (released) {
        const bool same = hot && hot->el->id == L().pressedId;
        L().pressedId.clear();
        if (same) {
            const Element& e = *hot->el;
            switch (e.tmpl) {
                case Template::Toggle:
                    if (hooks.getBool && hooks.setBool) hooks.setBool(e.value, !hooks.getBool(e.value));
                    if (!e.action.empty() && hooks.runAction) hooks.runAction(e.action);
                    break;
                case Template::Dropdown:
                    L().openDropdown = e.id;
                    break;
                case Template::Native:
                case Template::Slider:
                    break;   // their own input
                default:
                    if (!e.action.empty() && hooks.runAction &&
                        (!hooks.actionEnabled || hooks.actionEnabled(e.action)))
                        hooks.runAction(e.action);
            }
        }
    }
    return overAny;
}

Texture2D* Runtime::texture(const std::string& asset) {
    auto it = m_textures.find(asset);
    if (it != m_textures.end()) return it->second.id ? &it->second : nullptr;
    Texture2D t{};
    auto a = m_assets.find(asset);
    if (a == m_assets.end()) a = m_assets.find("assets/" + asset);
    if (a != m_assets.end()) {
        const size_t dot = asset.rfind('.');
        const std::string ext = dot == std::string::npos ? ".png" : asset.substr(dot);
        Image img = LoadImageFromMemory(ext.c_str(), a->second.data(), (int)a->second.size());
        if (img.data) {
            t = LoadTextureFromImage(img);
            UnloadImage(img);
            SetTextureFilter(t, TEXTURE_FILTER_BILINEAR);
        }
    }
    m_textures[asset] = t;
    return t.id ? &m_textures[asset] : nullptr;
}

void Runtime::drawText(const std::string& s, Rectangle r, const Style& st, Color c, bool fit) const {
    if (s.empty()) return;
    const float scale = hooks.uiScale ? hooks.uiScale() : 1.0f;
    int fs = (int)std::lround(*st.fontSize * scale);
    const float pad = *st.padding * scale;
    // FIT-TEXT: shrink until the widest line fits, as the menus always have,
    // because a label sized for English must also hold Ukrainian.
    auto widest = [&](int size) {
        int w = 0;
        size_t start = 0;
        for (size_t i = 0; i <= s.size(); ++i)
            if (i == s.size() || s[i] == '\n') {
                w = std::max(w, MeasureText(s.substr(start, i - start).c_str(), size));
                start = i + 1;
            }
        return w;
    };
    if (fit) while (fs > 10 && (float)widest(fs) > r.width - pad * 2) fs -= 1;
    int lines = 1;
    for (char ch : s) if (ch == '\n') ++lines;
    const float lineH = fs + fs / 4.0f;
    float y = r.y + (r.height - (lines * fs + (lines - 1) * fs / 4.0f)) / 2.0f;
    std::string al = *st.align;
    if (mirrored()) al = al == "left" ? "right" : al == "right" ? "left" : al;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i != s.size() && s[i] != '\n') continue;
        const std::string line = s.substr(start, i - start);
        const int w = MeasureText(line.c_str(), fs);
        float x = al == "left" ? r.x + pad : al == "right" ? r.x + r.width - pad - w : r.x + (r.width - w) / 2.0f;
        if (st.shadow && st.shadow->a > 0 && *st.shadowOffset != 0) {
            const float o = *st.shadowOffset * scale;
            DrawText(line.c_str(), (int)(x + o), (int)(y + o), fs, withAlpha(color(st.shadow, BLANK), c.a / 255.0f));
        }
        DrawText(line.c_str(), (int)x, (int)y, fs, c);
        y += lineH;
        start = i + 1;
    }
}

void Runtime::drawElement(const Placed& p) {
    const Element& e = *p.el;
    if (hooks.offerTarget) hooks.offerTarget(e.id, toRect(p.rect));
    const Transform t = transformOf(e);
    float alpha = t.alpha;
    // A screen's own transition, on top of each element's.
    const Screen* s = screen();
    float sdx = 0, sdy = 0;
    if (s && motion()) {
        if (s->in.ms > 0 && s->in.kind != "none") {
            const float k = ease(s->in.ease, std::clamp(L().ms / s->in.ms, 0.0f, 1.0f));
            if (s->in.kind == "fade") alpha *= k;
            else if (s->in.kind == "slide-left") sdx += (1 - k) * 80.0f;
            else if (s->in.kind == "slide-right") sdx -= (1 - k) * 80.0f;
            else if (s->in.kind == "slide-up") sdy += (1 - k) * 60.0f;
            else if (s->in.kind == "slide-down") sdy -= (1 - k) * 60.0f;
        }
        if (L().leaving && s->out.ms > 0 && s->out.kind != "none") {
            const float k = ease(s->out.ease, std::clamp(L().leaveMs / s->out.ms, 0.0f, 1.0f));
            if (s->out.kind == "fade") alpha *= 1 - k;
            else if (s->out.kind == "slide-left") sdx -= k * 80.0f;
            else if (s->out.kind == "slide-right") sdx += k * 80.0f;
            else if (s->out.kind == "slide-up") sdy -= k * 60.0f;
            else if (s->out.kind == "slide-down") sdy += k * 60.0f;
        }
    }
    if (alpha <= 0.002f) return;

    const float scale = hooks.uiScale ? hooks.uiScale() : 1.0f;
    Rectangle r = toRect(p.rect);
    const float cx = r.x + r.width / 2 + (t.dx + sdx) * scale, cy = r.y + r.height / 2 + (t.dy + sdy) * scale;
    const bool xf = t.scale != 1.0f || t.rotation != 0.0f;
    if (xf) {
        rlPushMatrix();
        rlTranslatef(cx, cy, 0);
        rlRotatef(t.rotation, 0, 0, 1);
        rlScalef(t.scale, t.scale, 1);
        rlTranslatef(-cx, -cy, 0);
    }
    r.x += (t.dx + sdx) * scale;
    r.y += (t.dy + sdy) * scale;

    const Style st = resolveStyle(m_theme, e);
    const State& state = L().state[e.id];
    const bool enabled = e.action.empty() || !hooks.actionEnabled || hooks.actionEnabled(e.action);
    Color fill = color(st.fill, BLANK);
    if (!enabled) fill = color(st.fillDisabled, fill);
    else {
        fill = lerp(fill, color(st.fillHover, fill), state.hover);
        fill = lerp(fill, color(st.fillPress, fill), state.press);
    }
    Color border = lerp(color(st.border, BLANK), color(st.borderHover, color(st.border, BLANK)),
                        enabled ? state.hover : 0.0f);
    Color text = !enabled ? color(st.textDisabled, GRAY)
                          : lerp(color(st.text, WHITE), color(st.textHover, color(st.text, WHITE)), state.hover);
    if (t.tint) {
        const Color tc = color(t.tint, WHITE);
        fill = lerp(fill, Color{tc.r, tc.g, tc.b, fill.a}, 0.5f);
        text = lerp(text, Color{tc.r, tc.g, tc.b, text.a}, 0.5f);
    }
    fill = withAlpha(fill, alpha);
    border = withAlpha(border, alpha);
    text = withAlpha(text, alpha);
    const float radius = *st.radius;
    const float bw = *st.borderWidth * scale;

    auto box = [&](Rectangle b, Color f, Color o) {
        if (st.shadow && st.shadow->a > 0 && *st.shadowOffset != 0) {
            const float off = *st.shadowOffset * scale;
            DrawRectangleRounded({b.x + off, b.y + off, b.width, b.height}, radius, 6,
                                 withAlpha(color(st.shadow, BLANK), alpha));
        }
        if (f.a > 0) DrawRectangleRounded(b, radius, 6, f);
        if (o.a > 0 && bw > 0) DrawRectangleRoundedLinesEx(b, radius, 6, bw, o);
        if (f.a > 150 && hooks.solid && (e.tmpl == Template::Panel || e.tmpl == Template::Button))
            hooks.solid(e.id, b);
    };

    const int fs = (int)std::lround(*st.fontSize * scale);
    switch (e.tmpl) {
        case Template::Spacer:
            break;
        case Template::Panel:
            box(r, fill, border);
            break;
        case Template::Button:
            box(r, fill, border);
            // A button always fits its text: it is sized for English and
            // must hold every language (the menus have always done this).
            drawText(textOf(e), r, st, text, true);
            break;
        case Template::Label:
        case Template::Display:
            if (!e.action.empty()) box(r, fill, border);
            drawText(textOf(e), r, st, text, e.fitText);
            break;
        case Template::Image: {
            if (Texture2D* tex = texture(e.image)) {
                DrawTexturePro(*tex, {0, 0, (float)tex->width, (float)tex->height}, r, {0, 0}, 0,
                               withAlpha(t.tint ? color(t.tint, WHITE) : WHITE, alpha));
            } else {
                // A missing picture is shown as missing, so the author sees it.
                DrawRectangleLinesEx(r, 1, withAlpha(MAGENTA, alpha));
            }
            break;
        }
        case Template::Toggle: {
            const bool on = hooks.getBool && hooks.getBool(e.value);
            const float b = fs * 1.1f;
            const Rectangle cb{r.x + *st.padding * scale, r.y + (r.height - b) / 2, b, b};
            box(cb, fill, border);
            if (on) {
                const float in = b * 0.25f;
                DrawRectangleRounded({cb.x + in, cb.y + in, b - in * 2, b - in * 2}, radius, 6, text);
            }
            Style ls = st;
            ls.align = std::string("left");
            drawText(textOf(e), {cb.x + b, r.y, r.width - b - *st.padding * scale, r.height}, ls, text, e.fitText);
            break;
        }
        case Template::Slider: {
            const float v = hooks.getFloat ? std::clamp(hooks.getFloat(e.value), 0.0f, 1.0f) : 0.0f;
            const float th = std::max(3.0f, r.height * 0.18f);
            const Rectangle track{r.x, r.y + (r.height - th) / 2, r.width, th};
            DrawRectangleRounded(track, 1.0f, 6, border);
            DrawRectangleRounded({track.x, track.y, track.width * v, th}, 1.0f, 6, text);
            const float knob = r.height * 0.42f;
            DrawCircleV({r.x + r.width * v, r.y + r.height / 2}, knob, fill);
            DrawCircleLinesV({r.x + r.width * v, r.y + r.height / 2}, knob, border);
            break;
        }
        case Template::Dropdown: {
            box(r, fill, border);
            const std::vector<std::string> opts =
                !e.options.empty() ? e.options : hooks.choices ? hooks.choices(e.value) : std::vector<std::string>{};
            const int i = hooks.getChoice ? hooks.getChoice(e.value) : 0;
            std::string label = (i >= 0 && i < (int)opts.size()) ? opts[(size_t)i] : textOf(e);
            if (hooks.translate) label = hooks.translate(label);
            Style ls = st;
            ls.align = std::string("left");
            drawText(label + "  v", r, ls, text, true);
            break;
        }
        case Template::Native:
            if (hooks.native) hooks.native(e.native, r, e, L().inputLive);
            break;
    }
    if (xf) rlPopMatrix();
}

void Runtime::draw() {
    const Screen* s = screen();
    if (!s) return;
    // The background, under everything.
    const Vector2 sz = hooks.screenSize ? hooks.screenSize()
                                        : Vector2{(float)GetScreenWidth(), (float)GetScreenHeight()};
    const Rectangle full{0, 0, sz.x, sz.y};
    if (!s->background.empty()) {
        Rgba c;
        if (s->background.rfind("native:", 0) == 0) {
            Element bg;
            bg.id = s->id + ".background";
            bg.tmpl = Template::Native;
            bg.native = s->background.substr(7);
            if (hooks.native) hooks.native(bg.native, full, bg, false);
        } else if (parseColor(s->background, c)) {
            DrawRectangleRec(full, Color{c.r, c.g, c.b, c.a});
        } else if (Texture2D* tex = texture(s->background)) {
            DrawTexturePro(*tex, {0, 0, (float)tex->width, (float)tex->height}, full, {0, 0}, 0, WHITE);
        }
    }
    for (const Placed& p : L().placed) drawElement(p);

    // An open dropdown's list, last, so it is over everything.
    for (const Placed& p : L().placed) {
        if (p.el->id != L().openDropdown) continue;
        const Style st = resolveStyle(m_theme, *p.el);
        const std::vector<std::string> opts =
            !p.el->options.empty() ? p.el->options : hooks.choices ? hooks.choices(p.el->value) : std::vector<std::string>{};
        const Vector2 mouse = hooks.mouse ? hooks.mouse() : GetMousePosition();
        Style ls = st;
        ls.align = std::string("left");
        for (size_t i = 0; i < opts.size(); ++i) {
            const Rectangle row{p.rect.x, p.rect.y + p.rect.h * (float)(i + 1), p.rect.w, p.rect.h};
            const bool hov = CheckCollisionPointRec(mouse, row);
            DrawRectangleRec(row, color(hov ? st.fillHover : st.fill, DARKGRAY));
            DrawRectangleLinesEx(row, 1, color(st.border, GRAY));
            drawText(hooks.translate ? hooks.translate(opts[i]) : opts[i], row, ls, color(st.text, WHITE), true);
        }
    }
}

}  // namespace odmenu
