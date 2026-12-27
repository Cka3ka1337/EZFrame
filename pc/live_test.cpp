// SPDX-License-Identifier: Unlicense
// live_test: проверка живой калибровки без SteamVR: подставные шлем, контроллеры, трекеры на теле и на запястье,
// станции. Время идёт быстрее настоящего
#include "sim.h"
#include <chrono>
static std::string sounds;
static double T;
static bool loud = true;
static int started = 0;

static Live *make(const char *file)
{
	auto *l = new Live;
	l->file = file;
	l->log = [](const char *s) {
		if (loud) {
			printf("      %6.1f с  %s\n", T, s);
		}
	};
	l->sound = [](const char *s) {
		printf("      %6.1f с  ГОЛОС: %s\n", T, s);
		sounds += s;
		sounds += ' ';
	};
	l->load();
	return l;
}

static V nudge;

static void bases(Live &l, Sim &m, double noise)
{
	const V b[4] = {V{2.2, 2.2, 1.9} + nudge, {-2.1, 2.1, 2.}, {-2.2, 2.3, -1.9}, {2.1, 2.2, -2.1}};
	for (int i = 0; i < 4; i++) {
		Pose p{0, b[i], {}};
		p = m.lh(p);
		p.p = p.p + V{m.n(m.g), m.n(m.g), m.n(m.g)} * noise;
		char s[16];
		snprintf(s, sizeof s, "LHB-%d", i);
		l.pose(20 + i, BASE, s, 0, p.p, p.q, true);
	}
}

static double spent;

static void run(Live &l, Sim &m, double t0, double t1, bool on_ctl, bool wrist, uint64_t room)
{
	double tick = t0;
	for (double t = t0; t < t1; t += 1 / 360.) {
		T = t;
		const int k = (int)std::lround((t - t0) * 360);
		if (k % 4 == 0) {
			const Pose h = m.hw(m.skull(t), t);
			l.pose(0, HEAD, "HMD", t, h.p, h.q, true);
			for (int j = 0; j < 2; j++) {
				const Pose c = m.hw(m.hand(t, j), t);
				l.pose(1 + j, HAND, j ? "VRLINK_Right" : "VRLINK_Left", t, c.p, c.q, true);
			}
		}
		for (int j = 1; j < 5; j++) {
			const Pose b = m.lh(m.body(t - .017, j));
			l.pose(4 + j, BODY, ("LHR-BODY" + std::to_string(j)).c_str(), t, b.p, b.q, true);
		}
		if (on_ctl || wrist) {
			Pose w = on_ctl ? m.mounted(t - .017) : m.wrist(t - .017);
			if (m.table) {
				w.p = {1.2, .75, -.4};
				w.q = expq({0, .3, 0});
			}
			const Pose b = m.lh(w);
			l.pose(12, BODY, "LHR-HAND", t, b.p, b.q, true);
		}
		if (t >= tick) {
			tick += .2;
			const auto x = std::chrono::steady_clock::now();
			l.tick(t, room);
			spent += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - x).count();
		}
	}
}

static int bad = 0;

static void ck(const char *n, bool ok, const char *more = "")
{
	printf("%s %s %s\n", ok ? "ок  " : "СБОЙ", n, more);
	bad += !ok;
}

static double err(Live &l, Sim &m, double *deg = nullptr)
{
	Shift k;
	if (!l.shift(k)) {
		return 1e9;
	}
	double w = 0;
	for (V p : {V{0, 1., 0}, V{.8, .1, .5}, V{-.7, .1, -.6}, V{.3, 1.3, -.8}}) {
		Pose x{0, p, {}};
		const V src = rot(inv(m.ra), p - m.ta) * (1 / m.s);
		w = std::max(w, len(go(k, src) - p) * 1000);
	}
	if (deg) {
		*deg = len(logq(k.r * inv(m.ra))) * 57.29578;
	}
	return w;
}

int main()
{
	const char *F = "live_test.txt";
	std::remove(F);
	char b[160];
	double dg;
	const Q r0 = expq({.004, 2.1, -.003});
	const V t0{1.1, .3, -2.};
	{
		puts("== 1. игра с трекерами на теле и на запястье, потом контроллер в адаптере");
		Live *l = make(F);
		Sim m(5, r0, t0, .9955, true);
		bases(*l, m, 0);
		spent = 0;
		run(*l, m, 0, 60, false, true, 777);
		ck("минута игры: голос молчит, калибровки нет", sounds.empty() && !l->on);
		snprintf(b, sizeof b, "%.2f мс в секунду", spent / 60);
		ck("счёт вхолостую дёшев", spent / 60 < 4, b);
		sounds.clear();
		run(*l, m, 60, 150, true, false, 777);
		const double e = err(*l, m, &dg);
		snprintf(b, sizeof b, "худшая ошибка у тела %.1f мм, поворот %.3f°", e, dg);
		ck("откалибровано", e < 4 && dg < .15, b);
		ck("голос: начало и готово, больше ни слова", sounds == "start done ", sounds.c_str());
		delete l;
	}
	{
		puts("== 2. новый запуск: та же комната");
		sounds.clear();
		Live *l = make(F);
		Sim m(6, r0, t0, .9955, true);
		bases(*l, m, .001);
		run(*l, m, 0, 6, false, false, 777);
		const double e = err(*l, m, &dg);
		snprintf(b, sizeof b, "%.1f мм", e);
		ck("совмещение поднялось само", e < 4.5, b);
		run(*l, m, 6, 10, false, false, 888);
		ck("чужая комната: не применяется", !l->on);
		run(*l, m, 10, 14, false, false, 777);
		ck("вернулся: применяется", l->on);
		delete l;
	}
	{
		puts("== 3. станциям сбросили калибровку: их мир повёрнут и сдвинут");
		Live *l = make(F);
		Sim m(7, r0 * expq({.01, -1.3, .006}), V{-.6, .1, 1.4}, .9955, true);
		bases(*l, m, .003);
		run(*l, m, 0, 5, false, false, 777);
		const double e = err(*l, m, &dg);
		snprintf(b, sizeof b, "ошибка у тела %.1f мм, поворот %.3f° (места станций с шумом 3 мм)", e, dg);
		ck("пересчитано по местам станций", e < 12 && dg < .3, b);
		delete l;
	}
	{
		puts("== 3б. сдвинули опорную станцию на 68 см, и весь мир станций уехал за ней");
		Live *l = make(F);
		Sim m(12, r0 * expq({.05, -.12, .03}), V{.3, .1, -1.6}, .9955, true);
		nudge = {.3, .11, -.6};
		bases(*l, m, .003);
		nudge = {};
		run(*l, m, 0, 5, false, false, 777);
		const double e = err(*l, m, &dg);
		snprintf(b, sizeof b, "ошибка у тела %.1f мм, поворот %.3f°", e, dg);
		ck("пересчитано по трём неподвижным", e < 14 && dg < .35, b);
		delete l;
	}
	{
		puts("== 4. стоит на месте");
		sounds.clear();
		Live *l = make("live_test2.txt");
		std::remove("live_test2.txt");
		Sim m(8, r0, t0, 1.004, false);
		bases(*l, m, 0);
		run(*l, m, 0, 80, true, false, 777);
		const double e = err(*l, m, &dg);
		snprintf(b, sizeof b, "%s| ошибка %.1f мм %.3f°", sounds.c_str(), e, dg);
		ck("подсказал пройтись, принял как слабую", sounds == "start walk weak " && e < 12, b);
		delete l;
	}
	{
		puts("== 5. адаптер болтается на 4°");
		sounds.clear();
		Live *l = make("live_test3.txt");
		std::remove("live_test3.txt");
		Sim m(9, r0, t0, 1., true);
		m.loose = .07;
		bases(*l, m, 0);
		run(*l, m, 0, 40, true, false, 777);
		ck("не принято", !l->on, sounds.c_str());
		delete l;
	}
	{
		puts("== 6. трекер на шлеме четыре минуты, потом снят и надет снова, потом контроллер");
		sounds.clear();
		const char *G = "live_test4.txt";
		std::remove(G);
		Live *l = make(G);
		Sim m(21, r0, t0, 1.0084, true);
		m.head_on = true;
		bases(*l, m, 0);
		run(*l, m, 0, 240, true, false, 777);
		const double e = err(*l, m, &dg);
		snprintf(b, sizeof b, "%s| ошибка %.1f мм %.3f°", sounds.c_str(), e, dg);
		ck("за 4 минуты две фразы, точность растёт", sounds == "start_head done " && e < 4, b);
		m.table = true;
		run(*l, m, 240, 260, true, false, 777);
		m.table = false;
		ck("снят и лежит на столе: понял, молчит", l->state == Live::IDLE && sounds == "start_head done ",
		   sounds.c_str());
		run(*l, m, 260, 330, true, false, 777);
		ck("надет снова так же: молчит", sounds == "start_head done " && l->state == Live::REFINE, sounds.c_str());
		m.head_on = false;
		m.table = true;
		run(*l, m, 330, 336, true, false, 777);
		m.table = false;
		run(*l, m, 336, 410, true, false, 777);
		ck("контроллер в адаптере: снова две фразы", sounds == "start_head done start done ", sounds.c_str());
		delete l;
		sounds.clear();
		l = make(G);
		Sim k(22, r0, t0, 1.0084, true);
		bases(*l, k, .001);
		run(*l, k, 0, 90, true, false, 777);
		ck("новый запуск, то же крепление: молчит", sounds.empty() && l->state == Live::REFINE, sounds.c_str());
		delete l;
		std::remove(G);
	}
	{
		puts("== 7. сброс комнаты станциям посреди калибровки");
		sounds.clear();
		const char *G = "live_test5.txt";
		std::remove(G);
		Live *l = make(G);
		Sim m(31, r0, t0, 1.0084, true);
		m.head_on = true;
		bases(*l, m, 0);
		run(*l, m, 0, 40, true, false, 777);
		Sim n = m;
		n.ra = r0 * expq({.01, 2.2, 0});
		n.ta = {.4, .2, 1.};
		bases(*l, n, .002);
		run(*l, n, 40, 120, true, false, 777);
		const double e = err(*l, n, &dg);
		snprintf(b, sizeof b, "%s| ошибка %.1f мм %.3f°", sounds.c_str(), e, dg);
		ck("пережил сброс, без лишних слов", e < 6 && sounds == "start_head done ", b);
		delete l;
		std::remove(G);
	}
	{
		puts("== 8. хорошая калибровка есть, а человек с тем же трекером стоит на месте");
		sounds.clear();
		const char *G = "live_test6.txt";
		std::remove(G);
		Live *l = make(G);
		Sim m(41, r0, t0, 1.005, true);
		m.head_on = true;
		bases(*l, m, 0);
		run(*l, m, 0, 100, true, false, 777);
		const double e0 = err(*l, m, &dg);
		delete l;
		sounds.clear();
		l = make(G);
		Sim k(42, r0, t0, 1.005, false);
		k.head_on = true;
		bases(*l, k, .001);
		run(*l, k, 0, 120, true, false, 777);
		const double e = err(*l, k, &dg);
		snprintf(b, sizeof b, "было %.1f мм, стало %.1f мм", e0, e);
		ck("не испортил", sounds.empty() && e < e0 + 1.5, b);
		delete l;
		std::remove(G);
	}
	{
		puts("== 9. с трекером на голове подошёл вплотную к станции: там трекер врёт на 6 см");
		sounds.clear();
		const char *G = "live_test7.txt";
		std::remove(G);
		Live *l = make(G);
		Sim m(51, r0, t0, 1.005, true);
		m.head_on = true;
		m.lie = .06;
		bases(*l, m, 0);
		run(*l, m, 0, 100, true, false, 777);
		const double e0 = err(*l, m, &dg);
		m.trip = {1.75, .15, 1.5};
		m.amp = .25;
		run(*l, m, 100, 170, true, false, 777);
		m.trip = {};
		m.amp = .8;
		run(*l, m, 170, 230, true, false, 777);
		double g1;
		const double e = err(*l, m, &g1);
		snprintf(b, sizeof b, "было %.1f мм, стало %.1f мм, поворот %.3f°, масштаб %.4f", e0, e, g1, l->cur.s);
		ck("калибровку не испортил", e < e0 + 1.5 && e < 4 && std::fabs(l->cur.s - 1.005) < .0015, b);
		ck("лишних слов нет", sounds == "start_head done ", sounds.c_str());
		delete l;
		std::remove(G);
	}
	{
		puts("== 10. сначала калибровка на пятачке, потом прошёлся по всей комнате");
		sounds.clear();
		const char *G = "live_test8.txt";
		std::remove(G);
		Live *l = make(G);
		Sim m(61, r0, t0, 1.0085, true);
		m.head_on = true;
		m.amp = .45;
		bases(*l, m, 0);
		run(*l, m, 0, 90, true, false, 777);
		auto edge = [&] {
			Shift k;
			l->shift(k);
			double w = 0;
			for (V p : {V{2.2, 1, 1.9}, V{-2.2, 1, -1.9}, V{2.1, 1, -2.1}, V{-2.1, 1, 2}}) {
				w = std::max(w, len(go(k, rot(inv(m.ra), p - m.ta) * (1 / m.s)) - p) * 1000);
			}
			return w;
		};
		const double e0 = edge(), f0 = l->find(777)->edge;
		m.amp = 1.6;
		run(*l, m, 90, 190, true, false, 777);
		const double e = edge(), f1 = l->find(777)->edge;
		m.amp = .15;
		run(*l, m, 190, 420, true, false, 777);
		const double e2 = edge();
		snprintf(b, sizeof b,
				 "в углах было %.1f мм, после прогулки %.1f, потом 4 минуты сидел: %.1f (ждали до %.0f, стало до %.0f)",
				 e0, e, e2, f0, f1);
		ck("углы встали и больше не портятся", e < 5 && e2 < e + 1.5 && f1 < f0, b);
		delete l;
		std::remove(G);
	}
	std::remove(F);
	std::remove("live_test2.txt");
	std::remove("live_test3.txt");
	printf("ИТОГ: %s\n", bad ? "ЕСТЬ СБОИ" : "всё прошло");
	return bad;
}
