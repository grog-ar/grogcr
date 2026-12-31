CONTRACTS.md — замороженные интерфейсы волны 1 (менять нельзя; правки — REQ → integrator)

§0. Уже принятые решения (не переобсуждать агентам)
- Лицензия GPL-3.0-or-later принята (спека §21) — запрет AGENTS на GPL снят.
- RTX отдельным SSRC НЕ делаем в волне 1: действует generic NACK тем же
  SSRC (AGENTS ревизия 10). Спека §15.3 — цель после замеров потерь. FEC 25%.
- «Один PC на клиента» (спека §15.1) — цель волны 2. В волне 1: один
  PeerConnection на (клиент, стрим): publish-PC и каждый subscribe-PC
  отдельно. Renegotiation не требуется. Отклонение осознанное.
- Simulcast: сервер волну 1 делает layer-ready (реестр слоёв, кэш low,
  агрегация PLI per-layer), отправитель двух слоёв — клиент волны 2.
- Markdown-парсер: md4qt (MIT). Вопрос спеки закрыт для волны 1.
- Этапы спеки — порядок интеграции. Ядро данных и текст пишутся заранее
  как изолированные модули БЕЗ проводки в живой сервер/клиент.

§1. Карта владения (писать можно только в свои пути)
| Агент | Префикс находок | Владеет |
| server | S- | server/** |
| core   | D- | core/** (новый каталог) |
| client | C- | client/** КРОМЕ client/chat/** |
| chat   | T- | client/chat/** (новый каталог) |
| infra  | I- | Dockerfile, build_*.sh, tools/**, .github/**, packaging/**, scripts/**, .gitignore |
Read-only для всех: AGENTS.md, README.md, Спецификация.md, docs/parallel/**,
чужие пути. Глобальные баги B1…B47 закрывает только владелец пути.

§2. Протокол v2 — конверт (из спеки §17, дословно)
Запрос:  {"v":2,"id":42,"m":"method","p":{…}}
Ответ:   {"v":2,"id":42,"ok":true,"r":{…}} | {"v":2,"id":42,"ok":false,"e":{"code":"…",…}}
Событие: {"v":2,"ev":"name","seq":N,"d":{…}}   (seq — только для событий из event_log)
Неизвестные поля игнорируются. Ошибки — кодами (FORBIDDEN, NOT_FOUND, RATE_LIMITED, …).

§3. Медиаметоды v2 (владелец реализации: server; клиент v2 — волна 2 по его отчёту)
Детект версии: первый фрейм — JSON-объект; есть "v"≥2 → сессия v2; иначе
legacy v1 echo ({"type":"offer"…}) — код v1 НЕ ломать, лимиты B9 как есть.
- hello p:{proto:2, token:""} → r:{server:{egressBudgetMbps, egressNowMbps,
  maxStreamsPerChannel, defaultLayer, fecPercentage}, accountId|null}.
  Волна 1: --insecure-dev принимает пустой токен; иначе FORBIDDEN.
- ping → r:{pong:true}. Heartbeat 15 с, idle-дедлайн 45 с.
- room.join p:{room:"1"} → r:{streams:[{streamId, publisherId, layers, codec}]}
  (волна 1: комната "1" hardcoded).
- stream.publish p:{sdp} → r:{streamId, sdp}. Клиент — offer sendrecv video.
- stream.subscribe p:{streamId, layer:"low"|"high"} → r:{sdp}.
  Клиент — offer recvonly; сервер answer со своим per-leg SSRC.
- stream.unsubscribe p:{streamId} → r:{}.
- stream.setLayer p:{streamId, layer} → r:{}; сервер: PLI издателю + кэш/IDR,
  непрерывность seq/timestamp на leg сохраняется (пересчёт offset).
- ice.candidate p:{streamId, candidate, mid, mlineIndex} — в обе стороны;
  сервер→клиент как ev:"ice.candidate" с теми же полями в d.
- События комнаты: ev:"stream.started"/"stream.stopped" d:{streamId, publisherId}.
Лимиты v2 (спека §5.4): фрейм ≤1 МиБ; offer ≤64 КиБ; глубина JSON ≤32 точным
sax-счётчиком (фикс B47); rate ≤50 сообщений/с; исходящая очередь ≤256 КиБ →
разрыв (rtc::WebSocket::bufferedAmount(), если есть в v0.25.0; иначе REQ).
Auth-хук: сервер хранит std::function<std::optional<AuthInfo>(std::string token)>;
AuthInfo{uint64_t accountId; std::string login; uint64_t globalPerms;} —
структура заморожена. Волна 1: дефолт allow-all в --insecure-dev, иначе отказ.
Проводку core::AuthService делает интегратор в волне 2.

§4. Ядро данных (core) — контракт поставки
Статическая библиотека grogar-core, без Qt и без сокетов. Схема БД — спека
§18 ДОСЛОВНО (таблицы/поля/enum), миграции через meta.schema_version.
Публичные заголовки core/include/grogar/*.h создаёт агент core первым
коммитом; дальше изменения только additive. ACL — чистая функция
effectivePerms по алгоритму спеки §8.2 (сначала @everyone, deny побеждает,
глубже перекрывает; owner обходит). event_log: мутация+событие в одной
транзакции; курсор since=seq; слишком старый → resync_required.
Потребители (сервер, клиентский кэш) подключаются в волне 2 — агент core
никого не ждёт и никуда не встраивается.

§5. Клиентский QML-API заморожен (агент client)
VideoPipeline: имена/типы Q_PROPERTY и сигналов не переименовывать и не
удалять (active, pending, pendingMessage, error, currentSource, codecChain,
serverEnabled, serverAddress, encoderChoice, resolutionChoice, bitrateKbps,
videoItem, encoderOptions, resolutionOptions; методы select/stop).
Добавлять — можно. Main.qml/SourcePicker.qml/VideoSurface*.qml должны
работать без правок после распила. Внутренняя декомпозиция — свобода агента.

§6. Серверные C++ API
rtp:: свободные функции (Rtp.h) — сигнатуры не менять, только добавлять.
GopCache — существующий API сохранить; лимиты/бюджет — additive параметры
конструктора с дефолтами. Кэш в эхо (v1) остаётся выключенным.

§7. Формат REQ и слияние
REQ → адресат: файл: изменение: зачем. Отклонение от контракта допустимо
только с записью в «Отклонения» и обоснованием; интегратор вправе откатить.
Слияние делает интегратор: проверка карты владения по diff, разбор REQ,
обновление AGENTS.md (ревизия 11) и CONTRACTS v2, задачи волны 2.