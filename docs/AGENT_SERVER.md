AGENT_SERVER — сервер: от эхо к multi-party SFU (волна 1)
База: ff2dcfb (main; git HEAD пользователем не подтверждён) · ветка agent/server ·
обновлено 2027-01-01.
Статус: пакеты 1–4 применены; сборка+ctest зелёные, B9 4×OK, stress_v1 OK
(Debug+ASan). Пакет 5 (B18 + test_rtp/test_gopcache) выдан, ждёт сборки/ctest.

Сделано [Ф] (прогоны пользователя)
- Сборка контейнер зелёная; ctest json_depth Passed.
- B9 без регрессий: idle/size/rate/depth OK на VPS.
- B7/B25: stress_v1.py OK — 50 сессий + контроль живости (Debug+ASan).
- B4/B16/B17: камера чистая через тот же сервер → серверный медиатракт не
  регрессировал; эхо-регрессия по камере зелёная.

В дереве, ожидает прогона пользователя
- B25 Release-стресс (SANITIZE=0): по AGENTS гонки могут проявиться только там.
- B27: SIGINT при живом WS → «Остановка…», «[session N] closed», exit 0.
- Пакет 5: B18 (HEVC IRAP 16–21; AV1 N + OBU_SEQUENCE_HEADER, leb128/W-разбор),
  test_rtp.cpp / test_gopcache.cpp. Критерии: ctest rtp/gopcache/json_depth OK.

Находки
S-1 [Ф] P2 — bufferedAmount() нет в v0.25.0 → REQ-1 (открыт, нужен до v2).
S-2 [Ф] P3 — GopCache: лимиты зашиты, нет accessor completed_ — additive при
  задаче «Комната 1».
S-3 [Ф] P3 — диспетч B18 «H.264 BLA 16–18» — опечатка (BLA это HEVC); реализовано
  как HEVC IRAP 16–21, H.264 остаётся IDR=5 (REQ-4, возражений нет).
S-4 [П] P1-кандидат — артефакты экрана/окна Windows при чистой камере. Ведущая
  гипотеза: B45-остаток (client): BGRA-источник (не MF) + NVENC + «авто» →
  capsfilter не ставится → Main-444 → артефакты. Сервер ни при чём (камера чистая
  через тот же сервер). Решающий эксперимент: пресет разрешения / x264 / GST_CAPS.

REQ
REQ-1 → integrator: CONTRACTS §3: cap 256 КиБ исходящей WS-очереди —
  bufferedAmount() отсутствует в v0.25.0. Предложение: прикладной счётчик
  отправленных байтов (окно 1 с, порог 256 КиБ → close) как приближение; точный
  cap — патч libdatachannel или смена пина (infra, B36). Решить до пакета v2.
REQ-7 → client: client/VideoPipeline.cpp: capsfilter формата ВСЕГДА в сетевом
  режиме (убрать isMF||isX26x||hasSize для фильтра формата); videoscale по
  isMF||hasSize. Это B45-остаток. Зачем: экран/окно BGRA + NVENC + авто → 4:4:4 →
  артефакты (S-4).

Отклонения от CONTRACTS
- B26: «clamp» вырожден при одной video m-line — равенство индексу, чужой
  кандидат ignore+лог.
- B27: close() public — расширение API EchoSession (не заморожен).
- B7: неудачный offer оставляет pc_ пустым → повтор offer на том же WS возможен;
  успешный offer по-прежнему один на сессию; v1-клиент пересоздаёт сессию (B24).
- B25: ws_ ретайрится в деструкторе; из close() ws_ НЕ выносится (sendText из
  in-flight колбэков без лока).
- B18 AV1: детект = N (new CVS) + OBU_SEQUENCE_HEADER; ключевые кадры без sequence
  header и без N не детектируются (для кэша допустимо: свежий декодер всё равно
  требует sequence header). [П] — полнота под конкретный энкодер не проверена.

Как проверить
./build_server.sh
docker run --rm -v "$PWD:/work" debian13-build bash -c \
  'cmake --build build-deb13-server-debug -j"$(nproc)" && \
   ctest --test-dir build-deb13-server-debug --output-on-failure'
# Ожидание: rtp / gopcache / json_depth = Passed.
# B27 (VPS): живой WS + kill -INT $(pgrep -f GrogarServer) → «Остановка…», exit 0.
# B25 Release: SANITIZE=0 BUILD_TYPE=RelWithDebInfo BUILD_DIR=build-deb13-server-release \
#   ./build_server.sh → деплой → python3 server/test/stress_v1.py
# S-4 (client, Windows): пресет разрешения вместо «авто» → артефакты исчезли? → B45.

Следующие шаги
1. Логи пакета 5 (ctest rtp/gopcache) + B27 + Release-стресс → мне.
2. Решение REQ-1 → пакет v2 (детект v1/v2, конверт, hello/ping/auth-хук, лимиты,
   --config).
3. Room «1» / per-leg / GOP low-only 24 МиБ / PLI per-layer → v2_smoke.py.