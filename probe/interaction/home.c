// SPDX-License-Identifier: Apache-2.0
#include <stdlib.h>
#ifdef CAP_LIVE_MIC
#include <string.h>
#endif

static int home_digit(int x, int y, int n)
{
    static const int masks[] = {63,6,91,79,102,109,125,7,127,111};
    if (x<0 || y<0 || x>=72 || y>=132 || n < -1 || n>9) return 0;
    int mask = n<0 ? 64 : masks[n];
    int ax = abs(x-36), ay = abs(y-66);
    if (ax<=23 && ((y<=11 && (mask&1)) || (y>=120 && (mask&8)) ||
                   (ay<=5 && (mask&64)))) return 1;
    if (ax>=25 && ay>=8 && ay<=52)
        return !!(mask & (x>36 ? (y<66 ? 2 : 4) : (y<66 ? 32 : 16)));
    return 0;
}

#ifdef CAP_LIVE_MIC
/* Live microphone waveform and status line. */
#define HOME_MIC_OFF 0
#define HOME_MIC_LIVE 1
#define HOME_MIC_ERR 2

#define HOME_WAVE_COLS 9
#define HOME_WAVE_PEAK 54

#define HOME_MIC_X 300
#define HOME_MIC_Y 1340
#define HOME_MIC_SCALE 5
#define HOME_MIC_LEFT 288
#define HOME_MIC_TOP 1338
#define HOME_MIC_RIGHT 800
#define HOME_MIC_BOTTOM 1378

static int home_mic_state = HOME_MIC_OFF;
static unsigned char home_mic_hist[HOME_WAVE_COLS];

struct home_glyph {
    char c;
    unsigned char rows[7];
};

static const struct home_glyph home_mic_font[] = {
    {'C', {15,16,16,16,16,16,15}},
    {'E', {31,16,16,30,16,16,31}},
    {'F', {31,16,16,30,16,16,16}},
    {'I', {31,4,4,4,4,4,31}},
    {'L', {16,16,16,16,16,16,31}},
    {'M', {17,27,21,21,17,17,17}},
    {'O', {14,17,17,17,17,17,14}},
    {'R', {30,17,17,30,20,18,17}},
    {'V', {17,17,17,17,17,10,4}},
};

static int home_mic_text(int x, int y, const char *text, int scale)
{
    if (x < 0 || y < 0 || scale <= 0 || y >= 7*scale) return 0;
    int col = x/scale;
    size_t n = (size_t)(col/7);
    if (col%7 >= 5 || n >= strlen(text)) return 0;
    for (size_t i = 0; i < sizeof(home_mic_font)/sizeof(home_mic_font[0]); ++i)
        if (home_mic_font[i].c == text[n])
            return !!(home_mic_font[i].rows[y/scale] & (16 >> (col%7)));
    return 0;
}

static const char *home_mic_label(void)
{
    if (home_mic_state == HOME_MIC_LIVE) return "MIC LIVE";
    if (home_mic_state == HOME_MIC_ERR) return "MIC ERROR";
    return "MIC OFF";
}

/* Update the live state; returns non-zero when pixels need repainting. */
static int home_mic_set(int state, int level)
{
    if (state != HOME_MIC_LIVE && state != HOME_MIC_ERR)
        state = HOME_MIC_OFF;
    if (level < 0) level = 0;
    if (level > 255) level = 255;
    int changed = state != home_mic_state;
    if (state == HOME_MIC_LIVE) {
        for (int i = 0; i < HOME_WAVE_COLS-1; ++i) {
            if (home_mic_hist[i] != home_mic_hist[i+1]) changed = 1;
            home_mic_hist[i] = home_mic_hist[i+1];
        }
        if (home_mic_hist[HOME_WAVE_COLS-1] != (unsigned char)level)
            changed = 1;
        home_mic_hist[HOME_WAVE_COLS-1] = (unsigned char)level;
    } else {
        for (int i = 0; i < HOME_WAVE_COLS; ++i) {
            if (home_mic_hist[i] != 0) changed = 1;
            home_mic_hist[i] = 0;
        }
    }
    home_mic_state = state;
    return changed;
}

/* Overlay replacing the prototype status line; -1 means not handled. */
static int home_live_pixel(int x, int y)
{
    if (x < HOME_MIC_LEFT || x >= HOME_MIC_RIGHT ||
        y < HOME_MIC_TOP || y >= HOME_MIC_BOTTOM)
        return -1;
    if (home_mic_text(x-HOME_MIC_X, y-HOME_MIC_Y,
                      home_mic_label(), HOME_MIC_SCALE))
        return home_mic_state == HOME_MIC_LIVE ? 240 :
               home_mic_state == HOME_MIC_ERR ? 190 : 140;
    return 0;
}
#endif

static int home_wave(int x, int y, unsigned phase)
{
    if (x<0 || x>=300 || y<0 || y>=144) return 0;
#ifdef CAP_LIVE_MIC
    (void)phase;
    if (home_mic_state != HOME_MIC_LIVE) return 0;
    int col = (x+3)/34;
    if (col >= HOME_WAVE_COLS) return 0;
    int dx = x-(14+34*col);
    int h = ((int)home_mic_hist[col]*HOME_WAVE_PEAK + 127)/255;
    int dy = abs(y-72)-h;
    if (dy<0) dy=0;
    return dx*dx+dy*dy<=81;
#else
    static const int heights[] = {8,13,26,46,54,34,16,9,6,13,31,48,35,22,12,5};
    int col=(x+3)/34;
    int dx=x-(14+34*col);
    int dy=abs(y-72)-heights[(col+phase)&15];
    if (dy<0) dy=0;
    return dx*dx+dy*dy<=81;
#endif
}

#ifndef CAP_EMBED
#include <stdio.h>

static int home_test_digits(void)
{
    int ok = 1;
    ok &= home_digit(36, 0, 8) == 1;
    ok &= home_digit(36, 0, 1) == 0;
    ok &= home_digit(36, 66, -1) == 1;
    ok &= home_digit(36, 66, 0) == 0;
    ok &= home_digit(-1, 0, 8) == 0;
    ok &= home_digit(72, 0, 8) == 0;
    ok &= home_digit(0, 132, 8) == 0;
    ok &= home_digit(36, 66, 10) == 0;
    return ok;
}

#ifndef CAP_LIVE_MIC
static int home_test_default_wave(void)
{
    int ok = 1;
    ok &= home_wave(14, 80, 0) == 1;
    ok &= home_wave(14, 90, 0) == 0;
    ok &= home_wave(14, 64, 0) == 1;
    ok &= home_wave(-1, 72, 0) == 0;
    ok &= home_wave(300, 72, 0) == 0;
    ok &= home_wave(0, -1, 0) == 0;
    ok &= home_wave(0, 144, 0) == 0;
    ok &= home_wave(14, 98, 2) == 1;
    ok &= home_wave(14, 98, 0) == 0;
    return ok;
}
#endif

#ifdef CAP_LIVE_MIC
static int home_test_wave_count(void)
{
    int count = 0;
    for (int y = 0; y < 144; ++y)
        for (int x = 0; x < 300; ++x)
            count += home_wave(x, y, 0) != 0;
    return count;
}

static unsigned home_test_status_hash(void)
{
    unsigned hash = 2166136261u;
    for (int y = HOME_MIC_TOP; y < HOME_MIC_BOTTOM; ++y)
        for (int x = HOME_MIC_LEFT; x < HOME_MIC_RIGHT; ++x) {
            int v = home_live_pixel(x, y);
            hash = (hash ^ (unsigned)(v + 1)) * 16777619u;
        }
    return hash;
}

static int home_test_live(void)
{
    int ok = 1;
    unsigned off_hash, live_hash, err_hash;

    off_hash = home_test_status_hash();
    ok &= home_mic_set(HOME_MIC_OFF, 0) == 0;
    ok &= home_test_wave_count() == 0;
    ok &= home_live_pixel(0, 0) == -1;
    ok &= home_live_pixel(287, 1340) == -1;
    ok &= home_live_pixel(800, 1340) == -1;
    ok &= home_live_pixel(300, 1337) == -1;
    ok &= home_live_pixel(300, 1378) == -1;

    /* Live silence is real zero level, never a simulated animation. */
    ok &= home_mic_set(HOME_MIC_LIVE, 0) == 1;
    ok &= home_wave(14, 72, 0) == 1;
    ok &= home_wave(14, 82, 0) == 0;
    ok &= home_wave(14, 72, 123) == 1;
    live_hash = home_test_status_hash();
    ok &= live_hash != off_hash;

    /* The polled level, not the phase, controls the waveform height. */
    for (int i = 0; i < HOME_WAVE_COLS; ++i)
        (void)home_mic_set(HOME_MIC_LIVE, 255);
    ok &= home_wave(14, 126, 0) == 1;
    ok &= home_wave(14, 126, 99) == 1;
    ok &= home_wave(14, 136, 0) == 0;
    ok &= home_mic_set(HOME_MIC_LIVE, 255) == 0;
    (void)home_mic_set(HOME_MIC_LIVE, 999);
    ok &= home_wave(14, 126, 0) == 1;

    /* Error state clears the waveform and changes the status marker. */
    ok &= home_mic_set(HOME_MIC_ERR, 0) == 1;
    ok &= home_test_wave_count() == 0;
    err_hash = home_test_status_hash();
    ok &= err_hash != live_hash && err_hash != off_hash;

    /* Invalid state collapses to off; release clears history. */
    ok &= home_mic_set(99, 255) == 1;
    ok &= home_test_wave_count() == 0;
    ok &= home_test_status_hash() == off_hash;
    ok &= home_mic_set(HOME_MIC_LIVE, 255) == 1;
    for (int i = 0; i < HOME_WAVE_COLS; ++i)
        (void)home_mic_set(HOME_MIC_LIVE, 255);
    ok &= home_wave(14, 126, 0) == 1;
    ok &= home_mic_set(HOME_MIC_OFF, 0) == 1;
    ok &= home_wave(14, 72, 0) == 0;
    /* Legacy simulated phase must never appear in a live build. */
    ok &= home_wave(14, 80, 0) == 0;
    ok &= home_wave(14, 64, 0) == 0;
    ok &= home_wave(14, 98, 2) == 0;
    ok &= home_wave(-1, 72, 0) == 0;
    ok &= home_wave(300, 72, 0) == 0;
    ok &= home_wave(0, -1, 0) == 0;
    ok &= home_wave(0, 144, 0) == 0;
    return ok;
}
#endif

int main(void)
{
    int ok;
#ifdef CAP_LIVE_MIC
    ok = home_test_live();
    ok &= home_test_digits();
#else
    ok = home_test_digits();
    ok &= home_test_default_wave();
#endif
    if (!ok) {
        puts("FAIL");
        return 1;
    }
    puts("OK");
    return 0;
}
#endif