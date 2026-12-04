#pragma once
#include <cstddef>
#include <iostream>
#include <cstdint>
#include <string>
#include <vector>
#include <cstring>
#include <MessageIdentifiers.h>
#include <RakPeerInterface.h>
#include "slikenet/RobloxRoute.h"
#include "Base64Cpp.h"
#include "RBXBaseHttp.h"
#include "WebLaunch.h"
#include <memory>
#include "json/json.h"
#include "Logger.h"

class RBXClient
{
public:
	RBXClient();
	~RBXClient();
	void SetSslPath(const std::string& path) { ssl_path_ = path; }

	int Initialize(WebLaunchParams params);
	int Run();
private:
	bool BuildRobloxRoute(const std::string& response,
		SLNet::RobloxRoute& route);

	void Connect(const std::string& script);
	bool SendPacket(const char* data, std::size_t length, int priority, int reliability, int channel,
		bool joinData);
	bool SendRakNetPacket(const char* data, std::size_t length);
	SLNet::SystemAddress m_serverAddress;

	RBXBaseHttp http_;
	std::unique_ptr<WebLaunchFlow> launch_;
	bool failed_ = false;
	SLNet::RakPeerInterface* peer_ = nullptr;
	std::string ssl_path_ = "ssl/cacert.pem";
};
