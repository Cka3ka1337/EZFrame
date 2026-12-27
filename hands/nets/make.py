#!/usr/bin/env python3
# SPDX-License-Identifier: Unlicense
"""make.py (--quest-dir ПАПКА | --quest-ota ФАЙЛ.zip | --quest-url ССЫЛКА) : сети рук в hands/work/nets.

Берёт их из полной прошивки Quest 2 (hollywood, сборка 52371960014500150), которую даёте вы. Читает прошивку
PicoHandEnhance, она же сверяет семь нужных файлов по sha256. Сначала запустите get.py. Нужны пакеты Python: numpy,
flatbuffers, ai-edge-litert. Сети принадлежат Meta: не публикуйте то, что получилось.
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

WORK = Path(__file__).resolve().parents[1] / "work"
sys.path.insert(0, str(WORK / "PicoHandEnhance" / "scripts"))

import prepare_assets as quest  # noqa: E402
from to_tflite import convert, read  # noqa: E402


def firmware(args: argparse.Namespace) -> dict[str, bytes]:
    """Семь файлов из прошивки Quest 2."""
    if args.quest_dir:
        files = quest.load_quest_files_from_dir(args.quest_dir)
    elif args.quest_ota:
        source, handle = quest.open_local_range_source(args.quest_ota)
        with handle:
            files = quest.load_quest_files_from_ota_source(source)
    else:
        files = quest.load_quest_files_from_ota_source(quest.open_http_range_source(args.quest_url))
    for name, digest in quest.EXPECTED_QUEST_FILES.items():
        if hashlib.sha256(files[name]).hexdigest() != digest:
            sys.exit(f"{name}: другая сумма sha256. Нужна прошивка Quest 2 сборки 52371960014500150")
    return files


def numbers(graph: dict) -> dict[str, int]:
    """Номера операций. Настоящие знает библиотека PICO, но они нужны только нейроблоку, а нам годятся любые."""
    parts = [part["hta_subgraph"] for part in graph["node"] if "hta_subgraph" in part]
    return {op: i for i, op in enumerate(sorted({node["op"] for part in parts for node in part["node"]}))}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--quest-dir", type=Path, help="папка odm или runtime с вашего Quest 2")
    source.add_argument("--quest-ota", type=Path, help="полная прошивка Quest 2, файл .zip")
    source.add_argument("--quest-url", help="прямая ссылка на такую прошивку: скачается только нужное, около 11 МБ")
    files = firmware(parser.parse_args())

    encoder, fusion = quest._extract_ptl_graphs(files["dpe/DPEV30MG.ptl"])
    detector = (json.loads(files["detection/DETV62.json"]), files["detection/DETV62.bin"])
    target = WORK / "nets"
    target.mkdir(parents=True, exist_ok=True)
    for name, (graph, weights) in {
        "detv62_hta": detector,
        "dpe30_image_encoder": encoder,
        "dpe30_fusion": fusion,
    }.items():
        ops = numbers(graph)
        packed = quest.build_qhta_bytes(name, graph, weights, ops)
        (target / f"{name}.qhta").write_bytes(packed)  # движок берёт отсюда размеры входов и выходов
        convert(read(packed), {number: op for op, number in ops.items()}, target / f"{name}.tflite")
        print("готова", name)
    (target / "quest_dpe30_cpu.qbin").write_bytes(quest.build_qbin_bytes(files))
    print("сети лежат в", target)


if __name__ == "__main__":
    main()
