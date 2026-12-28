#include "Rtp.h"

#include <cctype>

namespace rtp {
namespace {

uint8_t u8(std::byte b)
{
    return std::to_integer<uint8_t>(b);
}

uint16_t be16(std::span<const std::byte> data, size_t offset)
{
    return static_cast<uint16_t>((u8(data[offset]) << 8) | u8(data[offset + 1]));
}

void putBe32(std::span<std::byte> data, size_t offset, uint32_t value)
{
    data[offset] = std::byte(value >> 24);
    data[offset + 1] = std::byte(value >> 16);
    data[offset + 2] = std::byte(value >> 8);
    data[offset + 3] = std::byte(value);
}

bool h264Keyframe(std::span<const std::byte> payload)
{
    if (payload.empty())
        return false;
    const uint8_t nal = u8(payload[0]) & 0x1F;
    if (nal == 5) // IDR
        return true;
    if (nal == 24) { // STAP-A: агрегация нескольких NAL
        size_t pos = 1;
        while (pos + 2 <= payload.size()) {
            const uint16_t len = be16(payload, pos);
            if (len == 0 || pos + 2 + len > payload.size())
                break;
            if ((u8(payload[pos + 2]) & 0x1F) == 5)
                return true;
            pos += 2 + len;
        }
        return false;
    }
    if (nal == 28 && payload.size() >= 2) // FU-A: фрагмент, стартовый бит
        return (u8(payload[1]) & 0x80) != 0 && (u8(payload[1]) & 0x1F) == 5;
    return false;
}

bool h265Keyframe(std::span<const std::byte> payload)
{
    if (payload.empty())
        return false;
    const auto irap = [](uint8_t nalType) {
        // IDR_W_RADL, IDR_N_LP, CRA_BL — точки начала декодирования.
        return nalType == 19 || nalType == 20 || nalType == 21;
    };
    const uint8_t nal = (u8(payload[0]) >> 1) & 0x3F;
    if (irap(nal))
        return true;
    if (nal == 48) { // AP: агрегация
        size_t pos = 1;
        while (pos + 2 <= payload.size()) {
            const uint16_t len = be16(payload, pos);
            if (len == 0 || pos + 2 + len > payload.size())
                break;
            if (irap((u8(payload[pos + 2]) >> 1) & 0x3F))
                return true;
            pos += 2 + len;
        }
        return false;
    }
    if (nal == 49 && payload.size() >= 3) // FU
        return (u8(payload[2]) & 0x80) != 0 && irap(u8(payload[2]) & 0x3F);
    return false;
}

bool av1Keyframe(std::span<const std::byte> payload)
{
    // Заголовок агрегации AV1 RTP: бит N — первый пакет новой coded video sequence.
    return !payload.empty() && (u8(payload[0]) & 0x08) != 0;
}

} // namespace

Codec codecFromFormat(const std::string &format)
{
    std::string lower;
    lower.reserve(format.size());
    for (char c : format)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (lower == "h264")
        return Codec::H264;
    if (lower == "h265" || lower == "hevc")
        return Codec::H265;
    if (lower == "av1")
        return Codec::AV1;
    return Codec::Unknown;
}

bool isRtcp(std::span<const std::byte> packet)
{
    if (packet.size() < 2)
        return false;
    // У RTCP тип — полный байт (200–207), маска 0x7F здесь неверна.
    const uint8_t pt = u8(packet[1]);
    return pt >= 200 && pt <= 207;
}

uint8_t payloadType(std::span<const std::byte> packet)
{
    return u8(packet[1]) & 0x7F;
}

uint32_t ssrc(std::span<const std::byte> packet)
{
    return (static_cast<uint32_t>(u8(packet[8])) << 24) |
           (static_cast<uint32_t>(u8(packet[9])) << 16) |
           (static_cast<uint32_t>(u8(packet[10])) << 8) |
           static_cast<uint32_t>(u8(packet[11]));
}

void setSsrc(std::span<std::byte> packet, uint32_t value)
{
    putBe32(packet, 8, value);
}

std::span<const std::byte> payload(std::span<const std::byte> packet)
{
    if (packet.size() < kHeaderSize)
        return {};
    const uint8_t b0 = u8(packet[0]);
    size_t offset = kHeaderSize + (b0 & 0x0F) * 4; // CSRC
    if (b0 & 0x10) { // расширение
        if (offset + 4 > packet.size())
            return {};
        const uint16_t extWords = be16(packet, offset + 2);
        offset += 4 + extWords * 4;
    }
    if (offset > packet.size())
        return {};
    size_t end = packet.size();
    if (b0 & 0x20) { // padding
        const uint8_t pad = u8(packet[end - 1]);
        if (pad == 0 || static_cast<size_t>(pad) > end - offset)
            return {};
        end -= pad;
    }
    return packet.subspan(offset, end - offset);
}

PayloadBlock unwrapRed(uint8_t payloadType, std::span<const std::byte> payload, int redPayloadType)
{
    if (payloadType != redPayloadType)
        return { payloadType, payload };

    // RFC 2198: блоки с F=1 — избыточные (4-байтовый заголовок + данные),
    // последний блок с F=0 — первичный (1-байтовый заголовок + данные до конца пакета).
    size_t pos = 0;
    while (pos < payload.size()) {
        const uint8_t header = u8(payload[pos]);
        if ((header & 0x80) == 0)
            return { static_cast<uint8_t>(header & 0x7F), payload.subspan(pos + 1) };
        if (pos + 4 > payload.size())
            break;
        const uint16_t len = static_cast<uint16_t>(((u8(payload[pos + 2]) & 0x03) << 8) |
                                                   u8(payload[pos + 3]));
        pos += 4 + len;
    }
    return {};
}

bool isKeyframe(Codec codec, std::span<const std::byte> payload)
{
    switch (codec) {
    case Codec::H264: return h264Keyframe(payload);
    case Codec::H265: return h265Keyframe(payload);
    case Codec::AV1:  return av1Keyframe(payload);
    case Codec::Unknown: break;
    }
    return false;
}

} // namespace rtp
