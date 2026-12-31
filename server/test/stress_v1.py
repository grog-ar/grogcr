import asyncio, json, sys, websockets

# Стресс жизненного цикла PC (B7/B25): N сессий с синтетическим offer, каждая
# вторая — обрыв WS сразу после offer. Медиа нет (DTLS-клиента нет) — гоняем
# сигналинг/создание/закрытие PC. Критерий: после N сессий свежая получает
# answer за 10 с (дедлок = таймаут). Запускать и в Debug+ASan, и в Release.
URL = sys.argv[1] if len(sys.argv) > 1 else "ws://spiel.crabdance.com:8000"
N = int(sys.argv[2]) if len(sys.argv) > 2 else 50

FP = ":".join(["AB"] * 32)
OFFER = (
    "v=0\r\n"
    "o=- 1 1 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "a=group:BUNDLE 0\r\n"
    "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
    "c=IN IP4 0.0.0.0\r\n"
    "a=rtcp-mux\r\n"
    "a=ice-ufrag:stst\r\n"
    "a=ice-pwd:stressstressstressstress\r\n"
    "a=ice-options:trickle\r\n"
    f"a=fingerprint:sha-256 {FP}\r\n"
    "a=setup:actpass\r\n"
    "a=mid:0\r\n"
    "a=sendrecv\r\n"
    "a=rtpmap:96 H264/90000\r\n"
    "a=fmtp:96 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
    "a=rtcp-fb:96 nack\r\n"
    "a=rtcp-fb:96 nack pli\r\n"
    "a=ssrc:12345 cname:stress\r\n"
)

async def one(abrupt):
    async with websockets.connect(URL) as ws:
        await ws.send(json.dumps({"type": "offer", "sdp": OFFER}))
        if abrupt:
            return  # обрыв сразу после offer: закрытие WS при живом/строящемся PC
        while True:  # answer может идти после служебных кадров — читаем до него
            msg = json.loads(await asyncio.wait_for(ws.recv(), 10))
            if msg.get("type") == "answer":
                return
            if msg.get("type") == "error":
                raise RuntimeError(f"error от сервера: {msg}")

async def main():
    try:
        for i in range(N):
            await one(abrupt=(i % 2 == 1))
            if (i + 1) % 10 == 0:
                print(f"{i + 1}/{N}")
        await one(abrupt=False)  # контроль живости: сервер не в дедлоке
    except (asyncio.TimeoutError, TimeoutError):
        print("stress: ПЛОХО — сервер перестал отвечать (дедлок?)")
        sys.exit(1)
    print(f"stress: OK — {N} сессий, сервер отвечает")

asyncio.run(main())