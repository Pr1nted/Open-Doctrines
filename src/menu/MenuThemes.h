#pragma once
// ─── .odmenu ON DISK, AND THE SET OF THEMES ───────────────────────────────
//
// A theme is one of two things on disk, read the same way:
//   - an ARCHIVE, `<name>.odmenu`: a zip, like .odmap;
//   - a FOLDER, `<name>.odmenu/` with the same files in it. Hand-editing
//     happens here, and a folder is watched and reloaded while the game runs.
// Inside either:
//     theme.json              name, author, licence, base, styles, strings
//     screens/<screen>.json   one per screen it defines or changes
//     assets/...              images and fonts it uses
//
// TWO FOLDERS. data/menus/ is SHIPPED: Classic and the other built-in themes,
// read-only (the web preload and the installers carry it, and an .odstate
// export leaves shipped content out). data/themes/ is the PLAYER'S: everything
// imported or made in the editor goes there, so it travels in an .odstate and
// survives an update that replaces data/menus/. Built-in themes cannot be
// deleted; the player's can.
//
// Classic is the root of every inheritance chain. Loading resolves `base` by
// name, up to Classic, refusing a cycle; assets layer the same way, so a child
// theme can replace one picture and inherit the rest.
//
// No raylib: tests/menu_model_test.cpp drives this with a temporary folder.
#include "MenuJson.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace odmenu {

using Assets = std::map<std::string, std::vector<uint8_t>>;   // "assets/logo.png" -> bytes

/// One theme's own files, before inheritance. `doc` is theme.json with its
/// screens folded in under "screens".
struct ThemeFiles {
    nlohmann::json doc;
    Assets assets;
};

bool readThemeFiles(const std::string& path, ThemeFiles& out, std::string& err);
/// As a zip at `path` (overwritten). The editor saves through this.
bool writeThemeArchive(const std::string& path, const ThemeFiles& t, std::string& err);

struct ThemeEntry {
    std::string name;        // from theme.json
    std::string path;        // the archive or folder
    bool folder = false;
    bool builtIn = false;    // shipped in data/menus/: cannot be deleted
    std::string base, author, description;
};

/// The name every inheritance chain ends in.
inline const char* kClassic = "Classic";

class ThemeSet {
public:
    /// `shipped`: the built-in themes. `user`: where install/create write.
    ThemeSet(std::string shipped, std::string user) : m_shipped(std::move(shipped)), m_dir(std::move(user)) {}
    const std::string& dir() const { return m_dir; }
    const std::string& shippedDir() const { return m_shipped; }

    /// Rescan the folder. Unreadable themes are skipped and named in problems().
    void scan();
    const std::vector<ThemeEntry>& entries() const { return m_entries; }
    const std::vector<std::string>& problems() const { return m_problems; }
    const ThemeEntry* find(const std::string& name) const;

    /// The named theme with its whole base chain folded in, parsed. False with
    /// every error in `p` -- a theme that does not parse is not applied.
    bool load(const std::string& name, Theme& out, Assets& assets, Problems& p) const;

    /// Validate an .odmenu (archive or folder) from anywhere and copy it in.
    /// A name already taken gets " (2)", " (3)"... The installed name is
    /// returned in `installedName`.
    bool install(const std::string& srcPath, std::string& installedName, Problems& p);

    /// A new theme inheriting from `from` and changing nothing yet: a folder,
    /// so it can be edited at once. The editor fills it in.
    bool create(const std::string& name, const std::string& from, std::string& err);

    /// Delete one of the player's themes. Built-in ones are refused.
    bool remove(const std::string& name, std::string& err);

    /// The newest modification time of any file in this theme or its bases,
    /// for live reload: a change to it means something was edited. 0 if the
    /// theme is unknown.
    long long stamp(const std::string& name) const;

    /// A theme name that is safe as a file name (no separators, no dots at the
    /// start) and not taken.
    std::string freeName(const std::string& wanted) const;

private:
    std::string m_shipped;
    std::string m_dir;
    std::vector<ThemeEntry> m_entries;
    std::vector<std::string> m_problems;
};

}  // namespace odmenu
