// SPDX-License-Identifier: Unlicense
// Вид ночного зрения: что увидела бы цветная камера шлема, нарисованное по 4 камерам трекинга (ч/б, видят ИК).
// Без SteamVR и без общей памяти, поэтому проверяется на ПК (test_pico_night.cpp).
#pragma once
#include "pico-night-depth.h"
#include "pico4_slam_feed.h"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

// строки поворота и сдвиг: точка из осей головы в мир
struct Pose3
{
	double m[3][4];
};

// точка из осей головы A в оси головы B
static inline Pose3 pose_between(const Pose3 &B, const Pose3 &A)
{
	Pose3 o;
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			o.m[i][j] = 0;
			for (int k = 0; k < 3; k++) {
				o.m[i][j] += B.m[k][i] * A.m[k][j];
			}
		}
		o.m[i][3] = 0;
		for (int k = 0; k < 3; k++) {
			o.m[i][3] += B.m[k][i] * (A.m[k][3] - B.m[k][3]);
		}
	}
	return o;
}

// камера, глазами которой рисуем: Каннала-Брандт и место в голове, как их отдаёт драйвер (pico4_roomview.h)
struct NightCamera
{
	int w, h;
	double fx, fy, cx, cy, k[4], to_head[12];
};

// несколько потоков на всю жизнь программы вместо создания заново в каждом кадре
struct NightPool
{
	static constexpr int N = 4;
	std::vector<std::thread> t;
	std::mutex m;
	std::condition_variable go, done;
	std::function<void()> job;
	uint64_t gen = 0;
	int left = 0;
	bool quit = false;

	NightPool()
	{
		for (int i = 1; i < N; i++) {
			t.emplace_back([this] {
				for (uint64_t seen = 0;;) {
					{
						std::unique_lock<std::mutex> l(m);
						go.wait(l, [&] { return quit || gen != seen; });
						if (quit) {
							return;
						}
						seen = gen;
					}
					job();
					{
						std::lock_guard<std::mutex> l(m);
						left--;
					}
					done.notify_one();
				}
			});
		}
	}

	void run(std::function<void()> f)
	{
		{
			std::lock_guard<std::mutex> l(m);
			job = std::move(f);
			left = N - 1;
			gen++;
		}
		go.notify_all();
		job();
		std::unique_lock<std::mutex> l(m);
		done.wait(l, [&] { return left == 0; });
	}

	~NightPool()
	{
		{
			std::lock_guard<std::mutex> l(m);
			quit = true;
		}
		go.notify_all();
		for (auto &x : t) {
			x.join();
		}
	}
};

struct NightView
{
	// дальше от оси шлем не показывает даже с запасом на поворот
	static constexpr int SW = PICO4_SLAM_FEED_W, SH = PICO4_SLAM_FEED_H, CELL = 8;
	static constexpr double FAR_DEG = 72;

	struct Node
	{
		float uv[4][2], w[4];
	};

	NightCamera cam{};
	pico4_tcam_omni eye[4];
	double tn = std::tan(52 * M_PI / 180);
	int nx = 0, ny = 0;
	std::vector<float> ray;
	std::vector<Node> node;
	std::vector<uint8_t> seen;
	double from[3] = {};
	uint16_t px[4][SW * SH];
	uint8_t im8[4][SW * SH];
	float amt[4] = {-1, -1, -1, -1};
	double level = 0, ms[4] = {};
	NightPool pool;
	// карта глубины: 1/z по сетке тангенсов вокруг головы и поза, при которой она снята; считается своим потоком и
	// отстаёт на кадр
	NightDepth nd;
	float zmap[NightDepth::N * NightDepth::N];
	Pose3 zpose{}, spose{};
	bool zfresh = false, zquit = false, zhave = false;
	std::vector<uint8_t> small[4], work[4];
	std::mutex zm;
	std::condition_variable zc;
	std::thread zt;
	std::atomic<int64_t> zns{0};
	std::atomic<uint64_t> zcount{0};

	static int64_t now()
	{
		timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		return t.tv_sec * 1000000000ll + t.tv_nsec;
	}

	NightView(const pico4_tcam_omni *c)
	{
		memcpy(eye, c, sizeof eye);
		nd.init(eye, tn);
		forget();
		for (int i = 0; i < 4; i++) {
			small[i].resize(320 * 240);
			work[i].resize(320 * 240);
		}
		zt = std::thread([this] { depth_thread(); });
	}

	~NightView()
	{
		{
			std::lock_guard<std::mutex> l(zm);
			zquit = true;
		}
		zc.notify_one();
		zt.join();
	}

	// вида давно не было: прежняя глубина не годится, пока 2 м
	void forget()
	{
		std::lock_guard<std::mutex> l(zm);
		zhave = false;
		std::fill(std::begin(zmap), std::end(zmap), .5f);
	}

	// лучи узлов сетки камеры в осях головы
	void look_from(const NightCamera &c)
	{
		cam = c;
		nx = (c.w + CELL - 1) / CELL + 1;
		ny = (c.h + CELL - 1) / CELL + 1;
		ray.assign((size_t)nx * ny * 3, 0);
		seen.assign((size_t)nx * ny, 0);
		node.assign((size_t)nx * ny, Node{});
		for (int i = 0; i < 3; i++) {
			from[i] = c.to_head[i * 4 + 3];
		}
		for (int j = 0; j < ny; j++) {
			for (int i = 0; i < nx; i++) {
				const double x = (i * CELL - c.cx) / c.fx, y = (j * CELL - c.cy) / c.fy, r = std::hypot(x, y);
				double lo = 0, hi = 1.75;
				auto f = [&](double a) {
					const double q = a * a;
					return a * (1 + q * (c.k[0] + q * (c.k[1] + q * (c.k[2] + q * c.k[3]))));
				};
				// оси OpenVR: вправо, вверх, назад
				for (int n = 0; n < 40; n++) {
					const double a = (lo + hi) / 2;
					(f(a) < r ? lo : hi) = a;
				}
				const double a = (lo + hi) / 2, s = r > 1e-9 ? std::sin(a) / r : 0,
							 d[3] = {x * s, -y * s, -std::cos(a)};
				float *o = &ray[((size_t)j * nx + i) * 3];
				for (int k = 0; k < 3; k++) {
					o[k] = (float)(c.to_head[k * 4] * d[0] + c.to_head[k * 4 + 1] * d[1] + c.to_head[k * 4 + 2] * d[2]);
				}
				seen[(size_t)j * nx + i] = a < FAR_DEG * M_PI / 180;
			}
		}
	}

	// расстояние от головы до комнаты по направлению p (оси головы снимка глубины); за краем карты берётся расстояние
	// на краю
	static float reach(const float *d, double tn, const double p[3])
	{
		const double z = std::max(1e-3, -p[2]), a = std::clamp(p[0] / z, -tn, tn), b = std::clamp(p[1] / z, -tn, tn);
		return (float)(std::sqrt(1 + a * a + b * b) / std::max(.05f, NightDepth::look(d, tn, a, b)));
	}

	void depth_thread()
	{
		constexpr int N = NightDepth::N;
		std::vector<float> raw(N * N), mix(N * N);
		for (;;) {
			Pose3 p;
			{
				std::unique_lock<std::mutex> l(zm);
				zc.wait(l, [&] { return zfresh || zquit; });
				if (zquit) {
					return;
				}
				zfresh = false;
				for (int c = 0; c < 4; c++) {
					small[c].swap(work[c]);
				}
				p = spose;
			}
			const int64_t t = now();
			const uint8_t *im[4] = {work[0].data(), work[1].data(), work[2].data(), work[3].data()};
			nd.run(im, raw.data());
			std::lock_guard<std::mutex> l(zm);
			if (zhave) {
				const Pose3 q = pose_between(zpose, p);
				for (int y = 0; y < N; y++) {
					for (int x = 0; x < N; x++) {
						const float n = raw[y * N + x];
						const double z = 1 / n,
									 a[3] = {((x + .5) / N * 2 - 1) * tn * z, -((y + .5) / N * 2 - 1) * tn * z, -z};
						double b[3];
						for (int i = 0; i < 3; i++) {
							b[i] = q.m[i][0] * a[0] + q.m[i][1] * a[1] + q.m[i][2] * a[2] + q.m[i][3];
						}
						// спокойно, но рука не тянется следом
						const float o = b[2] > -.05 ? n : NightDepth::look(zmap, tn, -b[0] / b[2], -b[1] / b[2]);
						mix[y * N + x] = std::fabs(o - n) > .35f ? n : o + .4f * (n - o);
					}
				}
			} else {
				mix = raw;
			}
			memcpy(zmap, mix.data(), sizeof zmap);
			zpose = p;
			zhave = true;
			zns = now() - t;
			zcount++;
		}
	}

	// шумодав без ступенек: сила 0..2 плавно от сигнала и усиления, меняется медленно
	void denoise(const uint32_t *gain, const float *k)
	{
		bool any = false;
		for (int c = 0; c < 4; c++) {
			const double sig = level / k[c];
			const float dark = (float)std::clamp((260 - sig) / 130, 0., 2.),
						noisy = (float)std::clamp((gain[c] - 64) / 176., 0., 1.) * .8f, want = std::max(dark, noisy);
			amt[c] = amt[c] < 0 ? want : amt[c] + .06f * (want - amt[c]);
			any |= amt[c] > .03f;
		}
		if (!any) {
			return;
		}
		std::atomic<int> next{0};
		pool.run([&] {
			static thread_local uint16_t tmp[SW * SH], old[SW * SH];
			for (int c; (c = next++) < 4;) {
				for (float left = amt[c]; left > .03f; left -= 1) {
					const uint32_t f = (uint32_t)(std::min(1.f, left) * 256);
					if (f < 256) {
						memcpy(old, px[c], sizeof old);
					}
					for (int y = 0; y < SH; y++) {
						const uint16_t *q = px[c] + y * SW;
						uint16_t *d = tmp + y * SW;
						d[0] = q[0] * 4;
						d[SW - 1] = q[SW - 1] * 4;
						for (int x = 1; x < SW - 1; x++) {
							d[x] = q[x - 1] + 2 * q[x] + q[x + 1];
						}
					}
					for (int y = 1; y < SH - 1; y++) {
						const uint16_t *a = tmp + (y - 1) * SW, *b = a + SW, *e = b + SW;
						uint16_t *d = px[c] + y * SW;
						for (int x = 0; x < SW; x++) {
							d[x] = (uint16_t)((a[x] + 2 * b[x] + e[x] + 8) >> 4);
						}
					}
					if (f < 256) {
						uint16_t *d = px[c];
						for (int x = 0; x < SW * SH; x++) {
							d[x] = (uint16_t)((old[x] * (256 - f) + d[x] * f + 128) >> 8);
						}
					}
				}
			}
		});
	}

	// кадр: снимки камер уже в px; head = голова в момент снимка; out = яркость w x h
	void frame(const uint32_t *lines, const uint32_t *gain, const Pose3 &head, uint8_t *out)
	{
		const int64_t t0 = now();
		float k[4];
		for (int c = 0; c < 4; c++) {
			k[c] = 1e5f / std::max(1.f, (float)lines[c] * gain[c]);
		}
		// общая яркость: 90-й процентиль → светло, плавно (камеры приведены к одной выдержке)
		static thread_local std::vector<float> smp;
		smp.clear();
		for (int c = 0; c < 4; c++) {
			for (int i = 40 * SW + 60; i < (SH - 40) * SW; i += 211) {
				if (i % SW > 60 && i % SW < SW - 60) {
					smp.push_back(std::max(0, px[c][i] - 16) * k[c]);
				}
			}
		}
		std::nth_element(smp.begin(), smp.begin() + smp.size() * 9 / 10, smp.end());
		const double p90 = std::max(1.f, smp[smp.size() * 9 / 10]);
		level = level == 0 ? p90 : level + .12 * (p90 - level);
		denoise(gain, k);
		const int64_t t1 = now();
		uint8_t tone[4][1024];
		for (int c = 0; c < 4; c++) {
			for (int i = 0; i < 1024; i++) {
				tone[c][i] =
					(uint8_t)std::lround(255 * std::pow(std::min(1., std::max(0, i - 16) * k[c] / level * .72), .55));
			}
		}
		std::atomic<int> next{0};
		pool.run([&] {
			for (int job; (job = next++) < 32;) {
				const int c = job % 4, y0 = SH * (job / 4) / 8, y1 = SH * (job / 4 + 1) / 8;
				const uint16_t *q = px[c] + y0 * SW;
				uint8_t *d = im8[c] + y0 * SW;
				const uint8_t *t = tone[c];
				for (int i = 0; i < (y1 - y0) * SW; i++) {
					d[i] = t[q[i] & 1023];
				}
			}
		});
		{
			std::lock_guard<std::mutex> l(zm);
			for (int c = 0; c < 4; c++) {
				for (int y = 0; y < 240; y++) {
					const uint8_t *q = im8[c] + y * 2 * SW;
					uint8_t *d = small[c].data() + y * 320;
					for (int x = 0; x < 320; x++) {
						d[x] = (uint8_t)((q[2 * x] + q[2 * x + 1] + q[SW + 2 * x] + q[SW + 2 * x + 1] + 2) >> 2);
					}
				}
			}
			spose = head;
			zfresh = true;
		}
		zc.notify_one();
		static thread_local float zd[NightDepth::N * NightDepth::N];
		float *const z = zd;
		Pose3 rel;
		{
			std::lock_guard<std::mutex> l(zm);
			memcpy(z, zmap, sizeof zd);
			rel = zhave ? pose_between(zpose, head) : Pose3{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
		}
		const int64_t t2 = now();
		// узлы: луч камеры идёт до комнаты, точка проецируется в камеры трекинга. Левые камеры главнее: шов уходит из
		// середины к правому краю
		next = 0;
		pool.run([&] {
			for (int j; (j = next++) < ny;) {
				for (int i = 0; i < nx; i++) {
					const size_t n = (size_t)j * nx + i;
					Node &o = node[n];
					if (!seen[n]) {
						memset(o.w, 0, sizeof o.w);
						continue;
					}
					const float *d = &ray[n * 3];
					const double along = from[0] * d[0] + from[1] * d[1] + from[2] * d[2];
					double t = 2, p[3];
					float r = 0;
					for (int it = 0; it < 5; it++) {
						double q[3];
						for (int a = 0; a < 3; a++) {
							p[a] = from[a] + d[a] * t;
						}
						for (int a = 0; a < 3; a++) {
							q[a] = rel.m[a][0] * p[0] + rel.m[a][1] * p[1] + rel.m[a][2] * p[2] + rel.m[a][3];
						}
						const float g = reach(z, tn, q);
						r = it ? .5f * (r + g) : g;
						t = std::max(.05, r - along);
					}
					for (int a = 0; a < 3; a++) {
						p[a] = from[a] + d[a] * t;
					}
					double uv[4][2];
					NightDepth::project(eye, p, uv, o.w);
					for (int c = 0; c < 4; c++) {
						o.uv[c][0] = (float)uv[c][0];
						o.uv[c][1] = (float)uv[c][1];
						const float w = o.w[c];
						o.w[c] = w <= 0 ? 0 : w * w * w * w * (eye[c].T_BS[7] > .05 ? 1.f : .01f) + 1e-9f;
					}
				}
			}
		});
		const int64_t t3 = now();
		const int W = cam.w, H = cam.h;
		next = 0;
		pool.run([&] {
			for (int j; (j = next++) < ny - 1;) {
				for (int i = 0; i < nx - 1; i++) {
					const Node *q = &node[(size_t)j * nx + i], *c[4] = {q, q + 1, q + nx, q + nx + 1};
					uint8_t *d0 = out + (size_t)(j * CELL) * W + i * CELL;
					const int xe = std::min(CELL, W - i * CELL), ye = std::min(CELL, H - j * CELL);
					int A = -1, B = -1;
					float wa = 0, wb = 0;
					for (int e = 0; e < 4; e++) {
						float w = 0;
						bool ok = true;
						for (auto *g : c) {
							w += g->w[e];
							ok &= g->w[e] > 0;
						}
						if (!ok) {
							continue;
						}
						if (w > wa) {
							B = A;
							wb = wa;
							A = e;
							wa = w;
						} else if (w > wb) {
							B = e;
							wb = w;
						}
					}
					if (A < 0) {
						for (int y = 0; y < ye; y++) {
							memset(d0 + (size_t)y * W, 0, xe);
						}
						continue;
					}
					int sh[4] = {256, 256, 256, 256};
					bool one = true;
					if (B >= 0) {
						for (int g = 0; g < 4; g++) {
							const float r = c[g]->w[A] / (c[g]->w[A] + c[g]->w[B]);
							sh[g] = (int)std::lround(std::clamp(.5f + (r - .5f) * 3, 0.f, 1.f) * 256);
							one &= sh[g] == 256;
						}
					}
					for (int y = 0; y < ye; y++) {
						const float fy = y / (float)CELL;
						int32_t u[2], v[2], du[2], dv[2];
						for (int t = 0; t < (one ? 1 : 2); t++) {
							const int e = t ? B : A;
							auto edge = [&](int x, int o) {
								return (c[x]->uv[e][o] * (1 - fy) + c[x + 2]->uv[e][o] * fy) * 65536.f;
							};
							const float u0 = edge(0, 0), u1 = edge(1, 0), v0 = edge(0, 1), v1 = edge(1, 1);
							u[t] = (int32_t)u0;
							v[t] = (int32_t)v0;
							du[t] = (int32_t)((u1 - u0) / CELL);
							dv[t] = (int32_t)((v1 - v0) / CELL);
						}
						const float s0 = sh[0] * (1 - fy) + sh[2] * fy, s1 = sh[1] * (1 - fy) + sh[3] * fy;
						auto tap = [&](int e, int32_t U, int32_t V) {
							const uint8_t *g = im8[e] + (V >> 16) * SW + (U >> 16);
							const uint32_t fx = (U >> 8) & 255, fv = (V >> 8) & 255;
							return ((g[0] * (256 - fx) + g[1] * fx) * (256 - fv) +
									(g[SW] * (256 - fx) + g[SW + 1] * fx) * fv) >>
								   16;
						};
						uint8_t *d = d0 + (size_t)y * W;
						for (int x = 0; x < xe; x++) {
							uint32_t g = tap(A, u[0] + du[0] * x, v[0] + dv[0] * x);
							if (!one) {
								const uint32_t w = (uint32_t)(s0 + (s1 - s0) * x / CELL);
								g = (g * w + tap(B, u[1] + du[1] * x, v[1] + dv[1] * x) * (256 - w)) >> 8;
							}
							d[x] = (uint8_t)g;
						}
					}
				}
			}
		});
		const int64_t t4 = now();
		ms[0] += (t1 - t0) / 1e6;
		ms[1] += (t2 - t1) / 1e6;
		ms[2] += (t3 - t2) / 1e6;
		ms[3] += (t4 - t3) / 1e6;
	}
};
