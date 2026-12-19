// SPDX-License-Identifier: GPL-2.0-only
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
struct file;
typedef long long loff_t;
typedef uint16_t u16;
typedef uint8_t u8;
static unsigned char mem[3240*1920], saved[sizeof mem];
static u8 *ui_fb = mem + 4096;
static bool valid = true;
#define ui_valid() valid
#define __user
#define mutex_lock(x) ((void)0)
#define mutex_unlock(x) ((void)0)
#define atomic_inc(x) ((void)0)
#define wmb() ((void)0)
#define copy_from_user(d,s,n) (memcpy(d,s,n),0)
#define memcpy_toio memcpy
#include "writer.inc"
static ssize_t submit(int fd, const void *p, size_t n)
{
    return ui_write(NULL, p, n, NULL);
}
#define write submit
#include "../probe/interaction/ui.c"
int main(void)
{
    memset(mem, 123, sizeof mem);
    struct tile bad = { .x=1079,.y=1919,.w=2,.h=1 };
    assert(submit(0,&bad,10)==-EINVAL);
    bad.x=0; bad.y=1;
    assert(submit(0,&bad,10)==-EINVAL);
    bad.y=1919; bad.h=2;
    assert(submit(0,&bad,12)==-EINVAL);
    bad.h=1;
    assert(submit(0,&bad,9)==-EINVAL);
    assert(submit(0,&bad,sizeof bad+1)==-EINVAL);
    valid=false;
    assert(submit(0,&bad,10)==-ENODEV);
    valid=true;
    for(int y=2;y<1920;y+=15) assert(!paint(0,0,y,1080,15,-1,1));
    for(int i=0;i<6480;i++) assert(mem[i]==123);
    memcpy(saved,mem,sizeof mem);
    int xs[]={0,1,61,540,1078,1079}, ys[]={0,1,2,838,1240,1918,1919};
    for(int i=0;i<6;i++) for(int j=0;j<7;j++) {
        int p=xs[i]|(ys[j]<<16);
        assert(!cursor(0,p,p,1));
        assert(memcmp(saved,mem,sizeof mem));
        assert(!cursor(0,p,-1,1));
        assert(!memcmp(saved,mem,sizeof mem));
    }
#ifdef CAP_HOME_UI
    int p = 540 | (980 << 16);
    int out = 10 | (50 << 16);
    gesture(-1,out,0);
    gesture(out,p,3);
    assert(!desk.held);
    gesture(-1,p,3);
    assert(desk.held && desk.phase);
    int first=desk.phase;
    gesture(p,p,6);
    assert(desk.phase != first);
    assert(!region(0,156,800,768,360,p,1));
    assert(memcmp(mem,saved,sizeof mem));
    gesture(p,out,7);
    assert(!desk.held && !desk.phase);
    gesture(-1,p,8);
    gesture(p,-1,9);
    assert(!desk.held && !desk.phase);
    assert(!region(0,156,800,768,360,-1,1));
    assert(!memcmp(mem,saved,sizeof mem));
    assert(!paint(0,468,1633,145,25,-1,2));
    assert(memcmp(mem,saved,sizeof mem));
    assert(!paint(0,468,1633,145,25,-1,1));
    assert(!memcmp(mem,saved,sizeof mem));
    puts("PASS home gestures and key indicators");
#endif
    puts("PASS userspace to RGB888, bounds, pipe guard, 42 cursor restores");
}
