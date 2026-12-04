#include "LuaVM.h"
#include "LuaLoading.h"
#include "LuaRandom.h"
#include "FileUtil.h"
#include "Logger.h"
#include <lua.h>
#include <lualib.h>
#include <luacode.h>
#include <slikenet/GetTime.h>
#include <zstd.h>
#include <cstdlib>
#include <exception>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace
{
	// Bound raw data size in both directions; do not allocate from an untrusted frame length.
	const std::size_t kZstdMaxRawBytes = 256u * 1024u * 1024u;
}

LuaVM::LuaVM()
{
	m_state = nullptr;
	m_mainThread = nullptr;
	m_mainThreadReference = LUA_NOREF;
	m_frameCallbackReference = LUA_NOREF;
	m_packetCallbackReference = LUA_NOREF;
	m_connectionCallbackReference = LUA_NOREF;
	m_serverCapabilities = 0;
	m_hasServerCapabilities = false;
	m_log = gLogger.RegisterLogGroup("LuaVM", FLog::Info);
}

LuaVM::~LuaVM()
{
	Close();
}

LuaVM& LuaVM::GetInstance()
{
	static LuaVM instance;
	return instance;
}

bool LuaVM::Init(const std::string& executableDirectory)
{
	LuaVM& vm = GetInstance();
	if (vm.m_state != nullptr)
		return true;
	try
	{
		if (vm.Initialize(executableDirectory))
			return true;
	}
	catch (const std::exception&)
	{
		gLogger.FastLog(vm.m_log, FLog::Error, "LuaVM initialization failed with an internal exception");
	}
	vm.Close();
	return false;
}

bool LuaVM::Initialize(const std::string& executableDirectory)
{
	m_state = luaL_newstate();
	if (m_state == nullptr)
	{
		gLogger.FastLog(m_log, FLog::Error, "Could not create Luau VM");
		return false;
	}
	luaL_openlibs(m_state);
	RegisterLuaLoading(m_state);
	RegisterLuaRandom(m_state);
	lua_pushcfunction(m_state, RegisterFrameCallback, "SetFrameCallback");
	lua_setglobal(m_state, "SetFrameCallback");
	lua_pushcfunction(m_state, RegisterPacketCallback, "SetPacketCallback");
	lua_setglobal(m_state, "SetPacketCallback");
	lua_pushcfunction(m_state, RegisterConnectionCallback, "SetConnectionCallback");
	lua_setglobal(m_state, "SetConnectionCallback");
	lua_pushcfunction(m_state, SendPacket, "SendPacket");
	lua_setglobal(m_state, "SendPacket");
	lua_pushcfunction(m_state, SendRakNetPacket, "SendRakNetPacket");
	lua_setglobal(m_state, "SendRakNetPacket");
	lua_pushcfunction(m_state, GetJoinGameResponse, "GetJoinGameResponse");
	lua_setglobal(m_state, "GetJoinGameResponse");
	lua_pushcfunction(m_state, GetJoinGameInfo, "GetJoinGameInfo");
	lua_setglobal(m_state, "GetJoinGameInfo");
	lua_pushcfunction(m_state, GetJoinGameResponseJson, "GetJoinGameResponseJson");
	lua_setglobal(m_state, "GetJoinGameResponseJson");
	lua_pushcfunction(m_state, GetJoinTicketJson, "GetJoinTicketJson");
	lua_setglobal(m_state, "GetJoinTicketJson");
	lua_pushcfunction(m_state, GetServerCapabilities, "GetServerCapabilities");
	lua_setglobal(m_state, "GetServerCapabilities");
	lua_pushcfunction(m_state, GetNetworkTimeMS, "GetNetworkTimeMS");
	lua_setglobal(m_state, "GetNetworkTimeMS");
	lua_pushcfunction(m_state, DefaultZsdtCompress, "DefaultZsdtCompress");
	lua_setglobal(m_state, "DefaultZsdtCompress");
	lua_pushcfunction(m_state, DefaultZsdtDecompress, "DefaultZsdtDecompress");
	lua_setglobal(m_state, "DefaultZsdtDecompress");

	// Keep the main coroutine alive even when user code triggers collection.
	m_mainThread = lua_newthread(m_state);
	m_mainThreadReference = lua_ref(m_state, -1);
	lua_pop(m_state, 1);

	const std::string scriptDirectory = executableDirectory + "\\script";
	const DWORD attributes = GetFileAttributesA(scriptDirectory.c_str());
	if (attributes == INVALID_FILE_ATTRIBUTES)
	{
		const DWORD error = GetLastError();
		if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
		{
			gLogger.FastLog(m_log, FLog::Info, "No script directory; skipping init.luau");
			return true;
		}
		gLogger.FastLog(m_log, FLog::Error, "Could not access script directory");
		return false;
	}
	if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
	{
		gLogger.FastLog(m_log, FLog::Info, "script is not a directory; skipping init.luau");
		return true;
	}

	const std::string scriptPath = scriptDirectory + "\\init.luau";
	std::string source;
	if (FileUtil::ReadAllText(scriptPath, source) != 0)
	{
		gLogger.FastLog(m_log, FLog::Error, "Could not read script/init.luau");
		return false;
	}
	std::size_t bytecodeLength = 0;
	std::unique_ptr<char, void (*)(void*)> bytecode(
		luau_compile(source.data(), source.size(), nullptr, &bytecodeLength), std::free);
	if (!bytecode)
	{
		gLogger.FastLog(m_log, FLog::Error, "Could not compile script/init.luau");
		return false;
	}
	if (luau_load(m_mainThread, "@script/init.luau", bytecode.get(), bytecodeLength, 0) != LUA_OK)
	{
		LogError("load init.luau");
		return false;
	}
	if (lua_pcall(m_mainThread, 0, 0, 0) != LUA_OK)
	{
		LogError("execute init.luau");
		return false;
	}
	gLogger.FastLog(m_log, FLog::Info, "Loaded script/init.luau");
	return true;
}

void LuaVM::Shutdown()
{
	GetInstance().Close();
}

void LuaVM::Close()
{
	ClearServerCapabilities();
	m_packetSender = PacketSender();
	m_rakNetPacketSender = RakNetPacketSender();
	m_joinGameResponseJson.clear();
	m_joinGameResponse = Json::Value();
	m_joinGameInfo = Json::Value();
	if (m_state != nullptr)
		lua_close(m_state);
	m_state = nullptr;
	m_mainThread = nullptr;
	m_mainThreadReference = LUA_NOREF;
	m_frameCallbackReference = LUA_NOREF;
	m_packetCallbackReference = LUA_NOREF;
	m_connectionCallbackReference = LUA_NOREF;
}

void LuaVM::SetPacketSender(const PacketSender& sender)
{
	GetInstance().m_packetSender = sender;
}

void LuaVM::SetRakNetPacketSender(const RakNetPacketSender& sender)
{
	GetInstance().m_rakNetPacketSender = sender;
}

bool LuaVM::SetJoinGameResponse(const std::string& response, const std::string& joinScript)
{
	ClearJoinGameResponse();
	LuaVM& vm = GetInstance();
	Json::Reader reader;
	Json::Value responseValue;
	Json::Value infoValue;
	if (!reader.parse(response, responseValue, false) || !responseValue.isObject() ||
		!reader.parse(joinScript, infoValue, false) || !infoValue.isObject())
	{
		gLogger.FastLog(vm.m_log, FLog::Error, "Could not publish join-game JSON to Lua");
		return false;
	}
	vm.m_joinGameResponse = std::move(responseValue);
	vm.m_joinGameInfo = std::move(infoValue);
	vm.m_joinGameResponseJson = response;
	return true;
}

void LuaVM::ClearJoinGameResponse()
{
	ClearServerCapabilities();
	LuaVM& vm = GetInstance();
	vm.m_joinGameResponseJson.clear();
	vm.m_joinGameResponse = Json::Value();
	vm.m_joinGameInfo = Json::Value();
}

void LuaVM::SetServerCapabilities(unsigned long long capabilities)
{
	LuaVM& vm = GetInstance();
	vm.m_serverCapabilities = capabilities;
	vm.m_hasServerCapabilities = true;
}

void LuaVM::ClearServerCapabilities()
{
	LuaVM& vm = GetInstance();
	vm.m_serverCapabilities = 0;
	vm.m_hasServerCapabilities = false;
}

int LuaVM::GetNetworkTimeMS(lua_State* state)
{
	lua_pushnumber(state, static_cast<double>(SLNet::GetTimeMS()));
	return 1;
}

int LuaVM::GetServerCapabilities(lua_State* state)
{
	LuaVM& vm = GetInstance();
	if (!vm.m_hasServerCapabilities)
	{
		lua_pushnil(state);
		return 1;
	}
	// Split the mask so every bit survives Luau's double precision numbers.
	lua_newtable(state);
	lua_pushnumber(state, static_cast<unsigned int>(vm.m_serverCapabilities));
	lua_setfield(state, -2, "low");
	lua_pushnumber(state, static_cast<unsigned int>(vm.m_serverCapabilities >> 32));
	lua_setfield(state, -2, "high");
	return 1;
}

int LuaVM::DefaultZsdtCompress(lua_State* state)
{
	luaL_checktype(state, 1, LUA_TSTRING);
	std::size_t length = 0;
	const char* data = lua_tolstring(state, 1, &length);
	std::string compressed;
	bool succeeded = false;
	try
	{
		if (length > kZstdMaxRawBytes)
		{
			throw std::runtime_error("Input exceeds the 256 MiB Zstd limit");
		}
		const std::size_t capacity = ZSTD_compressBound(length);
		if (ZSTD_isError(capacity))
		{
			throw std::runtime_error(ZSTD_getErrorName(capacity));
		}
		compressed.resize(capacity);
		const std::size_t size = ZSTD_compress(compressed.data(), compressed.size(),
			data, length, ZSTD_CLEVEL_DEFAULT);
		if (ZSTD_isError(size))
		{
			throw std::runtime_error(ZSTD_getErrorName(size));
		}
		compressed.resize(size);
		succeeded = true;
	}
	catch (const std::exception& error)
	{
		lua_pushnil(state);
		lua_pushstring(state, error.what());
	}
	if (!succeeded)
	{
		return 2;
	}
	lua_pushlstring(state, compressed.data(), compressed.size());
	return 1;
}

int LuaVM::DefaultZsdtDecompress(lua_State* state)
{
	luaL_checktype(state, 1, LUA_TSTRING);
	std::size_t length = 0;
	const char* data = lua_tolstring(state, 1, &length);
	std::string decompressed;
	bool succeeded = false;
	try
	{
		if (length == 0)
		{
			throw std::runtime_error("Expected a Zstd frame; input is empty");
		}
		std::unique_ptr<ZSTD_DStream, decltype(&ZSTD_freeDStream)> stream(
			ZSTD_createDStream(), &ZSTD_freeDStream);
		if (!stream)
		{
			throw std::runtime_error("Could not allocate Zstd decompression context");
		}
		const std::size_t initialized = ZSTD_initDStream(stream.get());
		if (ZSTD_isError(initialized))
		{
			throw std::runtime_error(ZSTD_getErrorName(initialized));
		}
		std::vector<char> chunk(ZSTD_DStreamOutSize());
		ZSTD_inBuffer input = { data, length, 0 };
		std::size_t remaining = 1;
		// Handle unknown content sizes and concatenated frames, including pending output.
		while (input.pos < input.size || remaining != 0)
		{
			const std::size_t previousPosition = input.pos;
			ZSTD_outBuffer output = { chunk.data(), chunk.size(), 0 };
			remaining = ZSTD_decompressStream(stream.get(), &output, &input);
			if (ZSTD_isError(remaining))
			{
				throw std::runtime_error(ZSTD_getErrorName(remaining));
			}
			if (output.pos > kZstdMaxRawBytes - decompressed.size())
			{
				throw std::runtime_error("Decompressed data exceeds the 256 MiB Zstd limit");
			}
			decompressed.append(chunk.data(), output.pos);
			if (remaining != 0 && input.pos == previousPosition && output.pos == 0)
			{
				throw std::runtime_error("Zstd frame is truncated or incomplete");
			}
		}
		succeeded = true;
	}
	catch (const std::exception& error)
	{
		lua_pushnil(state);
		lua_pushstring(state, error.what());
	}
	if (!succeeded)
	{
		return 2;
	}
	lua_pushlstring(state, decompressed.data(), decompressed.size());
	return 1;
}

void LuaVM::PushJsonValue(lua_State* state, const Json::Value& value, unsigned int depth)
{
	if (depth > 128 || !lua_checkstack(state, 4))
		luaL_error(state, "join-game JSON nesting exceeds Lua conversion limit");
	switch (value.type())
	{
	case Json::nullValue:
		lua_pushnil(state);
		break;
	case Json::booleanValue:
		lua_pushboolean(state, value.asBool());
		break;
	case Json::intValue:
	case Json::uintValue:
		// Preserve large integer IDs instead of rounding them to a Luau number.
		if ((value.type() == Json::intValue &&
			(value.asInt64() < -9007199254740991LL || value.asInt64() > 9007199254740991LL)) ||
			(value.type() == Json::uintValue && value.asUInt64() > 9007199254740991ULL))
		{
			const std::string integer = value.asString();
			lua_pushlstring(state, integer.data(), integer.size());
		}
		else
			lua_pushnumber(state, value.asDouble());
		break;
	case Json::realValue:
		lua_pushnumber(state, value.asDouble());
		break;
	case Json::stringValue:
	{
		const std::string text = value.asString();
		lua_pushlstring(state, text.data(), text.size());
		break;
	}
	case Json::arrayValue:
		lua_newtable(state);
		for (Json::ArrayIndex index = 0; index < value.size(); ++index)
		{
			lua_pushnumber(state, static_cast<double>(index) + 1.0);
			PushJsonValue(state, value[index], depth + 1);
			lua_rawset(state, -3);
		}
		break;
	case Json::objectValue:
		lua_newtable(state);
		for (Json::ValueConstIterator it = value.begin(); it != value.end(); ++it)
		{
			const std::string key = it.name();
			lua_pushlstring(state, key.data(), key.size());
			PushJsonValue(state, *it, depth + 1);
			lua_rawset(state, -3);
		}
		break;
	}
}

int LuaVM::GetJoinGameResponse(lua_State* state)
{
	if (lua_gettop(state) != 0)
		luaL_error(state, "GetJoinGameResponse expects no arguments");
	PushJsonValue(state, GetInstance().m_joinGameResponse, 0);
	return 1;
}

int LuaVM::GetJoinGameInfo(lua_State* state)
{
	if (lua_gettop(state) != 0)
		luaL_error(state, "GetJoinGameInfo expects no arguments");
	PushJsonValue(state, GetInstance().m_joinGameInfo, 0);
	return 1;
}

int LuaVM::GetJoinGameResponseJson(lua_State* state)
{
	if (lua_gettop(state) != 0)
		luaL_error(state, "GetJoinGameResponseJson expects no arguments");
	const std::string& response = GetInstance().m_joinGameResponseJson;
	if (response.empty())
		lua_pushnil(state);
	else
		lua_pushlstring(state, response.data(), response.size());
	return 1;
}

int LuaVM::GetJoinTicketJson(lua_State* state)
{
	if (lua_gettop(state) != 0)
		luaL_error(state, "GetJoinTicketJson expects no arguments");
	const Json::Value& response = GetInstance().m_joinGameResponse;
	const Json::Value& ticket = response["joinTicket"];
	if (ticket.isNull())
	{
		lua_pushnil(state);
		return 1;
	}
	// Serialize in C++ so JSON nulls, array shapes and 64-bit integers survive.
	// A string ticket is already serialized; do not quote it a second time.
	bool valid = false;
	{
		Json::Value parsed = ticket;
		std::string serialized;
		if (ticket.isString())
		{
			serialized = ticket.asString();
			Json::Reader reader;
			if (!reader.parse(serialized, parsed, false))
				parsed = Json::Value();
		}
		if (parsed.isObject() && parsed["SerializedClientFields"].isString() &&
			!parsed["SerializedClientFields"].asString().empty() && parsed["EncryptedServerFields"].isObject())
		{
			const Json::Value& encrypted = parsed["EncryptedServerFields"];
			valid = true;
			const char* fields[] = { "ephPubKey", "nonce", "ciphertext", "tag" };
			for (unsigned int index = 0; index < 4; ++index)
				if (!encrypted[fields[index]].isString() || encrypted[fields[index]].asString().empty())
					valid = false;
			if (valid)
			{
				if (!ticket.isString())
				{
					Json::StreamWriterBuilder writer;
					writer["indentation"] = "";
					serialized = Json::writeString(writer, ticket);
				}
				lua_pushlstring(state, serialized.data(), serialized.size());
			}
		}
	}
	if (!valid)
		luaL_error(state, "joinTicket has an unsupported structure; expected SerializedClientFields and EncryptedServerFields");
	return 1;
}

void LuaVM::ReplaceCallback(lua_State* state, int& reference)
{
	if (lua_gettop(state) != 1)
		luaL_error(state, "Expected one function or nil");
	if (!lua_isnil(state, 1))
		luaL_checktype(state, 1, LUA_TFUNCTION);
	const int replacement = lua_isnil(state, 1) ? LUA_NOREF : lua_ref(state, 1);
	if (reference != LUA_NOREF)
		lua_unref(state, reference);
	reference = replacement;
}

int LuaVM::RegisterFrameCallback(lua_State* state)
{
	ReplaceCallback(state, GetInstance().m_frameCallbackReference);
	return 0;
}

int LuaVM::RegisterPacketCallback(lua_State* state)
{
	ReplaceCallback(state, GetInstance().m_packetCallbackReference);
	return 0;
}

int LuaVM::RegisterConnectionCallback(lua_State* state)
{
	ReplaceCallback(state, GetInstance().m_connectionCallbackReference);
	return 0;
}

int LuaVM::SendPacket(lua_State* state)
{
	if (lua_gettop(state) < 1 || lua_gettop(state) > 2)
		luaL_error(state, "SendPacket expects a binary string and an optional options table");
	luaL_checktype(state, 1, LUA_TSTRING);
	int priority = 1;
	int reliability = 3;
	int channel = 0;
	bool joinData = false;
	if (lua_gettop(state) == 2)
	{
		luaL_checktype(state, 2, LUA_TTABLE);
		const char* names[] = { "priority", "reliability", "channel" };
		int* values[] = { &priority, &reliability, &channel };
		const int maxima[] = { 3, 4, 31 };
		for (unsigned int index = 0; index < 3; ++index)
		{
			lua_getfield(state, 2, names[index]);
			if (!lua_isnil(state, -1))
			{
				luaL_checktype(state, -1, LUA_TNUMBER);
				const double value = lua_tonumber(state, -1);
				if (!(value >= 0 && value <= maxima[index]) || value != static_cast<int>(value))
					luaL_error(state, "SendPacket option %s must be an integer in [0, %d]", names[index], maxima[index]);
				*values[index] = static_cast<int>(value);
			}
			lua_pop(state, 1);
		}
		lua_getfield(state, 2, "joinData");
		if (!lua_isnil(state, -1))
		{
			luaL_checktype(state, -1, LUA_TBOOLEAN);
			joinData = lua_toboolean(state, -1) != 0;
		}
		lua_pop(state, 1);
	}
	std::size_t length = 0;
	const char* data = lua_tolstring(state, 1, &length);
	LuaVM& vm = GetInstance();
	bool sent = false;
	try
	{
		if (length != 0 && vm.m_packetSender)
			sent = vm.m_packetSender(data, length, priority, reliability, channel, joinData);
	}
	catch (const std::exception&)
	{
		gLogger.FastLog(vm.m_log, FLog::Error, "Packet sender failed with an internal exception");
	}
	lua_pushboolean(state, sent);
	return 1;
}

int LuaVM::SendRakNetPacket(lua_State* state)
{
	if (lua_gettop(state) != 1)
		luaL_error(state, "SendRakNetPacket expects one binary string containing a complete RakNet datagram");
	luaL_checktype(state, 1, LUA_TSTRING);
	std::size_t length = 0;
	const char* data = lua_tolstring(state, 1, &length);
	LuaVM& vm = GetInstance();
	bool queued = false;
	try
	{
		if (length != 0 && vm.m_rakNetPacketSender)
			queued = vm.m_rakNetPacketSender(data, length);
	}
	catch (const std::exception&)
	{
		gLogger.FastLog(vm.m_log, FLog::Error, "RakNet datagram sender failed with an internal exception");
	}
	lua_pushboolean(state, queued);
	return 1;
}

void LuaVM::OnFrame()
{
	LuaVM& vm = GetInstance();
	vm.CallCallback(vm.m_frameCallbackReference, nullptr, 0, false);
}

void LuaVM::OnConnection()
{
	LuaVM& vm = GetInstance();
	vm.CallCallback(vm.m_connectionCallbackReference, nullptr, 0, false);
}

void LuaVM::OnPacket(const char* data, std::size_t length)
{
	LuaVM& vm = GetInstance();
	vm.CallCallback(vm.m_packetCallbackReference, data, length, true);
}

void LuaVM::CallCallback(int& reference, const char* data, std::size_t length,
	bool hasPacket)
{
	if (m_mainThread == nullptr || reference == LUA_NOREF)
		return;
	const int stackTop = lua_gettop(m_mainThread);
	const int calledReference = reference;
	lua_getref(m_mainThread, calledReference);
	if (hasPacket)
		lua_pushlstring(m_mainThread, data, length);
	if (lua_pcall(m_mainThread, hasPacket ? 1 : 0, 0, 0) != LUA_OK)
	{
		LogError(hasPacket ? "packet callback" : "frame callback");
		// Do not discard a replacement registered by the callback itself.
		if (reference == calledReference)
		{
			lua_unref(m_mainThread, reference);
			reference = LUA_NOREF;
		}
	}
	lua_settop(m_mainThread, stackTop);
}

void LuaVM::LogError(const char* operation)
{
	const char* error = lua_tostring(m_mainThread, -1);
	gLogger.FastLogf(m_log, FLog::Error, "%s: %s", operation,
		error != nullptr ? error : "non-string Luau error");
}
