#pragma once
// ─── .odmenu: HOW THINGS MOVE ─────────────────────────────────────────────
//
// Pure. A Transform is what an animation does to an element at one moment --
// moved, scaled, turned, faded, tinted -- relative to where layout put it. The
// runtime samples every phase that is live and composes them: offsets and
// rotations add, scale and alpha multiply, the last tint set wins.
//
//   ENTER   from its pose to rest, `delay` then `ms` after the screen appeared
//   EXIT    from rest to its pose, after the screen was asked to leave
//   HOVER   toward its pose by how far the pointer's hover has eased in (0..1)
//   PRESS   the same, for a held button
//   IDLE    forever: there, or there and back (yoyo), every `ms`
//
// Input on a screen waits for enterDoneMs(): a click must never land on a
// button that is still on its way in. The main menu has always done this.
#include "MenuModel.h"

#include <algorithm>
#include <cmath>

namespace odmenu {

struct Transform {
    float dx = 0, dy = 0, scale = 1, rotation = 0, alpha = 1;
    std::optional<Rgba> tint;
    void compose(const Transform& o) {
        dx += o.dx; dy += o.dy; scale *= o.scale; rotation += o.rotation; alpha *= o.alpha;
        if (o.tint) tint = o.tint;
    }
};

inline float ease(Ease e, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    switch (e) {
        case Ease::Linear:     return t;
        case Ease::InQuad:     return t * t;
        case Ease::OutQuad:    return 1 - (1 - t) * (1 - t);
        case Ease::InOutQuad:  return t < 0.5f ? 2 * t * t : 1 - std::pow(-2 * t + 2, 2.0f) / 2;
        case Ease::InCubic:    return t * t * t;
        case Ease::OutCubic:   return 1 - std::pow(1 - t, 3.0f);
        case Ease::InOutCubic: return t < 0.5f ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3.0f) / 2;
        case Ease::OutBack: {
            const float c1 = 1.70158f, c3 = c1 + 1;
            return 1 + c3 * std::pow(t - 1, 3.0f) + c1 * std::pow(t - 1, 2.0f);
        }
        case Ease::Spring:
            // Overshoots and settles; exactly 0 at 0 and 1 at 1.
            if (t >= 1.0f) return 1.0f;
            return 1 - std::exp(-6.0f * t) * std::cos(12.0f * t);
    }
    return t;
}

/// The pose at amount `k` of the way from rest (0) to the tween's pose (1).
inline Transform toward(const Pose& p, float k) {
    Transform t;
    if (p.dx) t.dx = *p.dx * k;
    if (p.dy) t.dy = *p.dy * k;
    if (p.scale) t.scale = 1 + (*p.scale - 1) * k;
    if (p.rotation) t.rotation = *p.rotation * k;
    if (p.alpha) t.alpha = 1 + (*p.alpha - 1) * k;
    if (p.tint && k > 0.5f) t.tint = p.tint;
    return t;
}

/// Progress 0..1 of a tween `ms` milliseconds after it began, delay included.
inline float progress(const Tween& tw, float ms) {
    if (!tw.set()) return 1.0f;
    if (ms < tw.delayMs) return 0.0f;
    if (tw.ms <= 0) return 1.0f;
    return std::clamp((ms - tw.delayMs) / tw.ms, 0.0f, 1.0f);
}

/// ENTER: `msSinceEnter` after the screen appeared.
inline Transform sampleEnter(const Tween& tw, float msSinceEnter) {
    if (!tw.set()) return {};
    return toward(tw.pose, 1 - ease(tw.ease, progress(tw, msSinceEnter)));
}

/// EXIT: `msSinceExit` after it was asked to leave.
inline Transform sampleExit(const Tween& tw, float msSinceExit) {
    if (!tw.set()) return {};
    return toward(tw.pose, ease(tw.ease, progress(tw, msSinceExit)));
}

/// HOVER and PRESS: `amount` is how far in, 0..1, which the runtime walks
/// toward 1 at 1/ms per millisecond while the pointer is there and back after.
inline Transform sampleHeld(const Tween& tw, float amount) {
    if (!tw.set()) return {};
    return toward(tw.pose, ease(tw.ease, amount));
}

/// IDLE: `ms` since the element appeared.
inline Transform sampleIdle(const Tween& tw, float ms) {
    if (!tw.set() || tw.ms <= 0) return {};
    if (ms < tw.delayMs) return {};
    float p = (ms - tw.delayMs) / tw.ms;
    if (!tw.loop && p >= 1.0f) p = tw.yoyo ? 0.0f : 1.0f;
    else {
        p = p - std::floor(p);
        if (tw.yoyo) p = p < 0.5f ? p * 2 : 2 - p * 2;
    }
    return toward(tw.pose, ease(tw.ease, p));
}

/// When every element's enter animation has finished, in ms after the screen
/// appeared. Input waits for this.
inline float enterDoneMs(const Screen& s) {
    float done = 0;
    forEach(s.elements, [&](const Element& e) {
        if (e.anim.enter.set()) done = std::max(done, e.anim.enter.delayMs + e.anim.enter.ms);
    });
    return std::max(done, s.in.ms);
}

/// When every exit animation has finished, after the screen was asked to leave.
inline float exitDoneMs(const Screen& s) {
    float done = 0;
    forEach(s.elements, [&](const Element& e) {
        if (e.anim.exit.set()) done = std::max(done, e.anim.exit.delayMs + e.anim.exit.ms);
    });
    return std::max(done, s.out.ms);
}

}  // namespace odmenu
