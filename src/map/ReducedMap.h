#pragma once
// A map stored already reduced, for a world that would only sample it down.
//
// A reduced world (RasterScale.h) decodes the full 8192x4096 rasters and keeps
// every Nth pixel. On a machine where decoding is the cost -- Linux on
// Scratch runs about 0.3 million instructions a second, and inflating and
// walking 33 million pixels twice is hours there -- the sampling can be done
// once, ahead of time, and the result shipped.
//
// What the reduced rasters cannot say, the archive carries beside them:
//
//   reduced.bin     "ODRD", version, the divisor, the full size, and the
//                   province pairs that touch at full resolution
//                   (ProvinceMap::fullResolutionAdjacency)
//   land_full.bits  the full-resolution land mask, one bit a pixel
//                   (LandSeaMap::isLandFull), extracted straight into place
//
// provinces.png and land_sea.png are written from the loader's own result,
// so a world loaded from the reduced map holds what one loaded from the full
// map at the same divisor does. It loads only at that divisor: anything else
// is refused rather than guessed at.

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace odmap {

struct ReducedHeader {
    int divisor = 0;
    int fullWidth = 0, fullHeight = 0;
    std::vector<std::pair<int, int>> adjacency;
};

inline constexpr const char* kReducedEntry = "reduced.bin";
inline constexpr const char* kLandFullEntry = "land_full.bits";

/** False, with a reason, if the bytes are not a reduced.bin this build reads. */
bool parseReduced(const void* data, size_t size, ReducedHeader& out, std::string* why);

/**
 * Write `out`: the .odmap at `in`, its two rasters reduced by the current
 * raster divisor (which must be above 1), plus reduced.bin and land_full.bits.
 * Every other entry is copied unchanged.
 */
bool writeReducedOdmap(const std::string& in, const std::string& out, std::string* why);

}  // namespace odmap
