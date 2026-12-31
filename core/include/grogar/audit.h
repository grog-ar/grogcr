#pragma once
// Аудит (спека §16): все мутации прав/ролей/банов/удалений/инвайтов.
// appendAudit вызывается ВНУТРИ транзакции мутирующего сервиса.
#include "db.h"
#include <vector>

namespace grogar {

struct AuditEntry {
    Id id = 0;
    TimeMs at = 0;
    Id actorId = 0;
    std::string action;     // "account.ban", "role.edit", "invite.revoke", …
    std::string targetKind; // "account", "role", "invite", "message", "node", …
    std::optional<Id> targetId;
    std::string payloadJson;
};

Status appendAudit(Db& db, Id actorId, std::string_view action,
                   std::string_view targetKind, std::optional<Id> targetId,
                   std::string_view payloadJson, TimeMs at = nowMs());

// VIEW_AUDIT (глобально). beforeId=0 — с новейших; limit кламп [1..200].
Result<std::vector<AuditEntry>> listAudit(Db& db, Id actorId, Id beforeId, int limit);

} // namespace grogar