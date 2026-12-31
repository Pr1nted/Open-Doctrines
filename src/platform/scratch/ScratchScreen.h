// The screen of Linux on Scratch: /dev/fb0, 480x360 r5g6b5, which odnet.js
// paints onto the stage. tools/scratch/odfb.c is the same thing from the
// shell; the control block both write is described there.
#pragma once
#include <cstdint>
#include <string>

namespace odscreen {

constexpr int kWidth = 480;
constexpr int kHeight = 360;

inline uint16_t rgb(int r, int g, int b) {
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

/** Text in the built-in 5x7 font, scale pixels to a font pixel. Upper case
 *  only (lower case is drawn as upper); characters it lacks are blank. */
void text(uint16_t* px, int x, int y, const std::string& s, int scale, uint16_t colour);
int textWidth(const std::string& s, int scale);

/** Write a frame to /dev/fb0 and show it. False if there is no screen (a
 *  kernel without the framebuffer), in which case nothing is shown. */
bool present(const uint16_t* px);

/** Give the stage back to the terminal. */
void release();

}  // namespace odscreen
