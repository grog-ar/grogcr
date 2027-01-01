#include "ChatModel.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace grogar::chat {

namespace {

QString snippet(const QString &body, int limit = 120)
{
    QString s = body;
    s.replace(QLatin1Char('\n'), QLatin1Char(' '));
    s = s.simplified();
    if (s.size() > limit)
        s = s.left(limit) + QStringLiteral("…");
    return s;
}

qint64 num(const QJsonObject &o, const char *key)
{
    return static_cast<qint64>(o.value(QLatin1String(key)).toDouble());
}

} // namespace

ChatModel::ChatModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

void ChatModel::setCache(LocalCache *cache)
{
    cache_ = cache;
    reloadFromCache();
    refreshUnread();
}

void ChatModel::setFeed(const MockFeed *feed)
{
    feed_ = feed;
    feedPos_ = 0;
    emit feedTotalChanged();
    emit feedPositionChanged();
    emit channelsChanged();
}

int ChatModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QHash<int, QByteArray> ChatModel::roleNames() const
{
    return {
        {MessageIdRole, QByteArrayLiteral("messageId")},
        {NodeIdRole, QByteArrayLiteral("nodeId")},
        {AuthorIdRole, QByteArrayLiteral("authorId")},
        {AuthorRole, QByteArrayLiteral("author")},
        {SeqRole, QByteArrayLiteral("seq")},
        {CreatedAtRole, QByteArrayLiteral("createdAt")},
        {EditedAtRole, QByteArrayLiteral("editedAt")},
        {DeletedRole, QByteArrayLiteral("deleted")},
        {BodyRole, QByteArrayLiteral("body")},
        {BlocksRole, QByteArrayLiteral("blocks")},
        {PinnedRole, QByteArrayLiteral("pinned")},
        {HasAttachmentRole, QByteArrayLiteral("hasAttachment")},
        {ParentsRole, QByteArrayLiteral("parents")},
        {MineRole, QByteArrayLiteral("mine")}
    };
}

QVariant ChatModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rows_.size())
        return {};
    const MessageRow &m = rows_.at(index.row());

    switch (role) {
    case MessageIdRole: return m.id;
    case NodeIdRole: return m.nodeId;
    case AuthorIdRole: return m.authorId;
    case AuthorRole: return m.authorLogin;
    case SeqRole: return m.seq;
    case CreatedAtRole: return m.createdAtMs;
    case EditedAtRole: return m.editedAtMs;
    case DeletedRole: return m.deletedAtMs != 0;
    case BodyRole: return m.bodyMd;
    case PinnedRole: return m.pinned;
    case HasAttachmentRole: return m.hasAttachment;
    case MineRole: return m.authorId == myAccountId_;
    case BlocksRole: {
        if (m.deletedAtMs != 0)
            return QVariantList{}; // tombstone: делегат показывает «сообщение удалено»
        const auto it = rendered_.constFind(m.id);
        if (it != rendered_.constEnd())
            return it.value();
        const QVariantList blocks = renderer_.render(m.bodyMd);
        rendered_.insert(m.id, blocks);
        return blocks;
    }
    case ParentsRole: {
        QVariantList out;
        const QJsonArray ids = QJsonDocument::fromJson(m.parentsJson.toUtf8()).array();
        for (const QJsonValue &v : ids) {
            const qint64 pid = static_cast<qint64>(v.toDouble());
            QVariantMap chip{{QStringLiteral("id"), pid}};
            QString err;
            const auto parent = cache_ ? cache_->message(pid, &err) : std::nullopt;
            // Кросс-канальные ответы запрещены (спека §10): чужой узел не показываем.
            if (!parent || parent->nodeId != m.nodeId) {
                chip.insert(QStringLiteral("loaded"), false);
                chip.insert(QStringLiteral("deleted"), false);
                chip.insert(QStringLiteral("author"), QString());
                chip.insert(QStringLiteral("preview"), QString());
            } else {
                chip.insert(QStringLiteral("loaded"), true);
                chip.insert(QStringLiteral("deleted"), parent->deletedAtMs != 0);
                chip.insert(QStringLiteral("author"), parent->authorLogin);
                chip.insert(QStringLiteral("preview"), snippet(parent->bodyMd));
            }
            out.append(chip);
        }
        return out;
    }
    default: return {};
    }
}

void ChatModel::setNodeId(qint64 nodeId)
{
    if (nodeId_ == nodeId)
        return;
    nodeId_ = nodeId;
    setSearchMode(false, QString());
    reloadFromCache();
    emit nodeIdChanged();
    refreshUnread();
}

void ChatModel::setMyAccountId(qint64 id)
{
    if (myAccountId_ == id)
        return;
    myAccountId_ = id;
    emit myAccountIdChanged();
    refreshUnread();
}

void ChatModel::setMyLogin(const QString &login)
{
    if (myLogin_ == login)
        return;
    myLogin_ = login;
    emit myLoginChanged();
}

int ChatModel::unreadCount() const
{
    return cache_ ? cache_->unreadCount(nodeId_, myAccountId_) : 0;
}

int ChatModel::mentionCount() const
{
    return cache_ ? cache_->unread(nodeId_).mentionCount : 0;
}

int ChatModel::feedTotal() const
{
    return feed_ ? static_cast<int>(feed_->events().size()) : 0;
}

SearchDirectories ChatModel::directories() const
{
    return feed_ ? feed_->directories() : SearchDirectories{};
}

QVariantList ChatModel::channels() const
{
    QVariantList out;
    const auto dirs = directories();
    QVector<qint64> ids;
    for (auto it = dirs.channelByName.cbegin(); it != dirs.channelByName.cend(); ++it)
        ids.append(it.value());
    std::sort(ids.begin(), ids.end()); // стабильный порядок в сайдбаре

    for (qint64 id : ids) {
        QString name;
        for (auto it = dirs.channelByName.cbegin(); it != dirs.channelByName.cend(); ++it)
            if (it.value() == id) {
                name = it.key(); // ключи справочника в нижнем регистре — мок это допускает
                break;
            }
        const UnreadState st = cache_ ? cache_->unread(id) : UnreadState{};
        out.append(QVariantMap{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("parentId"), dirs.parentOf.value(id, 0)},
            {QStringLiteral("unread"), cache_ ? cache_->unreadCount(id, myAccountId_) : 0},
            {QStringLiteral("mentions"), st.mentionCount},
            {QStringLiteral("current"), id == nodeId_}});
    }
    return out;
}

void ChatModel::setError(const QString &text)
{
    if (error_ == text)
        return;
    error_ = text;
    emit errorChanged();
}

void ChatModel::bumpSeq(qint64 seq)
{
    if (seq <= lastSeq_)
        return;
    lastSeq_ = seq;
    emit lastSeqChanged();
}

void ChatModel::refreshUnread()
{
    emit unreadChanged();
    emit channelsChanged();
}

int ChatModel::findRow(qint64 messageId) const
{
    // Линейный поиск: масштаб мока — сотни строк, индекс по id не нужен.
    for (int i = 0; i < rows_.size(); ++i)
        if (rows_.at(i).id == messageId)
            return i;
    return -1;
}

void ChatModel::reloadFromCache()
{
    beginResetModel();
    rendered_.clear();
    rows_.clear();
    if (cache_) {
        QString err;
        rows_ = cache_->page(nodeId_, 0, kPageLimit, &err);
        if (!err.isEmpty())
            setError(err);
        bumpSeq(cache_->maxSeq());
    }
    endResetModel();
}

void ChatModel::upsertRow(const MessageRow &m)
{
    if (searchMode_) {
        rerunSearch(); // выдача должна отражать мутацию (tombstone уходит из результатов)
        return;
    }
    if (m.nodeId != nodeId_)
        return;

    const int pos = findRow(m.id);
    if (pos >= 0) {
        rows_[pos] = m;
        rendered_.remove(m.id);
        const QModelIndex ix = index(pos, 0);
        emit dataChanged(ix, ix);
        return;
    }
    const auto it = std::lower_bound(rows_.begin(), rows_.end(), m.seq,
                                     [](const MessageRow &r, qint64 seq) { return r.seq < seq; });
    const int at = static_cast<int>(it - rows_.begin());
    beginInsertRows(QModelIndex(), at, at);
    rows_.insert(at, m);
    endInsertRows();
}

void ChatModel::updateFromCache(qint64 messageId)
{
    if (!cache_)
        return;
    QString err;
    const auto m = cache_->message(messageId, &err);
    if (!err.isEmpty())
        setError(err);
    if (!m)
        return; // сообщение ещё не в кэше — событие применено, строки нет
    upsertRow(*m);
}

bool ChatModel::applyEvent(const FeedEvent &e)
{
    if (!cache_) {
        setError(QStringLiteral("Кэш не подключён к модели"));
        return false;
    }
    QString err;
    bool ok = true;

    if (e.ev == QLatin1String("message.created")) {
        const MessageRow m = MockFeed::createdRow(e, directories());
        ok = cache_->applyCreated(m, &err);
        if (ok) {
            // Упоминания считаем только по живым событиям, не по backfill.
            ok = cache_->noteIncoming(m, myAccountId_, myLogin_, &err);
            upsertRow(m);
        }
    } else if (e.ev == QLatin1String("message.edited")) {
        const qint64 id = num(e.d, "messageId");
        ok = cache_->applyEdited(id, e.d.value(QLatin1String("body")).toString(),
                                 num(e.d, "editedAt"), &err);
        if (ok)
            updateFromCache(id);
    } else if (e.ev == QLatin1String("message.deleted")) {
        const qint64 id = num(e.d, "messageId");
        ok = cache_->applyDeleted(id, num(e.d, "deletedAt"), &err);
        if (ok)
            updateFromCache(id);
    } else if (e.ev == QLatin1String("resync_required")) {
        resync();
    }
    // Остальное (presence.changed и неизвестные ev) — мимо event_log, игнорируем.

    if (!ok && !err.isEmpty())
        setError(err);
    bumpSeq(e.seq);
    refreshUnread();
    return ok;
}

void ChatModel::playNext()
{
    if (!feed_ || feedPos_ >= feed_->events().size())
        return;
    applyEvent(feed_->events().at(feedPos_));
    ++feedPos_;
    emit feedPositionChanged();
}

void ChatModel::playAll()
{
    if (!feed_)
        return;
    while (feedPos_ < feed_->events().size()) {
        applyEvent(feed_->events().at(feedPos_));
        ++feedPos_;
    }
    emit feedPositionChanged();
}

void ChatModel::rewindFeed()
{
    feedPos_ = 0;
    emit feedPositionChanged();
}

void ChatModel::backfill()
{
    if (!cache_ || !feed_)
        return;
    QString err;
    if (!cache_->beginTransaction(&err)) {
        setError(err);
        return;
    }
    const auto history = feed_->history(nodeId_);
    for (const MessageRow &m : history) {
        if (!cache_->applyCreated(m, &err)) {
            cache_->rollback(&err);
            setError(err);
            return;
        }
    }
    if (!cache_->commit(&err)) {
        setError(err);
        return;
    }
    reloadFromCache();
    refreshUnread();
}

void ChatModel::resync()
{
    if (!cache_)
        return;
    QString err;
    if (!cache_->wipeAllMessages(&err)) {
        setError(err);
        return;
    }
    setSearchMode(false, QString());
    backfill(); // полный backfill текущего канала; остальные — по мере открытия
}

void ChatModel::simulateAccessLoss(qint64 nodeId)
{
    if (!cache_)
        return;
    QString err;
    if (!cache_->purgeNode(nodeId, &err)) {
        setError(err);
        return;
    }
    if (searchMode_)
        rerunSearch();
    if (nodeId == nodeId_)
        reloadFromCache();
    refreshUnread();
}

void ChatModel::loadOlder()
{
    if (!cache_ || searchMode_ || rows_.isEmpty())
        return;
    QString err;
    const auto older = cache_->page(nodeId_, rows_.front().seq, kPageLimit, &err);
    if (!err.isEmpty())
        setError(err);
    if (older.isEmpty())
        return;
    beginInsertRows(QModelIndex(), 0, static_cast<int>(older.size()) - 1);
    for (int i = 0; i < older.size(); ++i)
        rows_.insert(i, older.at(i));
    endInsertRows();
}

void ChatModel::markRead()
{
    if (!cache_)
        return;
    QString err;
    const qint64 head = rows_.isEmpty() ? cache_->maxSeq(nodeId_) : rows_.back().seq;
    if (!cache_->markRead(nodeId_, head, &err))
        setError(err);
    refreshUnread();
}

void ChatModel::markAllRead()
{
    if (!cache_)
        return;
    QString err;
    if (!cache_->markAllRead(&err))
        setError(err);
    refreshUnread();
}

void ChatModel::setSearchMode(bool on, const QString &note)
{
    if (searchMode_ == on && searchNote_ == note)
        return;
    searchMode_ = on;
    searchNote_ = note;
    emit searchModeChanged();
}

void ChatModel::rerunSearch()
{
    if (!cache_)
        return;
    const PreparedSearch p = QueryParser::parse(lastQuery_, directories(), kSearchLimit);
    beginResetModel();
    rendered_.clear();
    rows_.clear();
    if (p.valid) {
        QString err;
        rows_ = cache_->search(p, &err); // кэш отдаёт по убыванию seq — новые сверху
        if (!err.isEmpty())
            setError(err);
    }
    endResetModel();
    setSearchMode(true, p.valid ? QString() : p.note);
}

void ChatModel::search(const QString &query)
{
    lastQuery_ = query;
    rerunSearch();
}

void ChatModel::clearSearch()
{
    lastQuery_.clear();
    setSearchMode(false, QString());
    reloadFromCache();
}

QVariantList ChatModel::previewBlocks(const QString &markdown)
{
    return renderer_.render(markdown);
}

QVariantMap ChatModel::messageInfo(qint64 messageId) const
{
    if (!cache_)
        return {};
    QString err;
    const auto m = cache_->message(messageId, &err);
    if (!m)
        return {{QStringLiteral("loaded"), false}, {QStringLiteral("id"), messageId}};
    return {
        {QStringLiteral("loaded"), true},
        {QStringLiteral("id"), m->id},
        {QStringLiteral("nodeId"), m->nodeId},
        {QStringLiteral("authorId"), m->authorId},
        {QStringLiteral("author"), m->authorLogin},
        {QStringLiteral("seq"), m->seq},
        {QStringLiteral("createdAt"), m->createdAtMs},
        {QStringLiteral("editedAt"), m->editedAtMs},
        {QStringLiteral("deleted"), m->deletedAtMs != 0},
        {QStringLiteral("body"), m->bodyMd},
        {QStringLiteral("preview"), snippet(m->bodyMd)}
    };
}

qint64 ChatModel::sendMock(const QString &body, const QVariantList &parents)
{
    if (!cache_)
        return -1;
    if (body.trimmed().isEmpty())
        return -1;

    const qint64 id = kMockIdBase + (++mockIdCounter_);
    const qint64 seq = cache_->maxSeq() + 1; // «сервер»-мок назначает порядок
    QJsonArray ps;
    for (const QVariant &v : parents)
        ps.append(static_cast<double>(v.toLongLong()));

    FeedEvent e;
    e.ev = QStringLiteral("message.created");
    e.seq = seq;
    e.d = QJsonObject{
        {QStringLiteral("messageId"), static_cast<double>(id)},
        {QStringLiteral("nodeId"), static_cast<double>(nodeId_)},
        {QStringLiteral("authorId"), static_cast<double>(myAccountId_)},
        {QStringLiteral("body"), body},
        {QStringLiteral("createdAt"), static_cast<double>(QDateTime::currentMSecsSinceEpoch())},
        {QStringLiteral("parents"), ps}
    };
    return applyEvent(e) ? id : -1;
}

} // namespace grogar::chat