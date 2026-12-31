#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace rtp {

enum class Codec { Unknown, H264, H265, AV1 };

Codec codecFromFormat(const std::string &format);

inline constexpr size_t kHeaderSize = 12;

bool isRtcp(std::span<const std::byte> packet);
uint8_t payloadType(std::span<const std::byte> packet);
// S-5: номер последовательности. Предусловие то же: размер >= kHeaderSize.
uint16_t sequenceNumber(std::span<const std::byte> packet);
uint32_t ssrc(std::span<const std::byte> packet);
void setSsrc(std::span<std::byte> packet, uint32_t value);

// Полезная нагрузка RTP без заголовка, CSRC, расширений и padding.
// Пустой span, если пакет повреждён.
std::span<const std::byte> payload(std::span<const std::byte> packet);

struct PayloadBlock {
    uint8_t payloadType = 0;
    std::span<const std::byte> data;
};

// Распаковывает RED (RFC 2198) до первичного блока.
// Для не-RED payload возвращает блок как есть.
PayloadBlock unwrapRed(uint8_t payloadType, std::span<const std::byte> payload, int redPayloadType);

// Детектирует ключевой кадр по RTP-пейлоаду кодека (без RED-обёртки).
bool isKeyframe(Codec codec, std::span<const std::byte> payload);

} // namespace rtp
