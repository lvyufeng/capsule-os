// SPDX-License-Identifier: GPL-2.0-only
/*
 * Linear axis mapping helper for Linux arm64 6.18.
 *
 * Maps the driver closed interval [lo, hi] onto [0, pixels - 1],
 * rounding to nearest and clamping out-of-range inputs.
 */
static int cap_axis(int v, int lo, int hi, int pixels)
{
	long long span, num, out;

	if (hi <= lo || pixels <= 0)
		return -1;

	if (v < lo)
		v = lo;
	else if (v > hi)
		v = hi;

	span = (long long)hi - lo;
	num = ((long long)v - lo) * (pixels - 1);
	out = (num + span / 2) / span;
	if (out > pixels - 1)
		out = pixels - 1;
	return (int)out;
}

#ifndef __KERNEL__
#include <limits.h>
#include <stdio.h>

static int failed;

static void expect(const char *name, int v, int lo, int hi, int pixels,
		   int want)
{
	int got = cap_axis(v, lo, hi, pixels);

	if (got != want) {
		printf("FAIL %s: got %d want %d\n", name, got, want);
		failed = 1;
	}
}

int main(void)
{
	/* Extremes and overflow resistance. */
	expect("extreme lo", INT_MIN, INT_MIN, INT_MAX, 101, 0);
	expect("extreme hi", INT_MAX, INT_MIN, INT_MAX, 101, 100);
	expect("extreme mid", 0, INT_MIN, INT_MAX, 101, 50);
	expect("wide pixels lo", INT_MIN, INT_MIN, INT_MAX, INT_MAX, 0);
	expect("wide pixels hi", INT_MAX, INT_MIN, INT_MAX, INT_MAX,
	       INT_MAX - 1);

	/* Non-zero (and negative) origins. */
	expect("origin lo", 100, 100, 200, 11, 0);
	expect("origin hi", 200, 100, 200, 11, 10);
	expect("origin mid", 150, 100, 200, 11, 5);
	expect("round half up", 155, 100, 200, 11, 6);
	expect("round down", 154, 100, 200, 11, 5);
	expect("clamp low", 99, 100, 200, 11, 0);
	expect("clamp high", 201, 100, 200, 11, 10);
	expect("negative origin lo", -100, -100, 100, 5, 0);
	expect("negative origin mid", 0, -100, 100, 5, 2);
	expect("negative origin hi", 100, -100, 100, 5, 4);

	/* 1080 and 1920 endpoints and midpoint. */
	expect("1080->1920 lo", 0, 0, 1080, 1920, 0);
	expect("1080->1920 mid", 540, 0, 1080, 1920, 960);
	expect("1080->1920 hi", 1080, 0, 1080, 1920, 1919);
	expect("1920->1080 lo", 0, 0, 1920, 1080, 0);
	expect("1920->1080 mid", 960, 0, 1920, 1080, 540);
	expect("1920->1080 hi", 1920, 0, 1920, 1080, 1079);
	expect("1080->1080 lo", 0, 0, 1080, 1080, 0);
	expect("1080->1080 mid", 540, 0, 1080, 1080, 540);
	expect("1080->1080 hi", 1080, 0, 1080, 1080, 1079);
	expect("1920->1920 lo", 0, 0, 1920, 1920, 0);
	expect("1920->1920 mid", 960, 0, 1920, 1920, 960);
	expect("1920->1920 hi", 1920, 0, 1920, 1920, 1919);

	/* Invalid ranges. */
	expect("zero span", 5, 10, 10, 100, -1);
	expect("reversed span", 5, 20, 10, 100, -1);
	expect("extreme reversed", 5, INT_MAX, INT_MIN, 100, -1);
	expect("zero pixels", 5, 0, 10, 0, -1);
	expect("negative pixels", 5, 0, 10, -5, -1);

	if (failed)
		return 1;
	printf("OK\n");
	return 0;
}
#endif
