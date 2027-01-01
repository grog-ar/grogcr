// Тесты сообщений: nonce, граф, tombstone, страницы, реакции, пины (§10, §5.4).
#include "grogar/messages.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <map>
using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

// 1 owner; 2 alice; 3 bob. Узлы: 1 категория «Общее», 2/3 текст, 4 голос.
struct Fix {
    TempDbFiles tmp;
    Result<Db> db;
    MessagesService msgs;
    Fix() : tmp(tempDbPath()), db(Db::open(tmp.path)),
            msgs(db.value(), [] { return TimeMs(1000); }) {
        CHECK_OK(db);
        CHECK_OK(initialize(db.value()));
        CHECK_OK(db.value().exec(
            "INSERT INTO accounts(id,login,pw_hash,nickname,is_owner,created_at)"
            " VALUES (1,'owner','x','O',1,0),(2,'alice','x','A',0,0),(3,'bob','x','B',0,0);"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (2,1,'text','общий');"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (3,1,'text','флуд');"
            "INSERT INTO nodes(id,parent_id,type,name) VALUES (4,1,'voice','голос');"));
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

static Id send(MessagesService& m, Id author, Id node, const std::string& body,
               const std::string& nonce, std::vector<Id> parents = {}) {
    auto r = m.send(author, SendRequest{node, body, std::move(parents), nonce});
    CHECK_OK(r);
    return r.value().id;
}

static void case_send_nonce() {
    Fix f;
    auto a = f.msgs.send(2, SendRequest{2, "привет", {}, "n1"}); CHECK_OK(a);
    auto b = f.msgs.send(2, SendRequest{2, "другой текст", {}, "n1"}); CHECK_OK(b);
    CHECK(a.value().id == b.value().id);
    CHECK(b.value().bodyMd == "привет"); // ретрай не меняет сообщение
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM messages") == 1);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM event_log WHERE kind='message.created'") == 1);
    auto c = f.msgs.send(3, SendRequest{2, "привет", {}, "n1"}); CHECK_OK(c);
    CHECK(c.value().id != a.value().id); // UNIQUE per author
    CHECK(a.value().seq > 0);
    CHECK(qInt(f.db.value(), "SELECT seq FROM messages WHERE id=" + std::to_string(a.value().id))
          == a.value().seq);
}

static void case_send_validation() {
    Fix f;
    CHECK(f.msgs.send(2, SendRequest{2, "   ", {}, "n1"}).error().code == ErrorCode::InvalidArgument);
    CHECK(f.msgs.send(2, SendRequest{2, "x", {}, ""}).error().code == ErrorCode::InvalidArgument);
    CHECK(f.msgs.send(2, SendRequest{999, "x", {}, "n1"}).error().code == ErrorCode::NotFound);
    CHECK(f.msgs.send(2, SendRequest{1, "x", {}, "n1"}).error().code == ErrorCode::InvalidArgument);
    CHECK(f.msgs.send(2, SendRequest{4, "x", {}, "n1"}).error().code == ErrorCode::InvalidArgument);
    CHECK(f.msgs.send(2, SendRequest{2, std::string(kHistoryMaxBytes + 1, 'x'), {}, "n1"}).error().code
          == ErrorCode::InvalidArgument);
    // deny SEND для @everyone на узле 2 (SEND = 1<<2)
    CHECK_OK(f.db.value().exec(
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits) VALUES (2,1,0,4);"));
    auto denied = f.msgs.send(2, SendRequest{2, "x", {}, "n2"});
    CHECK(!denied.ok());
    CHECK(denied.error().perm == "SEND");
    CHECK_OK(f.msgs.send(1, SendRequest{2, "owner обходит", {}, "n3"})); // owner обходит ACL
}

static void case_parents_graph() {
    Fix f;
    Id m1 = send(f.msgs, 2, 2, "родитель", "n1");
    Id m2 = send(f.msgs, 2, 3, "чужой канал", "n2");
    Id child = send(f.msgs, 3, 2, "ответ", "n3", {m1, m1}); // дедуп
    auto g = f.msgs.get(3, child); CHECK_OK(g);
    CHECK(g.value().parents.size() == 1);
    CHECK(g.value().parents[0] == m1);
    auto kids = f.msgs.children(3, m1); CHECK_OK(kids);
    CHECK(kids.value().size() == 1);
    CHECK(kids.value()[0] == child);
    CHECK(f.msgs.send(3, SendRequest{2, "x", {m2}, "n4"}).error().code == ErrorCode::InvalidArgument);
    CHECK(f.msgs.send(3, SendRequest{2, "x", {999}, "n5"}).error().code == ErrorCode::NotFound);
    // ответ на удалённое сообщение допустим: узел графа сохраняется
    CHECK_OK(f.msgs.remove(2, m1));
    Id late = send(f.msgs, 3, 2, "ответ на удалённое", "n6", {m1});
    auto lg = f.msgs.get(3, late); CHECK_OK(lg);
    CHECK(lg.value().parents[0] == m1);
}

static void case_edit_rules() {
    Fix f;
    Id m = send(f.msgs, 2, 2, "исходник", "n1");
    auto e = f.msgs.edit(2, m, "правка"); CHECK_OK(e);
    CHECK(e.value().bodyMd == "правка");
    CHECK(e.value().editedAt == 1000);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM event_log WHERE kind='message.edited'") == 1);
    CHECK(f.msgs.edit(3, m, "чужая правка").error().code == ErrorCode::Forbidden);
    CHECK(f.msgs.edit(2, m, "  ").error().code == ErrorCode::InvalidArgument);
    CHECK(f.msgs.edit(2, 999, "x").error().code == ErrorCode::NotFound);
    CHECK_OK(f.msgs.remove(2, m));
    CHECK(f.msgs.edit(2, m, "после удаления").error().code == ErrorCode::Conflict);
}

static void case_tombstone() {
    Fix f;
    Id m = send(f.msgs, 2, 2, "тело", "n1");
    Id child = send(f.msgs, 3, 2, "ответ", "n2", {m});
    ReactionRef r; r.unicode = "👍";
    CHECK_OK(f.msgs.addReaction(3, m, r));
    CHECK_OK(f.msgs.pin(1, m));
    CHECK_OK(f.db.value().exec(
        "INSERT INTO files(id,sha256,size) VALUES (1,'h',10);"
        "INSERT INTO attachments(id,message_id,file_id) VALUES (1," + std::to_string(m) + ",1);"
        "INSERT INTO file_refs(id,file_id,ref_kind,ref_id) VALUES (1,1,'attachment',1);"
        "INSERT INTO file_refs(id,file_id,ref_kind,ref_id) VALUES (2,1,'thumb',1);"));
    CHECK_OK(f.msgs.remove(2, m));
    auto g = f.msgs.get(2, m); CHECK_OK(g);
    CHECK(g.value().bodyMd.empty());
    CHECK(g.value().deletedAt == 1000);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM reactions") == 0);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM pins") == 0);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM attachments") == 0);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM file_refs") == 0);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM files") == 1); // файл — забота файлового сервиса
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM message_parents WHERE child_id="
               + std::to_string(child)) == 1); // узел графа жив
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM event_log WHERE kind='message.deleted'") == 1);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM audit_log WHERE action='message.deleted'") == 1);
    CHECK(f.msgs.remove(2, m).error().code == ErrorCode::Conflict);
}

static void case_delete_any_perm() {
    Fix f;
    Id m = send(f.msgs, 2, 2, "жертва", "n1");
    auto denied = f.msgs.remove(3, m);
    CHECK(!denied.ok());
    CHECK(denied.error().perm == "DELETE_ANY_MESSAGE");
    // allow DELETE_ANY_MESSAGE (1<<27) для @everyone на узле
    CHECK_OK(f.db.value().exec(
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits) VALUES (2,1,134217728,0);"));
    CHECK_OK(f.msgs.remove(3, m));
    CHECK(qInt(f.db.value(), "SELECT deleted_at FROM messages WHERE id=" + std::to_string(m)) == 1000);
}

static void case_history_page() {
    Fix f;
    for (int i = 0; i < 250; ++i)
        send(f.msgs, 2, 2, "сообщение " + std::to_string(i), "n" + std::to_string(i));
    auto p = f.msgs.history(2, 2, 0, 1000); CHECK_OK(p); // кламп limit → 200
    CHECK(p.value().messages.size() == 200);
    CHECK(p.value().hasMore);
    for (std::size_t i = 1; i < p.value().messages.size(); ++i)
        CHECK(p.value().messages[i - 1].seq > p.value().messages[i].seq);
    auto last = p.value().messages.back().seq;
    auto p2 = f.msgs.history(2, 2, last, 200); CHECK_OK(p2);
    CHECK(p2.value().messages.size() == 50);
    CHECK(!p2.value().hasMore);
    CHECK(p2.value().messages.front().seq < last);
    // deny READ_HISTORY (1<<1)
    CHECK_OK(f.db.value().exec(
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits) VALUES (2,1,0,2);"));
    auto denied = f.msgs.history(2, 2, 0, 10);
    CHECK(!denied.ok());
    CHECK(denied.error().perm == "READ_HISTORY");
}

static void case_history_budget() {
    Fix f;
    std::string big(400 * 1024, 'x');
    for (int i = 0; i < 3; ++i) send(f.msgs, 2, 2, big, "n" + std::to_string(i));
    auto p = f.msgs.history(2, 2, 0, 200); CHECK_OK(p);
    CHECK(p.value().messages.size() == 2); // 3 × 400 КиБ > 1 МиБ
    CHECK(p.value().hasMore);
    // Одно сообщение больше бюджета всё равно отдаётся (иначе пагинация зациклится).
    Fix g;
    send(g.msgs, 2, 2, std::string(kHistoryMaxBytes, 'y'), "solo");
    auto one = g.msgs.history(2, 2, 0, 200); CHECK_OK(one);
    CHECK(one.value().messages.size() == 1);
}

static void case_reactions() {
    Fix f;
    Id m = send(f.msgs, 2, 2, "тело", "n1");
    ReactionRef ok; ok.unicode = "👍";
    CHECK_OK(f.msgs.addReaction(3, m, ok));
    CHECK_OK(f.msgs.addReaction(3, m, ok)); // идемпотентно
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM reactions") == 1);
    ReactionRef both; both.emojiId = 1; both.unicode = "x";
    CHECK(f.msgs.addReaction(3, m, both).error().code == ErrorCode::InvalidArgument);
    ReactionRef none;
    CHECK(f.msgs.addReaction(3, m, none).error().code == ErrorCode::InvalidArgument);
    ReactionRef missing; missing.emojiId = 999;
    CHECK(f.msgs.addReaction(3, m, missing).error().code == ErrorCode::NotFound);
    auto list = f.msgs.reactions(2, m); CHECK_OK(list);
    CHECK(list.value().size() == 1);
    CHECK(list.value()[0].accountId == 3);
    CHECK(list.value()[0].reaction.unicode == "👍");
    CHECK_OK(f.msgs.removeReaction(3, m, ok));
    CHECK(f.msgs.removeReaction(3, m, ok).error().code == ErrorCode::NotFound);
    // deny ADD_REACTIONS (1<<3)
    CHECK_OK(f.db.value().exec(
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits) VALUES (2,1,0,8);"));
    CHECK(f.msgs.addReaction(3, m, ok).error().perm == "ADD_REACTIONS");
    CHECK_OK(f.msgs.remove(2, m));
    CHECK(f.msgs.addReaction(1, m, ok).error().code == ErrorCode::Conflict);
}

static void case_pins() {
    Fix f;
    Id m = send(f.msgs, 2, 2, "тело", "n1");
    CHECK(f.msgs.pin(3, m).error().perm == "PIN"); // у @everyone нет PIN
    CHECK_OK(f.msgs.pin(1, m));
    CHECK_OK(f.msgs.pin(1, m)); // идемпотентно
    auto list = f.msgs.pins(2, 2); CHECK_OK(list);
    CHECK(list.value().size() == 1);
    CHECK(list.value()[0] == m);
    CHECK_OK(f.msgs.unpin(1, m));
    CHECK(f.msgs.unpin(1, m).error().code == ErrorCode::NotFound);
    CHECK_OK(f.msgs.remove(2, m));
    CHECK(f.msgs.pin(1, m).error().code == ErrorCode::Conflict);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"send_nonce", case_send_nonce},
        {"send_validation", case_send_validation},
        {"parents_graph", case_parents_graph},
        {"edit_rules", case_edit_rules},
        {"tombstone", case_tombstone},
        {"delete_any_perm", case_delete_any_perm},
        {"history_page", case_history_page},
        {"history_budget", case_history_budget},
        {"reactions", case_reactions},
        {"pins", case_pins},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_messages <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}