# SPDX-License-Identifier: Unlicense
"""set.py КЛЮЧ ЧИСЛО : поменять настройку драйвера на ходу, например set.py controller_lead_ms 10. Нужен пакет openvr.

Задержки драйвер перечитывает раз в 2 секунды, остальное при запуске SteamVR. SteamVR запоминает настройку сама.
"""

import sys

import openvr

openvr.init(openvr.VRApplication_Background)
key, value = sys.argv[1], float(sys.argv[2])
openvr.VRSettings().setFloat("driver_picohands", key, value)
print(key, "=", openvr.VRSettings().getFloat("driver_picohands", key))
openvr.shutdown()
