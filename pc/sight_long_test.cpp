// SPDX-License-Identifier: Unlicense
// sight_long_test эталон.txt правда(align.txt) запись.bin ... : правила живой части на длинной сборной записи разных
// сеансов (мир станций и калибровка одни): калибровку по трекеру зря не трогать, настоящий сдвиг исправить, без
// калибровки найти самому
#include "sight_live.h"
#include <ctime>
using namespace align;
static std::vector<Spot> st;
static std::vector<Ray> all;
static double total;
static int bad;

static void add(const char *f)
{
	FILE *h = fopen(f, "rb");
	if (!h) {
		printf("нет %s\n", f);
		exit(2);
	}
	int n[2];
	fread(n, 4, 2, h);
	std::vector<Spot> s0;
	for (int i = 0; i < n[0]; i++) {
		char s[16];
		double d[7];
		fread(s, 1, 16, h);
		fread(d, 8, 7, h);
		s0.push_back({s, {d[0], d[1], d[2]}, unit({d[3], d[4], d[5], d[6]})});
	}
	if (st.empty()) {
		st = s0;
	}
	const double t0 = total + (total > 0 ? 3 : 0);
	double last = -1;
	for (int i = 0; i < n[1]; i++) {
		double d[14];
		fread(d, 8, 14, h);
		Ray r;
		r.t = d[0] + t0;
		r.cam = (int)d[1];
		r.o = {d[2], d[3], d[4]};
		r.q = unit({d[5], d[6], d[7], d[8]});
		r.r = {d[9], d[10], d[11]};
		r.w = d[12];
		r.size = (float)d[13];
		all.push_back(r);
		total = r.t;
	}
	fclose(h);
}

static Shift T;
static double clk;

static double wrong(const Shift &m, V at, const Shift &t)
{
	const V src = rot(inv(t.r), at - t.t) * (1 / t.s);
	return len(go(m, src) - at) * 1000;
}

struct Out
{
	double end = 999, worst = 0, fixed = -1;
	int applied = 0;
};

static Out play(const char *name, const char *look, const Shift *start, const char *who, const Shift *jump, double when,
				bool quiet = false)
{
	Live l;
	Watch w;
	l.file = "slg.txt";
	std::remove("slg.txt");
	auto say = [&](const char *s) {
		if (!quiet) {
			printf("      %5.0f с  %s\n", clk, s);
		}
	};
	l.log = [](const char *) {};
	w.log = say;
	w.file = "slg_look.txt";
	{
		Look k;
		k.load(look);
		k.save(w.file);
	}
	w.load();
	int i = 20;
	for (auto &s : st) {
		l.pose(i++, BASE, s.name.c_str(), 0, s.p, s.q, true);
	}
	clk = 0;
	l.tick(0, 777);
	if (start) {
		l.adopt(*start, 3, who);
	}
	size_t k = 0;
	Out o;
	Shift tr = T;
	double lastset = -1;
	int set = 0;
	for (double t = .2; t < total + 5; t += .2) {
		clk = t;
		const bool j = jump && t > when;
		if (j) {
			tr.s = T.s;
			tr.r = unit(jump->r * T.r);
			tr.t = rot(jump->r, T.t) + jump->t;
		}
		std::vector<Ray> v;
		for (; k < all.size() && all[k].t < t; k++) {
			if (all[k].t > lastset + .02) {
				lastset = all[k].t, set++;
			}
			if (set % std::max(1, w.every(l) / 3)) {
				continue;
			}
			Ray x = all[k];
			if (j) {
				x.o = rot(jump->r, x.o) + jump->t, x.q = jump->r * x.q;
			}
			v.push_back(x);
		}
		w.add(v, 5, t);
		l.tick(t, 777);
		w.tick(t, l);
		V at{.9, 1.7, -1};
		if (j) {
			at = rot(jump->r, at) + jump->t;
		}
		const double e = l.on ? wrong(l.cur, at, tr) : 999;
		if (t > 60 && !jump) {
			o.worst = std::max(o.worst, e);
		}
		o.end = e;
		if (jump && j && o.fixed < 0 && e < 10) {
			o.fixed = t - when;
		}
	}
	o.applied = w.applied;
	std::remove("slg.txt");
	std::remove("slg_look.txt");
	return o;
}

int main(int c, char **v)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	for (int i = 3; i < c; i++) {
		add(v[i]);
	}
	Live l;
	l.file = v[2];
	l.load();
	for (auto &s : l.all) {
		if (s.room != 0 /* своя комната */) {
			T = s.m;
		}
	}
	printf("запись %.0f с, лучей %zu\n", total, all.size());
	char b[200];
	auto ck = [&](const char *n, bool ok) {
		printf("%s %s: %s\n", ok ? "ок  " : "СБОЙ", n, b);
		bad += !ok;
	};
	const V p{.9, 1.7, -1};
	auto near_ = [&](double deg, V d) {
		Shift m = T;
		const Q q = expq({0, deg / 57.3, 0});
		m.r = unit(q * T.r);
		m.t = p + rot(q, T.t - p) + d;
		return m;
	};
	{
		puts("== калибровка по трекеру верна");
		const Out o = play("", v[1], &T, "т", nullptr, 0);
		snprintf(b, sizeof b, "поправок %d, худшее %.1f мм", o.applied, o.worst);
		ck("не тронута", o.applied == 0);
	}
	{
		puts("== калибровка по трекеру чуть неточна (6 мм)");
		const Shift s = near_(.1, {.005, 0, .003});
		const Out o = play("", v[1], &s, "т", nullptr, 0);
		snprintf(b, sizeof b, "поправок %d", o.applied);
		ck("не тронута", o.applied == 0);
	}
	{
		puts("== карта шлема съехала на 4 см и 1° посреди игры");
		Shift J;
		J.r = expq({0, .0175, 0});
		J.t = {.04, 0, .01};
		const Out o = play("", v[1], &T, "т", &J, total * .35);
		snprintf(b, sizeof b, "исправлено через %.0f с, в конце %.1f мм", o.fixed, o.end);
		ck("исправлено", o.fixed > 0 && o.end < 9);
	}
	{
		puts("== карта шлема съехала на 1,5 см");
		Shift J;
		J.r = {};
		J.t = {.012, 0, .009};
		const Out o = play("", v[1], &T, "т", &J, total * .1);
		snprintf(b, sizeof b, "исправлено через %.0f с, в конце %.1f мм", o.fixed, o.end);
		ck("исправлено", o.fixed > 0 && o.end < 9);
	}
	{
		puts("== калибровки нет");
		const Out o = play("", v[1], nullptr, "", nullptr, 0);
		snprintf(b, sizeof b, "в конце %.1f мм, поправок %d", o.end, o.applied);
		ck("найдена сама", o.end < 9);
	}
	{
		puts("== прежняя калибровка от камер, грубая (2 см, 0,5°)");
		const Shift s = near_(.5, {.015, .005, -.012});
		const Out o = play("", v[1], &s, "к", nullptr, 0);
		snprintf(b, sizeof b, "в конце %.1f мм, поправок %d", o.end, o.applied);
		ck("уточнена", o.end < 9);
	}
	printf("ИТОГ: %s\n", bad ? "ЕСТЬ СБОИ" : "всё прошло");
	return bad;
}
