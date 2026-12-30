#include "MenuWeather.h"

#include <algorithm>
#include <cmath>

namespace odweather {
namespace {
constexpr size_t kMaxMotes = 420;       // in the air, the cursor's own included
constexpr size_t kMaxFalling = 170;     // of those, how many the sky keeps up
constexpr size_t kMaxLedgeScraps = 70;
constexpr size_t kMaxBats = 44;
constexpr float kBrush = 17.0f;         // how wide a path the cursor clears
constexpr float kBreeze = 52.0f;        // how far off it stirs the air
constexpr float kScrapThick = 1.3f;

float flakeArea(float size) { return 3.0f * size * size; }
float columnWidth(const Pile& p) { return p.at.w / (float)p.snow.size(); }
int columnAt(const Pile& p, float x) {
    return std::clamp((int)((x - p.at.x) / columnWidth(p)), 0, (int)p.snow.size() - 1);
}
}  // namespace

uint32_t ledgeId(const std::string& name) {
    uint32_t h = 2166136261u;
    for (unsigned char c : name) h = (h ^ c) * 16777619u;
    return h < 16 ? h + 16 : h;         // the low ones are for the ceiling
}

float Weather::rnd() {
    m_rng ^= m_rng << 13; m_rng ^= m_rng >> 17; m_rng ^= m_rng << 5;
    return (float)(m_rng >> 8) / 16777216.0f;
}

void Weather::setKind(const std::string& fall) {
    m_kind = fall == "snow" ? Kind::Snow : fall == "confetti" ? Kind::Confetti
           : fall == "bats" ? Kind::Bats : Kind::None;
    m_motes.clear(); m_bats.clear(); m_piles.clear();
    m_primed = false;
}

void Weather::spawn(bool anywhere) {
    if (m_kind == Kind::Bats) {
        Bat b;
        b.size = rnd(4.0f, 6.4f);
        b.phase = rnd(0.0f, 6.28f);
        b.x = anywhere ? rnd(0.0f, m_w) : rnd() < 0.5f ? -20.0f : m_w + 20.0f;
        b.y = rnd(0.05f, 0.6f) * m_h;
        b.goalX = rnd(0.1f, 0.9f) * m_w;
        b.goalY = rnd(0.08f, 0.7f) * m_h;
        b.timer = rnd(2.0f, 7.0f);
        m_bats.push_back(b);
        return;
    }
    Mote p;
    p.front = rnd() < 0.6f;
    p.x = rnd(-20.0f, m_w + 20.0f);
    p.y = anywhere ? rnd(0.0f, m_h) : rnd(-40.0f, -8.0f);
    p.age = anywhere ? 1.0f : 0.0f;
    p.spin = rnd(0.0f, 6.28f);
    if (m_kind == Kind::Snow) {
        p.size = p.front ? rnd(1.4f, 2.8f) : rnd(1.0f, 2.0f);
        p.vy = 30.0f + p.size * 12.0f;
        p.r = 235; p.g = 243; p.b = 255;
    } else {
        // The accent colour and its neighbours, so it belongs to the game
        // rather than looking like a stock party effect.
        static const uint8_t pal[6][3] = {{236, 199, 72}, {214, 92, 76}, {92, 166, 214},
                                          {126, 196, 122}, {232, 232, 232}, {176, 124, 206}};
        const uint8_t* c = pal[std::min(5, (int)(rnd() * 6.0f))];
        p.size = rnd(2.0f, 3.6f);
        p.vy = rnd(60.0f, 110.0f);
        p.spinRate = rnd(-5.0f, 5.0f);
        p.r = c[0]; p.g = c[1]; p.b = c[2];
    }
    m_motes.push_back(p);
}

float Weather::maxHeight(const Pile& p, float x) const {
    // A drift on a ledge is a mound: it cannot stand up straight at the end.
    const float edge = std::min(x - p.at.x, p.at.x + p.at.w - x);
    return std::min(p.at.deepest, 1.5f + std::max(0.0f, edge) * 0.8f);
}

float Weather::surface(const Pile& p, float x) const {
    if (p.snow.empty()) return p.at.top;
    return p.at.top - p.snow[(size_t)columnAt(p, x)];
}

// What was on a ledge that is no longer there is in the air again.
void Weather::crumble(Pile& p) {
    if (m_kind == Kind::Snow) {
        float volume = p.shed;
        for (float h : p.snow) volume += h * columnWidth(p);
        const int n = std::min(40, (int)(volume / flakeArea(2.2f)));
        for (int i = 0; i < n && m_motes.size() < kMaxMotes; ++i) {
            Mote m;
            m.x = p.at.x + rnd() * p.at.w; m.y = p.at.top - rnd(0.0f, 6.0f);
            m.vx = rnd(-20.0f, 20.0f); m.vy = rnd(10.0f, 60.0f);
            m.size = rnd(1.6f, 2.8f); m.age = 1.0f;
            m.r = 235; m.g = 243; m.b = 255; m.front = true;
            m_motes.push_back(m);
        }
    }
    for (const Scrap& s : p.scraps) {
        if (m_motes.size() >= kMaxMotes) break;
        Mote m;
        m.x = p.at.x + s.x; m.y = p.at.top - s.y;
        m.vx = rnd(-30.0f, 30.0f); m.vy = rnd(0.0f, 40.0f);
        m.size = s.size; m.spin = s.spin; m.spinRate = rnd(-5.0f, 5.0f); m.age = 1.0f;
        m.r = s.r; m.g = s.g; m.b = s.b; m.front = true;
        m_motes.push_back(m);
    }
}

void Weather::syncPiles(const std::vector<Ledge>& ledges) {
    std::vector<Ledge> all = ledges;
    for (Ledge& l : all) l.catches = l.catches && l.top < m_h * 0.5f;
    if (m_kind == Kind::Bats) {
        Ledge ceiling;
        ceiling.id = kCeiling; ceiling.w = m_w; ceiling.catches = false;
        all.push_back(ceiling);
    }
    for (auto it = m_piles.begin(); it != m_piles.end(); ) {
        const bool here = std::any_of(all.begin(), all.end(), [&](const Ledge& l) {
            return l.id == it->first && l.w >= 1.0f; });
        if (here) { ++it; continue; }
        crumble(it->second);
        it = m_piles.erase(it);
    }
    for (const Ledge& l : all) {
        if (l.w < 1.0f) continue;
        Pile& p = m_piles[l.id];
        if (p.at.catches && !l.catches) {   // the window changed size around it
            crumble(p);
            p.snow.clear(); p.scraps.clear(); p.shed = 0;
        }
        p.at = l;                       // it may be sliding: what lies on it goes along
        const size_t n = (size_t)std::max(1.0f, std::ceil(l.w / kColumn));
        if (p.snow.size() == n) continue;
        std::vector<float> now(n, 0.0f);    // resized: the same drift, stretched to fit
        for (size_t i = 0; i < n && !p.snow.empty(); ++i) now[i] = p.snow[i * p.snow.size() / n];
        p.snow = std::move(now);
        p.scraps.erase(std::remove_if(p.scraps.begin(), p.scraps.end(),
                                      [&](const Scrap& s) { return s.x > l.w; }), p.scraps.end());
    }
}

void Weather::land(Pile& p, const Mote& m) {
    if (m_kind == Kind::Snow) {
        const int n = (int)p.snow.size(), c = columnAt(p, m.x);
        const float h = flakeArea(m.size) / columnWidth(p);
        p.snow[(size_t)c] += h * 0.5f;
        p.snow[(size_t)std::max(0, c - 1)] += h * 0.25f;
        p.snow[(size_t)std::min(n - 1, c + 1)] += h * 0.25f;
        return;
    }
    if (p.scraps.size() >= kMaxLedgeScraps) p.scraps.erase(p.scraps.begin());   // the deepest
    Scrap s;
    s.x = std::clamp(m.x - p.at.x, 0.0f, p.at.w);
    s.y = std::max(0.0f, p.at.top - m.y);
    s.size = m.size;
    s.spin = m.spin;
    s.r = m.r; s.g = m.g; s.b = m.b;
    p.scraps.push_back(s);
}

void Weather::moveMotes(float dt) {
    const float speed = std::sqrt(m_mvx * m_mvx + m_mvy * m_mvy);
    const float wind = 16.0f * std::sin(m_time * 0.23f) + 9.0f * std::sin(m_time * 0.61f + 1.3f);
    for (size_t i = 0; i < m_motes.size(); ) {
        Mote& m = m_motes[i];
        m.age += dt;
        // Everything drifts back to its own steady fall, so a flake flung up by
        // the cursor hangs a moment and comes down again.
        const bool snow = m_kind == Kind::Snow;
        const float fall = snow ? 26.0f + m.size * 13.0f : 62.0f + m.size * 12.0f;
        const float sway = std::sin(m_time * (snow ? 1.1f : 2.6f) + m.spin) * (snow ? 9.0f : 34.0f);
        const float ease = std::min(1.0f, dt * (snow ? 1.7f : 2.4f));
        m.vx += (wind + sway - m.vx) * ease;
        m.vy += (fall - m.vy) * ease;
        if (m_mouse) {
            const float dx = m.x - m_mx, dy = m.y - m_my, d = std::sqrt(dx * dx + dy * dy);
            if (d < kBreeze && d > 0.01f) {
                const float near = 1.0f - d / kBreeze;
                const float take = near * std::min(1.0f, dt * 9.0f) * std::min(1.0f, speed / 120.0f);
                m.vx += (m_mvx * 0.7f - m.vx) * take + dx / d * near * 260.0f * dt;
                m.vy += (m_mvy * 0.7f - m.vy) * take + dy / d * near * 260.0f * dt;
            }
        }
        const float before = m.y;
        m.x += m.vx * dt;
        m.y += m.vy * dt;
        m.spin += m.spinRate * dt;

        bool gone = m.x < -60.0f || m.x > m_w + 60.0f || m.y < -400.0f || m.y > m_h + 30.0f;
        if (!gone && m.vy > 0.0f && m.front)
            for (auto& [id, p] : m_piles) {
                if (!p.at.catches) continue;
                if (m.x < p.at.x || m.x > p.at.x + p.at.w) continue;
                const float s = surface(p, m.x);
                if (m.y < s || before > s + 3.0f) continue;
                land(p, m);
                gone = true;
                break;
            }
        if (gone) { m_motes[i] = m_motes.back(); m_motes.pop_back(); }
        else ++i;
    }
}

void Weather::settleSnow(Pile& p) {
    const int n = (int)p.snow.size();
    const float cw = columnWidth(p), steep = cw * 0.75f;
    for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i + 1 < n; ++i) {
            float& a = p.snow[(size_t)i];
            float& b = p.snow[(size_t)i + 1];
            const float d = a - b;
            if (std::fabs(d) <= steep) continue;
            const float move = (std::fabs(d) - steep) * 0.3f * (d > 0 ? 1.0f : -1.0f);
            a -= move; b += move;
        }
    for (int i = 0; i < n; ++i) {
        const float cap = maxHeight(p, p.at.x + ((float)i + 0.5f) * cw);
        float& h = p.snow[(size_t)i];
        if (h <= cap) continue;
        p.shed += (h - cap) * cw;
        h = cap;
    }
    // More than a ledge holds goes over the side, a flake at a time.
    const float one = flakeArea(2.0f);
    while (p.shed >= one) {
        p.shed -= one;
        if (m_motes.size() >= kMaxMotes) { p.shed = 0; break; }
        const bool left = rnd() < 0.5f;
        Mote m;
        m.x = left ? p.at.x - 2.0f : p.at.x + p.at.w + 2.0f;
        m.y = p.at.top; m.vx = left ? -14.0f : 14.0f; m.vy = 20.0f;
        m.size = 2.0f; m.age = 1.0f; m.front = true;
        m.r = 235; m.g = 243; m.b = 255;
        m_motes.push_back(m);
    }
}

// Each scrap rests on whatever is under it, in the order they arrived, and one
// left standing on nothing drops.
void Weather::stackScraps(Pile& p, float dt) {
    std::fill(p.snow.begin(), p.snow.end(), 0.0f);      // here, how high the heap is
    const int n = (int)p.snow.size();
    const float drop = 160.0f * dt;
    for (Scrap& s : p.scraps) {
        int c = columnAt(p, p.at.x + s.x);
        // On a slope it slides to the lower side.
        const float here = p.snow[(size_t)c];
        const float l = c > 0 ? p.snow[(size_t)c - 1] : here;
        const float r = c + 1 < n ? p.snow[(size_t)c + 1] : here;
        const float low = std::min(l, r);
        if (here > low + kScrapThick * 2.5f) {
            s.x = std::clamp(s.x + (l < r ? -30.0f : 30.0f) * dt, 0.0f, p.at.w);
            c = columnAt(p, p.at.x + s.x);
        }
        float& h = p.snow[(size_t)c];
        s.y = s.y > h ? std::max(h, s.y - drop) : h;
        h = std::min(h + kScrapThick, maxHeight(p, p.at.x + s.x));
    }
}

// The cursor, going through what has settled.
void Weather::sweep(Pile& p, float dt) {
    (void)dt;
    if (!m_mouse) return;
    if (m_mx < p.at.x - kBrush || m_mx > p.at.x + p.at.w + kBrush) return;
    const float speed = std::sqrt(m_mvx * m_mvx + m_mvy * m_mvy);
    const float fling = std::min(speed, 900.0f);
    const float ux = speed > 1.0f ? m_mvx / speed : 0.0f;

    if (m_kind == Kind::Confetti) {
        for (size_t i = 0; i < p.scraps.size(); ) {
            const Scrap s = p.scraps[i];
            const float dx = p.at.x + s.x - m_mx, dy = p.at.top - s.y - m_my;
            const float d2 = dx * dx + dy * dy;
            if (d2 > kBrush * kBrush || speed < 25.0f || m_motes.size() >= kMaxMotes) { ++i; continue; }
            const float d = std::max(1.0f, std::sqrt(d2));
            Mote m;
            m.x = p.at.x + s.x; m.y = p.at.top - s.y - 1.0f;
            m.vx = ux * fling * 0.45f + dx / d * 70.0f + rnd(-40.0f, 40.0f);
            m.vy = -(60.0f + fling * 0.28f) * rnd(0.6f, 1.2f);
            m.size = s.size; m.spin = s.spin; m.spinRate = rnd(-9.0f, 9.0f); m.age = 1.0f;
            m.r = s.r; m.g = s.g; m.b = s.b; m.front = true;
            m_motes.push_back(m);
            p.scraps.erase(p.scraps.begin() + (long)i);
        }
        return;
    }

    const int n = (int)p.snow.size();
    const float cw = columnWidth(p);
    float taken = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float x = p.at.x + ((float)i + 0.5f) * cw, dx = x - m_mx;
        if (std::fabs(dx) >= kBrush) continue;
        const float half = std::sqrt(kBrush * kBrush - dx * dx);
        float& h = p.snow[(size_t)i];
        if (m_my + half < p.at.top - h || m_my - half > p.at.top) continue;
        const float left = std::clamp(p.at.top - (m_my + half), 0.0f, h);
        taken += (h - left) * cw;
        h = left;
    }
    if (taken <= 0.0f) return;
    // Some of it flies, the faster the more; the rest is ploughed ahead.
    float flying = taken * std::min(0.65f, speed / 700.0f);
    const float each = flakeArea(2.2f);
    for (int k = 0; k < 14 && flying >= each && m_motes.size() < kMaxMotes; ++k) {
        flying -= each; taken -= each;
        Mote m;
        m.x = std::clamp(m_mx + rnd(-kBrush, kBrush), p.at.x, p.at.x + p.at.w);
        m.y = std::min(m_my, p.at.top) - rnd(2.0f, 10.0f);
        m.vx = ux * fling * rnd(0.25f, 0.6f) + rnd(-50.0f, 50.0f);
        m.vy = -(40.0f + fling * 0.25f) * rnd(0.5f, 1.2f);
        m.size = rnd(1.6f, 2.8f); m.age = 1.0f; m.front = true;
        m.r = 235; m.g = 243; m.b = 255;
        m_motes.push_back(m);
    }
    const float side = std::fabs(ux) > 0.25f ? (ux > 0 ? 1.0f : -1.0f) : 0.0f;
    for (float s : {-1.0f, 1.0f}) {
        const float share = side == 0.0f ? 0.5f : s == side ? 1.0f : 0.0f;
        if (share == 0.0f) continue;
        const float x = m_mx + s * (kBrush + cw);
        if (x < p.at.x || x > p.at.x + p.at.w) {        // off the end of the ledge
            p.shed += taken * share;
            continue;
        }
        const int c = columnAt(p, x);
        for (int k = 0; k < 4; ++k) {
            const int i = std::clamp(c + (int)s * k, 0, n - 1);
            p.snow[(size_t)i] += taken * share * 0.25f / cw;
        }
    }
}

void Weather::stepBats(float dt) {
    constexpr float kElbow = 15.0f;         // between two hanging side by side
    auto wander = [&](Bat& b) {
        b.goalX = rnd(0.06f, 0.94f) * m_w;
        b.goalY = rnd(0.06f, 0.75f) * m_h;
        b.timer = rnd(1.5f, 4.0f);
        b.ledge = 0;
    };
    for (Bat& b : m_bats) {
        b.phase += dt * (b.roosting ? 1.4f : 13.0f);
        const float dx = b.x - m_mx, dy = b.y - m_my;
        const float d = std::max(1.0f, std::sqrt(dx * dx + dy * dy));

        if (b.roosting) {
            const auto it = m_piles.find(b.ledge);
            if (it != m_piles.end()) {
                b.x = it->second.at.x + b.goalX;
                b.y = it->second.at.bottom;
            }
            if (m_mouse && d < 46.0f && !b.startled) {
                // One goes and its neighbours follow, not quite together.
                for (Bat& o : m_bats) {
                    const float ox = o.x - b.x, oy = o.y - b.y;
                    if (!o.roosting || o.startled || ox * ox + oy * oy > 85.0f * 85.0f) continue;
                    o.startled = true;
                    o.timer = &o == &b ? 0.0f : rnd(0.03f, 0.3f);
                }
            }
            if (b.startled) b.timer -= dt;
            // Now and then one goes for a turn of its own accord.
            else if (rnd() < dt * 0.02f) { b.startled = true; b.timer = 0.0f; }
            if (it == m_piles.end() || (b.startled && b.timer <= 0.0f)) {
                b.roosting = b.startled = false;
                b.vx = (m_mouse ? dx / d * 190.0f : 0.0f) + rnd(-90.0f, 90.0f);
                b.vy = rnd(60.0f, 150.0f);          // they drop before they fly
                wander(b);
                b.timer = rnd(4.0f, 9.0f);
            }
            continue;
        }

        const auto it = b.ledge ? m_piles.find(b.ledge) : m_piles.end();
        float gx = b.goalX, gy = b.goalY;
        if (it != m_piles.end()) {
            gx = it->second.at.x + b.goalX;
            gy = it->second.at.bottom;
            const float tx = gx - b.x, ty = gy - b.y;
            const bool free = std::none_of(m_bats.begin(), m_bats.end(), [&](const Bat& o) {
                return &o != &b && o.roosting && o.ledge == b.ledge &&
                       std::fabs(o.goalX - b.goalX) < kElbow; });
            if (!free) wander(b);
            else if (tx * tx + ty * ty < 9.0f * 9.0f) {
                b.roosting = true;
                b.x = gx; b.y = gy; b.vx = b.vy = 0.0f;
                continue;
            }
        } else if (b.ledge) wander(b);              // it went while the bat was on its way

        b.timer -= dt;
        if (b.timer <= 0.0f) {
            wander(b);
            // Two times in three, somewhere to hang; and the cursor is not over it.
            if (rnd() < 0.66f) {
                std::vector<const Pile*> places;
                for (const auto& [id, p] : m_piles)
                    if (p.at.hangs && p.at.w >= 8.0f) places.push_back(&p);
                if (!places.empty()) {
                    const Pile& p = *places[std::min(places.size() - 1, (size_t)(rnd() * (float)places.size()))];
                    const float at = rnd(4.0f, p.at.w - 4.0f);
                    const float cx = p.at.x + at - m_mx, cy = p.at.bottom - m_my;
                    if (!m_mouse || cx * cx + cy * cy > 80.0f * 80.0f) {
                        b.ledge = p.at.id; b.goalX = at; b.timer = 12.0f;
                    }
                }
            }
        }
        const float tx = gx - b.x, ty = gy - b.y, far = std::max(1.0f, std::sqrt(tx * tx + ty * ty));
        const float want = std::min(125.0f, 30.0f + far * 1.6f);
        const float steer = std::min(1.0f, dt * 2.6f);
        // The flutter fades on the way in, or it never touches the ledge.
        const float flutter = std::min(1.0f, far / 60.0f);
        b.vx += (tx / far * want + std::sin(b.phase * 0.37f) * 60.0f * flutter - b.vx) * steer;
        b.vy += (ty / far * want + std::sin(b.phase * 0.5f + 1.0f) * 80.0f * flutter - b.vy) * steer;
        if (m_mouse && d < 95.0f) {
            const float push = (1.0f - d / 95.0f) * 1500.0f * dt;
            b.vx += dx / d * push; b.vy += dy / d * push;
        }
        b.x += b.vx * dt;
        b.y += b.vy * dt;
    }
}

void Weather::step(float dt, float screenW, float screenH, const std::vector<Ledge>& ledges,
                   float mouseX, float mouseY, bool mouseHere) {
    if (m_kind == Kind::None || screenW < 1.0f || screenH < 1.0f || dt <= 0.0f) return;
    dt = std::min(dt, 0.05f);
    m_w = screenW; m_h = screenH;
    m_time += dt;

    // A cursor that has just come in, or jumped, has not swept what is between.
    const float jx = mouseX - m_mx, jy = mouseY - m_my;
    const bool swept = mouseHere && m_mouse && jx * jx + jy * jy < 500.0f * 500.0f;
    const float fromX = swept ? m_mx : mouseX, fromY = swept ? m_my : mouseY;
    m_mvx = swept ? jx / dt : 0.0f;
    m_mvy = swept ? jy / dt : 0.0f;
    m_mouse = mouseHere;

    syncPiles(ledges);
    if (!m_primed) {
        // Already falling when the menu opens: an empty sky filling up reads as
        // an effect starting rather than as weather.
        m_primed = true;
        for (int i = 0; i < (m_kind == Kind::Bats ? 8 : 90); ++i) spawn(true);
    }
    m_carry += dt * (m_kind == Kind::Bats ? 1.1f : m_kind == Kind::Confetti ? 30.0f : 34.0f)
             * (m_kind == Kind::Bats ? 1.0f : std::clamp(m_w / 1280.0f, 0.5f, 2.0f));
    for (; m_carry >= 1.0f; m_carry -= 1.0f)
        if (m_kind == Kind::Bats ? m_bats.size() < kMaxBats : m_motes.size() < kMaxFalling) spawn(false);

    // The sweep in steps no longer than the brush, or a quick cursor skips over.
    const float len = std::sqrt((mouseX - fromX) * (mouseX - fromX) + (mouseY - fromY) * (mouseY - fromY));
    const int steps = std::clamp((int)(len / kBrush) + 1, 1, 30);
    if (m_kind != Kind::Bats)
        for (int s = 1; s <= steps; ++s) {
            m_mx = fromX + (mouseX - fromX) * (float)s / (float)steps;
            m_my = fromY + (mouseY - fromY) * (float)s / (float)steps;
            for (auto& [id, p] : m_piles) sweep(p, dt);
        }
    m_mx = mouseX; m_my = mouseY;

    if (m_kind == Kind::Bats) { stepBats(dt); return; }
    moveMotes(dt);
    for (auto& [id, p] : m_piles) {
        if (m_kind == Kind::Snow) settleSnow(p);
        else stackScraps(p, dt);
    }
}

}  // namespace odweather
