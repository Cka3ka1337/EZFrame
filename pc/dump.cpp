// SPDX-License-Identifier: Unlicense
// Проверка без SteamVR: hands_dump.exe <ip шлема> [с=5] — что приходит со шлема и сходится ли скелет
#include <winsock2.h>
#include <ws2tcpip.h>
#include "bones.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

int main(int c, char **v)
{
	SetConsoleOutputCP(65001);
	if (c < 2) {
		return 2;
	}
	WSADATA w;
	WSAStartup(0x202, &w);
	SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
	DWORD to = 200;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, 4);
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(HANDS_PORT);
	inet_pton(AF_INET, v[1], &a.sin_addr);
	const ULONGLONG t0 = GetTickCount64();
	const ULONGLONG end = t0 + 1000 * (c > 2 ? atoi(v[2]) : 5);
	ULONGLONG hello = 0;
	int n = 0, seen[2] = {}, idle[2] = {}, lost = 0;
	uint32_t last = 0;
	double err = 0, age = 0;
	float cmin[2][5], cmax[2][5];
	for (auto &x : cmin) {
		for (float &y : x) {
			y = 9;
		}
	}
	for (auto &x : cmax) {
		for (float &y : x) {
			y = -9;
		}
	}
	F3 fwd{}, back{};
	while (GetTickCount64() < end) {
		if (GetTickCount64() - hello > 1000) {
			hello = GetTickCount64();
			hands_hello h{HANDS_HELLO, 1};
			sendto(s, (char *)&h, sizeof h, 0, (sockaddr *)&a, sizeof a);
		}
		hands_packet p;
		if (recv(s, (char *)&p, sizeof p, 0) != sizeof p || p.magic != HANDS_MAGIC) {
			continue;
		}
		if (n && p.seq != last + 1) {
			lost += p.seq - last - 1;
		}
		last = p.seq;
		n++;
		age += p.age_us / 1000.;
		for (int k = 0; k < 2; k++) {
			const auto &h = p.hand[k];
			idle[k] += h.idle;
			if (!h.tracked) {
				continue;
			}
			seen[k]++;
			const Skeleton q = to_skeleton(h, k);
			Pose at[31];
			at[0] = q.device;
			at[1] = at[0] * q.bone[1];
			for (int i = 2; i < 26; i++) {
				const bool first = i == 2 || i == 6 || i == 11 || i == 16 || i == 21;
				at[i] = at[first ? 1 : i - 1] * q.bone[i];
			}
			for (int i = 1; i < 26; i++) {
				err = std::max<double>(err, len(at[i].p - F3{h.j[i].p[0], h.j[i].p[1], h.j[i].p[2]}));
			}
			for (int f = 0; f < 5; f++) {
				cmin[k][f] = std::min(cmin[k][f], q.curl[f]);
				cmax[k][f] = std::max(cmax[k][f], q.curl[f]);
			}
			if (seen[k] == 1) {
				const float s1 = k ? -1.f : 1.f;
				const F3 x = rot(at[7].q, {s1, 0, 0}), d = at[8].p - at[7].p;
				printf("%s: кость указательного вдоль пальца: %.2f (должно быть ~1); длина костей к следующей, см:",
					   k ? "правая" : "левая", dot(x, d) / std::max(len(d), 1e-4f));
				for (int i : {3, 4, 5, 7, 8, 9, 10}) {
					printf(" %.1f(%.1f %.1f %.1f)", 100 * len(q.bone[i].p), 100 * q.bone[i].p.x, 100 * q.bone[i].p.y,
						   100 * q.bone[i].p.z);
				}
				puts("");
			}
		}
	}
	printf("пакетов %d за %.1f с, потеряно %d, возраст снимка при отправке %.0f мс; видна Л %d П %d, контроллер лежит "
		   "Л %d П %d; наибольшее расхождение скелета %.2f мм\n",
		   n, (GetTickCount64() - t0) / 1000., lost, n ? age / n : 0., seen[0], seen[1], idle[0], idle[1], err * 1000);
	for (int k = 0; k < 2; k++) {
		if (seen[k]) {
			printf("%s сгиб пальцев (большой…мизинец):", k ? "правая" : "левая");
			for (int f = 0; f < 5; f++) {
				printf(" %.2f–%.2f", cmin[k][f], cmax[k][f]);
			}
			puts("");
		}
	}
	return 0;
}
