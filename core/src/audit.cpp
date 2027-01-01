#include "grogar/audit.h"
#include "grogar/acl.h"
#include "grogar/events.h"
#include "util.h"

namespace grogar {
namespace {

// Payload события = actor/target + поля аудита (все payload ядра — плоские объекты).
std::string eventPayload(Id actorId, std::string_view targetKind,
                         std::optional<Id> targetId, std::string_view payloadJson) {
    std::string out = "{\"actorId\":" + std::to_string(actorId) +
                      ",\"targetKind\":" + detail::jsonStr(targetKind) +
                      ",\"targetId\":" +
                      (targetId ? std::to_string(*targetId) : std::string("null"));
    std::string inner = detail::trim(payloadJson);
    if (inner.size() >= 2 && inner.front() == '{' && inner.back() == '}') {
        std::string fields = detail::trim(std::string_view(inner).substr(1, inner.size() - 2));
        if (!fields.empty()) out += "," + fields;
    } else if (!inner.empty()) {
        out += ",\"data\":" + inner;
    }
    out += "}";
    return out;
}

} // namespace

// Единая точка записи мутации: audit_log + event_log в одной транзакции (§17).
// kind события = action. actorId == 0 → NULL (системное действие).
Status appendAudit(Db& db, Id actorId, std::string_view action,
                   std::string_view targetKind, std::optional<Id> targetId,
                   std::string_view payloadJson, TimeMs at) {
    auto st = db.prepare(
        "INSERT INTO audit_log(at,actor_id,action,target_kind,target_id,payload_json)"
        " VALUES (?,?,?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    s.bindInt(1, at);
    if (actorId == 0) s.bindNull(2); else s.bindInt(2, actorId);
    s.bindText(3, action).bindText(4, targetKind);
    if (targetId) s.bindInt(5, *targetId); else s.bindNull(5);
    s.bindText(6, payloadJson);
    auto r = s.run();
    if (!r.ok()) return r;
    auto ev = appendEvent(db, action,
                          eventPayload(actorId, targetKind, targetId, payloadJson), at);
    if (!ev.ok()) return std::move(ev).error();
    return okStatus();
}

Result<std::vector<AuditEntry>> listAudit(Db& db, Id actorId, Id beforeId, int limit) {
    auto perm = requirePerm(db, actorId, 0, VIEW_AUDIT);
    if (!perm.ok()) return std::move(perm).error();
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    auto st = db.prepare(
        "SELECT id,at,actor_id,action,target_kind,target_id,payload_json FROM audit_log"
        " WHERE (?1=0 OR id<?1) ORDER BY id DESC LIMIT ?2");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, beforeId).bindInt(2, limit);
    std::vector<AuditEntry> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        AuditEntry e;
        e.id = st.value().colInt(0);
        e.at = st.value().colInt(1);
        e.actorId = st.value().colIsNull(2) ? 0 : st.value().colInt(2);
        e.action = st.value().colText(3);
        e.targetKind = st.value().colText(4);
        e.targetId = st.value().colOptInt(5);
        e.payloadJson = st.value().colText(6);
        out.push_back(std::move(e));
    }
    return out;
}

} // namespace grogar