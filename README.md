# Grogar

Self-hosted мессенджер с голосом и видеотрансляциями. Нативные клиенты, без браузера.

> **Статус: ранний прототип.** Клиент захватывает камеру и экран и показывает их в QML-окне
> с переключением источника. Режим «Через сервер» отправляет видео на эхо-сервер
> (H.264 / HEVC / AV1, кодировщик выбирается автоматически или вручную) и принимает его
> обратно: захват → кодирование → RTP (webrtcbin) → сервер → RTP → декодирование → показ.
> Сервер — эхо-SFU на libdatachannel: WebSocket-сигналинг, форвардинг RTP с подменой SSRC,
> прозрачный RED/ULPFEC, кэш последнего GOP. Комнаты, несколько стримов и чаты ещё не
> реализованы. Сквозной эхо-тракт проверен на железе (Debian 13 и Windows): захват
> камеры/экрана/окна → кодирование (H.264/HEVC) → RTP → сервер → декод → рендер в QML.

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
├── build_win.sh            # сборка клиента в MSYS2 CLANG64 (Windows)
├── tools/
│   └── build_qt6d3d11_plugin.sh   # плагин qml6d3d11sink для MSYS2 CLANG64
├── client/
│   ├── CMakeLists.txt
│   ├── main.cpp
│   ├── Main.qml                 # окно предпросмотра, кнопка выбора источника
│   ├── SourcePicker.qml         # список источников
│   ├── SignalingClient.{h,cpp}  # WebSocket/JSON-сигналинг (QWebSocket)
│   ├── VideoSourceModel.{h,cpp} # камеры (GstDeviceMonitor) + экраны
│   ├── VideoPipeline.{h,cpp}    # захват → [кодек → webrtcbin] → QML-приёмник
│   ├── ScreenCastPortal.{h,cpp} # xdg-desktop-portal ScreenCast (только Linux)
│   ├── VideoSurfaceD3D11.qml    # поверхность для Windows
│   └── VideoSurfaceGL.qml       # поверхность для Linux
└── server/
    ├── CMakeLists.txt
    ├── main.cpp                 # WebSocketServer, реестр сессий
    ├── EchoSession.{h,cpp}      # сигналинг + PeerConnection + эхо RTP/RTCP
    ├── GopCache.{h,cpp}         # кэш последнего GOP
    └── Rtp.{h,cpp}              # RTP/RED-разбор, детект ключевых кадров
```

## Захват и предпросмотр

Пайплайн предпросмотра: `источник → queue(leaky=downstream, 3 буфера) → QML-приёмник`.
Переключение источника пересоздаёт пайплайн целиком.

| Платформа | Источник | Приёмник |
|---|---|---|
| Windows | `mfvideosrc` (камера), `d3d11screencapturesrc` (монитор) | `qml6d3d11sink`, сцена Qt в D3D11 |
| Linux | камеры из `GstDeviceMonitor`, экран/окно через PipeWire-портал | `glsinkbin` + `qml6glsink`, сцена Qt в OpenGL |

Захват монитора на Windows остаётся в памяти D3D11 до самого рендера — копии через CPU нет.
Камера отдаёт системную память, загрузка на GPU выполняется приёмником.

На Linux список источников содержит пункты «Экран (системный диалог)» и «Окно (системный
диалог)»: выбор монитора или окна делает сам портал, а пункт задаёт маску типов
`SelectSources` (1 — только мониторы, 2 — только окна). GStreamer 1.26 с порталом не работает,
поэтому `ScreenCastPortal` сам проводит сессию `CreateSession → SelectSources → Start →
OpenPipeWireRemote` через QtDBus и отдаёт `pipewiresrc` node-id и дескриптор PipeWire.
Сессия закрывается при остановке захвата.

### Сетевой режим (эхо)

Флажок «Через сервер» включает сетевой тракт вместо прямого предпросмотра:

```
источник → [d3d11download] → videoconvert → encoder → parser → rtppay → webrtcbin
                                                                            │
                                                                  RTP/SRTP (UDP)
                                                                            ▼
QML-приёмник ← queue(leaky) ← decoder ← parser ← depay ← webrtcbin ←── эхо-сервер
```

Прямой предпросмотр `источник → queue → приёмник` сохранён и остаётся режимом по умолчанию.
Переключение режима, как и смена источника или адреса сервера, пересоздаёт пайплайн
целиком; для экранного источника на Linux портал заново спрашивает, что захватывать.

Сигналинг — `QWebSocket` (Qt6::WebSockets), адрес сервера задаётся полем в UI
(по умолчанию `ws://spiel.crabdance.com:8000`). Клиент создаёт offer, сервер отвечает answer,
ICE-кандидаты передаются trickle в обе стороны; кандидаты сервера буферизуются до
применения answer. TCP-кандидаты клиент не отправляет: libjuice на сервере хранит
не более 30 удалённых кандидатов, и неиспользуемые TCP занимали бы слоты.

FEC — встроенный механизм webrtcbin: на трансивере выставляются `fec-type=ulp-red`
и `fec-percentage=25` до create-offer, поэтому RED и ULPFEC попадают в SDP.
Сервер пересылает RED/ULPFEC-пакеты прозрачно, webrtcbin на приёме распаковывает их сам.
Джиттер-буфер живёт внутри webrtcbin (`rtpjitterbuffer`), задержка задаётся свойством
`latency=100` (мс). NACK/RTX не реализованы: потери восстанавливаются только FEC.

`config-interval=-1` у `h264parse`/`h265parse` и пейлоадеров: SPS/PPS (для HEVC ещё и VPS)
идут перед каждым ключевым кадром, чтобы получатель, подключившийся позже потока, мог начать
декодирование с любого IDR. Для AV1 используются `av1parse` и `rtpav1pay`.

Отправитель выбирает кодировщик, получатель декодирует тем, что есть: сначала аппаратный
декодировщик, при отсутствии — программный. По умолчанию кодировщик выбирается автоматически,
порядок предпочтения: **аппаратные AV1 → аппаратные HEVC → аппаратные H.264 → программный
H.264**. Программные HEVC (`x265enc`) и AV1 (`svtav1enc`) в автовыбор не входят — слишком
тяжёлые для живого тракта, — но доступны вручную. Выпадающий список рядом с флажком позволяет
выбрать конкретный элемент; по умолчанию стоит «Авто — лучший аппаратный». В списке только
элементы, которые создались и перешли в READY: аппаратные регистрируются только при наличии
драйвера, поэтому порядок задаёт предпочтение.

Кандидаты (порядок = предпочтение внутри кодека):

| Платформа | Кодек | Кодировщики | Декодировщики |
|---|---|---|---|
| Windows | AV1 | `nvav1enc`, `qsvav1enc`, `amfav1enc` | `d3d11av1dec`, `qsvav1dec`, `avdec_av1`, `dav1ddec` |
| Windows | HEVC | `nvd3d11h265enc`, `nvautogpuh265enc`, `mfh265enc`, `qsvh265enc`, `amfh265enc` | `d3d11h265dec`, `qsvh265dec`, `avdec_h265` |
| Windows | H.264 | `nvd3d11h264enc`, `nvautogpuh264enc`, `mfh264enc`, `qsvh264enc`, `amfh264enc`, `x264enc`, `openh264enc` | `d3d11h264dec`, `qsvh264dec`, `avdec_h264`, `openh264dec` |
| Linux | AV1 | `vaav1enc`, `nvav1enc`, `qsvav1enc` | `vaav1dec`, `qsvav1dec`, `avdec_av1`, `dav1ddec` |
| Linux | HEVC | `vah265enc`, `nvautogpuh265enc`, `nvh265enc`, `qsvh265enc` | `vah265dec`, `nvh265dec`, `qsvh265dec`, `avdec_h265` |
| Linux | H.264 | `vah264enc`, `nvautogpuh264enc`, `nvh264enc`, `qsvh264enc`, `x264enc`, `openh264enc` | `vah264dec`, `nvh264dec`, `qsvh264dec`, `avdec_h264`, `openh264dec` |

В ручном выборе дополнительно доступны `x265enc` (HEVC) и `svtav1enc` (AV1). Выбранные кодек
и пара показываются в окне рядом с именем источника. Для `x264enc` и `x265enc` включаются
`tune=zerolatency` и `speed-preset=ultrafast`: значения по умолчанию рассчитаны на запись
файла, а не на живой тракт.

Вход кодировщика фиксируется capsfilter'ом после `videoconvert`: `x264enc`/`x265enc`
получают `I420`, `mfh264enc`/`mfh265enc` — `NV12`. Без этого `videoconvert` выбирает
первый общий формат, и для части кодировщиков он нерабочий: x265enc уходит в Y444 →
профиль main-444 (4:4:4), который аппаратные декодеры не принимают (`not-negotiated`
доходит до `nicesrc` на приёме), а mfh265enc получает VUYA, который Media Foundation
отвергает на `SetInputType` (`not-negotiated` на источнике). Перед MF-кодировщиками
дополнительно ставится `videoscale`: MFT требует чётных размеров кадра, а захват окна
даёт произвольные; при совпадающих размерах videoscale работает как passthrough.

Перед кодировщиком кадры приводятся к системной памяти. На Windows `d3d11download` снимает
кадры экрана с GPU (для системных буферов камеры он работает как passthrough), `videoconvert`
согласует формат. Zero-copy в этой ветке пока нет: аппаратный кодировщик получает системный
буфер и загружает его на GPU сам.

## Эхо-сервер

Сервер (`server/`, таргет `GrogarServer`) — первый шаг SFU: одно соединение = один
видеотрек `sendrecv`, входящий RTP пересылается обратно отправителю. Комнаты и подписчики
появятся позже; кэш GOP и обработка PLI уже заложены под них.

- **Сигналинг** — встроенный `rtc::WebSocketServer` из libdatachannel, без внешних
  зависимостей. JSON поверх WebSocket, минимальный эхо-протокол:

  | Направление | Сообщение |
  |---|---|
  | клиент → сервер | `{"type":"offer","sdp":"…"}` |
  | клиент → сервер | `{"type":"candidate","candidate":"…","mlineIndex":0}` |
  | сервер → клиент | `{"type":"answer","sdp":"…"}` |
  | сервер → клиент | `{"type":"candidate","candidate":"…","mid":"0","mlineIndex":0}` |
  | сервер → клиент | `{"type":"error","message":"…"}` |

  Неизвестные типы и поля игнорируются — формат расширяется под комнаты/стримы
  (много зрителей одного стрима, много стримов у одного зрителя).

- **Answer** повторяет payload types offer, включая RED/ULPFEC, поэтому FEC клиента
  включается и сервер пересылает защищённые пакеты без изменений. Из RTCP-feedback
  в answer не попадает только `nack` (ретрансляции сервер не делает).

- **Эхо RTP**: пакет пересылается обратно с подменой SSRC на серверный (иначе приёмник
  клиента столкнулся бы с собственным отправителем). Номера последовательности и метки
  времени сохраняются. RED/ULPFEC проходят прозрачно — сервер не распаковывает их для
  пересылки, только для детекта ключевых кадров.

- **RTCP**: PLI/FIR от клиента превращаются в PLI отправителю (в эхо это тот же клиент),
  не чаще одного раза в 250 мс. Первый входящий RTP тоже вызывает PLI — чтобы кэш начался
  со свежего IDR. Остальной RTCP (SR/RR, TWCC, REMB) игнорируется. NACK/RTX нет.

- **Кэш IDR/GOP**: ключевые кадры детектируются из RTP-пейлоадов — H.264 (одиночный NAL,
  STAP-A, FU-A), HEVC (одиночный NAL, AP, FU; IDR/CRA), AV1 (бит N заголовка агрегации —
  новая coded video sequence). RED предварительно распаковывается до первичного блока.
  Хранится последний завершённый GOP (лимиты: 4096 пакетов / 16 МиБ, при переполнении
  накопление сбрасывается до следующего ключевого кадра). Это основа быстрого старта
  будущих подписчиков; в эхо-режиме кэш только накапливается.

- **ICE**: STUN серверу не нужен — у него публичный адрес (VPS) либо прямой доступ (WSL).
  За NAT внешний адрес анонсируется через `--announce-ip` (подмена адреса в локальных
  кандидатах). UDP-порты ICE фиксированы: 50000–50100 (`portRangeBegin`/`portRangeEnd`);
  на VPS должен быть открыт `50000:50100/udp`, иначе медиатракт не пройдёт.

Запуск:

```bash
./build-deb13-server-debug/GrogarServer [--port 8000] [--announce-ip IP]
```

Первая проверка без VPS: сервер — бинарник из Debian-контейнера, запущенный в WSL,
клиент — на Windows. Windows-хост достигает WSL2 по его внутреннему IP напрямую,
STUN не нужен ни одной стороне. Адрес WSL (`ip addr show eth0`) вписывается в поле
адреса клиента как `ws://<IP>:8000`. Медиатракт в WSL не проверяется (см. ограничения),
но сигналинг и сборка проверяются полностью.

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

Скрипты собирают **Debug + ASan/UBSan** через clang++. Статический рантайм санитайзеров
даёт пакет `libclang-rt-dev` — он есть в образе, без него линковка `-fsanitize=address`
падает на отсутствующем `libclang_rt.asan.a`. Переключатели:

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
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-templates \
  gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad \
  gstreamer1.0-plugins-ugly gstreamer1.0-libav gstreamer1.0-nice gstreamer1.0-pipewire \
  gstreamer1.0-gl gstreamer1.0-qt6

# захват экрана: портал и бэкенд под своё окружение.
# ScreenCast реализуют только бэкенды с доступом к композитору:
#   GNOME        — xdg-desktop-portal-gnome
#   KDE Plasma   — xdg-desktop-portal-kde
#   sway/wlroots — xdg-desktop-portal-wlr (+ slurp для выбора области)
# xdg-desktop-portal-gtk ScreenCast НЕ реализует. Пример для GNOME:
sudo apt install -y pipewire xdg-desktop-portal xdg-desktop-portal-gnome

cmake -S client -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

Захват экрана требует запущенного `xdg-desktop-portal` и бэкенда под текущее окружение
рабочего стола. Проверить, что интерфейс ScreenCast доступен:

```bash
busctl --user call org.freedesktop.portal.Desktop /org/freedesktop/portal/desktop \
  org.freedesktop.DBus.Properties Get ss org.freedesktop.portal.ScreenCast version
```

Если бэкенд не реализует ScreenCast, клиент показывает
`CreateSession: No such interface "org.freedesktop.portal.ScreenCast" on object at path
/org/freedesktop/portal/desktop`. Лечится установкой бэкенда под своё окружение
(см. выше; `xdg-desktop-portal-gtk` ScreenCast не даёт) и перезапуском портала:
`systemctl --user restart xdg-desktop-portal` либо перелогиниванием.

В Debian часть рантайм-элементов вынесена в отдельные пакеты: GL-элементы (`glsinkbin`,
`glupload`, `glcolorconvert`) — в `gstreamer1.0-gl`, а `qml6glsink` с QML-модулем
`org.freedesktop.gstreamer.Qt6GLVideoItem` — в `gstreamer1.0-qt6`. Без них Linux-клиент
не стартует: QML сообщает `module "org.freedesktop.gstreamer.Qt6GLVideoItem" is not installed`.

Сетевой режим требует `gstreamer1.0-nice` (`nicesrc`/`nicesink`): без ICE-элементов
webrtcbin не создаёт sink-пад, и линковка `rtph264pay → webrtcbin` рвётся ещё до
SDP-переговоров — в ошибке видны только шаблонные caps `application/x-rtp`, а настоящее
сообщение `libnice elements are not available` уходит на bus. Проверка:
`gst-inspect-1.0 nicesrc`. DTLS-элементы (`dtlsenc`/`dtlsdec`) лежат в
`gstreamer1.0-plugins-bad` вместе с самим webrtcbin.

`libgstreamer-plugins-bad1.0-dev` обязателен: `gstreamer-webrtc-1.0.pc` лежит именно в нём.

`gstreamer1.0-plugins-ugly` нужен для `x264enc` (GPL). Без него программный фолбэк —
`openh264enc` из `plugins-bad`; аппаратные `va` и `qsv` тоже лежат в `plugins-bad`
и регистрируются только при наличии драйвера.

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

`gst-plugins-rs` даёт `dav1ddec`, `rtpgccbwe`, `webrtcsink`, `whipclientsink`.

`qml6d3d11sink` в пакетах MSYS2 **нет**: это C++-плагин `ext/qt6d3d11` из gst-plugins-bad.
Собирается один раз, версия исходников берётся под установленный GStreamer:

```bash
./tools/build_qt6d3d11_plugin.sh
```

Скрипт кладёт `libgstqt6d3d11.dll` в `third_party/qt6d3d11/`, CMake находит его там сам
и копирует в `gst-plugins/` рядом с исполняемым файлом. Путь можно переопределить через
`-DGROGAR_QT6D3D11_PLUGIN=...`. Без этого плагина видео на Windows не работает.

Сборка и запуск (скрипт проверяет CLANG64, при отсутствии плагина собирает его сам):

```bash
./build_win.sh
./client/build-clang64/Grogar.exe
```

Вручную то же самое:

```bash
cmake -S client -B client/build-clang64 -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++
cmake --build client/build-clang64
```

### libdatachannel

В официальных репозиториях Debian пакета нет — собирается из исходников. В образе это
отдельный слой перед сборкой сервера (зафиксирована версия **v0.25.0**):

```bash
git clone --depth 1 --branch v0.25.0 --recursive https://github.com/paullouisageneau/libdatachannel.git
cmake -S libdatachannel -B /build-dc -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DNO_EXAMPLES=ON -DNO_TESTS=ON -DCMAKE_POSITION_INDEPENDENT_CODE=ON
cmake --build /build-dc && cmake --install /build-dc
```

`--recursive` обязателен (подмодули libjuice, libsrtp, usrsctp, plog). Сборка статическая
со встроенными подмодулями: бинарник сервера переносится из контейнера в WSL без
.so-зависимостей (нужны только libssl и libstdc++). Сервер линкуется с
`LibDataChannel::LibDataChannel` (при `BUILD_SHARED_LIBS=OFF` v0.25.0 экспортирует статику
под именем без суффикса `Static`), `find_package(LibDataChannel REQUIRED)`.
Опции `NO_MEDIA=OFF` (по умолчанию) оставляет транспорт RTP, `NO_WEBSOCKET=OFF` —
встроенный WebSocket-сигналинг. Имена опций сверены с `CMakeLists.txt` v0.25.0.

JSON для сигналинга — вендоренный single-header `third_party/nlohmann/json.hpp`
(v3.12.0, MIT), без сетевых загрузок при сборке.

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
./build-deb13-client-debug/Grogar
```

`detect_leaks=0` на старте намеренно: Qt и GLib держат глобальные синглтоны до конца процесса,
LSan выдаёт сотни ложных «утечек». Включайте после написания suppression-файла.

## Известные ограничения

- **Захват окна в Windows — через WGC-хелпер.** В сборке MSYS2 у `d3d11screencapturesrc` нет
  `capture-api` / `window-handle`, поэтому окно захватывает отдельный `GrogarWgcHelper.exe`
  (Windows Graphics Capture) и отдаёт кадры через `d3d11ipcsink` → `d3d11ipcsrc`. Проверено
  на железе. Захват монитора — `d3d11screencapturesrc`.
- **NVENC AV1 требует Ada Lovelace (RTX 40+).** GStreamer регистрирует элементы по возможностям
  драйвера, поэтому отсутствие `nvav1enc` — это железо, а не сломанная сборка. FFmpeg при этом
  перечисляет `av1_nvenc` независимо от железа. Для отладки AV1-тракта есть `svtav1enc`.
- **WSL не годится для проверки медиатракта.** Захват рабочего стола, AEC, zero-copy рендер
  и реальную задержку glass-to-glass там не проверить. WSL — для сборки и серверной логики.
  Контейнер сборки тоже без рабочего стола: портал там не отвечает, Linux-захват проверяется
  только на реальной машине с рабочим столом.
- **Linux-захват экрана через портал не проверен на железе.** Ветка с порталом собрана под
  Debian 13, но прогон в живой сессии не выполнялся. ScreenCast реализуют только бэкенды с
  доступом к композитору (GNOME/KDE/wlroots); под XFCE (`xdg-desktop-portal-gtk`) портал
  ScreenCast не даёт — для окна есть ветка X11 (`X11Capture`), её прогон тоже предстоит проверить.
- **Кодек-тракт на Linux: H.264 проверен на железе.** На Debian 13 подтверждены `vah264enc`
  (отправка) и `vah264dec` (приём) в эхо-режиме; `x265enc` починен фиксацией I420 (иначе
  main-444). Приём HEVC/AV1 зависит от возможностей GPU (`vainfo`). В образе сборки нет
  рантайм-плагинов GStreamer, прогнать цепочку там нельзя. В MSYS2 CLANG64 через
  `gst-launch-1.0` проверены: программный H.264 (`x264enc → h264parse → avdec_h264`),
  аппаратный HEVC (`nvd3d11h265enc → h265parse → d3d11h265dec`), AV1
  (`svtav1enc → av1parse → dav1ddec`).
- **В сетевом режиме нет zero-copy.** Кадры экрана снимаются с GPU в системную память перед
  кодировщиком и загружаются обратно внутри него. Прямой предпросмотр zero-copy сохраняет.
- **Эхо-тракт проверен на железе.** Сигналинг, ICE, DTLS-SRTP, RTP, FEC и рендер подтверждены
  на Debian 13 и Windows (H.264 и HEVC). Многопользовательский режим (комнаты/стримы) ещё не
  реализован — проверен только эхо «сам себе».
- **NACK/RTX не реализованы.** Потери восстанавливаются только FEC (ulp-red, 25%);
  RTX-история и обслуживание NACK — будущая SFU-логика.
- **libdatachannel не покрывает SFU-логику.** Кэш последнего IDR и обработка PLI уже есть
  в эхо-сервере; RTX-история, агрегация PLI от нескольких зрителей, выбор слоя и пересчёт
  TWCC на каждом плече — пишутся вручную.
- **Санитайзеры на слабом железе.** ASan даёт ~2× замедление и 2–3× расход памяти; поверх `-O0`
  Qt QML может стать вязким. Для повседневных прогонов — `SANITIZE=0`.

## Дорожная карта

- [x] Каркас клиента на Qt6/QML, AOT-компиляция QML
- [x] Окружения сборки: MSYS2, Debian 13 (контейнер + нативно)
- [x] Переименование таргета `HelloQml` → `Grogar`
- [x] Предпросмотр захвата в QML с выбором источника (Windows: камера проверена на железе)
- [x] Локальная петля H.264 в пайплайне: захват → кодирование → декодирование → показ,
      переключается флажком «Через кодек»; прямой предпросмотр сохранён
- [x] Автовыбор кодека (аппаратные AV1 → HEVC → H.264 → программный H.264) и ручной выбор
      кодировщика; декодировщик подбирается под кодек отправителя
- [x] Сборка libdatachannel в образе (v0.25.0, статически), интеграция в сервер
- [x] Эхо-сервер: WebSocket-сигналинг, форвардинг RTP с подменой SSRC, прозрачный
      RED/ULPFEC, кэш последнего GOP, PLI → ключевой кадр (проверено на железе)
- [x] Сетевой режим клиента: webrtcbin, FEC ulp-red, джиттер-буфер, сигналинг
      QWebSocket, адрес сервера в UI (проверено на железе)
- [x] Сквозной видеопуть на железе: эхо-тракт подтверждён на Debian 13 (H.264 `va`) и
      Windows (HEVC NVENC): захват → кодирование → RTP → сервер → декод → рендер в QML
- [x] Захват окна (WGC) на Windows: `GrogarWgcHelper.exe` → `d3d11ipcsrc`, проверено
- [x] Вход кодировщика фиксирован: I420 для x264/x265, NV12 + videoscale для MF
      (иначе main-444 / отказ Media Foundation)

### Следующие шаги (до полноценного приложения)

Порядок — по зависимостям: сначала надёжный одиночный тракт, затем multi-party, звук,
постоянство и платформы. Стек и потолки версий (Qt 6.8 / GStreamer 1.26) не меняются.

**Этап 1 — надёжность медиатракта.**
- [ ] NACK/RTX: история пакетов на SSRC в сервере, ответ на NACK RTX-пакетами; вернуть
      `nack` и RTX payload type в answer (`server/Rtp`, `EchoSession`). webrtcbin на клиенте
      уже умеет NACK/RTX при согласовании.
- [ ] Оценка полосы и адаптация битрейта: сервер генерирует TWCC/REMB по каждому плечу
      (или оценка по RR/потерям), целевой битрейт — клиенту сигналингом; клиент меняет
      `bitrate` кодировщика на лету. Без gst-plugins-rs (`rtpgccbwe` в Debian 13 не упакован).
- [ ] Агрегация PLI/FIR от нескольких зрителей в один запрос ключевика отправителю.
- [ ] Замер задержки glass-to-glass и потерь, тюнинг джиттер-буфера (`latency`).
- [ ] Починить двойной `gst_object_unref` в teardown (`G_DEBUG=fatal-criticals` → backtrace).
- [ ] Юнит-тесты серверной логики: `GopCache`, RTP/RED-разбор и детект IDR (H.264/HEVC/AV1).

**Этап 2 — комнаты и стримы (multi-party SFU).**
- [ ] Сигналинг v2 (версионированный JSON): комнаты, публикация/подписка, список участников.
- [ ] Сервер: реестр комнат/стримов; один PeerConnection на клиента (sendrecv + recvonly
      m-line на каждый подписной стрим); форвардинг N подписчикам, per-leg SSRC/PT/RTCP.
- [ ] Быстрый старт подписчика из кэша GOP; выбор слоя / simulcast для разнородных получателей.
- [ ] Клиент: приём нескольких стримов, несколько видеоповерхностей, сетка/переключение.

**Этап 3 — аудио.**
- [ ] Opus send/recv через webrtcbin; сервер форвардит отдельный поток на участника (без микса).
- [ ] AEC/NS/AGC: `webrtcdsp` + `webrtcechoprobe`, громкость до echoprobe.
- [ ] Per-user громкость/mute/deafen; индикация говорящего (audio-level), VAD.

**Этап 4 — чаты и постоянство.**
- [ ] Постоянные текстовые чаты с историей, хранение диск / S3, протокол поверх того же WS.
- [ ] Аккаунты и аутентификация, TLS (wss), токены, presence.
- [ ] Картинки/файлы в чатах (S3), формат хранения.

**Этап 5 — платформы, сеть, продакшн.**
- [ ] TURN (coturn) для симметричного NAT (сейчас только STUN).
- [ ] Захват экрана через PipeWire-портал: проверка на Debian 13 (под XFCE ScreenCast нет).
- [ ] Android-клиент: Qt6 Android + GStreamer, Camera2/ScreenCapture, аппаратные кодеки.
- [ ] E2EE поверх SRTP (SFU — hop-by-hop, приватность требует отдельного слоя).
- [ ] UI уровня Discord: серверы/каналы, участники, сетка видео, настройки.
- [ ] Упаковка: инсталлятор Windows, .deb Debian; CI (контейнер + MSYS2, тесты).
- [ ] Бенчмарк «дешёвый VPS»: CPU/RAM на стрим, число подписчиков на ядро.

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