// SPDX-License-Identifier: Unlicense
// camimu <с> : (на шлеме, root) на сколько картинка камер опережает/отстаёт от своей метки времени относительно датчика движения. Выводит только числа: F камера t(середина выдержки, нс) t_прошлого dx dy(пикс.) сходство; G t gx gy gz. Разбор: src/try/camimu_fit.py
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "pico4_slam_feed.h"
enum { W = 160, H = 120, X0 = 34, Y0 = 26, WW = 92, WH = 68, SX = 20, SY = 16 };
static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ll + t.tv_nsec; }
static int64_t middle(int64_t sof, uint32_t lines) { return sof - 52000 - ((19069ll * lines) >> 1); }
static float img[4][2][H][W]; static int64_t tm_[4][2]; static int cur[4], have[4];
static void load(const uint16_t *p, float o[H][W]) {
	static float b[H][W], c[H][W];
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { unsigned s = 0; for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) { unsigned v = p[(y * 4 + j) * PICO4_SLAM_FEED_W + x * 4 + i]; s += v > 1023 ? 1023 : v; } b[y][x] = s / 16.f; }
	memset(c, 0, sizeof c);
	for (int y = 3; y < H - 3; y++) for (int x = 3; x < W - 3; x++) { float s = 0; for (int j = -3; j <= 3; j++) for (int i = -3; i <= 3; i++) s += b[y + j][x + i]; c[y][x] = b[y][x] - s / 49.f; }
	memcpy(o, c, sizeof c); }
static float ncc(float (*a)[W], float (*b)[W], int dx, int dy, float na) {
	float s = 0, nb = 0; for (int y = Y0; y < Y0 + WH; y++) { const float *p = a[y] + X0, *q = b[y + dy] + X0 + dx; float t = 0, u = 0; for (int x = 0; x < WW; x++) { t += p[x] * q[x]; u += q[x] * q[x]; } s += t; nb += u; } return s / sqrtf(na * nb + 1e-3f); }
int main(int c, char **v) {
	int f = open(PICO4_SLAM_FEED_PATH, O_RDONLY); struct pico4_slam_feed *m = mmap(0, sizeof *m, PROT_READ, MAP_SHARED, f, 0); if (m == MAP_FAILED) { perror("mmap"); return 1; }
	int64_t e = now() + (int64_t)(atof(v[1]) * 1e9); uint64_t w = __atomic_load_n(&m->sets_written, __ATOMIC_ACQUIRE), iw = __atomic_load_n(&m->imu_written, __ATOMIC_ACQUIRE); iw = iw > 300 ? iw - 300 : 0; int skipped = 0;
	while (now() < e) {
		uint64_t i2 = __atomic_load_n(&m->imu_written, __ATOMIC_ACQUIRE); for (; iw < i2; iw++) { const struct pico4_slam_feed_imu *s = &m->imu[iw % PICO4_SLAM_FEED_IMU]; printf("G %lld %.5f %.5f %.5f\n", (long long)s->ts_ns, s->gyro[0], s->gyro[1], s->gyro[2]); }
		uint64_t x = __atomic_load_n(&m->sets_written, __ATOMIC_ACQUIRE); if (x == w) { usleep(1500); continue; } if (x - w > 1) { skipped += x - w - 1; w = x - 1; }
		const struct pico4_slam_feed_set *s = &m->sets[w % PICO4_SLAM_FEED_SETS]; int64_t t[4]; for (int k = 0; k < 4; k++) { cur[k] ^= 1; load(s->pixels[k], img[k][cur[k]]); tm_[k][cur[k]] = t[k] = middle(s->sof_ns[k], s->exposure_lines[k]); }
		w++;
		for (int k = 0; k < 4; k++) { float (*a)[W] = img[k][cur[k] ^ 1], (*b)[W] = img[k][cur[k]]; if (!have[k]) { have[k] = 1; continue; }
			float na = 0; for (int y = Y0; y < Y0 + WH; y++) for (int i = X0; i < X0 + WW; i++) na += a[y][i] * a[y][i];
			float best = -2; int bx = 0, by = 0; for (int dy = -SY; dy <= SY; dy += 2) for (int dx = -SX; dx <= SX; dx += 2) { float r = ncc(a, b, dx, dy, na); if (r > best) best = r, bx = dx, by = dy; }
			int cx = bx, cy = by; for (int dy = cy - 1; dy <= cy + 1; dy++) for (int dx = cx - 1; dx <= cx + 1; dx++) if (abs(dy) <= SY && abs(dx) <= SX) { float r = ncc(a, b, dx, dy, na); if (r > best) best = r, bx = dx, by = dy; }
			if (abs(bx) >= SX - 1 || abs(by) >= SY - 1 || best < .5f) continue;
			float l = ncc(a, b, bx - 1, by, na), r = ncc(a, b, bx + 1, by, na), u = ncc(a, b, bx, by - 1, na), d = ncc(a, b, bx, by + 1, na), qx = l - 2 * best + r, qy = u - 2 * best + d;
			printf("F %d %lld %lld %.3f %.3f %.3f\n", k, (long long)tm_[k][cur[k]], (long long)tm_[k][cur[k] ^ 1], 4 * (bx + (qx < 0 ? .5f * (l - r) / qx : 0)), 4 * (by + (qy < 0 ? .5f * (u - d) / qy : 0)), best); }
	}
	fprintf(stderr, "пропущено наборов %d\n", skipped); return 0; }
