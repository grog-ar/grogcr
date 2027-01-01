AGENT_INFRA — агент «Инфра: сборка, CI, упаковка» (префикс I-)

Диспетч интегратора · обновлено 2027-01-01
База: b7200c5 (main). Правки Dockerfile/build-скриптов/tools — в коммите c8fdd64.
Коммиты делает интегратор, не агент.
Журнал: tools/AGENT_INFRA.md (создан интегратором с первой записью). Решение
интегратора 2027-01-01: docs/AGENT_INFRA.md — диспетч, read-only для агента;
журнал — в корне своего пути владения (tools/**).
Владеешь: Dockerfile, build_*.sh, tools/**, .github/** (новый), packaging/**
(новый), scripts/** (новый), suppressions/** (новый), .gitignore.
Продуктовый код (client/, server/, core/) — read-only: нужные правки → REQ владельцу.
Читать: AGENTS.md («Сборка», B36/B38, шум LSan, «Как проверять»), CONTRACTS §1,
COMMON, свой журнал.

Срез состояния (проверка интегратора 2027-01-01, [Ф по коду])
- B36 применён в Dockerfile: digest-пин базы + политика обновления, срез версий
  /opt/toolchain-versions.txt, коммит-пин libdatachannel v0.25.0, guard вместо
  nullglob в sh-мосте compiler-rt.
- B38 применён по коду в tools/build_qt6d3d11_plugin.sh (sha256-пины, сверка
  перед распаковкой, ABI-guard). Прогон не подтверждён. nullglob — в pack_win.sh.
- Dockerfile содержит зависимости core/chat: libsqlite3-dev, libargon2-dev,
  libqt6sql6-sqlite, debhelper/dpkg-dev/fakeroot, python3.
- НЕ сделано: .github/ (CI), packaging/, scripts/, suppressions/ — каталогов нет.
  Комментарий Dockerfile ссылается на packaging/build_deb.sh и
  scripts/stress_signaling.py, которых ещё не существует.
- I-1 [Ф] P2: локальный образ debian13-build устарел (2026-12-28, до правки
  Dockerfile) — без libsqlite3-dev/libargon2-dev и плагина QSQLITE; контейнерные
  прогоны core/chat падали, это корень T2 агента chat. Интегратор пересобрал
  образ 2027-01-01.

Задачи (по порядку)
1. I-1: политика свежести образа — задокументировать в шапке Dockerfile:
   правка Dockerfile → docker build -t debian13-build . перед любыми прогонами;
   CI собирает образ из текущего Dockerfile (кэш слоёв), не полагается на latest.
2. CI .github/workflows/build.yml: job debian (docker build с кэшем слоёв;
   сборка client+server+core+chat; ctest каждого каталога); job windows
   (setup-msys2 CLANG64, сборка клиента и chat, плагин qt6d3d11 из кэша/скрипт).
   Матрица Debug+ASan / RelWithDebInfo SANITIZE=0 — релизный обязателен
   (гонки B25/B30/B31 видны только в Release; артефакты Debug+ASan на VPS —
   уже наступали на эти грабли, см. журнал server).
3. suppressions/lsan.supp: известный шум fontconfig/glib (~144 КБ) + обёртка
   scripts/run_asan.sh (LSAN_OPTIONS=suppressions=…). Проверку «шум молчит,
   реальная утечка видна» делает пользователь — чеклист.
4. scripts/stress_signaling.py: флуд/реконнект/idle против GrogarServer
   (лимиты B9/v2, критерий «текст error + факт закрытия», НЕ исключение);
   scripts/run_all_tests.sh — агрегатор ctest по каталогам. Существующие
   server/test/B9.py и stress_v1.py — read-only (владение server), НЕ переносить.
5. packaging/: .deb (debian/control + rules, сборка из исходников в контейнере;
   install-таргетов в CMake нет — не добавлять самому, при необходимости REQ →
   владельцам); ревизия tools/pack_win.sh (список dll, плагины, qt6d3d11,
   лицензии: GPL-3.0-or-later проект, NOTICE по зависимостям). Создать
   packaging/build_deb.sh (на него уже ссылается Dockerfile) или убрать ссылку.
6. .gitignore: обрабатывать REQ агентов (third_party-вендоры); git check-ignore
   для core/, client/chat/, packaging/, новых журналов AGENT_*.md в путях агентов
   (проверено интегратором 2027-01-01: не игнорируются).
7. B38: прогон build_qt6d3d11_plugin.sh (Windows, пользователь), кэш собранной
   dll; подтвердить sha256/имена meson-опций/ABI-guard фактическим прогоном.

Definition of done: скрипты прогнаны локально в контейнере (что проверяемо без
железа); CI-yaml валиден, джобы описаны; отчёт в журнале по COMMON; ни одной
правки продуктового кода.

НЕ делать: рефакторинг CMake продуктовых каталогов, смену тулчейна/потолков
версий (Qt 6.8 / GStreamer 1.26), Docker-деплой продакшн-сервера (спека §20:
systemd, не Docker).

Как проверить
- docker build -t debian13-build . && ./build_client.sh && ./build_server.sh
- Контейнерные ctest: core (80/80), client/chat (5/5), server (4 таргета) —
  команды в диспетчах владельцев.
- Windows: ./build_win.sh (CLANG64, bash-синтаксис env).
