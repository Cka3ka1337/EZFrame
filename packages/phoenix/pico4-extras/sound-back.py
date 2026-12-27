#!/usr/bin/python3
# SPDX-License-Identifier: Unlicense
"""sound_back.py [dry|--wake] : (root) the stream's sound back when PipeWire was restarted and vrlink was left with a dead connection. The stream is not restarted.
vrlink compares its sample rate with every audio packet of the PC. SVLClientAudio: +0xc4c rate now, +0xc50 channels, +0xc40 the PC's rate, +0x1dd4 running. Another number at +0xc4c makes it reopen the sound by itself (Init(true)). Only for the vrlink builds in KNOWN (sha256: vtable).
--wake: started after a sleep, watches for 30 s and acts only if the stream's output stays unconnected"""

import os, struct, sys, hashlib, time

KNOWN = {"1d5e1c46c671": 0x25A618}
CUR, CH, FAR, LIVE, SIZE = 0xC4C, 0xC50, 0xC40, 0x1DD4, 7648
LOG = os.environ.get("VRLINK_LOG", "/home/steamos/.local/share/Steam/logs/vrlink.txt")


def vrlink():
    for p in os.listdir("/proc"):
        try:
            if p.isdigit() and os.readlink("/proc/%s/exe" % p).endswith("/linuxarm64/vrlink"):
                return int(p)
        except OSError:
            pass


def tail(n=400000):
    with open(LOG, "rb") as f:
        f.seek(max(0, os.path.getsize(LOG) - n))
        return f.read().decode("utf-8", "ignore")


def dead():
    l = [x for x in tail().splitlines() if "Output stream (" in x]
    return bool(l) and l[-1].rstrip().endswith("unconnected")


def poke(pid, dry=False):
    vt = KNOWN.get(hashlib.sha256(open("/proc/%d/exe" % pid, "rb").read()).hexdigest()[:12])
    if vt is None:
        return "unknown vrlink build, left alone"
    M = [l.split(None, 5) for l in open("/proc/%d/maps" % pid)]
    base = next(
        int(m[0].split("-")[0], 16) for m in M if len(m) > 5 and m[5].strip().endswith("/vrlink") and int(m[2], 16) == 0
    )
    want = struct.pack("<Q", base + vt)
    found = []
    with open("/proc/%d/mem" % pid, "r+b", buffering=0) as mem:
        for m in M:
            if m[1][:2] != "rw" or (len(m) > 5 and m[5].strip() not in ("", "[heap]") and not m[5].startswith("[anon")):
                continue
            a, e = (int(x, 16) for x in m[0].split("-"))
            if e - a > 1 << 30:
                continue
            for o in range(a, e, 1 << 24):
                try:
                    mem.seek(o)
                    b = mem.read(min((1 << 24) + SIZE, e - o))
                except (OSError, ValueError):
                    break
                i = b.find(want)
                while i >= 0:
                    if i % 8 == 0 and i + SIZE <= len(b) and i < 1 << 24:
                        cur, ch = struct.unpack_from("<ii", b, i + CUR)
                        far = struct.unpack_from("<i", b, i + FAR)[0]
                        if ch in (1, 2) and cur in (44100, 48000) and far in (44100, 48000):
                            found.append((o + i, cur, ch, far, b[i + LIVE]))
                    i = b.find(want, i + 1)
        if len(found) != 1:
            return "%d audio objects, left alone" % len(found)
        at, cur, ch, far, live = found[0]
        print(
            "pid",
            pid,
            "object",
            hex(at),
            "rate",
            cur,
            "from the PC",
            far,
            "channels",
            ch,
            "running" if live else "stopped",
        )
        if dry:
            return "dry run: nothing changed"
        if cur == far:
            mem.seek(at + CUR)
            mem.write(struct.pack("<i", 44100 if far == 48000 else 48000))


def heal(wait):
    n = os.path.getsize(LOG)
    e = poke(vrlink())
    if e:
        return e
    for _ in range(int(wait * 5)):
        time.sleep(0.2)
        with open(LOG, "rb") as f:
            f.seek(n)
            s = f.read().decode("utf-8", "ignore")
        if "Output stream" in s and "state changed: streaming" in s:
            return "sound is back"
    return "not yet: no audio packets from the PC"


if __name__ == "__main__":
    if "--wake" in sys.argv:
        bad = 0
        for _ in range(30):
            time.sleep(1)
            if not vrlink():
                sys.exit()
            bad = bad + 1 if dead() else 0
            if bad == 3:
                break
        else:
            print("the stream has its sound")
            sys.exit()
        for _ in range(4):
            r = heal(8) if vrlink() else "the stream ended"
            print(r, flush=True)
            if not r.startswith("not yet"):
                break
    elif not vrlink():
        sys.exit("no stream")
    elif "dry" in sys.argv:
        print("connection dead" if dead() else "connection alive")
        print(poke(vrlink(), True))
    else:
        print(heal(6))
