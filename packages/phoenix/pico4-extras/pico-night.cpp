// SPDX-License-Identifier: Unlicense
// pico-night : «ночное зрение» — сквозной вид SteamVR из 4 камер трекинга (ч/б, видят ИК) вместо цветной камеры.
// Рисует то, что увидела бы цветная камера, и отдаёт драйверу (pico4_night.h). Дальше путь обычной сквозной камеры,
// поэтому окна стрима, меню и зона остаются поверх, а картинку к повороту головы подгоняет сам SteamVR. Работает,
// только пока сквозной вид открыт; пока программа жива, цветная камера не включается. SIGTERM = выкл.
#include "pico-night-view.h"
#include "pico4_night.h"
#include <csignal>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
static volatile std::sig_atomic_t stop;

static void on_stop(int)
{
	stop = 1;
}

static void nap(int64_t ns)
{
	timespec t{ns / 1000000000, (long)(ns % 1000000000)};
	nanosleep(&t, nullptr);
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

template <class T> static const T *shared(const char *path, uint64_t magic)
{
	const int f = open(path, O_RDONLY | O_CLOEXEC);
	if (f < 0) {
		return nullptr;
	}
	struct stat st;
	void *q = fstat(f, &st) == 0 && st.st_size >= (off_t)sizeof(T)
				  ? mmap(nullptr, sizeof(T), PROT_READ, MAP_SHARED, f, 0)
				  : MAP_FAILED;
	close(f);
	if (q == MAP_FAILED) {
		return nullptr;
	}
	auto *t = (const T *)q;
	if (__atomic_load_n((const uint64_t *)q, __ATOMIC_ACQUIRE) != magic) {
		munmap(q, sizeof(T));
		return nullptr;
	}
	return t;
}

// голова в момент ts в мире трекера; false: поза ещё не пришла или трекер потерялся
static bool head_at(const pico4_slam_feed *f, int64_t ts, Pose3 &o)
{
	const uint64_t n = __atomic_load_n(&f->poses_written, __ATOMIC_ACQUIRE);
	if (n < 2) {
		return false;
	}
	const uint64_t least = n > PICO4_SLAM_FEED_POSES - 64 ? n - (PICO4_SLAM_FEED_POSES - 64) : 0;
	for (uint64_t i = n - 1; i > least; i--) {
		const auto &b = f->poses[i % PICO4_SLAM_FEED_POSES], &a = f->poses[(i - 1) % PICO4_SLAM_FEED_POSES];
		if (a.ts_ns > ts) {
			continue;
		}
		if (b.ts_ns < ts && ts - b.ts_ns > 20000000) {
			return false;
		}
		if (!a.confidence || !b.confidence) {
			return false;
		}
		const double g = b.ts_ns > a.ts_ns ? std::clamp(double(ts - a.ts_ns) / double(b.ts_ns - a.ts_ns), 0., 1.) : 0;
		double q[4], t[3], d = 0, l = 0;
		for (int k = 0; k < 4; k++) {
			d += a.orientation[k] * b.orientation[k];
		}
		for (int k = 0; k < 4; k++) {
			q[k] = a.orientation[k] * (1 - g) + b.orientation[k] * (d < 0 ? -g : g);
			l += q[k] * q[k];
		}
		l = std::sqrt(l);
		if (!(l > .5)) {
			return false;
		}
		for (double &x : q) {
			x /= l;
		}
		for (int k = 0; k < 3; k++) {
			t[k] = a.position[k] + g * (b.position[k] - a.position[k]);
		}
		const double w = q[0], x = q[1], y = q[2], z = q[3],
					 R[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
								{2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
								{2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
		// оси и место головы в теле: как в NightDepth::project
		for (int r = 0; r < 3; r++) {
			o.m[r][0] = -R[r][1];
			o.m[r][1] = R[r][0];
			o.m[r][2] = R[r][2];
			o.m[r][3] = t[r] + R[r][0] * -.025 + R[r][1] * .052 + R[r][2] * .04;
		}
		return true;
	}
	return false;
}

int main()
{
	signal(SIGTERM, on_stop);
	signal(SIGINT, on_stop);
	pico4_tcam_omni eye[4];
	const char *cd = getenv("PICO4_CALIBRATION_DIR");
	const std::string dir = std::string(cd ? cd : "/usr/share/qcom/pico4/calibration") + "/pvr/mav0/cam";
	for (int k = 0; k < 4; k++) {
		if (!pico4_tcam_parse_yaml(text(dir + std::to_string(k) + "/sensor.yaml").c_str(), &eye[k])) {
			fprintf(stderr, "pico-night: нет калибровки камеры %d\n", k);
			return 1;
		}
	}
	const int f = open(PICO4_NIGHT_PATH, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (f < 0 || ftruncate(f, sizeof(pico4_night)) != 0) {
		fprintf(stderr, "pico-night: нет общей памяти\n");
		return 1;
	}
	auto *night = (pico4_night *)mmap(nullptr, sizeof(pico4_night), PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
	close(f);
	if (night == MAP_FAILED) {
		return 1;
	}
	// для переключателя в панели
	const char *rd = getenv("XDG_RUNTIME_DIR");
	const std::string mark = std::string(rd ? rd : "/run/user/1000") + "/pico-night.on";
	if (FILE *mf = fopen(mark.c_str(), "we")) {
		fclose(mf);
	}
	auto now = NightView::now;
	auto alive = [&](int64_t t) { __atomic_store_n(&night->alive_ns, t, __ATOMIC_RELEASE); };
	alive(now());
	__atomic_store_n(&night->magic, PICO4_NIGHT_MAGIC, __ATOMIC_RELEASE);
	const pico4_slam_feed *feed = nullptr;
	const pico4_roomview *rv = nullptr;
	NightView view(eye);
	uint32_t generation = 0;
	bool shown = false;
	uint64_t seen = 0, frames = 0, blind = 0;
	double spent = 0, lag = 0;
	int64_t rep = now(), drawn = rep;
	while (!stop) {
		// Кадров нет дольше секунды, хотя вид открыт: перестать отзываться, и драйвер вернёт цветную камеру
		const int64_t t = now();
		if (!shown || t - drawn < 1000000000) {
			alive(t);
		}
		// драйвер и трекер ещё не поднялись
		if (!feed && !(feed = shared<pico4_slam_feed>(PICO4_SLAM_FEED_PATH, PICO4_SLAM_FEED_MAGIC))) {
			nap(300000000);
			continue;
		}
		if (!rv && !(rv = shared<pico4_roomview>(PICO4_ROOMVIEW_PATH, PICO4_ROOMVIEW_MAGIC))) {
			nap(300000000);
			continue;
		}
		const bool on = __atomic_load_n(&rv->requested, __ATOMIC_ACQUIRE) &&
						t - __atomic_load_n(&rv->producer_ns, __ATOMIC_ACQUIRE) < PICO4_ROOMVIEW_PRODUCER_TIMEOUT_NS &&
						rv->format == PICO4_ROOMVIEW_FORMAT_NV12 && rv->width == PICO4_ROOMVIEW_RGB_WIDTH &&
						rv->height == PICO4_ROOMVIEW_RGB_HEIGHT;
		if (on != shown) {
			shown = on;
			fprintf(stderr, "pico-night: %s\n", on ? "сквозной вид открыт, рисую" : "сквозной вид закрыт");
			if (on) {
				view.forget();
			}
			rep = drawn = t;
			frames = blind = 0;
			spent = lag = 0;
			for (double &x : view.ms) {
				x = 0;
			}
		}
		if (!on) {
			nap(40000000);
			continue;
		}
		if (rv->generation != generation) {
			generation = rv->generation;
			NightCamera c{(int)rv->width,
						  (int)rv->height,
						  rv->fx[0],
						  rv->fy[0],
						  rv->cx[0],
						  rv->cy[0],
						  {rv->k[0][0], rv->k[0][1], rv->k[0][2], rv->k[0][3]},
						  {}};
			memcpy(c.to_head, rv->camera_to_head[0], sizeof c.to_head);
			view.look_from(c);
		}
		// трекер могли запустить заново с новой памятью
		const uint64_t w = __atomic_load_n(&feed->sets_written, __ATOMIC_ACQUIRE);
		if (w == seen || w == 0) {
			if (t - drawn > 700000000) {
				munmap((void *)feed, sizeof *feed);
				feed = nullptr;
				nap(50000000);
			} else {
				nap(500000);
			}
			continue;
		}
		const pico4_slam_feed_set &set = feed->sets[(w - 1) % PICO4_SLAM_FEED_SETS];
		const int64_t ts = set.ts_ns;
		uint32_t lines[4], gain[4];
		memcpy(lines, set.exposure_lines, sizeof lines);
		memcpy(gain, set.gain, sizeof gain);
		memcpy(view.px, set.pixels, sizeof view.px);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		// переписали во время чтения
		if (__atomic_load_n(&feed->sets_written, __ATOMIC_ACQUIRE) - w >= PICO4_SLAM_FEED_SETS - 1) {
			continue;
		}
		// без позы: глубина только этого кадра
		seen = w;
		static Pose3 head{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
		if (!head_at(feed, ts, head)) {
			blind++;
			view.forget();
		}
		const uint64_t n = night->frames_written + 1;
		pico4_night_frame &o = night->frames[(n - 1) % PICO4_NIGHT_FRAMES];
		__atomic_store_n(&o.sequence, 0, __ATOMIC_RELEASE);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		view.frame(lines, gain, head, o.luma);
		o.timestamp_ns = ts;
		o.exposure_us = (uint32_t)((uint64_t)lines[0] * 19069 / 1000);
		__atomic_store_n(&o.sequence, n, __ATOMIC_RELEASE);
		__atomic_store_n(&night->frames_written, n, __ATOMIC_RELEASE);
		const int64_t e = now();
		drawn = e;
		frames++;
		spent += (e - t) / 1e6;
		lag += (e - ts) / 1e6;
		if (e - rep > 10000000000ll) {
			fprintf(stderr,
					"pico-night: %.1f к/с, кадр %.1f мс (шум %.1f, яркость %.1f, сетка %.1f, точки %.1f), от снимка до "
					"отдачи %.0f мс, глубина %.1f мс, без позы %llu\n",
					frames * 1e9 / (e - rep), spent / frames, view.ms[0] / frames, view.ms[1] / frames,
					view.ms[2] / frames, view.ms[3] / frames, lag / frames, view.zns / 1e6, (unsigned long long)blind);
			rep = e;
			frames = blind = 0;
			spent = lag = 0;
			for (double &x : view.ms) {
				x = 0;
			}
		}
	}
	__atomic_store_n(&night->alive_ns, (int64_t)0, __ATOMIC_RELEASE);
	unlink(mark.c_str());
	return 0;
}
