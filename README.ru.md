<p align="center">
  <img src=".github/assets/aperture.svg" width="88" height="88" alt="">
</p>

<h1 align="center">Aperture</h1>

<p align="center">
  Обработка астрофотографий в <b>Float32</b> на Windows, Linux и macOS.<br>
  Соберите цвет из отдельных каналов и сравните несколько вариантов обработки в одном графе.
</p>

<p align="center">
  <a href="https://github.com/movpushmov/aperture/releases/latest"><img src="https://img.shields.io/github/v/release/movpushmov/aperture?label=release&amp;color=437ddc" alt="GitHub release"></a>
  <img src="https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-437ddc" alt="Windows, Linux, macOS">
  <a href="APERTURE-NODES.md"><img src="https://img.shields.io/badge/nodes-Teyra%20%E2%86%92%20WASM-437ddc" alt="Teyra to WebAssembly"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-437ddc" alt="MIT"></a>
</p>

<p align="center">
  <a href="https://movpushmov.dev/aperture/?lang=ru"><b>Сайт</b></a> ·
  <a href="https://github.com/movpushmov/aperture/releases/latest"><b>Скачать</b></a> ·
  <a href="https://github.com/movpushmov/aperture/raw/refs/heads/main/examples/Aperture-Branches.aproj">Демопроект</a> ·
  <a href="docs/processing.ru.md">Обработка</a> ·
  <a href="APERTURE-NODES.md">Ноды</a> ·
  <a href="PLUGINS.md">Плагины</a> ·
  <a href="https://github.com/movpushmov/aperture/issues">Сообщить об ошибке</a>
</p>

<p align="center">
  <a href="README.md">English</a> · <b>Русский</b>
</p>

<p align="center">
  <img src=".github/assets/graph.png" width="980" alt="Каналы R, G и B объединяются в одно изображение, от которого расходятся три ветки обработки"><br>
  <sub>Один RGB-кадр, три ветки обработки и два выхода у операции удаления звёзд.</sub>
</p>

## Начало работы

1. Выберите установщик [на сайте](https://movpushmov.dev/aperture/?lang=ru#get) или [в релизах GitHub](https://github.com/movpushmov/aperture/releases/latest). Для переносной версии распакуйте ZIP в папку с правами на запись. Оставьте приложение и его ресурсы вместе.
2. Откройте [демопроект](examples/Aperture-Branches.aproj) или нажмите **Добавить исходный кадр** и выберите снимки FITS или XISF.
3. Для сборки RGB выделите три монохромных кадра, для LRGB — четыре. Перед объединением проверьте порядок каналов.
4. Протяните связь от синей карточки изображения к красной операции или щёлкните по двум разъёмам по очереди. Подключите то же изображение к другим операциям и выберите любой результат для просмотра или экспорта.

| Платформа | Чистая установка | Переносная версия из ZIP |
| --- | --- | --- |
| Windows 10 или 11 на x64 | Запустите EXE или используйте MSI для развёртывания. Оба устанавливают одно и то же приложение. | `Aperture/Aperture.exe` |
| Linux на x64, проверено на Debian 13 | Оставьте в папке один DEB и выполните в ней `sudo apt install ./Aperture-*-Linux-x64.deb`. | `./Aperture/Aperture` |
| macOS 27.2 и новее на Apple Silicon | Откройте DMG и перетащите Апертуру в папку «Программы». | `Aperture.app` |

У Windows-сборки нет цифровой подписи. Сборка для macOS подписана локально, без нотариального заверения Apple. В каждом релизе есть файл контрольных сумм `SHA256SUMS`. При установке DEB через apt зависимости установятся автоматически. Для запуска переносной версии из ZIP на Debian 13 установите их вручную.

```sh
sudo apt install zenity libsdl3-0 libcurl4t64 libpangocairo-1.0-0 libgssapi-krb5-2
```

**Язык интерфейса** можно выбрать в разделе **Настройки → Основные**. В режиме **Как в системе** при запуске Апертура выбирает первый поддерживаемый язык из системных настроек. Если ни один не подходит, включается английский. Выбор **Русский** или **English** применяется сразу и сохраняется после перезапуска.

**Обновления** доступны через **Настройки → Основные → Проверить обновления**. Апертура по запросу найдёт последний стабильный релиз на GitHub и попросит подтвердить скачивание. После проверки размера и SHA-256 сохраните работу, закройте редактор и подтвердите установку. Для установки из EXE или MSI Апертура скачает установщик EXE с тем же пакетом Windows Installer. Для DEB откроется системный установщик пакетов. При обновлении переносной версии и приложения на macOS предыдущая версия останется рядом.

Если в Windows пропал `Aperture.exe`, закройте редактор и повторно запустите установщик EXE текущей версии. При ошибке установщик покажет путь к журналу. Для временного запуска распакуйте ZIP целиком в отдельную папку.

## Возможности

- **Калибровка и сложение.** Подберите bias, dark и flat, оцените качество звёзд, выровняйте экспозиции и проверьте карты отбракованных отсчётов.
- **Линейные данные.** Измеряйте значения Float32, просматривайте слабые детали через STF и настраивайте уровни в **Hist** (Histogram Transform). TIFF, FITS и XISF сохраняются в Float32.
- **[Маски](docs/processing.ru.md#маски-в-графе).** Подключите маску к ромбу **Curves**, чтобы защитить тёмные области. Нода **Применить маску** умножает кадр на маску и выдаёт отдельное изображение.
- **Независимые ветки.** Отделите звёзды от фона и обработайте каждый результат отдельно. Исходник останется в проекте.
- **Повторяемая обработка.** Сохраните граф в `.aproj` или пересчитайте выбранный выход через командную строку. В [руководстве](docs/processing.ru.md) разобраны FITS, XISF, PixelMath, работа с цветом, маски и пакетное сложение.

## Собственные ноды

Редактор компилирует код Teyra в WebAssembly без подключения к сети. Во все три сборки входят компилятор, стандартная библиотека и инструменты WASM. Начните с [примера усиления сигнала](examples/teyra-gain/gain.te).

```teyra
export native fn process_channel(value: f32, amount: f32): f32 {
    return value * amount;
}
```

В **Настройки → Плагины** можно установить ноду (`.anode`), плагин (`.aplugin`) или смешанный пак (`.apack`) из файла или с GitHub. Плагины могут добавлять кнопки, панели и собственные рабочие области. Перед установкой проверьте содержимое расширения.

[Создание нод](APERTURE-NODES.md) · [API плагинов](PLUGINS.md) · [Пример пака](examples/teyra-gain/Orion.apack) · [Сборка и релиз](docs/build.md)

## Лицензия

Апертура распространяется по [лицензии MIT](LICENSE). Зависимости сохраняют свои лицензии. В подсказках использован [снимок туманности Ориона от ESO/Igor Chekalin](src/aperture/assets/LICENSE-M42.txt) по лицензии CC BY 4.0. [Источники снимков и шрифта на сайте](docs/build.md#website).
