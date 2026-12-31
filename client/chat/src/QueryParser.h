#pragma once

// QueryParser — разбор поискового запроса в SQL по локальному кэшу (спека §10).
// Фильтры: author: channel: subtree: before: after: has:attachment is:pinned.
// Остальные слова — префиксный FTS-поиск («слово*», unicode61, без морфологии).
// Значения передаются только через bind — пользовательский текст в SQL не попадает.
// Неизвестный фильтр (color:red) трактуется как обычный поисковый термин.
// before:YYYY-MM-DD → строго до начала даты (UTC); after:YYYY-MM-DD → со следующего дня.

#include <QHash>
#include <QString>
#include <QVariantList>

namespace grogar::chat {

// Справочники mock-ленты: ключи — в нижнем регистре.
struct SearchDirectories {
    QHash<QString, qint64> authorByLogin;  // login → accountId
    QHash<QString, qint64> channelByName;  // имя канала → nodeId
    QHash<qint64, qint64> parentOf;        // nodeId → parentNodeId (для subtree:)
};

struct PreparedSearch {
    bool valid = true;
    QString note;          // причина отказа (по-русски, для UI)
    QString sql;
    QVariantList binds;
};

class QueryParser {
public:
    // limit клампится в 1..200 (предохранитель страницы, спека §5.4).
    static PreparedSearch parse(const QString &query, const SearchDirectories &dirs, int limit = 50);
};

} // namespace grogar::chat