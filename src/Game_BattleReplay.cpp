// ═══ BATTLE REPLAYS ══════════════════════════════════════════════════════════
//
// After a turn, the fights that were close -- anywhere in the world -- can be
// watched as a short cutscene on the map itself: the camera goes there, the
// front line is pushed back and forth across the province, a tug-of-war bar
// settles on the margin the resolver actually found, and the result is
// stamped: "Held, by 3%".
//
// OPTIONAL BY CONSTRUCTION. By default a banner offers it and nothing plays
// unless the player asks (B, or the Watch button); Settings > Display > Battle
// Replays turns it to Always or Off. Space skips to the next battle, Escape
// ends it, and the camera goes back to where it was.
//
// IT MOVES NOTHING. The record is taken in the resolver from numbers it had
// already computed, after the outcome is decided, and is read by nothing but
// this file. No random stream is drawn on: the cutscene's sway is a function
// of time. Not recorded at all where nobody is watching (replayWanted()), so
// training, evaluation and the bench are the same code path as before.
//
// WHAT IS SHOWN IS WHAT HAPPENED. The power bar ends where the resolver's two
// numbers put it, the casualty counters end on the men actually lost, and the
// icons are split by troop kind in the proportions that fought. The sway on
// the way there is theatre; the place it stops is not.
//
// FOG OF WAR: only fights in provinces the player could see when they were
// fought. A replay of a battle the player could not observe would be the
// hole in the fog that BattleRecord is careful not to open.

#include "Game.h"
#include "GameInternals.h"
#include "Audio.h"
#include "i18n/Text.h"
#include "ArmyIcon.h"
#include "rlgl.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr float kBattleSecs = 8.5f;     // one battle, start to stamp and a beat after
constexpr double kCloseMargin = 0.15;   // "that was close": within 15%
constexpr int kMaxReplays = 3;          // per turn
constexpr long long kMinMen = 2000;     // skirmishes are not battles

// ── OD_REPLAY_DEMO=<dir>/ ──
//
// A check that needs no hands: load a save (the first argument), resolve turns
// until one produces a close battle, play the replay, write frames from each
// battle into <dir>, and quit. The same switch-and-folder shape as
// OD_MAP_PROBE. The save it is given is played into, like --ojh-fps: give it a
// copy.
struct ReplayDemo {
    const char* dir = nullptr;
    int frames = 0;
    int turns = 0;
    int shot = 0;          // which of kShotAt is next, for the current battle
    int battle = -1;
    bool started = false;
    int offerFrames = 0;   // frames the offer banner has been up
    bool offerShot = false;
    // Afterwards, the army and navy map views, which draw the same soldiers
    // and hulls (ArmyIcon.h): a look at those after the replay's own scenes.
    int view = 0, viewFrames = 0;
    int lookAt = -1;       // the first battle's province, to look at them there
};
ReplayDemo g_demo;
constexpr float kShotAt[] = {1.4f, 3.6f, 5.2f, 7.0f};

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
float easeOut(float t) { t = clamp01(t); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }
float phase(float t, float a, float b) { return clamp01((t - a) / std::max(1e-3f, b - a)); }

Color withAlpha(Color c, float a) {
    c.a = (unsigned char)std::clamp((int)std::lround(a * 255.0f), 0, 255);
    return c;
}

Color shade(Color c, float k) {
    return Color{(unsigned char)std::clamp((int)(c.r * k), 0, 255),
                 (unsigned char)std::clamp((int)(c.g * k), 0, 255),
                 (unsigned char)std::clamp((int)(c.b * k), 0, 255), c.a};
}

/// "12,400" -- grouped so a casualty counter reads at a glance.
std::string grouped(long long n) {
    std::string s = std::to_string(n < 0 ? -n : n);
    for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert((size_t)i, ",");
    return n < 0 ? "-" + s : s;
}

/**
 * One soldier, `s` pixels across: the army view's own (ArmyIcon.h), body in the
 * side's colour. A kind other than line infantry gets the army view's colour
 * swatch under its feet. `dir` is kept for the callers' symmetry; the soldier
 * faces the viewer.
 */
void drawTrooper(int kind, Vector2 p, float s, Color side, float /*dir*/, float alpha) {
    if (kind == TROOP_MECHANISED) s *= 1.25f;       // a tank is bigger than a man
    const float bodyW = s * 0.75f;
    const float top = p.y - bodyW * 0.4f;
    const float bot = top + bodyW;
    od::army::drawTroop(kind, p.x, top, bot, bodyW, bodyW * 0.28f, side, alpha);
    if (kind > 0 && kind < (int)TROOP_TYPE_COUNT) {
        const float h = std::max(2.0f, s * 0.08f);
        DrawRectangleRec({p.x - bodyW / 2 - 1, bot + 2 - 1, bodyW + 2, h + 2}, withAlpha(BLACK, 0.55f * alpha));
        DrawRectangleRec({p.x - bodyW / 2, bot + 2, bodyW, h}, withAlpha(od::army::kTypeSwatch[kind], alpha));
    }
}

/**
 * Where the front stands over a fight, as a fraction of the way across the
 * province from where the attack came in: 0 is the entry, 1 the far side. It is
 * pushed forward and thrown back -- harder the closer the battle -- and comes to
 * rest where the result puts it: across the whole province for one taken, part
 * way for a line broken, back out at the border for one that held. A function of
 * time and the battle only.
 */
constexpr float kPi = 3.14159265f;
constexpr float kFightFrom = 1.6f, kFightTo = 6.0f;

struct FrontPath { float peak, end, amp, seed; bool atkWins; };

FrontPath frontPath(bool atkWins, bool captured, double margin, int seedKey) {
    FrontPath fp{};
    fp.atkWins = atkWins;
    const float close = 1.0f - std::min(1.0f, (float)(margin / kCloseMargin));   // 1 = dead heat
    fp.end = atkWins ? (captured ? 1.06f : 0.6f) : 0.0f;
    fp.peak = 0.22f + 0.25f * close;    // how far an attack that failed got in
    fp.amp = 0.05f + 0.12f * close;
    fp.seed = (float)(((seedKey % 1000) + 1000) % 1000) * 0.0137f;
    return fp;
}

float smooth01(float s) { s = clamp01(s); return s * s * (3.0f - 2.0f * s); }

float frontBase(const FrontPath& fp, float s) {
    return fp.atkWins ? fp.end * smooth01(s) : fp.peak * std::sin(kPi * s);
}

/// The pushes and their answers, zero at either end so the rest is exact.
float frontSwing(const FrontPath& fp, float s) {
    return fp.amp * std::sin(kPi * s) *
           (std::sin(s * 13.0f + fp.seed) * 0.75f + std::sin(s * 23.0f + fp.seed * 1.7f) * 0.25f);
}

float frontAt(const FrontPath& fp, float t) {
    const float s = phase(t, kFightFrom, kFightTo);
    return std::clamp(frontBase(fp, s) + frontSwing(fp, s), 0.0f, 1.08f);
}

/// The record type is private to Game; a template takes it by deduction.
template <class Battle>
FrontPath frontPathOf(const Battle& b) {
    return frontPath(b.atkPower > b.defPower, b.captured, b.margin(),
                     b.provinceId * 131 + b.turn * 17 + b.round * 7);
}

// ── The battlefield: the province's own shape ──
//
// Built once per battle shown: which cells of the province image are inside it,
// which are on its border, and how far each is -- walking inside the province --
// from where the attack came in. The front at any moment is every cell nearer
// than the front's distance, so it follows the coast, the bends and the
// narrows of the real shape. Lanes are walks from the far side back to the
// entry down that distance, which is where the men stand.
struct ReplayField {
    bool built = false;
    int index = -1;
    int x0 = 0, y0 = 0, step = 1, cw = 0, ch = 0;
    std::vector<uint8_t> mask;         // 1 the province fought over, 2 one it was attacked from
    std::vector<uint8_t> edge;
    /// How much fighting it takes to get from the entry to each cell (< 0
    /// unreached). Ground is uneven -- open country, broken country, a few
    /// strongpoints -- so this is distance weighted by how hard the going is,
    /// and the front, a level of it, bulges where it is easy and hangs back at
    /// the knots instead of sweeping across like a ruler.
    std::vector<float> dist;
    /// Each cell's phase in the front's surging: neighbouring stretches of the
    /// line move together, distant ones on their own time.
    std::vector<float> ph;
    float maxD = 1.0f;
    Vector2 centre{0, 0};
    Vector2 entry{0, 0};               // where the attack comes in (all its sources together)
    Vector2 outward{-1, 0};            // from the entry towards where it came from
    struct Lane {
        std::vector<Vector2> pts;
        std::vector<float> s;          // map pixels along the lane from its entry
        std::vector<float> e;          // the effort (dist) at each point
        std::vector<float> ph;
        Vector2 out{-1, 0};            // from the lane's entry back towards its source
        bool arrow = false;            // an arrow's lane; the men take the others
        float fan = 0.0f;              // place across its own sector, for spreading out
        bool shareArrow = false;       // a sector with one lane: men and arrow side by side
    };
    std::vector<Lane> lanes;
    std::vector<Vector2> sources;      // map centres of the provinces attacked from
    std::vector<Vector2> craters;      // map pixels: an air raid's bombs
    std::vector<Color> px;
    Texture2D tex{};
    Vector2 cellPos(int i) const {
        return {x0 + ((float)(i % cw) + 0.5f) * step, y0 + ((float)(i / cw) + 0.5f) * step};
    }
};
ReplayField g_field;

/// Where the camera was sent for the current battle, so the scene's clock can
/// wait for it to get there: the opening is the columns coming up, and it is
/// lost if it plays while the camera is still crossing the map.
struct ReplayFly { Vector2 at{0, 0}; float zoom = 1.0f, span = 100.0f, waited = 0.0f; } g_fly;

Vector2 norm(Vector2 v) {
    const float l = std::sqrt(v.x * v.x + v.y * v.y);
    return l > 1e-4f ? Vector2{v.x / l, v.y / l} : Vector2{0, 0};
}

/// How far the front swings either side of where it stands, per cell.
float wobble(const ReplayField& f, float ph, float t, float fight) {
    return f.maxD * 0.07f * fight * std::sin(t * 1.7f + ph * 6.2832f) * (0.4f + 0.6f * ph);
}

/// A point `dd` map pixels along a lane. Before its entry it runs back out the
/// way that column came; past the far end it carries on.
Vector2 lanePos(const ReplayField::Lane& L, float dd) {
    if (L.pts.empty()) return {0, 0};
    if (dd <= 0.0f) return {L.pts.front().x + L.out.x * -dd, L.pts.front().y + L.out.y * -dd};
    if (dd >= L.s.back()) {
        Vector2 dir{-L.out.x, -L.out.y};
        if (L.pts.size() >= 2) {
            const size_t n = L.pts.size(), k = n > 6 ? n - 6 : 0;
            const Vector2 d = norm({L.pts[n - 1].x - L.pts[k].x, L.pts[n - 1].y - L.pts[k].y});
            if (d.x != 0.0f || d.y != 0.0f) dir = d;
        }
        const float over = dd - L.s.back();
        return {L.pts.back().x + dir.x * over, L.pts.back().y + dir.y * over};
    }
    size_t lo = 0, hi = L.s.size() - 1;
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        if (L.s[mid] <= dd) lo = mid; else hi = mid;
    }
    const float span = L.s[hi] - L.s[lo];
    const float k = span > 0.0f ? (dd - L.s[lo]) / span : 0.0f;
    return {L.pts[lo].x + (L.pts[hi].x - L.pts[lo].x) * k, L.pts[lo].y + (L.pts[hi].y - L.pts[lo].y) * k};
}

/// Where on a lane (map pixels from its entry) the front stands, surging
/// included: the first point the attacker has not yet taken.
float frontS(const ReplayField& f, const ReplayField::Lane& L, float frontE, float t, float fight) {
    if (L.pts.empty()) return 0.0f;
    if (frontE <= 0.0f) return frontE;   // not in yet: the overrun below goes negative
    for (size_t k = 0; k < L.e.size(); ++k) {
        const float fe = frontE + wobble(f, L.ph[k], t, fight);
        if (L.e[k] >= fe) {
            if (k == 0) return 0.0f;
            const float fe0 = frontE + wobble(f, L.ph[k - 1], t, fight);
            const float a = L.e[k - 1] - fe0, b = L.e[k] - fe;
            const float u = (b - a) != 0.0f ? clamp01(-a / (b - a)) : 0.0f;
            return L.s[k - 1] + (L.s[k] - L.s[k - 1]) * u;
        }
    }
    return L.s.back();   // all of it taken: the front stops at the lane's end
}

/// A triangle whichever way it winds: rlgl culls one of the two.
void triBoth(Vector2 a, Vector2 b, Vector2 c, Color col) {
    DrawTriangle(a, b, c, col);
    DrawTriangle(a, c, b, col);
}

/// A thick arrow along a screen polyline, the head at its end.
void drawArrow(const std::vector<Vector2>& pts, float width, Color fill, Color edge) {
    if (pts.size() < 2) return;
    for (size_t i = 1; i < pts.size(); ++i) DrawLineEx(pts[i - 1], pts[i], width * 1.45f, edge);
    for (size_t i = 1; i < pts.size(); ++i) {
        DrawLineEx(pts[i - 1], pts[i], width, fill);
        DrawCircleV(pts[i], width * 0.5f, fill);   // round the joints
    }
    const Vector2 tip = pts.back();
    size_t k = pts.size() - 1;
    while (k > 0 && std::hypot(tip.x - pts[k].x, tip.y - pts[k].y) < width * 1.5f) --k;
    const Vector2 u = norm({tip.x - pts[k].x, tip.y - pts[k].y});
    if (u.x == 0.0f && u.y == 0.0f) return;
    const Vector2 n{-u.y, u.x};
    const Vector2 head{tip.x + u.x * width * 1.6f, tip.y + u.y * width * 1.6f};
    const Vector2 l{tip.x + n.x * width * 1.5f, tip.y + n.y * width * 1.5f};
    const Vector2 r{tip.x - n.x * width * 1.5f, tip.y - n.y * width * 1.5f};
    const Vector2 l2{tip.x + n.x * width * 1.85f - u.x * 2, tip.y + n.y * width * 1.85f - u.y * 2};
    const Vector2 r2{tip.x - n.x * width * 1.85f - u.x * 2, tip.y - n.y * width * 1.85f - u.y * 2};
    const Vector2 head2{head.x + u.x * 3, head.y + u.y * 3};
    triBoth(head2, l2, r2, edge);
    triBoth(head, l, r, fill);
}

/// N icons split across the kinds in proportion, largest remainder, at least
/// one for any kind that fought.
std::vector<int> iconKinds(const long long* men, int n) {
    std::vector<int> out;
    long long total = 0;
    for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t) total += std::max(0LL, men[t]);
    if (total <= 0 || n <= 0) return out;
    int given[TROOP_TYPE_COUNT] = {};
    double rem[TROOP_TYPE_COUNT] = {};
    int used = 0;
    for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t) {
        if (men[t] <= 0) continue;
        const double exact = (double)men[t] * n / (double)total;
        given[t] = std::max(1, (int)exact);
        rem[t] = exact - (int)exact;
        used += given[t];
    }
    while (used < n) {
        int best = -1;
        for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t)
            if (men[t] > 0 && (best < 0 || rem[t] > rem[best])) best = t;
        if (best < 0) break;
        ++given[best]; rem[best] = -1.0; ++used;
    }
    for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t)
        for (int i = 0; i < given[t]; ++i) out.push_back(t);
    return out;
}

}  // namespace

// ── The record ──────────────────────────────────────────────────────────────

double Game::NotableBattle::margin() const {
    const double m = std::max(atkPower, defPower);
    return m <= 0.0 ? 1.0 : std::fabs(atkPower - defPower) / m;
}
long long Game::NotableBattle::atkTotal() const {
    long long n = 0;
    for (long long v : atkMen) n += v;
    return n;
}
long long Game::NotableBattle::defTotal() const {
    long long n = 0;
    for (long long v : defMen) n += v;
    return n;
}

bool Game::replayWanted() const {
    // Only where somebody is watching -- the same places the newspaper runs.
    // Not on a multiplayer seat either: the host resolves the turn there, and
    // stopping one player's screen for a film while the turn timer runs on
    // everybody else's is a rule change, not a view.
    return m_config.battleReplays > 0 && !m_aiTraining && !m_headless && !m_shotTour &&
           m_benchPlayUntilTurn == 0 && !m_netSession && !m_netHost && !m_ojhFps &&
           !m_walk && !m_llmLetter;
}

void Game::recordFight(const NotableBattle& in) {
    if (in.kind == NotableBattle::AIR ? in.planesOut <= 0
                                      : (in.defTotal() <= 0 || in.atkTotal() <= 0))
        return;                                                // nobody home: a walk, not a fight
    if (m_turnFights.size() >= 4096) return;                   // a bound, not a rule
    if (m_fogOfWar && m_playerCountryId > 0 && m_playerCountryId != SPC_CID &&
        in.attackerCid != m_playerCountryId && in.defenderCid != m_playerCountryId &&
        !provinceVisibleTo(m_playerCountryId, in.provinceId))
        return;
    // Only a close fight is ever shown, so only a close one is worth naming.
    NotableBattle b = in;
    if (b.margin() < kCloseMargin) {
        if (const Country* c = m_countries.getCountry(b.attackerCid)) {
            b.attackerName = od::i18n::properName(c->name);
            b.attackerColor = c->color;
        }
        if (const Country* c = m_countries.getCountry(b.defenderCid)) {
            b.defenderName = od::i18n::properName(c->name);
            b.defenderColor = c->color;
        }
        if (const Province* p = m_provinces.getProvinceById(b.provinceId))
            if (!p->name.empty()) b.place = od::i18n::properName(p->name);
    }
    m_turnFights.push_back(std::move(b));
}

void Game::pickReplayBattles() {
    m_replayBattles.clear();
    m_replayOfferT = 0.0f;
    if (!replayWanted() || m_turnFights.empty()) { m_turnFights.clear(); return; }

    struct Scored { double score; size_t i; };
    std::vector<Scored> picks;
    for (size_t i = 0; i < m_turnFights.size(); ++i) {
        const NotableBattle& b = m_turnFights[i];
        const double m = b.margin();
        if (m >= kCloseMargin) continue;
        // An air raid's size is its aircraft; a few hundred men to a plane.
        const bool air = b.kind == NotableBattle::AIR;
        const long long men = air ? (long long)b.planesOut * 500 : b.atkTotal() + b.defTotal();
        if (air ? b.planesOut < 3 : men < kMinMen) continue;
        // Closer is better, bigger is better, and the player's own fights
        // first: a near thing on your own border is the one you want to see.
        double score = (1.0 - m / kCloseMargin) * std::log10((double)men);
        if (b.attackerCid == m_playerCountryId || b.defenderCid == m_playerCountryId) score += 1.5;
        if (b.captured) score += 0.3;
        picks.push_back({score, i});
    }
    std::sort(picks.begin(), picks.end(),
              [](const Scored& a, const Scored& b) { return a.score > b.score; });
    for (const Scored& s : picks) {
        const NotableBattle& b = m_turnFights[s.i];
        bool dup = false;   // one per province: two rounds of one fight are one story
        for (const auto& k : m_replayBattles) dup = dup || k.provinceId == b.provinceId;
        if (dup) continue;
        m_replayBattles.push_back(b);
        // Every province that fed the fight, neighbours of it only: a column
        // that marched in from further off came through one of those.
        NotableBattle& k = m_replayBattles.back();
        if (k.kind == NotableBattle::LAND) {
            std::vector<int> from;
            if (k.fromProvince > 0) from.push_back(k.fromProvince);
            if (auto f = m_turnFeeds.find(((long long)k.provinceId << 16) | (k.attackerCid & 0xFFFF)); f != m_turnFeeds.end())
                for (int p : f->second) from.push_back(p);
            std::sort(from.begin(), from.end());
            from.erase(std::unique(from.begin(), from.end()), from.end());
            const auto nb = m_provinceNeighbors.find(k.provinceId);
            for (int p : from) {
                if (p == k.provinceId) continue;
                if (nb != m_provinceNeighbors.end() &&
                    std::find(nb->second.begin(), nb->second.end(), p) == nb->second.end()) continue;
                if (k.fromProvinces.size() < 6) k.fromProvinces.push_back(p);
            }
        }
        if ((int)m_replayBattles.size() >= kMaxReplays) break;
    }
    m_turnFights.clear();
    m_turnFeeds.clear();
    if (m_replayBattles.empty()) return;
    if (m_config.battleReplays >= 2) startBattleReplay();
    else m_replayOfferT = 14.0f;
}


// ── The battlefield ─────────────────────────────────────────────────────────

void Game::freeReplayField() {
    if (g_field.tex.id != 0) UnloadTexture(g_field.tex);
    g_field = ReplayField{};
}

void Game::buildReplayField(int index) {
    freeReplayField();
    if (index < 0 || index >= (int)m_replayBattles.size()) return;
    const NotableBattle& b = m_replayBattles[(size_t)index];
    ReplayField& f = g_field;
    f.index = index;
    const int pid = b.provinceId;
    if (pid <= 0 || (size_t)pid >= m_provinceBounds.size() || !m_provinces.hasPixels()) return;
    if (b.kind == NotableBattle::AIR && b.airResult >= 2) return;   // a ship, struck at sea
    const PixelBox& bx = m_provinceBounds[(size_t)pid];
    if (bx.x1 < bx.x0) return;
    const int MW = m_provinces.getWidth(), MH = m_provinces.getHeight();

    // The provinces the attack came from: the assault's own and every one that
    // fed it this turn. Each gets its own sector of the province.
    std::vector<int> srcs = b.fromProvinces;
    if (srcs.empty() && b.kind == NotableBattle::LAND && b.fromProvince > 0) srcs.push_back(b.fromProvince);
    if (b.kind != NotableBattle::LAND) srcs.clear();
    const int nSrc = (int)srcs.size();
    auto srcIndex = [&](int id) {
        for (int k = 0; k < nSrc; ++k) if (srcs[(size_t)k] == id) return k;
        return -1;
    };

    // The box: the province, and as much of each source as sits near it.
    const int tw = bx.x1 - bx.x0 + 1, th = bx.y1 - bx.y0 + 1;
    const int reach = (int)(std::max(tw, th) * 0.8f);
    int x0 = bx.x0, y0 = bx.y0, x1 = bx.x1, y1 = bx.y1;
    for (int sp : srcs) {
        if (sp <= 0 || (size_t)sp >= m_provinceBounds.size()) continue;
        const PixelBox& sb = m_provinceBounds[(size_t)sp];
        if (sb.x1 < sb.x0 || std::abs((sb.x0 + sb.x1) / 2 - (bx.x0 + bx.x1) / 2) > MW / 2) continue;   // across the seam
        x0 = std::min(x0, std::max(sb.x0, bx.x0 - reach));
        y0 = std::min(y0, std::max(sb.y0, bx.y0 - reach));
        x1 = std::max(x1, std::min(sb.x1, bx.x1 + reach));
        y1 = std::max(y1, std::min(sb.y1, bx.y1 + reach));
    }
    x0 = std::max(0, x0 - 2); y0 = std::max(0, y0 - 2);
    x1 = std::min(MW - 1, x1 + 2); y1 = std::min(MH - 1, y1 + 2);
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    // A big box is sampled coarser: the picture is the same and the walk below
    // stays a few milliseconds.
    const int step = std::max(1, (int)std::ceil(std::sqrt((double)w * h / 160000.0)));
    f.x0 = x0; f.y0 = y0; f.step = step;
    f.cw = (w + step - 1) / step;
    f.ch = (h + step - 1) / step;
    const int N = f.cw * f.ch;
    f.mask.assign((size_t)N, 0);
    f.edge.assign((size_t)N, 0);
    f.dist.assign((size_t)N, -1.0f);
    f.ph.assign((size_t)N, 0.0f);
    std::vector<int> owner((size_t)N, -1);   // which source a cell of the province is taken from
    auto mapX = [&](int cx) { return x0 + cx * step + step / 2; };
    auto mapY = [&](int cy) { return y0 + cy * step + step / 2; };
    auto idAtMap = [&](int x, int y) { return (x < 0 || y < 0 || x >= MW || y >= MH) ? -1 : m_provinces.idAt(x, y); };
    std::vector<int> cellId((size_t)N, -1);
    int inside = 0;
    for (int cy = 0; cy < f.ch; ++cy)
        for (int cx = 0; cx < f.cw; ++cx) {
            const int i = cy * f.cw + cx;
            const int id = idAtMap(mapX(cx), mapY(cy));
            cellId[(size_t)i] = id;
            if (id == pid) { f.mask[(size_t)i] = 1; ++inside; }
            else if (id > 0 && srcIndex(id) >= 0) f.mask[(size_t)i] = 2;
        }
    if (inside == 0) return;

    f.centre = {(bx.x0 + bx.x1) * 0.5f, (bx.y0 + bx.y1) * 0.5f};
    if (auto it = m_provinceCenters.find(pid); it != m_provinceCenters.end()) f.centre = it->second;
    auto nearCopy = [&](Vector2 p) {   // the copy of a point on this side of the map's seam
        if (p.x - f.centre.x > MW * 0.5f) p.x -= (float)MW;
        else if (f.centre.x - p.x > MW * 0.5f) p.x += (float)MW;
        return p;
    };
    for (int sp : srcs) {
        auto c = m_provinceCenters.find(sp);
        f.sources.push_back(c != m_provinceCenters.end() ? nearCopy(c->second) : f.centre);
    }
    Vector2 origin{0, 0};
    bool haveOrigin = false;
    if (b.hasOrigin) { origin = nearCopy(b.origin); haveOrigin = true; }
    else if (!f.sources.empty()) {
        for (const Vector2& p : f.sources) { origin.x += p.x; origin.y += p.y; }
        origin = {origin.x / f.sources.size(), origin.y / f.sources.size()};
        haveOrigin = true;
    }

    // The going: smooth noise over the box, and two to four strongpoints.
    // Seeded by the battle, so a replay looks the same every time it is played.
    unsigned rs = (unsigned)(pid * 2654435761u) ^ (unsigned)(b.turn * 40503 + b.attackerCid * 977 + 1);
    auto rnd = [&]() { rs = rs * 1664525u + 1013904223u; return (float)((rs >> 8) & 0xFFFF) / 65535.0f; };
    const int G = 6;   // lattice: G x G cells over the box
    float lat[2][G + 1][G + 1];
    for (int l = 0; l < 2; ++l)
        for (int yy = 0; yy <= G; ++yy)
            for (int xx = 0; xx <= G; ++xx) lat[l][yy][xx] = rnd();
    auto noise = [&](int l, int cx, int cy) {
        const float u = (float)cx / std::max(1, f.cw - 1) * G, v = (float)cy / std::max(1, f.ch - 1) * G;
        const int ix = std::min(G - 1, (int)u), iy = std::min(G - 1, (int)v);
        float fx = u - ix, fy = v - iy;
        fx = fx * fx * (3 - 2 * fx);
        fy = fy * fy * (3 - 2 * fy);
        const float a = lat[l][iy][ix] + (lat[l][iy][ix + 1] - lat[l][iy][ix]) * fx;
        const float c = lat[l][iy + 1][ix] + (lat[l][iy + 1][ix + 1] - lat[l][iy + 1][ix]) * fx;
        return a + (c - a) * fy;
    };
    struct Knot { float x, y, r, k; };
    std::vector<Knot> knots;
    {
        std::vector<int> in;
        for (int i = 0; i < N; ++i) if (f.mask[(size_t)i] == 1) in.push_back(i);
        const int nk = 2 + (int)(rnd() * 2.99f);
        for (int k = 0; k < nk && !in.empty(); ++k) {
            const Vector2 p = f.cellPos(in[(size_t)(rnd() * (in.size() - 1))]);
            knots.push_back({p.x, p.y, std::max(tw, th) * (0.07f + 0.06f * rnd()), 2.0f + 2.5f * rnd()});
        }
    }
    std::vector<float> going((size_t)N, 1.0f);
    for (int i = 0; i < N; ++i) {
        if (f.mask[(size_t)i] != 1) continue;
        const int cx = i % f.cw, cy = i / f.cw;
        const float n = noise(0, cx, cy);
        float g = 0.55f + 1.6f * n * n;
        const Vector2 p = f.cellPos(i);
        for (const Knot& k : knots) {
            const float d2 = ((p.x - k.x) * (p.x - k.x) + (p.y - k.y) * (p.y - k.y)) / (k.r * k.r);
            if (d2 < 9.0f) g += k.k * std::exp(-d2);
        }
        going[(size_t)i] = g;
        f.ph[(size_t)i] = noise(1, cx, cy);
    }

    // Border cells, and where the attack comes in.
    const int dx4[4] = {1, -1, 0, 0}, dy4[4] = {0, 0, 1, -1};
    const int lsW = std::max(1, m_landSea.getWidth()), lsH = std::max(1, m_landSea.getHeight());
    std::vector<int> seeds, coast;
    for (int i = 0; i < N; ++i) {
        if (!f.mask[(size_t)i]) continue;
        const int cx = i % f.cw, cy = i / f.cw;
        const int mine = cellId[(size_t)i];
        int fromSrc = -1;
        bool wet = false;
        for (int k = 0; k < 4; ++k) {
            const int nx = mapX(cx) + dx4[k] * step, ny = mapY(cy) + dy4[k] * step;
            const int nid = idAtMap(nx, ny);
            if (nid != mine) f.edge[(size_t)i] = 1;
            if (f.mask[(size_t)i] != 1) continue;
            if (nid > 0 && nid != pid && fromSrc < 0) fromSrc = srcIndex(nid);
            if (nid != pid && nx >= 0 && ny >= 0 && nx < MW && ny < MH &&
                !m_landSea.isLand((int)((long long)nx * lsW / MW), (int)((long long)ny * lsH / MH)))
                wet = true;
        }
        if (f.mask[(size_t)i] != 1) continue;
        if (fromSrc >= 0) { seeds.push_back(i); owner[(size_t)i] = fromSrc; }
        if (wet) coast.push_back(i);
    }
    if (b.kind == NotableBattle::LANDING && !coast.empty()) {
        // The beach: the stretch of coast nearest the hull.
        const Vector2 o = haveOrigin ? origin : f.centre;
        std::sort(coast.begin(), coast.end(), [&](int a, int c) {
            const Vector2 pa = f.cellPos(a), pc = f.cellPos(c);
            return std::hypot(pa.x - o.x, pa.y - o.y) < std::hypot(pc.x - o.x, pc.y - o.y);
        });
        coast.resize(std::max<size_t>(std::min<size_t>(3, coast.size()), coast.size() / 5));
        seeds = coast;
    }
    if (b.kind == NotableBattle::PARADROP) {
        // The drop zone: round the middle of the province.
        int c0 = -1;
        float best = 1e30f;
        for (int i = 0; i < N; ++i) {
            if (f.mask[(size_t)i] != 1) continue;
            const Vector2 p = f.cellPos(i);
            const float d = std::hypot(p.x - f.centre.x, p.y - f.centre.y);
            if (d < best) { best = d; c0 = i; }
        }
        const Vector2 z = f.cellPos(c0);
        const float r0 = std::max(tw, th) * 0.08f;
        for (int i = 0; i < N; ++i)
            if (f.mask[(size_t)i] == 1) {
                const Vector2 p = f.cellPos(i);
                if (std::hypot(p.x - z.x, p.y - z.y) <= r0) seeds.push_back(i);
            }
    }
    if (seeds.empty() && b.kind != NotableBattle::AIR) {
        // No shared border found (a walk-in across a strait): the side of the
        // province that faces where it came from.
        const Vector2 dir = haveOrigin ? norm({origin.x - f.centre.x, origin.y - f.centre.y}) : Vector2{-1, 0};
        float hi = -1e30f;
        for (int i = 0; i < N; ++i)
            if (f.mask[(size_t)i] == 1 && f.edge[(size_t)i]) {
                const Vector2 p = f.cellPos(i);
                hi = std::max(hi, (p.x - f.centre.x) * dir.x + (p.y - f.centre.y) * dir.y);
            }
        const float band = std::max(tw, th) * 0.12f;
        for (int i = 0; i < N; ++i)
            if (f.mask[(size_t)i] == 1 && f.edge[(size_t)i]) {
                const Vector2 p = f.cellPos(i);
                if ((p.x - f.centre.x) * dir.x + (p.y - f.centre.y) * dir.y >= hi - band) {
                    seeds.push_back(i);
                    owner[(size_t)i] = nSrc > 0 ? 0 : -1;
                }
            }
    }
    for (int sd : seeds) if (owner[(size_t)sd] < 0) owner[(size_t)sd] = 0;

    // How much fighting it takes to reach every cell, walking inside the
    // province; and which column gets there first.
    if (!seeds.empty()) {
        using QE = std::pair<float, int>;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> q;
        for (int sd : seeds) { f.dist[(size_t)sd] = 0.0f; q.push({0.0f, sd}); }
        while (!q.empty()) {
            const auto [d, i] = q.top();
            q.pop();
            if (d > f.dist[(size_t)i]) continue;
            const int cx = i % f.cw, cy = i / f.cw;
            for (int oy = -1; oy <= 1; ++oy)
                for (int ox = -1; ox <= 1; ++ox) {
                    if (!ox && !oy) continue;
                    const int nx = cx + ox, ny = cy + oy;
                    if (nx < 0 || ny < 0 || nx >= f.cw || ny >= f.ch) continue;
                    const int n = ny * f.cw + nx;
                    if (f.mask[(size_t)n] != 1) continue;
                    const float nd = d + ((ox && oy) ? 1.4142f : 1.0f) * step *
                                             0.5f * (going[(size_t)i] + going[(size_t)n]);
                    if (f.dist[(size_t)n] < 0.0f || nd < f.dist[(size_t)n]) {
                        f.dist[(size_t)n] = nd;
                        owner[(size_t)n] = owner[(size_t)i];
                        q.push({nd, n});
                    }
                }
        }
        f.maxD = 1.0f;
        for (float d : f.dist) f.maxD = std::max(f.maxD, d);
        Vector2 e{0, 0};
        for (int sd : seeds) { const Vector2 p = f.cellPos(sd); e.x += p.x; e.y += p.y; }
        f.entry = {e.x / seeds.size(), e.y / seeds.size()};
    } else {
        f.entry = f.centre;
    }
    f.outward = (haveOrigin && b.kind != NotableBattle::PARADROP)
        ? norm({origin.x - f.entry.x, origin.y - f.entry.y}) : norm({f.entry.x - f.centre.x, f.entry.y - f.centre.y});
    if (f.outward.x == 0.0f && f.outward.y == 0.0f) f.outward = {-1, 0};

    // Lanes: per column, a few far points of its sector, spread out, each
    // walked back down the effort to where that column came in.
    if (b.kind != NotableBattle::AIR && !seeds.empty()) {
        const int groups = std::max(1, nSrc);
        const int perGroup = groups == 1 ? 5 : std::max(2, 7 / groups);
        for (int g = 0; g < groups; ++g) {
            float gMax = 0.0f;
            for (int i = 0; i < N; ++i)
                if (f.dist[(size_t)i] >= 0.0f && (groups == 1 || owner[(size_t)i] == g)) gMax = std::max(gMax, f.dist[(size_t)i]);
            if (gMax <= 0.0f) continue;
            std::vector<int> cand;
            for (int i = 0; i < N; ++i)
                if (f.dist[(size_t)i] >= 0.55f * gMax && (groups == 1 || owner[(size_t)i] == g)) cand.push_back(i);
            if (cand.empty()) continue;
            std::vector<int> ends;
            int first = cand.front();
            for (int i : cand) if (f.dist[(size_t)i] > f.dist[(size_t)first]) first = i;
            ends.push_back(first);
            std::vector<float> near(cand.size(), 1e30f);
            while ((int)ends.size() < perGroup) {
                const Vector2 pe = f.cellPos(ends.back());
                int pick = -1;
                float far = 0.0f;
                for (size_t k = 0; k < cand.size(); ++k) {
                    const Vector2 p = f.cellPos(cand[k]);
                    near[k] = std::min(near[k], std::hypot(p.x - pe.x, p.y - pe.y));
                    if (near[k] > far) { far = near[k]; pick = cand[k]; }
                }
                if (pick < 0 || far < 3.0f * step) break;
                ends.push_back(pick);
            }
            std::vector<ReplayField::Lane> group;
            for (int e : ends) {
                std::vector<int> path{e};
                int cur = e;
                for (int guard = 0; guard < N && f.dist[(size_t)cur] > 0.0f; ++guard) {
                    const int cx = cur % f.cw, cy = cur / f.cw;
                    int nb = -1;
                    float nd = f.dist[(size_t)cur];
                    for (int oy = -1; oy <= 1; ++oy)
                        for (int ox = -1; ox <= 1; ++ox) {
                            const int nx = cx + ox, ny = cy + oy;
                            if ((!ox && !oy) || nx < 0 || ny < 0 || nx >= f.cw || ny >= f.ch) continue;
                            const int n = ny * f.cw + nx;
                            if (f.mask[(size_t)n] == 1 && f.dist[(size_t)n] >= 0.0f && f.dist[(size_t)n] < nd) { nd = f.dist[(size_t)n]; nb = n; }
                        }
                    if (nb < 0) break;
                    cur = nb;
                    path.push_back(cur);
                }
                std::reverse(path.begin(), path.end());
                ReplayField::Lane L;
                for (int c : path) {
                    L.pts.push_back(f.cellPos(c));
                    L.e.push_back(f.dist[(size_t)c]);
                    L.ph.push_back(f.ph[(size_t)c]);
                }
                // Smoothed, so a lane is a line and not a staircase.
                std::vector<Vector2> sm = L.pts;
                for (size_t k = 1; k + 1 < L.pts.size(); ++k) {
                    Vector2 acc{0, 0};
                    int n = 0;
                    for (int o = -3; o <= 3; ++o) {
                        const long long j = (long long)k + o;
                        if (j < 0 || j >= (long long)L.pts.size()) continue;
                        acc.x += L.pts[(size_t)j].x; acc.y += L.pts[(size_t)j].y; ++n;
                    }
                    sm[k] = {acc.x / n, acc.y / n};
                }
                L.pts = sm;
                L.s.assign(L.pts.size(), 0.0f);
                for (size_t k = 1; k < L.pts.size(); ++k)
                    L.s[k] = L.s[k - 1] + std::hypot(L.pts[k].x - L.pts[k - 1].x, L.pts[k].y - L.pts[k - 1].y);
                const Vector2 home = (nSrc > 0 && g < (int)f.sources.size()) ? f.sources[(size_t)g] : origin;
                L.out = (haveOrigin && b.kind != NotableBattle::PARADROP)
                    ? norm({home.x - L.pts.front().x, home.y - L.pts.front().y}) : f.outward;
                if (L.out.x == 0.0f && L.out.y == 0.0f) L.out = f.outward;
                if (L.pts.size() >= 2) group.push_back(std::move(L));
            }
            if (group.empty()) continue;
            // Left to right across this column's attack; its middle lane carries
            // the arrow and the men take the others.
            const Vector2 across{-group.front().out.y, group.front().out.x};
            std::sort(group.begin(), group.end(), [&](const ReplayField::Lane& a, const ReplayField::Lane& c) {
                return a.pts.back().x * across.x + a.pts.back().y * across.y <
                       c.pts.back().x * across.x + c.pts.back().y * across.y;
            });
            const int k = (int)group.size();
            for (int j = 0; j < k; ++j) group[(size_t)j].fan = j - (k - 1) * 0.5f;
            group[(size_t)(k / 2)].arrow = true;
            if (k == 1) group[0].shareArrow = true;
            for (auto& L : group) f.lanes.push_back(std::move(L));
        }
    }

    // An air raid's bombs: scattered over the province, the same every time.
    if (b.kind == NotableBattle::AIR) {
        unsigned sd = (unsigned)(pid * 7919 + b.turn * 104729 + 17);
        const int want = std::clamp((int)(b.tonnes * 2.0f), 8, 24);
        for (int tries = 0; tries < want * 40 && (int)f.craters.size() < want; ++tries) {
            sd = sd * 1664525u + 1013904223u;
            const int i = (int)((sd >> 8) % (unsigned)N);
            if (f.mask[(size_t)i] == 1 && !f.edge[(size_t)i]) f.craters.push_back(f.cellPos(i));
        }
    }

    f.px.assign((size_t)N, BLANK);
    Image im{f.px.data(), f.cw, f.ch, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    f.tex = LoadTextureFromImage(im);
    SetTextureFilter(f.tex, TEXTURE_FILTER_POINT);
    f.built = f.tex.id != 0;
}

// ── Playing it ──────────────────────────────────────────────────────────────

void Game::startBattleReplay() {
    if (m_replayBattles.empty() || !m_renderer) return;
    m_replayOfferT = 0.0f;
    m_replay = ReplayState{};
    m_replay.active = true;
    m_replay.camTarget = m_renderer->getCameraTarget();
    m_replay.camZoom = m_renderer->getZoom();
    replayFlyTo(0);
}

void Game::endBattleReplay() {
    if (!m_replay.active) return;
    m_replay.closing = true;
    if (m_renderer) {
        m_renderer->flyTo(m_replay.camTarget.x, m_replay.camTarget.y, m_replay.camZoom,
                          m_config.flySpeed);
        m_renderer->setPaused(false);
    }
}

void Game::replayFlyTo(int index) {
    if (index < 0 || index >= (int)m_replayBattles.size() || !m_renderer) return;
    m_replay.index = index;
    m_replay.t = 0.0f;
    const NotableBattle& b = m_replayBattles[(size_t)index];
    buildReplayField(index);
    auto it = m_provinceCenters.find(b.provinceId);
    if (it == m_provinceCenters.end() && b.kind != NotableBattle::AIR) return;
    Vector2 c = it != m_provinceCenters.end() ? it->second : b.target;
    // Framed on the province's own box: a radius is a guess at its shape.
    float span = 100.0f;
    if (b.provinceId > 0 && (size_t)b.provinceId < m_provinceBounds.size() &&
        m_provinceBounds[(size_t)b.provinceId].x1 >= m_provinceBounds[(size_t)b.provinceId].x0) {
        const PixelBox& pb = m_provinceBounds[(size_t)b.provinceId];
        span = (float)std::max(pb.x1 - pb.x0, pb.y1 - pb.y0) * 1.3f;
        c = {(pb.x0 + pb.x1) * 0.5f, (pb.y0 + pb.y1) * 0.5f};
    } else if (auto r = m_provinceRadius.find(b.provinceId); r != m_provinceRadius.end()) {
        span = r->second * 2.4f;
    }
    // A fight fed from several provinces is framed on all of them.
    if (g_field.built && g_field.index == index && !g_field.sources.empty()) {
        const float w = (float)g_field.cw * g_field.step, h = (float)g_field.ch * g_field.step;
        span = std::max(w, h) * 1.05f;
        c = {g_field.x0 + w * 0.5f, g_field.y0 + h * 0.5f};
    }
    if (b.kind == NotableBattle::AIR && b.airResult >= 2) { c = b.target; span = 120.0f; }
    // The province fills the frame; where the attack came from is in it when
    // it is near enough to be, and is otherwise off the edge it came from.
    Vector2 o{0, 0};
    bool haveO = b.hasOrigin;
    if (haveO) o = b.origin;
    else if (auto f = m_provinceCenters.find(b.fromProvince); b.fromProvince > 0 && f != m_provinceCenters.end()) {
        o = f->second;
        haveO = true;
    }
    if (haveO) {
        const float dx = o.x - c.x, dy = o.y - c.y;
        const float d = std::sqrt(dx * dx + dy * dy);
        // Only a near origin pulls the frame, and only a little: the province
        // is the subject, and the arrows come in from off the edge anyway.
        if (g_field.sources.empty() && std::fabs(dx) < m_provinces.getWidth() * 0.4f && d < span * 1.2f) {
            span = std::max(span, d * 0.9f);
            c = {c.x + dx * 0.15f, c.y + dy * 0.15f};
        }
    }
    // Inside the letterbox: 78% of the height is picture. The renderer's zoom
    // is not screen pixels to a map pixel (its 1.0 is its own base scale), so
    // that ratio is measured now and the zoom wanted is scaled from it.
    float pxPerZoom = 1.0f;
    {
        float ax = 0, ay = 0, bx2 = 0, by2 = 0;
        const Vector2 cam = m_renderer->getCameraTarget();
        if (m_renderer->pixelToScreen(cam.x, cam.y, ax, ay) != MapRenderer::Facing::Behind &&
            m_renderer->pixelToScreen(cam.x + 100.0f, cam.y, bx2, by2) != MapRenderer::Facing::Behind)
            pxPerZoom = std::max(1e-4f, std::hypot(bx2 - ax, by2 - ay) / 100.0f / std::max(1e-4f, m_renderer->getZoom()));
    }
    float zoom = std::min(m_screenW * 0.7f, m_screenH * 0.66f) / std::max(span, 1.0f) / pxPerZoom;
    const float minZoom = std::max(m_screenW / (float)std::max(1, m_provinces.getWidth()),
                                   m_screenH / (float)std::max(1, m_provinces.getHeight()));
    // Closer than the player can zoom: a province is the whole picture here.
    // Lifted for the replay only, and put back when it closes.
    const float replayMax = std::max(m_config.maxZoom, 16.0f);
    m_renderer->setMaxZoom(replayMax);
    zoom = std::clamp(zoom, minZoom, replayMax);
    g_fly = ReplayFly{c, zoom, span, 0.0f};
    m_renderer->flyTo(c.x, c.y, zoom, std::max(2.5f, m_config.flySpeed));
}

bool Game::updateBattleReplay() {
    const float dt = GetFrameTime();
    if (!g_demo.started && !g_demo.dir) {
        static const char* d = OD_ENV("OD_REPLAY_DEMO");
        g_demo.dir = d;
    }
    if (g_demo.dir && !g_demo.started && !m_replay.active) {
        if (++g_demo.frames < 90) return false;   // let the map settle and draw
        if (m_replayBattles.empty()) {
            if (++g_demo.turns > 6) {
                printf("REPLAYDEMO no close battle in 6 turns\n");
                m_running = false;
                return true;
            }
            processTurn();
            m_turnState = TURN_NORMAL;
            flushMapRepaint();
            m_popupQueue.clear();
            printf("REPLAYDEMO turn %d: %d close battle(s)\n", m_turnNumber, (int)m_replayBattles.size());
            for (const auto& b : m_replayBattles)
                printf("REPLAYDEMO   pid=%d atk=%d def=%d atkPower=%.0f defPower=%.0f margin=%.3f men=%lld+%lld lost=%lld/%lld round=%d captured=%d\n",
                       b.provinceId, b.attackerCid, b.defenderCid, b.atkPower, b.defPower, b.margin(),
                       b.atkTotal(), b.defTotal(), b.atkLosses, b.defLosses, b.round, (int)b.captured);
            fflush(stdout);
            // OD_REPLAY_DEMO_KIND=landing|paradrop|air recasts the picked battles
            // as that kind, so its scene can be looked at without waiting for one
            // in play. A check of the drawing only: these numbers are made up.
            static const char* kind = OD_ENV("OD_REPLAY_DEMO_KIND");
            if (kind && !m_replayBattles.empty()) {
                const std::string k = kind;
                for (NotableBattle& b : m_replayBattles) {
                    auto c = m_provinceCenters.find(b.provinceId);
                    auto from = m_provinceCenters.find(b.fromProvince);
                    if (c == m_provinceCenters.end()) continue;
                    const Vector2 o = from != m_provinceCenters.end() ? from->second
                                                                      : Vector2{c->second.x - 40, c->second.y + 20};
                    if (k == "multi") {
                        // Fed from every neighbour the attacker holds.
                        b.fromProvinces.clear();
                        if (b.fromProvince > 0) b.fromProvinces.push_back(b.fromProvince);
                        if (auto nb = m_provinceNeighbors.find(b.provinceId); nb != m_provinceNeighbors.end())
                            for (int p : nb->second) {
                                const Province* pp = m_provinces.getProvinceById(p);
                                if (pp && pp->countryId == b.attackerCid && p != b.fromProvince && b.fromProvinces.size() < 4)
                                    b.fromProvinces.push_back(p);
                            }
                        printf("REPLAYDEMO multi: province %d fed from %zu\n", b.provinceId, b.fromProvinces.size());
                        continue;
                    }
                    if (k == "air") {
                        b.kind = NotableBattle::AIR;
                        b.origin = {c->second.x + (o.x - c->second.x) * 4, c->second.y + (o.y - c->second.y) * 4};
                        b.hasOrigin = true;
                        b.target = c->second;
                        b.planesOut = 12; b.planesLost = 6; b.intercepted = true; b.interceptorsLost = 2;
                        b.airResult = 1; b.tonnes = 8; b.troopsKilled = b.defLosses;
                        b.atkPower = 6; b.defPower = 6;
                    } else if (k == "paradrop") {
                        b.kind = NotableBattle::PARADROP;
                        b.origin = {c->second.x + (o.x - c->second.x) * 4, c->second.y + (o.y - c->second.y) * 4};
                        b.hasOrigin = true;
                    } else if (k == "landing") {
                        // The nearest sea to the province's middle.
                        const int MW = m_provinces.getWidth(), MH = m_provinces.getHeight();
                        const int lsW = m_landSea.getWidth(), lsH = m_landSea.getHeight();
                        bool found = false;
                        for (int r = 4; r < 400 && !found; r += 3)
                            for (int a = 0; a < 48 && !found; ++a) {
                                const int x = (int)(c->second.x + r * std::cos(a * kPi / 24));
                                const int y = (int)(c->second.y + r * std::sin(a * kPi / 24));
                                if (x < 0 || y < 0 || x >= MW || y >= MH) continue;
                                if (!m_landSea.isLand((int)((long long)x * lsW / MW), (int)((long long)y * lsH / MH))) {
                                    b.origin = {(float)x, (float)y};
                                    found = true;
                                }
                            }
                        if (!found) continue;
                        b.kind = NotableBattle::LANDING;
                        b.hasOrigin = true;
                        b.shipType = "boat";
                    }
                }
            }
            return true;
        }
        // Let the offer banner be seen and photographed before taking it up.
        // The offer's own timer below must run, or it never fades in.
        if (m_replayOfferT > 0.0f && !g_demo.offerShot) {
            ++g_demo.offerFrames;
        } else {
            g_demo.started = true;
            startBattleReplay();
            return true;
        }
    }
    if (g_demo.dir && g_demo.started && !m_replay.active && g_demo.view < 2) {
        if (g_demo.viewFrames == 0) {
            m_activeViewTab = g_demo.view == 0 ? 5 : 6;
            if (auto c = m_provinceCenters.find(g_demo.lookAt); c != m_provinceCenters.end() && m_renderer)
                m_renderer->flyTo(c->second.x, c->second.y, 3.0f, 8.0f);
        }
        ++g_demo.viewFrames;   // drawBattleReplayUI takes the picture at 90
        return false;
    }
    if (g_demo.dir && g_demo.started && !m_replay.active) {
        printf("REPLAYDEMO done, %d frames written\n", g_demo.shot);
        fflush(stdout);
        m_running = false;
        return true;
    }
    if (!m_replay.active) {
        if (updateBattleSummary()) return true;
        if (m_replayOfferT <= 0.0f || m_paused) return false;
        m_replayOfferT -= dt;
        if (IsKeyPressed(KEY_B)) { startBattleReplay(); return true; }
        // The banner's two buttons. Geometry shared with the draw below.
        const float w = 440.0f, h = 46.0f;
        const Rectangle box{(m_screenW - w) / 2.0f, 58.0f, w, h};
        const Rectangle watch{box.x + box.width - 150.0f, box.y + 8.0f, 104.0f, h - 16.0f};
        const Rectangle close{box.x + box.width - 38.0f, box.y + 11.0f, 26.0f, h - 22.0f};
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            const Vector2 m = GetMousePosition();
            if (CheckCollisionPointRec(m, watch)) { startBattleReplay(); return true; }
            if (CheckCollisionPointRec(m, close)) {
                m_replayOfferT = 0.0f;
                Audio::get().playSfx("click_light");
                return true;
            }
            if (CheckCollisionPointRec(m, box)) return true;   // the banner, not the map
        }
        return false;
    }

    // The film has the input. The map does not pan or select under it.
    if (m_renderer) {
        const bool globe = m_renderer->viewMode() == MapRenderer::ViewMode::Globe;
        // A paused renderer still flies on the flat map; the globe's flight is
        // gated on it, so there the map stays live and a drag just ends the
        // glide early.
        m_renderer->setPaused(!globe);
        m_renderer->update(dt);
    }
    if (m_replay.closing) {
        m_replay.bars -= dt * 2.5f;
        if (m_replay.bars <= 0.0f) {
            m_replay = ReplayState{};
            m_replayBattles.clear();
            freeReplayField();
            if (m_renderer) m_renderer->setMaxZoom(m_config.maxZoom);
            if (m_renderer) m_renderer->setPaused(false);
        }
        return true;
    }
    m_replay.bars = std::min(1.0f, m_replay.bars + dt * 2.5f);
    const float before = m_replay.t;
    bool hold = false;
    if (m_replay.t <= 0.0f && g_fly.waited < 2.5f && m_renderer) {
        const Vector2 cam = m_renderer->getCameraTarget();
        hold = std::fabs(m_renderer->getZoom() - g_fly.zoom) > 0.12f * g_fly.zoom ||
               std::hypot(cam.x - g_fly.at.x, cam.y - g_fly.at.y) > 0.15f * g_fly.span;
        g_fly.waited += dt;
    }
    if (!hold) m_replay.t += dt;
    // Sound on the clash and on the stamp, once each.
    if (before < 2.6f && m_replay.t >= 2.6f) Audio::get().playSfx("light_artillery", 0.35f);
    if (before < 6.1f && m_replay.t >= 6.1f) Audio::get().playSfx("heavy_artillery", 0.30f);

    const bool next = IsKeyPressed(KEY_SPACE) || IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_RIGHT) ||
                      IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    if (IsKeyPressed(KEY_ESCAPE)) { endBattleReplay(); return true; }
    if ((next && m_replay.t > 0.4f) || m_replay.t >= kBattleSecs) {
        if (m_replay.index + 1 < (int)m_replayBattles.size()) replayFlyTo(m_replay.index + 1);
        else endBattleReplay();
    }
    return true;
}

// ── Drawing it ──────────────────────────────────────────────────────────────

void Game::drawBattleReplayUI() {
    if (g_demo.dir && g_demo.started && !m_replay.active && g_demo.view < 2 && g_demo.viewFrames >= 90) {
        rlDrawRenderBatchActive();
        Image im = LoadImageFromScreen();
        const std::string path = std::string(g_demo.dir) + (g_demo.view == 0 ? "army.png" : "navy.png");
        ExportImage(im, path.c_str());
        UnloadImage(im);
        printf("REPLAYDEMO frame %s\n", path.c_str());
        ++g_demo.view;
        g_demo.viewFrames = 0;
    }
    if (m_currentScreen != SCREEN_PLAYING) return;
    const float W = (float)m_screenW, H = (float)m_screenH;

    if (!m_replay.active) {
        if (m_replayOfferT <= 0.0f || m_replayBattles.empty()) return;
        // The offer: a banner under the top bar, fading for its last second.
        const float a = clamp01(m_replayOfferT) * clamp01((14.0f - m_replayOfferT) * 4.0f);
        const float w = 440.0f, h = 46.0f;
        const Rectangle box{(W - w) / 2.0f, 58.0f, w, h};
        DrawRectangleRounded(box, 0.3f, 8, withAlpha(Color{22, 24, 32, 255}, 0.94f * a));
        DrawRectangleRoundedLines(box, 0.3f, 8, withAlpha(Color{200, 170, 90, 255}, 0.8f * a));
        // Crossed swords, drawn: no font carries the glyph everywhere.
        const Vector2 sw{box.x + 26.0f, box.y + h / 2};
        const Color gold = withAlpha(Color{225, 195, 110, 255}, a);
        DrawLineEx({sw.x - 9, sw.y + 9}, {sw.x + 9, sw.y - 9}, 3.0f, gold);
        DrawLineEx({sw.x - 9, sw.y - 9}, {sw.x + 9, sw.y + 9}, 3.0f, gold);
        DrawLineEx({sw.x - 11, sw.y + 4}, {sw.x - 4, sw.y + 11}, 2.0f, gold);
        DrawLineEx({sw.x + 11, sw.y + 4}, {sw.x + 4, sw.y + 11}, 2.0f, gold);
        const int n = (int)m_replayBattles.size();
        const std::string msg = n == 1 ? std::string(T("A close battle this turn"))
                                       : std::string(TextFormat(T("%d close battles this turn"), n));
        DrawText(msg.c_str(), (int)box.x + 48, (int)(box.y + h / 2 - 9), 18,
                 withAlpha(RAYWHITE, a));
        const Rectangle watch{box.x + box.width - 150.0f, box.y + 8.0f, 104.0f, h - 16.0f};
        const bool hover = CheckCollisionPointRec(GetMousePosition(), watch);
        DrawRectangleRounded(watch, 0.4f, 6, withAlpha(hover ? Color{205, 170, 80, 255}
                                                              : Color{170, 140, 60, 255}, a));
        const std::string wl = T("Watch (B)");
        DrawText(wl.c_str(), (int)(watch.x + (watch.width - MeasureText(wl.c_str(), 16)) / 2),
                 (int)(watch.y + watch.height / 2 - 8), 16, withAlpha(Color{20, 18, 12, 255}, a));
        const Rectangle close{box.x + box.width - 38.0f, box.y + 11.0f, 26.0f, h - 22.0f};
        const Vector2 cc{close.x + close.width / 2, close.y + close.height / 2};
        const Color xc = withAlpha(CheckCollisionPointRec(GetMousePosition(), close)
                                       ? RAYWHITE : Color{150, 150, 160, 255}, a);
        DrawLineEx({cc.x - 6, cc.y - 6}, {cc.x + 6, cc.y + 6}, 2.0f, xc);
        DrawLineEx({cc.x - 6, cc.y + 6}, {cc.x + 6, cc.y - 6}, 2.0f, xc);
        if (g_demo.dir && !m_replay.active && !g_demo.offerShot && g_demo.offerFrames >= 45) {
            rlDrawRenderBatchActive();
            Image im = LoadImageFromScreen();
            const std::string path = std::string(g_demo.dir) + "offer.png";
            ExportImage(im, path.c_str());
            UnloadImage(im);
            printf("REPLAYDEMO frame %s\n", path.c_str());
            g_demo.offerShot = true;
        }
        return;
    }

    if (m_replay.index >= (int)m_replayBattles.size()) return;
    const NotableBattle& b = m_replayBattles[(size_t)m_replay.index];
    const float t = m_replay.closing ? kBattleSecs : m_replay.t;
    const float bars = easeOut(m_replay.bars);
    const float barH = H * 0.11f * bars;

    // The world steps back: the HUD under a veil, the fight on top of it.
    DrawRectangle(0, 0, (int)W, (int)H, withAlpha(BLACK, 0.5f * bars));

    const Color aCol = b.attackerColor;
    Color dCol = b.defenderColor;
    {
        // Two neighbours in near-identical colours -- a rebel state keeps its
        // parent's hue -- would make one side of the bar indistinguishable from
        // the other. Push the defender away in brightness until they part.
        const int dr = aCol.r - dCol.r, dg = aCol.g - dCol.g, db = aCol.b - dCol.b;
        if (dr * dr + dg * dg + db * db < 90 * 90) {
            const float lum = 0.299f * dCol.r + 0.587f * dCol.g + 0.114f * dCol.b;
            dCol = lum > 110.0f ? shade(dCol, 0.45f)
                                : Color{(unsigned char)(dCol.r + (255 - dCol.r) * 0.6f),
                                        (unsigned char)(dCol.g + (255 - dCol.g) * 0.6f),
                                        (unsigned char)(dCol.b + (255 - dCol.b) * 0.6f), 255};
        }
    }

    auto toScreen = [&](Vector2 wp, Vector2& out) {
        float sx = 0, sy = 0;
        if (!m_renderer || m_renderer->pixelToScreen(wp.x, wp.y, sx, sy) == MapRenderer::Facing::Behind)
            return false;
        out = {sx, sy};
        return true;
    };

    // ── On the map: the province itself, as a battle map ──
    //
    // The province's own shape, lifted out of the darkened world: the
    // defender's colour, and the attacker's, hatched, spreading in from where
    // the attack came -- across a border, up from a beach, out from a drop
    // zone -- as far as the front has got, the front a bright line through it.
    // Arrows carry the attack up to the front; the men stand either side of it
    // on lanes walked through the real shape, and the fallen stay where they
    // fell. An air raid is the province under the bombers instead.
    ReplayField& f = g_field;
    const bool air = b.kind == NotableBattle::AIR;
    if (!m_replay.closing && f.index == m_replay.index) {
        const FrontPath fp = frontPathOf(b);
        const float appear = easeOut(phase(t, 0.15f, 0.9f));
        const float icon = std::clamp(std::min(W, H) * 0.024f, 11.0f, 26.0f);
        // Screen pixels to a map pixel, here: what turns spacing on screen into
        // distance through the province.
        float scale = 1.0f;
        {
            Vector2 a{}, c{};
            if (toScreen(f.centre, a) && toScreen({f.centre.x + 10.0f, f.centre.y}, c))
                scale = std::max(0.01f, std::hypot(c.x - a.x, c.y - a.y) / 10.0f);
        }
        const float spacingD = icon * 1.15f / scale, gapD = icon * 0.75f / scale;
        const float approachD = icon * 3.0f / scale;
        const float frontD = air ? -1.0f : frontAt(fp, t) * f.maxD;
        const bool fighting = !air && t >= kFightFrom - 0.25f;

        // How much the front surges: nothing while the columns come up, most
        // in the thick of it, settling as it ends.
        const float surge = air ? 0.0f : phase(t, kFightFrom - 0.2f, kFightFrom + 0.6f) *
                                         (1.0f - 0.7f * phase(t, kFightTo - 0.6f, kFightTo + 0.4f));

        // The province, filled; the provinces it was attacked from, beside it.
        if (f.built) {
            const float lineW = 1.25f * f.step;
            const Color edgeC{16, 16, 20, (unsigned char)(235 * appear)};
            const Color lineC{250, 240, 205, (unsigned char)(255 * appear)};
            const Color aHi = withAlpha(aCol, 0.88f * appear), aLo = withAlpha(shade(aCol, 0.72f), 0.88f * appear);
            const Color dFill = withAlpha(dCol, 0.70f * appear);
            const Color sFill = withAlpha(shade(aCol, 0.85f), 0.55f * appear);
            // Who holds each cell; the front is drawn where that changes hands,
            // so it is the same width on open ground and in the hills.
            static std::vector<uint8_t> held;
            held.assign(f.px.size(), 0);
            if (!air)
                for (size_t i = 0; i < f.px.size(); ++i)
                    if (f.mask[i] == 1 && f.dist[i] >= 0.0f && frontD > 0.0f)
                        held[i] = f.dist[i] < frontD + wobble(f, f.ph[i], t, surge) ? 1 : 0;
            auto onFront = [&](size_t i) {
                const int cx = (int)(i % f.cw), cy = (int)(i / f.cw);
                for (int oy = -1; oy <= 1; ++oy)
                    for (int ox = -1; ox <= 1; ++ox) {
                        const int nx = cx + ox, ny = cy + oy;
                        if (nx < 0 || ny < 0 || nx >= f.cw || ny >= f.ch) continue;
                        const size_t n = (size_t)(ny * f.cw + nx);
                        if (f.mask[n] == 1 && held[n] != held[i]) return true;
                    }
                return false;
            };
            (void)lineW;
            for (size_t i = 0; i < f.px.size(); ++i) {
                const uint8_t m = f.mask[i];
                if (!m) { f.px[i] = BLANK; continue; }
                if (f.edge[i]) { f.px[i] = edgeC; continue; }
                if (m == 2) { f.px[i] = sFill; continue; }
                if (fighting && onFront(i)) f.px[i] = lineC;
                else if (held[i])
                    f.px[i] = (((i % f.cw) + (i / f.cw)) / 3) % 2 ? aHi : aLo;   // hatched, as on a war map
                else f.px[i] = dFill;
            }
            UpdateTexture(f.tex, f.px.data());
            Vector2 tl{}, tr{}, bl{}, br{};
            const float X1 = f.x0 + (float)f.cw * f.step, Y1 = f.y0 + (float)f.ch * f.step;
            if (toScreen({(float)f.x0, (float)f.y0}, tl) && toScreen({X1, (float)f.y0}, tr) &&
                toScreen({(float)f.x0, Y1}, bl) && toScreen({X1, Y1}, br)) {
                rlSetTexture(f.tex.id);
                rlBegin(RL_QUADS);
                rlColor4ub(255, 255, 255, 255);
                rlTexCoord2f(0, 0); rlVertex2f(tl.x, tl.y);
                rlTexCoord2f(0, 1); rlVertex2f(bl.x, bl.y);
                rlTexCoord2f(1, 1); rlVertex2f(br.x, br.y);
                rlTexCoord2f(1, 0); rlVertex2f(tr.x, tr.y);
                rlEnd();
                rlSetTexture(0);
            }
        }

        if (!air && !f.lanes.empty()) {
            const int L = (int)f.lanes.size();
            // A point `s` map pixels along a lane, its men spread across their
            // sector near the entry, where every lane of a column meets.
            auto onLane = [&](int lane, float sAlong, float side = 0.0f) {
                const ReplayField::Lane& ln = f.lanes[(size_t)lane];
                Vector2 p = lanePos(ln, sAlong);
                const Vector2 across{-ln.out.y, ln.out.x};
                const float nearIn = clamp01(1.0f - std::max(0.0f, sAlong) / (0.3f * std::max(1.0f, ln.s.back())));
                const float off = (ln.fan * nearIn + side) * icon * 1.05f / scale;
                p.x += across.x * off;
                p.y += across.y * off;
                Vector2 sp{};
                if (!toScreen(p, sp)) sp = {-9999, -9999};
                return sp;
            };
            auto frontOn = [&](int lane, float tt) {
                const float fe = frontAt(fp, tt) * f.maxD;
                const float sg = phase(tt, kFightFrom - 0.2f, kFightFrom + 0.6f) *
                                 (1.0f - 0.7f * phase(tt, kFightTo - 0.6f, kFightTo + 0.4f));
                return frontS(f, f.lanes[(size_t)lane], fe, tt, sg);
            };
            // Before the fight: coming in. Overland they march up; from the sea
            // they come off the hulls; from the air they come down under silk.
            const bool landing = b.kind == NotableBattle::LANDING, drop = b.kind == NotableBattle::PARADROP;
            const float arrive = landing ? phase(t, 1.0f, 1.35f) : drop ? phase(t, 0.9f, 1.2f) : 1.0f;
            const Vector2 across{-f.outward.y, f.outward.x};

            if (landing) {
                // The hulls, sailing in to stand off the beach.
                const Vector2 out0 = {f.entry.x + f.outward.x * (approachD * 3.5f), f.entry.y + f.outward.y * (approachD * 3.5f)};
                const Vector2 out1 = {f.entry.x + f.outward.x * (approachD * 1.6f), f.entry.y + f.outward.y * (approachD * 1.6f)};
                const float k = easeOut(phase(t, 0.2f, 1.2f));
                for (int s2 = -1; s2 <= 1; ++s2) {
                    const Vector2 mp{out0.x + (out1.x - out0.x) * k + across.x * s2 * icon * 1.6f / scale,
                                     out0.y + (out1.y - out0.y) * k + across.y * s2 * icon * 1.6f / scale};
                    Vector2 sp{};
                    if (toScreen(mp, sp))
                        od::army::drawShipHull(b.shipType.empty() ? std::string("boat") : b.shipType, sp, icon * 1.1f,
                                               aCol, appear);
                }
            }
            if (drop) {
                // The transports, from their airfield over the drop zone and on.
                Vector2 zs{};
                if (toScreen(f.entry, zs)) {
                    Vector2 bs{};
                    Vector2 dirP = (b.hasOrigin && toScreen(b.origin, bs)) ? norm({zs.x - bs.x, zs.y - bs.y}) : Vector2{1, 0};
                    if (dirP.x == 0.0f && dirP.y == 0.0f) dirP = {1, 0};
                    const Vector2 from{zs.x - dirP.x * W * 0.6f, zs.y - dirP.y * W * 0.6f};
                    const Vector2 to{zs.x + dirP.x * W * 0.6f, zs.y + dirP.y * W * 0.6f};
                    const float k = phase(t, 0.2f, 2.0f);
                    const float hd = std::atan2(dirP.x, -dirP.y);
                    if (k > 0.0f && k < 1.0f)
                        for (int s2 = -1; s2 <= 1; ++s2) {
                            const Vector2 p{from.x + (to.x - from.x) * k - dirP.y * s2 * icon * 1.4f - dirP.x * std::abs(s2) * icon,
                                            from.y + (to.y - from.y) * k + dirP.x * s2 * icon * 1.4f - dirP.y * std::abs(s2) * icon};
                            od::army::drawPlane({p.x + 2, p.y + 3}, icon * 0.1f, hd, withAlpha(BLACK, 0.35f));
                            od::army::drawPlane(p, icon * 0.1f, hd, aCol);
                        }
                }
            }

            // The arrows: one per column, out of the province it came from and
            // up to wherever the front stands on its lane.
            if (t > 0.5f) {
                const float grow = easeOut(phase(t, 0.5f, kFightFrom));
                for (int lane = 0; lane < L; ++lane) {
                    const ReplayField::Lane& ln = f.lanes[(size_t)lane];
                    if (!ln.arrow || drop) continue;   // paratroopers come down where they fight
                    const float s0 = landing ? -approachD * 1.2f : -approachD * 1.6f;
                    const float s1 = std::max(s0 + 1.0f, s0 + (frontOn(lane, t) - gapD * 0.4f - s0) * grow);
                    const float side = ln.shareArrow ? -0.9f : 0.0f;
                    std::vector<Vector2> pts;
                    const int n = 28;
                    for (int k = 0; k <= n; ++k) {
                        const Vector2 sp = onLane(lane, s0 + (s1 - s0) * k / n, side);
                        if (sp.x > -9000) pts.push_back(sp);
                    }
                    drawArrow(pts, icon * 0.38f, withAlpha(aCol, 0.92f * appear),
                              withAlpha(shade(aCol, 0.35f), 0.9f * appear));
                }
            }

            // The men. Attackers take the lanes the arrows leave free; the
            // defenders hold every lane.
            auto side = [&](bool attacker, const long long* men, long long total, long long lost, Color col) {
                std::vector<int> lanes;
                for (int l = 0; l < L; ++l)
                    if (!attacker || !f.lanes[(size_t)l].arrow || f.lanes[(size_t)l].shareArrow) lanes.push_back(l);
                if (lanes.empty()) return;
                const int ranks = attacker ? 3 : 2;
                const int nIcons = std::min(36, (int)lanes.size() * ranks);
                const std::vector<int> kinds = iconKinds(men, nIcons);
                const int fallen = total > 0
                    ? std::min(nIcons, (int)std::lround(nIcons * (double)std::min(lost, total) / (double)total)) : 0;
                const bool routed = attacker ? !fp.atkWins : (fp.atkWins && b.captured);
                const float rout = routed ? phase(t, 5.4f, 6.8f) : 0.0f;
                auto order = [&](int i) {
                    const unsigned hsh = (unsigned)(i * 2654435761u) ^ (unsigned)(fp.seed * 1000.0f) ^ (attacker ? 0x9e37u : 0x7f4au);
                    return (float)((hsh >> 8) % 1000) / 1000.0f * 0.7f + (float)(i / (int)lanes.size()) / ranks * 0.3f;
                };
                auto ddAt = [&](int lane, int r, float tt) {
                    const float fr = frontOn(lane, tt);
                    float dd = attacker ? fr - gapD - r * spacingD : fr + gapD + r * spacingD;
                    if (attacker && !landing && !drop) dd -= (1.0f - phase(tt, 0.3f, kFightFrom)) * approachD;
                    if (attacker && drop) dd = std::max(dd, -gapD);
                    return dd;
                };
                const float menSide = 0.0f;
                for (int i = 0; i < (int)kinds.size(); ++i) {
                    const int r = i / (int)lanes.size(), lane = lanes[(size_t)(i % (int)lanes.size())];
                    const float sd = (attacker && f.lanes[(size_t)lane].shareArrow) ? 0.9f : menSide;
                    int before = 0;
                    const float oi = order(i);
                    for (int j = 0; j < (int)kinds.size(); ++j)
                        if (j != i && (order(j) < oi || (order(j) == oi && j < i))) ++before;
                    const bool dies = before < fallen;
                    const float tDie = kFightFrom + 0.3f + (kFightTo - kFightFrom - 0.6f) *
                                                        (fallen > 0 ? (before + 0.5f) / (float)fallen : 0.0f);
                    if (dies && t >= tDie) {
                        const Vector2 p = onLane(lane, ddAt(lane, r, tDie), sd);
                        drawTrooper(kinds[(size_t)i], {p.x, p.y + icon * 0.2f}, icon * 0.8f,
                                    Color{100, 100, 100, 255}, 0.0f, 0.55f * appear);
                        continue;
                    }
                    float dd = ddAt(lane, r, t);
                    dd += (attacker ? -1.0f : 1.0f) * rout * 3.0f * spacingD;
                    // EACH KIND FIGHTS ITS OWN WAY. Armour and assault troops
                    // stand forward of the line, militia hang back behind it;
                    // display only, the result is the resolver's.
                    const int kind = kinds[(size_t)i];
                    static constexpr float kLead[TROOP_TYPE_COUNT] = {0.0f, -0.35f, 0.3f, 0.45f, 0.0f};
                    const float lead = kLead[(kind >= 0 && kind < (int)TROOP_TYPE_COUNT) ? kind : 0] *
                                       std::min(spacingD, gapD) * (1.0f - rout);
                    dd += (attacker ? 1.0f : -1.0f) * lead;
                    Vector2 p = onLane(lane, dd, sd);
                    if (kind == TROOP_MECHANISED) {
                        // Armour rolls rather than marches, and kicks up dust behind it.
                        const Vector2 back = onLane(lane, dd + (attacker ? -1.0f : 1.0f) * spacingD * 0.6f, sd);
                        for (int d = 0; d < 3; ++d) {
                            const float ph = std::fmod(t * 1.7f + d * 0.33f + i * 0.21f, 1.0f);
                            const Vector2 q{p.x + (back.x - p.x) * ph, p.y + (back.y - p.y) * ph - icon * 0.1f * ph};
                            DrawCircleV(q, icon * (0.12f + 0.22f * ph),
                                        withAlpha(Color{170, 150, 120, 255}, 0.35f * (1.0f - ph) * appear * arrive));
                        }
                    } else if (kind == TROOP_MILITIA) {
                        p.y += std::sin(t * 11.0f + i * 2.1f) * icon * 0.08f;   // unsteady
                        p.x += std::sin(t * 5.0f + i * 0.7f) * icon * 0.05f;
                    } else {
                        p.y += std::sin(t * 8.0f + i * 1.3f) * icon * 0.05f;
                    }
                    if (kind == TROOP_ASSAULT && t > kFightFrom && t < kFightTo && rout == 0.0f) {
                        // Firing as they go: a flash at the bayonet now and then.
                        const float f2 = std::fmod(t * 3.0f + i * 0.37f, 1.0f);
                        if (f2 < 0.18f) {
                            const Vector2 ahead = onLane(lane, dd + (attacker ? 1.0f : -1.0f) * spacingD, sd);
                            const float dir = ahead.x >= p.x ? 1.0f : -1.0f;
                            DrawCircleV({p.x + dir * icon * 0.75f, p.y - icon * 0.2f}, icon * 0.16f,
                                        withAlpha(Color{255, 220, 120, 255}, (1.0f - f2 / 0.18f) * appear));
                        }
                    }
                    float a = appear * (1.0f - rout * 0.85f);
                    if (attacker) {
                        a *= arrive;
                        if (drop && arrive < 1.0f) {
                            // Under a canopy, coming down.
                            const float up = (1.0f - arrive) * icon * 3.0f;
                            p.y -= up;
                            if (kind != TROOP_PARATROOPER) {   // their own glyph already wears one
                                DrawCircleSector({p.x, p.y - icon * 0.9f}, icon * 0.75f, 180, 360, 12,
                                                 withAlpha(RAYWHITE, 0.9f * appear));
                                DrawLineEx({p.x - icon * 0.7f, p.y - icon * 0.9f}, {p.x, p.y - icon * 0.2f}, 1.0f,
                                           withAlpha(RAYWHITE, 0.7f * appear));
                                DrawLineEx({p.x + icon * 0.7f, p.y - icon * 0.9f}, {p.x, p.y - icon * 0.2f}, 1.0f,
                                           withAlpha(RAYWHITE, 0.7f * appear));
                            }
                            a = appear;
                        }
                    }
                    if (a > 0.01f) drawTrooper(kinds[(size_t)i], p, icon, col, 0.0f, a);
                }
            };
            side(false, b.defMen, b.defTotal(), b.defLosses, dCol);
            side(true, b.atkMen, b.atkTotal(), b.atkLosses, aCol);

            // Fire along the front, fiercest on the lanes where it is moving.
            const float clashOn = phase(t, kFightFrom, kFightFrom + 0.3f) * (1.0f - phase(t, kFightTo - 0.2f, kFightTo + 0.3f));
            if (clashOn > 0.0f) {
                for (int k = 0; k < L * 2; ++k) {
                    const int lane = k % L;
                    const float speed = std::fabs(frontOn(lane, t + 0.05f) - frontOn(lane, t - 0.05f)) * 10.0f /
                                        std::max(1.0f, f.lanes[(size_t)lane].s.back()) * 4.0f;
                    const float clash = clashOn * std::min(1.0f, 0.35f + speed);
                    const float ph = std::fmod(t * 2.7f + k * 0.41f, 1.0f);
                    const Vector2 p = onLane(lane, frontOn(lane, t) + ((k / L) ? 0.4f : -0.4f) * gapD);
                    DrawCircleV(p, icon * (0.1f + 0.35f * ph), withAlpha(Color{255, 220, 140, 255}, (1.0f - ph) * 0.8f * clash));
                    DrawCircleV(p, icon * 0.08f, withAlpha(Color{255, 255, 230, 255}, (1.0f - ph) * clash));
                }
            }
        }

        if (air) {
            // ── An air raid ──
            Vector2 T{W / 2, H / 2};
            toScreen(b.target, T);
            Vector2 B{};
            const bool haveB = b.hasOrigin && toScreen(b.origin, B);
            const float reach = std::min(W, H) * 0.55f;
            Vector2 dir = haveB ? norm({T.x - B.x, T.y - B.y}) : norm({1.0f, 0.35f});
            if (dir.x == 0.0f && dir.y == 0.0f) dir = {1, 0};
            if (!haveB || std::hypot(T.x - B.x, T.y - B.y) > reach) B = {T.x - dir.x * reach, T.y - dir.y * reach};
            const Vector2 perp{-dir.y, dir.x};
            const float u = icon * 0.1f;
            const int nIcons = std::clamp(b.planesOut, 3, 9);
            const int nLost = b.planesLost > 0
                ? std::clamp((int)std::lround((double)nIcons * b.planesLost / std::max(1, b.planesOut)), 1, nIcons - 1) : 0;
            const float ov = std::hypot(T.x - B.x, T.y - B.y) * 0.35f, turnR = icon * 2.2f;
            auto planeAt = [&](int i, float tt) {
                const int sd = (i % 2 == 0) ? 1 : -1, row = (i + 1) / 2;
                const Vector2 slot{-dir.x * row * icon * 1.1f + perp.x * sd * row * icon * 0.9f,
                                   -dir.y * row * icon * 1.1f + perp.y * sd * row * icon * 0.9f};
                const Vector2 far{T.x + dir.x * ov, T.y + dir.y * ov};
                Vector2 p;
                if (tt < 3.4f) {
                    const float k = smooth01(phase(tt, 0.3f, 3.4f));
                    p = {B.x + (far.x - B.x) * k, B.y + (far.y - B.y) * k};
                } else if (tt < 4.3f) {
                    const float a = phase(tt, 3.4f, 4.3f) * kPi;
                    const Vector2 c{far.x + perp.x * turnR, far.y + perp.y * turnR};
                    p = {c.x - perp.x * turnR * std::cos(a) + dir.x * turnR * std::sin(a),
                         c.y - perp.y * turnR * std::cos(a) + dir.y * turnR * std::sin(a)};
                } else {
                    const float k = smooth01(phase(tt, 4.3f, 7.2f));
                    const Vector2 s0{far.x + perp.x * 2 * turnR, far.y + perp.y * 2 * turnR};
                    const Vector2 s1{B.x + perp.x * 2 * turnR, B.y + perp.y * 2 * turnR};
                    p = {s0.x + (s1.x - s0.x) * k, s0.y + (s1.y - s0.y) * k};
                }
                return Vector2{p.x + slot.x, p.y + slot.y};
            };
            auto heading = [&](const std::function<Vector2(float)>& at, float tt) {
                const Vector2 a = at(tt), c = at(tt + 0.03f);
                return std::atan2(c.x - a.x, -(c.y - a.y));
            };
            auto fallingPlane = [&](Vector2 p0, float hd, float since, Color col) {
                const float k = clamp01(since / 1.3f);
                const Vector2 fw{std::sin(hd), -std::cos(hd)};
                const Vector2 p{p0.x + fw.x * k * icon * 1.6f, p0.y + fw.y * k * icon * 1.6f + k * k * icon * 2.5f};
                DrawLineEx(p0, p, 2.0f, withAlpha(Color{90, 90, 90, 255}, 0.6f * (1.0f - k)));
                if (since < 0.3f) DrawCircleV(p0, icon * (0.3f + since * 2.0f), withAlpha(Color{255, 190, 90, 255}, 1.0f - since / 0.3f));
                od::army::drawPlane(p, u * (1.0f - 0.4f * k), hd + k * 7.0f,
                                    withAlpha(Color{(unsigned char)(col.r / 2 + 50), (unsigned char)(col.g / 2 + 50), (unsigned char)(col.b / 2 + 50), 255},
                                              1.0f - k));
            };

            // The target: the province under the raid, or the ship at sea.
            if (b.airResult >= 2) {
                const float sink = b.airResult == 3 ? phase(t, 4.4f, 6.2f) : 0.0f;
                od::army::drawShipHull(b.shipType, T, icon * 1.4f * (1.0f - 0.35f * sink),
                                       sink > 0 ? Color{110, 110, 115, 255} : dCol, appear * (1.0f - sink));
                for (int k = 0; k < 8; ++k) {
                    const float tk = 2.8f + k * 0.17f;
                    const float ph = phase(t, tk, tk + 0.7f);
                    if (ph <= 0.0f || ph >= 1.0f) continue;
                    const Vector2 p{T.x + std::sin(k * 2.1f) * icon * 1.6f, T.y + std::cos(k * 1.7f) * icon * 1.2f};
                    DrawCircleLines((int)p.x, (int)p.y, icon * (0.2f + 0.8f * ph), withAlpha(RAYWHITE, 1.0f - ph));
                    if (k % 3 == 0) DrawCircleV(T, icon * 0.5f * (1.0f - ph), withAlpha(Color{255, 180, 80, 255}, 1.0f - ph));
                }
            } else {
                for (size_t k = 0; k < f.craters.size(); ++k) {
                    const float tk = 2.7f + (float)k * 1.5f / (float)std::max<size_t>(1, f.craters.size());
                    if (t < tk) continue;
                    Vector2 p{};
                    if (!toScreen(f.craters[k], p)) continue;
                    DrawCircleV(p, icon * 0.32f, withAlpha(Color{25, 20, 18, 255}, 0.75f * appear));
                    const float ph = phase(t, tk, tk + 0.45f);
                    if (ph < 1.0f) {
                        DrawCircleV(p, icon * (0.3f + 0.9f * ph), withAlpha(Color{255, 170, 70, 255}, 0.85f * (1.0f - ph)));
                        DrawCircleV(p, icon * 0.25f, withAlpha(Color{255, 245, 200, 255}, 1.0f - ph));
                    }
                }
            }

            // Flak: puffs round the formation over the target.
            if (b.planesLost > 0) {
                for (int k = 0; k < 20; ++k) {
                    const float tk = 1.5f + k * 0.12f;
                    const float ph = phase(t, tk, tk + 0.9f);
                    if (ph <= 0.0f || ph >= 1.0f) continue;
                    const Vector2 c = planeAt(k % nIcons, tk);
                    const Vector2 p{c.x + std::sin(k * 3.7f) * icon * 1.3f, c.y + std::cos(k * 2.3f) * icon * 1.1f};
                    DrawCircleV(p, icon * (0.2f + 0.5f * ph), withAlpha(Color{60, 60, 62, 255}, 0.7f * (1.0f - ph)));
                    if (ph < 0.12f) DrawCircleV(p, icon * 0.18f, withAlpha(Color{255, 200, 110, 255}, 1.0f));
                }
            }

            // The raid itself.
            for (int i = 0; i < nIcons; ++i) {
                const unsigned hsh = (unsigned)(i * 2654435761u) ^ (unsigned)(b.provinceId * 977 + b.turn);
                const int rankOf = (int)((hsh >> 7) % 1000);
                int lowerThan = 0;
                for (int j = 0; j < nIcons; ++j) {
                    const int rj = (int)((((unsigned)(j * 2654435761u) ^ (unsigned)(b.provinceId * 977 + b.turn)) >> 7) % 1000);
                    if (rj < rankOf || (rj == rankOf && j < i)) ++lowerThan;
                }
                const bool dies = lowerThan < nLost;
                const float tDie = 1.7f + 1.6f * (nLost > 0 ? (lowerThan + 0.5f) / nLost : 0.0f);
                std::function<Vector2(float)> at = [&, i](float tt) { return planeAt(i, tt); };
                if (dies && t >= tDie) { fallingPlane(at(tDie), heading(at, tDie), t - tDie, aCol); continue; }
                const Vector2 p = at(t);
                const float hd = heading(at, t);
                od::army::drawPlane({p.x + 2, p.y + 3}, u, hd, withAlpha(BLACK, 0.35f * appear));
                od::army::drawPlane(p, u, hd, withAlpha(aCol, appear));
            }

            // Fighters coming up to meet it.
            if (b.intercepted) {
                const int nI = std::clamp(b.interceptorsLost + 2, 2, 4);
                const int nIL = b.interceptorsLost > 0
                    ? std::clamp((int)std::lround((double)nI * b.interceptorsLost / (b.interceptorsLost + 2.0)), 1, nI) : 0;
                for (int i = 0; i < nI; ++i) {
                    std::function<Vector2(float)> at = [&, i](float tt) {
                        const float k = smooth01(phase(tt, 1.2f, 4.4f));
                        const float sd = (i - (nI - 1) * 0.5f) * icon * 1.3f;
                        const Vector2 s0{T.x + dir.x * reach * 0.7f + perp.x * (sd + reach * 0.4f),
                                         T.y + dir.y * reach * 0.7f + perp.y * (sd + reach * 0.4f)};
                        const Vector2 s1{B.x + perp.x * (sd - reach * 0.2f), B.y + perp.y * (sd - reach * 0.2f)};
                        return Vector2{s0.x + (s1.x - s0.x) * k, s0.y + (s1.y - s0.y) * k};
                    };
                    if (t < 1.2f || t > 4.4f) continue;
                    const float tDie = 2.2f + i * 0.45f;
                    if (i < nIL && t >= tDie) { fallingPlane(at(tDie), heading(at, tDie), t - tDie, dCol); continue; }
                    const Vector2 p = at(t);
                    const float hd = heading(at, t);
                    od::army::drawPlane({p.x + 2, p.y + 3}, u * 0.85f, hd, withAlpha(BLACK, 0.35f));
                    od::army::drawPlane(p, u * 0.85f, hd, dCol);
                }
            }
        }
    }

    // ── The letterbox, the card and the result ──
    DrawRectangle(0, 0, (int)W, (int)barH, BLACK);
    DrawRectangle(0, (int)(H - barH), (int)W, (int)std::ceil(barH), BLACK);
    if (m_replay.closing || bars < 0.6f) return;

    const float cardA = phase(t, 0.2f, 0.9f);
    const std::string an = b.attackerName.empty() ? std::string("?") : b.attackerName;
    const std::string dn = b.defenderName.empty() ? std::string("?") : b.defenderName;
    // A generated map's provinces have no names; "Battle of province 625"
    // reads as a database row, so it is named for the country it was fought in.
    const std::string where = !b.place.empty() ? b.place : dn;
    std::string title;
    switch (b.kind) {
        case NotableBattle::LANDING: title = TextFormat(T("Landing at %s"), where.c_str()); break;
        case NotableBattle::PARADROP: title = TextFormat(T("Airborne assault on %s"), where.c_str()); break;
        case NotableBattle::AIR: title = TextFormat(T("Air raid on %s"), b.airResult >= 2 ? dn.c_str() : where.c_str()); break;
        default:
            title = !b.place.empty() ? std::string(TextFormat(T("Battle of %s"), b.place.c_str()))
                                     : std::string(TextFormat(T("A battle in %s"), dn.c_str()));
    }
    const int tf = std::clamp((int)(H * 0.038f), 20, 40);
    DrawText(title.c_str(), (int)(W - MeasureText(title.c_str(), tf)) / 2, (int)(barH * 0.18f), tf,
             withAlpha(Color{235, 215, 160, 255}, cardA));
    std::string sub = TextFormat(T("%s attacks %s"), an.c_str(), dn.c_str());
    if (b.round > 0 && b.kind == NotableBattle::LAND) sub += "  ·  " + std::string(TextFormat(T("round %d"), b.round + 1));
    if (!m_mapDate.empty()) sub += "  ·  " + m_mapDate;
    const int sf = std::clamp((int)(H * 0.02f), 14, 22);
    const int subW = MeasureText(sub.c_str(), sf);
    const float subY = barH * 0.18f + tf + 6;
    DrawText(sub.c_str(), (int)(W - subW) / 2, (int)subY, sf, withAlpha(Color{200, 200, 205, 255}, cardA));
    // The two flags either side of the line.
    auto flag = [&](int cid, float x, float y) {
        auto it = m_countryFlags.find(cid);
        if (it == m_countryFlags.end() || it->second.id == 0) return;
        const float fh = sf * 1.3f, fw = fh * 2.0f;
        DrawTexturePro(it->second, {0, 0, (float)it->second.width, (float)it->second.height},
                       {x, y, fw, fh}, {0, 0}, 0.0f, withAlpha(WHITE, cardA));
    };
    flag(b.attackerCid, (W - subW) / 2 - sf * 3.2f, subY - sf * 0.15f);
    flag(b.defenderCid, (W + subW) / 2 + sf * 0.6f, subY - sf * 0.15f);

    const float barA = phase(t, 1.0f, 1.6f);
    const float bw = std::min(W * 0.5f, 620.0f), bh = std::max(10.0f, H * 0.016f);
    const float bx = (W - bw) / 2, by = H - barH + barH * 0.2f;
    const int lf = std::clamp((int)(H * 0.018f), 13, 20);
    if (b.kind == NotableBattle::AIR) {
        // A raid has no power bar: what it cost each side, counted up.
        const float k = easeOut(phase(t, 1.7f, 4.2f));
        const std::string la = TextFormat(T("%d of %d aircraft lost"), (int)std::lround(b.planesLost * k), b.planesOut);
        std::string ld;
        if (b.troopsKilled > 0) ld = TextFormat(T("%s lost"), grouped((long long)std::llround(b.troopsKilled * easeOut(phase(t, 2.7f, 4.4f)))).c_str());
        else if (b.interceptorsLost > 0) ld = TextFormat(T("%d of %d aircraft lost"), (int)std::lround(b.interceptorsLost * k), b.interceptorsLost + 2);
        const float ly = by;
        DrawText(an.c_str(), (int)bx, (int)ly, lf, withAlpha(aCol, barA));
        DrawText(la.c_str(), (int)bx, (int)(ly + lf + 3), lf, withAlpha(Color{210, 210, 210, 255}, barA));
        DrawText(dn.c_str(), (int)(bx + bw - MeasureText(dn.c_str(), lf)), (int)ly, lf, withAlpha(dCol, barA));
        if (!ld.empty())
            DrawText(ld.c_str(), (int)(bx + bw - MeasureText(ld.c_str(), lf)), (int)(ly + lf + 3), lf,
                     withAlpha(Color{210, 210, 210, 255}, barA));
    }

    // ── The tug of war ──
    if (b.kind != NotableBattle::AIR) {
    // The share of the combined power that was the attacker's. It sways while
    // the fight runs and comes to rest on the resolver's numbers.
    const double tot = b.atkPower + b.defPower;
    const float finalShare = tot > 0 ? (float)(b.atkPower / tot) : 0.5f;
    const float fight = phase(t, kFightFrom, kFightTo);
    // The bar rides the same pushes as the front on the map.
    const float swing = frontSwing(frontPathOf(b), phase(t, kFightFrom, kFightTo));
    float share = 0.5f + (finalShare - 0.5f) * easeOut(fight) + swing * 0.3f;
    share = std::clamp(share, 0.04f, 0.96f);
    DrawRectangleRounded({bx - 2, by - 2, bw + 4, bh + 4}, 0.5f, 6, withAlpha(Color{60, 60, 66, 255}, barA));
    DrawRectangleRounded({bx, by, bw * share, bh}, 0.5f, 6, withAlpha(aCol, barA));
    DrawRectangleRounded({bx + bw * share, by, bw * (1.0f - share), bh}, 0.5f, 6, withAlpha(dCol, barA));
    DrawRectangle((int)(bx + bw / 2 - 1), (int)(by - 5), 2, (int)bh + 10, withAlpha(RAYWHITE, 0.7f * barA));
    DrawCircleV({bx + bw * share, by + bh / 2}, bh * 0.75f, withAlpha(RAYWHITE, barA));

    // Casualties, counting up to what was actually lost.
    const float lossT = easeOut(phase(t, kFightFrom, kFightTo));
    const std::string la = TextFormat(T("%s lost"), grouped((long long)std::llround(b.atkLosses * lossT)).c_str());
    const std::string ld = TextFormat(T("%s lost"), grouped((long long)std::llround(b.defLosses * lossT)).c_str());
    const float ly = by + bh + 8;
    DrawText(an.c_str(), (int)bx, (int)ly, lf, withAlpha(aCol, barA));
    DrawText(la.c_str(), (int)bx, (int)(ly + lf + 3), lf, withAlpha(Color{210, 210, 210, 255}, barA));
    DrawText(dn.c_str(), (int)(bx + bw - MeasureText(dn.c_str(), lf)), (int)ly, lf, withAlpha(dCol, barA));
    DrawText(ld.c_str(), (int)(bx + bw - MeasureText(ld.c_str(), lf)), (int)(ly + lf + 3), lf,
             withAlpha(Color{210, 210, 210, 255}, barA));
    }

    // ── The stamp ──
    const float st = phase(t, 6.0f, 6.35f);
    if (st > 0.0f) {
        const bool atkWon = b.kind == NotableBattle::AIR || b.atkPower > b.defPower;
        const int pct = (int)std::lround(b.margin() * 100.0);
        std::string word = atkWon ? (b.captured ? T("Taken") : T("Broken through")) : T("Held");
        std::string byWhat = pct < 1 ? std::string(T("by less than 1%"))
                                     : std::string(TextFormat(T("by %d%%"), pct));
        if (b.kind == NotableBattle::AIR) {
            word = b.airResult == 3 ? T("Ship sunk") : b.airResult == 2 ? T("Ship damaged") : T("Bombs on target");
            byWhat = TextFormat(T("%d of %d aircraft lost"), b.planesLost, b.planesOut);
        }
        // Lands big and settles: 1.6x -> 1.0x.
        const float scale = 1.0f + 0.6f * (1.0f - easeOut(st));
        const int wf = (int)(std::clamp(H * 0.075f, 36.0f, 84.0f) * scale);
        const Color sc = atkWon ? aCol : dCol;
        // Under the title band, clear of the fight in the middle of the frame.
        const float cy = barH + H * 0.05f;
        const int ww = MeasureText(word.c_str(), wf);
        const Rectangle plate{(W - ww) / 2 - wf * 0.35f, cy - wf * 0.2f, ww + wf * 0.7f, wf * 1.45f + sf * 1.6f};
        DrawRectangleRounded(plate, 0.12f, 8, withAlpha(Color{14, 14, 18, 255}, 0.82f * st));
        DrawRectangleRoundedLines(plate, 0.12f, 8, withAlpha(sc, st));
        DrawText(word.c_str(), (int)(W - ww) / 2, (int)cy, wf, withAlpha(RAYWHITE, st));
        DrawText(byWhat.c_str(), (int)(W - MeasureText(byWhat.c_str(), sf + 4)) / 2, (int)(cy + wf * 1.05f), sf + 4,
                 withAlpha(sc.r + sc.g + sc.b > 120 ? sc : Color{220, 220, 220, 255}, st));
    }

    // How to leave, and how many are left.
    const bool last = m_replay.index + 1 >= (int)m_replayBattles.size();
    std::string hint = last ? T("Space: done   Esc: skip") : T("Space: next battle   Esc: skip");
    if (m_replayBattles.size() > 1)
        hint = TextFormat("%d / %d   ", m_replay.index + 1, (int)m_replayBattles.size()) + hint;
    DrawText(hint.c_str(), (int)(W - MeasureText(hint.c_str(), 14) - 16), (int)(H - 22), 14,
             Color{150, 150, 160, 200});

    // OD_REPLAY_DEMO: frames at fixed moments of each battle, then the next.
    if (g_demo.dir && m_replay.active && !m_replay.closing) {
        if (g_demo.battle != m_replay.index) { g_demo.battle = m_replay.index; g_demo.shot = g_demo.battle * 4; }
        if (g_demo.lookAt < 0) g_demo.lookAt = b.provinceId;
        const int k = g_demo.shot - g_demo.battle * 4;
        if (k < 4 && m_replay.t >= kShotAt[k]) {
            rlDrawRenderBatchActive();   // the frame so far, not what is still batched
            Image im = LoadImageFromScreen();
            const std::string path = TextFormat("%sreplay-%d-%d.png", g_demo.dir, m_replay.index + 1, k + 1);
            ExportImage(im, path.c_str());
            UnloadImage(im);
            printf("REPLAYDEMO frame %s\n", path.c_str());
            ++g_demo.shot;
        }
    }
}


// ── Battles this turn ───────────────────────────────────────────────────────
//
// A battle's result used to be readable only by clicking the province it was
// fought in, and nothing said which province that was: a turn of war ended
// with the map recoloured and no account of why. This lists them.

namespace {
constexpr int kSummaryMaxRows = 8;
constexpr float kSummaryW = 300.0f, kSummaryRowH = 18.0f, kSummaryHeadH = 26.0f;
}

std::vector<Game::BattleSummaryRow> Game::battleSummaryRows() const {
    std::vector<BattleSummaryRow> rows;
    const int me = m_playerCountryId;
    if (me <= 0) return rows;
    auto placeName = [&](int pid) {
        const Province* p = m_provinces.getProvinceById(pid);
        return (p && !p->name.empty()) ? od::i18n::properName(p->name) : std::string(TextFormat("#%d", pid));
    };
    auto countryName = [&](int cid) {
        const Country* c = m_countries.getCountry(cid);
        return c ? od::i18n::properName(c->name) : std::string("?");
    };
    auto hasReplay = [&](int pid) {
        for (const auto& b : m_replayBattles) if (b.provinceId == pid) return true;
        return false;
    };
    const Color good{150, 210, 160, 255}, bad{230, 150, 140, 255}, still{228, 200, 120, 255};

    // One line per province and side: two columns into one province are one
    // battle to the player, and their numbers add.
    struct Agg { int pid, atk, def; long long sent = 0, lost = 0, defenders = 0;
                 bool captured = false, walkIn = true, repulsed = false; };
    std::vector<Agg> aggs;
    for (const BattleRecord& r : m_lastTurnBattles) {
        Agg* a = nullptr;
        for (auto& x : aggs) if (x.pid == r.provinceId && x.atk == r.attackerCid) a = &x;
        if (!a) { aggs.push_back({r.provinceId, r.attackerCid, r.defenderCid}); a = &aggs.back(); }
        a->sent += r.sent;
        a->defenders += r.defenders;
        a->captured = a->captured || r.captured;
        a->walkIn = a->walkIn && r.walkIn;
        if (!r.walkIn && r.atkPower <= r.defPower) { a->repulsed = true; a->lost += r.engaged; }
        else a->lost += std::max(0LL, r.sent - r.survivors);
    }
    int walkIns = 0;
    for (const Agg& a : aggs) {
        BattleSummaryRow row;
        row.provinceId = a.pid;
        row.replay = hasReplay(a.pid);
        if (a.atk == me) {
            if (a.walkIn) { ++walkIns; continue; }
            if (a.captured) {
                row.text = TextFormat(T("Took %s: lost %s, they lost %s"), placeName(a.pid).c_str(),
                                      formatTroops(a.lost).c_str(), formatTroops(a.defenders).c_str());
                row.color = good;
            } else if (a.repulsed) {
                row.text = TextFormat(T("Repulsed at %s: lost %s"), placeName(a.pid).c_str(),
                                      formatTroops(a.lost).c_str());
                row.color = bad;
            } else {
                row.text = TextFormat(T("Won at %s: lost %s"), placeName(a.pid).c_str(),
                                      formatTroops(a.lost).c_str());
                row.color = good;
            }
        } else {
            if (a.captured) {
                row.text = TextFormat(T("Lost %s to %s"), placeName(a.pid).c_str(),
                                      countryName(a.atk).c_str());
                row.color = bad;
            } else {
                row.text = TextFormat(T("Held %s against %s: they lost %s"), placeName(a.pid).c_str(),
                                      countryName(a.atk).c_str(), formatTroops(a.lost).c_str());
                row.color = good;
            }
        }
        rows.push_back(row);
    }
    // Fights that did not finish, which is where Withdraw lives.
    for (const Battle& b : m_battles) {
        if (b.attackerCid != me) continue;
        BattleSummaryRow row;
        row.provinceId = b.provinceId;
        row.text = TextFormat(T("Still fighting at %s: %s of ours, round %d"),
                              placeName(b.provinceId).c_str(),
                              formatTroops(b.attackers()).c_str(), b.rounds);
        row.color = still;
        rows.push_back(row);
    }
    // Undefended ground last and as one line: a breakthrough that takes ten
    // empty provinces is one event, not ten.
    if (walkIns > 0) {
        BattleSummaryRow row;
        row.text = walkIns == 1 ? std::string(T("Took 1 undefended province"))
                                : std::string(TextFormat(T("Took %d undefended provinces"), walkIns));
        row.color = good;
        for (const Agg& a : aggs) if (a.atk == me && a.walkIn) { row.provinceId = a.pid; break; }
        rows.push_back(row);
    }
    return rows;
}

Rectangle Game::battleSummaryBox(int rows) const {
    const int shown = std::min(rows, kSummaryMaxRows) + (rows > kSummaryMaxRows ? 1 : 0);
    const float h = kSummaryHeadH + shown * kSummaryRowH + 8.0f;
    // Right, clear of the 112-point sidebar and the left province panel.
    return {(float)m_screenW - 124.0f - kSummaryW, 68.0f, kSummaryW, h};
}

static bool battleSummaryVisible(bool paused, bool fullScreen, bool replay, int closedTurn,
                                 int turn, bool hasRows) {
    return hasRows && !paused && !fullScreen && !replay && closedTurn != turn;
}

bool Game::updateBattleSummary() {
    if (!IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) return false;
    const auto rows = battleSummaryRows();
    if (!battleSummaryVisible(m_paused, fullScreenViewOpen(), m_replay.active,
                              m_battleSummaryClosedTurn, m_turnNumber, !rows.empty()))
        return false;
    const Rectangle box = battleSummaryBox((int)rows.size());
    const Vector2 m = GetMousePosition();
    if (!CheckCollisionPointRec(m, box)) return false;
    const Rectangle close{box.x + box.width - 26.0f, box.y + 4.0f, 22.0f, 18.0f};
    if (CheckCollisionPointRec(m, close)) {
        m_battleSummaryClosedTurn = m_turnNumber;
        Audio::get().playSfx("click_light");
        return true;
    }
    for (int i = 0; i < std::min((int)rows.size(), kSummaryMaxRows); ++i) {
        const float y = box.y + kSummaryHeadH + i * kSummaryRowH;
        if (m.y < y || m.y >= y + kSummaryRowH) continue;
        const BattleSummaryRow& r = rows[(size_t)i];
        const Rectangle watch{box.x + box.width - 56.0f, y, 50.0f, kSummaryRowH};
        if (r.replay && CheckCollisionPointRec(m, watch)) {
            // The picked fight first, then the rest of the turn's films.
            auto it = std::find_if(m_replayBattles.begin(), m_replayBattles.end(),
                                   [&](const NotableBattle& b) { return b.provinceId == r.provinceId; });
            if (it != m_replayBattles.end())
                std::rotate(m_replayBattles.begin(), it, m_replayBattles.end());
            startBattleReplay();
            return true;
        }
        if (r.provinceId > 0 && m_renderer) {
            m_renderer->setSelectedProvince(r.provinceId);
            m_lastSelectedProvince = r.provinceId;
            m_activeViewTab = 5;
            auto c = m_provinceCenters.find(r.provinceId);
            if (c != m_provinceCenters.end())
                m_renderer->flyTo(c->second.x, c->second.y,
                                  std::max(m_renderer->getZoom(), m_renderer->getMinZoom() * 4.0f),
                                  m_config.flySpeed);
            Audio::get().playSfx("click_light");
        }
        return true;
    }
    return true;   // the panel, not the map
}

void Game::drawBattleSummary() {
    const auto rows = battleSummaryRows();
    if (!battleSummaryVisible(m_paused, fullScreenViewOpen(), m_replay.active,
                              m_battleSummaryClosedTurn, m_turnNumber, !rows.empty()))
        return;
    const Rectangle box = battleSummaryBox((int)rows.size());
    DrawRectangleRounded(box, 0.08f, 6, Color{14, 16, 22, 232});
    DrawRectangleRoundedLines(box, 0.08f, 6, Color{70, 76, 96, 210});
    DrawText(T("Battles this turn"), (int)box.x + 10, (int)box.y + 7, 14, Color{220, 224, 236, 255});
    const Vector2 m = GetMousePosition();
    const Rectangle close{box.x + box.width - 26.0f, box.y + 4.0f, 22.0f, 18.0f};
    const Vector2 cc{close.x + close.width / 2, close.y + close.height / 2};
    const Color xc = CheckCollisionPointRec(m, close) ? RAYWHITE : Color{150, 150, 160, 255};
    DrawLineEx({cc.x - 5, cc.y - 5}, {cc.x + 5, cc.y + 5}, 2.0f, xc);
    DrawLineEx({cc.x - 5, cc.y + 5}, {cc.x + 5, cc.y - 5}, 2.0f, xc);
    const int n = std::min((int)rows.size(), kSummaryMaxRows);
    for (int i = 0; i < n; ++i) {
        const BattleSummaryRow& r = rows[(size_t)i];
        const float y = box.y + kSummaryHeadH + i * kSummaryRowH;
        const Rectangle line{box.x + 4, y, box.width - 8, kSummaryRowH};
        if (CheckCollisionPointRec(m, line))
            DrawRectangleRounded(line, 0.3f, 4, Color{40, 46, 62, 200});
        float textW = box.width - 20.0f;
        if (r.replay) {
            const Rectangle watch{box.x + box.width - 56.0f, y + 2, 50.0f, kSummaryRowH - 4};
            const bool hv = CheckCollisionPointRec(m, watch);
            DrawRectangleRounded(watch, 0.4f, 4, hv ? Color{205, 170, 80, 255} : Color{150, 122, 52, 255});
            const char* wl = T("Watch");
            DrawText(wl, (int)(watch.x + (watch.width - MeasureText(wl, 11)) / 2),
                     (int)watch.y + 2, 11, Color{20, 18, 12, 255});
            textW -= 56.0f;
        }
        // Too long for the row: cut at a word, never mid-glyph.
        std::string t = r.text;
        while (t.size() > 4 && MeasureText(t.c_str(), 12) > (int)textW) {
            const size_t sp = t.rfind(' ', t.size() - 2);
            t = (sp == std::string::npos ? t.substr(0, t.size() - 1) : t.substr(0, sp)) ;
            if (MeasureText((t + "...").c_str(), 12) <= (int)textW) { t += "..."; break; }
        }
        DrawText(t.c_str(), (int)box.x + 10, (int)y + 3, 12, r.color);
    }
    if ((int)rows.size() > kSummaryMaxRows)
        DrawText(TextFormat(T("and %d more"), (int)rows.size() - kSummaryMaxRows),
                 (int)box.x + 10, (int)(box.y + kSummaryHeadH + n * kSummaryRowH + 3), 11,
                 Color{150, 155, 170, 255});
}

// ── A troop kind against line infantry ──
//
// The recruit tab's card. Per METRE, not per man: above the frontage every
// count cancels and a width-bound fight is decided by stat / frontage (see
// TROOP_TYPES), so that is the column worth comparing. The tick on each bar is
// line infantry; everything is a multiple of it.
void Game::drawTroopCard(TroopType t, int x, int bottomY, int w) const {
    const TroopCost& tc = troopCost(t);
    const float fr = tc.frontage > 0.0f ? tc.frontage : 1.0f;
    struct Row { const char* label; float v; bool higherIsBetter; };
    const Row rows[] = {
        {T("Attack per metre of front"), tc.atk / fr, true},
        {T("Defence per metre of front"), tc.def / fr, true},
        {T("Money per man"), tc.money, false},
        {T("People per man"), tc.manpower, false},
        {T("Fuel to keep"), tc.fuel, false},
    };
    const int n = (int)(sizeof(rows) / sizeof(rows[0]));
    const int rowH = 17, head = 30, foot = 18;
    const int h = head + n * rowH + foot;
    const int y = bottomY - h;
    DrawRectangle(x + 3, y + 3, w, h, Color{0, 0, 0, 110});
    DrawRectangle(x, y, w, h, Color{16, 18, 26, 245});
    DrawRectangleLines(x, y, w, h, Color{200, 160, 50, 200});
    od::army::drawTroop((int)t, (float)x + 16, (float)y + 13, (float)y + 25, 13.0f, 3.4f, Color{200, 160, 50, 255});
    DrawText(T(tc.name), x + 34, y + 9, 13, WHITE);
    const float maxV = 3.0f;
    const int labelW = std::min(170, w / 2);
    const int barX = x + 10 + labelW, barW = w - labelW - 60;
    for (int i = 0; i < n; ++i) {
        const Row& r = rows[i];
        const int ry = y + head + i * rowH;
        DrawText(r.label, x + 10, ry + 2, 10, Color{175, 185, 205, 255});
        DrawRectangle(barX, ry + 3, barW, 9, Color{36, 40, 52, 255});
        const float k = std::min(1.0f, r.v / maxV);
        const bool better = r.higherIsBetter ? r.v > 1.001f : r.v < 0.999f;
        const bool worse = r.higherIsBetter ? r.v < 0.999f : r.v > 1.001f;
        const Color c = better ? Color{110, 200, 120, 255} : worse ? Color{220, 110, 90, 255} : Color{190, 190, 200, 255};
        DrawRectangle(barX, ry + 3, (int)(barW * k), 9, c);
        const int tick = barX + (int)(barW / maxV);
        DrawLine(tick, ry + 1, tick, ry + 14, WHITE);
        DrawText(TextFormat("x%.2f", r.v), barX + barW + 6, ry + 2, 10, c);
    }
    const char* note = t == TROOP_PARATROOPER ? T("Air-supplied: a drop fights at full supply")
                     : t == TROOP_MILITIA     ? T("Home guard: defence x1.3 at home, x0.8 abroad")
                     : t == TROOP_ASSAULT     ? T("Breakthrough: ignores half of a fort")
                     : t == TROOP_MECHANISED  ? T("Exploitation: after a capture, pushes one province further")
                                              : T("The white tick on each bar is line infantry");
    DrawText(note, x + 10, y + h - foot + 2, 10, Color{150, 160, 180, 255});
}
