#include "LlmBridgeRpc.h"

extern "C"
{
#include "lauxlib.h"
}

#include <algorithm>
#include <cmath>

namespace
{
    // A table is a JSON array if every key is an integer, the keys form a
    // dense 1..N run, and N > 0. lua_next-driven tables with any string key
    // (or holes) become JSON objects instead.
    bool IsDenseArray(lua_State* L, int idx, lua_Integer& outLen)
    {
        lua_Integer maxIndex = 0;
        lua_Integer count = 0;

        lua_pushnil(L);
        while (lua_next(L, idx) != 0)
        {
            // key at -2, value at -1
            if (lua_type(L, -2) != LUA_TNUMBER)
            {
                lua_pop(L, 2);
                return false;
            }

            lua_Number keyNum = lua_tonumber(L, -2);
            lua_Integer keyInt = lua_tointeger(L, -2);
            if (static_cast<lua_Number>(keyInt) != keyNum || keyInt < 1)
            {
                lua_pop(L, 2);
                return false;
            }

            maxIndex = std::max(maxIndex, keyInt);
            ++count;
            lua_pop(L, 1); // keep key for lua_next
        }

        outLen = maxIndex;
        return count > 0 && count == maxIndex;
    }
}

nlohmann::json LlmBridgeLuaToJson(lua_State* L, int idx)
{
    idx = lua_absindex(L, idx);

    switch (lua_type(L, idx))
    {
        case LUA_TNIL:
        case LUA_TNONE:
            return nullptr;
        case LUA_TBOOLEAN:
            return static_cast<bool>(lua_toboolean(L, idx));
        case LUA_TNUMBER:
        {
            lua_Number n = lua_tonumber(L, idx);
            if (n == std::floor(n) && !std::isinf(n))
                return static_cast<int64_t>(n);
            return static_cast<double>(n);
        }
        case LUA_TSTRING:
            return std::string(lua_tostring(L, idx));
        case LUA_TTABLE:
        {
            lua_Integer arrayLen = 0;
            if (IsDenseArray(L, idx, arrayLen))
            {
                nlohmann::json arr = nlohmann::json::array();
                for (lua_Integer i = 1; i <= arrayLen; ++i)
                {
                    lua_rawgeti(L, idx, i);
                    arr.push_back(LlmBridgeLuaToJson(L, -1));
                    lua_pop(L, 1);
                }
                return arr;
            }

            nlohmann::json obj = nlohmann::json::object();
            lua_pushnil(L);
            while (lua_next(L, idx) != 0)
            {
                // key at -2, value at -1
                std::string key;
                if (lua_type(L, -2) == LUA_TSTRING)
                {
                    key = lua_tostring(L, -2);
                }
                else
                {
                    lua_pushvalue(L, -2);
                    key = luaL_tolstring(L, -1, nullptr);
                    lua_pop(L, 1);
                }
                obj[key] = LlmBridgeLuaToJson(L, -1);
                lua_pop(L, 1); // keep key for lua_next
            }
            return obj;
        }
        default:
            // functions, userdata, threads, light userdata: not representable
            return nullptr;
    }
}

void LlmBridgeJsonToLua(lua_State* L, nlohmann::json const& value)
{
    switch (value.type())
    {
        case nlohmann::json::value_t::null:
            lua_pushnil(L);
            break;
        case nlohmann::json::value_t::boolean:
            lua_pushboolean(L, value.get<bool>() ? 1 : 0);
            break;
        case nlohmann::json::value_t::number_integer:
        case nlohmann::json::value_t::number_unsigned:
            lua_pushinteger(L, static_cast<lua_Integer>(value.get<int64_t>()));
            break;
        case nlohmann::json::value_t::number_float:
            lua_pushnumber(L, value.get<double>());
            break;
        case nlohmann::json::value_t::string:
            lua_pushstring(L, value.get_ref<std::string const&>().c_str());
            break;
        case nlohmann::json::value_t::array:
        {
            lua_newtable(L);
            lua_Integer i = 1;
            for (auto const& item : value)
            {
                LlmBridgeJsonToLua(L, item);
                lua_rawseti(L, -2, i++);
            }
            break;
        }
        case nlohmann::json::value_t::object:
        {
            lua_newtable(L);
            for (auto it = value.begin(); it != value.end(); ++it)
            {
                lua_pushstring(L, it.key().c_str());
                LlmBridgeJsonToLua(L, it.value());
                lua_rawset(L, -3);
            }
            break;
        }
        default:
            lua_pushnil(L);
            break;
    }
}

std::string LlmBridgeMakeNotification(std::string const& method, nlohmann::json const& params)
{
    nlohmann::json j;
    j["jsonrpc"] = "2.0";
    j["method"] = method;
    j["params"] = params;
    return j.dump();
}

std::string LlmBridgeMakeRequest(std::string const& id, std::string const& method, nlohmann::json const& params)
{
    nlohmann::json j;
    j["jsonrpc"] = "2.0";
    j["id"] = id;
    j["method"] = method;
    j["params"] = params;
    return j.dump();
}

std::string LlmBridgeMakeResponse(std::string const& id, nlohmann::json const& result)
{
    nlohmann::json j;
    j["jsonrpc"] = "2.0";
    j["id"] = id;
    j["result"] = result;
    return j.dump();
}

std::string LlmBridgeMakeErrorResponse(std::string const& id, int code, std::string const& message)
{
    nlohmann::json j;
    j["jsonrpc"] = "2.0";
    j["id"] = id;
    j["error"] = { {"code", code}, {"message", message} };
    return j.dump();
}
