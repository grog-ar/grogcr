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

#include "EchoSession.h"

namespace {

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
        auto session = std::make_shared<EchoSession>(id, std::move(ws), announceIp,
                                                     [&](uint64_t closedId) {
                                                         std::lock_guard lock(mutex);
                                                         sessions.erase(closedId);
                                                     });
        {
            std::lock_guard lock(mutex);
            sessions.emplace(id, session);
        }
        session->start();
    });

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    std::printf("Grogar echo server: ws://0.0.0.0:%u\n", port);
    if (!announceIp.empty())
        std::printf("Анонсируемый IP: %s\n", announceIp.c_str());

    while (!g_stop.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

    std::printf("Остановка…\n");
    server.stop();
    std::lock_guard lock(mutex);
    sessions.clear();
    return 0;
}
