#include "grogar/channels.h"
#include "grogar/audit.h"
#include "util.h"
#include <algorithm>

namespace grogar {
namespace {

constexpr int kMaxNodeWalk = 128; // 64 категории + канал + запас; защита от циклов

TimeMs callNow(const std::function<TimeMs()>& f) { return f ? f() : nowMs(); }

std::string trim(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && (s[b]==' '||s[b]=='\t'||s[b]=='\n'||s[b]=='\r')) ++b;
    while (e > b && (s[e-1]==' '||s[e-1]=='\t'||s[e-1]=='\n'||s[e-1]=='\r')) --e;
    return std::string(s.substr(b, e - b));
}

const char* typeName(NodeType t) {
    switch (t) {
    case NodeType::Category: return "category";
    case NodeType::Text:     return "text";
    case NodeType::Voice:    return "voice";
    case NodeType::Dm:       return "dm";
    }
    return "category";
}

NodeType parseType(const std::string& s) {
    if (s == "text")  return NodeType::Text;
    if (s == "voice") return NodeType::Voice;
    if (s == "dm")    return NodeType::Dm;
    return NodeType::Category;
}

const char* kNodeCols = "id,parent_id,type,name,position,voice_user_limit";

NodeInfo readNode(Stmt& s) {
    NodeInfo n;
    n.id = s.colInt(0);
    n.parentId = s.colOptInt(1);
    n.type = parseType(s.colText(2));
    n.name = s.colText(3);
    n.position = static_cast<int>(s.colInt(4));
    auto lim = s.colOptInt(5);
    if (lim) n.voiceUserLimit = static_cast<int>(*lim);
    return n;
}

Result<NodeInfo> loadNode(Db& db, Id id) {
    auto st = db.prepare(std::string("SELECT ") + kNodeCols + " FROM nodes WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto row = st.value().bindInt(1, id).step();
    if (!row.ok()) return std::move(row).error();
    if (!row.value()) return makeError(ErrorCode::NotFound, "узел не найден");
    return readNode(st.value());
}

// Число предков узла (сам узел не считается). Корень → 0.
Result<int> ancestorCount(Db& db, Id nodeId) {
    int n = 0;
    auto st = db.prepare("SELECT parent_id FROM nodes WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    Id cur = nodeId;
    for (;;) {
        auto r = st.value().reset();
        if (!r.ok()) return std::move(r).error();
        auto row = st.value().bindInt(1, cur).step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) return makeError(ErrorCode::NotFound, "узел не найден");
        auto p = st.value().colOptInt(0);
        if (!p) break;
        cur = *p;
        if (++n > kMaxNodeWalk)
            return makeError(ErrorCode::Internal, "цикл или слишком глубокое дерево узлов");
    }
    return n;
}

// Максимальная высота КАТЕГОРИЙ под узлом (каналы высоту не добавляют).
Result<int> categoryHeight(Db& db, Id nodeId) {
    int maxH = 0;
    std::vector<std::pair<Id, int>> stack{{nodeId, 0}};
    int guard = 0;
    while (!stack.empty()) {
        auto cur = stack.back();
        stack.pop_back();
        if (++guard > 100000)
            return makeError(ErrorCode::Internal, "слишком большое дерево узлов");
        auto st = db.prepare("SELECT id FROM nodes WHERE parent_id=? AND type='category'");
        if (!st.ok()) return std::move(st).error();
        st.value().bindInt(1, cur.first);
        for (;;) {
            auto row = st.value().step();
            if (!row.ok()) return std::move(row).error();
            if (!row.value()) break;
            int h = cur.second + 1;
            if (h > maxH) maxH = h;
            stack.emplace_back(st.value().colInt(0), h);
        }
    }
    return maxH;
}

Result<bool> isDescendantOf(Db& db, Id nodeId, Id ancestorId) {
    auto st = db.prepare("SELECT parent_id FROM nodes WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    Id cur = nodeId;
    int guard = 0;
    for (;;) {
        if (cur == ancestorId) return true;
        if (++guard > kMaxNodeWalk)
            return makeError(ErrorCode::Internal, "цикл узлов");
        auto r = st.value().reset();
        if (!r.ok()) return std::move(r).error();
        auto row = st.value().bindInt(1, cur).step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) return false;
        auto p = st.value().colOptInt(0);
        if (!p) return false;
        cur = *p;
    }
}

Result<int> nextPosition(Db& db, std::optional<Id> parentId) {
    auto st = db.prepare(
        "SELECT COALESCE(MAX(position),-1)+1 FROM nodes WHERE parent_id IS ?1");
    if (!st.ok()) return std::move(st).error();
    if (parentId) st.value().bindInt(1, *parentId); else st.value().bindNull(1);
    auto row = st.value().step();
    if (!row.ok()) return std::move(row).error();
    return static_cast<int>(st.value().colInt(0));
}

Status validName(std::string_view name) {
    if (trim(name).empty())
        return makeError(ErrorCode::InvalidArgument, "имя узла пусто");
    return okStatus();
}

Result<Id> insertNode(Db& db, Id actorId, std::optional<Id> parentId, NodeType type,
                      std::string_view name, std::optional<int> voiceLimit, TimeMs at) {
    auto pos = nextPosition(db, parentId);
    if (!pos.ok()) return std::move(pos).error();
    Tx tx(db);
    if (!tx.active()) return std::move(tx.commit()).error();
    auto st = db.prepare(
        "INSERT INTO nodes(parent_id,type,name,position,voice_user_limit) VALUES (?,?,?,?,?)");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    if (parentId) s.bindInt(1, *parentId); else s.bindNull(1);
    s.bindText(2, typeName(type)).bindText(3, name).bindInt(4, pos.value());
    if (voiceLimit) s.bindInt(5, *voiceLimit); else s.bindNull(5);
    auto r = s.run();
    if (!r.ok()) return std::move(r).error();
    Id id = db.lastInsertRowid();
    r = appendAudit(db, actorId, "node.create", "node", id,
                    "{\"type\":\"" + std::string(typeName(type)) +
                    "\",\"name\":" + detail::jsonStr(name) + "}", at);
    if (!r.ok()) return std::move(r).error();
    r = tx.commit();
    if (!r.ok()) return std::move(r).error();
    return id;
}

} // namespace

ChannelsService::ChannelsService(Db& db, std::function<TimeMs()> now)
    : db_(db), now_(std::move(now)) {}

Result<Id> ChannelsService::createCategory(Id actorId, std::optional<Id> parentId,
                                           std::string_view name) {
    auto vn = validName(name);
    if (!vn.ok()) return std::move(vn).error();
    int depth = 1;
    if (parentId) {
        auto parent = loadNode(db_, *parentId);
        if (!parent.ok()) return std::move(parent).error();
        if (parent.value().type != NodeType::Category)
            return makeError(ErrorCode::InvalidArgument, "родитель должен быть категорией");
        auto perm = requirePerm(db_, actorId, *parentId, MANAGE_CHANNELS);
        if (!perm.ok()) return std::move(perm).error();
        auto cnt = ancestorCount(db_, *parentId);
        if (!cnt.ok()) return std::move(cnt).error();
        depth = cnt.value() + 2; // предки родителя + сам родитель + новый узел
    } else {
        auto perm = requirePerm(db_, actorId, 0, MANAGE_CHANNELS);
        if (!perm.ok()) return std::move(perm).error();
    }
    if (depth > kMaxCategoryDepth)
        return makeError(ErrorCode::InvalidArgument, "глубина категорий превышает 64 (§9)");
    return insertNode(db_, actorId, parentId, NodeType::Category, name, {}, callNow(now_));
}

Result<Id> ChannelsService::createChannel(Id actorId, Id parentId, NodeType type,
                                          std::string_view name,
                                          std::optional<int> voiceUserLimit) {
    if (type != NodeType::Text && type != NodeType::Voice)
        return makeError(ErrorCode::InvalidArgument,
                         "тип канала: text или voice (dm — сервис ЛС)");
    auto vn = validName(name);
    if (!vn.ok()) return std::move(vn).error();
    if (voiceUserLimit) {
        if (type != NodeType::Voice)
            return makeError(ErrorCode::InvalidArgument, "лимит участников — только для голоса");
        if (*voiceUserLimit < 1)
            return makeError(ErrorCode::InvalidArgument, "лимит участников должен быть ≥ 1");
    }
    auto parent = loadNode(db_, parentId);
    if (!parent.ok()) return std::move(parent).error();
    if (parent.value().type != NodeType::Category)
        return makeError(ErrorCode::InvalidArgument, "канал создаётся внутри категории (§9)");
    auto perm = requirePerm(db_, actorId, parentId, MANAGE_CHANNELS);
    if (!perm.ok()) return std::move(perm).error();
    return insertNode(db_, actorId, parentId, type, name, voiceUserLimit, callNow(now_));
}

Status ChannelsService::rename(Id actorId, Id nodeId, std::string_view name) {
    auto vn = validName(name);
    if (!vn.ok()) return vn;
    auto n = loadNode(db_, nodeId);
    if (!n.ok()) return std::move(n).error();
    auto perm = requirePerm(db_, actorId, nodeId, MANAGE_CHANNELS);
    if (!perm.ok()) return perm;
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("UPDATE nodes SET name=? WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindText(1, name).bindInt(2, nodeId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "node.rename", "node", nodeId,
                    "{\"name\":" + detail::jsonStr(name) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status ChannelsService::move(Id actorId, Id nodeId, std::optional<Id> newParentId) {
    auto n = loadNode(db_, nodeId);
    if (!n.ok()) return std::move(n).error();
    if (nodeId == kSystemCategoryId)
        return forbidden("MANAGE_CHANNELS", "системная категория не перемещается");
    auto perm = requirePerm(db_, actorId, nodeId, MANAGE_CHANNELS);
    if (!perm.ok()) return perm;
    if (newParentId) {
        auto np = loadNode(db_, *newParentId);
        if (!np.ok()) return std::move(np).error();
        if (np.value().type != NodeType::Category)
            return makeError(ErrorCode::InvalidArgument, "новое место должно быть категорией");
        auto p2 = requirePerm(db_, actorId, *newParentId, MANAGE_CHANNELS);
        if (!p2.ok()) return p2;
        if (*newParentId == nodeId)
            return makeError(ErrorCode::Conflict, "перемещение узла в себя");
        auto desc = isDescendantOf(db_, *newParentId, nodeId);
        if (!desc.ok()) return std::move(desc).error();
        if (desc.value())
            return makeError(ErrorCode::Conflict, "перемещение в собственного потомка (цикл)");
        if (n.value().type == NodeType::Category) {
            auto cnt = ancestorCount(db_, *newParentId);
            if (!cnt.ok()) return std::move(cnt).error();
            auto h = categoryHeight(db_, nodeId);
            if (!h.ok()) return std::move(h).error();
            if (cnt.value() + 2 + h.value() > kMaxCategoryDepth)
                return makeError(ErrorCode::InvalidArgument,
                                 "перемещение превысит глубину категорий 64 (§9)");
        }
    } else {
        if (n.value().type != NodeType::Category)
            return makeError(ErrorCode::InvalidArgument, "канал не может лежать в корне (§9)");
        auto p2 = requirePerm(db_, actorId, 0, MANAGE_CHANNELS);
        if (!p2.ok()) return p2;
    }
    auto pos = nextPosition(db_, newParentId);
    if (!pos.ok()) return std::move(pos).error();
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    // История и ACL сохраняются: id узла не меняется.
    auto st = db_.prepare("UPDATE nodes SET parent_id=?1,position=?2 WHERE id=?3");
    if (!st.ok()) return std::move(st).error();
    Stmt& s = st.value();
    if (newParentId) s.bindInt(1, *newParentId); else s.bindNull(1);
    auto r = s.bindInt(2, pos.value()).bindInt(3, nodeId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "node.move", "node", nodeId, "{}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status ChannelsService::remove(Id actorId, Id nodeId) {
    auto n = loadNode(db_, nodeId);
    if (!n.ok()) return std::move(n).error();
    if (nodeId == kSystemCategoryId)
        return forbidden("MANAGE_CHANNELS", "системная категория неудаляема (§9)");
    if (n.value().type == NodeType::Dm)
        return makeError(ErrorCode::InvalidArgument, "ЛС удаляется сервисом ЛС, не ChannelsService");
    auto perm = requirePerm(db_, actorId, nodeId, MANAGE_CHANNELS);
    if (!perm.ok()) return perm;
    if (n.value().type == NodeType::Category) {
        auto st = db_.prepare("SELECT 1 FROM nodes WHERE parent_id=?");
        if (!st.ok()) return std::move(st).error();
        auto row = st.value().bindInt(1, nodeId).step();
        if (!row.ok()) return std::move(row).error();
        if (row.value())
            return makeError(ErrorCode::Conflict, "категория не пуста");
    }
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    // Каскад FK: messages/message_parents/attachments/reactions/pins/read_state/node_acl.
    // Очистка file_refs вложений — файловый сервис (волна 2). Событие node.deleted
    // в event_log подключается в коммите 4 (events.cpp).
    auto st = db_.prepare("DELETE FROM nodes WHERE id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, nodeId).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "node.delete", "node", nodeId,
                    std::string("{\"type\":\"") + typeName(n.value().type) + "\"}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status ChannelsService::setAcl(Id actorId, Id nodeId, Id roleId,
                               std::uint64_t allow, std::uint64_t deny) {
    auto n = loadNode(db_, nodeId);
    if (!n.ok()) return std::move(n).error();
    auto perm = requirePerm(db_, actorId, nodeId, MANAGE_ACL);
    if (!perm.ok()) return perm;
    if ((allow | deny) & ~kNodeScopedMask)
        return makeError(ErrorCode::InvalidArgument,
                         "в node_acl допустимы только узловые биты (§8.5, N)");
    auto role = db_.prepare("SELECT 1 FROM roles WHERE id=?");
    if (!role.ok()) return std::move(role).error();
    auto rrow = role.value().bindInt(1, roleId).step();
    if (!rrow.ok()) return std::move(rrow).error();
    if (!rrow.value()) return makeError(ErrorCode::NotFound, "роль не найдена");
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare(
        "INSERT INTO node_acl(node_id,role_id,allow_bits,deny_bits) VALUES (?,?,?,?)"
        " ON CONFLICT(node_id,role_id) DO UPDATE SET allow_bits=excluded.allow_bits,"
        " deny_bits=excluded.deny_bits");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, nodeId).bindInt(2, roleId)
                .bindInt(3, static_cast<std::int64_t>(allow))
                .bindInt(4, static_cast<std::int64_t>(deny)).run();
    if (!r.ok()) return r;
    r = appendAudit(db_, actorId, "acl.set", "node", nodeId,
                    "{\"roleId\":" + std::to_string(roleId) +
                    ",\"allow\":" + std::to_string(allow) +
                    ",\"deny\":" + std::to_string(deny) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Status ChannelsService::clearAcl(Id actorId, Id nodeId, Id roleId) {
    auto n = loadNode(db_, nodeId);
    if (!n.ok()) return std::move(n).error();
    auto perm = requirePerm(db_, actorId, nodeId, MANAGE_ACL);
    if (!perm.ok()) return perm;
    TimeMs at = callNow(now_);
    Tx tx(db_);
    if (!tx.active()) return tx.commit();
    auto st = db_.prepare("DELETE FROM node_acl WHERE node_id=? AND role_id=?");
    if (!st.ok()) return std::move(st).error();
    auto r = st.value().bindInt(1, nodeId).bindInt(2, roleId).run();
    if (!r.ok()) return r;
    if (db_.changes() == 0)
        return makeError(ErrorCode::NotFound, "запись ACL не найдена");
    r = appendAudit(db_, actorId, "acl.clear", "node", nodeId,
                    "{\"roleId\":" + std::to_string(roleId) + "}", at);
    if (!r.ok()) return r;
    return tx.commit();
}

Result<NodeInfo> ChannelsService::node(Id nodeId) { return loadNode(db_, nodeId); }

Result<std::vector<NodeInfo>> ChannelsService::children(std::optional<Id> parentId) {
    auto st = db_.prepare(std::string("SELECT ") + kNodeCols +
                          " FROM nodes WHERE parent_id IS ?1 ORDER BY position,id");
    if (!st.ok()) return std::move(st).error();
    if (parentId) st.value().bindInt(1, *parentId); else st.value().bindNull(1);
    std::vector<NodeInfo> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        out.push_back(readNode(st.value()));
    }
    return out;
}

Result<std::vector<AclOverride>> ChannelsService::acl(Id nodeId) {
    auto n = loadNode(db_, nodeId);
    if (!n.ok()) return std::move(n).error();
    auto st = db_.prepare(
        "SELECT role_id,allow_bits,deny_bits FROM node_acl WHERE node_id=? ORDER BY role_id");
    if (!st.ok()) return std::move(st).error();
    st.value().bindInt(1, nodeId);
    std::vector<AclOverride> out;
    for (;;) {
        auto row = st.value().step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) break;
        AclOverride o;
        o.roleId = st.value().colInt(0);
        o.allow = static_cast<std::uint64_t>(st.value().colInt(1));
        o.deny = static_cast<std::uint64_t>(st.value().colInt(2));
        out.push_back(o);
    }
    return out;
}

Result<std::vector<Id>> ChannelsService::pathToRoot(Id nodeId) {
    std::vector<Id> path;
    Id cur = nodeId;
    for (;;) {
        auto st = db_.prepare("SELECT parent_id FROM nodes WHERE id=?");
        if (!st.ok()) return std::move(st).error();
        auto row = st.value().bindInt(1, cur).step();
        if (!row.ok()) return std::move(row).error();
        if (!row.value()) return makeError(ErrorCode::NotFound, "узел не найден");
        path.push_back(cur);
        auto p = st.value().colOptInt(0);
        if (!p) break;
        cur = *p;
        if (path.size() > static_cast<std::size_t>(kMaxNodeWalk))
            return makeError(ErrorCode::Internal, "цикл узлов");
    }
    std::reverse(path.begin(), path.end());
    return path;
}

} // namespace grogar