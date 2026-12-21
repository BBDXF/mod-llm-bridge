#include "LlmBridgeConfig.h"
#include "Config.h"

LlmBridgeConfig LlmBridgeConfig::Load()
{
    LlmBridgeConfig cfg;
    cfg.enabled = sConfigMgr->GetOption<bool>("LlmBridge.Enabled", false);
    cfg.gatewayHost = sConfigMgr->GetOption<std::string>("LlmBridge.GatewayHost", "127.0.0.1");
    cfg.gatewayPort = static_cast<uint16_t>(sConfigMgr->GetOption<int32_t>("LlmBridge.GatewayPort", 8787));
    cfg.gatewayPath = sConfigMgr->GetOption<std::string>("LlmBridge.GatewayPath", "/ale-bridge");
    cfg.reconnectMinMs = static_cast<uint32_t>(sConfigMgr->GetOption<int32_t>("LlmBridge.ReconnectMinMs", 1000));
    cfg.reconnectMaxMs = static_cast<uint32_t>(sConfigMgr->GetOption<int32_t>("LlmBridge.ReconnectMaxMs", 30000));
    cfg.callTimeoutMs = static_cast<uint32_t>(sConfigMgr->GetOption<int32_t>("LlmBridge.CallTimeoutMs", 10000));
    return cfg;
}
