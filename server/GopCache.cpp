#include "GopCache.h"

void GopCache::push(std::vector<std::byte> packet, bool keyframe)
{
    if (keyframe) {
        completed_ = std::move(current_);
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
