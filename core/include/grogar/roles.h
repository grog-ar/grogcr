#pragma once
// Роли (спека §8): дерево администрирования, анти-эскалация, механики.
#include "db.h"
#include <functional>
#include <vector>

namespace grogar {

enum RoleFlag : std::uint32_t {
    RoleSystem         = 1, // owner/@everyone: неснимаемые, неудаляемые
    RoleSticky         = 2, // нельзя снять САМОМУ (админ может)
    RoleSelfAssignable = 4,
    RoleMentionable    = 8,
};

struct RoleInfo {
    Id id = 0;
    std::optional<Id> parentId;
    int position = 0;
    std::string name;
    std::uint64_t globalPerms = 0;
    std::uint32_t flags = 0;
    std::string exclusiveGroup; // пусто = нет группы
};

struct RolePatch {
    std::optional<std::string> name;
    std::optional<std::uint64_t> globalPerms; // потолок: ⊆ прав актора (§8.3 п.2)
    std::optional<std::uint32_t> flags;
    std::optional<int> position;
    std::optional<std::string> exclusiveGroup;
};

class RolesService {
public:
    explicit RolesService(Db& db, std::function<TimeMs()> now = {});

    // MANAGE_ROLES; родитель — своя роль или её потомок (новое место — внутри
    // поддерева актора, §8.3 п.1/3); perms ⊆ прав актора. Owner обходит.
    Result<Id> create(Id actorId, std::optional<Id> parentId, std::string_view name,
                      std::uint64_t perms, std::uint32_t flags = 0,
                      std::string_view exclusiveGroup = "");

    // Цель — СТРОГИЙ потомок одной из ролей актора (себя/предков нельзя).
    // Системные роли неизменяемы; исключение: owner может править global_perms
    // @everyone (решение зафиксировано в AGENT_CORE.md).
    Status edit(Id actorId, Id roleId, const RolePatch& p);

    // Не системная; строгий потомок; дети перевешиваются на родителя удаляемой;
    // снимается у всех, убирается из инвайтов и node_acl. Аудит.
    Status remove(Id actorId, Id roleId);

    // Обе позиции внутри поддерева актора; без циклов; в корень — только owner.
    Status move(Id actorId, Id roleId, std::optional<Id> newParentId);

    // ASSIGN_ROLES + строгий потомок; exclusive_group → CONFLICT;
    // системные роли вручную не выдаются (owner — только consumeOwnerToken).
    Status assign(Id actorId, Id roleId, Id accountId);
    // Себе: sticky/system → FORBIDDEN; чужому: ASSIGN_ROLES + поддерево.
    // Роль owner не снимается никем.
    Status unassign(Id actorId, Id roleId, Id accountId);

    // Self-service: без ASSIGN_ROLES; роль должна быть selfassignable.
    Status selfAssign(Id accountId, Id roleId);
    Status selfUnassign(Id accountId, Id roleId); // sticky/system → FORBIDDEN

    Result<std::vector<RoleInfo>> list();
    Result<RoleInfo> role(Id roleId);
    Result<std::vector<RoleInfo>> accountRoles(Id accountId); // без неявной @everyone

    // Строгий потомок одной из ролей актора; owner → всегда true.
    Result<bool> inManagedSubtree(Id actorId, Id roleId);

private:
    Db& db_;
    std::function<TimeMs()> now_;
};

} // namespace grogar