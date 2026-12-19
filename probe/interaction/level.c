/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Small C11 16-bit PCM level meter.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License version 2 only.
 */

#include <stddef.h>
#include <stdint.h>

#define CAP_LEVEL_MAX_SAMPLES 65536u
#define CAP_LEVEL_FULL_SCALE  32768u
#define CAP_LEVEL_RANGE       1000u

static unsigned cap_level(const int16_t *pcm, size_t count)
{
    uint64_t sum = 0;
    uint64_t scale;

    if (pcm == NULL || count == 0u || count > CAP_LEVEL_MAX_SAMPLES)
        return 0u;

    for (size_t i = 0; i < count; ++i) {
        int32_t sample = pcm[i];
        sum += (uint64_t)(sample < 0 ? -sample : sample);
    }

    scale = (uint64_t)count * CAP_LEVEL_FULL_SCALE;
    return (unsigned)((sum * CAP_LEVEL_RANGE + scale / 2u) / scale);
}

#ifndef CAP_EMBED
#include <stdio.h>

static int cap_level_selftest(void)
{
    static int16_t samples[CAP_LEVEL_MAX_SAMPLES];
    const int16_t extremes[2] = { INT16_MIN, INT16_MAX };
    const int16_t mixed[4] = { INT16_MIN, INT16_MAX, 0, 0 };

    /* Invalid inputs and the count limits. */
    if (cap_level(NULL, 0u) != 0u || cap_level(NULL, 1u) != 0u)
        return 0;
    if (cap_level(extremes, 0u) != 0u)
        return 0;
    if (cap_level(extremes, CAP_LEVEL_MAX_SAMPLES + 1u) != 0u)
        return 0;

    /* Extreme input values and channel mixing. */
    if (cap_level(&extremes[0], 1u) != 1000u ||
        cap_level(&extremes[1], 1u) != 1000u)
        return 0;
    if (cap_level(extremes, 2u) != 1000u)
        return 0;
    if (cap_level(mixed, 4u) != 500u)
        return 0;

    /* Rounding: truncation cutoff and tie handled by rounding up. */
    samples[0] = 16;
    if (cap_level(samples, 1u) != 0u)
        return 0;
    samples[0] = 17;
    if (cap_level(samples, 1u) != 1u)
        return 0;
    samples[0] = 2048;
    if (cap_level(samples, 1u) != 63u)
        return 0;
    samples[0] = -2048;
    if (cap_level(samples, 1u) != 63u)
        return 0;

    /* The largest accepted count must still be processed. */
    for (size_t i = 0; i < CAP_LEVEL_MAX_SAMPLES; ++i)
        samples[i] = INT16_MIN;
    if (cap_level(samples, CAP_LEVEL_MAX_SAMPLES) != 1000u)
        return 0;
    for (size_t i = 0; i < CAP_LEVEL_MAX_SAMPLES; ++i)
        samples[i] = 0;
    if (cap_level(samples, CAP_LEVEL_MAX_SAMPLES) != 0u)
        return 0;

    return 1;
}

int main(void)
{
    if (!cap_level_selftest()) {
        fputs("FAIL\n", stderr);
        return 1;
    }

    puts("OK");
    return 0;
}
#endif
