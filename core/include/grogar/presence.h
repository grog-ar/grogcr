#pragma once
// Presence (спека §11): ЭФЕМЕРНО, в RAM, НЕ в event_log и НЕ в БД.
// Заглушка-интерфейс на волну 2: проводку событий делает сервер.
#include "types.h"
#include <shared_mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace grogar {

enum class PresenceStatus { Online, Idle, Offline, Invisible };

class PresenceTracker {
public:
    void set(Id accountId, PresenceStatus s);
    // Фактическое состояние (Invisible внутри).
    PresenceStatus raw(Id accountId) const;
    // Отображаемое: Invisible → Offline (спека §11).
    PresenceStatus displayed(Id accountId) const;
    std::vector<std::pair<Id, PresenceStatus>> list() const; // displayed
private:
    mutable std::shared_mutex mx_;
    std::unordered_map<Id, PresenceStatus> map_;
};

} // namespace grogar