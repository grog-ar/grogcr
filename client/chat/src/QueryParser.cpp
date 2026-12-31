#include "QueryParser.h"

#include <QDate>
#include <QDateTime>
#include <QMultiHash>
#include <QSet>
#include <QStringList>
#include <QTime>
#include <QTimeZone>

namespace grogar::chat {

namespace {

// Токены через пробелы; двойные кавычки группируют («общий чат»).
QStringList tokenize(const QString &s)
{
    QStringList out;
    QString cur;
    bool inQuotes = false;
    for (QChar c : s) {
        if (c == QLatin1Char('"')) {
            inQuotes = !inQuotes;
            cur.append(c);
        } else if (c.isSpace() && !inQuotes) {
            if (!cur.isEmpty()) {
                out.append(cur);
                cur.clear();
            }
        } else {
            cur.append(c);
        }
    }
    if (!cur.isEmpty())
        out.append(cur);
    return out;
}

QString stripQuotes(const QString &v)
{
    if (v.size() >= 2 && v.front() == QLatin1Char('"') && v.back() == QLatin1Char('"'))
        return v.mid(1, v.size() - 2);
    return v;
}

qint64 startOfDayMs(const QDate &date)
{
    return QDateTime(date, QTime(0, 0), QTimeZone::utc()).toMSecsSinceEpoch();
}

// Термин FTS5: фраза в кавычках + '*' (префикс последнего слова фразы).
QString ftsTerm(QString term)
{
    term.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + term + QStringLiteral("\"*");
}

bool hasLetterOrNumber(const QString &s)
{
    for (QChar c : s)
        if (c.isLetterOrNumber())
            return true;
    return false;
}

PreparedSearch invalid(const QString &note)
{
    PreparedSearch p;
    p.valid = false;
    p.note = note;
    return p;
}

} // namespace

PreparedSearch QueryParser::parse(const QString &query, const SearchDirectories &dirs, int limit)
{
    QStringList conds;
    QVariantList binds;
    QStringList terms;

    for (const QString &token : tokenize(query)) {
        const int colon = token.indexOf(QLatin1Char(':'));
        const QString key = colon > 0 ? token.left(colon).toLower() : QString();
        const QString value = colon > 0 ? stripQuotes(token.mid(colon + 1)) : QString();

        if (colon > 0 && (key == QStringLiteral("author") || key == QStringLiteral("channel")
                          || key == QStringLiteral("subtree") || key == QStringLiteral("before")
                          || key == QStringLiteral("after") || key == QStringLiteral("has")
                          || key == QStringLiteral("is"))) {
            if (value.isEmpty())
                return invalid(QStringLiteral("Пустое значение фильтра %1:").arg(key));

            if (key == QStringLiteral("author")) {
                const qint64 id = dirs.authorByLogin.value(value.toLower(), -1);
                if (id < 0)
                    return invalid(QStringLiteral("Неизвестный автор: %1").arg(value));
                conds.append(QStringLiteral("m.author_id = ?"));
                binds.append(id);
            } else if (key == QStringLiteral("channel")) {
                const qint64 id = dirs.channelByName.value(value.toLower(), -1);
                if (id < 0)
                    return invalid(QStringLiteral("Неизвестный канал: %1").arg(value));
                conds.append(QStringLiteral("m.node_id = ?"));
                binds.append(id);
            } else if (key == QStringLiteral("subtree")) {
                const qint64 root = dirs.channelByName.value(value.toLower(), -1);
                if (root < 0)
                    return invalid(QStringLiteral("Неизвестный канал: %1").arg(value));
                // Раскрытие поддерева по справочнику родителей; защита от циклов.
                QMultiHash<qint64, qint64> children;
                for (auto it = dirs.parentOf.cbegin(); it != dirs.parentOf.cend(); ++it)
                    children.insert(it.value(), it.key());
                QVector<qint64> ids{root};
                QSet<qint64> seen{root};
                for (qsizetype i = 0; i < ids.size() && ids.size() <= 4096; ++i) {
                    const auto sub = children.values(ids.at(i));
                    for (qint64 ch : sub)
                        if (!seen.contains(ch)) {
                            seen.insert(ch);
                            ids.append(ch);
                        }
                }
                QStringList marks;
                for (qint64 id : ids) {
                    marks.append(QStringLiteral("?"));
                    binds.append(id);
                }
                conds.append(QStringLiteral("m.node_id IN (%1)").arg(marks.join(QLatin1Char(','))));
            } else if (key == QStringLiteral("before") || key == QStringLiteral("after")) {
                const QDate date = QDate::fromString(value, Qt::ISODate);
                if (!date.isValid())
                    return invalid(QStringLiteral("Некорректная дата (нужно ГГГГ-ММ-ДД): %1").arg(value));
                if (key == QStringLiteral("before")) {
                    conds.append(QStringLiteral("m.created_at < ?"));
                    binds.append(startOfDayMs(date));
                } else {
                    conds.append(QStringLiteral("m.created_at >= ?"));
                    binds.append(startOfDayMs(date.addDays(1)));
                }
            } else if (key == QStringLiteral("has")) {
                if (value != QStringLiteral("attachment"))
                    return invalid(QStringLiteral("Поддерживается только has:attachment"));
                conds.append(QStringLiteral("m.has_attachment = 1"));
            } else { // is:
                if (value != QStringLiteral("pinned"))
                    return invalid(QStringLiteral("Поддерживается только is:pinned"));
                conds.append(QStringLiteral("m.pinned = 1"));
            }
            continue;
        }

        // Обычный термин (включая неизвестные фильтры вида color:red).
        const QString term = stripQuotes(token);
        if (!term.isEmpty() && hasLetterOrNumber(term))
            terms.append(term);
    }

    PreparedSearch p;
    p.sql = QStringLiteral("SELECT m.* FROM messages m");
    if (!terms.isEmpty())
        p.sql += QStringLiteral(" JOIN messages_fts AS f ON f.rowid = m.id");
    p.sql += QStringLiteral(" WHERE m.deleted_at = 0");
    for (const QString &c : conds)
        p.sql += QStringLiteral(" AND ") + c;
    if (!terms.isEmpty()) {
        // Слева от MATCH — имя таблицы: алиас join'а SQLite не принимает (T1).
        p.sql += QStringLiteral(" AND messages_fts MATCH ?");
        QStringList quoted;
        for (const QString &t : terms)
            quoted.append(ftsTerm(t));
        binds.append(quoted.join(QLatin1Char(' ')));
    }
    p.sql += QStringLiteral(" ORDER BY m.seq DESC LIMIT ?");
    binds.append(qBound(1, limit, 200));
    p.binds = binds;
    return p;
}

} // namespace grogar::chat