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
#if defined(ZL1_ADSP_SELFTEST) && !defined(ZL1_ADSP)
#error "ADSP selftest requires ZL1_ADSP"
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

#ifdef ZL1_ADSP
#define LCD_PREFIX "ZL1LCD "
#define LCD_PAYLOAD_MAX 124
#define LCD_LINE_SIZE (sizeof(LCD_PREFIX) - 1 + LCD_PAYLOAD_MAX + 1)
#define LCD_METRICS_FMT \
    "slim=%u bound=%u wcd=%u codec=%u sound=%u snd=%u aprbound=%u\n"
#define LCD_PATH_SIZE 512

_Static_assert(sizeof("slim=4294967295 bound=4294967295 wcd=4294967295 "
                       "codec=4294967295 sound=4294967295 snd=4294967295 "
                       "aprbound=4294967295\n") - 1 <= LCD_PAYLOAD_MAX,
               "ZL1LCD telemetry exceeds 124 payload bytes");
#endif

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

#ifdef ZL1_ADSP
static int lcd_name_has(const char *name, const char *needle)
{
    return name != NULL && needle != NULL && *needle != '\0' &&
           strstr(name, needle) != NULL;
}

static int lcd_match(const char *device, const char *driver, const char *needle)
{
    return lcd_name_has(device, needle) || lcd_name_has(driver, needle);
}

static int lcd_make_path(char *dst, size_t size, const char *base,
                         const char *name, const char *suffix)
{
    size_t b = strlen(base), n = strlen(name), s = strlen(suffix), used;

    if (size == 0 || b >= size - 1)
        return 0;
    used = b + 1;
    if (n > size - used - 1)
        return 0;
    used += n;
    if (s > size - used - 1)
        return 0;
    memcpy(dst, base, b);
    dst[b] = '/';
    memcpy(dst + b + 1, name, n);
    memcpy(dst + b + 1 + n, suffix, s + 1);
    return 1;
}

static int lcd_has_driver(const char *base, const char *name)
{
    char path[LCD_PATH_SIZE];
    struct stat st;

    return lcd_make_path(path, sizeof(path), base, name, "/driver") &&
           lstat(path, &st) == 0;
}

static int lcd_bound_matches(const char *base, const char *name,
                             const char *needle)
{
    char path[LCD_PATH_SIZE], link[LCD_PATH_SIZE];
    struct stat st;
    const char *driver;
    ssize_t len;

    if (!lcd_make_path(path, sizeof(path), base, name, "/driver") ||
        lstat(path, &st) < 0)
        return 0;
    if (lcd_name_has(name, needle))
        return 1;
    len = readlink(path, link, sizeof(link) - 1);
    if (len <= 0 || (size_t)len >= sizeof(link))
        return 0;
    link[(size_t)len] = '\0';
    driver = strrchr(link, '/');
    driver = driver != NULL ? driver + 1 : link;
    return lcd_match(name, driver, needle);
}

static void lcd_count_dir(const char *base, const char *needle,
                          unsigned *total, unsigned *bound)
{
    unsigned seen = 0, driven = 0;
    DIR *dir = opendir(base);

    if (dir != NULL) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (ent->d_name[0] == '.')
                continue;
            ++seen;
            if (needle == NULL ? lcd_has_driver(base, ent->d_name) :
                lcd_bound_matches(base, ent->d_name, needle))
                ++driven;
        }
        closedir(dir);
    }
    if (total != NULL)
        *total = seen;
    if (bound != NULL)
        *bound = driven;
}

static unsigned lcd_count_live_dirs(const char *base)
{
    unsigned count = 0;
    DIR *dir = opendir(base);

    if (dir == NULL)
        return 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        char path[LCD_PATH_SIZE];
        struct stat st;
        if (ent->d_name[0] == '.')
            continue;
        if (lcd_make_path(path, sizeof(path), base, ent->d_name, "") &&
            stat(path, &st) == 0 && S_ISDIR(st.st_mode))
            ++count;
    }
    closedir(dir);
    return count;
}

static int lcd_selftest(void)
{
    char line[LCD_LINE_SIZE], path[9];
    const size_t prefix = sizeof(LCD_PREFIX) - 1;
    int n = snprintf(line, sizeof(line), LCD_PREFIX LCD_METRICS_FMT,
                     1u, 2u, 3u, 4u, 5u, 6u, 7u);

    if (n <= 0 || (size_t)n >= sizeof(line) ||
        strcmp(line, "ZL1LCD slim=1 bound=2 wcd=3 codec=4 sound=5 "
                     "snd=6 aprbound=7\n") != 0)
        return -1;
    n = snprintf(line, sizeof(line), LCD_PREFIX LCD_METRICS_FMT,
                 (unsigned)-1, (unsigned)-1, (unsigned)-1, (unsigned)-1,
                 (unsigned)-1, (unsigned)-1, (unsigned)-1);
    if (n <= 0 || (size_t)n >= sizeof(line) ||
        strncmp(line, LCD_PREFIX, prefix) != 0 ||
        (size_t)n - prefix > LCD_PAYLOAD_MAX || line[(size_t)n - 1] != '\n')
        return -1;
    for (size_t i = prefix; i < (size_t)n - 1; ++i) {
        char c = line[i];
        if ((c < 'a' || c > 'z') && (c < '0' || c > '9') &&
            c != '=' && c != ' ')
            return -1;
    }
    if (!lcd_match("wcd9335-codec", NULL, "wcd9335") ||
        !lcd_match("slim-0", "wcd9335-codec", "wcd9335") ||
        !lcd_match("sound", "snd-soc", "sound") ||
        lcd_match("slim-0", "wcd9335-codec", "sound") ||
        !lcd_name_has("aprbus", "apr") || lcd_name_has(NULL, "sound") ||
        lcd_name_has("sound", NULL))
        return -1;
    if (lcd_make_path(path, sizeof(path), "/sys", "abc", "/driver") ||
        !lcd_make_path(path, sizeof(path), "/sys", "a", "/d"))
        return -1;
    return 0;
}

/* Only predefined categories leave the device, never log text. */
static void audio_errors(void)
{
    static const char *const tags[] = {
        "version is v2.0", "version not supported", "version detection fail",
        "logical address", "register IRQ chip", "Interface device",
        "register map", "cpu dai name", "codec dai not found", "No dais",
        "deferred probe", "failed to instantiate", "Failed to add route",
        "failed to probe", "not registered", "not found", "error",
        "timeout", "timed out", "invalid", "failed", "missing", "IRQ",
        "supply", "routing", "DAPM", "widget", "parse", "conflict"
    };
    static const char *const groups[] = {
        "wcd9335", "0217:", "q6asm", "q6afe", "ASoC", "apq8096", "sound", "slim", "q6adm"
    };
    static unsigned masks[sizeof(groups)/sizeof(*groups)];
    static int fd = -1;
    static char buf[8193];
    if (fd < 0)
        fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    for (int i = 0; fd >= 0 && i < 512; ++i) {
        ssize_t len = read(fd, buf, sizeof(buf)-1);
        if (len < 0 && errno == EPIPE) continue;
        if (len <= 0) break;
        buf[len] = 0;
        char *msg = strchr(buf, ';');
#ifdef CAP_LIVE_MIC
        if (msg && strtoul(buf, NULL, 10) <= 7 && !strncmp(msg + 1, "zl1", 3)) {
            unsigned n, err, zero, partial, off, bad, status;
            char line[160];
            if (sscanf(msg + 1, "zl1asm n=%u err=%u zero=%u short=%u off=%u bad=%u status=%u",
                       &n, &err, &zero, &partial, &off, &bad, &status) == 7 &&
                n <= 4096 && err <= n && zero <= n && partial <= n && off <= n && bad <= n) {
                snprintf(line, sizeof(line),
                         "ZL1LCD asmcount=%u err=%u zero=%u short=%u off=%u bad=%u status=%u\n",
                         n, err, zero, partial, off, bad, status);
                put("/dev/ttyGS0", line);
                continue;
            }
            if (sscanf(msg + 1, "zl1dma checked=%u signal=%u", &n, &status) == 2 &&
                n <= 4096 && status <= n) {
                snprintf(line, sizeof(line), "ZL1LCD dma=%u signal=%u\n", n, status);
                put("/dev/ttyGS0", line);
                continue;
            }
        }
        if (msg && !strncmp(msg + 1, "zl1path ", 8) && strtoul(buf, NULL, 10) <= 7) {
            unsigned stage;
            int rc;
            if (sscanf(msg + 1, "zl1path stage=%u rc=%d", &stage, &rc) == 2 &&
                stage <= 7 && rc <= 0 && rc >= -4095) {
                char status[64];
                snprintf(status, sizeof(status), "ZL1LCD path=%u errno=%d\n", stage, -rc);
                put("/dev/ttyGS0", status);
            }
            continue;
        }
        if (msg && !strncmp(msg + 1, "capmic ", 7)) {
            unsigned stage, periods, low, high;
            if (sscanf(msg + 1, "capmic stage=%u periods=%u low=%u high=%u",
                       &stage, &periods, &low, &high) == 4 &&
                stage < 256 && periods <= 4096 && low <= 255 && high <= 255) {
                char stats[100];
                snprintf(stats, sizeof(stats),
                         "ZL1LCD mic=%u periods=%u low=%u high=%u\n",
                         stage, periods, low, high);
                put("/dev/ttyGS0", stats);
            }
            continue;
        }
#endif
        if (!msg || strtoul(buf, NULL, 10) > 7) continue;
        for (unsigned g = 0; g < sizeof(groups)/sizeof(*groups); ++g) {
            if (!strcasestr(msg, groups[g])) continue;
            masks[g] |= 1u;
            for (unsigned j = 0; j < sizeof(tags)/sizeof(*tags); ++j)
                if (strcasestr(msg, tags[j])) masks[g] |= 2u << j;
        }
    }
    char line[160];
    snprintf(line, sizeof(line), "ZL1LCD kmsg=%d w=%u id=%u asm=%u afe=%u soc=%u apq=%u snd=%u sl=%u adm=%u\n",
             fd >= 0, masks[0], masks[1], masks[2], masks[3], masks[4],
             masks[5], masks[6], masks[7], masks[8]);
    put("/dev/ttyGS0", line);
}

/* Read-only sysfs checks; no audio node is ever opened. */
static void lcd_report(void)
{
    char line[LCD_LINE_SIZE];
    unsigned slim = 0, bound = 0, wcd = 0, codec = 0, sound = 0;
    unsigned snd, aprbound;
    int n;

    lcd_count_dir("/sys/bus/slimbus/devices", NULL, &slim, &bound);
    lcd_count_dir("/sys/bus/slimbus/devices", "wcd9335", NULL, &wcd);
    lcd_count_dir("/sys/bus/platform/devices", "wcd9335", NULL, &codec);
    lcd_count_dir("/sys/bus/platform/devices", "sound", NULL, &sound);
    lcd_count_dir("/sys/bus/aprbus/devices", NULL, NULL, &aprbound);
    snd = lcd_count_live_dirs("/sys/class/sound");
    n = snprintf(line, sizeof(line), LCD_PREFIX LCD_METRICS_FMT,
                 slim, bound, wcd, codec, sound, snd, aprbound);
    if (n > 0 && (size_t)n < sizeof(line))
        put("/dev/ttyGS0", line);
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
#ifdef ZL1_ADSP
    if (lcd_selftest() != 0)
        put("/dev/kmsg", "<3>ZL1-ADSP selftest failed\n");
#endif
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
        lcd_report();
        audio_errors();
#endif
        if (wdt_report)
            put("/dev/ttyGS0", wdt_report);
        sleep(1);
    }
}

int main(void)
{
#ifdef ZL1_ADSP_SELFTEST
    return lcd_selftest() == 0 ? 0 : 1;
#endif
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
