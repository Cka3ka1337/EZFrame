// SPDX-License-Identifier: Unlicense
// maskctl [show] | on | off | lens <град> | fit | time [с] : что видят игры (обзор, маска), включить/выключить,
// подогнать под обзор, время кадра. Игра берёт маску при СВОЁМ запуске
#include <windows.h>
#include <openvr.h>
#include "mask.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace vr;
static const char *const S = "driver_picomask";

int main(int c, char **v)
{
	SetConsoleOutputCP(65001);
	const char *w = c > 1 ? v[1] : "show";
	if (!VR_IsHmdPresent()) {
	}
	DWORD pid = 0;
	(void)pid;
	EVRInitError e = VRInitError_None;
	IVRSystem *s = VR_Init(&e, VRApplication_Background);
	if (e) {
		printf("SteamVR не запущена (%s)\n", VR_GetVRInitErrorAsSymbol(e));
		return 1;
	}
	const double D = 180 / 3.14159265358979323846;
	Fov f[2];
	char m[128] = "", y[128] = "";
	s->GetStringTrackedDeviceProperty(0, Prop_ModelNumber_String, m, sizeof m);
	s->GetStringTrackedDeviceProperty(0, Prop_TrackingSystemName_String, y, sizeof y);
	for (int i = 0; i < 2; i++) {
		float l, r, t, b;
		s->GetProjectionRaw((EVREye)i, &l, &r, &t, &b);
		f[i] = {-std::atan(l) * D, std::atan(r) * D, std::atan(std::max(t, b)) * D, -std::atan(std::min(t, b)) * D};
	}
	EVRSettingsError q = VRSettingsError_None;
	auto F = [&](const char *k, double x) { VRSettings()->SetFloat(S, k, (float)x, &q); };
	if (!strcmp(w, "on") || !strcmp(w, "off")) {
		VRSettings()->SetBool(S, "mask", !strcmp(w, "on"), &q);
		Sleep(2500);
	} else if (!strcmp(w, "lens") && c > 2) {
		F("lens_deg", atof(v[2]));
		Sleep(2500);
	} else if (!strcmp(w, "fit")) {
		F("fov_left", f[0].l);
		F("fov_right", f[0].r);
		F("fov_top", f[0].t);
		F("fov_bottom", f[0].b);
		Sleep(2500);
	}
	if (q) {
		printf("настройка не записалась: %d\n", (int)q);
	}
	uint32_t W = 0, H = 0;
	s->GetRecommendedRenderTargetSize(&W, &H);
	printf("шлем \"%s\" (%s), глаз %ux%u\n", m, y, W, H);
	for (int i = 0; i < 2; i++) {
		const HiddenAreaMesh_t a = s->GetHiddenAreaMesh((EVREye)i, k_eHiddenAreaMesh_Standard);
		printf("%s: обзор влево %.2f вправо %.2f вверх %.2f вниз %.2f; маска: %u треугольников, скрыто %.2f %%\n",
			   i ? "правый" : "левый", f[i].l, f[i].r, f[i].t, f[i].b, a.unTriangleCount,
			   a.pVertexData ? 100 * tri_area((const V2 *)a.pVertexData, a.unTriangleCount * 3) : 0.);
	}
	if (!strcmp(w, "time")) {
		const int N = c > 2 ? atoi(v[2]) : 20;
		const uint32_t p = VRApplications()->GetCurrentSceneProcessId();
		char k[256] = "";
		if (p) {
			VRApplications()->GetApplicationKeyByProcessId(p, k, sizeof k);
		}
		std::vector<double> g, u;
		uint32_t last = 0, drop = 0, rep = 0;
		const ULONGLONG t0 = GetTickCount64();
		while (GetTickCount64() - t0 < (ULONGLONG)N * 1000) {
			Compositor_FrameTiming a[32];
			for (auto &x : a) {
				x.m_nSize = sizeof x;
			}
			const uint32_t n = VRCompositor()->GetFrameTimings(a, 32);
			for (uint32_t i = 0; i < n; i++) {
				if (a[i].m_nFrameIndex <= last) {
					continue;
				}
				last = a[i].m_nFrameIndex;
				if (a[i].m_flTotalRenderGpuMs <= 0) {
					continue;
				}
				g.push_back(a[i].m_flPreSubmitGpuMs + a[i].m_flPostSubmitGpuMs);
				u.push_back(a[i].m_flTotalRenderGpuMs);
				drop += a[i].m_nNumDroppedFrames;
				rep += a[i].m_nNumFramePresents > 1;
			}
			Sleep(100);
		}
		if (g.size() < 20) {
			printf("кадров мало: %zu (игра %s)\n", g.size(), k);
		} else {
			std::sort(g.begin(), g.end());
			std::sort(u.begin(), u.end());
			printf("игра %s, кадров %zu за %d с (%.1f к/с): видеокарта, игра %.2f мс (95 %% %.2f), вместе с SteamVR "
				   "%.2f мс; пропущено %u, повторено %u\n",
				   k, g.size(), N, (double)g.size() / N, g[g.size() / 2], g[g.size() * 95 / 100], u[u.size() / 2], drop,
				   rep);
		}
	}
	VR_Shutdown();
	return 0;
}
