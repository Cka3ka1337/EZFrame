# SPDX-License-Identifier: Unlicense
"""waitwho.py [с=3] [повторов=2] [поток=UnityMain] [процесс=.vrchat.android] [кратко] : (на шлеме, root) сколько мс в секунду главный поток игры готов работать, но ждёт ядро, и КТО в это время занимает его ядро. Только события планировщика"""

import collections, os, re, subprocess, sys, time

D = float(sys.argv[1]) if len(sys.argv) > 1 else 3
N = int(sys.argv[2]) if len(sys.argv) > 2 else 2
NAME = sys.argv[3] if len(sys.argv) > 3 else "UnityMain"
rd = lambda f: open(f, errors="replace").read()
PN = sys.argv[4] if len(sys.argv) > 4 else ".vrchat.android"
SH = len(sys.argv) > 5
mx = 0
g = subprocess.run(["pgrep", "-x", PN], capture_output=True, text=True).stdout.split()
ts = [
    (int(rd("/proc/%s/task/%s/schedstat" % (p, t)).split()[0]), t)
    for p in g
    for t in os.listdir("/proc/%s/task" % p)
    if rd("/proc/%s/task/%s/comm" % (p, t)).strip() == NAME
]
T = max(ts)[1]
I = "/sys/kernel/tracing/instances/waitwho"
os.makedirs(I, exist_ok=True)
w = lambda f, v: open(I + "/" + f, "w").write(v)
w("tracing_on", "0")
w("buffer_size_kb", "6144")
w("trace_clock", "mono")
SW = re.compile(
    r"^\s*.*?-\d+\s+\[(\d+)\] \S+\s+([\d.]+): sched_switch: prev_comm=(.*?) prev_pid=(\d+) prev_prio=(\d+) prev_state=(\S+) ==> next_comm=(.*?) next_pid=(\d+) next_prio=(\d+)"
)
WK = re.compile(r"\s([\d.]+): sched_waking: comm=.*? pid=(\d+) ")
for r in range(N):
    w("trace", "")
    w("events/sched/sched_switch/enable", "1")
    w("events/sched/sched_waking/enable", "1")
    w("tracing_on", "1")
    time.sleep(D)
    w("tracing_on", "0")
    w("events/sched/sched_switch/enable", "0")
    w("events/sched/sched_waking/enable", "0")
    cur = {}
    seg = collections.defaultdict(list)
    wait = None
    mx = 0
    W = collections.Counter()
    C = collections.Counter()
    cpu = collections.Counter()
    run = 0
    on = None
    tot = 0
    first = last = None
    pr = {}
    n = 0
    preempt = 0
    for l in open(I + "/trace"):
        if "sched_switch" in l:
            m = SW.match(l)
            if not m:
                continue
            c, t, pn, pp, pq, ps, nn, np, nq = (
                int(m[1]),
                float(m[2]),
                m[3],
                m[4],
                int(m[5]),
                m[6],
                m[7],
                m[8],
                int(m[9]),
            )
            first = first or t
            last = t
            pr[nn] = nq
            if c in cur:
                seg[c].append((cur[c][0], t, cur[c][1]))
            if len(seg[c]) > 400:
                del seg[c][:200]
            cur[c] = (t, nn)
            if pp == T:
                if on:
                    run += t - on
                    cpu[c] += t - on
                on = None
                if ps[0] == "R":
                    wait = t
                    preempt += 1
            if np == T:
                on = t
                if wait is not None:
                    tot += t - wait
                    n += 1
                    mx = max(mx, t - wait)
                    for a, b, x in seg[c]:
                        v = min(b, t) - max(a, wait)
                        if v > 0 and x != pn + "\0":
                            W[x] += v
                            C[x] += 1
                    wait = None
        elif "pid=%s " % T in l:
            m = WK.search(l)
            if m and m[2] == T and on is None and wait is None:
                wait = float(m[1])
    d = last - first
    print(
        "%.0f с: %s работал %.0f мс/с, ждал ядро %.1f мс/с, самое долгое %.2f мс (%d раз/с, вытеснен %d раз/с) | ядра: %s"
        % (
            d,
            NAME,
            run / d * 1000,
            tot / d * 1000,
            mx * 1000,
            n / d,
            preempt / d,
            " ".join("%d:%.0f%%" % (c, v / run * 100) for c, v in sorted(cpu.items())),
        )
    )
    SH or print(
        "   занимали его ядро, мс/с:",
        ", ".join(
            "%s%s %.1f (%d)" % (x, " [RT]" if pr.get(x, 120) < 100 else "", v / d * 1000, C[x] / d)
            for x, v in W.most_common(12)
            if v / d > 0.0002
        ),
    )
os.rmdir(I)
