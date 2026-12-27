// Copyright 2026, overpressure contributors.
// SPDX-License-Identifier: BSL-1.0
// pico4_cam_unpack.h: known bytes, then the headset's version against the plain one on random rows of every length and
// alignment, with the bytes around the output untouched; and that the high eight bits are the samples >> 2.
#include "pico4_cam_unpack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int
main(void)
{
	int failures = 0;
	const uint8_t five[5] = {0xff, 0x00, 0x80, 0x01, 0xe4}; // low bits 0, 1, 2, 3
	uint16_t s[4];
	uint8_t h[4];
	pico4_cam_unpack_row_c(five, 4, s);
	pico4_cam_unpack_high_row_c(five, 4, h);
	if (s[0] != 0x3fc || s[1] != 1 || s[2] != 0x202 || s[3] != 7 || memcmp(h, five, 4) != 0) {
		fprintf(stderr, "known bytes: %x %x %x %x\n", s[0], s[1], s[2], s[3]);
		failures++;
	}
	static uint8_t in[820];
	static uint16_t a[660], b[660];
	static uint8_t c[660], d[660];
	for (int round = 0; round < 20000 && failures < 5; round++) {
		const unsigned count = round % 3 == 0 ? 640 : 4 * (unsigned)(rand() % 161), at = (unsigned)rand() % 16;
		for (size_t i = 0; i < sizeof(in); i++) {
			in[i] = (uint8_t)(rand() >> 7);
		}
		memset(a, 0x5a, sizeof(a));
		memset(b, 0x5a, sizeof(b));
		memset(c, 0x5a, sizeof(c));
		memset(d, 0x5a, sizeof(d));
		pico4_cam_unpack_row_c(in + at, count, a + 8);
		pico4_cam_unpack_row(in + at, count, b + 8);
		pico4_cam_unpack_high_row_c(in + at, count, c + 8);
		pico4_cam_unpack_high_row(in + at, count, d + 8);
		int high = 0;
		for (unsigned x = 0; x < count; x++) {
			high += c[8 + x] != (uint8_t)((a[8 + x] & 0x3ff) >> 2);
		}
		if (memcmp(a, b, sizeof(a)) != 0 || memcmp(c, d, sizeof(c)) != 0 || high != 0) {
			fprintf(stderr, "%u pixels at %u: samples %s, high bits %s, %d not the samples >> 2\n", count, at,
			        memcmp(a, b, sizeof(a)) ? "differ" : "same", memcmp(c, d, sizeof(c)) ? "differ" : "same", high);
			failures++;
		}
	}
	if (failures == 0) {
		printf("test_pico4_cam_unpack: passed\n");
	}
	return failures != 0;
}
