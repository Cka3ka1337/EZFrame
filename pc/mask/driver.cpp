// SPDX-License-Identifier: Unlicense
// driver_picomask: в стриме Steam Link у Pico 4 SteamVR на ПК не знает, что линзы не показывают углы (HiddenArea 0 %).
// Дописывает маску в свойства шлема. Только для чужого шлема с моделью "PICO" и без своей маски. Настройки
// driver_picomask читаются раз в секунду: mask, lens_deg, fov_left/right/top/bottom (обзор левого глаза; у правого
// зеркально; 0 = сам: официальный Steam Link 52,0, SteamOS 53,3; замеры 26.12)
#include <windows.h>
#include <openvr_driver.h>
#include "mask.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
using namespace vr;
static const char *const S = "driver_picomask";

static void say(const char *f, ...)
{
	char b[300];
	va_list a;
	va_start(a, f);
	vsnprintf(b, sizeof b, f, a);
	va_end(a);
	VRDriverLog()->Log(b);
}

static double num(const char *k, double d)
{
	EVRSettingsError e = VRSettingsError_None;
	const float v = VRSettings()->GetFloat(S, k, &e);
	return e ? d : v;
}

static bool flag(const char *k, bool d)
{
	EVRSettingsError e = VRSettingsError_None;
	const bool v = VRSettings()->GetBool(S, k, &e);
	return e ? d : v;
}

struct Provider : IServerTrackedDeviceProvider
{
	ULONGLONG next = 0;
	bool ours = false, told = false;
	double lens = 0;
	Fov fov;
	PropertyContainerHandle_t box = k_ulInvalidPropertyContainer;

	EVRInitError Init(IVRDriverContext *c) override
	{
		VR_INIT_SERVER_DRIVER_CONTEXT(c);
		say("picomask: загружен");
		return VRInitError_None;
	}

	void Cleanup() override { VR_CLEANUP_SERVER_DRIVER_CONTEXT(); }

	const char *const *GetInterfaceVersions() override { return k_InterfaceVersions; }

	bool ShouldBlockStandbyMode() override { return false; }

	void EnterStandby() override {}

	void LeaveStandby() override {}

	void erase(PropertyContainerHandle_t h)
	{
		for (int i = 0; i < 6; i++) {
			VRProperties()->EraseProperty(h, (ETrackedDeviceProperty)(Prop_DisplayHiddenArea_Binary_Start + i));
		}
	}

	void RunFrame() override
	{
		VREvent_t e;
		while (VRServerDriverHost()->PollNextEvent(&e, sizeof e)) {
		}
		const ULONGLONG n = GetTickCount64();
		if (n < next) {
			return;
		}
		next = n + 1000;
		const auto h = VRProperties()->TrackedDeviceToPropertyContainer(k_unTrackedDeviceIndex_Hmd);
		if (h == k_ulInvalidPropertyContainer) {
			return;
		}
		ETrackedPropertyError er = TrackedProp_Success;
		const std::string model = VRProperties()->GetStringProperty(h, Prop_ModelNumber_String, &er);
		if (er || model.empty()) {
			return;
		}
		const std::string sys = VRProperties()->GetStringProperty(h, Prop_TrackingSystemName_String);
		if (h != box) {
			box = h;
			ours = false;
			told = false;
		}
		if (_strnicmp(model.c_str(), "PICO", 4)) {
			if (!told) {
				told = true;
				say("picomask: шлем \"%s\" (%s) не Pico, не вмешиваюсь", model.c_str(), sys.c_str());
			}
			return;
		}
		HmdVector2_t have[96];
		const bool there = VRHiddenArea()->GetHiddenArea(Eye_Left, k_eHiddenAreaMesh_Standard, have, 96, &er) > 0;
		if (there && !ours) {
			if (!told) {
				told = true;
				say("picomask: у шлема \"%s\" (%s) уже есть своя маска, не вмешиваюсь", model.c_str(), sys.c_str());
			}
			return;
		}
		if (!flag("mask", true)) {
			if (ours) {
				erase(h);
				ours = false;
				say("picomask: маска убрана");
			}
			return;
		}
		auto lim = [](double v) { return std::clamp(v, 20., 80.); };
		const double L = lim(num("lens_deg", 52));
		const bool app = VRProperties()->GetStringProperty(h, Prop_SerialNumber_String).rfind("VRLINKHMD", 0) == 0;
		auto side = [&](const char *k) {
			const double v = num(k, 0);
			return v > 0 ? lim(v) : app ? 51.99 : 53.3;
		};
		const Fov f{side("fov_left"), side("fov_right"), side("fov_top"), side("fov_bottom")};
		if (ours && there && L == lens && f == fov) {
			return;
		}
		int bad = 0;
		double part = 0;
		for (int eye = 0; eye < 2; eye++) {
			Fov g = f;
			if (eye) {
				std::swap(g.l, g.r);
			}
			for (int k = 0; k < k_eHiddenAreaMesh_Max; k++) {
				auto m = make_mask(L, g, k);
				static_assert(sizeof(V2) == sizeof(HmdVector2_t));
				if (!k && !eye) {
					part = tri_area(m.data(), m.size());
				}
				const auto r = VRHiddenArea()->SetHiddenArea((EVREye)eye, (EHiddenAreaMeshType)k,
															 (HmdVector2_t *)m.data(), (uint32_t)m.size());
				if (r) {
					bad++;
					say("picomask: глаз %d сетка %d: ошибка %d", eye, k, (int)r);
				}
			}
		}
		if (bad) {
			erase(h);
			next = n + 30000;
			return;
		}
		ours = true;
		lens = L;
		fov = f;
		say("picomask: маска поставлена шлему \"%s\" (%s): скрыто %.2f %%, линза %.1f, обзор %.2f град. (%s)",
			model.c_str(), sys.c_str(), part * 100, L, f.l, app ? "официальный Steam Link" : "другой клиент");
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
