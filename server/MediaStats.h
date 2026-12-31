#pragma once
// S-5: диагностика потерь на publish-ноге (аплинк клиент→сервер).
// rtc::RtcpNackResponder ретрансмитит только то, что сервер ОТПРАВЛЯЛ. Пакет,
// потерянный по дороге К серверу, в его истории отсутствует — ответить нечем.
// Счётчики разделяют «не пришло вообще» (gap) и «пришло, но запрошено повторно»
// (hit) — это отличает потери аплинка от даунлинка.
// Пакеты не копируются (инвариант B4): только окно seq фиксированного размера.
// Потокобезопасность обеспечивает владелец (мьютекс сессии), как у GopCache.

#include <array>
#include <cstddef>
#include <cstdint>

class MediaStats
{
public:
    // 4096 seq ≈ 13 с при 300 пакет/с. Память ~32 КиБ на сессию (диагностика).
    static constexpr size_t kWindow = 4096;

    struct Snapshot {
        uint64_t rtpIn = 0;
        uint64_t rtpOut = 0;
        uint64_t dups = 0;      // повторы от издателя (пригодится для NACK вверх)
        uint64_t gaps = 0;      // не пришло вообще (с поправкой на late)
        uint64_t holes = 0;     // S-9: ВСЕ размеченные дыры = gaps + late
        uint32_t maxBurst = 0;  // S-9: самая длинная серия дыр за интервал
        uint64_t foreign = 0;   // S-9: пакеты чужого SSRC (B15) — в seq-окно не идут
        uint32_t firstForeign = 0;
        uint64_t gapRuns = 0;   // число серий → средний берст = gaps / gapRuns
        uint64_t late = 0;      // пришло позже, чем посчитали потерей (реордер)
        uint64_t nackFields = 0;
        uint64_t nackSeqs = 0;
        uint64_t nackHit = 0;   // запрошенный seq у нас БЫЛ → потеря на даунлинке
        uint64_t nackMiss = 0;  // запрошенного seq у нас НЕ БЫЛО → потеря на аплинке
        uint64_t pliSent = 0;
    };

    // S-9: ssrc обязателен в бою; дефолт 0 — для юнит-тестов одного потока.
    void onRtpIn(uint16_t seq, uint32_t ssrc = 0);
    void onRtpOut() { ++s_.rtpOut; }
    void onPliSent() { ++s_.pliSent; }
    void onNackField(uint16_t pid, uint16_t blp);

    const Snapshot &snapshot() const { return s_; }
    void reset() { s_ = Snapshot{}; } // окно seq не сбрасываем

private:
    enum class State : uint8_t { Empty, Received, Gap };
    struct Slot {
        uint32_t ext = 0;
        State state = State::Empty;
    };

    uint32_t extend(uint16_t seq) const;
    Slot &slot(uint32_t ext) { return slots_[ext % kWindow]; }

    std::array<Slot, kWindow> slots_{};
    uint32_t maxExt_ = 0;
    bool started_ = false;
    uint32_t primarySsrc_ = 0; // S-9: SSRC издателя; чужие не размечают окно
    bool haveSsrc_ = false;
    Snapshot s_;
};

// Раскрутка 16→32 бита относительно максимума (перенос 65535→0 корректен).
inline uint32_t MediaStats::extend(uint16_t seq) const
{
    if (!started_)
        return seq;
    const auto maxSeq = static_cast<uint16_t>(maxExt_ & 0xFFFFu);
    int32_t delta = static_cast<int32_t>(seq) - static_cast<int32_t>(maxSeq);
    if (delta > 32768)
        delta -= 65536;
    else if (delta < -32768)
        delta += 65536;
    const int64_t ext = static_cast<int64_t>(maxExt_) + delta;
    return ext < 0 ? 0u : static_cast<uint32_t>(ext);
}

inline void MediaStats::onRtpIn(uint16_t seq, uint32_t ssrc)
{
    ++s_.rtpIn;
    // S-9: у каждого SSRC своё пространство seq. Смешивать нельзя — иначе
    // фантомные «потери». Чужие считаем отдельно (доказательство по B15).
    if (!haveSsrc_) {
        haveSsrc_ = true;
        primarySsrc_ = ssrc;
    } else if (ssrc != primarySsrc_) {
        ++s_.foreign;
        if (s_.firstForeign == 0)
            s_.firstForeign = ssrc;
        return;
    }
    if (!started_) {
        started_ = true;
        maxExt_ = seq;
        auto &sl = slot(maxExt_);
        sl.ext = maxExt_;
        sl.state = State::Received;
        return;
    }
    const uint32_t ext = extend(seq);
    if (ext > maxExt_) {
        uint32_t from = maxExt_ + 1;
        if (ext - from > kWindow)
            from = ext - static_cast<uint32_t>(kWindow); // огромный скачок: не размечаем всё
        bool inRun = false;
        uint32_t runLen = 0;
        for (uint32_t e = from; e < ext; ++e) {
            auto &sl = slot(e);
            if (sl.ext == e && sl.state != State::Empty) {
                if (runLen > s_.maxBurst)
                    s_.maxBurst = runLen;
                runLen = 0;
                inRun = false;
                continue;
            }
            sl.ext = e;
            sl.state = State::Gap;
            ++s_.gaps;
            ++s_.holes; // S-9: до поправки на late
            ++runLen;
            if (!inRun) {
                ++s_.gapRuns; // серии считаем приближённо
                inRun = true;
            }
        }
        if (runLen > s_.maxBurst)
            s_.maxBurst = runLen;
        maxExt_ = ext;
		
    }
    auto &sl = slot(ext);
    if (sl.ext == ext) {
        if (sl.state == State::Gap) {
            --s_.gaps;
            ++s_.late;
        } else if (sl.state == State::Received) {
            ++s_.dups;
        }
    }
    sl.ext = ext;
    sl.state = State::Received;
}

// RFC 4585: FCI = PID (16 бит) + BLP (16 бит); бит i-1 в BLP → seq PID+i+1.
inline void MediaStats::onNackField(uint16_t pid, uint16_t blp)
{
    ++s_.nackFields;
    for (unsigned i = 0; i < 17; ++i) {
        if (i > 0 && (blp & (1u << (i - 1))) == 0)
            continue;
        const auto seq = static_cast<uint16_t>(pid + i);
        ++s_.nackSeqs;
        if (!started_) {
            ++s_.nackMiss;
            continue;
        }
        const uint32_t ext = extend(seq);
        const auto &sl = slots_[ext % kWindow];
        if (sl.ext == ext && sl.state == State::Received)
            ++s_.nackHit;
        else
            ++s_.nackMiss;
    }
}