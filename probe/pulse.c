/* SPDX-License-Identifier: Apache-2.0 */

static unsigned char capsule_pulse(int x, int y, unsigned int frame)
{
    static const int centers_x[3] = {480, 540, 600};
    static const int center_y = 1240;
    static const int radius = 12;
    unsigned int active = frame % 3u;
    int i;

    for (i = 0; i < 3; ++i) {
        int dx;
        int dy;

        /*
         * Reject out-of-range coordinates before subtracting so that any
         * int value, including INT_MIN and INT_MAX, is handled safely.
         */
        if (x < centers_x[i] - radius || x > centers_x[i] + radius ||
            y < center_y - radius || y > center_y + radius)
            continue;

        dx = x - centers_x[i];
        dy = y - center_y;
        if (dx * dx + dy * dy <= radius * radius)
            return (unsigned int)i == active ? 255u : 60u;
    }

    return 0u;
}

#ifndef __KERNEL__
#include <limits.h>
#include <stdio.h>

static int expect(int condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        return 0;
    }
    return 1;
}

int main(void)
{
    static const int centers_x[3] = {480, 540, 600};
    const int center_y = 1240;
    unsigned int frame;
    int i;
    int ok = 1;

    /* Three frames and wraparound: exactly one 255, the other two 60. */
    for (frame = 0; frame < 6u; ++frame) {
        for (i = 0; i < 3; ++i) {
            unsigned char expected =
                (unsigned int)i == frame % 3u ? 255u : 60u;

            ok &= expect(capsule_pulse(centers_x[i], center_y, frame) ==
                             expected,
                         "three-frame activation cycle");
        }
    }

    /* Black background and circle boundaries (radius 12 inclusive). */
    ok &= expect(capsule_pulse(0, 0, 0) == 0u, "black background");
    ok &= expect(capsule_pulse(492, 1240, 0) == 255u,
                 "active circle right boundary");
    ok &= expect(capsule_pulse(480, 1228, 0) == 255u,
                 "active circle top boundary");
    ok &= expect(capsule_pulse(493, 1240, 0) == 0u,
                 "outside active circle right");
    ok &= expect(capsule_pulse(480, 1253, 0) == 0u,
                 "outside active circle bottom");
    ok &= expect(capsule_pulse(492, 1252, 0) == 0u,
                 "outside circle corner");
    ok &= expect(capsule_pulse(552, 1240, 0) == 60u,
                 "inactive circle right boundary");
    ok &= expect(capsule_pulse(553, 1240, 0) == 0u,
                 "outside inactive circle right");
    ok &= expect(capsule_pulse(612, 1240, 2) == 255u,
                 "third circle right boundary");
    ok &= expect(capsule_pulse(613, 1240, 2) == 0u,
                 "outside third circle right");

    /* Extreme coordinates and frame values. */
    ok &= expect(capsule_pulse(INT_MIN, INT_MIN, UINT_MAX) == 0u,
                 "INT_MIN coordinates");
    ok &= expect(capsule_pulse(INT_MAX, INT_MAX, UINT_MAX) == 0u,
                 "INT_MAX coordinates");
    ok &= expect(capsule_pulse(INT_MIN, 1240, 0u) == 0u,
                 "INT_MIN x with center y");
    ok &= expect(capsule_pulse(480, INT_MAX, 0u) == 0u,
                 "center x with INT_MAX y");
    ok &= expect(capsule_pulse(INT_MAX, INT_MIN, UINT_MAX) == 0u,
                 "mixed extreme coordinates");
    ok &= expect(capsule_pulse(480, 1240, UINT_MAX) == 255u,
                 "UINT_MAX frame activates first circle");
    ok &= expect(capsule_pulse(600, 1240, UINT_MAX - 1u) == 255u,
                 "UINT_MAX - 1 frame activates third circle");

    if (!ok)
        return 1;

    puts("OK");
    return 0;
}
#endif
