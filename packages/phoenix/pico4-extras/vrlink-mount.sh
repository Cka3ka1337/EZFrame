#!/bin/bash
# SPDX-License-Identifier: Unlicense
# mount.sh on|off : подставить vrlink, который не открывает панель на ПК вместе с меню шлема
V=/opt/steamvr/tools/vrlink/bin/linuxarm64/vrlink; D=$(dirname "$0"); O=${STATE_DIRECTORY:-$D}/vrlink.patched; while findmnt -n "$V" >/dev/null; do umount -l "$V" || break; done
[ "$1" = off ] && exit 0
python3 "$D/patch.py" "$V" "$O" || exit 0
mount --bind "$O" "$V" || true
