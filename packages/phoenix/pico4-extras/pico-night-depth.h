// SPDX-License-Identifier: Unlicense
// Глубина по 4 камерам трекинга: перебор расстояний + согласование соседей (SGM). Сетка N x N в осях головы (тангенс
// угла), значение = 1/z (1/м).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include "pico4_tcam.h"

struct NightDepth
{
	static constexpr int N = 80, K = 18, W = 320, H = 240;
	static constexpr float R0 = .15f, DR = (3.4f - .15f) / (K - 1), PRIOR = .5f;
	double tn;
	std::vector<int32_t> at;
	std::vector<float> wt, S, cost, sum, L;
	std::vector<uint8_t> blur[4];

	// точка в осях головы → пиксели и вес камер
	static void project(const pico4_tcam_omni *cam, const double h[3], double uv[4][2], float w[4])
	{
		const double b[3] = {h[1] - 0.025, -h[0] + 0.052, h[2] + 0.04};
		for (int k = 0; k < 4; k++) {
			const double *T = cam[k].T_BS, d[3] = {b[0] - T[3], b[1] - T[7], b[2] - T[11]};
			double p[3];
			for (int i = 0; i < 3; i++) {
				p[i] = T[i] * d[0] + T[4 + i] * d[1] + T[8 + i] * d[2];
			}
			w[k] = 0;
			uv[k][0] = uv[k][1] = 0;
			const double c = p[2] / std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
			if (c < .0698 || !pico4_tcam_omni_project(&cam[k], p, uv[k])) {
				continue;
			}
			const double e = std::min(std::min(uv[k][0], 638 - uv[k][0]), std::min(uv[k][1], 478 - uv[k][1]));
			if (e < 1) {
				continue;
			}
			w[k] = (float)(std::min(1., e / 50) * std::min(1., (c - .0698) / .337));
		}
	}

	void init(const pico4_tcam_omni *cam, double tan_half)
	{
		tn = tan_half;
		const size_t n = (size_t)K * 4 * N * N;
		at.resize(n);
		wt.resize(n);
		S.resize(4 * N * N);
		cost.resize((size_t)N * N * K);
		sum.resize(cost.size());
		L.resize(cost.size());
		for (auto &b : blur) {
			b.resize(W * H);
		}
		for (int k = 0; k < K; k++) {
			for (int y = 0; y < N; y++) {
				for (int x = 0; x < N; x++) {
					const double z = 1 / (R0 + k * DR),
								 h[3] = {((x + .5) / N * 2 - 1) * tn * z, -((y + .5) / N * 2 - 1) * tn * z, -z};
					double uv[4][2];
					float w[4];
					project(cam, h, uv, w);
					for (int c = 0; c < 4; c++) {
						size_t i = (((size_t)k * 4 + c) * N + y) * N + x;
						wt[i] = w[c];
						at[i] = std::clamp((int)std::lround(uv[c][1] / 2 - .25), 0, H - 1) * W +
								std::clamp((int)std::lround(uv[c][0] / 2 - .25), 0, W - 1);
					}
				}
			}
		}
	}

	static void box(const float *s, float *d, int r)
	{
		static thread_local float t[N * N];
		for (int y = 0; y < N; y++) {
			float a = 0;
			for (int x = -r; x <= r; x++) {
				a += s[y * N + std::clamp(x, 0, N - 1)];
			}
			for (int x = 0; x < N; x++) {
				t[y * N + x] = a;
				a += s[y * N + std::min(N - 1, x + r + 1)] - s[y * N + std::max(0, x - r)];
			}
		}
		float c[N] = {};
		for (int y = -r; y <= r; y++) {
			for (int x = 0; x < N; x++) {
				c[x] += t[std::clamp(y, 0, N - 1) * N + x];
			}
		}
		const float q = 1.f / ((2 * r + 1) * (2 * r + 1));
		for (int y = 0; y < N; y++) {
			const float *a = t + std::min(N - 1, y + r + 1) * N, *b = t + std::max(0, y - r) * N;
			for (int x = 0; x < N; x++) {
				d[y * N + x] = c[x] * q;
				c[x] += a[x] - b[x];
			}
		}
	}

	// img: 4 кадра 320x240 в одной яркости; out: N*N
	void run(const uint8_t *img[4], float *out)
	{
		for (int c = 0; c < 4; c++) {
			const uint8_t *s = img[c];
			uint8_t *d = blur[c].data();
			memcpy(d, s, W * H);
			for (int y = 1; y < H - 1; y++) {
				for (int x = 1; x < W - 1; x++) {
					const uint8_t *p = s + y * W + x;
					d[y * W + x] = (uint8_t)((p[-W - 1] + 2 * p[-W] + p[-W + 1] + 2 * p[-1] + 4 * p[0] + 2 * p[1] +
											  p[W - 1] + 2 * p[W] + p[W + 1] + 8) >>
											 4);
				}
			}
		}
		static const int P[6][2] = {{3, 2}, {0, 1}, {0, 2}, {3, 1}, {0, 3}, {1, 2}};
		static float h[4][N * N], m[N * N], num[N * N], den[N * N], a[N * N], b[N * N];
		for (int k = 0; k < K; k++) {
			const float *w[4];
			for (int c = 0; c < 4; c++) {
				const size_t o = ((size_t)k * 4 + c) * N * N;
				w[c] = &wt[o];
				const int32_t *q = &at[o];
				float *g = &S[(size_t)c * N * N];
				for (int i = 0; i < N * N; i++) {
					g[i] = blur[c][q[i]];
				}
				box(g, m, 3);
				for (int i = 0; i < N * N; i++) {
					h[c][i] = g[i] - m[i];
				}
			}
			std::fill(num, num + N * N, 0.f);
			std::fill(den, den + N * N, 1e-3f);
			for (auto &p : P) {
				for (int i = 0; i < N * N; i++) {
					float v = std::min(w[p[0]][i], w[p[1]][i]);
					v = v > .12f ? v : 0;
					num[i] += v * std::min(std::fabs(h[p[0]][i] - h[p[1]][i]), 30.f);
					den[i] += v;
				}
			}
			box(num, a, 1);
			box(den, b, 1);
			const float pr = .6f * std::fabs(R0 + k * DR - PRIOR);
			for (int i = 0; i < N * N; i++) {
				cost[(size_t)i * K + k] = (b[i] < .02f ? 15.f : a[i] / b[i]) + pr;
			}
		}
		std::fill(sum.begin(), sum.end(), 0.f);
		for (int dir = 0; dir < 4; dir++) {
			const int step = dir == 0 ? 1 : dir == 1 ? -1 : dir == 2 ? N : -N;
			for (int n = 0; n < N * N; n++) {
				const int i = dir & 1 ? N * N - 1 - n : n, x = i % N, y = i / N;
				const bool first = dir == 0 ? x == 0 : dir == 1 ? x == N - 1 : dir == 2 ? y == 0 : y == N - 1;
				const float *c = &cost[(size_t)i * K];
				float *l = &L[(size_t)i * K], *s = &sum[(size_t)i * K];
				if (first) {
					for (int k = 0; k < K; k++) {
						l[k] = c[k];
						s[k] += c[k];
					}
					continue;
				}
				const float *q = &L[(size_t)(i - step) * K];
				float t[K + 2];
				t[0] = t[K + 1] = 1e9f;
				float mn = 1e9f;
				for (int k = 0; k < K; k++) {
					t[k + 1] = q[k];
					mn = std::min(mn, q[k]);
				}
				for (int k = 0; k < K; k++) {
					const float v = c[k] + std::min(std::min(t[k + 1], std::min(t[k], t[k + 2]) + 1.2f), mn + 7.f) - mn;
					l[k] = v;
					s[k] += v;
				}
			}
		}
		static float r[N * N];
		for (int i = 0; i < N * N; i++) {
			const float *s = &sum[(size_t)i * K];
			int j = 0;
			for (int k = 1; k < K; k++) {
				if (s[k] < s[j]) {
					j = k;
				}
			}
			float d = 0;
			if (j > 0 && j < K - 1) {
				d = std::clamp((s[j - 1] - s[j + 1]) / (2 * (s[j - 1] - 2 * s[j] + s[j + 1]) + 1e-3f), -.5f, .5f);
			}
			r[i] = R0 + (j + d) * DR;
		}
		for (int y = 0; y < N; y++) {
			for (int x = 0; x < N; x++) {
				float v[25];
				int n = 0;
				for (int j = -2; j <= 2; j++) {
					for (int i = -2; i <= 2; i++) {
						v[n++] = r[std::clamp(y + j, 0, N - 1) * N + std::clamp(x + i, 0, N - 1)];
					}
				}
				std::nth_element(v, v + 12, v + 25);
				m[y * N + x] = v[12];
			}
		}
		box(m, a, 1);
		box(a, out, 1);
	}

	static float look(const float *d, double tn, double tx, double ty)
	{ // tx,ty = тангенсы вправо/вверх
		const float gx = std::clamp((float)((tx / tn + 1) / 2 * N - .5), 0.f, N - 1.001f),
					gy = std::clamp((float)((-ty / tn + 1) / 2 * N - .5), 0.f, N - 1.001f);
		const int x = (int)gx, y = (int)gy;
		const float fx = gx - x, fy = gy - y;
		const float *p = d + y * N + x;
		return (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[N] * (1 - fx) + p[N + 1] * fx) * fy;
	}
};
