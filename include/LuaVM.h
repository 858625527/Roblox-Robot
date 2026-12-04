#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include "FLog.h"
#include "json/json.h"

struct lua_State;

// All entry points run on the client's main thread.
class LuaVM
{
public:
	typedef std::function<bool(const char*, std::size_t, int, int, int, bool)> PacketSender;
	typedef std::function<bool(const char*, std::size_t)> RakNetPacketSender;

	static bool Init(const std::string& executableDirectory);
	static void Shutdown();
	static void SetPacketSender(const PacketSender& sender);
	static void SetRakNetPacketSender(const RakNetPacketSender& sender);
	static bool SetJoinGameResponse(const std::string& response, const std::string& joinScript);
	static void ClearJoinGameResponse();
	static void SetServerCapabilities(unsigned long long capabilities);
	static void ClearServerCapabilities();
	static void OnConnection();
	static void OnFrame();
	static void OnPacket(const char* data, std::size_t length);

private:
	LuaVM();
	~LuaVM();
	LuaVM(const LuaVM&) = delete;
	LuaVM& operator=(const LuaVM&) = delete;

	static LuaVM& GetInstance();
	bool Initialize(const std::string& executableDirectory);
	void Close();
	void CallCallback(int& reference, const char* data, std::size_t length,
		bool hasPacket);
	void LogError(const char* operation);
	static int RegisterFrameCallback(lua_State* state);
	static int RegisterPacketCallback(lua_State* state);
	static int RegisterConnectionCallback(lua_State* state);
	static int SendPacket(lua_State* state);
	static int SendRakNetPacket(lua_State* state);
	static int GetJoinGameResponse(lua_State* state);
	static int GetJoinGameInfo(lua_State* state);
	static int GetJoinGameResponseJson(lua_State* state);
	static int GetJoinTicketJson(lua_State* state);
	static int GetServerCapabilities(lua_State* state);
	static int GetNetworkTimeMS(lua_State* state);
	static int DefaultZsdtCompress(lua_State* state);
	static int DefaultZsdtDecompress(lua_State* state);
	static void PushJsonValue(lua_State* state, const Json::Value& value, unsigned int depth);
	static void ReplaceCallback(lua_State* state, int& reference);

	lua_State* m_state;
	lua_State* m_mainThread;
	int m_mainThreadReference;
	int m_frameCallbackReference;
	int m_packetCallbackReference;
	int m_connectionCallbackReference;
	PacketSender m_packetSender;
	RakNetPacketSender m_rakNetPacketSender;
	std::string m_joinGameResponseJson;
	Json::Value m_joinGameResponse;
	Json::Value m_joinGameInfo;
	unsigned long long m_serverCapabilities;
	bool m_hasServerCapabilities;
	FLog::Channel m_log;
};
