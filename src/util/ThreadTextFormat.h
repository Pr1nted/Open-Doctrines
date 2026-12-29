#pragma once
// raylib's TextFormat formats into a ring of four static buffers that every
// thread shares, so two AI decisions on two threads (a simultaneous turn with
// OD_AI_SIMUL_THREADS) would write the same buffer. This is the same function
// with the ring per thread: same buffer count, same length, same "..." on
// truncation, so on one thread it returns exactly what raylib's does.
//
// A file that formats on a decision thread includes this AFTER raylib.h and
// says `#define TextFormat odThreadTextFormat`.
#include <cstdarg>
#include <cstdio>
#include <cstring>

inline const char* odThreadTextFormat(const char* text, ...) {
    constexpr int kBuffers = 4;      // raylib's MAX_TEXTFORMAT_BUFFERS
    constexpr int kLength = 1024;    // raylib's MAX_TEXT_BUFFER_LENGTH
    static thread_local char buffers[kBuffers][kLength];
    static thread_local int index = 0;
    char* current = buffers[index];
    std::memset(current, 0, kLength);
    if (text != nullptr) {
        va_list args;
        va_start(args, text);
        const int need = std::vsnprintf(current, kLength, text, args);
        va_end(args);
        if (need >= kLength) std::snprintf(current + kLength - 4, 4, "...");
        index = (index + 1) % kBuffers;
    }
    return current;
}
