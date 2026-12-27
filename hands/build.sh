#!/bin/bash
# SPDX-License-Identifier: Unlicense
# build.sh : собрать pico-hands и libshim.so под Android (bionic) в work/out. Сначала get.py. Нужен Android NDK (проверено
# на r27c), путь к нему в ANDROID_NDK_HOME
set -euo pipefail
cd "$(dirname "$0")"
case $(uname -s) in
  Linux) host=linux-x86_64 ;;
  Darwin) host=darwin-x86_64 ;;
  *) host=windows-x86_64 ;;
esac
bin=${ANDROID_NDK_HOME:?укажите путь к Android NDK}/toolchains/llvm/prebuilt/$host/bin
native=work/PicoHandEnhance/native
flags=(--target=aarch64-linux-android29 -mcpu=cortex-a77 -O3)
mkdir -p work/out
"$bin/clang" "${flags[@]}" -shared -nostdlib -Wl,-soname,libshim.so -o work/out/libshim.so engine/shim.c
"$bin/clang++" "${flags[@]}" -std=c++17 -ffast-math -fno-finite-math-only -static-libstdc++ \
  -I../packages/phoenix/pico4-extras -Iwork/tflite/headers -I"$native/hta_engine" -I"$native/handtracking" -I"$native/abi" \
  -o work/out/pico-hands engine/pico_hands.cpp engine/dsp_engine.cpp \
  "$native/handtracking/quest_engine.cpp" "$native/handtracking/pico_camera_native.cpp" \
  work/tflite/libtensorflowlite_jni.so -ldl -llog
ls -l work/out
