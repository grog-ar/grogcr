#pragma once
// Эффективные права: чистая функция по спеке §8.2 + обвязка над БД.
#include "db.h"
#include "perms.h"
#include <vector>

namespace grogar {

struct AclOverride {
    Id roleId = 0;
    std::uint64_t allow = 0;
    std::uint64_t deny = 0;
};

struct NodeAcl {
    Id nodeId = 0;
    std::vector<AclOverride> overrides; // включая запись @everyone, если есть
};

// ЧИСТАЯ функция (без БД). path — узлы от корня к целевому включительно.
// globalOr — OR global_perms всех ролей пользователя, включая @everyone.
// owner обходит все ACL → kAllPerms. Алгоритм §8.2 дословно:
// сначала @everyone узла, затем allow остальных, deny побеждает allow;
// глубокий узел перекрывает родителя.
std::uint64_t effectivePerms(bool isOwner, std::uint64_t globalOr,
                             const std::vector<NodeAcl>& path);

// Обвязка над БД (читает accounts/roles/account_roles/nodes/node_acl):
Result<bool> isOwner(Db& db, Id accountId);
Result<std::uint64_t> globalPermsOf(Db& db, Id accountId); // owner → kAllPerms
Result<std::uint64_t> effectivePermsFor(Db& db, Id accountId, Id nodeId);

// nodeId == 0 → глобальная проверка (globalPermsOf), иначе effectivePermsFor.
// Отказ → Error{Forbidden, perm=имя права}.
Status requirePerm(Db& db, Id accountId, Id nodeId, std::uint64_t permBit);

} // namespace grogar