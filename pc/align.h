// SPDX-License-Identifier: Unlicense
// align.h: совмещение миров «станции Vive → комната шлема» по трекеру, жёстко закреплённому на контроллере (или на
// шлеме). Без внешних библиотек. Модель на каждый отсчёт контроллера (поза Rc,pc в мире шлема; h = голова) и трекера
// (Rl,pl в мире станций, со сдвигом часов tau):
//   pc - k(pc - h) + Rc*d = s*Ra*pl + ta ;  Rc*Q = Ra*Rl
// Ищутся: Ra,ta (совмещение), s (масштаб мира шлема), d,Q (крепление), tau, k (ошибка дальности контроллера от головы).
// Метод: Гаусс–Ньютон с гашением выбросов.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace align {
struct V
{
	double x = 0, y = 0, z = 0;
};

struct Q
{
	double w = 1, x = 0, y = 0, z = 0;
};

inline V operator+(V a, V b)
{
	return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline V operator-(V a, V b)
{
	return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline V operator*(V a, double k)
{
	return {a.x * k, a.y * k, a.z * k};
}

inline double dot(V a, V b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline V cross(V a, V b)
{
	return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline double len(V a)
{
	return std::sqrt(dot(a, a));
}

inline Q operator*(Q a, Q b)
{
	return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
			a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

inline Q inv(Q a)
{
	return {a.w, -a.x, -a.y, -a.z};
}

inline Q unit(Q a)
{
	const double n = 1 / std::sqrt(a.w * a.w + a.x * a.x + a.y * a.y + a.z * a.z);
	return {a.w * n, a.x * n, a.y * n, a.z * n};
}

inline V rot(Q q, V v)
{
	const V u{q.x, q.y, q.z}, t = cross(u, v) * 2;
	return v + t * q.w + cross(u, t);
}

inline Q expq(V r)
{
	const double a = len(r);
	if (a < 1e-9) {
		return unit({1, r.x / 2, r.y / 2, r.z / 2});
	}
	const double s = std::sin(a / 2) / a;
	return {std::cos(a / 2), r.x * s, r.y * s, r.z * s};
}

inline V logq(Q q)
{
	if (q.w < 0) {
		q = {-q.w, -q.x, -q.y, -q.z};
	}
	const V u{q.x, q.y, q.z};
	const double s = len(u);
	return u * (s < 1e-9 ? 2 / std::max(q.w, .5) : 2 * std::atan2(s, q.w) / s);
}

inline Q mix(Q a, Q b, double u)
{
	return a * expq(logq(inv(a) * b) * u);
}

struct Pose
{
	double t;
	V p;
	Q q;
};

using Track = std::vector<Pose>; // по возрастанию времени

// Поза в момент t; false, если рядом нет отсчётов (разрыв больше gap)
inline bool at(const Track &a, double t, Pose &o, double gap = .04)
{
	auto i = std::lower_bound(a.begin(), a.end(), t, [](const Pose &p, double x) { return p.t < x; });
	if (i == a.begin() || i == a.end()) {
		return false;
	}
	const Pose &b = *i, &c = *(i - 1);
	if (b.t - c.t > gap) {
		return false;
	}
	const double u = b.t > c.t ? (t - c.t) / (b.t - c.t) : 0;
	o = {t, c.p + (b.p - c.p) * u, mix(c.q, b.q, u)};
	return true;
}

// Насколько два устройства вертятся как одно целое: похожесть скоростей поворота, лучший сдвиг часов, средняя скорость
struct Twin
{
	double corr = -1, lag = 0, rate = 0, ratio = 0;
};

inline Twin twin(const Track &a, const Track &b, double t0, double t1, double lag0 = -.12, double lag1 = .12)
{
	const double h = .05;
	std::vector<double> x, tm;
	Pose p, q;
	for (double t = t0; t + h <= t1; t += h) {
		if (at(a, t, p) && at(a, t + h, q)) {
			x.push_back(len(logq(inv(p.q) * q.q)) / h);
			tm.push_back(t);
		}
	}
	Twin r;
	if (x.size() < 20) {
		return r;
	}
	for (double g = lag0; g <= lag1 + 1e-9; g += .01) {
		double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
		int n = 0;
		for (size_t i = 0; i < x.size(); i++) {
			if (!at(b, tm[i] + g, p) || !at(b, tm[i] + g + h, q)) {
				continue;
			}
			const double y = len(logq(inv(p.q) * q.q)) / h;
			sx += x[i];
			sy += y;
			xx += x[i] * x[i];
			yy += y * y;
			xy += x[i] * y;
			n++;
		}
		if (n < 20) {
			continue;
		}
		const double c = (n * xy - sx * sy) / std::sqrt(std::max(1e-12, (n * xx - sx * sx) * (n * yy - sy * sy)));
		if (c > r.corr) {
			r = {c, g, sx / n, sy / std::max(sx, 1e-9)};
		}
	}
	return r;
}

struct Fit
{
	// совмещение, крепление, масштаб, часы, дальность
	Q ra, q;
	V ta, d;
	double s = 1, tau = 0, k = 0;
	// отсчётов; остаток: мм и градусы (СКО без выбросов)
	int n = 0;
	double seconds = 0, rp = 0, rq = 0;
	double yaw = 9, tilt = 9, pos = 99, sd = 99, ss = 1,
		   lever = 99; // ошибка 1σ: поворот вокруг вертикали и наклон (°), место в середине (мм), масштаб, плечо (мм)
	// где водили: середина, размах по полу и по высоте, м
	V centre;
	double spread = 0, high = 0;
	bool ok = false;
};

constexpr int NP = 17; // alpha3 ta3 d3 beta3 s tau k + запас нет

enum { AL = 0, TA = 3, DD = 6, BE = 9, SC = 12, TT = 13, KK = 14, USED = 15 };

inline bool cholesky(double *A, int n)
{
	for (int i = 0; i < n; i++) {
		for (int j = 0; j <= i; j++) {
			double s = A[i * n + j];
			for (int k = 0; k < j; k++) {
				s -= A[i * n + k] * A[j * n + k];
			}
			if (i == j) {
				if (s <= 0) {
					return false;
				}
				A[i * n + i] = std::sqrt(s);
			} else {
				A[i * n + j] = s / A[j * n + j];
			}
		}
	}
	return true;
}

inline void solve(const double *L, int n, double *b)
{
	for (int i = 0; i < n; i++) {
		for (int k = 0; k < i; k++) {
			b[i] -= L[i * n + k] * b[k];
		}
		b[i] /= L[i * n + i];
	}
	for (int i = n - 1; i >= 0; i--) {
		for (int k = i + 1; k < n; k++) {
			b[i] -= L[k * n + i] * b[k];
		}
		b[i] /= L[i * n + i];
	}
}

struct Row
{
	double t;
	V pc, h;
	Q qc;
};

struct Options
{
	bool head = false;          /* трекер на самом шлеме: дальности нет */
	const Fit *mount = nullptr; /* известное крепление */
	double step = .02, block = 2;
	double lag = 0;
	double s0 = 1, ss0 = .008; /* каким ждать масштаб */
};

// Собственный вектор 4x4 (Якоби) для начального приближения поворотов
inline Q best_rotation(const double M[3][3])
{ // максимум tr(R^T M)... M = сумма a*b^T: a ~ R b
	double N[4][4] = {{M[0][0] + M[1][1] + M[2][2], M[2][1] - M[1][2], M[0][2] - M[2][0], M[1][0] - M[0][1]},
					  {0, M[0][0] - M[1][1] - M[2][2], M[0][1] + M[1][0], M[2][0] + M[0][2]},
					  {0, 0, -M[0][0] + M[1][1] - M[2][2], M[1][2] + M[2][1]},
					  {0, 0, 0, -M[0][0] - M[1][1] + M[2][2]}};
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < i; j++) {
			N[i][j] = N[j][i];
		}
	}
	double E[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
	for (int it = 0; it < 60; it++) {
		int p = 0, q = 1;
		for (int i = 0; i < 4; i++) {
			for (int j = i + 1; j < 4; j++) {
				if (std::fabs(N[i][j]) > std::fabs(N[p][q])) {
					p = i, q = j;
				}
			}
		}
		if (std::fabs(N[p][q]) < 1e-14) {
			break;
		}
		const double th = .5 * std::atan2(2 * N[p][q], N[q][q] - N[p][p]), c = std::cos(th), s = std::sin(th);
		for (int k = 0; k < 4; k++) {
			const double a = N[k][p], b = N[k][q];
			N[k][p] = c * a - s * b;
			N[k][q] = s * a + c * b;
		}
		for (int k = 0; k < 4; k++) {
			const double a = N[p][k], b = N[q][k];
			N[p][k] = c * a - s * b;
			N[q][k] = s * a + c * b;
		}
		for (int k = 0; k < 4; k++) {
			const double a = E[k][p], b = E[k][q];
			E[k][p] = c * a - s * b;
			E[k][q] = s * a + c * b;
		}
	}
	int m = 0;
	for (int i = 1; i < 4; i++) {
		if (N[i][i] > N[m][m]) {
			m = i;
		}
	}
	return unit({E[0][m], E[1][m], E[2][m], E[3][m]});
}

inline Fit fit(const std::vector<Row> &all, const Track &b, const Options &o)
{
	Fit f;
	f.tau = o.lag;
	std::vector<Row> r;
	double last = -1e9;
	for (const Row &x : all) {
		if (x.t - last >= o.step * .98) {
			Pose p;
			if (at(b, x.t + f.tau, p) && at(b, x.t + f.tau + .02, p) && at(b, x.t + f.tau - .02, p)) {
				r.push_back(x);
				last = x.t;
			}
		}
	}
	f.n = (int)r.size();
	if (f.n < 150) {
		return f;
	}
	f.seconds = r.back().t - r.front().t;
	// начало: оси поворотов контроллера и трекера за 0,3 с связаны креплением: wc = Q wl (в осях устройств), затем Ra
	// по самим поворотам
	double M[3][3] = {};
	const int hop = std::max(1, (int)std::lround(.3 / o.step));
	for (int i = 0; i + hop < f.n; i += 2) {
		Pose p, q;
		if (r[i + hop].t - r[i].t > .4 || !at(b, r[i].t + f.tau, p) || !at(b, r[i + hop].t + f.tau, q)) {
			continue;
		}
		const V u = logq(inv(r[i].qc) * r[i + hop].qc), w = logq(inv(p.q) * q.q);
		if (len(u) > 2.6 || len(u) < .08) {
			continue;
		}
		const double a[3] = {u.x, u.y, u.z}, c[3] = {w.x, w.y, w.z};
		for (int x = 0; x < 3; x++) {
			for (int y = 0; y < 3; y++) {
				M[x][y] += a[x] * c[y];
			}
		}
	}
	// среднее Ra = Rc Q Rl^-1 (кватернионное)
	f.q = best_rotation(M);
	{
		double S[4][4] = {};
		for (int i = 0; i < f.n; i += 2) {
			Pose p;
			if (!at(b, r[i].t + f.tau, p)) {
				continue;
			}
			const Q a = r[i].qc * f.q * inv(p.q);
			const double v[4] = {a.w, a.x, a.y, a.z};
			for (int x = 0; x < 4; x++) {
				for (int y = 0; y < 4; y++) {
					S[x][y] += v[x] * v[y];
				}
			}
		}
		double v[4] = {1, 1, 1, 1};
		{
			Pose p;
			at(b, r[f.n / 2].t + f.tau, p);
			const Q a = r[f.n / 2].qc * f.q * inv(p.q);
			v[0] = a.w;
			v[1] = a.x;
			v[2] = a.y;
			v[3] = a.z;
		}
		for (int it = 0; it < 50; it++) {
			double u[4] = {}, m = 0;
			for (int x = 0; x < 4; x++) {
				for (int y = 0; y < 4; y++) {
					u[x] += S[x][y] * v[y];
				}
				m += u[x] * u[x];
			}
			m = std::sqrt(m);
			for (int x = 0; x < 4; x++) {
				v[x] = u[x] / m;
			}
		}
		f.ra = unit({v[0], v[1], v[2], v[3]});
	}
	if (o.mount) {
		f.q = o.mount->q;
		f.d = o.mount->d;
	}
	{ // линейно d и ta: pc + Rc d - ta = Ra pl
		double A[36] = {}, g[6] = {};
		for (const Row &x : r) {
			Pose p;
			if (!at(b, x.t + f.tau, p)) {
				continue;
			}
			const V e = rot(f.ra, p.p) - x.pc;
			const V c[3] = {rot(x.qc, {1, 0, 0}), rot(x.qc, {0, 1, 0}), rot(x.qc, {0, 0, 1})};
			for (int ax = 0; ax < 3; ax++) {
				double J[6] = {(&c[0].x)[ax],     (&c[1].x)[ax],     (&c[2].x)[ax],
							   ax == 0 ? -1. : 0, ax == 1 ? -1. : 0, ax == 2 ? -1. : 0};
				for (int i = 0; i < 6; i++) {
					g[i] += J[i] * (&e.x)[ax];
					for (int j = 0; j < 6; j++) {
						A[i * 6 + j] += J[i] * J[j];
					}
				}
			}
		}
		for (int i = 0; i < 6; i++) {
			A[i * 7] += 1e-3;
		}
		if (!cholesky(A, 6)) {
			return f;
		}
		solve(A, 6, g);
		f.d = {g[0], g[1], g[2]};
		f.ta = {g[3], g[4], g[5]};
	}
	V mid{};
	for (const Row &x : r) {
		mid = mid + x.pc;
	}
	mid = mid * (1. / f.n);
	double sp = .02, sq = .03;
	std::vector<double> ep(f.n), eq(f.n);
	std::vector<double> J(f.n * 6 * USED), e(f.n * 6), wt(f.n);
	for (int it = 0; it < 14; it++) {
		double H[USED * USED] = {}, g[USED] = {};
		V pbar{};
		int np = 0;
		for (int i = 0; i < f.n; i += 8) {
			Pose p;
			if (at(b, r[i].t + f.tau, p)) {
				pbar = pbar + rot(f.ra, p.p) * f.s, np++;
			}
		}
		pbar = pbar * (1. / std::max(np, 1));
		for (int i = 0; i < f.n; i++) {
			const Row &x = r[i];
			Pose p, p1, p0;
			double *j = &J[i * 6 * USED], *y = &e[i * 6];
			std::fill(j, j + 6 * USED, 0.);
			std::fill(y, y + 6, 0.);
			wt[i] = 0;
			if (!at(b, x.t + f.tau, p) || !at(b, x.t + f.tau + .01, p1) || !at(b, x.t + f.tau - .01, p0)) {
				ep[i] = eq[i] = 0;
				continue;
			}
			const V rp = rot(f.ra, p.p) * f.s, arm = rp - pbar, v = rot(f.ra, (p1.p - p0.p) * 50.) * f.s,
					a = x.pc - x.h, z = x.pc - a * f.k + rot(x.qc, f.d) - rp - f.ta;
			const V c[3] = {rot(x.qc, {1, 0, 0}), rot(x.qc, {0, 1, 0}), rot(x.qc, {0, 0, 1})};
			// поворот берётся вокруг середины pbar: тогда он почти не связан со сдвигом
			const double sk[3][3] = {{0, -arm.z, arm.y}, {arm.z, 0, -arm.x}, {-arm.y, arm.x, 0}};
			for (int k = 0; k < 3; k++) {
				double *l = j + k * USED;
				for (int m = 0; m < 3; m++) {
					l[AL + m] = sk[k][m];
					l[DD + m] = (&c[m].x)[k];
				}
				l[TA + k] = -1;
				l[SC] = -(&arm.x)[k] / f.s;
				l[TT] = -(&v.x)[k];
				l[KK] = o.head ? 0 : -(&a.x)[k];
				y[k] = (&z.x)[k];
			}
			const Q M = inv(x.qc * f.q);
			const V u = logq(M * (f.ra * p.q)), w = logq(inv(p0.q) * p1.q) * 50.;
			const Q iq = inv(f.q);
			for (int m = 0; m < 3; m++) {
				V ax{};
				(&ax.x)[m] = 1;
				const V aa = rot(M, ax), bb = rot(iq, ax);
				for (int k = 0; k < 3; k++) {
					j[(3 + k) * USED + AL + m] = (&aa.x)[k];
					j[(3 + k) * USED + BE + m] = -(&bb.x)[k];
				}
			}
			for (int k = 0; k < 3; k++) {
				j[(3 + k) * USED + TT] = (&w.x)[k];
				y[3 + k] = (&u.x)[k];
			}
			ep[i] = len(z);
			eq[i] = len(u);
			wt[i] = 1;
		}
		// медиана длины 3 нормальных величин = 1,538σ
		{
			std::vector<double> q1, q2;
			for (int i = 0; i < f.n; i++) {
				if (wt[i] > 0) {
					q1.push_back(ep[i]), q2.push_back(eq[i]);
				}
			}
			if (q1.size() < 100) {
				return f;
			}
			std::nth_element(q1.begin(), q1.begin() + q1.size() / 2, q1.end());
			std::nth_element(q2.begin(), q2.begin() + q2.size() / 2, q2.end());
			sp = std::max(.0006, q1[q1.size() / 2] / 1.538);
			sq = std::max(.0008, q2[q2.size() / 2] / 1.538);
		}
		double sum_p = 0, sum_q = 0, wp = 0, wq = 0;
		for (int i = 0; i < f.n; i++) {
			if (wt[i] <= 0) {
				continue;
			}
			const double a = ep[i] / (3 * sp), c = eq[i] / (3 * sq), ka = 1 / (1 + a * a), kc = 1 / (1 + c * c);
			wt[i] = 1;
			for (int k = 0; k < 6; k++) {
				const double w = k < 3 ? ka / (sp * sp) : kc / (sq * sq);
				double *l = &J[(i * 6 + k) * USED];
				for (int m = 0; m < USED; m++) {
					g[m] -= w * l[m] * e[i * 6 + k];
					for (int q = 0; q <= m; q++) {
						H[m * USED + q] += w * l[m] * l[q];
					}
				}
			}
			sum_p += ka * ep[i] * ep[i];
			wp += ka;
			sum_q += kc * eq[i] * eq[i];
			wq += kc;
		}
		f.rp = std::sqrt(sum_p / wp) * 1000;
		f.rq = std::sqrt(sum_q / wq) * 57.29578;
		auto prior = [&](int m, double val, double sig) {
			const double w =
				40 /
				(sig * sig); /* 40: соседние отсчёты связаны, настоящих сведений в них раз в 40 меньше, чем кажется */
			H[m * USED + m] += w;
			g[m] -= w * val;
		};
		prior(SC, f.s - o.s0, o.ss0);
		prior(KK, f.k, o.head ? 1e-9 : .005);
		prior(TT, 0, .05);
		for (int m = 0; m < 3; m++) {
			prior(DD + m, o.mount ? (&f.d.x)[m] - (&o.mount->d.x)[m] : (&f.d.x)[m], o.mount ? .001 : 1.);
		}
		if (o.mount) {
			const V u = logq(f.q * inv(o.mount->q));
			for (int m = 0; m < 3; m++) {
				prior(BE + m, (&u.x)[m], .006);
			}
		}
		for (int m = 0; m < USED; m++) {
			for (int q = 0; q < m; q++) {
				H[q * USED + m] = H[m * USED + q];
			}
		}
		for (int m = 0; m < USED; m++) {
			H[m * USED + m] *= 1 + 1e-9;
		}
		double L[USED * USED];
		std::memcpy(L, H, sizeof L);
		if (!cholesky(L, USED)) {
			return f;
		}
		double x[USED];
		std::memcpy(x, g, sizeof x);
		solve(L, USED, x);
		// обновление: поворот и масштаб вокруг pbar
		const Q dr = expq({x[AL], x[AL + 1], x[AL + 2]});
		const double ns = f.s + x[SC];
		const Q nra = unit(dr * f.ra); /* pbar = s Ra p̄ остаётся на месте */
		const V keep = pbar + f.ta, moved = rot(dr, pbar) * (ns / f.s);
		f.ta = keep - moved + V{x[TA], x[TA + 1], x[TA + 2]};
		f.ra = nra;
		f.s = ns;
		f.d = f.d + V{x[DD], x[DD + 1], x[DD + 2]};
		f.q = unit(expq({x[BE], x[BE + 1], x[BE + 2]}) * f.q);
		f.tau += std::clamp(x[TT], -.02, .02);
		f.k += x[KK];
		// ошибка по кускам: соседние отсчёты связаны, поэтому считаются блоками по block секунд
		double big = 0;
		for (int m = 0; m < USED; m++) {
			big = std::max(big, std::fabs(x[m]));
		}
		if (it >= 3 && (big < 2e-6 || it == 13)) {
			double S[USED * USED] = {}, G[USED] = {};
			double from = r[0].t;
			int blocks = 0;
			auto flush = [&] {
				for (int m = 0; m < USED; m++) {
					for (int q = 0; q < USED; q++) {
						S[m * USED + q] += G[m] * G[q];
					}
				}
				std::fill(G, G + USED, 0.);
				blocks++;
			};
			for (int i = 0; i < f.n; i++) {
				if (r[i].t - from > o.block) {
					flush();
					from = r[i].t;
				}
				if (wt[i] <= 0) {
					continue;
				}
				const double a = ep[i] / (3 * sp), c = eq[i] / (3 * sq);
				for (int k = 0; k < 6; k++) {
					const double w = k < 3 ? 1 / (1 + a * a) / (sp * sp) : 1 / (1 + c * c) / (sq * sq);
					const double *l = &J[(i * 6 + k) * USED];
					for (int m = 0; m < USED; m++) {
						G[m] += w * l[m] * e[i * 6 + k];
					}
				}
			}
			flush();
			const double corr = blocks > 3 ? (double)blocks / (blocks - 2) : 4;
			double C[USED * USED]; /* C = H^-1 S H^-1 */
			for (int q = 0; q < USED; q++) {
				double c[USED];
				for (int m = 0; m < USED; m++) {
					c[m] = S[m * USED + q];
				}
				solve(L, USED, c);
				for (int m = 0; m < USED; m++) {
					C[m * USED + q] = c[m];
				}
			}
			for (int m = 0; m < USED; m++) {
				double c[USED];
				for (int q = 0; q < USED; q++) {
					c[q] = C[m * USED + q];
				}
				solve(L, USED, c);
				for (int q = 0; q < USED; q++) {
					C[m * USED + q] = c[q] * corr;
				}
			}
			auto sg = [&](int m) { return std::sqrt(std::max(0., C[m * USED + m])); };
			f.yaw = sg(AL + 1) * 57.29578;
			f.tilt = std::hypot(sg(AL), sg(AL + 2)) * 57.29578;
			f.pos = std::sqrt(sg(TA) * sg(TA) + sg(TA + 1) * sg(TA + 1) + sg(TA + 2) * sg(TA + 2)) * 1000;
			f.ss = sg(SC);
			f.lever = std::sqrt(sg(DD) * sg(DD) + sg(DD + 1) * sg(DD + 1) + sg(DD + 2) * sg(DD + 2)) * 1000;
			f.ok = true;
			break;
		}
	}
	f.centre = mid;
	{
		std::vector<double> a, c;
		double xx = 0, zz = 0;
		for (const Row &x : r) {
			const V q = x.pc - mid;
			xx += q.x * q.x;
			zz += q.z * q.z;
			c.push_back(q.y);
		}
		f.spread = std::sqrt((xx + zz) / f.n);
		std::sort(c.begin(), c.end());
		f.high = c[c.size() * 95 / 100] - c[c.size() * 5 / 100];
	}
	return f;
}
} // namespace align
