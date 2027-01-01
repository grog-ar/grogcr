#include "grogar/readstate.h"
#include "grogar/events.h"
#include <vector>

namespace grogar {
namespace {

Status checkIds(Db& db, Id accountId, Id nodeId) {
    auto a = db.prepare("SELECT 1 FROM accounts WHERE id=?");
    if (!a.ok()) return std::move(a).error();
    auto arow = a.value().bindInt(1, accountId).step();
    if (!arow.ok()) return std::move(arow).error();
    if (!arow.value()) return makeError(ErrorCode::NotFound, "аккаунт не найден");
    auto n = db.prepare("SELECT 1 FROM nodes WHERE id=?");
    if (!n.ok()) return std::move(n).error();
    auto nrow = n.value().bindInt(1, nodeId).step();
    if (!nrow.ok()) return std::move(nrow).error();
    if (!nrow.value()) return makeError(ErrorCode::NotFound, "узел не найден");
    return okStatus();
}

Result<std::int64_t> latestChannelSeq(Db& db, Id nodeId) {
    auto st = db.prepare(
        "SELECT COALESCE(MAX(seq),0) FROM messages WHERE node_id=? AND deleted_at IS NULL");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, nodeId).step();
    if (!row.ok()) return std::move(row).error();
    return st.value().colInt(0);
}

// Событие синхронизации между устройствами (§10). Адресат — accountId:
// сервер обязан доставлять его только сессиям этого аккаунта (волна 2).
Status emitState(Db& db, Id accountId, Id nodeId, TimeMs at) {
    auto rs = readState(db, accountId, nodeId);
    if (!rs.ok()) return std::move(rs).error();
    auto ev = appendEvent(db, "read_state.updated",
                          "{\"accountId\":" + std::to_string(accountId) +
                          ",\"nodeId\":" + std::to_string(nodeId) +
                          ",\"lastReadSeq\":" + std::to_string(rs.value().lastReadSeq) +
                          ",\"mentionCount\":" + std::to_string(rs.value().mentionCount) +
                          ",\"muted\":" + (rs.value().muted ? "true" : "false") + "}", at);
    if (!ev.ok()) return std::move(ev).error();
    return okStatus();
}

} // namespace

Status markRead(Db& db, Id accountId, Id nodeId, std::int64_t lastReadSeq) {
    auto chk = checkIds(db, accountId, nodeId);
    if (!chk.ok()) return chk;
    if (lastReadSeq < 0) lastReadSeq = 0;
    auto latest = latestChannelSeq(db, nodeId);
    if (!latest.ok()) return std::move(latest).error();
    TimeMs at = nowMs();
    Tx tx(db);
    if (!tx.active()) return tx.commit();
    // Монотонно; при дочитывании до конца канала счётчик упоминаний обнуляется.
    auto st = db.prepare(
        "INSERT INTO read_state(account_id,node_id,last_read_seq,mention_count,muted)"
        " VALUES (?,?,?,0,0)"
        " ON CONFLICT(account_id,node_id) DO UPDATE SET"
        " last_read_seq=max(read_state.last_read_seq,excluded.last_read_seq),"
        " mention_count=CASE WHEN excluded.last_read_seq>=?4 THEN 0"
        " ELSE read_state.mention_count END");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, accountId).bindInt(2, nodeId)
                .bindInt(3, lastReadSeq).bindInt(4, latest.value()).run();
    if (!r.ok()) return r;
    r = emitState(db, accountId, nodeId, at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status markAllRead(Db& db, Id accountId, Id nodeId) {
    auto chk = checkIds(db, accountId, nodeId);
    if (!chk.ok()) return chk;
    std::vector<Id> channels;
    {
        auto st = db.prepare("SELECT type FROM nodes WHERE id=?");
        if (!st.ok()) return std::move(st).error();
        auto row = st.value().bindInt(1, nodeId).step();
        if (!row.ok()) return std::move(row).error();
        if (st.value().colText(0) != "category") {
            channels.push_back(nodeId);
        } else {
            std::vector<Id> stack{nodeId};
            int guard = 0;
            while (!stack.empty()) {
                Id cur = stack.back();
                stack.pop_back();
                if (++guard > 100000)
                    return makeError(ErrorCode::Internal, "слишком большое дерево узлов");
                auto ch = db.prepare("SELECT id,type FROM nodes WHERE parent_id=?");
                if (!ch.ok()) return std::move(ch).error();
                ch.value().bindInt(1, cur);
                for (;;) {
                    auto crow = ch.value().step();
                    if (!crow.ok()) return std::move(crow).error();
                    if (!crow.value()) break;
                    Id id = ch.value().colInt(0);
                    std::string t = ch.value().colText(1);
                    if (t == "category") stack.push_back(id);
                    else channels.push_back(id);
                }
            }
        }
    }
    Tx tx(db);
    if (!tx.active()) return tx.commit();
    for (Id cid : channels) {
        auto latest = latestChannelSeq(db, cid);
        if (!latest.ok()) return std::move(latest).error();
        auto r = markRead(db, accountId, cid, latest.value());
        if (!r.ok()) return r;
    }
    return tx.commit();
}

Status setMuted(Db& db, Id accountId, Id nodeId, bool muted) {
    auto chk = checkIds(db, accountId, nodeId);
    if (!chk.ok()) return chk;
    TimeMs at = nowMs();
    Tx tx(db);
    if (!tx.active()) return tx.commit();
    auto st = db.prepare(
        "INSERT INTO read_state(account_id,node_id,last_read_seq,mention_count,muted)"
        " VALUES (?,?,0,0,?)"
        " ON CONFLICT(account_id,node_id) DO UPDATE SET muted=excluded.muted");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, accountId).bindInt(2, nodeId)
                .bindInt(3, muted ? 1 : 0).run();
    if (!r.ok()) return r;
    r = emitState(db, accountId, nodeId, at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status addMentions(Db& db, Id accountId, Id nodeId, int delta) {
    auto chk = checkIds(db, accountId, nodeId);
    if (!chk.ok()) return chk;
    TimeMs at = nowMs();
    Tx tx(db);
    if (!tx.active()) return tx.commit();
    auto st = db.prepare(
        "INSERT INTO read_state(account_id,node_id,last_read_seq,mention_count,muted)"
        " VALUES (?,?,0,max(0,?3),0)"
        " ON CONFLICT(account_id,node_id) DO UPDATE SET"
        " mention_count=max(0,read_state.mention_count+?3)");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, accountId).bindInt(2, nodeId).bindInt(3, delta).run();
    if (!r.ok()) return r;
    r = emitState(db, accountId, nodeId, at);
    if (!r.ok()) return r;
    return tx.commit();
}

Result<ReadState> readState(Db& db, Id accountId, Id nodeId) {
    auto st = db.prepare(
        "SELECT last_read_seq,mention_count,muted FROM read_state"
        " WHERE account_id=? AND node_id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, accountId).bindInt(2, nodeId).step();
    if (!row.ok()) return std::move(row).error();
    ReadState out;
    if (row.value()) {
        out.lastReadSeq = st.value().colInt(0);
        out.mentionCount = static_cast<int>(st.value().colInt(1));
        out.muted = st.value().colInt(2) != 0;
    }
    return out;
}

Result<int> unreadCount(Db& db, Id accountId, Id nodeId) {
    auto rs = readState(db, accountId, nodeId);
    if (!rs.ok()) return std::move(rs).error();
    auto st = db.prepare(
        "SELECT COUNT(*) FROM messages WHERE node_id=? AND deleted_at IS NULL AND seq>?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, nodeId).bindInt(2, rs.value().lastReadSeq).step();
    if (!row.ok()) return std::move(row).error();
    return static_cast<int>(st.value().colInt(0));
}

} // namespace grogar