#include "Access.h"   // reduce motion: odAccess::wave
#include "MapRenderer.h"
#include "EffectPass.h"
#include "GlobeView.h"
// Not just the pad's cursor but its buttons: this renderer answers the clicks
// that select a province, drag an army and pan the map, and it asks raylib for
// them itself. Without the shims the stick moved a pointer nothing could click.
#include "../PadInput.h"
// A renderer reaching for the audio system looks wrong and is not. Two of the
// functions below are the longest uninterrupted stretches of work in the whole
// load, and on the web that is measured in whether the music survives them:
// nothing drains the audio buffer while this thread is inside a 33-million-pixel
// scan. Audio::pump() is the yield. See its comment for why a browser needs one.
#include "../Audio.h"
// T(): the debug overlays below are drawn text like any other.
#include "../i18n/Locale.h"
// ── AND THE DRAWING HALF OF THE TEXT LAYER, NOT JUST T() ──
//
// Locale.h alone gives this file T() and nothing else, so its DrawText was
// raylib's -- the default font, which has 95 ASCII glyphs and no more. Every
// string this file drew in a language that is not written in ASCII came out as
// a row of question marks: the zoom and province readouts along the bottom were
// "???????: 05x | ????????? ?, ????????" in Ukrainian.
//
// Text.h is where DrawText and MeasureText become the translating, atlas-aware
// versions. The country-label loop below is unaffected either way: it picks a
// font per codepoint and draws through DrawTextPro, which the macros do not
// touch.
#include "../i18n/Text.h"
#include "raymath.h"

// ── Recording WHAT a texel is, not just what colour it is ──
//
// Declared rather than reached for through rlgl.h, which drags in the GL loader.
// See the note on the composite's alpha channel in buildSurface.
extern "C" void rlSetBlendFactorsSeparate(int glSrcRGB, int glDstRGB,
                                          int glSrcAlpha, int glDstAlpha,
                                          int glEqRGB, int glEqAlpha);
// And for the overlay target, a framebuffer with a colour attachment only.
extern "C" void rlSetBlendFactors(int glSrcFactor, int glDstFactor, int glEquation);
extern "C" unsigned int rlLoadTexture(const void* data, int width, int height, int format, int mipmapCount);
extern "C" unsigned int rlLoadFramebuffer(void);
extern "C" void rlFramebufferAttach(unsigned int fboId, unsigned int texId, int attachType, int texType, int mipLevel);
extern "C" bool rlFramebufferComplete(unsigned int id);

// The GL texture-size ceiling, read straight from the driver. raylib does not
// surface it, and the map needs it: the full province index is one texture as
// wide as the map, and a mobile GL that will not accept it hands back a texture
// that samples as solid black -- the map coming up empty on a phone while the
// UI, whose textures are small, draws fine.
//
// THE CALLING CONVENTION IS NOT OPTIONAL ON WIN32. Every GL entry point there
// is __stdcall (APIENTRY), so opengl32.lib exports it decorated as
// _glGetIntegerv@8. Declaring it __cdecl, as this did, asks the linker for
// _glGetIntegerv and gets "unresolved external symbol" -- but only on 32-bit
// Windows, because x64 and ARM64 have one convention and ignore the keyword.
// So the mistake built everywhere the project is usually built and broke
// exactly one job.
//
// UNDER OD_ANGLE THE NAME WOULD BIND TO THE WRONG GL. raylib still links the
// system OpenGL there, so a plain glGetIntegerv resolves into a library with no
// current context. The entry point is asked of the context that is current,
// through GLFW, which raylib builds in.
#if defined(OD_ANGLE)
extern "C" void* glfwGetProcAddress(const char* name);
#if defined(_WIN32)
static void glGetIntegerv(unsigned int pname, int* data) {
    using Fn = void(__stdcall*)(unsigned int, int*);
#else
static void glGetIntegerv(unsigned int pname, int* data) {
    using Fn = void (*)(unsigned int, int*);
#endif
    if (auto fn = reinterpret_cast<Fn>(glfwGetProcAddress("glGetIntegerv"))) fn(pname, data);
}
#elif defined(_WIN32)
extern "C" void __stdcall glGetIntegerv(unsigned int pname, int* data);
#else
extern "C" void glGetIntegerv(unsigned int pname, int* data);
#endif
#ifndef GL_MAX_TEXTURE_SIZE
#define GL_MAX_TEXTURE_SIZE 0x0D33
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
namespace {
constexpr int kRlAttachmentColor0 = 0;      // RL_ATTACHMENT_COLOR_CHANNEL0
constexpr int kRlAttachmentTexture2D = 100; // RL_ATTACHMENT_TEXTURE2D
// OpenGL's own numbers. Spelled out because rlgl.h is not included here and
// these four have been stable since OpenGL 1.4.
constexpr int kGlZero             = 0x0000;
constexpr int kGlOne              = 0x0001;
constexpr int kGlSrcAlpha         = 0x0302;
constexpr int kGlOneMinusSrcAlpha = 0x0303;
constexpr int kGlFuncAdd          = 0x8006;
}  // namespace
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <cstring>
#include <utility>

static constexpr float RAD2DEGF = 180.0f / PI;

MapRenderer::MapRenderer(int screenW, int screenH, int mapW, int mapH)
    : m_screenW(screenW), m_screenH(screenH), m_mapW(mapW), m_mapH(mapH)
{
    m_camera.target = { mapW * 0.5f, mapH * 0.5f };
    m_camera.offset = { screenW * 0.5f, screenH * 0.5f };
    m_camera.rotation = 0.0f;
    m_camera.zoom = 1.0f;
    m_minZoom = std::max(m_screenW / static_cast<float>(m_mapW),
                         m_screenH / static_cast<float>(m_mapH));
    m_maxZoom = 5.0f;
}

Vector2 MapRenderer::getMouse() const {
    // The pad's virtual cursor has to arrive here too, not only in Game. The map
    // is where a controller player does the aiming -- selecting a province,
    // dragging an army, pointing artillery -- and this renderer asks for the
    // pointer itself rather than being handed one. Without this the stick moved
    // a cursor that every panel could see and the map could not.
    // And the finger's, for the same reason. On Android raylib's own mouse
    // happens to follow touch point zero so this looked like it worked, but a
    // desktop touchscreen synthesises nothing -- there the map was the one
    // surface that could not see the cursor every panel could.
    // Through odPointerIn, which divides by the UI scale -- see there. This
    // used not to, while every panel's copy did, so on Android the map was
    // hit-tested and panned a scale factor away from the finger.
    const float ui = odUi::scale();
    if (odTouch::active()) return odPointerIn(odTouch::cursor(), m_dpiScale, ui);
    if (odPad::active())   return odPointerIn(odPad::cursor(), m_dpiScale, ui);
    return odPointerIn(GetMousePosition(), m_dpiScale, ui);
}

MapRenderer::~MapRenderer() {
    if (m_borderTex.id > 0) UnloadTexture(m_borderTex);
    if (m_politicalTex.id > 0) UnloadTexture(m_politicalTex);
    if (m_selectionTex.id > 0) UnloadTexture(m_selectionTex);
    if (m_bulkTex.id > 0) UnloadTexture(m_bulkTex);
    if (m_claimsTex.id > 0) UnloadTexture(m_claimsTex);
    if (m_provinceIndexTex.id > 0) UnloadTexture(m_provinceIndexTex);
    for (OverlaySlot& o : m_overlays) {
        if (o.base.id > 0) UnloadTexture(o.base);
        if (o.stripe.id > 0) UnloadTexture(o.stripe);
    }
    if (m_noStripe.id > 0) UnloadTexture(m_noStripe);
    if (m_overlayTarget.id > 0) UnloadRenderTexture(m_overlayTarget);
    if (m_politicalTarget.id > 0) UnloadRenderTexture(m_politicalTarget);
    if (m_politicalOwners.id > 0) UnloadTexture(m_politicalOwners);
    if (m_politicalColours.id > 0) UnloadTexture(m_politicalColours);
    if (m_borderDistance.id > 0) UnloadTexture(m_borderDistance);
    if (m_seaFog.id > 0) UnloadTexture(m_seaFog);
    if (m_politicalShaderTried && m_politicalShader.id > 0) UnloadShader(m_politicalShader);
    if (m_overlayShaderTried && m_overlayShader.id > 0) UnloadShader(m_overlayShader);
    if (m_editorOverlayTex.id > 0) UnloadTexture(m_editorOverlayTex);
    if (m_highlightTex.id > 0) UnloadTexture(m_highlightTex);
    if (m_surface.id > 0) UnloadRenderTexture(m_surface);
    delete m_globe;
}

void MapRenderer::setEditorOverlay(Texture2D tex) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_editorOverlayTex.id > 0) UnloadTexture(m_editorOverlayTex);
    m_editorOverlayTex = tex;
}

void MapRenderer::setHighlight(Texture2D tex, int x, int y) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_highlightTex.id > 0) UnloadTexture(m_highlightTex);
    m_highlightTex = tex;
    m_highlightX = x;
    m_highlightY = y;
}

void MapRenderer::clearHighlight() {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_highlightTex.id > 0) UnloadTexture(m_highlightTex);
    m_highlightTex = Texture2D{};
}

void MapRenderer::setPoliticalTexture(Texture2D tex) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_politicalTex.id > 0) UnloadTexture(m_politicalTex);
    m_politicalTex = tex;
}

void MapRenderer::updatePoliticalTexture(const void* data) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_politicalTex.id > 0)
        UpdateTexture(m_politicalTex, data);
}

void MapRenderer::updatePoliticalTextureRec(const void* rectData, int x, int y, int w, int h) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_politicalTex.id > 0)
        UpdateTextureRec(m_politicalTex, {(float)x, (float)y, (float)w, (float)h}, rectData);
}

// ─── THE BORDER LAYER'S PIXEL ─────────────────────────────────────────────
//
// Two bytes: a luminance the draw tint overrides anyway, and coverage.
//
// It was four, as 0xFFFFFF00|alpha written as a little-endian uint32 into an
// R8G8B8A8 texture. Read that back a byte at a time and it is R=alpha,
// G=B=A=255 -- NOT white-with-alpha, which is what the constant looks like it
// says. So every marked pixel has always drawn fully OPAQUE, and the 180 an
// edge computes and the 50 its neighbour computes have never reached the
// screen: the halo is in the arithmetic and has never been in the picture.
//
// THE LOOK IS UNCHANGED HERE, deliberately. kBorderAlpha is 255 for anything
// marked, which is the pixel that has always been drawn. Correcting it is a
// one-line change -- pass the computed alpha through instead -- and it
// lightens every border on every map, so it is a decision to take on its own
// rather than the side effect of a memory fix. Nothing about the format
// stands in the way: the byte is there either way.
//
// WHY TWO BYTES IS THE POINT. Both draw sites tint with
// ColorAlpha(BLACK, 0.15f), so this texture supplies coverage and nothing
// else; three of its four channels were a constant. At 8192x4096 that is
// 128 MB of heap and 128 MB of GPU, halved. The GPU half is the one that
// matters on a phone: a scenario load builds THREE full-map textures --
// land/sea, political, and this -- and a browser tab's texture budget is not
// the wasm heap the [MEM] lines in Game_Loading.cpp measure.
//
// GRAY_ALPHA is GL_LUMINANCE_ALPHA on the ES2 path the web and Android builds
// take, sampled as (L,L,L,A); the font atlas has always shipped in it, so it
// is a format this build is already known to accept. Desktop GL 3.3 gets
// GL_RG8 and a swizzle, which raylib sets for us.
static constexpr size_t kBorderBpp = 2;
static constexpr uint8_t kBorderMarked = 255;

static inline void writeBorderTexel(uint8_t* dst, uint8_t alpha) {
    dst[0] = 255;                                 // luminance; the tint wins
    dst[1] = alpha ? kBorderMarked : (uint8_t)0;  // coverage
}

// Is this pixel on a province edge? Wraps in x, because the map is a cylinder,
// and counts the top and bottom rows as edges -- which is what the flood fill
// this replaced did by construction, and what the live-paint path below has
// always done. ONE definition now, shared by both, instead of two that agreed
// only by inspection.
static inline bool provEdgeAt(const uint32_t* pixels, int mapW, int mapH,
                              int px, int py) {
    const uint32_t centre = pixels[(size_t)py * mapW + px];
    if (centre == 0) return false;
    const int l = (px == 0) ? mapW - 1 : px - 1;
    const int r = (px == mapW - 1) ? 0 : px + 1;
    return pixels[(size_t)py * mapW + l] != centre ||
           pixels[(size_t)py * mapW + r] != centre ||
           (py == 0 || pixels[(size_t)(py - 1) * mapW + px] != centre) ||
           (py == mapH - 1 || pixels[(size_t)(py + 1) * mapW + px] != centre);
}

// 180 on an edge pixel, 50 on the one-pixel halo around one, 0 elsewhere.
static inline uint8_t borderAlphaAt(const uint32_t* pixels, int mapW, int mapH,
                                    int px, int py) {
    if (provEdgeAt(pixels, mapW, mapH, px, py)) return 180;
    const int l = (px == 0) ? mapW - 1 : px - 1;
    const int r = (px == mapW - 1) ? 0 : px + 1;
    if (provEdgeAt(pixels, mapW, mapH, l, py) ||
        provEdgeAt(pixels, mapW, mapH, r, py) ||
        (py > 0 && provEdgeAt(pixels, mapW, mapH, px, py - 1)) ||
        (py < mapH - 1 && provEdgeAt(pixels, mapW, mapH, px, py + 1))) return 50;
    return 0;
}

// The border layer's coverage, one row at a time, from the province image --
// exactly what computeBorderTexture writes into the layer (marked on an edge
// pixel and on the pixels 4-adjacent to one, x wrapping, nothing beyond the
// top and bottom rows), with the same rolling three rows of edge flags. The
// glow builders read coverage this way so a game does not have to keep the
// layer's 64 MB CPU copy to answer them. Rows must be asked for in order from 0.
namespace {
class BorderCoverageRows {
public:
    BorderCoverageRows(const uint32_t* pixels, int w, int h)
        : m_px(pixels), m_w(w), m_h(h), m_flags((size_t)w * 3, 0), m_out((size_t)w, 0) {}
    const uint8_t* row(int y) {
        uint8_t* prev = &m_flags[(size_t)((y + 2) % 3) * m_w];   // y - 1
        uint8_t* cur  = &m_flags[(size_t)(y % 3) * m_w];
        uint8_t* next = &m_flags[(size_t)((y + 1) % 3) * m_w];
        if (y == 0) { fill(prev, -1); fill(cur, 0); }
        fill(next, y + 1);
        for (int x = 0; x < m_w; ++x) {
            const int l = (x == 0) ? m_w - 1 : x - 1;
            const int r = (x == m_w - 1) ? 0 : x + 1;
            m_out[(size_t)x] = (cur[x] || cur[l] || cur[r] || prev[x] || next[x]) ? kBorderMarked : 0;
        }
        return m_out.data();
    }
private:
    void fill(uint8_t* out, int y) {
        if (y < 0 || y >= m_h) { std::fill(out, out + m_w, (uint8_t)0); return; }
        for (int x = 0; x < m_w; ++x) out[x] = provEdgeAt(m_px, m_w, m_h, x, y) ? 1 : 0;
    }
    const uint32_t* m_px;
    int m_w, m_h;
    std::vector<uint8_t> m_flags, m_out;
};
}  // namespace

void MapRenderer::updateBorderRegion(const Color* provPixels, int mapW, int mapH,
                                     int rx, int ry, int rw, int rh) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_borderTex.id == 0 || provPixels == nullptr || m_borderPixels.empty()) return;
    // Expand by 2 so border/halo transitions at the rect edge recompute correctly
    int x0 = std::max(0, rx - 2), y0 = std::max(0, ry - 2);
    int x1 = std::min(mapW - 1, rx + rw + 1), y1 = std::min(mapH - 1, ry + rh + 1);
    if (x0 > x1 || y0 > y1) return;

    const auto* pixels = reinterpret_cast<const uint32_t*>(provPixels);
    const int w = x1 - x0 + 1, h = y1 - y0 + 1;
    std::vector<uint8_t> rect((size_t)w * h * kBorderBpp, 0);
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const uint8_t a = borderAlphaAt(pixels, mapW, mapH, px, py);
            writeBorderTexel(&rect[((size_t)(py - y0) * w + (px - x0)) * kBorderBpp], a);
            writeBorderTexel(&m_borderPixels[((size_t)py * mapW + px) * kBorderBpp], a);
        }
    }
    UpdateTextureRec(m_borderTex, {(float)x0, (float)y0, (float)w, (float)h}, rect.data());
}

// ─── Province-coloured overlays ───────────────────────────────────────────
//
// The colour tables are painted into one map-sized render target when they
// change, and the target is drawn like the images it replaces: one texture
// read per pixel, filtered by the GPU as before. Colouring every frame in a
// shader instead (four id lookups and eight table lookups per pixel) cost the
// overlay views two thirds of their frame rate.
//
// Painting is one fragment per map texel, so the lookup is NEAREST and exact.
// highp: texel coordinates on an 8192-wide map need more than the 11 bits of
// mantissa mediump promises.
namespace {
const char* kOverlayFragEs = R"(#version 100
precision highp float;
varying vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D overlayBase;
uniform sampler2D overlayStripe;
uniform vec2 mapSize;
void main() {
    vec2 texel = floor(fragTexCoord * mapSize);
    vec4 s = texture2D(texture0, (texel + 0.5) / mapSize);
    float id = floor(s.r * 255.0 + 0.5) + 256.0 * floor(s.a * 255.0 + 0.5);
    vec2 uv = (vec2(mod(id, 256.0), floor(id / 256.0)) + 0.5) / 256.0;
    vec4 c = texture2D(overlayBase, uv);
    vec4 st = texture2D(overlayStripe, uv);
    if (st.a > 0.0 && mod(texel.x + texel.y, 10.0) < 4.0) c = st;
    gl_FragColor = c;
})";

const char* kOverlayFrag330 = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D overlayBase;
uniform sampler2D overlayStripe;
uniform vec2 mapSize;
out vec4 finalColor;
void main() {
    vec2 texel = floor(fragTexCoord * mapSize);
    vec4 s = texture(texture0, (texel + 0.5) / mapSize);
    float id = floor(s.r * 255.0 + 0.5) + 256.0 * floor(s.a * 255.0 + 0.5);
    vec2 uv = (vec2(mod(id, 256.0), floor(id / 256.0)) + 0.5) / 256.0;
    vec4 c = texture(overlayBase, uv);
    vec4 st = texture(overlayStripe, uv);
    if (st.a > 0.0 && mod(texel.x + texel.y, 10.0) < 4.0) c = st;
    finalColor = c;
})";

// The political layer: owner of this texel's province, its distance from a
// border, and whether a 4-neighbour inside the map belongs to someone else --
// then one lookup in the colour table the CPU filled with the exact values.
// No arithmetic on colours here, so nothing can round differently.
const char* kPoliticalFragEs = R"(#version 100
precision highp float;
varying vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D owners;
uniform sampler2D colours;
uniform sampler2D borderDistance;
uniform sampler2D seaFog;
uniform float fogOn;
uniform vec2 mapSize;
uniform float rows;
vec4 ownerEntry(vec2 texel) {
    vec4 s = texture2D(texture0, (texel + 0.5) / mapSize);
    float id = floor(s.r * 255.0 + 0.5) + 256.0 * floor(s.a * 255.0 + 0.5);
    return texture2D(owners, (vec2(mod(id, 256.0), floor(id / 256.0)) + 0.5) / 256.0);
}
float ownerAt(vec2 texel) {
    vec4 o = ownerEntry(texel);
    return floor(o.r * 255.0 + 0.5) + 256.0 * floor(o.g * 255.0 + 0.5);
}
void main() {
    vec2 texel = floor(fragTexCoord * mapSize);
    vec4 own = ownerEntry(texel);
    float cid = floor(own.r * 255.0 + 0.5) + 256.0 * floor(own.g * 255.0 + 0.5);
    float row = floor(own.b * 255.0 + 0.5) + 256.0 * floor(own.a * 255.0 + 0.5);
    float d = min(floor(texture2D(borderDistance, (texel + 0.5) / mapSize).r * 255.0 + 0.5), 63.0);
    float edge = 0.0;
    if (cid > 0.0) {
        if ((texel.x > 0.0 && ownerAt(texel + vec2(-1.0, 0.0)) != cid) ||
            (texel.x < mapSize.x - 1.0 && ownerAt(texel + vec2(1.0, 0.0)) != cid) ||
            (texel.y > 0.0 && ownerAt(texel + vec2(0.0, -1.0)) != cid) ||
            (texel.y < mapSize.y - 1.0 && ownerAt(texel + vec2(0.0, 1.0)) != cid)) edge = 1.0;
    }
    vec4 c = texture2D(colours, (vec2(d + 64.0 * edge, row) + 0.5) / vec2(128.0, rows));
    if (fogOn > 0.5) {
        vec4 s = texture2D(texture0, (texel + 0.5) / mapSize);
        if (floor(s.r * 255.0 + 0.5) + floor(s.a * 255.0 + 0.5) < 0.5) {   // sea
            float seen = texture2D(seaFog, (texel + 0.5) / mapSize).r;
            c.rgb *= mix(0.42, 1.0, seen);
        }
    }
    gl_FragColor = c;
})";

const char* kPoliticalFrag330 = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform sampler2D owners;
uniform sampler2D colours;
uniform sampler2D borderDistance;
uniform sampler2D seaFog;
uniform float fogOn;
uniform vec2 mapSize;
uniform float rows;
out vec4 finalColor;
vec4 ownerEntry(vec2 texel) {
    vec4 s = texture(texture0, (texel + 0.5) / mapSize);
    float id = floor(s.r * 255.0 + 0.5) + 256.0 * floor(s.a * 255.0 + 0.5);
    return texture(owners, (vec2(mod(id, 256.0), floor(id / 256.0)) + 0.5) / 256.0);
}
float ownerAt(vec2 texel) {
    vec4 o = ownerEntry(texel);
    return floor(o.r * 255.0 + 0.5) + 256.0 * floor(o.g * 255.0 + 0.5);
}
void main() {
    vec2 texel = floor(fragTexCoord * mapSize);
    vec4 own = ownerEntry(texel);
    float cid = floor(own.r * 255.0 + 0.5) + 256.0 * floor(own.g * 255.0 + 0.5);
    float row = floor(own.b * 255.0 + 0.5) + 256.0 * floor(own.a * 255.0 + 0.5);
    float d = min(floor(texture(borderDistance, (texel + 0.5) / mapSize).r * 255.0 + 0.5), 63.0);
    float edge = 0.0;
    if (cid > 0.0) {
        if ((texel.x > 0.0 && ownerAt(texel + vec2(-1.0, 0.0)) != cid) ||
            (texel.x < mapSize.x - 1.0 && ownerAt(texel + vec2(1.0, 0.0)) != cid) ||
            (texel.y > 0.0 && ownerAt(texel + vec2(0.0, -1.0)) != cid) ||
            (texel.y < mapSize.y - 1.0 && ownerAt(texel + vec2(0.0, 1.0)) != cid)) edge = 1.0;
    }
    vec4 c = texture(colours, (vec2(d + 64.0 * edge, row) + 0.5) / vec2(128.0, rows));
    if (fogOn > 0.5) {
        vec4 s = texture(texture0, (texel + 0.5) / mapSize);
        if (floor(s.r * 255.0 + 0.5) + floor(s.a * 255.0 + 0.5) < 0.5) {   // sea
            float seen = texture(seaFog, (texel + 0.5) / mapSize).r;
            c.rgb *= mix(0.42, 1.0, seen);
        }
    }
    finalColor = c;
})";

#if defined(GRAPHICS_API_OPENGL_ES2) || defined(PLATFORM_ANDROID) || defined(PLATFORM_WEB)
constexpr bool kOverlayEs = true;
#else
constexpr bool kOverlayEs = false;
#endif

// Software rendering (OD_SOFTWARE_RENDER, raylib's rlsw): no shaders, so the
// two paint passes above run on the CPU instead -- see paintPoliticalCpu.
#if defined(OD_SOFTWARE_RENDER)
constexpr bool kCpuPaint = true;
#else
constexpr bool kCpuPaint = false;
#endif

Texture2D makeTableTexture(int w, int h) {
    Image img = GenImageColor(w, h, BLANK);
    Texture2D t = LoadTextureFromImage(img);
    UnloadImage(img);
    SetTextureFilter(t, TEXTURE_FILTER_POINT);
    SetTextureWrap(t, TEXTURE_WRAP_CLAMP);
    return t;
}

void uploadTable(Texture2D& tex, const std::vector<Color>& colours) {
    constexpr int N = MapRenderer::kOverlayEntries;
    if (tex.id == 0) tex = makeTableTexture(256, N / 256);
    std::vector<Color> full(N, Color{0, 0, 0, 0});
    std::copy_n(colours.begin(), std::min<size_t>(colours.size(), N), full.begin());
    UpdateTexture(tex, full.data());
}
// The largest map texture this GL accepts. Desktop returns 8192-16384 and the
// whole map fits; mobile WebGL is commonly 4096 (some 2048). Queried once.
// OD_MAP_TEXCAP overrides it -- the only way to exercise the reduced path on a
// desktop GPU whose real ceiling is far higher.
int mapTexCap() {
    static const int cap = [] {
        if (const char* e = getenv("OD_MAP_TEXCAP")) { int v = atoi(e); if (v >= 256) return v; }
#ifdef __EMSCRIPTEN__
        // Web, and especially mobile web, is memory-bound, not ceiling-bound: a
        // phone's GL ceiling is commonly 16384, so the whole 8192-wide map fits
        // and NOTHING downscales -- yet those full-size layers (index + the
        // political and border render targets) are hundreds of MB of GPU memory
        // that, on top of the wasm heap, get an iOS tab killed on map load.
        // So cap well below the ceiling on web. 4096 keeps a world map crisp at
        // any sane zoom while quartering those layers. Tunable live with
        // ?texcap=N (N>=256) so the right cap can be measured on the device
        // without a rebuild.
        int q = EM_ASM_INT({
            try { var m = new URLSearchParams(location.search).get('texcap');
                  var v = m ? (parseInt(m, 10) | 0) : 0; return (v >= 256) ? v : 0; }
            catch (e) { return 0; }
        });
        if (q >= 256) return q;
        int glmax = 0; glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glmax);
        const int def = 4096;
        return (glmax >= 256 && glmax < def) ? glmax : def;
#elif defined(PLATFORM_ANDROID)
        // As on web, and for the same reason: memory, not the GL ceiling. A
        // phone reports 8192 or 16384, and the full-size political target at
        // 8192x4096 is 128 MB of a GPU heap shared with everything else. If it
        // cannot be made the map is simply black -- which is what an Android 13
        // phone showed on 1.4.0b, with every panel and the selection outline
        // drawing over nothing.
        {
            int glmax = 0; glGetIntegerv(GL_MAX_TEXTURE_SIZE, &glmax);
            const int def = 4096;
            return (glmax >= 256 && glmax < def) ? glmax : def;
        }
#elif defined(OD_SOFTWARE_RENDER)
        // rlsw (OD_SOFTWARE_RENDER) has no GL driver to ask and no texture
        // ceiling but memory; 4096 keeps the composited layers to tens of MB.
        return 4096;
#elif defined(OD_SERVER)
        // Headless builds (the server, OrderValidationTest) link no GL and draw
        // nothing, so there is no driver to ask; the cap is never used to size a
        // texture there.
        return 16384;
#else
        int v = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &v);
        return v >= 256 ? v : 16384;   // a sane floor if the query answers nothing
#endif
    }();
    return cap;
}

// The power-of-two factor that brings a `w`x`h` map texture within the ceiling.
// 1 on any GL that can hold the map outright, so nothing changes off mobile.
int mapDownscale(int w, int h) {
    const int cap = mapTexCap();
    int f = 1;
    while (w / f > cap || h / f > cap) f *= 2;
    return f;
}

}  // namespace

// The index texture's two bytes per texel (low, high), kept as the id itself
// for the software paint passes.
static void keepCpuIndex(std::vector<uint16_t>& out, int& ow, int& oh,
                         const std::vector<uint8_t>& ids, int w, int h) {
    out.resize((size_t)w * h);
    for (size_t i = 0; i < out.size(); ++i) out[i] = (uint16_t)(ids[i * 2] | (ids[i * 2 + 1] << 8));
    ow = w;
    oh = h;
}

void MapRenderer::setProvinceIndex(const Image& provinces) {
    if (!provinces.data || provinces.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8) return;
    // THE MAP MUST FIT THE GL. The province index is as wide as the map (8192
    // on the world); where the GL will not hold that it is point-sampled down
    // to one that fits -- the ids are picked, never blended, so a province is
    // still a province, with a border a pixel or two coarser. The id lookup for
    // a click runs on the CPU over the full-resolution image, not this texture,
    // so hit-testing keeps its full precision regardless.
    const int fw = provinces.width, fh = provinces.height;
    const int f = mapDownscale(fw, fh);
    const int w = fw / f, h = fh / f;
    const size_t n = (size_t)w * h;
    // Two bytes per pixel, low then high: GRAY_ALPHA, which samples as
    // (lo, lo, lo, hi) on every GL this game runs on.
    std::vector<uint8_t> ids(n * 2);
    const auto* px = (const Color*)provinces.data;
    bool wide = false;
    for (int y = 0; y < h; ++y) {
        const int sy = (f == 1) ? y : std::min(fh - 1, y * f + f / 2);
        for (int x = 0; x < w; ++x) {
            const int sx = (f == 1) ? x : std::min(fw - 1, x * f + f / 2);
            const Color c = px[(size_t)sy * fw + sx];
            if (c.r) wide = true;   // id past 65535: the table cannot hold it
            const size_t i = (size_t)y * w + x;
            ids[i * 2] = c.b;
            ids[i * 2 + 1] = c.r ? 0 : c.g;
        }
    }
    if (wide) TraceLog(LOG_WARNING, "MAP: province ids above 65535 draw as sea in overlays");
    if (f != 1) TraceLog(LOG_INFO, "MAP: index downscaled %dx%d -> %dx%d (GL cap %d)", fw, fh, w, h, mapTexCap());
    if (kCpuPaint) keepCpuIndex(m_cpuIndex, m_cpuIndexW, m_cpuIndexH, ids, w, h);
    if (m_provinceIndexTex.id > 0) UnloadTexture(m_provinceIndexTex);
    Image img{};
    img.data = ids.data();
    img.width = w;
    img.height = h;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_GRAY_ALPHA;
    m_provinceIndexTex = LoadTextureFromImage(img);
    // NEAREST: the shader does the blending, after the lookup.
    SetTextureFilter(m_provinceIndexTex, TEXTURE_FILTER_POINT);
    m_surfaceDirty = true;
}

// From a ProvinceMap, whichever form it is in. The RGBA image is the fast path
// and the only one off mobile; when Risky RAM loaded the map compact (no image
// ever decoded), the same id -- the one the overlays and the picker read through
// idAt() -- is read here, point-sampled down by the same factor, and encoded as
// the same two bytes. The texture out is identical; only where the id came from
// differs.
void MapRenderer::setProvinceIndex(const ProvinceMap& pm) {
    if (pm.getImage().data) { setProvinceIndex(pm.getImage()); return; }
    const int fw = pm.getWidth(), fh = pm.getHeight();
    if (fw <= 0 || fh <= 0) return;
    const int f = mapDownscale(fw, fh);
    const int w = fw / f, h = fh / f;
    std::vector<uint8_t> ids((size_t)w * h * 2);
    bool wide = false;
    for (int y = 0; y < h; ++y) {
        Audio::get().pump();
        const int sy = (f == 1) ? y : std::min(fh - 1, y * f + f / 2);
        for (int x = 0; x < w; ++x) {
            const int sx = (f == 1) ? x : std::min(fw - 1, x * f + f / 2);
            const int id = pm.idAt((size_t)sy * fw + sx);
            if (id > 65535) wide = true;
            const size_t i = (size_t)y * w + x;
            ids[i * 2]     = (uint8_t)(id & 0xFF);
            ids[i * 2 + 1] = (id > 65535) ? 0 : (uint8_t)((id >> 8) & 0xFF);
        }
    }
    if (wide) TraceLog(LOG_WARNING, "MAP: province ids above 65535 draw as sea in overlays");
    if (f != 1) TraceLog(LOG_INFO, "MAP: index (compact) downscaled %dx%d -> %dx%d", fw, fh, w, h);
    if (kCpuPaint) keepCpuIndex(m_cpuIndex, m_cpuIndexW, m_cpuIndexH, ids, w, h);
    if (m_provinceIndexTex.id > 0) UnloadTexture(m_provinceIndexTex);
    Image img{};
    img.data = ids.data();
    img.width = w;
    img.height = h;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_GRAY_ALPHA;
    m_provinceIndexTex = LoadTextureFromImage(img);
    SetTextureFilter(m_provinceIndexTex, TEXTURE_FILTER_POINT);
    m_surfaceDirty = true;
}

void MapRenderer::setOverlayColours(Overlay which, const std::vector<Color>& base,
                                    const std::vector<Color>* stripe) {
    OverlaySlot& slot = m_overlays[(int)which];
    uploadTable(slot.base, base);
    if (stripe) uploadTable(slot.stripe, *stripe);
    else if (slot.stripe.id > 0) { UnloadTexture(slot.stripe); slot.stripe = Texture2D{}; }
    if (kCpuPaint) {
        slot.cpuBase = base;
        if (stripe) slot.cpuStripe = *stripe; else slot.cpuStripe.clear();
    }
    slot.active = true;
    if (m_overlayPainted == (int)which) m_overlayPainted = -1;   // repaint before next draw
}

void MapRenderer::clearOverlay(Overlay which) {
    m_overlays[(int)which].active = false;
}

bool MapRenderer::overlayReady(Overlay which) const {
    return m_provinceIndexTex.id > 0 && m_overlays[(int)which].active;
}

// A map-sized paint target. Colour only: LoadRenderTexture would add a depth
// buffer the size of the map -- another 128 MB -- that a flat paint never
// tests against. Bilinear and repeating across the seam, as the images these
// replace were.
RenderTexture2D MapRenderer::makeTarget(int w, int h) {
    RenderTexture2D t{};
    t.texture.id = rlLoadTexture(nullptr, w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
    t.texture.width = w;
    t.texture.height = h;
    t.texture.mipmaps = 1;
    t.texture.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    t.id = rlLoadFramebuffer();
    rlFramebufferAttach(t.id, t.texture.id, kRlAttachmentColor0, kRlAttachmentTexture2D, 0);
    if (t.id == 0 || !rlFramebufferComplete(t.id)) {
        TraceLog(LOG_WARNING, "MAP: a %dx%d paint target could not be created", w, h);
        if (t.id > 0 || t.texture.id > 0) UnloadRenderTexture(t);
        return RenderTexture2D{};
    }
    SetTextureFilter(t.texture, TEXTURE_FILTER_BILINEAR);
    SetTextureWrap(t.texture, TEXTURE_WRAP_REPEAT);
    return t;
}

void MapRenderer::setPoliticalOwners(const std::vector<uint16_t>& owners, const std::vector<uint16_t>& rows) {
    constexpr int N = kOverlayEntries;
    // RGBA: owner low, owner high, row low, row high.
    std::vector<uint8_t> bytes((size_t)N * 4, 0);
    for (size_t i = 0; i < (size_t)N; ++i) {
        const uint16_t o = i < owners.size() ? owners[i] : 0, r = i < rows.size() ? rows[i] : 0;
        bytes[i * 4] = (uint8_t)(o & 0xFF);
        bytes[i * 4 + 1] = (uint8_t)(o >> 8);
        bytes[i * 4 + 2] = (uint8_t)(r & 0xFF);
        bytes[i * 4 + 3] = (uint8_t)(r >> 8);
    }
    if (kCpuPaint) m_cpuOwners = bytes;
    if (m_politicalOwners.id == 0) {
        Image img{bytes.data(), 256, N / 256, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
        m_politicalOwners = LoadTextureFromImage(img);
        SetTextureFilter(m_politicalOwners, TEXTURE_FILTER_POINT);
        SetTextureWrap(m_politicalOwners, TEXTURE_WRAP_CLAMP);
    } else {
        UpdateTexture(m_politicalOwners, bytes.data());
    }
    m_politicalStale = true;
}

void MapRenderer::setPoliticalColours(const std::vector<Color>& colours, int rows) {
    if (rows <= 0 || colours.size() < (size_t)rows * kPoliticalColumns) return;
    if (kCpuPaint) m_cpuColours.assign(colours.begin(), colours.begin() + (size_t)rows * kPoliticalColumns);
    if (m_politicalColours.id == 0 || rows != m_politicalRows) {
        if (m_politicalColours.id > 0) UnloadTexture(m_politicalColours);
        Image img{(void*)colours.data(), kPoliticalColumns, rows, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
        m_politicalColours = LoadTextureFromImage(img);
        SetTextureFilter(m_politicalColours, TEXTURE_FILTER_POINT);
        SetTextureWrap(m_politicalColours, TEXTURE_WRAP_CLAMP);
        m_politicalRows = rows;
    } else {
        UpdateTexture(m_politicalColours, colours.data());
    }
    m_politicalStale = true;
}

void MapRenderer::setBorderDistance(const std::vector<uint8_t>& distance, int fw, int fh) {
    if (distance.size() != (size_t)fw * fh) return;
    // Downscaled by the SAME factor as the province index (same full map dims,
    // same ceiling), so the two textures and the mapSize the shader derives
    // from them stay the one resolution. The distance is a gradient width in
    // source pixels; point-sampling it coarser just widens the border shade a
    // little, which only shows on a GL that could not hold the map anyway.
    const int f = mapDownscale(fw, fh);
    const int w = fw / f, h = fh / f;
    std::vector<uint8_t> small;
    const uint8_t* src = distance.data();
    if (f != 1) {
        small.resize((size_t)w * h);
        for (int y = 0; y < h; ++y) {
            const int sy = std::min(fh - 1, y * f + f / 2);
            for (int x = 0; x < w; ++x)
                small[(size_t)y * w + x] = distance[(size_t)sy * fw + std::min(fw - 1, x * f + f / 2)];
        }
        src = small.data();
    }
    // A new texture each time rather than an update, for the reason in the
    // header: the Mac keeps copies of a texture that is written after it is
    // made. This changes when a border moves, at most once a turn.
    if (kCpuPaint) m_cpuDistance.assign(src, src + (size_t)w * h);
    if (m_borderDistance.id > 0) UnloadTexture(m_borderDistance);
    Image img{(void*)src, w, h, 1, PIXELFORMAT_UNCOMPRESSED_GRAYSCALE};
    m_borderDistance = LoadTextureFromImage(img);
    SetTextureFilter(m_borderDistance, TEXTURE_FILTER_POINT);
    if (m_politicalTarget.id == 0) m_politicalTarget = makeTarget(w, h);
    m_politicalStale = true;
}

// Fog of war at sea: a coarse "has this water been seen" mask, 255 seen, 0 not.
// Sampled with bilinear filtering, so the edge of sight is soft rather than a
// staircase of eighth-scale pixels. Rebuilt once a turn at most.
void MapRenderer::setSeaFog(const std::vector<uint8_t>& mask, int w, int h) {
    if (w <= 0 || h <= 0 || mask.size() != (size_t)w * h) return;
    if (kCpuPaint) { m_cpuSeaFog = mask; m_cpuSeaFogW = w; m_cpuSeaFogH = h; }
    if (m_seaFog.id > 0) UnloadTexture(m_seaFog);
    Image img{(void*)mask.data(), w, h, 1, PIXELFORMAT_UNCOMPRESSED_GRAYSCALE};
    m_seaFog = LoadTextureFromImage(img);
    SetTextureFilter(m_seaFog, TEXTURE_FILTER_BILINEAR);
    SetTextureWrap(m_seaFog, TEXTURE_WRAP_REPEAT);   // the map wraps east-west
    m_seaFogOn = true;
    m_politicalStale = true;
}

void MapRenderer::clearSeaFog() {
    if (!m_seaFogOn) return;
    m_seaFogOn = false;
    m_politicalStale = true;
}

void MapRenderer::preparePolitical() {
    if (!m_politicalStale || m_politicalTarget.id == 0 || m_provinceIndexTex.id == 0 ||
        m_politicalOwners.id == 0 || m_politicalColours.id == 0 || m_borderDistance.id == 0)
        return;
    if (kCpuPaint) {
        paintPoliticalCpu();
        m_politicalStale = false;
        m_surfaceDirty = true;
        return;
    }
    if (!m_politicalShaderTried) {
        m_politicalShaderTried = true;
        m_politicalShader = LoadShaderFromMemory(nullptr, kOverlayEs ? kPoliticalFragEs : kPoliticalFrag330);
        m_locPolOwners = GetShaderLocation(m_politicalShader, "owners");
        m_locPolColours = GetShaderLocation(m_politicalShader, "colours");
        m_locPolDistance = GetShaderLocation(m_politicalShader, "borderDistance");
        m_locPolMapSize = GetShaderLocation(m_politicalShader, "mapSize");
        m_locPolRows = GetShaderLocation(m_politicalShader, "rows");
        m_locPolSeaFog = GetShaderLocation(m_politicalShader, "seaFog");
        m_locPolFogOn = GetShaderLocation(m_politicalShader, "fogOn");
        // raylib falls back to its default shader without a word, and that
        // copies the province index straight through: alpha becomes id>>8,
        // near zero, and the whole map draws as transparent black. Say so, so
        // a phone's log names the cause.
        if (!IsShaderValid(m_politicalShader) || m_politicalShader.id == rlGetShaderIdDefault())
            TraceLog(LOG_ERROR, "MAP: the political shader did not compile on this GPU; the map will be blank");
    }
    // A sampler must always be bound to something: without fog it is a 1x1
    // "seen" texel and fogOn is 0, so the shader never reads it.
    if (m_seaFog.id == 0) {
        uint8_t one = 255;
        Image img{&one, 1, 1, 1, PIXELFORMAT_UNCOMPRESSED_GRAYSCALE};
        m_seaFog = LoadTextureFromImage(img);
    }
    const int w = m_provinceIndexTex.width, h = m_provinceIndexTex.height;
    // A clip rectangle left on by whatever screen asked for the map first must
    // not cut a piece out of the whole-map paint, which is made once and kept.
    rlDrawRenderBatchActive();
    rlDisableScissorTest();
    BeginTextureMode(m_politicalTarget);
    rlSetBlendFactors(kGlOne, kGlZero, kGlFuncAdd);
    BeginBlendMode(BLEND_CUSTOM);
    BeginShaderMode(m_politicalShader);
    SetShaderValueTexture(m_politicalShader, m_locPolOwners, m_politicalOwners);
    SetShaderValueTexture(m_politicalShader, m_locPolColours, m_politicalColours);
    SetShaderValueTexture(m_politicalShader, m_locPolDistance, m_borderDistance);
    const float size[2] = {(float)w, (float)h};
    SetShaderValue(m_politicalShader, m_locPolMapSize, size, SHADER_UNIFORM_VEC2);
    const float rows = (float)m_politicalRows;
    SetShaderValue(m_politicalShader, m_locPolRows, &rows, SHADER_UNIFORM_FLOAT);
    SetShaderValueTexture(m_politicalShader, m_locPolSeaFog, m_seaFog);
    const float fogOn = m_seaFogOn ? 1.0f : 0.0f;
    SetShaderValue(m_politicalShader, m_locPolFogOn, &fogOn, SHADER_UNIFORM_FLOAT);
    DrawTexturePro(m_provinceIndexTex, {0.0f, 0.0f, (float)w, -(float)h}, {0.0f, 0.0f, (float)w, (float)h},
                   {0.0f, 0.0f}, 0.0f, WHITE);
    EndShaderMode();
    EndBlendMode();
    EndTextureMode();
    m_politicalStale = false;
    m_surfaceDirty = true;   // the globe samples a composite of these
}

// ── The two paint passes, on the CPU ──
//
// What kPoliticalFrag330 and kOverlayFrag330 compute, texel for texel, for a
// build with no shaders (OD_SOFTWARE_RENDER). Both are table lookups with no
// arithmetic on colour -- the property the shaders were written to have -- so
// the result is the same picture, not an approximation of it. The one
// exception is the sea-fog mask, which the GPU samples bilinearly and this
// samples the same way. Once a turn at most, like the shader pass it replaces.
void MapRenderer::paintPoliticalCpu() {
    const int w = m_cpuIndexW, h = m_cpuIndexH;
    if (w <= 0 || h <= 0 || m_cpuOwners.empty() || m_cpuColours.empty() ||
        m_cpuDistance.size() != (size_t)w * h ||
        m_politicalTarget.texture.width != w || m_politicalTarget.texture.height != h)
        return;
    const int rows = m_politicalRows;
    const uint16_t* idx = m_cpuIndex.data();
    auto ownerOf = [&](size_t i) -> int {
        const uint8_t* o = &m_cpuOwners[(size_t)idx[i] * 4];
        return o[0] | (o[1] << 8);
    };
    auto fogAt = [&](int x, int y) -> float {
        if (!m_seaFogOn || m_cpuSeaFog.empty()) return 1.0f;
        // Bilinear, wrapping east-west and clamped north-south, as the texture is.
        const float fx = (x + 0.5f) / w * m_cpuSeaFogW - 0.5f, fy = (y + 0.5f) / h * m_cpuSeaFogH - 0.5f;
        const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
        const float tx = fx - x0, ty = fy - y0;
        auto at = [&](int xx, int yy) {
            xx = ((xx % m_cpuSeaFogW) + m_cpuSeaFogW) % m_cpuSeaFogW;
            yy = std::clamp(yy, 0, m_cpuSeaFogH - 1);
            return m_cpuSeaFog[(size_t)yy * m_cpuSeaFogW + xx] / 255.0f;
        };
        const float a = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * tx;
        const float b = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * tx;
        return a + (b - a) * ty;
    };
    std::vector<Color> out((size_t)w * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x;
            const uint8_t* own = &m_cpuOwners[(size_t)idx[i] * 4];
            const int cid = own[0] | (own[1] << 8);
            const int row = std::min(own[2] | (own[3] << 8), std::max(rows - 1, 0));
            const int d = std::min<int>(m_cpuDistance[i], 63);
            int edge = 0;
            if (cid > 0 && ((x > 0 && ownerOf(i - 1) != cid) || (x < w - 1 && ownerOf(i + 1) != cid) ||
                            (y > 0 && ownerOf(i - w) != cid) || (y < h - 1 && ownerOf(i + w) != cid)))
                edge = 1;
            Color c = m_cpuColours[(size_t)row * kPoliticalColumns + d + 64 * edge];
            if (m_seaFogOn && idx[i] == 0) {   // sea
                const float k = 0.42f + (1.0f - 0.42f) * fogAt(x, y);
                c.r = (unsigned char)(c.r * k);
                c.g = (unsigned char)(c.g * k);
                c.b = (unsigned char)(c.b * k);
            }
            out[i] = c;
        }
    }
    UpdateTexture(m_politicalTarget.texture, out.data());
}

void MapRenderer::paintOverlayCpu(const OverlaySlot& slot) {
    const int w = m_cpuIndexW, h = m_cpuIndexH;
    if (w <= 0 || h <= 0 || m_overlayTarget.texture.width != w || m_overlayTarget.texture.height != h) return;
    const Color clear{0, 0, 0, 0};
    std::vector<Color> out((size_t)w * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = (size_t)y * w + x;
            const uint16_t id = m_cpuIndex[i];
            Color c = id < slot.cpuBase.size() ? slot.cpuBase[id] : clear;
            if (id < slot.cpuStripe.size() && slot.cpuStripe[id].a > 0 && (x + y) % 10 < 4) c = slot.cpuStripe[id];
            out[i] = c;
        }
    }
    UpdateTexture(m_overlayTarget.texture, out.data());
}

int MapRenderer::wantedOverlay() const {
    if (m_showClaims && overlayReady(Overlay::Claims)) return (int)Overlay::Claims;
    if (m_showClaims && m_claimsTex.id > 0) return -1;   // the editor's image
    if (m_showResource >= 0 && overlayReady(Overlay::Resource)) return (int)Overlay::Resource;
    if ((m_showRelations || m_showPopulation) && overlayReady(Overlay::Population))
        return (int)Overlay::Population;
    return -1;
}

void MapRenderer::prepareOverlay() {
    const int want = wantedOverlay();
    if (want < 0 || want == m_overlayPainted) return;
    const int w = m_provinceIndexTex.width, h = m_provinceIndexTex.height;
    if (m_overlayTarget.id == 0) m_overlayTarget = makeTarget(w, h);
    if (m_overlayTarget.id == 0) return;
    if (kCpuPaint) {
        paintOverlayCpu(m_overlays[want]);
        m_overlayPainted = want;
        m_surfaceDirty = true;
        return;
    }
    if (!m_overlayShaderTried) {
        m_overlayShaderTried = true;
        m_overlayShader = LoadShaderFromMemory(nullptr, kOverlayEs ? kOverlayFragEs : kOverlayFrag330);
        m_locOverlayBase = GetShaderLocation(m_overlayShader, "overlayBase");
        m_locOverlayStripe = GetShaderLocation(m_overlayShader, "overlayStripe");
        m_locOverlayMapSize = GetShaderLocation(m_overlayShader, "mapSize");
        m_noStripe = makeTableTexture(1, 1);
    }
    const OverlaySlot& slot = m_overlays[want];
    BeginTextureMode(m_overlayTarget);
    // Written straight, not blended: a claims colour is translucent, and
    // blending it over the cleared target would square its alpha.
    rlSetBlendFactors(kGlOne, kGlZero, kGlFuncAdd);
    BeginBlendMode(BLEND_CUSTOM);
    BeginShaderMode(m_overlayShader);
    SetShaderValueTexture(m_overlayShader, m_locOverlayBase, slot.base);
    SetShaderValueTexture(m_overlayShader, m_locOverlayStripe, slot.stripe.id > 0 ? slot.stripe : m_noStripe);
    const float size[2] = {(float)w, (float)h};
    SetShaderValue(m_overlayShader, m_locOverlayMapSize, size, SHADER_UNIFORM_VEC2);
    // Negative source height: a render target is stored bottom-up, and this
    // flips it back so the target samples the right way up (see buildSurface).
    DrawTexturePro(m_provinceIndexTex, {0.0f, 0.0f, (float)w, -(float)h}, {0.0f, 0.0f, (float)w, (float)h},
                   {0.0f, 0.0f}, 0.0f, WHITE);
    EndShaderMode();
    EndBlendMode();
    EndTextureMode();
    m_overlayPainted = want;
    m_surfaceDirty = true;   // the globe samples a composite of these
}

void MapRenderer::setClaimsTexture(Texture2D tex) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_claimsTex.id > 0) UnloadTexture(m_claimsTex);
    m_claimsTex = tex;
}

void MapRenderer::updateClaimsTexture(const void* data) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_claimsTex.id > 0)
        UpdateTexture(m_claimsTex, data);
}

void MapRenderer::updateClaimsTextureRec(const void* rectData, int x, int y, int w, int h) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_claimsTex.id > 0)
        UpdateTextureRec(m_claimsTex, {(float)x, (float)y, (float)w, (float)h}, rectData);
}

void MapRenderer::computeBorderTexture(const Image& provImage) {
    m_borderRasterGen = 0;   // built from pixels, not a known raster generation
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (provImage.data == nullptr) return;

    const int mapW = provImage.width;
    const int mapH = provImage.height;
    const auto* pixels = static_cast<const uint32_t*>(provImage.data);

    // ─── WHAT THIS USED TO COST, AND WHY IT MATTERED ──────────────────────
    //
    // This is the phase an iPhone died in: the loading bar reached 40%,
    // "Initializing renderer", and the tab was gone. It was not the texture
    // upload. It was the three full-map working buffers this function held at
    // once, on an 8192x4096 map:
    //
    //     borderDist    vector<int>       128 MB   a distance field
    //     queue         vector<QEntry>     31 MB   4.1 M BFS entries, and a
    //                                              push_back doubling makes
    //                                              the peak twice that
    //     borderPixels  vector<uint32_t>  128 MB   built, then COPIED into
    //     m_borderPixels                  128 MB   ...this, both live at once
    //
    // ~450 MB, all transient. Transient does not help: the wasm heap only ever
    // grows, so a spike the allocator hands straight back still raises the
    // tab's high-water mark for good, and the high-water mark is what Safari
    // kills on.
    //
    // None of it was needed. The distance field was only ever read as "is d
    // 0, 1, or more" -- and the BFS never expanded past 1, so it computed
    // nothing beyond "is this pixel an edge, or next to one". That is two
    // local tests, and the live-paint path above had been computing them
    // directly all along.
    //
    // So: no distance field, no queue, no second output buffer. Three rows of
    // edge flags -- 24 KB at this width -- rolled down the image, written
    // straight into m_borderPixels. One pass over the pixels instead of three,
    // and the same picture out.
    // ─── AND WHY THE OUTPUT IS CAPPED, NOT JUST THE WORKING SET ───────────
    //
    // m_borderTex is only ever DRAWN STRETCHED across the whole map (one
    // DrawTexture scaled to m_mapW), so its pixel grid need be no finer than
    // the province index it sits over -- which mapTexCap already caps on mobile
    // web. Left at the full 8192x4096 it is ~67 MB of GPU texture AND the same
    // again in a transient wasm buffer here, and because the wasm heap only
    // ever grows, that transient raises the tab's high-water mark for good --
    // the figure iOS Safari kills on when a 4 GB phone loads a world. So the
    // edge scan still runs at full resolution (every border is found exactly),
    // but it rasterises into a buffer the capped size: a cell is marked when
    // any full-res edge pixel falls in it.
    //
    // f is forced to 1 while the editor keeps the CPU copy for live painting
    // (updateBorderRect indexes it at full width) and is 1 anyway off mobile,
    // where the GL ceiling holds the whole map -- so nothing changes there.
    const int f = m_keepBorderPixels ? 1 : mapDownscale(mapW, mapH);
    const int outW = mapW / f;
    const int outH = mapH / f;
    m_borderPixels.assign((size_t)outW * outH * kBorderBpp, 0);

    std::vector<uint8_t> flagRows((size_t)mapW * 3, 0);
    uint8_t* rows[3] = { flagRows.data(), flagRows.data() + mapW, flagRows.data() + 2 * mapW };
    auto fillFlags = [&](uint8_t* out, int y) {
        if (y < 0 || y >= mapH) { std::fill(out, out + mapW, (uint8_t)0); return; }
        for (int px = 0; px < mapW; ++px)
            out[px] = provEdgeAt(pixels, mapW, mapH, px, y) ? 1 : 0;
    };
    fillFlags(rows[0], -1);
    fillFlags(rows[1], 0);
    fillFlags(rows[2], 1);

    for (int py = 0; py < mapH; ++py) {
        // Once a row. pump() rate-limits itself and costs a clock read when it
        // is not due, so the scan pays almost nothing and the stream stays fed
        // throughout instead of between phases. Every 64 rows was the old
        // interval and was longer than an audio period at this raster size,
        // which is how the buffer ran dry with the instrumentation in place.
        Audio::get().pump();
        const uint8_t* prev = rows[0];
        const uint8_t* cur  = rows[1];
        const uint8_t* next = rows[2];
        const int oy = py / f;
        uint8_t* dstRow = (oy < outH) ? m_borderPixels.data() + (size_t)oy * outW * kBorderBpp
                                      : nullptr;
        for (int px = 0; px < mapW; ++px) {
            uint8_t a = 0;
            if (cur[px]) {
                a = 180;
            } else {
                const int l = (px == 0) ? mapW - 1 : px - 1;
                const int r = (px == mapW - 1) ? 0 : px + 1;
                if (cur[l] || cur[r] || prev[px] || next[px]) a = 50;
            }
            // Only marked texels are written; unmarked cells stay {0,0}, which
            // is transparent (alpha 0), the same as writeBorderTexel emits for
            // a == 0. A cell shared by several full-res pixels is marked once
            // any of them is an edge.
            if (a && dstRow) {
                const int ox = px / f;
                if (ox < outW) writeBorderTexel(dstRow + (size_t)ox * kBorderBpp, a);
            }
        }
        // Roll the window down and refill the row that just fell off the top.
        uint8_t* recycled = rows[0];
        rows[0] = rows[1];
        rows[1] = rows[2];
        rows[2] = recycled;
        fillFlags(rows[2], py + 2);
    }

    // The scan above yields every row; this does not and cannot. Handing the
    // surface to the driver is one opaque call with no iteration of ours inside.
    Audio::get().pump();
    if (m_borderTex.id > 0) UnloadTexture(m_borderTex);
    // STRAIGHT FROM THE VECTOR WE ALREADY HOLD. LoadTextureFromImage only
    // reads the pixels, so an Image header pointing at m_borderPixels does the
    // job with no copy and nothing to free. It is not owned, so it must NOT be
    // unloaded.
    Image img{};
    img.data = m_borderPixels.data();
    img.width = outW;
    img.height = outH;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_GRAY_ALPHA;
    m_borderTex = LoadTextureFromImage(img);
    m_bordersComputed = true;
    // Uploaded; a game has no further use for the CPU copy. See
    // setKeepBorderPixels() and BorderCoverageRows.
    if (!m_keepBorderPixels) std::vector<uint8_t>().swap(m_borderPixels);
}

// The border overlay (the thin dark line BETWEEN PROVINCES, including provinces
// of the same country, which the political shader's ownership borders do not
// draw) read the full-resolution colour image. When Risky RAM loaded the map
// compact there is no image, so it is rebuilt from the id lookup instead: the
// same scan, with the id at each pixel read through idAt() rather than from a
// Color*. It is one extra pass over the raster -- a second or so on a phone,
// once, at load -- and brings the province lines back.
void MapRenderer::computeBorderTexture(const ProvinceMap& pm) {
    // NOTHING MOVED, NOTHING TO DO. The layer is a function of the raster
    // alone, and a save load built it at LOAD_INIT_RENDERER and then again in
    // replaySaveTurns over the very same pixels: a second 67 MB texture, with
    // the first one's storage still held by the driver (malloc_history: 201 MB
    // live for a 67 MB layer). rasterGeneration() moves on every load, paint
    // and compaction, so a morph or a terrain edit still rebuilds it.
    if (m_borderTex.id > 0 && m_borderRasterGen == pm.rasterGeneration() &&
        m_borderKeptPixels == m_keepBorderPixels && m_borderTex.width > 0)
        return;
    // Recorded AFTER the build: the image overload clears it on entry, since a
    // direct call (the editor's) builds from pixels with no generation to keep.
    struct Remember {
        MapRenderer* r; uint64_t gen;
        ~Remember() { r->m_borderRasterGen = gen; r->m_borderKeptPixels = r->m_keepBorderPixels; }
    } remember{this, pm.rasterGeneration()};
    if (pm.getImage().data) { computeBorderTexture(pm.getImage()); return; }
    const int mapW = pm.getWidth(), mapH = pm.getHeight();
    if (mapW <= 0 || mapH <= 0) return;
    m_surfaceDirty = true;

    const int f = m_keepBorderPixels ? 1 : mapDownscale(mapW, mapH);
    const int outW = mapW / f, outH = mapH / f;
    m_borderPixels.assign((size_t)outW * outH * kBorderBpp, 0);

    // provEdgeAt, from ids: the id differs from a 4-neighbour. x wraps (the map
    // is a cylinder); the poles count as edges. SEA IS NOT SKIPPED: provEdgeAt
    // skips a pixel only when its whole RGBA word is 0, and a loaded province
    // image is opaque, so sea (0,0,0,255) is tested like any province -- the
    // line runs one pixel onto the sea side of every coast and along the top
    // row. Skipping id 0 here drew 189k fewer border pixels than the image path
    // on the world map (OD_MAP_PROBE).
    auto edgeAt = [&](int px, int py) -> bool {
        const int c = pm.idAt((size_t)py * mapW + px);
        const int l = (px == 0) ? mapW - 1 : px - 1;
        const int r = (px == mapW - 1) ? 0 : px + 1;
        return pm.idAt((size_t)py * mapW + l) != c ||
               pm.idAt((size_t)py * mapW + r) != c ||
               (py == 0 || pm.idAt((size_t)(py - 1) * mapW + px) != c) ||
               (py == mapH - 1 || pm.idAt((size_t)(py + 1) * mapW + px) != c);
    };

    std::vector<uint8_t> flagRows((size_t)mapW * 3, 0);
    uint8_t* rows[3] = { flagRows.data(), flagRows.data() + mapW, flagRows.data() + 2 * mapW };
    auto fillFlags = [&](uint8_t* out, int y) {
        if (y < 0 || y >= mapH) { std::fill(out, out + mapW, (uint8_t)0); return; }
        for (int px = 0; px < mapW; ++px) out[px] = edgeAt(px, y) ? 1 : 0;
    };
    fillFlags(rows[0], -1);
    fillFlags(rows[1], 0);
    fillFlags(rows[2], 1);

    for (int py = 0; py < mapH; ++py) {
        Audio::get().pump();
        const uint8_t* prev = rows[0];
        const uint8_t* cur  = rows[1];
        const uint8_t* next = rows[2];
        const int oy = py / f;
        uint8_t* dstRow = (oy < outH) ? m_borderPixels.data() + (size_t)oy * outW * kBorderBpp
                                      : nullptr;
        for (int px = 0; px < mapW; ++px) {
            uint8_t a = 0;
            if (cur[px]) {
                a = 180;
            } else {
                const int l = (px == 0) ? mapW - 1 : px - 1;
                const int r = (px == mapW - 1) ? 0 : px + 1;
                if (cur[l] || cur[r] || prev[px] || next[px]) a = 50;
            }
            if (a && dstRow) {
                const int ox = px / f;
                if (ox < outW) writeBorderTexel(dstRow + (size_t)ox * kBorderBpp, a);
            }
        }
        uint8_t* recycled = rows[0];
        rows[0] = rows[1];
        rows[1] = rows[2];
        rows[2] = recycled;
        fillFlags(rows[2], py + 2);
    }

    Audio::get().pump();
    if (m_borderTex.id > 0) UnloadTexture(m_borderTex);
    Image img{};
    img.data = m_borderPixels.data();
    img.width = outW;
    img.height = outH;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_GRAY_ALPHA;
    m_borderTex = LoadTextureFromImage(img);
    m_bordersComputed = true;
    if (!m_keepBorderPixels) std::vector<uint8_t>().swap(m_borderPixels);
}

void MapRenderer::resize(int screenW, int screenH) {
    m_screenW = screenW;
    m_screenH = screenH;
    m_camera.offset = { screenW * 0.5f, screenH * 0.5f };
    m_minZoom = std::max(m_screenW / static_cast<float>(m_mapW),
                         m_screenH / static_cast<float>(m_mapH));
    m_camera.zoom = std::clamp(m_camera.zoom, m_minZoom, m_maxZoom);
    m_wasDragged = false;
    m_isDragging = false;
}

void MapRenderer::addZoom(float amount) {
    if (m_view == ViewMode::Globe && m_globe) {
        // The keyboard zoom, in the globe's own units. Scaled so a press moves
        // about as much of the world as a press does on the flat map.
        m_globe->zoom(amount * 5.0f);
        return;
    }
    Vector2 mouseWorldBefore = GetScreenToWorld2D(getMouse(), m_camera);
    m_camera.zoom += amount;
    if (m_camera.zoom < m_minZoom) m_camera.zoom = m_minZoom;
    if (m_camera.zoom > m_maxZoom) m_camera.zoom = m_maxZoom;
    Vector2 mouseWorldAfter = GetScreenToWorld2D(getMouse(), m_camera);
    Vector2 diff = Vector2Subtract(mouseWorldBefore, mouseWorldAfter);
    m_camera.target = Vector2Add(m_camera.target, diff);
    m_flying = false;
}

// The flat map's zoom expressed as a globe distance. getZoom() is the forward
// direction of this and the two must stay each other's inverse, or the same key
// frames a province differently depending on which view is up.
float MapRenderer::distanceForZoom(float zoom) const {
    if (zoom < 0.0001f) zoom = 0.0001f;
    const float halfFovTan = tanf(45.0f * 0.5f * DEG2RAD);
    const float mapPixelsPerRadius = (float)m_mapW / (2.0f * PI);
    const float pixelsPerRadius = zoom * mapPixelsPerRadius;
    return ((float)m_screenH * 0.5f) / (halfFovTan * pixelsPerRadius);
}

void MapRenderer::flyTo(float x, float y, float zoom, float speed) {
    if (m_view == ViewMode::Globe && m_globe) {
        // Same request, same easing, different geometry: a place and a height
        // instead of a target and a zoom. Space frames the selected province on
        // the globe exactly as it does on the map.
        float px = x;
        while (px < 0.0f) px += (float)m_mapW;
        while (px >= (float)m_mapW) px -= (float)m_mapW;
        const float lon = -PI + (px / (float)m_mapW) * 2.0f * PI;
        const float lat = PI * 0.5f - (y / (float)m_mapH) * PI;
        m_globe->beginFly(lon, lat, distanceForZoom(zoom));
        m_flySpeed = speed;
        return;
    }

    // Pick shortest horizontal path from current camera position
    m_flyTarget = { x, y };
    while (m_flyTarget.x - m_camera.target.x > m_mapW * 0.5f) m_flyTarget.x -= m_mapW;
    while (m_flyTarget.x - m_camera.target.x < -m_mapW * 0.5f) m_flyTarget.x += m_mapW;

    m_flyZoom = std::clamp(zoom, m_minZoom, m_maxZoom);
    m_flySpeed = speed;
    m_flying = true;
    m_wasDragged = false;
    m_isDragging = false;
}

void MapRenderer::snapTo(float x, float y, float zoom) {
    m_camera.target = { x, y };
    m_camera.zoom   = std::clamp(zoom, m_minZoom, m_maxZoom);
    m_flying = false;
    m_wasDragged = false;
    m_isDragging = false;
}

void MapRenderer::update(float dt) {
    bool userInteracted = false;

    if (m_morphing && !m_morphHeld) {
        // 0.85s each way. Eased at both ends rather than run at a constant rate:
        // the sheet starts and stops without a jolt, which is most of what makes
        // the move read as one object turning rather than two frames spliced.
        const float step = std::min(dt, 0.05f) / 0.85f;
        m_morph += (m_morphTo > m_morph) ? step : -step;
        if (m_morph >= 1.0f) { m_morph = 1.0f; m_morphing = false; }
        if (m_morph <= 0.0f) { m_morph = 0.0f; m_morphing = false; finishTransition(); }
    }

    // Input is the globe's only while the globe is actually a globe. Orbiting a
    // half-unrolled sheet moves the camera along an arc that is itself being
    // interpolated, and the two fight.
    if (!m_paused && m_view == ViewMode::Globe && m_globe && m_globe->flying())
        m_globe->tickFly(dt, m_flySpeed);

    if (!m_paused && !m_morphing && m_view == ViewMode::Globe && m_globe) {
        // The globe takes the same gestures as the flat map -- drag to move,
        // wheel to zoom -- so the hand does not have to learn a second map.
        // Handled here rather than in the caller so no input code has to know
        // which view is up.
        const Vector2 d = odMouseDelta();
        const bool panning = odMouseDown(MOUSE_BUTTON_MIDDLE) ||
                             (odMouseDown(MOUSE_BUTTON_LEFT) && !m_blockLeftPan);
        if (panning) {
            if (!m_isDragging) m_isDragging = true;
            if (fabs(d.x) > 3.0f || fabs(d.y) > 3.0f) m_wasDragged = true;
            // NOT negated, and the negation that used to be here is why the
            // globe turned the wrong way on both axes. The reasoning behind it
            // was sound and the sign was not: east is -Z on this sphere, so the
            // orbit already runs the other way round from what the flat map's
            // pan arithmetic suggests. Asserted in globe_projection_test: a drag
            // moves the ground WITH the cursor, which is the whole of the rule.
            m_globe->orbit(d.x, d.y);
        }
        if (odMouseReleased(MOUSE_BUTTON_MIDDLE) ||
            odMouseReleased(MOUSE_BUTTON_LEFT)) m_isDragging = false;

        const float w = odMouseWheel();
        if (w != 0.0f &&
            (m_provincePanelRect.height <= 0 ||
             !CheckCollisionPointRec(getMouse(), m_provincePanelRect))) {
            m_globe->zoom(w);
        }
        return;
    }

    if (!m_paused) {
        // Handle drag/zoom — when paused, block all map interaction
        Vector2 delta = odMouseDelta();
        bool panning = odMouseDown(MOUSE_BUTTON_MIDDLE) ||
                       (odMouseDown(MOUSE_BUTTON_LEFT) && !m_blockLeftPan);
        if (panning) {
            if (!m_isDragging) m_isDragging = true;
            if (fabs(delta.x) > 3.0f || fabs(delta.y) > 3.0f) m_wasDragged = true;
            Vector2 move = Vector2Scale(delta, -1.0f / m_camera.zoom);
            m_camera.target = Vector2Add(m_camera.target, move);
            if (m_flying && (fabs(delta.x) > 0 || fabs(delta.y) > 0)) userInteracted = true;
        }
        if (odMouseReleased(MOUSE_BUTTON_MIDDLE) ||
            odMouseReleased(MOUSE_BUTTON_LEFT)) {
            m_isDragging = false;
        }

        float wheel = odMouseWheel();
        if (wheel != 0.0f) {
            // Don't zoom if mouse is over the province info / ship list panel
            if (m_provincePanelRect.height <= 0 || !CheckCollisionPointRec(getMouse(), m_provincePanelRect)) {
                Vector2 mouseWorldBefore = GetScreenToWorld2D(getMouse(), m_camera);
                m_camera.zoom += wheel * 0.1f;
                if (m_camera.zoom < m_minZoom) m_camera.zoom = m_minZoom;
                if (m_camera.zoom > m_maxZoom) m_camera.zoom = m_maxZoom;
                Vector2 mouseWorldAfter = GetScreenToWorld2D(getMouse(), m_camera);
                Vector2 diff = Vector2Subtract(mouseWorldBefore, mouseWorldAfter);
                m_camera.target = Vector2Add(m_camera.target, diff);
                if (m_flying) userInteracted = true;
            }
        }
    }

    if (userInteracted) m_flying = false;

    if (m_flying) {
        // Keep fly target close to camera (wrap-around compensation)
        while (m_flyTarget.x - m_camera.target.x > m_mapW * 0.5f) m_flyTarget.x -= m_mapW;
        while (m_flyTarget.x - m_camera.target.x < -m_mapW * 0.5f) m_flyTarget.x += m_mapW;

        // Exponential chase: always moves toward target, smoothly redirects on change
        float t = 1.0f - powf(0.5f, dt * m_flySpeed);
        m_camera.target = Vector2Lerp(m_camera.target, m_flyTarget, t);
        m_camera.zoom += (m_flyZoom - m_camera.zoom) * t;

        // Keep zoom within bounds during animation
        if (m_camera.zoom < m_minZoom) m_camera.zoom = m_minZoom;
        if (m_camera.zoom > m_maxZoom) m_camera.zoom = m_maxZoom;

        // Stop when close enough
        float dist = Vector2Distance(m_camera.target, m_flyTarget);
        if (dist < 0.5f && fabs(m_camera.zoom - m_flyZoom) < 0.01f) {
            m_camera.target = m_flyTarget;
            m_camera.zoom = m_flyZoom;
            m_flying = false;
        }
    }

    // Always clamp camera vertically to prevent showing beyond map edges
    while (m_camera.target.x < 0) m_camera.target.x += m_mapW;
    while (m_camera.target.x >= m_mapW) m_camera.target.x -= m_mapW;

    float visibleH = m_screenH / m_camera.zoom;
    float minTargetY = visibleH * 0.5f;
    float maxTargetY = m_mapH - visibleH * 0.5f;
    if (maxTargetY < minTargetY) {
        m_camera.target.y = m_mapH * 0.5f;
    } else {
        if (m_camera.target.y < minTargetY) m_camera.target.y = minTargetY;
        if (m_camera.target.y > maxTargetY) m_camera.target.y = maxTargetY;
    }
}

void MapRenderer::buildProvinceData(
    const ProvinceMap& provinces,
    std::unordered_map<int, Vector2>& centers_out,
    std::unordered_map<int, float>& radii_out)
{
    m_provinceGlow.clear();
    m_glowW = m_mapW;   // grid a glow index addresses; narrowed by buildCompactGlow
    m_glowH = m_mapH;
    centers_out.clear();
    radii_out.clear();
    // CENTRES DO NOT NEED THE BORDER RASTER, only the glow does. This used to
    // return here without one, and the turn logic reads the centres -- so a
    // load that skips the raster (Game::m_agentLoad) still gets them.
    const auto* provPixels = static_cast<const unsigned char*>(provinces.getImage().data);
    // The centres come from province ids, which both the compact index and the
    // dedicated server hold with no image at all (ProvinceMap::compact). The
    // glow is a picture: with an image it is built inline below; without one
    // (Risky RAM) it is rebuilt from the id lookup in buildCompactGlow, after
    // the centres; and a headless server, which has neither, gets no glow.
    if (!provinces.hasPixels()) return;
    // A map the GL cannot hold at full size gets the downscaled glow even with
    // the image present: a full-map selection texture is exactly the size the
    // cap exists to refuse, and on a GPU whose limit is 4096 it fails to create.
    const bool downscaled = mapDownscale(m_mapW, m_mapH) > 1;
    const bool glow = m_bordersComputed && provPixels && !downscaled;

    auto& all = provinces.getAllProvinces();

    int stride = m_mapW * 4;
    BorderCoverageRows coverage(reinterpret_cast<const uint32_t*>(provPixels), m_mapW, m_mapH);

    // ── ACCUMULATORS INDEXED BY PROVINCE ID, NOT HASHED BY IT ──
    //
    // This loop visits every pixel of the province image -- 33.5 million of
    // them on an 8192x4096 map -- and it used to do a dozen unordered_map
    // operations at each one: a count() to test the id, three [] to add to the
    // sums, and up to eight more for the bounding box. Four hundred million
    // hash lookups to compute what is, in the end, a sum and a rectangle per
    // province.
    //
    // Natively that is a few seconds. In wasm, where the hashing has none of
    // the native optimisations behind it, it is the thirty seconds the browser
    // build spent frozen at "82%" -- the bar reads 82% because the frame this
    // work belongs to cannot be presented until it returns.
    //
    // Province ids are dense and bounded (m_provinceCountryLookup is already a
    // vector indexed by them), so a flat array is the right shape: one bounds
    // check and one indexed read where there were twelve hash lookups.
    int maxPid = 0;
    for (const auto& kv : all) maxPid = std::max(maxPid, kv.first);
    const size_t nPid = (size_t)maxPid + 1;

    std::vector<uint8_t>   known(nPid, 0);
    for (const auto& kv : all)
        if (kv.first > 0) known[(size_t)kv.first] = 1;

    std::vector<long long> sx(nPid, 0), sy(nPid, 0), cnt(nPid, 0);
    // The same sum with the western half moved one map-width east, for a
    // province that straddles the date line (Chukotka, Fiji). Its plain mean
    // lands mid-Pacific or mid-Atlantic, far from any of its pixels -- and air
    // range, army arrows and labels all measure from that point.
    std::vector<long long> sxWrap(nPid, 0);
    std::vector<int32_t>   minXWrap(nPid, INT32_MAX), maxXWrap(nPid, INT32_MIN);
    std::vector<int32_t>   minX(nPid, INT32_MAX), maxX(nPid, INT32_MIN);
    std::vector<int32_t>   minY(nPid, INT32_MAX), maxY(nPid, INT32_MIN);

    for (int y = 0; y < m_mapH; ++y) {
        Audio::get().pump();          // as in computeBorderTexture above
        int rowOff = y * stride;
        const uint8_t* cov = glow ? coverage.row(y) : nullptr;
        for (int x = 0; x < m_mapW; ++x) {
            (void)rowOff;
            int pid = provinces.idAt(x, y);

            // Accumulate center/bbox data
            if (pid > 0 && (size_t)pid < nPid && known[(size_t)pid]) {
                const size_t k = (size_t)pid;
                sx[k] += x;
                sy[k] += y;
                cnt[k]++;
                const int xw = (x < m_mapW / 2) ? x + m_mapW : x;
                sxWrap[k] += xw;
                if (xw < minXWrap[k]) minXWrap[k] = xw;
                if (xw > maxXWrap[k]) maxXWrap[k] = xw;
                if (x < minX[k]) minX[k] = x;
                if (x > maxX[k]) maxX[k] = x;
                if (y < minY[k]) minY[k] = y;
                if (y > maxY[k]) maxY[k] = y;
            }

            // Build glow map
            //
            // INDEXED BY THE BORDER LAYER'S OWN STRIDE, not the province
            // image's. These two buffers cover the same pixels and no longer
            // have the same pixel: `pi` is a byte offset into a 4-byte RGBA
            // image, and reading the coverage byte at pi+3 was only ever right
            // while the border layer was also four bytes wide.
            uint8_t ba = glow ? cov[x] : 0;
            if (ba > 0) {
                int foundPid = 0;
                for (int pass = 0; pass < 5 && foundPid == 0; ++pass) {
                    int nx = x, ny = y;
                    if (pass == 1) nx = (x == 0) ? m_mapW - 1 : x - 1;
                    if (pass == 2) nx = (x == m_mapW - 1) ? 0 : x + 1;
                    if (pass == 3) { nx = x; ny = y - 1; }
                    if (pass == 4) { nx = x; ny = y + 1; }
                    if (ny < 0 || ny >= m_mapH) continue;
                    int nid = provinces.idAt(nx, ny);
                    if (nid > 0) foundPid = nid;
                }
                if (foundPid > 0)
                    m_provinceGlow[foundPid].push_back({y * m_mapW + x, ba});
            }
        }
    }

    // Compute centers and radii from accumulated data
    for (auto& kv : all) {
        const int id = kv.first;
        if (id <= 0 || (size_t)id >= nPid) continue;
        const size_t k = (size_t)id;
        if (cnt[k] <= 0) continue;
        // Straddling the edge is the only case that changes: a province that
        // does not touch both halves keeps exactly the centre it always had.
        const bool wraps = (maxX[k] - minX[k]) > m_mapW / 2 &&
                           (maxXWrap[k] - minXWrap[k]) < (maxX[k] - minX[k]);
        float cx = (float)sx[k] / (float)cnt[k];
        if (wraps) {
            cx = (float)sxWrap[k] / (float)cnt[k];
            if (cx >= (float)m_mapW) cx -= (float)m_mapW;
        }
        centers_out[id] = { cx, (float)sy[k] / (float)cnt[k] };
        const float w = wraps ? (float)(maxXWrap[k] - minXWrap[k]) : (float)(maxX[k] - minX[k]);
        const float h = (float)(maxY[k] - minY[k]);
        radii_out[id] = std::max(w, h) * 0.5f;
    }

    // No image but the raster is present as a compact index (Risky RAM): the
    // inline loop above could not build the glow (it reads the border coverage,
    // which needs the image), so build it from the id lookup now. Centres are
    // already done above; this only fills m_provinceGlow and sets m_glowW/H.
    if ((!provPixels || downscaled) && m_bordersComputed && provinces.hasPixels())
        buildCompactGlow(provinces);
}

void MapRenderer::rebuildGlowMap(const ProvinceMap& provinces) {
    m_provinceGlow.clear();
    m_glowW = m_mapW;   // the grid a glow index addresses; narrowed below if compact
    m_glowH = m_mapH;
    if (!m_bordersComputed) return;

    const auto* provPixels = static_cast<const unsigned char*>(provinces.getImage().data);
    if (provPixels && mapDownscale(m_mapW, m_mapH) == 1) {
        BorderCoverageRows coverage(reinterpret_cast<const uint32_t*>(provPixels), m_mapW, m_mapH);

        // TWO BUFFERS, TWO STRIDES, AND THEY ARE NOT THE SAME ANY MORE.
        //
        // This one is the province image: RGBA, four bytes a pixel. The border
        // layer is two (kBorderBpp) and must be indexed by its own stride -- the
        // same correction 7f878d0 made to buildProvinceData when it narrowed the
        // layer, and did not make here. Reading it at four walked twice the
        // buffer: ASan, on a plain `--load ... --check`, reports a
        // heap-buffer-overflow three bytes past the 67,108,864-byte region
        // (8192 x 4096 x 2) that computeBorderTexture allocates.
        //
        // It only ever fired on a SAVE load, because reloadBorders() is called
        // from replaySaveTurns and from nowhere else -- which is why every map
        // --check passed on the runners while every save load segfaulted.
        int stride = m_mapW * 4;

        for (int y = 0; y < m_mapH; ++y) {
            Audio::get().pump();          // as in computeBorderTexture above
            const uint8_t* cov = coverage.row(y);
            for (int x = 0; x < m_mapW; ++x) {
                const uint8_t ba = cov[x];   // what the border layer holds here
                if (ba == 0) continue;

                int foundPid = 0;
                for (int pass = 0; pass < 5 && foundPid == 0; ++pass) {
                    int nx = x, ny = y;
                    if (pass == 1) nx = (x == 0) ? m_mapW - 1 : x - 1;
                    if (pass == 2) nx = (x == m_mapW - 1) ? 0 : x + 1;
                    if (pass == 3) { nx = x; ny = y - 1; }
                    if (pass == 4) { nx = x; ny = y + 1; }
                    if (ny < 0 || ny >= m_mapH) continue;
                    int ni = ny * stride + nx * 4;
                    int nid = Province::colorToId(provPixels[ni], provPixels[ni + 1], provPixels[ni + 2]);
                    if (nid > 0) foundPid = nid;
                }
                if (foundPid > 0)
                    m_provinceGlow[foundPid].push_back({y * m_mapW + x, ba});
            }
        }
        return;
    }

    buildCompactGlow(provinces);
}

// ── Compact (Risky RAM): the province image was freed, so the glow is built
// from the id lookup, on the same downscaled grid the border texture uses. A
// selection then paints into a grid-sized image instead of a full-map one --
// the whole reason the low-memory path exists; GenImageColor(m_mapW, m_mapH) is
// 128 MB on an 8192x4096 world. The edge scan is computeBorderTexture's, walked
// again so each border texel is also charged to the province it outlines. Both
// glow builders (buildProvinceData and rebuildGlowMap) route here when the
// image is gone, so a selection works whichever one last ran. ──
void MapRenderer::buildCompactGlow(const ProvinceMap& provinces) {
    m_provinceGlow.clear();
    const int f = mapDownscale(m_mapW, m_mapH);
    const int outW = m_mapW / f, outH = m_mapH / f;
    m_glowW = outW;
    m_glowH = outH;

    auto idOf = [&](int px, int py) -> int {
        return provinces.idAt((size_t)py * m_mapW + px);
    };
    auto edgeAt = [&](int px, int py) -> bool {       // == provEdgeAt, from ids
        const int c = idOf(px, py);                   // sea included: see computeBorderTexture
        const int l = (px == 0) ? m_mapW - 1 : px - 1;
        const int r = (px == m_mapW - 1) ? 0 : px + 1;
        return idOf(l, py) != c || idOf(r, py) != c ||
               (py == 0 || idOf(px, py - 1) != c) ||
               (py == m_mapH - 1 || idOf(px, py + 1) != c);
    };
    std::vector<uint8_t> flagRows((size_t)m_mapW * 3, 0);
    uint8_t* rows[3] = { flagRows.data(), flagRows.data() + m_mapW, flagRows.data() + 2 * m_mapW };
    auto fillFlags = [&](uint8_t* out, int y) {
        if (y < 0 || y >= m_mapH) { std::fill(out, out + m_mapW, (uint8_t)0); return; }
        for (int px = 0; px < m_mapW; ++px) out[px] = edgeAt(px, y) ? 1 : 0;
    };
    fillFlags(rows[0], -1);
    fillFlags(rows[1], 0);
    fillFlags(rows[2], 1);

    // pid -> cell -> strongest alpha: the f*f full-res pixels that land in one
    // downscaled cell collapse to a single glow texel at their brightest, the
    // same way computeBorderTexture marks a cell once for the whole block.
    std::unordered_map<int, std::unordered_map<int, uint8_t>> acc;
    for (int py = 0; py < m_mapH; ++py) {
        Audio::get().pump();
        const uint8_t* prev = rows[0];
        const uint8_t* cur  = rows[1];
        const uint8_t* next = rows[2];
        for (int px = 0; px < m_mapW; ++px) {
            // The border layer's coverage, as BorderCoverageRows reads it for the
            // image path: one value, edge and halo alike. 180 / 50 was the layer
            // before it narrowed to two bytes a texel, and left a compact world's
            // selection glow fainter than the same world's with the image.
            uint8_t ba = 0;
            {
                const int l = (px == 0) ? m_mapW - 1 : px - 1;
                const int r = (px == m_mapW - 1) ? 0 : px + 1;
                if (cur[px] || cur[l] || cur[r] || prev[px] || next[px]) ba = kBorderMarked;
            }
            if (!ba) continue;

            int foundPid = 0;
            for (int pass = 0; pass < 5 && foundPid == 0; ++pass) {
                int nx = px, ny = py;
                if (pass == 1) nx = (px == 0) ? m_mapW - 1 : px - 1;
                if (pass == 2) nx = (px == m_mapW - 1) ? 0 : px + 1;
                if (pass == 3) { nx = px; ny = py - 1; }
                if (pass == 4) { nx = px; ny = py + 1; }
                if (ny < 0 || ny >= m_mapH) continue;
                int nid = idOf(nx, ny);
                if (nid > 0) foundPid = nid;
            }
            if (foundPid > 0) {
                const int cell = (py / f) * outW + (px / f);
                // Full size: straight in, in scan order, as the image path does.
                if (f == 1) { m_provinceGlow[foundPid].push_back({cell, ba}); continue; }
                uint8_t& a = acc[foundPid][cell];
                if (ba > a) a = ba;
            }
        }
        uint8_t* recycled = rows[0];
        rows[0] = rows[1];
        rows[1] = rows[2];
        rows[2] = recycled;
        fillFlags(rows[2], py + 2);
    }

    for (auto& [pid, cells] : acc) {
        auto& vec = m_provinceGlow[pid];
        vec.reserve(cells.size());
        for (auto& [cell, a] : cells) vec.push_back({cell, a});
        std::sort(vec.begin(), vec.end());   // scan order, whatever the hash did
    }
}

std::string MapRenderer::layerDigest() const {
    auto fnv = [](uint64_t h, const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ULL; }
        return h;
    };
    auto tex = [&](const char* name, const Texture2D& t) {
        char buf[96];
        if (t.id == 0) { snprintf(buf, sizeof buf, " %s=none", name); return std::string(buf); }
        Image im = LoadImageFromTexture(t);
        const int bytes = im.data ? GetPixelDataSize(im.width, im.height, im.format) : 0;
        const uint64_t h = fnv(1469598103934665603ULL, im.data, (size_t)bytes);
        // OD_MAP_PROBE=<dir>/: also write the layer out, to diff two runs.
        if (const char* d = getenv("OD_MAP_PROBE"); d && strchr(d, '/') && im.data && (!strcmp(name, "border") || !strcmp(name, "selection")))
            ExportImage(im, (std::string(d) + name + "-" + std::to_string(++m_probeShot) + ".png").c_str());
        snprintf(buf, sizeof buf, " %s=%dx%d:%016llx", name, t.width, t.height, (unsigned long long)h);
        UnloadImage(im);
        return std::string(buf);
    };
    std::string s;
    s += tex("border", m_borderTex);
    s += tex("index", m_provinceIndexTex);
    s += tex("political", m_politicalTarget.texture);
    s += tex("distance", m_borderDistance);
    s += tex("selection", m_selectionTex);
    std::vector<int> ids;
    for (const auto& [id, v] : m_provinceGlow) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    uint64_t g = 1469598103934665603ULL;
    for (int id : ids) {
        g = fnv(g, &id, sizeof id);
        for (const auto& [i, a] : m_provinceGlow.at(id)) { g = fnv(g, &i, sizeof i); g = fnv(g, &a, 1); }
    }
    char buf[96];
    snprintf(buf, sizeof buf, " glow=%dx%d:%zu:%016llx", m_glowW, m_glowH, ids.size(), (unsigned long long)g);
    return s + buf;
}

void MapRenderer::buildSelectionGlow() {
    // ── The composite MUST be told, and the signature cannot tell it ──
    //
    // Every other layer change marks the composite stale, and this one relied on
    // the signature noticing instead. It cannot: the signature hashes texture
    // IDS, and unloading a texture then loading another hands back the SAME id.
    // So selecting a second province without deselecting the first produced an
    // identical signature, no rebuild, and a globe still outlining the province
    // you had left -- while the panel named the one you had just clicked.
    m_surfaceDirty = true;
    // ── Only the province's own box, and only as big as that box ──
    //
    // The selection used to be a texture the size of the whole glow grid --
    // 8192x4096 RGBA, 128 MB -- that a change rewrote two rectangles of. A
    // texture written after it is created costs about twice its size on macOS
    // GL (malloc_history: 268 MB live for this one layer), all of it to outline
    // one province. Now it is the province's bounding box, made fresh on each
    // change and never written again, and the layer says where it goes
    // (Layer::area). Making a texture that size is cheap, so a selection that
    // follows the pointer on the country picker still costs one small upload
    // per province crossed, which is what the box rewrite bought.
    if (m_selectionTex.id > 0) UnloadTexture(m_selectionTex);
    m_selectionTex = {};
    m_selBox = {};
    if (m_glowW <= 0 || m_glowH <= 0 || m_selectedProvinceId <= 0) return;

    auto it = m_provinceGlow.find(m_selectedProvinceId);
    if (it == m_provinceGlow.end() || it->second.empty()) return;

    int x0 = m_glowW, y0 = m_glowH, x1 = -1, y1 = -1;
    for (const auto& [idx, alpha] : it->second) {
        const int x = idx % m_glowW, y = idx / m_glowW;
        x0 = std::min(x0, x); x1 = std::max(x1, x);
        y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
    if (x1 < x0 || y1 < y0) return;
    const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    std::vector<unsigned char> buf((size_t)bw * (size_t)bh * 4, 0);
    for (const auto& [idx, alpha] : it->second) {
        const size_t bi = ((size_t)(idx / m_glowW - y0) * (size_t)bw + (size_t)(idx % m_glowW - x0)) * 4;
        buf[bi] = 255;
        buf[bi + 1] = 255;
        buf[bi + 2] = 255;
        buf[bi + 3] = alpha;
    }
    Image img{};
    img.data = buf.data();   // read, not owned: LoadTextureFromImage copies it up
    img.width = bw;
    img.height = bh;
    img.mipmaps = 1;
    img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    m_selectionTex = LoadTextureFromImage(img);
    m_selBox = {(float)x0, (float)y0, (float)bw, (float)bh};
}

void MapRenderer::setBulkSelection(const std::vector<int>& provinceIds, Color tint) {
    m_surfaceDirty = true;   // the globe samples a composite of these
    clearBulkSelection();
    if (provinceIds.empty() || m_glowW <= 0) return;

    // The painted provinces' bounding box, not the whole grid: see
    // buildSelectionGlow. Indices are on the glow grid.
    int x0 = m_glowW, y0 = m_glowH, x1 = -1, y1 = -1;
    for (int pid : provinceIds) {
        auto it = m_provinceGlow.find(pid);
        if (it == m_provinceGlow.end()) continue;
        for (const auto& [idx, alpha] : it->second) {
            const int x = idx % m_glowW, y = idx / m_glowW;
            x0 = std::min(x0, x); x1 = std::max(x1, x);
            y0 = std::min(y0, y); y1 = std::max(y1, y);
        }
    }
    if (x1 < x0 || y1 < y0) return;
    const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    Image img = GenImageColor(bw, bh, {0, 0, 0, 0});
    auto* data = static_cast<unsigned char*>(img.data);

    bool any = false;
    for (int pid : provinceIds) {
        auto it = m_provinceGlow.find(pid);
        if (it == m_provinceGlow.end()) continue;
        for (auto& [idx, alpha] : it->second) {
            const size_t bi = ((size_t)(idx / m_glowW - y0) * (size_t)bw + (size_t)(idx % m_glowW - x0)) * 4;
            data[bi]     = tint.r;
            data[bi + 1] = tint.g;
            data[bi + 2] = tint.b;
            // The province's own edge falloff, used AS IS -- exactly what
            // buildSelectionGlow does for the single selection. Scaling it down
            // by a tint alpha as well made forty painted provinces almost
            // invisible, which is the one thing this overlay may not be.
            data[bi + 3] = alpha;
            any = true;
        }
    }

    if (any) {
        m_bulkTex = LoadTextureFromImage(img);
        m_bulkBox = {(float)x0, (float)y0, (float)bw, (float)bh};
    }
    UnloadImage(img);
}

void MapRenderer::clearBulkSelection() {
    m_surfaceDirty = true;   // the globe samples a composite of these
    if (m_bulkTex.id > 0) UnloadTexture(m_bulkTex);
    m_bulkTex = {};
}

std::vector<MapRenderer::Layer> MapRenderer::layerStack(const LandSeaMap& landSea) const {
    std::vector<Layer> out;
    // Absent in a game, which never uploads it; see LandSeaMap::loadFromMemory.
    out.push_back({landSea.getTexture(), WHITE, /*scenery=*/true});

    // Claims mode paints the political base and then a semi-transparent claims
    // pattern over it; every other mode picks ONE base layer.
    // A game overlay is its colour table painted into m_overlayTarget (see
    // prepareOverlay); the map editor, which has a renderer of its own, still
    // paints claims as an image.
    const int ov = wantedOverlay();
    const Layer overlay{m_overlayTarget.texture, WHITE};
    // The game's painted political layer, or the editor's image.
    const Texture2D political = m_politicalTarget.id > 0 ? m_politicalTarget.texture : m_politicalTex;
    if (m_showClaims && (ov == (int)Overlay::Claims || m_claimsTex.id > 0)) {
        if (political.id > 0) out.push_back({political, WHITE});
        out.push_back(ov == (int)Overlay::Claims ? overlay : Layer{m_claimsTex, WHITE});
    } else {
        Layer main{political, WHITE};
        if (ov >= 0) main = overlay;
        if (main.tex.id > 0) out.push_back(main);
    }

    if (!m_showCountryNames && m_borderTex.id > 0)
        out.push_back({m_borderTex, ColorAlpha(BLACK, 0.15f)});
    // Kept loaded between selections, so only when something is in it.
    // The glow grid's box, as a fraction of the map (the grid may be downscaled).
    auto areaOf = [&](const Rectangle& b) {
        return Rectangle{b.x / (float)m_glowW, b.y / (float)m_glowH,
                         b.width / (float)m_glowW, b.height / (float)m_glowH};
    };
    if (m_selectionTex.id > 0 && m_selectedProvinceId > 0 && m_selBox.width > 0 && m_glowW > 0)
        out.push_back({m_selectionTex, WHITE, false, areaOf(m_selBox)});
    // Painted for a bulk action but not committed: drawn last so a province
    // that is both selected and painted reads as painted, which is what the
    // player is deciding about.
    if (m_bulkTex.id > 0 && m_glowW > 0) out.push_back({m_bulkTex, WHITE, false, areaOf(m_bulkBox)});
    return out;
}

// ── What the composite has to hold, and how big to make it ──
//
// Far out, the whole planet is on screen and the answer is the whole map at a
// resolution the view can actually use. Zoomed in, the visible ground is a small
// cap: compositing the whole map to serve it spends every texel outside the cap
// on nothing, which is why the close view needed a 134 MB full-resolution copy
// to look sharp. A window over just that cap gets the same sharpness out of a
// target a quarter the size, because none of it is wasted.
//
// The window is deliberately larger than the cap. Back faces are culled but the
// near hemisphere is not clipped to what is visible, so fragments beyond the
// horizon are still rasterised; they end up off screen, but a window that only
// just covered the cap would have them sampling past its edge, and the bilinear
// filter would drag that edge inward into view.
MapRenderer::SurfaceWindow MapRenderer::surfaceWindow() const {
    SurfaceWindow w;
    const int half = m_mapW > 4096 ? m_mapW / 2 : m_mapW;
    if (m_view != ViewMode::Globe || !m_globe) {
        w.texW = half; w.texH = std::max(1, half * m_mapH / m_mapW);
        return w;
    }

    // ── Measured off the screen, not derived from trigonometry ──
    //
    // The first version worked out the visible cap with spherical geometry and
    // was wrong often enough to matter: ground outside the patch samples past
    // its edge, and once the patch was clamped that came back as a globe with
    // no map on it -- oceans and cloud and nothing else. Every such failure was
    // the formula disagreeing with what the camera could actually see.
    //
    // So the camera is ASKED. A grid of screen points is cast at the sphere, and
    // the window is the bounding box of where they land. That cannot disagree
    // with the view, because it IS the view. A ray that misses the planet means
    // the limb is on screen, and past the limb the ground runs away round the
    // back -- so any miss gives up and takes the whole map, which is the right
    // answer when you can see an entire hemisphere anyway.
    float uMin = 2.0f, uMax = -1.0f, vMin = 2.0f, vMax = -1.0f;
    float uRef = 0.0f;
    bool anyMiss = false, first = true;
    for (int gy = 0; gy <= 8 && !anyMiss; ++gy) {
        for (int gx = 0; gx <= 8; ++gx) {
            int hx = 0, hy = 0;
            // During a switch, from the higher of its two ends: one window that
            // holds everything seen on the way, built once.
            if (!m_globe->screenToPixelFrom(m_morphing ? m_globe->widestDistance()
                                                       : m_globe->distance(),
                                            (float)m_screenW * gx / 8.0f,
                                            (float)m_screenH * gy / 8.0f,
                                            m_screenW, m_screenH, hx, hy)) {
                anyMiss = true;
                break;
            }
            float u = (float)hx / (float)m_mapW;
            const float v = (float)hy / (float)m_mapH;
            // Unwrapped against the first hit, so a window straddling the
            // antimeridian stays one interval instead of spanning the world.
            if (first) { uRef = u; first = false; }
            while (u - uRef >  0.5f) u -= 1.0f;
            while (u - uRef < -0.5f) u += 1.0f;
            uMin = std::min(uMin, u); uMax = std::max(uMax, u);
            vMin = std::min(vMin, v); vMax = std::max(vMax, v);
        }
    }
    if (anyMiss || uMax < uMin) {
        w.texW = half; w.texH = std::max(1, half * m_mapH / m_mapW);
        return w;
    }

    const float dist = std::max(1.0001f, m_morphing ? m_globe->nearestDistance()
                                                    : m_globe->distance());
    const float f = ((float)m_screenH * 0.5f) / tanf(45.0f * 0.5f * DEG2RAD);

    // A margin, because the near hemisphere is rasterised beyond what the
    // viewport shows and those fragments must not sample past the edge.
    const float padU = (uMax - uMin) * 0.12f + 0.004f;
    const float padV = (vMax - vMin) * 0.12f + 0.004f;
    w.du = std::min((uMax - uMin) + padU * 2.0f, 1.0f);
    w.dv = std::min((vMax - vMin) + padV * 2.0f, 1.0f);
    if (w.du >= 0.75f || w.dv >= 0.75f) {
        w.texW = half; w.texH = std::max(1, half * m_mapH / m_mapW);
        return w;
    }
    w.u0 = uMin - padU;
    w.v0 = vMin - padV;

    // ── Quantised, so panning does not recomposite every frame ──
    //
    // The window follows the camera, and a window that follows exactly is a
    // full rebuild of a multi-megabyte target on every mouse move. Snapped to a
    // grid an eighth of its own size, it rebuilds once per eighth of a turn.
    const float gx = w.du / 8.0f, gy = w.dv / 8.0f;
    w.u0 = floorf(w.u0 / gx) * gx;
    w.v0 = floorf(w.v0 / gy) * gy;
    // Grown by one grid step each way so the snap can never uncover an edge.
    w.u0 -= gx; w.du += gx * 2.0f;
    w.v0 -= gy; w.dv += gy * 2.0f;
    // Vertically the map does not wrap, so a window off the top or bottom is
    // clamped rather than folded.
    if (w.v0 < 0.0f) { w.dv += w.v0; w.v0 = 0.0f; }
    if (w.v0 + w.dv > 1.0f) w.dv = 1.0f - w.v0;
    if (w.dv <= 0.001f) { w.texW = half; w.texH = std::max(1, half * m_mapH / m_mapW); return w; }

    // ── How many texels, and why not a power of two ──
    //
    // Two ceilings: what the screen can show, and what the raster can supply.
    // The smaller wins, and here it is almost always the raster -- close in the
    // ground is magnified, so the source runs out of detail long before the
    // screen runs out of pixels.
    //
    // The scale that matters for the first is the one directly under the camera,
    // f/(dist-1) pixels per radian, NOT the projected radius of the whole sphere:
    // sizing by the latter asks for a quarter of the texels the middle of the
    // view actually uses, because that is where the ground is nearest.
    //
    // Sized to that, in steps of 256 rather than doublings. Rounding up to a
    // power of two was asking for two to four times the texels the window could
    // use, which ran into the memory ceiling and got halved back to barely more
    // than the full composite gave -- a window costing an extra resample to
    // deliver the same picture. Nothing here needs a power of two: the patch is
    // clamped, not wrapped, and carries no mipmaps.
    const float perRadian = f / std::max(dist - 1.0f, 0.05f);
    const float wantW = std::min(w.du * 2.0f * PI * perRadian, w.du * (float)m_mapW);
    auto step256 = [](float v, int lo, int hi) {
        int n = ((int)(v + 128.0f) / 256) * 256;
        return std::clamp(n, lo, hi);
    };
    w.texW = step256(wantW, 512, 4096);
    w.texH = step256(w.texW * (w.dv * (float)m_mapH) / (w.du * (float)m_mapW), 256, 4096);

    // A last ceiling on memory, for a window that is large AND close. The full
    // composite costs 34 MB; a window is allowed more, because it is the close
    // view and the only one that can use it, but not without limit.
    const long long budget = 4096LL * 3072LL;
    while ((long long)w.texW * w.texH > budget && w.texW > 512) {
        w.texW = step256(w.texW * 0.75f, 512, 4096);
        w.texH = step256(w.texH * 0.75f, 256, 4096);
    }
    w.full = false;
    return w;
}

void MapRenderer::buildSurface(const LandSeaMap& landSea) {
    const SurfaceWindow win = surfaceWindow();
    if (m_surface.id == 0 || m_surface.texture.width != win.texW ||
        m_surface.texture.height != win.texH) {
        if (m_surface.id > 0) UnloadRenderTexture(m_surface);
        // Colour only (makeTarget), not LoadRenderTexture: the composite is a
        // flat paint that tests no depth, so the depth buffer LoadRenderTexture
        // attaches -- ~32 MB at this size -- is pure waste, and on a phone that
        // is renderfed on top of the map textures and the wasm heap is the last
        // ~32 MB that tipped a loaded world over the tab limit. The two paint
        // targets above already skip it for the same reason.
        m_surface = makeTarget(win.texW, win.texH);
        if (m_surface.id == 0) return;   // the GPU refused it; no composite this frame
        // Bilinear, or the sphere shows the raster's texels at the limb where
        // it is most compressed.
        SetTextureFilter(m_surface.texture, TEXTURE_FILTER_BILINEAR);
        // CLAMPED, and this is not a detail. A windowed patch is a piece of the
        // map, so a fragment outside it produces a coordinate past 1 -- and a
        // REPEATING texture answers that by drawing the patch again. The globe
        // came out tiled with four copies of Iberia across it. Clamping turns
        // the same mistake into a stripe of edge colour, which stays off screen
        // when the window is doing its job and is obvious when it is not.
        SetTextureWrap(m_surface.texture, TEXTURE_WRAP_CLAMP);
    }
    if (m_globe) m_globe->setSurfaceWindow({win.u0, win.v0}, {win.du, win.dv});

    BeginTextureMode(m_surface);
    ClearBackground(BLANK);
    const float W = (float)win.texW, H = (float)win.texH;

    // ── The alpha channel says which layer a texel came from ──
    //
    // The globe's night side has to be dark enough to read as night and bright
    // enough to govern in, and one multiplier cannot be both. It does not have
    // to be: sea, ice and empty ground are SCENERY and can go as dark as looks
    // right, while a country's colour is INFORMATION and dimming it is the only
    // part that costs the player anything.
    //
    // Telling them apart by colour does not work -- this map's ocean is a
    // saturated blue and reads exactly like a province to any test on hue or
    // chroma. But the layer stack already knows: the scenery layer is the world,
    // everything else is what has been drawn ON the world. So the two groups
    // are composited with different ALPHA blending -- the base leaves alpha at
    // zero, the rest accumulate coverage into it -- and the shader reads that
    // coverage to decide how far to dim. The alpha channel was carrying nothing
    // before; the sphere is opaque.
    //
    // Marked on the layer rather than taken from its position: a game has no
    // land/sea texture any more, and the first layer it draws is the political
    // map, which is information and must not be dimmed as scenery.
    const std::vector<Layer> stack = layerStack(landSea);
    for (const Layer& l : stack) {
        if (l.tex.id == 0) continue;
        rlSetBlendFactorsSeparate(kGlSrcAlpha, kGlOneMinusSrcAlpha,
                                  l.scenery ? kGlZero : kGlOne,
                                  l.scenery ? kGlOne  : kGlOneMinusSrcAlpha,
                                  kGlFuncAdd, kGlFuncAdd);
        BeginBlendMode(BLEND_CUSTOM_SEPARATE);
        const float tw = (float)l.tex.width, th = (float)l.tex.height;
        // NEGATIVE source height, and it is not a trick: a render target is
        // stored bottom-up, so anything drawn into it arrives upside down when
        // sampled. Flipping each layer on the way in cancels that exactly, and
        // costs nothing -- the alternative is a flag the globe has to carry and
        // every future consumer of this surface has to remember.
        // A layer covering only part of the map (the selection and bulk glow)
        // is drawn whole into where that part lands on the patch. The patch
        // maps map u to x = (u - u0) / du * W and, flipped as above, map v to
        // y = H * (1 - (v - v0) / dv); the layer's own flip puts its bottom
        // edge (v = area.y + area.height) at the top of its rectangle. Once per
        // copy of the map the window can see, since u wraps.
        const Rectangle& a = l.area;
        if (a.x != 0.0f || a.y != 0.0f || a.width != 1.0f || a.height != 1.0f) {
            const float u0 = win.full ? 0.0f : win.u0, du = win.full ? 1.0f : win.du;
            const float v0 = win.full ? 0.0f : win.v0, dv = win.full ? 1.0f : win.dv;
            const float dstH = a.height / dv * H;
            const float dstY = H * (1.0f - (a.y + a.height - v0) / dv);
            const float dstW = a.width / du * W;
            const int k0 = (int)std::floor(u0) - 1, k1 = (int)std::floor(u0 + du) + 1;
            for (int k = k0; k <= k1; ++k) {
                const float x = (a.x + (float)k - u0) / du * W;
                if (x + dstW < 0.0f || x > W) continue;
                DrawTexturePro(l.tex, {0.0f, 0.0f, tw, -th}, {x, dstY, dstW, dstH},
                               {0.0f, 0.0f}, 0.0f, l.tint);
            }
            EndBlendMode();
            continue;
        }
        if (win.full) {
            DrawTexturePro(l.tex, {0.0f, 0.0f, tw, -th}, {0.0f, 0.0f, W, H},
                           {0.0f, 0.0f}, 0.0f, l.tint);
            EndBlendMode();
            continue;
        }
        // A window can straddle the antimeridian, where the source wraps and the
        // patch does not, so it goes in as up to two pieces.
        float x0 = fmodf(win.u0, 1.0f);
        if (x0 < 0.0f) x0 += 1.0f;
        const float srcY = win.v0 * th, srcH = win.dv * th;
        const float firstU = std::min(win.du, 1.0f - x0);
        DrawTexturePro(l.tex,
                       {x0 * tw, srcY, firstU * tw, -srcH},
                       {0.0f, 0.0f, W * (firstU / win.du), H},
                       {0.0f, 0.0f}, 0.0f, l.tint);
        if (firstU < win.du) {
            const float restU = win.du - firstU;
            DrawTexturePro(l.tex,
                           {0.0f, srcY, restU * tw, -srcH},
                           {W * (firstU / win.du), 0.0f, W * (restU / win.du), H},
                           {0.0f, 0.0f}, 0.0f, l.tint);
        }
        EndBlendMode();
    }
    EndTextureMode();
    m_surfaceDirty = false;
}


// Country names, drawn from BOTH views. Lifted out of draw() because the globe
// path returns before the end of it, so for as long as this was inline the
// globe silently had no labels at all -- the code was right and simply never
// ran. Every position goes through pixelToScreen, which is what makes the same
// routine curve the names round a sphere and lay them flat on a map.
float MapRenderer::faceCosine(float px, float py) const {
    if (m_view != ViewMode::Globe || !m_globe) return 1.0f;
    return m_globe->facing(px, py);
}

void MapRenderer::drawCountryNames() {
    if (m_showCountryNames && m_countryLabels) {
        float t = (getZoom() - m_minZoom) / (m_maxZoom - m_minZoom);
        t = std::clamp(t, 0.0f, 1.0f);
        uint8_t alpha = (uint8_t)(255.0f * (1.0f - t));
        if (alpha < 25) alpha = 25;
        Font baseFont = GetFontDefault();
        bool haveFallback = (m_fallbackFont.texture.id > 0);
        float spacing = 3.0f;

        // ── Decluttering, on the globe only ──
        //
        // At whole-planet zoom Europe is thirty countries inside a hand's
        // breadth, and their names overprint into a grey smear. The flat map
        // solves this by being zoomed in; the globe has no such escape, because
        // seeing the whole planet at once is the point of it.
        //
        // So: biggest country first, and a name is kept only if its box is clear
        // of every name already kept. Greedy and one pass -- the ordering is
        // what makes it look deliberate rather than arbitrary, because the name
        // that survives a collision is always the more important one.
        //
        // Scoped to the globe. The flat map's labelling is not broken and is not
        // this routine's to change.
        std::vector<PlacedLabel> taken;
        const bool declutter = (m_view == ViewMode::Globe);
        std::vector<const CountryLabel*> order;
        order.reserve(m_countryLabels->size());
        for (auto& l : *m_countryLabels) order.push_back(&l);
        if (declutter) {
            std::sort(order.begin(), order.end(),
                      [](const CountryLabel* a, const CountryLabel* b) {
                          if (a->fontSize != b->fontSize) return a->fontSize > b->fontSize;
                          return a->name < b->name;   // stable across frames
                      });
        }

        for (const CountryLabel* lp : order) {
            const CountryLabel& label = *lp;
            // Wrap label center to the copy closest to the camera
            Vector2 center = label.center;
            {
                float dx = center.x - m_camera.target.x;
                while (dx > m_mapW * 0.5f) { center.x -= m_mapW; dx -= m_mapW; }
                while (dx < -m_mapW * 0.5f) { center.x += m_mapW; dx += m_mapW; }
            }

            // Whole-label cull, through the seam so the globe drops a country
            // that has turned past the horizon rather than smearing its name
            // across the limb.
            Vector2 sp{};
            if (pixelToScreen(center.x, center.y, sp.x, sp.y) == Facing::Behind) continue;

            // ── The limb ──
            //
            // Ground near the edge of the disc is seen almost edge-on, so a
            // continent's worth of it lands in a few pixels. Names sized for the
            // flat map pile into an illegible band there. Sized and faded by how
            // square-on the ground is, they thin out into the limb instead --
            // which is also what a label on a real curved surface would do.
            // Exactly 1 on the flat map, so nothing there changes.
            const float face = faceCosine(center.x, center.y);
            if (face < 0.30f) continue;
            if (sp.x < -300 || sp.x > m_screenW + 300) continue;
            if (sp.y < -100 || sp.y > m_screenH + 100) continue;

            uint8_t a = alpha;
            {   // fade the last of it out rather than dropping names on a hard edge
                const float f = std::clamp((face - 0.30f) / 0.22f, 0.0f, 1.0f);
                a = (uint8_t)(alpha * f);
                if (a == 0) continue;
            }
            Color col = {255, 255, 255, a};

            const char* text = label.name.c_str();
            int len = (int)strlen(text);
            if (len < 1) continue;

            // Display font size: scales with zoom but never tiny
            float displayFs = (float)label.fontSize * getZoom() * (0.55f + 0.45f * face);
            // Clamped BEFORE the collision test, not after. Measuring a box from
            // the unclamped size gives a 4px box for text that draws at 14, so
            // nothing ever overlaps anything and the whole test quietly passes
            // everything through.
            displayFs = std::clamp(displayFs, 14.0f, (float)label.fontSize);

            // Decode UTF-8 into codepoints, determine per-char font. CACHED per
            // name and size: none of it depends on the camera, and it was redone
            // for every label on every frame -- GetGlyphIndex is a linear search
            // over the font, and the fallback font holds thousands of glyphs.
            // The cache is dropped when either font's atlas changes (a language
            // switch rebuilds it, and the advances with it).
            if (m_labelRunFontA != baseFont.texture.id || m_labelRunFontB != m_fallbackFont.texture.id) {
                m_labelRuns.clear();
                m_labelRunFontA = baseFont.texture.id;
                m_labelRunFontB = m_fallbackFont.texture.id;
            }
            std::string runKey = label.name;
            runKey += '\x1f';
            runKey += std::to_string(label.fontSize);
            auto runIt = m_labelRuns.find(runKey);
            if (runIt == m_labelRuns.end()) {
            LabelRun run;
            std::vector<LabelGlyph>& chars = run.chars;
            const unsigned char* up = (const unsigned char*)text;
            while (*up) {
                int cp = 0, sz = 0;
                if (*up < 0x80) { cp = *up; sz = 1; }
                else if ((*up & 0xE0) == 0xC0) { cp = (*up & 0x1F) << 6 | (up[1] & 0x3F); sz = 2; }
                else if ((*up & 0xF0) == 0xE0) { cp = (*up & 0x0F) << 12 | (up[1] & 0x3F) << 6 | (up[2] & 0x3F); sz = 3; }
                else if ((*up & 0xF8) == 0xF0) { cp = (*up & 0x07) << 18 | (up[1] & 0x3F) << 12 | (up[2] & 0x3F) << 6 | (up[3] & 0x3F); sz = 4; }
                else { up++; continue; }

                bool isASCII = (cp >= 32 && cp < 127);
                Font* useFont = (isASCII || !haveFallback) ? &baseFont : &m_fallbackFont;
                int gi = GetGlyphIndex(*useFont, cp);
                float adv = (float)(*useFont).glyphs[gi].advanceX;
                if (adv <= 0) adv = (*useFont).recs[gi].width;
                float refScale = (float)label.fontSize / (float)(*useFont).baseSize;
                chars.push_back({cp, useFont == &m_fallbackFont, adv * refScale});
                up += sz;
            }

            // Compute total width
            for (size_t ci = 0; ci < chars.size(); ci++) {
                run.totalW += chars[ci].advance;
                if (ci < chars.size() - 1) run.totalW += spacing;
            }
            runIt = m_labelRuns.emplace(std::move(runKey), std::move(run)).first;
            }
            const std::vector<LabelGlyph>& chars = runIt->second.chars;
            float totalW = runIt->second.totalW;   // a copy: the fit below may narrow it
            if (chars.empty()) continue;
            if (totalW < 1.0f) continue;

            // ── As long as the letters it actually draws ──
            //
            // The run is laid out in MAP units, from advances taken at
            // label.fontSize; the glyphs are then drawn at a SCREEN size with a
            // floor under it so they stay readable. Where a country is small on
            // screen those two disagree and the name prints on top of itself.
            //
            // That is what the smears near the limb were. Not two names
            // colliding -- one name colliding with itself, which no amount of
            // decluttering between names could ever have fixed, because from the
            // outside the two look identical.
            //
            // So the run is stretched until it is at least as long as the glyphs
            // need. A small country's name then reaches past its own borders,
            // which is the right trade: an unreadable name inside the lines
            // tells you nothing at all.
            // How long a run of `w` map units, centred here and along the
            // label's axis, comes out ON SCREEN. Measured as a polyline through
            // the middle rather than end to end: over a long arc the chord
            // between the ends is meaningfully shorter than the text drawn along
            // it, and that difference is what the fit below is chasing.
            auto runLength = [&](float w) -> float {
                const Vector2 h{cosf(label.angle) * w * 0.5f,
                                sinf(label.angle) * w * 0.5f};
                Vector2 e0{}, e1{};
                if (pixelToScreen(center.x - h.x, center.y - h.y, e0.x, e0.y) == Facing::Behind)
                    return 0.0f;
                if (pixelToScreen(center.x + h.x, center.y + h.y, e1.x, e1.y) == Facing::Behind)
                    return 0.0f;
                const float a1 = sqrtf((sp.x - e0.x) * (sp.x - e0.x) + (sp.y - e0.y) * (sp.y - e0.y));
                const float a2 = sqrtf((e1.x - sp.x) * (e1.x - sp.x) + (e1.y - sp.y) * (e1.y - sp.y));
                return a1 + a2;
            };

            // How much screen the glyphs will actually take at the size they
            // will actually be drawn.
            // Constant: the sum of the glyph advances at the size they are
            // drawn. It does NOT move when the run is stretched -- the letters
            // do not grow, the space they are given does.
            const float needPx = totalW * displayFs / (float)label.fontSize;
            float runPx = 0.0f;

            // ── Set along the surface, or not set at all ──
            //
            // The run is laid out in MAP units from advances taken at the
            // label's own size; the glyphs are drawn at a SCREEN size with a
            // floor under it so they stay readable. Where the ground is small or
            // seen edge-on those two disagree and every letter lands on the last
            // one -- which is what the smears near the limb were: not two names
            // colliding, one name colliding with itself.
            //
            // The run is therefore stretched until the letters fit it. The name
            // then reaches past its own borders, which is ordinary cartography
            // and the right trade -- an unreadable name inside the lines says
            // nothing.
            //
            // But a name near the limb needs a stretch of fifty, and fifty times
            // a short run is half the planet: the name would wrap round the
            // world to be legible. That country does not get a name. Dropping it
            // is the honest answer and the one an atlas gives; the alternative
            // tried first was to set it straight across the screen instead,
            // which reads as a caption floating in front of the globe rather
            // than a name written on it.
            float stretch = 1.0f;
            if (m_view == ViewMode::Globe) {
                // ── Fitting the run to the letters, on the surface ──
                //
                // Solved by iteration, not by one multiplication. Scaling the
                // run by need/have assumes the map-to-screen relation is linear
                // along it, and on a sphere it is not: the answer undershoots,
                // sometimes by a lot, and the letters stay piled up. That was
                // the second wrong fix -- and it looked plausible because the
                // arithmetic is right, just about the wrong geometry.
                //
                // Each pass measures what the current run really projects to and
                // corrects from there, damped so a wild first estimate cannot
                // throw the run round the far side in one go.
                const float maxSpan = (float)m_mapW * 0.18f;
                float w = totalW;
                float got = runLength(w);
                for (int pass = 0; pass < 5 && got < needPx * 0.98f; ++pass) {
                    if (got <= 0.5f) { w = 0.0f; break; }     // edge-on: no room
                    w *= std::min(needPx / got, 4.0f);
                    if (w > maxSpan) { w = 0.0f; break; }
                    got = runLength(w);
                }
                // Still short after five passes means the surface here cannot
                // hold the name at a readable size, however far it is spread.
                // That country does not get a name -- which is the answer an
                // atlas gives, and the only one that keeps every name that IS
                // drawn written on the globe rather than floating over it.
                if (w <= 0.0f || got < needPx * 0.80f) continue;
                stretch = w / totalW;
                totalW  = w;
                runPx   = got;
            }

            // Scale curvature proportionally -- to the run as it was LAID OUT,
            // grown by the stretch but not without limit. The bow has to grow
            // with the run or the arc flattens out of shape, and it must not
            // grow with the whole of a fivefold stretch or it throws the name
            // clean off the country it belongs to.
            const float laidW = totalW / stretch;
            float curvScale = (label.span > 0)
                            ? (laidW * std::min(stretch, 2.0f)) / label.span
                            : 1.0f;
            float useCurvature = label.curvature * curvScale;

            Vector2 dir = {cosf(label.angle), sinf(label.angle)};
            Vector2 perp = {-dir.y, dir.x};
            float cursor = -totalW * 0.5f;

            if (declutter) {
                // ── Deciding what overlaps, from the name as it is DRAWN ──
                //
                // The first version bounded each name with an axis-aligned box
                // sized from its character count. That is wrong in three ways at
                // once, and all three bite hardest at the limb: a country's name
                // is set along its OWN axis, it is usually bowed, and the
                // projection compresses a run of map near the edge of the disc
                // to a fraction of the length a character count implies. So the
                // box claimed room the name did not use, missed room it did, and
                // was worst exactly where the crowding is.
                //
                // Sampled instead: the same map positions the glyph loop below
                // walks, through the same projection, and two names collide when
                // their sampled runs pass within a line's height of each other.
                // After the stretch the run occupies roughly the screen length
                // the glyphs asked for.
                const float span = std::max(needPx, runPx);
                const float rad = displayFs * 0.5f;
                // Close enough together that two names cannot cross between
                // consecutive samples without one of them noticing.
                const int NS = std::clamp((int)(span / std::max(rad, 1.0f)) + 2, 3, 24);

                m_labelPts.clear();
                for (int si = 0; si < NS; ++si) {
                    const float pf = (float)si / (float)(NS - 1);
                    const float cur = (pf - 0.5f) * totalW;
                    const float off = sinf(pf * PI) * useCurvature;
                    Vector2 w{center.x + dir.x * cur + perp.x * off,
                              center.y + dir.y * cur + perp.y * off};
                    Vector2 sp2{};
                    if (pixelToScreen(w.x, w.y, sp2.x, sp2.y) == Facing::Behind) continue;
                    m_labelPts.push_back(sp2);
                }
                if (m_labelPts.empty()) continue;

                bool clash = false;
                for (const PlacedLabel& q : taken) {
                    const float lim = (rad + q.radius) * (rad + q.radius);
                    for (size_t ia = 0; ia < m_labelPts.size() && !clash; ++ia) {
                        for (size_t ib = 0; ib < q.pts.size(); ++ib) {
                            const float ddx = m_labelPts[ia].x - q.pts[ib].x;
                            const float ddy = m_labelPts[ia].y - q.pts[ib].y;
                            if (ddx * ddx + ddy * ddy < lim) { clash = true; break; }
                        }
                    }
                    if (clash) break;
                }
                if (clash) continue;
                taken.push_back({m_labelPts, rad});
            }

            for (size_t ci = 0; ci < chars.size(); ci++) {
                // The STRETCHED advance. Widening the run without widening the
                // steps taken across it moves where the name starts and leaves
                // the letters as tightly packed as they were -- which is what
                // the last two attempts at this actually did, and why the smears
                // survived a fix that measured correct every time: the run was
                // the right length and nothing walked along it.
                float cw = chars[ci].advance * stretch;
                float charCenter = cursor + cw * 0.5f;
                float p = (charCenter + totalW * 0.5f) / totalW;

                float curvatureOffset = sinf(p * PI) * useCurvature;
                Vector2 pos = {
                    center.x + dir.x * cursor + perp.x * curvatureOffset,
                    center.y + dir.y * cursor + perp.y * curvatureOffset
                };

                // ── Orientation, taken from the PROJECTION rather than from
                // the map ──
                //
                // In map space a label's angle is a constant. On a sphere the
                // same line of text runs uphill at one end of a country and
                // downhill at the other, and a fixed angle makes the name slide
                // off the surface it is naming. So the character's direction is
                // measured on SCREEN: project the glyph and a point just along
                // the text from it, and take the angle between them. On the flat
                // map the projection is affine and this reproduces exactly what
                // the constant angle gave.
                const float tangent = atan2f(cosf(p * PI) * PI * useCurvature, totalW);
                const float aheadA = label.angle + tangent;
                const Vector2 ahead = {pos.x + cosf(aheadA) * 6.0f,
                                       pos.y + sinf(aheadA) * 6.0f};

                Vector2 screenPos{}, screenAhead{};
                if (pixelToScreen(pos.x, pos.y, screenPos.x, screenPos.y) == Facing::Behind) {
                    cursor += cw;
                    if (ci < chars.size() - 1) cursor += spacing;
                    continue;      // this glyph is round the back
                }
                float deg;
                if (pixelToScreen(ahead.x, ahead.y, screenAhead.x, screenAhead.y) == Facing::Front) {
                    deg = atan2f(screenAhead.y - screenPos.y,
                                 screenAhead.x - screenPos.x) * RAD2DEGF;
                } else {
                    deg = aheadA * RAD2DEGF;   // at the very limb, fall back
                }
                char buf[8] = {};
                int wpos = 0;
                int cpv = chars[ci].cp;
                if (cpv < 0x80) { buf[wpos++] = (char)cpv; }
                else if (cpv < 0x800) { buf[wpos++] = (char)(0xC0 | (cpv >> 6)); buf[wpos++] = (char)(0x80 | (cpv & 0x3F)); }
                else if (cpv < 0x10000) { buf[wpos++] = (char)(0xE0 | (cpv >> 12)); buf[wpos++] = (char)(0x80 | ((cpv >> 6) & 0x3F)); buf[wpos++] = (char)(0x80 | (cpv & 0x3F)); }
                else { buf[wpos++] = (char)(0xF0 | (cpv >> 18)); buf[wpos++] = (char)(0x80 | ((cpv >> 12) & 0x3F)); buf[wpos++] = (char)(0x80 | ((cpv >> 6) & 0x3F)); buf[wpos++] = (char)(0x80 | (cpv & 0x3F)); }
                buf[wpos] = 0;

                DrawTextPro(chars[ci].fallback ? m_fallbackFont : baseFont, buf, screenPos,
                            {0, displayFs * 0.5f}, deg, displayFs, 0, col);

                cursor += cw;
                if (ci < chars.size() - 1) cursor += spacing * stretch;
            }
        }
    }
}

void MapRenderer::draw(const LandSeaMap& landSea, const ProvinceMap& provinces, const CountryMap& countries) {
    preparePolitical(); // repaint the political layer if its inputs changed
    prepareOverlay();   // and the overlay target if its table changed
    if (m_view == ViewMode::Globe) {
        if (!m_globe) {
            m_globe = new GlobeView(m_mapW, m_mapH);
            if (m_haveSky) m_globe->setSky(m_sky);
            if (m_haveNight) m_globe->setNight(m_night);
        }
        // WHICH layers are drawn is derived, not announced. Every show/hide
        // toggle changes the stack, and requiring each one to remember to mark
        // the composite stale is a rule that gets broken by the next overlay
        // somebody adds -- the symptom being a globe that quietly shows the
        // previous view's layers. A signature over the stack cannot be
        // forgotten. Pixel changes still mark themselves: see above.
        unsigned long long sig = 1469598103934665603ULL;
        // The wanted resolution is part of the signature, so zooming in rebuilds
        // the composite at the size the new view needs without anyone having to
        // remember to say so.
        {
            const SurfaceWindow sw = surfaceWindow();
            auto q = [](float f) { return (unsigned long long)(long long)(f * 100000.0f); };
            sig = (sig ^ q(sw.u0)) * 1099511628211ULL;
            sig = (sig ^ q(sw.v0)) * 1099511628211ULL;
            sig = (sig ^ q(sw.du)) * 1099511628211ULL;
            sig = (sig ^ q(sw.dv)) * 1099511628211ULL;
            sig = (sig ^ (unsigned long long)sw.texW) * 1099511628211ULL;
        }
        for (const Layer& l : layerStack(landSea)) {
            sig = (sig ^ l.tex.id) * 1099511628211ULL;
            sig = (sig ^ ColorToInt(l.tint)) * 1099511628211ULL;
        }
        // The id alone is not identity: GL hands a freed id straight back, so
        // two different textures can hash the same. What actually changed is
        // WHICH province is selected, so that goes in too.
        sig = (sig ^ (unsigned long long)(m_selectedProvinceId + 1)) * 1099511628211ULL;
        if (sig != m_surfaceSig) { m_surfaceSig = sig; m_surfaceDirty = true; }
        if (m_surfaceDirty || m_surface.id == 0) buildSurface(landSea);
        m_globe->setSurface(m_surface.texture);
        m_globe->setMorph(morphEased());
        m_globe->draw(m_screenW, m_screenH);
        // Labels ride on the surface, whatever shape it is in at the moment.
        drawCountryNames();
        // NO early return. Everything below -- picking a province, the hover
        // tooltip, the selection -- used to sit past one, so on the globe a
        // click did nothing at all: the map was a picture you could turn and
        // not a map you could use. Same shape of fault as the country names,
        // in the same function, found the same way: by somebody trying to play
        // on it. The one 2D-only step below is the mouse-to-map conversion,
        // and that already had a globe path waiting in screenToPixel.
    } else {

    BeginMode2D(m_camera);

    float viewW = m_screenW / m_camera.zoom;
    float left = m_camera.target.x - viewW * 0.5f;
    float right = m_camera.target.x + viewW * 0.5f;
    int tileStart = static_cast<int>(std::floor(left / m_mapW));
    int tileEnd = static_cast<int>(std::ceil(right / m_mapW));

    // ── A MOD'S EFFECT ON THE MAP TARGET ──
    //
    // Around the layer stack, so it covers the province raster and everything
    // painted into it -- and NOTHING else. Army counters, labels, panels and the
    // Mod Menu are drawn by Game after this and are not in the pass, which is
    // the property the whole capability rests on.
    //
    // No extra geometry and no render target: these are the quads the map was
    // going to draw anyway, with one shader bound around them. Returns false and
    // binds nothing when no mod has asked for anything, which is every session
    // without an effect mod.
    //
    // THE GLOBE IS NOT COVERED. The sphere samples a cached composite inside its
    // own shader, so there is nowhere to bind this; doing it there needs either a
    // rebuild of that composite every frame or a second target, and both want
    // eyes on a real globe before they ship. A mod cannot ask which view is up,
    // so for now MAP means the flat map.
    const bool fx = m_modEffects &&
                    odeffect::beginPass(*m_modEffects, odeffect::Target::Map,
                                        {0.0f, 0.0f, (float)m_screenW, (float)m_screenH});
    for (const Layer& l : layerStack(landSea)) {
        if (l.tex.id == 0) continue;
        // Drawn to the MAP's world size, not the texture's pixel size. A layer
        // whose texture was shrunk to fit the GL (setProvinceIndex downscales
        // the province index, and the political/overlay targets follow it) must
        // still cover the whole world rather than a corner of it; a full-sized
        // layer maps 1:1 and is unchanged.
        const Rectangle src{0.0f, 0.0f, (float)l.tex.width, (float)l.tex.height};
        const float mw = (float)m_mapW, mh = (float)m_mapH;
        for (int tx = tileStart; tx < tileEnd; ++tx) {
            const Rectangle dst{(float)tx * mw + l.area.x * mw, l.area.y * mh,
                                l.area.width * mw, l.area.height * mh};
            DrawTexturePro(l.tex, src, dst, {0.0f, 0.0f}, 0.0f, l.tint);
        }
    }
    if (fx) odeffect::endPass();

    EndMode2D();

    drawCountryNames();

    }

    // Skip click/tooltip when paused (menu overlay handles input)
    if (m_paused) return;

    // Where the cursor is ON THE MAP, whichever projection is up. screenToPixel
    // already answers this for both, and reports -1 when the click missed the
    // planet entirely.
    int px = 0, py = 0;
    screenToPixel(getMouse().x, getMouse().y, px, py);
    const bool onPlanet = (px >= 0 && py >= 0);

    int pxWrapped = px;
    while (pxWrapped < 0) pxWrapped += m_mapW;
    while (pxWrapped >= m_mapW) pxWrapped -= m_mapW;

    auto findProvince = [&](int cx, int cy, int radius) -> const Province* {
        const Province* p = provinces.getProvince(cx, cy);
        if (p) return p;
        for (int r = 1; r <= radius; ++r) {
            for (int dx = -r; dx <= r; ++dx) {
                int nx = cx + dx;
                while (nx < 0) nx += m_mapW;
                while (nx >= m_mapW) nx -= m_mapW;
                int ny1 = cy - r, ny2 = cy + r;
                if (ny1 >= 0) { p = provinces.getProvince(nx, ny1); if (p) return p; }
                if (ny2 < m_mapH) { p = provinces.getProvince(nx, ny2); if (p) return p; }
            }
            for (int dy = -(r - 1); dy <= r - 1; ++dy) {
                int ny = cy + dy;
                if (ny < 0 || ny >= m_mapH) continue;
                int nx1 = cx - r, nx2 = cx + r;
                while (nx1 < 0) nx1 += m_mapW;
                while (nx1 >= m_mapW) nx1 -= m_mapW;
                while (nx2 < 0) nx2 += m_mapW;
                while (nx2 >= m_mapW) nx2 -= m_mapW;
                p = provinces.getProvince(nx1, ny); if (p) return p;
                p = provinces.getProvince(nx2, ny); if (p) return p;
            }
        }
        return nullptr;
    };

    const Province* prov = (py >= 0 && py < m_mapH) ? findProvince(pxWrapped, py, 10) : nullptr;
    // Recorded rather than recomputed by anyone who wants it. Finding the
    // province under the cursor is a search this already does every frame, and
    // a second caller doing it again would double that cost for an answer that
    // is sitting right here.
    m_hoveredProvinceId = prov ? prov->id : 0;

    if (prov) {
        // The owner the player KNOWS (fog of war); the truth without fog.
        const Country* c = countries.getCountry(knownOwnerOf(*prov));
        int pad = 4;
        int flagW = 96, flagH = 48;
        int fontSize = 20;
        int tipPad = pad;

        if (m_debugMode) {
            // Debug ON: show province name, no flag in tooltip
            std::string tooltip = prov->name;
            if (c) tooltip += " (" + c->name + ")";
            int totalW = MeasureText(tooltip.c_str(), fontSize) + 2 * tipPad + tipPad;
            int totalH = flagH + 2 * tipPad;
            int tipX = m_screenW - totalW - tipPad;
            int tipY = tipPad;
            DrawRectangle(tipX, tipY, totalW, totalH, {0, 0, 0, 180});
            DrawText(tooltip.c_str(), tipX + tipPad, (totalH - fontSize) / 2 + tipY, fontSize, WHITE);
        } else {
            // Debug OFF: show country name + flag only
            std::string tooltip = c ? c->name : prov->name;
            int totalW = 2 * tipPad + flagW + tipPad + MeasureText(tooltip.c_str(), fontSize) + 2 * tipPad;
            int totalH = flagH + 2 * tipPad;
            int tipX = m_screenW - totalW - tipPad;
            int tipY = tipPad;
            DrawRectangle(tipX, tipY, totalW, totalH, {0, 0, 0, 180});

            bool flagDrawn = false;
            if (c && m_countryFlags) {
                auto fit = m_countryFlags->find(c->id);
                if (fit != m_countryFlags->end() && fit->second.id > 0) {
                    DrawTexturePro(fit->second,
                        {0, 0, (float)fit->second.width, (float)fit->second.height},
                        {(float)(tipX + tipPad), (float)(tipY + tipPad), (float)flagW, (float)flagH},
                        {0, 0}, 0.0f, WHITE);
                    flagDrawn = true;
                }
            }
            int textX = flagDrawn ? tipX + tipPad + flagW + tipPad : tipX + tipPad;
            DrawText(tooltip.c_str(), textX, (totalH - fontSize) / 2 + tipY, fontSize, WHITE);
        }
    } else if (m_debugMode && py >= 0 && py < m_mapH) {
        float lon, lat;
        landSea.pixelToLonLat(pxWrapped, py, lon, lat);
        DrawText(TextFormat(T("Ocean (%.1f, %.1f)"), lon, lat), 10, 5, 20, SKYBLUE);
    }

    // Click to select province (skip if clicking bottom panel or province info panel)
    bool onPanel = pointOverPanels(getMouse());
    if (IsMouseButtonReleased(MOUSE_BUTTON_LEFT) && !m_wasDragged && !m_blockLeftPan && !onPanel) {
        if (prov) {
            int pid = prov->id;
            m_selectedProvinceId = (m_selectedProvinceId == pid) ? 0 : pid;
        } else {
            m_selectedProvinceId = 0;
        }
        buildSelectionGlow();
        m_wasDragged = false;
    }

    if (m_debugMode) {
        // Show selection info with flag
        if (m_selectedProvinceId > 0) {
            auto it = provinces.getAllProvinces().find(m_selectedProvinceId);
            if (it != provinces.getAllProvinces().end()) {
                const Province& sel = it->second;
                const Country* c = countries.getCountry(knownOwnerOf(sel));
                std::string info = std::string(T("Selected: ")) +
                                   od::i18n::properName(sel.name);
                if (c) info += " (" + od::i18n::properName(c->name) + ")";
                DrawText(info.c_str(), m_screenW / 2 - 200, m_screenH - 25, 20, YELLOW);
            }
        }

        DrawText(TextFormat(T("Zoom: %.1fx  |  Scroll to zoom, Left-drag to pan"),
                            m_camera.zoom),
                 10, m_screenH - 25, 16, LIGHTGRAY);

        int provCount = provinces.getAllProvinces().size();
        DrawText(TextFormat(T("Provinces: %d"), provCount), 10, m_screenH - 45, 16, LIGHTGRAY);
    }

    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT) && !IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
        m_wasDragged = false;
    }
}

void MapRenderer::drawSubregion(int sx, int sy, int sw, int sh,
                                float worldX, float worldY, float zoom,
                                const LandSeaMap& landSea, const ProvinceMap& provinces, const CountryMap& countries) {
    Camera2D saved = m_camera;
    m_camera.target = {worldX, worldY};
    m_camera.zoom = zoom;
    m_camera.offset = {(float)sx + sw * 0.5f, (float)sy + sh * 0.5f};

    // Clamp Y axis (X loops horizontally)
    float viewH = (float)sh / m_camera.zoom;
    m_camera.target.y = std::max(viewH * 0.5f, std::min((float)m_mapH - viewH * 0.5f, m_camera.target.y));

    BeginScissorMode(sx, sy, sw, sh);
    BeginMode2D(m_camera);

    // Horizontal tiling so map wraps around (cylindrical projection)
    float viewW = (float)sw / m_camera.zoom;
    float left = m_camera.target.x - viewW * 0.5f;
    float right = m_camera.target.x + viewW * 0.5f;

    const Texture2D& lsTex = landSea.getTexture();
    int tileStart = static_cast<int>(std::floor(left / m_mapW));
    int tileEnd = static_cast<int>(std::ceil(right / m_mapW));
    for (int tx = tileStart; tx < tileEnd; ++tx) {
        DrawTexture(lsTex, tx * m_mapW, 0, WHITE);
    }

    if (m_politicalTex.id > 0 && m_showPolitical) {
        for (int tx = tileStart; tx < tileEnd; ++tx) {
            DrawTexture(m_politicalTex, tx * m_mapW, 0, WHITE);
        }
    }

    // Claims wash (map editor's claims brush). Sits above the political fill
    // so claimed provinces read clearly, but below borders/highlight.
    if (m_claimsTex.id > 0 && m_showClaims) {
        for (int tx = tileStart; tx < tileEnd; ++tx) {
            DrawTexture(m_claimsTex, tx * m_mapW, 0, WHITE);
        }
    }

    if (m_editorOverlayTex.id > 0 && m_showEditorOverlay) {
        for (int tx = tileStart; tx < tileEnd; ++tx) {
            DrawTexture(m_editorOverlayTex, tx * m_mapW, 0, WHITE);
        }
    }

    if (m_borderTex.id > 0) {
        Color bc = ColorAlpha(BLACK, 0.15f);
        for (int tx = tileStart; tx < tileEnd; ++tx) {
            DrawTexture(m_borderTex, tx * m_mapW, 0, bc);
        }
    }

    // Pulsing selection highlight (map editor)
    if (m_highlightTex.id > 0) {
        float pulse = 0.30f + 0.18f * odAccess::wave(4.0f);
        Color hc = ColorAlpha(WHITE, pulse);
        for (int tx = tileStart; tx < tileEnd; ++tx) {
            DrawTexture(m_highlightTex, tx * m_mapW + m_highlightX, m_highlightY, hc);
        }
    }

    EndMode2D();
    EndScissorMode();

    m_camera = saved;
}

void MapRenderer::screenToPixel(float sx, float sy, int& px, int& py) const {
    if (m_view == ViewMode::Globe && m_globe) {
        // A click that misses the planet lands on empty space. Reported as
        // province 0 by leaving the coordinates outside the raster, which is
        // what callers already treat as "nothing there".
        // Same rule as pixelToScreen: while the planet is unrolling, a click
        // resolves to nowhere rather than to a province that is not under the
        // cursor.
        if (m_morphing || !m_globe->screenToPixel(sx, sy, m_screenW, m_screenH, px, py)) {
            px = -1; py = -1;
        }
        return;
    }
    Vector2 screenPos = { sx, sy };
    Vector2 worldPos = GetScreenToWorld2D(screenPos, m_camera);
    py = static_cast<int>(worldPos.y);
    px = static_cast<int>(worldPos.x);
    while (px < 0) px += m_mapW;
    while (px >= m_mapW) px -= m_mapW;
}

bool MapRenderer::globeCentreOnScreen(float& sx, float& sy) const {
    if (m_view != ViewMode::Globe || !m_globe || m_morphing) return false;
    const float u = (m_globe->longitude() + PI) / (2.0f * PI);
    const float v = (PI * 0.5f - m_globe->latitude()) / PI;
    return pixelToScreen(u * (float)m_mapW, v * (float)m_mapH, sx, sy) == Facing::Front;
}

MapRenderer::Facing MapRenderer::shellPoint(Vector2 from, Vector2 to, float t,
                                            float& sx, float& sy) const {
    if (m_view == ViewMode::Globe && m_globe) {
        if (m_morphing) return Facing::Behind;    // same rule as every overlay
        return m_globe->arcPoint(from.x, from.y, to.x, to.y, t,
                                 m_screenW, m_screenH, sx, sy)
             ? Facing::Front : Facing::Behind;
    }
    // Flat: the short way round, and a straight line, exactly as before.
    //
    // Anchored on the SOURCE's tile copy and stepped from there, rather than
    // each point choosing its own nearest copy. That is what the old arrow code
    // did -- it corrected the destination back onto the source's copy by hand --
    // and a shot across the antimeridian is the case where the two disagree.
    float dx = to.x - from.x;
    while (dx >  (float)m_mapW * 0.5f) dx -= (float)m_mapW;
    while (dx < -(float)m_mapW * 0.5f) dx += (float)m_mapW;
    const float anchored = from.x + roundf((m_camera.target.x - from.x) / (float)m_mapW)
                                    * (float)m_mapW;
    const Vector2 v = GetWorldToScreen2D({anchored + dx * t,
                                          from.y + (to.y - from.y) * t}, m_camera);
    sx = v.x;
    sy = v.y;
    return Facing::Front;
}

MapRenderer::Facing MapRenderer::pixelToScreen(float px, float py,
                                              float& sx, float& sy) const {
    if (m_view == ViewMode::Globe && m_globe) {
        m_globe->setMorph(morphEased());   // update() moves it, draw() is later
        if (!m_globe->pixelToScreen(px, py, m_screenW, m_screenH, sx, sy))
            return Facing::Behind;
        // ── The last few degrees before the horizon ──
        //
        // Ground there is seen so nearly edge-on that a whole continent of it
        // lands in a band a few pixels wide, and every marker standing on it
        // piles into that band -- a wall of overlapping counters round the limb
        // that says nothing and hides the limb itself. They are dropped a little
        // before the true horizon instead. The names already do this for
        // themselves, and more strictly, so this does not change them.
        if (m_globe->facing(px, py) < 0.12f) return Facing::Behind;
        return Facing::Front;
    }
    // The map wraps horizontally: project the tile copy nearest the camera
    float wrapped = px + roundf((m_camera.target.x - px) / (float)m_mapW) * (float)m_mapW;
    Vector2 v = GetWorldToScreen2D({wrapped, py}, m_camera);
    sx = v.x;
    sy = v.y;
    // The flat map has no hidden half, so there is nothing here to hide behind.
    return Facing::Front;
}

const Camera2D& MapRenderer::getCamera() const {
    if (m_view != ViewMode::Globe || !m_globe) return m_camera;
    m_viewCamera = m_camera;
    m_viewCamera.zoom = getZoom();
    return m_viewCamera;
}

float MapRenderer::getZoom() const {
    if (m_view != ViewMode::Globe || !m_globe) return m_camera.zoom;
    if (m_morphing) {
        // Between the two views' own numbers, so what is sized by it does not
        // jump when the switch starts or when it ends.
        const float e = morphEased();
        return m_camera.zoom * powf(globeZoom() / m_camera.zoom, e);
    }
    return globeZoom();
}

float MapRenderer::globeZoom() const {
    // Pixels the planet's radius covers on screen, from the perspective
    // projection, divided by the map pixels one radius represents. That makes
    // the number mean the same thing in both views -- which is the only reason
    // the call sites can stay as they are.
    const float halfFovTan = tanf(45.0f * 0.5f * DEG2RAD);
    const float pixelsPerRadius = (m_screenH * 0.5f) / (halfFovTan * m_globe->distance());
    const float mapPixelsPerRadius = (float)m_mapW / (2.0f * PI);
    return pixelsPerRadius / mapPixelsPerRadius;
}

void MapRenderer::setViewMode(ViewMode m) {
    if (m == headingFor()) return;
    if (m_morphing) {                       // changed your mind half way
        m_flatPending = (m == ViewMode::Flat);
        m_morphTo = m_flatPending ? 0.0f : 1.0f;
        return;
    }

    // Carry the view across, BOTH WAYS. Switching is a change of projection,
    // not of place: whatever ground was in front of you stays in front of you.
    // Done here rather than by the caller so there is one definition of what
    // "the same place" means, and so the round trip actually returns you where
    // you started instead of drifting a little each time.
    if (m == ViewMode::Globe) {
        if (!m_globe) {
            m_globe = new GlobeView(m_mapW, m_mapH);
            if (m_haveSky) m_globe->setSky(m_sky);
            if (m_haveNight) m_globe->setNight(m_night);
        }
        m_globe->lookAt(m_camera.target.x, m_camera.target.y);
        anchorSheetToFlat();
        m_surfaceDirty = true;
        m_view = ViewMode::Globe;
        m_flatPending = false;
        // Wound back to flat explicitly. Without this the very first switch of a
        // session finds m_morph already at 1 -- its initial value, because the
        // globe IS a sphere whenever it is drawn normally -- and the animation
        // completes on the frame it starts, so the first F7 a player presses is
        // the only one that cuts.
        m_morph = 0.0f;
        m_morphTo = 1.0f;
        m_morphing = true;
    } else if (m_globe) {
        // Going the other way the view does NOT flip yet: the sphere has to
        // unroll first, and only the 3D path can draw that. m_flatPending marks
        // the intent; the flip happens in finishTransition() once it is flat.
        //
        // The destination framing is settled HERE, before the animation starts,
        // and the sheet anchored on it -- otherwise the unroll ends on one
        // framing and the 2D view takes over with another, which is the same
        // jump at the other end. Zoom comes across as well as position: matching
        // half the framing is matching none of it.
        const float globeZoom = getZoom();     // still the globe's, m_view unchanged
        const float u = (m_globe->longitude() + PI) / (2.0f * PI);
        const float v = (PI * 0.5f - m_globe->latitude()) / PI;
        m_camera.target = { u * (float)m_mapW, v * (float)m_mapH };
        m_camera.zoom   = std::clamp(globeZoom, m_minZoom, m_maxZoom);
        anchorSheetToFlat();
        m_flatPending = true;
        m_morph = 1.0f;      // the sphere it is unrolling FROM
        m_morphTo = 0.0f;
        m_morphing = true;
    } else {
        m_view = m;
    }
    if (m_morphing && !m_globe->canBend()) snapViewMode(m);
}

// Frame a 3D camera onto the flat sheet so it reproduces exactly what the 2D view is showing right now. This
// is what makes the unroll begin where the eye already is: without it the
// animation opens on a whole-world shot and the first frame is a jump.
void MapRenderer::anchorSheetToFlat() {
    if (!m_globe) return;
    // Wrapped first: the flat map repeats horizontally and its camera target is
    // free to wander outside the raster.
    float tpx = m_camera.target.x;
    while (tpx < 0.0f) tpx += (float)m_mapW;
    while (tpx >= (float)m_mapW) tpx -= (float)m_mapW;

    m_globe->setSheetView(PI * (0.5f - m_camera.target.y / (float)m_mapH),
                          PI * (2.0f * tpx / (float)m_mapW - 1.0f),
                          globe::sheetHeight(m_camera.zoom, m_mapW, m_screenH));
}

void MapRenderer::snapViewMode(ViewMode m) {
    m_morphHeld = false;
    setViewMode(m);
    if (!m_morphing) return;
    m_morph = m_morphTo;
    m_morphing = false;
    finishTransition();
}

void MapRenderer::finishTransition() {
    if (!m_flatPending) return;
    // The camera was carried across when the switch was ASKED FOR, not here --
    // the sheet has to be framed on the destination before the animation runs,
    // or the last frame of the unroll and the first frame of the flat map are
    // two different pictures.
    m_view = ViewMode::Flat;
    m_flatPending = false;
    // The vertical clamp in update() pulls the target inside the map edges on
    // the next frame, which is where that rule already lives.
}

void MapRenderer::setNight(const GlobeView::Night& n) {
    m_night = n;
    m_haveNight = true;
    if (m_globe) m_globe->setNight(m_night);
}

void MapRenderer::setSky(const GlobeViewSky& sky) {
    m_sky = sky;
    m_haveSky = true;
    if (m_globe) m_globe->setSky(m_sky);
}

void MapRenderer::orbitGlobe(float dx, float dy) {
    if (m_view == ViewMode::Globe && m_globe) m_globe->orbit(dx, dy);
}

void MapRenderer::setGlobeDistance(float d) {
    if (m_globe) m_globe->setDistance(d);
}

void MapRenderer::zoomGlobe(float amount) {
    if (m_view == ViewMode::Globe && m_globe) m_globe->zoom(amount);
}
