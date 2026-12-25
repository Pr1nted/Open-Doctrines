#include "GameUpdates.h"
#include "ReleaseSigningKey.h"
#include "util/Ed25519.h"
#include "util/Sha256.h"
#include "util/RunCurl.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

#include "miniz.h"
#include "miniz_zip.h"

#if defined(_WIN32)
// NOMINMAX before windows.h, always. Without it windows.h defines `min` and
// `max` as MACROS, and the next `std::min(100LL, ...)` in this file expands
// into something that is not valid C++ -- reported as "syntax error: ')' was
// unexpected here", pointing at a line with no obvious problem.
// WIN32_LEAN_AND_MEAN drops the GDI/USER/socket headers nothing here wants.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

std::mutex g_mutex;
std::string g_installDir;

// The one host this file will ever talk to. Release assets are served from
// objects.githubusercontent.com after a redirect, so that name is allowed too
// -- but only as a redirect target curl follows, never as a URL taken from the
// reply body.
// /releases, NOT /releases/latest, and that is the difference between an
// updater that works and one that silently never fires.
//
// GitHub's "latest" endpoint skips prereleases by design, and release-game.yml
// marks every version whose state letter is not 'r' as a prerelease -- which is
// every alpha and beta this project has ever published. So /releases/latest
// answered 404 for the entire life of the game: every copy checked for updates,
// got nothing, and reported itself up to date. v1.0.4a players could not have
// been offered v1.0.5a at all.
//
// The list endpoint returns published releases newest first and includes
// prereleases. Drafts are not returned to an unauthenticated caller, which is
// what we want: an unpublished release is not an update.
//
// ?per_page=1 because only the first element is ever read (firstReleaseObject).
// Without it GitHub sends thirty releases, notes and asset lists included: 1.07
// MB on every launch in Dec 2026 to read one version number, and growing with
// each release, toward the 4 MB cap below that would have failed the check.
// One release, gzipped (see fetchToFile), is about 11 KB.
constexpr const char* kApiLatest =
    "https://api.github.com/repos/Pr1nted/Open-Doctrines/releases?per_page=1";
// Likewise: the /releases/latest PAGE 404s when every release is a prerelease.
constexpr const char* kReleasePage =
    "https://github.com/Pr1nted/Open-Doctrines/releases";

// ------------------------------------------------------------ subprocess ---


// Fetches a URL to a file. -f turns an HTTP error into a failure rather than a
// body we would go on to parse; --proto/--proto-redir keep every hop https,
// including after a redirect to the asset CDN.
bool fetchToFile(const std::string& url, const std::string& dest,
                 long long maxBytes, long long expectedSize = 0,
                 std::atomic<int>* percent = nullptr, bool gzip = false) {
    std::error_code ec;
    fs::remove(dest, ec);
    std::vector<std::string> args = {
        "-fsSL",
        "--max-time", "300",
        "--max-filesize", std::to_string(maxBytes),
        "--proto", "=https",
        "--proto-redir", "=https",
        "-A", "OpenDoctrines-update-check",
        "-H", "Accept: application/vnd.github+json",
        "-o", dest,
        url,
    };
    // curl asks for no compression unless told to. JSON gzips ~12x; the
    // release zips are already compressed, so only the API call asks.
    if (gzip) args.insert(args.begin() + 1, "--compressed");
    if (!odproc::runCurl(args, expectedSize, percent, dest)) { fs::remove(dest, ec); return false; }
    return fs::exists(dest, ec);
}

std::string readFile(const std::string& path, size_t cap) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::string s((std::istreambuf_iterator<char>(f)),
                  std::istreambuf_iterator<char>());
    if (s.size() > cap) s.resize(cap);
    return s;
}

// Pulls one JSON string value out of untrusted text. Deliberately a small hand
// parser rather than the JSON library: what is wanted is a handful of short
// strings, and a full parser here would be more attack surface for no gain.
std::string jsonString(const std::string& body, size_t from, const char* key,
                       size_t maxLen, size_t* endedAt = nullptr) {
    std::string needle = std::string("\"") + key + "\"";
    size_t k = body.find(needle, from);
    if (k == std::string::npos) return {};
    size_t colon = body.find(':', k + needle.size());
    if (colon == std::string::npos) return {};
    size_t q1 = body.find('"', colon);
    if (q1 == std::string::npos) return {};
    // Stop at the closing quote, honouring backslash escapes so a value
    // containing \" does not end the string early.
    size_t q2 = q1 + 1;
    while (q2 < body.size() && body[q2] != '"') q2 += (body[q2] == '\\') ? 2 : 1;
    if (q2 >= body.size() || q2 - q1 - 1 > maxLen) return {};
    if (endedAt) *endedAt = q2;
    return body.substr(q1 + 1, q2 - q1 - 1);
}

long long jsonNumber(const std::string& body, size_t from, const char* key) {
    std::string needle = std::string("\"") + key + "\"";
    size_t k = body.find(needle, from);
    if (k == std::string::npos) return 0;
    size_t colon = body.find(':', k + needle.size());
    if (colon == std::string::npos) return 0;
    return strtoll(body.c_str() + colon + 1, nullptr, 10);
}

// A path taken from a zip is hostile until proven otherwise: an entry named
// "../../.bashrc" must not escape the directory being extracted into.
bool safeRelPath(const std::string& name, std::string& out) {
    if (name.empty() || name.size() > 512) return false;
    if (name[0] == '/' || name[0] == '\\') return false;
    if (name.find('\\') != std::string::npos) return false;   // no Windows separators
    if (name.size() > 1 && name[1] == ':') return false;      // no drive letters
    std::vector<std::string> parts;
    size_t i = 0;
    while (i <= name.size()) {
        size_t j = name.find('/', i);
        std::string seg = name.substr(i, j == std::string::npos ? std::string::npos : j - i);
        if (seg == "..") return false;
        if (!seg.empty() && seg != ".") parts.push_back(seg);
        if (j == std::string::npos) break;
        i = j + 1;
    }
    if (parts.empty()) return false;
    // Every release zip wraps its contents in one folder named after the
    // artifact. Strip it so the staged tree matches the install layout.
    parts.erase(parts.begin());
    if (parts.empty()) return false;
    out.clear();
    for (size_t p = 0; p < parts.size(); ++p)
        out += (p ? "/" : "") + parts[p];
    return true;
}

bool extractZip(const std::string& zipPath, const std::string& into,
                std::string& error) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, zipPath.c_str(), 0)) {
        error = "the downloaded archive could not be opened";
        return false;
    }
    struct Closer { mz_zip_archive* z; ~Closer() { mz_zip_reader_end(z); } } closer{&zip};

    mz_uint n = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < n; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) {
            error = "the downloaded archive is damaged";
            return false;
        }
        std::string rel;
        if (!safeRelPath(st.m_filename, rel)) {
            if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
            error = std::string("the archive contains an unsafe path: ") + st.m_filename;
            return false;
        }
        fs::path dst = fs::path(into) / rel;
        if (mz_zip_reader_is_file_a_directory(&zip, i)) {
            std::error_code ec; fs::create_directories(dst, ec);
            continue;
        }
        std::error_code ec;
        fs::create_directories(dst.parent_path(), ec);
        if (!mz_zip_reader_extract_to_file(&zip, i, dst.string().c_str(), 0)) {
            error = "the archive could not be unpacked";
            return false;
        }
    }
    return true;
}

}  // namespace

// -------------------------------------------------------------- version ----

bool GameVersion::parse(const std::string& text, GameVersion& out) {
    // Mirrors odver.py's _RE exactly: digits.digits.digits, one of a/b/r/s,
    // then an optional counter. No leading "v", no missing state letter.
    size_t i = 0;
    auto number = [&](int& dst) {
        size_t start = i;
        while (i < text.size() && isdigit((unsigned char)text[i])) i++;
        if (i == start || i - start > 9) return false;
        dst = atoi(text.substr(start, i - start).c_str());
        return true;
    };
    GameVersion v;
    if (!number(v.major)) return false;
    if (i >= text.size() || text[i++] != '.') return false;
    if (!number(v.minor)) return false;
    if (i >= text.size() || text[i++] != '.') return false;
    if (!number(v.patch)) return false;
    if (i >= text.size()) return false;
    char s = text[i++];
    if (s != 'a' && s != 'b' && s != 'r' && s != 's') return false;
    v.state = s;
    if (i < text.size()) {
        // Only a snapshot carries a counter; trailing digits on any other
        // state mean this is not a version we understand.
        if (s != 's') return false;
        int c = 0;
        if (!number(c)) return false;
        v.counter = c;
    }
    if (i != text.size()) return false;
    out = v;
    return true;
}

int GameVersion::compare(const GameVersion& a, const GameVersion& b) {
    // The rank in odver.Version.sort_key(). A snapshot sorts BEFORE the plain
    // version it hangs off, because 1.0.2s3 is work toward 1.0.2 rather than
    // past it; among the rest alpha < beta < release.
    auto rank = [](char s) { return s == 's' ? 0 : s == 'a' ? 1 : s == 'b' ? 2 : 3; };
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    int ra = rank(a.state), rb = rank(b.state);
    if (ra != rb) return ra < rb ? -1 : 1;
    if (a.counter != b.counter) return a.counter < b.counter ? -1 : 1;
    return 0;
}

std::string GameVersion::str() const {
    char buf[64];
    if (state == 's') snprintf(buf, sizeof buf, "%d.%d.%d s%d", major, minor, patch, counter);
    else              snprintf(buf, sizeof buf, "%d.%d.%d%c", major, minor, patch, state);
    std::string s(buf);
    s.erase(std::remove(s.begin(), s.end(), ' '), s.end());
    return s;
}

// --------------------------------------------------------------- helpers ---

std::string GameUpdates::sha256Hex(const std::string& bytes) {
    return ::sha256Hex(bytes);
}

// ── THE ASSET THIS BUILD IS, BY OPERATING SYSTEM AND ARCHITECTURE ──
//
// This used to name the OS and assume the architecture: every Windows build
// asked for windows-x64, and everything that was not Windows or macOS asked for
// linux-x64. That was already wrong before 32-bit and Arm Windows existed -- a
// Linux arm64 player who accepted an update had the x86-64 build installed over
// a working game, and FreeBSD and OpenBSD fell into the same branch and would
// have fetched a LINUX binary.
//
// Each name here must equal a release artifact's basename exactly (parseRelease
// matches `<key>.zip`). A platform with no artifact gets a key that can match
// nothing, so beginUpdate() reports "no download for ..." instead of installing
// the nearest-looking file -- the safe failure the updater already has.
std::string GameUpdates::platformKey() {
#if defined(_WIN32)
  #if defined(_M_ARM64) || defined(__aarch64__)
    return "OpenDoctrines-windows-arm64";
  #elif defined(_M_X64) || defined(__x86_64__)
    return "OpenDoctrines-windows-x64";
  #elif defined(_M_IX86) || defined(__i386__)
    return "OpenDoctrines-windows-x86";
  #else
    return "OpenDoctrines-windows-unknown";
  #endif
#elif defined(__APPLE__)
  #if defined(__aarch64__)
    return "OpenDoctrines-macos-arm64";
  #else
    return "OpenDoctrines-macos-x64";
  #endif
#elif defined(__ANDROID__)
    // An APK is replaced by reinstalling it, never by unpacking a zip over it.
    return "OpenDoctrines-android-none";
#elif defined(__riscos)
    // The RISC OS application zip: no network on this build, no self-update.
    return "OpenDoctrines-riscos-arm";
#elif defined(__3DS__)
    // The 3DS homebrew zip, as the Wii's below: no network, no self-update.
    return "OpenDoctrines-3ds-arm";
#elif defined(__wii__)
    // The Wii homebrew zip. Named so the release and this key agree; there is
    // no network on this build, so check() never asks (see canSelfInstall).
    return "OpenDoctrines-wii-ppc";
#elif defined(__DJGPP__)
    // DOS. Named so the release and this key agree (check_release_names.py);
    // the DOS build has no network, so check() never gets as far as asking.
    return "OpenDoctrines-dos-x86";
#elif defined(__vita__)
    // As the APK: a .vpk is installed by VitaShell, never unpacked over the
    // game's own folder (app0: is read-only), so no zip is the update.
    return "OpenDoctrines-vita-none";
#elif defined(__linux__) && defined(OD_GLES)
  // The Raspberry Pi OS build (OpenGL ES, OD_GLES): it updates to itself, not
  // to the desktop-GL Linux build of the same CPU, which a Pi cannot draw.
  #if defined(__aarch64__)
    return "OpenDoctrines-raspios-arm64";
  #elif defined(__arm__)
    return "OpenDoctrines-raspios-armhf";
  #else
    return "OpenDoctrines-raspios-unknown";
  #endif
#elif defined(__linux__)
  #if defined(__x86_64__)
    return "OpenDoctrines-linux-x64";
  #elif defined(__aarch64__)
    return "OpenDoctrines-linux-arm64";
  #elif defined(__i386__)
    return "OpenDoctrines-linux-x86";
  #elif defined(__arm__)
    return "OpenDoctrines-linux-armv7";
  #elif defined(__riscv) && __riscv_xlen == 64
    return "OpenDoctrines-linux-riscv64";
  #else
    return "OpenDoctrines-linux-unknown";
  #endif
#elif defined(__FreeBSD__)
  #if defined(__x86_64__)
    return "OpenDoctrines-freebsd-amd64";
  #elif defined(__aarch64__)
    return "OpenDoctrines-freebsd-arm64";
  #else
    return "OpenDoctrines-freebsd-unknown";
  #endif
#elif defined(__OpenBSD__)
  #if defined(__x86_64__)
    return "OpenDoctrines-openbsd-amd64";
  #elif defined(__aarch64__)
    return "OpenDoctrines-openbsd-arm64";
  #else
    return "OpenDoctrines-openbsd-unknown";
  #endif
#elif defined(__NetBSD__)
  #if defined(__x86_64__)
    return "OpenDoctrines-netbsd-amd64";
  #elif defined(__aarch64__)
    return "OpenDoctrines-netbsd-arm64";
  #else
    return "OpenDoctrines-netbsd-unknown";
  #endif
#elif defined(__sun)
  // illumos (OpenIndiana, OmniOS). x86-64 only: no illumos distribution ships
  // for anything else that could run the game.
  #if defined(__x86_64__)
    return "OpenDoctrines-illumos-amd64";
  #else
    return "OpenDoctrines-illumos-unknown";
  #endif
#elif defined(__HAIKU__)
  // x86-64 only: Haiku's 32-bit build is the gcc2 hybrid, which cannot build
  // C++20, and its Arm and RISC-V ports are not yet releases.
  #if defined(__x86_64__)
    return "OpenDoctrines-haiku-x64";
  #else
    return "OpenDoctrines-haiku-unknown";
  #endif
#elif defined(__serenity__)
  // x86-64 only: the one architecture this build is made and tested on.
  #if defined(__x86_64__)
    return "OpenDoctrines-serenity-x64";
  #else
    return "OpenDoctrines-serenity-unknown";
  #endif
#else
    return "OpenDoctrines-unknown";
#endif
}

bool GameUpdates::managedInstall() {
    // Started by Unifico: the launcher installs versions side by side and
    // switches between them, so a game that replaced its own files would be
    // fighting the thing that started it. Unifico also writes MANAGED into
    // every install it makes; the variable covers an install it adopted.
    if (const char* l = std::getenv("OD_LAUNCHER"); l && std::strcmp(l, "unifico") == 0) return true;
    std::error_code ec;
    return fs::exists(fs::path(installDir()) / "MANAGED", ec);
}

bool GameUpdates::canSelfInstall() {
#if defined(__EMSCRIPTEN__)
    // Nothing to install into. The page is the install; a reload is the
    // update. check() returns before it can ever reach Stage::Available, so
    // this is belt and braces rather than the thing doing the work.
    return false;
#elif defined(__APPLE__)
    return false;   // unnotarized replacement would not launch; see the header
#elif defined(__vita__)
    return false;   // app0: is read-only; a new .vpk is installed by VitaShell
#elif defined(__DJGPP__) || defined(__wii__) || defined(__3DS__) || defined(__riscos)
    return false;   // no network to fetch with; a new zip is the update
#else
    // Checked before returning true, not after: an installer-managed copy must
    // not be told it can replace its own files, whatever the platform allows.
    return !managedInstall();
#endif
}

bool GameUpdates::isReleaseHostUrl(const std::string& url) {
    static const char* kHosts[] = {
        "https://api.github.com/",
        "https://github.com/",
        "https://objects.githubusercontent.com/",
        "https://release-assets.githubusercontent.com/",
    };
    if (url.size() > 1024) return false;
    // Anything outside printable ASCII, or that could confuse a URL parser
    // into reading a different host, is refused outright.
    for (unsigned char c : url)
        if (c < 0x21 || c > 0x7E || strchr("\"'`\\<>|;&$(){}[]^", c)) return false;
    if (url.find('@') != std::string::npos) return false;   // no user@host trickery
    for (const char* h : kHosts)
        if (url.rfind(h, 0) == 0) return true;
    return false;
}

// ---------------------------------------------------------------- parsing --

// The newest release, as a document of its own.
//
// /releases returns an ARRAY. Everything below reads ONE release by scanning
// forward for field names, and letting that loose on an array would not merely
// be untidy -- it would pair a new version number with an old download. The tag
// is taken from the first release, but the asset walk stops at the first
// matching name anywhere in the body, so a newest release that happens to lack
// this platform's zip would hand back the PREVIOUS release's asset under the
// newest release's version. The player would be told 1.0.5a and given 1.0.4a.
//
// So the first element is cut out and parsed alone. Brace counting, with string
// and escape awareness, because a release body is player-written text and may
// contain braces and quotes.
//
// A bare object (a single release, which is what /releases/latest used to
// return, and what the tests hand in) is returned unchanged.
static std::string firstReleaseObject(const std::string& body) {
    size_t i = body.find_first_not_of(" \t\r\n");
    if (i == std::string::npos) return {};
    if (body[i] != '[') return body;

    size_t start = body.find('{', i);
    if (start == std::string::npos) return {};   // [] -- no releases at all
    int depth = 0;
    bool inStr = false, esc = false;
    for (size_t p = start; p < body.size(); ++p) {
        const char c = body[p];
        if (esc)          { esc = false; continue; }
        if (inStr)        { if (c == '\\') esc = true; else if (c == '"') inStr = false; continue; }
        if (c == '"')     { inStr = true; continue; }
        if (c == '{')     { ++depth; }
        else if (c == '}' && --depth == 0) return body.substr(start, p - start + 1);
    }
    return {};   // truncated or unbalanced: no release rather than a wrong one
}

bool GameUpdates::parseRelease(const std::string& raw, const std::string& platform,
                               Status& out) {
    if (raw.empty() || raw.size() > 4u * 1024 * 1024) return false;

    const std::string body = firstReleaseObject(raw);
    if (body.empty()) return false;

    std::string tag = jsonString(body, 0, "tag_name", 32);
    if (tag.empty()) return false;
    if (tag[0] == 'v' || tag[0] == 'V') tag.erase(0, 1);
    GameVersion parsed;
    if (!GameVersion::parse(tag, parsed)) return false;   // not a version, not an update
    out.latest = tag;

    std::string page = jsonString(body, 0, "html_url", 512);
    out.pageUrl = isReleaseHostUrl(page) ? page : kReleasePage;

    std::string notes = jsonString(body, 0, "body", 4000);
    // The notes are drawn as plain text in a panel; strip the escapes GitHub
    // sends rather than displaying them raw.
    std::string clean;
    for (size_t i = 0; i < notes.size() && clean.size() < 600; ++i) {
        if (notes[i] == '\\' && i + 1 < notes.size()) {
            char n = notes[++i];
            if (n == 'n' || n == 'r') clean += '\n';
            else if (n == 't') clean += ' ';
            else if (n == '"' || n == '\\' || n == '/') clean += n;
            // Anything else (\u escapes included) is dropped rather than
            // half-decoded into something that draws oddly.
            continue;
        }
        unsigned char c = (unsigned char)notes[i];
        clean += (c >= 0x20 && c < 0x7F) ? (char)c : ' ';
    }
    out.notes = clean;

    // Walk the assets array looking for this platform's archive. Scanning for
    // the name and then reading the fields that follow it keeps this to one
    // pass without modelling the whole document.
    const std::string want = platform + ".zip";
    size_t at = 0;
    while (true) {
        size_t nameEnd = 0;
        std::string name = jsonString(body, at, "name", 128, &nameEnd);
        if (name.empty()) break;
        at = nameEnd;
        if (name != want) continue;
        std::string url = jsonString(body, at, "browser_download_url", 1024);
        if (!isReleaseHostUrl(url)) break;      // present but not on our host: refuse it
        out.assetUrl  = url;
        out.assetSize = jsonNumber(body, at, "size");
        std::string digest = jsonString(body, at, "digest", 128);
        const std::string prefix = "sha256:";
        if (digest.rfind(prefix, 0) == 0) {
            std::string hex = digest.substr(prefix.size());
            bool ok = hex.size() == 64;
            for (char c : hex) ok = ok && isxdigit((unsigned char)c);
            if (ok) out.sha256 = hex;
        }
        break;
    }

    // The signed manifest and its signature, if this release carries them (every
    // release from the first signed one on does; see tools/sign_release.py). Both
    // are named assets on the same release, fetched and checked before any
    // self-install. A separate scan per name so order in the array does not
    // matter.
    auto findAssetUrl = [&](const char* wantName) -> std::string {
        size_t p = 0;
        while (true) {
            size_t nameEnd = 0;
            std::string name = jsonString(body, p, "name", 128, &nameEnd);
            if (name.empty()) return {};
            p = nameEnd;
            if (name != wantName) continue;
            std::string url = jsonString(body, p, "browser_download_url", 1024);
            return isReleaseHostUrl(url) ? url : std::string();
        }
    };
    out.manifestUrl    = findAssetUrl("release.manifest");
    out.manifestSigUrl = findAssetUrl("release.manifest.sig");
    return true;
}

bool GameUpdates::releaseKeyPinned() {
    for (unsigned char b : kReleaseSigningPublicKey)
        if (b != 0) return true;
    return false;
}

std::string GameUpdates::verifiedAssetSha(const std::string& manifest,
                                          const std::string& sig,
                                          const std::string& version,
                                          const std::string& assetName) {
    return verifiedAssetShaWithKey(manifest, sig, version, assetName,
                                   kReleaseSigningPublicKey);
}

std::string GameUpdates::verifiedAssetShaWithKey(const std::string& manifest,
                                                 const std::string& sig,
                                                 const std::string& version,
                                                 const std::string& assetName,
                                                 const uint8_t pub[32]) {
    // The signature is 64 raw bytes over the manifest's exact bytes.
    if (sig.size() != 64) return {};
    if (!ed25519Verify(reinterpret_cast<const uint8_t*>(sig.data()),
                       reinterpret_cast<const uint8_t*>(manifest.data()),
                       manifest.size(), pub))
        return {};

    // Verified: now read it. Line 1 is the format magic, line 2 "version X",
    // then "<assetName> <64 hex>" lines. Must name THIS release's version, so a
    // valid manifest for a different release cannot be replayed onto this one.
    std::istringstream in(manifest);
    std::string line;
    if (!std::getline(in, line) || line != "opendoctrines-release v1") return {};
    if (!std::getline(in, line) || line != "version " + version) return {};
    while (std::getline(in, line)) {
        size_t sp = line.find(' ');
        if (sp == std::string::npos) continue;
        if (line.substr(0, sp) != assetName) continue;
        std::string hex = line.substr(sp + 1);
        if (hex.size() != 64) return {};
        for (char c : hex) if (!isxdigit((unsigned char)c)) return {};
        return hex;
    }
    return {};
}

// -------------------------------------------------------------- installing --

bool GameUpdates::installOver(const std::string& staged, const std::string& install,
                              const std::string& skipName, std::string& error) {
    std::error_code ec;
    if (!fs::is_directory(staged, ec)) { error = "nothing was unpacked"; return false; }

    for (auto it = fs::recursive_directory_iterator(staged, ec);
         it != fs::recursive_directory_iterator(); ++it) {
        if (ec) { error = "the unpacked update could not be read"; return false; }
        const fs::path& src = it->path();
        fs::path rel = fs::relative(src, staged, ec);
        if (ec) { error = "the unpacked update could not be read"; return false; }
        fs::path dst = fs::path(install) / rel;

        if (fs::is_directory(src, ec)) {
            fs::create_directories(dst, ec);
            continue;
        }
        // The running binary cannot be overwritten in place; the caller
        // displaces it first and copies it separately.
        if (rel.string() == skipName) continue;

        fs::create_directories(dst.parent_path(), ec);
        // copy_options::overwrite_existing, and nothing else: this loop only
        // ever writes files the release contains. It never removes anything,
        // so a save, a custom map, a mod or a config file in the install
        // cannot be destroyed by an update.
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            error = "could not replace " + rel.string() + " (" + ec.message() + ")";
            return false;
        }
    }
    return true;
}

void GameUpdates::setInstallDir(const std::string& dir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_installDir = dir;
}

std::string GameUpdates::installDir() {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_installDir.empty()) return g_installDir;
    }
    std::error_code ec;
    fs::path here = fs::current_path(ec);
    return ec ? std::string(".") : here.string();
}

void GameUpdates::cleanUpAfterUpdate() {
    std::error_code ec;
    fs::path root = installDir();
    fs::remove_all(root / ".od-update", ec);
    // The binary an earlier update displaced. Nothing is running from it now.
    for (auto& name : {"OpenDoctrines.old", "OpenDoctrines.exe.old"})
        fs::remove(root / name, ec);
}

// ---------------------------------------------------------------- driving --

GameUpdates& GameUpdates::get() {
    static GameUpdates u;
    return u;
}

GameUpdates::Status GameUpdates::status() const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return m_status;
}

void GameUpdates::setStatus(const Status& s) {
    std::lock_guard<std::mutex> lock(g_mutex);
    m_status = s;
}

bool GameUpdates::updateAvailable() const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return m_status.stage == Stage::Available ||
           m_status.stage == Stage::Downloading ||
           m_status.stage == Stage::Installing ||
           m_status.stage == Stage::Restart;
}

bool GameUpdates::busy() const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return m_status.stage == Stage::Checking ||
           m_status.stage == Stage::Downloading ||
           m_status.stage == Stage::Installing;
}

void GameUpdates::check(bool enabled) {
    // The gate, in the code that would do the work rather than only in the
    // caller: with the setting off nothing here reaches the network.
    if (!enabled) return;

    // The web build has no update to install and no way to install it: the
    // page IS the install, and reloading it is the update. Everything below
    // this line would be work toward an outcome that cannot happen.
    //
    // It also cannot RUN there. The emscripten build is single-threaded
    // (-sASYNCIFY, no -pthread) and compiled without exceptions, so the
    // std::thread below does not fail gracefully -- it throws system_error
    // "thread constructor failed", which in -fno-exceptions mode is an
    // immediate abort(). The game reached the main menu and died on the first
    // frame that drew it, because that frame is what calls this.
    //
    // DOS likewise: no threads, and no network to ask over.
#if defined(__EMSCRIPTEN__) || defined(OD_NO_THREADS)
    return;
#else
    if (m_asked.exchange(true)) return;    // once per session

    Status s; s.stage = Stage::Checking;
    setStatus(s);

    std::thread([this]() {
        std::error_code ec;
        fs::path tmp = fs::temp_directory_path(ec) / "od-release-check.json";
        Status out;
        // Uncompressed if that fails: a curl built without zlib refuses
        // --compressed outright, and the check must not depend on it.
        if (!fetchToFile(kApiLatest, tmp.string(), 4u * 1024 * 1024, 0, nullptr, true) &&
            !fetchToFile(kApiLatest, tmp.string(), 4u * 1024 * 1024)) {
            out.stage = Stage::Failed;
            out.error = "could not reach the release server";
            setStatus(out);
            return;
        }
        std::string body = readFile(tmp.string(), 4u * 1024 * 1024);
        fs::remove(tmp, ec);

        if (!parseRelease(body, platformKey(), out)) {
            out.stage = Stage::Failed;
            out.error = "the release server did not report a version";
            setStatus(out);
            return;
        }

        GameVersion have, latest;
        if (!GameVersion::parse(OD_VERSION_STRING, have) ||
            !GameVersion::parse(out.latest, latest)) {
            out.stage = Stage::Failed;
            out.error = "could not compare versions";
            setStatus(out);
            return;
        }
        out.stage = GameVersion::compare(have, latest) < 0 ? Stage::Available
                                                           : Stage::UpToDate;
        setStatus(out);
    }).detach();
#endif
}

void GameUpdates::beginUpdate() {
    Status s = status();
    if (s.stage != Stage::Available) return;

    // A managed install is a different answer from macOS's, and the player
    // needs the different one. On macOS "we opened the release page" is
    // actionable: download it, drag it across. Telling a Flatpak or .deb user
    // the same thing invites them to install a second, unmanaged copy beside
    // the one their package manager owns.
    if (managedInstall()) {
        s.stage = Stage::Managed;
        setStatus(s);
        return;
    }
    if (!canSelfInstall()) {
        // macOS. Hand off to the browser and say so; see the header for why
        // this platform does not install its own update.
        s.stage = Stage::OpenedPage;
        setStatus(s);
        return;
    }
    if (s.assetUrl.empty()) {
        s.stage = Stage::Failed;
        s.error = "this release has no download for " + platformKey();
        setStatus(s);
        return;
    }
    s.stage = Stage::Downloading;
    s.percent = 0;
    setStatus(s);
#if defined(OD_NO_THREADS) || defined(__EMSCRIPTEN__)
    runUpdate();   // fails at once: see below
#else
    std::thread([this]() { runUpdate(); }).detach();
#endif
}

void GameUpdates::runUpdate() {
#if defined(OD_NO_THREADS) || defined(__EMSCRIPTEN__)
    // Never reached: check() finds nothing to update to without a network,
    // and a browser is updated by its page, not by this (canSelfInstall()).
    // Shut out at compile time all the same -- the body starts two threads,
    // which abort the web build (tools/check_threads.py).
    Status s = status();
    s.stage = Stage::Failed;
    s.error = "this build cannot download updates";
    setStatus(s);
#else
    Status s = status();
    std::error_code ec;

    // Staged inside the install so the final move is a rename on one
    // filesystem rather than a copy across two.
    fs::path root = installDir();
    fs::path work = root / ".od-update";
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);
    if (ec) {
        s.stage = Stage::Failed;
        s.error = "could not write next to the game; is it installed somewhere writable?";
        setStatus(s);
        return;
    }

    fs::path zip = work / "update.zip";
    std::atomic<int> pct{0};
    std::thread progress([this, &pct]() {
        // Mirrors the download counter into the status the menu reads.
        for (;;) {
            Status cur = status();
            if (cur.stage != Stage::Downloading) return;
            int p = pct.load();
            if (p != cur.percent) { cur.percent = p; setStatus(cur); }
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
        }
    });

    bool got = fetchToFile(s.assetUrl, zip.string(), 512u * 1024 * 1024,
                           s.assetSize, &pct);
    s = status();
    s.stage = Stage::Installing;
    setStatus(s);
    progress.join();

    if (!got) {
        s.stage = Stage::Failed;
        s.error = "the download did not finish";
        setStatus(s);
        fs::remove_all(work, ec);
        return;
    }

    // Provenance, not just integrity. When a signing key is compiled in, the
    // archive must match a SHA-256 the OFFLINE key signed -- not the digest the
    // API reported over the same connection as the file, which a compromised
    // host could swap along with the asset. A release that is unsigned, or whose
    // signature does not verify, is refused and the player is sent to the release
    // page to install by hand; refusing the unsigned case (rather than falling
    // back to the weaker check) is what stops an attacker from simply stripping
    // the signature. A fork with no key compiled in keeps the integrity-only
    // check, which still catches a truncated download.
    {
        std::string bytes = readFile(zip.string(), 512u * 1024 * 1024);
        const std::string assetName = platformKey() + ".zip";

        if (releaseKeyPinned()) {
            std::string manifest, sig;
            if (!s.manifestUrl.empty() && !s.manifestSigUrl.empty()) {
                fs::path manPath = work / "release.manifest";
                fs::path sigPath = work / "release.manifest.sig";
                if (fetchToFile(s.manifestUrl, manPath.string(), 1024 * 1024))
                    manifest = readFile(manPath.string(), 1024 * 1024);
                if (fetchToFile(s.manifestSigUrl, sigPath.string(), 4096))
                    sig = readFile(sigPath.string(), 4096);
            }
            std::string signedSha = verifiedAssetSha(manifest, sig, s.latest, assetName);
            if (signedSha.empty() || sha256Hex(bytes) != signedSha) {
                s.stage = Stage::Failed;
                s.error = manifest.empty()
                    ? "this release is not signed; install it from the release page"
                    : "the update could not be verified and was discarded";
                setStatus(s);
                fs::remove_all(work, ec);
                return;
            }
        } else if (!s.sha256.empty()) {
            if (sha256Hex(bytes) != s.sha256) {
                s.stage = Stage::Failed;
                s.error = "the download did not match its checksum and was discarded";
                setStatus(s);
                fs::remove_all(work, ec);
                return;
            }
        }
    }

    fs::path staged = work / "staged";
    fs::create_directories(staged, ec);
    std::string err;
    if (!extractZip(zip.string(), staged.string(), err)) {
        s.stage = Stage::Failed;
        s.error = err;
        setStatus(s);
        fs::remove_all(work, ec);
        return;
    }

#if defined(_WIN32)
    const std::string binName = "OpenDoctrines.exe";
#else
    const std::string binName = "OpenDoctrines";
#endif

    // Refuse to install something that does not look like the game. Without
    // this, an archive that unpacked to nothing would "succeed" and leave the
    // player told to restart into an unchanged install.
    if (!fs::exists(staged / binName, ec) || !fs::is_directory(staged / "data", ec)) {
        s.stage = Stage::Failed;
        s.error = "the download did not contain a complete copy of the game";
        setStatus(s);
        fs::remove_all(work, ec);
        return;
    }

    if (!installOver(staged.string(), root.string(), binName, err)) {
        s.stage = Stage::Failed;
        s.error = err;
        setStatus(s);
        fs::remove_all(work, ec);
        return;
    }

    // The running binary, last and separately. It cannot be overwritten while
    // it runs, but it CAN be renamed on both Windows and Linux -- the running
    // process keeps the file it was launched from. If the rename works and the
    // copy then fails, the old binary is moved back so the install still
    // starts.
    fs::path live = root / binName;
    fs::path old  = root / (binName + ".old");
    fs::remove(old, ec);
    fs::rename(live, old, ec);
    if (ec) {
        s.stage = Stage::Failed;
        s.error = "could not replace the game itself (" + ec.message() + ")";
        setStatus(s);
        fs::remove_all(work, ec);
        return;
    }
    fs::copy_file(staged / binName, live, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        std::error_code back;
        fs::rename(old, live, back);          // put it back; a failed update
        s.stage = Stage::Failed;              // must not cost the player the game
        s.error = "could not replace the game itself (" + ec.message() + ")";
        setStatus(s);
        fs::remove_all(work, ec);
        return;
    }
#if !defined(_WIN32)
    fs::permissions(live, fs::perms::owner_all | fs::perms::group_read |
                          fs::perms::group_exec | fs::perms::others_read |
                          fs::perms::others_exec, ec);
#endif

    fs::remove_all(work, ec);
    s = status();
    s.stage = Stage::Restart;
    s.percent = 100;
    setStatus(s);
#endif
}
