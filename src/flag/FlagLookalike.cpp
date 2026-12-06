#include "flag/FlagLookalike.h"
#include "renderer/FlagColor.h"

#include <cmath>

namespace flaggen {

namespace {
constexpr int TW = 32, TH = 16;
}

bool LookalikeIndex::thumbOf(const FlagPattern& f, const std::string& baseDir,
                             const std::unordered_map<std::string, std::string>* odm, Thumb& out) {
    // Image flags are the same file for every country that flies them and for
    // every call: cache by path. Patterns are cheap to draw at this size.
    static std::unordered_map<std::string, Thumb> s_byPath;
    if (!f.imagePath.empty() && f.symbols.empty() && !f.recolor.active) {
        auto it = s_byPath.find(f.imagePath);
        if (it != s_byPath.end()) { out = it->second; return !out.lab.empty(); }
    }
    // Drawn at 64x32 and averaged down, so a thin stripe still counts.
    Image img = FlagRenderer::renderImage(f, TW * 2, TH * 2, baseDir, odm);
    if (!img.data) return false;
    out.lab.assign(TW * TH * 3, 0.0f);
    for (int y = 0; y < TH; ++y)
        for (int x = 0; x < TW; ++x) {
            float L = 0, a = 0, b = 0;
            for (int k = 0; k < 4; ++k) {
                Color c = GetImageColor(img, x * 2 + (k & 1), y * 2 + (k >> 1));
                if (c.a < 128) c = Color{128, 128, 128, 255};   // letterbox: neutral
                const flagcolor::Lab l = flagcolor::toLab(c);
                L += l.L; a += l.a; b += l.b;
            }
            float* p = &out.lab[(y * TW + x) * 3];
            p[0] = L / 4; p[1] = a / 4; p[2] = b / 4;
        }
    UnloadImage(img);
    if (!f.imagePath.empty() && f.symbols.empty() && !f.recolor.active) s_byPath[f.imagePath] = out;
    return true;
}

void LookalikeIndex::add(const FlagPattern& f, const std::string& baseDir,
                         const std::unordered_map<std::string, std::string>* odm) {
    Thumb t;
    if (thumbOf(f, baseDir, odm, t)) m_thumbs.push_back(std::move(t));
}

bool LookalikeIndex::tooClose(const FlagPattern& f, const std::string& baseDir,
                              const std::unordered_map<std::string, std::string>* odm,
                              float threshold) const {
    Thumb t;
    if (!thumbOf(f, baseDir, odm, t)) return false;
    for (const Thumb& o : m_thumbs) {
        // Straight, and mirrored left-right: a flag reversed is the same flag
        // to anyone who has seen it on a pole.
        float same = 0, mirror = 0;
        for (int y = 0; y < TH; ++y)
            for (int x = 0; x < TW; ++x) {
                const float* p = &t.lab[(y * TW + x) * 3];
                const float* q = &o.lab[(y * TW + x) * 3];
                const float* m = &o.lab[(y * TW + (TW - 1 - x)) * 3];
                same   += std::sqrt((p[0]-q[0])*(p[0]-q[0]) + (p[1]-q[1])*(p[1]-q[1]) + (p[2]-q[2])*(p[2]-q[2]));
                mirror += std::sqrt((p[0]-m[0])*(p[0]-m[0]) + (p[1]-m[1])*(p[1]-m[1]) + (p[2]-m[2])*(p[2]-m[2]));
            }
        const float n = (float)(TW * TH);
        if (same / n < threshold || mirror / n < threshold) return true;
    }
    return false;
}

}  // namespace flaggen
