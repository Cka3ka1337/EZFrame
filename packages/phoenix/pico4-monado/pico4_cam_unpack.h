// Copyright 2026, overpressure contributors.
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  The tracking cameras' packed rows (Y10P: four pixels in five bytes, their high eight bits, then a byte with
 *         each pixel's low two) to 16-bit samples, or to the high eight bits alone, straight to where they are needed.
 *         Plain C and the same with NEON; test_pico4_cam_unpack.c holds the two against each other on arm64.
 * @ingroup drv_pico4
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

//! @p count pixels (a multiple of four) of one packed row to 16-bit samples.
static inline void
pico4_cam_unpack_row_c(const uint8_t *in, unsigned count, uint16_t *out)
{
	for (unsigned x = 0; x < count; x += 4, in += 5, out += 4) {
		const unsigned bits = in[4];
		out[0] = (uint16_t)((in[0] << 2) | (bits & 3));
		out[1] = (uint16_t)((in[1] << 2) | ((bits >> 2) & 3));
		out[2] = (uint16_t)((in[2] << 2) | ((bits >> 4) & 3));
		out[3] = (uint16_t)((in[3] << 2) | ((bits >> 6) & 3));
	}
}

//! @p count pixels (a multiple of four) of one packed row to their high eight bits, as a sample >> 2 is.
static inline void
pico4_cam_unpack_high_row_c(const uint8_t *in, unsigned count, uint8_t *out)
{
	for (unsigned x = 0; x < count; x += 4, in += 5, out += 4) {
		out[0] = in[0];
		out[1] = in[1];
		out[2] = in[2];
		out[3] = in[3];
	}
}

//! pico4_cam_unpack_row_c, eight pixels at a time. A step reads 16 bytes for its 10, so the last pixels go the plain way.
static inline void
pico4_cam_unpack_row(const uint8_t *in, unsigned count, uint16_t *out)
{
	unsigned x = 0;
#if defined(__ARM_NEON)
	static const uint8_t high_index[16] = {0, 255, 1, 255, 2, 255, 3, 255, 5, 255, 6, 255, 7, 255, 8, 255};
	static const uint8_t low_index[16] = {4, 255, 4, 255, 4, 255, 4, 255, 9, 255, 9, 255, 9, 255, 9, 255};
	static const int16_t low_shift[8] = {0, -2, -4, -6, 0, -2, -4, -6};
	const uint8x16_t high = vld1q_u8(high_index), low = vld1q_u8(low_index);
	const int16x8_t shift = vld1q_s16(low_shift);
	const uint16x8_t mask = vdupq_n_u16(3);
	for (; x + 16 <= count; x += 8, in += 10) {
		const uint8x16_t v = vld1q_u8(in);
		const uint16x8_t h = vreinterpretq_u16_u8(vqtbl1q_u8(v, high));
		const uint16x8_t l = vreinterpretq_u16_u8(vqtbl1q_u8(v, low));
		vst1q_u16(out + x, vorrq_u16(vshlq_n_u16(h, 2), vandq_u16(vshlq_u16(l, shift), mask)));
	}
#endif
	pico4_cam_unpack_row_c(in, count - x, out + x);
}

//! pico4_cam_unpack_high_row_c, sixteen pixels at a time.
static inline void
pico4_cam_unpack_high_row(const uint8_t *in, unsigned count, uint8_t *out)
{
	unsigned x = 0;
#if defined(__ARM_NEON)
	static const uint8_t high_index[8] = {0, 1, 2, 3, 5, 6, 7, 8};
	const uint8x8_t high = vld1_u8(high_index);
	for (; x + 32 <= count; x += 16, in += 20) {
		vst1q_u8(out + x, vcombine_u8(vqtbl1_u8(vld1q_u8(in), high), vqtbl1_u8(vld1q_u8(in + 10), high)));
	}
#endif
	pico4_cam_unpack_high_row_c(in, count - x, out + x);
}

//! @p rows packed rows of @p width pixels, @p in_stride bytes apart, to samples @p out_stride samples apart.
static inline void
pico4_cam_unpack(const void *packed, size_t in_stride, unsigned width, unsigned rows, uint16_t *out, size_t out_stride)
{
	for (unsigned y = 0; y < rows; y++) {
		pico4_cam_unpack_row((const uint8_t *)packed + y * in_stride, width, out + y * out_stride);
	}
}

//! The same to eight bits a pixel, @p out_stride bytes apart.
static inline void
pico4_cam_unpack_high(const void *packed, size_t in_stride, unsigned width, unsigned rows, uint8_t *out, size_t out_stride)
{
	for (unsigned y = 0; y < rows; y++) {
		pico4_cam_unpack_high_row((const uint8_t *)packed + y * in_stride, width, out + y * out_stride);
	}
}
