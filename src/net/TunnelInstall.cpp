// Fetching cloudflared, verified, on request. See the notes in Tunnel.h --
// this is the most dangerous thing the game does and the comments there are
// the reasoning, not decoration.

#include "Tunnel.h"

#include "HttpClient.h"
#include "util/Sha256.h"
#include "util/InstalledFiles.h"
#include "util/RunCurl.h"
#include "ToolRelease.h"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
// readFile() below builds a std::stringstream. Every other platform's
// <fstream> or <filesystem> drags <sstream> in behind it; OpenBSD's libc++
// does not, so this was the one compile error in the whole game there.
#include <sstream>
#include <thread>

#if !defined(__EMSCRIPTEN__) && !defined(_WIN32)
  #include <sys/stat.h>
  #include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

// THE ONLY PLACE A DOWNLOAD CAN COME FROM. Hard-coded, https, and no part of
// it is ever taken from a reply -- a URL read out of downloaded JSON is a URL
// somebody else chose.
const char* kReleaseApi =
    "https://api.github.com/repos/cloudflare/cloudflared/releases/latest";
const char* kAllowedAssetHost = "https://github.com/cloudflare/cloudflared/releases/download/";

/** A cloudflared release is tens of megabytes; anything larger is not one. */
constexpr long long kMaxAssetBytes = 120LL * 1024 * 1024;

/** The asset this platform needs, and whether it arrives inside an archive. */
struct PlatformAsset {
    const char* name = nullptr;
    bool        archived = false;   // .tgz that must be unpacked
};

// BY ARCHITECTURE, NOT JUST BY SYSTEM. This chose amd64 for every Linux that
// was not aarch64 and for every Windows, so a 32-bit or Arm player would have
// downloaded a tunnel binary their machine cannot execute -- and found out only
// when hosting failed. The names are cloudflared's own release assets (checked
// against release 2026.9.3). A platform cloudflared does not build for gets
// nullptr, which the caller already reports as "no tunnel helper here".
PlatformAsset platformAsset() {
#if defined(__APPLE__)
  #if defined(__aarch64__) || defined(__arm64__)
    return {"cloudflared-darwin-arm64.tgz", true};
  #else
    return {"cloudflared-darwin-amd64.tgz", true};
  #endif
#elif defined(__linux__)
  #if defined(__x86_64__)
    return {"cloudflared-linux-amd64", false};
  #elif defined(__aarch64__)
    return {"cloudflared-linux-arm64", false};
  #elif defined(__i386__)
    return {"cloudflared-linux-386", false};
  #elif defined(__arm__) && defined(__ARM_PCS_VFP)
    return {"cloudflared-linux-armhf", false};   // hard-float: armv7 distributions
  #elif defined(__arm__)
    return {"cloudflared-linux-arm", false};
  #else
    return {nullptr, false};                      // riscv64 and others: none built
  #endif
#elif defined(_WIN32)
  #if defined(_M_X64) || defined(__x86_64__)
    return {"cloudflared-windows-amd64.exe", false};
  #elif defined(_M_IX86) || defined(__i386__)
    return {"cloudflared-windows-386.exe", false};
  #elif defined(_M_ARM64) || defined(__aarch64__)
    // No Arm build exists. The 32-bit x86 one runs under the emulation every
    // Windows-on-Arm release has (x64 emulation is Windows 11 only).
    return {"cloudflared-windows-386.exe", false};
  #else
    return {nullptr, false};
  #endif
#else
    return {nullptr, false};
#endif
}

const char* binaryName() {
#ifdef _WIN32
    return "cloudflared.exe";
#else
    return "cloudflared";
#endif
}

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}  // namespace

struct TunnelInstaller::Impl {
    mutable std::mutex  mutex;
    TunnelInstallStatus status;
    std::thread         worker;
    std::atomic<bool>   running{false};

    void set(TunnelInstallStatus::Phase p, const std::string& msg, int pct = -1,
             long long size = -1) {
        std::lock_guard<std::mutex> lock(mutex);
        status.phase = p;
        status.message = msg;
        if (pct >= 0) status.percent = pct;
        if (size >= 0) status.sizeBytes = size;
    }
};

TunnelInstaller::TunnelInstaller() : m_impl(std::make_unique<Impl>()) {}
TunnelInstaller::~TunnelInstaller() { shutdown(); }

bool TunnelInstaller::supported() { return platformAsset().name != nullptr; }

std::string TunnelInstaller::describe() {
    const PlatformAsset a = platformAsset();
    if (!a.name) {
        return "There is no cloudflared build this game knows how to install for "
               "this system. Installing it by hand still works.";
    }
    return std::string("Downloads ") + a.name + " (around 20-55 MB) from "
           "Cloudflare's official releases on GitHub, checks it against the "
           "SHA-256 GitHub publishes for it, and puts it beside the game's data. "
           "Nothing is installed system-wide and no administrator rights are "
           "asked for. It is only ever run to open a tunnel you asked for.";
}

std::string TunnelInstaller::installedPath(const std::string& toolsDir) {
    const fs::path p = fs::path(toolsDir) / binaryName();
    std::error_code ec;
    // Installed means installed BY THIS and unchanged since: see
    // util/InstalledFiles.h. Anything else gets the install offered again.
    if (fs::exists(p, ec) &&
        odinstall::verify(p.string() + ".od-manifest", toolsDir, binaryName()))
        return p.string();
    return {};
}

TunnelInstallStatus TunnelInstaller::status() const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->status;
}

void TunnelInstaller::shutdown() {
    if (m_impl && m_impl->worker.joinable()) m_impl->worker.join();
}

bool TunnelInstaller::begin(const std::string& toolsDir) {
    if (m_impl->running.load()) return false;
    if (!supported()) {
        m_impl->set(TunnelInstallStatus::Phase::Failed, describe());
        return false;
    }
    if (m_impl->worker.joinable()) m_impl->worker.join();

    m_impl->running.store(true);
    m_impl->set(TunnelInstallStatus::Phase::Asking,
                "Asking Cloudflare which version is current...", 0, 0);

#if defined(OD_NO_THREADS) || defined(__EMSCRIPTEN__)
    // Nothing to download with on a build with no threads (DOS has no network),
    // and nothing to run in a browser, which cannot start a process and hosts
    // through the relay instead.
    (void)toolsDir;
    m_impl->running.store(false);
    m_impl->set(TunnelInstallStatus::Phase::Failed, "This build cannot download the tunnel.");
    return false;
#else
    Impl* impl = m_impl.get();
    m_impl->worker = std::thread([impl, toolsDir] {
        const PlatformAsset asset = platformAsset();

        // 1. Which release, and what is its digest? Over https to a fixed host.
        HttpRequest req;
        req.url = kReleaseApi;
        req.maxResponseBytes = 4 * 1024 * 1024;
        req.timeoutMs = 30000;
        const HttpResponse res = httpRequest(req);
        if (!res.ok()) {
            impl->set(TunnelInstallStatus::Phase::Failed,
                      res.error.empty() ? "Could not reach Cloudflare's release list."
                                        : res.error);
            impl->running.store(false);
            return;
        }

        // Every check that decides whether a download may happen at all now
        // lives in odtool::chooseAsset -- matched by name so the digest and the
        // URL come from the SAME asset, a well-formed sha256 required, the host
        // pinned, the size bounded. It was written here and is shared with the
        // language-model runner's installer, so there is one audited copy of
        // the rules rather than two that drift. See net/ToolRelease.h, and
        // tests/tool_release_test.cpp, which this code never had.
        const odtool::Recipe recipe{asset.name, kAllowedAssetHost, kMaxAssetBytes};
        const odtool::Choice choice = odtool::chooseAsset(res.body, recipe, "Cloudflare's");
        if (!choice.ok()) {
            impl->set(TunnelInstallStatus::Phase::Failed, choice.refusal);
            impl->running.store(false);
            return;
        }
        const std::string url = choice.url;
        const long long size = choice.size;

        // 2. Fetch it.
        std::error_code ec;
        fs::create_directories(toolsDir, ec);
        const fs::path staged = fs::path(toolsDir) / "cloudflared.download";
        fs::remove(staged, ec);

        impl->set(TunnelInstallStatus::Phase::Downloading,
                  "Downloading cloudflared from Cloudflare...", 0, size);

        // curl, not HttpClient: a GitHub release URL redirects to a CDN, and
        // HttpClient refuses redirects on purpose (it carries bearer tokens and
        // following one would hand them to a host the caller never named).
        // Nothing here carries a credential, so following is safe -- but only
        // over https, both for the first hop and every redirect after it, which
        // is what --proto and --proto-redir pin down. This is the same approach
        // the game's own updater uses to fetch its releases.
        {
            // Separate argv entries, never a shell string. This was
            // std::system() with single-quoted arguments, which is wrong twice:
            // single quotes do not quote in cmd.exe -- they are ordinary
            // characters -- so it could never have worked on Windows at all,
            // and `url` comes from GitHub's API, so interpolating it into a
            // shell command is the shape of a command injection. The host
            // prefix is checked above, but that check does not reject quotes.
            //
            // odproc::runCurl is the same helper the game updater uses, which
            // is where this approach was already written down.
            const std::vector<std::string> args = {
                "-fsSL",
                "--proto",       "=https",
                "--proto-redir", "=https",
                "--max-time",    "300",
                "--max-filesize", std::to_string(kMaxAssetBytes),
                "-o",            staged.string(),
                url,
            };
            if (!odproc::runCurl(args)) {
                fs::remove(staged, ec);
                impl->set(TunnelInstallStatus::Phase::Failed,
                          "The download did not complete. Check your connection and "
                          "try again.");
                impl->running.store(false);
                return;
            }
        }

        const std::string payload = readFile(staged.string());
        if (payload.empty() || (long long)payload.size() != size) {
            fs::remove(staged, ec);
            impl->set(TunnelInstallStatus::Phase::Failed,
                      "The download finished at the wrong size, so it was discarded.");
            impl->running.store(false);
            return;
        }

        // 3. VERIFY, BEFORE ANYTHING IS WRITTEN WHERE IT COULD BE RUN.
        impl->set(TunnelInstallStatus::Phase::Verifying,
                  "Checking what was downloaded...", 100);
        const std::string actual = sha256Hex(payload);
        if (actual != choice.sha256) {
            // Deleted, not kept "just in case". Something that failed its
            // checksum is the one thing that must never end up somewhere it
            // could later be executed.
            fs::remove(staged, ec);
            impl->set(TunnelInstallStatus::Phase::Failed,
                      "What arrived did not match Cloudflare's checksum, so it was "
                      "thrown away and nothing was installed.");
            impl->running.store(false);
            return;
        }

        // 4. Unpack, if it came in an archive, and put it in place.
        impl->set(TunnelInstallStatus::Phase::Installing, "Installing...");
        const fs::path finalPath = fs::path(toolsDir) / binaryName();
        fs::remove(finalPath, ec);

        if (asset.archived) {
#if !defined(_WIN32)
            // tar is on every macOS and Linux machine. The archive contains a
            // single `cloudflared`, and it is extracted into the tools
            // directory rather than anywhere the archive gets to choose.
            // argv, not a shell string. The single-quoted version this replaces
            // ended its own quote on any path containing an apostrophe, which
            // "/Users/o'brien" is: an ordinary surname was enough to make the
            // unpack fail. As separate arguments a quote is just a character.
            const std::vector<std::string> tarArgs = {
                "-xzf", staged.string(),
                "-C",   std::string(toolsDir),
                "cloudflared",
            };
            if (!odproc::runTool("tar", tarArgs)) {
                impl->set(TunnelInstallStatus::Phase::Failed,
                          "The download could not be unpacked.");
                fs::remove(staged, ec);
                impl->running.store(false);
                return;
            }
#endif
        } else {
            fs::rename(staged, finalPath, ec);
            if (ec) fs::copy_file(staged, finalPath,
                                  fs::copy_options::overwrite_existing, ec);
        }
        fs::remove(staged, ec);

        if (!fs::exists(finalPath, ec)) {
            impl->set(TunnelInstallStatus::Phase::Failed,
                      "The download finished but the program was not where it was "
                      "expected. Nothing was installed.");
            impl->running.store(false);
            return;
        }

        // Guard has to match the one on <sys/stat.h> at the top of this file,
        // not just exclude Windows: emscripten has no chmod to declare, so a
        // call site that only checked _WIN32 broke the web build and nothing
        // else. There is nothing to make executable in a browser regardless --
        // a tunnel is installed to be RUN, and the web build runs nothing.
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
        ::chmod(finalPath.string().c_str(), 0755);
#endif

        // Recorded now, after the publisher's checksum passed and the program
        // is in place, so every later launch can check it is still this file.
        if (!odinstall::record(finalPath.string() + ".od-manifest", toolsDir, {binaryName()})) {
            fs::remove(finalPath, ec);
            impl->set(TunnelInstallStatus::Phase::Failed,
                      "cloudflared could not be recorded as installed, so it was removed.");
            impl->running.store(false);
            return;
        }

        impl->set(TunnelInstallStatus::Phase::Done,
                  "cloudflared is installed. Hosting will use it from now on.", 100);
        impl->running.store(false);
    });
    return true;
#endif
}
