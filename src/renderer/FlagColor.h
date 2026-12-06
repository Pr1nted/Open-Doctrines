#pragma once
// How different two flag colours LOOK, and which of a flag's colours an emblem
// or a field can sit on.
//
// Every contrast rule the flags had compared luminance alone, and luminance
// cannot see hue: a gold canton beside gold crosses differs by nothing it
// measures less than the canton's mean against a navy-white-gold average. What
// a viewer sees is a colour difference, so that is what is measured here --
// CIEDE2000, the CIE's own model of "how different do these look" -- together
// with the heraldic rule of tincture, which is the four-hundred-year-old
// version of the same lesson: metal (white, yellow) is not laid on metal, nor
// colour on colour.
//
// Header-only and raylib's Color only, so the renderer, the generators and the
// tests share one definition.

#include "raylib.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace flagcolor {

struct Lab { float L, a, b; };

inline float srgbToLinear(float c) {
    c /= 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline Lab toLab(Color c) {
    const float r = srgbToLinear(c.r), g = srgbToLinear(c.g), b = srgbToLinear(c.b);
    // sRGB -> XYZ (D65), normalised by the white point.
    float x = (0.4124f * r + 0.3576f * g + 0.1805f * b) / 0.95047f;
    float y = (0.2126f * r + 0.7152f * g + 0.0722f * b);
    float z = (0.0193f * r + 0.1192f * g + 0.9505f * b) / 1.08883f;
    auto f = [](float t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    x = f(x); y = f(y); z = f(z);
    return {116.0f * y - 16.0f, 500.0f * (x - y), 200.0f * (y - z)};
}

/** CIEDE2000. Roughly: under 10 is "the same colour", 25 is clearly another, 50+ is a strong contrast. */
inline float deltaE(Color c1, Color c2) {
    const Lab p = toLab(c1), q = toLab(c2);
    constexpr float kPi = 3.14159265358979f;
    const float deg = 180.0f / kPi;
    const float C1 = std::hypot(p.a, p.b), C2 = std::hypot(q.a, q.b);
    const float Cm = (C1 + C2) * 0.5f;
    const float Cm7 = std::pow(Cm, 7.0f);
    const float G = 0.5f * (1.0f - std::sqrt(Cm7 / (Cm7 + 6103515625.0f)));   // 25^7
    const float a1 = p.a * (1 + G), a2 = q.a * (1 + G);
    const float C1p = std::hypot(a1, p.b), C2p = std::hypot(a2, q.b);
    auto hueOf = [&](float b, float a) {
        if (a == 0 && b == 0) return 0.0f;
        float h = std::atan2(b, a) * deg;
        return h < 0 ? h + 360.0f : h;
    };
    const float h1 = hueOf(p.b, a1), h2 = hueOf(q.b, a2);
    const float dL = q.L - p.L, dC = C2p - C1p;
    float dh = 0.0f;
    if (C1p * C2p != 0.0f) {
        dh = h2 - h1;
        if (dh > 180) dh -= 360; else if (dh < -180) dh += 360;
    }
    const float dH = 2.0f * std::sqrt(C1p * C2p) * std::sin(dh / 2.0f / deg);
    const float Lm = (p.L + q.L) * 0.5f, Cpm = (C1p + C2p) * 0.5f;
    float hm = h1 + h2;
    if (C1p * C2p != 0.0f) {
        if (std::fabs(h1 - h2) > 180) hm += (h1 + h2 < 360) ? 360 : -360;
        hm *= 0.5f;
    }
    const float T = 1 - 0.17f * std::cos((hm - 30) / deg) + 0.24f * std::cos(2 * hm / deg)
                      + 0.32f * std::cos((3 * hm + 6) / deg) - 0.20f * std::cos((4 * hm - 63) / deg);
    const float dTheta = 30.0f * std::exp(-std::pow((hm - 275.0f) / 25.0f, 2.0f));
    const float Cpm7 = std::pow(Cpm, 7.0f);
    const float Rc = 2.0f * std::sqrt(Cpm7 / (Cpm7 + 6103515625.0f));
    const float Sl = 1 + 0.015f * (Lm - 50) * (Lm - 50) / std::sqrt(20 + (Lm - 50) * (Lm - 50));
    const float Sc = 1 + 0.045f * Cpm, Sh = 1 + 0.015f * Cpm * T;
    const float Rt = -std::sin(2 * dTheta / deg) * Rc;
    const float l = dL / Sl, c = dC / Sc, h = dH / Sh;
    return std::sqrt(l * l + c * c + h * h + Rt * c * h);
}

/** Heraldry's two classes. Metal: white/silver and yellow/gold. Everything else is a colour. */
enum class Tincture { Metal, Colour };

inline Tincture tinctureOf(Color c) {
    const Lab l = toLab(c);
    const float chroma = std::hypot(l.a, l.b);
    if (l.L >= 80.0f && chroma < 20.0f) return Tincture::Metal;                 // white, silver
    const float hue = std::atan2(l.b, l.a) * 57.2958f;
    if (l.L >= 58.0f && chroma >= 25.0f && hue >= 60.0f && hue <= 105.0f)
        return Tincture::Metal;                                                  // yellow, gold
    return Tincture::Colour;
}

/**
 * Whether one colour can be laid on another and read: different enough to the
 * eye, and -- where they are not overwhelmingly different -- of different
 * tinctures. Black and white are each other's best pairing whatever their
 * class; a gold on a white, or a red on a blue, is the classic failure.
 */
inline bool readableOn(Color top, Color ground, float minDelta = 28.0f) {
    const float d = deltaE(top, ground);
    if (d < minDelta) return false;
    if (d >= 55.0f) return true;
    return tinctureOf(top) != tinctureOf(ground);
}

/** HSL lightness change, keeping hue and saturation: the family of a colour. */
inline Color withLightness(Color c, float L) {
    float r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    float h = 0, s = 0;
    const float l0 = (mx + mn) * 0.5f;
    if (mx != mn) {
        const float d = mx - mn;
        s = l0 > 0.5f ? d / (2 - mx - mn) : d / (mx + mn);
        if (mx == r)      h = (g - b) / d + (g < b ? 6 : 0);
        else if (mx == g) h = (b - r) / d + 2;
        else              h = (r - g) / d + 4;
        h /= 6;
    }
    auto hue2 = [](float p, float q, float t) {
        if (t < 0) t += 1;
        if (t > 1) t -= 1;
        if (t < 1.0f / 6) return p + (q - p) * 6 * t;
        if (t < 0.5f) return q;
        if (t < 2.0f / 3) return p + (q - p) * (2.0f / 3 - t) * 6;
        return p;
    };
    float R = L, G = L, B = L;
    if (s > 0) {
        const float q = L < 0.5f ? L * (1 + s) : L + s - L * s, p = 2 * L - q;
        R = hue2(p, q, h + 1.0f / 3); G = hue2(p, q, h); B = hue2(p, q, h - 1.0f / 3);
    }
    return {(unsigned char)std::lround(R * 255), (unsigned char)std::lround(G * 255),
            (unsigned char)std::lround(B * 255), c.a};
}

/**
 * The colours a region of an image is actually painted in, most-covered
 * first: a 4-bit-per-channel histogram, merged where two bins look alike.
 * Anti-aliased edges are a sliver of coverage each, and minShare drops them.
 */
inline std::vector<Color> dominantColors(const Image& img, int rx, int ry, int rw, int rh,
                                         float minShare = 0.04f, int maxColors = 6) {
    struct Bin { long r = 0, g = 0, b = 0; int n = 0; };
    std::vector<Bin> bins(4096);
    int total = 0;
    const int step = std::max(1, std::min(rw, rh) / 48);
    for (int y = std::max(0, ry); y < std::min(img.height, ry + rh); y += step)
        for (int x = std::max(0, rx); x < std::min(img.width, rx + rw); x += step) {
            const Color c = GetImageColor(img, x, y);
            if (c.a < 128) continue;
            Bin& bn = bins[(c.r >> 4) << 8 | (c.g >> 4) << 4 | (c.b >> 4)];
            bn.r += c.r; bn.g += c.g; bn.b += c.b; ++bn.n; ++total;
        }
    struct Entry { Color c; int n; };
    std::vector<Entry> es;
    for (const Bin& bn : bins)
        if (bn.n > 0)
            es.push_back({{(unsigned char)(bn.r / bn.n), (unsigned char)(bn.g / bn.n),
                           (unsigned char)(bn.b / bn.n), 255}, bn.n});
    std::sort(es.begin(), es.end(), [](const Entry& a, const Entry& b) { return a.n > b.n; });
    std::vector<Entry> merged;
    for (const Entry& e : es) {
        bool absorbed = false;
        for (Entry& m : merged)
            if (deltaE(e.c, m.c) < 10.0f) { m.n += e.n; absorbed = true; break; }
        if (!absorbed && merged.size() < 24) merged.push_back(e);
    }
    std::sort(merged.begin(), merged.end(), [](const Entry& a, const Entry& b) { return a.n > b.n; });
    std::vector<Color> out;
    for (const Entry& m : merged) {
        if (total == 0 || (float)m.n / total < minShare) break;
        out.push_back(m.c);
        if ((int)out.size() >= maxColors) break;
    }
    return out;
}

/** The smallest difference between c and any colour in the set (large when the set is empty). */
inline float nearestDelta(Color c, const std::vector<Color>& set) {
    float best = 1000.0f;
    for (const Color& s : set) best = std::min(best, deltaE(c, s));
    return best;
}

}  // namespace flagcolor
