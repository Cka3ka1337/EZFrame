# SPDX-License-Identifier: Unlicense
"""listen.py [с=10] [каждый=3] [выход.npz] : (ПК) попросить у шлема точки станций (pico-stations) и сравнить с нарисованными SteamVR станциями. Пишет лучи: t, камера, o, q(wxyz), r, x, y, сумма, размер, скорость"""

import socket, struct, time, sys, os, numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ids import *
from scipy.spatial.transform import Rotation as R

T = float(sys.argv[1]) if len(sys.argv) > 1 else 10
EV = int(sys.argv[2]) if len(sys.argv) > 2 else 3
OUT = sys.argv[3] if len(sys.argv) > 3 else None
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
by = 0
S = {}
try:
    import openvr

    openvr.init(openvr.VRApplication_Background)
    v = openvr.VRSystem()
    A = v.getDeviceToAbsoluteTrackingPose(openvr.TrackingUniverseRawAndUncalibrated, 0, 64)
    for i in range(64):
        if v.getTrackedDeviceClass(i) == 4 and A[i].bPoseIsValid:
            S[v.getStringTrackedDeviceProperty(i, openvr.Prop_SerialNumber_String)[4:8]] = np.array(
                [list(r) for r in A[i].mDeviceToAbsoluteTracking]
            )
    openvr.shutdown()
except Exception as e:
    print("SteamVR на ПК недоступна", type(e).__name__)
while time.time() - t0 < T:
    if time.time() - ask > 1:
        ask = time.time()
        s.sendto(struct.pack("<II", 0x31515453, EV), (HEADSET, 28713))
    try:
        b, _ = s.recvfrom(4096)
    except socket.timeout:
        continue
    h = struct.unpack(HF, b[:hs])
    if h[0] != 0x31415453:
        continue
    n += 1
    by += len(b)
    rooms.add(h[2])
    for i in range(h[1]):
        d = struct.unpack(DF, b[hs + i * ds : hs + (i + 1) * ds])
        X.append((h[3] * 1e-9, d[15], *d[:10], *d[10:13], d[13], h[4]))
X = np.array(X) if X else np.zeros((0, 17))
print("пакетов %d (%.1f/с, %.1f кБ/с), точек %d, карт %d" % (n, n / T, by / T / 1e3, len(X), len(rooms)))
if len(X) and S:
    d = R.from_quat(X[:, [6, 7, 8, 5]]).apply(X[:, 9:12])
    nm = STATIONS
    for k in sorted(S, key=lambda k: nm.get(k, k)):
        p = S[k][:, 3] + S[k][:, :3] @ np.array([0, -0.0074, -0.024])
        u = p - X[:, 2:5]
        r = np.linalg.norm(u, axis=1, keepdims=True)
        a = np.degrees(np.arccos(np.clip((u / r * d).sum(1), -1, 1)))
        m = a < 1
        print("  %s: точек ближе 1° %d, медиана %.2f°" % (nm.get(k, k), m.sum(), np.median(a[m]) if m.any() else -1))
if OUT:
    np.savez_compressed(OUT, X=X, names=np.array(list(S)), S=np.array(list(S.values())))
