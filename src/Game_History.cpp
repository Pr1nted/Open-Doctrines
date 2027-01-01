// Turn history: browse past turns, export the playthrough as an animated GIF,
// or revert the game to an earlier turn.
//
// Everything here works off the .odsv save rather than live game state, so
// browsing history never mutates the running game. Per turn the archive holds
// turns/t_NNNNN.dat (binary province/ship/army numbers) and turns/s_NNNNN.json
// (pending orders, policies, research). Deltas store absolute values and only
// list what changed, so a turn is reconstructed by starting from the map's
// baseline and applying every delta up to it.

#include "util/JsQuote.h"
#include "Game.h"
#include "rlgl.h"
#include "Sheet.h"
#include "Theme.h"   // force-included in the client, not the server
#include "util/SoftwareGlRelaunch.h"
#include "util/LoadLog.h"
#include "TextInput.h"
#include "TimelapseMark.h"
#include "Audio.h"
#include "GameInternals.h"
#include "GifEncoder.h"
#include "SaveManager.h"
#include <filesystem>   // create_directories, for the GIF export's parent dir
#include "json.hpp"
#include "miniz.h"
#include "util/ZipLimits.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sys/stat.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace {

// Pull one entry out of an in-memory .odmap (itself a zip).
std::string odmapEntry(const std::vector<uint8_t>& odm, const char* name) {
    if (odm.empty()) return {};
    mz_zip_archive z{};
    if (!mz_zip_reader_init_mem(&z, odm.data(), odm.size(), 0)) return {};
    int idx = mz_zip_reader_locate_file(&z, name, nullptr, 0);
    std::string out;
    if (idx >= 0) {
        size_t sz = 0;
        void* d = odZipExtract(&z, idx, &sz);
        if (d) { out.assign((char*)d, sz); mz_free(d); }
    }
    mz_zip_reader_end(&z);
    return out;
}

} // namespace

// ─── Snapshot reconstruction ─────────────────────────────

// Zero-padded turn tag, matching the "%05d" format SaveManager writes with.
//
// The three call sites each built this by hand, padding with
// std::string(5 - std::to_string(turn).size(), '0'). That subtraction is
// int minus size_t, so any turn of six digits or more
// underflows to about 1.8e19 and the std::string construction throws
// length_error rather than producing a name. Unreachable at one turn per month
// -- turn 100000 is the year 10333 -- but it is an underflow, and the two sides
// also disagreed about the format past five digits. snprintf widens instead.
static std::string turnTag(int turn) {
    char buf[24];
    snprintf(buf, sizeof(buf), "%05d", turn);
    return std::string(buf);
}

bool Game::buildTurnSnapshots(const std::string& savePath, std::vector<TurnSnapshot>& out) {
    out.clear();
    SaveMetadata meta;
    try { meta = SaveManager::readMetadata(savePath); } catch (...) { return false; }

    // Turn 0 = the map's own starting state, read from the embedded .odmap so
    // this is independent of however far the live game has progressed.
    auto odm = SaveManager::extractODM(savePath);
    TurnSnapshot base;
    base.turn = 0;
    m_historyStartDate.clear();
    try {
        auto pj = odmapEntry(odm, "provinces.json");
        if (!pj.empty()) {
            auto j = nlohmann::json::parse(pj);
            for (auto& [pidStr, e] : j.items())
                TurnSnapshot::put(base.owner, std::stoi(pidStr)) = e.value("country_id", 0);
        }
        // Who stood where at the start, by flag, and how many lived where:
        // the war-map chart's turn-0 numbers. Without them its first frame
        // was all zeros and every bar grew out of nothing on turn 1.
        auto aj = odmapEntry(odm, "armies.json");
        if (!aj.empty()) {
            auto j = nlohmann::json::parse(aj);
            for (auto& [pidStr, units] : j.items()) {
                const int pid = std::stoi(pidStr);
                const int ownerCid = TurnSnapshot::get(base.owner, pid);
                long long tot = 0;
                for (auto& u : units) {
                    const long long n = u.value("count", 0LL);
                    if (n <= 0) continue;
                    base.units.push_back({pid, u.value("country_id", ownerCid), n});
                    tot += n;
                }
                if (tot > 0) TurnSnapshot::put(base.troops, pid) = tot;
            }
        }
        auto rj = odmapEntry(odm, "resources.json");
        if (!rj.empty()) {
            auto j = nlohmann::json::parse(rj);
            if (j.is_object())
                for (auto& [pidStr, e] : j.items()) {
                    if (!e.is_object() || !e.contains("industry") || !e["industry"].is_object()) continue;
                    const auto& ind = e["industry"];
                    TurnSnapshot::put(base.income, std::stoi(pidStr)) = {ind.value("income", 0.0f), ind.value("resourceIncome", 0.0f),
                                                      ind.value("popIncome", 0.0f)};
                }
        }
        auto popj = odmapEntry(odm, "population.json");
        if (!popj.empty()) {
            auto j = nlohmann::json::parse(popj);
            if (j.is_object())
                for (auto& [pidStr, v] : j.items())
                    if (v.is_number()) TurnSnapshot::put(base.population, std::stoi(pidStr)) = v.get<long long>();
        }
        auto mj = odmapEntry(odm, "metadata.json");
        if (!mj.empty()) {
            auto j = nlohmann::json::parse(mj);
            m_historyStartDate = j.value("map_date", std::string());
        }
        auto sj = odmapEntry(odm, "ships.json");
        if (!sj.empty()) {
            auto j = nlohmann::json::parse(sj);
            for (auto& e : j)
                base.ships.push_back({e.value("lat", 0.0), e.value("lon", 0.0),
                                      e.value("country_id", 0)});
        }
    } catch (...) { LoadLog() << "  History: bad baseline map data" << std::endl; }
    std::stable_sort(base.units.begin(), base.units.end(),
                     [](const TurnSnapshot::UnitRec& l, const TurnSnapshot::UnitRec& r) { return l.pid < r.pid; });
    out.reserve((size_t)std::max(0, meta.turnCount) + 1);
    out.push_back(base);

    // Apply each turn's delta on top of the previous snapshot.
    SaveReader reader(savePath);   // opened once, not once per turn
    for (int t = 1; t <= meta.turnCount; ++t) {
        TurnSnapshot cur = out.back();
        cur.turn = t;
        TurnDelta d = reader.readTurn(t);
        for (auto& p : d.provinces) {
            if (p.ownerChanged) TurnSnapshot::put(cur.owner, p.provinceId) = p.newOwner;
            if (p.populationChanged) TurnSnapshot::put(cur.population, p.provinceId) = p.newPopulation;
            if (p.incomeChanged || p.resourceIncomeChanged || p.popIncomeChanged) {
                auto& inc = TurnSnapshot::put(cur.income, p.provinceId);
                if (p.incomeChanged) inc[0] = p.newIncome;
                if (p.resourceIncomeChanged) inc[1] = p.newResourceIncome;
                if (p.popIncomeChanged) inc[2] = p.newPopIncome;
            }
        }
        for (auto& s : d.ships) {
            if (s.shipIndex < 0) continue;
            if (s.shipIndex >= (int)cur.ships.size()) cur.ships.resize(s.shipIndex + 1);
            if (s.latChanged) cur.ships[s.shipIndex].lat = s.newLat;
            if (s.lonChanged) cur.ships[s.shipIndex].lon = s.newLon;
            if (s.countryIdChanged) cur.ships[s.shipIndex].countryId = s.newCountryId;
        }
        if (!d.armies.empty()) {
            // A province named in the delta has its whole garrison replaced.
            std::vector<uint8_t> named;
            std::vector<TurnSnapshot::UnitRec> fresh;
            for (auto& a : d.armies) {
                if (a.provinceId < 0 || a.provinceId >= 65536) continue;
                if (a.provinceId >= (int)named.size()) named.resize(a.provinceId + 1, 0);
                named[a.provinceId] = 1;
                long long tot = 0;
                for (auto& u : a.units) {
                    tot += u.count;
                    if (u.count > 0) fresh.push_back({a.provinceId, u.countryId, (long long)u.count});
                }
                TurnSnapshot::put(cur.troops, a.provinceId) = tot;
            }
            std::vector<TurnSnapshot::UnitRec> merged;
            merged.reserve(cur.units.size() + fresh.size());
            for (auto& u : cur.units)
                if (u.pid >= (int)named.size() || !named[u.pid]) merged.push_back(u);
            merged.insert(merged.end(), fresh.begin(), fresh.end());
            std::stable_sort(merged.begin(), merged.end(),
                             [](const TurnSnapshot::UnitRec& l, const TurnSnapshot::UnitRec& r) { return l.pid < r.pid; });
            cur.units = std::move(merged);
        }
        // A per-turn state snapshot means this turn can be fully restored.
        // Present is enough; this used to inflate the whole snapshot to ask.
        cur.hasState = reader.hasTurnState(t);
        cur.mapEdits = std::move(d.mapEdits);   // replayed onto the raster at render time
        out.push_back(cur);
    }
    // The date the save itself reached, to count the chart's dates back from.
    // Counting forward from the map's start is a month out wherever a
    // campaign began somewhere other than turn 0's date.
    m_historyEndDate.clear();
    m_historyEndTurn = meta.turnCount;
    try {
        const std::string st = SaveManager::readState(savePath);
        if (!st.empty()) {
            auto j = nlohmann::json::parse(st);
            if (j.is_object()) m_historyEndDate = j.value("mapDate", std::string());
        }
    } catch (...) {}
    return true;
}

void Game::applyHistoryMapEdits(const TurnSnapshot& snap) {
    if (snap.mapEdits.empty() || !m_provinces.hasPixels()) return;
    const size_t total = (size_t)m_provinces.getWidth() * (size_t)m_provinces.getHeight();
    std::vector<uint32_t> px;
    for (const auto& e : snap.mapEdits) {
        // Province morph repaints to the target id; terrain SINK drowns the
        // ground, which the frame renderer draws as sea (province id 0). A
        // terrain RAISE adds bare land with no province, so there is nothing to
        // repaint until a morph puts a province on it.
        if (e.kind == 1 && e.target != 0) continue;
        const int paintId = (e.kind == 0) ? e.target : 0;
        px.clear();
        for (const auto& r : e.runs)
            if ((size_t)r.first < total) {
                // Clamped to the map: a run is read from a save or a host's turn,
                // and one claiming four billion pixels was four billion steps
                // (with start + k wrapping back onto the map).
                const size_t n = std::min<size_t>(r.second, total - (size_t)r.first);
                for (size_t k = 0; k < n; ++k) px.push_back(r.first + (uint32_t)k);
            }
        if (!px.empty()) { m_provinces.paintPixels(px.data(), px.size(), paintId); ++m_historyRasterGen; }
    }
}

// ─── Standalone map data ─────────────────────────────────

// History can be opened straight from the save browser, with no game loaded,
// so pull the province image + countries out of the save's embedded .odmap.
bool Game::loadHistoryMapData(const std::string& savePath) {
    auto odm = SaveManager::extractODM(savePath);
    if (odm.empty()) return false;

    // provinces.png bytes + provinces.json
    mz_zip_archive z{};
    if (!mz_zip_reader_init_mem(&z, odm.data(), odm.size(), 0)) return false;
    std::vector<uint8_t> pngBytes;
    int pidx = mz_zip_reader_locate_file(&z, "provinces.png", nullptr, 0);
    if (pidx >= 0) {
        size_t sz = 0;
        void* d = odZipExtract(&z, pidx, &sz);
        if (d) { pngBytes.assign((uint8_t*)d, (uint8_t*)d + sz); mz_free(d); }
    }
    // The map's own flags, for the war map's pie: a custom map's flags live
    // only in its archive, which is where FlagRenderer looks first.
    for (mz_uint i = 0, n = mz_zip_reader_get_num_files(&z); i < n; ++i) {
        char name[512];
        if (!mz_zip_reader_get_filename(&z, i, name, sizeof name) || strncmp(name, "flags/", 6) != 0) continue;
        size_t sz = 0;
        void* d = odZipExtract(&z, (int)i, &sz);
        if (d) { m_odmJsonData[name] = std::string((const char*)d, sz); mz_free(d); }
    }
    mz_zip_reader_end(&z);

    std::string provJson = odmapEntry(odm, "provinces.json");
    std::string countryJson = odmapEntry(odm, "countries.json");
    if (pngBytes.empty() || provJson.empty() || countryJson.empty()) return false;

    m_provinces.loadFromMemory(pngBytes.data(), (int)pngBytes.size(), provJson);
    m_countries.loadFromJson(countryJson);
    restoreRebels(savePath); // so rebel-owned territory has a colour
    return m_provinces.getImage().data != nullptr;
}

// ─── Frame rendering ─────────────────────────────────────

// Renders one interpolated frame at the requested size straight from the CPU
// province image — no offscreen GPU pass needed. `t` blends a->b so ownership
// changes cross-fade instead of popping, and ships glide between positions.
void Game::renderHistoryFrame(const TurnSnapshot& a, const TurnSnapshot& b, float t,
                              int outW, int outH, std::vector<uint8_t>& rgba,
                              HistoryView view) {
    rgba.assign((size_t)outW * outH * 4, 255);
    const Image& provImg = m_provinces.getImage();
    if (!provImg.data) return;
    const Color* src = (const Color*)provImg.data;
    int mapW = provImg.width, mapH = provImg.height;

    const Color SEA = {10, 15, 40, 255};
    std::unordered_map<int, Color> colorCache;
    auto ownerColor = [&](const std::vector<int32_t>& owners, int pid) -> Color {
        if (pid == 0) return SEA;
        const int cid = TurnSnapshot::get(owners, pid);
        if (cid == 0) return SEA;
        auto cc = colorCache.find(cid);
        if (cc != colorCache.end()) return cc->second;
        const Country* c = m_countries.getCountry(cid);
        Color col = odTheme::countryColour(c ? c->color : Color{80, 80, 80, 255});
        colorCache[cid] = col;
        return col;
    };

    // For the heatmap views, find the max so colours span the full range.
    auto peak = [](const std::vector<long long>& m) -> long long {
        long long mx = 1;
        for (long long v : m) if (v > mx) mx = v;
        return mx;
    };
    long long popMaxA = 1, popMaxB = 1, trMaxA = 1, trMaxB = 1;
    if (view == HV_POPULATION) { popMaxA = peak(a.population); popMaxB = peak(b.population); }
    if (view == HV_TROOPS)     { trMaxA = peak(a.troops);      trMaxB = peak(b.troops); }

    // A blue→red heat ramp for the value views.
    auto heat = [&](const std::vector<long long>& m, long long mx, int pid,
                    bool onLand) -> Color {
        if (!onLand) return SEA;
        double v = (double)TurnSnapshot::get(m, pid) / (double)mx;
        v = v < 0 ? 0 : (v > 1 ? 1 : v);
        // sqrt so small-but-nonzero values are visible
        v = std::sqrt(v);
        return Color{(uint8_t)(40 + 215 * v), (uint8_t)(60 * (1 - v)),
                     (uint8_t)(200 * (1 - v) + 30 * v), 255};
    };

    // Country borders. The live map derives its outlines from the province
    // image at source resolution (MapRenderer::computeBorderTexture), but this
    // frame point-samples that image at mapW/outW — roughly 6:1 for a 960px
    // GIF — so a source-resolution border mask would lose ~5 of every 6 of its
    // pixels. Detect the edge at OUTPUT resolution instead: compare each
    // pixel's owner against its right and below neighbours.
    //
    // Only country edges, not province ones: at 480x240 a province is about
    // five pixels across, so outlining provinces would darken most of the land
    // into mush. Ownership is taken from whichever snapshot the frame is
    // weighted toward, so borders flip at the midpoint of a transition rather
    // than smearing.
    const std::vector<int32_t>& ownerNow = (t < 0.5f) ? a.owner : b.owner;

    // Owner per OUTPUT pixel, computed once. Used for the border pass and the
    // gradient below, both of which would otherwise re-sample the source image
    // several times per pixel.
    std::vector<int32_t> cidOut((size_t)outW * outH, 0);
    for (int y = 0; y < outH; ++y) {
        int sy = (int)((int64_t)y * mapH / outH);
        for (int x = 0; x < outW; ++x) {
            int sx = (int)((int64_t)x * mapW / outW);
            const Color& c = src[(size_t)sy * mapW + sx];
            cidOut[(size_t)y * outW + x] = TurnSnapshot::get(ownerNow, Province::colorToId(c.r, c.g, c.b));
        }
    }
    auto ownerAtOut = [&](int ox, int oy) -> int {
        if (ox >= outW) ox = outW - 1;
        if (oy >= outH) oy = outH - 1;
        return cidOut[(size_t)oy * outW + ox];
    };

    // Border-distance field, so the political view carries the same inward
    // gradient the live map draws (generatePoliticalTexture in Game_Loading.cpp:
    // chamfer 2-3 from every country edge, capped, then blended toward grey).
    //
    // The cap is scaled to output resolution. In game the field runs 60 SOURCE
    // pixels inward and the player sees it scaled by however far they are zoomed
    // out; at 640px for the whole world that is 60 * 640 / 8192, about five
    // pixels. Using 60 here would flood every country to full darkening and the
    // gradient would vanish into a flat, muddier colour.
    const int gradCap = (view == HV_POLITICAL)
        ? std::max(6, (int)((int64_t)60 * outW / mapW)) : 0;
    std::vector<int16_t> gdist;
    if (gradCap > 0) {
        gdist.assign((size_t)outW * outH, (int16_t)gradCap);
        for (int y = 0; y < outH; ++y)
            for (int x = 0; x < outW; ++x) {
                const size_t i = (size_t)y * outW + x;
                const int32_t c = cidOut[i];
                if ((x + 1 < outW && cidOut[i + 1] != c) ||
                    (x > 0 && cidOut[i - 1] != c) ||
                    (y + 1 < outH && cidOut[i + outW] != c) ||
                    (y > 0 && cidOut[i - outW] != c))
                    gdist[i] = 0;
            }
        // Relax against the eight neighbours until settled: orthogonal +2,
        // diagonal +3, the same metric the game's BFS uses.
        for (int pass = 0; pass < gradCap; ++pass) {
            bool moved = false;
            for (int y = 0; y < outH; ++y)
                for (int x = 0; x < outW; ++x) {
                    const size_t i = (size_t)y * outW + x;
                    int best = gdist[i];
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (!dx && !dy) continue;
                            int nx = x + dx, ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= outW || ny >= outH) continue;
                            int cand = gdist[(size_t)ny * outW + nx] + ((dx && dy) ? 3 : 2);
                            if (cand < best) best = cand;
                        }
                    if (best < gdist[i]) { gdist[i] = (int16_t)best; moved = true; }
                }
            if (!moved) break;
        }
    }

    for (int y = 0; y < outH; ++y) {
        int sy = (int)((int64_t)y * mapH / outH);
        for (int x = 0; x < outW; ++x) {
            int sx = (int)((int64_t)x * mapW / outW);
            const Color& pc = src[(size_t)sy * mapW + sx];
            int pid = Province::colorToId(pc.r, pc.g, pc.b);
            Color ca, cb;
            if (view == HV_POPULATION) {
                bool land = TurnSnapshot::get(a.owner, pid) != 0;
                bool landB = TurnSnapshot::get(b.owner, pid) != 0;
                ca = heat(a.population, popMaxA, pid, land);
                cb = heat(b.population, popMaxB, pid, landB);
            } else if (view == HV_TROOPS) {
                bool land = TurnSnapshot::get(a.owner, pid) != 0;
                bool landB = TurnSnapshot::get(b.owner, pid) != 0;
                ca = heat(a.troops, trMaxA, pid, land);
                cb = heat(b.troops, trMaxB, pid, landB);
            } else {
                ca = ownerColor(a.owner, pid);
                cb = ownerColor(b.owner, pid);
            }
            size_t o = ((size_t)y * outW + x) * 4;
            float mr = ca.r + (cb.r - ca.r) * t;
            float mg = ca.g + (cb.g - ca.g) * t;
            float mb = ca.b + (cb.b - ca.b) * t;

            if (gradCap > 0) {
                // blendColor(base, g) from Game_Loading.cpp, and the same sea
                // ramp, so a frame matches what the map looks like in play.
                const float g = std::min(1.0f, (float)gdist[(size_t)y * outW + x]
                                                   / (float)gradCap);
                if (cidOut[(size_t)y * outW + x] == 0) {
                    const float inv = 1.0f - g;
                    mr = 8.0f + inv * 16.0f;
                    mg = 10.0f + inv * 22.0f;
                    mb = 15.0f + inv * 38.0f;
                } else {
                    mr = mr * (1.0f - g * 0.4f) + 40.0f * g * 0.3f;
                    mg = mg * (1.0f - g * 0.4f) + 40.0f * g * 0.3f;
                    mb = mb * (1.0f - g * 0.4f) + 40.0f * g * 0.3f;
                }
            }
            rgba[o + 0] = (uint8_t)std::min(255.0f, std::max(0.0f, mr));
            rgba[o + 1] = (uint8_t)std::min(255.0f, std::max(0.0f, mg));
            rgba[o + 2] = (uint8_t)std::min(255.0f, std::max(0.0f, mb));
            rgba[o + 3] = 255;

            // Draw the edge on the owned side only, so coastlines and country
            // borders both come out as a single clean line rather than a
            // double-width one straddling the boundary.
            int ownHere = TurnSnapshot::get(ownerNow, pid);
            if (ownHere != 0 &&
                (ownerAtOut(x + 1, y) != ownHere || ownerAtOut(x, y + 1) != ownHere)) {
                rgba[o + 0] = (uint8_t)(rgba[o + 0] * 0.45f);
                rgba[o + 1] = (uint8_t)(rgba[o + 1] * 0.45f);
                rgba[o + 2] = (uint8_t)(rgba[o + 2] * 0.45f);
            }
        }
    }

    // Ships, interpolated between the two snapshots
    size_t nShips = std::min(a.ships.size(), b.ships.size());
    for (size_t i = 0; i < nShips; ++i) {
        double lat = a.ships[i].lat + (b.ships[i].lat - a.ships[i].lat) * t;
        double lon = a.ships[i].lon + (b.ships[i].lon - a.ships[i].lon) * t;
        int px = (int)((lon + 180.0) / 360.0 * outW);
        int py = (int)((90.0 - lat) / 180.0 * outH);
        int cid = b.ships[i].countryId;
        const Country* c = m_countries.getCountry(cid);
        Color col = c ? c->color : Color{220, 220, 220, 255};
        int r = std::max(1, outW / 320);
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                int nx = px + dx, ny = py + dy;
                if (nx < 0 || nx >= outW || ny < 0 || ny >= outH) continue;
                size_t o = ((size_t)ny * outW + nx) * 4;
                // White rim so ships stay readable over their owner's fill
                bool edge = (abs(dx) == r || abs(dy) == r);
                rgba[o + 0] = edge ? 255 : col.r;
                rgba[o + 1] = edge ? 255 : col.g;
                rgba[o + 2] = edge ? 255 : col.b;
            }
    }

    drawTimelapseMark(rgba, outW, outH);
}

/**
 * The one thing an exported timelapse says about where it came from.
 *
 * A finished game exports a map of the whole war, and that GIF is the most
 * shareable thing this project produces -- but it left carrying no name, so
 * every repost was an orphan. This is the smallest mark that fixes that.
 *
 * DELIBERATELY QUIET. 11px, bottom-right, blended at a little over half
 * opacity. A watermark that competes with the map is one people crop out, and
 * a cropped watermark credits nobody.
 *
 * Drawn INTO the frame rather than composited afterwards, because
 * renderHistoryFrame is also what feeds GifEncoder::addPaletteSample -- so the
 * mark's greys are in the 8-bit palette before any frame is written. Added
 * later it would quantise to whatever the map happened to leave room for.
 *
 * Off is one line in config.json (`timelapseWatermark: false`). On by default:
 * the whole point is the shares that happen without anyone thinking about it.
 */
void Game::drawTimelapseMark(std::vector<uint8_t>& rgba, int outW, int outH) const {
    const bool on = (m_watermarkOverride >= 0) ? (m_watermarkOverride == 1)
                                              : m_config.timelapseWatermark;
    if (!on) return;
    // Below this it is a smudge rather than a credit, and a smudge is just dirt
    // on somebody's export.
    if (outW < 420 || outH < 160) return;

    const int margin = 8;
    const int x0 = outW - odmark::WIDTH  - margin;
    const int y0 = outH - odmark::HEIGHT - margin;
    if (x0 < 0 || y0 < 0) return;

    // Shadow pass first, then ink. What is underneath is arbitrary -- ocean
    // here, pale desert there -- so light-on-dark alone is illegible half the
    // time. One offset dark pass gives the glyphs an edge to sit against
    // wherever they land, which is what lets a single opacity work everywhere.
    constexpr float INK_ALPHA    = 0.58f;
    constexpr float SHADOW_ALPHA = 0.38f;
    auto blend = [&](int x, int y, unsigned char cov, float strength, int lum) {
        if (x < 0 || y < 0 || x >= outW || y >= outH) return;
        const float a = (cov / 255.0f) * strength;
        if (a <= 0.0f) return;
        const size_t o = ((size_t)y * outW + x) * 4;
        for (int c = 0; c < 3; ++c)
            rgba[o + c] = (unsigned char)(rgba[o + c] * (1.0f - a) + lum * a);
    };
    for (int y = 0; y < odmark::HEIGHT; ++y)
        for (int x = 0; x < odmark::WIDTH; ++x) {
            const unsigned char cov = odmark::ALPHA[(size_t)y * odmark::WIDTH + x];
            if (cov) blend(x0 + x + 1, y0 + y + 1, cov, SHADOW_ALPHA, 0);
        }
    for (int y = 0; y < odmark::HEIGHT; ++y)
        for (int x = 0; x < odmark::WIDTH; ++x) {
            const unsigned char cov = odmark::ALPHA[(size_t)y * odmark::WIDTH + x];
            if (cov) blend(x0 + x, y0 + y, cov, INK_ALPHA, 255);
        }
}


// ─── GIF export ──────────────────────────────────────────

std::string Game::defaultTimelapsePath(const std::string& savePath, int w, int h) const {
    std::string base = savePath;
    auto slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    auto dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    std::string name = base + "_" + std::to_string(w) + "x" + std::to_string(h) + ".gif";
#ifdef __EMSCRIPTEN__
    // Web: the path is irrelevant (virtual FS); the browser download uses the
    // filename only.
    return name;
#else
    // Native: default to the Desktop if it exists, else the home dir, so the
    // GIF lands somewhere the user can actually find it.
    const char* home = getenv("HOME");
    if (!home) home = getenv("USERPROFILE");
    if (home) {
        std::string desktop = std::string(home) + "/Desktop";
        struct stat st;
        if (stat(desktop.c_str(), &st) == 0 && (st.st_mode & S_IFDIR))
            return desktop + "/" + name;
        return std::string(home) + "/" + name;
    }
    return m_dataDir + "timelapses/" + name;
#endif
}

bool Game::exportTimelapseHeadless(const std::string& savePath,
                                   const std::string& outPath,
                                   int outW, int outH, int subFrames,
                                   HistoryView view) {
    if (SaveManager::readMetadata(savePath).fogOfWar) {
        fprintf(stderr, "%s has fog of war; its history is not exported\n", savePath.c_str());
        return false;
    }
    m_headless = true;
    m_historyView = view;

    // The watermark setting has to mean the same thing here as it does in the
    // game, and this path never calls init() -- which is what normally finds
    // data/ and reads config.json. Without this, `timelapseWatermark: false`
    // was silently ignored by --export-timelapse: the one export people script,
    // and therefore the one they would most want to control.
    if (m_configPath.empty()) {
        std::string appDir = odApplicationDirectory();
        if (!appDir.empty() && appDir.back() != '/' && appDir.back() != '\\')
            appDir += '/';
        std::vector<std::string> cand{appDir + "data/", appDir + "../data/", "data/"};
        if (const char* over = getenv("OD_DATA_DIR")) {
            std::string d = over;
            if (!d.empty()) {
                if (d.back() != '/') d += '/';
                cand.insert(cand.begin(), d);
            }
        }
        for (const auto& d : cand)
            if (FileExists((d + "config.json").c_str())) { m_configPath = d + "config.json"; break; }
        if (!m_configPath.empty()) m_config.load(m_configPath);
    }
    if (!m_historyStyleForced) {
        m_historyStyle = m_config.timelapseStyle;
        m_historyChart = m_config.timelapseChart;
        m_historyStats = m_config.timelapseStats;
    }

    if (!loadHistoryMapData(savePath)) {
        fprintf(stderr, "could not read map data out of %s\n", savePath.c_str());
        return false;
    }
    std::string msg;
    bool ok = exportHistoryGif(savePath, outW, outH, subFrames, outPath, msg);
    // A failure goes to stderr, where a script redirecting stdout to a log
    // still sees it.
    fprintf(ok ? stdout : stderr, "%s\n",
            msg.empty() ? (ok ? "exported" : "failed") : msg.c_str());
    return ok;
}

bool Game::exportHistoryGif(const std::string& savePath, int outW, int outH,
                            int subFrames, const std::string& destPath, std::string& outMsg) {
    std::vector<TurnSnapshot> snaps;
    if (!buildTurnSnapshots(savePath, snaps) || snaps.size() < 2) {
        outMsg = T("Need at least 2 turns to export");
        return false;
    }
    computeWarAction(snaps);
    prepareWarStory(snaps, savePath);

    // On web we encode to a temp path in the virtual FS, then hand the bytes
    // to the browser as a download. Natively we write straight to destPath.
#ifdef __EMSCRIPTEN__
    std::string writePath = "/tmp_timelapse.gif";
#else
    std::string writePath = destPath;
    // The parent directory, made without a shell.
    //
    // This was system("mkdir -p \"...\""), which is a POSIX command, and it
    // failed on Windows in two separate ways at once. cmd.exe's mkdir has no
    // -p, so the call created a directory literally named "-p" beside the game
    // and not the one that was wanted. And the path was split on '/' alone: a
    // Windows path arrives with backslashes, so there was no '/' to find, the
    // whole branch was skipped, and no directory was created at all. Either way
    // GifEncoder::begin() then failed and the player was told "Could not create
    // GIF at that path" -- about a path that was fine, for want of a folder.
    //
    // std::filesystem understands both separators and needs no shell, so this
    // also stops a console window flashing over the game on every export.
    {
        std::error_code ec;
        const std::filesystem::path parent =
            std::filesystem::path(writePath).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    }
#endif

    GifEncoder gif;
    if (!gif.begin(writePath, outW, outH, 8)) {
        outMsg = T("Could not create GIF at that path") + std::string(": ") + gif.error();
        return false;
    }

    std::vector<uint8_t> frame;
    // Sample keyframes AND mid-transition frames for the palette: sampling only
    // pure turn states leaves blend colours with no palette entry, so every
    // cross-fade would quantise to the nearest endpoint and snap.
    int sampleStep = std::max<int>(1, (int)snaps.size() / 8);
    for (size_t i = 0; i < snaps.size(); i += sampleStep) {
        renderTimelapseFrame(snaps[i], snaps[i], 0.0f, outW, outH, frame);
        gif.addPaletteSample(frame.data());
        if (i + 1 < snaps.size())
            for (float t : {0.25f, 0.5f, 0.75f}) {
                renderTimelapseFrame(snaps[i], snaps[i + 1], t, outW, outH, frame);
                gif.addPaletteSample(frame.data());
            }
    }
    renderTimelapseFrame(snaps.back(), snaps.back(), 0.0f, outW, outH, frame);
    gif.addPaletteSample(frame.data());

    // writeFrame's result is load-bearing. A GIF carries no length and no
    // checksum, so a write that fails partway through -- a full disk is the
    // common one -- leaves a file that opens, plays for a while and then dies
    // on a half-written LZW code. This loop used to ignore the return value and
    // then report "Saved 721 frames" about exactly that file, so
    // --export-timelapse exited 0 and a calling script shipped it.
    int total = (int)(snaps.size() - 1) * subFrames + 1;
    int done = 0;
    bool wrote = true;
    // The palette pass above sampled the base raster; this pass accumulates the
    // geometry edits turn by turn so each frame draws the borders as they were.
    for (size_t i = 0; wrote && i + 1 < snaps.size(); ++i) {
        applyHistoryMapEdits(snaps[i]);          // geometry as of turn i
        for (int s = 0; s < subFrames; ++s) {
            float t = (float)s / (float)subFrames;
            renderTimelapseFrame(snaps[i], snaps[i + 1], t, outW, outH, frame);
            if (!gif.writeFrame(frame.data())) { wrote = false; break; }
            if ((++done % 8) == 0 && !m_headless) {
                setLoadingProgress((float)done / total, "Rendering timelapse...");
                drawLoadingScreen();
            }
        }
    }
    if (wrote) {
        applyHistoryMapEdits(snaps.back());      // the final turn's edits
        renderTimelapseFrame(snaps.back(), snaps.back(), 0.0f, outW, outH, frame);
        wrote = gif.writeFrame(frame.data());
    }

    int n = gif.frameCount();
    const bool closed = gif.end();   // always run: it writes the trailer
    if (!wrote || !closed) {
        outMsg = T("GIF export failed") + std::string(": ") + gif.error();
        LoadLog() << "  Timelapse: " << outMsg << std::endl;
        return false;
    }

#ifdef __EMSCRIPTEN__
    // Read the encoded file back and trigger a browser download so it lands on
    // the user's real machine rather than the sandbox FS.
    {
        std::string fname = destPath.empty() ? "timelapse.gif" : destPath;
        auto slash2 = fname.find_last_of('/');
        if (slash2 != std::string::npos) fname = fname.substr(slash2 + 1);
        std::string js =
            "var d=FS.readFile('" + odJsQuote(writePath) + "');"
            "var b=new Blob([d],{type:'image/gif'});"
            "var u=URL.createObjectURL(b);var a=document.createElement('a');"
            "a.href=u;a.download='" + odJsQuote(fname) + "';document.body.appendChild(a);"
            "a.click();document.body.removeChild(a);URL.revokeObjectURL(u);";
        emscripten_run_script(js.c_str());
        outMsg = T("Downloaded ") + fname + " (" + std::to_string(n) + " frames)";
    }
#else
    outMsg = T("Saved ") + std::to_string(n) + " frames to " + writePath;
#endif
    LoadLog() << "  Timelapse: " << outMsg << std::endl;
    return true;
}

// ─── Revert ──────────────────────────────────────────────

bool Game::revertToTurn(int turn) {
    std::string savePath = m_historySavePath.empty() ? m_currentSavePath : m_historySavePath;
    if (savePath.empty()) { m_historyStatus = "No save file"; return false; }

    std::string stateJson = SaveManager::readTurnState(savePath, turn);
    if (stateJson.empty()) {
        // Saves made before per-turn snapshots existed can't be restored
        // faithfully — refuse rather than silently load the wrong state.
        m_historyStatus = "Turn " + std::to_string(turn) + " has no snapshot (older save)";
        return false;
    }

    // Opened from the browser (no game running): the save has to be loaded
    // before anything can be rewound onto it. startLoadedGame() is ASYNCHRONOUS
    // — it tears the current world down (deleting the renderer) and then runs
    // one load phase per frame — so rewinding inline here walked all over a
    // world that no longer existed, and generatePoliticalTexture() dereferenced
    // the freed renderer. Hand the rewind to the loader instead; it runs it on
    // its final step, once everything has been rebuilt.
    if (!m_historyFromGame) {
        std::string fname = savePath;
        auto slash = fname.find_last_of('/');
        if (slash != std::string::npos) fname = fname.substr(slash + 1);
        m_inHistory = false;
        startLoadedGame(fname);          // leaves m_currentScreen = SCREEN_LOADING
        // Armed after the load starts: showLoadingScreen() clears any stale request.
        m_pendingRevertSave = savePath;
        m_pendingRevertTurn = turn;
        m_historyStatus = "Loading save to revert to turn " + std::to_string(turn);
        achNote("rewinds");
        return true;
    }

    return applyTurnRewind(savePath, turn);
}

bool Game::applyTurnRewind(const std::string& savePath, int turn) {
    // Everything below repaints the map, so a world without a renderer is not
    // something we can rewind onto.
    if (!m_renderer || m_provinces.getWidth() <= 0) {
        m_historyStatus = "No world loaded to revert";
        return false;
    }
    if (m_fogOfWar || SaveManager::readMetadata(savePath).fogOfWar) {
        m_historyStatus = T("This world has fog of war: its history stays hidden.");
        return false;
    }
    std::string stateJson = SaveManager::readTurnState(savePath, turn);
    if (stateJson.empty()) {
        m_historyStatus = "Turn " + std::to_string(turn) + " has no snapshot (older save)";
        return false;
    }

    std::vector<TurnSnapshot> snaps;
    if (!buildTurnSnapshots(savePath, snaps) || turn >= (int)snaps.size()) {
        m_historyStatus = "Could not reconstruct that turn";
        return false;
    }
    const TurnSnapshot& s = snaps[turn];

    // A Risky-RAM or reduced-raster world holds the map compact, with no RGBA
    // image to repaint from -- the one thing those modes trade away. Rebuild it
    // on demand (exact, from the compact id lookup) for this deliberate, heavy
    // operation, where the temporary memory spike is acceptable, and drop back
    // to compact once the repaint is done. Done AFTER the cheap validations
    // above so an early failure never pays for the rebuild.
    const bool rebuiltForRewind = !m_provinces.getImage().data;
    if (rebuiltForRewind && !m_provinces.ensureFullImage()) {
        m_historyStatus = "Turn rewind needs the full map, which could not be rebuilt";
        return false;
    }

    restoreRebels(savePath);
    for (int pid = 1; pid < (int)s.owner.size(); ++pid) {
        Province* p = m_provinces.getProvinceById(pid);
        if (!p) continue;
        const int cid = s.owner[pid];
        p->countryId = cid;
        if (pid >= 0 && pid < (int)m_provinceCountryLookup.size())
            m_provinceCountryLookup[pid] = cid;
    }
    // Scrubbing to an arbitrary turn rewrites ownership wholesale.
    rebuildCountryProvinceIndex();
    for (int pid = 1; pid < (int)s.population.size(); ++pid)
        if (m_provinces.getProvinceById(pid)) m_provincePopulations[pid] = s.population[pid];
    for (size_t i = 0; i < s.ships.size() && i < m_ships.size(); ++i) {
        m_ships[i].lat = s.ships[i].lat;
        m_ships[i].lon = s.ships[i].lon;
        m_ships[i].countryId = s.ships[i].countryId;
    }
    synthesizeMissingRebels(); // same safety net as the normal load path
    loadStateJson(stateJson);
    m_turnNumber = turn;

    buildPopulationLookups();
    reloadBorders();   // regenerates the political texture too

    // Back to the compact form the world was playing in (no-op if it already
    // had the full image). The political texture is built, so the raster is not
    // needed again for ordinary play.
    if (rebuiltForRewind) m_provinces.releaseFullImage();

    m_currentSavePath = savePath;
    m_inHistory = false;
    // A save with no player country still needs the selection screen first.
    if (m_playerCountryId > 0) m_currentScreen = SCREEN_PLAYING;
    m_historyStatus = "Reverted to turn " + std::to_string(turn);
    LoadLog() << "  " << m_historyStatus << std::endl;
    achNote("rewinds");
    return true;
}

// ─── History screen ──────────────────────────────────────

// Output presets. The map is 2:1, so these keep that aspect.
static const struct { int w, h; const char* label; } HIST_RES[] = {
    {480, 240,  "480x240 (small)"},
    {960, 480,  "960x480 (medium)"},
    {1920, 960, "1920x960 (large)"},
};
static const int HIST_RES_COUNT = 3;
static const char* HIST_VIEW_LABELS[] = {"Political", "Population", "Troops"};

// ─── OD_HISTORY_DEMO ────────────────────────────────────

namespace {
struct HistoryDemo { const char* dir = nullptr; bool read = false, opened = false; int frames = 0, phase = 0, shots = 0; };
HistoryDemo g_hdemo;
}

void Game::historyDemoTick() {
    if (!g_hdemo.read) { g_hdemo.read = true; g_hdemo.dir = OD_ENV("OD_HISTORY_DEMO"); }
    if (!g_hdemo.dir || g_hdemo.opened) return;
    if (++g_hdemo.frames < 60 || m_currentSavePath.empty()) return;
    g_hdemo.opened = true;
    g_hdemo.frames = 0;
    openHistoryScreen(m_currentSavePath);
    m_historyStyle = HS_WARMAP;
    m_historyPlayPos = 0.0f;
    m_historySpeed = (std::string(g_hdemo.dir) == "open") ? 1 : 4;
    if (std::string(g_hdemo.dir) != "open") { m_historyStats = true; m_historyChart = HC_ARMY; }   // shots show the panel; not saved
    m_historyPlaying = true;
}

void Game::historyDemoShot() {
    if (!g_hdemo.dir || !g_hdemo.opened) return;
    // OD_HISTORY_DEMO=open: just open the screen and hand it to the player.
    if (std::string(g_hdemo.dir) == "open") return;
    ++g_hdemo.frames;
    auto shot = [&](const char* tag) {
        rlDrawRenderBatchActive();
        Image im = LoadImageFromScreen();
        const std::string path = TextFormat("%shistory-%02d-%s.png", g_hdemo.dir, ++g_hdemo.shots, tag);
        ExportImage(im, path.c_str());
        UnloadImage(im);
        printf("HISTORYDEMO frame %s pos=%.2f\n", path.c_str(), m_historyPlayPos);
    };
    if (g_hdemo.phase == 0) {          // the world, playing
        if (g_hdemo.frames % 90 == 45) shot("world");
        if (!m_historyPlaying) { g_hdemo.phase = 1; g_hdemo.frames = 0; }
    } else if (g_hdemo.phase == 1) {   // framed on one theatre, replayed
        if (g_hdemo.frames == 1) {
            const float k = (float)m_provinces.getImage().width / (2.0f * m_provinces.getImage().height);
            m_warView[0] = 0.50f; m_warView[1] = 0.17f; m_warView[2] = 0.16f; m_warView[3] = 0.16f * k;
            m_warViewSet = true;
            m_historyPlayPos = 0.0f;
            m_historySpeed = 1;
            m_historyPlaying = true;
        }
        if (g_hdemo.frames % 40 == 20) shot("theatre");
        if (g_hdemo.shots >= 18 || !m_historyPlaying) { printf("HISTORYDEMO done\n"); m_running = false; }
    }
}

void Game::refreshHistoryPreview() {
    const int n = (int)m_historySnaps.size();
    if (n == 0) return;
    // The playhead, not just the selected turn: between two turns the preview
    // is the same interpolated frame the GIF would carry at that moment.
    // 960x480: New Age shows the preview across most of the window.
    const int PW = 960, PH = 480;
    const float pos = std::clamp(m_historyPlayPos, 0.0f, (float)(n - 1));
    int i = (int)std::floor(pos);
    float t = pos - (float)i;
    if (i >= n - 1) { i = n - 1; t = 0.0f; }
    const TurnSnapshot& a = m_historySnaps[i];
    const TurnSnapshot& b = (t > 0.0f) ? m_historySnaps[i + 1] : a;
    std::vector<uint8_t> rgba;
    renderTimelapseFrame(a, b, t, PW, PH, rgba);

    // Updated in place while it plays: a new texture every frame is a GPU
    // allocation every frame.
    if (m_historyPreviewTex.id > 0 && m_historyPreviewTex.width == PW &&
        m_historyPreviewTex.height == PH) {
        UpdateTexture(m_historyPreviewTex, rgba.data());
    } else {
        if (m_historyPreviewTex.id > 0) UnloadTexture(m_historyPreviewTex);
        Image img{};
        img.data = rgba.data();
        img.width = PW; img.height = PH;
        img.mipmaps = 1; img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        m_historyPreviewTex = LoadTextureFromImage(img);
        SetTextureFilter(m_historyPreviewTex, TEXTURE_FILTER_BILINEAR);
    }
    m_historyPreviewTurn = m_historyIndex;
    m_historyPreviewView = m_historyView;
    m_historyPreviewPos = pos;
    m_historyPreviewStyle = m_historyStyle;
    m_historyPreviewChart = m_historyChart;
    m_historyLastRender = GetTime();
}

void Game::openHistoryScreen(const std::string& savePath) {
    m_inHistory = true;
    m_historyStatus.clear();
    m_historySnaps.clear();
    m_historyConfirmRevert = false;
    m_historyEditingDest = false;
    m_historyPreviewTurn = -1;
    m_historyPreviewPos = -1.0f;
    m_historyPlaying = false;
    m_historyScrubbing = false;
    m_historyPanning = false;
    m_warViewSet = false;
    m_historyView = HV_POLITICAL;
    m_historyStyle = m_config.timelapseStyle;
    m_historyChart = m_config.timelapseChart;
    m_historyStats = m_config.timelapseStats;
    m_historySavePath = savePath;
    // "From game" means a live game is running under us (currently unused, since
    // the entry point is the save browser, but revert() honours it).
    m_historyFromGame = (m_currentScreen == SCREEN_PLAYING);

    if (savePath.empty()) {
        m_historyStatus = "No save selected";
        return;
    }
    // The history is the TRUTH, turn by turn: every army and border the fog
    // kept from the player. A fog world has no replay to give.
    if (SaveManager::readMetadata(savePath).fogOfWar) {
        m_historyStatus = T("This world has fog of war: its history stays hidden.");
        return;
    }
    // The frame renderer reads the full RGBA image. Over a live game held
    // compact, rebuild it from the compact lookup -- exact, and dropped again
    // when the screen closes. Reloading the map from the save instead, as this
    // used to, replaced the LIVE world's provinces with the map's starting
    // owners, and closing history went back to a game that had lost them.
    if (!m_provinces.getImage().data && m_historyFromGame && m_provinces.hasPixels()) {
        m_historyImageRebuilt = m_provinces.ensureFullImage();
        if (!m_historyImageRebuilt) {
            m_historyStatus = T("Not enough memory to draw this world's history.");
            return;
        }
    }
    // If no game is loaded, pull the map out of the save so we can render.
    if (!m_provinces.getImage().data)
        loadHistoryMapData(savePath);

    buildTurnSnapshots(savePath, m_historySnaps);
    computeWarAction(m_historySnaps);
    prepareWarStory(m_historySnaps, savePath);
    m_historyIndex = std::max(0, (int)m_historySnaps.size() - 1);
    m_historyPlayPos = (float)m_historyIndex;
    m_historyScroll = 0;
    m_historyDestPath = defaultTimelapsePath(savePath, HIST_RES[m_historyResIndex].w,
                                             HIST_RES[m_historyResIndex].h);
    refreshHistoryPreview();
}

void Game::updateHistoryScreen() {
    if (m_historyEditingDest) {
        // The destination text field owns the keyboard while focused.
        int c = GetCharPressed();
        while (c > 0) {
            // Every character the field takes. Jittered, because a
            // typed word is a run of distinct taps, not one tap looped.
            Audio::get().playSfx("key_type", 0.12f);
            if (c >= 32 && c < 127 && m_historyDestPath.size() < 400)
                m_historyDestPath.push_back((char)c);
            c = GetCharPressed();
        }
        odTextEditKeys(m_historyDestPath, 400);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_ESCAPE)) m_historyEditingDest = false;
        return;
    }
    if (IsKeyPressed(KEY_ESCAPE)) { m_inHistory = false; m_historyPlaying = false; return; }
    int n = (int)m_historySnaps.size();
    if (n > 0) {
        int prev = m_historyIndex;
        if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_LEFT))
            m_historyIndex = std::max(0, m_historyIndex - 1);
        if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_RIGHT))
            m_historyIndex = std::min(n - 1, m_historyIndex + 1);
        if (m_historyIndex != prev) {
            m_historyConfirmRevert = false;
            m_historyPlaying = false;
            m_historyPlayPos = (float)m_historyIndex;
        }
        if (IsKeyPressed(KEY_SPACE) && n > 1) {
            if (!m_historyPlaying && m_historyPlayPos >= (float)(n - 1)) m_historyPlayPos = 0.0f;
            m_historyPlaying = !m_historyPlaying;
        }
    }
    float wheel = odScrollWheelScreen();
    // Over the war map's preview the wheel zooms and a drag pans: the player
    // framing the theatre the film (and the GIF) should show.
    const Vector2 mouse = getMouse();
    const Rectangle pr = m_historyPreviewRect;
    const bool overMap = m_historyStyle == HS_WARMAP && pr.width > 0 &&
                         CheckCollisionPointRec(mouse, {pr.x, pr.y, pr.width, pr.height - 32});
    const int mw = m_provinces.getImage().width, mh = m_provinces.getImage().height;
    if (overMap && wheel != 0 && mw > 0 && mh > 0) {
        float v[4];
        std::memcpy(v, m_warLastView, sizeof v);
        const float fx = (mouse.x - pr.x) / pr.width, fy = (mouse.y - pr.y) / pr.height;
        const float cu = v[0] + fx * v[2], cv = v[1] + fy * v[3];
        const float k = (float)mw * pr.height / ((float)mh * pr.width);
        float du = std::clamp(v[2] * std::pow(0.85f, wheel), 0.10f, 1.0f);
        float dv = du * k;
        if (dv > 1.0f) { dv = 1.0f; du = 1.0f / k; }
        m_warView[0] = std::clamp(cu - fx * du, 0.0f, 1.0f - du);
        m_warView[1] = std::clamp(cv - fy * dv, 0.0f, 1.0f - dv);
        m_warView[2] = du; m_warView[3] = dv;
        m_warViewSet = true;
        m_historyPreviewPos = -1.0f;   // redraw
    } else if (wheel != 0) {
        m_historyScroll = std::max(0, m_historyScroll - (int)(wheel * 3));
    }
    if (overMap && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && !m_historyScrubbing) {
        m_historyPanning = true;
        m_historyPanFrom = mouse;
    }
    if (m_historyPanning) {
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) m_historyPanning = false;
        const float dx = mouse.x - m_historyPanFrom.x, dy = mouse.y - m_historyPanFrom.y;
        if ((dx != 0 || dy != 0) && pr.width > 0) {
            if (!m_warViewSet) { std::memcpy(m_warView, m_warLastView, sizeof m_warView); m_warViewSet = true; }
            m_warView[0] = std::clamp(m_warView[0] - dx / pr.width * m_warView[2], 0.0f, 1.0f - m_warView[2]);
            m_warView[1] = std::clamp(m_warView[1] - dy / pr.height * m_warView[3], 0.0f, 1.0f - m_warView[3]);
            m_historyPanFrom = mouse;
            m_historyPreviewPos = -1.0f;
        }
    }

    if (m_historyPlaying && n > 1) {
        // Just under a turn a second at 1x: long enough to see a front move,
        // short enough that a hundred-turn war is a two-minute film.
        m_historyPlayPos += GetFrameTime() * 0.9f * (float)m_historySpeed;
        if (m_historyPlayPos >= (float)(n - 1)) {
            m_historyPlayPos = (float)(n - 1);
            m_historyPlaying = false;
        }
        m_historyIndex = (int)std::floor(m_historyPlayPos);
        m_historyConfirmRevert = false;
        // Keep the playing turn in the list's window.
        const int visible = 12;
        if (m_historyIndex < m_historyScroll) m_historyScroll = m_historyIndex;
        if (m_historyIndex >= m_historyScroll + visible) m_historyScroll = m_historyIndex - visible + 1;
    } else if (!m_historyScrubbing && n > 0 &&
               (int)std::floor(m_historyPlayPos) != m_historyIndex) {
        // A click in the turn list: jump the playhead to that turn.
        m_historyPlayPos = (float)m_historyIndex;
    }

    // Redraw only when what the preview shows has changed, and while it plays
    // at most thirty times a second: the frame is drawn on the CPU.
    const bool changed = m_historyPreviewPos != m_historyPlayPos ||
                         m_historyPreviewView != m_historyView ||
                         m_historyPreviewStyle != m_historyStyle ||
                         m_historyPreviewChart != m_historyChart;
    if (changed && (!m_historyPlaying || GetTime() - m_historyLastRender >= 1.0 / 60.0))
        refreshHistoryPreview();
}

void Game::drawHistoryScreen() {
    // New Age's ledger look when the theme asks for it; Classic as it was.
    // One function either way -- the clicks are answered where they are drawn,
    // so the look switches and the behaviour cannot drift between the two.
    // The theme's own setting, not chromeLedger(): this screen takes over the
    // window from outside any theme body, where no ChromeScope is open.
    const bool ledger = odTheme::g_chrome.on && odTheme::g_chrome.ledger;
    int cx = m_screenW / 2;
    Color accent = hexToColor(m_config.accent());
    Vector2 mouse = getMouse();
    const Color dim   = ledger ? odSheet::kDim : LIGHTGRAY;
    const Color ink   = ledger ? odSheet::kInk : WHITE;

    int n = (int)m_historySnaps.size();
    int listX = 30, listY = 84, listW = 300;
    int rowH = 24;

    if (ledger) {
        DrawRectangle(0, 0, m_screenW, m_screenH, odSheet::kGround);
        menuHeading(T("Turn History"), 32, 28);
        odSheet::right(T("ESC to close"), (float)m_screenW - 32, 40, 14, odSheet::kDim);
        DrawRectangle(32, 76, m_screenW - 64, 1, odSheet::kRule);
        listX = 32; listY = 124; rowH = 28; listW = 260;
    } else {
        DrawRectangle(0, 0, m_screenW, m_screenH, {8, 8, 12, 248});
        const char* title = T("Turn History");
        DrawText(title, cx - MeasureText(title, 32) / 2, 22, 32, accent);
        DrawText(T("ESC to close"), m_screenW - 130, 28, 13, Color{120, 120, 140, 160});
    }

    // A square toggle in the ledger, a rounded one in Classic. Returns hover.
    auto chip = [&](Rectangle r, const char* label, bool sel, int fs) -> bool {
        bool hov = CheckCollisionPointRec(mouse, r);
        if (ledger) {
            DrawRectangleRec(r, sel ? odSheet::mix(odSheet::kBand, accent, 0.20f)
                              : hov ? Color{40, 49, 62, 255} : odSheet::kBand);
            DrawRectangleLinesEx(r, 1, sel ? accent : hov ? odSheet::kEdge : odSheet::kRule);
            int f = fs + 1;
            std::string t = odText::fitToWidth(label, (int)r.width - 12, f, 10);
            DrawText(t.c_str(), (int)(r.x + (r.width - MeasureText(t.c_str(), f)) / 2),
                     (int)(r.y + (r.height - f) / 2), f, sel || hov ? odSheet::kInk : odSheet::kDim);
        } else {
            DrawRectangleRounded(r, 0.15f, 6, sel ? ColorAlpha(accent, 0.22f) : (hov ? Color{40,40,55,255} : Color{24,24,32,255}));
            DrawRectangleRoundedLines(r, 0.15f, 6, sel ? accent : Color{60,60,75,255});
            DrawText(label, (int)r.x + 10, (int)r.y + 5, fs, sel ? accent : LIGHTGRAY);
        }
        return hov;
    };

    // ── Turn list (left) ──
    int visible = std::max(1, (m_screenH - listY - 70) / rowH);
    m_historyScroll = std::clamp(m_historyScroll, 0, std::max(0, n - visible));

    if (ledger) {
        DrawText(T("Turns"), listX + 12, listY - 22, 14, odSheet::kDim);
        odSheet::right(T("Countries"), (float)(listX + listW - 12), (float)listY - 22, 14, odSheet::kDim);
        DrawRectangle(listX, listY - 1, listW, 1, odSheet::kEdge);
    } else {
        DrawText(T("Turns"), listX, listY - 20, 15, LIGHTGRAY);
        DrawRectangle(listX, listY, listW, visible * rowH, {16, 16, 22, 255});
    }
    for (int i = m_historyScroll; i < n && i < m_historyScroll + visible; ++i) {
        auto& s = m_historySnaps[i];
        int y = listY + (i - m_historyScroll) * rowH;
        Rectangle r = {(float)listX, (float)y, (float)listW, (float)(rowH - 1)};
        bool hov = CheckCollisionPointRec(mouse, r);
        bool sel = (i == m_historyIndex);
        if (ledger) {
            DrawRectangleRec(r, sel ? Color{34, 42, 54, 255} : hov ? Color{27, 33, 43, 255} : Color{17, 21, 28, 255});
            if (sel) DrawRectangle(listX, y, 3, rowH - 1, accent);
            DrawRectangle(listX, y + rowH - 1, listW, 1, odSheet::kRule);
        } else {
            if (sel)      DrawRectangleRec(r, ColorAlpha(accent, 0.18f));
            else if (hov) DrawRectangleRec(r, {255, 255, 255, 12});
        }
        if (hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            m_historyIndex = i;
            m_historyConfirmRevert = false;
        }
        std::unordered_map<int, int> seen;
        for (int cid : s.owner) if (cid > 0 && cid < SPC_CID) seen[cid]++;
        const char* name = s.turn == 0 ? T("Turn 0 (start)") : TextFormat(T("Turn %d"), s.turn);
        if (ledger) {
            int fy = y + (rowH - 15) / 2;
            DrawText(name, listX + 14, fy, 15, sel ? odSheet::kInk : hov ? odSheet::kInk : odSheet::kDim);
            odSheet::right(TextFormat("%d", (int)seen.size()), (float)(listX + listW - 12), (float)fy, 15,
                           sel ? odSheet::kInk : odSheet::kDim);
            if (!s.hasState && s.turn > 0)
                odSheet::right(T("view only"), (float)(listX + listW - 52), (float)fy + 2, 12, odSheet::kWarn);
        } else {
            DrawText(name, listX + 10, y + 4, 14, sel ? accent : WHITE);
            DrawText(TextFormat("%d", (int)seen.size()), listX + listW - 90, y + 5, 12, LIGHTGRAY);
            if (!s.hasState && s.turn > 0)
                DrawText(T("view only"), listX + listW - 66, y + 5, 11, Color{170, 140, 90, 255});
        }
    }
    if (ledger)
        menuScrollbar({(float)(listX + listW + 4), (float)listY, 4, (float)(visible * rowH)},
                      m_historyScroll, visible, n);

    // ── Map preview (right/top) ──
    int px = listX + listW + 30;
    int previewW = std::min(m_screenW - px - 30, 640);
    int previewH = previewW / 2;
    int py = listY;
    // The ledger gives the map the window: everything right of the list, as
    // tall as leaves room for two columns of controls underneath it.
    const int colX = px, areaW = m_screenW - px - 32;
    const int controlsH = 196;
    if (ledger) {
        previewW = areaW;
        previewH = std::min(areaW / 2, m_screenH - py - 24 - controlsH);
        previewW = std::min(previewW, previewH * 2);
        px = colX + (areaW - previewW) / 2;
    }
    m_historyPreviewRect = {(float)px, (float)py, (float)previewW, (float)previewH};
    if (m_historyPreviewTex.id > 0) {
        DrawTexturePro(m_historyPreviewTex, {0, 0, (float)m_historyPreviewTex.width, (float)m_historyPreviewTex.height},
                       {(float)px, (float)py, (float)previewW, (float)previewH}, {0, 0}, 0, WHITE);
    } else {
        DrawRectangle(px, py, previewW, previewH, ledger ? Color{17, 21, 28, 255} : Color{20, 20, 28, 255});
        DrawText(T("No preview"), px + previewW / 2 - 40, py + previewH / 2, 14, ledger ? odSheet::kDim : GRAY);
    }
    if (ledger) DrawRectangleLinesEx({(float)px, (float)py, (float)previewW, (float)previewH}, 1, odSheet::kEdge);
    else        DrawRectangleLines(px, py, previewW, previewH, {60, 60, 75, 255});
    // The war map writes its own date into the frame, where the chart is.
    if (n > 0 && m_historyIndex < n && m_historyStyle == HS_CLASSIC) {
        auto& s = m_historySnaps[m_historyIndex];
        const char* lbl = s.turn == 0 ? T("Start of game") : TextFormat(T("Turn %d"), s.turn);
        if (ledger) {
            int w = MeasureText(lbl, 16) + 16;
            DrawRectangle(px + 1, py + 1, w, 26, Color{11, 14, 19, 220});
            DrawText(lbl, px + 9, py + 6, 16, odSheet::kInk);
        } else {
            DrawText(lbl, px + 6, py + 4, 16, accent);
        }
    }
    // ── Transport: play, speed, and a timeline to scrub, on the map's foot ──
    if (n > 1) {
        const float barH = 30.0f;
        const Rectangle bar = {(float)px + 1, (float)(py + previewH) - barH - 1,
                               (float)previewW - 2, barH};
        DrawRectangleRec(bar, Color{10, 12, 18, 200});
        // Play / pause
        const Rectangle pb = {bar.x + 6, bar.y + 3, 24, 24};
        const bool phov = CheckCollisionPointRec(mouse, pb);
        const Color pc = phov ? accent : ink;
        if (m_historyPlaying) {
            DrawRectangle((int)pb.x + 6, (int)pb.y + 5, 4, 14, pc);
            DrawRectangle((int)pb.x + 14, (int)pb.y + 5, 4, 14, pc);
        } else {
            DrawTriangle({pb.x + 7, pb.y + 4}, {pb.x + 7, pb.y + 20}, {pb.x + 20, pb.y + 12}, pc);
        }
        if (phov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            if (!m_historyPlaying && m_historyPlayPos >= (float)(n - 1)) m_historyPlayPos = 0.0f;
            m_historyPlaying = !m_historyPlaying;
        }
        // Speed: 1x, 2x, 4x
        const Rectangle sb = {pb.x + pb.width + 6, bar.y + 4, 34, 22};
        const bool shov = CheckCollisionPointRec(mouse, sb);
        DrawRectangleLinesEx(sb, 1, shov ? accent : Color{90, 96, 110, 255});
        const char* sp = TextFormat("%dx", m_historySpeed);
        DrawText(sp, (int)(sb.x + (sb.width - MeasureText(sp, 13)) / 2), (int)sb.y + 5, 13, shov ? accent : ink);
        if (shov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
            m_historySpeed = m_historySpeed >= 4 ? 1 : m_historySpeed * 2;
        // Fit: back to the automatic theatre, once the player has framed one.
        Rectangle fb = {sb.x + sb.width + 6, sb.y, 0, sb.height};
        if (m_historyStyle == HS_WARMAP && m_warViewSet) {
            const char* fl = T("Fit");
            fb.width = (float)MeasureText(fl, 13) + 14;
            const bool fhov = CheckCollisionPointRec(mouse, fb);
            DrawRectangleLinesEx(fb, 1, fhov ? accent : Color{90, 96, 110, 255});
            DrawText(fl, (int)fb.x + 7, (int)fb.y + 5, 13, fhov ? accent : ink);
            if (fhov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
                m_warViewSet = false;
                m_historyPreviewPos = -1.0f;
            }
        }
        // How to frame a theatre, until the player has.
        if (m_historyStyle == HS_WARMAP && !m_warViewSet && n > 1) {
            const char* hint = T("Wheel to zoom, drag to pan");
            DrawText(hint, (int)(px + 8), (int)(py + 8), 12, Color{230, 232, 238, 200});
        }
        // Where we are
        // Nearest turn, as the frame's own heading flips at the midpoint.
        const int curTurn = m_historySnaps[std::clamp((int)std::lround(m_historyPlayPos), 0, n - 1)].turn;
        const std::string when = historyDateFor(curTurn);
        const char* lbl = when.empty() ? TextFormat(T("Turn %d"), curTurn)
                                       : TextFormat("%s  ·  %s", when.c_str(), TextFormat(T("Turn %d"), curTurn));
        const int lw = MeasureText(lbl, 13);
        DrawText(lbl, (int)(bar.x + bar.width) - lw - 10, (int)bar.y + 9, 13, ink);
        // Timeline
        const float tx0 = (fb.width > 0 ? fb.x + fb.width : sb.x + sb.width) + 14, tx1 = bar.x + bar.width - lw - 24;
        if (tx1 > tx0 + 40) {
            const float ty = bar.y + barH / 2;
            const Rectangle hit = {tx0 - 6, bar.y, tx1 - tx0 + 12, barH};
            const float f = m_historyPlayPos / (float)(n - 1);
            DrawRectangle((int)tx0, (int)ty - 2, (int)(tx1 - tx0), 4, Color{60, 66, 80, 255});
            DrawRectangle((int)tx0, (int)ty - 2, (int)((tx1 - tx0) * f), 4, accent);
            DrawCircle((int)(tx0 + (tx1 - tx0) * f), (int)ty, 6, ink);
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(mouse, hit))
                m_historyScrubbing = true;
            if (m_historyScrubbing) {
                if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) m_historyScrubbing = false;
                const float g = std::clamp((mouse.x - tx0) / (tx1 - tx0), 0.0f, 1.0f);
                m_historyPlaying = false;
                m_historyPlayPos = g * (float)(n - 1);
                m_historyIndex = (int)std::floor(m_historyPlayPos);
                m_historyConfirmRevert = false;
            }
        }
    }

    py += previewH + (ledger ? 18 : 8);
    if (ledger) px = colX;
    const int controlsTop = py;

    // In the ledger: two columns under the map, the view on the left and the
    // export on the right. In Classic: one column, as it always was.
    const int colW = ledger ? (areaW - 32) / 2 : std::min(previewW, 560);
    // Labels sit in a fixed gutter in the ledger, so the controls line up.
    const int gutter = ledger ? 130 : 0;

    // Style: Classic or War map. Remembered, because it is also what the
    // next export draws.
    {
        static const char* STYLE_LABELS[] = {"Classic", "War map"};
        DrawText(T("Style:"), px, py + (ledger ? 6 : 4), 14, dim);
        int sbx = px + (ledger ? gutter : 50);
        for (int v = 0; v < 2; ++v) {
            Rectangle r = {(float)sbx, (float)py, 100, (float)(ledger ? 26 : 24)};
            if (chip(r, T(STYLE_LABELS[v]), m_historyStyle == v, 13) &&
                IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && m_historyStyle != v) {
                m_historyStyle = v;
                m_config.timelapseStyle = v;
                if (!m_configPath.empty()) m_config.save(m_configPath);
            }
            sbx += ledger ? 100 : 106;
        }
        py += 34;
    }

    if (m_historyStyle == HS_CLASSIC) {
        // View toggle buttons
        DrawText(T("View:"), px, py + (ledger ? 6 : 4), 14, dim);
        int vbx = px + (ledger ? gutter : 50);
        for (int v = 0; v < 3; ++v) {
            Rectangle r = {(float)vbx, (float)py, 100, (float)(ledger ? 26 : 24)};
            if (chip(r, T(HIST_VIEW_LABELS[v]), m_historyView == v, 13) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
                m_historyView = (HistoryView)v;
            vbx += ledger ? 100 : 106;
        }
    } else {
        // The statistics panel at all, then what it shows.
        DrawText(T("Statistics:"), px, py + (ledger ? 6 : 4), 14, dim);
        int vbx = px + (ledger ? gutter : 80);
        {
            static const char* ONOFF[] = {"Off", "On"};
            for (int v = 0; v < 2; ++v) {
                Rectangle r = {(float)vbx, (float)py, 60, (float)(ledger ? 26 : 24)};
                if (chip(r, T(ONOFF[v]), (int)m_historyStats == v, 12) &&
                    IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && (int)m_historyStats != v) {
                    m_historyStats = v == 1;
                    m_config.timelapseStats = m_historyStats;
                    if (!m_configPath.empty()) m_config.save(m_configPath);
                }
                vbx += ledger ? 60 : 64;
            }
        }
        py += 34;
        if (m_historyStats) {
            static const char* CHART_LABELS[] = {"Army & economy", "Territory", "Population", "Navy"};
            DrawText(T("Chart:"), px, py + (ledger ? 6 : 4), 14, dim);
            vbx = px + (ledger ? gutter : 50);
            const int cwL = std::max(60, std::min(100, (colW - gutter) / HC_COUNT));
            for (int v = 0; v < HC_COUNT; ++v) {
                // Classic: each chip as wide as its label needs.
                const int cw = std::max(ledger ? cwL : 92, MeasureText(T(CHART_LABELS[v]), 12) + (ledger ? 14 : 18));
                Rectangle r = {(float)vbx, (float)py, (float)cw, (float)(ledger ? 26 : 24)};
                if (chip(r, T(CHART_LABELS[v]), m_historyChart == v, 12) &&
                    IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && m_historyChart != v) {
                    m_historyChart = v;
                    m_config.timelapseChart = v;
                    if (!m_configPath.empty()) m_config.save(m_configPath);
                }
                vbx += ledger ? cw : cw + 6;
            }
            py += 34;
        }
    }
    if (m_historyStyle == HS_CLASSIC) py += 34;

    // ── Export controls ──
    DrawText(T("GIF resolution:"), px, py + (ledger ? 2 : 0), 14, dim);
    int rbx = px + (ledger ? gutter : 130);
    // In the ledger the three chips end where the column does.
    const int resW = ledger ? std::min(140, (colW - gutter) / HIST_RES_COUNT) : 150;
    for (int i = 0; i < HIST_RES_COUNT; ++i) {
        Rectangle r = {(float)rbx, (float)py - 4, (float)resW, (float)(ledger ? 26 : 24)};
        if (chip(r, HIST_RES[i].label, i == m_historyResIndex, 12) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) {
            m_historyResIndex = i;
            m_historyDestPath = defaultTimelapsePath(m_historySavePath, HIST_RES[i].w, HIST_RES[i].h);
        }
        rbx += ledger ? resW : 156;
    }
    py += 30;

    const char* smooth = TextFormat(T("Smoothing: %d frames/turn"), m_historySubFrames);
    DrawText(smooth, px, py, 13, dim);
    {
        int bx = ledger ? std::max(px + 210, px + MeasureText(smooth, 13) + 14) : px + 210;
        Rectangle minus = {(float)bx, (float)py - 4, 24, 20};
        Rectangle plus  = {(float)(bx + 28), (float)py - 4, 24, 20};
        for (int i = 0; i < 2; ++i) {
            Rectangle r = i ? plus : minus;
            bool hov = CheckCollisionPointRec(mouse, r);
            if (ledger) {
                DrawRectangleRec(r, hov ? Color{40, 49, 62, 255} : odSheet::kBand);
                DrawRectangleLinesEx(r, 1, hov ? accent : odSheet::kRule);
            } else {
                DrawRectangleRounded(r, 0.2f, 4, hov ? Color{55,55,70,255} : Color{30,30,40,255});
                DrawRectangleRoundedLines(r, 0.2f, 4, Color{80,80,95,255});
            }
            DrawText(i ? "+" : "-", (int)r.x + 9, (int)r.y + 3, 14, ink);
            if (hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT))
                m_historySubFrames = std::clamp(m_historySubFrames + (i ? 1 : -1), 1, 12);
        }
    }
    py += 30;

    const int leftEnd = py;
    if (ledger) { px = colX + colW + 32; py = controlsTop; }

    // Destination path field
    DrawText(T("Save GIF to:"), px, py, 13, dim); py += 18;
    {
        Rectangle field = {(float)px, (float)py, (float)colW, (float)(ledger ? 28 : 26)};
        bool hov = CheckCollisionPointRec(mouse, field);
        if (ledger) {
            DrawRectangleRec(field, m_historyEditingDest ? Color{16, 20, 27, 255} : hov ? Color{27, 33, 43, 255} : Color{17, 21, 28, 255});
            DrawRectangleLinesEx(field, 1, m_historyEditingDest ? accent : hov ? odSheet::kEdge : odSheet::kRule);
        } else {
            DrawRectangleRounded(field, 0.1f, 4, m_historyEditingDest ? Color{35,35,50,255} : (hov ? Color{28,28,38,255} : Color{22,22,30,255}));
            DrawRectangleRoundedLines(field, 0.1f, 4, m_historyEditingDest ? accent : Color{60,60,75,255});
        }
        // Show the tail of long paths so the filename stays visible
        std::string shown = m_historyDestPath;
        int maxCh = (int)(field.width - 16) / 8;
        if ((int)shown.size() > maxCh) shown = "..." + shown.substr(shown.size() - maxCh + 3);
        DrawText(shown.c_str(), (int)field.x + 8, (int)(field.y + (field.height - 13) / 2), 13,
                 m_historyEditingDest ? (ledger ? odSheet::kInk : accent) : ink);
        if (ledger && m_historyEditingDest && (int)(GetTime() * 2) % 2 == 0)
            DrawRectangle((int)field.x + 9 + MeasureText(shown.c_str(), 13), (int)field.y + 7, 2, 14, accent);
        if (hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) m_historyEditingDest = true;
        else if (m_historyEditingDest && IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && !hov) m_historyEditingDest = false;
    }
    py += 34 + (ledger ? 6 : 0);

    // ── Action buttons ──
    auto button = [&](const char* label, int y, int w, bool enabled, Color tint, MenuBtn kind) -> bool {
        Rectangle r = {(float)px, (float)y, (float)w, 34};
        if (ledger) return menuButton(r, label, kind, enabled, 15) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
        bool hov = enabled && CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.15f, 6, enabled ? (hov ? ColorAlpha(tint, 0.30f) : ColorAlpha(tint, 0.15f)) : Color{22,22,28,200});
        DrawRectangleRoundedLines(r, 0.15f, 6, enabled ? tint : Color{50,50,60,150});
        DrawText(label, (int)(r.x + r.width / 2 - MeasureText(label, 15) / 2), (int)r.y + 9, 15,
                 enabled ? WHITE : Color{110,110,120,200});
        return hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    };

    bool haveTurns = n > 1;
    if (button(T("Download GIF of playthrough"), py, colW, haveTurns, accent, MenuBtn::Primary)) {
        std::string msg;
        if (exportHistoryGif(m_historySavePath, HIST_RES[m_historyResIndex].w,
                             HIST_RES[m_historyResIndex].h, m_historySubFrames, m_historyDestPath, msg))
            achNote("timelapses");
        m_historyStatus = msg;
    }
    py += 42;

    bool canRevert = (n > 0 && m_historyIndex >= 0 && m_historyIndex < n &&
                      m_historySnaps[m_historyIndex].hasState);
    int revertTurn = (n > 0 && m_historyIndex < n) ? m_historySnaps[m_historyIndex].turn : 0;
    const char* revertLabel = !canRevert ? T("Revert (no snapshot for this turn)")
                            : m_historyConfirmRevert ? T("Click again to confirm revert")
                            : TextFormat(T("Revert to turn %d"), revertTurn);
    if (button(revertLabel, py, colW, canRevert, Color{220,140,70,255},
               m_historyConfirmRevert ? MenuBtn::Danger : MenuBtn::Warn)) {
        if (!m_historyConfirmRevert) {
            m_historyConfirmRevert = true;
        } else {
            int t = revertTurn;
            m_paused = false;
            // revertToTurn() owns the screen transition: a revert that needs the
            // save loaded first has to stay on SCREEN_LOADING until the async
            // load finishes, so forcing SCREEN_PLAYING here would strand it.
            revertToTurn(t);
        }
    }
    py += 42;

    int halfW = (colW - 10) / 2;
    auto plain = [&](Rectangle r, const char* label) -> bool {
        if (ledger) return menuButton(r, label, MenuBtn::Plain, true, 14) && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
        bool hov = CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.15f, 6, hov ? Color{50,50,64,255} : Color{30,30,40,255});
        DrawRectangleRoundedLines(r, 0.15f, 6, Color{90,90,110,255});
        DrawText(label, (int)(r.x + r.width/2 - MeasureText(label, 14)/2), (int)r.y + 10, 14, WHITE);
        return hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    };
    // Back to save selection
    if (plain({(float)px, (float)py, (float)halfW, 34}, T("Back to save selection"))) {
        m_inHistory = false;
        m_currentScreen = SCREEN_FILE_BROWSER;
        m_browsingSaves = true;
    }
    // Close
    if (plain({(float)(px + halfW + 10), (float)py, (float)halfW, 34}, T("Close")))
        m_inHistory = false;
    py += 44;

    if (!m_historyStatus.empty()) {
        if (ledger) {
            // Under the view controls, where the left column ends.
            int fs = 14;
            std::string t = odText::fitToWidth(m_historyStatus, colW, fs, 10);
            DrawText(t.c_str(), colX, leftEnd + 8, fs, accent);
        } else {
            DrawText(m_historyStatus.c_str(), px, py, 13, accent);
        }
    }
    historyDemoShot();
}
