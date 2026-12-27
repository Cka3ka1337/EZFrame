# SPDX-License-Identifier: Unlicense
"""pair.py wait [с=540] [имя] | rec [с=60] [имя] | solve запись.npz | test : (ПК) человек крепко прижал трекер к контроллеру и водит, крутит. Контроллер ведёт шлем, трекер станции: пара должна быть жёсткой, отсюда ошибка нынешнего совмещения.
C(t) = D · K(t+τ) · X, X = как прижаты, D = поправка в комнате. Печатает поправку у рабочего места по высотам и строку для steer.py"""

import sys, time, numpy as np
from scipy.spatial.transform import Rotation as R, Slerp
from scipy.optimize import least_squares
import os

O = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rec") + "/"
os.makedirs(O, exist_ok=True)


def rec(T, name):
    import openvr

    openvr.init(openvr.VRApplication_Background)
    v = openvr.VRSystem()
    N = 64
    ids = [i for i in range(N) if v.getTrackedDeviceClass(i) in (1, 2, 3) and v.isTrackedDeviceConnected(i)]
    nm = {
        i: "%d|%s" % (v.getTrackedDeviceClass(i), v.getStringTrackedDeviceProperty(i, openvr.Prop_SerialNumber_String))
        for i in ids
    }
    D = {i: [] for i in ids}
    t0 = time.perf_counter()
    while time.perf_counter() - t0 < T:
        t = time.perf_counter()
        A = v.getDeviceToAbsoluteTrackingPose(openvr.TrackingUniverseRawAndUncalibrated, 0, N)
        for i in ids:
            p = A[i]
            if p.bPoseIsValid and p.eTrackingResult == 200:
                D[i].append((t - t0, *[x for r in p.mDeviceToAbsoluteTracking for x in r]))
        time.sleep(max(0, 1 / 150 - (time.perf_counter() - t)))
    openvr.shutdown()
    f = O + name + ".npz"
    np.savez_compressed(
        f, names=np.array(["%d|%s" % (i, nm[i]) for i in ids]), **{"d%d" % i: np.array(D[i]) for i in ids}
    )
    print("записано", f, {nm[i][-8:]: len(D[i]) for i in ids})
    return f


def wait(T, name, need=45):
    import openvr

    openvr.init(openvr.VRApplication_Background)
    v = openvr.VRSystem()
    N = 64
    ids = [i for i in range(N) if v.getTrackedDeviceClass(i) in (1, 2, 3) and v.isTrackedDeviceConnected(i)]
    cl = {i: v.getTrackedDeviceClass(i) for i in ids}
    sn = {i: v.getStringTrackedDeviceProperty(i, openvr.Prop_SerialNumber_String) for i in ids}
    D = {i: [] for i in ids}
    t0 = time.perf_counter()
    chk = t0 + 15
    got = None
    said = 0
    while time.perf_counter() - t0 < T:
        t = time.perf_counter()
        A = v.getDeviceToAbsoluteTrackingPose(openvr.TrackingUniverseRawAndUncalibrated, 0, N)
        for i in ids:
            p = A[i]
            if p.bPoseIsValid and p.eTrackingResult == 200:
                D[i].append((t - t0, *[x for r in p.mDeviceToAbsoluteTracking for x in r]))
        if t > chk:  # раз в 6 с: есть ли жёсткая пара за последние 80 с
            chk = t + 6
            o = {}
            for i in ids:
                a = np.array(D[i][-12000:])
                a = a[a[:, 0] > t - t0 - 80][::3] if len(a) else a
                if len(a) > 200:
                    M = a[:, 1:].reshape(-1, 3, 4)
                    U, _, V = np.linalg.svd(M[:, :, :3])
                    o[i] = (cl[i], a[:, 0], M[:, :, 3], R.from_matrix(U @ V))
            best = (0,)
            for c in o:
                for k in o:
                    if cl[c] == 2 and cl[k] == 3:
                        if np.median(np.linalg.norm(at(o[c], o[k][1][-200:])[0] - o[k][2][-200:], axis=1)) > 0.35:
                            continue
                        G = np.arange(max(o[c][1][0], o[k][1][0]) + 0.2, min(o[c][1][-1], o[k][1][-1]) - 0.2, 0.04)
                        if len(G) > 200:
                            q = stiff(o[c], o[k], G)
                            best = max(
                                best, (q[0] * 0.04, sn[c][-8:], sn[k][-8:], q[3][-60:].any()), key=lambda x: x[0]
                            )
            if best[0] - said > 5:
                said = best[0]
                print("%.0f с: %s + %s жёстко уже %.0f с" % (t - t0, best[1], best[2], best[0]), flush=True)
            if best[0] >= need:
                got = best
                break
        time.sleep(max(0, 1 / 150 - (time.perf_counter() - t)))
    openvr.shutdown()
    f = O + name + ".npz"
    np.savez_compressed(
        f,
        names=np.array(["%d|%d|%s" % (i, cl[i], sn[i]) for i in ids]),
        **{"d%d" % i: np.array(D[i][-15000:]) for i in ids},
    )
    print("записано", f, "пара найдена" if got else "пары не дождался", flush=True)
    return f


def load(f):
    d = np.load(f)
    o = {}
    for n in d["names"]:
        i, c, s = str(n).split("|")
        a = d["d" + i]
        if len(a) < 100:
            continue
        M = a[:, 1:].reshape(-1, 3, 4)
        U, _, V = np.linalg.svd(M[:, :, :3])
        o[s] = (int(c), a[:, 0], M[:, :, 3], R.from_matrix(U @ V))
    return o


def at(dev, t):
    c, tt, p, q = dev
    t = np.clip(t, tt[0], tt[-1])
    return np.stack([np.interp(t, tt, p[:, j]) for j in range(3)], 1), Slerp(tt, q)(t)


def stiff(C, K, T):  # доли секунд, где пара жёсткая: окна 1,2 с
    pc, qc = at(C, T)
    best = None
    for lag in np.arange(-0.12, 0.121, 0.02):
        pk, qk = at(K, T + lag)
        x = qk.inv().apply(pc - pk)
        r = qk.inv() * qc
        n = 30
        ok = np.zeros(len(T), bool)
        w = []
        for i in range(0, len(T) - n, n // 2):
            s = slice(i, i + n)
            sp = np.linalg.norm(x[s].std(0))
            m = r[s].mean()
            sr = np.degrees(np.median((m.inv() * r[s]).magnitude()))
            mov = np.linalg.norm(np.diff(pc[s], axis=0), axis=1).sum() + 0.1 * np.sum(
                (qc[s][1:] * qc[s][:-1].inv()).magnitude()
            )
            if sp < 0.012 and sr < 3 and np.linalg.norm(x[s].mean(0)) < 0.3 and mov > 0.12:
                ok[s] = True
                w.append(sp)
        q = (ok.sum(), -np.mean(w) if w else 0, lag, ok)
        if best is None or q[:2] > best[:2]:
            best = q
    return best


def solve(o, say=True, pairs=None):
    H = [s for s in o if o[s][0] == 2]
    T3 = [s for s in o if o[s][0] == 3]
    head = next((s for s in o if o[s][0] == 1), None)
    res = []
    for c in H:
        for k in T3:
            t0 = max(o[c][1][0], o[k][1][0]) + 0.2
            t1 = min(o[c][1][-1], o[k][1][-1]) - 0.2
            T = np.arange(t0, t1, 0.04)
            if len(T) < 100:
                continue
            res.append((*stiff(o[c], o[k], T), c, k, T))
    res.sort(key=lambda r: -r[0])
    if not res or res[0][0] < 150:
        print(
            "жёсткой пары не нашёл: лучшая %.0f с" % (res[0][0] * 0.04 if res else 0),
            res[0][4][-8:] if res else "",
            res[0][5][-8:] if res else "",
        )
        return None
    n, _, lag, ok, c, k, T = res[0]
    t = T[ok]
    pc, qc = at(o[c], t)
    mid = np.median(pc, 0)
    # подряд идущие жёсткие куски: в каждом своё X (мог перехватить)
    cut = np.where(np.diff(t) > 1.0)[0] + 1
    seg = np.zeros(len(t), int)
    for j in cut:
        seg[j:] += 1
    keep = [s for s in range(seg.max() + 1) if (seg == s).sum() >= 60]
    m = np.isin(seg, keep)
    t, pc, seg = t[m], pc[m], seg[m]
    qc = qc[m]
    seg = np.searchsorted(keep, seg)
    S = len(keep)
    if S == 0:
        print("жёсткие куски слишком коротки")
        return None
    pk, qk = at(o[k], t + lag)
    X0 = []
    for s in range(S):
        g = seg == s
        r = (qk[g].inv() * qc[g]).mean()
        X0 += [*r.as_rotvec(), *np.median(qk[g].inv().apply(pc[g] - pk[g]), 0)]

    def model(x):
        pk, qk = at(o[k], t + x[6])
        rD = R.from_rotvec(x[:3])
        X = x[7:].reshape(S, 6)
        rx = R.from_rotvec(X[seg, :3])
        return rD.apply(pk + qk.apply(X[seg, 3:]) - mid) + mid + x[3:6], rD * qk * rx

    def f(x):
        p, q = model(x)
        return np.r_[
            ((p - pc) / 0.004).ravel(),
            ((q.inv() * qc).as_rotvec() / np.radians(0.6)).ravel(),
            x[:3] / np.radians(1.5),
            (x[6] - lag) / 0.05,
        ]

    def run(w):
        g = lambda x: f(x) * w
        return least_squares(
            g,
            np.r_[0, 0, 0, 0, 0, 0, lag, X0],
            loss="soft_l1",
            x_scale=np.r_[np.full(3, 0.01), np.full(3, 0.01), 0.02, np.tile([0.05] * 3 + [0.01] * 3, S)],
            max_nfev=60,
        )

    N = len(t)
    one = np.ones(6 * N + 4)
    r = run(one)
    x = r.x
    p, q = model(x)
    rp = np.linalg.norm(p - pc, axis=1)
    rq = np.degrees((q.inv() * qc).magnitude())
    half = []
    for h in (0, 1):
        w = one.copy()
        g = (np.arange(N) < N / 2) == bool(h)
        w[: 3 * N][np.repeat(g, 3)] = 1e-3
        w[3 * N : 6 * N][np.repeat(g, 3)] = 1e-3
        half.append(run(w).x)
    go = lambda x, q: R.from_rotvec(x[:3]).apply(q - mid) + mid + x[3:6] - q
    if say:
        print(
            "пара %s + %s: жёстко %.0f с, кусков %d, остаток %.1f мм %.2f°, часы %+.0f мс, размах %.2f м, поворачивал на %.0f°"
            % (
                c[-8:],
                k[-8:],
                N * 0.04,
                S,
                1e3 * np.median(rp),
                np.median(rq),
                1e3 * x[6],
                np.linalg.norm(pc.max(0) - pc.min(0)),
                np.degrees((qc.mean().inv() * qc).magnitude().max()),
            )
        )
        here = mid if head is None else np.median(o[head][2], 0)
        for nm, y in (("голова", 2.15), ("пояс", 1.7), ("колени", 1.22), ("ступни", 0.76)):
            z = np.array([here[0], y, here[2]])
            d = go(x, z)
            e = go(half[0], z) - go(half[1], z)
            print(
                "  %-7s трекеры надо сдвинуть на %4.1f мм (вправо %5.1f, вверх %5.1f, назад %5.1f), половины записи расходятся на %.1f мм"
                % (nm, 1e3 * np.linalg.norm(d), *(1e3 * d), 1e3 * np.linalg.norm(e))
            )
        a = np.degrees(x[:3])
        print("  поворот: вокруг вертикали %+.2f°, наклоны %+.2f° %+.2f°" % (a[1], a[0], a[2]))
        z = np.array([here[0], 1.3, here[2]])
        d = 1e3 * go(x, z)
        print("  то же строкой: сдвиг мм %.1f %.1f %.1f, вокруг вертикали %.3f°" % (*d, a[1]))
    return x, mid, half


def test():
    rng = np.random.default_rng(3)
    t = np.arange(0, 40, 1 / 150)
    s = lambda f, p, a: a * np.sin(2 * np.pi * f * t + p)
    pk = np.stack([1 + s(0.21, 0, 0.35) + s(0.5, 1, 0.1), 1.5 + s(0.33, 2, 0.3), -1 + s(0.17, 1, 0.35)], 1)
    qk = R.from_rotvec(np.stack([s(0.4, 0, 1.0), s(0.27, 1, 1.2), s(0.36, 2, 0.9)], 1))
    D = np.r_[np.radians([0.15, 0.5, -0.1]), 0.009, -0.004, 0.006]
    mid = np.array([1, 1.5, -1])
    X = (R.from_rotvec([0.3, -0.8, 0.2]), np.array([0.03, 0.05, 0.08]))
    tau = 0.045
    q2 = Slerp(t, qk)(np.clip(t + tau, 0, t[-1]))
    p2 = np.stack([np.interp(t + tau, t, pk[:, j]) for j in range(3)], 1)
    rD = R.from_rotvec(D[:3])
    pc = rD.apply(p2 + q2.apply(X[1]) - mid) + mid + D[3:] + rng.normal(0, 0.0015, pk.shape)
    qc = rD * q2 * X[0] * R.from_rotvec(rng.normal(0, 0.004, pk.shape))
    slip = (t > 18) & (t < 20)
    pc[slip] += 0.03
    x, m, _ = solve({"CTRL": (2, t, pc, qc), "TRACK": (3, t, pk + rng.normal(0, 0.0005, pk.shape), qk)})
    z = np.array([1, 1.3, -1])
    tr = rD.apply(z - mid) + mid + D[3:] - z
    got = R.from_rotvec(x[:3]).apply(z - m) + m + x[3:6] - z
    print(
        "правда (%.1f %.1f %.1f) мм, поворот %.2f°; нашёл (%.1f %.1f %.1f), %.2f°"
        % (*(1e3 * tr), np.degrees(D[1]), *(1e3 * got), np.degrees(x[1]))
    )


if __name__ == "__main__":
    a = sys.argv[1:] or ["test"]
    if a[0] == "test":
        test()
    elif a[0] == "wait":
        solve(load(wait(float(a[1]) if len(a) > 1 else 540, a[2] if len(a) > 2 else time.strftime("%H%M%S"))))
    elif a[0] == "only":
        rec(float(a[1]), a[2])
    elif a[0] == "rec":
        f = rec(float(a[1]) if len(a) > 1 else 60, a[2] if len(a) > 2 else time.strftime("%H%M%S"))
        solve(load(f))
    else:
        solve(load(a[1]))
