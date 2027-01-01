// Тесты event_log: курсор, дыры после обрезки, атомарность с мутацией (§17).
#include "grogar/events.h"
#include "grogar/messages.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <map>
using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

struct Fix {
    TempDbFiles tmp;
    Result<Db> db;
    Fix() : tmp(tempDbPath()), db(Db::open(tmp.path)) {
        CHECK_OK(db);
        CHECK_OK(initialize(db.value()));
    }
};

static std::int64_t qInt(Db& db, const std::string& sql) {
    auto st = db.prepare(sql);
    CHECK_OK(st);
    auto row = st.value().step();
    CHECK_OK(row);
    CHECK(row.value());
    return st.value().colInt(0);
}

static void case_append_read() {
    Fix f;
    auto s1 = appendEvent(f.db.value(), "a", "{}", 10); CHECK_OK(s1);
    auto s2 = appendEvent(f.db.value(), "b", "{}", 20); CHECK_OK(s2);
    auto s3 = appendEvent(f.db.value(), "c", "{}", 30); CHECK_OK(s3);
    CHECK(s1.value() == 1);
    CHECK(s3.value() == s2.value() + 1);
    auto ls = latestSeq(f.db.value()); CHECK_OK(ls);
    CHECK(ls.value() == 3);
    auto all = readSince(f.db.value(), 0, 10); CHECK_OK(all);
    CHECK(!all.value().resyncRequired);
    CHECK(all.value().events.size() == 3);
    CHECK(all.value().events[0].kind == "a");
    CHECK(all.value().events[2].seq == 3);
    CHECK(all.value().latestSeq == 3);
    auto tail = readSince(f.db.value(), 1, 10); CHECK_OK(tail);
    CHECK(tail.value().events.size() == 2);
    CHECK(tail.value().events[0].seq == 2);
    auto one = readSince(f.db.value(), 0, 0); CHECK_OK(one);   // кламп limit → 1
    CHECK(one.value().events.size() == 1);
    auto big = readSince(f.db.value(), 0, 5000); CHECK_OK(big); // кламп → 1000
    CHECK(big.value().events.size() == 3);
    CHECK(!readSince(f.db.value(), -1, 10).ok());
}

static void case_cursor_gap() {
    Fix f;
    for (int i = 0; i < 5; ++i) {
        auto s = appendEvent(f.db.value(), "e", "{}", i);
        CHECK_OK(s);
    }
    CHECK_OK(pruneBefore(f.db.value(), 4)); // удалены seq 1..3
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM event_log") == 2);
    auto ok = readSince(f.db.value(), 3, 10); CHECK_OK(ok); // min=4 == since+1 — дыры нет
    CHECK(!ok.value().resyncRequired);
    CHECK(ok.value().events.size() == 2);
    auto bad = readSince(f.db.value(), 2, 10); CHECK_OK(bad);
    CHECK(bad.value().resyncRequired);
    CHECK(bad.value().events.empty());
    CHECK(bad.value().latestSeq == 5);
    // AUTOINCREMENT не переиспользует seq после обрезки
    auto s6 = appendEvent(f.db.value(), "e", "{}", 99); CHECK_OK(s6);
    CHECK(s6.value() == 6);
}

static void case_empty_journal() {
    Fix f;
    auto z = readSince(f.db.value(), 0, 10); CHECK_OK(z);
    CHECK(!z.value().resyncRequired);
    CHECK(z.value().events.empty());
    CHECK(z.value().latestSeq == 0);
    auto ahead = readSince(f.db.value(), 5, 10); CHECK_OK(ahead);
    CHECK(ahead.value().resyncRequired);
}

static void case_ahead_cursor() {
    Fix f;
    CHECK_OK(appendEvent(f.db.value(), "e", "{}", 1));
    CHECK_OK(appendEvent(f.db.value(), "e", "{}", 2));
    auto a = readSince(f.db.value(), 10, 10); CHECK_OK(a);
    CHECK(a.value().resyncRequired);
    CHECK(a.value().events.empty());
    auto eq = readSince(f.db.value(), 2, 10); CHECK_OK(eq);
    CHECK(!eq.value().resyncRequired);
    CHECK(eq.value().events.empty());
}

static void case_tx_atomicity() {
    Fix f;
    CHECK_OK(f.db.value().exec(
        "INSERT INTO accounts(id,login,pw_hash,nickname,created_at)"
        " VALUES (2,'alice','x','A',0);"
        "INSERT INTO nodes(id,parent_id,type,name) VALUES (2,1,'text','общий');"));
    MessagesService msgs(f.db.value(), [] { return TimeMs(1000); });
    {
        Tx tx(f.db.value());
        CHECK(tx.active());
        auto m = msgs.send(2, SendRequest{2, "привет", {}, "n1"});
        CHECK_OK(m);
        CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM event_log") == 1);
        tx.rollback();
    }
    // Мутация и событие откатились вместе (§17).
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM messages") == 0);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM event_log") == 0);
    auto ls = latestSeq(f.db.value()); CHECK_OK(ls);
    CHECK(ls.value() == 0);
    // Повторный nonce после отката создаёт сообщение заново.
    auto m2 = msgs.send(2, SendRequest{2, "привет", {}, "n1"}); CHECK_OK(m2);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM messages") == 1);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"append_read", case_append_read},
        {"cursor_gap", case_cursor_gap},
        {"empty_journal", case_empty_journal},
        {"ahead_cursor", case_ahead_cursor},
        {"tx_atomicity", case_tx_atomicity},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_events <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}