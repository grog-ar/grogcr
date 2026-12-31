// Тесты инвайтов: §7 (коммит 3). Время инъектировано (t=1'000'000 мс).
#include "grogar/invites.h"
#include "grogar/schema.h"
#include "test_util.h"
#include <map>
using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

static const char* kPw = "correct-horse-1";
static constexpr TimeMs kNow = 1000000;

// 1 owner; 2 user2 (CREATE_INVITES|REVOKE_USER_INVITES); 3 user3 (CREATE_INVITES);
// 4 user4 (REVOKE_ANY_INVITE|BAN_BY_INVITE); 5 plain. Роли 20/21/22 (21,22 — группа g).
struct Fix {
    TempDbFiles tmp;
    Result<Db> db;
    InvitesService inv;
    Fix() : tmp(tempDbPath()), db(Db::open(tmp.path)),
            inv(db.value(), [] { return kNow; }) {
        CHECK_OK(db);
        CHECK_OK(initialize(db.value()));
        CHECK_OK(db.value().exec(
            "INSERT INTO accounts(id,login,pw_hash,nickname,is_owner,created_at)"
            " VALUES (1,'owner','x','O',1,0),(2,'user2','x','B',0,0),(3,'user3','x','C',0,0),"
            "        (4,'user4','x','D',0,0),(5,'plain','x','E',0,0);"
            "INSERT INTO roles(id,parent_id,position,name,global_perms,flags,exclusive_group)"
            " VALUES (10,2,0,'r2',20971520,0,NULL),"   // CREATE_INVITES|REVOKE_USER_INVITES
            "        (11,2,1,'r3',4194304,0,NULL),"    // CREATE_INVITES
            "        (12,2,2,'r4',41943040,0,NULL),"   // REVOKE_ANY_INVITE|BAN_BY_INVITE
            "        (20,2,3,'chess',0,0,NULL),"
            "        (21,2,4,'g1',0,0,'g'),(22,2,5,'g2',0,0,'g');"
            "INSERT INTO account_roles(account_id,role_id,at)"
            " VALUES (2,10,0),(3,11,0),(4,12,0);"));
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

static void case_create_redeem_limit() {
    Fix f;
    InviteParams p;
    p.maxUses = 2;
    p.roleIds = {20};
    p.label = "шахматы";
    auto c = f.inv.create(1, p); CHECK_OK(c);
    CHECK(c.value().code.size() == 32); // 128 бит
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM invites WHERE code_hash='"
               + c.value().code + "'") == 0); // в БД — хеш, не код
    auto a = f.inv.redeem(c.value().code, "alice", kPw, "Алиса", "1.2.3.4"); CHECK_OK(a);
    auto b = f.inv.redeem(c.value().code, "bob", kPw, "Боб", "5.6.7.8"); CHECK_OK(b);
    auto third = f.inv.redeem(c.value().code, "carol", kPw, "Кэрол", "");
    CHECK(!third.ok());
    CHECK(third.error().code == ErrorCode::Conflict);
    CHECK(qInt(f.db.value(), "SELECT uses FROM invites WHERE id=" + std::to_string(c.value().id)) == 2);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM invite_uses") == 2);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM account_roles WHERE role_id=20") == 2);
    auto ip = f.db.value().prepare("SELECT ip FROM invite_uses WHERE account_id=?");
    CHECK_OK(ip);
    auto row = ip.value().bindInt(1, a.value()).step(); CHECK_OK(row); CHECK(row.value());
    CHECK(ip.value().colText(0) == "1.2.3.4");
    auto lst = f.inv.list(1, false); CHECK_OK(lst);
    CHECK(lst.value().size() == 1);
    CHECK(lst.value()[0].roleIds.size() == 1);
}

static void case_redeem_validation() {
    Fix f;
    InviteParams p;
    p.expiresAt = kNow - 1; // уже истёк
    auto e = f.inv.create(1, p); CHECK_OK(e);
    auto r = f.inv.redeem(e.value().code, "alice", kPw, "A", "");
    CHECK(!r.ok());
    CHECK(r.error().code == ErrorCode::Conflict);
    InviteParams q; // бессрочный
    auto v = f.inv.create(1, q); CHECK_OK(v);
    CHECK_OK(f.inv.revoke(1, v.value().id, false, false, ""));
    r = f.inv.redeem(v.value().code, "alice", kPw, "A", "");
    CHECK(!r.ok());
    CHECK(r.error().code == ErrorCode::Conflict);
    auto w = f.inv.create(1, q); CHECK_OK(w);
    CHECK(f.inv.redeem(w.value().code, "alice", "short", "A", "").error().code
          == ErrorCode::InvalidArgument);
    CHECK(f.inv.redeem("no-such-code", "alice", kPw, "A", "").error().code
          == ErrorCode::NotFound);
    CHECK_OK(f.inv.redeem(w.value().code, "alice", kPw, "A", ""));
    CHECK(f.inv.redeem(w.value().code, "alice", kPw, "A2", "").error().code
          == ErrorCode::Conflict); // логин занят
}

static void case_create_perms() {
    Fix f;
    InviteParams p;
    auto denied = f.inv.create(5, p);
    CHECK(!denied.ok());
    CHECK(denied.error().perm == "CREATE_INVITES");
    CHECK_OK(f.inv.create(3, p));
    p.roleIds = {21, 22}; // одна группа
    CHECK(f.inv.create(1, p).error().code == ErrorCode::Conflict);
    p.roleIds = {999};
    CHECK(f.inv.create(1, p).error().code == ErrorCode::NotFound);
    p.roleIds = {};
    p.maxUses = 0;
    CHECK(f.inv.create(1, p).error().code == ErrorCode::InvalidArgument);
}

static void case_revoke_perms() {
    Fix f;
    InviteParams p;
    auto i3 = f.inv.create(3, p); CHECK_OK(i3);
    auto i3b = f.inv.create(3, p); CHECK_OK(i3b);
    // user3 имеет CREATE_INVITES, но не REVOKE_USER_INVITES → свой отозвать не может
    CHECK(f.inv.revoke(3, i3.value().id, false, false, "").error().code == ErrorCode::Forbidden);
    // user2 (REVOKE_USER_INVITES): свой может, чужой — нет
    auto i2 = f.inv.create(2, p); CHECK_OK(i2);
    CHECK_OK(f.inv.revoke(2, i2.value().id, false, false, ""));
    CHECK(f.inv.revoke(2, i3.value().id, false, false, "").error().code == ErrorCode::Forbidden);
    // user4 (REVOKE_ANY_INVITE): чужой может
    CHECK_OK(f.inv.revoke(4, i3.value().id, false, false, ""));
    CHECK(f.inv.revoke(5, i3b.value().id, false, false, "").error().code == ErrorCode::Forbidden);
    CHECK(f.inv.revoke(1, i3.value().id, false, false, "").error().code == ErrorCode::Conflict);
    CHECK(f.inv.list(3, false).error().code == ErrorCode::Forbidden);
    auto mine = f.inv.list(3, true); CHECK_OK(mine);
    CHECK(mine.value().size() == 2);
}

static void case_revoke_kick() {
    Fix f;
    InviteParams p;
    auto c = f.inv.create(1, p); CHECK_OK(c);
    auto a = f.inv.redeem(c.value().code, "alice", kPw, "A", ""); CHECK_OK(a);
    CHECK_OK(f.db.value().exec(
        "INSERT INTO sessions(account_id,token_hash,device_name,created_at,last_seen)"
        " VALUES (" + std::to_string(a.value()) + ",'tok','pc',0,0);"));
    CHECK_OK(f.inv.revoke(1, c.value().id, true, false, ""));
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM sessions WHERE revoked_at IS NULL") == 0);
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM invite_uses") == 1); // история цела
    auto st = f.db.value().prepare("SELECT state FROM accounts WHERE id=?");
    CHECK_OK(st);
    auto row = st.value().bindInt(1, a.value()).step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colText(0) == "active"); // кик ≠ бан
}

static void case_revoke_ban() {
    Fix f;
    InviteParams p;
    auto c = f.inv.create(1, p); CHECK_OK(c);
    auto a = f.inv.redeem(c.value().code, "alice", kPw, "A", ""); CHECK_OK(a);
    CHECK_OK(f.db.value().exec(
        "INSERT INTO sessions(account_id,token_hash,device_name,created_at,last_seen)"
        " VALUES (" + std::to_string(a.value()) + ",'tok','pc',0,0);"));
    CHECK(f.inv.revoke(1, c.value().id, true, true, "  ").error().code == ErrorCode::InvalidArgument);
    CHECK_OK(f.inv.revoke(1, c.value().id, true, true, "массовый спам"));
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM sessions WHERE revoked_at IS NULL") == 0);
    auto st = f.db.value().prepare("SELECT state,ban_reason FROM accounts WHERE id=?");
    CHECK_OK(st);
    auto row = st.value().bindInt(1, a.value()).step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colText(0) == "banned");
    CHECK(st.value().colText(1) == "массовый спам");
    CHECK(qInt(f.db.value(), "SELECT COUNT(*) FROM invite_uses") == 1);
}

static void case_ban_by_invite() {
    Fix f;
    InviteParams p;
    auto c = f.inv.create(1, p); CHECK_OK(c);
    auto a = f.inv.redeem(c.value().code, "alice", kPw, "A", ""); CHECK_OK(a);
    auto b = f.inv.redeem(c.value().code, "bob", kPw, "B", ""); CHECK_OK(b);
    // owner «вошёл» по инвайту (ручная запись) + уже забаненный
    CHECK_OK(f.db.value().exec(
        "INSERT INTO invite_uses(invite_id,account_id,at,ip) VALUES ("
        + std::to_string(c.value().id) + ",1,0,'');"
        "UPDATE accounts SET state='banned',banned_at=0,ban_reason='старый' WHERE id="
        + std::to_string(b.value()) + ";"));
    CHECK(f.inv.banByInvite(5, c.value().id, "спам").error().perm == "BAN_BY_INVITE");
    CHECK(f.inv.banByInvite(4, c.value().id, " ").error().code == ErrorCode::InvalidArgument);
    CHECK_OK(f.inv.banByInvite(4, c.value().id, "спам-волна"));
    auto st = f.db.value().prepare("SELECT state FROM accounts WHERE id=?");
    CHECK_OK(st);
    auto row = st.value().bindInt(1, a.value()).step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colText(0) == "banned");
    CHECK_OK(st.value().reset());
    row = st.value().bindInt(1, 1).step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colText(0) == "active"); // owner пропущен
    CHECK(qInt(f.db.value(), "SELECT revoked_at IS NULL FROM invites WHERE id="
               + std::to_string(c.value().id)) == 1); // инвайт НЕ отозван (§7)
    CHECK_OK(f.inv.banByInvite(4, c.value().id, "ещё")); // идемпотентно
}

static void case_revoke_all_by_user() {
    Fix f;
    InviteParams p;
    CHECK_OK(f.inv.create(3, p));
    CHECK_OK(f.inv.create(3, p));
    CHECK(f.inv.revokeAllByUser(5, 3, false, false, "").error().perm == "REVOKE_USER_INVITES");
    auto n = f.inv.revokeAllByUser(2, 3, false, false, ""); CHECK_OK(n);
    CHECK(n.value() == 2);
    n = f.inv.revokeAllByUser(2, 3, false, false, ""); CHECK_OK(n);
    CHECK(n.value() == 0);
    CHECK(f.inv.revokeAllByUser(2, 999, false, false, "").error().code == ErrorCode::NotFound);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"create_redeem_limit", case_create_redeem_limit},
        {"redeem_validation", case_redeem_validation},
        {"create_perms", case_create_perms},
        {"revoke_perms", case_revoke_perms},
        {"revoke_kick", case_revoke_kick},
        {"revoke_ban", case_revoke_ban},
        {"ban_by_invite", case_ban_by_invite},
        {"revoke_all_by_user", case_revoke_all_by_user},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_invites <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}