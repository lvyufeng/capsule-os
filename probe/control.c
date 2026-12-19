#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/reboot.h>
#include <signal.h>
#include <stddef.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define KMSG_PATH "/dev/kmsg"
#define MARKER "<3>ZL1V4-BEGIN ZL1V4-USB ZL1V4-REBOOT ZL1V4-CONTROL\n"

/* Temp PID1 for pstore RAM calibration: no block devices, mounts, input,
 * USB/ADB, arguments, or kernel patches. Child creates /dev/kmsg in the
 * ramdisk's empty /dev (no devtmpfs) and writes one fixed marker lacking
 * DT/USR; parent sleeps 6s independently, cleans up non-blocking, requests
 * Fastboot, and loops ordinary reboots if RESTART2 returns. */
int main(void)
{
    pid_t pid;

    if (getpid() != 1)
        return 64;

    pid = fork();
    if (pid == 0) {
        int fd;
        ssize_t written;

        (void)mknod(KMSG_PATH, S_IFCHR | 0600, makedev(1, 11));
        fd = open(KMSG_PATH, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0)
            _exit(1);
        written = write(fd, MARKER, sizeof(MARKER) - 1);
        (void)close(fd);
        _exit(written == (ssize_t)(sizeof(MARKER) - 1) ? 0 : 1);
    }

    /* PID1 always sleeps 6s independently; EINTR retries the remainder. */
    {
        struct timespec req = { .tv_sec = 6, .tv_nsec = 0 };
        struct timespec rem;

        while (nanosleep(&req, &rem) != 0 && errno == EINTR)
            req = rem;
    }

    /* Non-blocking cleanup: reap if done, otherwise SIGKILL the child. */
    if (pid > 0 && waitpid(pid, NULL, WNOHANG) == 0)
        (void)kill(pid, SIGKILL);

    /* Preferred Fastboot path for the next temporary RAM image. */
    (void)syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                  LINUX_REBOOT_CMD_RESTART2, "bootloader");

    /* If RESTART2 returns, retry an ordinary reboot every second forever. */
    for (;;) {
        (void)reboot(RB_AUTOBOOT);
        (void)sleep(1);
    }
}