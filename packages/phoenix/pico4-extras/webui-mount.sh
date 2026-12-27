#!/bin/bash
# SPDX-License-Identifier: Unlicense
# mount.sh on|off : подставить исправленные страницы SteamVR (шаг «Диван» в настройке зоны)
W=/opt/steamvr/resources/webinterface/dashboard; R=/run/pico4-webui;
if [ "$1" = off ]; then for f in $(ls $R 2>/dev/null); do umount "$W/$f" 2>/dev/null; done; rm -rf $R; exit 0; fi
rm -rf $R; python3 "$(dirname "$0")/patch.py" $W $R || { rm -rf $R; exit 0; }; chmod 755 $R; chmod 644 $R/*
for f in $(ls $R); do mount --bind "$R/$f" "$W/$f" || { "$0" off; exit 0; }; done; touch $R/ok
