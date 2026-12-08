#include "DesktopEntry.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#if (defined(__linux__) && !defined(__ANDROID__)) || defined(__FreeBSD__) || \
    defined(__OpenBSD__) || defined(__NetBSD__)
#define OD_HAS_DESKTOP_ENTRY 1
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace od {

#if defined(OD_HAS_DESKTOP_ENTRY)
namespace {

constexpr const char* kAppId = "io.github.Pr1nted.OpenDoctrines";
constexpr const char* kMarker = "X-OpenDoctrines-Generated=true";

bool exists(const std::string& p) {
    struct stat st{};
    return ::stat(p.c_str(), &st) == 0;
}

// mkdir -p, for the one or two levels ~/.local/share may be missing.
bool makeDirs(const std::string& dir) {
    for (size_t i = 1; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == '/') {
            const std::string part = dir.substr(0, i);
            if (!exists(part) && ::mkdir(part.c_str(), 0755) != 0 && !exists(part)) return false;
        }
    }
    return true;
}

// A desktop-entry string value: backslash is the only escape it knows here.
std::string escapeValue(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else o += c;
    }
    return o;
}

// The Exec key's own quoting (Desktop Entry spec, "The Exec key"): an argument
// with a reserved character goes in double quotes, inside which " ` $ \ are
// backslashed; then the whole value is a string, so each backslash doubles
// again. % is the field-code character and is written %%.
std::string execArg(const std::string& path) {
    bool quote = false;
    for (char c : path)
        if (std::string(" \t\n\"'\\><~|&;$*?#()`").find(c) != std::string::npos) quote = true;
    std::string a;
    for (char c : path) {
        if (c == '%') { a += "%%"; continue; }
        if (quote && (c == '"' || c == '`' || c == '$' || c == '\\')) a += '\\';
        a += c;
    }
    if (quote) a = "\"" + a + "\"";
    return escapeValue(a);
}

std::string readAll(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

}  // namespace

bool ensureDesktopEntry(const std::string& exePath, const std::string& iconPath,
                        bool alreadyWritten) {
    if (exePath.empty() || exePath[0] != '/') return false;
    // Packaged: Flatpak and Snap install their own entry under this very id.
    if (std::getenv("FLATPAK_ID") || exists("/.flatpak-info") || std::getenv("SNAP")) return false;
    // A system package's entry wins; a second one beside it would list the
    // game twice in the menu.
    for (const char* sys : {"/usr/share/applications/", "/usr/local/share/applications/"})
        if (exists(std::string(sys) + kAppId + ".desktop")) return false;

    std::string dataHome;
    if (const char* x = std::getenv("XDG_DATA_HOME"); x && x[0] == '/') dataHome = x;
    else if (const char* h = std::getenv("HOME"); h && *h) dataHome = std::string(h) + "/.local/share";
    else return false;

    const std::string dir = dataHome + "/applications";
    const std::string path = dir + "/" + kAppId + ".desktop";

    const bool present = exists(path);
    if (!present && alreadyWritten) return false;   // the player removed it
    if (present && readAll(path).find(kMarker) == std::string::npos) return false;  // not ours

    std::ostringstream e;
    e << "[Desktop Entry]\n"
      << "Type=Application\n"
      << "Name=OpenDoctrines\n"
      << "GenericName=Grand Strategy Game\n"
      << "Comment=Run a country: its industry, armies, research, politics and neighbours\n"
      << "Exec=" << execArg(exePath) << "\n"
      << "Icon=" << escapeValue(iconPath) << "\n"
      << "Categories=Game;StrategyGame;\n"
      << "Terminal=false\n"
      << "StartupNotify=true\n"
      << "StartupWMClass=" << kAppId << "\n"
      << "# Written by the game for this unzipped copy. Delete it and the game\n"
      << "# will not write it again; set \"desktopEntry\": false in its config.json\n"
      << "# to stop it from the start.\n"
      << kMarker << "\n";
    const std::string text = e.str();
    if (present && readAll(path) == text) return false;

    if (!makeDirs(dir)) return false;
    // Written beside and renamed over, so a menu reading it mid-write never
    // sees half an entry.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << text;
        if (!f) { std::remove(tmp.c_str()); return false; }
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) { std::remove(tmp.c_str()); return false; }
    return true;
}
#else
bool ensureDesktopEntry(const std::string&, const std::string&, bool) { return false; }
#endif

}  // namespace od
