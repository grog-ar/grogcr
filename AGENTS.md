# AGENTS.md — снимок состояния репозитория Grogar

Дата снимка: 2026-12-29 (ревизия 6, финальная: аудит исходников завершён.
Проверен .gitignore — добавлены B40 (third_party/ съедает вендоренный
json.hpp), B41 (AGENTS.md сам в ignore), B42 (нет автообновления устройств).
Заголовки SignalingClient/VideoSourceModel/X11Capture прочитаны:
фикс B24 подтверждён реализуемым, B28 требует нового поля идентичности).

Прочитано ВСЁ: README.md, build_{client,server,win}.sh, Dockerfile, .gitignore,
client/CMakeLists.txt, server/CMakeLists.txt, tools/build_qt6d3d11_plugin.sh,
server/{main,EchoSession,Rtp,GopCache}.{cpp,h},
client/{main,VideoPipeline,SignalingClient,WgcHelper,ScreenCastPortal,X11Capture,VideoSourceModel}.cpp,
client/{VideoPipeline,SignalingClient,VideoSourceModel,X11Capture,ScreenCastPortal}.h,
client/{Main,SourcePicker,VideoSurfaceGL,VideoSurfaceD3D11}.qml.
НЕ прочитано: только *.log (build-deb13-client.log, build-deb13-client-codec.log,
docker-build.log, docker-build-codec.log, pipewire-inspect.log) — диагностической
ценности для аудита не имеют, читать при разборе конкретного падения.

Артефакты вставки: server/main.cpp, server/{EchoSession,GopCache,Rtp}.h и
client/SignalingClient.h пришли с побитыми переносами (`<atomic >`, `& &`,
`std::shared_ptr[rtc::WebSocket](...)`, `"--port "`). Это не компилируется —
считать артефактом копирования, выводы по ним относятся к предполагаемому
исходнику. При правках сверяться с реальным файлом на диске.

Метки достоверности:
  [Ф] — подтверждено чтением кода или файлов сборки.
  [З] — заявлено в README, кодом не подтверждено.
  [П] — гипотеза, требует проверки. НЕ считать истиной.

Git: незакоммиченного нет, кроме .gitignore и этого файла (оба пока в ignore —
см. B40/B41). Названия коммитов неинформативны: историю НЕ использовать как
источник намерений; канонический документ состояния — этот файл.

Обновлять после каждого закрытого пункта; менять дату и ревизию в шапке.
Баги имеют ID (B1…B42) — ссылаться на них в коммитах и задачах.

---

## 1. Что это

Self-hosted мессенджер (цель — аналог Discord): постоянные чаты, голос, видео.
Нативные клиенты, браузера нет сознательно (снимает ограничения на кодеки,
не нужен libwebrtc).

Стадия: **ранний прототип видеотракта**. Сквозной эхо-путь: захват →
кодек → RTP → сервер → RTP → декод → QML. Комнат, подписчиков, аудио,
чатов, аккаунтов, TLS нет.

Цель по железу — дешёвый VPS за счёт форвардинга RTP без транскодирования.
Бенчмарков нет; см. B4 — текущая реализация цели противоречит. [Ф]

## 2. Размеры (wc -l)

    client/*.cpp  2827   client/*.h  335   → 3162
    server/*.cpp   645   server/*.h  118   →  763
    всего 3925

    VideoPipeline.cpp 1368  (35% кодовой базы)
    WgcHelper.cpp      465
    VideoSourceModel   364
    EchoSession.cpp    351
    ScreenCastPortal   300
    X11Capture.cpp     209
    Rtp.cpp            184

`VideoPipeline` — god-object (захват + кодеки + сигналинг + webrtcbin +
платформенные ветки + teardown). На этапе 2 вырастет кратно — распилить
до этого. [Ф]

---

## 3. Окружение (не нарушать)

| | Debian 13 (цель) | Ubuntu 26.04 (WSL) | MSYS2 CLANG64 |
|---|---|---|---|
| glibc | 2.41 | 2.43 | — |
| GCC/clang | GCC 14.2 | GCC 16 | clang |
| Qt | 6.8.2 | 6.10.2 | 6.x |
| GStreamer | 1.26.2 | 1.28.2 | 1.28.10 |

- Целевой API GStreamer — **1.26**; Qt минимум **6.8**; C++23, но libstdc++ 14. [Ф]
- Сборка под Debian — **только в контейнере** `debian13-build`. [Ф]
- Windows — только shell **CLANG64**. [Ф]
- `dav1ddec` под 1.26 — gst-plugins-rs 0.14.x. [З]
- VAAPI-плагин `va` в Debian 13 лежит в plugins-bad. [З]
- Копия на NTFS-mount `/mnt/t/GitHub/grogcr` из WSL. [Ф]

## 4. Сборка

    docker build -t debian13-build .
    ./build_client.sh          # → build-deb13-client-debug/Grogar
    ./build_server.sh          # → build-deb13-server-debug/GrogarServer
    ./build_win.sh             # → client/build-clang64/Grogar.exe (CLANG64)

Переключатели: `SANITIZE=0`, `BUILD_TYPE=RelWithDebInfo`, `JOBS`, `IMAGE`, `BUILD_DIR`.
По умолчанию Debug + ASan/UBSan, `-fno-sanitize-recover=undefined`,
`-D_GLIBCXX_ASSERTIONS=1`, lld, статический рантайм санитайзеров. [Ф]

Санитайзеры — **осознанный режим разработки**, не ошибка конфигурации.
Переход на Release запланирован. При переходе:
  - сохранить `-D_FORTIFY_SOURCE=2 -fstack-protector-strong -Wl,-z,relro,-z,now`;
  - рассмотреть `-fsanitize=undefined -fsanitize-trap=all`;
  - ASan меняет тайминги: гонки B12/B25/B30/B31 могут проявиться ТОЛЬКО в Release. [Ф]

Dockerfile: debian:13 + тулчейн; мост симлинков compiler-rt верен;
libdatachannel v0.25.0 отдельным слоем, статически, --recursive;
рантайм-плагинов GStreamer в образе НЕТ; WORKDIR /work. Пины плавающие — B36. [Ф]

server/CMakeLists.txt: OpenSSL REQUIRED до LibDataChannel — порядок верен.
Threads подключён. nlohmann через `-I ../third_party` (см. B40!).
Версия LibDataChannel в find_package не пинится; install/tests-таргетов нет. [Ф]

`qml6d3d11sink` в MSYS2 не упакован — tools/build_qt6d3d11_plugin.sh качает
tarball gst-plugins-bad под установленную версию core, собирает только
ext/qt6d3d11 (meson, auto_features=disabled, d3d11-wgc=disabled — отсюда и
отсутствие WGC в packaged-сборке), кладёт dll в third_party/qt6d3d11/,
CMake копирует в gst-plugins/ рядом с exe; client/main.cpp сканирует этот
каталог через gst_registry_scan_path. Замечания к скрипту — B38. [Ф]

Ключевые рантайм-пакеты Debian: gstreamer1.0-gl, gstreamer1.0-qt6,
gstreamer1.0-nice (без nicesrc/nicesink webrtcbin не выдаёт sink-пад),
plugins-ugly (x264enc, GPL), портал+бэкенд под окружение. [З]

---

## 5. Клиент — как устроен на самом деле

Предпросмотр: `источник → queue(leaky=downstream,3) → QML-приёмник`.
Сеть: `источник → [d3d11download] → videoconvert → [videoscale+capsfilter] →
encoder → parser → rtppay → webrtcbin`; приём строится по `pad-added`.
В сетевом режиме локального предпросмотра НЕТ — единственный вывод картинки
это приёмный тракт; если сигналинг не поднялся, пользователь не видит
ничего (B24). [Ф]

**Выбор декодировщика — по метаданным (encoding-name из caps приёмного пада),
не по локальному кодировщику.** Архитектурно верно; НЕ «чинить».
Единственная проблема — фолбэк на query_caps (B6). [Ф]

Проба доступности элементов — только до READY; отказ на PLAYING /
not-negotiated не ловится (B11). Фиксы входа кодировщика (I420 для x26x,
NV12+videoscale для MF) обоснованы. FEC выставляется до create-offer —
порядок верен. TCP-кандидаты фильтруются (обход лимита libjuice 30).
Приёмный pad блокируется BLOCK-probe до линковки. Опрос bus таймером
100 мс — осознанно (Qt на Windows без GLib). [Ф]

Сигналинг: QWebSocket + QJsonDocument, парсинг без исключений, мусор
игнорируется. Реконнекта/бекoff нет. `QWebSocket socket_` — ЗНАЧИМЫЙ член
SignalingClient (не указатель): уничтожение объекта уничтожает сокет и
добивает TCP — это делает фикс B24 «новый SignalingClient на пайплайн»
рабочим. `isConnected()` проверяет только ConnectedState и не используется
VideoPipeline (мёртвый API). close() асинхронен, повторный open сразу за
ним ломает соединение (B24, НАБЛЮДАЛОСЬ). [Ф]

### Точка входа и QML

Порядок инициализации КОРРЕКТЕН: QGuiApplication → gst_init → (Windows:
registry scan gst-plugins/, setGraphicsApi(D3D11); Linux: OpenGL) →
QQmlApplicationEngine → VideoSourceModel → VideoPipeline → context properties
→ loadFromModule("Grogar","Main"). Конструктор VideoPipeline пробует
sink-фабрику: загрузка плагина регистрирует QML-тип поверхности ДО загрузки
Main.qml — обязательно и соблюдено. setGraphicsApi до первого окна. [Ф]

Порядок разрушения: pipeline → sources → engine (обратный объявлению).
Следствия: (а) teardown пайплайна отрабатывает ДО разрушения QML-поверхности
— sink не держит висячий widget на выходе (B22 латентен); (б) контекстные
свойства умирают РАНЬШЕ движка — B37. Связка B37↔B22: чинить только вместе. [Ф]

Main.qml: VideoSurface — статический ребёнок Rectangle, в рантайме не
пересоздаётся; videoItem выставляется один раз в Component.onCompleted.
CheckBox onToggled / ComboBox onActivated — пользовательские, петель нет.
TextField onEditingFinished → setServerAddress → пересборка (B24).
«Стоп» enabled: active — во время pending недоступен (B39).
SourcePicker: кнопка «Обновить список» → sourceModel.refresh() — триггер B28.
VideoSurfaceGL/D3D11.qml — тонкие обёртки над GstGLQt6VideoItem /
GstD3D11Qt6VideoItem; CMake configure_file подставляет платформенную как
VideoSurface.qml (QT_RESOURCE_ALIAS). [Ф]

Диагностика: если плагин поверхности отсутствует, QML-импорт падает раньше,
чем setError конструктора VideoPipeline станет видим — main возвращает −1,
пользователь видит только ошибку QML в stderr. [Ф]

Windows-захват окна: GrogarWgcHelper.exe (WGC free-threaded pool) →
appsrc(leaky) → d3d11ipcsink → d3d11ipcsrc клиента. Копия GPU→GPU.
Watchdog на смерть родителя подтверждён. Клиент штатно убивает хелпер kill().
Готовность — строка READY в stdout. [Ф]

Linux-портал: ScreenCastPortal ведёт CreateSession → SelectSources → Start →
OpenPipeWireRemote через QtDBus. Путь Request предсказывается по handle_token.
Двойная сигнатура слота — осознанный хак под версии Qt. Владение fd: три dup,
каждый владелец закрывает свой, двойного close нет; утечка-вместо-double-close
осознанна. [Ф]

X11-ветка: ximagesrc всего рута + videocrop; poll 250 мс; короткоживущее
xcb-соединение на вызов. X11Capture.h — чистый value-API без состояния и
владения, потокобезопасность тривиальна. Все reply проверяются на null.
Клампинг уехавших за экран окон ВЕРЕН. Изоляции окна нет (B20). [Ф]

VideoSourceModel: камеры GstDeviceMonitor, дедуп по имени с предпочтением MF;
Windows — EnumDisplayMonitors/EnumWindows (свёрнутые не фильтруются, B33);
X11 — _NET_CLIENT_LIST с фильтрами. `Entry` (в .h) НЕ содержит поля стабильной
идентичности — только name/kind/device/monitorHandle/portalTypes/x11Region/
x11WindowId/windowHandle. Фикс B28 требует ДОБАВИТЬ ключ, а не переставить
логику. refresh() — Q_INVOKABLE, перестраивает строки (B28). Автообновления
списка нет (B42). [Ф]

## 6. Сервер — как устроен на самом деле

Сигналинг: встроенный rtc::WebSocketServer, JSON. offer/candidate от клиента,
answer/candidate/error от сервера. json::parse в try/catch, типы проверяются.
**Повторный offer на той же сессии игнорируется** (`if (closed_ || pc_) return;`)
— переиспользование WS клиентом невозможно без правки сервера (фикс B24).
mlineIndex от клиента игнорируется, используется mid (B26). [Ф]

Answer — через rtc::Description API, не строковый surgery. Копирует
format/clockRate/fmtps/rtcpFbs, НЕ копирует extmap; один video m-line.
Фильтр nack не режет "nack pli" (B5). [Ф]

RTP: копия пакета, подмена SSRC, seq/ts сохраняются; RED/ULPFEC прозрачно.
Две копии каждого пакета + write-only кэш GOP (B4). RTCP: PLI/FIR → PLI
отправителю, троттлинг 250 мс; первый RTP тоже вызывает PLI. [Ф]

Сессия: enable_shared_from_this, колбэки через weak.lock(). close() свапает
track_/pc_ под локом, закрывает СНАРУЖИ лока. Деструктор не объявлен —
pc_ может уничтожаться на потоке библиотеки (B25). Внутри ~EchoSession
weak.lock() уже пуст → колбэки ~PeerConnection инертны, поэтому
sessions.clear() под локом в main сегодня не дедлочится. [Ф]

ICE: порты 50000–50100, --announce-ip. Аргументы через atoi без валидации (B10).
При остановке close() сессиям не зовётся (B27). [Ф]

---

## 7. Что проверено на железе, а что нет

Проверено: Windows — предпросмотр камеры, захват окна через WGC,
эхо HEVC (NVENC). Debian 13 — эхо H.264 (vah264enc→vah264dec).
Сквозной сигналинг→ICE→DTLS-SRTP→RTP→FEC→декод→рендер.
MSYS2 через gst-launch: x264enc→avdec_h264, nvd3d11h265enc→d3d11h265dec,
svtav1enc→dav1ddec. [З]

Наблюдено пользователем: B24 (перевыбор источника в сетевом режиме рвёт
соединение, неконсистентно). [Ф]

НЕ проверено: Linux-захват через портал в живой сессии; ветка X11Capture;
медиатракт в WSL (принципиально не годится); multi-party (его нет);
приём HEVC/AV1 на Linux (зависит от GPU); программный декодер →
qml6d3d11sink (B23); WGC → MF-кодировщик (framerate 0/1);
graceful-teardown хелпера (обычно kill); **сборка сервера из свежего клона**
(B40 — зависит от того, отслеживается ли json.hpp); бенчмарки. [Ф/З/П]

---

## 8. Реестр находок

Приоритет: P1 — чинить сейчас, P2 — до этапа 2, P3 — гигиена.

### Корректность

**B1 [Ф] P1 — HEVC AP: неверное смещение.**
`Rtp.cpp`, `h265Keyframe`, ветка `nal == 48`: `size_t pos = 1` → должно быть `2`
(PayloadHdr H.265 = 2 байта). Ветка FU ниже верно использует payload[2].
Ключевые кадры внутри AP не детектируются → кэш GOP без границ.

**B2 [Ф] P1 — GopCache промоутит огрызок.**
Пакеты до первого IDR при первом ключевом кадре становятся completed_ —
«завершённый GOP» может быть недекодируемым. Фикс: флаг started_.

**B3 [Ф] P1 — GopCache затирает годный кэш.**
completed_ = move(current_) безусловно; после переполнения current_ пуст →
годный completed_ уничтожен. Фикс: промоутить только !overflow_ && !empty().
Счётчика байтов completed_ нет; lastGopPackets() — мёртвый API.

**B5 [Ф] P1 — фильтр NACK неэффективен.**
"nack pli" проходит фильтр `fb != "nack"` и по RFC 4585 подразумевает
generic NACK. Фикс: "nack" выкинуть, "nack pli" → "pli".

**B6 [Ф] P1 — выбор кодека на приёме может угадывать.**
Фолбэк gst_pad_query_caps возвращает нефиксированные caps; структура 0 —
произвольный кодек; функция возвращает true и залипает. Делает мёртвым
путь notify::caps. Фикс: только get_current_caps, нет caps → return false.

**B24 [Ф] P1 — перевыбор источника в сетевом режиме рвёт сигналинг (НАБЛЮДАЛОСЬ).**
teardown → socket_.close() асинхронен (ClosingState до close-ack);
select → startWithSource синхронно → open() на не-Unconnected сокете
не открывает соединение. Ветка ошибки: signalingClosing_ уже сброшен →
errorOccurred → setError+teardown. Ветка тихого отказа: вечный pending
без offer, active=true, ошибки нет — чёрный экран. Почему плавает:
close-ack должен успеть обработаться между close() и open(). Портал
(диалог, секунды) и WGC (асинхронный старт) дают время → обычно работает;
камера/X11 — open в той же итерации event loop → падает всегда; первое
включение режима работает (сокет не открывался). Также задевает
setServerAddress/setEncoderChoice и быстрое выкл→вкл режима.
Детерминированный репро (ПРОВЕРИТЬ): Windows, камера, «Через сервер»,
дождаться видео, переключить камеру → отказ каждый раз.
Фикс сейчас (подтверждён реализуемым: socket_ — значимый член):
новый SignalingClient на каждый пайплайн — старому disconnect(this) +
close() + deleteLater(); сервер почистит сессию через onClosed/onError.
Альтернатива: отложить open до сигнала disconnected (он уже есть) +
таймаут-фолбэк. Переиспользовать одно WS НЕЛЬЗЯ без правки сервера:
handleOffer игнорирует повторный offer — это этап 2 (сигналинг v2).

**B15 [Ф] P2 — clientSsrc_ защёлкивается и не проверяется.**
Первый пакет задаёт SSRC навсегда; другие SSRC форвардятся и попадают
в кэш, PLI целится в старый SSRC.

**B16 [Ф] P2 — red/ulpfec матчатся регистрозависимо.**
Клиент с "RED" → redPt_ не задан → unwrapRed выключен → детект по мусору.

**B28 [Ф] P2 — устаревшая идентичность источника (приватность). ТРИГГЕР ПОДТВЕРЖДЁН.**
SourcePicker.qml: «Обновить список» → sourceModel.refresh() перестраивает
строки. VideoPipeline перезапускает select(currentRow_) при смене режима/
адреса/кодировщика. Репро: выбрать окно (строка N) → стрим → открыть пикер →
«Обновить список» → закрыть Escape → переключить «Через сервер» → select(N)
разрешается против НОВОГО списка → молчаливый захват ДРУГОГО окна.
benign-ветка: N вне диапазона → «Не удалось создать источник».
Плюс HWND/HMONITOR переиспользуются ОС. В Entry НЕТ поля идентичности —
фикс требует добавить стабильный ключ (device path/id, HWND+заголовок,
monitor deviceName, portal types), искать строку по нему при перезапуске;
не найдено — fail closed с ошибкой, не угадывать.

**B18 [Ф] P3 — полнота детекта IRAP.**
H.265: нет BLA 16–18. H.264: нет STAP-B/MTAP/FU-B (webrtcbin их не
производит — задокументировать). AV1: бит N — «начало coded video
sequence», не «ключевой кадр»; надёжнее разбор OBU.

**B17 [Ф] P3 — serverSsrc_ не сверяется с clientSsrc_.** Коллизия 1/2^32. Guard.

### Конкурентность и время жизни

**B37 [Ф] P2 — контекстные свойства умирают раньше движка (client/main.cpp).**
engine объявлен ДО sources/pipeline → уничтожается ПОСЛЕ них. QQmlContext
не отслеживает время жизни. Сегодня не падает (биндинги при разрушении не
перевычисляются), но любой Component.onDestruction / exit-анимация /
Loader → UAF на выходе.
ФИКС ТОЛЬКО В СВЯЗКЕ С B22: (1) connect(&app, &QGuiApplication::aboutToQuit,
[&]{ pipeline.stop(); }); (2) объявить engine ПОСЛЕ pipeline.
Наивная перестановка без (1) активирует B22. stop() идемпотентен.

**B7 [Ф] P2 — вызовы в libdatachannel под немьютексом.**
Конкретный синхронный путь до дедлока не найден. Опасность на будущее:
любой новый колбэк под mutex_ → дедлок. recursive_mutex НЕ решение —
превратит дедлок в UAF (close() уничтожит pc_ внутри его метода).
Инвариант: «под mutex_ не звать код, который берёт mutex_».

**B12 [Ф/П] P1 — гонка на receiveProbeId_/receiveProbePad_.**
Сырые поля без синхронизации: пишутся из потокового потока (onPadAdded),
читаются/обнуляются из main-thread (teardown/clearReceiveProbe).
Probe, добавленный после очистки → висячий receiveProbePad_ →
gst_pad_remove_probe по освобождённому паду. Кандидат на источник
refcount-критикалов. Фикс: все манипуляции через queued-вызов в
main-thread либо атомик + generation counter.

**B13 [П] P1 — подозреваемый двойной unref (Linux), главный кандидат.**
createOutput: g_object_set(output,"sink",sink) + gst_object_unref(sink).
Если glsinkbin потребляет floating без своей ссылки — unref убивает
элемент, критикал всплывает при teardown бина: совпадает с известным
из README симптомом. Проверить: GST_DEBUG=GST_REFCOUNTING:5
G_DEBUG=fatal-criticals, либо gstglsinkbin.c установленной версии.
Безопасный фикс: gst_object_ref_sink(sink) сразу после создания.

**B22 [Ф] P3 — сырой указатель на QQuickItem в sink (ЛАТЕНТНЫЙ).**
videoItem_ — QPointer, sink хранит widget сырым. Текущий QML защищён:
surface статический; на выходе pipeline разрушается раньше engine.
Станет реальным на этапе 2 (сетка поверхностей / Loader / смена surface
при живом пайплайне; setVideoItem пересборку не делает). Фикс тогда:
destroyed → teardown или widget=nullptr; см. связку B37↔B22.

**B25 [П] P2 — уничтожение PeerConnection на потоке библиотеки.**
Последний shared_ptr отпускается в колбэке → ~PeerConnection на потоке
libdatachannel (возможен self-join). Страховка: отложенное уничтожение
в main-thread. Стресс connect/disconnect в Release и ASan.
Колбэки из ~EchoSession инертны (weak.lock() пуст) — UAF через них нет.

**B30 [П] P3 — WgcHelper watchdog: quit-before-run.**
watchParent может звать g_main_loop_quit ДО g_main_loop_run: GLib теряет
такой quit → хелпер-зомби с живым захватом. Фикс: флаг остановки +
проверка перед run, либо запуск watchdog из idle-колбэка работающего loop.

**B31 [П] P3 — WgcHelper teardown: Close под мьютексом Invoke.**
main под capture.mutex зовёт session/framePool Close и remove_FrameArrived;
free-threaded Invoke берёт тот же mutex. Если Close дренирует колбэки —
дедлок; если нет — Invoke может пережить стек Capture (UAF на выходе).
Латентно: штатно клиент убивает хелпер kill(). Фикс: remove+Close ВНЕ
мьютекса, затем под мьютексом чистить GStreamer.

**B32 [Ф] P3 — ScreenCastPortal: защита от устаревших ответов только по Step.**
Быстрый cancel→start может привести новую сессию в тот же Step до прихода
старого ответа openRemote → старый fd/node принимаются как новые.
Фикс: монотонный generation counter, захватывать в watcher.

**B8 [Ф] P3 — порядок уничтожения в server/main.cpp.**
server объявлен раньше mutex/sessions/nextId; лямбда onClient по [&].
Конкретный путь до висячих ссылок не подтверждён; sessions.clear() под
локом сегодня безопасен. Гигиена: состояние ДО server; clear → swap под
локом + очистка снаружи.

Инварианты, подтверждённые кодом (НЕ ломать):
- close() звать только удерживая сильную ссылку; все пути держат self. [Ф]
- Своп track_/pc_ под локом против onTrackMessage — гонки нет. [Ф]
- GopCache потокобезопасен только под мьютексом владельца (задокументировано). [Ф]
- WgcHelper: watchdog join до разрушения стека Capture; appsrc leaky →
  push под мьютексом не блокируется. [Ф]
- Порядок инициализации client/main.cpp — верен. [Ф]
- VideoPipeline разрушается раньше VideoSourceModel → sources_ не висит. [Ф]

### Ресурсы и производительность

**B4 [Ф] P1 — бюджет памяти ×2, двойная копия пакета, write-only кэш.**
До 32 МиБ на сессию (current_ + completed_), две копии каждого пакета,
lastGopPackets() не зовётся. Прямо против цели «дешёвый VPS».
Фикс: переписывать SSRC в data и слать его; кэш включать с подписчиками;
глобальный бюджет на процесс.

**B9 [Ф] P1 — нет никаких лимитов.**
Сессии/размер сообщения/частота offer/idle — без ограничений; WS без
offer живёт вечно; printf на каждый ключевой кадр + LogLevel::Info →
лог-флуд. Диапазон портов ограничивает ~101 PC, но не WS.

**B21 [Ф] P2 — дорогая проба кодировщиков на старте.**
~17 элементов до READY (инициализация NVENC/QSV/MF, будит dGPU),
затем повтор в createServerStages. Кэшировать, пробовать лениво.

**B14 [Ф] P3 — утечка caps в диагностике линковки.**
gst_pad_template_get_caps — transfer full, оригинал не unref'ится.

**B34 [Ф] P3 — WgcHelper: утечки floating-ссылок на error-путях.**
appsrc/sink/pipeline не unref'ятся при ранних return false в startCapture.

### Отказоустойчивость

**B11 [Ф] P1 — нет runtime-фолбэка декодера.**
READY-проба не ловит отказ на PLAYING/not-negotiated → teardown всего
пайплайна без перебора следующего декодера.

**B23 [П] P2 — программный декодер → qml6d3d11sink.**
I420 в системной памяти может не приниматься → not-negotiated.
Добавить videoconvert/d3d11upload. Проверить gst-inspect-1.0 qml6d3d11sink.
Рядом: WGC → MF-кодировщик не проверен (framerate 0/1).

**B10 [Ф] P2 — аргументы и старт сервера.**
atoi без валидации; --announce-ip не проверяется; бросок конструктора
WebSocketServer (порт занят) → terminate без сообщения. try/catch +
from_chars + диапазон.

**B29 [Ф] P3 — WgcHelper не детектирует закрытие окна.**
IGraphicsCaptureItem::add_Closed не подписан: кадры просто перестают
идти, хелпер живёт. Единственный детектор — клиентский IsWindow-poll
(не ловит переиспользование HWND, см. B28). Фикс: Closed → quit loop.

**B33 [Ф] P3 — Windows-список включает свёрнутые окна.**
IsWindowVisible true для свёрнутых; IsIconic не проверяется; геометрия
не проверяется (X11-ветка фильтрует hidden и пустой rect).

**B35 [П] P3 — READY может расколоться по чанкам stdout.**
onWgcReady ищет "READY" в каждом чанке; фрагментация pipe → вечный
pending. Фикс: буфер до '\n'.

**B39 [Ф] P3 — «Стоп» недоступен во время pending.**
Main.qml: enabled: videoPipeline.active. Фикс: enabled: active || pending.

**B42 [Ф] P3 — нет автообновления списка устройств.**
GstDeviceMonitor запущен в конструкторе VideoSourceModel, но сигналы
device-added/device-removed (bus монитора) не используются; список
обновляется только кнопкой «Обновить список». Камеру, подключённую после
старта, пользователь не увидит без ручного refresh — а refresh взводит
B28. Фикс: слушать bus монитора → refresh + пересопоставление по
стабильному ключу (после фикса B28).

**B26 [Ф] P3 — mlineIndex не валидируется; асимметрия протокола.**
Клиент toInt→uint без проверки; сервер использует mid. Clamp + контракт.

**B27 [Ф] P3 — нет graceful shutdown сервера.**
close() сессиям не зовётся; клиенты видят обрыв DTLS без close_notify.

### Безопасность и приватность

Модель угроз: медиа через DTLS-SRTP → аутентифицировано в рамках сессии.
Атакующий — подключившийся клиент. Разбор RTP проверен на границы, OOB нет.

**B19 [Ф/П] P2 — WGC named pipe: предсказуемое имя, ACL не контролируется.**
Имя grogar-wgc-<pid>-<counter> (counter с 1 каждый запуск). Pipe создаёт
d3d11ipcsink; ACL через свойства не задаётся. Угроза того же пользователя:
squatting — занять имя первым и подсунуть клиенту свои кадры (спуфинг),
либо подключиться и читать чужой захват. Фикс: случайный nonce (QUuid)
в имени; ACL — если элемент позволит; иначе документировать границу.

**B20 [Ф/П] P3 — X11: захват всего рута, изоляции окна нет.**
Перекрывающие окна попадают в кадр — ограничение X11, не баг реализации.
Клампинг уехавших за экран окон ВЕРЕН (не чинить). Остаётся риск
mixed-DPI: x11RootSize_ от primary DPR, регионы — per-screen DPR [П].

**B28** (см. выше) — приватность: захват не того источника после refresh.

Периметр (известно, не баг): ws:// без TLS/аутентификации; DTLS-fingerprint
по неаутентифицированному каналу → MITM медиаплеча возможен; публичный
dev-адрес зашит в клиент; E2EE нет; сервер всегда 0.0.0.0. [Ф/З]

**[П] P3 — глубокое JSON-вложение.** Парсер nlohmann итеративный, но
деструктор DOM рекурсивный. Ограничить размер сообщения.

**[Ф] P3 — контракт Rtp.h.** payloadType/ssrc/setSsrc без внутренних проверок
размера; предусловие (>= kHeaderSize) держится на вызывающем. Задокументировать
или assert. Версия RTP (V=2) не проверяется.

### Гигиена репозитория и сборки

**B40 [Ф] P1/P3 — .gitignore: `third_party/` съедает вендоренный json.hpp.**
Правило `third_party/` игнорирует каталог целиком, включая
third_party/nlohmann/json.hpp, который нужен для сборки сервера
(server/CMakeLists.txt: -I ../third_party; EchoSession.cpp: #include
<nlohmann/json.hpp>). Если файл НЕ отслеживается — свежий клон не собирает
сервер (P1). Если уже отслеживается — .gitignore его не разтрекивает,
поломки нет, но правило остаётся миной (P3).
ПРОВЕРИТЬ: `git ls-files third_party/` — пусто значит P1.
Фикс (простая негация НЕ работает: нельзя ре-включить файл, если исключён
родительский каталог):
    third_party/*
    !third_party/nlohmann/
    third_party/nlohmann/*
    !third_party/nlohmann/json.hpp
Рядом: `*.dll`/`*.a`/`*.so` проигнорируют любой будущий вендоренный
prebuilt — та же ловушка.

**B41 [Ф] P1 — .gitignore игнорирует сам AGENTS.md.**
Последняя строка .gitignore — `AGENTS.md`. Файл не попадёт в репозиторий:
на другой машине, в свежем клоне и в CI агент его не увидит, что противоречит
назначению файла. Фикс: убрать строку `AGENTS.md` (или git add -f, но правило
продолжит мешать). `.qwen/` игнорировать правильно — локальное состояние
агента; если понадобится общий .qwen/settings.json — исключение через
`.qwen/*` + `!.qwen/settings.json`.
Имя файла: контекстный файл Qwen Code по умолчанию QWEN.md (настройка
context.fileName); поддержка AGENTS.md как дефолтного имени добавлена
в PR #2018 (закрыт 2026-03-02). На версии старее — обновить либо положить
рядом QWEN.md с одной строкой `@AGENTS.md`.

**B36 [Ф] P3 — Dockerfile: плавающие пины, тихий отказ glob.**
debian:13 без digest; libdatachannel — тег, не commit; мост compiler-rt
при смене раскладки пакета молча создаст битый симлинк (glob без nullglob).
Фикс: digest/commit-пины, nullglob + проверка результата. Рядом:
find_package(LibDataChannel) без версии.

**B38 [Ф/П] P3 — build_qt6d3d11_plugin.sh: целостность и опции.**
Tarball качается по HTTPS без проверки sha256 (у upstream есть .sha256sum).
Оба имени -Dd3d11-hlsl-precompile и -Dd3d-hlsl-precompile: сверить с
meson_options.txt 1.28.10; устаревшее имя уронит setup — но только на свежем
клоне (при наличии build.ninja конфигурация пропускается, правки требуют
--wipe). Плагин должен совпадать по ABI с установленным GStreamer: после
pacman -Syu с бампом пересобрать. Распространение libgstqt6d3d11.dll —
LGPL-обязательства.

**Проверенное покрытие .gitignore (НЕ ломать):** `*build-*` закрывает
build-deb13-client-debug/, build-deb13-server-debug/, client/build-clang64/
и часть логов; `*.log` — остальные логи; `third_party/` — исходники
GStreamer и tar.xz; `*.dll` — собранный плагин; compile_commands.json,
CMakeCache.txt, CMakeFiles/, *.ninja — явно. Ни один исходник, QML,
Dockerfile, CMakeLists.txt или скрипт не игнорируется (проверено по дереву).
Осторожно с широкими правилами: `*build-*` проигнорирует любой будущий путь
с «build-» в имени компонента (например docs/build-guide.md), `tags` — любой
файл с именем tags. [Ф]

README дрейфует: в разделе структуры не упомянуты X11Capture.* и WgcHelper.cpp.
file(GLOB ...) в client/CMakeLists.txt может подхватить плагин под другую
версию GStreamer (ABI). [Ф/П]

### Осознанные обходы (НЕ «чинить», перепроверять при обновлении зависимостей)

- Отдельный WGC-процесс: в MSYS2-сборке нет capture-api/window-handle
  (скрипт плагина явно -Dd3d11-wgc=disabled).
- Ручной портал через QtDBus: GStreamer 1.26 не умеет ScreenCast.
- Двойная сигнатура слота портала (QVariantMap / QMap<QString,QVariant>).
- Фильтр TCP-кандидатов: лимит libjuice 30 удалённых кандидатов.
- Опрос bus таймером вместо bus watch: Qt на Windows без GLib.
- leaky-очереди: живой источник без очереди даёт warning о буферизации.
- Утечка fd вместо double-close (pipewiresrc, версия PipeWire).
- Мост симлинков compiler-rt в Dockerfile (раскладка пакета Debian).
- Короткоживущее xcb-соединение на вызов (локальный сокет, дёшево).
- setGraphicsApi форсирован (D3D11/OpenGL) под конкретный qml-sink.

### Что проверено и признано корректным (НЕ трогать)

- rtp::payload(): CSRC/extension/padding — границы валидированы, OOB нет. [Ф]
- rtp::unwrapRed: заголовки RFC 2198, длина блока, границы — верно. [Ф]
- h264Keyframe STAP-A/FU-A и h265Keyframe FU — смещения верны. [Ф]
- isRtcp (полный байт 200–207), handleRtcp (шаг ≥4), конструкция PLI — верно. [Ф]
- Выбор декодера по encoding-name; порядок FEC→create-offer; фильтр TCP
  по fields[2]; владение GstSDPMessage в handleAnswer — верно. [Ф]
- Баланс ссылок приёмного пада (кроме гонки B12); webrtc_ принадлежит бину;
  queued-вызовы отменяются при уничтожении контекстного QObject. [Ф]
- SignalingClient: QJsonDocument не бросает, мусор игнорируется. [Ф]
- Цепочка fd портала: три dup, двойного close нет. [Ф]
- applyX11Crop: клампинг частично уехавших окон верен. [Ф]
- X11Capture: все reply на null; translate_coordinates корректен;
  value-API без состояния — потокобезопасность тривиальна. [Ф]
- VideoSourceModel: баланс ссылок GstDevice сходится; дедуп камер верен;
  фильтры EnumWindows корректны; роли совпадают с required properties QML. [Ф]
- refresh() во время стрима не портит работающий источник: элемент создан
  из устройства и владеет своей конфигурацией, unref GstDevice безопасен. [П]
- WgcHelper: CopyResource только при совпадении размеров; COM-рефкаунтинг
  FrameArrivedHandler верен; onBusMessage не unref'ит message — верно. [Ф]
- ScreenCastPortal: предсказание пути Request по спеке; close() идемпотентен. [Ф]
- client/main.cpp: порядок инициализации — верен. [Ф]
- Main.qml: onToggled/onActivated без петель; surface статический;
  порядок разрушения pipeline-до-engine защищает sink на выходе. [Ф]
- server/CMakeLists.txt: OpenSSL до LibDataChannel — верно. [Ф]
- ~EchoSession: колбэки инертны — clear() под локом безопасен. [Ф]

---

## 9. Как проверять находки

    # B40 — отслеживается ли вендоренный json.hpp (пусто = свежий клон не соберётся)
    git ls-files third_party/
    git check-ignore -v third_party/nlohmann/json.hpp AGENTS.md
    git status --ignored --short

    # refcount-критикалы (B13, B12) — главный подозреваемый B13
    GST_DEBUG=GST_REFCOUNTING:5 G_DEBUG=fatal-criticals ./build-deb13-client-debug/Grogar

    # B24 — детерминированный репро: Windows, камера, «Через сервер»,
    # дождаться видео, переключить камеру → ожидать отказ каждый раз.
    # В логе «Сигналинг: подключаемся к …» без «Сигналинг: соединён с …».

    # B28 — репро: выбрать окно → стрим → пикер → «Обновить список» →
    # закрыть Escape → переключить «Через сервер» → наблюдать, какое
    # окно реально захватывается (ожидать не то, что выбрано).

    # B23: gst-inspect-1.0 qml6d3d11sink (шаблон sink-caps)
    # B25/B30/B31: стресс connect/disconnect и старт/стоп захвата,
    # обязательно и в Release: SANITIZE=0 BUILD_TYPE=RelWithDebInfo
    # B37: добавить в QML Component.onDestruction с обращением к
    # videoPipeline → ожидать UAF на выходе (под ASan)

Юнит-тесты, которых нет и которые закрывают B1/B2/B3/B18:
`Rtp` (синтетические RTP: H.264 single/STAP-A/FU-A, H.265 single/AP/FU,
AV1 N=1/0, RED 1–2 блока, padding/CSRC/extension, усечённые пакеты)
и `GopCache` (первый GOP до IDR, переполнение, два ключевых подряд, бюджет).
Тестового таргета в server/CMakeLists.txt нет — добавить вместе с тестами.

---

## 10. Roadmap

Этап 0 (гигиена, минуты): B41 (снять ignore с AGENTS.md), B40 (исключить
json.hpp из ignore), закоммитить .gitignore + AGENTS.md.

Этап 1 — надёжность одиночного тракта: B1–B6, B11–B13, B24, B37; NACK/RTX
(история пакетов на SSRC, вернуть nack и RTX PT в answer); оценка полосы
и адаптация битрейта (без gst-plugins-rs); агрегация PLI/FIR; замер
glass-to-glass и тюнинг latency; юнит-тесты.
Рекомендуемый порядок починки: B13 → B12 → B24 → B1/B2/B3 → B5/B6 →
B4/B9/B11 → B37 (в связке с B22).
Этап 2 — комнаты и стримы: сигналинг v2 (версионированный JSON, повторный
offer / переиспользование WS), реестр комнат, один PC на клиента,
per-leg SSRC/PT/RTCP, быстрый старт из GOP-кэша, simulcast, сетка видео
(здесь оживает B22 — несколько поверхностей).
Этап 3 — аудио: Opus, webrtcdsp + webrtcechoprobe (громкость ДО echoprobe),
per-user mute/deafen, VAD.
Этап 4 — чаты и постоянство: история, диск/S3, аккаунты, wss, токены, presence.
Этап 5 — платформы и продакшн: TURN (coturn), портал на Debian, Android,
E2EE, UI, упаковка/CI, бенчмарк VPS.

Открытые вопросы: формат хранения картинок; схема simulcast.
Лицензия проекта не выбрана; x264 — GPL (обязательства при распространении).
BSD-альтернатива фолбэка — openh264. Распространяемый libgstqt6d3d11.dll —
LGPL (обеспечить доступ к исходникам плагина).

## 11. Правила для агента

- Не поднимать потолки Qt 6.8 / GStreamer 1.26, не тащить libwebrtc/браузер.
- Изменения под Debian проверять сборкой **в контейнере**, не на хосте WSL.
- Комментарии, README, сообщения — на русском, в стиле существующих файлов.
- Не добавлять GPL-зависимости в распространяемый бинарник без явного решения.
- Не добавлять файлы в third_party/, не проверив .gitignore (B40): каталог
  игнорируется, вендоренные исходники нужно ре-включать явно.
- Протокол расширять обратносовместимо; помнить: сервер игнорирует повторный
  offer на той же сессии (фиксы B24 это учитывать).
- Не выдавать «проверено» без прогона на железе: WSL и контейнер медиатракт
  не проверяют.
- Перед «исправлением» сверяться со списками «признано корректным» и
  «осознанные обходы» в §8 — там то, что ломать не надо.
- Порядок объявления в client/main.cpp менять ТОЛЬКО по связке B37↔B22
  (aboutToQuit → stop() + engine после pipeline), не по отдельности.
- Обновлять §7, §8 и дату/ревизию в шапке по мере закрытия пунктов.