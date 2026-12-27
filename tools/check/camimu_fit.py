# SPDX-License-Identifier: Unlicense
"""camimu_fit.py файл : (ПК, py -3.13) по выводу camimu: сдвиг времени картинки каждой камеры относительно её метки, мс (минус = картинка СТАРШЕ метки). Норма около 0; -16,7 = отстаёт на кадр, -33 = на набор"""

import sys, numpy as np

G = []
F = {k: [] for k in range(4)}
for l in open(sys.argv[1]):
    p = l.split()
    if p and p[0] == "G" and len(p) == 5:
        G.append([float(x) for x in p[1:]])
    elif p and p[0] == "F" and len(p) == 7:
        F[int(p[1])].append([float(x) for x in p[2:]])
G = np.array(G)
o = G[0, 0]
t = (G[:, 0] - o) / 1e9
w = G[:, 1:]
I = np.vstack([np.zeros(3), np.cumsum((w[1:] + w[:-1]) / 2 * np.diff(t)[:, None], 0)])
at = lambda x: np.stack([np.interp(x, t, I[:, i]) for i in range(3)], 1)
sp = np.degrees(np.linalg.norm(w, axis=1))
print("скорость головы: медиана %.0f, 95%% %.0f°/с, %d с" % (np.median(sp), np.percentile(sp, 95), t[-1] - t[0]))
D = np.arange(-60, 61, 1.0)
for k in range(4):
    A = np.array(F[k])
    if len(A) < 40:
        print("камера %d: мало пар (%d)" % (k, len(A)))
        continue
    t1 = (A[:, 0] - o) / 1e9
    t0 = (A[:, 1] - o) / 1e9
    Y = A[:, 2:4]
    ok = (t0 > 0.1) & (t1 < t[-1] - 0.1)
    t1, t0, Y = t1[ok], t0[ok], Y[ok]
    r = []

    def fit(d, W=None):
        X = at(t1 + d / 1e3) - at(t0 + d / 1e3)
        q = np.ones(len(X), bool)
        for _ in range(4):
            M = np.linalg.lstsq(X[q], Y[q], rcond=None)[0]
            e = np.linalg.norm(Y - X @ M, axis=1)
            q = e < max(3 * np.median(e), 1.5)
        return np.sqrt((np.minimum(e, np.percentile(e, 85)) ** 2).mean()), M

    r = np.array([fit(d)[0] for d in D])
    i = int(r.argmin())
    a = 0
    if 0 < i < len(D) - 1:
        a = 0.5 * (r[i - 1] - r[i + 1]) / (r[i - 1] - 2 * r[i] + r[i + 1])
    print(
        "камера %d: картинка %+.1f мс от метки | пар %d, остаток %.2f пикс. (при 0 мс %.2f, при -16,7 %.2f), размах сдвигов %.1f пикс."
        % (k, D[i] + a, len(Y), r[i], fit(0)[0], fit(-16.7)[0], np.percentile(np.linalg.norm(Y, axis=1), 95))
    )
