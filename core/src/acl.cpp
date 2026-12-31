#include "grogar/acl.h"
#include <algorithm>
#include <unordered_set>

namespace grogar {

namespace { constexpr int kMaxGuardDepth = 65; }

// Чистая функция спеки §8.2. path — от корня к целевому узлу.
// overrides на каждом узле — записи РОЛЕЙ ПОЛЬЗОВАТЕЛЯ (+ @everyone);
// фильтрацию по членству делает обвязка effectivePermsFor.
std::uint64_t effectivePerms(bool isOwner, std::uint64_t globalOr,
                             const std::vector<NodeAcl>& path) {
    if (isOwner) return kAllPerms; // owner обходит все ACL (§8.2)
    std::uint64_t eff = globalOr;
    for (const NodeAcl& node : path) {
        std::uint64_t evAllow = 0, evDeny = 0, allow = 0, deny = 0;
        for (const AclOverride& o : node.overrides) {
            if (o.roleId == kEveryoneRoleId) { evAllow |= o.allow; evDeny |= o.deny; }
            else { allow |= o.allow; deny |= o.deny; }
        }
        eff = (eff | evAllow) & ~evDeny;   // шаг 1: сначала @everyone
        eff = (eff | allow) & ~deny;       // шаг 2: deny побеждает allow
    }
    return eff;
}

Result<bool> isOwner(Db& db, Id accountId) {
    auto st = db.prepare("SELECT is_owner FROM accounts WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, accountId).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    return st.value().colInt(0) != 0;
}

Result<std::uint64_t> globalPermsOf(Db& db, Id accountId) {
    auto own = isOwner(db, accountId);
    if (!own.ok()) return std::move(own).error();
    if (own.value()) return kAllPerms;
    // OR global_perms @everyone + всех ролей аккаунта (§8.1: объединения).
    auto st = db.prepare(
        "SELECT global_perms FROM roles WHERE id=?1 "
        "OR id IN (SELECT role_id FROM account_roles WHERE account_id=?2)");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, kEveryoneRoleId).bindInt(2, accountId);
    std::uint64_t acc = 0;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        acc |= static_cast<std::uint64_t>(st.value().colInt(0));
    }
    return acc;
}

Result<std::uint64_t> effectivePermsFor(Db& db, Id accountId, Id nodeId) {
    auto own = isOwner(db, accountId);
    if (!own.ok()) return std::move(own).error();
    auto glob = globalPermsOf(db, accountId);
    if (!glob.ok()) return std::move(glob).error();

    // Путь корень→узел; заодно проверка существования и защита от циклов.
    std::vector<Id> path;
    Id cur = nodeId;
    while (true) {
        auto st = db.prepare("SELECT parent_id FROM nodes WHERE id=?");
        if (!st.ok()) return std::move(st).error();
        auto row = st.value().bindInt(1, cur).step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) return makeError(ErrorCode::NotFound, "узел не найден");
        path.push_back(cur);
        auto parent = st.value().colOptInt(0);
        if (!parent) break;
        cur = *parent;
        if (path.size() > static_cast<std::size_t>(kMaxGuardDepth))
            return makeError(ErrorCode::Internal, "цикл или слишком глубокое дерево узлов");
    }
    std::reverse(path.begin(), path.end());
    if (own.value()) return kAllPerms;

    // Роли пользователя + @everyone — только их записи ACL применяются.
    std::unordered_set<Id> roles{kEveryoneRoleId};
    {
        auto st = db.prepare("SELECT role_id FROM account_roles WHERE account_id=?");
        if (!st.ok()) return std::move(st).error();
        st.value().bindInt(1, accountId);
        for (;;) {
            auto row = st.value().step();
            if (!row.ok()) return std::move(row).error();
            if (!row.value()) break;
            roles.insert(st.value().colInt(0));
        }
    }
    std::vector<NodeAcl> acls;
    acls.reserve(path.size());
    for (Id id : path) {
        NodeAcl na;
        na.nodeId = id;
        auto st = db.prepare("SELECT role_id,allow_bits,deny_bits FROM node_acl WHERE node_id=?");
        if (!st.ok()) return std::move(st).error();
        st.value().bindInt(1, id);
        for (;;) {
            auto row = st.value().step();
            if (!row.ok()) return std::move(row).error();
            if (!row.value()) break;
            Id roleId = st.value().colInt(0);
            if (roles.count(roleId) == 0) continue;
            AclOverride o;
            o.roleId = roleId;
            o.allow = static_cast<std::uint64_t>(st.value().colInt(1));
            o.deny = static_cast<std::uint64_t>(st.value().colInt(2));
            na.overrides.push_back(o);
        }
        acls.push_back(std::move(na));
    }
    return effectivePerms(false, glob.value(), acls);
}

Status requirePerm(Db& db, Id accountId, Id nodeId, std::uint64_t permBit) {
    auto eff = nodeId == 0 ? globalPermsOf(db, accountId)
                           : effectivePermsFor(db, accountId, nodeId);
    if (!eff.ok()) return std::move(eff).error();
    if ((eff.value() & permBit) == permBit) return okStatus();
    const char* name = permName(permBit);
    return forbidden(name, std::string("нет права ") + (name[0] ? name : "?"));
}

} // namespace grogar