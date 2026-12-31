AGENT_CLIENT.md — агент «Клиент: надёжность + распил VideoPipeline» (префикс C-)

Миссия: закрыть клиентские остатки ревизии 10 и распилить god-object
VideoPipeline.cpp на модули БЕЗ изменения поведения и QML-API (CONTRACTS §5).
Единственный владелец client/** (кроме client/chat/**).

Читать: AGENTS.md целиком (особенно клиентские разделы, инварианты,
опровергнутые гипотезы, «признано корректным»), CONTRACTS §0/§1/§5,
Спецификация §15, §19. Файлы: client/* целиком.

Этап A — точечные фиксы (каждый — отдельный коммит, малый diff):
1. Остаток B45 (P1): capsfilter формата ставить ВСЕГДА в сетевом режиме
   (убрать условие isMF || isX26x || hasSize для фильтра; videoscale
   оставить по isMF || hasSize). Формат: I420 софт / NV12 железо — как есть.
2. B35 (P2): буферизовать stdout хелпера до '\n', искать READY в целой
   строке. READY-гейт B46 (caps-запрос до сборки пайплайна) НЕ трогать.
3. Env хелпера: QProcessEnvironment копия, GST_DEBUG_FILE хелперу подменять
   на путь с %p (или убирать) — постоянный фикс sharing violation 32.
4. Комментарий над latency: привести в соответствие значению 100; значение
   НЕ менять (решение пользователя).
5. B19: nonce (QUuid) в имени pipe. B33: IsIconic-фильтр в списке окон.
6. B28: стабильный ключ Entry + fail closed при выборе (камера — стабильный
   device.path/props; окно — hwnd + pid, перепроверка IsWindow/pid перед
   стартом; несовпало → ошибка, не тихий захват чужого окна).
7. B42: автообновление списка — bus монитора (gst_device_monitor_get_bus) →
   дебаунс refresh(); работающий источник refresh не портит (проверено).
8. B21: пробу ~17 кодировщиков кэшировать на процесс (ленивая перепроверка).
9. WgcHelper: B29 (add_Closed → чистый выход), B30 (watchdog quit-before-run),
   B31 (Close вне мьютекса через Invoke), B34 (unref на error-путях,
   RoUninitialize/CloseHandle на ранних return). Инварианты: watchdog join
   до разрушения стека; ready/readyTimeoutId только из главного цикла.
10. B32: generation-счётчик ответов портала.

— Пауза: пользователь прогоняет чеклист AGENTS «Как проверять» (B37 выход
без TypeError, B46 матрица + свёрнутое окно ~5 с, B4 чистота эхо, пресеты).
До его подтверждения всё помечать «в дереве, ожидает прогона», не «закрыто».

Этап B — распил (move-only коммиты, поведение не менять):
- client/media/: EncoderCatalog (таблицы кодеков, проба, applyBitrateKbps,
  автобитрейт-проба), SenderBuilder (createServerStages), ReceiveBuilder
  (buildReceiveChain, фолбэк B11).
- client/capture/: VideoSourceModel, WgcHelper-оркестрация, X11Capture,
  ScreenCastPortal.
- client/signaling/: SignalingClient (перенос как есть).
- VideoPipeline.{h,cpp} — фасад: Q_PROPERTY, select/stop/teardown, pollBus.
- CMakeLists.txt обновить; QML не править (API заморожен).
Инварианты переноса: B43-probe на sink-пад первого звена; синхронный
BLOCK-probe + receiveProbeAllowed_; receiveChain_/mainChain_ чистятся до
уничтожения bin; ERROR-ветка pollBus (атрибуция до free, ошибка после
решения о фолбэке); B24 disconnect(this) старому SignalingClient;
createOutput floating/ref_sink по платформам; порядок main.cpp не трогать.

Definition of done: обе сборки зелёные (контейнер + CLANG64); QML работает
без правок; чеклист пользователя этапа A пройден; отчёт по COMMON.

НЕ делать: сигналинг v2, несколько поверхностей (остаток B22), аудио,
simulcast-UI — волна 2. B11-репро (форс Y444) — только инструкцией для
пользователя, самому на железе не «проверять».