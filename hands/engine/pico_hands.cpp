// SPDX-License-Identifier: Unlicense
// pico-hands <папка с сетями> [секунд] : руки по камерам трекинга.
//
// Снимки и положение головы берёт из общей памяти драйвера (/dev/shm/pico4-slam), сети Quest 2 считает DSP, ответ
// кладёт в /dev/shm/pico4-hands. Снимки никуда не пишет и не шлёт. Работает под Android (bionic), в пространстве
// службы cdsprpcd. Если указать время, считает без просьбы показа и в конце печатает замеры.
#include "pico4_slam_feed.h"
#include "pico_hands.h"
#include "quest_engine.h"

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr int64_t kMs = 1000000;
constexpr int kWidth = 640, kHeight = 480, kPixels = kWidth * kHeight;
constexpr int kCameras = PICO4_SLAM_FEED_CAMS, kJoints = 26;

volatile sig_atomic_t stop;

int64_t now_ns()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 * kMs + t.tv_nsec;
}

//! Память другой программы, только для чтения. nullptr, если её нет или она другой версии.
template <typename T> const T *map_shared(const char *path, uint64_t magic)
{
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return nullptr;
	}
	struct stat st;
	void *at = MAP_FAILED;
	if (fstat(fd, &st) == 0 && st.st_size >= off_t(sizeof(T))) {
		at = mmap(nullptr, sizeof(T), PROT_READ, MAP_SHARED, fd, 0);
	}
	close(fd);
	if (at == MAP_FAILED) {
		return nullptr;
	}
	if (static_cast<const T *>(at)->magic != magic) {
		munmap(at, sizeof(T));
		return nullptr;
	}
	return static_cast<const T *>(at);
}

//! Общая память с ответом. Файл не пересоздаётся: показ держит его открытым.
pico_hands *open_answer()
{
	const int fd = open(PICO_HANDS_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) {
		return nullptr;
	}
	void *at = MAP_FAILED;
	if (fchmod(fd, 0644) == 0 && ftruncate(fd, sizeof(pico_hands)) == 0) {
		at = mmap(nullptr, sizeof(pico_hands), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	}
	close(fd);
	if (at == MAP_FAILED) {
		return nullptr;
	}
	auto *answer = static_cast<pico_hands *>(at);
	memset(answer, 0, sizeof(*answer));
	answer->magic = PICO_HANDS_MAGIC;
	return answer;
}

//! Положение тела трекера в момент снимка: между двумя соседними позами.
bool pose_at(const pico4_slam_feed &feed, int64_t when, qmath::Mat4d &pose)
{
	const uint64_t written = __atomic_load_n(&feed.poses_written, __ATOMIC_ACQUIRE);
	if (written < 8) {
		return false;
	}
	pico4_slam_feed_pose a{}, b{};
	bool later = false;
	for (uint64_t k = 1; k < PICO4_SLAM_FEED_POSES / 2 && k <= written; k++) {
		const pico4_slam_feed_pose p = feed.poses[(written - k) % PICO4_SLAM_FEED_POSES];
		if (p.ts_ns > when) {
			b = p;
			later = true;
			continue;
		}
		a = p;
		if (!later) {
			b = p;
		}
		break;
	}
	if (a.ts_ns == 0 || a.confidence == 0 || when - a.ts_ns > 30 * kMs) {
		return false;
	}
	const double part = b.ts_ns > a.ts_ns ? std::clamp(double(when - a.ts_ns) / (b.ts_ns - a.ts_ns), 0.0, 1.0) : 0.0;
	double q[4], dot = 0, length = 0;
	for (int i = 0; i < 4; i++) {
		dot += a.orientation[i] * b.orientation[i];
	}
	for (int i = 0; i < 4; i++) {
		q[i] = a.orientation[i] * (1 - part) + (dot < 0 ? -1 : 1) * b.orientation[i] * part;
		length += q[i] * q[i];
	}
	length = std::sqrt(length);
	if (!(length > 0.5)) {
		return false;
	}
	const double w = q[0] / length, x = q[1] / length, y = q[2] / length, z = q[3] / length;
	double at[3];
	for (int i = 0; i < 3; i++) {
		at[i] = a.position[i] * (1 - part) + b.position[i] * part;
	}
	const double m[4][4] = {
		{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), at[0]},
		{2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), at[1]},
		{2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), at[2]},
		{0, 0, 0, 1},
	};
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++) {
			pose(i, j) = m[i][j];
		}
	}
	return true;
}

//! Короткие снимки темнее длинных. Поднимает их до яркости прошлого набора, но не больше чем в 4 раза.
class Brightness
{
	float last[kCameras] = {};

public:
	void gains(const pico4_slam_feed_set &set, float (&gain)[kCameras])
	{
		for (int i = 0; i < kCameras; i++) {
			const float light = float(set.exposure_lines[i]) * set.gain[i];
			gain[i] = light > 0 ? std::clamp(std::max(light, last[i]) / light, 1.f, 4.f) : 1.f;
			last[i] = light;
		}
	}
};

//! Нужны ли руки сейчас: пока они нужны, показ обновляет время в PICO_HANDS_ASK. Без просьбы сети спят.
class Asked
{
	int fd = -1;
	int64_t checked = 0;
	bool asked = false;

public:
	bool now()
	{
		const int64_t n = now_ns();
		if (n - checked > 100 * kMs) {
			checked = n;
			if (fd < 0) {
				fd = open(PICO_HANDS_ASK, O_RDONLY | O_CLOEXEC);
			}
			int64_t when = 0;
			asked = fd >= 0 && pread(fd, &when, sizeof(when), 0) == sizeof(when) && when != 0 && n - when < 2500 * kMs;
		}
		return asked;
	}
};

/*!
 * Откуда брать снимки. Обычно рукам годится каждый второй набор (30 в секунду): в остальных снят свет контроллеров.
 * Пока оба контроллера лежат, драйвер по просьбе показа отдаёт рукам все 60 наборов отдельной памятью.
 */
class Cameras
{
	const pico4_slam_feed &feed;
	const pico4_hand_sets *hands = nullptr;
	int64_t looked = 0;
	uint64_t last = 0;

	const uint64_t &written() const { return full ? hands->written : feed.sets_written; }

public:
	bool full = false;
	uint64_t missed = 0;

	explicit Cameras(const pico4_slam_feed &f) : feed(f) { skip(); }

	//! Начать с самого нового набора.
	void skip() { last = __atomic_load_n(&written(), __ATOMIC_ACQUIRE); }

	//! Выбрать источник; true, если он сменился.
	bool choose()
	{
		const int64_t n = now_ns();
		if (hands == nullptr && n - looked > 500 * kMs) {
			looked = n;
			hands = map_shared<pico4_hand_sets>(PICO4_HAND_SETS_PATH, PICO4_HAND_SETS_MAGIC);
		}
		const uint64_t count = hands != nullptr ? __atomic_load_n(&hands->written, __ATOMIC_ACQUIRE) : 0;
		const bool fresh = count > 0 && n - hands->sets[(count - 1) % PICO4_SLAM_FEED_SETS].ts_ns < 120 * kMs;
		if (fresh == full) {
			return false;
		}
		full = fresh;
		last = full ? count - 1 : __atomic_load_n(&feed.sets_written, __ATOMIC_ACQUIRE);
		return true;
	}

	//! Скопировать новый набор. 1: готов, 0: нового ещё нет, -1: драйвер переписал его раньше, чем мы дочитали.
	int take(std::vector<uint16_t> &pixels, pico4_slam_feed_set &about)
	{
		const uint64_t count = __atomic_load_n(&written(), __ATOMIC_ACQUIRE);
		if (count == last) {
			return 0;
		}
		missed += count > last + 1 ? count - last - 1 : 0;
		last = count;
		const pico4_slam_feed_set &set = (full ? hands->sets : feed.sets)[(count - 1) % PICO4_SLAM_FEED_SETS];
		about.ts_ns = set.ts_ns;
		memcpy(about.exposure_lines, set.exposure_lines, sizeof(about.exposure_lines));
		memcpy(about.gain, set.gain, sizeof(about.gain));
		memcpy(pixels.data(), set.pixels, pixels.size() * sizeof(pixels[0]));
		return __atomic_load_n(&written(), __ATOMIC_ACQUIRE) > count + PICO4_SLAM_FEED_SETS - 2 ? -1 : 1;
	}
};

//! Замеры для пробного запуска.
struct Measured
{
	std::vector<double> compute, age;
	double part[6] = {};
	int frames = 0, no_pose = 0, failed = 0, seen[2] = {}, both = 0;

	void add(const FrameTimingStats &t, const pico_hands &answer)
	{
		frames++;
		compute.push_back(t.total_ms);
		age.push_back(double(answer.done_ns - answer.ts_ns) / kMs);
		const double parts[6] = {t.det_pre_ms, t.det_hta_ms, t.crop_ms,
								 t.enc_hta_ms, t.fus_hta_ms, t.cpu_fx_ms + t.mg30_ms + t.fk_filter_ms};
		for (int i = 0; i < 6; i++) {
			part[i] += parts[i];
		}
		for (int k = 0; k < 2; k++) {
			seen[k] += answer.hand[k].tracked != 0;
		}
		both += answer.hand[0].tracked && answer.hand[1].tracked;
	}

	void print(uint64_t missed)
	{
		if (frames == 0) {
			puts("кадров не было");
			return;
		}
		std::sort(compute.begin(), compute.end());
		std::sort(age.begin(), age.end());
		auto at = [](const std::vector<double> &v, double p) {
			return v[std::min(v.size() - 1, size_t(v.size() * p))];
		};
		printf("кадров %d, пропущено %llu, без позы %d, сбоев %d\n", frames, (unsigned long long)missed, no_pose,
			   failed);
		printf("видна: левая %.0f %%, правая %.0f %%, обе %.0f %%\n", 100. * seen[0] / frames, 100. * seen[1] / frames,
			   100. * both / frames);
		printf("счёт: обычно %.1f мс, 99 %% %.1f, худший %.1f; от снимка до готовых рук: обычно %.0f мс, 99 %% %.0f\n",
			   at(compute, .5), at(compute, .99), compute.back(), at(age, .5), at(age, .99));
		const char *names[6] = {"подготовка",    "поиск рук (DSP)", "вырезка",
								"суставы (DSP)", "слияние (DSP)",   "остальное"};
		for (int i = 0; i < 6; i++) {
			printf("%s%s %.1f мс", i ? ", " : "", names[i], part[i] / frames);
		}
		puts("");
	}
};

//! Движок с настройками под быструю руку: они подобраны повтором одной и той же записи.
bool start_engine(QuestEngine &engine, const char *nets, std::string &error)
{
	QuestEngineConfig config;
	config.model_dir = nets;
	// Руку, вытянутую вбок, видит одна камера: не бросать её на первом сомнении.
	config.exist_enter_thresh = .45f;
	config.exist_exit_thresh = .18f;
	if (!engine.init(config, &error)) {
		return false;
	}
	QuestTune tune;
	tune.pred = 1;
	tune.vel_keep = .2f;
	tune.vel_max = 8;
	tune.vel_raw = true;
	tune.det_speed = .6f;
	tune.det_fix = .35f;
	tune.raw_from = .3f;
	tune.coast = 3; // смазанную или мигнувшую руку до 3 снимков вести по её скорости
	tune.coast_blurred_only = false;
	engine.set_tune(tune);
	return true;
}

//! Отдать ответ. seq нечётный, пока идёт запись.
void publish(pico_hands &answer, const HandState (&hands)[2], const qmath::Mat4d &head, int64_t ts, uint32_t generation)
{
	__atomic_store_n(&answer.seq, answer.seq + 1, __ATOMIC_RELEASE);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	answer.ts_ns = ts;
	answer.generation = generation;
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++) {
			answer.head[j * 4 + i] = float(head(i, j));
		}
	}
	for (int k = 0; k < 2; k++) {
		pico_hand &out = answer.hand[k];
		out.tracked = hands[k].Status & 1;
		out.pinching = (hands[k].Status & 2) != 0;
		out.pinch = hands[k].ClickStrength;
		out.scale = hands[k].HandScale;
		for (int j = 0; j < kJoints; j++) {
			const auto &pose = hands[k].BonePose[j].pose;
			memcpy(out.joint[j], &pose.Position, 3 * sizeof(float));
			memcpy(out.joint[j] + 3, &pose.Orientation, 4 * sizeof(float));
		}
	}
	answer.done_ns = now_ns();
	__atomic_store_n(&answer.seq, answer.seq + 1, __ATOMIC_RELEASE);
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "pico-hands <папка с сетями> [секунд]\n");
		return 2;
	}
	const bool trial = argc > 2;
	const int64_t end = trial ? now_ns() + int64_t(atof(argv[2]) * 1000) * kMs : INT64_MAX;
	setvbuf(stdout, nullptr, _IOLBF, 0);
	for (const int s : {SIGINT, SIGTERM}) {
		signal(s, [](int) { stop = 1; });
	}

	const auto *feed = map_shared<pico4_slam_feed>(PICO4_SLAM_FEED_PATH, PICO4_SLAM_FEED_MAGIC);
	pico_hands *answer = open_answer();
	if (feed == nullptr || answer == nullptr) {
		puts(feed == nullptr ? "нет снимков от драйвера или они другой версии" : "нет места для ответа");
		return 1;
	}
	std::string error;
	QuestEngine engine;
	PicoCameraRigNative rig;
	if (!start_engine(engine, argv[1], error)) {
		printf("движок не запустился: %s\n", error.c_str());
		return 1;
	}
	if (!rig.load("", "", &error)) {
		printf("нет калибровки камер: %s\n", error.c_str());
		return 1;
	}
	puts("движок готов");

	std::vector<uint16_t> raw(kCameras * kPixels);
	std::vector<uint8_t> image[kCameras];
	for (auto &i : image) {
		i.resize(kPixels);
	}
	Cameras cameras(*feed);
	Brightness brightness;
	Asked asked;
	Measured measured;
	bool awake = trial;
	uint32_t generation = feed->generation;
	while (!stop && now_ns() < end) {
		if (!trial) {
			const bool wanted = asked.now();
			if (wanted && !awake) {
				engine.request_reset();
				cameras.skip();
			}
			awake = wanted;
			if (!awake) {
				usleep(60000);
				continue;
			}
		}
		if (cameras.choose()) {
			engine.set_high_frequency(cameras.full);
			printf("снимки для рук: %s\n", cameras.full ? "все" : "через один");
		}
		pico4_slam_feed_set set;
		const int got = cameras.take(raw, set);
		if (got == 0) {
			usleep(1000);
			continue;
		}
		if (feed->generation != generation) {
			generation = feed->generation;
			engine.request_reset();
		}
		if (got < 0) {
			measured.failed++;
			continue;
		}

		float gain[kCameras];
		brightness.gains(set, gain);
		for (int k = 0; k < kCameras; k++) {
			uint8_t level[1024]; // 10 бит датчика → 8
			for (int v = 0; v < 1024; v++) {
				level[v] = uint8_t(std::clamp(v * gain[k] / 4, 0.f, 255.f));
			}
			const uint16_t *from = raw.data() + k * kPixels;
			std::transform(from, from + kPixels, image[k].begin(), [&](uint16_t v) { return level[v & 1023]; });
		}

		// Поза приходит чуть позже снимка.
		qmath::Mat4d body;
		bool placed = pose_at(*feed, set.ts_ns, body);
		for (int k = 1; k < 6 && !placed; k++) {
			usleep(1500);
			placed = pose_at(*feed, set.ts_ns, body);
		}
		if (!placed) {
			measured.no_pose++;
			continue;
		}
		const uint8_t *images[kCameras] = {image[0].data(), image[1].data(), image[2].data(), image[3].data()};
		HandState hands[2];
		FrameTimingStats timing;
		if (!engine.process_frame(images, body, set.ts_ns, hands, nullptr, &timing, &error)) {
			if (measured.failed++ == 0) {
				printf("снимок не посчитан: %s\n", error.c_str());
			}
			continue;
		}
		publish(*answer, hands, rig.compute_head_pose(body), set.ts_ns, generation);
		if (trial) {
			measured.add(timing, *answer);
		}
	}

	for (pico_hand &hand : answer->hand) {
		hand.tracked = 0;
	}
	if (trial) {
		measured.print(cameras.missed);
	}
	fflush(stdout);
	_exit(0); // среда DSP не переживает обычного разбора статических объектов
}
