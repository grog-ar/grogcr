#include "RetireQueue.h"

#include <mutex>
#include <utility>
#include <vector>

namespace retire {
namespace {

std::mutex g_mutex;
std::vector<std::shared_ptr<void>> g_queue;

} // namespace

void push(std::shared_ptr<void> object)
{
    if (!object)
        return;
    std::lock_guard lock(g_mutex);
    g_queue.push_back(std::move(object));
}

void drain()
{
    std::vector<std::shared_ptr<void>> local;
    {
        std::lock_guard lock(g_mutex);
        local.swap(g_queue);
    }
    // Уничтожение ВНЕ лока: деструктор может синхронно позвать close() → push().
    // Новое из этого дренажа попадёт в следующий тик (200 мс) — это нормально.
    local.clear();
}

} // namespace retire