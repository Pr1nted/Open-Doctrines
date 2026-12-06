#include "flag/FlagGen.h"
#include "renderer/FlagColor.h"

#include <algorithm>
#include <cmath>

namespace flaggen {

using flagcolor::deltaE;
using flagcolor::readableOn;
using flagcolor::tinctureOf;
using flagcolor::Tincture;

namespace {

// ── Its own random numbers ──────────────────────────────────────────────────

struct Rng {
    uint64_t s;
    explicit Rng(uint32_t seed) : s(0x9E3779B97F4A7C15ull ^ ((uint64_t)seed * 0xBF58476D1CE4E5B9ull)) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    float unit() { return (float)(next() >> 40) / (float)(1ull << 24); }       // [0,1)
    float range(float a, float b) { return a + (b - a) * unit(); }
    int   below(int n) { return n <= 0 ? 0 : (int)(next() % (uint64_t)n); }
    bool  chance(float p) { return unit() < p; }
    template <class T> const T& pick(const std::vector<T>& v) { return v[below((int)v.size())]; }
};

Color hsl(float h, float s, float l) {
    h = std::fmod(h, 360.0f);
    if (h < 0) h += 360.0f;
    const float c = (1 - std::fabs(2 * l - 1)) * s;
    const float x = c * (1 - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1));
    const float m = l - c / 2;
    float r = 0, g = 0, b = 0;
    if (h < 60)       { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else              { r = c; b = x; }
    auto u8 = [](float v) { return (unsigned char)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
    return {u8(r + m), u8(g + m), u8(b + m), 255};
}

float hueOf(Color c) {
    const float r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    if (mx == mn) return 0.0f;
    const float d = mx - mn;
    float h;
    if (mx == r)      h = std::fmod((g - b) / d, 6.0f);
    else if (mx == g) h = (b - r) / d + 2;
    else              h = (r - g) / d + 4;
    h *= 60.0f;
    return h < 0 ? h + 360.0f : h;
}

constexpr Color kWhite{246, 246, 240, 255};
constexpr Color kBlack{22, 22, 26, 255};

// ── Where on the compass, and what that draws on ────────────────────────────

enum class Zone { FarLeft, Left, FarRight, Authoritarian, Libertarian, Centre };

Zone zoneOf(float econ, float social) {
    if (econ < -30) return Zone::FarLeft;
    if (econ > 30)  return Zone::FarRight;
    if (social < -25) return Zone::Authoritarian;
    if (social > 25)  return Zone::Libertarian;
    if (econ < -12) return Zone::Left;
    return Zone::Centre;
}

float primaryHue(Zone z, Rng& r) {
    switch (z) {
        case Zone::FarLeft:       return r.range(-14, 14);
        case Zone::Left:          return r.chance(0.6f) ? r.range(-25, 20) : r.range(130, 160);
        case Zone::FarRight:      return r.chance(0.5f) ? r.range(205, 235) : r.range(-10, 15);
        case Zone::Authoritarian: return r.chance(0.5f) ? r.range(0, 20) : r.range(200, 230);
        case Zone::Libertarian:   return r.chance(0.5f) ? r.range(35, 55) : r.range(95, 150);
        case Zone::Centre:
        default: {
            static const float anchors[] = {215, 190, 150, 120, 280, 350, 30};
            return anchors[r.below(7)] + r.range(-15, 15);
        }
    }
}

// The charges, per zone. SymbolType where the renderer has one -- it finds the
// artwork -- and an SVG path for the few that exist only as files.
struct Charge { SymbolType type; const char* svg; bool hate; bool stars; };

std::vector<Charge> vocabulary(Zone z) {
    using S = SymbolType;
    switch (z) {
        case Zone::FarLeft:
            return {{S::STAR_5, nullptr, false, true}, {S::HAMMER, nullptr, false, false},
                    {S::GEAR, nullptr, false, false}, {S::TORCH, nullptr, false, false},
                    {S::HAMMER_SICKLE, nullptr, true, false}, {S::WREATH, nullptr, false, false},
                    {S::LIGHTNING, nullptr, false, false}};
        case Zone::Left:
            return {{S::ROSE, nullptr, false, false}, {S::STAR_5, nullptr, false, true},
                    {S::TORCH, nullptr, false, false}, {S::GEAR, nullptr, false, false},
                    {S::SUN_SPLENDOUR, nullptr, false, false}, {S::TREE, nullptr, false, false}};
        case Zone::FarRight:
            return {{S::CROSS_PATTEE, nullptr, false, false}, {S::FASCES, nullptr, false, false},
                    {S::CROSSED_SWORDS, nullptr, false, false}, {S::CROSS_LATIN, nullptr, false, false},
                    {S::SWORD, nullptr, false, false}, {S::SWASTIKA, nullptr, true, false},
                    {S::SVG_FILE, "symbols/eagle_nazi.svg", true, false}};
        case Zone::Authoritarian:
            return {{S::CROSSED_SWORDS, nullptr, false, false}, {S::STAR_5, nullptr, false, true},
                    {S::SWORD, nullptr, false, false}, {S::CROSS_MALTESE, nullptr, false, false},
                    {S::FASCES, nullptr, false, false}, {S::LIGHTNING, nullptr, false, false}};
        case Zone::Libertarian:
            return {{S::SUN, nullptr, false, false}, {S::SUN_SPLENDOUR, nullptr, false, false},
                    {S::TORCH, nullptr, false, false}, {S::TREE, nullptr, false, false},
                    {S::ANCHOR, nullptr, false, false}, {S::STAR_4, nullptr, false, true},
                    {S::DIAMOND, nullptr, false, false}};
        case Zone::Centre:
        default:
            return {{S::STAR_5, nullptr, false, true}, {S::STAR_7, nullptr, false, true},
                    {S::CRESCENT, nullptr, false, false}, {S::MOUNTAIN, nullptr, false, false},
                    {S::TREE, nullptr, false, false}, {S::SUN, nullptr, false, false},
                    {S::DIAMOND, nullptr, false, false}, {S::WREATH, nullptr, false, false},
                    {S::ANCHOR, nullptr, false, false}, {S::CROSS_LATIN, nullptr, false, false}};
    }
}

// ── The palette ─────────────────────────────────────────────────────────────

struct Palette {
    Color P;   // the colour
    Color M;   // a metal (white or gold) -- or black, the one colour that sits on anything
    Color S;   // a second colour
};

Palette makePalette(const Input& in, Zone z, Rng& r) {
    Palette p;
    float h = primaryHue(z, r);
    if (in.base.a > 0 && r.chance(0.4f)) h = hueOf(in.base) + r.range(-10, 10);
    const bool dark = (z == Zone::Authoritarian || z == Zone::FarRight) && r.chance(0.4f);
    // HSL's saturation is far more vivid between yellow and cyan than at red
    // or blue: a 0.85 green is a highlighter. Those hues are held back.
    // Yellow cannot be dark: it turns olive, the colour of nothing anyone
    // would sew. A dark yellow is moved to amber; gold comes in as the metal.
    {
        const float x = std::fmod(h + 720.0f, 360.0f);
        if (x > 40.0f && x < 78.0f && z != Zone::Libertarian) h = r.range(22.0f, 34.0f);
    }
    const float hh = std::fmod(h + 360.0f, 360.0f);
    const float tame = (hh > 60.0f && hh < 185.0f) ? 0.62f : 1.0f;
    p.P = hsl(h, r.range(0.55f, 0.85f) * tame, dark ? r.range(0.16f, 0.26f) : r.range(0.30f, 0.44f));
    // A libertarian's gold stays gold -- lifted to a metal, not darkened to mustard.
    if (z == Zone::Libertarian && hh > 40.0f && hh < 78.0f) p.P = hsl(h, 0.80f, 0.52f);

    const float m = r.unit();
    if (m < 0.58f)      p.M = kWhite;
    else if (m < 0.84f) p.M = hsl(r.range(42, 50), 0.85f, 0.55f);     // gold
    else                p.M = kBlack;
    // Gold on a yellow-ish colour is metal on metal; a white then.
    if (tinctureOf(p.P) == Tincture::Metal) p.M = r.chance(0.5f) ? kBlack : hsl(h, 0.7f, 0.22f);

    const float s = r.unit();
    auto unOlive = [&](float hue) {
        const float x = std::fmod(hue + 720.0f, 360.0f);
        return (x > 40.0f && x < 78.0f) ? hue - 30.0f : hue;
    };
    auto tamed = [](float hue) {
        const float x = std::fmod(hue + 720.0f, 360.0f);
        return (x > 60.0f && x < 185.0f) ? 0.62f : 1.0f;
    };
    const float hc = unOlive(h + 180 + r.range(-30, 30)), ht = unOlive(h + (r.chance(0.5f) ? 120 : -120));
    if (s < 0.30f)      p.S = hsl(hc, r.range(0.5f, 0.8f) * tamed(hc), r.range(0.26f, 0.42f));
    else if (s < 0.50f) p.S = hsl(ht, r.range(0.5f, 0.8f) * tamed(ht), r.range(0.26f, 0.42f));
    else if (s < 0.68f) p.S = hsl(unOlive(h + r.range(25, 45) * (r.chance(0.5f) ? 1 : -1)), 0.7f, r.range(0.22f, 0.40f));
    else if (s < 0.84f) p.S = kBlack;
    else                p.S = hsl(h, 0.6f, 0.15f);                       // the colour's own dark

    // The nod: one colour of the parent's, sometimes. Never two -- two is a recolour.
    if (!in.parentColors.empty() && r.chance(0.40f)) {
        const Color nod = r.pick(in.parentColors);
        if (tinctureOf(nod) == Tincture::Metal) p.M = nod;
        else if (r.chance(0.35f)) p.P = nod;
        else p.S = nod;
    }
    return p;
}

// ── Layouts ─────────────────────────────────────────────────────────────────

// Everything a layout knows about itself: its colours in the renderer's order,
// which of them touch, and where a charge would go and on which colour.
struct Design {
    FlagType type = FlagType::SOLID;
    std::vector<Color> colors;
    std::vector<std::pair<int, int>> touching;
    float chargeX = 0.5f, chargeY = 0.5f;
    int chargeOn = 0;                 // index into colors: the field the charge sits on
    float chargeChance = 0.55f;
    float chargeSize = 0.30f;
    int complexity = 0;               // drawn elements beyond a plain field
};

Design layout(const Palette& p, Zone z, Rng& r) {
    // Weighted per zone: every layout is reachable from everywhere, the zone
    // only tilts the odds. Order matches the switch below.
    static const float W[6][21] = {
        //  h2   h3   v3   hN   tri  chev cant quar salt pale fess nord grk  edge sun  diag sol  pall serr bend fimb
        {   2.0, 4.0, 1.0, 0.6, 2.0, 1.0, 1.2, 0.3, 0.3, 0.8, 1.2, 0.3, 0.3, 0.6, 1.4, 0.4, 1.6, 0.8, 0.4, 1.0, 0.8 },  // far left
        {   2.0, 3.0, 2.0, 0.8, 1.6, 0.8, 1.0, 0.4, 0.5, 1.0, 1.0, 0.6, 0.4, 0.6, 1.0, 0.5, 0.8, 1.0, 0.5, 1.4, 1.2 },  // left
        {   1.6, 2.0, 2.0, 0.4, 0.6, 0.6, 1.0, 1.2, 1.2, 1.0, 1.4, 2.0, 1.4, 1.0, 0.4, 0.3, 0.8, 0.4, 0.6, 0.8, 0.6 },  // far right
        {   2.0, 2.4, 1.4, 0.4, 0.8, 0.8, 1.2, 1.0, 1.0, 1.0, 2.0, 1.4, 1.0, 1.0, 0.6, 0.3, 1.2, 0.5, 0.8, 0.8, 0.8 },  // authoritarian
        {   1.6, 2.0, 2.0, 1.0, 1.2, 0.8, 1.2, 0.5, 0.6, 1.4, 1.0, 1.0, 0.6, 0.8, 1.6, 0.5, 0.6, 1.0, 0.8, 1.4, 1.2 },  // libertarian
        {   1.8, 2.6, 2.6, 0.8, 1.2, 0.8, 1.2, 0.6, 0.8, 1.2, 1.2, 1.4, 0.8, 0.8, 0.8, 0.5, 0.6, 0.8, 0.8, 1.2, 1.2 },  // centre
    };
    const float* w = W[(int)z];
    float total = 0;
    for (int i = 0; i < 21; ++i) total += w[i];
    float roll = r.unit() * total;
    int pick = 0;
    for (; pick < 20; ++pick) { roll -= w[pick]; if (roll < 0) break; }

    const Color P = p.P, M = p.M, S = p.S;
    Design d;
    switch (pick) {
        case 0:   // two bands
            d.type = FlagType::HSTRIPES_2;
            d.colors = r.chance(0.5f) ? std::vector<Color>{M, P} : std::vector<Color>{P, S};
            d.touching = {{0, 1}};
            d.chargeX = 0.25f; d.chargeY = 0.25f; d.chargeOn = 0; d.chargeSize = 0.20f;
            break;
        case 1:   // three bands, the world's favourite
            d.type = FlagType::HSTRIPES_3;
            d.colors = r.chance(0.55f) ? std::vector<Color>{P, M, S} : std::vector<Color>{P, M, P};
            d.touching = {{0, 1}, {1, 2}};
            d.chargeOn = 1; d.chargeSize = 0.24f; d.chargeChance = 0.45f;
            break;
        case 2:
            d.type = FlagType::VSTRIPES_3;
            d.colors = r.chance(0.55f) ? std::vector<Color>{P, M, S} : std::vector<Color>{P, M, P};
            d.touching = {{0, 1}, {1, 2}};
            d.chargeOn = 1; d.chargeSize = 0.26f; d.chargeChance = 0.4f;
            break;
        case 3: { // many stripes
            d.type = FlagType::HSTRIPES_N;
            const int n = 5 + 2 * r.below(3);
            for (int i = 0; i < n; ++i) d.colors.push_back(i % 2 ? M : P);
            d.touching = {{0, 1}};
            d.chargeChance = 0.0f; d.complexity = 1;
            break;
        }
        case 4:   // hoist triangle over two bands' worth of field
            d.type = FlagType::TRIANGLE;
            d.colors = {P, r.chance(0.5f) ? M : S};
            d.touching = {{0, 1}};
            d.chargeX = 0.15f; d.chargeOn = 1; d.chargeSize = 0.20f; d.chargeChance = 0.65f;
            break;
        case 5:   // chevron: a triangle in a triangle
            d.type = FlagType::TRIANGLE_DOUBLE;
            d.colors = {P, M, S};
            d.touching = {{0, 1}, {1, 2}};
            d.chargeX = 0.08f; d.chargeOn = 2; d.chargeSize = 0.12f; d.chargeChance = 0.3f;
            d.complexity = 1;
            break;
        case 6:
            d.type = FlagType::CANTON;
            d.colors = {P, r.chance(0.5f) ? S : M};
            d.touching = {{0, 1}};
            d.chargeX = 0.20f; d.chargeY = 0.20f; d.chargeOn = 1; d.chargeSize = 0.15f; d.chargeChance = 0.8f;
            break;
        case 7:
            d.type = FlagType::QUARTERED;
            d.colors = {P, M, M, P};
            d.touching = {{0, 1}};
            d.chargeX = 0.25f; d.chargeY = 0.25f; d.chargeOn = 0; d.chargeSize = 0.18f; d.chargeChance = 0.35f;
            break;
        case 8:
            d.type = FlagType::SALTIR;
            if (r.chance(0.5f)) { d.colors = {P, M, S}; d.touching = {{0, 1}, {1, 2}}; }
            else                { d.colors = {P, M};    d.touching = {{0, 1}}; }
            d.chargeChance = 0.0f; d.complexity = 1;
            break;
        case 9:   // a central pale, Canada's shape
            d.type = FlagType::PALE;
            d.colors = {P, M, r.chance(0.6f) ? P : S};
            d.touching = {{0, 1}, {1, 2}};
            d.chargeOn = 1; d.chargeSize = 0.28f; d.chargeChance = 0.75f;
            break;
        case 10:  // a central fess, wider than a band
            d.type = FlagType::FESS;
            d.colors = {P, M, r.chance(0.6f) ? P : S};
            d.touching = {{0, 1}, {1, 2}};
            d.chargeOn = 1; d.chargeSize = 0.22f; d.chargeChance = 0.6f;
            break;
        case 11:  // Nordic cross, fimbriated half the time
            d.type = FlagType::CROSS_NORDIC;
            if (r.chance(0.5f)) { d.colors = {P, M, S}; d.touching = {{0, 1}, {1, 2}}; d.complexity = 1; }
            else                { d.colors = {P, M};    d.touching = {{0, 1}}; }
            d.chargeChance = 0.0f;
            break;
        case 12:
            d.type = FlagType::CROSS_GREEK;
            d.colors = {P, M};
            d.touching = {{0, 1}};
            d.chargeChance = 0.0f;
            break;
        case 13:  // a border round a field
            d.type = FlagType::STRIPED_EDGE;
            d.colors = {P, M};
            d.touching = {{0, 1}};
            d.chargeOn = 0; d.chargeSize = 0.30f; d.chargeChance = 0.8f;
            break;
        case 14:
            d.type = FlagType::SUNBURST;
            d.colors = {P, M};
            d.touching = {{0, 1}};
            d.chargeOn = 0; d.chargeSize = 0.24f; d.chargeChance = 0.5f; d.complexity = 1;
            break;
        case 15:  // divided per bend
            d.type = r.chance(0.5f) ? FlagType::DIAGONAL_L : FlagType::DIAGONAL_R;
            d.colors = {P, r.chance(0.5f) ? S : M};
            d.touching = {{0, 1}};
            d.chargeChance = 0.0f;
            break;
        case 16:
            d.type = FlagType::SOLID;
            d.colors = {P};
            d.chargeChance = 1.0f; d.chargeSize = 0.32f;
            if (r.chance(0.4f)) { d.chargeX = 0.28f; d.chargeY = 0.30f; d.chargeSize = 0.22f; }
            break;
        case 17:  // the pall: a Y laid on its side
            d.type = FlagType::PALL;
            d.colors = {P, S, M, r.chance(0.5f) ? kBlack : P};
            d.touching = {{0, 2}, {1, 2}, {2, 3}};
            d.chargeX = 0.11f; d.chargeOn = 3; d.chargeSize = 0.12f; d.chargeChance = 0.35f;
            d.complexity = 2;
            break;
        case 18:  // serrated hoist, the Gulf's shape
            d.type = FlagType::SERRATED;
            d.colors = {M, P};
            d.touching = {{0, 1}};
            d.chargeX = 0.66f; d.chargeOn = 1; d.chargeSize = 0.26f; d.chargeChance = 0.35f;
            d.complexity = 1;
            break;
        case 19:  // a band per bend, between two fields
            d.type = FlagType::BEND;
            d.colors = {P, M, S};
            d.touching = {{0, 1}, {1, 2}};
            d.chargeX = 0.20f; d.chargeY = 0.26f; d.chargeOn = 0; d.chargeSize = 0.18f; d.chargeChance = 0.5f;
            break;
        case 20:  // three bands with thin metal lines between them
        default:
            d.type = FlagType::TRIBAND_FIMBRIATED;
            d.colors = {P, M, S, r.chance(0.5f) ? P : kBlack};
            d.touching = {{0, 1}, {1, 2}, {1, 3}};
            d.chargeOn = 2; d.chargeSize = 0.18f; d.chargeChance = 0.35f; d.complexity = 1;
            break;
    }
    return d;
}

// ── Checking a design ───────────────────────────────────────────────────────

// Fields that touch need to read as two fields; a lower bar than a charge,
// which is small and must read against its ground at a glance.
bool fieldsSeparate(Color a, Color b) {
    const float d = deltaE(a, b);
    if (d < 20.0f) return false;
    if (tinctureOf(a) == Tincture::Metal && tinctureOf(b) == Tincture::Metal) return d >= 40.0f;
    return true;
}

float minTouching(const Design& d) {
    float m = 100.0f;
    for (auto [i, j] : d.touching)
        if (i < (int)d.colors.size() && j < (int)d.colors.size())
            m = std::min(m, deltaE(d.colors[i], d.colors[j]));
    return m;
}

bool valid(const Design& d) {
    for (auto [i, j] : d.touching)
        if (i < (int)d.colors.size() && j < (int)d.colors.size() && !fieldsSeparate(d.colors[i], d.colors[j]))
            return false;
    return true;
}

bool samePattern(const FlagPattern& a, const FlagPattern& b) {
    if (!a.imagePath.empty() || !b.imagePath.empty()) return false;
    if (a.type != b.type || a.colors.size() != b.colors.size()) return false;
    for (size_t i = 0; i < a.colors.size(); ++i)
        if (deltaE(a.colors[i], b.colors[i]) > 16.0f) return false;
    return true;
}

// ── Charges ─────────────────────────────────────────────────────────────────

Color chargeColour(const Palette& p, Color ground, Rng& r) {
    std::vector<Color> order = {p.M, kWhite, hsl(46, 0.85f, 0.55f), kBlack, p.S, p.P};
    if (r.chance(0.3f)) std::swap(order[0], order[1 + r.below(3)]);
    for (const Color& c : order)
        if (readableOn(c, ground)) return c;
    return deltaE(kWhite, ground) > deltaE(kBlack, ground) ? kWhite : kBlack;
}

FlagSymbol makeSymbol(const Charge& ch) {
    FlagSymbol s;
    s.type = ch.type;
    if (ch.svg) s.text = ch.svg;
    return s;
}

// Adds a charge to the design: sometimes in a roundel, sometimes a ring or a
// constellation of stars. The charge's colour is chosen against the colour it
// lands on, and so is the roundel's.
void charge(FlagPattern& f, const Design& d, const Palette& p, const std::vector<Charge>& vocab,
            const Charge& ch, int provinces, Rng& r) {
    const Color ground = d.colors.empty() ? p.P : d.colors[std::min(d.chargeOn, (int)d.colors.size() - 1)];
    Color on = ground;

    if (!ch.stars && r.chance(0.16f)) {
        // A roundel: a disc of its own under the charge.
        FlagSymbol disc;
        disc.type = SymbolType::CIRCLE;
        disc.x = d.chargeX; disc.y = d.chargeY;
        disc.size = d.chargeSize * 0.95f;
        disc.colors = {chargeColour(p, ground, r)};
        f.symbols.push_back(disc);
        on = disc.colors[0];
    }

    FlagSymbol s = makeSymbol(ch);
    s.x = d.chargeX; s.y = d.chargeY;
    s.size = d.chargeSize * (on.r == ground.r && on.g == ground.g && on.b == ground.b ? 1.0f : 0.62f)
           * r.range(0.9f, 1.1f);
    s.colors = {chargeColour(p, on, r)};
    s.autoContrast = true;

    // Arrangements. Stars are the charge that comes in numbers.
    const float a = r.unit();
    if (ch.stars && a < 0.18f) {
        s.layout = SymbolLayout::CIRCLE;
        s.count = std::clamp(provinces > 0 ? provinces : 8 + r.below(6), 5, 14);
        s.size *= 1.25f;
    } else if (ch.stars && a < 0.32f) {
        s.layout = SymbolLayout::ARC;
        s.count = 3 + r.below(3);
    } else if (ch.stars && a < 0.42f) {
        s.layout = SymbolLayout::ROW;
        s.count = 2 + r.below(3);
        s.size *= 0.8f;
    } else if (!ch.stars && a < 0.12f) {
        s.layout = SymbolLayout::ESCORTED;
        s.count = 3 + r.below(3);
    }
    (void)vocab;
    f.symbols.push_back(s);
}

}  // namespace

bool isHateSymbol(const FlagSymbol& s) {
    if (s.type == SymbolType::SWASTIKA || s.type == SymbolType::HAMMER_SICKLE) return true;
    return s.type == SymbolType::SVG_FILE &&
           (s.text.find("swastika") != std::string::npos ||
            s.text.find("eagle_nazi") != std::string::npos ||
            s.text.find("hammer_sickle") != std::string::npos);
}

Result generate(const Input& in, uint32_t seed) {
    Rng r(seed);
    const Zone z = zoneOf(in.econ, in.social);
    const std::vector<Charge> vocab = vocabulary(z);
    std::vector<Charge> clean;
    for (const Charge& c : vocab) if (!c.hate) clean.push_back(c);

    // Several candidates, and the best of them: contrast first, then
    // simplicity, then a little chance so equal designs do not always resolve
    // the same way.
    struct Cand { FlagPattern flag; Design d; Palette p; Charge ch{SymbolType::NONE, nullptr, false, false}; bool charged = false; float score = -1e9f; };
    Cand best;
    for (int attempt = 0; attempt < 8; ++attempt) {
        Cand c;
        c.p = makePalette(in, z, r);
        c.d = layout(c.p, z, r);
        if (!valid(c.d)) continue;
        c.flag.type = c.d.type;
        c.flag.colors = c.d.colors;

        const bool wantCharge = in.alwaysCharge || r.chance(c.d.chargeChance);
        if (wantCharge && c.d.chargeChance > 0.0f) {
            const bool hate = in.allowHate && r.chance(in.hateChance);
            std::vector<Charge> pool;
            for (const Charge& ch : vocab) if (ch.hate == hate) pool.push_back(ch);
            if (pool.empty()) pool = clean;
            c.ch = r.pick(pool);
            charge(c.flag, c.d, c.p, vocab, c.ch, in.provinces, r);
            c.charged = true;
        }

        // Originality: never a flag that is already flying, nor the parent's
        // pattern in the parent's colours.
        bool copy = false;
        if (in.existing)
            for (const FlagPattern& e : *in.existing)
                if (samePattern(e, c.flag)) { copy = true; break; }
        if (copy) continue;
        if (in.looksTaken && in.looksTaken(c.flag)) continue;

        float score = std::min(60.0f, minTouching(c.d));
        score -= 6.0f * c.d.complexity;
        score -= 4.0f * std::max(0, (int)c.flag.colors.size() - 3);
        if (c.charged && c.flag.symbols.size() > 1) score -= 3.0f;
        score += r.range(0.0f, 14.0f);
        c.score = score;
        if (c.score > best.score) best = c;
    }

    if (best.score < -1e8f) {
        // Nothing passed: the plainest flag that cannot fail -- a colour with a white band.
        Palette p = makePalette(in, z, r);
        best.flag.type = FlagType::HSTRIPES_3;
        best.flag.colors = {p.P, kWhite, p.P};
        best.p = p;
    }

    Result out;
    out.primary = best.p.P;
    out.actual = best.flag;
    out.censored = best.flag;
    // The censored build takes a clean charge from the same vocabulary, in the
    // same place and colour: a flag of the same movement, not a blurred one.
    for (FlagSymbol& s : out.censored.symbols)
        if (isHateSymbol(s)) {
            const Charge& alt = clean[(size_t)(seed % std::max<size_t>(1, clean.size()))];
            s.type = alt.type;
            s.text = alt.svg ? alt.svg : "";
        }
    return out;
}

}  // namespace flaggen
