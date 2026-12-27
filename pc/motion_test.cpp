// SPDX-License-Identifier: Unlicense
// Модель: рука машет, вертит кистью и сгибает палец; снимки 60 или 30/с с шумом и рваным Wi-Fi; SteamVR спрашивает позу
// 90 раз в с. Старый драйвер против Motion
#include "motion.h"
#include <cstdio>
#include <random>
#include <vector>

static Pose truth(double t, float amp)
{
	const float a = 6.2832f * 1.3f;
	return {{amp * std::sin(a * (float)t), .1f * std::sin(5.1f * (float)t), .05f * std::cos(3.3f * (float)t)},
			norm(Motion::exp(
				{.9f * std::sin(7.3f * (float)t), .5f * std::sin(4.1f * (float)t), .7f * std::sin(6.1f * (float)t)}))};
}

static Q4 finger(double t)
{
	return Motion::exp({0, 0, .8f + .8f * std::sin(9.f * (float)t)});
}

static float angle(Q4 a, Q4 b)
{
	return 57.3f * len(Motion::log(norm(a * inv(b))));
}

int main()
{
	for (float fps : {60.f, 30.f}) {
		for (float amp : {.02f, .25f}) {
			std::mt19937 g(7);
			std::normal_distribution<float> N;
			std::exponential_distribution<double> J(1 / .003);

			struct S
			{
				double ts, got;
				Pose p;
				Q4 f;
			};

			std::vector<S> s;
			double prev = 0;
			for (int i = 0; i < 20 * fps; i++) {
				S x;
				x.ts = i / fps;
				x.got = std::max(prev, x.ts + .034 + std::min(J(g), .03));
				prev = x.got;
				x.p = truth(x.ts, amp);
				x.p.p = x.p.p + F3{N(g), N(g), N(g)} * .0008f;
				x.p.q = norm(Motion::exp(F3{N(g), N(g), N(g)} * .008f) * x.p.q);
				x.f = norm(Motion::exp(F3{0, 0, N(g) * .015f}) * finger(x.ts));
				s.push_back(x);
			}
			const double back = .050, photon = .035;
			for (int mode = 0; mode < 2; mode++) {
				Motion m;
				size_t k = 0;
				Pose lp{};
				F3 lv{};
				double lt = 0;
				bool have = false;
				Pose b[31]{};
				for (auto &x : b) {
					x.q = {0, 0, 0, 1};
				}
				Q4 lf{0, 0, 0, 1};
				std::vector<Pose> out;
				std::vector<Q4> fo;
				std::vector<double> T;
				double tick = 0;
				for (int i = 90; i < 19 * 90; i++) {
					const double now = i / 90.;
					Pose o;
					Q4 fq;
					if (mode == 0) {
						while (k < s.size() && s[k].got <= now) {
							const auto &x = s[k++];
							if (have) {
								const F3 v = (x.p.p - lp.p) * (float)(1 / (x.ts - lt));
								lv = lv * .4f + v * .6f;
							}
							lp = x.p;
							lt = x.ts;
							have = true;
							lf = x.f;
						}
						const float f = Motion::fade(len(lv), .05f, .3f);
						o = {lp.p + lv * (f * (float)(now + photon - back - lt)), lp.q};
						fq = lf;
					} else {
						for (; tick <= now; tick += .004) {
							while (k < s.size() && s[k].got <= tick) {
								const auto &x = s[k++];
								b[7].q = x.f;
								m.add(tick, tick - back, x.ts, x.p, b);
							}
							if (m.ok) {
								m.bones(tick);
							}
						}
						o = m.at(now, now - back);
						o.p = o.p + m.vel() * (float)photon;
						o.q = norm(Motion::exp(m.ang() * (float)photon) * o.q);
						fq = m.bone[7].q;
					}
					if (i > 180) {
						out.push_back(o);
						fo.push_back(fq);
						T.push_back(now);
					}
				}
				// запаздывание: лучший сдвиг; дрожь: излом пути от кадра к кадру против настоящего
				auto lag = [&](auto err) {
					double best = 1e9, at = 0;
					for (double d = -.02; d < .12; d += .002) {
						double e = 0;
						for (size_t i = 0; i < T.size(); i++) {
							e += err(i, T[i] - d);
						}
						if (e < best) {
							best = e, at = d;
						}
					}
					return std::pair<double, double>(at, std::sqrt(best / T.size()));
				};
				auto pl = lag([&](size_t i, double t) {
					const float x = len(out[i].p - truth(t, amp).p);
					return (double)x * x;
				});
				auto rl = lag([&](size_t i, double t) {
					const float x = angle(out[i].q, truth(t, amp).q);
					return (double)x * x;
				});
				auto fl = lag([&](size_t i, double t) {
					const float x = angle(fo[i], finger(t));
					return (double)x * x;
				});
				double jp = 0, jr = 0, jf = 0;
				for (size_t i = 1; i + 1 < T.size(); i++) {
					jp += std::pow(len(out[i + 1].p - out[i].p * 2 + out[i - 1].p), 2);
					const F3 a = Motion::log(norm(out[i + 1].q * inv(out[i].q))),
							 c = Motion::log(norm(out[i].q * inv(out[i - 1].q)));
					jr += std::pow(57.3f * len(a - c), 2);
					const F3 e = Motion::log(norm(fo[i + 1] * inv(fo[i]))),
							 h = Motion::log(norm(fo[i] * inv(fo[i - 1])));
					jf += std::pow(57.3f * len(e - h), 2);
				}
				const double n = T.size();
				printf("%2.0f/с, взмах %2.0f см, %s | место: отстаёт %3.0f мс, ошибка %.1f мм, рывок %.2f мм | "
					   "поворот: %3.0f мс, %.1f°, рывок %.2f° | палец: %3.0f мс, %.1f°, рывок %.2f°\n",
					   fps, amp * 100, mode ? "новый " : "старый", 1000 * pl.first, 1000 * pl.second,
					   1000 * std::sqrt(jp / n), 1000 * rl.first, rl.second, std::sqrt(jr / n), 1000 * fl.first,
					   fl.second, std::sqrt(jf / n));
			}
		}
	}
}
