#ifndef LLM_BRIDGE_LUA_H
#define LLM_BRIDGE_LUA_H

#include "LlmBridgeConfig.h"
#include "LlmBridgeConnection.h"
#include "libs/json.hpp"

extern "C"
{
#include "lua.h"
}

#include <chrono>
#include <string>
#include <unordered_map>

// Owns everything that is specific to "the current lua_State": the four
// global functions registered into it, the registry refs for pending
// RpcCall() callbacks, and the method -> handler ref tables for
// RpcRegisterHandler()/RpcRegisterNotification(). None of this is tied to any
// particular game concept; what "chat.event" or "bot.say" mean is entirely up
// to the Lua scripts on the other side of RpcRegisterHandler/Notification.
//
// Lifecycle: there is exactly one instance for the whole module's lifetime
// (owned by LlmBridgeWorldScript). ReloadALE() swaps mod-ale's lua_State for
// a brand new one, which invalidates every registry ref this class is
// holding; the owner must call ForgetState() right before that happens (or
// as soon as it notices the lua_State* pointer changed) and then
// RegisterGlobals() again on the new state.
class LlmBridgeLuaBridge
{
public:
    LlmBridgeLuaBridge(LlmBridgeConnection& connection, LlmBridgeConfig const& config);

    void RegisterGlobals(lua_State* L);
    void HandleFrame(lua_State* L, std::string const& frame);
    void SweepTimeouts(lua_State* L);
    void ForgetState();

private:
    friend int LlmBridge_RpcEmit(lua_State* L);
    friend int LlmBridge_RpcCall(lua_State* L);
    friend int LlmBridge_RpcRegisterHandler(lua_State* L);
    friend int LlmBridge_RpcRegisterNotification(lua_State* L);

    int DoRpcEmit(lua_State* L);
    int DoRpcCall(lua_State* L);
    int DoRpcRegisterHandler(lua_State* L);
    int DoRpcRegisterNotification(lua_State* L);

    void HandleInboundRequest(lua_State* L, std::string const& id, std::string const& method, nlohmann::json const& params);
    void HandleInboundNotification(lua_State* L, std::string const& method, nlohmann::json const& params);
    void HandleInboundResponse(lua_State* L, std::string const& id, nlohmann::json const& message);

    std::string NextRequestId();

    struct PendingCall
    {
        int funcRef;
        std::chrono::steady_clock::time_point deadline;
    };

    LlmBridgeConnection& connection_;
    LlmBridgeConfig const& config_;
    uint64_t nextRequestId_ = 1;

    std::unordered_map<std::string, PendingCall> pendingCalls_;
    std::unordered_map<std::string, int> requestHandlers_;
    std::unordered_map<std::string, int> notificationHandlers_;
};

#endif // LLM_BRIDGE_LUA_H
