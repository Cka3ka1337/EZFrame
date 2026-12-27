// SPDX-License-Identifier: Unlicense
// pico-recd: удержание кнопки снимка (правый контроллер, 0,8 с) включает и выключает запись (pico-record);
// пока запись идёт, в углу обзора красная точка и время; сообщения скрипта (pico-record.msg) показываются 4 с; вибрация
// на старт и стоп.
#include "pico4_overlay.hpp"
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fstream>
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

static pid_t rec_pid()
{
	pid_t p = 0;
	std::ifstream f(rt("pico-record.pid"));
	f >> p;
	return p > 0 && kill(p, 0) == 0 ? p : 0;
}

static void toggle()
{
	if (fork() == 0) {
		setsid();
		std::string s = std::string(getenv("HOME")) + "/.local/bin/pico-record";
		execl("/bin/bash", "bash", s.c_str(), (char *)nullptr);
		_exit(127);
	}
}

static cairo_surface_t *draw(const std::string &t, bool dot, bool lit)
{
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 768, 96);
	cairo_t *c = cairo_create(s);
	cairo_select_font_face(c, kFont, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(c, 44);
	cairo_text_extents_t e;
	cairo_text_extents(c, t.c_str(), &e);
	double w = e.x_advance + (dot ? 104 : 56), x = (768 - w) / 2;
	cairo_set_source_rgba(c, 0, 0, 0, .72);
	rounded(c, x, 8, w, 80, 24);
	cairo_fill(c);
	if (dot) {
		cairo_set_source_rgba(c, 1, .16, .16, lit ? 1 : .35);
		cairo_arc(c, x + 46, 48, 17, 0, 2 * M_PI);
		cairo_fill(c);
	}
	cairo_set_source_rgb(c, 1, 1, 1);
	cairo_move_to(c, x + (dot ? 76 : 28), 64);
	cairo_show_text(c, t.c_str());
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
	if (int r = vr_open("pico-recd", v, &stop, vr::VRApplication_Overlay)) {
		return r == 2 ? 0 : 1;
	}
	vr::EVRInitError ie;
	auto *in = static_cast<vr::IVRInput *>(v.get_interface(vr::IVRInput_Version, &ie));
	if (!in) {
		return 1;
	}
	vr::VRActionSetHandle_t set = 0, setg = 0;
	vr::VRActionHandle_t hold = 0, holdg = 0, buzz = 0;
	int e1 = in->SetActionManifestPath(argv[1]);
	in->GetActionSetHandle("/actions/rec", &set);
	in->GetActionHandle("/actions/rec/in/record", &hold);
	in->GetActionSetHandle("/actions/recg", &setg);
	in->GetActionHandle("/actions/recg/in/record", &holdg);
	in->GetActionHandle("/actions/rec/out/buzz", &buzz);
	fprintf(stderr, "pico-recd: действия %d\n", e1);
	vr::VROverlayHandle_t o;
	if (v.overlay->CreateOverlay("dualboot.rec", "Recording", &o) != vr::VROverlayError_None) {
		return 1;
	}
	v.overlay->SetOverlayWidthInMeters(o, .42f);
	vr::HmdMatrix34_t m = {{{1, 0, 0, 0}, {0, 1, 0, .80f}, {0, 0, 1, -1.1f}}};
	v.overlay->SetOverlayTransformTrackedDeviceRelative(o, vr::k_unTrackedDeviceIndex_Hmd, &m);
	v.overlay->SetOverlaySortOrder(o, 200);
	Gpu g;
	Texture tx;
	if (!gpu_create(g, v.compositor, "pico-recd") || !texture_create(g, tx, 768, 96)) {
		fprintf(stderr, "pico-recd: нет Vulkan\n");
		return 1;
	}
	auto pulse = [&](float s) {
		in->TriggerHapticVibrationAction(buzz, 0, s, 160, 1, vr::k_ulInvalidInputValueHandle);
	};
	double down = 0, start = 0, msg_until = 0, last = 0;
	bool fired = false, was = false;
	std::string msg, shown;
	const std::string mf = rt("pico-record.msg");
	unlink(mf.c_str());
	while (!stop) {
		vr::VREvent_t ev;
		while (v.system->PollNextEvent(&ev, sizeof ev)) {
			if (ev.eventType == vr::VREvent_Quit) {
				stop = 1;
			}
		}
		// обычный набор (не доходит при открытой панели) и глобальный (доходит, если steamvr.globalActionSetPriority)
		vr::VRActiveActionSet_t a[2]{};
		a[0].ulActionSet = set;
		a[0].nPriority = 1;
		a[1].ulActionSet = setg;
		a[1].nPriority = vr::k_nActionSetOverlayGlobalPriorityMin + 1;
		int ue = in->UpdateActionState(a, sizeof a[0], 1);
		vr::InputDigitalActionData_t d{}, dg{};
		int de = in->GetDigitalActionData(hold, &d, sizeof d, vr::k_ulInvalidInputValueHandle),
			ge = in->GetDigitalActionData(holdg, &dg, sizeof dg, vr::k_ulInvalidInputValueHandle);
		int act = d.bActive | dg.bActive << 1 | (ue ? 4 : 0) | (de ? 8 : 0) | (ge ? 16 : 0);
		static int pact = -1;
		if (act != pact) {
			fprintf(stderr, "pico-recd: ввод обычный=%d глобальный=%d ошибки %d/%d/%d\n", d.bActive, dg.bActive, ue, de,
					ge);
			pact = act;
		}
		bool pr = (d.bActive && d.bState) || (dg.bActive && dg.bState);
		static bool ppr;
		if (pr != ppr) {
			fprintf(stderr, "pico-recd: кнопка %d (обычный %d, глобальный %d)\n", pr, d.bState, dg.bState);
			ppr = pr;
		}
		double n = now_s();
		if (pr) {
			if (down == 0) {
				down = n;
				fired = false;
			}
			(void)fired; /* удержание ловит только драйвер: вдвоём запускали две записи в один файл */
		} else {
			down = 0;
		}
		static time_t hm;
		static long hn;
		struct stat hs;
		static bool hfirst = true;
		static double toggled = -9;
		if (stat(rt("pico4-capture-hold").c_str(), &hs) == 0) {
			if (!hfirst && (hs.st_mtim.tv_sec != hm || hs.st_mtim.tv_nsec != hn) && n - toggled > 1.5) {
				pulse(.12f);
				fprintf(stderr, "pico-recd: удержание (драйвер)\n");
				toggled = n;
				toggle();
			}
			hm = hs.st_mtim.tv_sec;
			hn = hs.st_mtim.tv_nsec;
		}
		hfirst = false;
		if (n - last > .25) {
			last = n;
			bool r = rec_pid() != 0;
			if (r && !was) {
				start = n;
				pulse(.25f);
			}
			if (!r && was) {
				pulse(.5f);
			}
			was = r;
			struct stat st;
			if (stat(mf.c_str(), &st) == 0) {
				std::ifstream f(mf);
				std::getline(f, msg);
				f.close();
				unlink(mf.c_str());
				msg_until = n + 4;
			}
			std::string t;
			bool lit = true;
			if (n < msg_until) {
				t = msg;
			} else if (r) {
				int s = (int)(n - start);
				char b[32];
				snprintf(b, sizeof b, "REC %d:%02d", s / 60, s % 60);
				t = b;
				lit = s % 2 == 0;
			}
			if (t != shown) {
				shown = t;
				if (t.empty()) {
					v.overlay->HideOverlay(o);
				} else {
					cairo_surface_t *s = draw(t, r, lit);
					texture_show(g, tx, s, v.overlay, o);
					cairo_surface_destroy(s);
					v.overlay->ShowOverlay(o);
				}
			}
		}
		usleep(down != 0 ? 30000 : 60000);
	}
	v.overlay->DestroyOverlay(o);
	v.shutdown();
	return 0;
}
