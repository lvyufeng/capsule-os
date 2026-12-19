// SPDX-License-Identifier: Apache-2.0
#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>

#define CAP_ROUTE_DEV "/dev/snd/controlC0"
#define CAP_ROUTE_ID_PAGE 32u
#define CAP_ROUTE_ENUM_MAX 1024u

int cap_route(void);

enum route_kind {
    ROUTE_SWITCH,
    ROUTE_ENUM,
    ROUTE_INTEGER,
};

struct route_target {
    const char *name;
    enum route_kind kind;
    const char *text;
    long value;
};

struct route_resolved {
    struct snd_ctl_elem_id id;
    unsigned int item;
};

/* Capture-only route for MSM8996/WCD9335. */
static const struct route_target route_targets[] = {
    { "MultiMedia1 Mixer SLIMBUS_0_TX", ROUTE_SWITCH, NULL, 1 },
    { "AIF1_CAP Mixer SLIM TX6", ROUTE_SWITCH, NULL, 1 },
    { "SLIM TX6 MUX", ROUTE_ENUM, "DEC6", 0 },
    { "ADC MUX6", ROUTE_ENUM, "AMIC", 0 },
    { "AMIC MUX6", ROUTE_ENUM, "ADC1", 0 },
    { "ADC1 Volume", ROUTE_INTEGER, NULL, 12 },
};

#define ROUTE_TARGET_COUNT \
    (sizeof(route_targets) / sizeof(route_targets[0]))

static int route_id_is_mixer_named(const struct snd_ctl_elem_id *id,
                                   const char *name)
{
    size_t len = strlen(name);

    if (id->iface != SNDRV_CTL_ELEM_IFACE_MIXER || id->index != 0)
        return 0;
    if (len >= (size_t)SNDRV_CTL_ELEM_ID_NAME_MAXLEN)
        return 0;
    return memcmp(id->name, name, len + 1) == 0;
}

static int route_text_eq(const char *text, size_t size, const char *want)
{
    size_t len = strlen(want);

    if (len >= size)
        return 0;
    return memcmp(text, want, len + 1) == 0;
}

static int route_find(int fd, const char *name, struct snd_ctl_elem_id *out)
{
    struct snd_ctl_elem_id ids[CAP_ROUTE_ID_PAGE];
    unsigned int offset = 0;

    for (;;) {
        struct snd_ctl_elem_list list;
        unsigned int i;

        memset(&list, 0, sizeof(list));
        list.offset = offset;
        list.space = CAP_ROUTE_ID_PAGE;
        list.pids = ids;
        if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0)
            return -1;
        if (list.used > CAP_ROUTE_ID_PAGE)
            return -1;
        for (i = 0; i < list.used; i++) {
            if (!route_id_is_mixer_named(&ids[i], name))
                continue;
            *out = ids[i];
            return 0;
        }
        if (list.used == 0 || list.used > list.count ||
            offset > list.count - list.used)
            return -1;
        offset += list.used;
        if (offset >= list.count)
            return -1;
    }
}

static int route_get_info(int fd, const struct snd_ctl_elem_id *id,
                          unsigned int item, struct snd_ctl_elem_info *info)
{
    memset(info, 0, sizeof(*info));
    info->id = *id;
    info->value.enumerated.item = item;
    return ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, info) < 0 ? -1 : 0;
}

static int route_enum_item(int fd, const struct route_target *target,
                           const struct snd_ctl_elem_id *id,
                           unsigned int items, unsigned int *out)
{
    unsigned int item;

    if (items == 0 || items > CAP_ROUTE_ENUM_MAX)
        return -1;
    for (item = 0; item < items; item++) {
        struct snd_ctl_elem_info info;

        if (route_get_info(fd, id, item, &info) < 0)
            return -1;
        if (info.type != SNDRV_CTL_ELEM_TYPE_ENUMERATED)
            return -1;
        if (!route_id_is_mixer_named(&info.id, target->name))
            return -1;
        if (item >= info.value.enumerated.items)
            return -1;
        if (route_text_eq(info.value.enumerated.name,
                          sizeof(info.value.enumerated.name), target->text)) {
            *out = item;
            return 0;
        }
    }
    return -1;
}

static int route_prepare(int fd, const struct route_target *target,
                         struct route_resolved *resolved)
{
    struct snd_ctl_elem_info info;

    if (route_find(fd, target->name, &resolved->id) < 0)
        return -1;
    if (route_get_info(fd, &resolved->id, 0, &info) < 0)
        return -1;
    if (!route_id_is_mixer_named(&info.id, target->name))
        return -1;
    if (info.id.numid != 0 && resolved->id.numid != 0 &&
        info.id.numid != resolved->id.numid)
        return -1;
    if (info.count != 1)
        return -1;
    if ((info.access & (SNDRV_CTL_ELEM_ACCESS_READ |
                        SNDRV_CTL_ELEM_ACCESS_WRITE)) !=
        (SNDRV_CTL_ELEM_ACCESS_READ | SNDRV_CTL_ELEM_ACCESS_WRITE))
        return -1;

    resolved->item = 0;
    switch (target->kind) {
    case ROUTE_SWITCH:
        if (info.type != SNDRV_CTL_ELEM_TYPE_BOOLEAN &&
            info.type != SNDRV_CTL_ELEM_TYPE_INTEGER)
            return -1;
        if (info.type == SNDRV_CTL_ELEM_TYPE_INTEGER &&
            (target->value < info.value.integer.min ||
             target->value > info.value.integer.max))
            return -1;
        if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN &&
            target->value != 0 && target->value != 1)
            return -1;
        return 0;
    case ROUTE_ENUM:
        if (info.type != SNDRV_CTL_ELEM_TYPE_ENUMERATED)
            return -1;
        return route_enum_item(fd, target, &resolved->id,
                               info.value.enumerated.items,
                               &resolved->item);
    case ROUTE_INTEGER:
        if (info.type != SNDRV_CTL_ELEM_TYPE_INTEGER)
            return -1;
        if (target->value < info.value.integer.min ||
            target->value > info.value.integer.max)
            return -1;
        return 0;
    }
    return -1;
}

static int route_apply(int fd, const struct route_target *target,
                       const struct route_resolved *resolved)
{
    struct snd_ctl_elem_value value;
    struct snd_ctl_elem_info info;

    memset(&value, 0, sizeof(value));
    value.id = resolved->id;
    switch (target->kind) {
    case ROUTE_SWITCH:
    case ROUTE_INTEGER:
        value.value.integer.value[0] = target->value;
        break;
    case ROUTE_ENUM:
        value.value.enumerated.item[0] = resolved->item;
        break;
    }
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &value) < 0)
        return -1;

    memset(&value, 0, sizeof(value));
    value.id = resolved->id;
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &value) < 0)
        return -1;
    if (!route_id_is_mixer_named(&value.id, target->name))
        return -1;

    switch (target->kind) {
    case ROUTE_SWITCH:
    case ROUTE_INTEGER:
        return value.value.integer.value[0] == target->value ? 0 : -1;
    case ROUTE_ENUM: {
        unsigned int item = value.value.enumerated.item[0];

        if (item != resolved->item)
            return -1;
        if (route_get_info(fd, &resolved->id, item, &info) < 0)
            return -1;
        if (info.type != SNDRV_CTL_ELEM_TYPE_ENUMERATED)
            return -1;
        if (!route_id_is_mixer_named(&info.id, target->name))
            return -1;
        return route_text_eq(info.value.enumerated.name,
                             sizeof(info.value.enumerated.name),
                             target->text) ? 0 : -1;
    }
    }
    return -1;
}

/*
 * 0 on success.  A failure on target i (0-based) returns -(i + 1), so
 * -1..-6 identify the failing control.  Failure before any target can be
 * handled, i.e. opening /dev/snd/controlC0, returns -7.
 */
static int route_fail(size_t target)
{
    return -(int)target - 1;
}

int cap_route(void)
{
    struct route_resolved resolved[ROUTE_TARGET_COUNT];
    size_t i;
    int fd = open(CAP_ROUTE_DEV, O_RDWR | O_CLOEXEC);

    if (fd < 0)
        return route_fail(ROUTE_TARGET_COUNT);
    for (i = 0; i < ROUTE_TARGET_COUNT; i++) {
        if (route_prepare(fd, &route_targets[i], &resolved[i]) < 0) {
            (void)close(fd);
            return route_fail(i);
        }
    }
    for (i = 0; i < ROUTE_TARGET_COUNT; i++) {
        if (route_apply(fd, &route_targets[i], &resolved[i]) < 0) {
            (void)close(fd);
            return route_fail(i);
        }
    }
    (void)close(fd);
    return 0;
}

#ifdef CAP_ROUTE_SELFTEST
/* Standalone read-only mixer check/dump:
 * gcc -std=c11 -Wall -Wextra -Werror -DCAP_ROUTE_SELFTEST route.c
 */
#include <stdio.h>

static int route_dump_control(int fd, const struct snd_ctl_elem_id *id)
{
    struct snd_ctl_elem_info info;
    struct snd_ctl_elem_value value;

    if (route_get_info(fd, id, 0, &info) < 0) {
        printf("route: ELEM_INFO failed for %.44s\n", (const char *)id->name);
        return -1;
    }
    memset(&value, 0, sizeof(value));
    value.id = *id;
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, &value) < 0) {
        printf("route: ELEM_READ failed for %.44s\n", (const char *)id->name);
        return -1;
    }

    printf("mixer %.44s[%u] numid=%u type=%d count=%u access=%#x",
           (const char *)id->name, id->index, id->numid, (int)info.type,
           info.count, info.access);
    if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN ||
        info.type == SNDRV_CTL_ELEM_TYPE_INTEGER) {
        printf(" value=%ld\n", value.value.integer.value[0]);
    } else if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
        struct snd_ctl_elem_info cur;
        unsigned int item = value.value.enumerated.item[0];

        printf(" item=%u items=%u", item, info.value.enumerated.items);
        if (route_get_info(fd, id, item, &cur) == 0 &&
            cur.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED)
            printf(" name=%.64s", (const char *)cur.value.enumerated.name);
        printf("\n");
    } else {
        printf(" raw\n");
    }
    return 0;
}

static int route_dump_all(int fd)
{
    struct snd_ctl_elem_id ids[CAP_ROUTE_ID_PAGE];
    unsigned int offset = 0;

    for (;;) {
        struct snd_ctl_elem_list list;
        unsigned int i;

        memset(&list, 0, sizeof(list));
        list.offset = offset;
        list.space = CAP_ROUTE_ID_PAGE;
        list.pids = ids;
        if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0)
            return -1;
        if (list.used > CAP_ROUTE_ID_PAGE)
            return -1;
        for (i = 0; i < list.used; i++) {
            if (ids[i].iface != SNDRV_CTL_ELEM_IFACE_MIXER)
                continue;
            if (route_dump_control(fd, &ids[i]) < 0)
                return -1;
        }
        if (list.used == 0) {
            break;
        }
        if (list.used > list.count || offset > list.count - list.used)
            return -1;
        offset += list.used;
        if (offset >= list.count)
            break;
    }
    return 0;
}

static int route_check_targets(int fd)
{
    size_t i;
    int failed = 0;

    for (i = 0; i < ROUTE_TARGET_COUNT; i++) {
        struct route_resolved resolved;
        int ok = route_prepare(fd, &route_targets[i], &resolved) == 0;

        printf("route-check: %s %s", ok ? "OK" : "FAIL",
               route_targets[i].name);
        if (ok) {
            if (route_targets[i].kind == ROUTE_ENUM)
                printf(" = %s", route_targets[i].text);
            else
                printf(" = %ld", route_targets[i].value);
        }
        printf("\n");
        if (!ok)
            failed = 1;
    }
    return failed;
}

static int route_check_codes(void)
{
    static const int expected[] = { -1, -2, -3, -4, -5, -6, -7 };
    size_t i;

    if (ROUTE_TARGET_COUNT + 1 !=
        sizeof(expected) / sizeof(expected[0])) {
        printf("route-selftest: unexpected target count\n");
        return -1;
    }
    for (i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        if (route_fail(i) != expected[i]) {
            printf("route-selftest: bad failure code %d for %zu\n",
                   route_fail(i), i);
            return -1;
        }
    }
    return 0;
}

int main(void)
{
    int fd;
    int rc = 0;

    if (route_check_codes() != 0)
        rc = 1;
    fd = open(CAP_ROUTE_DEV, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        printf("route-selftest: open %s failed\n", CAP_ROUTE_DEV);
        return 1;
    }
    if (route_check_targets(fd) != 0)
        rc = 1;
    if (route_dump_all(fd) != 0) {
        printf("route-selftest: read-only enumeration failed\n");
        rc = 1;
    }
    (void)close(fd);
    return rc;
}
#endif