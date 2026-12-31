#include "grogar/perms.h"

namespace grogar {
namespace {
struct PermName { std::uint64_t bit; const char* name; };
// Порядок = матрица спеки §8.5; номера бит зафиксированы perms.h.
constexpr PermName kPerms[] = {
    {VIEW, "VIEW"}, {READ_HISTORY, "READ_HISTORY"}, {SEND, "SEND"},
    {ADD_REACTIONS, "ADD_REACTIONS"}, {ATTACH_FILES, "ATTACH_FILES"},
    {MENTION_EVERYONE, "MENTION_EVERYONE"}, {MANAGE_CHANNELS, "MANAGE_CHANNELS"},
    {MANAGE_ACL, "MANAGE_ACL"},
    {CONNECT, "CONNECT"}, {SPEAK, "SPEAK"}, {STREAM, "STREAM"},
    {VOICE_MUTE, "VOICE_MUTE"}, {VOICE_DEAFEN, "VOICE_DEAFEN"},
    {VOICE_MOVE, "VOICE_MOVE"}, {VOICE_DISCONNECT, "VOICE_DISCONNECT"},
    {VOICE_STREAM_DENY, "VOICE_STREAM_DENY"},
    {MANAGE_SERVER, "MANAGE_SERVER"}, {VIEW_AUDIT, "VIEW_AUDIT"},
    {RESET_PASSWORD, "RESET_PASSWORD"}, {MANAGE_BUCKETS, "MANAGE_BUCKETS"},
    {MANAGE_ROLES, "MANAGE_ROLES"}, {ASSIGN_ROLES, "ASSIGN_ROLES"},
    {CREATE_INVITES, "CREATE_INVITES"}, {REVOKE_ANY_INVITE, "REVOKE_ANY_INVITE"},
    {REVOKE_USER_INVITES, "REVOKE_USER_INVITES"}, {BAN_BY_INVITE, "BAN_BY_INVITE"},
    {BAN_ACCOUNT, "BAN_ACCOUNT"}, {DELETE_ANY_MESSAGE, "DELETE_ANY_MESSAGE"},
    {PIN, "PIN"},
    {DELETE_FILES, "DELETE_FILES"}, {VIEW_STORAGE_TOP, "VIEW_STORAGE_TOP"},
    {UPLOAD_EMOJI, "UPLOAD_EMOJI"}, {DELETE_ANY_EMOJI, "DELETE_ANY_EMOJI"},
    {PURGE_USER_EMOJI, "PURGE_USER_EMOJI"},
};
} // namespace

const char* permName(std::uint64_t bit) noexcept {
    for (const auto& p : kPerms)
        if (p.bit == bit) return p.name;
    return "";
}

std::optional<std::uint64_t> permByName(std::string_view name) noexcept {
    for (const auto& p : kPerms)
        if (name == p.name) return p.bit;
    return std::nullopt;
}

} // namespace grogar