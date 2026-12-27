// SPDX-License-Identifier: Unlicense
// pico-stations [порт] : (шлем) станции Vive в обычных кадрах камер трекинга. Яркие маленькие точки из
// /dev/shm/pico4-slam (только чтение) → лучи и поза головы → тому, кто просит по UDP (драйвер picohands на ПК). Не
// просят — спит. Картинок не хранит и не шлёт, драйвер шлема и показ рук не трогает. Разбор и проверки: src/stations
#define _GNU_SOURCE
#include "mei.h"
#include "pico4_slam_feed.h"
#include "sight_wire.h"
#include <arm_neon.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define W 640
#define H 480
#define LINE_NS 18330.0 // строка OV7251 в этом режиме (1,1 мс = 60 строк)
#define TH 1000         // пятно станции насыщено

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static uint16_t a[H][W];
static uint8_t mark[H][W];
static int stack[W * H];

static int pose_at(const struct pico4_slam_feed *s, int64_t t, struct pico4_slam_feed_pose *o)
{
	const uint64_t w = __atomic_load_n(&s->poses_written, __ATOMIC_ACQUIRE);
	uint64_t lo = w > PICO4_SLAM_FEED_POSES - 64 ? w - PICO4_SLAM_FEED_POSES + 64 : 0, hi = w;
	if (hi - lo < 4 || s->poses[(hi - 1) % PICO4_SLAM_FEED_POSES].ts_ns < t ||
		s->poses[lo % PICO4_SLAM_FEED_POSES].ts_ns > t) {
		return 0;
	}
	while (hi - lo > 1) {
		const uint64_t m = (lo + hi) / 2;
		if (s->poses[m % PICO4_SLAM_FEED_POSES].ts_ns <= t) {
			lo = m;
		} else {
			hi = m;
		}
	}
	const struct pico4_slam_feed_pose p = s->poses[lo % PICO4_SLAM_FEED_POSES],
									  q = s->poses[(lo + 1) % PICO4_SLAM_FEED_POSES];
	if (q.ts_ns <= p.ts_ns || p.ts_ns > t || t - p.ts_ns > 20000000) {
		return 0;
	}
	const double f = (double)(t - p.ts_ns) / (q.ts_ns - p.ts_ns);
	*o = p;
	double d = 0, n = 0;
	for (int i = 0; i < 4; i++) {
		d += p.orientation[i] * q.orientation[i];
	}
	for (int i = 0; i < 4; i++) {
		o->orientation[i] = p.orientation[i] * (1 - f) + (d < 0 ? -1 : 1) * q.orientation[i] * f;
		n += o->orientation[i] * o->orientation[i];
	}
	n = sqrt(n);
	for (int i = 0; i < 4; i++) {
		o->orientation[i] /= n;
	}
	for (int i = 0; i < 3; i++) {
		o->position[i] = p.position[i] * (1 - f) + q.position[i] * f;
	}
	return 1;
}

static void mat(const double q[4], double m[3][3])
{
	const double w = q[0], x = q[1], y = q[2], z = q[3];
	m[0][0] = 1 - 2 * (y * y + z * z);
	m[0][1] = 2 * (x * y - w * z);
	m[0][2] = 2 * (x * z + w * y);
	m[1][0] = 2 * (x * y + w * z);
	m[1][1] = 1 - 2 * (x * x + z * z);
	m[1][2] = 2 * (y * z - w * x);
	m[2][0] = 2 * (x * z - w * y);
	m[2][1] = 2 * (y * z + w * x);
	m[2][2] = 1 - 2 * (x * x + y * y);
}

static void mul(const double a_[3][3], const double b[3][3], double o[3][3])
{
	double r[3][3];
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			r[i][j] = a_[i][0] * b[0][j] + a_[i][1] * b[1][j] + a_[i][2] * b[2][j];
		}
	}
	memcpy(o, r, sizeof r);
}

static void quat(const double m[3][3], float q[4])
{
	const double t = m[0][0] + m[1][1] + m[2][2];
	double w, x, y, z;
	if (t > 0) {
		const double s = sqrt(t + 1) * 2;
		w = s / 4;
		x = (m[2][1] - m[1][2]) / s;
		y = (m[0][2] - m[2][0]) / s;
		z = (m[1][0] - m[0][1]) / s;
	} else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
		const double s = sqrt(1 + m[0][0] - m[1][1] - m[2][2]) * 2;
		w = (m[2][1] - m[1][2]) / s;
		x = s / 4;
		y = (m[0][1] + m[1][0]) / s;
		z = (m[0][2] + m[2][0]) / s;
	} else if (m[1][1] > m[2][2]) {
		const double s = sqrt(1 + m[1][1] - m[0][0] - m[2][2]) * 2;
		w = (m[0][2] - m[2][0]) / s;
		x = (m[0][1] + m[1][0]) / s;
		y = s / 4;
		z = (m[1][2] + m[2][1]) / s;
	} else {
		const double s = sqrt(1 + m[2][2] - m[0][0] - m[1][1]) * 2;
		w = (m[1][0] - m[0][1]) / s;
		x = (m[0][2] + m[2][0]) / s;
		y = (m[1][2] + m[2][1]) / s;
		z = s / 4;
	}
	q[0] = w;
	q[1] = x;
	q[2] = y;
	q[3] = z;
}

static uint64_t room_of(const struct pico4_slam_feed *s)
{
	uint64_t h = 1469598103934665603ull;
	for (int i = 0; i < 40 && s->room_uuid[i]; i++) {
		h = (h ^ (uint8_t)s->room_uuid[i]) * 1099511628211ull;
	}
	return h ^ ((uint64_t)(uint32_t)lround(s->room_yaw * 1e5) << 32) ^ (uint32_t)lround(s->room_t[0] * 1e4) ^
		   ((uint64_t)(uint32_t)lround(s->room_t[2] * 1e4) << 16);
}

// Маленькие насыщенные пятна кадра a: центр по окну с вычетом местного фона
static int dots(struct sight_dot *o, int cap)
{
	int found = 0;
	memset(mark, 0, sizeof mark);
	const uint16x8_t lim = vdupq_n_u16(TH - 1);
	for (int y = 2; y < H - 2; y++) {
		for (int x0 = 0; x0 < W; x0 += 16) {
			if (!vmaxvq_u16(
					vorrq_u16(vcgtq_u16(vld1q_u16(&a[y][x0]), lim), vcgtq_u16(vld1q_u16(&a[y][x0 + 8]), lim)))) {
				continue;
			}
			for (int x = x0 < 2 ? 2 : x0; x < x0 + 16 && x < W - 2; x++) {
				if (!mark[y][x] && a[y][x] >= TH) {
					int sp = 0, cnt = 0, pk = 0, x1 = x, x2 = x, y1 = y, y2 = y;
					double sx = 0, sy = 0, sw = 0;
					stack[sp++] = y * W + x;
					mark[y][x] = 1;
					while (sp) {
						const int p = stack[--sp], oy = p / W, ox = p % W;
						if (++cnt < 400) {
							if (a[oy][ox] > pk) {
								pk = a[oy][ox];
							}
							if (ox < x1) {
								x1 = ox;
							}
							if (ox > x2) {
								x2 = ox;
							}
							if (oy > y2) {
								y2 = oy;
							}
							if (oy < y1) {
								y1 = oy;
							}
						}
						for (int dy = -1; dy < 2; dy++) {
							for (int dx = -1; dx < 2; dx++) {
								const int ny = oy + dy, nx = ox + dx;
								if (ny < 0 || nx < 0 || ny >= H || nx >= W || mark[ny][nx] || a[ny][nx] < TH) {
									continue;
								}
								mark[ny][nx] = 1;
								stack[sp++] = ny * W + nx;
							}
						}
					}
					if (cnt < 2 || cnt > 110 || x2 - x1 > 14 || y2 - y1 > 14) {
						continue;
					}
					const int X1 = x1 - 2 < 0 ? 0 : x1 - 2, X2 = x2 + 2 > W - 1 ? W - 1 : x2 + 2,
							  Y1 = y1 - 2 < 0 ? 0 : y1 - 2, Y2 = y2 + 2 > H - 1 ? H - 1 : y2 + 2;
					double ring = 0;
					int rn = 0;
					for (int yy = Y1 - 2; yy <= Y2 + 2; yy++) {
						for (int xx = X1 - 2; xx <= X2 + 2; xx++) {
							if (yy >= 0 && xx >= 0 && yy < H && xx < W && (yy < Y1 || yy > Y2 || xx < X1 || xx > X2)) {
								ring += a[yy][xx], rn++;
							}
						}
					}
					ring /= rn ? rn : 1;
					for (int yy = Y1; yy <= Y2; yy++) {
						for (int xx = X1; xx <= X2; xx++) {
							const double g = a[yy][xx] - ring;
							if (g <= 0) {
								continue;
							}
							sx += g * xx;
							sy += g * yy;
							sw += g;
						}
					}
					if (sw <= 0) {
						continue;
					}
					o[found] = (struct sight_dot){
						.x = sx / sw, .y = sy / sw, .sum = sw, .size = cnt, .peak = pk, .ring = ring};
					if (++found >= cap) {
						return found;
					}
				}
			}
		}
	}
	return found;
}

// Просьба к драйверу шлема о 50 Гц: свежая метка времени в файле, пропала = камеры сами вернутся к своей частоте
static void rate(int on)
{
	static struct pico4_camera_rate_ask *a_;
	if (!a_) {
		const int f = open(PICO4_CAMERA_RATE_ASK_PATH, O_RDWR | O_CREAT, 0644);
		if (f < 0 || ftruncate(f, sizeof *a_)) {
			return;
		}
		void *m = mmap(NULL, sizeof *a_, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
		close(f);
		if (m == MAP_FAILED) {
			return;
		}
		a_ = m;
	}
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	a_->hz = 50;
	__atomic_store_n(&a_->time_ns, on ? t.tv_sec * 1000000000ll + t.tv_nsec : 0, __ATOMIC_RELEASE);
}

int main(int c, char **v)
{
	struct mei cam[4];
	for (int k = 0; k < 4; k++) {
		char p[96];
		const char *d[2] = {"/var/mnt/vendor/persist/pvr/mav0", "/mnt/vendor/persist/pvr/mav0"};
		cam[k].ok = 0;
		for (int i = 0; i < 2 && !cam[k].ok; i++) {
			snprintf(p, sizeof p, "%s/cam%d/sensor.yaml", d[i], k);
			mei_load(&cam[k], p);
		}
		if (!cam[k].ok) {
			fprintf(stderr, "нет калибровки камеры %d\n", k);
			return 1;
		}
	}
	const int port = c > 1 ? atoi(v[1]) : SIGHT_PORT, u = socket(AF_INET, SOCK_DGRAM, 0);
	struct sockaddr_in me = {.sin_family = AF_INET, .sin_port = htons(port)}, to;
	if (bind(u, (struct sockaddr *)&me, sizeof me)) {
		perror("bind");
		return 1;
	}
	struct stat was = {0};
	const struct pico4_slam_feed *s = NULL;
	double until = 0;
	uint32_t every = 1;
	uint64_t last = 0;
	uint32_t n = 0;
	double fast = 0;
	nice(5);
	static const double AX[3][3] = {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}};
	static uint8_t pack[sizeof(struct sight_head) + SIGHT_DOTS * sizeof(struct sight_dot)];
	struct sight_head *hd = (void *)pack;
	struct sight_dot *dd = (void *)(hd + 1);
	for (;;) {
		const double t = now();
		const int on = t < until;
		struct timeval tv = {on ? 0 : 3600, on ? 4000 : 0};
		setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
		struct sight_ask q;
		struct sockaddr_in from;
		socklen_t fl = sizeof from;
		if (recvfrom(u, &q, sizeof q, 0, (struct sockaddr *)&from, &fl) == sizeof q && q.magic == SIGHT_ASK) {
			to = from;
			until = now() + 2.5;
			if (q.every & SIGHT_FAST) {
				rate(1), fast = now();
			}
			q.every &= ~SIGHT_FAST;
			every = q.every < 1 ? 1 : q.every > 300 ? 300 : q.every;
		}
		if (fast && now() - fast > 2.5) {
			rate(0), fast = 0;
		}
		if (now() >= until) {
			continue;
		}
		struct stat st;
		if (!s || (n++ % 256) == 0) {
			if (stat(PICO4_SLAM_FEED_PATH, &st)) {
				usleep(200000);
				continue;
			}
			if (!s || st.st_ino != was.st_ino) {
				if (s) {
					munmap((void *)s, sizeof *s);
				}
				s = NULL;
				const int f = open(PICO4_SLAM_FEED_PATH, O_RDONLY);
				if (f < 0) {
					continue;
				}
				void *m = mmap(NULL, sizeof *s, PROT_READ, MAP_SHARED, f, 0);
				close(f);
				if (m == MAP_FAILED) {
					continue;
				}
				s = m;
				was = st;
				last = 0;
			}
		}
		if (s->magic != PICO4_SLAM_FEED_MAGIC || s->room_state != 1) {
			usleep(100000);
			continue;
		}
		const uint64_t w = __atomic_load_n(&s->sets_written, __ATOMIC_ACQUIRE);
		if (w == last || (last && w > last && w - last < every)) {
			continue;
		}
		last = w;
		const struct pico4_slam_feed_set *g = &s->sets[(w - 1) % PICO4_SLAM_FEED_SETS];
		const int64_t ts = g->ts_ns;
		int64_t early = INT64_MAX, sof[4];
		double me_ = 1e18;
		uint32_t ln[4];
		for (int k = 0; k < 4; k++) {
			sof[k] = g->sof_ns[k];
			ln[k] = g->exposure_lines[k];
			if (sof[k] < early) {
				early = sof[k];
			}
		}
		for (int k = 0; k < 4; k++) {
			const double m = (double)(sof[k] - early) - ln[k] * LINE_NS / 2;
			if (m < me_) {
				me_ = m;
			}
		}
		double Y[3][3], cy = cos(s->room_yaw), sy = sin(s->room_yaw);
		{
			const double y[3][3] = {{1, 0, 0}, {0, cy, -sy}, {0, sy, cy}};
			mul(AX, y, Y);
		}
		int cnt = 0;
		float speed = 0;
		for (int k = 0; k < 4 && cnt < SIGHT_DOTS; k++) {
			const int64_t tk = ts + (int64_t)((double)(sof[k] - early) - ln[k] * LINE_NS / 2 - me_);
			struct pico4_slam_feed_pose p;
			if (!pose_at(s, tk, &p) || !p.confidence) {
				continue;
			}
			const double sp = 57.29578 * sqrt(p.angular[0] * p.angular[0] + p.angular[1] * p.angular[1] +
											  p.angular[2] * p.angular[2]);
			if (sp > speed) {
				speed = sp;
			}
			if (sp > 100) {
				continue;
			}
			memcpy(a, g->pixels[k], sizeof a);
			if (__atomic_load_n(&s->sets_written, __ATOMIC_ACQUIRE) > w + 2) {
				break;
			}
			const int got = dots(dd + cnt, SIGHT_DOTS - cnt);
			if (!got) {
				continue;
			}
			double B[3][3], M[3][3];
			mat(p.orientation, B);
			mul(Y, B, B);
			mul(B, cam[k].R, M);
			float qc[4];
			quat(M, qc);
			// место камеры: комната = AX * (Rx(yaw) p + t); SteamVR прибавляет 1,6 м высоты (начало отсчёта Monado)
			double P[3], e[3] = {p.position[0], p.position[1], p.position[2]};
			for (int i = 0; i < 3; i++) {
				P[i] = Y[i][0] * e[0] + Y[i][1] * e[1] + Y[i][2] * e[2] + AX[i][0] * s->room_t[0] +
					   AX[i][1] * s->room_t[1] + AX[i][2] * s->room_t[2] + B[i][0] * cam[k].t[0] +
					   B[i][1] * cam[k].t[1] + B[i][2] * cam[k].t[2];
			}
			P[1] += 1.6;
			for (int i = cnt; i < cnt + got; i++) {
				double r[3];
				mei_ray(&cam[k], dd[i].x, dd[i].y, r);
				for (int j = 0; j < 3; j++) {
					dd[i].o[j] = P[j], dd[i].r[j] = r[j];
				}
				for (int j = 0; j < 4; j++) {
					dd[i].q[j] = qc[j];
				}
				dd[i].cam = k;
				dd[i].lines16 = ln[k] / 16 > 255 ? 255 : ln[k] / 16;
			}
			cnt += got;
		}
		*hd = (struct sight_head){SIGHT_DATA, cnt, room_of(s), ts, speed, (uint32_t)w};
		sendto(u, pack, sizeof *hd + cnt * sizeof *dd, 0, (struct sockaddr *)&to, sizeof to);
	}
}
