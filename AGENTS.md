AGENTS.md — снимок состояния репозитория Grogar
Дата снимка: 2026-12-30 (ревизия 7).
Ревизия 7: этап 1 частично закрыт НА ЖЕЛЕЗЕ (Windows MSYS2 + Debian 13).
Закрыты: B1, B2, B3, B5, B6, B12, B13, B24, B39, B40, B41, B44, B45.
Новое: настройки разрешения/битрейта в UI (без хардкода), автобитрейт-эвристика,
NACK-ответчик на сервере + do-nack на клиенте, диагностика отказа запуска.
Открыт B43 (P1): Linux-портал + фиксированное разрешение → pipewiresrc EINVAL.
Две гипотезы фикса B43 ОПРОВЕРГНУТЫ на железе — см. запись, не повторять.
Копии файлов в чате/базе знаний — снимок ревизии 6; рабочее дерево содержит
патчи ревизии 7. При правках сверяться с реальным файлом на диске.
Артефакты вставки (побитые переносы `<atomic >`, `& &`, `std::shared_ptr[...]`)
— артефакт копирования, не компилируется; выводы по ним относятся к
предполагаемому исходнику.
Метки достоверности:
[Ф] — подтверждено чтением кода/файлов или прогоном на железе.
[З] — заявлено в README, кодом не подтверждено.
[П] — гипотеза, требует проверки. НЕ считать истиной.
Git: названия коммитов неинформативны; канонический документ состояния — этот
файл. Обновлять после каждого закрытого пункта; менять дату и ревизию в шапке.
Баги имеют ID (B1…B45) — ссылаться на них в коммитах и задачах.

1. Что это
Self-hosted мессенджер (цель — аналог Discord): постоянные чаты, голос, видео.
Нативные клиенты, браузера нет сознательно (снимает ограничения на кодеки,
не нужен libwebrtc).
Стадия: прототип видеотракта с настройками качества. Сквозной эхо-путь: захват →
кодек → RTP → сервер → RTP → декод → QML. Комнат, подписчиков, аудио, чатов,
аккаунтов, TLS нет. Восстановление потерь: generic NACK (тот же SSRC) + RED/ULPFEC;
отдельного RTX-потока нет сознательно.
Цель по железу — дешёвый VPS за счёт форвардинга RTP без транскодирования.
Бенчмарков нет; см. B4 — текущая реализация цели противоречит. [Ф]

2. Размеры (wc -l, снимок ревизии 6 — после патчей ревизии 7 VideoPipeline.{h,cpp}
и Main.qml выросли; пересчитать wc -l при следующем аудите)
client/*.cpp  2827   client/*.h  335   → 3162
server/*.cpp   645   server/*.h  118   →  763
VideoPipeline.cpp 1368+ (god-object: захват + кодеки + сигналинг + webrtcbin +
платформенные ветки + teardown + настройки качества). Распилить до этапа 2. [Ф]

3. Окружение (не нарушать)
|  |Debian 13 (цель)|Ubuntu 26.04 (WSL)|MSYS2 CLANG64|
| glibc|2.41|2.43|—|
| GCC/clang|GCC 14.2|GCC 16|clang|
| Qt|6.8.2|6.10.2|6.x|
| GStreamer|1.26.2|1.28.2|1.28.10|
Целевой API GStreamer — 1.26; Qt минимум 6.8; C++23, но libstdc++ 14. [Ф]
Сборка под Debian — только в контейнере debian13-build. Windows — только shell
CLANG64 (bash, НЕ PowerShell: `$env:` не работает, env через `VAR=… ./exe`). [Ф]
`dav1ddec` под 1.26 — gst-plugins-rs 0.14.x. [З]
VAAPI-плагин `va` в Debian 13 лежит в plugins-bad. [З]
Копия на NTFS-mount /mnt/t/GitHub/grogcr из WSL. [Ф]

4. Сборка
docker build -t debian13-build .
./build_client.sh          # → build-deb13-client-debug/Grogar
./build_server.sh          # → build-deb13-server-debug/GrogarServer
./build_win.sh             # → client/build-clang64/Grogar.exe (CLANG64)
Переключатели: SANITIZE=0, BUILD_TYPE=RelWithDebInfo, JOBS, IMAGE, BUILD_DIR.
По умолчанию Debug + ASan/UBSan, -fno-sanitize-recover=undefined,
-D_GLIBCXX_ASSERTIONS=1, lld, статический рантайм санитайзеров. [Ф]
Санитайзеры — осознанный режим разработки. ASan меняет тайминги: гонки
B25/B30/B31 могут проявиться ТОЛЬКО в Release. [Ф]
Известный шум LSan на выходе: утечки fontconfig/glib (~144 КБ, 3506 аллокаций) —
третьи библиотеки, НЕ код проекта и не B37. Отчёт без символизатора читаем:
ASAN_OPTIONS=symbolize=0. [Ф]
Dockerfile: debian:13 + тулчейн; мост симлинков compiler-rt верен;
libdatachannel v0.25.0 отдельным слоем, статически, --recursive;
рантайм-плагинов GStreamer в образе НЕТ; WORKDIR /work. Пины плавающие — B36. [Ф]
server/CMakeLists.txt: OpenSSL REQUIRED до LibDataChannel — порядок верен.
nlohmann через -I ../third_party (B40 закрыт: json.hpp ре-включён в .gitignore).
Версия LibDataChannel в find_package не пинится; install/tests-таргетов нет. [Ф]
qml6d3d11sink в MSYS2 не упакован — tools/build_qt6d3d11_plugin.sh качает
tarball gst-plugins-bad под установленную версию core, собирает только
ext/qt6d3d11 (meson, auto_features=disabled, d3d11-wgc=disabled), кладёт dll
в third_party/qt6d3d11/, CMake копирует в gst-plugins/ рядом с exe;
client/main.cpp сканирует каталог через gst_registry_scan_path. Замечания — B38. [Ф]
Ключевые рантайм-пакеты Debian: gstreamer1.0-gl, gstreamer1.0-qt6,
gstreamer1.0-nice (без nicesrc/nicesink webrtcbin не выдаёт sink-пад),
plugins-ugly (x264enc, GPL), портал+бэкенд под окружение. [З]

5. Клиент — как устроен на самом деле (ревизия 7)
Предпросмотр: источник → queue(leaky=downstream,3) → QML-приёмник.
Сеть: источник → [d3d11download] → [sys-caps] → videoconvert →
[videoscale(add-borders) + capsfilter(формат+размер)] → encoder → parser →
rtppay → webrtcbin; приём строится по pad-added.
sys-caps (video/x-raw без memory-фич, сразу после источника) — добавлен при
диагностике B43, B43 НЕ лечит; оставлен, кандидат на удаление после диагноза.
В сетевом режиме локального предпросмотра НЕТ — единственный вывод картинки
это приёмный тракт. [Ф]
Настройки (Q_PROPERTY, пересоздание пайплайна при смене, как у кодировщика):
- encoderChoice: авто (аппаратный приоритет) или вручную; openh264 в списке
  сознательно (BSD-фолбэк, хуже x264 по качеству; x264 — GPL). НЕ убирать.
- resolutionChoice: "auto" = как у источника (без videoscale); пресеты
  2160p/1440p/1080p/720p, 480p=848×480, 360p=640×368 (выравнивание под VA;
  на B43 не повлияло — выравнивание НЕ причина).
- bitrateKbps: 0 = авто. Явное значение из UI применяется напрямую.
В прямом предпросмотре смена разрешения/битрейта пайплайн не пересоздаёт.
Автобитрейт: one-shot CAPS-probe на sink-паде кодировщика (срабатывает ДО
set_format), эвристика w*h*fps*bpp: H264 0.10 / HEVC 0.07 / AV1 0.06 бит на
пиксель; framerate 0/1 трактуем как 30; кламп 300..20000 kbit/s.
applyBitrateKbps: имя свойства bitrate либо target-bitrate (svtav1enc);
единицы (kbit/s vs bit/s) определяются по blurb свойства. [Ф]
capsfilter при масштабировании ВСЕГДА фиксирует формат: I420 (x26x/openh264/
svtav1) либо NV12 (аппаратные). Без формата NVENC уходит в RGB/Y444 → Main-444
(profile-id=4) → d3d11h265dec not-negotiated → фатальный стрим-эrror (B45). [Ф]
NVENC: явный битрейт (UI/авто), rc-mode=cbr, tune=ultra-low-latency,
zerolatency=TRUE, gop-size=60 кадров. Причина: bitrate=0 (авто) даёт >10 Мбит/с
и IDR-берсты (~275 пакетов за ~40 мс) → переполнение буферов → самопотери
(gap 180 в логе) → артефакты до следующего IDR (B44). gop-size в КАДРАХ:
камера иногда договаривается на 5 fps → GOP в секундах плавает; GOP-в-секундах
— пункт роадмапа. [Ф]
Трансивер: fec-type ULP_RED + fec-percentage 25 + do-nack TRUE, всё до
create-offer. Без do-nack webrtcbin НЕ шлёт NACK (подтверждено мейнтейнером
GStreamer и логом: rtcp-fb-nack появляется в caps только с ним). [Ф]
latency webrtcbin = 100 мс. Решение пользователя: НЕ повышать. [Ф]
mtu=1200 на rtppay предлагался (защита от фрагментации на PPPoE/туннелях) —
применение не подтверждено. [П]
Приём: только gst_pad_get_current_caps; нет caps → false → notify::caps (B6).
BLOCK-probe на приёмном паду ставится СИНХРОННО в onPadAdded (потоковый поток)
под receiveProbeMutex_ + флаг receiveProbeAllowed_ (false в teardown до
clearReceiveProbe, true в начале startWithSource). Queued-вариант ОПРОВЕРГНУТ
на железе: первый RTP-буфер уходит в нелинкованный пад раньше лямбды →
NOT_LINKED → фатальный "Internal data stream error" (B12). Мьютекс НЕ
удерживается через set_state(NULL); onReceiveBlockProbe мьютекс не берёт. [Ф]
createOutput (B13): Linux — gst_object_ref_sink(sink) перед
g_object_set(output,"sink",sink), затем unref; Windows — вернуть sink как есть
(floating-ссылку поглощает gst_bin_add). ref_sink+unref на Windows = освобождённый
указатель → gst_bin_add CRITICAL (регрессия первой версии фикса, исправлена). [Ф]
Сигналинг (B24): новый SignalingClient на каждый пайплайн; старому —
disconnect(this) ОБЯЗАТЕЛЬНО (запоздалый disconnected убьёт новый пайплайн),
затем disconnectFromServer + deleteLater + nullptr. QWebSocket — значимый член,
уничтожение добивает TCP. Реконнекта/бекoff нет. [Ф]
Диагностика запуска: при set_state(PLAYING)==FAILURE — дамп состояний всех
звеньев + вычитка bus (ERROR/WARNING) в текст ошибки; ветка отказа линковки
тоже вычитывает bus. Без этого причина отказа невидима. [Ф]
Main.qml: вторая строка настроек (видна только при serverEnabled): ComboBox
разрешения + TextField битрейта (пусто/0 = авто); bindings через
indexOfValue/currentValue, петель нет. «Стоп» enabled: active || pending (B39).
surface статический; videoItem выставляется в Component.onCompleted. [Ф]
Порядок инициализации client/main.cpp КОРРЕКТЕН (не менять вне связки B37↔B22).
B37 открыт: контекстные свойства умирают раньше движка → TypeErrors "of null"
на выходе (наблюдается в каждом логе, сегодня безвредно). [Ф]
Windows-захват окна: GrogarWgcHelper.exe → appsrc(leaky) → d3d11ipcsink →
d3d11ipcsrc; watchdog на смерть родителя; штатно kill(). Готовность — READY
в stdout. [Ф]
Linux-портал: ScreenCastPortal (QtDBus), путь Request по handle_token; три dup
fd, двойного close нет. [Ф]
X11: ximagesrc рута + videocrop; poll 250 мс; клампинг верен; изоляции нет (B20).
VideoSourceModel: дедуп камер с предпочтением MF; Entry БЕЗ стабильного ключа
(B28); автообновления нет (B42). [Ф]

6. Сервер — как устроен на самом деле (ревизия 7)
Сигналинг: rtc::WebSocketServer, JSON; повторный offer на той же сессии
игнорируется — переиспользование WS невозможно без сигналинга v2 (этап 2).
mlineIndex игнорируется, используется mid (B26). [Ф]
Answer: rtcpFbs копируются КАК ЕСТЬ (nack, nack pli, ccm fir, transport-cc);
RTX-карты (format=="rtx") ВЫБРАСЫВАЮТСЯ — ретрансмиссия идёт тем же SSRC/seq,
отдельного RTX-потока нет сознательно. B5 закрыт реализацией ответчика,
а не фильтром. [Ф]
NACK: track_->chainMediaHandler(rtc::RtcpNackResponder(1024)) — хранит
отправленные RTP, ретрансмитит по NACK приёмника. Инвариант B7 не нарушен:
ответчик не реентерит наш onTrackMessage/mutex_. [Ф]
RTP: копия пакета, подмена SSRC, seq/ts сохраняются; RED/ULPFEC прозрачно.
Две копии каждого пакета + write-only кэш GOP (B4). [Ф]
h265Keyframe AP: pos=2 (PayloadHdr 2 байта) — B1 закрыт, детект IRAP внутри
AP работает (логи keyframe). [Ф]
GopCache: флаг started_; промоут только started_ && !current_.empty() —
B2/B3 закрыты. Строка "previous GOP: 0 packets" в логе = переполнение
current_ (>4096 пакетов при редких IDR), НЕ регрессия; completed_ сохранён. [Ф]
"Number of RTP packets received with an unknown packet type ~6/с" — STUN
consent/keepalive: первый байт вне диапазонов RFC 5764 (20–63 DTLS /
128–191 RTP), счётчик в DtlsSrtpTransport::demuxMessage. Безвредно, не трогать. [Ф]
RTCP: PLI/FIR → PLI отправителю, троттлинг 250 мс; первый RTP тоже PLI. [Ф]
Сессия: enable_shared_from_this, weak.lock() в колбэках; close() свапает
track_/pc_ под локом, закрывает СНАРУЖИ. Деструктор не объявлен (B25).
ICE: порты 50000–50100, --announce-ip; atoi без валидации (B10); при остановке
close() сессиям не зовётся (B27). [Ф]

7. Что проверено на железе, а что нет (ревизия 7)
Проверено [Ф]:
- Windows: предпросмотр камеры, WGC-захват окна, эхо HEVC (NVENC) — картинка
  чистая после капа битрейта (B44); переключение источников/кодировщика/
  разрешения пересоздаёт сессию чисто (B24+B12 в логах: новый WS, offer/answer).
- Debian 13: эхо H.264 (vah264enc→vah264dec) в режиме «авто» (native 640×480).
- NACK: rtcp-fb-nack=true в caps приёмного пада (do-nack дошёл); серверный
  ответчик навешен. Эффект восстановления замаскирован капом битрейта —
  отдельный стресс с потерями не прогонялся.
- Сквозной сигналинг→ICE→DTLS-SRTP→RTP→FEC→декод→рендер на обеих ОС.
НЕ проверено / сломано:
- B43 [Ф]: Debian 13, портал + ЛЮБОЕ фиксированное разрешение → pipewiresrc
  "error set output format: -22" → not-negotiated → фатальный стрим-эrror.
- Windows-пресеты после фикса B45 (формат в capsfilter) — повторный прогон
  не подтверждён пользователем. [П]
- B39: отмена pending кнопкой «Стоп» — код внесён, репро не прогнан. [П]
- Быстрое «Стоп» сразу после старта (окно B12) — стресс не прогнан; в Release
  обязательно (ASan меняет тайминги).
- Linux-захват через портал в живой сессии вне эхо; X11Capture; WSL медиатракт
  (принципиально не годится); multi-party; приём HEVC/AV1 на Linux; программный
  декодер → qml6d3d11sink (B23); WGC → MF (framerate 0/1); graceful-teardown
  хелпера; сборка сервера из свежего клона; бенчмарки. [Ф/З/П]

8. Реестр находок
Приоритет: P1 — чинить сейчас, P2 — до этапа 2, P3 — гигиена.

ЗАКРЫТЫ (ревизия 7, с резолюцией):
B1  — h265 AP pos=2. Проверено: keyframe-детект в логах сервера.
B2/B3 — started_ + промоут только непустого current_. "GOP: 0" = overflow, не баг.
B5  — закрыт реализацией generic NACK (RtcpNackResponder + do-nack), не фильтром.
B6  — только get_current_caps; приём строится через notify::caps во всех сессиях.
B12 — синхронный probe + мьютекс + receiveProbeAllowed_. Queued-вариант
      опровергнут на железе (NOT_LINKED до выполнения лямбды). Стресс — предстоит.
B13 — ref_sink только в glsinkbin-ветке; Windows возвращает floating sink.
      Проверено на обеих ОС. Урок: ref_sink+unref перед return = UAF.
B24 — новый SignalingClient на пайплайн + disconnect(this) старому. Проверено
      переключениями в логах.
B39 — «Стоп» enabled: active || pending. Репро не прогнан [П].
B40/B41 — .gitignore: json.hpp ре-включён негациями, AGENTS.md не игнорируется.
B44 — NVENC bitrate=0 (авто) → >10 Мбит/с, IDR-берсты → самопотери (gap 180,
      лавина RTX-запросов). Фикс: явный битрейт (UI/эвристика) + CBR +
      ultra-low-latency + gop-size 60. Проверено: картинка чистая. x264 был
      чист только из-за дефолтных 2 Мбит/с — не «HEVC-баг».
B45 — масштаб без фиксации формата → NVENC Main-444 (profile-id=4) →
      d3d11h265dec not-negotiated. Фикс: capsfilter всегда с форматом
      (I420 софт / NV12 железо). Причина подтверждена caps; повторный прогон
      Windows-пресетов не подтверждён [П].

ОТКРЫТЫЕ:
B43 [Ф/П] P1 — Linux-портал + фиксированное разрешение → pipewiresrc EINVAL.
Репро: Debian 13, портал-источник, «Через сервер», авто работает; любой пресет
→ "error set output format: -22 (Invalid argument)" → not-negotiated → фатал.
Механизм (gstpipewiresrc.c, PipeWire 1.4): negotiate() отдаёт downstream-caps
как EnumFormat в pw_stream_connect; портал-нода фиксирована по native-формату;
ни один предложенный формат не совпал → EINVAL от PipeWire.
ОПРОВЕРГНУТЫЕ фиксы (не повторять): (а) capsfilter video/x-raw перед videoscale
(native-caps); (б) sys-caps video/x-raw сразу после источника до videoconvert.
Выравнивание пресетов (848×480/640×368) тоже не помогло — не причина.
Следующий шаг: GST_DEBUG="pipewiresrc:6,GST_CAPS:5" GST_DEBUG_FILE=gst-pw.log,
строки "caps of peer:" / "connect capture" — какие форматы реально уходят в
портал. Без этого лога фиксы не предлагать. Кандидаты: фиксированный размер/
framerate просачивается через caps-query мимо барьера; портал отвергает
renegotiation списка форматов. sys-caps оставлен в цепочке (не лечит).
B4  [Ф] P1 — бюджет памяти ×2, двойная копия пакета, write-only кэш.
До 32 МиБ на сессию; lastGopPackets() не зовётся. Фикс: писать SSRC в data и
слать его; кэш включать с подписчиками; глобальный бюджет.
B9  [Ф] P1 — нет лимитов (сессии/размер/частота offer/idle); WS без offer живёт
вечно; printf на каждый keyframe. Наблюдались интернет-сканеры на публичном WS.
B11 [Ф] P1 — нет runtime-фолбэка декодера (READY-проба не ловит not-negotiated).
B45 предотвратил причину Main-444, но фолбэк не реализован.
B37 [Ф] P2 — контекстные свойства умирают раньше движка. TypeErrors "of null"
на выходе наблюдаются в каждом логе. ФИКС ТОЛЬКО В СВЯЗКЕ С B22:
aboutToQuit → pipeline.stop() + engine ПОСЛЕ pipeline. stop() идемпотентен.
B7  [Ф] P2 — вызовы в libdatachannel под немьютексом; инвариант «под mutex_
не звать код, который берёт mutex_». RtcpNackResponder инвариант не нарушает.
B15 [Ф] P2 — clientSsrc_ защёлкивается, другие SSRC форвардятся, PLI в старый.
B16 [Ф] P2 — red/ulpfec матчатся регистрозависимо.
B28 [Ф] P2 — устаревшая идентичность источника (приватность). Entry без ключа;
фикс: стабильный ключ + fail closed при несовпадении. Триггер подтверждён.
B19 [Ф/П] P2 — WGC named pipe: предсказуемое имя, ACL нет; squatting того же
пользователя. Фикс: nonce (QUuid) в имени.
B21 [Ф] P2 — дорогая проба ~17 кодировщиков на старте; кэшировать/лениться.
B22 [Ф] P3 — сырой QQuickItem в sink (латентно; оживёт на этапе 2). См. B37.
B23 [П] P2 — программный декодер → qml6d3d11sink (I420 может не приниматься).
B25 [П] P2 — ~PeerConnection на потоке библиотеки; отложенное уничтожение.
B26 [Ф] P3 — mlineIndex не валидируется; clamp + контракт.
B27 [Ф] P3 — нет graceful shutdown сервера.
B8  [Ф] P3 — порядок уничтожения в server/main.cpp; состояние ДО server.
B10 [Ф] P2 — atoi без валидации; try/catch конструктора WebSocketServer.
B14 [Ф] P3 — утечка caps в диагностике линковки (template_get_caps transfer full).
B17 [Ф] P3 — serverSsrc_ не сверяется с clientSsrc_.
B18 [Ф] P3 — полнота детекта IRAP (BLA 16–18; AV1 N — не ключевой кадр).
B20 [Ф/П] P3 — X11: нет изоляции окна; mixed-DPI [П]. Клампинг верен.
B29 [П] P3 — WgcHelper не детектирует закрытие окна (add_Closed).
B30 [П] P3 — watchdog quit-before-run.
B31 [П] P3 — Close под мьютексом Invoke.
B32 [Ф] P3 — портал: защита от устаревших ответов только по Step; generation.
B33 [Ф] P3 — свёрнутые окна в списке Windows (IsIconic не проверяется).
B34 [Ф] P3 — утечки floating-ссылок на error-путях WgcHelper.
B35 [П] P3 — READY может расколоться по чанкам stdout; буфер до '\n'.
B36 [Ф] P3 — плавающие пины Dockerfile; glob без nullglob.
B38 [Ф/П] P3 — build_qt6d3d11_plugin.sh: sha256, имена опций, ABI после Syu.
B42 [Ф] P3 — нет автообновления списка устройств (bus монитора не слушается).
Периметр (известно, не баг): ws:// без TLS/аутентификации; MITM медиаплеча
возможен; публичный dev-адрес зашит; E2EE нет; сервер всегда 0.0.0.0. [Ф/З]
[П] P3 — глубокое JSON-вложение (рекурсивный деструктор DOM); ограничить размер.
[Ф] P3 — контракт Rtp.h: предусловие >= kHeaderSize на вызывающем; V=2 не проверяется.

Инварианты, подтверждённые кодом (НЕ ломать):
close() только удерживая сильную ссылку; своп track_/pc_ под локом;
GopCache потокобезопасен только под мьютексом владельца;
WgcHelper: watchdog join до разрушения стека; appsrc leaky;
порядок инициализации client/main.cpp; VideoPipeline раньше VideoSourceModel;
RtcpNackResponder не реентерит mutex_; probe-мьютекс не удерживается через
set_state(NULL); onReceiveBlockProbe мьютекс не берёт. [Ф]

Осознанные обходы / решения (НЕ «чинить»):
Отдельный WGC-процесс; ручной портал QtDBus; двойная сигнатура слота;
фильтр TCP-кандидатов (лимит libjuice 30); опрос bus таймером; leaky-очереди;
утечка fd вместо double-close; мост compiler-rt; короткоживущее xcb;
setGraphicsApi форсирован; latency=100 (решение пользователя, не повышать);
без хардкода разрешения/битрейта — дефолты от источника/эвристики, UI-override
(требование пользователя); openh264 в списке — BSD-фолбэк (хуже x264, лицензия);
generic NACK тем же SSRC без отдельного RTX — осознанное упрощение;
RTX-карты выброшены из answer сознательно. [Ф]

Что проверено и признано корректным (НЕ трогать):
rtp::payload() границы; unwrapRed; h264 STAP-A/FU-A и h265 FU; isRtcp/handleRtcp/
PLI; выбор декодера по encoding-name; порядок FEC/do-nack → create-offer;
фильтр TCP; владение GstSDPMessage; баланс ссылок приёмного пада; queued-вызовы
отменяются при уничтожении контекстного QObject; SignalingClient парсинг;
цепочка fd портала; applyX11Crop; X11Capture value-API; VideoSourceModel баланс
ссылок/дедуп/роли; refresh() не портит работающий источник [П]; WgcHelper
CopyResource/COM-рефкаунтинг/onBusMessage; ScreenCastPortal предсказание пути/
идемпотентный close; client/main.cpp порядок; Main.qml без петель; server
CMake порядок; ~EchoSession колбэки инертны; bitrate-probe срабатывает до
set_format. [Ф]

9. Как проверять находки
# B43 — что уходит в портал (главный открытый вопрос):
GST_DEBUG="pipewiresrc:6,GST_CAPS:5" GST_DEBUG_NO_COLOR=1 \
  GST_DEBUG_FILE="$PWD/gst-pw.log" ./build-deb13-client-debug/Grogar
# искать "caps of peer:" и "connect capture" — фиксированный размер там?
# Потери/ретрансмиссии (bash, НЕ PowerShell):
GST_DEBUG="rtpjitterbuffer:5,rtpsession:4,webrtcbin:4" GST_DEBUG_NO_COLOR=1 \
  GST_DEBUG_FILE="$PWD/gst-client.log" ./Grogar
# искать: "gap of", "missing packets", "Request RTX", "do-retransmission".
# refcount-критикалы:
GST_DEBUG=GST_REFCOUNTING:5 G_DEBUG=fatal-criticals ./Grogar
# ASan без символизатора (отчёт читаем): ASAN_OPTIONS=symbolize=0 ./Grogar
# LSan fontconfig/glib на выходе — шум третьих библиотек, не код проекта.
# B24 репро: Windows, камера, «Через сервер», видео, переключить камеру.
# B28 репро: окно → стрим → пикер → «Обновить список» → Escape → «Через сервер».
# B23: gst-inspect-1.0 qml6d3d11sink
# B25/B30/B31 и окно B12: стресс connect/disconnect, обязательно в Release:
SANITIZE=0 BUILD_TYPE=RelWithDebInfo
# B37: Component.onDestruction с обращением к videoPipeline → UAF под ASan.
# B40: git ls-files third_party/ ; git check-ignore -v …
Юнит-тесты (нет, закрывают B1/B2/B3/B18): Rtp (синтетические RTP всех кодеков,
RED, padding/CSRC/extension, усечённые) и GopCache (первый GOP до IDR,
переполнение, два ключевых подряд, бюджет). Таргета в server/CMakeLists нет.

10. Roadmap
Этап 0 — закрыт (B40/B41).
Этап 1 — надёжность одиночного тракта. Закрыто: B1–B3, B5, B6, B12, B13, B24,
B39, B44, B45; generic NACK (ответчик + do-nack). Осталось, порядок:
B43 (Linux-портал + разрешение, нужен gst-pw.log) → B4/B9/B11 → B37 (в связке
с B22) → отдельный RTX-SSRC (если generic NACK окажется мало под потерями) →
оценка полосы и адаптация битрейта (без gst-plugins-rs) → GOP в секундах
(вместо кадров; камера даёт 5 fps) → агрегация PLI/FIR → замер glass-to-glass
(latency=100 не менять без согласия) → юнит-тесты → стресс B12/B25 в Release.
Этап 2 — комнаты и стримы: сигналинг v2 (версионированный JSON, повторный
offer / переиспользование WS), реестр комнат, один PC на клиента, per-leg
SSRC/PT/RTCP, быстрый старт из GOP-кэша, simulcast, сетка видео (оживает B22).
Этап 3 — аудио: Opus, webrtcdsp + webrtcechoprobe (громкость ДО echoprobe),
per-user mute/deafen, VAD.
Этап 4 — чаты и постоянство: история, диск/S3, аккаунты, wss, токены, presence.
Этап 5 — платформы и продакшн: TURN (coturn), портал на Debian, Android, E2EE,
UI, упаковка/CI, бенчмарк VPS.
Открытые вопросы: формат хранения картинок; схема simulcast.
Лицензия проекта не выбрана; x264 — GPL; openh264 — BSD-фолбэк (оставлен);
libgstqt6d3d11.dll — LGPL (обеспечить доступ к исходникам).

11. Правила для агента
Не поднимать потолки Qt 6.8 / GStreamer 1.26, не тащить libwebrtc/браузер.
Изменения под Debian проверять сборкой в контейнере, не на хосте WSL.
Комментарии, README, сообщения — на русском, в стиле существующих файлов.
Правки кода — в формате «Было / Стало».
Не добавлять GPL-зависимости в распространяемый бинарник без явного решения.
Не добавлять файлы в third_party/, не проверив .gitignore.
Протокол расширять обратносовместимо; сервер игнорирует повторный offer.
Не выдавать «проверено» без прогона на железе: WSL и контейнер медиатракт
не проверяют. Опровергнутые гипотезы фиксировать здесь (B12-queued, B43-барьеры).
Перед «исправлением» сверяться со списками «признано корректным» и
«осознанные обходы» в §8.
Порядок объявления в client/main.cpp менять ТОЛЬКО по связке B37↔B22.
latency=100 не повышать без согласия пользователя; разрешение/битрейт
не хардкодить — дефолты от источника/эвристики, override из UI.
BLOCK-probe ставить синхронно в потоковом потоке (queued опровергнут).
Windows-sink возвращать с floating-ссылкой; ref_sink — только glsinkbin-ветка.
capsfilter для размера — всегда с фиксированным форматом (I420/NV12).
NVENC — всегда явный битрейт (авто = >10 Мбит/с и берсты).
pipewiresrc-портал фиксирован по native-формату; фиксы B43 — только после
gst-pw.log ("caps of peer" / "connect capture").
Env-переменные в CLANG64 — bash-синтаксис, не PowerShell.
Обновлять §7, §8 и дату/ревизию в шапке по мере закрытия пунктов.