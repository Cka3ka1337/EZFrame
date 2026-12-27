# SPDX-License-Identifier: Unlicense
"""install.py [off] : подключить собранный драйвер к SteamVR на этом ПК, off убрать. SteamVR перед этим закройте."""

import json
import os
import subprocess
import sys
from pathlib import Path

DRIVER = Path(__file__).resolve().parent / "picohands"


def steamvr() -> Path:
    """Папка SteamVR: её помнит сама OpenVR."""
    paths = Path(os.environ["LOCALAPPDATA"]) / "openvr" / "openvrpaths.vrpath"
    return Path(json.loads(paths.read_text(encoding="utf-8"))["runtime"][0])


def main() -> None:
    remove = sys.argv[1:] == ["off"]
    if not remove and not (DRIVER / "bin" / "win64" / "driver_picohands.dll").is_file():
        sys.exit("Драйвер ещё не собран: сначала build.sh")
    if "vrserver.exe" in subprocess.run(["tasklist"], capture_output=True, text=True, errors="replace").stdout:
        sys.exit("SteamVR запущена. Закройте её и повторите")
    tool = steamvr() / "bin" / "win64" / "vrpathreg.exe"
    subprocess.run([tool, "removedriver" if remove else "adddriver", DRIVER], check=True)
    print("драйвер", "убран" if remove else "подключён:", "" if remove else DRIVER)


if __name__ == "__main__":
    main()
