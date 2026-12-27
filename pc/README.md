# Драйвер SteamVR для ПК

Один драйвер, несколько независимых дел:

| Что | Настройка |
|---|---|
| Руки со шлема как контроллеры Index с пальцами, пока настоящие лежат | работает всегда, нужен [трекинг рук](../hands/README.md) |
| Контроллеры в стриме меньше отстают от рук | `controller_lead_ms`, у нас 15 |
| Трекеры Vive в одном пространстве со шлемом | `align` 1, порядок в [trackers](../trackers/README.md) |
| Тёмные контроллеры, как в меню шлема | `darkmodel.py`, потом `dark` 1 |

## Собрать и подключить

Нужны Windows, Git Bash, Python и [LLVM](https://github.com/llvm/llvm-project/releases) с `clang++` в PATH.

```sh
git clone --depth 1 https://github.com/ValveSoftware/openvr
export OPENVR=$PWD/openvr/headers
bash pc/build.sh
python pc/install.py        # SteamVR должна быть закрыта; убрать: install.py off
```

Настройки лежат в `picohands/resources/settings/default.vrsettings`. На ходу их меняет `python pc/set.py controller_lead_ms 10`.

Шлем ищется сам, широковещательным запросом. Если роутер такие запросы не пропускает, впишите адрес шлема в `headset`.

Проверка без SteamVR: `pc/test/hands_dump.exe АДРЕС_ШЛЕМА` покажет, что приходит со шлема.
