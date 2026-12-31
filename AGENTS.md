AGENTS.md — снимок состояния репозитория Grogar
Дата снимка: 2026-12-31 (ревизия 10).

Ревизия 10: сверка по полным копиям client/main.cpp, client/VideoPipeline.cpp,
client/WgcHelper.cpp, client/VideoSourceModel.cpp, server/EchoSession.cpp.
Подтверждено кодом: связка B37↔B22 ПРИМЕНЕНА (порядок sources→pipeline→engine +
aboutToQuit→stop() + teardown в setVideoItem); latency=100 ПРИМЕНЁН; фикс B46
внесён с ОБЕИХ сторон (READY по первому кадру в хелпере + caps-гейт в onWgcReady).
B14 закрыт по коду (баланс caps в диагностике линковки). B35 поднят P3→P2:
READY теперь гейт старта, расщепление чанка = вечный pending. Новый B47 (обход
грубого depth-счётчика B9). Прогоны B37/B46/B4/B11/B39 НЕ выполнялись — «в дереве,
ожидает прогона», не «закрыто». Остальные файлы не перечитывались — статусы
наследуются из ревизии 9. Ссылки на разделы — по именам (нумерация §7/§8 ревизий
8–9 не была фиксированной).

Статус кода на эту дату: B43, B9, B11, B4, B37↔B22, latency=100, B46-фикс —
в дереве [Ф]. Единственный P1 по коду — остаток B45 (NVENC+авто без capsfilter).
Ревизия 9: консолидация ревизии 8, сняты противоречия шапки и реестра, добавлены
«Опровергнутые гипотезы», заведён B46.
Ревизия 8: закрыты B43 (query-probe, Debian 13) и B9 (лимиты, VPS).
Ревизия 7: этап 1 частично закрыт НА ЖЕЛЕЗЕ (Windows MSYS2 + Debian 13);
настройки разрешения/битрейта, автобитрейт, NACK-ответчик + do-nack, фолбэк
декодера, диагностика запуска, stderr WGC в ошибке.

Метки достоверности:
[Ф] — подтверждено чтением кода/файлов или прогоном на железе.
[З] — заявлено в README, кодом не подтверждено.
[П] — гипотеза, требует проверки. НЕ считать истиной.

Артефакты копирования: в копиях чата/базы знаний побиты переносы внутри строковых
литералов (реальные переводы строк в QStringLiteral), токены (<atomic >, & &).
Это артефакты вставки, не код на диске; при правках сверяться с реальным файлом.
Копии могут быть усечены.

Git: названия коммитов неинформативны; канонический документ состояния — этот
файл. Обновлять после каждого закрытого пункта; менять дату и ревизию в шапке.
Баги имеют ID (B1…B47) — ссылаться на них в коммитах и задачах.

README отстаёт от кода (править отдельно): «NACK/RTX не реализованы» и «из answer
не попадает nack» — устарели (generic NACK реализован, отдельного RTX нет
сознательно); пункт роадмапа «двойной gst_object_unref в teardown» — вероятно
устарел (B13 закрыт, сверить); описание WGC не упоминает READY по первому кадру.

 Что это
Self-hosted мессенджер (цель — аналог Discord): постоянные чаты, голос, видео.
Нативные клиенты, браузера нет сознательно (снимает ограничения на кодеки,
не нужен libwebrtc).
Стадия: прототип видеотракта с настройками качества. Сквозной эхо-путь: захват →
кодек → RTP → сервер → RTP → декод → QML. Комнат, подписчиков, аудио, чатов,
аккаунтов, TLS нет. Восстановление потерь: generic NACK (тот же SSRC) + RED/ULPFEC;
отдельного RTX-потока нет сознательно.
Цель по железу — дешёвый VPS за счёт форвардинга RTP без транскодирования.
Бенчмарков нет. B4 частично снят (0 копий на пакет в эхо, кэш выключен);
глобальный бюджет памяти возвращается с подписчиками на этапе 2. [Ф]

 Размеры
В ревизии 10 НЕ пересчитаны: копии в чате переформатированы, wc -l по ним
недостоверен. Пересчитать на диске: wc -l client/*.cpp client/*.h server/*.cpp
server/*.h. Исторические: client/.cpp 2827→3162→рос (ревизии 6–8);
VideoPipeline.cpp ≥1727 (ревизия 8). VideoPipeline.cpp остаётся god-object
(захват + кодеки + сигналинг + webrtcbin + платформенные ветки + teardown +
настройки качества + фолбэк декодера + WGC-оркестрация). Распилить до этапа 2. [Ф]

 Окружение (не нарушать)
|  |Debian 13 (цель)|Ubuntu 26.04 (WSL)|MSYS2 CLANG64|
| glibc|2.41|2.43|—|
| GCC/clang|GCC 14.2|GCC 16|clang|
| Qt|6.8.2|6.10.2|6.x|
| GStreamer|1.26.2|1.28.2|1.28.10|
Целевой API GStreamer — 1.26; Qt минимум 6.8; C++23, но libstdc++ 14. [Ф]
Версии из логов прогонов: GStreamer Windows 1.28.10, SVT-AV1 4.3.1 (MSYS2) /
4.3.0 (Debian). [Ф]
Сборка под Debian — только в контейнере debian13-build. Windows — только shell
CLANG64 (bash, НЕ PowerShell: env через `VAR=… ./exe`). [Ф]
`dav1ddec` под 1.26 — gst-plugins-rs 0.14.x. [З]
VAAPI-плагин `va` в Debian 13 лежит в plugins-bad. [З]
Копия на NTFS-mount /mnt/t/GitHub/grogcr из WSL. [Ф]

 Сборка (наследие ревизии 9, файлы не перечитывались)
docker build -t debian13-build .
./build_client.sh          # → build-deb13-client-debug/Grogar
./build_server.sh          # → build-deb13-server-debug/GrogarServer
./build_win.sh             # → client/build-clang64/Grogar.exe (CLANG64)
Переключатели: SANITIZE=0, BUILD_TYPE=RelWithDebInfo, JOBS, IMAGE, BUILD_DIR.
По умолчанию Debug + ASan/UBSan, -fno-sanitize-recover=undefined,
-D_GLIBCXX_ASSERTIONS=1, lld, статический рантайм санитайзеров. [Ф]
Санитайзеры — осознанный режим разработки. ASan меняет тайминги: гонки
B25/B30/B31 могут проявиться ТОЛЬКО в Release. [Ф]
Известный шум LSan на выходе: утечки fontconfig/glib (~144 КБ) — третьи
библиотеки, НЕ код проекта и не B37. Отчёт без символизатора: ASAN_OPTIONS=symbolize=0. [Ф]
Известный шум libdatachannel после close(): WARN "dropping incoming message,
no receive callback" — хвост in-flight, код третьй стороны, НЕ чинить. [Ф]
Dockerfile: debian:13 + тулчейн; мост симлинков compiler-rt; libdatachannel
v0.25.0 отдельным слоем, статически, --recursive; рантайм-плагинов GStreamer
в образе НЕТ; WORKDIR /work. Пины плавающие — B36. [Ф]
server/CMakeLists.txt: OpenSSL REQUIRED до LibDataChannel — порядок верен.
nlohmann через -I ../third_party (B40 закрыт). Версия LibDataChannel
в find_package не пинится; install/tests-таргетов нет. [Ф]
qml6d3d11sink в MSYS2 не упакован — tools/build_qt6d3d11_plugin.sh собирает
ext/qt6d3d11 под установленный core, dll в third_party/qt6d3d11/, CMake копирует
в gst-plugins/; client/main.cpp сканирует каталог через gst_registry_scan_path
(подтверждено в ревизии 10). Замечания — B38. [Ф]
Ключевые рантайм-пакеты Debian: gstreamer1.0-gl, gstreamer1.0-qt6,
gstreamer1.0-nice (без nicesrc/nicesink webrtcbin не выдаёт sink-пад),
plugins-ugly (x264enc, GPL), портал+бэкенд под окружение. [З]

 Клиент — как устроен на самом деле (ревизия 10)
Предпросмотр: источник → queue(leaky=downstream,3) → QML-приёмник.
Сеть: источник → [d3d11download] → [sys-caps] → videoconvert →
[videoscale(add-borders) + capsfilter(формат+размер)] → encoder → parser →
rtppay → webrtcbin; приём строится по pad-added. В сетевом режиме локального
предпросмотра НЕТ — единственный вывод картинки это приёмный тракт. [Ф]
B43 (закрыт, подтверждён в ревизии 10): при factory == "pipewiresrc" и
serverEnabled_ на sink-пад ПЕРВОГО звена после источника (chain[1] = sys-caps)
вешается QUERY_DOWNSTREAM-probe onSourceCapsQuery: прогоняет запрос через
src-пад своего звена, затем убирает width/height из ВСЕХ структур ответа.
Источник берёт native-размер, масштаб делает videoscale. Реентерии нет.
Баланс ссылок верен (element/src/loose освобождаются, caps ответа — transfer none). [Ф]
sys-caps (video/x-raw без memory-фич) B43 НЕ лечит (capsfilter пересекает caps,
а не переписывает ответ запроса). Оставлен в цепочке, кандидат на удаление. [Ф]
ОСТАТОК B45 [Ф по коду, подтверждён в ревизии 10]: capsfilter ставится только
при isMF || isX26x || hasSize. При NVENC + разрешение «авто» фильтра нет вовсе →
формат входа не фиксирован. Риск Main-444 на BGRA-источнике остаётся [П].
Кандидат-фикс: фильтр формата ставить ВСЕГДА в сетевом режиме (условие убрать),
videoscale оставить по isMF || hasSize. Единственный P1 по коду.
Камера на Debian 13 идёт через PipeWire device provider (pipewiresrc), не v4l2src. [Ф]
Настройки (Q_PROPERTY, пересоздание пайплайна при смене):
 encoderChoice: авто (аппаратный приоритет) или вручную; openh264 в списке
 сознознательно (BSD-фолбэк; x264 — GPL). НЕ убирать.
 resolutionChoice: "auto" = как у источника; пресеты 2160p/1440p/1080p/720p,
 480p=848×480, 360p=640×368 (кратность 16 под VA; на B43 не влияло).
 bitrateKbps: 0 = авто. В прямом предпросмотре смена разрешения/битрейта
 пайплайн не пересоздаёт. [Ф]
Автобитрейт: one-shot CAPS-probe на sink-паде кодировщика (срабатывает ДО
set_format, GST_PAD_PROBE_REMOVE после первого CAPS; ctx освобождается
destroy-notify). Эвристика w*h*fps*bpp: H264 0.10 / HEVC 0.07 / AV1 0.06;
framerate 0/1 → 30; кламп 300..20000 kbit/s. [Ф]
applyBitrateKbps: свойство bitrate либо target-bitrate (svtav1enc); единицы
(kbit/s vs bit/s) по blurb свойства. [Ф]
capsfilter при установке ВСЕГДА фиксирует формат: I420 (x264/x265/openh264/
svtav1) либо NV12 (аппаратные). Без формата NVENC уходит в RGB/Y444 → Main-444
(profile-id=4) → d3d11h265dec not-negotiated → фатал (B45). [Ф]
NVENC (startsWith "nv"): явный битрейт (UI/авто), rc-mode=cbr,
tune=ultra-low-latency, zerolatency=TRUE, gop-size=60 КАДРОВ. Причина — B44
(bitrate=0 → >10 Мбит/с, IDR-берсты → самопотери). GOP-в-секундах — роадмап
(камера иногда 5 fps). [Ф]
Трансивер: fec-type ULP_RED + fec-percentage 25 + do-nack TRUE, всё после
PLAYING, но ДО connectToServer/create-offer. Без do-nack webrtcbin НЕ шлёт NACK. [Ф]
latency webrtcbin = 100 мс — ПРИМЕНЁН [Ф]. Решение пользователя: НЕ повышать.
Комментарий над g_object_set устарел («100 мс мало для NACK через WAN», остался
от значения 200) — привести в соответствие при правке, значение НЕ менять.
mtu=1200, pt=96 на rtppay; config-interval=-1 у parser/pay (кроме AV1). [Ф]
Приём: только gst_pad_get_current_caps; нет caps → false → notify::caps (B6).
BLOCK-probe ставится СИНХРОННО в onPadAdded (потоковый поток) под
receiveProbeMutex_ + receiveProbeAllowed_ (false в teardown до clearReceiveProbe,
true перед созданием пайплайна). Queued-вариант ОПРОВЕРГНУТ (B12). Мьютекс НЕ
удерживается через set_state(NULL); onReceiveBlockProbe мьютекс не берёт. [Ф]
Фолбэк декодера (B11, в дереве, репро не прогнан): ошибки приёмного тракта
атрибутируются по receiveChain_ (depay/parser/decoder — индексы 0..2) либо
"not-negotiated" мимо mainChain_ → restartWithNextDecoder() пересоздаёт ВСЮ
сессию с чёрным списком decoderFallbackSkip_ (до конца процесса). Портал-сеанс
при рестарте держится (teardown(keepPortalSession=true)); WGC-рестарт заново
запускает хелпера и проходит через READY-гейт B46. receiveChain_/mainChain_ —
сырые указатели на звенья bin, очищаются в teardown ДО уничтожения пайплайна. [Ф]
createOutput (B13): Linux — ref_sink(sink) перед g_object_set(output,"sink",sink),
затем unref; Windows — вернуть floating sink как есть. ref_sink+unref на
Windows = UAF. [Ф]
Сигналинг (B24): новый SignalingClient на пайплайн (connectSignaling в конструкторе
+ лениво в startWithSource если nullptr); старому — disconnect(this) ОБЯЗАТЕЛЬНО,
затем disconnectFromServer + deleteLater + nullptr. Реконнекта/бекoff нет. [Ф]
Диагностика запуска: при FAILURE — дамп состояний звеньев + вычитка bus;
ветка отказа линковки тоже вычитывает bus. B14 ЗАКРЫТ по коду ревизии 10:
srcCaps/dstCaps/srcPad освобождаются, template caps (transfer none) копируются
перед append — баланс верен. [Ф]
Windows-захват окна (B46-фикс в дереве, прогон предстоит):
 Хелпер: appsrc(leaky) → d3d11ipcsink; watchdog на смерть родителя; штатно kill().
 READY печатается ТОЛЬКО после первого буфера на sink-паде ipcsink: probe
 onFirstFrame (BUFFER, REMOVE) → g_main_context_invoke(emitReady) → "READY\n".
 Поля ready/readyTimeoutId трогаются только из главного цикла. Таймаут 5 с без
 кадров → stderr «Окно не отдаёт кадры (возможно, свёрнуто)», exit 1 (свёрнутое
 окно больше не вешает старт навсегда). [Ф по коду]
 Клиент onWgcReady: d3d11ipcsrc → set_state(READY) → однократный
 gst_pad_query_caps(src) → требуется gst_caps_is_fixed; иначе ошибка «Хелпер
 захвата окна не отдал формат кадров» + teardown. startWithSource только при
 fixed caps. Запрос однопоточный (пайплайн ещё не собран). [Ф по коду]
 Механизм: d3d11ipcsrc без caps от IPC-сервера отдаёт шаблон пада,
 gst_d3d11_ipc_src_fixate фиксирует 320×240. READY до первого кадра → клиент
 фиксирует заглушку → энкодер настроен на неё → отказ на реальных кадрах.
 Renegotiation размера IPC переживает (create сравнивает caps сэмпла). [Ф]
 stderr хелпера вычитывается в ERROR-ветке pollBus и в stopWgcHelper ДО kill.
 Хелпер наследует GST_DEBUG_FILE → sharing violation 32; обход — %p в имени
 файла. Env хелперу явно НЕ выставляется — постоянный фикс открыт (P3). [Ф]
 Имя pipe: groogar-wgc-<pid>-<counter> — предсказуемое, без nonce/ACL (B19).
 Клиент ищет "READY" в отдельном чанке stdout БЕЗ буферизации до '\n' (B35, P2).
 pollWgcWindow: IsWindow каждые 250 мс — смерть окна ловится клиентом;
 helper-side Closed (B29) по-прежнему нет. [Ф]
client/main.cpp (B37↔B22 ПРИМЕНЕНА): порядок sources → pipeline → engine
(engine уничтожается ПЕРВЫМ); aboutToQuit → pipeline.stop() пока поверхность
жива; stop() идемпотентен; setVideoItem() зовёт teardown() при живом пайплайне.
Конструктор VideoPipeline раньше загрузки Main.qml (создаёт приёмник,
регистрирует QML-тип). Критерий закрытия: выход без единого TypeError —
ПРОГОН ПРЕДСТОИТ. [Ф по коду/П по прогону]
Main.qml (наследие ревизии 9): вторая строка настроек при serverEnabled;
«Стоп» enabled: active || pending (B39); surface статический. [Ф]
Linux-портал: ScreenCastPortal (QtDBus), путь Request по handle_token; три dup
fd, двойного close нет. X11: ximagesrc рута + videocrop; poll 250 мс; клампинг
верен; изоляции нет (B20). [Ф, наследие]
VideoSourceModel (перечитан в ревизии 10): дедуп камер по display name с
предпочтением MF; Entry БЕЗ стабильного ключа (B28 подтверждён); bus монитора
не слушается, автообновления нет (B42 подтверждён); IsIconic не проверяется —
свёрнутые окна в списке (B33 подтверждён). Баланс ссылок верен. [Ф]

 Сервер — как устроен на самом деле (ревизия 10; перечитан EchoSession.cpp)
Сигналинг: rtc::WebSocketServer, JSON; повторный offer на той же сессии
игнорируется (closed_ || pc_). mlineIndex игнорируется, используется mid (B26). [Ф]
Лимиты B9 (закрыт, подтверждён): порядок проверок size(16 КиБ) → depth(32,
грубый счётчик скобок) → rate(50/с, фиксированное окно 1 с) → parse. Дедлайн
offer 10 с (expireIfStale: проверка под mutex_, close() СНАРУЖИ — close зовёт
onClosed_ → erase под тем же локом). Перед закрытием — {"type":"error",…}.
Потолок 64 сессии — в server/main.cpp (наследие ревизии 9, проверено на VPS).
ОСТАТОК B47: грубый depth-счётчик обходится (см. реестр). [Ф]
Answer: rtcpFbs копируются КАК ЕСТЬ (nack, nack pli, ccm fir, transport-cc);
RTX-карты (format=="rtx") ВЫБРАСЫВАЮТСЯ — ретрансмиссия тем же SSRC/seq,
отдельного RTX-потока нет сознательно. [Ф]
NACK: track_->chainMediaHandler(rtc::RtcpNackResponder(1024)) до onMessage.
Инвариант B7 не нарушен: ответчик не реентерит onTrackMessage/mutex_. [Ф]
RTP (B4, подтверждён): handleRtp — SSRC правится ПРЯМО в буфере колбэка,
отправка того же буфера, 0 копий на пакет. Кэш под if (cacheGop_) — выключен
в эхо (значение false в EchoSession.h, наследие ревизии 9); RED не разбирается
на каждом RTP, printf на keyframe убран. Исчезновение "keyframe, previous GOP"
в логе — ОЖИДАЕМО. Память сессии ~1024 × ~1.2 КБ ≈ 1.2 МиБ (история NACK). [Ф]
clientSsrc_ защёлкивается на первом RTP + requestKeyframe; другие SSRC
форвардятся (B15 открыт). Предусловие >= kHeaderSize соблюдено; V=2 не
проверяется (контракт Rtp.h, P3). [Ф]
h265 AP pos=2 (B1), GopCache started_ (B2/B3) — наследие ревизии 9 (Rtp.cpp/
GopCache.cpp не перечитывались). [Ф]
"unknown packet type ~6/с" — STUN consent/keepalive, безвредно, не трогать. [Ф]
RTCP: составной разбор по length; pt==206 fmt 1/4 (PLI/FIR) → requestKeyframe,
троттлинг 250 мс; первый RTP тоже PLI. [Ф]
Сессия: enable_shared_from_this, weak.lock() в колбэках; close() свапает
track_/pc_ под локом, закрывает СНАРУЖИ; повторный close инертен (closed_).
Деструктор в .cpp не объявлен (B25, наследие). [Ф]
B7 обогащён [П]: handleOffer держит mutex_ через pc_->setRemoteDescription
(и sendError); синхронный onStateChange(Failed/Closed) из этого вызова →
close() → тот же mutex_ → дедлок. Проверить реентерность libdatachannel.
ICE: порты 50000–50100, --announce-ip; atoi без валидации (B10); graceful
shutdown нет (B27) — наследие ревизии 9. [Ф]

 Что проверено на железе, а что нет (ревизия 10)
Проверено на железе (наследие ревизий 7–9, новых прогонов не было):
 Windows: предпросмотр камеры, WGC-захват окна, эхо HEVC (NVENC) — картинка
 чистая после капа битрейта (B44); переключения источников/кодировщика/
 разрешения пересоздают сессию чисто (B24+B12 в логах).
 Debian 13: эхо H.264 (vah264enc→vah264dec), авто native 640×480.
 B43: смена разрешения на Linux не роняет пайплайн (камера/pipewiresrc).
 B9: лимиты на VPS — idle 10.16 с, size 23 мс, rate 21 мс; закрытие инициирует
 сервер. Матрица переключений Windows (ревизия 8) прошла чисто — B46 тогда
 не воспроизводился (фикса ещё не было).
 NACK: rtcp-fb-nack=true в caps приёмного пада; ответчик навешен. Эффект
 восстановления под потерями отдельно не прогонялся.
 Сквозной сигналинг→ICE→DTLS-SRTP→RTP→FEC→декод→рендер на обеих ОС.
В дереве, ПРОГОН ПРЕДСТОИТ (не считать закрытым):
 B37↔B22: критерий — выход без единого TypeError (Linux).
 B46-фикс: решающий эксперимент (окно первым источником) + матрица переключений
 + свёрнутое окно (ожидается чистая ошибка через ~5 с) + «Автобитрейт» для
 РЕАЛЬНОГО размера, не 320×240.
 latency=100: поведение под потерями через WAN не замерялось.
 B4: чистота картинки в эхо после патча пользователем не подтверждена.
 B11: детерминированный репро (форс Y444) не прогнан.
 B39: отмена pending кнопкой «Стоп» — репро не прогнан.
 Windows-пресеты после B45; хвосты B43 (портал с пресетом, renegotiation-петля);
 лимит 64 сессии и глубина 32 напрямую; стресс B12/B25 в Release.
НЕ проверено (наследие): Linux-портал в живой сессии вне эхо; X11Capture;
WSL медиатракт (принципиально не годится); multi-party; приём HEVC/AV1 на Linux;
программный декодер → qml6d3d11sink (B23); WGC → MF (framerate 0/1);
graceful-teardown хелпера; сборка сервера из свежего клона; бенчмарки. [Ф/З/П]

 Реестр находок
Приоритет: P1 — чинить сейчас, P2 — до этапа 2, P3 — гигиена.
ЗАКРЫТЫ (с резолюцией):
B1  — h265 AP pos=2, keyframe-детект в логах.
B2/B3 — started_ + промоут только непустого current_. "GOP: 0" = overflow.
B5  — generic NACK (RtcpNackResponder + do-nack), не фильтр.
B6  — только get_current_caps; notify::caps во всех сессиях.
B9  — лимиты сигналинга, проверено на VPS. Остаток грубого depth-счётчика — B47.
B12 — синхронный probe + мьютекс + receiveProbeAllowed_. Стресс предстоит.
B13 — ref_sink только в glsinkbin-ветке; Windows — floating sink.
B14 — НОВОЕ ЗАКРЫТИЕ (ревизия 10, по коду): диагностика линковки освобождает
srcCaps/dstCaps/srcPad; template caps (transfer none) копируются перед append.
B24 — новый SignalingClient + disconnect(this) старому.
B40/B41 — .gitignore: json.hpp ре-включён, AGENTS.md не игнорируется.
B43 — query-probe на sink-паде первого звена; проверено на железе. Хвосты [П]:
портал с пресетом, renegotiation-петля. Не убирать.
B44 — NVENC: явный битрейт + CBR + ultra-low-latency + gop-size 60. Картинка чистая.
B45 — формат в capsfilter при масштабировании. ОСТАТОК открыт (см. ниже).
В ДЕРЕВЕ, ОЖИДАЮТ ПРОГОНА:
B37↔B22 [Ф/П] — связка применена полностью (порядок + aboutToQuit + setVideoItem).
Критерий закрытия: выход без единого TypeError. Остаток B22 (динамические
поверхности) — этап 2.
B46 [Ф по коду/П] P2 — фикс с обеих сторон: READY по первому кадру (хелпер) +
READY→caps-гейт (клиент). Механизм подтверждён кодом ipcsink. Решающий
эксперимент и матрица ПОСЛЕ фикса не прогонялись.
B4  [Ф/П] P1 — 0 копий + кэш выключен; чистота картинки не подтверждена.
Остаток: глобальный бюджет памяти — этап 2.
B11 [Ф/П] P1 — фолбэк в дереве, репро не прогнан. Детерминированный репро:
форсировать format=Y444 + nvd3d11h265enc + пресет 720p; после теста вернуть.
B39 [Ф/П] P3 — «Стоп» enabled: active || pending; репро не прогнан.
ОТКРЫТЫЕ:
B45-остаток [Ф/П] P1 — NVENC + «авто»: capsfilter не ставится (isMF || isX26x ||
hasSize). Кандидат: фильтр формата всегда, videoscale по isMF || hasSize.
B7  [Ф/П] P2 — вызовы libdatachannel под mutex_; конкретный путь: handleOffer →
setRemoteDescription под локом → синхронный state-callback → close() → дедлок [П].
B15 [Ф] P2 — clientSsrc_ защёлкивается, чужие SSRC форвардятся, PLI в старый.
B16 [Ф] P2 — red/ulpfec матчатся регистрозависимо.
B19 [Ф] P2 — WGC pipe: предсказуемое имя (pid+counter), ACL нет. Фикс: nonce.
B21 [Ф] P2 — проба ~15–17 кодировщиков на старте; кэшировать/лениться.
B22-остаток [Ф] P3 — динамические поверхности, учёт времени жизни item (этап 2).
B23 [П] P2 — программный декодер → qml6d3d11sink (I420 может не приниматься).
B25 [П] P2 — ~PeerConnection на потоке библиотеки; отложенное уничтожение.
B26 [Ф] P3 — mlineIndex не валидируется; clamp + контракт.
B27 [Ф] P3 — нет graceful shutdown сервера.
B8  [Ф] P3 — порядок уничтожения в server/main.cpp; состояние ДО server.
B10 [Ф] P2 — atoi без валидации; try/catch конструктора WebSocketServer.
B17 [Ф] P3 — serverSsrc_ не сверяется с clientSsrc_.
B18 [Ф] P3 — полнота детекта IRAP (BLA 16–18; AV1 N — не ключевой кадр).
B20 [Ф/П] P3 — X11: нет изоляции окна; mixed-DPI [П].
B28 [Ф] P2 — Entry без стабильного ключа (подтверждено в ревизии 10); фикс:
ключ + fail closed при несовпадении.
B29 [П] P3 — WgcHelper не детектирует закрытие окна (add_Closed); клиентская
проверка IsWindow есть, helper-side нет.
B30 [П] P3 — watchdog quit-before-run.
B31 [П] P3 — Close под мьютексом Invoke (shutdown хелпера).
B32 [Ф] P3 — портал: защита от устаревших ответов только по Step; generation.
B33 [Ф] P3 — свёрнутые окна в списке (IsIconic не проверяется, подтверждено).
Таймаут хелпера 5 с теперь даёт чистую ошибку вместо чёрного кадра.
B34 [Ф] P3 — утечки floating-ссылок на error-путях WgcHelper (подтверждено:
link/configure failure возвращают без unref; ранние return в main без
RoUninitialize/CloseHandle).
B35 [П] P2 (было P3) — клиент ищет "READY" в отдельном чанке stdout без буфера
до '\n'. После фикса B46 READY — единственный триггер старта: расщепление
чанка = вечный pending (таймаут хелпера НЕ сработает — кадры идут). Фикс:
накапливать stdout, искать строку целиком.
B36 [Ф] P3 — плавающие пины Dockerfile; glob без nullglob.
B38 [Ф/П] P3 — build_qt6d3d11_plugin.sh: sha256, имена опций, ABI после Syu.
B42 [Ф] P3 — нет автообновления списка устройств (подтверждено в ревизии 10).
B47 [Ф по коду/П] P3 НОВЫЙ — грубый depth-счётчик B9 обходится закрывающими
скобками ВНУТРИ СТРОК: строка с "}}}}" смещает счётчик вниз, реальная вложенность
>32 проходит предпроверку (ложный МИНУС, не только плюс — комментарий в коде
неверен). Реальная граница — размер 16 КиБ. Точный фикс: sax_parse с лимитом
глубины. Не P1: размер уже ограничивает рекурсию.
[Ф] P3 — хелпер наследует GST_DEBUG_FILE (sharing violation 32); обход %p;
постоянный фикс: выставлять env хелперу явно (QProcessEnvironment).
[Ф] P3 — контракт Rtp.h: предусловие >= kHeaderSize на вызывающем; V=2 не проверяется.
Периметр (известно, не баг): ws:// без TLS/аутентификации; MITM медиаплеча
возможен; публичный dev-адрес зашит; E2EE нет; сервер всегда 0.0.0.0. [Ф/З]

 Инварианты, подтверждённые кодом (НЕ ломать)
close() только удерживая сильную ссылку; своп track_/pc_ под локом, закрытие
СНАРУЖИ; expireIfStale тикает вне mutex_.
GopCache потокобезопасен только под мьютексом владельца.
WgcHelper: watchdog join до разрушения стека; appsrc leaky; ready/readyTimeoutId
трогаются ТОЛЬКО из главного цикла; onFirstFrame лишь планирует emitReady через
g_main_context_invoke; READY печатается ровно один раз.
onWgcReady: caps-запрос ДО сборки пайплайна (однопоточный); startWithSource
только при fixed caps — READY-гейт B46 не убирать.
RtcpNackResponder не реентерит mutex_; probe-мьютекс не удерживается через
set_state(NULL); onReceiveBlockProbe мьютекс не берёт; BLOCK-probe только
синхронно в onPadAdded.
receiveChain_/mainChain_ очищаются в teardown ДО уничтожения пайплайна.
client/main.cpp: sources → pipeline → engine (engine умирает первым) +
aboutToQuit → pipeline.stop() — теперь ФАКТ кода, не план; не переставлять.
ERROR-ветка pollBus: собрать текст и атрибуцию → освободить error/debug/message/
bus → решить фолбэк/фатал → только потом setError. Публиковать ошибку ДО
решения о фолбэке нельзя. [Ф]

 Опровергнутые гипотезы (НЕ повторять)
B12-queued — queued-probe на приёмном паду: первый RTP уходит в нелинкованный
пад раньше лямбды → NOT_LINKED. Только синхронно. [Ф]
B43-барьер — capsfilter ПЕРЕСЕКАЕТ caps, а не переписывает результат запроса;
sys-caps не лечит. Выравнивание пресетов — не причина. [Ф]
B9-maxMessageSize — в v0.25.0 превышение УСЕКАЕТСЯ (до ровно 16384 при лимите
16 КиБ → наш size-чек сломался бы). НЕ выставлять. Wire-аллокация ограничена
256 КиБ самим libdatachannel. [Ф]
B9-тест — критерий «исключение = закрыто» НЕВЕРЕН: сервер шлёт error-JSON ПЕРЕД
close(); верный критерий — текст error + факт закрытия. [Ф]
B9-depth — «скобки в строках дают только ложный плюс» НЕВЕРНО: закрывающие
скобки в строках маскируют реальную вложенность (B47). [Ф по коду]
B46-320×240 — «маленькое/свёрнутое окно» НЕВЕРНО: это фиксация-заглушка
gst_d3d11_ipc_src_fixate при отсутствии caps от IPC-сервера. [Ф]
B46-READY — «READY сразу после PLAYING = готовность» НЕВЕРНО: ipcsink отдаёт
caps только после первого кадра; READY до кадра → фиксация 320×240 у клиента.
Фикс в дереве: READY по первому буферу на sink-паде. [Ф по коду]
B11-репро — «убрать format=NV12 = получить Main-444» НЕВЕРНО: фиксация может
сама выбрать NV12. Форсировать Y444, а не убирать формат. [Ф]

 Осознанные обходы / решения (НЕ «чинить»)
Отдельный WGC-процесс; ручной портал QtDBus; двойная сигнатура слота; фильтр
TCP-кандидатов (лимит libjuice 30); опрос bus таймером; leaky-очереди; утечка fd
вместо double-close; мост compiler-rt; короткоживущее xcb; setGraphicsApi
форсирован; latency=100 (решение пользователя, не повышать); без хардкода
разрешения/битрейта — дефолты от источника/эвристики, override из UI; openh264
в списке (BSD-фолбэк); generic NACK тем же SSRC без RTX; RTX-карты выброшены
из answer; кэш GOP выключен в эхо; таймаут хелпера 5 с — свёрнутое окно даёт
чистую ошибку, а не вечный pending. [Ф]

 Что проверено и признано корректным (НЕ трогать)
rtp::payload() границы; unwrapRed; h264 STAP-A/FU-A и h265 FU; isRtcp/handleRtcp/
PLI; выбор декодера по encoding-name; порядок FEC/do-nack → create-offer;
фильтр TCP; владение GstSDPMessage; баланс ссылок приёмного пада и B43-probe;
queued-вызовы отменяются при уничтожении контекстного QObject; SignalingClient
парсинг; цепочка fd портала; applyX11Crop; X11Capture value-API;
VideoSourceModel баланс ссылок/дедуп/роли; WgcHelper CopyResource/COM-рефкаунтинг/
onBusMessage/watchdog join; emitReady идемпотентен; ScreenCastPortal
предсказание пути/идемпотентный close; Main.qml без петель; server CMake порядок;
~EchoSession колбэки инертны; bitrate-probe до set_format; renegotiation размера
внутри d3d11ipcsrc; порядок sources → pipeline → engine в client/main.cpp. [Ф]

 Как проверять находки
GST_DEBUG_FILE при работе с WGC-хелпером — ТОЛЬКО с %p.
B37 (критерий закрытия): закрытие окна без единого TypeError; усиленно —
Component.onDestruction с обращением к videoPipeline, затем строку убрать.
B46 после фикса (CLANG64, bash):
GST_DEBUG="d3d11ipc*:6,d3d11*:4,GST_CAPS:5" GST_DEBUG_NO_COLOR=1
GST_DEBUG_FILE="$PWD/gst-wgc-%p.log"
ASAN_OPTIONS=detect_leaks=0:symbolize=0 ./client/build-clang64/Grogar.exe
ожидания: окно первым источником — старт без 320×240; «Автобитрейт» для
РЕАЛЬНОГО размера; матрица окно↔камера/ресайз — чисто; свёрнутое окно —
ошибка «Окно не отдаёт кадры…» через ~5 с, не вечный pending.
B43 — хвосты (Debian с рабочим столом):
GST_DEBUG="pipewiresrc:6,GST_CAPS:5" GST_DEBUG_FILE="$PWD/gst-pw-%p.log" …
ожидание: в "caps of peer" нет фиксированных width/height; renegotiation-петля:
grep -c "disconnect capture" gst-pw-*.log
B9 — критерий: текст error + факт закрытия, НЕ исключение.
B47 — репро: валидный JSON ≤16 КиБ со строкой, набитой '}', затем вложенность
>32 → предпроверка проходит (соединение не рвётся) = обход подтверждён.
B4 — регрессия: эхо Windows + Debian, картинка чистая; отсутствие "keyframe,
previous GOP" ожидаемо.
Потери/ретрансмиссии: GST_DEBUG="rtpjitterbuffer:5,rtpsession:4,webrtcbin:4" …
искать "gap of", "missing packets", "Request RTX", "do-retransmission".
refcount-критикалы: GST_DEBUG=GST_REFCOUNTING:5 G_DEBUG=fatal-criticals ./Grogar
B24 репро: Windows, камера, «Через сервер», переключить камеру.
B28 репро: окно → стрим → пикер → «Обновить список» → Escape → «Через сервер».
B23: gst-inspect-1.0 qml6d3d11sink
B25/B30/B31 и окно B12: стресс connect/disconnect, обязательно в Release
(SANITIZE=0 BUILD_TYPE=RelWithDebInfo).
B40: git ls-files third_party/ ; git check-ignore -v …
Юнит-тесты (нет; закрывают B1/B2/B3/B18/B47): Rtp (синтетические RTP всех
кодеков, RED, padding/CSRC/extension, усечённые), GopCache (первый GOP до IDR,
переполнение, два ключевых подряд, бюджет), depth-лимит сигналинга.
Таргета в server/CMakeLists нет.

 Roadmap
Этап 0 — закрыт (B40/B41).
Этап 1 — надёжность одиночного тракта. Закрыто: B1–B3, B5, B6, B9, B12–B14,
B24, B40/B41, B43–B45 (основной); generic NACK. В дереве: B37↔B22, latency=100,
B46-фикс, B4, B11, B39. Осталось, порядок:
прогон B37 (выход без TypeError) и B46 (матрица + свёрнутое окно) → подтвердить
B4 (чистота картинки) → остаток B45 (capsfilter при NVENC+авто, P1) → B35
(буфер stdout до '\n') → хвосты B43 → B11 (репро или первый естественный отказ)
→ отдельный RTX-SSRC (если generic NACK мало под потерями) → оценка полосы
и адаптация битрейта (без gst-plugins-rs) → GOP в секундах → агрегация PLI/FIR
→ замер glass-to-glass (latency=100 не менять без согласия) → юнит-тесты
(+B47 sax-depth) → стресс B12/B25 в Release.
Этап 2 — комнаты и стримы: сигналинг v2 (версионированный JSON, повторный
offer/переиспользование WS), реестр комнат, один PC на клиента, per-leg
SSRC/PT/RTCP, включение GOP-кэша + глобальный бюджет памяти (остаток B4),
быстрый старт из кэша, simulcast, сетка видео (оживает остаток B22).
Этап 3 — аудио: Opus, webrtcdsp + webrtcechoprobe (громкость ДО echoprobe),
per-user mute/deafen, VAD.
Этап 4 — чаты и постоянство: история, диск/S3, аккаунты, wss, токены, presence.
Этап 5 — платформы и продакшн: TURN (coturn), портал на Debian, Android, E2EE,
UI, упаковка/CI, бенчмарк VPS.
Открытые вопросы: формат хранения картинок; схема simulcast.
Лицензия проекта не выбрана; x264 — GPL; openh264 — BSD-фолбэк (оставлен);
libgstqt6d3d11.dll — LGPL (обеспечить доступ к исходникам).

 Правила для агента
Не поднимать потолки Qt 6.8 / GStreamer 1.26, не тащить libwebrtc/браузер.
Изменения под Debian проверять сборкой в контейнере, не на хосте WSL.
Комментарии, README, сообщения — на русском, в стиле существующих файлов.
Правки кода — в формате «Было / Стало».
Не добавлять GPL-зависимости в распространяемый бинарник без явного решения.
Не добавлять файлы в third_party/, не проверив .gitignore.
Протокол расширять обратносовместимо; сервер игнорирует повторный offer.
Не выдавать «проверено» без прогона на железе: WSL и контейнер медиатракт
не проверяют. Опровергнутые гипотезы фиксировать в «Опровергнутые гипотезы».
Перед «исправлением» сверяться со списками «признано корректным» и «осознанные
обходы».
client/main.cpp: порядок sources → pipeline → engine и aboutToQuit → stop() —
инвариант (B37↔B22 применена), не переставлять.
latency=100 не повышать без согласия пользователя; устаревший комментарий над
вызовом поправить, значение не менять. Разрешение/битрейт не хардкодить.
READY-гейт B46 не убирать: caps-запрос в onWgcReady до сборки пайплайна;
при правке чтения stdout хелпера — буферизовать до '\n' (B35).
BLOCK-probe ставить синхронно в потоковом потоке (queued опровергнут).
Windows-sink возвращать с floating-ссылкой; ref_sink — только glsinkbin-ветка.
capsfilter для размера — всегда с фиксированным форматом (I420/NV12).
NVENC — всегда явный битрейт.
B43 закрыт query-probe — не убирать; capsfilter-барьеры не предлагать.
Не выставлять maxMessageSize на WebSocketServer (усекает, ломает size-лимит).
Лимиты сервера проверять по тексту error + факту закрытия, не по исключению.
Индвариант ERROR-ветки pollBus и инварианты teardown — см. «Инварианты».
GST_DEBUG_FILE при работе с хелпером — только с %p.
Env-переменные в CLANG64 — bash-синтаксис, не PowerShell.
Обновлять реестр, «Что проверено» и дату/ревизию в шапке по мере закрытия пунктов.