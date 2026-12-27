#!/bin/bash
# SPDX-License-Identifier: Unlicense
# install.sh <параметры ssh> : поставить на шлем то, что собрали get.py, nets/make.py и build.sh, например
# bash install.sh root@АДРЕС_ШЛЕМА. install.sh off <параметры ssh> убирает. Службы уже есть в пакете pico4-extras
set -euo pipefail
cd "$(dirname "$0")/work"
user="systemctl --user -M steamos@"
if [ "${1:-}" = off ]; then
  shift
  ssh "$@" "$user stop pico-hands-view; systemctl stop pico4-hands; rm -rf /var/lib/pico4-hands"
  exit
fi
[ $# -gt 0 ] || { echo "укажите шлем: bash install.sh root@АДРЕС" >&2; exit 2; }
rm -rf ready
mkdir -p ready/qnn
cp out/pico-hands tflite/libtensorflowlite_jni.so nets/*.tflite nets/*.qhta nets/*.qbin ready/
cp qnn/*.so out/libshim.so ready/qnn/
tar cf - -C ready . | ssh "$@" "set -e; new=/var/lib/pico4-hands.new; rm -rf \$new; mkdir -p \$new
  tar xf - --no-same-owner -C \$new; chmod -R a+rX \$new; chmod 755 \$new/pico-hands
  systemctl stop pico4-hands; rm -rf /var/lib/pico4-hands; mv \$new /var/lib/pico4-hands
  systemctl restart pico4-hands; $user restart pico-hands-view; sleep 6
  echo \"сети: \$(systemctl is-active pico4-hands), показ: \$($user is-active pico-hands-view)\""
