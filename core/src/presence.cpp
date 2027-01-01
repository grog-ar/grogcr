#include "grogar/presence.h"
#include <mutex>

namespace grogar {

// Эфемерно: только RAM, ни event_log, ни БД (§11). Проводку событий делает сервер.
void PresenceTracker::set(Id accountId, PresenceStatus s) {
    std::unique_lock<std::shared_mutex> lk(mx_);
    if (s == PresenceStatus::Offline) map_.erase(accountId);
    else map_[accountId] = s;
}

PresenceStatus PresenceTracker::raw(Id accountId) const {
    std::shared_lock<std::shared_mutex> lk(mx_);
    auto it = map_.find(accountId);
    return it == map_.end() ? PresenceStatus::Offline : it->second;
}

PresenceStatus PresenceTracker::displayed(Id accountId) const {
    PresenceStatus s = raw(accountId);
    return s == PresenceStatus::Invisible ? PresenceStatus::Offline : s;
}

std::vector<std::pair<Id, PresenceStatus>> PresenceTracker::list() const {
    std::shared_lock<std::shared_mutex> lk(mx_);
    std::vector<std::pair<Id, PresenceStatus>> out;
    out.reserve(map_.size());
    for (const auto& kv : map_) {
        PresenceStatus s = kv.second == PresenceStatus::Invisible
                               ? PresenceStatus::Offline : kv.second;
        if (s == PresenceStatus::Offline) continue;
        out.emplace_back(kv.first, s);
    }
    return out;
}

} // namespace grogar