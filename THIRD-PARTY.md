# Чужой код и лицензии

Код проекта отдан в общественное достояние: [The Unlicense](LICENSE). Всё, что сделано на основе чужих проектов, остаётся под их лицензиями. У каждого файла с кодом в первых строках указано `SPDX-License-Identifier`, тексты лежат в [`LICENSES/`](LICENSES).

| Что | Откуда | Лицензия |
|---|---|---|
| `packages/` | [overpressure/packages](https://github.com/overpressure/packages), версия `a788671` | Unlicense, подробности в [packages/THIRD-PARTY.md](packages/THIRD-PARTY.md) |
| `packages/phoenix/pico4-monado/`: код на C и C++, заплатки `monado-*.patch` | overpressure на основе [Monado](https://gitlab.freedesktop.org/monado/monado) | BSL-1.0 |
| `packages/phoenix/pico4-extras/openvr.h`, `openvr_new.h` | [OpenVR SDK](https://github.com/ValveSoftware/openvr), © Valve Corporation | BSD-3-Clause |
| `packages/phoenix/pico4-extras/cJSON.c`, `cJSON.h` | [cJSON](https://github.com/DaveGamble/cJSON), © Dave Gamble и участники | MIT |
| `packages/phoenix/pico4-extras/libdrm-pico4-scanout.patch` | заплатка к [libdrm](https://gitlab.freedesktop.org/mesa/drm) | MIT |
| `kernel/` | заплатки к Linux из [overpressure/linux](https://github.com/overpressure/linux) | GPL-2.0-only |
| `hands/engine/quest_engine-steamos.patch`, `dsp_engine.cpp` | заплатка и замена файла к [PicoHandEnhance](https://github.com/WolalaQAQ/PicoHandEnhance), © PicoHandEnhance contributors | MIT |
| `kernel/vdecboost/` | модуль к Linux | GPL-2.0 |
| `trackers/headset/pico4_slam_feed.h` | overpressure | BSL-1.0 |

В репозитории нет файлов прошивки PICO, программ Valve, заводских калибровок и данных конкретных шлемов. Нет и нейросетей рук из прошивки Quest 2 (© Meta), и библиотек Qualcomm: скрипты в `hands/` готовят их на вашем компьютере, для вас одного. Файлы шлема попадают в систему с вашего собственного шлема и с серверов производителей во время установки.
