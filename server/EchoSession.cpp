#include "EchoSession.h"
#include <nlohmann/json.hpp>
#include <rtc/rtcpnackresponder.hpp>

#include <array>
#include <cstdio>
#include <random>
#include <utility>
#include <variant>

using json = nlohmann::json;

namespace {

constexpr auto kPliMinInterval = std::chrono::milliseconds(250);
// B9: публичный WS сканируют. Лимиты до разбора JSON + дедлайн offer закрывают
// дешёвые флуд/idle-векторы. Offer с кандидатами — единицы КиБ, 16 КиБ с запасом.
constexpr size_t kMaxMessageBytes = 16 * 1024;
constexpr int kMaxJsonDepth = 32;
constexpr unsigned kMaxMessagesPerSecond = 50; // trickle-берсты кандидатов ~20–30
constexpr auto kOfferDeadline = std::chrono::seconds(10);

// Диапазон UDP-портов ICE: на VPS открыт только 50000:50100/udp, случайный
// порт из полного диапазона фаервол не пропустит.
constexpr uint16_t kIcePortRangeBegin = 50000;
constexpr uint16_t kIcePortRangeEnd = 50100;

void putBe32(std::byte *out, uint32_t value)
{
    out[0] = std::byte(value >> 24);
    out[1] = std::byte(value >> 16);
    out[2] = std::byte(value >> 8);
    out[3] = std::byte(value);
}

} // namespace

EchoSession::EchoSession(uint64_t id, std::shared_ptr<rtc::WebSocket> ws, std::string announceIp,
                         std::function<void(uint64_t)> onClosed)
    : id_(id), ws_(std::move(ws)), announceIp_(std::move(announceIp)), onClosed_(std::move(onClosed))
{
    std::random_device rd;
    serverSsrc_ = rd();
    if (serverSsrc_ == 0)
        serverSsrc_ = 1;
}

void EchoSession::start()
{
    auto weak = weak_from_this();
    ws_->onMessage([weak](rtc::message_variant data) {
        if (auto self = weak.lock(); self && std::holds_alternative<std::string>(data))
            self->onWsMessage(std::get<std::string>(data));
    });
    ws_->onClosed([weak] {
        if (auto self = weak.lock())
            self->close();
    });
    ws_->onError([weak](std::string error) {
        if (auto self = weak.lock()) {
            std::fprintf(stderr, "[session %llu] WebSocket error: %s\n",
                         static_cast<unsigned long long>(self->id_), error.c_str());
            self->close();
        }
    });

    std::printf("[session %llu] signaling connected from %s\n",
	static_cast<unsigned long long>(id_), ws_->remoteAddress().value_or("?").c_str());
}

// B9: WS без offer — типичный след интернет-сканера. Вызывающий держит сильную
// ссылку; close() вне mutex_ (инвариант). С offer сессия живёт по правилам PC.
void EchoSession::expireIfStale(std::chrono::steady_clock::time_point now)
{
	{
		std::lock_guard lock(mutex_);
		if (closed_ || pc_ || now - created_ < kOfferDeadline)
		return;
	}
	std::fprintf(stderr, "[session %llu] no offer within deadline, closing\n",
	static_cast<unsigned long long>(id_));
	close();
}

void EchoSession::onWsMessage(const std::string &text)
{
	// B9: дешёвые проверки до parse. Лимит размера ограничивает и глубину рекурсии
	// парсера/деструктора DOM (открытый P3 по вложенности).
	if (text.size() > kMaxMessageBytes) {
		sendError("message too large");
		close();
		return;
	}
	// Грубая оценка глубины без разбора строк: скобки внутри строк дают ложный
	// плюс, но последствие — только разрыв соединения, не пропуск атаки.
	int depth = 0;
	for (char c : text) {
		if (c == '{' || c == '[') {
			if (++depth > kMaxJsonDepth) {
				sendError("JSON too deep");
				close();
				return;
			}
		} else if (c == '}' || c == ']') {
			--depth;
		}
	}
	const auto now = std::chrono::steady_clock::now();
	if (now - rateWindowStart_ >= std::chrono::seconds(1)) {
		rateWindowStart_ = now;
		messagesInWindow_ = 0;
	}
	if (++messagesInWindow_ > kMaxMessagesPerSecond) {
		sendError("message rate exceeded");
		close();
		return;
	}
	json msg;
	try {
		msg = json::parse(text);
    } catch (const std::exception &e) {
        sendError(std::string("invalid JSON: ") + e.what());
        return;
    }

    if (!msg.is_object()) {
        sendError("expected JSON object");
        return;
    }
    const auto str = [&msg](const char *key) -> std::string {
        const auto it = msg.find(key);
        return it != msg.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };

    const std::string type = str("type");
    if (type == "offer") {
        handleOffer(str("sdp"));
    } else if (type == "candidate") {
        handleCandidate(str("candidate"), str("mid"));
    }
    // Неизвестные типы игнорируются: протокол расширяется под комнаты/стримы.
}

void EchoSession::handleOffer(const std::string &sdp)
{
    std::lock_guard lock(mutex_);
    if (closed_ || pc_)
        return;

    try {
        rtc::Description offer(sdp, "offer");

        const rtc::Description::Media *video = nullptr;
        for (int i = 0; i < offer.mediaCount(); ++i) {
            auto entry = offer.media(i);
            if (auto *media = std::get_if<rtc::Description::Media *>(&entry);
                media && (*media)->type() == "video") {
                video = *media;
                break;
            }
        }
        if (!video) {
            sendError("offer has no video m-line");
            return;
        }
        videoMid_ = video->mid();

        // Answer повторяет payload types offer (включая RED/ULPFEC), чтобы клиент
        // включил FEC и сервер мог форвардить пакеты прозрачно.
        rtc::Description::Video answer(videoMid_.empty() ? "video" : videoMid_,
                                       rtc::Description::Direction::SendRecv);
        for (int pt : video->payloadTypes()) {
			const auto *map = video->rtpMap(pt);
			if (!map)
				continue;
			// RTX (RFC 4588) не реализуем: ретрансмиссия идёт тем же SSRC/seq через
			// rtc::RtcpNackResponder. RTX-карты убираем, чтобы webrtcbin не ждал
			// отдельный RTX-поток и не слал RTX-пробы (лишний трафик в эхо).
			if (map->format == "rtx")
				continue;
			rtc::Description::Media::RtpMap out(pt);
			out.format = map->format;
			out.clockRate = map->clockRate;
			out.fmtps = map->fmtps;
			// NACK возвращаем: теперь сервер отвечает на запросы ретрансмиссии
			// (отмена B5 — она была верна, пока ответа на NACK не было).
			out.rtcpFbs = map->rtcpFbs;
			answer.addRtpMap(out);

            const rtp::Codec codec = rtp::codecFromFormat(map->format);
            if (codec != rtp::Codec::Unknown)
                codecs_[pt] = codec;
            else if (map->format == "red")
                redPt_ = pt;
            else if (map->format == "ulpfec")
                ulpfecPt_ = pt;
        }
        answer.addSSRC(serverSsrc_, "grogar-echo", "grogar-echo echo-video", "echo-video");

        // STUN не нужен: у сервера публичный адрес (VPS) либо прямой доступ (WSL).
        rtc::Configuration config;
        config.portRangeBegin = kIcePortRangeBegin;
        config.portRangeEnd = kIcePortRangeEnd;
        pc_ = std::make_shared<rtc::PeerConnection>(config);

        auto weak = weak_from_this();
        pc_->onLocalDescription([weak](rtc::Description description) {
            if (auto self = weak.lock()) {
                const json msg{ { "type", "answer" }, { "sdp", std::string(description) } };
                self->sendText(msg.dump());
            }
        });
        pc_->onLocalCandidate([weak](rtc::Candidate candidate) {
            if (auto self = weak.lock()) {
                if (!self->announceIp_.empty())
                    candidate.changeAddress(self->announceIp_);
                const json msg{ { "type", "candidate" },
                                { "candidate", candidate.candidate() },
                                { "mid", candidate.mid() },
                                { "mlineIndex", 0 } };
                self->sendText(msg.dump());
            }
        });
        pc_->onStateChange([weak](rtc::PeerConnection::State state) {
            if (auto self = weak.lock()) {
                std::printf("[session %llu] PeerConnection state: %d\n",
                            static_cast<unsigned long long>(self->id_), static_cast<int>(state));
                if (state == rtc::PeerConnection::State::Failed ||
                    state == rtc::PeerConnection::State::Closed)
                    self->close();
            }
        });

        track_ = pc_->addTrack(answer);
		// NACK-ответчик: хранит отправленные RTP и ретрансмитит их по запросу
		// приёмника (тем же SSRC/seq). 1024 пакета — несколько секунд истории,
		// с запасом на RTT и джиттер. Без него потери не восстанавливались и
		// артефакты копились до следующего IDR (в логе GOP > 4096 пакетов).
		track_->chainMediaHandler(std::make_shared<rtc::RtcpNackResponder>(1024));
		track_->onOpen([weak] {
            if (auto self = weak.lock())
                std::printf("[session %llu] media track open\n",
                            static_cast<unsigned long long>(self->id_));
        });
        // Без депакетайзера onMessage отдаёт сырые RTP/RTCP после SRTP.
        track_->onMessage(
            [weak](rtc::binary data) {
                if (auto self = weak.lock())
                    self->onTrackMessage(std::move(data));
            },
            [](std::string) {});
        track_->onClosed([weak] {
            if (auto self = weak.lock())
                self->close();
        });

        // Авто-негоциация libdatachannel: remote offer → локальный answer.
        pc_->setRemoteDescription(std::move(offer));
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[session %llu] offer failed: %s\n",
                     static_cast<unsigned long long>(id_), e.what());
        sendError(std::string("offer failed: ") + e.what());
    }
}

void EchoSession::handleCandidate(const std::string &candidate, const std::string &mid)
{
    std::lock_guard lock(mutex_);
    if (!pc_ || candidate.empty())
        return;
    try {
        pc_->addRemoteCandidate(rtc::Candidate(candidate, mid.empty() ? videoMid_ : mid));
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[session %llu] candidate failed: %s\n",
                     static_cast<unsigned long long>(id_), e.what());
    }
}

void EchoSession::sendText(const std::string &text)
{
    // Сокет мог закрыться параллельно (колбэки libdatachannel идут из его потоков).
    try {
        ws_->send(text);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[session %llu] signaling send failed: %s\n",
                     static_cast<unsigned long long>(id_), e.what());
    }
}

void EchoSession::sendError(const std::string &message)
{
    const json msg{ { "type", "error" }, { "message", message } };
    sendText(msg.dump());
}

void EchoSession::close()
{
    std::shared_ptr<rtc::Track> track;
    std::shared_ptr<rtc::PeerConnection> pc;
    {
        std::lock_guard lock(mutex_);
        if (closed_)
            return;
        closed_ = true;
        track.swap(track_);
        pc.swap(pc_);
    }

    std::printf("[session %llu] closed\n", static_cast<unsigned long long>(id_));
    // libdatachannel вызывает onClosed/onStateChange(Closed) синхронно из close(),
    // а они снова зовут close() — мьютекс к этому моменту должен быть отпущен.
    if (track)
        track->close();
    if (pc)
        pc->close();
    ws_->close();
    if (onClosed_)
        onClosed_(id_);
}

void EchoSession::onTrackMessage(rtc::binary data)
{
    std::lock_guard lock(mutex_);
    if (closed_ || !track_)
        return;
    if (rtp::isRtcp(data))
        handleRtcp(data);
    else
        handleRtp(data);
}

void EchoSession::handleRtp(rtc::binary &data)
{
	const std::span<std::byte> packet(data);
	if (packet.size() < rtp::kHeaderSize)
		return;
	if (!clientSsrc_) {
		clientSsrc_ = rtp::ssrc(packet);
		// Свежий IDR в начале кэша: первый GOP может начаться не с ключевого кадра.
		requestKeyframe();
	}
	// B4: кэш нужен только подписчикам (этап 2). В эхо не копируем пакет и не
	// разбираем RED на каждом RTP; заодно уходит printf на каждый keyframe (B9).
	if (cacheGop_) {
		const uint8_t pt = rtp::payloadType(packet);
		if (pt != ulpfecPt_) {
			const rtp::PayloadBlock block = rtp::unwrapRed(pt, rtp::payload(packet), redPt_);
			bool keyframe = false;
			if (const auto it = codecs_.find(block.payloadType); it != codecs_.end())
			keyframe = rtp::isKeyframe(it->second, block.data);
			gop_.push(std::vector<std::byte>(data.begin(), data.end()), keyframe);
		}
	}
	// B4: вторая копия убрана — SSRC правится прямо в буфере колбэка (data принадлежит
	// onTrackMessage, после send он не используется). Эхо: SSRC серверный, чтобы не
	// столкнуться с отправителем.
	rtp::setSsrc(packet, serverSsrc_);
	try {
		track_->send(data.data(), data.size());
    } catch (const std::exception &e) {
        // Трек мог закрыться внутри libdatachannel до прихода колбэка onClosed;
        // закрытие сессии сделает сам колбэк, здесь только не роняем его поток.
        std::fprintf(stderr, "[session %llu] RTP send failed: %s\n",
                     static_cast<unsigned long long>(id_), e.what());
    }
}

void EchoSession::handleRtcp(const rtc::binary &data)
{
    // Составной RTCP: цепочка пакетов, длина каждого — в 32-битных словах минус один.
    size_t pos = 0;
    while (pos + 4 <= data.size()) {
        const uint8_t fmt = std::to_integer<uint8_t>(data[pos]) & 0x1F;
        const uint8_t pt = std::to_integer<uint8_t>(data[pos + 1]);
        const uint16_t words = static_cast<uint16_t>(
            (std::to_integer<uint8_t>(data[pos + 2]) << 8) |
            std::to_integer<uint8_t>(data[pos + 3]));
        const size_t length = (static_cast<size_t>(words) + 1) * 4;
        if (pos + length > data.size())
            break;
        if (pt == 206 && (fmt == 1 || fmt == 4)) // PLI / FIR
            requestKeyframe();
        pos += length;
    }
}

void EchoSession::requestKeyframe()
{
    if (!clientSsrc_ || !track_)
        return;
    const auto now = std::chrono::steady_clock::now();
    if (now - lastPli_ < kPliMinInterval)
        return;
    lastPli_ = now;

    // PLI отправителю: в эхо это тот же клиент, его исходящий SSRC.
    std::array<std::byte, 12> pli{};
    pli[0] = std::byte(0x81); // V=2, FMT=1 (PLI)
    pli[1] = std::byte(206);  // PSFB
    pli[3] = std::byte(2);    // длина: 3 слова минус один
    putBe32(pli.data() + 4, serverSsrc_);
    putBe32(pli.data() + 8, *clientSsrc_);
    try {
        track_->send(pli.data(), pli.size());
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[session %llu] PLI send failed: %s\n",
                     static_cast<unsigned long long>(id_), e.what());
    }
}
