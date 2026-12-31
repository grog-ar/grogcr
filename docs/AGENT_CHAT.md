AGENT_CHAT — Текст: Markdown-рендер + локальный кэш (префикс T-)
База: <уточняется у пользователя> · ветка agent/chat · обновлено 2027-01-01
Статус: инкремент 1 ЗАКРЫТ прогоном; инкремент 2 — вендоринг сделан, md4qt собирается, фикс инклюза в дереве, повторная сборка + ctest предстоят.

Сделано
- [Ф] Инкремент 1 закрыт: ctest 2/2 на CLANG64 (clang 23.1.8) и в контейнере
  (GCC 14.2, Qt 6.8.2) — прогон пользователя. Схема/FTS5/tombstone/edit/upsert/
  пагинация/purge/непрочитанные/wipe/транзакции; все фильтры §10, инъекция
  безопасна, кламп limit.
- [Ф] API md4qt сверен по raw-исходникам тега 5.1.3 (parser.h/parser.cpp/doc.h/
  inline_math_parser.h): дефолтный конвейер уже содержит CommonMark+GFM
  (таблицы, зачёркивание, task lists, автолинки) и InlineMathParser; parse не
  бросает; ItemType — namespace-level; ListType — внутри ListItem;
  FootnoteRef::id(); стили — маска opts() (bold/italic/strikethrough).
- [П] Инкремент 2 в дереве: вендоринг-инструкция (VENDOR.md), тонкий CMake
  md4qt, MarkdownRenderer (AST→блоки), tst_markdownrenderer (~24 кейса).
  Компиляция и прогон — у пользователя (команды ниже).

В дереве, ожидает прогона пользователя
- Фикс T9 (инклюз QIODevice) → cmake --build + ctest на обеих средах.
  Вендоринг md4qt 5.1.3 пользователем выполнен, glob подхватил исходники.
  
Находки (T-)
- T1 [Ф] P3 — слева от MATCH нужен идентификатор таблицы messages_fts (учтено).
- T2 [Ф/П] ЗАКРЫТ по факту: драйвер грузится, тесты зелёные. Нюанс: apt сообщил
  «already the newest version» — пакет уже был в образе. Либо образ пересобран
  между прогонами (infra по REQ), либо первый отказ имел другую причину [П].
  Вопрос пользователю: пересобирался ли образ / есть ли пакет в Dockerfile.
- T3/T4 [Ф] ЗАКРЫТЫ: ожидания тестов исправлены, check.h без переносов; зелёные.
- T5 [Ф] P3 — дефолтный MD::Parser уже включает GFM+inline math: кастомизация
  конвейера не нужна (сверено по parser.cpp 5.1.3).
- T6 [П] P3 — семантика opts() на границах стилей и мягкий перенос как '\n'
  в Text::text() — покрыты точными тестами; при расхождении правлю по выводу.
- T7 [Ф] P3 — ListType объявлен ВНУТРИ ListItem (MD::ListItem::Ordered);
  учтено в рендере, иначе была бы ошибка компиляции.
- T8 [П] P3 — YAMLParser в дефолтном конвейере: сообщение, начинающееся с
  front matter «---», может съесть разделитель; тест hr — в середине документа.
  Край редкий, зафиксировано на будущее.
- T9 [Ф] P3 ЗАКРЫТ по коду — MarkdownRenderer.cpp: QIODevice::ReadOnly при
  неполном типе QIODevice (QTextStream даёт только forward-declaration).
  Добавлены #include <QIODevice> и <QStringList>. Прогон CLANG64: вендоренный
  md4qt собрался (43/60 объектов до остановки, ошибок нет), в TU рендера
  clang выдал ровно одну ошибку — остальной файл типово прошёл.

REQ
- REQ → infra: Dockerfile: подтвердить наличие libqt6sql6-sqlite (пакет уже в
  образе на момент повторного прогона); если добавлен по REQ — зафиксировать,
  иначе разобраться с причиной первого отказа QSQLITE (T2).
- REQ → integrator: docs/AGENT_CHAT.md — диспетч, read-only; журнал веду в
  client/chat/AGENT_CHAT.md: подтвердить каноническое место журнала.

Отклонения от CONTRACTS
- Журнал в client/chat/AGENT_CHAT.md, а не docs/ (docs — read-only, диспетч).
- Вендоринг: src/ апстрима переименован в md4qt/ (ради #include <md4qt/...>),
  CMakeLists наш тонкий (апстримный тянет ECM/KDE-хуки и тесты). Обоснование
  в VENDOR.md.
- Мягкий перенос строки рендерится как <br/> (чат, не документ) — осознанное
  решение, в комментарии рендера.

Как проверить
- Вендоринг (bash, из корня): команды из client/chat/third_party/md4qt/VENDOR.md.
- CLANG64: cmake --build client/chat/build-clang64-chat
  && ctest --test-dir client/chat/build-clang64-chat --output-on-failure
- Контейнер: docker run --rm -e LANG=C.UTF-8 -v "$PWD":/work -w /work
  debian13-build bash -c 'cmake -S client/chat -B client/chat/build-deb13-chat
  -G Ninja -DCMAKE_BUILD_TYPE=Debug && cmake --build client/chat/build-deb13-chat
  && ctest --test-dir client/chat/build-deb13-chat --output-on-failure'

Следующие шаги
- Зелёный ctest инкремента 2 → инкремент 3: MockFeed (JSON-lines фикстуры
  конверта CONTRACTS §2) + ChatModel (seq-порядок, непрочитанные, resync).
- Инкремент 4: демо GrogarChatDemo + QML-модуль Grogar.Chat (каналы, ListView,
  ввод с предпросмотром, поиск, image-провайдер эмодзи-заглушек), чеклист.