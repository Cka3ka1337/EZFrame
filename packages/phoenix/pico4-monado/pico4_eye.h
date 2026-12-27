// Copyright 2026, overpressure contributors.
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  Where the eyes are in the headset's body (IMU) frame: x up, y left, z back, metres.
 *
 * It decides how the view moves when the head turns: a nod about the neck lifts and lowers it. The numbers are
 * PICO OS's: its tracking service (libSlamTools.pxr.so) takes them from /system/etc/pvr/config/config_head.txt, whose
 * first line, "-0.05057 -0.01874 0.04309", leads from the IMU to between the eyes (right, up, back, metres); the
 * second is its neck model. $HOME/.config/pico4-eye ("DOWN BACK", mm from the IMU, 0 to 120) overrides them and is
 * looked at once a second, so that the wearer can tune it while nodding.
 *
 * @ingroup drv_pico4
 */
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define PICO4_EYE_DOWN_UM 18740
#define PICO4_EYE_BACK_UM 43090
#define PICO4_EYE_LEFT 0.05057f

static inline void
pico4_eye_in_body(float out[3])
{
	static int64_t next_ns = 0;
	static int down = PICO4_EYE_DOWN_UM, back = PICO4_EYE_BACK_UM;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	const int64_t now = (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
	if (now >= __atomic_load_n(&next_ns, __ATOMIC_ACQUIRE)) {
		__atomic_store_n(&next_ns, now + 1000000000, __ATOMIC_RELEASE);
		int d = PICO4_EYE_DOWN_UM, b = PICO4_EYE_BACK_UM;
		float vd, vb;
		const char *home = getenv("HOME");
		char path[512];
		snprintf(path, sizeof(path), "%s/.config/pico4-eye", home != NULL ? home : "/home/steamos");
		FILE *f = fopen(path, "re");
		if (f != NULL) {
			if (fscanf(f, "%f %f", &vd, &vb) == 2 && vd >= 0 && vd <= 120 && vb >= 0 && vb <= 120) {
				d = (int)(vd * 1000);
				b = (int)(vb * 1000);
			}
			fclose(f);
		}
		__atomic_store_n(&down, d, __ATOMIC_RELEASE);
		__atomic_store_n(&back, b, __ATOMIC_RELEASE);
	}
	out[0] = -(float)__atomic_load_n(&down, __ATOMIC_ACQUIRE) / 1e6f;
	out[1] = PICO4_EYE_LEFT;
	out[2] = (float)__atomic_load_n(&back, __ATOMIC_ACQUIRE) / 1e6f;
}
