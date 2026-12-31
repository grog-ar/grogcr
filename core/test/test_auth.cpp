// Тесты аутентификации/сессий/owner-токена/банов (коммит 2).
// В контейнере — реальный Argon2id (m=64 MiB, t=3): прогон занимает секунды.
#include "grogar/auth.h"
#include "grogar/acl.h"
#include "grogar/audit.h"
#include "grogar/schema.h"
#include "../src/crypto.h"
#include "test_util.h"
#include <map>

using namespace grogar;
using grogar_test::tempDbPath;
using grogar_test::TempDbFiles;

static const char* kPw = "correct-horse-1";
static const char* kPw2 = "new-password-2";

struct Fix {
    TempDbFiles tmp;
    Result<Db> db;
    AuthService auth;
    Fix() : tmp(tempDbPath()), db(Db::open(tmp.path)),
            auth(db.value(), 1, [] { return TimeMs(1000); }) {
        CHECK_OK(db);
        CHECK_OK(initialize(db.value()));
    }
};

static Id mkOwner(Fix& f) {
    auto id = f.auth.createAccount("owner", kPw, "Владелец");
    CHECK_OK(id);
    auto tok = f.auth.generateOwnerToken();
    CHECK_OK(tok);
    CHECK_OK(f.auth.consumeOwnerToken(id.value(), tok.value()));
    return id.value();
}

static void case_sha256_vectors() {
    CHECK(detail::sha256Hex("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(detail::sha256Hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(detail::sha256Hex(std::string(1000000, 'a')) ==
          "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

static void case_create_validate() {
    Fix f;
    CHECK(!f.auth.createAccount("ab", kPw, "N").ok());          // короткий логин
    CHECK(!f.auth.createAccount("bad login!", kPw, "N").ok());  // недопустимые символы
    CHECK(!f.auth.createAccount("логин", kPw, "N").ok());       // не ASCII
    CHECK(!f.auth.createAccount("alice", "short", "N").ok());   // пароль < 10
    CHECK(!f.auth.createAccount("alice", std::string(1025,'x'), "N").ok());
    CHECK(!f.auth.createAccount("alice", kPw, "  ").ok());      // пустой ник
    CHECK(!f.auth.createAccount("alice", kPw, std::string(65,'x')).ok());
    auto a = f.auth.createAccount("Alice", kPw, "Алиса");
    CHECK_OK(a);
    auto dup = f.auth.createAccount("alice", kPw, "Дубль");
    CHECK(!dup.ok());
    CHECK(dup.error().code == ErrorCode::Conflict);
    auto byLogin = f.auth.accountByLogin("ALICE"); // регистронезависимо
    CHECK_OK(byLogin);
    CHECK(byLogin.value().login == "alice");
    // pending: вход запрещён до активации
    auto p = f.auth.createAccount("pending", kPw, "P", AccountState::Pending);
    CHECK_OK(p);
    auto lp = f.auth.login("pending", kPw, "dev");
    CHECK(!lp.ok());
    CHECK(lp.error().code == ErrorCode::Forbidden);
}

static void case_login_flow() {
    Fix f;
    auto id = f.auth.createAccount("alice", kPw, "Алиса");
    CHECK_OK(id);
    auto lr = f.auth.login("alice", kPw, "pc");
    CHECK_OK(lr);
    CHECK(lr.value().token.size() == 64);
    CHECK(lr.value().account.id == id.value());
    auto vs = f.auth.verifySession(lr.value().token);
    CHECK_OK(vs);
    CHECK(vs.value().login == "alice");
    auto ai = f.auth.authenticate(lr.value().token);
    CHECK_OK(ai);
    CHECK(ai.value().accountId == static_cast<std::uint64_t>(id.value()));
    CHECK(ai.value().globalPerms == kDefaultEveryonePerms); // только @everyone
    // в БД — хеш, не plaintext
    auto st = f.db.value().prepare("SELECT token_hash FROM sessions");
    CHECK_OK(st);
    auto row = st.value().step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colText(0) == detail::sha256Hex(lr.value().token));
    CHECK(st.value().colText(0) != lr.value().token);
}

static void case_login_failures() {
    Fix f;
    CHECK_OK(f.auth.createAccount("alice", kPw, "Алиса"));
    auto u = f.auth.login("alice", "wrong-password-9", "pc");
    CHECK(!u.ok());
    CHECK(u.error().code == ErrorCode::Unauthenticated);
    auto n = f.auth.login("nobody", kPw, "pc");
    CHECK(!n.ok());
    CHECK(n.error().code == ErrorCode::Unauthenticated);
    // одинаковое сообщение — без раскрытия существования логина
    CHECK(u.error().message == n.error().message);
    auto bad = f.auth.verifySession("nonexistent-token");
    CHECK(!bad.ok());
    CHECK(bad.error().code == ErrorCode::Unauthenticated);
}

static void case_sessions_logout() {
    Fix f;
    auto id = f.auth.createAccount("alice", kPw, "Алиса"); CHECK_OK(id);
    auto l1 = f.auth.login("alice", kPw, "pc"); CHECK_OK(l1);
    auto l2 = f.auth.login("alice", kPw, "phone"); CHECK_OK(l2);
    auto ss = f.auth.sessions(id.value()); CHECK_OK(ss);
    CHECK(ss.value().size() == 2);
    CHECK_OK(f.auth.logout(l1.value().token));
    CHECK(!f.auth.verifySession(l1.value().token).ok());
    CHECK_OK(f.auth.verifySession(l2.value().token));
    ss = f.auth.sessions(id.value()); CHECK_OK(ss);
    CHECK(ss.value().size() == 1);
    CHECK(ss.value()[0].deviceName == "phone");
    CHECK_OK(f.auth.logoutAll(id.value()));
    CHECK(f.auth.sessions(id.value()).value().empty());
    CHECK(!f.auth.verifySession(l2.value().token).ok());
    auto again = f.auth.logout(l1.value().token);
    CHECK(!again.ok());
    CHECK(again.error().code == ErrorCode::NotFound);
}

static void case_change_password() {
    Fix f;
    auto id = f.auth.createAccount("alice", kPw, "Алиса"); CHECK_OK(id);
    auto l = f.auth.login("alice", kPw, "pc"); CHECK_OK(l);
    auto wrong = f.auth.changePassword(id.value(), "wrong-password-9", kPw2);
    CHECK(!wrong.ok());
    CHECK(wrong.error().code == ErrorCode::Unauthenticated);
    CHECK(!f.auth.changePassword(id.value(), kPw, "short").ok());
    CHECK_OK(f.auth.changePassword(id.value(), kPw, kPw2));
    CHECK(!f.auth.verifySession(l.value().token).ok()); // все сессии отозваны
    CHECK(!f.auth.login("alice", kPw, "pc").ok());
    CHECK_OK(f.auth.login("alice", kPw2, "pc"));
}

static void case_reset_password() {
    Fix f;
    Id owner = mkOwner(f);
    auto target = f.auth.createAccount("bob", kPw, "Боб"); CHECK_OK(target);
    auto tl = f.auth.login("bob", kPw, "pc"); CHECK_OK(tl);
    auto plain = f.auth.createAccount("plain", kPw, "C"); CHECK_OK(plain);
    auto denied = f.auth.resetPassword(plain.value(), target.value(), kPw2);
    CHECK(!denied.ok());
    CHECK(denied.error().code == ErrorCode::Forbidden);
    CHECK(denied.error().perm == "RESET_PASSWORD");
    // роль с RESET_PASSWORD (выдача напрямую в БД — roles-сервис в коммите 3)
    CHECK_OK(f.db.value().exec(
        "INSERT INTO roles(id,parent_id,position,name,global_perms,flags)"
        " VALUES (10,2,0,'moder',262144,0);" // 1<<18
        "INSERT INTO account_roles(account_id,role_id,at) VALUES (3,10,0);"));
    CHECK_OK(f.auth.resetPassword(plain.value(), target.value(), kPw2));
    CHECK(!f.auth.verifySession(tl.value().token).ok());
    CHECK_OK(f.auth.login("bob", kPw2, "pc"));
    // сброс пароля owner посторонним — захват сервера, запрещён
    auto esc = f.auth.resetPassword(plain.value(), owner, kPw2);
    CHECK(!esc.ok());
    CHECK(esc.error().code == ErrorCode::Forbidden);
    CHECK_OK(f.auth.resetPassword(owner, target.value(), kPw)); // owner может
    // аудит записан
    auto al = listAudit(f.db.value(), owner, 0, 100); CHECK_OK(al);
    bool found = false;
    for (const auto& e : al.value())
        if (e.action == "account.reset_password") found = true;
    CHECK(found);
}

static void case_ban_unban() {
    Fix f;
    Id owner = mkOwner(f);
    auto bob = f.auth.createAccount("bob", kPw, "Боб"); CHECK_OK(bob);
    auto bl = f.auth.login("bob", kPw, "pc"); CHECK_OK(bl);
    auto plain = f.auth.createAccount("plain", kPw, "C"); CHECK_OK(plain);
    auto denied = f.auth.ban(plain.value(), bob.value(), "спам");
    CHECK(!denied.ok());
    CHECK(denied.error().perm == "BAN_ACCOUNT");
    CHECK(f.auth.ban(owner, bob.value(), "  ").error().code == ErrorCode::InvalidArgument);
    CHECK_OK(f.auth.ban(owner, bob.value(), "спам"));
    CHECK(!f.auth.verifySession(bl.value().token).ok()); // сессии рвутся
    auto lp = f.auth.login("bob", kPw, "pc");
    CHECK(!lp.ok());
    CHECK(lp.error().code == ErrorCode::Forbidden);
    CHECK(f.auth.ban(owner, bob.value(), "ещё").error().code == ErrorCode::Conflict);
    CHECK(f.auth.ban(owner, owner, "себя").error().code == ErrorCode::Forbidden);
    CHECK_OK(f.auth.unban(owner, bob.value()));
    CHECK_OK(f.auth.login("bob", kPw, "pc"));
    CHECK(f.auth.unban(owner, bob.value()).error().code == ErrorCode::Conflict);
}

static void case_owner_token() {
    Fix f;
    auto a = f.auth.createAccount("alice", kPw, "Алиса"); CHECK_OK(a);
    auto b = f.auth.createAccount("bob", kPw, "Боб"); CHECK_OK(b);
    auto ho = f.auth.hasOwner(); CHECK_OK(ho); CHECK(!ho.value());
    auto t1 = f.auth.generateOwnerToken(); CHECK_OK(t1);
    CHECK(t1.value().size() == 32); // 128 бит
    auto t2 = f.auth.generateOwnerToken(); CHECK_OK(t2); // инвалидирует t1
    auto old = f.auth.consumeOwnerToken(a.value(), t1.value());
    CHECK(!old.ok());
    CHECK(old.error().code == ErrorCode::NotFound);
    CHECK(f.auth.consumeOwnerToken(b.value(), "no-such-key").error().code == ErrorCode::NotFound);
    CHECK_OK(f.auth.consumeOwnerToken(a.value(), t2.value()));
    ho = f.auth.hasOwner(); CHECK_OK(ho); CHECK(ho.value());
    auto acc = f.auth.account(a.value()); CHECK_OK(acc);
    CHECK(acc.value().isOwner);
    auto gp = globalPermsOf(f.db.value(), a.value()); CHECK_OK(gp);
    CHECK(gp.value() == kAllPerms);
    // роль owner выдана
    auto st = f.db.value().prepare(
        "SELECT COUNT(*) FROM account_roles WHERE account_id=? AND role_id=2");
    CHECK_OK(st);
    auto row = st.value().bindInt(1, a.value()).step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colInt(0) == 1);
    // повторное использование и второй владелец — CONFLICT
    CHECK(f.auth.consumeOwnerToken(b.value(), t2.value()).error().code == ErrorCode::Conflict);
    auto t3 = f.auth.generateOwnerToken(); CHECK_OK(t3);
    CHECK(f.auth.consumeOwnerToken(b.value(), t3.value()).error().code == ErrorCode::Conflict);
}

static void case_delete_account() {
    Fix f;
    Id owner = mkOwner(f);
    auto bob = f.auth.createAccount("bob", kPw, "Боб"); CHECK_OK(bob);
    auto eve = f.auth.createAccount("eve", kPw, "Ева"); CHECK_OK(eve);
    CHECK_OK(f.db.value().exec(
        "INSERT INTO nodes(id,parent_id,type,name) VALUES (2,1,'text','общий');"
        "INSERT INTO messages(id,node_id,author_id,seq,created_at,body_md,client_nonce)"
        " VALUES (1,2,2,1,0,'привет','n1');"));
    auto bl = f.auth.login("bob", kPw, "pc"); CHECK_OK(bl);
    // чужой аккаунт без прав — нельзя
    CHECK(f.auth.deleteAccount(eve.value(), bob.value()).error().code == ErrorCode::Forbidden);
    CHECK_OK(f.auth.deleteAccount(bob.value(), bob.value())); // сам себя
    auto acc = f.auth.account(bob.value()); CHECK_OK(acc);
    CHECK(acc.value().nickname == "удалённый пользователь");
    CHECK(!f.auth.verifySession(bl.value().token).ok());
    CHECK(!f.auth.login("bob", kPw, "pc").ok());
    // сообщение сохранено под тем же author_id
    auto st = f.db.value().prepare("SELECT author_id,body_md FROM messages WHERE id=1");
    CHECK_OK(st);
    auto row = st.value().step(); CHECK_OK(row); CHECK(row.value());
    CHECK(st.value().colInt(0) == bob.value());
    CHECK(st.value().colText(1) == "привет");
    // owner удаляет другого; owner удалить нельзя
    CHECK_OK(f.auth.deleteAccount(owner, eve.value()));
    CHECK(f.auth.deleteAccount(owner, owner).error().code == ErrorCode::Forbidden);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"sha256_vectors", case_sha256_vectors},
        {"create_validate", case_create_validate},
        {"login_flow", case_login_flow},
        {"login_failures", case_login_failures},
        {"sessions_logout", case_sessions_logout},
        {"change_password", case_change_password},
        {"reset_password", case_reset_password},
        {"ban_unban", case_ban_unban},
        {"owner_token", case_owner_token},
        {"delete_account", case_delete_account},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_auth <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}