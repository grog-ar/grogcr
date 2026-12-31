#include "EchoSession.h"
#include "JsonGuard.h"
#include "RetireQueue.h"
#include <nlohmann/json.hpp>
#include <rtc/rtcpnackresponder.hpp>

#include <algorithm>
#include <array>
#include <cctype>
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

// B16: encoding-name в SDP регистронезависим; webrtcbin присылает "RED"/"ULPFEC".
std::string toLower(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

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

// B25: сессия может уничтожаться на потоке библиотеки (erase из onClosed_ вне
// снапшота главного цикла). После close() pc_/track_ пусты; если нет — в очередь.
// ws_ тоже: ~WebSocket на потоке библиотеки — тот же класс риска.
EchoSession::~EchoSession()
{
    retire::push(std::move(track_));
    retire::push(std::move(pc_));
    retire::push(std::move(ws_));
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

// S-5: дельта медиасчётчиков раз в 2 с. Печать вне mutex_ (инвариант).
// Пустые интервалы не печатаем — лог не засоряется idle-сессиями.
void EchoSession::logStatsIfDue(std::chrono::steady_clock::time_point now)
{
    if (now - lastStatsLog_ < std::chrono::seconds(2))
        return;
    MediaStats::Snapshot s;
    {
        std::lock_guard lock(mutex_);
        if (closed_)
            return;
        s = stats_.snapshot();
        stats_.reset();
        lastStatsLog_ = now;
    }
    if (s.rtpIn == 0 && s.nackSeqs == 0)
        return;
    // S-9: loss — не пришло вообще; holes = loss + late; burst — макс. серия.
    std::printf("[session %llu] media 2s: in=%llu out=%llu loss=%llu holes=%llu "
                "late=%llu burst=%u series=%llu dup=%llu foreign=%llu(first=%u) | "
                "NACK: seq=%llu hit=%llu miss=%llu | PLI=%llu\n",
                static_cast<unsigned long long>(id_),
                static_cast<unsigned long long>(s.rtpIn),
                static_cast<unsigned long long>(s.rtpOut),
                static_cast<unsigned long long>(s.gaps),
                static_cast<unsigned long long>(s.holes),
                static_cast<unsigned long long>(s.late),
                static_cast<unsigned>(s.maxBurst),
                static_cast<unsigned long long>(s.gapRuns),
                static_cast<unsigned long long>(s.dups),
                static_cast<unsigned long long>(s.foreign),
                static_cast<unsigned>(s.firstForeign),
                static_cast<unsigned long long>(s.nackSeqs),
                static_cast<unsigned long long>(s.nackHit),
                static_cast<unsigned long long>(s.nackMiss),
                static_cast<unsigned long long>(s.pliSent));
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
	// B47: точная глубина через SAX — скобки внутри строк не считаются.
	// Грубый счётчик обходился закрывающими скобками в строках (ложный МИНУС).
	// Порядок B9 сохранён: size → depth → rate → parse; текст ошибки тот же.
	if (jsonguard::depthExceeded(text, kMaxJsonDepth)) {
		sendError("JSON too deep");
		close();
		return;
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
        // B26: mlineIndex опционален (совместимость со старыми клиентами);
        // если присутствует — обязан быть целым числом.
        std::optional<int> mlineIndex;
        if (const auto it = msg.find("mlineIndex"); it != msg.end() && !it->is_null()) {
            if (!it->is_number_integer()) {
                sendError("invalid mlineIndex");
                return;
            }
            mlineIndex = it->get<int>();
        }
        handleCandidate(str("candidate"), str("mid"), mlineIndex);
    }
    // Неизвестные типы игнорируются: протокол расширяется под комнаты/стримы.
}

void EchoSession::handleOffer(const std::string &sdp)
{
    {
        std::lock_guard lock(mutex_);
        if (closed_ || pc_)
            return;
    }

    // B7: построение PC и setRemoteDescription — ВНЕ mutex_. Синхронный
    // onStateChange(Failed/Closed) из libdatachannel зовёт close(), который берёт
    // тот же лок — под локом был дедлок. Поля сессии (videoMid_, codecs_, …) до
    // публикации трогает только WS-поток; медиапоток гейтится track_ под локом.
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::Track> track;
    try {
        rtc::Description offer(sdp, "offer");

        const rtc::Description::Media *video = nullptr;
        for (int i = 0; i < offer.mediaCount(); ++i) {
            auto entry = offer.media(i);
            if (auto *media = std::get_if<rtc::Description::Media *>(&entry);
                media && (*media)->type() == "video") {
                video = *media;
                videoMLineIndex_ = i; // B26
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
            // B16: сравниваем в нижнем регистре; в answer формат отдаём как в offer.
            const std::string format = toLower(map->format);
            if (format == "rtx")
                continue;
            rtc::Description::Media::RtpMap out(pt);
            out.format = map->format;
            out.clockRate = map->clockRate;
            out.fmtps = map->fmtps;
            // NACK возвращаем: теперь сервер отвечает на запросы ретрансмиссии
            // (отмена B5 — она была верна, пока ответа на NACK не было).
            out.rtcpFbs = map->rtcpFbs;
            answer.addRtpMap(out);

            const rtp::Codec codec = rtp::codecFromFormat(format);
            if (codec != rtp::Codec::Unknown)
                codecs_[pt] = codec;
            else if (format == "red")
                redPt_ = pt;
            else if (format == "ulpfec")
                ulpfecPt_ = pt;
        }
        // B17: исключаем коллизию с исходящими SSRC клиента, объявленными в offer
        // (a=ssrc). Реролл ДО addSSRC — в answer уйдёт уже неконфликтный SSRC.
        const auto offerSsrcs = video->getSSRCs();
        if (std::find(offerSsrcs.begin(), offerSsrcs.end(), serverSsrc_) != offerSsrcs.end()) {
            std::random_device rd;
            do {
                serverSsrc_ = rd();
            } while (serverSsrc_ == 0 ||
                     std::find(offerSsrcs.begin(), offerSsrcs.end(), serverSsrc_) !=
                         offerSsrcs.end());
        }
        answer.addSSRC(serverSsrc_, "grogar-echo", "grogar-echo echo-video", "echo-video");

        // STUN не нужен: у сервера публичный адрес (VPS) либо прямой доступ (WSL).
        rtc::Configuration config;
        config.portRangeBegin = kIcePortRangeBegin;
        config.portRangeEnd = kIcePortRangeEnd;
        pc = std::make_shared<rtc::PeerConnection>(config);

        auto weak = weak_from_this();
        pc->onLocalDescription([weak](rtc::Description description) {
            if (auto self = weak.lock()) {
                const json msg{ { "type", "answer" }, { "sdp", std::string(description) } };
                self->sendText(msg.dump());
            }
        });
        pc->onLocalCandidate([weak](rtc::Candidate candidate) {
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
        pc->onStateChange([weak](rtc::PeerConnection::State state) {
            if (auto self = weak.lock()) {
                std::printf("[session %llu] PeerConnection state: %d\n",
                            static_cast<unsigned long long>(self->id_), static_cast<int>(state));
                if (state == rtc::PeerConnection::State::Failed ||
                    state == rtc::PeerConnection::State::Closed)
                    self->close();
            }
        });

        track = pc->addTrack(answer);
        // NACK-ответчик: хранит отправленные RTP и ретрансмитит их по запросу
        // приёмника (тем же SSRC/seq). 1024 пакета — несколько секунд истории,
        // с запасом на RTT и джиттер. Без него потери не восстанавливались и
        // артефакты копились до следующего IDR (в логе GOP > 4096 пакетов).
        track->chainMediaHandler(std::make_shared<rtc::RtcpNackResponder>(1024));
        track->onOpen([weak] {
            if (auto self = weak.lock())
                std::printf("[session %llu] media track open\n",
                            static_cast<unsigned long long>(self->id_));
        });
        // Без депакетайзера onMessage отдаёт сырые RTP/RTCP после SRTP.
        track->onMessage(
            [weak](rtc::binary data) {
                if (auto self = weak.lock())
                    self->onTrackMessage(std::move(data));
            },
            [](std::string) {});
        track->onClosed([weak] {
            if (auto self = weak.lock())
                self->close();
        });

        // Авто-негоциация libdatachannel: remote offer → локальный answer.
        pc->setRemoteDescription(std::move(offer));
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[session %llu] offer failed: %s\n",
                     static_cast<unsigned long long>(id_), e.what());
        sendError(std::string("offer failed: ") + e.what());
        // B25: локальные PC/Track не публикуем и не роняем на WS-потоке.
        retire::push(std::move(track));
        retire::push(std::move(pc));
        return;
    }

    // B7: публикация под локом с повторной проверкой — close() мог пройти,
    // пока PC собирался вне лока (обрыв WS, дедлайн offer, синхронный Failed).
    bool published = false;
    {
        std::lock_guard lock(mutex_);
        if (!closed_) {
            pc_ = std::move(pc);
            track_ = std::move(track);
            published = true;
        }
    }
    if (!published) {
        if (track)
            track->close();
        if (pc)
            pc->close();
        retire::push(std::move(track));
        retire::push(std::move(pc));
    }
}

void EchoSession::handleCandidate(const std::string &candidate, const std::string &mid,
                                  std::optional<int> mlineIndex)
{
    std::shared_ptr<rtc::PeerConnection> pc;
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !pc_ || candidate.empty())
            return;
        // B26: единственный видеотрек живёт на videoMLineIndex_; чужой индекс —
        // мусор (сканер/битый клиент), игнорируем с логом, соединение не рвём.
        if (mlineIndex && *mlineIndex != videoMLineIndex_) {
            std::fprintf(stderr, "[session %llu] candidate mlineIndex %d != video %d, ignored\n",
                         static_cast<unsigned long long>(id_), *mlineIndex, videoMLineIndex_);
            return;
        }
        pc = pc_; // сильная ссылка на время вызова вне лока
    }
    // B7: addRemoteCandidate вне mutex_ — синхронные колбэки не упрутся в лок.
    // videoMid_ читается без лока: писатель — handleOffer, тот же WS-поток.
    try {
        pc->addRemoteCandidate(rtc::Candidate(candidate, mid.empty() ? videoMid_ : mid));
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[session %llu] candidate failed: %s\n",
                     static_cast<unsigned long long>(id_), e.what());
    }
    // B25: не гарантируем, что эта ссылка не последняя (close() мог отставиться
    // в очередь, а дренаж — пройти) — умирает тоже через очередь.
    retire::push(std::move(pc));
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
    // B25: последние ссылки на PC/Track могли бы умереть здесь, на потоке
    // библиотеки — передаём в очередь (дренаж в главном цикле). Track раньше PC.
    // ws_ НЕ выносим: sendText зовётся из in-flight колбэков без лока.
    retire::push(std::move(track));
    retire::push(std::move(pc));
    if (onClosed_)
        onClosed_(id_);
}

void EchoSession::onTrackMessage(rtc::binary data)
{
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !track_)
            return;
        if (rtp::isRtcp(data))
            handleRtcp(data);
        else
            handleRtp(data);
        if (!ssrcCollision_)
            return;
    }
    // B17: закрытие строго вне mutex_ (инвариант close()).
    close();
}

void EchoSession::handleRtp(rtc::binary &data)
{
	const std::span<std::byte> packet(data);
	if (packet.size() < rtp::kHeaderSize)
		return;
	stats_.onRtpIn(rtp::sequenceNumber(packet), rtp::ssrc(packet)); // S-5, S-9
	if (!clientSsrc_) {
		// B17: бэкстоп к рероллу в handleOffer — SSRC мог быть не объявлен в offer.
		// Коллизия ломает эхо; close() под mutex_ нельзя — флаг, закроет onTrackMessage.
		if (rtp::ssrc(packet) == serverSsrc_) {
			std::fprintf(stderr, "[session %llu] client SSRC collides with server SSRC\n",
			             static_cast<unsigned long long>(id_));
			ssrcCollision_ = true;
			return;
		}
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
		stats_.onRtpOut(); // S-5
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
        // S-5: NACK (PT=205, FMT=1). Заголовок 12 байт, далее FCI по 4 байта.
        if (pt == 205 && fmt == 1 && length >= 16) {
            const auto be16 = [&data](size_t off) {
                return static_cast<uint16_t>((std::to_integer<uint8_t>(data[off]) << 8) |
                                             std::to_integer<uint8_t>(data[off + 1]));
            };
            for (size_t off = pos + 12; off + 4 <= pos + length; off += 4)
                stats_.onNackField(be16(off), be16(off + 2));
        }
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
    stats_.onPliSent(); // S-5
	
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
