#pragma once
// Категории/каналы и node_acl (спека §9). Глубина категорий ≤ 64.
#include "acl.h"
#include "db.h"
#include <functional>
#include <vector>

namespace grogar {

inline constexpr int kMaxCategoryDepth = 64;

enum class NodeType { Category, Text, Voice, Dm };

struct NodeInfo {
    Id id = 0;
    std::optional<Id> parentId;
    NodeType type = NodeType::Category;
    std::string name;
    int position = 0;
    std::optional<int> voiceUserLimit;
};

class ChannelsService {
public:
    explicit ChannelsService(Db& db, std::function<TimeMs()> now = {});

    // MANAGE_CHANNELS на родителе (корень: глобальный MANAGE_CHANNELS).
    Result<Id> createCategory(Id actorId, std::optional<Id> parentId,
                              std::string_view name);
    // Родитель обязателен и должен быть категорией; тип — Text или Voice.
    Result<Id> createChannel(Id actorId, Id parentId, NodeType type,
                             std::string_view name,
                             std::optional<int> voiceUserLimit = {});

    Status rename(Id actorId, Id nodeId, std::string_view name);
    // Перемещение сохраняет историю и права; канал не в корень; без циклов;
    // системную категорию (id=1) перемещать/удалять нельзя.
    Status move(Id actorId, Id nodeId, std::optional<Id> newParentId);
    // Категория: только пустая. Канал: каскад (сообщения/пины/реакции/read_state),
    // событие node.deleted. Аудит.
    Status remove(Id actorId, Id nodeId);

    // MANAGE_ACL на узле; биты — только node-scoped (kNodeScopedMask).
    Status setAcl(Id actorId, Id nodeId, Id roleId,
                  std::uint64_t allow, std::uint64_t deny);
    Status clearAcl(Id actorId, Id nodeId, Id roleId);

    Result<NodeInfo> node(Id nodeId);
    Result<std::vector<NodeInfo>> children(std::optional<Id> parentId);
    Result<std::vector<AclOverride>> acl(Id nodeId);
    Result<std::vector<Id>> pathToRoot(Id nodeId); // корень → … → узел

private:
    Db& db_;
    std::function<TimeMs()> now_;
};

} // namespace grogar