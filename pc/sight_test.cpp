// SPDX-License-Identifier: Unlicense
// sight_test r1.bin [r2.bin ...] : проверка совмещения по камерам на записях с трекером-эталоном. Мир станций нарочно
// повёрнут и сдвинут, правда известна
#include "sight.h"
#include <chrono>
using namespace align;

struct Rec
{
	std::vector<Spot> st;
	std::vector<Ray> r;
};

static Rec load(const char *f)
{
	Rec o;
	FILE *h = fopen(f, "rb");
	if (!h) {
		printf("нет %s\n", f);
		exit(2);
	}
	int n[2];
	fread(n, 4, 2, h);
	for (int i = 0; i < n[0]; i++) {
		char s[16];
		double d[7];
		fread(s, 1, 16, h);
		fread(d, 8, 7, h);
		o.st.push_back({s, {d[0], d[1], d[2]}, unit({d[3], d[4], d[5], d[6]})});
	}
	for (int i = 0; i < n[1]; i++) {
		double d[14];
		fread(d, 8, 14, h);
		Ray r;
		r.t = d[0];
		r.cam = (int)d[1];
		r.o = {d[2], d[3], d[4]};
		r.q = unit({d[5], d[6], d[7], d[8]});
		r.r = {d[9], d[10], d[11]};
		r.w = d[12];
		r.size = (float)d[13];
		o.r.push_back(r);
	}
	fclose(h);
	return o;
}

// мир станций: комната = T(станции)
static Shift T;

static std::vector<Spot> moved(std::vector<Spot> s)
{
	for (auto &x : s) {
		x.p = rot(inv(T.r), x.p - T.t) * (1 / T.s);
		x.q = inv(T.r) * x.q;
	}
	return s;
}

static std::vector<Ray> cut(const std::vector<Ray> &r, double a, double b, double every = 1)
{
	std::vector<Ray> o;
	double last = -9;
	bool take = false;
	int k = 0;
	for (auto &x : r) {
		if (x.t < a || x.t >= b) {
			continue;
		}
		if (x.t > last + .02) {
			last = x.t, take = k++ % (int)every == 0;
		}
		if (take && x.w < 100) {
			o.push_back(x);
		}
	}
	return o;
}

static double wrong(const Shift &m, V at, double *deg = nullptr)
{
	const V src = rot(inv(T.r), at - T.t) * (1 / T.s);
	if (deg) {
		*deg = len(logq(inv(T.r) * m.r)) * Sight::DEG;
	}
	return len(go(m, src) - at) * 1000;
}

static bool level = false;
static int bad = 0, n = 0;
static double promised = 0, real = 0;

static void ck(const char *n, bool ok, const char *more)
{
	printf("%s %s: %s\n", ok ? "ок  " : "СБОЙ", n, more);
	bad += !ok;
}

static double ms(std::chrono::steady_clock::time_point a)
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
}

static Shift nudge(double deg, double mm)
{
	Shift m = T;
	const V c{.9, 1.7, -1};
	const Q w = expq({.002, deg / Sight::DEG, -.002});
	m.r = unit(w * T.r);
	m.t = c + rot(w, T.t - c) + V{mm * .7e-3, mm * .2e-3, -mm * .7e-3};
	return m;
}

int main(int c, char **v)
{
	char b[300];
	T.s = 1.007;
	T.r = expq({.006, 2.3, -.004});
	T.t = {1.4, 2.6, -.8};
	Rec a = load(v[1]);
	const auto st = moved(a.st);
	const double end = a.r.back().t;
	Look look;
	{
		const auto t = std::chrono::steady_clock::now();
		const auto r = cut(a.r, 0, end * .6, 2);
		const double e = Sight::learn(r, st, T, look);
		snprintf(
			b, sizeof b,
			"промах на отложенных %.3f° (%zu точек, %.0f мс); камеры ° %.2f %.2f %.2f %.2f; пятно %s %.0f %.0f %.0f мм",
			e, r.size(), ms(t), std::hypot(look.eye[0].c[0], look.eye[0].c[1], look.eye[0].c[2]) * 57.3,
			std::hypot(look.eye[1].c[0], look.eye[1].c[1], look.eye[1].c[2]) * 57.3,
			std::hypot(look.eye[2].c[0], look.eye[2].c[1], look.eye[2].c[2]) * 57.3,
			std::hypot(look.eye[3].c[0], look.eye[3].c[1], look.eye[3].c[2]) * 57.3, st[0].name.c_str(),
			look.of(st[0].name).x * 1e3, look.of(st[0].name).y * 1e3, look.of(st[0].name).z * 1e3);
		ck("эталон выучен", e < .16, b);
		printf("      огоньки: A %.0f %.0f %.0f  B %.0f %.0f %.0f мм\n", look.lamp[1].x * 1e3, look.lamp[1].y * 1e3,
			   look.lamp[1].z * 1e3, look.lamp[2].x * 1e3, look.lamp[2].y * 1e3, look.lamp[2].z * 1e3);
	}
	// limit 0: отказаться можно, соврать о своей ошибке нельзя
	auto test = [&](const char *name, const std::vector<Ray> &r, const std::vector<Spot> &s, Shift from, double limit,
					const Look &l) {
		const auto t = std::chrono::steady_clock::now();
		const Seen o = Sight::find(r, s, l, from, true, level);
		const double q = ms(t);
		V m = Sight::middle(r);
		double dg = 9;
		const double belt = o.ok ? wrong(o.m, {m.x, 1.7, m.z}, &dg) : 999,
					 feet = o.ok ? wrong(o.m, {m.x, .75, m.z}) : 999;
		snprintf(b, sizeof b,
				 "%s пояс %.1f мм, ступни %.1f, поворот %.2f° | сам обещал ±%.1f мм %.2f°; станций %d, точек %d из "
				 "%zu, промах %.2f°, %.0f мс %s",
				 o.ok ? "" : "нет:", belt, feet, dg, o.err, o.yaw, o.stations, o.rays, r.size(), o.miss, q,
				 o.why.c_str());
		const bool honest = !o.ok || belt < std::max(3., 2.2 * o.err);
		ck(name, honest && (limit > 0 ? o.ok && belt < limit : true), b);
		if (o.ok) {
			promised += o.err * o.err;
			real += belt * belt;
			n++;
		}
		return o;
	};
	puts("== от близкого приближения (1,5°, 5 см), куски, которых эталон не видел");
	for (double w : {30., 15., 8.}) {
		for (double t = end * .6 + 1; t + w <= end; t += w) {
			snprintf(b, sizeof b, "%.0f с с %.0f-й", w, t);
			char n[64];
			strcpy(n, b);
			test(n, cut(a.r, t, t + w, 3), st, nudge(1.5, 50), w > 20 ? 5 : 0, look);
		}
	}
	level = true;
	puts("== наклон известен: хватает двух станций");
	for (double w : {60., 30., 15.}) {
		for (double t = end * .6 + 1; t + w <= end; t += w) {
			snprintf(b, sizeof b, "%.0f с с %.0f-й", w, t);
			char n[64];
			strcpy(n, b);
			Shift f = nudge(1.2, 40);
			{
				const Q q = expq({0, 1.2 / Sight::DEG, 0});
				const V c{.9, 1.7, -1};
				f.r = unit(q * T.r);
				f.t = c + rot(q, T.t - c) + V{.03, .01, -.03};
			}
			test(n, cut(a.r, t, t + w, 3), st, f, 0, look);
		}
	}
	level = false;
	puts("== без всякого приближения");
	for (double t : {end * .6 + 1, end * .3}) {
		const auto r = cut(a.r, t, t + 25, 3);
		Shift m;
		double vote = 0;
		const auto q = std::chrono::steady_clock::now();
		const bool ok = Sight::search(r, st, look, m, &vote);
		double dg = 0;
		const double e = ok ? wrong(m, {.9, 1.7, -1}, &dg) : 999;
		snprintf(b, sizeof b, "%s пояс %.1f мм, поворот %.2f°, соперник %.2f, %.0f мс", ok ? "" : "НЕ НАЙДЕНО", e, dg,
				 vote, ms(q));
		ck("поиск с нуля", ok && e < 12, b);
	}
	puts("== помехи");
	{
		const auto r = cut(a.r, end * .6 + 1, end, 3);
		auto s = st;
		s.erase(s.begin());
		test("одной станции нет", r, s, nudge(1, 30), 9, look);
		s = st;
		s[3].p = s[3].p + V{.25, -.1, .1};
		test("одну станцию сдвинули на 28 см", r, s, nudge(.3, 10), 12, look);
		s = st;
		for (auto &x : s) {
			x.p = x.p + V{0, 0, 0};
		}
		auto q = r;
		for (auto &x : q) {
			x.r = rot(expq({.35, .2, 0}), x.r);
		}
		test("станции выключены, одни лампы", q, st, nudge(.5, 10), 0, look);
		Shift m;
		const bool f = Sight::search(q, st, look, m);
		ck("поиск по одним лампам молчит", !f || wrong(m, {.9, 1.7, -1}) < 15, f ? "нашёл ложное" : "ничего не нашёл");
	}
	for (int i = 2; i < c; i++) {
		Rec d = load(v[i]);
		printf("== другая запись: %s\n", v[i]);
		const auto s = moved(d.st);
		test("первые 20 с (тряска, перекрытия)", cut(d.r, 0, 20, 2), s, nudge(1.5, 50), 0, look);
	}
	printf("в среднем обещал %.1f мм, вышло %.1f мм (%d проб)\n", std::sqrt(promised / std::max(n, 1)),
		   std::sqrt(real / std::max(n, 1)), n);
	printf("ИТОГ: %s\n", bad ? "ЕСТЬ СБОИ" : "всё прошло");
	return bad;
}
