#pragma once
// event_log (спека §17): мутация+событие одной транзакцией; курсор since=seq;
// слишком старый курсор → resync_required. Presence сюда НЕ пишется.
#include "db.h"
#include <vector>

namespace grogar {

struct Event {
    std::int64_t seq = 0;
    TimeMs at = 0;
    std::string kind;        // "message.created", "role.assigned", …
    std::string payloadJson; // объект-payload (конверт v2 добавляет сервер)
};

struct SyncPage {
    std::vector<Event> events; // seq по возрастанию, строго > since
    bool resyncRequired = false;
    std::int64_t latestSeq = 0;
};

// Вызывать ВНУТРИ транзакции мутирующего сервиса (Tx вызывающей стороны).
Result<std::int64_t> appendEvent(Db& db, std::string_view kind,
                                 std::string_view payloadJson,
                                 TimeMs at = nowMs());
Result<std::int64_t> latestSeq(Db& db);

// limit клампится к [1..1000]. resyncRequired: между since и началом журнала
// есть дыра (журнал обрезан) либо журнал пуст при since>0.
Result<SyncPage> readSince(Db& db, std::int64_t since, int limit);

// Обслуживание: обрезка журнала до seq (не включая). После неё старые
// курсоры дают resync_required. Волна 1: вызывается только вручную/тестами.
Status pruneBefore(Db& db, std::int64_t seq);

} // namespace grogar