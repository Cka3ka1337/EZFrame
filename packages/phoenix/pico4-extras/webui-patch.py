#!/usr/bin/env python3
# SPDX-License-Identifier: Unlicense
"""patch.py <папка dashboard> <куда> : шаг «Мебель» в окне настройки зоны SteamVR. Файлы Valve не меняются: исправленные копии кладутся в <куда>,
их подставляет dualboot-webui.service. Каждое место должно найтись ровно один раз, иначе (новая SteamVR) ничего не делаем: код 3, меню остаётся родным."""

import hashlib, os, re, sys

src, dst = sys.argv[1:3]
SET = lambda k, v: 'VRHTML.VRSettings.Set("pico4_sofa","%s",%s)' % (k, v)
STEP = 9
CHUNK = [
    (
        "VRHTML.VRChaperoneSetup.CommitPlayspaceFull(),this.setRoomSetupStep(0);break;",
        "VRHTML.VRChaperoneSetup.CommitPlayspaceFull(),this.setRoomSetupStep(0),%s,this.m_eRoomSetupStep=%d;break;case %d:%s,this.m_eRoomSetupStep=0;break;"
        % (SET("marking", "!0"), STEP, STEP, SET("marking", "!1")),
    ),
    (
        "CancelRoomSetupStep(){",
        "CancelRoomSetupStep(){if(%d==this.m_eRoomSetupStep)return %s,void(this.m_eRoomSetupStep=0);"
        % (STEP, SET("marking", "!1")),
    ),
    # A/X = «Принять», B/Y = «Назад» у родных шагов; на шаге «Мебель» они наши (цвет, перенос), окно их не слушает
    ("HandleRoomSetupButton(e){", "HandleRoomSetupButton(e){if(%d==this.m_eRoomSetupStep)return!0;" % STEP),
]
html = open(os.path.join(src, "systemui.html"), encoding="utf-8").read()
files = {}
for name in re.findall(
    r"([\w~]+\.js)\?contenthash=", html
):  # только скрипты этой страницы: тот же код лежит и в чужих кусках
    try:
        files[name] = open(os.path.join(src, name), encoding="utf-8").read()
    except OSError:
        pass  # общие библиотеки лежат в другой папке
I = r"([\w$]+)"
m = [
    x
    for s in files.values()
    for x in re.finditer(
        I
        + r"\.createElement\("
        + I
        + r"\.\$,\{className:\(0,"
        + I
        + r"\.FH\)\("
        + I
        + r"\.ButtonControl,\4\.Colorful\),onClick:"
        + I
        + r"\.H\.AcceptRoomSetupStep\},\w+\?\(0,"
        + I
        + r'\.we\)\("#RoomSetup_Accept"\)',
        s,
    )
]
if len(m) != 1:
    sys.exit(print("webui: другая SteamVR, кнопка «Принять» не найдена:", len(m)) or 3)
N = dict(zip("ruCLcy", m[0].groups()))  # r React, u кнопка, C склейка классов, L стили окна, c состояние, y перевод
own = lambda t: re.sub(r'(?<![\w$."#])([ruCLcy])(?=\.(?:createElement|\$|FH|H|we|[A-Z]))', lambda k: N[k[1]], t)
T = lambda ru, en: (
    '(/[а-яё]/i.test((0,y.we)("#RoomSetup_Accept"))?"%s":"%s")' % (ru, en)
)  # язык по родной кнопке окна: navigator.language всегда en-US
B = lambda cls, click, text: "r.createElement(u.$,{className:%s,onClick:%s},%s)" % (cls, click, text)
WINDOW = (
    '%d==c.H.roomSetupStep&&r.createElement("div",{className:L.RoomSetupContainer},r.createElement("div",{className:L.Title},%s),r.createElement("div",{className:L.Body},%s),r.createElement("div",{className:L.ButtonRow},%s,%s,%s,%s)),'
    % (
        STEP,
        T("Мебель", "Furniture"),
        T(
            "Курок: закрасьте лучом место дивана, стола, кровати или обведите его, внутри зальётся само. Боковая кнопка: стереть. A: сменить цвет предмета под лучом, с удержанием: передвинуть всё.",
            "Trigger: paint over the sofa, table or bed, or trace around it and the inside fills in. Grip: erase. A: change the color of the piece you point at, hold it to move everything.",
        ),
        B("L.ButtonControl", "c.H.CancelRoomSetupStep", T("Пропустить", "Skip")),
        B("L.ButtonControl", "()=>{%s}" % SET("fill", "!0"), T("Заливка", "Fill")),
        B("L.ButtonControl", "()=>{%s}" % SET("clear", "!0"), T("Очистить", "Clear")),
        B("(0,C.FH)(L.ButtonControl,L.Colorful)", "c.H.AcceptRoomSetupStep", T("Готово", "Done")),
    )
)
WINDOW = own(WINDOW)
k = [
    x[0]
    for s in files.values()
    for x in re.finditer(
        r"7=="
        + re.escape(N["c"])
        + r"\.H\.roomSetupStep&&"
        + re.escape(N["r"])
        + r"\.createElement\([\w$]+,\{bIsFinalStep:!0,",
        s,
    )
]
if len(k) != 1:
    sys.exit(print("webui: другая SteamVR, окно зоны не найдено:", len(k)) or 3)
out = {}
for a, b in CHUNK + [(k[0], WINDOW + k[0])]:
    where = [n for n, s in files.items() if a in s]
    if len(where) != 1 or files[where[0]].count(a) != 1:
        sys.exit(print("webui: другая SteamVR, место не найдено:", a[:50], where) or 3)
    files[where[0]] = out[where[0]] = files[where[0]].replace(a, b)
# Полоса вкладок каждый кадр спрашивала свою прокрутку, и при закрытом меню: две страницы будили браузер 90 раз/с (26.12.2026). Стоит = смотрим
# раз в 150 мс, прокрутили = каждый кадр. Своё отдельное условие: не нашлось = остаётся как у Valve, «Мебель» работает
IDLE = [
    (
        "componentWillUnmount(){window.cancelAnimationFrame(this.m_animationFrameRequestHandle)}requestAnimationFrame(){this.m_animationFrameRequestHandle=window.requestAnimationFrame(this.onAnimationFrame)}onAnimationFrame(){if(this.m_refScrollPanel.current){",
        "componentWillUnmount(){window.cancelAnimationFrame(this.m_animationFrameRequestHandle),window.clearTimeout(this.m_picoWait),this.m_picoGone=!0}requestAnimationFrame(){this.m_animationFrameRequestHandle=window.requestAnimationFrame(this.onAnimationFrame)}onAnimationFrame(){if(this.m_refScrollPanel.current){",
    ),
    (
        "this.m_bScrolling&&(this.m_nLastScrollLeft=t)}this.requestAnimationFrame()}onScroll(e){",
        "this.m_bScrolling&&(this.m_nLastScrollLeft=t)}this.m_picoGone||(this.m_bScrolling?this.requestAnimationFrame():this.m_picoWait=window.setTimeout((()=>this.requestAnimationFrame()),150))}"
        "onScroll(e){this.m_picoGone||this.m_bScrolling||(window.cancelAnimationFrame(this.m_animationFrameRequestHandle),window.clearTimeout(this.m_picoWait),this.m_bScrolling=!0,this.requestAnimationFrame());",
    ),
]
at = [[n for n, s in files.items() if s.count(a) == 1] for a, _ in IDLE]
if at[0] and len(at[0]) == 1 and at[0] == at[1]:
    n = at[0][0]
    s = files[n]
    for a, b in IDLE:
        s = s.replace(a, b)
    files[n] = out[n] = s
    print("webui: полоса вкладок спит, пока её не трогают")
else:
    print("webui: другая SteamVR, полоса вкладок как была", at)
pages = {"systemui.html": html}  # прочие страницы, что берут те же файлы
for f in os.listdir(src):
    if f.endswith(".html") and f != "systemui.html":
        s = open(os.path.join(src, f), encoding="utf-8").read()
        if any(n + "?contenthash=" in s for n in out):
            pages[f] = s
for name in list(out):  # новый адрес, иначе браузер SteamVR возьмёт прежний файл из своего кеша
    a = name + "?contenthash="
    if html.count(a) != 1:
        sys.exit(print("webui: systemui.html другой", name) or 3)
    for f in pages:
        pages[f] = pages[f].replace(
            a, name + "?sofa=" + hashlib.sha256(out[name].encode()).hexdigest()[:10] + "&contenthash="
        )
out.update(pages)
os.makedirs(dst, exist_ok=True)
for name, s in out.items():
    open(os.path.join(dst, name), "w", encoding="utf-8").write(s)
print("webui: готово", len(out), "файлов:", " ".join(sorted(out)))
