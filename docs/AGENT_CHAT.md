AGENT_CHAT — агент «Текст: Markdown-рендер, кэш, ChatModel, QML-демо» (префикс T-)

Диспетч интегратора · обновлено 2027-01-01
База: b7200c5 (main) + рабочее дерево: незакоммиченные MockFeed/ChatModel/fixtures/
тесты и правки MarkdownRenderer. Коммиты делает интегратор, не агент.
Журнал: client/chat/AGENT_CHAT.md. Решение интегратора 2027-01-01 (закрывает REQ
о месте журнала): docs/AGENT_CHAT.md — диспетч, read-only для агента; журнал —
в корне своего пути владения (CONTRACTS §1). Прежний журнал перенесён туда дословно.
Читать: COMMON.md, CONTRACTS.md (§0/§1/§2), AGENTS.md ревизия 10 (стиль, потолки),
Спецификация.md §10, свой журнал.

Срез состояния (проверка интегратора 2027-01-01)
- [Ф] Инкременты 1–2 и срез 1 инкремента 3 закрыты: LocalCache/QueryParser/
  MarkdownRenderer/MockFeed зелёные. Подтверждено прогоном интегратора на
  CLANG64: tst_localcache, tst_queryparser, tst_markdownrenderer, tst_mockfeed — Passed.
- [Ф] НОВОЕ T19 P1: tst_chatmodel ПАДАЕТ на CLANG64 — tst_chatmodel.cpp:147,
  сценарий «resync»: model.search("author:ivan") → model.resync() не возвращает
  ленту к {1,2,4,6}. Все сценарии до «порядок seq и идемпотентность» включительно
  зелёные (OK-маркеры в логе). ChatModel в дереве, но НЕ принят.
- [Ф] T2 закрыт по причине: локальный образ debian13-build устарел (2026-12-28,
  до правки Dockerfile в c8fdd64) — плагина QSQLITE не было. Интегратор пересобрал
  образ 2027-01-01; libqt6sql6-sqlite в Dockerfile есть. Контейнерный прогон на
  свежем образе — см. журнал (результат добавляет интегратор).
- [Ф] Семантика md4qt сверена по исходникам тега 5.1.3 (журнал, раздел «Сделано»).

Задачи (по порядку)
1. T19: починить resync в ChatModel (после wipe+backfill лента должна вернуться
   к полному набору по seq; режим поиска сбрасывается). Если ошибка в ожидании
   теста — обосновать по CONTRACTS/спеке и исправить тест, не молча.
   Критерий: ctest 5/5 на CLANG64 И в контейнере debian13-build.
2. Инкремент 4: GrogarChatDemo + QML-модуль Grogar.Chat — сайдбар каналов с
   бейджами, ListView сообщений (виртуализация), делегаты по блокам рендера
   (абзац StyledText, код-блок с «копировать», таблица, цитата, список, hr),
   чипы родителей с hover-превью, поле ввода с предпросмотром, строка поиска,
   кнопки ленты (шаг/проиграть всё/resync/потеря доступа), image-провайдер
   эмодзи-заглушек. Финальный чеклист запуска на Windows-десктопе — пользователю.
3. Журнал client/chat/AGENT_CHAT.md поддерживать актуальным (скелет COMMON).

REQ: решения и открытые
- Закрыт: место журнала — client/chat/AGENT_CHAT.md (решение интегратора выше).
- Закрыт: T2 → infra — причина найдена (устаревший образ), политика свежести
  заложена в диспетч infra.
- Открыт T15 → integrator: заморозка формы d для message.created/edited/deleted
  и ответа history.get в CONTRACTS §2 — решение интегратора при слиянии волны 1.
  До заморозки форма MockFeed — мок, не протокол; в QML-демо не распространять
  её как контракт.

Инварианты / не делать
- Конверт CONTRACTS §2 не менять; неизвестные поля игнорировать.
- Публичные API LocalCache/QueryParser/MarkdownRenderer — только additive;
  иначе REQ → integrator.
- Вендоринг md4qt не трогать (VENDOR.md): src/ апстрима = md4qt/, тонкий CMakeLists.
- Мягкий перенос как <br/> — принятое отклонение (чат, не документ).
- Тесты: assert + CTest, без новых фреймворков (COMMON).

Как проверить
- CLANG64 (bash): cmake --build client/chat/build-clang64-chat
  && ctest --test-dir client/chat/build-clang64-chat --output-on-failure
- Контейнер (образ ОБЯЗАТЕЛЬНО свежий, см. диспетч infra):
  docker run --rm -e LANG=C.UTF-8 -v "$PWD":/work -w /work debian13-build
  bash -c 'cmake -S client/chat -B client/chat/build-deb13-chat -G Ninja
  -DCMAKE_BUILD_TYPE=Debug && cmake --build client/chat/build-deb13-chat
  && ctest --test-dir client/chat/build-deb13-chat --output-on-failure'
- При расхождении кейса рендера в логе ASCII-дамп «FAIL case N / MD / EXPECTED /
  ACTUAL» — присылать целиком.
