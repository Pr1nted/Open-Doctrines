/*
 * odfb: the screen of Linux on Scratch.
 *
 *   odfb test    draw a test pattern into /dev/fb0 and show it
 *   odfb on      show the screen over the terminal
 *   odfb off     give the stage back to the terminal
 *
 * The screen is a simple-framebuffer the device tree describes (480x360,
 * r5g6b5, tools/scratch/make_sb3.py), which Linux makes /dev/fb0. Writing it
 * is ordinary Linux; what Linux has no word for is "a frame is finished, show
 * it", so that goes through a control block in the mailbox page, the way
 * odget's downloads do: the machine has no MMU, so the page is simply at its
 * physical address. odnet.js reads it each animation frame:
 *   +0 magic "ODFB"   +4 frame counter   +8 show (1) or not (0)
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define W 480
#define H 360
#define SCREEN_CTL 0x83FFC900u

struct screen_ctl { uint32_t magic, frame, show; };
static volatile struct screen_ctl* const ctl = (volatile struct screen_ctl*)SCREEN_CTL;

static void present(int show)
{
    ctl->magic = 0x4246444f;
    ctl->frame = ctl->frame + 1;
    ctl->show = (uint32_t)show;
}

static uint16_t rgb(int r, int g, int b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

static int test(void)
{
    static uint16_t px[W * H];
    static const uint8_t bars[8][3] = {
        {255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
        {255, 0, 255}, {255, 0, 0}, {0, 0, 255}, {0, 0, 0} };
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint16_t c;
            if (y < 200) {
                const uint8_t* b = bars[x * 8 / W];
                c = rgb(b[0], b[1], b[2]);
            } else if (y < 260) {
                int v = x * 255 / (W - 1);
                c = rgb(v, v, v);
            } else {
                c = ((x / 20 + y / 20) & 1) ? rgb(40, 70, 60) : rgb(200, 180, 120);
            }
            if (x < 4 || y < 4 || x >= W - 4 || y >= H - 4) c = rgb(255, 128, 0);
            px[y * W + x] = c;
        }
    int fd = open("/dev/fb0", O_WRONLY);
    if (fd < 0) { perror("odfb: /dev/fb0"); return 1; }
    const char* p = (const char*)px;
    size_t left = sizeof px;
    while (left) {
        ssize_t n = write(fd, p, left);
        if (n <= 0) { perror("odfb: write"); close(fd); return 1; }
        p += n; left -= (size_t)n;
    }
    close(fd);
    present(1);
    puts("odfb: test pattern shown; 'odfb off' for the terminal");
    return 0;
}

int main(int argc, char** argv)
{
    const char* cmd = argc > 1 ? argv[1] : "";
    if (!strcmp(cmd, "test")) return test();
    if (!strcmp(cmd, "on")) { present(1); return 0; }
    if (!strcmp(cmd, "off")) { present(0); return 0; }
    fputs("usage: odfb test | on | off\n", stderr);
    return 2;
}
