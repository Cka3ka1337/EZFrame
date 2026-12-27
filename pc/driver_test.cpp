// SPDX-License-Identifier: Unlicense
// driver_test.exe драйвер.dll : подставная SteamVR вокруг настоящего файла драйвера, в реальном времени (~45 с). Звука
// нет (dll лежит без папки sound), файлы во временной папке
#include <openvr_driver.h>
#include "sim.h"
#include <windows.h>
#include <mmsystem.h>
#include <map>
#include <thread>

static double qpc()
{
	static LARGE_INTEGER f = [] {
		LARGE_INTEGER x;
		QueryPerformanceFrequency(&x);
		return x;
	}();
	LARGE_INTEGER t;
	QueryPerformanceCounter(&t);
	return (double)t.QuadPart / f.QuadPart;
}

struct Info
{
	std::string serial, type;
	int cls;
};

static std::map<int, Info> dev;
static uint64_t room = 1234567890123456789ull;
static vr::DriverPose_t out[64];
static double T0;
static std::string logs;
static std::mutex lm;

struct Host final : vr::IVRServerDriverHost
{
	bool TrackedDeviceAdded(const char *, vr::ETrackedDeviceClass, vr::ITrackedDeviceServerDriver *) override
	{
		return true;
	}

	void TrackedDevicePoseUpdated(uint32_t i, const vr::DriverPose_t &p, uint32_t) override
	{
		if (i < 64) {
			out[i] = p;
		}
	}

	void VsyncEvent(double) override {}

	void VendorSpecificEvent(uint32_t, vr::EVREventType, const vr::VREvent_Data_t &, double) override {}

	bool IsExiting() override { return false; }

	bool PollNextEvent(vr::VREvent_t *, uint32_t) override { return false; }

	void GetRawTrackedDevicePoses(float, vr::TrackedDevicePose_t *a, uint32_t n) override
	{
		memset(a, 0, n * sizeof *a);
	}

	void RequestRestart(const char *, const char *, const char *, const char *) override {}

	uint32_t GetFrameTimings(vr::Compositor_FrameTiming *, uint32_t) override { return 0; }

	void SetDisplayEyeToHead(uint32_t, const vr::HmdMatrix34_t &, const vr::HmdMatrix34_t &) override {}

	void SetDisplayProjectionRaw(uint32_t, const vr::HmdRect2_t &, const vr::HmdRect2_t &) override {}

	void SetRecommendedRenderTargetSize(uint32_t, uint32_t, uint32_t) override {}
} host;

struct Props final : vr::IVRProperties
{
	vr::ETrackedPropertyError ReadPropertyBatch(vr::PropertyContainerHandle_t c, vr::PropertyRead_t *b,
												uint32_t n) override
	{
		const int i = (int)c - 1;
		for (uint32_t k = 0; k < n; k++) {
			auto &r = b[k];
			r.eError = vr::TrackedProp_UnknownProperty;
			r.unRequiredBufferSize = 0;
			auto it = dev.find(i);
			if (it == dev.end()) {
				continue;
			}
			auto str = [&](const std::string &s) {
				r.unTag = vr::k_unStringPropertyTag;
				r.unRequiredBufferSize = (uint32_t)s.size() + 1;
				if (r.unBufferSize < r.unRequiredBufferSize) {
					r.eError = vr::TrackedProp_BufferTooSmall;
					return;
				}
				memcpy(r.pvBuffer, s.c_str(), s.size() + 1);
				r.eError = vr::TrackedProp_Success;
			};
			if (r.prop == vr::Prop_SerialNumber_String) {
				str(it->second.serial);
			} else if (r.prop == vr::Prop_ControllerType_String) {
				str(it->second.type);
			} else if (r.prop == vr::Prop_DeviceClass_Int32) {
				*(int32_t *)r.pvBuffer = it->second.cls;
				r.unTag = vr::k_unInt32PropertyTag;
				r.unRequiredBufferSize = 4;
				r.eError = vr::TrackedProp_Success;
			} else if (r.prop == vr::Prop_CurrentUniverseId_Uint64 && i == 0) {
				*(uint64_t *)r.pvBuffer = room;
				r.unTag = vr::k_unUint64PropertyTag;
				r.unRequiredBufferSize = 8;
				r.eError = vr::TrackedProp_Success;
			}
		}
		return vr::TrackedProp_Success;
	}

	vr::ETrackedPropertyError WritePropertyBatch(vr::PropertyContainerHandle_t, vr::PropertyWrite_t *,
												 uint32_t) override
	{
		return vr::TrackedProp_Success;
	}

	const char *GetPropErrorNameFromEnum(vr::ETrackedPropertyError) override { return ""; }

	vr::PropertyContainerHandle_t TrackedDeviceToPropertyContainer(vr::TrackedDeviceIndex_t i) override
	{
		return i + 1;
	}
} props;

struct Logger final : vr::IVRDriverLog
{
	void Log(const char *s) override
	{
		std::lock_guard<std::mutex> g(lm);
		printf("   %5.1f с  %s\n", qpc() - T0, s);
		fflush(stdout);
		logs += s;
		logs += '\n';
	}
} lg;

struct Settings final : vr::IVRSettings
{
	const char *GetSettingsErrorNameFromEnum(vr::EVRSettingsError) override { return ""; }

	void SetBool(const char *, const char *, bool, vr::EVRSettingsError *) override {}

	void SetInt32(const char *, const char *, int32_t, vr::EVRSettingsError *) override {}

	void SetFloat(const char *, const char *, float, vr::EVRSettingsError *) override {}

	void SetString(const char *, const char *, const char *, vr::EVRSettingsError *) override {}

	bool GetBool(const char *, const char *, vr::EVRSettingsError *e) override
	{
		if (e) {
			*e = vr::VRSettingsError_UnsetSettingHasNoDefault;
		}
		return false;
	}

	int32_t GetInt32(const char *, const char *, vr::EVRSettingsError *e) override
	{
		if (e) {
			*e = vr::VRSettingsError_UnsetSettingHasNoDefault;
		}
		return 0;
	}

	float GetFloat(const char *, const char *k, vr::EVRSettingsError *e) override
	{
		if (e) {
			*e = vr::VRSettingsError_None;
		}
		if (!strcmp(k, "controller_lead_ms")) {
			return 15;
		}
		if (!strcmp(k, "tracker_lead_ms")) {
			return -15;
		}
		if (e) {
			*e = vr::VRSettingsError_UnsetSettingHasNoDefault;
		}
		return 0;
	}

	void GetString(const char *, const char *k, char *v, uint32_t n, vr::EVRSettingsError *e) override
	{
		if (e) {
			*e = vr::VRSettingsError_None;
		}
		snprintf(v, n, "%s", !strcmp(k, "headset") ? "127.0.0.1" : "");
	}

	void RemoveSection(const char *, vr::EVRSettingsError *) override {}

	void RemoveKeyInSection(const char *, const char *, vr::EVRSettingsError *) override {}
} settings;

struct Ctx final : vr::IVRDriverContext
{
	void *GetGenericInterface(const char *v, vr::EVRInitError *e) override
	{
		if (e) {
			*e = vr::VRInitError_None;
		}
		if (!strcmp(v, vr::IVRServerDriverHost_Version)) {
			return static_cast<vr::IVRServerDriverHost *>(&host);
		}
		if (!strcmp(v, vr::IVRProperties_Version)) {
			return static_cast<vr::IVRProperties *>(&props);
		}
		if (!strcmp(v, vr::IVRSettings_Version)) {
			return static_cast<vr::IVRSettings *>(&settings);
		}
		if (!strcmp(v, vr::IVRDriverLog_Version)) {
			return static_cast<vr::IVRDriverLog *>(&lg);
		}
		if (strstr(v, "ServerDriverHost")) {
			if (e) {
				*e = vr::VRInitError_Init_InterfaceNotFound;
			}
			return nullptr;
		} /* остальные нужны только для проверки «есть ли»: пустышка */
		static void *none[64];
		static void **obj = none;
		for (auto &x : none) {
			x = (void *)+[]() -> uint64_t { return 0; };
		}
		return &obj;
	}

	vr::DriverHandle_t GetDriverHandle() override { return 1; }
} ctx;

static vr::HmdQuaternion_t hq(Q q)
{
	return {q.w, q.x, q.y, q.z};
}

static void put(double *d, V v)
{
	d[0] = v.x;
	d[1] = v.y;
	d[2] = v.z;
}

// та же поза, разложенная по частям, как у настоящих драйверов: мир<-драйвер, поза, устройство<-голова
static vr::DriverPose_t pack(Pose p, Q wq, V wt, Q hq_, V ht, double off)
{
	vr::DriverPose_t d{};
	d.qWorldFromDriverRotation = hq(wq);
	put(d.vecWorldFromDriverTranslation, wt);
	d.qDriverFromHeadRotation = hq(hq_);
	put(d.vecDriverFromHeadTranslation, ht);
	const Q r = inv(wq) * p.q * inv(hq_);
	const V x = rot(inv(wq), p.p - wt) - rot(r, ht);
	d.qRotation = hq(r);
	put(d.vecPosition, x);
	d.poseIsValid = d.deviceIsConnected = true;
	d.result = vr::TrackingResult_Running_OK;
	d.poseTimeOffset = off;
	return d;
}

static Pose unpack(const vr::DriverPose_t &d)
{
	auto q = [](const vr::HmdQuaternion_t &x) { return Q{x.w, x.x, x.y, x.z}; };
	auto v = [](const double *x) { return V{x[0], x[1], x[2]}; };
	Pose p;
	p.p = v(d.vecWorldFromDriverTranslation) +
		  rot(q(d.qWorldFromDriverRotation), v(d.vecPosition) + rot(q(d.qRotation), v(d.vecDriverFromHeadTranslation)));
	p.q = q(d.qWorldFromDriverRotation) * q(d.qRotation) * q(d.qDriverFromHeadRotation);
	return p;
}

int main(int c, char **v)
{
	if (c < 2) {
		return 2;
	}
	const double secs = c > 2 ? atof(v[2]) : 45;
	char tmp[MAX_PATH];
	GetTempPathA(sizeof tmp, tmp);
	std::string home = std::string(tmp) + "picoalign_test";
	CreateDirectoryA(home.c_str(), nullptr);
	SetEnvironmentVariableA("LOCALAPPDATA", home.c_str());
	DeleteFileA((home + "\\PicoAlign\\align.txt").c_str());
	T0 = qpc();
	timeBeginPeriod(1);
	dev[0] = {"PICO 4", "", vr::TrackedDeviceClass_HMD};
	dev[1] = {"VRLINKP4_Controller_Left", "pico_controller", vr::TrackedDeviceClass_Controller};
	dev[2] = {"VRLINKP4_Controller_Right", "pico_controller", vr::TrackedDeviceClass_Controller};
	for (int i = 0; i < 4; i++) {
		dev[20 + i] = {"LHB-" + std::to_string(i), "", vr::TrackedDeviceClass_TrackingReference};
	}
	for (int i = 1; i < 5; i++) {
		dev[4 + i] = {"LHR-BODY" + std::to_string(i), "vive_tracker", vr::TrackedDeviceClass_GenericTracker};
	}
	dev[12] = {"LHR-00000001", "vive_tracker", vr::TrackedDeviceClass_GenericTracker};
	HMODULE m = LoadLibraryA(v[1]);
	if (!m) {
		printf("dll не загрузилась: %lu\n", GetLastError());
		return 2;
	}
	auto fac = (void *(*)(const char *, int *))GetProcAddress(m, "HmdDriverFactory");
	int err = 0;
	auto *pr = (vr::IServerTrackedDeviceProvider *)fac(vr::IServerTrackedDeviceProvider_Version, &err);
	if (!pr || pr->Init(&ctx) != vr::VRInitError_None) {
		puts("Init не прошёл");
		return 2;
	}
	Sim s(11, expq({.004, 2.1, -.003}), V{1.1, .3, -2.}, .9955, true);
	const Q wq = expq({.02, .7, -.01});
	const V wt{.4, -.2, .9};
	auto *H = static_cast<vr::IVRServerDriverHost *>(&host);
	auto send = [&](int i, const vr::DriverPose_t &d) { H->TrackedDevicePoseUpdated(i, d, sizeof d); };
	auto *volatile vh = H;
	double worst = 0, wq_ = 0, spent = 0;
	int n = 0, wrong = 0;
	double wrong_at = 0;
	long calls = 0;
	const V b[4] = {{2.2, 2.2, 1.9}, {-2.1, 2.1, 2.}, {-2.2, 2.3, -1.9}, {2.1, 2.2, -2.1}};
	int k = 0;
	for (double t = 0; t < secs;) {
		t = qpc() - T0;
		const double at = qpc();
		auto snd = [&](int i, const vr::DriverPose_t &d) {
			const double x = qpc();
			vh->TrackedDevicePoseUpdated(i, d, sizeof d);
			spent += qpc() - x;
			calls++;
		};
		if (k % 4 == 0) {
			snd(0, pack(s.hw(s.skull(t), t), {}, {}, {}, {0, .01, .02}, 0));
			for (int j = 0; j < 2; j++) {
				snd(1 + j, pack(s.hw(s.hand(t, j), t), {}, {}, expq({.4, 0, 0}), {0, .02, -.05}, 0));
			}
		}
		for (int j = 1; j < 5; j++) {
			snd(4 + j, pack(s.lh(s.body(t - .017, j)), wq, wt, {}, {}, 0));
		}
		if (t > 4) {
			snd(12, pack(s.lh(s.mounted(t - .017)), wq, wt, {}, {}, 0));
		}
		if (k % 200 == 0) {
			for (int i = 0; i < 4; i++) {
				snd(20 + i, pack(s.lh({t, b[i], {}}), wq, wt, {}, {}, 0));
			}
		}
		{
			std::lock_guard<std::mutex> g(lm);
			if (logs.find("ГОТОВО") != std::string::npos) {
				for (int j = 1; j < 5; j++) {
					const Pose want = s.body(t - .017, j), got = unpack(out[4 + j]);
					const double e = len(want.p - got.p) * 1000;
					if (e > 9) {
						wrong++;
						wrong_at = t;
					}
					worst = std::max(worst, e);
					wq_ = std::max(wq_, len(logq(inv(want.q) * got.q)) * 57.29578);
					n++;
				}
				if (std::fabs(out[5].poseTimeOffset - .015) > 1e-6 || std::fabs(out[2].poseTimeOffset + .015) > 1e-6) {
					puts("добавки времени потеряны");
					return 1;
				}
			}
		}
		k++;
		(void)at;
		while (qpc() - T0 < k / 360.) {
			Sleep(1);
		}
	}
	pr->Cleanup();
	printf("неверных поз %d (последняя на %.2f с). после калибровки: сверено поз %d, трекеры на теле от правды: худшее "
		   "%.1f мм, %.2f°; вызов перехвата %.2f мкс\n",
		   wrong, wrong_at, n, worst, wq_, spent / calls * 1e6);
	const bool ok = n > 100 && worst < 9 && wq_ < .5;
	puts(ok ? "ИТОГ: драйвер ставит трекеры верно" : "ИТОГ: СБОЙ");
	return !ok;
}
