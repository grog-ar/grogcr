#include "MockFeed.h"

#include <QFile>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMap>

#include <algorithm>

namespace grogar::chat {

namespace {

bool fail(QString *errOut, const QString &text)
{
    if (errOut)
        *errOut = text;
    return false;
}

// Числа конверта берём через double: qint64-значения id/seq/времени в JSON
// приходят как double, toInt() обрезал бы старшие биты.
qint64 num(const QJsonObject &o, const char *key)
{
    return static_cast<qint64>(o.value(QLatin1String(key)).toDouble());
}

} // namespace

bool MockFeed::loadFromFile(const QString &path, QString *errOut)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(errOut, QStringLiteral("Не открылся файл фикстуры: ") + path);
    return loadFromData(f.readAll(), errOut);
}

bool MockFeed::loadFromData(const QByteArray &jsonLines, QString *errOut)
{
    events_.clear();
    dirs_ = SearchDirectories{};

    const QList<QByteArray> lines = jsonLines.split('\n');
    int n = 0;
    for (const QByteArray &raw : lines) {
        ++n;
        const QByteArray line = raw.trimmed();
        if (line.isEmpty() || line.startsWith("//"))
            continue;

        QJsonParseError pe{};
        const QJsonDocument doc = QJsonDocument::fromJson(line, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject())
            return fail(errOut, QStringLiteral("Строка %1: разбор JSON не удался: %2")
                                    .arg(n).arg(pe.errorString()));

        const QJsonObject o = doc.object();
        if (num(o, "v") != 2)
            return fail(errOut, QStringLiteral("Строка %1: ожидается конверт v:2").arg(n));
        if (!o.contains(QLatin1String("ev")))
            continue; // ответы ok/err в ленте событий не участвуют

        FeedEvent e;
        e.ev = o.value(QLatin1String("ev")).toString();
        e.seq = num(o, "seq");
        e.d = o.value(QLatin1String("d")).toObject();

        if (e.ev == QLatin1String("mock.directory")) {
            if (!readDirectory(e.d, errOut))
                return false;
            continue;
        }
        events_.append(e);
    }
    return true;
}

bool MockFeed::readDirectory(const QJsonObject &d, QString *errOut)
{
    const QJsonArray accounts = d.value(QLatin1String("accounts")).toArray();
    for (const QJsonValue &v : accounts) {
        const QJsonObject a = v.toObject();
        const QString login = a.value(QLatin1String("login")).toString();
        if (login.isEmpty())
            return fail(errOut, QStringLiteral("mock.directory: аккаунт без login"));
        dirs_.authorByLogin.insert(login.toLower(), num(a, "id"));
    }

    const QJsonArray nodes = d.value(QLatin1String("nodes")).toArray();
    for (const QJsonValue &v : nodes) {
        const QJsonObject nd = v.toObject();
        const QString name = nd.value(QLatin1String("name")).toString();
        if (name.isEmpty())
            return fail(errOut, QStringLiteral("mock.directory: узел без name"));
        const qint64 id = num(nd, "id");
        dirs_.channelByName.insert(name.toLower(), id);
        const qint64 parent = num(nd, "parentId");
        if (parent > 0)
            dirs_.parentOf.insert(id, parent);
    }
    return true;
}

QString MockFeed::loginOf(qint64 authorId, const SearchDirectories &dirs)
{
    for (auto it = dirs.authorByLogin.cbegin(); it != dirs.authorByLogin.cend(); ++it)
        if (it.value() == authorId)
            return it.key();
    return QString();
}

MessageRow MockFeed::createdRow(const FeedEvent &e, const SearchDirectories &dirs)
{
    MessageRow m;
    m.id = num(e.d, "messageId");
    m.nodeId = num(e.d, "nodeId");
    m.authorId = num(e.d, "authorId");
    m.authorLogin = loginOf(m.authorId, dirs);
    m.seq = e.seq;
    m.createdAtMs = num(e.d, "createdAt");
    m.bodyMd = e.d.value(QLatin1String("body")).toString();
    m.pinned = e.d.value(QLatin1String("pinned")).toBool();
    m.hasAttachment = e.d.value(QLatin1String("hasAttachment")).toBool();
    const QJsonArray parents = e.d.value(QLatin1String("parents")).toArray();
    m.parentsJson = QString::fromUtf8(QJsonDocument(parents).toJson(QJsonDocument::Compact));
    return m;
}

QVector<MessageRow> MockFeed::history(qint64 nodeId) const
{
    QMap<qint64, MessageRow> byId;
    for (const FeedEvent &e : events_) {
        if (e.ev == QLatin1String("message.created")) {
            const MessageRow m = createdRow(e, dirs_);
            if (m.nodeId == nodeId)
                byId.insert(m.id, m);
        } else if (e.ev == QLatin1String("message.edited")) {
            auto it = byId.find(num(e.d, "messageId"));
            if (it != byId.end() && it->deletedAtMs == 0) {
                it->bodyMd = e.d.value(QLatin1String("body")).toString();
                it->editedAtMs = num(e.d, "editedAt");
            }
        } else if (e.ev == QLatin1String("message.deleted")) {
            auto it = byId.find(num(e.d, "messageId"));
            if (it != byId.end()) {
                it->bodyMd.clear();
                it->deletedAtMs = num(e.d, "deletedAt");
                it->pinned = false;
                it->hasAttachment = false;
            }
        }
    }

    QVector<MessageRow> out;
    out.reserve(byId.size());
    for (auto it = byId.cbegin(); it != byId.cend(); ++it)
        out.append(it.value());
    std::sort(out.begin(), out.end(),
              [](const MessageRow &a, const MessageRow &b) { return a.seq < b.seq; });
    return out;
}

} // namespace grogar::chat