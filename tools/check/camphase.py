# SPDX-License-Identifier: Unlicense
"""camphase.py [с=3] : (на шлеме, root) съехали ли кадры камер на один относительно меток: сенсоры ставят СЕРЕДИНУ выдержки на общий импульс, поэтому начало кадра = импульс + половина выдержки. Норма: разница начал кадров двух камер = половине разницы их выдержек (наклон 1). Съехали: метки чужие (короткого кадра светодиодов), от выдержки не зависят (наклон 0)"""

import mmap, struct, sys, time

f = open("/dev/shm/pico4-slam", "rb")
m = mmap.mmap(f.fileno(), 0, prot=mmap.PROT_READ)
S0, SS = 884928, 2457704
u = lambda: struct.unpack_from("<Q", m, 24)[0]
end = time.time() + (float(sys.argv[1]) if len(sys.argv) > 1 else 3)
w = u()
P = []
ex = []
while time.time() < end:
    x = u()
    while w < x:
        o = S0 + (w % 4) * SS
        s = struct.unpack_from("<4q", m, o + 8)
        l = struct.unpack_from("<4I", m, o + 40)
        w += 1
        ex.append(l)
        for k in (1, 2, 3):
            P.append(((l[k] - l[0]) * 19069 / 2e6, (s[k] - s[0]) / 1e6))
    time.sleep(0.005)
Q = [p for p in P if abs(p[0]) > 0.15]
xx = sum(a * a for a, b in Q)
k = sum(a * b for a, b in Q) / xx if xx else float("nan")
print(
    "наборов %d, пар с разной выдержкой %d, выдержки сейчас %s | наклон %.2f → %s"
    % (len(ex), len(Q), ex[-1] if ex else "-", k, "НОРМА" if k > 0.6 else "КАДРЫ СЪЕХАЛИ" if k < 0.4 else "неясно")
)
