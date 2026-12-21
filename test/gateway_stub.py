#!/usr/bin/env python3
"""
Minimal, dependency-free (Python stdlib only) WebSocket + JSON-RPC 2.0 test
server, used exclusively by the mod-llm-bridge CI integration test.

This is NOT a template for a real gateway: every reply below is a fixed,
canned string. Its only job is to prove the AzerothCore <-> gateway <->
AzerothCore round trip actually works -- connect, send, receive, reconnect --
without needing a real WoW client, a real player, or a real LLM.

Protocol exercised (matches mod-llm-bridge's four Lua primitives and
lua_scripts/llm_bridge_echo_test.lua on the AC side):
  - receives a "bot.event.chat" notification (AC's RpcEmit)
      -> replies with a "bot.say" notification (AC's RpcRegisterNotification)
  - receives an "echo.call" request (AC's RpcCall)
      -> replies with a JSON-RPC response echoing back the same params
  - sends a "game.ping" request to AC ~1s after the handshake completes
    (AC's RpcRegisterHandler) and logs AC's response
"""
import asyncio
import base64
import hashlib
import json
import struct
import sys

HOST = "127.0.0.1"
PORT = 8787
WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def log(msg: str) -> None:
    print(f"[gateway_stub] {msg}", flush=True)


async def ws_handshake(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> bool:
    request_line = await reader.readline()
    if not request_line:
        return False

    headers = {}
    while True:
        line = await reader.readline()
        if line in (b"\r\n", b""):
            break
        key, _, value = line.decode("latin1").partition(":")
        headers[key.strip().lower()] = value.strip()

    key = headers.get("sec-websocket-key")
    if not key:
        log(f"rejecting non-websocket request: {request_line!r}")
        return False

    accept = base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest()).decode()
    response = (
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        f"Sec-WebSocket-Accept: {accept}\r\n\r\n"
    )
    writer.write(response.encode())
    await writer.drain()
    return True


async def ws_read_frame(reader: asyncio.StreamReader):
    header = await reader.readexactly(2)
    b1, b2 = header[0], header[1]
    opcode = b1 & 0x0F
    masked = (b2 & 0x80) != 0
    length = b2 & 0x7F

    if length == 126:
        length = struct.unpack(">H", await reader.readexactly(2))[0]
    elif length == 127:
        length = struct.unpack(">Q", await reader.readexactly(8))[0]

    mask = await reader.readexactly(4) if masked else b""
    payload = await reader.readexactly(length)
    if masked:
        payload = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))

    return opcode, payload


def ws_build_frame(payload: bytes, opcode: int = 0x1) -> bytes:
    header = bytes([0x80 | opcode])
    length = len(payload)
    if length < 126:
        header += bytes([length])
    elif length < 65536:
        header += bytes([126]) + struct.pack(">H", length)
    else:
        header += bytes([127]) + struct.pack(">Q", length)
    return header + payload


async def send_json(writer: asyncio.StreamWriter, obj) -> None:
    data = json.dumps(obj).encode("utf-8")
    writer.write(ws_build_frame(data))
    await writer.drain()
    log(f"-> {data.decode('utf-8')}")


async def handle_client(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
    peer = writer.get_extra_info("peername")
    log(f"connection from {peer}")

    if not await ws_handshake(reader, writer):
        writer.close()
        return

    log("handshake complete")

    async def send_ping_request() -> None:
        await asyncio.sleep(1.0)
        await send_json(writer, {
            "jsonrpc": "2.0",
            "id": "stub-ping-1",
            "method": "game.ping",
            "params": {"nonce": 123},
        })

    ping_task = asyncio.create_task(send_ping_request())

    try:
        while True:
            opcode, payload = await ws_read_frame(reader)

            if opcode == 0x8:  # close
                log("peer closed connection")
                break
            if opcode != 0x1:  # only text frames carry JSON-RPC here
                continue

            text = payload.decode("utf-8", errors="replace")
            log(f"<- {text}")

            try:
                msg = json.loads(text)
            except json.JSONDecodeError:
                log(f"!! malformed JSON, ignoring: {text}")
                continue

            method = msg.get("method")
            msg_id = msg.get("id")

            if method == "bot.event.chat" and msg_id is None:
                params = msg.get("params", {})
                reply_text = "\u6536\u5230\uff1a" + str(params.get("text", ""))  # "收到：<text>"
                await send_json(writer, {
                    "jsonrpc": "2.0",
                    "method": "bot.say",
                    "params": {"botGuid": params.get("botGuid"), "text": reply_text},
                })

            elif method == "echo.call" and msg_id is not None:
                await send_json(writer, {
                    "jsonrpc": "2.0",
                    "id": msg_id,
                    "result": msg.get("params", {}),
                })

            elif "result" in msg or "error" in msg:
                log(f"== response to our own request {msg_id}: {msg}")

    except (asyncio.IncompleteReadError, ConnectionResetError):
        log("connection lost")
    finally:
        ping_task.cancel()
        writer.close()


async def main() -> None:
    server = await asyncio.start_server(handle_client, HOST, PORT)
    log(f"listening on ws://{HOST}:{PORT}")
    async with server:
        await server.serve_forever()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        sys.exit(0)
