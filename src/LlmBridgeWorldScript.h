#ifndef LLM_BRIDGE_WORLD_SCRIPT_H
#define LLM_BRIDGE_WORLD_SCRIPT_H

#include "LlmBridgeConfig.h"
#include "LlmBridgeConnection.h"
#include "LlmBridgeLua.h"
#include "ScriptMgr.h"

#include <memory>

// Entry point hooked into AzerothCore's ScriptMgr. Drives the whole module
// from two world hooks:
//   - OnBeforeConfigLoad(false): read config, create the connection + Lua
//     bridge (once; not re-created on `.reload config`).
//   - OnUpdate(diff): once per tick,
//       1. detect whether mod-ale's lua_State was swapped out from under us
//          (ReloadALE()/`.reload ale`) and re-register the four globals,
//       2. drain inbound WebSocket frames and dispatch them,
//       3. time out RpcCall()s that never got a response.
class LlmBridgeWorldScript : public WorldScript
{
public:
    LlmBridgeWorldScript();

    void OnBeforeConfigLoad(bool reload) override;
    void OnUpdate(uint32 diff) override;
    void OnShutdown() override;

private:
    void EnsureLuaRegistered();

    LlmBridgeConfig config_;
    std::unique_ptr<LlmBridgeConnection> connection_;
    std::unique_ptr<LlmBridgeLuaBridge> luaBridge_;

    // Last lua_State* we registered our four globals into; used to detect
    // ReloadALE() swapping mod-ale's lua_State for a new one.
    void* lastRegisteredState_ = nullptr;
};

#endif // LLM_BRIDGE_WORLD_SCRIPT_H
