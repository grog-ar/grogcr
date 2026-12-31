// Тесты QueryParser: каждый фильтр спеки §10, комбинации, кавычки,
// неизвестные фильтры, отказ на невалидных значениях, кламп limit,
// безопасность bind против инъекций.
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

SearchDirectories makeDirs()
{
    SearchDirectories dirs;
    dirs.authorByLogin = {
        {QStringLiteral("felprim"), 1}, {QStringLiteral("ivan"), 2}};
    dirs.channelByName = {
        {QStringLiteral("общий"), 10}, {QStringLiteral("шахматы"), 20},
        {QStringLiteral("дебюты"), 21}, {QStringLiteral("флуд"), 30},
        {QStringLiteral("общий чат"), 40}};
    dirs.parentOf = {{21, 20}};
    return dirs;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    LocalCache cache;
    QString err;
    CHECK(cache.open(QStringLiteral(":memory:"), &err));
    const auto dirs = makeDirs();

    const qint64 d1 = ms(2026, 12, 1);
    CHECK(cache.applyCreated(mk(1, 10, 1, QStringLiteral("felprim"), 101, QStringLiteral("Привет, мир!"), d1), &err));
    CHECK(cache.applyCreated(mk(2, 10, 2, QStringLiteral("ivan"), 102, QStringLiteral("ПРИВЕТСТВИЕ всем"), d1), &err));
    CHECK(cache.applyCreated(mk(3, 10, 1, QStringLiteral("felprim"), 103, QStringLiteral("приветствие каналу"), d1), &err));
    CHECK(cache.applyCreated(mk(4, 20, 2, QStringLiteral("ivan"), 104, QStringLiteral("шахматный дебют"), d1, true), &err));
    CHECK(cache.applyCreated(mk(5, 21, 1, QStringLiteral("felprim"), 105, QStringLiteral("Сицилианская защита"), d1, false, true), &err));
    CHECK(cache.applyCreated(mk(6, 30, 2, QStringLiteral("ivan"), 106, QStringLiteral("color:red схема"), d1), &err));
    CHECK(cache.applyCreated(mk(7, 40, 1, QStringLiteral("felprim"), 107, QStringLiteral("привет из общего чата"), d1), &err));
    CHECK(cache.applyCreated(mk(8, 10, 1, QStringLiteral("felprim"), 108, QStringLiteral("позднее сообщение"), ms(2026, 12, 5)), &err));

    const auto run = [&](const QString &q, int limit = 50) {
        QString e;
        const auto rows = cache.search(QueryParser::parse(q, dirs, limit), &e);
        CHECK(e.isEmpty());
        QVector<qint64> ids;
        for (const MessageRow &m : rows)
            ids.append(m.id);
        return ids;
    };

    CHECK(run(QString()) == QVector<qint64>({8, 7, 6, 5, 4, 3, 2, 1})); // пустой: всё, новые сверху
    CHECK(run(QStringLiteral("прив")) == QVector<qint64>({7, 3, 2, 1}));
    CHECK(run(QStringLiteral("author:felprim")) == QVector<qint64>({8, 7, 5, 3, 1}));
    CHECK(run(QStringLiteral("author:IVAN")) == QVector<qint64>({6, 4, 2})); // регистр логина
    CHECK(run(QStringLiteral("channel:общий")) == QVector<qint64>({8, 3, 2, 1})); // id8 тоже в «общем»
    CHECK(run(QStringLiteral("channel:\"общий чат\"")) == QVector<qint64>({7}));
    CHECK(run(QStringLiteral("subtree:шахматы")) == QVector<qint64>({5, 4}));
    CHECK(run(QStringLiteral("is:pinned")) == QVector<qint64>({4}));
    CHECK(run(QStringLiteral("has:attachment")) == QVector<qint64>({5}));
    CHECK(run(QStringLiteral("before:2026-12-02")) == QVector<qint64>({7, 6, 5, 4, 3, 2, 1}));
    CHECK(run(QStringLiteral("after:2026-12-01")) == QVector<qint64>({8}));
    CHECK(run(QStringLiteral("author:ivan прив")) == QVector<qint64>({2}));
    CHECK(run(QStringLiteral("\"шахматный дебют\"")) == QVector<qint64>({4})); // фраза
    CHECK(run(QStringLiteral("color:red")) == QVector<qint64>({6})); // неизвестный фильтр → термин
    qInfo() << "OK: фильтры и комбинации";

    // Инъекция уходит в bind как обычный термин: совпадений нет, кэш цел.
    CHECK(run(QStringLiteral("прив\"; DROP TABLE messages;--")).isEmpty());
    CHECK(run(QStringLiteral("channel:общий")) == QVector<qint64>({8, 3, 2, 1}));
    qInfo() << "OK: инъекция безопасна";

    // Отказы с русской причиной.
    CHECK(!QueryParser::parse(QStringLiteral("before:abc"), dirs).valid);
    CHECK(!QueryParser::parse(QStringLiteral("author:nobody"), dirs).valid);
    CHECK(!QueryParser::parse(QStringLiteral("channel:нет"), dirs).valid);
    CHECK(!QueryParser::parse(QStringLiteral("subtree:нет"), dirs).valid);
    CHECK(!QueryParser::parse(QStringLiteral("has:video"), dirs).valid);
    CHECK(!QueryParser::parse(QStringLiteral("is:unread"), dirs).valid);
    CHECK(!QueryParser::parse(QStringLiteral("author:"), dirs).valid);
    qInfo() << "OK: невалидные значения";

    // Кламп limit в 1..200.
    CHECK(QueryParser::parse(QString(), dirs, 500).binds.last().toInt() == 200);
    CHECK(QueryParser::parse(QString(), dirs, 0).binds.last().toInt() == 1);
    qInfo() << "OK: кламп limit";

    qInfo() << "tst_queryparser: все проверки прошли";
    return 0;
}