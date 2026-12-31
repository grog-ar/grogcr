AGENT_SERVER.md — агент «Сервер: от эхо к multi-party SFU» (префикс S-)

Миссия: server/ из эхо-сервера в SFU комнаты «1» с сигналингом v2 по
CONTRACTS §3, плюс закрытие серверных багов ревизии 10. Ты единственный
владелец server/**, включая CMakeLists и test/.

Читать: AGENTS.md (серверные разделы, инварианты, опровергнутые гипотезы),
CONTRACTS §0/§2/§3/§6, Спецификация §3, §5, §15, §17.
Файлы: server/* целиком.

Задачи по порядку (каждая — коммит с ID):
1. Гигиена: B47 (json::sax_parse с точной глубиной ≤32, юнит-тест обхода
   строкой с '}' — репро в AGENTS «Как проверять»); B16 (red/ulpfec
   регистронезависимо); B26 (валидация mlineIndex); B10 (валидация порта,
   try/catch конструктора WebSocketServer); B17 (сверка serverSsrc/clientSsrc);
   B8 (порядок уничтожения в main.cpp: состояние ДО server); B27 (graceful
   shutdown: SIGINT/SIGTERM → close всем сессиям, потом сервер).
2. B7: аудит вызовов libdatachannel под mutex_. Конкретный путь из AGENTS:
   handleOffer держит лок через setRemoteDescription → синхронный
   onStateChange → close() → дедлок [П]. Перестроить: PC собирается локально,
   setRemoteDescription вне лока, публикация под локом с повторной проверкой
   closed_. Инвариант close() (своп под локом, закрытие снаружи) не ломать.
   B25: отложенное уничтожение PC (очередь + дренаж в главном цикле).
3. Юнит-тесты (assert + CTest, таргет в server/CMakeLists): Rtp — синтетические
   RTP всех кодеков, RED, padding/CSRC/extension, усечённые; GopCache — первый
   GOP до IDR, переполнение, два ключевых подряд, бюджет. B18: полнота IRAP
   (H.264 BLA 16–18, HEVC CRA/BLA, AV1 — semantics бита N) — фикс + тесты.
4. Сигналинг v2 по CONTRACTS §3: детект v1/v2 первым фреймом; v1-эхо и его
   лимиты B9 НЕ трогать. Лимиты v2, hello/ping, auth-хук (дефолт dev),
   исходящий cap 256 КиБ. Конфиг: --config <json> + флаги (--insecure-dev,
   --port, --announce-ip сохранить); server.info из конфига (дефолты спеки §5.1).
5. Комната «1»: реестр Room/Stream/Leg. Per-leg подмена SSRC; при старте из
   кэша и переключении слоя — непрерывность seq/timestamp (offset на leg).
   Кэш GOP включить ТОЛЬКО для подписчиков: low-only, cap 2 МиБ/стрим,
   глобальный бюджет 24 МиБ (конфиг) — остаток B4. Агрегация PLI/FIR
   per-stream/per-layer, троттлинг 250 мс сохранить. B15 закрыт по построению:
   на publish-ноге принимать только SSRC издателя. Форвардинг N ногам;
   0-копий B4 относился к эхо — per-leg rewrite требует копии на ногу,
   это нормально, задокументировать в отчёте.
6. Smoke-скрипт server/test/v2_smoke.py (python + websockets): hello →
   room.join → publish → subscribe вторым клиентом → setLayer → unsubscribe;
   проверки лимитов по критерию «текст error + факт закрытия» (НЕ исключение).

Definition of done: сборка в контейнере зелёная; ctest зелёный (перечислить);
v1-эхо не регрессировало (чеклист пользователя: эхо Windows HEVC + Debian
H.264, картинка чистая); v2 smoke проходит на VPS/WSL; отчёт по скелету COMMON.

НЕ делать: RTX-SSRC (CONTRACTS §0), simulcast-отправку, TLS/uWS, аудио
(но в реестре предусмотреть поле media kind, чтобы аудио волны 2 не ломало
структуры), один PC на клиента (волна 2). Железо проверяет пользователь.