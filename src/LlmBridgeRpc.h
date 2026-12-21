#ifndef LLM_BRIDGE_RPC_H
#define LLM_BRIDGE_RPC_H

#include "libs/json.hpp"

extern "C"
{
#include "lua.h"
}

// Lua <-> JSON value conversion. Tables are treated as JSON arrays when they
// have no non-integer keys and the integer keys are a dense 1..N run;
// anything else (including empty tables) becomes a JSON object.
nlohmann::json LlmBridgeLuaToJson(lua_State* L, int idx);
void LlmBridgeJsonToLua(lua_State* L, nlohmann::json const& value);

// JSON-RPC 2.0 envelope helpers. `id` is a plain string because the gateway
// side and the game side don't need to agree on numeric-vs-string id's; it
// keeps the encode/decode code simple.
std::string LlmBridgeMakeNotification(std::string const& method, nlohmann::json const& params);
std::string LlmBridgeMakeRequest(std::string const& id, std::string const& method, nlohmann::json const& params);
std::string LlmBridgeMakeResponse(std::string const& id, nlohmann::json const& result);
std::string LlmBridgeMakeErrorResponse(std::string const& id, int code, std::string const& message);

#endif // LLM_BRIDGE_RPC_H
