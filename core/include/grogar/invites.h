#pragma once
// Инвайты (спека §7): code_hash, max_uses/срок/роли/метка; отзыв; бан по инвайту.
#include "db.h"
#include <functional>
#include <vector>

namespace grogar {

struct InviteParams {
    std::optional<int> maxUses; // nullopt = ∞
    TimeMs expiresAt = 0;       // 0 = бессрочно
    std::string label;
    std::vector<Id> roleIds;    // выдаются при входе
};

struct InviteInfo {
    Id id = 0;
    Id createdBy = 0;
    std::string label;
    TimeMs expiresAt = 0;
    std::optional<int> maxUses;
    int uses = 0;
    TimeMs revokedAt = 0;
    std::vector<Id> roleIds;
};

struct CreatedInvite {
    Id id = 0;
    std::string code; // 128 бит энтропии, hex; в БД — SHA-256
};

class InvitesService {
public:
    explicit InvitesService(Db& db, std::function<TimeMs()> now = {});

    // CREATE_INVITES. Роли не должны конфликтовать по exclusive_group.
    Result<CreatedInvite> create(Id actorId, const InviteParams& p);

    // Погашение кода = регистрация нового аккаунта + роли инвайта + invite_uses.
    // Проверки: не отозван, не истёк, uses < max_uses. Всё одной транзакцией.
    Result<Id> redeem(std::string_view code, std::string_view login,
                      std::string_view password, std::string_view nickname,
                      std::string_view ip);

    // REVOKE_ANY_INVITE либо свой инвайт + REVOKE_USER_INVITES.
    // alsoEntered: кик (отзыв сессий вошедших); banEntered: + бан (причина
    // обязательна). invite_uses НЕ удаляется. Аудит.
    Status revoke(Id actorId, Id inviteId, bool alsoEntered, bool banEntered,
                  std::string_view banReason);
    Result<int> revokeAllByUser(Id actorId, Id targetUserId, bool alsoEntered,
                                bool banEntered, std::string_view banReason);

    // BAN_BY_INVITE: банит всех из invite_uses; инвайт НЕ отзывается (§7).
    Status banByInvite(Id actorId, Id inviteId, std::string_view reason);

    // onlyMine: свои инвайты; иначе все (нужен REVOKE_ANY_INVITE).
    Result<std::vector<InviteInfo>> list(Id actorId, bool onlyMine);

private:
    Db& db_;
    std::function<TimeMs()> now_;
};

} // namespace grogar