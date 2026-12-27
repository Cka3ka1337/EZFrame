// Copyright 2026, overpressure contributors.
// SPDX-License-Identifier: BSL-1.0
/*
 * overpressure-settings: Overpressure Settings, a tab in SteamVR's dashboard (docs/session.md#settings)
 * for what the PICO 4 cannot do the Steam Frame's way, laid out and coloured as SteamVR's own settings
 * (pico4_ui.hpp): the pages in a list at the side, always one press away, the page beside it.
 *
 * - Lens distance. The lenses have no wheel, and SteamVR shows the IPD when it changes but has no
 *   control that sets it: a slider, buttons for half a millimetre, the thumbstick (left and right),
 *   and four presets for people taking turns (a press moves the lenses, holding one stores the
 *   distance in it), from 58 to 72 mm as on PICO OS: closer than 62 mm only after its warning's box
 *   is ticked (pico4_panel_gate). pico4-lens moves the lenses, and the driver hands the new distance
 *   to SteamVR.
 * - Controllers. SteamVR cannot pair the PICO 4's controllers: each one's state, and Pair for a
 *   missing one, through the driver's pairing socket (pico4_station.h), while the page says what to
 *   press. With no controller connected 20 s after the start, the laser cannot reach anything: the
 *   pairing comes up in front of the wearer and the station listens for one controller after the
 *   other (pico4_pair_ui.hpp, as the setup's first step). pico4-onboarding pairs them itself during
 *   the first-run setup.
 * - Updates. The system's updates come from overpressure's updater, not Valve's: the installed
 *   release, a newer one on its channel with its notes, the download's progress (it goes on with the
 *   dashboard closed), Restart and install, and a failure's reason with Try again. The page reads
 *   `overpressure-update status` while it shows and starts the updater's units
 *   (overpressure-update@STEP.service), which the session may start (overpressure-base's polkit rule).
 * - About. Every part's version in one list: the system's release and commit, overpressure, the
 *   recovery, the packages release, the kernel, SteamVR, Mesa and the headset's driver.
 *
 * In Steam's language, with the texts of pico4-onboarding.strings. Nothing of Valve's is linked:
 * libopenvr_api.so is opened at run time.
 *
 *   overpressure-settings [--render DIR [LANGUAGE]]
 *
 * --render draws the pages into DIR as PNG files, without SteamVR, in LANGUAGE (Steam's name), and
 * fails when two of a page's texts overlap.
 */
#include "pico4_pair_ui.hpp"
#include "pico4_pairing.h"
#include "pico4_panels.hpp"
#include "pico4_settings.h"
#include "pico4_ui.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

namespace {

using namespace pico4_overlay;
using namespace pico4_panels;
using namespace pico4_ui;

volatile sig_atomic_t g_stop;

void
stop_requested(int)
{
	g_stop = 1;
}

//! Seconds both controllers stay shown on the panel in front before it goes.
constexpr double kBothShown = 3.0;

//! The controls, as their boxes register while a page draws (pico4_ui_hits.h).
enum Id
{
	kTileLenses = 1, //!< the side list's rows
	kTileControllers,
	kTileClarity,
	kTileSofa,
	kTileFloor,
	kTileClocks,
	kTileUpdates,
	kTileAbout,
	kLensMinus,
	kLensPlus,
	kLensSlider,
	kLensWarning,
	kLensKeep,
	kPreset0,
	kPairLeft = kPreset0 + PICO4_PANEL_PRESETS,
	kPairRight,
	kUnpairLeft,
	kUnpairRight,
	kUnpairCancel,
	kUnpairConfirm,
	kUpdateAction,
	kFrontClose,
	kBackground,
	kNight,
	kSofaMark,
	kSofaShow,
	kSofaFill, //!< The furniture's fill
	kFloorMeasure,
	kFloorUp,
	kFloorDown,
	kFloorUndo,
	kHandsOn,
	kHandsAlways,
	kHandsBones,
	kClarity0,
	kPredict0 = kClarity0 + 5,
	kClockMinus0 = kPredict0 + 7,
	kClockPlus0 = kClockMinus0 + 4,
	kClocksApply = kClockPlus0 + 4,
	kClocksStock,
};

//! The picture sizes offered, in percent of the panel's side (monado-steamvr-scanout.patch); 100 is off.
constexpr int kClarity[] = {100, 90, 85, 75, 70};
constexpr int kClarityCount = sizeof(kClarity) / sizeof(kClarity[0]);
static_assert(kClarityCount == 5, "kPredict0 follows the sizes' controls");
//! The head pose's lead offered, ms (pico4_hmd.c takes it up within a second).
constexpr int kPredict[] = {0, 3, 6, 9, 12, 15, 18};
constexpr int kPredictCount = sizeof(kPredict) / sizeof(kPredict[0]);
static_assert(kPredictCount == 7, "kClockMinus0 follows the leads' controls");

/*!
 * The clocks' limits offered, MHz, 0 ends each list. The preset is a file of the user's
 * (~/.config/pico4-clocks, the four numbers); pico4-clocks.service, as root, checks it against the
 * same lists, puts it in force when asked and says what runs (/run/pico4-clocks.state). Every start is stock.
 */
struct Clock
{
	const char *key;
	int stock;
	int steps[12];
};
constexpr int kClockCount = 4;
constexpr Clock kClocks[kClockCount] = {
    {"clocks_decoder", 444, {444, 480, 500, 532, 564, 580, 600, 620, 640, 664}},
    {"clocks_big", 1958, {1382, 1574, 1766, 1958, 2054, 2150, 2246, 2342, 2419}},
    {"clocks_prime", 1977, {1401, 1632, 1862, 1977, 2073, 2265, 2457, 2649, 2841}},
    {"clocks_gpu", 587, {305, 400, 441, 490, 525, 587}},
};
enum Heat
{
	kHeatCpu,
	kHeatGpu,
	kHeatDecoder,
	kHeatBattery,
	kHeatCount
};

struct Clocks
{
	int preset[kClockCount] = {444, 1958, 1977, 587};
	int running[kClockCount] = {444, 1958, 1977, 587};
	std::string state; //!< stock, on, wait (for the decoder to be free), hot; empty: the service does not answer
	double heat[kHeatCount] = {};
	int rpm = 0;
	bool failed = false;
	double next = 0; //!< when to read again
};

struct Clarity
{
	int chosen = 100;  //!< for the next start
	int running = 100; //!< read when this panel started, with SteamVR
	bool failed = false;
	int predict = 6;        //!< The head pose's lead, ms.
	bool night = false;     //!< The night view (pico-night.service) runs.
	int sofa = -1;          //!< The sofa's outline (pico-sofa.service): -1 off, 0 not marked yet, 1 marked, 2 being marked.
	bool sofa_fill = true;  //!< The furniture is filled, not only outlined.
	int floor = 0;          //!< The floor from a controller (pico-sofa): -1 no program, 0 nothing yet, 1 waits, 2 set, 3 gave up.
	double floor_mm = 0;    //!< How far it moved, up positive, mm.
	double floor_next = 0;  //!< When to read it again.
	bool hands_on = true, hands_always = false, hands_bones = false; //!< Hand tracking (pico-hands-view).
	bool background = true; //!< SteamVR's surroundings (steamvr.environmentMode), switched live
};

struct Lenses
{
	double mm = 0;      //!< What the driver reports; 0 before the first reading.
	double target = 0;  //!< Where the lenses are going, or a slider being dragged; 0: nowhere.
	double presets[PICO4_PANEL_PRESETS] = {};
	int pressed_preset = -1;
	bool stored = false; //!< The pressed preset was just stored.
	double pressed_at = 0;
	const char *message = nullptr; //!< a failure's text key
	pid_t mover = -1;
	double pending = 0; //!< A move asked for while another one runs.
	bool warning = false;   //!< The warning below 62 mm shows (pico4_panel_warning_after).
	bool confirmed = false; //!< Its box is ticked: closer than 62 mm goes, until the page closes.
	double drag_from = 0;   //!< Where the slider's drag started; 0: no drag.
	double slider_x0 = 0, slider_x1 = 1; //!< The slider's ends, as last drawn.
	bool keep = true;       //!< Lenses knocked away (by the nose) are moved back.
	double wanted = 0;      //!< Where they belong: the last distance chosen, by any program.
	timespec moved_at = {}; //!< pico4-lens's announcement of it that was read last.
	bool returning = false; //!< The move running only brings them back.
	bool placed = false;    //!< The first distance read has been compared with it.
	double returns_from = 0, next_return = 0; //!< The ten minutes counted, and the earliest next one.
	int returns = 0;        //!< How many in them.
};

struct Controllers
{
	bool known = false; //!< The driver answered a status.
	bool left = false, right = false;
	bool left_paired = false, right_paired = false; //!< connected, or paired but away
	int pairing = 0; //!< The hand being paired: 1 left, 2 right.
	double pairing_at = 0;
	int last_hands_free = 0;
	bool hands_free = false; //!< Pairing started because no controller was there.
	const char *message = nullptr; //!< a failure's text key
	int battery[2] = {-1, -1}; //!< each hand's battery level (0-5) while connected, -1 unknown
	int confirm = 0;   //!< The hand whose Unpair waits for its confirmation: 1 left, 2 right.
	int unpairing = 0; //!< The hand being unpaired: asked, then the driver's request running.
};

//! The notice in front of the wearer: its text key, and when it came up (0: none showing).
struct Notice
{
	const char *key = nullptr;
	double at = 0;
};

//! A program run beside the loop: its output read as it comes, its end found without waiting.
struct Child
{
	pid_t pid = -1;
	int fd = -1;
	std::string out;
	int status = -1; //!< its exit status once it ended; -1 for a signal

	//! Start @p argv (stdout kept with @p capture, else dropped); false when it could not start.
	bool start(const char *const argv[], bool capture)
	{
		int p[2] = {-1, -1};
		if (capture && pipe2(p, O_CLOEXEC) != 0) {
			return false;
		}
		pid = fork();
		if (pid == 0) {
			const int null = open("/dev/null", O_RDWR);
			dup2(capture ? p[1] : null, 1);
			dup2(null, 2);
			execvp(argv[0], const_cast<char *const *>(argv));
			_exit(127);
		}
		if (capture) {
			close(p[1]);
			if (pid < 0) {
				close(p[0]);
			} else {
				fcntl(p[0], F_SETFL, O_NONBLOCK);
				fd = p[0];
			}
		}
		out.clear();
		status = -1;
		return pid > 0;
	}

	//! True once it ended, in this call: its output is in out, its exit status in status.
	bool poll()
	{
		if (pid <= 0) {
			return false;
		}
		if (fd >= 0) {
			char buf[4096];
			ssize_t n;
			while ((n = read(fd, buf, sizeof(buf))) > 0) {
				out.append(buf, (size_t)n);
			}
			if (n == 0) {
				close(fd);
				fd = -1;
			}
		}
		int st;
		if (fd >= 0 || waitpid(pid, &st, WNOHANG) != pid) {
			return false;
		}
		pid = -1;
		status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
		return true;
	}

	bool active() const { return pid > 0; }
};

struct Updates
{
	struct pico4_updates status = {};
	const char *message = nullptr; //!< a failure's text key
	Child reader;  //!< overpressure-update status
	Child starter; //!< systemctl start of a step's unit
	double next = 0; //!< when to read the status again
	long long started = 0; //!< when a step's button was let go (seconds since 1970), until the updater answers
	double animated = 0;   //!< when the moving parts were last drawn
};

//! Every part's version, read when the About page opens (and the release for the home's facts).
struct About
{
	std::string release, commit, overpressure, flavour, recovery, packages, kernel, linux_release, steamvr, mesa, driver;
	int first = 0; //!< the list's first row shown
};

struct State
{
	enum pico4_settings_page page = PICO4_SETTINGS_LENSES;
	Lenses lens;
	Controllers ctl;
	Updates up;
	About about;
	Clarity clarity;
	Clocks clocks;
	struct pico4_hits hits;       //!< the tab's controls, as last drawn
	struct pico4_hits front_hits; //!< the panel in front's
	int hover = PICO4_HIT_NONE, pressed = PICO4_HIT_NONE;
	int front_hover = PICO4_HIT_NONE, front_pressed = PICO4_HIT_NONE;
};

//! Seconds a step shows from its press without the updater's word, before the old status counts again.
constexpr long long kStepHold = 10;
//! Seconds between frames of what moves.
constexpr double kAnimation = 1.0 / 15;
//! The About list's rows shown at once.
constexpr int kAboutRows = 6;

std::string
clarity_path()
{
	return home_path("/.config") + "/pico4-scanout";
}

int
read_clarity()
{
	int percent = 100;
	FILE *f = fopen(clarity_path().c_str(), "re");
	if (f != nullptr) {
		if (fscanf(f, "%d", &percent) != 1 || percent < 50 || percent > 100) {
			percent = 100;
		}
		fclose(f);
	}
	return percent;
}

//! Keep @p percent for the next start: the driver reads the file; without it the picture is the panel's size.
bool
write_clarity(int percent)
{
	const std::string path = clarity_path(), part = path + ".new";
	if (percent == 100) {
		return unlink(path.c_str()) == 0 || errno == ENOENT;
	}
	mkdir(home_path("/.config").c_str(), 0755);
	FILE *f = fopen(part.c_str(), "we");
	if (f == nullptr) {
		return false;
	}
	const bool written = fprintf(f, "%d\n", percent) > 0;
	return (fclose(f) == 0) && written && rename(part.c_str(), path.c_str()) == 0;
}

//! Keep the surroundings on or off for the next starts: the image's settings step turns them on at each one.
bool
write_background(bool on)
{
	const std::string path = home_path("/.config") + "/pico4-background";
	mkdir(home_path("/.config").c_str(), 0755);
	FILE *f = fopen(path.c_str(), "we");
	if (f == nullptr) {
		return false;
	}
	const bool written = fprintf(f, "%d\n", on ? 1 : 0) > 0;
	return fclose(f) == 0 && written;
}

//! The head pose's lead in force, ms: the file's, else what SteamVR's unit sets (6 here).
int
read_predict()
{
	int ms = 6;
	FILE *f = fopen((home_path("/.config") + "/pico4-predict").c_str(), "re");
	if (f != nullptr) {
		if (fscanf(f, "%d", &ms) != 1) {
			ms = 6;
		}
		fclose(f);
	}
	return ms;
}

bool
write_predict(int ms)
{
	const std::string path = home_path("/.config") + "/pico4-predict", part = path + ".new";
	mkdir(home_path("/.config").c_str(), 0755);
	FILE *f = fopen(part.c_str(), "we");
	if (f == nullptr) {
		return false;
	}
	const bool written = fprintf(f, "%d\n", ms) > 0;
	return fclose(f) == 0 && written && rename(part.c_str(), path.c_str()) == 0;
}

std::string
runtime_path(const char *name)
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	return std::string(dir != nullptr ? dir : "/run/user/1000") + "/" + name;
}

//! What pico-sofa says of itself while it runs.
int
read_sofa()
{
	int state = -1;
	if (FILE *f = fopen(runtime_path("pico-sofa.state").c_str(), "re")) {
		if (fscanf(f, "%d", &state) != 1) {
			state = -1;
		}
		fclose(f);
	}
	return state;
}

//! The floor's state and how far it moved, as pico-sofa writes them.
void
read_floor(Clarity &c)
{
	c.floor = -1;
	c.floor_mm = 0;
	if (FILE *f = fopen(runtime_path("pico-floor.state").c_str(), "re")) {
		if (fscanf(f, "%d %lf", &c.floor, &c.floor_mm) != 2) {
			c.floor = -1;
		}
		fclose(f);
	}
}

//! Ask pico-sofa for something about the floor: "measure", "undo", or millimetres up.
void
ask_floor(const char *what)
{
	const std::string path = runtime_path("pico-floor.req"), part = path + ".new";
	if (FILE *f = fopen(part.c_str(), "we")) {
		fputs(what, f);
		if (fclose(f) == 0) {
			rename(part.c_str(), path.c_str());
		}
	}
}

//! The furniture's fill: "0" in this file is off (pico-sofa reads it, SteamVR's room setup window switches it too).
std::string
sofa_fill_path()
{
	const char *home = getenv("HOME");
	return std::string(home != nullptr ? home : "/home/steamos") + "/.config/pico4-sofa-fill";
}

bool
read_sofa_fill()
{
	int on = 1;
	if (FILE *f = fopen(sofa_fill_path().c_str(), "re")) {
		if (fscanf(f, "%d", &on) != 1) {
			on = 1;
		}
		fclose(f);
	}
	return on != 0;
}

//! Hand tracking's switches, a number in a file each (pico-hands-view reads them every second).
constexpr const char *kHandsFile = "/.config/pico4-hands", *kHandsAlwaysFile = "/.config/pico4-hands-always",
                     *kHandsBonesFile = "/.config/pico4-hands-bones";

bool
read_switch(const char *file, bool unset)
{
	int on = unset ? 1 : 0;
	if (FILE *f = fopen(home_path(file).c_str(), "re")) {
		if (fscanf(f, "%d", &on) != 1) {
			on = unset ? 1 : 0;
		}
		fclose(f);
	}
	return on != 0;
}

void
flip_switch(const char *file, bool &value)
{
	if (FILE *f = fopen(home_path(file).c_str(), "we")) {
		fprintf(f, "%d\n", value ? 0 : 1);
		if (fclose(f) == 0) {
			value = !value;
		}
	}
}

std::string
clocks_path()
{
	return home_path("/.config") + "/pico4-clocks";
}

void
read_clocks_preset(Clocks &q)
{
	int v[kClockCount];
	FILE *f = fopen(clocks_path().c_str(), "re");
	if (f == nullptr) {
		return;
	}
	if (fscanf(f, "%d %d %d %d", &v[0], &v[1], &v[2], &v[3]) == kClockCount) {
		for (int i = 0; i < kClockCount; i++) {
			for (const int step : kClocks[i].steps) {
				if (step != 0 && step == v[i]) {
					q.preset[i] = step;
				}
			}
		}
	}
	fclose(f);
}

bool
write_clocks_preset(const Clocks &q)
{
	const std::string path = clocks_path(), part = path + ".new";
	mkdir(home_path("/.config").c_str(), 0755);
	FILE *f = fopen(part.c_str(), "we");
	if (f == nullptr) {
		return false;
	}
	const bool written = fprintf(f, "%d %d %d %d\n", q.preset[0], q.preset[1], q.preset[2], q.preset[3]) > 0;
	return fclose(f) == 0 && written && rename(part.c_str(), path.c_str()) == 0;
}

//! Ask the service for the preset ("apply") or for the stock clocks ("stock").
bool
ask_clocks(const char *what)
{
	const std::string path = runtime_path("pico4-clocks.req"), part = path + ".new";
	FILE *f = fopen(part.c_str(), "we");
	if (f == nullptr) {
		return false;
	}
	const bool written = fprintf(f, "%s\n", what) > 0;
	return fclose(f) == 0 && written && rename(part.c_str(), path.c_str()) == 0;
}

//! What runs, by the service, and the heat, by the kernel's sensors (the hottest of each kind).
void
read_clocks(Clocks &q)
{
	q.state.clear();
	struct stat st;
	const char *state_file = "/run/pico4-clocks.state";
	if (FILE *f = fopen(state_file, "re")) {
		char word[16];
		int v[kClockCount];
		// Written every second: an old one is a service that stopped.
		if (fstat(fileno(f), &st) == 0 && time(nullptr) - st.st_mtime < 10 &&
		    fscanf(f, "%15s %d %d %d %d", word, &v[0], &v[1], &v[2], &v[3]) == 1 + kClockCount) {
			q.state = word;
			for (int i = 0; i < kClockCount; i++) {
				q.running[i] = v[i];
			}
		}
		fclose(f);
	}
	for (double &h : q.heat) {
		h = 0;
	}
	for (int z = 0; z < 64; z++) {
		const std::string dir = "/sys/class/thermal/thermal_zone" + std::to_string(z);
		char type[64] = "";
		long milli = 0;
		FILE *f = fopen((dir + "/type").c_str(), "re");
		if (f == nullptr) {
			break;
		}
		const bool named = fscanf(f, "%63s", type) == 1;
		fclose(f);
		const int kind = !named                              ? -1
		                 : strncmp(type, "cpu", 3) == 0      ? kHeatCpu
		                 : strncmp(type, "gpu", 3) == 0      ? kHeatGpu
		                 : strncmp(type, "video", 5) == 0    ? kHeatDecoder
		                 : strncmp(type, "battery", 7) == 0  ? kHeatBattery
		                                                     : -1;
		if (kind < 0 || (f = fopen((dir + "/temp").c_str(), "re")) == nullptr) {
			continue;
		}
		if (fscanf(f, "%ld", &milli) == 1) {
			q.heat[kind] = std::max(q.heat[kind], milli / 1000.0);
		}
		fclose(f);
	}
	q.rpm = 0;
	if (FILE *f = fopen("/run/pico4-fan/state.json", "re")) {
		char text[1024];
		const size_t n = fread(text, 1, sizeof(text) - 1, f);
		text[n] = '\0';
		fclose(f);
		if (const char *at = strstr(text, "\"rpm\":")) {
			q.rpm = atoi(at + 6);
		}
	}
}

//! Whether the night view runs: it keeps this file while it does.
bool
night_on()
{
	const char *dir = getenv("XDG_RUNTIME_DIR");
	return access((std::string(dir != nullptr ? dir : "/run/user/1000") + "/pico-night.on").c_str(), F_OK) == 0;
}

//! The lens settings' file @p name.
std::string
lens_path(const char *name)
{
	const std::string config = home_path("/.config"), dir = config + "/pico4-lens";
	mkdir(config.c_str(), 0755);
	mkdir(dir.c_str(), 0755);
	return dir + "/" + name;
}

std::string
presets_path()
{
	return lens_path("presets");
}

//! The number in the lens settings' file @p name, @p none without one.
double
lens_number(const char *name, double none)
{
	double v = none;
	if (FILE *f = fopen(lens_path(name).c_str(), "re")) {
		if (fscanf(f, "%lf", &v) != 1) {
			v = none;
		}
		fclose(f);
	}
	return v;
}

// -- Reading what the About page and the home show -----------------------------------------------------

//! The version of the first of @p names that pacman's database of the image holds, "" when none.
std::string
package_version(std::initializer_list<const char *> names)
{
	for (const char *db : {"/usr/lib/holo/pacmandb/local", "/var/lib/pacman/local"}) {
		DIR *d = opendir(db);
		if (d == nullptr) {
			continue;
		}
		std::string found;
		while (dirent *e = readdir(d)) {
			char v[96];
			for (const char *name : names) {
				if (found.empty() && pico4_about_package(e->d_name, name, v, sizeof(v))) {
					found = v;
				}
			}
		}
		closedir(d);
		if (!found.empty()) {
			return found;
		}
	}
	return "";
}

std::string
json_text(const std::string &json, const char *key)
{
	char out[160];
	return pico4_json_field(json.c_str(), key, out, sizeof(out)) ? out : "";
}

std::string
version_value(const std::string &file, const char *key)
{
	char out[160];
	return pico4_about_value(file.c_str(), key, out, sizeof(out)) ? out : "";
}

void
read_about(About &a, bool everything)
{
	const std::string release = read_file("/usr/lib/overpressure/release.json"), version = read_file("/usr/share/pico4/version");
	a.release = json_text(release, "version");
	a.commit = json_text(release, "commit");
	a.overpressure = json_text(release, "overpressure");
	a.flavour = json_text(release, "flavour");
	if (a.release.empty()) {
		a.release = version_value(version, "version");
	}
	if (!everything) {
		return;
	}
	a.recovery = json_text(read_file("/data/var/lib/overpressure/recovery.json"), "overpressure");
	a.packages = version_value(version, "packages");
	a.kernel = version_value(version, "kernel");
	struct utsname u;
	a.linux_release = uname(&u) == 0 ? u.release : "";
	a.steamvr = package_version({"deckard-steamvr-rel", "steamvr"});
	a.mesa = package_version({"deckard-mesa-linux-aarch64", "mesa"});
	a.driver = package_version({"pico4-monado"});
}

//! The system's name as the owner knows it: its flavour.
std::string
flavour_name(const std::string &key)
{
	return key == "overpressure-os" ? "overpressure OS" : "SteamOS";
}

// -- Lenses ---------------------------------------------------------------------------------------------

void
start_move(Lenses &l, double mm, bool back = false)
{
	if (l.mover > 0) {
		l.pending = mm;
		return;
	}
	char value[16];
	snprintf(value, sizeof(value), "%.2f", mm);
	pid_t pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_WRONLY);
		dup2(null, 1);
		if (back) {
			setenv("PICO4_LENS_QUIET", "1", 1); // no new place: SteamVR need not hear of it
		}
		execlp("pico4-lens", "pico4-lens", "set", value, (char *)nullptr);
		_exit(127);
	}
	if (pid < 0) {
		l.message = "lens_move_failed";
		return;
	}
	l.mover = pid;
	l.returning = back;
	l.target = mm;
	l.message = nullptr;
}

//! A move from @p from to @p mm through the gate below 62 mm: held there, it shows the warning instead.
void
request_move(Lenses &l, double from, double mm)
{
	bool refused;
	const double to = pico4_panel_gate(from, mm, l.confirmed, &refused);
	l.warning = pico4_panel_warning_after(l.warning, refused, to);
	if (fabs(to - from) >= 0.01) {
		start_move(l, to);
	}
}

//! The lenses belong at @p mm from now on, in the next session too.
void
keep_at(Lenses &l, double mm)
{
	l.wanted = std::min(PICO4_PANEL_MM_MAX, std::max(PICO4_PANEL_MM_MIN, mm));
	if (FILE *f = fopen(lens_path("wanted").c_str(), "we")) {
		fprintf(f, "%.2f\n", l.wanted);
		fclose(f);
	}
}

//! pico4-lens says where it moves the lenses (pico4-lens.moved), whoever ran it: they belong there now.
void
follow_moves(Lenses &l)
{
	const std::string path = runtime_path("pico4-lens.moved");
	struct stat st;
	if (stat(path.c_str(), &st) != 0 ||
	    (st.st_mtim.tv_sec == l.moved_at.tv_sec && st.st_mtim.tv_nsec == l.moved_at.tv_nsec)) {
		return;
	}
	l.moved_at = st.st_mtim;
	double mm = 0;
	if (FILE *f = fopen(path.c_str(), "re")) {
		if (fscanf(f, "%lf", &mm) == 1 && fabs(mm - l.wanted) >= 0.01) {
			keep_at(l, mm);
		}
		fclose(f);
	}
}

/*!
 * The driver found the lenses away from their place without a move (pico4-lens.knocked holds where): move them
 * back. A nose that keeps pressing wins: at most four times in ten minutes, ten seconds apart. Closer than
 * 62 mm they never move by themselves unless the warning is accepted, and lenses more than 3 mm away were
 * put there by something else.
 */
void
return_knocked(Lenses &l, double now, bool busy)
{
	const std::string path = runtime_path("pico4-lens.knocked");
	FILE *f = fopen(path.c_str(), "re");
	if (f == nullptr) {
		return;
	}
	double at = 0;
	const bool read = fscanf(f, "%lf", &at) == 1;
	fclose(f);
	unlink(path.c_str());
	follow_moves(l);
	const double off = fabs(at - l.wanted);
	if (read && l.wanted > 0 && off > 3) {
		keep_at(l, at);
		return;
	}
	if (!read || !l.keep || busy || l.mover > 0 || now < l.next_return || l.wanted <= 0 || off < 0.3 ||
	    (l.wanted < PICO4_PANEL_MM_CLOSE && !l.confirmed)) {
		return;
	}
	if (now - l.returns_from > 600) {
		l.returns_from = now;
		l.returns = 0;
	}
	l.next_return = now + (++l.returns >= 4 ? 600 : 10);
	start_move(l, l.wanted, true);
	printf("overpressure-settings: the lenses were knocked to %.2f mm, back to %.2f\n", at, l.wanted);
	fflush(stdout);
}

//! True when the move ended in this call.
bool
reap_mover(Lenses &l)
{
	int status;
	if (l.mover <= 0 || waitpid(l.mover, &status, WNOHANG) != l.mover) {
		return false;
	}
	l.mover = -1;
	if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) {
		l.message = l.returning ? nullptr : "lens_not_reached";
	}
	if (l.returning && l.pending <= 0) {
		l.target = 0; // back where they were: the distance shown has not changed
	}
	l.returning = false;
	if (l.pending > 0) {
		const double next = l.pending;
		l.pending = 0;
		start_move(l, next);
	}
	return true;
}

//! The distance shown: where the lenses go, else where they are.
double
shown_mm(const Lenses &l)
{
	return l.target > 0 ? l.target : l.mm;
}

// -- Updates -----------------------------------------------------------------------------------------

//! Start the updater's step @p step (its unit, which the session may start), without waiting for it.
void
start_step(Updates &u, const char *step)
{
	const std::string unit = std::string("overpressure-update@") + step + ".service";
	const char *const argv[] = {"systemctl", "start", "--no-block", unit.c_str(), nullptr};
	if (!u.starter.start(argv, false)) {
		u.message = "updates_start_failed";
		return;
	}
	// The step shows at once; the updater's own status takes over as soon as it writes one.
	u.message = nullptr;
	u.started = (long long)time(nullptr);
	u.status.state = pico4_updates_starting(step);
	u.status.part[0] = '\0';
	u.status.done = u.status.total = 0;
	u.next = 0;
}

//! Whether the updates page shows something that moves: a step whose progress cannot be measured (yet).
bool
updates_moving(const struct pico4_updates &s)
{
	return s.state == PICO4_UPDATES_CHECKING || s.state == PICO4_UPDATES_INSTALLING || s.state == PICO4_UPDATES_UNKNOWN ||
	       (s.state == PICO4_UPDATES_DOWNLOADING && s.total <= 0);
}

//! A newer release waits: offered, or downloaded and ready.
bool
update_waits(const struct pico4_updates &s)
{
	return s.state == PICO4_UPDATES_AVAILABLE || s.state == PICO4_UPDATES_READY;
}

//! The text key naming a download's part (the updater's status), nullptr for one this page does not know.
const char *
updates_part(const char *part)
{
	return strcmp(part, "update") == 0     ? "updates_part_update"
	       : strcmp(part, "kernel") == 0   ? "updates_part_kernel"
	       : strcmp(part, "packages") == 0 ? "updates_part_packages"
	                                       : nullptr;
}

// -- Drawing ------------------------------------------------------------------------------------------

/*
 * The frame is SteamVR's settings': the pages in a list at the side, always there, so that each is one press
 * away; the page beside it, its name on top, its rows in cards.
 */
constexpr double kNavW = 330, kNavRowH = 60, kNavTop = 134;
constexpr double kColX = kNavW + 44, kColW = PICO4_SETTINGS_W - kColX - 44; //!< a page's column
constexpr double kContentY = 108, kCardPad = 28, kCardGap = 16, kCtlH = 60;

struct NavRow
{
	int id;
	enum pico4_settings_page page;
	Icon icon;
	const char *key;
};
constexpr NavRow kNavRows[] = {
    {kTileLenses, PICO4_SETTINGS_LENSES, kLenses, "nav_lenses"},
    {kTileClarity, PICO4_SETTINGS_CLARITY, kEye, "clarity_title"},
    {kTileControllers, PICO4_SETTINGS_CONTROLLERS, kController, "controllers_title"},
    {kTileSofa, PICO4_SETTINGS_SOFA, kSofa, "sofa_title"},
    {kTileFloor, PICO4_SETTINGS_FLOOR, kFloor, "floor_title"},
    {kTileClocks, PICO4_SETTINGS_CLOCKS, kGauge, "clocks_title"},
    {kTileUpdates, PICO4_SETTINGS_UPDATES, kDownload, "updates_title"},
    {kTileAbout, PICO4_SETTINGS_ABOUT, kInfo, "about_title"},
};

//! The list row that opens @p page.
int
nav_id(enum pico4_settings_page page)
{
	for (const NavRow &row : kNavRows) {
		if (row.page == page) {
			return row.id;
		}
	}
	return kTileLenses;
}

//! The list of pages: a dot where one wants attention (an update waiting, a controller missing), the release under the name.
void
draw_nav(cairo_t *c, const Frame &f, const State &s, const Texts &t)
{
	set(c, kNav);
	cairo_rectangle(c, 0, 0, kNavW, f.h);
	cairo_fill(c);
	set(c, kWhite);
	pico4_text::line(c, "Overpressure", 30, 34, kNavW - 44, 32, false);
	std::string facts = "PICO 4";
	if (!s.about.release.empty()) {
		facts += "  \xC2\xB7  " + s.about.release.substr(0, s.about.release.find(".dev")); // a build's date is on the About page
	}
	set(c, kMuted);
	pico4_text::line(c, facts, 30, 78, kNavW - 44, 19, false);
	double y = kNavTop;
	for (const NavRow &row : kNavRows) {
		if (row.page == PICO4_SETTINGS_UPDATES) {
			y += 18; // the headset's own pages, apart
		}
		const bool here = s.page == row.page, hover = f.hover == row.id || f.pressed == row.id;
		if (here || hover) {
			set(c, kSelected, here ? 1 : 0.5);
			cairo_rectangle(c, 0, y, kNavW, kNavRowH);
			cairo_fill(c);
		}
		const Rgb ink = here ? kWhite : kNavText;
		icon(c, row.icon, 28, y + (kNavRowH - 28) / 2, 28, here ? kWhite : kMuted);
		// A long name (some languages) takes two lines.
		const std::string name = t.our(row.key);
		const bool wants = (row.page == PICO4_SETTINGS_UPDATES && update_waits(s.up.status)) ||
		                   (row.page == PICO4_SETTINGS_CONTROLLERS && s.ctl.known && !(s.ctl.left && s.ctl.right));
		const double tx = 74, tw = kNavW - tx - (wants ? 42 : 14);
		const double size = text_width(c, name, 23, here) > tw ? 19 : 23;
		const double th = pico4_text::draw(c, name, tx, 0, tw, size, here, pico4_text::kStart, true);
		set(c, ink);
		pico4_text::draw(c, name, tx, y + (kNavRowH - th) / 2, tw, size, here);
		if (wants) {
			cairo_new_path(c);
			cairo_arc(c, kNavW - 24, y + kNavRowH / 2, 7, 0, 2 * M_PI);
			set(c, row.page == PICO4_SETTINGS_UPDATES ? kBlue : kOrange);
			cairo_fill(c);
		}
		pico4_hits_add(f.hits, row.id, 0, y, kNavW, kNavRowH);
		y += kNavRowH;
	}
}

//! The page's name, and at the right what the thumbstick does there.
void
page_title(cairo_t *c, const Frame &f, const std::string &title, Icon hint_icon = kIcons, const std::string &hint = "")
{
	const double right = f.w - 44, mid = 62;
	double hint_w = 0;
	if (!hint.empty()) {
		hint_w = text_width(c, hint, 20, false);
		line_mid(c, hint, right - hint_w, mid, hint_w + 2, 20, false, kMuted);
		icon(c, hint_icon, right - hint_w - 34, mid - 12, 24, kMuted);
		hint_w += 60;
	}
	const double room = right - hint_w - kColX;
	line_mid(c, title, kColX, mid, room, text_width(c, title, 36, true) > room ? 28 : 36, true, kWhite);
}

//! A row with a switch at its end.
struct SwitchRow
{
	int id;
	const char *title, *text;
	bool on;
};

//! Rows of switches in one card at @p y, each as high as its words; the whole row is the switch. Returns the card's height.
double
switch_rows(cairo_t *c, const Frame &f, const Texts &t, double y, const SwitchRow *rows, int count)
{
	const double text_w = kColW - 2 * kCardPad - kSwitchW - 32;
	double heights[8], total = 0;
	for (int i = 0; i < count; i++) {
		heights[i] = 16 + 34 + pico4_text::draw(c, t.our(rows[i].text), 0, 0, text_w, 20, false, pico4_text::kStart, true) + 18;
		total += heights[i];
	}
	group(c, kColX, y, kColW, total);
	double ry = y;
	for (int i = 0; i < count; i++) {
		const SwitchRow &row = rows[i];
		const bool hover = f.hover == row.id || f.pressed == row.id;
		if (hover) {
			fill_box(c, kColX, ry, kColW, heights[i], kGroupR, kHover);
		}
		if (i > 0) {
			row_line(c, kColX + kCardPad, ry, kColW - 2 * kCardPad);
		}
		set(c, kText);
		pico4_text::line(c, t.our(row.title), kColX + kCardPad, ry + 14, text_w, 25, false);
		set(c, kMuted);
		pico4_text::draw(c, t.our(row.text), kColX + kCardPad, ry + 50, text_w, 20, false);
		toggle(c, kColX + kColW - kCardPad - kSwitchW, ry + heights[i] / 2, row.on, hover);
		pico4_hits_add(f.hits, row.id, kColX, ry, kColW, heights[i]);
		ry += heights[i];
	}
	return total;
}

//! The lens distance: the distance large, −, the slider and +; the presets; the warning's room under them.
void
draw_lenses(cairo_t *c, const Frame &f, State &s, const Texts &t)
{
	Lenses &l = s.lens;
	page_title(c, f, t.our("setup_ipd_title"), kStick, t.our("thumb_lr"));
	const double shown = shown_mm(l), pad = kCardPad, inner_w = kColW - 2 * pad;
	const double gy = kContentY, gh = 236;
	group(c, kColX, gy, kColW, gh);
	char value[32];
	snprintf(value, sizeof(value), shown > 0 ? "%.1f" : "\xE2\x80\x94", shown);
	const bool close = shown > 0 && shown < PICO4_PANEL_MM_CLOSE;
	set(c, close ? kOrange : kWhite);
	pico4_text::line(c, value, kColX + pad, gy + 18, 260, 60, false);
	const double vw = text_width(c, value, 60, false);
	set(c, kMuted);
	pico4_text::line(c, t.our("unit_mm"), kColX + pad + vw + 12, gy + 47, 80, 26, false);
	// The range (or a failure) beside it: nothing moves when it shows.
	const double note_x = kColX + pad + 300, note_w = kColW - pad - 300 - pad;
	const std::string note = t.our(l.message != nullptr ? l.message : "setup_ipd_range");
	const double note_h = pico4_text::draw(c, note, note_x, 0, note_w, 21, false, pico4_text::kStart, true);
	set(c, l.message != nullptr ? kBadText : kMuted);
	pico4_text::draw(c, note, note_x, gy + 56 - note_h / 2, note_w, 21, false);
	// −, the slider (the range below 62 mm marked) and +.
	const double ry = gy + 112, bx1 = kColX + kColW - pad - kCtlH;
	button(c, f, kLensMinus, kColX + pad, ry, kCtlH, "", kSecondary, kMinus, kIcons, true, kCtlH);
	button(c, f, kLensPlus, bx1, ry, kCtlH, "", kSecondary, kPlus, kIcons, true, kCtlH);
	l.slider_x0 = kColX + pad + kCtlH + 36;
	l.slider_x1 = bx1 - 36;
	const double mid = ry + kCtlH / 2, sw = l.slider_x1 - l.slider_x0;
	const double warn_x = pico4_panel_slider_x(PICO4_PANEL_MM_CLOSE, l.slider_x0, l.slider_x1);
	fill_box(c, l.slider_x0, mid - 5, sw, 10, 5, kTrack);
	fill_box(c, l.slider_x0, mid - 5, warn_x - l.slider_x0, 10, 5, kWarnLine);
	const struct
	{
		double mm;
		const char *label;
	} marks[] = {{58, "58"}, {PICO4_PANEL_MM_CLOSE, "62"}, {72, "72"}};
	for (const auto &m : marks) {
		const double mx = pico4_panel_slider_x(m.mm, l.slider_x0, l.slider_x1);
		set(c, kMuted);
		pico4_text::draw(c, m.label, mx - 30, mid + 34, 60, 18, false, pico4_text::kCenter);
	}
	if (shown > 0) {
		const double knob = pico4_panel_slider_x(shown, l.slider_x0, l.slider_x1);
		const bool hover = f.hover == kLensSlider || f.pressed == kLensSlider;
		fill_box(c, l.slider_x0, mid - 5, knob - l.slider_x0, 10, 5, close ? kOrange : kBlue);
		cairo_arc(c, knob, mid, hover ? 21 : 18, 0, 2 * M_PI);
		set(c, kWhite);
		cairo_fill(c);
	}
	pico4_hits_add(f.hits, kLensSlider, l.slider_x0 - 20, ry, sw + 40, kCtlH);
	// The presets, for people taking turns.
	const double tile_h = 112, py = gy + gh + kCardGap, ph = 56 + tile_h + 24, tgap = 12;
	group(c, kColX, py, kColW, ph);
	group_label(c, t.our("lens_people"), kColX + pad, py + 20, inner_w);
	const double tw = (inner_w - 3 * tgap) / 4, tile_y = py + 56;
	for (int i = 0; i < PICO4_PANEL_PRESETS; i++) {
		const double tx = kColX + pad + i * (tw + tgap);
		const int id = kPreset0 + i;
		const bool here = l.presets[i] > 0 && shown > 0 && fabs(l.presets[i] - shown) < 0.15;
		const bool hover = f.hover == id || f.pressed == id;
		fill_box(c, tx, tile_y, tw, tile_h, kButtonR, here || hover ? kSelected : kSurface);
		if (here) {
			fill_box(c, tx + tw / 2 - 18, tile_y + tile_h - 7, 36, 3, 1.5, kBlue);
		}
		char number[8];
		snprintf(number, sizeof(number), "%d", i + 1);
		set(c, here ? kText : kMuted);
		pico4_text::draw(c, fill(t.our("lens_preset"), number), tx + 6, tile_y + 14, tw - 12, 19, false, pico4_text::kCenter);
		if (l.pressed_preset == i && l.stored) {
			set(c, kGoodText);
			pico4_text::draw(c, t.our("lens_stored"), tx + 6, tile_y + 50, tw - 12, 24, true, pico4_text::kCenter);
		} else if (l.presets[i] > 0) {
			snprintf(number, sizeof(number), "%.1f", l.presets[i]);
			set(c, here ? kWhite : kText);
			pico4_text::draw(c, number, tx + 6, tile_y + 46, tw - 12, 32, false, pico4_text::kCenter);
		} else {
			set(c, kMuted);
			pico4_text::draw(c, t.our("lens_hold"), tx + 6, tile_y + 46, tw - 12, 18, false, pico4_text::kCenter);
		}
		pico4_hits_add(f.hits, id, tx, tile_y, tw, tile_h);
	}
	if (l.warning) {
		const double wy = py + ph + kCardGap, wh = 104;
		const bool hover = f.hover == kLensWarning || f.pressed == kLensWarning;
		fill_box(c, kColX, wy, kColW, wh, kGroupR, kWarnBg);
		pico4_overlay::rounded(c, kColX + 1, wy + 1, kColW - 2, wh - 2, kGroupR);
		set(c, hover ? kWarnHeading : kWarnLine);
		cairo_set_line_width(c, 2);
		cairo_stroke(c);
		set(c, kWarnText);
		pico4_text::line(c, t.our("lens_close_short"), kColX + pad, wy + 14, inner_w, 21, false);
		tick_box(c, kColX + pad, wy + 54, 32, l.confirmed, kWarnHeading);
		line_mid(c, t.our("lens_closer"), kColX + pad + 46, wy + 70, inner_w - 60, 22, true, kWarnHeading);
		pico4_hits_add(f.hits, kLensWarning, kColX, wy, kColW, wh);
	} else {
		const SwitchRow keep[] = {{kLensKeep, "lens_keep", "lens_keep_text", l.keep}};
		switch_rows(c, f, t, py + ph + kCardGap, keep, 1);
	}
}

//! The picture: its size in the headset's own games, what is shown around it, and how far ahead the head is predicted.
void
draw_clarity(cairo_t *c, const Frame &f, const State &s, const Texts &t)
{
	const Clarity &q = s.clarity;
	page_title(c, f, t.our("clarity_title"));
	const double pad = kCardPad, inner_w = kColW - 2 * pad;
	double y = kContentY;
	const double text_h = pico4_text::draw(c, t.our("clarity_text"), 0, 0, inner_w, 20, false, pico4_text::kStart, true);
	const double seg_y = 54 + text_h + 14, gh = seg_y + kCtlH + 46;
	group(c, kColX, y, kColW, gh);
	set(c, kText);
	pico4_text::line(c, t.our("clarity_label"), kColX + pad, y + 16, inner_w, 25, false);
	set(c, kMuted);
	pico4_text::draw(c, t.our("clarity_text"), kColX + pad, y + 52, inner_w, 20, false);
	std::string labels[kClarityCount > kPredictCount ? kClarityCount : kPredictCount];
	int chosen = -1;
	for (int i = 0; i < kClarityCount; i++) {
		labels[i] = std::to_string(kClarity[i]) + " %";
		chosen = q.chosen == kClarity[i] ? i : chosen;
	}
	segments(c, f, kClarity0, labels, kClarityCount, chosen, kColX + pad, y + seg_y, inner_w, kCtlH);
	const char *note = q.failed ? "clarity_failed" : q.chosen != q.running ? "clarity_restart" : "clarity_running";
	set(c, q.failed ? kBadText : q.chosen != q.running ? kOrange : kMuted);
	pico4_text::line(c, t.our(note), kColX + pad, y + seg_y + kCtlH + 11, inner_w, 19, false);
	y += gh + kCardGap;
	const SwitchRow rows[] = {{kBackground, "background_title", "background_text", q.background},
	                          {kNight, "night_title", "night_text", q.night}};
	y += switch_rows(c, f, t, y, rows, 2) + kCardGap;
	// Tried out live.
	const double seg_w = 440, name_w = inner_w - seg_w - 28;
	const double name_h = pico4_text::draw(c, t.our("predict_title"), 0, 0, name_w, 25, false, pico4_text::kStart, true);
	const double why_h = pico4_text::draw(c, t.our("predict_text"), 0, 0, name_w, 19, false, pico4_text::kStart, true);
	const double ph = std::max(kCtlH + 36, name_h + 4 + why_h + 30);
	group(c, kColX, y, kColW, ph);
	set(c, kText);
	pico4_text::draw(c, t.our("predict_title"), kColX + pad, y + (ph - name_h - why_h - 4) / 2, name_w, 25, false);
	set(c, kMuted);
	pico4_text::draw(c, t.our("predict_text"), kColX + pad, y + (ph - name_h - why_h - 4) / 2 + name_h + 4, name_w, 19, false);
	chosen = -1;
	for (int i = 0; i < kPredictCount; i++) {
		labels[i] = std::to_string(kPredict[i]);
		chosen = q.predict == kPredict[i] ? i : chosen;
	}
	segments(c, f, kPredict0, labels, kPredictCount, chosen, kColX + kColW - pad - seg_w, y + (ph - kCtlH) / 2, seg_w, kCtlH);
}

//! The clocks: the heat, a limit in each row, and the preset put in force or taken back by hand.
void
draw_clocks(cairo_t *c, const Frame &f, const State &s, const Texts &t)
{
	const Clocks &q = s.clocks;
	page_title(c, f, t.our("clocks_title"));
	const double pad = kCardPad, inner_w = kColW - 2 * pad, gy = kContentY, gh = 100;
	group(c, kColX, gy, kColW, gh);
	const char *const names[] = {"clocks_heat_cpu", "clocks_heat_gpu", "clocks_heat_decoder", "clocks_heat_battery", "clocks_heat_fan"};
	const double cw = inner_w / 5;
	for (int i = 0; i < 5; i++) {
		const double cx = kColX + pad + i * cw;
		char value[32];
		const double v = i < kHeatCount ? q.heat[i] : q.rpm;
		if (v <= 0) {
			snprintf(value, sizeof(value), "\xE2\x80\x94");
		} else if (i < kHeatCount) {
			snprintf(value, sizeof(value), "%.0f \xC2\xB0" "C", v);
		} else {
			snprintf(value, sizeof(value), "%d", q.rpm);
		}
		// The battery is warm from 45, the chip hot from 85.
		const bool hot = i < kHeatCount && v >= (i == kHeatBattery ? 45 : 85);
		set(c, hot ? kOrange : kWhite);
		pico4_text::draw(c, value, cx, gy + 14, cw - 6, 32, false, pico4_text::kCenter);
		set(c, kMuted);
		const std::string name = t.our(names[i]);
		pico4_text::draw(c, name, cx, gy + 62, cw - 6, text_width(c, name, 18, false) > cw - 8 ? 15 : 18, false, pico4_text::kCenter);
	}
	const double ry0 = gy + gh + kCardGap, rh = 84, value_w = 130;
	group(c, kColX, ry0, kColW, kClockCount * rh);
	bool differs = false;
	for (int i = 0; i < kClockCount; i++) {
		const Clock &k = kClocks[i];
		const double ry = ry0 + i * rh, by = ry + (rh - kCtlH) / 2, plus_x = kColX + kColW - pad - kCtlH, value_x = plus_x - value_w,
		             minus_x = value_x - kCtlH, name_w = minus_x - kColX - pad - 16;
		if (i > 0) {
			row_line(c, kColX + pad, ry, inner_w);
		}
		set(c, kText);
		pico4_text::line(c, t.our(k.key), kColX + pad, ry + 12, name_w, 25, false);
		char now[16], stock[16];
		snprintf(now, sizeof(now), "%d", q.running[i]);
		snprintf(stock, sizeof(stock), "%d", k.stock);
		set(c, kMuted);
		pico4_text::line(c, fill(t.our("clocks_now"), now) + "  \xC2\xB7  " + fill(t.our("clocks_stock"), stock), kColX + pad, ry + 47,
		                 name_w, 19, false);
		int last = 0;
		while (last + 1 < 12 && k.steps[last + 1] != 0) {
			last++;
		}
		button(c, f, kClockMinus0 + i, minus_x, by, kCtlH, "", kSecondary, kMinus, kIcons, q.preset[i] > k.steps[0], kCtlH);
		button(c, f, kClockPlus0 + i, plus_x, by, kCtlH, "", kSecondary, kPlus, kIcons, q.preset[i] < k.steps[last], kCtlH);
		snprintf(now, sizeof(now), "%d", q.preset[i]);
		set(c, q.preset[i] > k.stock ? kOrange : q.preset[i] < k.stock ? kBlueText : kWhite);
		pico4_text::draw(c, now, value_x + 6, ry + 22, value_w - 12, 30, false, pico4_text::kCenter);
		differs = differs || q.preset[i] != q.running[i];
	}
	const double ay = ry0 + kClockCount * rh + kCardGap;
	const std::string apply = t.our("clocks_apply"), back = t.our("clocks_back");
	const double aw = text_width(c, apply, kButtonText, true) + 56, sw = text_width(c, back, kButtonText, true) + 56;
	button(c, f, kClocksApply, kColX, ay, aw, apply, kPrimaryKind, kIcons, kIcons, !q.state.empty(), kCtlH);
	button(c, f, kClocksStock, kColX + aw + 12, ay, sw, back, kSecondary, kIcons, kIcons, !q.state.empty(), kCtlH);
	const char *note = q.failed                          ? "clarity_failed"
	                   : q.state.empty()                 ? "clocks_none"
	                   : q.state == "hot"                ? "clocks_hot"
	                   : q.state == "wait"               ? "clocks_wait"
	                   : q.state == "on" && differs      ? "clocks_changed"
	                   : q.state == "on"                 ? "clocks_on"
	                                                     : "clocks_off";
	const double nx = kColX + aw + sw + 36, nw = kColX + kColW - nx;
	const double nh = pico4_text::draw(c, t.our(note), nx, 0, nw, 20, false, pico4_text::kStart, true);
	set(c, q.failed || q.state.empty() || q.state == "hot" ? kBadText : q.state == "wait" || (q.state == "on" && differs) ? kOrange : kMuted);
	pico4_text::draw(c, t.our(note), nx, ay + (kCtlH - nh) / 2, nw, 20, false);
}

/*!
 * A card that says how a thing works, with its button and, beside it, how it stands. Returns the card's height.
 */
double
how_card(cairo_t *c, const Frame &f, double y, const std::string &text, int id, const std::string &label, Icon lead, const std::string &state,
         Rgb state_ink)
{
	const double pad = kCardPad, inner_w = kColW - 2 * pad;
	const double th = pico4_text::draw(c, text, 0, 0, inner_w, 21, false, pico4_text::kStart, true);
	const double bw = text_width(c, label, kButtonText, true) + 28 + 12 + 56, sx = kColX + pad + bw + 24, sw = kColX + kColW - pad - sx;
	const double sh = state.empty() ? 0 : pico4_text::draw(c, state, 0, 0, sw, 21, false, pico4_text::kStart, true);
	const double row_h = std::max(kCtlH, sh), h = 22 + th + 20 + row_h + 24;
	group(c, kColX, y, kColW, h);
	set(c, kMuted);
	pico4_text::draw(c, text, kColX + pad, y + 22, inner_w, 21, false);
	const double by = y + 22 + th + 20;
	button(c, f, id, kColX + pad, by + (row_h - kCtlH) / 2, bw, label, kPrimaryKind, lead, kIcons, true, kCtlH);
	if (!state.empty()) {
		set(c, state_ink);
		pico4_text::draw(c, state, sx, by + (row_h - sh) / 2, sw, 21, false);
	}
	return h;
}

//! The furniture: painted over in the room, then outlined over every VR picture (pico-sofa).
void
draw_sofa(cairo_t *c, const Frame &f, const State &s, const Texts &t)
{
	const int sofa = s.clarity.sofa;
	page_title(c, f, t.our("sofa_title"));
	const double y = kContentY;
	const double h = how_card(c, f, y, t.our("sofa_text"), kSofaMark, t.our(sofa == 1 ? "sofa_again" : "sofa_mark"), kSofa,
	                          t.our(sofa == 2 ? "sofa_marking" : sofa == 1 ? "sofa_marked" : "sofa_none"),
	                          sofa == 2 ? kOrange : sofa == 1 ? kGoodText : kMuted);
	const SwitchRow rows[] = {{kSofaShow, "sofa_show", "sofa_show_text", sofa >= 0},
	                          {kSofaFill, "sofa_fill", "sofa_fill_text", s.clarity.sofa_fill}};
	switch_rows(c, f, t, y + h + kCardGap, rows, 2);
}

//! The floor: measured with a controller laid on it (pico-sofa), then by the millimetre.
void
draw_floor(cairo_t *c, const Frame &f, const State &s, const Texts &t)
{
	page_title(c, f, t.our("floor_title"));
	const Clarity &k = s.clarity;
	std::string line = t.our(k.floor < 0 ? "floor_off" : k.floor == 1 ? "floor_wait" : k.floor == 2 ? "floor_done" : k.floor == 3 ? "floor_failed" : "floor_none");
	if (k.floor == 2) {
		char mm[32];
		snprintf(mm, sizeof(mm), "%+.1f", k.floor_mm);
		line = fill(line, mm);
	}
	const double pad = kCardPad, y = kContentY;
	const double h = how_card(c, f, y, t.our("floor_text"), kFloorMeasure,
	                          t.our(k.floor == 1 ? "floor_cancel" : k.floor == 2 ? "floor_again" : "floor_measure"), kFloor, line,
	                          k.floor == 2 ? kGoodText : k.floor == 1 ? kOrange : k.floor == 3 || k.floor < 0 ? kBadText : kMuted);
	if (k.floor < 0 || k.floor == 1) {
		return;
	}
	const double y2 = y + h + kCardGap, h2 = kCtlH + 2 * 24;
	group(c, kColX, y2, kColW, h2);
	const struct
	{
		int id;
		const char *key;
		Icon icon;
	} row[] = {{kFloorUp, "floor_up", kPlus}, {kFloorDown, "floor_down", kMinus}, {kFloorUndo, "floor_undo", kRefresh}};
	double x = kColX + pad;
	for (const auto &b : row) {
		if (b.id == kFloorUndo && std::abs(k.floor_mm) < 0.05) {
			continue;
		}
		const std::string text = t.our(b.key);
		const double w = text_width(c, text, kButtonText, true) + 28 + 12 + 48;
		button(c, f, b.id, x, y2 + 24, w, text, kSecondary, b.icon, kIcons, true, kCtlH);
		x += w + 12;
	}
}

//! A controller's charge: an outline filled to its level (0 to 5), 38 px wide, its right end at @p right.
void
charge(cairo_t *c, double right, double mid, int level)
{
	const double w = 34, h = 18, x = right - w - 4;
	const Rgb ink = level <= 1 ? kOrange : kMuted;
	pico4_overlay::rounded(c, x, mid - h / 2, w, h, 4);
	set(c, ink);
	cairo_set_line_width(c, 2);
	cairo_stroke(c);
	fill_box(c, x + w + 1.5, mid - 4, 3, 8, 1.5, ink);
	if (level > 0) {
		fill_box(c, x + 4, mid - h / 2 + 4, (w - 8) * std::min(level, 5) / 5.0, h - 8, 2, ink);
	}
}

/*!
 * The controllers: each hand's state, and how they connect. Pair only for a hand without a paired
 * controller, as on PICO OS: a listening makes the station forget the one paired (docs/controllers.md),
 * so a paired one away (switched off, battery out) only says how it comes back.
 */
void
draw_controllers(cairo_t *c, const Frame &f, const State &s, const Texts &t)
{
	const Controllers &k = s.ctl;
	page_title(c, f, t.our("controllers_title"));
	const double rh = 98, gy = kContentY, pad = kCardPad, name_x = kColX + pad + 54;
	group(c, kColX, gy, kColW, 2 * rh);
	for (int hand = 1; hand <= 2; hand++) {
		const bool on = hand == 1 ? k.left : k.right;
		const bool paired = hand == 1 ? k.left_paired : k.right_paired;
		const double ry = gy + (hand - 1) * rh;
		if (hand == 2) {
			row_line(c, kColX + pad, ry, kColW - 2 * pad);
		}
		const bool confirming = k.confirm == hand, unpairing = k.unpairing == hand;
		std::string help;
		if (!k.known) {
			help = "\xE2\x80\xA6";
		} else if (unpairing) {
			help.clear(); // the spinner says it
		} else if (confirming) {
			help = t.our("unpair_confirm");
		} else if (on) {
			help = t.our("status_connected");
		} else if (k.pairing == hand) {
			const double left = std::max(0.0, PICO4_PAIRING_LISTEN_S - (f.now - k.pairing_at));
			help = fill(t.our("pair_listening"), pico4_pair_ui::clock_text((int)std::ceil(left)));
		} else {
			help = t.our(pico4_pairing_may_listen(paired) ? "status_missing" : "status_paired_away");
		}
		icon(c, kController, kColX + pad, ry + rh / 2 - 17, 34, on ? kGoodText : kMuted);
		const double right = kColX + kColW - pad, by = ry + (rh - kCtlH) / 2;
		// What sits at the row's end, and how wide: the help line takes the rest of the row. Pair for a
		// hand without a paired controller; Unpair for a paired one, connected or away, as PICO OS's
		// controller details offer it, asked again in the row before the station forgets it.
		const std::string pair = t.our("pair"), unpair = t.our("unpair"), cancel = t.our("cancel");
		const bool idle = k.known && k.pairing == 0 && k.unpairing == 0 && k.confirm == 0;
		const bool pairable = idle && pico4_pairing_may_listen(paired);
		const bool unpairable = idle && (on || paired);
		const double bw = text_width(c, pair, kButtonText, true) + 56;
		const double uw = text_width(c, unpair, kButtonText, true) + 48;
		const double cw = text_width(c, cancel, kButtonText, true) + 48;
		const bool charged = on && k.battery[hand - 1] >= 0 && idle;
		const double end = unpairing || k.pairing == hand ? 40
		                   : confirming                   ? cw + 12 + uw
		                   : pairable && !on              ? bw
		                   : unpairable                   ? uw + (charged ? 62 : 0)
		                                                  : 0;
		const double text_w = right - name_x - (end > 0 ? end + 20 : 0);
		const double help_h = help.empty() ? 0 : pico4_text::draw(c, help, 0, 0, text_w, 20, false, pico4_text::kStart, true);
		const double ty = ry + (rh - 32 - help_h) / 2;
		set(c, kText);
		pico4_text::line(c, t.our(hand == 1 ? "controller_left_name" : "controller_right_name"), name_x, ty, text_w, 25, false);
		set(c, on && !confirming ? kGoodText : confirming ? kOrange : kMuted);
		pico4_text::draw(c, help, name_x, ty + 33, text_w, 20, false);
		if (unpairing || k.pairing == hand) {
			spinner(c, right - 20, ry + rh / 2, 16, f.now);
		} else if (confirming) {
			button(c, f, kUnpairConfirm, right - uw, by, uw, unpair, kPrimaryKind, kIcons, kIcons, true, kCtlH);
			button(c, f, kUnpairCancel, right - uw - 12 - cw, by, cw, cancel, kSecondary, kIcons, kIcons, true, kCtlH);
		} else if (pairable && !on) {
			button(c, f, hand == 1 ? kPairLeft : kPairRight, right - bw, by, bw, pair, kPrimaryKind, kIcons, kIcons, true, kCtlH);
		} else if (unpairable) {
			button(c, f, hand == 1 ? kUnpairLeft : kUnpairRight, right - uw, by, uw, unpair, kSecondary, kIcons, kIcons, true, kCtlH);
			if (charged) {
				charge(c, right - uw - 20, ry + rh / 2, k.battery[hand - 1]);
			}
		}
	}
	double y = gy + 2 * rh + 14;
	const double nx = kColX + 4, nw = kColW - 8;
	set(c, kMuted);
	y += pico4_text::draw(c, t.our(k.confirm != 0 ? "unpair_note" : "controllers_both"), nx, y, nw, 19, false) + 10;
	if (k.message != nullptr) {
		set(c, kBadText);
		y += pico4_text::draw(c, t.our(k.message), nx, y, nw, 19, false) + 10;
	}
	const SwitchRow rows[] = {{kHandsOn, "hands_on", "hands_on_text", s.clarity.hands_on},
	                          {kHandsAlways, "hands_always", "hands_always_text", s.clarity.hands_always},
	                          {kHandsBones, "hands_bones", "hands_bones_text", s.clarity.hands_bones}};
	switch_rows(c, f, t, y + 6, rows, 3);
}

//! The updates: the release as a row with its step's button, its notes in their own group.
void
draw_updates(cairo_t *c, const Frame &f, const State &st, const Texts &t)
{
	const Updates &u = st.up;
	const struct pico4_updates &s = u.status;
	page_title(c, f, t.our("updates_title"));
	const char *action = pico4_updates_action(&s);
	std::string name, help, button_label;
	Icon chip_icon = kDownload;
	Rgb chip_back = kSurface, chip_ink = kText;
	bool round = false, spin = false, moving_bar = false, failed = false;
	const std::string installed = s.installed[0] != '\0' ? fill(t.our("updates_installed"), s.installed) : "";
	switch (s.state) {
	case PICO4_UPDATES_IDLE:
		if (s.current) {
			chip_icon = kCheck, chip_back = kGoodBg, chip_ink = kGoodText;
			name = t.our("updates_current");
			help = installed;
		} else {
			name = installed;
		}
		break;
	case PICO4_UPDATES_CHECKING:
		chip_icon = kRefresh;
		name = t.our("updates_checking");
		moving_bar = true;
		break;
	case PICO4_UPDATES_AVAILABLE:
		round = true, chip_back = kBlueBg, chip_ink = kBlueText;
		name = fill(t.our("updates_available"), s.title[0] != '\0' ? s.title : s.version);
		help = installed;
		break;
	case PICO4_UPDATES_DOWNLOADING: {
		round = true, chip_back = kBlueBg, chip_ink = kBlueText;
		name = fill(t.our("updates_downloading"), s.version);
		const char *part = updates_part(s.part);
		help = part != nullptr ? t.our(part) : "";
		if (s.total > 0) {
			char bytes[48];
			pico4_updates_bytes(s.done, s.total, bytes, sizeof(bytes));
			help += (help.empty() ? "" : ": ") + std::string(bytes);
		}
		break;
	}
	case PICO4_UPDATES_READY:
		chip_icon = kCheck, chip_back = kGoodBg, chip_ink = kGoodText;
		name = fill(t.our("updates_ready"), s.version);
		help = t.our("updates_ready_how");
		break;
	case PICO4_UPDATES_INSTALLING:
		spin = true;
		name = t.our("updates_installing");
		break;
	case PICO4_UPDATES_FAILED:
		chip_icon = kAlert, chip_back = kBadBg, chip_ink = kBadText;
		name = fill(t.our("updates_failed"), s.reason);
		failed = true;
		break;
	default:
		spin = true;
		name = "\xE2\x80\xA6";
		break;
	}
	if (action != nullptr) {
		button_label = t.our(s.state == PICO4_UPDATES_FAILED              ? "updates_retry"
		                     : strcmp(action, "download") == 0            ? "updates_download"
		                     : strcmp(action, "install") == 0             ? "updates_install"
		                                                                  : "updates_check");
	}
	// The row: its height from its words.
	const double pad = kCardPad, chip_s = 64, text_x = kColX + pad + chip_s + 22;
	const double bw = button_label.empty() ? 0 : text_width(c, button_label, kButtonText, true) + 64;
	const double text_w = kColX + kColW - pad - (bw > 0 ? bw + 24 : 0) - text_x;
	const double name_h = pico4_text::draw(c, name, text_x, 0, text_w, kBody, true, pico4_text::kStart, true);
	const double help_h = help.empty() ? 0 : pico4_text::draw(c, help, text_x, 0, text_w, kSmall, false, pico4_text::kStart, true);
	const bool bar_shown = moving_bar || s.state == PICO4_UPDATES_DOWNLOADING;
	const double inner = name_h + (bar_shown ? 30 : 0) + (help_h > 0 ? help_h + 6 : 0);
	const double rh = std::max(136.0, inner + 48), gy = kContentY;
	group(c, kColX, gy, kColW, rh);
	const double cy = gy + rh / 2;
	if (spin) {
		spinner(c, kColX + pad + chip_s / 2, cy, 18, f.now);
	} else {
		chip(c, chip_icon, kColX + pad, cy - chip_s / 2, chip_s, chip_back, chip_ink, round);
	}
	double ty = cy - inner / 2;
	set(c, failed ? kBadText : kText);
	pico4_text::draw(c, name, text_x, ty, text_w, kBody, true);
	ty += name_h;
	if (bar_shown) {
		bar(c, text_x, ty + 12, text_w, moving_bar || s.total <= 0 ? -1 : pico4_updates_fraction(&s), f.now);
		ty += 30;
	}
	if (help_h > 0) {
		set(c, kMuted);
		pico4_text::draw(c, help, text_x, ty + 6, text_w, kSmall, false);
	}
	if (bw > 0) {
		const bool main = strcmp(action, "download") == 0 || strcmp(action, "install") == 0;
		button(c, f, kUpdateAction, kColX + kColW - pad - bw, cy - kCtlH / 2, bw, button_label,
		       main && !failed ? kPrimaryKind : kSecondary, kIcons, kIcons, true, kCtlH);
	}
	double y = gy + rh + kCardGap;
	// The release's notes, and that the download goes on without the dashboard.
	if (s.state == PICO4_UPDATES_DOWNLOADING) {
		set(c, kMuted);
		y += pico4_text::draw(c, t.our("updates_background"), kColX + 8, y, kColW - 16, kSmall, false) + 16;
	} else if (s.notes[0] != '\0' && (s.state == PICO4_UPDATES_AVAILABLE || s.state == PICO4_UPDATES_READY)) {
		const double nh = std::min(f.h - 24 - y, 58 + pico4_text::draw(c, s.notes, 0, 0, kColW - 2 * pad, kSmall, false,
		                                                            pico4_text::kStart, true) + 24);
		group(c, kColX, y, kColW, nh);
		group_label(c, t.our("updates_whats_new"), kColX + pad, y + 22, kColW - 2 * pad);
		cairo_save(c);
		cairo_rectangle(c, kColX, y + 50, kColW, nh - 60);
		cairo_clip(c);
		set(c, kText);
		pico4_text::draw(c, s.notes, kColX + pad, y + 58, kColW - 2 * pad, kSmall, false);
		cairo_restore(c);
		y += nh + 16;
	}
	if (u.message != nullptr) {
		set(c, kBadText);
		pico4_text::draw(c, t.our(u.message), kColX + 8, y, kColW - 16, kSmall, false);
	}
}

//! About: the headset, then every part's version, scrolled by the thumbstick.
void
draw_about(cairo_t *c, const Frame &f, State &s, const Texts &t)
{
	const About &a = s.about;
	page_title(c, f, t.our("about_title"), kStickV, t.our("thumb_scroll"));
	const double art = 88, hy = kContentY;
	headset_art(c, kColX, hy, art);
	set(c, kText);
	pico4_text::line(c, "PICO 4", kColX + art + 24, hy + 8, 600, 32, false);
	set(c, kMuted);
	pico4_text::line(c, "overpressure  \xC2\xB7  " + flavour_name(a.flavour), kColX + art + 24, hy + 52, 600, kSmall, false);
	const std::string none = "\xE2\x80\x94";
	auto or_none = [&](const std::string &v) { return v.empty() ? none : v; };
	const struct
	{
		std::string label, value, note;
	} rows[] = {
	    {t.our("about_system"), or_none(a.release), a.commit},
	    {"overpressure", or_none(a.overpressure), ""},
	    {t.our("about_recovery"), or_none(a.recovery), ""},
	    {t.our("about_packages"), or_none(a.packages), ""},
	    {t.our("about_kernel"), or_none(a.kernel), a.linux_release},
	    {"SteamVR", or_none(a.steamvr), ""},
	    {"Mesa", or_none(a.mesa), ""},
	    {t.our("about_driver"), or_none(a.driver), "pico4-monado"},
	};
	const int count = (int)(sizeof(rows) / sizeof(rows[0]));
	s.about.first = pico4_list_scroll(s.about.first, 0, kAboutRows, count);
	const double gy = hy + art + 24, rh = 72, list_y = gy + 56, pad = kCardPad;
	group(c, kColX, gy, kColW, 56 + kAboutRows * rh + 12);
	group_label(c, t.our("about_versions"), kColX + pad, gy + 22, kColW - 2 * pad);
	cairo_save(c);
	cairo_rectangle(c, kColX, list_y, kColW, kAboutRows * rh);
	cairo_clip(c);
	for (int r = 0; r < kAboutRows && s.about.first + r < count; r++) {
		const auto &row = rows[s.about.first + r];
		const double ry = list_y + r * rh;
		if (r > 0) {
			row_line(c, kColX + pad, ry, kColW - 2 * pad);
		}
		// The value at the right in a fixed-width face; what it is beside it, muted. Measured and
		// drawn the right way round on a mirrored page, where it sits on the left.
		cairo_save(c);
		pico4_text::unmirror(c, 0, 0);
		PangoLayout *layout = pango_cairo_create_layout(c);
		PangoFontDescription *font = pango_font_description_from_string("Adwaita Mono, DejaVu Sans Mono, monospace");
		pango_font_description_set_absolute_size(font, 23 * PANGO_SCALE);
		pango_font_description_set_weight(font, PANGO_WEIGHT_SEMIBOLD);
		pango_layout_set_font_description(layout, font);
		pango_layout_set_text(layout, row.value.c_str(), -1);
		int vw, vh;
		pango_layout_get_pixel_size(layout, &vw, &vh);
		cairo_restore(c);
		const double vx = kColX + kColW - pad - 16 - vw;
		set(c, kText);
		cairo_save(c);
		pico4_text::unmirror(c, vx, vw);
		pango_cairo_update_layout(c, layout);
		cairo_move_to(c, vx, ry + (rh - vh) / 2);
		pango_cairo_show_layout(c, layout);
		pico4_text::note(c, layout, vx, ry + (rh - vh) / 2, row.value);
		cairo_restore(c);
		pango_font_description_free(font);
		g_object_unref(layout);
		// The label takes what it needs of the room left of the value, at least 320 px; the note what
		// is left between them.
		const double lx = kColX + pad, room = vx - 20 - lx;
		const double note_w = row.note.empty() ? 0 : text_width(c, row.note, 18, false);
		const double lw = std::min(room, std::max(std::min(320.0, room),
		                                          std::min(text_width(c, row.label, kBody, false) + 2,
		                                                   room - (note_w > 0 ? note_w + 24 : 0))));
		line_mid(c, row.label, lx, ry + rh / 2, lw, kBody, false, kText);
		if (note_w > 0) {
			const double nw = std::min(note_w, vx - 20 - (lx + lw + 24));
			if (nw > 40) {
				set(c, kMuted);
				pico4_text::line(c, row.note, vx - 20 - nw, ry + rh / 2 - 12, nw + 2, 18, false);
			}
		}
	}
	cairo_restore(c);
	scroll_track(c, kColX + kColW - 14, list_y + 4, kAboutRows * rh - 8, s.about.first, kAboutRows, count);
}

void
draw_tab(cairo_surface_t *surface, State &s, const Texts &t, double now)
{
	cairo_t *c = cairo_create(surface);
	pico4_hits_clear(&s.hits);
	Frame f{PICO4_SETTINGS_W, PICO4_SETTINGS_H, &s.hits, s.hover, s.pressed, now};
	background(c, f, t.rtl());
	draw_nav(c, f, s, t);
	switch (s.page) {
	case PICO4_SETTINGS_CONTROLLERS: draw_controllers(c, f, s, t); break;
	case PICO4_SETTINGS_CLARITY: draw_clarity(c, f, s, t); break;
	case PICO4_SETTINGS_SOFA: draw_sofa(c, f, s, t); break;
	case PICO4_SETTINGS_FLOOR: draw_floor(c, f, s, t); break;
	case PICO4_SETTINGS_CLOCKS: draw_clocks(c, f, s, t); break;
	case PICO4_SETTINGS_UPDATES: draw_updates(c, f, s, t); break;
	case PICO4_SETTINGS_ABOUT: draw_about(c, f, s, t); break;
	default: draw_lenses(c, f, s, t); break;
	}
	cairo_destroy(c);
	cairo_surface_flush(surface);
}

//! The pairing in front of the wearer, as the setup's first step, with Close.
void
draw_front(cairo_surface_t *surface, State &s, const Texts &t, double now)
{
	cairo_t *c = cairo_create(surface);
	pico4_hits_clear(&s.front_hits);
	Frame f{PICO4_FRONT_W, PICO4_FRONT_H, &s.front_hits, s.front_hover, s.front_pressed, now};
	background(c, f, t.rtl());
	pico4_pair_ui::Pairing p;
	p.known = s.ctl.known;
	p.left = s.ctl.left;
	p.right = s.ctl.right;
	p.pairing = s.ctl.pairing;
	p.listen_left = std::max(0.0, PICO4_PAIRING_LISTEN_S - (now - s.ctl.pairing_at));
	p.message = s.ctl.message != nullptr ? t.our(s.ctl.message) : "";
	const double pills = pico4_pair_ui::hand_pills(c, f, t, p);
	topbar(c, f, t.our("controllers_title"), "", PICO4_HIT_NONE, kIcons, "", -1, pills + 24);
	pico4_pair_ui::content(c, f, t, p, true, false);
	footer(c, f);
	const std::string close = t.our("close");
	const double bw = text_width(c, close, kButtonText, true) + 64;
	button(c, f, kFrontClose, f.w - kSide - bw, footer_y(f), bw, close, kSecondary);
	cairo_destroy(c);
	cairo_surface_flush(surface);
}

//! A notice in front of the wearer, as PICO OS's: a controller's icon and one short text.
void
draw_notice(cairo_surface_t *surface, const char *key, const Texts &t)
{
	cairo_t *c = cairo_create(surface);
	struct pico4_hits none;
	pico4_hits_clear(&none);
	Frame f{PICO4_NOTICE_W, PICO4_NOTICE_H, &none, PICO4_HIT_NONE, PICO4_HIT_NONE, 0};
	background(c, f, t.rtl());
	const double chip_size = 96, x = 40 + chip_size + 32, w = f.w - x - 40;
	chip(c, kController, 40, (f.h - chip_size) / 2, chip_size, kSurface, kBlue, true);
	const std::string text = t.our(key);
	const double size = 30, h = pico4_text::draw(c, text, x, 0, w, size, false, pico4_text::kStart, true);
	set(c, kText);
	pico4_text::draw(c, text, x, (f.h - h) / 2, w, size, false);
	cairo_destroy(c);
	cairo_surface_flush(surface);
}

//! A notice's text key.
const char *
notice_key(enum pico4_notice n)
{
	switch (n) {
	case PICO4_NOTICE_LEFT_GONE: return "notice_left_gone";
	case PICO4_NOTICE_RIGHT_GONE: return "notice_right_gone";
	case PICO4_NOTICE_ALL_GONE: return "notice_all_gone";
	case PICO4_NOTICE_UNPAIRED: return "notice_unpaired";
	default: return nullptr;
	}
}

//! The tab's icon, plain as SteamVR's own: the lenses in white on the side list's ground.
void
draw_thumbnail(cairo_surface_t *surface)
{
	cairo_t *c = cairo_create(surface);
	set(c, kNav);
	cairo_paint(c);
	icon(c, kLenses, 56, 56, 144, kWhite);
	cairo_destroy(c);
	cairo_surface_flush(surface);
}

// -- Rendering without SteamVR --------------------------------------------------------------------------

//! @p text into the status field @p field, cut to its size.
template <size_t N>
void
put(char (&field)[N], const char *text)
{
	snprintf(field, N, "%s", text);
}

int
render(const char *dir, const char *language)
{
	Texts t;
	t.load(language != nullptr ? language : "english");
	int r = 0;
	cairo_surface_t *tab = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PICO4_SETTINGS_W, PICO4_SETTINGS_H);
	cairo_surface_t *front = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PICO4_FRONT_W, PICO4_FRONT_H);
	auto save = [&](cairo_surface_t *surface, const char *name) {
		const std::string file = std::string(dir) + "/" + name + ".png";
		r |= cairo_surface_write_to_png(surface, file.c_str()) != CAIRO_STATUS_SUCCESS;
		r |= pico4_text::overlaps(name) > 0;
	};
	pico4_text::recording() = true;
	State s;
	s.about = {"2026.12.0b1", "2026.12.0b0-13-g8b9e107", "2026.12.0b1", "steamos", "2026.12.0b1", "2026.12.1",
	           "phoenix/7.2-11", "7.2.0-phoenix", "2.9.4-1", "26.1.6-1", "25.1.0-23", 0};
	s.lens.mm = 64.0;
	s.lens.presets[0] = 63.5;
	s.lens.presets[1] = 64.0;
	s.ctl.known = true;
	s.ctl.left = true;
	struct pico4_updates &u = s.up.status;
	u.state = PICO4_UPDATES_AVAILABLE;
	put(u.installed, "2026.12.0b1");
	put(u.version, "2026.12.0b2");
	put(u.title, "PICO 4 2026.12.0 beta 2");
	put(u.notes, "Updates from Overpressure Settings, over the headset's own network\nThe recovery installs a signed update "
	             "without a computer\nThe setup starts with the controllers and the lenses");
	s.ctl.battery[0] = 4;
	s.page = PICO4_SETTINGS_LENSES;
	s.hover = kTileClarity;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-lenses");
	s.hover = PICO4_HIT_NONE;
	s.lens.mm = 62.0;
	s.lens.warning = true;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-lenses-close");
	s.lens.confirmed = true;
	s.lens.mm = 60.5;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-lenses-close-ticked");
	s.lens = Lenses();
	s.lens.mm = 64.0;
	s.page = PICO4_SETTINGS_CONTROLLERS;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-controllers");
	s.ctl.pairing = 2;
	draw_tab(tab, s, t, 0.4);
	save(tab, "settings-controllers-pairing");
	s.ctl.pairing = 0;
	{
		// The left paired but away (no Pair), the right not paired (Pair).
		const Controllers was = s.ctl;
		s.ctl.left = s.ctl.right = s.ctl.right_paired = false;
		s.ctl.left_paired = true;
		draw_tab(tab, s, t, 0);
		save(tab, "settings-controllers-paired-away");
		s.ctl.left = true;
		s.ctl.right = s.ctl.right_paired = false;
		s.ctl.confirm = 1;
		draw_tab(tab, s, t, 0);
		save(tab, "settings-controllers-unpair-confirm");
		s.ctl = was;
	}
	s.page = PICO4_SETTINGS_UPDATES;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-updates-available");
	u.state = PICO4_UPDATES_CHECKING;
	draw_tab(tab, s, t, 0.3);
	save(tab, "settings-updates-checking");
	u.state = PICO4_UPDATES_DOWNLOADING;
	put(u.part, "packages");
	u.done = 1200ll << 20;
	u.total = 2900ll << 20;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-updates-downloading");
	u.state = PICO4_UPDATES_READY;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-updates-ready");
	u.state = PICO4_UPDATES_FAILED;
	put(u.step, "install");
	put(u.reason, "the battery is below 40 %: charge the headset or plug it in, then try again");
	draw_tab(tab, s, t, 0);
	save(tab, "settings-updates-failed");
	u.state = PICO4_UPDATES_IDLE;
	u.current = true;
	put(u.installed, "2026.12.0b2");
	draw_tab(tab, s, t, 0);
	save(tab, "settings-updates-current");
	s.page = PICO4_SETTINGS_CLARITY;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-clarity");
	s.clarity.chosen = 75;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-clarity-restart");
	s.page = PICO4_SETTINGS_SOFA;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-sofa");
	s.clarity.sofa = 1;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-sofa-marked");
	s.page = PICO4_SETTINGS_FLOOR;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-floor");
	s.clarity.floor = 2;
	s.clarity.floor_mm = -12.4;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-floor-done");
	s.page = PICO4_SETTINGS_CLOCKS;
	s.clocks.state = "stock";
	s.clocks.heat[kHeatCpu] = 71, s.clocks.heat[kHeatGpu] = 64, s.clocks.heat[kHeatDecoder] = 62, s.clocks.heat[kHeatBattery] = 31;
	s.clocks.rpm = 11780;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-clocks");
	s.clocks.state = "wait";
	s.clocks.heat[kHeatCpu] = 88;
	s.clocks.preset[0] = 600, s.clocks.preset[1] = 2419, s.clocks.preset[2] = 2841, s.clocks.preset[3] = 525;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-clocks-wait");
	for (const char *state : {"on", "hot", ""}) {
		s.clocks.state = state;
		draw_tab(tab, s, t, 0);
		save(tab, (std::string("settings-clocks-") + (*state != 0 ? state : "none")).c_str());
	}
	s.page = PICO4_SETTINGS_ABOUT;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-about");
	s.about.first = 4;
	draw_tab(tab, s, t, 0);
	save(tab, "settings-about-scrolled");
	s.ctl.left = false;
	s.ctl.pairing = 1;
	s.ctl.pairing_at = -21;
	draw_front(front, s, t, 0.5);
	save(front, "settings-front-pairing");
	s.ctl.left = true;
	s.ctl.pairing = 2;
	draw_front(front, s, t, 0.5);
	save(front, "settings-front-pairing-right");
	cairo_surface_t *notice = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PICO4_NOTICE_W, PICO4_NOTICE_H);
	for (const char *key : {"notice_left_gone", "notice_all_gone", "notice_unpaired", "notice_battery_right"}) {
		draw_notice(notice, key, t);
		save(notice, (std::string("settings-") + key).c_str());
	}
	cairo_surface_destroy(notice);
	cairo_surface_destroy(tab);
	cairo_surface_destroy(front);
	return r;
}

} // namespace

int
main(int argc, char **argv)
{
	if ((argc == 3 || argc == 4) && strcmp(argv[1], "--render") == 0) {
		return render(argv[2], argc == 4 ? argv[3] : nullptr);
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, stop_requested);
	signal(SIGINT, stop_requested);

	Vr vrs;
	const int opened = vr_open("overpressure-settings", vrs, &g_stop);
	if (opened != 0) {
		return opened == 2 ? 0 : 1;
	}
	vr::IVROverlay *overlay = vrs.overlay;
	vr::IVRSystem *system = vrs.system;

	Texts texts;
	std::string language = "english";
	{
		char lang[32];
		const std::string vdf = registry();
		if (pico4_setup_registry_language(vdf.c_str(), lang, sizeof(lang))) {
			language = lang;
		}
		texts.load(language);
	}
	vr::VROverlayHandle_t tab, thumbnail, front, notice;
	if (overlay->CreateDashboardOverlay("overpressure.settings", texts.our("settings_title").c_str(), &tab, &thumbnail) !=
	        vr::VROverlayError_None ||
	    overlay->CreateOverlay("overpressure.settings.controllers", "Overpressure controllers", &front) != vr::VROverlayError_None ||
	    overlay->CreateOverlay("overpressure.settings.notice", "Overpressure notice", &notice) != vr::VROverlayError_None) {
		fprintf(stderr, "overpressure-settings: no overlays\n");
		return 1;
	}
	const vr::HmdVector2_t tab_scale = {{(float)PICO4_SETTINGS_W, (float)PICO4_SETTINGS_H}};
	const vr::HmdVector2_t front_scale = {{(float)PICO4_FRONT_W, (float)PICO4_FRONT_H}};
	overlay->SetOverlayWidthInMeters(tab, PICO4_SETTINGS_M);
	overlay->SetOverlayInputMethod(tab, vr::VROverlayInputMethod_Mouse);
	overlay->SetOverlayMouseScale(tab, &tab_scale);
	// The thumbstick: up and down scroll a list, left and right move the lenses. Smooth scrolling, as
	// gamescope's windows take it: SteamVR's discrete events never reached these panels.
	overlay->SetOverlayFlag(tab, vr::VROverlayFlags_SendVRSmoothScrollEvents, true);
	overlay->SetOverlayWidthInMeters(front, PICO4_FRONT_M);
	overlay->SetOverlayInputMethod(front, vr::VROverlayInputMethod_Mouse);
	overlay->SetOverlayMouseScale(front, &front_scale);
	// The laser reaches the panel outside the dashboard too, and it is drawn over Steam's window.
	overlay->SetOverlayFlag(front, vr::VROverlayFlags_MakeOverlaysInteractiveIfVisible, true);
	overlay->SetOverlaySortOrder(front, 100);
	// The notice: in front of the eyes and every panel, over all of them, it moves with the head while it shows.
	overlay->SetOverlayWidthInMeters(notice, PICO4_NOTICE_M);
	overlay->SetOverlaySortOrder(notice, 101);
	{
		vr::HmdMatrix34_t m = {{{1, 0, 0, 0}, {0, 1, 0, -PICO4_NOTICE_BELOW_M}, {0, 0, 1, -PICO4_NOTICE_DISTANCE_M}}};
		overlay->SetOverlayTransformTrackedDeviceRelative(notice, vr::k_unTrackedDeviceIndex_Hmd, &m);
	}

	cairo_surface_t *tab_surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PICO4_SETTINGS_W, PICO4_SETTINGS_H);
	cairo_surface_t *front_surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PICO4_FRONT_W, PICO4_FRONT_H);
	cairo_surface_t *notice_surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PICO4_NOTICE_W, PICO4_NOTICE_H);
	Gpu gpu;
	Texture tab_texture, front_texture, thumbnail_texture, notice_texture;
	if (!gpu_create(gpu, vrs.compositor, "overpressure-settings") || !texture_create(gpu, thumbnail_texture, 256, 256) ||
	    !texture_create(gpu, tab_texture, PICO4_SETTINGS_W, PICO4_SETTINGS_H) ||
	    !texture_create(gpu, front_texture, PICO4_FRONT_W, PICO4_FRONT_H) ||
	    !texture_create(gpu, notice_texture, PICO4_NOTICE_W, PICO4_NOTICE_H)) {
		fprintf(stderr, "overpressure-settings: no Vulkan textures\n");
		return 1;
	}
	{
		cairo_surface_t *small = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 256, 256);
		draw_thumbnail(small);
		if (!texture_show(gpu, thumbnail_texture, small, overlay, thumbnail)) {
			fprintf(stderr, "overpressure-settings: thumbnail not accepted\n");
		}
		cairo_surface_destroy(small);
	}
	printf("overpressure-settings: in the dashboard\n");
	fflush(stdout);

	State s;
	pico4_hits_clear(&s.hits);
	pico4_hits_clear(&s.front_hits);
	Lenses &l = s.lens;
	Controllers &k = s.ctl;
	Updates &up = s.up;
	read_about(s.about, false);
	const std::string path = presets_path();
	pico4_panel_presets_load(path.c_str(), l.presets);
	l.keep = lens_number("keep", 1) != 0;
	l.wanted = lens_number("wanted", 0);
	Front placement;
	Request status, pair, unpair;
	Child dashboard_off; //!< pico4-steamvr-switch closing SteamVR's dashboard for the panel in front
	bool front_shown = false;
	Notice shown_notice;
	//! Show the notice @p key (a text key) for PICO4_NOTICE_S, in place of one showing.
	auto show_notice = [&](const char *key, double now) {
		draw_notice(notice_surface, key, texts);
		if (!texture_show(gpu, notice_texture, notice_surface, overlay, notice)) {
			fprintf(stderr, "overpressure-settings: image not accepted\n");
			return;
		}
		overlay->ShowOverlay(notice);
		shown_notice = {key, now};
		printf("overpressure-settings: notice %s\n", key);
		fflush(stdout);
	};
	bool setup_pending = true; //!< the first-run setup still to come or running: it pairs itself
	// The controllers' time to reconnect by themselves runs from the start and again from each wake:
	// the driver powers their radio off while the system sleeps (pico4_hmd.c).
	double reconnect_from = now_s(), slept = slept_s();
	double next_read = 0, next_status = 0, next_registry = 0, both_since = 0;
	bool tab_dirty = true, front_dirty = false, drawn = false, running = true;
	bool status_fresh = false; //!< a status answered since the last pairing: the rescue waits for it
	size_t pair_told = 0;      //!< the pairing's answers taken so far
	float scroll_x = 0, scroll_y = 0; //!< the thumbstick's scrolling, short of a step
	bool scroll_seen = false;

	auto start_pairing = [&](int hand, bool hands_free) {
		char text[32];
		snprintf(text, sizeof(text), "pair %s %d", hand == 1 ? "left" : "right", PICO4_PAIRING_LISTEN_S);
		k.hands_free = hands_free;
		if (pair.start(text)) {
			k.pairing = hand;
			k.pairing_at = now_s();
			k.message = nullptr;
			pair_told = 0;
			status_fresh = false;
		} else {
			k.message = "controller_radio";
		}
		tab_dirty = front_dirty = true;
	};
	auto show_front = [&](bool on) {
		if (on && !front_shown) {
			placement.place(overlay, system, front);
			overlay->ShowOverlay(front);
			printf("overpressure-settings: the controllers in front of the wearer\n");
			fflush(stdout);
		} else if (!on && front_shown) {
			overlay->HideOverlay(front);
		}
		front_shown = on;
		both_since = 0;
		front_dirty = on;
	};
	s.clarity.chosen = s.clarity.running = read_clarity();
	auto open_page = [&](enum pico4_settings_page page) {
		s.page = page;
		s.hover = s.pressed = PICO4_HIT_NONE;
		if (page == PICO4_SETTINGS_ABOUT) {
			read_about(s.about, true);
			s.about.first = 0;
		}
		up.next = 0;
		tab_dirty = true;
	};
	//! What a control does once let go on.
	auto act = [&](int id) {
		switch (id) {
		case kTileLenses: open_page(PICO4_SETTINGS_LENSES); break;
		case kTileControllers:
			s.clarity.hands_on = read_switch(kHandsFile, true);
			s.clarity.hands_always = read_switch(kHandsAlwaysFile, false);
			s.clarity.hands_bones = read_switch(kHandsBonesFile, false);
			open_page(PICO4_SETTINGS_CONTROLLERS);
			break;
		case kTileClarity:
			s.clarity.chosen = read_clarity();
			s.clarity.failed = false;
			s.clarity.night = night_on();
			s.clarity.predict = read_predict();
			if (vrs.settings != nullptr) {
				vr::EVRSettingsError e = vr::VRSettingsError_None;
				const int mode = vrs.settings->GetInt32(vr::k_pch_SteamVR_Section, "environmentMode", &e);
				s.clarity.background = e != vr::VRSettingsError_None || mode != 0;
			}
			open_page(PICO4_SETTINGS_CLARITY);
			break;
		case kTileSofa:
			s.clarity.sofa = read_sofa();
			s.clarity.sofa_fill = read_sofa_fill();
			open_page(PICO4_SETTINGS_SOFA);
			break;
		case kTileFloor:
			read_floor(s.clarity);
			open_page(PICO4_SETTINGS_FLOOR);
			break;
		case kTileClocks:
			read_clocks_preset(s.clocks);
			read_clocks(s.clocks);
			s.clocks.failed = false;
			open_page(PICO4_SETTINGS_CLOCKS);
			break;
		case kClocksApply:
		case kClocksStock:
			s.clocks.failed = (id == kClocksApply && !write_clocks_preset(s.clocks)) || !ask_clocks(id == kClocksApply ? "apply" : "stock");
			s.clocks.next = 0;
			break;
		case kTileUpdates: open_page(PICO4_SETTINGS_UPDATES); break;
		case kTileAbout: open_page(PICO4_SETTINGS_ABOUT); break;
		case kLensMinus:
		case kLensPlus:
			if (shown_mm(l) > 0) {
				request_move(l, shown_mm(l), shown_mm(l) + (id == kLensPlus ? 1 : -1) * PICO4_PANEL_STEP_MM);
			}
			break;
		case kLensWarning: l.confirmed = !l.confirmed; break;
		case kLensKeep:
			l.keep = !l.keep;
			if (FILE *m = fopen(lens_path("keep").c_str(), "we")) {
				fprintf(m, "%d\n", l.keep ? 1 : 0);
				fclose(m);
			}
			break;
		case kUnpairLeft:
		case kUnpairRight:
			k.confirm = id == kUnpairLeft ? 1 : 2;
			k.message = nullptr;
			break;
		case kUnpairCancel: k.confirm = 0; break;
		case kUnpairConfirm:
			// Sent once no other request holds the driver's socket (the loop).
			k.unpairing = k.confirm;
			k.confirm = 0;
			break;
		case kPairLeft:
		case kPairRight:
			// Only shown for a hand without a paired controller; the status may have changed since.
			if (pico4_pairing_may_listen(id == kPairLeft ? k.left_paired : k.right_paired)) {
				start_pairing(id == kPairLeft ? 1 : 2, false);
			}
			break;
		case kSofaMark: {
			// The program shows what to touch as soon as it sees this file.
			if (FILE *m = fopen(runtime_path("pico-sofa.mark").c_str(), "we")) {
				fclose(m);
				s.clarity.sofa = 2;
			}
			break;
		}
		case kFloorMeasure:
			ask_floor(s.clarity.floor == 1 ? "stop" : "measure");
			s.clarity.floor_next = 0;
			break;
		case kFloorUp: ask_floor("1"); s.clarity.floor_next = 0; break;
		case kFloorDown: ask_floor("-1"); s.clarity.floor_next = 0; break;
		case kFloorUndo: ask_floor("undo"); s.clarity.floor_next = 0; break;
		case kSofaShow: {
			static Child sofa;
			sofa.poll();
			const bool on = s.clarity.sofa >= 0;
			const char *const argv[] = {"systemctl", "--user", "--no-block", on ? "disable" : "enable", "--now", "pico-sofa.service", nullptr};
			if (sofa.start(argv, false)) {
				s.clarity.sofa = on ? -1 : 0;
			}
			break;
		}
		case kSofaFill: {
			if (FILE *m = fopen(sofa_fill_path().c_str(), "we")) {
				fprintf(m, "%d\n", s.clarity.sofa_fill ? 0 : 1);
				if (fclose(m) == 0) {
					s.clarity.sofa_fill = !s.clarity.sofa_fill;
				}
			}
			break;
		}
		case kHandsOn: flip_switch(kHandsFile, s.clarity.hands_on); break;
		case kHandsAlways: flip_switch(kHandsAlwaysFile, s.clarity.hands_always); break;
		case kHandsBones: flip_switch(kHandsBonesFile, s.clarity.hands_bones); break;
		case kNight: {
			static Child night;
			night.poll(); // the last switch is long done: take its exit status, so the next can start
			const char *const argv[] = {"systemctl", "--user", "--no-block", s.clarity.night ? "disable" : "enable", "--now", "pico-night.service", nullptr}; // kept over restarts
			if (night.start(argv, false)) {
				s.clarity.night = !s.clarity.night;
			}
			break;
		}
		case kBackground:
			if (vrs.settings != nullptr) {
				vr::EVRSettingsError e = vr::VRSettingsError_None;
				vrs.settings->SetInt32(vr::k_pch_SteamVR_Section, "environmentMode", s.clarity.background ? 0 : 1, &e);
				if (e == vr::VRSettingsError_None) {
					s.clarity.background = !s.clarity.background;
					// The floor under a game's screen with the screen's light on it: nearly half of the compositor's GPU time there.
					vrs.settings->SetBool("dashboard", "enableLTCReflections", s.clarity.background, &e);
					s.clarity.failed = !write_background(s.clarity.background);
				}
			}
			break;
		case kUpdateAction: {
			const char *step = pico4_updates_action(&up.status);
			if (step != nullptr && !up.starter.active()) {
				start_step(up, step);
			}
			break;
		}
		default:
			if (id >= kClockMinus0 && id < kClocksApply) {
				// A step along the row's list; the preset is kept at once, and runs when asked for.
				const int row = (id - kClockMinus0) % kClockCount, way = id >= kClockPlus0 ? 1 : -1;
				const int *steps = kClocks[row].steps;
				for (int i = 0; i < 12 && steps[i] != 0; i++) {
					if (steps[i] == s.clocks.preset[row]) {
						const int to = i + way;
						if (to >= 0 && to < 12 && steps[to] != 0) {
							s.clocks.preset[row] = steps[to];
						}
						break;
					}
				}
				s.clocks.failed = !write_clocks_preset(s.clocks);
				break;
			}
			if (id >= kPredict0 && id < kPredict0 + kPredictCount) {
				s.clarity.failed = !write_predict(kPredict[id - kPredict0]);
				s.clarity.predict = read_predict();
				break;
			}
			if (id >= kClarity0 && id < kClarity0 + kClarityCount) {
				s.clarity.failed = !write_clarity(kClarity[id - kClarity0]);
				s.clarity.chosen = s.clarity.running = read_clarity(); // the driver takes it up within a second
				break;
			}
			if (id >= kPreset0 && id < kPreset0 + PICO4_PANEL_PRESETS && !l.stored && l.presets[id - kPreset0] > 0 &&
			    shown_mm(l) > 0) {
				request_move(l, shown_mm(l), l.presets[id - kPreset0]);
			}
			break;
		}
		tab_dirty = true;
	};

	bool was_visible = false;
	while (running && !g_stop) {
		const double now = now_s();
		if (const double sl = slept_s(); sl > slept + kWokeS) {
			reconnect_from = now;
			slept = sl;
		}
		vr::VREvent_t e;
		while (overlay->PollNextOverlayEvent(tab, &e, sizeof(e))) {
			const double x = mirror_x(e.data.mouse.x, PICO4_SETTINGS_W, texts.rtl());
			const double y = PICO4_SETTINGS_H - e.data.mouse.y; // SteamVR's y points up
			switch (e.eventType) {
			case vr::VREvent_MouseMove: {
				const int at = pico4_hits_at(&s.hits, x, y);
				if (at != s.hover) {
					s.hover = at;
					tab_dirty = true;
				}
				// The slider follows the laser while held; the knob stops at 62 mm with the warning.
				if (s.pressed == kLensSlider && l.drag_from > 0) {
					bool refused;
					l.target = pico4_panel_gate(l.drag_from, pico4_panel_slider_mm(x, l.slider_x0, l.slider_x1), l.confirmed, &refused);
					l.warning = pico4_panel_warning_after(l.warning, refused, l.target);
					tab_dirty = true;
				}
				break;
			}
			case vr::VREvent_FocusLeave:
				s.hover = PICO4_HIT_NONE;
				scroll_x = scroll_y = 0;
				tab_dirty = true;
				break;
			case vr::VREvent_MouseButtonDown:
				s.pressed = s.hover = pico4_hits_at(&s.hits, x, y);
				if (s.pressed >= kPreset0 && s.pressed < kPreset0 + PICO4_PANEL_PRESETS) {
					l.pressed_preset = s.pressed - kPreset0;
					l.pressed_at = now;
					l.stored = false;
				}
				if (s.pressed == kLensSlider && l.mm > 0) {
					l.drag_from = shown_mm(l);
					bool refused;
					l.target = pico4_panel_gate(l.drag_from, pico4_panel_slider_mm(x, l.slider_x0, l.slider_x1), l.confirmed, &refused);
					l.warning = pico4_panel_warning_after(l.warning, refused, l.target);
				}
				tab_dirty = true;
				break;
			case vr::VREvent_MouseButtonUp: {
				const int was = s.pressed;
				s.pressed = PICO4_HIT_NONE;
				if (was == kLensSlider) {
					const double from = l.drag_from;
					l.drag_from = 0;
					if (from > 0 && fabs(l.target - from) >= 0.01) {
						start_move(l, l.target);
					}
				} else if (was != PICO4_HIT_NONE && was == pico4_hits_at(&s.hits, x, y)) {
					act(was);
				}
				l.pressed_preset = -1;
				l.stored = false;
				tab_dirty = true;
				break;
			}
			case vr::VREvent_ScrollSmooth: {
				// Up and down scroll the About list, left and right move the lenses (positive: up, left).
				const float dx = e.data.scroll.xdelta, dy = e.data.scroll.ydelta;
				if (!scroll_seen) {
					scroll_seen = true;
					printf("overpressure-settings: the thumbstick scrolls (%.2f, %.2f)\n", dx, dy);
					fflush(stdout);
				}
				const bool across = fabsf(dx) > fabsf(dy);
				const int down = across ? 0 : -pico4_scroll_steps(&scroll_y, dy);
				// The knob follows the stick, on a mirrored page (its distance growing to the left) too.
				const int wider = across ? (texts.rtl() ? 1 : -1) * pico4_scroll_steps(&scroll_x, dx) : 0;
				if (s.page == PICO4_SETTINGS_ABOUT && down != 0) {
					s.about.first = pico4_list_scroll(s.about.first, down, kAboutRows, 8);
					tab_dirty = true;
				} else if (s.page == PICO4_SETTINGS_LENSES && wider != 0 && shown_mm(l) > 0) {
					request_move(l, shown_mm(l), shown_mm(l) + wider * PICO4_PANEL_STEP_MM);
					tab_dirty = true;
				}
				break;
			}
			default: break;
			}
		}
		while (overlay->PollNextOverlayEvent(front, &e, sizeof(e))) {
			const double x = mirror_x(e.data.mouse.x, PICO4_FRONT_W, texts.rtl());
			const double y = PICO4_FRONT_H - e.data.mouse.y;
			if (e.eventType == vr::VREvent_MouseMove) {
				const int at = pico4_hits_at(&s.front_hits, x, y);
				front_dirty = front_dirty || at != s.front_hover;
				s.front_hover = at;
			} else if (e.eventType == vr::VREvent_FocusLeave) {
				s.front_hover = PICO4_HIT_NONE;
				front_dirty = true;
			} else if (e.eventType == vr::VREvent_MouseButtonDown) {
				s.front_pressed = pico4_hits_at(&s.front_hits, x, y);
				front_dirty = true;
			} else if (e.eventType == vr::VREvent_MouseButtonUp) {
				const int was = s.front_pressed;
				s.front_pressed = PICO4_HIT_NONE;
				if (was == kFrontClose && was == pico4_hits_at(&s.front_hits, x, y)) {
					show_front(false);
				}
				front_dirty = true;
			}
		}
		while (system->PollNextEvent(&e, sizeof(e))) {
			if (e.eventType == vr::VREvent_Quit) {
				system->AcknowledgeQuit_Exiting();
				running = false;
			} else if (e.eventType == vr::VREvent_TrackedDeviceUserInteractionStarted &&
			           e.trackedDeviceIndex == vr::k_unTrackedDeviceIndex_Hmd && front_shown) {
				// Put on (the wear sensor): the panel came up wherever the headset lay; in front again.
				placement.place(overlay, system, front);
			}
		}
		const bool visible = overlay->IsOverlayVisible(tab);
		if (visible && !was_visible && s.pressed == PICO4_HIT_NONE) {
			act(nav_id(s.page)); // the page as it was left, its values read again
		}
		was_visible = visible;
		// Leaving the lens page clears the warning's box, as PICO OS does when its panel closes.
		if ((!visible || s.page != PICO4_SETTINGS_LENSES) && (l.warning || l.confirmed)) {
			l.warning = l.confirmed = false;
			tab_dirty = true;
		}
		if (!visible && s.hover != PICO4_HIT_NONE) {
			s.hover = s.pressed = PICO4_HIT_NONE;
		}

		// The lenses: a held preset stores the distance, a finished move, the driver's distance.
		if (l.pressed_preset >= 0 && !l.stored && now - l.pressed_at >= PICO4_PANEL_HOLD_S && l.mm > 0) {
			l.presets[l.pressed_preset] = round(l.mm * 10) / 10;
			l.stored = true;
			if (!pico4_panel_presets_save(path.c_str(), l.presets)) {
				l.message = "lens_store_failed";
			}
			tab_dirty = true;
		}
		tab_dirty = reap_mover(l) || tab_dirty;
		return_knocked(l, now, s.pressed == kLensSlider);
		if (now >= next_read) {
			next_read = now + (visible ? 0.25 : 2.0);
			// Another program asks for a page (its number, pico4_settings_page): the furniture's, a test's.
			const std::string ask = runtime_path("overpressure-settings.page");
			if (FILE *p = fopen(ask.c_str(), "re")) {
				int page = 0;
				const bool read = fscanf(p, "%d", &page) == 1;
				fclose(p);
				unlink(ask.c_str());
				if (read && page > PICO4_SETTINGS_HOME && page < PICO4_SETTINGS_PAGES) {
					act(nav_id((enum pico4_settings_page)page));
				}
			}
			vr::ETrackedPropertyError pe;
			const float m = system->GetFloatTrackedDeviceProperty(vr::k_unTrackedDeviceIndex_Hmd, vr::Prop_UserIpdMeters_Float, &pe);
			follow_moves(l);
			if (pe == vr::TrackedProp_Success && m > 0.05f && fabs(m * 1000 - l.mm) >= 0.05) {
				l.mm = m * 1000;
				// Never set here, or moved while this was not running (in PICO OS): they belong where they are.
				if (!l.placed && (l.wanted <= 0 || fabs(l.mm - l.wanted) > 0.8)) {
					keep_at(l, round(l.mm * 2) / 2);
				}
				l.placed = true;
				tab_dirty = true;
			}
			// The driver has caught up with the finished move.
			if (l.mover <= 0 && s.pressed != kLensSlider && l.target > 0 && now - l.pressed_at > 2.5) {
				l.target = 0;
				tab_dirty = true;
			}
		}

		// Steam's language and the setup's state, from the client's registry and the setup's mark.
		if (now >= next_registry) {
			next_registry = now + 5;
			const std::string vdf = registry();
			setup_pending = pico4_setup_starts(pico4_pairing_oobe_done(vdf.c_str()), mark_exists("setup-done"));
			char lang[32];
			const std::string now_language = pico4_setup_registry_language(vdf.c_str(), lang, sizeof(lang)) ? lang : language;
			if (now_language != language || !texts.steam_found) {
				language = now_language;
				texts.load(language);
				overlay->SetOverlayName(tab, texts.our("settings_title").c_str());
				tab_dirty = front_dirty = true;
			}
		}

		// An unpair the row confirmed, once no other request holds the driver's socket.
		if (k.unpairing != 0 && !unpair.active() && !unpair.done && !pair.active() && !status.active()) {
			const char *hand = k.unpairing == 1 ? "left" : "right";
			if (unpair.start(std::string("unpair ") + hand)) {
				printf("overpressure-settings: unpairing the %s controller\n", hand);
				fflush(stdout);
			} else {
				k.unpairing = 0;
				k.message = "controller_radio";
				tab_dirty = true;
			}
		}
		if (unpair.poll() && unpair.done) {
			const bool ok = !unpair.answers.empty() && pico4_pairing_unpaired(unpair.answers.back().c_str());
			printf("overpressure-settings: %s\n", unpair.answers.empty() ? "unpair: no answer" : unpair.answers.back().c_str());
			fflush(stdout);
			if (!ok) {
				k.message = "controller_unpair_failed";
			}
			k.unpairing = 0;
			unpair.done = false;
			unpair.answers.clear();
			next_status = 0; // the new state, now
			tab_dirty = true;
		}
		// The controllers' state from the driver, while no pairing holds its socket; during the setup
		// only while the tab shows (the setup asks it itself).
		if (!pair.active() && !status.active() && !unpair.active() && now >= next_status && (!setup_pending || visible)) {
			next_status = now + 2;
			status.start("status");
		}
		if (status.poll() && status.done) {
			bool left, right, left_paired, right_paired;
			if (!status.answers.empty() && pico4_pairing_parse_status(status.answers[0].c_str(), &left, &right,
			                                                          &left_paired, &right_paired)) {
				if (!k.known || left != k.left || right != k.right) {
					tab_dirty = front_dirty = true;
				}
				// A controller gone, as PICO OS tells it: not while the setup pairs, and not for the
				// controllers' radio having slept with the system (they reconnect by themselves then).
				const enum pico4_notice n =
				    k.known ? pico4_settings_notice(k.left, k.right, k.left_paired, k.right_paired, left, right,
				                                    left_paired, right_paired)
				            : PICO4_NOTICE_NONE;
				if (n != PICO4_NOTICE_NONE && !setup_pending &&
				    (n == PICO4_NOTICE_UNPAIRED || now - reconnect_from >= PICO4_PAIRING_WAIT_S)) {
					show_notice(notice_key(n), now);
				}
				k.known = true;
				k.left = left;
				k.right = right;
				k.left_paired = left_paired;
				k.right_paired = right_paired;
				status_fresh = true;
				// A battery low, as PICO OS warns: once as it reaches level 1 (SteamVR has it from the driver).
				for (int i = 0; i < 2; i++) {
					const bool connected = i == 0 ? left : right;
					const vr::TrackedDeviceIndex_t d = system->GetTrackedDeviceIndexForControllerRole(
					    i == 0 ? vr::TrackedControllerRole_LeftHand : vr::TrackedControllerRole_RightHand);
					vr::ETrackedPropertyError pe = vr::TrackedProp_Success;
					const bool has = connected && d != vr::k_unTrackedDeviceIndexInvalid &&
					                 system->GetBoolTrackedDeviceProperty(d, vr::Prop_DeviceProvidesBatteryStatus_Bool, &pe) &&
					                 pe == vr::TrackedProp_Success;
					const float charge = has ? system->GetFloatTrackedDeviceProperty(d, vr::Prop_DeviceBatteryPercentage_Float, &pe) : -1;
					const int level = pico4_settings_battery_level(has && pe == vr::TrackedProp_Success, charge);
					if (!setup_pending && pico4_settings_battery_low(k.battery[i], level)) {
						show_notice(i == 0 ? "notice_battery_left" : "notice_battery_right", now);
					}
					k.battery[i] = level;
				}
			}
			status.answers.clear();
		}
		if (pair.poll()) {
			// The other hand reconnecting by itself while this one is listened for.
			for (; pair_told < pair.answers.size(); pair_told++) {
				const int other = pico4_pairing_connected(pair.answers[pair_told].c_str());
				if (other != 0) {
					(other == 1 ? k.left : k.right) = true;
					tab_dirty = front_dirty = true;
				}
			}
		}
		if (pair.done && k.pairing != 0) {
			const int result = pair.answers.empty() ? -1 : pico4_pairing_answer(pair.answers.back().c_str());
			if (result == 1) {
				// Connected now, before the next status: hands-free pairing must not take the other hand.
				(k.pairing == 1 ? k.left : k.right) = true;
			} else if (!k.hands_free) {
				k.message = "controller_pair_failed";
			}
			k.pairing = 0;
			next_status = 0; // the new state, now
			tab_dirty = front_dirty = true;
		}
		// Hands-free pairing: nothing can point at a panel while no controller is there. A paired
		// controller away (battery out, asleep) is waited for: a listening would make the station forget it.
		const int free_hand =
		    pico4_pairing_hands_free(!k.left && pico4_pairing_may_listen(k.left_paired),
		                             !k.right && pico4_pairing_may_listen(k.right_paired),
		                             k.last_hands_free);
		if (status_fresh && free_hand != 0 &&
		    pico4_settings_rescue(setup_pending, k.known, k.left, k.right, k.pairing, now - reconnect_from,
		                          PICO4_PAIRING_WAIT_S)) {
			show_front(true);
			k.last_hands_free = free_hand;
			start_pairing(free_hand, true);
			// SteamVR's dashboard (Steam's home) hides the panel, and nothing can point at it now:
			// closed, as the setup closes it for its own panel.
			static const char *const close_dashboard[] = {"pico4-steamvr-switch", "dashboard", "off", nullptr};
			if (overlay->IsDashboardVisible() && dashboard_off.pid <= 0 && dashboard_off.start(close_dashboard, false)) {
				printf("overpressure-settings: SteamVR's dashboard closed for the controllers in front\n");
				fflush(stdout);
			}
		}
		dashboard_off.poll();
		// Both there: the panel in front goes after a moment.
		if (front_shown && k.left && k.right) {
			if (both_since == 0) {
				both_since = now;
			} else if (now - both_since >= kBothShown) {
				show_front(false);
			}
		}
		if (front_shown) {
			placement.follow(overlay, system, front, now);
		}
		if (shown_notice.key != nullptr && now - shown_notice.at >= PICO4_NOTICE_S) {
			overlay->HideOverlay(notice);
			shown_notice = {};
		}

		// The updater: its status every second while its page shows, now and then on the others (the list's dot), and a step's start.
		if (up.starter.poll()) {
			if (up.starter.status != 0) {
				up.message = "updates_start_failed";
				up.started = 0; // the status as it is, again
			}
			up.next = 0;
			tab_dirty = true;
		}
		if (visible && !up.reader.active() && now >= up.next) {
			up.next = now + (s.page == PICO4_SETTINGS_UPDATES ? 1 : 60);
			const char *const argv[] = {"overpressure-update", "status", nullptr};
			up.reader.start(argv, true);
		}
		if (up.reader.poll()) {
			struct pico4_updates latest;
			const long long wall = (long long)time(nullptr);
			if (up.reader.status == 0 && pico4_updates_parse(up.reader.out.c_str(), &latest) &&
			    pico4_updates_take(&latest, up.started, wall, kStepHold)) {
				up.started = 0;
				if (memcmp(&latest, &up.status, sizeof(latest)) != 0) {
					up.status = latest;
					tab_dirty = true;
				}
			}
		}
		if (visible && s.page == PICO4_SETTINGS_CLOCKS && now >= s.clocks.next) {
			s.clocks.next = now + 1;
			read_clocks(s.clocks);
			tab_dirty = true;
		}
		if (visible && s.page == PICO4_SETTINGS_FLOOR && now >= s.clarity.floor_next) {
			const int was = s.clarity.floor;
			const double was_mm = s.clarity.floor_mm;
			read_floor(s.clarity);
			s.clarity.floor_next = now + 0.4;
			tab_dirty |= was != s.clarity.floor || was_mm != s.clarity.floor_mm;
		}
		// What moves: the spinners, the bars that cannot measure, a pairing's countdown.
		const bool moving = (s.page == PICO4_SETTINGS_UPDATES && updates_moving(up.status)) ||
		                    (s.page == PICO4_SETTINGS_CONTROLLERS && k.pairing != 0);
		if (visible && moving && now - up.animated >= kAnimation) {
			up.animated = now;
			tab_dirty = true;
		}
		if (front_shown && (k.pairing != 0 || !k.known)) {
			front_dirty = true;
		}

		// Once before anyone looks, so that the tab never opens blank.
		if (tab_dirty && (visible || !drawn)) {
			drawn = true;
			draw_tab(tab_surface, s, texts, now);
			if (!texture_show(gpu, tab_texture, tab_surface, overlay, tab)) {
				fprintf(stderr, "overpressure-settings: image not accepted\n");
			}
			tab_dirty = false;
		}
		if (front_dirty && front_shown) {
			draw_front(front_surface, s, texts, now);
			if (!texture_show(gpu, front_texture, front_surface, overlay, front)) {
				fprintf(stderr, "overpressure-settings: image not accepted\n");
			}
			front_dirty = false;
		}
		usleep(visible || front_shown || shown_notice.key != nullptr ? 16000 : 200000);
	}
	pair.finish();
	unpair.finish();
	status.finish();
	cairo_surface_destroy(tab_surface);
	cairo_surface_destroy(front_surface);
	cairo_surface_destroy(notice_surface);
	overlay->DestroyOverlay(notice);
	overlay->DestroyOverlay(front);
	overlay->DestroyOverlay(tab);
	vrs.shutdown();
	return 0;
}
