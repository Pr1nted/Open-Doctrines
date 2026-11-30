// .odmenu layout. See MenuLayout.h for the rules.
#include "MenuLayout.h"

#include <algorithm>

namespace odmenu {

namespace {

struct Ctx {
    const LayoutInput& in;
    std::vector<Placed>& out;

    bool shown(const Element& e) const { return in.shown ? in.shown(e) : !e.hidden; }

    float resolve(const Len& l, float parent, bool isW, const Element& e, float maxW) const {
        switch (l.kind) {
            case Len::Points:  return l.v * in.scale;
            case Len::Percent: return parent * l.v / 100.0f;
            case Len::Auto: {
                float w = 0, h = 0;
                if (in.measure) in.measure(e, maxW, w, h);
                return isW ? w : h;
            }
        }
        return 0.0f;
    }

    float offset(const Len& l, float parent) const {
        return l.kind == Len::Percent ? parent * l.v / 100.0f : l.v * in.scale;
    }

    void size(const Element& e, const Rect& parent, float& w, float& h) const {
        w = std::max(0.0f, resolve(e.w, parent.w, true, e, parent.w));
        h = std::max(0.0f, resolve(e.h, parent.h, false, e, parent.w));
    }

    // Siblings in draw order: z, then file order.
    static std::vector<const Element*> ordered(const std::vector<Element>& els) {
        std::vector<const Element*> v;
        for (const Element& e : els) v.push_back(&e);
        std::stable_sort(v.begin(), v.end(), [](const Element* a, const Element* b) { return a->z < b->z; });
        return v;
    }

    void place(const Element& e, const Rect& r, int depth, const Element* parent) {
        out.push_back({&e, r, depth, parent});
        if (!e.children.empty()) children(e, r, depth + 1);
    }

    void free(const std::vector<Element>& els, const Rect& parent, int depth, const Element* owner) {
        for (const Element* e : ordered(els)) {
            if (!shown(*e)) continue;
            float w, h;
            size(*e, parent, w, h);
            const Anchor pv = e->pivot ? *e->pivot : e->anchor;
            Rect r;
            r.w = w; r.h = h;
            r.x = parent.x + anchorFx(e->anchor) * parent.w + offset(e->x, parent.w) - anchorFx(pv) * w;
            r.y = parent.y + anchorFy(e->anchor) * parent.h + offset(e->y, parent.h) - anchorFy(pv) * h;
            place(*e, r, depth, owner);
        }
    }

    void children(const Element& panel, const Rect& r, int depth) {
        if (!panel.stack.on) { free(panel.children, r, depth, &panel); return; }
        // A STACK: measure everything shown, then lay it end to end.
        struct Item { const Element* e; float w, h; };
        std::vector<Item> items;
        for (const Element& c : panel.children) {
            if (!shown(c)) continue;
            float w, h;
            size(c, r, w, h);
            items.push_back({&c, w, h});
        }
        const bool hz = panel.stack.horizontal;
        const float gap = panel.stack.gap * in.scale;
        float total = 0;
        for (size_t i = 0; i < items.size(); ++i) total += (hz ? items[i].w : items[i].h) + (i ? gap : 0);
        const float room = hz ? r.w : r.h;
        const float f = panel.stack.align == "start" ? 0.0f : panel.stack.align == "end" ? 1.0f : 0.5f;
        float cursor = (hz ? r.x : r.y) + (room - total) * f;
        // Draw order is file order within a stack: the stack IS an order.
        for (const Item& it : items) {
            Rect c;
            c.w = it.w; c.h = it.h;
            if (hz) {
                c.x = cursor;
                c.y = r.y + (r.h - it.h) * f;
                cursor += it.w + gap;
            } else {
                c.y = cursor;
                c.x = r.x + (r.w - it.w) * f;
                cursor += it.h + gap;
            }
            c.x += offset(it.e->x, r.w);
            c.y += offset(it.e->y, r.h);
            place(*it.e, c, depth, &panel);
        }
    }
};

}  // namespace

std::vector<Placed> layout(const Screen& s, const LayoutInput& in) {
    std::vector<Placed> out;
    Rect root = in.safe;
    if (root.w <= 0 || root.h <= 0) root = {0, 0, in.screenW, in.screenH};
    Ctx c{in, out};
    c.free(s.elements, root, 0, nullptr);
    if (in.mirror)
        for (Placed& p : out) p.rect.x = root.x * 2 + root.w - p.rect.x - p.rect.w;
    return out;
}

const Placed* hitTest(const std::vector<Placed>& placed, float x, float y,
                      const std::function<bool(const Element&)>& want) {
    // Last drawn is on top.
    for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
        if (!it->rect.contains(x, y)) continue;
        if (want && !want(*it->el)) continue;
        return &*it;
    }
    return nullptr;
}

}  // namespace odmenu
