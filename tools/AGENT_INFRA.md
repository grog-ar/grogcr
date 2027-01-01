# AGENT_INFRA — журнал агента «Инфра: сборка, CI, упаковка» (префикс I-)

Место журнала определено интегратором 2027-01-01: tools/AGENT_INFRA.md
(tools/** — владение infra). Диспетч — docs/AGENT_INFRA.md (read-only для агента).

## Запись интегратора 2027-01-01 (до первого отчёта агента)

Срез состояния по коду [Ф]:
- B36 в Dockerfile применён: база запинена по digest, политика обновления в
  комментарии, срез версий /opt/toolchain-versions.txt, libdatachannel v0.25.0
  со сверкой коммита, guard вместо nullglob в sh-мосте compiler-rt.
- B38 в tools/build_qt6d3d11_plugin.sh применён по коду: известные sha256,
  env-переопределение, сверка перед распаковкой. Прогон не подтверждён.
- nullglob есть в tools/pack_win.sh; в build_*.sh не проверен.
- В Dockerfile добавлены libsqlite3-dev, libargon2-dev, libqt6sql6-sqlite,
  debhelper/dpkg-dev/fakeroot, python3 (коммит c8fdd64).
- НЕ сделано: .github/ (CI), packaging/, scripts/, suppressions/ — каталогов нет.
  Комментарий Dockerfile ссылается на packaging/build_deb.sh и
  scripts/stress_signaling.py, которых ещё не существует.

I-1 [Ф] P2 — локальный образ debian13-build устарел (собран 2026-12-28, до
правки Dockerfile в c8fdd64): без libsqlite3-dev/libargon2-dev и плагина
QSQLITE. Контейнерные прогоны core/chat на нём падали (libsqlite3.so missing;
QSQLITE driver not loaded). Это корень находки T2 агента chat. Интегратор
пересобрал образ 2027-01-01. Нужна политика свежести образа: правка Dockerfile
→ обязательная пересборка перед прогонами; CI собирает образ из текущего
Dockerfile, а не полагается на локальный latest.
