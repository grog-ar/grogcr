// Юнит-тесты GopCache (assert + CTest): первый GOP до IDR (B2), промоут только
// непустого current (B3), переполнение по пакетам/байтам, два ключевых подряд.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

#include "../GopCache.h"

#include <cstddef>
#include <cstdio>
#include <vector>

namespace {
std::vector<std::byte> pkt(size_t n)
{
    return std::vector<std::byte>(n, std::byte(0xAB));
}
} // namespace

int main()
{
    // B2: пакеты до первого ключевого не промоутятся в completed.
    {
        GopCache g;
        g.push(pkt(10), false);
        g.push(pkt(10), false);
        assert(g.lastGopPackets() == 0);
        g.push(pkt(10), true); // K1
        assert(g.currentGopPackets() == 1);
        assert(g.lastGopPackets() == 0);
        g.push(pkt(10), false);
        g.push(pkt(10), true); // K2 → completed = [K1, C]
        assert(g.lastGopPackets() == 2);
        assert(g.currentGopPackets() == 1);
    }
    // B3: два ключевых подряд — промоут непустого current.
    {
        GopCache g;
        g.push(pkt(10), true); // K1
        g.push(pkt(10), true); // K2 → completed = [K1]
        assert(g.lastGopPackets() == 1);
        assert(g.currentGopPackets() == 1);
    }
    // Переполнение по числу пакетов (kMaxPackets=4096): сброс до следующего ключевого.
    {
        GopCache g;
        g.push(pkt(10), true); // K1
        for (int i = 0; i < 5000; ++i)
            g.push(pkt(1), false);
        assert(g.currentGopPackets() == 0); // overflow сбросил
        g.push(pkt(10), true); // K2: current пуст → completed не трогаем (B3)
        assert(g.currentGopPackets() == 1);
        assert(g.lastGopPackets() == 0);
    }
    // Переполнение по байтам (kMaxBytes=16 MiB).
    {
        GopCache g;
        g.push(pkt(10), true);
        g.push(pkt(17u * 1024u * 1024u), false); // > 16 MiB → overflow
        assert(g.currentGopPackets() == 0);
        g.push(pkt(10), true); // восстановление
        assert(g.currentGopPackets() == 1);
    }
    // B3: overflow не затирает годный completed.
    {
        GopCache g;
        g.push(pkt(10), true); // K1
        g.push(pkt(10), false);
        g.push(pkt(10), true); // K2 → completed = 2
        assert(g.lastGopPackets() == 2);
        for (int i = 0; i < 5000; ++i)
            g.push(pkt(1), false); // overflow current
        g.push(pkt(10), true); // K3: current пуст → completed остаётся 2
        assert(g.lastGopPackets() == 2);
    }
    std::puts("test_gopcache: OK");
    return 0;
}