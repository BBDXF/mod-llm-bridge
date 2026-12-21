/*
 * mod-llm-bridge
 *
 * Generic, protocol-only WebSocket + JSON-RPC 2.0 bridge between AzerothCore's
 * Lua engine (azerothcore/mod-ale) and an external "gateway" process.
 *
 * This module deliberately knows NOTHING about bots, chat, or any game-specific
 * behaviour. It only exposes four primitives to Lua:
 *
 *   RpcEmit(method, paramsTable)                        -- fire-and-forget: game -> gateway
 *   RpcCall(method, [paramsTable], callback)             -- request/response: game -> gateway
 *   RpcRegisterHandler(method, function)                 -- handle request: gateway -> game (expects a reply)
 *   RpcRegisterNotification(method, function)            -- handle notification: gateway -> game (no reply)
 *
 * All actual events/actions/fields are defined entirely in ALE Lua scripts that
 * call these primitives; this module never needs to be touched (or recompiled)
 * again once it works.
 *
 * Design rationale (see research notes for exact file/line references):
 *   - mod-ale has no "plugin" API for extra global Lua functions, but exposes
 *     ALE::GALE / ALE::GALE->L / LOCK_ALE / ALE::CHECKVAL / ALE::Push as public
 *     members (LuaEngine.h), and every static module's src/ directory is added
 *     to a single shared include path for the combined `modules` static library
 *     target (core modules/CMakeLists.txt, CollectIncludeDirectories). So this
 *     module can #include "LuaEngine.h" directly and call lua_register() on the
 *     same lua_State ALE itself uses.
 *   - mod-ale's own HttpManager (src/LuaEngine/HttpManager.*) is the in-tree
 *     template this module's threading model copies: a background worker
 *     thread + a mutex-guarded inbound queue (plain std::deque; not
 *     rigtorp::SPSCQueue, specifically to avoid vendoring a second copy of a
 *     header mod-ale already vendors under the same shared include path,
 *     see LlmBridgeConnection.h) drained once per tick from
 *     WorldScript::OnUpdate, with Lua callbacks stored as registry refs
 *     (luaL_ref/luaL_unref).
 *   - `ReloadALE()` swaps out the entire lua_State (LuaEngine.cpp OpenLua/CloseLua),
 *     which invalidates every registry ref this module is holding. WorldScript
 *     detects the lua_State* pointer changing on each tick and re-registers the
 *     four global functions and clears all pending call / handler tables.
 */

#include "LlmBridgeWorldScript.h"

void Addmod_llm_bridgeScripts()
{
    new LlmBridgeWorldScript();
}
