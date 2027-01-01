// Тесты ChatModel: порядок seq (в т.ч. событие «из прошлого»), идемпотентность,
// edit/delete с инвалидацией рендера, непрочитанные/упоминания, «прочитать всё»,
// resync (wipe+backfill, read_state жив), потеря доступа, поиск, пагинация,
// граф ответов, предпросмотр и мок-отправка.
#include "ChatModel.h"
#include "check.h"

#include <QCoreApplication>
#include <QDebug>
#include <QJsonObject>

using namespace grogar::chat;

namespace {

QVector<qint64> ids(const ChatModel &m)
{
    QVector<qint64> out;
    for (int i = 0; i < m.rowCount(); ++i)
        out.append(m.data(m.index(i, 0), ChatModel::MessageIdRole).toLongLong());
    return out;
}

QVariant role(const ChatModel &m, int row, int r)
{
    return m.data(m.index(row, 0), r);
}

QVariantMap channelById(const ChatModel &m, qint64 id)
{
    const auto list = m.channels();
    for (const QVariant &v : list) {
        const QVariantMap c = v.toMap();
        if (c.value(QStringLiteral("id")).toLongLong() == id)
            return c;
    }
    return {};
}

FeedEvent created(qint64 id, qint64 node, qint64 author, qint64 seq, const QString &body)
{
    FeedEvent e;
    e.ev = QStringLiteral("message.created");
    e.seq = seq;
    e.d = QJsonObject{
        {QStringLiteral("messageId"), static_cast<double>(id)},
        {QStringLiteral("nodeId"), static_cast<double>(node)},
        {QStringLiteral("authorId"), static_cast<double>(author)},
        {QStringLiteral("body"), body},
        {QStringLiteral("createdAt"), static_cast<double>(seq * 10)}
    };
    return e;
}

const char *kFeed = R"JSON(
{"v":2,"ev":"mock.directory","d":{"accounts":[{"id":1,"login":"felprim"},{"id":2,"login":"ivan"}],"nodes":[{"id":10,"name":"общий","parentId":0},{"id":20,"name":"шахматы","parentId":0},{"id":21,"name":"дебюты","parentId":20}]}}
{"v":2,"ev":"message.created","seq":101,"d":{"messageId":1,"nodeId":10,"authorId":2,"body":"Привет!","createdAt":1000}}
{"v":2,"ev":"message.created","seq":102,"d":{"messageId":2,"nodeId":10,"authorId":1,"body":"Ответ **тебе**","createdAt":2000,"parents":[1]}}
{"v":2,"ev":"message.created","seq":103,"d":{"messageId":3,"nodeId":21,"authorId":2,"body":"@felprim посмотри","createdAt":3000}}
{"v":2,"ev":"message.edited","seq":104,"d":{"messageId":2,"body":"Ответ **исправлен**","editedAt":4000}}
{"v":2,"ev":"message.deleted","seq":105,"d":{"messageId":1,"deletedAt":5000}}
{"v":2,"ev":"message.created","seq":106,"d":{"messageId":4,"nodeId":10,"authorId":2,"body":"Ещё одно","createdAt":6000}}
{"v":2,"ev":"message.created","seq":107,"d":{"messageId":6,"nodeId":10,"authorId":2,"body":"Привет ещё раз","createdAt":7000}}
)JSON";

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    LocalCache cache;
    QString err;
    CHECK(cache.open(QStringLiteral(":memory:"), &err));
    MockFeed feed;
    CHECK(feed.loadFromData(QByteArray(kFeed), &err));

    ChatModel model;
    model.setCache(&cache);
    model.setFeed(&feed);
    model.setMyAccountId(1);
    model.setMyLogin(QStringLiteral("felprim"));
    model.setNodeId(10);

    CHECK(model.rowCount() == 0);      // кэш пуст: оффлайн-чтение не выдумывает историю
    CHECK(model.feedTotal() == 7);
    qInfo() << "OK: пустой старт";

    model.playAll();
    CHECK(model.feedPosition() == 7);
    CHECK(ids(model) == QVector<qint64>({1, 2, 4, 6})); // строго по возрастанию seq
    CHECK(model.lastSeq() == 107);
    CHECK(role(model, 0, ChatModel::DeletedRole).toBool());
    CHECK(role(model, 0, ChatModel::BodyRole).toString().isEmpty());
    CHECK(role(model, 1, ChatModel::BodyRole).toString() == QStringLiteral("Ответ **исправлен**"));
    CHECK(role(model, 1, ChatModel::EditedAtRole).toLongLong() == 4000);
    CHECK(role(model, 1, ChatModel::MineRole).toBool());
    qInfo() << "OK: лента, edit, tombstone";

    // Рендер перечитан после правки (кэш блоков инвалидирован).
    const auto blocks = role(model, 1, ChatModel::BlocksRole).toList();
    CHECK(blocks.size() == 1);
    CHECK(blocks.at(0).toMap().value(QStringLiteral("html")).toString()
              == QStringLiteral("Ответ <b>исправлен</b>"));
    CHECK(role(model, 0, ChatModel::BlocksRole).toList().isEmpty());
    qInfo() << "OK: ленивый рендер";

    // Граф ответов: родитель — tombstone.
    const auto parents = role(model, 1, ChatModel::ParentsRole).toList();
    CHECK(parents.size() == 1);
    const QVariantMap chip = parents.at(0).toMap();
    CHECK(chip.value(QStringLiteral("id")).toLongLong() == 1);
    CHECK(chip.value(QStringLiteral("loaded")).toBool());
    CHECK(chip.value(QStringLiteral("deleted")).toBool());
    qInfo() << "OK: чипы родителей";

    // Непрочитанные: свои не считаются, tombstone не считается.
    CHECK(model.unreadCount() == 2);   // id 4 и 6 от ivan
    CHECK(model.mentionCount() == 0);
    CHECK(channelById(model, 21).value(QStringLiteral("mentions")).toInt() == 1);
    CHECK(channelById(model, 21).value(QStringLiteral("unread")).toInt() == 1);
    qInfo() << "OK: непрочитанные и бейджи";

    model.setNodeId(21);
    CHECK(ids(model) == QVector<qint64>({3}));
    CHECK(model.mentionCount() == 1);
    model.markRead();
    CHECK(model.mentionCount() == 0 && model.unreadCount() == 0);
    model.markAllRead();
    CHECK(channelById(model, 10).value(QStringLiteral("unread")).toInt() == 0);
    qInfo() << "OK: markRead / markAllRead";

    // Событие «из прошлого» встаёт на своё место по seq; повтор не двоит строку.
    model.setNodeId(10);
    CHECK(ids(model) == QVector<qint64>({1, 2, 4, 6}));
    CHECK(model.applyEvent(created(5, 10, 2, 100, QStringLiteral("Раньше всех"))));
    CHECK(ids(model) == QVector<qint64>({5, 1, 2, 4, 6}));
    CHECK(model.applyEvent(created(5, 10, 2, 100, QStringLiteral("Раньше всех"))));
    CHECK(model.rowCount() == 5);
    qInfo() << "OK: порядок seq и идемпотентность";

    // resync: wipe + backfill; read_state переживает, ручное id5 из ленты не восстанавливается.
    model.search(QStringLiteral("author:ivan"));
    CHECK(model.searchMode());
    model.resync();
    CHECK(!model.searchMode());
    CHECK(ids(model) == QVector<qint64>({1, 2, 4, 6}));
    CHECK(!cache.message(5, &err).has_value());
    CHECK(model.unreadCount() == 0);
    qInfo() << "OK: resync";

    // Потеря доступа: канал вычищен из кэша и из модели.
    model.setNodeId(21);
    model.backfill();
    CHECK(model.rowCount() == 1);
    model.simulateAccessLoss(21);
    CHECK(model.rowCount() == 0);
    CHECK(cache.page(21, 0, 200, &err).isEmpty());
    qInfo() << "OK: потеря доступа";

    // Поиск: результаты новые сверху, tombstone исключён, невалидный фильтр — отказ.
    model.setNodeId(10);
    model.search(QStringLiteral("author:ivan"));
    CHECK(model.searchMode() && model.searchNote().isEmpty());
    CHECK(ids(model) == QVector<qint64>({6, 4}));
    model.search(QStringLiteral("привет"));
    CHECK(ids(model) == QVector<qint64>({6}));
    model.search(QStringLiteral("author:nobody"));
    CHECK(model.rowCount() == 0 && !model.searchNote().isEmpty());
    model.clearSearch();
    CHECK(!model.searchMode());
    CHECK(ids(model) == QVector<qint64>({1, 2, 4, 6}));
    qInfo() << "OK: поиск";

    // Предпросмотр и карточка сообщения для hover.
    const auto pv = model.previewBlocks(QStringLiteral("```cpp\nint x;\n```"));
    CHECK(pv.size() == 1);
    CHECK(pv.at(0).toMap().value(QStringLiteral("type")).toString() == QStringLiteral("code"));
    const auto info = model.messageInfo(2);
    CHECK(info.value(QStringLiteral("author")).toString() == QStringLiteral("felprim"));
    CHECK(!info.value(QStringLiteral("deleted")).toBool());
    qInfo() << "OK: предпросмотр и hover";

    // Мок-отправка: seq назначает «сервер», своё сообщение не даёт непрочитанных.
    const qint64 sent = model.sendMock(QStringLiteral("Привет из демо"));
    CHECK(sent > 0);
    CHECK(model.rowCount() == 5);
    CHECK(role(model, 4, ChatModel::MessageIdRole).toLongLong() == sent);
    CHECK(role(model, 4, ChatModel::SeqRole).toLongLong() == 108);
    CHECK(role(model, 4, ChatModel::MineRole).toBool());
    CHECK(model.unreadCount() == 0);
    CHECK(model.sendMock(QStringLiteral("   ")) < 0);
    qInfo() << "OK: мок-отправка";

    // Пагинация: 250 сообщений, страница 200 + добор 50.
    LocalCache cache2;
    CHECK(cache2.open(QStringLiteral(":memory:"), &err));
    for (qint64 i = 1; i <= 250; ++i) {
        MessageRow m;
        m.id = 1000 + i; m.nodeId = 40; m.authorId = 2; m.authorLogin = QStringLiteral("ivan");
        m.seq = 1000 + i; m.createdAtMs = i; m.bodyMd = QStringLiteral("сообщение %1").arg(i);
        CHECK(cache2.applyCreated(m, &err));
    }
    ChatModel model2;
    model2.setCache(&cache2);
    model2.setFeed(&feed);
    model2.setNodeId(40);
    CHECK(model2.rowCount() == 200);
    CHECK(role(model2, 0, ChatModel::SeqRole).toLongLong() == 1051);
    CHECK(role(model2, 199, ChatModel::SeqRole).toLongLong() == 1250);
    model2.loadOlder();
    CHECK(model2.rowCount() == 250);
    CHECK(role(model2, 0, ChatModel::SeqRole).toLongLong() == 1001);
    model2.loadOlder();
    CHECK(model2.rowCount() == 250);
    qInfo() << "OK: пагинация";

    qInfo() << "tst_chatmodel: все проверки прошли";
    return 0;
}