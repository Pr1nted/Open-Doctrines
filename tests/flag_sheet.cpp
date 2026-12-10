// A contact sheet of flags, rendered headless through the game's own renderer.
//
//   FlagSheet generate <dataDir> <out.png> [perRow]
//       Flags from the shared generator (src/flag/FlagGen.h): one row per
//       region of the political compass, each flag checked against the ones
//       before it, as a map's worth of new countries would be.
//
//   FlagSheet restyle <dataDir> <out.png> [ISO ...]
//       Each real flag in a row, followed by the flags its eight new
//       governments would design (communist, socialist, nationalist, liberal;
//       committed, radical), the way Game::designIdentityFlags builds them:
//       the shared generator, the old flag's colours offered as a nod.
//
// Nothing here judges the result -- it is for looking at. The contrast rules
// the renderer applies live in src/renderer/FlagColor.h.

#include "PoliticalIdentity.h"
#include "renderer/FlagColor.h"
#include "flag/FlagGen.h"
#include "flag/FlagLookalike.h"
#include <filesystem>
#include "renderer/FlagRenderer.h"
#include "raylib.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static void blit(Image* dst, const Image& src, int ox, int oy) {
    for (int y = 0; y < src.height; ++y)
        for (int x = 0; x < src.width; ++x) {
            const Color c = GetImageColor(src, x, y);
            if (c.a == 0) continue;
            ImageDrawPixel(dst, ox + x, oy + y, c);
        }
}

static int generateSheet(const std::string& dataDir, const std::string& out, int perRow) {
    // Far left, left, centre, libertarian, authoritarian, far right.
    const float compass[][2] = {{-70, 0}, {-20, 0}, {0, 0}, {0, 60}, {0, -60}, {70, 0}};
    const int ROWS = 6, W = 128, H = 64, PAD = 6;
    Image sheet = GenImageColor(PAD + perRow * (W + PAD), PAD + ROWS * (H + PAD), Color{24, 26, 32, 255});
    std::vector<FlagPattern> existing;
    // Every real flag shipped, as the game's breakaways are checked against them.
    flaggen::LookalikeIndex real;
    for (const auto& e : std::filesystem::directory_iterator(dataDir + "/flags")) {
        if (e.path().extension() != ".png") continue;
        FlagPattern f;
        f.imagePath = "flags/" + e.path().filename().string();
        real.add(f, dataDir);
    }
    int rejected = 0;
    for (int row = 0; row < ROWS; ++row)
        for (int col = 0; col < perRow; ++col) {
            flaggen::Input in;
            in.econ = compass[row][0];
            in.social = compass[row][1];
            in.provinces = 3 + col % 9;
            in.existing = &existing;
            in.looksTaken = [&](const FlagPattern& f) {
                const bool t = real.tooClose(f, dataDir);
                rejected += t;
                return t;
            };
            const flaggen::Result r = flaggen::generate(in, (uint32_t)(row * 1000 + col) * 2654435761u);
            existing.push_back(r.actual);
            Image img = FlagRenderer::renderImage(r.actual, 256, 128, dataDir);
            if (!img.data) continue;
            ImageResize(&img, W, H);
            blit(&sheet, img, PAD + col * (W + PAD), PAD + row * (H + PAD));
            UnloadImage(img);
        }
    const bool ok = ExportImage(sheet, out.c_str());
    UnloadImage(sheet);
    std::printf("%s %s (%zu real flags indexed, %d candidates rejected as lookalikes)\n",
                ok ? "wrote" : "FAILED to write", out.c_str(), real.size(), rejected);
    return ok ? 0 : 1;
}

int main(int argc, char** argv) {
    SetTraceLogLevel(LOG_WARNING);
    if (argc >= 4 && std::strcmp(argv[1], "generate") == 0)
        return generateSheet(argv[2], argv[3], argc >= 5 ? std::atoi(argv[4]) : 10);
    if (argc < 4 || std::strcmp(argv[1], "restyle") != 0) {
        std::fprintf(stderr, "usage: FlagSheet generate|restyle <dataDir> <out.png> [...]\n");
        return 2;
    }
    const std::string dataDir = argv[2], out = argv[3];
    std::vector<std::string> isos;
    for (int i = 4; i < argc; ++i) isos.push_back(argv[i]);
    if (isos.empty())
        isos = {"GBR", "USA", "FRA", "JPN", "POL", "SWE", "TUR", "BRA", "NPL", "CHE",
                "DEU", "ITA", "CAN", "AUS", "IND", "KOR", "ZAF", "MEX", "ESP", "UKR"};

    const IdeologyQuadrant quads[] = {IdeologyQuadrant::Communist, IdeologyQuadrant::Socialist,
                                      IdeologyQuadrant::Nationalist, IdeologyQuadrant::Liberal};
    const int W = 128, H = 64, PAD = 6, COLS = 9;
    Image sheet = GenImageColor(PAD + COLS * (W + PAD), PAD + (int)isos.size() * (H + PAD), Color{24, 26, 32, 255});

    for (size_t row = 0; row < isos.size(); ++row) {
        FlagPattern root;
        root.imagePath = "flags/" + isos[row] + ".png";
        std::vector<Color> rootColors;
        {
            Image im = FlagRenderer::renderImage(root, 64, 32, dataDir);
            if (im.data) {
                rootColors = flagcolor::dominantColors(im, 0, 0, im.width, im.height, 0.08f, 4);
                UnloadImage(im);
            }
        }
        std::vector<FlagPattern> existing{root};
        for (int col = 0; col < COLS; ++col) {
            FlagPattern f = root;
            if (col > 0) {
                PoliticalIdentity id;
                id.quadrant  = quads[(col - 1) / 2];
                id.intensity = ((col - 1) % 2) ? IdeologyIntensity::Radical : IdeologyIntensity::Committed;
                flaggen::Input in;
                politid::identityCompass(id, in.econ, in.social);
                in.allowHate = false;   // the censored build, as a sheet is shown
                in.parentColors = rootColors;
                in.existing = &existing;
                in.provinces = 20;
                f = flaggen::generate(in, politid::identityFlagSeed(isos[row], id)).censored;
            }
            // Rendered at the game's size, then shrunk, as the panels show it.
            Image img = FlagRenderer::renderImage(f, 256, 128, dataDir);
            if (!img.data) continue;
            ImageResize(&img, W, H);
            blit(&sheet, img, PAD + col * (W + PAD), PAD + (int)row * (H + PAD));
            UnloadImage(img);
        }
    }
    const bool ok = ExportImage(sheet, out.c_str());
    UnloadImage(sheet);
    std::printf("%s %s\n", ok ? "wrote" : "FAILED to write", out.c_str());
    return ok ? 0 : 1;
}
