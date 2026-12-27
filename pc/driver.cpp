// SPDX-License-Identifier: Unlicense
// driver_picohands: руки Pico 4 (hands_view на шлеме) в SteamVR на ПК как контроллеры Index с пальцами. Подключены,
// только пока настоящий контроллер лежит
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mmsystem.h>
#include <openvr_driver.h>
#include "motion.h"
#include "sight_live.h"
#include "sight_wire.h"
#include <mmsystem.h>
#include <mutex>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
using namespace vr;

static double now_s()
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

static float setting(const char *k, float d)
{
	EVRSettingsError e = VRSettingsError_None;
	const float v = VRSettings()->GetFloat("driver_picohands", k, &e);
	return e ? d : v;
}

static void say(const char *f, ...)
{
	char b[400];
	va_list a;
	va_start(a, f);
	vsnprintf(b, sizeof b, f, a);
	va_end(a);
	VRDriverLog()->Log(b);
}

// Контроллеры Pico в стриме Steam Link отстают от настоящих (замер по видео 22 мс): их позы отдаются SteamVR с добавкой
// к предсказанию. Перехват TrackedDevicePoseUpdated в таблице методов vrserver: чужие устройства проходят без изменений
namespace lead {
using Fn = void (*)(void *, uint32_t, const DriverPose_t &, uint32_t);
static Fn was[3];
static void **slot[3];
static std::atomic<float> seconds{0}, trackers{0};
static std::atomic<int> kind[k_unMaxTrackedDeviceCount];
// foreign: трекеры уже двигает SpaceSync, вторым не вмешиваться
static char names[k_unMaxTrackedDeviceCount][32];
static align::Live live;
static align::Watch watch;
static std::atomic<bool> aligning{false}, foreign{false};
// 0 рано, 1 чужой, 2 контроллер стрима, 3 трекер Vive, 4 прочее от станций, 5 станция, 6 шлем
static std::atomic<float> dark{1};

// Тёмные контроллеры Pico 4, как в меню шлема: своя копия модели (darkmodel.py), файлы SteamVR не меняются. Ключ dark
// (0 = белые)
static void darken(PropertyContainerHandle_t c, const char *serial)
{
	ETrackedPropertyError e;
	char m[256] = "";
	VRProperties()->GetStringProperty(c, Prop_RenderModelName_String, m, sizeof m, &e);
	if (dark < .5f || !strstr(m, "pico_4_controller_")) {
		return;
	}
	const std::string n =
		std::string("{picohands}/rendermodels/pico4_dark_") + (strstr(serial, "eft") ? "left" : "right");
	VRProperties()->SetStringProperty(c, Prop_RenderModelName_String, n.c_str());
	say("picohands: %s: тёмная модель (была %s)", serial, m);
}

static int look(uint32_t i)
{
	char s[32] = "";
	ETrackedPropertyError e;
	const auto c = VRProperties()->TrackedDeviceToPropertyContainer(i);
	VRProperties()->GetStringProperty(c, Prop_SerialNumber_String, s, sizeof s, &e);
	if (!s[0]) {
		return 0;
	}
	strcpy(names[i], s);
	const int32_t d = VRProperties()->GetInt32Property(c, Prop_DeviceClass_Int32, &e);
	if (i == 0) {
		return e || !d ? 0 : d == TrackedDeviceClass_HMD ? 6 : 1;
	}
	char t[48] = "";
	if (!strncmp(s, "VRLINK", 6)) {
		VRProperties()->GetStringProperty(c, Prop_ControllerType_String, t, sizeof t, &e);
		if (!t[0]) {
			return 0;
		}
		if (strcmp(t, "pico_controller")) {
			return 1;
		}
		darken(c, s);
		return 2;
	}
	if (!strncmp(s, "LHR-", 4)) {
		return e || !d ? 0 : d == TrackedDeviceClass_GenericTracker ? 3 : 4;
	}
	if (!strncmp(s, "LHB-", 4)) {
		return 5;
	}
	return 1;
}

static align::Q aq(const HmdQuaternion_t &q)
{
	return {q.w, q.x, q.y, q.z};
}

static align::V av(const double *v)
{
	return {v[0], v[1], v[2]};
}

static thread_local bool inside = false; // версии интерфейса могут звать друг друга: менять один раз

template <int I> static void detour(void *self, uint32_t i, const DriverPose_t &p, uint32_t n)
{
	if (inside || i >= k_unMaxTrackedDeviceCount || n != sizeof(DriverPose_t)) {
		was[I](self, i, p, n);
		return;
	}
	int k = kind[i].load(std::memory_order_relaxed);
	if (!k) {
		k = look(i);
		if (k) {
			kind[i].store(k);
		}
	}
	if (k < 2) {
		was[I](self, i, p, n);
		return;
	}
	DriverPose_t q = p;
	bool changed = false;
	if (aligning.load(std::memory_order_relaxed)) {
		static constexpr align::Kind K[7] = {align::NONE, align::NONE, align::HAND, align::BODY,
											 align::WAND, align::BASE, align::HEAD};
		const align::Q w = aq(p.qWorldFromDriverRotation), r = aq(p.qRotation);
		const align::V at = av(p.vecWorldFromDriverTranslation) +
							align::rot(w, av(p.vecPosition) + align::rot(r, av(p.vecDriverFromHeadTranslation)));
		if (k != 4) {
			live.pose((int)i, K[k], names[i], now_s() + p.poseTimeOffset, at, w * r * aq(p.qDriverFromHeadRotation),
					  p.poseIsValid && p.deviceIsConnected && p.result == TrackingResult_Running_OK);
		}
		if (align::Shift m; k >= 3 && k <= 5 && !foreign.load(std::memory_order_relaxed) && live.shift(m)) {
			const align::Q o = align::unit(m.r * w);
			const align::V t = align::go(m, av(p.vecWorldFromDriverTranslation));
			q.qWorldFromDriverRotation = {o.w, o.x, o.y, o.z};
			q.vecWorldFromDriverTranslation[0] = t.x;
			q.vecWorldFromDriverTranslation[1] = t.y;
			q.vecWorldFromDriverTranslation[2] = t.z;
			for (int a = 0; a < 3; a++) {
				q.vecPosition[a] *= m.s, q.vecVelocity[a] *= m.s, q.vecAcceleration[a] *= m.s;
			}
			changed = true;
		}
	}
	// время позы раньше → SteamVR дотягивает её скоростью дальше
	const float add = k == 2   ? seconds.load(std::memory_order_relaxed)
					  : k == 3 ? trackers.load(std::memory_order_relaxed)
							   : 0;
	if (add != 0) {
		q.poseTimeOffset -= add;
		changed = true;
	}
	if (!changed) {
		was[I](self, i, p, n);
		return;
	}
	inside = true;
	was[I](self, i, q, n);
	inside = false;
}

// Калибровка: свой поток, 5 раз в секунду. Файлы: %LOCALAPPDATA%\PicoAlign; голос из resources\sound драйвера в звук по
// умолчанию (в стриме это шлем)
static std::string home()
{
	char b[MAX_PATH] = "";
	GetEnvironmentVariableA("LOCALAPPDATA", b, sizeof b);
	std::string d = std::string(b) + "\\PicoAlign";
	CreateDirectoryA(d.c_str(), nullptr);
	return d;
}

static std::string voice(const char *n)
{
	HMODULE m = nullptr;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					   (LPCSTR)&home, &m);
	char b[MAX_PATH] = "";
	GetModuleFileNameA(m, b, sizeof b);
	std::string p = b;
	for (int k = 0; k < 3; k++) {
		p = p.substr(0, p.find_last_of("\\/"));
	}
	return p + "\\resources\\sound\\" + n + ".wav";
}

static void care(std::atomic<bool> &stop)
{
	live.file = home() + "\\align.txt";
	live.dump = home();
	live.log = [](const char *s) { say("picohands: %s", s); };
	live.sound = [](const char *n) { PlaySoundA(voice(n).c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT); };
	live.load();
	watch.log = live.log;
	watch.file = home() + "\\sight.txt";
	watch.load();
	aligning = true;
	int told = -1;
	double at = 0;
	while (!stop) {
		Sleep(200);
		const double n = now_s();
		if (n - at > 2) {
			at = n;
			live.hunt = setting("by_tracker", 1) > .5f;
			live.reload();
			for (uint32_t i = 1; i < k_unMaxTrackedDeviceCount; i++) {
				if (kind[i].load() == 2) {
					darken(VRProperties()->TrackedDeviceToPropertyContainer(i),
						   names[i]); /* Steam Link может записать свою модель позже нашей */
				}
			}
			const int f = GetModuleHandleA("driver_spacesync.dll") != nullptr;
			if (f != told) {
				told = f;
				foreign = f;
				if (f) {
					say("picohands: совмещение: работает SpaceSync, свою калибровку не применяю");
				}
			}
		}
		ETrackedPropertyError e;
		const uint64_t room = VRProperties()->GetUint64Property(VRProperties()->TrackedDeviceToPropertyContainer(0),
																Prop_CurrentUniverseId_Uint64, &e);
		live.tick(n, e ? 0 : room);
		if (!foreign) {
			watch.tick(n, live);
		}
	}
	aligning = false;
}

// Яркие точки кадров со шлема (станции и лампы): просьба раз в секунду, ответы по UDP
static void look_at(std::atomic<bool> &stop)
{
	SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
	DWORD to = 200;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof to);
	char ip[64] = "";
	VRSettings()->GetString("driver_picohands", "headset", ip, sizeof ip);
	if (!ip[0]) {
		BOOL yes = 1;
		setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char *)&yes, sizeof yes);
		strcpy(ip, "255.255.255.255");
	}
	sockaddr_in a{};
	a.sin_family = AF_INET;
	a.sin_port = htons(SIGHT_PORT);
	inet_pton(AF_INET, ip, &a.sin_addr);
	double asked = 0;
	alignas(8) char m[4096];
	bool heard = false, quick = false;
	while (!stop) {
		const double n = now_s();
		if (n - asked > 1 && aligning && !live.stations().empty()) {
			asked = n;
			const bool f = watch.fast(live, n);
			if (f != quick) {
				quick = f;
				say("picohands: камеры шлема: %s",
					f ? "прошу 50 Гц, чтобы видеть все станции" : "возвращаю обычную частоту");
			}
			sight_ask q{SIGHT_ASK, (uint32_t)watch.every(live) | (f ? SIGHT_FAST : 0u)};
			sendto(s, (char *)&q, sizeof q, 0, (sockaddr *)&a, sizeof a);
		}
		const int r = recv(s, m, sizeof m, 0);
		if (r < (int)sizeof(sight_head)) {
			if (r < 0 && asked == 0) {
				Sleep(200);
			}
			continue;
		}
		const auto *h = (const sight_head *)m;
		if (h->magic != SIGHT_DATA || h->count > SIGHT_DOTS || r != (int)(sizeof *h + h->count * sizeof(sight_dot))) {
			continue;
		}
		if (!heard) {
			heard = true;
			say("picohands: камеры: шлем присылает точки");
		}
		const auto *d = (const sight_dot *)(h + 1);
		std::vector<align::Ray> v;
		for (uint32_t i = 0; i < h->count; i++) {
			align::Ray x;
			x.t = h->ts_ns * 1e-9;
			x.cam = d[i].cam & 3;
			x.o = {d[i].o[0], d[i].o[1], d[i].o[2]};
			x.q = align::unit({d[i].q[0], d[i].q[1], d[i].q[2], d[i].q[3]});
			x.r = {d[i].r[0], d[i].r[1], d[i].r[2]};
			x.w = h->speed;
			x.size = d[i].size;
			v.push_back(x);
		}
		watch.add(v, h->room, now_s());
	}
	closesocket(s);
}

static bool put(void **s, void *v)
{
	DWORD o;
	if (!VirtualProtect(s, 8, PAGE_READWRITE, &o)) {
		return false;
	}
	InterlockedExchangePointer(s, v);
	VirtualProtect(s, 8, o, &o);
	return true;
}

static void on()
{
	void *const d[3] = {(void *)&detour<0>, (void *)&detour<1>, (void *)&detour<2>};
	const char *v[3] = {"IVRServerDriverHost_006", "IVRServerDriverHost_005", "IVRServerDriverHost_004"};
	int n = 0;
	for (int i = 0; i < 3; i++) {
		EVRInitError e = VRInitError_None;
		void *f = VRDriverContext()->GetGenericInterface(v[i], &e);
		if (e || !f) {
			continue;
		}
		void **s = &(*(void ***)f)[1];
		bool same = false;
		for (int j = 0; j < i; j++) {
			same |= slot[j] == s;
		}
		if (same) {
			continue;
		}
		was[i] = (Fn)*s;
		if (put(s, d[i])) {
			slot[i] = s;
			n++;
		}
	}
	say("picohands: добавка к предсказанию контроллеров стрима: перехвачено %d", n);
}

static void off()
{
	void *const d[3] = {(void *)&detour<0>, (void *)&detour<1>, (void *)&detour<2>};
	seconds = trackers = 0;
	for (int i = 0; i < 3; i++) {
		if (slot[i] && *slot[i] == d[i]) {
			put(slot[i], (void *)was[i]);
			slot[i] = nullptr;
		}
	}
	Sleep(50);
}
} // namespace lead

struct Hand final : ITrackedDeviceServerDriver
{
	bool right;
	uint32_t id = k_unTrackedDeviceIndexInvalid;
	VRInputComponentHandle_t skel = 0, trig = 0, trig_c = 0, trig_t = 0, grip = 0, force = 0, curl[4] = {};
	DriverPose_t pose{};
	Motion move;
	double lag = .05, seen = -9, ready = -1, gone = -99;
	bool on = false;

	explicit Hand(bool r) : right(r)
	{
		pose.qWorldFromDriverRotation.w = pose.qDriverFromHeadRotation.w = pose.qRotation.w = 1;
		pose.result = TrackingResult_Running_OutOfRange;
	}

	EVRInitError Activate(uint32_t i) override
	{
		id = i;
		auto *P = VRProperties();
		const auto c = P->TrackedDeviceToPropertyContainer(i);
		const std::string side = right ? "right" : "left";
		P->SetStringProperty(c, Prop_TrackingSystemName_String, "pico");
		P->SetStringProperty(c, Prop_ManufacturerName_String, "Valve");
		P->SetStringProperty(c, Prop_ModelNumber_String, right ? "Knuckles Right" : "Knuckles Left");
		P->SetStringProperty(c, Prop_RenderModelName_String,
							 ("{indexcontroller}valve_controller_knu_1_0_" + side).c_str());
		P->SetStringProperty(c, Prop_ControllerType_String, "knuckles");
		P->SetStringProperty(c, Prop_InputProfilePath_String, "{indexcontroller}/input/index_controller_profile.json");
		P->SetInt32Property(c, Prop_ControllerRoleHint_Int32,
							right ? TrackedControllerRole_RightHand : TrackedControllerRole_LeftHand);
		P->SetInt32Property(c, Prop_ControllerHandSelectionPriority_Int32, 100);
		P->SetBoolProperty(c, Prop_WillDriftInYaw_Bool, false);
		P->SetBoolProperty(c, Prop_DeviceProvidesBatteryStatus_Bool, false);
		P->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, 2);
		auto *I = VRDriverInput();
		VRBoneTransform_t b[31]{};
		for (auto &x : b) {
			x.position.v[3] = 1;
			x.orientation.w = 1;
		}
		const EVRInputError e =
			I->CreateSkeletonComponent(c, ("/input/skeleton/" + side).c_str(), ("/skeleton/hand/" + side).c_str(),
									   "/pose/raw", VRSkeletalTracking_Full, b, 31, &skel);
		if (e) {
			say("picohands: скелет не создан, %d", (int)e);
		}
		I->CreateScalarComponent(c, "/input/trigger/value", &trig, VRScalarType_Absolute,
								 VRScalarUnits_NormalizedOneSided);
		I->CreateBooleanComponent(c, "/input/trigger/click", &trig_c);
		I->CreateBooleanComponent(c, "/input/trigger/touch", &trig_t);
		I->CreateScalarComponent(c, "/input/grip/value", &grip, VRScalarType_Absolute,
								 VRScalarUnits_NormalizedOneSided);
		I->CreateScalarComponent(c, "/input/grip/force", &force, VRScalarType_Absolute,
								 VRScalarUnits_NormalizedOneSided);
		const char *f[4] = {"index", "middle", "ring", "pinky"};
		for (int k = 0; k < 4; k++) {
			I->CreateScalarComponent(c, (std::string("/input/finger/") + f[k]).c_str(), &curl[k], VRScalarType_Absolute,
									 VRScalarUnits_NormalizedOneSided);
		}
		return VRInitError_None;
	}

	void Deactivate() override { id = k_unTrackedDeviceIndexInvalid; }

	void EnterStandby() override {}

	void *GetComponent(const char *) override { return nullptr; }

	void DebugRequest(const char *, char *b, uint32_t n) override
	{
		if (n) {
			b[0] = 0;
		}
	}

	DriverPose_t GetPose() override { return pose; }

	void push(bool connected, bool valid)
	{
		pose.deviceIsConnected = connected;
		pose.poseIsValid = connected && valid;
		pose.result = pose.poseIsValid ? TrackingResult_Running_OK : TrackingResult_Running_OutOfRange;
		if (id != k_unTrackedDeviceIndexInvalid) {
			VRServerDriverHost()->TrackedDevicePoseUpdated(id, pose, sizeof pose);
		}
	}

	void buttons(float t, float g, const float *c)
	{
		auto *I = VRDriverInput();
		I->UpdateScalarComponent(trig, t, 0);
		I->UpdateBooleanComponent(trig_c, t > .9f, 0);
		I->UpdateBooleanComponent(trig_t, t > .3f, 0);
		I->UpdateScalarComponent(grip, g, 0);
		I->UpdateScalarComponent(force, g > .85f ? (g - .85f) / .15f : 0, 0);
		for (int k = 0; k < 4; k++) {
			I->UpdateScalarComponent(curl[k], c[k + 1], 0);
		}
	}

	void release()
	{
		ready = -1;
		if (!on) {
			return;
		}
		on = false;
		gone = now_s();
		const float z[5] = {};
		buttons(0, 0, z);
		push(false, false);
		say("picohands: %s рука убрана", right ? "правая" : "левая");
	}

	// map: из мира шлема в мир ПК; t: когда рука была такой
	void update(const hands_net_hand &h, const Pose &map, double t, float back)
	{
		if (id == k_unTrackedDeviceIndexInvalid) {
			return;
		}
		const double n = now_s();
		if (!h.idle) {
			release();
			return;
		}
		if (!h.tracked) {
			if (on && n - seen > .7) {
				push(true, false);
			}
			return;
		}
		// Смена контроллер↔рука заставляет SteamVR перечитать раскладки всех программ, а VRChat от частых смен теряет
		// руку (25.12): включаться не спеша, гаснуть сразу
		if (!on) {
			if (ready < 0) {
				ready = n;
			}
			if (n - ready < 1 || n - gone < 4) {
				return;
			}
		}
		const Skeleton s = to_skeleton(h, right);
		if (!on) {
			move.ok = false;
		}
		move.add(n, n - back, t, map * s.device, s.bone);
		lag = back;
		seen = n;
		if (!on) {
			on = true;
			say("picohands: %s рука включена", right ? "правая" : "левая");
		}
		buttons(h.pinching ? 1.f : std::min(.8f, h.pinch), std::min({s.curl[2], s.curl[3], s.curl[4]}), s.curl);
	}

	void publish(bool fingers)
	{ // 250 раз в с: место, поворот и пальцы непрерывны, SteamVR дотягивает их до кадра по скорости
		if (!on || !move.ok) {
			return;
		}
		const double n = now_s();
		if (n - seen > .7) {
			return;
		}
		const Pose d = move.at(n, n - lag);
		const F3 v = move.vel(),
				 w = rot(inv(d.q), move.ang()); /* вращение: в осях самого устройства, как у родного драйвера */
		if (fingers) {
			const Pose *q = move.bones(n);
			VRBoneTransform_t b[31];
			for (int i = 0; i < 31; i++) {
				const auto &x = q[i];
				b[i] = {{x.p.x, x.p.y, x.p.z, 1}, {x.q.w, x.q.x, x.q.y, x.q.z}};
			}
			auto *I = VRDriverInput();
			I->UpdateSkeletonComponent(skel, VRSkeletalMotionRange_WithController, b, 31);
			I->UpdateSkeletonComponent(skel, VRSkeletalMotionRange_WithoutController, b, 31);
		}
		pose.qRotation = {d.q.w, d.q.x, d.q.y, d.q.z};
		for (int i = 0; i < 3; i++) {
			pose.vecPosition[i] = (&d.p.x)[i];
			pose.vecVelocity[i] = (&v.x)[i];
			pose.vecAngularVelocity[i] = (&w.x)[i];
		}
		pose.poseTimeOffset = 0;
		push(true, true);
	}
};

struct Provider : IServerTrackedDeviceProvider
{
	std::unique_ptr<Hand> hand[2];
	std::thread th, pub, aln, eye;
	std::mutex mx;
	std::atomic<bool> stop{false};
	SOCKET s = INVALID_SOCKET;

	EVRInitError Init(IVRDriverContext *c) override
	{
		VR_INIT_SERVER_DRIVER_CONTEXT(c);
		lead::dark = setting("dark", 1);
		lead::on();
		timeBeginPeriod(1);
		if (setting("align", 1) > .5f) {
			WSADATA wd;
			WSAStartup(0x202, &wd);
			aln = std::thread([this] { lead::care(stop); });
			if (setting("sight", 1) > .5f) {
				eye = std::thread([this] { lead::look_at(stop); });
			}
		}
		th = std::thread([this] { run(); });
		pub = std::thread([this] {
			for (unsigned i = 0; !stop; i++) {
				{
					std::lock_guard<std::mutex> g(mx);
					for (auto &h : hand) {
						if (h) {
							h->publish(i % 2 == 0);
						}
					}
				}
				Sleep(4);
			}
		});
		return VRInitError_None;
	}

	void Cleanup() override
	{
		stop = true;
		if (eye.joinable()) {
			eye.join();
		}
		if (aln.joinable()) {
			aln.join();
		}
		if (pub.joinable()) {
			pub.join();
		}
		if (th.joinable()) {
			th.join();
		}
		timeEndPeriod(1);
		lead::off();
		VR_CLEANUP_SERVER_DRIVER_CONTEXT();
	}

	const char *const *GetInterfaceVersions() override { return k_InterfaceVersions; }

	void RunFrame() override
	{
		VREvent_t e;
		while (VRServerDriverHost()->PollNextEvent(&e, sizeof e)) {
		}
	}

	bool ShouldBlockStandbyMode() override { return false; }

	void EnterStandby() override {}

	void LeaveStandby() override {}

	void run()
	{
		WSADATA w;
		WSAStartup(0x202, &w);
		s = socket(AF_INET, SOCK_DGRAM, 0);
		DWORD to = 100;
		setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof to);
		BOOL yes = 1;
		setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char *)&yes, sizeof yes);
		char ip[64] = "";
		VRSettings()->GetString("driver_picohands", "headset", ip, sizeof ip);
		if (!ip[0]) {
			strcpy(ip, "255.255.255.255");
		}
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_port = htons(HANDS_PORT);
		inet_pton(AF_INET, ip, &a.sin_addr);
		say("picohands: жду руки со шлема");
		double hello = 0, heard = 0, asked = 0, far_since = 0;
		float yaw = 0, back = .05f;
		F3 shift{};
		int got = 0;
		uint32_t last = 0;
		TrackedDevicePose_t p;
		while (!stop) {
			const double n = now_s();
			if (n - hello > 1) {
				hello = n;
				hands_hello h{HANDS_HELLO, 1};
				sendto(s, (char *)&h, sizeof h, 0, (sockaddr *)&a, sizeof a);
			}
			if (n - asked > 2) {
				asked = n;
				back = std::clamp(setting("hands_back_ms", 50.f), 0.f, 120.f) / 1000;
				const float ms = std::clamp(setting("controller_lead_ms", 22.f), 0.f, 60.f);
				if (std::fabs(ms / 1000 - lead::seconds) > 1e-4f) {
					say("picohands: контроллеры стрима вперёд на %.0f мс", ms);
				}
				lead::seconds = ms / 1000;
				const float tr =
					std::clamp(setting("tracker_lead_ms", 0.f), -60.f, 60.f) /* меньше нуля: предсказывать меньше */;
				if (std::fabs(tr / 1000 - lead::trackers) > 1e-4f) {
					say("picohands: трекеры вперёд на %.0f мс", tr);
				}
				lead::trackers = tr / 1000;
			}
			hands_packet m;
			const int r = recv(s, (char *)&m, sizeof m, 0);
			const double t = now_s();
			if (r != sizeof m || m.magic != HANDS_MAGIC) {
				if (t - heard > .4) {
					std::lock_guard<std::mutex> g(mx);
					for (auto &h : hand) {
						if (h) {
							h->release();
						}
					}
				}
				continue;
			}
			if (heard && t - heard < 1 && (int32_t)(m.seq - last) <= 0) {
				continue;
			}
			last = m.seq;
			heard = t;
			for (int k = 0; k < 2; k++) {
				if (!hand[k] && m.hand[k].idle && m.hand[k].tracked) {
					{
						std::lock_guard<std::mutex> g(mx);
						hand[k] = std::make_unique<Hand>(k);
					}
					VRServerDriverHost()->TrackedDeviceAdded(k ? "PICOHANDS-R" : "PICOHANDS-L",
															 TrackedDeviceClass_Controller, hand[k].get());
				}
			}
			// Миры шлема и ПК отличаются поворотом вокруг вертикали и сдвигом: сверяются по голове, пока она почти не
			// движется
			VRServerDriverHost()->GetRawTrackedDevicePoses(0, &p, 1);
			if (p.bPoseIsValid) {
				const auto &q = p.mDeviceToAbsoluteTracking.m;
				const float *g = m.head;
				const bool level = std::fabs(g[6]) < .85f;
				const float y1 = std::atan2(q[0][2], q[2][2]), y0 = std::atan2(g[2], g[10]);
				float want = y1 - y0;
				want -= 6.2831853f * std::round(want / 6.2831853f);
				const float sp = std::max(m.head_speed,
										  std::hypot(std::hypot(p.vAngularVelocity.v[0], p.vAngularVelocity.v[1]),
													 p.vAngularVelocity.v[2])),
							mv = std::hypot(std::hypot(p.vVelocity.v[0], p.vVelocity.v[1]), p.vVelocity.v[2]);
				if (level && (!got || (sp < .35f && mv < .15f))) {
					auto off = [&](float yw) {
						const float c = std::cos(yw), z = std::sin(yw);
						return F3{q[0][3] - (c * g[3] + z * g[11]), q[1][3] - g[7], q[2][3] - (-z * g[3] + c * g[11])};
					};
					float dy = want - yaw;
					dy -= 6.2831853f * std::round(dy / 6.2831853f);
					const F3 ds = off(want) - shift;
					const bool far_off = std::fabs(dy) > .09f || len(ds) > .1f;
					if (!far_off) {
						far_since = 0;
					} else if (!far_since) {
						far_since = t;
					}
					if (!got || (far_off && t - far_since > .4)) {
						yaw = want;
						shift = off(want);
						got = 1;
						far_since = 0;
						say("picohands: миры сверены: поворот %.1f°, сдвиг %.2f %.2f %.2f", yaw * 57.3f, shift.x,
							shift.y, shift.z);
					} else if (!far_off) {
						const float k = std::max(.01f, 1.f / ++got);
						yaw += dy * k;
						shift = shift + (off(yaw) - shift) * k;
					}
				}
			}
			if (!got) {
				continue;
			}
			const Pose map{shift, {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}};
			std::lock_guard<std::mutex> g(mx);
			for (int k = 0; k < 2; k++) {
				if (hand[k]) {
					hand[k]->update(m.hand[k], map, t - std::clamp(m.age_us / 1e6, 0., .15), back);
				}
			}
		}
		closesocket(s);
		WSACleanup();
	}
};

static Provider provider;

extern "C" __declspec(dllexport) void *HmdDriverFactory(const char *name, int *err)
{
	if (!strcmp(name, IServerTrackedDeviceProvider_Version)) {
		return &provider;
	}
	if (err) {
		*err = VRInitError_Init_InterfaceNotFound;
	}
	return nullptr;
}
