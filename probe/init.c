// SPDX-License-Identifier: Apache-2.0
// First-boot probe. No shell, block access, host input or network.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(ZL1_WDT_EXPIRY) && !defined(ZL1_WATCHDOG)
#error "Expiry requires a watchdog build"
#endif
#ifdef ZL1_WATCHDOG
#include <linux/watchdog.h>
#include <sys/ioctl.h>
#ifdef ZL1_WDT_EXPIRY
#define WDT_TAG "ZL1WDT-EXPIRY"
#define LAST_PING 4
#else
#define WDT_TAG "ZL1WDT-GUARD"
#define LAST_PING 36
#endif
#endif

#define G "/sys/kernel/config/usb_gadget/zl1"

static long elapsed(void)
{
    struct timespec now = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
        _exit(2);
    return now.tv_sec;
}

static int put(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0)
        return -1;
    ssize_t n = write(fd, value, strlen(value));
    int saved = errno;
    close(fd);
    errno = saved;
    return n == (ssize_t)strlen(value) ? 0 : -1;
}

static int bind_gadget(void)
{
    DIR *dir = opendir("/sys/class/udc");
    if (!dir)
        return -1;
    struct dirent *e;
    int rc = -1;
    while ((e = readdir(dir)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        rc = put(G "/UDC", e->d_name);
        break;
    }
    closedir(dir);
    return rc;
}

#ifdef ZL1_WATCHDOG
/* The driver starts the counter before PID 1. Never close the parent's fd. */
static int wdt_takeover(int fd)
{
    struct watchdog_info info = {0};
    int timeout = 0;
    if (fd < 0 || ioctl(fd, WDIOC_GETSUPPORT, &info) < 0 ||
        memcmp(info.identity, "qcom_wdt", sizeof("qcom_wdt")) != 0 ||
        !(info.options & WDIOF_KEEPALIVEPING) ||
        ioctl(fd, WDIOC_GETTIMEOUT, &timeout) < 0 || timeout != 16)
        return 0;
    return ioctl(fd, WDIOC_KEEPALIVE, 0) == 0;
}

static void wdt_wait(int fd, struct timespec start)
{
    /* Only the parent feeds. A delayed wakeup must not extend the deadline. */
    for (int sec = 4; sec <= 40; sec += 4) {
        struct timespec target = start, now;
        target.tv_sec += sec;
        int err;
        do {
            err = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, NULL);
        } while (err == EINTR);
        if (err || clock_gettime(CLOCK_MONOTONIC, &now) < 0)
            break;
        if (fd < 0 || sec > LAST_PING)
            continue;
        if (now.tv_sec > target.tv_sec + 4 ||
            (now.tv_sec == target.tv_sec + 4 && now.tv_nsec >= target.tv_nsec) ||
            ioctl(fd, WDIOC_KEEPALIVE, 0) < 0) {
            put("/dev/kmsg", "<3>" WDT_TAG " missed heartbeat\n");
            fd = -1;
        }
    }
}
#endif

static void probe(const char *wdt_report)
{
    struct utsname u;
    char msg[200];
#ifndef ZL1_WATCHDOG
    if (mount("devtmpfs", "/dev", "devtmpfs", 0, ""))
        _exit(3);
#endif
    if (mount("proc", "/proc", "proc", MS_NOSUID | MS_NOEXEC | MS_NODEV, "") ||
        mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NOEXEC | MS_NODEV, ""))
        _exit(3);
    put("/dev/kmsg", "<5>ZL1-PROBE init reached\n");
#ifdef ZL1_TRACE
    put("/dev/kmsg", "<4>ZL1V4-USR\n");
#endif
    if (mount("configfs", "/sys/kernel/config", "configfs", 0, "") ||
        mkdir(G, 0755) ||
        put(G "/idVendor", "0x1d6b") || put(G "/idProduct", "0x0104") ||
        mkdir(G "/strings/0x409", 0755) ||
        put(G "/strings/0x409/serialnumber", "ZL1PROBE618") ||
        put(G "/strings/0x409/manufacturer", "Capsule OS") ||
        put(G "/strings/0x409/product", "Capsule ZL1 6.18 probe") ||
        mkdir(G "/configs/c.1", 0755) ||
        mkdir(G "/functions/acm.usb0", 0755) ||
        symlink(G "/functions/acm.usb0", G "/configs/c.1/acm.usb0") ||
        uname(&u))
        _exit(4);
    long end = elapsed() + 25;
    while (bind_gadget() != 0) {
        if (elapsed() >= end)
            _exit(5);
        usleep(200000);
    }
    put("/dev/kmsg", "<5>ZL1-PROBE USB bound\n");
#ifdef ZL1_TRACE
    put("/dev/kmsg", "<4>ZL1V4-USB\n");
#endif
    for (;;) {
        snprintf(msg, sizeof(msg), "ZL1-PROBE kernel=%s arch=%s uptime=%ld\n",
                 u.release, u.machine, elapsed());
        put("/dev/ttyGS0", msg);
#ifdef ZL1_UI
        int screen = open("/sys/kernel/capsule_display", O_RDONLY | O_CLOEXEC);
        if (screen >= 0) {
            char info[96] = {0};
            if (read(screen, info, sizeof(info)-1) > 0) {
                snprintf(msg, sizeof(msg), "ZL1LCD %s", info);
                put("/dev/ttyGS0", msg);
            }
            close(screen);
        }
#endif
#ifdef ZL1_ADSP
        char dsp[32] = {0};
        int remote = open("/sys/class/remoteproc/remoteproc0/state", O_RDONLY | O_CLOEXEC);
        int running = -1;
        if (remote >= 0) {
            if (read(remote, dsp, sizeof(dsp)-1) > 0)
                running = !strncmp(dsp,"running",7);
            close(remote);
        }
        int services = 0;
        DIR *apr = opendir("/sys/bus/aprbus/devices");
        if (apr) {
            struct dirent *ent;
            while ((ent = readdir(apr)))
                if (ent->d_name[0] != '.') ++services;
            closedir(apr);
        }
        snprintf(msg, sizeof(msg), "ZL1LCD dspcode=%d apr=%d card=%d capture=%d\n",
                 running+1, services,
                 access("/dev/snd/controlC0",F_OK)==0, access("/dev/snd/pcmC0D0c",F_OK)==0);
        put("/dev/ttyGS0",msg);
#endif
        if (wdt_report)
            put("/dev/ttyGS0", wdt_report);
        sleep(1);
    }
}

int main(void)
{
    if (getpid() != 1)
        return 64;
    const char *report = NULL;
#ifdef ZL1_WATCHDOG
    struct timespec start = {0};
    int fd = -1;
    if (clock_gettime(CLOCK_MONOTONIC, &start) == 0 &&
        mount("devtmpfs", "/dev", "devtmpfs", 0, "") == 0)
        fd = open("/dev/watchdog0", O_WRONLY | O_CLOEXEC);
    int ready = wdt_takeover(fd);
    report = ready ? WDT_TAG " initial=ok timeout=16\n" :
                     WDT_TAG " initial=failed\n";
    put("/dev/kmsg", report);
#endif
    // PID 1 never waits for USB enumeration or child exit.
#ifdef ZL1_UI
#ifndef ZL1_WATCHDOG
#error "ZL1_UI requires the guarded RAM probe"
#endif
    extern void cap_ui(void);
    pid_t ui = fork();
    if (ui == 0) {
        if (fd >= 0)
            close(fd);
        cap_ui();
        _exit(0);
    }
#endif
    pid_t pid = fork();
    if (pid == 0) {
#ifdef ZL1_WATCHDOG
        if (fd >= 0)
            close(fd);
#endif
        probe(report);
        _exit(1);
    }
#ifdef ZL1_WATCHDOG
    wdt_wait(ready ? fd : -1, start);
#else
    struct timespec left = { .tv_sec = 40 };
    while (nanosleep(&left, &left) && errno == EINTR) { }
#endif
#ifdef ZL1_UI
    if (ui > 0) {
        kill(ui, SIGKILL);
        waitpid(ui, NULL, WNOHANG);
    }
#endif
    if (pid > 0) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, WNOHANG);
    }
#ifdef ZL1_FINAL_SPIN
#if !defined(ZL1_WATCHDOG) || defined(ZL1_WDT_EXPIRY)
#error "Final spin is only for the RAM guard probe"
#endif
    /* No writable storage. Keep this single CPU active only at probe exit. */
    int seconds = 2;
    struct timespec deadline, now;
    if (ready && ioctl(fd, WDIOC_SETTIMEOUT, &seconds) == 0 && seconds == 2 &&
        clock_gettime(CLOCK_MONOTONIC, &deadline) == 0) {
        deadline.tv_sec += 3;
        while (clock_gettime(CLOCK_MONOTONIC, &now) == 0 &&
               (now.tv_sec < deadline.tv_sec ||
                (now.tv_sec == deadline.tv_sec && now.tv_nsec < deadline.tv_nsec)))
            __asm__ volatile("" ::: "memory");
    }
#endif
#ifdef ZL1_TRACE
    put("/dev/kmsg", "<4>ZL1V4-REBOOT\n");
#endif
    for (;;) {
        reboot(RB_AUTOBOOT);
        sleep(1);
    }
}
