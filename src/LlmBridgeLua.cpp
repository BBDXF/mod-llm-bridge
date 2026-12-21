#include "LlmBridgeLua.h"
#include "LlmBridgeRpc.h"

#include "LuaEngine.h"

extern "C"
{
#include "lauxlib.h"
}

#include <cstdio>

namespace
{
    // The four global functions are plain lua_CFunctions with no upvalues
    // (lua_register, same as every other ALE global function), so they need
    // a way to reach "the" bridge instance. There is exactly one
    // LlmBridgeLuaBridge for the whole module's lifetime (owned by
    // LlmBridgeWorldScript), so a module-local pointer is simplest and
    // matches the rest of the module's "no multi-instance support needed"
    // scope.
    LlmBridgeLuaBridge* g_bridge = nullptr;
}

int LlmBridge_RpcEmit(lua_State* L) { return g_bridge->DoRpcEmit(L); }
int LlmBridge_RpcCall(lua_State* L) { return g_bridge->DoRpcCall(L); }
int LlmBridge_RpcRegisterHandler(lua_State* L) { return g_bridge->DoRpcRegisterHandler(L); }
int LlmBridge_RpcRegisterNotification(lua_State* L) { return g_bridge->DoRpcRegisterNotification(L); }

LlmBridgeLuaBridge::LlmBridgeLuaBridge(LlmBridgeConnection& connection, LlmBridgeConfig const& config)
    : connection_(connection), config_(config)
{
    g_bridge = this;
}

void LlmBridgeLuaBridge::RegisterGlobals(lua_State* L)
{
    lua_register(L, "RpcEmit", &LlmBridge_RpcEmit);
    lua_register(L, "RpcCall", &LlmBridge_RpcCall);
    lua_register(L, "RpcRegisterHandler", &LlmBridge_RpcRegisterHandler);
    lua_register(L, "RpcRegisterNotification", &LlmBridge_RpcRegisterNotification);
}

void LlmBridgeLuaBridge::ForgetState()
{
    // The lua_State these refs point into is gone (or about to be); the refs
    // themselves are meaningless now, so just drop them instead of trying to
    // luaL_unref against a dead/foreign state.
    pendingCalls_.clear();
    requestHandlers_.clear();
    notificationHandlers_.clear();
}

std::string LlmBridgeLuaBridge::NextRequestId()
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "llmb-%llu", static_cast<unsigned long long>(nextRequestId_++));
    return std::string(buf);
}

// RpcEmit(method, paramsTable) -- fire-and-forget notification, game -> gateway.
int LlmBridgeLuaBridge::DoRpcEmit(lua_State* L)
{
    std::string method = ALE::CHECKVAL<std::string>(L, 1);
    nlohmann::json params = lua_istable(L, 2) ? LlmBridgeLuaToJson(L, 2) : nlohmann::json::object();

    connection_.Send(LlmBridgeMakeNotification(method, params));
    return 0;
}

// RpcCall(method, [paramsTable], callback) -- request/response, game -> gateway.
// callback is invoked on a later tick as callback(ok, resultOrError).
int LlmBridgeLuaBridge::DoRpcCall(lua_State* L)
{
    std::string method = ALE::CHECKVAL<std::string>(L, 1);

    int paramsIdx = 2;
    int callbackIdx = 2;
    nlohmann::json params = nlohmann::json::object();

    if (lua_istable(L, paramsIdx))
    {
        params = LlmBridgeLuaToJson(L, paramsIdx);
        callbackIdx = 3;
    }

    luaL_argcheck(L, lua_isfunction(L, callbackIdx), callbackIdx, "RpcCall expects a callback function");

    lua_pushvalue(L, callbackIdx);
    int funcRef = luaL_ref(L, LUA_REGISTRYINDEX);
    if (funcRef < 0)
    {
        luaL_argerror(L, callbackIdx, "unable to make a ref to function");
        return 0;
    }

    std::string id = NextRequestId();
    pendingCalls_[id] = PendingCall{funcRef, std::chrono::steady_clock::now() + std::chrono::milliseconds(config_.callTimeoutMs)};

    connection_.Send(LlmBridgeMakeRequest(id, method, params));
    return 0;
}

// RpcRegisterHandler(method, function) -- handles an inbound *request* from
// the gateway (one that expects a reply). The function's single return value
// (or nil) becomes the JSON-RPC "result" sent back; a Lua error becomes a
// JSON-RPC error response instead of crashing anything.
int LlmBridgeLuaBridge::DoRpcRegisterHandler(lua_State* L)
{
    std::string method = ALE::CHECKVAL<std::string>(L, 1);
    luaL_argcheck(L, lua_isfunction(L, 2), 2, "RpcRegisterHandler expects a function");

    auto it = requestHandlers_.find(method);
    if (it != requestHandlers_.end())
        luaL_unref(L, LUA_REGISTRYINDEX, it->second);

    lua_pushvalue(L, 2);
    requestHandlers_[method] = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

// RpcRegisterNotification(method, function) -- handles an inbound
// *notification* from the gateway (fire-and-forget; no reply is sent back
// regardless of what the function returns).
int LlmBridgeLuaBridge::DoRpcRegisterNotification(lua_State* L)
{
    std::string method = ALE::CHECKVAL<std::string>(L, 1);
    luaL_argcheck(L, lua_isfunction(L, 2), 2, "RpcRegisterNotification expects a function");

    auto it = notificationHandlers_.find(method);
    if (it != notificationHandlers_.end())
        luaL_unref(L, LUA_REGISTRYINDEX, it->second);

    lua_pushvalue(L, 2);
    notificationHandlers_[method] = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

void LlmBridgeLuaBridge::HandleFrame(lua_State* L, std::string const& frame)
{
    nlohmann::json message;
    try
    {
        message = nlohmann::json::parse(frame);
    }
    catch (nlohmann::json::parse_error const& e)
    {
        LOG_ERROR("modules.llmbridge", "[LlmBridge] dropping malformed JSON-RPC frame: {}", e.what());
        return;
    }

    if (!message.is_object())
        return;

    bool hasId = message.contains("id") && !message["id"].is_null();
    bool hasMethod = message.contains("method") && message["method"].is_string();

    if (hasMethod)
    {
        std::string method = message["method"].get<std::string>();
        nlohmann::json params = message.contains("params") ? message["params"] : nlohmann::json::object();

        if (hasId)
        {
            std::string id = message["id"].is_string() ? message["id"].get<std::string>() : message["id"].dump();
            HandleInboundRequest(L, id, method, params);
        }
        else
        {
            HandleInboundNotification(L, method, params);
        }
    }
    else if (hasId)
    {
        std::string id = message["id"].is_string() ? message["id"].get<std::string>() : message["id"].dump();
        HandleInboundResponse(L, id, message);
    }
}

void LlmBridgeLuaBridge::HandleInboundRequest(lua_State* L, std::string const& id, std::string const& method, nlohmann::json const& params)
{
    auto it = requestHandlers_.find(method);
    if (it == requestHandlers_.end())
    {
        connection_.Send(LlmBridgeMakeErrorResponse(id, -32601, "method not found: " + method));
        return;
    }

    LOCK_ALE;
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
    LlmBridgeJsonToLua(L, params);

    bool ok = ALE::GALE->ExecuteCall(1, 1);
    nlohmann::json result = ok ? LlmBridgeLuaToJson(L, -1) : nlohmann::json();
    lua_pop(L, 1); // ExecuteCall always leaves exactly `res` values on the stack, nils on failure

    if (!ok)
    {
        connection_.Send(LlmBridgeMakeErrorResponse(id, -32000, "handler error (see worldserver log)"));
        return;
    }

    connection_.Send(LlmBridgeMakeResponse(id, result));
}

void LlmBridgeLuaBridge::HandleInboundNotification(lua_State* L, std::string const& method, nlohmann::json const& params)
{
    auto it = notificationHandlers_.find(method);
    if (it == notificationHandlers_.end())
        return; // no listener registered: silently ignored, same as an unhandled ALE event

    LOCK_ALE;
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second);
    LlmBridgeJsonToLua(L, params);
    ALE::GALE->ExecuteCall(1, 0);
}

void LlmBridgeLuaBridge::HandleInboundResponse(lua_State* L, std::string const& id, nlohmann::json const& message)
{
    auto it = pendingCalls_.find(id);
    if (it == pendingCalls_.end())
        return; // already timed out, or a response to a call we never made

    int funcRef = it->second.funcRef;
    pendingCalls_.erase(it);

    LOCK_ALE;
    lua_rawgeti(L, LUA_REGISTRYINDEX, funcRef);

    if (message.contains("error"))
    {
        ALE::Push(L, false);
        LlmBridgeJsonToLua(L, message["error"]);
    }
    else
    {
        ALE::Push(L, true);
        LlmBridgeJsonToLua(L, message.contains("result") ? message["result"] : nlohmann::json());
    }

    ALE::GALE->ExecuteCall(2, 0);
    luaL_unref(L, LUA_REGISTRYINDEX, funcRef);
}

void LlmBridgeLuaBridge::SweepTimeouts(lua_State* L)
{
    auto now = std::chrono::steady_clock::now();

    for (auto it = pendingCalls_.begin(); it != pendingCalls_.end();)
    {
        if (it->second.deadline > now)
        {
            ++it;
            continue;
        }

        int funcRef = it->second.funcRef;
        it = pendingCalls_.erase(it);

        LOCK_ALE;
        lua_rawgeti(L, LUA_REGISTRYINDEX, funcRef);
        ALE::Push(L, false);
        ALE::Push(L, "timeout");
        ALE::GALE->ExecuteCall(2, 0);
        luaL_unref(L, LUA_REGISTRYINDEX, funcRef);
    }
}
