#pragma once
// What the game installed for itself, checked again before it is run.
//
// The tunnel (cloudflared) and the advisor's runtime (Ollama) are downloaded,
// checked against the publisher's SHA-256, and unpacked under data/. Until
// this, that check happened once, at download, and from then on the game ran
// whatever sat at that path because it existed. So the installers now write a
// MANIFEST of what they unpacked -- every file's SHA-256, relative to the
// install directory -- and the launch paths refuse anything that no longer
// matches it.
//
// What this is and is not. The reference sits beside the files, so something
// able to rewrite both is not stopped by it; what it catches is a program
// replaced on its own -- by a restore, a sync tool, a half-finished copy, or a
// file somebody else put there -- which is the case the game itself could be
// tricked into (see OdState::load, which refuses these directories outright).
// An install from before manifests existed has none and counts as NOT
// installed: the player is offered the install again rather than the game
// running a program it cannot vouch for.
//
// Hashing is cached per file on (size, modification time), so asking "is it
// still installed?" every frame costs a stat, not a read of 70 MB.
//
// Manifest format, one file per line:  <64 hex chars><space><relative path>

#include "util/Sha256.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace odinstall {

namespace detail {

inline std::string hashFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    Sha256 h;
    std::vector<char> buf(1 << 16);
    while (f) {
        f.read(buf.data(), (std::streamsize)buf.size());
        const std::streamsize got = f.gcount();
        if (got > 0) h.update((const uint8_t*)buf.data(), (size_t)got);
    }
    return h.hex();
}

struct Seen { uintmax_t size = 0; long long mtime = 0; std::string hex; };

inline std::mutex& cacheMutex() { static std::mutex m; return m; }
inline std::map<std::string, Seen>& cache() { static std::map<std::string, Seen> c; return c; }

/** The file's SHA-256, re-read only when its size or mtime moved. Empty if unreadable. */
inline std::string cachedHash(const std::filesystem::path& p) {
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(p, ec);
    if (ec) return {};
    const long long mtime =
        (long long)std::filesystem::last_write_time(p, ec).time_since_epoch().count();
    if (ec) return {};
    const std::string key = p.string();
    {
        std::lock_guard<std::mutex> lock(cacheMutex());
        auto it = cache().find(key);
        if (it != cache().end() && it->second.size == size && it->second.mtime == mtime)
            return it->second.hex;
    }
    std::string hex = hashFile(p);
    std::lock_guard<std::mutex> lock(cacheMutex());
    cache()[key] = Seen{size, mtime, hex};
    return hex;
}

inline bool readManifest(const std::filesystem::path& manifest,
                         std::vector<std::pair<std::string, std::string>>& out) {
    std::ifstream f(manifest);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 66 || line[64] != ' ') return false;
        out.emplace_back(line.substr(0, 64), line.substr(65));
    }
    return !out.empty();
}

}  // namespace detail

/**
 * Every regular file under `base`, relative and with forward slashes, except
 * those whose first path segment is in `skipTop` (a models directory, say).
 */
inline std::vector<std::string> listFiles(const std::filesystem::path& base,
                                          const std::vector<std::string>& skipTop = {}) {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(base, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string rel = std::filesystem::relative(it->path(), base, ec).generic_string();
        if (rel.empty()) continue;
        const std::string top = rel.substr(0, rel.find('/'));
        bool skip = false;
        for (const std::string& s : skipTop) if (top == s) { skip = true; break; }
        if (!skip) out.push_back(rel);
    }
    return out;
}

/** Write `manifest` recording the hash of each of `files` under `base`. */
inline bool record(const std::filesystem::path& manifest, const std::filesystem::path& base,
                   const std::vector<std::string>& files) {
    std::string body;
    for (const std::string& rel : files) {
        const std::string hex = detail::cachedHash(base / rel);
        if (hex.size() != 64) return false;
        body += hex + " " + rel + "\n";
    }
    if (body.empty()) return false;
    const std::filesystem::path tmp = manifest.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << body;
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, manifest, ec);
    return !ec;
}

/**
 * Do the files under `base` still match `manifest`? With `only`, just that one
 * entry (which must be listed); without it, every entry. False when there is
 * no manifest, it is malformed, or anything listed is missing or changed.
 */
inline bool verify(const std::filesystem::path& manifest, const std::filesystem::path& base,
                   const std::string& only = {}) {
    std::vector<std::pair<std::string, std::string>> entries;
    if (!detail::readManifest(manifest, entries)) return false;
    bool sawOnly = only.empty();
    for (const auto& [hex, rel] : entries) {
        if (!only.empty() && rel != only) continue;
        sawOnly = true;
        if (detail::cachedHash(base / rel) != hex) return false;
    }
    return sawOnly;
}

}  // namespace odinstall
