#pragma once
// "Does this new flag look like one already flying?" -- asked of every flag in
// the world, image flags included.
//
// flaggen::Input::existing can only compare patterns, and a real country flies
// an image, which has no pattern: a generated red field with a white cross
// sailed past it as Denmark. This index keeps each flag as a 32x16 thumbnail in
// Lab and calls two flags alike when their pixels differ, on average, by less
// than a viewer would notice at a glance.

#include "renderer/FlagRenderer.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace flaggen {

class LookalikeIndex {
public:
    /** Adds a flag. Cheap after the first call per image path: thumbnails are cached by path. */
    void add(const FlagPattern& f, const std::string& baseDir,
             const std::unordered_map<std::string, std::string>* odm = nullptr);
    /** True when `f` is within `threshold` (mean CIE76 per pixel) of a flag in the index, mirrored included. */
    bool tooClose(const FlagPattern& f, const std::string& baseDir,
                  const std::unordered_map<std::string, std::string>* odm = nullptr,
                  float threshold = 14.0f) const;
    size_t size() const { return m_thumbs.size(); }
    void clear() { m_thumbs.clear(); }

private:
    struct Thumb { std::vector<float> lab; };   // 32*16*3
    static bool thumbOf(const FlagPattern& f, const std::string& baseDir,
                        const std::unordered_map<std::string, std::string>* odm, Thumb& out);
    std::vector<Thumb> m_thumbs;
};

}  // namespace flaggen
