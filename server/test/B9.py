import asyncio, json, websockets
URL = "ws://spiel.crabdance.com:8000"

# Критерий: сервер прислал error с нужным текстом И закрыл соединение.
# Один recv() недостаточен: он вернёт error-JSON успешно, закрытие придёт следом.
async def probe(name, action, expected, timeout=15):
    got = None      # текст error — доказательство, какой именно лимит сработал
    closed = None
    try:
        async with websockets.connect(URL) as ws:
            try:
                await action(ws)
            except websockets.ConnectionClosed as e:
                closed = f"{type(e).__name__}({e.code})"
            while True:                     # вычитываем до закрытия сервером
                raw = await asyncio.wait_for(ws.recv(), timeout)
                try:
                    msg = json.loads(raw)
                except ValueError:
                    continue
                if isinstance(msg, dict) and msg.get("type") == "error":
                    got = msg.get("message")
    except websockets.ConnectionClosed as e:
        closed = f"{type(e).__name__}({e.code})"
    except (TimeoutError, asyncio.TimeoutError):
        print(f"{name}: НЕ закрыто за {timeout} с — ПЛОХО (error={got!r})")
        return
    except Exception as e:
        print(f"{name}: {type(e).__name__}: {e}")
        return
    ok = closed and got == expected
    print(f"{name}: {'OK' if ok else 'ПРОВЕРИТЬ'} | закрытие={closed} | "
          f"error={got!r} (ожидали {expected!r})")

async def flood(ws):
    for _ in range(200):
        await ws.send("{}")
async def depth_bypass(ws):
    # B47-репро (AGENTS «Как проверять»): строка из '}' маскировала вложенность
    # грубым счётчиком. Валидный JSON ≤16 КиБ, реальная глубина 40 — сервер обязан
    # прислать error и закрыть. На СТАРОМ сервере проба печатает «ПЛОХО» = обход.
    payload = '{"s":"' + "}" * 6000 + '","a":' + "[" * 40 + "0" + "]" * 40 + "}"
    assert len(payload) <= 16 * 1024
    await ws.send(payload)
async def main():
    await probe("idle", lambda ws: asyncio.sleep(0), None)  # ~10 с, error не шлётся
    await probe("size", lambda ws: ws.send("x" * 100_000), "message too large")
    await probe("rate", flood, "message rate exceeded")
    await probe("depth", depth_bypass, "JSON too deep")
asyncio.run(main())