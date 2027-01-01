#include "grogar/messages.h"
#include "grogar/acl.h"
#include "grogar/audit.h"
#include "grogar/events.h"
#include "util.h"
#include <set>

namespace grogar {
namespace {

TimeMs callNow(const std::function<TimeMs()>& f) { return f ? f() : nowMs(); }

// Технический предохранитель: тело должно помещаться в WS-кадр (§5.4).
constexpr std::size_t kMaxBodyBytes = kHistoryMaxBytes;

const char* kMsgCols =
    "id,node_id,author_id,seq,created_at,edited_at,deleted_at,body_md,client_nonce";

MessageInfo readMessage(Stmt& s) {
    MessageInfo m;
    m.id = s.colInt(0);
    m.nodeId = s.colInt(1);
    m.authorId = s.colInt(2);
    m.seq = s.colInt(3);
    m.createdAt = s.colInt(4);
    m.editedAt = s.colIsNull(5) ? 0 : s.colInt(5);
    m.deletedAt = s.colIsNull(6) ? 0 : s.colInt(6);
    m.bodyMd = s.colText(7);
    m.clientNonce = s.colText(8);
    return m;
}

Result<MessageInfo> loadMessage(Db& db, Id id) {
    auto st = db.prepare(std::string("SELECT ") + kMsgCols + " FROM messages WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, id).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "сообщение не найдено");
    return readMessage(st.value());
}

Result<std::vector<Id>> loadParents(Db& db, Id messageId) {
    auto st = db.prepare(
        "SELECT parent_id FROM message_parents WHERE child_id=? ORDER BY parent_id");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, messageId);
    std::vector<Id> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.push_back(st.value().colInt(0));
    }
    return out;
}

Result<MessageInfo> loadFull(Db& db, Id id) {
    auto m = loadMessage(db, id);
    if (!m.ok()) return std::move(m).error();
    auto p = loadParents(db, id);
    if (!p.ok()) return std::move(p).error();
    MessageInfo out = m.value();
    out.parents = p.value();
    return out;
}

Result<std::string> nodeType(Db& db, Id nodeId) {
    auto st = db.prepare("SELECT type FROM nodes WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, nodeId).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "узел не найден");
    return st.value().colText(0);
}

Status validBody(std::string_view body) {
    if (detail::trim(body).empty())
        return makeError(ErrorCode::InvalidArgument, "пустое сообщение");
    if (body.size() > kMaxBodyBytes)
        return makeError(ErrorCode::InvalidArgument, "тело сообщения больше 1 МиБ (§5.4)");
    return okStatus();
}

Status validRef(const ReactionRef& r) {
    bool hasEmoji = r.emojiId.has_value();
    bool hasUnicode = !r.unicode.empty();
    if (hasEmoji == hasUnicode)
        return makeError(ErrorCode::InvalidArgument, "реакция: ровно одно из emojiId | unicode");
    if (hasUnicode && r.unicode.size() > 64)
        return makeError(ErrorCode::InvalidArgument, "unicode-реакция слишком длинная");
    return okStatus();
}

std::string refJson(const ReactionRef& r) {
    if (r.emojiId) return "\"emojiId\":" + std::to_string(*r.emojiId);
    return "\"unicode\":" + detail::jsonStr(r.unicode);
}

std::string parentsJson(const std::vector<Id>& p) {
    std::string out = "[";
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(p[i]);
    }
    out += "]";
    return out;
}

} // namespace

MessagesService::MessagesService(Db& db, std::function<TimeMs()> now)
    : db_(db), now_(std::move(now)) {}

Result<MessageInfo> MessagesService::send(Id authorId, const SendRequest& req) {
    if (req.nonce.empty() || req.nonce.size() > 128)
        return makeError(ErrorCode::InvalidArgument, "nonce обязателен (1..128 байт)");
    auto vb = validBody(req.body);
    if (!vb.ok()) return std::move(vb).error();
    auto type = nodeType(db_, req.nodeId);
    if (!type.ok()) return std::move(type).error();
    if (type.value() == "category")
        return makeError(ErrorCode::InvalidArgument, "в категории нет ленты сообщений");
    if (type.value() == "voice")
        return makeError(ErrorCode::InvalidArgument,
                         "чат голосового канала эфемерный (RAM), вне БД — волна 2");
    auto perm = requirePerm(db_, authorId, req.nodeId, SEND);
    if (!perm.ok()) return std::move(perm).error();

    // Идемпотентность ретраев: тот же (author, nonce) → существующее сообщение,
    // без нового события (§10).
    {
        auto st = db_.prepare(std::string("SELECT ") + kMsgCols +
                              " FROM messages WHERE author_id=? AND client_nonce=?");
        if (!st.ok()) return std::move(st).error();
        auto row = st.value().bindInt(1, authorId).bindText(2, req.nonce).step();
        if (!row.ok()) return std::move(row).error();
        if (row.value()) {
            MessageInfo existing = readMessage(st.value());
            auto p = loadParents(db_, existing.id);
            if (!p.ok()) return std::move(p).error();
            existing.parents = p.value();
            return existing;
        }
    }

    // Родители: только свой канал, без дублей (§10). Tombstone-родитель допустим:
    // узел графа сохраняется.
    std::vector<Id> parents;
    {
        std::set<Id> seen;
        for (Id pid : req.parents) {
            if (!seen.insert(pid).second) continue;
            auto st = db_.prepare("SELECT node_id FROM messages WHERE id=?");
            if (!st.ok()) return std::move(st).error();
            auto row = st.value().bindInt(1, pid).step();
            if (!row.ok()) return std::move(row).error();
            if (!row.value())
                return makeError(ErrorCode::NotFound, "родительское сообщение не найдено");
            if (st.value().colInt(0) != req.nodeId)
                return makeError(ErrorCode::InvalidArgument, "ответ в другой канал запрещён (§10)");
            parents.push_back(pid);
        }
    }

    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    auto ins = db_.prepare(
        "INSERT INTO messages(node_id,author_id,seq,created_at,body_md,client_nonce)"
        " VALUES (?,?,0,?,?,?)");
    if (!ins.ok()) return std::move(ins).error();
    auto r = ins.value().bindInt(1, req.nodeId).bindInt(2, authorId)
                 .bindInt(3, at).bindText(4, req.body).bindText(5, req.nonce).run();
    if (!r.ok()) return std::move(r).error();

    MessageInfo m;
    m.id = db_.lastInsertRowid();
    m.nodeId = req.nodeId;
    m.authorId = authorId;
    m.createdAt = at;
    m.bodyMd = req.body;
    m.clientNonce = req.nonce;
    m.parents = parents;

    for (Id pid : parents) {
        auto mp = db_.prepare("INSERT INTO message_parents(child_id,parent_id) VALUES (?,?)");
        if (!mp.ok()) return std::move(mp).error();
        r = mp.value().bindInt(1, m.id).bindInt(2, pid).run();
        if (!r.ok()) return std::move(r).error();
    }

    // seq сообщения = seq события message.created (§17): порядок строго серверный.
    std::string payload =
        "{\"messageId\":" + std::to_string(m.id) +
        ",\"nodeId\":" + std::to_string(m.nodeId) +
        ",\"authorId\":" + std::to_string(m.authorId) +
        ",\"body\":" + detail::jsonStr(m.bodyMd) +
        ",\"parents\":" + parentsJson(parents) +
        ",\"createdAt\":" + std::to_string(at) +
        ",\"nonce\":" + detail::jsonStr(m.clientNonce) + "}";
    auto seq = appendEvent(db_, "message.created", payload, at);
    if (!seq.ok()) return std::move(seq).error();
    m.seq = seq.value();
    auto up = db_.prepare("UPDATE messages SET seq=? WHERE id=?");
    if (!up.ok()) return std::move(up).error();
    r = up.value().bindInt(1, m.seq).bindInt(2, m.id).run();
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return m;
}

Result<MessageInfo> MessagesService::edit(Id actorId, Id messageId, std::string_view newBody) {
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    if (m.value().deletedAt != 0)
        return makeError(ErrorCode::Conflict, "сообщение удалено");
    if (m.value().authorId != actorId)
        return forbidden("", "редактировать можно только своё сообщение");
    auto vb = validBody(newBody);
    if (!vb.ok()) return std::move(vb).error();
    auto perm = requirePerm(db_, actorId, m.value().nodeId, SEND);
    if (!perm.ok()) return std::move(perm).error();

    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return std::move(tx.commit()).error();
    auto st = db_.prepare("UPDATE messages SET body_md=?, edited_at=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindText(1, newBody).bindInt(2, at).bindInt(3, messageId).run();
    if (!r.ok()) return std::move(r).error();
    auto ev = appendEvent(db_, "message.edited",
                          "{\"messageId\":" + std::to_string(messageId) +
                          ",\"nodeId\":" + std::to_string(m.value().nodeId) +
                          ",\"body\":" + detail::jsonStr(newBody) +
                          ",\"editedAt\":" + std::to_string(at) + "}", at);
    if (!ev.ok()) return std::move(ev).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return loadFull(db_, messageId);
}

Status MessagesService::remove(Id actorId, Id messageId) {
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    if (m.value().deletedAt != 0)
        return makeError(ErrorCode::Conflict, "сообщение уже удалено");
    if (m.value().authorId != actorId) {
        auto perm = requirePerm(db_, actorId, m.value().nodeId, DELETE_ANY_MESSAGE);
        if (!perm.ok()) return perm;
    }
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    // Tombstone (§10): тело затирается, узел графа (message_parents) остаётся.
    auto st = db_.prepare("UPDATE messages SET body_md='', deleted_at=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, at).bindInt(2, messageId).run();
    if (!r.ok()) return r;
    auto dr = db_.prepare("DELETE FROM reactions WHERE message_id=?");
    if (!dr.ok()) return std::move(dr).error();
    r = dr.value().bindInt(1, messageId).run();
    if (!r.ok()) return r;
    auto dp = db_.prepare("DELETE FROM pins WHERE message_id=?");
    if (!dp.ok()) return std::move(dp).error();
    r = dp.value().bindInt(1, messageId).run();
    if (!r.ok()) return r;
    // Вложения: file_refs-- (строки ссылок attachment|thumb), затем сами вложения.
    // Осиротевшие files обрабатывает файловый сервис волны 2 (pending_delete).
    {
        auto sel = db_.prepare("SELECT id FROM attachments WHERE message_id=?");
        if (!sel.ok()) return std::move(sel).error();
        sel.value().bindInt(1, messageId);
        std::vector<Id> atts;
        for (;;) {
            auto row = sel.value().step();
            if (!row.ok()) return std::move(row).error();
            if (!row.value()) break;
            atts.push_back(sel.value().colInt(0));
        }
        for (Id aid : atts) {
            auto fr = db_.prepare(
                "DELETE FROM file_refs WHERE ref_id=? AND ref_kind IN ('attachment','thumb')");
            if (!fr.ok()) return std::move(fr).error();
            r = fr.value().bindInt(1, aid).run();
            if (!r.ok()) return r;
        }
    }
    auto da = db_.prepare("DELETE FROM attachments WHERE message_id=?");
    if (!da.ok()) return std::move(da).error();
    r = da.value().bindInt(1, messageId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "message.deleted", "message", messageId,
                    "{\"nodeId\":" + std::to_string(m.value().nodeId) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Result<MessageInfo> MessagesService::get(Id accountId, Id messageId) {
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    auto perm = requirePerm(db_, accountId, m.value().nodeId, VIEW);
    if (!perm.ok()) return std::move(perm).error();
    return loadFull(db_, messageId);
}

Result<HistoryPage> MessagesService::history(Id accountId, Id nodeId,
                                             std::int64_t beforeSeq, int limit) {
    auto type = nodeType(db_, nodeId);
    if (!type.ok()) return std::move(type).error();
    auto v = requirePerm(db_, accountId, nodeId, VIEW);
    if (!v.ok()) return std::move(v).error();
    auto h = requirePerm(db_, accountId, nodeId, READ_HISTORY);
    if (!h.ok()) return std::move(h).error();
    if (limit < 1) limit = 1;
    if (limit > kHistoryMaxLimit) limit = kHistoryMaxLimit;
    if (beforeSeq < 0) beforeSeq = 0;

    auto st = db_.prepare(std::string("SELECT ") + kMsgCols + " FROM messages"
                          " WHERE node_id=?1 AND (?2=0 OR seq<?2) ORDER BY seq DESC LIMIT ?3");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, nodeId).bindInt(2, beforeSeq).bindInt(3, limit + 1);
    auto pst = db_.prepare(
        "SELECT parent_id FROM message_parents WHERE child_id=? ORDER BY parent_id");
    if (!pst.ok()) return std::move(pst).error();

    HistoryPage page;
    std::size_t bytes = 0;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        if (page.messages.size() >= static_cast<std::size_t>(limit)) {
            page.hasMore = true;
            break;
        }
        MessageInfo m = readMessage(st.value());
        auto rr = pst.value().reset();
        if (!rr.ok()) return std::move(rr).error();
        pst.value().bindInt(1, m.id);
        for (;;) {
            auto pr = pst.value().step();
            if (!pr.ok()) return std::move(pr).error();
            if (!pr.value()) break;
            m.parents.push_back(pst.value().colInt(0));
        }
        std::size_t cost = m.bodyMd.size() + m.clientNonce.size() + 96 + m.parents.size() * 8;
        // Страница всегда содержит ≥1 сообщение: иначе клиент зациклится на пагинации.
        if (!page.messages.empty() && bytes + cost > kHistoryMaxBytes) {
            page.hasMore = true;
            break;
        }
        bytes += cost;
        page.messages.push_back(std::move(m));
    }
    return page;
}

Result<std::vector<Id>> MessagesService::children(Id accountId, Id messageId) {
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    auto perm = requirePerm(db_, accountId, m.value().nodeId, VIEW);
    if (!perm.ok()) return std::move(perm).error();
    auto st = db_.prepare(
        "SELECT child_id FROM message_parents WHERE parent_id=? ORDER BY child_id");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, messageId);
    std::vector<Id> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.push_back(st.value().colInt(0));
    }
    return out;
}

Status MessagesService::addReaction(Id actorId, Id messageId, const ReactionRef& r) {
    auto vr = validRef(r);
    if (!vr.ok()) return vr;
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    if (m.value().deletedAt != 0)
        return makeError(ErrorCode::Conflict, "сообщение удалено");
    auto perm = requirePerm(db_, actorId, m.value().nodeId, ADD_REACTIONS);
    if (!perm.ok()) return perm;
    if (r.emojiId) {
        auto e = db_.prepare("SELECT 1 FROM emoji WHERE id=?");
        if (!e.ok()) return std::move(e).error();
        auto row = e.value().bindInt(1, *r.emojiId).step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) return makeError(ErrorCode::NotFound, "эмодзи не найден");
    }
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "INSERT OR IGNORE INTO reactions(message_id,account_id,emoji_id,unicode) VALUES (?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    s.bindInt(1, messageId).bindInt(2, actorId);
    if (r.emojiId) { s.bindInt(3, *r.emojiId); s.bindNull(4); }
    else { s.bindNull(3); s.bindText(4, r.unicode); }
    auto res = s.run();
    if (!res.ok()) return res;
    if (db_.changes() > 0) {
        auto ev = appendEvent(db_, "reaction.added",
                              "{\"messageId\":" + std::to_string(messageId) +
                              ",\"nodeId\":" + std::to_string(m.value().nodeId) +
                              ",\"accountId\":" + std::to_string(actorId) +
                              "," + refJson(r) + "}", at);
        if (!ev.ok()) return std::move(ev).error();
    }
    return tx.commit();
}

Status MessagesService::removeReaction(Id actorId, Id messageId, const ReactionRef& r) {
    auto vr = validRef(r);
    if (!vr.ok()) return vr;
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "DELETE FROM reactions WHERE message_id=? AND account_id=? AND"
        " ((?3 IS NOT NULL AND emoji_id=?3) OR (?4 IS NOT NULL AND unicode=?4))");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    s.bindInt(1, messageId).bindInt(2, actorId);
    if (r.emojiId) { s.bindInt(3, *r.emojiId); s.bindNull(4); }
    else { s.bindNull(3); s.bindText(4, r.unicode); }
    auto res = s.run();
    if (!res.ok()) return res;
    if (db_.changes() == 0)
        return makeError(ErrorCode::NotFound, "реакция не найдена");
    auto ev = appendEvent(db_, "reaction.removed",
                          "{\"messageId\":" + std::to_string(messageId) +
                          ",\"nodeId\":" + std::to_string(m.value().nodeId) +
                          ",\"accountId\":" + std::to_string(actorId) +
                          "," + refJson(r) + "}", at);
    if (!ev.ok()) return std::move(ev).error();
    return tx.commit();
}

Result<std::vector<ReactionInfo>> MessagesService::reactions(Id accountId, Id messageId) {
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    auto perm = requirePerm(db_, accountId, m.value().nodeId, VIEW);
    if (!perm.ok()) return std::move(perm).error();
    auto st = db_.prepare(
        "SELECT account_id,emoji_id,unicode FROM reactions WHERE message_id=?"
        " ORDER BY account_id,emoji_id,unicode");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, messageId);
    std::vector<ReactionInfo> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        ReactionInfo i;
        i.accountId = st.value().colInt(0);
        auto e = st.value().colOptInt(1);
        if (e) i.reaction.emojiId = *e;
        else i.reaction.unicode = st.value().colText(2);
        out.push_back(std::move(i));
    }
    return out;
}

Status MessagesService::pin(Id actorId, Id messageId) {
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    if (m.value().deletedAt != 0)
        return makeError(ErrorCode::Conflict, "сообщение удалено");
    auto perm = requirePerm(db_, actorId, m.value().nodeId, PIN);
    if (!perm.ok()) return perm;
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "INSERT OR IGNORE INTO pins(node_id,message_id,pinned_by,at) VALUES (?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, m.value().nodeId).bindInt(2, messageId)
                .bindInt(3, actorId).bindInt(4, at).run();
    if (!r.ok()) return r;
    if (db_.changes() > 0) {
        auto ev = appendEvent(db_, "message.pinned",
                              "{\"messageId\":" + std::to_string(messageId) +
                              ",\"nodeId\":" + std::to_string(m.value().nodeId) +
                              ",\"actorId\":" + std::to_string(actorId) + "}", at);
        if (!ev.ok()) return std::move(ev).error();
    }
    return tx.commit();
}

Status MessagesService::unpin(Id actorId, Id messageId) {
    auto m = loadMessage(db_, messageId);
    if (!m.ok()) return std::move(m).error();
    auto perm = requirePerm(db_, actorId, m.value().nodeId, PIN);
    if (!perm.ok()) return perm;
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("DELETE FROM pins WHERE message_id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, messageId).run();
    if (!r.ok()) return r;
    if (db_.changes() == 0)
        return makeError(ErrorCode::NotFound, "сообщение не закреплено");
    auto ev = appendEvent(db_, "message.unpinned",
                          "{\"messageId\":" + std::to_string(messageId) +
                          ",\"nodeId\":" + std::to_string(m.value().nodeId) +
                          ",\"actorId\":" + std::to_string(actorId) + "}", at);
    if (!ev.ok()) return std::move(ev).error();
    return tx.commit();
}

Result<std::vector<Id>> MessagesService::pins(Id accountId, Id nodeId) {
    auto type = nodeType(db_, nodeId);
    if (!type.ok()) return std::move(type).error();
    auto perm = requirePerm(db_, accountId, nodeId, VIEW);
    if (!perm.ok()) return std::move(perm).error();
    auto st = db_.prepare("SELECT message_id FROM pins WHERE node_id=? ORDER BY at DESC,message_id");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, nodeId);
    std::vector<Id> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.push_back(st.value().colInt(0));
    }
    return out;
}

} // namespace grogar