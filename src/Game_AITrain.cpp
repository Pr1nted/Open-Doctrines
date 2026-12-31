#include "Game.h"
#include "ai/AIVersion.h"
#include <fstream>
#include "ai/MoneyLedger.h"
#include "GameInternals.h"
#include "MapEditor.h"
#include "ai/AISystem.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <array>
#include <cstdio>
#include <random>
#include <unordered_set>
#include <string>
#include <unordered_map>

// Journal 465: where rebellions land, under OD_REBLOC. File scope because the eval
// walks its maps sequentially in one process; a parallel trainer would need these
// per-worker, and nothing reads them unless OD_REBLOC is set.
long long g_reblocTotal = 0, g_reblocRecent = 0;
long long g_reblocFavoured = 0, g_reblocStarved = 0, g_reblocNoDist = 0;
long long g_reblocNeverMoved = 0;
// Journal 478: who receives ground the seat loses, under OD_LOSTTO.
long long g_lostTotal = 0, g_lostFoe = 0, g_lostRebel = 0, g_lostNeither = 0;
// getpid, to name the throwaway training map per process so two trainers do not
// delete each other's. POSIX spells it unistd.h/getpid; MSVC spells it
// process.h/_getpid and has no unistd.h at all.
#ifdef _WIN32
  #include <process.h>
  #define getpid _getpid
#else
  #include <unistd.h>
#endif
#ifdef __APPLE__
#include <IOKit/pwr_mgt/IOPMLib.h>
#endif

// ─── Headless AI self-play training ──────────────────────
// `OpenDoctrines --train-ai [maps] [turns] [countries] [seed]`
//   maps      0 = train forever, rotating maps until the window is closed
//   turns     per-map turn cap (default 3000); maps also rotate when decided
//             or after ~1500 turns with no strategic progress
//   countries 0 = the scenario decides; >0 forces a fixed count
//
// Each round: pick a scenario archetype, generate a fresh procedural map from
// it, load it through the exact same pipeline the menu uses (so training sees
// real game state, not a mock), let every country play against each other,
// then rotate. Rotating maps AND scenario shapes is what stops the net from
// overfitting one geography: features are ratios/normalised values, so what
// transfers between worlds is strategy, not memorised terrain. The model file
// is saved every 25 turns and on window close, so a run can be stopped at any
// time without losing progress.

namespace {
// Scenario archetypes: deliberately different strategic worlds. Land wars on
// a pangaea, naval invasions across archipelagos, crowded borders, 1v1 duels…
// Ranges are jittered per round so no two rounds are identical.
struct Scenario {
    const char* name;
    float landMin, landMax;      // landCoverage
    int contMin, contMax;        // numContinents
    float jagMin, jagMax;        // jaggedness
    float densMin, densMax;      // provinceDensity
    int countriesMin, countriesMax;
};
const Scenario SCENARIOS[] = {
    {"pangaea",     0.45f, 0.60f, 1, 2, 0.15f, 0.35f, 0.8f, 1.4f, 20, 45},
    {"continents",  0.30f, 0.42f, 3, 5, 0.20f, 0.40f, 0.8f, 1.2f, 25, 50},
    {"islands",     0.18f, 0.28f, 6, 9, 0.40f, 0.65f, 1.0f, 1.6f, 15, 35},
    {"archipelago", 0.12f, 0.20f, 8, 12, 0.50f, 0.70f, 1.2f, 2.0f, 10, 25},
    {"crowded",     0.35f, 0.50f, 2, 4, 0.20f, 0.40f, 1.4f, 2.2f, 50, 80},
    {"sparse",      0.30f, 0.45f, 2, 5, 0.15f, 0.35f, 0.4f, 0.8f, 8,  16},
    {"duel",        0.35f, 0.50f, 1, 2, 0.20f, 0.40f, 0.8f, 1.2f, 2,  5},
    {"coldwar",     0.30f, 0.45f, 2, 3, 0.20f, 0.40f, 0.9f, 1.3f, 6,  12},
};
const int SCENARIO_COUNT = sizeof(SCENARIOS) / sizeof(SCENARIOS[0]);

// ── The worlds a player actually opens ──
//
// Everything above generates its map. These are the six in data/STDmaps that
// the new-game menu offers, and until now neither training nor measurement had
// ever seen one. A generated archetype has no historical alliance network, no
// real claims, no minority map anyone has heard of, and nothing remotely like
// the 185-country present-day world; it has an even spread of country sizes
// where a real scenario has five great powers and forty small states.
//
// Every one of those differences is something buildFeatures reads. So the
// policy met all of it for the first time in the PLAYER'S game -- the one run
// that cannot be re-rolled, on the map the whole project is nominally about.
//
// Filenames rather than the maps_index.json the menu reads: this list has to
// work headless on a machine with no data/ overlay, and an index that gains an
// entry should not silently change what a benchmark measures. Keep it in step
// with that file by hand; a scenario missing from here is only missing from
// training, and one missing from there is missing from the game.
struct ShippedMap { const char* file; const char* name; };
const ShippedMap SHIPPED_MAPS[] = {
    {"STDmaps/1914.odmap", "1914"},
    {"STDmaps/1918.odmap", "1918"},
    {"STDmaps/1939.odmap", "1939"},
    {"STDmaps/1945.odmap", "1945"},
    {"STDmaps/1962.odmap", "1962"},
    {"STDmaps/map.odmap",  "modern"},
};
const int SHIPPED_COUNT = sizeof(SHIPPED_MAPS) / sizeof(SHIPPED_MAPS[0]);

// How often a training round plays a shipped scenario instead of a generated
// one. Every third, not every round: there are six fixed worlds and a policy
// given nothing else would learn those six rather than learn to play. The
// generated archetypes are what supplies variety; these are what stop it being
// variety around the wrong centre.
const int SHIPPED_TRAIN_EVERY = 3;

float randRange(std::mt19937& rng, float lo, float hi) {
    return lo + (hi - lo) * std::uniform_real_distribution<float>(0.0f, 1.0f)(rng);
}
int randRange(std::mt19937& rng, int lo, int hi) {
    return std::uniform_int_distribution<int>(lo, hi)(rng);
}

// Tiny reward sparkline, zero-centered: the midline is reward 0, scale is the
// largest |value| in view (min ±0.25 so near-zero noise doesn't fill the box).
// Above the line = average country gaining, below = losing.
void drawSparkline(const std::deque<float>& hist, Rectangle box, Color col, const char* label) {
    DrawRectangleRec(box, {255, 255, 255, 8});
    DrawRectangleLinesEx(box, 1, {255, 255, 255, 30});
    float midY = box.y + box.height / 2;
    DrawLineV({box.x, midY}, {box.x + box.width, midY}, {255, 255, 255, 25}); // zero axis
    DrawText(label, (int)box.x + 4, (int)box.y + 2, 10, {200, 200, 200, 180});
    if (hist.size() < 2) return;
    float mag = 0.25f;
    for (float v : hist) mag = std::max(mag, std::fabs(v));
    float halfH = box.height / 2 - 10;
    float dx = box.width / (hist.size() - 1);
    Vector2 prev{};
    for (size_t i = 0; i < hist.size(); ++i) {
        Vector2 pt = {box.x + i * dx, midY - hist[i] / mag * halfH};
        if (i) DrawLineV(prev, pt, col);
        prev = pt;
    }
    DrawText(TextFormat("%+.2f", hist.back()), (int)(box.x + box.width - 38),
             (int)box.y + 2, 10, col);
}
} // namespace

// OD_PROBE_RELEASE=1: how much of the world could be released, and why not.
// Called from the eval report and from --simulate, because the question worth
// asking is about the SHIPPED maps and the eval only ever runs generated ones.
void Game::reportReleaseProbe() {
    if (!std::getenv("OD_PROBE_RELEASE")) return;

        int withAny = 0, withWhole = 0, countries = 0, regions = 0;
        int failDom = 0, failAlign = 0, failSize = 0, failCap = 0;
        ReleaseRejects rej;
        for (const auto& [cid, c] : m_countries.getAll()) {
            if (cid <= 0) continue;
            int held = 0; for (int q : provincesOf(cid)) { (void)q; ++held; }
            if (held <= 0) continue;
            ++countries;
            const auto rr = releasableRegions(cid, &rej);
            if (!rr.empty()) {
                ++withAny; regions += (int)rr.size();
                // Named, because "13 of 66 countries" does not tell you
                // WHICH -- and the answer turned out to be that several of
                // them were being offered their own core people.
                printf("[RELEASE]   %s (%d provinces): %d region(s), first is %s x%d\n",
                       c.name.c_str(), held, (int)rr.size(), rr[0].minority.c_str(),
                       (int)rr[0].provinces.size());
            }
            // What this country could have released BEFORE oversized regions
            // were offered for trimming, so the fix can be quoted as a
            // difference rather than asserted.
            for (const auto& r : rr)
                if (!r.oversized) { ++withWhole; break; }
            // Why not: count provinces failing each gate in turn.
            for (int pid : provincesOf(cid)) {
                auto mit = m_provinceMinorities.find(pid);
                if (mit == m_provinceMinorities.end() || mit->second.empty()) continue;
                const MinorityGroup* top = nullptr;
                for (const auto& mg : mit->second) if (!top || mg.pct > top->pct) top = &mg;
                if (!top) continue;
                if (top->pct < RELEASE_DOMINANCE_PCT) { ++failDom; continue; }
                if (getMinorityAlignment(cid, top->name) > RELEASE_MAX_ALIGNMENT) { ++failAlign; continue; }
                ++failSize;
            }
            (void)failCap;
        }
        printf("[RELEASE] countries=%d withRegion=%d regions=%d | provinces failing: "
               "dominance=%d alignment=%d passedBoth=%d\n",
               countries, withAny, regions, failDom, failAlign, failSize);
        printf("[RELEASE] blobs=%d accepted=%d tooSmall=%d tooLarge=%d "
               "core=%d countriesTooSmallForTheRules=%d\n",
               rej.blobs, rej.accepted, rej.tooSmall, rej.tooLarge, rej.core,
                   rej.impossible);
}

void Game::setAIWorker(int id, int count) {
    if (count <= 1 || id < 0 || id >= count) return;
    m_aiWorkerId = id;
    m_aiWorkerCount = count;
    m_aiModelPath = TextFormat("ai/model.w%d.bin", id);
    // Seed a fresh worker from the shared model if it has no file of its own,
    // so a pool starts from the training already done rather than from noise.
    // Copied rather than symlinked: the whole point is that workers diverge.
    const std::string own = m_dataDir + m_aiModelPath;
    const std::string shared = m_dataDir + "ai/model.bin";
    if (!FileExists(own.c_str()) && FileExists(shared.c_str())) {
        int len = 0;
        if (unsigned char* data = LoadFileData(shared.c_str(), &len)) {
            SaveFileData(own.c_str(), data, len);
            UnloadFileData(data);
            printf("[TRAIN] worker %d seeded from ai/model.bin\n", id);
        }
    }
    printf("[TRAIN] worker %d of %d — model %s\n", id, count, m_aiModelPath.c_str());
}

void Game::runAITraining(int numMaps, int turnsPerMap, int numCountries, unsigned int baseSeed) {
    // A training run is something you watch, and usually something you watch
    // through a pipe or a redirect -- which makes stdout fully buffered, so
    // hours of [TRAIN] and [AI] output sit in a 4 KB buffer instead of
    // appearing. Line buffering costs nothing here and is the difference
    // between a log you can tail and one that looks like a hung process.
#ifdef _WIN32
    // MSVC has no line buffering and takes _IOLBF with size 0 as an invalid
    // parameter: the CRT fails fast (0xC0000409) before a line is printed.
    setvbuf(stdout, nullptr, _IONBF, 0);
#else
    setvbuf(stdout, nullptr, _IOLBF, 0);
#endif
    const bool infinite = numMaps <= 0;
    printf("[TRAIN] Self-play: %s x %d turn(s)%s, base seed %u\n",
           infinite ? "endless maps" : TextFormat("%d map(s)", numMaps), turnsPerMap,
           numCountries > 0 ? TextFormat(", %d countries fixed", numCountries) : ", scenario-sized countries",
           baseSeed);
    // The file this run WRITES. setAIWorker redirects m_aiModelPath to
    // ai/model.w<id>.bin whenever --worker is given, and runs before this
    // (runHeadlessAI), so the literal "ai/model.bin" that used to be here named
    // the untouched PARENT on every worker run -- two lines below the worker
    // line that said otherwise. Journal 358 nearly benched that parent against
    // itself on the strength of it. Non-worker runs still print ai/model.bin,
    // the default.
    printf("[TRAIN] Model: %s%s  (close the window any time — progress is saved)\n",
           m_dataDir.c_str(), m_aiModelPath.c_str());

    auto runStart = std::chrono::steady_clock::now();
    std::mt19937 rng(baseSeed);
    long long totalTurns = 0;
    bool aborted = false;
    // Pool synchronisation cadence. Long enough that a worker has learned
    // something worth sharing, short enough that the copies cannot drift far
    // apart — averaging is only a good approximation of a summed gradient
    // while the things being averaged are still near each other.
    const double PEER_SYNC_SECONDS = 120.0;
    double lastPeerSync = GetTime();

    // Training must never wait on the display: VSync would add up to 16ms per
    // turn once the simulation itself gets fast. Restored on exit.
    applyFpsTarget(-1);

#ifdef __APPLE__
    // Keep the Mac awake for overnight runs. This blocks IDLE system sleep
    // (the timer that sleeps an idle machine), so a locked screen or an idle
    // desktop keeps training. It does NOT override closing a laptop lid —
    // built-in-display clamshell sleep can't be prevented; use an external
    // display in clamshell, or keep the lid open.
    IOPMAssertionID sleepAssertion = 0;
    IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep,
                                kIOPMAssertionLevelOn,
                                CFSTR("OpenDoctrines AI training"), &sleepAssertion);
#endif

    // Mini political map: a 256x128 ownership sample refreshed every few
    // turns. 32k pixel lookups — microseconds, unlike the real 33M-pixel
    // political texture the training mode skips.
    const int MINI_W = 256, MINI_H = 128;
    std::vector<Color> miniPix((size_t)MINI_W * MINI_H, BLACK);
    Texture2D miniTex{};
    auto refreshMiniMap = [&]() {
        // idAt, not the image: a world held compact has no image to read.
        const int iw = m_provinces.getWidth(), ih = m_provinces.getHeight();
        if (!m_provinces.hasPixels() || iw <= 0 || ih <= 0) return;
        for (int y = 0; y < MINI_H; ++y) {
            int sy = y * ih / MINI_H;
            for (int x = 0; x < MINI_W; ++x) {
                int sx = x * iw / MINI_W;
                int pid = m_provinces.idAt(sx, sy);
                Color out = {12, 24, 40, 255}; // sea
                if (pid > 0 && pid < (int)m_provinceCountryLookup.size()) {
                    int cid = m_provinceCountryLookup[pid];
                    if (cid > 0) {
                        const Country* cc = m_countries.getCountry(cid);
                        out = cc ? cc->color : Color{90, 90, 90, 255};
                        out.a = 255;
                    } else {
                        out = {60, 60, 60, 255}; // unowned land
                    }
                }
                miniPix[(size_t)y * MINI_W + x] = out;
            }
        }
        if (miniTex.id == 0) {
            Image mi{miniPix.data(), MINI_W, MINI_H, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
            miniTex = LoadTextureFromImage(mi);
        } else {
            UpdateTexture(miniTex, miniPix.data());
        }
    };

    for (int m = 0; (infinite || m < numMaps) && !aborted; ++m) {
        // ── 1. Pick a world ──
        // Every SHIPPED_TRAIN_EVERY-th round plays one of the maps the game
        // actually ships, cycling through them; the rest generate. Interleaved
        // rather than run in a block so the policy never spends a long stretch
        // seeing only one kind of world -- the arrangement that produces a
        // model good at whichever it saw last.
        const ShippedMap* ship = ((m + 1) % SHIPPED_TRAIN_EVERY == 0)
                                     ? &SHIPPED_MAPS[(m / SHIPPED_TRAIN_EVERY) % SHIPPED_COUNT]
                                     : nullptr;
        // OD_HIST_ONLY (Workstream H): force every training map to be the 1939
        // scenario so the historical reward sees enough density to be measurable
        // (1939 is otherwise 1 map in 18). Inert unless the env var is set.
        static const bool histOnly = std::getenv("OD_HIST_ONLY") != nullptr;
        if (histOnly) for (const auto& sm : SHIPPED_MAPS) if (std::string(sm.name)=="1939") { ship=&sm; break; }
        // Cycle archetypes so every shape gets equal training time, jitter
        // everything else so no two rounds are the same world.
        const Scenario& sc = SCENARIOS[m % SCENARIO_COUNT];
        MapEditor::GeneratorParams p;
        p.seed = (int)(rng() & 0x7FFFFFFF);
        // Same reasoning as the evaluation loop below: turn logic uses rand(),
        // and raylib seeds it from the clock. Training tolerates noise better
        // than measurement does, but a training run that cannot be replayed
        // cannot be debugged either.
        srand((unsigned int)p.seed);
        seedSimRng((unsigned int)p.seed);
        p.landCoverage = randRange(rng, sc.landMin, sc.landMax);
        p.numContinents = randRange(rng, sc.contMin, sc.contMax);
        p.jaggedness = randRange(rng, sc.jagMin, sc.jagMax);
        p.provinceDensity = randRange(rng, sc.densMin, sc.densMax);
        p.numCountries = numCountries > 0 ? numCountries
                                          : randRange(rng, sc.countriesMin, sc.countriesMax);

        if (ship)
            printf("[TRAIN] Map %d%s: SHIPPED %s (%s) rollseed=%d\n",
                   m + 1, infinite ? "" : TextFormat("/%d", numMaps),
                   ship->name, ship->file, p.seed);
        else
            printf("[TRAIN] Map %d%s: scenario=%s seed=%d land=%.2f continents=%d jag=%.2f density=%.2f countries=%d\n",
                   m + 1, infinite ? "" : TextFormat("/%d", numMaps), sc.name, p.seed,
                   p.landCoverage, p.numContinents, p.jaggedness, p.provinceDensity, p.numCountries);

        // Tear the previous world down BEFORE generating the next map, so the
        // old Game's ~1.5 GB of per-pixel buffers aren't still resident while
        // the MapEditor allocates another ~1 GB to build the new one — that
        // overlap is what pushed the peak into an OOM kill on big maps. Also
        // persists the AI model before the map rotates. (Harmless no-op on the
        // very first round when nothing is loaded yet.)
        // Generating and loading a world is the one burst of full-tilt CPU the
        // per-turn throttle never sees — it happens outside the turn loop. On a
        // long run it is a rounding error, but a rotation every few thousand
        // turns pegging every core is exactly what a player who set the limiter
        // asked not to happen, so the phase pays its own idle time below.
        auto genStart = std::chrono::steady_clock::now();
        unloadGameData();

        std::string odmPath;
        if (ship) {
            // A shipped map is not built, only opened -- but the seeding above
            // still applies: the WORLD is fixed and the GAME played on it is
            // not, so two rounds on 1939 are two different games rather than
            // the same one replayed.
            odmPath = m_dataDir + ship->file;
            if (!FileExists(odmPath.c_str())) {
                printf("[TRAIN] %s not installed, skipping round\n", odmPath.c_str());
                continue;
            }
        } else {
            // Per-process temp map name: a second trainer (or a stray teardown
            // from a previous run) must not delete the map this one just built.
            std::string mapName = TextFormat("__ai_training_%d__", (int)getpid());
            MapEditor ed;
            ed.init(m_screenW, m_screenH, m_dataDir);
            odmPath = ed.generateAndExportHeadless(p, mapName.c_str());
            if (odmPath.empty()) {
                printf("[TRAIN] Map generation failed, skipping round\n");
                continue;
            }
        }
        if (WindowShouldClose()) break;

        // ── 2. Load it through the normal pipeline (no world save) ──
        // (World already torn down above, before generation.)
        startLoading(odmPath);
        while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE)
            updateLoading();
        if (m_loadingFailed) {
            printf("[TRAIN] Failed to load %s, skipping round\n", odmPath.c_str());
            continue;
        }
        hideLoadingScreen();
        throttleForBudget(std::chrono::duration<double>(
                              std::chrono::steady_clock::now() - genStart).count(),
                          /*maxSleepSeconds=*/300.0);
        m_currentSavePath.clear(); // never write an .odsv during training
        m_playerCountryId = 0;     // spectator: every country is AI-driven
        m_aiTraining = true;

        // Headless self-play exists to learn, so it always learns.
        //
        // config.aiLearning defaults to false and gates AISystem::endTurn(),
        // because in-game learning is an opt-in experiment that must not mutate
        // data/ai/model.bin behind a player's back. That switch is about normal
        // play; applying it here silently turned --train-ai into an expensive
        // no-op -- it ran thousands of turns, took no gradient steps, and left
        // the dashboard's reward graphs empty because nothing fed them.
        m_config.aiLearning = true;

        // Governments in exile, as in the eval below: OD_EXILE only, so a
        // training run without it is unchanged. This is how the exile brain
        // (src/ai/ExileBrain.h) gets its games.
        m_exiles.clear();
        m_provinceHomeOwner.clear();
        m_exileWorld = false;
        if (const char* e = std::getenv("OD_EXILE")) m_exileWorld = (*e && *e != '0');
        if (m_exileWorld) printf("[EXILE] governments in exile: %s\n", exileActive() ? "on" : "BLOCKED");

        // ── 2b. Teach the net to live with UNCLAIMED and BLOCKED land ──
        // The procedural generator fills EVERY province, so the shipped net never
        // trained against empty or impassable ground -- which is exactly why it
        // sat idle on the 83%-unclaimed 50 BC map (0 of 2509 taken in 15 turns).
        // For a share of generated rounds, vacate the smallest countries to
        // UNCLAIMED (frontier to be colonised) and scatter a few BLOCKED
        // (impassable) provinces, so self-play happens on colonisation-shaped
        // worlds: the colonizeReflex expands into the empty space and the reward
        // teaches the net to play with it present. OD_TRAIN_UNCLAIMED=0 turns it
        // off; inert on shipped maps, which already carry their own empty land.
        if (!ship) {
            static const bool trainUnc =
                !std::getenv("OD_TRAIN_UNCLAIMED") || atoi(std::getenv("OD_TRAIN_UNCLAIMED")) != 0;
            if (trainUnc && (p.seed & 1)) {                 // ~half of generated rounds
                std::vector<std::pair<int,int>> bySize;     // (province count, cid)
                for (auto& [cid, provs] : m_countryProvinces) {
                    if (cid <= 0 || cid == Game::UNC_CID || cid == Game::BLC_CID) continue;
                    bySize.push_back({(int)provs.size(), cid});
                }
                std::sort(bySize.begin(), bySize.end());
                const int vacate = std::max(1, (int)bySize.size() / 3);
                std::vector<std::pair<int,int>> toUnc;      // (pid, oldOwner), collected first
                for (int i = 0; i < vacate && i < (int)bySize.size(); ++i)
                    for (int pid : provincesOf(bySize[i].second))
                        toUnc.push_back({pid, bySize[i].second});
                for (auto& pr : toUnc)
                    if (Province* pp = m_provinces.getProvinceById(pr.first)) {
                        pp->countryId = Game::UNC_CID;
                        reindexProvinceOwner(pr.first, pr.second, Game::UNC_CID);
                        m_provinceArmies.erase(pr.first);   // no stranded garrisons
                    }
                int blocked = 0;
                const int targetBlocked = std::max(4, (int)m_provinces.getAllProvinces().size() / 80);
                std::vector<std::pair<int,int>> toBlc;
                for (auto& [pid, prov] : m_provinces.getAllProvinces()) {
                    if ((int)toBlc.size() >= targetBlocked) break;
                    const int o = prov.countryId;
                    if (o <= 0 || o == Game::UNC_CID || o == Game::BLC_CID) continue;
                    if (((unsigned)pid * 2654435761u) % 40u != 0u) continue;   // ~2.5% scatter
                    toBlc.push_back({pid, o});
                }
                for (auto& pr : toBlc)
                    if (Province* pp = m_provinces.getProvinceById(pr.first)) {
                        pp->countryId = Game::BLC_CID;
                        reindexProvinceOwner(pr.first, pr.second, Game::BLC_CID);
                        m_provinceArmies.erase(pr.first);
                        ++blocked;
                    }
                printf("[TRAIN]   unclaimed/blocked: vacated %d countr(ies) -> UNC, %d blocked tiles\n",
                       vacate, blocked);
            }
        }

        // ── 2c. OD_EXILE_SEED=k: k governments in exile from the first turn ──
        //
        // The exile brain learns only from exiles, and the shipped model rarely
        // finishes a country off: a 200-turn map can end with none. So for the
        // exile brain's own training, k countries per map are handed whole to
        // their largest neighbour before the first turn, with the shock a real
        // conquest leaves (occupation anger, the previous-owner record). Their
        // homelands are taken first, so each falls into exile on turn one with
        // its land occupied. Exile worlds with OD_EXILE_SEED only.
        if (m_exileWorld) {
            exileSnapshotHomes();
            const char* seedEnv = std::getenv("OD_EXILE_SEED");
            // Done on the first exile pass, not here: the adjacency it needs is
            // built once turns are running. See Game::exileSeedConquests.
            m_exileSeedPending = seedEnv ? std::max(0, atoi(seedEnv)) : 0;
            m_exileSeedRng = p.seed;
        }

        // ── 3. Self-play ──
        auto mapStart = std::chrono::steady_clock::now();
        int alive = 0;
        // Stagnation must be measured by STRATEGIC progress, not raw ownership.
        // Rebel provinces flip owner every turn (rebellion spawns, parent
        // reconquers), so the raw lookup always differs — that bug kept maps
        // running for thousands of turns and overtrained the model on one map.
        // Instead: the map is progressing while the biggest real country keeps
        // growing OR someone gets eliminated. Rebel churn does neither.
        // Window sized so a map fights a good long war (mid/late game, naval
        // invasions, research payoffs) — ~1500-3000 turns — before we call it
        // frozen and rotate. Too small (the old 300) rotated maps mid-conflict;
        // too large overfits the model to one geography.
        // MEASURED DIRECTLY NOW, SO THE WINDOW CAN BE SHORT.
        //
        // The old signal was a high-water mark -- biggest real country grew, or
        // somebody died -- which stops moving long before a war does: two
        // powers can trade the same provinces for a thousand turns and neither
        // ever exceeds its own record. That forced a 1500-turn window to avoid
        // rotating mid-conflict, and the cost was enormous. Measured over the
        // 8-hour run of 2026-08-06: 92 maps froze, each burning its full 1500
        // turns first, which is ~138,000 turns of dead compute -- roughly a
        // third of the run spent grinding worlds that had already resolved.
        //
        // Counting province transfers between REAL countries instead (rebel
        // churn excluded -- that was the original bug) says exactly what we
        // mean. A live war produces conquests constantly, so an active map
        // never trips this, and 400 turns with not one province changing hands
        // anywhere on the map is genuinely finished.
        // 400. Tried at 80 on 2026-09-04 (journal 35t) on the theory that the
        // frozen tail of a map teaches passivity; the paired test said no: the
        // same world from the same parent scored 58 / 43 / 0 at 80 and
        // 150 / 82 / 23 at 400 (N18 vs N20, journal 36e). Eighty turns
        // without a conquest is an ordinary mid-war lull, and cutting there
        // trains on 600 turns instead of 1,400 and ends on the lull. A test
        // that tells a lull from a freeze (no conquest AND no war in progress)
        // is the real refinement; until then, 400. OD_STAGNATION_TURNS
        // overrides for an A/B.
        const int STAGNATION_TURNS = [] {
            if (const char* e = std::getenv("OD_STAGNATION_TURNS")) {
                const int v = atoi(e);
                if (v >= 10 && v <= 5000) return v;
            }
            return 400;
        }();
        // ── A PINNED ANCHOR TARGET ──
        //
        // The anchor (OD_ANCHOR_K) pulls toward m_leagueTrunk/m_leaguePolicy.
        // Those are normally filled by loadLeagueOpponent() from the ODLG
        // checkpoints training writes as it goes -- so the anchor chases a
        // drifting copy of the current policy, which is why journal 274
        // measured it destroying the model at every weight tried.
        //
        // loadOpponentModel() fills the SAME nets from an ordinary model file,
        // and AISystem.cpp already calls it whenever s_opponentModelPath is
        // set. That assignment lives only in runAIEvaluation, so --vs-model
        // reaches a measurement and never reaches training. This hands the
        // same mechanism to --train-ai: OD_ANCHOR_MODEL=<path> anchors to that
        // file instead of to a moving checkpoint.
        if (const char* am = std::getenv("OD_ANCHOR_MODEL")) {
            if (am[0]) {
                AISystem::s_opponentModelPath = am;
                printf("[TRAIN] anchor target pinned to %s\n", am);
            }
        }

        // ── LET TRAINING MEET THE OPPONENT IT IS SCORED AGAINST ──
        //
        // Training is pure self-play: setRandomCountries() is called from
        // runAIEvaluation and NOWHERE else, so m_randomCids is empty for every
        // --train-ai run, isRandomCountry() is false for every country, and
        // m_scriptedThisCountry can never be set. Verified by counting, not by
        // reading: a training decision reports randomCohort 0 / scripted 0,
        // an evaluation decision reports 1 / 1.
        //
        // Two things follow. The policy is optimised against copies of itself
        // and then scored against a world of scripted opponents it has never
        // played. And the variant mix in AISystem.cpp -- SCRIPT_BLITZ, TECH,
        // DIPLO, NAVY, TURTLE, labelled TRAINING ONLY and written precisely
        // because "across an entire training run the policy faced exactly one
        // strategy" -- is gated on isRandomCountry() and has therefore never
        // executed in the path it was written for.
        //
        // OD_TRAIN_SCRIPTED_SHARE is the fraction of countries that play the
        // scripted rung while learning; 0 (default) leaves training exactly as
        // it was. Chosen deterministically from cid so a country keeps the same
        // brain for a whole map, matching how the variant mix hashes.
        {
            static const float scriptedShare = std::getenv("OD_TRAIN_SCRIPTED_SHARE")
                ? (float)atof(std::getenv("OD_TRAIN_SCRIPTED_SHARE")) : 0.0f;
            if (scriptedShare > 0.0f) {
                if (!m_ai) m_ai = new AISystem(this, m_dataDir + m_aiModelPath);
                std::unordered_map<int, int> startSize;
                for (int owner : m_provinceCountryLookup)
                    if (owner > 0 && owner < REBEL_CID_MIN) startSize[owner]++;
                std::unordered_set<int> scriptedCids;
                for (auto& [cid2, n] : startSize) {
                    const uint32_t h = (uint32_t)cid2 * 2246822519u;
                    if ((h % 100u) < (uint32_t)(scriptedShare * 100.0f))
                        scriptedCids.insert(cid2);
                }
                // Never script every country: with no learner there is no
                // gradient and the map is an expensive no-op.
                if (scriptedCids.size() >= startSize.size() && !startSize.empty())
                    scriptedCids.erase(scriptedCids.begin());
                m_ai->setRandomCountries(scriptedCids);
                AISystem::s_scriptedControl = true;
                printf("[TRAIN] scripted opposition: %d of %d countries "
                       "(OD_TRAIN_SCRIPTED_SHARE=%.2f)\n",
                       (int)scriptedCids.size(), (int)startSize.size(), scriptedShare);
            }
        }
        long long lastConquestCount = 0;
        resetRealConquests();
        int turnsSinceProgress = 0;
        double lastFrameSec = -1; // wall-clock of the last dashboard draw (this map)
        // ── OD_HIST_REWARD (Workstream H iter 2): reward matching the real course
        // of WW2 on the 1939 scenario. Captures start geography at t==0,
        // OR-accumulates the historical-war flags, and sets a per-country terminal
        // bonus at map end (below). Inert unless the env var is set AND this is 1939.
        static const bool histRewEnv = std::getenv("OD_HIST_REWARD") != nullptr;
        const bool histRew = histRewEnv && ship && std::string(ship->name) == "1939";
        std::vector<int> htStart;
        int htPOL=-1,htFRA=-1,htGBR=-1,htGER=-1,htSOV=-1,htUSA=-1,htJPN=-1;
        bool htGerSov=false, htUsaAxis=false;
        auto htWar = [&](const char* a,const char* b){
            auto it=m_relations.find(a); if(it==m_relations.end()) return false;
            auto jt=it->second.find(b); return jt!=it->second.end() && jt->second.war; };
        for (int t = 0; t < turnsPerMap; ++t) {
            if (WindowShouldClose()) { aborted = true; break; }
            if (histRew && t == 0) {
                htStart = m_provinceCountryLookup;
                htPOL=cidForIso("POL"); htFRA=cidForIso("FRA"); htGBR=cidForIso("GBR");
                htGER=cidForIso("GER"); htSOV=cidForIso("SOV");
                htUSA=cidForIso("USA"); htJPN=cidForIso("JPN");
            }
            processTurn();
            totalTurns++;
            if (histRew) {
                if (htWar("GER","SOV")||htWar("SOV","GER")) htGerSov=true;
                if (htWar("USA","GER")||htWar("GER","USA")||
                    htWar("USA","JPN")||htWar("JPN","USA")) htUsaAxis=true;
            }

            // Count REAL countries that actually hold land (conquered shells
            // stay in m_countries but own nothing), and the biggest one's size.
            std::unordered_map<int, int> realCount;
            int maxReal = 0;
            for (int owner : m_provinceCountryLookup)
                if (owner > 0 && owner < REBEL_CID_MIN) {
                    int n = ++realCount[owner];
                    if (n > maxReal) maxReal = n;
                }
            alive = (int)realCount.size();
            if (alive <= 1) {
                printf("[TRAIN] map %d decided after %d turns (1 country left)\n", m + 1, t + 1);
                // Settle the winner's outstanding decisions as a WIN before the
                // map rotates and the AISystem is destroyed with them still
                // open. Conquering the world was previously worth nothing to
                // the model.
                if (m_ai && !realCount.empty()) m_ai->noteVictory(realCount.begin()->first);
                break;
            }
            if (realConquests() != lastConquestCount) {
                lastConquestCount = realConquests();
                turnsSinceProgress = 0;
            } else if (++turnsSinceProgress >= STAGNATION_TURNS) {
                printf("[TRAIN] map %d strategically frozen after %d turns "
                       "(no province changed hands between real countries in "
                       "%d) — rotating\n", m + 1, t + 1, STAGNATION_TURNS);
                break;
            }

            // Checkpointing lives in AISystem::endTurn, on a wall clock. This
            // was a SECOND, independent turn-based schedule on top of it, so
            // the model was written nine times per hundred turns instead of
            // five — and the comment ("the model is tiny") stopped being true
            // when it grew to 12 MB. The per-map save below still runs, and the
            // destructor saves on exit, so nothing is lost by dropping it.

            double mapSecs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - mapStart).count() / 1000.0;
            // Throttle the dashboard to ~20 fps: once the simulation is fast,
            // drawing every turn would dominate the frame budget AND a slept /
            // powered-off display can stall the buffer swap. Training never
            // waits on the display — it just draws when a frame is due. We
            // still MUST poll events every turn (PollInputEvents) so the window
            // stays responsive and WindowShouldClose fires promptly.
            const double FRAME_INTERVAL = 0.05; // seconds
            bool drawFrame = (lastFrameSec < 0) || (mapSecs - lastFrameSec) >= FRAME_INTERVAL;
            // Input is checked on EVERY turn, not only on drawn frames.
            // IsKeyPressed reports "pressed since the last PollInputEvents", so
            // a toggle handled only on drawn frames silently swallows any press
            // that lands in one of the turns between them — which at 0.25 s a
            // turn is most of them.
            samplePerformance();
            updateResourcePanel();
            // Progress logging lives OUTSIDE the draw branch. It used to sit
            // after EndDrawing, so a turn that fell between two drawn frames
            // logged nothing -- and at 0.05 s a turn most of them do. Three
            // maps of a five-map validation reported neither progress nor
            // outcome purely because turn 3000 happened not to be drawn.
            if ((t + 1) % 100 == 0) {
                const auto& ts2 = m_ai ? m_ai->trainStats() : AISystem::TrainStats{};
                printf("[TRAIN] map %d turn %d/%d (%.4f s/turn, %d alive) "
                       "embarks=%lld landings=%lld home=%lld scrapped=%lld | "
                       "calls=%lld answered=%lld refused=%lld staging=%lld\n",
                       m + 1, t + 1, turnsPerMap, mapSecs / (t + 1), alive,
                       ts2.embarks, ts2.landings, ts2.unloadsHome, ts2.shipsScrapped,
                       ts2.callsIssued, ts2.callsAnswered, ts2.callsRefused,
                       ts2.stagingMoves);
            }
            // ── Pool sync ──
            // Save our own file, then pull part of the way toward the mean of
            // the peers. Doing it on a wall clock rather than a turn count
            // keeps every worker on roughly the same rhythm even though they
            // are on different maps at different speeds, and it is the same
            // reasoning the checkpoint interval uses.
            //
            // A THIRD of the way, not all of it: pulling fully to the mean each
            // time would erase whatever a worker had just learned between
            // syncs, which is the only thing it contributes.
            if (m_aiWorkerCount > 1 && m_ai) {
                const double nowSec = GetTime();
                if (nowSec - lastPeerSync >= PEER_SYNC_SECONDS) {
                    lastPeerSync = nowSec;
                    m_ai->saveModel();
                    std::vector<std::string> peers;
                    for (int w = 0; w < m_aiWorkerCount; ++w) {
                        if (w == m_aiWorkerId) continue;
                        peers.push_back(m_dataDir + TextFormat("ai/model.w%d.bin", w));
                    }
                    const int merged = m_ai->syncWithPeers(peers, 0.33f);
                    printf("[TRAIN] worker %d synced with %d/%zu peer(s)\n",
                           m_aiWorkerId, merged, peers.size());
                }
            }

            if (!drawFrame) { PollInputEvents(); continue; }
            lastFrameSec = mapSecs;
            refreshMiniMap();
            BeginDrawing();
            ClearBackground(BLACK);
            DrawText("AI SELF-PLAY TRAINING", 40, 30, 30, {255, 215, 0, 255});
            // Run clock (whole session) + per-map clock
            {
                long long rs = (long long)std::chrono::duration_cast<std::chrono::seconds>(
                                   std::chrono::steady_clock::now() - runStart).count();
                long long ms2 = (long long)mapSecs;
                DrawText(TextFormat("run %02lld:%02lld:%02lld   map %02lld:%02lld:%02lld",
                                    rs / 3600, (rs / 60) % 60, rs % 60,
                                    ms2 / 3600, (ms2 / 60) % 60, ms2 % 60),
                         m_screenW - 340, 36, 20, {255, 215, 0, 255});
            }
            // ── WHAT THE MODEL IS CURRENTLY WORTH ──
            //
            // Written by tools/od_bench.py (the pool re-runs it on a timer; see
            // BENCH_EVERY_SECONDS) into data/ai/bench_score.txt as one line:
            // "RATING SEATS SEEDS EPOCH TOTALSEATS". Read here, not computed,
            // because the estimate costs a minute of simulation and a training
            // window must not stop to take it.
            //
            // It exists because everything else on this screen is a statement
            // about the REWARD -- which went up all through a five-hour run
            // that cost seven points of land against a rusher. A number that
            // does not depend on what the model is being compared to is the
            // only thing on this HUD that can contradict the others.
            {
                static double lastPoll = -1e9;
                static std::string scoreLine;
                const double nowSec = GetTime();
                if (nowSec - lastPoll > 10.0) {
                    lastPoll = nowSec;
                    std::ifstream sf(m_dataDir + "ai/bench_score.txt");
                    std::string raw;
                    if (sf && std::getline(sf, raw)) {
                        int rating = 0, seats = 0, seeds = 0, totalSeats = 0;
                        long long epoch = 0;
                        if (sscanf(raw.c_str(), "%d %d %d %lld %d",
                                   &rating, &seats, &seeds, &epoch,
                                   &totalSeats) >= 4) {
                            // Age, not a timestamp: the question a HUD answers
                            // is whether this number still describes the model
                            // on disk, and "14m ago" says that at a glance.
                            const long long ageMin =
                                (long long)((time(nullptr) - epoch) / 60);
                            char age[32];
                            if (ageMin < 1)        snprintf(age, sizeof(age), "just now");
                            else if (ageMin < 60)  snprintf(age, sizeof(age), "%lldm ago", ageMin);
                            else                   snprintf(age, sizeof(age), "%lldh%02lldm ago",
                                                            ageMin / 60, ageMin % 60);
                            // A partial run is NOT the rating and must not
                            // read like one. --quick covers the two France
                            // seats, one of which is the rusher the model
                            // scores ~0 on, so it lands far below the full
                            // six-seat number for the same model (97 vs 120).
                            // Reporting bare "97" invites reading it as the
                            // AI's score; "2 of 6" is what stops that.
                            if (totalSeats > 0 && seats < totalSeats)
                                scoreLine = TextFormat(
                                    "OD BENCH ~%d   quick: %d of %d seats x %d seed%s   %s",
                                    rating, seats, totalSeats, seeds,
                                    seeds == 1 ? "" : "s", age);
                            else
                                scoreLine = TextFormat(
                                    "OD BENCH %d   %d seat%s x %d seed%s   %s",
                                    rating, seats, seats == 1 ? "" : "s",
                                    seeds, seeds == 1 ? "" : "s", age);
                        }
                    }
                }
                // One line ABOVE the footer, which already owns
                // m_screenH - 40. Drawing both at the same y superimposed them
                // into an unreadable smear -- the kind of thing that only shows
                // up in a screenshot, because neither draw call is wrong on its
                // own and nothing warns about two strings at one position.
                if (!scoreLine.empty())
                    DrawText(scoreLine.c_str(), 40, m_screenH - 64, 20,
                             {120, 220, 160, 255});
            }
            DrawText(TextFormat("Map %d%s [%s]   turn %d   %.2f s/turn   total %lld turns", m + 1,
                                infinite ? "" : TextFormat("/%d", numMaps), sc.name,
                                t + 1, mapSecs / (t + 1), totalTurns),
                     40, 72, 20, RAYWHITE);
            if (m_ai) {
                const auto& ts = m_ai->trainStats();
                DrawText(TextFormat("alive %d   wars %lld   ceasefire offers %lld   pacts %lld   research done %lld",
                                    alive, ts.warsDeclared, ts.ceasefiresOffered,
                                    ts.pactsProposed, ts.researchCompleted),
                         40, 100, 20, LIGHTGRAY);
                // Coalition readout: whether alliances have started to mean
                // anything, and whether anyone is using one to reach a front.
                DrawText(TextFormat("calls to arms %lld  answered %lld  refused %lld   staged into allied land %lld   ships scrapped %lld",
                                    ts.callsIssued, ts.callsAnswered, ts.callsRefused,
                                    ts.stagingMoves, ts.shipsScrapped),
                         40, 122, 18, {170, 200, 255, 230});
                // Domestic government: what kind of states self-play produces.
                DrawText(TextFormat("calming policies %lld   minorities conciliated %lld  repressed %lld   "
                                    "bankrupt turns %lld   austerity cuts %lld",
                                    ts.calmingPolicies, ts.minorityConciliations,
                                    ts.minorityRepressions, ts.bankruptTurns, ts.austerityCuts),
                         40, 142, 18, {230, 200, 170, 230});
                // Reward trends per module — the actual "is it learning" view:
                // rising lines mean the average country is doing better.
                static const char* RLBL[] = {"economy reward", "politics reward", "war reward", "navy reward"};
                static const Color RCOL[] = {{120, 220, 120, 255}, {120, 170, 255, 255},
                                             {255, 140, 120, 255}, {180, 160, 255, 255}};
                for (int mm = 0; mm < 4; ++mm)
                    drawSparkline(m_ai->rewardHistory()[mm],
                                  {40.0f + (mm % 2) * 215.0f, 170.0f + (mm / 2) * 62.0f, 205.0f, 56.0f},
                                  RCOL[mm], RLBL[mm]);
                int y = 306;
                for (const auto& line : m_ai->debugLines(14)) {
                    DrawText(line.c_str(), 40, y, 12, {180, 200, 180, 220});
                    y += 14;
                }
            }
            // Live world map (ownership only, sampled)
            float mapBottom = 72;
            if (miniTex.id) {
                float mw = (float)std::min(m_screenW - 520, 640);
                float mh = mw / 2;
                Rectangle dst = {(float)m_screenW - mw - 40, 72.0f, mw, mh};
                DrawTexturePro(miniTex, {0, 0, (float)MINI_W, (float)MINI_H}, dst, {0, 0}, 0, WHITE);
                DrawRectangleLinesEx(dst, 1, {255, 255, 255, 40});
                mapBottom = dst.y + dst.height;
            }
            // Model + hyperparameter panel
            if (m_ai) {
                int iy = (int)mapBottom + 14;
                int ix = m_screenW - (int)std::min(m_screenW - 520, 640) - 40;
                Color dim = {170, 180, 190, 220};
                DrawText("MODEL", ix, iy, 14, {255, 215, 0, 200}); iy += 20;
                DrawText(TextFormat("%lld parameters in 9 nets (%.1f MB on disk)",
                                    m_ai->paramCount(), m_ai->lastSaveBytes() / 1048576.0),
                         ix, iy, 14, dim); iy += 18;
                DrawText("policy 96-512-320-A x4   value 96-160-1 x4   diplo 96-256-160-2",
                         ix, iy, 14, dim); iy += 18;
                DrawText(TextFormat("%llu gradient updates lifetime   lr policy %.3f / value %.3f",
                                    m_ai->totalUpdates(), AISystem::LR_POLICY, AISystem::LR_VALUE),
                         ix, iy, 14, dim); iy += 18;
                float temp, eps;
                m_ai->samplingParams(temp, eps);
                DrawText(TextFormat("sampling: temperature %.2f, %.0f%% random (difficulty %d)",
                                    temp, eps * 100, m_config.aiDifficulty),
                         ix, iy, 14, dim); iy += 18;
                const float* rm = m_ai->rewardMeans();
                DrawText(TextFormat("reward means: econ %+.2f  pol %+.2f  war %+.2f  navy %+.2f",
                                    rm[0], rm[1], rm[2], rm[3]),
                         ix, iy, 14, dim);
            }
            DrawText("Close the window to stop — progress is saved.   F10 / Ctrl+L: resource limit", 40,
                     m_screenH - 40, 16, GRAY);
            drawResourcePanel();
            EndDrawing();

        }
        // Settle whatever is still open before the world (and the AISystem with
        // it) is torn down. A map that was WON already flushed through
        // noteVictory and cleared m_pending, so this is a no-op there; every
        // other exit from the loop — turn cap, stagnation, the window closing —
        // used to drop the last N_STEP turns of every country's decisions
        // unscored, and with them the only statement the run could make about
        // who finished the map ahead.
        if (m_ai) {
            if (histRew && !htStart.empty()) {
                int fraS=0,gbrS=0;
                for (int o : htStart) { if (o==htFRA) ++fraS; else if (o==htGBR) ++gbrS; }
                int fraGer=0,gbrHold=0;
                const size_t N=std::min(htStart.size(), m_provinceCountryLookup.size());
                for (size_t p=0;p<N;++p) {
                    const int so=htStart[p], no=m_provinceCountryLookup[p];
                    if (so==htFRA && no==htGER) ++fraGer;
                    if (so==htGBR && no==htGBR) ++gbrHold;
                }
                std::unordered_map<int,float> bonus;
                if (htGER>0) { float b=0; if (fraS>0 && fraGer>=0.50*fraS) b+=1.0f; if (htGerSov) b+=1.0f; if (b!=0) bonus[htGER]=b; }
                if (htUSA>0 && htUsaAxis) bonus[htUSA]=1.0f;
                if (htGBR>0 && gbrS>0 && gbrHold>=0.70*gbrS) bonus[htGBR]=1.0f;
                m_ai->setHistStandingBonus(std::move(bonus));
            } else {
                m_ai->setHistStandingBonus({});
            }
            m_ai->noteMapEnd();
        }
        m_aiTraining = false;
        // DOES THE ADVANTAGE DISCRIMINATE? See TrainStats::warAdvSum. Printed
        // per map because the AISystem is destroyed on rotation and these
        // counters go with it.
        if (m_ai) {
            const AISystem::TrainStats& T = m_ai->trainStats();
            static const char* WN[AISystem::WAR_ACTIONS] = {
                "hold", "recruit", "reinforce", "attack",
                "declare war", "artillery", "ceasefire", "stage"};
            // Behavioural cloning: does the policy agree with the teacher more
            // than it did? The rate is the whole evidence that cloning is
            // pulling rather than merely running -- see BC_DEFAULT_WEIGHT.
            if (T.bcSamples > 0)
                printf("[TRAIN] cloning: agreed with the script on %.1f%% of "
                       "%lld decisions\n",
                       100.0 * (double)T.bcAgreed / (double)T.bcSamples,
                       T.bcSamples);
            long long tot = 0;
            for (int i = 0; i < AISystem::WAR_ACTIONS; ++i) tot += T.warAdvN[i];
            if (tot > 0) {
                printf("[TRAIN] mean advantage credited per war action:\n");
                printf("[TRAIN]     %-11s %9s %9s %9s %9s %8s\n",
                       "action", "adv", "immediate", "bootstrap", "baseline", "n");
                for (int i = 0; i < AISystem::WAR_ACTIONS; ++i) {
                    const double k = T.warAdvN[i] ? (double)T.warAdvN[i] : 1.0;
                    printf("[TRAIN]     %-11s %+9.4f %+9.4f %+9.4f %+9.4f %8lld\n",
                           WN[i], T.warAdvSum[i] / k, T.warImmSum[i] / k,
                           T.warBootSum[i] / k, T.warBaseSum[i] / k, T.warAdvN[i]);
                }
            }
            // ── AND THE SAME QUESTION FOR DIPLOMACY ──
            //
            // See TrainStats::diploAdvSum. The column that matters is the gap
            // between yes and no WITHIN a kind: if it is near zero the head is
            // being asked to tell them apart from a signal that does not, and
            // capacity cannot help it.
            {
                long long dtot = 0;
                for (int k = 0; k < AISystem::OFFER_KINDS; ++k)
                    for (int a = 0; a < AISystem::DIPLO_ACTIONS; ++a)
                        dtot += T.diploAdvN[k][a];
                if (dtot > 0) {
                    printf("[TRAIN] mean advantage credited per diplomatic answer:\n");
                    printf("[TRAIN]     %-14s %9s %8s   %9s %8s   %9s\n",
                           "kind", "refuse", "n", "accept", "n", "yes-no");
                    for (int k = 0; k < AISystem::OFFER_KINDS; ++k) {
                        const long long n0 = T.diploAdvN[k][0], n1 = T.diploAdvN[k][1];
                        if (!n0 && !n1) continue;
                        const double a0 = n0 ? T.diploAdvSum[k][0] / (double)n0 : 0.0;
                        const double a1 = n1 ? T.diploAdvSum[k][1] / (double)n1 : 0.0;
                        printf("[TRAIN]     %-14s %+9.4f %8lld   %+9.4f %8lld   %+9.4f\n",
                               AISystem::offerKindName(k), a0, n0, a1, n1,
                               (n0 && n1) ? a1 - a0 : 0.0);
                    }
                }
            }
        }
        if (m_ai) m_ai->saveModel();
    }

    double mins = std::chrono::duration_cast<std::chrono::seconds>(
                      std::chrono::steady_clock::now() - runStart).count() / 60.0;
    printf("[TRAIN] %s: %lld turns in %.1f min. Model saved.\n",
           aborted ? "Stopped" : "Done", totalTurns, mins);
    if (miniTex.id) UnloadTexture(miniTex);
#ifdef __APPLE__
    if (sleepAssertion) IOPMAssertionRelease(sleepAssertion); // let the Mac sleep again
#endif
    applyFpsTarget(m_config.fpsTarget); // restore the user's frame pacing
    unloadGameData(); // final model save + teardown
    // The throwaway training map shouldn't linger in the custom-maps menu
    remove((m_dataDir + TextFormat("custom_maps/__ai_training_%d__.odmap", (int)getpid())).c_str());
}

// ─── Measuring the model ─────────────────────────────────
// `OpenDoctrines --eval-ai [maps] [turnsPerMap] [seed] [difficulty]`
//
// Training tells you the reward went up. It cannot tell you the AI got better,
// because the reward function is one of the things that keeps changing: every
// time a term is added or reweighted the sparklines are measuring a different
// quantity, and comparing yesterday's curve to today's is comparing two
// different questions. This plays the model instead and counts what it did.
//
// Three properties make the numbers comparable across model versions:
//
//   Fixed seeds.  The default seed is a constant, not the clock, so map N is
//                 the same world in every run. The turn resolver and the AI's
//                 own RNG are both deterministic, so the whole run is.
//   No learning.  The model is loaded read-only and never updated. What is
//                 measured is the file on disk, not a moving target — and a
//                 training session can keep running in another process without
//                 the two fighting over data/ai/model.bin.
//   No training-mode sampling.  Self-play deliberately injects exploration
//                 noise. A measurement that inherits it is measuring dice.
//                 Sampling here comes from the difficulty setting, the same way
//                 a real game samples it.
//
// Counters are reported per thousand country-turns, because every one of them
// scales with how many countries are alive; a raw total says more about the
// scenario's country count than about the model. The last line is machine
// readable on purpose: two runs of this are meant to be diffed.
bool Game::runAIEvaluation(int numMaps, int turnsPerMap, unsigned int baseSeed,
                           int difficulty, bool vsRandom,
                           const std::string& opponentModel, bool scenarios) {
#ifdef _WIN32
    // MSVC has no line buffering and takes _IOLBF with size 0 as an invalid
    // parameter: the CRT fails fast (0xC0000409) before a line is printed.
    setvbuf(stdout, nullptr, _IONBF, 0);
#else
    setvbuf(stdout, nullptr, _IOLBF, 0);
#endif

    // ── Who the control cohort is ──
    //
    // One split, two possible opponents. `split` is what every cohort-aware
    // branch below tests, and CONTROL is what they print, so a report can never
    // claim one opponent while the run used the other -- the failure mode that
    // makes a benchmark worse than having none.
    const bool vsOpponent = !opponentModel.empty();
    const bool vsScript = AISystem::s_scriptedControl;
    // A seat run is a split run: the seat is the model cohort, everything else
    // is the control. See m_benchSeatIso.
    const bool benchSeat = !m_benchSeatIso.empty();
    const bool split = vsRandom || vsOpponent || vsScript || benchSeat;
    const bool duel = AISystem::s_scriptDuel;
    const char* CONTROL = duel ? "AGGRESSOR"
                        : vsOpponent ? "OPPONENT" : vsScript ? "SCRIPT" : "RANDOM";
    const char* control = duel ? "aggressor"
                        : vsOpponent ? "opponent" : vsScript ? "script" : "random";
    AISystem::s_opponentModelPath = opponentModel;

    // Read-only before the first AISystem is constructed (that happens lazily
    // inside the first processTurn), so no path through this can write the
    // model — including the destructor's save on teardown.
    AISystem::lockReadOnlyModel();
    AISystem::s_evaluating = true;
    const bool savedLearning = m_config.aiLearning;
    const int savedDifficulty = m_config.aiDifficulty;
    m_config.aiLearning = false;
    m_config.aiDifficulty = std::clamp(difficulty, 0, 3);
    static const char* DIFF_NAMES[] = {"easy", "normal", "hard", "insane"};

    // Shared by the normal exit and the "there was nothing to measure" one, so
    // a run that gives up early still leaves the config, the frame cap and the
    // temporary map exactly as it found them.
    auto restore = [&]() {
        m_config.aiLearning = savedLearning;
        m_config.aiDifficulty = savedDifficulty;
        // Cleared with the rest: it is a static, and an AISystem built later in
        // this process for any other reason must not quietly acquire an
        // opponent left behind by a measurement run.
        AISystem::s_opponentModelPath.clear();
        applyFpsTarget(m_config.fpsTarget);
        unloadGameData();
        remove((m_dataDir + TextFormat("custom_maps/__ai_eval_%d__.odmap",
                                       (int)getpid())).c_str());
    };


    printf("[EVAL] %d map(s) x %d turn(s), seed %u, difficulty %s, worlds %s\n",
           numMaps, turnsPerMap, baseSeed, DIFF_NAMES[m_config.aiDifficulty],
           scenarios ? "SHIPPED SCENARIOS" : "generated");
    // OD_EVAL_MODEL points the evaluation at a specific file instead of the
    // shared data/ai/model.bin. PBT's fitness needs to rank each worker by how
    // it actually PLAYS, and it cannot do that by swapping the shared model
    // aside while three workers are mid-run. Read-only either way.
    if (const char* em = std::getenv("OD_EVAL_MODEL")) {
        // ── A NAMED MODEL THAT IS NOT THERE STOPS THE RUN ──
        //
        // This used to fall through silently to data/ai/model.bin, so a
        // mistyped path produced a full, ordinary-looking evaluation OF A
        // DIFFERENT MODEL. The printed line said which one, which is the only
        // reason it was survivable; nobody reads that line when the number at
        // the end looks reasonable. Whoever set this variable meant that file.
        if (em[0] && !FileExists(em)) {
            fprintf(stderr, "[EVAL] ERROR: OD_EVAL_MODEL=%s does not exist. "
                            "Refusing to evaluate a different model under its name.\n", em);
            restore();
            return false;
        }
        if (em[0]) {
            m_aiModelPath.clear();
            m_evalModelOverride = em;
            printf("[EVAL] Model: %s (OD_EVAL_MODEL, read-only)\n", em);
        }
    }
    if (m_evalModelOverride.empty())
        printf("[EVAL] Model: %sai/model.bin (read-only — training may keep running)\n",
               m_dataDir.c_str());
    if (vsOpponent)
        printf("[EVAL] Opponent: %s (the control cohort plays this, not dice)\n",
               opponentModel.c_str());
    if (duel)
        printf("[EVAL] SCRIPT DUEL: model cohort = TURTLE (never attacks), "
               "control cohort = AGGRESSOR. No network is consulted.\n");
    else if (vsScript)
        printf("[EVAL] Opponent: the scripted rung -- a competent hand-written "
               "player, not dice\n");

    applyFpsTarget(-1);
    auto runStart = std::chrono::steady_clock::now();
    std::mt19937 rng(baseSeed);

    // One row per map, aggregated at the end.
    struct MapResult {
        const char* scenario = "";
        int seed = 0, startCountries = 0, turns = 0;
        int aliveEnd = 0;
        double largestShare = 0;    // biggest country's share of owned land
        double concentration = 0;   // sum of squared shares: 1.0 = one owner
        const char* outcome = "cap";
        long long countryTurns = 0; // sum of alive counts over the map
        long long rebellions = 0;
        // Mean minority alignment across every real country at the end, and how
        // many of them ended up below the 40% mark where minority unrest starts
        // feeding rebellion chance. A model that governs well should hold this
        // up; one that only knows how to repress will drive it down and pay for
        // it in revolts a hundred turns later.
        double meanAlignEnd = 50.0;
        double disaffectedShare = 0.0;
        // Control-group comparison (--vs-random). Counts at the start, land and
        // survivors at the end.
        int trainedCount = 0, randomCount = 0;
        int trainedProvinces = 0, randomProvinces = 0;
        // The bench SEAT's own provinces at map end, whichever cohort it sits
        // in. The [BENCH] score used to read the MODEL cohort's share, which is
        // empty when the seat itself plays the script (OD_SEAT_SCRIPTED) -- so
        // "how good is the hand-written teacher" scored 0 on every seat.
        int seatProvinces = -1;
        // Provinces each cohort STARTED with, so the six flow counters can be
        // reconciled against the outcome instead of merely described.
        int trainedStartProv = 0, randomStartProv = 0;
        int trainedAlive = 0, randomAlive = 0;
        // Country-turns per cohort. Every behavioural counter has to be
        // normalised by the cohort that produced it, not by the map total:
        // once one side starts losing countries the two denominators diverge,
        // and dividing both by the same number would report the shrinking side
        // as busier per country than it is.
        long long trainedCountryTurns = 0, randomCountryTurns = 0;
        AISystem::TrainStats stats, rstats;
    };
    std::vector<MapResult> results;
    bool aborted = false;

    // Industry and ports the AI ADDED, summed over every map. Absolute
    // end-of-run counts cannot answer "does the AI build anything", because a
    // shipped scenario hands it a developed world and a generated map hands it
    // almost nothing; only the change over the run is comparable between them.
    long long bIndProv = 0, bLvls = 0, bSpec = 0, bPorts = 0;
    auto industrySnapshot = [&](long long& ip, long long& lv, long long& sp, long long& pt) {
        ip = lv = sp = 0;
        for (const auto& [pid, ind] : m_provinceIndustry) {
            (void)pid;
            if (ind.level > 0) { ip++; lv += ind.level; }
            if (!ind.specialization.empty()) sp++;
        }
        pt = (long long)m_provincePorts.size();
    };
    long long sIndProv = 0, sLvls = 0, sSpec = 0, sPorts = 0;
    // Beached hulls counted at load as well as at the end, because a map file
    // can ship one and that is not the movement code's fault. Only the rise
    // over a run indicts the resolver.
    long long beachedAtLoad = 0, hullsAtLoad = 0;
    auto beachedNow = [&]() {
        long long n = 0;
        for (const auto& s : m_ships)
            if (m_landSea.isLand((float)s.lon, (float)s.lat)) n++;
        return n;
    };

    // OD_EVAL_MAP=<file.odmap>: every map of the run is that one file. For a
    // benchmark that has to put Open Doctrines on the same world as another
    // game (Objective Judge Horizon converts one with Dragoman), where neither
    // a generated archetype nor a shipped scenario is the map being compared.
    const char* evalMap = std::getenv("OD_EVAL_MAP");
    if (evalMap && !*evalMap) evalMap = nullptr;
    std::string evalMapName = evalMap ? evalMap : "";
    evalMapName = evalMapName.substr(evalMapName.find_last_of("/\\") + 1);
    evalMapName = evalMapName.substr(0, evalMapName.rfind('.'));

    for (int m = 0; m < numMaps && !aborted; ++m) {
        // Which world this map is. Under --scenarios the run walks the shipped
        // list instead of the archetypes; the two are never mixed inside one
        // run, because a mean over "three generated and two historical" is a
        // number with no referent and every stored row would need a footnote.
        const ShippedMap* ship = scenarios ? &SHIPPED_MAPS[m % SHIPPED_COUNT] : nullptr;
        // A seat names its own world, so the benchmark does not have to play
        // five scenarios it is not scoring to reach the sixth.
        if (ship && !m_benchSeatMap.empty()) {
            const ShippedMap* want = nullptr;
            for (const auto& sm : SHIPPED_MAPS)
                if (m_benchSeatMap == sm.name) { want = &sm; break; }
            if (!want) {
                fprintf(stderr, "[BENCH] no shipped scenario named '%s'\n",
                        m_benchSeatMap.c_str());
                restore();
                return false;
            }
            ship = want;
        }
        const Scenario& sc = SCENARIOS[m % SCENARIO_COUNT];
        MapEditor::GeneratorParams p;
        p.seed = (int)(rng() & 0x7FFFFFFF);
        // SEED THE C PRNG, PER MAP, FROM THE MAP'S OWN SEED.
        //
        // Turn logic calls rand() directly -- combat damage rolls, rebellion
        // chances, breakaway naming. raylib's InitWindow calls
        // SetRandomSeed(time(NULL)), which on this build is srand(time(NULL)),
        // so that stream was seeded from the WALL CLOCK and every run of the
        // same seed played a different game.
        //
        // Measured before this line existed: two --eval-ai runs of seed 4242,
        // identical in every other respect, diverged on TURN 2 (province
        // ownership and treasury identical, army counts not -- combat rolls)
        // and finished 0.32x against 0.54x ADVANTAGE. That spread is larger
        // than most effects worth measuring, and it silently inflated every
        // interval and invalidated every cross-run comparison.
        //
        // Seeded from p.seed rather than once per process on purpose: map N
        // must play the same way whether it is the first map of the run or the
        // fourth, or --maps would change the result of every map after the
        // first.
        srand((unsigned int)p.seed);
        seedSimRng((unsigned int)p.seed);

        p.landCoverage = randRange(rng, sc.landMin, sc.landMax);
        p.numContinents = randRange(rng, sc.contMin, sc.contMax);
        p.jaggedness = randRange(rng, sc.jagMin, sc.jagMax);
        p.provinceDensity = randRange(rng, sc.densMin, sc.densMax);
        p.numCountries = randRange(rng, sc.countriesMin, sc.countriesMax);

        unloadGameData();
        std::string odmPath;
        if (evalMap) {
            odmPath = evalMap;
            if (!FileExists(odmPath.c_str())) {
                printf("[EVAL] map %d: %s not found, skipping\n", m + 1, odmPath.c_str());
                continue;
            }
        } else if (ship) {
            // Loaded, not generated -- but still seeded above, because the map
            // being fixed does not make the GAME deterministic: combat rolls,
            // rebellion chances and breakaway names all come from rand(), and
            // the whole reproducibility argument above applies unchanged.
            odmPath = m_dataDir + ship->file;
            if (!FileExists(odmPath.c_str())) {
                printf("[EVAL] map %d: %s not installed, skipping\n", m + 1,
                       odmPath.c_str());
                continue;
            }
        } else {
            // A distinct name from the trainer's, so an eval run and a training
            // run side by side cannot delete each other's scratch map even if
            // they somehow shared a pid.
            std::string mapName = TextFormat("__ai_eval_%d__", (int)getpid());
            MapEditor ed;
            ed.init(m_screenW, m_screenH, m_dataDir);
            odmPath = ed.generateAndExportHeadless(p, mapName.c_str());
            if (odmPath.empty()) {
                printf("[EVAL] map %d: generation failed, skipping\n", m + 1);
                continue;
            }
        }
        if (WindowShouldClose()) break;

        startLoading(odmPath);
        while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE)
            updateLoading();
        if (m_loadingFailed) {
            printf("[EVAL] map %d: load failed, skipping\n", m + 1);
            continue;
        }
        hideLoadingScreen();
        m_currentSavePath.clear();  // never write an .odsv
        m_playerCountryId = 0;      // spectator: every country is AI-driven
        // Random events in the bench. The New-World path engages these via
        // takeNewWorldFog; the eval loop loads a map directly and bypasses it,
        // so honour OD_EVENTS here (per map, so m_eventDefs/cooldowns reset).
        // Off unless OD_EVENTS is set, so the no-events bench is unchanged.
        m_events = false;
        if (const char* e = std::getenv("OD_EVENTS")) m_events = (*e && *e != '0');
        if (m_events) loadEventPacks();
        // Reuses the training loop's headless shortcuts (no political texture,
        // no label raster, no pixel bookkeeping). s_evaluating is what keeps
        // this from also inheriting the training exploration schedule.
        m_aiTraining = true;

        // OD_FOG: the headless eval's way into a fog world (journal 563 probe).
        // The interactive/new-world doors call takeNewWorldFog() and the save and
        // .odmap-save paths call fogBeginWorld()+recomputeFog(); this generated-
        // world eval path goes through NONE of them (LOAD_CREATE_SAVE is gated on
        // m_loadingShouldCreateSave, which eval leaves off), so fog was silently
        // impossible here. Honour OD_FOG and run the SAME one-time init the other
        // doors use; the per-turn recomputeFog() in the turn loop (Game_TurnLogic
        // :578) carries it from there. Gated on env => byte-identical when unset.
        // OD_EXILE: governments in exile, the same way. Unset => off.
        m_exiles.clear();
        m_provinceHomeOwner.clear();
        m_exileWorld = false;
        if (const char* e = std::getenv("OD_EXILE")) m_exileWorld = (*e && *e != '0');
        if (const char* e = std::getenv("OD_FOG")) {
            m_fogOfWar = (*e && *e != '0');
            if (m_fogOfWar) { fogBeginWorld(); recomputeFog(); }
        }

        MapResult r;
        r.scenario = evalMap ? evalMapName.c_str() : ship ? ship->name : sc.name;
        r.seed = p.seed;
        // COUNTED, not requested. numCountries is what the generator was asked
        // for; a shipped map was never asked anything, and every per-country
        // rate in the report divides by this. Counting the world that actually
        // loaded is right in both cases -- the generator does not always hit
        // its target either.
        {
            std::unordered_set<int> present;
            for (int owner : m_provinceCountryLookup)
                if (owner > 0 && owner < REBEL_CID_MIN) present.insert(owner);
            r.startCountries = (int)present.size();
        }
        industrySnapshot(sIndProv, sLvls, sSpec, sPorts);
        beachedAtLoad += beachedNow(); hullsAtLoad += (long long)m_ships.size();

        // ── Matched cohorts ──
        //
        // Alternating country ids would work only if id correlated with nothing;
        // it correlates with generation order, which correlates with position.
        // Ranking by starting size and alternating down the list gives both
        // cohorts the same spread of strong and weak starts, so a difference at
        // the end is a difference in play rather than in dealt hands. The seed
        // is fixed, so the split is identical in every run of this map.
        std::unordered_set<int> randomCids;
        if (benchSeat) {
            // ── ONE SEAT, EVERYTHING ELSE SCRIPTED ──
            //
            // The matched-cohort split below exists to make two halves of a
            // world comparable to each other. That is the wrong shape for an
            // absolute score: it measures the model AGAINST something, so the
            // number moves when the something does, and a whole lineage can
            // drift downhill while every reading says "improved" -- which is
            // exactly what happened over five hours on 2026-08-29.
            //
            // So: one country is played, every other country in the world plays
            // the scripted rung, and the rung never changes. The seat's final
            // share of the world is then a fixed ruler. The same seat can be
            // played by a person, which is the only way to know what the number
            // is supposed to be worth.
            int seatCid = -1;
            for (const auto& [ccid, c] : m_countries.getAll()) {
                if (c.isoA3 == m_benchSeatIso) { seatCid = ccid; break; }
            }
            if (seatCid < 0) {
                fprintf(stderr, "[BENCH] no country '%s' on this map; skipping\n",
                        m_benchSeatIso.c_str());
                continue;
            }
            // OD_SEAT_SCRIPTED: the SEAT plays the rung too. Then the bench
            // scores the hand-written player on its own scale -- the number
            // that says whether the script is a teacher worth cloning on a
            // given seat, or a student the model has already passed.
            static const bool seatScripted = std::getenv("OD_SEAT_SCRIPTED") != nullptr;
            for (int owner : m_provinceCountryLookup)
                if (owner > 0 && owner < REBEL_CID_MIN && (owner != seatCid || seatScripted))
                    randomCids.insert(owner);

            // ── A RUSHING NEIGHBOURHOOD, NOT A RUSHING WORLD ──
            //
            // Everyone who shares a land border with the seat attacks without
            // pause; everyone else plays the ordinary rung. The whole-world
            // version of this seat scored 13 out of 100 for every model tried,
            // which is not a hard seat, it is an unrankable one. See
            // AISystem::s_exploitCids.
            AISystem::s_exploitCids.clear();
            if (m_benchRushNeighbours != 0) {
                std::unordered_set<int> nbrCids;
                for (const auto& [pid, nbrs] : m_provinceNeighbors) {
                    if (pid < 0 || pid >= (int)m_provinceCountryLookup.size()) continue;
                    if (m_provinceCountryLookup[pid] != seatCid) continue;
                    for (int nb : nbrs) {
                        if (nb < 0 || nb >= (int)m_provinceCountryLookup.size()) continue;
                        const int owner = m_provinceCountryLookup[nb];
                        if (owner > 0 && owner < REBEL_CID_MIN && owner != seatCid)
                            nbrCids.insert(owner);
                    }
                }
                // HOW MANY of them, largest first. Every neighbour at once is
                // not a softer seat than a rushing world, it is a harder one --
                // measured, and the reason is that the seat is then the only
                // non-rusher any of them can see, so all of them converge on
                // it. In a world-wide rush the aggressors are busy with each
                // other. One aggressive neighbour is the seat that was wanted.
                std::vector<std::pair<int, int>> ranked;   // (provinces, cid)
                for (int nc : nbrCids) {
                    int n = 0;
                    for (int owner : m_provinceCountryLookup) if (owner == nc) ++n;
                    ranked.push_back({n, nc});
                }
                std::sort(ranked.rbegin(), ranked.rend());
                const size_t want = m_benchRushNeighbours < 0
                                  ? ranked.size()
                                  : (size_t)m_benchRushNeighbours;
                for (size_t k = 0; k < ranked.size() && k < want; ++k)
                    AISystem::s_exploitCids.insert(ranked[k].second);
                printf("[BENCH] rushing neighbours: %zu of %zu that border the seat\n",
                       AISystem::s_exploitCids.size(), nbrCids.size());
            }
            r.trainedCount = 1;
            r.randomCount = (int)randomCids.size();
            for (int owner : m_provinceCountryLookup) {
                if (owner <= 0 || owner >= REBEL_CID_MIN) continue;
                if (owner == seatCid) r.trainedStartProv++;
                else                  r.randomStartProv++;
            }
        } else if (split) {
            std::unordered_map<int, int> startSize;
            for (int owner : m_provinceCountryLookup)
                if (owner > 0 && owner < REBEL_CID_MIN) startSize[owner]++;
            std::vector<std::pair<int, int>> ranked; // (provinces, cid)
            ranked.reserve(startSize.size());
            for (auto& [cid2, n] : startSize) ranked.push_back({n, cid2});
            // Descending by size, cid as the tie-break so the order is total
            // and the split is reproducible.
            std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) {
                if (a.first != b.first) return a.first > b.first;
                return a.second < b.second;
            });
            for (size_t k = 1; k < ranked.size(); k += 2) randomCids.insert(ranked[k].second);
            r.trainedCount = (int)(ranked.size() - randomCids.size());
            r.randomCount = (int)randomCids.size();
            for (auto& [cid2, n] : startSize) {
                if (randomCids.count(cid2)) r.randomStartProv += n;
                else                        r.trainedStartProv += n;
            }
        }
        // processTurn builds the AISystem lazily on its first call, which is one
        // turn too late to tell it who is in the control group. Build it here
        // instead; the lazy path then finds it already present.
        if (!m_ai) m_ai = new AISystem(this, m_evalModelOverride.empty()
                                                 ? m_dataDir + m_aiModelPath
                                                 : m_evalModelOverride);
        // BEFORE A SINGLE TURN, and fatal rather than a warning.
        //
        // A model file that would not load leaves the control cohort picking at
        // random, and every line of the report below would then describe a run
        // against dice under an "OPPONENT" heading. Nothing downstream could
        // tell, and the number would be quoted for weeks. The constructor has
        // already said why on stderr.
        // RETURNS, rather than breaking to the summary. With no maps played the
        // aggregate below still prints a full report -- survival, concentration,
        // and an ADVANTAGE of exactly 1.00x, because zero over zero is defined
        // to 1.0 there. Every one of those numbers is a formatting artefact of
        // an empty result set, and 1.00x in particular reads as a perfectly
        // respectable dead heat.
        if (vsOpponent && !m_ai->opponentLoaded()) {
            fprintf(stderr, "[EVAL] no opponent to measure against; nothing was run.\n");
            restore();
            return false;
        }
        m_ai->setRandomCountries(randomCids);

        // provinces= is every province on the loaded map, owned or not: the map
        // size that Objective Judge Horizon divides turn speed by.
        printf("[EVAL] map %d/%d [%s] %s=%d countries=%d provinces=%d%s\n",
               m + 1, numMaps, r.scenario, ship ? "rollseed" : "seed",
               p.seed, r.startCountries, (int)m_provinces.getAllProvinces().size(),
               split ? TextFormat("  (%d model vs %d %s)", r.trainedCount,
                                  r.randomCount, control) : "");

        const int STAGNATION_TURNS = 1500;
        int bestTerritory = 0, fewestAlive = 1 << 30, turnsSinceProgress = 0;
        auto mapStart = std::chrono::steady_clock::now();

        // OD_OJH=1 prints the Objective Judge Horizon protocol: every turn's own time, so a
        // benchmark gets the median, spread and late-game pace instead of 250-turn averages.
        const bool ojhLines = std::getenv("OD_OJH") != nullptr;
        if (ojhLines) {
            printf("OJH players %d\nOJH regions %d provinces\nOJH ready\n", r.startCountries,
                   (int)m_provinces.getAllProvinces().size());
            fflush(stdout);
        }

        // ── WHERE DOES A REBELLION LAND? OD_REBLOC=1 (journal 465) ──
        //
        // Aiming the pacification budget is worth +121 rating (journal 462) while
        // producing MORE rebellions per province-turn (463) and costing nothing at all
        // (464: pAlloc identical over eight paired seeds). The one story left is that
        // the extra rebellions land on ground that does not matter.
        //
        // Observed by FLIP rather than at the roll in Game_TurnLogic.cpp, which is
        // another session's file. A rebellion is a province passing from a real country
        // to a CID at or above REBEL_CID_MIN, and this loop already holds ownership
        // before and after the turn. The total is cross-checked against
        // m_rebellionsThisTurnByCid below: if the two disagree the detector is wrong.
        //
        // The bucket that CAN be compared across arms is recent conquest. District
        // membership cannot -- the aiming-off arm has no districts -- so it is recorded
        // as a within-arm descriptive only.
        static const bool rebloc = std::getenv("OD_REBLOC") != nullptr;
        static const int  kReclocWindow = std::getenv("OD_REBLOC_WINDOW")
                                        ? atoi(std::getenv("OD_REBLOC_WINDOW")) : 20;
        std::vector<int> reblocPrev;
        std::unordered_map<int, float> reblocFactor;
        // OUR OWN recency record, and it has to be ours.
        //
        // m_provinceConquestTurn cannot answer this. It is WRITTEN by the ownership
        // change at Game_TurnLogic.cpp:689 -- and a rebellion flip is an ownership
        // change, so a rebelling province stamps itself as freshly conquered and the
        // statistic reads 100% by construction. It is also erased three turns after
        // conquest (line 8237), so no window wider than 3 was ever expressible.
        // Measured both of those the hard way: the first build of this instrument
        // reported 100.0% and the cross-check below is what sent me to read the site.
        std::unordered_map<int, int> reblocLastChange;

        // ── OD_HIST_SCORE (Workstream H, iter 1): does emergent play track real
        // history? Read-only, inert unless the env var is set AND this is a
        // shipped historical scenario with a checkpoint table. Scores coarse,
        // state-representable WW2 checkpoints against the scenario's OWN
        // start-state -- each power's starting provinces are the reference
        // geography, so no external map knowledge is baked in. The AI is not
        // scripted to meet them; we measure whether emergent play does.
        static const bool histScore = std::getenv("OD_HIST_SCORE") != nullptr;
        const bool histActive = histScore && ship && std::string(ship->name) == "1939";
        std::vector<int> histStart;                 // province -> start-owner cid
        int hPOL=-1,hFRA=-1,hGBR=-1,hGER=-1,hSOV=-1,hUSA=-1,hJPN=-1;
        int hPolStart=0,hFraStart=0,hGbrStart=0,hGerStart=0;
        int hGerPeak=0,hGerEnd=0;
        int cpPolFall=-1,cpPolAxis=-1,cpFraGer=-1,cpGerSov=-1,cpUsaAxis=-1;
        // Reachability probe: are the 0/6 gaps policy-reachable or mechanism-blocked?
        std::vector<std::pair<std::string,std::string>> histNaps; // start NAP pairs (deduped)
        auto histWar = [&](const char* a,const char* b){
            auto it=m_relations.find(a); if(it==m_relations.end()) return false;
            auto jt=it->second.find(b); return jt!=it->second.end() && jt->second.war; };

        for (int t = 0; t < turnsPerMap; ++t) {
            if (WindowShouldClose()) { aborted = true; break; }
            const auto turnStart = std::chrono::steady_clock::now();
            // ── WHERE DOES LOST GROUND GO? OD_LOSTTO=1 (journal 478) ──
            //
            // OD_WARLIFE reports a NET change per side and says so: it cannot tell
            // "France lost 47 provinces" from "Argentina took 47 provinces". This
            // classifies the RECEIVER of every province that leaves the seat, so the
            // locked-war-slot story (pinned by a minor power while eaten elsewhere) can
            // be separated from the simpler one (losing the war it is actually in).
            //
            // The enemy set is captured BEFORE the turn: a war that ends on the same
            // turn as a conquest would otherwise make the conqueror look like a
            // non-belligerent.
            static const bool lostTo = std::getenv("OD_LOSTTO") != nullptr;
            std::vector<int> lostPrev;
            std::set<int> lostFoes;
            int lostSeat = -1;
            if (lostTo && !m_benchSeatIso.empty()) {
                lostSeat = cidForIso(m_benchSeatIso);
                if (lostSeat > 0) {
                    lostPrev = m_provinceCountryLookup;
                    for (const auto& [iso, inner] : m_relations) {
                        const int a2 = cidForIso(iso);
                        if (a2 != lostSeat) continue;
                        for (const auto& [iso2, rel] : inner)
                            if (rel.war) { const int b2 = cidForIso(iso2); if (b2 > 0) lostFoes.insert(b2); }
                    }
                }
            }
            if (rebloc) {
                reblocPrev = m_provinceCountryLookup;
                reblocFactor.clear();
                // pacificationFactor() is O(provinces) per CALL because it counts the
                // country's holdings, so computing it per province would be quadratic.
                // Same arithmetic, once per district.
                std::unordered_map<int, long long> rbHeld;
                for (int o : m_provinceCountryLookup) if (o > 0) ++rbHeld[o];
                for (const auto& [rbCid, rbDs] : m_districts) {
                    if (rbDs.empty()) continue;
                    auto hIt = rbHeld.find(rbCid);
                    if (hIt == rbHeld.end() || hIt->second <= 0) continue;
                    int rbShareTotal = 0;
                    for (const auto& x : rbDs) rbShareTotal += std::max(0, x.sharePct);
                    if (rbShareTotal <= 0) continue;
                    for (const auto& d : rbDs) {
                        if (d.provinces.empty()) continue;
                        const double bs = (double)std::max(0, d.sharePct) / (double)rbShareTotal;
                        const double gs = (double)d.provinces.size() / (double)hIt->second;
                        if (gs <= 0.0) continue;
                        const float f = (float)std::min(6.0, bs / gs);
                        for (int pid : d.provinces) reblocFactor[pid] = f;
                    }
                }
            }
            if (histActive && t == 0) {
                histStart = m_provinceCountryLookup;
                hPOL=cidForIso("POL"); hFRA=cidForIso("FRA"); hGBR=cidForIso("GBR");
                hGER=cidForIso("GER"); hSOV=cidForIso("SOV");
                hUSA=cidForIso("USA"); hJPN=cidForIso("JPN");
                for (int o : histStart) {
                    if (o==hPOL) ++hPolStart; else if (o==hFRA) ++hFraStart;
                    else if (o==hGBR) ++hGbrStart; else if (o==hGER) ++hGerStart;
                }
                hGerPeak=hGerStart;
                for (const auto& [iso,inner] : m_relations)
                    for (const auto& [iso2,rel] : inner)
                        if (rel.nonAggression && iso < iso2) histNaps.push_back({iso,iso2});
            }
            processTurn();
            if (t == 0 && OD_ENV("OD_POP_AUDIT")) auditMonumentMoves();
            if (histActive && !histStart.empty()) {
                int polLost=0,polAxis=0,fraGer=0,gerNow=0;
                const size_t hN=std::min(histStart.size(), m_provinceCountryLookup.size());
                for (size_t p=0;p<hN;++p) {
                    const int so=histStart[p], no=m_provinceCountryLookup[p];
                    if (so==hPOL){ if(no!=hPOL) ++polLost; if(no==hGER||no==hSOV) ++polAxis; }
                    else if (so==hFRA){ if(no==hGER) ++fraGer; }
                    if (no==hGER) ++gerNow;
                }
                if (gerNow>hGerPeak) hGerPeak=gerNow;
                hGerEnd=gerNow;
                const int tn=t+1;
                if (cpPolFall<0 && hPolStart>0 && polLost>=0.70*hPolStart) cpPolFall=tn;
                if (cpPolAxis<0 && hPolStart>0 && polAxis>=0.50*hPolStart) cpPolAxis=tn;
                if (cpFraGer<0 && hFraStart>0 && fraGer>=0.50*hFraStart) cpFraGer=tn;
                if (cpGerSov<0 && (histWar("GER","SOV")||histWar("SOV","GER"))) cpGerSov=tn;
                if (cpUsaAxis<0 && (histWar("USA","GER")||histWar("GER","USA")||
                                    histWar("USA","JPN")||histWar("JPN","USA"))) cpUsaAxis=tn;
            }
            if (lostTo && lostSeat > 0 && !lostPrev.empty()) {
                const size_t n2 = std::min(lostPrev.size(), m_provinceCountryLookup.size());
                for (size_t pid = 0; pid < n2; ++pid) {
                    if (lostPrev[pid] != lostSeat) continue;
                    const int after = m_provinceCountryLookup[pid];
                    if (after == lostSeat) continue;
                    ++g_lostTotal;
                    if (after >= REBEL_CID_MIN)            ++g_lostRebel;
                    else if (lostFoes.count(after))        ++g_lostFoe;
                    else                                   ++g_lostNeither;
                    if (t + 1 <= 400)
                        fprintf(stderr, "[LOSTTO] turn %d province %zu -> cid %d (%s)\n",
                                t + 1, pid, after,
                                after >= REBEL_CID_MIN ? "rebel"
                                : lostFoes.count(after) ? "war opponent" : "NEITHER");
                }
            }
            if (rebloc) {
                const size_t rbN = std::min(reblocPrev.size(), m_provinceCountryLookup.size());
                for (size_t pid = 0; pid < rbN; ++pid) {
                    const int before = reblocPrev[pid];
                    const int after  = m_provinceCountryLookup[pid];
                    if (before <= 0 || before >= REBEL_CID_MIN) continue;
                    if (after < REBEL_CID_MIN) continue;
                    ++g_reblocTotal;
                    auto lc = reblocLastChange.find((int)pid);
                    if (lc != reblocLastChange.end()
                        && (m_turnNumber - lc->second) <= kReclocWindow) ++g_reblocRecent;
                    else if (lc == reblocLastChange.end())                ++g_reblocNeverMoved;
                    auto fIt = reblocFactor.find((int)pid);
                    if (fIt == reblocFactor.end())   ++g_reblocNoDist;
                    else if (fIt->second > 1.0f)     ++g_reblocFavoured;
                    else                             ++g_reblocStarved;
                }
                // AFTER the accounting, so a flip is never its own evidence of
                // recency -- the mistake m_provinceConquestTurn makes.
                for (size_t pid = 0; pid < rbN; ++pid)
                    if (reblocPrev[pid] != m_provinceCountryLookup[pid])
                        reblocLastChange[(int)pid] = m_turnNumber;
            }
            if (ojhLines) {
                printf("OJH turn %d %.6f\n", t + 1,
                       std::chrono::duration<double>(std::chrono::steady_clock::now() - turnStart).count());
                fflush(stdout);
            }
            r.turns = t + 1;

            for (auto& [cid, n] : m_rebellionsThisTurnByCid)
                if (cid > 0) r.rebellions += n;

            std::unordered_map<int, int> realCount;
            int maxReal = 0, ownedProvs = 0;
            for (int owner : m_provinceCountryLookup)
                if (owner > 0 && owner < REBEL_CID_MIN) {
                    int n = ++realCount[owner];
                    if (n > maxReal) maxReal = n;
                    ownedProvs++;
                }
            const int alive = (int)realCount.size();
            r.aliveEnd = alive;
            r.countryTurns += alive;
            if (split)
                for (auto& [cid2, n2] : realCount) {
                    if (randomCids.count(cid2)) r.randomCountryTurns++;
                    else                        r.trainedCountryTurns++;
                }
            if (ownedProvs > 0) {
                r.largestShare = (double)maxReal / ownedProvs;
                double h = 0;
                for (auto& [cid, n] : realCount) {
                    const double s = (double)n / ownedProvs;
                    h += s * s;
                }
                r.concentration = h;
            }

            if (alive <= 1) { r.outcome = "decided"; break; }
            if (maxReal > bestTerritory || alive < fewestAlive) {
                bestTerritory = std::max(bestTerritory, maxReal);
                fewestAlive = std::min(fewestAlive, alive);
                turnsSinceProgress = 0;
            } else if (++turnsSinceProgress >= STAGNATION_TURNS) {
                r.outcome = "frozen";
                break;
            }

            PollInputEvents();  // or the compositor decides the process hung
            if ((t + 1) % 250 == 0) {
                double secs = std::chrono::duration<double>(
                                  std::chrono::steady_clock::now() - mapStart).count();
                printf("[EVAL]   turn %d/%d  %d alive  largest %.1f%%  (%.3f s/turn)\n",
                       t + 1, turnsPerMap, alive, r.largestShare * 100, secs / (t + 1));
            }
        }

        if (histActive && !histStart.empty()) {
            int gbrHold=0; const size_t hN2=std::min(histStart.size(), m_provinceCountryLookup.size());
            for (size_t p=0;p<hN2;++p) if (histStart[p]==hGBR && m_provinceCountryLookup[p]==hGBR) ++gbrHold;
            const bool ukSurvive  = hGbrStart>0 && gbrHold>=0.70*hGbrStart;
            const bool gerCollapse = hGerStart>0 && hGerPeak>=1.5*hGerStart && hGerEnd<=1.1*hGerStart;
            const int score = (cpPolFall>=0)+(cpPolAxis>=0)+(cpFraGer>=0)+(cpGerSov>=0)
                            +(cpUsaAxis>=0)+(ukSurvive?1:0)+(gerCollapse?1:0);
            printf("[HIST] scenario=1939 turns=%d cids POL=%d FRA=%d GBR=%d GER=%d SOV=%d USA=%d JPN=%d\n",
                   r.turns,hPOL,hFRA,hGBR,hGER,hSOV,hUSA,hJPN);
            printf("[HIST] ger start=%d peak=%d end=%d | poland_falls=%d poland_to_axis=%d "
                   "france_to_ger=%d ger_sov_war=%d usa_vs_axis=%d uk_survives=%s ger_collapse=%s | SCORE %d/7\n",
                   hGerStart,hGerPeak,hGerEnd,cpPolFall,cpPolAxis,cpFraGer,cpGerSov,cpUsaAxis,
                   ukSurvive?"Y":"N",gerCollapse?"Y":"N",score);
            // Reachability: is NAP-breaking / US entry in the AI's repertoire at all?
            int napsBroken=0; for (const auto& np : histNaps) if (histWar(np.first.c_str(),np.second.c_str())||histWar(np.second.c_str(),np.first.c_str())) ++napsBroken;
            int usaWars=0; { auto it=m_relations.find("USA"); if(it!=m_relations.end()) for(const auto& [o,rel]:it->second) if(rel.war) ++usaWars; }
            const char* gerSovEnd = histWar("GER","SOV")||histWar("SOV","GER") ? "war"
                                  : (histWar("GER","SOV")==false && [&]{auto it=m_relations.find("GER"); if(it==m_relations.end())return false; auto jt=it->second.find("SOV"); return jt!=it->second.end()&&jt->second.nonAggression;}()) ? "nap" : "none";
            printf("[HIST] reach: start_naps=%zu naps_broken=%d usa_wars_end=%d ger_sov_end=%s\n",
                   histNaps.size(), napsBroken, usaWars, gerSovEnd);
        }

        if (m_ai) { r.stats = m_ai->trainStats(); r.rstats = m_ai->randomStats(); }

        // Where the two cohorts finished.
        if (split) {
            std::unordered_map<int, int> held;
            for (int owner : m_provinceCountryLookup)
                if (owner > 0 && owner < REBEL_CID_MIN) held[owner]++;
            for (auto& [cid2, n] : held) {
                if (randomCids.count(cid2)) { r.randomProvinces += n; r.randomAlive++; }
                else                        { r.trainedProvinces += n; r.trainedAlive++; }
            }
            if (!m_benchSeatIso.empty()) {
                for (const auto& [ccid, c] : m_countries.getAll())
                    if (c.isoA3 == m_benchSeatIso) {
                        auto it = held.find(ccid);
                        r.seatProvinces = it != held.end() ? it->second : 0;
                        break;
                    }
            }
        }

        // Minority standing at the end of the map, measured once rather than
        // sampled per turn: it is a slow-moving quantity and the walk is over
        // every province that has minorities.
        {
            std::unordered_map<int, std::unordered_set<std::string>> byCountry;
            for (auto& [pid, groups] : m_provinceMinorities) {
                if (pid < 0 || pid >= (int)m_provinceCountryLookup.size()) continue;
                const int owner = m_provinceCountryLookup[pid];
                if (owner <= 0 || owner >= REBEL_CID_MIN) continue;
                for (auto& mg : groups) byCountry[owner].insert(mg.name);
            }
            double sum = 0; long long n = 0, disaffected = 0;
            for (auto& [cid, names] : byCountry)
                for (const std::string& name : names) {
                    const float a = getMinorityAlignment(cid, name);
                    sum += a; ++n;
                    if (a < 40.0f) ++disaffected;
                }
            if (n > 0) {
                r.meanAlignEnd = sum / n;
                r.disaffectedShare = (double)disaffected / n;
            }
        }
        m_aiTraining = false;

        const double kct = r.countryTurns > 0 ? r.countryTurns / 1000.0 : 1.0;
        printf("[EVAL]   %s after %d turns | alive %d/%d | largest %.1f%% | concentration %.3f\n",
               r.outcome, r.turns, r.aliveEnd, r.startCountries,
               r.largestShare * 100, r.concentration);
        printf("[EVAL]   per 1k country-turns: wars %.2f  ceasefires %.2f  pacts %.2f  "
               "rebellions %.2f  research %.2f\n",
               r.stats.warsDeclared / kct, r.stats.ceasefiresOffered / kct,
               r.stats.pactsProposed / kct, r.rebellions / kct,
               r.stats.researchCompleted / kct);
        printf("[EVAL]   calls %lld answered %lld refused %lld (%.0f%% refused)  staged %lld\n",
               r.stats.callsIssued, r.stats.callsAnswered, r.stats.callsRefused,
               r.stats.callsIssued ? 100.0 * r.stats.callsRefused / r.stats.callsIssued : 0.0,
               r.stats.stagingMoves);
        printf("[EVAL]   embarks %lld landings %lld (%.0f%% reached a hostile shore)  "
               "home %lld  scrapped %lld\n",
               r.stats.embarks, r.stats.landings,
               r.stats.embarks ? 100.0 * r.stats.landings / r.stats.embarks : 0.0,
               r.stats.unloadsHome, r.stats.shipsScrapped);
        printf("[EVAL]   minorities: mean alignment %.0f%%, %.0f%% disaffected | "
               "conciliated %lld  repressed %lld  calming policies %lld\n",
               r.meanAlignEnd, r.disaffectedShare * 100,
               r.stats.minorityConciliations, r.stats.minorityRepressions,
               r.stats.calmingPolicies);
        printf("[EVAL]   solvency: %.1f%% of country-turns bankrupt, %.2f austerity cuts per 1k\n",
               r.countryTurns ? 100.0 * r.stats.bankruptTurns / r.countryTurns : 0.0,
               r.stats.austerityCuts / kct);

        // ── WHAT THE GROUND WOULD CARRY, AGAINST WHAT WAS BUILT ──
        //
        // One line per surviving country, end of run. Industry is now capped by
        // what a province physically is (see industryCapacity() in
        // BuildCosts.h), and the two numbers that rule can go wrong in are how
        // much of the available capacity the economy actually took up, and how
        // many provinces sit ABOVE their capacity because they were built
        // before the rule existed and are grandfathered.
        //
        // `overcap` is not an error count. A grandfathered province is legal;
        // this exists so that population is visible rather than discovered
        // later as a mystery. It should be small and stable -- across the four
        // shipped maps the rule disagrees with the map author on eleven
        // provinces in total.
        //
        // The prefix is parsed by tools/od_bench.py and is fixed: do not
        // reformat this line without saying so.
        // How much of the world could be released, and why not. Temporary
        // instrument for Phase 5 calibration.
        reportReleaseProbe();

        // Did the frontage ever bind? See Game::m_assaultsWidthBound.
        printf("[WIDTH] assaults=%lld bound=%lld (%.1f%%) contested=%lld repulsed=%lld\n",
               m_assaultsTotal, m_assaultsWidthBound,
               m_assaultsTotal ? 100.0 * (double)m_assaultsWidthBound / (double)m_assaultsTotal : 0.0,
               m_assaultsContested, m_assaultsRepulsed);
        // Item 167 / journal 520: the AND. `bound` above is an OR and so cannot
        // answer "did size stop mattering for BOTH sides at once", which is the
        // only regime where journal 480's algebra bites.
        {
            const double tot = m_assaultsTotal ? (double)m_assaultsTotal : 1.0;
            const double both = m_assaultsWidthBoundBoth ? (double)m_assaultsWidthBoundBoth : 1.0;
            printf("[WIDTH2] BOTH sides bound=%lld (%.2f%% of assaults); of those: fortified=%lld (%.1f%%) "
                   "fort5=%lld (%.1f%%) atkAtDepthCap=%lld (%.1f%%) UNWINNABLE(both+cap+fort5)=%lld (%.3f%% of assaults)\n",
                   m_assaultsWidthBoundBoth, 100.0 * (double)m_assaultsWidthBoundBoth / tot,
                   m_assaultsBothFortified, 100.0 * (double)m_assaultsBothFortified / both,
                   m_assaultsBothFort5, 100.0 * (double)m_assaultsBothFort5 / both,
                   m_assaultsBothAtDepthCap, 100.0 * (double)m_assaultsBothAtDepthCap / both,
                   m_assaultsUnwinnable, 100.0 * (double)m_assaultsUnwinnable / tot);
            printf("[WIDTH2] fort level of the both-bound fights:");
            for (int i = 0; i <= 5; ++i) printf(" L%d=%lld", i, m_assaultsBothByFort[i]);
            printf("\n");
            // Item 212: the same question asked of one war, beside its own baseline.
            if (m_pairAssaults > 0) {
                const double pa = (double)m_pairAssaults;
                printf("[WIDTH3] PAIR assaults=%lld  OR-bound=%lld (%.2f%%)  BOTH-bound=%lld (%.2f%%)  "
                       "of both: fortified=%lld atDepthCap=%lld   contested=%lld repulsed=%lld (%.1f%% of contested)\n",
                       m_pairAssaults, m_pairBoundOr, 100.0 * (double)m_pairBoundOr / pa,
                       m_pairBoundBoth, 100.0 * (double)m_pairBoundBoth / pa,
                       m_pairFortified, m_pairAtDepthCap, m_pairContested, m_pairRepulsed,
                       m_pairContested ? 100.0 * (double)m_pairRepulsed / (double)m_pairContested : 0.0);
                printf("[WIDTH3] mean attacker supply: PAIR %.4f over %lld   WORLD %.4f over %lld\n",
                       m_pairSupplyN ? m_pairSupplySum / (double)m_pairSupplyN : 0.0, m_pairSupplyN,
                       m_worldSupplyN ? m_worldSupplySum / (double)m_worldSupplyN : 0.0, m_worldSupplyN);
            }
        }
        // Did supply ever bite, and did anybody actually get cut off? See
        // Game::m_supplyChecks -- a rule that never reaches a penalty is
        // indistinguishable from no rule, and the aggregate cannot tell.
        // Did battles happen, and how did they end? Same reasoning as the two
        // lines below it: a rule that never fires cannot be told from no rule.
        {
            long long tot = 0;
            for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t) tot += m_recruitedByType[t];
            printf("[RECRUITS] %lld raised:", tot);
            for (int t = 0; t < (int)TROOP_TYPE_COUNT; ++t)
                printf(" %s=%lld (%.0f%%)", TROOP_TYPES[t].id, m_recruitedByType[t],
                       tot ? 100.0 * (double)m_recruitedByType[t] / (double)tot : 0.0);
            printf("\n");
        }
        printf("[PACTS] %lld country-turn(s) had an ally or guarantor who could have been called\n",
               m_callableFriendTurns);
        printf("[BATTLES] started=%lld rounds=%lld won=%lld lost=%lld withdrawn=%lld reinforced=%lld\n",
               m_battlesStarted, m_battleRounds, m_battlesWon, m_battlesLost,
               m_battlesWithdrawn, m_battlesReinforced);
        {
            // Who can raise what by the end: a kind the AI never researched is
            // a kind it cannot choose, whatever chooseTroopType thinks of it.
            int unlocked[TROOP_TYPE_COUNT] = {}, alive = 0;
            for (const auto& [cid, c] : m_countries.getAll()) {
                if (cid <= 0 || cid >= UNC_CID || provincesOf(cid).empty()) continue;
                ++alive;
                for (TroopType t : unlockedTroopTypes(cid)) ++unlocked[(int)t];
            }
            printf("[KINDS UNLOCKED] of %d countries:", alive);
            for (int t = 1; t < (int)TROOP_TYPE_COUNT; ++t) printf(" %s=%d", TROOP_TYPES[t].id, unlocked[t]);
            printf("\n");
        }
        printf("[KIND RULES] programme levies=%lld armour held back=%lld gathered=%lld spearheads=%lld exploitations=%lld of %lld captures with armour; weighings changed by home guard=%lld breakthrough=%lld air supply=%lld\n",
               m_armourProgrammeLevies, m_armourHeldBack, m_armourGathers, m_armourSpearheads, m_exploitations, m_exploitChances, m_ruleHomeGuard, m_ruleBreakthrough, m_ruleAirSupply);
        // Item 213 / journal 522: the width census for the STANDING-BATTLE
        // population, which resolveAssault's counters never saw.
        if (m_battleRounds > 0) {
            const double br = (double)m_battleRounds;
            const double bb = m_battleBoundBoth ? (double)m_battleBoundBoth : 1.0;
            printf("[WIDTH4] battle rounds=%lld  OR-bound=%lld (%.2f%%)  BOTH-bound=%lld (%.2f%%)  "
                   "of both: fortified=%lld (%.1f%%) fort5=%lld (%.1f%%) atDepthCap=%lld (%.1f%%)  "
                   "UNWINNABLE=%lld (%.4f%% of rounds)\n",
                   m_battleRounds, m_battleBoundOr, 100.0 * (double)m_battleBoundOr / br,
                   m_battleBoundBoth, 100.0 * (double)m_battleBoundBoth / br,
                   m_battleBothFortified, 100.0 * (double)m_battleBothFortified / bb,
                   m_battleBothFort5, 100.0 * (double)m_battleBothFort5 / bb,
                   m_battleBothAtDepthCap, 100.0 * (double)m_battleBothAtDepthCap / bb,
                   m_battleUnwinnable, 100.0 * (double)m_battleUnwinnable / br);
            printf("[WIDTH4] fort level of the both-bound rounds:");
            for (int i = 0; i <= 5; ++i) printf(" L%d=%lld", i, m_battleBothByFort[i]);
            printf("\n");
            if (m_battlePairRounds > 0)
                printf("[WIDTH4] PAIR battle rounds=%lld  BOTH-bound=%lld (%.2f%%)  UNWINNABLE=%lld\n",
                       m_battlePairRounds, m_battlePairBoundBoth,
                       100.0 * (double)m_battlePairBoundBoth / (double)m_battlePairRounds,
                       m_battlePairUnwinnable);
        }
        printf("[SUPPLY] checks=%lld penalised=%lld (%.1f%%) cutOff=%lld (%.1f%%)\n",
               m_supplyChecks, m_supplyPenalised,
               m_supplyChecks ? 100.0 * (double)m_supplyPenalised / (double)m_supplyChecks : 0.0,
               m_supplyCutOff,
               m_supplyChecks ? 100.0 * (double)m_supplyCutOff / (double)m_supplyChecks : 0.0);
        printf("[SUPPLY] no land route: %lld, of which %lld supplied by sea (%.0f%%), %lld cut off\n",
               m_supplySeaSupplied + m_supplyCutOff, m_supplySeaSupplied,
               (m_supplySeaSupplied + m_supplyCutOff)
                   ? 100.0 * (double)m_supplySeaSupplied / (double)(m_supplySeaSupplied + m_supplyCutOff) : 0.0,
               m_supplyCutOff);
        printf("[SUPPLY] defenders weighed=%lld penalised=%lld (%.1f%%)\n",
               m_supplyDefChecks, m_supplyPenalisedDefender,
               m_supplyDefChecks ? 100.0 * (double)m_supplyPenalisedDefender / (double)m_supplyDefChecks : 0.0);
        printf("[SUPPLY] ...of the cut off, %lld were DEFENDERS on their own soil (%.0f%%)\n",
               m_supplyCutOffDefender,
               m_supplyCutOff ? 100.0 * (double)m_supplyCutOffDefender / (double)m_supplyCutOff : 0.0);

        for (const auto& [cid, c] : m_countries.getAll()) {
            if (cid <= 0) continue;
            int used = 0, total = 0, overcap = 0;
            countryIndustryCapacity(cid, used, total, overcap);
            if (total <= 0) continue;   // holds nothing; nothing to say
            printf("[CAPACITY] cid=%d used=%d total=%d overcap=%d\n",
                   cid, used, total, overcap);
        }
        // ── PEOPLE AND ARMIES, per country and for the world ──
        //
        // The world's population runs away — 2.1 billion at load, 110 billion
        // implied by turn 120 on one map (roadmap session, 2026-09-04); every
        // reader of it had been logarithmic or fractional, so nothing showed
        // it until consumer demand read it linearly. Manpower and army sizes
        // ride the same curve. Whichever way the user decides, the curve has
        // to be visible: one line per surviving country and one for the
        // world, parsed by tools/od_bench.py. Prefix fixed.
        {
            std::unordered_map<int, long long> pop, army;
            std::unordered_map<int, int> provs;
            for (int pid = 0; pid < (int)m_provinceCountryLookup.size(); ++pid) {
                const int owner = m_provinceCountryLookup[pid];
                if (owner <= 0 || owner >= REBEL_CID_MIN) continue;
                pop[owner] += modProvincePopulation(pid);
                provs[owner]++;
            }
            for (const auto& [pid, units] : m_provinceArmies)
                for (const auto& u : units)
                    if (u.countryId > 0 && u.countryId < REBEL_CID_MIN) army[u.countryId] += u.count;
            long long wp = 0, wa = 0;
            for (const auto& [cid, c] : m_countries.getAll()) {
                if (cid <= 0 || provs[cid] == 0) continue;
                printf("[POP] cid=%d pop=%lld army=%lld provinces=%d\n",
                       cid, pop[cid], army[cid], provs[cid]);
                wp += pop[cid]; wa += army[cid];
            }
            printf("[POP] world pop=%lld army=%lld\n", wp, wa);
        }

        // ── THE PRODUCTION ECONOMY, WHEN IT IS SWITCHED ON ──
        //
        // Silent in every world that has not opted in, so the ordinary bench
        // output is unchanged and nothing downstream has to learn a new line it
        // will usually not see.
        //
        // KEYED BY GOOD, NOT COLUMNAR. The number of goods is a design decision
        // that has already changed once; a parser that reads `good=<key>` keeps
        // working if it changes again, where a fixed set of columns would need
        // editing in step with the game. See goodKey() -- those strings are
        // stable and never translated.
        if (m_goodsEconomy) {
            for (const auto& [cid, c] : m_countries.getAll()) {
                if (cid <= 0) continue;
                auto pit = m_countryProduction.find(cid);
                if (pit == m_countryProduction.end()) continue;
                const CountryProduction& p = pit->second;
                if (p.factoriesTotal <= 0) continue;
                auto sit = m_countryStockpiles.find(cid);
                const CountryStockpile& s = (sit != m_countryStockpiles.end())
                                                ? sit->second : CountryStockpile{};
                printf("[LIVING] cid=%d ls=%.3f idle=%d factories=%d sold=%.1f "
                       "fuelbought=%.2f\n",
                       cid, p.livingStandards, p.factoriesIdle, p.factoriesTotal,
                       p.rawSold, p.fuelBought);
                for (int g = 0; g < GOOD_COUNT; ++g)
                    printf("[GOODS] cid=%d good=%s produced=%.2f consumed=%.2f "
                           "demand=%.2f stock=%.2f\n",
                           cid, goodKey(g), p.produced[g], p.consumed[g],
                           p.demand[g], s.goods[g]);
            }
        }
        if (split) {
            // Behaviour, side by side. The ratio says the model is losing; only
            // this says what it is doing differently while it loses.
            const double mk = r.trainedCountryTurns ? r.trainedCountryTurns / 1000.0 : 1.0;
            const double rk = r.randomCountryTurns  ? r.randomCountryTurns  / 1000.0 : 1.0;
            const AISystem::TrainStats& M = r.stats;
            const AISystem::TrainStats& R = r.rstats;
            // %11s so the control heading lands on the same column whether it
            // reads RANDOM or the two-characters-longer OPPONENT.
            printf("[EVAL]   per 1k country-turns      MODEL%11s\n", CONTROL);
            printf("[EVAL]     wars declared          %7.2f   %7.2f\n", M.warsDeclared/mk,      R.warsDeclared/rk);
            printf("[EVAL]     ceasefires offered     %7.2f   %7.2f\n", M.ceasefiresOffered/mk, R.ceasefiresOffered/rk);
            printf("[EVAL]     pacts proposed         %7.2f   %7.2f\n", M.pactsProposed/mk,     R.pactsProposed/rk);
            printf("[EVAL]     troops embarked        %7.2f   %7.2f\n", M.embarks/mk,           R.embarks/rk);
            printf("[EVAL]     landings               %7.2f   %7.2f\n", M.landings/mk,          R.landings/rk);
            printf("[EVAL]     staging moves          %7.2f   %7.2f\n", M.stagingMoves/mk,      R.stagingMoves/rk);
            printf("[EVAL]     destroyers built       %7.2f   %7.2f\n",
                   M.destroyersBuilt/mk, R.destroyersBuilt/rk);
            printf("[EVAL]     carriers built         %7.2f   %7.2f\n",
                   M.carriersBuilt/mk,   R.carriersBuilt/rk);
            printf("[EVAL]     ships scrapped         %7.2f   %7.2f\n", M.shipsScrapped/mk,     R.shipsScrapped/rk);
            printf("[EVAL]     austerity cuts         %7.2f   %7.2f\n", M.austerityCuts/mk,     R.austerityCuts/rk);
            printf("[EVAL]     turns bankrupt         %7.2f   %7.2f\n", M.bankruptTurns/mk,     R.bankruptTurns/rk);
            printf("[EVAL]     calming policies       %7.2f   %7.2f\n", M.calmingPolicies/mk,   R.calmingPolicies/rk);
            printf("[EVAL]     minorities conciliated %7.2f   %7.2f\n", M.minorityConciliations/mk, R.minorityConciliations/rk);
            printf("[EVAL]     minorities repressed   %7.2f   %7.2f\n", M.minorityRepressions/mk,   R.minorityRepressions/rk);
            printf("[EVAL]     research completed     %7.2f   %7.2f\n", M.researchCompleted/mk, R.researchCompleted/rk);
            printf("[EVAL]     calls answered/issued  %4lld/%-4lld  %4lld/%-4lld\n",
                   M.callsAnswered, M.callsIssued, R.callsAnswered, R.callsIssued);
            // EVERY request, not only calls to arms. See diploRequests: an
            // alliance nobody accepts is why nobody ever gets to issue a call.
            printf("[EVAL]     said yes/was asked     %4lld/%-4lld  %4lld/%-4lld\n",
                   M.diploAccepted, M.diploRequests, R.diploAccepted, R.diploRequests);
            // ...AND TO WHAT, AND TO WHOM. See TrainStats::diploAskedOf.
            //
            // The line above is one rate over five different questions, and it
            // cannot distinguish an AI that is sensibly ending wars it is losing
            // from one that agrees to anything anybody asks. "to stronger" is
            // the column that answers the second: an AI whose agreement rate
            // rises with the asker's army is being pushed around, whatever the
            // aggregate says.
            //
            // Kinds nobody was asked for are skipped rather than printed as
            // 0/0 -- an empty denominator reads as a policy and is not one.
            for (int k = 0; k < AISystem::OFFER_KINDS; ++k) {
                if (M.diploAskedOf[k] == 0 && R.diploAskedOf[k] == 0) continue;
                auto pct = [](long long yes, long long asked) {
                    return asked ? 100.0 * (double)yes / (double)asked : 0.0;
                };
                // asked -> reached the net: the gap is what the gates ate
                // before the policy was consulted. See diploReachedNet.
                printf("[EVAL]       %-14s %4lld/%-5lld %3.0f%%   "
                       "%4lld/%-5lld %3.0f%%   | to stronger %3.0f%% %3.0f%%"
                       "  | net asked %lld/%lld  %lld/%lld"
                       "  | H %.3f %.3f (n=%lld)\n",
                       AISystem::offerKindName(k),
                       M.diploSaidYes[k], M.diploAskedOf[k],
                       pct(M.diploSaidYes[k], M.diploAskedOf[k]),
                       R.diploSaidYes[k], R.diploAskedOf[k],
                       pct(R.diploSaidYes[k], R.diploAskedOf[k]),
                       pct(M.diploYesToStronger[k], M.diploAskedFromStronger[k]),
                       pct(R.diploYesToStronger[k], R.diploAskedFromStronger[k]),
                       M.diploReachedNet[k], M.diploAskedOf[k],
                       R.diploReachedNet[k], R.diploAskedOf[k],
                       M.diploEntropyN[k] ? M.diploEntropySum[k] / (double)M.diploEntropyN[k] : 0.0,
                       R.diploEntropyN[k] ? R.diploEntropySum[k] / (double)R.diploEntropyN[k] : 0.0,
                       M.diploEntropyN[k]);
                if (k == AISystem::OFFER_CEASEFIRE)
                    printf("[EVAL]         by war state (net / script): winning %lld/%lld %lld/%lld"
                           "  losing %lld/%lld %lld/%lld  even %lld/%lld %lld/%lld\n",
                           M.cfYes[0], M.cfAsked[0], R.cfYes[0], R.cfAsked[0],
                           M.cfYes[1], M.cfAsked[1], R.cfYes[1], R.cfAsked[1],
                           M.cfYes[2], M.cfAsked[2], R.cfYes[2], R.cfAsked[2]);
                if (k == AISystem::OFFER_CEASEFIRE)
                    printf("[EVAL]         by rule (net / script): accepted-losing %lld %lld"
                           "  refused-winning %lld %lld\n",
                           M.ceasefireRuleAccepts, R.ceasefireRuleAccepts,
                           M.ceasefireRuleRefusals, R.ceasefireRuleRefusals);
                if (k == AISystem::OFFER_TRADE)
                    printf("[EVAL]         by rule (net / script): accepted %lld %lld"
                           "  refused, cedes land at a loss %lld %lld\n",
                           M.tradeRuleAccepts, R.tradeRuleAccepts,
                           M.tradeRuleRefusals, R.tradeRuleRefusals);
            }
            // WHAT IT SAID WHEN IT SAID NO. "caught" is an invariant, not a
            // statistic: a lie the asker could check against the map should
            // never be chosen, so anything other than zero means the
            // believability rule has stopped working.
            printf("[EVAL]     refusals: silent       %7lld   %7lld\n",
                   M.refusalsSilent, R.refusalsSilent);
            printf("[EVAL]     refusals: told true    %7lld   %7lld\n",
                   M.refusalsTrue, R.refusalsTrue);
            printf("[EVAL]     refusals: lied         %7lld   %7lld\n",
                   M.refusalsLied, R.refusalsLied);
            printf("[EVAL]     refusals: caught out   %7lld   %7lld\n",
                   M.refusalsCaught, R.refusalsCaught);
            // ...and the same three questions about declarations. "pretext"
            // counts wars announced as something other than what they are for;
            // "caught out" is the invariant and must be zero.
            printf("[EVAL]     wars: no reason given  %7lld   %7lld\n",
                   M.warGoalSilent, R.warGoalSilent);
            printf("[EVAL]     wars: true goal stated %7lld   %7lld\n",
                   M.warGoalTrue, R.warGoalTrue);
            printf("[EVAL]     wars: pretext          %7lld   %7lld\n",
                   M.warGoalPretext, R.warGoalPretext);
            printf("[EVAL]     wars: caught out       %7lld   %7lld\n",
                   M.warGoalCaught, R.warGoalCaught);
            // Does the war goal reach the peace table. See ceasefireProvsAsked.
            {
                auto pct = [](long long a, long long b) {
                    return b ? 100.0 * a / b : 0.0;
                };
                printf("[EVAL]     peace: provs demanded  %7lld   %7lld\n",
                       M.ceasefireProvsAsked, R.ceasefireProvsAsked);
                printf("[EVAL]     peace: %% of them claimed %6.1f   %7.1f\n",
                       pct(M.ceasefireClaimedAsked, M.ceasefireProvsAsked),
                       pct(R.ceasefireClaimedAsked, R.ceasefireProvsAsked));
                printf("[EVAL]     peace: kept the claim  %7lld   %7lld\n",
                       M.ceasefireHeldClaim, R.ceasefireHeldClaim);
            }
            // Country-turns under each posture. A stance that never changes is
            // not a plan either, and only this says which it is.
            {
                static const char* SN[AISystem::STANCE_COUNT] =
                    {"expand", "consolidate", "defend", "develop"};
                long long mt = 0, rt = 0;
                for (int i = 0; i < AISystem::STANCE_COUNT; ++i) {
                    mt += M.stanceHeld[i]; rt += R.stanceHeld[i];
                }
                printf("[EVAL]   -- stance: share of country-turns --\n");
                for (int i = 0; i < AISystem::STANCE_COUNT; ++i)
                    printf("[EVAL]     %-11s %7lld (%4.1f%%)  %7lld (%4.1f%%)\n",
                           SN[i], M.stanceHeld[i],
                           mt ? 100.0 * M.stanceHeld[i] / mt : 0.0,
                           R.stanceHeld[i],
                           rt ? 100.0 * R.stanceHeld[i] / rt : 0.0);
            }
            // WHERE THE LAND CAME FROM. "land held" cannot tell a cohort that
            // conquers its neighbours from one that absorbs whatever other
            // people's rebellions shed, and those need different answers.
            printf("[EVAL]   -- province flow (absolute counts) --\n");
            printf("[EVAL]     taken from a country   %7lld   %7lld\n",
                   M.provTakenFromCountry, R.provTakenFromCountry);
            printf("[EVAL]       ...won in battle      %7lld   %7lld\n",
                   M.provTakenInBattle,    R.provTakenInBattle);
            printf("[EVAL]       ...walked into        %7lld   %7lld\n",
                   M.provWalkedInto,       R.provWalkedInto);
            printf("[EVAL]     taken from a rebel     %7lld   %7lld\n",
                   M.provTakenFromRebel,   R.provTakenFromRebel);
            printf("[EVAL]     lost to a country      %7lld   %7lld\n",
                   M.provLostToCountry,    R.provLostToCountry);
            printf("[EVAL]     lost to a revolt       %7lld   %7lld\n",
                   M.provLostToRebel,      R.provLostToRebel);
            printf("[EVAL]     gained by treaty       %7lld   %7lld\n",
                   M.provByTreaty,         R.provByTreaty);
            printf("[EVAL]     ceded by treaty        %7lld   %7lld\n",
                   M.provCededByTreaty,    R.provCededByTreaty);
            // THE RECONCILIATION. start + everything gained - everything lost
            // should be what the cohort ends with. Whatever is left over moved
            // by a route none of the counters above watch, and naming that
            // number is the difference between a measurement and a story.
            auto ledger = [](const char* who, int startP, int endP,
                             const AISystem::TrainStats& S) {
                const long long gained = S.provTakenFromCountry + S.provTakenFromRebel
                                       + S.provByTreaty;
                const long long lost   = S.provLostToCountry + S.provLostToRebel
                                       + S.provCededByTreaty;
                const long long predicted = (long long)startP + gained - lost;
                printf("[EVAL]     %-8s start %4d  +%lld -%lld  => %lld predicted, "
                       "%d actual, UNEXPLAINED %+lld\n",
                       who, startP, gained, lost, predicted, endP,
                       (long long)endP - predicted);
            };
            ledger("MODEL", r.trainedStartProv, r.trainedProvinces, M);
            ledger(CONTROL, r.randomStartProv,  r.randomProvinces,  R);

            // WHAT THE WAR MODULE DOES WITH ITS TURN. The ledger says the model
            // shrinks because it wins fewer battles; this says whether that is
            // because attack was never on the menu or because it was declined.
            // "take" is chosen/offered. What the control column means depends
            // on which control ran: a RANDOM cohort is uniform over whatever is
            // valid, so its take rate IS the availability baseline and any
            // action where the model sits far below it is a learned preference
            // rather than a constraint the game imposed. An OPPONENT cohort has
            // preferences of its own, so the same column stops being a baseline
            // and becomes the other policy's taste -- still worth reading, but
            // as a comparison of two players rather than against availability.
            static const char* ECON_NAME[AISystem::ECON_ACTIONS] = {
                "save", "industry", "fort", "port", "specialize", "destroyer",
                "carrier", "fund up", "fund down", "focus bldg", "focus army",
                "focus navy"};
            printf("[EVAL]   -- econ action: offered / chosen (take%%) --\n");
            for (int i = 0; i < AISystem::ECON_ACTIONS; ++i) {
                const double mt = M.econOffered[i] ? 100.0 * M.econChosen[i] / M.econOffered[i] : 0.0;
                const double rt = R.econOffered[i] ? 100.0 * R.econChosen[i] / R.econOffered[i] : 0.0;
                printf("[EVAL]     %-11s %7lld/%-7lld (%4.1f%%)  %7lld/%-7lld (%4.1f%%)\n",
                       ECON_NAME[i], M.econOffered[i], M.econChosen[i], mt,
                       R.econOffered[i], R.econChosen[i], rt);
            }
            // HOW OFTEN THE TREASURY, AND NOTHING ELSE, WITHHELD THE ACTION.
            // Read next to the row above: a build with a high take rate and a
            // large number here is not a policy that ignores it, it is a policy
            // that is rarely allowed to have it. See TrainStats::econCashBlocked.
            printf("[EVAL]   -- econ action: withheld for want of money "
                   "(%% of substantively available turns) --\n");
            for (int i = 1; i < AISystem::ECON_ACTIONS; ++i) {
                const long long mAvail = M.econOffered[i] + M.econCashBlocked[i];
                const long long rAvail = R.econOffered[i] + R.econCashBlocked[i];
                if (!mAvail && !rAvail) continue;
                printf("[EVAL]     %-11s %7lld/%-7lld (%4.1f%%)  %7lld/%-7lld (%4.1f%%)\n",
                       ECON_NAME[i], M.econCashBlocked[i], mAvail,
                       mAvail ? 100.0 * M.econCashBlocked[i] / mAvail : 0.0,
                       R.econCashBlocked[i], rAvail,
                       rAvail ? 100.0 * R.econCashBlocked[i] / rAvail : 0.0);
            }

            {
                auto purse = [](const AISystem::TrainStats& S, const char* who) {
                    if (!S.purseTurns) return;
                    const double n = (double)S.purseTurns;
                    printf("[EVAL]     %-8s treasury %8.1f  gross %7.2f  net %7.2f  "
                           "standing bill %6.2f  |  %4.1f%% at a loss, %4.1f%% under $8\n",
                           who, S.purseTreasury / n, S.purseGross / n, S.purseNet / n,
                           S.purseUpkeep / n,
                           100.0 * S.purseNetNegative / n, 100.0 * S.purseBroke / n);
                };
                printf("[EVAL]   -- the purse: mean per country-turn --\n");
                purse(M, "model");
                purse(R, control);

                // WHERE IT WENT. The modules run economy, politics, war, navy
                // in that order and each spends before the next is asked, so
                // this says whether the war head is being starved by the ones
                // ahead of it or is declining money it was offered. See
                // TrainStats::spendEcon.
                auto spend = [](const AISystem::TrainStats& S, const char* who) {
                    if (!S.spendTurns) return;
                    const double n = (double)S.spendTurns;
                    printf("[EVAL]     %-8s econ %6.2f  pol %6.2f  war %6.2f  "
                           "navy %6.2f  |  war had >=$8 on %4.1f%% of turns, "
                           "spent on %4.1f%%\n",
                           who, S.spendEcon / n, S.spendPol / n, S.spendWar / n,
                           S.spendNavy / n, 100.0 * S.warRich / n,
                           100.0 * S.warSpent / n);
                };
                auto bill = [](const AISystem::TrainStats& S, const char* who) {
                    if (!S.purseTurns) return;
                    const double n = (double)S.purseTurns;
                    printf("[EVAL]     %-8s policies %6.2f  minorities %6.2f  "
                           "pacification %6.2f\n", who, S.upkeepPolicy / n,
                           S.upkeepMinority / n, S.upkeepPacify / n);
                };
                printf("[EVAL]   -- the standing bill, split --\n");
                bill(M, "model");
                bill(R, control);
                auto costs = [](const AISystem::TrainStats& S, const char* who) {
                    if (!S.purseTurns) return;
                    const double n = (double)S.purseTurns;
                    const double gross = S.purseGross / n;
                    const double exp = (S.expArmy + S.expNavy + S.expIndustry +
                                        S.expResearch + S.upkeepPolicy +
                                        S.upkeepMinority + S.upkeepPacify) / n;
                    printf("[EVAL]     %-8s army %6.2f  navy %6.2f  industry %6.2f  "
                           "research %6.2f  |  expenses %6.2f of gross %6.2f (%4.1f%%)\n",
                           who, S.expArmy / n, S.expNavy / n, S.expIndustry / n,
                           S.expResearch / n, exp, gross,
                           gross > 0.0 ? 100.0 * exp / gross : 0.0);
                };
                printf("[EVAL]   -- the rest of the expense side --\n");
                costs(M, "model");
                costs(R, control);
                printf("[EVAL]   -- spent per country-turn, by module --\n");
                spend(M, "model");
                spend(R, control);
            }

            static const char* POL_NAME[AISystem::POL_ACTIONS] = {
                "hold", "enact", "pacify up", "pacify dn", "cancel",
                "alliance", "nap", "guarantee", "calming", "conciliate",
                "repress", "trade", "pop help", "pop move", "pop intern", "pop kill"};
            printf("[EVAL]   -- politics action: offered / chosen (take%%) --\n");
            for (int i = 0; i < AISystem::POL_ACTIONS; ++i) {
                const double mt = M.polOffered[i] ? 100.0 * M.polChosen[i] / M.polOffered[i] : 0.0;
                const double rt = R.polOffered[i] ? 100.0 * R.polChosen[i] / R.polOffered[i] : 0.0;
                printf("[EVAL]     %-11s %7lld/%-7lld (%4.1f%%)  %7lld/%-7lld (%4.1f%%)\n",
                       POL_NAME[i], M.polOffered[i], M.polChosen[i], mt,
                       R.polOffered[i], R.polChosen[i], rt);
            }

            // ── CHOSEN, AND HAD NO EFFECT ──
            //
            // See TrainStats::noopChosen. Any line here is a wasted country-turn
            // that still recorded a sample and still trained the head that the
            // action was safe and free. Every AI defect found so far was one of
            // these, and each was found by hand; this is so the next one is not.
            {
                static const char* NOOP_ECON[AISystem::ECON_ACTIONS] = {
                    "save", "industry", "fort", "port", "specialize", "destroyer",
                    "carrier", "fund up", "fund down", "focus bldg", "focus army",
                    "focus navy"};
                static const char* NOOP_POL[AISystem::POL_ACTIONS] = {
                    "hold", "enact", "pacify up", "pacify dn", "cancel",
                    "alliance", "nap", "guarantee", "calming", "conciliate",
                    "repress", "trade", "pop help", "pop move", "pop intern", "pop kill"};
                static const char* NOOP_WAR[AISystem::WAR_ACTIONS] = {
                    "hold", "recruit", "reinforce", "attack", "declare war",
                    "artillery", "ceasefire", "stage"};
                static const char* NOOP_NAVY[AISystem::NAVY_ACTIONS] = {
                    "hold", "move", "bombard", "embark", "land", "scrap", "engage"};
                const char* const* NAMES[AISystem::MOD_COUNT] =
                    {NOOP_ECON, NOOP_POL, NOOP_WAR, NOOP_NAVY};
                const int NACT[AISystem::MOD_COUNT] = {
                    AISystem::ECON_ACTIONS, AISystem::POL_ACTIONS,
                    AISystem::WAR_ACTIONS, AISystem::NAVY_ACTIONS};
                const char* MODN[AISystem::MOD_COUNT] = {"econ", "pol", "war", "navy"};
                printf("[EVAL]   -- chosen but did nothing (wasted country-turns) --\n");
                bool anyNoop = false;
                for (int m = 0; m < AISystem::MOD_COUNT; ++m)
                    for (int i = 1; i < NACT[m]; ++i) {
                        if (!M.noopChosen[m][i]) continue;
                        const long long chosen =
                            (m == 0) ? M.econChosen[i] : (m == 1) ? M.polChosen[i]
                          : (m == 2) ? M.warChosen[i]  : M.navyChosen[i];
                        anyNoop = true;
                        printf("[EVAL]     %-4s %-11s %7lld / %-7lld (%4.1f%% wasted)\n",
                               MODN[m], NAMES[m][i], M.noopChosen[m][i], chosen,
                               chosen ? 100.0 * M.noopChosen[m][i] / chosen : 0.0);
                    }
                if (!anyNoop)
                    printf("[EVAL]     none -- every chosen action had an effect\n");
            }

            printf("[EVAL]     pact proposals: %lld chosen, %lld found nobody to ask "
                   "(%4.1f%% wasted)   |   %lld / %lld (%4.1f%%)\n",
                   M.pactTried, M.pactNoTarget,
                   M.pactTried ? 100.0 * M.pactNoTarget / M.pactTried : 0.0,
                   R.pactTried, R.pactNoTarget,
                   R.pactTried ? 100.0 * R.pactNoTarget / R.pactTried : 0.0);

            static const char* NAVY_NAME[AISystem::NAVY_ACTIONS] = {
                "hold", "move", "bombard", "embark", "land", "scrap", "engage"};
            printf("[EVAL]   -- navy action: offered / chosen (take%%) --\n");
            for (int i = 0; i < AISystem::NAVY_ACTIONS; ++i) {
                const double mt = M.navyOffered[i] ? 100.0 * M.navyChosen[i] / M.navyOffered[i] : 0.0;
                const double rt = R.navyOffered[i] ? 100.0 * R.navyChosen[i] / R.navyOffered[i] : 0.0;
                printf("[EVAL]     %-11s %7lld/%-7lld (%4.1f%%)  %7lld/%-7lld (%4.1f%%)\n",
                       NAVY_NAME[i], M.navyOffered[i], M.navyChosen[i], mt,
                       R.navyOffered[i], R.navyChosen[i], rt);
            }
            printf("[EVAL]     research picks         %7lld   %7lld\n",
                   M.researchPicked, R.researchPicked);
            printf("[EVAL]       ...armed a node      %7lld   %7lld\n",
                   M.researchArmed, R.researchArmed);
            printf("[EVAL]       ...nothing left      %7lld   %7lld\n",
                   M.researchNothingLeft, R.researchNothingLeft);
            printf("[EVAL]     funded turns on a node %7lld   %7lld\n",
                   M.researchFundedTurns, R.researchFundedTurns);
            printf("[EVAL]     stalled unfunded turns %7lld   %7lld\n",
                   M.researchStalls, R.researchStalls);
            printf("[EVAL]     nodes completed        %7lld   %7lld\n",
                   M.researchCompleted, R.researchCompleted);

            static const char* WAR_NAME[AISystem::WAR_ACTIONS] = {
                "hold", "recruit", "reinforce", "attack",
                "declare war", "artillery", "ceasefire", "stage"};
            // THE OFFENSIVE FUNNEL. Raw battle counts compare nothing when the
            // two cohorts spend different amounts of time at war; these are the
            // stages between "at war" and "province taken".
            printf("[EVAL]   -- offensive funnel --\n");
            printf("[EVAL]     country-turns at war   %7lld   %7lld\n", M.turnsAtWar,     R.turnsAtWar);
            printf("[EVAL]     attack orders issued   %7lld   %7lld\n", M.attackIssued,   R.attackIssued);
            // Of those, how many the learned head aimed. Zero means the margin
            // rule is still choosing -- which is correct below its warmup and a
            // problem after it, and those look identical in every other number.
            printf("[EVAL]       ...aimed by the head %7lld   %7lld\n",
                   M.attackSteered, R.attackSteered);
            printf("[EVAL]     attack: no target      %7lld   %7lld\n", M.attackNoTarget, R.attackNoTarget);
            // ATTACKS THAT LOST. Everything above this counts attempts and
            // successes; without the failures, "issued minus won" is an attack
            // in progress and an army thrown away added together.
            printf("[EVAL]     attacks repulsed       %7lld   %7lld\n",
                   M.attacksRepulsed, R.attacksRepulsed);
            printf("[EVAL]     men lost attacking     %7lld   %7lld\n",
                   M.troopsLostAttacking, R.troopsLostAttacking);
            {
                // AGAINST BATTLES WON, not against attack orders issued.
                //
                // Those are two different denominators and dividing by the
                // wrong one reads 650%: attackIssued counts the war module
                // DECIDING to attack, at most once per country-turn, while a
                // repulse is counted where combat resolves -- which also
                // happens for the garrison and redeploy reflexes' moves, and
                // more than once a turn. Both numbers below are counted at the
                // same place on the same events, so their ratio is the share of
                // resolved assaults that failed, which is the thing worth
                // knowing.
                auto lossRate = [](long long lost, long long won) {
                    const long long n = lost + won;
                    return n ? 100.0 * lost / n : 0.0;
                };
                printf("[EVAL]     %% of assaults that lost %6.1f   %7.1f\n",
                       lossRate(M.attacksRepulsed, M.provTakenInBattle),
                       lossRate(R.attacksRepulsed, R.provTakenInBattle));
            }
            printf("[EVAL]     attack: order pending  %7lld   %7lld\n", M.attackPending,  R.attackPending);
            {
                auto rate = [](long long num, long long den) { return den ? (double)num / den : 0.0; };
                printf("[EVAL]     battles won / turn at war  %7.3f   %7.3f\n",
                       rate(M.provTakenInBattle, M.turnsAtWar),
                       rate(R.provTakenInBattle, R.turnsAtWar));
                printf("[EVAL]     battles won / attack issued %6.3f   %7.3f\n",
                       rate(M.provTakenInBattle, M.attackIssued),
                       rate(R.provTakenInBattle, R.attackIssued));
                printf("[EVAL]     attacks issued / turn at war %5.3f   %7.3f\n",
                       rate(M.attackIssued, M.turnsAtWar),
                       rate(R.attackIssued, R.turnsAtWar));
            }

            // THE POLICY'S OWN DISTRIBUTION, at a neutral temperature.
            //
            // One column, not two: this describes what a NET believes, and the
            // control cohort is either dice or a script, neither of which has a
            // belief to report. Sums to 100% down each module. Read it against
            // the take rates -- a module whose take rate is 98% and whose mean
            // probability is 30% has a preference that sampling amplified; one
            // where both read 98% has stopped choosing, and only the second
            // needs a reward corrected and a head reset.
            {
                static const char* WN[AISystem::WAR_ACTIONS] = {
                    "hold", "recruit", "reinforce", "attack",
                    "declare war", "artillery", "ceasefire", "stage"};
                // Denominator is offers ON TURNS THERE WAS A CHOICE -- see
                // pickAction. A turn with one legal action is not evidence
                // about a preference, and averaging it in is what made "hold"
                // read as 100% when the advantage said attack.
                printf("[EVAL]   -- policy shape at T=1.0 (mean P where a choice existed) --\n");
                // %.1f HID A FIFTY-NAT DIFFERENCE. `stage` and `artillery` both
                // printed 0.0 and are not remotely the same: a +5 logit bias
                // moved staging and changed the seat rating, while artillery was
                // bit-identical at +60. One sits near 4%, the other near 1e-30,
                // and rounding to one decimal calls them both dead. That cost an
                // iteration picking the unreachable one as a target.
                //
                // So print small values in exponent form. The question this
                // table is asked is "can this action be recovered", and the
                // answer lives entirely in the digits %.1f throws away.
                auto shape = [](const char* kind, const char* name,
                                double mass, long long n) {
                    const double p = n ? 100.0 * mass / (double)n : 0.0;
                    if (p >= 0.05 || p == 0.0)
                        printf("[EVAL]     P %s:%-11s %8.1f  (n=%lld)\n", kind, name, p, n);
                    else
                        printf("[EVAL]     P %s:%-11s %8.1e  (n=%lld)\n", kind, name, p, n);
                };
                for (int i = 0; i < AISystem::WAR_ACTIONS; ++i)
                    shape("war", WN[i], M.warProbMass[i], M.warProbN[i]);
                for (int i = 0; i < AISystem::ECON_ACTIONS; ++i)
                    shape("econ", ECON_NAME[i], M.econProbMass[i], M.econProbN[i]);
            }

            printf("[EVAL]   -- war action: offered / chosen (take%%) --\n");
            for (int i = 0; i < AISystem::WAR_ACTIONS; ++i) {
                const double mt = M.warOffered[i] ? 100.0 * M.warChosen[i] / M.warOffered[i] : 0.0;
                const double rt = R.warOffered[i] ? 100.0 * R.warChosen[i] / R.warOffered[i] : 0.0;
                printf("[EVAL]     %-11s %7lld/%-7lld (%4.1f%%)  %7lld/%-7lld (%4.1f%%)\n",
                       WAR_NAME[i], M.warOffered[i], M.warChosen[i], mt,
                       R.warOffered[i], R.warChosen[i], rt);
            }

            const int total = r.trainedProvinces + r.randomProvinces;
            printf("[EVAL]   MODEL %d provinces (%.0f%%), %d/%d alive | "
                   "%s %d provinces (%.0f%%), %d/%d alive  -> %s\n",
                   r.trainedProvinces, total ? 100.0 * r.trainedProvinces / total : 0.0,
                   r.trainedAlive, r.trainedCount, CONTROL,
                   r.randomProvinces, total ? 100.0 * r.randomProvinces / total : 0.0,
                   r.randomAlive, r.randomCount,
                   r.trainedProvinces > r.randomProvinces ? "MODEL WINS"
                     : (r.trainedProvinces < r.randomProvinces
                          ? (vsOpponent ? "OPPONENT WINS"
                             : vsScript ? "SCRIPT WINS" : "RANDOM WINS") : "draw"));
        }
        {
            long long eIndProv, eLvls, eSpec, ePorts;
            industrySnapshot(eIndProv, eLvls, eSpec, ePorts);
            bIndProv += eIndProv - sIndProv; bLvls  += eLvls  - sLvls;
            bSpec    += eSpec    - sSpec;    bPorts += ePorts - sPorts;
        }
        results.push_back(r);
    }

    // ── Aggregate ──
    long long totalTurns = 0, totalCountryTurns = 0, decided = 0, frozen = 0;
    long long wars = 0, ceases = 0, pacts = 0, rebels = 0, research = 0;
    long long calls = 0, answered = 0, refused = 0, staged = 0;
    long long dipReq = 0, dipYes = 0;
    long long embarks = 0, landings = 0, home = 0, scrapped = 0;
    long long parked = 0, sailing = 0;   // see TrainStats::boatsParkedOutOfRange
    long long conciliated = 0, repressed = 0, calming = 0;
    long long tradeOffers = 0, tradeYes = 0, tradeNo = 0;
    long long bankruptTurns = 0, austerityCuts = 0;
    long long trainedProv = 0, randomProv = 0, trainedAlive = 0, randomAlive = 0;
    long long seatProv = -1;   // the bench seat's own provinces; -1 until a map records it
    long long trainedStart = 0, randomStart = 0, modelWins = 0, randomWins = 0;
    double aliveFrac = 0, largest = 0, conc = 0, meanAlign = 0, disaffected = 0;
    for (const MapResult& r : results) {
        totalTurns += r.turns;
        totalCountryTurns += r.countryTurns;
        if (std::string(r.outcome) == "decided") decided++;
        if (std::string(r.outcome) == "frozen") frozen++;
        wars += r.stats.warsDeclared;      ceases += r.stats.ceasefiresOffered;
        pacts += r.stats.pactsProposed;    rebels += r.rebellions;
        research += r.stats.researchCompleted;
        dipReq += r.stats.diploRequests;   dipYes += r.stats.diploAccepted;
        calls += r.stats.callsIssued;      answered += r.stats.callsAnswered;
        refused += r.stats.callsRefused;   staged += r.stats.stagingMoves;
        embarks += r.stats.embarks;        landings += r.stats.landings;
        home += r.stats.unloadsHome;       scrapped += r.stats.shipsScrapped;
        parked += r.stats.boatsParkedOutOfRange; sailing += r.stats.boatsSailing;
        bankruptTurns += r.stats.bankruptTurns;
        austerityCuts += r.stats.austerityCuts;
        tradeOffers += r.stats.tradesOffered;
        tradeYes    += r.stats.tradesAccepted;
        tradeNo     += r.stats.tradesRefused;
        conciliated += r.stats.minorityConciliations;
        repressed += r.stats.minorityRepressions;
        calming += r.stats.calmingPolicies;
        aliveFrac += r.startCountries > 0 ? (double)r.aliveEnd / r.startCountries : 0.0;
        largest += r.largestShare;
        conc += r.concentration;
        meanAlign += r.meanAlignEnd;
        disaffected += r.disaffectedShare;
        trainedProv += r.trainedProvinces;   randomProv += r.randomProvinces;
        if (r.seatProvinces >= 0) seatProv += r.seatProvinces;
        trainedAlive += r.trainedAlive;      randomAlive += r.randomAlive;
        trainedStart += r.trainedCount;      randomStart += r.randomCount;
        if (r.trainedProvinces > r.randomProvinces) modelWins++;
        else if (r.trainedProvinces < r.randomProvinces) randomWins++;
    }
    const double n = results.empty() ? 1.0 : (double)results.size();
    const double kct = totalCountryTurns > 0 ? totalCountryTurns / 1000.0 : 1.0;
    const double mins = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - runStart).count() / 60.0;

    printf("\n[EVAL] ===== %zu map(s), %lld turns, %.1f min, difficulty %s%s =====\n",
           results.size(), totalTurns, mins, DIFF_NAMES[m_config.aiDifficulty],
           aborted ? " (ABORTED — partial)" : "");
    printf("[EVAL] outcome        %lld decided, %lld frozen, %zu hit the turn cap\n",
           decided, frozen, results.size() - (size_t)decided - (size_t)frozen);
    printf("[EVAL] ai             %s\n", ai::versionString().c_str());
    printf("[EVAL] survival       %.1f%% of countries still alive at the end\n", 100.0 * aliveFrac / n);
    printf("[EVAL] largest power  %.1f%% of the owned world\n", 100.0 * largest / n);
    printf("[EVAL] concentration  %.3f  (1.000 = one country owns everything)\n", conc / n);
    printf("[EVAL] war            %.2f declarations, %.2f ceasefire offers per 1k country-turns\n",
           wars / kct, ceases / kct);
    printf("[EVAL] diplomacy      %.2f pacts proposed per 1k country-turns\n", pacts / kct);
    // Before the coalition line, because it is the one that explains it: with
    // nothing agreed to, there are no allies, and "0 of 0 calls answered" is
    // the symptom rather than the disease.
    // WHETHER LYING IS COSTING ANYTHING YET. Mean credibility over every pair
    // that has one at all -- pairs nobody has lied to are absent and would
    // otherwise drown the number in 1.0s. A run where this stays at 1.000 means
    // the conduct checks never fired, which is a finding about the checks
    // rather than about the AI's honesty.
    {
        double sum = 0.0; long long n = 0; double worst = 1.0;
        for (const auto& [speaker, byHearer] : m_credibility)
            for (const auto& [hearer, c] : byHearer) {
                (void)speaker; (void)hearer;
                sum += c; n++; worst = std::min(worst, (double)c);
            }
        printf("[EVAL] credibility   %lld caught out, lowest word ever %.3f; "
               "now %.3f mean over %lld pair(s)\n",
               m_credibilityHits, m_credibilityLow,
               n > 0 ? sum / n : 1.0, n);
    }
    printf("[EVAL] agreements    %.0f%% of %lld diplomatic requests accepted\n",
           dipReq ? 100.0 * dipYes / dipReq : 0.0, dipReq);
    // TRADE, WHICH NOTHING REPORTED AT ALL. An AI that never proposes and one
    // that proposes constantly and is always refused are the same silence in
    // every other line of this report, and they need opposite fixes.
    printf("[EVAL] trade         %lld offer(s) made, %lld accepted, %lld refused"
           " (%.0f%% accepted)\n", tradeOffers, tradeYes, tradeNo,
           (tradeYes + tradeNo) ? 100.0 * tradeYes / (tradeYes + tradeNo) : 0.0);
    printf("[EVAL] coalition      %.0f%% of %lld calls to arms answered, %lld staging moves\n",
           calls ? 100.0 * answered / calls : 0.0, calls, staged);
    // The share's denominator is an AI decision (how many set out), so the
    // absolute count is printed too: a falling share over a growing fleet
    // with flat landings is more boats, not fewer arrivals.
    printf("[EVAL] amphibious     %lld landed = %.0f%% of %lld embarkations reached a hostile shore "
           "(%lld came home, %lld landing order(s) dropped as out of range)\n",
           landings, embarks ? 100.0 * landings / embarks : 0.0, embarks, home,
           m_navLandingsOutOfRange);
    printf("[EVAL]   embarkation resolver: %lld units loaded, %lld orders dropped (no boat/water), "
           "%lld dropped (under one crew)\n",
           m_navMenEmbarked, m_navEmbarkNoBoat, m_navEmbarkTooSmall);
    printf("[EVAL]   loaded-boat routing: %lld orders arrived, %lld erased as stuck\n",
           m_navBoatMovesArrived, m_navBoatMovesStuck);
    printf("[EVAL]   call picker: %lld decisions with a choice, %lld reordered by "
           "\"is the friend free\" (0 reorderings = the term is inert, not that it agrees)\n",
           AISystem::s_callPickDecisions.load(), AISystem::s_callPickReorders.load());
    if (m_navEmbarkWrongSea || m_navGridLandDisagree)
        printf("[EVAL]   embarkation resolver: %lld hulls skipped on another sea, %lld nav-grid/land disagreements\n",
               m_navEmbarkWrongSea, m_navGridLandDisagree);
    printf("[EVAL]   loaded boats: parked out of landing range %lld boat-turns, still sailing %lld\n",
           parked, sailing);
    printf("[EVAL] fleet          %.2f hulls scrapped per 1k country-turns\n", scrapped / kct);
    printf("[EVAL] unrest         %.2f rebellions, %.2f research nodes per 1k country-turns\n",
           rebels / kct, research / kct);
    const int kReclocWindowReport = std::getenv("OD_REBLOC_WINDOW")
                                  ? atoi(std::getenv("OD_REBLOC_WINDOW")) : 20;
    if (g_lostTotal > 0)
        printf("[LOSTTO] seat lost %lld provinces: to a war opponent %lld (%.1f%%)  "
               "to rebels %lld (%.1f%%)  to NEITHER %lld (%.1f%%)\n",
               g_lostTotal, g_lostFoe, 100.0 * (double)g_lostFoe / (double)g_lostTotal,
               g_lostRebel, 100.0 * (double)g_lostRebel / (double)g_lostTotal,
               g_lostNeither, 100.0 * (double)g_lostNeither / (double)g_lostTotal);
    if (g_reblocTotal > 0) {
        // The cross-check first: flip-detection against the roll-site counter. A large
        // disagreement means the detector is wrong and the buckets below mean nothing.
        // NOT a disagreement: rebellingProvs is grouped into events by ideology and
        // proximity (Game_TurnLogic.cpp:2829), so one counted rebellion covers several
        // provinces. Printed as a ratio because it is the sanity check that the
        // flip detector is finding the same phenomenon, in different units.
        printf("[REBLOC] province flips %lld   rebellion EVENTS %lld   %.2f provinces per event\n",
               g_reblocTotal, rebels, rebels > 0 ? (double)g_reblocTotal / (double)rebels : 0.0);
        printf("[REBLOC] province had changed hands within %d turns BEFORE it rebelled:"
               " %lld (%.1f%%)   never changed hands at all: %lld (%.1f%%)\n",
               kReclocWindowReport, g_reblocRecent,
               100.0 * (double)g_reblocRecent / (double)g_reblocTotal, g_reblocNeverMoved,
               100.0 * (double)g_reblocNeverMoved / (double)g_reblocTotal);
        printf("[REBLOC] district (within-arm only -- undefined with aiming off):"
               " favoured %lld (%.1f%%)  starved %lld (%.1f%%)  none %lld (%.1f%%)\n",
               g_reblocFavoured, 100.0 * (double)g_reblocFavoured / (double)g_reblocTotal,
               g_reblocStarved,  100.0 * (double)g_reblocStarved  / (double)g_reblocTotal,
               g_reblocNoDist,   100.0 * (double)g_reblocNoDist   / (double)g_reblocTotal);
    }
    // Political distance between governments and their own provinces. Reported
    // because the feature is only worth having if it is ever non-zero: a
    // generated map with no compass data would leave it dead and look
    // identical to a country in perfect agreement with itself.
    if (m_ai) {
        const int ghosts = m_ai->warsWithTheDead();
        printf("[EVAL] ghost wars    %d live war(s) against countries holding no "
               "land%s\n", ghosts, ghosts ? "   << INVARIANT BROKEN" : "");
        float gm = 0.0f, gw = 0.0f;
        m_ai->compassGap(gm, gw);
        printf("[EVAL] compass       mean gap %.3f, worst %.3f (government vs its own provinces)\n",
               gm, gw);
    }
    // WHAT THE ECONOMY MODULE ACTUALLY BUILT, not what it chose to build. The
    // econ take rate counts the decision, which is taken before the executor
    // runs and long before processUpgrades applies anything -- so a build that
    // is charged for and then dropped on the floor reads as a healthy take
    // rate and an unchanged world. That is precisely what was happening to
    // every first factory and every new port. If these counts sit near their
    // map-file starting values while the take rate is non-zero, the builds are
    // being eaten again somewhere between the decision and the tick.
    // DOES THE SUFFICIENCY BAR BIND? armyTerm only has a gradient while PHI is
    // below 1, so if countries routinely sit above the bar the whole term is
    // dead and recruit's only remaining signal is its cost. Reports the army a
    // country actually holds per province against the peacetime bar, which is
    // ARMY_SUFFICIENCY * PEACETIME_READINESS per province.
    {
        std::unordered_map<int, long long> armyOf;
        std::unordered_map<int, int> provOf;
        for (int pid = 0; pid < (int)m_provinceCountryLookup.size(); ++pid) {
            const int o = m_provinceCountryLookup[pid];
            if (o <= 0 || o >= REBEL_CID_MIN) continue;
            provOf[o]++;
            auto it = m_provinceArmies.find(pid);
            if (it == m_provinceArmies.end()) continue;
            for (const auto& u : it->second)
                if (u.countryId == o) armyOf[o] += u.count;
        }
        // The bar the reward actually uses: ARMY_SUFFICIENCY * PEACETIME_PARITY
        // * the world's mean garrison density. Reported so it is obvious at a
        // glance whether the term has any gradient left -- a bar far under what
        // countries hold means PHI is pinned at 1 and armyTerm is dead, which
        // is what a hand-set constant of 400 turned out to mean.
        double worldPerProv = 0.0;
        {
            std::vector<double> dens;
            for (const auto& [c, p] : provOf)
                if (p > 0) dens.push_back((double)armyOf[c] / (double)p);
            if (!dens.empty()) {
                const size_t mid = dens.size() / 2;
                std::nth_element(dens.begin(), dens.begin() + mid, dens.end());
                worldPerProv = dens[mid];   // median, matching refreshStats
            }
        }
        const double bar = 2.0 /*ARMY_SUFFICIENCY*/ * 0.5 /*PEACETIME_PARITY*/ * worldPerProv;
        int below = 0, n = 0; double sumPerProv = 0.0;
        for (const auto& [cid, prov] : provOf) {
            if (prov <= 0) continue;
            const double perProv = (double)armyOf[cid] / (double)prov;
            sumPerProv += perProv; n++;
            if (perProv < bar) below++;
        }
        printf("[EVAL] readiness      %.0f troops/province held on average; "
               "%d of %d countries below the %.0f bar (%.0f%%)\n",
               n ? sumPerProv / n : 0.0, below, n, bar,
               n ? 100.0 * below / n : 0.0);
    }
    // A CLAIM ON YOUR OWN GROUND IS A DEMAND THAT IS ALREADY MET. It paints an
    // owned province contested, lists the owner under its own "Claimed by",
    // and feeds the AI a grievance it can never discharge.
    {
        int selfClaims = 0, allClaims = 0;
        for (const auto& [iso, pids] : m_claims) {
            const int cid = cidForIso(iso);
            for (int pid : pids) {
                allClaims++;
                if (cid <= 0) continue;
                const Province* p = m_provinces.getProvinceById(pid);
                if (p && p->countryId == cid) selfClaims++;
            }
        }
        printf("[EVAL] self-claims    %d of %d claim(s) are on ground the claimant "
               "already holds%s\n", selfClaims, allClaims,
               selfClaims ? "   << INVARIANT BROKEN" : "");
    }
    // TROOPS STANDING IN A COUNTRY THEY ARE AT PEACE WITH. Legal only while a
    // war or an alliance justifies the presence: anything else is an army that
    // some earlier transition forgot to send home, and it sits there forever
    // because nothing in the engine attrits or expels a foreign stack.
    {
        int trespass = 0, stacks = 0;
        for (const auto& [pid, units] : m_provinceArmies) {
            const int owner = (pid >= 0 && (size_t)pid < m_provinceCountryLookup.size())
                                ? m_provinceCountryLookup[pid] : 0;
            if (owner <= 0) continue;
            const std::string& oIso = m_countries.getAll()[owner].isoA3;
            for (const auto& u : units) {
                if (u.count <= 0 || u.countryId == owner || u.countryId <= 0) continue;
                stacks++;
                const auto* uc = m_countries.getCountry(u.countryId);
                if (!uc) continue;
                const CountryRelation& r = m_relations[uc->isoA3][oIso];
                if (!r.war && !r.alliance) {
                    trespass++;
                    // Named, capped, because "5 stacks" does not tell you WHICH
                    // transition forgot to send them home and the pair usually
                    // does -- a rebel and its parent, a dead state, an ex-ally.
                    if (trespass <= 5)
                        printf("[EVAL]   trespass: %s (%d) has %d troop(s) in %s (%d) prov %d%s\n",
                               uc->name.c_str(), u.countryId, u.count,
                               m_countries.getAll()[owner].name.c_str(), owner, pid,
                               u.countryId >= REBEL_CID_MIN ? " [rebel]"
                                 : owner >= REBEL_CID_MIN ? " [in rebel]" : "");
                }
            }
        }
        printf("[EVAL] trespass       %d of %d foreign stack(s) in a country they are "
               "neither at war with nor allied to%s\n", trespass, stacks,
               trespass ? "   << INVARIANT BROKEN" : "");
    }
    // TWO ARMIES AT WAR STANDING ON THE SAME PROVINCE, and one of them owns it.
    //
    // The battle is the thing that resolves this: whoever wins holds the
    // ground and the loser is destroyed. A pair still sharing a province after
    // the turn means some assault settled with one of them, which is exactly
    // what resolveAssault replaced -- the old code fought the first hostile
    // stack it found and left every other one standing on ground that had just
    // changed hands. Counted separately from trespass above, which only sees
    // stacks with no war to justify them; these have a war and are still wrong.
    //
    // Also counts two stacks of ONE country in a province: a move order takes
    // its share of the first it finds, so the second is an army no order can
    // reach.
    {
        int contested = 0, doubled = 0;
        for (const auto& [pid, units] : m_provinceArmies) {
            const int owner = (pid >= 0 && (size_t)pid < m_provinceCountryLookup.size())
                                ? m_provinceCountryLookup[pid] : 0;
            std::unordered_set<int> seenCid;
            for (const auto& u : units) {
                if (u.count <= 0 || u.countryId <= 0) continue;
                if (!seenCid.insert(u.countryId).second) doubled++;
                if (owner > 0 && u.countryId != owner && atWarCids(u.countryId, owner)) {
                    contested++;
                    // Named and capped, for the same reason trespass names its
                    // pairs: the count says how bad, the pair says which
                    // transition let it happen.
                    if (contested <= 3) {
                        const auto* uc = m_countries.getCountry(u.countryId);
                        printf("[EVAL]   occupation: %s (%d) has %d troop(s) inside %s's "
                               "prov %d\n", uc ? uc->name.c_str() : "?", u.countryId,
                               u.count, m_countries.getAll()[owner].name.c_str(), pid);
                    }
                }
            }
        }
        printf("[EVAL] occupation     %d stack(s) sharing a province with an owner they "
               "are at war with, %d duplicate stack(s)%s\n", contested, doubled,
               (contested || doubled) ? "   << INVARIANT BROKEN" : "");
    }
    printf("[EVAL] sea combat    %lld engagement(s), %lld hull(s) sunk, of which "
           "%lld loaded transport(s) carrying %lld troops\n",
           m_navEngagements, m_navSinkings, m_navTransportsSunk, m_navCrewDrowned);
    printf("[EVAL] routing       %lld of %lld ship move(s) stopped dead by land "
           "(%.0f%%), of which %lld were ordered onto dry land (%.0f%%)\n",
           m_navBlocked, m_navMoves,
           m_navMoves ? 100.0 * (double)m_navBlocked / (double)m_navMoves : 0.0,
           m_navDestOnLand,
           m_navBlocked ? 100.0 * (double)m_navDestOnLand / (double)m_navBlocked : 0.0);
    printf("[EVAL]               %lld more were aimed into a different body of "
           "water; the remaining %lld are the router's own failures\n",
           m_navDestOtherSea,
           m_navBlocked - m_navDestOnLand - m_navDestOtherSea);
    // A HULL SITTING ON LAND IS ALWAYS A BUG, whoever moved it there. The navy
    // executor used to assign its destination outright with no water test, so
    // any crossing whose straight line clipped a headland beached the ship
    // permanently. Reported rather than asserted because pre-existing saves can
    // load with beached hulls and the clamp is meant to walk them back to sea.
    {
        const long long beached = beachedNow();
        printf("[EVAL] beached        %lld of %zu hull(s) on land now; "
               "%lld of %lld were already beached at load%s\n",
               beached, m_ships.size(), beachedAtLoad, hullsAtLoad,
               beached ? "   << INVARIANT BROKEN" : "");
    }
    printf("[EVAL] built         %+lld industrial province(s), %+lld industry level(s), "
           "%+lld specialization(s), %+lld port(s) over the run\n",
           bIndProv, bLvls, bSpec, bPorts);
    printf("[EVAL] minorities     mean alignment %.0f%%, %.0f%% of groups disaffected (<40%%)\n",
           meanAlign / n, 100.0 * disaffected / n);
    printf("[EVAL] governing      %.2f conciliations, %.2f repressions, %.2f calming policies "
           "per 1k country-turns\n", conciliated / kct, repressed / kct, calming / kct);
    // The headline solvency number. Bankruptcy costs twenty points of rebellion
    // chance in every province, so a high figure here explains a high one two
    // lines up.
    // HOW MUCH TRAINING IS BEHIND EACH HEAD. Without it a reward-term gate
    // cannot tell a collapsed distribution from a freshly reset one, and those
    // need opposite responses. See AISystem::moduleUpdates.
    if (m_ai)
        printf("[EVAL] training      econ %llu  politics %llu  war %llu  navy %llu"
               "  policy updates\n",
               m_ai->moduleUpdates(0), m_ai->moduleUpdates(1),
               m_ai->moduleUpdates(2), m_ai->moduleUpdates(3));
    // WHETHER THE FORWARD MODEL IS PLANNING YET. Search is inert below its
    // warmup and play is then bit-identical to a build without it, which is
    // exactly what makes the state impossible to read off behaviour. See
    // AISystem::DYN_WARMUP_UPDATES.
    if (m_ai) {
        printf("[EVAL] forward model %llu update(s), %.0f%% of warmup -- search %s\n",
               m_ai->dynamicsUpdates(),
               100.0 * (double)m_ai->dynamicsUpdates() /
                   (double)AISystem::DYN_WARMUP_UPDATES,
               m_ai->searchActive() ? "ACTIVE"
                   : (m_ai->dynamicsUpdates() >= AISystem::DYN_WARMUP_UPDATES
                          ? "trained, but this difficulty does not search"
                          : "still warming up"));
        printf("[EVAL] feature forward model %llu update(s), %.0f%% of warmup -- %s\n",
               m_ai->featDynamicsUpdates(),
               100.0 * (double)m_ai->featDynamicsUpdates() /
                   (double)AISystem::DYN_WARMUP_UPDATES,
               m_ai->featDynamicsUpdates() >= AISystem::DYN_WARMUP_UPDATES
                   ? "feature-search path eligible" : "feature net cold -> latent fallback");
    }
    // The playability line. Not about how well it plays -- about whether the
    // player is waiting for it. 185 countries thinking on the present-day map
    // is where this stops being free.
    {
        long long us = 0, calls = 0;
        for (const MapResult& r : results) {
            us += r.stats.thinkMicros + r.rstats.thinkMicros;
            calls += r.stats.thinkCalls + r.rstats.thinkCalls;
        }
        printf("[EVAL] thinking      %.3f ms per country-turn (%.1f s total over "
               "%lld decisions)\n",
               calls ? (double)us / calls / 1000.0 : 0.0, us / 1.0e6, calls);
    }
    printf("[EVAL] solvency       %.1f%% of country-turns spent bankrupt, "
           "%.2f austerity cuts per 1k\n",
           totalCountryTurns ? 100.0 * bankruptTurns / totalCountryTurns : 0.0,
           austerityCuts / kct);
    // One line, stable field order, for diffing two model versions.
    // ── Per world ──
    //
    // The aggregate is a mean over worlds that are not the same game. A model
    // can hold its own on pangaea and be dismantled on archipelago, or play the
    // procedural maps well and fall apart on 1939 -- which is the whole reason
    // the shipped scenarios were added -- and one ADVANTAGE figure reports the
    // average of those as though it described either.
    //
    // ONE space after [EVAL], deliberately. tools/ai_bench.py picks up global
    // two-column metrics with a four-space prefix; these rows must not be
    // mistaken for them and averaged into the headline.
    if (split && results.size() > 1) {
        std::vector<std::string> order;
        std::unordered_map<std::string, std::array<long long, 3>> byName; // maps, model, control
        for (const MapResult& r : results) {
            auto it = byName.find(r.scenario);
            if (it == byName.end()) {
                order.push_back(r.scenario);
                it = byName.emplace(r.scenario, std::array<long long, 3>{0, 0, 0}).first;
            }
            it->second[0] += 1;
            it->second[1] += r.trainedProvinces;
            it->second[2] += r.randomProvinces;
        }
        if (order.size() > 1) {
            printf("\n[EVAL] ----- BY WORLD -----\n");
            printf("[EVAL] world       maps    model %8s   ADVANTAGE\n", control);
            for (const std::string& nm : order) {
                const auto& v = byName[nm];
                printf("[EVAL] %-11s %4lld %8lld %8lld %8.2fx\n", nm.c_str(),
                       v[0], v[1], v[2],
                       v[2] ? (double)v[1] / (double)v[2] : (v[1] ? 99.0 : 1.0));
            }
        }
    }

    // FIELD POSITIONS ARE FIXED HERE, only the words change. tools/ai_bench.py
    // and tools/ai_benchmark.sh both read these lines by column -- "maps won"
    // is $4 and $6, "land held" is $4, "ADVANTAGE" is $3 -- so relabelling the
    // control may replace a word but must never add or drop one, or both tools
    // start silently reporting the wrong number.
    if (split) {
        const long long tot = trainedProv + randomProv;
        const double share = tot ? 100.0 * trainedProv / tot : 0.0;
        // The seat's OWN share, independent of which cohort it was in.
        const double seatShare = (tot && seatProv >= 0) ? 100.0 * seatProv / tot : share;
        // Survival rates rather than raw counts: the cohorts are the same size
        // by construction, but a map that ends early leaves both incomplete.
        const double tSurv = trainedStart ? 100.0 * trainedAlive / trainedStart : 0.0;
        const double rSurv = randomStart ? 100.0 * randomAlive / randomStart : 0.0;
        printf("\n[EVAL] ----- MODEL vs %s -----\n", CONTROL);
        printf("[EVAL] maps won       %lld model, %lld %s, %zu drawn\n",
               modelWins, randomWins, control,
               results.size() - (size_t)modelWins - (size_t)randomWins);
        printf("[EVAL] land held      %.1f%% model / %.1f%% %s  (50%% = %s)\n",
               share, 100.0 - share, control,
               vsOpponent ? "level with the opponent"
                          : vsScript ? "level with the scripted player"
                                     : "no better than a coin flip");
        // ── THE ABSOLUTE SCORE ──
        // With one seat played and the rest of the world on the frozen rung,
        // `share` IS the seat's share of the world -- no opponent in it, so the
        // number means the same thing next month as it does today. Printed on
        // its own line, machine-readable, because tools/od_bench.py averages it
        // over a fixed set of seats and a person's run has to produce the same
        // line to be comparable. See m_benchSeatIso.
        if (benchSeat)
            printf("[BENCH] seat %s  score %.1f  (share of the world held after "
                   "%d turns)\n", m_benchSeatIso.c_str(), seatShare, turnsPerMap);
            // Diagnostic (journal 32): the old score used the MODEL cohort's
            // share, which counts any country that appeared after map start
            // as the seat's. Print both so the gap is visible.
            if (std::fabs(seatShare - share) > 1e-6)
                printf("[BENCH] note: model-cohort share %.2f vs seat's own %.2f "
                       "(%lld vs %lld provinces) -- %lld provinces belonged to "
                       "countries outside both cohorts at map start\n",
                       share, seatShare, trainedProv, seatProv, trainedProv - seatProv);
        printf("[EVAL] survival       %.0f%% of model countries, %.0f%% of %s countries\n",
               tSurv, rSurv, control);
        // One number to watch across model versions. Below 1.0 the model is
        // losing, which no reward curve will tell you and which has exactly one
        // honest interpretation.
        //
        // What 1.0 MEANS is not the same in the two modes, and that is the
        // whole reason --vs-model exists. Against random it is a floor that
        // never rises, so a model well past it has no yardstick left. Against a
        // named file it is parity with a specific opponent, which stays a real
        // question however good both sides get -- pin a stronger file and 1.0
        // means something harder.
        printf("[EVAL] ADVANTAGE      %.2fx the land %s holds\n",
               randomProv ? (double)trainedProv / randomProv
                          : (trainedProv ? 99.0 : 1.0),
               vsOpponent ? "the opponent"
                          : vsScript ? "the scripted player" : "a coin flip");
    }

    money::dump();

    printf("[EVAL] CSV,maps,turns,decided,frozen,alive_pct,largest_pct,herfindahl,"
           "wars_k,ceasefires_k,pacts_k,calls_answered_pct,landing_pct,scrap_k,rebellions_k,"
           "align_pct,disaffected_pct,conciliate_k,repress_k,calming_k,"
           "vs_random,model_land_pct,model_wins,random_wins,bankrupt_pct,opponent\n");
    printf("[EVAL] CSV,%zu,%lld,%lld,%lld,%.2f,%.2f,%.4f,%.3f,%.3f,%.3f,%.2f,%.2f,%.3f,%.3f,"
           "%.2f,%.2f,%.3f,%.3f,%.3f\n",
           results.size(), totalTurns, decided, frozen, 100.0 * aliveFrac / n,
           100.0 * largest / n, conc / n, wars / kct, ceases / kct, pacts / kct,
           calls ? 100.0 * answered / calls : 0.0,
           embarks ? 100.0 * landings / embarks : 0.0, scrapped / kct, rebels / kct,
           meanAlign / n, 100.0 * disaffected / n,
           conciliated / kct, repressed / kct, calming / kct);
    // `opponent` is APPENDED rather than folded into vs_random, which keeps the
    // existing five fields where any reader already expects them. It is the one
    // thing that distinguishes two otherwise identical rows measured against
    // completely different controls, so "-" has to mean dice and nothing else.
    printf("[EVAL] CSV_EXTRA,%d,%.2f,%lld,%lld,%.2f,%s\n", split ? 1 : 0,
           (trainedProv + randomProv) ? 100.0 * trainedProv / (trainedProv + randomProv) : 0.0,
           modelWins, randomWins,
           totalCountryTurns ? 100.0 * bankruptTurns / totalCountryTurns : 0.0,
           vsOpponent ? opponentModel.c_str() : "-");

    restore();
    return true;
}

// ─── Unattended self-play on a shipped scenario ──────────
// `OpenDoctrines --simulate <map.odmap> <turns> [world name]`
//
// Deliberately NOT a variant of training. Training generates its own maps and
// clears m_currentSavePath so it never writes an .odsv; this loads a scenario
// that actually ships and keeps the save, because the save IS the output. What
// it produces is a world with a real turn history, which is the input
// --export-timelapse has always needed and never had a way to make.
//
// ────────────────────────────────────────────────────────────────────────────
// runBenchAgent — a benchmark seat played BY HAND, one turn per invocation
//
// The seat bench answers "how good is this model" on an absolute scale. This
// answers the other half: how good is anyone else on the same scale, without
// needing them at a keyboard for two hours. It prints the position and the
// legal actions, applies the choices it was given, resolves one turn, and
// exits -- so a caller with no session of its own (a script, a person, an
// agent driving it a call at a time) can play a full seat by invoking it
// repeatedly against the same save.
//
// FAIRNESS IS THE WHOLE POINT, so the menu is the policy's own: same masks via
// AISystem::agentLegal, same executors via agentExec, same country, same
// scripted opposition, same 120 turns. A difference in the final score is then
// a difference in judgement, not in what was on offer -- which also means a
// player who feels limited here is telling us the ACTION SPACE is the ceiling,
// and that is worth knowing separately from whether the policy chooses well.
// ────────────────────────────────────────────────────────────────────────────
bool Game::runBenchAgent(const std::string& seatSpec, const std::string& pipePath,
                         unsigned int seed, int untilTurn) {
    // The rules live in Game_Agent.cpp; this is only the FIFO around them.
    if (!agentBegin(seatSpec, seed, untilTurn)) return false;
    printf("[AGENT] seed %u -> map seed %u (the world the model was scored on)\n",
           seed, agentMapSeed());
    printf("[AGENT] seat %s, %d turns. Write choices to %s, one line per turn.\n",
           seatSpec.c_str(), untilTurn, pipePath.c_str());
    fflush(stdout);

    while (!agentOver()) {
        fputs(agentPositionText().c_str(), stdout);
        fflush(stdout);

        // ── One line of choices, from whoever is playing ──
        //
        // Opened per turn: a FIFO returns EOF when its writer closes, so a
        // single long-lived handle would end the game after the first command.
        // Opening fresh blocks until the next writer appears, which is exactly
        // the turn boundary.
        std::string cmds;
        {
            FILE* in = fopen(pipePath.c_str(), "r");
            if (!in) { fprintf(stderr, "[AGENT] cannot open %s\n", pipePath.c_str()); return false; }
            char buf[1024];
            if (fgets(buf, sizeof(buf), in)) cmds = buf;
            fclose(in);
        }
        while (!cmds.empty() && (cmds.back() == '\n' || cmds.back() == '\r')) cmds.pop_back();
        if (cmds == "quit") { printf("[AGENT] stopped early at turn %d\n", m_turnNumber); break; }

        for (const AgentMove& mv : agentPlay(cmds)) {
            if (mv.outcome == "did")
                printf("[AGENT] did %s -> %s\n", mv.token.c_str(), mv.detail.c_str());
            else if (mv.outcome == "refused")
                printf("[AGENT] REFUSED %s: %s\n", mv.token.c_str(), mv.detail.c_str());
            else if (mv.outcome == "skipped")
                printf("[AGENT] SKIPPED %s: %s\n", mv.token.c_str(), mv.detail.c_str());
            else if (mv.outcome == "over_budget")
                printf("[AGENT] OVER BUDGET %s: %s this turn\n", mv.token.c_str(), mv.detail.c_str());
            else
                printf("[AGENT] ? unknown module in %s\n", mv.token.c_str());
        }
        agentEndTurn();
    }

    // m_benchPlayUntilTurn prints the [BENCH] line from processTurn itself.
    applyFpsTarget(m_config.fpsTarget);
    return true;
}


// It is also the smallest honest end-to-end check of a build: load a map,
// resolve turns, write an archive. A platform where that works is a platform
// where the game runs, and it needs nobody at the keyboard to say so.
bool Game::runHeadlessSimulation(const std::string& mapPath, int turns,
                                 const std::string& worldName) {
    printf("[SIM] %s — %d turns\n", mapPath.c_str(), turns);

    // Nothing is drawn between turns, so a frame cap would only add sleep.
    applyFpsTarget(-1);

    // PINNED, because this is a stopwatch. A player's new world now takes its
    // seed from entropy (see Game::chooseWorldSeed), which is right for a game
    // and wrong for a timing harness: two --simulate runs have to play the same
    // world or the numbers they produce are not comparable. Set before the call,
    // so chooseWorldSeed finds a seed already chosen and keeps it.
    if (m_worldSeed == 0) m_worldSeed = 1337u;
    m_seedPinned = true;   // a stopwatch reuses its seed; see chooseWorldSeed
    m_simulating = true;

    // The menu's own new-world path, so this exercises what a player exercises
    // rather than a second loader that could drift away from it.
    startNewGameWithName(mapPath, worldName);

    // startNewGameWithName hands off to the async loader, which normally runs
    // one step per frame from Game::run(). There is no run() here, so drive it.
    while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE) {
        if (WindowShouldClose()) { printf("[SIM] aborted while loading\n"); return false; }
        updateLoading();
    }
    if (m_loadingFailed) {
        fprintf(stderr, "[SIM] could not load %s\n", mapPath.c_str());
        return false;
    }
    hideLoadingScreen();
    m_currentScreen = SCREEN_PLAYING;
    m_playerCountryId = 0;   // spectator: every country is AI-driven

    if (m_currentSavePath.empty()) {
        fprintf(stderr, "[SIM] no save was created; there would be no history to keep\n");
        return false;
    }
    printf("[SIM] save: %s\n", m_currentSavePath.c_str());

#ifdef OD_SCRATCH
    scratchScreenDraw();
#endif
    auto start = std::chrono::steady_clock::now();
    int played = 0;
    for (int t = 0; t < turns; ++t) {
        if (WindowShouldClose()) { printf("[SIM] stopped early at turn %d\n", played); break; }
        // A campaign route walk (tools/campaign_routes.py) wants the ending,
        // not the months after it.
        if (m_scriptOutcome != 0 && getenv("OD_SCRIPT_COVER")) break;
        processTurn();
        played++;
#ifdef OD_SCRATCH
        scratchScreenDraw();
#endif
        // The window is never drawn to, but it still has to be pumped or the
        // compositor decides the process has hung and WindowShouldClose never
        // fires -- the same reason the training loop polls on skipped frames.
        PollInputEvents();
        if (played % 10 == 0 || played == turns) {
            double secs = std::chrono::duration<double>(
                              std::chrono::steady_clock::now() - start).count();
            printf("[SIM] turn %d/%d  (%.1fs, %.2f s/turn)\n",
                   played, turns, secs, secs / played);
            fflush(stdout);
        }
    }

    // Before unloadGameData(), and here rather than only in the eval: the eval
    // runs generated worlds, and the question this answers is about the maps
    // people actually play.
    reportReleaseProbe();

    // A timelapse needs two turns to have something to animate between, so a
    // run that produced fewer has not produced anything usable.
    bool ok = played >= 2;
    if (!ok) fprintf(stderr, "[SIM] only %d turn(s) resolved; need at least 2\n", played);

#ifdef OD_SCRATCH
    scratchScreenRelease();
#endif
    applyFpsTarget(m_config.fpsTarget);
    unloadGameData();
    return ok;
}


// ── THE TRADE PROBE ── see Game.h. The world is booted exactly as
// runBenchAgent boots it (same seat, same derived map seed) so the countries
// and prices are the ones the model is scored on; then, instead of playing,
// one AI country is asked four trades by its neighbour.
bool Game::runTradeProbe(const std::string& seatSpec, unsigned int seed) {
    // SAFE BY CONSTRUCTION, not by the caller remembering. This builds a
    // real AISystem and ~AISystem() saves unconditionally, so without this
    // the probe's exit overwrites <data>/ai/model.bin. ServerMain used to
    // set it at the call site; journal 311 wired a new caller and did not,
    // which is exactly the failure a call-site guard invites. Journal 314.
    AISystem::lockReadOnlyModel();
    applyFpsTarget(-1);
    Audio::s_disabled = true;
    startBenchSeat(seatSpec, 10);
    while (m_loadingPhase != LOAD_NONE && m_loadingPhase != LOAD_DONE) {
        if (WindowShouldClose()) return false;
        updateLoading();
    }
    if (m_loadingFailed) { fprintf(stderr, "[PROBE] load failed\n"); return false; }
    hideLoadingScreen();
    m_currentScreen = SCREEN_PLAYING;
    std::mt19937 seatRng(seed);
    const unsigned int mapSeed = (unsigned int)(seatRng() & 0x7FFFFFFF);
    srand(mapSeed);
    seedSimRng(mapSeed);
    if (!m_ai)
        m_ai = new AISystem(this, m_evalModelOverride.empty()
                                      ? m_dataDir + m_aiModelPath
                                      : m_evalModelOverride);
    m_config.aiDebug = true;           // so the "by rule" decisions print
    m_ai->agentRefresh();              // per-country stats exist from here

    // An AI country A (not the seat) and a neighbour B at peace with it, with
    // one province of each on their shared border.
    int aCid = -1, bCid = -1, pidA = -1, pidB = -1;
    for (int pid = 0; pid < (int)m_provinceCountryLookup.size() && aCid < 0; ++pid) {
        const int a = m_provinceCountryLookup[pid];
        if (a <= 0 || a == m_playerCountryId || a >= REBEL_CID_MIN) continue;
        auto nIt = m_provinceNeighbors.find(pid);
        if (nIt == m_provinceNeighbors.end()) continue;
        for (int nid : nIt->second) {
            const int b = (nid >= 0 && nid < (int)m_provinceCountryLookup.size())
                              ? m_provinceCountryLookup[nid] : 0;
            if (b <= 0 || b == a || b == m_playerCountryId || b >= REBEL_CID_MIN) continue;
            const Country* ca = m_countries.getCountry(a);
            const Country* cb = m_countries.getCountry(b);
            if (!ca || !cb) continue;
            auto ra = m_relations.find(ca->isoA3);
            bool war = false;
            if (ra != m_relations.end()) {
                auto rr = ra->second.find(cb->isoA3);
                if (rr != ra->second.end()) war = rr->second.war;
            }
            if (war) continue;
            aCid = a; bCid = b; pidA = pid; pidB = nid;
            break;
        }
    }
    if (aCid < 0) { fprintf(stderr, "[PROBE] no peaceful neighbour pair found\n"); return false; }
    const Country* A = m_countries.getCountry(aCid);
    const Country* B = m_countries.getCountry(bCid);
    auto price = [&](int pid) {
        auto it = m_provinceIndustry.find(pid);
        const float inc = it != m_provinceIndustry.end() ? it->second.income : 0.0f;
        return std::clamp(inc * 24.0f, 120.0f, 1400.0f);
    };
    printf("[PROBE] %s (AI) is asked by neighbour %s; A's province %d worth %.0f, B's province %d worth %.0f\n",
           A->name.c_str(), B->name.c_str(), pidA, price(pidA), pidB, price(pidB));
    int ok = 0, n = 0;
    // `ourProvs`/`ourMoney` are what the PROPOSER (B) gives; `their*` what A gives.
    auto ask = [&](const char* label, const CeasefireTerms& t, int expect /*1 yes, 0 no, -1 head*/) {
        const std::string key = B->isoA3 + "|" + A->isoA3;
        m_pendingCeasefireTerms[key] = t;
        int why = 0;
        const bool yes = m_ai->decideDiplomacy(aCid, "propose_trade", B->isoA3, std::string(), &why);
        m_pendingCeasefireTerms.erase(key);
        const bool pass = (expect < 0) || (yes == (expect == 1));
        printf("[PROBE] %-52s -> %s%s\n", label, yes ? "ACCEPT" : "REFUSE",
               expect < 0 ? "   (head's call)" : (pass ? "" : "   <-- UNEXPECTED"));
        if (expect >= 0) { ++n; if (pass) ++ok; }
    };
    CeasefireTerms t;
    t = {}; t.ourProvs = {pidB};                                   ask("gift: B cedes a province, asks nothing", t, 1);
    t = {}; t.theirProvs = {pidA}; t.ourMoney = 1;                 ask("robbery: A's province for 1 gold", t, 0);
    t = {}; t.theirProvs = {pidA};                                 ask("robbery: A's province for nothing", t, 0);
    t = {}; t.theirProvs = {pidA}; t.ourMoney = (int)price(pidA) + 200; ask("sale: A's province for its price + 200", t, 1);
    t = {}; t.ourMoney = 300;                                      ask("gift: 300 gold, nothing asked", t, 1);
    t = {}; t.theirMoney = 50;                                     ask("small loss: A pays 50 for nothing", t, -1);
    t = {}; t.theirProvs = {pidA}; t.ourProvs = {pidB}; t.ourMoney = (int)(price(pidA) - price(pidB)) + 1;
                                                                    ask("swap at a 1-gold premium for A", t, -1);
    printf("%s (%d/%d rule cases as expected)\n", ok == n ? "PROBE_OK" : "PROBE_FAIL", ok, n);
    return ok == n;
}
