// SPDX-License-Identifier: Unlicense
// pico-sofa actions.json : мебель поверх любой VR-картинки на самом шлеме: тонкий янтарный контур с заливкой
// (выключается: ~/.config/pico4-sofa-fill) на полу всегда, край у границы зоны сливается с ней. Стенок нет по просьбе.
// До 8 предметов. КУРОК: кисть 10 см, как в родной настройке зоны (закрасить или обвести: внутри зальёт); БОКОВАЯ:
// ластик, коротко на предмете: убрать его целиком; A коротко: цвет предмета под лучом, с удержанием: взять всё и
// перенести с поворотом. Когда: шаг «Мебель» в окне настройки зоны SteamVR (src/webui/patch.py ставит
// pico4_sofa/marking и /clear) или файл $XDG_RUNTIME_DIR/pico-sofa.mark (кнопка панели; сам включает сквозной вид, B =
// отмена). Старая SteamVR без нашего шага: боковая кнопка во время настройки зоны обводит. Край почти вдоль границы
// зоны (до 12 см) ставится по ней (при показе; в файле обводка как есть). ~/.config/pico4-sofa-<комната> в сырых осях
// трекера, у каждой комнаты (Prop_CurrentUniverseId) свои; комната сразу после настройки зоны получает ту же мебель;
// незнакомая: подсказка, а в разметке прежняя расстановка перед тобой.
#include "pico4_overlay.hpp"
#include "pico-floor.h" // src/floor: уровень пола по лежащему контроллеру
#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <fstream>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
using namespace pico4_overlay;
static volatile sig_atomic_t stop;

static void on_stop(int)
{
	stop = 1;
}

static std::string rt(const char *n)
{
	const char *d = getenv("XDG_RUNTIME_DIR");
	return std::string(d ? d : "/run/user/1000") + "/" + n;
}

static void sw(const char *what, bool on)
{
	if (fork() == 0) {
		setsid();
		execl("/usr/bin/pico4-steamvr-switch", "pico4-steamvr-switch", what, on ? "on" : "off", (char *)nullptr);
		_exit(127);
	}
}

// сквозной вид SteamVR
static void see(bool on)
{
	sw("roomview", on);
}

static uint64_t room;

static std::string conf()
{
	const char *h = getenv("HOME");
	return std::string(h ? h : "/home/steamos") + "/.config/pico4-sofa-" + std::to_string(room);
}

struct P
{
	float x, z;
};

static float len(P a)
{
	return std::hypot(a.x, a.z);
}

static P sub(P a, P b)
{
	return {a.x - b.x, a.z - b.z};
}

constexpr size_t MOST = 40;

struct Sofa
{
	float floor = 0, h = .45f;
	int tint = 0;
	std::vector<P> p;

	bool ok() const { return p.size() >= 3 && p.size() <= MOST; }
};

static float area(const std::vector<P> &p)
{
	float a = 0;
	for (size_t i = 0; i < p.size(); i++) {
		const P &q = p[i], &r = p[(i + 1) % p.size()];
		a += q.x * r.z - r.x * q.z;
	}
	return a / 2;
}

static float seg(P q, P a, P b)
{
	const P d = sub(b, a), e = sub(q, a);
	const float l = d.x * d.x + d.z * d.z, t = l > 0 ? std::clamp((e.x * d.x + e.z * d.z) / l, 0.f, 1.f) : 0;
	return len({e.x - d.x * t, e.z - d.z * t});
}

static bool inside(P q, const std::vector<P> &p)
{
	bool in = false;
	for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
		if ((p[i].z > q.z) != (p[j].z > q.z) && q.x < (p[j].x - p[i].x) * (q.z - p[i].z) / (p[j].z - p[i].z) + p[i].x) {
			in = !in;
		}
	}
	return in;
}

static void thin(const std::vector<P> &v, size_t a, size_t b, float eps, std::vector<char> &keep)
{
	float m = 0;
	size_t k = a;
	for (size_t i = a + 1; i < b; i++) {
		const float d = seg(v[i], v[a], v[b]);
		if (d > m) {
			m = d;
			k = i;
		}
	}
	if (m > eps) {
		keep[k] = 1;
		thin(v, a, k, eps, keep);
		thin(v, k, b, eps, keep);
	}
}

// обводка от руки → аккуратная фигура: почти прямоугольник (доля rect) становится прямоугольником, иначе до most углов
static std::vector<P> tidy(std::vector<P> v, float least = .06f, float rect = .82f, float fine = .05f, size_t most = 12)
{
	if (v.size() < 8) {
		return {};
	}
	float best = 1e9, ang = 0, bx[4] = {};
	for (int i = 0; i < 180; i++) {
		const float t = i * M_PI / 360, c = std::cos(t), s = std::sin(t);
		float x0 = 1e9, x1 = -1e9, z0 = 1e9, z1 = -1e9;
		for (auto &q : v) {
			const float a = q.x * c + q.z * s, b = -q.x * s + q.z * c;
			x0 = std::min(x0, a);
			x1 = std::max(x1, a);
			z0 = std::min(z0, b);
			z1 = std::max(z1, b);
		}
		if ((x1 - x0) * (z1 - z0) < best) {
			best = (x1 - x0) * (z1 - z0);
			ang = t;
			bx[0] = x0;
			bx[1] = x1;
			bx[2] = z0;
			bx[3] = z1;
		}
	}
	const float full = std::fabs(area(v));
	if (full < least || full > 12) {
		return {};
	}
	if (full / best > rect) {
		const float c = std::cos(ang), s = std::sin(ang);
		auto at = [&](float a, float b) { return P{a * c - b * s, a * s + b * c}; };
		return {at(bx[0], bx[2]), at(bx[1], bx[2]), at(bx[1], bx[3]), at(bx[0], bx[3])};
	}
	size_t far = 0;
	for (size_t i = 1; i < v.size(); i++) {
		if (len(sub(v[i], v[0])) > len(sub(v[far], v[0]))) {
			far = i;
		}
	}
	v.push_back(v[0]);
	for (float eps = fine; eps < .4f; eps *= 1.3f) {
		std::vector<char> k(v.size(), 0);
		k[0] = k[far] = 1;
		thin(v, 0, far, eps, k);
		thin(v, far, v.size() - 1, eps, k);
		std::vector<P> r;
		for (size_t i = 0; i + 1 < v.size(); i++) {
			if (k[i]) {
				r.push_back(v[i]);
			}
		}
		if (r.size() >= 3 && r.size() <= most) {
			return r;
		}
	}
	return {};
}

// КИСТЬ как в родной настройке зоны (brush-radius .1): след закрашивает полосу; обвёл вокруг = залито внутри, край
// тогда ровно по лучу, а не по краю кисти
constexpr float BRUSH = .1f, CELL = .02f;
constexpr int KEY_A = 0x04;

struct Mask
{
	float x = 0, z = 0;
	int w = 0, h = 0;
	std::vector<uint8_t> m;
	bool ring = false;
	Mask() = default;

	Mask(const std::vector<P> &v, float pad)
	{
		float x1 = -1e9, z1 = -1e9;
		x = z = 1e9;
		for (auto &q : v) {
			x = std::min(x, q.x);
			z = std::min(z, q.z);
			x1 = std::max(x1, q.x);
			z1 = std::max(z1, q.z);
		}
		x -= pad;
		z -= pad;
		w = std::min(600, (int)((x1 + pad - x) / CELL) + 2);
		h = std::min(600, (int)((z1 + pad - z) / CELL) + 2);
		m.assign(w * h, 0);
	}

	P at(int i, int j) const { return {x + (i + .5f) * CELL, z + (j + .5f) * CELL}; }

	bool in(int i, int j) const { return i >= 0 && j >= 0 && i < w && j < h; }

	bool get(P q) const
	{
		const int i = std::floor((q.x - x) / CELL), j = std::floor((q.z - z) / CELL);
		return in(i, j) && m[j * w + i];
	}

	int count() const { return std::count(m.begin(), m.end(), 1); }
};

// всё, до чего не дойти снаружи, не переступая wall
static std::vector<uint8_t> closed(const std::vector<uint8_t> &wall, int w, int h)
{
	std::vector<uint8_t> out(w * h, 0);
	std::vector<int> st;
	auto go = [&](int i, int j) {
		if (i < 0 || j < 0 || i >= w || j >= h) {
			return;
		}
		const int k = j * w + i;
		if (!out[k] && !wall[k]) {
			out[k] = 1;
			st.push_back(k);
		}
	};
	for (int i = 0; i < w; i++) {
		go(i, 0);
		go(i, h - 1);
	}
	for (int j = 0; j < h; j++) {
		go(0, j);
		go(w - 1, j);
	}
	while (!st.empty()) {
		const int k = st.back(), i = k % w, j = k / w;
		st.pop_back();
		go(i - 1, j);
		go(i + 1, j);
		go(i, j - 1);
		go(i, j + 1);
	}
	for (auto &q : out) {
		q = !q;
	}
	return out;
}

static Mask stroke(const std::vector<P> &v)
{
	Mask k(v, BRUSH + 3 * CELL);
	std::vector<uint8_t> line(k.m.size(), 0);
	float run = 0;
	auto step = [&](P a, P b, bool paint) {
		const P d = sub(b, a);
		const int n = std::max(1, (int)std::ceil(len(d) / (CELL * .4f)));
		for (int t = 0; t <= n; t++) {
			const P q{a.x + d.x * t / n, a.z + d.z * t / n};
			const int i = std::floor((q.x - k.x) / CELL), j = std::floor((q.z - k.z) / CELL),
					  r = std::ceil(BRUSH / CELL);
			if (k.in(i, j)) {
				line[j * k.w + i] = 1;
			}
			if (paint && t % 2 == 0) {
				for (int y = j - r; y <= j + r; y++) {
					for (int x = i - r; x <= i + r; x++) {
						if (k.in(x, y) && len(sub(k.at(x, y), q)) <= BRUSH) {
							k.m[y * k.w + x] = 1;
						}
					}
				}
			}
		}
	};
	if (v.size() < 2) {
		if (!v.empty()) {
			step(v[0], v[0], true);
		}
		return k;
	}
	for (size_t i = 0; i + 1 < v.size(); i++) {
		run += len(sub(v[i + 1], v[i]));
		step(v[i], v[i + 1], true);
	}
	const float gap = len(sub(v.back(), v[0]));
	if (run > .8f && gap < std::max(.3f, .15f * run)) {
		step(v.back(), v[0], false);
	}
	std::vector<uint8_t> hole = closed(line, k.w, k.h);
	for (int j = 1; j + 1 < k.h; j++) {
		for (int i = 1; i + 1 < k.w; i++) {
			const int c = j * k.w + i;
			if (line[c]) {
				auto free = [&](int e) { return hole[e] && !line[e]; };
				hole[c] = free(c - 1) || free(c + 1) || free(c - k.w) || free(c + k.w) ? 1 : 2;
			}
		}
	}
	int all = 0, bare = 0, sum = 0;
	for (size_t i = 0; i < k.m.size(); i++) {
		const bool e = hole[i] == 1;
		all += e;
		bare += e && !k.m[i];
		sum += e || k.m[i];
	}
	k.ring = all * CELL * CELL > .05f && bare > .15f * all && all > .33f * sum;
	for (size_t i = 0; i < k.m.size(); i++) {
		k.m[i] = k.ring ? hole[i] == 1 : k.m[i] || hole[i] == 1;
	}
	return k;
}

// маска → контуры отдельных пятен, дырки залиты
static std::vector<std::vector<P>> outline(const Mask &k)
{
	std::vector<std::vector<P>> r;
	std::vector<int> id(k.m.size(), 0);
	int c = 0;
	for (size_t s = 0; s < k.m.size(); s++) {
		if (k.m[s] && !id[s]) {
			std::vector<int> st{(int)s};
			id[s] = ++c;
			std::vector<uint8_t> one(k.m.size(), 0);
			while (!st.empty()) {
				const int q = st.back(), i = q % k.w, j = q / k.w;
				st.pop_back();
				one[q] = 1;
				const int nb[4][2] = {{i - 1, j}, {i + 1, j}, {i, j - 1}, {i, j + 1}};
				for (auto &e : nb) {
					if (k.in(e[0], e[1])) {
						const int t = e[1] * k.w + e[0];
						if (k.m[t] && !id[t]) {
							id[t] = c;
							st.push_back(t);
						}
					}
				}
			}
			// по рёбрам клеток, закрашенное справа
			one = closed(one, k.w, k.h);
			auto on = [&](int i, int j) { return k.in(i, j) && one[j * k.w + i]; };
			int i0 = s % k.w, j0 = s / k.w, i = i0, j = j0, dx = 1, dz = 0;
			std::vector<P> v;
			do {
				v.push_back({k.x + i * CELL, k.z + j * CELL});
				i += dx;
				j += dz;
				auto right = [&](int a, int b) { return on(i + (a - b - 1) / 2, j + (a + b - 1) / 2); };
				auto left = [&](int a, int b) { return on(i + (a + b - 1) / 2, j + (b - a - 1) / 2); };
				if (!right(dx, dz)) {
					const int t = dx;
					dx = -dz;
					dz = t;
				} else if (left(dx, dz)) {
					const int t = dx;
					dx = dz;
					dz = -t;
				}
			} while ((i != i0 || j != j0) && v.size() < 20000);
			r.push_back(v);
		}
	}
	return r;
}

static std::vector<P> dense(const std::vector<P> &v)
{
	std::vector<P> r;
	for (size_t i = 0; i < v.size(); i++) {
		const P a = v[i], d = sub(v[(i + 1) % v.size()], a);
		const int n = std::max(1, (int)std::ceil(len(d) / .02f));
		for (int t = 0; t < n; t++) {
			r.push_back({a.x + d.x * t / n, a.z + d.z * t / n});
		}
	}
	return r;
}

// зубцы от мазков кисти → прямые стороны: углы по thin(eps), лишние углы (соседние стороны ложатся на одну прямую)
// убрать, сторона = прямая наименьших квадратов, угол = пересечение соседних сторон (не дальше 12 см от прежнего)
static std::vector<P> crisp(const std::vector<P> &v, float eps)
{
	std::vector<P> c = dense(v);
	const int N = (int)c.size();
	if (N < 16) {
		return v;
	}
	P m{0, 0};
	for (auto &q : c) {
		m.x += q.x / N;
		m.z += q.z / N;
	}
	auto far = [&](P from) {
		int f = 0;
		for (int i = 1; i < N; i++) {
			if (len(sub(c[i], from)) > len(sub(c[f], from))) {
				f = i;
			}
		}
		return f;
	};
	std::rotate(c.begin(), c.begin() + far(m), c.end());
	const int o = far(c[0]);
	std::vector<int> at;
	{
		std::vector<P> w = c;
		w.push_back(c[0]);
		std::vector<char> k(w.size(), 0);
		k[0] = k[o] = 1;
		thin(w, 0, o, eps, k);
		thin(w, o, N, eps, k);
		for (int i = 0; i < N; i++) {
			if (k[i]) {
				at.push_back(i);
			}
		}
	}
	if (at.size() < 3) {
		return v;
	}

	struct Side
	{
		P o, u;
		float off;
	};

	auto fit = [&](int a, int b) {
		const int n = (b - a + N) % N, cut = std::min(3, n / 4), z = n - cut;
		P g{0, 0};
		for (int j = cut; j <= z; j++) {
			const P &q = c[(a + j) % N];
			g.x += q.x / (z - cut + 1);
			g.z += q.z / (z - cut + 1);
		}
		double xx = 0, zz = 0, xz = 0;
		for (int j = cut; j <= z; j++) {
			const P e = sub(c[(a + j) % N], g);
			xx += e.x * e.x;
			zz += e.z * e.z;
			xz += e.x * e.z;
		}
		const double t = .5 * std::atan2(2 * xz, xx - zz);
		P u{(float)std::cos(t), (float)std::sin(t)};
		const P w = sub(c[b], c[a]);
		if (u.x * w.x + u.z * w.z < 0) {
			u = {-u.x, -u.z};
		}
		float off = 0;
		for (int j = cut; j <= z; j++) {
			const P e = sub(c[(a + j) % N], g);
			off = std::max(off, std::fabs(e.x * u.z - e.z * u.x));
		}
		return Side{g, u, off};
	};
	while (at.size() > 3) {
		const int n = (int)at.size();
		int best = -1;
		float low = eps * .75f;
		for (int i = 0; i < n; i++) {
			const float f = fit(at[(i + n - 1) % n], at[(i + 1) % n]).off;
			if (f < low) {
				low = f;
				best = i;
			}
		}
		if (best < 0) {
			break;
		}
		at.erase(at.begin() + best);
	}
	const int n = (int)at.size();
	std::vector<Side> s;
	for (int i = 0; i < n; i++) {
		s.push_back(fit(at[i], at[(i + 1) % n]));
	}
	std::vector<P> r;
	for (int i = 0; i < n; i++) {
		const Side &a = s[(i + n - 1) % n], &b = s[i];
		const P q = c[at[i]], d = sub(b.o, a.o);
		const float x = a.u.x * b.u.z - a.u.z * b.u.x;
		P y;
		if (std::fabs(x) > .3f) {
			const float t = (d.x * b.u.z - d.z * b.u.x) / x;
			y = {a.o.x + a.u.x * t, a.o.z + a.u.z * t};
		} else {
			auto on = [&](const Side &l) {
				const P e = sub(q, l.o);
				const float t = e.x * l.u.x + e.z * l.u.z;
				return P{l.o.x + l.u.x * t, l.o.z + l.u.z * t};
			};
			const P e = on(a), f = on(b);
			y = {(e.x + f.x) / 2, (e.z + f.z) / 2};
		}
		r.push_back(len(sub(y, q)) < .12f ? y : q);
	}
	const float was = std::fabs(area(v)), now = std::fabs(area(r));
	return r.size() <= MOST && now > .9f * was && now < 1.1f * was ? r : v;
}

// exact: правка готового предмета, без выравнивания в прямоугольник (оно возвращало стёртое)
static std::vector<P> neat(const std::vector<P> &v, bool ring, bool exact)
{
	std::vector<P> r = exact ? tidy(v, .02f, 2, .025f, MOST) : ring ? tidy(v) : tidy(v, .04f, .9f, .03f, 16);
	if (r.size() < 3 || (!exact && r.size() == 4)) {
		return r;
	}
	const std::vector<P> c = crisp(v, .05f);
	return c.size() <= MOST ? c : r;
}

// янтарный, фиолетовый, розовый, зелёный, синий; бирюзовый занят границей зоны, красный ластиком
constexpr int TINTS = 5;
static const double TINT[TINTS][3] = {{1, .68, .28}, {.60, .53, .94}, {.89, .30, .55}, {.20, .75, .25}, {.25, .58, 1}};
using Room = std::vector<Sofa>;

static bool load(Room &o, const std::string &path)
{
	std::ifstream f(path);
	std::string tag;
	size_t k = 1;
	o.clear();
	if (!(f >> tag) || (tag != "v2" && tag != "v3" && tag != "v4") || (tag != "v2" && !(f >> k)) || k > 8) {
		return false;
	}
	for (size_t a = 0; a < k; a++) {
		Sofa s;
		size_t n = 0;
		if (!(f >> s.floor >> s.h >> n) || n > MOST || (tag == "v4" && !(f >> s.tint))) {
			return false;
		}
		s.tint = std::clamp(s.tint, 0, TINTS - 1);
		for (size_t i = 0; i < n; i++) {
			P q;
			if (!(f >> q.x >> q.z)) {
				return false;
			}
			s.p.push_back(q);
		}
		if (s.ok()) {
			o.push_back(s);
		}
	}
	return !o.empty();
}

static bool write(const Room &o, const std::string &p)
{
	const std::string t = p + ".new";
	{
		std::ofstream f(t);
		f << "v4 " << o.size() << '\n';
		for (auto &s : o) {
			f << s.floor << ' ' << s.h << ' ' << s.p.size() << ' ' << s.tint << '\n';
			for (auto &q : s.p) {
				f << q.x << ' ' << q.z << '\n';
			}
		}
		if (!f.flush()) {
			return false;
		}
	}
	return rename(t.c_str(), p.c_str()) == 0;
}

// прежняя расстановка для незнакомой комнаты
static std::string last_file()
{
	const char *h = getenv("HOME");
	return std::string(h ? h : "/home/steamos") + "/.config/pico4-sofa-last";
}

static bool save(const Room &o)
{
	if (o.empty()) {
		unlink(conf().c_str());
		return true;
	}
	write(o, last_file());
	return write(o, conf());
}

// «0» = без заливки; пишут панель и окно настройки зоны
static std::string fill_file()
{
	const char *h = getenv("HOME");
	return std::string(h ? h : "/home/steamos") + "/.config/pico4-sofa-fill";
}

static bool fill_on()
{
	std::ifstream f(fill_file());
	int v = 1;
	f >> v;
	return !f || v != 0;
}

static void fill_set(bool on)
{
	std::ofstream(fill_file()) << (int)on << '\n';
}

// граница зоны как ломаная; сдвиг краёв дивана к ней (форма прямоугольника сохраняется: край двигается целиком вдоль
// своей нормали)
static float away(P q, const std::vector<P> &z)
{
	float d = 9;
	for (size_t i = 0; i < z.size(); i++) {
		d = std::min(d, seg(q, z[i], z[(i + 1) % z.size()]));
	}
	return d;
}

static P nearest(P q, const std::vector<P> &z)
{
	float m = 9;
	P r{};
	for (size_t i = 0; i < z.size(); i++) {
		const P a = z[i], d = sub(z[(i + 1) % z.size()], a), e = sub(q, a);
		const float l = d.x * d.x + d.z * d.z, t = l > 0 ? std::clamp((e.x * d.x + e.z * d.z) / l, 0.f, 1.f) : 0;
		const P c{a.x + d.x * t, a.z + d.z * t};
		if (len(sub(q, c)) < m) {
			m = len(sub(q, c));
			r = c;
		}
	}
	return r;
}

// граница идёт вдоль длинного края под углом до 8°: довернуть предмет вокруг середины края
static float align(std::vector<P> &p, const std::vector<P> &z)
{
	const size_t n = p.size();
	size_t e = n;
	float most = .6f;
	for (size_t i = 0; i < n; i++) {
		const P a = p[i], d = sub(p[(i + 1) % n], a);
		if (len(d) < most) {
			continue;
		}
		int near = 0;
		for (int j = 0; j < 16; j++) {
			const float f = (j + .5f) / 16;
			near += away({a.x + d.x * f, a.z + d.z * f}, z) < .15f;
		}
		if (near >= 12) {
			most = len(d);
			e = i;
		}
	}
	if (e == n) {
		return 0;
	}
	const P a = p[e], d = sub(p[(e + 1) % n], a);
	const float l = len(d);
	const P u{d.x / l, d.z / l}, o{-u.z, u.x};
	float sx = 0, sy = 0, sxx = 0, sxy = 0;
	int k = 0;
	for (int j = 0; j < 24; j++) {
		const float f = (j + .5f) / 24;
		const P q{a.x + d.x * f, a.z + d.z * f}, c = nearest(q, z);
		if (len(sub(c, q)) > .15f) {
			continue;
		}
		const P w = sub(c, a);
		const float x = w.x * u.x + w.z * u.z, y = w.x * o.x + w.z * o.z;
		sx += x;
		sy += y;
		sxx += x * x;
		sxy += x * y;
		k++;
	}
	if (k < 16 || k * sxx - sx * sx < 1e-4f) {
		return 0;
	}
	const float t = std::atan((k * sxy - sx * sy) / (k * sxx - sx * sx));
	if (std::fabs(t) > .14f || std::fabs(t) < .004f) {
		return 0;
	}
	const P m{a.x + d.x / 2, a.z + d.z / 2};
	const float c = std::cos(t), g = std::sin(t);
	for (auto &q : p) {
		const P w = sub(q, m);
		q = {m.x + w.x * c - w.z * g, m.z + w.x * g + w.z * c};
	}
	return t * 57.3f;
}

static std::vector<P> snap(std::vector<P> p, const std::vector<P> &z, int *moved, float *turned)
{
	*moved = 0;
	*turned = 0;
	if (z.size() < 3) {
		return p;
	}
	*turned = align(p, z);
	const size_t n = p.size();
	const float turn = area(p) > 0 ? 1 : -1;
	for (size_t i = 0; i < n; i++) {
		const P a = p[i], b = p[(i + 1) % n], d = sub(b, a);
		const float l = len(d);
		if (l < .4f) {
			continue;
		}
		const P o{d.z / l * turn, -d.x / l * turn}; /* наружу */
		// граница не вдоль этого края
		float best = 0, score = 1e9;
		for (float t = -.12f; t <= .1201f; t += .01f) {
			float e = 0;
			const int k = 12;
			for (int j = 0; j < k; j++) {
				const float f = (j + .5f) / k;
				e += std::min(away({a.x + d.x * f + o.x * t, a.z + d.z * f + o.z * t}, z), .12f);
			}
			e = e / k + std::fabs(t) * .05f;
			if (e < score) {
				score = e;
				best = t;
			}
		}
		if (score > .045f || std::fabs(best) < .005f) {
			continue;
		}
		const P u{d.x / l, d.z / l};
		auto slide = [&](size_t v, size_t w) {
			P s = sub(p[w], p[v]);
			const float m = len(s);
			if (m < .01f) {
				return;
			}
			s = {s.x / m, s.z / m};
			const float c = s.x * o.x + s.z * o.z;
			if (std::fabs(c) < .3f) {
				p[v] = {p[v].x + o.x * best, p[v].z + o.z * best};
				return;
			}
			p[v] = {p[v].x + s.x * best / c, p[v].z + s.z * best / c};
		};
		(void)u;
		slide(i, (i + n - 1) % n);
		slide((i + 1) % n, (i + 2) % n);
		(*moved)++;
	}
	return p;
}

static float shared(const std::vector<P> &p, const std::vector<P> &z)
{
	if (z.size() < 3) {
		return 0;
	}
	float x0 = 1e9, x1 = -1e9, z0 = 1e9, z1 = -1e9;
	for (auto &q : p) {
		x0 = std::min(x0, q.x);
		x1 = std::max(x1, q.x);
		z0 = std::min(z0, q.z);
		z1 = std::max(z1, q.z);
	}
	int a = 0, b = 0;
	for (float x = x0; x < x1; x += .02f) {
		for (float y = z0; y < z1; y += .02f) {
			if (inside({x, y}, p)) {
				a++;
				b += inside({x, y}, z);
			}
		}
	}
	return a ? (float)b / a : 0;
}

// мазок по набору предметов: прибавить (задетое кистью сливается; обвёл заново поверх = заменить) или стереть; false:
// ничего не изменилось
static bool dab(Room &items, const std::vector<std::vector<P>> &shape, const std::vector<P> &path, bool wipe, float fl,
				size_t limit)
{
	float run = 0;
	for (size_t i = 0; i + 1 < path.size(); i++) {
		run += len(sub(path[i + 1], path[i]));
	}
	if (run < (wipe ? .02f : .15f)) {
		return false;
	}
	const Mask k = stroke(path);
	const int mine = k.count();
	if (!mine) {
		return false;
	}
	auto cells = [&](const std::vector<P> &p) {
		Mask t(p, 2 * CELL);
		for (int j = 0; j < t.h; j++) {
			for (int i = 0; i < t.w; i++) {
				t.m[j * t.w + i] = inside(t.at(i, j), p);
			}
		}
		return t;
	};
	Room keep, add;
	std::vector<P> far{k.at(0, 0), k.at(k.w - 1, k.h - 1)};
	std::vector<Mask> glue{k};
	bool changed = false;
	int tint = -1;
	auto put = [&](const Mask &m, float h, bool ring, int c, bool exact) {
		for (auto &v : outline(m)) {
			Sofa s;
			s.floor = fl;
			s.h = h;
			s.tint = std::max(0, c);
			s.p = neat(v, ring, exact);
			if (s.ok()) {
				add.push_back(s);
			}
		}
	};
	for (size_t n = 0; n < items.size(); n++) {
		const auto &p = n < shape.size() ? shape[n] : items[n].p;
		Mask t = cells(p);
		const int all = t.count();
		int both = 0;
		for (int j = 0; j < t.h; j++) {
			for (int i = 0; i < t.w; i++) {
				uint8_t &c = t.m[j * t.w + i];
				if (c && k.get(t.at(i, j))) {
					both++;
					if (wipe) {
						c = 0;
					}
				}
			}
		}
		if (wipe) {
			if (both < 3) {
				keep.push_back(items[n]);
			} else {
				changed = true;
				put(t, items[n].h, false, items[n].tint, true);
			}
			continue;
		}
		if (k.ring && both > .6f * all) {
			if (tint < 0) {
				tint = items[n].tint;
			}
			continue;
		}
		if (k.ring ? both > .25f * std::min(all, mine) : both > .03f * mine) {
			if (tint < 0) {
				tint = items[n].tint;
			}
			glue.push_back(t);
			far.push_back(t.at(0, 0));
			far.push_back(t.at(t.w - 1, t.h - 1));
		} else {
			keep.push_back(items[n]);
		}
	}
	if (!wipe) {
		if (glue.size() == 1) {
			put(k, .45f, k.ring, tint, false);
		} else {
			Mask u(far, 2 * CELL);
			for (int j = 0; j < u.h; j++) {
				for (int i = 0; i < u.w; i++) {
					for (auto &g : glue) {
						if (g.get(u.at(i, j))) {
							u.m[j * u.w + i] = 1;
						}
					}
				}
			}
			put(u, .45f, false, tint, true);
		}
		changed = !add.empty();
	}
	if (!changed || keep.size() + add.size() > limit) {
		return false;
	}
	keep.insert(keep.end(), add.begin(), add.end());
	items = keep;
	return true;
}

// СТЫК С ЗОНОЙ: край у границы (заход или щель до WELD) идёт ровно по ней, общий кусок рисует сама SteamVR, дальше цвет
// плавно переходит в янтарный
constexpr float WELD = .18f;

struct Line
{
	std::vector<P> p;
	std::vector<char> joint;
	float common = 0;
};

static std::vector<P> slim(const std::vector<P> &v, float eps)
{
	if (v.size() < 4) {
		return v;
	}
	size_t far = 0;
	for (size_t i = 1; i < v.size(); i++) {
		if (len(sub(v[i], v[0])) > len(sub(v[far], v[0]))) {
			far = i;
		}
	}
	std::vector<P> w = v, r;
	w.push_back(v[0]);
	std::vector<char> k(w.size(), 0);
	k[0] = k[far] = 1;
	thin(w, 0, far, eps, k);
	thin(w, far, w.size() - 1, eps, k);
	for (size_t i = 0; i + 1 < w.size(); i++) {
		if (k[i]) {
			r.push_back(w[i]);
		}
	}
	return r;
}

// зазубрина: контур на миг отошёл от границы и вернулся рядом (короче 45 см, вернулся ближе 25 см) → этот кусок
// выбросить, там линия самой зоны
static void unbarb(Line &l)
{
	const size_t n = l.p.size();
	size_t f = 0;
	while (f < n && !(l.joint[f] && !l.joint[(f + 1) % n])) {
		f++;
	}
	if (f == n) {
		return;
	}
	Line r;
	std::vector<P> off;
	float run = 0;
	P last = l.p[f];
	r.p.push_back(last);
	r.joint.push_back(1);
	for (size_t i = 1; i <= n; i++) {
		const size_t k = (f + i) % n;
		run += len(sub(l.p[k], l.p[(k + n - 1) % n]));
		if (!l.joint[k]) {
			off.push_back(l.p[k]);
			continue;
		}
		if (!off.empty() && !(run < .45f && len(sub(l.p[k], last)) < .25f)) {
			for (auto &q : off) {
				r.p.push_back(q);
				r.joint.push_back(0);
			}
		}
		off.clear();
		run = 0;
		last = l.p[k];
		if (i < n) {
			r.p.push_back(last);
			r.joint.push_back(1);
		}
	}
	l = r;
}

// конец свободного края у стыка без надлома: сторона предмета идёт прямо до пересечения с границей зоны (раньше
// последние 2,5 см прижимались к ближайшей точке границы)
static void meet(Line &l, const std::vector<P> &p, const std::vector<P> &z)
{
	const size_t n = l.p.size();
	for (int way = 0; way < 2; way++) {
		for (size_t i = 0; i < n; i++) {
			if (!l.joint[i] || l.joint[(i + 1) % n]) {
				continue;
			}
			const P J = l.p[i];
			float all = 0;
			size_t run = 0;
			while (run < n && !l.joint[(i + 1 + run) % n]) {
				all += len(sub(l.p[(i + 1 + run) % n], l.p[(i + run) % n]));
				run++;
			}
			const float want = std::min(.12f, all / 2);
			float s = 0;
			size_t m = 0;
			while (m < run && s < want) {
				s += len(sub(l.p[(i + 1 + m) % n], l.p[(i + m) % n]));
				m++;
			}
			if (!m) {
				continue;
			}
			const P q = l.p[(i + m) % n]; /* точка на стороне предмета, 12 см от стыка */
			float near = .03f;
			P d{0, 0};
			for (size_t e = 0; e < p.size(); e++) {
				const P a = p[e], b = p[(e + 1) % p.size()];
				const float g = seg(q, a, b), w = len(sub(b, a));
				if (g < near && w > .05f) {
					near = g;
					d = {(b.x - a.x) / w, (b.z - a.z) / w};
				}
			}
			const P back = sub(J, q);
			if (d.x == 0 && d.z == 0) {
				continue;
			}
			if (d.x * back.x + d.z * back.z < 0) {
				d = {-d.x, -d.z};
			}
			float t = 1e9;
			for (size_t e = 0; e < z.size(); e++) {
				const P a = z[e], c = sub(z[(e + 1) % z.size()], a), o = sub(a, q);
				const float x = d.x * c.z - d.z * c.x;
				if (std::fabs(x) < 1e-6f) {
					continue;
				}
				const float u = (o.x * c.z - o.z * c.x) / x, v = (o.x * d.z - o.z * d.x) / x;
				if (v >= 0 && v <= 1 && u > .01f && u < t) {
					t = u;
				}
			}
			const P X{q.x + d.x * t, q.z + d.z * t};
			if (t > .4f || len(sub(X, J)) > .2f) {
				continue;
			}
			l.p[i] = X;
			for (size_t k = 1; k < m; k++) {
				l.p[(i + k) % n] = {X.x + (q.x - X.x) * k / m, X.z + (q.z - X.z) * k / m};
			}
		}
		std::reverse(l.p.begin(), l.p.end());
		std::reverse(l.joint.begin(), l.joint.end());
	}
}

static Line weld(const std::vector<P> &p, const std::vector<P> &z)
{
	Line plain;
	plain.p = dense(p);
	plain.joint.assign(plain.p.size(), 0);
	if (z.size() < 3 || p.size() < 3 || shared(p, z) > .5f) {
		return plain; /* предмет внутри зоны: не трогаем */
	}
	Mask t(p, WELD + 2 * CELL);
	std::vector<uint8_t> over(t.m.size(), 0);
	for (int j = 0; j < t.h; j++) {
		for (int i = 0; i < t.w; i++) {
			const P c = t.at(i, j);
			const int k = j * t.w + i;
			const bool a = inside(c, p), b = inside(c, z);
			if (a) {
				t.m[k] = 1;
				over[k] = b;
				continue;
			}
			if (b) {
				continue;
			}
			const P foot = nearest(c, p);
			bool tip = false;
			for (auto &e : p) {
				tip |= len(sub(foot, e)) < .002f;
			}
			if (tip) {
				continue; /* за углом предмета щели нет: иначе у стыка вырастали «ушки» */
			}
			const P u = sub(nearest(c, z), c), w = sub(foot, c);
			const float lu = len(u), lw = len(w);
			if (lu + lw < WELD && u.x * w.x + u.z * w.z < -.5f * lu * lw) {
				t.m[k] = 1;
			}
		}
	}
	std::vector<uint8_t> seen(t.m.size(), 0);
	for (size_t s = 0; s < over.size(); s++) {
		if (over[s] && !seen[s]) {
			std::vector<int> all{(int)s};
			seen[s] = 1;
			float deep = 0;
			for (size_t n = 0; n < all.size(); n++) {
				const int q = all[n], i = q % t.w, j = q / t.w;
				deep = std::max(deep, away(t.at(i, j), z));
				const int nb[4][2] = {{i - 1, j}, {i + 1, j}, {i, j - 1}, {i, j + 1}};
				for (auto &e : nb) {
					if (t.in(e[0], e[1])) {
						const int k = e[1] * t.w + e[0];
						if (over[k] && !seen[k]) {
							seen[k] = 1;
							all.push_back(k);
						}
					}
				}
			}
			if (deep <= WELD) {
				for (int q : all) {
					t.m[q] = 0;
				}
			}
		} /* глубже: предмет правда в зоне, это видно красным */
	}
	auto loops = outline(t);
	if (loops.empty()) {
		return plain;
	}
	auto &v = *std::max_element(loops.begin(), loops.end(),
								[](auto &a, auto &b) { return std::fabs(area(a)) < std::fabs(area(b)); });
	for (auto &q : v) {
		if (away(q, z) < .025f) {
			q = nearest(q, z);
		} else if (away(q, p) < .03f) {
			q = nearest(q, p);
		}
	}
	Line r;
	r.p = dense(slim(v, .008f));
	for (auto &q : r.p) {
		r.joint.push_back(away(q, z) < .009f);
	}
	unbarb(r);
	const size_t n = r.p.size();
	for (size_t i = 0; i < n; i++) {
		if (!r.joint[i] && r.joint[(i + n - 1) % n] && r.joint[(i + 1) % n]) {
			r.joint[i] = 1;
		}
	}
	for (size_t i = 0; i < n; i++) {
		if (r.joint[i] && r.joint[(i + 1) % n]) {
			r.common += len(sub(r.p[(i + 1) % n], r.p[i]));
		}
	}
	if (r.common < .25f) {
		return plain;
	}
	meet(r, p, z);
	return r;
}

static double R = 1, G = .68, B = .28; // янтарный: своё, не граница комнаты
// цвет линии зоны SteamVR (collisionBounds): к нему переходит край у стыка
static double ZONE[3] = {.20, .62, .61};

struct Box
{
	float x0, z0, x1, z1;
};

static Box box(const std::vector<P> &p)
{
	Box b{1e9, 1e9, -1e9, -1e9};
	for (auto &q : p) {
		b.x0 = std::min(b.x0, q.x);
		b.z0 = std::min(b.z0, q.z);
		b.x1 = std::max(b.x1, q.x);
		b.z1 = std::max(b.z1, q.z);
	}
	const float m = .03f;
	return {b.x0 - m, b.z0 - m, b.x1 + m, b.z1 + m};
}

static cairo_surface_t *blank(int w, int h, cairo_t **c)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	*c = cairo_create(s);
	cairo_set_source_rgba(*c, R, G, B, 1);
	cairo_set_line_join(*c, CAIRO_LINE_JOIN_ROUND);
	return s;
}

static cairo_surface_t *floor_art(const Line &l, Box b, int w, int h, bool fill, const std::vector<P> &zone,
								  int tint = 0)
{
	const double R = TINT[tint][0], G = TINT[tint][1], B = TINT[tint][2];
	cairo_t *c;
	cairo_surface_t *s = blank(w, h, &c);
	const double k = w / (b.x1 - b.x0);
	const size_t n = l.p.size();
	auto path = [&](const std::vector<P> &q) {
		for (size_t i = 0; i < q.size(); i++) {
			(i ? cairo_line_to : cairo_move_to)(c, (q[i].x - b.x0) * k, (q[i].z - b.z0) * k);
		}
		cairo_close_path(c);
	};
	if (fill) {
		path(l.p);
		cairo_set_source_rgba(c, R, G, B, .2);
		cairo_fill(c);
		if (zone.size() >= 3 && shared(l.p, zone) < .5f) {
			cairo_save(c);
			path(zone);
			cairo_clip(c);
			path(l.p);
			cairo_set_source_rgba(c, 1, .30, .18, .22);
			cairo_fill(c);
			cairo_restore(c); /* глубоко в игровой зоне: краснее */
		}
	}
	std::vector<float> d(n, l.common > 0 ? 9.f : 1e3f);
	for (size_t i = 0; i < n; i++) {
		if (l.joint[i]) {
			d[i] = 0;
		}
	}
	for (size_t i = 0; i < 2 * n; i++) {
		const size_t e = i % n, o = (e + 1) % n;
		d[o] = std::min(d[o], d[e] + len(sub(l.p[o], l.p[e])));
	}
	for (size_t i = 2 * n; i-- > 0;) {
		const size_t e = i % n, o = (e + 1) % n;
		d[e] = std::min(d[e], d[o] + len(sub(l.p[o], l.p[e])));
	}
	// одним штрихом, пока цвет один: иначе точками
	auto tone = [&](size_t i) {
		const size_t o = (i + 1) % n;
		if (l.joint[i] && l.joint[o]) {
			return -1;
		}
		const double m = std::clamp((d[i] + d[o]) / 2 / .3f, 0.f, 1.f);
		return (int)std::lround(m * m * (3 - 2 * m) * 16);
	};
	cairo_set_line_width(c, std::max(1.6, .0028 * k));
	size_t from = 0;
	while (from < n && tone(from) == tone((from + n - 1) % n)) {
		from++;
	}
	const bool whole = from == n;
	if (whole) {
		from = 0;
	}
	for (size_t i = 0; i < n;) {
		const int m = tone((from + i) % n);
		size_t e = i;
		if (m >= 0) {
			const P &q = l.p[(from + i) % n];
			cairo_move_to(c, (q.x - b.x0) * k, (q.z - b.z0) * k);
		}
		while (e < n && tone((from + e) % n) == m) {
			e++;
			const P &q = l.p[(from + e) % n];
			if (m >= 0) {
				cairo_line_to(c, (q.x - b.x0) * k, (q.z - b.z0) * k);
			}
		}
		if (m >= 0) {
			if (whole) {
				cairo_close_path(c);
			}
			const double f = m / 16.;
			cairo_set_source_rgb(c, ZONE[0] + (R - ZONE[0]) * f, ZONE[1] + (G - ZONE[1]) * f,
								 ZONE[2] + (B - ZONE[2]) * f);
			cairo_stroke(c);
		}
		i = e;
	}
	cairo_destroy(c);
	cairo_surface_flush(s);
	return s;
}

static Box square(const std::vector<P> &v)
{
	Box b = box(v);
	const float w = std::max({b.x1 - b.x0, b.z1 - b.z0, .5f});
	b.x1 = b.x0 + w;
	b.z1 = b.z0 + w;
	return b;
}

static cairo_surface_t *live_art(const std::vector<std::vector<P>> &loops, Box b, bool wipe, int tint)
{
	const double R = wipe ? 1 : TINT[tint][0], G = TINT[tint][1], B = TINT[tint][2];
	cairo_t *c;
	cairo_surface_t *s = blank(1024, 1024, &c);
	const double k = 1024 / (b.x1 - b.x0);
	for (auto &l : loops) {
		const size_t n = l.size();
		for (size_t i = 0; i < n; i++) {
			P q{};
			for (int j = -3; j <= 3; j++) {
				const P &e = l[(i + n + j) % n];
				q.x += e.x / 7;
				q.z += e.z / 7;
			}
			(i ? cairo_line_to : cairo_move_to)(c, (q.x - b.x0) * k, (q.z - b.z0) * k);
		}
		cairo_close_path(c);
	}
	const double g = wipe ? .32 : G, e = wipe ? .26 : B;
	cairo_set_source_rgba(c, R, g, e, .2);
	cairo_fill_preserve(c);
	cairo_set_source_rgba(c, R, g, e, 1);
	cairo_set_line_width(c, std::max(2., .005 * k));
	cairo_stroke(c);
	cairo_destroy(c);
	cairo_surface_flush(s);
	return s;
}

static cairo_surface_t *hint_art(const std::string &a, const std::string &b)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1024, 192);
	cairo_t *c = cairo_create(s);
	cairo_set_source_rgba(c, .06, .07, .09, .88);
	rounded(c, 4, 4, 1016, 184, 32);
	cairo_fill(c);
	cairo_set_source_rgb(c, R, G, B);
	text_centered(c, a.c_str(), 512, 78, 48, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_source_rgb(c, .92, .93, .95);
	text_centered(c, b.c_str(), 512, 142, 36, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_destroy(c);
	cairo_surface_flush(s);
	return s;
}

// круг кисти
static cairo_surface_t *dot_art(bool wipe)
{
	cairo_t *c;
	cairo_surface_t *s = blank(256, 256, &c);
	if (wipe) {
		cairo_set_source_rgba(c, 1, .32, .26, 1);
	}
	cairo_arc(c, 128, 128, 124, 0, 2 * M_PI);
	cairo_set_line_width(c, 3.5);
	cairo_stroke(c);
	cairo_set_source_rgb(c, 1, 1, 1);
	cairo_arc(c, 128, 128, 7, 0, 2 * M_PI);
	cairo_fill(c);
	cairo_destroy(c);
	cairo_surface_flush(s);
	return s;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		return 2;
	}
	signal(SIGTERM, on_stop);
	signal(SIGINT, on_stop);
	signal(SIGCHLD, SIG_IGN);
	Vr v;
	if (int r = vr_open("pico-sofa", v, &stop, vr::VRApplication_Overlay)) {
		return r == 2 ? 0 : 1;
	}
	vr::EVRInitError ie;
	auto *in = static_cast<vr::IVRInput *>(v.get_interface(vr::IVRInput_Version, &ie));
	if (!in) {
		return 1;
	}
	vr::VRActionSetHandle_t set = 0;
	vr::VRActionHandle_t grip = 0, trig = 0, back = 0, buzz = 0, tip = 0;
	const int e1 = in->SetActionManifestPath(argv[1]);
	in->GetActionSetHandle("/actions/sofa", &set);
	in->GetActionHandle("/actions/sofa/in/grip", &grip);
	in->GetActionHandle("/actions/sofa/in/trigger", &trig);
	in->GetActionHandle("/actions/sofa/in/cancel", &back);
	in->GetActionHandle("/actions/sofa/in/tip", &tip);
	in->GetActionHandle("/actions/sofa/out/buzz", &buzz);
	// окно настройки зоны с нашим шагом
	auto *cfg = static_cast<vr::IVRSettings *>(v.get_interface(vr::IVRSettings_Version, &ie));
	auto flag = [&](const char *k) {
		vr::EVRSettingsError e = vr::VRSettingsError_None;
		const bool b = cfg && cfg->GetBool("pico4_sofa", k, &e);
		return e == vr::VRSettingsError_None && b;
	};
	auto put = [&](const char *k) {
		vr::EVRSettingsError e;
		if (cfg) {
			cfg->SetBool("pico4_sofa", k, false, &e);
		}
	};
	put("marking");
	put("clear");
	put("fill");
	const bool page = access("/run/pico4-webui/ok", F_OK) == 0;
	Gpu g;
	if (!gpu_create(g, v.compositor, "pico-sofa")) {
		fprintf(stderr, "pico-sofa: нет Vulkan\n");
		return 1;
	}
	constexpr int ITEMS = 8;

	enum { FLOOR = 0, DRAW = ITEMS, HINT, DOT, N };

	vr::VROverlayHandle_t o[N];
	Texture tx[N]{};
	bool on[N] = {};
	float al[N];
	std::fill(al, al + N, -1.f);
	for (int i = 0; i < N; i++) {
		if (v.overlay->CreateOverlay(("dualboot.sofa." + std::to_string(i)).c_str(), "Furniture", &o[i]) !=
			vr::VROverlayError_None) {
			return 1;
		}
		v.overlay->SetOverlaySortOrder(o[i], i >= HINT ? 150 : 0);
		v.overlay->SetOverlayFlag(o[i], vr::VROverlayFlags_IsPremultiplied,
								  true); /* cairo отдаёт цвет, уже умноженный на прозрачность: без флага умножалось
											дважды, заливка почти пропадала */
	}
	auto alpha = [&](int i, float a) {
		a = std::clamp(a, 0.f, 1.f);
		if (a < .02f) {
			if (on[i]) {
				v.overlay->HideOverlay(o[i]);
				on[i] = false;
			}
			return;
		}
		if (std::fabs(a - al[i]) > .01f) {
			v.overlay->SetOverlayAlpha(o[i], a);
			al[i] = a;
		}
		if (!on[i]) {
			v.overlay->ShowOverlay(o[i]);
			on[i] = true;
		}
	};
	const auto raw = vr::TrackingUniverseRawAndUncalibrated;
	Room items;
	std::vector<std::vector<P>> shape;
	std::vector<P> zone;
	auto art = [&](int i, cairo_surface_t *s) {
		const bool r = texture_show(g, tx[i], s, v.overlay, o[i]);
		cairo_surface_destroy(s);
		return r;
	};
	// верх картинки = −z
	auto lay = [&](int i, Box b, float y) {
		vr::HmdMatrix34_t m = {{{1, 0, 0, (b.x0 + b.x1) / 2}, {0, 0, 1, y}, {0, -1, 0, (b.z0 + b.z1) / 2}}};
		v.overlay->SetOverlayWidthInMeters(o[i], b.x1 - b.x0);
		v.overlay->SetOverlayTransformAbsolute(o[i], raw, &m);
	};
	// граница зоны SteamVR: стенки в осях «стоя» → ломаная на полу в сырых осях
	auto *setup_api = static_cast<vr::IVRChaperoneSetup *>(v.get_interface(vr::IVRChaperoneSetup_Version, &ie));
	auto bounds = [&] {
		std::vector<P> z;
		uint32_t n = 0;
		if (!setup_api) {
			return z;
		}
		setup_api->GetLiveCollisionBoundsInfo(nullptr, &n);
		if (n < 3 || n > 4000) {
			return z;
		}
		std::vector<vr::HmdQuad_t> q(n);
		if (!setup_api->GetLiveCollisionBoundsInfo(q.data(), &n)) {
			return z;
		}
		const auto t = v.system->GetRawZeroPoseToStandingAbsoluteTrackingPose();
		for (uint32_t i = 0; i < n; i++) {
			const float x = q[i].vCorners[0].v[0] - t.m[0][3], y = q[i].vCorners[0].v[1] - t.m[1][3],
						w = q[i].vCorners[0].v[2] - t.m[2][3];
			z.push_back({t.m[0][0] * x + t.m[1][0] * y + t.m[2][0] * w, t.m[0][2] * x + t.m[1][2] * y + t.m[2][2] * w});
		}
		return z;
	};
	auto hide_all = [&] {
		for (int i = FLOOR; i < DRAW; i++) {
			alpha(i, 0);
		}
	};
	// пол зоны сейчас: настройка зоны меняет его, мебель лежит на том же
	auto ground = [&] { return -v.system->GetRawZeroPoseToStandingAbsoluteTrackingPose().m[1][3]; };
	float level = 0;
	// цвет линии зоны из настроек SteamVR (сам может поменяться): к нему переходит край мебели у стыка
	auto hue = [&] {
		if (!cfg) {
			return false;
		}
		double c[4];
		const char *const K[4] = {"CollisionBoundsColorGammaR", "CollisionBoundsColorGammaG",
								  "CollisionBoundsColorGammaB", "CollisionBoundsColorGammaA"};
		for (int i = 0; i < 4; i++) {
			vr::EVRSettingsError e = vr::VRSettingsError_None;
			c[i] = cfg->GetInt32("collisionBounds", K[i], &e) / 255.;
			if (e != vr::VRSettingsError_None || c[i] < 0 || c[i] > 1) {
				return false;
			}
		}
		bool changed = false;
		for (int i = 0; i < 3; i++) {
			changed |= std::fabs(ZONE[i] - c[i] * c[3]) > .01;
			ZONE[i] = c[i] * c[3];
		}
		return changed;
	};
	// по большей стороне: иначе узкие высокие стенки сплющивало
	bool fill = fill_on();
	auto apply = [&] {
		hue();
		hide_all();
		zone = bounds();
		level = ground();
		{
			std::ofstream f(rt("pico-sofa.zone"));
			for (auto &q : zone) {
				f << q.x << ' ' << q.z << '\n';
			}
		} /* для sofa_check.sh */
		for (auto &s : items) {
			s.floor = level;
		}
		shape.clear();
		auto fit = [](float w, float h, int most, int &W, int &H) {
			const float k = most / std::max(w, h);
			W = std::max(16, (int)std::lround(w * k));
			H = std::max(16, (int)std::lround(h * k));
		};
		int W, H;
		auto canvas = [&](int i, int W, int H) {
			if (tx[i].image) {
				vkDestroyImage(g.device, tx[i].image, nullptr);
				vkDestroyBuffer(g.device, tx[i].staging, nullptr);
			}
			tx[i] = Texture{};
			return texture_create(g, tx[i], W, H);
		};
		for (size_t k = 0; k < items.size() && k < ITEMS; k++) {
			int moved = 0;
			float turned = 0;
			const Line line = weld(snap(items[k].p, zone, &moved, &turned), zone);
			shape.push_back(slim(line.p, .03f));
			const auto &q = shape.back();
			if (!k) {
				fprintf(stderr, "pico-sofa: пол %.3f, углов зоны %zu\n", level, zone.size());
			}
			fprintf(stderr,
					"pico-sofa: предмет %zu: углов %zu, площадь %.2f м², краёв подогнано %d, поворот %+.1f°, в зоне "
					"%.0f %%, общий край с зоной %.2f м\n",
					k + 1, q.size(), std::fabs(area(q)), moved, turned, 100 * shared(q, zone), line.common);
			const Box b = box(line.p);
			fit(b.x1 - b.x0, b.z1 - b.z0, 1400, W, H);
			if (canvas(FLOOR + k, W, H)) {
				art(FLOOR + k, floor_art(line, b, W, H, fill, zone, items[k].tint));
				lay(FLOOR + k, b, items[k].floor + .002f + k * .0004f);
			}
		}
	};
	if (!texture_create(g, tx[HINT], 1024, 192) || !texture_create(g, tx[DOT], 256, 256) ||
		!texture_create(g, tx[DRAW], 1024, 1024)) {
		return 1;
	}
	art(DOT, dot_art(false));
	v.overlay->SetOverlayWidthInMeters(o[HINT], .62f);
	vr::HmdMatrix34_t hm = {{{1, 0, 0, 0}, {0, 1, 0, -.30f}, {0, 0, 1, -1.1f}}};
	v.overlay->SetOverlayTransformTrackedDeviceRelative(o[HINT], vr::k_unTrackedDeviceIndex_Hmd, &hm);
	auto here = [&] {
		vr::ETrackedPropertyError pe;
		return v.system->GetUint64TrackedDeviceProperty(0, vr::Prop_CurrentUniverseId_Uint64, &pe);
	};
	const double born = now_s();
	double strange = 0;
	bool ghost = false;
	auto fetch = [&] {
		ghost = false;
		if (load(items, conf())) {
			apply();
		} else {
			items.clear();
			hide_all();
			shape.clear();
		}
		strange = items.empty() ? now_s() : 0;
		fprintf(stderr, "pico-sofa: комната %llu, предметов %zu\n", (unsigned long long)room, items.size());
	};
	room = here();
	fetch();
	fprintf(stderr, "pico-sofa: действия %d, шаг в окне зоны %d\n", e1, page);
	// кнопки прямо от драйвера: пока окно SteamVR держит луч, её ввод программам не достаётся (байт 1 = правый: 0x10
	// боковая, 0x80 курок, 0x08 B)
	const uint8_t *keys = nullptr;
	auto direct = [&]() -> int {
		if (!keys) {
			const int f = open(rt("pico4-buttons").c_str(), O_RDONLY | O_CLOEXEC);
			if (f < 0) {
				return -1;
			}
			void *m = mmap(nullptr, 16, PROT_READ, MAP_SHARED, f, 0);
			close(f);
			if (m == MAP_FAILED) {
				return -1;
			}
			keys = (const uint8_t *)m;
		}
		return __atomic_load_n(&keys[1], __ATOMIC_RELAXED);
	};
	bool wizard = false, armed = false, setup = false, wasg = false, wasb = false, wasm = false, shown = false,
		 ours = false, wipe = false, wasa = false;
	int over = -1, first = -1, stroke_tint = 0;
	double began = 0;
	double a_at = 0;
	double poll = 0, hide = 1e18, armed_at = 0, until = 1e18, look = 0, setup_end = -99, drawn = 0;
	int pact = -1;
	std::vector<P> path;
	const std::string mark = rt("pico-sofa.mark"), state = rt("pico-sofa.state");
	unlink(mark.c_str());
	// перенос всей расстановки
	P from{};
	float yaw0 = 0;
	Room carry;
	Box held{};
	double spent = 0;
	int shown_n = 0;
	auto tell = [&](const std::string &a, const std::string &b, double sec) {
		art(HINT, hint_art(a, b));
		alpha(HINT, 1);
		until = sec > 0 ? now_s() + sec : 1e18;
	};
	auto pulse = [&](float s) {
		in->TriggerHapticVibrationAction(buzz, 0, s, 160, 1, vr::k_ulInvalidInputValueHandle);
	};
	// ПОЛ: панель кладёт pico-floor.req (measure | stop | undo | миллиметры вверх), ответ в pico-floor.state: 0 не
	// мерили, 1 жду, 2 поставлен, 3 не вышло; и сдвиг, мм
	FloorFinder ff;
	float floor_was = 0;
	int fstate = 0;
	bool fsee = false;
	double fsee_off = 0;
	const std::string freq = rt("pico-floor.req"), fst = rt("pico-floor.state");
	unlink(freq.c_str());
	auto floor_note = [&] {
		const std::string t = fst + ".new";
		{
			std::ofstream f(t);
			f << fstate << ' ' << (floor_was ? std::lround((ground() - floor_was) * 10000) / 10. : 0.) << '\n';
		}
		rename(t.c_str(), fst.c_str());
	};
	floor_note();
	auto set_floor = [&](float y) {
		if (!setup_api) {
			return false;
		}
		setup_api->RevertWorkingCopy();
		vr::HmdMatrix34_t m;
		if (!setup_api->GetWorkingStandingZeroPoseToRawTrackingPose(&m)) {
			return false;
		}
		const float old = m.m[1][3];
		if (std::fabs(old - ground()) > .002f) {
			fprintf(stderr, "pico-floor: ноль зоны %.4f не равен полу %.4f, не трогаю\n", old, ground());
			return false;
		}
		m.m[1][3] = y;
		setup_api->SetWorkingStandingZeroPoseToRawTrackingPose(&m);
		const bool ok = setup_api->CommitWorkingCopy(vr::EChaperoneConfigFile_Live);
		fprintf(stderr, "pico-floor: пол %.4f -> %.4f м (%s)\n", old, y, ok ? "записан" : "НЕ ЗАПИСАН");
		return ok;
	};
	bool stale = false; /* A нажата ещё до разметки: «Принять» прошлого шага */
	auto begin = [&](vr::TrackedDevicePose_t &hd) {
		armed = true;
		stale = true;
		armed_at = now_s();
		hide = 1e18;
		if (!shown && !ours && !setup) {
			see(true);
			ours = true;
		}
		if (items.empty() && load(items, last_file())) {
			ghost = true; /* незнакомая комната: прежняя расстановка в 1,6 м перед глазами */
			P c{};
			size_t n = 0;
			for (auto &s : items) {
				for (auto &q : s.p) {
					c.x += q.x;
					c.z += q.z;
					n++;
				}
			}
			c = {c.x / n, c.z / n};
			const auto &m = hd.mDeviceToAbsoluteTracking.m;
			const float l = std::max(.01f, std::hypot(m[0][2], m[2][2]));
			const P to{m[0][3] - m[0][2] / l * 1.6f, m[2][3] - m[2][2] / l * 1.6f};
			const float fl = -v.system->GetRawZeroPoseToStandingAbsoluteTrackingPose().m[1][3];
			for (auto &s : items) {
				s.floor = fl;
				for (auto &q : s.p) {
					q = {q.x - c.x + to.x, q.z - c.z + to.z};
				}
			}
			apply();
			fprintf(stderr, "pico-sofa: незнакомая комната, прежняя расстановка перед глазами\n");
		}
	};
	while (!stop) {
		vr::TrackedDevicePose_t p[vr::k_unMaxTrackedDeviceCount];
		v.system->GetDeviceToAbsoluteTrackingPose(raw, .01f, p, vr::k_unMaxTrackedDeviceCount);
		vr::VREvent_t ev;
		while (v.system->PollNextEvent(&ev, sizeof ev)) {
			if (ev.eventType == vr::VREvent_Quit) {
				stop = 1;
			}
			if (ev.eventType == vr::VREvent_RoomViewShown) {
				shown = true;
			}
			if (ev.eventType == vr::VREvent_RoomViewHidden) {
				shown = false;
			}
			if (ev.eventType == 809) {
				const uint32_t st = ev.data.reserved.reserved0 & 0xffffffffu;
				const bool now = st != 0 && st != 6;
				fprintf(stderr, "pico-sofa: настройка зоны, шаг %u\n", st);
				if (now && !setup && !page) {
					tell("Мебель", "Зажми БОКОВУЮ кнопку и обведи её лучом по полу", 0);
				}
				if (st == 7 && page && !shown && !ours) {
					see(true);
					ours = true;
					hide = 1e18;
				} /* заранее: чтобы между шагами комната не гасла */
				if (!now && setup) {
					setup_end = now_s();
					until = 0;
					if (ours) {
						hide = now_s() + 1.2;
					}
				}
				setup = now;
			}
		}
		const double n = now_s();
		if (n - poll > (setup || wizard || n - setup_end < 5 ? .08 : .6)) {
			poll = n;
			const bool m = flag("marking");
			if (m && !wizard) {
				wizard = true;
				begin(p[0]);
				until = 0;
				fprintf(stderr, "pico-sofa: шаг «Мебель» в окне зоны\n");
			}
			if (!m && wizard) {
				wizard = armed = false;
				path.clear();
				alpha(DRAW, 0);
				if (ghost) {
					items.clear();
					hide_all();
					shape.clear();
					ghost = false;
				}
				if (ours) {
					hide = n + .3;
				}
				fprintf(stderr, "pico-sofa: шаг закрыт, предметов %zu\n", items.size());
			}
			if (flag("fill")) {
				put("fill");
				fill_set(!fill_on());
			}
			if (const bool f = fill_on(); f != fill) {
				fill = f;
				if (!items.empty() && !wasm) {
					apply();
				}
				fprintf(stderr, "pico-sofa: заливка %d\n", fill);
			}
			if (flag("clear")) {
				put("clear");
				items.clear();
				save(items);
				hide_all();
				shape.clear();
				ghost = false;
				alpha(DRAW, 0);
				fprintf(stderr, "pico-sofa: мебель убрана\n");
			}
		}
		if (access(freq.c_str(), F_OK) == 0) {
			std::string q;
			{
				std::ifstream f(freq);
				f >> q;
			}
			unlink(freq.c_str());
			if (q == "measure") {
				if (!floor_was) {
					floor_was = ground();
				}
				ff.start(n, ground());
				fstate = 1;
				if (!shown) {
					see(true);
					fsee = true;
				}
				fsee_off = 1e18;
				tell("Уровень пола", "Положи контроллер на пол и наклонись к нему", 0);
				fprintf(stderr, "pico-floor: меряю, сейчас %.4f м\n", ground());
			} else if (q == "stop") {
				ff.on = false;
				fstate = 0;
				until = 0;
				fsee_off = n;
			} else if (q == "undo") {
				if (floor_was && set_floor(floor_was)) {
					fstate = 2;
					usleep(60000);
				}
			} else {
				const float mm = std::clamp((float)atof(q.c_str()), -50.f, 50.f);
				if (mm != 0) {
					if (!floor_was) {
						floor_was = ground();
					}
					if (set_floor(ground() + mm / 1000)) {
						fstate = 2;
						usleep(60000);
					}
				}
			}
			floor_note();
		}
		if (ff.on && p[0].bPoseIsValid) {
			const auto &hm = p[0].mDeviceToAbsoluteTracking.m;
			const float hp[3] = {hm[0][3], hm[1][3], hm[2][3]};
			for (uint32_t i = 1; i < vr::k_unMaxTrackedDeviceCount && ff.on; i++) {
				if (!p[i].bDeviceIsConnected ||
					v.system->GetTrackedDeviceClass(i) != vr::TrackedDeviceClass_Controller) {
					continue;
				}
				vr::ETrackedPropertyError pe;
				const int role = v.system->GetInt32TrackedDeviceProperty(i, vr::Prop_ControllerRoleHint_Int32, &pe);
				if (role != vr::TrackedControllerRole_LeftHand && role != vr::TrackedControllerRole_RightHand) {
					continue;
				}
				const auto e = ff.step(n, role == vr::TrackedControllerRole_RightHand, p[i].mDeviceToAbsoluteTracking.m,
									   p[i].bPoseIsValid && p[i].eTrackingResult == vr::TrackingResult_Running_OK, hp);
				if (e.kind == FloorFinder::CLOSER) {
					tell("Уровень пола", "Вижу контроллер. Наклонись к нему ближе", 0);
				} else if (e.kind == FloorFinder::DONE) {
					const float by = (e.floor - ground()) * 1000;
					const bool ok = set_floor(e.floor);
					fstate = ok ? 2 : 3;
					char b[64];
					snprintf(b, sizeof b, "Сдвиг %+.0f мм", by);
					tell(ok ? "Пол выставлен" : "Пол не записался", ok ? b : "SteamVR не приняла", 5);
					pulse(.4f);
					usleep(60000);
					floor_note();
					fsee_off = n + 3;
					fprintf(stderr, "pico-floor: контроллер %s, пол %.4f, сдвиг %+.1f мм, разброс %.1f мм\n",
							role == vr::TrackedControllerRole_RightHand ? "правый" : "левый", e.floor, by,
							e.spread * 1000);
				} else if (e.kind == FloorFinder::TIMEOUT) {
					fstate = 3;
					tell("Уровень пола", "Контроллер на полу не увидел", 5);
					floor_note();
					fsee_off = n;
				}
			}
		}
		if (n > fsee_off) {
			fsee_off = 1e18;
			if (fsee) {
				see(false);
				fsee = false;
			}
		}
		if (access(mark.c_str(), F_OK) == 0) {
			unlink(mark.c_str());
			begin(p[0]);
			sw("dashboard", false); /* при открытой панели кнопки не доходят */
			tell(ghost ? "Комната незнакомая" : "Мебель",
				 ghost ? "Зажми A и перетащи прежнюю на место" : "КУРОК: красить, БОКОВАЯ: стереть, A: цвет", 0);
			fprintf(stderr, "pico-sofa: разметка из панели\n");
		}
		if (armed && !wizard && n - armed_at > 180) {
			armed = false;
			tell("Разметка закончена", "Время вышло", 3);
			if (ghost) {
				items.clear();
				hide_all();
				ghost = false;
			}
		}
		if (ours && !armed && !setup && hide > 1e17) {
			hide = n + 2.5;
		}
		if (ours && n > hide) {
			see(false);
			ours = false;
			hide = 1e18;
		}
		if (n - look > .5) {
			look = n;
			const uint64_t u = here();
			if (u && u != room) {
				const bool keep = !items.empty() && !ghost && (setup || armed || n - setup_end < 8);
				room = u;
				if (keep) {
					const bool w = save(items);
					fprintf(stderr, "pico-sofa: комната %llu после настройки зоны, мебель перенесена (%d)\n",
							(unsigned long long)room, w);
				} else {
					fetch();
				}
			}
			static double zl = 0;
			if (!items.empty() && !setup && !wasg && !wasm && n - zl > 4) {
				zl = n;
				const auto z = bounds();
				bool same = z.size() == zone.size() && std::fabs(ground() - level) < .003f;
				for (size_t i = 0; same && i < z.size(); i++) {
					same = len(sub(z[i], zone[i])) < .005f;
				}
				if (hue() || !same) {
					apply();
				}
			}
			if (strange && n - strange > 12 && n - born > 25) {
				strange = 0;
				Room was;
				if (!armed && !setup && load(was, last_file())) {
					tell("Комната незнакомая", "Мебель не показана: Настройки Overpressure → Мебель", 8);
				}
			}
		}
		if (armed || setup || wasg || wasm) {
			vr::VRActiveActionSet_t a{};
			a.ulActionSet = set;
			a.nPriority = vr::k_nActionSetOverlayGlobalPriorityMin + 2;
			const int ue = in->UpdateActionState(&a, sizeof a, 1);
			auto key = [&](vr::VRActionHandle_t h, bool *live) {
				vr::InputDigitalActionData_t d{};
				in->GetDigitalActionData(h, &d, sizeof d, vr::k_ulInvalidInputValueHandle);
				if (live) {
					*live = d.bActive;
				}
				return d.bActive && d.bState;
			};
			bool live = false;
			bool kt = key(trig, &live), kg = key(grip, nullptr), kb = key(back, nullptr), ka = false;
			const int hw = direct();
			if (hw >= 0) {
				kt = hw & 0x80;
				kg = hw & 0x10;
				kb = hw & 0x08;
				ka = hw & KEY_A;
			}
			if (!ka) {
				stale = false;
			} else if (stale) {
				ka = false;
			}
			vr::InputPoseActionData_t t{};
			in->GetPoseActionDataRelativeToNow(tip, raw, .01f, &t, sizeof t, vr::k_ulInvalidInputValueHandle);
			// луч из позы контроллера: обратное к aim_to_raw драйвера (4,7° вокруг X и сдвиг)
			if (!t.bActive || !t.pose.bPoseIsValid) {
				const uint32_t i =
					v.system->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_RightHand);
				if (i < vr::k_unMaxTrackedDeviceCount && p[i].bPoseIsValid) {
					const auto &d = p[i].mDeviceToAbsoluteTracking.m;
					auto &m = t.pose.mDeviceToAbsoluteTracking.m;
					const float c = .9966375f, k = .0819385f;
					for (int a = 0; a < 3; a++) {
						m[a][0] = d[a][0];
						m[a][1] = d[a][1] * c - d[a][2] * k;
						m[a][2] = d[a][1] * k + d[a][2] * c;
						m[a][3] = d[a][3] - (m[a][0] * .0027f + m[a][1] * .0151f - m[a][2] * .0026f);
					}
					t.bActive = true;
					t.pose.bPoseIsValid = true;
				}
			}
			const int act = (live || hw >= 0) | t.bActive << 1 | (int)t.pose.bPoseIsValid << 2 | ue << 4;
			if (act != pact) {
				fprintf(stderr, "pico-sofa: ввод: курок %d, луч %d/%d, ошибка %d\n", live, t.bActive,
						(int)t.pose.bPoseIsValid, ue);
				pact = act;
			}
			const auto z = v.system->GetRawZeroPoseToStandingAbsoluteTrackingPose();
			const float fl = -z.m[1][3];
			bool hit = false;
			P q{};
			float yaw = 0;
			if (t.bActive && t.pose.bPoseIsValid) {
				const auto &m = t.pose.mDeviceToAbsoluteTracking.m;
				yaw = std::atan2(-m[0][2], -m[2][2]);
				const float dy = -m[1][2];
				if (dy < -.05f) {
					const float k = (fl - m[1][3]) / dy;
					if (k > 0 && k < 6) {
						q = {m[0][3] - m[0][2] * k, m[2][3] - m[2][2] * k};
						hit = true;
					}
				}
			}
			if (hit) {
				lay(DOT, {q.x - BRUSH, q.z - BRUSH, q.x + BRUSH, q.z + BRUSH}, fl + .014f);
			}
			alpha(DOT, hit && (armed || !page) ? 1 : 0); /* пока SteamVR рисует саму зону, у неё своя кисть */
			const bool rub = armed && kg && !kt && !ghost, down = rub || (armed ? kt : setup && !page && kg);
			over = -1;
			if (armed && hit) {
				for (size_t k = 0; k < shape.size(); k++) {
					if (inside(q, shape[k])) {
						over = k;
					}
				}
			}
			if (ka && !wasa) {
				a_at = n;
			}
			const bool move = armed && ka && !kt && !kg && !items.empty() && n - a_at > .3;
			if (!ka && wasa && armed && !ghost && !wasm && n - a_at <= .3 && over >= 0 && over < (int)items.size()) {
				items[over].tint = (items[over].tint + 1) % TINTS;
				save(items);
				apply();
				pulse(.2f);
				armed_at = n;
				fprintf(stderr, "pico-sofa: предмет %d, цвет %d\n", over + 1, items[over].tint);
			}
			wasa = ka; /* A коротко: цвет предмета под лучом, с удержанием: перенос всего */
			if (kb && !wasb && armed && !wizard) {
				armed = false;
				path.clear();
				alpha(DRAW, 0);
				if (ghost) {
					items.clear();
					hide_all();
					ghost = false;
				}
				tell("Готово", items.empty() ? "Мебель не размечена" : "Осталось как было", 3);
			}
			auto sketch = [&](const std::vector<P> &all, const std::vector<std::vector<P>> &loops) {
				if (n - drawn < .06) {
					return;
				}
				drawn = n;
				Box b = box(all);
				const float w = std::max({b.x1 - b.x0, b.z1 - b.z0, .5f});
				b.x1 = b.x0 + w;
				b.z1 = b.z0 + w;
				cairo_t *c;
				cairo_surface_t *s = blank(1024, 1024, &c);
				const double k = 1024 / w;
				size_t at = 0;
				for (auto &l : loops) {
					const double *t = TINT[at < items.size() ? items[at].tint : 0];
					at++;
					cairo_set_source_rgb(c, t[0], t[1], t[2]);
					for (size_t i = 0; i < l.size(); i++) {
						(i ? cairo_line_to : cairo_move_to)(c, (l[i].x - b.x0) * k, (l[i].z - b.z0) * k);
					}
					cairo_close_path(c);
					cairo_set_line_width(c, std::max(2., .005 * k));
					cairo_stroke(c);
				}
				cairo_destroy(c);
				cairo_surface_flush(s);
				art(DRAW, s);
				lay(DRAW, b, fl + .011f);
				alpha(DRAW, 1);
			};
			if (down && !wasg) {
				path.clear();
				if (wipe != rub) {
					art(DOT, dot_art(rub));
				}
				wipe = rub;
				began = n;
				first = over;
				stroke_tint = over >= 0 && over < (int)items.size() && !ghost ? items[over].tint : 0;
			}
			if (down && hit && (path.empty() || len(sub(q, path.back())) > .015f) && path.size() < 4000) {
				path.push_back(q);
			}
			if (down && path.size() > 1 && n - drawn > .045) {
				drawn = n;
				const auto loops = outline(stroke(path));
				std::vector<P> all;
				for (auto &l : loops) {
					all.insert(all.end(), l.begin(), l.end());
				}
				if (!all.empty()) {
					const Box b = square(all);
					art(DRAW, live_art(loops, b, wipe, stroke_tint));
					lay(DRAW, b, fl + .011f);
					alpha(DRAW, 1);
				}
				spent += now_s() - n;
				shown_n++;
			}
			if (!down && wasg) {
				Room was = items;
				auto old = shape;
				if (ghost) {
					was.clear();
					old.clear();
				}
				float run = 0;
				for (size_t i = 0; i + 1 < path.size(); i++) {
					run += len(sub(path[i + 1], path[i]));
				}
				const bool tap = wipe && n - began < .35 && run < .06f && first >= 0 && first < (int)was.size();
				if (tap) {
					was.erase(was.begin() + first); /* короткое нажатие боковой на предмете: убрать его целиком */
				}
				const bool ok = tap || dab(was, old, path, wipe, fl, ITEMS);
				fprintf(stderr, "pico-sofa: %s, точек %zu, предметов %zu → %zu%s, показ %.1f мс\n",
						tap    ? "удалён целиком"
						: wipe ? "ластик"
							   : "кисть",
						path.size(), items.size(), was.size(), ok ? "" : " (без изменений)",
						shown_n ? 1000 * spent / shown_n : 0.);
				spent = 0;
				shown_n = 0;
				path.clear();
				alpha(DRAW, 0);
				if (wipe) {
					wipe = false;
					art(DOT, dot_art(false));
				}
				if (ok) {
					items = was;
					ghost = false;
					const bool w = save(items);
					apply();
					pulse(.3f);
					armed_at = n;
					if (!wizard) {
						tell(w ? "Предметов: " + std::to_string(items.size()) : "Не сохранилось",
							 "БОКОВАЯ: стереть, A: цвет, B: закончить", 0);
					}
				}
			}
			if (move && !wasm && hit) {
				from = q;
				yaw0 = yaw;
				carry = items;
				hide_all();
				pulse(.05f);
				wasm = true;
				std::vector<P> all;
				std::vector<std::vector<P>> l;
				for (auto &e : carry) {
					all.insert(all.end(), e.p.begin(), e.p.end());
					l.push_back(e.p);
				}
				drawn = 0;
				sketch(all, l);
				held = square(all);
			}
			if (wasm) {
				if (hit) {
					const float d = yaw0 - yaw, c = std::cos(d), k = std::sin(d);
					for (size_t i = 0; i < carry.size() && i < items.size(); i++) {
						items[i].floor = fl;
						for (size_t j = 0; j < carry[i].p.size(); j++) {
							const P e = sub(carry[i].p[j], from);
							items[i].p[j] = {q.x + e.x * c - e.z * k, q.z + e.x * k + e.z * c};
						}
					}
					const P e = sub({(held.x0 + held.x1) / 2, (held.z0 + held.z1) / 2}, from);
					vr::HmdMatrix34_t m = {{{c, k, 0, q.x + e.x * c - e.z * k},
											{0, 0, 1, fl + .011f},
											{k, -c, 0, q.z + e.x * k + e.z * c}}};
					v.overlay->SetOverlayTransformAbsolute(o[DRAW], raw, &m);
				} /* рисунок один раз, дальше едет сама накладка: каждый кадр, а не 16 раз в секунду */
				if (!move) {
					wasm = false;
					ghost = false;
					save(items);
					alpha(DRAW, 0);
					apply();
					pulse(.3f);
					armed_at = n;
					if (!wizard) {
						tell("Мебель на месте", "Крась дальше, B: закончить", 0);
					}
					fprintf(stderr, "pico-sofa: расстановка перенесена\n");
				}
			}
			wasg = down;
			wasb = kb;
			if (!armed) {
				over = -1;
			}
			if (!armed && !setup) {
				alpha(DOT, 0);
			}
		} else if (on[DOT]) {
			alpha(DOT, 0);
		}
		if (n > until) {
			alpha(HINT, 0);
			until = 1e18;
		}
		// сидишь на предмете: бледнее
		if (!shape.empty() && !wasm) {
			P me{};
			const bool ok = p[0].bPoseIsValid;
			if (ok) {
				me = {p[0].mDeviceToAbsoluteTracking.m[0][3], p[0].mDeviceToAbsoluteTracking.m[2][3]};
			}
			for (size_t k = 0; k < shape.size(); k++) {
				alpha(FLOOR + k, armed                        ? (over < 0 || over == (int)k ? 1 : .55f)
								 : ok && inside(me, shape[k]) ? .3f
															  : 1);
			}
		}
		{
			static int last = -1;
			const int now = armed ? 2 : !items.empty();
			if (now != last) {
				std::ofstream(state) << now << '\n';
				last = now;
			}
		}
		usleep(armed || setup ? 7000 : ff.on ? 20000 : 40000);
	}
	if (ours || fsee) {
		see(false);
	}
	unlink(state.c_str());
	unlink(fst.c_str());
	for (auto h : o) {
		v.overlay->DestroyOverlay(h);
	}
	v.shutdown();
	return 0;
}
