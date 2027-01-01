// Тесты MockFeed: разбор конверта, справочник, backfill прогоном событий,
// порядок по seq, tombstone/edit, неизвестные ev/поля, ошибки разбора, файл фикстуры.
#include "MockFeed.h"
#include "check.h"

#include <QCoreApplication>
#include <QDebug>

using namespace grogar::chat;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);

    const QByteArray data = R"JSON(
// комментарий и пустая строка пропускаются

{"v":2,"ev":"mock.directory","d":{"accounts":[{"id":1,"login":"felprim"},{"id":2,"login":"ivan"}],"nodes":[{"id":10,"name":"общий","parentId":0},{"id":20,"name":"шахматы","parentId":0},{"id":21,"name":"дебюты","parentId":20}]}}
{"v":2,"id":7,"ok":true,"r":{"messageId":1,"seq":101}}
{"v":2,"ev":"message.created","seq":101,"d":{"messageId":1,"nodeId":10,"authorId":2,"body":"Привет!","createdAt":1798675200000,"extra":"игнорируется"}}
{"v":2,"ev":"message.created","seq":102,"d":{"messageId":2,"nodeId":10,"authorId":1,"body":"Ответ **тебе**","createdAt":1798675201000,"parents":[1]}}
{"v":2,"ev":"message.created","seq":103,"d":{"messageId":3,"nodeId":21,"authorId":1,"body":"Сицилианская","createdAt":1798675202000,"hasAttachment":true}}
{"v":2,"ev":"message.edited","seq":104,"d":{"messageId":2,"body":"Ответ исправлен","editedAt":1798675203000}}
{"v":2,"ev":"message.deleted","seq":105,"d":{"messageId":1,"deletedAt":1798675204000}}
{"v":2,"ev":"presence.changed","d":{"accountId":2,"state":"online"}}
{"v":2,"ev":"resync_required","d":{"reason":"cursor_too_old"}}
)JSON";

    MockFeed feed;
    QString err;
    CHECK(feed.loadFromData(data, &err));
    CHECK(err.isEmpty());
    CHECK(feed.events().size() == 7); // mock.directory и ответ ok не считаются
    CHECK(feed.events().at(0).ev == QStringLiteral("message.created"));
    CHECK(feed.events().at(0).seq == 101);
    qInfo() << "OK: разбор конверта";

    const auto dirs = feed.directories();
    CHECK(dirs.authorByLogin.value(QStringLiteral("ivan")) == 2);
    CHECK(dirs.channelByName.value(QStringLiteral("дебюты")) == 21);
    CHECK(dirs.parentOf.value(21) == 20);
    CHECK(MockFeed::loginOf(2, dirs) == QStringLiteral("ivan"));
    qInfo() << "OK: справочник";

    const auto h10 = feed.history(10);
    CHECK(h10.size() == 2);
    CHECK(h10.at(0).id == 1 && h10.at(0).seq == 101);
    CHECK(h10.at(0).bodyMd.isEmpty() && h10.at(0).deletedAtMs == 1798675204000LL);
    CHECK(h10.at(1).id == 2 && h10.at(1).bodyMd == QStringLiteral("Ответ исправлен"));
    CHECK(h10.at(1).editedAtMs == 1798675203000LL);
    CHECK(h10.at(1).parentsJson == QStringLiteral("[1]"));
    CHECK(h10.at(1).authorLogin == QStringLiteral("felprim"));
    qInfo() << "OK: backfill, edit, tombstone";

    const auto h21 = feed.history(21);
    CHECK(h21.size() == 1 && h21.at(0).hasAttachment);
    CHECK(feed.history(999).isEmpty());
    qInfo() << "OK: фильтр по каналу";

    // presence — вне event_log: seq 0, но событие сохранено (модель его игнорирует).
    bool presenceSeen = false;
    for (const FeedEvent &e : feed.events())
        if (e.ev == QStringLiteral("presence.changed")) {
            presenceSeen = true;
            CHECK(e.seq == 0);
        }
    CHECK(presenceSeen);
    qInfo() << "OK: неизвестные ev сохраняются";

    QString bad;
    CHECK(!feed.loadFromData(QByteArray("{плохой json"), &bad));
    CHECK(bad.contains(QStringLiteral("Строка 1")));
    CHECK(!feed.loadFromData(QByteArray("{\"v\":1,\"ev\":\"x\"}"), &bad));
    CHECK(bad.contains(QStringLiteral("v:2")));
    CHECK(!feed.loadFromData(
        QByteArray("{\"v\":2,\"ev\":\"mock.directory\",\"d\":{\"accounts\":[{\"id\":9}]}}"), &bad));
    CHECK(bad.contains(QStringLiteral("login")));
    qInfo() << "OK: ошибки разбора";

    MockFeed file;
    CHECK(file.loadFromFile(QString::fromUtf8(GROGAR_FIXTURES_DIR "/feed.jsonl"), &err));
    CHECK(file.directories().channelByName.value(QStringLiteral("общий")) == 10);
    const auto fh = file.history(10);
    CHECK(fh.size() == 4);
    CHECK(fh.front().id == 1 && fh.back().id == 7);
    for (qsizetype i = 1; i < fh.size(); ++i)
        CHECK(fh.at(i - 1).seq < fh.at(i).seq);
    const auto f30 = file.history(30);
    CHECK(f30.size() == 1 && f30.at(0).bodyMd.isEmpty() && f30.at(0).deletedAtMs > 0);
    qInfo() << "OK: файл фикстуры";

    qInfo() << "tst_mockfeed: все проверки прошли";
    return 0;
}