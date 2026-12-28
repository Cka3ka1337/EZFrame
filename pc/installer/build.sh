#!/bin/bash
# SPDX-License-Identifier: Unlicense
# build.sh : собрать оба драйвера и установщик pc/out/EZFrame-PC-*.exe. Нужны Git Bash, clang++, OPENVR (см. pc/README.md)
# и Inno Setup 6, путь к ISCC.exe в ISCC
set -euo pipefail
cd "$(dirname "$0")/.."
bash build.sh
bash mask/build.sh
"${ISCC:?укажите путь к ISCC.exe из Inno Setup}" installer/ezframe.iss | tail -3
