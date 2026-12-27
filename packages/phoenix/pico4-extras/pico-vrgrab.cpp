// SPDX-License-Identifier: Unlicense
#include <algorithm>
// pico-vrgrab Ш В К/С [полуугол_гор°] [глаз 0|1] : картинка с выхода на панели (KMS), выпрямленная от искажения линз,
// NV12 в stdout с постоянной частотой. Нужна CAP_SYS_ADMIN (drmModeGetFB2). Конец: SIGINT/SIGTERM или закрытый stdout.
#include <vulkan/vulkan.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "pico4_lens.h"
#include "vrgrab_spv.h"
static volatile sig_atomic_t stop;

static void on_stop(int)
{
	stop = 1;
}

#define DIE(...)                                                                                                       \
	do {                                                                                                               \
		fprintf(stderr, "vrgrab: " __VA_ARGS__);                                                                       \
		fputc('\n', stderr);                                                                                           \
		exit(1);                                                                                                       \
	} while (0)
#define VK(x)                                                                                                          \
	do {                                                                                                               \
		VkResult r_ = (x);                                                                                             \
		if (r_ != VK_SUCCESS)                                                                                          \
			DIE("%s = %d", #x, r_);                                                                                    \
	} while (0)

static std::string text(const std::string &p)
{
	std::string s;
	FILE *f = fopen(p.c_str(), "rb");
	if (!f) {
		return s;
	}
	char b[4096];
	size_t n;
	while ((n = fread(b, 1, sizeof b, f))) {
		s.append(b, n);
	}
	fclose(f);
	return s;
}

static VkPhysicalDevice pd;
static VkDevice dev;
static uint32_t fam;

static uint32_t mem(uint32_t bits, VkMemoryPropertyFlags f)
{
	VkPhysicalDeviceMemoryProperties m;
	vkGetPhysicalDeviceMemoryProperties(pd, &m);
	for (uint32_t i = 0; i < m.memoryTypeCount; i++) {
		if ((bits >> i & 1) && (m.memoryTypes[i].propertyFlags & f) == f) {
			return i;
		}
	}
	return UINT32_MAX;
}

struct Buf
{
	VkBuffer b;
	VkDeviceMemory m;
	void *p;
};

static Buf buffer(size_t n, bool cached)
{
	Buf r;
	VkBufferCreateInfo c{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	c.size = n;
	c.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	VK(vkCreateBuffer(dev, &c, 0, &r.b));
	VkMemoryRequirements q;
	vkGetBufferMemoryRequirements(dev, r.b, &q);
	uint32_t t =
		cached ? mem(q.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
										   VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
			   : UINT32_MAX;
	if (t == UINT32_MAX) {
		t = mem(q.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	}
	VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	a.allocationSize = q.size;
	a.memoryTypeIndex = t;
	VK(vkAllocateMemory(dev, &a, 0, &r.m));
	VK(vkBindBufferMemory(dev, r.b, r.m, 0));
	VK(vkMapMemory(dev, r.m, 0, VK_WHOLE_SIZE, 0, &r.p));
	return r;
}

struct Img
{
	VkImage i;
	VkDeviceMemory m;
	VkImageView v;
	VkDescriptorSet s;
};

constexpr uint32_t STRIPS = 6;

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--rate")) {
		int f = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
		if (f < 0) {
			return 1;
		}
		drmDropMaster(f);
		drmModeRes *r = drmModeGetResources(f);
		int hz = 0;
		for (int i = 0; r && i < r->count_crtcs; i++) {
			drmModeCrtc *c = drmModeGetCrtc(f, r->crtcs[i]);
			if (c && c->mode_valid && c->mode.hdisplay == 4320) {
				hz = c->mode.vrefresh;
			}
			drmModeFreeCrtc(c);
		}
		printf("%d\n", hz >= 60 ? hz / 2 : 36);
		return 0;
	}
	if (argc < 4) {
		return 2;
	}
	const uint32_t W = atoi(argv[1]), H = atoi(argv[2]), FPS = atoi(argv[3]);
	const double half = (argc > 4 ? atof(argv[4]) : 45) * M_PI / 180;
	const int eye = argc > 5 ? atoi(argv[5]) : 0;
	if (W % 32 || H % 2 || !FPS) {
		DIE("размер");
	}
	signal(SIGINT, on_stop);
	signal(SIGTERM, on_stop);
	signal(SIGPIPE, SIG_IGN);
	// линзы, как у driver_monado
	const char *cd = getenv("PICO4_CALIBRATION_DIR");
	std::string D = cd ? cd : "/usr/share/qcom/pico4/calibration";
	const std::string fa = text(D + "/pvr/OpticalCalibrationData.json"),
					  ta = text(D + "/pxrconfig/SDK_Lens_Distortion_MatchConfigFile.txt"),
					  co = text(D + "/pxrconfig/SDK_Lens_ConfigFile.txt");
	pico4_lens lens[2];
	pico4_lens_loaded ld;
	if (!pico4_lens_load(fa.c_str(), ta.c_str(), co.c_str(), lens, &ld)) {
		DIE("нет профиля линз");
	}
	pico4_lens_ca ca{};
	int fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		DIE("card0: %s", strerror(errno));
	}
	drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
	drmDropMaster(fd);
	VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	ai.apiVersion = VK_API_VERSION_1_3;
	ai.pApplicationName = "pico-vrgrab";
	VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	ii.pApplicationInfo = &ai;
	VkInstance in;
	VK(vkCreateInstance(&ii, 0, &in));
	uint32_t n = 8;
	VkPhysicalDevice ps[8];
	vkEnumeratePhysicalDevices(in, &n, ps);
	pd = VK_NULL_HANDLE;
	for (uint32_t i = 0; i < n; i++) {
		VkPhysicalDeviceProperties p;
		vkGetPhysicalDeviceProperties(ps[i], &p);
		if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
			pd = ps[i];
		}
	}
	if (!pd) {
		DIE("нет GPU");
	}
	fam = 0;
	float pr = 1;
	VkDeviceQueueGlobalPriorityCreateInfoKHR gp{VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR, 0,
												VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR};
	VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, &gp};
	qc.queueFamilyIndex = fam;
	qc.queueCount = 1;
	qc.pQueuePriorities = &pr;
	const char *ex[] = {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf",
						"VK_EXT_image_drm_format_modifier", "VK_EXT_queue_family_foreign", "VK_KHR_global_priority"};
	VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	dc.queueCreateInfoCount = 1;
	dc.pQueueCreateInfos = &qc;
	dc.enabledExtensionCount = 5;
	dc.ppEnabledExtensionNames = ex;
	if (vkCreateDevice(pd, &dc, 0, &dev) != VK_SUCCESS) {
		fprintf(stderr, "vrgrab: без высокого приоритета\n");
		qc.pNext = 0;
		dc.enabledExtensionCount = 4;
		VK(vkCreateDevice(pd, &dc, 0, &dev));
	}
	VkQueue q;
	vkGetDeviceQueue(dev, fam, 0, &q);
	auto fdp = (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(dev, "vkGetMemoryFdPropertiesKHR");
	// апскейл вывода: глаза лежат рядом в углу кадра
	const size_t N = (size_t)W * H * 3 / 2;
	const uint32_t eyesN = eye == 2 ? 2 : 1, ew = W / eyesN, GW = ew / 16 + 2, GH = H / 16 + 2;
	Buf lut = buffer((size_t)GW * GH * 8 * eyesN, false), out = buffer(N, true);
	float *l = (float *)lut.p;
	double sf = 1, eyes = 0;
	{
		const char *xd = getenv("XDG_RUNTIME_DIR");
		unsigned px = 0, full = 0, off = 0;
		if (sscanf(text(std::string(xd ? xd : "/run/user/1000") + "/pico4-scanout-active").c_str(), "%u %u %u", &px,
				   &full, &off) >= 2 &&
			px && px < full) {
			sf = (double)px / full;
			eyes = (double)off / full / 2;
		}
	}

	// обратная линза по сетке 16 px, между узлами линейно (бисекция на 2 млн точек заняла бы секунды). Глаз 2 = оба
	// рядом, каждый в своей половине
	for (uint32_t n = 0; n < eyesN; n++) {
		const int e = eye == 2 ? (int)n : eye;
		const double ex = tan(half), ey = ex * H / ew;
		for (uint32_t j = 0; j < GH; j++) {
			for (uint32_t i = 0; i < GW; i++) {
				double a = 0, b = 0;
				const bool ok = pico4_lens_inverse(&lens[e], &ca, 1, ((i * 16 + .5) / ew * 2 - 1) * ex,
												   ((j * 16 + .5) / H * 2 - 1) * ey, &a, &b);
				float *q = l + ((size_t)(n * GH + j) * GW + i) * 2;
				q[0] = ok ? (float)(a / PICO4_LENS_EYE_M + .5) : -1e9f;
				q[1] = ok ? (float)(b / PICO4_LENS_EYE_M + .5) : 0;
			}
		}
	}
	// за кругом линзы (52°, сетка завода) вместо черноты и обрывков соседнего глаза: размытое притушенное продолжение
	// картинки. Только для записи: снимкам и замерам (ONCE, EACH) нужен кадр как есть. VRGRAB_FILL=0 выключает
	const char *fe = getenv("VRGRAB_FILL");
	const bool fill = eye != 2 && !getenv("VRGRAB_ONCE") && !getenv("VRGRAB_EACH") && !(fe && !strcmp(fe, "0"));
	constexpr uint32_t BW = 48, BH = 27;
	Buf glow = buffer(BW * BH * 16, false);
	const double tx = tan(half), ty = tx * H / ew, R0 = tan(50.9 * M_PI / 180), R1 = tan(51.6 * M_PI / 180);

	struct Spot
	{
		uint32_t y, c, cell;
	};

	std::vector<Spot> spots;
	std::vector<float> gs3(BW * BH * 3, .5f), dim(BW * BH);
	bool lit = false;
	for (uint32_t k = 0; k < BW * BH; k++) {
		gs3[k * 3] = 16 / 255.f;
		float *b = (float *)glow.p + k * 4;
		b[0] = 16 / 255.f;
		b[1] = b[2] = 128 / 255.f;
		b[3] = 0;
		const double rr = hypot(((k % BW + .5) / BW * 2 - 1) * tx, ((k / BW + .5) / BH * 2 - 1) * ty);
		dim[k] = (float)std::clamp(.55 - .30 * (rr - R1) / (hypot(tx, ty) - R1), .25, .55);
	}
	if (fill) {
		for (uint32_t y = 4; y < H; y += 8) {
			for (uint32_t x = 4; x < W; x += 8) {
				if (hypot(((x + .5) / W * 2 - 1) * tx, ((y + .5) / H * 2 - 1) * ty) < R0 * .985) {
					spots.push_back({y * W + x, W * H + y / 2 * W + x / 2 * 2, y * BH / H * BW + x * BW / W});
				}
			}
		}
	}
	auto shine = [&] { // ~14 тыс. точек прошлого кадра -> сетка 48x27 -> размытие с учётом только видимых клеток (так
					   // цвет растекается наружу) -> плавно во времени
		static std::vector<float> a(BW * BH * 4), t(BW * BH * 4);
		std::fill(a.begin(), a.end(), 0.f);
		const uint8_t *o = (const uint8_t *)out.p;
		for (auto &s : spots) {
			float *q = &a[s.cell * 4];
			q[0] += o[s.y];
			q[1] += o[s.c];
			q[2] += o[s.c + 1];
			q[3] += 1;
		}
		constexpr int R = 18;
		static float K[R + 1];
		if (K[0] == 0) {
			for (int i = 0; i <= R; i++) {
				K[i] = expf(-i * i / (2 * 3.f * 3.f)) + 1e-4f;
			}
		}
		for (int y = 0; y < (int)BH; y++) {
			for (int x = 0; x < (int)BW; x++) {
				for (int c = 0; c < 4; c++) {
					float v = 0;
					for (int i = std::max(0, x - R); i <= std::min((int)BW - 1, x + R); i++) {
						v += a[(y * BW + i) * 4 + c] * K[abs(i - x)];
					}
					t[(y * BW + x) * 4 + c] = v;
				}
			}
		}
		for (int y = 0; y < (int)BH; y++) {
			for (int x = 0; x < (int)BW; x++) {
				float v[4] = {};
				for (int i = std::max(0, y - R); i <= std::min((int)BH - 1, y + R); i++) {
					for (int c = 0; c < 4; c++) {
						v[c] += t[(i * BW + x) * 4 + c] * K[abs(i - y)];
					}
				}
				const uint32_t k = y * BW + x;
				if (v[3] <= 0) {
					continue;
				}
				const float d = dim[k], n[3] = {16 / 255.f + (v[0] / v[3] - 16) / 255 * d,
												128 / 255.f + (v[1] / v[3] - 128) / 255 * d,
												128 / 255.f + (v[2] / v[3] - 128) / 255 * d};
				for (int c = 0; c < 3; c++) {
					float &g = gs3[k * 3 + c];
					g += (n[c] - g) * (lit ? .2f : 1.f);
					((float *)glow.p)[k * 4 + c] = g;
				}
			}
		}
		lit = true;
	};

	struct
	{
		uint32_t w, h, ew, gw, gn, e0;
		float sf, eyes, ex, ey, r0, r1;
		uint32_t bw, bh;
	} push{W,
		   H,
		   ew,
		   GW,
		   GW * GH,
		   (uint32_t)(eye == 2 ? 0 : eye),
		   (float)sf,
		   (float)eyes,
		   (float)tx,
		   (float)ty,
		   fill ? (float)R0 : 0.f,
		   fill ? (float)R1 : 0.f,
		   BW,
		   BH};

	VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sc.magFilter = sc.minFilter = VK_FILTER_LINEAR;
	sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	VkSampler sm;
	VK(vkCreateSampler(dev, &sc, 0, &sm));
	VkDescriptorSetLayoutBinding bd[4] = {
		{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, 0},
		{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, 0},
		{2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, 0},
		{3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, 0}};
	VkDescriptorSetLayoutCreateInfo lc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	lc.bindingCount = 4;
	lc.pBindings = bd;
	VkDescriptorSetLayout dl;
	VK(vkCreateDescriptorSetLayout(dev, &lc, 0, &dl));
	VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push};
	VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pl.setLayoutCount = 1;
	pl.pSetLayouts = &dl;
	pl.pushConstantRangeCount = 1;
	pl.pPushConstantRanges = &pc;
	VkPipelineLayout lay;
	VK(vkCreatePipelineLayout(dev, &pl, 0, &lay));
	VkShaderModuleCreateInfo mc{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	mc.codeSize = sizeof vrgrab_spv;
	mc.pCode = vrgrab_spv;
	VkShaderModule sh;
	VK(vkCreateShaderModule(dev, &mc, 0, &sh));
	VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
	cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_COMPUTE_BIT, sh, "main", 0};
	cp.layout = lay;
	cp.flags = VK_PIPELINE_CREATE_DISPATCH_BASE_BIT;
	VkPipeline pipe;
	VK(vkCreateComputePipelines(dev, 0, 1, &cp, 0, &pipe));
	VkDescriptorPoolSize dz[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16},
								  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 48}};
	VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	dp.maxSets = 16;
	dp.poolSizeCount = 2;
	dp.pPoolSizes = dz;
	VkDescriptorPool pool;
	VK(vkCreateDescriptorPool(dev, &dp, 0, &pool));
	VkCommandPoolCreateInfo cc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	cc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	cc.queueFamilyIndex = fam;
	VkCommandPool cpool;
	VK(vkCreateCommandPool(dev, &cc, 0, &cpool));
	VkCommandBufferAllocateInfo ca2{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	ca2.commandPool = cpool;
	ca2.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	ca2.commandBufferCount = 1;
	VkCommandBuffer cb;
	VK(vkAllocateCommandBuffers(dev, &ca2, &cb));
	VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VkFence fence;
	VK(vkCreateFence(dev, &fc, 0, &fence));
	// least: самая быстрая полоса, мс
	std::map<ino_t, Img> seen;
	uint32_t plane = 0, strips = getenv("VRGRAB_STRIPS") ? std::max(1, atoi(getenv("VRGRAB_STRIPS"))) : STRIPS;
	double least = 1e9;
	auto current = [&]() -> uint32_t {
		if (plane) {
			drmModePlane *p = drmModeGetPlane(fd, plane);
			uint32_t f = p && p->crtc_id ? p->fb_id : 0;
			drmModeFreePlane(p);
			if (f) {
				return f;
			}
		}
		drmModePlaneRes *r = drmModeGetPlaneResources(fd);
		uint32_t f = 0;
		for (uint32_t i = 0; r && i < r->count_planes && !f; i++) {
			drmModePlane *p = drmModeGetPlane(fd, r->planes[i]);
			if (p && p->crtc_id && p->fb_id) {
				f = p->fb_id;
				plane = p->plane_id;
			}
			drmModeFreePlane(p);
		}
		drmModeFreePlaneResources(r);
		return f;
	};
	auto grab = [&]() -> bool {
		uint32_t id = current();
		if (!id) {
			return false;
		}
		drmModeFB2 *f = drmModeGetFB2(fd, id);
		if (!f) {
			return false;
		}
		if (!f->handles[0]) {
			DIE("нет прав на кадр (CAP_SYS_ADMIN)");
		}
		int pf = -1;
		drmPrimeHandleToFD(fd, f->handles[0], O_CLOEXEC, &pf);
		uint32_t closed[4] = {};
		for (int i = 0; i < 4; i++) {
			bool dup = !f->handles[i];
			for (int j = 0; j < i; j++) {
				dup |= closed[j] == f->handles[i];
			}
			if (!dup) {
				drmCloseBufferHandle(fd, f->handles[i]);
				closed[i] = f->handles[i];
			}
		}
		if (pf < 0) {
			drmModeFreeFB2(f);
			return false;
		}
		struct stat st;
		fstat(pf, &st);
		auto it = seen.find(st.st_ino);
		if (it == seen.end()) {
			if (seen.size() >= 12) {
				vkResetDescriptorPool(dev, pool, 0);
				for (auto &e : seen) {
					vkDestroyImageView(dev, e.second.v, 0);
					vkDestroyImage(dev, e.second.i, 0);
					vkFreeMemory(dev, e.second.m, 0);
				}
				seen.clear();
			}
			Img im;
			VkSubresourceLayout sl{};
			sl.offset = f->offsets[0];
			sl.rowPitch = f->pitches[0];
			VkImageDrmFormatModifierExplicitCreateInfoEXT me{
				VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT};
			me.drmFormatModifier = f->modifier;
			me.drmFormatModifierPlaneCount = 1;
			me.pPlaneLayouts = &sl;
			VkExternalMemoryImageCreateInfo em{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &me,
											   VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
			VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &em};
			ic.imageType = VK_IMAGE_TYPE_2D;
			ic.format = (f->pixel_format & 0xff) == 'X' && (f->pixel_format >> 8 & 0xff) == 'B'
							? VK_FORMAT_R8G8B8A8_UNORM
							: VK_FORMAT_B8G8R8A8_UNORM;
			ic.extent = {f->width, f->height, 1};
			ic.mipLevels = ic.arrayLayers = 1;
			ic.samples = VK_SAMPLE_COUNT_1_BIT;
			ic.tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
			ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
			VK(vkCreateImage(dev, &ic, 0, &im.i));
			VkMemoryRequirements mr;
			vkGetImageMemoryRequirements(dev, im.i, &mr);
			VkMemoryFdPropertiesKHR fp{VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
			VK(fdp(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, pf, &fp));
			VkMemoryDedicatedAllocateInfo da{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
			da.image = im.i;
			VkImportMemoryFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &da,
										VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dup(pf)};
			VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp};
			ma.allocationSize = mr.size;
			ma.memoryTypeIndex = mem(mr.memoryTypeBits & fp.memoryTypeBits, 0);
			VK(vkAllocateMemory(dev, &ma, 0, &im.m));
			VK(vkBindImageMemory(dev, im.i, im.m, 0));
			VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
			vc.image = im.i;
			vc.viewType = VK_IMAGE_VIEW_TYPE_2D;
			vc.format = ic.format;
			vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			VK(vkCreateImageView(dev, &vc, 0, &im.v));
			VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			sa.descriptorPool = pool;
			sa.descriptorSetCount = 1;
			sa.pSetLayouts = &dl;
			VK(vkAllocateDescriptorSets(dev, &sa, &im.s));
			VkDescriptorImageInfo di{sm, im.v, VK_IMAGE_LAYOUT_GENERAL};
			VkDescriptorBufferInfo b1{lut.b, 0, VK_WHOLE_SIZE}, b2{out.b, 0, VK_WHOLE_SIZE},
				b3{glow.b, 0, VK_WHOLE_SIZE};
			VkWriteDescriptorSet w[4] = {};
			for (int i = 0; i < 4; i++) {
				w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				w[i].dstSet = im.s;
				w[i].dstBinding = i;
				w[i].descriptorCount = 1;
				w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			}
			w[0].pImageInfo = &di;
			w[1].pBufferInfo = &b1;
			w[2].pBufferInfo = &b2;
			w[3].pBufferInfo = &b3;
			vkUpdateDescriptorSets(dev, 4, w, 0, 0);
			it = seen.emplace(st.st_ino, im).first;
		}
		close(pf);
		drmModeFreeFB2(f);
		Img &im = it->second;
		// полосами: кадр одним куском не давал шлему собрать следующий (25.12: сквозной вид + запись = 72 к/с из 90). В
		// очереди всегда только одна полоса, сборка кадра проскакивает между ними
		const uint32_t rows = (H / 2 + 7) / 8;
		for (uint32_t r0 = 0, done = 0; done < rows; done += r0) {
			r0 = std::min((rows + strips - 1) / strips, rows - done);
			const bool first = !done, end = done + r0 >= rows;
			VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
			vkBeginCommandBuffer(cb, &bi);
			if (first) {
				VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
				ib.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				ib.oldLayout = ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
				ib.srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
				ib.dstQueueFamilyIndex = fam;
				ib.image = im.i;
				ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
				vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0,
									 0, 0, 0, 1, &ib);
			}
			vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
			vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, lay, 0, 1, &im.s, 0, 0);
			vkCmdPushConstants(cb, lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
			vkCmdDispatchBase(cb, 0, done, 0, (W / 4 + 7) / 8, r0, 1);
			if (end) {
				VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_SHADER_WRITE_BIT,
								   VK_ACCESS_HOST_READ_BIT};
				vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0,
									 0, 0, 0);
			}
			vkEndCommandBuffer(cb);
			VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
			si.commandBufferCount = 1;
			si.pCommandBuffers = &cb;
			timespec u, v;
			clock_gettime(CLOCK_MONOTONIC, &u);
			VK(vkQueueSubmit(q, 1, &si, fence));
			VK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 2000000000ull));
			vkResetFences(dev, 1, &fence);
			clock_gettime(CLOCK_MONOTONIC, &v);
			least = std::min(least, (v.tv_sec - u.tv_sec) * 1e3 + (v.tv_nsec - u.tv_nsec) / 1e6);
		}
		return true;
	};
	// по байту на входе один кадр: для снимков, без запуска Vulkan в момент нажатия
	if (getenv("VRGRAB_ONCE")) {
		fprintf(stderr, "готов\n");
		char c;
		while (!stop && read(0, &c, 1) == 1) {
			bool g = false;
			for (int i = 0; i < 20 && !g; i++) {
				g = grab();
				if (!g) {
					usleep(3000);
				}
			}
			if (!g) {
				return 1;
			}
			for (size_t w = 0; w < N;) {
				ssize_t r = write(1, (uint8_t *)out.p + w, N - w);
				if (r < 0) {
					return 1;
				}
				w += r;
			}
		}
		return 0;
	}
	if (const char *tf = getenv("VRGRAB_EACH")) { // каждый показанный кадр: яркость в память, время (CLOCK_MONOTONIC) и
												  // номер буфера; в конце всё в файл. секунды = VRGRAB_SEC
		auto mono = [] {
			timespec t;
			clock_gettime(CLOCK_MONOTONIC, &t);
			return t.tv_sec * 1000000000ll + t.tv_nsec;
		};
		const int64_t end = mono() + (int64_t)((getenv("VRGRAB_SEC") ? atof(getenv("VRGRAB_SEC")) : 15) * 1e9);
		std::vector<uint8_t> all;
		all.reserve((size_t)W * H * 2000);
		std::vector<int64_t> ts;
		uint32_t prev = 0;
		while (!stop && mono() < end && ts.size() < 4000) {
			uint32_t id = current();
			if (!id || id == prev) {
				timespec z{0, 700000};
				nanosleep(&z, 0);
				continue;
			}
			int64_t t = mono();
			if (!grab()) {
				continue;
			}
			prev = id;
			ts.push_back(t);
			ts.push_back(id);
			all.insert(all.end(), (uint8_t *)out.p, (uint8_t *)out.p + (size_t)W * H);
		}
		FILE *o = fopen(tf, "wb");
		if (!o) {
			return 1;
		}
		int64_t hd[3] = {(int64_t)ts.size() / 2, W, H};
		fwrite(hd, 8, 3, o);
		fwrite(ts.data(), 8, ts.size(), o);
		fwrite(all.data(), 1, all.size(), o);
		fclose(o);
		fprintf(stderr, "vrgrab: показанных кадров %zu\n", ts.size() / 2);
		return 0;
	}
	// файл с числом полос, для замеров
	std::vector<uint8_t> last(N, 16);
	memset(last.data() + W * H, 128, N - W * H);
	auto now = [] {
		timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		return t.tv_sec * 1000000000ll + t.tv_nsec;
	};
	int64_t t0 = now(), k = 0;
	uint64_t ok = 0, rep = 0, ok0 = 0;
	double gm = 0, gs = 0, gs0 = 0;
	const char *tune = getenv("VRGRAB_TUNE");
	while (!stop) {
		int64_t due = t0 + k * 1000000000ll / FPS, t = now();
		if (t < due) {
			timespec s{0, (long)(due - t)};
			nanosleep(&s, 0);
			if (stop) {
				break;
			}
			t = now();
		}
		if (tune && k % 15 == 0) {
			int n = 0;
			if (FILE *f = fopen(tune, "r")) {
				if (fscanf(f, "%d", &n) == 1 && n > 0 && (uint32_t)n != strips) {
					fprintf(stderr, "vrgrab: полос %u: захват %.1f мс, полоса от %.2f мс, кадров %llu\n", strips,
							ok > ok0 ? (gs - gs0) / (ok - ok0) : 0, least, (unsigned long long)(ok - ok0));
					strips = n;
					least = 1e9;
					ok0 = ok;
					gs0 = gs;
				}
				fclose(f);
			}
		}
		if (t - due < 1000000000ll / FPS && grab()) {
			double g = (now() - t) / 1e6;
			gs += g;
			if (g > gm) {
				gm = g;
			}
			memcpy(last.data(), out.p, N);
			if (fill) {
				shine();
			}
			ok++;
		} else {
			rep++;
		}
		size_t w = 0;
		while (w < N) {
			ssize_t r = write(1, last.data() + w, N - w);
			if (r < 0) {
				if (errno == EINTR && !stop) {
					continue;
				}
				stop = 1;
				break;
			}
			w += r;
		}
		k++;
	}
	fprintf(stderr,
			"vrgrab: кадров %llu, повторов %llu, буферов %zu, захват в среднем %.1f мс, худший %.1f, полос %u, самая "
			"быстрая %.2f мс\n",
			(unsigned long long)ok, (unsigned long long)rep, seen.size(), ok ? gs / ok : 0, gm, strips, least);
	return 0;
}
