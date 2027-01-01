#include "LandSeaMap.h"
#include "RasterScale.h"
#include "util/PngRows.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cmath>

LandSeaMap::~LandSeaMap() {
    if (m_loaded) {
        if (m_texture.id > 0) UnloadTexture(m_texture);
        // dropPixels() may already have freed it. UnloadImage on a null data
        // pointer is not safe to assume, so ask.
        if (m_image.data) UnloadImage(m_image);
    }
}

// Land is the red channel over 128 -- the same test isLand() used to make
// against the image, so the mask cannot disagree with the old behaviour.
//
// The recolouring both load paths do (land -> 200, sea -> 40) preserves that
// test, which is why this can run either before or after it.
void LandSeaMap::setLand(const uint32_t* idx, size_t n, bool land) {
    if (!m_loaded || idx == nullptr || m_landMask.empty()) return;
    const size_t total = (size_t)m_width * (size_t)m_height;
    for (size_t k = 0; k < n; ++k) {
        const size_t i = idx[k];
        if (i >= total) continue;
        if (land) m_landMask[i >> 3] |= (unsigned char)(1u << (i & 7));
        else      m_landMask[i >> 3] &= (unsigned char)~(1u << (i & 7));
        // Keep the RGBA image in step when it is still around (editor path);
        // rebuildMask reads red > 128 as land.
        if (m_image.data) {
            auto* p = static_cast<unsigned char*>(m_image.data) + i * 4;
            p[0] = p[1] = p[2] = land ? 255 : 0; p[3] = 255;
        }
    }
}

void LandSeaMap::rebuildMask() {
    m_landMask.assign(((size_t)m_width * m_height + 7) / 8, 0);
    if (!m_image.data) return;
    const auto* pixels = static_cast<const unsigned char*>(m_image.data);
    const size_t n = (size_t)m_width * m_height;
    for (size_t i = 0; i < n; ++i)
        if (pixels[i * 4] > 128) m_landMask[i >> 3] |= (unsigned char)(1u << (i & 7));
}

bool LandSeaMap::loadMaskFromMemory(const void* data, int size, int preReduced) {
    int w = 0, h = 0;
    // A reduced world samples every div-th pixel, as the province raster does
    // (see RasterScale.h), so the two stay the same size. A raster stored
    // already reduced (ReducedMap.h) is sampled only for what is left.
    const int div = std::max(1, odmap::rasterDivisor() / std::max(1, preReduced));
    std::vector<unsigned char> mask, full;
    int fw = 0, fh = 0;
    const bool ok = pngForEachRow(static_cast<const uint8_t*>(data), (size_t)size,
        [&](int ww, int hh) {
            w = ww / div; h = hh / div;
            if (w <= 0 || h <= 0) return false;
            mask.assign(((size_t)w * h + 7) / 8, 0);
            if (div > 1) { fw = ww; fh = hh; full.assign(((size_t)fw * fh + 7) / 8, 0); }
            return true;
        },
        [&](int y, const uint8_t* rgba) {
            if (div > 1) {
                const size_t fbase = (size_t)y * (size_t)fw;
                for (int x = 0; x < fw; ++x)
                    if (rgba[(size_t)x * 4] > 128) {
                        const size_t i = fbase + (size_t)x;
                        full[i >> 3] |= (unsigned char)(1u << (i & 7));
                    }
            }
            if ((y % div) != 0 || y / div >= h) return;
            // The rule rebuildMask() applies: red above 128 is land.
            const size_t base = (size_t)(y / div) * (size_t)w;
            for (int x = 0; x < w; ++x)
                if (rgba[(size_t)x * div * 4] > 128) {
                    const size_t i = base + (size_t)x;
                    mask[i >> 3] |= (unsigned char)(1u << (i & 7));
                }
        });
    if (!ok) {
        if (!loadFromMemory(data, size, /*withTexture=*/false)) return false;
        if (div > 1 && m_image.data) {
            ImageResizeNN(&m_image, m_image.width / div, m_image.height / div);
            m_width = m_image.width;
            m_height = m_image.height;
        }
        dropPixels();
        return true;
    }
    if (m_loaded && m_image.data) UnloadImage(m_image);
    m_image = Image{};
    m_width = w;
    m_height = h;
    m_landMask.swap(mask);
    m_fullMask.swap(full);
    m_fullWidth = fw;
    m_fullHeight = fh;
    m_loaded = true;
    return true;
}

void LandSeaMap::dropPixels() {
    if (m_landMask.empty()) rebuildMask();   // never drop what nothing replaced
    if (m_image.data) {
        UnloadImage(m_image);
        m_image = Image{};
    }
}

bool LandSeaMap::load(const std::string& path) {
    std::vector<unsigned char>().swap(m_fullMask);   // full world: see fullWidth()
    m_image = LoadImage(path.c_str());
    if (m_image.data == nullptr) return false;

    ImageFormat(&m_image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    m_width = m_image.width;
    m_height = m_image.height;

    auto* pixels = static_cast<unsigned char*>(m_image.data);
    for (int i = 0; i < m_width * m_height; ++i) {
        int idx = i * 4;
        if (pixels[idx] > 128) {
            pixels[idx]     = 200;
            pixels[idx + 1] = 190;
            pixels[idx + 2] = 160;
            pixels[idx + 3] = 255;
        } else {
            pixels[idx]     =  40;
            pixels[idx + 1] =  80;
            pixels[idx + 2] = 160;
            pixels[idx + 3] = 255;
        }
    }

    rebuildMask();
    m_texture = LoadTextureFromImage(m_image);
    SetTextureFilter(m_texture, TEXTURE_FILTER_BILINEAR);
    m_loaded = true;
    return true;
}

bool LandSeaMap::loadFromMemory(const void* data, int size, bool withTexture) {
    std::vector<unsigned char>().swap(m_fullMask);   // full world: see fullWidth()
    m_image = LoadImageFromMemory(".png", static_cast<const unsigned char*>(data), size);
    if (m_image.data == nullptr) return false;

    ImageFormat(&m_image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    m_width = m_image.width;
    m_height = m_image.height;

    auto* pixels = static_cast<unsigned char*>(m_image.data);
    for (int i = 0; i < m_width * m_height; ++i) {
        int idx = i * 4;
        if (pixels[idx] > 128) {
            pixels[idx]     = 200;
            pixels[idx + 1] = 190;
            pixels[idx + 2] = 160;
            pixels[idx + 3] = 255;
        } else {
            pixels[idx]     =  40;
            pixels[idx + 1] =  80;
            pixels[idx + 2] = 160;
            pixels[idx + 3] = 255;
        }
    }

    rebuildMask();
    if (withTexture) {
        m_texture = LoadTextureFromImage(m_image);
        SetTextureFilter(m_texture, TEXTURE_FILTER_BILINEAR);
    }
    m_loaded = true;
    return true;
}

void LandSeaMap::setFromPixels(Color* pixels, int w, int h) {
    if (m_loaded) {
        UnloadTexture(m_texture);
        if (m_image.data) UnloadImage(m_image);   // dropPixels() may have gone first
        m_loaded = false;
    }
    m_image = GenImageColor(w, h, WHITE);
    ImageFormat(&m_image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    m_width = w; m_height = h;
    memcpy(m_image.data, pixels, (size_t)w * h * 4);
    rebuildMask();
    m_texture = LoadTextureFromImage(m_image);
    SetTextureFilter(m_texture, TEXTURE_FILTER_BILINEAR);
    m_loaded = true;
}

void LandSeaMap::updatePixels(Color* pixels) {
    if (!m_loaded || !m_image.data) return;
    memcpy(m_image.data, pixels, (size_t)m_width * m_height * 4);
    rebuildMask();
    UpdateTexture(m_texture, pixels);
}

void LandSeaMap::updatePixelsRect(Color* pixels, int x, int y, int w, int h) {
    if (!m_loaded || !m_image.data) return;
    if (x < 0 || y < 0 || x + w > m_width || y + h > m_height) return;
    // Copy each scanline into the full image
    for (int row = 0; row < h; row++) {
        memcpy((unsigned char*)m_image.data + ((y + row) * m_width + x) * 4,
               (unsigned char*)(pixels + row * w), (size_t)w * 4);
    }
    // Only the rectangle's bits, not a full rebuild: this runs on every brush
    // stroke, and rescanning 33 million pixels to repaint a few hundred would
    // make the editor crawl.
    if (m_landMask.size() == ((size_t)m_width * m_height + 7) / 8) {
        for (int row = 0; row < h; ++row) {
            for (int col = 0; col < w; ++col) {
                const size_t i = (size_t)(y + row) * m_width + (x + col);
                const bool land = ((const unsigned char*)(pixels + row * w))[col * 4] > 128;
                if (land) m_landMask[i >> 3] |=  (unsigned char)(1u << (i & 7));
                else      m_landMask[i >> 3] &= (unsigned char)~(1u << (i & 7));
            }
        }
    }

    Rectangle rec = {(float)x, (float)y, (float)w, (float)h};
    UpdateTextureRec(m_texture, rec, pixels);
}

bool LandSeaMap::isLand(int pixelX, int pixelY) const {
    if (!m_loaded) return false;
    if (pixelX < 0 || pixelX >= m_width || pixelY < 0 || pixelY >= m_height)
        return false;
    // The mask, not the image: the image may have been freed by dropPixels(),
    // and this is the only thing that ever needed it.
    const size_t i = (size_t)pixelY * m_width + pixelX;
    if (i >> 3 >= m_landMask.size()) return false;
    return (m_landMask[i >> 3] >> (i & 7)) & 1u;
}

bool LandSeaMap::isLand(float lon, float lat) const {
    int px, py;
    lonLatToPixel(lon, lat, px, py);
    return isLand(px, py);
}

void LandSeaMap::pixelToLonLat(int px, int py, float& lon, float& lat) const {
    lon = (static_cast<float>(px) / m_width) * 360.0f - 180.0f;
    lat = 90.0f - (static_cast<float>(py) / m_height) * 180.0f;
}

bool LandSeaMap::isLandFull(int pixelX, int pixelY) const {
    if (m_fullMask.empty()) return isLand(pixelX, pixelY);
    if (pixelX < 0 || pixelX >= m_fullWidth || pixelY < 0 || pixelY >= m_fullHeight) return false;
    const size_t i = (size_t)pixelY * m_fullWidth + pixelX;
    return (m_fullMask[i >> 3] >> (i & 7)) & 1u;
}

void LandSeaMap::waterRunsFull(int pixelY, std::vector<std::pair<int, int>>& out) const {
    out.clear();
    const bool full = !m_fullMask.empty();
    const int W = full ? m_fullWidth : m_width;
    if (W <= 0) return;
    const std::vector<unsigned char>& mask = full ? m_fullMask : m_landMask;
    // Everything isLandFull calls water: outside the map, past the end of the
    // mask, and the whole of a reduced world that never loaded.
    if (pixelY < 0 || pixelY >= (full ? m_fullHeight : m_height) || (!full && !m_loaded)) {
        out.emplace_back(0, W);
        return;
    }
    const size_t row = (size_t)pixelY * (size_t)W, bytes = mask.size();
    auto land = [&](size_t i) { return (i >> 3) < bytes && ((mask[i >> 3] >> (i & 7)) & 1u); };
    int x = 0, start = -1;
    while (x < W) {
        const size_t i = row + (size_t)x;
        // Thirty-two, then eight, pixels at once where they agree, which on a
        // world map is nearly everywhere: open ocean and inland.
        if ((i & 31) == 0 && x + 32 <= W && (i >> 3) + 4 <= bytes) {
            uint32_t w;
            std::memcpy(&w, &mask[i >> 3], 4);
            if (w == 0u) { if (start < 0) start = x; x += 32; continue; }
            if (w == ~0u) { if (start >= 0) { out.emplace_back(start, x); start = -1; } x += 32; continue; }
        }
        if ((i & 7) == 0 && x + 8 <= W && (i >> 3) < bytes) {
            const unsigned char b = mask[i >> 3];
            if (b == 0x00) { if (start < 0) start = x; x += 8; continue; }
            if (b == 0xFF) { if (start >= 0) { out.emplace_back(start, x); start = -1; } x += 8; continue; }
        }
        if (land(i)) { if (start >= 0) { out.emplace_back(start, x); start = -1; } }
        else if (start < 0) start = x;
        ++x;
    }
    if (start >= 0) out.emplace_back(start, W);
}

void LandSeaMap::lonLatToFullPixel(float lon, float lat, int& px, int& py) const {
    px = static_cast<int>(std::round((lon + 180.0f) / 360.0f * fullWidth()));
    py = static_cast<int>(std::round((90.0f - lat) / 180.0f * fullHeight()));
}

void LandSeaMap::lonLatToPixel(float lon, float lat, int& px, int& py) const {
    px = static_cast<int>(std::round((lon + 180.0f) / 360.0f * m_width));
    py = static_cast<int>(std::round((90.0f - lat) / 180.0f * m_height));
}
