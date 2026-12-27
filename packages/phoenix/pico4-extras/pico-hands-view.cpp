// SPDX-License-Identifier: Unlicense
// pico-hands-view : показывает руки, которые нашла pico-hands (/dev/shm/pico4-hands), и отдаёт их драйверу SteamVR на
// ПК.
//
// На самом шлеме рука рисуется, пока открыто его меню: стеклянная, на видеоядре (hand.comp), отдельной картинкой
// каждому глазу. Меню закрыто и ПК рук не просит: сети спят. Рука видна, только когда её контроллер лежит неподвижно 2
// с или выключен; взял его в руку, и она сразу исчезла. Между снимками камер место руки предсказывается.
//
// Переключатели панели, по числу в файле: ~/.config/pico4-hands (0 = трекинга рук нет совсем), pico4-hands-always
// (показывать и без меню), pico4-hands-bones (тонкий скелет вместо стеклянной руки).
#include "pico4_overlay.hpp"
#include "pico4_slam_feed.h"
#include "pico_hands.h"
#include "hand_spv.h"
#include "hands_net.h"
#include <netinet/in.h>
#include <sys/socket.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <string>
#include <sys/mman.h>
using namespace pico4_overlay;
static volatile sig_atomic_t stop;

static void on_stop(int)
{
	stop = 1;
}

struct V
{
	float x, y, z;
};

static V operator-(V a, V b)
{
	return {a.x - b.x, a.y - b.y, a.z - b.z};
}

static V operator+(V a, V b)
{
	return {a.x + b.x, a.y + b.y, a.z + b.z};
}

static V operator*(V a, float k)
{
	return {a.x * k, a.y * k, a.z * k};
}

static float len(V a)
{
	return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
}

static V cross(V a, V b)
{
	return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// переключатели панели: pico4-hands-always, pico4-hands-bones
static bool chosen(const char *name)
{
	const char *h = getenv("HOME");
	std::ifstream f(std::string(h ? h : "/home/steamos") + "/.config/" + name);
	int v = 0;
	f >> v;
	return v != 0;
}

static bool wanted()
{
	const char *h = getenv("HOME");
	std::ifstream f(std::string(h ? h : "/home/steamos") + "/.config/pico4-hands");
	int v = 1;
	f >> v;
	return !f || v != 0;
}

constexpr int E = 288; // точек на глаз

struct Params
{
	float j[26][4], eye[2][4], view[4], look[4];
};

// свой набор на каждую накладку: не ждать видеочип
struct Shader
{
	VkPipeline pipe;
	VkPipelineLayout lay;
	VkDescriptorSet set;
	VkBuffer out;
	Params *par;
	VkCommandBuffer cb;
	VkFence fence;
};

static bool shader_create(const Gpu &g, Shader &s)
{
	auto buf = [&](VkDeviceSize n, VkBufferUsageFlags u, void **map) {
		VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		b.size = n;
		b.usage = u;
		VkBuffer r = VK_NULL_HANDLE;
		VkMemoryRequirements q;
		VkDeviceMemory m;
		if (vkCreateBuffer(g.device, &b, nullptr, &r)) {
			return VkBuffer(VK_NULL_HANDLE);
		}
		vkGetBufferMemoryRequirements(g.device, r, &q);
		if (!allocate(g, q,
					  map ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
						  : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
					  &m) ||
			vkBindBufferMemory(g.device, r, m, 0) || (map && vkMapMemory(g.device, m, 0, VK_WHOLE_SIZE, 0, map))) {
			return VkBuffer(VK_NULL_HANDLE);
		}
		return r;
	};
	s.out = buf(2 * E * E * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, nullptr);
	VkBuffer pb = buf(sizeof(Params), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, (void **)&s.par);
	if (!s.out || !pb) {
		return false;
	}
	VkDescriptorSetLayoutBinding b[2] = {
		{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
		{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
	VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	li.bindingCount = 2;
	li.pBindings = b;
	VkDescriptorSetLayout dl;
	if (vkCreateDescriptorSetLayout(g.device, &li, nullptr, &dl)) {
		return false;
	}
	VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pl.setLayoutCount = 1;
	pl.pSetLayouts = &dl;
	if (vkCreatePipelineLayout(g.device, &pl, nullptr, &s.lay)) {
		return false;
	}
	VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	mi.codeSize = sizeof hand_spv;
	mi.pCode = hand_spv;
	VkShaderModule sm;
	if (vkCreateShaderModule(g.device, &mi, nullptr, &sm)) {
		return false;
	}
	VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
	ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	ci.stage.module = sm;
	ci.stage.pName = "main";
	ci.layout = s.lay;
	if (vkCreateComputePipelines(g.device, VK_NULL_HANDLE, 1, &ci, nullptr, &s.pipe)) {
		return false;
	}
	VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
	VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	pi.maxSets = 1;
	pi.poolSizeCount = 1;
	pi.pPoolSizes = &ps;
	VkDescriptorPool pool;
	if (vkCreateDescriptorPool(g.device, &pi, nullptr, &pool)) {
		return false;
	}
	VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	ai.descriptorPool = pool;
	ai.descriptorSetCount = 1;
	ai.pSetLayouts = &dl;
	if (vkAllocateDescriptorSets(g.device, &ai, &s.set)) {
		return false;
	}
	VkDescriptorBufferInfo bi[2] = {{s.out, 0, VK_WHOLE_SIZE}, {pb, 0, VK_WHOLE_SIZE}};
	VkWriteDescriptorSet w[2]{};
	for (int i = 0; i < 2; i++) {
		w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		w[i].dstSet = s.set;
		w[i].dstBinding = i;
		w[i].descriptorCount = 1;
		w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		w[i].pBufferInfo = &bi[i];
	}
	vkUpdateDescriptorSets(g.device, 2, w, 0, nullptr);
	VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cp.queueFamilyIndex = g.family;
	VkCommandPool cpool;
	if (vkCreateCommandPool(g.device, &cp, nullptr, &cpool)) {
		return false;
	}
	VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	ca.commandPool = cpool;
	ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	ca.commandBufferCount = 1;
	VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	fc.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	return !vkAllocateCommandBuffers(g.device, &ca, &s.cb) && !vkCreateFence(g.device, &fc, nullptr, &s.fence);
}

static bool shader_free(const Gpu &g, const Shader &s)
{
	return vkGetFenceStatus(g.device, s.fence) == VK_SUCCESS;
}

static bool shader_draw(const Gpu &g, const Shader &s, Texture &t)
{
	VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	b.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(s.cb, &b);
	vkCmdBindPipeline(s.cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipe);
	vkCmdBindDescriptorSets(s.cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.lay, 0, 1, &s.set, 0, nullptr);
	vkCmdDispatch(s.cb, 2 * E / 8, E / 8, 1);
	VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
					   VK_ACCESS_TRANSFER_READ_BIT};
	vkCmdPipelineBarrier(s.cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
						 nullptr, 0, nullptr);
	image_barrier(s.cb, t.image, t.written ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
				  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
	VkBufferImageCopy c{};
	c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	c.imageExtent = {t.width, t.height, 1};
	vkCmdCopyBufferToImage(s.cb, s.out, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
	image_barrier(s.cb, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
	vkEndCommandBuffer(s.cb);
	VkSubmitInfo q{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	q.commandBufferCount = 1;
	q.pCommandBuffers = &s.cb;
	if (vkResetFences(g.device, 1, &s.fence) || vkQueueSubmit(g.queue, 1, &q, s.fence)) {
		return false;
	}
	t.written = true;
	return true;
}

int main()
{
	signal(SIGTERM, on_stop);
	signal(SIGINT, on_stop);
	Vr v;
	if (int r = vr_open("pico-hands-view", v, &stop, vr::VRApplication_Overlay)) {
		return r == 2 ? 0 : 1;
	}
	const int sf = open(PICO4_SLAM_FEED_PATH, O_RDONLY | O_CLOEXEC);
	const auto *feed =
		sf < 0 ? nullptr
			   : (const pico4_slam_feed *)mmap(nullptr, sizeof(pico4_slam_feed), PROT_READ, MAP_SHARED, sf, 0);
	if (!feed || feed == MAP_FAILED || feed->magic != PICO4_SLAM_FEED_MAGIC) {
		fprintf(stderr, "pico-hands-view: нет трекинга\n");
		return 1;
	}
	Gpu g;
	Shader sh[4]{};
	Texture tx[4];
	vr::VROverlayHandle_t o[4];
	int on[2] = {-1, -1};
	if (!gpu_create(g, v.compositor, "pico-hands-view") || !shader_create(g, sh[0]) || !shader_create(g, sh[1]) ||
		!shader_create(g, sh[2]) || !shader_create(g, sh[3])) {
		fprintf(stderr, "pico-hands-view: нет Vulkan\n");
		return 1;
	}
	for (int k = 0; k < 4; k++) {
		if (!texture_create(g, tx[k], 2 * E, E) ||
			v.overlay->CreateOverlay(("ezframe.hands." + std::to_string(k)).c_str(), "Hands", &o[k]) !=
				vr::VROverlayError_None) {
			return 1;
		}
		v.overlay->SetOverlayFlag(o[k], vr::VROverlayFlags_IsPremultiplied, true);
		v.overlay->SetOverlayFlag(o[k], vr::VROverlayFlags_SideBySide_Parallel, true);
		v.overlay->SetOverlaySortOrder(o[k], 120);
	}
	float ex[2] = {-.032f, .032f};
	for (int e = 0; e < 2; e++) {
		ex[e] = v.system->GetEyeToHeadTransform(e ? vr::Eye_Right : vr::Eye_Left).m[0][3];
	}
	const float hz = v.system->GetFloatTrackedDeviceProperty(0, vr::Prop_DisplayFrequency_Float),
				frame = hz > 40 ? 1 / hz : 1 / 90.f;
	float age = 0;
	V vel[2]{};
	double lagsum = 0;
	// still: с какого времени контроллер лежит
	double still[2] = {-9, -9}, nearby[2] = {-9, -9}, apart[2] = {-1, -1}, holding = -9;
	bool freed[2] = {}; // рука свободна: её видели отдельно от контроллера
	float rest[2][9] = {};
	double spent = 0;
	float peak[2][2] = {};
	int key[2] = {};

	struct Track
	{
		int64_t t = 0, drawn = -1;
		vr::HmdMatrix34_t at{};
		V base{};
		int wait = -1;
		vr::HmdMatrix34_t wm{};
		float wside = 0;
		V wbase{};
		int64_t wt = 0;
		int streak = 0;
		double seen = -9, lost = -9;
		float alpha = 0, set = -1;
		double sent = 0;
		V j[26], v[26];
		bool ok = false;
	} tr[2];

	const uint8_t *keys = nullptr;
	{
		const int f = open(
			(std::string(getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/run/user/1000") + "/pico4-buttons")
				.c_str(),
			O_RDONLY | O_CLOEXEC);
		if (f >= 0) {
			void *m = mmap(nullptr, 16, PROT_READ, MAP_SHARED, f, 0);
			if (m != MAP_FAILED) {
				keys = (const uint8_t *)m;
			}
		}
	}

	struct Past
	{
		int64_t t;
		float m[3][4];
	};

	static Past past[64];
	unsigned pi = 0;
	int64_t seen_ts = 0;
	double prev = 0;
	float ty = 0;
	V tt{};
	int got = 0, odd = 0;
	const pico_hands *h = nullptr;
	double look = 0;
	bool want = true, was = false, ask = false;
	int askf = -1;
	bool asked60 = false;
	int shown[2] = {};
	double said = now_s();
	int frames = 0, drawn = 0, swaps = 0;
	auto hide = [&](int k) {
		tr[k].ok = false;
		tr[k].wait = -1;
		tr[k].streak = 0;
		tr[k].alpha = 0;
		vel[k] = V{};
		if (on[k] >= 0) {
			v.overlay->HideOverlay(o[k]);
			on[k] = -1;
		}
	};
	const int net = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	{
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_port = htons(HANDS_PORT);
		if (net >= 0 && bind(net, (sockaddr *)&a, sizeof a)) {
			fprintf(stderr, "pico-hands-view: порт %d занят\n", HANDS_PORT);
		}
	}
	sockaddr_in pc{};
	double heard = -9, fresh = -9;
	bool always = false, bones = false;
	int64_t sent_ts = 0;
	uint32_t sent_n = 0;
	while (!stop) {
		vr::VREvent_t ev;
		while (v.system->PollNextEvent(&ev, sizeof ev)) {
			if (ev.eventType == vr::VREvent_Quit) {
				stop = 1;
			}
		}
		const double n = now_s();
		{
			vr::TrackedDevicePose_t z;
			v.system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0, &z, 1);
			if (z.bPoseIsValid) {
				timespec t;
				clock_gettime(CLOCK_MONOTONIC, &t);
				Past &q = past[pi++ % 64];
				q.t = t.tv_sec * 1000000000ll + t.tv_nsec;
				memcpy(q.m, z.mDeviceToAbsoluteTracking.m, sizeof q.m);
			}
		}
		const bool menu = v.overlay->IsDashboardVisible();
		// ПК просит руки (драйвер SteamVR «picohands»): считать и слать, рисовать всё равно только в меню
		{
			hands_hello q;
			sockaddr_in f{};
			socklen_t fl = sizeof f;
			while (net >= 0 && recvfrom(net, &q, sizeof q, MSG_DONTWAIT, (sockaddr *)&f, &fl) == (ssize_t)sizeof q) {
				if (q.magic == HANDS_HELLO) {
					if (n - heard > 3) {
						printf("ПК просит руки\n");
					}
					heard = n;
					pc = f;
				}
				fl = sizeof f;
			}
		}
		const bool send = n - heard < 3, lies = n - still[0] > 2 || n - still[1] > 2;
		{
			static double at = -9;
			if (n - at > 1) {
				at = n;
				always = chosen("pico4-hands-always");
				bones = chosen("pico4-hands-bones");
			}
		}
		const bool show = menu || always, active = menu || ((send || always) && lies);
		if (menu != was) {
			was = menu;
			for (double &x : still) {
				x = std::min(x, n - 1.2);
			}
		}
		if (n - look > (active != ask ? 0 : 1)) {
			look = n;
			ask = active;
			want = wanted();
			if (askf < 0) {
				askf = open(PICO_HANDS_ASK, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
			}
			if (askf >= 0) {
				timespec z;
				clock_gettime(CLOCK_MONOTONIC, &z);
				const int64_t a = active && want ? z.tv_sec * 1000000000ll + z.tv_nsec : 0;
				if (pwrite(askf, &a, 8, 0) != 8) {
				}
			}
			// сети перезапустились: файл мог смениться
			if (h && active && n - fresh > 1.5) {
				munmap((void *)h, sizeof(pico_hands));
				h = nullptr;
			}
			if (!h) {
				const int f = open(PICO_HANDS_PATH, O_RDONLY | O_CLOEXEC);
				if (f >= 0) {
					auto *m = (const pico_hands *)mmap(nullptr, sizeof(pico_hands), PROT_READ, MAP_SHARED, f, 0);
					close(f);
					if (m != MAP_FAILED && m->magic == PICO_HANDS_MAGIC) {
						h = m;
					}
				}
			}
		}
		pico_hands d{};
		bool ok = false;
		if (h && want && active) {
			for (int k = 0; k < 4 && !ok; k++) {
				const uint32_t a = __atomic_load_n(&h->seq, __ATOMIC_ACQUIRE);
				if (a & 1) {
					continue;
				}
				memcpy(&d, h, sizeof d);
				__atomic_thread_fence(__ATOMIC_ACQUIRE);
				ok = __atomic_load_n(&h->seq, __ATOMIC_ACQUIRE) == a;
			}
		}
		timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		if (ok) {
			ok = t.tv_sec * 1000000000ll + t.tv_nsec - d.ts_ns < 200000000;
		}
		vr::TrackedDevicePose_t p[vr::k_unMaxTrackedDeviceCount];
		v.system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, .011f, p,
												  vr::k_unMaxTrackedDeviceCount);
		// контроллер этой руки: движется, вертится или нажат = он в руке
		for (int k = 0; k < 2; k++) {
			const uint32_t ct = v.system->GetTrackedDeviceIndexForControllerRole(
				k ? vr::TrackedControllerRole_RightHand : vr::TrackedControllerRole_LeftHand);
			if (ct < vr::k_unMaxTrackedDeviceCount && p[ct].bDeviceIsConnected && p[ct].bPoseIsValid) {
				const auto &a = p[ct].vVelocity.v, &w = p[ct].vAngularVelocity.v;
				peak[k][0] = std::max(peak[k][0], std::hypot(a[0], a[1], a[2]));
				peak[k][1] = std::max(peak[k][1], std::hypot(w[0], w[1], w[2]));
				if (keys) {
					key[k] |= keys[k];
				}
				const auto &cm = p[ct].mDeviceToAbsoluteTracking.m;
				const bool lying = n - still[k] > 2;
				float dot = 0;
				for (int i = 0; i < 9; i++) {
					dot += cm[i / 3][i % 3] * rest[k][i];
				}
				// лежит на диване: вздрагивает от взмахов, но не поворачивается
				const bool turned = dot < 1 + 2 * std::cos(5 * .0174533f);
				if (!lying) {
					for (int i = 0; i < 9; i++) {
						rest[k][i] = cm[i / 3][i % 3];
					}
				}
				if (lying && turned) {
					printf("рука %d: взят контроллер, повёрнут\n", k);
				}
				// Судим по вращению: лежащий выдаёт ложную скорость до 0,4 м/с, а вращение не больше 0,02.
				// Бит 0x40 не кнопка, у правого он горит всегда.
				if ((lying ? turned : std::hypot(w[0], w[1], w[2]) > .12f) ||
					(keys && (__atomic_load_n(&keys[k], __ATOMIC_RELAXED) & 0xBF))) {
					still[k] = n;
				}
			}
		}
		for (int k = 0; k < 2; k++) {
			if (n - still[k] <= 2) {
				freed[k] = false;
				apart[k] = -1;
			}
		}
		// Оба контроллера лежат: просить у драйвера все снимки. Взял контроллер: камеры сразу снова видят его огоньки
		{
			static int f60 = -1;
			static double at = 0;
			const bool full = active && want && n - still[0] > 2 && n - still[1] > 2 && n - holding > .5;
			if (n - at > .1 || full != asked60) {
				at = n;
				if (f60 < 0) {
					f60 = open(PICO4_HAND_ASK_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
				}
				timespec z;
				clock_gettime(CLOCK_MONOTONIC, &z);
				// обычно около 3 мс: резкие пальцы на взмахе
				static const uint32_t lines = [] {
					const char *h = getenv("HOME");
					std::string q = std::string(h ? h : "/home/steamos") + "/.config/pico4-hands-lines";
					unsigned v = 160;
					if (FILE *f = fopen(q.c_str(), "r")) {
						if (fscanf(f, "%u", &v) != 1) {
							v = 160;
						}
						fclose(f);
					}
					return (uint32_t)v;
				}();
				const pico4_hand_ask a{full ? z.tv_sec * 1000000000ll + z.tv_nsec : 0, lines, 0};
				if (f60 >= 0 && pwrite(f60, &a, sizeof a, 0) != sizeof a) {
				}
				asked60 = full;
			}
		}
		if (ok) {
			fresh = n;
		}
		if (!ok) {
			hide(0);
			hide(1);
			usleep(active && want && h ? 8000 : 60000);
			continue;
		}
		// мир движка → сырые оси SteamVR: у обоих вертикаль общая, разница = поворот вокруг неё и сдвиг. Берём из
		// положения головы в обоих мирах в момент снимка и сглаживаем: комната и её сдвиги не важны
		if (d.ts_ns != seen_ts) {
			seen_ts = d.ts_ns;
			const Past *x = nullptr, *y = nullptr;
			for (int k = 0; k < 64; k++) {
				const Past &q = past[k];
				if (!q.t) {
					continue;
				}
				if (q.t <= d.ts_ns && (!x || q.t > x->t)) {
					x = &q;
				}
				if (q.t > d.ts_ns && (!y || q.t < y->t)) {
					y = &q;
				}
			}
			if (x && y && y->t - x->t < 60000000) {
				const float u = (float)(d.ts_ns - x->t) / (y->t - x->t);
				float m[3][4];
				for (int i = 0; i < 3; i++) {
					for (int j = 0; j < 4; j++) {
						m[i][j] = x->m[i][j] * (1 - u) + y->m[i][j] * u;
					}
				}
				float R[3][3] = {};
				for (int i = 0; i < 3; i++) {
					for (int j = 0; j < 3; j++) {
						for (int k = 0; k < 3; k++) {
							R[i][j] += m[i][k] * d.head[k * 4 + j];
						}
					}
				}
				const float yaw = std::atan2(R[0][2] - R[2][0], R[0][0] + R[2][2]), c = std::cos(yaw),
							s = std::sin(yaw);
				const float *h3 = d.head + 12;
				const V t{m[0][3] - (c * h3[0] + s * h3[2]), m[1][3] - h3[1], m[2][3] - (-s * h3[0] + c * h3[2])};
				const float dy = std::remainder(yaw - ty, 2 * (float)M_PI);
				if (!got || len(t - tt) > .15f || std::fabs(dy) > .12f) {
					if (++odd > 3 || !got) {
						ty = yaw;
						tt = t;
						got = 1;
						odd = 0;
					}
				} else {
					odd = 0;
					const float k = std::max(.02f, 1.f / ++got);
					ty += dy * k;
					tt = tt + (t - tt) * k;
				}
			}
		}
		if (!got) {
			usleep(4000);
			continue;
		}
		const float yc = std::cos(ty), ys = std::sin(ty);
		auto to = [&](const float *p) {
			return V{yc * p[0] + ys * p[2] + tt.x, p[1] + tt.y, -ys * p[0] + yc * p[2] + tt.z};
		};
		if (!p[0].bPoseIsValid) {
			usleep(8000);
			continue;
		}
		float since = 0;
		uint64_t fc = 0;
		v.system->GetTimeSinceLastVsync(&since, &fc);
		const float to_vsync = frame - std::fmod(std::max(0.f, since), frame);
		const auto &hm = p[0].mDeviceToAbsoluteTracking.m;
		const V me{hm[0][3], hm[1][3], hm[2][3]}, right{hm[0][0], hm[1][0], hm[2][0]};
		if (send && d.ts_ns != sent_ts) {
			sent_ts = d.ts_ns;
			hands_packet m{};
			m.magic = HANDS_MAGIC;
			m.seq = ++sent_n;
			vr::TrackedDevicePose_t z;
			v.system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseRawAndUncalibrated, 0, &z, 1);
			if (z.bPoseIsValid) {
				memcpy(m.head, z.mDeviceToAbsoluteTracking.m, sizeof m.head);
				m.head_speed = std::hypot(z.vAngularVelocity.v[0], z.vAngularVelocity.v[1], z.vAngularVelocity.v[2]);
				const float hy = std::sin(ty / 2), hw = std::cos(ty / 2);
				for (int k = 0; k < 2; k++) {
					const auto &q = d.hand[k];
					auto &r = m.hand[k];
					r.tracked = q.tracked != 0;
					r.idle = freed[k] && n - still[k] > 2;
					r.pinching = q.pinching != 0;
					r.pinch = q.pinch;
					r.scale = q.scale;
					for (int i = 0; i < 26; i++) {
						const V x = to(q.joint[i]);
						memcpy(r.j[i].p, &x, 12);
						const float *a = q.joint[i] + 3;
						const float w[4] = {hw * a[0] + hy * a[2], hw * a[1] + hy * a[3], hw * a[2] - hy * a[0],
											hw * a[3] - hy * a[1]};
						for (int c = 0; c < 4; c++) {
							r.j[i].q[c] = (int16_t)std::lround(std::clamp(w[c], -1.f, 1.f) * 32767);
						}
					}
				}
				timespec c;
				clock_gettime(CLOCK_MONOTONIC, &c);
				m.age_us = (c.tv_sec * 1000000000ll + c.tv_nsec - d.ts_ns) / 1000;
				sendto(net, &m, sizeof m, MSG_DONTWAIT, (sockaddr *)&pc, sizeof pc);
			}
		}
		for (int k = 0; k < 2; k++) {
			const auto &q = d.hand[k];
			bool close = false;
			if (q.tracked) {
				for (uint32_t i = 1; i < vr::k_unMaxTrackedDeviceCount; i++) {
					if (p[i].bDeviceIsConnected && p[i].bPoseIsValid &&
						v.system->GetTrackedDeviceClass(i) == vr::TrackedDeviceClass_Controller &&
						len(V{p[i].mDeviceToAbsoluteTracking.m[0][3], p[i].mDeviceToAbsoluteTracking.m[1][3],
							  p[i].mDeviceToAbsoluteTracking.m[2][3]} -
							to(q.joint[0])) < .16f) {
						close = true;
					}
				}
			}
			// замер с контроллером в руке: рука рядом с ним, не показывать
			if (!freed[k] && n - still[k] > 2) {
				if (!q.tracked || close) {
					apart[k] = -1;
					if (close) {
						holding = n;
					}
				} else if (apart[k] < 0) {
					apart[k] = n;
				} else if (n - apart[k] > .35) {
					freed[k] = true;
				}
			}
			if (!close) {
				nearby[k] = n;
			}
			// контроллер у самой ладони: он в руке, даже если замер
			if (close && freed[k] && (n - still[k] <= 2 || n - nearby[k] > .7)) {
				if (n - still[k] > 2) {
					printf("рука %d: контроллер у ладони\n", k);
				}
				still[k] = n;
			}
			if (!freed[k] || n - still[k] < 2 || !show) {
				hide(k);
				continue;
			}
			Track &T = tr[k];
			auto shade = [&](float want, float step) {
				T.alpha += std::clamp(want - T.alpha, -step, step);
				if (std::fabs(T.alpha - T.set) > .02f) {
					v.overlay->SetOverlayAlpha(o[k], T.alpha);
					T.set = T.alpha;
				}
			};
			const float dt3 = std::min(.05f, (float)(n - prev));
			// потерялась на миг: стоит на месте и тает, а не мигает
			if (!q.tracked) {
				T.streak = 0;
				if (on[k] < 0 || n - T.seen > .4) {
					hide(k);
					T.alpha = 0;
					continue;
				}
				if (n - T.seen > .12) {
					shade(0, dt3 / .25f);
				}
				T.ok = false;
				T.wait = -1;
				continue;
			}
			if (d.ts_ns != T.t) {
				T.streak++;
			}
			// Новая рука показывается с четвёртого снимка подряд, а та, что только что была, сразу.
			const bool back = n - T.lost < 1.5;
			T.seen = T.lost = n;
			if (on[k] < 0 && T.streak < (back ? 1 : 4)) {
				T.t = d.ts_ns;
				T.ok = false;
				continue;
			}
			shade(1, dt3 / .12f);
			shown[k]++;
			if (d.ts_ns != T.t) {
				const double dt = (d.ts_ns - T.t) / 1e9;
				for (int i = 0; i < 26; i++) {
					const V x = to(q.joint[i]);
					T.v[i] = T.ok && dt > .005 && dt < .12 ? (x - T.j[i]) * (float)(1 / dt) : V{};
					T.j[i] = x;
				}
				V nv = T.v[0];
				T.v[0] = T.ok ? nv * .65f + vel[k] * .35f : V{};
				vel[k] = T.v[0];
				T.t = d.ts_ns;
				T.ok = true;
				const float age1 = std::clamp((t.tv_sec * 1000000000ll + t.tv_nsec - d.ts_ns) / 1e9f, 0.f, .1f);
				age = age ? age + (age1 - age) * .05f : age1;
			}
			const float ahead = std::clamp(
				(t.tv_sec * 1000000000ll + t.tv_nsec - d.ts_ns) / 1e9f + to_vsync - age - .5f * frame, 0.f, .030f);
			// Вся рука идёт одним сдвигом, как ладонь: по суставам отдельно пальцы растягивались. Скорость полная,
			// место на момент показа кадра. Вперёд рука не обгоняет: отсчёт идёт от обычного возраста снимка.
			V j[26], c{};
			const V go = T.v[0] * (ahead * std::clamp((len(T.v[0]) - .05f) / .25f, 0.f, 1.f));
			for (int i = 0; i < 26; i++) {
				j[i] = T.j[i] + go;
				c = c + j[i] * (1 / 26.f);
			}
			const int slot = 2 * k + (on[k] == 2 * k), old = on[k];
			const V here = j[0];
			auto shifted = [&](vr::HmdMatrix34_t m, V base) {
				const V d3 = here - base;
				for (int i = 0; i < 3; i++) {
					m.m[i][3] += (&d3.x)[i];
				}
				return m;
			};
			if (T.wait >= 0 && shader_free(g, sh[T.wait])) {
				const int w = T.wait;
				vr::VRVulkanTextureData_t vd = vulkan_data(g, tx[w]);
				vr::Texture_t vt{&vd, vr::TextureType_Vulkan, vr::ColorSpace_Auto};
				const auto m = shifted(T.wm, T.wbase);
				v.overlay->SetOverlayTexture(o[k], &vt);
				v.overlay->SetOverlayWidthInMeters(o[k], T.wside);
				v.overlay->SetOverlayTransformAbsolute(o[k], vr::TrackingUniverseRawAndUncalibrated, &m);
				if (old < 0) {
					v.overlay->ShowOverlay(o[k]);
				}
				// Накладка одна: при обмене двух на кадр были видны обе или ни одной, и рука мигала.
				on[k] = w;
				T.at = T.wm;
				T.base = T.wbase;
				T.wait = -1;
				lagsum += n - T.sent;
				swaps++;
				continue;
			}
			// тот же снимок: только плавно сдвинуть
			if (T.wait >= 0 || T.t == T.drawn) {
				if (on[k] < 0) {
					continue;
				}
				const auto m = shifted(T.at, T.base);
				v.overlay->SetOverlayTransformAbsolute(o[k], vr::TrackingUniverseRawAndUncalibrated, &m);
				continue;
			}
			V z = me - c;
			const float lz = len(z);
			if (lz < .05f) {
				hide(k);
				continue;
			}
			z = z * (1 / lz);
			V x = cross(V{0, 1, 0}, z);
			float lx = len(x);
			if (lx < .05f) {
				x = right;
				lx = len(x);
			}
			x = x * (1 / lx);
			const V y = cross(z, x);
			auto dot = [](V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
			const double w0 = now_s();
			if (!shader_free(g, sh[slot])) {
				continue;
			}
			Params &P = *sh[slot].par;
			float ext = .08f, rad = 0;
			for (int i = 0; i < 26; i++) {
				const V r = j[i] - c;
				P.j[i][0] = dot(r, x);
				P.j[i][1] = dot(r, y);
				P.j[i][2] = dot(r, z);
				rad = std::max(rad, len(r));
			}
			const float s3 = std::clamp(q.scale, .7f, 1.3f);
			for (int e = 0; e < 2; e++) {
				const V eye = me + right * ex[e] - c;
				P.eye[e][0] = dot(eye, x);
				P.eye[e][1] = dot(eye, y);
				P.eye[e][2] = dot(eye, z);
				for (int i = 0; i < 26; i++) {
					const float u = std::clamp(P.eye[e][2] / std::max(.03f, P.eye[e][2] - P.j[i][2]), .4f, 3.f);
					for (int a = 0; a < 2; a++) {
						ext = std::max(ext, std::fabs(P.eye[e][a] + (P.j[i][a] - P.eye[e][a]) * u) + .02f * u);
					}
				}
			}
			const float side = 2 * std::min(ext + (P.j[1][1] < 0 ? .012f : .012f), .45f);
			P.view[0] = side;
			P.view[1] = E;
			P.view[2] = rad + .045f;
			P.view[3] = s3;
			P.look[0] = q.pinch;
			P.look[1] = bones;
			if (!shader_free(g, sh[slot])) {
				continue;
			}
			if (!shader_draw(g, sh[slot], tx[slot])) {
				hide(k);
				continue;
			}
			vr::HmdMatrix34_t m = {{{x.x, y.x, z.x, c.x}, {x.y, y.y, z.y, c.y}, {x.z, y.z, z.z, c.z}}};
			T.wait = slot;
			T.wm = m;
			T.wside = side;
			T.wbase = j[0];
			T.sent = n;
			T.drawn = T.t;
			spent += now_s() - w0;
			drawn++;
		}
		prev = n;
		frames++;
		if (n - said > 5) {
			fprintf(stderr,
					"pico-hands-view: %.0f раз/с, рисунков %.0f/с, %.1f мс, готов через %.1f мс, возраст снимка %.0f "
					"мс, левая %d, правая %d, поворот %.1f°, сдвиг %.2f %.2f %.2f | контроллеры: скорость %.2f %.2f "
					"м/с, вращение %.2f %.2f, кнопки %02x %02x\n",
					frames / (n - said), drawn / (n - said), drawn ? 1000 * spent / drawn : 0.,
					swaps ? 1000 * lagsum / swaps : 0., age * 1000, shown[0], shown[1], ty * 57.3, tt.x, tt.y, tt.z,
					peak[0][0], peak[1][0], peak[0][1], peak[1][1], key[0], key[1]);
			memset(peak, 0, sizeof peak);
			key[0] = key[1] = 0;
			said = n;
			frames = shown[0] = shown[1] = 0;
			spent = 0;
			drawn = 0;
			lagsum = 0;
			swaps = 0;
		}
		usleep(2500);
	}
	if (askf >= 0) {
		const int64_t a = 0;
		if (pwrite(askf, &a, 8, 0) != 8) {
		}
	}
	for (auto id : o) {
		v.overlay->DestroyOverlay(id);
	}
	v.shutdown();
	return 0;
}
