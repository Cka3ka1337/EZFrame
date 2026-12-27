# SPDX-License-Identifier: Unlicense
"""levels.py запись.npz[@dx,dy,dz] ... : (ПК) ошибка совмещения по поворотам тела, без трекера на шлеме: место шлема = место трекера + R(тела)·x + e. x крутится вместе с телом (осанка, рост), e стоит в комнате = на столько надо сдвинуть трекеры. По высотам: грудь, пояс, середина колен, середина ступней → сдвиг и наклон. Запись: pair.py only 80 имя, человек стоит ровно и медленно делает 4 оборота"""

import sys, numpy as np
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ids import *
from pair import load, at
from scipy.spatial.transform import Rotation as R

LV = [
    (n, tuple(x for x in g if x))
    for n, g in (("грудь", (CHEST,)), ("пояс", (HIP,)), ("колени", KNEES), ("ступни", FEET))
]
LV = [(n, g) for n, g in LV if g]


def yawof(q):
    f = q.apply([0, 0, 1])
    g = q.apply([0, 1, 0])
    h = np.where(np.abs(f[:, 1:2]).mean() < np.abs(g[:, 1:2]).mean(), f, g)
    return np.unwrap(np.arctan2(h[:, 0], h[:, 2]))


# файл@dx,dy,dz (мм): к моменту этой записи трекеры уже были сдвинуты на столько; ошибка считается относительно ПОСЛЕДНЕГО файла
OFF = [
    np.array([float(x) for x in f.split("@")[1].split(",")]) / 1e3 if "@" in f else np.zeros(3) for f in sys.argv[1:]
]
NAMES = [f.split("@")[0] for f in sys.argv[1:]]
out = {}
for nm, ids in LV:
    A = []
    Y = []
    W = []
    blk = []
    z = []
    for j, f in enumerate(NAMES):
        o = load(f)
        key = lambda s: next(k for k in o if k.endswith(s))
        h = next(s for s in o if o[s][0] == 1)
        c = key(CHEST)
        K = [key(s) for s in ids]
        T = np.arange(max(o[s][1][0] for s in [h, c] + K) + 0.2, min(o[s][1][-1] for s in [h, c] + K) - 0.2, 0.1)
        ph, _ = at(o[h], T)
        _, qc = at(o[c], T)
        pm = np.mean([at(o[s], T)[0] for s in K], 0)
        y = yawof(qc)
        u = (ph - pm - (OFF[-1] - OFF[j]))[:, [0, 2]]
        n = len(T)
        C, S = np.cos(y), np.sin(y)
        a = np.zeros((2 * n, 4))
        a[0::2] = np.c_[C, S, np.ones(n), np.zeros(n)]
        a[1::2] = np.c_[-S, C, np.zeros(n), np.ones(n)]
        b = ((y % (2 * np.pi)) / (2 * np.pi) * 12).astype(int)
        w = 1 / np.maximum(np.bincount(b, minlength=12)[b], 20.0)
        A.append(a)
        Y.append(u.ravel())
        W.append(np.repeat(w, 2))
        blk.append(np.repeat((T // 8).astype(int) + 1000 * j, 2))
        z.append(pm[:, 1])
    A, Y, W, blk = np.vstack(A), np.concatenate(Y), np.concatenate(W), np.concatenate(blk)

    def fit(m):
        r = np.ones(m.sum())
        for _ in range(12):
            s = np.sqrt(W[m] * r)
            x = np.linalg.lstsq(A[m] * s[:, None], Y[m] * s, rcond=None)[0]
            e = (Y[m] - A[m] @ x).reshape(-1, 2)
            d = np.linalg.norm(e, axis=1)
            r = np.repeat(1 / (1 + (d / 0.03) ** 2), 2)
        return x, d

    x, d = fit(np.ones(len(Y), bool))
    ub = np.unique(blk)
    J = np.array([fit(blk != b)[0][2:] for b in ub])
    se = np.sqrt(((J - J.mean(0)) ** 2).sum(0) * (len(ub) - 1) / len(ub))
    out[nm] = (np.median(np.concatenate(z)), 1e3 * x[2:], 1e3 * se)
    print(
        "%-7s высота %.2f: трекеры надо сдвинуть вправо %+.0f ±%.0f, назад %+.0f ±%.0f мм (качание тела %.0f мм)"
        % (nm, out[nm][0], 1e3 * x[2], 1e3 * se[0], 1e3 * x[3], 1e3 * se[1], 1e3 * np.median(d))
    )
