#!/bin/bash
# SPDX-License-Identifier: Unlicense
# Runs pico-hands, the hand tracking networks on the compute DSP. It lives in the namespace of the headset's own DSP
# service (cdsprpcd), where that service's libraries are. The program and the networks are not part of the image: the
# owner builds them and puts them into /var/lib/pico4-hands (EZFrame's hands/README.md). 0 in ~/.config/pico4-hands
# (the settings' switch) keeps the process away altogether.
files=/var/lib/pico4-hands
inside=/data/hands # the same files, as that namespace sees them
switch=/home/steamos/.config/pico4-hands
qnn=$inside/qnn
child=

switched_off() { [[ $(tr -dc 0-9 < "$switch" 2> /dev/null) == 0 ]]; }

# The answer in /dev/shm/pico4-hands stays: pico-hands-view keeps it open.
quit() {
  [[ -n $child ]] && kill "$child" 2> /dev/null
  pkill -f "^/system/bin/bootstrap/linker64 $inside/pico-hands" 2> /dev/null
  child=
}

nap() {
  sleep "$1" &
  wait $!
}

trap 'quit; exit 0' TERM INT
while :; do
  if switched_off; then
    if [[ -n $child ]]; then
      quit
      echo "hand tracking is switched off"
    fi
    nap 2
    continue
  fi
  if [[ -z $child ]] || ! kill -0 "$child" 2> /dev/null; then
    dsp=$(pgrep -f "vendor/bin/cdsprpcd" | head -1)
    if [[ -z $dsp || ! -e /dev/shm/pico4-slam ]]; then
      nap 3
      continue
    fi
    root=/proc/$dsp/root
    if ! mkdir -p "$root$inside" || ! cp -Ru --no-preserve=ownership "$files/." "$root$inside/"; then
      nap 5
      continue
    fi
    env -i QNN_DIR=$qnn PATH=/usr/bin \
      LD_PRELOAD=$qnn/libshim.so:/pico4/libpico4-slam-stubs.so:/pico4/libpico4-fastrpc-bridge.so \
      LD_LIBRARY_PATH=$inside:/vendor/lib64:/system/lib64/bootstrap:/system/lib64:$qnn \
      "ADSP_LIBRARY_PATH=$qnn;/vendor/dsp/cdsp;/vendor/lib/rfsa/adsp" \
      nsenter -t "$dsp" -m -r -- /system/bin/bootstrap/linker64 $inside/pico-hands $inside 2>&1 |
      grep --line-buffered -vE "tflite|VERBOSE|fastrpc|adsprpc|delegate" &
    child=$!
    echo "hand tracking runs"
    nap 4
  fi
  nap 2
done
