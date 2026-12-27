# SPDX-License-Identifier: Unlicense
"""here.py [с=45] [действующая align.txt] [порт=28714] : (ПК) насколько трекеры сейчас мимо, по станциям в камерах шлема. Ничего не двигает. На шлеме: pico-stations 28714 (отдельно от службы: драйвер её не видит)"""

import socket, struct, time, sys, subprocess, os, numpy as np
from scipy.spatial.transform import Rotation as R

H = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, H)
from ids import *


def align(f):  # строка align.txt драйвера: комната, поворот wxyz, сдвиг, масштаб, ..., дата, что, станции и их места
    w = next(l.split() for l in open(f, encoding="utf-8") if "LHB-" in l)
    q = [float(x) for x in w[1:5]]
    b = {
        w[j][4:8]: np.array([float(x) for x in w[j + 1 : j + 4]])
        for j in range(20, len(w) - 3)
        if w[j].startswith("LHB-")
    }
    return dict(
        r=R.from_quat([q[1], q[2], q[3], q[0]]), t=np.array([float(x) for x in w[5:8]]), s=float(w[8]), b=b, when=w[18]
    )


T = float(sys.argv[1]) if len(sys.argv) > 1 else 45
P = os.environ["LOCALAPPDATA"] + "/PicoAlign/"
AL = sys.argv[2] if len(sys.argv) > 2 else P + "align.txt"
PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 28714
REF = P + "sight.txt"
import openvr

openvr.init(openvr.VRApplication_Background)
v = openvr.VRSystem()
al = align(AL)
lp, lq, full = {}, {}, {}
tr = []
A = v.getDeviceToAbsoluteTrackingPose(openvr.TrackingUniverseRawAndUncalibrated, 0, 64)
for i in range(64):
    c = v.getTrackedDeviceClass(i)
    if c in (1, 2, 3, 4) and A[i].bPoseIsValid:
        n = v.getStringTrackedDeviceProperty(i, openvr.Prop_SerialNumber_String)
        M = np.array([list(r) for r in A[i].mDeviceToAbsoluteTracking])
        U, _, W = np.linalg.svd(M[:, :3])
        if c == 4:
            k = n[4:8]
            full[k] = n
            lq[k] = al["r"].inv() * R.from_matrix(U @ W)
            lp[k] = al["r"].inv().apply(M[:, 3] - al["t"]) / al["s"]
        else:
            tr.append((n, M[:, 3]))
openvr.shutdown()
print(
    "калибровка",
    al["when"],
    "| станции: расхождение с записанными, мм:",
    {k: round(1e3 * np.linalg.norm(lp[k] - al["b"][k])) for k in lp if k in al["b"]},
)
print("устройства:", ", ".join("%s (%.2f %.2f %.2f)" % (n[-8:], *p) for n, p in tr))
HF = "<IIQqfI"
DF = "<3f4f3ffffHHBBH"
hs, ds = struct.calcsize(HF), struct.calcsize(DF)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(0.05)
t0 = time.time()
ask = 0
X = []
n = 0
rooms = set()
fast = 0
while time.time() - t0 < T:
    if time.time() - ask > 1:
        ask = time.time()
        s.sendto(struct.pack("<II", 0x31515453, 1), (HEADSET, PORT))
    try:
        b, _ = s.recvfrom(4096)
    except socket.timeout:
        continue
    h = struct.unpack(HF, b[:hs])
    if h[0] != 0x31415453:
        continue
    n += 1
    rooms.add(h[2])
    fast += h[4] >= 100
    for i in range(h[1]):
        d = struct.unpack(DF, b[hs + i * ds : hs + (i + 1) * ds])
        if h[4] < 100 and 35 <= d[13] <= 110 and d[14] >= 1000:
            X.append((h[3] * 1e-9, d[15], *d[:10], h[4], d[13]))
X = np.array(X) if X else np.zeros((0, 14))
print("наборов %d (быстро двигался %d), больших точек %d, карт %d" % (n, fast, len(X), len(rooms)))
if len(X) < 30:
    sys.exit("мало точек")
f = os.path.join(H, "here.bin")
with open(f, "wb") as o:
    o.write(struct.pack("<ii", len(lp), len(X)))
    for k in lp:
        o.write(full[k].encode().ljust(16, b"\0"))
        o.write(np.r_[lp[k], lq[k].as_quat()[[3, 0, 1, 2]]].astype("<f8").tobytes())
    X[:, 0] -= X[0, 0]
    o.write(X.astype("<f8").tobytes())
r = subprocess.run(
    [os.path.join(H, "sight_now.exe"), f, REF, AL]
    + ([P + "../PicoAlign/align.here.txt"] if "--write" in sys.argv else []),
    capture_output=True,
    creationflags=0x00004000,
)
print(r.stdout.decode("utf-8", "replace"))
