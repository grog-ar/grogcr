// Эхо-сервер Grogar: WebSocket-сигналинг (rtc::WebSocketServer) + libdatachannel.
// Одно соединение = один видеотрек sendrecv, RTP пересылается обратно с подменой SSRC.
#include <rtc/rtc.hpp>

#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "EchoSession.h"
#include "RetireQueue.h"

namespace {
// B9: потолок одновременных сессий. Для эхо-прототипа 64 с запасом;
// с комнатами (этап 2) станет конфигом. Отказ — немедленное закрытие WS.
constexpr size_t kMaxSessions = 64;
std::atomic<bool> g_stop{ false };

void onSignal(int)
{
    g_stop.store(true);
}

} // namespace

int main(int argc, char **argv)
{
    uint16_t port = 8000;
    std::string announceIp;
    const auto usage = [] {
        std::fprintf(stderr, "Использование: GrogarServer [--port N] [--announce-ip IP]\n");
    };
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            // B10: atoi молча давал 0 на мусоре и обрезал >65535. from_chars
            // требует полного разбора; порт 0 (ephemeral) не поддерживаем сознательно.
            const std::string value = argv[++i];
            unsigned parsed = 0;
            const auto res = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (res.ec != std::errc{} || res.ptr != value.data() + value.size() ||
                parsed < 1 || parsed > 65535) {
                std::fprintf(stderr, "Некорректный порт: '%s' (ожидается 1..65535)\n",
                             value.c_str());
                usage();
                return 1;
            }
            port = static_cast<uint16_t>(parsed);
        } else if (arg == "--announce-ip" && i + 1 < argc) {
            announceIp = argv[++i];
        } else {
            usage();
            return 1;
        }
    }

    rtc::InitLogger(rtc::LogLevel::Info);

    // B8: состояние объявлено ДО сервера → уничтожается ПОСЛЕ него (обратный
    // порядок объявления). Колбэки остановки сервера видят живые mutex/sessions.
    std::mutex mutex;
    std::map<uint64_t, std::shared_ptr<EchoSession>> sessions;
    std::atomic<uint64_t> nextId{ 1 };

    // B10: конструктор WebSocketServer бросает при отказе bind (порт занят,
    // нет прав) — без try/catch это std::terminate без диагностики.
    std::unique_ptr<rtc::WebSocketServer> server;
    try {
        rtc::WebSocketServer::Configuration config;
        config.port = port;
        server = std::make_unique<rtc::WebSocketServer>(config);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "Не удалось слушать порт %u: %s\n",
                     static_cast<unsigned>(port), e.what());
        return 1;
    }

    server->onClient([&](std::shared_ptr<rtc::WebSocket> ws) {
		const uint64_t id = nextId.fetch_add(1);
		// ws копируем, не move: при отказе по лимиту сокет ещё нужен нам.
		auto session = std::make_shared<EchoSession>(id, ws, announceIp,
													 [&](uint64_t closedId) {
														 std::lock_guard lock(mutex);
														 sessions.erase(closedId);
													 });
		{
			std::lock_guard lock(mutex);
			// B9: проверка и вставка под одним локом — без гонки двух onClient.
			// Отказ до start(): колбэки не навешены, сессия просто уничтожится.
			if (sessions.size() >= kMaxSessions) {
				std::fprintf(stderr, "Лимит сессий (%zu), соединение отклонено\n", kMaxSessions);
				ws->close();
				return;
			}
			sessions.emplace(id, session);
		}
		session->start();
	});

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    std::printf("Grogar echo server: ws://0.0.0.0:%u\n", port);
    if (!announceIp.empty())
        std::printf("Анонсируемый IP: %s\n", announceIp.c_str());

    while (!g_stop.load()) {
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		// B9: сносим WS без offer по дедлайну. Снапшот сильных ссылок: close() зовёт
		// onClosed_ → erase под тем же mutex — тикать под локом нельзя (дедлок).
		std::vector<std::shared_ptr<EchoSession>> snapshot;
		{
			std::lock_guard lock(mutex);
			snapshot.reserve(sessions.size());
			for (const auto &entry : sessions)
				snapshot.push_back(entry.second);
		}
		const auto now = std::chrono::steady_clock::now();
		for (const auto &session : snapshot) {
			session->expireIfStale(now);
			session->logStatsIfDue(now); // S-5
		}
		// B25: отставленные PC/Track/WS умирают здесь, на главном потоке.
		// Вне mutex: деструкторы могут звать close() → erase под тем же локом.
		retire::drain();
	}

    std::printf("Остановка…\n");
    // B27: сначала прекращаем приём новых соединений, затем штатно закрываем
    // живые сессии: close() закрывает PC/Track/WS и через onClosed_ чистит map.
    // Снапшот под локом, close() снаружи — инвариант (erase под тем же mutex).
    server->stop();
    std::vector<std::shared_ptr<EchoSession>> snapshot;
    {
        std::lock_guard lock(mutex);
        snapshot.reserve(sessions.size());
        for (const auto &entry : sessions)
            snapshot.push_back(entry.second);
    }
    for (const auto &session : snapshot)
        session->close();
    {
        std::lock_guard lock(mutex);
        sessions.clear(); // хвост гонок закрытия: erase мог не успеть
    }
    // B25: финальный дренаж — close() выше наполнил очередь.
    retire::drain();
    return 0;
}