#include "grogar/invites.h"
#include "grogar/acl.h"
#include "grogar/audit.h"
#include "crypto.h"
#include "util.h"
#include <map>
#include <set>

namespace grogar {
namespace {

TimeMs callNow(const std::function<TimeMs()>& f) { return f ? f() : nowMs(); }

std::string trim(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && (s[b]==' '||s[b]=='\t'||s[b]=='\n'||s[b]=='\r')) ++b;
    while (e > b && (s[e-1]==' '||s[e-1]=='\t'||s[e-1]=='\n'||s[e-1]=='\r')) --e;
    return std::string(s.substr(b, e - b));
}

// Валидация ДОСЛОВНО как в auth.cpp (общий рефакторинг — волна 2, см. AGENT_CORE).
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
            return makeError(ErrorCode::InvalidArgument, "логин: допустимы a-z 0-9 . _ -");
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

struct InviteRow {
    Id id = 0;
    Id createdBy = 0;
    std::string label;
    TimeMs expiresAt = 0;
    std::optional<int> maxUses;
    int uses = 0;
    TimeMs revokedAt = 0;
};

InviteRow readInvite(Stmt& s) {
    InviteRow r;
    r.id = s.colInt(0);
    r.createdBy = s.colInt(1);
    r.label = s.colText(2);
    r.expiresAt = s.colIsNull(3) ? 0 : s.colInt(3);
    auto mu = s.colOptInt(4);
    if (mu) r.maxUses = static_cast<int>(*mu);
    r.uses = static_cast<int>(s.colInt(5));
    r.revokedAt = s.colIsNull(6) ? 0 : s.colInt(6);
    return r;
}

const char* kInviteCols = "id,created_by,label,expires_at,max_uses,uses,revoked_at";

Result<InviteRow> loadInvite(Db& db, const char* where, std::string_view textKey, Id idKey) {
    auto st = db.prepare(std::string("SELECT ") + kInviteCols + " FROM invites WHERE " + where);
    if (!st.ok()) return std::move(st).error();
    if (textKey.empty()) st.value().bindInt(1, idKey);
    else st.value().bindText(1, textKey);
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "инвайт не найден");
    return readInvite(st.value());
}

Result<std::vector<Id>> inviteRoleIds(Db& db, Id inviteId) {
    auto st = db.prepare("SELECT role_id FROM invite_roles WHERE invite_id=? ORDER BY role_id");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, inviteId);
    std::vector<Id> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.push_back(st.value().colInt(0));
    }
    return out;
}

// Проверка живости инвайта: не отозван, не истёк, uses < max_uses.
Status inviteUsable(const InviteRow& r, TimeMs now) {
    if (r.revokedAt != 0)
        return makeError(ErrorCode::Conflict, "инвайт отозван");
    if (r.expiresAt != 0 && now >= r.expiresAt)
        return makeError(ErrorCode::Conflict, "инвайт истёк");
    if (r.maxUses && r.uses >= *r.maxUses)
        return makeError(ErrorCode::Conflict, "лимит использований инвайта исчерпан");
    return okStatus();
}

// Попарные конфликты exclusive_group в наборе ролей (+ существование ролей).
Status rolesCompatible(Db& db, const std::vector<Id>& roleIds) {
    std::map<std::string, Id> groups;
    for (Id rid : roleIds) {
        auto st = db.prepare("SELECT exclusive_group FROM roles WHERE id=?");
        if (!st.ok()) return std::move(st).error();
        auto row = st.value().bindInt(1, rid).step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) return makeError(ErrorCode::NotFound, "роль не найдена");
        std::string g = st.value().colText(0);
        if (g.empty()) continue;
        auto it = groups.find(g);
        if (it != groups.end())
            return makeError(ErrorCode::Conflict,
                             "две роли одной взаимоисключающей группы");
        groups.emplace(std::move(g), rid);
    }
    return okStatus();
}

// Кик: отзыв сессий всех, кто вошёл по инвайту.
Status kickEntrants(Db& db, Id inviteId, TimeMs at) {
    auto st = db.prepare(
        "UPDATE sessions SET revoked_at=?1 WHERE revoked_at IS NULL AND account_id IN"
        " (SELECT account_id FROM invite_uses WHERE invite_id=?2)");
    if (!st.ok()) return std::move(st).error();
    return st.value().bindInt(1, at).bindInt(2, inviteId).run();
}

// Бан всех вошедших по инвайту. Owner/уже забаненные/сам актор пропускаются.
Result<int> banEntrants(Db& db, Id actorId, Id inviteId, std::string_view reason, TimeMs at) {
    auto st = db.prepare(
        "SELECT a.id,a.is_owner,a.state FROM accounts a"
        " WHERE a.id IN (SELECT account_id FROM invite_uses WHERE invite_id=?)");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, inviteId);
    std::vector<Id> targets;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        Id id = st.value().colInt(0);
        bool owner = st.value().colInt(1) != 0;
        std::string state = st.value().colText(2);
        if (owner || id == actorId || state == "banned") continue;
        targets.push_back(id);
    }
    int n = 0;
    for (Id id : targets) {
        auto up = db.prepare(
            "UPDATE accounts SET state='banned',banned_at=?,ban_reason=? WHERE id=?");
        if (!up.ok()) return std::move(up).error();
        auto r = up.value().bindInt(1, at).bindText(2, reason).bindInt(3, id).run();
        if (!r.ok()) return std::move(r).error();
        auto rv = db.prepare(
            "UPDATE sessions SET revoked_at=? WHERE account_id=? AND revoked_at IS NULL");
        if (!rv.ok()) return std::move(rv).error();
        r = rv.value().bindInt(1, at).bindInt(2, id).run();
        if (!r.ok()) return std::move(r).error();
        r = appendAudit(db, actorId, "account.ban", "account", id,
                        "{\"reason\":" + detail::jsonStr(reason) +
                        ",\"viaInvite\":" + std::to_string(inviteId) + "}", at);
        if (!r.ok()) return std::move(r).error();
        ++n;
    }
    return n;
}

} // namespace

InvitesService::InvitesService(Db& db, std::function<TimeMs()> now)
    : db_(db), now_(std::move(now)) {}

Result<CreatedInvite> InvitesService::create(Id actorId, const InviteParams& p) {
    auto perm = requirePerm(db_, actorId, 0, CREATE_INVITES);
    if (!perm.ok()) return std::move(perm).error();
    if (p.maxUses && *p.maxUses < 1)
        return makeError(ErrorCode::InvalidArgument, "max_uses должен быть ≥ 1");
    // Дедуп ролей + проверка существования/групп.
    std::vector<Id> roleIds;
    {
        std::set<Id> seen;
        for (Id rid : p.roleIds)
            if (seen.insert(rid).second) roleIds.push_back(rid);
    }
    auto compat = rolesCompatible(db_, roleIds);
    if (!compat.ok()) return std::move(compat).error();
    auto code = detail::randomHex(16); // 128 бит (§7)
    if (!code.ok()) return std::move(code).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    auto st = db_.prepare(
        "INSERT INTO invites(code_hash,created_by,label,expires_at,max_uses)"
        " VALUES (?,?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    s.bindText(1, detail::sha256Hex(code.value())).bindInt(2, actorId).bindText(3, p.label);
    if (p.expiresAt != 0) s.bindInt(4, p.expiresAt); else s.bindNull(4);
    if (p.maxUses) s.bindInt(5, *p.maxUses); else s.bindNull(5);
    auto r = s.run();
    if (!r.ok()) return std::move(r).error();
    CreatedInvite out;
    out.id = db_.lastInsertRowid();
    out.code = code.value();
    for (Id rid : roleIds) {
        auto ir = db_.prepare("INSERT INTO invite_roles(invite_id,role_id) VALUES (?,?)");
        if (!ir.ok()) return std::move(ir).error();
        r = ir.value().bindInt(1, out.id).bindInt(2, rid).run();
        if (!r.ok()) return std::move(r).error();
    }
    r = appendAudit(db_, actorId, "invite.create", "invite", out.id,
                    "{\"label\":" + detail::jsonStr(p.label) + "}", at);
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return out;
}

Result<Id> InvitesService::redeem(std::string_view code, std::string_view login,
                                  std::string_view password, std::string_view nickname,
                                  std::string_view ip) {
    auto ln = normalizeLogin(login);
    if (!ln.ok()) return std::move(ln).error();
    auto vp = validPassword(password);
    if (!vp.ok()) return std::move(vp).error();
    auto vn = validNickname(nickname);
    if (!vn.ok()) return std::move(vn).error();
    TimeMs at = callNow(now_);
    auto inv = loadInvite(db_, "code_hash=?", detail::sha256Hex(code), 0);
    if (!inv.ok()) return std::move(inv).error();
    auto usable = inviteUsable(inv.value(), at);
    if (!usable.ok()) return std::move(usable).error();
    auto roleIds = inviteRoleIds(db_, inv.value().id);
    if (!roleIds.ok()) return std::move(roleIds).error();
    // Группы могли измениться после создания инвайта — перепроверяем.
    auto compat = rolesCompatible(db_, roleIds.value());
    if (!compat.ok()) return std::move(compat).error();
    // Argon2id ДО транзакции: не держим write-lock на время хеширования.
    auto hash = detail::hashPassword(password);
    if (!hash.ok()) return std::move(hash).error();
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    // Повторная проверка под транзакцией (uses/revoked могли измениться).
    auto inv2 = loadInvite(db_, "id=?", "", inv.value().id);
    if (!inv2.ok()) return std::move(inv2).error();
    usable = inviteUsable(inv2.value(), at);
    if (!usable.ok()) return std::move(usable).error();
    auto dup = db_.prepare("SELECT 1 FROM accounts WHERE login=?");
    if (!dup.ok()) return std::move(dup).error();
    auto drow = dup.value().bindText(1, ln.value()).step();
    if (!drow.ok()) return std::move(drow).error();
    if (drow.value()) return makeError(ErrorCode::Conflict, "логин занят");
    auto ins = db_.prepare(
        "INSERT INTO accounts(login,pw_hash,nickname,state,created_at)"
        " VALUES (?,?,?,'active',?)");
    if (!ins.ok()) return std::move(ins).error();
    auto r = ins.value().bindText(1, ln.value()).bindText(2, hash.value())
                 .bindText(3, nickname).bindInt(4, at).run();
    if (!r.ok()) return std::move(r).error();
    Id accountId = db_.lastInsertRowid();
    for (Id rid : roleIds.value()) {
        auto ar = db_.prepare(
            "INSERT OR IGNORE INTO account_roles(account_id,role_id,assigned_by,at)"
            " VALUES (?,?,?,?)");
        if (!ar.ok()) return std::move(ar).error();
        r = ar.value().bindInt(1, accountId).bindInt(2, rid)
               .bindInt(3, inv2.value().createdBy).bindInt(4, at).run();
        if (!r.ok()) return std::move(r).error();
    }
    auto iu = db_.prepare("INSERT INTO invite_uses(invite_id,account_id,at,ip) VALUES (?,?,?,?)");
    if (!iu.ok()) return std::move(iu).error();
    r = iu.value().bindInt(1, inv2.value().id).bindInt(2, accountId)
           .bindInt(3, at).bindText(4, ip).run();
    if (!r.ok()) return std::move(r).error();
    auto up = db_.prepare("UPDATE invites SET uses=uses+1 WHERE id=?");
    if (!up.ok()) return std::move(up).error();
    r = up.value().bindInt(1, inv2.value().id).run();
    if (!r.ok()) return std::move(r).error();
    r = appendAudit(db_, accountId, "invite.redeem", "invite", inv2.value().id, "{}", at);
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return accountId;
}

Status InvitesService::revoke(Id actorId, Id inviteId, bool alsoEntered, bool banEntered,
                              std::string_view banReason) {
    auto inv = loadInvite(db_, "id=?", "", inviteId);
    if (!inv.ok()) return std::move(inv).error();
    // REVOKE_ANY_INVITE либо свой инвайт + REVOKE_USER_INVITES (решение AGENT_CORE).
    bool any = requirePerm(db_, actorId, 0, REVOKE_ANY_INVITE).ok();
    if (!any) {
        bool own = inv.value().createdBy == actorId &&
                   requirePerm(db_, actorId, 0, REVOKE_USER_INVITES).ok();
        if (!own)
            return forbidden("REVOKE_ANY_INVITE", "нет права отзывать этот инвайт");
    }
    if (inv.value().revokedAt != 0)
        return makeError(ErrorCode::Conflict, "инвайт уже отозван");
    std::string why = trim(banReason);
    if (banEntered && why.empty())
        return makeError(ErrorCode::InvalidArgument, "причина бана обязательна (§16)");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("UPDATE invites SET revoked_at=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, at).bindInt(2, inviteId).run();
    if (!r.ok()) return r;
    if (alsoEntered || banEntered) {
        r = kickEntrants(db_, inviteId, at); // invite_uses НЕ удаляется (§7)
        if (!r.ok()) return r;
    }
    if (banEntered) {
        auto n = banEntrants(db_, actorId, inviteId, why, at);
        if (!n.ok()) return std::move(n).error();
    }
    r = appendAudit(db_, actorId, "invite.revoke", "invite", inviteId,
                    std::string("{\"alsoEntered\":") + (alsoEntered ? "true" : "false") +
                    ",\"banEntered\":" + (banEntered ? "true" : "false") + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Result<int> InvitesService::revokeAllByUser(Id actorId, Id targetUserId, bool alsoEntered,
                                            bool banEntered, std::string_view banReason) {
    auto perm = requirePerm(db_, actorId, 0, REVOKE_USER_INVITES);
    if (!perm.ok()) return std::move(perm).error();
    auto acc = db_.prepare("SELECT 1 FROM accounts WHERE id=?");
    if (!acc.ok()) return std::move(acc).error();
    auto arow = acc.value().bindInt(1, targetUserId).step();
    if (!arow.ok()) return std::move(arow).error();
    if (!arow.value()) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    std::string why = trim(banReason);
    if (banEntered && why.empty())
        return makeError(ErrorCode::InvalidArgument, "причина бана обязательна (§16)");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    std::vector<Id> ids;
    {
        auto st = db_.prepare(
            "SELECT id FROM invites WHERE created_by=? AND revoked_at IS NULL");
        if (!st.ok()) return std::move(st).error();
        st.value().bindInt(1, targetUserId);
        for (;;) {
            auto row = st.value().step();
            if (!row.ok()) return std::move(row).error();
            if (!row.value()) break;
            ids.push_back(st.value().colInt(0));
        }
    }
    for (Id id : ids) {
        auto st = db_.prepare("UPDATE invites SET revoked_at=? WHERE id=?");
        if (!st.ok()) return std::move(st).error();
        auto r = st.value().bindInt(1, at).bindInt(2, id).run();
        if (!r.ok()) return std::move(r).error();
        if (alsoEntered || banEntered) {
            r = kickEntrants(db_, id, at);
            if (!r.ok()) return std::move(r).error();
        }
        if (banEntered) {
            auto n = banEntrants(db_, actorId, id, why, at);
            if (!n.ok()) return std::move(n).error();
        }
        r = appendAudit(db_, actorId, "invite.revoke", "invite", id,
                        "{\"byUser\":" + std::to_string(targetUserId) + "}", at);
        if (!r.ok()) return std::move(r).error();
    }
    auto r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return static_cast<int>(ids.size());
}

Status InvitesService::banByInvite(Id actorId, Id inviteId, std::string_view reason) {
    auto perm = requirePerm(db_, actorId, 0, BAN_BY_INVITE);
    if (!perm.ok()) return perm;
    std::string why = trim(reason);
    if (why.empty())
        return makeError(ErrorCode::InvalidArgument, "причина бана обязательна (§16)");
    auto inv = loadInvite(db_, "id=?", "", inviteId);
    if (!inv.ok()) return std::move(inv).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto n = banEntrants(db_, actorId, inviteId, why, at);
    if (!n.ok()) return std::move(n).error();
    // Инвайт НЕ отзывается (§7): отзыв — отдельное ручное действие.
    auto r = appendAudit(db_, actorId, "invite.ban_by_invite", "invite", inviteId,
                         "{\"banned\":" + std::to_string(n.value()) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Result<std::vector<InviteInfo>> InvitesService::list(Id actorId, bool onlyMine) {
    if (!onlyMine) {
        auto perm = requirePerm(db_, actorId, 0, REVOKE_ANY_INVITE);
        if (!perm.ok()) return std::move(perm).error();
    }
    auto st = db_.prepare(std::string("SELECT ") + kInviteCols + " FROM invites" +
                          (onlyMine ? " WHERE created_by=?" : "") + " ORDER BY id");
    if (!st.ok()) return std::move(st).error();
    if (onlyMine) st.value().bindInt(1, actorId);
    std::vector<InviteInfo> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        InviteRow r = readInvite(st.value());
        InviteInfo i;
        i.id = r.id; i.createdBy = r.createdBy; i.label = r.label;
        i.expiresAt = r.expiresAt; i.maxUses = r.maxUses; i.uses = r.uses;
        i.revokedAt = r.revokedAt;
        auto rids = inviteRoleIds(db_, r.id);
        if (!rids.ok()) return std::move(rids).error();
        i.roleIds = rids.value();
        out.push_back(std::move(i));
    }
    return out;
}

} // namespace grogar