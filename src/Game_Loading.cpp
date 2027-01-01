#include "Game.h"
#include "Theme.h"   // force-included in the client, not the server
#include "menu/MenuRuntime.h"
#include "ai/AirBrain.h"
#include "map/RasterScale.h"
#include "map/SkyFile.h"
#include "map/BorderDistance.h"
#include "util/LoadLog.h"
#include "util/OdEnv.h"
// getrusage() below. Guarded the way Game.cpp guards the same header: MSVC has
// no <sys/resource.h>, and emscripten reports the wasm heap instead.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/resource.h>
#endif
#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#include <emscripten/heap.h>
#endif
#include "Palette.h"
#include "Audio.h"
#include "GameInternals.h"
#include "SaveManager.h"
#include "Keybinds.h"
#include "ai/AISystem.h"
#include "renderer/FlagRenderer.h"
#include "OdFile.h"
#include "util/WebAssets.h"
#include "miniz.h"
#include "util/ZipLimits.h"
#include "map/ReducedMap.h"
#include "miniz_zip.h"
#include "raymath.h"
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <unordered_set>
#include <filesystem>
#ifdef _WIN32
#include <direct.h>
#endif
#include <sys/stat.h>
#ifndef _WIN32
#endif
#include <ctime>
#include <random>

template<typename F>
static Texture2D makeIcon(int w, int h, F drawFn) {
    Image img = GenImageColor(w, h, {0, 0, 0, 0});
    drawFn(img);
    Texture2D tex = LoadTextureFromImage(img);
    SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    UnloadImage(img);
    return tex;
}

// One entry per 16-bit province id: the size of every per-province table the
// renderer draws from (the overlays, the political owners).
static constexpr int kTableSize = MapRenderer::kOverlayEntries;

static Color blendColor(Color base, float t) {
    uint8_t r = (uint8_t)std::min(255, std::max(0, (int)(base.r * (1.0f - t * 0.4f) + 40.0f * t * 0.3f)));
    uint8_t g = (uint8_t)std::min(255, std::max(0, (int)(base.g * (1.0f - t * 0.4f) + 40.0f * t * 0.3f)));
    uint8_t b = (uint8_t)std::min(255, std::max(0, (int)(base.b * (1.0f - t * 0.4f) + 40.0f * t * 0.3f)));
    return {r, g, b, 255};
}

void Game::showLoadingScreen() {
    m_showLoadingScreen = true;
    // Any load that starts here supersedes a queued revert — otherwise a failed
    // or abandoned load would leave the request armed to fire on the next world.
    // revertToTurn() re-arms it immediately after kicking its load off.
    m_pendingRevertTurn = -1;
    m_pendingRevertSave.clear();
    m_loadingProgress = 0.0f;
    m_loadingStatus = "Initializing...";
    m_tipTimer = 0;
    m_currentTipIndex = 0;

    // Load tips from JSON file
    m_loadingTips.clear();
    std::string tipsPath = m_dataDir + "tips.json";
    std::ifstream tipsFile(tipsPath);
    if (tipsFile) {
        try {
            auto j = nlohmann::json::parse(tipsFile);
            if (j.contains("tips") && j["tips"].is_array()) {
                for (auto& tip : j["tips"]) {
                    if (tip.is_string()) {
                        m_loadingTips.push_back(tip.get<std::string>());
                    }
                }
            }
        } catch (...) {
            LoadLog() << "Failed to parse tips.json" << std::endl;
        }
    }

    // Add default tips if none loaded
    if (m_loadingTips.empty()) {
        m_loadingTips.push_back("Loading game data...");
        m_loadingTips.push_back("Preparing the world...");
        m_loadingTips.push_back("Almost ready...");
    }

    // Shuffle tips for variety
    std::random_device rd;
    std::mt19937 g(rd());
    std::shuffle(m_loadingTips.begin(), m_loadingTips.end(), g);
}

void Game::hideLoadingScreen() {
    m_showLoadingScreen = false;
    m_loadingPhase = LOAD_NONE;
    m_loadingShouldCreateSave = false;
    m_loadingWorldName.clear();
}

void Game::startLoading(const std::string& odmPath) {
    // EVERY WORLD COMES THROUGH HERE, which is the point. It was on
    // startNewGame first, and the headless evaluator does not call that -- it
    // drives the async loader directly -- so OD_GOODS was read in the one path
    // a player uses and none of the paths the bench uses. A world setting that
    // the thing measuring it cannot set is not a setting.
    applyEconomyEnvironment();
    showLoadingScreen();
    m_loadingPhase = LOAD_ODM;
    m_loadingOdmPath = odmPath;
    m_loadingSavePath.clear();
    m_loadingTempOdm.clear();
    m_loadingResIdx = 0;
    m_loadingFailed = false;
    m_stateJsonBad = false;
    m_loadError.clear();
    LoadLog() << "Started async loading: " << odmPath << std::endl;
}

void Game::startLoadingSave(const std::string& savePath) {
    // A save carries its own economy once the field is persisted; until then
    // this at least gives a loaded world the same rules a new one gets.
    applyEconomyEnvironment();
    showLoadingScreen();
    m_loadingPhase = LOAD_ODM_SAVE;
    m_loadingSavePath = savePath;
    m_loadingTempOdm.clear();
    m_loadingOdmPath.clear();
    m_loadingResIdx = 0;
    m_loadingFailed = false;
    m_stateJsonBad = false;
    m_loadError.clear();
    LoadLog() << "Started async save loading: " << savePath << std::endl;
}

// ─── HOW MUCH MEMORY IS IN USE, AT EACH STEP OF A LOAD ────────────────────
//
// A phone does not report a crash. iOS Safari kills the tab and reloads it, so
// the player sees the menu again with no message and there is nothing to read
// afterwards -- which is exactly what happened here: the menu ran, entering a
// world did not, and no console output survived.
//
// So the size is printed as each phase BEGINS, and the last line to arrive
// names the phase that could not be finished. Cheap enough to leave on: one
// line per phase, once per load, on a path that is already doing file I/O.
static void logHeapAt(const char* phase) {
#if defined(__EMSCRIPTEN__)
    // The wasm heap is the thing the browser caps, and the only number that
    // matters here. Desktop RSS is not a stand-in: it counts GPU textures
    // that live outside the heap in a browser, which is why the desktop
    // figure for this game is 1.8 GB while the menu's heap is 344 MB.
    const double mb = (double)emscripten_get_heap_size() / (1024.0 * 1024.0);
    printf("[MEM] %-26s heap %.0f MB\n", phase, mb);
#elif defined(_WIN32)
    // No getrusage on Windows. This line is a diagnostic for a load that dies
    // partway, so the phase name is the part worth keeping; the figure is not
    // worth dragging psapi in for.
    printf("[MEM] %-26s (peak rss not sampled here)\n", phase);
#elif defined(_NEWLIB_VERSION)
    // newlib (the consoles: PS Vita, Wii, 3DS) has getrusage, but its rusage
    // carries the two times and no peak.
    printf("[MEM] %-26s (peak rss not sampled here)\n", phase);
#else
    struct rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        // maxrss is bytes on macOS, kilobytes on Linux.
#if defined(__APPLE__)
        const double mb = (double)ru.ru_maxrss / (1024.0 * 1024.0);
#else
        const double mb = (double)ru.ru_maxrss / 1024.0;
#endif
        printf("[MEM] %-26s peak rss %.0f MB\n", phase, mb);
    }
#endif
    fflush(stdout);
}

static const char* loadPhaseName(int p) {
    switch (p) {
        case 1:  return "extract odmap";
        case 2:  return "load map";
        case 3:  return "game data: resources";
        case 4:  return "game data: relations";
        case 5:  return "init renderer";
        case 6:  return "population lookups";
        case 7:  return "resource textures";
        case 8:  return "icons";
        case 9:  return "province data";
        case 10: return "country labels";
        case 11: return "create save";
        case 12: return "save finalize";
        case 13: return "finalize";
        default: return "?";
    }
}

void Game::updateLoading() {
    if (m_loadingPhase == LOAD_NONE || m_loadingPhase == LOAD_DONE) return;

    // One line the first time each phase is entered.
    static int lastLogged = -1;
    if ((int)m_loadingPhase != lastLogged) {
        lastLogged = (int)m_loadingPhase;
        logHeapAt(loadPhaseName((int)m_loadingPhase));
    }

    // WHAT THE LOADING SCREEN IS ACTUALLY DOING WHEN IT STOPS.
    //
    // The bar is stepped one phase per frame, so a phase that takes seconds
    // takes them with no frame presented and the percentage frozen at whatever
    // the LAST completed phase left on screen -- which is why the reported
    // stall is at "82%" while the work belongs to the phase after it. Only the
    // heap was ever reported here, so how long each phase took was the one
    // thing the log could not say.
    //
    // Anything past a tenth of a second says so now. That is a stutter on a
    // desktop and a visible freeze in a browser, where this loop is the
    // browser's main thread and nothing repaints until the phase returns.
    struct PhaseTimer {
        const char* name;
        std::chrono::steady_clock::time_point t0;
        ~PhaseTimer() {
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t0).count();
            if (ms >= 100.0) {
                printf("[LOAD] %-28s %7.0f ms\n", name, ms);
                fflush(stdout);
            }
        }
    } phaseTimer{loadPhaseName((int)m_loadingPhase), std::chrono::steady_clock::now()};

    switch (m_loadingPhase) {
        case LOAD_ODM_SAVE: {
            setLoadingProgress(0.03f, "Extracting map from save...");
            std::vector<uint8_t> odmData = SaveManager::extractODM(m_loadingSavePath);
            if (odmData.empty()) {
                LoadLog() << "  Failed to extract .odmap from " << m_loadingSavePath << std::endl;
                m_loadError = "That save file has no map inside it, or could not "
                              "be read:\n" + m_loadingSavePath;
                m_loadingFailed = true;
                m_loadingPhase = LOAD_DONE;
                hideLoadingScreen();
                return;
            }
            m_loadingTempOdm = m_loadingSavePath + ".tmp.odmap";
            {
                std::ofstream out(m_loadingTempOdm, std::ios::binary);
                if (!out) {
                    LoadLog() << "  Failed to write temp .odmap" << std::endl;
                    m_loadError = "The map could not be unpacked from the save. "
                                  "The game could not write to:\n" + m_loadingTempOdm;
                    m_loadingFailed = true;
                    m_loadingPhase = LOAD_DONE;
                    hideLoadingScreen();
                    return;
                }
                out.write(reinterpret_cast<const char*>(odmData.data()), odmData.size());
            }
            m_loadingOdmPath = m_loadingTempOdm;
            m_loadingPhase = LOAD_ODM;
            break;
        }
        case LOAD_ODM: {
            setLoadingProgress(0.04f, "Loading map data...");
            // THE ONE PHASE WITH NOWHERE TO PUT A PUMP. Every other heavy phase
            // is a loop over the raster or the country list, so it can yield
            // from inside; this one is a zip walk and then two stb_image
            // decodes of an 8192x4096 PNG -- single opaque calls, seconds each,
            // with no iteration of ours to hang a pump on. On the web that made
            // it the one part of loading that still looped a fragment after
            // every other phase had been fixed.
            //
            // So it is bracketed instead: silence for the decode, music for the
            // rest of the load. See Audio::BlockingCall.
            //
            // The scope ENDS ABOVE the failure branch, and that placement is
            // the point: the branch returns, and a suspend still held at that
            // return would outlive the load and silence the rest of the
            // session.
            bool odmOk;
    {
        Audio::BlockingCall quiet;
        odmOk = loadFromODM(m_loadingOdmPath);
        if (!odmOk) {
            std::string dir = m_loadingOdmPath.substr(0, m_loadingOdmPath.find_last_of('/') + 1);
            if (dir.empty()) dir = m_dataDir;
            odmOk = loadFromFiles();
        }
    }
    if (!odmOk) {
        // The one that a player actually hits. loadFromODM() failing means the
        // .odmap could not be opened or parsed, and loadFromFiles() cannot
        // rescue it in a shipped copy: it reads loose JSON that is not
        // packaged, so it only ever succeeds in a working tree.
#if defined(__EMSCRIPTEN__)
        // ON THE WEB THIS IS A DOWNLOAD, NOT A FILE.
        //
        // Scenarios are excluded from the preload and fetched at the moment
        // one is opened -- see odEnsureAsset() and the --exclude-file rules in
        // CMakeLists.txt -- so the only two ways to arrive here are a request
        // that did not come back and a deployment that uploaded the page
        // without the data/ directory beside it.
        //
        // The message below used to be the desktop one, and it named neither:
        // it blamed security software and told the player to check the game's
        // data folder, which in a browser does not exist. It also ran off both
        // sides of a phone screen, so the path -- the one part that says WHICH
        // world -- was the part that could not be read. See the banner in
        // Game_Menus.cpp, which now wraps.
        const std::string url = (!m_loadingOdmPath.empty() && m_loadingOdmPath[0] == '/')
                              ? m_loadingOdmPath.substr(1) : m_loadingOdmPath;
        m_loadError = "This world could not be downloaded:\n" + url +
                      "\n\nThe connection may have dropped, or this copy of the "
                      "game may have been put online without its data folder "
                      "next to the page. Try again.";
        // "Try again" has to mean something. odEnsureAsset remembers a failure
        // for the rest of the session so a per-frame caller cannot spin on a
        // 404, and that is the wrong answer for a world the player asked for:
        // without this, every later attempt returned the cached no without
        // touching the network, and the second press behaved exactly like the
        // first however good the connection had become.
        odForgetAsset(m_loadingOdmPath);
        LoadLog() << "[load] scenario download failed: " << url << std::endl;
#else
        m_loadError = "This map could not be loaded:\n" + m_loadingOdmPath +
                      "\n\nThe file may be missing, incomplete or blocked by "
                      "security software. Check that the game's data folder is "
                      "intact.";
#endif
        m_loadingFailed = true;
        m_loadingPhase = LOAD_DONE;
        hideLoadingScreen();
        return;
    }
    // Reload countries from individual file to override .odmap's baked-in -99 ISO codes
    std::string countriesPath = m_dataDir + "countries.json";
    m_countries.load(countriesPath);
    m_loadingPhase = LOAD_GAME_DATA_RESOURCES;
            break;
        }
        case LOAD_GAME_DATA_RESOURCES: {
            setLoadingProgress(0.15f, "Loading resources...");
            // Always load step 1 - ODM may have resources but policies/etc are in JSON files
            loadGameDataStep1();
            m_loadingPhase = LOAD_GAME_DATA_OTHER;
            break;
        }
        case LOAD_GAME_DATA_OTHER: {
            setLoadingProgress(0.30f, "Loading game data...");
            printf("[LOAD] LOAD_GAME_DATA_OTHER: m_relations.size=%zu\n", m_relations.size());
            // Always load step 2 - relations may be in ODM but policies/ships/etc are in JSON files
            loadGameDataStep2();
            // ── AND THE MAP'S OWN SCRIPTS ──
            //
            // The synchronous loader has run these since map scripting
            // existed, in loadGameData(). This state machine -- the path
            // every ordinary "start a new game" takes -- never did, so
            // m_scriptEngine stayed null, tick() had nothing to tick, and a
            // map's scripts simply did not run in normal play. Not noticed
            // because the shipped maps carry none, and the one path that DID
            // run them is the one the editor's preview uses.
            runMapScripts();
            m_loadingPhase = LOAD_INIT_RENDERER;
            break;
        }
        case LOAD_INIT_RENDERER: {
            setLoadingProgress(0.40f, "Initializing renderer...");
            // Free the previous world's renderer — each one holds full-map
            // textures, so leaking it per load exhausts GPU memory (fatal for
            // long AI training runs that reload dozens of maps).
            if (m_renderer) { delete m_renderer; m_renderer = nullptr; }
            m_renderer = new MapRenderer(m_screenW, m_screenH,
                                         m_landSea.getWidth(), m_landSea.getHeight());
            if (m_renderer) {
                m_renderer->setDpiScale(pointerScale());
                // Only the drawn borders and the selection glow read this raster;
                // province centres no longer depend on it (buildProvinceData).
                if (!m_agentLoad && !m_headless)
                    m_renderer->computeBorderTexture(m_provinces);
                // The sky this map carries, if it carries one. A map with no
                // sky.json keeps the Earth-like defaults, which is every map
                // written before the globe existed -- so this must never be a
                // reason a map fails to load.
                {
                    GlobeView::Sky sky;
                    GlobeView::Night night;
                    if (skyfile::load(m_dataDir + "sky.json", sky, night))
                        LoadLog() << "  sky.json applied" << std::endl;
                    m_renderer->setSky(sky);
                    m_renderer->setNight(night);
                    }
                m_renderer->setFallbackFont(m_gameFont);
                m_renderer->setModEffects(&m_modEffects);
            }
            m_loadingPhase = LOAD_BUILD_POP;
            break;
        }
        case LOAD_BUILD_POP: {
            setLoadingProgress(0.50f, "Building population data...");
            buildPopulationLookups();
            m_loadingPhase = LOAD_GEN_RESOURCE_TEXTURES;
            break;
        }
        case LOAD_GEN_RESOURCE_TEXTURES: {
            // NOTHING IS ALLOCATED HERE ANY MORE.
            //
            // This phase used to build four map-sized things up front: the
            // resource buffer and its texture, and the claims buffer and its
            // texture. At 8192x4096 that is 128 MB apiece, and the heap went
            // from 783 MB to 1427 MB across this one step -- which is where an
            // iPhone's tab was killed, every time, having got through every
            // other phase.
            //
            // A player who never opens the Resources or Claims view never
            // needs any of it, and one who does can wait the fraction of a
            // second it takes to build then. They are colour tables now; see
            // generateResourceTexture() and generateClaimsTexture().
            m_loadingPhase = LOAD_GEN_ICONS;
            break;
        }
        case LOAD_GEN_ICONS: {
            setLoadingProgress(0.82f, "Generating icons...");
            if (!m_agentLoad) generateIcons();
            m_loadingPhase = LOAD_BUILD_PROV_DATA;
            break;
        }
        case LOAD_BUILD_PROV_DATA: {
            setLoadingProgress(0.88f, "Building province data...");
            if (m_renderer) {
                m_renderer->buildProvinceData(m_provinces, m_provinceCenters, m_provinceRadius);
            }
            {
                std::unordered_map<int, Vector2> sums;
                std::unordered_map<int, int> cnts;
                for (auto& [pid, pc] : m_provinceCenters) {
                    auto* p = m_provinces.getProvinceById(pid);
                    if (p && p->countryId > 0) {
                        sums[p->countryId].x += pc.x;
                        sums[p->countryId].y += pc.y;
                        cnts[p->countryId]++;
                    }
                }
                for (auto& [cid, s] : sums)
                    m_countryCenters[cid] = {s.x / cnts[cid], s.y / cnts[cid]};
            }
            m_loadingPhase = LOAD_COMPUTE_LABELS;
            break;
        }
        case LOAD_COMPUTE_LABELS: {
            setLoadingProgress(0.90f, "Computing country labels...");
            // NOT skipped on an agent load: besides the labels, this builds
            // m_provinceNeighbors, the adjacency graph the turn logic and the
            // AI's legal menus read. Skipping it removed fort, reinforce and
            // every diplomatic action from the menus.
            computeCountryLabels();
            if (m_renderer) {
                m_renderer->setCountryLabels(&m_countryLabels);
                m_renderer->setMaxZoom(m_config.maxZoom);
                m_renderer->setDebugMode(m_config.debugMode);
            }
            if (!m_agentLoad) rebuildFlags();
            if (m_renderer) m_renderer->setCountryFlags(&m_countryFlags);
            m_loadingPhase = LOAD_CREATE_SAVE;
            break;
        }
        case LOAD_CREATE_SAVE: {
            setLoadingProgress(0.95f, "Creating save file...");
            if (m_loadingShouldCreateSave && !m_loadingWorldName.empty()) {
                // Network games live apart from singleplayer worlds. They are
                // not interchangeable -- a multiplayer save is one machine's
                // view of a game somebody else is the authority for, and
                // loading one from Load World would look like a normal world
                // and behave like nothing at all.
                std::string saveDir = m_mpLoad != MpLoad::None
                    ? m_dataDir + "saves/multiplayer/"
                    : m_dataDir + "saves/";
                std::error_code mkec;
                std::filesystem::create_directories(saveDir, mkec);
                std::string worldName = m_loadingWorldName;
                std::string savePath = saveDir + worldName + ".odsv";
                struct stat chkStat;
                std::string baseName = worldName;
                int suffix = 1;
                while (stat(savePath.c_str(), &chkStat) == 0) {
                    worldName = baseName + " (" + std::to_string(suffix) + ")";
                    savePath = saveDir + worldName + ".odsv";
                    suffix++;
                }

                const std::string odmBytes = odFile::readAll(m_loadingOdmPath);
                std::vector<uint8_t> odmData(odmBytes.begin(), odmBytes.end());

                time_t now = time(nullptr);
                struct tm* tmLocal = localtime(&now);
                char ts[64];
                strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", tmLocal);
                std::string timestamp = ts;

                // Fog: the starting atlas, and turn 0's view, before the first save.
                fogBeginWorld();
                recomputeFog();
                SaveMetadata meta;
                meta.saveName = worldName;
                meta.version = GAME_VERSION;
                meta.created = timestamp;
                meta.lastPlayed = timestamp;
                meta.turnCount = 0;
                meta.provinceCount = (int)m_provincePopulations.size();
                meta.fogOfWar = m_fogOfWar;
                meta.campaignId = m_mapCampaignId;
                // A fog world is sealed on disk where this build can (see SaveManager).
                if (meta.fogOfWar) meta.sealSalt = SaveManager::newSealSalt();
                meta.shipCount = (int)m_ships.size();
                for (auto& [cid, c] : m_countries.getAll())
                    meta.countryTreasuries[cid] = c.treasury;

                m_currentSavePath = savePath;
                if (SaveManager::createSave(m_currentSavePath,
                        std::string(odmData.begin(), odmData.end()), meta)) {
                    m_autoCreatedSave = true;
                    m_unsavedChanges = false;
                    m_turnCount = 0;
                    // Write initial state.json snapshot (turn 0, no pending orders yet)
                    {
                        std::vector<std::pair<std::string, std::string>> rebelFiles;
                        for (auto& [cid2, svg] : m_rebelFlagSvgs)
                            rebelFiles.push_back({"rebellion/" + std::to_string(cid2) + ".svg", svg});
                        // Persist the rebel countries themselves, not just their flags —
                        // otherwise their provinces reload as ownerless limbo.
                        { std::string rj = buildRebelsJson(); if (!rj.empty()) rebelFiles.push_back({"rebels.json", rj}); }
                        SaveManager::writeState(m_currentSavePath, saveStateJson(), rebelFiles);
                    }
                    LoadLog() << "Auto-created save: " << m_currentSavePath << std::endl;
                }
                m_loadingShouldCreateSave = false;
                m_loadingWorldName.clear();
            }
            m_loadingPhase = LOAD_SAVE_FINALIZE;
            break;
        }
        case LOAD_SAVE_FINALIZE: {
            setLoadingProgress(0.96f, "Replaying save turns...");
            if (!m_loadingSavePath.empty()) {
                m_currentSavePath = m_loadingSavePath;
                m_autoCreatedSave = false;
                try {
                    auto meta = SaveManager::readMetadata(m_loadingSavePath);
                    m_turnCount = meta.turnCount;
                    // A world created with fog stays fogged: the metadata is
                    // enough on its own, and state.json can only add to it.
                    if (meta.fogOfWar) m_fogOfWar = true;
                    // Restore treasuries from save metadata
                    for (auto& [cid, tr] : meta.countryTreasuries) {
                        auto& all = m_countries.getAll();
                        auto it = all.find(cid);
                        if (it != all.end()) it->second.treasury = tr;
                    }
                } catch (...) {
                    m_turnCount = 0;
                }
                m_unsavedChanges = false;

                // The atlas is captured BEFORE the replay: the world is still at
                // turn 0 here, which is the map every country starts out knowing.
                fogBeginWorld();
                bool replayOk = replaySaveTurns(m_loadingSavePath);
                if (!replayOk) {
                    LoadLog() << "  Failed to replay save turns" << std::endl;
                }
                // A save whose state.json is damaged used to take the process
                // with it -- see the note over loadStateJson. It stops the
                // load now and says so, rather than carrying on: state.json IS
                // the pending orders, the claims, the research and the active
                // policies, and a world that opened having quietly dropped all
                // of them is worse than one that refused to open.
                if (m_stateJsonBad) {
                    m_loadError = "This save is damaged and could not be read:\n" +
                                  m_loadingSavePath;
                    m_loadingFailed = true;
                    if (!m_loadingTempOdm.empty()) {
                        std::remove(m_loadingTempOdm.c_str());
                        m_loadingTempOdm.clear();
                    }
                    m_loadingSavePath.clear();
                    m_loadingPhase = LOAD_DONE;
                    hideLoadingScreen();
                    return;
                }
                fogAfterLoad(m_loadingSavePath);
                if (!m_loadingTempOdm.empty()) {
                    std::remove(m_loadingTempOdm.c_str());
                    m_loadingTempOdm.clear();
                }
                m_loadingSavePath.clear();
            }
            m_loadingPhase = LOAD_FINALIZE;
            break;
        }
        case LOAD_FINALIZE: {
            setLoadingProgress(0.98f, "Finalizing...");
            m_screenW = GetScreenWidth();
            m_screenH = GetScreenHeight();
            if (m_renderer) m_renderer->resize(m_screenW, m_screenH);

            // Build list of playable countries (exclude UNC, BLC, and countries with no provinces)
            std::unordered_map<int, int> countryProvCount;
            for (auto& [pid, p] : m_provinces.getAllProvinces()) {
                countryProvCount[p.countryId]++;
            }
            m_playableCountryIds.clear();
            for (auto& [cid, c] : m_countries.getAll()) {
                if (cid == UNC_CID || cid == BLC_CID) continue;
                if (countryProvCount[cid] == 0) continue;
                if (countryWithheldFromPlay(c.isoA3)) continue;
                m_playableCountryIds.push_back(cid);
            }
            // Sort by country name
            std::sort(m_playableCountryIds.begin(), m_playableCountryIds.end(),
                [this](int a, int b) {
                    auto ac = m_countries.getCountry(a);
                    auto bc = m_countries.getCountry(b);
                    if (!ac || !bc) return a < b;
                    return ac->name < bc->name;
                });
            m_playerCountryId = 0;
            m_countrySelectIndex = -1; // -1 = no country selected
            m_countrySelectScroll = 0;

            // Claims on ground the claimant already holds are bookkeeping that
            // cannot mean anything, so they are cleaned up here. Relations are
            // NOT: whatever the map declared is the situation the map wanted.
            dropSelfOwnedClaims();

            // Reset renderer state for country selection mode
            m_renderer->setSelectedProvince(0);
            m_renderer->rebuildSelectionGlow();
            m_renderer->setBlockLeftPan(false);
            m_renderer->setShowClaims(false);
            m_renderer->setShowPopulation(false);
            m_renderer->setShowRelations(false);
            m_renderer->setShowIndustry(false);
            m_renderer->setShowResource(-1);
            m_renderer->setShowCountryNames(true);
            // Zoom out to show the full world
            {
                float worldZ = std::min((float)m_screenW / (float)m_landSea.getWidth(),
                                        (float)m_screenH / (float)m_landSea.getHeight()) * 0.9f;
                m_renderer->flyTo(m_landSea.getWidth() / 2.0f, m_landSea.getHeight() / 2.0f, worldZ, 10.0f);
            }

            LoadLog() << "  Loaded " << m_provinces.getAllProvinces().size() << " provinces, "
                      << m_countries.size() << " countries, "
                      << m_playableCountryIds.size() << " playable" << std::endl;

            // ── THE WORLD IS BUILT; IF IT IS A NEW ONE, IT MAY DIFFER ──
            //
            // Here because this is where the ASYNC door finishes, and that is
            // the door every new world from the menu and from the dedicated
            // server comes through. The synchronous startNewGame has its own
            // call; the flag is one-shot, so whichever arrives first spends it
            // and the other does nothing.
            jitterStartingPolitics();

            setLoadingProgress(1.0f, "Select your country!");
            m_loadingPhase = LOAD_DONE;
            hideLoadingScreen();
            // A multiplayer load ends somewhere else entirely: a host goes back
            // to its lobby, a joiner goes straight into the game as the country
            // the server gave it. Neither wants the country-select screen.
            if (m_mpLoad != MpLoad::None) {
                mpOnWorldLoaded();
                break;
            }
            if (m_loadingShouldCreateSave) {
                // New game: show country selection (no saved player country yet)
                m_currentScreen = SCREEN_COUNTRY_SELECT;
                recordIncomeSnapshot();
            } else {
                // Loaded game: check if a player country was saved
                int savedCid = 0;
                SaveMetadata meta = SaveManager::readMetadata(m_currentSavePath);
                savedCid = meta.playerCountryId;
                if (savedCid > 0 && m_countries.getCountry(savedCid)) {
                    m_playerCountryId = savedCid;
                    // Sync per-country research into global nodes
                    for (auto& n : m_researchNodes)
                        n.researched = hasResearched(n.id, savedCid);
                    LoadLog() << "  Restored player: " << m_countries.getCountry(savedCid)->name << std::endl;
                    fogPlayerChanged();
                } else {
                    // No saved country — prompt user to choose
                    m_playerCountryId = 0;
                    m_currentScreen = SCREEN_COUNTRY_SELECT;
                }
if (m_currentScreen != SCREEN_COUNTRY_SELECT) {
                    // Skip selection, go straight to playing
                    if (m_renderer) {
                        m_renderer->setBlockLeftPan(false);
                        m_renderer->setShowCountryNames(false);
                    }
                    const Country* pc = m_countries.getCountry(m_playerCountryId);
                    LoadLog() << "[DIAG] Entering gameplay as country " << m_playerCountryId
                              << " (" << (pc ? pc->isoA3 : "?") << ")" << std::endl;
                    auto compassIt = m_countryCompass.find(m_playerCountryId);
                    if (compassIt != m_countryCompass.end()) {
                        LoadLog() << "[DIAG]   Compass: econ=" << compassIt->second.economic
                                  << " soc=" << compassIt->second.social << std::endl;
                    } else {
                        LoadLog() << "[DIAG]   NO COMPASS ENTRY!" << std::endl;
                    }
                    m_currentScreen = SCREEN_PLAYING;
                }
            }

            // Quick Start answered the country question on the main menu, so
            // the screen both branches above lead to is the one screen it must
            // not stop on.
            //
            // Keyed on where the load ACTUALLY ended up, not on which branch
            // ran: m_loadingShouldCreateSave is already false by here — the
            // LOAD_CREATE_SAVE phase clears it — so a new game arrives at
            // country select through the "loaded game with no saved country"
            // path, not the new-game one. Testing the outcome covers both and
            // cannot be wrong about which is which.
            //
            // Cleared unconditionally, so a Quick Start that found nothing
            // playable falls back to country select rather than staying armed
            // and choosing a country for the next world opened by hand.
            // How close Quick Start may come. 1.2 shows a compact country
            // (Germany in 1939 is 253x147 px) at about a third of the screen,
            // with its neighbours around it. The old flat 2.5 was twice that
            // again, and showed a border region nobody could place.
            constexpr float kQuickStartMaxZoom = 1.2f;
            // A campaign is played as one country: the map says which, and
            // the Quick Start path below commits and frames it.
            if (!m_mapPlayerIso.empty() && m_currentScreen == SCREEN_COUNTRY_SELECT) {
                m_quickStartPending = true;
                if (m_forcedStartIso.empty()) m_forcedStartIso = m_mapPlayerIso;
            }
            if (m_quickStartPending) {
                m_quickStartPending = false;
                if (m_currentScreen == SCREEN_COUNTRY_SELECT) {
                    const int cid = pickQuickStartCountry();
                    if (cid > 0) {
                        commitPlayerCountry(cid);   // sets SCREEN_PLAYING
                        // The loader framed the whole world for country select.
                        // Nobody choosing their own country needs to be told
                        // where it is; somebody who was handed one does.
                        //
                        // FRAMED FROM THE COUNTRY'S OWN EXTENT, not a constant.
                        // This was a flat 2.5, which is 22x the whole-world
                        // zoom on a 1024x768 window -- so Quick Start, the
                        // first thing a new player clicks, opened on two or
                        // three provinces and a coastline. The one thing that
                        // makes this game worth looking at is that it is the
                        // whole world, and the opening shot hid it.
                        //
                        // THE SPREAD IS THE MIDDLE 80%, NOT THE BOUNDING BOX.
                        // Measured on 1939: a full box puts Britain at
                        // 8049x3091 px and France at 7533x2260, because an
                        // empire's outlying provinces are most of the planet
                        // apart -- so "fit the country" collapsed to the world
                        // view for exactly the countries Quick Start hands
                        // out. Trimming the outer tenth each way leaves France
                        // at 2622x1390 and the USSR at 2497x880, which frame
                        // the country somebody actually plays, while Britain
                        // still opens on the globe because Britain IS global.
                        auto cit = m_countryCenters.find(cid);
                        if (m_renderer && cit != m_countryCenters.end()) {
                            std::vector<float> xs, ys;
                            for (const auto& [pid, prov] : m_provinces.getAllProvinces()) {
                                if (prov.countryId != cid) continue;
                                auto pc = m_provinceCenters.find(pid);
                                if (pc == m_provinceCenters.end()) continue;
                                xs.push_back(pc->second.x);
                                ys.push_back(pc->second.y);
                            }
                            const float worldZ =
                                std::min((float)m_screenW / (float)m_landSea.getWidth(),
                                         (float)m_screenH / (float)m_landSea.getHeight()) * 0.9f;
                            // A country of one province has no spread, and the
                            // clamp below is what decides it. Named so, rather
                            // than left as a constant that is always overridden.
                            float z = kQuickStartMaxZoom;
                            if (xs.size() >= 2) {
                                std::sort(xs.begin(), xs.end());
                                std::sort(ys.begin(), ys.end());
                                auto pct = [](const std::vector<float>& v, float q) {
                                    const float i = (float)(v.size() - 1) * q;
                                    const size_t lo = (size_t)i;
                                    const size_t hi = std::min(lo + 1, v.size() - 1);
                                    return v[lo] + (v[hi] - v[lo]) * (i - (float)lo);
                                };
                                const float ex = pct(xs, 0.90f) - pct(xs, 0.10f);
                                const float ey = pct(ys, 0.90f) - pct(ys, 0.10f);
                                // 1.6x the spread, so the country sits inside
                                // the frame with its neighbours around it -- a
                                // border you cannot see the far side of reads
                                // as nothing at all.
                                if (ex > 0.0f && ey > 0.0f)
                                    z = std::min((float)m_screenW / (ex * 1.6f),
                                                 (float)m_screenH / (ey * 1.6f));
                            }
                            z = std::clamp(z, worldZ, kQuickStartMaxZoom);
                            // Said out loud, because the alternative is reading
                            // three constants and a percentile to work out why
                            // the camera went where it did.
                            LoadLog() << "[QuickStart] framing " << xs.size()
                                      << " province(s) at zoom " << z << " (world "
                                      << worldZ << ", cap " << kQuickStartMaxZoom << ")"
                                      << std::endl;
                            m_renderer->flyTo(cit->second.x, cit->second.y, z, 1.6f);
                        }
                    } else {
                        LoadLog() << "[QuickStart] no playable country on "
                                  << m_newWorldMapPath << " — falling back to "
                                     "country select" << std::endl;
                    }
                }
            }

            // A revert queued from the history screen: the world only just came
            // back up, so this is the first point at which the rewind is safe.
            if (m_pendingRevertTurn >= 0) {
                int t = m_pendingRevertTurn;
                std::string sp = m_pendingRevertSave;
                m_pendingRevertTurn = -1;
                m_pendingRevertSave.clear();
                if (!applyTurnRewind(sp, t))
                    LoadLog() << "  Revert to turn " << t << " failed: "
                              << m_historyStatus << std::endl;
            }

            // Record initial income snapshot
            recordIncomeSnapshot();
            break;
        }
        default:
            break;
    }
}

void Game::setLoadingProgress(float progress, const std::string& status) {
    m_loadingProgress = std::clamp(progress, 0.0f, 1.0f);
    // Translated HERE, at the one place all thirty-three phases pass through,
    // rather than at each of them. The loading screen is the first thing a
    // player sees after picking a language, and it was reading "Initializing
    // renderer..." in English while the menu behind it was not.
    m_loadingStatus = od::i18n::tr(status);

    // Every loading phase announces itself through here, which makes this the
    // one place that reliably sits between two blocks of heavy work. The main
    // loop is not running during those, so without this the music stream is
    // never refilled and stutters its way through the whole loading screen.
    Audio::get().pump();
}

void Game::drawLoadingScreen() {
    if (!m_showLoadingScreen) return;
    drawLoadingContents();
    EndDrawing();
}

// What the screen shows is the theme's: "turn" while a turn is processed, if
// it has one, else "loading" (Game_MenuTheme.cpp has the parts).
void Game::drawLoadingContents() {
    if (!m_loadingTips.empty()) {
        m_tipTimer += GetFrameTime();
        if (m_tipTimer > 5.0f) {   // a new tip every 5 seconds
            m_tipTimer = 0;
            m_currentTipIndex = (m_currentTipIndex + 1) % m_loadingTips.size();
        }
    }
    if (m_menuRt) {
        const bool turn = m_currentScreen == SCREEN_PLAYING && m_menuRt->hasScreen("turn");
        const char* id = turn ? "turn" : "loading";
        // In its own layer, and with no pointer and no clicks: the game is in
        // the middle of something, and a theme's button here must not start
        // anything else.
        if (m_menuRt->hasScreen(id) &&
            m_menuRt->frameLayer(id, GetFrameTime(), Vector2{-1e6f, -1e6f}, false, false, false)) return;
    }
    // No theme, or one without the screen: something to look at all the same.
    const float w = (float)m_screenW, h = (float)m_screenH;
    DrawRectangle(0, 0, m_screenW, m_screenH, {10, 10, 15, 255});
    drawLoadingThrobber({w / 2 - 22, h / 2 - 22, 44, 44}, hexToColor(m_config.accent()));
    DrawText(m_loadingStatus.c_str(), (m_screenW - MeasureText(m_loadingStatus.c_str(), 24)) / 2,
             m_screenH / 2 + 80, 24, WHITE);
    drawLoadingBar({w / 2 - 200, h - 100, 400, 8}, Color{40, 40, 50, 255}, hexToColor(m_config.accent()));
}

// ─── THE INWARD SHADE EVERY COUNTRY CARRIES ───────────────────────────────
//
// A distance field: 0 on a pixel that touches another owner, growing inward.
// generatePoliticalTexture() is the only thing that reads it, as
//
//     float t = std::min(1.0f, m_gradientDist[i] / 60.0f);
//
// so every value of 60 or more is one value to the game, and the field only
// has to be exact below that.
//
// WHY IT IS NOT A BFS ANY MORE. It was, in two copies -- here and in
// rebuildGradientField() -- and the queue was the thing that killed an
// iPhone. Measured on data/STDmaps/map.odmap at 8192x4096, the queue ends
// holding 33,554,432 entries: at eight bytes apiece that is 256 MB, and it is
// asked for in the middle of a load that is already holding 783 MB. An
// iPhone's devlog stops exactly here --
//
//     [MEM]   pop: +gradientDist       heap 783 MB
//     [MEM]   pop: after fill loop     heap 783 MB
//     <tab killed, menu again>
//
// -- with the loading bar still reading 40%, because the bar is drawn at the
// END of the frame that ran the previous phase. The number on screen when a
// load dies names the phase BEFORE the one that died.
//
// Two raster passes instead, forward then backward, over the 8-neighbour
// chamfer mask the BFS was walking anyway (orth 2, diag 3). That is the
// standard sequential distance transform and it is exact for this metric on
// an unobstructed grid, which this is -- nothing here blocks propagation. It
// allocates NOTHING beyond the field itself. Verified against the old BFS on
// the real 8192x4096 map: 0 differing pixels once the min(d, 60) above is
// applied.
//
// The >= 60 test inside relax() is the BFS's own cut, kept: it refused to
// expand out of a pixel that had already reached 60.
//
// OWNERS FROM THE PROVINCES, A ROW AT A TIME. This read a per-pixel owner
// array -- 64 MB kept for the whole session, and kept in step by every
// capture, cession, revolt and script that moved a province. Ownership is per
// province, so a pixel's owner is its province's (the uint16 of
// m_provinceCountryLookup, as that array stored it); three rows of it are all
// the seed test below ever looks at.
// Every pixel with a 4-neighbour of a different province colour -- the only
// pixels that can ever seed the field, because owners differ only where
// provinces do. Province shapes do not change in a game, so this is built
// once per map (a few MB) and each rebuild checks those pixels alone rather
// than all 33.5 million. Scanning the whole province image instead of the old
// per-pixel owner array measured ~195 ms a rebuild against ~160 ms.
static std::vector<uint32_t> odProvinceEdgePixels(const ProvinceMap& pm, int w, int h) {
    std::vector<uint32_t> edges;
    if (const Color* provPixels = (const Color*)pm.getImage().data) {
        // The image is here: compare raw colours, one uint32 a pixel. The fast
        // path, and the only one off mobile.
        const auto* P = reinterpret_cast<const uint32_t*>(provPixels);
        static_assert(sizeof(Color) == 4, "a province pixel is read as one uint32");
        for (int y = 0; y < h; ++y) {
            Audio::get().pump();
            const size_t row = (size_t)y * w;
            for (int x = 0; x < w; ++x) {
                const uint32_t c = P[row + x];
                if ((x > 0     && P[row + x - 1] != c) || (x < w - 1 && P[row + x + 1] != c) ||
                    (y > 0     && P[row - w + x] != c) || (y < h - 1 && P[row + w + x] != c))
                    edges.push_back((uint32_t)(row + x));
            }
        }
        return edges;
    }
    // Compact raster (Risky RAM): no image, read ids. A three-row window so each
    // id is fetched once, not five times, over 33 million pixels.
    std::vector<int> prev(w), cur(w), next(w);
    auto fillRow = [&](std::vector<int>& r, int y) {
        const size_t base = (size_t)y * w;
        for (int x = 0; x < w; ++x) r[x] = pm.idAt(base + x);
    };
    fillRow(cur, 0);
    if (h > 1) fillRow(next, 1);
    for (int y = 0; y < h; ++y) {
        Audio::get().pump();
        const size_t row = (size_t)y * w;
        for (int x = 0; x < w; ++x) {
            const int c = cur[x];
            if ((x > 0     && cur[x - 1] != c) || (x < w - 1 && cur[x + 1] != c) ||
                (y > 0     && prev[x]    != c) || (y < h - 1 && next[x]    != c))
                edges.push_back((uint32_t)(row + x));
        }
        prev.swap(cur);
        cur.swap(next);
        if (y + 2 < h) fillRow(next, y + 2);
    }
    return edges;
}

// ── THE BORDER DISTANCE FIELD ── see map/BorderDistance.h for the passes.
static void odPumpAudio() { Audio::get().pump(); }

// Seeds: a pixel with a 4-neighbour under different ownership, which can
// only be a province-edge pixel. The owner is the province's id put through
// the country lookup, and idAt() returns that id whether the raster is still
// the RGBA image or the compact index -- so this reads the same for a normal
// load and for a Risky-RAM compact one.
static inline uint16_t odOwnerAt(const ProvinceMap& pm, const std::vector<int>& lookup, size_t i) {
    const int pid = pm.idAt(i);
    return (pid > 0 && (size_t)pid < lookup.size()) ? (uint16_t)lookup[(size_t)pid] : (uint16_t)0;
}

static inline bool odIsSeed(const ProvinceMap& pm, const std::vector<int>& lookup,
                            int w, int h, uint32_t i) {
    const int x = (int)(i % (uint32_t)w), y = (int)(i / (uint32_t)w);
    const uint16_t o = odOwnerAt(pm, lookup, i);
    return (x > 0     && odOwnerAt(pm, lookup, i - 1) != o) ||
           (x < w - 1 && odOwnerAt(pm, lookup, i + 1) != o) ||
           (y > 0     && odOwnerAt(pm, lookup, i - (size_t)w) != o) ||
           (y < h - 1 && odOwnerAt(pm, lookup, i + (size_t)w) != o);
}

// The whole field. `edgeBox`, when given, receives each province's edge-pixel
// box (4 ints per pid, for pids the lookup covers), which is what an
// incremental rebuild needs to know where a change of owner can matter.
static void odBuildGradientField(const ProvinceMap& pm, const std::vector<uint32_t>& edges,
                                 const std::vector<int>& lookup,
                                 int w, int h, std::vector<uint8_t>& out,
                                 std::vector<int>* edgeBox = nullptr) {
    const size_t total = (size_t)w * h;
    out.assign(total, 255);
    if (edgeBox) edgeBox->assign(lookup.size() * 4, -1);
    for (uint32_t i : edges) {
        if (odIsSeed(pm, lookup, w, h, i)) out[i] = 0;
        if (edgeBox) {
            const int pid = pm.idAt(i);
            if (pid <= 0 || (size_t)pid >= lookup.size()) continue;
            int* b = &(*edgeBox)[(size_t)pid * 4];
            const int x = (int)(i % (uint32_t)w), y = (int)(i / (uint32_t)w);
            if (b[2] < 0) { b[0] = b[2] = x; b[1] = b[3] = y; continue; }
            b[0] = std::min(b[0], x); b[2] = std::max(b[2], x);
            b[1] = std::min(b[1], y); b[3] = std::max(b[3], y);
        }
    }
    odBorderChamfer(out.data(), w, h, (size_t)w, &odPumpAudio);
}

// HOW FAR A SEED REACHES. A value is a sum of steps of 2 or 3 and is only
// expanded below 60, so nothing above 62 is written and a seed's influence
// ends 31 pixels away. The field at a pixel is the cheapest such path from
// any seed, which stays within that radius of the pixel -- so a pixel's value
// depends only on the seeds within 31 pixels of it. One spare for margin.
static constexpr int kGradientReach = 32;

// Rebuild the field inside [x0,x1]x[y0,y1] only, after owners changed on edge
// pixels inside [cx0,cx1]x[cy0,cy1]. Outside the reach of those pixels no
// seed moved, so nothing changed; inside it, the field is recomputed on a
// window one more reach wider, which holds every seed and path that can
// decide a value in the box -- the same answer the full build gives.
static void odUpdateGradientRegion(const ProvinceMap& pm, const std::vector<uint32_t>& edges,
                                   const std::vector<int>& lookup, int w, int h,
                                   int cx0, int cy0, int cx1, int cy1,
                                   std::vector<uint8_t>& out) {
    const int R = kGradientReach;
    // +1: a pixel's seed status also depends on its 4-neighbours' owners.
    const int bx0 = std::max(0, cx0 - 1 - R), by0 = std::max(0, cy0 - 1 - R);
    const int bx1 = std::min(w - 1, cx1 + 1 + R), by1 = std::min(h - 1, cy1 + 1 + R);
    const int wx0 = std::max(0, bx0 - R), wy0 = std::max(0, by0 - R);
    const int wx1 = std::min(w - 1, bx1 + R), wy1 = std::min(h - 1, by1 + R);
    const int lw = wx1 - wx0 + 1, lh = wy1 - wy0 + 1;
    std::vector<uint8_t> local((size_t)lw * lh, 255);
    // The edge list is in raster order, so each window row's seeds are one
    // contiguous run of it.
    for (int y = wy0; y <= wy1; ++y) {
        const uint32_t lo = (uint32_t)((size_t)y * w + wx0), hi = (uint32_t)((size_t)y * w + wx1);
        auto it = std::lower_bound(edges.begin(), edges.end(), lo);
        for (; it != edges.end() && *it <= hi; ++it)
            if (odIsSeed(pm, lookup, w, h, *it))
                local[(size_t)(y - wy0) * lw + (*it - lo)] = 0;
    }
    odBorderChamfer(local.data(), lw, lh, (size_t)lw, &odPumpAudio);
    for (int y = by0; y <= by1; ++y)
        std::copy_n(&local[(size_t)(y - wy0) * lw + (bx0 - wx0)], bx1 - bx0 + 1,
                    &out[(size_t)y * w + bx0]);
}

void Game::buildPopulationLookups() {
    rebuildIsoIndex(); // countries are final by the time lookups are (re)built
    int maxPid = 0;
    for (auto& [pid, prov] : m_provinces.getAllProvinces())
        if (pid > maxPid) maxPid = pid;
    maxPid = std::max(maxPid, 65534);
    m_provinceCountryLookup.assign(maxPid + 1, 0);
    m_provincePopArray.assign(maxPid + 1, 0);
    m_provinceAreaArray.assign(maxPid + 1, 0.0f);
    m_provinceConquestTurn.clear();
    m_conqueredProvincePrevOwner.clear();
    m_provinceOccupationAnger.clear();
    for (auto& [pid, prov] : m_provinces.getAllProvinces()) {
        m_provinceCountryLookup[pid] = prov.countryId;
        auto it = m_provincePopulations.find(pid);
        if (it != m_provincePopulations.end())
            m_provincePopArray[pid] = it->second;
    }
    rebuildCountryProvinceIndex();

    // Build per-pixel country array and country pixel lists for fast updates
    const Image& provImg = m_provinces.getImage();
    int w = provImg.width;
    int h = provImg.height;
    int totalPixels = w * h;
    const auto* srcPixels = (const Color*)provImg.data;
    if (!m_provinces.hasPixels()) totalPixels = 0;

    // Checkpoints INSIDE the phase, not just at its edges.
    //
    // The phase boundaries said the heap went 783 -> 1104 MB across this
    // function and that a phone died somewhere in between. That is not enough
    // to know what to cut: one of these four is the one that crosses the
    // line. Reporting after each says which, and therefore what the device's
    // actual ceiling is.
    logHeapAt("  pop: before arrays");
    // The distance field is all this function builds that only the screen
    // reads. An agent load leaves it empty, and every later writer checks
    // (generatePoliticalTexture, rebuildGradientField).
    // Nor does a dedicated server build it: 32 MB at 8192x4096 for shading
    // nobody will ever see, on a free host with 512 MB to its name.
    const bool paint = !m_agentLoad && !m_headless;
    if (paint) m_gradientDist.assign(totalPixels, 255);
    else std::vector<uint8_t>().swap(m_gradientDist);
    logHeapAt("  pop: +gradientDist");

    int maxCid = 0;
    for (auto& [cid, c] : m_countries.getAll())
        if (cid > maxCid) maxCid = cid;
    // These two per-pixel index maps are rebuilt from scratch by the loop
    // below. On the async (training) reload path nothing else clears them, and
    // province/country IDs repeat across maps — so without clearing, each map
    // load APPENDS its pixels onto the previous map's lists. That is a
    // ~100 MB-per-map leak that OOM-kills long training runs (the crash after a
    // dozen map rotations). Clear both before repopulating.
    m_provincePixels.clear();
    m_coastalCache.clear();   // answers belong to the map that is going away
    m_portAnchorCache.clear();
    m_countryPixelCount.assign(maxCid + 1, 0);   // see Game.h
    m_provinceBounds.assign(m_provinceAreaArray.size(), PixelBox{});
    m_countryRelationColors.assign(maxCid + 1, Color{80, 80, 80, 255});

    // ── TRUE AREA, ONE ROW-WEIGHT AT A TIME ──
    //
    // The map is equirectangular, so every pixel in a row covers the same
    // ground and rows differ by cos(latitude). Precomputed per row -- 4096
    // cosines rather than 33 million -- and the row advances on a compare
    // rather than an `i / w` division per pixel, because this loop runs once
    // per world load on phones as well as desktops.
    //
    // Filled HERE and not in rebuildOwnershipPixels, which walks the same
    // raster after a save or a host moves provinces between owners: a province
    // covers the same ground whoever holds it, so area is a property of the map
    // and is computed once with the map. See m_provinceAreaArray.
    std::vector<float> rowWeight((size_t)std::max(0, h), 0.0f);
    // In full-resolution pixels whatever the raster was loaded at: a reduced
    // world (RasterScale.h) has div^2 fewer pixels, and area feeds the economy.
    const double areaScale = (double)odmap::rasterDivisor() * (double)odmap::rasterDivisor();
    for (int y = 0; y < h; ++y) {
        const double lat = 90.0 - ((double)y + 0.5) * (180.0 / (double)h);
        rowWeight[(size_t)y] = (float)(areaScale * std::cos(lat * 3.14159265358979323846 / 180.0));
    }
    int areaRow = 0, areaRowEnd = w;
    float areaRowW = (h > 0) ? rowWeight[0] : 0.0f;

    for (int i = 0; i < totalPixels; ++i) {
        // Once a raster row's worth. Same reason as the scans in MapRenderer:
        // this is a full-map pass and nothing refills the music while it runs.
        if ((i & 8191) == 0) Audio::get().pump();
        if (i >= areaRowEnd && areaRow + 1 < h) {
            ++areaRow;
            areaRowEnd += w;
            areaRowW = rowWeight[(size_t)areaRow];
        }
        // idAt, not srcPixels: on a dedicated server the image was never
        // decoded (ProvinceMap::loadCompactFromMemory), only its index.
        int pid = m_provinces.idAt((size_t)i);
        int cid = 0;
        if (pid > 0 && (size_t)pid < m_provinceCountryLookup.size())
            cid = m_provinceCountryLookup[pid];
        if (pid > 0 && (size_t)pid < m_provinceAreaArray.size()) {
            m_provinceAreaArray[pid] += areaRowW;
            PixelBox& b = m_provinceBounds[(size_t)pid];
            const int y = areaRow, x = i - (areaRowEnd - w);
            b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x);
            b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y);
        }
        if (cid > 0 && cid <= maxCid) ++m_countryPixelCount[(size_t)cid];

        // m_provincePixels is NOT filled here any more: it is one int per map
        // pixel -- 128 MB -- and only the claims overlay reads it. Built on
        // first use instead; see ensureProvincePixels().
    }

    logHeapAt("  pop: after fill loop");

    if (!paint) return;          // the rest is the political texture

    m_provinceEdgePixels = odProvinceEdgePixels(m_provinces, w, h);
    buildGradientFieldFull();

    // ONE guard around all three, not one each. Two full-map uploads and a
    // third pass inside generatePoliticalTexture() run back to back with
    // nothing between them, and the bracket nests -- so this is a single
    // suspend and resume rather than three, which is one gap in the music
    // instead of three.
    {
        Audio::BlockingCall quiet;

        // The population overlay is built the first time it is asked for --
        // see resetPopulationTable(). It is a colour table over the province
        // id texture, and a player who never opens the view never builds either.

        // Apply gradient to political texture immediately (not just after turn processing)
        generatePoliticalTexture();
    }
}

// ── Live province morph (mode A: reshape only) ──────────────────────────────
size_t Game::morphProvince(int targetId, const std::vector<uint32_t>& pixels,
                           MorphBorders borders) {
    const Province* target = m_provinces.getProvinceById(targetId);
    if (!target || pixels.empty() || !m_provinces.hasPixels()) return 0;
    const int targetCid = target->countryId;
    const size_t total = (size_t)m_provinces.getWidth() * (size_t)m_provinces.getHeight();

    // Filter the request: never repaint a pixel that is already the target or is
    // sea (id 0 -- claiming ocean is a land/sea change, out of scope here), and
    // honour the border rule. Done up front so the rebuild only runs when the
    // raster actually changed.
    std::vector<uint32_t> claim;
    claim.reserve(pixels.size());
    for (uint32_t i : pixels) {
        if ((size_t)i >= total) continue;
        const int cur = m_provinces.idAt((size_t)i);
        if (cur == targetId || cur <= 0) continue;
        if (borders == MorphBorders::Keep) {
            const int curCid = ((size_t)cur < m_provinceCountryLookup.size())
                                   ? m_provinceCountryLookup[(size_t)cur] : 0;
            if (curCid != targetCid) continue;      // another country's ground: left alone
        }
        claim.push_back(i);
    }
    if (claim.empty()) return 0;
    if (!m_provinces.paintPixels(claim.data(), claim.size(), targetId)) return 0;
    recordMapEdit(/*kind=*/0, targetId, claim);   // persist + sync; see applyTurnDelta
    rebuildMorphedGeometry();
    return claim.size();
}

void Game::recordMapEdit(uint8_t kind, int target, std::vector<uint32_t> px) {
    if (px.empty()) return;
    std::sort(px.begin(), px.end());
    px.erase(std::unique(px.begin(), px.end()), px.end());
    MapEditDelta e;
    e.kind = kind;
    e.target = target;
    for (size_t i = 0; i < px.size();) {
        const uint32_t start = px[i];
        uint32_t len = 1;
        while (i + 1 < px.size() && px[i + 1] == px[i] + 1) { ++i; ++len; }
        e.runs.emplace_back(start, len);
        ++i;
    }
    m_pendingMapEdits.push_back(std::move(e));
}

// PERFORMANCE: this is a full-map re-derivation (several O(W*H) passes), run
// once per morph. That is correct and fine for the infrequent event a map edit
// is -- and replayed edits already coalesce to ONE call per turn in
// applyTurnDelta. A region-local version would need every per-province
// aggregate below (areas, bounds, edge pixels, centres, adjacency) updated for
// just the affected provinces: areas and pixel counts fall out of the claimed
// pixels' old/new ids, but bounds can SHRINK and adjacency/centres can change
// outside the edited rect, so each needs an affected-province rescan, not a
// rect rescan. Left as a measured optimisation, not a guessed one.
void Game::rebuildMorphedGeometry() {
    const int w = m_provinces.getWidth(), h = m_provinces.getHeight();
    const size_t total = (size_t)std::max(0, w) * (size_t)std::max(0, h);
    if (total == 0) return;

    // Area / bounds / per-country pixel counts: reset and re-accumulate from the
    // raster. A reshape never changes a province's OWNER (pid -> cid), so the
    // ownership lookup is reused rather than rebuilt. Mirrors the geometry half
    // of buildPopulationLookups, but touches no population/conquest state.
    if (!m_provinceAreaArray.empty())
        std::fill(m_provinceAreaArray.begin(), m_provinceAreaArray.end(), 0.0f);
    for (auto& b : m_provinceBounds) b = PixelBox{};
    m_sheetOverlayBuf.clear();
    if (!m_countryPixelCount.empty())
        std::fill(m_countryPixelCount.begin(), m_countryPixelCount.end(), 0);

    std::vector<float> rowWeight((size_t)std::max(0, h), 0.0f);
    // In full-resolution pixels whatever the raster was loaded at: a reduced
    // world (RasterScale.h) has div^2 fewer pixels, and area feeds the economy.
    const double areaScale = (double)odmap::rasterDivisor() * (double)odmap::rasterDivisor();
    for (int y = 0; y < h; ++y) {
        const double lat = 90.0 - ((double)y + 0.5) * (180.0 / (double)h);
        rowWeight[(size_t)y] = (float)(areaScale * std::cos(lat * 3.14159265358979323846 / 180.0));
    }
    for (size_t i = 0; i < total; ++i) {
        if ((i & 8191) == 0) Audio::get().pump();
        const int pid = m_provinces.idAt(i);
        if (pid <= 0 || (size_t)pid >= m_provinceAreaArray.size()) continue;
        const int y = (int)(i / (size_t)w), x = (int)(i % (size_t)w);
        m_provinceAreaArray[(size_t)pid] += rowWeight[(size_t)y];
        PixelBox& b = m_provinceBounds[(size_t)pid];
        b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x);
        b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y);
        const int cid = ((size_t)pid < m_provinceCountryLookup.size())
                            ? m_provinceCountryLookup[(size_t)pid] : 0;
        if (cid > 0 && (size_t)cid < m_countryPixelCount.size()) ++m_countryPixelCount[(size_t)cid];
    }

    // Geometry-dependent on-demand caches: drop so they rebuild when next asked.
    m_provincePixels.clear();
    m_coastalCache.clear();
    m_portAnchorCache.clear();
    // The fog world is rebuilt from the live neighbour/centre/owner caches on
    // every recompute, so it tracks a reshape for free -- except m_fogCoastal,
    // which is built once and size-gated. A changed coastline makes it stale, so
    // drop it here and the next fog build repopulates it.
    m_fogCoastal.clear();

    // Edge pixels feed the border-glow distance field; flag it dirty so
    // rebuildGradientField redraws it from the moved borders.
    m_provinceEdgePixels = odProvinceEdgePixels(m_provinces, w, h);
    m_gradientDirty = true;

    // Centres/radii, adjacency, and the GPU layers the reshape invalidated.
    if (m_renderer) {
        m_renderer->buildProvinceData(m_provinces, m_provinceCenters, m_provinceRadius);
        m_renderer->setProvinceIndex(m_provinces);
        if (!m_headless) m_renderer->computeBorderTexture(m_provinces);
    }
    computeCountryLabels();        // rebuilds m_provinceNeighbors + label placement
    rebuildGradientField();        // consumes m_gradientDirty
    generatePoliticalTexture();    // recolour the board over the new shapes

    // NOTE: fog-of-war worlds keep per-province geometry arrays (owner/
    // neighbours/centres/coastal, indexed by pid) that a morph also invalidates;
    // refreshing those is handled when morph is wired into the fog/MP path.
}

std::vector<uint32_t> Game::rasterizeMapPath(const std::string& d) const {
    const int W = m_provinces.getWidth(), H = m_provinces.getHeight();
    std::vector<uint32_t> out;
    if (W <= 0 || H <= 0 || d.empty()) return out;

    // ── Parse the path (lon/lat degrees) into closed subpaths ──
    struct Pt { float lon, lat; };
    std::vector<std::vector<Pt>> subpaths;
    std::vector<Pt> cur;
    float px = 0, py = 0, startx = 0, starty = 0;    // in degrees
    size_t i = 0;
    auto skipsep = [&] {
        while (i < d.size() && (std::isspace((unsigned char)d[i]) || d[i] == ',')) ++i;
    };
    auto readNum = [&](float& v) -> bool {
        skipsep();
        size_t j = i;
        if (j < d.size() && (d[j] == '+' || d[j] == '-')) ++j;
        bool any = false;
        while (j < d.size() && (std::isdigit((unsigned char)d[j]) || d[j] == '.')) { ++j; any = true; }
        if (j < d.size() && (d[j] == 'e' || d[j] == 'E')) {
            ++j;
            if (j < d.size() && (d[j] == '+' || d[j] == '-')) ++j;
            while (j < d.size() && std::isdigit((unsigned char)d[j])) ++j;
        }
        if (!any) return false;
        v = std::strtof(d.substr(i, j - i).c_str(), nullptr);
        i = j;
        return true;
    };
    char cmd = 0;
    while (i < d.size()) {
        skipsep();
        if (i >= d.size()) break;
        if (std::isalpha((unsigned char)d[i])) { cmd = d[i]; ++i; }     // else: implicit repeat
        const bool rel = std::islower((unsigned char)cmd) != 0;
        const char C = (char)std::toupper((unsigned char)cmd);
        if (C == 'M' || C == 'L') {
            float x, y;
            if (!readNum(x) || !readNum(y)) break;
            if (rel) { x += px; y += py; }
            if (C == 'M') {
                if (!cur.empty()) { subpaths.push_back(cur); cur.clear(); }
                startx = x; starty = y;
                cmd = rel ? 'l' : 'L';                 // extra pairs after M are L
            }
            px = x; py = y; cur.push_back({x, y});
        } else if (C == 'H') {
            float x; if (!readNum(x)) break; if (rel) x += px; px = x; cur.push_back({x, py});
        } else if (C == 'V') {
            float y; if (!readNum(y)) break; if (rel) y += py; py = y; cur.push_back({px, y});
        } else if (C == 'C') {
            // Cubic bezier, flattened to a FIXED number of segments so the same
            // path rasterises to the same pixels on every client and replay.
            float x1, y1, x2, y2, x, y;
            if (!readNum(x1) || !readNum(y1) || !readNum(x2) || !readNum(y2) ||
                !readNum(x) || !readNum(y)) break;
            if (rel) { x1 += px; y1 += py; x2 += px; y2 += py; x += px; y += py; }
            constexpr int N = 16;
            const float p0x = px, p0y = py;
            for (int s = 1; s <= N; ++s) {
                const float t = (float)s / N, u = 1.0f - t;
                cur.push_back({ u*u*u*p0x + 3*u*u*t*x1 + 3*u*t*t*x2 + t*t*t*x,
                                u*u*u*p0y + 3*u*u*t*y1 + 3*u*t*t*y2 + t*t*t*y });
            }
            px = x; py = y;
        } else if (C == 'Q') {
            float x1, y1, x, y;
            if (!readNum(x1) || !readNum(y1) || !readNum(x) || !readNum(y)) break;
            if (rel) { x1 += px; y1 += py; x += px; y += py; }
            constexpr int N = 16;
            const float p0x = px, p0y = py;
            for (int s = 1; s <= N; ++s) {
                const float t = (float)s / N, u = 1.0f - t;
                cur.push_back({ u*u*p0x + 2*u*t*x1 + t*t*x,
                                u*u*p0y + 2*u*t*y1 + t*t*y });
            }
            px = x; py = y;
        } else if (C == 'Z') {
            if (!cur.empty()) { cur.push_back({startx, starty}); subpaths.push_back(cur); cur.clear(); }
            px = startx; py = starty;
        } else {
            break;     // unsupported command (curves etc.): stop rather than loop
        }
    }
    if (!cur.empty()) subpaths.push_back(cur);
    if (subpaths.empty()) return out;

    // ── Scanline even-odd fill in map-pixel space ──
    auto toPx = [&](const Pt& p) {
        // Wrap longitude into [-180,180) so a path may use continuous coordinates
        // across the dateline for its vertices (e.g. 185 reads as -175). A single
        // FILLED shape should still not straddle +-180 -- author it as two paths,
        // one per side -- because the scanline fill does not wrap a span around
        // the map edge.
        float lon = std::fmod(p.lon + 180.0f, 360.0f);
        if (lon < 0.0f) lon += 360.0f;
        lon -= 180.0f;
        return Vector2{ (lon + 180.0f) / 360.0f * (float)W,
                        (90.0f - p.lat) / 180.0f * (float)H };
    };
    std::vector<std::vector<Vector2>> polys;
    float minY = 1e30f, maxY = -1e30f;
    for (auto& sp : subpaths) {
        if (sp.size() < 2) continue;
        std::vector<Vector2> poly; poly.reserve(sp.size());
        for (auto& p : sp) {
            Vector2 q = toPx(p);
            poly.push_back(q);
            minY = std::min(minY, q.y); maxY = std::max(maxY, q.y);
        }
        polys.push_back(std::move(poly));
    }
    if (polys.empty()) return out;
    const int y0 = std::max(0, (int)std::floor(minY));
    const int y1 = std::min(H - 1, (int)std::ceil(maxY));
    std::vector<float> xs;
    for (int y = y0; y <= y1; ++y) {
        const float yc = (float)y + 0.5f;
        xs.clear();
        for (auto& poly : polys) {
            const size_t n = poly.size();
            for (size_t k = 0; k < n; ++k) {
                const Vector2& a = poly[k];
                const Vector2& b = poly[(k + 1) % n];
                if ((a.y <= yc && b.y > yc) || (b.y <= yc && a.y > yc))
                    xs.push_back(a.x + (yc - a.y) / (b.y - a.y) * (b.x - a.x));
            }
        }
        if (xs.size() < 2) continue;
        std::sort(xs.begin(), xs.end());
        for (size_t k = 0; k + 1 < xs.size(); k += 2) {
            const int xa = std::max(0, (int)std::ceil(xs[k] - 0.5f));
            const int xb = std::min(W - 1, (int)std::floor(xs[k + 1] - 0.5f));
            for (int x = xa; x <= xb; ++x) out.push_back((uint32_t)((size_t)y * (size_t)W + (size_t)x));
        }
    }
    return out;
}

void Game::terrainEdit(const std::vector<uint32_t>& pixels, bool toLand) {
    if (pixels.empty()) return;
    m_landSea.setLand(pixels.data(), pixels.size(), toLand);
    if (!toLand) {
        // Drowned ground belongs to no province, or the political layer paints
        // it in its old owner's colour and the province still counts its area.
        m_provinces.paintPixels(pixels.data(), pixels.size(), 0);
    }
    recordMapEdit(/*kind=*/1, toLand ? 1 : 0, pixels);   // persist + sync
    // rebuildMorphedGeometry re-derives the province-side caches (areas lost to
    // the sea, edge pixels, political recolour) and drops the coastal/port
    // caches, which a changed coastline invalidates.
    rebuildMorphedGeometry();
}

// The inward shading every country carries is a distance field: 0 on a border
// pixel, growing to 60 as you move into the interior. It has to be rebuilt
// whenever a border moves, which before this was only on load, sync and
// replay -- so in a running game the shading kept fading toward borders that
// had been redrawn turns ago.
//
// Rebuilt around the provinces that changed hands, or in full when the raster
// itself changed. Still far too expensive per frame, which is why the caller
// checks m_gradientDirty first.
void Game::buildGradientFieldFull() {
    const int w = m_provinces.getWidth(), h = m_provinces.getHeight();
    const std::vector<int>& owners = displayOwners();
    odBuildGradientField(m_provinces, m_provinceEdgePixels, owners, w, h, m_gradientDist,
                         &m_gradientBasis.edgeBox);
    m_gradientBasis.rasterGen = m_provinces.rasterGeneration();
    m_gradientBasis.edgeCount = m_provinceEdgePixels.size();
    m_gradientBasis.owners = owners;
}

void Game::rebuildGradientField() {
    // getWidth / hasPixels, not the image: a compact raster has no image and
    // the field reads ids through idAt() anyway. Testing the image here left a
    // compact world's shading as it was at load -- conquests never re-shaded.
    const int w2 = m_provinces.getWidth(), h2 = m_provinces.getHeight();
    // Between a map being cleared and the next population lookups there is
    // no ownership to shade (this used to test the per-pixel owner array).
    if (m_countryPixelCount.empty() || !m_provinces.hasPixels() || w2 <= 0 || h2 <= 0) return;
    // The field only shades the political layer; an agent load has no field
    // and nothing to shade, and it was a full-raster BFS.
    if (m_gradientDist.empty()) { m_gradientDirty = false; return; }
    // The same field, by the same routine as the load builds it. It was a
    // second copy of the BFS, and this one ran once per TURN -- so the 256 MB
    // queue described above was not a load-time cost, it was a per-turn one.
    if (m_provinceEdgePixels.empty())
        m_provinceEdgePixels = odProvinceEdgePixels(m_provinces, w2, h2);
    // displayOwners(), not the truth: the shading steps down toward every
    // border it is drawn against, so shading from true owners would trace a
    // border the player cannot see. Without fog the two are the same vector.
    const std::vector<int>& owners = displayOwners();

    // ONLY AROUND WHAT MOVED. A turn hands a handful of provinces over, and
    // the full build is two passes over 33 million pixels -- it was 40% of a
    // whole turn on 1939. The basis says what the field was built from; when
    // the raster is the same one, the owners that differ name the provinces
    // whose edges can have moved, and only their reach is rebuilt.
    // OD_GRADIENT_FULL forces the full build; OD_GRADIENT_VERIFY builds both
    // and aborts on any pixel that differs.
    GradientBasis& gb = m_gradientBasis;
    static const bool forceFull = OD_ENV("OD_GRADIENT_FULL") != nullptr;
    static const bool verify = OD_ENV("OD_GRADIENT_VERIFY") != nullptr;
    const bool sameRaster = gb.rasterGen == m_provinces.rasterGeneration() &&
                            gb.edgeCount == m_provinceEdgePixels.size() &&
                            gb.owners.size() == owners.size() &&
                            gb.edgeBox.size() == owners.size() * 4 &&
                            m_gradientDist.size() == (size_t)w2 * h2;
    if (forceFull || !sameRaster) {
        buildGradientFieldFull();
    } else {
        // One box per changed province's edges, then boxes whose windows
        // would overlap merged, so conquests on opposite sides of the world
        // rebuild two small windows rather than one box spanning both. Each
        // window's answer depends only on the raster and the current owners,
        // so they can be rebuilt in any order.
        struct Box { int x0, y0, x1, y1; };
        std::vector<Box> boxes;
        for (size_t pid = 1; pid < owners.size(); ++pid) {
            if ((uint16_t)owners[pid] == (uint16_t)gb.owners[pid]) continue;
            const int* b = &gb.edgeBox[pid * 4];
            if (b[2] < 0) continue;              // no edge pixels: cannot seed
            boxes.push_back({b[0], b[1], b[2], b[3]});
        }
        const int gap = 4 * kGradientReach;
        for (bool merged = true; merged; ) {
            merged = false;
            for (size_t i = 0; i < boxes.size() && !merged; ++i)
                for (size_t j = i + 1; j < boxes.size(); ++j) {
                    Box& A = boxes[i];
                    const Box& B = boxes[j];
                    if (A.x0 - gap > B.x1 || B.x0 - gap > A.x1 ||
                        A.y0 - gap > B.y1 || B.y0 - gap > A.y1) continue;
                    A = {std::min(A.x0, B.x0), std::min(A.y0, B.y0),
                         std::max(A.x1, B.x1), std::max(A.y1, B.y1)};
                    boxes.erase(boxes.begin() + (long)j);
                    merged = true;
                    break;
                }
        }
        long long work = 0;
        for (const Box& b : boxes)
            work += (long long)(b.x1 - b.x0 + 1 + gap) * (b.y1 - b.y0 + 1 + gap);
        // Past a quarter of the map the full build is no slower.
        if (work * 4 > (long long)w2 * h2) {
            buildGradientFieldFull();
        } else {
            for (const Box& b : boxes)
                odUpdateGradientRegion(m_provinces, m_provinceEdgePixels, owners, w2, h2,
                                       b.x0, b.y0, b.x1, b.y1, m_gradientDist);
            gb.owners = owners;
            if (verify) {
                std::vector<uint8_t> full;
                odBuildGradientField(m_provinces, m_provinceEdgePixels, owners, w2, h2, full);
                size_t bad = 0;
                for (size_t i = 0; i < full.size(); ++i) bad += full[i] != m_gradientDist[i];
                fprintf(stderr, "[GRADIENT] incremental, %zu window(s), %.1f%% of the map: %zu pixel(s) differ\n",
                        boxes.size(), 100.0 * (double)work / ((double)w2 * h2), bad);
                if (bad) std::abort();
            }
        }
    }
    m_gradientDirty = false;
    m_borderDistanceSent = false;
}

void Game::generatePoliticalTexture() {
    if (!m_renderer) return;
    const int w = m_provinces.getWidth();
    const int h = m_provinces.getHeight();
    // Borders moved since the field was built, so rebuild it before shading.
    if (m_gradientDirty) rebuildGradientField();
    if ((int)m_gradientDist.size() != w * h) return;   // an agent load draws nothing

    // THE RENDERER PAINTS IT. What goes across is who owns each province,
    // one row of colours per country, and -- when a border moved -- the
    // distance field; MapRenderer::preparePolitical() turns those into the
    // layer on the GPU. This was a 33.5M-pixel pass on the CPU every turn into
    // a 128 MB buffer, uploaded to a texture the Mac's OpenGL kept three
    // copies of.
    //
    // The colours are exactly what that pass computed, by the same code:
    // column d is blendColor(base, t) for a pixel d from a border (or the sea
    // shading for d, on row 0), and column 64 + d the same divided by three --
    // the 1px dark line where a 4-neighbour belongs to another country.
    ensureProvinceIndex();
    // One colour row per distinct owner, row 0 for none. Owner ids are what
    // the old pass kept per pixel (uint16) and are compared as such for the
    // border line; a special id stored as 65534 is why the rows are not
    // simply indexed by it.
    std::vector<uint16_t> owners((size_t)kTableSize, 0), rowOf((size_t)kTableSize, 0);
    //
    // FOG OF WAR: the owner here is the one the PLAYER knows -- truth where they
    // can see, memory where they cannot -- so a conquest out of sight draws no
    // border. A row is keyed by owner AND fog level (0 in sight, 1 seen before,
    // 2 never seen), so fogged land gets its own darker rows. Without fog
    // displayOwners() is the truth and every level is 0: one row per owner,
    // exactly as before.
    const std::vector<int>& known = displayOwners();
    const bool fogView = m_fogOfWar && fogCountry(m_playerCountryId);
    std::vector<uint32_t> rowKey{0};                   // row -> owner | level << 16
    std::unordered_map<uint32_t, uint16_t> rowByKey{{0, 0}};
    for (int pid = 1; pid < std::min<int>(kTableSize, (int)known.size()); ++pid) {
        const uint16_t o = (uint16_t)known[pid];
        owners[(size_t)pid] = o;
        uint32_t level = 0;
        if (fogView && o != 0 && !provinceVisibleTo(m_playerCountryId, pid)) {
            const odfog::ProvinceIntel* in = intel(m_playerCountryId, pid);
            level = (in && in->seenTurn != odfog::kNeverSeen) ? 1u : 2u;
        }
        const uint32_t key = (uint32_t)o | (level << 16);
        auto it = rowByKey.find(key);
        if (it == rowByKey.end()) {
            it = rowByKey.emplace(key, (uint16_t)rowKey.size()).first;
            rowKey.push_back(key);
        }
        rowOf[(size_t)pid] = it->second;
    }
    const int rows = (int)rowKey.size();
    constexpr int C = MapRenderer::kPoliticalColumns;
    std::vector<Color> colours((size_t)rows * C);
    for (int d = 0; d < 64; ++d) {
        const float t = std::min(1.0f, d / 60.0f);
        const Color sea{(uint8_t)(8 + (uint8_t)((1.0f - t) * 16)), (uint8_t)(10 + (uint8_t)((1.0f - t) * 22)),
                        (uint8_t)(15 + (uint8_t)((1.0f - t) * 38)), 255};
        colours[(size_t)d] = colours[(size_t)(64 + d)] = sea;   // no dark line on unowned ground
    }
    // Fogged land keeps a hint of its colour, so a player can still tell whose
    // it was: greyed and dimmed, more so where it has never been seen at all.
    auto fogShade = [](Color c, uint32_t level) -> Color {
        if (level == 0) return c;
        const float grey = 0.30f * c.r + 0.59f * c.g + 0.11f * c.b;
        const float keep = level == 1 ? 0.45f : 0.25f;     // saturation left
        const float lit  = level == 1 ? 0.55f : 0.36f;     // brightness left
        auto ch = [&](uint8_t v) {
            return (uint8_t)std::clamp((grey + (v - grey) * keep) * lit, 0.0f, 255.0f);
        };
        return {ch(c.r), ch(c.g), ch(c.b), c.a};
    };
    for (int r = 1; r < rows; ++r) {
        const uint16_t owner = (uint16_t)(rowKey[(size_t)r] & 0xFFFF);
        const uint32_t level = rowKey[(size_t)r] >> 16;
        const Country* ctry = m_countries.getCountry(owner);
        const Color base = odTheme::countryColour(ctry ? ctry->color : Color{80, 80, 80, 255});
        // Brighter Countries also keeps the interior light: the inward
        // darkening drops from 40% at most to 15%.
        const float shade = odTheme::brightCountries() ? 0.375f : 1.0f;
        Color* row = &colours[(size_t)r * C];
        for (int d = 0; d < 64; ++d) {
            const Color c = fogShade(blendColor(base, std::min(1.0f, d / 60.0f) * shade), level);
            row[d] = c;
            row[64 + d] = {(uint8_t)(c.r / 3), (uint8_t)(c.g / 3), (uint8_t)(c.b / 3), 255};
        }
    }
    m_renderer->setPoliticalOwners(owners, rowOf);
    m_renderer->setPoliticalColours(colours, rows);
    if (fogView) {
        std::vector<uint8_t> mask;
        int mw = 0, mh = 0;
        buildSeaFogMask(mask, mw, mh);
        m_renderer->setSeaFog(mask, mw, mh);
    } else {
        m_renderer->clearSeaFog();
    }
    if (!m_borderDistanceSent) {
        std::vector<uint8_t> dist(m_gradientDist.size());
        // Raw pointers, not the vectors: a byte store may alias anything, so
        // through operator[] the compiler reloaded m_gradientDist's data
        // pointer after every pixel and could not vectorise -- 33 million
        // scalar iterations, 12% of a turn on 1939, for a clamp.
        const uint8_t* src = m_gradientDist.data();
        uint8_t* dst = dist.data();
        const size_t n = dist.size();
        for (size_t i = 0; i < n; ++i) dst[i] = std::min<uint8_t>(src[i], 63);
        m_renderer->setBorderDistance(dist, w, h);
        m_borderDistanceSent = true;
    }
    m_politicalTex = m_renderer->gamePoliticalTexture();
}

std::vector<int> Game::pixelsOfProvince(int pid) const {
    auto it = m_provincePixels.find(pid);
    if (it != m_provincePixels.end()) return it->second.expand();
    std::vector<int> out;
    if (pid <= 0 || (size_t)pid >= m_provinceBounds.size()) return out;
    const PixelBox& b = m_provinceBounds[(size_t)pid];
    const int W = m_provinces.getWidth();
    if (!m_provinces.hasPixels() || b.x1 < b.x0) return out;
    for (int y = b.y0; y <= b.y1; ++y)
        for (int x = b.x0; x <= b.x1; ++x)
            if (m_provinces.idAt(x, y) == pid) out.push_back(y * W + x);
    return out;
}

std::vector<int> Game::pixelsOwnedBy(int cid) const {
    std::vector<int> out;
    const int w = m_provinces.getWidth(), h = m_provinces.getHeight();
    auto cp = m_countryProvinces.find(cid);
    if (!m_provinces.hasPixels() || w <= 0 || h <= 0 || cid <= 0 ||
        cp == m_countryProvinces.end()) return out;
    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    for (int pid : cp->second) {
        // A candidate set (see provincesOf): the owner test below is what counts.
        auto c = m_provinceCenters.find(pid);
        auto r = m_provinceRadius.find(pid);
        if (c == m_provinceCenters.end() || r == m_provinceRadius.end()) { x0 = 0; y0 = 0; x1 = w - 1; y1 = h - 1; break; }
        const float reach = 2.0f * r->second + 1.0f;
        x0 = std::min(x0, std::max(0, (int)std::floor(c->second.x - reach)));
        y0 = std::min(y0, std::max(0, (int)std::floor(c->second.y - reach)));
        x1 = std::max(x1, std::min(w - 1, (int)std::ceil(c->second.x + reach)));
        y1 = std::max(y1, std::min(h - 1, (int)std::ceil(c->second.y + reach)));
    }
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            const int pid = m_provinces.idAt(x, y);
            if (pid > 0 && (size_t)pid < m_provinceCountryLookup.size() && m_provinceCountryLookup[(size_t)pid] == cid)
                out.push_back(y * w + x);
        }
    }
    return out;
}

void Game::ensureProvincePixels() {
    if (!m_provincePixels.empty()) return;
    const int w = m_provinces.getWidth(), h = m_provinces.getHeight();
    if (w <= 0 || h <= 0 || !m_provinces.hasPixels()) return;
    const int total = w * h;

    // Province id -> the pixels that belong to it. Built once per world when
    // something first asks, because it is one int per map pixel -- 128 MB at
    // 8192x4096 -- and only the claims overlay reads it. Unlike
    // a per-country list this is never mutated afterwards, so rebuilding it here
    // rather than during the load costs one walk and loses nothing.
    for (int i = 0; i < total; ++i) {
        if ((i & 8191) == 0) Audio::get().pump();
        const int pid = m_provinces.idAt((size_t)i);
        if (pid > 0) m_provincePixels[pid].push((uint32_t)i);
    }
}

// ─── Province overlays: colour tables, not images ─────────────────────────
//
// Population, relations, resources and claims each colour whole provinces, so
// each is a table of one colour per province id, drawn by MapRenderer over a
// texture of the ids. They were four full-map RGBA buffers with a texture each
// (128 MB + 128 MB apiece at 8192x4096), rewritten a pixel at a time and
// re-uploaded whole on every change -- in the population view, whenever the
// mouse crossed into another country.

static const Color kOverlaySea{10, 15, 40, 255};

void Game::ensureProvinceIndex() {
    if (!m_renderer || m_headless || m_renderer->hasProvinceIndex()) return;
    // Builds from the RGBA image when it is present, and from the compact id
    // index when Risky RAM loaded the map without ever decoding one. (Freeing
    // the image AFTER building the texture would not help: the wasm heap only
    // grows, so the 128 MB spike is already locked in. The win is never making
    // it -- see m_compactRaster / loadCompactFromMemory.)
    m_renderer->setProvinceIndex(m_provinces);
}

int Game::provinceOwnerForTable(int pid) const {
    // The owner the player knows of: the truth without fog.
    const std::vector<int>& own = displayOwners();
    return (pid > 0 && (size_t)pid < own.size()) ? own[pid] : 0;
}

void Game::pushPopulationTable() {
    if (!m_renderer) return;
    // Every turn end refreshes this table for the player's country, view or no
    // view; that used to build and upload a 128 MB image for a view nobody had
    // opened. The table is kept current either way, but the id texture it is
    // drawn over is only built once the population or relations view is up.
    const bool onScreen = m_activeViewTab == 1 || m_activeViewTab == 4;
    if (!onScreen && !m_renderer->hasProvinceIndex()) return;
    ensureProvinceIndex();
    m_renderer->setOverlayColours(MapRenderer::Overlay::Population, m_popTable);
}

// Entering the population or relations view: sea, and every province the
// view's neutral land colour until something is selected.
void Game::resetPopulationTable(Color landColor) {
    m_popTable.assign(kTableSize, landColor);
    m_popTable[0] = kOverlaySea;
    pushPopulationTable();
}

void Game::generatePopulationTexture(int countryId, int prevCountryId) {
    // First use outside the view's own reset (a turn ending in the view):
    // unowned land reads as sea, as the image this replaced was built.
    if (m_popTable.empty()) {
        m_popTable.assign(kTableSize, Color{60, 60, 60, 255});
        for (int pid = 0; pid < kTableSize; ++pid)
            if (pid == 0 || provinceOwnerForTable(pid) == 0) m_popTable[(size_t)pid] = kOverlaySea;
    }
    const std::vector<int>& own = displayOwners();
    const int n = std::min<int>(kTableSize, (int)own.size());

    // Out of sight a population is the one last seen, and a province nobody
    // has seen has none to show.
    auto popOf = [&](int pid, bool& unknown) -> long long {
        unknown = false;
        if (fogHides(pid)) {
            const odfog::ProvinceIntel* in = intel(m_playerCountryId, pid);
            if (!in || in->seenTurn == odfog::kNeverSeen) { unknown = true; return 0; }
            return (long long)in->population;
        }
        return (size_t)pid < m_provincePopArray.size() ? m_provincePopArray[pid] : 0;
    };

    // Reset previous country's provinces to grey
    if (prevCountryId > 0)
        for (int pid = 1; pid < n; ++pid)
            if (own[pid] == prevCountryId) m_popTable[(size_t)pid] = Color{60, 60, 60, 255};

    // Color new country's provinces with red-green gradient
    if (countryId > 0) {
        long long maxPop = 1;
        bool unknown = false;
        for (int pid = 1; pid < n; ++pid) {
            if (own[pid] != countryId) continue;
            maxPop = std::max(maxPop, popOf(pid, unknown));
        }
        for (int pid = 1; pid < n; ++pid) {
            if (own[pid] != countryId) continue;
            long long pop = popOf(pid, unknown);
            if (unknown) { m_popTable[(size_t)pid] = Color{38, 38, 44, 255}; continue; }
            float t = (float)pop / maxPop;
            const float dim = fogHides(pid) ? 0.6f : 1.0f;
            m_popTable[(size_t)pid] = Color{(uint8_t)(255.0f * (1.0f - t) * dim), (uint8_t)(255.0f * t * dim), 0, 255};
        }
    }
    pushPopulationTable();
}

void Game::generateRelationsTexture(int countryId, int prevCountryId) {
    (void)prevCountryId;
    if (m_popTable.empty()) resetPopulationTable(Color{80, 80, 80, 255});
    int maxCid = (int)m_countryRelationColors.size() - 1;

    const Country* hc = (countryId > 0) ? m_countries.getCountry(countryId) : nullptr;
    if (hc)
        LoadLog() << "Relations: selected " << hc->name << " (ISO=" << hc->isoA3 << ")" << std::endl;

    // Relation colour for all countries relative to the new selected country
    std::vector<char> recolour((size_t)std::max(0, maxCid + 1), 0);
    for (auto& [cid, c] : m_countries.getAll()) {
        if (cid < 0 || cid > maxCid) continue;

        Color col = odPalette::relation(odPalette::Rel::Neutral);

        if (cid == countryId) {
            col = odPalette::relation(odPalette::Rel::Self);
        } else if (hc) {
            // Check selected → target
            auto rt = m_relations.find(hc->isoA3);
            bool found = false;
            if (rt != m_relations.end()) {
                auto st = rt->second.find(c.isoA3);
                if (st != rt->second.end()) {
                    found = true;
                    auto& rel = st->second;
                    if (rel.war)               col = odPalette::relation(odPalette::Rel::War);
                    else if (rel.alliance)      col = odPalette::relation(odPalette::Rel::Alliance);
                    else if (rel.guarantee)     col = odPalette::relation(odPalette::Rel::Guarantee);
                    else if (rel.nonAggression) col = odPalette::relation(odPalette::Rel::NonAggression);
                }
            }
            // Fallback: check target → selected (symmetric display)
            if (!found) {
                auto rt2 = m_relations.find(c.isoA3);
                if (rt2 != m_relations.end()) {
                    auto st2 = rt2->second.find(hc->isoA3);
                    if (st2 != rt2->second.end()) {
                        auto& rel = st2->second;
                        if (rel.war)               col = odPalette::relation(odPalette::Rel::War);
                        else if (rel.alliance)      col = odPalette::relation(odPalette::Rel::Alliance);
                        else if (rel.guarantee)     col = odPalette::relation(odPalette::Rel::Guarantee);
                        else if (rel.nonAggression) col = odPalette::relation(odPalette::Rel::NonAggression);
                    }
                }
            }
        }
        m_countryRelationColors[cid] = col;
        recolour[(size_t)cid] = 1;
    }
    const std::vector<int>& own = displayOwners();
    const int n = std::min<int>(kTableSize, (int)own.size());
    for (int pid = 1; pid < n; ++pid) {
        const int cid = own[pid];
        if (cid > 0 && cid <= maxCid && recolour[(size_t)cid]) m_popTable[(size_t)pid] = m_countryRelationColors[cid];
    }
    pushPopulationTable();
}

// Nothing drawn over the political map: what an all-transparent claims image
// used to show, without building the id texture for a view never opened.
void Game::clearClaimsOverlay() {
    if (m_renderer) m_renderer->clearOverlay(MapRenderer::Overlay::Claims);
}

void Game::generateClaimsTexture() {
    if (!m_renderer) return;
    int countryId = m_lastClaimsCountryId;
    const Country* claimer = countryId > 0 ? m_countries.getCountry(countryId) : nullptr;
    if (!claimer) { clearClaimsOverlay(); return; }

    // Build set of involved country IDs: claimant + owners of claimed provinces
    std::unordered_set<int> involvedCids;
    involvedCids.insert(countryId);
    auto claimIt = m_claims.find(claimer->isoA3);
    if (claimIt != m_claims.end()) {
        for (int pid : claimIt->second) {
            if (provinceOwnerForTable(pid) > 0)
                involvedCids.insert(provinceOwnerForTable(pid));
        }
    }

    // Grey over every owned province, blue over the claimant's, and the
    // claimed provinces hatched: stripe colour on the hatching, clear between.
    std::vector<Color> base(kTableSize, Color{0, 0, 0, 0});
    const int n = std::min<int>(kTableSize, (int)m_provinceCountryLookup.size());
    for (int pid = 1; pid < n; ++pid) {
        const int cid = provinceOwnerForTable(pid);
        if (cid <= 0) continue;
        base[(size_t)pid] = cid == countryId ? Color{0, 60, 180, 100} : Color{60, 60, 60, 180};
    }
    std::vector<Color> stripe;
    if (claimIt != m_claims.end()) {
        stripe.assign(kTableSize, Color{0, 0, 0, 0});
        const Color stripeCol{220, 140, 30, 200};
        for (int pid : claimIt->second) {
            if (pid <= 0 || pid >= kTableSize) continue;
            base[(size_t)pid] = Color{0, 0, 0, 0};
            stripe[(size_t)pid] = stripeCol;
        }
    }
    ensureProvinceIndex();
    m_renderer->setOverlayColours(MapRenderer::Overlay::Claims, base,
                                  stripe.empty() ? nullptr : &stripe);
}

void Game::generateResourceTextureFor(int resIdx) {
    m_resourceTableIdx = resIdx;
    // 5..8 are the goods map view: countries by how they stand on one good.
    if (resIdx >= 5) { generateGoodsMapTable(resIdx - 5); return; }
    float maxAmount = 1.0f;
    auto getAmount = [&](int pid) -> float {
        auto it = m_provinceResources.find(pid);
        if (it == m_provinceResources.end()) return 0.0f;
        switch (resIdx) {
            case 0: return it->second.oil.amount;
            case 1: return it->second.gold.amount;
            case 2: return it->second.rubber.amount;
            case 3: return it->second.gemstones.amount;
            case 4: return it->second.metal.amount;
            default: return 0.0f;
        }
    };
    for (auto& [pid, _] : m_provinceResources) {
        float a = getAmount(pid);
        if (a > maxAmount) maxAmount = a;
    }

    uint8_t baseR = 80, baseG = 80, baseB = 80;
    uint8_t targetR, targetG, targetB;
    switch (resIdx) {
        case 0: targetR = 160; targetG = 50;  targetB = 200; break; // Oil:   grey -> purple
        case 1: targetR = 255; targetG = 215; targetB = 0;   break; // Gold:  grey -> gold-ish yellow
        case 2: targetR = 50;  targetG = 200; targetB = 50;  break; // Rubber: grey -> green
        case 3: targetR = 100; targetG = 200; targetB = 255; break; // Gems:  grey -> light-blue
        case 4: targetR = 255; targetG = 255; targetB = 255; break; // Metal: grey -> white
        default: targetR = 255; targetG = 255; targetB = 255; break;
    }
    auto shade = [&](float t) {
        return Color{(uint8_t)(baseR + (targetR - baseR) * t), (uint8_t)(baseG + (targetG - baseG) * t),
                     (uint8_t)(baseB + (targetB - baseB) * t), 255};
    };
    m_resourceTable.assign(kTableSize, shade(0.0f));
    m_resourceTable[0] = Color{0, 0, 0, 255};
    for (auto& [pid, _] : m_provinceResources)
        if (pid > 0 && pid < kTableSize) m_resourceTable[(size_t)pid] = shade(getAmount(pid) / maxAmount);
}

void Game::generateResourceTexture() {
    if (!m_renderer) return;
    // Rebuilt only when the player has actually switched: this is called every
    // frame the resource view is up.
    if (m_resourceTableIdx != m_activeResourceIdx || m_resourceTable.empty()) {
        generateResourceTextureFor(m_activeResourceIdx);
        ensureProvinceIndex();
        m_renderer->setOverlayColours(MapRenderer::Overlay::Resource, m_resourceTable);
    }
}

void Game::generateIcons() {
    m_iconPopulation = makeIcon(64, 64, [](Image& img) {
        ImageDrawCircle(&img, 16, 20, 6, WHITE);
        ImageDrawTriangle(&img, {8, 28}, {16, 50}, {24, 28}, WHITE);
        ImageDrawCircle(&img, 48, 20, 6, WHITE);
        ImageDrawTriangle(&img, {40, 28}, {48, 50}, {56, 28}, WHITE);
    });
    m_iconIndustry = makeIcon(64, 64, [](Image& img) {
        ImageDrawRectangle(&img, 14, 30, 36, 26, WHITE);
        ImageDrawTriangle(&img, {8, 30}, {32, 8}, {56, 30}, WHITE);
    });
    m_iconDefence = makeIcon(64, 64, [](Image& img) {
        ImageDrawRectangle(&img, 14, 7, 36, 28, WHITE);
        ImageDrawTriangle(&img, {14, 35}, {32, 57}, {50, 35}, WHITE);
    });
    m_iconRelations = makeIcon(64, 64, [](Image& img) {
        ImageDrawCircle(&img, 22, 20, 12, WHITE);
        ImageDrawCircle(&img, 42, 20, 12, WHITE);
        ImageDrawTriangle(&img, {10, 26}, {32, 56}, {54, 26}, WHITE);
    });
    m_iconArmyNav = makeIcon(64, 64, [](Image& img) {
        for (int r = 16; r <= 20; ++r) ImageDrawCircleLines(&img, 32, 32, r, WHITE);
        ImageDrawRectangle(&img, 29, 6, 6, 52, WHITE);
        ImageDrawRectangle(&img, 6, 29, 52, 6, WHITE);
        ImageDrawCircle(&img, 32, 32, 5, WHITE);
    });
    m_iconNavy = makeIcon(64, 64, [](Image& img) {
        ImageDrawTriangle(&img, {10, 42}, {54, 42}, {32, 54}, WHITE);
        ImageDrawRectangle(&img, 12, 38, 40, 4, WHITE);
        ImageDrawRectangle(&img, 26, 26, 16, 12, WHITE);
        ImageDrawRectangle(&img, 30, 8, 4, 18, WHITE);
        ImageDrawTriangle(&img, {30, 8}, {42, 12}, {30, 16}, WHITE);
    });
    m_iconResources = makeIcon(64, 64, [](Image& img) {
        ImageDrawCircle(&img, 32, 40, 16, WHITE);
        ImageDrawTriangle(&img, {16, 36}, {48, 36}, {32, 8}, WHITE);
    });
    m_iconCountryNames = makeIcon(64, 64, [](Image& img) {
        for (int r = 25; r <= 29; ++r) ImageDrawCircleLines(&img, 32, 32, r, WHITE);
        ImageDrawCircle(&img, 32, 18, 8, WHITE);
        ImageDrawTriangle(&img, {16, 34}, {32, 56}, {48, 34}, WHITE);
    });
    m_iconPolicies = makeIcon(64, 64, [](Image& img) {
        // Government building: pediment + 3 columns + base
        // Triangular pediment (roof)
        ImageDrawTriangle(&img, {6, 22}, {32, 4}, {58, 22}, WHITE);
        // Horizontal entablature below pediment
        ImageDrawRectangle(&img, 10, 22, 44, 5, WHITE);
        // 3 columns
        ImageDrawRectangle(&img, 14, 27, 7, 22, WHITE);
        ImageDrawRectangle(&img, 28, 27, 8, 22, WHITE);
        ImageDrawRectangle(&img, 43, 27, 7, 22, WHITE);
        // Base/steps
        ImageDrawRectangle(&img, 7, 49, 50, 10, WHITE);
    });
    m_iconEconomy = makeIcon(64, 64, [](Image& img) {
        // Economy: $ sign — 7px bold traced from SVG path
        int t = 7;
        ImageDrawLineEx(&img, {32, 2}, {32, 62}, t, WHITE);
        ImageDrawLineEx(&img, {48, 12}, {20, 12}, t, WHITE);
        ImageDrawLineEx(&img, {20, 12}, {12, 24}, t, WHITE);
        ImageDrawLineEx(&img, {12, 24}, {28, 34}, t, WHITE);
        ImageDrawLineEx(&img, {28, 34}, {36, 34}, t, WHITE);
        ImageDrawLineEx(&img, {36, 34}, {52, 44}, t, WHITE);
        ImageDrawLineEx(&img, {52, 44}, {40, 54}, t, WHITE);
        ImageDrawLineEx(&img, {40, 54}, {12, 54}, t, WHITE);
    });
    m_iconClaims = makeIcon(64, 64, [](Image& img) {
        // Flag with pole: swallowtail (notched) flag
        // Flagpole
        ImageDrawRectangle(&img, 8, 4, 5, 56, WHITE);
        // Pole top ornament
        ImageDrawCircle(&img, 10, 4, 4, WHITE);
        // Flag body: swallowtail polygon using triangle fan
        // Polygon: (10,10) → (56,10) → (42,18) → (56,26) → (10,26)
        Vector2 pts[] = {
            {16, 18},  // interior fan center
            {10, 10},  // top-left (at pole)
            {56, 10},  // top-right
            {42, 18},  // notch tip
            {56, 26},  // bottom-right
            {10, 26},  // bottom-left (at pole)
        };
        ImageDrawTriangleFan(&img, pts, 6, WHITE);
    });
    m_iconResearch = makeIcon(64, 64, [](Image& img) {
        // Florence flask: neck (thin) + bulbous body + liquid line
        int cx = 32;
        // Neck
        ImageDrawRectangle(&img, cx - 5, 6, 10, 22, WHITE);
        // Rim at top of neck
        ImageDrawRectangle(&img, cx - 8, 4, 16, 3, WHITE);
        // Body - left sloping side
        ImageDrawTriangle(&img, {27, 28}, {8, 54}, {27, 56}, WHITE);
        // Body - right sloping side
        ImageDrawTriangle(&img, {37, 28}, {56, 54}, {37, 56}, WHITE);
        // Fill center rectangle
        ImageDrawRectangle(&img, 27, 28, 10, 28, WHITE);
        // Bottom closure
        ImageDrawRectangle(&img, 8, 54, 48, 4, WHITE);
        // Inner liquid level line
        ImageDrawRectangle(&img, 18, 42, 28, 3, WHITE);
    });
    m_iconMonuments = makeIcon(64, 64, [](Image& img) {
        // A ziggurat: three steps and a plinth. Reads as "a great work" at
        // 32px, which is the size it is actually drawn at, and is the one
        // shape that does not look like the industry cog or the research
        // flask when the two sit next to it in the same bar.
        ImageDrawRectangle(&img, 10, 50, 44, 6, WHITE);   // plinth
        ImageDrawRectangle(&img, 14, 40, 36, 9, WHITE);   // bottom step
        ImageDrawRectangle(&img, 20, 30, 24, 9, WHITE);   // middle step
        ImageDrawRectangle(&img, 26, 20, 12, 9, WHITE);   // top step
        ImageDrawRectangle(&img, 30, 10, 4, 9, WHITE);    // the spire on top
    });
    m_iconArmyBudget = makeIcon(64, 64, [](Image& img) {
        // An upright sword: blade, crossguard, grip, pommel. Upright rather
        // than diagonal so every edge lands on whole pixels at the 48px the
        // column draws it, and nothing like the army VIEW tab's soldier,
        // which sits in the bottom bar and means "show me the troops".
        ImageDrawTriangle(&img, {32, 2}, {27, 12}, {37, 12}, WHITE);     // point
        ImageDrawRectangle(&img, 27, 12, 10, 30, WHITE);                 // blade
        ImageDrawRectangle(&img, 31, 14, 2, 26, BLANK);                  // fuller
        ImageDrawRectangle(&img, 12, 42, 40, 5, WHITE);                  // crossguard
        ImageDrawRectangle(&img, 12, 40, 4, 9, WHITE);                   // quillon ends
        ImageDrawRectangle(&img, 48, 40, 4, 9, WHITE);
        ImageDrawRectangle(&img, 29, 47, 6, 10, WHITE);                  // grip
        ImageDrawCircle(&img, 32, 59, 4, WHITE);                         // pommel
    });
    m_iconAir = makeIcon(64, 64, [](Image& img) {
        // A plane seen from above: fuselage, swept wings, tailplane. Pointing
        // up the icon, so it reads as flight and not as a cross.
        ImageDrawRectangle(&img, 29, 6, 6, 50, WHITE);                        // fuselage
        ImageDrawTriangle(&img, {32, 22}, {4, 38}, {60, 38}, WHITE);          // wings
        ImageDrawRectangle(&img, 4, 38, 56, 4, WHITE);
        ImageDrawTriangle(&img, {32, 46}, {18, 56}, {46, 56}, WHITE);         // tailplane
        ImageDrawCircle(&img, 32, 8, 3, WHITE);                               // nose
    });
}

// The raster half of computeCountryLabels' adjacency phase: every directed
// (province, neighbouring province) pair the 8-connected scan meets -- right,
// down, down-right, down-left, wrapping east-west -- once each, at its first
// occurrence and in scan order. Ownership plays no part, so this is redone only
// when the raster itself changes. See the caller for why the order is kept.
void Game::ensureAdjacencyScan(int w, int h) {
    AdjacencyScan& a = m_adjacencyScan;
    if (a.rasterGen == m_provinces.rasterGeneration() && a.w == w && a.h == h) return;
    a.rasterGen = m_provinces.rasterGeneration();
    a.w = w; a.h = h;
    a.pairs.clear();
    static const int DX[4] = {1, 0, 1, -1};
    static const int DY[4] = {0, 1, 1,  1};
    std::unordered_set<int64_t> seen;
    for (int y = 0; y < h; ++y) {
        // The longest uninterrupted stretch of work in the whole load: a
        // 8192x4096 raster is 33 million pixels, each looking at four
        // neighbours, and until it finishes nothing else on this thread runs.
        // On the web that includes the browser's audio callback, so the music
        // repeats the last fraction of a second it was given for as long as
        // this takes.
        //
        // ONCE A ROW, not once every 64. At this raster size 64 rows is longer
        // than a Web Audio period, so the old interval let the buffer run dry
        // between yields and the fragment looped anyway -- instrumentation that
        // was present and too sparse to work. pump() now rate-limits itself
        // before doing anything, so a call that is not due is a clock read.
        Audio::get().pump();
        for (int x = 0; x < w; ++x) {
            const int pid = m_provinces.idAt(x, y);
            if (pid <= 0) continue;
            for (int d = 0; d < 4; ++d) {
                // Wrap horizontally for equirectangular maps
                int nx = x + DX[d];
                if (nx < 0) nx = w - 1;
                else if (nx >= w) nx = 0;
                const int ny = y + DY[d];
                if (ny >= h) continue;
                const int npid = m_provinces.idAt(nx, ny);
                if (npid <= 0 || npid == pid) continue;
                if (seen.insert(((int64_t)pid << 32) | (uint32_t)npid).second)
                    a.pairs.emplace_back(pid, npid);
            }
        }
    }
}

// ── The adjacency graph, buildable before the rest of the load ──
//
// computeCountryLabels() owns the authoritative m_provinceNeighbors, but it
// cannot run this early: it derives every province's owner by walking
// m_provinceCenters, and the centres do not exist yet when a map's scripts
// run. Asked at that point it filters all 6,896 scanned pairs away and leaves
// the graph empty, which is what `foreach neighbour` found.
//
// Scripts run before the centres in every loader -- runMapScripts() at line
// 383 of this file, the labels pass at 475 -- so a script that wants the
// graph needs one that can be built from what IS loaded: the raster, and each
// province's own countryId.
//
// This is deliberately NOT a second definition of "adjacent". It fills the
// graph only when it is empty, from the same cached scan, with the same
// filter; computeCountryLabels clears and rebuilds it on its next pass, and
// from then on that is the graph. The one difference is that it reads
// Province::countryId where the labels pass reads displayOwners() -- which
// differ only where fog or a rebellion is showing somebody a map that is not
// the truth, and neither of those is up yet at load.
void Game::ensureProvinceNeighbors() {
    if (!m_provinceNeighbors.empty()) return;
    int w = m_provinces.getWidth(), h = m_provinces.getHeight();
    if (!m_provinces.hasPixels()) { w = 0; h = 0; }
    ensureAdjacencyScan(w, h);

    auto pack = [](int a, int b) {
        if (a > b) std::swap(a, b);
        return (static_cast<int64_t>(a) << 32) | static_cast<uint32_t>(b);
    };
    auto ownerOf = [&](int pid) -> int {
        const Province* p = m_provinces.getProvinceById(pid);
        return p ? p->countryId : 0;
    };

    // Insertion order is load-bearing: the graph is built by iterating this
    // set, the simulation and the AI walk the result, and a reordered
    // neighbour list is a different game. Replaying the cached scan in scan
    // order is what the labels pass does too.
    std::unordered_set<int64_t> pairs;
    for (const auto& [pid, npid] : m_adjacencyScan.pairs) {
        const int cid = ownerOf(pid);
        if (cid <= 0 || cid == BLC_CID) continue;
        pairs.insert(pack(pid, npid));
    }
    for (const auto& [a, b] : m_provinces.fullResolutionAdjacency()) {
        if (a <= 0 || b <= 0) continue;
        const int ca = ownerOf(a), cb = ownerOf(b);
        if (ca <= 0 && cb <= 0) continue;
        pairs.insert(pack(a, b));
    }
    for (int64_t pr : pairs) {
        const int a = static_cast<int>(pr >> 32);
        const int b = static_cast<int>(pr & 0xFFFFFFFF);
        m_provinceNeighbors[a].push_back(b);
        m_provinceNeighbors[b].push_back(a);
    }
}

void Game::computeCountryLabels() {
    m_countryLabels.clear();
    Font font = GetFontDefault();
    float spacing = 3.0f;

    // Build province → country look-up (use flat array for fast pixel scans)
    std::unordered_map<int, std::vector<int>> countryProvs;
    int maxPid = 0;
    // Labels sit on the countries the PLAYER knows: a name placed on true
    // borders would draw a hidden conquest in letters. Without fog, the truth.
    const std::vector<int>& known = displayOwners();
    auto ownerOf = [&](int pid, const Province* p) -> int {
        if (pid >= 0 && (size_t)pid < known.size()) return known[(size_t)pid];
        return p ? p->countryId : 0;
    };
    for (auto& [pid, pc] : m_provinceCenters) {
        if (pid > maxPid) maxPid = pid;
        auto* p = m_provinces.getProvinceById(pid);
        const int o = ownerOf(pid, p);
        if (p && o > 0 && o != UNC_CID && o != BLC_CID) {
            countryProvs[o].push_back(pid);
        }
    }
    std::vector<int> pidToCountry(maxPid + 1, 0);
    for (auto& [pid, pc] : m_provinceCenters) {
        auto* p = m_provinces.getProvinceById(pid);
        const int o = ownerOf(pid, p);
        if (p && o > 0 && o != BLC_CID)
            pidToCountry[pid] = o;
    }

    // ── Pixel adjacency phase ──────────────────────────────────────────
    // Scan the province raster once and find every pixel-adjacent pair
    // of provinces that belong to the same country (8-connectivity).
    // This guarantees real landmass connectivity: Alaska vs mainland US,
    // separate islands, etc. all get their own components.
    // 8-connectivity (including diagonals) avoids splitting provinces that
    // only touch at a corner.
    // Through idAt(), not the image's bytes: a dedicated server has swapped
    // the image for a compact index (ProvinceMap::compact), and this runs
    // every turn there because it is what builds m_provinceNeighbors.
    int w = m_provinces.getWidth(), h = m_provinces.getHeight();
    if (!m_provinces.hasPixels()) { w = 0; h = 0; }

    // Pack adjacent province pairs into int64_t (big << 32 | little)
    std::unordered_set<int64_t> adjPairs;
    auto pack = [](int a, int b) {
        if (a > b) std::swap(a, b);
        return (static_cast<int64_t>(a) << 32) | b;
    };

    // Also populate m_provinceNeighbors with ALL adjacencies (any province pair)
    m_provinceNeighbors.clear();
    std::unordered_set<int64_t> allAdjPairs;

    // THE RASTER IS SCANNED ONCE PER RASTER, NOT ONCE PER TURN. Which pixels
    // touch never changes when only owners do, and this scan was 33 million
    // pixels every turn -- most of this function's time on 1939. The scan
    // records each directed (pixel's province, neighbour's province) pair at
    // its first occurrence, in scan order; ownership filters it here.
    //
    // Replaying that list inserts the same keys into the sets IN THE SAME
    // ORDER the per-pixel loop did -- a pair's filter depends only on the two
    // provinces, so its first passing occurrence is its first occurrence --
    // and an unordered_set's iteration order follows its insertion order.
    // That matters: m_provinceNeighbors is built by iterating the set, the
    // simulation and the AI walk it, and a reordered list is a different game.
    // OD_ADJ_VERIFY rescans every turn and aborts if anything differs.
    ensureAdjacencyScan(w, h);
    for (const auto& [pid, npid] : m_adjacencyScan.pairs) {
        if (pid > maxPid || npid > maxPid) continue;
        const int cid = pidToCountry[pid];
        if (cid <= 0) continue;
        // Track ALL adjacencies for m_provinceNeighbors (not just same-country)
        allAdjPairs.insert(pack(pid, npid));
        // Track same-country only for component detection
        if (pidToCountry[npid] == cid)
            adjPairs.insert(pack(pid, npid));
    }
    static const bool verifyAdj = OD_ENV("OD_ADJ_VERIFY") != nullptr;
    if (verifyAdj) {
        // The per-pixel scan as it stood, kept as the reference.
        std::unordered_set<int64_t> refAll, refSame;
        static const int DX[4] = {1, 0, 1, -1};
        static const int DY[4] = {0, 1, 1,  1};

        for (int y = 0; y < h; ++y) {
            Audio::get().pump();

            for (int x = 0; x < w; ++x) {
                int pid = m_provinces.idAt(x, y);
                if (pid <= 0 || pid > maxPid) continue;
                int cid = pidToCountry[pid];
                if (cid <= 0) continue;

                for (int d = 0; d < 4; ++d) {
                    // Wrap horizontally for equirectangular maps
                    int nx = x + DX[d];
                    if (nx < 0) nx = w - 1;
                    else if (nx >= w) nx = 0;
                    int ny = y + DY[d];
                    if (ny >= h) continue;

                    int npid = m_provinces.idAt(nx, ny);
                    if (npid > 0 && npid <= maxPid && npid != pid) {
                        int ncid = pidToCountry[npid];
                        // Track ALL adjacencies for m_provinceNeighbors (not just same-country)
                        refAll.insert(pack(pid, npid));
                        // Track same-country only for component detection
                        if (ncid == cid)
                            refSame.insert(pack(pid, npid));
                    }
                }
            }
        }
        const bool same = std::equal(refAll.begin(), refAll.end(), allAdjPairs.begin(), allAdjPairs.end()) &&
                          std::equal(refSame.begin(), refSame.end(), adjPairs.begin(), adjPairs.end());
        fprintf(stderr, "[ADJ] cached scan %s the raster scan (%zu/%zu pairs)\n",
                same ? "matches" : "DIFFERS FROM", allAdjPairs.size(), adjPairs.size());
        if (!same) std::abort();
    }

    // A world loaded reduced (map/RasterScale.h) has lost its thinnest
    // borders to sampling; the loader kept the full-resolution contacts, and
    // they are added here. The scan above still runs: a province painted
    // during play (a rebellion's) is only in the raster.
    for (const auto& [a, b] : m_provinces.fullResolutionAdjacency()) {
        if (a <= 0 || b <= 0 || a > maxPid || b > maxPid) continue;
        const int ca = pidToCountry[a], cb = pidToCountry[b];
        if (ca <= 0 && cb <= 0) continue;
        allAdjPairs.insert(pack(a, b));
        if (ca > 0 && ca == cb) adjPairs.insert(pack(a, b));
    }

    // Build m_provinceNeighbors from all adjacency pairs
    for (int64_t pair : allAdjPairs) {
        int a = static_cast<int>(pair >> 32);
        int b = static_cast<int>(pair & 0xFFFFFFFF);
        m_provinceNeighbors[a].push_back(b);
        m_provinceNeighbors[b].push_back(a);
    }

    // Build same-country adjacency graph from the collected pairs
    std::unordered_map<int, std::vector<int>> graph;
    for (int64_t pair : adjPairs) {
        int a = static_cast<int>(pair >> 32);
        int b = static_cast<int>(pair & 0xFFFFFFFF);
        graph[a].push_back(b);
        graph[b].push_back(a);
    }

    // ── Component phase ────────────────────────────────────────────────
    // For each country, BFS through its adjacency graph to find
    // truly connected landmass components.
    for (auto& [cid, pids] : countryProvs) {
        auto* country = m_countries.getCountry(cid);
        if (!country || country->name.empty() || pids.empty()) continue;

        std::unordered_set<int> visited;
        for (int startPid : pids) {
            if (visited.count(startPid)) continue;

            // BFS through pixel-adjacent provinces of this country
            std::vector<int> bfsStack = {startPid};
            visited.insert(startPid);
            std::vector<Vector2> compCenters;

            while (!bfsStack.empty()) {
                int cur = bfsStack.back(); bfsStack.pop_back();
                compCenters.push_back(m_provinceCenters[cur]);

                auto git = graph.find(cur);
                if (git != graph.end()) {
                    for (int nb : git->second) {
                        if (!visited.count(nb)) {
                            visited.insert(nb);
                            bfsStack.push_back(nb);
                        }
                    }
                }
            }

            if (compCenters.empty()) continue;

            Vector2 center = {0, 0};
            float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
            for (auto& c : compCenters) {
                center.x += c.x; center.y += c.y;
                minX = std::min(minX, c.x); maxX = std::max(maxX, c.x);
                minY = std::min(minY, c.y); maxY = std::max(maxY, c.y);
            }
            int cnt = (int)compCenters.size();
            center.x /= cnt; center.y /= cnt;

            float bboxW = maxX - minX;
            float bboxH = maxY - minY;

            float cov_xx = 0, cov_yy = 0, cov_xy = 0;
            for (auto& c : compCenters) {
                float dx = c.x - center.x;
                float dy = c.y - center.y;
                cov_xx += dx * dx; cov_yy += dy * dy; cov_xy += dx * dy;
            }
            cov_xx /= cnt; cov_yy /= cnt; cov_xy /= cnt;

            float angle = 0.0f;
            float diff = cov_xx - cov_yy;
            if (fabs(diff) > 0.001f || fabs(cov_xy) > 0.001f)
                angle = 0.5f * atan2f(2.0f * cov_xy, diff);

            if (angle > PI * 0.5f) angle -= PI;
            if (angle < -PI * 0.5f) angle += PI;

            const char* name = country->name.c_str();

            int maxFsBH = (int)(bboxH * 0.7f);
            int maxFsBW = 60;
            for (int fs = 60; fs >= 12; --fs) {
                if (MeasureTextEx(font, name, (float)fs, spacing).x <= bboxW * 0.85f) {
                    maxFsBW = fs; break;
                }
            }
            int fontSize = std::clamp(std::min(maxFsBH, maxFsBW), 10, 60);

            float span = MeasureTextEx(font, name, (float)fontSize, spacing).x;

            // Signed curvature: arch follows the country's shape
            Vector2 dir = {cosf(angle), sinf(angle)};
            Vector2 perp = {-dir.y, dir.x};
            float maxAbsPerp = 0, perpSum = 0;
            for (auto& c : compCenters) {
                float pd = (c.x - center.x) * perp.x + (c.y - center.y) * perp.y;
                perpSum += pd;
                if (fabs(pd) > maxAbsPerp) maxAbsPerp = fabs(pd);
            }
            float curvMag = std::min(maxAbsPerp * 0.1f, span * 0.03f);
            float curvature = (fabs(perpSum) > 0.001f) ?
                (perpSum > 0 ? curvMag : -curvMag) : 0.0f;

            // The name as this language writes it. The label is baked here
            // and drawn for the rest of the session, so applyLanguage()
            // recomputes them -- otherwise the map keeps the alphabet the
            // world happened to be loaded in.
            m_countryLabels.push_back({od::i18n::properName(country->name),
                                       center, angle, fontSize, span, curvature});
        }
    }
}

bool Game::loadFromFiles() {
    std::string landPath = m_dataDir + "land_sea.png";
    if (!m_landSea.load(landPath)) {
        LoadLog() << "Failed to load " << landPath << std::endl;
        return false;
    }

    std::string provImg = m_dataDir + "provinces.png";
    std::string provJson = m_dataDir + "provinces.json";
    if (!m_provinces.load(provImg, provJson)) {
        LoadLog() << "Failed to load provinces from " << provImg << std::endl;
        return false;
    }

    std::string countriesPath = m_dataDir + "countries.json";
    m_countries.load(countriesPath);

    // Load population data
    std::string popPath = m_dataDir + "population.json";
    std::ifstream popFile(popPath);
    if (popFile) {
        try {
            auto popJson = nlohmann::json::parse(popFile);
            for (auto& [provStr, popVal] : popJson.items()) {
                int pid = std::stoi(provStr);
                m_provincePopulations[pid] = popVal.get<long long>();
            }
        } catch (...) {}
    }

    std::string compassPath = m_dataDir + "political_compass.json";
    std::ifstream compassFile(compassPath);
    if (compassFile) {
        try {
            auto compJson = nlohmann::json::parse(compassFile);
            for (auto& [provStr, comp] : compJson.items()) {
                int pid = std::stoi(provStr);
                float left = comp["left"].get<float>();
                float auth = comp["auth"].get<float>();
                m_provinceCompass[pid] = makeCompassVec(-left, -auth);   // see the note at the country loader
            }
        } catch (...) {}
    }

    // Load minority data
    std::string minorPath = m_dataDir + "minorities.json";
    std::ifstream minorFile(minorPath);
    if (minorFile) {
        try {
            auto mJson = nlohmann::json::parse(minorFile);
            for (auto& [provStr, groups] : mJson.items()) {
                int pid = std::stoi(provStr);
                std::vector<MinorityGroup> vec;
                for (auto& g : groups)
                    vec.push_back({g["n"].get<std::string>(), g["p"].get<float>()});
                if (!vec.empty()) m_provinceMinorities[pid] = std::move(vec);
            }
        } catch (...) {}
    }
    std::string mcolPath = m_dataDir + "minority_colors.json";
    std::ifstream mcolFile(mcolPath);
    if (mcolFile) {
        try {
            auto cJson = nlohmann::json::parse(mcolFile);
            for (auto& [name, rgb] : cJson.items()) {
                auto& arr = rgb;
                m_minorityColors[name] = {(uint8_t)(int)arr[0], (uint8_t)(int)arr[1], (uint8_t)(int)arr[2], 255};
            }
        } catch (...) {}
    }

    // Runtime political texture generated in buildPopulationLookups()

    // Load metadata (for date)
    std::string metaPath = m_dataDir + "metadata.json";
    std::ifstream metaFile(metaPath);
    if (metaFile) {
        try {
            auto meta = nlohmann::json::parse(metaFile);
            if (meta.contains("map_date") && meta["map_date"].is_string())
                m_mapDate = meta["map_date"].get<std::string>(); m_worldStartDate = m_mapDate; m_worldMapName = meta.value("name", std::string());
        } catch (...) {}
    }

    // Load starting policies
    m_startingPolicies.clear();
    std::string spPath = m_dataDir + "starting_policies.json";
    std::ifstream spFile(spPath);
    if (!spFile) spFile.open("data/starting_policies.json");
    printf("[POLICY] Loading starting_policies from: %s (exists=%d)\n", spPath.c_str(), spFile.is_open());
    if (spFile) {
        try {
            auto spJson = nlohmann::json::parse(spFile);
            if (spJson.contains("starting_policies")) {
                for (auto& [iso, policies] : spJson["starting_policies"].items()) {
                    std::vector<std::string> vec;
                    for (auto& p : policies) vec.push_back(p.get<std::string>());
                    m_startingPolicies[iso] = std::move(vec);
                }
            }
        } catch (const std::exception& e) {
            LoadLog() << "  Failed to parse starting_policies.json: " << e.what() << std::endl;
        }
        printf("[POLICY] Loaded %zu starting policy entries\n", m_startingPolicies.size());
    } else {
        printf("[POLICY] ERROR: starting_policies.json NOT FOUND at %s or data/starting_policies.json\n", spPath.c_str());
    }

    // Load country compass positions
    std::string ccPath = m_dataDir + "country_compass.json";
    std::ifstream ccFile(ccPath);
    if (!ccFile) ccFile.open("data/country_compass.json");
    if (ccFile) {
        try {
            auto ccJson = nlohmann::json::parse(ccFile);
            for (auto& [iso, comp] : ccJson.items()) {
                float left = comp["left"].get<float>();
                float auth = comp["auth"].get<float>();
                // Find country ID by ISO
                for (auto& [cid, c] : m_countries.getAll()) {
                    if (c.isoA3 == iso) {
                        // NEGATED, and both axes, and on BOTH sides.
                        //
                        // The file speaks in "left" and "auth": positive means
                        // more left, more authoritarian. PoliticalCompass means
                        // the opposite on both axes -- economic runs -100 left
                        // to +100 right, social -100 authoritarian to +100
                        // libertarian -- and everything downstream reads it that
                        // way: the doctrine requirements in policies.json, the
                        // compass shifts a doctrine applies, and the compass
                        // widget, which plots +economic toward the label reading
                        // RIGHT.
                        //
                        // Storing the file's numbers unconverted inverted every
                        // one of those. The Soviet Union (left 95) loaded as
                        // hard right: it could not enact land reform, state
                        // industry, worker rights or a wealth tax, and could
                        // privatise freely. Germany (left -55) loaded as hard
                        // left and had the exact opposite menu. France (left 20)
                        // was drawn on the right of her own compass, which is
                        // how it was reported: a player trying to take France
                        // left, told the doctrines were unavailable.
                        //
                        // The earlier note here was right that flipping ONE side
                        // is a bug -- m_provinceCompass is compared against this
                        // directly in getProvinceRebellionChance, so negating
                        // only one turns that distance into a sum, and every
                        // province reads as twice its real distance from its
                        // government. That is why both sides are negated
                        // together. The rebellion code uses |x|+|y| and
                        // sqrt(dx^2+dy^2), and neither changes when both sides
                        // flip sign.
                        m_countryCompass[cid] = makeCompass(-left, -auth);
                        break;
                    }
                }
            }
        } catch (const std::exception& e) {
            LoadLog() << "  Failed to parse country_compass.json: " << e.what() << std::endl;
        }
    }

    // Load starting minority policies
    m_startingMinorityPolicies.clear();
    std::string smpPath = m_dataDir + "starting_minority_policies.json";
    std::ifstream smpFile(smpPath);
    if (!smpFile) smpFile.open("data/starting_minority_policies.json");
    if (smpFile) {
        try {
            auto smpJson = nlohmann::json::parse(smpFile);
            for (auto& [iso, minorities] : smpJson.items()) {
                std::unordered_map<std::string, std::vector<int>> perMinority;
                for (auto& [mname, opts] : minorities.items()) {
                    std::vector<int> vec;
                    for (auto& o : opts) vec.push_back(o.get<int>());
                    perMinority[mname] = std::move(vec);
                }
                m_startingMinorityPolicies[iso] = std::move(perMinority);
            }
        } catch (const std::exception& e) {
            LoadLog() << "  Failed to parse starting_minority_policies.json: " << e.what() << std::endl;
        }
    }

    return true;
}

bool Game::loadFromODM(const std::string& odmPath) {
    // The province raster is always loaded compact: two bytes a pixel and a
    // table of ids, never the 128 MB RGBA image. This was the experimental
    // "Risky RAM" switch; it went on for everyone in Dec 2026 once every reader
    // of the image had a compact path and OD_MAP_PROBE showed the two forms
    // build identical layers, tables and glow on a real save. It took the load
    // peak from 2.1 GB to 1.4 GB. Turn-rewind and the history screen rebuild
    // the image on demand (ProvinceMap::ensureFullImage) and drop it after.
    // The dedicated server sets m_compactRaster itself before it gets here.
    // OD_COMPACT_RASTER=0 loads the full image instead, for one run: the other
    // arm of that A/B, and the way back if a compact-only fault ever turns up.
    if (!m_headless) {
        const char* f = OD_ENV("OD_COMPACT_RASTER");
        m_compactRaster = !(f && f[0] == '0');
    }
    // The scenario's key for data keyed by scenario, taken from the archive
    // name rather than anything inside it: an author who renames their map's
    // title should not silently lose its party data, and a path is the one
    // identifier every load path here has.
    {
        std::string stem = odmPath;
        const size_t slash = stem.find_last_of("/\\");
        if (slash != std::string::npos) stem = stem.substr(slash + 1);
        const size_t dot = stem.find_last_of('.');
        if (dot != std::string::npos) stem = stem.substr(0, dot);
        m_scenarioKey = stem;
    }
    // On the web the scenario archives are not in the preload -- they are the
    // bulk of it, and none of them is touched until a player has picked one, so
    // preloading all six meant waiting for five worlds nobody asked for before
    // the menu could draw. This fetches the chosen one, blocking, with the
    // loading screen already up. See src/util/WebAssets.h.
    //
    // Here rather than in the loading state machine because loadMapPack() and
    // the multiplayer client reach this function without going through it, and
    // a map that downloads on one path and 404s on another is worse than
    // either.
    odEnsureAsset(odmPath);

    // Through odFile, not ifstream: on Android the .odmap lives inside the APK
    // and only AAssetManager can reach it. See OdFile.h.
    const std::string zipBytes = odFile::readAll(odmPath);
    if (zipBytes.empty()) return false;
    std::vector<uint8_t> zipData(zipBytes.begin(), zipBytes.end());

    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, zipData.data(), zipData.size(), 0))
        return false;

    // A SIZE CEILING, BEFORE ANYTHING IS INFLATED. A map is a file people
    // share, and miniz allocates whatever an entry's header says it expands
    // to: a few-kilobyte archive declaring gigabytes would take the process
    // down -- the web build first, with a fixed heap. The shipped world map
    // is about 3 MB unpacked, so these leave a custom map vast room.
    {
        constexpr mz_uint64 kMaxEntry = 512ull << 20, kMaxTotal = 1ull << 30;
        mz_uint64 total = 0;
        const mz_uint nAll = mz_zip_reader_get_num_files(&zip);
        for (mz_uint i = 0; i < nAll; ++i) {
            mz_zip_archive_file_stat st{};
            if (!mz_zip_reader_file_stat(&zip, i, &st)) continue;
            total += st.m_uncomp_size;
            if (st.m_uncomp_size > kMaxEntry || total > kMaxTotal) {
                LoadLog() << "  Refused " << odmPath << ": \"" << st.m_filename
                          << "\" expands past the map size limit" << std::endl;
                mz_zip_reader_end(&zip);
                return false;
            }
        }
    }

    struct FileEntry { std::string name; void* data; size_t size; };
    // Dynamic — a map can carry far more than a small fixed cap once custom
    // flag SVGs and script files are added (the old fixed-size[128] array
    // silently truncated and dropped scripts/late-appended entries).
    std::vector<FileEntry> entries;
    entries.reserve(256);
    const char* needed[] = {"land_sea.png", "provinces.png", "provinces.json", "countries.json",
                            "metadata.json", "population.json", "political_compass.json",
                            "minorities.json", "minority_colors.json", "starting_policies.json",
                            "country_compass.json", "starting_minority_policies.json", "thumb.png",
                            "resources.json", "relations.json", "claims.json", "ports.json",
                            "armies.json", "ships.json", "policies.json", "districts.json",
                            // A new map file is invisible until it is named here:
                            // this list is what gets unpacked, and everything
                            // downstream reads m_odmJsonData. history.json was
                            // written, zipped and loaded correctly and still did
                            // nothing, because nothing ever took it out of the
                            // archive.
                            "history.json", "air.json", "monuments.json"};
    int found = 0;
    int neededCount = sizeof(needed) / sizeof(needed[0]);

    for (int fi = 0; fi < neededCount; ++fi) {
        int idx = mz_zip_reader_locate_file(&zip, needed[fi], nullptr, 0);
        if (idx < 0) continue;
        size_t outSize = 0;
        void* outData = odZipExtract(&zip, idx, &outSize);
        if (!outData) continue;
        entries.push_back({needed[fi], outData, outSize});
        found++;
    }

    // A map stored already reduced (map/ReducedMap.h) loads only into a world
    // at its own divisor, and brings the full-resolution adjacency and land
    // mask its rasters can no longer show. The mask is inflated straight into
    // the vector that keeps it: on a machine with no MMU a second 4 MB block
    // may not exist.
    odmap::ReducedHeader reduced;
    std::vector<unsigned char> reducedLandBits;
    {
        const int ri = mz_zip_reader_locate_file(&zip, odmap::kReducedEntry, nullptr, 0);
        if (ri >= 0) {
            std::string why;
            size_t rsize = 0;
            void* rdata = odZipExtract(&zip, (mz_uint)ri, &rsize);
            const bool parsed = rdata && odmap::parseReduced(rdata, rsize, reduced, &why);
            if (rdata) mz_free(rdata);
            if (parsed && reduced.divisor != odmap::rasterDivisor())
                why = "it was reduced for a 1/" + std::to_string(reduced.divisor) + " world and this one is 1/" +
                      std::to_string(odmap::rasterDivisor());
            const size_t want = ((size_t)reduced.fullWidth * (size_t)reduced.fullHeight + 7) / 8;
            const int li = why.empty() ? mz_zip_reader_locate_file(&zip, odmap::kLandFullEntry, nullptr, 0) : -1;
            mz_zip_archive_file_stat lst{};
            if (why.empty() && (li < 0 || !mz_zip_reader_file_stat(&zip, (mz_uint)li, &lst) ||
                                lst.m_uncomp_size != want))
                why = "its full-resolution land mask is missing or the wrong size";
            if (why.empty()) {
                reducedLandBits.resize(want);
                if (!mz_zip_reader_extract_to_mem(&zip, (mz_uint)li, reducedLandBits.data(), want, 0))
                    why = "its full-resolution land mask did not inflate";
            }
            if (!why.empty()) {
                if (parsed || rdata) LoadLog() << "  Reduced map refused: " << why << std::endl;
                else LoadLog() << "  Reduced map refused: unreadable reduced.bin" << std::endl;
                mz_zip_reader_end(&zip);
                for (auto& e : entries) free(e.data);
                return false;
            }
        }
    }
    const int preReduced = reduced.divisor > 0 ? reduced.divisor : 1;

    // Scan for scripts/ entries, licenses/, symbols/, and flags/ SVGs in the archive
    m_loadedMapHasScripts = false;
    {
        int numEntries = mz_zip_reader_get_num_files(&zip);
        for (int zi = 0; zi < numEntries; ++zi) {
            mz_zip_archive_file_stat fstat;
            if (mz_zip_reader_file_stat(&zip, zi, &fstat)) {
                std::string entryName = fstat.m_filename;
                if (entryName.rfind("scripts/", 0) == 0 && entryName.size() > 8) {
                    m_loadedMapHasScripts = true;
                    break;
                }
            }
        }
        // Extract license, symbol, flag SVG, and script entries (not in needed[] list)
        for (int zi = 0; zi < numEntries; ++zi) {
            mz_zip_archive_file_stat fstat;
            if (mz_zip_reader_file_stat(&zip, zi, &fstat)) {
                std::string entryName = fstat.m_filename;
                if (entryName.empty() || entryName.back() == '/') continue; // directory marker
                bool isScript = entryName.rfind("scripts/", 0) == 0;
                // comms/ and dialog/ carry a map's own cast and its dialogue.
                // They are kept in memory rather than written out: the
                // portraits are loaded from these bytes directly, so a map's
                // art never lands on the player's disk.
                // lang/ is the map's own words in other languages (mapText).
                bool isCast = entryName.rfind("comms/", 0) == 0 || entryName.rfind("dialog/", 0) == 0 ||
                              entryName.rfind("lang/", 0) == 0;
                if (entryName.rfind("licenses/", 0) == 0 || entryName.rfind("symbols/", 0) == 0 ||
                    // Flags travel in the archive, SVG or PNG. A scenario's own
                    // flags (e.g. the ancient powers of a 50 BC map) are PNGs that
                    // live nowhere on disk, so they must come out of here into
                    // m_odmJsonData -- FlagRenderer::render() looks the imagePath
                    // up there first (src/renderer/FlagRenderer.cpp). Extracting
                    // only .svg left those PNG flags grey.
                    (entryName.rfind("flags/", 0) == 0 &&
                     (entryName.find(".svg") != std::string::npos ||
                      entryName.find(".png") != std::string::npos)) ||
                    isScript || isCast) {
                    // Check if already extracted
                    bool already = false;
                    for (auto& e : entries) if (e.name == entryName) { already = true; break; }
                    if (already) continue;
                    size_t outSize = 0;
                    void* outData = odZipExtract(&zip, zi, &outSize);
                    if (!outData) continue;
                    entries.push_back({entryName, outData, outSize});
                    found++;
                }
            }
        }
    }

    mz_zip_reader_end(&zip);

    if (found < 5) {
        for (auto& e : entries) free(e.data);
        LoadLog() << "  Incomplete .odmap archive" << std::endl;
        return false;
    }

    for (int i = 0; i < found; ++i) {
        auto& e = entries[i];
        if (e.name == "land_sea.png") {
            // No texture: see LandSeaMap::loadFromMemory. The political layer
            // covers every pixel of it, so it was 128 MB of GPU memory (twice
            // that with the driver's copy) and a full-screen draw per frame
            // that nobody could see.
            // A dedicated server reads the mask and nothing else, a row at a
            // time: the 128 MB image never exists. See LandSeaMap.h.
            // The game only ever asks this layer isLand(x, y) -- one bit -- so
            // the row loader builds that 1/32-size mask WITHOUT the 8192x4096
            // RGBA ever existing. The old game path decoded the full 128 MB and
            // freed it a line later (dropPixels), but a transient still raises
            // the wasm heap's high-water mark for good -- and that mark (810 MB
            // here: the province layer and this one, both decoded at once) is
            // what an iOS tab is killed on when a 4 GB phone loads a world. So
            // always take the row path the dedicated server already took; it
            // ends in exactly the state dropPixels() did (mask only, no image,
            // no texture). The map editor owns a separate LandSeaMap and never
            // comes through here.
            m_landSea.loadMaskFromMemory(e.data, (int)e.size, preReduced);
            if (preReduced > 1)
                m_landSea.setFullMask(std::move(reducedLandBits), reduced.fullWidth, reduced.fullHeight);
            continue;
        }
        else if (e.name == "provinces.png" || e.name == "provinces.json") {
            // Need both png + json — load when we have json too
        }
    }

    // Load provinces (need both image and json)
    void* pngData = nullptr; size_t pngSize = 0;
    std::string jsonStr;
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "provinces.png") {
            pngData = entries[i].data;
            pngSize = entries[i].size;
        } else if (entries[i].name == "provinces.json") {
            jsonStr.assign(static_cast<char*>(entries[i].data), entries[i].size);
        }
    }
    if (pngData && !jsonStr.empty()) {
        // Straight into the compact index on a dedicated server, which never
        // draws the map and has 512 MB on a free host. See ProvinceMap.h.
        // A reduced world (RasterScale.h) is sampled as the rows stream in,
        // so it always takes the compact path.
        if (m_compactRaster || odmap::rasterDivisor() > 1)
            m_provinces.loadCompactFromMemory(pngData, (int)pngSize, jsonStr, preReduced);
        else                 m_provinces.loadFromMemory(pngData, (int)pngSize, jsonStr);
        if (preReduced > 1) m_provinces.setFullResolutionAdjacency(std::move(reduced.adjacency));
    }

    // Load countries
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "countries.json") {
            std::string cJson(static_cast<char*>(entries[i].data), entries[i].size);
            m_countries.loadFromJson(cJson);
            // Fix missing/empty ISO codes from legacy .odmap data
            for (auto& [cid, c] : m_countries.getAll()) {
                if (c.isoA3.empty() || c.isoA3 == "-99") {
                    static const std::unordered_map<std::string, std::string> isoFallback = {
                        {"Afghanistan","AFG"},{"Albania","ALB"},{"Algeria","DZA"},{"Andorra","AND"},
                        {"Angola","AGO"},{"Antigua and Barbuda","ATG"},{"Argentina","ARG"},{"Armenia","ARM"},
                        {"Australia","AUS"},{"Austria","AUT"},{"Azerbaijan","AZE"},{"Bahamas","BHS"},
                        {"Bahrain","BHR"},{"Bangladesh","BGD"},{"Barbados","BRB"},{"Belarus","BLR"},
                        {"Belgium","BEL"},{"Belize","BLZ"},{"Benin","BEN"},{"Bhutan","BTN"},
                        {"Bolivia","BOL"},{"Bosnia and Herzegovina","BIH"},{"Botswana","BWA"},{"Brazil","BRA"},
                        {"Brunei","BRN"},{"Bulgaria","BGR"},{"Burkina Faso","BFA"},{"Burundi","BDI"},
                        {"Cambodia","KHM"},{"Cameroon","CMR"},{"Canada","CAN"},{"Cape Verde","CPV"},
                        {"Central African Republic","CAF"},{"Chad","TCD"},{"Chile","CHL"},{"China","CHN"},
                        {"Colombia","COL"},{"Comoros","COM"},{"Congo","COG"},{"Costa Rica","CRI"},
                        {"Croatia","HRV"},{"Cuba","CUB"},{"Cyprus","CYP"},{"Czech Republic","CZE"},
                        {"Denmark","DNK"},{"Djibouti","DJI"},{"Dominica","DMA"},{"Dominican Republic","DOM"},
                        {"DR Congo","COD"},{"East Timor","TLS"},{"Ecuador","ECU"},{"Egypt","EGY"},
                        {"El Salvador","SLV"},{"Equatorial Guinea","GNQ"},{"Eritrea","ERI"},{"Estonia","EST"},
                        {"Eswatini","SWZ"},{"Ethiopia","ETH"},{"Fiji","FJI"},{"Finland","FIN"},
                        {"France","FRA"},{"Gabon","GAB"},{"Gambia","GMB"},{"Georgia","GEO"},
                        {"Germany","DEU"},{"Ghana","GHA"},{"Greece","GRC"},{"Grenada","GRD"},
                        {"Guatemala","GTM"},{"Guinea","GIN"},{"Guinea-Bissau","GNB"},{"Guyana","GUY"},
                        {"Haiti","HTI"},{"Honduras","HND"},{"Hungary","HUN"},{"Iceland","ISL"},
                        {"India","IND"},{"Indonesia","IDN"},{"Iran","IRN"},{"Iraq","IRQ"},
                        {"Ireland","IRL"},{"Israel","ISR"},{"Italy","ITA"},{"Ivory Coast","CIV"},
                        {"Jamaica","JAM"},{"Japan","JPN"},{"Jordan","JOR"},{"Kazakhstan","KAZ"},
                        {"Kenya","KEN"},{"Kiribati","KIR"},{"Kuwait","KWT"},{"Kyrgyzstan","KGZ"},
                        {"Laos","LAO"},{"Latvia","LVA"},{"Lebanon","LBN"},{"Lesotho","LSO"},
                        {"Liberia","LBR"},{"Libya","LBY"},{"Liechtenstein","LIE"},{"Lithuania","LTU"},
                        {"Luxembourg","LUX"},{"Madagascar","MDG"},{"Malawi","MWI"},{"Malaysia","MYS"},
                        {"Maldives","MDV"},{"Mali","MLI"},{"Malta","MLT"},{"Marshall Islands","MHL"},
                        {"Mauritania","MRT"},{"Mauritius","MUS"},{"Mexico","MEX"},{"Micronesia","FSM"},
                        {"Moldova","MDA"},{"Monaco","MCO"},{"Mongolia","MNG"},{"Montenegro","MNE"},
                        {"Morocco","MAR"},{"Mozambique","MOZ"},{"Myanmar","MMR"},{"Namibia","NAM"},
                        {"Nauru","NRU"},{"Nepal","NPL"},{"Netherlands","NLD"},{"New Zealand","NZL"},
                        {"Nicaragua","NIC"},{"Niger","NER"},{"Nigeria","NGA"},{"North Korea","PRK"},
                        {"North Macedonia","MKD"},{"Norway","NOR"},{"Oman","OMN"},{"Pakistan","PAK"},
                        {"Palau","PLW"},{"Palestine","PSE"},{"Panama","PAN"},{"Papua New Guinea","PNG"},
                        {"Paraguay","PRY"},{"Peru","PER"},{"Philippines","PHL"},{"Poland","POL"},
                        {"Portugal","PRT"},{"Qatar","QAT"},{"Romania","ROU"},{"Russia","RUS"},
                        {"Rwanda","RWA"},{"Saint Kitts and Nevis","KNA"},{"Saint Lucia","LCA"},
                        {"Saint Vincent and the Grenadines","VCT"},{"Samoa","WSM"},{"San Marino","SMR"},
                        {"Sao Tome and Principe","STP"},{"Saudi Arabia","SAU"},{"Senegal","SEN"},
                        {"Serbia","SRB"},{"Seychelles","SYC"},{"Sierra Leone","SLE"},{"Singapore","SGP"},
                        {"Slovakia","SVK"},{"Slovenia","SVN"},{"Solomon Islands","SLB"},{"Somalia","SOM"},
                        {"South Africa","ZAF"},{"South Korea","KOR"},{"South Sudan","SSD"},{"Spain","ESP"},
                        {"Sri Lanka","LKA"},{"Sudan","SDN"},{"Suriname","SUR"},{"Sweden","SWE"},
                        {"Switzerland","CHE"},{"Syria","SYR"},{"Taiwan","TWN"},{"Tajikistan","TJK"},
                        {"Tanzania","TZA"},{"Thailand","THA"},{"Togo","TGO"},{"Tonga","TON"},
                        {"Trinidad and Tobago","TTO"},{"Tunisia","TUN"},{"Turkey","TUR"},{"Turkmenistan","TKM"},
                        {"Tuvalu","TUV"},{"Uganda","UGA"},{"Ukraine","UKR"},{"United Arab Emirates","ARE"},
                        {"United Kingdom","GBR"},{"United States","USA"},{"Uruguay","URY"},{"Uzbekistan","UZB"},
                        {"Vanuatu","VUT"},{"Vatican","VAT"},{"Venezuela","VEN"},{"Vietnam","VNM"},
                        {"Yemen","YEM"},{"Zambia","ZMB"},{"Zimbabwe","ZWE"},
                        // Non-UN / disputed
                        {"Kosovo","XKV"},{"Somaliland","XSO"},{"N. Cyprus","XNC"},{"Abkhazia","ABH"},
                        {"S. Ossetia","RSO"},{"W. Sahara","ESH"},{"Transnistria","PMA"},
                    };
                    auto fit = isoFallback.find(c.name);
                    if (fit != isoFallback.end())
                        c.isoA3 = fit->second;
                }
            }
            break;
        }
    }

    // Extract metadata
    m_mapDate.clear();
    m_mapCampaignId.clear();
    m_mapPlayerIso.clear();
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "metadata.json") {
            std::string metaStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto meta = nlohmann::json::parse(metaStr);
                if (meta.contains("map_date") && meta["map_date"].is_string())
                    m_mapDate = meta["map_date"].get<std::string>(); m_worldStartDate = m_mapDate; m_worldMapName = meta.value("name", std::string());
                if (meta.contains("campaign_id") && meta["campaign_id"].is_string())
                    m_mapCampaignId = meta["campaign_id"].get<std::string>();
                if (meta.contains("player") && meta["player"].is_string())
                    m_mapPlayerIso = meta["player"].get<std::string>();
                // A campaign whose story needs governments in exile (Poland
                // fights on from London) says so, rather than depending on the
                // player's Experimental setting. Only ever turns the rule ON:
                // the new-world doors decided it before the map was read.
                if (meta.contains("exile_world") && meta["exile_world"].is_boolean() &&
                    meta["exile_world"].get<bool>())
                    m_exileWorld = true;
                // ONLY EVER TURNS IT ON. The archive was already scanned for
                // scripts/ entries above, and metadata is a claim about the
                // archive rather than the archive itself: a map whose metadata
                // was written before its scripts were added would otherwise
                // carry scripts that silently never run.
                if (meta.contains("has_scripts") && meta["has_scripts"].is_boolean())
                    m_loadedMapHasScripts = m_loadedMapHasScripts || meta["has_scripts"].get<bool>();
            } catch (...) {}
            break;
        }
    }

    // Extract population data
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "population.json") {
            std::string popStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto popJson = nlohmann::json::parse(popStr);
                for (auto& [provStr, popVal] : popJson.items()) {
                    int pid = std::stoi(provStr);
                    m_provincePopulations[pid] = popVal.get<long long>();
                }
            } catch (...) {}
            break;
        }
    }

    // Extract political compass data
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "political_compass.json") {
            std::string compStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto compJson = nlohmann::json::parse(compStr);
                for (auto& [provStr, comp] : compJson.items()) {
                    int pid = std::stoi(provStr);
                    float left = comp["left"].get<float>();
                    float auth = comp["auth"].get<float>();
                    m_provinceCompass[pid] = makeCompassVec(-left, -auth);   // see the note at the country loader
                }
            } catch (...) {}
            break;
        }
    }

    // Extract starting policies
    m_startingPolicies.clear();
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "starting_policies.json") {
            std::string spStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto spJson = nlohmann::json::parse(spStr);
                if (spJson.contains("starting_policies")) {
                    for (auto& [iso, policies] : spJson["starting_policies"].items()) {
                        std::vector<std::string> vec;
                        for (auto& p : policies) vec.push_back(p.get<std::string>());
                        m_startingPolicies[iso] = std::move(vec);
                    }
                }
            } catch (const std::exception& e) {
                LoadLog() << "  Failed to parse starting_policies.json: " << e.what() << std::endl;
            }
            break;
        }
    }

    // Extract country compass data
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "country_compass.json") {
            std::string ccStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto ccJson = nlohmann::json::parse(ccStr);
                for (auto& [iso, comp] : ccJson.items()) {
                    float left = comp["left"].get<float>();
                    float auth = comp["auth"].get<float>();
                    for (auto& [cid, c] : m_countries.getAll()) {
                        if (c.isoA3 == iso) {
                            // Negated on both axes, exactly as m_provinceCompass
                            // is — see the loose-file loader above for why the
                            // two must always be converted together.
                            m_countryCompass[cid] = makeCompass(-left, -auth);
                            break;
                        }
                    }
                }
            } catch (...) {}
            break;
        }
    }

    // Extract starting minority policies
    m_startingMinorityPolicies.clear();
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "starting_minority_policies.json") {
            std::string smpStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto smpJson = nlohmann::json::parse(smpStr);
                for (auto& [iso, minorities] : smpJson.items()) {
                    std::unordered_map<std::string, std::vector<int>> perMinority;
                    for (auto& [mname, opts] : minorities.items()) {
                        std::vector<int> vec;
                        for (auto& o : opts) vec.push_back(o.get<int>());
                        perMinority[mname] = std::move(vec);
                    }
                    m_startingMinorityPolicies[iso] = std::move(perMinority);
                }
            } catch (...) {}
            break;
        }
    }

    // Extract minority data
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "minorities.json") {
            std::string mStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto mJson = nlohmann::json::parse(mStr);
                for (auto& [provStr, groups] : mJson.items()) {
                    int pid = std::stoi(provStr);
                    std::vector<MinorityGroup> vec;
                    for (auto& g : groups)
                        vec.push_back({g["n"].get<std::string>(), g["p"].get<float>()});
                    if (!vec.empty()) m_provinceMinorities[pid] = std::move(vec);
                }
                LoadLog() << "  Loaded minorities for " << m_provinceMinorities.size() << " provinces" << std::endl;
            } catch (const std::exception& e) {
                LoadLog() << "  Failed to parse minorities.json: " << e.what() << std::endl;
            }
            break;
        }
    }
    // Extract minority colors
    for (int i = 0; i < found; ++i) {
        if (entries[i].name == "minority_colors.json") {
            std::string mcStr(static_cast<char*>(entries[i].data), entries[i].size);
            try {
                auto cJson = nlohmann::json::parse(mcStr);
                for (auto& [name, rgb] : cJson.items()) {
                    auto& arr = rgb;
                    m_minorityColors[name] = {(uint8_t)(int)arr[0], (uint8_t)(int)arr[1], (uint8_t)(int)arr[2], 255};
                }
                LoadLog() << "  Loaded " << m_minorityColors.size() << " minority colors" << std::endl;
            } catch (const std::exception& e) {
                LoadLog() << "  Failed to parse minority_colors.json: " << e.what() << std::endl;
            }
            break;
        }
    }

    // Store JSON/script/SVG data in memory (no disk writes). Binary map
    // images are loaded directly above and skipped here. Script bodies MUST
    // be kept — ScriptEngine::runScripts() reads them out of this map.
    m_odmJsonData.clear();
    for (auto& e : entries) {
        const std::string& name = e.name;
        if (name == "land_sea.png" || name == "provinces.png" || name == "political.png" ||
            name == "thumb.png" || name == odmap::kReducedEntry) continue;
        m_odmJsonData[name] = std::string(static_cast<char*>(e.data), e.size);
    }

    // ── The map's own account of what its countries did ──
    //
    // Here, next to the unpacking, and NOT beside the sky it resembles: the sky
    // load sits inside a block guarded on the renderer, so a headless run --
    // --simulate, the bench, a dedicated server -- would have skipped it, and
    // the AI is exactly what this feature is for. Optional; a map without one
    // behaves as it always has, and a malformed one is ignored rather than
    // refused.
    m_countryDoctrines.clear();
    {
        auto h = m_odmJsonData.find("history.json");
        if (h != m_odmJsonData.end()) {
            if (history::parse(h->second, m_countryDoctrines))
                LoadLog() << "  history.json: " << m_countryDoctrines.size()
                          << " countries with a doctrine" << std::endl;
            else
                LoadLog() << "  history.json present but unreadable; ignored" << std::endl;
        }
    }

    // Free all extracted data
    for (auto& e : entries) free(e.data);

    if (!m_provinces.getWidth()) {
        LoadLog() << "  Failed to load provinces from .odmap" << std::endl;
        return false;
    }

    return true;
}

void Game::unloadGameData() {
    // Whatever world comes next, its first turn must not be diffed against
    // this one's -- that would read a load as a war of conquest.
    achWorldStarted(false);
    // Fog belongs to the world being unloaded. The next one sets it at its own
    // door (new world) or from its own save (loaded world).
    m_fogOfWar = false;
    m_exileWorld = false;
    m_atrocities = false;   // likewise: set at the new world's door, or by its save
    m_popProgrammes.clear();
    m_popOrders.clear();
    m_remembrance.clear();
    m_historyFired.clear();
    m_mpPopOps.clear();
    m_worldMapName.clear();
    m_worldStartDate.clear();
    m_exiles.clear();
    m_provinceHomeOwner.clear();
    // The news desk forgets the old world: its first look at the next one is
    // a baseline, not a story about everyone in it appearing at once.
    m_newsLedger = NewsLedger{};
    m_newsLastTurn = m_newsLlmLastTurn = -100;
    readSpyState(nlohmann::json::object());   // clears every operation and grant
    // Persist the AI model before tearing the world down (destructor saves)
    if (m_ai) { delete m_ai; m_ai = nullptr; }
    m_rebellionsThisTurnByCid.clear();
    m_eliminatedCids.clear();
    // Return the big per-pixel buffers to the OS (swap-with-empty frees
    // capacity; clear() alone would keep it reserved). At 33.5M pixels these
    // total well over a gigabyte — leaving them resident while the NEXT map is
    // generated is what pushes long training runs into an out-of-memory kill.
    m_countryPixelCount.clear();
    std::vector<uint32_t>().swap(m_provinceEdgePixels);
    std::vector<PixelBox>().swap(m_provinceBounds);
    std::vector<Color>().swap(m_sheetOverlayBuf);   // painted on these provinces
    m_districtMap.fitKey = m_claimsMap.fitKey = m_dealMap.fitKey = m_profileMap.fitKey = -1;
    std::unordered_map<int, PixelRuns>().swap(m_provincePixels);
    std::vector<uint8_t>().swap(m_gradientDist);
    m_borderDistanceSent = false;
    std::vector<Color>().swap(m_popTable);
    std::vector<Color>().swap(m_resourceTable);
    m_resourceTableIdx = -1;
    // Clean up script engine
    if (m_scriptEngine) { delete m_scriptEngine; m_scriptEngine = nullptr; }
    resetCampaignState();
    m_scriptErrors.clear();
    m_scriptErrorTimer = 0;

    // Unload country flags
    for (auto& [id, tex] : m_countryFlags) {
        if (tex.id > 0) UnloadTexture(tex);
    }
    m_countryFlags.clear();

    // Unload icons
    auto unload = [](Texture2D& tex) { if (tex.id > 0) { UnloadTexture(tex); tex = {}; } };
    unload(m_iconPopulation);
    unload(m_iconIndustry);
    unload(m_iconDefence);
    unload(m_iconRelations);
    unload(m_iconArmyNav);
    unload(m_iconNavy);
    unload(m_iconResources);
    unload(m_iconCountryNames);
    unload(m_iconPolicies);
    unload(m_iconEconomy);
    unload(m_iconClaims);
    unload(m_iconResearch);
    unloadGoodsIcons();
    unload(m_ceasefireOverlayTex);
    unload(m_popupTermsMapTex);
    // Province ids belong to the map being torn down, so the cached shading is
    // meaningless against the next one. Key 0 is never a popup id (pushPopup
    // pre-increments), so this forces a rebuild rather than matching by luck.
    std::vector<Color>().swap(m_popupTermsMapBuf);
    m_popupTermsMapKey = 0;
    m_popupTermsMapEmpty = false;

    // Delete renderer
    delete m_renderer;
    m_renderer = nullptr;
    m_politicalTex = {};   // it was the renderer's

    // Clear thumbnail cache
    clearThumbCache();

    // Clear game data containers to free heap memory (important for Emscripten reload)
    // The province table itself, which nothing ever cleared.
    //
    // Every other per-map container below was reset here; m_provinces was not,
    // and loading a map only ADDS the provinces that map defines. Province ids
    // come from pixel colour, so consecutive maps overlap only partially — and
    // every province unique to the OLD map survived the rotation still owned by
    // whoever held it there.
    //
    // Those owners do not exist on the new map. Their cids resolve to no
    // country, which makes the provinces permanently un-conquerable (the AI's
    // attack and declare-war paths both bail on a null Country) and permanently
    // "alive" in the trainer's country count. Rebel ids created at runtime came
    // across too: a fresh map would load owned by breakaway states from the
    // previous one. Measured on a five-map rotation: 75 provinces held by five
    // ghost countries and nineteen ghost rebels, on turn one.
    m_provinces.clear();
    m_provinceIndustry.clear();
    m_provincePopulations.clear();
    m_provinceCompass.clear();
    m_provinceMinorities.clear();
    m_provincePorts.clear();
    m_provinceArmies.clear();
    m_provinceResources.clear();
    m_claimsByProvince.clear();
    m_ships.clear();
    m_shipRoutePreview.clear();   // display cache; belongs to the world going away
    m_battles.clear();            // unfinished fights belong to the old world
    m_pendingWithdraws.clear();
    m_relations.clear();
    // Reputation is world state like any other: a new or loaded world must not
    // inherit who lied to whom in the last one.
    m_credibility.clear();
    m_openClaims.clear();
    m_credibilityHits = 0;
    m_credibilityLow = 1.0f;
    m_pendingMoveOrders.clear();
    m_pendingUpgrades.clear();
    m_pendingSpecializations.clear();
    m_specTax.clear();   // sector tax rates belong to the world
    m_pendingRecruitments.clear();
    m_pendingDisbandOrders.clear();
    m_pendingDiplomaticActions.clear();
    // Ship/artillery queues were never cleared here, so orders (with ship
    // indices and province ids from the OLD world) leaked into the next one —
    // AI training rotates maps in-process, so a stale bombard/disembark could
    // fire at whatever ship or province happened to reuse the id.
    m_pendingShipMoveOrders.clear();
    m_pendingShipEngageOrders.clear();
    m_pendingShipBombardOrders.clear();
    m_pendingShipDisembarks.clear();
    m_pendingShipBuilds.clear();
    m_pendingScrapShips.clear();
    m_pendingEmbarkations.clear();
    m_pendingArtilleryOrders.clear();
    m_researchNodes.clear();
    m_countryResearched.clear();
    activePolicies().clear();
    countryActivePolicyIndices().clear();
    m_ethnicPolicies.clear();
    m_ethnicPolicyCategories.clear();
    m_minorityAlignmentDrift.clear();
    // Or the next world's countries inherit twenty points of rebellion chance
    // from whoever went broke in the last one. Training rotates maps in-process,
    // so this is not a theoretical leak.
    m_bankruptCountries.clear();
    m_minorityColors.clear();
    m_startingPolicies.clear();
    m_startingMinorityPolicies.clear();
    m_incomeHistory.clear();
    m_playableCountryIds.clear();
    m_rebelFlagSvgs.clear();
    // Country-keyed state. CountryMap::loadFromJson MERGES into the existing
    // map, so without these clears every world load inherited the previous
    // world's countries (stale rebels included) — 25-country maps came up
    // with 100+ countries after a few loads.
    m_countries.clear();
    m_claims.clear();
    m_isoToCid.clear();
    m_countryCompass.clear();
    m_countryPacification.clear();
    // Country ids are reused across maps, so leaving this behind would charge a
    // fresh country for a war the previous map's cid 7 was dragged into.
    m_countryWarWeariness.clear();
    // Province ids are reused across maps too, so a cooldown left behind would
    // silently make an unrelated province on the next map unrebellable.
    m_provinceRebellionCooldown.clear();
    m_callToArmsCooldown.clear();
    m_countryBalances.clear();
    m_pendingCeasefireTerms.clear();
    m_acceptedCeasefireTerms.clear();
    m_countryResearchAllocation.clear();
    // The military budget is about countries of THIS world.
    m_countryMilitaryBudget.clear();
    m_provinceAir.clear();
    m_countryAirDesigns.clear();
    m_provinceAircraft.clear();
    m_airOrders.clear();
    m_nextAirOrderId = 1;
    m_airMissions.clear();
    m_monuments.clear();          // or they stood in the next world too
    m_monumentEffects.clear();
    m_pendingMonumentMoves.clear();
    m_monumentMovePick = 0;
    // A release being chosen belongs to the world it was started in.
    m_releasePickMode = 0;
    m_releasePickProvs.clear();
    m_releasePickPool.clear();
    m_airRebaseTo = 0;
    m_nextAirMissionId = 1;
    m_airPlanning = false;
    m_airHeat.clear();
    m_airHeatKey.clear();
    m_mpAirOps.clear();
    m_airDraft = odair::Design{};
    m_airDraftFrom = 0;
    m_airDesignMsg.clear();
    m_airLastOrder = {};
    m_airOrderField = 0;
    m_provinceDesertionUnrest.clear();
    m_countryDesertersLastTurn.clear();
    m_countryResearchPoints.clear();
    m_countryResearchActive.clear();
    m_countryResearchInvested.clear();
    // Remote players' plans and requests are about countries of THIS world.
    m_countryResearchPlan.clear();
    m_mpInbox.clear();
    m_mpInboxSeq = 0;
    m_mpPolicyOps.clear();
    m_mpDiploAnswers.clear();
    m_mpInboxShown.clear();
    m_mpMirroredTurn = -1;
    // All countries were just cleared, so every rebel cid is free again.
    // Without this reset the counter climbed monotonically across worlds —
    // AI self-play (thousands of rebels per session) walked it into the
    // SPC/UNC/BLC sentinel ids and past 65535. Save loads that carry live
    // rebels re-bump it via restoreRebels()/synthesizeMissingRebels().
    m_nextRebelCid = REBEL_CID_MIN;
    m_playerCountryId = 0;
    m_lastPanelCountryId = -1;
    m_lastIncomeCountryId = -1;
}

void Game::scanDirectory(const std::string& dir, const std::string& ext, std::vector<std::string>& out) {
    out.clear();
    // std::filesystem, not dirent.h: MSVC has no such header, so this file
    // could not compile on Windows at all. The error_code overload keeps the
    // old behaviour of returning quietly when the directory is not there --
    // the throwing overload would turn a missing folder into a crash.
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        // "." and ".." are never yielded, so the checks readdir needed are gone.
        std::string name = e.path().filename().string();
        if (name.size() >= ext.size() && name.substr(name.size() - ext.size()) == ext) {
            out.push_back(name);
        }
    }
    std::sort(out.begin(), out.end());
}

bool Game::loadGameDataStep1() {
    // Load resource data from in-memory .odmap data or fall back to file
    std::string json;
    auto it = m_odmJsonData.find("resources.json");
    if (it != m_odmJsonData.end()) {
        json = it->second;
    } else {
        LoadLog() << "  resources.json not found in .odmap archive" << std::endl;
        return true;
    }
    if (json.empty()) return true;
    try {
        auto resJson = nlohmann::json::parse(json);
        int pumpTick = 0;
        for (auto& [provStr, res] : resJson.items()) {
            // Sixteen hundred provinces, each with five resource objects. One
            // parse is nothing; the loop over all of them is not.
            if ((++pumpTick & 63) == 0) Audio::get().pump();
            int pid = std::stoi(provStr);
            ProvinceResources pr;
            // Tolerate missing keys (older/procedural maps omit absent resources)
            auto readRes = [&](const char* key) -> ProvinceResource {
                if (!res.contains(key)) return {0.0f, 0.0f};
                auto& o = res[key];
                return {o.value("a", 0.0f), o.value("b", 0.0f)};
            };
            pr.oil = readRes("oil");
            pr.gold = readRes("gold");
            pr.rubber = readRes("rubber");
            pr.gemstones = readRes("gemstones");
            pr.metal = readRes("metal");
            m_provinceResources[pid] = pr;
            if (res.contains("industry")) {
                auto& ind = res["industry"];
                ProvinceIndustry pi;
                pi.level = ind.value("level", 0);
                pi.income = ind.value("income", 0.0f);
                pi.specialization = ind.value("specialization", std::string());
                pi.resourceIncome = ind.value("resourceIncome", 0.0f);
                pi.popIncome = ind.value("popIncome", 0.0f);
                pi.popModifier = ind.value("popModifier", 1.0f);
                m_provinceIndustry[pid] = pi;
            }
            if (res.contains("fortification")) {
                auto indIt = m_provinceIndustry.find(pid);
                if (indIt != m_provinceIndustry.end()) {
                    indIt->second.fortification = res.value("fortification", 0);
                } else {
                    ProvinceIndustry pi;
                    pi.fortification = res.value("fortification", 0);
                    m_provinceIndustry[pid] = pi;
                }
            }
        }
        LoadLog() << "  Loaded resources for " << m_provinceResources.size() << " provinces" << std::endl;
    } catch (...) {
        LoadLog() << "  Failed to parse resources.json" << std::endl;
    }
    return true;
}

bool Game::loadGameDataStep2() {
    printf("[LOAD] loadGameDataStep2: m_dataDir='%s'\n", m_dataDir.c_str());
    // Load from in-memory .odmap data only (no filesystem fallback for per-map data)
    auto loadJson = [&](const std::string& name) -> std::string {
        // Every section of this phase comes through here exactly once, which
        // makes it the one place that sits between two parses. Measured on the
        // web, this phase was the last unpumped stall of a load -- about a
        // second, after everything else had been fixed. Putting the yield in
        // the accessor rather than between the blocks means a section added
        // later is covered without anyone remembering to.
        Audio::get().pump();
        auto it = m_odmJsonData.find(name);
        if (it != m_odmJsonData.end()) return it->second;
        return {};
    };

    // Load relations data
    {
        std::string json = loadJson("relations.json");
        if (!json.empty()) {
            try {
                auto j = nlohmann::json::parse(json);
                for (auto& [iso, targets] : j.items()) {
                    for (auto& [targetIso, relType] : targets.items()) {
                        CountryRelation cr;
                        if (relType.is_object()) {
                            cr.war = relType.value("war", false);
                            cr.alliance = relType.value("ally", false);
                            cr.nonAggression = relType.value("nonAggression", false);
                            cr.guarantee = relType.value("guarantee", false);
                        } else if (relType.is_string()) {
                            std::string rt = relType.get<std::string>();
                            if (rt == "war") cr.war = true;
                            else if (rt == "alliance") cr.alliance = true;
                            else if (rt == "nonAggression") cr.nonAggression = true;
                            else if (rt == "guarantee") cr.guarantee = true;
                        }
                        m_relations[iso][targetIso] = cr;
                    }
                }
                LoadLog() << "  Loaded relations for " << m_relations.size() << " countries" << std::endl;
            } catch (...) {
                LoadLog() << "  Failed to parse relations.json" << std::endl;
            }
        }
    }

    // Load claims data
    {
        std::string json = loadJson("claims.json");
        if (!json.empty()) {
            try {
                auto j = nlohmann::json::parse(json);
                for (auto& [iso, entry] : j.items()) {
                    std::vector<int> pids;
                    if (entry.is_array()) {
                        for (auto& v : entry) pids.push_back(v.get<int>());
                    } else if (entry.is_object() && entry.contains("provinces")) {
                        for (auto& v : entry["provinces"]) pids.push_back(v.get<int>());
                    }
                    m_claims[iso] = pids;
                    for (int pid : pids)
                        m_claimsByProvince[pid].push_back(iso);
                }
                LoadLog() << "  Loaded claims for " << m_claims.size() << " countries" << std::endl;
            } catch (...) {
                LoadLog() << "  Failed to parse claims.json" << std::endl;
            }
        }
    }

    // ── Districts an author drew in the map editor ──
    //
    // Kept by ISO rather than resolved to a country id here, for the same
    // reason claims are: a country's id is a property of THIS session, and the
    // districts have to survive until ensureDefaultDistrict() asks for them.
    // A country with nothing authored still gets the single default district,
    // so this is additive -- an old map behaves exactly as it did.
    {
        std::string json = loadJson("districts.json");
        if (!json.empty()) {
            try {
                auto j = nlohmann::json::parse(json);
                int total = 0;
                for (auto& [iso, arr] : j.items()) {
                    if (!arr.is_array()) continue;
                    std::vector<District> ds;
                    for (auto& e : arr) {
                        District d;
                        d.id = (int)ds.size() + 1;
                        d.name = e.value("name", "");
                        // A mapmaker's name is theirs, in the language they
                        // wrote it. Never re-rendered.
                        d.customName = !d.name.empty();
                        if (e.contains("color") && e["color"].is_array() && e["color"].size() >= 3) {
                            d.r = (unsigned char)e["color"][0].get<int>();
                            d.g = (unsigned char)e["color"][1].get<int>();
                            d.b = (unsigned char)e["color"][2].get<int>();
                        }
                        d.sharePct = e.value("share", 0);
                        if (e.contains("provinces"))
                            for (auto& v : e["provinces"]) d.provinces.push_back(v.get<int>());
                        std::sort(d.provinces.begin(), d.provinces.end());
                        if (e.contains("laws"))
                            for (auto& v : e["laws"]) d.policies.push_back(v.get<std::string>());
                        if (d.provinces.empty()) continue;   // a district is its ground
                        ds.push_back(std::move(d));
                    }
                    if (ds.empty()) continue;
                    m_authoredDistricts[iso] = std::move(ds);
                    total += (int)m_authoredDistricts[iso].size();
                }
                LoadLog() << "  Loaded " << total << " authored district(s) for "
                          << m_authoredDistricts.size() << " countries" << std::endl;
            } catch (...) {
                LoadLog() << "  Failed to parse districts.json" << std::endl;
            }
        }
    }

    // Load port data
    {
        std::string json = loadJson("ports.json");
        if (!json.empty()) {
            try {
                auto j = nlohmann::json::parse(json);
                for (auto& [provStr, info] : j.items()) {
                    int pid = std::stoi(provStr);
                    PortInfo pi;
                    pi.level = info.value("level", 1);
                    m_provincePorts[pid] = pi;
                }
                LoadLog() << "  Loaded ports for " << m_provincePorts.size() << " provinces" << std::endl;
            } catch (...) {
                LoadLog() << "  Failed to parse ports.json" << std::endl;
            }
        }
    }

    // Load armies data
    {
        std::string json = loadJson("armies.json");
        if (!json.empty()) {
            try {
                auto j = nlohmann::json::parse(json);
                for (auto& [provStr, units] : j.items()) {
                    int pid = std::stoi(provStr);
                    Province* prov = m_provinces.getProvinceById(pid);
                    int ownerCid = prov ? prov->countryId : 0;
                    std::vector<ArmyUnit> vec;
                    for (auto& u : units) {
                        ArmyUnit au;
                        // Units may belong to a foreign nation; fall back to the owner
                        au.countryId = u.value("country_id", ownerCid);
                        au.count = u["count"].get<int>();
                        if (au.count <= 0) continue;
                        // The kind, by its stable id; absent is line infantry,
                        // which is every map written before kinds existed.
                        if (u.contains("type") && u["type"].is_string())
                            au.type = troopTypeFromId(u["type"].get<std::string>().c_str());
                        // ONE STACK PER COUNTRY AND KIND PER PROVINCE, the rule
                        // addTroopsTo keeps (see ArmyUnit::type). A duplicate
                        // stack is an army nothing can order about. Saves written
                        // before that was enforced can carry them, as can a
                        // hand-edited scenario.
                        bool merged = false;
                        for (auto& have : vec)
                            if (have.countryId == au.countryId && have.type == au.type) {
                                have.count += au.count; merged = true; break; }
                        if (!merged) vec.push_back(au);
                    }
                    if (!vec.empty()) m_provinceArmies[pid] = std::move(vec);
                }
                LoadLog() << "  Loaded armies for " << m_provinceArmies.size() << " provinces" << std::endl;
            } catch (...) {
                LoadLog() << "  Failed to parse armies.json" << std::endl;
            }
        }
    }

    // Load ships data
    {
        std::string json = loadJson("ships.json");
        if (!json.empty()) {
            try {
                auto j = nlohmann::json::parse(json);
                int beached = 0;
                for (auto& entry : j) {
                    NavyShip ns;
                    ns.countryId = entry["country_id"].get<int>();
                    ns.type = entry["type"].get<std::string>();
                    ns.lat = entry["lat"].get<double>();
                    ns.lon = entry["lon"].get<double>();
                    ns.health = entry.value("health", 100);
                    ns.crew = entry.value("crew", 0);
                    if (ns.type != "boat") ns.crew = 0;
                    else ns.crew *= 4;
                    // MAP FILES SHIP HULLS ON LAND. Measured on the shipped
                    // scenarios: 104 of 340 boats, roughly a third, load at a
                    // coordinate the land raster calls land. The movement
                    // resolver now refuses to sail onto land, but it only ever
                    // touches a ship that was given somewhere to go -- an idle
                    // hull would sit in a field for the whole game. Snapping
                    // here fixes old saves and third-party maps too.
                    if (m_landSea.isLand((float)ns.lon, (float)ns.lat)) {
                        if (nudgeShipToWater(ns)) beached++;
                    }
                    m_ships.push_back(ns);
                }
                if (beached)
                    LoadLog() << "  Refloated " << beached
                              << " ship(s) that loaded on land" << std::endl;
                LoadLog() << "  Loaded " << m_ships.size() << " ships" << std::endl;
            } catch (...) {
                LoadLog() << "  Failed to parse ships.json" << std::endl;
            }
        }
    }

    // ── OCEAN TOPOLOGY, FOR EVERY WORLD AND NOT JUST THE ONES WITH FLEETS ──
    //
    // See Game::NavGrid: the navy plans on this instead of steering in a
    // straight line and stopping at the first coast, and portApproach,
    // seaBodyOfPort and navReachable all answer out of it.
    //
    // It used to be built INSIDE the ships.json block above -- and inside that
    // block's `try`. So a map with no ships.json got no nav grid at all, and so
    // did a map whose ships.json failed to parse. The generator only writes
    // ships.json for a map that has ships (MapEditor.cpp), which means
    // GENERATED TRAINING WORLDS HAD NO OCEAN TOPOLOGY: portApproach returned
    // false for every port, seaBodyOfPort returned -1, navReachable fell back
    // to "no grid, block nothing", and every embarkation in training was a
    // no-op. The navy was not weak in training, it was absent.
    //
    // It needs the land/sea raster and nothing else, and that has been in
    // memory since well above here, so it belongs at this level rather than
    // behind somebody else's optional file. Costs one flood fill per world on
    // maps that previously skipped it -- which are exactly the maps that were
    // silently sailing without it.
    buildNavGrid();

    // Initialize policy system
    initPolicies();
    initEthnicPolicyCategories();
    initCountryCompass();
    applyStartingPolicies();
    // After initCountryCompass and applyStartingPolicies: a generated
    // legislature is built FROM where the government already stands, so it has
    // to be built after the compass has one.
    loadParties();
    initResearchTrees();

    // Auto-unlock techs matching built industry/fort/port levels for all countries
    for (auto& [cid, c] : m_countries.getAll()) {
        if (cid == UNC_CID || cid == BLC_CID || cid == SPC_CID) continue;
        int maxInd = 0, maxFort = 0, maxPort = 0;
        for (auto& [pid, p] : m_provinces.getAllProvinces()) {
            if (p.countryId != cid) continue;
            auto it = m_provinceIndustry.find(pid);
            if (it != m_provinceIndustry.end()) {
                if (it->second.level > maxInd) maxInd = it->second.level;
                if (it->second.fortification > maxFort) maxFort = it->second.fortification;
            }
            auto pt = m_provincePorts.find(pid);
            if (pt != m_provincePorts.end() && pt->second.level > maxPort)
                maxPort = pt->second.level;
        }
        // Each node with everything it depends on, respecting mutex groups.
        // See grantResearch -- a map script's starting research is the same walk.
        auto unlockRecursive = [&](const std::string& nodeId) { grantResearch(cid, nodeId); };
        for (auto& n : m_researchNodes) {
            if (n.industryLevel > 0 && n.industryLevel <= maxInd)
                unlockRecursive(n.id);
            if (n.fortLevel > 0 && n.fortLevel <= maxFort)
                unlockRecursive(n.id);
            if (n.portLevel > 0 && n.portLevel <= maxPort)
                unlockRecursive(n.id);
        }
        for (auto& ship : m_ships)
            if (ship.countryId == cid) { m_countryResearched[cid].insert("navy1"); break; }
    }

    // ── THE MAP'S AIR FORCES (air.json, optional) ──
    //
    // Declarative, and deliberately so: research per country, structures per
    // province, and aircraft by ROLE and count -- never part lists. The designs
    // are made here, from the research just granted, by the same odair::
    // autoDesign the designer's "Suggest" buttons use, so a map cannot ship an
    // aircraft the catalogue would refuse and there is no second copy of the
    // design rules in the pipeline. tools/generate_air.py writes it.
    //
    //   {"version": 1,
    //    "research":   {"<cid>": ["air2", "ap_fighter1", ...]},
    //    "structures": {"<pid>": {"k": "airfield"|"aa", "l": 1..3}},
    //    "aircraft":   {"<pid>": [{"role": "intercept", "n": 12}, ...]}}
    //
    // Aircraft belong to whoever owns the airfield they are listed at, and are
    // dropped if it is not an airfield or the role has no buildable design.
    //
    // ON BY DEFAULT: the air force is the map's, for every country, from the
    // first turn. The shipped model has no air brain to fly it yet, so while
    // the brain is off an AI country's air force costs it nothing
    // (airCostsFor) rather than being dead weight on its budget.
    // OD_NO_MAP_AIR leaves it out, as every world did before.
    static const bool mapAir = !OD_ENV("OD_NO_MAP_AIR");
    if (mapAir) {
        const std::string json = loadJson("air.json");
        if (!json.empty()) {
            try {
                const auto j = nlohmann::json::parse(json);
                int granted = 0, built = 0, planes = 0;
                if (j.contains("research") && j["research"].is_object())
                    for (auto& [key, arr] : j["research"].items()) {
                        const int cid = std::atoi(key.c_str());
                        if (!m_countries.getCountry(cid) || !arr.is_array()) continue;
                        for (const auto& id : arr)
                            if (id.is_string()) { grantResearch(cid, id.get<std::string>()); ++granted; }
                    }
                if (j.contains("structures") && j["structures"].is_object())
                    for (auto& [key, v] : j["structures"].items()) {
                        const int pid = std::atoi(key.c_str());
                        if (!m_provinces.getProvinceById(pid) || !v.is_object()) continue;
                        odair::Structure st;
                        st.kind = odair::kindFromKey(v.value("k", std::string()));
                        st.level = std::clamp(v.value("l", 0), 0, odair::kMaxLevel);
                        if (st.kind == odair::NONE || st.level < 1) continue;
                        m_provinceAir[pid] = st;
                        ++built;
                    }
                if (j.contains("aircraft") && j["aircraft"].is_object())
                    for (auto& [key, arr] : j["aircraft"].items()) {
                        const int pid = std::atoi(key.c_str());
                        const Province* p = m_provinces.getProvinceById(pid);
                        const odair::Structure* st = airStructureAt(pid);
                        if (!p || p->countryId <= 0 || !st || st->kind != odair::AIRFIELD || !arr.is_array()) continue;
                        const int cid = p->countryId;
                        for (const auto& e : arr) {
                            if (!e.is_object()) continue;
                            const std::string role = e.value("role", std::string());
                            const int n = std::clamp(e.value("n", 0), 0, odair::airfieldCapacity(st->level));
                            int r = -1;
                            for (int k = 0; k < odair::R_COUNT; ++k) if (role == odair::roleKey((odair::Role)k)) r = k;
                            if (r < 0 || n <= 0) continue;
                            // One design per role per country, made once and
                            // reused by every airfield that lists the role.
                            const int designId = airDesignForRole(cid, (odair::Role)r);
                            if (designId == 0) continue;
                            // Never past what the field holds.
                            const int room = odair::airfieldCapacity(st->level) - aircraftBasedAt(pid);
                            const int k = std::min(n, room);
                            if (k <= 0) continue;
                            m_provinceAircraft[pid].push_back({cid, designId, k});
                            planes += k;
                        }
                    }
                trimStartingAirForces();
                LoadLog() << "  Air: " << built << " structures, " << planes << " aircraft, "
                          << granted << " research grants" << std::endl;
            } catch (...) {
                LoadLog() << "  Failed to parse air.json" << std::endl;
            }
        }
    }

    // Monuments the map places, written by the map editor. Same shape as the
    // save's "monuments" array, so one reader serves both; a save loaded
    // afterwards replaces these with its own.
    if (const std::string mj = loadJson("monuments.json"); !mj.empty()) {
        const nlohmann::json j = nlohmann::json::parse(mj, nullptr, false);
        if (j.is_object()) {
            loadMonumentsJson(j);
            LoadLog() << "  Monuments: " << m_monuments.size() << " placed by the map" << std::endl;
        }
    }

    return true;
}

void Game::loadGameData() {
    loadGameDataStep1();
    loadGameDataStep2();
    // (auto-unlock now handled inside loadGameDataStep2)
    // Run map scripts after all data is loaded
    runMapScripts();
}

bool Game::loadMapPack(const std::string& odmPath) {
    LoadLog() << "Loading map: " << odmPath << std::endl;

    showLoadingScreen();
    setLoadingProgress(0.1f, "Loading map data...");
    drawLoadingScreen();

    bool odmOk = loadFromODM(odmPath);
    if (!odmOk) {
        // Fallback: look for individual files in the same directory as the odmPath
        std::string dir = odmPath.substr(0, odmPath.find_last_of('/') + 1);
        if (dir.empty()) dir = m_dataDir;
        // Try loading from the data dir as fallback
        odmOk = loadFromFiles();
        if (!odmOk) {
            hideLoadingScreen();
            return false;
        }
    }
    // Reload countries from individual file to override .odmap's baked-in -99 ISO codes
    std::string countriesPath = m_dataDir + "countries.json";
    m_countries.load(countriesPath);

    setLoadingProgress(0.3f, "Loading game data...");
    drawLoadingScreen();

    // Always load game data (policies, ships, etc.) - ODM only contains map data
    loadGameData();

    setLoadingProgress(0.5f, "Initializing renderer...");
    drawLoadingScreen();

    m_renderer = new MapRenderer(m_screenW, m_screenH,
                                 m_landSea.getWidth(), m_landSea.getHeight());
    m_renderer->setDpiScale(pointerScale());
    if (!m_headless) m_renderer->computeBorderTexture(m_provinces);
    // Same as the loading path above: a map may carry its own sky, and one
    // that does not keeps the defaults. BOTH sites need this -- a map pack
    // loaded directly (the editor, a mod, the scenario browser) never goes
    // through updateLoading at all, and a sky that only worked when you
    // started a normal game would look like the feature was intermittent.
    {
        GlobeView::Sky sky;
        GlobeView::Night night;
        skyfile::load(m_dataDir + "sky.json", sky, night);
        m_renderer->setSky(sky);
        m_renderer->setNight(night);
        }
    m_renderer->setFallbackFont(m_gameFont);
    m_renderer->setModEffects(&m_modEffects);

    setLoadingProgress(0.6f, "Building population data...");
    drawLoadingScreen();

    buildPopulationLookups();

    setLoadingProgress(0.7f, "Generating resource textures...");
    drawLoadingScreen();

    // The resource and claims views are colour tables built when first shown;
    // see generateResourceTexture() and generateClaimsTexture().
    m_resourceTable.clear();
    m_resourceTableIdx = -1;

    setLoadingProgress(0.9f, "Generating icons...");
    drawLoadingScreen();

    generateIcons();

    setLoadingProgress(0.92f, "Building province data...");
    drawLoadingScreen();

    m_renderer->buildProvinceData(m_provinces, m_provinceCenters, m_provinceRadius);

    // Compute country centers
    {
        std::unordered_map<int, Vector2> sums;
        std::unordered_map<int, int> cnts;
        for (auto& [pid, pc] : m_provinceCenters) {
            auto* p = m_provinces.getProvinceById(pid);
            if (p && p->countryId > 0) {
                sums[p->countryId].x += pc.x;
                sums[p->countryId].y += pc.y;
                cnts[p->countryId]++;
            }
        }
        for (auto& [cid, s] : sums)
            m_countryCenters[cid] = {s.x / cnts[cid], s.y / cnts[cid]};
    }

    setLoadingProgress(0.95f, "Computing country labels...");
    drawLoadingScreen();

    computeCountryLabels();
    m_renderer->setCountryLabels(&m_countryLabels);
    m_renderer->setMaxZoom(m_config.maxZoom);
    m_renderer->setDebugMode(m_config.debugMode);
    rebuildFlags();
    m_renderer->setCountryFlags(&m_countryFlags);

    // Set player country (default: Spectator)
    if (m_playerCountryId == 0) {
        m_playerCountryId = SPC_CID;
        LoadLog() << "  Player country: Spectator (ID " << SPC_CID << ")" << std::endl;
        auto spcFlag = m_countryFlags.find(SPC_CID);
        if (spcFlag != m_countryFlags.end()) {
            LoadLog() << "  SPC flag tex id: " << spcFlag->second.id << std::endl;
        } else {
            LoadLog() << "  SPC flag NOT FOUND in m_countryFlags!" << std::endl;
        }
        const Country* spc = m_countries.getCountry(SPC_CID);
        if (spc) {
            LoadLog() << "  SPC country found: " << spc->name << " (" << spc->isoA3 << ")" << std::endl;
        } else {
            LoadLog() << "  SPC country NOT FOUND!" << std::endl;
        }
    }

    LoadLog() << "  Loaded " << m_provinces.getAllProvinces().size() << " provinces, "
              << m_countries.size() << " countries" << std::endl;

    setLoadingProgress(0.98f, "Finalizing...");
    drawLoadingScreen();

    m_screenW = GetScreenWidth();
    m_screenH = GetScreenHeight();
    m_renderer->resize(m_screenW, m_screenH);

    setLoadingProgress(1.0f, "Complete!");
    drawLoadingScreen();

    hideLoadingScreen();

    m_running = true;
    return true;
}

bool Game::loadSaveFile(const std::string& savePath) {
    LoadLog() << "Loading save: " << savePath << std::endl;

    showLoadingScreen();
    setLoadingProgress(0.1f, "Extracting map data...");
    drawLoadingScreen();

    // Extract map.odmap from the .odsv ZIP into memory
    std::vector<uint8_t> odmData = SaveManager::extractODM(savePath);
    if (odmData.empty()) {
        LoadLog() << "  Failed to extract .odmap from " << savePath << std::endl;
        hideLoadingScreen();
        return false;
    }

    setLoadingProgress(0.3f, "Writing temporary map file...");
    drawLoadingScreen();

    // Write extracted .odmap to a temp file, then load it
    std::string tempOdm = savePath + ".tmp.odmap";
    {
        std::ofstream out(tempOdm, std::ios::binary);
        if (!out) { LoadLog() << "  Failed to write temp .odmap" << std::endl; hideLoadingScreen(); return false; }
        out.write(reinterpret_cast<const char*>(odmData.data()), odmData.size());
    }

    setLoadingProgress(0.5f, "Loading map pack...");
    drawLoadingScreen();

    bool loaded = loadMapPack(tempOdm);
    std::remove(tempOdm.c_str());
    if (!loaded) {
        hideLoadingScreen();
        return false;
    }

    setLoadingProgress(0.7f, "Reading save metadata...");
    drawLoadingScreen();

    // Read metadata and replay turn deltas
    SaveMetadata meta;
    try {
        meta = SaveManager::readMetadata(savePath);
    } catch (...) {
        LoadLog() << "  Failed to read save metadata" << std::endl;
        hideLoadingScreen();
        return false;
    }

    int turnCount = meta.turnCount;
    LoadLog() << "  Save has " << turnCount << " turn(s) to replay" << std::endl;

    setLoadingProgress(0.75f, "Replaying game turns...");
    drawLoadingScreen();

    for (int t = 1; t <= turnCount; t++) {
        float turnProgress = 0.75f + (t / (float)turnCount) * 0.2f;
        // One sentence with two numbers in it. Built with + it was three
        // fragments -- "Replaying turn ", " of " -- and neither half is a
        // thing anybody can translate on its own.
        setLoadingProgress(turnProgress,
                           TextFormat(T("Replaying turn %d of %d..."), t, turnCount));
        drawLoadingScreen();

        TurnDelta delta = SaveManager::readTurn(savePath, t);
        if (delta.turnNumber != t) {
            LoadLog() << "  Turn mismatch at " << t << std::endl;
            continue;
        }
        // Apply province changes
        for (auto& pd : delta.provinces) {
            int pid = pd.provinceId;
            Province* prov = m_provinces.getProvinceById(pid);
            if (!prov) continue;
            if (pd.ownerChanged)          prov->countryId = pd.newOwner;
            if (pd.populationChanged) {
                m_provincePopulations[pid] = pd.newPopulation;
                if ((size_t)pid < m_provincePopArray.size())
                    m_provincePopArray[pid] = pd.newPopulation;
            }
            if (pd.industryLevelChanged)  m_provinceIndustry[pid].level = pd.newIndustryLevel;
            if (pd.fortificationChanged)  m_provinceIndustry[pid].fortification = pd.newFortification;
            if (pd.incomeChanged)         m_provinceIndustry[pid].income = pd.newIncome;
            if (pd.resourceIncomeChanged) m_provinceIndustry[pid].resourceIncome = pd.newResourceIncome;
            if (pd.popIncomeChanged)      m_provinceIndustry[pid].popIncome = pd.newPopIncome;
            if (pd.popModifierChanged)    m_provinceIndustry[pid].popModifier = pd.newPopModifier;
        if (pd.outputChanged)         m_provinceIndustry[pid].output = pd.newOutput;
            if (pd.outputChanged)         m_provinceIndustry[pid].output = pd.newOutput;
        }
        // Apply ship changes
        for (auto& sd : delta.ships) {
            if (sd.shipIndex >= (int)m_ships.size()) continue;
            auto& ship = m_ships[sd.shipIndex];
            if (sd.latChanged)   ship.lat = sd.newLat;
            if (sd.lonChanged)   ship.lon = sd.newLon;
            if (sd.healthChanged) ship.health = sd.newHealth;
            if (sd.crewChanged)  ship.crew = sd.newCrew;
            if (sd.countryIdChanged) ship.countryId = sd.newCountryId;
        }
        // See applyTurnDelta: the live turn erased these after recording it.
        cleanupSunkShips();
        // Apply army changes
        for (auto& ad : delta.armies) {
            if (ad.units.empty()) {
                m_provinceArmies.erase(ad.provinceId);
            } else {
                std::vector<ArmyUnit> units;
                for (auto& u : ad.units) {
                    // A save written before troop types has type 0 on every
                    // unit, which IS line infantry -- so an old campaign loads
                    // as an army of the only kind of soldier it ever had.
                    units.push_back({u.countryId, u.count,
                                     (u.type < (uint8_t)TROOP_TYPE_COUNT)
                                         ? (TroopType)u.type : TROOP_LINE});
                }
                m_provinceArmies[ad.provinceId] = std::move(units);
            }
        }
    }

    setLoadingProgress(0.98f, "Finalizing save load...");
    drawLoadingScreen();

    LoadLog() << "  Save replayed successfully" << std::endl;

    hideLoadingScreen();
    return true;
}

/**
 * Apply one turn's changes to the world.
 *
 * Lifted out of replaySaveTurns() because a multiplayer client needs exactly
 * this: the host sends turn deltas in the same `.odsv` binary form a save
 * stores, and "bring the world to turn N" is the same operation whether the
 * deltas came off disk or off a socket. Having two copies of it would be having
 * two answers to what a delta means.
 */
void Game::applyTurnDelta(const TurnDelta& delta, bool playerScalars) {
    // Province changes
    for (auto& pd : delta.provinces) {
        int pid = pd.provinceId;
        Province* prov = m_provinces.getProvinceById(pid);
        if (!prov) continue;
        if (pd.ownerChanged)          prov->countryId = pd.newOwner;
        if (pd.populationChanged) {
            m_provincePopulations[pid] = pd.newPopulation;
            if ((size_t)pid < m_provincePopArray.size())
                m_provincePopArray[pid] = pd.newPopulation;
        }
        if (pd.industryLevelChanged)  m_provinceIndustry[pid].level = pd.newIndustryLevel;
        if (pd.fortificationChanged)  m_provinceIndustry[pid].fortification = pd.newFortification;
        if (pd.incomeChanged)         m_provinceIndustry[pid].income = pd.newIncome;
        if (pd.resourceIncomeChanged) m_provinceIndustry[pid].resourceIncome = pd.newResourceIncome;
        if (pd.popIncomeChanged)      m_provinceIndustry[pid].popIncome = pd.newPopIncome;
        if (pd.popModifierChanged)    m_provinceIndustry[pid].popModifier = pd.newPopModifier;
        if (pd.outputChanged)         m_provinceIndustry[pid].output = pd.newOutput;
    }
    // Ship changes
    for (auto& sd : delta.ships) {
        if (sd.shipIndex >= (int)m_ships.size()) continue;
        auto& ship = m_ships[sd.shipIndex];
        if (sd.latChanged)   ship.lat = sd.newLat;
        if (sd.lonChanged)   ship.lon = sd.newLon;
        if (sd.healthChanged) ship.health = sd.newHealth;
        if (sd.crewChanged)  ship.crew = sd.newCrew;
        if (sd.countryIdChanged) ship.countryId = sd.newCountryId;
    }
    // ── THE SUNK GO, AS THEY DID WHEN THE TURN WAS PLAYED ──
    //
    // processTurn records this delta and THEN erases every ship marked
    // UNC_CID (cleanupSunkShips), so the next turn's ship indices count
    // without them. A replay that kept them misapplied every later ship change
    // to the hull one place along, and showed each sunk ship at its negative
    // health read back as a byte: a ship sunk at -6 came back at 250%.
    cleanupSunkShips();
    // Army changes
    for (auto& ad : delta.armies) {
        if (ad.units.empty()) {
            m_provinceArmies.erase(ad.provinceId);
        } else {
            std::vector<ArmyUnit> units;
            for (auto& u : ad.units) {
                units.push_back({u.countryId, u.count,
                                 (u.type < (uint8_t)TROOP_TYPE_COUNT)
                                     ? (TroopType)u.type : TROOP_LINE});
            }
            m_provinceArmies[ad.provinceId] = std::move(units);
        }
    }
    // Live geometry edits (morph / terrain). Applied here so this one applier
    // serves BOTH save-replay and multiplayer clients -- neither runs the script
    // that issued the edit, so the recorded pixel runs are how the reshape
    // reaches them. One rebuild covers the whole turn's edits.
    if (!delta.mapEdits.empty() && m_provinces.hasPixels()) {
        const size_t total = (size_t)m_provinces.getWidth() * (size_t)m_provinces.getHeight();
        std::vector<uint32_t> px;
        for (const auto& e : delta.mapEdits) {
            px.clear();
            for (const auto& r : e.runs)
                if ((size_t)r.first < total) {
                    // Clamped to the map: a run is read from a save or a host's turn,
                    // and one claiming four billion pixels was four billion steps
                    // (with start + k wrapping back onto the map).
                    const size_t n = std::min<size_t>(r.second, total - (size_t)r.first);
                    for (size_t k = 0; k < n; ++k) px.push_back(r.first + (uint32_t)k);
                }
            if (px.empty()) continue;
            if (e.kind == 0) {
                m_provinces.paintPixels(px.data(), px.size(), e.target);   // morph
            } else {
                const bool toLand = (e.target != 0);                       // terrain
                m_landSea.setLand(px.data(), px.size(), toLand);
                if (!toLand) m_provinces.paintPixels(px.data(), px.size(), 0);
            }
        }
        rebuildMorphedGeometry();
    }
    // Research/pacification state (recorded per-turn in .dat)
    //
    // ── WHOSE SLIDERS THESE ARE ──
    //
    // The trailer is written from the RESOLVING machine's player globals
    // (processTurn, where the delta is built), which on a save is the person
    // loading it and on a hosted game is the host. A multiplayer client used
    // to copy it every turn into its own sliders: on a dedicated server every
    // client's research budget snapped back to 25% and every research group
    // went idle the moment a turn landed, and under a client-host each player
    // was handed the host's own research. The client's figures come from its
    // own country's rows in the TurnState instead (mpMirrorOwnCountryRows).
    if (!playerScalars) return;
    m_researchAllocation = delta.researchAllocation;
    m_pacificationAllocation = delta.pacificationAllocation;
    m_researchGroups[0].activeNode = delta.researchActiveNode;
    for (int g = 0; g < 3; ++g) {
        m_researchGroups[g].lastNode    = delta.researchGroups[g].lastNode;
        m_researchGroups[g].sharePct    = delta.researchGroups[g].sharePct;
        m_researchGroups[g].autoAdvance = delta.researchGroups[g].autoAdvance;
        // Group 1's project is researchActiveNode, above: one home, one reader.
        if (g > 0) m_researchGroups[g].activeNode = delta.researchGroups[g].activeNode;
    }
    m_researchPoints = delta.researchPoints;
}

/**
 * Rebuild pixel-level ownership and the border gradient after province owners
 * have moved. Needed after replaying deltas, from a save or from a host.
 */
void Game::rebuildOwnershipPixels() {
    m_provinceCountryLookup.assign(m_provinceCountryLookup.size(), 0);
    for (auto& [pid, prov] : m_provinces.getAllProvinces()) {
        if ((size_t)pid < m_provinceCountryLookup.size())
            m_provinceCountryLookup[pid] = prov.countryId;
    }
    // Replayed deltas move provinces without going through reindexProvinceOwner.
    rebuildCountryProvinceIndex();
    // Pixels are not owned separately any more: the gradient reads each
    // pixel's owner from the province lookup rebuilt above. What is recounted
    // here is how many each country holds, as the per-country lists were
    // rebuilt here (sizes kept, ids below the size only). See Game.h.
    {
        const bool have = m_provinces.hasPixels();
        const size_t total = (size_t)m_provinces.getWidth() * m_provinces.getHeight();
        std::fill(m_countryPixelCount.begin(), m_countryPixelCount.end(), (size_t)0);
        for (size_t i = 0; have && i < total; ++i) {
            if ((i & 8191) == 0) Audio::get().pump();
            const int pid = m_provinces.idAt(i);
            const int cid = (pid > 0 && (size_t)pid < m_provinceCountryLookup.size()) ? m_provinceCountryLookup[pid] : 0;
            if (cid > 0 && cid < (int)m_countryPixelCount.size()) ++m_countryPixelCount[(size_t)cid];
        }
    }
    m_gradientDirty = true;
    rebuildGradientField();

    // AND THEN USE IT. A loop here used to fill a political buffer with each
    // country's FLAT colour, and the block after it recomputes the distance
    // field -- but nothing ever applied one to the other, so the field was
    // rebuilt and thrown away. The political map came back from a load or a
    // multiplayer sync correctly RECOLOURED and completely flat: no border
    // shading and no dark boundary line, because both of those are what
    // generatePoliticalTexture() adds on top. That is the whole bug -- the
    // colour changed and the gradient did not.
    //
    // It belongs here rather than at the call sites: all three of them
    // (replaySaveTurns, and two in Game_Multiplayer) had the same omission, so
    // a fourth would have made it again.
    if (m_renderer) generatePoliticalTexture();
}

bool Game::replaySaveTurns(const std::string& savePath) {
    SaveMetadata meta;
    try {
        meta = SaveManager::readMetadata(savePath);
    } catch (...) {
        LoadLog() << "  Failed to read save metadata" << std::endl;
        return false;
    }

    int turnCount = meta.turnCount;
    LoadLog() << "  Save has " << turnCount << " turn(s) to replay" << std::endl;

    // A GAP in the turn history -- t_00007 missing from a save that holds 1..12
    // -- is the one damage the recovery below cannot see: the forward scan stops
    // at the first hole and drops everything past it without a word. Say so
    // loudly here. Not fatal: the deltas that ARE present still replay, in the
    // same "report, do not destroy" spirit as the count-recovery path.
    {
        int highest = 0;
        if (!SaveManager::turnSequenceOk(savePath, &highest)) {
            LoadLog() << "  WARNING: turn history is not contiguous (highest is "
                      << highest << ") -- some turns are missing and will not replay"
                      << std::endl;
            fprintf(stderr, "[SAVE] non-contiguous turn history in %s (highest %d)\n",
                    savePath.c_str(), highest);
        }
    }

    // Must happen BEFORE the deltas are applied: those deltas set province
    // owners to rebel country ids, and if those countries don't exist yet the
    // territory resolves to nothing (no owner, not even UNC/BLC).
    restoreRebels(savePath);

    SaveReader reader(savePath);   // opened once for the whole replay
    for (int t = 1; t <= turnCount; t++) {
        TurnDelta delta = reader.readTurn(t);
        if (delta.turnNumber != t) {
            LoadLog() << "  Turn mismatch at " << t << std::endl;
            continue;
        }
        applyTurnDelta(delta);
    }

    // ── TURNS THE COUNT DOES NOT ADMIT TO ──
    //
    // The replay walks 1..metadata.turn_count. That number and the turns/
    // entries are maintained separately, by five different rewrite paths, and
    // if they ever disagree the LOW one wins silently: a save holding two
    // hundred turns and claiming none opens as a brand new world, reports
    // "replayed successfully", and says nothing.
    //
    // That is a player's report, reproduced exactly: "returning resets the
    // world to how it was on the first day, undoing all in-game progress --
    // however, the politics and research tabs are not reset". Politics and
    // research come from state.json, which is written whole and restored
    // whatever the count says; the WORLD is these deltas. A timelapse of that
    // world is a static GIF for the same reason -- there is no history left to
    // animate.
    //
    // So the turns are looked for rather than taken on trust. The bytes are
    // still in the archive; only the number was lost, and a game that throws
    // away a recoverable evening because a counter disagrees with the data is
    // not defensible. Capped, so a damaged archive cannot spin here.
    {
        int recovered = 0;
        for (int t = turnCount + 1; t <= turnCount + 100000; ++t) {
            char name[32];
            snprintf(name, sizeof(name), "turns/t_%05d.dat", t);
            if (!reader.hasEntry(name)) break;
            TurnDelta delta = reader.readTurn(t);
            if (delta.turnNumber != t) break;
            applyTurnDelta(delta);
            ++recovered;
        }
        if (recovered > 0) {
            m_turnCount = turnCount + recovered;
            LoadLog() << "  RECOVERED " << recovered << " turn(s) this save did not "
                      << "count (metadata said " << turnCount << ", the archive holds "
                      << m_turnCount << ")" << std::endl;
            fprintf(stderr, "[SAVE] recovered %d uncounted turn(s) from %s\n",
                    recovered, savePath.c_str());
            m_saveFeedback = "This save had lost count of " + std::to_string(recovered) +
                             " turn(s). They were recovered.";
            m_saveFeedbackTimer = 12.0f;
        }
    }

    // Safety net for saves that predate rebel persistence (or any gap): a
    // province may now be owned by a rebel cid that restoreRebels() couldn't
    // load, because the save has no rebels.json. Without a country for that
    // cid the territory renders as grey "cid>0, not found" limbo. Synthesize a
    // placeholder country for every such cid so it at least shows as a
    // distinct, coloured breakaway state instead of broken grey.
    synthesizeMissingRebels();

    rebuildOwnershipPixels();

    // Load full state snapshot (pending orders, claims, research, alignment, etc.)
    if (!savePath.empty()) {
        std::string stateJson = SaveManager::readState(savePath);
        loadStateJson(stateJson);
        // ── THE TURN NUMBER IS HOW MANY TURNS WERE REPLAYED ──
        //
        // state.json is written by processTurn BEFORE it increments
        // m_turnNumber, so the copy beside turn N says N-1. Read back as-is,
        // a world with two turns played reopened believing it had played one:
        // the next turn was numbered 2 again and overwrote turns/t_00002 --
        // a world that silently forgot a turn on its next load -- and a
        // multiplayer host built every joiner's snapshot one turn short. Found
        // by killing a dedicated server mid-campaign and restarting it.
        // History scrubbing sets the same thing explicitly; see Game_History.
        if (m_turnCount > 0) m_turnNumber = m_turnCount;
        // A restyled country's flag has to be drawn again, and only here: this
        // is after rebuildFlags() ran further up (which built every flag from
        // the .odmap, before the save had been read) and after the archive is
        // available, which it is not inside loadStateJson itself.
        if (m_identityFlagsDirty) {
            rebuildFlags();
            if (m_renderer) m_renderer->setCountryFlags(&m_countryFlags);
            m_identityFlagsDirty = false;
        }
    }

    // Regenerate borders, glow maps, and political texture with updated ownership
    reloadBorders();

    LoadLog() << "  Save replayed successfully" << std::endl;
    return true;
}

// ── THE GOODS ECONOMY IS A PROPERTY OF THE WORLD ──
//
// Read once here rather than per turn, so a world plays under one economy for
// its whole life. The environment is the only way in for now -- there is no
// world-creation UI for it yet -- which is exactly what the bench needs: it can
// sweep OD_AUTOSELL_PCT over a run without authoring a world per value.
//
// OFF BY DEFAULT, and the default is load-bearing: every price in this game was
// tuned against an economy where industry emitted money, so a world that opts
// in is a world being measured, not the one a player gets by accident.
// Called at both new-world doors, right after unloadGameData(). Takes the
// map browser's choice and clears it, so the next world starts from "off"
// unless somebody chooses again. OD_FOG is the bench's and the trainer's way
// in, the same as OD_GOODS: it overrides the choice, never the other way round.
void Game::takeNewWorldFog() {
    m_fogOfWar = m_newWorldFog;
    m_newWorldFog = false;
    m_atrocities = m_newWorldAtrocities;
    m_newWorldAtrocities = false;
    if (const char* e = std::getenv("OD_ATROCITIES")) m_atrocities = (*e && *e != '0');
    if (const char* e = std::getenv("OD_FOG")) m_fogOfWar = (*e && *e != '0');

    // Governments in exile: the player's setting, OD_EXILE for the bench.
    m_exileWorld = m_config.exileWorlds;
    if (const char* e = std::getenv("OD_EXILE")) m_exileWorld = (*e && *e != '0');

    // Random events, taken the same way (docs/design/random-events-plan.md).
    // OD_EVENTS overrides the choice for the bench/trainer, same as OD_FOG.
    m_events = m_newWorldEvents;
    m_newWorldEvents = false;
    if (const char* e = std::getenv("OD_EVENTS")) m_events = (*e && *e != '0');
    if (m_events) loadEventPacks();
}

void Game::applyEconomyEnvironment() {
    // The player's setting is the source of truth; the env var is the bench's
    // override, so a sweep can measure a goods world without authoring a config.
    m_goodsEconomy = m_config.goodsEconomy;
    if (const char* e = std::getenv("OD_GOODS")) m_goodsEconomy = (*e && *e != '0');
    m_autoTradeSurplus = m_config.autoTradeSurplus;
    // Redistribution ships with the player economy; the bench can split it off.
    m_goodsAutoFlow = m_config.goodsEconomy;
    if (const char* e = std::getenv("OD_GOODS_AUTOFLOW")) m_goodsAutoFlow = (*e && *e != '0');
    // The world raw market lets a metal-poor factory buy its inputs in. On by
    // default in a goods world; OD_RAW_MARKET=0 runs the control arm without it.
    m_rawMarket = true;
    if (const char* e = std::getenv("OD_RAW_MARKET")) m_rawMarket = (*e && *e != '0');
    if (const char* e = std::getenv("OD_AUTOSELL_PCT")) {
        // Clamped rather than rejected: a sweep script that emits 120 should
        // measure "everything sells" rather than silently fall back to the
        // default and report it as a data point.
        m_autoSellPct = std::clamp(atoi(e), 0, 100);
    }
    m_countryStockpiles.clear();
    m_countryProduction.clear();
    // The market's state is the world's too (Game_Goods.cpp).
    m_marketOrders.clear();
    m_marketAutoFill.clear();
    m_goodsPriority.clear();
    m_goodsPriceSet = false;
    m_goodsPriceHist.clear();
    m_goodsStockHist.clear();
}

void Game::chooseWorldSeed() {
    // ── A NEW GAME IS A NEW WORLD, UNLESS SOMETHING ASKED OTHERWISE ──
    //
    // This began at m_worldSeed, which nothing clears between games -- so the
    // FIRST new world of a session drew entropy and every one after it silently
    // reused that first seed, and a new game started after loading a save
    // inherited the save's. The AI played the same world every time, which is
    // exactly what was reported. A non-zero m_worldSeed is not a request to
    // reuse it; it is the value the last game happened to leave there.
    //
    // So entropy is the DEFAULT, and reuse is explicit: OD_WORLD_SEED pins it
    // for a reproducible bug report, and m_seedPinned is how the timing harness
    // and the bench seats ask for the seed they set. The flag is consumed here,
    // so the next ordinary new game is random again.
    unsigned int seed = 0;
    if (const char* e = std::getenv("OD_WORLD_SEED")) {
        const unsigned long v = strtoul(e, nullptr, 10);
        if (v != 0) seed = (unsigned int)v;
    }
    if (seed == 0 && m_seedPinned) seed = m_worldSeed;
    if (seed == 0) {
        // Genuine entropy, once, at the moment a world is made. random_device
        // rather than the clock: two worlds started in the same second are two
        // different worlds, and on some builds time() has one-second
        // resolution.
        std::random_device rd;
        seed = (unsigned int)rd();
        if (seed == 0) seed = 1337u;   // vanishingly unlikely; never seed on 0
    }
    m_seedPinned = false;              // consumed: the next new game is fresh
    m_worldSeed = seed;
    m_freshWorld = true;      // spent by jitterStartingPolitics
    seedSimRng(seed);
    LoadLog() << "  World seed: " << seed << std::endl;
}

void Game::startNewGame(const std::string& mapName) {
    unloadGameData();
    takeNewWorldFog();
    chooseWorldSeed();
    // Clear all game state
    m_provincePopulations.clear();
    m_provinceCompass.clear();
    m_provinceMinorities.clear();
    m_provinceResources.clear();
    m_provinceIndustry.clear();
    m_provinceArmies.clear();
    m_ships.clear();
    m_shipRoutePreview.clear();   // display cache; belongs to the world going away
    m_battles.clear();            // unfinished fights belong to the old world
    m_pendingWithdraws.clear();
    m_provincePorts.clear();
    m_claims.clear();
    m_claimsByProvince.clear();
    m_relations.clear();
    // Reputation is world state like any other: a new or loaded world must not
    // inherit who lied to whom in the last one.
    m_credibility.clear();
    m_openClaims.clear();
    m_credibilityHits = 0;
    m_credibilityLow = 1.0f;
    m_selectedShipIndices.clear();
    m_countryShipIndices.clear();
    m_countryProvinceIds.clear();
    m_provinceCenters.clear();
    m_provinceRadius.clear();
    m_countryCenters.clear();
    m_countryLabels.clear();
    m_provincePixels.clear();
    m_coastalCache.clear();   // answers belong to the map that is going away
    m_portAnchorCache.clear();
    m_provincePopArray.clear();
    m_provinceCountryLookup.clear();
    m_countryProvinces.clear();
    m_countryPixelCount.clear();
    std::vector<uint32_t>().swap(m_provinceEdgePixels);
    std::vector<PixelBox>().swap(m_provinceBounds);
    std::vector<Color>().swap(m_sheetOverlayBuf);   // painted on these provinces
    m_districtMap.fitKey = m_claimsMap.fitKey = m_dealMap.fitKey = m_profileMap.fitKey = -1;
    m_countryRelationColors.clear();
    m_playerCountryId = 0;
    m_lastSelectedProvince = 0;
    m_lastPopCountryId = -1;
    m_lastRelationsCountryId = -1;
    m_lastClaimsCountryId = -1;
    m_showClaims = false;
    m_activeViewTab = 0;
    m_shipPanelScroll = 0;
    m_shipListFocusIndex = -1;
    m_mapDate.clear();

    std::string odmPath = mapName;
    if (loadMapPack(odmPath)) {
        // Auto-create a save file so this world appears in Load World
        std::string saveDir = m_dataDir + "saves/";
        time_t now = time(nullptr);
        struct tm* tmLocal = localtime(&now);
        char ts[64];
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", tmLocal);
        std::string timestamp = ts;
        char tsFile[64];
        strftime(tsFile, sizeof(tsFile), "%Y-%m-%d_%H-%M-%S", tmLocal);
        std::string worldName = "AutoSave " + std::string(tsFile);

        m_currentSavePath = saveDir + worldName + ".odsv";

        // Read .odmap bytes for embedding -- asset-aware, see OdFile.h
        const std::string odmBytes = odFile::readAll(odmPath);
        std::vector<uint8_t> odmData(odmBytes.begin(), odmBytes.end());

        // Fog: the starting atlas, and turn 0's view, before the first save.
        fogBeginWorld();
        recomputeFog();
        SaveMetadata meta;
        meta.saveName = worldName;
        meta.version = GAME_VERSION;
        meta.created = timestamp;
        meta.lastPlayed = timestamp;
        meta.turnCount = 0;
        meta.provinceCount = (int)m_provincePopulations.size();
        meta.fogOfWar = m_fogOfWar;
        if (meta.fogOfWar) meta.sealSalt = SaveManager::newSealSalt();
        meta.shipCount = (int)m_ships.size();
        for (auto& [cid, c] : m_countries.getAll())
            meta.countryTreasuries[cid] = c.treasury;

        if (SaveManager::createSave(m_currentSavePath,
                std::string(odmData.begin(), odmData.end()), meta)) {
            m_autoCreatedSave = true;
            m_unsavedChanges = false;
            m_turnCount = 0;
            LoadLog() << "Auto-created save: " << m_currentSavePath << std::endl;
        }

        // The map has said what every country is, and this world is new, so it
        // is allowed to differ from the last new one. Here rather than beside
        // the compass parser: there are TWO of those, one for loose files and
        // one for the json inside an .odmap, and the call went in the branch a
        // shipped map never takes -- so it did nothing and said nothing.
        jitterStartingPolitics();

        m_currentScreen = SCREEN_PLAYING;
    } else {
        LoadLog() << "Failed to load map: " << mapName << std::endl;
        m_currentScreen = SCREEN_MENU;
    }
}

void Game::startNewGameWithName(const std::string& mapName, const std::string& worldName) {
    // The name Discord shows. Set at the one door every new world comes
    // through, and deliberately the WORLD's name rather than a file path --
    // a path carries the player's real name and is read by everybody in every
    // server they are in. See src/stream/Presence.h.
    m_currentWorldName = worldName.empty() ? mapName : worldName;
    // Cleared here rather than trusted to be false: this is the one door every
    // new world comes through, and startTutorial sets the flag again straight
    // after calling it. The AI switch goes with it -- a real game played after
    // a tutorial must not quietly face turtles.
    m_tutorialMode = false;
    AISystem::s_tutorialAI = false;
    m_forcedStartIso.clear();
    unloadGameData();
    takeNewWorldFog();
    // The second door into a new world -- this is not a wrapper around
    // startNewGame, it is a parallel copy -- so the seed is chosen here too.
    chooseWorldSeed();
    // Clear all game state
    m_provincePopulations.clear();
    m_provinceCompass.clear();
    m_provinceMinorities.clear();
    m_provinceResources.clear();
    m_provinceIndustry.clear();
    m_provinceArmies.clear();
    m_ships.clear();
    m_shipRoutePreview.clear();   // display cache; belongs to the world going away
    m_battles.clear();            // unfinished fights belong to the old world
    m_pendingWithdraws.clear();
    m_provincePorts.clear();
    m_claims.clear();
    m_claimsByProvince.clear();
    m_relations.clear();
    // Reputation is world state like any other: a new or loaded world must not
    // inherit who lied to whom in the last one.
    m_credibility.clear();
    m_openClaims.clear();
    m_credibilityHits = 0;
    m_credibilityLow = 1.0f;
    m_selectedShipIndices.clear();
    m_countryShipIndices.clear();
    m_countryProvinceIds.clear();
    m_provinceCenters.clear();
    m_provinceRadius.clear();
    m_countryCenters.clear();
    m_countryLabels.clear();
    m_provincePixels.clear();
    m_coastalCache.clear();   // answers belong to the map that is going away
    m_portAnchorCache.clear();
    m_provincePopArray.clear();
    m_provinceCountryLookup.clear();
    m_countryProvinces.clear();
    m_countryPixelCount.clear();
    std::vector<uint32_t>().swap(m_provinceEdgePixels);
    std::vector<PixelBox>().swap(m_provinceBounds);
    std::vector<Color>().swap(m_sheetOverlayBuf);   // painted on these provinces
    m_districtMap.fitKey = m_claimsMap.fitKey = m_dealMap.fitKey = m_profileMap.fitKey = -1;
    m_countryRelationColors.clear();
    m_playerCountryId = 0;
    m_lastSelectedProvince = 0;
    m_lastPopCountryId = -1;
    m_lastRelationsCountryId = -1;
    m_lastClaimsCountryId = -1;
    m_showClaims = false;
    m_activeViewTab = 0;
    m_shipPanelScroll = 0;
    m_shipListFocusIndex = -1;
    m_mapDate.clear();
    // Clear all pending actions (critical: prevents carry-over between games)
    m_pendingUpgrades.clear();
    m_pendingSpecializations.clear();
    m_specTax.clear();   // sector tax rates belong to the world
    m_pendingRecruitments.clear();
    m_pendingDisbandOrders.clear();
    m_pendingMoveOrders.clear();
    m_pendingShipBuilds.clear();
    m_pendingScrapShips.clear();
    m_pendingEmbarkations.clear();
    m_pendingDiplomaticActions.clear();
    m_pendingArtilleryOrders.clear();
    m_incomeHistory.clear();
    m_countryBalances.clear();
    m_inResearch = false;
    m_activeSidebarTab = 0;
    m_inEconomy = false;
    m_inClaims = false;
    m_specDropdownProvince = -1;
    m_armySliderActive = false;
    m_inCeasefireScreen = false;
    m_tradeMode = false;
    m_ceasefireTargetIso.clear();
    m_ceasefireOurMoney = 0;
    m_ceasefireTheirMoney = 0;
    m_ceasefireMoneyDrag = -1;
    m_ceasefireOurProvs.clear();
    m_ceasefireTheirProvs.clear();
    m_ceasefireOurDropClaims.clear();
    m_ceasefireTheirDropClaims.clear();
    m_ceasefireMapSrcX = 0; m_ceasefireMapSrcY = 0;
    m_ceasefireMapZoom = 1.0f;
    m_ceasefireSelectMode = 0;
    m_ceasefireOurReleaseTag.clear();
    m_ceasefireOurReleaseProvs.clear();
    m_ceasefireTheirReleaseTag.clear();
    m_ceasefireTheirReleaseProvs.clear();
    m_ceasefireOurProvsTo.clear();
    m_ceasefireTheirProvsTo.clear();
    m_ceasefirePopExchange = false;
    for (auto& side : m_dealGoods) for (float& v : side) v = 0.0f;
    m_dealRecipientPick = 0;
    m_popProgrammes.clear();
    m_popOrders.clear();
    m_remembrance.clear();
    m_historyFired.clear();
    m_mpPopOps.clear();
    m_popActionsPid = 0;
    m_showRemembrance = false;
    m_ceasefireMapDragging = false;
    m_ceasefireMapDragPrevX = 0;
    m_ceasefireMapDragPrevY = 0;
    m_pendingCeasefireTerms.clear();
    m_acceptedCeasefireTerms.clear();
    m_armyMoveDragSource = -1;
    m_armyMoveDragActive = false;
    m_armyMoveDragBtnDown = false;
    m_armyMoveDragHoverPid = -1;
    m_armyMovePickFrom = -1;
    m_armyMovePctSliderFrom = 0;
    m_armyMovePctSliderTo = 0;
    m_artillerySourceProvince = -1;
    m_artilleryTargetPid = -1;
    m_artillerySelectedType.clear();
    m_artilleryDragSource = -1;
    m_artilleryDragActive = false;
    m_artilleryDragHoverPid = -1;
    m_artilleryDragValidDest = false;
    m_researchAllocation = 0.25f;
    for (auto& g : m_researchGroups) g = ResearchGroup{};
    m_researchPoints = 0;
    m_researchHoveredNode = -1;
    m_researchTab = 0;
    m_researchAlert = false;   // don't carry a stale sidebar highlight into a new game
    m_politicsAlert = false;
    // Reset all research nodes to unresearched
    for (auto& n : m_researchNodes) {
        n.researched = false;
        n.inProgress = false;
    }
    // Clear per-country research state
    m_countryResearched.clear();

    m_newWorldName = worldName;
    m_newWorldMapPath = mapName;
    m_showNewWorldDialog = false;

    // Set auto-save creation flag — will create save in LOAD_CREATE_SAVE phase
    m_loadingShouldCreateSave = true;
    m_loadingWorldName = worldName;

    // Use async loading - runs one step per frame in the game loop
    std::string odmPath = mapName;
    startLoading(odmPath);
    m_currentScreen = SCREEN_LOADING;
}

// Countries no scenario offers as a seat, by their scenario-local code.
//
// IN THE BINARY, NOT IN THE MAP, and that distinction is the whole of what
// this can promise. There is no "playable" field in a .odmap and this does not
// add one: a flag in the archive is a flag the owner of the archive can clear
// in a text editor, so a rule that lived there would be a suggestion. Here it
// costs a rebuild instead.
//
// It is NOT a guarantee against the owner of the file, and must not be sold as
// one. Single-player runs on the player's machine, the map is the player's
// file, and at the point the list above is built the only identity the loader
// has is the path it loaded from. Rename the country in countries.json and
// this rule no longer matches -- there is nothing here that could notice.
//
// WHERE IT IS ENFORCED FOR REAL is multiplayer, and not by this function: the
// host publishes the list built above, and Lobby::claimCountry now refuses
// anything outside it. A modified client can ask for whatever it likes; the
// host is the one that answers, and its answer comes from its own map.
//
// Codes are scenario-local, so this withholds a specific regime in a specific
// scenario rather than a real country: NSR is the occupation government in the
// Axis-victory scenario, and nothing else in the game uses that code. The
// German Empire in Mitteleuropa is GER and is perfectly playable.
//
// Written as a comparison rather than a `const char*` table on purpose:
// tools/i18n_extract.py collects the literals out of such a declaration, and a
// country code is not text anybody reads. The catalogue holds no ISO codes --
// its only three-letter entries are words on screen -- and adding one would
// put "NSR" in front of nineteen translators.
bool Game::countryWithheldFromPlay(const std::string& isoA3) {
    return isoA3 == "NSR";
}

void Game::startLoadedGame(const std::string& saveName) {
    // The save's own NAME, not its path: a path is "/Users/<real name>/...".
    // Stripped of its directory and extension for the same reason.
    {
        std::string n = saveName;
        const size_t slash = n.find_last_of("/\\");
        if (slash != std::string::npos) n = n.substr(slash + 1);
        const size_t dot = n.rfind(".odsv");
        if (dot != std::string::npos) n = n.substr(0, dot);
        m_currentWorldName = n;
    }
    m_tutorialMode = false;   // a real world, whatever the last one was
    AISystem::s_tutorialAI = false;
    unloadGameData();
    // Clear all game state (same as startNewGame)
    m_provincePopulations.clear();
    m_provinceCompass.clear();
    m_provinceMinorities.clear();
    m_provinceResources.clear();
    m_provinceIndustry.clear();
    m_provinceArmies.clear();
    m_ships.clear();
    m_shipRoutePreview.clear();   // display cache; belongs to the world going away
    m_battles.clear();            // unfinished fights belong to the old world
    m_pendingWithdraws.clear();
    m_provincePorts.clear();
    m_claims.clear();
    m_claimsByProvince.clear();
    m_relations.clear();
    // Reputation is world state like any other: a new or loaded world must not
    // inherit who lied to whom in the last one.
    m_credibility.clear();
    m_openClaims.clear();
    m_credibilityHits = 0;
    m_credibilityLow = 1.0f;
    m_selectedShipIndices.clear();
    m_countryShipIndices.clear();
    m_countryProvinceIds.clear();
    m_provinceCenters.clear();
    m_provinceRadius.clear();
    m_countryCenters.clear();
    m_countryLabels.clear();
    m_provincePixels.clear();
    m_coastalCache.clear();   // answers belong to the map that is going away
    m_portAnchorCache.clear();
    m_provincePopArray.clear();
    m_provinceCountryLookup.clear();
    m_countryProvinces.clear();
    m_countryPixelCount.clear();
    std::vector<uint32_t>().swap(m_provinceEdgePixels);
    std::vector<PixelBox>().swap(m_provinceBounds);
    std::vector<Color>().swap(m_sheetOverlayBuf);   // painted on these provinces
    m_districtMap.fitKey = m_claimsMap.fitKey = m_dealMap.fitKey = m_profileMap.fitKey = -1;
    m_countryRelationColors.clear();
    m_playerCountryId = 0;
    m_lastSelectedProvince = 0;
    m_lastPopCountryId = -1;
    m_lastRelationsCountryId = -1;
    m_lastClaimsCountryId = -1;
    m_showClaims = false;
    m_activeViewTab = 0;
    m_shipPanelScroll = 0;
    m_shipListFocusIndex = -1;
    m_mapDate.clear();

    // saveName might be just filename or full path - extract filename
    std::string fileName = saveName;
    size_t lastSlash = fileName.find_last_of('/');
    if (lastSlash != std::string::npos) fileName = fileName.substr(lastSlash + 1);

    std::string savePath = m_dataDir + "saves/" + fileName;
    startLoadingSave(savePath);
    m_currentScreen = SCREEN_LOADING;
}

void Game::reloadBorders() {
    // Borders, glow and the political layer are pictures. A dedicated server
    // draws none, and each of these walks or copies the whole map raster.
    if (m_headless || !m_renderer) return;
    m_renderer->computeBorderTexture(m_provinces);
    // ── THE GLOW IS BUILT ONCE ──
    // It is each province's outline, from province ids alone: owners never
    // enter it, and nothing in a game moves a province's pixels. This ran on
    // every call anyway -- every turn, on every client, a 33-million-pixel
    // pass of about 1.3 s in a browser. Every world load clears it
    // (buildProvinceData), so a new map is never drawn with an old outline.
    // Built here only if the load did not build it, which happens when the
    // borders came after it.
    if (!m_renderer->hasGlowMap()) m_renderer->rebuildGlowMap(m_provinces);
    m_renderer->rebuildSelectionGlow();
    generatePoliticalTexture();
}

void Game::rebuildFlags() {
    // Unload existing flags
    for (auto& [id, tex] : m_countryFlags) {
        if (tex.id > 0) UnloadTexture(tex);
    }
    m_countryFlags.clear();

    for (auto& [id, c] : m_countries.getAll()) {
        // Two hundred-odd countries, each a rendered 256x128 flag. Individually
        // quick, collectively one of the longer phases, and it is the LAST
        // thing before the map appears -- so an unpumped stall here is the one
        // a player hears just as they expect the game to start.
        Audio::get().pump();
        // Stream mode overrides the preference rather than changing it: a
        // streamer turning the mode off later must get their setting back, not
        // whatever it was overwritten with.
        const bool actual = showsActualFlags();
        const FlagPattern& fp = actual ? c.flagActual : c.flagCensored;
        Texture2D tex = FlagRenderer::render(fp, 256, 128, m_dataDir, &m_odmJsonData);
        m_countryFlags[id] = tex;
    }
}
