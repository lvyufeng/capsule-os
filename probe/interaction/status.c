// SPDX-License-Identifier: Apache-2.0
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#ifndef CAP_STATUS_C
#define CAP_STATUS_C

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define CAP_SUPPLY_DIR "/sys/class/power_supply"

static int cap_read(const char *path, char *buf, size_t size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    ssize_t got;
    do {
        got = read(fd, buf, size - 1);
    } while (got < 0 && errno == EINTR);
    close(fd);
    if (got < 0 || (size_t)got >= size - 1)
        return -1;
    buf[got] = '\0';
    return (int)got;
}

static int cap_parse(const char *s, size_t n)
{
    if (n > 0 && s[n - 1] == '\n')
        --n;
    if (n == 0)
        return -1;
    int value = 0;
    for (size_t i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9')
            return -1;
        value = value * 10 + (s[i] - '0');
        if (value > 100)
            return -1;
    }
    return value;
}

static int cap_path(char *out, size_t size, const char *name, const char *attr)
{
    int n = snprintf(out, size, CAP_SUPPLY_DIR "/%s/%s", name, attr);
    return n < 0 || (size_t)n >= size ? -1 : 0;
}

static int cap_capacity(void)
{
    DIR *dir = opendir(CAP_SUPPLY_DIR);
    if (!dir)
        return -1;
    int result = -1;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char path[512], buf[64];
        int n;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0)
            continue;
        if (cap_path(path, sizeof path, entry->d_name, "type") < 0)
            continue;
        n = cap_read(path, buf, sizeof buf);
        if (n < 0)
            continue;
        if (!((n == 7 && memcmp(buf, "Battery", 7) == 0) ||
              (n == 8 && memcmp(buf, "Battery\n", 8) == 0)))
            continue;
        if (cap_path(path, sizeof path, entry->d_name, "capacity") < 0)
            continue;
        n = cap_read(path, buf, sizeof buf);
        if (n < 0)
            continue;
        result = cap_parse(buf, (size_t)n);
        break;
    }
    closedir(dir);
    return result;
}

static int cap_minutes(time_t now)
{
    /* 2025-01-01 00:00:00 through 2100-01-01 00:00:00, UTC+8. */
    if (now < 1735660800LL || now >= 4102416000LL)
        return -1;
    long long seconds = (long long)(now - 1735660800LL);
    return (int)((seconds / 60) % 1440);
}

#ifndef CAP_EMBED
static int cap_test(void)
{
    static const struct {
        const char *text;
        int want;
    } values[] = {
        {"0\n", 0}, {"100\n", 100}, {"100", 100}, {"050\n", 50},
        {"101\n", -1}, {"1000\n", -1}, {"-1\n", -1}, {"+1\n", -1},
        {" 50\n", -1}, {"50 \n", -1}, {"50x\n", -1}, {"\n", -1},
        {"", -1}, {"50\n\n", -1}, {"999999999999999999999999\n", -1}
    };
    static const struct {
        long long sec;
        int want;
    } times[] = {
        {0, -1},
        {1735660799LL, -1}, {1735660800LL, 0},
        {1735689600LL, 480},
        {1735747199LL, 1439}, {1735747200LL, 0},
        {4102415999LL, 1439}, {4102416000LL, -1}
    };
    int failed = 0;

    for (size_t i = 0; i < sizeof values / sizeof values[0]; ++i)
        failed |= cap_parse(values[i].text, strlen(values[i].text)) !=
                  values[i].want;
    failed |= cap_parse("50\0\n", 4) != -1;
    for (size_t i = 0; i < sizeof times / sizeof times[0]; ++i)
        failed |= cap_minutes((time_t)times[i].sec) != times[i].want;
    int capacity = cap_capacity();
    failed |= capacity < -1 || capacity > 100;
    return failed;
}

int main(void)
{
    if (cap_test())
        return 1;
    puts("OK");
    return 0;
}
#endif

#endif /* CAP_STATUS_C */
