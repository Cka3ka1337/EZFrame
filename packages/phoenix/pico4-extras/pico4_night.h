// Copyright 2026, overpressure contributors.
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  Shared memory between pico-night and the PICO 4 driver: night vision in SteamVR's room view.
 *
 * pico-night (pico4-extras) draws the room from the four tracking cameras, which see in the dark, as the
 * RGB camera would see it: that camera's size, lens and place (pico4_roomview.h). While it runs (@ref
 * pico4_night::alive_ns is fresh) the driver hands these frames to the room view in place of the RGB
 * camera's, which then stays off, so that everything SteamVR does with the room view stays as it is: what
 * lies over it, its depth and its reprojection. pico-night creates the file as the session user and keeps
 * it across its starts. A frame's @ref pico4_night_frame::sequence is 0 while it is written; a reader
 * copies the frame and checks that the sequence is unchanged. Times are CLOCK_MONOTONIC nanoseconds.
 * @ingroup drv_pico4
 */

#pragma once

#include "pico4_roomview.h"

#define PICO4_NIGHT_PATH "/dev/shm/pico4-night"
#define PICO4_NIGHT_MAGIC 0x3154484e344f4350ull //!< "PCO4NHT1"
#define PICO4_NIGHT_FRAMES 3
#define PICO4_NIGHT_TIMEOUT_NS 1000000000ll

struct pico4_night_frame
{
	uint64_t sequence;    //!< The frame's number, from 1; 0 while written.
	int64_t timestamp_ns; //!< The middle of the exposure.
	uint32_t exposure_us;
	uint32_t pad;
	//! Luma as the RGB camera's NV12 has it: sRGB, full range.
	uint8_t luma[PICO4_ROOMVIEW_RGB_WIDTH * PICO4_ROOMVIEW_RGB_HEIGHT];
};

struct pico4_night
{
	uint64_t magic;
	int64_t alive_ns; //!< pico-night's last activity.
	uint64_t frames_written;
	struct pico4_night_frame frames[PICO4_NIGHT_FRAMES];
};
