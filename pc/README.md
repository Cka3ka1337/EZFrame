# Драйверы SteamVR для ПК

Для стрима хватает обычного Steam Link. Эти два драйвера добавляют то, чего он не умеет. Установщик ставит оба, лишний можно снять галочкой.

## picomask: маска линз

Сообщает играм, какие углы картинки линзы не показывают, и видеокарта их не рисует. В Arizona Sunshine Remake кадр стал на 13 % легче, разницы в шлеме не видно. Настраивать нечего.

## picohands: руки, контроллеры и трекеры

| Что | Настройка |
|---|---|
| Руки со шлема как контроллеры Index с пальцами, пока настоящие лежат | работает всегда, нужен [трекинг рук](../hands/README.md) |
| Контроллеры в стриме меньше отстают от рук | `controller_lead_ms`, у нас 15 |
| Трекеры Vive в одном пространстве со шлемом | `align` 1, порядок в [trackers](../trackers/README.md) |
| Тёмные контроллеры, как в меню шлема | `python pc/darkmodel.py %LOCALAPPDATA%\EZFrame\picohands`, потом `dark` 1 |

## Собрать установщик

Нужны Windows, Git Bash, [LLVM](https://github.com/llvm/llvm-project/releases) с `clang++` в PATH и [Inno Setup 6](https://jrsoftware.org/isinfo.php).

```sh
git clone --depth 1 https://github.com/ValveSoftware/openvr
export OPENVR=$PWD/openvr/headers
export ISCC="$LOCALAPPDATA/Programs/Inno Setup 6/ISCC.exe"
bash pc/installer/build.sh
```

Получится `pc/out/EZFrame-PC-*.exe`. Закройте SteamVR и запустите его, права администратора не нужны. Прежние копии этих драйверов он заменит и перенесёт их настройки. Удаляется как обычная программа.

Без установщика: `powershell -ExecutionPolicy Bypass -File pc/installer/drivers.ps1 -Folder ПОЛНЫЙ_ПУТЬ\pc -Names picohands`.

Настройки лежат в `%LOCALAPPDATA%\EZFrame\picohands\resources\settings\default.vrsettings`. На ходу их меняет `python pc/set.py controller_lead_ms 10`.

Шлем ищется сам, широковещательным запросом. Если роутер такие запросы не пропускает, впишите адрес шлема в `headset`.

Проверка без SteamVR: `pc/test/hands_dump.exe АДРЕС_ШЛЕМА` покажет, что приходит со шлема.
