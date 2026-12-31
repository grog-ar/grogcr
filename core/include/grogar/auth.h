#pragma once
// Аккаунты, Argon2id-пароли, сессии-токены, owner-токен, баны (спека §6, §16).
// Rate limit по IP — слой сервера (ядро не знает IP); семафор параллельных
// логинов — здесь (дефолт 1, §5.4).
#include "db.h"
#include <functional>
#include <memory>
#include <vector>

namespace grogar {

enum class AccountState { Pending, Active, Banned };

struct AccountInfo {
    Id id = 0;
    std::string login;    // неизменяемый, уникальный, нижний регистр
    std::string nickname; // свободный, неуникальный
    std::uint32_t color = 0;
    std::optional<Id> avatarFileId;
    AccountState state = AccountState::Active;
    bool isOwner = false;
    TimeMs createdAt = 0;
    TimeMs bannedAt = 0;
    std::string banReason;
};

struct SessionInfo {
    Id id = 0;
    std::string deviceName;
    TimeMs createdAt = 0;
    TimeMs lastSeen = 0;
};

// Структура auth-хука сервера — ЗАМОРОЖЕНА (CONTRACTS §3).
struct AuthInfo {
    std::uint64_t accountId = 0;
    std::string login;
    std::uint64_t globalPerms = 0;
};

struct LoginResult {
    std::string token; // plaintext показывается один раз; в БД — SHA-256
    AccountInfo account;
};

class AuthService {
public:
    // now — инъекция времени для тестов; maxParallelLogins — семафор (§5.4).
    explicit AuthService(Db& db, int maxParallelLogins = 1,
                         std::function<TimeMs()> now = {});
    ~AuthService();
    AuthService(const AuthService&) = delete;
    AuthService& operator=(const AuthService&) = delete;

    // login: [a-z0-9._-]{3,32} (нормализуется к нижнему регистру);
    // пароль: длина ≥ 10 (спека §6); ник: непустой, ≤ 64.
    Result<Id> createAccount(std::string_view login, std::string_view password,
                             std::string_view nickname,
                             AccountState state = AccountState::Active);

    Result<LoginResult> login(std::string_view login, std::string_view password,
                              std::string_view deviceName);
    Result<AccountInfo> verifySession(std::string_view token); // обновляет last_seen
    Result<AuthInfo> authenticate(std::string_view token);     // verifySession + права
    Status logout(std::string_view token);
    Status logoutAll(Id accountId); // «выйти везде» + используется банами
    Result<std::vector<SessionInfo>> sessions(Id accountId);   // только активные

    // Смена пароля отзывает ВСЕ сессии (решение зафиксировано в AGENT_CORE.md).
    Status changePassword(Id accountId, std::string_view oldPassword,
                          std::string_view newPassword);
    // Владелец или RESET_PASSWORD; отзывает сессии цели; аудит.
    Status resetPassword(Id actorId, Id targetId, std::string_view newPassword);

    Status setNickname(Id accountId, std::string_view nickname);
    Status setColor(Id accountId, std::uint32_t rgb);
    Result<AccountInfo> account(Id accountId);
    Result<AccountInfo> accountByLogin(std::string_view login);

    // Бан: причина обязательна (§16), сессии рвутся, вход запрещён.
    // Owner забанить нельзя. Разбан возможен. Аудит.
    Status ban(Id actorId, Id targetId, std::string_view reason);
    Status unban(Id actorId, Id targetId);

    // Удаление аккаунта: анонимизация (сообщения остаются под «удалённым
    // пользователем», §6 🔧). Себя или владелец; owner удалить нельзя.
    Status deleteAccount(Id actorId, Id targetId);

    // Owner-токен — CLI сервера, не WS-метод. Генерация инвалидирует все
    // неиспользованные токены (§6, --new-owner-token). Plaintext — один раз.
    Result<std::string> generateOwnerToken();
    Result<bool> hasOwner();
    // Первый введший получает роль owner; второй — CONFLICT. Аудит.
    Status consumeOwnerToken(Id accountId, std::string_view token);

private:
    Db& db_;
    std::function<TimeMs()> now_;
    struct Gate;
    std::unique_ptr<Gate> gate_;
};

} // namespace grogar