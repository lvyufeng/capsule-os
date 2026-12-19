/* SPDX-License-Identifier: Apache-2.0 */
/* Exercise the real PID 1 control flow without sleeping or touching devices. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/watchdog.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum fault { OK, NO_MOUNT, NO_DEVICE, WRONG_ID, WRONG_TIMEOUT, NO_PING,
             FAILED_PING, FAILED_FORK, LATE_WAKE, INTERRUPTED };
static enum fault fault;
static int now, pings, killed, waited, interrupted, takeover;
static jmp_buf done;

static int fake_open(const char *path, int flags)
{
    if (!strcmp(path, "/dev/kmsg"))
        return 7;
    assert(!strcmp(path, "/dev/watchdog0") && (flags & O_CLOEXEC));
    return fault == NO_DEVICE ? -1 : 0; /* fd 0 is possible without a console */
}

static int fake_ioctl(int fd, unsigned long op, void *value)
{
    assert(fd == 0);
    if (op == WDIOC_GETSUPPORT) {
        struct watchdog_info *info = value;
        strcpy((char *)info->identity, fault == WRONG_ID ? "qcom_wdt2" : "qcom_wdt");
        info->options = fault == NO_PING ? 0 : WDIOF_KEEPALIVEPING;
    } else if (op == WDIOC_GETTIMEOUT) {
        *(int *)value = fault == WRONG_TIMEOUT ? 30 : 16;
    } else {
        assert(op == WDIOC_KEEPALIVE && now == 4 * pings);
        pings++;
        if (fault == FAILED_PING && now == 4)
            return -1;
    }
    return 0;
}

static int fake_now(clockid_t clock, struct timespec *t)
{
    assert(clock == CLOCK_MONOTONIC);
    *t = (struct timespec){ .tv_sec = now };
    return 0;
}

static int fake_sleep(clockid_t clock, int flags, const struct timespec *d,
                      struct timespec *remaining)
{
    assert(clock == CLOCK_MONOTONIC && flags == TIMER_ABSTIME && !remaining);
    if (fault == INTERRUPTED && !interrupted++)
        return EINTR;
    if (d->tv_sec > now)
        now = d->tv_sec;
    if (fault == LATE_WAKE && now == 4)
        now = 11;
    return 0;
}

static ssize_t fake_write(int fd, const void *data, size_t size)
{
    assert(fd == 7);
    if (memmem(data, size, "initial=ok", 10))
        takeover++;
    return size;
}

static int fake_reboot(int how)
{
    assert(how == RB_AUTOBOOT && now == 40);
    longjmp(done, 1);
}

#define main probe_main
#define getpid() 1
#define mount(...) (fault == NO_MOUNT ? -1 : 0)
#define open(path, flags) fake_open(path, flags)
#define close(fd) do { assert((fd) == 7); } while (0)
#define write(fd, buf, len) fake_write(fd, buf, len)
#define ioctl(fd, op, val) fake_ioctl(fd, op, val)
#define clock_gettime fake_now
#define clock_nanosleep fake_sleep
#define fork() (fault == FAILED_FORK ? -1 : 23)
#define kill(pid, sig) do { assert((pid) == 23 && (sig) == SIGKILL); killed++; } while (0)
#define waitpid(pid, status, opts) do { assert((pid) == 23 && (opts) == WNOHANG); waited++; } while (0)
#define reboot fake_reboot
#include "../probe/init.c"
#undef main

static void run(enum fault scenario, int expected, int ready)
{
    fault = scenario;
    now = pings = killed = waited = interrupted = takeover = 0;
    if (setjmp(done) == 0) {
        probe_main();
        assert(0);
    }
    assert(killed == (fault != FAILED_FORK) && waited == killed);
    assert(pings == expected && takeover == ready);
}

int main(void)
{
#ifdef ZL1_WDT_EXPIRY
    const int expected = 2;
#else
    const int expected = 10;
#endif
    run(OK, expected, 1);
    run(NO_MOUNT, 0, 0);
    run(NO_DEVICE, 0, 0);
    run(WRONG_ID, 0, 0);
    run(WRONG_TIMEOUT, 0, 0);
    run(NO_PING, 0, 0);
    run(FAILED_PING, 2, 1);
    run(FAILED_FORK, expected, 1);
    run(LATE_WAKE, 1, 1);
    run(INTERRUPTED, expected, 1);
    puts(WDT_TAG " PASS (10 cases)");
    return 0;
}
