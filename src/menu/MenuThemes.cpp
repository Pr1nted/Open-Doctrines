// .odmenu files and the theme set. See MenuThemes.h.
#include "MenuThemes.h"

#include "miniz.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;
using nlohmann::json;

namespace odmenu {

namespace {

// Bounds on what a theme may hold. A theme is imported from anywhere, so it is
// read the way a map is: refused rather than trusted when it is absurd.
constexpr size_t kMaxFileBytes  = 16u << 20;   // one file
constexpr size_t kMaxTotalBytes = 64u << 20;   // the whole theme
constexpr size_t kMaxFiles      = 2000;
constexpr int    kMaxChain      = 8;           // base -> base -> ... deep

bool safeEntryName(const std::string& n) {
    if (n.empty() || n.size() > 255 || n[0] == '/' || n.find('\\') != std::string::npos) return false;
    if (n.find("..") != std::string::npos) return false;
    return true;
}

bool parseJsonBytes(const std::vector<uint8_t>& b, json& out, std::string& err, const std::string& name) {
    try {
        out = json::parse(b.begin(), b.end());
        return true;
    } catch (const std::exception& e) {
        err = name + ": " + e.what();
        return false;
    }
}

// Both forms come through here as a list of (name, bytes).
bool assemble(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, ThemeFiles& out,
              std::string& err) {
    out = ThemeFiles{};
    bool haveTheme = false;
    json screens = json::object();
    for (const auto& [name, bytes] : files) {
        if (name == "theme.json") {
            if (!parseJsonBytes(bytes, out.doc, err, name)) return false;
            haveTheme = true;
        } else if (name.rfind("screens/", 0) == 0 && name.size() > 13 &&
                   name.compare(name.size() - 5, 5, ".json") == 0) {
            json s;
            if (!parseJsonBytes(bytes, s, err, name)) return false;
            const std::string id = name.substr(8, name.size() - 8 - 5);
            screens[id] = s;
        } else if (name.rfind("assets/", 0) == 0 && name.back() != '/') {
            out.assets[name] = bytes;
        }
        // Anything else -- a README, a licence file -- is the author's business.
    }
    if (!haveTheme) { err = "no theme.json"; return false; }
    if (!out.doc.is_object()) { err = "theme.json is not an object"; return false; }
    if (!screens.empty()) {
        json all = out.doc.contains("screens") && out.doc["screens"].is_object() ? out.doc["screens"] : json::object();
        for (auto it = screens.begin(); it != screens.end(); ++it) all[it.key()] = *it;
        out.doc["screens"] = all;
    }
    return true;
}

bool readArchive(const std::string& path, ThemeFiles& out, std::string& err) {
    mz_zip_archive z{};
    if (!mz_zip_reader_init_file(&z, path.c_str(), 0)) { err = "not a readable archive"; return false; }
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
    const mz_uint n = mz_zip_reader_get_num_files(&z);
    size_t total = 0;
    bool okAll = n <= kMaxFiles;
    if (!okAll) err = "too many files";
    for (mz_uint i = 0; okAll && i < n; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        const std::string name = st.m_filename;
        if (!safeEntryName(name)) { err = "unsafe entry name \"" + name + "\""; okAll = false; break; }
        if (st.m_uncomp_size > kMaxFileBytes || (total += (size_t)st.m_uncomp_size) > kMaxTotalBytes) {
            err = "too large"; okAll = false; break;
        }
        size_t sz = 0;
        void* p = mz_zip_reader_extract_to_heap(&z, i, &sz, 0);
        if (!p) { err = "could not read \"" + name + "\""; okAll = false; break; }
        files.push_back({name, std::vector<uint8_t>((uint8_t*)p, (uint8_t*)p + sz)});
        mz_free(p);
    }
    mz_zip_reader_end(&z);
    return okAll && assemble(files, out, err);
}

bool readFolder(const std::string& path, ThemeFiles& out, std::string& err) {
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
    size_t total = 0;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(path, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (files.size() >= kMaxFiles) { err = "too many files"; return false; }
        const std::string rel = fs::relative(it->path(), path, ec).generic_string();
        const auto sz = it->file_size(ec);
        if (ec || sz > kMaxFileBytes || (total += (size_t)sz) > kMaxTotalBytes) { err = "too large"; return false; }
        std::ifstream f(it->path(), std::ios::binary);
        std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        files.push_back({rel, std::move(b)});
    }
    if (ec) { err = ec.message(); return false; }
    return assemble(files, out, err);
}

std::string lowerName(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

}  // namespace

bool readThemeFiles(const std::string& path, ThemeFiles& out, std::string& err) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) return readFolder(path, out, err);
    return readArchive(path, out, err);
}

bool writeThemeArchive(const std::string& path, const ThemeFiles& t, std::string& err) {
    mz_zip_archive z{};
    const std::string tmp = path + ".tmp";
    if (!mz_zip_writer_init_file(&z, tmp.c_str(), 0)) { err = "could not create " + tmp; return false; }
    bool okAll = true;
    auto add = [&](const std::string& name, const std::string& data) {
        okAll = okAll && mz_zip_writer_add_mem(&z, name.c_str(), data.data(), data.size(), MZ_BEST_COMPRESSION);
    };
    json theme = t.doc;
    json screens = theme.contains("screens") ? theme["screens"] : json::object();
    theme.erase("screens");
    add("theme.json", theme.dump(2) + "\n");
    for (auto it = screens.begin(); it != screens.end(); ++it)
        add("screens/" + it.key() + ".json", it->dump(2) + "\n");
    for (const auto& [name, bytes] : t.assets)
        okAll = okAll && mz_zip_writer_add_mem(&z, name.c_str(), bytes.data(), bytes.size(), MZ_BEST_COMPRESSION);
    okAll = mz_zip_writer_finalize_archive(&z) && okAll;
    mz_zip_writer_end(&z);
    std::error_code ec;
    if (!okAll) { fs::remove(tmp, ec); err = "could not write the archive"; return false; }
    // Written beside and renamed over, so a crash mid-save never leaves half a theme.
    fs::rename(tmp, path, ec);
    if (ec) { err = ec.message(); return false; }
    return true;
}

// ─── the set ────────────────────────────────────────────────────────────────

void ThemeSet::scan() {
    m_entries.clear();
    m_problems.clear();
    std::error_code ec;
    fs::create_directories(m_dir, ec);
    std::set<std::string> seen;
    // Shipped first: a player's theme cannot shadow a built-in one's name.
    for (const auto& [folder, builtIn] : {std::pair<std::string, bool>{m_shipped, true}, {m_dir, false}}) {
        if (folder.empty()) continue;
        std::vector<fs::path> paths;
        for (auto it = fs::directory_iterator(folder, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            if (it->path().extension() == ".odmenu") paths.push_back(it->path());
        ec.clear();
        std::sort(paths.begin(), paths.end());
        for (const fs::path& p : paths) {
            ThemeFiles f;
            std::string err;
            if (!readThemeFiles(p.string(), f, err)) {
                m_problems.push_back(p.filename().string() + ": " + err);
                continue;
            }
            ThemeEntry e;
            e.name = f.doc.value("name", std::string());
            if (e.name.empty()) { m_problems.push_back(p.filename().string() + ": no name"); continue; }
            if (!seen.insert(lowerName(e.name)).second) {
                m_problems.push_back(p.filename().string() + ": a theme called \"" + e.name + "\" is already installed");
                continue;
            }
            e.path = p.string();
            e.folder = fs::is_directory(p, ec);
            e.base = f.doc.value("base", std::string());
            e.author = f.doc.value("author", std::string());
            e.description = f.doc.value("description", std::string());
            e.builtIn = builtIn;
            m_entries.push_back(e);
        }
    }
}

const ThemeEntry* ThemeSet::find(const std::string& name) const {
    for (const ThemeEntry& e : m_entries)
        if (lowerName(e.name) == lowerName(name)) return &e;
    // The default theme was called "New Doctrine" until it was renamed "New
    // Age". The old name is in players' config.json and in the "base" of any
    // theme somebody built on it, so it keeps finding the theme it meant --
    // unless a theme really is called that, which the loop above found first.
    if (lowerName(name) == lowerName("New Doctrine")) return find("New Age");
    return nullptr;
}

bool ThemeSet::load(const std::string& name, Theme& out, Assets& assets, Problems& p) const {
    // Walk the chain child -> base -> ... -> classic, then fold root first.
    std::vector<ThemeFiles> chain;
    std::set<std::string> visited;
    std::string at = name;
    while (!at.empty()) {
        if (!visited.insert(lowerName(at)).second) {
            p.errors.push_back("theme \"" + name + "\": its bases go round in a circle at \"" + at + "\"");
            return false;
        }
        if ((int)chain.size() >= kMaxChain) {
            p.errors.push_back("theme \"" + name + "\": more than " + std::to_string(kMaxChain) + " bases deep");
            return false;
        }
        const ThemeEntry* e = find(at);
        if (!e) {
            p.errors.push_back("theme \"" + name + "\": no installed theme called \"" + at + "\"");
            return false;
        }
        ThemeFiles f;
        std::string err;
        if (!readThemeFiles(e->path, f, err)) {
            p.errors.push_back(e->path + ": " + err);
            return false;
        }
        at = f.doc.value("base", std::string());
        chain.push_back(std::move(f));
    }
    json doc;
    assets.clear();
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        doc = doc.is_null() ? it->doc : merge(doc, it->doc);
        for (auto& [k, v] : it->assets) assets[k] = v;
    }
    // The merged document carries the CHILD's own name and base.
    doc["name"] = chain.front().doc.value("name", name);
    doc["base"] = chain.front().doc.value("base", std::string());
    return parse(doc, out, p);
}

std::string ThemeSet::freeName(const std::string& wanted) const {
    std::string base;
    for (char c : wanted)
        if (c != '/' && c != '\\' && c != ':' && c != '*' && c != '?' && c != '"' && c != '<' && c != '>' && c != '|')
            base += c;
    while (!base.empty() && (base[0] == '.' || base[0] == ' ')) base.erase(0, 1);
    while (!base.empty() && base.back() == ' ') base.pop_back();
    if (base.empty()) base = "Theme";
    if (base.size() > 60) base.resize(60);
    std::string n = base;
    std::error_code ec;
    for (int i = 2; find(n) || fs::exists(fs::path(m_dir) / (n + ".odmenu"), ec) ||
                    (!m_shipped.empty() && fs::exists(fs::path(m_shipped) / (n + ".odmenu"), ec)); ++i)
        n = base + " (" + std::to_string(i) + ")";
    return n;
}

bool ThemeSet::install(const std::string& srcPath, std::string& installedName, Problems& p) {
    ThemeFiles f;
    std::string err;
    if (!readThemeFiles(srcPath, f, err)) { p.errors.push_back(err); return false; }
    // Validated as it would be used: against its base, which must be here.
    const std::string wanted = f.doc.value("name", std::string());
    if (wanted.empty()) { p.errors.push_back("the theme has no name"); return false; }
    const std::string base = f.doc.value("base", std::string());
    if (!base.empty() && !find(base)) {
        p.errors.push_back("it builds on \"" + base + "\", which is not installed");
        return false;
    }
    installedName = freeName(wanted);
    f.doc["name"] = installedName;
    {
        json probe = f.doc;
        if (!base.empty()) {
            Theme bt; Assets ba; Problems bp;
            if (!load(base, bt, ba, bp)) { p.errors.insert(p.errors.end(), bp.errors.begin(), bp.errors.end()); return false; }
            probe = merge(write(bt), f.doc);
        }
        Theme t;
        if (!parse(probe, t, p)) return false;
    }
    const std::string dst = (fs::path(m_dir) / (installedName + ".odmenu")).string();
    if (!writeThemeArchive(dst, f, err)) { p.errors.push_back(err); return false; }
    scan();
    return true;
}

bool ThemeSet::create(const std::string& name, const std::string& from, std::string& err) {
    if (!find(from)) { err = "no theme called \"" + from + "\""; return false; }
    const std::string n = freeName(name);
    const fs::path dir = fs::path(m_dir) / (n + ".odmenu");
    std::error_code ec;
    fs::create_directories(dir / "screens", ec);
    fs::create_directories(dir / "assets", ec);
    if (ec) { err = ec.message(); return false; }
    json doc = {{"format", kFormat}, {"name", n}, {"base", find(from)->name}};
    std::ofstream(dir / "theme.json") << doc.dump(2) << "\n";
    scan();
    return find(n) != nullptr;
}

long long ThemeSet::stamp(const std::string& name) const {
    long long newest = 0;
    std::set<std::string> visited;
    std::string at = name;
    std::error_code ec;
    auto note = [&](const fs::path& p) {
        const auto t = fs::last_write_time(p, ec);
        if (!ec) newest = std::max<long long>(newest, (long long)t.time_since_epoch().count());
        ec.clear();
    };
    while (!at.empty() && visited.insert(lowerName(at)).second && (int)visited.size() <= kMaxChain) {
        const ThemeEntry* e = find(at);
        if (!e) break;
        if (e->folder) {
            for (auto it = fs::recursive_directory_iterator(e->path, ec); !ec && it != fs::recursive_directory_iterator();
                 it.increment(ec))
                note(it->path());
            ec.clear();
        } else {
            note(e->path);
        }
        at = e->base;
    }
    return newest;
}

bool ThemeSet::remove(const std::string& name, std::string& err) {
    const ThemeEntry* e = find(name);
    if (!e) { err = "no theme called \"" + name + "\""; return false; }
    if (e->builtIn) { err = "\"" + e->name + "\" comes with the game and cannot be deleted"; return false; }
    // A theme another one builds on would strand it.
    for (const ThemeEntry& o : m_entries)
        if (lowerName(o.base) == lowerName(e->name)) {
            err = "\"" + o.name + "\" builds on it; delete or change that first";
            return false;
        }
    std::error_code ec;
    fs::remove_all(e->path, ec);
    if (ec) { err = ec.message(); return false; }
    scan();
    return true;
}

}  // namespace odmenu
