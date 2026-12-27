// SPDX-License-Identifier: Unlicense
// Руки для остальных программ шлема: /dev/shm/pico4-hands. Пишет pico-hands (bionic), читает оверлей (glibc). seq
// нечётный = идёт запись
#pragma once
#include <stdint.h>
#define PICO_HANDS_PATH "/dev/shm/pico4-hands"
#define PICO_HANDS_ASK "/dev/shm/pico4-hands-ask" // int64 нс: оверлей просит считать; старше 2,5 с или 0 = сети спят
#define PICO_HANDS_MAGIC 0x31444e41484f4350ull    // "PCOHAND1"

// положение xyz (м) и поворот xyzw в мире движка (OpenXR: x вправо, y вверх, −z вперёд); порядок XrHandJointEXT
struct pico_hand
{
	uint32_t tracked, pinching;
	float pinch, scale;
	float joint[26][7];
};

// head: голова в том же мире в момент ts_ns (по столбцам); hand[0] левая
struct pico_hands
{
	uint64_t magic;
	uint32_t seq, generation;
	int64_t ts_ns, done_ns;
	float head[16];
	struct pico_hand hand[2];
};
