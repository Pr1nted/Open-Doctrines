#pragma once
#include <string>

namespace od {

// The OS and its version, one line, for bug reports: "macOS 26.0 arm64",
// "Windows 10.0 build 26100 x64", "Android 15 (API 35), Google Pixel 8", or the
// browser's user agent on web. Nothing personal -- no hostname, no account.
//
// Lives in its own translation unit with no raylib.h, because on Windows it
// needs <windows.h>, and the two headers collide (Rectangle, DrawText,
// CloseWindow, LoadImage...).
std::string osVersion();

// The CPU architecture of the MACHINE, as the OS reports it, normalised to
// "x86-64", "x86", "arm64", "arm" (anything else passes through raw; "" if the
// OS will not say). It is not the build's: a 32-bit build on 64-bit Linux or
// Windows, or an x64 build under Rosetta / Windows-on-ARM emulation, runs on a
// machine wider or different from what it was compiled for.
std::string machineArch();

// What this binary was compiled for, in the same vocabulary as machineArch().
const char* buildArch();

// One sentence when the build does not match the machine -- the 32-bit build on
// a 64-bit system, an x64 build emulated on arm64 -- naming the download that
// fits. Empty when they match or the machine will not say. English: it is for
// the log and bug reports; the debug overlay translates its own wording.
std::string buildMismatchNote();

}  // namespace od
