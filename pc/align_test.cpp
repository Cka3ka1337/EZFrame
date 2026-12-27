// SPDX-License-Identifier: Unlicense
// align_test: проверка решателя. align_test sim            подставные движения с шумом, качанием мира и отставанием
//             align_test rec файл.bin голова|контроллер  запись: строки double {устройство, t, px,py,pz, qw,qx,qy,qz}
//             (0 голова, 1 опора, 2 трекер)
#include "align.h"
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
using namespace align;

static double ms()
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static void show(const char *n, const Fit &f)
{
	printf("%s: %s, %d отсч за %.0f с | остаток %.1f мм %.2f° | ошибка 1σ: верт %.3f° накл %.3f° место %.2f мм масштаб "
		   "%.4f плечо %.2f мм | масштаб %.4f дальность %+.4f часы %+.1f мс | размах %.2f м, высота %.2f м\n",
		   n, f.ok ? "есть" : "НЕТ", f.n, f.seconds, f.rp, f.rq, f.yaw, f.tilt, f.pos, f.ss, f.lever, f.s, f.k,
		   f.tau * 1000, f.spread, f.high);
}

struct World
{
	Q ra;
	V ta;
	double s, tau, k;
	V d;
	Q q;
};

static void make(const World &w, double T, unsigned seed, bool walk, double wob, std::vector<Row> &rows, Track &trk,
				 Track &ctl)
{
	std::mt19937 g(seed);
	std::normal_distribution<double> n;
	std::uniform_real_distribution<double> u(0, 6.28);
	double ph[12];
	for (double &x : ph) {
		x = u(g);
	}
	auto head = [&](double t) {
		return walk ? V{.7 * std::sin(.21 * t + ph[0]), 1.6 + .02 * std::sin(1.9 * t), .7 * std::cos(.17 * t + ph[1])}
					: V{.03 * std::sin(.3 * t), 1.6, .02 * std::cos(.4 * t)};
	};
	auto true_ctl = [&](double t) {
		const double yaw = .5 * t + .8 * std::sin(.7 * t + ph[2]);
		const V h = head(t);
		Pose p;
		p.t = t;
		p.p = h + V{std::sin(yaw) * (.45 + .1 * std::sin(1.3 * t + ph[3])), -.35 + .28 * std::sin(1.9 * t + ph[4]),
					std::cos(yaw) * (.45 + .1 * std::cos(1.1 * t))};
		p.q = expq({0, yaw, 0}) *
			  expq({.7 * std::sin(1.7 * t + ph[5]), .6 * std::sin(2.1 * t + ph[6]), .8 * std::sin(1.4 * t + ph[7])});
		return p;
	};
	Q wq;
	V wp;
	for (double t = 0; t < T; t += 1 / 90.) {
		const Pose c = true_ctl(t);
		const V a{std::sin(.13 * t + ph[8]) + .6 * std::sin(.41 * t + ph[9]),
				  std::sin(.11 * t + ph[10]) + .6 * std::sin(.37 * t + ph[11]), std::sin(.17 * t + ph[8])};
		wq = expq(a * (wob / 57.3)); /* мир шлема качается вокруг головы */
		const V h = head(t);
		auto sway = [&](V p) { return h + rot(wq, p - h); };
		const V m = sway(c.p);
		Row r;
		r.t = t;
		r.h = h;
		r.pc = h + (m - h) * (1 / (1 - w.k)) + V{n(g), n(g), n(g)} * .0018;
		r.qc = wq * c.q * expq(V{n(g), n(g), n(g)} * .004);
		rows.push_back(r);
		ctl.push_back({t, r.pc, r.qc});
	}
	for (double t = -.5; t < T + .5; t += 1 / 250.) {
		const Pose c = true_ctl(t - w.tau); /* s Ra pl + ta = p + R d */
		const V p = c.p + rot(c.q, w.d);
		Pose l;
		l.t = t;
		l.p = rot(inv(w.ra), p - w.ta) * (1 / w.s) + V{n(g), n(g), n(g)} * .0006;
		l.q = inv(w.ra) * c.q * w.q * expq(V{n(g), n(g), n(g)} * .0008);
		trk.push_back(l);
	}
}

static double yaw_of(Q q)
{
	const V z = rot(q, {0, 0, 1});
	return std::atan2(z.x, z.z) * 57.29578;
}

int main(int c, char **v)
{
	if (c > 1 && !strcmp(v[1], "sim")) {
		int bad = 0;
		double worst = 0;
		for (int k = 0; k < 8; k++) {
			World w{expq({.004, 2.3 - k, -.003}),
					{1.1, .3, -2.},
					1 + .004 * (k % 3 - 1),
					.018 - .006 * k,
					k % 2 ? .003 : 0.,
					{.02, -.03, .09},
					expq({.4, -1.2, .8})};
			std::vector<Row> r;
			Track b, a;
			const double T = k < 4 ? 30 : 60;
			make(w, T, 7 + k, k % 4 != 0, .15, r, b, a);
			const double t0 = ms();
			const Twin tw = twin(a, b, T / 2, T / 2 + 3);
			Options o;
			o.lag = tw.lag;
			const Fit f = fit(r, b, o);
			const double el = ms() - t0;
			char nm[64];
			snprintf(nm, sizeof nm, "№%d %2.0f с %s", k, T, k % 4 ? "с ходьбой" : "на месте ");
			show(nm, f);
			const V body = f.centre - V{0, .5, 0}, src = rot(inv(w.ra), body - w.ta) * (1 / w.s),
					got = rot(f.ra, src) * f.s + f.ta;
			const Q dq = f.ra * inv(w.ra);
			const V e = logq(dq) * 57.29578;
			const double ed = len(got - body) * 1000;
			printf("      похожесть %.4f, сдвиг часов %.0f мс | ПРАВДА: верт %+.3f° накл %+.3f° %+.3f°, место на поясе "
				   "%.1f мм, масштаб %+.4f, часы %+.1f мс, плечо %.1f мм | %.0f мс счёта\n",
				   tw.corr, tw.lag * 1000, e.y, e.x, e.z, ed, f.s - w.s, (f.tau - w.tau) * 1000, len(f.d - w.d) * 1000,
				   el);
			worst = std::max(worst, std::fabs(e.y));
			bad += !f.ok || std::fabs(e.y) > .15 || ed > 4;
		}
		printf("ИТОГ: худший поворот %.3f°, провалов %d\n", worst, bad);
		return bad;
	}
	if (c > 3) {
		FILE *F = fopen(v[2], "rb");
		if (!F) {
			return 2;
		}
		const bool hd = std::string(v[3]) == "голова" || std::string(v[3]) == "head";
		Track h, a, b;
		double x[9];
		while (fread(x, 8, 9, F) == 9) {
			Pose p{x[1], {x[2], x[3], x[4]}, unit({x[5], x[6], x[7], x[8]})};
			(x[0] == 0 ? h : x[0] == 1 ? a : b).push_back(p);
		}
		fclose(F);
		if (hd) {
			a = h;
		}
		const double T0 = a.front().t, T1 = a.back().t;
		const Twin tw = twin(a, b, T0 + 2, T1 - 2);
		printf("запись %.0f с, похожесть %.4f, часы %+.0f мс, скорость %.2f рад/с\n", T1 - T0, tw.corr, tw.lag * 1000,
			   tw.rate);
		Options o;
		o.head = hd;
		o.lag = tw.lag;
		auto part = [&](double t0, double t1) {
			std::vector<Row> r;
			for (const Pose &p : a) {
				if (p.t >= t0 && p.t < t1) {
					Pose q{p};
					if (!hd && !at(h, p.t, q)) {
						continue;
					}
					r.push_back({p.t, p.p, q.p, p.q});
				}
			}
			return fit(r, b, o);
		};
		const Fit all = part(T0, T1);
		show("вся запись", all);
		for (double W : {10., 20., 30., 60.}) {
			double sy = 0, st = 0, sp = 0, py = 0, pp = 0;
			int n = 0;
			for (double t = T0; t + W <= T1 + .1; t += W) {
				const Fit f = part(t, t + W);
				if (!f.ok) {
					continue;
				}
				const V e = logq(f.ra * inv(all.ra)) * 57.29578;
				const V body = all.centre - V{0, .5, 0}, src = rot(inv(all.ra), body - all.ta) * (1 / all.s),
						g = rot(f.ra, src) * f.s + f.ta;
				sy += e.y * e.y;
				st += e.x * e.x + e.z * e.z;
				sp += dot(g - body, g - body);
				py += f.yaw * f.yaw;
				pp += f.pos * f.pos;
				n++;
			}
			if (n > 1) {
				printf("   куски по %2.0f с (%2d): разброс поворота %.3f° (сам обещал %.3f°), наклона %.3f°, места на "
					   "поясе %.1f мм (обещал %.1f)\n",
					   W, n, std::sqrt(sy / n), std::sqrt(py / n), std::sqrt(st / n), std::sqrt(sp / n) * 1000,
					   std::sqrt(pp / n));
			}
		}
		return 0;
	}
	return 1;
}
