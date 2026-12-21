#ifndef LLM_BRIDGE_CONFIG_H
#define LLM_BRIDGE_CONFIG_H

#include <cstdint>
#include <string>

// Plain data holder read once from worldserver.conf / mod_llm_bridge.conf.dist
// via sConfigMgr. No singleton magic: WorldScript owns one instance and passes
// it to whatever needs it.
struct LlmBridgeConfig
{
    bool enabled = false;
    std::string gatewayHost = "127.0.0.1";
    uint16_t gatewayPort = 8787;
    std::string gatewayPath = "/ale-bridge";
    uint32_t reconnectMinMs = 1000;
    uint32_t reconnectMaxMs = 30000;
    uint32_t callTimeoutMs = 10000;

    static LlmBridgeConfig Load();
};

#endif // LLM_BRIDGE_CONFIG_H
