# SPDX-License-Identifier: Unlicense
"""scale.py файл:контроллер:трекер ... : (ПК) масштаб мира шлема против мира станций по жёсткой паре: насколько ещё растянуть трекеры сверх нынешнего. Работает размах движения"""

import sys, numpy as np
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pair import load, at
from scipy.spatial.transform import Rotation as R
from scipy.optimize import least_squares

P = []
for a in sys.argv[1:]:
    f, cs, ks = a.split(":")
    o = load(f)
    c = next(s for s in o if s.endswith(cs))
    k = next(s for s in o if s.endswith(ks))
    T = np.arange(max(o[c][1][0], o[k][1][0]) + 0.2, min(o[c][1][-1], o[k][1][-1]) - 0.2, 0.08)
    pc, qc = at(o[c], T)
    pk, qk = at(o[k], T + 0.03)
    x = qk.inv().apply(pc - pk)
    cen = np.array([np.median(x[i : i + 38], 0) for i in range(0, len(T) - 38, 12)])
    m = cen[np.array([(np.linalg.norm(cen - q, axis=1) < 0.012).sum() for q in cen]).argmax()]
    on = np.convolve(np.linalg.norm(x - m, axis=1) < 0.03, np.ones(19) / 19, "same") > 0.8
    t = T[on]
    P.append((o[k], t, *at(o[c], t), (qk[on].inv() * qc[on]).mean(), m))
    print(
        f.split("/")[-1],
        "%.0f с, размах по осям, м" % (on.sum() * 0.08),
        np.round(np.percentile(pc[on], 97, axis=0) - np.percentile(pc[on], 3, axis=0), 2),
    )
PV = np.median(np.vstack([p[2] for p in P]), 0)
n = len(P)


def res(z, use=None):
    D = R.from_rotvec(z[:3])
    X = z[7:].reshape(n, 7)
    out = []
    for j, (k, t, p, q, r0, m) in enumerate(P):
        a, b = at(k, t + X[j, 0])
        e = D.apply(a - PV) * (1 + z[6]) + (D * b).apply(X[j, 4:7]) + PV + z[3:6] - p
        g = ((D * b * R.from_rotvec(X[j, 1:4])).inv() * q).as_rotvec()
        u = np.ones(len(t)) if use is None else use[j]
        out += [(e / 0.006 * u[:, None]).ravel(), (g / np.radians(1.0) * u[:, None]).ravel()]
    return np.concatenate(out)


z0 = np.r_[np.zeros(7), *[np.r_[0.03, p[4].as_rotvec(), p[5]] for p in P]]
xs = np.r_[[0.01] * 3, [0.01] * 3, 0.005, np.tile([0.02] + [0.05] * 3 + [0.01] * 3, n)]
run = lambda u=None: least_squares(res, z0, args=(u,), loss="soft_l1", x_scale=xs, max_nfev=25).x[6]
s = run()
J = np.array([run([(np.arange(len(p[1])) * 6 // len(p[1]) != r).astype(float) for p in P]) for r in range(6)])
print("трекеры растянуть ещё на %+.2f %% ± %.2f %% (сейчас 1.0069)" % (100 * s, 100 * np.std(J) * np.sqrt(5)))
