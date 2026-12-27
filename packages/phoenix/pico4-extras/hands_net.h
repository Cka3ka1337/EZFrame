// SPDX-License-Identifier: Unlicense
// Руки со шлема на ПК: ПК раз в секунду шлёт hands_hello на порт HANDS_PORT шлема, шлем отвечает hands_packet на каждый
// посчитанный снимок
#pragma once
#include <cstdint>
#define HANDS_PORT 28711
#define HANDS_HELLO 0x4f4c4850u // "PHLO"
#define HANDS_MAGIC 0x32444850u // "PHD2"
#pragma pack(push, 1)

struct hands_hello
{
	uint32_t magic, version;
};

// метры и xyzw*32767 в сыром мире SteamVR шлема; порядок XrHandJointEXT, оси OpenXR
struct hands_net_joint
{
	float p[3];
	int16_t q[4];
};

// idle: контроллер этой руки лежит, рука главная
struct hands_net_hand
{
	uint8_t tracked, idle, pinching, pad;
	float pinch, scale;
	hands_net_joint j[26];
};

// head: голова 3x4 сейчас в том же мире; age_us: возраст снимка при отправке
struct hands_packet
{
	uint32_t magic, seq;
	int32_t age_us;
	float head[12], head_speed;
	hands_net_hand hand[2];
};

#pragma pack(pop)
static_assert(sizeof(hands_packet) < 1400, "должно влезать в один пакет Wi-Fi");
