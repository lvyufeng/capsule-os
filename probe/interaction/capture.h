// SPDX-License-Identifier: Apache-2.0
/*
 * Hold-to-capture microphone level probe.
 *
 * int cap_mic_poll(int held);
 *   held != 0  open the capture device on first use (cap_route() first),
 *              then drain whatever audio is pending without blocking and
 *              return the current level 0..255.  The level is the integer
 *              mean absolute sample value compressed with an integer square
 *              root, so quiet speech stays visible.  Samples are wiped as
 *              soon as they have been folded into the level.  When no audio
 *              is pending the previous level is returned; after more than
 *              one second without any sample the device is stopped, -1 is
 *              returned and, like for any other failure, nothing is retried
 *              until the button is released.
 *   held == 0  stop and close the device synchronously, clear every buffer
 *              and counter and return 0.
 *
 * Call it once per UI loop iteration.  It is single threaded, never blocks,
 * never saves a file and never uploads anything.
 *
 * Diagnostics go to /dev/kmsg only, one record per start, per clean stop and
 * per failure, always in the fixed numeric shape
 *   capmic stage=%u periods=%u low=%u high=%u
 * with stage 1 start, 2 stop, 3 cap_route() failed (periods then carries the
 * failing control ordinal, i.e. -cap_route(), 0 when the code is not a
 * negative ordinal), 4 open failed, 5 hw params, 6 sw params, 7 prepare,
 * 8 start, 9 read, 10 no samples for more than one second.  periods/low/high
 * describe the whole hold interval: periods of audio drained and the lowest
 * and highest level seen.  Samples and time series are never logged.
 *
 * The real backend is compiled only when CAP_LIVE_MIC is defined; without
 * it cap_mic_poll() is a no-op returning 0, so the default build keeps its
 * behaviour and its link map.  Building capture.c with -DCAP_MIC_SELFTEST
 * replaces the device by synthesized samples and adds a self-test main().
 */
#ifndef CAPTURE_H
#define CAPTURE_H

int cap_mic_poll(int held);
int cap_mic_fresh(void);

#endif /* CAPTURE_H */
