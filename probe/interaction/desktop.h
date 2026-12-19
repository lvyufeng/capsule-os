// SPDX-License-Identifier: Apache-2.0
#define CAP_EMBED
#include "status.c"
#include "home.c"

struct desktop {
    int minutes, battery, uptime, phase, held;
};
static struct desktop desk;

static int label(int x, int y, const char *text, int scale)
{
    static const unsigned char font[26][7] = {
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},
        {15,16,16,16,16,16,15},{30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {15,16,16,23,17,17,15},{17,17,17,31,17,17,17},
        {31,4,4,4,4,4,31},{7,2,2,2,18,18,12},
        {17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17},{17,25,25,21,19,19,17},
        {14,17,17,17,17,17,14},{30,17,17,30,16,16,16},
        {14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},
        {17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
    };
    if (x < 0 || y < 0 || y >= 7*scale) return 0;
    int col = x/scale, n = col/7;
    if (col%7 >= 5 || (size_t)n >= strlen(text)) return 0;
    int c = text[n]-'A';
    return c >= 0 && c < 26 && (font[c][y/scale] & (16 >> (col%7)));
}

static int pill(int x, int y)
{
    int dx = abs(x-540)-205, dy = y-980;
    if (dx < 0) dx = 0;
    return dx*dx+dy*dy <= 178*178;
}

static void gesture(int old, int point, int frame)
{
    if (point < 0 || !pill(point & 65535, point >> 16))
        desk.held = 0;
    else if (old < 0)
        desk.held = 1;
    desk.phase = desk.held ? 1 + (frame/3)%16 : 0;
}

static int home_pixel(int x, int y, int dot)
{
    if (y < 180) {
        if (label(x-80,y-90,"CAPSULE OS",5)) return 235;
        int a=x-906,b=y-89;
        if (a>=84 && a<91 && b>=11 && b<27) return 180;
        if (a>=0 && a<84 && b>=0 && b<38) {
            if (a<3 || b<3 || a>=81 || b>=35) return 185;
            if (desk.battery < 0) return b>=17 && b<21 && a>=29 && a<55 ? 230 : 0;
            if (a>=7 && a<7+70*desk.battery/100 && b>=7 && b<31) return 242;
        }
        return 0;
    }
    if (y>=320 && y<600) {
        if (label(x-460,y-335,desk.uptime ? "UPTIME" : "BEIJING",4)) return 152;
        int v = desk.minutes;
        int digits[] = {v/600, v/60%10, v%60/10, v%10};
        int xx=x-540, yy=y-466;
        if (xx*xx + (abs(yy)-28)*(abs(yy)-28) < 64) return 238;
        for (int k=0;k<4;k++)
            if (home_digit(x-288-k*117-(k>=2?81:0),y-400,digits[k])) return 248;
    }
    if (pill(x,y)) {
        if (home_wave(x-390,y-908,desk.phase)) return desk.held ? 250 : 8;
        return desk.held ? 62 : 246;
    }
    if (label(x-(desk.held ? 302 : 253),y-1230,desk.held ? "VOICE DEMO" : "HOLD TO TALK",7)) return 236;
    if (label(x-300,y-1340,"DEMO   MIC OFF",5)) return 140;
    if (y>=1630 && y<1660) return capsule_pulse(x,y-405,dot);
    if (y>=1820 && y<1828 && x>=414 && x<666) return 120;
    return 0;
}
