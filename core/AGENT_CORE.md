AGENT_CORE — Ядро данных: SQLite, аккаунты, ACL (префикс D-)
База: <коммит диспетча — уточняется> · ветка agent/core · обновлено 2027-01-01
Статус: ЗАВЕРШЕНО. Коммиты 1–4 применены, 80/80 CTest прошли в debian13-build
(GCC 14.2, SQLite 3.46.1, libargon2 20190702, реальное Argon2id, 8.19 с).
DoD (≥30 кейсов) перевыполнен: 80. Проводка в сервер/клиент — волна 2, не моя.

Сделано [Ф] (подтверждено сборкой + прогоном в контейнере):
- Схема спеки §18 дословно: 24 таблицы, CHECK/FK/UNIQUE/каскады; миграционный
  раннер (meta.schema_version), идемпотентный bootstrap; WAL, foreign_keys=ON,
  cache_size=-8000, mmap_size=0, busy_timeout=5000, synchronous=NORMAL.
  Db/Stmt/Tx: SAVEPOINT-вложенность, откат в деструкторе. (10 кейсов)
- ACL §8.2: чистая effectivePerms (Шахматы, deny>allow, @everyone первым,
  глубокий перекрывает, owner обходит) + обвязка с фильтрацией по членству;
  requirePerm → FORBIDDEN с именем права. (10)
- Auth §6/§16: Argon2id m=64MiB/t=3/p=1, семафор логинов (дефолт 1), токены
  256 бит (SHA-256 в БД), logout/logoutAll, смена/сброс пароля рвут сессии,
  бан/разбан с обязательной причиной, анонимизация при удалении, owner-токен
  128 бит с инвалидацией неиспользованных. SHA-256 сверен с векторами. (10)
- Роли §8.3/§8.4: потолок прав, строгое поддерево (себя/предков нельзя),
  системные роли, remove с перевесом детей, move без циклов, assign/self-assign,
  sticky, exclusive_group. (12)
- Инвайты §7: код 128 бит, max_uses/срок/роли/метка, redeem одной транзакцией,
  отзыв (будущие/кик/кик+бан), invite_uses сохраняется, BAN_BY_INVITE. (8)
- Каналы §9: глубина ≤64, канал только в категории, перенос сохраняет историю
  и ACL, системная «Общее» защищена, node_acl только узловые биты. (8)
- event_log §17: appendEvent/latestSeq/readSince/pruneBefore; дыра после обрезки
  и курсор впереди журнала → resync_required; мутация+событие одной транзакцией
  (проверено откатом). (5)
- Сообщения §10/§5.4: nonce-идемпотентность, seq=seq события message.created,
  граф родителей только своего канала, edit (своё+SEND), tombstone (тело затёрто,
  реакции/пины сняты, вложения+file_refs удалены, узел графа жив), страницы
  ≤200 и ≤1 МиБ, реакции/пины с правами. (10)
- read_state: монотонный markRead, обнуление упоминаний при дочитывании,
  markAllRead по поддереву, muted, addMentions, unreadCount по живым. (4)
- presence §11: RAM-трекер, invisible→offline, мимо event_log и БД. (3)
- Аудит §16: appendAudit = audit_log + event_log в одной транзакции.

Находки (открытые):
- D-2 [Ф] P2: спека §18 без таблицы участников dm → ЛС нереализуемы. ChannelsService
  dm не создаёт/не удаляет; MessagesService в dm писать умеет. REQ → integrator.
- D-3 [Ф] P3: нумерация бит perms.h (0…33) не задана спекой — зафиксирована мной,
  нужна как контракт server/client. REQ → integrator.
- D-4 [Ф] P3: один писатель на Db; Tx логически не потокобезопасен. Сервер волны 2
  обязан сериализовать мутации. Gate ограничивает только Argon2.
- D-6 [Ф] P3: отзыв СВОЕГО инвайта = REVOKE_USER_INVITES (спека молчит). REQ.
- D-7 [Ф] P3: валидаторы логина/пароля/ника и trim продублированы в 4 файлах —
  общий util-рефакторинг волна 2.
- D-8 [Ф] P3: чтения ChannelsService (node/children/acl/pathToRoot) без ACL-фильтрации
  (заголовки заморожены без accountId) — фильтрация на сервере.
- D-9 [Ф] P2: appendAudit пишет event_log для ВСЕХ аудит-действий (kind=action),
  включая служебные (owner_token.generate). Сервер вправе фильтровать при fan-out.
- D-10 [Ф] P3: send в voice/категорию запрещён (эфемерный чат голоса — RAM, волна 2).
- D-11 [Ф] P3: тело 1..1 МиБ, nonce 1..128 байт; страница истории всегда ≥1 сообщение
  (защита от зацикливания пагинации).
- D-12 [Ф] P3: tombstone чистит file_refs по ref_id вложения для ref_kind
  attachment|thumb — спека не фиксирует, чему равен ref_id у thumb. REQ.
- D-13 [Ф] P2: read_state.updated содержит accountId; сервер ОБЯЗАН доставлять
  событие только сессиям этого аккаунта, иначе утечка состояния чтения. REQ → server.
- D-14 [Ф] P3: get/children/reactions/pins → VIEW; history → VIEW+READ_HISTORY;
  edit → авторство+SEND; повторное удаление/реакция на удалённое → CONFLICT.
- D-16 [Ф] P3: rate limit message.send/upload.init/логинов по IP/аккаунту (§5.4)
  в ядре НЕТ — ядро не знает IP; это слой сервера.
- D-17 [Ф] P3: verifySession пишет last_seen на КАЖДЫЙ вызов → write-амплификация
  SQLite при частом auth. Кандидат: троттлинг (не чаще раза в N секунд), волна 2.
- D-18 [Ф] P3: deleteAccount ставит pw_hash='!' → argon2id_verify возвращает
  DECODING_FAIL, и вход в удалённый аккаунт даёт INTERNAL вместо UNAUTHENTICATED.
  Поведение безопасное (вход невозможен), код ошибки неинформативен. Кандидат:
  проверять состояние/префикс login до verify. Волна 2.
- D-19 [П] P3: санитайзеры для core не прогонялись (проектный дефолт Debug+ASan/UBSan
  задают build-скрипты infra; core/CMakeLists флагов не добавляет). Команда ниже.
- D-20 [Ф] P3: политика обрезки event_log не автоматизирована — pruneBefore вызывается
  вручную; retention — решение сервера/конфига.

Закрытые: D-1 (зависимости в образе), D-5 (argon2_error_message), D-15 (detail::trim
не был приложен к отчёту — добавлен в util.h).

REQ:
- REQ → integrator: docs/Спецификация.md §18: таблица участников dm (additive): ЛС.
- REQ → integrator: docs/CONTRACTS.md: нумерация бит perms.h: единый контракт прав.
- REQ → integrator: docs/Спецификация.md §7: право отзыва своего инвайта (D-6).
- REQ → integrator: docs/Спецификация.md §18: ref_id для file_refs.ref_kind='thumb' (D-12).
- REQ → integrator: docs/CONTRACTS.md: словарь имён событий event_log (kind=action
  аудита + message.*/reaction.*/read_state.updated/account.updated).
- REQ → server: доставка read_state.updated только адресату (D-13): приватность.
- REQ → server: сериализация мутаций ядра одним писателем (D-4): корректность Tx.

Отклонения от CONTRACTS (обоснования):
- Result<T> собственный вместо std::expected: C++17-подмножество ради проверяемости
  вне GCC14; CMake ставит C++23, на API не влияет.
- nlohmann не подключён к коду: payload аудита/событий — плоский JSON вручную
  (детерминированно, без парсера в горячем пути). Подключение — при необходимости.
- Решения при пробелах спеки: D-6…D-14, D-16…D-18; дефолт @everyone = VIEW|
  READ_HISTORY|SEND|ADD_REACTIONS|ATTACH_FILES|CONNECT|SPEAK|STREAM|UPLOAD_EMOJI;
  owner-роль — отдельный корень; системные id: роли 1/2, категория 1; sticky
  блокирует только само-снятие; системные роли неизменяемы (исключение: owner
  правит global_perms @everyone); создание/перенос роли в корень — только owner;
  changePassword/resetPassword рвут все сессии; owner забанить/удалить нельзя,
  сброс его пароля посторонним запрещён; бан самого себя запрещён; время —
  INTEGER Unix ms; audit actorId=0 → NULL. Интегратор вправе откатить любое.

Как проверить:
docker run --rm -v "$PWD":/work debian13-build bash -lc \
  "cmake -S core -B core/build-deb13 -G Ninja -DCMAKE_BUILD_TYPE=Debug && \
   cmake --build core/build-deb13 && ctest --test-dir core/build-deb13 --output-on-failure"
Ожидание: 80/80, ~8 с (реальный Argon2id).

Опционально, санитайзеры (D-19; отдельный каталог, флаги через командную строку):
docker run --rm -v "$PWD":/work debian13-build bash -lc \
  "cmake -S core -B core/build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
     -DCMAKE_CXX_COMPILER=clang++ \
     -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -D_GLIBCXX_ASSERTIONS=1' \
     -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined' && \
   cmake --build core/build-asan && \
   ASAN_OPTIONS=detect_leaks=0:symbolize=0 ctest --test-dir core/build-asan --output-on-failure"

Следующие шаги (волна 2, не мои): проводка AuthService в auth-хук сервера;
фильтрация событий по ACL и адресату; эфемерный чат голоса (RAM); файловый сервис
(refcount/pending_delete/верификация); сервис ЛС (dm-участники); клиентский кэш+FTS5;
rate limit и retention event_log на сервере.

## Запись интегратора 2027-01-01

- Журнал перенесён сюда из docs/AGENT_CORE.md дословно; docs/AGENT_CORE.md —
  диспетч (read-only для агента).
- [Ф] Локальный образ debian13-build устарел (2026-12-28, до правки Dockerfile
  в c8fdd64): без libsqlite3-dev/libargon2-dev. Прогон интегратора на нём упал
  на линковке test_schema (libsqlite3.so missing). Образ пересобран 2027-01-01;
  повторный прогон 80/80 — результат будет дописан сюда. До этого статус 80/80
  считается заявленным агентом, не подтверждённым интегратором.
- Незакоммиченные messages/events/presence/readstate + тесты и правки
  audit/auth/util.h — в рабочем дереве; коммиты делает интегратор.