// Тесты схемы/миграций/транзакций grogar-core (коммит 1).
// Запуск: test_schema <кейс>; кейсы регистрируются в CTest по одному.
#include "grogar/db.h"
#include "grogar/perms.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

static std::int64_t qInt(Db& db, const char* sql) {
    auto st = db.prepare(sql);
    CHECK_OK(st);
    auto row = st.value().step();
    CHECK_OK(row);
    CHECK(row.value());
    return st.value().colInt(0);
}

static std::vector<std::string> tables(Db& db) {
    auto st = db.prepare(
        "SELECT name FROM sqlite_master WHERE type='table' "
        "AND name NOT LIKE 'sqlite_%' ORDER BY name");
    CHECK_OK(st);
    std::vector<std::string> out;
    for (;;) {
        auto row = st.value().step();
        CHECK_OK(row);
        if (!row.value()) break;
        out.push_back(st.value().colText(0));
    }
    return out;
}

// Все 24 таблицы спеки §18 (сортировка по имени).
static const std::vector<std::string> kExpectedTables = {
    "account_roles", "accounts", "attachments", "audit_log", "buckets", "emoji",
    "event_log", "file_locations", "file_refs", "files", "invite_roles",
    "invite_uses", "invites", "message_parents", "messages", "meta", "node_acl",
    "nodes", "owner_tokens", "pins", "reactions", "read_state", "roles",
    "sessions",
};

static void case_fresh_tables() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    CHECK_OK(migrate(db.value()));
    auto got = tables(db.value());
    CHECK(got == kExpectedTables);
    CHECK(qInt(db.value(), "SELECT schema_version FROM meta") == kSchemaVersion);
}

static void case_idempotent() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    CHECK_OK(initialize(db.value()));
    CHECK_OK(initialize(db.value())); // повтор — no-op
    CHECK_OK(migrate(db.value()));
    CHECK(qInt(db.value(), "SELECT schema_version FROM meta") == 1);
    CHECK(qInt(db.value(), "SELECT COUNT(*) FROM roles") == 2);
    CHECK(qInt(db.value(), "SELECT COUNT(*) FROM nodes") == 1);
}

static void case_pragmas() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    auto st = db.value().prepare("PRAGMA journal_mode");
    CHECK_OK(st);
    auto row = st.value().step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colText(0) == "wal");
    CHECK(qInt(db.value(), "PRAGMA foreign_keys") == 1);
    CHECK(qInt(db.value(), "PRAGMA cache_size") == -8000);
    CHECK(qInt(db.value(), "PRAGMA mmap_size") == 0);
    CHECK(qInt(db.value(), "PRAGMA busy_timeout") == 5000);
}

static void case_meta() {
    std::string path = tempDbPath();
    TempDbFiles tmp(path);
    std::string sid;
    {
        auto db = Db::open(path);
        CHECK_OK(db);
        CHECK_OK(migrate(db.value()));
        auto r = serverId(db.value());
        CHECK_OK(r);
        sid = r.value();
        CHECK(sid.size() == 32);
        CHECK_OK(setServerName(db.value(), "Тестовый сервер"));
        CHECK_OK(setTlsFingerprint(db.value(), "SHA256:AA"));
    }
    {
        auto db = Db::open(path); // переоткрытие: server_id стабилен
        CHECK_OK(db);
        auto r = serverId(db.value());
        CHECK_OK(r);
        CHECK(r.value() == sid);
        auto n = serverName(db.value());
        CHECK_OK(n);
        CHECK(n.value() == "Тестовый сервер");
        auto f = tlsFingerprint(db.value());
        CHECK_OK(f);
        CHECK(f.value() == "SHA256:AA");
    }
}

static void case_bootstrap() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    CHECK_OK(initialize(db.value()));
    // Системные роли: flags & 1 (system), корректные маски прав.
    CHECK(qInt(db.value(), "SELECT flags FROM roles WHERE id=1") == 1);
    CHECK(qInt(db.value(), "SELECT flags FROM roles WHERE id=2") == 1);
    CHECK(static_cast<std::uint64_t>(
              qInt(db.value(), "SELECT global_perms FROM roles WHERE id=1"))
          == kDefaultEveryonePerms);
    CHECK(static_cast<std::uint64_t>(
              qInt(db.value(), "SELECT global_perms FROM roles WHERE id=2"))
          == kAllPerms);
    CHECK(qInt(db.value(), "SELECT parent_id IS NULL FROM roles WHERE id=1") == 1);
    CHECK(qInt(db.value(), "SELECT parent_id IS NULL FROM roles WHERE id=2") == 1);
    // Системная корневая категория «Общее».
    auto st = db.value().prepare("SELECT name,type,parent_id IS NULL FROM nodes WHERE id=1");
    CHECK_OK(st);
    auto row = st.value().step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colText(0) == "Общее");
    CHECK(st.value().colText(1) == "category");
    CHECK(st.value().colInt(2) == 1);
}

static void seedAccountAndChannel(Db& db) {
    CHECK_OK(db.exec(
        "INSERT INTO accounts(id,login,pw_hash,nickname,created_at)"
        " VALUES (1,'alice','x','Alice',0);"
        "INSERT INTO nodes(id,parent_id,type,name) VALUES (2,1,'text','общий');"));
}

static void case_constraints() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    CHECK_OK(initialize(db.value()));
    seedAccountAndChannel(db.value());
    CHECK_OK(db.value().exec(
        "INSERT INTO messages(id,node_id,author_id,seq,created_at,client_nonce)"
        " VALUES (1,2,1,1,0,'n1')"));
    // UNIQUE(author_id, client_nonce)
    CHECK(!db.value().exec(
        "INSERT INTO messages(id,node_id,author_id,seq,created_at,client_nonce)"
        " VALUES (2,2,1,2,0,'n1')").ok());
    // канал не в корне (CHECK спеки §9)
    CHECK(!db.value().exec(
        "INSERT INTO nodes(id,parent_id,type,name) VALUES (3,NULL,'text','плохо')").ok());
    // reactions: ровно одно из emoji_id | unicode
    CHECK(!db.value().exec(
        "INSERT INTO reactions VALUES (1,1,NULL,NULL)").ok());
    CHECK(!db.value().exec(
        "INSERT INTO reactions VALUES (1,1,1,'x')").ok());
    CHECK_OK(db.value().exec("INSERT INTO reactions VALUES (1,1,NULL,'👍')"));
}

static void case_fk() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    CHECK_OK(initialize(db.value()));
    seedAccountAndChannel(db.value());
    // FK: сообщение в несуществующий узел
    CHECK(!db.value().exec(
        "INSERT INTO messages(id,node_id,author_id,seq,created_at,client_nonce)"
        " VALUES (1,99,1,1,0,'n1')").ok());
    // Каскад: удаление канала уносит сообщения/реакции
    CHECK_OK(db.value().exec(
        "INSERT INTO messages(id,node_id,author_id,seq,created_at,client_nonce)"
        " VALUES (1,2,1,1,0,'n1');"
        "INSERT INTO reactions VALUES (1,1,NULL,'👍');"));
    CHECK_OK(db.value().exec("DELETE FROM nodes WHERE id=2"));
    CHECK(qInt(db.value(), "SELECT COUNT(*) FROM messages") == 0);
    CHECK(qInt(db.value(), "SELECT COUNT(*) FROM reactions") == 0);
}

static void case_tx_nested() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    CHECK_OK(initialize(db.value()));
    // Внешняя транзакция + вложенный SAVEPOINT: откат вложенной не трогает внешнюю.
    {
        Tx outer(db.value());
        CHECK(outer.active());
        CHECK_OK(db.value().exec(
            "INSERT INTO accounts(id,login,pw_hash,nickname,created_at)"
            " VALUES (10,'outer','x','O',0)"));
        {
            Tx inner(db.value());
            CHECK(inner.active());
            CHECK_OK(db.value().exec(
                "INSERT INTO accounts(id,login,pw_hash,nickname,created_at)"
                " VALUES (11,'inner','x','I',0)"));
            inner.rollback();
        }
        CHECK(qInt(db.value(), "SELECT COUNT(*) FROM accounts WHERE id=11") == 0);
        CHECK(qInt(db.value(), "SELECT COUNT(*) FROM accounts WHERE id=10") == 1);
        CHECK_OK(outer.commit());
    }
    CHECK(qInt(db.value(), "SELECT COUNT(*) FROM accounts WHERE id=10") == 1);
    // Деструктор без commit → откат.
    {
        Tx t(db.value());
        CHECK_OK(db.value().exec(
            "INSERT INTO accounts(id,login,pw_hash,nickname,created_at)"
            " VALUES (12,'rolled','x','R',0)"));
    }
    CHECK(qInt(db.value(), "SELECT COUNT(*) FROM accounts WHERE id=12") == 0);
}

static void case_version_guard() {
    TempDbFiles tmp(tempDbPath());
    auto db = Db::open(tmp.path);
    CHECK_OK(db);
    CHECK_OK(migrate(db.value()));
    CHECK_OK(db.value().exec("UPDATE meta SET schema_version=99"));
    auto s = migrate(db.value());
    CHECK(!s.ok());
    CHECK(s.error().code == ErrorCode::Internal);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"fresh_tables", case_fresh_tables},
        {"idempotent", case_idempotent},
        {"pragmas", case_pragmas},
        {"meta", case_meta},
        {"bootstrap", case_bootstrap},
        {"constraints", case_constraints},
        {"fk", case_fk},
        {"tx_nested", case_tx_nested},
        {"version_guard", case_version_guard},
    };
    if (argc != 2) {
        std::fprintf(stderr, "использование: test_schema <кейс>\nкейсы:");
        for (const auto& kv : cases) std::fprintf(stderr, " %s", kv.first.c_str());
        std::fprintf(stderr, "\n");
        return 2;
    }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}