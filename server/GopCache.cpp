#include "GopCache.h"

void GopCache::push(std::vector<std::byte> packet, bool keyframe)
{
    if (keyframe) {
        // B2: первый keyframe открывает GOP, но не промоутит мусор до него.
        // B3: промоутим только непустой current_, чтобы не затереть годный completed_.
        if (started_ && !current_.empty()) {
            completed_ = std::move(current_);
        }
        started_ = true;
        current_.clear();
        currentBytes_ = 0;
        overflow_ = false;
    }
    if (overflow_)
        return;
    if (current_.size() >= kMaxPackets || currentBytes_ + packet.size() > kMaxBytes) {
        // GOP не влезает в лимит: сбрасываем накопление до следующего ключевого кадра.
        current_.clear();
        currentBytes_ = 0;
        overflow_ = true;
        return;
    }
    currentBytes_ += packet.size();
    current_.push_back(std::move(packet));
}