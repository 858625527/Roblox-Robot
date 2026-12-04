#include "LuaRandom.h"
#include <lua.h>
#include <lualib.h>
#include <cmath>
#include <cstdint>

namespace
{
    const char* const kRandomMetatable = "Program.Random";
    const std::uint64_t kMultiplier = 0x5851F42D4C957F2DULL;
    const std::uint64_t kSeedOffset = 0x399D2694695129DEULL;

    struct RandomState
    {
        std::uint64_t m_state;

        std::uint32_t Next()
        {
            const std::uint64_t previous = m_state;
            m_state = previous * kMultiplier + 105;
            const std::uint32_t value = static_cast<std::uint32_t>((previous >> 27) ^ (previous >> 45));
            const unsigned int rotation = static_cast<unsigned int>(previous >> 59);
            return (value >> rotation) | (value << ((32 - rotation) & 31));
        }
    };

    int NewRandom(lua_State* state)
    {
        // DynLua uses the deterministic, explicitly seeded overload.
        double seed = luaL_checknumber(state, 1);
        if (!(std::fabs(seed) <= 9007199254740991.0))
        {
            seed = 0;
        }
        RandomState* random = static_cast<RandomState*>(lua_newuserdata(state, sizeof(RandomState)));
        // Android sub_22E8D74 converts to signed int64, then multiplies modulo 2^64.
        random->m_state = static_cast<std::uint64_t>(static_cast<std::int64_t>(seed)) * kMultiplier + kSeedOffset;
        luaL_getmetatable(state, kRandomMetatable);
        lua_setmetatable(state, -2);
        return 1;
    }

    int NextInteger(lua_State* state)
    {
        RandomState* random = static_cast<RandomState*>(luaL_checkudata(state, 1, kRandomMetatable));
        const double lowerValue = luaL_checknumber(state, 2);
        const double upperValue = luaL_checknumber(state, 3);
        if (!(std::fabs(lowerValue) <= 9007199254740991.0) || !(std::fabs(upperValue) <= 9007199254740991.0))
        {
            luaL_error(state, "Random:NextInteger bounds must be finite exact-range numbers");
        }
        std::int64_t lower = static_cast<std::int64_t>(lowerValue);
        std::int64_t upper = static_cast<std::int64_t>(upperValue);
        if (lower > upper)
        {
            const std::int64_t temporary = lower;
            lower = upper;
            upper = temporary;
        }
        const std::uint64_t difference = static_cast<std::uint64_t>(upper - lower);
        const std::uint64_t range = difference + 1;
        const std::uint32_t first = random->Next();
        std::uint64_t offset = 0;
        if ((difference >> 1) <= 0x7FFFFFFEULL)
        {
            offset = (first * range) >> 32;
        }
        else
        {
            // RBX::Random::nextInteger's wide-range path consumes a second draw.
            const std::uint64_t second = random->Next();
            offset = ((second * static_cast<std::uint32_t>(range)) >> 32)
                + second * (range >> 32)
                + ((first * (range >> 32)) >> 32);
        }
        lua_pushnumber(state, static_cast<double>(lower + static_cast<std::int64_t>(offset)));
        return 1;
    }
}

void RegisterLuaRandom(lua_State* state)
{
    luaL_newmetatable(state, kRandomMetatable);
    lua_newtable(state);
    lua_pushcfunction(state, NextInteger, "Random.NextInteger");
    lua_setfield(state, -2, "NextInteger");
    lua_setfield(state, -2, "__index");
    lua_pushstring(state, "Random");
    lua_setfield(state, -2, "__metatable");
    lua_pop(state, 1);

    lua_newtable(state);
    lua_pushcfunction(state, NewRandom, "Random.new");
    lua_setfield(state, -2, "new");
    lua_setreadonly(state, -1, true);
    lua_setglobal(state, "Random");
}
