#include "ReducedMap.h"

#include "LandSeaMap.h"
#include "ProvinceMap.h"
#include "RasterScale.h"
#include "util/ZipLimits.h"
#include "miniz_zip.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace odmap {
namespace {

constexpr uint8_t kVersion = 1;

void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back((uint8_t)(v >> (8 * i)));
}
uint32_t get32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}
bool fail(std::string* why, const std::string& s) {
    if (why) *why = s;
    return false;
}

struct Entry {
    void* data = nullptr;
    size_t size = 0;
    ~Entry() { if (data) mz_free(data); }
};

bool extract(mz_zip_archive& z, const char* name, Entry& e) {
    const int idx = mz_zip_reader_locate_file(&z, name, nullptr, 0);
    if (idx < 0) return false;
    e.data = odZipExtract(&z, (mz_uint)idx, &e.size);
    return e.data != nullptr;
}

}  // namespace

bool parseReduced(const void* data, size_t size, ReducedHeader& out, std::string* why) {
    const auto* p = static_cast<const uint8_t*>(data);
    if (size < 20 || memcmp(p, "ODRD", 4) != 0) return fail(why, "reduced.bin is not ODRD");
    if (p[4] != kVersion) return fail(why, "reduced.bin is version " + std::to_string(p[4]));
    out.divisor = p[5];
    out.fullWidth = (int)get32(p + 8);
    out.fullHeight = (int)get32(p + 12);
    const uint32_t n = get32(p + 16);
    if ((size - 20) / 8 < n) return fail(why, "reduced.bin is truncated");
    out.adjacency.resize(n);
    for (uint32_t i = 0; i < n; ++i)
        out.adjacency[i] = {(int)get32(p + 20 + 8 * i), (int)get32(p + 24 + 8 * i)};
    return true;
}

bool writeReducedOdmap(const std::string& in, const std::string& out, std::string* why) {
    const int div = rasterDivisor();
    if (div <= 1) return fail(why, "set OD_MAP_DIVISOR to 2, 4 or 8: a map is reduced by the world's divisor");

    mz_zip_archive zr{};
    if (!mz_zip_reader_init_file(&zr, in.c_str(), 0)) return fail(why, "cannot open " + in);
    struct Closer { mz_zip_archive* z; ~Closer() { mz_zip_reader_end(z); } } closeReader{&zr};
    if (mz_zip_reader_locate_file(&zr, kReducedEntry, nullptr, 0) >= 0)
        return fail(why, in + " is already reduced");

    // The world's own loaders, so the result is what a reduced load holds.
    ProvinceMap provinces;
    LandSeaMap land;
    {
        Entry png, json, ls;
        if (!extract(zr, "provinces.png", png) || !extract(zr, "provinces.json", json) ||
            !extract(zr, "land_sea.png", ls))
            return fail(why, in + " lacks provinces.png, provinces.json or land_sea.png");
        const std::string js(static_cast<const char*>(json.data), json.size);
        if (!provinces.loadCompactFromMemory(png.data, (int)png.size, js))
            return fail(why, "provinces.png did not load");
        if (!land.loadMaskFromMemory(ls.data, (int)ls.size))
            return fail(why, "land_sea.png did not load");
    }
    const int w = provinces.getWidth(), h = provinces.getHeight();
    if (w != land.getWidth() || h != land.getHeight())
        return fail(why, "provinces.png and land_sea.png differ in size");
    if (land.fullDivisor() != div || provinces.fullResolutionAdjacency().empty())
        return fail(why, "the rasters did not load reduced (a PNG the row decoder will not read?)");

    std::vector<uint8_t> rgb((size_t)w * h * 3), gray((size_t)w * h);
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        const int id = provinces.idAt(i);
        rgb[i * 3] = (uint8_t)(id >> 16);
        rgb[i * 3 + 1] = (uint8_t)(id >> 8);
        rgb[i * 3 + 2] = (uint8_t)id;
        gray[i] = land.isLand((int)(i % w), (int)(i / w)) ? 255 : 0;
    }
    size_t provLen = 0, landLen = 0;
    void* provPng = tdefl_write_image_to_png_file_in_memory_ex(rgb.data(), w, h, 3, &provLen, MZ_UBER_COMPRESSION, false);
    void* landPng = tdefl_write_image_to_png_file_in_memory_ex(gray.data(), w, h, 1, &landLen, MZ_UBER_COMPRESSION, false);
    struct Freer { void* a; void* b; ~Freer() { mz_free(a); mz_free(b); } } freePngs{provPng, landPng};
    if (!provPng || !landPng) return fail(why, "PNG encoding failed");

    std::vector<uint8_t> hdr = {'O', 'D', 'R', 'D', kVersion, (uint8_t)div, 0, 0};
    put32(hdr, (uint32_t)land.fullWidth());
    put32(hdr, (uint32_t)land.fullHeight());
    const auto& adj = provinces.fullResolutionAdjacency();
    put32(hdr, (uint32_t)adj.size());
    for (const auto& [a, b] : adj) { put32(hdr, (uint32_t)a); put32(hdr, (uint32_t)b); }
    const auto& bits = land.fullMaskBits();

    const std::string tmp = out + ".tmp";
    mz_zip_archive zw{};
    if (!mz_zip_writer_init_file(&zw, tmp.c_str(), 0)) return fail(why, "cannot write " + tmp);
    bool ok = true;
    const mz_uint n = mz_zip_reader_get_num_files(&zr);
    for (mz_uint i = 0; ok && i < n; ++i) {
        char name[512];
        mz_zip_reader_get_filename(&zr, i, name, sizeof name);
        if (!strcmp(name, "provinces.png") || !strcmp(name, "land_sea.png")) continue;
        ok = mz_zip_writer_add_from_zip_reader(&zw, &zr, i);
    }
    ok = ok && mz_zip_writer_add_mem(&zw, "provinces.png", provPng, provLen, MZ_NO_COMPRESSION);
    ok = ok && mz_zip_writer_add_mem(&zw, "land_sea.png", landPng, landLen, MZ_NO_COMPRESSION);
    ok = ok && mz_zip_writer_add_mem(&zw, kReducedEntry, hdr.data(), hdr.size(), MZ_UBER_COMPRESSION);
    ok = ok && mz_zip_writer_add_mem(&zw, kLandFullEntry, bits.data(), bits.size(), MZ_UBER_COMPRESSION);
    ok = mz_zip_writer_finalize_archive(&zw) && ok;
    mz_zip_writer_end(&zw);
    if (!ok || std::rename(tmp.c_str(), out.c_str()) != 0) {
        std::remove(tmp.c_str());
        return fail(why, "writing " + out + " failed");
    }
    std::printf("reduced %s -> %s: %dx%d (1/%d), %zu neighbour pairs, rasters %zu + %zu bytes\n",
                in.c_str(), out.c_str(), w, h, div, adj.size(), provLen, landLen);
    return true;
}

}  // namespace odmap
