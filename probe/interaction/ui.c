// SPDX-License-Identifier: Apache-2.0
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#if defined(CAP_LIVE_MIC) && !defined(CAP_HOME_UI)
#error "CAP_LIVE_MIC requires CAP_HOME_UI"
#endif
#ifdef CAP_LIVE_MIC
#include "capture.h"
#endif
#ifndef CAP_HOME_UI
#include "../splash.c"
#endif
#define main pulse_selftest
#include "../pulse.c"
#undef main
#ifdef CAP_HOME_UI
#include "desktop.h"
#endif

#ifdef CAP_LIVE_MIC
#define UI_MIC_BANNER_X 240
#define UI_MIC_BANNER_Y 1228
#define UI_MIC_BANNER_W 600
#define UI_MIC_BANNER_H 54

/* Replace the y=1230 desktop banner with the live microphone state. */
static int ui_mic_banner(int x, int y, int l)
{
    if (x < UI_MIC_BANNER_X || x >= UI_MIC_BANNER_X+UI_MIC_BANNER_W ||
        y < UI_MIC_BANNER_Y || y >= UI_MIC_BANNER_Y+UI_MIC_BANNER_H)
        return l;
    const char *text;
    int offset;
    if (home_mic_state == HOME_MIC_LIVE) {
        text = "LISTENING";
        offset = 302;
    } else if (home_mic_state == HOME_MIC_ERR) {
        text = "MIC ERROR";
        offset = 302;
    } else {
        text = "HOLD TO TALK";
        offset = 253;
    }
    return label(x-offset, y-1230, text, 7) ? 236 : 0;
}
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
#ifdef CAP_LIVE_MIC
            int l = home_live_pixel(i, j);
            if (l < 0) l = home_pixel(i, j, dot);
            l = ui_mic_banner(i, j, l);
#else
            int l = home_pixel(i, j, dot);
#endif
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

#ifdef CAP_LIVE_MIC
#define UI_MIC_HOLD_FRAMES 375u /* 12 s at 32 ms per UI frame */

static int within_limit(struct timespec start, struct timespec now)
{
    time_t delta = now.tv_sec - start.tv_sec;
    return delta >= 0 && (delta < 12 || (delta == 12 && now.tv_nsec < start.tv_nsec));
}

/* Returns 1 while a hold may capture; latches off until held becomes 0. */
static int ui_mic_hold_step(unsigned int *frames, int held)
{
    if (!held) {
        *frames = 0;
        return 0;
    }
    if (*frames >= UI_MIC_HOLD_FRAMES)
        return 0;
    (*frames)++;
    return 1;
}

static int ui_mic_state_from_poll(int held, int level)
{
    if (!held)
        return HOME_MIC_OFF;
    return level < 0 ? HOME_MIC_ERR : HOME_MIC_LIVE;
}

static int ui_mic_level_from_poll(int state, int level)
{
    if (state != HOME_MIC_LIVE || level < 0)
        return 0;
    return level > 255 ? 255 : level;
}

static int ui_mic_update(int capture)
{
    int mic = cap_mic_poll(capture);
    int state = ui_mic_state_from_poll(capture, mic);
    if (state == HOME_MIC_LIVE && home_mic_state == state && !cap_mic_fresh())
        return 0;
    return home_mic_set(state, ui_mic_level_from_poll(state, mic));
}
#endif

void cap_ui(void)
{
    int fd = open("/dev/capui", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
#ifdef CAP_LIVE_MIC
        (void)cap_mic_poll(0);
#endif
        return;
    }
#ifdef CAP_HOME_UI
    read_status();
#endif
#ifdef CAP_LIVE_MIC
    int mic_state = HOME_MIC_OFF;
    unsigned int hold_frames = 0;
    struct timespec started = {0};
    (void)home_mic_set(mic_state, 0);
#endif
    int last = -1, prev = 1;
    for (int y = 2; y < 1920; y += 15)
        if (paint(fd, 0, y, 1080, 15, -1, prev)) goto done;
    for (int frame = 0; frame < 1100; frame++) {
        int state[2];
        if (read(fd, state, sizeof(state)) != sizeof(state)) break;
        int p = state[0], dot = state[1];
#ifdef CAP_HOME_UI
#ifdef CAP_LIVE_MIC
        int held = desk.held;
#else
        int held = desk.held, phase = desk.phase;
#endif
        gesture(last,p,frame);
#ifdef CAP_LIVE_MIC
        int capture = ui_mic_hold_step(&hold_frames, desk.held);
        if (capture) {
            struct timespec now = {0};
            if (clock_gettime(CLOCK_MONOTONIC, &now)) capture = 0;
            if (hold_frames == 1) started = now;
            if (!within_limit(started, now)) capture = 0;
        }
        if (!capture && desk.held)
            desk.held = 0;
        int wave_changed = ui_mic_update(capture);
        int next_mic = home_mic_state;
        int status_changed = next_mic != mic_state;
        mic_state = next_mic;
        if (held != desk.held) {
            if (region(fd,156,800,768,360,p,dot) ||
                region(fd,UI_MIC_BANNER_X,UI_MIC_BANNER_Y,
                       UI_MIC_BANNER_W,UI_MIC_BANNER_H,p,dot) ||
                region(fd,HOME_MIC_LEFT,HOME_MIC_TOP,
                       HOME_MIC_RIGHT-HOME_MIC_LEFT,
                       HOME_MIC_BOTTOM-HOME_MIC_TOP,p,dot)) break;
        } else {
            if (wave_changed &&
                region(fd,390,908,300,144,p,dot)) break;
            if (status_changed &&
                (region(fd,UI_MIC_BANNER_X,UI_MIC_BANNER_Y,
                        UI_MIC_BANNER_W,UI_MIC_BANNER_H,p,dot) ||
                 region(fd,HOME_MIC_LEFT,HOME_MIC_TOP,
                        HOME_MIC_RIGHT-HOME_MIC_LEFT,
                        HOME_MIC_BOTTOM-HOME_MIC_TOP,p,dot))) break;
        }
#else
        if (held != desk.held) {
            if (region(fd,156,800,768,360,p,dot) || region(fd,240,1228,600,54,p,dot)) break;
        } else if (phase != desk.phase && region(fd,390,908,300,144,p,dot)) break;
#endif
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
#ifdef CAP_LIVE_MIC
    (void)cap_mic_poll(0);
    (void)home_mic_set(HOME_MIC_OFF, 0);
#endif
    close(fd);
}

/*
 * Offline selftest for the live microphone glue; it provides its own
 * cap_mic_poll stub, so do not link capture.c:
 *   gcc -std=c11 -Wall -Wextra -Werror -DCAP_HOME_UI -DCAP_LIVE_MIC \
 *       -DCAP_UI_SELFTEST probe/interaction/ui.c -o ui_selftest
 */
#ifdef CAP_UI_SELFTEST
#if !defined(CAP_LIVE_MIC) || !defined(CAP_HOME_UI)
#error "CAP_UI_SELFTEST requires CAP_HOME_UI and CAP_LIVE_MIC"
#endif
#include <stdio.h>

static int ui_selftest_poll_held = -1;
static int ui_selftest_poll_level;
int cap_mic_fresh(void) { return 1; }

int cap_mic_poll(int held)
{
    ui_selftest_poll_held = held;
    return held ? ui_selftest_poll_level : 0;
}

static int ui_selftest(void)
{
    struct timespec start = { .tv_sec = 9, .tv_nsec = 50 };
    if (!within_limit(start, (struct timespec){21, 49}) ||
        within_limit(start, (struct timespec){21, 50})) return 0;
    int ok = 1;

    ok &= ui_mic_state_from_poll(0, -1) == HOME_MIC_OFF;
    ok &= ui_mic_state_from_poll(0, 200) == HOME_MIC_OFF;
    ok &= ui_mic_level_from_poll(HOME_MIC_OFF, 200) == 0;
    ok &= ui_mic_state_from_poll(1, -1) == HOME_MIC_ERR;
    ok &= ui_mic_level_from_poll(HOME_MIC_ERR, -1) == 0;
    ok &= ui_mic_state_from_poll(1, 0) == HOME_MIC_LIVE;
    ok &= ui_mic_level_from_poll(HOME_MIC_LIVE, 0) == 0;
    ok &= ui_mic_state_from_poll(1, 255) == HOME_MIC_LIVE;
    ok &= ui_mic_level_from_poll(HOME_MIC_LIVE, 255) == 255;
    ok &= ui_mic_level_from_poll(HOME_MIC_LIVE, 256) == 255;
    ok &= ui_mic_level_from_poll(HOME_MIC_LIVE, -1) == 0;

    ui_selftest_poll_level = 77;
    ok &= cap_mic_poll(1) == 77 && ui_selftest_poll_held == 1;
    ok &= cap_mic_poll(0) == 0 && ui_selftest_poll_held == 0;

    (void)home_mic_set(HOME_MIC_OFF, 0);
    for (int i = 0; i < HOME_WAVE_COLS; ++i) {
        int st = ui_mic_state_from_poll(1, 255);
        (void)home_mic_set(st, ui_mic_level_from_poll(st, 255));
    }
    ok &= home_wave(14, 126, 0) == 1;
    ok &= home_mic_set(HOME_MIC_OFF, 0) == 1;
    ok &= home_wave(14, 126, 0) == 0;

    /* Hold timeout: 12 s at 32 ms per frame, latched until release. */
    {
        unsigned int frames = 0;
        for (int i = 0; i < (int)UI_MIC_HOLD_FRAMES; ++i) {
            ok &= ui_mic_hold_step(&frames, 1) == 1;
            ok &= frames == (unsigned int)(i + 1);
        }
        ok &= ui_mic_hold_step(&frames, 1) == 0;
        ok &= frames == UI_MIC_HOLD_FRAMES;
        ok &= ui_mic_hold_step(&frames, 1) == 0;
        ok &= frames == UI_MIC_HOLD_FRAMES;
        ok &= ui_mic_hold_step(&frames, 0) == 0;
        ok &= frames == 0;
        ok &= ui_mic_hold_step(&frames, 1) == 1;
        ok &= frames == 1;
        ok &= ui_mic_hold_step(&frames, 0) == 0;
        ok &= frames == 0;
    }

    /* Banner: OFF keeps HOLD TO TALK; LIVE/ERR replace it and refresh. */
    (void)home_mic_set(HOME_MIC_OFF, 0);
    ok &= ui_mic_banner(253, 1230, 77) == 236;
    ok &= ui_mic_banner(302, 1230, 77) == 0;
    (void)home_mic_set(HOME_MIC_LIVE, 128);
    ok &= ui_mic_banner(253, 1230, 236) == 0;
    ok &= ui_mic_banner(302, 1230, 0) == 236;
    ok &= ui_mic_banner(449, 1230, 0) == 236;
    (void)home_mic_set(HOME_MIC_ERR, 0);
    ok &= ui_mic_banner(302, 1230, 0) == 236;
    ok &= ui_mic_banner(449, 1230, 236) == 0;
    ok &= ui_mic_banner(0, 0, 77) == 77;
    ok &= ui_mic_banner(239, 1230, 77) == 77;
    ok &= ui_mic_banner(840, 1230, 77) == 77;
    ok &= ui_mic_banner(302, 1282, 77) == 77;
    (void)home_mic_set(HOME_MIC_OFF, 0);
    return ok;
}

int main(void)
{
    if (!ui_selftest()) {
        fputs("FAIL\n", stderr);
        return 1;
    }
    puts("OK");
    return 0;
}
#endif
