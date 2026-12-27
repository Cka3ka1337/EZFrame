// SPDX-License-Identifier: Unlicense
// align_live.h: живое совмещение трекеров Vive с комнатой шлема внутри драйвера. Само замечает трекер, жёстко
// закреплённый на контроллере (или шлеме): скорости поворота совпадают; собирает движения, решает (align.h), хранит
// результат по комнатам шлема и применяет. Говорит дважды: начало и готово; дальше, пока крепление то же, молча
// уточняет. Станциям сбросили калибровку: мир станций узнаётся по их местам и пересчитывается.
#pragma once
#include "align.h"
#include <atomic>
#include <sys/stat.h>
#include <sys/types.h>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <algorithm>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace align {
// BODY трекер, WAND прочие от станций, BASE станция
enum Kind { NONE, HEAD, HAND, BODY, WAND, BASE };

// комната = s*r*станции + t
struct Shift
{
	Q r;
	V t;
	double s = 1;
};

inline V go(const Shift &m, V p)
{
	return rot(m.r, p) * m.s + m.t;
}

using Bases = std::vector<std::pair<std::string, V>>;

struct Saved
{
	uint64_t room = 0;
	Shift m;
	double yaw = 0, pos = 0;
	Q mq;
	V md;
	std::string when = "-", what = "-";
	Bases bases;
	double ss = 0, span = 0,
		   edge = 0; /* ошибка масштаба, как широко ходил (м), чего ждать в 2,5 м от середины (мм); 0 = старая запись */
};

// Жёсткий перенос a -> b по общим точкам; худший остаток в метрах, -1 если точек мало
inline double rigid(const std::vector<V> &a, const std::vector<V> &b, Q &r, V &t)
{
	const size_t n = a.size();
	if (n < 3) {
		return -1;
	}
	V ca, cb;
	for (size_t i = 0; i < n; i++) {
		ca = ca + a[i], cb = cb + b[i];
	}
	ca = ca * (1. / n);
	cb = cb * (1. / n);
	double M[3][3] = {};
	for (size_t i = 0; i < n; i++) {
		const V x = b[i] - cb, y = a[i] - ca;
		const double u[3] = {x.x, x.y, x.z}, w[3] = {y.x, y.y, y.z};
		for (int k = 0; k < 3; k++) {
			for (int j = 0; j < 3; j++) {
				M[k][j] += u[k] * w[j];
			}
		}
	}
	r = best_rotation(M);
	t = cb - rot(r, ca);
	double worst = 0;
	for (size_t i = 0; i < n; i++) {
		worst = std::max(worst, len(rot(r, a[i]) + t - b[i]));
	}
	return worst;
}

// То же, но одна или две точки могли сдвинуться: берётся самый большой согласный набор (не меньше трёх). moved: номера
// сдвинутых
inline double rigid_most(const std::vector<V> &a, const std::vector<V> &b, Q &r, V &t, std::vector<int> &moved,
						 double fine = .02)
{
	const int n = (int)a.size();
	moved.clear();
	double best = -1;
	Q br;
	V bt;
	int size = 0;
	unsigned keep = 0;
	for (unsigned m = 1; m < (1u << n); m++) {
		std::vector<V> x, y;
		for (int i = 0; i < n; i++) {
			if (m >> i & 1) {
				x.push_back(a[i]), y.push_back(b[i]);
			}
		}
		const int c = (int)x.size();
		if (c < 3 || c < size) {
			continue;
		}
		Q q;
		V v;
		const double e = rigid(x, y, q, v);
		if (e < 0 || (e > fine && c < n)) {
			continue;
		}
		const bool good = e <= fine;
		if (best < 0 || (good && (best > fine || c > size || e < best))) {
			best = e;
			br = q;
			bt = v;
			size = good ? c : 0;
			keep = m;
		}
	}
	if (best < 0) {
		return -1;
	}
	r = br;
	t = bt;
	for (int i = 0; i < n; i++) {
		if (!(keep >> i & 1)) {
			moved.push_back(i);
		}
	}
	return best;
}

struct Live
{
	struct Dev
	{
		Kind kind = NONE;
		std::string name;
		Track tr;
		double seen = -9;
		std::vector<float> rate;
		double mean = 0;
	};

	static constexpr double STEP = .01, WIN = 2.6, H = .1, LONG = 900,
							BESIDE = .9 /* ближе к станции трекер врёт: она его слепит, остальные загорожены */;
	static constexpr int LAG = 12;
	// куда хранить; папка для записей
	std::function<void(const char *)> log = [](const char *) {}, sound = [](const char *) {};
	std::string file, dump;
	std::mutex mx, mc;
	Dev dev[64];
	Shift cur;
	std::atomic<bool> on{false};
	std::vector<Saved> all;
	Bases bases;
	std::map<std::string, Q> turn; /* повороты станций */
	double proved = -1;            /* когда совмещение подтверждено трекером, в этом мире станций */
	uint64_t room = 0;
	bool known = false;

	// трекер, который оказался не жёстко (на запястье), не пробовать какое-то время
	enum State { IDLE, COLLECT, REFINE } state = IDLE;

	int a = -1, b = -1, pa = -1, pb = -1;
	double began = 0, checked = 0, fitted = 0, moved = 0, lag = 0, off = 0, mapped = 0;
	bool sure = false, voice = false, hinted = false;
	Fit last;
	char buf[512];
	double deny[64] = {}, wait[64] = {};
	// последнее удачное крепление: то же самое узнаётся молча
	Fit mount;
	std::string pair_name;

	// --- вход: каждая поза в мире своей системы, t = когда устройство там было
	void pose(int i, Kind k, const char *name, double t, V p, Q q, bool valid)
	{
		if (i < 0 || i >= 64 || k == NONE) {
			return;
		}
		std::lock_guard<std::mutex> g(mx);
		Dev &d = dev[i];
		if (d.kind == NONE) {
			d.kind = k;
			d.name = name;
		}
		if (!valid) {
			return;
		}
		if (k == BASE) {
			turn[d.name] = unit(q);
			for (auto &x : bases) {
				if (x.first == d.name) {
					x.second = p;
					return;
				}
			}
			bases.push_back({d.name, p});
			return;
		}
		if (!d.tr.empty() && t <= d.tr.back().t + .001) {
			return; /* тысячи раз в секунду не нужны */
		}
		d.tr.push_back({t, p, unit(q)});
		d.seen = t;
		const double keep = 5; /* долгая запись пары в la, lb, lh */
		if (d.tr.size() > 64 && d.tr.front().t < t - keep - 3) {
			d.tr.erase(d.tr.begin(), std::lower_bound(d.tr.begin(), d.tr.end(), t - keep,
													  [](const Pose &x, double y) { return x.t < y; }));
		}
	}

	bool shift(Shift &m)
	{
		if (!on.load(std::memory_order_relaxed)) {
			return false;
		}
		std::lock_guard<std::mutex> g(mc);
		m = cur;
		return true;
	}

	void use(const Shift &m)
	{
		std::lock_guard<std::mutex> g(mc);
		cur = m;
		on = true;
	}

	// --- хранение: строка на комнату
	void load()
	{
		FILE *f = fopen(file.c_str(), "rb");
		if (!f) {
			return;
		}
		all.clear();
		char l[2048];
		while (fgets(l, sizeof l, f)) {
			Saved s;
			unsigned long long r;
			char w[64], o[64];
			int n = 0;
			if (sscanf(l, "%llu %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %63s %63s%n", &r,
					   &s.m.r.w, &s.m.r.x, &s.m.r.y, &s.m.r.z, &s.m.t.x, &s.m.t.y, &s.m.t.z, &s.m.s, &s.yaw, &s.pos,
					   &s.mq.w, &s.mq.x, &s.mq.y, &s.mq.z, &s.md.x, &s.md.y, &s.md.z, w, o, &n) != 20) {
				continue;
			}
			s.room = r;
			s.when = w;
			s.what = o;
			s.m.r = unit(s.m.r);
			s.mq = unit(s.mq);
			const char *p = l + n;
			char nm[48];
			V v;
			int k;
			while (sscanf(p, " %47s %lf %lf %lf%n", nm, &v.x, &v.y, &v.z, &k) == 4) {
				p += k;
				if (nm[0] == '=') {
					s.ss = v.x, s.span = v.y, s.edge = v.z;
				} else {
					s.bases.push_back({nm, v});
				}
			}
			all.push_back(s);
		}
		fclose(f);
		stamp = mtime(file);
		snprintf(buf, sizeof buf, "совмещение: сохранено комнат %zu", all.size());
		log(buf);
	}

	// Калибровку поправили снаружи (tools/apply.py): взять новую на ходу, раз в пару секунд
	long long stamp = 0;

	static long long mtime(const std::string &p)
	{
		struct _stat64 s;
		return _stat64(p.c_str(), &s) ? 0 : (long long)s.st_mtime * 100000 + s.st_size % 100000;
	}

	void reload()
	{
		const long long t = mtime(file);
		if (!t || t == stamp) {
			return;
		}
		load();
		if (!room) {
			return;
		}
		proved = -1;
		if (state != IDLE) {
			drop("калибровку поправили в файле");
		}
		choose();
		log("совмещение: файл калибровки изменён снаружи, применил");
	}

	void store()
	{
		const std::string t = file + ".new";
		FILE *f = fopen(t.c_str(), "wb");
		if (!f) {
			log("совмещение: НЕ СОХРАНЕНО, файл не открылся");
			return;
		}
		for (const Saved &s : all) {
			fprintf(
				f,
				"%llu %.10f %.10f %.10f %.10f %.6f %.6f %.6f %.6f %.4f %.3f %.8f %.8f %.8f %.8f %.6f %.6f %.6f %s %s",
				(unsigned long long)s.room, s.m.r.w, s.m.r.x, s.m.r.y, s.m.r.z, s.m.t.x, s.m.t.y, s.m.t.z, s.m.s, s.yaw,
				s.pos, s.mq.w, s.mq.x, s.mq.y, s.mq.z, s.md.x, s.md.y, s.md.z, s.when.c_str(), s.what.c_str());
			for (auto &x : s.bases) {
				fprintf(f, " %s %.5f %.5f %.5f", x.first.c_str(), x.second.x, x.second.y, x.second.z);
			}
			if (s.edge > 0) {
				fprintf(f, " =fit %.6f %.3f %.2f", s.ss, s.span, s.edge);
			}
			fputc('\n', f);
		}
		const bool ok = !ferror(f);
		fclose(f);
		if (ok) {
			std::remove(file.c_str());
			if (std::rename(t.c_str(), file.c_str())) {
				log("совмещение: НЕ СОХРАНЕНО, не переименовалось");
			}
			stamp = mtime(file);
		}
	}

	Saved *find(uint64_t r)
	{
		for (auto &s : all) {
			if (s.room == r) {
				return &s;
			}
		}
		return nullptr;
	}

	// Комната или мир станций сменились: выбрать совмещение. Станции те же, а их мир другой: пересчитать через их места
	void choose()
	{
		Saved *s = find(room);
		if (!s) {
			if (known || on) {
				log("совмещение: для этой комнаты калибровки нет, трекеры не двигаю");
			}
			on = false;
			known = false;
			return;
		}
		Shift m = s->m;
		std::vector<V> o, n;
		std::vector<std::string> nm;
		{
			std::lock_guard<std::mutex> g(mx);
			for (auto &x : bases) {
				for (auto &y : s->bases) {
					if (x.first == y.first) {
						o.push_back(y.second), n.push_back(x.second), nm.push_back(x.first);
					}
				}
			}
		}
		Q r;
		V t;
		std::vector<int> mv;
		const double e = n.size() > 8 ? -1 : rigid_most(n, o, r, t, mv);
		std::string how;
		if (e >= 0) {
			double away = 0;
			for (size_t i = 0; i < n.size(); i++) {
				if (std::find(mv.begin(), mv.end(), (int)i) == mv.end()) {
					away = std::max(away, len(n[i] - o[i]));
				}
			}
			const bool turned = len(logq(r)) > .0035 || away > .012;
			rebased = turned;
			if (turned) {
				proved = -1;
			}
			if (e < .03) {
				if (turned) {
					m.t = go(s->m, t);
					m.r = unit(s->m.r * r);
					how = ", мир станций другой: пересчитан по их местам";
				}
				for (int i : mv) {
					const V d = rot(r, n[i]) + t - o[i];
					char w[96];
					snprintf(w, sizeof w, "; СДВИНУТА %s на %.0f см", nm[i].c_str(), len(d) * 100);
					how += w;
				}
			} else {
				how = ", СТАНЦИИ СДВИНУТЫ: нужна новая калибровка";
			}
		}
		Shift was;
		const bool had = shift(was);
		if (!had || std::fabs(was.s - m.s) > 1e-6 || len(go(was, V{}) - go(m, V{})) > .003 ||
			len(logq(inv(was.r) * m.r)) > .0009) {
			use(m);
			snprintf(buf, sizeof buf,
					 "совмещение: комната …%06llu, калибровка %s (%s), поворот %.2f°, масштаб %.4f, станций сверено "
					 "%zu (%.0f мм)%s",
					 (unsigned long long)(room % 1000000), s->when.c_str(), s->what.c_str(),
					 2 * std::atan2(m.r.y, m.r.w) * 57.29578, m.s, e < 0 ? 0 : n.size() - mv.size(),
					 std::max(0., e) * 1000, how.c_str());
			log(buf);
		}
		known = true;
	}

	// Совмещение, найденное камерами шлема (sight.h). edge: чего ждать в углах, мм
	void adopt(const Shift &m, double err, const char *how)
	{
		Saved s;
		if (Saved *o = find(room)) {
			s = *o;
		} else {
			s.room = room;
			s.what = "камеры";
		}
		s.m = m;
		s.pos = err;
		s.edge = std::max(9., 2.5 * err);
		s.ss = .002;
		s.span = 0;
		char w[64];
		const time_t now = time(nullptr);
		strftime(w, sizeof w, "%Y-%m-%d_%H:%M", localtime(&now));
		s.when = std::string(w) + how;
		{
			std::lock_guard<std::mutex> g(mx);
			s.bases = bases;
		}
		rebased = false;
		use(m);
		known = true;
		if (Saved *o = find(room)) {
			*o = s;
		} else {
			all.push_back(s);
		}
		store();
	}

	std::vector<std::pair<std::string, Pose>> stations()
	{
		std::lock_guard<std::mutex> g(mx);
		std::vector<std::pair<std::string, Pose>> r;
		for (auto &b : bases) {
			auto i = turn.find(b.first);
			if (i != turn.end()) {
				r.push_back({b.first, {0, b.second, i->second}});
			}
		}
		return r;
	}

	void rates(Dev &d, double t1)
	{
		d.rate.clear();
		const int n = (int)(WIN / STEP);
		if (d.tr.size() < 40 || d.tr.back().t < t1) {
			return;
		}
		std::vector<Q> q(n + (int)(H / STEP) + 1);
		size_t j = 0;
		const double t0 = t1 - WIN - H;
		if (d.tr.front().t > t0) {
			return;
		}
		for (size_t i = 0; i < q.size(); i++) {
			const double t = t0 + i * STEP;
			while (j + 1 < d.tr.size() && d.tr[j + 1].t < t) {
				j++;
			}
			if (j + 1 >= d.tr.size() || d.tr[j + 1].t - d.tr[j].t > .06) {
				return;
			}
			q[i] = mix(d.tr[j].q, d.tr[j + 1].q, std::clamp((t - d.tr[j].t) / (d.tr[j + 1].t - d.tr[j].t), 0., 1.));
		}
		const int h = (int)(H / STEP);
		double m = 0;
		for (int i = 0; i < n; i++) {
			d.rate.push_back((float)(len(logq(inv(q[i]) * q[i + h])) / H));
			m += d.rate.back();
		}
		d.mean = m / n;
	}

	static Twin pair(const std::vector<float> &x, const std::vector<float> &y)
	{
		Twin r;
		const int n = (int)x.size();
		for (int l = -LAG; l <= LAG; l++) {
			double sx = 0, sy = 0, xx = 0, yy = 0, xy = 0;
			int c = 0;
			for (int i = LAG; i < n - LAG; i++) {
				const double u = x[i], w = y[i + l];
				sx += u;
				sy += w;
				xx += u * u;
				yy += w * w;
				xy += u * w;
				c++;
			}
			const double k = (c * xy - sx * sy) / std::sqrt(std::max(1e-9, (c * xx - sx * sx) * (c * yy - sy * sy)));
			if (k > r.corr) {
				r = {k, l * STEP, sx / c, sy / std::max(1e-9, sx)};
			}
		}
		return r;
	}

	// Запись пары копится отдельно от живых поз: замок, которого ждут позы SteamVR, нужен на мгновение
	Track la, lb, lh;
	bool rebased = false;

	void feed(double now)
	{
		Track n[3];
		{
			std::lock_guard<std::mutex> g(mx);
			auto fresh = [&](const Track &to, const Track &from, Track &out) {
				const double t = to.empty() ? began : to.back().t;
				out.assign(
					std::upper_bound(from.begin(), from.end(), t, [](double x, const Pose &y) { return x < y.t; }),
					from.end());
			};
			fresh(la, dev[a].tr, n[0]);
			fresh(lb, dev[b].tr, n[1]);
			if (dev[a].kind != HEAD) {
				for (auto &d : dev) {
					if (d.kind == HEAD) {
						fresh(lh, d.tr, n[2]);
						break;
					}
				}
			}
		}
		Track *to[3] = {&la, &lb, &lh};
		for (int i = 0; i < 3; i++) {
			Track &x = *to[i];
			x.insert(x.end(), n[i].begin(), n[i].end());
			if (!x.empty() && x.front().t < now - LONG - 90) {
				x.erase(x.begin(), std::lower_bound(x.begin(), x.end(), now - LONG - 5,
													[](const Pose &u, double y) { return u.t < y; }));
			}
		}
	}

	static bool beside(const Bases &st, V p)
	{
		for (auto &x : st) {
			if (len(x.second - p) < BESIDE) {
				return true;
			}
		}
		return false;
	}

	// Долго сидел на одном месте: оттуда берётся немного (по секундам, свежие важнее), чтобы дальние углы весили
	// наравне
	static void thin(std::vector<Row> &r)
	{
		if (r.size() < 200) {
			return;
		}

		struct Sec
		{
			size_t from, to;
			long long cell;
		};

		std::vector<Sec> k;
		for (size_t i = 0; i < r.size();) {
			size_t j = i;
			while (j < r.size() && r[j].t - r[i].t < 1) {
				j++;
			}
			const Row &m = r[(i + j) / 2];
			const V f = rot(m.qc, {0, 0, -1});
			const long long c = (long long)std::floor(m.h.x / .3) * 1000003 + (long long)std::floor(m.h.z / .3) * 1009 +
								(long long)std::floor((std::atan2(f.x, f.z) + 3.1416) / .7854);
			k.push_back({i, j, c});
			i = j;
		}
		std::vector<char> use(k.size());
		for (int cap = 6;; cap *= 2) {
			std::vector<std::pair<long long, int>> n;
			size_t total = 0;
			for (size_t q = k.size(); q-- > 0;) {
				auto it = std::find_if(n.begin(), n.end(), [&](auto &x) { return x.first == k[q].cell; });
				if (it == n.end()) {
					n.push_back({k[q].cell, 0}), it = n.end() - 1;
				}
				use[q] = it->second++ < cap;
				total += use[q];
			}
			if (total >= std::min<size_t>(90, k.size())) {
				break;
			}
		}
		std::vector<Row> o;
		o.reserve(r.size());
		for (size_t q = 0; q < k.size(); q++) {
			if (use[q]) {
				o.insert(o.end(), r.begin() + k[q].from, r.begin() + k[q].to);
			}
		}
		r.swap(o);
	}

	std::vector<Row> rows(double t0, double t1)
	{
		Bases st;
		{
			std::lock_guard<std::mutex> g(mx);
			st = bases;
		}
		std::vector<Row> r;
		size_t j = 0;
		for (const Pose &p : la) {
			if (p.t < t0 || p.t > t1) {
				continue;
			}
			while (j + 1 < lb.size() && lb[j].t < p.t + lag) {
				j++;
			}
			if (j >= lb.size() || beside(st, lb[j].p)) {
				continue;
			}
			Pose q = p;
			if (dev[a].kind != HEAD && !at(lh, p.t, q, .1)) {
				continue;
			}
			r.push_back({p.t, p.p, q.p, p.q});
		}
		thin(r);
		return r;
	}

	// Чего ждать в 2,5 м от середины, мм. Калибровка на пятачке для дальних углов ненадёжна, как бы ладно она ни
	// сошлась
	static double reach(const Fit &f, double dp, double dy, double walk)
	{
		const double w = std::max(f.yaw, dy) / 57.29578, p = std::max(f.pos, dp), x = std::max(0., 2. - walk) * 6;
		return std::sqrt(p * p + (w * w + f.ss * f.ss) * 6.25e6 + x * x);
	}

	// оба мира в настоящих метрах
	static bool sane(const Fit &f) { return std::fabs(f.s - 1) < .012; }

	void write(const char *kind, const std::vector<Row> &r, const Track &tb)
	{
		if (dump.empty()) {
			return;
		}
		char w[64], n[400];
		const time_t t = time(nullptr);
		strftime(w, sizeof w, "%m%d-%H%M%S", localtime(&t));
		snprintf(n, sizeof n, "%s/%s-%s.bin", dump.c_str(), kind, w);
		FILE *q = fopen(n, "wb");
		if (!q) {
			return;
		}
		auto put = [&](double k, double t, V p, Q z) {
			const double d[9] = {k, t, p.x, p.y, p.z, z.w, z.x, z.y, z.z};
			fwrite(d, 8, 9, q);
		};
		for (const Row &x : r) {
			put(0, x.t, x.h, Q{});
		}
		for (const Row &x : r) {
			put(1, x.t, x.pc, x.qc);
		}
		for (const Pose &x : tb) {
			put(2, x.t, x.p, x.q);
		}
		fclose(q);
	}

	void tell(const char *n)
	{
		if (voice) {
			sound(n);
		}
	}

	void drop(const char *why)
	{
		const std::string y = why;
		snprintf(buf, sizeof buf, "совмещение: %s, %s", state == REFINE ? "уточнение закончено" : "сбор остановлен",
				 y.c_str());
		log(buf);
		state = IDLE;
		a = b = -1;
		sure = voice = false;
		checked = 0;
	}

	// Насколько совпадают две половины записи: честная мера, мм на поясе и градусы
	void halves(const std::vector<Row> &r, const Track &tb, const Fit &f, const Options &o, double &dp, double &dy)
	{
		std::vector<Row> h1(r.begin(), r.begin() + r.size() / 2), h2(r.begin() + r.size() / 2, r.end());
		Options oh = o;
		oh.lag = f.tau;
		oh.mount = &f;
		const Fit x = fit(h1, tb, oh), y = fit(h2, tb, oh);
		const V belt = f.centre - V{0, .4, 0}, src = rot(inv(f.ra), belt - f.ta) * (1 / f.s);
		auto see = [&](const Fit &z) { return rot(z.ra, src) * z.s + z.ta; };
		dp = x.ok && y.ok ? len(see(x) - see(y)) * 500 : 99;
		dy = x.ok && y.ok ? len(logq(inv(x.ra) * y.ra)) * 57.29578 / 2 : 9;
	}

	// сперва применить, потом рассказывать
	void accept(const Fit &f, double dp, double dy, double walk)
	{
		Saved s;
		s.room = room;
		s.m = {f.ra, f.ta, f.s};
		s.yaw = f.yaw;
		s.pos = std::max(f.pos, dp);
		s.mq = f.q;
		s.md = f.d;
		s.ss = f.ss;
		s.span = walk;
		s.edge = reach(f, dp, dy, walk);
		rebased = false;
		proved = clock;
		char w[64];
		const time_t now = time(nullptr);
		strftime(w, sizeof w, "%Y-%m-%d_%H:%M", localtime(&now));
		s.when = w;
		{
			std::lock_guard<std::mutex> g(mx);
			s.what = dev[a].name + "/" + dev[b].name;
			s.bases = bases;
		}
		for (char &c : s.what) {
			if (c == ' ') {
				c = '_';
			}
		}
		use(s.m);
		known = true;
		mount = f;
		pair_name = s.what;
		snprintf(buf, sizeof buf,
				 "совмещение: %s за %.0f с: остаток %.1f мм %.2f°, половины расходятся на %.1f мм %.3f°, масштаб "
				 "%.4f±%.4f, дальность %+.4f, часы %+.1f мс, ходил %.2f м, в углах до %.0f мм",
				 state == REFINE ? "уточнено" : "ГОТОВО", f.seconds, f.rp, f.rq, dp, dy, f.s, f.ss, f.k, f.tau * 1000,
				 walk, s.edge);
		log(buf);
		if (Saved *old = find(room)) {
			if (state != REFINE) {
				const V belt = f.centre - V{0, .4, 0}, src = rot(inv(f.ra), belt - f.ta) * (1 / f.s),
						d = go(old->m, src) - belt;
				snprintf(
					buf, sizeof buf,
					"совмещение: прежняя калибровка (%s) отличалась на поясе на %.1f мм, поворот %.3f°, масштаб %.4f",
					old->when.c_str(), len(d) * 1000, len(logq(inv(old->m.r) * f.ra)) * 57.29578, old->m.s);
				log(buf);
			}
			*old = s;
		} else {
			all.push_back(s);
		}
		store();
	}

	// искать ли трекер, закреплённый на голове или контроллере (ключ by_tracker)
	double clock = 0;
	std::atomic<bool> hunt{true};

	void tick(double now, uint64_t r)
	{ // 5 раз в секунду
		clock = now;
		if (r && r != room) {
			room = r;
			proved = -1;
			if (state != IDLE) {
				drop("шлем сменил комнату");
			}
			choose();
			mapped = now;
		} else if (now - mapped > 3) {
			mapped = now;
			if (known) {
				Shift x;
				shift(x);
				choose();
				Shift y;
				if (state != IDLE && shift(y) && (len(x.t - y.t) > .01 || len(logq(inv(x.r) * y.r)) > .003)) {
					began = now;
					fitted = now;
					log("совмещение: мир станций поменялся, собираю заново");
				}
			}
		}
		if (state == IDLE) {
			if (now - checked < 1 || !hunt) {
				return;
			}
			checked = now;
			std::lock_guard<std::mutex> g(mx);
			int na = -1, nb = -1;
			Twin best;
			for (auto &d : dev) {
				if (d.kind == HEAD || d.kind == HAND || d.kind == BODY) {
					d.rate.clear();
					if (now - d.seen < .4) {
						rates(d, now - .25);
					}
				}
			}
			for (int i = 0; i < 64; i++) {
				if ((dev[i].kind != HEAD && dev[i].kind != HAND) || dev[i].rate.empty() || dev[i].mean < .6) {
					continue;
				}
				for (int j = 0; j < 64; j++) {
					if (dev[j].kind != BODY || dev[j].rate.empty() || now < deny[j] ||
						std::fabs(dev[j].mean / dev[i].mean - 1) > .1) {
						continue;
					}
					const Twin t = pair(dev[i].rate, dev[j].rate);
					if (t.corr > best.corr) {
						best = t, na = i, nb = j;
					}
				}
			}
			if (best.corr < .96 || std::fabs(best.ratio - 1) > .08) {
				pa = -1;
				return;
			} /* грубый отбор: жёсткость проверит решатель */
			if (na != pa || nb != pb) {
				pa = na;
				pb = nb;
				return;
			}
			a = na;
			b = nb;
			pa = -1;
			lag = best.lag;
			began = now - 3.5;
			state = COLLECT;
			sure = voice = hinted = false;
			moved = fitted = now;
			off = 0;
			la.clear();
			lb.clear();
			lh.clear();
			snprintf(buf, sizeof buf, "совмещение: %s и %s движутся похоже (%.4f, часы %+.0f мс), проверяю",
					 dev[a].name.c_str(), dev[b].name.c_str(), best.corr, best.lag * 1000);
			log(buf);
			return;
		}
		{
			std::lock_guard<std::mutex> g(mx);
			if (now - dev[b].seen > 20 || now - dev[a].seen > 20) {
				moved = -1;
			}
		}
		if (moved < 0) {
			drop("устройство пропало");
			return;
		}
		feed(now);
		// сняли с крепления: последние полторы секунды не ложатся на найденное
		if (state == REFINE && now - began > 4) {
			std::lock_guard<std::mutex> g(mx);
			std::vector<double> e, q;
			for (double t = now - 1.6; t < now - .3; t += .05) {
				Pose c, l;
				if (!at(dev[a].tr, t, c) || !at(dev[b].tr, t + last.tau, l) || beside(bases, l.p)) {
					continue;
				}
				const V x = c.p + rot(c.q, last.d) - (rot(last.ra, l.p) * last.s + last.ta);
				e.push_back(len(x));
				q.push_back(len(logq(inv(c.q * last.q) * (last.ra * l.q))));
			}
			if (e.size() > 10) {
				std::nth_element(e.begin(), e.begin() + e.size() / 2, e.end());
				std::nth_element(q.begin(), q.begin() + q.size() / 2, q.end());
				if (e[e.size() / 2] > .05 || q[q.size() / 2] > .07) {
					if (!off) {
						off = now;
					}
				} else {
					off = 0;
				}
			} else {
				off = 0;
			}
		}
		if (off && now - off > 1.5) {
			drop("трекер снят");
			return;
		}
		const double every = state == REFINE ? 15 : 1;
		if (now - fitted < every) {
			return;
		}
		fitted = now;
		const Track &tb = lb;
		const std::vector<Row> rw = rows(std::max(began, now - LONG), now - (state == REFINE ? 2.5 : .3));
		if (rw.size() < 200) {
			if (now - began > 60) {
				drop("мало данных");
			}
			return;
		}
		Options o;
		o.lag = lag;
		o.head = dev[a].kind == HEAD;
		o.step = std::max(.02, rw.size() / 90. / 3000);
		if (Saved *s = find(room)) {
			if (s->edge > 0 && s->span > 1) {
				o.s0 = s->m.s,
				o.ss0 =
					std::max(.0015, 3 * s->ss); /* масштаб у шлема один и тот же: широко измеренный помогает узким */
			}
		}
		const Fit f = fit(rw, tb, o);
		V m{};
		double hx = 0;
		for (const Row &x : rw) {
			m = m + x.h;
		}
		m = m * (1. / rw.size());
		for (const Row &x : rw) {
			hx += (x.h.x - m.x) * (x.h.x - m.x) + (x.h.z - m.z) * (x.h.z - m.z);
		}
		const double walk = std::sqrt(hx / rw.size());
		const bool arm =
			dev[a].kind == HAND; /* адаптер: трекер в 20 см от точки контроллера, дрожь его поворота множится на это
									плечо; затянутый даёт 8–10 мм и 0,5°, болтающийся 1,3° */
		const bool stiff = f.ok && f.rp < (arm ? 18 : 14) && f.rq < 1.6,
				   tight = f.ok && f.rp < (arm ? 13 : 9) && f.rq < (arm ? .9 : 1.1);
		if (!sure) {
			if (f.seconds < 5) {
				return;
			}
			if (!stiff) {
				if (now - began > 7) {
					wait[b] = std::clamp(wait[b] * 2, 30., 600.);
					deny[b] = now + wait[b];
					char w[96];
					snprintf(w, sizeof w, "закреплено не жёстко (%.0f мм, %.1f°)", f.rp, f.rq);
					drop(w);
				}
				return;
			}
			wait[b] = 0;
			sure = true;
			std::string nm = dev[a].name + "/" + dev[b].name;
			for (char &c : nm) {
				if (c == ' ') {
					c = '_';
				}
			}
			if (pair_name.empty()) {
				if (Saved *s = find(room)) {
					if (s->what == nm) {
						pair_name = nm;
						mount.q = s->mq;
						mount.d = s->md;
					}
				}
			}
			// то же крепление и совмещение ещё верно: ни слова
			// совмещение уже верно: заменить его может только лучшее
			Shift c;
			const V belt = f.centre - V{0, .4, 0};
			const bool right = shift(c) && len(go(c, rot(inv(f.ra), belt - f.ta) * (1 / f.s)) - belt) < .03;
			voice = !(nm == pair_name && len(mount.d - f.d) < .02 && len(logq(inv(mount.q) * f.q)) < .06 && right);
			tell(o.head ? "start_head" : "start");
			if (!voice) {
				log("совмещение: крепление прежнее, уточняю молча");
				state = REFINE;
				last = f;
				pair_name = nm;
			}
		}
		if (!stiff && f.seconds > 15) {
			write("loose", rw, tb);
			if (state == COLLECT) {
				tell("fail");
			}
			drop("крепление гуляет");
			wait[b] = std::clamp(wait[b] * 2, 60., 600.);
			deny[b] = now + wait[b];
			return;
		}
		if (state == COLLECT && f.seconds > 13 && walk < .2 && !hinted) {
			hinted = true;
			tell("walk");
		}
		if (!tight || f.seconds < 25) {
			return;
		}
		double dp, dy;
		halves(rw, tb, f, o, dp, dy);
		const bool fine = f.yaw < .045 && f.tilt < .06 && f.pos < 1.6 && walk > .33 && dp < 3.5 && dy < .2;
		if (!sane(f)) {
			if (f.seconds > 120) {
				drop("масштаб не похож на правду");
			}
			return;
		}
		const double edge = reach(f, dp, dy, walk);
		Saved *was = find(room);
		if (state == COLLECT) {
			if (!fine && f.seconds < 60) {
				return;
			}
			if (f.yaw > .12 || f.pos > 5) {
				return;
			}
			last = f;
			Shift c;
			const V low = f.centre - V{0, .4, 0};
			if (was && was->edge > 0 && was->edge + (rebased ? 6 : 0) < edge && shift(c) &&
				len(go(c, rot(inv(f.ra), low - f.ta) * (1 / f.s)) - low) < .02) {
				snprintf(buf, sizeof buf,
						 "совмещение: прежняя калибровка надёжнее (в углах до %.0f мм против %.0f), оставляю её",
						 was->edge, edge);
				log(buf);
				mount = f;
				pair_name = dev[a].name + "/" + dev[b].name;
				for (char &x : pair_name) {
					if (x == ' ') {
						x = '_';
					}
				}
				tell("done");
				state = REFINE;
				voice = false;
				return;
			}
			accept(f, dp, dy, walk);
			write("calib", rw, tb);
			tell(fine || (dp < 6 && dy < .35 && walk > .25) ? "done" : "weak");
			state = REFINE;
			voice = false;
			return;
		}
		if (was && walk > .25 && f.ss < .0025 && dy < .35 &&
			edge < (was->edge > 0 ? was->edge * 1.02 + (rebased ? 6 : 0) : 12)) {
			last = f;
			accept(f, dp, dy, walk);
			return;
		}
		// не лучше прежней, но говорит то же самое: значит, совмещение трекером подтверждено
		Shift c;
		const V low = f.centre - V{0, .4, 0};
		if (walk > .25 && dp < 4 && dy < .2 && shift(c) &&
			len(go(c, rot(inv(f.ra), low - f.ta) * (1 / f.s)) - low) < .005 && len(logq(inv(c.r) * f.ra)) < .0026) {
			if (proved < 0) {
				log("совмещение: трекер подтверждает прежнюю калибровку");
			}
			proved = now;
		}
	}
};
} // namespace align
