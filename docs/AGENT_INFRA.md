AGENT_INFRA.md — агент «Инфра: сборка, CI, упаковка» (префикс I-)

Миссия: воспроизводимость сборок и тестов, CI, упаковка. Продуктовый код
(client/, server/, core/) — read-only: нужные правки там → REQ владельцу.

Владеешь: Dockerfile, build_*.sh, tools/**, .github/** (новый), packaging/**
(новый), scripts/** (новый), .gitignore.
Читать: AGENTS.md (разделы «Сборка», B36/B38, шум LSan, «Как проверять»),
CONTRACTS §1, COMMON. Файлы: Dockerfile, все build-скрипты, tools/*,
client/CMakeLists.txt и server/CMakeLists.txt (read-only, для CI).

Задачи:
1. B36: пин базового образа по digest + политика обновления в комментарии;
   nullglob в скриптах; версии тулчейна зафиксировать насколько позволяет
   Debian (документировать, что плавает).
2. B38: build_qt6d3d11_plugin.sh — sha256 tarball, сверка имён meson-опций,
   guard на ABI (версия core до/после pacman -Syu), кэш собранной dll.
3. CI .github/workflows/build.yml: job debian (docker build с кэшем слоёв;
   сборка client+server+core+chat-demo; ctest каждого каталога); job windows
   (setup-msys2 CLANG64, сборка клиента и chat-demo, плагин из кэша/скрипт).
   Матрица Debug+ASan / RelWithDebInfo SANITIZE=0 — релизный обязателен
   (гонки B25/B30/B31 видны только в Release).
4. suppressions/lsan.supp: известный шум fontconfig/glib (~144 КБ) — файл
   подавлений + обёртка scripts/run_asan.sh (LSAN_OPTIONS=suppressions=…).
   Проверку «шум молчит, реальная утечка видна» делает пользователь — чеклист.
5. scripts/stress_signaling.py: флуд/реконнект/idle против GrogarServer
   (лимиты B9/v2, критерий «текст error + факт закрытия», НЕ исключение);
   scripts/run_all_tests.sh — агрегатор ctest по каталогам.
6. packaging/: .deb (debian/control + rules, сборка из исходников в
   контейнере; install-таргетов в CMake нет — не добавлять самому, при
   необходимости REQ → владельцам); ревизия tools/pack_win.sh (список dll,
   плагины, qt6d3d11, лицензии: GPL-3.0-or-later проект, NOTICE по зависимостям).
7. .gitignore: обрабатывать REQ других агентов (third_party-вендоры),
   проверить git check-ignore для core/, client/chat/, packaging/.

Definition of done: скрипты прогнаны локально в контейнере (что проверяемо
без железа); CI-yaml валиден, джобы описаны; отчёт по COMMON; ни одной
правки продуктового кода.

НЕ делать: рефакторинг CMake продуктовых каталогов, смену тулчейна/потолков
версий, Docker-деплой продакшн-сервера (спека §20: systemd, не Docker).