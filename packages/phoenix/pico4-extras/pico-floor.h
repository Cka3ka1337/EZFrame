// SPDX-License-Identifier: Unlicense
// pico-floor.h: уровень пола по контроллеру, который положили на пол. Нижняя точка его корпуса (hull.h) в сырых осях
// шлема = пол. Без OpenVR внутри: проверяется floor_test.cpp
#pragma once
#include "hull.h"
#include <algorithm>
#include <cmath>
#include <vector>

struct FloorFinder
{
	static constexpr double HOLD = 2.0, FAR = .85,
							LIMIT = 90; // с неподвижности; дальше FAR м камеры меряют высоту грубо; с на всё

	enum Kind { NOTHING, CLOSER, DONE, TIMEOUT };

	struct Event
	{
		Kind kind = NOTHING;
		float floor = 0, spread = 0;
	};

	struct Sample
	{
		double t;
		float low, p[3], up[3], fw[3];
	};

	bool on = false;
	double began = 0, told = -99;
	float level = 0;
	std::vector<Sample> w[2];

	void start(double now, float floor_now)
	{
		on = true;
		began = now;
		told = -99;
		level = floor_now;
		w[0].clear();
		w[1].clear();
	}

	static float lowest(int hand, const float m[3][4])
	{
		float y = 1e9f;
		auto go = [&](const float (*h)[3], size_t n) {
			for (size_t i = 0; i < n; i++) {
				y = std::min(y, m[1][0] * h[i][0] + m[1][1] * h[i][1] + m[1][2] * h[i][2] + m[1][3]);
			}
		};
		if (hand) {
			go(HULL_RIGHT, sizeof HULL_RIGHT / sizeof *HULL_RIGHT);
		} else {
			go(HULL_LEFT, sizeof HULL_LEFT / sizeof *HULL_LEFT);
		}
		return y;
	}

	// каждый шаг для каждого контроллера: m = сырая поза 3x4, ok = камеры его видят; head = голова в тех же осях
	Event step(double now, int hand, const float m[3][4], bool ok, const float head[3])
	{
		Event e;
		if (!on) {
			return e;
		}
		if (now - began > LIMIT) {
			on = false;
			e.kind = TIMEOUT;
			return e;
		}
		auto &v = w[hand];
		if (!ok) {
			v.clear();
			return e;
		}
		Sample s;
		s.t = now;
		s.low = lowest(hand, m);
		for (int i = 0; i < 3; i++) {
			s.p[i] = m[i][3], s.up[i] = m[i][1], s.fw[i] = m[i][2];
		}
		// шевельнулся: начать заново. Рука не держит неподвижнее 1–2 мм две секунды подряд
		if (!v.empty()) {
			const Sample &a = v.front();
			float d = 0, r = 0;
			for (int i = 0; i < 3; i++) {
				d += (s.p[i] - a.p[i]) * (s.p[i] - a.p[i]),
					r += (s.up[i] - a.up[i]) * (s.up[i] - a.up[i]) + (s.fw[i] - a.fw[i]) * (s.fw[i] - a.fw[i]);
			}
			if (std::sqrt(d) > .004f || std::sqrt(r) > .012f || std::fabs(s.low - a.low) > .004f) {
				v.clear();
			}
		}
		// стол, полка, на голове
		v.push_back(s);
		const double still = now - v.front().t;
		const float dist = std::sqrt((head[0] - s.p[0]) * (head[0] - s.p[0]) + (head[1] - s.p[1]) * (head[1] - s.p[1]) +
									 (head[2] - s.p[2]) * (head[2] - s.p[2]));
		if (std::fabs(s.low - level) > .6f || head[1] - s.low < .2f) {
			return e;
		}
		if (dist > FAR) {
			if (still > 1 && now - told > 4) {
				told = now;
				e.kind = CLOSER;
			}
			v.erase(v.begin(), v.end() - 1);
			v.front().t = now - std::min(still, 1.2);
			return e;
		}
		if (still < HOLD || v.size() < 15) {
			return e;
		}
		std::vector<float> y;
		for (auto &q : v) {
			y.push_back(q.low);
		}
		std::sort(y.begin(), y.end());
		e.kind = DONE;
		e.floor = y[y.size() / 2];
		e.spread = y[y.size() * 9 / 10] - y[y.size() / 10];
		on = false;
		return e;
	}
};
