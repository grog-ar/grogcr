#include "grogar/roles.h"
#include "grogar/acl.h"
#include "grogar/audit.h"
#include "util.h"
#include <unordered_set>

namespace grogar {
namespace {

constexpr int kMaxRoleWalk = 10000; // предохранитель от циклов в дереве ролей

TimeMs callNow(const std::function<TimeMs()>& f) { return f ? f() : nowMs(); }

std::string trim(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && (s[b]==' '||s[b]=='\t'||s[b]=='\n'||s[b]=='\r')) ++b;
    while (e > b && (s[e-1]==' '||s[e-1]=='\t'||s[e-1]=='\n'||s[e-1]=='\r')) --e;
    return std::string(s.substr(b, e - b));
}

const char* kRoleCols = "id,parent_id,position,name,global_perms,flags,exclusive_group";

RoleInfo readRole(Stmt& s) {
    RoleInfo r;
    r.id = s.colInt(0);
    r.parentId = s.colOptInt(1);
    r.position = static_cast<int>(s.colInt(2));
    r.name = s.colText(3);
    r.globalPerms = static_cast<std::uint64_t>(s.colInt(4));
    r.flags = static_cast<std::uint32_t>(s.colInt(5));
    r.exclusiveGroup = s.colText(6);
    return r;
}

Result<RoleInfo> loadRole(Db& db, Id id) {
    auto st = db.prepare(std::string("SELECT ") + kRoleCols + " FROM roles WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, id).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "роль не найдена");
    return readRole(st.value());
}

Result<std::unordered_set<Id>> actorRoleIds(Db& db, Id actorId) {
    auto st = db.prepare("SELECT role_id FROM account_roles WHERE account_id=?");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, actorId);
    std::unordered_set<Id> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.insert(st.value().colInt(0));
    }
    return out;
}

// Цепочка предков, начиная с самой роли (включительно). Предохранитель от циклов.
Result<std::vector<Id>> ancestorChain(Db& db, Id roleId) {
    std::vector<Id> chain;
    Id cur = roleId;
    for (;;) {
        chain.push_back(cur);
        if (chain.size() > static_cast<std::size_t>(kMaxRoleWalk))
            return makeError(ErrorCode::Internal, "цикл в дереве ролей");
        auto st = db.prepare("SELECT parent_id FROM roles WHERE id=?");
        if (!st.ok()) return std::move(st).error();
        auto row = st.value().bindInt(1, cur).step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) return makeError(ErrorCode::NotFound, "роль не найдена");
        auto p = st.value().colOptInt(0);
        if (!p) break;
        cur = *p;
    }
    return chain;
}

Result<int> nextPosition(Db& db, std::optional<Id> parentId) {
    auto st = db.prepare(
        "SELECT COALESCE(MAX(position),-1)+1 FROM roles WHERE parent_id IS ?1");
    if (!st.ok()) return std::move(st).error();
    if (parentId) st.value().bindInt(1, *parentId); else st.value().bindNull(1);
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    return static_cast<int>(st.value().colInt(0));
}

Status validFlags(std::uint32_t f) {
    if (f & RoleSystem)
        return makeError(ErrorCode::InvalidArgument, "флаг system задаётся только bootstrap");
    if (f & ~(RoleSticky | RoleSelfAssignable | RoleMentionable))
        return makeError(ErrorCode::InvalidArgument, "неизвестные флаги роли");
    return okStatus();
}

Status validName(std::string_view name) {
    if (trim(name).empty())
        return makeError(ErrorCode::InvalidArgument, "имя роли пусто");
    return okStatus();
}

// Конфликт exclusive_group: держит ли аккаунт ДРУГУЮ роль той же группы.
Result<bool> groupConflict(Db& db, Id accountId, Id roleId, const std::string& group) {
    if (group.empty()) return false;
    auto st = db.prepare(
        "SELECT 1 FROM account_roles ar JOIN roles r ON r.id=ar.role_id"
        " WHERE ar.account_id=?1 AND r.id!=?2 AND r.exclusive_group=?3");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, accountId).bindInt(2, roleId).bindText(3, group).step();
    if (!row.ok()) return std::move(row).error();
    return row.value();
}

} // namespace

RolesService::RolesService(Db& db, std::function<TimeMs()> now)
    : db_(db), now_(std::move(now)) {}

Result<bool> RolesService::inManagedSubtree(Id actorId, Id roleId) {
    auto own = isOwner(db_, actorId);
    if (!own.ok()) return std::move(own).error();
    if (own.value()) return true;
    auto roles = actorRoleIds(db_, actorId);
    if (!roles.ok()) return std::move(roles).error();
    auto chain = ancestorChain(db_, roleId);
    if (!chain.ok()) return std::move(chain).error();
    // СТРОГИЙ потомок: сама роль актора не считается (§8.3 п.1).
    for (std::size_t i = 1; i < chain.value().size(); ++i)
        if (roles.value().count(chain.value()[i])) return true;
    return false;
}

// Право на место в дереве: сама роль актора или её строгий потомок.
static Result<bool> placeAllowed(Db& db, RolesService& svc, Id actorId, Id placeId) {
    auto st = db.prepare("SELECT 1 FROM account_roles WHERE account_id=? AND role_id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, actorId).bindInt(2, placeId).step();
    if (!row.ok()) return std::move(row).error();
    if (row.value()) return true;
    return svc.inManagedSubtree(actorId, placeId);
}

Result<Id> RolesService::create(Id actorId, std::optional<Id> parentId,
                                std::string_view name, std::uint64_t perms,
                                std::uint32_t flags, std::string_view exclusiveGroup) {
    auto perm = requirePerm(db_, actorId, 0, MANAGE_ROLES);
    if (!perm.ok()) return std::move(perm).error();
    auto vn = validName(name);
    if (!vn.ok()) return std::move(vn).error();
    auto vf = validFlags(flags);
    if (!vf.ok()) return std::move(vf).error();
    auto actorPerms = globalPermsOf(db_, actorId);
    if (!actorPerms.ok()) return std::move(actorPerms).error();
    // §8.3 п.2: потолок прав — только биты, которые есть у актора.
    if (perms & ~actorPerms.value())
        return forbidden("MANAGE_ROLES", "потолок прав: нельзя выдать больше, чем есть у себя");
    auto own = isOwner(db_, actorId);
    if (!own.ok()) return std::move(own).error();
    if (parentId) {
        auto parent = loadRole(db_, *parentId);
        if (!parent.ok()) return std::move(parent).error();
        if (!own.value()) {
            auto okPlace = placeAllowed(db_, *this, actorId, *parentId);
            if (!okPlace.ok()) return std::move(okPlace).error();
            if (!okPlace.value())
                return forbidden("MANAGE_ROLES", "родитель вне поддерева актора");
        }
    } else if (!own.value()) {
        return forbidden("MANAGE_ROLES", "создание роли в корне — только владельцем");
    }
    auto pos = nextPosition(db_, parentId);
    if (!pos.ok()) return std::move(pos).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    auto st = db_.prepare(
        "INSERT INTO roles(parent_id,position,name,global_perms,flags,exclusive_group)"
        " VALUES (?,?,?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    if (parentId) s.bindInt(1, *parentId); else s.bindNull(1);
    s.bindInt(2, pos.value()).bindText(3, name)
     .bindInt(4, static_cast<std::int64_t>(perms)).bindInt(5, flags);
    if (exclusiveGroup.empty()) s.bindNull(6); else s.bindText(6, exclusiveGroup);
    auto r = s.run();
    if (!r.ok()) return std::move(r).error();
    Id id = db_.lastInsertRowid();
    r = appendAudit(db_, actorId, "role.create", "role", id,
                    "{\"name\":" + detail::jsonStr(name) +
                    ",\"perms\":" + std::to_string(perms) + "}", at);
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return id;
}

Status RolesService::edit(Id actorId, Id roleId, const RolePatch& p) {
    auto perm = requirePerm(db_, actorId, 0, MANAGE_ROLES);
    if (!perm.ok()) return perm;
    auto target = loadRole(db_, roleId);
    if (!target.ok()) return std::move(target).error();
    auto own = isOwner(db_, actorId);
    if (!own.ok()) return std::move(own).error();
    if (target.value().flags & RoleSystem) {
        // Системные роли неизменяемы; исключение (AGENT_CORE): owner правит
        // global_perms @everyone — и ТОЛЬКО это поле.
        bool onlyPerms = p.globalPerms && !p.name && !p.flags && !p.position &&
                         !p.exclusiveGroup;
        if (!(own.value() && roleId == kEveryoneRoleId && onlyPerms))
            return forbidden("MANAGE_ROLES", "системная роль неизменяема");
    } else {
        auto sub = inManagedSubtree(actorId, roleId);
        if (!sub.ok()) return std::move(sub).error();
        if (!sub.value())
            return forbidden("MANAGE_ROLES", "роль вне поддерева актора (себя/предков нельзя)");
    }
    RoleInfo merged = target.value();
    if (p.globalPerms) {
        auto actorPerms = globalPermsOf(db_, actorId);
        if (!actorPerms.ok()) return std::move(actorPerms).error();
        if (*p.globalPerms & ~actorPerms.value())
            return forbidden("MANAGE_ROLES", "потолок прав: нельзя выдать больше, чем есть у себя");
        merged.globalPerms = *p.globalPerms;
    }
    if (p.flags) {
        auto vf = validFlags(*p.flags);
        if (!vf.ok()) return vf;
        merged.flags = *p.flags;
    }
    if (p.name) {
        auto vn = validName(*p.name);
        if (!vn.ok()) return vn;
        merged.name = *p.name;
    }
    if (p.position) merged.position = *p.position;
    if (p.exclusiveGroup) {
        // Смена группы не должна создавать конфликт у текущих держателей.
        auto st = db_.prepare("SELECT account_id FROM account_roles WHERE role_id=?");
        if (!st.ok()) return std::move(st).error();
        st.value().bindInt(1, roleId);
        for (;;) {
            auto row = st.value().step();
            if (!row.ok()) return std::move(row).error();
            if (!row.value()) break;
            auto c = groupConflict(db_, st.value().colInt(0), roleId, *p.exclusiveGroup);
            if (!c.ok()) return std::move(c).error();
            if (c.value())
                return makeError(ErrorCode::Conflict,
                                 "смена группы конфликтует у текущих держателей роли");
        }
        merged.exclusiveGroup = *p.exclusiveGroup;
    }
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "UPDATE roles SET name=?,global_perms=?,flags=?,position=?,exclusive_group=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    s.bindText(1, merged.name).bindInt(2, static_cast<std::int64_t>(merged.globalPerms))
     .bindInt(3, merged.flags).bindInt(4, merged.position);
    if (merged.exclusiveGroup.empty()) s.bindNull(5); else s.bindText(5, merged.exclusiveGroup);
    auto r = s.bindInt(6, roleId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "role.edit", "role", roleId,
                    "{\"perms\":" + std::to_string(merged.globalPerms) +
                    ",\"flags\":" + std::to_string(merged.flags) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status RolesService::remove(Id actorId, Id roleId) {
    auto perm = requirePerm(db_, actorId, 0, MANAGE_ROLES);
    if (!perm.ok()) return perm;
    auto target = loadRole(db_, roleId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().flags & RoleSystem)
        return forbidden("MANAGE_ROLES", "системную роль удалить нельзя");
    auto sub = inManagedSubtree(actorId, roleId);
    if (!sub.ok()) return std::move(sub).error();
    if (!sub.value())
        return forbidden("MANAGE_ROLES", "роль вне поддерева актора");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    // Дети перевешиваются на родителя удаляемой; account_roles/invite_roles/
    // node_acl вычищаются каскадом FK.
    auto rp = db_.prepare("UPDATE roles SET parent_id=?1 WHERE parent_id=?2");
    if (!rp.ok()) return std::move(rp).error();
    if (target.value().parentId) rp.value().bindInt(1, *target.value().parentId);
    else rp.value().bindNull(1);
    auto r = rp.value().bindInt(2, roleId).run();
    if (!r.ok()) return r;
    auto del = db_.prepare("DELETE FROM roles WHERE id=?");
    if (!del.ok()) return std::move(del).error();
    r = del.value().bindInt(1, roleId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "role.delete", "role", roleId, "{}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status RolesService::move(Id actorId, Id roleId, std::optional<Id> newParentId) {
    auto perm = requirePerm(db_, actorId, 0, MANAGE_ROLES);
    if (!perm.ok()) return perm;
    auto target = loadRole(db_, roleId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().flags & RoleSystem)
        return forbidden("MANAGE_ROLES", "системные роли не перемещаются");
    auto sub = inManagedSubtree(actorId, roleId);
    if (!sub.ok()) return std::move(sub).error();
    if (!sub.value())
        return forbidden("MANAGE_ROLES", "роль вне поддерева актора");
    auto own = isOwner(db_, actorId);
    if (!own.ok()) return std::move(own).error();
    if (newParentId) {
        auto np = loadRole(db_, *newParentId);
        if (!np.ok()) return std::move(np).error();
        if (!own.value()) {
            auto okPlace = placeAllowed(db_, *this, actorId, *newParentId);
            if (!okPlace.ok()) return std::move(okPlace).error();
            if (!okPlace.value())
                return forbidden("MANAGE_ROLES", "новое место вне поддерева актора");
        }
        // Без циклов: новое место — не сама роль и не её потомок.
        auto chain = ancestorChain(db_, *newParentId);
        if (!chain.ok()) return std::move(chain).error();
        for (Id a : chain.value())
            if (a == roleId)
                return makeError(ErrorCode::Conflict, "перемещение создаёт цикл");
    } else if (!own.value()) {
        return forbidden("MANAGE_ROLES", "перемещение в корень — только владельцем");
    }
    auto pos = nextPosition(db_, newParentId);
    if (!pos.ok()) return std::move(pos).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("UPDATE roles SET parent_id=?1,position=?2 WHERE id=?3");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    if (newParentId) s.bindInt(1, *newParentId); else s.bindNull(1);
    auto r = s.bindInt(2, pos.value()).bindInt(3, roleId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "role.move", "role", roleId, "{}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status RolesService::assign(Id actorId, Id roleId, Id accountId) {
    auto perm = requirePerm(db_, actorId, 0, ASSIGN_ROLES);
    if (!perm.ok()) return perm;
    auto target = loadRole(db_, roleId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().flags & RoleSystem)
        return forbidden("ASSIGN_ROLES", "системные роли вручную не выдаются");
    auto sub = inManagedSubtree(actorId, roleId);
    if (!sub.ok()) return std::move(sub).error();
    if (!sub.value())
        return forbidden("ASSIGN_ROLES", "роль вне поддерева актора");
    auto acc = db_.prepare("SELECT 1 FROM accounts WHERE id=?");
    if (!acc.ok()) return std::move(acc).error();
    auto arow = acc.value().bindInt(1, accountId).step();
    if (!arow.ok()) return std::move(arow).error();
    if (!arow.value()) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    auto c = groupConflict(db_, accountId, roleId, target.value().exclusiveGroup);
    if (!c.ok()) return std::move(c).error();
    if (c.value())
        return makeError(ErrorCode::Conflict, "взаимоисключающая группа: роль уже занята");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "INSERT OR IGNORE INTO account_roles(account_id,role_id,assigned_by,at)"
        " VALUES (?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, accountId).bindInt(2, roleId)
                .bindInt(3, actorId).bindInt(4, at).run();
    if (!r.ok()) return r;
    if (db_.changes() > 0) {
        r = appendAudit(db_, actorId, "role.assign", "account", accountId,
                        "{\"roleId\":" + std::to_string(roleId) + "}", at);
        if (!r.ok()) return r;
    }
    return tx.commit();
}

Status RolesService::unassign(Id actorId, Id roleId, Id accountId) {
    auto target = loadRole(db_, roleId);
    if (!target.ok()) return std::move(target).error();
    if (roleId == kOwnerRoleId)
        return forbidden("ASSIGN_ROLES", "роль owner не снимается");
    if (target.value().flags & RoleSystem)
        return forbidden("ASSIGN_ROLES", "системная роль не снимается");
    if (actorId == accountId) {
        if (target.value().flags & RoleSticky)
            return forbidden("ASSIGN_ROLES", "sticky-роль нельзя снять самому");
    } else {
        auto perm = requirePerm(db_, actorId, 0, ASSIGN_ROLES);
        if (!perm.ok()) return perm;
        auto sub = inManagedSubtree(actorId, roleId);
        if (!sub.ok()) return std::move(sub).error();
        if (!sub.value())
            return forbidden("ASSIGN_ROLES", "роль вне поддерева актора");
    }
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("DELETE FROM account_roles WHERE account_id=? AND role_id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, accountId).bindInt(2, roleId).run();
    if (!r.ok()) return r;
    if (db_.changes() == 0)
        return makeError(ErrorCode::NotFound, "роль не назначена аккаунту");
    r = appendAudit(db_, actorId, "role.unassign", "account", accountId,
                    "{\"roleId\":" + std::to_string(roleId) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status RolesService::selfAssign(Id accountId, Id roleId) {
    auto target = loadRole(db_, roleId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().flags & RoleSystem)
        return forbidden("ASSIGN_ROLES", "системная роль не выдаётся самому себе");
    if (!(target.value().flags & RoleSelfAssignable))
        return forbidden("ASSIGN_ROLES", "роль не self-assignable");
    auto c = groupConflict(db_, accountId, roleId, target.value().exclusiveGroup);
    if (!c.ok()) return std::move(c).error();
    if (c.value())
        return makeError(ErrorCode::Conflict, "взаимоисключающая группа: роль уже занята");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "INSERT OR IGNORE INTO account_roles(account_id,role_id,assigned_by,at)"
        " VALUES (?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, accountId).bindInt(2, roleId)
                .bindInt(3, accountId).bindInt(4, at).run();
    if (!r.ok()) return r;
    if (db_.changes() > 0) {
        r = appendAudit(db_, accountId, "role.self_assign", "account", accountId,
                        "{\"roleId\":" + std::to_string(roleId) + "}", at);
        if (!r.ok()) return r;
    }
    return tx.commit();
}

Status RolesService::selfUnassign(Id accountId, Id roleId) {
    auto target = loadRole(db_, roleId);
    if (!target.ok()) return std::move(target).error();
    if (target.value().flags & (RoleSystem | RoleSticky))
        return forbidden("ASSIGN_ROLES", "системную/sticky-роль нельзя снять самому");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("DELETE FROM account_roles WHERE account_id=? AND role_id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, accountId).bindInt(2, roleId).run();
    if (!r.ok()) return r;
    if (db_.changes() == 0)
        return makeError(ErrorCode::NotFound, "роль не назначена аккаунту");
    r = appendAudit(db_, accountId, "role.self_unassign", "account", accountId,
                    "{\"roleId\":" + std::to_string(roleId) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Result<std::vector<RoleInfo>> RolesService::list() {
    auto st = db_.prepare(std::string("SELECT ") + kRoleCols +
                          " FROM roles ORDER BY position,id");
    if (!st.ok()) return std::move(st).error();
    std::vector<RoleInfo> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.push_back(readRole(st.value()));
    }
    return out;
}

Result<RoleInfo> RolesService::role(Id roleId) { return loadRole(db_, roleId); }

Result<std::vector<RoleInfo>> RolesService::accountRoles(Id accountId) {
    auto st = db_.prepare(
        "SELECT r.id,r.parent_id,r.position,r.name,r.global_perms,r.flags,r.exclusive_group"
        " FROM roles r JOIN account_roles ar ON ar.role_id=r.id"
        " WHERE ar.account_id=? ORDER BY r.position,r.id");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, accountId);
    std::vector<RoleInfo> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.push_back(readRole(st.value()));
    }
    return out;
}

} // namespace grogar