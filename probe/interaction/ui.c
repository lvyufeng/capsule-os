// SPDX-License-Identifier: Apache-2.0
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include "../splash.c"
#define main pulse_selftest
#include "../pulse.c"
#undef main

struct tile {
    uint16_t x, y, w, h;
    uint8_t pixels[16384];
};

static int paint(int fd, int x, int y, int w, int h, int point, int dot)
{
    static struct tile t;
    if (x < 0) { w += x; x = 0; }
    if (y < 2) { h -= 2-y; y = 2; }
    if (x+w > 1080) w = 1080-x;
    if (y+h > 1920) h = 1920-y;
    if (w <= 0 || h <= 0 || w*h > 16384) return -1;
    t.x = x; t.y = y; t.w = w; t.h = h;
    for (int j = y; j < y+h; j++) {
        for (int i = x; i < x+w; i++) {
            int l = capsule_luma(i, j);
            if (i >= 468 && i <= 612 && j >= 1228 && j <= 1252)
                l = capsule_pulse(i, j, dot);
            if (point >= 0) {
                int dx = i-(point & 65535), dy = j-(point >> 16);
                int d = dx*dx + dy*dy;
                if ((d >= 48*48 && d <= 54*54) || d <= 64)
                    l = l > 130 ? 0 : 255;
                else if (d >= 60*60 && d <= 62*62)
                    l = l > 130 ? 24 : 160;
            }
            t.pixels[(j-y)*w+i-x] = l;
        }
    }
    int n = 8+w*h;
    return write(fd, &t, n) == n ? 0 : -1;
}

static int cursor(int fd, int center, int point, int dot)
{
    if (center < 0) return 0;
    return paint(fd, (center & 65535)-62, (center >> 16)-62, 125, 125, point, dot);
}

void cap_ui(void)
{
    int fd = open("/dev/capui", O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
    int last = -1, prev = 1;
    for (int y = 2; y < 1920; y += 15)
        if (paint(fd, 0, y, 1080, 15, -1, prev)) goto done;
    for (int frame = 0; frame < 1100; frame++) {
        int state[2];
        if (read(fd, state, sizeof(state)) != sizeof(state)) break;
        int p = state[0], dot = state[1];
        if (p != last || dot != prev) {
            if (cursor(fd, last, p, dot) ||
                (dot != prev && paint(fd, 468, 1228, 145, 25, p, dot)) ||
                cursor(fd, p, p, dot)) break;
            last = p;
            prev = dot;
        }
        nanosleep(&(struct timespec){.tv_nsec = 32000000}, NULL);
    }
    cursor(fd, last, -1, prev);
done:
    close(fd);
}
