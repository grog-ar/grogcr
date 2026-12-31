AGENT_CHAT.md — агент «Текст: Markdown-рендер + локальный кэш» (префикс T-)

Миссия: изолированный модуль чата client/chat/** с собственным демо-
приложением. Разрабатывается против mock-ленты, живой сервер НЕ нужен.
В существующий клиент не встраивается (проводка — волна 2, интегратор).

Читать: Спецификация §10, §11, §17 (формат событий), §19; CONTRACTS §2;
COMMON. Для образца стиля (read-only): client/Main.qml, client/CMakeLists.txt.

Структура: client/chat/CMakeLists.txt — САМОСТОЯТЕЛЬНЫЙ проект
(cmake -S client/chat), таргет GrogarChatDemo + QML-модуль Grogar.Chat +
ctest. Родительский client/CMakeLists.txt НЕ править.
Зависимости: Qt6 Quick/Sql; md4qt вендорить в client/chat/third_party/md4qt
(проверить git check-ignore; заблокировано → REQ → infra).

Задачи:
1. MarkdownRenderer: md4qt AST → QML-делегаты. Храним исходник, никогда
   HTML. Абзац — Text StyledText из белого списка тегов; код-блок
   (моноширинный + «копировать»); таблица; цитата; ссылка-чип; слот
   инлайн-эмодзи (пока заглушка-картинка); узел $...$ парсить и резервировать,
   НЕ рендерить. Ответы-граф: делегат с чипами родителей и hover-превью
   (данные из mock). CommonMark + GFM-подмножество (таблицы, зачёркивание,
   task lists). Тесты рендера: таблица кейсов md → структура узлов.
2. LocalCache: SQLite (Qt6::Sql) + FTS5 unicode61, префиксный поиск «слово*».
   Схема кэша: messages, fts, read_state. Tombstone-событие → затереть тело
   локально; потеря доступа к каналу → удалить его сообщения. Тесты:
   русский префикс, tombstone-вычистка, пагинация.
3. QueryParser: author:/channel:/subtree:/before:/after:/has:attachment/
   is:pinned → SQL. Тесты на каждый фильтр и комбинации.
4. Mock-лента: JSON-lines фикстуры в формате конверта событий CONTRACTS §2
   (message.created/edited/deleted, seq-курсор, resync_required) + проигрыватель;
   ChatModel поверх неё: порядок строго серверный seq, непрочитанные
   (last_read_seq + mentions), «прочитать всё».
5. GrogarChatDemo: окно — список каналов (mock), ListView сообщений
   (виртуализация), поле ввода с кнопкой предпросмотра рендера, поиск.
   Строки — на русском.

Definition of done: демо собирается в CLANG64 и в контейнере; запускается
пользователем на Windows-десктопе с фикстурами (чеклист в отчёте); ctest
зелёный; ни одного файла вне client/chat/**.

НЕ делать: реальный WS, вложения/загрузки, видео-эмодзи, темы/i18n-каркас,
правка Main.qml/VideoPipeline — всё волна 2+.