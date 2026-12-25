// The war-map timelapse: a campaign map of the whole game, drawn on the CPU.
//
// Classic (renderHistoryFrame) cross-fades each province from one owner to the
// next. Here a captured province is TAKEN: the conqueror's colour pushes in
// from the side it already held, unevenly -- some stretches of the front race
// ahead, others hold -- with the front drawn as a line, the advance as an
// arrow, the countries named on their own land and, beside the map, a ranked
// chart of whatever the player chose to compare.
//
// Everything is drawn into an RGBA buffer with no GL, for the same reason the
// classic frame is: --export-timelapse runs with no window, and the in-game
// preview, the playback and the GIF all have to be the same picture.
#include "Game.h"
#include "SaveManager.h"
#include "json.hpp"
#include "renderer/FlagRenderer.h"
#include "i18n/Locale.h"
#include "util/LoadLog.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <tuple>
#include <functional>
#include <vector>

namespace {

// ─── Text, rasterised on the CPU ─────────────────────────────────────────────
//
// raylib's LoadFontData is stb_truetype with no texture upload, so it works
// headless. One glyph per (codepoint, size), on first use: a chart shows a few
// dozen distinct letters at three sizes, and a whole alphabet up front at
// every size the labels pick would be most of the work of a short export.
struct Glyph { int w = 0, h = 0, ox = 0, oy = 0, adv = 0; std::vector<uint8_t> a; };

class CpuFont {
public:
    bool ensure(const std::string& dataDir) {
        if (m_tried) return !m_data.empty();
        m_tried = true;
        for (const char* f : {"fonts/DejaVuSans.ttf", "fonts/AtkinsonHyperlegible-Regular.ttf"}) {
            const std::string p = dataDir + f;
            int n = 0;
            unsigned char* d = LoadFileData(p.c_str(), &n);
            if (d && n > 0) { m_data.assign(d, d + n); UnloadFileData(d); break; }
            if (d) UnloadFileData(d);
        }
        if (m_data.empty()) LoadLog() << "  War map: no font under " << dataDir << "fonts/" << std::endl;
        return !m_data.empty();
    }
    const Glyph& glyph(int cp, int size) {
        auto& m = m_cache[size];
        auto it = m.find(cp);
        if (it != m.end()) return it->second;
        Glyph g;
        int count = 0;
        int one = cp;
        GlyphInfo* gi = m_data.empty() ? nullptr
            : LoadFontData(m_data.data(), (int)m_data.size(), size, &one, 1, FONT_DEFAULT, &count);
        if (gi && count > 0) {
            const Image& im = gi[0].image;
            g.w = im.width; g.h = im.height;
            g.ox = gi[0].offsetX; g.oy = gi[0].offsetY; g.adv = gi[0].advanceX;
            if (g.adv <= 0) g.adv = g.w;
            if (im.data && im.format == PIXELFORMAT_UNCOMPRESSED_GRAYSCALE && g.w > 0 && g.h > 0)
                g.a.assign((const uint8_t*)im.data, (const uint8_t*)im.data + (size_t)g.w * g.h);
            else { g.w = g.h = 0; }
        }
        if (gi) UnloadFontData(gi, count);
        return m.emplace(cp, std::move(g)).first->second;
    }
    int measure(const std::string& s, int size) {
        int w = 0;
        for (size_t i = 0; i < s.size();) {
            int len = 1;
            const int cp = GetCodepointNext(s.c_str() + i, &len);
            i += (size_t)std::max(1, len);
            w += glyph(cp, size).adv;
        }
        return w;
    }
    // y is the top of the line.
    void draw(std::vector<uint8_t>& rgba, int W, int H, int x, int y,
              const std::string& s, int size, Color col, float alpha) {
        int pen = x;
        for (size_t i = 0; i < s.size();) {
            int len = 1;
            const int cp = GetCodepointNext(s.c_str() + i, &len);
            i += (size_t)std::max(1, len);
            const Glyph& g = glyph(cp, size);
            for (int gy = 0; gy < g.h; ++gy) {
                const int py = y + g.oy + gy;
                if (py < 0 || py >= H) continue;
                for (int gx = 0; gx < g.w; ++gx) {
                    const int px = pen + g.ox + gx;
                    if (px < 0 || px >= W) continue;
                    const float a = g.a[(size_t)gy * g.w + gx] / 255.0f * alpha;
                    if (a <= 0.0f) continue;
                    uint8_t* o = &rgba[((size_t)py * W + px) * 4];
                    o[0] = (uint8_t)(o[0] + (col.r - o[0]) * a);
                    o[1] = (uint8_t)(o[1] + (col.g - o[1]) * a);
                    o[2] = (uint8_t)(o[2] + (col.b - o[2]) * a);
                }
            }
            pen += g.adv;
        }
    }
private:
    bool m_tried = false;
    std::vector<unsigned char> m_data;
    std::unordered_map<int, std::unordered_map<int, Glyph>> m_cache;
};

CpuFont& font() { static CpuFont f; return f; }

// ─── Small raster helpers ───────────────────────────────────────────────────
inline void blendPx(std::vector<uint8_t>& rgba, int W, int H, int x, int y, Color c, float a) {
    if (x < 0 || y < 0 || x >= W || y >= H || a <= 0.0f) return;
    uint8_t* o = &rgba[((size_t)y * W + x) * 4];
    if (a > 1.0f) a = 1.0f;
    o[0] = (uint8_t)(o[0] + (c.r - o[0]) * a);
    o[1] = (uint8_t)(o[1] + (c.g - o[1]) * a);
    o[2] = (uint8_t)(o[2] + (c.b - o[2]) * a);
}

void fillRect(std::vector<uint8_t>& rgba, int W, int H, int x0, int y0, int w, int h, Color c, float a) {
    for (int y = std::max(0, y0); y < std::min(H, y0 + h); ++y)
        for (int x = std::max(0, x0); x < std::min(W, x0 + w); ++x) blendPx(rgba, W, H, x, y, c, a);
}

// A segment of width `r*2`, antialiased by distance.
void thickLine(std::vector<uint8_t>& rgba, int W, int H, float ax, float ay, float bx, float by,
               float r, Color c, float alpha) {
    const int x0 = (int)std::floor(std::min(ax, bx) - r - 1), x1 = (int)std::ceil(std::max(ax, bx) + r + 1);
    const int y0 = (int)std::floor(std::min(ay, by) - r - 1), y1 = (int)std::ceil(std::max(ay, by) + r + 1);
    const float dx = bx - ax, dy = by - ay, L2 = std::max(1e-4f, dx * dx + dy * dy);
    for (int y = std::max(0, y0); y <= std::min(H - 1, y1); ++y)
        for (int x = std::max(0, x0); x <= std::min(W - 1, x1); ++x) {
            const float px = x + 0.5f - ax, py = y + 0.5f - ay;
            const float t = std::clamp((px * dx + py * dy) / L2, 0.0f, 1.0f);
            const float qx = px - dx * t, qy = py - dy * t;
            const float d = std::sqrt(qx * qx + qy * qy);
            const float cov = std::clamp(r + 0.5f - d, 0.0f, 1.0f);
            if (cov > 0) blendPx(rgba, W, H, x, y, c, cov * alpha);
        }
}

void fillTri(std::vector<uint8_t>& rgba, int W, int H, float ax, float ay, float bx, float by,
             float cx, float cy, Color c, float alpha) {
    const int x0 = (int)std::floor(std::min({ax, bx, cx})), x1 = (int)std::ceil(std::max({ax, bx, cx}));
    const int y0 = (int)std::floor(std::min({ay, by, cy})), y1 = (int)std::ceil(std::max({ay, by, cy}));
    auto edge = [](float x0, float y0, float x1, float y1, float x, float y) {
        return (x - x0) * (y1 - y0) - (y - y0) * (x1 - x0);
    };
    const float area = edge(ax, ay, bx, by, cx, cy);
    if (std::fabs(area) < 1e-3f) return;
    for (int y = std::max(0, y0); y <= std::min(H - 1, y1); ++y)
        for (int x = std::max(0, x0); x <= std::min(W - 1, x1); ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            const float w0 = edge(bx, by, cx, cy, px, py) / area;
            const float w1 = edge(cx, cy, ax, ay, px, py) / area;
            const float w2 = edge(ax, ay, bx, by, px, py) / area;
            if (w0 >= 0 && w1 >= 0 && w2 >= 0) blendPx(rgba, W, H, x, y, c, alpha);
        }
}

// Smooth value noise: what makes one stretch of a front stall while the next
// one runs.
// A disc and a ring, antialiased by distance from the centre.
void fillDisc(std::vector<uint8_t>& rgba, int W, int H, float cx, float cy, float r, Color c, float a) {
    for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); ++y)
        for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); ++x) {
            const float d = std::hypot(x + 0.5f - cx, y + 0.5f - cy);
            blendPx(rgba, W, H, x, y, c, a * std::clamp(r + 0.5f - d, 0.0f, 1.0f));
        }
}
void ring(std::vector<uint8_t>& rgba, int W, int H, float cx, float cy, float r, float hw, Color c, float a) {
    const float R = r + hw;
    for (int y = (int)(cy - R - 1); y <= (int)(cy + R + 1); ++y)
        for (int x = (int)(cx - R - 1); x <= (int)(cx + R + 1); ++x) {
            const float d = std::fabs(std::hypot(x + 0.5f - cx, y + 0.5f - cy) - r);
            blendPx(rgba, W, H, x, y, c, a * std::clamp(hw + 0.5f - d, 0.0f, 1.0f));
        }
}

inline float hash2(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xffff) / 65535.0f;
}
float vnoise(float x, float y, uint32_t seed) {
    const int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    const float a = hash2(xi, yi, seed), b = hash2(xi + 1, yi, seed);
    const float c = hash2(xi, yi + 1, seed), d = hash2(xi + 1, yi + 1, seed);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
}

inline float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }

inline Color mix(Color a, Color b, float t) {
    return Color{(uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t),
                 (uint8_t)(a.b + (b.b - a.b) * t), 255};
}
inline Color scale(Color a, float k) {
    return Color{(uint8_t)std::min(255.0f, a.r * k), (uint8_t)std::min(255.0f, a.g * k),
                 (uint8_t)std::min(255.0f, a.b * k), 255};
}

// "19 370", "1.25M": the chart's numbers.
std::string groupDigits(long long v) {
    if (v >= 100000000LL) {
        char b[32];
        snprintf(b, sizeof b, v >= 1000000000LL ? "%.2fB" : "%.1fM",
                 v >= 1000000000LL ? v / 1e9 : v / 1e6);
        return b;
    }
    std::string s = std::to_string(v < 0 ? -v : v), out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i && (s.size() - i) % 3 == 0) out += ' ';
        out += s[i];
    }
    return v < 0 ? "-" + out : out;
}

constexpr int MAX_PID = 65536;   // ids are uint16 in the save format

struct WarTrack { float au, av, bu, bv; double va, vb; int cid, pa, pb; };

// The frame's font is DejaVu Sans: Latin, Greek, Cyrillic, Armenian, Georgian.
// A word in any other script -- Chinese, Arabic, Devanagari -- would come out
// as empty boxes burned into a GIF, so those languages get the English text.
bool drawable(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        int len = 1;
        const int cp = GetCodepointNext(s.c_str() + i, &len);
        i += (size_t)std::max(1, len);
        const bool ok = cp < 0x0590                       // Latin, Greek, Cyrillic, Armenian
                     || (cp >= 0x10A0 && cp <= 0x10FF)    // Georgian
                     || (cp >= 0x1E00 && cp <= 0x1EFF)    // Latin Extended Additional (Vietnamese)
                     || (cp >= 0x2000 && cp <= 0x206F);   // punctuation, the ellipsis
        if (!ok) return false;
    }
    return true;
}
std::string drawableOr(const std::string& loc, const std::string& en) { return drawable(loc) ? loc : en; }

// Something that persists between two turns -- an army, a ship -- matched by
// owner and nearness, so it glides from where it was to where it went. What
// has no partner close enough fades out where it was, or in where it is,
// instead of flying across the map to whatever happened to share its index.
struct TItem { int cid; float u, v; double val; int pid; };
void matchTracks(const std::vector<TItem>& A, const std::vector<TItem>& B, float maxD, float aspect,
                 std::vector<WarTrack>& out) {
    out.clear();
    std::unordered_map<int, std::pair<std::vector<int>, std::vector<int>>> by;
    for (int i = 0; i < (int)A.size(); ++i) by[A[i].cid].first.push_back(i);
    for (int i = 0; i < (int)B.size(); ++i) by[B[i].cid].second.push_back(i);
    std::vector<std::tuple<float, int, int>> pairs;
    for (auto& [cid, g] : by) {
        pairs.clear();
        for (int ia : g.first)
            for (int ib : g.second) {
                const float du = A[ia].u - B[ib].u, dv = (A[ia].v - B[ib].v) * aspect;
                const float d = std::sqrt(du * du + dv * dv);
                if (d <= maxD) pairs.emplace_back(d, ia, ib);
            }
        std::sort(pairs.begin(), pairs.end());
        std::unordered_set<int> ua, ub;
        for (auto& [d, ia, ib] : pairs) {
            if (ua.count(ia) || ub.count(ib)) continue;
            ua.insert(ia); ub.insert(ib);
            out.push_back({A[ia].u, A[ia].v, B[ib].u, B[ib].v, A[ia].val, B[ib].val, cid, A[ia].pid, B[ib].pid});
        }
        for (int ia : g.first)
            if (!ua.count(ia)) out.push_back({A[ia].u, A[ia].v, A[ia].u, A[ia].v, A[ia].val, 0.0, cid, A[ia].pid, A[ia].pid});
        for (int ib : g.second)
            if (!ub.count(ib)) out.push_back({B[ib].u, B[ib].v, B[ib].u, B[ib].v, 0.0, B[ib].val, cid, B[ib].pid, B[ib].pid});
    }
}

} // namespace

// What a frame can reuse from the last one: the province under every output
// pixel (fixed until the size or the raster changes), and the shape of the
// current turn's advances (fixed until the playhead crosses into another turn).
struct Game::WarMapCache {
    int W = 0, H = 0, gen = -1;
    float view[4] = {-1, -1, -1, -1};
    const void* img = nullptr;
    std::vector<uint16_t> pid;       // province id per output pixel; 0 = sea

    int ta = -1, tb = -1;            // the transition below belongs to turns ta->tb
    std::vector<int> ownA, ownB;     // owner per province id
    std::vector<float> thr;          // when a pixel falls, 0..1; -1 = not in play
    std::vector<int32_t> comp;       // which advance a pixel belongs to
    struct Arrow { float sx, sy, ex, ey, w; int cid; };
    std::vector<Arrow> arrows;

    // Province centres as fractions of the map, for the armies.
    const void* cImg = nullptr; int cGen = -1;
    std::vector<float> cu, cv;
    // Armies and ships for the transition mta->mtb, matched across it.
    int mta = -1, mtb = -1;
    std::vector<WarTrack> units, ships;
    double unitMin = 0.0, unitMax = 1.0;
    // Per-frame lookups that used to be a hash per pixel.
    std::vector<Color> col;
    std::vector<int> colStamp;
    int stamp = 0;
    // Flags for the pie, rendered once per country.
    struct Flag { int w = 0, h = 0; std::vector<Color> px; };
    std::unordered_map<int, Flag> flags;
    // Each country's seat for the war and alliance lines, at both ends of the
    // transition: the owned province nearest the middle of its land.
    int sta = -1, stb = -1;
    std::unordered_map<int, std::pair<float, float>> seatA, seatB;
};

std::string Game::historyDateFor(int turn, bool english) const {
    static const char* MONTHS[] = {"January","February","March","April","May","June","July",
                                   "August","September","October","November","December"};
    // "March 1919 AD" as a count of months, with 1 BC as year 0 -- there is
    // no year zero in the calendar, so 1 BC is followed directly by 1 AD.
    auto parse = [&](const std::string& d, long& out) {
        char mb[32] = {};
        int yr = 0;
        if (d.empty() || sscanf(d.c_str(), "%31s %d", mb, &yr) < 2) return false;
        for (int i = 0; i < 12; ++i)
            if (strcmp(mb, MONTHS[i]) == 0) {
                const long y = d.find("BC") != std::string::npos ? 1 - yr : yr;
                out = y * 12 + i;
                return true;
            }
        return false;
    };
    long m = 0;
    if (parse(m_historyEndDate, m)) m -= (m_historyEndTurn - turn);   // one month a turn
    else if (parse(m_historyStartDate, m)) m += turn;
    else return {};
    long y = m >= 0 ? m / 12 : -((-m + 11) / 12);
    const int mi = (int)(m - y * 12);
    std::string out = std::string(english ? MONTHS[mi] : T(MONTHS[mi])) + " ";
    if (y <= 0) out += std::to_string(1 - y) + " " + std::string(english ? "BC" : T("BC"));
    else out += std::to_string(y);
    return out;
}

void Game::computeWarAction(const std::vector<TurnSnapshot>& snaps) {
    m_warAction[0] = m_warAction[1] = 0.0f;
    m_warAction[2] = m_warAction[3] = 1.0f;
    const Image& img = m_provinces.getImage();
    if (!img.data || snaps.size() < 2) return;
    std::vector<uint8_t> hit(MAX_PID, 0);
    bool any = false;
    for (size_t i = 1; i < snaps.size(); ++i)
        for (int pid = 1; pid < (int)snaps[i].owner.size() && pid < MAX_PID; ++pid) {
            const int cid = snaps[i].owner[pid];
            if (cid == 0) continue;
            if (TurnSnapshot::get(snaps[i - 1].owner, pid) != cid) { hit[pid] = 1; any = true; }
        }
    if (!any) return;
    const Color* src = (const Color*)img.data;
    const int mw = img.width, mh = img.height;
    int x0 = mw, y0 = mh, x1 = -1, y1 = -1;
    for (int y = 0; y < mh; y += 2)
        for (int x = 0; x < mw; x += 2) {
            const Color& c = src[(size_t)y * mw + x];
            const int id = Province::colorToId(c.r, c.g, c.b);
            if (id > 0 && id < MAX_PID && hit[id]) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
        }
    if (x1 < 0) return;
    m_warAction[0] = (float)x0 / mw; m_warAction[1] = (float)y0 / mh;
    m_warAction[2] = (float)(x1 + 1) / mw; m_warAction[3] = (float)(y1 + 1) / mh;
}

// ─── The story: what a pair of turns cannot show ──────────────────────────

struct Game::WarStory {
    int n = 0;                                            // turns; indexed by turn number
    std::vector<std::unordered_map<int, float>> series[4]; // per HistoryChart measure
    struct Event { int kind; int a, b; float weight; };   // kind: EV_*
    std::vector<std::vector<Event>> events;               // [turn]: what happened going into it
    std::vector<std::vector<std::pair<int, int>>> wars, allies;   // [turn], each pair low id first
    struct Fight { int pid; float losses; };
    std::vector<std::vector<Fight>> fights;               // [turn]: the fighting going into it
};

namespace {
enum { EV_FALLS = 0, EV_WAR = 1, EV_PEACE = 2, EV_EMERGES = 3, EV_ALLIANCE = 4 };

// One top-level value of a JSON document, as text, without parsing the rest:
// a turn's state is hundreds of kilobytes and the story wants two keys of it.
std::string jsonSection(const std::string& s, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    // Not s.find: its first-byte scan stops at every quote, and a long
    // campaign's state is megabytes of them -- most of opening its history.
    const auto hit = std::search(s.begin(), s.end(), std::boyer_moore_horspool_searcher(k.begin(), k.end()));
    if (hit == s.end()) return {};
    const size_t at = (size_t)(hit - s.begin());
    size_t i = at + k.size();
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\t' || s[i] == '\r')) ++i;
    if (i >= s.size() || (s[i] != '{' && s[i] != '[')) return {};
    int depth = 0;
    bool str = false;
    for (size_t j = i; j < s.size(); ++j) {
        const char c = s[j];
        if (str) {
            if (c == '\\') ++j;
            else if (c == '"') str = false;
            continue;
        }
        if (c == '"') str = true;
        else if (c == '{' || c == '[') ++depth;
        else if ((c == '}' || c == ']') && --depth == 0) return s.substr(i, j - i + 1);
    }
    return {};
}
// The relations table -- {"ISO":{"ISO":{"war":true,"ally":false,...}}} -- walked
// by hand. It is nine megabytes over a long campaign, booleans in nested
// objects, and a general JSON parser spent most of a second building a tree
// of it only for two flags to be read out.
template <class F>
void scanRelations(const std::string& s, F&& emit) {
    int depth = 0;
    std::string ka, kb;
    bool war = false, ally = false;
    const size_t n = s.size();
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        if (c == '"') {
            const size_t a = i + 1;
            size_t e = a;
            while (e < n && s[e] != '"') e += (s[e] == '\\') ? 2 : 1;
            size_t j = e + 1;
            while (j < n && (s[j] == ' ' || s[j] == '\n' || s[j] == '\t' || s[j] == '\r')) ++j;
            if (j < n && s[j] == ':') {
                ++j;
                while (j < n && (s[j] == ' ' || s[j] == '\n' || s[j] == '\t' || s[j] == '\r')) ++j;
                const size_t len = e - a;
                if (depth == 1) ka.assign(s, a, len);
                else if (depth == 2) { kb.assign(s, a, len); war = ally = false; }
                else if (depth == 3) {
                    const bool t = s.compare(j, 4, "true") == 0;
                    if (len == 3 && s.compare(a, 3, "war") == 0) war = t;
                    else if (len == 4 && s.compare(a, 4, "ally") == 0) ally = t;
                }
                i = j - 1;
            } else {
                i = e;
            }
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (depth == 3) emit(ka, kb, war, ally);
            --depth;
        }
    }
}
} // namespace

void Game::prepareWarStory(const std::vector<TurnSnapshot>& snaps, const std::string& savePath) {
    auto st = std::make_shared<WarStory>();
    int maxTurn = 0;
    for (auto& s : snaps) maxTurn = std::max(maxTurn, s.turn);
    const int n = maxTurn + 1;
    st->n = n;
    for (auto& v : st->series) v.assign(n, {});
    st->events.assign(n, {});
    st->wars.assign(n, {});
    st->allies.assign(n, {});
    st->fights.assign(n, {});

    // The measures, turn by turn, for the trend lines.
    for (auto& s : snaps) {
        if (s.turn < 0 || s.turn >= n) continue;
        auto& army = st->series[HC_ARMY][s.turn];
        for (auto& u : s.units) army[u.cid] += (float)u.men;
        auto& land = st->series[HC_LAND][s.turn];
        auto& pop = st->series[HC_POP][s.turn];
        for (int pid = 1; pid < (int)s.owner.size(); ++pid) {
            const int c = s.owner[pid];
            if (c <= 0 || c >= SPC_CID) continue;
            land[c] += 1.0f;
            pop[c] += (float)TurnSnapshot::get(s.population, pid);
        }
        auto& navy = st->series[HC_NAVY][s.turn];
        for (auto& sh : s.ships) navy[sh.countryId] += 1.0f;
    }

    // Who is at war and allied, and the battles still being fought, from each
    // turn's state. A save from before per-turn states simply has none.
    std::unordered_map<std::string, int> isoToCid;
    for (auto& [id, c] : m_countries.getAll()) if (!c.isoA3.empty()) isoToCid[c.isoA3] = id;
    SaveManager::forEachTurnState(savePath, maxTurn, [&](int turn, const std::string& state) {
        if (state.empty() || turn >= n) return;
        try {
            const std::string rel = jsonSection(state, "relations");
            if (!rel.empty()) {
                scanRelations(rel, [&](const std::string& ia, const std::string& ib, bool war, bool ally) {
                    if (!war && !ally) return;
                    auto ca = isoToCid.find(ia), cb = isoToCid.find(ib);
                    if (ca == isoToCid.end() || cb == isoToCid.end() || ca->second == cb->second) return;
                    const std::pair<int, int> pr = std::minmax(ca->second, cb->second);
                    (war ? st->wars : st->allies)[turn].push_back(pr);
                });
                for (auto* v : {&st->wars[turn], &st->allies[turn]}) {
                    std::sort(v->begin(), v->end());
                    v->erase(std::unique(v->begin(), v->end()), v->end());
                }
            }
            const std::string bat = jsonSection(state, "battles");
            if (!bat.empty()) {
                auto j = nlohmann::json::parse(bat);
                for (auto& e : j)
                    if (e.is_object())
                        st->fights[turn].push_back({e.value("p", 0),
                                                    (float)(e.value("ta", 0.0) + e.value("td", 0.0))});
            }
        } catch (...) {}
    });

    // Fighting also shows where ground changed hands: what the garrison lost.
    for (size_t i = 1; i < snaps.size(); ++i) {
        const auto& A = snaps[i - 1];
        const auto& B = snaps[i];
        if (B.turn < 0 || B.turn >= n) continue;
        auto& f = st->fights[B.turn];
        std::unordered_map<int, size_t> at;
        for (size_t k = 0; k < f.size(); ++k) at[f[k].pid] = k;
        for (int pid = 1; pid < (int)B.owner.size(); ++pid) {
            const int ob = B.owner[pid];
            if (ob == 0 || TurnSnapshot::get(A.owner, pid) == ob) continue;
            const float lost = (float)std::max<long long>(0, TurnSnapshot::get(A.troops, pid) - TurnSnapshot::get(B.troops, pid));
            auto it = at.find(pid);
            if (it != at.end()) f[it->second].losses = std::max(f[it->second].losses, lost);
            else f.push_back({pid, lost});
        }
        // The thirty heaviest: a world war is not a screen of sparks.
        std::sort(f.begin(), f.end(), [](auto& l, auto& r) { return l.losses > r.losses; });
        if (f.size() > 30) f.resize(30);
    }

    // Events: a country gone or come back, a war or peace, a new alliance.
    // Weighted by size, three a turn, so the banners name what mattered.
    auto landOf = [&](int turn, int cid) {
        auto& m = st->series[HC_LAND][std::clamp(turn, 0, n - 1)];
        auto it = m.find(cid);
        return it == m.end() ? 0.0f : it->second;
    };
    for (int t = 1; t < n; ++t) {
        auto& ev = st->events[t];
        const auto& L0 = st->series[HC_LAND][t - 1];
        const auto& L1 = st->series[HC_LAND][t];
        for (auto& [cid, v] : L0) if (v > 0 && !L1.count(cid)) ev.push_back({EV_FALLS, cid, 0, v});
        for (auto& [cid, v] : L1) if (v > 0 && !L0.count(cid)) ev.push_back({EV_EMERGES, cid, 0, v});
        // Turn 1 is the first state the save recorded: its wars are the
        // starting position, not news.
        if (t >= 2) {
            auto diff = [&](const std::vector<std::pair<int, int>>& now, const std::vector<std::pair<int, int>>& before,
                            int kind) {
                for (auto& pr : now)
                    if (!std::binary_search(before.begin(), before.end(), pr))
                        ev.push_back({kind, pr.first, pr.second, std::min(landOf(t, pr.first), landOf(t, pr.second))});
            };
            diff(st->wars[t], st->wars[t - 1], EV_WAR);
            diff(st->wars[t - 1], st->wars[t], EV_PEACE);
            diff(st->allies[t], st->allies[t - 1], EV_ALLIANCE);
        }
        std::sort(ev.begin(), ev.end(), [](auto& l, auto& r) {
            return l.kind != r.kind ? l.kind < r.kind : l.weight > r.weight; });
        // At most two of a kind, three in all: a turn where many fall still
        // has room for the war that felled them.
        std::vector<WarStory::Event> keep;
        int perKind[5] = {0, 0, 0, 0, 0};
        for (auto& e : ev)
            if (keep.size() < 3 && perKind[e.kind]++ < 2) keep.push_back(e);
        ev.swap(keep);
    }
    m_warStory = st;
}

void Game::renderTimelapseFrame(const TurnSnapshot& a, const TurnSnapshot& b, float t,
                                int outW, int outH, std::vector<uint8_t>& rgba) {
    if (m_historyStyle == HS_WARMAP) renderWarMapFrame(a, b, t, outW, outH, rgba);
    else renderHistoryFrame(a, b, t, outW, outH, rgba, m_historyView);
}

void Game::renderWarMapFrame(const TurnSnapshot& a, const TurnSnapshot& b, float t,
                             int W, int H, std::vector<uint8_t>& rgba) {
    rgba.assign((size_t)W * H * 4, 255);
    const Image& provImg = m_provinces.getImage();
    if (!provImg.data || W <= 0 || H <= 0) return;
    if (!m_warMap) m_warMap = std::make_shared<WarMapCache>();
    WarMapCache& C = *m_warMap;
    const size_t N = (size_t)W * H;

    // Where the chart sits, so the camera and the names stay out from under it.
    const bool chart = m_historyStats && W >= 480;
    // On the right, as in the chart-race videos: the eye reads the map first.
    const int margin = (int)(W * 0.018f), panelY = (int)(H * 0.04f);
    const int panelW = chart ? (int)(W * 0.30f) : 0;
    const int panelX = W - margin - panelW;

    // ── The camera: the theatre, placed left of the chart ──
    // du/dv are the view's size as fractions of the map, kept in the output's
    // proportions so nothing is stretched; at least 30% of the map's width,
    // or a skirmish over two provinces would be magnified into mush.
    const int mw = provImg.width, mh = provImg.height;
    float view[4];
    {
        const float k = (float)mw * H / ((float)mh * W);   // dv per du
        const float pf = chart ? (float)(margin + panelW + W / 60) / W : 0.0f;
        const float* A = m_warAction;
        const float aw = (A[2] - A[0]) * 1.24f, ah = (A[3] - A[1]) * 1.24f;
        float du = std::max({aw / (1.0f - pf), ah / k, 0.30f});
        if (du > 1.0f) du = 1.0f;
        float dv = du * k;
        if (dv > 1.0f) { dv = 1.0f; du = std::min(1.0f, 1.0f / k); }
        const float acx = (A[0] + A[2]) * 0.5f, acy = (A[1] + A[3]) * 0.5f;
        // The action centred in the part of the frame the chart leaves free.
        float u0 = acx - du * (1.0f - pf) * 0.5f;
        float v0 = acy - dv * 0.5f;
        u0 = std::clamp(u0, 0.0f, 1.0f - du);
        v0 = std::clamp(v0, 0.0f, 1.0f - dv);
        view[0] = u0; view[1] = v0; view[2] = du; view[3] = dv;
        if (m_warViewSet) std::memcpy(view, m_warView, sizeof view);
        std::memcpy(m_warLastView, view, sizeof view);
    }

    // ── The province under each output pixel ──
    if (C.W != W || C.H != H || C.gen != m_historyRasterGen || C.img != provImg.data ||
        std::memcmp(C.view, view, sizeof view) != 0) {
        C.W = W; C.H = H; C.gen = m_historyRasterGen; C.img = provImg.data;
        std::memcpy(C.view, view, sizeof view);
        C.pid.assign(N, 0);
        const Color* src = (const Color*)provImg.data;
        for (int y = 0; y < H; ++y) {
            const int sy = std::clamp((int)((view[1] + (y + 0.5f) / H * view[3]) * mh), 0, mh - 1);
            for (int x = 0; x < W; ++x) {
                const int sx = std::clamp((int)((view[0] + (x + 0.5f) / W * view[2]) * mw), 0, mw - 1);
                const Color& c = src[(size_t)sy * mw + sx];
                const int id = Province::colorToId(c.r, c.g, c.b);
                C.pid[(size_t)y * W + x] = (uint16_t)((id > 0 && id < MAX_PID) ? id : 0);
            }
        }
        C.ta = C.tb = -1;
    }

    // ── This turn's advances ──
    const bool moving = (a.turn != b.turn) && t > 0.0f;
    if (C.ta != a.turn || C.tb != b.turn) {
        C.ta = a.turn; C.tb = b.turn;
        C.ownA.assign(MAX_PID, 0);
        C.ownB.assign(MAX_PID, 0);
        for (int p = 1; p < (int)a.owner.size() && p < MAX_PID; ++p) C.ownA[p] = a.owner[p];
        for (int p = 1; p < (int)b.owner.size() && p < MAX_PID; ++p) C.ownB[p] = b.owner[p];
        C.thr.assign(N, -1.0f);
        C.comp.assign(N, -1);
        C.arrows.clear();

        std::vector<uint8_t> chg(N, 0);
        size_t nChg = 0;
        if (a.turn != b.turn)
            for (size_t i = 0; i < N; ++i) {
                const int p = C.pid[i];
                if (p && C.ownB[p] != 0 && C.ownA[p] != C.ownB[p]) { chg[i] = 1; ++nChg; }
            }
        if (nChg) {
            // Advances: connected runs of pixels taken by the same country.
            std::vector<int> stack;
            std::vector<int> compSize, compCid;
            for (size_t i = 0; i < N; ++i) {
                if (!chg[i] || C.comp[i] >= 0) continue;
                const int id = (int)compSize.size();
                const int g = C.ownB[C.pid[i]];
                compSize.push_back(0);
                compCid.push_back(g);
                stack.assign(1, (int)i);
                C.comp[i] = id;
                while (!stack.empty()) {
                    const int q = stack.back(); stack.pop_back();
                    ++compSize[id];
                    const int qx = q % W, qy = q / W;
                    const int nb[4] = {qx > 0 ? q - 1 : -1, qx + 1 < W ? q + 1 : -1,
                                       qy > 0 ? q - W : -1, qy + 1 < H ? q + W : -1};
                    for (int k : nb)
                        if (k >= 0 && chg[k] && C.comp[k] < 0 && C.ownB[C.pid[k]] == g) {
                            C.comp[k] = id; stack.push_back(k);
                        }
                }
            }

            // Ground is not uniform. Each step costs more where the noise is
            // high, so the front runs down the cheap ground and stalls on the
            // dear -- the uneven, half-held line of a real campaign map rather
            // than a straight wipe. Seeded by the turn, so a replay of the same
            // game is the same film.
            const uint32_t seed = (uint32_t)(a.turn * 7919 + b.turn * 104729 + 17);
            const float f1 = 90.0f / (float)W, f2 = 260.0f / (float)W;
            auto cost = [&](int q) {
                const float x = (float)(q % W), y = (float)(q / W);
                const float n = 0.65f * vnoise(x * f1, y * f1, seed) + 0.35f * vnoise(x * f2, y * f2, seed ^ 0x9e37u);
                return 0.25f + 2.2f * n * n;
            };
            std::vector<float> dist(N, 1e30f);
            using QE = std::pair<float, int>;
            std::priority_queue<QE, std::vector<QE>, std::greater<QE>> pq;
            auto run = [&]() {
                while (!pq.empty()) {
                    auto [d, q] = pq.top(); pq.pop();
                    if (d > dist[q]) continue;
                    const int qx = q % W, qy = q / W;
                    const int c = C.comp[q];
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (!dx && !dy) continue;
                            const int nx = qx + dx, ny = qy + dy;
                            if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                            const int k = ny * W + nx;
                            if (C.comp[k] != c) continue;
                            const float nd = d + cost(k) * ((dx && dy) ? 1.4142f : 1.0f);
                            if (nd < dist[k]) { dist[k] = nd; pq.push({nd, k}); }
                        }
                }
            };
            // Overland first: from the ground the taker already held.
            std::vector<uint8_t> reached(compSize.size(), 0);
            for (size_t i = 0; i < N; ++i) {
                if (!chg[i]) continue;
                const int g = C.ownB[C.pid[i]];
                const int qx = (int)(i % W), qy = (int)(i / W);
                const int nb[4] = {qx > 0 ? (int)i - 1 : -1, qx + 1 < W ? (int)i + 1 : -1,
                                   qy > 0 ? (int)i - W : -1, qy + 1 < H ? (int)i + W : -1};
                for (int k : nb) {
                    if (k < 0 || chg[k] || !C.pid[k]) continue;
                    if (C.ownA[C.pid[k]] == g) {
                        const float d = cost((int)i);
                        if (d < dist[i]) { dist[i] = d; pq.push({d, (int)i}); }
                        reached[C.comp[i]] = 1;
                        break;
                    }
                }
            }
            run();
            // What no land route reaches came by sea (from its coast) or by air
            // (from its middle).
            std::vector<double> cxs(compSize.size(), 0), cys(compSize.size(), 0);
            for (size_t i = 0; i < N; ++i)
                if (chg[i]) { cxs[C.comp[i]] += (double)(i % W); cys[C.comp[i]] += (double)(i / W); }
            std::vector<uint8_t> coastSeeded(compSize.size(), 0);
            for (size_t i = 0; i < N; ++i) {
                if (!chg[i] || reached[C.comp[i]]) continue;
                const int qx = (int)(i % W), qy = (int)(i / W);
                const int nb[4] = {qx > 0 ? (int)i - 1 : -1, qx + 1 < W ? (int)i + 1 : -1,
                                   qy > 0 ? (int)i - W : -1, qy + 1 < H ? (int)i + W : -1};
                for (int k : nb)
                    if (k >= 0 && !C.pid[k]) {
                        dist[i] = cost((int)i); pq.push({dist[i], (int)i});
                        coastSeeded[C.comp[i]] = 1;
                        break;
                    }
            }
            std::vector<int> best(compSize.size(), -1);
            std::vector<double> bestD(compSize.size(), 1e300);
            for (size_t i = 0; i < N; ++i) {
                if (!chg[i]) continue;
                const int c = C.comp[i];
                if (reached[c] || coastSeeded[c]) continue;
                const double mx = cxs[c] / compSize[c], my = cys[c] / compSize[c];
                const double d = (i % W - mx) * (i % W - mx) + (i / W - my) * (i / W - my);
                if (d < bestD[c]) { bestD[c] = d; best[c] = (int)i; }
            }
            for (int q : best) if (q >= 0) { dist[q] = cost(q); pq.push({dist[q], q}); }
            run();

            std::vector<float> dmax(compSize.size(), 0.0f);
            for (size_t i = 0; i < N; ++i)
                if (chg[i] && dist[i] < 1e29f) dmax[C.comp[i]] = std::max(dmax[C.comp[i]], dist[i]);
            for (size_t i = 0; i < N; ++i) {
                if (!chg[i]) continue;
                const float m = dmax[C.comp[i]];
                C.thr[i] = (dist[i] >= 1e29f || m <= 0.0f) ? 0.0f : dist[i] / m;
            }

            // One arrow per advance big enough to read: from where it started
            // to where it ended.
            const size_t minPx = std::max<size_t>(10, N / 9000);
            std::vector<double> sx(compSize.size(), 0), sy(compSize.size(), 0), sn(compSize.size(), 0);
            std::vector<double> ex(compSize.size(), 0), ey(compSize.size(), 0), en(compSize.size(), 0);
            for (size_t i = 0; i < N; ++i) {
                if (!chg[i]) continue;
                const int c = C.comp[i];
                if (C.thr[i] < 0.15f) { sx[c] += i % W; sy[c] += i / W; sn[c] += 1; }
                if (C.thr[i] > 0.80f) { ex[c] += i % W; ey[c] += i / W; en[c] += 1; }
            }
            for (size_t c = 0; c < compSize.size(); ++c) {
                if ((size_t)compSize[c] < minPx || sn[c] < 1 || en[c] < 1) continue;
                WarMapCache::Arrow ar;
                ar.sx = (float)(sx[c] / sn[c]); ar.sy = (float)(sy[c] / sn[c]);
                ar.ex = (float)(ex[c] / en[c]); ar.ey = (float)(ey[c] / en[c]);
                const float dx = ar.ex - ar.sx, dy = ar.ey - ar.sy;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len < W / 160.0f) continue;
                // Start a little behind the old line, so the arrow comes out
                // of the attacker's ground (or out of the sea, for a landing).
                const float back = (reached[c] || coastSeeded[c]) ? 0.30f : 0.0f;
                ar.sx -= dx * back; ar.sy -= dy * back;
                ar.w = std::clamp(std::sqrt((float)compSize[c]) * 0.11f, W / 300.0f, W / 100.0f);
                ar.cid = compCid[c];   // whose arrow: the taker of this advance
                C.arrows.push_back(ar);
            }
        }
    }

    const float p = moving ? smooth01(t) : 0.0f;

    // ── Owner of every pixel at this instant ──
    std::vector<int32_t> cur(N, 0);
    std::vector<uint8_t> state(N, 0);   // 1 = taken this frame, 2 = still contested
    for (size_t i = 0; i < N; ++i) {
        const int pp = C.pid[i];
        if (!pp) continue;
        if (C.thr[i] >= 0.0f) {
            const bool taken = moving && C.thr[i] < p;
            cur[i] = taken ? C.ownB[pp] : C.ownA[pp];
            state[i] = moving ? (taken ? 1 : 2) : 0;
        } else {
            cur[i] = (moving && t >= 0.5f) ? C.ownB[pp] : C.ownA[pp];
        }
    }

    // ── Fill ──
    const Color SEA = {24, 41, 66, 255}, SEA_COAST = {38, 60, 92, 255};
    const Color UNOWNED = {118, 116, 108, 255};
    const Color PAPER = {226, 222, 210, 255};
    if (C.col.size() != (size_t)MAX_PID) { C.col.assign(MAX_PID, UNOWNED); C.colStamp.assign(MAX_PID, 0); }
    const int stamp = ++C.stamp;
    auto colOf = [&](int cid) -> Color {
        if (cid <= 0 || cid >= MAX_PID) return UNOWNED;
        if (C.colStamp[cid] == stamp) return C.col[cid];
        const Country* c = m_countries.getCountry(cid);
        // A little paper in every colour: the muted atlas look, and it keeps
        // the dark front lines and names readable on the brightest flags.
        C.col[cid] = c ? mix(c->color, PAPER, 0.16f) : UNOWNED;
        C.colStamp[cid] = stamp;
        return C.col[cid];
    };
    const int stripe = std::max(3, W / 200);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const size_t i = (size_t)y * W + x;
            uint8_t* o = &rgba[i * 4];
            Color c;
            if (!C.pid[i]) {
                bool coast = (x > 0 && C.pid[i - 1]) || (x + 1 < W && C.pid[i + 1]) ||
                             (y > 0 && C.pid[i - W]) || (y + 1 < H && C.pid[i + W]);
                c = coast ? SEA_COAST : SEA;
            } else {
                c = colOf(cur[i]);
                // Ground under attack but not yet taken: hatched in the
                // attacker's colour.
                if (state[i] == 2 && ((x + y) / stripe) % 2 == 0)
                    c = mix(c, colOf(C.ownB[C.pid[i]]), 0.45f);
                // Province edges, faintly; country edges, firmly.
                const bool rightDiff = x + 1 < W && C.pid[i + 1] && C.pid[i + 1] != C.pid[i];
                const bool downDiff  = y + 1 < H && C.pid[i + W] && C.pid[i + W] != C.pid[i];
                const bool ctry = (x + 1 < W && C.pid[i + 1] && cur[i + 1] != cur[i]) ||
                                  (y + 1 < H && C.pid[i + W] && cur[i + W] != cur[i]);
                const bool shore = (x + 1 < W && !C.pid[i + 1]) || (y + 1 < H && !C.pid[i + W]) ||
                                   (x > 0 && !C.pid[i - 1]) || (y > 0 && !C.pid[i - W]);
                if (ctry) c = scale(c, 0.42f);
                else if (shore) c = scale(c, 0.70f);
                else if (rightDiff || downDiff) c = scale(c, 0.90f);
            }
            o[0] = c.r; o[1] = c.g; o[2] = c.b; o[3] = 255;
        }

    // ── The front: where taken ground meets ground still being fought for ──
    if (moving) {
        const int r = W >= 1400 ? 2 : 1;
        const Color FRONT = {28, 18, 16, 255};
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const size_t i = (size_t)y * W + x;
                if (state[i] != 1) continue;
                const bool edge = (x > 0 && state[i - 1] == 2) || (x + 1 < W && state[i + 1] == 2) ||
                                  (y > 0 && state[i - W] == 2) || (y + 1 < H && state[i + W] == 2);
                if (!edge) continue;
                for (int dy = -r + 1; dy < r; ++dy)
                    for (int dx = -r + 1; dx < r; ++dx) blendPx(rgba, W, H, x + dx, y + dy, FRONT, 0.92f);
            }
    }

    // ── Armies and fleets, matched across the turn ──
    // A ship's place in the save is an index into a list that closes up when
    // one sinks, so pairing ships by index sent half the fleet flying across
    // the oceans every turn. Pair by owner and nearness instead.
    const float aspect = (float)mh / (float)mw;
    if (C.cImg != provImg.data || C.cGen != m_historyRasterGen) {
        C.cImg = provImg.data; C.cGen = m_historyRasterGen;
        std::vector<double> su(MAX_PID, 0.0), sv(MAX_PID, 0.0), sn(MAX_PID, 0.0);
        const Color* src = (const Color*)provImg.data;
        for (int y = 0; y < mh; y += 2)
            for (int x = 0; x < mw; x += 2) {
                const Color& c = src[(size_t)y * mw + x];
                const int id = Province::colorToId(c.r, c.g, c.b);
                if (id <= 0 || id >= MAX_PID) continue;
                su[id] += x; sv[id] += y; sn[id] += 1;
            }
        C.flags.clear();
        C.cu.assign(MAX_PID, -1.0f); C.cv.assign(MAX_PID, -1.0f);
        for (int id = 1; id < MAX_PID; ++id)
            if (sn[id] > 0) { C.cu[id] = (float)((su[id] / sn[id] + 0.5) / mw); C.cv[id] = (float)((sv[id] / sn[id] + 0.5) / mh); }
        C.mta = -1;
    }
    if (C.mta != a.turn || C.mtb != b.turn) {
        C.mta = a.turn; C.mtb = b.turn;
        auto unitsOf = [&](const TurnSnapshot& s) {
            std::vector<TItem> v;
            for (auto& u : s.units) {
                if (u.pid <= 0 || u.pid >= MAX_PID || C.cu[u.pid] < 0 || u.cid <= 0 || u.cid >= SPC_CID) continue;
                v.push_back({u.cid, C.cu[u.pid], C.cv[u.pid], (double)u.men, u.pid});
            }
            return v;
        };
        auto shipsOf = [&](const TurnSnapshot& s) {
            std::vector<TItem> v;
            for (auto& sh : s.ships) {
                if (sh.countryId <= 0 || sh.countryId >= SPC_CID) continue;
                v.push_back({sh.countryId, (float)((sh.lon + 180.0) / 360.0), (float)((90.0 - sh.lat) / 180.0), 1.0, -1});
            }
            return v;
        };
        matchTracks(unitsOf(a), unitsOf(b), 0.035f, aspect, C.units);
        matchTracks(shipsOf(a), shipsOf(b), 0.05f, aspect, C.ships);
        // Only the big armies: the twenty-four largest, and nothing under 6% of
        // the largest, so the map shows where the weight is, not every garrison.
        std::vector<double> sizes;
        for (auto& tr : C.units) sizes.push_back(std::max(tr.va, tr.vb));
        std::sort(sizes.begin(), sizes.end(), std::greater<double>());
        C.unitMax = sizes.empty() ? 1.0 : std::max(1.0, sizes[0]);
        C.unitMin = sizes.empty() ? 1e300 : std::max(sizes[std::min<size_t>(23, sizes.size() - 1)], C.unitMax * 0.06);
    }
    // Where a track is at this instant, and how strongly it shows.
    const float pm = moving ? p : 0.0f;
    auto place = [&](const WarTrack& tr, float& sx, float& sy, double& val, float& alpha) {
        const float u = tr.au + (tr.bu - tr.au) * pm, v = tr.av + (tr.bv - tr.av) * pm;
        sx = (u - view[0]) / view[2] * W;
        sy = (v - view[1]) / view[3] * H;
        if (tr.va <= 0.0) { val = tr.vb; alpha = pm; }
        else if (tr.vb <= 0.0) { val = tr.va; alpha = 1.0f - pm; }
        else { val = tr.va + (tr.vb - tr.va) * pm; alpha = 1.0f; }
        if (!moving) alpha = tr.va > 0.0 ? 1.0f : 0.0f;
    };

    // ── Wars and alliances: lines between the countries' seats ──
    const WarStory* story = m_warStory && m_warStory->n > 0 ? m_warStory.get() : nullptr;
    // Turn 0 has no recorded state; its wars are turn 1's, the starting position.
    auto sTurn = [&](int turn) { return std::clamp(std::max(1, turn), 0, story->n - 1); };
    if (story) {
        if (C.sta != a.turn || C.stb != b.turn) {
            C.sta = a.turn; C.stb = b.turn;
            auto seats = [&](const TurnSnapshot& s, std::unordered_map<int, std::pair<float, float>>& out) {
                out.clear();
                std::unordered_map<int, std::array<double, 3>> mean;
                for (int pid = 1; pid < (int)s.owner.size() && pid < MAX_PID; ++pid) {
                    const int c = s.owner[pid];
                    if (c <= 0 || c >= SPC_CID || C.cu[pid] < 0) continue;
                    auto& e = mean[c];
                    e[0] += C.cu[pid]; e[1] += C.cv[pid]; e[2] += 1.0;
                }
                // The middle of an empire can be sea; its nearest province cannot.
                std::unordered_map<int, float> best;
                for (int pid = 1; pid < (int)s.owner.size() && pid < MAX_PID; ++pid) {
                    const int c = s.owner[pid];
                    if (c <= 0 || c >= SPC_CID || C.cu[pid] < 0) continue;
                    const auto& e = mean[c];
                    const float du = C.cu[pid] - (float)(e[0] / e[2]), dv = (C.cv[pid] - (float)(e[1] / e[2])) * aspect;
                    const float d = du * du + dv * dv;
                    auto it = best.find(c);
                    if (it == best.end() || d < it->second) { best[c] = d; out[c] = {C.cu[pid], C.cv[pid]}; }
                }
            };
            seats(a, C.seatA);
            seats(b, C.seatB);
        }
        auto seatAt = [&](int cid, float& sx, float& sy) {
            auto ia = C.seatA.find(cid), ib = C.seatB.find(cid);
            if (ia == C.seatA.end() && ib == C.seatB.end()) return false;
            const auto A = ia != C.seatA.end() ? ia->second : ib->second;
            const auto B = ib != C.seatB.end() ? ib->second : A;
            sx = (A.first + (B.first - A.first) * pm - view[0]) / view[2] * W;
            sy = (A.second + (B.second - A.second) * pm - view[1]) / view[3] * H;
            return true;
        };
        const auto& land = story->series[HC_LAND][sTurn(b.turn)];
        auto landOf = [&](int cid) { auto it = land.find(cid); return it == land.end() ? 0.0f : it->second; };
        // A pair in both turns is drawn whole; one only in the earlier fades
        // out across the transition, one only in the later fades in.
        auto drawPairs = [&](const std::vector<std::pair<int, int>>& PA, const std::vector<std::pair<int, int>>& PB,
                             bool war, size_t cap, float reach) {
            struct L { int a, b; float alpha, w; };
            std::vector<L> ls;
            for (auto& pr : PB)
                ls.push_back({pr.first, pr.second, std::binary_search(PA.begin(), PA.end(), pr) ? 1.0f : pm,
                              std::min(landOf(pr.first), landOf(pr.second))});
            for (auto& pr : PA)
                if (!std::binary_search(PB.begin(), PB.end(), pr))
                    ls.push_back({pr.first, pr.second, 1.0f - pm, std::min(landOf(pr.first), landOf(pr.second))});
            // The biggest pairs, so a world of treaties is not a web.
            std::sort(ls.begin(), ls.end(), [](const L& l, const L& r) { return l.w > r.w; });
            if (ls.size() > cap) ls.resize(cap);
            const float hw = std::max(0.7f, W / 1400.0f);
            for (const auto& l : ls) {
                float ax, ay, bx, by;
                // Fainter between small countries: a minor at war with half a
                // continent should not draw half a continent of red.
                const float weight = std::clamp(0.3f + l.w / 25.0f, 0.3f, 1.0f);
                if (l.alpha * weight <= 0.02f || !seatAt(l.a, ax, ay) || !seatAt(l.b, bx, by)) continue;
                if (std::max(ax, bx) < 0 || std::min(ax, bx) > W || std::max(ay, by) < 0 || std::min(ay, by) > H) continue;
                const float len = std::hypot(bx - ax, by - ay);
                // Neighbours and regional blocs; a war across an ocean is
                // named in the banners instead of drawn as a line over it.
                if (len < 4.0f || len > reach / view[2] * W) continue;
                if (war) {
                    thickLine(rgba, W, H, ax, ay, bx, by, hw + 1.0f, Color{24, 10, 8, 255}, 0.55f * l.alpha * weight);
                    thickLine(rgba, W, H, ax, ay, bx, by, hw, Color{226, 58, 44, 255}, 0.85f * l.alpha * weight);
                } else {
                    // Dashed: allied, not fighting.
                    const float dash = std::max(4.0f, W / 140.0f);
                    for (float d0 = 0; d0 < len; d0 += dash * 2) {
                        const float d1 = std::min(len, d0 + dash);
                        thickLine(rgba, W, H, ax + (bx - ax) * d0 / len, ay + (by - ay) * d0 / len,
                                  ax + (bx - ax) * d1 / len, ay + (by - ay) * d1 / len, hw * 0.85f,
                                  Color{96, 156, 240, 255}, 0.7f * l.alpha * weight);
                    }
                }
                fillDisc(rgba, W, H, ax, ay, hw * 2.2f, war ? Color{226, 58, 44, 255} : Color{96, 156, 240, 255}, 0.8f * l.alpha * weight);
                fillDisc(rgba, W, H, bx, by, hw * 2.2f, war ? Color{226, 58, 44, 255} : Color{96, 156, 240, 255}, 0.8f * l.alpha * weight);
            }
        };
        drawPairs(story->allies[sTurn(a.turn)], story->allies[sTurn(b.turn)], false, 14, 0.16f);
        drawPairs(story->wars[sTurn(a.turn)], story->wars[sTurn(b.turn)], true, 24, 0.22f);
    }
    {
        const float rr = std::clamp(W / 900.0f / view[2], 1.0f, W / 320.0f);
        for (const auto& tr : C.ships) {
            float sx, sy, alpha; double val;
            place(tr, sx, sy, val, alpha);
            if (alpha <= 0.02f || sx < -4 || sy < -4 || sx > W + 4 || sy > H + 4) continue;
            const Country* c = m_countries.getCountry(tr.cid);
            const Color col = c ? c->color : Color{220, 220, 220, 255};
            // A small hull in its colour on a dark keel: there, not shouting.
            thickLine(rgba, W, H, sx - rr, sy, sx + rr, sy, rr * 0.75f, Color{12, 18, 30, 255}, 0.8f * alpha);
            thickLine(rgba, W, H, sx - rr, sy, sx + rr, sy, rr * 0.4f, col, 0.9f * alpha);
        }
    }

    // ── Arrows ──
    if (moving) {
        const float fade = std::min(1.0f, t / 0.12f) * (t > 0.88f ? std::max(0.0f, (1.0f - t) / 0.12f) : 1.0f);
        for (const auto& ar : C.arrows) {
            const float k = 0.2f + 0.8f * p;
            const float hx = ar.sx + (ar.ex - ar.sx) * k, hy = ar.sy + (ar.ey - ar.sy) * k;
            const float dx = hx - ar.sx, dy = hy - ar.sy, len = std::sqrt(dx * dx + dy * dy);
            if (len < 2.0f) continue;
            const float ux = dx / len, uy = dy / len, nx = -uy, ny = ux;
            const float headL = ar.w * 3.0f, headW = ar.w * 2.4f;
            const float bx = hx - ux * headL, by = hy - uy * headL;
            const Country* c = m_countries.getCountry(ar.cid);
            const Color body = c ? mix(c->color, Color{255, 255, 255, 255}, 0.18f) : Color{200, 60, 50, 255};
            const Color edge = {20, 16, 14, 255};
            // Outline, then body: an arrow has to read over its own colour.
            thickLine(rgba, W, H, ar.sx, ar.sy, bx, by, ar.w + 1.2f, edge, 0.85f * fade);
            fillTri(rgba, W, H, hx + ux * 1.6f, hy + uy * 1.6f, bx + nx * (headW + 1.6f) - ux * 1.2f,
                    by + ny * (headW + 1.6f) - uy * 1.2f, bx - nx * (headW + 1.6f) - ux * 1.2f,
                    by - ny * (headW + 1.6f) - uy * 1.2f, edge, 0.85f * fade);
            thickLine(rgba, W, H, ar.sx, ar.sy, bx, by, ar.w, body, fade);
            fillTri(rgba, W, H, hx, hy, bx + nx * headW, by + ny * headW, bx - nx * headW, by - ny * headW, body, fade);
        }
    }

    // ── Battle bursts: a flash and a ring where the fighting was ──
    if (story && moving) {
        const auto& fights = story->fights[sTurn(b.turn)];
        float most = 1.0f;
        for (auto& f : fights) most = std::max(most, f.losses);
        const float base = std::clamp(W / 40.0f / std::sqrt(view[2]), 6.0f, W / 18.0f);
        for (const auto& f : fights) {
            if (f.pid <= 0 || f.pid >= MAX_PID || C.cu[f.pid] < 0) continue;
            // Staggered, so a front crackles instead of pulsing in step.
            const float st = 0.08f + 0.42f * hash2(f.pid, b.turn, 77u);
            const float k = (t - st) / 0.45f;
            if (k <= 0.0f || k >= 1.0f) continue;
            const float sx = (C.cu[f.pid] - view[0]) / view[2] * W, sy = (C.cv[f.pid] - view[1]) / view[3] * H;
            if (sx < -base || sy < -base || sx > W + base || sy > H + base) continue;
            if (chart && sx > panelX && sy < H - panelY) continue;
            const float sz = base * (0.4f + 0.6f * std::sqrt(f.losses / most));
            if (k < 0.4f) {
                const float fl = 1.0f - k / 0.4f;
                fillDisc(rgba, W, H, sx, sy, sz * 0.45f, Color{255, 120, 40, 255}, 0.45f * fl);
                fillDisc(rgba, W, H, sx, sy, sz * 0.22f, Color{255, 240, 190, 255}, 0.95f * fl);
            }
            ring(rgba, W, H, sx, sy, sz * (0.3f + 0.7f * k), std::max(0.8f, sz * 0.12f * (1.0f - k)),
                 Color{20, 10, 6, 255}, 0.5f * (1.0f - k));
            ring(rgba, W, H, sx, sy, sz * (0.3f + 0.7f * k), std::max(0.6f, sz * 0.08f * (1.0f - k)),
                 Color{255, 176, 70, 255}, 0.95f * (1.0f - k));
        }
    }

    // ── Names on the land ──
    std::string dataDir = m_dataDir;
    if (dataDir.empty() && !m_configPath.empty()) {
        const size_t s = m_configPath.find_last_of("/\\");
        dataDir = s == std::string::npos ? std::string() : m_configPath.substr(0, s + 1);
    }
    if (dataDir.empty()) dataDir = "data/";
    CpuFont& F = font();
    const bool haveFont = F.ensure(dataDir);
    auto fitName = [&](std::string name, int maxW, int fs) {
        if (F.measure(name, fs) <= maxW) return name;
        while (name.size() > 1) {
            size_t e = name.size() - 1;
            while (e > 0 && ((unsigned char)name[e] & 0xC0) == 0x80) --e;
            name.erase(e);
            if (F.measure(name + "\xE2\x80\xA6", fs) <= maxW) return name + "\xE2\x80\xA6";
        }
        return name;
    };
    auto nameOf = [&](const Country* c) { return drawableOr(od::i18n::properName(c->name), c->name); };
    // A flag, from the same pattern the game flies, as pixels for the frame.
    auto flagOf = [&](int cid) -> const WarMapCache::Flag* {
        auto it = C.flags.find(cid);
        if (it != C.flags.end()) return it->second.w ? &it->second : nullptr;
        WarMapCache::Flag& f = C.flags[cid];
        const Country* c = m_countries.getCountry(cid);
        if (!c) return nullptr;
        // dataDir, not m_dataDir: the headless export never sets the latter.
        Image im = FlagRenderer::renderImage(showsActualFlags() ? c->flagActual : c->flagCensored, 64, 32,
                                             dataDir, &m_odmJsonData);
        if (!im.data) return nullptr;
        ImageFormat(&im, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        f.w = im.width; f.h = im.height;
        f.px.assign((const Color*)im.data, (const Color*)im.data + (size_t)im.width * im.height);
        UnloadImage(im);
        return &f;
    };
    auto drawFlag = [&](const WarMapCache::Flag& f, int x0, int y0, int fw, int fh, float alpha) {
        fillRect(rgba, W, H, x0 - 1, y0 - 1, fw + 2, fh + 2, Color{10, 10, 12, 255}, 0.8f * alpha);
        for (int y = 0; y < fh; ++y)
            for (int x = 0; x < fw; ++x) {
                const Color& c = f.px[(size_t)std::min(f.h - 1, y * f.h / fh) * f.w + std::min(f.w - 1, x * f.w / fw)];
                if (c.a) blendPx(rgba, W, H, x0 + x, y0 + y, c, alpha * c.a / 255.0f);
            }
    };



    if (haveFont) {
        struct Acc { double sx = 0, sy = 0; long n = 0; int x0 = 1 << 30, x1 = -1; };
        static thread_local std::vector<int> slot;   // cid -> index into accv, -1 = none yet
        if (slot.size() != (size_t)MAX_PID) slot.assign(MAX_PID, -1);
        std::vector<std::pair<int, Acc>> acc;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const int c = cur[(size_t)y * W + x];
                if (c <= 0 || c >= SPC_CID) continue;
                if (slot[c] < 0) { slot[c] = (int)acc.size(); acc.push_back({c, Acc{}}); }
                Acc& A = acc[slot[c]].second;
                A.sx += x; A.sy += y; ++A.n;
                A.x0 = std::min(A.x0, x); A.x1 = std::max(A.x1, x);
            }
        for (auto& e : acc) slot[e.first] = -1;
        const int minSz = std::max(8, H / 60), maxSz = std::max(minSz, H / 16);
        for (auto& [cid, A] : acc) {
            if (A.n < (long)(N / 3000)) continue;
            const Country* c = m_countries.getCountry(cid);
            if (!c || c->name.empty()) continue;
            const std::string name = drawableOr(od::i18n::properName(c->name), c->name);
            int sz = std::clamp((int)(std::sqrt((double)A.n) * 0.26), minSz, maxSz);
            const int span = A.x1 - A.x0 + 1;
            int w = F.measure(name, sz);
            while (w > span * 1.05 && sz > minSz) { sz = std::max(minSz, sz * 5 / 6); w = F.measure(name, sz); }
            if (w > span * 1.25) continue;
            const int cx = (int)(A.sx / A.n), cy = (int)(A.sy / A.n);
            const int lx = cx - w / 2, ly = cy - sz / 2;
            if (chart && lx + w > panelX && ly < H - panelY) continue;
            F.draw(rgba, W, H, lx, ly, name, sz, scale(c->color, 0.30f), 0.62f);
        }
    }

    // ── The big armies: how many men, where they stand ──
    auto shortNum = [](double v) -> std::string {
        char buf[32];
        if (v >= 1e6) snprintf(buf, sizeof buf, v >= 1e7 ? "%.0fM" : "%.1fM", v / 1e6);
        else if (v >= 1e3) snprintf(buf, sizeof buf, "%.0fk", v / 1e3);
        else snprintf(buf, sizeof buf, "%.0f", v);
        return buf;
    };
    if (haveFont) {
        struct Placed { float sx, sy; int fs, w, h; float alpha; int cid, key; std::string txt; };
        std::vector<Placed> ps;
        const float zoomK = std::pow(1.0f / std::max(0.05f, view[2]), 0.25f);
        const int fsBase = std::clamp((int)(H / 44.0f * zoomK), 8, std::max(8, H / 22));
        for (const auto& tr : C.units) {
            if (std::max(tr.va, tr.vb) < C.unitMin) continue;
            float sx, sy, alpha; double val;
            place(tr, sx, sy, val, alpha);
            if (alpha <= 0.02f || val <= 0.0) continue;
            const int fs = std::max(8, (int)(fsBase * (0.85f + 0.4f * (float)std::sqrt(val / C.unitMax))));
            std::string txt = shortNum(val);
            const int w = F.measure(txt, fs) + fs * 3 / 4 + 3;   // the text, padding, a stripe of colour
            const int h = fs + fs / 3;
            if (sx + w / 2 < 0 || sy + h < 0 || sx - w / 2 > W || sy - h > H) continue;
            if (chart && sx + w / 2 > panelX) continue;
            ps.push_back({sx, sy, fs, w, h, alpha, tr.cid, pm < 0.5f ? tr.pa : tr.pb, std::move(txt)});
        }
        // Two flags in one province sit side by side, not on each other.
        std::unordered_map<int, std::vector<int>> byKey;
        for (int i = 0; i < (int)ps.size(); ++i) byKey[ps[i].key].push_back(i);
        for (auto& [k, ids] : byKey) {
            if (ids.size() < 2) continue;
            int tw = 0;
            for (int i : ids) tw += ps[i].w + 2;
            float x = -tw / 2.0f;
            for (int i : ids) { ps[i].sx += x + ps[i].w / 2.0f; x += ps[i].w + 2; }
        }
        // Largest first; a label that would cover one already placed is left
        // out, so a crowded front reads as its biggest armies, not a pile.
        std::stable_sort(ps.begin(), ps.end(), [](const Placed& l, const Placed& r) { return l.fs > r.fs; });
        std::vector<Placed> kept;
        for (auto& q : ps) {
            bool clear = true;
            for (auto& k : kept)
                if (std::fabs(q.sx - k.sx) * 2 < q.w + k.w + 2 && std::fabs(q.sy - k.sy) * 2 < q.h + k.h + 2) { clear = false; break; }
            if (clear) kept.push_back(std::move(q));
        }
        std::reverse(kept.begin(), kept.end());
        for (const auto& q : kept) {
            const Country* c = m_countries.getCountry(q.cid);
            const int x0 = (int)(q.sx - q.w / 2.0f), y0 = (int)(q.sy - q.h / 2.0f);
            const int sw = std::max(2, q.fs / 4);
            fillRect(rgba, W, H, x0 + 1, y0 + 1, q.w, q.h, Color{0, 0, 0, 255}, 0.35f * q.alpha);
            fillRect(rgba, W, H, x0, y0, q.w, q.h, Color{20, 21, 26, 255}, 0.86f * q.alpha);
            fillRect(rgba, W, H, x0, y0, sw, q.h, c ? c->color : Color{200, 200, 200, 255}, q.alpha);
            F.draw(rgba, W, H, x0 + sw + (q.w - sw - F.measure(q.txt, q.fs)) / 2, y0 + (q.h - q.fs) / 2, q.txt, q.fs,
                   Color{240, 240, 242, 255}, q.alpha);
        }
    }

    // ── Event banners: what happened, as it happens ──
    // The turn being entered's events fade in once it is under way; the
    // previous turn's fade out at its start, so the two never share a frame.
    if (story && haveFont && W >= 320) {
        auto show = [&](int turn, float alpha, int& row) {
            if (alpha <= 0.02f || turn < 1 || turn >= story->n) return;
            const int fs = std::clamp(H / 34, 9, 26);
            const int bh = fs + fs * 2 / 3, fh = fs * 3 / 4, fw = fh * 2, pad = fs / 2;
            for (const auto& e : story->events[turn]) {
                const Country* ca = m_countries.getCountry(e.a);
                const Country* cb = e.b ? m_countries.getCountry(e.b) : nullptr;
                if (!ca || (e.b && !cb)) continue;
                const std::string na = nameOf(ca), nb = cb ? nameOf(cb) : std::string();
                std::string txt;
                Color accent;
                switch (e.kind) {
                case EV_FALLS:    txt = drawableOr(TextFormat(T("%s falls"), na.c_str()), TextFormat("%s falls", na.c_str())); accent = {150, 150, 158, 255}; break;
                case EV_EMERGES:  txt = drawableOr(TextFormat(T("%s rises"), na.c_str()), TextFormat("%s rises", na.c_str())); accent = {236, 196, 80, 255}; break;
                case EV_WAR:      txt = drawableOr(TextFormat(T("%s and %s go to war"), na.c_str(), nb.c_str()), TextFormat("%s and %s go to war", na.c_str(), nb.c_str())); accent = {226, 58, 44, 255}; break;
                case EV_PEACE:    txt = drawableOr(TextFormat(T("Peace between %s and %s"), na.c_str(), nb.c_str()), TextFormat("Peace between %s and %s", na.c_str(), nb.c_str())); accent = {120, 210, 140, 255}; break;
                case EV_ALLIANCE: txt = drawableOr(TextFormat(T("%s and %s ally"), na.c_str(), nb.c_str()), TextFormat("%s and %s ally", na.c_str(), nb.c_str())); accent = {96, 156, 240, 255}; break;
                default: continue;
                }
                const int flags = cb ? 2 : 1;
                const int maxTxt = (chart ? panelX : W) - 2 * margin - flags * (fw + pad) - 3 * pad;
                txt = fitName(txt, maxTxt, fs);
                const int bw = 4 + pad + flags * (fw + pad) + F.measure(txt, fs) + pad;
                const int x0 = margin, y0 = (int)(H * 0.91f) - (row + 1) * (bh + bh / 4);
                // Slides in from the left as it fades in.
                const int dx = (int)((1.0f - std::min(1.0f, alpha * 1.5f)) * -bw * 0.15f);
                fillRect(rgba, W, H, x0 + dx + 1, y0 + 1, bw, bh, Color{0, 0, 0, 255}, 0.35f * alpha);
                fillRect(rgba, W, H, x0 + dx, y0, bw, bh, Color{20, 21, 26, 255}, 0.88f * alpha);
                fillRect(rgba, W, H, x0 + dx, y0, 4, bh, accent, alpha);
                int x = x0 + dx + 4 + pad;
                for (const Country* c : {ca, cb}) {
                    if (!c) continue;
                    if (const WarMapCache::Flag* f = flagOf(c == ca ? e.a : e.b)) drawFlag(*f, x, y0 + (bh - fh) / 2, fw, fh, alpha);
                    else fillRect(rgba, W, H, x, y0 + (bh - fh) / 2, fw, fh, c->color, alpha);
                    x += fw + pad;
                }
                F.draw(rgba, W, H, x, y0 + (bh - fs) / 2, txt, fs, Color{240, 240, 242, 255}, alpha);
                ++row;
            }
        };
        int row = 0;
        if (moving) {
            show(b.turn, std::clamp((t - 0.15f) / 0.15f, 0.0f, 1.0f), row);
            show(a.turn, std::clamp(1.0f - t / 0.12f, 0.0f, 1.0f), row);
        } else {
            show(a.turn, 1.0f, row);
        }
    }

    // ── The chart ──
    const int headTurn = (moving && t >= 0.5f) ? b.turn : a.turn;
    const std::string when = drawableOr(historyDateFor(headTurn), historyDateFor(headTurn, true));
    const std::string heading = when.empty()
        ? drawableOr(TextFormat(T("Turn %d"), headTurn), TextFormat("Turn %d", headTurn)) : when;
    if (haveFont && chart) {
        constexpr int K_ECON = 100;   // income: drawn under the army pie, not a chart of its own
        auto totals = [&](const TurnSnapshot& s, int kind) {
            std::unordered_map<int, double> v;
            switch (kind) {
            case HC_ARMY:
                for (auto& u : s.units) v[u.cid] += (double)u.men;
                break;
            case HC_LAND:
                for (int cid : s.owner) if (cid) v[cid] += 1.0;
                break;
            case HC_POP:
                for (int pid = 1; pid < (int)s.owner.size(); ++pid)
                    if (s.owner[pid]) v[s.owner[pid]] += (double)TurnSnapshot::get(s.population, pid);
                break;
            case HC_NAVY:
                for (auto& sh : s.ships) v[sh.countryId] += 1.0;
                break;
            case K_ECON:
                for (int pid = 1; pid < (int)s.owner.size(); ++pid) {
                    if (!s.owner[pid]) continue;
                    const auto inc = TurnSnapshot::get(s.income, pid);
                    v[s.owner[pid]] += (double)inc[0] + inc[1] + inc[2];
                }
                break;
            default: break;
            }
            // Nobody's, the blocked sea-land and the spectator are not players.
            for (auto it = v.begin(); it != v.end();)
                it = (it->first <= 0 || it->first >= SPC_CID || it->second <= 0 ||
                      !m_countries.getCountry(it->first)) ? v.erase(it) : std::next(it);
            return v;
        };
        const float tv = moving ? t : 0.0f;
        struct Row { int cid; double v; float pos; };
        // Soft rank. Every row's place is how many others are bigger, each
        // counted by a logistic in the gap between them -- so two countries
        // whose numbers cross slide past each other over the frames where they
        // are close, instead of trading places in one jump. Values move
        // linearly through a turn, so the end of one transition is exactly the
        // start of the next and the chart never jerks at a turn boundary.
        auto ranked = [&](const std::unordered_map<int, double>& va, const std::unordered_map<int, double>& vb,
                          int keep) {
            auto topOf = [&](const std::unordered_map<int, double>& v, int k) {
                std::vector<std::pair<double, int>> o;
                for (auto& [cid, x] : v) o.push_back({x, cid});
                std::sort(o.begin(), o.end(), [](auto& l, auto& r) {
                    return l.first != r.first ? l.first > r.first : l.second < r.second; });
                if ((int)o.size() > k) o.resize(k);
                return o;
            };
            std::vector<int> cands;
            for (auto& e : topOf(va, keep + 4)) cands.push_back(e.second);
            for (auto& e : topOf(vb, keep + 4))
                if (std::find(cands.begin(), cands.end(), e.second) == cands.end()) cands.push_back(e.second);
            std::vector<Row> rowsV;
            for (int cid : cands) {
                auto ia = va.find(cid), ib = vb.find(cid);
                const double v0 = ia == va.end() ? 0.0 : ia->second;
                const double v1 = ib == vb.end() ? 0.0 : ib->second;
                rowsV.push_back({cid, v0 + (v1 - v0) * tv, 0.0f});
            }
            for (auto& r : rowsV) {
                double pos = 0.0;
                for (auto& o : rowsV) {
                    if (o.cid == r.cid) continue;
                    // The gap is relative to the pair, not the leader: two values
                    // half a percent apart are a crossing in progress, ten percent
                    // apart are two rows. Equal values tie-break by id.
                    const double gap = 0.004 * std::max(std::fabs(o.v), std::fabs(r.v)) + 1.0;
                    const double d = (o.v - r.v) / gap + (o.v == r.v ? (o.cid < r.cid ? 1.5 : -1.5) : 0.0);
                    pos += 1.0 / (1.0 + std::exp(-d * 4.0));
                }
                r.pos = (float)pos;
            }
            std::sort(rowsV.begin(), rowsV.end(), [](auto& l, auto& r) { return l.pos > r.pos; });
            return rowsV;
        };
        const int padX = std::max(6, W / 120);
        const int fsTitle = std::max(9, H / 34), fsDate = std::max(12, H / 20);
        const int headerH = fsTitle + fsDate + H / 40;
        const int bottom = (int)(H * 0.92f);
        // ── Trend lines: the leading five over the whole game ──
        const int trendH = story && story->n >= 3 && H >= 300 ? (int)(H * 0.15f) : 0;
        auto drawTrend = [&](int kind, int top) {
            if (!trendH) return;
            const auto& series = story->series[std::clamp(kind, 0, 3)];
            const float cur = a.turn + (b.turn - a.turn) * tv;
            std::vector<std::pair<float, int>> lead;
            for (auto& [cid, v] : series[std::clamp((int)std::lround(cur), 0, story->n - 1)])
                if (v > 0 && cid > 0 && cid < SPC_CID && m_countries.getCountry(cid)) lead.push_back({v, cid});
            std::sort(lead.begin(), lead.end(), [](auto& l, auto& r) {
                return l.first != r.first ? l.first > r.first : l.second < r.second; });
            if (lead.size() > 5) lead.resize(5);
            if (lead.empty()) return;
            const int n = story->n;
            float vmax = 1.0f;
            for (int k = 0; k < n; ++k)
                for (auto& [v0, cid] : lead) {
                    auto it = series[k].find(cid);
                    if (it != series[k].end()) vmax = std::max(vmax, it->second);
                }
            const int gx = panelX + padX, gw = panelW - 2 * padX;
            const int gy = top + trendH / 8, gh = trendH - trendH / 4;
            fillRect(rgba, W, H, panelX, top, panelW, 1, Color{70, 72, 80, 255}, 1.0f);
            fillRect(rgba, W, H, gx, gy + gh, gw, 1, Color{90, 92, 100, 255}, 1.0f);
            const int step = std::max(1, n / std::max(1, gw));
            const float hw = std::max(0.6f, H / 900.0f);
            // The leader drawn last, on top.
            for (int li = (int)lead.size() - 1; li >= 0; --li) {
                const int cid = lead[li].second;
                const Color col = m_countries.getCountry(cid)->color;
                float px = -1, py = 0;
                for (int k = 0; k < n; k = (k + step < n || k == n - 1) ? k + step : n - 1) {
                    if (series[k].empty()) { if (k == n - 1) break; continue; }   // no record for that turn
                    auto it = series[k].find(cid);
                    const float v = it == series[k].end() ? 0.0f : it->second;
                    const float x = gx + gw * (float)k / (n - 1), y = gy + gh - gh * v / vmax;
                    if (px >= 0) {
                        const bool past = k <= cur + 0.5f;
                        thickLine(rgba, W, H, px, py, x, y, past ? hw * 1.4f : hw, col, past ? 1.0f : 0.25f);
                    }
                    px = x; py = y;
                    if (k == n - 1) break;
                }
            }
            const float cx = gx + gw * std::clamp(cur / (n - 1), 0.0f, 1.0f);
            fillRect(rgba, W, H, (int)cx, gy, 1, gh, Color{240, 240, 242, 255}, 0.55f);
            // Where each line is now, interpolated through the turn.
            const int k0 = std::clamp(a.turn, 0, n - 1), k1 = std::clamp(b.turn, 0, n - 1);
            for (auto& [v0, cid] : lead) {
                auto at = [&](int k) { auto it = series[k].find(cid); return it == series[k].end() ? 0.0f : it->second; };
                const float v = at(k0) + (at(k1) - at(k0)) * tv;
                fillDisc(rgba, W, H, cx, gy + gh - gh * v / vmax, hw * 2.6f, m_countries.getCountry(cid)->color, 1.0f);
            }
        };
        auto drawHeader = [&](const char* title, int panelH) {
            fillRect(rgba, W, H, panelX, panelY, panelW, panelH, Color{22, 23, 28, 255}, 0.86f);
            F.draw(rgba, W, H, panelX + padX, panelY + H / 120, drawableOr(T(title), title), fsTitle,
                   Color{170, 172, 180, 255}, 1.0f);
            F.draw(rgba, W, H, panelX + padX, panelY + H / 120 + fsTitle, heading, fsDate,
                   Color{240, 240, 242, 255}, 1.0f);
            F.draw(rgba, W, H, panelX + padX + 1, panelY + H / 120 + fsTitle, heading, fsDate,
                   Color{240, 240, 242, 255}, 0.6f);   // a touch of weight
            fillRect(rgba, W, H, panelX, panelY + headerH, panelW, 1, Color{70, 72, 80, 255}, 1.0f);
        };
        // Ranked bars: the name right-aligned against its bar, the number after it.
        auto drawBars = [&](const std::vector<Row>& rowsV, int rows, int top, int rowH, int fsRow, bool money) {
            double vmax = 1.0;
            for (auto& r : rowsV) if (r.pos < rows - 0.5f) vmax = std::max(vmax, r.v);
            const int labelW = (int)(panelW * 0.34f);
            const int barX = panelX + padX + labelW + padX / 2;
            const int numW = F.measure(money ? "$00 000 000" : "00 000 000", fsRow) + padX;
            const int barMax = std::max(10, panelX + panelW - padX - numW - barX);
            for (auto& r : rowsV) {
                if (r.pos > rows - 0.05f) continue;
                const float alpha = std::clamp((float)rows - r.pos, 0.0f, 1.0f);
                const int y = top + (int)(r.pos * rowH);
                const Country* c = m_countries.getCountry(r.cid);
                if (!c) continue;
                std::string name = nameOf(c);
                std::vector<std::string> lines{name};
                if (F.measure(name, fsRow) > labelW) {
                    size_t best = std::string::npos;
                    if (rowH >= fsRow * 2 + 2)   // room for two lines: break at the middle space
                        for (size_t k = name.find(' '); k != std::string::npos; k = name.find(' ', k + 1))
                            if (best == std::string::npos ||
                                std::abs((long)k - (long)name.size() / 2) < std::abs((long)best - (long)name.size() / 2))
                                best = k;
                    if (best != std::string::npos) lines = {name.substr(0, best), name.substr(best + 1)};
                    for (auto& ln : lines) ln = fitName(ln, labelW, fsRow);
                }
                const int lineH = fsRow + 1;
                const int textTop = y + (rowH - lineH * (int)lines.size()) / 2;
                for (size_t li = 0; li < lines.size(); ++li) {
                    const int lw = F.measure(lines[li], fsRow);
                    F.draw(rgba, W, H, barX - padX / 2 - lw, textTop + (int)li * lineH, lines[li], fsRow,
                           Color{232, 232, 236, 255}, alpha);
                }
                const int bh = std::max(3, rowH * 3 / 4);
                const int bw = std::max(2, (int)(barMax * (r.v / vmax)));
                fillRect(rgba, W, H, barX, y + (rowH - bh) / 2, bw, bh, c->color, alpha);
                const std::string d = groupDigits((long long)std::llround(r.v));
                F.draw(rgba, W, H, barX + bw + padX / 2, y + (rowH - fsRow) / 2, money ? "$" + d : d, fsRow,
                       Color{232, 232, 236, 255}, alpha);
            }
        };

        if (m_historyChart == HC_ARMY) {
            // ── Army and economy in one panel ──
            // A ring of every country's share of the men under arms, the total
            // in its hole and the largest slices carrying their flags; the
            // leading three named with their numbers; then income per turn.
            const auto va = totals(a, HC_ARMY);
            const auto vb = moving ? totals(b, HC_ARMY) : va;
            const auto ea = totals(a, K_ECON);
            const auto eb = moving ? totals(b, K_ECON) : ea;
            const int fsRow = std::clamp(H / 40, 8, 22);
            const int legendRows = 3, legendH = fsRow + fsRow / 2 + 2;
            const int econRows = 5, econRowH = std::max(fsRow + 4, H / 34);
            const int secH = fsTitle + H / 60;
            const int gaps = H / 60 * 4;
            const int pieR = std::max(12, std::min((panelW - 2 * padX) / 2 - W / 80,
                (bottom - panelY - headerH - legendRows * legendH - secH - econRows * econRowH - gaps - trendH) / 2));
            const int panelH = headerH + gaps + 2 * pieR + legendRows * legendH + secH + econRows * econRowH + trendH;
            drawHeader("Army size", panelH);

            std::vector<std::pair<double, int>> sl;
            double total = 0.0;
            {
                std::unordered_map<int, double> all = va;
                for (auto& [cid, x] : vb) all.emplace(cid, 0.0);
                for (auto& [cid, x0] : all) {
                    auto ia = va.find(cid), ib = vb.find(cid);
                    const double v0 = ia == va.end() ? 0.0 : ia->second, v1 = ib == vb.end() ? 0.0 : ib->second;
                    const double v = v0 + (v1 - v0) * tv;
                    if (v > 0) { sl.push_back({v, cid}); total += v; }
                }
            }
            std::sort(sl.begin(), sl.end(), [](auto& l, auto& r) {
                return l.first != r.first ? l.first > r.first : l.second < r.second; });
            const float pcx = panelX + panelW * 0.5f, pcy = panelY + headerH + H / 60.0f + pieR;
            const float inner = pieR * 0.52f;
            std::vector<float> ends;
            std::vector<Color> cols;
            double acc = 0.0;
            for (auto& [v, cid] : sl) {
                acc += v;
                ends.push_back((float)(acc / std::max(1e-9, total) * 6.2831853));
                const Country* c = m_countries.getCountry(cid);
                cols.push_back(c ? c->color : Color{150, 150, 150, 255});
            }
            for (int y = (int)(pcy - pieR - 1); y <= (int)(pcy + pieR + 1); ++y)
                for (int x = (int)(pcx - pieR - 1); x <= (int)(pcx + pieR + 1); ++x) {
                    if (ends.empty()) break;
                    const float dx = x + 0.5f - pcx, dy = y + 0.5f - pcy;
                    const float r = std::sqrt(dx * dx + dy * dy);
                    const float cov = std::clamp(pieR + 0.5f - r, 0.0f, 1.0f) * std::clamp(r - inner + 0.5f, 0.0f, 1.0f);
                    if (cov <= 0.0f) continue;
                    float ang = std::atan2(dx, -dy);
                    if (ang < 0) ang += 6.2831853f;
                    const size_t k = std::min(ends.size() - 1,
                        (size_t)(std::lower_bound(ends.begin(), ends.end(), ang) - ends.begin()));
                    Color c = cols[k];
                    // A hairline between slices wide enough to have an edge.
                    const float start = k ? ends[k - 1] : 0.0f;
                    if (ends.size() > 1 && (ends[k] - start) * r > 3.0f &&
                        std::min(ang - start, ends[k] - ang) * r < 0.8f)
                        c = Color{22, 23, 28, 255};
                    blendPx(rgba, W, H, x, y, c, cov);
                }
            // Flags on the slices big enough to hold one.
            const float ring = pieR - inner, midR = (pieR + inner) * 0.5f;
            for (size_t k = 0; k < sl.size() && k < 16; ++k) {
                const float start = k ? ends[k - 1] : 0.0f, span = ends[k] - start;
                // As big as the slice holds, up to two fifths of the ring.
                const int fh = (int)std::min(ring * 0.40f, span * midR / 2.6f), fw = fh * 2;
                if (fh < 6) continue;
                const WarMapCache::Flag* f = flagOf(sl[k].second);
                if (!f) continue;
                const float am = start + span * 0.5f;
                drawFlag(*f, (int)(pcx + std::sin(am) * midR - fw / 2.0f), (int)(pcy - std::cos(am) * midR - fh / 2.0f),
                         fw, fh, 1.0f);
            }
            // The total, in the hole.
            const std::string tot = groupDigits((long long)std::llround(total));
            int tfs = std::max(8, (int)(inner * 0.42f));
            while (tfs > 8 && F.measure(tot, tfs) > inner * 1.7f) --tfs;
            const int lfs = std::max(7, tfs * 3 / 5);
            const std::string tl = drawableOr(T("Total"), "Total");
            F.draw(rgba, W, H, (int)(pcx - F.measure(tl, lfs) / 2), (int)(pcy - tfs * 0.5f - lfs), tl, lfs,
                   Color{170, 172, 180, 255}, 1.0f);
            F.draw(rgba, W, H, (int)(pcx - F.measure(tot, tfs) / 2), (int)(pcy - tfs * 0.5f + 1), tot, tfs,
                   Color{240, 240, 242, 255}, 1.0f);

            // The leading three: flag, name, number, share.
            const int ly0 = (int)(pcy + pieR + H / 60.0f);
            const auto lead = ranked(va, vb, legendRows);
            const int lfh = std::max(5, legendH - 6), lfw = lfh * 2;
            const int pfs = std::max(7, fsRow * 4 / 5);
            const int pctW = F.measure("00.0%", pfs);
            for (auto& r : lead) {
                if (r.pos > legendRows - 0.05f) continue;
                const float alpha = std::clamp((float)legendRows - r.pos, 0.0f, 1.0f);
                const int y = ly0 + (int)(r.pos * legendH);
                const Country* c = m_countries.getCountry(r.cid);
                if (!c) continue;
                if (const WarMapCache::Flag* f = flagOf(r.cid)) drawFlag(*f, panelX + padX, y + (legendH - lfh) / 2, lfw, lfh, alpha);
                else fillRect(rgba, W, H, panelX + padX, y + (legendH - lfh) / 2, lfw, lfh, c->color, alpha);
                const std::string num = groupDigits((long long)std::llround(r.v));
                const std::string pct = total > 0 ? TextFormat("%.1f%%", 100.0 * r.v / total) : "";
                const int pctX = panelX + panelW - padX - pctW;
                const int nx = pctX - padX / 2 - F.measure(num, fsRow);
                const int nameX = panelX + padX + lfw + padX / 2;
                F.draw(rgba, W, H, nameX, y + (legendH - fsRow) / 2, fitName(nameOf(c), nx - nameX - padX / 2, fsRow), fsRow,
                       Color{232, 232, 236, 255}, alpha);
                F.draw(rgba, W, H, nx, y + (legendH - fsRow) / 2, num, fsRow, Color{232, 232, 236, 255}, alpha);
                F.draw(rgba, W, H, pctX + pctW - F.measure(pct, pfs), y + (legendH - pfs) / 2, pct, pfs,
                       Color{170, 172, 180, 255}, alpha);
            }

            // Income per turn.
            const int sy = ly0 + legendRows * legendH + H / 60;
            fillRect(rgba, W, H, panelX, sy - H / 120, panelW, 1, Color{70, 72, 80, 255}, 1.0f);
            F.draw(rgba, W, H, panelX + padX, sy, drawableOr(T("Income per turn"), "Income per turn"), fsTitle,
                   Color{170, 172, 180, 255}, 1.0f);
            drawBars(ranked(ea, eb, econRows), econRows, sy + secH, econRowH, fsRow, true);
            drawTrend(HC_ARMY, panelY + panelH - trendH);
        } else {
            static const char* TITLES[] = {"Army size", "Territory", "Population", "Navy"};
            const auto va = totals(a, m_historyChart);
            const auto vb = moving ? totals(b, m_historyChart) : va;
            const int rowArea = bottom - panelY - headerH - trendH;
            const int rows = std::clamp(rowArea / std::max(1, H / 30), 5, 15);
            const int rowH = rowArea / rows;
            const int fsRow = std::clamp(rowH * 9 / 20, 7, 22);
            const int panelH = headerH + rows * rowH + H / 60 + trendH;
            drawHeader(TITLES[std::clamp(m_historyChart, 0, 3)], panelH);
            drawBars(ranked(va, vb, rows), rows, panelY + headerH + H / 120, rowH, fsRow, false);
            drawTrend(m_historyChart, panelY + panelH - trendH);
        }
    } else if (haveFont && W >= 320) {
        // No chart: the date alone, where the chart's heading would be.
        const int fsDate = std::max(12, H / 20);
        const int w = F.measure(heading, fsDate);
        const int bx = W - margin - (w + W / 60);
        fillRect(rgba, W, H, bx, panelY, w + W / 60, fsDate + H / 40, Color{22, 23, 28, 255}, 0.80f);
        F.draw(rgba, W, H, bx + W / 120, panelY + H / 80, heading, fsDate, Color{240, 240, 242, 255}, 1.0f);
    }

    drawTimelapseMark(rgba, W, H);
}
