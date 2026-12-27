#!/bin/bash
# SPDX-License-Identifier: Unlicense
# перед WirePlumber: дождаться настройки динамиков (иначе звук глухой), не дольше 12 с
for i in $(seq 1 60); do ls /sys/bus/platform/drivers/pico4-q6-calibration/ 2>/dev/null | grep -q calibration && { sleep .2; exit 0; }; sleep .2; done; echo "sound: настройка динамиков не пришла за 12 с"; exit 0
