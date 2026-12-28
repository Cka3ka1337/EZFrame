// SPDX-License-Identifier: Unlicense
// Проверка формы без SteamVR: скрытое + видимое = весь кадр, треугольники одной закрутки, точка скрыта <=> вне круга;
// dll отдаёт свой интерфейс
#include <windows.h>
#include "mask.h"
#include <cstdio>

static bool in(const V2 *p, double u, double v)
{
	auto s = [&](const V2 &a, const V2 &b) { return (b.u - a.u) * (v - a.v) - (b.v - a.v) * (u - a.u); };
	const double x = s(p[0], p[1]), y = s(p[1], p[2]), z = s(p[2], p[0]);
	return (x > 0 && y > 0 && z > 0) || (x < 0 && y < 0 && z < 0);
}

int main()
{
	int bad = 0;
	const Fov F[] = {{},
					 {50, 53.3, 48, 52},
					 {45, 45, 45, 45},
					 {60, 55, 58, 60},
					 {53.3, 40, 53.3, 53.3},
					 {30, 60, 60, 30},
					 {51, 52.5, 51.9, 52.1}};
	for (const Fov &f : F) {
		double lo0, lo1;
		auto h = make_mask(52, f, 0), s = make_mask(52, f, 1), o = make_mask(52, f, 2);
		const double a = tri_area(h.data(), h.size(), &lo0), b = tri_area(s.data(), s.size(), &lo1);
		int over = 0, none = 0, wrong = 0;
		const double D = 3.14159265358979323846 / 180, R = std::tan(52 * D), L = std::tan(f.l * D),
					 r = std::tan(f.r * D), T = std::tan(f.t * D), B = std::tan(f.b * D);
		for (int i = 0; i < 199; i++) {
			for (int j = 0; j < 199; j++) {
				const double u = (i + .5137) / 199, v = (j + .3791) / 199.01;
				int nh = 0, ns = 0;
				for (size_t k = 0; k < h.size(); k += 3) {
					nh += in(&h[k], u, v);
				}
				for (size_t k = 0; k < s.size(); k += 3) {
					ns += in(&s[k], u, v);
				}
				over += nh + ns > 1;
				none += nh + ns == 0;
				const double q = std::hypot(-L + u * (L + r), T - v * (T + B)) / R;
				wrong += (q < .985 && nh) || (q > 1.005 && ns);
			}
		}
		const bool ok = std::fabs(a + b - 1) < 1e-5 && lo0 > 0 && lo1 > 0 && over == 0 && none == 0 && wrong == 0 &&
						h.size() <= 96 && s.size() <= 96 && o.size() <= 32;
		bad += !ok;
		printf("обзор %.0f/%.0f/%.0f/%.0f: скрыто %.2f %%, сумма %.6f, наложений %d, дыр %d, не там %d, закрутка %g %g "
			   "-> %s\n",
			   f.l, f.r, f.t, f.b, a * 100, a + b, over, none, wrong, lo0, lo1, ok ? "ок" : "ОШИБКА");
	}
	HMODULE d = LoadLibraryA(".\\picomask\\bin\\win64\\driver_picomask.dll");
	auto g = d ? (void *(*)(const char *, int *))GetProcAddress(d, "HmdDriverFactory") : nullptr;
	int e = 0;
	const bool ok = g && g("IServerTrackedDeviceProvider_004", &e) && !g("чужое", &e) && e;
	bad += !ok;
	printf("dll: %s\n", ok ? "ок" : "ОШИБКА");
	return bad;
}
