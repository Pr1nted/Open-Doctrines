// Does the weather settle on the menu it is given, and does the cursor move it?
//
// Run for minutes of its own time with nobody watching, which is how a menu
// left open overnight finds out whether the drifts and the lists ever stop.
#include "MenuWeather.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

using namespace odweather;
static int checks = 0, fails = 0;
static void ok(bool c, const std::string& what) {
    ++checks;
    printf(c ? "  ok    %s\n" : "  FAIL  %s\n", what.c_str());
    if (!c) ++fails;
}

static const float W = 1280, H = 720;
static const uint32_t A = ledgeId("a"), B = ledgeId("b"), LOW = ledgeId("low");
static Ledge at(uint32_t id, float x, float top, float w, float h) {
    Ledge l; l.id = id; l.x = x; l.top = top; l.w = w; l.bottom = top + h; return l;
}
static void run(Weather& w, float seconds, const std::vector<Ledge>& ls) {
    for (float t = 0; t < seconds; t += 1 / 30.0f) w.step(1 / 30.0f, W, H, ls, 0, 0, false);
}
static float lying(const Weather& w, uint32_t id) {
    auto it = w.piles().find(id);
    if (it == w.piles().end()) return 0;
    if (w.kind() == Kind::Confetti) return (float)it->second.scraps.size();
    float v = 0;
    for (float h : it->second.snow) v += h * it->second.at.w / (float)it->second.snow.size();
    return v;
}
static int hanging(const Weather& w, uint32_t id = 0) {
    int n = 0;
    for (const Bat& b : w.bats()) n += b.roosting && (!id || b.ledge == id);
    return n;
}

int main() {
    printf("Menu weather\n");
    const std::vector<Ledge> menu{at(A, 300, 200, 300, 40), at(B, 700, 300, 200, 40),
                                  at(LOW, 100, 500, 1000, 40)};

    for (const char* fall : {"snow", "confetti"}) {
        printf("\n== %s ==\n", fall);
        Weather w; w.setKind(fall);
        run(w, 60, menu);
        ok(lying(w, A) > 10 && lying(w, B) > 10, "it settles on both ledges");
        ok(lying(w, LOW) == 0, "and falls past one in the lower half");
        float lowest = 0;
        for (const Mote& m : w.motes()) lowest = std::max(lowest, m.y);
        ok(lowest > H - 60, "out at the bottom");

        const float before = lying(w, A);
        for (float x = 250; x < 660; x += 12) w.step(1 / 60.0f, W, H, menu, x, 195, true);
        ok(lying(w, A) < before * 0.35f, "the cursor sweeps a ledge clean");
        float fastest = 0;
        for (const Mote& m : w.motes()) fastest = std::max(fastest, m.vx);
        ok(fastest > 80, "and throws what it sweeps the way it was going");

        const size_t air = w.motes().size();
        w.step(1 / 60.0f, W, H, {}, 0, 0, false);
        ok(w.piles().empty() && w.motes().size() > air, "a ledge that goes drops what lay on it");
        run(w, 1800, menu);
        float top = 0;
        bool sane = true;
        for (const auto& [id, p] : w.piles())
            for (float h : p.snow) { top = std::max(top, h); sane = sane && std::isfinite(h) && h >= 0; }
        ok(sane && top < 20, "half an hour does not bury the menu (" + std::to_string(top) + " px)");
        ok(lying(w, LOW) == 0, "nor settle low down");
        ok(w.motes().size() <= 420, "nor fill the air");
    }

    printf("\n== bats ==\n");
    Weather w; w.setKind("bats");
    run(w, 90, menu);
    ok(hanging(w) >= 12, "they gather (" + std::to_string(hanging(w)) + " hanging)");
    ok(hanging(w, A) > 0, "under the menu as well as the ceiling");
    const int before = hanging(w, A);
    for (float x = 280; x < 620; x += 5) w.step(1 / 60.0f, W, H, menu, x, 250, true);
    ok(hanging(w, A) < before, "and take off when the cursor comes near");
    run(w, 1800, menu);
    bool apart = true, inside = true;
    for (const Bat& a : w.bats()) {
        inside = inside && std::isfinite(a.x) && a.x > -400 && a.x < W + 400 && a.y > -400 && a.y < H + 400;
        for (const Bat& b : w.bats())
            if (&a != &b && a.roosting && b.roosting && a.ledge == b.ledge &&
                std::fabs(a.goalX - b.goalX) < 14.0f) apart = false;
    }
    ok(apart, "no two hang in the same place");
    ok(inside && w.bats().size() <= 44, "and none get lost or crowd it out");

    printf("\n%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
