// Copyright 2026, overpressure contributors.
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  Threads that only pass sensor data on, ahead of the game's.
 * @ingroup drv_pico4
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

//! As far as SteamOS lets a user's programs go (its limit is 28, that is nice -8).
#define PICO4_EAGER_NICE -8
//! The shortest slice the scheduler takes: a thread that asks for less at a time runs sooner.
#define PICO4_EAGER_SLICE_NS 100000

/*!
 * The calling thread works for microseconds, a thousand times a second, and each of its waits for a
 * core adds to the age of a pose. With VRChat on every core the head sensor's samples came more than
 * 3 ms apart two to four times a second; ahead of the ordinary threads, and with a short slice, less
 * than once, the same as with a real-time priority. Its own threads, if it starts any, are ordinary
 * ones. False if the system lets it have neither.
 */
static inline bool
pico4_thread_eager(void)
{
	struct rlimit limit;
	int nice = 0;
	if (getrlimit(RLIMIT_NICE, &limit) == 0) {
		if (limit.rlim_cur < limit.rlim_max) {
			limit.rlim_cur = limit.rlim_max;
			if (setrlimit(RLIMIT_NICE, &limit) != 0) {
				(void)getrlimit(RLIMIT_NICE, &limit);
			}
		}
		// The limit counts from 1, nice 19, to 40, nice -20.
		nice = limit.rlim_cur == RLIM_INFINITY || limit.rlim_cur >= 40 ? -20 : 20 - (int)limit.rlim_cur;
		nice = nice < PICO4_EAGER_NICE ? PICO4_EAGER_NICE : nice > 0 ? 0 : nice;
	}
	struct // the kernel's sched_attr, which not every libc has
	{
		uint32_t size, policy;
		uint64_t flags;
		int32_t nice;
		uint32_t priority;
		uint64_t runtime, deadline, period;
	} attr;
	memset(&attr, 0, sizeof(attr));
	attr.size = sizeof(attr);
	attr.flags = 1; // SCHED_FLAG_RESET_ON_FORK
	attr.nice = nice;
	attr.runtime = PICO4_EAGER_SLICE_NS;
	if (syscall(SYS_sched_setattr, 0, &attr, 0) == 0) {
		return true;
	}
	attr.nice = 0;
	return syscall(SYS_sched_setattr, 0, &attr, 0) == 0;
}

#ifdef __cplusplus
}
#endif
