#!/usr/bin/python3
# SPDX-License-Identifier: Unlicense
"""The clocks page's service (root): puts the preset in force when asked and says what runs.

Every start is stock, and nothing beyond the lists below is ever set; overpressure-settings offers the same lists. Only
the decoder goes above what the chip is sold for, and only with EZFrame's module (kernel/vdecboost): without it the
decoder stays at 444 MHz. The CPU's numbers lift the session's own limit, at most to the chip's stock maximum; the
GPU's only lower it.

~/.config/pico4-clocks: the preset, four numbers in MHz: the decoder, the big cores, the fastest core, the GPU.
/run/user/1000/pico4-clocks.req: "apply" or "stock"; what was asked before this service started does not count.
/run/pico4-clocks.state: "stock", "on", "wait" (the decoder works, its clock changes once the stream ends) or "hot"
(too hot, back to stock), then the four limits in force; written every second.
"""

from __future__ import annotations

import os
import stat
import time
from pathlib import Path

PRESET = Path("/home/steamos/.config/pico4-clocks")
REQUEST = Path("/run/user/1000/pico4-clocks.req")
STATE = Path("/run/pico4-clocks.state")
DECODER = Path("/sys/module/vdecboost/parameters/mhz")
GPU = Path("/sys/class/devfreq/3d00000.gpu")
CPUS = Path("/sys/devices/system/cpu/cpufreq")
THERMAL = Path("/sys/class/thermal")

LISTS = (
    (444, 480, 500, 532, 564, 580, 600, 620, 640, 664),
    (1382, 1574, 1766, 1958, 2054, 2150, 2246, 2342, 2419),
    (1401, 1632, 1862, 1977, 2073, 2265, 2457, 2649, 2841),
    (305, 400, 441, 490, 525, 587),
)
STOCK = (444, 1958, 1977, 587)
HOT_C = 93
HOT_SECONDS = 5


def read(path: Path) -> str:
    """Return a small file's text, "" when it cannot be read."""
    try:
        return path.read_text(encoding="ascii", errors="replace").strip()
    except OSError:
        return ""


def write(path: Path, value: int) -> bool:
    """Write a number into a sysfs file."""
    try:
        path.write_text(str(value), encoding="ascii")
    except OSError:
        return False
    return True


def user_file(path: Path) -> tuple[int, str]:
    """Return the time and the text of a file the user writes: a regular one only, no link, its first 128 bytes."""
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC)
    except OSError:
        return 0, ""
    try:
        about = os.fstat(fd)
        if not stat.S_ISREG(about.st_mode):
            return 0, ""
        return about.st_mtime_ns, os.read(fd, 128).decode("ascii", "replace").strip()
    finally:
        os.close(fd)


def preset() -> tuple[int, ...] | None:
    """Return the user's preset if each number is one the lists allow."""
    try:
        numbers = tuple(int(word) for word in user_file(PRESET)[1].split())
    except ValueError:
        return None
    if len(numbers) != len(LISTS) or not all(n in allowed for n, allowed in zip(numbers, LISTS)):
        return None
    return numbers


def exact(table: Path, mhz: int) -> int:
    """Return the entry of the kernel's own table (kHz or Hz) with these MHz, 0 without one."""
    entries = [int(word) for word in read(table).split()]
    unit = 10**6 if max(entries, default=0) >= 10**8 else 1000
    return next((entry for entry in entries if entry // unit == mhz), 0)


def running() -> tuple[int, ...]:
    """Return the four limits in force, MHz."""
    return (
        int(read(DECODER) or 0) or STOCK[0],
        int(read(CPUS / "policy4" / "scaling_max_freq") or 0) // 1000,
        int(read(CPUS / "policy7" / "scaling_max_freq") or 0) // 1000,
        int(read(GPU / "max_freq") or 0) // 10**6,
    )


def put(wanted: tuple[int, ...]) -> bool:
    """Put the limits in force; False while the decoder is busy and keeps its clock."""
    have = running()
    for i, policy in ((1, "policy4"), (2, "policy7")):
        if have[i] != wanted[i]:
            entry = exact(CPUS / policy / "scaling_available_frequencies", wanted[i])
            write(CPUS / policy / "scaling_max_freq", entry) if entry else None
    if have[3] != wanted[3]:
        entry = exact(GPU / "available_frequencies", wanted[3])
        write(GPU / "max_freq", entry) if entry else None
    if have[0] == wanted[0] or not DECODER.exists():
        return True
    return write(DECODER, 0 if wanted[0] == STOCK[0] else wanted[0])


def hottest() -> float:
    """Return the hottest of the CPU's, GPU's and decoder's sensors, degrees C."""
    zones = [zone for zone in THERMAL.glob("thermal_zone*") if read(zone / "type").startswith(("cpu", "gpu", "video"))]
    return max((int(read(zone / "temp") or 0) for zone in zones), default=0) / 1000


class Clocks:
    """What was asked for and what is held."""

    def __init__(self) -> None:
        """Start at stock, or keep what a restarted service finds above it."""
        self.seen = user_file(REQUEST)[0]
        self.word = "stock"
        self.wanted: tuple[int, ...] | None = None  # None: nothing to hold
        self.hot = 0
        now = running()
        if any(now[i] > STOCK[i] for i in range(3)):
            self.word, self.wanted = "on", now

    def ask(self) -> None:
        """Take up a new request."""
        when, text = user_file(REQUEST)
        if not when or when == self.seen:
            return
        self.seen = when
        chosen = preset()
        if text == "stock":
            self.word, self.wanted = "stock", STOCK
        elif text == "apply" and chosen:
            self.word, self.wanted, self.hot = "on", chosen, 0

    def step(self) -> str:
        """Hold the limits for another second and return the state's line."""
        self.ask()
        if self.word == "on":
            self.hot = self.hot + 1 if hottest() >= HOT_C else 0
            if self.hot >= HOT_SECONDS:
                self.word, self.wanted = "hot", STOCK
        # Every second: a restart of SteamVR's session sets the CPU's limits of its own.
        done = put(self.wanted) if self.wanted else True
        if done and self.wanted == STOCK:
            self.wanted = None
        return " ".join([self.word if done else "wait", *(str(n) for n in running())])


def main() -> None:
    """Serve until stopped."""
    clocks = Clocks()
    part = STATE.with_suffix(".new")
    while True:
        part.write_text(clocks.step() + "\n", encoding="ascii")
        part.chmod(0o644)
        part.replace(STATE)
        time.sleep(1)


if __name__ == "__main__":
    main()
