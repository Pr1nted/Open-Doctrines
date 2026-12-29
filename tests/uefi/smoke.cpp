// The UEFI port's runtime, without the game: what main() can count on.
// Built and booted in QEMU + OVMF by tools/uefi/smoke.sh; prints UEFI-SMOKE
// lines and powers the machine off.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
extern "C" {
#include "efi.h"
}

static int g_ctor = 0;
struct Ctor { Ctor() { g_ctor = 42; } } g_ctorObj;

static int fails = 0;
#define CHECK(c, what) do { bool ok_ = (c); std::printf("UEFI-SMOKE %s %s\n", ok_ ? "ok  " : "FAIL", what); if (!ok_) ++fails; } while (0)

int main(int argc, char** argv)
{
    std::printf("UEFI-SMOKE start argc=%d argv0=%s\n", argc, argv[0]);
    CHECK(g_ctor == 42, "static constructors ran");

    std::vector<std::string> v;
    for (int i = 0; i < 1000; ++i) v.push_back("item " + std::to_string(i));
    CHECK(v[999] == "item 999", "strings and vectors");

    std::map<std::string, int> m{{"a", 1}, {"b", 2}};
    CHECK(m.at("b") == 2, "maps");

    bool caught = false;
    try { (void)m.at("zz"); } catch (const std::out_of_range&) { caught = true; }
    CHECK(caught, "a C++ exception is thrown and caught");

    auto big = std::make_unique<char[]>(512u << 20);
    big[(512u << 20) - 1] = 7;
    CHECK(big[(512u << 20) - 1] == 7, "a 512 MiB allocation");

    {
        std::ofstream out("smoke-out.txt");
        out << "written by the UEFI smoke test\n";
    }
    std::ifstream in("smoke-out.txt");
    std::string line;
    std::getline(in, line);
    CHECK(line == "written by the UEFI smoke test", "a file written and read back");

    namespace fs = std::filesystem;
    std::error_code ec;
    // errno must reach libstdc++: exists() on a missing name throws unless
    // stat() left ENOENT where std::filesystem reads it.
    CHECK(!fs::exists("not-there.txt"), "a missing file is missing");
    fs::create_directories("smoke-dir/a/b", ec);
    CHECK(!ec && fs::is_directory("smoke-dir/a/b"), "directories created");
    int entries = 0;
    for (auto& e : fs::directory_iterator(".", ec)) { (void)e; ++entries; }
    CHECK(!ec && entries >= 3, "a directory listed");
    { std::ofstream o("same-a.txt"); o << "x"; }
    fs::rename("same-a.txt", "same-b.txt", ec);
    CHECK(!ec && fs::exists("same-b.txt") && !fs::exists("same-a.txt"), "a file renamed in place");
    fs::rename("smoke-out.txt", "smoke-dir/moved.txt", ec);
    CHECK(!ec && fs::exists("smoke-dir/moved.txt") && !fs::exists("smoke-out.txt"), "a file renamed into a subdirectory");
    CHECK(fs::file_size("smoke-dir/moved.txt", ec) == 31, "file_size");
    std::printf("UEFI-SMOKE cwd=%s\n", fs::current_path(ec).string().c_str());

    auto t0 = std::chrono::steady_clock::now();
    od_efi_bs->Stall(200000);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("UEFI-SMOKE stall 200 ms measured %.1f ms\n", ms);
    CHECK(ms > 150 && ms < 400, "the clock keeps time");
    std::time_t now = std::time(nullptr);
    std::printf("UEFI-SMOKE time %lld\n", (long long)now);
    CHECK(now > 1700000000, "the wall clock is set");

    std::printf("UEFI-SMOKE done %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
    std::fflush(stdout);
    od_efi_st->RuntimeServices->ResetSystem(EfiResetShutdown, 0, 0, nullptr);
    return fails;
}
