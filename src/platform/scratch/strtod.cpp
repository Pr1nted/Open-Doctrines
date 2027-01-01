// strtod and strtof for the Scratch build, linked in with -Wl,--wrap.
//
// uClibc-ng parses every float through __strtofpmax, which does its arithmetic
// in long double -- 128-bit quad on RV32, all of it in software (__multf3,
// __divtf3). Loading a map parses tens of thousands of JSON numbers, and the
// quad maths was a tenth of the load. libstdc++'s from_chars does the same job
// with fast_float in 64-bit integers, correctly rounded, as glibc and macOS
// round -- so the Scratch machine now reads the same doubles the desktop does.
//
// Only plain decimal goes this way. Hex floats, inf and nan, and anything out
// of range or subnormal (where strtod must set errno) go to uClibc as before.
#include <cctype>
#include <charconv>
#include <cmath>

extern "C" double __real_strtod(const char*, char**);
extern "C" float __real_strtof(const char*, char**);

namespace {

// The longest span that could be a decimal number: digits, a point, digits,
// then an exponent. from_chars takes the valid prefix of it.
const char* spanEnd(const char* q, bool& nonzeroDigit) {
    nonzeroDigit = false;
    while (*q >= '0' && *q <= '9') nonzeroDigit |= *q++ != '0';
    if (*q == '.') {
        ++q;
        while (*q >= '0' && *q <= '9') nonzeroDigit |= *q++ != '0';
    }
    if (*q == 'e' || *q == 'E') {
        const char* e = q + 1;
        if (*e == '+' || *e == '-') ++e;
        if (*e >= '0' && *e <= '9') {
            while (*e >= '0' && *e <= '9') ++e;
            q = e;
        }
    }
    return q;
}

template <typename T>
bool fastParse(const char* s, char** end, T& out) {
    const char* p = s;
    while (std::isspace((unsigned char)*p)) ++p;
    bool neg = false;
    if (*p == '+' || *p == '-') neg = *p++ == '-';
    const bool digit0 = *p >= '0' && *p <= '9';
    const bool pointDigit = *p == '.' && p[1] >= '0' && p[1] <= '9';
    if (!digit0 && !pointDigit) return false;            // inf, nan, junk
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) return false;   // hex
    bool nonzero = false;
    const char* last = spanEnd(p, nonzero);
    T v{};
    const auto r = std::from_chars(p, last, v, std::chars_format::general);
    if (r.ec != std::errc()) return false;
    // Underflow: strtod sets ERANGE for these; leave that to uClibc.
    if (std::fpclassify(v) == FP_SUBNORMAL || (v == 0 && nonzero)) return false;
    if (std::isinf(v)) return false;
    if (end) *end = const_cast<char*>(r.ptr);
    out = neg ? -v : v;
    return true;
}

}  // namespace

extern "C" double __wrap_strtod(const char* s, char** end) {
    double v;
    if (fastParse(s, end, v)) return v;
    return __real_strtod(s, end);
}

extern "C" float __wrap_strtof(const char* s, char** end) {
    float v;
    if (fastParse(s, end, v)) return v;
    return __real_strtof(s, end);
}
