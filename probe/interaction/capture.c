// SPDX-License-Identifier: Apache-2.0
/*
 * Hold-to-capture microphone level probe (raw sound/asound.h ioctls, no
 * third-party library).
 *
 * Build flavours:
 *   -DCAP_LIVE_MIC      real capture: 48 kHz mono S16_LE RW_INTERLEAVED,
 *                       period 960 x 4 periods, non blocking, opened only
 *                       after cap_route() reported success.
 *   (default)           no-op: cap_mic_poll() returns 0, no device is
 *                       touched and cap_route() is not referenced, so the
 *                       default build keeps its behaviour and link map.
 *   -DCAP_MIC_SELFTEST  synthetic device plus a self-test main():
 *     gcc -std=c11 -Wall -Wextra -Werror -DCAP_MIC_SELFTEST \
 *         probe/interaction/capture.c -o cap_mic_selftest
 *
 * Diagnostics: exactly one record per start, per clean stop and per
 * failure, only through /dev/kmsg and always in the fixed numeric shape
 *   capmic stage=%u periods=%u low=%u high=%u
 * stage 1 capture started, 2 stopped by release, 3 cap_route() failed
 * (periods then carries the failing control ordinal, i.e. -cap_route(), 0
 * when the code is not a negative ordinal), 4 open failed, 5 hw params,
 * 6 sw params, 7 prepare, 8 start, 9 read, 10 no samples for more than
 * one second.  periods/low/high describe the whole hold interval: periods
 * of audio drained plus the lowest and highest level seen.  Samples and
 * time series are never logged and nothing is ever stored or uploaded.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif

#include "capture.h"

#ifdef CAP_MIC_SELFTEST
#define CAP_MIC_FAKE 1
#else
#define CAP_MIC_FAKE 0
#endif

#if defined(CAP_LIVE_MIC) && !CAP_MIC_FAKE
#define CAP_MIC_LIVE 1
#else
#define CAP_MIC_LIVE 0
#endif

#if CAP_MIC_FAKE || CAP_MIC_LIVE

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>      /* snprintf only, nothing is ever written to a file */
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>

/* Fixed stream format: 48 kHz, mono, S16_LE, 20 ms period, 4 periods. */
#define CAP_MIC_DEV        "/dev/snd/pcmC0D0c"
#define CAP_MIC_KMSG       "/dev/kmsg"
#define CAP_MIC_RATE       48000u
#define CAP_MIC_CHANNELS   1u
#define CAP_MIC_PERIOD     960u
#define CAP_MIC_PERIODS    4u
#define CAP_MIC_BUFFER     (CAP_MIC_PERIOD * CAP_MIC_PERIODS)
#define CAP_MIC_SAMPLES    (CAP_MIC_PERIOD * CAP_MIC_CHANNELS)
#define CAP_MIC_BOUNDARY   (CAP_MIC_BUFFER * 2u)
#define CAP_MIC_STARVE_MS  1000ull

#define CAP_HW_MASK(hw, id) \
    (&(hw)->masks[(id) - SNDRV_PCM_HW_PARAM_FIRST_MASK])
#define CAP_HW_INTERVAL(hw, id) \
    (&(hw)->intervals[(id) - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL])

enum {
    CAP_STAGE_BEGIN = 1,     /* capture started */
    CAP_STAGE_STOP = 2,      /* released, device closed */
    CAP_STAGE_ROUTE = 3,     /* cap_route() failed */
    CAP_STAGE_OPEN = 4,      /* open() failed */
    CAP_STAGE_HW = 5,        /* HW_PARAMS failed */
    CAP_STAGE_SW = 6,        /* SW_PARAMS failed */
    CAP_STAGE_PREPARE = 7,   /* PREPARE failed */
    CAP_STAGE_START = 8,     /* START failed */
    CAP_STAGE_READ = 9,      /* read failed */
    CAP_STAGE_STARVED = 10,  /* no samples for more than one second */
};

enum { CAP_MIC_IDLE = 0, CAP_MIC_RUNNING = 1, CAP_MIC_FAILED = 2 };

static int cap_state = CAP_MIC_IDLE;
static int cap_fd = -1;
static int cap_last;
static int fresh;
int cap_mic_fresh(void) { return fresh; }
static int cap_route_code;
static unsigned int cap_frames;     /* frames drained this hold interval */
static unsigned int cap_low;        /* lowest level of the interval */
static unsigned int cap_high;       /* highest level of the interval */
static unsigned int cap_levels;     /* levels folded into low/high */
static unsigned long long cap_data_ms;   /* last time samples arrived */
static int16_t cap_buf[CAP_MIC_SAMPLES];

static void cap_mask_any(struct snd_mask *m)
{
    memset(m->bits, 0xff, sizeof(m->bits));
}

static void cap_mask_only(struct snd_mask *m, unsigned int val)
{
    memset(m->bits, 0, sizeof(m->bits));
    m->bits[val >> 5] |= 1u << (val & 31u);
}

static void cap_interval_any(struct snd_interval *i)
{
    i->min = 0;
    i->max = 0xffffffffu;
    i->openmin = 0;
    i->openmax = 0;
    i->integer = 0;
    i->empty = 0;
}

static void cap_interval_exact(struct snd_interval *i, unsigned int val)
{
    i->min = val;
    i->max = val;
    i->openmin = 0;
    i->openmax = 0;
    i->integer = 1;
    i->empty = 0;
}

/* Exact request: nothing is left for the kernel to guess. */
static void cap_fill_hw(struct snd_pcm_hw_params *hw)
{
    unsigned int id;

    memset(hw, 0, sizeof(*hw));
    for (id = SNDRV_PCM_HW_PARAM_FIRST_MASK;
         id <= SNDRV_PCM_HW_PARAM_LAST_MASK; id++)
        cap_mask_any(CAP_HW_MASK(hw, id));
    for (id = SNDRV_PCM_HW_PARAM_FIRST_INTERVAL;
         id <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL; id++)
        cap_interval_any(CAP_HW_INTERVAL(hw, id));

    cap_mask_only(CAP_HW_MASK(hw, SNDRV_PCM_HW_PARAM_ACCESS),
                  SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    cap_mask_only(CAP_HW_MASK(hw, SNDRV_PCM_HW_PARAM_FORMAT),
                  SNDRV_PCM_FORMAT_S16_LE);
    cap_mask_only(CAP_HW_MASK(hw, SNDRV_PCM_HW_PARAM_SUBFORMAT),
                  SNDRV_PCM_SUBFORMAT_STD);
    cap_interval_exact(CAP_HW_INTERVAL(hw, SNDRV_PCM_HW_PARAM_CHANNELS),
                       CAP_MIC_CHANNELS);
    cap_interval_exact(CAP_HW_INTERVAL(hw, SNDRV_PCM_HW_PARAM_RATE),
                       CAP_MIC_RATE);
    cap_interval_exact(CAP_HW_INTERVAL(hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE),
                       CAP_MIC_PERIOD);
    cap_interval_exact(CAP_HW_INTERVAL(hw, SNDRV_PCM_HW_PARAM_BUFFER_SIZE),
                       CAP_MIC_BUFFER);
    cap_interval_exact(CAP_HW_INTERVAL(hw, SNDRV_PCM_HW_PARAM_PERIODS),
                       CAP_MIC_PERIODS);

    hw->rmask = ~0u;
    hw->cmask = 0;
    hw->info = ~0u;
    hw->msbits = 0;
    hw->rate_num = 0;
    hw->rate_den = 0;
    hw->fifo_size = 0;
}

static void cap_fill_sw(struct snd_pcm_sw_params *sw)
{
    memset(sw, 0, sizeof(*sw));
    sw->tstamp_mode = 0;              /* no timestamping */
    sw->period_step = 1;
    sw->avail_min = CAP_MIC_PERIOD;   /* a full period, then read */
    sw->start_threshold = 1;
    sw->stop_threshold = CAP_MIC_BOUNDARY;
    sw->silence_threshold = 0;
    sw->silence_size = 0;
    sw->boundary = CAP_MIC_BOUNDARY;
}

/* Integer square root, exact over the whole unsigned range. */
static unsigned int cap_isqrt(unsigned int v)
{
    unsigned int res = 0;
    unsigned int bit = 1u << 30;

    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

/*
 * Mean absolute value -> 0..255 with a square-root law, i.e.
 * 255 * sqrt(mean / 32768) == sqrt(mean * 255^2 / 2^15).  mean <= 32768, so
 * mean * 65025 <= 2130706432 still fits in 32 bits; the result never exceeds
 * 255.  Pure integer arithmetic, no floating point.
 */
static int cap_level_from(unsigned int sum, unsigned int count)
{
    unsigned int mean;

    if (count == 0)
        return 0;
    mean = sum / count + (sum % count != 0);
    if (mean > 32768u)
        mean = 32768u;
    return (int)cap_isqrt((mean * 65025u) >> 15);
}

static unsigned int cap_periods(void)
{
    return cap_frames / CAP_MIC_PERIOD;
}

static void cap_note_level(int level)
{
    unsigned int v = (unsigned int)level;

    if (cap_levels == 0) {
        cap_low = v;
        cap_high = v;
    } else {
        if (v < cap_low)
            cap_low = v;
        if (v > cap_high)
            cap_high = v;
    }
    cap_levels++;
}

/* Failing control ordinal carried by a negative cap_route() code. */
static unsigned int cap_route_ordinal(void)
{
    unsigned int code = (unsigned int)cap_route_code;

    return cap_route_code < 0 ? (0u - code) : 0u;
}

static int cap_starved(unsigned long long now, unsigned long long since)
{
    return now > since && now - since > CAP_MIC_STARVE_MS;
}

/* Drop every per-interval value; called on release and before a new hold. */
static void cap_reset(void)
{
    memset(cap_buf, 0, sizeof(cap_buf));
    cap_state = CAP_MIC_IDLE;
    cap_last = 0;
    cap_route_code = 0;
    cap_frames = 0;
    cap_low = 0;
    cap_high = 0;
    cap_levels = 0;
}

static int cap_log_line(char *line, size_t size, unsigned int stage,
                        unsigned int periods, unsigned int low,
                        unsigned int high)
{
    return snprintf(line, size, "capmic stage=%u periods=%u low=%u high=%u\n",
                    stage, periods, low, high);
}

#if CAP_MIC_LIVE

extern int cap_route(void);

static unsigned long long cap_now_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return ~0ull;
    return (unsigned long long)ts.tv_sec * 1000ull +
           (unsigned long long)(ts.tv_nsec / 1000000l);
}

/* Fixed numeric statistics, /dev/kmsg only, never blocking. */
static void cap_log(unsigned int stage, unsigned int periods,
                    unsigned int low, unsigned int high)
{
    char line[96];
    int len = cap_log_line(line, sizeof(line), stage, periods, low, high);
    int fd;

    if (len <= 0)
        return;
    if ((size_t)len >= sizeof(line))
        len = (int)sizeof(line) - 1;
    fd = open(CAP_MIC_KMSG, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return;
    ssize_t sent = write(fd, line, (size_t)len);
    (void)sent; /* Diagnostics are best effort and must never delay capture. */
    (void)close(fd);
}

static int cap_open(unsigned int *stage)
{
    struct snd_pcm_hw_params hw;
    struct snd_pcm_sw_params sw;
    int fd;

    cap_route_code = cap_route();
    if (cap_route_code != 0) {
        *stage = CAP_STAGE_ROUTE;
        return -1;
    }

    fd = open(CAP_MIC_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        *stage = CAP_STAGE_OPEN;
        return -1;
    }

    cap_fill_hw(&hw);
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) < 0) {
        *stage = CAP_STAGE_HW;
        goto fail;
    }

    cap_fill_sw(&sw);
    if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) {
        *stage = CAP_STAGE_SW;
        goto fail;
    }

    if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE, 0) < 0) {
        *stage = CAP_STAGE_PREPARE;
        goto fail;
    }
    if (ioctl(fd, SNDRV_PCM_IOCTL_START, 0) < 0) {
        *stage = CAP_STAGE_START;
        goto fail;
    }

    return fd;

fail:
    (void)close(fd);
    return -1;
}

/* frames read, 0 when nothing is pending, -1 on a fatal stream error. */
static int cap_read(int16_t *buf, unsigned int frames)
{
    size_t bytes = (size_t)frames * CAP_MIC_CHANNELS * sizeof(int16_t);
    ssize_t n = read(cap_fd, buf, bytes);

    if (n < 0) {
        if (errno == EAGAIN || errno == EINTR)
            return 0;
        return -1;
    }
    return (int)((size_t)n / (CAP_MIC_CHANNELS * sizeof(int16_t)));
}

static void cap_close(void)
{
    if (cap_fd >= 0) {
        (void)ioctl(cap_fd, SNDRV_PCM_IOCTL_DROP, 0);
        (void)close(cap_fd);
        cap_fd = -1;
    }
}

#else /* CAP_MIC_FAKE: synthesized samples instead of a device */

static int fake_amp;                  /* magnitude of every sample */
static int fake_data = 1;             /* 0: reads report "nothing pending" */
static unsigned int fake_open_stage;  /* 0: succeed, else fail with it */
static int fake_route_code;
static int fake_read_fail;
static unsigned int fake_opens;
static unsigned int fake_reads;
static unsigned int fake_closes;
static unsigned int fake_logs;
static unsigned long long fake_ms;
static char fake_log[96];

static unsigned long long cap_now_ms(void)
{
    return fake_ms;
}

static void cap_log(unsigned int stage, unsigned int periods,
                    unsigned int low, unsigned int high)
{
    if (cap_log_line(fake_log, sizeof(fake_log), stage, periods, low,
                     high) <= 0)
        fake_log[0] = '\0';
    fake_logs++;
}

static int cap_open(unsigned int *stage)
{
    fake_opens++;
    if (fake_open_stage) {
        *stage = fake_open_stage;
        if (fake_open_stage == CAP_STAGE_ROUTE)
            cap_route_code = fake_route_code;
        return -1;
    }
    return 3;
}

static int cap_read(int16_t *buf, unsigned int frames)
{
    unsigned int i, n;

    fake_reads++;
    if (fake_read_fail)
        return -1;
    if (!fake_data)
        return 0;
    n = frames * CAP_MIC_CHANNELS;
    for (i = 0; i < n; i++)
        buf[i] = (int16_t)((i & 1u) ? -fake_amp : fake_amp);
    return (int)frames;
}

static void cap_close(void)
{
    if (cap_fd >= 0) {
        fake_closes++;
        cap_fd = -1;
    }
}

#endif /* CAP_MIC_LIVE */

int cap_mic_poll(int held)
{
    unsigned int i, sum, count;
    fresh = 0;

    if (!held) {
        if (cap_state == CAP_MIC_RUNNING)
            cap_log(CAP_STAGE_STOP, cap_periods(), cap_low, cap_high);
        cap_close();
        cap_reset();
        return 0;
    }
    if (cap_state == CAP_MIC_FAILED)
        return -1;              /* latched: no retry until release */
    if (cap_state == CAP_MIC_IDLE) {
        unsigned int stage = 0;

        cap_reset();            /* a new hold interval starts clean */
        cap_fd = cap_open(&stage);
        if (cap_fd < 0) {
            cap_state = CAP_MIC_FAILED;
            cap_log(stage, stage == CAP_STAGE_ROUTE ? cap_route_ordinal() : 0u,
                    0u, 0u);
            return -1;
        }
        cap_state = CAP_MIC_RUNNING;
        cap_data_ms = cap_now_ms();
        cap_log(CAP_STAGE_BEGIN, 0u, 0u, 0u);
    }

    /* Drain at most the whole ring buffer, never blocking. */
    sum = 0;
    count = 0;
    for (i = 0; i < CAP_MIC_PERIODS; i++) {
        unsigned int n, k;
        int got;

        memset(cap_buf, 0, sizeof(cap_buf));   /* never reuse stale samples */
        got = cap_read(cap_buf, CAP_MIC_PERIOD);
        if (got < 0) {
            cap_close();
            cap_state = CAP_MIC_FAILED;
            cap_log(CAP_STAGE_READ, cap_periods(), cap_low, cap_high);
            return -1;
        }
        if (got == 0)
            break;
        n = (unsigned int)got * CAP_MIC_CHANNELS;
        if (n > CAP_MIC_SAMPLES)
            n = CAP_MIC_SAMPLES;
        for (k = 0; k < n; k++) {
            int v = cap_buf[k];
            sum += (unsigned int)(v < 0 ? -v : v);
        }
        count += n;
        cap_frames += (unsigned int)got;
        memset(cap_buf, 0, sizeof(cap_buf));   /* drop the samples at once */
    }

    unsigned long long now = cap_now_ms();
    if (cap_data_ms == ~0ull || now == ~0ull || now < cap_data_ms ||
        (!count && cap_starved(now, cap_data_ms))) {
        cap_close();
        cap_state = CAP_MIC_FAILED;
        cap_log(CAP_STAGE_STARVED, cap_periods(), cap_low, cap_high);
        return -1;
    }
    if (count) {
        fresh = 1;
        cap_last = cap_level_from(sum, count);
        cap_note_level(cap_last);
        cap_data_ms = now;
    }
    return cap_last;
}

#if CAP_MIC_FAKE

static int cap_mask_single(const struct snd_mask *m, unsigned int val)
{
    size_t i;

    for (i = 0; i < sizeof(m->bits) / sizeof(m->bits[0]); i++) {
        unsigned int want = (i == (size_t)(val >> 5)) ? (1u << (val & 31u)) : 0u;
        if (m->bits[i] != want)
            return 0;
    }
    return 1;
}

static int cap_interval_exact_is(const struct snd_interval *i, unsigned int val)
{
    return i->min == val && i->max == val && i->integer && !i->openmin &&
           !i->openmax && !i->empty;
}

static int cap_buf_is_zero(void)
{
    unsigned int i;

    for (i = 0; i < CAP_MIC_SAMPLES; i++)
        if (cap_buf[i] != 0)
            return 0;
    return 1;
}

static int cap_log_is(const char *want)
{
    return strcmp(fake_log, want) == 0;
}

static void fake_clear(void)
{
    fake_opens = 0;
    fake_reads = 0;
    fake_closes = 0;
    fake_logs = 0;
    fake_log[0] = '\0';
}

#define CAP_CHECK(cond, what)                          \
    do {                                               \
        if (!(cond)) {                                 \
            fprintf(stderr, "FAIL: %s\n", (what));     \
            return 1;                                  \
        }                                              \
    } while (0)

int main(void)
{
    struct snd_pcm_hw_params hw;
    struct snd_pcm_sw_params sw;
    char want[96];
    unsigned int amp, stage;
    int level, prev;

    cap_fill_hw(&hw);
    CAP_CHECK(cap_mask_single(CAP_HW_MASK(&hw, SNDRV_PCM_HW_PARAM_ACCESS),
                              SNDRV_PCM_ACCESS_RW_INTERLEAVED), "access");
    CAP_CHECK(cap_mask_single(CAP_HW_MASK(&hw, SNDRV_PCM_HW_PARAM_FORMAT),
                              SNDRV_PCM_FORMAT_S16_LE), "format");
    CAP_CHECK(cap_mask_single(CAP_HW_MASK(&hw, SNDRV_PCM_HW_PARAM_SUBFORMAT),
                              SNDRV_PCM_SUBFORMAT_STD), "subformat");
    CAP_CHECK(cap_interval_exact_is(CAP_HW_INTERVAL(&hw, SNDRV_PCM_HW_PARAM_CHANNELS),
                                    CAP_MIC_CHANNELS), "channels");
    CAP_CHECK(cap_interval_exact_is(CAP_HW_INTERVAL(&hw, SNDRV_PCM_HW_PARAM_RATE),
                                    CAP_MIC_RATE), "rate");
    CAP_CHECK(cap_interval_exact_is(CAP_HW_INTERVAL(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE),
                                    CAP_MIC_PERIOD), "period size");
    CAP_CHECK(cap_interval_exact_is(CAP_HW_INTERVAL(&hw, SNDRV_PCM_HW_PARAM_BUFFER_SIZE),
                                    CAP_MIC_BUFFER), "buffer size");
    CAP_CHECK(cap_interval_exact_is(CAP_HW_INTERVAL(&hw, SNDRV_PCM_HW_PARAM_PERIODS),
                                    CAP_MIC_PERIODS), "periods");

    cap_fill_sw(&sw);
    CAP_CHECK(sw.avail_min == CAP_MIC_PERIOD, "sw avail_min");
    CAP_CHECK(sw.period_step <= sw.avail_min, "sw period_step");
    CAP_CHECK(sw.start_threshold <= sw.stop_threshold, "sw thresholds");
    CAP_CHECK(sw.stop_threshold <= sw.boundary, "sw boundary");
    CAP_CHECK(sw.boundary >= CAP_MIC_BUFFER, "sw boundary size");

    /* level law: silence, quiet, loud, full scale, no samples */
    CAP_CHECK(cap_level_from(0u, 1000u) == 0, "level silence");
    CAP_CHECK(cap_level_from(1000u, 0u) == 0, "level no samples");
    CAP_CHECK(cap_level_from(256u * 1000u, 1000u) == 22, "level very quiet");
    CAP_CHECK(cap_level_from(1024u * 1000u, 1000u) == 45, "level quiet");
    CAP_CHECK(cap_level_from(8192u * 1000u, 1000u) == 127, "level quarter");
    CAP_CHECK(cap_level_from(32768u * 1000u, 1000u) == 255, "level full scale");

    prev = 0;
    for (amp = 0; amp <= 32768u; amp += 16u) {
        level = cap_level_from(amp, 1u);
        CAP_CHECK(level >= prev && level <= 255, "level monotonic");
        prev = level;
    }

    /* start and stop records, silence level, samples wiped after use */
    fake_amp = 0;
    fake_data = 1;
    fake_open_stage = 0;
    fake_read_fail = 0;
    fake_route_code = 0;
    fake_ms = 0;
    fake_clear();

    CAP_CHECK(cap_mic_poll(0) == 0, "release before start");
    CAP_CHECK(fake_logs == 0 && fake_opens == 0, "idle holds no record");
    CAP_CHECK(cap_mic_poll(1) == 0, "silence level");
    CAP_CHECK(fake_opens == 1, "opened once");
    CAP_CHECK(fake_reads == CAP_MIC_PERIODS, "drain bounded");
    CAP_CHECK(cap_buf_is_zero(), "samples wiped after the round");
    CAP_CHECK(fake_logs == 1 &&
              cap_log_is("capmic stage=1 periods=0 low=0 high=0\n"),
              "start record");
    CAP_CHECK(cap_mic_poll(0) == 0, "release");
    CAP_CHECK(fake_logs == 2 &&
              cap_log_is("capmic stage=2 periods=4 low=0 high=0\n"),
              "stop record");

    /* lowest and highest level of one whole hold interval */
    fake_amp = 8192;
    fake_clear();
    CAP_CHECK(cap_mic_poll(1) == 127, "quarter level");
    CAP_CHECK(cap_mic_poll(1) == 127, "quarter level again");
    fake_amp = 32768;
    CAP_CHECK(cap_mic_poll(1) == 255, "full scale level");
    CAP_CHECK(fake_opens == 1, "no reopen while held");
    CAP_CHECK(cap_mic_poll(0) == 0, "release");
    CAP_CHECK(fake_logs == 2 &&
              cap_log_is("capmic stage=2 periods=12 low=127 high=255\n"),
              "interval low/high record");

    /* nothing pending keeps the level, then starves after one second */
    fake_data = 0;
    fake_amp = 0;
    fake_ms = 5000;
    fake_clear();
    CAP_CHECK(cap_mic_poll(1) == 0, "level kept while idle");
    CAP_CHECK(fake_logs == 1 && cap_log_is("capmic stage=1 periods=0 low=0 high=0\n"),
              "start record while idle");
    fake_ms = 5500;
    CAP_CHECK(cap_mic_poll(1) == 0, "no starvation before one second");
    CAP_CHECK(fake_logs == 1, "no record before one second");
    fake_ms = 6100;
    CAP_CHECK(cap_mic_poll(1) == -1, "starvation error");
    CAP_CHECK(fake_closes == 1, "closed on starvation");
    CAP_CHECK(fake_logs == 2 &&
              cap_log_is("capmic stage=10 periods=0 low=0 high=0\n"),
              "starvation record");
    CAP_CHECK(cap_mic_poll(1) == -1, "starvation latched");
    CAP_CHECK(fake_logs == 2 && fake_opens == 1, "no retry while held");
    CAP_CHECK(cap_mic_poll(0) == 0, "release clears starvation");
    CAP_CHECK(fake_logs == 2, "failure has no stop record");

    /* read failure */
    fake_data = 1;
    fake_read_fail = 1;
    fake_ms = 0;
    fake_clear();
    CAP_CHECK(cap_mic_poll(1) == -1, "read error");
    CAP_CHECK(fake_closes == 1, "closed on read error");
    CAP_CHECK(fake_logs == 2 &&
              cap_log_is("capmic stage=9 periods=0 low=0 high=0\n"),
              "read record");
    CAP_CHECK(cap_mic_poll(1) == -1, "read error latched");
    CAP_CHECK(fake_logs == 2 && fake_opens == 1, "no retry after read error");
    CAP_CHECK(cap_mic_poll(0) == 0, "release clears read error");

    /* route failure carries the failing control ordinal */
    fake_read_fail = 0;
    fake_open_stage = CAP_STAGE_ROUTE;
    fake_route_code = -4;
    fake_clear();
    CAP_CHECK(cap_mic_poll(1) == -1, "route error");
    CAP_CHECK(fake_logs == 1 &&
              cap_log_is("capmic stage=3 periods=4 low=0 high=0\n"),
              "route record");
    CAP_CHECK(cap_mic_poll(1) == -1, "route error latched");
    CAP_CHECK(fake_opens == 1, "no retry after route error");
    CAP_CHECK(cap_mic_poll(0) == 0, "release clears route error");

    /* every remaining open stage keeps its own code */
    for (stage = CAP_STAGE_OPEN; stage <= CAP_STAGE_START; stage++) {
        fake_open_stage = stage;
        fake_clear();
        CAP_CHECK(cap_mic_poll(1) == -1, "open stage error");
        (void)snprintf(want, sizeof(want),
                       "capmic stage=%u periods=0 low=0 high=0\n", stage);
        CAP_CHECK(fake_logs == 1 && cap_log_is(want), "open stage record");
        CAP_CHECK(cap_mic_poll(0) == 0, "release after open stage");
    }

    fake_open_stage = 0;
    fake_route_code = 0;
    fake_amp = 1024;
    fake_clear();
    CAP_CHECK(cap_mic_poll(1) == 45, "recovered after failures");
    CAP_CHECK(cap_mic_poll(0) == 0, "final release");

    printf("cap_mic_selftest: ok\n");
    return 0;
}

#endif /* CAP_MIC_FAKE */

#else /* !CAP_MIC_FAKE && !CAP_MIC_LIVE: feature off, keep the default build */

int cap_mic_fresh(void) { return 0; }

int cap_mic_poll(int held)
{
    (void)held;
    return 0;
}

#endif
