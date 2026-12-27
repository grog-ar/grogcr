# Grogar

Self-hosted мессенджер с голосом и видеотрансляциями. Нативные клиенты, без браузера.

> **Статус: ранний прототип.** Сейчас в репозитории — QML-окно «Привет, мир» и заглушка сервера.
> Ниже описан целевой дизайн и уже проверенное окружение сборки, а не работающая функциональность.

## Зачем

- **Против Discord** — self-hosted: сервер ваш, данные ваши.
- **Против TeamSpeak** — постоянные чаты с историей, картинки и файлы, а не только голос.
- **Против Fluxer** — цель по железу: укладываться в дешёвый VPS. Достигается архитектурно:
  сервер только форвардит RTP-пакеты, без декодирования и транскодирования.

Последний пункт — проектная цель, а не измеренный факт: бенчмарков пока нет.

## Целевые платформы

| Платформа | Статус |
|---|---|
| Windows (MSYS2 CLANG64) | основная среда разработки |
| Debian 13 (trixie) | клиент + сервер |
| Android | планируется |
| Web | не планируется |

Отказ от браузера — осознанное решение: он снимает ограничения на кодеки (можно HEVC и AV1)
и убирает необходимость тащить libwebrtc целиком.

## Архитектура

```
┌──────────────┐   WebSocket / JSON (сигналинг)   ┌───────────────┐
│    Клиент    │◄────────────────────────────────►│    Сервер     │
│  Qt6 / QML   │                                  │  SFU + чаты   │
│  GStreamer   │◄──── RTP / SRTP (UDP, медиа) ───►│   Debian 13   │
└──────────────┘                                  └───────┬───────┘
                                                          │
                                                  локальный диск
                                                     или S3
```

Клиент говорит на WebRTC (`webrtcbin`), поэтому сервер обязан поддерживать тот же стек:
ICE, DTLS-SRTP, SDP offer/answer, rtcp-mux. Свобода «свой протокол с нуля» здесь ограничена.

### Видео

Клиент-серверная модель. Отправитель выбирает **лучший доступный аппаратный кодировщик**
(NVENC / QSV / AMF / VAAPI), при отсутствии — программный x264.

Получатель декодирует тем, что есть: сначала аппаратный декодер, при отсутствии — программный
(нативные декодеры FFmpeg для H.264/HEVC, dav1d для AV1). Программные декодеры поставляются
вместе с приложением, поэтому несовпадение возможностей отправителя и получателя не ломает связь.

Сервер — **SFU**: пересылка пакетов, выбор слоя, обслуживание NACK/RTX, агрегация запросов
keyframe. Никакого транскодирования.

### Аудио

Клиент-серверная модель, кодек — **Opus**. Эхоподавление — `webrtc-audio-processing`
(элементы `webrtcdsp` + `webrtcechoprobe`).

Сервер **не микширует** звук: каждый участник — отдельный поток. Это даёт локальную громкость
per-user, локальный mute и deafen. Регулировка громкости применяется до `webrtcechoprobe`,
иначе AEC получает неверный reference-сигнал.

### Чаты

Клиент-серверная модель. Хранение — на выбор:
- локально на сервере;
- S3-совместимое хранилище (например, BackBlaze B2).

## Стек

| Слой | Технология |
|---|---|
| UI | Qt 6 / QML, AOT-компиляция QML через `qt_add_qml_module` |
| Медиапайплайн | GStreamer (захват, аппаратные кодеки, RTP) |
| Транспорт клиента | `webrtcbin` (ICE / DTLS-SRTP / RTP / RTCP) |
| Транспорт сервера | **libdatachannel** (C++17, MPL-2.0) |
| Видеокодеки | NVENC / QSV / AMF / VAAPI, фолбэк x264; декод — hw + FFmpeg/dav1d |
| Аудиокодек | Opus |
| AEC / NS / AGC | webrtc-audio-processing |
| Сигналинг | JSON поверх WebSocket |
| Сборка | CMake + Ninja, clang++ |

Про QML: в open-source сборке Qt доступен `qmlcachegen` (байткод, вшиваемый в бинарник).
Полноценная трансляция QML в C++ (`qmlsc`) — коммерческая функция Qt, здесь не используется.

Про libdatachannel: библиотека даёт ICE, DTLS, SRTP, RTP/RTCP и пакетайзеры, но **не** jitter
buffer, оценку полосы и логику форвардинга — это пишется в проекте.

## Структура репозитория

```
.
├── Dockerfile              # образ-компилятор под Debian 13
├── build_client.sh         # сборка клиента в контейнере
├── build_server.sh         # сборка сервера в контейнере
├── client/
│   ├── CMakeLists.txt
│   ├── main.cpp
│   └── Main.qml
└── server/
    ├── CMakeLists.txt
    └── main.cpp
```

## Сборка

### Вариант 1: кросс-сборка под Debian 13 из WSL (рекомендуется)

Собирать нужно **на целевой версии дистрибутива**. Ubuntu 26.04 имеет glibc 2.43 против 2.41
в Debian 13 — бинарник, собранный на ней, на Debian 13 не запустится. Поэтому тулчейн живёт
в контейнере.

```bash
docker build -t debian13-build .
./build_client.sh
./build_server.sh
```

Скрипты собирают **Debug + ASan/UBSan** через clang++. Переключатели:

```bash
SANITIZE=0 ./build_client.sh                  # без санитайзеров
BUILD_TYPE=RelWithDebInfo ./build_client.sh   # быстрее, символы остаются
JOBS=4 ./build_client.sh
```

Артефакты: `build-deb13-client-debug/`, `build-deb13-server-debug/`.
Каталоги сборки отделены от локальных — конфликтов `CMakeCache.txt` между окружениями нет.

### Вариант 2: нативно на Debian 13

```bash
sudo apt install -y build-essential cmake ninja-build pkg-config clang lld llvm \
  qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools \
  qt6-shadertools-dev qt6-websockets-dev \
  libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libgstreamer-plugins-bad1.0-dev \
  libssl-dev libsrtp2-dev

# рантайм для запуска
sudo apt install -y qml6-module-qtquick qml6-module-qtquick-window \
  gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad \
  gstreamer1.0-libav gstreamer1.0-nice gstreamer1.0-pipewire

cmake -S client -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

`libgstreamer-plugins-bad1.0-dev` обязателен: `gstreamer-webrtc-1.0.pc` лежит именно в нём.

### Вариант 3: Windows, MSYS2 CLANG64

Открыть **CLANG64**-shell (не MSYS, не UCRT64 — смешивать окружения нельзя):

```bash
pacman -Syu
pacman -S --needed \
  mingw-w64-clang-x86_64-toolchain \
  mingw-w64-clang-x86_64-cmake mingw-w64-clang-x86_64-ninja mingw-w64-clang-x86_64-pkgconf \
  mingw-w64-clang-x86_64-qt6-base mingw-w64-clang-x86_64-qt6-declarative \
  mingw-w64-clang-x86_64-qt6-shadertools mingw-w64-clang-x86_64-qt6-websockets \
  mingw-w64-clang-x86_64-gstreamer mingw-w64-clang-x86_64-gst-plugins-base \
  mingw-w64-clang-x86_64-gst-plugins-good mingw-w64-clang-x86_64-gst-plugins-bad \
  mingw-w64-clang-x86_64-gst-plugins-ugly mingw-w64-clang-x86_64-gst-libav \
  mingw-w64-clang-x86_64-gst-plugins-rs mingw-w64-clang-x86_64-libnice \
  mingw-w64-clang-x86_64-ffmpeg mingw-w64-clang-x86_64-dav1d mingw-w64-clang-x86_64-opus
```

`gst-plugins-rs` даёт `dav1ddec`, `rtpgccbwe`, `webrtcsink`, `whipclientsink` и `qml6d3d11sink`.

### libdatachannel

В официальных репозиториях Debian пакета нет — собирается из исходников. В образе это
отдельный слой перед сборкой сервера:

```bash
git clone --recursive https://github.com/paullouisageneau/libdatachannel.git
cmake -S libdatachannel -B /build-dc -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build /build-dc && cmake --install /build-dc
```

`--recursive` обязателен (подмодули). Точные имена опций отключения примеров, тестов
 и SCTP сверьте с `CMakeLists.txt` проекта — они менялись между версиями.

## Матрица версий

Разрыв между окружениями реальный, код нужно держать в пределах **самой старой** версии.

| | Debian 13 (цель) | Ubuntu 26.04 (WSL) | MSYS2 CLANG64 |
|---|---|---|---|
| glibc | 2.41 | 2.43 | — |
| GCC / clang | GCC 14.2 | GCC 16 | clang |
| Qt | 6.8.2 | 6.10.2 | 6.x |
| GStreamer | **1.26.2** | 1.28.2 | 1.28.10 |

Практические следствия:

- **Целевой API GStreamer — 1.26.** Всё, что появилось в 1.28, на Debian недоступно.
- `dav1ddec` под 1.26 — это gst-plugins-rs **0.14.x**; ветка 0.15.x идёт под 1.28.
- В Debian 13 нет пакета `gstreamer1.0-plugins-extra`: VAAPI-плагин `va` там в `plugins-bad`.
- C++23: часть библиотечных новинок есть только в libstdc++ 16. Прогоняйте сборку
  через контейнер с самого начала.

## Запуск с санитайзерами

Рантайм ASan/UBSan линкуется статически, доставлять отдельно нечего. Символизатор нужен
на машине, где запускаете:

```bash
sudo apt install llvm
```

```bash
ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
./build-deb13-client-debug/HelloQml
```

`detect_leaks=0` на старте намеренно: Qt и GLib держат глобальные синглтоны до конца процесса,
LSan выдаёт сотни ложных «утечек». Включайте после написания suppression-файла.

## Известные ограничения

- **Захват одного окна в Windows пока недоступен.** Сборка MSYS2 идёт без Windows Graphics
  Capture: у `d3d11screencapturesrc` нет свойств `capture-api` / `window-handle`. Захват монитора
  работает. План — отдельный WGC-хелпер, отдающий кадры через `d3d11ipcsink` → `d3d11ipcsrc`.
- **NVENC AV1 требует Ada Lovelace (RTX 40+).** GStreamer регистрирует элементы по возможностям
  драйвера, поэтому отсутствие `nvav1enc` — это железо, а не сломанная сборка. FFmpeg при этом
  перечисляет `av1_nvenc` независимо от железа. Для отладки AV1-тракта есть `svtav1enc`.
- **WSL не годится для проверки медиатракта.** Захват рабочего стола, AEC, zero-copy рендер
  и реальную задержку glass-to-glass там не проверить. WSL — для сборки и серверной логики.
- **libdatachannel не покрывает SFU-логику.** RTX-история, агрегация PLI, кэш последнего IDR,
  выбор слоя и пересчёт TWCC на каждом плече — пишутся вручную.
- **Санитайзеры на слабом железе.** ASan даёт ~2× замедление и 2–3× расход памяти; поверх `-O0`
  Qt QML может стать вязким. Для повседневных прогонов — `SANITIZE=0`.

## Дорожная карта

- [x] Каркас клиента на Qt6/QML, AOT-компиляция QML
- [x] Окружения сборки: MSYS2, Debian 13 (контейнер + нативно)
- [ ] Переименование таргета `HelloQml` → `Grogar`
- [ ] Сборка libdatachannel в образе, интеграция в сервер
- [ ] Сквозной видеопуть: захват монитора → NVENC HEVC → RTP → декод → рендер в QML
- [ ] Сигналинг и SFU-форвардинг
- [ ] Opus + AEC, per-user громкость
- [ ] Захват окна (WGC) и захват через PipeWire-портал
- [ ] Постоянные чаты, картинки, выбор хранилища (диск / S3)
- [ ] Android
- [ ] E2EE поверх SRTP (SFU — hop-by-hop, приватность требует отдельного слоя)

Открытые вопросы: формат хранения картинок в чатах, схема simulcast для разнородных получателей.

## Лицензии зависимостей

Стек подобран так, чтобы не требовать GPL:

| Компонент | Лицензия |
|---|---|
| Qt 6 (open source) | LGPLv3 |
| GStreamer core / plugins | LGPL |
| FFmpeg (без `--enable-gpl`) | LGPL |
| dav1d | BSD-2 |
| libvpx | BSD-3 |
| nv-codec-headers | MIT |
| libdatachannel | MPL-2.0 |

**Внимание:** `x264` — GPL. Обязательства GPL возникают при **распространении**, а не при
коммерческом использовании. Если бинарник с x264 раздаётся, требования GPL действуют независимо
от того, платный продукт или нет. BSD-альтернатива для программного фолбэка — `openh264`.

Лицензия самого проекта пока не выбрана.