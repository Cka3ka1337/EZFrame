// SPDX-License-Identifier: Unlicense
// sight_live.h: живая часть совмещения по камерам шлема: копит точки, учит эталон, пока совмещение подтверждено
// трекером на голове, а без трекера держит совмещение по станциям. Молчит, пишет только в журнал
#pragma once
#include "sight.h"

namespace align {
struct Watch
{
	static constexpr double KEEP = 900; // с, сколько помнить точки: станции видны камерам полосами по несколько минут
										// (вспышки 120 Гц против 30 кадров)
	std::function<void(const char *)> log = [](const char *) {};
	std::string file;
	Look look;
	std::mutex mx;
	std::vector<Ray> in, buf;
	uint64_t tag = 0;
	double heard = -99, worked = 0, taught = -99, sought = 0, since = 0, said = -99;
	Seen last;
	double strange = -1, claimed = -1;
	Shift plea;
	char b[400];
	int applied = 0, learned = 0;

	void load()
	{
		if (look.load(file)) {
			snprintf(b, sizeof b, "камеры: эталон от %s, станций %zu, промах луча %.2f°", look.when.c_str(),
					 look.mark.size(), look.err);
			log(b);
		} else {
			log("камеры: эталона ещё нет, выучу, когда трекер будет на голове");
		}
	}

	// Из потока сети. now: часы ПК; t: часы шлема
	void add(const std::vector<Ray> &r, uint64_t t, double now)
	{
		std::lock_guard<std::mutex> g(mx);
		if (t != tag) {
			tag = t;
			in.clear();
			buf.clear();
			since = now;
		}
		heard = now;
		in.insert(in.end(), r.begin(), r.end());
	}

	// Сколько наборов кадров просить: каждый n-й из 30 в секунду. Пока не решено, чаще; дальше изредка
	int every(const Live &l) const
	{
		return !l.known || !last.ok ? 3 : last.err > 6 || l.state == Live::REFINE ? 6 : 15;
	}

	// Просить ли камеры на 50 Гц: вспышки станций (30 в секунду каждая) против 30 кадров почти стоят на месте, и
	// станция бывает не видна часами; против 25 кадров видны все. Включение и возврат стоят по паре секунд без камер и
	// контроллеров, поэтому только когда совмещения нет или учится эталон; в остальное время хватает того, что видно на
	// 60
	double begun = -1, burst = -1, rested = -999;
	int lessons = 0;

	bool fast(const Live &l, double now)
	{
		if (now - heard > 8 && burst < 0) {
			return false;
		}
		if (begun < 0) {
			begun = now;
		}
		const bool lost = !l.known || (burst > 0 && !(last.ok && last.err < 7));
		if (burst < 0) {
			if (!l.known && now - begun > 6 && now - rested > 600) {
				burst = now;
			}
			return burst > 0;
		}
		const double t = now - burst;
		if (t > 60 || (t > 15 && !lost)) {
			burst = -1;
			rested = now;
			return false;
		}
		return true;
	}

	int learned0 = 0;

	// С одного места не больше 40 точек на станцию и камеру: сидящий человек не перевешивает прогулку; свежие важнее
	static std::vector<Ray> even(const std::vector<Ray> &r, const std::vector<int> &own)
	{
		std::map<long long, int> n;
		std::vector<Ray> o;
		for (size_t i = r.size(); i-- > 0;) {
			if (own[i] < 0) {
				continue;
			}
			if (n[Sight::cell(r[i], own[i] >> 2)]++ < 40) {
				o.push_back(r[i]);
			}
		}
		std::reverse(o.begin(), o.end());
		return o;
	}

	static double apart(const Shift &a, const Shift &c, V at, double *deg)
	{
		const V src = rot(inv(a.r), at - a.t) * (1 / a.s);
		*deg = len(logq(inv(a.r) * c.r)) * Sight::DEG;
		return len(go(c, src) - at) * 1000;
	}

	void tick(double now, Live &l)
	{ // из потока калибровки
		{
			std::lock_guard<std::mutex> g(mx);
			buf.insert(buf.end(), in.begin(), in.end());
			in.clear();
		}
		if (buf.empty() || now - worked < 3) {
			return;
		}
		worked = now;
		const double t1 = buf.back().t;
		buf.erase(buf.begin(),
				  std::lower_bound(buf.begin(), buf.end(), t1 - KEEP, [](const Ray &r, double t) { return r.t < t; }));
		// расстановка из эталона: сиюминутные места гуляют
		std::vector<Spot> st;
		for (auto &s : l.stations()) {
			st.push_back({s.first, s.second.p, s.second.q});
		}
		if (st.size() < 3 || !l.room || now - heard > 10) {
			return;
		}
		Shift cur;
		const bool on = l.shift(cur);
		int moved = 0;
		double rest = 0;
		if (look.ok) {
			st = Sight::steady(st, look, &moved, &rest);
		}
		if (on) { // лампы и отражения далеко от станций не копить; запас 4° на случай, если совмещение уехало
			if (buf.size() > 6000) {
				std::vector<int> own;
				Sight::claim(buf, st, look, cur, 4, own);
				std::vector<Ray> k;
				for (size_t i = 0; i < buf.size(); i++) {
					if (own[i] >= 0 || buf[i].t > t1 - 40) {
						k.push_back(buf[i]);
					}
				}
				buf.swap(k);
			}
		}
		// трекер на голове прямо сейчас подтверждает совмещение: учиться, но не бесконечно
		if (on && l.state == Live::REFINE && l.proved > 0 && now - l.proved < 45 && !l.rebased) {
			if (now - taught < 60 || learned >= 6) {
				return;
			}
			std::vector<int> own;
			Sight::claim(buf, st, look, cur, 1.6, own);
			const auto r = even(buf, own);
			V c = Sight::middle(r);
			double h = 0;
			for (auto &x : r) {
				h += (x.o.x - c.x) * (x.o.x - c.x) + (x.o.z - c.z) * (x.o.z - c.z);
			}
			const double span = std::sqrt(h / std::max<size_t>(1, r.size()));
			if (r.size() < 400 || span < .45) {
				return;
			}
			taught = now; /* урок засчитан, только когда точек хватило */
			Look n = look;
			n.ok = false;
			const double e = Sight::learn(r, st, cur, n);
			if (e > .14) {
				return;
			}
			if (look.ok && !moved && rest < .02 && e > look.err * 1.1 + .01) {
				return;
			}
			char w[64];
			const time_t t = time(nullptr);
			strftime(w, sizeof w, "%Y-%m-%d_%H:%M", localtime(&t));
			n.when = w;
			look = n;
			look.save(file);
			learned++;
			last = Seen{};
			last.ok = true;
			last.err = 3;
			last.m = cur;
			snprintf(b, sizeof b,
					 "камеры: эталон выучен по трекеру: точек %zu, промах луча %.3f° на отложенных, размах %.1f м, "
					 "станций %zu",
					 r.size(), e, span, look.mark.size());
			log(b);
			return;
		}
		// без трекера
		// мир станций тот же, что при калибровке: наклон известен
		const bool level = on && look.ok && !l.rebased && !moved && rest < .02;
		Seen s;
		if (on) {
			std::vector<int> own;
			Sight::claim(buf, st, look, cur, 3, own);
			s = Sight::find(even(buf, own), st, look, cur, true, level);
		}
		// карта шлема могла сдвинуться внезапно (потеря трекинга): свежая минута дважды подряд уверенно спорит со всем
		// накопленным, значит, старое выбросить
		if (s.ok && t1 - buf.front().t > 120) {
			std::vector<Ray> f(
				std::lower_bound(buf.begin(), buf.end(), t1 - 60, [](const Ray &r, double t) { return r.t < t; }),
				buf.end());
			std::vector<int> own;
			Sight::claim(f, st, look, s.m, 3, own);
			const Seen n = Sight::find(even(f, own), st, look, s.m, true, level);
			V c = Sight::middle(f);
			c.y -= .5;
			double g = 0;
			const bool odd = n.ok && n.stations >= 3 && n.err < 12 &&
							 apart(s.m, n.m, c, &g) > std::max(10., 2. * std::hypot(n.err, s.err));
			if (!odd) {
				strange = -1;
			} else if (strange < 0) {
				strange = now;
			} else if (now - strange > 10) {
				strange = -1;
				buf.swap(f);
				s = n;
				log("камеры: карта шлема сдвинулась, старые точки выброшены");
			}
		}
		if (!s.ok && buf.size() > 1500 && now - sought > 15 && t1 - buf.front().t > 12) {
			sought = now;
			Shift m;
			if (Sight::search(buf, st, look, m)) {
				std::vector<int> own;
				Sight::claim(buf, st, look, m, 3, own);
				s = Sight::find(even(buf, own), st, look, m);
			}
		}
		if (!s.ok) {
			if (now - said > 60) {
				said = now;
				snprintf(b, sizeof b, "камеры: пока не решаю: %s (точек %zu)", s.why.c_str(), buf.size());
				log(b);
			}
			return;
		}
		// эталон от другой расстановки или его нет
		if (look.ok) {
			s.err = std::hypot(s.err, 5.); // сами точки обещают меньше, чем выходит против калибровки через контроллер
		}
		if (!look.ok) {
			s.err = std::hypot(s.err, 30.);
		}
		// калибровка по трекеру
		V low = Sight::middle(buf);
		low.y -= .5;
		double deg = 9;
		const double d = on ? apart(cur, s.m, low, &deg) : 1e9;
		Saved *sv = l.find(l.room);
		const bool ours =
			on && sv && sv->when.size() > 2 &&
			sv->when.compare(sv->when.size() - 2, 2, "к") == 0; /* применено камерами: sv->pos = их ошибка тогда */
		const bool firm = on && !ours;
		bool go_ = false;
		if (!on) {
			go_ = s.err < 45;
		} else if (ours) {
			go_ = s.err < 14 && (d > std::max(10., 2.2 * s.err) || deg > std::max(.3, 3 * s.yaw) ||
								 (s.err < sv->pos * .85 && (d > 1.5 || deg > .03)));
		} else { // калибровку по трекеру трогать, только если все четыре станции с разных мест минуту-две подряд
				 // говорят одно и то же (мир станций сменился: три станции, 30 с)
			const bool sure = s.err < 10 && s.stations >= (l.rebased ? 3 : 4) && s.spread > .2,
					   off = d > std::max(10., 1.3 * s.err) || deg > std::max(.35, 4 * s.yaw);
			double g = 0;
			if (!sure || !off) {
				claimed = -1;
			} else if (claimed < 0 || apart(plea, s.m, low, &g) > 6) {
				claimed = now, plea = s.m;
			} else {
				go_ = now - claimed > (l.rebased ? 30 : d > 20 || deg > .6 ? 60 : 120); // явный сдвиг быстрее
			}
		}
		if (go_) {
			claimed = -1;
			l.adopt(s.m, s.err, "к");
			applied++;
			snprintf(b, sizeof b,
					 "камеры: совмещение %s: сдвиг у пояса %.0f мм, поворот %.2f°; ошибка ±%.1f мм; станций %d, точек "
					 "%d, промах луча %.2f°, размах %.1f м",
					 on ? firm ? "по трекеру устарело, заменено" : "уточнено" : "найдено с нуля", on ? d : 0.,
					 on ? deg : 0., s.err, s.stations, s.rays, s.miss, s.spread);
			log(b);
		} else if (now - said > 300) {
			said = now;
			snprintf(b, sizeof b,
					 "камеры: совмещение верно: расходится с камерами на %.1f мм и %.2f° (сами ±%.1f мм), станций %d, "
					 "точек %d",
					 d, deg, s.err, s.stations, s.rays);
			log(b);
		}
		last = s;
	}
};
} // namespace align
