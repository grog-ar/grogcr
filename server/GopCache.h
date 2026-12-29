#pragma once

#include <cstddef>
#include <vector>

// Кэш последнего GOP: пакеты от ключевого кадра до следующего ключевого.
// Основа для будущих подписчиков (быстрый старт с IDR); в эхо-режиме только накапливается.
// Потокобезопасность обеспечивает владелец (мьютекс сессии).
class GopCache
{
public:
    void push(std::vector<std::byte> packet, bool keyframe);

    size_t lastGopPackets() const { return completed_.size(); }
    size_t currentGopPackets() const { return current_.size(); }

private:
	static constexpr size_t kMaxPackets = 4096;
	static constexpr size_t kMaxBytes = 16u * 1024u * 1024u;
	std::vector<std::vector<std::byte>> current_;
	std::vector<std::vector<std::byte>> completed_;
	size_t currentBytes_ = 0;
	bool overflow_ = false;
	bool started_ = false; // B2: true после первого ключевого кадра
};
