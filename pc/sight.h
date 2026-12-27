// SPDX-License-Identifier: Unlicense
// sight.h: совмещение «станции Vive → комната шлема» ПО КАМЕРАМ ШЛЕМА, без трекера на голове. Шлем присылает яркие
// точки кадров трекинга (pico-dualboot/src/sight): место камеры, её поворот, луч. Эталон (пятно каждой станции в её
// осях, поправки камер, масштаб) учится, пока трекер жёстко на голове и совмещение по нему хорошее. Дальше станции
// узнаются сами и держат совмещение.
#pragma once
#include "align_live.h"
#include <map>

namespace align {
// o: камера в комнате шлема; q: комната <- камера; r: луч в осях камеры; w: скорость головы, °/с
struct Ray
{
	double t = 0;
	int cam = 0;
	V o;
	Q q;
	V r;
	double w = 0;
	float size = 0;
};

// станция в своём мире (позы от OpenHouse)
struct Spot
{
	std::string name;
	V p;
	Q q;
};

// поправка линзы: поворот 3 (рад), растяжение 1 + c3 + c4 ρ² + c5 ρ⁴, перекос 2. По умолчанию среднее четырёх камер
// (27.12): кадр сдвинут на 1,3 строки, край растянут на 1 %
struct Eye
{
	double c[8] = {-.0052, 0, 0, -.003, .035, -.045, 0, 0};

	double operator[](int i) const { return c[i]; }

	double &operator[](int i) { return c[i]; }
};

// эталон; lens: линзы измерены (makeref.py), дальше почти не меняются
struct Look
{
	Eye eye[4];
	std::map<std::string, V> mark;
	V lamp[3] = {
		{0, 0, 0},
		{-.027, -.001, -.001},
		{-.003, -.012,
		 -.007}}; /* огоньки панели: вспышка и окна двух лазеров относительно неё, общие для всех станций 1.0 */
	Bases bases;
	double s = 1, err = 99;
	std::string when = "-";
	bool ok = false, lens = false, keep = false; /* keep: при учёбе держать пятна около прежних */

	// пятно любой станции 1.0: передняя панель
	static V usual() { return {0, -.0074, -.024}; }

	V of(const std::string &n) const
	{
		auto i = mark.find(n);
		return i == mark.end() ? usual() : i->second;
	}

	void save(const std::string &f) const
	{
		const std::string t = f + ".new";
		FILE *h = fopen(t.c_str(), "wb");
		if (!h) {
			return;
		}
		fprintf(h, "%s %s %.6f %.3f\n", lens ? "sight2" : "sight1", when.c_str(), s, err);
		for (auto &e : eye) {
			fprintf(h, "eye");
			for (double v : e.c) {
				fprintf(h, " %.7f", v);
			}
			fputc('\n', h);
		}
		for (auto &m : mark) {
			fprintf(h, "mark %s %.5f %.5f %.5f\n", m.first.c_str(), m.second.x, m.second.y, m.second.z);
		}
		for (int k = 1; k < 3; k++) {
			fprintf(h, "lamp %d %.5f %.5f %.5f\n", k, lamp[k].x, lamp[k].y, lamp[k].z);
		}
		for (auto &b : bases) {
			fprintf(h, "base %s %.5f %.5f %.5f\n", b.first.c_str(), b.second.x, b.second.y, b.second.z);
		}
		const bool good = !ferror(h);
		fclose(h);
		if (good) {
			std::remove(f.c_str());
			std::rename(t.c_str(), f.c_str());
		}
	}

	bool load(const std::string &f)
	{
		FILE *h = fopen(f.c_str(), "rb");
		if (!h) {
			return false;
		}
		char l[256], n[64], w[64];
		Look o;
		int e = 0;
		V v;
		double a;
		while (fgets(l, sizeof l, h)) {
			if (sscanf(l, "sight1 %63s %lf %lf", w, &o.s, &o.err) == 3) {
				o.when = w;
			} else if (sscanf(l, "sight2 %63s %lf %lf", w, &o.s, &o.err) == 3) {
				o.when = w, o.lens = true;
			} else if (!strncmp(l, "eye ", 4) && e < 4) {
				double *q = o.eye[e].c;
				if (sscanf(l, "eye %lf %lf %lf %lf %lf %lf %lf %lf", q, q + 1, q + 2, q + 3, q + 4, q + 5, q + 6,
						   q + 7) == 8) {
					e++;
				}
			} else if (sscanf(l, "mark %63s %lf %lf %lf", n, &v.x, &v.y, &v.z) == 4) {
				o.mark[n] = v;
			} else if (int k; sscanf(l, "lamp %d %lf %lf %lf", &k, &v.x, &v.y, &v.z) == 4 && k > 0 && k < 3) {
				o.lamp[k] = v;
			} else if (sscanf(l, "base %63s %lf %lf %lf", n, &v.x, &v.y, &v.z) == 4) {
				o.bases.push_back({n, v});
			}
		}
		fclose(h);
		o.ok = e == 4 && o.mark.size() >= 2; /* прежний вид записи (4 числа на камеру) не годится: пятна в нём подогнаны
												под невыправленные линзы */
		if (o.ok) {
			*this = o;
		}
		return o.ok;
	}

	// Насколько расстановка станций с тех пор другая, м: после сброса комнаты у OpenHouse места выходят чуть иными, и
	// пятна уже не точны
	double drifted(const std::vector<Spot> &st) const
	{
		double w = 0;
		for (auto &a : st) {
			for (auto &b : st) {
				const V *x = nullptr, *y = nullptr;
				for (auto &k : bases) {
					if (k.first == a.name) {
						x = &k.second;
					}
					if (k.first == b.name) {
						y = &k.second;
					}
				}
				if (x && y) {
					w = std::max(w, std::fabs(len(a.p - b.p) - len(*x - *y)));
				}
			}
		}
		return w;
	}
};

// miss: медиана промаха луча °; err: ошибка на поясе мм (складным ножом); yaw °
struct Seen
{
	Shift m;
	bool ok = false;
	int stations = 0, rays = 0;
	double miss = 9, err = 99, yaw = 9, spread = 0;
	std::string why;
};

struct Sight
{
	static constexpr double DEG = 57.29578, BIAS = .10; // ° постоянный промах каждой клетки «станция, камера, место
														// головы, взгляд»: точки одной клетки врут одинаково

	static long long cell(const Ray &r, int st)
	{
		const V f = rot(r.q, {0, 0, 1});
		return ((((long long)std::floor(r.o.x / .4) + 64) * 128 + (long long)std::floor(r.o.z / .4) + 64) * 32 +
				(long long)std::floor(r.o.y / .3)) *
				   1024 +
			   (long long)std::floor((std::atan2(f.x, f.z) + 3.1416) / .7854) * 64 + st * 4 + (r.cam & 3);
	}

	static V beam(const Ray &r, const Eye &e)
	{
		const double q = r.r.x * r.r.x + r.r.y * r.r.y, k = 1 + e[3] + (e[4] + e[5] * q) * q;
		V d{r.r.x * k + e[6] * q, r.r.y * k + e[7] * q, r.r.z};
		d = d * (1 / len(d));
		return rot(r.q, d + cross({e[0], e[1], e[2]}, d));
	}

	static V where(const Spot &s, const Look &l, const Shift &m, int lamp = 0)
	{
		return go(m, s.p + rot(s.q, l.of(s.name) + l.lamp[lamp]));
	}

	static constexpr float BIG = 35; // пятно вспышки крупнее окон лазеров

	static V off(V p, V o, V d)
	{
		const V v = p - o;
		return cross(v * (1 / len(v)), d) * DEG;
	}

	// °: сама точка и миг вспышки внутри выдержки
	static double sigma(const Ray &r) { return std::sqrt(.06 * .06 + r.w * r.w * .0012 * .0012); }

	static Shift bent(const Shift &m, V c, const double *x)
	{
		const Q w = expq({x[0], x[1], x[2]});
		Shift n;
		n.s = m.s;
		n.r = unit(w * m.r);
		n.t = c + rot(w, m.t - c) + V{x[3], x[4], x[5]};
		return n;
	}

	// Чья это точка при нынешнем совмещении: ближайшая станция не дальше gate°
	static int claim(const std::vector<Ray> &r, const std::vector<Spot> &st, const Look &l, const Shift &m, double gate,
					 std::vector<int> &own, unsigned skip = 0)
	{
		own.assign(r.size(), -1);
		std::vector<V> p;
		for (auto &s : st) {
			for (int k = 0; k < 3; k++) {
				p.push_back(where(s, l, m, k));
			}
		}
		int n = 0;
		for (size_t i = 0; i < r.size(); i++) {
			if (r[i].size < BIG) {
				continue; /* окна лазеров: какое из двух, по точке не понять, а ошибка 2 см. Только вспышка */
			}
			const V d = beam(r[i], l.eye[r[i].cam & 3]);
			double best = gate;
			for (size_t k = 0; k < p.size(); k += 3) {
				if (skip >> (k / 3) & 1) {
					continue;
				}
				const V v = p[k] - r[i].o;
				const double c = dot(v, d), L = len(v);
				if (c < .9 * L) {
					continue;
				}
				const double a = len(cross(v, d)) / L * DEG;
				if (a < best) {
					best = a, own[i] = (int)(k / 3 * 4 + k % 3);
				}
			}
			n += own[i] >= 0;
		}
		return n;
	}

	// Веса: с каждой пары «станция–камера» поровну, быстрые кадры слабее
	static std::vector<double> weights(const std::vector<Ray> &r, const std::vector<int> &own, double cap)
	{
		std::map<int, int> n;
		for (size_t i = 0; i < r.size(); i++) {
			if (own[i] >= 0) {
				n[(own[i] >> 2) * 4 + (r[i].cam & 3)]++;
			}
		}
		std::vector<double> w(r.size());
		for (size_t i = 0; i < r.size(); i++) {
			if (own[i] >= 0) {
				const double s = sigma(r[i]);
				w[i] = std::min(1., cap / n[(own[i] >> 2) * 4 + (r[i].cam & 3)]) / (s * s);
			}
		}
		return w;
	}

	// Одно и то же для обоих дел. use: ищется совмещение (6 чисел); иначе совмещение дано, ищутся пятна станций и
	// поправки камер
	static bool solve(const std::vector<Ray> &r, const std::vector<int> &own, const std::vector<double> &wt,
					  const std::vector<Spot> &st, Look &l, Shift &m, V c, bool use, int rounds = 12, double tilt = .3)
	{
		// около чего держать линзы // tilt: насколько верить наклону начального совмещения, °
		static const double LOOSE[8] = {.004, .004, .004, .006, .02, .02, .004, .004},
							TIGHT[8] = {.0005, .0005, .0005, .0007, .002, .002, .0005, .0005};
		Eye home[4];
		for (int k = 0; k < 4; k++) {
			if (l.lens) {
				home[k] = l.eye[k];
			}
		}
		const int NS = (int)st.size(), n = use ? 6 : 3 * NS + 32;
		std::vector<double> A(n * n), g(n);
		double x0[6] = {};
		const Shift m0 = m;
		std::vector<V> mk;
		for (auto &s : st) {
			mk.push_back(l.of(s.name));
		}
		for (int it = 0; it < rounds; it++) {
			std::fill(A.begin(), A.end(), 0.);
			std::fill(g.begin(), g.end(), 0.);
			const Shift mm = use ? bent(m0, c, x0) : m;
			size_t used = 0;
			for (size_t i = 0; i < r.size(); i++) {
				if (own[i] < 0 || wt[i] <= 0) {
					continue;
				}
				const int si = own[i] >> 2, li = own[i] & 3;
				const Spot &s = st[si];
				const Eye &e = l.eye[r[i].cam & 3];
				const V d = beam(r[i], e), p = go(mm, s.p + rot(s.q, mk[si] + l.lamp[li])), y = off(p, r[i].o, d);
				const double sg = sigma(r[i]), z = len(y) / (2 * sg), w = wt[i] / (1 + z * z);
				V J[12];
				int id[12], k = 0;
				if (use) {
					for (int a = 0; a < 6; a++) {
						V dp;
						if (a < 3) {
							V ax{};
							(&ax.x)[a] = 1;
							dp = cross(ax, p - c);
						} else {
							(&dp.x)[a - 3] = 1;
						}
						const double h = 1e-4;
						J[k] = (off(p + dp * h, r[i].o, d) - y) * (1 / h);
						id[k++] = a;
					}
				} else {
					for (int a = 0; a < 3; a++) {
						V ax{};
						(&ax.x)[a] = 1;
						const V dp = rot(mm.r, rot(s.q, ax)) * mm.s;
						const double h = 1e-4;
						J[k] = (off(p + dp * h, r[i].o, d) - y) * (1 / h);
						id[k++] = si * 3 + a;
					}
					for (int a = 0; a < 8; a++) {
						Eye f = e;
						const double h = 1e-5;
						f[a] += h;
						J[k] = (off(p, r[i].o, beam(r[i], f)) - y) * (1 / h);
						id[k++] = 3 * NS + (r[i].cam & 3) * 8 + a;
					}
				}
				for (int a = 0; a < k; a++) {
					g[id[a]] -= w * dot(J[a], y);
					for (int b = 0; b < k; b++) {
						A[id[a] * n + id[b]] += w * dot(J[a], J[b]);
					}
				}
				used++;
			}
			if (used < 12) {
				return false;
			}
			auto prior = [&](int a, double v, double s) {
				const double w = 9 / (s * s);
				A[a * n + a] += w;
				g[a] -= w * v;
			};
			// вертикаль у обоих миров одна
			if (use) {
				prior(0, x0[0], tilt / DEG);
				prior(2, x0[2], tilt / DEG);
				for (int a = 0; a < 6; a++) {
					A[a * n + a] *= 1 + 1e-6, A[a * n + a] += 1e-3;
				}
			} else {
				for (int s = 0; s < NS; s++) {
					const auto was = l.mark.find(st[s].name);
					const bool keep = l.keep && was != l.mark.end();
					const V u = keep ? was->second : Look::usual();
					for (int a = 0; a < 3; a++) {
						prior(s * 3 + a, (&mk[s].x)[a] - (&u.x)[a], keep ? .004 : .03);
					}
				}
				for (int k = 0; k < 4; k++) {
					for (int a = 0; a < 8; a++) {
						prior(3 * NS + k * 8 + a, l.eye[k][a] - home[k][a], (l.lens ? TIGHT : LOOSE)[a]);
					}
				}
			}
			std::vector<double> L = A, b = g;
			if (!cholesky(L.data(), n)) {
				return false;
			}
			align::solve(L.data(), n, b.data());
			double big = 0;
			for (double v : b) {
				big = std::max(big, std::fabs(v));
			}
			if (use) {
				for (int a = 0; a < 6; a++) {
					x0[a] += std::clamp(b[a], -.3, .3);
				}
			} else {
				for (int s = 0; s < NS; s++) {
					mk[s] = mk[s] + V{b[s * 3], b[s * 3 + 1], b[s * 3 + 2]};
				}
				for (int k = 0; k < 4; k++) {
					for (int a = 0; a < 8; a++) {
						l.eye[k][a] += b[3 * NS + k * 8 + a];
					}
				}
			}
			if (big < 1e-6) {
				break;
			}
		}
		if (use) {
			m = bent(m0, c, x0);
		} else {
			for (int s = 0; s < NS; s++) {
				l.mark[st[s].name] = mk[s];
			}
		}
		return true;
	}

	// Станции стоят на месте, а их места в мире OpenHouse гуляют на 3–7 мм: расстановка берётся из эталона, сиюминутные
	// места только переносят её в нынешний мир. Сдвинутая станция остаётся где видна; moved: сколько сдвинуто
	static std::vector<Spot> steady(std::vector<Spot> st, const Look &l, int *moved = nullptr, double *rest = nullptr)
	{
		std::vector<V> now, ref;
		std::vector<size_t> who;
		for (size_t i = 0; i < st.size(); i++) {
			for (auto &b : l.bases) {
				if (b.first == st[i].name) {
					now.push_back(st[i].p), ref.push_back(b.second), who.push_back(i);
				}
			}
		}
		if (moved) {
			*moved = 0;
		}
		if (rest) {
			*rest = 0;
		}
		Q r;
		V t;
		std::vector<int> mv;
		if (!l.ok || now.size() < 3 || now.size() > 8) {
			return st;
		}
		const double e = rigid_most(ref, now, r, t, mv, .025);
		if (e < 0 || e > .03) {
			return st;
		}
		for (size_t i = 0; i < who.size(); i++) {
			if (std::find(mv.begin(), mv.end(), (int)i) == mv.end()) {
				st[who[i]].p = rot(r, ref[i]) + t;
			}
		}
		if (moved) {
			*moved = (int)mv.size();
		}
		if (rest) {
			*rest = e;
		}
		return st;
	}

	static V middle(const std::vector<Ray> &r)
	{
		V c;
		for (auto &x : r) {
			c = c + x.o;
		}
		return c * (1. / std::max<size_t>(1, r.size()));
	}

	static double median(std::vector<double> v)
	{
		if (v.empty()) {
			return 99;
		}
		std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
		return v[v.size() / 2];
	}

	static double misses(const std::vector<Ray> &r, const std::vector<int> &own, const std::vector<Spot> &st,
						 const Look &l, const Shift &m, int only = -1)
	{
		std::vector<double> v;
		for (size_t i = 0; i < r.size(); i++) {
			if (own[i] >= 0 && (only < 0 || own[i] >> 2 == only)) {
				v.push_back(
					len(off(where(st[own[i] >> 2], l, m, own[i] & 3), r[i].o, beam(r[i], l.eye[r[i].cam & 3]))));
			}
		}
		return median(v);
	}

	// Совмещение по лучам от начального приближения. Станцию, которая не ложится (сдвинули, заслонили бликом),
	// выбрасывает level: наклон начального совмещения верен (мир станций тот же), хватит двух станций
	static Seen find(const std::vector<Ray> &r, const std::vector<Spot> &st, const Look &l, Shift m, bool jack = true,
					 bool level = false)
	{
		// масштаб из эталона
		const double tilt = level ? .06 : .3;
		if (l.ok && std::fabs(m.s - l.s) > 1e-6 && !r.empty()) {
			V q;
			for (auto &x : r) {
				q = q + x.o;
			}
			q = q * (1. / r.size());
			const V src = rot(inv(m.r), q - m.t) * (1 / m.s);
			m.s = l.s;
			m.t = q - rot(m.r, src) * m.s;
		}
		Seen o;
		o.why = "мало точек";
		if (r.size() < 40 || st.size() < 3) {
			return o;
		}
		const V c = middle(r);
		std::vector<int> own;
		Look lk = l;
		unsigned skip = 0;
		auto run = [&](Shift s, bool wide) {
			for (double g : {3., 1.5, .8, .5}) {
				if (!wide && g > 1) {
					continue;
				}
				if (claim(r, st, l, s, g, own, skip) < 40) {
					return std::make_pair(false, s);
				}
				const auto w = weights(r, own, 80);
				if (!solve(r, own, w, st, lk, s, c, true, 12, tilt)) {
					return std::make_pair(false, s);
				}
			}
			return std::make_pair(true, s);
		};
		auto a = run(m, true);
		if (!a.first) {
			return o;
		}
		auto tally = [&] {
			std::vector<int> n(st.size());
			for (int k : own) {
				if (k >= 0) {
					n[k >> 2]++;
				}
			}
			return n;
		};
		{ // кто не ложится: без каждой станции по очереди; если без неё остальные сходятся намного лучше, её и нет
			std::vector<int> n = tally();
			int have = 0;
			for (int k : n) {
				have += k >= 10;
			}
			if (have >= 4) {
				const double all = misses(r, own, st, l, a.second);
				double best = all;
				int bad = -1;
				Shift bs;
				for (size_t k = 0; k < st.size(); k++) {
					if (n[k] < 10) {
						continue;
					}
					skip = 1u << k;
					auto b = run(a.second, true);
					if (!b.first) {
						continue;
					}
					const double e = misses(r, own, st, l, b.second);
					if (e < best) {
						best = e, bad = (int)k, bs = b.second;
					}
				}
				skip = 0;
				if (bad >= 0 && best < .6 * all && all > .16) {
					skip = 1u << bad;
					a = run(bs, false);
					if (!a.first) {
						return o;
					}
					o.why = "не ложится " + st[bad].name;
				} else {
					claim(r, st, l, a.second, .5, own, 0);
				}
			}
		}
		const std::vector<int> n = tally();
		for (int k : n) {
			o.stations += k >= 8, o.rays += k;
		}
		o.m = a.second;
		o.miss = misses(r, own, st, l, a.second);
		V m0 = c;
		double h = 0;
		for (auto &x : r) {
			h += (x.o.x - m0.x) * (x.o.x - m0.x) + (x.o.z - m0.z) * (x.o.z - m0.z);
		}
		o.spread = std::sqrt(h / r.size());
		if (o.stations < (level ? 2 : 3)) {
			o.why = level ? "видно меньше двух станций" : "видно меньше трёх станций";
			return o;
		}
		if (o.miss > .3) {
			o.why = "лучи не сходятся";
			return o;
		}
		if (jack) { // складной нож по кускам времени: честная ошибка, а не только шум
			// и то, что усреднением не уходит: у каждой пары «станция–камера» свой постоянный промах около BIAS°
			double t0 = 1e18, t1 = -1e18;
			for (auto &x : r) {
				t0 = std::min(t0, x.t), t1 = std::max(t1, x.t);
			}
			const int K = 5;
			const double bar = (t1 - t0) / K + 1e-9;
			const V belt = c - V{0, .5, 0}, src = rot(inv(o.m.r), belt - o.m.t) * (1 / o.m.s);
			const auto w = weights(r, own, 80);
			double sp = 0, sy = 0;
			int got = 0;
			for (int k = 0; k < K; k++) {
				auto w2 = w;
				for (size_t i = 0; i < r.size(); i++) {
					if ((int)((r[i].t - t0) / bar) == k) {
						w2[i] = 0;
					}
				}
				Shift s = o.m;
				if (!solve(r, own, w2, st, lk, s, c, true, 6, tilt)) {
					continue;
				}
				const double d = len(go(s, src) - belt), y = len(logq(inv(o.m.r) * s.r)) * DEG;
				sp += d * d;
				sy += y * y;
				got++;
			}
			if (got < 4) {
				o.why = "видно слишком недолго";
				return o;
			}
			std::vector<double> A(36);
			std::map<long long, int> n4;
			for (size_t i = 0; i < r.size(); i++) {
				if (own[i] >= 0) {
					n4[cell(r[i], own[i] >> 2)]++;
				}
			}
			for (size_t i = 0; i < r.size(); i++) {
				if (own[i] < 0) {
					continue;
				}
				const int cell_ = n4[cell(r[i], own[i] >> 2)];
				const V d = beam(r[i], l.eye[r[i].cam & 3]), p = where(st[own[i] >> 2], l, o.m, own[i] & 3),
						y = off(p, r[i].o, d);
				const double wq = std::min(1., cell_ / 10.) / (cell_ * BIAS * BIAS);
				V J[6];
				for (int a = 0; a < 6; a++) {
					V dp;
					if (a < 3) {
						V ax{};
						(&ax.x)[a] = 1;
						dp = cross(ax, p - belt);
					} else {
						(&dp.x)[a - 3] = 1;
					}
					J[a] = (off(p + dp * 1e-4, r[i].o, d) - y) * 1e4;
				}
				for (int a = 0; a < 6; a++) {
					for (int b = 0; b < 6; b++) {
						A[a * 6 + b] += wq * dot(J[a], J[b]);
					}
				}
			}
			A[0] += 1 / std::pow(tilt / DEG, 2);
			A[14] += 1 / std::pow(tilt / DEG, 2);
			for (int a = 0; a < 6; a++) {
				A[a * 7] += 1e-3;
			}
			double vp = 1, vy = 1;
			if (cholesky(A.data(), 6)) {
				vp = vy = 0;
				for (int a = 3; a < 6; a++) {
					double e[6] = {};
					e[a] = 1;
					align::solve(A.data(), 6, e);
					vp += e[a];
				}
				double e[6] = {};
				e[1] = 1;
				align::solve(A.data(), 6, e);
				vy = e[1];
			}
			// 5 мм и 0,1°: по проверкам между сеансами (карта шлема и места станций качаются)
			o.err = std::sqrt(sp * (got - 1) / got + vp + 2.5e-5) * 1000;
			o.yaw = std::sqrt(sy * (got - 1) / got + vy * DEG * DEG + .01);
		}
		o.ok = true;
		return o;
	}

	// Приближения нет: неподвижные яркие места по пересечениям лучей, потом тройка мест, похожая на расстановку станций
	static bool search(const std::vector<Ray> &all, const std::vector<Spot> &st, const Look &l, Shift &out,
					   double *vote = nullptr)
	{
		if (st.size() < 3 || all.size() < 60) {
			return false;
		}
		std::vector<Ray> r;
		for (auto &x : all) {
			if (x.size >= BIG) {
				r.push_back(x);
			}
		}
		if (r.size() < 60) {
			return false;
		}
		std::vector<V> d(r.size());
		for (size_t i = 0; i < r.size(); i++) {
			d[i] = beam(r[i], l.eye[r[i].cam & 3]);
		}

		struct Cell
		{
			V sum;
			int n = 0;
		};

		std::map<long long, Cell> grid;
		uint64_t rnd = 88172645463325252ull;
		auto next = [&] {
			rnd ^= rnd << 13;
			rnd ^= rnd >> 7;
			rnd ^= rnd << 17;
			return rnd;
		};
		for (int k = 0; k < 400000; k++) {
			const size_t i = next() % r.size(), j = next() % r.size();
			const V b = r[j].o - r[i].o;
			const double bl = len(b);
			if (bl < .25) {
				continue;
			}
			const double c = dot(d[i], d[j]), k1 = dot(b, d[i]), k2 = dot(b, d[j]), D = 1 - c * c;
			if (D < 1e-4) {
				continue;
			}
			const double u = (k1 - c * k2) / D, v = (c * k1 - k2) / D;
			if (u < .5 || v < .5 || u > 8 || v > 8) {
				continue;
			}
			const V p = r[i].o + d[i] * u, q = r[j].o + d[j] * v;
			if (len(p - q) > .025) {
				continue;
			}
			const V m = (p + q) * .5;
			const long long key = (long long)std::floor(m.x / .08) * 4000037 + (long long)std::floor(m.y / .08) * 2003 +
								  (long long)std::floor(m.z / .08);
			Cell &g = grid[key];
			g.sum = g.sum + m;
			g.n++;
		}
		std::vector<std::pair<int, V>> pk;
		for (auto &g : grid) {
			if (g.second.n >= 6) {
				pk.push_back({g.second.n, g.second.sum * (1. / g.second.n)});
			}
		}
		std::sort(pk.begin(), pk.end(), [](auto &a, auto &b) { return a.first > b.first; });
		std::vector<V> P;
		for (auto &p : pk) {
			bool dup = false;
			for (auto &q : P) {
				dup |= len(q - p.second) < .12;
			}
			if (!dup) {
				P.push_back(p.second);
			}
			if (P.size() >= 40) {
				break;
			}
		}
		if (P.size() < 3) {
			return false;
		}
		// голоса мест: сколько лучей проходит рядом; лишние отсеются на проверке
		std::vector<V> S;
		for (auto &s : st) {
			S.push_back((s.p + rot(s.q, l.of(s.name))) * l.s);
		}
		const int N = (int)S.size(), M = (int)P.size();

		struct Try
		{
			int score;
			Shift m;
		};

		std::vector<Try> top;
		std::vector<size_t> pick;
		for (int k = 0; k < 600; k++) {
			pick.push_back(next() % r.size());
		}
		for (int a = 0; a < N; a++) {
			for (int b = 0; b < N; b++) {
				if (a == b) {
					continue;
				}
				const double ab = len(S[a] - S[b]);
				for (int i = 0; i < M; i++) {
					for (int j = 0; j < M; j++) {
						if (i == j || std::fabs(len(P[i] - P[j]) - ab) > .09 ||
							std::fabs((P[i].y - P[j].y) - (S[a].y - S[b].y)) > .12) {
							continue;
						}
						const V u = S[b] - S[a], v = P[j] - P[i];
						const double yaw = std::atan2(v.x, v.z) - std::atan2(u.x, u.z);
						Shift m;
						m.s = l.s;
						m.r = expq({0, yaw, 0});
						m.t = (P[i] + P[j]) * .5 - rot(m.r, (S[a] + S[b]) * .5);
						int third = 0;
						for (int c = 0; c < N; c++) {
							if (c != a && c != b) {
								const V x = rot(m.r, S[c]) + m.t;
								for (auto &q : P) {
									if (len(q - x) < .15) {
										third++;
										break;
									}
								}
							}
						}
						if (!third) {
							continue;
						}
						int sc = 0, each[8] = {};
						std::vector<V> w;
						for (int c = 0; c < N; c++) {
							w.push_back(rot(m.r, S[c]) + m.t);
						}
						for (size_t q : pick) {
							for (int c = 0; c < N; c++) {
								const V x = w[c] - r[q].o;
								if (dot(x, d[q]) > .99966 * len(x)) {
									each[c & 7]++;
									break;
								}
							}
						}
						int live = 0;
						for (int c = 0; c < N; c++) {
							live += each[c & 7] >= 3, sc += std::min(each[c & 7], 60);
						}
						if (live < 3) {
							continue;
						}
						top.push_back({sc, m});
					}
				}
			}
		}
		std::sort(top.begin(), top.end(), [](auto &a, auto &b) { return a.score > b.score; });
		Seen best, second;
		int tried = 0;
		std::vector<Shift> been;
		for (auto &t : top) {
			bool same = false;
			for (auto &b : been) {
				same |= len(b.t - t.m.t) < .1 && len(logq(inv(b.r) * t.m.r)) < .05;
			}
			if (same) {
				continue;
			}
			been.push_back(t.m);
			if (++tried > 12) {
				break;
			}
			const Seen s = find(r, st, l, t.m, false);
			if (!s.ok) {
				continue;
			}
			const double q = s.rays * s.stations / (s.miss + .1),
						 qb = best.ok ? best.rays * best.stations / (best.miss + .1) : 0;
			if (q > qb) {
				if (best.ok && (len(best.m.t - s.m.t) > .1 || len(logq(inv(best.m.r) * s.m.r)) > .05)) {
					second = best;
				}
				best = s;
			} else if (len(best.m.t - s.m.t) > .1 || len(logq(inv(best.m.r) * s.m.r)) > .05) {
				if (!second.ok || s.rays > second.rays) {
					second = s;
				}
			}
		}
		if (!best.ok) {
			return false;
		}
		const double q1 = best.rays * best.stations / (best.miss + .1),
					 q2 = second.ok ? second.rays * second.stations / (second.miss + .1) : 0;
		if (vote) {
			*vote = q2 / q1;
		}
		if (q2 > .6 * q1) {
			return false;
		}
		out = best.m;
		return true;
	}

	// Выучить эталон при известном (по трекеру) совмещении. Возвращает промах ° на отложенных кусках, 99 = не вышло
	static double learn(const std::vector<Ray> &r, const std::vector<Spot> &st, const Shift &m, Look &l)
	{
		Look k = l;
		k.s = m.s;
		k.keep = l.ok && l.lens && l.drifted(st) < .004 && std::fabs(l.s - m.s) < .002;
		std::vector<int> own;
		for (double g : {1.6, .9, .6}) {
			if (claim(r, st, k, m, g, own) < 300) {
				return 99;
			}
			Shift s = m;
			if (!solve(r, own, weights(r, own, 300), st, k, s, {}, false)) {
				return 99;
			}
		}
		std::vector<int> n(st.size());
		for (int o : own) {
			if (o >= 0) {
				n[o >> 2]++;
			}
		}
		int have = 0;
		for (int c : n) {
			have += c >= 40;
		}
		if (have < 2) {
			return 99;
		}
		double t0 = 1e18;
		for (auto &x : r) {
			t0 = std::min(t0, x.t);
		}
		std::vector<double> e;
		for (int f = 0; f < 4; f++) {
			std::vector<int> tr = own;
			for (size_t i = 0; i < r.size(); i++) {
				if ((int)((r[i].t - t0) / 5) % 4 == f) {
					tr[i] = -1;
				}
			}
			Look q = k;
			Shift s = m;
			if (!solve(r, tr, weights(r, tr, 300), st, q, s, {}, false, 6)) {
				continue;
			}
			for (size_t i = 0; i < r.size(); i++) {
				if (own[i] >= 0 && tr[i] < 0 && r[i].w < 40) {
					e.push_back(
						len(off(where(st[own[i] >> 2], q, m, own[i] & 3), r[i].o, beam(r[i], q.eye[r[i].cam & 3]))));
				}
			}
		}
		// невидимые сейчас станции помнят прежнее
		if (e.size() < 100) {
			return 99;
		}
		k.err = median(e);
		k.ok = true;
		k.bases.clear();
		for (auto &s : st) {
			k.bases.push_back({s.name, s.p});
		}
		for (size_t s = 0; s < st.size(); s++) {
			if (n[s] < 40) {
				auto i = l.mark.find(st[s].name);
				if (i == l.mark.end()) {
					k.mark.erase(st[s].name);
				} else {
					k.mark[st[s].name] = i->second;
				}
			}
		}
		l = k;
		return k.err;
	}
};
} // namespace align
