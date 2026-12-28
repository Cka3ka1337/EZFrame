# SPDX-License-Identifier: Unlicense
"""darkmodel.py : тёмные контроллеры PICO 4 в SteamVR, как в меню шлема. Нужны numpy и Pillow.

Берёт модель, которую SteamVR ставит вместе со Steam Link, и перекрашивает её копию в папке драйвера. Файлы самой SteamVR
не меняются. Потом включите ключ dark в настройках драйвера.
"""

import json
import os
import shutil
import sys
from pathlib import Path

import numpy as np
from PIL import Image

# Папка драйвера: своя или та, куда его положил установщик (первый параметр).
DRIVER = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent / "picohands"

# Буквы и значки на кнопках остаются светлыми: место и радиус на картинке 1024 на 1024, с какой яркости и по какую.
SIGNS = ((630, 152, 40, 135, 170), (721, 362, 40, 135, 170), (933, 207, 32, 171, 184))
RING = (937, 317, 33)  # цветное кольцо кнопки сохраняет свой цвет


def steamvr() -> Path:
    """Папка SteamVR: её помнит сама OpenVR."""
    paths = Path(os.environ["LOCALAPPDATA"]) / "openvr" / "openvrpaths.vrpath"
    return Path(json.loads(paths.read_text(encoding="utf-8"))["runtime"][0])


def repaint(image: np.ndarray) -> np.ndarray:
    light = image.mean(2)
    dark = np.repeat((9 + light * 0.205)[..., None], 3, 2)
    size = image.shape[0] / 1024
    y, x = np.mgrid[: image.shape[0], : image.shape[1]]

    def disc(cx: float, cy: float, r: float) -> np.ndarray:
        return (x - cx * size) ** 2 + (y - cy * size) ** 2 <= (r * size) ** 2

    for cx, cy, r, low, high in SIGNS:
        part = np.clip((light - low) / (high - low), 0, 1)[..., None]
        inside = disc(cx, cy, r)
        dark[inside] = (dark * (1 - part) + 205 * part)[inside]
    colour = np.clip((image.max(2) - image.min(2)) / 60, 0, 1)[..., None]
    inside = disc(*RING)
    dark[inside] = (dark * (1 - colour) + image * colour)[inside]
    return dark.clip(0, 255).round().astype(np.uint8)


def main() -> None:
    models = steamvr() / "drivers" / "vrlink" / "resources" / "rendermodels"
    for hand in ("left", "right"):
        old, new = f"pico_4_controller_{hand}", f"pico4_dark_{hand}"
        target = DRIVER / "resources" / "rendermodels" / new
        shutil.rmtree(target, ignore_errors=True)
        shutil.copytree(models / old, target)
        for kind in ("json", "obj"):
            (target / f"{old}.{kind}").rename(target / f"{new}.{kind}")
        picture = target / f"{old}_color.png"
        Image.fromarray(repaint(np.asarray(Image.open(picture).convert("RGB")).astype(float))).save(picture)
        print("готова модель", new)


if __name__ == "__main__":
    main()
