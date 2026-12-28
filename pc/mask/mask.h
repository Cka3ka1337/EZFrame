// SPDX-License-Identifier: Unlicense
// Маска невидимой области Pico 4: круг линзы (24 угла, радиус из сетки заводского композитора, tan 52° = 0.065/0.0508),
// обрезанный кадром. Верна при любом обзоре
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

struct V2
{
	float u, v;
};

// градусы от оси взгляда, все > 0
struct Fov
{
	double l = 53.3, r = 53.3, t = 53.3, b = 53.3;

	bool operator==(const Fov &o) const { return l == o.l && r == o.r && t == o.t && b == o.b; }
};

enum { RING = 24 };

// kind: 0 скрытое, 1 видимое, 2 контур (порядок EHiddenAreaMeshType)
inline std::vector<V2> make_mask(double lens_deg, const Fov &f, int kind)
{
	struct P
	{
		double x, y;
	};

	const double D = 3.14159265358979323846 / 180, R = std::tan(lens_deg * D), L = -std::tan(f.l * D),
				 Ri = std::tan(f.r * D), T = std::tan(f.t * D), B = -std::tan(f.b * D);
	std::vector<P> g;
	for (int i = 0; i < RING; i++) {
		const double a = i * 15 * D;
		g.push_back({(2 * R * std::cos(a) - Ri - L) / (Ri - L), (2 * R * std::sin(a) - T - B) / (T - B)});
	}
	// обрезка краем кадра
	for (int k = 0; k < 4; k++) {
		auto d = [&](const P &p) { return k == 0 ? 1 - p.x : k == 1 ? 1 - p.y : k == 2 ? 1 + p.x : 1 + p.y; };
		std::vector<P> o;
		for (size_t i = 0; i < g.size(); i++) {
			const P p = g[i], q = g[(i + 1) % g.size()];
			const double a = d(p), b = d(q);
			if (a >= 0) {
				o.push_back(p);
			}
			if ((a > 0 && b < 0) || (a < 0 && b > 0)) {
				const double t = a / (a - b);
				o.push_back({p.x + t * (q.x - p.x), p.y + t * (q.y - p.y)});
			}
		}
		g = o;
	}
	std::vector<V2> o;
	auto put = [&](P p) { o.push_back({(float)(.5 + .5 * p.x), (float)(.5 - .5 * p.y)}); };
	auto tri = [&](P a, P b, P c) {
		if (std::fabs((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y)) > 1e-6) {
			put(a);
			put(b);
			put(c);
		}
	};
	const size_t n = g.size();
	if (kind == 2) {
		for (auto &p : g) {
			put(p);
		}
		return o;
	}
	if (kind == 1) {
		const P c{-(Ri + L) / (Ri - L), -(T + B) / (T - B)};
		for (size_t i = 0; i < n; i++) {
			tri(c, g[i], g[(i + 1) % n]);
		}
		return o;
	}
	// Кольцо между многоугольником и кадром: каждая сторона с углом кадра, куда смотрит её нормаль; при смене угла
	// треугольник вдоль края кадра
	auto corner = [&](size_t i) {
		const P p = g[i % n], q = g[(i + 1) % n];
		return P{q.y - p.y >= 0 ? 1. : -1., p.x - q.x >= 0 ? 1. : -1.};
	};
	for (size_t i = 0; i < n; i++) {
		const P c = corner(i), d = corner(i + 1), q = g[(i + 1) % n];
		tri(g[i], q, c);
		if (c.x != d.x && c.y != d.y) {
			const P m{std::fabs(q.x) > std::fabs(q.y) ? c.x : d.x, std::fabs(q.x) > std::fabs(q.y) ? d.y : c.y};
			tri(q, m, c);
			tri(q, d, m);
		} else if (c.x != d.x || c.y != d.y) {
			tri(q, d, c);
		}
	}
	return o;
}

inline double tri_area(const V2 *p, size_t n, double *lo = nullptr)
{
	double s = 0, mn = 1, mx = -1;
	for (size_t i = 0; i + 2 < n; i += 3) {
		const double a =
			.5 * ((p[i + 1].u - p[i].u) * (p[i + 2].v - p[i].v) - (p[i + 2].u - p[i].u) * (p[i + 1].v - p[i].v));
		s += std::fabs(a);
		mn = std::min(mn, a);
		mx = std::max(mx, a);
	}
	if (lo) {
		*lo = mn * mx; /* > 0: все одной закрутки */
	}
	return s;
}
