/*
 * probe/reader.c - temporary, read-only pstore witness for LeEco ZL1 X720 DVT1.
 *
 * PID 1 of a throw-away initramfs that is only ever started with
 * `fastboot boot`.  It runs no stock recovery userspace, mounts no partition
 * and never writes anything except the legacy android_usb gadget attributes
 * that carry the report in iProduct.
 *
 *   parent: unconditional, child-independent 25 s deadline, then
 *           reboot(RB_AUTOBOOT); it never waits for the child
 *   child : mounts sysfs + pstore, reads at most 256 KiB of console-ramoops,
 *           parses probe labels and step tag only and exports
 *           "ZL1RAM-%04X[-%03u]" as iProduct
 *           (#ifdef ZL1_STATS: "ZL1S-%04X-%03u-%03u-%03u-%05X")
 *
 * target: aarch64-linux-gnu-gcc -std=gnu11 -Os -Wall -Wextra -Werror -static
 * host  : gcc -std=gnu11 -Os -Wall -Wextra -Werror -DTEST_READER
 */
#define _GNU_SOURCE

#include <stddef.h>
#include <string.h>
#ifdef ZL1_STATS
#include <stdio.h>
#endif

#define CONSOLE_CAP		262144u		/* hard cap on console bytes read */
#define REBOOT_SECS		25u		/* parent deadline */
#define ANDROID_WAIT_SECS	8u		/* max wait for the android0 gadget */
#define POLL_NS			100000000L	/* 100 ms gadget poll interval */

#define BEGIN_MARK	"ZL1V4-BEGIN"
#define REPORT_FMT	"ZL1RAM-%04X"
#ifdef ZL1_STATS
#define STATS_FMT	"ZL1S-%04X-%03u-%03u-%03u-%05X"
#define BIT_RESTART	(1u << 13)	/* "reboot: Restarting system" */
#define BIT_HALTED	(1u << 14)	/* "Reboot failed -- System halted" */
#define RESTART_MARK	"reboot: Restarting system"
#define HALT_MARK	"Reboot failed -- System halted"
#endif
#define STEP_PREFIX	"ZL1STEP-"
#define STEP_TAG_LEN	16u
#define STEP_MAX	511u
#define STEP_COUNT_MAX	999u
#define GADGET_DIR	"/sys/class/android_usb/android0"
#define SERIAL		"ZL1READ618"

#define BIT_BEGIN	(1u << 10)
#define BIT_CONSOLE	(1u << 11)	/* non-empty console read */
#define BIT_PSTORE	(1u << 12)	/* pstore mounted */

#define ARRAY_SIZE(a)	(sizeof(a) / sizeof((a)[0]))
#define NPOS		((size_t)-1)

_Static_assert(CONSOLE_CAP == 262144u, "console read cap");
_Static_assert(REBOOT_SECS == 25u, "reboot deadline");
_Static_assert(ANDROID_WAIT_SECS < REBOOT_SECS, "gadget wait must fit the deadline");
_Static_assert(STEP_TAG_LEN == sizeof("ZL1STEP-001-510!") - 1,
	       "fixed-width step tag");

struct mark {
	const char *text;
	size_t len;
};

#define MARK(s)	{ s, sizeof(s) - 1 }

/* report bits 0..9, in order */
static const struct mark k_marks[] = {
	MARK("ZL1V4-DT"),
	MARK("ZL1V4-IRQ"),
	MARK("ZL1V4-TIME"),
	MARK("ZL1V4-INITCALL"),
	MARK("ZL1V4-USR"),
	MARK("ZL1V4-REBOOT"),
	MARK("Kernel panic"),
	MARK("Unable to handle kernel"),
	MARK("Synchronous External Abort"),
	MARK("ZL1V4-USB"),
};

_Static_assert(ARRAY_SIZE(k_marks) == 10, "milestone bit layout");

/* ------------------------------------------------------------------ parser */

static size_t find_from(const char *hay, size_t hlen, const char *needle,
			size_t nlen, size_t from)
{
	size_t i, last;

	if (nlen == 0 || from > hlen || hlen - from < nlen)
		return NPOS;

	last = hlen - nlen;
	for (i = from; i <= last; i++) {
		if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0)
			return i;
	}
	return NPOS;
}

/* Offset of the last BEGIN_MARK, or NPOS. */
static size_t last_begin(const char *log, size_t len)
{
	const size_t begin_len = sizeof(BEGIN_MARK) - 1;
	size_t at, last = NPOS;

	if (log == NULL || len == 0)
		return NPOS;
	for (at = 0; (at = find_from(log, len, BEGIN_MARK, begin_len, at)) != NPOS; at++)
		last = at;
	return last;
}

/*
 * Labels only: bit 10 is the probe marker, bits 0..9 are the milestones that
 * follow the *last* marker.  Without a marker nothing else is judged.
 */
static unsigned probe_parse(const char *log, size_t len)
{
	const size_t begin_len = sizeof(BEGIN_MARK) - 1;
	unsigned mask = 0;
	size_t last, i;

	last = last_begin(log, len);
	if (last == NPOS)
		return 0;

	mask = BIT_BEGIN;
	for (i = 0; i < ARRAY_SIZE(k_marks); i++) {
		if (find_from(log, len, k_marks[i].text, k_marks[i].len,
			      last + begin_len) != NPOS)
			mask |= 1u << i;
	}
	return mask;
}

/* Validate one fixed 16-byte "ZL1STEP-001-510!" tag at log + at. */
static unsigned step_at(const char *log, size_t at)
{
	const size_t tag_len = sizeof(STEP_PREFIX) - 1;
	unsigned a, b;

	if (memcmp(log + at, STEP_PREFIX, tag_len) != 0 ||
	    log[at + 8] < '0' || log[at + 8] > '9' ||
	    log[at + 9] < '0' || log[at + 9] > '9' ||
	    log[at + 10] < '0' || log[at + 10] > '9' ||
	    log[at + 11] != '-' ||
	    log[at + 12] < '0' || log[at + 12] > '9' ||
	    log[at + 13] < '0' || log[at + 13] > '9' ||
	    log[at + 14] < '0' || log[at + 14] > '9' ||
	    log[at + 15] != '!')
		return 0;
	a = (unsigned)(log[at + 8] - '0') * 100u +
	    (unsigned)(log[at + 9] - '0') * 10u +
	    (unsigned)(log[at + 10] - '0');
	b = (unsigned)(log[at + 12] - '0') * 100u +
	    (unsigned)(log[at + 13] - '0') * 10u +
	    (unsigned)(log[at + 14] - '0');
	if (a >= 1u && a <= STEP_MAX && b == STEP_MAX - a)
		return a;
	return 0;
}

struct step_scan {
	unsigned last;
	unsigned count;
};

/* Scan [start, len) backwards for valid tags, remembering last and count. */
static struct step_scan scan_steps(const char *log, size_t len, size_t start)
{
	struct step_scan found = { 0, 0 };
	size_t i;

	if (log == NULL || len < STEP_TAG_LEN || start > len - STEP_TAG_LEN)
		return found;
	for (i = len - STEP_TAG_LEN + 1; i-- > start; ) {
		unsigned step = step_at(log, i);

		if (step == 0)
			continue;
		if (found.last == 0)
			found.last = step;
		if (found.count < STEP_COUNT_MAX)
			found.count++;
	}
	return found;
}

/*
 * Last valid ZL1STEP tag after the last BEGIN: "ZL1STEP-%03u-%03u!" with
 * three decimal digits per field and the two values summing to 511.
 */
static unsigned last_step(const char *log, size_t len)
{
	const size_t begin_len = sizeof(BEGIN_MARK) - 1;
	size_t last = last_begin(log, len);

	if (last == NPOS)
		return 0;
	return scan_steps(log, len, last + begin_len).last;
}

#ifdef ZL1_STATS
/*
 * Diagnostic-only extra scan.  With a BEGIN it is limited to the range after
 * the last one; without BEGIN the whole read is fragment evidence and never
 * changes mask or last_step().  Bits 13/14 are added to mask & 0x1FFF when the
 * fixed kernel reboot/halt text follows the first ZL1V4-REBOOT after the last
 * BEGIN.  Widths are clamped to fit 32 bytes.
 */
static void stats_report(char *report, size_t report_size,
			 unsigned mask, unsigned step,
			 const char *log, size_t len)
{
	const size_t begin_len = sizeof(BEGIN_MARK) - 1;
	size_t last = last_begin(log, len);
	size_t start = (last == NPOS) ? 0 : last + begin_len;
	struct step_scan found = scan_steps(log, len, start);
	unsigned m = mask & 0x1FFFu;
	unsigned s = step > STEP_MAX ? STEP_MAX : step;
	unsigned f = found.last > STEP_MAX ? STEP_MAX : found.last;
	unsigned c = found.count > STEP_COUNT_MAX ? STEP_COUNT_MAX : found.count;
	unsigned n = (unsigned)(len > CONSOLE_CAP ? CONSOLE_CAP : len);

	if (last != NPOS) {
		size_t rb = find_from(log, len, k_marks[5].text,
				      k_marks[5].len, start);

		if (rb != NPOS) {
			size_t after = rb + k_marks[5].len;

			if (find_from(log, len, RESTART_MARK,
				      sizeof(RESTART_MARK) - 1,
				      after) != NPOS)
				m |= BIT_RESTART;
			if (find_from(log, len, HALT_MARK,
				      sizeof(HALT_MARK) - 1,
				      after) != NPOS)
				m |= BIT_HALTED;
		}
	}

	(void)snprintf(report, report_size, STATS_FMT, m, s, f, c, n);
}
#endif

#ifndef TEST_READER

/* --------------------------------------------------------------- PID 1 side */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static char g_console[CONSOLE_CAP];

/* Read-only, never more than CONSOLE_CAP bytes in total. */
static size_t read_console(void)
{
	static const char *const paths[] = {
		"/proc/console-ramoops",
		"/proc/console-ramoops-0",
	};
	size_t total = 0;
	size_t i;

	for (i = 0; i < ARRAY_SIZE(paths); i++) {
		int fd = open(paths[i], O_RDONLY | O_CLOEXEC);

		if (fd < 0)
			continue;

		while (total < CONSOLE_CAP) {
			ssize_t n = read(fd, g_console + total, CONSOLE_CAP - total);

			if (n < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (n == 0)
				break;
			total += (size_t)n;
		}
		(void)close(fd);

		if (total > 0)
			break;
	}
	return total;
}

/* One write() per attribute, no newline; returns 0 or the errno. */
static int write_attr(const char *path, const char *value)
{
	size_t len = strlen(value);
	ssize_t n;
	int fd, err = 0;

	fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return errno;

	n = write(fd, value, len);
	if (n < 0)
		err = errno;
	else if ((size_t)n != len)
		err = EIO;
	(void)close(fd);
	return err;
}

static void export_report(const char *report)
{
	int err;

	(void)write_attr(GADGET_DIR "/enable", "0");
	(void)write_attr(GADGET_DIR "/idVendor", "1d6b");
	(void)write_attr(GADGET_DIR "/idProduct", "0104");
	(void)write_attr(GADGET_DIR "/iSerial", SERIAL);
	(void)write_attr(GADGET_DIR "/iManufacturer", "Capsule");
	(void)write_attr(GADGET_DIR "/iProduct", report);

	err = write_attr(GADGET_DIR "/f_acm/acm_transports", "tty");
	if (err == ENOENT)
		(void)write_attr("/sys/class/android_usb/f_acm/acm_transports", "tty");

	(void)write_attr(GADGET_DIR "/functions", "acm");
	(void)write_attr(GADGET_DIR "/enable", "1");
}

static int ts_cmp(const struct timespec *a, const struct timespec *b)
{
	if (a->tv_sec != b->tv_sec)
		return a->tv_sec < b->tv_sec ? -1 : 1;
	if (a->tv_nsec != b->tv_nsec)
		return a->tv_nsec < b->tv_nsec ? -1 : 1;
	return 0;
}

/* Wait at most ANDROID_WAIT_SECS for android0; 0 when it showed up. */
static int wait_for_android0(void)
{
	struct timespec end, now, nap;

	if (clock_gettime(CLOCK_MONOTONIC, &end) != 0)
		return -1;
	end.tv_sec += ANDROID_WAIT_SECS;

	for (;;) {
		if (access(GADGET_DIR, F_OK) == 0)
			return 0;
		if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 || ts_cmp(&now, &end) >= 0)
			return -1;

		nap.tv_sec = end.tv_sec - now.tv_sec;
		nap.tv_nsec = end.tv_nsec - now.tv_nsec;
		if (nap.tv_nsec < 0) {
			nap.tv_nsec += 1000000000L;
			nap.tv_sec -= 1;
		}
		if (nap.tv_sec > 0 || nap.tv_nsec > POLL_NS) {
			nap.tv_sec = 0;
			nap.tv_nsec = POLL_NS;
		}
		(void)nanosleep(&nap, NULL);
	}
}

static void probe_child(void)
{
	unsigned mask = 0, step;
	char report[32];
	size_t len;

	(void)mount("sysfs", "/sys", "sysfs",
		    MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);

	if (mount("pstore", "/proc", "pstore",
		  MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL) == 0)
		mask |= BIT_PSTORE;

	len = read_console();
	if (len > 0)
		mask |= BIT_CONSOLE;
	mask |= probe_parse(g_console, len);
	step = last_step(g_console, len);

#ifdef ZL1_STATS
	stats_report(report, sizeof(report), mask, step, g_console, len);
#else
	if (step != 0)
		(void)snprintf(report, sizeof(report), REPORT_FMT "-%03u",
			       mask, step);
	else
		(void)snprintf(report, sizeof(report), REPORT_FMT, mask);
#endif

	if (wait_for_android0() == 0)
		export_report(report);
}

static void reboot_at_deadline(void)
{
	struct timespec left = { .tv_sec = REBOOT_SECS, .tv_nsec = 0 };

	/* Own clock, no waitpid(): the child cannot delay or shorten this. */
	while (nanosleep(&left, &left) != 0 && errno == EINTR)
		continue;

	for (;;) {
		(void)reboot(RB_AUTOBOOT);
		(void)sleep(1);	/* only reached when the syscall failed */
	}
}

int main(void)
{
	pid_t pid;

	if (getpid() != 1)
		return 64;

	pid = fork();
	if (pid == 0) {
		probe_child();
		_exit(0);
	}

	reboot_at_deadline();	/* unconditional, even if fork() failed */
	return 0;
}

#else /* TEST_READER */

/* --------------------------------------------------- offline parser checks */

#include <stdio.h>
#include <stdlib.h>

static int g_failures;

static void expect(const char *what, const char *log, size_t len, unsigned want)
{
	unsigned got = probe_parse(log, len);

	if (got != want) {
		++g_failures;
		printf("FAIL %s: got %04X want %04X\n", what, got, want);
	}
}

#define EXPECT(what, text, want) expect((what), (text), sizeof(text) - 1, (want))

static void expect_step(const char *what, const char *log, size_t len,
			unsigned want)
{
	unsigned got = last_step(log, len);

	if (got != want) {
		++g_failures;
		printf("FAIL step %s: got %u want %u\n", what, got, want);
	}
}

#define STEP(what, text, want) \
	expect_step((what), (text), sizeof(text) - 1, (want))

static void expect_bit_order(void)
{
	static const char *const order[] = {
		"ZL1V4-DT", "ZL1V4-IRQ", "ZL1V4-TIME", "ZL1V4-INITCALL",
		"ZL1V4-USR", "ZL1V4-REBOOT", "Kernel panic",
		"Unable to handle kernel", "Synchronous External Abort",
		"ZL1V4-USB",
	};
	char line[64];
	size_t i;

	for (i = 0; i < ARRAY_SIZE(order); i++) {
		int n = snprintf(line, sizeof(line), BEGIN_MARK "\n%s\n", order[i]);

		if (n < 0 || (size_t)n >= sizeof(line)) {
			++g_failures;
			printf("FAIL synthetic line %u\n", (unsigned)i);
			return;
		}
		expect(order[i], line, (size_t)n, BIT_BEGIN | (1u << i));
	}
}

static void expect_cap_boundary(void)
{
	static const char reboot_mark[] = "ZL1V4-REBOOT";
	const size_t begin_len = sizeof(BEGIN_MARK) - 1;
	const size_t reboot_len = sizeof(reboot_mark) - 1;
	const size_t span = CONSOLE_CAP + begin_len + reboot_len;
	char *buf;

	buf = malloc(span);
	if (buf == NULL) {
		++g_failures;
		printf("FAIL allocation\n");
		return;
	}

	memset(buf, '.', span);
	memcpy(buf + CONSOLE_CAP - begin_len - reboot_len, BEGIN_MARK, begin_len);
	memcpy(buf + CONSOLE_CAP - reboot_len, reboot_mark, reboot_len);
	expect("cap: reboot ends on last byte", buf, CONSOLE_CAP,
	       BIT_BEGIN | (1u << 5));

	memset(buf, '.', span);
	memcpy(buf + CONSOLE_CAP - begin_len - reboot_len - 1, BEGIN_MARK, begin_len);
	memcpy(buf + CONSOLE_CAP - 1, reboot_mark, reboot_len);
	expect("cap: reboot straddles last byte", buf, CONSOLE_CAP, BIT_BEGIN);

	memset(buf, '.', span);
	memcpy(buf + CONSOLE_CAP, BEGIN_MARK, begin_len);
	expect("cap: BEGIN starts past last byte", buf, CONSOLE_CAP, 0u);

	memset(buf, '.', span);
	memcpy(buf + CONSOLE_CAP - 4, BEGIN_MARK, begin_len);
	expect("cap: BEGIN straddles last byte", buf, CONSOLE_CAP, 0u);

	free(buf);
}

#ifdef ZL1_STATS
static void expect_stats(const char *what, const char *log, size_t len,
			 unsigned extra_bits, const char *want)
{
	char report[32];
	unsigned mask = extra_bits | probe_parse(log, len);
	unsigned step = last_step(log, len);

	stats_report(report, sizeof(report), mask, step, log, len);
	if (strcmp(report, want) != 0) {
		++g_failures;
		printf("FAIL stats %s: got \"%s\" want \"%s\"\n",
		       what, report, want);
	}
}

#define STATS(what, text, extra, want) \
	expect_stats((what), (text), sizeof(text) - 1, (extra), (want))

static void put_step(char *dst, unsigned a, unsigned b)
{
	memcpy(dst, STEP_PREFIX, sizeof(STEP_PREFIX) - 1);
	dst[8] = (char)('0' + a / 100u);
	dst[9] = (char)('0' + a / 10u % 10u);
	dst[10] = (char)('0' + a % 10u);
	dst[11] = '-';
	dst[12] = (char)('0' + b / 100u);
	dst[13] = (char)('0' + b / 10u % 10u);
	dst[14] = (char)('0' + b % 10u);
	dst[15] = '!';
}

static void expect_stats_cap(void)
{
	const size_t begin_len = sizeof(BEGIN_MARK) - 1;
	const size_t tag_len = sizeof("ZL1STEP-001-510!") - 1;
	const size_t ntags = 1000u;
	const size_t len = begin_len + ntags * tag_len;
	char *buf;
	size_t i;

	buf = malloc(len);
	if (buf == NULL) {
		++g_failures;
		printf("FAIL stats allocation\n");
		return;
	}
	memcpy(buf, BEGIN_MARK, begin_len);
	for (i = 0; i < ntags; i++) {
		unsigned a = (unsigned)(i % STEP_MAX) + 1u;

		put_step(buf + begin_len + i * tag_len, a, STEP_MAX - a);
	}
	put_step(buf + begin_len + (ntags - 1) * tag_len, STEP_MAX, 0u);
	expect_stats("count capped", buf, len,
		     BIT_CONSOLE | BIT_PSTORE,
		     "ZL1S-1C00-511-511-999-03E8B");
	expect_stats("full log without BEGIN", buf + begin_len,
		     ntags * tag_len, 0u,
		     "ZL1S-0000-000-511-999-03E80");
	free(buf);
}
#endif

int main(void)
{
	static const char tail[] = BEGIN_MARK "ZL1V4-REBOOT";
	static const char step_tail[] = BEGIN_MARK "ZL1STEP-001-510!";
#ifdef ZL1_STATS
	static const char nul_log[] = BEGIN_MARK "\0ZL1STEP-002-509!\0";
	static const char nul_nobegin[] = "\0ZL1STEP-003-508!\0";
	static const char nul_bad[] = BEGIN_MARK "ZL1STEP-00\0-510!";
	static const char reboot_tail[] = BEGIN_MARK "ZL1V4-REBOOT"
		"reboot: Restarting system" "Reboot failed -- System halted";
#endif

	/* positive */
	EXPECT("all milestones after BEGIN",
	       "boot\n" BEGIN_MARK "\n"
	       "ZL1V4-DT ZL1V4-IRQ ZL1V4-TIME ZL1V4-INITCALL ZL1V4-USR ZL1V4-REBOOT "
	       "Kernel panic Unable to handle kernel Synchronous External Abort ZL1V4-USB\n",
	       BIT_BEGIN | 0x3ffu);
	expect_bit_order();
	EXPECT("BEGIN ends the log", BEGIN_MARK, BIT_BEGIN);

	/* negative: without BEGIN nothing is judged */
	EXPECT("no BEGIN", "ZL1V4-DT ZL1V4-IRQ Kernel panic ZL1V4-USB\n", 0u);
	EXPECT("empty log", "", 0u);
	expect("null log", NULL, 0, 0u);
	EXPECT("other version marker", "ZL1V5-BEGIN\nZL1V4-DT\n", 0u);
	EXPECT("lowercase marker", "zl1v4-begin\nZL1V4-DT\n", 0u);
	EXPECT("truncated BEGIN", "ZL1V4-BEGI", 0u);
	EXPECT("milestones only before BEGIN",
	       "ZL1V4-DT ZL1V4-USB\n" BEGIN_MARK "\n", BIT_BEGIN);
	EXPECT("earlier window ignored",
	       BEGIN_MARK "\nZL1V4-DT\n" BEGIN_MARK "\nZL1V4-IRQ\n",
	       BIT_BEGIN | (1u << 1));

	/* reboot boundary: ZL1V4-REBOOT against the BEGIN window and the cap */
	EXPECT("reboot right after BEGIN", BEGIN_MARK "ZL1V4-REBOOT",
	       BIT_BEGIN | (1u << 5));
	expect("reboot ends on last byte", tail, sizeof(tail) - 1,
	       BIT_BEGIN | (1u << 5));
	expect("reboot cut by one byte", tail, sizeof(tail) - 2, BIT_BEGIN);
	EXPECT("reboot before last BEGIN",
	       BEGIN_MARK "ZL1V4-REBOOT\n" BEGIN_MARK "\n", BIT_BEGIN);
	EXPECT("reboot only before BEGIN", "ZL1V4-REBOOT\n" BEGIN_MARK, BIT_BEGIN);
	expect_cap_boundary();

	/* step tag: last complete valid fixed-width tag after the last BEGIN */
	STEP("step basic", BEGIN_MARK "\nZL1STEP-001-510!\n", 1u);
	STEP("step lower bound", BEGIN_MARK "ZL1STEP-001-510!", 1u);
	STEP("step upper bound", BEGIN_MARK "ZL1STEP-511-000!", 511u);
	STEP("step last wins",
	       BEGIN_MARK "ZL1STEP-010-501! ZL1STEP-042-469!", 42u);
	STEP("step after NUL", BEGIN_MARK "\0ZL1STEP-002-509!", 2u);
	STEP("step zero", BEGIN_MARK "ZL1STEP-000-511!", 0u);
	STEP("step over 511", BEGIN_MARK "ZL1STEP-512-001!", 0u);
	STEP("step bad second", BEGIN_MARK "ZL1STEP-001-511!", 0u);
	STEP("step non-digit", BEGIN_MARK "ZL1STEP-00a-510!", 0u);
	STEP("step missing bang", BEGIN_MARK "ZL1STEP-001-510", 0u);
	STEP("step wrong separator", BEGIN_MARK "ZL1STEP-001_510!", 0u);
	STEP("step no BEGIN", "ZL1STEP-001-510!\n", 0u);
	STEP("step before BEGIN", "ZL1STEP-001-510!\n" BEGIN_MARK, 0u);
	STEP("step earlier BEGIN",
	       BEGIN_MARK "ZL1STEP-010-501!\n" BEGIN_MARK, 0u);
	STEP("step duplicate BEGIN",
	       BEGIN_MARK "ZL1STEP-010-501!\n" BEGIN_MARK "ZL1STEP-020-491!", 20u);
	STEP("step trailing half",
	       BEGIN_MARK "ZL1STEP-010-501! ZL1STEP-020-49", 10u);
	STEP("step invalid skipped",
	       BEGIN_MARK "ZL1STEP-010-501! ZL1STEP-000-511!", 10u);
	expect_step("step null log", NULL, 0, 0u);
	expect_step("step ends on last byte", step_tail, sizeof(step_tail) - 1, 1u);
	expect_step("step cut by one byte", step_tail, sizeof(step_tail) - 2, 0u);

#ifdef ZL1_STATS
	/* diagnostic report: fixed format, range, fragments, truncation, NUL */
	STATS("stats with BEGIN",
	      BEGIN_MARK "ZL1STEP-010-501! ZL1STEP-042-469!",
	      BIT_CONSOLE | BIT_PSTORE,
	      "ZL1S-1C00-042-042-002-0002C");
	STATS("stats without BEGIN fragment", "ZL1STEP-001-510!", 0u,
	      "ZL1S-0000-000-001-001-00010");
	STATS("stats no BEGIN last wins",
	      "ZL1STEP-001-510! ZL1STEP-042-469!", 0u,
	      "ZL1S-0000-000-042-002-00021");
	STATS("stats duplicate BEGIN",
	      BEGIN_MARK "ZL1STEP-010-501!" BEGIN_MARK "ZL1STEP-020-491!",
	      0u, "ZL1S-0400-020-020-001-00036");
	STATS("stats before BEGIN ignored",
	      "ZL1STEP-001-510!\n" BEGIN_MARK, 0u,
	      "ZL1S-0400-000-000-000-0001C");
	STATS("stats corrupt tags",
	      BEGIN_MARK "ZL1STEP-000-511! ZL1STEP-001-511! "
	      "ZL1STEP-00a-510! ZL1STEP-512-001! ZL1STEP-001-510",
	      0u, "ZL1S-0400-000-000-000-0005E");
	STATS("stats invalid skipped",
	      BEGIN_MARK "ZL1STEP-010-501! ZL1STEP-000-511! "
	      "ZL1STEP-020-491!", 0u,
	      "ZL1S-0400-020-020-002-0003D");
	STATS("stats trailing truncation",
	      BEGIN_MARK "ZL1STEP-010-501! ZL1STEP-020-49", 0u,
	      "ZL1S-0400-010-010-001-0002A");
	STATS("stats truncated BEGIN",
	      "ZL1V4-BEGI ZL1STEP-001-510!", 0u,
	      "ZL1S-0000-000-001-001-0001B");
	expect_stats("stats binary NUL", nul_log, sizeof(nul_log) - 1, 0u,
		     "ZL1S-0400-002-002-001-0001D");
	expect_stats("stats binary NUL no BEGIN", nul_nobegin,
		     sizeof(nul_nobegin) - 1, 0u,
		     "ZL1S-0000-000-003-001-00012");
	expect_stats("stats NUL inside tag", nul_bad, sizeof(nul_bad) - 1, 0u,
		     "ZL1S-0400-000-000-000-0001B");
	/* reboot/halt messages after the first REBOOT in the last BEGIN */
	STATS("stats reboot both",
	      BEGIN_MARK "ZL1V4-REBOOT"
	      "reboot: Restarting system" "Reboot failed -- System halted",
	      0u, "ZL1S-6420-000-000-000-0004E");
	STATS("stats restart only",
	      BEGIN_MARK "ZL1V4-REBOOT" "reboot: Restarting system",
	      0u, "ZL1S-2420-000-000-000-00030");
	STATS("stats halt only",
	      BEGIN_MARK "ZL1V4-REBOOT" "Reboot failed -- System halted",
	      0u, "ZL1S-4420-000-000-000-00035");
	STATS("stats messages before REBOOT",
	      BEGIN_MARK "reboot: Restarting system"
	      "Reboot failed -- System halted" "ZL1V4-REBOOT",
	      0u, "ZL1S-0420-000-000-000-0004E");
	STATS("stats old BEGIN messages",
	      BEGIN_MARK "ZL1V4-REBOOT" "reboot: Restarting system"
	      "Reboot failed -- System halted" BEGIN_MARK,
	      0u, "ZL1S-0400-000-000-000-00059");
	STATS("stats messages without BEGIN",
	      "ZL1V4-REBOOT" "reboot: Restarting system"
	      "Reboot failed -- System halted",
	      0u, "ZL1S-0000-000-000-000-00043");
	STATS("stats truncated REBOOT tag",
	      BEGIN_MARK "ZL1V4-REBOO" "reboot: Restarting system",
	      0u, "ZL1S-0400-000-000-000-0002F");
	expect_stats("stats truncated halt text", reboot_tail,
		     sizeof(reboot_tail) - 2, 0u,
		     "ZL1S-2420-000-000-000-0004D");
	STATS("stats NUL between messages",
	      BEGIN_MARK "ZL1V4-REBOOT\0reboot: Restarting system"
	      "\0Reboot failed -- System halted",
	      0u, "ZL1S-6420-000-000-000-00050");
	expect_stats_cap();
#endif

	if (g_failures)
		printf("FAIL %d\n", g_failures);
	else
		printf("PASS\n");
	return g_failures ? 1 : 0;
}

#endif /* TEST_READER */
