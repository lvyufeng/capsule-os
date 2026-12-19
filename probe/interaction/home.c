// SPDX-License-Identifier: Apache-2.0
#include <stdlib.h>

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

static int home_wave(int x, int y, unsigned phase)
{
    static const int heights[] = {8,13,26,46,54,34,16,9,6,13,31,48,35,22,12,5};
    if (x<0 || x>=300 || y<0 || y>=144) return 0;
    int col=(x+3)/34;
    int dx=x-(14+34*col);
    int dy=abs(y-72)-heights[(col+phase)&15];
    if (dy<0) dy=0;
    return dx*dx+dy*dy<=81;
}
