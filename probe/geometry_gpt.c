/* SPDX-License-Identifier: Apache-2.0
 * ARM64 little-endian RAM probe. Only standard, adjacent GPT arrays.
 */
#include <stdint.h>
#include <linux/fs.h>
#include <sys/ioctl.h>

static uint32_t get32(const unsigned char *p) {
    uint32_t x;
    memcpy(&x, p, 4);
    return x;
}
static uint64_t get64(const unsigned char *p) {
    uint64_t x;
    memcpy(&x, p, 8);
    return x;
}
static uint32_t crc_gpt(const unsigned char *p, size_t n) {
    uint32_t c = ~0U;
    while (n--) {
        c ^= *p++;
        for (int i=0; i<8; i++)
            c = (c >> 1) ^ (0xedb88320U & -(c & 1U));
    }
    return ~c;
}

static int check_gpt(int fd, unsigned b, uint64_t bytes) {
    static unsigned char h[2][4096] __attribute__((aligned(4096)));
    static unsigned char a[2][16384] __attribute__((aligned(4096)));
    if ((b != 512 && b != 4096) || bytes%b || bytes/b < 100 ||
        bytes > (1ULL<<40)) return -1;
    uint64_t last = bytes/b-1;
    for (int i=0; i<2; i++) {
        unsigned char *p=h[i];
        uint64_t at = i ? last : 1;
        if (pread(fd,p,b,at*b) != (ssize_t)b) return -2;
        if (memcmp(p,"EFI PART",8)) return -3;
        uint32_t crc=get32(p+16);
        memset(p+16,0,4);
        if (get32(p+8)!=65536 || get32(p+12)!=92 || crc_gpt(p,92)!=crc ||
            get32(p+20) || get64(p+24)!=at || get64(p+32)!=(i?1:last)) return -4;
        unsigned n=get32(p+80);
        if (!n || n>128 || get32(p+84)!=128) return -5;
        size_t count=(n*128+b-1)/b;
        uint64_t pos=get64(p+72);
        /* A small entry count may still reserve the full 16 KiB GPT area. */
        if (!i && pos!=2) return -6;
        if (i && (pos<last-16384/b || pos>last-count ||
                  pos<=get64(p+48))) return -12;
        if (get64(p+40)<2+count || get64(p+48)>=last-count ||
            get64(p+48)<get64(p+40)) return -13;
        if (pread(fd,a[i],count*b,pos*b)!=(ssize_t)(count*b) ||
            crc_gpt(a[i],n*128)!=get32(p+88)) return -7;
    }
    unsigned n=get32(h[0]+80);
    if (memcmp(h[0]+40,h[1]+40,32) || memcmp(h[0]+80,h[1]+80,12) ||
        memcmp(a[0],a[1],n*128)) return -8;
    int used=0;
    const unsigned char zero[16]={0};
    for (unsigned i=0;i<n;i++) {
        unsigned char *p=a[0]+128*i;
        if (!memcmp(p,zero,16)) continue;
        uint64_t lo=get64(p+32), hi=get64(p+40);
        if (lo>hi || lo<get64(h[0]+40) || hi>get64(h[0]+48)) return -9;
        for (unsigned j=0;j<i;j++) {
            unsigned char *q=a[0]+128*j;
            if (memcmp(q,zero,16) && hi>=get64(q+32) && lo<=get64(q+40)) return -10;
        }
        used++;
    }
    return used;
}

#ifndef GPT_FIXTURE
static void report_gpt(void) {
    static char line[128];
    if (!*line) {
        for (char letter='a';letter<='h';letter++) {
            char path[]="/dev/sda";
            path[7]=letter;
            int fd=open(path,O_RDONLY|O_DIRECT|O_CLOEXEC);
            if (fd<0) continue;
            int ro=0, b=0;
            uint64_t bytes=0;
            if (!ioctl(fd,BLKGETSIZE64,&bytes) && bytes>=(16ULL<<30) &&
                bytes<=(32ULL<<30) && !ioctl(fd,BLKSSZGET,&b)) {
                int n=(!ioctl(fd,BLKROGET,&ro) && ro==1) ? check_gpt(fd,b,bytes) : -11;
                snprintf(line,sizeof(line),"ZL1GPT ro=%d block=%d bytes=%llu result=%d\n",
                         ro,b,(unsigned long long)bytes,n);
            }
            close(fd);
            if (*line) break;
        }
    }
    put("/dev/ttyGS0",*line ? line : "ZL1GPT pending\n");
}
#endif
