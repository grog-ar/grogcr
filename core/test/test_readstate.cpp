// Тесты непрочитанных/мьютов (§10): монотонность, «прочитать всё», счётчики.
#include "grogar/messages.h"
#include "grogar/readstate.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <map>
using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

struct Fix {
    TempDbFiles tmp;
    Result<Db> db;
    MessagesService msgs;
    Fix() : tmp(tempDbPath()), db(Db::open(tmp.path)),
            msgs(db.value(), [] { return TimeMs(1000); }) {
        CHECK_OK(db);
        CHECK_OK(initialize(db.value()));
        CHECK_OK(db.value().exec(
            "INSERT INTO accounts(id,login,pw_hash,nickname,created_at)"
            " VALUES (2,'alice','x','A',0);"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (2,1,'text','общий');"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (5,1,'category','Игры');"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (6,5,'text','игры-чат');"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (7,5,'category','Под');"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (8,7,'text','глубокий');"));
    }
};

static Id send(MessagesService& m, Id node, const std::string& nonce) {
    auto r = m.send(2, SendRequest{node, "текст", {}, nonce});
    CHECK_OK(r);
    return r.value().id;
}

static void case_mark_read_monotonic() {
    Fix f;
    Id a = send(f.msgs, 2, "n1");
    Id b = send(f.msgs, 2, "n2");
    Id c = send(f.msgs, 2, "n3");
    auto g = f.msgs.get(2, b); CHECK_OK(g);
    auto mid = g.value().seq;
    CHECK_OK(markRead(f.db.value(), 2, 2, mid));
    auto rs = readState(f.db.value(), 2, 2); CHECK_OK(rs);
    CHECK(rs.value().lastReadSeq == mid);
    CHECK_OK(markRead(f.db.value(), 2, 2, 0)); // назад не отматывается
    rs = readState(f.db.value(), 2, 2); CHECK_OK(rs);
    CHECK(rs.value().lastReadSeq == mid);
    CHECK_OK(addMentions(f.db.value(), 2, 2, 2));
    rs = readState(f.db.value(), 2, 2); CHECK_OK(rs);
    CHECK(rs.value().mentionCount == 2);
    auto gc = f.msgs.get(2, c); CHECK_OK(gc);
    CHECK_OK(markRead(f.db.value(), 2, 2, gc.value().seq)); // дочитали до конца
    rs = readState(f.db.value(), 2, 2); CHECK_OK(rs);
    CHECK(rs.value().mentionCount == 0);
    CHECK(a != b && b != c);
    CHECK(!markRead(f.db.value(), 2, 999, 1).ok());
    CHECK(!markRead(f.db.value(), 999, 2, 1).ok());
}

static void case_mark_all_subtree() {
    Fix f;
    send(f.msgs, 6, "n1");
    send(f.msgs, 6, "n2");
    send(f.msgs, 8, "n3");
    send(f.msgs, 2, "n4");
    CHECK_OK(markAllRead(f.db.value(), 2, 5)); // категория с подкатегорией
    auto u6 = unreadCount(f.db.value(), 2, 6); CHECK_OK(u6);
    auto u8 = unreadCount(f.db.value(), 2, 8); CHECK_OK(u8);
    auto u2 = unreadCount(f.db.value(), 2, 2); CHECK_OK(u2);
    CHECK(u6.value() == 0);
    CHECK(u8.value() == 0);
    CHECK(u2.value() == 1); // вне поддерева не тронуто
    CHECK_OK(markAllRead(f.db.value(), 2, 2)); // канал — сам
    u2 = unreadCount(f.db.value(), 2, 2); CHECK_OK(u2);
    CHECK(u2.value() == 0);
}

static void case_muted_mentions() {
    Fix f;
    CHECK_OK(setMuted(f.db.value(), 2, 2, true));
    auto rs = readState(f.db.value(), 2, 2); CHECK_OK(rs);
    CHECK(rs.value().muted);
    CHECK_OK(setMuted(f.db.value(), 2, 2, false));
    rs = readState(f.db.value(), 2, 2); CHECK_OK(rs);
    CHECK(!rs.value().muted);
    CHECK_OK(addMentions(f.db.value(), 2, 2, 3));
    CHECK_OK(addMentions(f.db.value(), 2, 2, -5)); // кламп в ноль
    rs = readState(f.db.value(), 2, 2); CHECK_OK(rs);
    CHECK(rs.value().mentionCount == 0);
    // состояние синхронизируется событием с адресатом
    auto st = f.db.value().prepare(
        "SELECT COUNT(*) FROM event_log WHERE kind='read_state.updated'");
    CHECK_OK(st);
    auto row = st.value().step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colInt(0) >= 4);
}

static void case_unread_count() {
    Fix f;
    Id a = send(f.msgs, 2, "n1");
    Id b = send(f.msgs, 2, "n2");
    send(f.msgs, 2, "n3");
    auto ga = f.msgs.get(2, a); CHECK_OK(ga);
    CHECK_OK(markRead(f.db.value(), 2, 2, ga.value().seq));
    auto u = unreadCount(f.db.value(), 2, 2); CHECK_OK(u);
    CHECK(u.value() == 2);
    CHECK_OK(f.msgs.remove(2, b)); // tombstone не считается непрочитанным
    u = unreadCount(f.db.value(), 2, 2); CHECK_OK(u);
    CHECK(u.value() == 1);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"mark_read_monotonic", case_mark_read_monotonic},
        {"mark_all_subtree", case_mark_all_subtree},
        {"muted_mentions", case_muted_mentions},
        {"unread_count", case_unread_count},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_readstate <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}