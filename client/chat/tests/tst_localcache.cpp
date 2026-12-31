// Тесты LocalCache: схема, tombstone, edit+FTS, upsert, пагинация, purge,
// непрочитанные/упоминания, resync-wipe, транзакции. SQL-семантика заранее
// проверена на SQLite в песочнице; здесь — прогон через Qt-драйвер.
#include "LocalCache.h"
#include "QueryParser.h"
#include "check.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QTime>
#include <QTimeZone>

using namespace grogar::chat;

namespace {

qint64 ms(int y, int m, int d)
{
    return QDateTime(QDate(y, m, d), QTime(0, 0), QTimeZone::utc()).toMSecsSinceEpoch();
}

MessageRow mk(qint64 id, qint64 node, qint64 author, const QString &login,
              qint64 seq, const QString &body, qint64 created,
              bool pinned = false, bool att = false)
{
    MessageRow m;
    m.id = id; m.nodeId = node; m.authorId = author; m.authorLogin = login;
    m.seq = seq; m.bodyMd = body; m.createdAtMs = created;
    m.pinned = pinned; m.hasAttachment = att;
    return m;
}

QVector<qint64> idsOf(const QVector<MessageRow> &rows)
{
    QVector<qint64> ids;
    for (const MessageRow &m : rows)
        ids.append(m.id);
    return ids;
}

QVector<qint64> find(LocalCache &cache, const QString &text)
{
    QString err;
    const auto rows = cache.search(QueryParser::parse(text, {}), &err);
    CHECK(err.isEmpty());
    return idsOf(rows);
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    LocalCache cache;
    QString err;

    CHECK(cache.open(QStringLiteral(":memory:"), &err));
    qInfo() << "OK: открытие и схема v1" << err;

    const qint64 d1 = ms(2026, 12, 1);
    CHECK(cache.applyCreated(mk(1, 10, 1, QStringLiteral("felprim"), 101, QStringLiteral("Привет, мир!"), d1), &err));
    CHECK(cache.applyCreated(mk(2, 10, 2, QStringLiteral("ivan"), 102, QStringLiteral("ПРИВЕТСТВИЕ всем"), d1), &err));
    CHECK(cache.applyCreated(mk(3, 10, 1, QStringLiteral("felprim"), 103, QStringLiteral("приветствие каналу"), d1), &err));
    CHECK(cache.applyCreated(mk(4, 20, 2, QStringLiteral("ivan"), 104, QStringLiteral("шахматный дебют"), d1, true), &err));
    CHECK(cache.applyCreated(mk(5, 21, 1, QStringLiteral("felprim"), 105, QStringLiteral("Сицилианская защита"), d1, false, true), &err));
    CHECK(cache.applyCreated(mk(6, 30, 2, QStringLiteral("ivan"), 106, QStringLiteral("color:red схема"), d1), &err));

    CHECK(idsOf(cache.page(10, 0, 200, &err)) == QVector<qint64>({1, 2, 3})); // по возрастанию seq
    CHECK(find(cache, QStringLiteral("прив")) == QVector<qint64>({3, 2, 1}));
    CHECK(find(cache, QStringLiteral("ПРИВ")) == QVector<qint64>({3, 2, 1})); // unicode61: регистр
    qInfo() << "OK: страница и русский префикс";

    // Tombstone: узел жив, тело пусто, поиск не находит.
    CHECK(cache.applyDeleted(1, ms(2026, 12, 3), &err));
    const auto dead = cache.message(1, &err);
    CHECK(dead.has_value() && dead->bodyMd.isEmpty() && dead->deletedAtMs > 0);
    CHECK(cache.page(10, 0, 200, &err).size() == 3);
    CHECK(find(cache, QStringLiteral("прив")) == QVector<qint64>({3, 2}));
    qInfo() << "OK: tombstone";

    // Редактирование обновляет FTS (триггер au).
    CHECK(cache.applyEdited(3, QStringLiteral("обновлённый текст"), ms(2026, 12, 2), &err));
    CHECK(find(cache, QStringLiteral("обновлённый")) == QVector<qint64>({3}));
    CHECK(find(cache, QStringLiteral("прив")) == QVector<qint64>({2}));
    qInfo() << "OK: edit + FTS";

    // Идемпотентный повтор created: строка не двоится. В поиске 5, не 6:
    // tombstone id1 жив в таблице, но исключён из выдачи (deleted_at=0).
    CHECK(cache.applyCreated(mk(2, 10, 2, QStringLiteral("ivan"), 102, QStringLiteral("ПРИВЕТСТВИЕ всем"), d1), &err));
    CHECK(find(cache, QString()).size() == 5);
    CHECK(cache.page(10, 0, 200, &err).size() == 3); // 1(tombstone)+2+3, без дублей
    qInfo() << "OK: upsert";

    // Пагинация: 250 сообщений, страница ≤200, затем остаток.
    CHECK(cache.beginTransaction(&err));
    for (qint64 i = 1; i <= 250; ++i)
        CHECK(cache.applyCreated(mk(1000 + i, 40, 1, QStringLiteral("felprim"), 1000 + i,
                                  QStringLiteral("сообщение номер %1").arg(i), d1), &err));
    CHECK(cache.commit(&err));
    const auto p1 = cache.page(40, 0, 200, &err);
    CHECK(p1.size() == 200 && p1.back().seq == 1250 && p1.front().seq == 1051);
    const auto p2 = cache.page(40, p1.front().seq, 200, &err);
    CHECK(p2.size() == 50 && p2.front().seq == 1001);
    CHECK(cache.page(40, 0, 500, &err).size() == 200); // кламп предохранителя
    qInfo() << "OK: пагинация";

    // Потеря доступа: узел вычищен, FTS не находит.
    CHECK(cache.purgeNode(21, &err));
    CHECK(find(cache, QStringLiteral("Сицилианская")).isEmpty());
    qInfo() << "OK: purge узла";

    // Непрочитанные и упоминания.
    const auto mention = mk(7, 10, 2, QStringLiteral("ivan"), 107, QStringLiteral("@felprim, привет"), d1);
    CHECK(cache.applyCreated(mention, &err));
    CHECK(cache.noteIncoming(mention, 1, QStringLiteral("felprim"), &err));
    CHECK(cache.unread(10).mentionCount == 1);
    CHECK(cache.unreadCount(10, 1) == 2); // id 2 и 7 (id 1 — tombstone, id 3 — своё)
    CHECK(cache.markRead(10, 107, &err));
    CHECK(cache.unread(10).mentionCount == 0 && cache.unread(10).lastReadSeq == 107);
    CHECK(cache.markAllRead(&err));
    CHECK(cache.unread(40).lastReadSeq == 1250);
    qInfo() << "OK: непрочитанные/упоминания";

    // resync_required: полный wipe, read_state сохраняется.
    CHECK(cache.wipeAllMessages(&err));
    CHECK(find(cache, QString()).isEmpty());
    CHECK(cache.unread(40).lastReadSeq == 1250);
    qInfo() << "OK: resync-wipe";

    // Транзакция откатывается целиком.
    CHECK(cache.beginTransaction(&err));
    CHECK(cache.applyCreated(mk(8, 10, 1, QStringLiteral("felprim"), 200, QStringLiteral("черновик"), d1), &err));
    CHECK(cache.rollback(&err));
    CHECK(find(cache, QString()).isEmpty());
    qInfo() << "OK: транзакции";

    qInfo() << "tst_localcache: все проверки прошли";
    return 0;
}