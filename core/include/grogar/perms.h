#pragma once
// Биты прав (спека §8.5). Спека задаёт имена, не номера: нумерация ниже
// ЗАФИКСИРОВАНА волной 1 и дальше не меняется (только добавление новых бит).
#include "types.h"
#include <optional>
#include <string_view>

namespace grogar {

enum Perm : std::uint64_t {
    // каналы (N)
    VIEW              = 1ull << 0,
    READ_HISTORY      = 1ull << 1,
    SEND              = 1ull << 2,
    ADD_REACTIONS     = 1ull << 3,
    ATTACH_FILES      = 1ull << 4,
    MENTION_EVERYONE  = 1ull << 5,
    MANAGE_CHANNELS   = 1ull << 6,
    MANAGE_ACL        = 1ull << 7,
    // голос (N)
    CONNECT           = 1ull << 8,
    SPEAK             = 1ull << 9,
    STREAM            = 1ull << 10,
    VOICE_MUTE        = 1ull << 11,
    VOICE_DEAFEN      = 1ull << 12,
    VOICE_MOVE        = 1ull << 13,
    VOICE_DISCONNECT  = 1ull << 14,
    VOICE_STREAM_DENY = 1ull << 15,
    // сервер (G)
    MANAGE_SERVER     = 1ull << 16,
    VIEW_AUDIT        = 1ull << 17,
    RESET_PASSWORD    = 1ull << 18,
    MANAGE_BUCKETS    = 1ull << 19,
    // роли (G, поддерево)
    MANAGE_ROLES      = 1ull << 20,
    ASSIGN_ROLES      = 1ull << 21,
    // инвайты (G)
    CREATE_INVITES    = 1ull << 22,
    REVOKE_ANY_INVITE = 1ull << 23,
    REVOKE_USER_INVITES = 1ull << 24,
    BAN_BY_INVITE     = 1ull << 25,
    // модерация
    BAN_ACCOUNT       = 1ull << 26, // G
    DELETE_ANY_MESSAGE = 1ull << 27, // N
    PIN               = 1ull << 28, // N
    // файлы (G)
    DELETE_FILES      = 1ull << 29,
    VIEW_STORAGE_TOP  = 1ull << 30,
    // эмодзи
    UPLOAD_EMOJI      = 1ull << 31, // G/N
    DELETE_ANY_EMOJI  = 1ull << 32, // G
    PURGE_USER_EMOJI  = 1ull << 33, // G
};

inline constexpr std::uint64_t kAllPerms = (1ull << 34) - 1;

// Биты, переопределяемые на узле (N в матрице §8.5); только они допустимы
// в node_acl.allow_bits/deny_bits.
inline constexpr std::uint64_t kNodeScopedMask =
    VIEW | READ_HISTORY | SEND | ADD_REACTIONS | ATTACH_FILES | MENTION_EVERYONE |
    MANAGE_CHANNELS | MANAGE_ACL | CONNECT | SPEAK | STREAM | VOICE_MUTE |
    VOICE_DEAFEN | VOICE_MOVE | VOICE_DISCONNECT | VOICE_STREAM_DENY |
    DELETE_ANY_MESSAGE | PIN | UPLOAD_EMOJI;

// Дефолт @everyone при bootstrap (спека не задаёт; решение зафиксировано
// в AGENT_CORE.md, меняется администратором через редактирование роли).
inline constexpr std::uint64_t kDefaultEveryonePerms =
    VIEW | READ_HISTORY | SEND | ADD_REACTIONS | ATTACH_FILES |
    CONNECT | SPEAK | STREAM | UPLOAD_EMOJI;

// Системные идентификаторы из bootstrap() — не менять.
inline constexpr Id kEveryoneRoleId = 1;
inline constexpr Id kOwnerRoleId = 2;
inline constexpr Id kSystemCategoryId = 1;

const char* permName(std::uint64_t bit) noexcept;          // "" если не одиночный/неизвестный бит
std::optional<std::uint64_t> permByName(std::string_view name) noexcept;
inline bool isNodeScoped(std::uint64_t bit) noexcept { return bit && (bit & kNodeScopedMask) == bit; }

} // namespace grogar