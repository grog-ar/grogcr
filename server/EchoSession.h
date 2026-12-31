#pragma once

#include <rtc/rtc.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "GopCache.h"
#include "Rtp.h"

// Одно эхо-соединение: WebSocket-сигналинг + PeerConnection с одним видеотреком (sendrecv).
// Входящий RTP пересылается обратно с подменой SSRC; RED/ULPFEC проходят прозрачно.
// Кэш последнего GOP накапливается для будущих подписчиков.
class EchoSession : public std::enable_shared_from_this<EchoSession>
{
public:
    EchoSession(uint64_t id, std::shared_ptr<rtc::WebSocket> ws, std::string announceIp,
                std::function<void(uint64_t)> onClosed);
    void start();
	// B9: зовётся из главного цикла сервера; закрывает сессию, не приславшую offer к дедлайну.
	void expireIfStale(std::chrono::steady_clock::time_point now);
private:
    void onWsMessage(const std::string &text);
    void handleOffer(const std::string &sdp);
    void handleCandidate(const std::string &candidate, const std::string &mid);
    void sendText(const std::string &text);
    void sendError(const std::string &message);
    void close();
    void onTrackMessage(rtc::binary data);
    void handleRtp(rtc::binary &data);
    void handleRtcp(const rtc::binary &data);
    void requestKeyframe();

    const uint64_t id_;
    std::shared_ptr<rtc::WebSocket> ws_;
    const std::string announceIp_;
    std::function<void(uint64_t)> onClosed_;

    std::mutex mutex_;
    std::shared_ptr<rtc::PeerConnection> pc_;
    std::shared_ptr<rtc::Track> track_;
    uint32_t serverSsrc_ = 0;
    std::optional<uint32_t> clientSsrc_;
    std::string videoMid_;
    std::map<int, rtp::Codec> codecs_;
    int redPt_ = -1;
    int ulpfecPt_ = -1;
    GopCache gop_;
	// B4: в эхо подписчиков нет — кэш write-only, не пишем его и не копируем каждый
	// пакет. Включится с подписчиками (этап 2); тогда же — глобальный бюджет памяти.
	bool cacheGop_ = false;
	// B9: дедлайн offer и rate-limit сигналинга. rate-поля трогает только поток WS.
	const std::chrono::steady_clock::time_point created_ = std::chrono::steady_clock::now();
	std::chrono::steady_clock::time_point rateWindowStart_ = created_;
	unsigned messagesInWindow_ = 0;
	std::chrono::steady_clock::time_point lastPli_{};
	bool closed_ = false;
};
