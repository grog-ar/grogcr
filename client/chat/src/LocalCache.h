#pragma once

// LocalCache — локальный кэш истории сообщений (SQLite + FTS5, спека §10/§19).
// Волна 1: изолированный модуль, живой сервер не нужен; источник событий —
// mock-лента. Схема: meta, messages, messages_fts (external content), read_state.
// Порядок строго серверный (seq); tombstone затирает тело, узел графа остаётся.
// Класс рассчитан на один поток (поток ChatModel); QSqlDatabase-соединение своё.

#include <QObject>
#include <QSqlDatabase>
#include <QString>
#include <QVector>

#include <optional>

namespace grogar::chat {

struct PreparedSearch; // QueryParser.h

struct MessageRow {
    qint64 id = 0;
    qint64 nodeId = 0;
    qint64 authorId = 0;
    QString authorLogin;
    qint64 seq = 0;
    qint64 createdAtMs = 0;   // UTC, мс; клиентскому времени не доверяем
    qint64 editedAtMs = 0;    // 0 = не редактировалось
    qint64 deletedAtMs = 0;   // 0 = живо; иначе tombstone
    QString bodyMd;           // храним исходник Markdown, никогда HTML
    bool pinned = false;
    bool hasAttachment = false;
    QString parentsJson = QStringLiteral("[]"); // JSON-массив id родителей
};

struct UnreadState {
    qint64 lastReadSeq = 0;
    int mentionCount = 0;
};

class LocalCache : public QObject {
    Q_OBJECT

public:
    explicit LocalCache(QObject *parent = nullptr);
    ~LocalCache() override;

    // path = ":memory:" для тестов. Требует драйвер QSQLITE с FTS5.
    bool open(const QString &path, QString *errOut);
    void close();
    bool isOpen() const { return db_.isOpen(); }

    // События ленты (идемпотентны: повторный created по тому же id — upsert).
    bool applyCreated(const MessageRow &m, QString *errOut);
    bool applyEdited(qint64 id, const QString &bodyMd, qint64 editedAtMs, QString *errOut);
    // Tombstone: тело затирается, пины/вложения снимаются, узел остаётся.
    bool applyDeleted(qint64 id, qint64 deletedAtMs, QString *errOut);
    // Потеря доступа к каналу: сообщения удаляются из кэша (спека §10).
    bool purgeNode(qint64 nodeId, QString *errOut);
    // resync_required: полный backfill, read_state сохраняется.
    bool wipeAllMessages(QString *errOut);

    bool beginTransaction(QString *errOut);
    bool commit(QString *errOut);
    bool rollback(QString *errOut);

    // Страница истории (history.get): по возрастанию seq, включая tombstone.
    // beforeSeq <= 0 — самая новая страница; limit клампится в 1..200.
    QVector<MessageRow> page(qint64 nodeId, qint64 beforeSeq, int limit, QString *errOut) const;
    std::optional<MessageRow> message(qint64 id, QString *errOut) const;
    QVector<MessageRow> search(const PreparedSearch &query, QString *errOut) const;
    qint64 maxSeq(qint64 nodeId = -1) const; // -1 = по всем каналам; 0 если пусто

    // Непрочитанные (Discord-style): свои сообщения не уведомляют; упоминание —
    // @login с границей слова (юникод). markRead до головы канала гасит счётчик.
    bool noteIncoming(const MessageRow &m, qint64 myAccountId, const QString &myLogin, QString *errOut);
    UnreadState unread(qint64 nodeId) const;
    int unreadCount(qint64 nodeId, qint64 myAccountId) const;
    bool markRead(qint64 nodeId, qint64 seq, QString *errOut);
    bool markAllRead(QString *errOut);

private:
    bool execSchema(QString *errOut);
    bool execSql(const QString &sql, QString *errOut) const;

    QSqlDatabase db_;
    QString connectionName_;
};

} // namespace grogar::chat