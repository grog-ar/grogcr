#pragma once

// MockFeed — источник ленты событий из JSON-lines фикстур (волна 1, живого сервера нет).
// Конверт — CONTRACTS §2: {"v":2,"ev":"name","seq":N,"d":{...}}.
// Виды: message.created / message.edited / message.deleted / resync_required.
// Неизвестные ev сохраняются как есть (модель их игнорирует), неизвестные поля
// игнорируются — как требует контракт. Строки "//" и пустые пропускаются.
//
// Строка {"v":2,"ev":"mock.directory","d":{"accounts":[...],"nodes":[...]}} —
// НЕ протокол, а справочник фикстуры: авторы и каналы для QueryParser/подписей.
//
// Форма d (контрактом не заморожена, [П] — REQ → integrator на заморозку в волне 2):
//   created: messageId, nodeId, authorId, body, createdAt (мс UTC),
//            parents[], pinned, hasAttachment
//   edited:  messageId, body, editedAt (мс UTC)
//   deleted: messageId, deletedAt (мс UTC)

#include "LocalCache.h"  // MessageRow
#include "QueryParser.h" // SearchDirectories

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace grogar::chat {

struct FeedEvent {
    QString ev;
    qint64 seq = 0; // 0 для событий вне event_log (presence и т.п.)
    QJsonObject d;
};

class MockFeed {
public:
    bool loadFromData(const QByteArray &jsonLines, QString *errOut);
    bool loadFromFile(const QString &path, QString *errOut);

    const QVector<FeedEvent> &events() const { return events_; }
    const SearchDirectories &directories() const { return dirs_; }

    // Полный backfill канала: прогон всех событий ленты, порядок по возрастанию seq.
    // Tombstone остаётся строкой с пустым телом — как в LocalCache.
    QVector<MessageRow> history(qint64 nodeId) const;

    static MessageRow createdRow(const FeedEvent &e, const SearchDirectories &dirs);
    // Ключи справочника в нижнем регистре — логин возвращается в нижнем регистре.
    static QString loginOf(qint64 authorId, const SearchDirectories &dirs);

private:
    bool readDirectory(const QJsonObject &d, QString *errOut);

    QVector<FeedEvent> events_;
    SearchDirectories dirs_;
};

} // namespace grogar::chat