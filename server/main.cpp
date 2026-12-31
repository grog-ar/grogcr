// Эхо-сервер Grogar: WebSocket-сигналинг (rtc::WebSocketServer) + libdatachannel.
// Одно соединение = один видеотрек sendrecv, RTP пересылается обратно с подменой SSRC.
#include <rtc/rtc.hpp>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "EchoSession.h"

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
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (arg == "--announce-ip" && i + 1 < argc) {
            announceIp = argv[++i];
        } else {
            std::fprintf(stderr, "Использование: GrogarServer [--port N] [--announce-ip IP]\n");
            return 1;
        }
    }

    rtc::InitLogger(rtc::LogLevel::Info);

    rtc::WebSocketServer::Configuration config;
    config.port = port;
    rtc::WebSocketServer server(config);

    std::mutex mutex;
    std::map<uint64_t, std::shared_ptr<EchoSession>> sessions;
    std::atomic<uint64_t> nextId{ 1 };

    server.onClient([&](std::shared_ptr<rtc::WebSocket> ws) {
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
		for (const auto &session : snapshot)
			session->expireIfStale(now);
	}

    std::printf("Остановка…\n");
    server.stop();
    std::lock_guard lock(mutex);
    sessions.clear();
    return 0;
}
