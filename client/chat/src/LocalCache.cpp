#include "LocalCache.h"
#include "QueryParser.h"

#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>

namespace grogar::chat {

namespace {

quint64 s_connectionCounter = 0;

bool fail(QString *errOut, const QString &text)
{
    if (errOut)
        *errOut = text;
    return false;
}

MessageRow readRow(const QSqlQuery &q)
{
    MessageRow m;
    m.id = q.value(QStringLiteral("id")).toLongLong();
    m.nodeId = q.value(QStringLiteral("node_id")).toLongLong();
    m.authorId = q.value(QStringLiteral("author_id")).toLongLong();
    m.authorLogin = q.value(QStringLiteral("author_login")).toString();
    m.seq = q.value(QStringLiteral("seq")).toLongLong();
    m.createdAtMs = q.value(QStringLiteral("created_at")).toLongLong();
    m.editedAtMs = q.value(QStringLiteral("edited_at")).toLongLong();
    m.deletedAtMs = q.value(QStringLiteral("deleted_at")).toLongLong();
    m.bodyMd = q.value(QStringLiteral("body_md")).toString();
    m.pinned = q.value(QStringLiteral("pinned")).toInt() != 0;
    m.hasAttachment = q.value(QStringLiteral("has_attachment")).toInt() != 0;
    m.parentsJson = q.value(QStringLiteral("parents_json")).toString();
    return m;
}

} // namespace

LocalCache::LocalCache(QObject *parent)
    : QObject(parent)
{
}

LocalCache::~LocalCache()
{
    close();
}

bool LocalCache::open(const QString &path, QString *errOut)
{
    close();
    connectionName_ = QStringLiteral("grogar-chat-%1").arg(++s_connectionCounter);
    db_ = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName_);
    db_.setDatabaseName(path);

    if (!db_.open()) {
        const QString text = db_.lastError().text();
        close();
        return fail(errOut, QStringLiteral("Не открылась БД кэша: ") + text);
    }

    // FTS5 обязателен (спека §10). Проверяем пробной таблицей до создания схемы.
    QSqlQuery probe(db_);
    if (!probe.exec(QStringLiteral("CREATE VIRTUAL TABLE temp.fts_probe USING fts5(x)"))) {
        const QString text = probe.lastError().text();
        close();
        return fail(errOut, QStringLiteral(
            "SQLite драйвер без FTS5 (нужен libqt6sql6-sqlite / SQLite с FTS5): ") + text);
    }
    probe.exec(QStringLiteral("DROP TABLE temp.fts_probe"));

    if (!execSchema(errOut)) {
        close();
        return false;
    }
    return true;
}

void LocalCache::close()
{
    if (db_.isValid())
        db_.close();
    db_ = QSqlDatabase();
    if (!connectionName_.isEmpty()) {
        QSqlDatabase::removeDatabase(connectionName_);
        connectionName_.clear();
    }
}

bool LocalCache::execSql(const QString &sql, QString *errOut) const
{
    QSqlQuery q(db_);
    if (!q.exec(sql))
        return fail(errOut, q.lastError().text() + QStringLiteral(" | SQL: ") + sql);
    return true;
}

bool LocalCache::execSchema(QString *errOut)
{
    // Схема v1. FTS — external content поверх messages, чистка триггерами.
    static const QStringList statements = {
        QStringLiteral("CREATE TABLE IF NOT EXISTS meta("
                       "key TEXT PRIMARY KEY, value TEXT NOT NULL)"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS messages("
                       "id INTEGER PRIMARY KEY,"
                       "node_id INTEGER NOT NULL,"
                       "author_id INTEGER NOT NULL,"
                       "author_login TEXT NOT NULL DEFAULT '',"
                       "seq INTEGER NOT NULL UNIQUE,"
                       "created_at INTEGER NOT NULL,"
                       "edited_at INTEGER NOT NULL DEFAULT 0,"
                       "deleted_at INTEGER NOT NULL DEFAULT 0,"
                       "body_md TEXT NOT NULL DEFAULT '',"
                       "pinned INTEGER NOT NULL DEFAULT 0,"
                       "has_attachment INTEGER NOT NULL DEFAULT 0,"
                       "parents_json TEXT NOT NULL DEFAULT '[]')"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_messages_node_seq "
                       "ON messages(node_id, seq)"),
        QStringLiteral("CREATE VIRTUAL TABLE IF NOT EXISTS messages_fts USING fts5("
                       "body_md, content='messages', content_rowid='id', "
                       "tokenize='unicode61')"),
        QStringLiteral("CREATE TRIGGER IF NOT EXISTS messages_ai AFTER INSERT ON messages BEGIN "
                       "INSERT INTO messages_fts(rowid, body_md) VALUES(new.id, new.body_md); END"),
        QStringLiteral("CREATE TRIGGER IF NOT EXISTS messages_ad AFTER DELETE ON messages BEGIN "
                       "INSERT INTO messages_fts(messages_fts, rowid, body_md) "
                       "VALUES('delete', old.id, old.body_md); END"),
        QStringLiteral("CREATE TRIGGER IF NOT EXISTS messages_au AFTER UPDATE ON messages BEGIN "
                       "INSERT INTO messages_fts(messages_fts, rowid, body_md) "
                       "VALUES('delete', old.id, old.body_md); "
                       "INSERT INTO messages_fts(rowid, body_md) VALUES(new.id, new.body_md); END"),
        QStringLiteral("CREATE TABLE IF NOT EXISTS read_state("
                       "node_id INTEGER PRIMARY KEY,"
                       "last_read_seq INTEGER NOT NULL DEFAULT 0,"
                       "mention_count INTEGER NOT NULL DEFAULT 0)"),
        QStringLiteral("INSERT OR IGNORE INTO meta(key, value) VALUES('schema_version', '1')")
    };

    for (const QString &sql : statements)
        if (!execSql(sql, errOut))
            return false;

    QSqlQuery q(db_);
    if (!q.exec(QStringLiteral("SELECT value FROM meta WHERE key='schema_version'")) || !q.next())
        return fail(errOut, QStringLiteral("Не читается schema_version кэша"));
    if (q.value(0).toInt() > 1)
        return fail(errOut, QStringLiteral("Схема кэша новее поддерживаемой (v1)"));
    return true;
}

bool LocalCache::applyCreated(const MessageRow &m, QString *errOut)
{
    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral(
            "INSERT INTO messages(id,node_id,author_id,author_login,seq,created_at,"
            "edited_at,deleted_at,body_md,pinned,has_attachment,parents_json) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?,?) "
            "ON CONFLICT(id) DO UPDATE SET "
            "node_id=excluded.node_id, author_id=excluded.author_id, "
            "author_login=excluded.author_login, seq=excluded.seq, "
            "created_at=excluded.created_at, edited_at=excluded.edited_at, "
            "deleted_at=excluded.deleted_at, body_md=excluded.body_md, "
            "pinned=excluded.pinned, has_attachment=excluded.has_attachment, "
            "parents_json=excluded.parents_json")))
        return fail(errOut, q.lastError().text());
    q.addBindValue(m.id);
    q.addBindValue(m.nodeId);
    q.addBindValue(m.authorId);
    q.addBindValue(m.authorLogin);
    q.addBindValue(m.seq);
    q.addBindValue(m.createdAtMs);
    q.addBindValue(m.editedAtMs);
    q.addBindValue(m.deletedAtMs);
    q.addBindValue(m.bodyMd);
    q.addBindValue(m.pinned ? 1 : 0);
    q.addBindValue(m.hasAttachment ? 1 : 0);
    q.addBindValue(m.parentsJson);
    if (!q.exec())
        return fail(errOut, q.lastError().text());
    return true;
}

bool LocalCache::applyEdited(qint64 id, const QString &bodyMd, qint64 editedAtMs, QString *errOut)
{
    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral(
            "UPDATE messages SET body_md=?, edited_at=? WHERE id=? AND deleted_at=0")))
        return fail(errOut, q.lastError().text());
    q.addBindValue(bodyMd);
    q.addBindValue(editedAtMs);
    q.addBindValue(id);
    if (!q.exec())
        return fail(errOut, q.lastError().text());
    return true; // отсутствующий id — no-op (события могут прийти раньше backfill)
}

bool LocalCache::applyDeleted(qint64 id, qint64 deletedAtMs, QString *errOut)
{
    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral(
            "UPDATE messages SET body_md='', deleted_at=?, pinned=0, has_attachment=0 "
            "WHERE id=?")))
        return fail(errOut, q.lastError().text());
    q.addBindValue(deletedAtMs);
    q.addBindValue(id);
    if (!q.exec())
        return fail(errOut, q.lastError().text());
    return true;
}

bool LocalCache::purgeNode(qint64 nodeId, QString *errOut)
{
    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral("DELETE FROM messages WHERE node_id=?")))
        return fail(errOut, q.lastError().text());
    q.addBindValue(nodeId);
    if (!q.exec())
        return fail(errOut, q.lastError().text());
    return true;
}

bool LocalCache::wipeAllMessages(QString *errOut)
{
    return execSql(QStringLiteral("DELETE FROM messages"), errOut);
}

bool LocalCache::beginTransaction(QString *errOut) { return execSql(QStringLiteral("BEGIN"), errOut); }
bool LocalCache::commit(QString *errOut) { return execSql(QStringLiteral("COMMIT"), errOut); }
bool LocalCache::rollback(QString *errOut) { return execSql(QStringLiteral("ROLLBACK"), errOut); }

QVector<MessageRow> LocalCache::page(qint64 nodeId, qint64 beforeSeq, int limit, QString *errOut) const
{
    limit = qBound(1, limit, 200); // предохранитель страницы истории (спека §5.4)
    QSqlQuery q(db_);
    // Две ветки вместо повторного bind одного и того же beforeSeq.
    if (beforeSeq > 0) {
        if (!q.prepare(QStringLiteral(
                "SELECT * FROM messages WHERE node_id=? AND seq<? ORDER BY seq DESC LIMIT ?")))
            return fail(errOut, q.lastError().text()), QVector<MessageRow>{};
        q.addBindValue(nodeId);
        q.addBindValue(beforeSeq);
        q.addBindValue(limit);
    } else {
        if (!q.prepare(QStringLiteral(
                "SELECT * FROM messages WHERE node_id=? ORDER BY seq DESC LIMIT ?")))
            return fail(errOut, q.lastError().text()), QVector<MessageRow>{};
        q.addBindValue(nodeId);
        q.addBindValue(limit);
    }
    if (!q.exec()) {
        fail(errOut, q.lastError().text());
        return {};
    }
    QVector<MessageRow> out;
    while (q.next())
        out.append(readRow(q));
    std::reverse(out.begin(), out.end()); // ленте нужен порядок по возрастанию seq
    return out;
}

std::optional<MessageRow> LocalCache::message(qint64 id, QString *errOut) const
{
    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral("SELECT * FROM messages WHERE id=?"))) {
        fail(errOut, q.lastError().text());
        return std::nullopt;
    }
    q.addBindValue(id);
    if (!q.exec()) {
        fail(errOut, q.lastError().text());
        return std::nullopt;
    }
    if (!q.next())
        return std::nullopt;
    return readRow(q);
}

QVector<MessageRow> LocalCache::search(const PreparedSearch &query, QString *errOut) const
{
    if (!query.valid) {
        fail(errOut, query.note);
        return {};
    }
    QSqlQuery q(db_);
    if (!q.prepare(query.sql)) {
        fail(errOut, q.lastError().text());
        return {};
    }
    for (const QVariant &b : query.binds)
        q.addBindValue(b);
    if (!q.exec()) {
        fail(errOut, q.lastError().text() + QStringLiteral(" | SQL: ") + query.sql);
        return {};
    }
    QVector<MessageRow> out;
    while (q.next())
        out.append(readRow(q));
    return out;
}

qint64 LocalCache::maxSeq(qint64 nodeId) const
{
    QSqlQuery q(db_);
    if (nodeId >= 0) {
        if (!q.prepare(QStringLiteral("SELECT COALESCE(MAX(seq),0) FROM messages WHERE node_id=?")))
            return 0;
        q.addBindValue(nodeId);
    } else if (!q.prepare(QStringLiteral("SELECT COALESCE(MAX(seq),0) FROM messages"))) {
        return 0;
    }
    if (!q.exec() || !q.next())
        return 0;
    return q.value(0).toLongLong();
}

bool LocalCache::noteIncoming(const MessageRow &m, qint64 myAccountId, const QString &myLogin, QString *errOut)
{
    if (m.authorId == myAccountId)
        return true; // свои сообщения не уведомляют

    QSqlQuery ins(db_);
    if (!ins.prepare(QStringLiteral("INSERT OR IGNORE INTO read_state(node_id) VALUES(?)")))
        return fail(errOut, ins.lastError().text());
    ins.addBindValue(m.nodeId);
    if (!ins.exec())
        return fail(errOut, ins.lastError().text());

    if (m.seq <= unread(m.nodeId).lastReadSeq)
        return true;

    // Упоминание: @login, за которым не идёт буква/цифра/подчёркивание (юникод).
    const QRegularExpression mention(
        QStringLiteral("@%1(?![\\p{L}\\p{N}_])").arg(QRegularExpression::escape(myLogin)),
        QRegularExpression::UseUnicodePropertiesOption);
    if (!mention.match(m.bodyMd).hasMatch())
        return true;

    QSqlQuery up(db_);
    if (!up.prepare(QStringLiteral(
            "UPDATE read_state SET mention_count = mention_count + 1 WHERE node_id=?")))
        return fail(errOut, up.lastError().text());
    up.addBindValue(m.nodeId);
    if (!up.exec())
        return fail(errOut, up.lastError().text());
    return true;
}

UnreadState LocalCache::unread(qint64 nodeId) const
{
    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral(
            "SELECT last_read_seq, mention_count FROM read_state WHERE node_id=?")))
        return {};
    q.addBindValue(nodeId);
    if (!q.exec() || !q.next())
        return {};
    return { q.value(0).toLongLong(), q.value(1).toInt() };
}

int LocalCache::unreadCount(qint64 nodeId, qint64 myAccountId) const
{
    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral(
            "SELECT COUNT(*) FROM messages "
            "WHERE node_id=? AND seq>? AND deleted_at=0 AND author_id<>?")))
        return 0;
    q.addBindValue(nodeId);
    q.addBindValue(unread(nodeId).lastReadSeq);
    q.addBindValue(myAccountId);
    if (!q.exec() || !q.next())
        return 0;
    return q.value(0).toInt();
}

bool LocalCache::markRead(qint64 nodeId, qint64 seq, QString *errOut)
{
    QSqlQuery ins(db_);
    if (!ins.prepare(QStringLiteral("INSERT OR IGNORE INTO read_state(node_id) VALUES(?)")))
        return fail(errOut, ins.lastError().text());
    ins.addBindValue(nodeId);
    if (!ins.exec())
        return fail(errOut, ins.lastError().text());

    QSqlQuery q(db_);
    if (!q.prepare(QStringLiteral(
            "UPDATE read_state SET last_read_seq = MAX(last_read_seq, ?), "
            "mention_count = CASE WHEN ? >= "
            "(SELECT COALESCE(MAX(seq),0) FROM messages WHERE node_id=?) "
            "THEN 0 ELSE mention_count END WHERE node_id=?")))
        return fail(errOut, q.lastError().text());
    q.addBindValue(seq);
    q.addBindValue(seq);
    q.addBindValue(nodeId);
    q.addBindValue(nodeId);
    if (!q.exec())
        return fail(errOut, q.lastError().text());
    return true;
}

bool LocalCache::markAllRead(QString *errOut)
{
    if (!execSql(QStringLiteral(
            "INSERT OR IGNORE INTO read_state(node_id) SELECT DISTINCT node_id FROM messages"), errOut))
        return false;
    return execSql(QStringLiteral(
        "UPDATE read_state SET "
        "last_read_seq = (SELECT COALESCE(MAX(seq),0) FROM messages "
        "WHERE node_id = read_state.node_id), mention_count = 0"), errOut);
}

} // namespace grogar::chat