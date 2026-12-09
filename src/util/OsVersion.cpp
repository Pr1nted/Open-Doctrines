#include "OsVersion.h"

#include <cstdio>
#include <cstring>
#include <sstream>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#elif defined(__ANDROID__)
#include <sys/system_properties.h>
#include <sys/utsname.h>   // machineArch() takes the __unix__ path
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/utsname.h>
#elif defined(__unix__)
#include <sys/utsname.h>
#endif

namespace od {

std::string osVersion() {
#if defined(__EMSCRIPTEN__)
    const char* ua = emscripten_run_script_string(
        "(function(){try{return navigator.userAgent||'';}catch(e){return '';}})()");
    return (ua && *ua) ? std::string(ua) : std::string("browser (unknown)");
#elif defined(__ANDROID__)
    char rel[PROP_VALUE_MAX] = {0}, sdk[PROP_VALUE_MAX] = {0};
    char maker[PROP_VALUE_MAX] = {0}, model[PROP_VALUE_MAX] = {0};
    __system_property_get("ro.build.version.release", rel);
    __system_property_get("ro.build.version.sdk", sdk);
    __system_property_get("ro.product.manufacturer", maker);
    __system_property_get("ro.product.model", model);
    std::ostringstream o;
    o << "Android " << rel << " (API " << sdk << "), " << maker << " " << model;
    return o.str();
#elif defined(_WIN32)
    // RtlGetVersion, because GetVersionEx lies to any binary without a
    // compatibility manifest and reports Windows 8.
    using RtlGetVersionFn = LONG (WINAPI*)(PRTL_OSVERSIONINFOW);
    RTL_OSVERSIONINFOW vi{};
    vi.dwOSVersionInfoSize = sizeof(vi);
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll"))
        if (auto fn = reinterpret_cast<RtlGetVersionFn>(
                reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion"))))
            fn(&vi);
    std::ostringstream o;
    // The MACHINE's architecture, not the build's: this used to print the
    // compile-time arch, so the 32-bit build on 64-bit Windows reported "x86"
    // and hid exactly the mismatch a bug report most needs to show.
    o << "Windows " << vi.dwMajorVersion << "." << vi.dwMinorVersion
      << " build " << vi.dwBuildNumber << " " << machineArch();
    return o.str();
#elif defined(__APPLE__)
    char ver[64] = {0};
    size_t n = sizeof(ver);
    sysctlbyname("kern.osproductversion", ver, &n, nullptr, 0);
    struct utsname u{};
    uname(&u);
    return std::string("macOS ") + (ver[0] ? ver : "?") + " " + u.machine;
#elif defined(__unix__)
    std::string pretty;
    if (FILE* f = std::fopen("/etc/os-release", "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), f)) {
            if (std::strncmp(line, "PRETTY_NAME=", 12) == 0) {
                pretty = line + 12;
                while (!pretty.empty() && (pretty.back() == '\n' || pretty.back() == '"'))
                    pretty.pop_back();
                if (!pretty.empty() && pretty.front() == '"') pretty.erase(0, 1);
                break;
            }
        }
        std::fclose(f);
    }
    struct utsname u{};
    uname(&u);
    std::ostringstream o;
    o << (pretty.empty() ? std::string(u.sysname) : pretty)
      << ", kernel " << u.release << " " << u.machine;
    return o.str();
#else
    return "unknown";
#endif
}


const char* buildArch() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86-64";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#elif defined(__wasm__)
    return "wasm";
#else
    return "unknown";
#endif
}

namespace {
std::string normaliseArch(std::string m) {
    if (m == "x86_64" || m == "amd64" || m == "x64") return "x86-64";
    if (m == "i386" || m == "i486" || m == "i586" || m == "i686" || m == "i86pc" || m == "x86")
        return "x86";
    if (m == "aarch64" || m == "arm64" || m == "armv8l" || m == "aarch64_be") return "arm64";
    // armv8l is what an arm64 kernel reports to a 32-bit process, so it is the
    // 64-bit machine; armv7l and friends are genuinely 32-bit.
    if (m.rfind("arm", 0) == 0) return "arm";
    return m;
}
}  // namespace

std::string machineArch() {
#if defined(__EMSCRIPTEN__)
    return "wasm";
#elif defined(_WIN32)
    // IsWow64Process2 (Windows 10 1511+) is the only call that tells an x64
    // build emulated on ARM64 from a native one; GetNativeSystemInfo answers
    // for an x64 process as if the machine were x64.
    using Wow64Fn = BOOL (WINAPI*)(HANDLE, USHORT*, USHORT*);
    if (HMODULE k = GetModuleHandleW(L"kernel32.dll"))
        if (auto fn = reinterpret_cast<Wow64Fn>(
                reinterpret_cast<void*>(GetProcAddress(k, "IsWow64Process2")))) {
            USHORT proc = 0, native = 0;
            if (fn(GetCurrentProcess(), &proc, &native)) {
                switch (native) {
                    case 0x8664: return "x86-64";   // IMAGE_FILE_MACHINE_AMD64
                    case 0xAA64: return "arm64";    // IMAGE_FILE_MACHINE_ARM64
                    case 0x014C: return "x86";      // IMAGE_FILE_MACHINE_I386
                    case 0x01C4: return "arm";      // IMAGE_FILE_MACHINE_ARMNT
                    default: break;
                }
            }
        }
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
        case PROCESSOR_ARCHITECTURE_AMD64: return "x86-64";
        case PROCESSOR_ARCHITECTURE_INTEL: return "x86";
#ifdef PROCESSOR_ARCHITECTURE_ARM64
        case PROCESSOR_ARCHITECTURE_ARM64: return "arm64";
#endif
        case PROCESSOR_ARCHITECTURE_ARM:   return "arm";
        default: return "";
    }
#elif defined(__APPLE__)
    // Under Rosetta uname says x86_64; sysctl.proc_translated is 1 there.
    int translated = 0;
    size_t n = sizeof(translated);
    if (sysctlbyname("sysctl.proc_translated", &translated, &n, nullptr, 0) == 0 && translated == 1)
        return "arm64";
    struct utsname u{};
    if (uname(&u) != 0) return "";
    return normaliseArch(u.machine);
#elif defined(__unix__)
    // A 32-bit x86 process on a 64-bit kernel normally still sees "x86_64"
    // here -- but not under `linux32`, and not under user-mode emulators
    // (qemu-i386 answers "i686"). So a 32-bit answer is checked against the
    // 64-bit program loader: if it is installed, the 64-bit download would run
    // on this machine, which is the question this function exists to answer.
    struct utsname u{};
    if (uname(&u) != 0) return "";
    std::string m = normaliseArch(u.machine);
    auto exists = [](const char* path) {
        if (FILE* f = std::fopen(path, "rb")) { std::fclose(f); return true; }
        return false;
    };
#if defined(__linux__)
    if (m == "x86" && (exists("/lib64/ld-linux-x86-64.so.2") ||
                       exists("/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2")))
        m = "x86-64";
    else if (m == "arm" && (exists("/lib/ld-linux-aarch64.so.1") ||
                            exists("/lib64/ld-linux-aarch64.so.1")))
        m = "arm64";
#endif
    return m;
#else
    return "";
#endif
}

std::string buildMismatchNote() {
    const std::string b = buildArch(), m = machineArch();
    if (m.empty() || b == m) return "";
    if ((b == "x86" && m == "x86-64") || (b == "arm" && m == "arm64")) {
        std::string n = "This is the 32-bit (" + b + ") build on a 64-bit (" + m +
                        ") system; the " + (m == "x86-64" ? "x64" : "arm64") +
                        " download is the one for this machine.";
#if defined(__linux__)
        n += " A 32-bit build needs 32-bit copies of the system libraries (sound, "
             "graphics), which 64-bit Linux does not install by default -- without "
             "them it runs silent or fails to start.";
#endif
        return n;
    }
    if (b == "x86-64" && m == "arm64")
        return "This is the x64 build running under emulation on an arm64 machine; "
               "the arm64 download runs natively and faster.";
    return "This build (" + b + ") does not match the machine (" + m + ").";
}

}  // namespace od
