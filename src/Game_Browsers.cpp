#include "Game.h"
#include "Sheet.h"
#include "Theme.h"   // chromeLedger (force-included in the client, not the server)
#include "Access.h"
#include "util/LoadLog.h"
#include "TextInput.h"
#include <cstring>
#include "Audio.h"
#include "SaveManager.h"
#include "GameInternals.h"
#include "Keybinds.h"
#include "Game_Gdtl.h"
#include "util/NativeDialog.h"
#include "raymath.h"
#include "miniz.h"
#include "miniz_zip.h"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <cctype>
#include <string>
#include <fstream>
#include <cstdio>
#include <filesystem>
#ifdef _WIN32
#include <direct.h>
#endif
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <ctime>

// ─── Thumbnail cache ─────────────────────────────────────
void Game::clearThumbCache() {
    for (auto& [path, tex] : m_thumbCache) {
        if (tex.id > 0) UnloadTexture(tex);
    }
    m_thumbCache.clear();
}

// ─── Save / change tracking ──────────────────────────────
bool Game::trySaveGame() {
    // The tutorial is practice. Saying so is better than the generic "no save
    // file active", which reads as a fault rather than as the intention.
    if (m_tutorialMode) {
        m_saveFeedback = "The tutorial is not saved.";
        m_saveFeedbackTimer = 2.0f;
        return false;
    }
    if (m_currentSavePath.empty()) {
        m_saveFeedback = "No save file active!";
        m_saveFeedbackTimer = 2.0f;
        return false;
    }

    // Sync current treasuries into save metadata before writing
    SaveMetadata meta = SaveManager::readMetadata(m_currentSavePath);
    for (auto& [cid, c] : m_countries.getAll())
        meta.countryTreasuries[cid] = c.treasury;

    // Update metadata with treasury + timestamp
    if (!SaveManager::updateLastPlayed(m_currentSavePath, &meta)) {
        m_saveFeedback = "Failed to save game!";
        m_saveFeedbackTimer = 2.0f;
        return false;
    }
    // Save full state snapshot
    {
        std::vector<std::pair<std::string, std::string>> rebelFiles;
        for (auto& [cid2, svg] : m_rebelFlagSvgs)
            rebelFiles.push_back({"rebellion/" + std::to_string(cid2) + ".svg", svg});
        // Persist the rebel countries themselves, not just their flags —
        // otherwise their provinces reload as ownerless limbo.
        { std::string rj = buildRebelsJson(); if (!rj.empty()) rebelFiles.push_back({"rebels.json", rj}); }
        // Checked, for the reason written over the appendTurn call in
        // Game_TurnLogic.cpp: state.json is the research, the claims, the
        // active policies and the pending orders, and reporting "Game saved
        // successfully!" over a write that did not happen is worse than
        // reporting nothing.
        if (!SaveManager::writeState(m_currentSavePath, saveStateJson(), rebelFiles)) {
            m_saveFeedback = "Failed to save game!";
            m_saveFeedbackTimer = 4.0f;
            LoadLog() << "Save FAILED (state): " << m_currentSavePath << std::endl;
            return false;
        }
    }

    m_unsavedChanges = false;
    m_autoCreatedSave = false;
    m_saveFeedback = "Game saved successfully!";
    m_saveFeedbackTimer = 2.0f;
    LoadLog() << "Game saved: " << m_currentSavePath << std::endl;
    achNote("saves_made");
    return true;
}

void Game::trackChange() {
    m_unsavedChanges = true;
}

// ─── Thumbnail loading ───────────────────────────────────
Texture2D Game::getThumbTexture(const std::string& path) {
    auto it = m_thumbCache.find(path);
    if (it != m_thumbCache.end() && it->second.id > 0)
        return it->second;

    // Load and cache
    Image img = LoadImage(path.c_str());
    if (img.data == nullptr) return Texture2D{0};
    ImageResize(&img, 160, 80);
    Texture2D tex = LoadTextureFromImage(img);
    UnloadImage(img);
    m_thumbCache[path] = tex;
    return tex;
}

Texture2D Game::getThumbTextureFromODM(const std::string& odmPath) {
    // A MISS IS AN ANSWER, and it has to be allowed to count as one.
    //
    // The entry is written below whether or not a thumbnail was found -- but
    // this read used to require `id > 0` before trusting it, so a map with no
    // thumb.png inside (or, on the web, one whose .odmap has not been fetched
    // yet) was never actually cached. Both call sites are per-frame draws, so
    // every such map re-read its ENTIRE .odmap off disk and re-parsed the zip
    // sixty times a second: on the six standard maps that is roughly 4 MB of
    // file I/O per frame on the map browser. On the web the open fails instead,
    // and raylib logs a warning for each one, which is thousands of console
    // lines a second -- and console output in a browser is not cheap.
    //
    // clearThumbCache() already skips id == 0 when unloading, so a remembered
    // miss costs nothing and loadMapEntries() clears the lot when the list is
    // rebuilt.
    auto it = m_thumbCache.find(odmPath);
    if (it != m_thumbCache.end())
        return it->second;

    Texture2D tex{0};
    unsigned char* zipData = nullptr;
    int zipSize = 0;
    zipData = LoadFileData(odmPath.c_str(), &zipSize);
    if (zipData && zipSize > 0) {
        mz_zip_archive zip{};
        if (mz_zip_reader_init_mem(&zip, zipData, zipSize, 0)) {
            int idx = mz_zip_reader_locate_file(&zip, "thumb.png", nullptr, 0);
            if (idx >= 0) {
                size_t sz = 0;
                void* pngData = mz_zip_reader_extract_to_heap(&zip, idx, &sz, 0);
                if (pngData && sz > 0) {
                    Image img = LoadImageFromMemory(".png", (const unsigned char*)pngData, (int)sz);
                    if (img.data) {
                        ImageResize(&img, 160, 80);
                        tex = LoadTextureFromImage(img);
                        UnloadImage(img);
                    }
                    mz_free(pngData);
                }
            }
            mz_zip_reader_end(&zip);
        }
        RL_FREE(zipData);
    }
    m_thumbCache[odmPath] = tex;
    return tex;
}

// ─── Map entry loading ───────────────────────────────────
void Game::loadMapEntries() {
    m_mapEntries.clear();
    clearThumbCache();

    // Load standard maps from maps_index.json.
    //
    // data/STDmaps/maps_index.json, which is where tools/generate_scenario.py
    // has always written it. This looked one directory up, in data/, so the
    // file was never found and every launch on every platform fell through to
    // the scan below -- which opens all six .odmap archives purely to read the
    // metadata.json inside each. That was invisible on desktop, where they are
    // already on disk, and is not survivable on the web, where they are now
    // fetched on demand: the map browser is the screen a player picks a
    // scenario FROM, so it has to list six worlds before any of them has been
    // downloaded. See the preload exclusions in CMakeLists.txt.
    //
    // The field names below are the ones update_index() writes, not the ones
    // this code used to guess at. "id" and "thumb" were never in the file, so
    // every entry took the defaults: id "unknown" for all six, and one
    // thumbnail path they all shared.
    std::ifstream f(m_dataDir + "STDmaps/maps_index.json");
    if (!f) {
        // Where this used to look. One failed open, and an install that does
        // keep an index here is still read rather than silently rescanned.
        f.clear();
        f.open(m_dataDir + "maps_index.json");
    }
    if (f) {
        try {
            auto j = nlohmann::json::parse(f);
            for (auto& entry : j) {
                MapEntry me;
                me.filename = entry.value("filename", std::string());
                if (me.filename.size() < 7 ||
                    me.filename.substr(me.filename.size() - 6) != ".odmap")
                    continue;
                // Derived from the filename, because the index carries no id --
                // and derived the SAME way the scan below derives it. Two paths
                // that disagreed about a map's id would be two paths that
                // disagreed about which thumbnail belongs to it.
                me.id = me.filename.substr(0, me.filename.size() - 6);
                me.name = entry.value("name", me.id);
                me.description = entry.value("description", "");
                me.author = entry.value("author", "");
                me.license = entry.value("license", "");
                me.hasScripts = entry.value("hasScripts", false);
                me.directory = m_dataDir + "STDmaps/";
                me.thumbPath = me.directory +
                               entry.value("thumbnail", me.id + "_thumb.png");
                me.isStandard = true;
                m_mapEntries.push_back(me);
            }
        } catch (std::exception& e) {
            LoadLog() << "Failed to parse maps_index.json: " << e.what() << std::endl;
        }
    }
    // Not an else: an index that is missing, unparseable or empty all mean the
    // same thing here, and the scan is what rescues each of them.
    if (m_mapEntries.empty()) {
        // Fallback: scan STDmaps/ for .odmap files
        std::string stdDir = m_dataDir + "STDmaps/";
        // std::filesystem rather than dirent.h, which MSVC does not have. It
        // also replaces the d_type/stat split below: is_directory() is one
        // question with one answer on every platform.
        {
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(stdDir, ec)) {
                if (entry.is_directory()) continue;
                std::string name = entry.path().filename().string();
                if (name.size() < 6 || name.substr(name.size() - 6) != ".odmap") continue;
                // Campaigns are listed on their own screen, not here.
                if (name.rfind("campaign_", 0) == 0) continue;

                std::string fullPath = stdDir + name;
                std::ifstream file(fullPath, std::ios::binary | std::ios::ate);
                if (!file) continue;
                std::streamsize fsize = file.tellg();
                file.seekg(0, std::ios::beg);
                if (fsize < 22) { file.close(); continue; }
                std::vector<uint8_t> zipData(fsize);
                if (!file.read(reinterpret_cast<char*>(zipData.data()), fsize)) { file.close(); continue; }
                file.close();

                mz_zip_archive zip{};
                if (!mz_zip_reader_init_mem(&zip, zipData.data(), zipData.size(), 0)) continue;

                MapEntry me;
                me.id = name.substr(0, name.size() - 6);
                me.name = me.id;
                me.filename = name;
                me.directory = stdDir;
                me.thumbPath = me.directory + me.id + "_thumb.png";
                me.isStandard = true;
                me.description = "";
                me.author = "";
                me.license = "";
                me.hasScripts = false;

                int metaIdx = mz_zip_reader_locate_file(&zip, "metadata.json", nullptr, 0);
                if (metaIdx >= 0) {
                    size_t metaSize = 0;
                    char* metaData = (char*)mz_zip_reader_extract_to_heap(&zip, metaIdx, &metaSize, 0);
                    if (metaData && metaSize > 0) {
                        try {
                            auto j = nlohmann::json::parse(metaData, metaData + metaSize);
                            if (j.contains("name") && j["name"].is_string())
                                me.name = j["name"];
                            if (j.contains("author") && j["author"].is_string())
                                me.author = j["author"];
                            if (j.contains("license") && j["license"].is_string())
                                me.license = j["license"];
                            if (j.contains("has_scripts") && j["has_scripts"].is_boolean())
                                me.hasScripts = j["has_scripts"];
                            if (j.contains("description") && j["description"].is_string())
                                me.description = j["description"];
                        } catch (...) {}
                        mz_free(metaData);
                    }
                }

                mz_zip_reader_end(&zip);
                m_mapEntries.push_back(me);
            }
        }
    }

    // Scan custom maps directory
    std::string customDir = m_dataDir + "custom_maps/";
    {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(customDir, ec)) {
            std::string id = entry.path().filename().string();
            const bool isDir = entry.is_directory();

            // A bare "<name>.odmap" dropped in here (which is exactly what the
            // map editor's Export produces) is a valid custom map too — read
            // its metadata straight out of the archive. Without this, exported
            // maps sat in the folder but never appeared in the browser.
            if (!isDir) {
                if (id.size() < 7 || id.substr(id.size() - 6) != ".odmap") continue;

                MapEntry me;
                me.id = id.substr(0, id.size() - 6);
                me.name = me.id;
                me.filename = id;
                me.directory = customDir;
                me.thumbPath = customDir + me.id + "_thumb.png"; // fallback; thumb.png inside the zip wins
                me.isStandard = false;
                me.isLooseFile = true;

                std::string odmPath = customDir + id;
                int zipSize = 0;
                unsigned char* zipData = LoadFileData(odmPath.c_str(), &zipSize);
                if (zipData && zipSize > 22) {
                    mz_zip_archive zip{};
                    if (mz_zip_reader_init_mem(&zip, zipData, zipSize, 0)) {
                        int metaIdx = mz_zip_reader_locate_file(&zip, "metadata.json", nullptr, 0);
                        if (metaIdx >= 0) {
                            size_t metaSize = 0;
                            char* metaData = (char*)mz_zip_reader_extract_to_heap(&zip, metaIdx, &metaSize, 0);
                            if (metaData && metaSize > 0) {
                                try {
                                    auto j = nlohmann::json::parse(metaData, metaData + metaSize);
                                    if (j.contains("name") && j["name"].is_string()) me.name = j["name"];
                                    if (j.contains("author") && j["author"].is_string()) me.author = j["author"];
                                    if (j.contains("license") && j["license"].is_string()) me.license = j["license"];
                                    if (j.contains("description") && j["description"].is_string()) me.description = j["description"];
                                    if (j.contains("has_scripts") && j["has_scripts"].is_boolean()) me.hasScripts = j["has_scripts"];
                                } catch (...) {}
                                mz_free(metaData);
                            }
                        }
                        mz_zip_reader_end(&zip);
                    }
                }
                if (zipData) RL_FREE(zipData);
                m_mapEntries.push_back(me);
                continue;
            }

            MapEntry me;
            me.id = id;
            me.directory = customDir + id + "/";
            me.thumbPath = me.directory + "map_thumb.png";
            me.isStandard = false;

            // Load meta.json
            std::string metaPath = me.directory + "meta.json";
            std::ifstream mf(metaPath);
            if (mf) {
                try {
                    auto j = nlohmann::json::parse(mf);
                    me.name = j.value("name", id);
                    me.description = j.value("description", "");
                    me.author = j.value("author", "");
                    me.license = j.value("license", "");
                    me.hasScripts = j.value("hasScripts", false);
                    me.filename = j.value("filename", "map.odmap");
                } catch (...) {}
            } else {
                me.name = id;
                me.filename = "map.odmap";
            }
            m_mapEntries.push_back(me);
        }
    }
}

// ─── World browser ───────────────────────────────────────
// The campaign flame: the Campaigns title and the badge on every campaign save.
//
// A teardrop with a rounded base and a tip that leans and sways, in three
// nested tongues -- red-orange, orange, yellow -- over a white-hot root. Each
// tongue is the same outline, smaller and lower, so the core sits in the base
// the way it does in a real flame rather than in the middle. Centred on
// (cx, cy); `size` is the half-height.
//
// Triangles are drawn in both windings: the fan is built down one side and up
// the other, and which of those reads counter-clockwise depends on the screen's
// y axis -- drawing both is cheaper than being wrong about it on one platform.
static void flameTongue(float cx, float cy, float h, float w, float lean, Color col) {
    constexpr int N = 14;
    Vector2 right[N + 1], left[N + 1];
    for (int i = 0; i <= N; ++i) {
        const float s = (float)i / N;                       // 0 = tip, 1 = base
        const float y = cy - h + 2.0f * h * s;
        float half;
        if (s <= 0.70f) half = w * std::pow(std::sin(1.5707963f * s / 0.70f), 0.85f);
        else {
            const float k = (s - 0.70f) / 0.30f;
            half = w * std::sqrt(std::max(0.0f, 1.0f - k * k));
        }
        const float mid = cx + lean * h * std::pow(1.0f - s, 2.4f);
        right[i] = {mid + half, y};
        left[i]  = {mid - half, y};
    }
    const Vector2 c = {cx, cy + h * 0.35f};
    auto tri = [&](Vector2 a, Vector2 b) {
        DrawTriangle(c, a, b, col);
        DrawTriangle(c, b, a, col);
    };
    for (int i = 0; i < N; ++i) {
        tri(right[i], right[i + 1]);
        tri(left[i + 1], left[i]);
    }
    tri(left[0], right[0]);
    tri(right[N], left[N]);
}

void Game::drawFlameIcon(float cx, float cy, float size) {
    // A slow sway, out of step between flames so a list of saves does not
    // flicker in unison.
    const float t = (float)GetTime();
    const float sway = 0.18f + 0.07f * std::sin(t * 2.3f + cx * 0.05f + cy * 0.031f);
    const float h = size;
    flameTongue(cx, cy, h, h * 0.58f, sway, Color{214, 64, 28, 255});
    flameTongue(cx, cy + h * 0.22f, h * 0.76f, h * 0.44f, sway * 0.8f, Color{244, 136, 34, 255});
    flameTongue(cx, cy + h * 0.46f, h * 0.48f, h * 0.29f, sway * 0.5f, Color{255, 212, 88, 255});
    DrawEllipse((int)cx, (int)(cy + h * 0.78f), h * 0.16f, h * 0.10f, Color{255, 246, 210, 255});
}

// The three labels the sort control cycles through. Index is m_config.saveSortMode.
static const char* kSaveSortLabels[] = {"Last played", "Name", "Turns"};
constexpr int kSaveSortCount = (int)(sizeof(kSaveSortLabels) / sizeof(kSaveSortLabels[0]));
std::string Game::saveSortText() const {
    const int mode = std::clamp(m_config.saveSortMode, 0, kSaveSortCount - 1);
    return std::string(T("Sort")) + ": " + T(kSaveSortLabels[mode]);
}

void Game::sortWorldInfos() {
    // Keep the highlight on the same world across a re-sort by matching on
    // filename rather than trusting the old index.
    std::string selected;
    if (m_fileIndex >= 0 && m_fileIndex < (int)m_worldInfos.size())
        selected = m_worldInfos[m_fileIndex].filename;

    const int mode = std::clamp(m_config.saveSortMode, 0, kSaveSortCount - 1);
    std::stable_sort(m_worldInfos.begin(), m_worldInfos.end(),
        [mode](const SaveWorldInfo& a, const SaveWorldInfo& b) {
            // Pinned worlds float above everything else, whatever the mode.
            if (a.pinned != b.pinned) return a.pinned;
            switch (mode) {
                case 1: {  // Name, A-Z, case-insensitive
                    std::string an = a.worldName, bn = b.worldName;
                    for (auto& ch : an) ch = (char)std::tolower((unsigned char)ch);
                    for (auto& ch : bn) ch = (char)std::tolower((unsigned char)ch);
                    if (an != bn) return an < bn;
                    return a.filename < b.filename;
                }
                case 2:    // Turns, most first
                    if (a.turnCount != b.turnCount) return a.turnCount > b.turnCount;
                    return a.lastPlayed > b.lastPlayed;
                default:   // 0: last played, most recent first (ISO 8601 sorts lexically)
                    if (a.lastPlayed != b.lastPlayed) return a.lastPlayed > b.lastPlayed;
                    return a.worldName < b.worldName;
            }
        });

    if (!selected.empty())
        for (int i = 0; i < (int)m_worldInfos.size(); ++i)
            if (m_worldInfos[i].filename == selected) { m_fileIndex = i; break; }
}

void Game::toggleWorldPinned(int index) {
    if (index < 0 || index >= (int)m_worldInfos.size()) return;
    auto& wi = m_worldInfos[index];
    wi.pinned = !wi.pinned;
    auto& pins = m_config.pinnedSaves;
    auto it = std::find(pins.begin(), pins.end(), wi.filename);
    if (wi.pinned) { if (it == pins.end()) pins.push_back(wi.filename); }
    else if (it != pins.end()) pins.erase(it);
    m_config.save(m_configPath);
    sortWorldInfos();
}

void Game::drawWorldBrowser() {
    // The theme's "world_browser" screen if it has one (Classic: the game's own drawing,
    // below, over the whole window); else exactly that, directly.
    if (drawThemedScreen("world_browser")) return;
    drawMenuBackground();
    drawWorldBrowserBody();
}

void Game::drawWorldBrowserBody() {
    if (odTheme::chromeLedger()) { drawWorldBrowserSheet(); return; }   // Game_SheetMenus.cpp
    int centerX = m_screenW / 2;

    DrawRectangleGradientV(0, 0, m_screenW, 100, {0, 0, 0, 200}, {0, 0, 0, 0});

    // Title
    const char* title = "Select World";
    int titleSize = 40;
    int titleW = MeasureText(title, titleSize);
    DrawText(title, centerX - titleW / 2, 40, titleSize, hexToColor(m_config.accent()));

    if (m_showDeleteConfirm) {
        // ── Delete confirmation dialog ──
        DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
        int dlgW = 500, dlgH = 180;
        int dlgX = (m_screenW - dlgW) / 2;
        int dlgY = (m_screenH - dlgH) / 2;
        DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

        const char* msg = "Delete this world permanently?";
        int msgSize = 24;
        int msgW = MeasureText(msg, msgSize);
        DrawText(msg, centerX - msgW / 2, dlgY + 30, msgSize, WHITE);

        std::string sub = m_worldInfos[m_deleteWorldIndex].worldName;
        int subSize = 18;
        int subW = MeasureText(sub.c_str(), subSize);
        DrawText(sub.c_str(), centerX - subW / 2, dlgY + 65, subSize, hexToColor(m_config.accent()));

        // Buttons
        int btnW = 120, btnH = 40;
        int btnY = dlgY + dlgH - 60;
        Vector2 mouse = getMouse();

        // Delete button (red)
        Rectangle delBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        bool delHov = CheckCollisionPointRec(mouse, delBtn);
        DrawRectangleRounded(delBtn, 0.2f, 8, delHov ? Color{180, 40, 40, 255} : Color{120, 30, 30, 255});
        int delW = MeasureText(T("Delete"), 20);
        DrawText(T("Delete"), (int)(delBtn.x + (btnW - delW) / 2), (int)(delBtn.y + 10), 20, WHITE);
        odAccess::drawHoldProgress(&odAccess::kDeleteWorld, delBtn);

        // Cancel button
        Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
        bool canHov = CheckCollisionPointRec(mouse, canBtn);
        DrawRectangleRounded(canBtn, 0.2f, 8, canHov ? Color{80, 80, 90, 255} : Color{50, 50, 60, 255});
        int canW = MeasureText(T("Cancel"), 20);
        DrawText(T("Cancel"), (int)(canBtn.x + (btnW - canW) / 2), (int)(canBtn.y + 10), 20, WHITE);

        return;
    }

    if (m_showWorldSettings) {
        // ── World settings overlay ──
        DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
        int dlgW = 500, dlgH = 340;
        int dlgX = (m_screenW - dlgW) / 2;
        int dlgY = (m_screenH - dlgH) / 2;
        DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

        auto& wi = m_worldInfos[m_worldSettingsIndex];
        DrawText(T("World Settings"), centerX - MeasureText(T("World Settings"), 28) / 2, dlgY + 20, 28, hexToColor(m_config.accent()));

        int yOff = dlgY + 70;
        int fs = 18;
        DrawText(("Name: " + wi.worldName).c_str(), dlgX + 30, yOff, fs, WHITE); yOff += 30;
        DrawText(("File: " + wi.filename).c_str(), dlgX + 30, yOff, fs, LIGHTGRAY); yOff += 30;
        DrawText(("Version: " + wi.version).c_str(), dlgX + 30, yOff, fs, LIGHTGRAY); yOff += 30;
        DrawText(("Last Played: " + wi.lastPlayed).c_str(), dlgX + 30, yOff, fs, LIGHTGRAY); yOff += 30;
        DrawText(("Turns: " + std::to_string(wi.turnCount)).c_str(), dlgX + 30, yOff, fs, LIGHTGRAY); yOff += 40;

        // Turn History — full-width row above the Rename/Close row
        Vector2 mouse = getMouse();
        int histW = 260, histH = 38;
        Rectangle histBtn = {(float)(centerX - histW / 2), (float)(dlgY + dlgH - 108), (float)histW, (float)histH};
        bool histHov = CheckCollisionPointRec(mouse, histBtn);
        DrawRectangleRounded(histBtn, 0.2f, 8, histHov ? ColorAlpha(hexToColor(m_config.accent()), 0.30f)
                                                       : ColorAlpha(hexToColor(m_config.accent()), 0.15f));
        DrawRectangleRoundedLines(histBtn, 0.2f, 8, hexToColor(m_config.accent()));
        const char* histLabel = "Turn History / Timelapse";
        odText::fitAudit(histLabel, (int)histW - 8, 18, "browser history button");
        int hfs = 18;
        const std::string hfit = odText::fitToWidth(histLabel, (int)histW - 8, hfs, 13);
        DrawText(hfit.c_str(), (int)(histBtn.x + (histW - MeasureText(hfit.c_str(), hfs)) / 2),
                 (int)(histBtn.y + 10), hfs, WHITE);

        int btnW = 120, btnH = 40;
        int btnY = dlgY + dlgH - 55;

        // Rename button
        Rectangle renameBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        bool renameHov = CheckCollisionPointRec(mouse, renameBtn);
        DrawRectangleRounded(renameBtn, 0.2f, 8, renameHov ? Color{50, 120, 80, 255} : Color{40, 80, 60, 255});
        int rw = MeasureText(T("Rename"), 20);
        DrawText(T("Rename"), (int)(renameBtn.x + (btnW - rw) / 2), (int)(renameBtn.y + 10), 20, WHITE);

        // Close button
        Rectangle closeBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
        bool closeHov = CheckCollisionPointRec(mouse, closeBtn);
        DrawRectangleRounded(closeBtn, 0.2f, 8, closeHov ? Color{80, 80, 90, 255} : Color{50, 50, 60, 255});
        int cw = MeasureText(T("Close"), 20);
        DrawText(T("Close"), (int)(closeBtn.x + (btnW - cw) / 2), (int)(closeBtn.y + 10), 20, WHITE);

        return;
    }

    if (m_showRenameDialog) {
        // ── Rename dialog ──
        DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
        int dlgW = 520, dlgH = 220;
        int dlgX = (m_screenW - dlgW) / 2;
        int dlgY = (m_screenH - dlgH) / 2;
        DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

        Vector2 mouse = getMouse();

        const char* title2 = "Rename World";
        int titleW2 = MeasureText(title2, 28);
        DrawText(title2, centerX - titleW2 / 2, dlgY + 20, 28, hexToColor(m_config.accent()));

        DrawText(T("Enter new name:"), dlgX + 30, dlgY + 65, 16, LIGHTGRAY);

        // Text input box
        int inputX = dlgX + 30, inputY = dlgY + 90;
        int inputW = dlgW - 60, inputH = 36;
        DrawRectangleRounded({(float)inputX, (float)inputY, (float)inputW, (float)inputH}, 0.1f, 6, {40, 42, 55, 255});
        DrawRectangleRoundedLines({(float)inputX, (float)inputY, (float)inputW, (float)inputH}, 0.1f, 6, {100, 100, 120, 200});

        DrawText(m_renameWorldNewName.c_str(), inputX + 8, inputY + 8, 20, WHITE);

        // Blinking cursor
        if ((int)(GetTime() * 2) % 2 == 0) {
            int cursorX = inputX + 8 + MeasureText(m_renameWorldNewName.c_str(), 20);
            DrawRectangle(cursorX, inputY + 8, 2, 20, {200, 200, 210, 255});
        }

        // Confirm / Cancel buttons
        int btnW = 120, btnH = 40;
        int btnY = dlgY + dlgH - 58;
        bool canConfirm = !m_renameWorldNewName.empty();
        Rectangle confBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        bool confHov = CheckCollisionPointRec(mouse, confBtn) && canConfirm;
        DrawRectangleRounded(confBtn, 0.2f, 8, confHov ? Color{50, 120, 80, 255} : (canConfirm ? Color{40, 80, 60, 255} : Color{30, 40, 35, 200}));
        DrawText(T("Rename"), (int)(confBtn.x + (btnW - MeasureText(T("Rename"), 20)) / 2), (int)(confBtn.y + 10), 20, canConfirm ? WHITE : Color{100, 100, 100, 200});

        Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
        bool canHov = CheckCollisionPointRec(mouse, canBtn);
        DrawRectangleRounded(canBtn, 0.2f, 8, canHov ? Color{80, 80, 90, 255} : Color{50, 50, 60, 255});
        DrawText(T("Cancel"), (int)(canBtn.x + (btnW - MeasureText(T("Cancel"), 20)) / 2), (int)(canBtn.y + 10), 20, WHITE);

        // Warning about duplicate name
        std::string checkPath = m_dataDir + "saves/" + m_renameWorldNewName + ".odsv";
        struct stat chkStat;
        if (stat(checkPath.c_str(), &chkStat) == 0 && m_renameWorldNewName != m_renameWorldOldName) {
            std::string warn = T("A save with this name exists - will add (1), (2), etc.");
            DrawText(warn.c_str(), dlgX + 30, dlgY + dlgH - 102, 12, hexToColor(m_config.accent()));
        }

        return;
    }

    if (m_worldInfos.empty()) {
        const char* empty = "No worlds found. Start a new game and save it!";
        int emptyW = MeasureText(empty, 24);
        DrawText(empty, centerX - emptyW / 2, m_screenH / 2, 24, Color{200, 100, 100, 255});
        // Back button
        int backSize = 24;
        const char* backLabel = "< Back";
        int backW = MeasureText(backLabel, backSize);
        DrawText(backLabel, 20, m_screenH - 50, backSize, Color{200, 200, 210, 255});
        return;
    }

    // World list
    int count = (int)m_worldInfos.size();
    int itemH = 72;
    int startY = 90;
    int maxVisible = std::max(1, (m_screenH - startY - 60) / itemH);
    int maxScroll = std::max(0, count - maxVisible);
    m_fileScroll = std::clamp(m_fileScroll, 0, maxScroll);

    int visibleCount = std::min(count - m_fileScroll, maxVisible);
    const bool ledger = odTheme::chromeLedger();
    if (!ledger) DrawRectangle(20, startY - 8, m_screenW - 40, std::max(0, visibleCount) * itemH + 16, {0, 0, 0, 100});

    Vector2 mouse = getMouse();

    // Sort control, top-right above the list. Click to cycle the order; the
    // choice persists in config (handled in updateWorldBrowser).
    {
        const int mode = std::clamp(m_config.saveSortMode, 0, kSaveSortCount - 1);
        std::string label = std::string(T("Sort")) + ": " + T(kSaveSortLabels[mode]);
        int sw = MeasureText(label.c_str(), 16) + 24;
        Rectangle sortRect = {(float)(m_screenW - sw - 24), 48.0f, (float)sw, 30.0f};
        bool sortHov = CheckCollisionPointRec(mouse, sortRect);
        DrawRectangleRounded(sortRect, 0.3f, 6, sortHov ? Color{255, 255, 255, 28} : Color{0, 0, 0, 90});
        DrawRectangleRoundedLines(sortRect, 0.3f, 6, ColorAlpha(hexToColor(m_config.accent()), 0.5f));
        DrawText(label.c_str(), (int)sortRect.x + 12, (int)sortRect.y + 7, 16,
                 sortHov ? WHITE : Color{200, 200, 210, 255});
    }

    m_worldHover = -1;
    for (int i = 0; i < count; ++i) {
        int y = startY + (i - m_fileScroll) * itemH;
        // Only the rows the box holds: the one below it used to be drawn too,
        // half under "< Back", and took that button's clicks.
        if (i < m_fileScroll || i >= m_fileScroll + maxVisible) continue;

        auto& wi = m_worldInfos[i];
        bool isSelected = (i == m_fileIndex);
        bool isHovered = CheckCollisionPointRec(mouse, {(float)20, (float)y, (float)(m_screenW - 40), (float)itemH});
        if (isHovered) m_worldHover = i;

        // Row background
        Color bg = isSelected ? Color{60, 70, 100, 40} : (isHovered ? Color{255, 255, 255, 10} : Color{0, 0, 0, 0});
        DrawRectangleRounded({20, (float)y, (float)(m_screenW - 40), (float)itemH}, 0.08f, 8, bg);
        if (ledger) {   // ruled rows, their borders overlapping into one line
            const Color acc = hexToColor(m_config.accent());
            DrawRectangleLinesEx({20, (float)y, (float)(m_screenW - 40), (float)itemH + 1}, 1,
                                 isSelected ? acc : isHovered ? Color{200, 210, 224, 255} : Color{46, 53, 66, 255});
        }

        // Campaign flame badge, left of the name, so a campaign save reads
        // apart from an ordinary world at a glance.
        int nameX = 36;
        if (wi.campaign) {
            drawFlameIcon(46.0f, (float)(y + 17), 11.0f);
            nameX = 64;
        }

        // World name
        DrawText(wi.worldName.c_str(), nameX, y + 6, 22, WHITE);

        // Date line
        // No '|' in it: drawText reads one as the start of a translator's note
        // (Locale.cpp, stripContext) and drew nothing after the version.
        std::string dates;
        if (!wi.version.empty() && wi.version != "unknown") dates = "v" + wi.version + "    ";
        if (!wi.lastPlayed.empty() && wi.lastPlayed != "unknown")
            dates += std::string(T("Last played")) + " " + prettyPlayedAt(wi.lastPlayed);
        DrawText(dates.c_str(), nameX, y + 34, 13, Color{160, 160, 170, 255});

        // Turn count
        std::string turns = std::to_string(wi.turnCount) + " turn" + (wi.turnCount == 1 ? "" : "s");
        int turnW = MeasureText(turns.c_str(), 13);
        DrawText(turns.c_str(), nameX + (dates.empty() ? 0 : MeasureText(dates.c_str(), 13) + 20), y + 34, 13, ColorAlpha(hexToColor(m_config.accent()), 200.0f/255.0f));

        // Gear button
        int btnSize = 32;
        int gearX = m_screenW - 50 - btnSize - 10;
        int gearY = y + (itemH - btnSize) / 2;
        Rectangle gearRect = {(float)gearX, (float)gearY, (float)btnSize, (float)btnSize};
        bool gearHov = CheckCollisionPointRec(mouse, gearRect);
        DrawRectangleRounded(gearRect, 0.3f, 6, gearHov ? Color{200, 200, 200, 40} : Color{0, 0, 0, 0});
        // Gear symbol (cog-like: circle + teeth)
        int gcx = gearX + btnSize / 2, gcy = gearY + btnSize / 2;
        DrawCircle(gcx, gcy, 7, gearHov ? Color{220, 220, 230, 255} : Color{160, 160, 170, 255});
        DrawCircle(gcx, gcy, 4, bg);  // subtract center
        for (int t = 0; t < 8; ++t) {
            float ang = t * 3.14159f / 4;
            int tx = gcx + (int)(9 * cosf(ang));
            int ty = gcy + (int)(9 * sinf(ang));
            DrawCircle(tx, ty, 2.5f, gearHov ? Color{220, 220, 230, 255} : Color{160, 160, 170, 255});
        }

        // Delete button (X)
        int delX = gearX - 10 - btnSize;
        Rectangle delRect = {(float)delX, (float)gearY, (float)btnSize, (float)btnSize};
        bool delHov = CheckCollisionPointRec(mouse, delRect);
        DrawRectangleRounded(delRect, 0.3f, 6, delHov ? Color{180, 50, 50, 40} : Color{0, 0, 0, 0});
        DrawText("x", delX + 11, gearY + 6, 20, delHov ? Color{255, 80, 80, 255} : Color{200, 100, 100, 255});

        // Pin button, left of delete. A filled accent pin when pinned; a dim
        // outline otherwise. Pinned worlds sort to the top (see sortWorldInfos).
        int pinX = delX - 10 - btnSize;
        Rectangle pinRect = {(float)pinX, (float)gearY, (float)btnSize, (float)btnSize};
        bool pinHov = CheckCollisionPointRec(mouse, pinRect);
        DrawRectangleRounded(pinRect, 0.3f, 6, pinHov ? Color{200, 200, 200, 40} : Color{0, 0, 0, 0});
        {
            // A push-pin: a round head with a short stem going down-right.
            float pcx = pinX + btnSize / 2.0f, pcy = gearY + btnSize / 2.0f - 2.0f;
            Color pinCol = wi.pinned ? hexToColor(m_config.accent())
                                     : (pinHov ? Color{220, 220, 230, 255} : Color{140, 140, 150, 255});
            if (wi.pinned) {
                DrawCircleV({pcx, pcy}, 6.0f, pinCol);
                DrawCircleV({pcx, pcy}, 2.5f, bg);                 // bead hole
            } else {
                DrawCircleLinesV({pcx, pcy}, 6.0f, pinCol);
            }
            DrawLineEx({pcx, pcy + 5.0f}, {pcx + 5.0f, pcy + 12.0f}, 2.0f, pinCol);  // stem
        }

        // Selection highlight underline
        if (isSelected && !ledger) {
            int nameW = MeasureText(wi.worldName.c_str(), 22);
            DrawRectangle(nameX, y + 30, nameW, 2, ColorAlpha(hexToColor(m_config.accent()), 200.0f/255.0f));
        }
    }

    // Scroll indicators
    if (m_fileScroll > 0) {
        DrawText("^", centerX - 8, startY - 22, 18, Color{160, 160, 170, 200});
    }
    if (m_fileScroll < maxScroll) {
        DrawText("v", centerX - 8, m_screenH - 55, 18, Color{160, 160, 170, 200});
    }

    // Back button
    int backSize = 24;
    const char* backLabel = "< Back";
    int backW = MeasureText(backLabel, backSize);
    Rectangle backRect = {20, (float)(m_screenH - 48), (float)(backW + 24), (float)(backSize + 12)};
    bool backHov = CheckCollisionPointRec(mouse, backRect);
    DrawRectangleRounded(backRect, 0.1f, 8, backHov ? Color{255, 255, 255, 20} : BLANK);
    DrawText(backLabel, 20 + 12, m_screenH - 48 + 6, backSize, Color{200, 200, 210, 255});
}

void Game::updateWorldBrowser() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "world_browser", "world_browser_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;
    if (m_showDeleteConfirm) {
        Vector2 mouse = getMouse();
        int btnW = 120, btnH = 40;
        int centerX = m_screenW / 2;
        int dlgH = 180;
        int btnY = (m_screenH - dlgH) / 2 + dlgH - 60;

        Rectangle delBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};

        // Confirm Actions (Settings -> Accessibility) asks for the Delete
        // button to be held, or clicked a second time, rather than fired on one
        // click; off, this is the click itself. A first click only arms the
        // gate here -- the dialog stays up for the second.
        const bool released = clickReleasedHere();
        const bool deleteNow = odAccess::gate(&odAccess::kDeleteWorld, delBtn, mouse,
                                              released && CheckCollisionPointRec(mouse, delBtn));
        if (deleteNow || released) {
            if (deleteNow) {
                Audio::get().playSfx("confirm");
                // Delete the world file
                const std::string gone = m_worldInfos[m_deleteWorldIndex].filename;
                std::string path = m_dataDir + "saves/" + gone;
                std::remove(path.c_str());
                m_worldInfos.erase(m_worldInfos.begin() + m_deleteWorldIndex);
                // Do not leave a dangling pin pointing at a file that is gone.
                auto& pins = m_config.pinnedSaves;
                auto pit = std::find(pins.begin(), pins.end(), gone);
                if (pit != pins.end()) { pins.erase(pit); m_config.save(m_configPath); }
                m_showDeleteConfirm = false;
                m_deleteWorldIndex = -1;
                if (m_worldInfos.empty()) {
                    m_fileScroll = 0;
                }
            } else if (CheckCollisionPointRec(mouse, canBtn)) {
                Audio::get().playSfx("back");
                m_showDeleteConfirm = false;
                m_deleteWorldIndex = -1;
            }
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showDeleteConfirm = false;
            m_deleteWorldIndex = -1;
        }
        return;
    }

    if (m_showWorldSettings) {
        Vector2 mouse = getMouse();
        int centerX = m_screenW / 2;
        int dlgW = 500, dlgH = 340;
        int dlgY = (m_screenH - dlgH) / 2;
        int btnW = 120, btnH = 40;
        int btnY = dlgY + dlgH - 55;

        int histW = 260, histH = 38;
        Rectangle histBtn = {(float)(centerX - histW / 2), (float)(dlgY + dlgH - 108), (float)histW, (float)histH};
        Rectangle renameBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        Rectangle closeBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};

        if (clickReleasedHere()) {
            if (CheckCollisionPointRec(mouse, histBtn)) {
                Audio::get().playSfx("click_light");
                std::string path = m_dataDir + "saves/" + m_worldInfos[m_worldSettingsIndex].filename;
                m_showWorldSettings = false;
                m_worldSettingsIndex = -1;
                openHistoryScreen(path);
            } else if (CheckCollisionPointRec(mouse, renameBtn)) {
                Audio::get().playSfx("click_light");
                // Open rename dialog
                m_renameWorldOldName = m_worldInfos[m_worldSettingsIndex].worldName;
                m_renameWorldNewName = m_renameWorldOldName;
                m_renameWorldIndex = m_worldSettingsIndex;
                m_showRenameDialog = true;
                m_showWorldSettings = false;
            } else if (CheckCollisionPointRec(mouse, closeBtn)) {
                Audio::get().playSfx("back");
                m_showWorldSettings = false;
                m_worldSettingsIndex = -1;
            }
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showWorldSettings = false;
            m_worldSettingsIndex = -1;
        }
        return;
    }

    if (m_showRenameDialog) {
        Vector2 mouse = getMouse();
        int centerX = m_screenW / 2;

        // Handle text input
        int c = GetCharPressed();
        while (c > 0) {
            // Every character the field takes. Jittered, because a
            // typed word is a run of distinct taps, not one tap looped.
            Audio::get().playSfx("key_type", 0.12f);
            if (c >= 32 && c < 127 && m_renameWorldNewName.size() < 64) {
                // Sanitize: disallow path separators
                if (std::strchr(OD_FILENAME_FORBIDDEN, c) == nullptr)
                    m_renameWorldNewName += (char)c;
            }
            c = GetCharPressed();
        }
        odTextEditKeys(m_renameWorldNewName, 64, OD_FILENAME_FORBIDDEN);

        if (IsKeyPressed(KEY_ENTER) && !m_renameWorldNewName.empty()) {
            // The name becomes a filename, so it has to be one. See
            // odSafeFileName(): the field filter cannot stop "CON" or a
            // trailing dot, and both are names Windows does not store where
            // it was asked to.
            m_renameWorldNewName = odSafeFileName(m_renameWorldNewName);
            // Handle duplicate names by appending (1), (2), etc.
            std::string baseName = m_renameWorldNewName;
            std::string savePath = m_dataDir + "saves/" + m_renameWorldNewName + ".odsv";
            struct stat chkStat;
            int suffix = 1;
            while (stat(savePath.c_str(), &chkStat) == 0) {
                m_renameWorldNewName = baseName + " (" + std::to_string(suffix) + ")";
                savePath = m_dataDir + "saves/" + m_renameWorldNewName + ".odsv";
                suffix++;
            }

            // Rename the file
            std::string oldPath = m_dataDir + "saves/" + m_worldInfos[m_renameWorldIndex].filename;
            if (std::rename(oldPath.c_str(), savePath.c_str()) == 0) {
                // RENAMING A WORLD MUST NOT END IT.
                //
                // This called createSave(), which does what its name says: it
                // writes a NEW archive, holding the map, the metadata and an
                // empty index. Renaming a 120-turn world therefore left the
                // map and threw away all 120 turn deltas AND state.json --
                // the research, the politics, the claims, the pending orders,
                // the rebels and their flags. metadata.json kept saying 120,
                // so the loader walked 1..120, missed every one, applied
                // nothing and reported nothing: the world came back at day
                // one, in silence.
                //
                // updateLastPlayed() rewrites metadata.json and carries every
                // other entry across byte for byte, which is all a rename
                // needs.
                auto meta = SaveManager::readMetadata(savePath);
                meta.saveName = m_renameWorldNewName;
                SaveManager::updateLastPlayed(savePath, &meta);
                // Update world info
                m_worldInfos[m_renameWorldIndex].worldName = m_renameWorldNewName;
                m_worldInfos[m_renameWorldIndex].filename = m_renameWorldNewName + ".odsv";
            }

            m_showRenameDialog = false;
            m_renameWorldOldName.clear();
            m_renameWorldNewName.clear();
            m_renameWorldIndex = -1;
            return;
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showRenameDialog = false;
            m_renameWorldOldName.clear();
            m_renameWorldNewName.clear();
            m_renameWorldIndex = -1;
            return;
        }

        // Mouse button clicks for Rename / Cancel
        if (clickReleasedHere()) {
            int btnW = 120, btnH = 40;
            int btnY = (m_screenH - 220) / 2 + 220 - 58;
            Rectangle confBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
            Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
            if (CheckCollisionPointRec(mouse, confBtn) && !m_renameWorldNewName.empty()) {
                Audio::get().playSfx("confirm");
                // Same as the Enter path above.
                m_renameWorldNewName = odSafeFileName(m_renameWorldNewName);
                // Handle duplicate names by appending (1), (2), etc.
                std::string baseName = m_renameWorldNewName;
                std::string savePath = m_dataDir + "saves/" + m_renameWorldNewName + ".odsv";
                struct stat chkStat;
                int suffix = 1;
                while (stat(savePath.c_str(), &chkStat) == 0) {
                    m_renameWorldNewName = baseName + " (" + std::to_string(suffix) + ")";
                    savePath = m_dataDir + "saves/" + m_renameWorldNewName + ".odsv";
                    suffix++;
                }

                // Rename the file
                std::string oldPath = m_dataDir + "saves/" + m_worldInfos[m_renameWorldIndex].filename;
                if (std::rename(oldPath.c_str(), savePath.c_str()) == 0) {
                    // The same rename as the Enter-key path above, and the
                    // same reason it must not call createSave(). Two copies of
                    // this is how it survived being wrong.
                    auto meta = SaveManager::readMetadata(savePath);
                    meta.saveName = m_renameWorldNewName;
                    SaveManager::updateLastPlayed(savePath, &meta);
                    // Update world info
                    m_worldInfos[m_renameWorldIndex].worldName = m_renameWorldNewName;
                    m_worldInfos[m_renameWorldIndex].filename = m_renameWorldNewName + ".odsv";
                }

                m_showRenameDialog = false;
                m_renameWorldOldName.clear();
                m_renameWorldNewName.clear();
                m_renameWorldIndex = -1;
                return;
            }
            if (CheckCollisionPointRec(mouse, canBtn)) {
                Audio::get().playSfx("back");
                m_showRenameDialog = false;
                m_renameWorldOldName.clear();
                m_renameWorldNewName.clear();
                m_renameWorldIndex = -1;
                return;
            }
        }
        return;
    }

    if (m_worldInfos.empty()) {
        if (IsKeyPressed(KEY_ESCAPE) || clickReleasedHere()) {
            m_currentScreen = SCREEN_SINGLEPLAYER;
        }
        return;
    }

    int count = (int)m_worldInfos.size();
    int itemH = 72;
    int startY = 90;
    int maxVisible = std::max(1, (m_screenH - startY - 60) / itemH);
    int maxScroll = std::max(0, count - maxVisible);

    if (IsKeyPressed(KEY_UP)) {
        m_fileIndex = (m_fileIndex + count - 1) % count;
        if (m_fileIndex < m_fileScroll) m_fileScroll = m_fileIndex;
    }
    if (IsKeyPressed(KEY_DOWN)) {
        m_fileIndex = (m_fileIndex + 1) % count;
        if (m_fileIndex >= m_fileScroll + maxVisible) m_fileScroll = m_fileIndex - maxVisible + 1;
    }
    if (IsKeyPressed(KEY_ESCAPE)) {
        m_currentScreen = SCREEN_SINGLEPLAYER;
        return;
    }

    // Mouse wheel
    float wheel = odScrollWheelScreen();
    if (wheel != 0) {
        m_fileScroll -= (int)wheel;
        m_fileScroll = std::clamp(m_fileScroll, 0, maxScroll);
    }

    Vector2 mouse = getMouse();
    int btnSize = 32;

    // Back button click
    Rectangle backRect = {20, (float)(m_screenH - 48), (float)(MeasureText(T("< Back"), 24) + 24), (float)(24 + 12)};
    if (clickReleasedHere() && CheckCollisionPointRec(mouse, backRect)) {
        Audio::get().playSfx("back");
        m_currentScreen = SCREEN_SINGLEPLAYER;
        return;
    }

    // Sort control click: cycle the order, persist it, re-sort in place. Same
    // rect as the one drawn in drawWorldBrowser.
    {
        const int mode = std::clamp(m_config.saveSortMode, 0, kSaveSortCount - 1);
        std::string label = std::string(T("Sort")) + ": " + T(kSaveSortLabels[mode]);
        int sw = MeasureText(label.c_str(), 16) + 24;
        Rectangle sortRect = {(float)(m_screenW - sw - 24), 48.0f, (float)sw, 30.0f};
        if (clickReleasedHere() && CheckCollisionPointRec(mouse, sortRect)) {
            Audio::get().playSfx("click_light");
            m_config.saveSortMode = (mode + 1) % kSaveSortCount;
            m_config.save(m_configPath);
            sortWorldInfos();
            return;
        }
    }

    // Check per-row buttons and clicks
    int clickRow = -1;
    for (int i = 0; i < count; ++i) {
        int y = startY + (i - m_fileScroll) * itemH;
        if (i < m_fileScroll || i >= m_fileScroll + maxVisible) continue;   // as drawn

        int gearX = m_screenW - 50 - btnSize - 10;
        int gearY = y + (itemH - btnSize) / 2;
        Rectangle gearRect = {(float)gearX, (float)gearY, (float)btnSize, (float)btnSize};

        int delX = gearX - 10 - btnSize;
        Rectangle delRect = {(float)delX, (float)gearY, (float)btnSize, (float)btnSize};

        int pinX = delX - 10 - btnSize;
        Rectangle pinRect = {(float)pinX, (float)gearY, (float)btnSize, (float)btnSize};

        if (clickReleasedHere()) {
            if (CheckCollisionPointRec(mouse, gearRect)) {
                Audio::get().playSfx("click_light");
                m_worldSettingsIndex = i;
                m_showWorldSettings = true;
                return;
            }
            if (CheckCollisionPointRec(mouse, delRect)) {
                Audio::get().playSfx("click_light");
                m_deleteWorldIndex = i;
                m_showDeleteConfirm = true;
                return;
            }
            if (CheckCollisionPointRec(mouse, pinRect)) {
                Audio::get().playSfx("click_light");
                toggleWorldPinned(i);   // persists + re-sorts; keeps selection
                return;
            }
            // Row click
            if (CheckCollisionPointRec(mouse, {(float)20, (float)y, (float)(m_screenW - 40), (float)itemH})) {
                clickRow = i;
            }
        }
    }

    // Activate: click or enter/space
    bool activate = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE);
    if (clickRow >= 0) {
        Audio::get().playSfx("click_light");
        m_fileIndex = clickRow;
        activate = true;
    }

    if (activate) {
        m_fileIndex = std::clamp(m_fileIndex, 0, count - 1);
        // Update last_played before loading
        std::string path = m_dataDir + "saves/" + m_worldInfos[m_fileIndex].filename;
        SaveManager::updateLastPlayed(path);
        startLoadedGame(m_worldInfos[m_fileIndex].filename);
    }
}

// ─── Native file dialog ─────────────────────────────────
//
// This was osascript behind an #ifdef __APPLE__ and an empty string
// everywhere else, so "Import .odmap" opened a picker on macOS and did nothing
// whatsoever on Windows and Linux -- a button that looked live and was not.
// The real thing lives in util/NativeDialog.cpp now and speaks all three
// desktops; this is kept as the name the call sites already use.
static std::string nativeOpenFileDialog(const std::string& title, const std::string& type) {
    return NativeDialog::openFile(title, type);
}

// ─── Validate .odmap file ──────────────────────────────
static bool isValidOdomap(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    std::streamsize size = file.tellg();
    file.seekg(0, std::ios::beg);
    if (size < 22) return false;
    std::vector<uint8_t> data(size);
    if (!file.read(reinterpret_cast<char*>(data.data()), size)) return false;
    file.close();

    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, data.data(), data.size(), 0))
        return false;

    const char* required[] = {"land_sea.png", "provinces.png", "provinces.json", "countries.json"};
    int found = 0;
    for (auto& name : required) {
        if (mz_zip_reader_locate_file(&zip, name, nullptr, 0) >= 0)
            found++;
    }
    mz_zip_reader_end(&zip);
    return found >= 3; // at minimum land_sea + provinces.png + provinces.json or countries.json
}

// ─── Get unique directory name ─────────────────────────
static std::string uniqueDirName(const std::string& baseDir, const std::string& desired) {
    std::string dir = baseDir + desired;
    struct stat st;
    if (stat(dir.c_str(), &st) != 0)
        return dir; // doesn't exist, use as-is

    for (int i = 2; i < 999; ++i) {
        dir = baseDir + desired + "_" + std::to_string(i);
        if (stat(dir.c_str(), &st) != 0)
            return dir;
    }
    return baseDir + desired + "_" + std::to_string(rand() % 10000);
}

// ─── Map import ──────────────────────────────────────────
void Game::executeMapImport() {
    // The import name becomes a DIRECTORY name, so the same rule applies --
    // and a directory called CON or PRN is refused just as a file is.
    m_importName = odSafeFileName(m_importName);
    std::string destDir = uniqueDirName(m_dataDir + "custom_maps/", m_importName);
#ifdef _WIN32
    _mkdir(destDir.c_str());
#else
    mkdir(destDir.c_str(), 0755);
#endif

    std::string odmDest = destDir + "/map.odmap";
    std::ifstream src(m_importPath, std::ios::binary);
    std::ofstream dst(odmDest, std::ios::binary);
    if (src && dst) {
        dst << src.rdbuf();
        LoadLog() << "Imported map: " << m_importPath << " -> " << odmDest << std::endl;
    }
    src.close();
    dst.close();

    // Browser thumbnail, straight out of the archive.
    //
    // This used to write a Python script into the player's data directory and
    // run it through system(), which meant importing a map quietly required
    // python3 and Pillow on the machine — neither of which ships with the game,
    // so on most installs it produced nothing and the map appeared blank in the
    // browser. It also pasted unquoted paths into a shell command, so a folder
    // with a space in it was enough to break it.
    //
    // Every .odmap carries thumb.png already, drawn at thumbnail scale by
    // whichever tool built the map. Prefer that, and only fall back to
    // downsampling a full layer when an archive predates it.
    {
        auto entryBytes = [&](const char* name, std::vector<uint8_t>& out) {
            mz_zip_archive z{};
            if (!mz_zip_reader_init_file(&z, odmDest.c_str(), 0)) return false;
            int idx = mz_zip_reader_locate_file(&z, name, nullptr, 0);
            bool ok = false;
            if (idx >= 0) {
                size_t sz = 0;
                if (void* p = mz_zip_reader_extract_to_heap(&z, idx, &sz, 0)) {
                    out.assign((uint8_t*)p, (uint8_t*)p + sz);
                    mz_free(p);
                    ok = true;
                }
            }
            mz_zip_reader_end(&z);
            return ok;
        };

        const std::string thumbDest = destDir + "/map_thumb.png";
        std::vector<uint8_t> bytes;
        bool wrote = false;
        for (const char* name : {"thumb.png", "political.png", "provinces.png"}) {
            if (!entryBytes(name, bytes)) continue;
            Image img = LoadImageFromMemory(".png", bytes.data(), (int)bytes.size());
            if (!img.data) continue;
            // Nearest-neighbour: these are flat political colours, and
            // averaging across a border invents a country colour that is
            // neither neighbour.
            if (img.width != 160 || img.height != 80) ImageResizeNN(&img, 160, 80);
            wrote = ExportImage(img, thumbDest.c_str());
            UnloadImage(img);
            if (wrote) break;
        }
        if (!wrote)
            LoadLog() << "Imported map has no usable thumbnail image" << std::endl;
    }

    // Check for scripts/ in the .odmap archive and detect has_scripts
    bool hasScripts = false;
    {
        std::ifstream zf(odmDest, std::ios::binary | std::ios::ate);
        if (zf) {
            std::streamsize zsize = zf.tellg();
            zf.seekg(0, std::ios::beg);
            std::vector<uint8_t> zdata(zsize);
            if (zf.read(reinterpret_cast<char*>(zdata.data()), zsize)) {
                mz_zip_archive zip{};
                if (mz_zip_reader_init_mem(&zip, zdata.data(), zdata.size(), 0)) {
                    int numEntries = mz_zip_reader_get_num_files(&zip);
                    for (int zi = 0; zi < numEntries; ++zi) {
                        mz_zip_archive_file_stat fstat;
                        if (mz_zip_reader_file_stat(&zip, zi, &fstat)) {
                            std::string ename = fstat.m_filename;
                            if (ename.rfind("scripts/", 0) == 0 && ename.size() > 8) {
                                hasScripts = true;
                                break;
                            }
                        }
                    }
                    mz_zip_reader_end(&zip);
                }
            }
        }
    }

    // Write meta.json
    nlohmann::json mj;
    mj["name"] = m_importName;
    mj["description"] = "Imported from: " + m_importPath;
    mj["filename"] = "map.odmap";
    mj["hasScripts"] = hasScripts;
    std::ofstream mf(destDir + "/meta.json");
    if (mf) mf << mj.dump(2);
    mf.close();

    // Reload and switch to custom tab
    loadMapEntries();
    m_mapTabIndex = 1;
    m_mapIndex = 0;
    m_mapScroll = 0;
    m_showImportNameDialog = false;
    m_importPath.clear();
    m_importName.clear();
}

// ─── Greater Diplomacy translation layer ─────────────────
//
// Three dialogs, always in this order: a warning that says what is about to
// happen, a destination that says where, and a result that says what actually
// crossed. The player can leave at any of them and nothing has been written.
//
// The feature is invisible unless it is switched on in the Experimental tab
// AND the build has the library, so the checks are `m_config.gdtl &&
// Gdtl::available()` everywhere and never one or the other.

// A place to build a map before anyone has said where it should live. On the
// web this is the browser's in-memory filesystem, which is exactly right: the
// map is zipped out of it and handed to the browser as a download.
static std::string gdtlScratch(const std::string& dataDir) {
    return dataDir + "gdtl_work";
}

static void removeTree(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
}

void Game::gdtlTranslateTo(const std::string& destDir) {
    if (m_gdtlMapIndex < 0 || m_gdtlMapIndex >= (int)m_mapEntries.size()) return;
    auto& entry = m_mapEntries[m_gdtlMapIndex];
    const std::string source = entry.directory + entry.filename;

    // Never write over something that is already there. A player pointing at
    // their own installation is pointing at a folder full of maps they made.
    if (std::filesystem::exists(destDir)) {
        m_gdtlOk = false;
        m_gdtlMessage = "There is already something at " + destDir + " — nothing was written.";
        m_gdtlNotes.clear();
        m_gdtlStage = GdtlStage::Result;
        return;
    }

    Gdtl::Result r = Gdtl::toGd5(source, destDir);
    m_gdtlOk = r.ok;
    m_gdtlNotes = r.notes;
    m_gdtlNotesScroll = 0;
    m_gdtlMessage = r.ok ? ("Wrote " + destDir)
                         : ("Could not translate this world: " + r.error);
    if (!r.ok) removeTree(destDir);   // a half-written map is worse than none
    m_gdtlStage = GdtlStage::Result;
}

// The export for a platform that cannot ask where the map should go: the web,
// which hands the browser a download, and Android, which has neither a file
// chooser nor a copy of the other game to install into. Both get a zip,
// because a GD5 map is a folder and neither platform gives a player one to
// open. On Android it stays in the game's own storage and the result dialog
// says where -- the same bargain the timelapse export already makes.
void Game::gdtlDownloadInBrowser() {
    if (m_gdtlMapIndex < 0 || m_gdtlMapIndex >= (int)m_mapEntries.size()) return;
    auto& entry = m_mapEntries[m_gdtlMapIndex];

    const std::string work = gdtlScratch(m_dataDir);
    removeTree(work);
    const std::string mapDir = work + "/" + entry.name;

    Gdtl::Result r = Gdtl::toGd5(entry.directory + entry.filename, mapDir);
    m_gdtlNotes = r.notes;
    m_gdtlNotesScroll = 0;
    if (!r.ok) {
        m_gdtlOk = false;
        m_gdtlMessage = "Could not translate this world: " + r.error;
        removeTree(work);
        m_gdtlStage = GdtlStage::Result;
        return;
    }

    // A GD5 map is a folder and a download is one file, so it goes as a zip.
    const std::string zipPath = work + "/" + entry.name + ".zip";
    std::string zipError;
    if (!Gdtl::zipDirectory(mapDir, zipPath, zipError)) {
        m_gdtlOk = false;
        m_gdtlMessage = "Translated, but could not package it: " + zipError;
        removeTree(work);
        m_gdtlStage = GdtlStage::Result;
        return;
    }

    m_gdtlOk = true;
    if (Gdtl::offerBrowserDownload(zipPath, entry.name + ".zip")) {
        m_gdtlMessage = "Downloading " + entry.name +
                        ".zip - unzip it into Greater Diplomacy 5's base_maps folder.";
    } else {
        // Nothing to hand it to, so it is kept rather than left in the scratch
        // directory the next conversion deletes.
        const std::string keep = Gdtl::unattendedDestination(m_dataDir, entry.name) + ".zip";
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(keep).parent_path(), ec);
        std::filesystem::remove(keep, ec);
        std::filesystem::rename(zipPath, keep, ec);
        if (ec) std::filesystem::copy_file(zipPath, keep, ec);
        m_gdtlMessage = ec ? ("Translated, but could not save it: " + ec.message())
                           : ("Wrote " + keep + " - copy it to a computer and unzip it into "
                              "Greater Diplomacy 5's base_maps folder.");
        m_gdtlOk = !ec;
    }
    removeTree(work);
    m_gdtlStage = GdtlStage::Result;
}

// .odmap -> a Unciv map, written beside the game's own data.
//
// No destination stage. A GD5 map goes into another game's installation, which
// has to be found and confirmed; a Unciv map is a single file that its map
// editor opens from anywhere, so there is nothing to ask.
void Game::gdtlTranslateToUnciv() {
    if (m_gdtlMapIndex < 0 || m_gdtlMapIndex >= (int)m_mapEntries.size()) return;
    auto& entry = m_mapEntries[m_gdtlMapIndex];
    const std::string source = entry.directory + entry.filename;

    const std::string outDir = m_dataDir + "unciv";
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    const std::string dest = outDir + "/" + entry.name + ".json";

    if (std::filesystem::exists(dest)) {
        m_gdtlOk = false;
        m_gdtlMessage = "There is already a map at " + dest + " — nothing was written.";
        m_gdtlNotes.clear();
        m_gdtlStage = GdtlStage::Result;
        return;
    }

    Gdtl::Result r = Gdtl::toUnciv(source, dest);
    m_gdtlOk = r.ok;
    m_gdtlNotes = r.notes;
    m_gdtlNotesScroll = 0;
    m_gdtlMessage = r.ok ? ("Wrote " + dest)
                         : ("Could not translate this world: " + r.error);
    if (!r.ok) {
        std::error_code rmEc;
        std::filesystem::remove(dest, rmEc);   // a half-written map is worse than none
    }
    m_gdtlStage = GdtlStage::Result;
}

// A Unciv map -> .odmap, through the importer the player already knows.
void Game::gdtlImportFromUnciv() {
    const std::string file = NativeDialog::openFile("Select a Unciv map", "json");
    if (file.empty()) return;

    const std::string work = gdtlScratch(m_dataDir);
    removeTree(work);
    std::filesystem::create_directories(work);

    std::string name = file;
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) name = name.substr(0, dot);
    if (name.empty()) name = "Imported Map";

    const std::string odmap = work + "/" + name + ".odmap";
    // toOdmap, not a Unciv-specific reader: open-dragoman decides what the
    // source is by looking at it, so this is the same call the GD5 import makes.
    Gdtl::Result r = Gdtl::toOdmap(file, odmap);
    m_gdtlNotes = r.notes;
    m_gdtlNotesScroll = 0;
    if (!r.ok) {
        m_gdtlOk = false;
        m_gdtlMessage = "Could not read that as a Unciv map: " + r.error;
        m_gdtlMapIndex = -1;
        m_gdtlStage = GdtlStage::Result;
        return;
    }

    m_importPath = odmap;
    m_importName = name;
    m_showImportNameDialog = true;
}

void Game::gdtlImportFromGd5() {
    const std::string dir = NativeDialog::openFolder("Select a Greater Diplomacy 5 map folder");
    if (dir.empty()) return;

    const std::string work = gdtlScratch(m_dataDir);
    removeTree(work);
    std::filesystem::create_directories(work);

    // Name it after the folder it came from, which is what that game calls it.
    std::string name = dir;
    while (!name.empty() && (name.back() == '/' || name.back() == '\\')) name.pop_back();
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    if (name.empty()) name = "Imported Map";

    const std::string odmap = work + "/" + name + ".odmap";
    Gdtl::Result r = Gdtl::toOdmap(dir, odmap);
    m_gdtlNotes = r.notes;
    m_gdtlNotesScroll = 0;
    if (!r.ok) {
        m_gdtlOk = false;
        m_gdtlMessage = "Could not read that as a Greater Diplomacy 5 map: " + r.error;
        m_gdtlMapIndex = -1;
        m_gdtlStage = GdtlStage::Result;
        return;
    }

    // Hand it to the importer the player already knows: same name prompt, same
    // validation, same thumbnail. The converted file is an .odmap like any other.
    m_importPath = odmap;
    m_importName = name;
    m_showImportNameDialog = true;
}

void Game::drawGdtlDialogs() {
    if (m_gdtlStage == GdtlStage::None) return;
    const Vector2 mouse = GetMousePosition();
    const Color accent = hexToColor(m_config.accent());

    // One button, drawn and answered in the same place so the two cannot drift.
    const bool ledger = odTheme::chromeLedger();
    const auto button = [&](Rectangle r, const char* label, Color base, Color hot) {
        if (ledger) {   // the sheets' look; green is the way on, red the way out
            const MenuBtn kind = base.g > base.r + 20 && base.g > base.b ? MenuBtn::Primary
                               : base.r > base.g + 15 ? MenuBtn::Danger : MenuBtn::Plain;
            return menuButton(r, label, kind) && clickReleasedHere();
        }
        const bool hov = CheckCollisionPointRec(mouse, r);
        DrawRectangleRounded(r, 0.2f, 8, hov ? hot : base);
        odText::fitAudit(label, (int)r.width - 10, 20, "browser dialog button");
        int bfs = 20;
        const std::string bfit = odText::fitToWidth(label, (int)r.width - 10, bfs, 14);
        DrawText(bfit.c_str(), (int)(r.x + (r.width - MeasureText(bfit.c_str(), bfs)) / 2),
                 (int)(r.y + 9), bfs, WHITE);
        return hov && clickReleasedHere();
    };
    const auto close = [&]() {
        m_gdtlStage = GdtlStage::None;
        m_gdtlMapIndex = -1;
        m_gdtlNotes.clear();
    };

    if (!ledger) DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 190});

    // ── 1. The warning ──
    if (m_gdtlStage == GdtlStage::Warning) {
        const int w = 640, h = 380;
        const int x = (m_screenW - w) / 2, y = (m_screenH - h) / 2;
        const char* title = "Experimental: translate to Greater Diplomacy 5";
        if (ledger) menuDialog({(float)x, (float)y, (float)w, (float)h}, T(title), odSheet::kWarn);
        else {
        DrawRectangle(x, y, w, h, {20, 20, 30, 245});
        DrawRectangleLines(x, y, w, h, Color{200, 160, 60, 220});
        odText::fitAudit(title, w - 16, 24, "panel title");
        int tfs = 24;
        const std::string tfit = odText::fitToWidth(title, w - 16, tfs, 16);
        DrawText(tfit.c_str(), x + (w - MeasureText(tfit.c_str(), tfs)) / 2, y + 20, tfs,
                 Color{240, 200, 90, 255});
        }

        // Said plainly, because a player agreeing to this should know what they
        // are agreeing to: it is lossy, it is not this game's format, and the
        // result is only as good as the two games' overlap.
        const char* lines[] = {
            "This converts the world into a map for a different game.",
            "",
            "The two games do not store the same things. Fortifications, ports and",
            "several research nodes have no counterpart and are left behind; ocean",
            "provinces are invented because Greater Diplomacy 5 needs them and this",
            "game does not draw any. What could not cross is listed afterwards.",
            "",
            "Anything without a home in the other game is carried in a sidecar file",
            "beside the map, so translating back returns it. Neither game reads the",
            "other's extra files, so the map still loads normally in both.",
            "",
            "Nothing already on disk is overwritten, and nothing is sent anywhere.",
        };
        int ty = y + 62;
        for (const char* line : lines) {
            DrawText(line, x + 28, ty, 15, Color{190, 195, 205, 255});
            ty += 20;
        }

        const std::string ver = "open-dragoman " + Gdtl::version();
        DrawText(ver.c_str(), x + 28, y + h - 68, 13, Color{110, 115, 130, 255});

        if (button({(float)(x + w - 340), (float)(y + h - 56), 150, 38}, "Cancel",
                   Color{60, 60, 80, 255}, Color{85, 85, 110, 255})) {
            Audio::get().playSfx("click_light");
            close();
            return;
        }
        if (button({(float)(x + w - 176), (float)(y + h - 56), 150, 38}, "Continue",
                   Color{40, 90, 60, 255}, Color{55, 125, 80, 255})) {
            Audio::get().playSfx("click_light");
            // A platform with no file chooser has exactly one destination, so
            // it is not offered a dialog listing three.
            if (Gdtl::canChooseLocation()) m_gdtlStage = GdtlStage::Destination;
            else gdtlDownloadInBrowser();
            return;
        }
        if (IsKeyPressed(KEY_ESCAPE)) close();
        return;
    }

    // ── 2. Where it goes (desktop only) ──
    if (m_gdtlStage == GdtlStage::Destination) {
        const std::string mapName = (m_gdtlMapIndex >= 0 && m_gdtlMapIndex < (int)m_mapEntries.size())
            ? m_mapEntries[m_gdtlMapIndex].name : std::string("Map");
        const bool haveInstall = !m_config.gd5Path.empty() && Gdtl::looksLikeGd5(m_config.gd5Path);

        const int w = 660;
        const int h = 300 + (int)std::min<size_t>(m_gdtlFound.size(), 4) * 30;
        const int x = (m_screenW - w) / 2, y = (m_screenH - h) / 2;
        const char* title = "Where should the translated map go?";
        if (ledger) menuDialog({(float)x, (float)y, (float)w, (float)h}, T(title));
        else {
        DrawRectangle(x, y, w, h, {20, 20, 30, 245});
        DrawRectangleLines(x, y, w, h, ColorAlpha(accent, 0.7f));
        odText::fitAudit(title, w - 16, 24, "panel title");
        int tfs = 24;
        const std::string tfit = odText::fitToWidth(title, w - 16, tfs, 16);
        DrawText(tfit.c_str(), x + (w - MeasureText(tfit.c_str(), tfs)) / 2, y + 18, tfs, accent);
        }

        int ty = y + 60;

        // (a) Straight into the other game, if we know where it is.
        if (haveInstall) {
            DrawText(T("Greater Diplomacy 5 is at:"), x + 28, ty, 15, Color{150, 170, 190, 255});
            ty += 20;
            DrawText(m_config.gd5Path.c_str(), x + 28, ty, 14, Color{200, 205, 215, 255});
            ty += 26;
            if (button({(float)(x + 28), (float)ty, 300, 38}, "Install into that copy",
                       Color{40, 90, 60, 255}, Color{55, 125, 80, 255})) {
                Audio::get().playSfx("click_light");
                gdtlTranslateTo(Gdtl::mapDestination(m_config.gd5Path, mapName));
                return;
            }
            if (button({(float)(x + 340), (float)ty, 200, 38}, "Forget that path",
                       Color{70, 50, 50, 255}, Color{100, 65, 65, 255})) {
                Audio::get().playSfx("click_light");
                m_config.gd5Path.clear();
                m_config.save(m_configPath);
                return;
            }
            ty += 54;
        }

        // A desktop with no chooser installed. Without this the buttons below
        // are live, return "" the moment they are pressed, and are
        // indistinguishable from a player changing their mind.
        if (!NativeDialog::helperInstalled()) {
            DrawText(T("No file chooser found. Install zenity or kdialog to pick a folder."),
                     x + 28, ty, 14, Color{220, 150, 100, 255});
            ty += 24;
        }

        // (b) Anywhere the player likes.
        if (button({(float)(x + 28), (float)ty, 300, 38}, "Save to a folder...",
                   Color{40, 70, 110, 255}, Color{55, 95, 145, 255})) {
            Audio::get().playSfx("click_light");
            const std::string dir = NativeDialog::openFolder("Where should the map be written?");
            if (!dir.empty()) {
                std::string base = dir;
                while (!base.empty() && (base.back() == '/' || base.back() == '\\')) base.pop_back();
                gdtlTranslateTo(base + "/" + mapName);
            }
            return;
        }
        ty += 50;

        // (c) Look for the game -- only ever because this button was pressed.
        if (!haveInstall) {
            if (button({(float)(x + 28), (float)ty, 300, 38}, "Search for the game",
                       Color{50, 55, 85, 255}, Color{70, 78, 115, 255})) {
                Audio::get().playSfx("click_light");
                m_gdtlFound = Gdtl::findGd5Installations();
                m_gdtlSearched = true;
                return;
            }
            if (button({(float)(x + 340), (float)ty, 260, 38}, "Point at it myself...",
                       Color{50, 55, 85, 255}, Color{70, 78, 115, 255})) {
                Audio::get().playSfx("click_light");
                const std::string dir =
                    NativeDialog::openFolder("Select the Greater Diplomacy 5 folder");
                if (!dir.empty()) {
                    if (Gdtl::looksLikeGd5(dir)) {
                        m_config.gd5Path = dir;
                        m_config.save(m_configPath);
                    } else {
                        m_gdtlFound.clear();
                        m_gdtlSearched = true;
                    }
                }
                return;
            }
            ty += 46;

            // What a search would look at, before it looks. A player is
            // entitled to know that before pressing the button, not after.
            if (!m_gdtlSearched) {
                const auto roots = Gdtl::searchLocations();
                std::string where = "Searches " + std::to_string(roots.size()) +
                                    " usual install folders, one level deep. Nothing else is read.";
                DrawText(where.c_str(), x + 28, ty, 13, Color{120, 125, 140, 255});
                ty += 22;
            } else if (m_gdtlFound.empty()) {
                DrawText(T("Nothing found in the usual places - point at it yourself, or just save to a folder."),
                         x + 28, ty, 13, Color{190, 150, 100, 255});
                ty += 22;
            } else {
                DrawText(T("Found:"), x + 28, ty, 14, Color{150, 170, 190, 255});
                ty += 20;
                for (size_t i = 0; i < m_gdtlFound.size() && i < 4; ++i) {
                    const Rectangle row = {(float)(x + 28), (float)ty, (float)(w - 56), 26};
                    const bool hov = CheckCollisionPointRec(mouse, row);
                    if (hov) DrawRectangleRec(row, ledger ? Color{40, 49, 62, 255} : Color{40, 60, 90, 200});
                    if (hov && ledger) DrawRectangleLinesEx(row, 1, accent);
                    DrawText(m_gdtlFound[i].c_str(), x + 34, ty + 5, 14,
                             hov ? WHITE : Color{190, 195, 205, 255});
                    if (hov && clickReleasedHere()) {
                        Audio::get().playSfx("click_light");
                        m_config.gd5Path = m_gdtlFound[i];
                        m_config.save(m_configPath);
                        return;
                    }
                    ty += 28;
                }
            }
        }

        if (button({(float)(x + w - 176), (float)(y + h - 56), 150, 38}, "Cancel",
                   Color{60, 60, 80, 255}, Color{85, 85, 110, 255})) {
            Audio::get().playSfx("click_light");
            close();
            return;
        }
        if (IsKeyPressed(KEY_ESCAPE)) close();
        return;
    }

    // ── 3. What happened ──
    if (m_gdtlStage == GdtlStage::Result) {
        const int w = 700, h = 460;
        const int x = (m_screenW - w) / 2, y = (m_screenH - h) / 2;
        const char* title = m_gdtlOk ? "Translated" : "Not translated";
        if (ledger) menuDialog({(float)x, (float)y, (float)w, (float)h}, T(title),
                               m_gdtlOk ? accent : Color{226, 92, 92, 255});
        else {
        DrawRectangle(x, y, w, h, {20, 20, 30, 245});
        DrawRectangleLines(x, y, w, h,
                           m_gdtlOk ? Color{80, 160, 100, 220} : Color{180, 80, 80, 220});
        odText::fitAudit(title, w - 16, 24, "panel title");
        int gfs = 24;
        const std::string gfit = odText::fitToWidth(title, w - 16, gfs, 16);
        DrawText(gfit.c_str(), x + (w - MeasureText(gfit.c_str(), gfs)) / 2, y + 18, gfs,
                 m_gdtlOk ? Color{120, 220, 150, 255} : Color{240, 130, 130, 255});
        }

        // The path can be long; wrap rather than run off the dialog.
        int ty = y + 58;
        const int perLine = (w - 56) / 8;
        for (size_t i = 0; i < m_gdtlMessage.size(); i += perLine) {
            DrawText(m_gdtlMessage.substr(i, perLine).c_str(), x + 28, ty, 15,
                     Color{200, 205, 215, 255});
            ty += 20;
        }

        ty += 12;
        if (m_gdtlNotes.empty()) {
            if (m_gdtlOk) DrawText(T("Nothing was lost that the library could name."), x + 28, ty, 14,
                                   Color{130, 175, 145, 255});
        } else {
            const std::string head =
                std::to_string(m_gdtlNotes.size()) + " note(s) - what did not cross cleanly:";
            DrawText(head.c_str(), x + 28, ty, 15, Color{220, 190, 110, 255});
            ty += 24;

            const int listBottom = y + h - 70;
            const int rowH = 19;
            const int rows = std::max(1, (listBottom - ty) / rowH);
            const int maxScroll = std::max(0, (int)m_gdtlNotes.size() - rows);
            m_gdtlNotesScroll = std::clamp(m_gdtlNotesScroll, 0, maxScroll);
            const float wheel = odMouseWheel();
            if (wheel != 0.0f)
                m_gdtlNotesScroll = std::clamp(m_gdtlNotesScroll - (int)wheel, 0, maxScroll);

            for (int i = 0; i < rows && m_gdtlNotesScroll + i < (int)m_gdtlNotes.size(); ++i) {
                std::string line = m_gdtlNotes[m_gdtlNotesScroll + i];
                const size_t fit = (size_t)((w - 70) / 7);
                if (line.size() > fit) line = line.substr(0, fit - 3) + "...";
                DrawText(("- " + line).c_str(), x + 28, ty, 13, Color{175, 180, 195, 255});
                ty += rowH;
            }
            if (maxScroll > 0) {
                const std::string more = "scroll for " + std::to_string(maxScroll) + " more";
                DrawText(more.c_str(), x + w - 28 - MeasureText(more.c_str(), 12), y + h - 66, 12,
                         Color{120, 125, 140, 255});
            }
        }

        if (button({(float)(x + w - 176), (float)(y + h - 56), 150, 38}, "Close",
                   Color{60, 60, 80, 255}, Color{85, 85, 110, 255})) {
            Audio::get().playSfx("click_light");
            close();
            return;
        }
        if (IsKeyPressed(KEY_ESCAPE)) close();
        return;
    }
}

// ─── Map browser ─────────────────────────────────────────
void Game::drawMapBrowser() {
    // The theme's "map_browser" screen if it has one (Classic: the game's own drawing,
    // below, over the whole window); else exactly that, directly.
    if (drawThemedScreen("map_browser")) return;
    drawMenuBackground();
    drawMapBrowserBody();
}

void Game::drawMapBrowserBody() {
    // New Age: the heading, the tabs and the three dialogs drawn in
    // Game_SheetMenus.cpp, with the rectangles updateMapBrowser tests.
    const bool ledger = odTheme::chromeLedger();
    int centerX = m_screenW / 2;
    Vector2 mouse = getMouse();
    if (ledger) {
        if (drawMapBrowserSheet()) return;
    } else {

        DrawRectangleGradientV(0, 0, m_screenW, 130, {0, 0, 0, 200}, {0, 0, 0, 0});

        // Title
        const char* title = "New World";
        int titleSize = 40;
        int titleW = MeasureText(title, titleSize);
        DrawText(title, centerX - titleW / 2, 30, titleSize, hexToColor(m_config.accent()));

        // Tab bar
        const char* tabs[] = {"Standard Worlds", "Custom Worlds"};
        int tabCount = 2;
        int tabW = 200;
        int tabH = 36;
        int tabY = 80;
        int totalTabW = tabCount * tabW;
        int tabStartX = centerX - totalTabW / 2;

        for (int t = 0; t < tabCount; ++t) {
            Rectangle tabRect = {(float)(tabStartX + t * tabW), (float)tabY, (float)tabW, (float)tabH};
            bool active = (t == m_mapTabIndex);
            bool hover = CheckCollisionPointRec(mouse, tabRect);
            Color bg = active ? Color{60, 70, 100, 255} : (hover ? Color{40, 45, 60, 255} : Color{20, 22, 35, 255});
            DrawRectangleRounded(tabRect, 0.1f, 6, bg);
            int tw = MeasureText(tabs[t], 18);
            DrawText(tabs[t], (int)(tabRect.x + (tabW - tw) / 2), tabY + 8, 18, active ? hexToColor(m_config.accent()) : LIGHTGRAY);
        }

        // Name input dialog for new world
        if (m_showNewWorldDialog) {
            DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
            int dlgW = 520, dlgH = 220;
            int dlgX = (m_screenW - dlgW) / 2;
            int dlgY = (m_screenH - dlgH) / 2;
            DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

            const char* title2 = "Name Your World";
            int titleW2 = MeasureText(title2, 28);
            DrawText(title2, centerX - titleW2 / 2, dlgY + 20, 28, hexToColor(m_config.accent()));

            DrawText(T("Enter a name for your world:"), dlgX + 30, dlgY + 65, 16, LIGHTGRAY);

            // Text input box
            int inputX = dlgX + 30, inputY = dlgY + 90;
            int inputW = dlgW - 60, inputH = 36;
            DrawRectangleRounded({(float)inputX, (float)inputY, (float)inputW, (float)inputH}, 0.1f, 6, {40, 42, 55, 255});
            DrawRectangleRoundedLines({(float)inputX, (float)inputY, (float)inputW, (float)inputH}, 0.1f, 6, {100, 100, 120, 200});

            DrawText(m_newWorldName.c_str(), inputX + 8, inputY + 8, 20, WHITE);

            // Blinking cursor
            if ((int)(GetTime() * 2) % 2 == 0) {
                int cursorX = inputX + 8 + MeasureText(m_newWorldName.c_str(), 20);
                DrawRectangle(cursorX, inputY + 8, 2, 20, {200, 200, 210, 255});
            }

            // Confirm / Cancel buttons
            int btnW = 120, btnH = 40;
            int btnY = dlgY + dlgH - 58;
            bool canConfirm = !m_newWorldName.empty();
            Rectangle confBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
            bool confHov = CheckCollisionPointRec(mouse, confBtn) && canConfirm;
            DrawRectangleRounded(confBtn, 0.2f, 8, confHov ? Color{50, 120, 80, 255} : (canConfirm ? Color{40, 80, 60, 255} : Color{30, 40, 35, 200}));
            DrawText(T("Start"), (int)(confBtn.x + (btnW - MeasureText(T("Start"), 20)) / 2), (int)(confBtn.y + 10), 20, canConfirm ? WHITE : Color{100, 100, 100, 200});

            Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
            bool canHov = CheckCollisionPointRec(mouse, canBtn);
            DrawRectangleRounded(canBtn, 0.2f, 8, canHov ? Color{80, 80, 90, 255} : Color{50, 50, 60, 255});
            DrawText(T("Cancel"), (int)(canBtn.x + (btnW - MeasureText(T("Cancel"), 20)) / 2), (int)(canBtn.y + 10), 20, WHITE);

            // Warning about duplicate save name
            std::string checkPath = m_dataDir + "saves/" + m_newWorldName + ".odsv";
            struct stat chkStat;
            if (stat(checkPath.c_str(), &chkStat) == 0) {
                std::string warn = T("A save with this name exists - will add (1), (2), etc.");
                DrawText(warn.c_str(), dlgX + 30, dlgY + dlgH - 102, 12, hexToColor(m_config.accent()));
            }
            // Said here, at the last moment it can still be changed, because after
            // Start it cannot: fog is fixed for the life of the world.
            if (m_newWorldDialogFog)
                DrawText(T("Fog of war: on - fixed for the life of this world"),
                         dlgX + 30, dlgY + dlgH - 84, 14, Color{150, 190, 230, 255});

            return;
        }

        // Name input dialog
        if (m_showImportNameDialog) {
            DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
            int dlgW = 520, dlgH = 220;
            int dlgX = (m_screenW - dlgW) / 2;
            int dlgY = (m_screenH - dlgH) / 2;
            DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

            const char* title2 = "Name Your World";
            int titleW2 = MeasureText(title2, 28);
            DrawText(title2, centerX - titleW2 / 2, dlgY + 20, 28, hexToColor(m_config.accent()));

            DrawText(T("Enter a name for this map:"), dlgX + 30, dlgY + 65, 16, LIGHTGRAY);

            // Text input box
            int inputX = dlgX + 30, inputY = dlgY + 90;
            int inputW = dlgW - 60, inputH = 36;
            DrawRectangleRounded({(float)inputX, (float)inputY, (float)inputW, (float)inputH}, 0.1f, 6, {40, 42, 55, 255});
            DrawRectangleRoundedLines({(float)inputX, (float)inputY, (float)inputW, (float)inputH}, 0.1f, 6, {100, 100, 120, 200});

            std::string display = m_importName;
            if (display.empty() && !IsKeyPressed(KEY_ENTER)) display = " ";
            DrawText(m_importName.c_str(), inputX + 8, inputY + 8, 20, WHITE);

            // Blinking cursor
            if ((int)(GetTime() * 2) % 2 == 0) {
                int cursorX = inputX + 8 + MeasureText(m_importName.c_str(), 20);
                DrawRectangle(cursorX, inputY + 8, 2, 20, {200, 200, 210, 255});
            }

            // Confirm / Cancel buttons
            int btnW = 120, btnH = 40;
            int btnY = dlgY + dlgH - 58;
            bool canConfirm = !m_importName.empty();
            Rectangle confBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
            bool confHov = CheckCollisionPointRec(mouse, confBtn) && canConfirm;
            DrawRectangleRounded(confBtn, 0.2f, 8, confHov ? Color{50, 120, 80, 255} : (canConfirm ? Color{40, 80, 60, 255} : Color{30, 40, 35, 200}));
            DrawText(T("Create"), (int)(confBtn.x + (btnW - MeasureText(T("Create"), 20)) / 2), (int)(confBtn.y + 10), 20, canConfirm ? WHITE : Color{100, 100, 100, 200});

            Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
            bool canHov = CheckCollisionPointRec(mouse, canBtn);
            DrawRectangleRounded(canBtn, 0.2f, 8, canHov ? Color{80, 80, 90, 255} : Color{50, 50, 60, 255});
            DrawText(T("Cancel"), (int)(canBtn.x + (btnW - MeasureText(T("Cancel"), 20)) / 2), (int)(canBtn.y + 10), 20, WHITE);

            // Warning about duplicate path
            std::string checkPath = m_dataDir + "custom_maps/" + m_importName;
            struct stat chkStat;
            if (stat(checkPath.c_str(), &chkStat) == 0) {
                std::string warn = "Warning: \"" + m_importName + "\" already exists -- will create a unique folder";
                DrawText(warn.c_str(), dlgX + 30, dlgY + dlgH - 102, 12, hexToColor(m_config.accent()));
            }

            return;
        }

        // Delete confirmation overlay
        if (m_showMapDeleteConfirm) {
            DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
            int dlgW = 500, dlgH = 180;
            int dlgX = (m_screenW - dlgW) / 2;
            int dlgY = (m_screenH - dlgH) / 2;
            DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

            const char* msg = "Delete this custom map permanently?";
            int msgW = MeasureText(msg, 24);
            DrawText(msg, centerX - msgW / 2, dlgY + 30, 24, WHITE);

            if (m_mapDeleteIndex >= 0 && m_mapDeleteIndex < (int)m_mapEntries.size()) {
                std::string sub = m_mapEntries[m_mapDeleteIndex].name;
                int subW = MeasureText(sub.c_str(), 18);
                DrawText(sub.c_str(), centerX - subW / 2, dlgY + 65, 18, hexToColor(m_config.accent()));
            }

            int btnW = 120, btnH = 40;
            int btnY = dlgY + dlgH - 60;
            Rectangle delBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
            bool delHov = CheckCollisionPointRec(mouse, delBtn);
            DrawRectangleRounded(delBtn, 0.2f, 8, delHov ? Color{180, 40, 40, 255} : Color{120, 30, 30, 255});
            DrawText(T("Delete"), (int)(delBtn.x + (btnW - MeasureText(T("Delete"), 20)) / 2), (int)(delBtn.y + 10), 20, WHITE);
            odAccess::drawHoldProgress(&odAccess::kDeleteMap, delBtn);

            Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
            bool canHov = CheckCollisionPointRec(mouse, canBtn);
            DrawRectangleRounded(canBtn, 0.2f, 8, canHov ? Color{80, 80, 90, 255} : Color{50, 50, 60, 255});
            DrawText(T("Cancel"), (int)(canBtn.x + (btnW - MeasureText(T("Cancel"), 20)) / 2), (int)(canBtn.y + 10), 20, WHITE);
            return;
        }

    }

    // The translation dialogs sit in front of everything in this browser: they
    // are modal, and one of them is a warning that must not be clicked past.
    if (m_gdtlStage != GdtlStage::None) {
        drawGdtlDialogs();
        return;
    }

    // Map info popup
    if (m_showMapInfoPopup && m_mapInfoIndex >= 0 && m_mapInfoIndex < (int)m_mapEntries.size()) {
        auto& entry = m_mapEntries[m_mapInfoIndex];
        int dlgW = 600, dlgH = 400;
        int dlgX = (m_screenW - dlgW) / 2;
        int dlgY = (m_screenH - dlgH) / 2;
        // In the sheets' look the same box, rectangles and buttons, square.
        const Color infoKey = ledger ? odSheet::kDim : Color{160, 180, 200, 255};
        const Color infoText = ledger ? odSheet::kInk : LIGHTGRAY;
        if (ledger) menuDialog({(float)dlgX, (float)dlgY, (float)dlgW, (float)dlgH}, entry.name.c_str());
        else {
        DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 180});
        DrawRectangle(dlgX, dlgY, dlgW, dlgH, {20, 20, 30, 240});

        // Title
        int titleW = MeasureText(entry.name.c_str(), 28);
        DrawText(entry.name.c_str(), dlgX + (dlgW - titleW) / 2, dlgY + 20, 28, hexToColor(m_config.accent()));
        }

        // Thumbnail
        int thumbX = dlgX + 20;
        int thumbY = dlgY + 60;
        int thumbW = 240, thumbH = 120;
        Texture2D thumbTex = getThumbTextureFromODM(entry.directory + entry.filename);
        if (thumbTex.id == 0)
            thumbTex = getThumbTexture(entry.thumbPath);
        if (thumbTex.id > 0) {
            DrawTexturePro(thumbTex,
                {0, 0, (float)thumbTex.width, (float)thumbTex.height},
                {(float)thumbX, (float)thumbY, (float)thumbW, (float)thumbH},
                {0, 0}, 0, WHITE);
        } else {
            DrawRectangle(thumbX, thumbY, thumbW, thumbH, Color{40, 42, 55, 255});
            DrawText(T("no preview"), thumbX + 60, thumbY + 45, 14, Color{100, 100, 110, 200});
        }
        if (ledger) DrawRectangleLinesEx({(float)thumbX, (float)thumbY, (float)thumbW, (float)thumbH}, 1, odSheet::kEdge);

        // Description
        //
        // Clipped to the band above the details rather than allowed to run into
        // them: the details start at a fixed offset, so a description a line or
        // two longer than average used to be drawn straight through "Author:".
        int descX = thumbX + thumbW + 20;
        int descY = thumbY;
        int maxLineW = dlgX + dlgW - descX - 20;
        const int detailsTop = dlgY + 200;
        const int lineH = 22;
        std::string desc = entry.description.empty() ? T("(no description)") : entry.description;
        auto descLines = wrapText(desc, 16, maxLineW);
        const size_t roomFor = std::max(1, (detailsTop - descY) / lineH);
        for (size_t li = 0; li < descLines.size() && li < roomFor; ++li) {
            std::string line = descLines[li];
            // The last line that fits says so, rather than the description
            // simply appearing to end early.
            if (li + 1 == roomFor && descLines.size() > roomFor) {
                while (!line.empty() &&
                       MeasureText((line + "...").c_str(), 16) > maxLineW) {
                    size_t cut = line.size() - 1;
                    while (cut > 0 && (line[cut] & 0xC0) == 0x80) --cut;
                    line.erase(cut);
                }
                line += "...";
            }
            DrawText(line.c_str(), descX, descY, 16, infoText);
            descY += lineH;
        }

        // Details
        int detailY = detailsTop;
        std::string author = entry.author.empty() ? "(unknown)" : entry.author;
        std::string license = entry.license.empty() ? "(not specified)" : entry.license;
        std::string scripts = entry.hasScripts ? "Yes" : "No";

        if (ledger) {   // ruled facts, the value on the right, like every sheet
            const float fx = (float)descX, fw = (float)(dlgX + dlgW - 20 - descX);
            float fy = (float)detailY - 10;
            fy = odSheet::sheetFact(T("Author:"), author, fx, fy, fw);
            fy = odSheet::sheetFact(T("License:"), license, fx, fy, fw);
            fy = odSheet::sheetFact(T("Scripted Events:"), entry.hasScripts ? T("Yes") : T("No"), fx, fy, fw,
                                    entry.hasScripts ? hexToColor(m_config.accent()) : odSheet::kDim);
            detailY = (int)fy - 26 + 10;
        } else {
        DrawText(T("Author:"), descX, detailY, 16, Color{160, 180, 200, 255});
        DrawText(author.c_str(), descX + 100, detailY, 16, WHITE);
        detailY += 24;

        DrawText(T("License:"), descX, detailY, 16, Color{160, 180, 200, 255});
        DrawText(license.c_str(), descX + 100, detailY, 16, WHITE);
        detailY += 24;

        DrawText(T("Scripted Events:"), descX, detailY, 16, Color{160, 180, 200, 255});
        DrawText(scripts.c_str(), descX + 150, detailY, 16, entry.hasScripts ? Color{100, 255, 100, 255} : Color{200, 100, 100, 255});
        }

        // Fog of war (Experimental). A choice for the world this map is about
        // to become, not a property of the map: any map can be played fogged.
        if (m_config.fogOfWarWorlds) {
            detailY += 26;
            DrawText(T("Fog of War:"), descX, detailY, 16, infoKey);
            Rectangle fogBtn = {(float)(descX + 150), (float)(detailY - 3), 64.0f, 22.0f};
            const bool fogHov = CheckCollisionPointRec(mouse, fogBtn);
            const char* fl = entry.fogOfWar ? T("On") : T("Off");
            if (ledger) {
                const Color acc = hexToColor(m_config.accent());
                DrawRectangleRec(fogBtn, entry.fogOfWar ? acc : fogHov ? Color{40, 49, 62, 255} : odSheet::kBand);
                DrawRectangleLinesEx(fogBtn, 1, entry.fogOfWar || fogHov ? acc : odSheet::kEdge);
                DrawText(fl, (int)(fogBtn.x + (fogBtn.width - MeasureText(fl, 16)) / 2), (int)fogBtn.y + 3, 16,
                         entry.fogOfWar ? inkOn(acc) : odSheet::kInk);
            } else {
            const Color on  = fogHov ? Color{70, 140, 85, 255} : Color{50, 110, 65, 255};
            const Color off = fogHov ? Color{85, 85, 105, 255} : Color{60, 60, 80, 255};
            DrawRectangleRounded(fogBtn, 0.3f, 6, entry.fogOfWar ? on : off);
            DrawText(fl, (int)(fogBtn.x + (fogBtn.width - MeasureText(fl, 16)) / 2),
                     (int)fogBtn.y + 3, 16, WHITE);
            }
            if (fogHov && clickReleasedHere()) {
                entry.fogOfWar = !entry.fogOfWar;
                Audio::get().playSfx(entry.fogOfWar ? "toggle_on" : "toggle_off");
            }
            detailY += 24;
            DrawText(T("Chosen once, when the world is created."), descX, detailY, 14,
                     ledger ? odSheet::kDim : Color{130, 130, 150, 255});
        }

        // ── ATROCITIES ──
        // Whether mass killing can be ordered in this world, by players and
        // the AI alike. Off unless chosen; historical events on scenario maps
        // happen either way (Game_Population.cpp). The "?" says what the
        // setting means, in the same words as everywhere else.
        {
            detailY += 26;
            DrawText(T("Atrocities:"), descX, detailY, 16, infoKey);
            Rectangle aBtn = {(float)(descX + 150), (float)(detailY - 3), 64.0f, 22.0f};
            const bool aHov = CheckCollisionPointRec(mouse, aBtn);
            const char* al = entry.atrocities ? T("On") : T("Off");
            if (ledger) {
                const Color acc = hexToColor(m_config.accent());
                DrawRectangleRec(aBtn, entry.atrocities ? acc : aHov ? Color{40, 49, 62, 255} : odSheet::kBand);
                DrawRectangleLinesEx(aBtn, 1, entry.atrocities || aHov ? acc : odSheet::kEdge);
                DrawText(al, (int)(aBtn.x + (aBtn.width - MeasureText(al, 16)) / 2), (int)aBtn.y + 3, 16,
                         entry.atrocities ? inkOn(acc) : odSheet::kInk);
            } else {
                const Color on  = aHov ? Color{140, 85, 70, 255} : Color{110, 60, 50, 255};
                const Color off = aHov ? Color{85, 85, 105, 255} : Color{60, 60, 80, 255};
                DrawRectangleRounded(aBtn, 0.3f, 6, entry.atrocities ? on : off);
                DrawText(al, (int)(aBtn.x + (aBtn.width - MeasureText(al, 16)) / 2), (int)aBtn.y + 3, 16, WHITE);
            }
            drawPopHelp(aBtn.x + aBtn.width + 10, aBtn.y + 1, 20);
            if (aHov && clickReleasedHere()) {
                entry.atrocities = !entry.atrocities;
                Audio::get().playSfx(entry.atrocities ? "toggle_on" : "toggle_off");
            }
            detailY += 24;
            DrawText(T("Whether mass killing can be ordered. Chosen once, when the world is created."), descX, detailY, 14,
                     ledger ? odSheet::kDim : Color{130, 130, 150, 255});
        }

        // View License button (if license is specified)
        bool showLicenseBtn = !entry.license.empty() && entry.license != "(not specified)";
        int licenseBtnY = dlgY + dlgH - 50;
        int licenseBtnX = dlgX + 20;
        int licenseBtnW = 140, licenseBtnH = 35;
        if (showLicenseBtn) {
            Rectangle licenseBtn = {(float)licenseBtnX, (float)licenseBtnY, (float)licenseBtnW, (float)licenseBtnH};
            bool licenseHov = CheckCollisionPointRec(mouse, licenseBtn);
            if (ledger) menuButton(licenseBtn, T("View License"));
            else {
            DrawRectangleRounded(licenseBtn, 0.2f, 8, licenseHov ? Color{40, 80, 120, 255} : Color{30, 60, 100, 255});
            DrawText(T("View License"), licenseBtnX + (licenseBtnW - MeasureText(T("View License"), 20)) / 2, licenseBtnY + 8, 20, WHITE);
            }
            if (licenseHov && clickReleasedHere()) {
                m_showLicensePopup = true;
                m_licenseEntryIndex = m_mapInfoIndex;
                m_licenseScroll = 0;
                m_showMapInfoPopup = false;
                m_mapInfoIndex = -1;
            }
        }

        // Translate button (Experimental: GDTL)
        //
        // Only when the player has turned the option on and the build has the
        // library. Sits beside View License, and moves right when both are
        // there. Pressing it does not translate anything -- it opens the
        // warning, which is the only door to the conversion.
        if (m_config.gdtl && Gdtl::available()) {
            const int transW = 160;
            const int transX = licenseBtnX + (showLicenseBtn ? licenseBtnW + 12 : 0);
            Rectangle transBtn = {(float)transX, (float)licenseBtnY, (float)transW, (float)licenseBtnH};
            const bool transHov = CheckCollisionPointRec(mouse, transBtn);
            if (ledger) menuButton(transBtn, T("Translate"), MenuBtn::Warn);
            else {
            DrawRectangleRounded(transBtn, 0.2f, 8,
                                 transHov ? Color{120, 90, 40, 255} : Color{85, 65, 30, 255});
            DrawText(T("Translate"), transX + (transW - MeasureText(T("Translate"), 20)) / 2,
                     licenseBtnY + 8, 20, Color{245, 220, 160, 255});
            }
            if (transHov && clickReleasedHere()) {
                Audio::get().playSfx("click_light");
                m_gdtlMapIndex = m_mapInfoIndex;
                m_gdtlStage = GdtlStage::Warning;
                m_gdtlNotes.clear();
                m_gdtlMessage.clear();
                m_showMapInfoPopup = false;
                m_mapInfoIndex = -1;
                return;
            }

            // And the same for Unciv, which skips the destination stage -- see
            // gdtlTranslateToUnciv. It writes immediately, so unlike Translate
            // this button IS the conversion and says so.
            const int uncivW = 150;
            const int uncivX = transX + transW + 12;
            Rectangle uncivBtn = {(float)uncivX, (float)licenseBtnY, (float)uncivW, (float)licenseBtnH};
            const bool uncivHov = CheckCollisionPointRec(mouse, uncivBtn);
            if (ledger) menuButton(uncivBtn, T("To Unciv"), MenuBtn::Warn);
            else {
            DrawRectangleRounded(uncivBtn, 0.2f, 8,
                                 uncivHov ? Color{120, 90, 40, 255} : Color{85, 65, 30, 255});
            DrawText(T("To Unciv"), uncivX + (uncivW - MeasureText(T("To Unciv"), 20)) / 2,
                     licenseBtnY + 8, 20, Color{245, 220, 160, 255});
            }
            if (uncivHov && clickReleasedHere()) {
                Audio::get().playSfx("click_light");
                m_gdtlMapIndex = m_mapInfoIndex;
                m_gdtlNotes.clear();
                m_gdtlMessage.clear();
                m_showMapInfoPopup = false;
                m_mapInfoIndex = -1;
                gdtlTranslateToUnciv();
                return;
            }
        }

        // Close button
        int btnW = 100, btnH = 35;
        Rectangle closeBtn = {(float)(dlgX + dlgW - btnW - 20), (float)(dlgY + dlgH - btnH - 15), (float)btnW, (float)btnH};
        bool closeHov = CheckCollisionPointRec(mouse, closeBtn);
        if (ledger) menuButton(closeBtn, T("Close"));
        else {
        DrawRectangleRounded(closeBtn, 0.2f, 8, closeHov ? Color{80, 80, 100, 255} : Color{60, 60, 80, 255});
        DrawText(T("Close"), (int)(closeBtn.x + (btnW - MeasureText(T("Close"), 20)) / 2), (int)(closeBtn.y + 8), 20, WHITE);
        }

        if (closeHov && clickReleasedHere()) {
            m_showMapInfoPopup = false;
            m_mapInfoIndex = -1;
        }

        // ESC to close
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showMapInfoPopup = false;
            m_mapInfoIndex = -1;
        }

        drawPopHelpTip();   // the Atrocities "?", over everything in the popup
        return;
    }

    // License popup — scrollable separate viewer with Close/X
    if (m_showLicensePopup && m_licenseEntryIndex >= 0 && m_licenseEntryIndex < (int)m_mapEntries.size()) {
        auto& entry = m_mapEntries[m_licenseEntryIndex];
        int dlgW = 700, dlgH = 550;
        int dlgX = (m_screenW - dlgW) / 2;
        int dlgY = (m_screenH - dlgH) / 2;
        std::string licenseTitle = entry.license.empty() ? "License" : entry.license + " License";
        if (ledger) menuDialog({(float)dlgX, (float)dlgY, (float)dlgW, (float)dlgH}, licenseTitle.c_str());
        else {
        DrawRectangle(0, 0, m_screenW, m_screenH, {0, 0, 0, 200});
        DrawRectangleRounded({(float)dlgX, (float)dlgY, (float)dlgW, (float)dlgH}, 0.04f, 8, {18, 18, 30, 250});
        DrawRectangleRoundedLines({(float)dlgX, (float)dlgY, (float)dlgW, (float)dlgH}, 0.04f, 8, {60, 70, 100, 200});

        // Title
        int titleW = MeasureText(licenseTitle.c_str(), 28);
        DrawText(licenseTitle.c_str(), dlgX + (dlgW - titleW) / 2, dlgY + 20, 28, hexToColor(m_config.accent()));
        }

        // Load license text from m_odmJsonData first, then from .odmap archive
        std::string licenseText;
        if (!m_cachedLicenseText.empty()) {
            licenseText = m_cachedLicenseText;
        } else {
            std::string licEntry = "licenses/" + entry.license + ".txt";
            auto odmIt = m_odmJsonData.find(licEntry);
            if (odmIt != m_odmJsonData.end()) {
                licenseText = odmIt->second;
            } else {
                std::string odmPath = entry.directory + entry.filename;
                unsigned char* zipData = nullptr;
                int zipSize = 0;
                zipData = LoadFileData(odmPath.c_str(), &zipSize);
                if (zipData && zipSize > 0) {
                    mz_zip_archive zip{};
                    if (mz_zip_reader_init_mem(&zip, zipData, zipSize, 0)) {
                        int idx = mz_zip_reader_locate_file(&zip, licEntry.c_str(), nullptr, 0);
                        if (idx >= 0) {
                            size_t sz = 0;
                            char* txt = (char*)mz_zip_reader_extract_to_heap(&zip, idx, &sz, 0);
                            if (txt && sz > 0) {
                                licenseText.assign(txt, sz);
                                mz_free(txt);
                            }
                        }
                        mz_zip_reader_end(&zip);
                    }
                    RL_FREE(zipData);
                }
            }
            if (licenseText.empty()) {
                licenseText = T("(License text not found inside the .odmap archive. The license file should be included under licenses/.)");
            }
            m_cachedLicenseText = licenseText;
        }

        // Scrollable text area
        int textAreaX = dlgX + 30;
        int textAreaY = dlgY + 65;
        int textAreaW = dlgW - 100;
        int textAreaH = dlgH - 120;
        int fontSize = 14;
        int lineH = fontSize + 4;
        int charsPerLine = std::max(40, textAreaW / (fontSize * 2 / 3));

        // In the sheets' look the text is reflowed: a licence file is wrapped
        // at its own width, and cutting those lines again at a narrower one
        // left every other line a single word. A line break inside a paragraph
        // becomes a space; a blank line, or one that starts indented (a list
        // item, a clause number), still starts a new line. Then it is wrapped
        // by measured width, once per licence.
        static std::string reflowFor;
        static std::vector<std::string> reflowed;
        if (ledger && reflowFor != licenseText) {
            reflowFor = licenseText;
            reflowed.clear();
            std::string para;
            auto flush = [&] {
                for (auto& l : wrapText(para, fontSize, textAreaW)) reflowed.push_back(l);
                para.clear();
            };
            size_t p0 = 0;
            while (p0 <= licenseText.size()) {
                size_t nl = licenseText.find('\n', p0);
                if (nl == std::string::npos) nl = licenseText.size();
                std::string line = licenseText.substr(p0, nl - p0);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const size_t lead = line.find_first_not_of(" \t");
                const bool blank = lead == std::string::npos;
                // A list item: "a.", "12.", "(iv)", "-", "*". A wrapped line
                // that happens to be indented is just more of the paragraph.
                bool item = false;
                if (!blank) {
                    const std::string t = line.substr(lead);
                    size_t k = t[0] == '(' ? 1 : 0, n = 0;
                    while (k + n < t.size() && n < 4 && std::isalnum((unsigned char)t[k + n])) ++n;
                    item = (t[0] == '-' || t[0] == '*') && t.size() > 1 && t[1] == ' ';
                    if (n > 0 && k + n < t.size() && (t[k + n] == '.' || t[k + n] == ')') &&
                        k + n + 1 < t.size() && t[k + n + 1] == ' ') item = true;
                }
                if (blank) {
                    if (!para.empty()) flush();
                    if (!reflowed.empty() && !reflowed.back().empty()) reflowed.push_back("");
                } else if (item && !para.empty()) { flush(); para = line.substr(lead); }
                else para += (para.empty() ? "" : " ") + line.substr(lead);
                p0 = nl + 1;
            }
            if (!para.empty()) flush();
            while (!reflowed.empty() && reflowed.back().empty()) reflowed.pop_back();
        }

        // Compute total lines (word-wrapped)
        int totalLines = 0;
        size_t tp = 0;
        while (tp < licenseText.size()) {
            size_t remaining = licenseText.size() - tp;
            size_t lineLen = std::min(remaining, (size_t)charsPerLine);
            size_t nl = licenseText.find('\n', tp);
            if (nl != std::string::npos && nl - tp < lineLen) {
                tp = nl + 1;
            } else {
                size_t end = tp + lineLen;
                size_t space = licenseText.rfind(' ', end);
                if (space != std::string::npos && space > tp)
                    tp = space + 1;
                else
                    tp = end;
            }
            totalLines++;
        }

        if (ledger) totalLines = (int)reflowed.size();
        int maxScroll = std::max(0, totalLines - textAreaH / lineH);
        m_licenseScroll = std::clamp(m_licenseScroll, 0, maxScroll);

        // Scroll wheel
        if (CheckCollisionPointRec(mouse, {(float)textAreaX, (float)textAreaY, (float)textAreaW, (float)textAreaH})) {
            float wheel = odScrollWheel({(float)textAreaX, (float)textAreaY, (float)textAreaW, (float)textAreaH});
            if (wheel != 0) {
                m_licenseScroll -= (int)wheel * 3;
                m_licenseScroll = std::clamp(m_licenseScroll, 0, maxScroll);
            }
        }

        // Draw scrollbar
        if (maxScroll > 0) {
            int sbX = dlgX + dlgW - 22;
            int sbY = textAreaY;
            int sbH = textAreaH;
            int sbW = 8;
            float thumbH = (float)sbH * (float)textAreaH / (float)(totalLines * lineH);
            float thumbY = (float)sbY + (float)(sbH - (int)thumbH) * ((float)m_licenseScroll / (float)std::max(1, maxScroll));
            if (ledger) {
                DrawRectangleRec({(float)sbX + 2, (float)sbY, 4, (float)sbH}, odSheet::kTrack);
                DrawRectangleRec({(float)sbX + 2, thumbY, 4, thumbH}, odSheet::kEdge);
            } else {
            DrawRectangleRounded({(float)sbX, (float)sbY, (float)sbW, (float)sbH}, 0.5f, 4, {40, 40, 50, 200});
            DrawRectangleRounded({(float)sbX, thumbY, (float)sbW, thumbH}, 0.5f, 4, {120, 130, 160, 220});
            }
        }

        // Clip region for text (per-character hybrid rendering via drawHybridText)
        BeginScissorMode(textAreaX, textAreaY, textAreaW, textAreaH);
        int textY = textAreaY - m_licenseScroll * lineH;
        size_t pos = ledger ? licenseText.size() : 0;   // the reflowed lines instead
        if (ledger)
            for (size_t li = 0; li < reflowed.size(); ++li, textY += lineH)
                if (textY > textAreaY - lineH && textY < textAreaY + textAreaH)
                    drawHybridText(textAreaX, textY, fontSize, reflowed[li].c_str(), odSheet::kInk);
        while (pos < licenseText.size()) {
            size_t remaining = licenseText.size() - pos;
            if (remaining == 0) break;
            size_t lineLen = std::min(remaining, (size_t)charsPerLine);
            size_t nl = licenseText.find('\n', pos);
            if (nl != std::string::npos && nl - pos < lineLen) {
                drawHybridText(textAreaX, textY, fontSize, licenseText.substr(pos, nl - pos).c_str(), ledger ? odSheet::kInk : LIGHTGRAY);
                pos = nl + 1;
                textY += lineH;
                continue;
            }
            size_t end = pos + lineLen;
            size_t space = licenseText.rfind(' ', end);
            if (space != std::string::npos && space > pos) end = space;
            drawHybridText(textAreaX, textY, fontSize, licenseText.substr(pos, end - pos).c_str(), ledger ? odSheet::kInk : LIGHTGRAY);
            pos = (space != std::string::npos && space > pos) ? space + 1 : end;
            textY += lineH;
        }
        EndScissorMode();

        // Close button
        int btnW = 100, btnH = 35;
        Rectangle closeBtn = {(float)(dlgX + dlgW - btnW - 20), (float)(dlgY + dlgH - btnH - 15), (float)btnW, (float)btnH};
        bool closeHov = CheckCollisionPointRec(mouse, closeBtn);
        if (ledger) menuButton(closeBtn, T("Close"));
        else {
        DrawRectangleRounded(closeBtn, 0.2f, 8, closeHov ? Color{80, 80, 100, 255} : Color{60, 60, 80, 255});
        DrawText(T("Close"), (int)(closeBtn.x + (btnW - MeasureText(T("Close"), 20)) / 2), (int)(closeBtn.y + 8), 20, WHITE);
        }

        if (closeHov && clickReleasedHere()) {
            m_showLicensePopup = false;
            m_licenseEntryIndex = -1;
            m_cachedLicenseText.clear();
        }

        // X button (top-right corner)
        int xBtnSz = 30;
        Rectangle xBtn = {(float)(dlgX + dlgW - xBtnSz - 12), (float)(dlgY + 12), (float)xBtnSz, (float)xBtnSz};
        bool xHov = CheckCollisionPointRec(mouse, xBtn);
        Color xCol = xHov ? Color{200, 60, 60, 255} : Color{140, 140, 160, 200};
        if (ledger) {   // the sheets' close box
            DrawRectangleRec(xBtn, xHov ? Color{40, 49, 62, 255} : odSheet::kBand);
            DrawRectangleLinesEx(xBtn, 1, xHov ? hexToColor(m_config.accent()) : odSheet::kEdge);
            xCol = xHov ? WHITE : odSheet::kInk;
        }
        DrawLineEx({xBtn.x + 6, xBtn.y + 6}, {xBtn.x + xBtnSz - 6, xBtn.y + xBtnSz - 6}, 2.5f, xCol);
        DrawLineEx({xBtn.x + xBtnSz - 6, xBtn.y + 6}, {xBtn.x + 6, xBtn.y + xBtnSz - 6}, 2.5f, xCol);
        if (xHov && clickReleasedHere()) {
            m_showLicensePopup = false;
            m_licenseEntryIndex = -1;
            m_cachedLicenseText.clear();
        }

        // ESC to close
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showLicensePopup = false;
            m_licenseEntryIndex = -1;
            m_cachedLicenseText.clear();
        }

        return;
    }

    // Filter entries by current tab
    std::vector<int> visible;
    for (int i = 0; i < (int)m_mapEntries.size(); ++i) {
        if ((m_mapTabIndex == 0) == m_mapEntries[i].isStandard)
            visible.push_back(i);
    }

    // Custom tab: add "Import .odmap" entry as last item
    bool showImportBtn = (m_mapTabIndex == 1);
    // A second import card, for a map that is not in this game's format yet.
    // Same tab, same shape, same place -- it is the same act.
    bool showGd5ImportBtn = showImportBtn && m_config.gdtl && Gdtl::available() &&
                            Gdtl::canChooseLocation();  // it asks for a folder
    bool showUncivImportBtn = showImportBtn && m_config.gdtl && Gdtl::available() &&
                              NativeDialog::available();   // it asks for a file
    int importIdx = (int)visible.size();
    int gd5ImportIdx = importIdx + 1;
    int uncivImportIdx = gd5ImportIdx + (showGd5ImportBtn ? 1 : 0);

    if (ledger) {   // Game_SheetMenus.cpp: the same cards, in the sheets' look
        drawMapListSheet(visible, showImportBtn, showGd5ImportBtn, showUncivImportBtn);
        return;
    }

    // Layout: vertical list with cards
    int cardX = 60;
    int cardW = m_screenW - 120;
    int cardH = 100;
    int cardGap = 8;
    int listStartY = 130;

    int totalItems = (int)visible.size() + (showImportBtn ? 1 : 0) + (showGd5ImportBtn ? 1 : 0)
                     + (showUncivImportBtn ? 1 : 0);
    int maxVisibleCards = std::max(1, (m_screenH - listStartY - 60) / (cardH + cardGap));
    int maxScroll = std::max(0, totalItems - maxVisibleCards);
    m_mapScroll = std::clamp(m_mapScroll, 0, maxScroll);

    // An empty Standard Worlds tab means the game cannot see its own maps.
    //
    // Six scenarios ship with every copy, so this list is never legitimately
    // empty -- if it is, data/STDmaps is not where the game is looking. Until
    // this was drawn the player got a blank panel under a title, which says
    // nothing and is indistinguishable from a game that simply has no content.
    // The most common way to arrive here is the most ordinary: running
    // OpenDoctrines.exe straight out of the zip in Explorer, which extracts
    // that one file to a temporary folder and leaves data/ behind.
    //
    // The Custom Worlds tab IS legitimately empty for most players, so this is
    // only for the standard one.
    if (m_mapTabIndex == 0 && visible.empty()) {
        const int fs = 18;
        const char* lines[] = {
            "No scenarios found.",
            "",
            "The game shipped with six, so its data folder is missing or",
            "was not extracted alongside the program.",
            "",
            "If you ran OpenDoctrines from inside the .zip, extract the",
            "whole folder first and run it from there.",
        };
        int y = listStartY + 40;
        for (const char* l : lines) {
            const int w = MeasureText(l, fs);
            DrawText(l, centerX - w / 2, y, fs,
                     (l == lines[0]) ? Color{255, 150, 150, 255}
                                     : Color{190, 190, 200, 220});
            y += fs + 8;
        }
        const std::string where = "Looking in: " + m_dataDir + "STDmaps";
        const int ww = MeasureText(where.c_str(), 14);
        DrawText(where.c_str(), centerX - ww / 2, y + 10, 14, Color{130, 130, 145, 200});
    }

    // Draw cards
    for (int vi = 0; vi < totalItems; ++vi) {
        int y = listStartY + (vi - m_mapScroll) * (cardH + cardGap);
        if (y + cardH < 0 || y > m_screenH) continue;

        bool isImportBtn = showImportBtn && vi == importIdx;
        bool isGd5ImportBtn = showGd5ImportBtn && vi == gd5ImportIdx;
        bool isUncivImportBtn = showUncivImportBtn && vi == uncivImportIdx;
        bool isSelected = (vi == m_mapIndex);
        bool isHovered = CheckCollisionPointRec(mouse, {(float)cardX, (float)y, (float)cardW, (float)cardH});
        Color bgColor = isSelected ? Color{60, 70, 100, 180} : (isHovered ? Color{255, 255, 255, 15} : Color{15, 17, 28, 200});
        DrawRectangleRounded({(float)cardX, (float)y, (float)cardW, (float)cardH}, 0.08f, 8, bgColor);

        // Border for selected
        if (isSelected) {
            DrawRectangleRoundedLines({(float)cardX, (float)y, (float)cardW, (float)cardH}, 0.08f, 8, ColorAlpha(hexToColor(m_config.accent()), 200.0f/255.0f));
        }

        if (isImportBtn) {
            // Import button
            int icX = centerX;
            int icY = y + cardH / 2;
            int plusSize = 40;
            DrawText("+", icX - MeasureText("+", plusSize) / 2, icY - plusSize / 2, plusSize, Color{100, 200, 100, 200});
            DrawText(T("Import .odmap"), icX - MeasureText(T("Import .odmap"), 20) / 2, icY + 10, 20, Color{100, 200, 100, static_cast<unsigned char>(isHovered ? 255 : 180)});
        } else if (isGd5ImportBtn) {
            // The same card in the colour the translation layer uses elsewhere,
            // so it reads as the experimental one at a glance.
            int icX = centerX;
            int icY = y + cardH / 2;
            int plusSize = 40;
            DrawText("+", icX - MeasureText("+", plusSize) / 2, icY - plusSize / 2, plusSize, Color{220, 180, 90, 200});
            // Through T(), like the "Import .odmap" card beside it. Without it
            // this one card stays in English in the nine languages the rest of
            // the menu is translated into.
            const char* label = T("Import Greater Diplomacy 5 map");
            DrawText(label, icX - MeasureText(label, 18) / 2, icY + 12, 18,
                     Color{220, 180, 90, static_cast<unsigned char>(isHovered ? 255 : 180)});
            // Capitalised so it is translatable at all: tools/i18n_extract.py
            // treats a bare lowercase word as a key rather than prose, so
            // "experimental" was dropped from the catalogue and would have
            // stayed English in every language.
            const char* sub = T("Experimental");
            DrawText(sub, icX - MeasureText(sub, 12) / 2, icY + 34, 12, Color{150, 130, 90, 200});
        } else if (isUncivImportBtn) {
            // The third import card, same shape and colour as the GD5 one.
            int icX = centerX;
            int icY = y + cardH / 2;
            int plusSize = 40;
            DrawText("+", icX - MeasureText("+", plusSize) / 2, icY - plusSize / 2, plusSize, Color{220, 180, 90, 200});
            const char* label = T("Import Unciv map");
            DrawText(label, icX - MeasureText(label, 18) / 2, icY + 12, 18,
                     Color{220, 180, 90, static_cast<unsigned char>(isHovered ? 255 : 180)});
            const char* sub = T("Experimental");
            DrawText(sub, icX - MeasureText(sub, 12) / 2, icY + 34, 12, Color{150, 130, 90, 200});
        } else {
            int realIdx = visible[vi];
            auto& entry = m_mapEntries[realIdx];

            // Thumbnail
            int thumbX = cardX + 12;
            int thumbY = y + (cardH - 80) / 2;
            int thumbW = 160, thumbH = 80;
            Texture2D thumbTex = getThumbTextureFromODM(entry.directory + entry.filename);
            if (thumbTex.id == 0)
                thumbTex = getThumbTexture(entry.thumbPath);
            if (thumbTex.id > 0) {
                DrawTexturePro(thumbTex,
                    {0, 0, (float)thumbTex.width, (float)thumbTex.height},
                    {(float)thumbX, (float)thumbY, (float)thumbW, (float)thumbH},
                    {0, 0}, 0, WHITE);
            } else {
                DrawRectangle(thumbX, thumbY, thumbW, thumbH, Color{40, 42, 55, 255});
                DrawText(T("no preview"), thumbX + 30, thumbY + 30, 14, Color{100, 100, 110, 200});
            }

            // Name
            int textX = thumbX + thumbW + 16;
            DrawText(entry.name.c_str(), textX, y + 12, 22, WHITE);

            // Description
            std::string desc = entry.description;
            if (desc.empty()) desc = "(no description)";
            // Simple word-wrap: 50 chars per line
            int descY = y + 42;
            int maxLineW = cardW - (textX - cardX) - 60 - (entry.isStandard ? 0 : 50);
            int charsPerLine = std::max(20, maxLineW / 9);
            for (size_t ci = 0; ci < desc.size(); ci += charsPerLine) {
                std::string line = desc.substr(ci, charsPerLine);
                DrawText(line.c_str(), textX, descY, 14, Color{160, 160, 170, 255});
                descY += 18;
                if (descY > y + cardH - 8) break;
            }

            // Tags
            std::string tag = entry.isStandard ? "STANDARD" : "CUSTOM";
            int tagW = MeasureText(tag.c_str(), 11);
            int tagX = cardX + cardW - tagW - 16;
            int tagY2 = y + 10;
            DrawRectangleRounded({(float)tagX - 4, (float)tagY2 - 2, (float)(tagW + 8), 18}, 0.15f, 6,
                                entry.isStandard ? Color{50, 120, 80, 200} : Color{120, 90, 40, 200});
            DrawText(tag.c_str(), tagX, tagY2, 11, Color{200, 220, 210, 220});

            // Info button (all maps) - right side, vertically centered
            int infoX = cardX + cardW - 40;
            int infoY = y + cardH / 2;
            int infoRadius = 14;
            Rectangle infoRect = {(float)(infoX - infoRadius), (float)(infoY - infoRadius), (float)(infoRadius * 2), (float)(infoRadius * 2)};
            bool infoHov = CheckCollisionPointRec(mouse, infoRect);
            
            // Draw circle background
            Color circleBg = infoHov ? Color{40, 80, 120, 200} : Color{0, 0, 0, 120};
            DrawCircle(infoX, infoY, infoRadius, circleBg);
            // Draw circle border
            Color circleBorder = infoHov ? Color{100, 180, 255, 255} : Color{100, 150, 200, 200};
            DrawCircleLines(infoX, infoY, infoRadius, circleBorder);
            // Draw "i" character
            int iW = MeasureText("i", 18);
            DrawText("i", infoX - iW / 2, infoY - 9, 18, circleBorder);

            // Delete button (custom only)
            //
            // THIS WAS NEVER DRAWN. The click handler in updateMapSelect() has
            // always tested a 30x30 rect here and raised the confirmation
            // dialog, and the dialog itself is fully written -- but nothing put
            // anything on screen, so the whole feature was an invisible hotspot
            // in the corner of a card. "There is no way to delete a custom
            // world" was true of the interface and false of the code.
            //
            // Geometry is duplicated from the click handler because the two are
            // in different functions; if either moves, move both.
            if (!entry.isStandard) {
                std::string ver = "v" + entry.id;
                int verW = MeasureText(ver.c_str(), 11);
                DrawText(ver.c_str(), cardX + cardW - verW - 14, y + 14, 11, Color{100, 100, 110, 200});

                const Rectangle del = {(float)(cardX + cardW - 44), (float)(y + cardH - 36), 30, 30};
                const bool delHov = CheckCollisionPointRec(mouse, del);
                DrawRectangleRounded(del, 0.25f, 6,
                                     delHov ? Color{170, 45, 45, 235} : Color{70, 34, 34, 200});
                DrawRectangleRoundedLines(del, 0.25f, 6,
                                          delHov ? Color{235, 110, 110, 255} : Color{120, 60, 60, 200});
                // A lid and a bin, at this size just three strokes and a bar.
                const Color ink = delHov ? WHITE : Color{200, 150, 150, 230};
                const int cx = (int)(del.x + del.width / 2), top = (int)(del.y + 9);
                DrawRectangle(cx - 8, top, 16, 2, ink);                 // lid
                DrawRectangle(cx - 3, top - 3, 6, 2, ink);              // handle
                DrawRectangleLines(cx - 6, top + 3, 12, 11, ink);       // body
                DrawRectangle(cx - 2, top + 5, 1, 7, ink);              // ribs
                DrawRectangle(cx + 1, top + 5, 1, 7, ink);
                if (delHov) {
                    const char* tip = "Delete";
                    DrawText(tip, (int)del.x - MeasureText(tip, 11) - 6,
                             (int)del.y + 9, 11, Color{235, 150, 150, 235});
                }
            }
        }
    }

    // Scroll indicators
    if (m_mapScroll > 0) {
        DrawText("^", centerX - 6, listStartY - 18, 16, Color{160, 160, 170, 200});
    }
    if (m_mapScroll < maxScroll) {
        DrawText("v", centerX - 6, m_screenH - 50, 16, Color{160, 160, 170, 200});
    }

    // Back button
    int backSize = 24;
    const char* backLabel = "< Back";
    Rectangle backRect = {20, (float)(m_screenH - 44), (float)(MeasureText(backLabel, backSize) + 24), (float)(backSize + 10)};
    bool backHov = CheckCollisionPointRec(mouse, backRect);
    DrawRectangleRounded(backRect, 0.1f, 8, backHov ? Color{255, 255, 255, 20} : BLANK);
    DrawText(backLabel, 32, m_screenH - 44 + 5, backSize, Color{200, 200, 210, 255});
}

void Game::updateMapBrowser() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "map_browser", "map_browser_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;

    // The info and licence popups are the only two dialogs on this screen whose
    // buttons are handled in drawMapBrowser() rather than here. Without this
    // guard the click that presses one of their buttons ALSO reaches the map
    // card underneath in the same frame, which starts a new world: pressing
    // "View License" opened the licence and the new-world dialog on top of it,
    // pressing "Close" started a world, and cancelling that revealed the popup
    // still sitting there -- which looked like being thrown back to map info.
    //
    // The other three dialogs here consume their own input below and return, so
    // they need no entry in this list. Moving the popups' input handling out of
    // the draw pass would be the tidier fix; this is the correct one either way,
    // because a modal must stop the screen behind it from seeing the click.
    if (m_showMapInfoPopup || m_showLicensePopup) return;
    if (m_gdtlStage != GdtlStage::None) return;

    Vector2 mouse = getMouse();
    int centerX = m_screenW / 2;

    // New world name input dialog
    if (m_showNewWorldDialog) {
        int c = GetCharPressed();
        while (c > 0) {
            // Every character the field takes. Jittered, because a
            // typed word is a run of distinct taps, not one tap looped.
            Audio::get().playSfx("key_type", 0.12f);
            if (c >= 32 && c < 127 && m_newWorldName.size() < 64) {
                // Sanitize: disallow path separators
                if (std::strchr(OD_FILENAME_FORBIDDEN, c) == nullptr)
                    m_newWorldName += (char)c;
            }
            c = GetCharPressed();
        }
        odTextEditKeys(m_newWorldName, 64, OD_FILENAME_FORBIDDEN);

        if (IsKeyPressed(KEY_ENTER) && !m_newWorldName.empty()) {
            // The name becomes a filename, so it has to be one. See
            // odSafeFileName(): the field filter cannot stop "CON" or a
            // trailing dot, and both are names Windows does not store where
            // it was asked to.
            m_newWorldName = odSafeFileName(m_newWorldName);
            // Handle duplicate names by appending (1), (2), etc.
            std::string baseName = m_newWorldName;
            std::string savePath = m_dataDir + "saves/" + m_newWorldName + ".odsv";
            struct stat chkStat;
            int suffix = 1;
            while (stat(savePath.c_str(), &chkStat) == 0) {
                m_newWorldName = baseName + " (" + std::to_string(suffix) + ")";
                savePath = m_dataDir + "saves/" + m_newWorldName + ".odsv";
                suffix++;
            }
            // Start the game with the custom name
            m_newWorldFog = m_newWorldDialogFog;
                m_newWorldAtrocities = m_newWorldDialogAtrocities;
            startNewGameWithName(m_newWorldMapPath, m_newWorldName);
            m_showNewWorldDialog = false;
            m_newWorldMapPath.clear();
            m_newWorldName.clear();
            return;
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showNewWorldDialog = false;
            m_newWorldMapPath.clear();
            m_newWorldName.clear();
            return;
        }

        // Mouse button clicks for Start / Cancel
        if (clickReleasedHere()) {
            int btnW = 120, btnH = 40;
            int btnY = (m_screenH - 220) / 2 + 220 - 58;
            Rectangle confBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
            Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
            if (CheckCollisionPointRec(mouse, confBtn) && !m_newWorldName.empty()) {
                Audio::get().playSfx("confirm");
                // Same as the Enter path above.
                m_newWorldName = odSafeFileName(m_newWorldName);
                // Handle duplicate names by appending (1), (2), etc.
                std::string baseName = m_newWorldName;
                std::string savePath = m_dataDir + "saves/" + m_newWorldName + ".odsv";
                struct stat chkStat;
                int suffix = 1;
                while (stat(savePath.c_str(), &chkStat) == 0) {
                    m_newWorldName = baseName + " (" + std::to_string(suffix) + ")";
                    savePath = m_dataDir + "saves/" + m_newWorldName + ".odsv";
                    suffix++;
                }
                m_newWorldFog = m_newWorldDialogFog;
                m_newWorldAtrocities = m_newWorldDialogAtrocities;
                startNewGameWithName(m_newWorldMapPath, m_newWorldName);
                m_showNewWorldDialog = false;
                m_newWorldMapPath.clear();
                m_newWorldName.clear();
                return;
            }
            if (CheckCollisionPointRec(mouse, canBtn)) {
                Audio::get().playSfx("back");
                m_showNewWorldDialog = false;
                m_newWorldMapPath.clear();
                m_newWorldName.clear();
                return;
            }
        }
        return; // block other interactions while naming
    }

    // Name input dialog
    if (m_showImportNameDialog) {
        int c = GetCharPressed();
        while (c > 0) {
            // Every character the field takes. Jittered, because a
            // typed word is a run of distinct taps, not one tap looped.
            Audio::get().playSfx("key_type", 0.12f);
            if (c >= 32 && c < 127 && m_importName.size() < 64) {
                // Sanitize: disallow path separators
                if (std::strchr(OD_FILENAME_FORBIDDEN, c) == nullptr)
                    m_importName += (char)c;
            }
            c = GetCharPressed();
        }
        odTextEditKeys(m_importName, 64, OD_FILENAME_FORBIDDEN);

        if (IsKeyPressed(KEY_ENTER) && !m_importName.empty()) {
            executeMapImport();
            return;
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showImportNameDialog = false;
            m_importPath.clear();
            m_importName.clear();
            return;
        }

        // Mouse button clicks for Create / Cancel
        if (clickReleasedHere()) {
            int btnW = 120, btnH = 40;
            int btnY = (m_screenH - 220) / 2 + 220 - 58;
            Rectangle confBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
            Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};
            if (CheckCollisionPointRec(mouse, confBtn) && !m_importName.empty()) {
                Audio::get().playSfx("confirm");
                executeMapImport();
                return;
            }
            if (CheckCollisionPointRec(mouse, canBtn)) {
                Audio::get().playSfx("back");
                m_showImportNameDialog = false;
                m_importPath.clear();
                m_importName.clear();
                return;
            }
        }
        return; // block other interactions while naming
    }

    // Tab bar clicks
    int tabW = 200;
    int tabCount = 2;
    int totalTabW = tabCount * tabW;
    int tabStartX = mapTabStartX();   // left-aligned in New Age
    (void)totalTabW;
    int tabY = 80;

    if (clickReleasedHere()) {
        for (int t = 0; t < tabCount; ++t) {
            Rectangle tabRect = {(float)(tabStartX + t * tabW), (float)tabY, (float)tabW, 36};
            if (CheckCollisionPointRec(mouse, tabRect)) {
                Audio::get().playSfx("tab_switch");
                m_mapTabIndex = t;
                m_mapIndex = 0;
                m_mapScroll = 0;
                return;
            }
        }
    }

    // Delete confirmation dialog
    if (m_showMapDeleteConfirm) {
        int dlgW = 500, dlgH = 180;
        int dlgX = (m_screenW - dlgW) / 2;
        int dlgY = (m_screenH - dlgH) / 2;
        int btnW = 120, btnH = 40;
        int btnY = dlgY + dlgH - 60;
        Rectangle delBtn = {(float)(centerX - btnW - 10), (float)btnY, (float)btnW, (float)btnH};
        Rectangle canBtn = {(float)(centerX + 10), (float)btnY, (float)btnW, (float)btnH};

        const bool released = clickReleasedHere();
        const bool deleteNow = odAccess::gate(&odAccess::kDeleteMap, delBtn, mouse,
                                              released && CheckCollisionPointRec(mouse, delBtn));
        if (deleteNow || released) {
            if (deleteNow) {
                Audio::get().playSfx("confirm");
                // Delete custom map directory
                if (m_mapDeleteIndex >= 0 && m_mapDeleteIndex < (int)m_mapEntries.size()) {
                    const MapEntry& target = m_mapEntries[m_mapDeleteIndex];
                    std::string dir = target.directory;
                    if (target.isLooseFile) {
                        // `directory` is the shared custom_maps/ root here —
                        // sweeping it would delete every other exported map.
                        std::remove((dir + target.filename).c_str());
                    } else {
                        // Own subfolder: remove its files, then the folder
                        // remove_all does the whole job -- the files and then
                        // the folder -- and needs neither dirent.h nor rmdir,
                        // neither of which MSVC provides.
                        std::error_code rmec;
                        std::filesystem::remove_all(dir, rmec);
                    }
                    // Reload entries
                    loadMapEntries();
                }
                m_showMapDeleteConfirm = false;
                m_mapDeleteIndex = -1;
            } else if (CheckCollisionPointRec(mouse, canBtn)) {
                Audio::get().playSfx("back");
                m_showMapDeleteConfirm = false;
                m_mapDeleteIndex = -1;
            }
        }
        if (IsKeyPressed(KEY_ESCAPE)) {
            m_showMapDeleteConfirm = false;
            m_mapDeleteIndex = -1;
        }
        return;
    }

    // ESC to go back
    if (IsKeyPressed(KEY_ESCAPE)) {
        m_currentScreen = SCREEN_SINGLEPLAYER;
        return;
    }

    // Count visible items
    std::vector<int> visible;
    for (int i = 0; i < (int)m_mapEntries.size(); ++i) {
        if ((m_mapTabIndex == 0) == m_mapEntries[i].isStandard)
            visible.push_back(i);
    }

    bool showImportBtn = (m_mapTabIndex == 1);
    // A second import card, for a map that is not in this game's format yet.
    // Same tab, same shape, same place -- it is the same act.
    bool showGd5ImportBtn = showImportBtn && m_config.gdtl && Gdtl::available() &&
                            Gdtl::canChooseLocation();  // it asks for a folder
    bool showUncivImportBtn = showImportBtn && m_config.gdtl && Gdtl::available() &&
                              NativeDialog::available();   // it asks for a file
    int importIdx = (int)visible.size();
    int gd5ImportIdx = importIdx + 1;
    int uncivImportIdx = gd5ImportIdx + (showGd5ImportBtn ? 1 : 0);
    int totalItems = (int)visible.size() + (showImportBtn ? 1 : 0) + (showGd5ImportBtn ? 1 : 0)
                     + (showUncivImportBtn ? 1 : 0);
    if (totalItems == 0) return;

    int cardX = 60;
    int cardW = m_screenW - 120;
    int cardH = 100;
    int cardGap = 8;
    int listStartY = 130;
    int maxVisibleCards = std::max(1, (m_screenH - listStartY - 60) / (cardH + cardGap));
    int maxScroll = std::max(0, totalItems - maxVisibleCards);

    // Mouse wheel
    float wheel = odScrollWheelScreen();
    if (wheel != 0) {
        m_mapScroll -= (int)wheel;
        m_mapScroll = std::clamp(m_mapScroll, 0, maxScroll);
    }

    // Arrow keys
    if (IsKeyPressed(KEY_UP)) {
        m_mapIndex = (m_mapIndex + totalItems - 1) % totalItems;
        if (m_mapIndex < m_mapScroll) m_mapScroll = m_mapIndex;
    }
    if (IsKeyPressed(KEY_DOWN)) {
        m_mapIndex = (m_mapIndex + 1) % totalItems;
        if (m_mapIndex >= m_mapScroll + maxVisibleCards) m_mapScroll = m_mapIndex - maxVisibleCards + 1;
    }

    // Back button
    Rectangle backRect = {20, (float)(m_screenH - 44), (float)(MeasureText(T("< Back"), 24) + 24), (float)(24 + 10)};
    if (clickReleasedHere() && CheckCollisionPointRec(mouse, backRect)) {
        Audio::get().playSfx("back");
        m_currentScreen = SCREEN_SINGLEPLAYER;
        return;
    }

    // Check per-item interactions
    bool activate = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE);
    for (int vi = 0; vi < totalItems; ++vi) {
        int y = listStartY + (vi - m_mapScroll) * (cardH + cardGap);
        if (y + cardH < 0 || y > m_screenH) continue;

        Rectangle cardRect = {(float)cardX, (float)y, (float)cardW, (float)cardH};

        if (!clickReleasedHere()) continue;
        if (!CheckCollisionPointRec(mouse, cardRect)) continue;
        Audio::get().playSfx("click_light");

        if (showGd5ImportBtn && vi == gd5ImportIdx) {
            // A folder, not a file: that game keeps a map as a directory.
            gdtlImportFromGd5();
            return;
        }

        if (showUncivImportBtn && vi == uncivImportIdx) {
            // A file, not a folder: a Unciv map is one JSON.
            gdtlImportFromUnciv();
            return;
        }

        if (showImportBtn && vi == importIdx) {
            // Import .odmap via native file dialog
            std::string chosen = nativeOpenFileDialog("Select a map file (.odmap)", "odmap");
            if (chosen.empty()) return;

            if (!isValidOdomap(chosen)) {
                LoadLog() << "Invalid or incomplete .odmap file: " << chosen << std::endl;
                // Said on screen, not only in the log: a refused import used to
                // do nothing visible, which reads as a button that is broken.
                // The feedback notice is drawn over every screen, so it is
                // the one place a message here is sure to be seen.
                m_feedbackNotice = T("That file is not a complete .odmap map, so it was not imported.");
                m_feedbackNoticeUntil = GetTime() + 6.0;
                return;
            }

            m_importPath = chosen;

            // Default name from filename (without extension). odStemName
            // rather than rfind('/'): the dialog hands back a native path, and
            // on Windows that has backslashes in it, so splitting on '/' alone
            // found nothing and pre-filled the prompt with the entire path --
            // which then became a directory name under custom_maps/.
            m_importName = odStemName(chosen);

            m_showImportNameDialog = true;
            return;
        }

        // Check delete button (custom only)
        if (!m_mapEntries[visible[vi]].isStandard) {
            int delX = cardX + cardW - 44;
            int delY = y + cardH - 36;
            Rectangle delRect = {(float)delX, (float)delY, 30, 30};
            if (CheckCollisionPointRec(mouse, delRect)) {
                Audio::get().playSfx("click_light");
                m_mapDeleteIndex = visible[vi];
                m_showMapDeleteConfirm = true;
                return;
            }
        }

        // Check info button (all maps)
        int infoX = cardX + cardW - 40;
        int infoY = y + cardH / 2;
        int infoRadius = 14;
        Rectangle infoRect = {(float)(infoX - infoRadius), (float)(infoY - infoRadius), (float)(infoRadius * 2), (float)(infoRadius * 2)};
        if (CheckCollisionPointRec(mouse, infoRect)) {
            Audio::get().playSfx("click_light");
            m_mapInfoIndex = visible[vi];
            m_showMapInfoPopup = true;
            return;
        }

        // Select this map
        m_mapIndex = vi;
        activate = true;
        break;
    }

    if (activate) {
        m_mapIndex = std::clamp(m_mapIndex, 0, totalItems - 1);
        if (showImportBtn && m_mapIndex == importIdx) return; // handled above
        if (showGd5ImportBtn && m_mapIndex == gd5ImportIdx) return; // handled above
        if (showUncivImportBtn && m_mapIndex == uncivImportIdx) return; // handled above
        int realIdx = visible[m_mapIndex];
        auto& entry = m_mapEntries[realIdx];
        // Show world name dialog before starting
        m_newWorldMapPath = entry.directory + entry.filename;
        m_newWorldName = entry.name;
        m_newWorldDialogFog = m_config.fogOfWarWorlds && entry.fogOfWar;
        m_newWorldDialogAtrocities = entry.atrocities;
        m_showNewWorldDialog = true;
    }
}

// ─── File browser (standard directory picker) ─────────────
void Game::drawFileBrowser() {
    // The theme's "file_browser" screen if it has one (Classic: the game's own drawing,
    // below, over the whole window); else exactly that, directly.
    if (drawThemedScreen("file_browser")) return;
    drawMenuBackground();
    drawFileBrowserBody();
}

void Game::drawFileBrowserBody() {
    if (odTheme::chromeLedger()) { drawFileBrowserSheet(); return; }    // Game_SheetMenus.cpp
    int centerX = m_screenW / 2;

    DrawRectangleGradientV(0, 0, m_screenW, 100, {0, 0, 0, 200}, {0, 0, 0, 0});
    const char* title = "Load World";
    int titleSize = 40;
    int titleW = MeasureText(title, titleSize);
    DrawText(title, centerX - titleW / 2, 60, titleSize, hexToColor(m_config.accent()));

    const char* help = "Select a save file or press ESC to go back";
    int helpW = MeasureText(help, 16);
    DrawText(help, centerX - helpW / 2, 105, 16, Color{140, 140, 150, 200});

    if (m_fileItems.empty()) {
        const char* msg = "No files found in this directory";
        int msgW = MeasureText(msg, 24);
        DrawText(msg, centerX - msgW / 2, m_screenH / 2, 24, Color{200, 100, 100, 255});
        return;
    }

    int count = (int)m_fileItems.size();
    int itemH = 50;
    int startY = 140;
    int maxVisible = std::max(1, (m_screenH - startY - 30) / itemH);
    int maxScroll = std::max(0, count - maxVisible);
    m_fileScroll = std::clamp(m_fileScroll, 0, maxScroll);

    int visibleCount = std::min(count - m_fileScroll, maxVisible);
    DrawRectangle(20, startY - 8, m_screenW - 40, std::max(0, visibleCount) * itemH + 16, {0, 0, 0, 100});

    Vector2 mouse = getMouse();

    for (int i = 0; i < count; ++i) {
        int y = startY + (i - m_fileScroll) * itemH;
        if (y + itemH < 0 || y > m_screenH) continue;

        Color c = WHITE;
        if (i == m_fileIndex) c = hexToColor(m_config.accent());
        int tw = MeasureText(m_fileItems[i].c_str(), 30);
        bool hovered = CheckCollisionPointRec(mouse, { (float)(centerX - tw/2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10) });
        if (hovered) {
            DrawRectangleRounded({(float)(centerX - tw/2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10)}, 0.1f, 8, {255,255,255,15});
        }
        DrawText(m_fileItems[i].c_str(), centerX - tw/2, y, 30, c);
    }

    if (m_fileScroll > 0)
        DrawText("^", centerX - 8, startY - 25, 20, Color{160, 160, 170, 200});
    if (m_fileScroll < maxScroll)
        DrawText("v", centerX - 8, m_screenH - 50, 20, Color{160, 160, 170, 200});

    int backSize = 24;
    const char* backLabel = "< Back";
    int backW = MeasureText(backLabel, backSize);
    DrawText(backLabel, 20, m_screenH - 50, backSize, Color{200, 200, 210, 255});
}

void Game::updateFileBrowser() {
    // Where the theme drew this screen's body: clicks are relative to it.
    MenuInputScope inBody(this, "file_browser", "file_browser_body");
    if (!inBody.live) {
        // A theme that hid the body must not strand the player on the screen.
        if (IsKeyPressed(KEY_ESCAPE)) runMenuAction("back");
        return;
    }
    if (isMouseOverConsole()) return;
    if (m_fileItems.empty()) {
        if (IsKeyPressed(KEY_ESCAPE)) m_currentScreen = m_browsingSaves ? SCREEN_SINGLEPLAYER : SCREEN_MENU;
        return;
    }

    int count = (int)m_fileItems.size();
    int itemH = 50;
    int startY = 140;
    int maxVisible = std::max(1, (m_screenH - startY - 30) / itemH);
    int maxScroll = std::max(0, count - maxVisible);

    if (IsKeyPressed(KEY_UP)) {
        m_fileIndex = (m_fileIndex + count - 1) % count;
        if (m_fileIndex < m_fileScroll) m_fileScroll = m_fileIndex;
    }
    if (IsKeyPressed(KEY_DOWN)) {
        m_fileIndex = (m_fileIndex + 1) % count;
        if (m_fileIndex >= m_fileScroll + maxVisible) m_fileScroll = m_fileIndex - maxVisible + 1;
    }
    if (IsKeyPressed(KEY_ESCAPE)) {
        m_currentScreen = m_browsingSaves ? SCREEN_SINGLEPLAYER : SCREEN_MAP_SELECT;
        return;
    }

    // Back button click
    int backW = MeasureText(T("< Back"), 24);
    Rectangle backRect = {20, (float)(m_screenH - 50), (float)(backW + 24), (float)(24 + 12)};
    if (clickReleasedHere() && CheckCollisionPointRec(getMouse(), backRect)) {
        Audio::get().playSfx("back");
        m_currentScreen = m_browsingSaves ? SCREEN_SINGLEPLAYER : SCREEN_MAP_SELECT;
        return;
    }

    // Mouse wheel scroll
    float wheel = odMouseWheel();
    if (wheel != 0) {
        m_fileScroll -= (int)wheel;
        m_fileScroll = std::clamp(m_fileScroll, 0, maxScroll);
    }

    Vector2 mouse = getMouse();
    int hovered = -1;
    int centerX = m_screenW / 2;
    for (int i = 0; i < count; ++i) {
        int y = startY + (i - m_fileScroll) * itemH;
        if (y + itemH < 0 || y > m_screenH) continue;
        int tw = MeasureText(m_fileItems[i].c_str(), 30);
        if (CheckCollisionPointRec(mouse, { (float)(centerX - tw/2 - 20), (float)(y - 5), (float)(tw + 40), (float)(itemH - 10) }))
            { hovered = i; break; }
    }

    bool activate = IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE);
    if (clickReleasedHere() && hovered >= 0) {
        Audio::get().playSfx("click_light");
        m_fileIndex = hovered;
        activate = true;
    }

    if (activate) {
        m_fileIndex = std::clamp(m_fileIndex, 0, count - 1);
        std::string filename = m_fileItems[m_fileIndex];
        if (m_browsingSaves) {
            startLoadedGame(filename);
        }
    }
}
