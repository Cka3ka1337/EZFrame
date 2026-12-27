// SPDX-License-Identifier: Unlicense
// test_pico_night [папка калибровки] : комната-коробка с узором, снятая четырьмя камерами трекинга по их моделям,
// рисуется pico-night-view.h глазами цветной камеры и сверяется с прямым расчётом. Калибровка в тесте выдуманная, если
// папка не дана: четыре одинаковых «рыбьих глаза», расставленных как у шлема.
#include "pico-night-view.h"
#include <cstdio>
#include <string>

static double wave(double a, double b)
{
	return .5 + .22 * std::sin(a * 9) * std::cos(b * 7) + .14 * std::sin(a * 23 + 1) * std::sin(b * 19 + 2) +
		   .10 * std::sin(a * 41 + b * 37);
}

// мир: коробка 4 x 2.6 x 5 м вокруг головы; яркость 0..1 по точке стены
static double room(const double o[3], const double d[3])
{
	const double lo[3] = {-2, -1.5, -2.5}, hi[3] = {2, 1.1, 2.5};
	double t = 1e9;
	int w = 0;
	for (int a = 0; a < 3; a++) {
		if (std::fabs(d[a]) > 1e-9) {
			const double q = ((d[a] > 0 ? hi : lo)[a] - o[a]) / d[a];
			if (q < t) {
				t = q;
				w = a;
			}
		}
	}
	const double p[3] = {o[0] + d[0] * t, o[1] + d[1] * t, o[2] + d[2] * t};
	return std::clamp(wave(p[(w + 1) % 3], p[(w + 2) % 3]), 0., 1.);
}

static std::string text(const std::string &p)
{
	std::string s;
	if (FILE *f = fopen(p.c_str(), "re")) {
		char b[4096];
		size_t n;
		while ((n = fread(b, 1, sizeof b, f)) > 0) {
			s.append(b, n);
		}
		fclose(f);
	}
	return s;
}

static int bad;

static void check(bool ok, const char *w)
{
	printf("%s %s\n", ok ? "ок  " : "СБОЙ", w);
	bad += !ok;
}

int main(int argc, char **argv)
{
	pico4_tcam_omni eye[4];
	if (argc > 1) {
		for (int k = 0; k < 4; k++) {
			if (!pico4_tcam_parse_yaml(text(std::string(argv[1]) + "/cam" + std::to_string(k) + "/sensor.yaml").c_str(),
									   &eye[k])) {
				printf("нет калибровки\n");
				return 2;
			}
		}
	}
	// место в теле (вверх, влево, назад), наклон вверх и поворот влево, градусы
	else {
		const double at[4][3] = {{.030, .122, -.035},
								 {.030, -.018, -.035},
								 {-.022, -.003, -.035},
								 {-.022, .107, -.035}},
					 tilt[4] = {25, 25, -35, -35}, side[4] = {30, -30, -12, 12};
		for (int k = 0; k < 4; k++) {
			const double a = tilt[k] * M_PI / 180, b = side[k] * M_PI / 180,
						 z[3] = {std::sin(a), std::cos(a) * std::sin(b), -std::cos(a) * std::cos(b)},
						 x[3] = {0, -std::cos(b), -std::sin(b)};
			const double y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
			char s[900];
			snprintf(s, sizeof s,
					 "T_BS:\n  data: [ %.9f, %.9f, %.9f, %.9f,\n %.9f, %.9f, %.9f, %.9f,\n %.9f, %.9f, %.9f, %.9f,\n "
					 "0.0, 0.0, 0.0, 1.0]\nresolution: [640, 480]\ncamera_model: omni\nintrinsics: "
					 "[1.05,560.0,560.0,320.0,240.0]\ndistortion_model: radtan\ndistortion_coefficients: "
					 "[-0.05,0.01,0.0,0.0]",
					 x[0], y[0], z[0], at[k][0], x[1], y[1], z[1], at[k][1], x[2], y[2], z[2], at[k][2]);
			if (!pico4_tcam_parse_yaml(s, &eye[k])) {
				printf("выдуманная калибровка не разобрана\n");
				return 2;
			}
		}
	}
	const NightCamera cam{1164,
						  874,
						  439.7,
						  439.7,
						  581.0,
						  438.6,
						  {-.11556, .28835, -.24565, .06885},
						  {1, -.0021, -.0042, -.002, .002, .9998, -.0212, .0009, .0042, .0212, .9998, -.0544}};
	auto *v = new NightView(eye);
	v->look_from(cam);
	// снимок камеры k: каждому пикселю луч. Обратной модели нет: частая сетка лучей проецируется вперёд, соседние лучи
	// закрывают все пиксели
	auto shoot = [&](const Pose3 &head) {
		for (int k = 0; k < 4; k++) {
			std::vector<float> sum(640 * 480), num(640 * 480);
			const double *T = eye[k].T_BS;
			for (int i = 0; i < 1500; i++) {
				for (int j = 0; j < 1500; j++) {
					const double a = (i / 1500. - .5) * 2.9, b = (j / 1500. - .5) * 2.9, r = std::hypot(a, b);
					if (r > 1.45) {
						continue;
					}
					const double s = r > 1e-9 ? std::sin(r) / r : 1, p[3] = {a * s, b * s, std::cos(r)};
					double uv[2];
					if (!pico4_tcam_omni_project(&eye[k], p, uv)) {
						continue;
					}
					const int x = (int)std::lround(uv[0]), y = (int)std::lround(uv[1]);
					if (x < 0 || y < 0 || x > 639 || y > 479) {
						continue;
					}
					// тело → голова, обратное к NightDepth::project
					double B[3], O[3], D[3], h[3], g[3];
					for (int q = 0; q < 3; q++) {
						B[q] = T[q * 4] * p[0] + T[q * 4 + 1] * p[1] + T[q * 4 + 2] * p[2];
						O[q] = T[q * 4 + 3];
					}
					h[0] = -(O[1] - .052);
					h[1] = O[0] + .025;
					h[2] = O[2] - .04;
					g[0] = -B[1];
					g[1] = B[0];
					g[2] = B[2];
					for (int q = 0; q < 3; q++) {
						O[q] = head.m[q][0] * h[0] + head.m[q][1] * h[1] + head.m[q][2] * h[2] + head.m[q][3];
						D[q] = head.m[q][0] * g[0] + head.m[q][1] * g[1] + head.m[q][2] * g[2];
					}
					sum[y * 640 + x] += (float)room(O, D);
					num[y * 640 + x]++;
				}
			}
			for (int i = 0; i < 640 * 480; i++) {
				v->px[k][i] = (uint16_t)(16 + (num[i] > 0 ? 700 * sum[i] / num[i] : 0));
			}
		}
	};
	auto truth = [&](const Pose3 &head, std::vector<float> &o) {
		o.assign((size_t)cam.w * cam.h, -1);
		for (int y = 0; y < cam.h; y += 2) {
			for (int x = 0; x < cam.w; x += 2) {
				const double a = (x - cam.cx) / cam.fx, b = (y - cam.cy) / cam.fy, r = std::hypot(a, b);
				double lo = 0, hi = 1.75;
				for (int n = 0; n < 40; n++) {
					const double t = (lo + hi) / 2, q = t * t;
					(t * (1 + q * (cam.k[0] + q * (cam.k[1] + q * (cam.k[2] + q * cam.k[3])))) < r ? lo : hi) = t;
				}
				if (lo > 50 * M_PI / 180) {
					continue;
				}
				const double s = r > 1e-9 ? std::sin(lo) / r : 0, d[3] = {a * s, -b * s, -std::cos(lo)};
				double h[3], O[3], D[3];
				for (int q = 0; q < 3; q++) {
					h[q] = cam.to_head[q * 4] * d[0] + cam.to_head[q * 4 + 1] * d[1] + cam.to_head[q * 4 + 2] * d[2];
				}
				for (int q = 0; q < 3; q++) {
					O[q] = head.m[q][3];
					D[q] = 0;
					for (int c = 0; c < 3; c++) {
						O[q] += head.m[q][c] * cam.to_head[c * 4 + 3];
						D[q] += head.m[q][c] * h[c];
					}
				}
				o[(size_t)y * cam.w + x] = (float)room(O, D);
			}
		}
	};
	// сдвиг картинки против истины по кускам 96x96: лучший целый сдвиг, медиана и худшее из уверенных
	auto compare = [&](const std::vector<uint8_t> &got, const std::vector<float> &want, double &mid, double &worst,
					   double &cover) {
		std::vector<double> off;
		int cells = 0, black = 0, all = 0;
		for (size_t i = 0; i < want.size(); i++) {
			if (want[i] >= 0) {
				all++;
				black += got[i] == 0;
			}
		}
		cover = 1 - black / (double)all;
		for (int y = 60; y + 156 < cam.h; y += 96) {
			for (int x = 60; x + 156 < cam.w; x += 96) {
				bool full = true;
				for (int j = 0; j < 96; j += 2) {
					for (int i = 0; i < 96; i += 2) {
						full &= want[(size_t)(y + j) * cam.w + x + i] >= 0;
					}
				}
				if (!full) {
					continue;
				}
				cells++;
				double best = -2;
				int bx = 0, by = 0;
				for (int dy = -14; dy <= 14; dy++) {
					for (int dx = -14; dx <= 14; dx++) {
						double sa = 0, sb = 0, aa = 0, bb = 0, ab = 0;
						int n = 0;
						for (int j = 0; j < 96; j += 4) {
							for (int i = 0; i < 96; i += 4) {
								const double a = want[(size_t)(y + j) * cam.w + x + i],
											 b = std::pow(got[(size_t)(y + j + dy) * cam.w + x + i + dx] / 255.,
														  1 / .55);
								sa += a;
								sb += b;
								aa += a * a;
								bb += b * b;
								ab += a * b;
								n++;
							}
						}
						const double c =
							(ab - sa * sb / n) / std::sqrt(std::max(1e-12, (aa - sa * sa / n) * (bb - sb * sb / n)));
						if (c > best) {
							best = c;
							bx = dx;
							by = dy;
						}
					}
				}
				if (best > .6) {
					off.push_back(std::hypot(bx, by));
				}
			}
		}
		if (off.empty()) {
			mid = worst = 99;
			return;
		}
		std::sort(off.begin(), off.end());
		mid = off[off.size() / 2];
		worst = off[off.size() * 95 / 100];
		printf(
			"     кусков %d, узнано %zu, сдвиг: середина %.1f, 95 %% %.1f точек (1 точка = 0.13°); закрыто %.1f %%\n",
			cells, off.size(), mid, worst, 100 * cover);
	};
	const uint32_t lines[4] = {400, 400, 400, 400}, gain[4] = {32, 32, 32, 32};
	std::vector<uint8_t> out((size_t)cam.w * cam.h);
	std::vector<float> want;
	double mid, worst, cover;
	auto head = [](double yaw, double pitch, double x) {
		const double c = std::cos(yaw), s = std::sin(yaw), a = std::cos(pitch), b = std::sin(pitch);
		return Pose3{{{c, s * b, s * a, x}, {0, a, -b, 0}, {-s, c * b, c * a, 0}}};
	};
	auto settle = [&](uint64_t n) {
		for (int i = 0; i < 400 && v->zcount < n; i++) {
			timespec t{0, 5000000};
			nanosleep(&t, nullptr);
		}
	};
	const Pose3 h0 = head(.2, -.1, 0);
	shoot(h0);
	for (int i = 0; i < 6; i++) {
		v->frame(lines, gain, h0, out.data());
		settle(i + 1);
	}
	truth(h0, want);
	compare(out, want, mid, worst, cover);
	check(mid <= 2 && worst <= 5, "голова на месте: картинка там же, где у цветной камеры");
	check(cover > .985, "весь вид закрыт");
	const Pose3 h1 = head(.24, -.08, .02);
	shoot(h1);
	v->frame(lines, gain, h1, out.data());
	truth(h1, want);
	compare(out, want, mid, worst, cover);
	check(mid <= 2 && worst <= 5, "поворот 2,3° и шаг 2 см: глубина прошлого кадра довёрнута верно");
	int64_t t0 = NightView::now();
	for (int i = 0; i < 20; i++) {
		v->frame(lines, gain, h1, out.data());
	}
	printf("     кадр %.1f мс на этом компьютере\n", (NightView::now() - t0) / 2e7);
	delete v;
	printf("%s\n", bad ? "ИТОГ: СБОЙ" : "ИТОГ: всё прошло");
	return bad != 0;
}
