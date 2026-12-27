// SPDX-License-Identifier: Unlicense
// sight_live_test r1.bin : живая часть (sight_live.h) на записи: выучить эталон при трекере на голове, найти себя в
// новой комнате, не портить при выключенных станциях. Поправки по правилам и сдвиг карты: sight_long_test
#include "sight_live.h"
#include <cstdlib>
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

static Shift T;
static int bad = 0;

static void ck(const char *n, bool ok, const char *m)
{
	printf("%s %s: %s\n", ok ? "ок  " : "СБОЙ", n, m);
	bad += !ok;
}

static double wrong(const Shift &m, V at, const Shift &t = T)
{
	const V src = rot(inv(t.r), at - t.t) * (1 / t.s);
	return len(go(m, src) - at) * 1000;
}

static double clk;

static void setup(Live &l, Watch &w, const std::vector<Spot> &st, const char *f)
{
	l.file = f;
	l.log = [](const char *s) { printf("      %5.0f с  %s\n", clk, s); };
	w.file = "sight_test.txt";
	w.log = l.log;
	w.load();
	int i = 20;
	for (auto &s : st) {
		l.pose(i++, BASE, s.name.c_str(), 0, s.p, s.q, true);
	}
}

static double spent, worst;

static void run(Live &l, Watch &w, const std::vector<Ray> &r, double a, double b, int every, bool teach = false)
{
	size_t i = 0;
	int set = -1;
	double last = -1;
	for (double t = a; t < b; t += .2) {
		clk = t;
		std::vector<Ray> v;
		for (; i < r.size() && r[i].t < t + .2; i++) {
			if (r[i].t < t) {
				continue;
			}
			if (r[i].t > last + .02) {
				last = r[i].t, set++;
			}
			if (set % every || r[i].w > 100) {
				continue;
			}
			Ray x = r[i];
			v.push_back(x);
		}
		w.add(v, 5, t);
		l.tick(t, 777);
		if (teach) {
			l.state = Live::REFINE, l.proved = t; /* трекер на голове подтверждает прямо сейчас */
		}
		const auto q = clock();
		w.tick(t, l);
		if (teach) {
			l.state = Live::IDLE;
		}
		const double ms = (clock() - q) * 1000. / CLOCKS_PER_SEC;
		spent += ms;
		worst = std::max(worst, ms);
	}
}

int main(int c, char **v)
{
	char b[200];
	Rec a = load(v[1]);
	const double end = a.r.back().t;
	T.s = 1.007;
	T.r = expq({.006, 2.3, -.004});
	T.t = {1.4, 2.6, -.8};
	auto st = a.st;
	for (auto &x : st) {
		x.p = rot(inv(T.r), x.p - T.t) * (1 / T.s);
		x.q = inv(T.r) * x.q;
	}
	const V at{.9, 1.7, -1};
	std::remove("sight_test.txt");
	std::remove("slt.txt");
	{
		puts("== трекер на голове: учёба");
		Live l;
		Watch w;
		setup(l, w, st, "slt.txt");
		l.tick(0, 777);
		l.adopt(T, 2, "т");
		run(l, w, a.r, 0, end * .6, 3, true);
		snprintf(b, sizeof b, "учился %d раз, промах %.3f°", w.learned, w.look.err);
		ck("эталон есть", w.learned > 0 && w.look.ok, b);
		ck("совмещение не тронуто", w.applied == 0 && wrong(l.cur, at) < .01, "0");
	}
	{
		puts("== новая комната, калибровки нет совсем");
		std::remove("slt.txt");
		Live l;
		Watch w;
		setup(l, w, st, "slt.txt");
		run(l, w, a.r, end * .3, end, 3);
		snprintf(b, sizeof b, "%s ошибка %.1f мм, поправок %d", l.on ? "" : "не найдено", l.on ? wrong(l.cur, at) : 999,
				 w.applied);
		ck("найдено с нуля", l.on && wrong(l.cur, at) < 7, b);
	}
	{
		puts("== станции выключены: одни лампы");
		std::remove("slt.txt");
		Live l;
		Watch w;
		setup(l, w, st, "slt.txt");
		l.tick(0, 777);
		l.adopt(T, 2, "т");
		l.proved = -1;
		auto r = a.r;
		std::vector<int> own;
		Sight::claim(r, a.st, w.look, Shift{}, 2, own);
		std::vector<Ray> k;
		for (size_t i = 0; i < r.size(); i++) {
			if (own[i] < 0) {
				k.push_back(r[i]);
			}
		}
		run(l, w, k, 0, end, 3);
		snprintf(b, sizeof b, "точек ламп %zu, поправок %d, ошибка %.1f мм", k.size(), w.applied, wrong(l.cur, at));
		ck("ничего не испортил", w.applied == 0, b);
	}
	std::remove("sight_test.txt");
	std::remove("slt.txt");
	printf("счёт: %.1f мс на секунду, худший раз %.0f мс\nИТОГ: %s\n", spent / (end * 4), worst,
		   bad ? "ЕСТЬ СБОИ" : "всё прошло");
	return bad;
}
