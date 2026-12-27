# SPDX-License-Identifier: Unlicense
"""apply.py D.npy [--dry] | назад : (ПК) поправку от joint.py внести в калибровку драйвера (PicoAlign/align.txt). Драйвер подхватывает файл сам за 2 с. Прежний файл → align.prev.txt"""

import os, sys, time, shutil, numpy as np
from scipy.spatial.transform import Rotation as R

P = os.environ["LOCALAPPDATA"] + "/PicoAlign/"
F = P + "align.txt"
PV = np.array([1.0, 1.4, -1.1])
if sys.argv[1] in ("назад", "back"):
    shutil.copyfile(P + "align.prev.txt", F)
    os.utime(F)
    sys.exit("вернул прежнюю")
D = np.load(sys.argv[1])
rD = R.from_rotvec(D[:3])
L = open(F, encoding="utf-8").read().split("\n")
i = next(k for k, l in enumerate(L) if "LHB-" in l)
w = L[i].split()
q = [float(x) for x in w[1:5]]
T = R.from_quat([q[1], q[2], q[3], q[0]])
t = np.array([float(x) for x in w[5:8]])
s = float(w[8])
n = (rD * T).as_quat()
t2 = rD.apply(t - PV) + PV + D[3:6]
w[1:5] = ["%.10f" % x for x in (n[3], n[0], n[1], n[2])]
w[5:8] = ["%.6f" % x for x in t2]
w[18] = time.strftime("%Y-%m-%d_%H:%M")
for y in (2.15, 1.7, 0.76):
    p = np.array([1.0, y, -1.1])
    a = T.inv().apply((p - t) / s)
    print("высота %.2f: трекеры сдвинутся на (%+.1f %+.1f %+.1f) мм" % (y, *(1e3 * ((rD * T).apply(a) * s + t2 - p))))
if "--dry" in sys.argv:
    sys.exit("проба, файл не тронут")
shutil.copyfile(F, P + "align.prev.txt")
L[i] = " ".join(w)
open(F + ".new", "w", encoding="utf-8", newline="\n").write("\n".join(L))
os.replace(F + ".new", F)
print("записано")
