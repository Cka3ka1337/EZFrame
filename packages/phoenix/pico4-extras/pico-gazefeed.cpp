// SPDX-License-Identifier: Unlicense
// pico-gazefeed [сек] [hand] : кладёт взгляд туда, откуда его берёт Steam Link (общая память SteamVR; на Steam Frame
// пишет tools/eyetracking). Привязано к одной версии vrclient.so (размер + начало функций); на другой выходит, ничего
// не трогая. Пока взгляд поддельный: ±20° за 6 с, с hand = туда, где ПРАВЫЙ контроллер (не виден: стоит на месте).
#include "openvr_new.h"
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
static volatile sig_atomic_t stop;

static void on_stop(int)
{
	stop = 1;
}

#pragma pack(push, 1)

struct Gaze
{
	uint64_t t;
	float other[12];
	float target[3];
	uint8_t valid, a, tracked, pad;
};

#pragma pack(pop)
static_assert(sizeof(Gaze) == 0x48);
constexpr uintptr_t RING = 0x7307c, INDEX = 0x7361c, STATE = 0x73620, LAST = 0x73624;
constexpr uint32_t SLOTS = 20;

static uint64_t raw()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC_RAW, &t);
	return t.tv_sec * 1000000000ull + t.tv_nsec;
}

int main(int c, char **v)
{
	signal(SIGTERM, on_stop);
	signal(SIGINT, on_stop);
	const double sec = c > 1 ? atof(v[1]) : 1e9;
	const bool hand = c > 2 && !strcmp(v[2], "hand");
	vr::EVRInitError e;
	auto *sys = vr::VR_Init(&e, vr::VRApplication_Background);
	if (e) {
		fprintf(stderr, "gazefeed: SteamVR %d\n", e);
		return 1;
	}
	uintptr_t base = 0;
	char l[512], path[300] = "";
	FILE *m = fopen("/proc/self/maps", "r");
	while (fgets(l, sizeof l, m)) {
		if (strstr(l, "/vrclient.so")) {
			sscanf(l, "%lx-%*s %*s %*s %*s %*s %299s", &base, path);
			break;
		}
	}
	fclose(m);
	struct stat st;
	auto word = [&](uintptr_t a) { return *(uint32_t *)(base + a); };
	if (!base || stat(path, &st) || st.st_size != 6470544 || word(0x1b1a5c) != 0x91189042 ||
		word(0x1b0304) != 0xb9762000) {
		fprintf(stderr, "gazefeed: другая версия SteamVR (%ld, %08x, %08x), не трогаю\n", (long)st.st_size,
				base ? word(0x1b1a5c) : 0, base ? word(0x1b0304) : 0);
		vr::VR_Shutdown();
		return 2;
	}
	auto shared = ((char *(*)())(base + 0x368588))() - 0x18 + 0x10e0;
	auto lock = (void (*)(void *, void *))(base + 0x258500);
	auto mem = (char *(*)(void *))(base + 0x258578);
	auto unlock = (void (*)(void *))(base + 0x258508);
	uint32_t before = 0;
	Gaze old;
	{
		alignas(16) char g[64] = {};
		lock(g, shared);
		char *p = mem(g);
		memcpy(&before, p + STATE, 4);
		memcpy(&old, p + LAST, sizeof old);
		uint32_t ix;
		memcpy(&ix, p + INDEX, 4);
		unlock(g);
		fprintf(stderr, "gazefeed: было: состояние %u, индекс %u, верно %u\n", before, ix, old.valid);
		if (before > 8 || ix >= SLOTS) {
			fprintf(stderr, "gazefeed: не похоже на взгляд, не трогаю\n");
			vr::VR_Shutdown();
			return 3;
		}
	}
	const uint64_t t0 = raw();
	uint64_t n = 0;
	auto put = [&](const Gaze &z, uint32_t state) {
		alignas(16) char g[64] = {};
		lock(g, shared);
		char *p = mem(g);
		uint32_t i;
		memcpy(&i, p + INDEX, 4);
		i = (i + 1) % SLOTS;
		memcpy(p + RING + i * sizeof(Gaze), &z, sizeof z);
		__atomic_store_n((uint32_t *)(p + INDEX), i, __ATOMIC_RELEASE);
		memcpy(p + LAST, &z, sizeof z);
		memcpy(p + STATE, &state, 4);
		unlock(g);
	};
	while (!stop && (raw() - t0) / 1e9 < sec) {
		const uint64_t now = raw();
		const double t = std::fmod((now - t0) / 1e9, 6.),
					 side = t < 1   ? -1
							: t < 3 ? t - 2
							: t < 4 ? 1
									: 5 - t,
					 a = side * 20 * M_PI / 180;
		Gaze z{};
		z.t = now;
		z.target[0] = (float)(10 * std::sin(a));
		z.target[1] = 0;
		z.target[2] = (float)(-10 * std::cos(a));
		if (hand) {
			static float d[3] = {0, 0, -1};
			vr::TrackedDevicePose_t q[vr::k_unMaxTrackedDeviceCount];
			sys->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0, q, vr::k_unMaxTrackedDeviceCount);
			static float w[3] = {0, 0, -1};
			for (auto role : {vr::TrackedControllerRole_RightHand}) {
				const uint32_t i = sys->GetTrackedDeviceIndexForControllerRole(role);
				if (i >= vr::k_unMaxTrackedDeviceCount || !q[i].bPoseIsValid || !q[0].bPoseIsValid) {
					continue;
				}
				const auto &h = q[0].mDeviceToAbsoluteTracking.m, &k = q[i].mDeviceToAbsoluteTracking.m;
				float p[3];
				for (int a = 0; a < 3; a++) {
					p[a] = 0;
					for (int b = 0; b < 3; b++) {
						p[a] += h[b][a] * (k[b][3] - h[b][3]);
					}
				}
				if (p[2] < -.05f) {
					const float l = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
					for (int a = 0; a < 3; a++) {
						w[a] = p[a] / l;
					}
				}
			}
			for (int a = 0; a < 3; a++) {
				d[a] += .35f * (w[a] - d[a]);
				z.target[a] = d[a] * 10;
			}
		}
		z.valid = z.a = z.tracked = 1;
		put(z, 1);
		n++;
		usleep(11000);
	}
	Gaze z = old;
	z.valid = z.a = z.tracked = 0;
	put(z, before);
	fprintf(stderr, "gazefeed: записей %lu, убрано\n", n);
	vr::VR_Shutdown();
	return 0;
}
