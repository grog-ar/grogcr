AGENT_CHAT — Текст: Markdown-рендер + локальный кэш (префикс T-)
База: <в диспетче не указана — уточняется у пользователя> · ветка agent/chat · обновлено 2027-01-01
Статус: инкремент 1 закрыт прогоном; инкремент 2 — кэш/поиск зелёные, md4qt собирается,
рендер правится по фактам апстрима; повторный ctest предстоит на обеих средах.

Сделано
- [Ф] Инкремент 1 закрыт прогоном пользователя: ctest 2/2 на CLANG64 (clang 23.1.8)
  и в контейнере (GCC 14.2, Qt 6.8.2). Схема/FTS5/tombstone/edit/upsert/пагинация/
  purge/непрочитанные/wipe/транзакции; все фильтры §10, инъекция безопасна, кламп limit.
- [Ф] md4qt вендорен (тег 5.1.3, MIT), собирается и линкуется на CLANG64;
  tst_localcache/tst_queryparser зелёные вместе с ним.
- [Ф] Прогон рендера: кейсы 1–6 прошли (пустой ввод, абзац, инлайн-стили,
  жирный+курсив, экранирование, инлайн-код с HTML).
- [Ф] Семантика md4qt сверена по исходникам тега 5.1.3 (не по памяти):
  * doc.cpp: Link::Link() : m_img(new Image); LinkBase::LinkBase() : m_p(new Paragraph)
    — img()/p() ненулевые ВСЕГДА, судить по isEmpty()/url(), не по указателю.
  * autolink_parser.cpp: для <url> зовётся только setUrl — p() пуст, text() пуст.
  * visitor.cpp: мягкий перенос = соседние узлы на разных строках; обходчик вставляет
    перевод строки по условию startLine() != endLine() предыдущего.
  * hard_line_break_parser.cpp: жёсткий перенос (2 пробела или '\' в конце) → LineBreak.
  * table_parser.cpp: rows() включает заголовок как rows[0]; "---" → AlignLeft,
    ":-:" → AlignCenter.
  * fenced_code_parser.cpp: хвостового '\n' в Code::text() нет; Code(text, fensed, inl).
  * list_parser.cpp: маркер [x] пропускается потоком → текст пункта без маркера;
    setStartNumber(num) для нумерованных.
  * inline_math_parser.cpp: $...$ и $$...$$, expr() без долларов, isInline() при одном $.
  * parser.cpp: дефолтный конвейер уже содержит GFM (таблицы, зачёркивание, task lists,
    автолинки) и InlineMathParser — кастомизация не нужна.

В дереве, ожидает прогона пользователя
- Фиксы T11 (содержимое Link/Image вместо указателей), мягкий перенос по позициям,
  чип картинки без вложенной <a>; ASCII-дамп расхождений в тесте; новый кейс
  «ссылка-картинка». Повторный cmake --build + ctest на CLANG64 и в контейнере.

Находки (T-)
- T1 [Ф] P3 ЗАКРЫТ — слева от MATCH нужен идентификатор таблицы messages_fts,
  алиас join'а SQLite отвергает. Учтено в QueryParser.
- T2 [Ф/П] P3 — QSQLITE не грузился в первом прогоне контейнера; во втором пакете
  libqt6sql6-sqlite «already the newest version», тесты зелёные. Причина первого
  отказа не установлена [П]: образ пересобирался или отказ был иной. Вопрос открыт.
- T3/T4 [Ф] P3 ЗАКРЫТЫ — неверные ожидания тестов кэша/поиска исправлены,
  check.h без backslash-переносов; прогоны зелёные.
- T5 [Ф] P3 — дефолтный MD::Parser уже включает GFM+inline math (см. выше).
- T6 [Ф] P3 ЗАКРЫТ — мягкий перенос: не '\n' внутри Text, а отдельные узлы;
  рендер повторяет приём visitor.cpp по позициям startLine/endLine.
- T7 [Ф] P3 — ListType объявлен ВНУТРИ ListItem (MD::ListItem::Ordered).
- T8 [П] P3 — YAMLParser в дефолтном конвейере: сообщение, начинающееся с
  front matter «---», может съесть разделитель. Кейс hr взят в середине документа.
- T9 [Ф] P3 ЗАКРЫТ прогоном — QIODevice::ReadOnly требовал полного типа:
  добавлены #include <QIODevice>, <QStringList>; сборка и линковка прошли.
- T10 [Ф] P3 ЗАКРЫТ — лишняя '}' в ожидании task-list (каскад из 14 ошибок);
  кейсы списков переведены на хелперы listItem/taskItem.
- T11 [Ф] P2 — img()/p() у md4qt ненулевые по умолчанию: рендер печатал
  «[изображение: ]» вместо подписи обычной ссылки. Исправлено проверкой
  содержимого; подпись берётся из p() → text() → url() (автолинк).
- T12 [Ф] P3 — консоль Windows глотает кириллицу в логе qDebug: расхождения
  нечитаемы. Дамп переведён в ASCII с \uXXXX, кейсы пронумерованы.
- T13 [Ф] P3 — вложенные <a> для ссылки-картинки недопустимы: imageChip
  возвращает только текст чипа, ссылку навешивает вызывающий.

REQ
- REQ → infra: Dockerfile: подтвердить наличие libqt6sql6-sqlite и причину
  первого отказа QSQLITE (T2): нужно знать, воспроизводим ли отказ на чистом образе.
- REQ → integrator: docs/AGENT_CHAT.md — диспетч, read-only; журнал веду в
  client/chat/AGENT_CHAT.md: подтвердить каноническое место журнала.

Отклонения от CONTRACTS
- Журнал в client/chat/AGENT_CHAT.md, а не docs/ (docs — read-only, диспетч).
- Вендоринг: src/ апстрима переименован в md4qt/ (ради #include <md4qt/...>),
  CMakeLists наш тонкий (апстримный тянет ECM/KDE-хуки и тесты). Обоснование в VENDOR.md.
- Мягкий перенос строки рендерится как <br/> (чат, не документ) — осознанное
  решение, в комментарии рендера; приём вставки — как в visitor.cpp апстрима.

Как проверить
- CLANG64 (bash): cmake --build client/chat/build-clang64-chat
  && ctest --test-dir client/chat/build-clang64-chat --output-on-failure
- Контейнер: docker run --rm -e LANG=C.UTF-8 -v "$PWD":/work -w /work debian13-build
  bash -c 'cmake -S client/chat -B client/chat/build-deb13-chat -G Ninja
  -DCMAKE_BUILD_TYPE=Debug && cmake --build client/chat/build-deb13-chat
  && ctest --test-dir client/chat/build-deb13-chat --output-on-failure'
- При расхождении кейса в логе будет «FAIL case N / MD / EXPECTED / ACTUAL»
  ASCII-дампом — прислать его целиком.

Следующие шаги
- Зелёный ctest инкремента 2 → инкремент 3: MockFeed (JSON-lines фикстуры конверта
  CONTRACTS §2: message.created/edited/deleted, seq-курсор, resync_required) +
  ChatModel (порядок строго seq, непрочитанные, «прочитать всё») + тесты.
- Инкремент 4: GrogarChatDemo + QML-модуль Grogar.Chat (каналы, ListView, ввод
  с предпросмотром, поиск, image-провайдер эмодзи-заглушек), чеклист для пользователя.