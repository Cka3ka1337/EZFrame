#!/usr/bin/env python3
# SPDX-License-Identifier: Unlicense
"""patch.py <родной vrlink> <куда> : две независимые правки Steam Link на шлеме. Место каждой ищется по коду и должно найтись ровно одно, иначе она пропускается; ни одной → код 3.
1) меню: на VREvent_DashboardActivated (502) vrlink шлёт ПК EVTYPE_OPEN_DASHBOARD («сторонние» клиенты); ветка «другое событие» делается безусловной. ☰ слева работает как раньше.
2) звук: запас CAudioJitterBuffer 50 → SOUND_MS: опоздавшие на 34–77 мс пакеты давали дырки ~43 мс. Тот же запас уходит и микрофону."""

import os, struct, sys

SOUND_MS = 80
src, dst = sys.argv[1:3]
raw = bytearray(open(src, "rb").read())
done = []
W = lambda o: struct.unpack_from("<I", raw, o)[0]
put = lambda o, v: struct.pack_into("<I", raw, o, v)


def every(b):
    i = raw.find(b)
    while i >= 0:
        if i % 4 == 0:
            yield i
        i = raw.find(b, i + 1)


# 1: cmp w0, #502; b.ne; cmp wN, #3; …; b.eq …; mov w4, #2
hits = [
    i + 4
    for i in every(struct.pack("<I", 0x7107D81F))
    if W(i + 4) & 0xFF00001F == 0x54000001
    and W(i + 8) & 0xFFFFFC1F == 0x71000C1F
    and W(i + 16) & 0xFF00001F == 0x54000000
    and 0x52800044 in [W(i + 4 * k) for k in range(5, 8)]
]
if len(hits) == 1:
    d = W(hits[0]) >> 5 & 0x7FFFF
    d -= (1 << 19) if d >> 18 else 0
    put(hits[0], 0x14000000 | d & 0x3FFFFFF)
    done.append("меню")
else:
    # SteamVR 2.19: cmp w0, #502; b.eq T, а в T та же отправка (mov w4, #2; mov w3, #52; mov w1, #19; bl; b L): переход ведётся сразу в L
    imm = lambda v, sh, n: (lambda d: d - (1 << n) if d >> (n - 1) else d)(v >> sh & (1 << n) - 1)
    alt = []
    for i in every(struct.pack("<I", 0x7107D81F)):
        if W(i + 4) & 0xFF00001F != 0x54000000:
            continue
        t = i + 4 + 4 * imm(W(i + 4), 5, 19)
        w = [W(t + 4 * k) for k in range(20)]
        if any(x & 0xFFFFFC1F == 0x71000C1F for x in w[:5]) and all(
            x in w for x in (0x52800044, 0x52800683, 0x52800261)
        ):
            e = [k for k in range(1, 20) if w[k] >> 26 == 5 and w[k - 1] >> 26 == 0x25]
            if e:
                alt.append((i + 4, t + 4 * e[0] + 4 * imm(w[e[0]], 0, 26)))
    if not hits and len(alt) == 1:
        put(alt[0][0], 0x54000000 | ((alt[0][1] - alt[0][0]) // 4 & 0x7FFFF) << 5)
        done.append("меню")
    else:
        print("vrlink: меню, место не найдено:", len(hits), len(alt))
# 2: числа по умолчанию (цель 50, 25, 15, 20, 7, 500, 500, 2 мс) и порог включения 50 (mov w5/w8, #50) у обоих направлений
data = list(every(struct.pack("<8i", 50, 25, 15, 20, 7, 500, 500, 2)))
spots = []
for i in every(struct.pack("<I", 0x52800645)):  # mov w5, #50 … stur w5, [xN, #0x81]; дальше mov w8, #50
    if any(W(i + 4 * k) & 0xFFFFFC1F == 0xB8081005 for k in range(1, 16)):
        mic = [i + 4 * k for k in range(16, 64) if W(i + 4 * k) == 0x52800648]
        if len(mic) == 1:
            spots.append((i, mic[0]))
# ПК следом присылает свои числа (те же, но 50 мс) и заново настраивает запас: приём (mov w3, #47; mov w1, #38, за 6 команд до них cbnz «пришло») глушится
taken = [i - 24 for i in every(struct.pack("<2I", 0x528005E3, 0x528004C1)) if W(i - 24) & 0xFF00001F == 0x35000000]
if len(data) == 1 and len(spots) == 1 and len(taken) == 1:
    struct.pack_into("<i", raw, data[0], SOUND_MS)
    put(spots[0][0], 0x52800005 | SOUND_MS << 5)
    put(spots[0][1], 0x52800008 | SOUND_MS << 5)
    put(taken[0], 0xD503201F)
    done.append("звук %d мс" % SOUND_MS)
else:
    print("vrlink: звук, место не найдено:", len(data), len(spots), len(taken))
if not done:
    sys.exit(3)
with open(dst + ".new", "wb") as f:
    f.write(raw)
os.chmod(dst + ".new", 0o755)
os.replace(dst + ".new", dst)
print("vrlink исправлен:", ", ".join(done))
