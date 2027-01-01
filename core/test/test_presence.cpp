// Тесты presence (§11): эфемерно, invisible отображается как offline.
#include "grogar/presence.h"
#include "test_util.h"
#include <algorithm>
#include <map>
using namespace grogar;

static void case_invisible() {
    PresenceTracker p;
    p.set(1, PresenceStatus::Invisible);
    CHECK(p.raw(1) == PresenceStatus::Invisible);
    CHECK(p.displayed(1) == PresenceStatus::Offline);
    CHECK(p.list().empty());
}

static void case_offline_erase() {
    PresenceTracker p;
    p.set(1, PresenceStatus::Online);
    CHECK(p.raw(1) == PresenceStatus::Online);
    CHECK(p.list().size() == 1);
    p.set(1, PresenceStatus::Offline);
    CHECK(p.raw(1) == PresenceStatus::Offline);
    CHECK(p.list().empty());
    p.set(1, PresenceStatus::Idle);
    CHECK(p.displayed(1) == PresenceStatus::Idle);
    CHECK(p.list().size() == 1);
}

static void case_multi() {
    PresenceTracker p;
    CHECK(p.raw(42) == PresenceStatus::Offline); // неизвестный аккаунт
    p.set(1, PresenceStatus::Online);
    p.set(2, PresenceStatus::Idle);
    p.set(3, PresenceStatus::Invisible);
    auto l = p.list();
    CHECK(l.size() == 2);
    std::sort(l.begin(), l.end());
    CHECK(l[0].first == 1 && l[0].second == PresenceStatus::Online);
    CHECK(l[1].first == 2 && l[1].second == PresenceStatus::Idle);
    p.set(2, PresenceStatus::Online);
    CHECK(p.displayed(2) == PresenceStatus::Online);
}

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases = {
        {"invisible", case_invisible},
        {"offline_erase", case_offline_erase},
        {"multi", case_multi},
    };
    if (argc != 2) { std::fprintf(stderr, "использование: test_presence <кейс>\n"); return 2; }
    auto it = cases.find(argv[1]);
    if (it == cases.end()) { std::fprintf(stderr, "неизвестный кейс: %s\n", argv[1]); return 2; }
    it->second();
    std::printf("ОК: %s\n", argv[1]);
    return 0;
}