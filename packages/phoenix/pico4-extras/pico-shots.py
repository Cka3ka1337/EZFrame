#!/usr/bin/env python3
# SPDX-License-Identifier: Unlicense
"""pico-shots: снимок = ровно то, что видно в шлеме. SteamVR кладёт в снимок лишь середину вида (44° из 104, а при апскейлере и не то место).
В момент снимка берём кадр с панели (оба глаза, выпрямлен, весь круг линзы 52°) и подменяем им готовые файлы Steam: *_N_vr.jpg (оба глаза), *_N.jpg (левый), thumbnails/.
Стороны кадра в отношении SteamVR (960:1080 на глаз), чтобы галерея Steam его не растягивала; 2560 точек на 104° = 5/6 чёткости панели в середине."""

import ctypes, glob, os, struct, subprocess, sys, time

RT = os.environ.get("XDG_RUNTIME_DIR", "/run/user/1000")
W, H, HALF = 5120, 2880, 52
N = W * H * 3 // 2
SHOTS = os.path.expanduser("~/.local/share/Steam/userdata/*/760/remote/*/screenshots")
log = lambda *a: print("pico-shots:", *a, file=sys.stderr, flush=True)
GRAB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pico-shotgrab")


def grabber():
    return subprocess.Popen(
        [GRAB, str(W), str(H), "30", str(HALF), "2"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        env=dict(os.environ, VRGRAB_ONCE="1", VRGRAB_STRIPS="20"),
    )  # полосами: снимок не должен ронять кадры


def active():
    try:
        return open(RT + "/pico4-scanout-active").read().split()
    except OSError:
        return []


def ff(raw, vf, dst):
    t = dst + ".pico-new"
    r = subprocess.run(
        [
            "nice",
            "-n",
            "15",
            "ffmpeg",
            "-v",
            "error",
            "-y",
            "-f",
            "rawvideo",
            "-pix_fmt",
            "nv12",
            "-s",
            f"{W}x{H}",
            "-i",
            "-",
            "-vf",
            vf,
            "-frames:v",
            "1",
            "-q:v",
            "2",
            "-f",
            "mjpeg",
            t,
        ],
        input=raw,
    )
    if r.returncode == 0 and os.path.getsize(t) > 1000:
        os.replace(t, dst)
        return True
    if os.path.exists(t):
        os.unlink(t)
    return False


libc = ctypes.CDLL(None, use_errno=True)
fd = libc.inotify_init1(os.O_CLOEXEC)
assert libc.inotify_add_watch(fd, RT.encode(), 0x100) >= 0  # IN_CREATE
g = None
last = 0
size = None
while True:
    if (
        g is None or g.poll() is not None or active() != size
    ):  # чёткость сменилась: захват считает место глаз при запуске
        if g is not None:
            g.kill()
            g.wait()
        size = active()
        g = grabber()
    buf = os.read(fd, 65536)
    names = []
    o = 0
    while o < len(buf):
        _, _, _, n = struct.unpack_from("iIII", buf, o)
        names.append(buf[o + 16 : o + 16 + n].rstrip(b"\0").decode())
        o += 16 + n
    if "pico4-scanout-active.new" in names:
        time.sleep(0.3)
    if not any(x.startswith("Screenshot_") and x.endswith(".png") for x in names) or time.time() - last < 1:
        continue
    last = t0 = time.time()
    raw = b""
    if g.poll() is not None:
        g = grabber()
    try:
        g.stdin.write(b"x")
        g.stdin.flush()
        while len(raw) < N:
            c = g.stdout.read(N - len(raw))
            if not c:
                break
            raw += c
    except OSError:
        pass
    ms = (time.time() - t0) * 1000
    g.kill()
    g.wait()
    g = grabber()  # заново: буферы композитора меняются
    if len(raw) != N:
        log("кадр не снят")
        continue
    vr = None
    for _ in range(60):
        time.sleep(0.1)
        c = [f for f in glob.glob(SHOTS + "/*_vr.jpg") if os.stat(f).st_mtime > t0 - 0.2]
        if c:
            vr = max(c, key=os.path.getmtime)
            break
    if not vr:
        log("файл Steam не появился")
        continue
    time.sleep(0.5)
    mono = vr[:-7] + ".jpg"
    th = os.path.join(os.path.dirname(vr), "thumbnails", os.path.basename(mono))
    ok = (
        [ff(raw, "null", vr)]
        + ([ff(raw, f"crop={W // 2}:{H}:0:0", mono)] if os.path.exists(mono) else [])
        + ([ff(raw, f"crop={W // 2}:{H}:0:0,scale=200:225", th)] if os.path.exists(th) else [])
    )
    log(os.path.basename(vr), "заменён" if all(ok) else "НЕ заменён", f"кадр за {ms:.0f} мс")
