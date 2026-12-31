// Тесты ACL: чистая функция §8.2 + обвязка над БД (коммит 2).
#include "grogar/acl.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <map>

using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

static NodeAcl node(Id id, std::vector<AclOverride> ov) {
    NodeAcl n; n.nodeId = id; n.overrides = std::move(ov); return n;
}

// Кейс «Шахматы» (§8.2): @everyone deny VIEW на категории + allow роли участника.
static void case_pure_chess() {
    std::vector<NodeAcl> path = {node(2, {{kEveryoneRoleId, 0, VIEW}, {10, VIEW, 0}})};
    CHECK(effectivePerms(false, kDefaultEveryonePerms, path) & VIEW);
    // без роли участника — закрыто
    std::vector<NodeAcl> path2 = {node(2, {{kEveryoneRoleId, 0, VIEW}})};
    CHECK(!(effectivePerms(false, kDefaultEveryonePerms, path2) & VIEW));
}

static void case_pure_deny_wins() {
    std::vector<NodeAcl> path = {node(2, {{10, SEND, 0}, {11, 0, SEND}})};
    CHECK(!(effectivePerms(false, kDefaultEveryonePerms, path) & SEND));
}

// @everyone применяется ПЕРВЫМ: allow другой роли на том же узле открывает.
static void case_pure_everyone_first() {
    std::vector<NodeAcl> path = {node(2, {{kEveryoneRoleId, 0, SEND}, {10, SEND, 0}})};
    CHECK(effectivePerms(false, kDefaultEveryonePerms, path) & SEND);
}

// Глубокий узел перекрывает родителя.
static void case_pure_deep_override() {
    std::vector<NodeAcl> path = {
        node(2, {{kEveryoneRoleId, 0, VIEW}}),
        node(3, {{kEveryoneRoleId, VIEW, 0}})};
    CHECK(!(effectivePerms(false, kDefaultEveryonePerms, {path[0]}) & VIEW));
    CHECK(effectivePerms(false, kDefaultEveryonePerms, path) & VIEW);
}

static void case_pure_owner() {
    std::vector<NodeAcl> path = {node(2, {{kEveryoneRoleId, 0, kAllPerms}})};
    CHECK(effectivePerms(true, 0, path) == kAllPerms);
}

// Фикстура БД: A — owner, B — участник «шахмат», C — без роли.
static void seed(Db& db) {
    CHECK_OK(initialize(db));
    CHECK_OK(db.exec(
        "INSERT INTO accounts(id,login,pw_hash,nickname,is_owner,created_at)"
        " VALUES (10,'owner','x','O',1,0),(11,'member','x','B',0,0),(12,'plain','x','C',0,0);"
        "INSERT INTO roles(id,parent_id,position,name,global_perms,flags)"
        " VALUES (10,2,0,'chess_member',0,0);"
        "INSERT INTO account_roles(account_id,role_id,at) VALUES (11,10,0);"
        "INSERT INTO nodes(id,parent_id,type,name) VALUES (2,1,'category','Шахматы');"
        "INSERT INTO nodes(id,parent_id,type,name) VALUES (3,2,'text','партии');"
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits)"
        " VALUES (2,1,0,1),(2,10,1,0);")); // 1 = VIEW
}

static void case_db_member_filter() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path); CHECK_OK(db);
    seed(db.value());
    auto b = effectivePermsFor(db.value(), 11, 3); CHECK_OK(b);
    CHECK(b.value() & VIEW);
    auto c = effectivePermsFor(db.value(), 12, 3); CHECK_OK(c);
    CHECK(!(c.value() & VIEW)); // allow чужой роли не применяется
}

static void case_db_global_union() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path); CHECK_OK(db);
    seed(db.value());
    CHECK_OK(db.value().exec(
        "INSERT INTO roles(id,parent_id,position,name,global_perms,flags)"
        " VALUES (11,2,0,'r1',4|65536,0),(12,2,0,'r2',268435456,0);" // SEND|MANAGE_SERVER, PIN
        "INSERT INTO account_roles(account_id,role_id,at) VALUES (12,11,0),(12,12,0);"));
    auto g = globalPermsOf(db.value(), 12); CHECK_OK(g);
    CHECK(g.value() == (kDefaultEveryonePerms | SEND | MANAGE_SERVER | PIN));
}

static void case_db_deep_override() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path); CHECK_OK(db);
    seed(db.value());
    CHECK_OK(db.value().exec(
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits) VALUES (3,1,1,0);"));
    auto cat = effectivePermsFor(db.value(), 12, 2); CHECK_OK(cat);
    CHECK(!(cat.value() & VIEW));
    auto chan = effectivePermsFor(db.value(), 12, 3); CHECK_OK(chan);
    CHECK(chan.value() & VIEW); // глубокий allow @everyone перекрывает deny категории
}

static void case_db_owner_bypass() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path); CHECK_OK(db);
    seed(db.value());
    auto o = effectivePermsFor(db.value(), 10, 2); CHECK_OK(o);
    CHECK(o.value() == kAllPerms);
    auto g = globalPermsOf(db.value(), 10); CHECK_OK(g);
    CHECK(g.value() == kAllPerms);
}

static void case_require_perm_error() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path); CHECK_OK(db);
    seed(db.value());
    auto r = requirePerm(db.value(), 12, 2, VIEW);
    CHECK(!r.ok());
    CHECK(r.error().code == ErrorCode::Forbidden);
    CHECK(r.error().perm == "VIEW");
    CHECK_OK(requirePerm(db.value(), 11, 3, VIEW));
    CHECK_OK(requirePerm(db.value(), 12, 0, SEND));   // глобально SEND есть у @everyone
    auto g = requirePerm(db.value(), 12, 0, MANAGE_SERVER);
    CHECK(!g.ok());
    CHECK(g.error().perm == "MANAGE_SERVER");
    auto nf = requirePerm(db.value(), 999, 0, SEND);
    CHECK(!nf.ok());
    CHECK(nf.error().code == ErrorCode::NotFound);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"pure_chess", case_pure_chess},
        {"pure_deny_wins", case_pure_deny_wins},
        {"pure_everyone_first", case_pure_everyone_first},
        {"pure_deep_override", case_pure_deep_override},
        {"pure_owner", case_pure_owner},
        {"db_member_filter", case_db_member_filter},
        {"db_global_union", case_db_global_union},
        {"db_deep_override", case_db_deep_override},
        {"db_owner_bypass", case_db_owner_bypass},
        {"require_perm_error", case_require_perm_error},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_acl <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}