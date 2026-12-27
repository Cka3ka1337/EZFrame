// SPDX-License-Identifier: Unlicense
// sight_now лучи.bin эталон(sight.txt) нынешняя(align.txt) [выход align.txt] : по свежим лучам: насколько нынешнее
// совмещение мимо, и строка новой калибровки
#include "sight_live.h"
using namespace align;

// наклон известен (мир станций тот же): хватает двух станций
int main(int c, char **v)
{
	const bool lev = getenv("SIGHT_LEVEL") != nullptr;

	std::vector<Spot> st;
	std::vector<Ray> all;
	FILE *h = fopen(v[1], "rb");
	int n[2];
	fread(n, 4, 2, h);
	for (int i = 0; i < n[0]; i++) {
		char s[16];
		double d[7];
		fread(s, 1, 16, h);
		fread(d, 8, 7, h);
		st.push_back({s, {d[0], d[1], d[2]}, unit({d[3], d[4], d[5], d[6]})});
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
		all.push_back(r);
	}
	fclose(h);
	Look look;
	if (!look.load(v[2])) {
		puts("нет эталона");
		return 1;
	}
	st = Sight::steady(st, look);
	Live l;
	l.file = v[3];
	l.load();
	Shift T;
	for (auto &s : l.all) {
		if (s.room != 0 /* своя комната */) {
			T = s.m;
		}
	}
	Shift S = T;
	S.s = look.s;
	{
		V m = Sight::middle(all);
		const V src = rot(inv(T.r), m - T.t) * (1 / T.s);
		S.t = m - rot(S.r, src) * S.s;
	}
	std::vector<int> own;
	Seen b;
	bool found = false;
	for (double g : {3., 6., 12.}) {
		const int k = Sight::claim(all, st, look, S, g, own);
		const auto e = Watch::even(all, own);
		const Seen s = Sight::find(e, st, look, S, true, lev);
		printf("ворота %.0f°: точек %d, %s станций %d, взято %d, промах %.2f°, обещает ±%.1f мм\n", g, k,
			   s.ok ? "решено," : s.why.c_str(), s.stations, s.rays, s.miss, s.err);
		if (s.ok && (!found || s.rays > b.rays * 1.3)) {
			b = s, found = true;
		}
	}
	Shift f;
	double vote = 0;
	const bool sr = Sight::search(all, st, look, f, &vote);
	if (sr) {
		Sight::claim(all, st, look, f, 3, own);
		const Seen s = Sight::find(Watch::even(all, own), st, look, f, true, lev);
		printf("поиск с нуля: %s станций %d, взято %d, промах %.2f°, ±%.1f мм, соперник %.2f\n",
			   s.ok ? "решено," : s.why.c_str(), s.stations, s.rays, s.miss, s.err, vote);
		if (s.ok && (!found || s.rays >= b.rays)) {
			b = s, found = true;
		}
	} else {
		puts("поиск с нуля: не нашёл");
	}
	if (!found) {
		puts("НЕ РЕШЕНО");
		return 1;
	}
	const V m = Sight::middle(all);
	for (double y : {2.3, 1.7, .75}) {
		const V at{m.x, y, m.z}, src = rot(inv(T.r), at - T.t) * (1 / T.s), d = go(b.m, src) - at;
		printf("  %s: нынешнее мимо на %.0f мм (вправо %.0f, вверх %.0f, назад %.0f)\n",
			   y > 2   ? "голова"
			   : y > 1 ? "пояс  "
					   : "ступни",
			   len(d) * 1e3, d.x * 1e3, d.y * 1e3, d.z * 1e3);
	}
	const V w = logq(b.m.r * inv(T.r)) * Sight::DEG;
	printf("  поворот %.2f° (вокруг вертикали %.2f°)\n", len(w), w.y);
	if (c > 4) {
		for (auto &s : l.all) {
			if (s.room != 0 /* своя комната */) {
				s.m = b.m;
				s.pos = b.err;
				s.edge = std::max(9., 2.5 * b.err);
				s.ss = .002;
				s.span = 0;
				s.when = "2026-12-27_21:30к";
				for (auto &x : st) {
					for (auto &y : s.bases) {
						if (x.name == y.first) {
							y.second = x.p;
						}
					}
				}
			}
		}
		l.file = v[4];
		l.store();
		puts("записано");
	}
	return 0;
}
