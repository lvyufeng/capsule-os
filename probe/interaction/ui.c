// SPDX-License-Identifier: Apache-2.0
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#ifndef CAP_HOME_UI
#include "../splash.c"
#endif
#define main pulse_selftest
#include "../pulse.c"
#undef main
#ifdef CAP_HOME_UI
#include "desktop.h"
#endif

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
#ifdef CAP_HOME_UI
            int l = home_pixel(i, j, dot);
#else
            int l = capsule_luma(i, j);
            if (i >= 468 && i <= 612 && j >= 1228 && j <= 1252)
                l = capsule_pulse(i, j, dot);
#endif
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

#ifdef CAP_HOME_UI
static int region(int fd, int x, int y, int w, int h, int p, int dot)
{
    int step = 16384 / w;
    for (int j=0; j<h; j+=step)
        if (paint(fd,x,y+j,w,h-j<step?h-j:step,p,dot)) return -1;
    return 0;
}

static void read_status(void)
{
    int m = cap_minutes(time(NULL));
    struct timespec t = {0};
    clock_gettime(CLOCK_MONOTONIC, &t);
    desk.uptime = m < 0;
    desk.minutes = m < 0 ? t.tv_sec % 3600 : m;
    desk.battery = cap_capacity();
}
#endif

void cap_ui(void)
{
    int fd = open("/dev/capui", O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
#ifdef CAP_HOME_UI
    read_status();
#endif
    int last = -1, prev = 1;
    for (int y = 2; y < 1920; y += 15)
        if (paint(fd, 0, y, 1080, 15, -1, prev)) goto done;
    for (int frame = 0; frame < 1100; frame++) {
        int state[2];
        if (read(fd, state, sizeof(state)) != sizeof(state)) break;
        int p = state[0], dot = state[1];
#ifdef CAP_HOME_UI
        int held = desk.held, phase = desk.phase;
        gesture(last,p,frame);
        if (held != desk.held) {
            if (region(fd,156,800,768,360,p,dot) || region(fd,240,1228,600,54,p,dot)) break;
        } else if (phase != desk.phase && region(fd,390,908,300,144,p,dot)) break;
        if (!(frame%8)) {
            struct desktop old = desk;
            read_status();
            if ((old.minutes != desk.minutes || old.uptime != desk.uptime) &&
                region(fd,280,330,520,210,p,dot)) break;
            if (old.battery != desk.battery && region(fd,906,89,84,38,p,dot)) break;
        }
        if (dot != prev && paint(fd,468,1633,145,25,p,dot)) break;
#endif
        if (p != last || dot != prev) {
            if (cursor(fd, last, p, dot) ||
#ifndef CAP_HOME_UI
                (dot != prev && paint(fd, 468, 1228, 145, 25, p, dot)) ||
#endif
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
