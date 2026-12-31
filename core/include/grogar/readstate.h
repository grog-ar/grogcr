#pragma once
// Непрочитанные/мьюты (спека §10): last_read_seq, mention_count, muted.
// mention_count считает сервер при доставке упоминаний (ядро не парсит Markdown).
#include "db.h"

namespace grogar {

struct ReadState {
    std::int64_t lastReadSeq = 0;
    int mentionCount = 0;
    bool muted = false;
};

// Монотонно: last_read_seq = max(old, new). При дочитывании до конца канала
// mention_count обнуляется.
Status markRead(Db& db, Id accountId, Id nodeId, std::int64_t lastReadSeq);
// «Прочитать всё»: канал — сам; категория — всё поддерево каналов.
Status markAllRead(Db& db, Id accountId, Id nodeId);
Status setMuted(Db& db, Id accountId, Id nodeId, bool muted);
Status addMentions(Db& db, Id accountId, Id nodeId, int delta);
Result<ReadState> readState(Db& db, Id accountId, Id nodeId);
Result<int> unreadCount(Db& db, Id accountId, Id nodeId); // живые сообщения > last_read

} // namespace grogar