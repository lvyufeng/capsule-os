/* SPDX-License-Identifier: GPL-2.0-only */
/* Generate cap_rect.inc in the build directory from the production function. */
#include <string.h>
#include <assert.h>
#include <stdio.h>
#define __KERNEL__
#define __iomem
#define min(a,b) ((a)<(b)?(a):(b))
#define max(a,b) ((a)>(b)?(a):(b))
#define memcpy_toio memcpy
typedef unsigned char u8;
#include "../probe/splash.c"
#include "../probe/pulse.c"
#include "cap_rect.inc"
static u8 mem[1920*3240], orig[1920*3240];
int main(void) {
 memset(mem,123,sizeof mem);
 for(int y=2;y<1920;y++)for(int x=0;x<1080;x++)memset(mem+y*3240+x*3,capsule_luma(x,y),3);
 cap_rect(mem+4096,540,1240,72,12,-1,1);
 memcpy(orig,mem,sizeof mem);
 int xs[]={0,1,61,540,1078,1079},ys[]={0,1,2,838,1240,1918,1919};
 for(int i=0;i<6;i++)for(int j=0;j<7;j++){
 int x=xs[i],y=ys[j];
 cap_rect(mem+4096,x,y,62,62,x|(y<<16),1);
 assert(!memcmp(mem,orig,6480));assert(memcmp(mem,orig,sizeof mem));
 cap_rect(mem+4096,x,y,62,62,-1,1);
 assert(!memcmp(mem,orig,sizeof mem));
 }
 puts("42 cursor / restore checks OK");
}
