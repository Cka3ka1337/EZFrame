#!/usr/bin/env python3
# SPDX-License-Identifier: Unlicense
"""pico-ui-calm: в меню Steam фоновая картинка выбранной игры не «дышит» (увеличение на 10 % за 25 с и обратно).
Поверх неё лежат размытые панели, и весь этот пирог перерисовывался каждый кадр: 90 % ядра и 32 % видеочипа по 50 с
после каждого выбора игры (замер 26.12.2026), без этого 7 % и 1 %. Гасит только такое: конечное, шаг от 20 с, один
transform. Блики, размытие, крутилки, переходы не трогает.
Второе: после полного старта шлема движок иногда «залипает»: 72 раза в секунду прокручивает невидимую анимированную
картинку и ничего не рисует (15 % ядра, трасса src/try/ceftrace.py). Лечится мгновенным отключением содержимого страницы:
делается, только если холостой ход держится полминуты, анимаций нет и меню минуту не трогали; не больше двух раз на страницу. Связь: отладочный порт Steam (только 127.0.0.1:8080).
Выключить: systemctl --user disable --now pico-ui-calm"""

import base64, glob, json, os, socket, struct, sys, time, urllib.request

JS = """(()=>{if(window.__picoCalm)return 'есть';const ok=new Set(['offset','easing','composite','computedOffset','transform','transformOrigin']);
const calm=()=>{for(const a of document.getAnimations({subtree:true})){try{if(a.playState!=='running')continue;const t=a.effect.getComputedTiming();
if(!(t.duration>=20000)||t.iterations===Infinity)continue;if(!a.effect.getKeyframes().every(k=>Object.keys(k).every(x=>ok.has(x))))continue;a.cancel();window.__picoCalm.n++}catch(e){}}};
const IN=['pointermove','pointerdown','keydown','wheel','vgp_onbuttondown'],touch=()=>{if(window.__picoCalm)window.__picoCalm.input=performance.now()};
window.__picoCalm={n:0,cures:0,input:-1e9,off(){document.removeEventListener('animationstart',calm,true);IN.forEach(e=>document.removeEventListener(e,touch,true));delete window.__picoCalm}};
document.addEventListener('animationstart',calm,true);IN.forEach(e=>document.addEventListener(e,touch,{capture:true,passive:true}));calm();return 'поставлено'})()"""
CURE = """(async()=>{const c=window.__picoCalm,r=document.body.firstElementChild;if(!c||!r||c.cures>=2)return '';if(performance.now()-c.input<60000||document.getAnimations({subtree:true}).some(a=>a.playState==='running'))return 'позже';
c.cures++;const a=document.activeElement,s=[...document.querySelectorAll('*')].filter(e=>e.scrollTop||e.scrollLeft).map(e=>[e,e.scrollLeft,e.scrollTop]),d=r.style.display;r.style.display='none';
await new Promise(f=>{let n=0;const k=()=>++n<4?requestAnimationFrame(k):f();requestAnimationFrame(k);setTimeout(f,500)});r.style.display=d;for(const[e,left,top]of s)e.scrollTo({left,top,behavior:'instant'});for(let i=0;i<6&&a&&a!==document.body&&a.isConnected&&document.activeElement!==a;i++){await new Promise(f=>setTimeout(f,60));a.focus({preventScroll:true})}return 'холостой ход: страница переподключена'})()"""


class Page:
    def __init__(self, target):
        host, path = target["webSocketDebuggerUrl"].split("/", 3)[2:]
        name, _, port = host.partition(":")
        self.s = socket.create_connection((name, int(port or 80)), 5)
        self.s.settimeout(8)
        self.n = 0
        self.s.sendall(
            f"GET /{path} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}\r\nSec-WebSocket-Version: 13\r\n\r\n".encode()
        )
        self.f = self.s.makefile("rb")
        if b" 101 " not in self.f.readline():
            raise OSError("нет websocket")
        while self.f.readline().strip():
            pass

    def run(self, js):
        self.n += 1
        b = json.dumps(
            {
                "id": self.n,
                "method": "Runtime.evaluate",
                "params": {"expression": js, "returnByValue": True, "awaitPromise": True},
            }
        ).encode()
        m = os.urandom(4)
        self.s.sendall(
            b"\x81"
            + (bytes([0x80 | len(b)]) if len(b) < 126 else b"\xfe" + struct.pack(">H", len(b)))
            + m
            + bytes(c ^ m[i % 4] for i, c in enumerate(b))
        )
        while True:
            h = self.f.read(2)
            if len(h) < 2 or h[0] & 15 == 8:
                raise OSError("страница закрылась")
            n = h[1] & 127
            n = (
                struct.unpack(">H", self.f.read(2))[0]
                if n == 126
                else struct.unpack(">Q", self.f.read(8))[0]
                if n == 127
                else n
            )
            d = self.f.read(n)
            if h[0] & 15 == 1 and (r := json.loads(d)).get("id") == self.n:
                return r.get("result", {}).get("result", {}).get("value")

    def close(self):
        try:
            self.f.close()
            self.s.close()
        except OSError:
            pass


def text(p):
    try:
        return open(p, errors="replace").read()
    except OSError:
        return ""


class Idle:
    """сколько раз в секунду просыпается поток Compositor интерфейса Steam: спящий ~0, рисующий или залипший 170+"""

    def __init__(self):
        self.t = []
        self.last = None

    def rate(self):
        if not self.t or not os.path.exists(self.t[0]):
            self.t = [
                t
                for d in glob.glob("/proc/[0-9]*")
                if text(d + "/comm").strip() == "steamwebhelper"
                for t in glob.glob(d + "/task/*")
                if text(t + "/comm").strip() == "Compositor"
            ]
            self.last = None
        n = sum(
            int(l.split()[1]) for t in self.t for l in text(t + "/status").splitlines() if l.startswith("voluntary")
        )
        now = time.monotonic()
        old, self.last = self.last, (n, now)
        return (n - old[0]) / (now - old[1]) if old and n >= old[0] else 0


def main():
    pages = {}
    idle = Idle()
    busy = 0
    while True:
        try:
            seen = {
                t["id"]: t
                for t in json.load(urllib.request.urlopen("http://127.0.0.1:8080/json", timeout=4))
                if t.get("type") == "page" and "gamepadui.main" in t.get("url", "") and "webSocketDebuggerUrl" in t
            }
        except (OSError, ValueError):
            seen = {}  # Steam ещё не поднялся или перезапускается
        for i in [i for i in pages if i not in seen]:
            pages.pop(i).close()
        for i, t in seen.items():
            try:
                p = pages.get(i) or Page(t)
                pages[i] = p
                if (r := p.run(JS)) != "есть":
                    print("pico-ui-calm:", r, flush=True)
            except (OSError, ValueError, struct.error) as e:
                print("pico-ui-calm:", e, file=sys.stderr, flush=True)
                if i in pages:
                    pages.pop(i).close()
        busy = busy + 1 if idle.rate() > 100 else 0
        if busy >= 2:
            for i in list(pages):
                try:
                    if (r := pages[i].run(CURE)) and r != "позже":
                        print("pico-ui-calm:", r, flush=True)
                        busy = 0
                except (OSError, ValueError, struct.error):
                    pages.pop(i).close()
        time.sleep(15 if pages else 5)


if __name__ == "__main__":
    main()
