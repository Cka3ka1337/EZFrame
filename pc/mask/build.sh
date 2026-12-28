#!/bin/bash
# SPDX-License-Identifier: Unlicense
# build.sh : собрать драйвер маски линз (в папку pc/mask/picomask) и его проверку. Нужны clang++ и OPENVR, см. pc/README.md
set -euo pipefail
cd "$(dirname "$0")"
flags=(-O2 -std=c++17 -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -static -Wall -Wno-inconsistent-missing-override
  -isystem "${OPENVR:?укажите папку headers из OpenVR SDK}")
mkdir -p picomask/bin/win64 ../test
clang++ -shared "${flags[@]}" -o picomask/bin/win64/driver_picomask.dll driver.cpp
rm -f picomask/bin/win64/*.lib picomask/bin/win64/*.exp
clang++ "${flags[@]}" -o ../test/mask_test.exe test.cpp
../test/mask_test.exe
