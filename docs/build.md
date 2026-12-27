# Как собрать и поставить

Готовых сборок пока нет. Систему для себя собирает сам шлем, а с компьютера вы только запускаете установку overpressure и подсовываете ей наши пакеты.

> [!CAUTION]
> Установка стирает данные шлема. Без резервной копии вернуться на PICO OS может не получиться. Не начинайте, если шлем нужен вам завтра.

> [!NOTE]
> Порядок ниже взят из документации overpressure. Каждую правку мы собирали и проверяли на своём шлеме по отдельности, а весь путь с чистого компьютера ещё не проходили. Если где-то споткнётесь, напишите в [Issues](https://github.com/Cka3ka1337/EZFrame/issues).

## Что нужно

- PICO 4 (обычный, 2022 года) и кабель USB-C, который передаёт данные.
- Компьютер с Windows, macOS или Linux, интернет, Git и [uv](https://docs.astral.sh/uv/).

## 1. Поставить SteamOS

Скачайте приложение из [выпусков overpressure](https://github.com/overpressure/overpressure/releases) и пройдите установку. Она сама сделает резервную копию шлема: **сохраните её в двух местах**.

Убедитесь, что всё работает: шлем загружается, видно меню SteamVR, контроллеры на месте. Дальше идти стоит только с рабочей системы.

## 2. Скачать исходники

```sh
git clone https://github.com/Cka3ka1337/EZFrame
git clone https://github.com/overpressure/overpressure
cd overpressure
git clone https://github.com/overpressure/phoenix devices/phoenix
```

`phoenix` это кодовое имя PICO 4 в overpressure.

## 3. Поставить систему с нашими пакетами

Шлем один раз переводится в режим разработки ([подробно](https://github.com/overpressure/phoenix/blob/main/docs/develop/hardware-testing.md#development-mode)):

```sh
uv run python -m overpressure dev stage-abl
uv run python -m overpressure dev image
uv run python -m overpressure dev flash
```

Потом установка с пакетами из EZFrame. Этой же парой команд ставятся и следующие правки:

```sh
uv run python -m overpressure dev recovery
uv run python -m overpressure dev install --packages ../EZFrame/packages
```

Шлем возьмёт готовые пакеты overpressure, а изменённые соберёт сам. Проверка после запуска:

```sh
uv run python -m overpressure dev check
```

## Собрать только пакеты

Без шлема, в контейнере. На обычном компьютере с x86-64 это медленно, зато сразу видно, собирается ли правка.

```sh
cd EZFrame/packages
docker run --rm --privileged -e OVERPRESSURE_BINFMT=1 -v "$PWD:/work" -w /work \
    ghcr.io/overpressure/builder:2026.11.12@sha256:ba4a5ec8adb886b60b873b28d7d6454abd40c1a58d08a6f6fd7d5efc65d8e4b2 \
    bash build/packages.sh phoenix/steamos /var/tmp/packages /work/out
```

Проверки, которые идут секунды:

```sh
python3 -m unittest
```

После правки файлов пакета пересчитайте его контрольные суммы: `python3 build/sums.py phoenix/pico4-extras`.

## Ядро

Заплатки из [`kernel/`](../kernel) ставятся поверх ядра [overpressure/linux](https://github.com/overpressure/linux). Без них всё работает, но останется ошибка камер: после одной долгой задержки голова начинает теряться на резких движениях, пока шлем не перезагрузить.

## Вернуться на PICO OS

```sh
uv run python -m overpressure dev restore
```

Нужна та самая резервная копия. Подробно: [возврат](https://github.com/overpressure/phoenix/blob/main/docs/develop/hardware-testing.md#back-to-stock).
