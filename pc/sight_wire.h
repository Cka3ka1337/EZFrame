// SPDX-License-Identifier: Unlicense
// sight_wire.h: как шлем отдаёт ПК яркие точки (станции Vive и лампы) из кадров трекинга. UDP, порт 28713: ПК шлёт
// просьбу раз в секунду, шлем отвечает пакетом на каждый взятый набор кадров
#pragma once
#include <stdint.h>
#define SIGHT_PORT 28713
#define SIGHT_ASK 0x31515453u  // "STQ1"
#define SIGHT_DATA 0x31415453u // "STA1"
#define SIGHT_DOTS 20
#pragma pack(push, 4)
#define SIGHT_FAST                                                                                                     \
	0x80000000u // бит в every: на это время камеры на 50 Гц (вспышки станций 120 Гц тогда не стоят на месте, видны все)

// every: брать каждый n-й набор (наборов 30 в секунду)
struct sight_ask
{
	uint32_t magic, every;
};

// o: камера в сырой комнате SteamVR, м; q (w x y z): комната <- камера; r: луч в осях камеры
struct sight_dot
{
	float o[3], q[4], r[3], x, y, sum;
	uint16_t size, peak;
	uint8_t cam, lines16;
	uint16_t ring;
};

// room: метка карты шлема, сменилась = старые точки выбросить; speed: °/с
struct sight_head
{
	uint32_t magic, count;
	uint64_t room;
	int64_t ts_ns;
	float speed;
	uint32_t set;
};

#pragma pack(pop)
