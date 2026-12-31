// Тесты категорий/каналов/ACL: §9 + §8.2 через сервис (коммит 3).
#include "grogar/channels.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <map>
using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

// 1 owner; 2 plain; 3 moder (роль 10: MANAGE_CHANNELS|MANAGE_ACL глобально).
struct Fix {
    TempDbFiles tmp;
    Result<Db> db;
    ChannelsService ch;
    Fix() : tmp(tempDbPath()), db(Db::open(tmp.path)),
            ch(db.value(), [] { return TimeMs(1000); }) {
        CHECK_OK(db);
        CHECK_OK(initialize(db.value()));
        CHECK_OK(db.value().exec(
            "INSERT INTO accounts(id,login,pw_hash,nickname,is_owner,created_at)"
            " VALUES (1,'owner','x','O',1,0),(2,'plain','x','P',0,0),(3,'moder','x','M',0,0);"
            "INSERT INTO roles(id,parent_id,position,name,global_perms,flags)"
            " VALUES (10,2,0,'moders',192,0);" // MANAGE_CHANNELS|MANAGE_ACL
            "INSERT INTO account_roles(account_id,role_id,at) VALUES (3,10,0);"));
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

static void case_create_tree() {
    Fix f;
    auto c = f.ch.createCategory(1, kSystemCategoryId, "Игры"); CHECK_OK(c);
    auto t = f.ch.createChannel(1, c.value(), NodeType::Text, "общий"); CHECK_OK(t);
    auto v = f.ch.createChannel(1, c.value(), NodeType::Voice, "голос", 5); CHECK_OK(v);
    auto n = f.ch.node(v.value()); CHECK_OK(n);
    CHECK(n.value().voiceUserLimit && *n.value().voiceUserLimit == 5);
    CHECK(n.value().type == NodeType::Voice);
    // канал под каналом / тип category через createChannel — нельзя
    CHECK(f.ch.createChannel(1, t.value(), NodeType::Text, "x").error().code
          == ErrorCode::InvalidArgument);
    CHECK(f.ch.createChannel(1, c.value(), NodeType::Category, "x").error().code
          == ErrorCode::InvalidArgument);
    CHECK(f.ch.createChannel(1, c.value(), NodeType::Dm, "x").error().code
          == ErrorCode::InvalidArgument);
    // лимит участников: только голос, ≥1
    CHECK(f.ch.createChannel(1, c.value(), NodeType::Text, "x", 5).error().code
          == ErrorCode::InvalidArgument);
    CHECK(f.ch.createChannel(1, c.value(), NodeType::Voice, "x", 0).error().code
          == ErrorCode::InvalidArgument);
    // категория в корне — owner может
    CHECK_OK(f.ch.createCategory(1, std::nullopt, "Корневая"));
    // пустое имя
    CHECK(f.ch.createCategory(1, kSystemCategoryId, "  ").error().code
          == ErrorCode::InvalidArgument);
}

static void case_depth_limit() {
    Fix f;
    Id cur = kSystemCategoryId; // глубина 1
    for (int i = 0; i < kMaxCategoryDepth - 1; ++i) {
        auto n = f.ch.createCategory(1, cur, "уровень");
        CHECK_OK(n);
        cur = n.value();
    }
    // cur на глубине 64; следующий — отказ
    auto over = f.ch.createCategory(1, cur, "перебор");
    CHECK(!over.ok());
    CHECK(over.error().code == ErrorCode::InvalidArgument);
    // канал на глубине 64+1 допустим (каналы не считают глубину категорий)
    CHECK_OK(f.ch.createChannel(1, cur, NodeType::Text, "лист"));
}

static void case_manage_perms() {
    Fix f;
    auto denied = f.ch.createCategory(2, kSystemCategoryId, "нельзя");
    CHECK(!denied.ok());
    CHECK(denied.error().perm == "MANAGE_CHANNELS");
    CHECK_OK(f.ch.createCategory(3, kSystemCategoryId, "moder-cat")); // глобальный бит
    // ACL-driven: allow MANAGE_CHANNELS для @everyone на категории → plain может внутри
    auto c = f.ch.createCategory(1, kSystemCategoryId, "открытая"); CHECK_OK(c);
    CHECK_OK(f.ch.setAcl(1, c.value(), kEveryoneRoleId, MANAGE_CHANNELS, 0));
    CHECK_OK(f.ch.createCategory(2, c.value(), "подкатегория plain"));
    CHECK_OK(f.ch.createChannel(2, c.value(), NodeType::Text, "канал plain"));
}

static void case_move_rules() {
    Fix f;
    auto a = f.ch.createCategory(1, kSystemCategoryId, "A"); CHECK_OK(a);
    auto b = f.ch.createCategory(1, kSystemCategoryId, "B"); CHECK_OK(b);
    auto sub = f.ch.createCategory(1, a.value(), "A-sub"); CHECK_OK(sub);
    auto t = f.ch.createChannel(1, a.value(), NodeType::Text, "чат"); CHECK_OK(t);
    CHECK_OK(f.db.value().exec(
        "INSERT INTO messages(id,node_id,author_id,seq,created_at,client_nonce)"
        " VALUES (1," + std::to_string(t.value()) + ",1,1,0,'n1');"));
    CHECK_OK(f.ch.setAcl(1, t.value(), kEveryoneRoleId, 0, SEND));
    // перенос канала: история и ACL целы
    CHECK_OK(f.ch.move(1, t.value(), b.value()));
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM messages WHERE id=1") == 1);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM node_acl WHERE node_id="
               + std::to_string(t.value())) == 1);
    auto n = f.ch.node(t.value()); CHECK_OK(n);
    CHECK(n.value().parentId && *n.value().parentId == b.value());
    // канал в корень — нельзя
    CHECK(f.ch.move(1, t.value(), std::nullopt).error().code == ErrorCode::InvalidArgument);
    // категория в своего потомка / в себя — цикл
    CHECK(f.ch.move(1, a.value(), sub.value()).error().code == ErrorCode::Conflict);
    CHECK(f.ch.move(1, a.value(), a.value()).error().code == ErrorCode::Conflict);
    // системная категория не перемещается; plain без прав
    CHECK(f.ch.move(1, kSystemCategoryId, a.value()).error().code == ErrorCode::Forbidden);
    CHECK(f.ch.move(2, t.value(), a.value()).error().code == ErrorCode::Forbidden);
    // категория в корень — owner может
    CHECK_OK(f.ch.move(1, a.value(), std::nullopt));
    n = f.ch.node(a.value()); CHECK_OK(n);
    CHECK(!n.value().parentId);
}

static void case_remove_rules() {
    Fix f;
    auto c = f.ch.createCategory(1, kSystemCategoryId, "C"); CHECK_OK(c);
    auto t = f.ch.createChannel(1, c.value(), NodeType::Text, "чат"); CHECK_OK(t);
    CHECK_OK(f.db.value().exec(
        "INSERT INTO messages(id,node_id,author_id,seq,created_at,client_nonce)"
        " VALUES (1," + std::to_string(t.value()) + ",1,1,0,'n1');"
        "INSERT INTO reactions VALUES (1,1,NULL,'👍');"
        "INSERT INTO pins(node_id,message_id,pinned_by,at) VALUES ("
        + std::to_string(t.value()) + ",1,1,0);"
        "INSERT INTO read_state(account_id,node_id,last_read_seq) VALUES (1,"
        + std::to_string(t.value()) + ",1);"));
    CHECK_OK(f.ch.setAcl(1, t.value(), kEveryoneRoleId, 0, SEND));
    // непустая категория не удаляется
    CHECK(f.ch.remove(1, c.value()).error().code == ErrorCode::Conflict);
    // канал — каскад
    CHECK_OK(f.ch.remove(1, t.value()));
    CHECK(qInt(f.db.value(), "SELECT (SELECT COUNT(*) FROM messages)+(SELECT COUNT(*) FROM reactions)"
               "+(SELECT COUNT(*) FROM pins)+(SELECT COUNT(*) FROM read_state)"
               "+(SELECT COUNT(*) FROM node_acl)") == 0);
    // теперь пустая категория удаляется
    CHECK_OK(f.ch.remove(1, c.value()));
    // системная — нельзя; dm — вне ведения сервиса; plain — без прав
    CHECK(f.ch.remove(1, kSystemCategoryId).error().code == ErrorCode::Forbidden);
    CHECK_OK(f.db.value().exec("INSERT INTO nodes(id,parent_id,type,name) VALUES (50,NULL,'dm','ЛС');"));
    CHECK(f.ch.remove(1, 50).error().code == ErrorCode::InvalidArgument);
    auto c2 = f.ch.createCategory(1, kSystemCategoryId, "C2"); CHECK_OK(c2);
    CHECK(f.ch.remove(2, c2.value()).error().code == ErrorCode::Forbidden);
}

static void case_acl_bits() {
    Fix f;
    auto c = f.ch.createCategory(1, kSystemCategoryId, "C"); CHECK_OK(c);
    // глобальный бит в node_acl запрещён (§8.5: только N)
    CHECK(f.ch.setAcl(1, c.value(), kEveryoneRoleId, MANAGE_SERVER, 0).error().code
          == ErrorCode::InvalidArgument);
    CHECK(f.ch.setAcl(1, c.value(), kEveryoneRoleId, 0, BAN_ACCOUNT).error().code
          == ErrorCode::InvalidArgument);
    CHECK_OK(f.ch.setAcl(1, c.value(), kEveryoneRoleId, VIEW, SEND));
    auto a = f.ch.acl(c.value()); CHECK_OK(a);
    CHECK(a.value().size() == 1);
    CHECK(a.value()[0].allow == VIEW);
    CHECK(a.value()[0].deny == SEND);
    // upsert
    CHECK_OK(f.ch.setAcl(1, c.value(), kEveryoneRoleId, SEND, 0));
    a = f.ch.acl(c.value()); CHECK_OK(a);
    CHECK(a.value().size() == 1);
    CHECK(a.value()[0].allow == SEND);
    CHECK_OK(f.ch.clearAcl(1, c.value(), kEveryoneRoleId));
    CHECK(f.ch.clearAcl(1, c.value(), kEveryoneRoleId).error().code == ErrorCode::NotFound);
    CHECK(f.ch.setAcl(1, c.value(), 999, VIEW, 0).error().code == ErrorCode::NotFound);
    CHECK(f.ch.setAcl(2, c.value(), kEveryoneRoleId, VIEW, 0).error().code == ErrorCode::Forbidden);
    CHECK(f.ch.setAcl(1, 999, kEveryoneRoleId, VIEW, 0).error().code == ErrorCode::NotFound);
}

static void case_acl_effect() {
    Fix f;
    // «Шахматы» через сервис: deny VIEW @everyone + allow VIEW роли участника.
    CHECK_OK(f.db.value().exec(
        "INSERT INTO accounts(id,login,pw_hash,nickname,created_at)"
        " VALUES (10,'member','x','B',0),(11,'outsider','x','C',0);"
        "INSERT INTO roles(id,parent_id,position,name,global_perms,flags)"
        " VALUES (20,2,1,'chess_member',0,0);"
        "INSERT INTO account_roles(account_id,role_id,at) VALUES (10,20,0);"));
    auto c = f.ch.createCategory(1, kSystemCategoryId, "Шахматы"); CHECK_OK(c);
    auto t = f.ch.createChannel(1, c.value(), NodeType::Text, "партии"); CHECK_OK(t);
    CHECK_OK(f.ch.setAcl(1, c.value(), kEveryoneRoleId, 0, VIEW));
    CHECK_OK(f.ch.setAcl(1, c.value(), 20, VIEW, 0));
    auto m = effectivePermsFor(f.db.value(), 10, t.value()); CHECK_OK(m);
    CHECK(m.value() & VIEW);
    auto o = effectivePermsFor(f.db.value(), 11, t.value()); CHECK_OK(o);
    CHECK(!(o.value() & VIEW));
    auto own = effectivePermsFor(f.db.value(), 1, t.value()); CHECK_OK(own);
    CHECK(own.value() == kAllPerms);
}

static void case_reads() {
    Fix f;
    auto c = f.ch.createCategory(1, kSystemCategoryId, "C"); CHECK_OK(c);
    auto t1 = f.ch.createChannel(1, c.value(), NodeType::Text, "первый"); CHECK_OK(t1);
    auto t2 = f.ch.createChannel(1, c.value(), NodeType::Text, "второй"); CHECK_OK(t2);
    auto kids = f.ch.children(c.value()); CHECK_OK(kids);
    CHECK(kids.value().size() == 2);
    CHECK(kids.value()[0].id == t1.value()); // порядок position
    CHECK(kids.value()[1].position > kids.value()[0].position);
    auto path = f.ch.pathToRoot(t1.value()); CHECK_OK(path);
    CHECK(path.value().size() == 3);
    CHECK(path.value()[0] == kSystemCategoryId);
    CHECK(path.value()[1] == c.value());
    CHECK(path.value()[2] == t1.value());
    auto roots = f.ch.children(std::nullopt); CHECK_OK(roots);
    CHECK(roots.value().size() == 1);
    CHECK(roots.value()[0].id == kSystemCategoryId);
    CHECK(f.ch.node(999).error().code == ErrorCode::NotFound);
    CHECK(f.ch.pathToRoot(999).error().code == ErrorCode::NotFound);
    CHECK(f.ch.acl(999).error().code == ErrorCode::NotFound);
    CHECK_OK(f.ch.rename(1, t1.value(), "переименован"));
    auto n = f.ch.node(t1.value()); CHECK_OK(n);
    CHECK(n.value().name == "переименован");
    CHECK(f.ch.rename(2, t1.value(), "x").error().code == ErrorCode::Forbidden);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"create_tree", case_create_tree},
        {"depth_limit", case_depth_limit},
        {"manage_perms", case_manage_perms},
        {"move_rules", case_move_rules},
        {"remove_rules", case_remove_rules},
        {"acl_bits", case_acl_bits},
        {"acl_effect", case_acl_effect},
        {"reads", case_reads},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_channels <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}