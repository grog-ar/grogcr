// Юнит-тесты rtp:: (assert + CTest, без фреймворков). Синтетические RTP всех
// кодеков, RED, padding/CSRC/extension, усечённые. Покрывает B1/B18 и контракт
// границ payload(). isKeyframe вызывается на RTP-пейлоаде кодека (без заголовка).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

#include "../Rtp.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <vector>

namespace {

std::vector<std::byte> mk(std::initializer_list<int> vals)
{
    std::vector<std::byte> v;
    v.reserve(vals.size());
    for (int x : vals)
        v.push_back(std::byte(static_cast<uint8_t>(x)));
    return v;
}

// Минимальный RTP V=2: 12 байт заголовка + payload. b0 — флаги (CSRC/ext/pad).
// Имя НЕ rtp: совпадение с пространством имён rtp даёт ambiguous name lookup.
std::vector<std::byte> mkRtp(uint8_t pt, uint32_t ssrc, const std::vector<std::byte> &payload,
                             uint8_t b0 = 0x80)
{
    std::vector<std::byte> v;
    v.push_back(std::byte(b0));
    v.push_back(std::byte(pt));
    v.push_back(std::byte(0));
    v.push_back(std::byte(1)); // seq = 1
    for (int i = 0; i < 4; ++i)
        v.push_back(std::byte(0)); // timestamp
    v.push_back(std::byte(ssrc >> 24));
    v.push_back(std::byte(ssrc >> 16));
    v.push_back(std::byte(ssrc >> 8));
    v.push_back(std::byte(ssrc));
    v.insert(v.end(), payload.begin(), payload.end());
    return v;
}

bool spanEq(std::span<const std::byte> s, std::initializer_list<int> vals)
{
    if (s.size() != vals.size())
        return false;
    size_t i = 0;
    for (int x : vals)
        if (std::to_integer<uint8_t>(s[i++]) != static_cast<uint8_t>(x))
            return false;
    return true;
}

} // namespace

int main()
{
    using namespace rtp;

    // codecFromFormat — регистронезависимо.
    assert(codecFromFormat("H264") == Codec::H264);
    assert(codecFromFormat("h264") == Codec::H264);
    assert(codecFromFormat("HEVC") == Codec::H265);
    assert(codecFromFormat("h265") == Codec::H265);
    assert(codecFromFormat("AV1") == Codec::AV1);
    assert(codecFromFormat("vp9") == Codec::Unknown);

    // isRtcp: тип — полный байт 200–207 (маска 0x7F здесь неверна).
    {
        const auto rtcp = mk({ 0x80, 200, 0, 1 });
        const auto rtp96 = mk({ 0x80, 96, 0, 1 });
        const auto marked = mk({ 0x80, 0xE0, 0, 1 }); // M=1 + pt96 = 224
        const auto edge = mk({ 0x80, 207, 0, 1 });
        const auto over = mk({ 0x80, 208, 0, 1 });
        assert(isRtcp(rtcp));
        assert(!isRtcp(rtp96));
        assert(!isRtcp(marked));
        assert(isRtcp(edge));
        assert(!isRtcp(over));
        assert(!isRtcp(mk({ 0x80 })));
    }

    // ssrc / setSsrc roundtrip.
    {
        auto p = mkRtp(96, 0xDEADBEEFu, mk({ 1, 2, 3 }));
        assert(ssrc(p) == 0xDEADBEEFu);
        assert(sequenceNumber(p) == 1); // S-5
        setSsrc(p, 0x12345678u);
        assert(ssrc(p) == 0x12345678u);
        assert(payloadType(p) == 96);
    }

    // payload(): базовый, CSRC, extension, padding, усечённые.
    {
        const auto basic = mkRtp(96, 1, mk({ 1, 2, 3 }));
        assert(spanEq(payload(basic), { 1, 2, 3 }));

        // 1 CSRC (b0=0x81): 12 + 4 байта CSRC, затем payload.
        auto csrc = mk({ 0x81, 96, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1 });
        for (int x : { 0xAA, 0xBB, 0xCC, 0xDD })
            csrc.push_back(std::byte(x));
        for (int x : { 7, 8 })
            csrc.push_back(std::byte(x));
        assert(spanEq(payload(csrc), { 7, 8 }));

        // extension (b0=0x90): profile(2) + len=1 word(2) + 4 байта + payload.
        auto ext = mk({ 0x90, 96, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1 });
        for (int x : { 0xBE, 0xDE, 0x00, 0x01, 0, 0, 0, 0 })
            ext.push_back(std::byte(x));
        for (int x : { 9 })
            ext.push_back(std::byte(x));
        assert(spanEq(payload(ext), { 9 }));

        // padding (b0=0xA0): payload {1,2,3} + pad {0,0,3}.
        const auto pad = mkRtp(96, 1, mk({ 1, 2, 3, 0, 0, 3 }), 0xA0);
        assert(spanEq(payload(pad), { 1, 2, 3 }));

        // pad=0 — некорректно → пусто.
        const auto pad0 = mkRtp(96, 1, mk({ 1, 2, 0 }), 0xA0);
        assert(payload(pad0).empty());
        // pad больше остатка → пусто.
        const auto padBig = mkRtp(96, 1, mk({ 1, 9 }), 0xA0);
        assert(payload(padBig).empty());
        // усечённый заголовок.
        assert(payload(mk({ 0x80, 96, 0 })).empty());
        // extension заявлен, но не влезает.
        const auto extShort = mk({ 0x90, 96, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0xBE, 0xDE });
        assert(payload(extShort).empty());
    }

    // unwrapRed: не-RED прозрачно; RED с избыточным блоком + первичный.
    {
        const auto data = mk({ 5, 6, 7 });
        const auto passthrough = unwrapRed(96, data, 100);
        assert(passthrough.payloadType == 96);
        assert(spanEq(passthrough.data, { 5, 6, 7 }));

        // RED pt=100: избыточный блок (F=1, pt=96, len=2, данные {9,9}) +
        // первичный (F=0, pt=96) {1,2}.
        const auto red = mk({ 0x80 | 96, 0, 0, 2, 9, 9, 96, 1, 2 });
        const auto block = unwrapRed(100, red, 100);
        assert(block.payloadType == 96);
        assert(spanEq(block.data, { 1, 2 }));

        // только первичный блок (F=0).
        const auto primaryOnly = mk({ 96, 4, 5 });
        const auto b2 = unwrapRed(100, primaryOnly, 100);
        assert(b2.payloadType == 96);
        assert(spanEq(b2.data, { 4, 5 }));

        // усечённый избыточный заголовок → пусто.
        const auto badRed = mk({ 0x80 | 96, 0, 0 });
        assert(unwrapRed(100, badRed, 100).data.empty());
    }

    // H.264: IDR single NAL, STAP-A, FU-A.
    {
        const auto idr = mk({ 0x65 }); // type 5
        const auto nonIdr = mk({ 0x41 }); // type 1
        assert(isKeyframe(Codec::H264, idr));
        assert(!isKeyframe(Codec::H264, nonIdr));

        const auto stapIdr = mk({ 0x78, 0x00, 0x01, 0x65 }); // STAP-A, IDR len1
        const auto stapNon = mk({ 0x78, 0x00, 0x01, 0x41 });
        assert(isKeyframe(Codec::H264, stapIdr));
        assert(!isKeyframe(Codec::H264, stapNon));

        const auto fuStartIdr = mk({ 0x7C, 0x85 }); // FU-A S=1 type5
        const auto fuNoStart = mk({ 0x7C, 0x05 }); // S=0
        const auto fuStartNon = mk({ 0x7C, 0x81 }); // S=1 type1
        assert(isKeyframe(Codec::H264, fuStartIdr));
        assert(!isKeyframe(Codec::H264, fuNoStart));
        assert(!isKeyframe(Codec::H264, fuStartNon));
    }

    // H.265: IDR/CRA + B18 BLA 16–18; AP (B1 pos=2); FU.
    {
        const auto idr19 = mk({ 0x26, 0x01 }); // type 19
        const auto idr20 = mk({ 0x28, 0x01 }); // type 20
        const auto cra21 = mk({ 0x2A, 0x01 }); // type 21
        const auto bla16 = mk({ 0x20, 0x01 }); // B18: BLA_W_LP
        const auto bla17 = mk({ 0x22, 0x01 });
        const auto bla18 = mk({ 0x24, 0x01 });
        const auto trail = mk({ 0x02, 0x01 }); // type 1 TRAIL_R
        assert(isKeyframe(Codec::H265, idr19));
        assert(isKeyframe(Codec::H265, idr20));
        assert(isKeyframe(Codec::H265, cra21));
        assert(isKeyframe(Codec::H265, bla16));
        assert(isKeyframe(Codec::H265, bla17));
        assert(isKeyframe(Codec::H265, bla18));
        assert(!isKeyframe(Codec::H265, trail));

        // AP type48: PayloadHdr 2 байта, затем len(2) + внутренний NAL type19.
        const auto ap = mk({ 0x60, 0x01, 0x00, 0x02, 0x26, 0x01 });
        assert(isKeyframe(Codec::H265, ap));
        // FU type49: S=1, FuType=19.
        const auto fu = mk({ 0x62, 0x01, 0x93 });
        const auto fuNoStart = mk({ 0x62, 0x01, 0x13 });
        assert(isKeyframe(Codec::H265, fu));
        assert(!isKeyframe(Codec::H265, fuNoStart));
    }

    // AV1: N=1, Z=1, sequence header при N=0 (W=1 и W=0), только frame, усечённые.
    {
        const auto nSet = mk({ 0x08 }); // N=1
        const auto zSet = mk({ 0x80, 0x08 }); // Z=1 (даже с N) → не старт
        assert(isKeyframe(Codec::AV1, nSet));
        assert(!isKeyframe(Codec::AV1, zSet));

        // W=1, единственный OBU = sequence header (type1 → байт 0x08).
        const auto w1Seq = mk({ 0x10, 0x08, 0x00 });
        const auto w1Frame = mk({ 0x10, 0x30, 0x00 }); // type6 FRAME
        assert(isKeyframe(Codec::AV1, w1Seq));
        assert(!isKeyframe(Codec::AV1, w1Frame));

        // W=0: leb128-длина=2, затем OBU sequence header.
        const auto w0Seq = mk({ 0x00, 0x02, 0x08, 0x00 });
        const auto w0Frame = mk({ 0x00, 0x02, 0x30, 0x00 });
        assert(isKeyframe(Codec::AV1, w0Seq));
        assert(!isKeyframe(Codec::AV1, w0Frame));

        // усечённые — без OOB, просто false.
        assert(!isKeyframe(Codec::AV1, mk({ 0x00 }))); // W=0, нет длины
        assert(!isKeyframe(Codec::AV1, mk({ 0x10 }))); // W=1, нет элемента
        assert(!isKeyframe(Codec::AV1, mk({})));
    }

    std::puts("test_rtp: OK");
    return 0;
}