// Юнит-тесты S-5: без них цифры диагностики читать нельзя (перенос seq,
// реордер и BLP легко перепутать с потерями).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

#include "../MediaStats.h"

#include <cstdint>
#include <cstdio>

int main()
{
    // Последовательные пакеты — потерь нет.
    {
        MediaStats m;
        for (uint16_t s = 100; s < 200; ++s)
            m.onRtpIn(s);
        assert(m.snapshot().rtpIn == 100);
        assert(m.snapshot().gaps == 0);
    }
    // Берст: 100..109 пришли, 110..129 нет, 130 пришёл.
    {
        MediaStats m;
        for (uint16_t s = 100; s < 110; ++s)
            m.onRtpIn(s);
        m.onRtpIn(130);
        assert(m.snapshot().gaps == 20);
        assert(m.snapshot().holes == 20);   // S-9
        assert(m.snapshot().maxBurst == 20); // S-9
        assert(m.snapshot().gapRuns == 1);
        m.onNackField(110, 0x0007); // 110,111,112,113 — сервер их не получал
        assert(m.snapshot().nackSeqs == 4);
        assert(m.snapshot().nackMiss == 4);
        assert(m.snapshot().nackHit == 0);
        m.onNackField(105, 0); // этот был → даунлинк-потеря
        assert(m.snapshot().nackHit == 1);
        m.onRtpIn(112); // поздний приход = реордер, не потеря
        assert(m.snapshot().gaps == 19);
        assert(m.snapshot().late == 1);
        assert(m.snapshot().holes == 20); // holes = loss + late (S-9)
    }
    // Перенос 65535 → 0 не должен считаться потерей.
    {
        MediaStats m;
        m.onRtpIn(65534);
        m.onRtpIn(65535);
        m.onRtpIn(0);
        m.onRtpIn(1);
        assert(m.snapshot().gaps == 0);
    }
    // Дубликат от издателя виден отдельно от потерь.
    {
        MediaStats m;
        m.onRtpIn(7);
        m.onRtpIn(8);
        m.onRtpIn(8);
        assert(m.snapshot().dups == 1);
        assert(m.snapshot().gaps == 0);
    }
    // BLP: бит 0 → pid+1, бит 15 → pid+16.
    {
        MediaStats m;
        for (uint16_t s = 0; s < 50; ++s)
            m.onRtpIn(s);
        m.onNackField(10, 0x8000); // 10 и 26
        assert(m.snapshot().nackSeqs == 2);
        assert(m.snapshot().nackHit == 2);
    }
    // S-9: чужой SSRC не размечает наше seq-окно (иначе фантомные потери).
    {
        MediaStats m;
        m.onRtpIn(1, 100);
        m.onRtpIn(2, 100);
        m.onRtpIn(500, 200); // другой SSRC, своё пространство seq
        assert(m.snapshot().foreign == 1);
        assert(m.snapshot().firstForeign == 200);
        assert(m.snapshot().gaps == 0);
        m.onRtpIn(3, 100);
        assert(m.snapshot().gaps == 0);
        assert(m.snapshot().rtpIn == 4);
    }
    std::puts("test_media_stats: OK");
    return 0;
}