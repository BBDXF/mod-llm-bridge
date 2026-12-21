# mod-llm-bridge

A minimal, **protocol-only** AzerothCore module that gives `azerothcore/mod-ale`
Lua scripts a persistent WebSocket connection to an external "gateway"
process, carrying JSON-RPC 2.0 messages.

This module is intentionally dumb. It does not know what a "bot" is, what
"chat" means, or anything about game logic. It only exposes four global Lua
functions:

| Function | Direction | Expects a reply? |
|---|---|---|
| `RpcEmit(method, paramsTable)` | game → gateway | no (JSON-RPC notification) |
| `RpcCall(method, [paramsTable], callback)` | game → gateway | yes, async (`callback(ok, resultOrError)` on a later tick) |
| `RpcRegisterHandler(method, function)` | gateway → game | yes (the function's return value becomes the JSON-RPC result) |
| `RpcRegisterNotification(method, function)` | gateway → game | no |

Everything else — which events get emitted, which methods get registered,
what their payloads look like — lives entirely in ALE Lua scripts (hot
reloadable via `.reload ale`, no recompilation of this module required).

## Example (ALE Lua)

```lua
-- push an event to the gateway whenever any player whispers a tracked bot
RegisterPlayerEvent(PLAYER_EVENT_ON_WHISPER, function(event, player, msg, lang, receiver)
    RpcEmit("bot.event.chat", { botGuid = receiver:GetGUIDLow(), from = player:GetName(), text = msg })
end)

-- let the gateway make a bot say something
RpcRegisterNotification("bot.say", function(args)
    local bot = GetPlayerByGUID(args.botGuid)
    if bot then bot:SendBroadcastMessage(args.text) end
end)

-- an example of the game asking the gateway something and waiting on the answer
RpcCall("llm.ask", { prompt = "hello" }, function(ok, result)
    if ok then print(result.reply) else print("RpcCall failed: " .. tostring(result)) end
end)
```

## Configuration

See `conf/mod_llm_bridge.conf.dist`. Disabled by default
(`LlmBridge.Enabled = 0`); gateway host/port/path changes require a
worldserver restart (not picked up by `.reload config`).

## Design notes / scope boundaries

- Transport is a single always-on `ws://` (plain TCP) connection with
  exponential-backoff reconnection. `wss://` (TLS) is a deliberate
  out-of-scope follow-up, not a missing feature oversight.
- Threading model mirrors mod-ale's own `HttpManager`: one background thread
  drives a `boost::asio::io_context` (connect/read/write), and a lock-free
  `rigtorp::SPSCQueue` hands inbound frames to the main/world thread, drained
  once per tick from `WorldScript::OnUpdate`. All Lua calls happen on the main
  thread; the background thread never touches the `lua_State`.
- `.reload ale` (or any `ReloadALE()`) swaps out mod-ale's entire `lua_State`.
  `LlmBridgeWorldScript::OnUpdate` detects the `lua_State*` pointer changing
  and re-registers the four globals, discarding any pending `RpcCall`
  callbacks / `RpcRegisterHandler`/`RpcRegisterNotification` tables that
  pointed into the old state.
- Depends only on things the core already provides: Boost.Asio/Beast
  (already a required dependency, just unused for websockets so far) for
  networking, and two small vendored single-header libraries in `src/libs/`
  (`nlohmann/json`, and a private copy of `rigtorp::SPSCQueue`, the same
  lock-free queue mod-ale itself vendors for `HttpManager`). No module
  CMakeLists.txt is needed — this follows the modern AzerothCore module
  convention (`src/LlmBridge_loader.cpp` defines `Addmod_llm_bridgeScripts()`
  and the core's `modules/CMakeLists.txt` auto-collects everything else).
