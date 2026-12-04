#include "LuaLoading.h"
#include "AssetsLoader.h"
#include <Luau/Compiler.h>
#include <Luau/BytecodeUtils.h>
#include <lua.h>
#include <lualib.h>
#include <exception>
#include <stdexcept>
#include <string>

namespace
{
    const char* const kAssetsLoaderMetatable = "Program.AssetsLoader";

    struct LoaderHandle
    {
        AssetsLoader* m_loader;
    };

    void DestroyLoader(lua_State*, void* memory)
    {
        LoaderHandle* handle = static_cast<LoaderHandle*>(memory);
        delete handle->m_loader;
        handle->m_loader = nullptr;
    }

    int GetAssetsLoader(lua_State* state)
    {
        std::size_t length = 0;
        const char* name = luaL_checklstring(state, 1, &length);
        LoaderHandle* handle = static_cast<LoaderHandle*>(
            lua_newuserdatadtor(state, sizeof(LoaderHandle), DestroyLoader));
        handle->m_loader = nullptr;
        luaL_getmetatable(state, kAssetsLoaderMetatable);
        lua_setmetatable(state, -2);
        try
        {
            handle->m_loader = CreateAssetsLoader(std::string(name, length)).release();
            return 1;
        }
        catch (const std::exception& error)
        {
            lua_pushstring(state, error.what());
        }
        lua_error(state);
    }

    int AssetsExists(lua_State* state)
    {
        LoaderHandle* handle = static_cast<LoaderHandle*>(luaL_checkudata(state, 1, kAssetsLoaderMetatable));
        std::size_t length = 0;
        const char* name = luaL_checklstring(state, 2, &length);
        bool exists = false;
        bool succeeded = false;
        try
        {
            exists = handle->m_loader->Exists(std::string(name, length));
            succeeded = true;
        }
        catch (const std::exception& error)
        {
            lua_pushstring(state, error.what());
        }
        if (!succeeded)
        {
            lua_error(state);
        }
        lua_pushboolean(state, exists);
        return 1;
    }

    int AssetsGetFile(lua_State* state)
    {
        LoaderHandle* handle = static_cast<LoaderHandle*>(luaL_checkudata(state, 1, kAssetsLoaderMetatable));
        std::size_t length = 0;
        const char* name = luaL_checklstring(state, 2, &length);
        bool succeeded = false;
        {
            std::vector<unsigned char> bytes;
            try
            {
                bytes = handle->m_loader->getFile(std::string(name, length));
                succeeded = true;
            }
            catch (const std::exception& error)
            {
                lua_pushstring(state, error.what());
            }
            if (succeeded)
            {
                const char* data = bytes.empty() ? "" : reinterpret_cast<const char*>(bytes.data());
                lua_pushlstring(state, data, bytes.size());
            }
        }
        if (!succeeded)
        {
            lua_error(state);
        }
        return 1;
    }

    int CompileSource(lua_State* state)
    {
        std::size_t length = 0;
        const char* source = luaL_checklstring(state, 1, &length);
        bool succeeded = false;
        {
            std::string bytecode;
            try
            {
                bytecode = Luau::compile(std::string(source, length));
                succeeded = true;
            }
            catch (const std::exception& error)
            {
                lua_pushstring(state, error.what());
            }
            if (succeeded)
            {
                // Luau::compile encodes syntax errors as an error bytecode blob.
                if (bytecode.empty() || bytecode[0] == '\0')
                {
                    lua_pushnil(state);
                    const char* message = bytecode.empty() ? "Compiler returned no bytecode" : bytecode.data() + 1;
                    const std::size_t messageLength = bytecode.empty() ? sizeof("Compiler returned no bytecode") - 1 : bytecode.size() - 1;
                    lua_pushlstring(state, message, messageLength);
                    return 2;
                }
                lua_pushlstring(state, bytecode.data(), bytecode.size());
                return 1;
            }
        }
        lua_pushnil(state);
        lua_insert(state, -2);
        return 2;
    }

    int LoadBytecode(lua_State* state)
    {
        std::size_t length = 0;
        const char* bytecode = luaL_checklstring(state, 1, &length);
        const char* chunkName = luaL_optstring(state, 2, "=luau_load");
        lua_setsafeenv(state, LUA_ENVIRONINDEX, false);
        if (luau_load(state, chunkName, bytecode, length, 0) == LUA_OK)
        {
            return 1;
        }
        lua_pushnil(state);
        lua_insert(state, -2);
        return 2;
    }

    class BytecodeReader
    {
    public:
        explicit BytecodeReader(const std::string& bytes)
        {
            m_bytes = &bytes;
            m_position = 0;
            m_limit = bytes.size();
        }

        unsigned int ReadByte()
        {
            if (m_position >= m_limit)
            {
                throw std::runtime_error("Truncated Roblox bytecode");
            }
            return static_cast<unsigned char>((*m_bytes)[m_position++]);
        }

        unsigned int ReadVarUInt()
        {
            unsigned int value = 0;
            for (unsigned int shift = 0; shift < 35; shift += 7)
            {
                const unsigned int byte = ReadByte();
                if (shift == 28 && byte > 15)
                {
                    throw std::runtime_error("Invalid bytecode varuint");
                }
                value |= (byte & 127) << shift;
                if ((byte & 128) == 0)
                {
                    return value;
                }
            }
            throw std::runtime_error("Invalid bytecode varuint");
        }

        void Skip(std::size_t count)
        {
            if (count > m_limit - m_position)
            {
                throw std::runtime_error("Truncated Roblox bytecode");
            }
            m_position += count;
        }

        const std::string* m_bytes;
        std::size_t m_position;
        std::size_t m_limit;
    };

    void DecodeRobloxOpcodes(std::string& bytecode)
    {
        BytecodeReader reader(bytecode);
        const unsigned int version = reader.ReadByte();
        const unsigned int typesVersion = reader.ReadByte();
        // v12 introduced a byte length for each prototype. This lets us leave
        // constants, type/debug data and future prototype extensions untouched.
        if (version < 12 || version > 14 || typesVersion < 1 || typesVersion > 3)
        {
            throw std::runtime_error("Roblox opcode decoder supports bytecode v12-v14 / types v1-v3");
        }
        const unsigned int stringCount = reader.ReadVarUInt();
        for (unsigned int index = 0; index < stringCount; ++index)
        {
            reader.Skip(reader.ReadVarUInt());
        }
        if (typesVersion == 3)
        {
            while (reader.ReadByte() != 0)
            {
                if (reader.ReadVarUInt() > stringCount)
                {
                    throw std::runtime_error("Invalid bytecode userdata name index");
                }
            }
        }
        const unsigned int protoCount = reader.ReadVarUInt();
        for (unsigned int index = 0; index < protoCount; ++index)
        {
            const unsigned int protoSize = reader.ReadVarUInt();
            const std::size_t protoStart = reader.m_position;
            reader.Skip(protoSize);
            const std::size_t protoEnd = reader.m_position;
            reader.m_position = protoStart;
            reader.m_limit = protoEnd;
            reader.Skip(5); // maxstacksize, numparams, nups, isvararg, flags
            reader.Skip(reader.ReadVarUInt()); // type information
            const unsigned int codeSize = reader.ReadVarUInt();
            const std::size_t codeStart = reader.m_position;
            reader.Skip(static_cast<std::size_t>(codeSize) * 4);
            for (std::size_t pc = 0; pc < codeSize;)
            {
                const std::size_t offset = codeStart + pc * 4;
                const unsigned int opcode = (static_cast<unsigned char>(bytecode[offset]) * 203u) & 255u;
                if (opcode >= LOP__COUNT)
                {
                    throw std::runtime_error("Invalid decoded Roblox opcode");
                }
                const unsigned int length = Luau::getOpLength(static_cast<LuauOpcode>(opcode));
                if (length > codeSize - pc)
                {
                    throw std::runtime_error("Missing bytecode AUX word");
                }
                bytecode[offset] = static_cast<char>(opcode);
                pc += length;
            }
            reader.m_position = protoEnd;
            reader.m_limit = bytecode.size();
        }
        if (reader.ReadVarUInt() >= protoCount)
        {
            throw std::runtime_error("Invalid bytecode main prototype");
        }
    }

    int LoadRobloxBytecode(lua_State* state)
    {
        std::size_t length = 0;
        const char* bytes = luaL_checklstring(state, 1, &length);
        const char* chunkName = luaL_optstring(state, 2, "=RobloxBytecode");
        int environment = 0;
        if (!lua_isnoneornil(state, 3))
        {
            luaL_checktype(state, 3, LUA_TTABLE);
            lua_setsafeenv(state, 3, false);
            environment = 3;
        }
        else
        {
            lua_setsafeenv(state, LUA_ENVIRONINDEX, false);
        }
        try
        {
            std::string bytecode(bytes, length);
            DecodeRobloxOpcodes(bytecode);
            if (luau_load(state, chunkName, bytecode.data(), bytecode.size(), environment) == LUA_OK)
            {
                return 1;
            }
        }
        catch (const std::exception& error)
        {
            lua_pushstring(state, error.what());
        }
        lua_pushnil(state);
        lua_insert(state, -2);
        return 2;
    }

    int LoadString(lua_State* state)
    {
        // Keep the same function-or-(nil,error) convention for both entry points.
        luaL_checkstring(state, 1);
        const char* chunkName = luaL_optstring(state, 2, "=loadstring");
        if (CompileSource(state) == 2)
        {
            return 2;
        }
        std::size_t length = 0;
        const char* bytecode = lua_tolstring(state, -1, &length);
        lua_setsafeenv(state, LUA_ENVIRONINDEX, false);
        if (luau_load(state, chunkName, bytecode, length, 0) == LUA_OK)
        {
            return 1;
        }
        lua_pushnil(state);
        lua_insert(state, -2);
        return 2;
    }
}

void RegisterLuaLoading(lua_State* state)
{
    luaL_newmetatable(state, kAssetsLoaderMetatable);
    lua_newtable(state);
    lua_pushcfunction(state, AssetsExists, "AssetsLoader.Exists");
    lua_setfield(state, -2, "Exists");
    lua_pushcfunction(state, AssetsGetFile, "AssetsLoader.getFile");
    lua_setfield(state, -2, "getFile");
    lua_setfield(state, -2, "__index");
    lua_pushstring(state, "AssetsLoader");
    lua_setfield(state, -2, "__metatable");
    lua_pop(state, 1);

    lua_pushcfunction(state, GetAssetsLoader, "getAssetsLoader");
    lua_setglobal(state, "getAssetsLoader");
    lua_pushcfunction(state, LoadString, "loadstring");
    lua_setglobal(state, "loadstring");
    lua_pushcfunction(state, LoadBytecode, "luau_load");
    lua_setglobal(state, "luau_load");
    lua_newtable(state);
    lua_pushcfunction(state, CompileSource, "Luau.compile");
    lua_setfield(state, -2, "compile");
    lua_pushcfunction(state, LoadRobloxBytecode, "Luau.loadRobloxBytecode");
    lua_setfield(state, -2, "loadRobloxBytecode");
    lua_setglobal(state, "Luau");
}
