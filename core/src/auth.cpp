#include "grogar/auth.h"
#include "grogar/acl.h"
#include "grogar/audit.h"
#include "grogar/events.h"
#include "crypto.h"
#include "util.h"
#include <condition_variable>
#include <mutex>

namespace grogar {

namespace {

TimeMs callNow(const std::function<TimeMs()>& f) { return f ? f() : nowMs(); }

std::string trim(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && (s[b]==' '||s[b]=='\t'||s[b]=='\n'||s[b]=='\r')) ++b;
    while (e > b && (s[e-1]==' '||s[e-1]=='\t'||s[e-1]=='\n'||s[e-1]=='\r')) --e;
    return std::string(s.substr(b, e - b));
}

// login: [a-z0-9._-]{3,32}; ASCII-верхний регистр нормализуется к нижнему.
Result<std::string> normalizeLogin(std::string_view login) {
    if (login.size() < 3 || login.size() > 32)
        return makeError(ErrorCode::InvalidArgument, "логин: длина 3..32");
    std::string out;
    out.reserve(login.size());
    for (char c : login) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        bool okc = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '.' || c == '_' || c == '-';
        if (!okc)
            return makeError(ErrorCode::InvalidArgument,
                             "логин: допустимы a-z 0-9 . _ -");
        out.push_back(c);
    }
    return out;
}

Status validPassword(std::string_view pw) {
    if (pw.size() < 10)
        return makeError(ErrorCode::InvalidArgument, "пароль: минимум 10 байт");
    if (pw.size() > 1024)
        return makeError(ErrorCode::InvalidArgument, "пароль: максимум 1024 байта");
    return okStatus();
}

Status validNickname(std::string_view nick) {
    if (trim(nick).empty())
        return makeError(ErrorCode::InvalidArgument, "ник пуст");
    if (nick.size() > 64)
        return makeError(ErrorCode::InvalidArgument, "ник: максимум 64 байта");
    return okStatus();
}

const char* stateName(AccountState s) {
    switch (s) {
    case AccountState::Pending: return "pending";
    case AccountState::Active:  return "active";
    case AccountState::Banned:  return "banned";
    }
    return "active";
}

AccountState parseState(const std::string& s) {
    if (s == "pending") return AccountState::Pending;
    if (s == "banned")  return AccountState::Banned;
    return AccountState::Active;
}

// Порядок колонок фиксирован (kAccountCols).
const char* kAccountCols =
    "id,login,nickname,color,avatar_file_id,state,is_owner,created_at,banned_at,ban_reason";

AccountInfo readAccount(Stmt& s) {
    AccountInfo a;
    a.id = s.colInt(0);
    a.login = s.colText(1);
    a.nickname = s.colText(2);
    a.color = static_cast<std::uint32_t>(s.colInt(3));
    a.avatarFileId = s.colOptInt(4);
    a.state = parseState(s.colText(5));
    a.isOwner = s.colInt(6) != 0;
    a.createdAt = s.colInt(7);
    a.bannedAt = s.colIsNull(8) ? 0 : s.colInt(8);
    a.banReason = s.colText(9);
    return a;
}

Result<AccountInfo> loadAccount(Db& db, const char* where, std::string_view key) {
    auto st = db.prepare(std::string("SELECT ") + kAccountCols +
                         " FROM accounts WHERE " + where);
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindText(1, key).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    return readAccount(st.value());
}

Result<AccountInfo> loadAccountById(Db& db, Id id) {
    auto st = db.prepare(std::string("SELECT ") + kAccountCols +
                         " FROM accounts WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, id).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    return readAccount(st.value());
}

Status revokeSessions(Db& db, Id accountId, TimeMs at) {
    auto st = db.prepare(
        "UPDATE sessions SET revoked_at=? WHERE account_id=? AND revoked_at IS NULL");
    if (!st.ok()) return std::move(st).error();
    return st.value().bindInt(1, at).bindInt(2, accountId).run();
}

} // namespace

// Семафор параллельных Argon2id (§5.4): m=64 MiB на вызов, дефолт 1.
struct AuthService::Gate {
    std::mutex m;
    std::condition_variable cv;
    int busy = 0;
    int max = 1;
    void acquire() {
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] { return busy < max; });
        ++busy;
    }
    void release() {
        std::lock_guard<std::mutex> lk(m);
        --busy;
        cv.notify_one();
    }
};

AuthService::AuthService(Db& db, int maxParallelLogins, std::function<TimeMs()> now)
    : db_(db), now_(std::move(now)), gate_(new Gate()) {
    gate_->max = maxParallelLogins < 1 ? 1 : maxParallelLogins;
}

AuthService::~AuthService() = default;

Result<Id> AuthService::createAccount(std::string_view login, std::string_view password,
                                      std::string_view nickname, AccountState state) {
    auto ln = normalizeLogin(login);
    if (!ln.ok()) return std::move(ln).error();
    auto vp = validPassword(password);
    if (!vp.ok()) return std::move(vp).error();
    auto vn = validNickname(nickname);
    if (!vn.ok()) return std::move(vn).error();

    auto dup = db_.prepare("SELECT 1 FROM accounts WHERE login=?");
    if (!dup.ok()) return std::move(dup).error();
    auto row = dup.value().bindText(1, ln.value()).step();
    if (!row.ok()) return std::move(row).error();
    if (row.value()) return makeError(ErrorCode::Conflict, "логин занят");

    gate_->acquire();
    auto hash = detail::hashPassword(password);
    gate_->release();
    if (!hash.ok()) return std::move(hash).error();

    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    auto st = db_.prepare(
        "INSERT INTO accounts(login,pw_hash,nickname,state,created_at) VALUES (?,?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindText(1, ln.value()).bindText(2, hash.value())
                .bindText(3, nickname).bindText(4, stateName(state))
                .bindInt(5, callNow(now_)).run();
    if (!r.ok()) return std::move(r).error();
    Id id = db_.lastInsertRowid();
    r = appendAudit(db_, 0, "account.create", "account", id,
                    "{\"login\":" + detail::jsonStr(ln.value()) + "}", callNow(now_));
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return id;
}

Result<LoginResult> AuthService::login(std::string_view login, std::string_view password,
                                       std::string_view deviceName) {
    auto ln = normalizeLogin(login);
    if (!ln.ok())
        return makeError(ErrorCode::Unauthenticated, "неверный логин или пароль");
    if (deviceName.size() > 128)
        return makeError(ErrorCode::InvalidArgument, "имя устройства: максимум 128 байт");
    auto acc = loadAccount(db_, "login=?", ln.value());
    if (!acc.ok())
        return makeError(ErrorCode::Unauthenticated, "неверный логин или пароль");
    if (acc.value().state == AccountState::Banned)
        return makeError(ErrorCode::Forbidden,
                         "аккаунт забанен: " + acc.value().banReason);
    if (acc.value().state == AccountState::Pending)
        return makeError(ErrorCode::Forbidden, "аккаунт ожидает активации");

    auto st = db_.prepare("SELECT pw_hash FROM accounts WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, acc.value().id).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::Internal, "аккаунт исчез");
    std::string hash = st.value().colText(0);

    gate_->acquire();
    auto ok = detail::verifyPassword(password, hash);
    gate_->release();
    if (!ok.ok()) return std::move(ok).error();
    if (!ok.value())
        return makeError(ErrorCode::Unauthenticated, "неверный логин или пароль");

    auto token = detail::randomHex(32); // 256 бит; в БД — SHA-256 (§6)
    if (!token.ok()) return std::move(token).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    auto ins = db_.prepare(
        "INSERT INTO sessions(account_id,token_hash,device_name,created_at,last_seen)"
        " VALUES (?,?,?,?,?)");
    if (!ins.ok()) return std::move(ins).error();
    auto r = ins.value().bindInt(1, acc.value().id)
                 .bindText(2, detail::sha256Hex(token.value()))
                 .bindText(3, deviceName).bindInt(4, at).bindInt(5, at).run();
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    LoginResult out;
    out.token = token.value();
    out.account = acc.value();
    return out;
}

Result<AccountInfo> AuthService::verifySession(std::string_view token) {
    auto st = db_.prepare(
        "SELECT account_id FROM sessions WHERE token_hash=? AND revoked_at IS NULL");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindText(1, detail::sha256Hex(token)).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value())
        return makeError(ErrorCode::Unauthenticated, "сессия недействительна");
    Id accountId = st.value().colInt(0);
    auto acc = loadAccountById(db_, accountId);
    if (!acc.ok())
        return makeError(ErrorCode::Unauthenticated, "сессия недействительна");
    if (acc.value().state == AccountState::Banned)
        return makeError(ErrorCode::Unauthenticated, "аккаунт забанен");
    auto up = db_.prepare("UPDATE sessions SET last_seen=? WHERE token_hash=?");
    if (!up.ok()) return std::move(up).error();
    auto r = up.value().bindInt(1, callNow(now_))
                .bindText(2, detail::sha256Hex(token)).run();
    if (!r.ok()) return std::move(r).error();
    return acc;
}

Result<AuthInfo> AuthService::authenticate(std::string_view token) {
    auto acc = verifySession(token);
    if (!acc.ok()) return std::move(acc).error();
    auto perms = globalPermsOf(db_, acc.value().id);
    if (!perms.ok()) return std::move(perms).error();
    AuthInfo out;
    out.accountId = static_cast<std::uint64_t>(acc.value().id);
    out.login = acc.value().login;
    out.globalPerms = perms.value();
    return out;
}

Status AuthService::logout(std::string_view token) {
    auto st = db_.prepare(
        "UPDATE sessions SET revoked_at=? WHERE token_hash=? AND revoked_at IS NULL");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, callNow(now_))
                .bindText(2, detail::sha256Hex(token)).run();
    if (!r.ok()) return r;
    if (db_.changes() == 0)
        return makeError(ErrorCode::NotFound, "сессия не найдена или уже отозвана");
    return okStatus();
}

Status AuthService::logoutAll(Id accountId) {
    return revokeSessions(db_, accountId, callNow(now_));
}

Result<std::vector<SessionInfo>> AuthService::sessions(Id accountId) {
    auto st = db_.prepare(
        "SELECT id,device_name,created_at,last_seen FROM sessions"
        " WHERE account_id=? AND revoked_at IS NULL ORDER BY created_at,id");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, accountId);
    std::vector<SessionInfo> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        SessionInfo s;
        s.id = st.value().colInt(0);
        s.deviceName = st.value().colText(1);
        s.createdAt = st.value().colInt(2);
        s.lastSeen = st.value().colInt(3);
        out.push_back(std::move(s));
    }
    return out;
}

Status AuthService::changePassword(Id accountId, std::string_view oldPassword,
                                   std::string_view newPassword) {
    auto acc = loadAccountById(db_, accountId);
    if (!acc.ok()) return std::move(acc).error();
    auto vp = validPassword(newPassword);
    if (!vp.ok()) return vp;
    auto st = db_.prepare("SELECT pw_hash FROM accounts WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, accountId).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    std::string hash = st.value().colText(0);

    gate_->acquire();
    auto ok = detail::verifyPassword(oldPassword, hash);
    gate_->release();
    if (!ok.ok()) return std::move(ok).error();
    if (!ok.value())
        return makeError(ErrorCode::Unauthenticated, "старый пароль неверен");

    gate_->acquire();
    auto nh = detail::hashPassword(newPassword);
    gate_->release();
    if (!nh.ok()) return std::move(nh).error();

    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto up = db_.prepare("UPDATE accounts SET pw_hash=? WHERE id=?");
    if (!up.ok()) return std::move(up).error();
    auto r = up.value().bindText(1, nh.value()).bindInt(2, accountId).run();
    if (!r.ok()) return r;
    r = revokeSessions(db_, accountId, at); // смена пароля рвёт все сессии
    if (!r.ok()) return r;
    return tx.commit();
}

Status AuthService::resetPassword(Id actorId, Id targetId, std::string_view newPassword) {
    auto perm = requirePerm(db_, actorId, 0, RESET_PASSWORD);
    if (!perm.ok()) return perm;
    auto target = loadAccountById(db_, targetId);
    if (!target.ok()) return std::move(target).error();
    // Анти-эскалация: сброс пароля owner — только им самим (иначе захват сервера).
    if (target.value().isOwner && actorId != targetId)
        return forbidden("RESET_PASSWORD", "сброс пароля владельца запрещён");
    auto vp = validPassword(newPassword);
    if (!vp.ok()) return vp;

    gate_->acquire();
    auto nh = detail::hashPassword(newPassword);
    gate_->release();
    if (!nh.ok()) return std::move(nh).error();

    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto up = db_.prepare("UPDATE accounts SET pw_hash=? WHERE id=?");
    if (!up.ok()) return std::move(up).error();
    auto r = up.value().bindText(1, nh.value()).bindInt(2, targetId).run();
    if (!r.ok()) return r;
    r = revokeSessions(db_, targetId, at);
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "account.reset_password", "account", targetId, "{}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status AuthService::setNickname(Id accountId, std::string_view nickname) {
    auto vn = validNickname(nickname);
    if (!vn.ok()) return vn;
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("UPDATE accounts SET nickname=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindText(1, nickname).bindInt(2, accountId).run();
    if (!r.ok()) return r;
    if (db_.changes() == 0) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    auto ev = appendEvent(db_, "account.updated",
                          "{\"accountId\":" + std::to_string(accountId) +
                          ",\"nickname\":" + detail::jsonStr(nickname) + "}", at);
    if (!ev.ok()) return std::move(ev).error();
    return tx.commit();
}

Status AuthService::setColor(Id accountId, std::uint32_t rgb) {
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("UPDATE accounts SET color=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, rgb & 0xFFFFFFu).bindInt(2, accountId).run();
    if (!r.ok()) return r;
    if (db_.changes() == 0) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    auto ev = appendEvent(db_, "account.updated",
                          "{\"accountId\":" + std::to_string(accountId) +
                          ",\"color\":" + std::to_string(rgb & 0xFFFFFFu) + "}", at);
    if (!ev.ok()) return std::move(ev).error();
    return tx.commit();
}

Result<AccountInfo> AuthService::account(Id accountId) {
    return loadAccountById(db_, accountId);
}

Result<AccountInfo> AuthService::accountByLogin(std::string_view login) {
    auto ln = normalizeLogin(login);
    if (!ln.ok()) return std::move(ln).error();
    return loadAccount(db_, "login=?", ln.value());
}

Status AuthService::ban(Id actorId, Id targetId, std::string_view reason) {
    auto perm = requirePerm(db_, actorId, 0, BAN_ACCOUNT);
    if (!perm.ok()) return perm;
    std::string why = trim(reason);
    if (why.empty())
        return makeError(ErrorCode::InvalidArgument, "причина бана обязательна (§16)");
    if (why.size() > 512)
        return makeError(ErrorCode::InvalidArgument, "причина: максимум 512 байт");
    auto target = loadAccountById(db_, targetId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().isOwner)
        return forbidden("BAN_ACCOUNT", "владельца забанить нельзя");
    if (actorId == targetId)
        return forbidden("BAN_ACCOUNT", "бан самого себя запрещён");
    if (target.value().state == AccountState::Banned)
        return makeError(ErrorCode::Conflict, "аккаунт уже забанен");

    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "UPDATE accounts SET state='banned',banned_at=?,ban_reason=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, at).bindText(2, why).bindInt(3, targetId).run();
    if (!r.ok()) return r;
    r = revokeSessions(db_, targetId, at); // сессии рвутся (§16)
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "account.ban", "account", targetId,
                    "{\"reason\":" + detail::jsonStr(why) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status AuthService::unban(Id actorId, Id targetId) {
    auto perm = requirePerm(db_, actorId, 0, BAN_ACCOUNT);
    if (!perm.ok()) return perm;
    auto target = loadAccountById(db_, targetId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().state != AccountState::Banned)
        return makeError(ErrorCode::Conflict, "аккаунт не забанен");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "UPDATE accounts SET state='active',banned_at=NULL,ban_reason=NULL WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, targetId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "account.unban", "account", targetId, "{}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status AuthService::deleteAccount(Id actorId, Id targetId) {
    auto actor = loadAccountById(db_, actorId);
    if (!actor.ok()) return std::move(actor).error();
    if (actorId != targetId && !actor.value().isOwner)
        return forbidden("MANAGE_SERVER", "удаление чужого аккаунта — только владельцем");
    auto target = loadAccountById(db_, targetId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().isOwner)
        return forbidden("MANAGE_SERVER", "владельца удалить нельзя");

    // Анонимизация (§6): сообщения остаются под «удалённым пользователем».
    // login освобождается под уникальный технический; вход невозможен (pw_hash
    // невалиден для verify). Очистка file_refs аватара — файловый сервис, волна 2.
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "UPDATE accounts SET login=?,pw_hash='!',nickname='удалённый пользователь',"
        "color=0,avatar_file_id=NULL WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindText(1, "deleted-" + std::to_string(targetId))
                .bindInt(2, targetId).run();
    if (!r.ok()) return r;
    auto dr = db_.prepare("DELETE FROM account_roles WHERE account_id=?");
    if (!dr.ok()) return std::move(dr).error();
    r = dr.value().bindInt(1, targetId).run();
    if (!r.ok()) return r;
    r = revokeSessions(db_, targetId, at);
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "account.delete", "account", targetId, "{}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Result<std::string> AuthService::generateOwnerToken() {
    auto token = detail::randomHex(16); // 128 бит (§6)
    if (!token.ok()) return std::move(token).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    // Регенерация инвалидирует все НЕиспользованные токены (§6).
    auto del = db_.prepare("DELETE FROM owner_tokens WHERE consumed_at IS NULL");
    if (!del.ok()) return std::move(del).error();
    auto r = del.value().run();
    if (!r.ok()) return std::move(r).error();
    auto ins = db_.prepare("INSERT INTO owner_tokens(token_hash,created_at) VALUES (?,?)");
    if (!ins.ok()) return std::move(ins).error();
    r = ins.value().bindText(1, detail::sha256Hex(token.value())).bindInt(2, at).run();
    if (!r.ok()) return std::move(r).error();
    r = appendAudit(db_, 0, "owner_token.generate", "owner_token", std::nullopt, "{}", at);
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return token;
}

Result<bool> AuthService::hasOwner() {
    auto st = db_.prepare("SELECT 1 FROM accounts WHERE is_owner=1");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    return row.value();
}

Status AuthService::consumeOwnerToken(Id accountId, std::string_view token) {
    auto acc = loadAccountById(db_, accountId);
    if (!acc.ok()) return std::move(acc).error();
    if (acc.value().state == AccountState::Banned)
        return makeError(ErrorCode::Forbidden, "аккаунт забанен");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();

    auto own = db_.prepare("SELECT 1 FROM accounts WHERE is_owner=1");
    if (!own.ok()) return std::move(own).error();
    auto orow = own.value().step();
    if (!orow.ok()) return std::move(orow).error();
    if (orow.value())
        return makeError(ErrorCode::Conflict, "владелец уже назначен");

    auto st = db_.prepare("SELECT consumed_at FROM owner_tokens WHERE token_hash=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindText(1, detail::sha256Hex(token)).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value())
        return makeError(ErrorCode::NotFound, "ключ не найден или инвалидирован");
    if (!st.value().colIsNull(0))
        return makeError(ErrorCode::Conflict, "ключ уже использован");

    auto up = db_.prepare(
        "UPDATE owner_tokens SET consumed_at=?,consumed_by=? WHERE token_hash=?");
    if (!up.ok()) return std::move(up).error();
    auto r = up.value().bindInt(1, at).bindInt(2, accountId)
                .bindText(3, detail::sha256Hex(token)).run();
    if (!r.ok()) return r;
    auto oa = db_.prepare("UPDATE accounts SET is_owner=1 WHERE id=?");
    if (!oa.ok()) return std::move(oa).error();
    r = oa.value().bindInt(1, accountId).run();
    if (!r.ok()) return r;
    auto ar = db_.prepare(
        "INSERT OR IGNORE INTO account_roles(account_id,role_id,assigned_by,at)"
        " VALUES (?,2,NULL,?)");
    if (!ar.ok()) return std::move(ar).error();
    r = ar.value().bindInt(1, accountId).bindInt(2, at).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, accountId, "owner_token.consume", "account", accountId, "{}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

} // namespace grogar