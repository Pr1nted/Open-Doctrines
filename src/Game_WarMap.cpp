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
#include "i18n/Locale.h"
#include "util/LoadLog.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <queue>
#include <unordered_map>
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
        for (auto& [pid, cid] : snaps[i].owner) {
            if (pid <= 0 || pid >= MAX_PID || cid == 0) continue;
            auto it = snaps[i - 1].owner.find(pid);
            if (it == snaps[i - 1].owner.end() || it->second != cid) { hit[pid] = 1; any = true; }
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
    const bool chart = m_historyChart != HC_NONE && W >= 480;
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
        for (auto& [p, c] : a.owner) if (p > 0 && p < MAX_PID) C.ownA[p] = c;
        for (auto& [p, c] : b.owner) if (p > 0 && p < MAX_PID) C.ownB[p] = c;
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
    std::unordered_map<int, Color> colCache;
    auto colOf = [&](int cid) -> Color {
        if (cid == 0) return UNOWNED;
        auto it = colCache.find(cid);
        if (it != colCache.end()) return it->second;
        const Country* c = m_countries.getCountry(cid);
        // A little paper in every colour: the muted atlas look, and it keeps
        // the dark front lines and names readable on the brightest flags.
        Color col = c ? mix(c->color, PAPER, 0.16f) : UNOWNED;
        colCache[cid] = col;
        return col;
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

    // ── Ships ──
    const size_t nShips = std::min(a.ships.size(), b.ships.size());
    const float tt = moving ? t : 0.0f;
    for (size_t i = 0; i < nShips; ++i) {
        const double lat = a.ships[i].lat + (b.ships[i].lat - a.ships[i].lat) * tt;
        const double lon = a.ships[i].lon + (b.ships[i].lon - a.ships[i].lon) * tt;
        const float sx = (float)(((lon + 180.0) / 360.0 - view[0]) / view[2] * W);
        const float sy = (float)(((90.0 - lat) / 180.0 - view[1]) / view[3] * H);
        if (sx < -4 || sy < -4 || sx > W + 4 || sy > H + 4) continue;
        const Country* c = m_countries.getCountry(b.ships[i].countryId);
        const Color col = c ? c->color : Color{220, 220, 220, 255};
        // A small hull in its colour on a dark keel: there, not shouting.
        const float rr = std::clamp(W / 900.0f / view[2], 1.0f, W / 320.0f);
        thickLine(rgba, W, H, sx - rr, sy, sx + rr, sy, rr * 0.75f, Color{12, 18, 30, 255}, 0.8f);
        thickLine(rgba, W, H, sx - rr, sy, sx + rr, sy, rr * 0.4f, col, 0.9f);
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

    // ── Names on the land ──
    std::string dataDir = m_dataDir;
    if (dataDir.empty() && !m_configPath.empty()) {
        const size_t s = m_configPath.find_last_of("/\\");
        dataDir = s == std::string::npos ? std::string() : m_configPath.substr(0, s + 1);
    }
    if (dataDir.empty()) dataDir = "data/";
    CpuFont& F = font();
    const bool haveFont = F.ensure(dataDir);


    if (haveFont) {
        struct Acc { double sx = 0, sy = 0; long n = 0; int x0 = 1 << 30, x1 = -1; };
        std::unordered_map<int, Acc> acc;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const int c = cur[(size_t)y * W + x];
                if (c <= 0 || c >= SPC_CID) continue;
                Acc& A = acc[c];
                A.sx += x; A.sy += y; ++A.n;
                A.x0 = std::min(A.x0, x); A.x1 = std::max(A.x1, x);
            }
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

    // ── The chart ──
    const int headTurn = (moving && t >= 0.5f) ? b.turn : a.turn;
    const std::string when = drawableOr(historyDateFor(headTurn), historyDateFor(headTurn, true));
    const std::string heading = when.empty()
        ? drawableOr(TextFormat(T("Turn %d"), headTurn), TextFormat("Turn %d", headTurn)) : when;
    if (haveFont && chart) {
        auto totals = [&](const TurnSnapshot& s) {
            std::unordered_map<int, double> v;
            switch (m_historyChart) {
            case HC_ARMY:
                for (auto& [pid, us] : s.units) for (auto& [cid, n] : us) v[cid] += (double)n;
                break;
            case HC_LAND:
                for (auto& [pid, cid] : s.owner) v[cid] += 1.0;
                break;
            case HC_POP:
                for (auto& [pid, cid] : s.owner) {
                    auto it = s.population.find(pid);
                    if (it != s.population.end()) v[cid] += (double)it->second;
                }
                break;
            case HC_NAVY:
                for (auto& sh : s.ships) v[sh.countryId] += 1.0;
                break;
            default: break;
            }
            // Nobody's, the blocked sea-land and the spectator are not players.
            for (auto it = v.begin(); it != v.end();)
                it = (it->first <= 0 || it->first >= SPC_CID || it->second <= 0 ||
                      !m_countries.getCountry(it->first)) ? v.erase(it) : std::next(it);
            return v;
        };
        const auto va = totals(a);
        const auto vb = moving ? totals(b) : va;

        const int fsTitle = std::max(9, H / 34), fsDate = std::max(12, H / 20);
        const int rowsMax = 15;
        const int headerH = fsTitle + fsDate + H / 40;
        const int rowArea = (int)(H * 0.92f) - panelY - headerH;
        const int rows = std::clamp(rowArea / std::max(1, H / 30), 5, rowsMax);
        const int rowH = rowArea / rows;
        const int fsRow = std::clamp(rowH * 9 / 20, 7, 22);

        // Soft rank. Every bar's place is how many others are bigger, each
        // counted by a logistic in the gap between them -- so two countries
        // whose numbers cross slide past each other over the frames where they
        // are close, instead of trading places in one jump. Values move
        // linearly through a turn, so the end of one transition is exactly the
        // start of the next and the chart never jerks at a turn boundary.
        auto topOf = [&](const std::unordered_map<int, double>& v, int k) {
            std::vector<std::pair<double, int>> o;
            for (auto& [cid, x] : v) o.push_back({x, cid});
            std::sort(o.begin(), o.end(), [](auto& l, auto& r) {
                return l.first != r.first ? l.first > r.first : l.second < r.second; });
            if ((int)o.size() > k) o.resize(k);
            return o;
        };
        std::vector<int> cands;
        for (auto& e : topOf(va, rows + 4)) cands.push_back(e.second);
        for (auto& e : topOf(vb, rows + 4))
            if (std::find(cands.begin(), cands.end(), e.second) == cands.end()) cands.push_back(e.second);
        struct Row { int cid; double v; float pos; };
        std::vector<Row> rowsV;
        const float tv = moving ? t : 0.0f;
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
                // apart are two rows, whether they are 80 million or 8 000.
                // Equal values tie-break by id, so a pair never shares a row.
                const double gap = 0.004 * std::max(std::fabs(o.v), std::fabs(r.v)) + 1.0;
                const double d = (o.v - r.v) / gap + (o.v == r.v ? (o.cid < r.cid ? 1.5 : -1.5) : 0.0);
                pos += 1.0 / (1.0 + std::exp(-d * 4.0));
            }
            r.pos = (float)pos;
        }
        double vmax = 1.0;
        for (auto& r : rowsV) if (r.pos < rows - 0.5f) vmax = std::max(vmax, r.v);

        const int panelH = headerH + rows * rowH + H / 60;
        fillRect(rgba, W, H, panelX, panelY, panelW, panelH, Color{22, 23, 28, 255}, 0.86f);
        static const char* TITLES[] = {"Army size", "Territory", "Population", "Navy"};
        const int padX = std::max(6, W / 120);
        F.draw(rgba, W, H, panelX + padX, panelY + H / 120, drawableOr(T(TITLES[m_historyChart]), TITLES[m_historyChart]), fsTitle,
               Color{170, 172, 180, 255}, 1.0f);
        F.draw(rgba, W, H, panelX + padX, panelY + H / 120 + fsTitle, heading, fsDate,
               Color{240, 240, 242, 255}, 1.0f);
        F.draw(rgba, W, H, panelX + padX + 1, panelY + H / 120 + fsTitle, heading, fsDate,
               Color{240, 240, 242, 255}, 0.6f);   // a touch of weight
        fillRect(rgba, W, H, panelX, panelY + headerH, panelW, 1, Color{70, 72, 80, 255}, 1.0f);

        const int labelW = (int)(panelW * 0.34f);
        const int barX = panelX + padX + labelW + padX / 2;
        const int numW = F.measure("00 000 000", fsRow) + padX;
        const int barMax = std::max(10, panelX + panelW - padX - numW - barX);
        std::sort(rowsV.begin(), rowsV.end(), [](auto& l, auto& r) { return l.pos > r.pos; });
        for (auto& r : rowsV) {
            if (r.pos > rows - 0.05f) continue;
            const float alpha = std::clamp((float)rows - r.pos, 0.0f, 1.0f);
            const int y = panelY + headerH + H / 120 + (int)(r.pos * rowH);
            const Country* c = m_countries.getCountry(r.cid);
            if (!c) continue;
            // The name, right-aligned against its bar, on two lines when long.
            std::string name = drawableOr(od::i18n::properName(c->name), c->name);
            std::vector<std::string> lines{name};
            if (F.measure(name, fsRow) > labelW) {
                size_t best = std::string::npos;
                for (size_t k = name.find(' '); k != std::string::npos; k = name.find(' ', k + 1))
                    if (best == std::string::npos ||
                        std::abs((long)k - (long)name.size() / 2) < std::abs((long)best - (long)name.size() / 2))
                        best = k;
                if (best != std::string::npos) lines = {name.substr(0, best), name.substr(best + 1)};
                for (auto& ln : lines) {
                    while (ln.size() > 1 && F.measure(ln + "\xE2\x80\xA6", fsRow) > labelW) {
                        // Back off one whole UTF-8 character.
                        size_t e = ln.size() - 1;
                        while (e > 0 && ((unsigned char)ln[e] & 0xC0) == 0x80) --e;
                        ln.erase(e);
                        if (F.measure(ln + "\xE2\x80\xA6", fsRow) <= labelW) { ln += "\xE2\x80\xA6"; break; }
                    }
                }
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
            const std::string num = groupDigits((long long)std::llround(r.v));
            F.draw(rgba, W, H, barX + bw + padX / 2, y + (rowH - fsRow) / 2, num, fsRow,
                   Color{232, 232, 236, 255}, alpha);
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
