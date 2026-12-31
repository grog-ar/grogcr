#pragma once
// Сообщения (спека §10): nonce-идемпотентность, граф родителей, tombstone,
// реакции/пины, страница истории ≤200 и ≤1 МиБ (§5.4). seq — из event_log (§17).
#include "db.h"
#include <cstddef>
#include <functional>
#include <vector>

namespace grogar {

inline constexpr int kHistoryMaxLimit = 200;
inline constexpr std::size_t kHistoryMaxBytes = 1024 * 1024;

struct MessageInfo {
    Id id = 0;
    Id nodeId = 0;
    Id authorId = 0;
    std::int64_t seq = 0; // seq события message.created в event_log
    TimeMs createdAt = 0;
    TimeMs editedAt = 0;  // 0 = не редактировалось
    TimeMs deletedAt = 0; // 0 = живо; tombstone сохраняет узел графа
    std::string bodyMd;   // исходник Markdown, никогда HTML
    std::string clientNonce;
    std::vector<Id> parents;
};

struct SendRequest {
    Id nodeId = 0;
    std::string body;
    std::vector<Id> parents; // только свой канал
    std::string nonce;       // обязателен, UNIQUE per author
};

struct HistoryPage {
    std::vector<MessageInfo> messages; // seq по убыванию (новые первыми)
    bool hasMore = false;
};

struct ReactionRef {
    std::optional<Id> emojiId; // ровно одно из двух полей
    std::string unicode;
};

struct ReactionInfo {
    Id accountId = 0;
    ReactionRef reaction;
};

class MessagesService {
public:
    explicit MessagesService(Db& db, std::function<TimeMs()> now = {});

    // SEND на узле. Повторный nonce того же автора возвращает СУЩЕСТВУЮЩЕЕ
    // сообщение без нового события (идемпотентность ретраев).
    Result<MessageInfo> send(Id authorId, const SendRequest& req);

    // Только своё, не удалённое; без истории правок.
    Result<MessageInfo> edit(Id actorId, Id messageId, std::string_view newBody);
    // Своё или DELETE_ANY_MESSAGE на узле. Tombstone: тело затереть,
    // реакции/пины снять, вложения удалить (file_refs--). Аудит.
    Status remove(Id actorId, Id messageId);

    Result<MessageInfo> get(Id accountId, Id messageId);
    // beforeSeq=0 — с новейших; limit клампится к [1..200]; страница ≤1 МиБ.
    Result<HistoryPage> history(Id accountId, Id nodeId,
                                std::int64_t beforeSeq, int limit);
    Result<std::vector<Id>> children(Id accountId, Id messageId);

    Status addReaction(Id actorId, Id messageId, const ReactionRef& r);
    Status removeReaction(Id actorId, Id messageId, const ReactionRef& r);
    Result<std::vector<ReactionInfo>> reactions(Id accountId, Id messageId);

    Status pin(Id actorId, Id messageId);   // PIN на узле
    Status unpin(Id actorId, Id messageId);
    Result<std::vector<Id>> pins(Id accountId, Id nodeId);

private:
    Db& db_;
    std::function<TimeMs()> now_;
};

} // namespace grogar