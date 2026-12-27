#!/usr/bin/env python3
# SPDX-License-Identifier: Unlicense
"""get.py : скачать то, из чего собирается трекинг рук, в hands/work.

PicoHandEnhance (MIT) той версии, под которую написана наша заплатка, TensorFlow Lite (Apache-2.0) и среда QNN от
Qualcomm (её лицензия лежит внутри архива). Архивы берутся с Maven Central и сверяются по sha256.
"""

import hashlib
import subprocess
import sys
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
WORK = HERE / "work"
ENGINE = "https://github.com/WolalaQAQ/PicoHandEnhance"
ENGINE_COMMIT = "8fc796b3359c04f1f24afecd6e6594ee70f52648"
MAVEN = "https://repo1.maven.org/maven2/"
LIBS = "jni/arm64-v8a/"
# В архиве TensorFlow Lite не хватает двух его же заголовков, они берутся из исходников той же версии.
HEADERS = "https://raw.githubusercontent.com/tensorflow/tensorflow/v2.16.1/tensorflow/lite/core/"
MISSING = {
    "async/c/types.h": "09caaccd1a1ebb824d9748fc36a5e0c3d45f9c99f3f0f80ce2cca87218687d14",
    "c/registration_external.h": "83f6821a146f524725541181bae11936e37513e5fb6c6b8750188095291b449b",
}
ARCHIVES = (
    (
        "org/tensorflow/tensorflow-lite/2.16.1/tensorflow-lite-2.16.1.aar",
        "34b065817e294e7dd3569504e8b9454938ceae453b6a459da54d5f6e45d3c94e",
        "tflite",
        (LIBS + "libtensorflowlite_jni.so", "headers/"),
    ),
    (
        "com/qualcomm/qti/qnn-litert-delegate/2.53.0/qnn-litert-delegate-2.53.0.aar",
        "5e44894caa6d694893dc8c5019b71379dce064e7b6705a47f8d9c40ada581b85",
        "qnn",
        (LIBS + "libQnnTFLiteDelegate.so",),
    ),
    (
        "com/qualcomm/qti/qnn-runtime/2.53.0/qnn-runtime-2.53.0.aar",
        "19145be81c2a0d9d067a8b9570dbda29686946757f482337cff25fd8126bccb7",
        "qnn",
        tuple(LIBS + f"libQnn{n}.so" for n in ("Dsp", "DspV66Skel", "DspV66Stub", "System")),
    ),
)


def fetch(url: str, digest: str, target: Path) -> Path:
    """Скачать файл, если его ещё нет, и сверить."""
    if not target.is_file() or hashlib.sha256(target.read_bytes()).hexdigest() != digest:
        print("качаю", target.name, flush=True)
        with urllib.request.urlopen(url, timeout=60) as reply:
            data = reply.read()
        if hashlib.sha256(data).hexdigest() != digest:
            sys.exit(f"{target.name}: не та сумма sha256, файл не взят")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    return target


def unpack(archive: Path, folder: str, wanted: tuple[str, ...]) -> None:
    """Достать нужное: библиотеки кладутся без папок, заголовки со своими."""
    with zipfile.ZipFile(archive) as z:
        for name in z.namelist():
            if name.endswith("/") or not name.startswith(wanted):
                continue
            target = WORK / folder / (name if name.startswith("headers/") else name.rsplit("/", 1)[1])
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(z.read(name))


def engine() -> None:
    """Исходники PicoHandEnhance нужной версии с нашей заплаткой."""
    folder = WORK / "PicoHandEnhance"

    def git(*args: str) -> None:
        subprocess.run(["git", "-C", str(folder), *args], check=True)

    if not (folder / ".git").is_dir():
        folder.mkdir(parents=True, exist_ok=True)
        git("init", "-q")
        git("config", "core.autocrlf", "false")
        git("remote", "add", "origin", ENGINE)
    git("fetch", "-q", "--depth", "1", "origin", ENGINE_COMMIT)
    git("checkout", "-q", "--force", ENGINE_COMMIT)
    git("apply", str(HERE / "engine" / "quest_engine-steamos.patch"))


def main() -> None:
    WORK.mkdir(exist_ok=True)
    engine()
    for path, digest, folder, wanted in ARCHIVES:
        unpack(fetch(MAVEN + path, digest, WORK / path.rsplit("/", 1)[1]), folder, wanted)
    for name, digest in MISSING.items():
        fetch(HEADERS + name, digest, WORK / "tflite" / "headers" / "tensorflow" / "lite" / "core" / name)
    print("готово:", WORK)


if __name__ == "__main__":
    main()
