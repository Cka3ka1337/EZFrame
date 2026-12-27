# SPDX-License-Identifier: Unlicense
"""joint.py пары: файл:контроллер:трекер ... --spin файл[@dx,dy,dz] ... [--shift dx,dy,dz] : (ПК) одна поправка D (6 степеней) по всему сразу: жёсткие пары контроллер+трекер (у каждого файла своё крепление) и обороты тела (шлем против груди, пояса, колен, ступней). Все данные приводятся к НЫНЕШНЕМУ положению трекеров"""

import sys, numpy as np
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ids import *
from pair import load, at
from scipy.spatial.transform import Rotation as R
from scipy.optimize import least_squares

A = sys.argv[1:]
cut = A.index("--spin") if "--spin" in A else len(A)
pairs = [a.split(":") for a in A[:cut]]
spins = A[cut + 1 :]
PV = np.array([1.0, 1.4, -1.1])
P = []
S = []
rng = np.random.default_rng(1)
for f, cs, ks in pairs:
    o = load(f)
    c = next(s for s in o if s.endswith(cs))
    k = next(s for s in o if s.endswith(ks))
    T = np.arange(max(o[c][1][0], o[k][1][0]) + 0.2, min(o[c][1][-1], o[k][1][-1]) - 0.2, 0.08)
    pc, qc = at(o[c], T)
    pk, qk = at(o[k], T + 0.03)
    x = qk.inv().apply(pc - pk)
    W = 38
    cen = np.array([np.median(x[i : i + W], 0) for i in range(0, len(T) - W, W // 3)])
    near = np.array([(np.linalg.norm(cen - q, axis=1) < 0.012).sum() for q in cen])
    m = cen[near.argmax()]
    on = np.linalg.norm(x - m, axis=1) < 0.03
    on = np.convolve(on, np.ones(19) / 19, "same") > 0.8
    t = T[on]
    P.append((o[c], o[k], t, *at(o[c], t), (at(o[k], t + 0.03)[1].inv() * at(o[c], t)[1]).mean(), m, f))
    print(f.split("/")[-1], "пара %.0f с, крепление" % (on.sum() * 0.08), np.round(1e3 * m))
LV = tuple(tuple(x for x in g if x) for g in ((CHEST,), (HIP,), KNEES, FEET))
LV = tuple(g for g in LV if g)


def yawof(q):
    f = q.apply([0, 0, 1])
    g = q.apply([0, 1, 0])
    h = np.where(np.abs(f[:, 1:2]).mean() < np.abs(g[:, 1:2]).mean(), f, g)
    return np.unwrap(np.arctan2(h[:, 0], h[:, 2]))


for a in spins:
    f, *s = a.split("@")
    off = np.array([float(x) for x in s[0].split(",")]) / 1e3 if s else np.zeros(3)
    o = load(f)
    key = lambda s: next(k for k in o if k.endswith(s))
    h = next(s for s in o if o[s][0] == 1)
    c = key(CHEST)
    T = np.arange(1, min(o[s][1][-1] for s in o) - 1, 0.2)
    ph = at(o[h], T)[0]
    y = yawof(at(o[c], T)[1])
    for ids in LV:
        pm = np.mean([at(o[key(s)], T)[0] for s in ids], 0) + off
        b = ((y % (2 * np.pi)) / (2 * np.pi) * 12).astype(int)
        w = 1 / np.maximum(np.bincount(b, minlength=12)[b], 15.0)
        S.append((ph, pm, y, np.sqrt(w / w.mean()), f))
nP, nS = len(P), len(S)


def unpack(z):
    return z[:3], z[3:6], z[6 : 6 + 7 * nP].reshape(nP, 7), z[6 + 7 * nP :].reshape(nS, 2)


def res(z, use=None, raw=False):
    w, d, X, Y = unpack(z)
    D = R.from_rotvec(w)
    out = []
    rep = []
    for j, (c, k, t, p, q, r0, m, f) in enumerate(P):
        a, b = at(k, t + X[j, 0])
        e = D.apply(a + b.apply(X[j, 4:7]) - PV) + PV + d - p
        g = ((D * b * R.from_rotvec(X[j, 1:4])).inv() * q).as_rotvec()
        u = np.ones(len(t)) if use is None else use[0][j]
        n = np.sqrt(max(1, len(t) / 60))
        out += [(e / 0.006 * u[:, None] / n).ravel(), (g / np.radians(1.3) * u[:, None] / n).ravel()]
        rep.append((np.median(np.linalg.norm(e, axis=1)), np.degrees(np.median(np.linalg.norm(g, axis=1)))))
    for j, (ph, pm, y, sw, f) in enumerate(S):
        q = D.apply(pm - PV) + PV + d
        C, s = np.cos(y), np.sin(y)
        e = np.c_[ph[:, 0] - q[:, 0] - (C * Y[j, 0] + s * Y[j, 1]), ph[:, 2] - q[:, 2] - (-s * Y[j, 0] + C * Y[j, 1])]
        u = np.ones(len(y)) if use is None else use[1][j]
        n = np.sqrt(max(1, len(y) / 45))
        out.append((e / 0.03 * sw[:, None] * u[:, None] / n).ravel())
        rep.append(np.median(np.linalg.norm(e, axis=1)))
    out += [w / np.radians(1.0), d / 0.03]
    return rep if raw else np.concatenate(out)


z0 = np.r_[np.zeros(6), *[np.r_[0.03, p[5].as_rotvec(), p[6]] for p in P], np.zeros(2 * nS)]
xs = np.r_[[0.01] * 3, [0.01] * 3, np.tile([0.02] + [0.05] * 3 + [0.01] * 3, nP), np.full(2 * nS, 0.05)]
run = lambda use=None: least_squares(res, z0, args=(use,), loss="soft_l1", x_scale=xs, max_nfev=25).x
z = run()
w, d, X, Y = unpack(z)
go = lambda z, q: R.from_rotvec(z[:3]).apply(q - PV) + PV + z[3:6] - q
J = []
for r in range(5):
    J.append(
        run(
            (
                [(np.arange(len(p[2])) * 5 // len(p[2]) != r).astype(float) for p in P],
                [(np.arange(len(s[2])) * 5 // len(s[2]) != r).astype(float) for s in S],
            )
        )
    )
print(
    "остатки:",
    [
        ("%.1f мм %.2f°" % (1e3 * a[0], a[1]) if isinstance(a, tuple) else "%.0f мм" % (1e3 * a))
        for a in res(z, None, True)
    ],
)
print(
    "поворот D, °: (%+.2f %+.2f %+.2f), сдвиг у (1; 1,4; −1,1): (%+.1f %+.1f %+.1f) мм" % (*np.degrees(w), *(1e3 * d))
)
for n, y in (("голова", 2.15), ("пояс", 1.7), ("колени", 1.25), ("ступни", 0.76)):
    q = np.array([1.0, y, -1.1])
    e = 1e3 * go(z, q)
    s = 1e3 * np.std([go(j, q) for j in J], 0) * np.sqrt(4)
    print("  %-7s сдвинуть (%+5.1f %+5.1f %+5.1f) мм, ± (%.0f %.0f %.0f)" % (n, *e, *s))
np.save(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "rec", "D.npy"), z[:6]
)  # поворот (рад, xyz) и сдвиг (м) у точки PV
