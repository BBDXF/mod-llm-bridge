#include "LlmBridgeWorldScript.h"

#include "Log.h"
#include "LuaEngine.h"

LlmBridgeWorldScript::LlmBridgeWorldScript()
    : WorldScript("LlmBridgeWorldScript", {
          WORLDHOOK_ON_BEFORE_CONFIG_LOAD,
          WORLDHOOK_ON_AFTER_CONFIG_LOAD,
          WORLDHOOK_ON_UPDATE,
          WORLDHOOK_ON_SHUTDOWN
      })
{
}

void LlmBridgeWorldScript::OnBeforeConfigLoad(bool reload)
{
    if (reload)
        return; // gateway host/port etc. intentionally require a worldserver restart, not `.reload config`

    config_ = LlmBridgeConfig::Load();

    if (!config_.enabled)
    {
        LOG_INFO("modules.llmbridge", "[LlmBridge] disabled (LlmBridge.Enabled = 0)");
        return;
    }

    connection_ = std::make_unique<LlmBridgeConnection>(config_);
    luaBridge_ = std::make_unique<LlmBridgeLuaBridge>(*connection_, config_);
    connection_->Start();

    LOG_INFO("modules.llmbridge", "[LlmBridge] starting, gateway = ws://{}:{}{}", config_.gatewayHost, config_.gatewayPort, config_.gatewayPath);
}

void LlmBridgeWorldScript::OnAfterConfigLoad(bool reload)
{
    if (reload || !connection_ || !luaBridge_)
        return;

    // Guaranteed to run after every WorldScript's OnBeforeConfigLoad has
    // completed, in particular after mod-ale's own (which creates the
    // lua_State) -- see the ordering note on the class declaration. This is
    // what lets Lua scripts call RpcRegisterHandler/RpcRegisterNotification
    // at their top level, since ALE::RunScripts() runs later still (during
    // OnBeforeWorldInitialized).
    EnsureLuaRegistered();
}

void LlmBridgeWorldScript::EnsureLuaRegistered()
{
    if (!ALE::GALE || !ALE::GALE->HasLuaState())
        return;

    void* currentState = static_cast<void*>(ALE::GALE->L);
    if (currentState == lastRegisteredState_)
        return;

    // Either the very first registration, or `.reload ale` swapped the
    // lua_State out from under us: every registry ref we were holding
    // (pending RpcCall callbacks, RpcRegisterHandler/Notification tables)
    // pointed into the old, now-gone state, so they must be forgotten before
    // we register the four globals into the new one.
    luaBridge_->ForgetState();

    LOCK_ALE;
    luaBridge_->RegisterGlobals(ALE::GALE->L);
    lastRegisteredState_ = currentState;

    LOG_INFO("modules.llmbridge", "[LlmBridge] registered RpcEmit/RpcCall/RpcRegisterHandler/RpcRegisterNotification into the current ALE lua_State");
}

void LlmBridgeWorldScript::OnUpdate(uint32 /*diff*/)
{
    if (!connection_ || !luaBridge_)
        return;

    EnsureLuaRegistered();

    if (!ALE::GALE || !ALE::GALE->HasLuaState())
        return;

    lua_State* L = ALE::GALE->L;

    std::string frame;
    while (connection_->PollInbound(frame))
        luaBridge_->HandleFrame(L, frame);

    luaBridge_->SweepTimeouts(L);
}

void LlmBridgeWorldScript::OnShutdown()
{
    if (connection_)
        connection_->Stop();
}
