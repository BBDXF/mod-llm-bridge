--[[
    CI-only smoke test for mod-llm-bridge (stage 2 of the Wow_LLM_AC_BOT plan).

    Proves the full AzerothCore <-> gateway <-> AzerothCore round trip works
    end to end, without needing a real WoW client, a real player, or a real
    LLM: test/gateway_stub.py on the other end only ever gives fixed, canned
    replies. This file is NOT an example of real bot behaviour -- see
    README.md for that.

    Every step below prints a distinctive, grep-able "[LlmBridgeTest] ..."
    line to Server.log, which is what the CI job asserts on.

    Round trip exercised:
      1. RpcEmit                   -- AC -> gateway, fire-and-forget event
      2. RpcRegisterNotification   -- gateway -> AC, fire-and-forget command
         (gateway_stub.py replies to our RpcEmit with one of these)
      3. RpcCall + its callback    -- AC -> gateway request, async response
      4. RpcRegisterHandler        -- gateway -> AC request, AC replies with
         a result (gateway_stub.py sends one of these on its own, ~1s after
         connecting)
]]

-- (2) and (4) are registered at the top level, which only works because
-- LlmBridgeWorldScript registers RpcEmit/RpcCall/RpcRegisterHandler/
-- RpcRegisterNotification in OnAfterConfigLoad -- guaranteed to run before
-- ALE's RunScripts() executes this very file. See LlmBridgeWorldScript.h.

RpcRegisterNotification("bot.say", function(args)
    print("[LlmBridgeTest] NOTIFICATION bot.say received: text=" .. tostring(args.text) .. " botGuid=" .. tostring(args.botGuid))
end)

RpcRegisterHandler("game.ping", function(args)
    print("[LlmBridgeTest] REQUEST game.ping received: nonce=" .. tostring(args.nonce))
    return { pong = true, nonce = args.nonce }
end)

local sentTestMessages = false

-- (1) and (3) only make sense once, and only after the world has actually
-- finished starting up (so the connection has had a chance to reach the
-- gateway); WORLD_EVENT_ON_UPDATE is the simplest "run this once, later"
-- hook available from Lua.
RegisterServerEvent(13, function(event, diff) -- WORLD_EVENT_ON_UPDATE
    if sentTestMessages then
        return
    end
    sentTestMessages = true

    print("[LlmBridgeTest] sending RpcEmit(bot.event.chat)")
    RpcEmit("bot.event.chat", { botGuid = 1, from = "CI", text = "hello from server" })

    print("[LlmBridgeTest] sending RpcCall(echo.call)")
    RpcCall("echo.call", { value = 42 }, function(ok, result)
        if ok then
            print("[LlmBridgeTest] RpcCall echo.call ok: echoedValue=" .. tostring(result.value))
        else
            print("[LlmBridgeTest] RpcCall echo.call FAILED: " .. tostring(result))
        end
    end)
end)
