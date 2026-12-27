#!/bin/bash
# SPDX-License-Identifier: Unlicense
# build.sh : собрать драйвер SteamVR для ПК (в папку pc/picohands) и проверочные программы. Для Git Bash в Windows. Нужны
# clang++ (LLVM для Windows) в PATH и заголовки OpenVR: git clone --depth 1 https://github.com/ValveSoftware/openvr,
# путь к их папке headers в OPENVR
set -euo pipefail
cd "$(dirname "$0")"
flags=(-O2 -std=c++20 -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -static -Wall -Wno-unused -Wno-missing-braces
  -Wno-inconsistent-missing-override -I../packages/phoenix/pico4-extras
  -isystem "${OPENVR:?укажите папку headers из OpenVR SDK}")
mkdir -p picohands/bin/win64 test
clang++ -shared "${flags[@]}" -o picohands/bin/win64/driver_picohands.new driver.cpp -lws2_32 -luser32 -lwinmm
# SteamVR держит старый файл открытым: переименовать его можно, новый она возьмёт при следующем запуске.
rm -f picohands/bin/win64/driver_picohands.old picohands/bin/win64/*.lib
if [ -f picohands/bin/win64/driver_picohands.dll ]; then
  mv picohands/bin/win64/driver_picohands.dll picohands/bin/win64/driver_picohands.old
fi
mv picohands/bin/win64/driver_picohands.new picohands/bin/win64/driver_picohands.dll
clang++ "${flags[@]}" -o test/hands_dump.exe dump.cpp -lws2_32 -luser32
for t in motion_test live_test align_test; do
  clang++ "${flags[@]}" -o "test/$t.exe" "$t.cpp"
done
ls -l picohands/bin/win64/driver_picohands.dll test/*.exe
