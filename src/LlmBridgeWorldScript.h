#ifndef LLM_BRIDGE_WORLD_SCRIPT_H
#define LLM_BRIDGE_WORLD_SCRIPT_H

#include "LlmBridgeConfig.h"
#include "LlmBridgeConnection.h"
#include "LlmBridgeLua.h"
#include "ScriptMgr.h"

#include <memory>

// Entry point hooked into AzerothCore's ScriptMgr. Drives the whole module
// from four world hooks:
//   - OnBeforeConfigLoad(false): read config, create the connection + Lua
//     bridge (once; not re-created on `.reload config`).
//   - OnAfterConfigLoad(false): register the four globals into mod-ale's
//     lua_State. This MUST happen here and not only lazily in OnUpdate:
//     ALE's RunScripts() (which executes every *.lua file's top-level code,
//     including top-level RpcRegisterHandler/RpcRegisterNotification calls)
//     runs during OnBeforeWorldInitialized, which is strictly before the
//     first OnUpdate tick ever fires. OnBeforeConfigLoad/OnAfterConfigLoad
//     are each called on *every* registered WorldScript as a full pass
//     before the next pass starts (core World.cpp), so by the time our
//     OnAfterConfigLoad runs, mod-ale's own OnBeforeConfigLoad (which creates
//     the lua_State) is guaranteed to have already run too -- regardless of
//     which of the two modules happens to be registered first.
//   - OnUpdate(diff): once per tick,
//       1. detect whether mod-ale's lua_State was swapped out from under us
//          (ReloadALE()/`.reload ale`, which does NOT go through the
//          config-load hooks at all) and re-register the four globals,
//       2. drain inbound WebSocket frames and dispatch them,
//       3. time out RpcCall()s that never got a response.
class LlmBridgeWorldScript : public WorldScript
{
public:
    LlmBridgeWorldScript();

    void OnBeforeConfigLoad(bool reload) override;
    void OnAfterConfigLoad(bool reload) override;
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
