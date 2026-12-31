// Open Doctrines on the screen of Linux on Scratch: the headless server has
// no renderer, but it has the province raster, who owns each province and the
// countries' colours, which is all a political map is. Drawn after the map
// loads and after each turn of --simulate (od-play), into /dev/fb0, which
// tools/scratch/odnet.js paints onto the stage. Only the OD_SCRATCH server
// builds this file.
#include "Game.h"
#include "platform/scratch/ScratchScreen.h"

#include <algorithm>
#include <cstdio>
#include <vector>

void Game::scratchScreenDraw() {
    using namespace odscreen;
    static std::vector<uint16_t> px((size_t)kWidth * kHeight);
    const uint16_t ink = rgb(232, 224, 200), dim = rgb(150, 146, 130), bar = rgb(22, 26, 30);
    for (uint16_t& p : px) p = bar;

    // The map: 480x240 between two bars, sampled from the raster, with a dark
    // line where the next pixel along belongs to another owner.
    const int mw = m_provinces.getWidth(), mh = m_provinces.getHeight();
    const std::vector<int>& owners = displayOwners();
    if (mw > 0 && mh > 0) {
        const int top = 60, h = 240;
        std::vector<int> row((size_t)kWidth + 1), above((size_t)kWidth + 1, -1);
        auto ownerAt = [&](int sx, int sy) {
            const int x = std::min(mw - 1, sx * mw / kWidth), y = std::min(mh - 1, sy * mh / h);
            const int id = m_provinces.idAt(x, y);
            return (id > 0 && id < (int)owners.size()) ? owners[(size_t)id] : (id > 0 ? 0 : -1);
        };
        std::vector<uint16_t> colourOf;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x <= kWidth; ++x) row[(size_t)x] = x < kWidth ? ownerAt(x, y) : -2;
            for (int x = 0; x < kWidth; ++x) {
                const int o = row[(size_t)x];
                uint16_t c;
                if (o < 0) {
                    c = rgb(18, 30, 52);                                // sea
                } else {
                    if ((size_t)o >= colourOf.size()) colourOf.resize((size_t)o + 1, 1);
                    if (colourOf[(size_t)o] == 1) {
                        const Country* k = o ? m_countries.getCountry(o) : nullptr;
                        colourOf[(size_t)o] = k ? rgb(k->color.r, k->color.g, k->color.b) : rgb(80, 80, 80);
                    }
                    c = colourOf[(size_t)o];
                    const int right = row[(size_t)x + 1], up = above[(size_t)x];
                    if ((right >= 0 && right != o) || (y > 0 && up >= 0 && up != o)) {
                        c = (uint16_t)((c >> 2) & 0x39E7);      // each channel a quarter as bright
                    }
                }
                px[(size_t)(top + y) * kWidth + x] = c;
            }
            above.swap(row);
            row.assign((size_t)kWidth + 1, -2);
        }
    }

    const std::string title = "OPEN DOCTRINES";
    text(px.data(), (kWidth - textWidth(title, 3)) / 2, 19, title, 3, ink);
    char turn[32];
    snprintf(turn, sizeof turn, "TURN %d", m_turnNumber);
    text(px.data(), 16, 318, m_mapDate, 2, ink);
    text(px.data(), kWidth - 16 - textWidth(turn, 2), 318, turn, 2, dim);
    present(px.data());
}

void Game::scratchScreenRelease() { odscreen::release(); }
